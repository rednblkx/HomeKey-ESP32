#include "FingerprintManager.hpp"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include <algorithm>

namespace {
inline int64_t now_ms() { return esp_timer_get_time() / 1000; }
inline void sleep_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
}  // namespace

FingerprintManager::~FingerprintManager() { end(); }

bool FingerprintManager::begin(const espConfig::misc_config_t& config) {
    if (m_task) return true;

    const uint8_t tx = config.fingerprintTxPin;
    const uint8_t rx = config.fingerprintRxPin;
    if (tx == PIN_UNSET || rx == PIN_UNSET) {
        ESP_LOGE(TAG, "TX and RX pin must both be set.");
        return false;
    }

    // Claim the pins through the allocator so conflicts with NFC/Ethernet are caught.
    auto claim = [&](uint8_t pin, gpio_mode_t mode, GPIOAllocator::PinRole role, const char* tag) {
        auto lease = GPIOAllocator::instance().acquire(gpio_num_t(pin), mode, role,
                                                       GPIOAllocator::PinConsumer::Hardware, tag);
        if (!lease) {
            ESP_LOGE(TAG, "Could not acquire pin %d for %s, error: %d", pin, tag, lease.error());
            return false;
        }
        m_leases.push_back(*lease);
        return true;
    };
    bool ok = claim(tx, GPIO_MODE_OUTPUT, GPIOAllocator::PinRole::GpioOut, "FP_UART_TX") &&
              claim(rx, GPIO_MODE_INPUT, GPIOAllocator::PinRole::GpioIn, "FP_UART_RX");
    if (ok && config.fingerprintEnrollPin != PIN_UNSET) {
        auto lease = GPIOAllocator::instance().acquire(gpio_num_t(config.fingerprintEnrollPin), GPIO_MODE_INPUT,
                                                       GPIOAllocator::PinRole::GpioIn,
                                                       GPIOAllocator::PinConsumer::Hardware, "FP_ENROLL");
        if (lease) {
            m_enroll_pin = *lease;
        } else {
            ESP_LOGE(TAG, "Could not acquire enroll pin %d, error: %d", config.fingerprintEnrollPin, lease.error());
            ok = false;
        }
    }
    if (!ok) {
        m_leases.clear();
        m_enroll_pin = GPIOAllocator::GPIOLease{};
        return false;
    }

    const uart_config_t uart_cfg = {
        .baud_rate = BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 0,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(UART, 256, 0, 0, nullptr, 0) != ESP_OK ||
        uart_param_config(UART, &uart_cfg) != ESP_OK ||
        uart_set_pin(UART, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "UART setup failed.");
        uart_driver_delete(UART);
        m_leases.clear();
        m_enroll_pin = GPIOAllocator::GPIOLease{};
        return false;
    }
    m_uart_installed = true;

    m_running = true;
    m_task_done = false;
    if (xTaskCreate(task_entry, "fingerprint", 6144, this, 4, &m_task) != pdPASS) {
        ESP_LOGE(TAG, "Could not create task.");
        m_running = false;
        m_task_done = true;
        end();
        return false;
    }
    ESP_LOGI(TAG, "Fingerprint reader started on UART%d (TX=%d RX=%d, enroll button=%d).", UART, tx, rx,
             config.fingerprintEnrollPin);
    return true;
}

void FingerprintManager::end() {
    m_running = false;
    for (int i = 0; i < 100 && !m_task_done; ++i) sleep_ms(50);  // wait up to 5 s for the task
    m_task = nullptr;
    if (m_uart_installed) {
        uart_driver_delete(UART);
        m_uart_installed = false;
    }
    m_leases.clear();
    m_enroll_pin = GPIOAllocator::GPIOLease{};
}

void FingerprintManager::task_entry(void* arg) {
    auto* self = static_cast<FingerprintManager*>(arg);
    self->run();
    self->m_task_done = true;
    vTaskDelete(nullptr);
}

