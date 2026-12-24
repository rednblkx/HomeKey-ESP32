#pragma once

#include "config.hpp"
#include "GPIOAllocator.hpp"
#include "GrowProtocol.hpp"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

/**
 * @class FingerprintManager
 * @brief Drives a GROW fingerprint module (R503, R307, ...) over UART2.
 *
 * A background task polls the sensor. A finger that matches an enrolled template is
 * reported through the match callback; unknown fingers through the no-match callback.
 * Matching itself runs on the sensor, the ESP only sees "slot id + score".
 *
 * Enrollment needs physical access to the board: press the enroll button briefly to
 * enroll the next free slot, hold it for 10 s to delete ALL templates.
 *
 * Pairing: the sensor only reports slot numbers, so a swapped sensor could claim any slot. A random
 * token is stored in the sensor's notepad and compared on every connect AND before every match counts.
 * A sensor without the right token is "foreign": nothing unlocks until it is paired again.
 * This stops a plain swap, not somebody who reads the token from the original sensor's wires.
 *
 * After FP_MAX_FAILURES unknown fingers in a row, scanning pauses for FP_LOCKOUT_MS.
 */
class FingerprintManager {
public:
    FingerprintManager() = default;
    ~FingerprintManager();
    FingerprintManager(const FingerprintManager&) = delete;
    FingerprintManager& operator=(const FingerprintManager&) = delete;

    /** Claims pins, installs the UART driver and starts the polling task. */
    bool begin(const espConfig::misc_config_t& config);
    /** Stops the task and releases UART and pins. */
    void end();

    void registerMatchCallback(std::function<void(uint16_t id, uint16_t score)> cb) { on_match = std::move(cb); }
    void registerNoMatchCallback(std::function<void()> cb) { on_no_match = std::move(cb); }
    /** Called once per stored finger. `viaButton`: started with the board button, not with requestEnroll().
     *  Returns false when the assignment could not be saved: the finger is then removed from the sensor again. */
    void registerEnrolledCallback(std::function<bool(uint16_t id, bool viaButton)> cb) { on_enrolled = std::move(cb); }
    /** Only used for the LED colour: may this slot currently unlock? */
    void registerAllowedCallback(std::function<bool(uint16_t id)> cb) { is_allowed = std::move(cb); }
    /** Called after every sensor library refresh with the occupied slots. Returns false when saving failed. */
    void registerSlotsCallback(std::function<bool(const std::vector<uint16_t>&)> cb) { on_slots = std::move(cb); }

    using Token = std::array<uint8_t, 32>;
    struct PairingStore {
        std::function<std::optional<Token>()> load;     // nullopt = never paired
        std::function<bool(const Token&)> save;
        std::function<bool()> mayAutoPair;              // only asked when never paired
    };
    void registerPairingStore(PairingStore store) { m_pairing = std::move(store); }

    enum class EnrollState : uint8_t { Idle, WaitFinger1, LiftFinger, WaitFinger2, Saving, Done, Failed };
    struct Status {
        EnrollState state = EnrollState::Idle;
        uint16_t slot = 0;        // valid for Done
        std::string message;      // short text for the UI
    };

    // ---- thread safe commands, executed by the sensor task (return false when busy / invalid) ----
    bool requestEnroll();
    /** All or nothing. */
    bool requestDelete(const std::vector<uint16_t>& slots);
    /** Would requestDelete() be accepted right now? */
    bool canDelete() const;
    bool canDeleteAll() const;
    bool requestDeleteAll();
    bool requestRefresh();
    /** Accepts the connected sensor as the new one. All finger assignments are dropped. */
    bool requestPair();
    Status status() const;
    /** True while the sensor answers. Commands are refused otherwise. */
    bool connected() const { return m_connected; }
    /** True when the connected sensor carries our pairing token. */
    bool trusted() const { return m_trusted; }

private:
    static constexpr const char* TAG = "FingerprintManager";
#if SOC_UART_HP_NUM > 2
    static constexpr uart_port_t UART = UART_NUM_2;
#else
    static constexpr uart_port_t UART = UART_NUM_1;    // ESP32-C3 and C6 have no third UART
#endif
    static constexpr int BAUD = 57600;
    static constexpr uint16_t CAPACITY = 200;          // R503 library size
    static constexpr uint8_t FP_MAX_FAILURES = 5;
    static constexpr uint32_t FP_LOCKOUT_MS = 30000;
    static constexpr uint32_t ENROLL_HOLD_DELETE_MS = 10000;
    static constexpr uint32_t ENROLL_FINGER_TIMEOUT_MS = 15000;