// ---------------------------------------------------------------- low level

/** Sends one command, waits for the ACK. Returns the confirmation code (or a local CONF_LOCAL_* code). */
uint8_t FingerprintManager::transact(const uint8_t* payload, size_t len, std::vector<uint8_t>& reply,
                                     uint32_t timeout_ms) {
    const auto frame = grow::build(grow::PID_COMMAND, payload, len);
    uart_flush_input(UART);
    if (uart_write_bytes(UART, frame.data(), frame.size()) < 0) return grow::CONF_LOCAL_TIMEOUT;
    uart_wait_tx_done(UART, pdMS_TO_TICKS(100));

    std::vector<uint8_t> rx;
    rx.reserve(48);
    const int64_t deadline = now_ms() + timeout_ms;
    uint8_t chunk[32];
    for (;;) {
        const int64_t left = deadline - now_ms();
        if (left <= 0) return grow::CONF_LOCAL_TIMEOUT;
        const int n = uart_read_bytes(UART, chunk, sizeof(chunk), pdMS_TO_TICKS(std::min<int64_t>(left, 20)));
        if (n > 0) rx.insert(rx.end(), chunk, chunk + n);

        grow::Packet pkt;
        size_t used = 0;
        const auto res = grow::parse(rx.data(), rx.size(), pkt, used);
        if (res == grow::ParseResult::Ok) {
            if (pkt.pid != grow::PID_ACK || pkt.payload.empty()) return grow::CONF_LOCAL_BAD_REPLY;
            reply = std::move(pkt.payload);
            return reply[0];
        }
        if (res == grow::ParseResult::Bad) return grow::CONF_LOCAL_BAD_REPLY;
        if (used > 0) rx.erase(rx.begin(), rx.begin() + used);  // drop leading noise
    }
}

uint8_t FingerprintManager::simple(std::initializer_list<uint8_t> payload, uint32_t timeout_ms) {
    std::vector<uint8_t> reply;
    return transact(payload.begin(), payload.size(), reply, timeout_ms);
}

uint8_t FingerprintManager::verify_password() {
    return simple({grow::CMD_VERIFY_PASSWORD, 0, 0, 0, 0});
}
uint8_t FingerprintManager::gen_img() { return simple({grow::CMD_GEN_IMG}); }
uint8_t FingerprintManager::img2tz(uint8_t slot) { return simple({grow::CMD_IMG2TZ, slot}); }

uint8_t FingerprintManager::search(uint8_t slot, uint16_t& id, uint16_t& score) {
    std::vector<uint8_t> reply;
    const uint8_t payload[] = {grow::CMD_SEARCH, slot, 0x00, 0x00, uint8_t(CAPACITY >> 8), uint8_t(CAPACITY)};
    const uint8_t conf = transact(payload, sizeof(payload), reply, 1500);
    if (conf == grow::CONF_OK) {
        if (reply.size() < 5) return grow::CONF_LOCAL_BAD_REPLY;
        id = uint16_t((reply[1] << 8) | reply[2]);
        score = uint16_t((reply[3] << 8) | reply[4]);
    }
    return conf;
}

void FingerprintManager::led(uint8_t control, uint8_t color, uint8_t speed, uint8_t count) {
    simple({grow::CMD_AURA_LED, control, speed, color, count});  // best effort, ignore errors
}

// -------------------------------------------------------------------- flows

bool FingerprintManager::wait_finger_removed(uint32_t timeout_ms) {
    const int64_t deadline = now_ms() + timeout_ms;
    int clear = 0;
    while (m_running && now_ms() < deadline && clear < 3) {
        clear = (gen_img() == grow::CONF_NO_FINGER) ? clear + 1 : 0;
        sleep_ms(60);
    }
    return clear >= 3;
}

/** Waits for a finger and converts it into the given character buffer (1 or 2). */
bool FingerprintManager::capture_template(uint8_t slot, uint32_t timeout_ms) {
    const int64_t deadline = now_ms() + timeout_ms;
    while (m_running && now_ms() < deadline) {
        if (gen_img() == grow::CONF_OK) {
            const uint8_t c = img2tz(slot);
            if (c == grow::CONF_OK) return true;
            ESP_LOGW(TAG, "Image not usable (0x%02X), try again.", c);
            led(grow::LED_FLASHING, grow::LED_RED, 0x20, 2);
            wait_finger_removed(3000);
            led(grow::LED_BREATHING, grow::LED_PURPLE, 0x60);
        }
        sleep_ms(80);
    }
    return false;
}

uint8_t FingerprintManager::read_notepad(Token& out) {
    std::vector<uint8_t> reply;
    const uint8_t payload[] = {grow::CMD_READ_NOTEPAD, 0x00};
    const uint8_t conf = transact(payload, sizeof(payload), reply);
    if (conf != grow::CONF_OK) return conf;
    if (reply.size() < 1 + out.size()) return grow::CONF_LOCAL_BAD_REPLY;
    std::copy_n(reply.begin() + 1, out.size(), out.begin());
    return conf;
}

/** Is this still the sensor we were paired with? Updates m_trusted unless the sensor did not answer. */
FingerprintManager::Identity FingerprintManager::check_identity() {
    const auto want = m_pairing.load ? m_pairing.load() : std::nullopt;
    Token have{};
    if (want && read_notepad(have) != grow::CONF_OK) return Identity::NoReply;
    const bool ours = want && have == *want;
    if (!ours && m_trusted) ESP_LOGE(TAG, "This is not the paired sensor. Fingers are blocked until it is paired again.");
    m_trusted = ours;
    return ours ? Identity::Ours : Identity::Foreign;
}

/** Writes a fresh token to the sensor and stores it. Only call when no finger is assigned to a person. */
bool FingerprintManager::pair() {
    m_trusted = false;
    Token token, back{};
    esp_fill_random(token.data(), token.size());
    std::vector<uint8_t> payload{grow::CMD_WRITE_NOTEPAD, 0x00}, reply;
    payload.insert(payload.end(), token.begin(), token.end());
    if (transact(payload.data(), payload.size(), reply, FLASH_TIMEOUT_MS) != grow::CONF_OK ||
        read_notepad(back) != grow::CONF_OK || back != token) {
        ESP_LOGE(TAG, "Pairing failed: the sensor did not store the token.");
        return false;
    }
    if (!m_pairing.save || !m_pairing.save(token)) {
        ESP_LOGE(TAG, "Pairing failed: could not save the token.");
        return false;
    }
    m_trusted = true;
    ESP_LOGI(TAG, "Sensor paired.");
    return true;
}

/** Reads the slot bitmap of the sensor library. */
bool FingerprintManager::read_slots(std::vector<uint16_t>& slots) {
    std::vector<uint8_t> reply;
    const uint8_t payload[] = {grow::CMD_READ_INDEX_TABLE, 0x00};  // page 0 = slots 0..255
    if (transact(payload, sizeof(payload), reply) != grow::CONF_OK || reply.size() < 33) return false;
    slots.clear();
    for (uint16_t slot = 0; slot < CAPACITY; ++slot) {
        if (reply[1 + slot / 8] & (1 << (slot % 8))) slots.push_back(slot);
    }
    return true;
}

bool FingerprintManager::find_free_slot(uint16_t& id) {
    std::vector<uint16_t> used;
    if (!read_slots(used)) return false;
    for (uint16_t slot = 0; slot < CAPACITY; ++slot) {
        if (std::find(used.begin(), used.end(), slot) == used.end()) { id = slot; return true; }
    }
    return false;
}