    static constexpr uint32_t RECONNECT_FAST_TRIES = 20;     // every 0.5 s, afterwards every 10 s
    static constexpr uint32_t STATUS_SHOWN_MS = 60000;       // how long "stored" / "failed" stays visible
    static constexpr uint32_t BAD_IMAGES_MS = 5000;          // then the sensor is wet or dirty, not touched
    static constexpr uint32_t REPLY_TIMEOUT_MS = 1000;       // the manual allows 500 ms for Img2Tz alone
    static constexpr uint32_t FLASH_TIMEOUT_MS = 3000;       // commands that write the sensor's flash
    static constexpr uint32_t MAX_COMM_ERRORS = 10;          // consecutive, then the sensor counts as lost

    static void task_entry(void* arg);
    void run();
    bool connect();
    void poll();
    void set_connected(bool on);
    enum class Identity : uint8_t { Ours, Foreign, NoReply };
    Identity check_identity();
    bool pair();
    uint8_t read_notepad(Token& out);

    // --- low level ---
    uint8_t transact(const uint8_t* payload, size_t len, std::vector<uint8_t>& reply, uint32_t timeout_ms = REPLY_TIMEOUT_MS);
    uint8_t simple(std::initializer_list<uint8_t> payload, uint32_t timeout_ms = REPLY_TIMEOUT_MS);
    uint8_t verify_password();
    uint8_t gen_img();
    uint8_t img2tz(uint8_t slot);
    uint8_t search(uint8_t slot, uint16_t& id, uint16_t& score);
    void led(uint8_t control, uint8_t color, uint8_t speed = 0x40, uint8_t count = 0);

    // --- flows ---
    bool wait_finger_removed(uint32_t timeout_ms);   // false = still there
    bool capture_template(uint8_t slot, uint32_t timeout_ms);
    bool find_free_slot(uint16_t& id);
    void handle_enroll_button();
    bool enroll(bool via_button);
    void delete_all();
    bool read_slots(std::vector<uint16_t>& slots);
    void refresh_slots();
    void handle_commands();
    void set_status(EnrollState s, const char* msg, uint16_t slot = 0);

    std::function<void(uint16_t, uint16_t)> on_match;
    std::function<void()> on_no_match;
    std::function<bool(uint16_t, bool)> on_enrolled;
    std::function<bool(uint16_t)> is_allowed;
    std::function<bool(const std::vector<uint16_t>&)> on_slots;

    enum class Cmd : uint8_t { None, Enroll, DeleteAll, Refresh, Pair };
    mutable std::mutex m_mx;
    Cmd m_cmd = Cmd::None;
    std::vector<uint16_t> m_deletes;   // slots queued for deletion
    Status m_status;
    bool m_busy = false;   // true from enroll request until Done/Failed

    std::vector<GPIOAllocator::GPIOLease> m_leases;
    GPIOAllocator::GPIOLease m_enroll_pin;
    int m_resting = -1;    // slot that was already handled and has not been lifted yet (sensor task only)
    int64_t m_status_at = 0;
    bool m_uart_installed = false;
    TaskHandle_t m_task = nullptr;
    PairingStore m_pairing;
    std::atomic<bool> m_trusted{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_task_done{true};
};