void FingerprintManager::refresh_slots() {
    if (!m_trusted) return;   // the slots of a foreign sensor say nothing about our people
    std::vector<uint16_t> slots;
    if (read_slots(slots) && on_slots) on_slots(slots);
}

void FingerprintManager::set_status(EnrollState s, const char* msg, uint16_t slot) {
    std::lock_guard<std::mutex> lock(m_mx);
    m_status.state = s;
    m_status.message = msg;
    m_status.slot = slot;
    m_status_at = now_ms();
    if (s == EnrollState::Done || s == EnrollState::Failed || s == EnrollState::Idle) m_busy = false;
}

bool FingerprintManager::enroll(bool via_button) {
    if (check_identity() != Identity::Ours) {
        led(grow::LED_FLASHING, grow::LED_RED, 0x20, 5);
        set_status(EnrollState::Failed, "Sensor ist nicht gekoppelt oder antwortet nicht");
        return false;
    }
    uint16_t id = 0;
    if (!find_free_slot(id)) {
        ESP_LOGE(TAG, "Enroll: no free slot (library full or sensor not answering).");
        led(grow::LED_FLASHING, grow::LED_RED, 0x20, 5);
        set_status(EnrollState::Failed, "Kein freier Speicherplatz oder Sensor antwortet nicht");
        return false;
    }
    ESP_LOGI(TAG, "Enroll: place finger for slot %u.", id);
    led(grow::LED_BREATHING, grow::LED_PURPLE, 0x60);
    set_status(EnrollState::WaitFinger1, "Finger auflegen");

    const char* fail = "Zeitueberschreitung";
    bool ok = capture_template(1, ENROLL_FINGER_TIMEOUT_MS);
    if (ok) {
        // Refuse to enroll the same finger twice.
        uint16_t dup_id = 0, score = 0;
        const uint8_t c = search(1, dup_id, score);
        if (c != grow::CONF_OK && c != grow::CONF_NOT_FOUND && c != grow::CONF_NO_MATCH) {
            ESP_LOGW(TAG, "Enroll: no answer whether the finger is already stored (0x%02X).", c);
            fail = "Sensor konnte nicht nach dem Finger suchen, bitte wiederholen";
            ok = false;
        } else if (c == grow::CONF_OK) {
            ESP_LOGW(TAG, "Enroll: finger is already stored as slot %u.", dup_id);
            fail = "Dieser Finger ist schon gespeichert";
            m_resting = dup_id;   // enrolling must not open the door when the finger stays on
            ok = false;
        }
    }
    if (ok) {
        ESP_LOGI(TAG, "Enroll: lift finger, then place the same finger again.");
        set_status(EnrollState::LiftFinger, "Finger abheben");
        led(grow::LED_FLASHING, grow::LED_PURPLE, 0x40, 2);
        wait_finger_removed(5000);
        led(grow::LED_BREATHING, grow::LED_PURPLE, 0x60);
        set_status(EnrollState::WaitFinger2, "Denselben Finger noch einmal auflegen");
        ok = capture_template(2, ENROLL_FINGER_TIMEOUT_MS);
        if (!ok) fail = "Zeitueberschreitung beim zweiten Scan";
    }
    if (ok) {
        set_status(EnrollState::Saving, "Speichere");
        const uint8_t c = simple({grow::CMD_REG_MODEL});
        if (c != grow::CONF_OK) {
            ESP_LOGW(TAG, "Enroll: the two scans do not match (0x%02X).", c);
            fail = "Die zwei Scans passen nicht zusammen";
            ok = false;
        }
    }
    if (ok) {
        const uint8_t c = simple({grow::CMD_STORE, 1, uint8_t(id >> 8), uint8_t(id)}, FLASH_TIMEOUT_MS);
        if (c != grow::CONF_OK) {
            ESP_LOGE(TAG, "Enroll: storing failed (0x%02X).", c);
            fail = "Speichern im Sensor fehlgeschlagen";
            ok = false;
        }
    }
    wait_finger_removed(3000);
    if (ok && on_enrolled && !on_enrolled(id, via_button)) {   // assign before the UI sees "Done"
        ESP_LOGE(TAG, "Enroll: assignment not saved, removing slot %u again.", id);
        simple({grow::CMD_DELETE_CHAR, uint8_t(id >> 8), uint8_t(id), 0x00, 0x01}, FLASH_TIMEOUT_MS);
        fail = "Speichern fehlgeschlagen, Finger verworfen";
        ok = false;
    }
    if (ok) {
        ESP_LOGI(TAG, "Enroll: stored as slot %u.", id);
        led(grow::LED_FLASHING, grow::LED_BLUE, 0x20, 3);
        m_resting = id;   // enrolling must not open the door when the finger stays on
        set_status(EnrollState::Done, "Gespeichert", id);
    } else {
        led(grow::LED_FLASHING, grow::LED_RED, 0x20, 3);
        set_status(EnrollState::Failed, fail);
    }
    sleep_ms(1500);
    led(grow::LED_OFF, grow::LED_BLUE);
    refresh_slots();
    return ok;
}

void FingerprintManager::delete_all() {
    const uint8_t c = simple({grow::CMD_EMPTY}, FLASH_TIMEOUT_MS);
    ESP_LOGW(TAG, "Deleted ALL fingerprints (result 0x%02X).", c);
    // Drop the slot -> person assignments right away: a finger enrolled later reuses these slots.
    if (c == grow::CONF_OK) {
        const bool dropped = !on_slots || on_slots({});
        if (!m_trusted && dropped) pair();   // empty sensor, no assignments left: safe to adopt
    } else {
        refresh_slots();
    }
    led(grow::LED_FLASHING, c == grow::CONF_OK ? grow::LED_BLUE : grow::LED_RED, 0x20, 6);
    sleep_ms(2000);
    led(grow::LED_OFF, grow::LED_BLUE);
}

bool FingerprintManager::requestEnroll() {
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_connected || !m_trusted || m_busy || m_cmd != Cmd::None) return false;
    m_busy = true;
    m_cmd = Cmd::Enroll;
    m_status = Status{EnrollState::WaitFinger1, 0, "Starte"};
    return true;
}
bool FingerprintManager::requestDelete(const std::vector<uint16_t>& slots) {
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_connected || !m_trusted || m_busy) return false;
    for (uint16_t slot : slots) if (slot >= CAPACITY) return false;
    for (uint16_t slot : slots)   // no duplicates, so at most CAPACITY entries
        if (std::find(m_deletes.begin(), m_deletes.end(), slot) == m_deletes.end()) m_deletes.push_back(slot);
    return true;
}
bool FingerprintManager::canDelete() const {
    std::lock_guard<std::mutex> lock(m_mx);
    return m_connected && m_trusted && !m_busy;
}
bool FingerprintManager::canDeleteAll() const {
    std::lock_guard<std::mutex> lock(m_mx);
    return m_connected && !m_busy && m_cmd == Cmd::None;
}
bool FingerprintManager::requestDeleteAll() {
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_connected || m_busy || m_cmd != Cmd::None) return false;
    m_cmd = Cmd::DeleteAll;
    return true;
}
bool FingerprintManager::requestRefresh() {
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_connected || m_cmd != Cmd::None) return false;
    m_cmd = Cmd::Refresh;
    return true;
}
bool FingerprintManager::requestPair() {
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_connected || m_busy || m_cmd != Cmd::None) return false;
    m_cmd = Cmd::Pair;
    return true;
}
FingerprintManager::Status FingerprintManager::status() const {
    std::lock_guard<std::mutex> lock(m_mx);
    const bool finished = m_status.state == EnrollState::Done || m_status.state == EnrollState::Failed;
    if (finished && now_ms() - m_status_at > STATUS_SHOWN_MS) return {};
    return m_status;
}

/** Runs one pending command from the web UI (called from the sensor task only). */
void FingerprintManager::handle_commands() {
    Cmd cmd;
    std::vector<uint16_t> deletes;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        cmd = m_cmd;
        m_cmd = Cmd::None;
        deletes.swap(m_deletes);
    }
    for (uint16_t slot : deletes) {
        const uint8_t c = simple({grow::CMD_DELETE_CHAR, uint8_t(slot >> 8), uint8_t(slot), 0x00, 0x01}, FLASH_TIMEOUT_MS);
        ESP_LOGI(TAG, "Deleted slot %u (result 0x%02X).", slot, c);
    }
    if (!deletes.empty()) refresh_slots();
    switch (cmd) {
        case Cmd::Enroll: enroll(false); break;
        case Cmd::DeleteAll: delete_all(); break;
        case Cmd::Refresh: refresh_slots(); break;
        case Cmd::Pair:
            // Drop every assignment first, and only go on when that is stored: old assignments together
            // with a new token would let the slots of the new sensor in after a reboot.
            if ((!on_slots || on_slots({})) && pair()) refresh_slots();  // what the sensor holds shows up as unassigned = blocked
            else set_status(EnrollState::Failed, "Koppeln fehlgeschlagen");
            break;
        case Cmd::None: break;
    }
}

/** Button is active low (Olimex BUT1 has an external pull-up). Short press = enroll, 10 s = wipe. */
void FingerprintManager::handle_enroll_button() {
    if (!m_enroll_pin || m_enroll_pin.get_level()) return;
    sleep_ms(50);  // debounce
    if (m_enroll_pin.get_level()) return;
    // Busy from the press on: an enrolment from the web UI must not start in between and get mixed up.
    bool mine;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        mine = !m_busy && m_cmd == Cmd::None;
        if (mine) m_busy = true;
    }
    const int64_t t0 = now_ms();
    bool wiped = false;
    while (m_running && !m_enroll_pin.get_level()) {
        if (!wiped && now_ms() - t0 >= ENROLL_HOLD_DELETE_MS) {
            delete_all();
            wiped = true;
        }
        sleep_ms(50);
    }
    if (!mine) return;       // the web UI was first, its command runs next
    if (!wiped && m_running) {
        enroll(true);        // clears m_busy
    } else {
        std::lock_guard<std::mutex> lock(m_mx);
        m_busy = false;
    }
}

/** Keeps the flag and the command queue consistent: nothing stays pending while the sensor is gone. */
void FingerprintManager::set_connected(bool on) {
    std::lock_guard<std::mutex> lock(m_mx);
    m_connected = on;
    if (on) return;
    m_cmd = Cmd::None;
    m_deletes.clear();
    if (m_busy) {
        m_busy = false;
        m_status = Status{EnrollState::Failed, 0, "Sensor antwortet nicht"};
    }
}

/** Blocks until the sensor answers (true) or the task is stopped (false). */
bool FingerprintManager::connect() {
    for (uint32_t i = 0; m_running; ++i) {
        const uint8_t c = verify_password();
        if (c == grow::CONF_OK) {
            ESP_LOGI(TAG, "Sensor connected.");
            const auto who = check_identity();
            if (who == Identity::NoReply) { sleep_ms(500); continue; }
            if (who == Identity::Foreign && m_pairing.mayAutoPair && m_pairing.mayAutoPair()) pair();
            return true;
        }
        if (i < RECONNECT_FAST_TRIES) {
            ESP_LOGW(TAG, "Sensor handshake failed (0x%02X), retry %u/%u.", c, unsigned(i + 1), unsigned(RECONNECT_FAST_TRIES));
        } else if (i == RECONNECT_FAST_TRIES) {
            ESP_LOGE(TAG, "Sensor not found, trying again every 10 s. Check wiring (sensor TX -> ESP RX, sensor RX -> ESP TX), power and baud rate.");
        }
        const int waits = i < RECONNECT_FAST_TRIES ? 5 : 100;
        for (int w = 0; w < waits && m_running; ++w) sleep_ms(100);
    }
    return false;
}

void FingerprintManager::run() {
    while (m_running && connect()) {
        led(grow::LED_OFF, grow::LED_BLUE);
        refresh_slots();
        set_connected(true);
        poll();                 // returns when stopped or when the sensor is lost
        set_connected(false);
    }
}

void FingerprintManager::poll() {
    uint8_t failures = 0;
    int64_t lockout_until = 0;
    uint32_t comm_errors = 0;
    uint8_t clear = 0;        // "no finger" answers in a row
    int64_t bad_since = 0;    // first of a row of unusable images

    while (m_running) {
        handle_commands();
        handle_enroll_button();

        if (now_ms() < lockout_until) { sleep_ms(250); continue; }

        const uint8_t c = gen_img();
        if (c == grow::CONF_LOCAL_TIMEOUT || c == grow::CONF_LOCAL_BAD_REPLY) {
            if (++comm_errors >= MAX_COMM_ERRORS) {
                ESP_LOGW(TAG, "Sensor is not answering, reconnecting.");
                return;
            }
            sleep_ms(100);
            continue;
        }
        comm_errors = 0;
        if (c != grow::CONF_OK) {
            if (c == grow::CONF_NO_FINGER && ++clear >= 3) { m_resting = -1; bad_since = 0; clear = 0; }
            sleep_ms(100);
            continue;
        }
        clear = 0;

        if (const uint8_t t = img2tz(1); t != grow::CONF_OK) {  // smudged / partial image: just try again
            // One bad image is normal while a finger moves. Only a long row of them means a wet or dirty
            // sensor that never reports "no finger"; do not ignore the owner for that.
            if (!bad_since) bad_since = now_ms();
            else if (now_ms() - bad_since > BAD_IMAGES_MS) m_resting = -1;
            sleep_ms(300);
            continue;
        }
        bad_since = 0;
        uint16_t id = 0, score = 0;
        const uint8_t s = search(1, id, score);
        if (s == grow::CONF_OK) {
            failures = 0;
            if (int(id) == m_resting) { sleep_ms(250); continue; }
            if (check_identity() != Identity::Ours) {   // a quickly swapped sensor never lost the connection
                ESP_LOGW(TAG, "Match from a sensor that is not ours, denying.");
                led(grow::LED_FLASHING, grow::LED_RED, 0x20, 3);
                wait_finger_removed(3000);
                continue;
            }
            ESP_LOGI(TAG, "Fingerprint match: slot %u, score %u.", id, score);
            if (is_allowed && !is_allowed(id)) led(grow::LED_FLASHING, grow::LED_RED, 0x20, 3);
            else led(grow::LED_ON, grow::LED_BLUE);
            if (on_match) on_match(id, score);
            m_resting = wait_finger_removed(3000) ? -1 : int(id);
            led(grow::LED_OFF, grow::LED_BLUE);
        } else if (s == grow::CONF_NOT_FOUND) {
            ESP_LOGI(TAG, "Unknown fingerprint.");
            led(grow::LED_FLASHING, grow::LED_RED, 0x20, 3);
            if (on_no_match) on_no_match();
            if (++failures >= FP_MAX_FAILURES) {
                ESP_LOGW(TAG, "%u unknown fingers in a row, pausing for %u s.", failures, FP_LOCKOUT_MS / 1000);
                lockout_until = now_ms() + FP_LOCKOUT_MS;
                failures = 0;
            }
            if (wait_finger_removed(3000)) m_resting = -1;
        } else {
            ESP_LOGW(TAG, "Search failed (0x%02X).", s);
            sleep_ms(200);
        }
    }
    led(grow::LED_OFF, grow::LED_BLUE);
}
