#include "PeopleManager.hpp"
#include "WallClock.hpp"
#include "JsonGuard.hpp"
#include "app_events.hpp"
#include "eventStructs.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include <algorithm>
#include <cstdlib>
#include <span>

using people::Access;
using people::CredType;

std::atomic<PeopleManager*> PeopleManager::s_instance{nullptr};

namespace {
constexpr const char* NVS_NS = "people";
constexpr const char* NVS_KEY = "db";
constexpr const char* NVS_KEY_TOKEN = "fp_token";
constexpr size_t MAX_DB_BYTES = 16384;
constexpr const char* NVS_KEY_BAD = "db_bad";
constexpr const char* STILL_IN_SENSOR = "Aus der Liste entfernt, aber noch im Sensor (bleibt gesperrt)";
constexpr const char* UNREADABLE = "Personenliste nicht lesbar, bitte Geraet neu starten";
constexpr const char* SAVE_FAILED = "Speichern fehlgeschlagen, bitte wiederholen";

const char* typeName(CredType t) {
    switch (t) {
        case CredType::Finger: return "finger";
        case CredType::Tag: return "tag";
        case CredType::HomeKey: return "homekey";
    }
    return "finger";
}
bool parseType(const char* s, CredType& out) {
    if (!s) return false;
    const std::string v(s);
    if (v == "finger") { out = CredType::Finger; return true; }
    if (v == "tag") { out = CredType::Tag; return true; }
    if (v == "homekey") { out = CredType::HomeKey; return true; }
    return false;
}
const char* getStr(cJSON* o, const char* key) {
    cJSON* it = cJSON_GetObjectItemCaseSensitive(o, key);
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : nullptr;
}
bool getInt(cJSON* o, const char* key, int& out) {
    cJSON* it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(it)) return false;
    out = it->valueint;
    return true;
}
bool getBool(cJSON* o, const char* key, bool& out) {
    cJSON* it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsBool(it)) return false;
    out = cJSON_IsTrue(it);
    return true;
}
const char* stateName(FingerprintManager::EnrollState s) {
    using S = FingerprintManager::EnrollState;
    switch (s) {
        case S::Idle: return "idle";
        case S::WaitFinger1: return "wait1";
        case S::LiftFinger: return "lift";
        case S::WaitFinger2: return "wait2";
        case S::Saving: return "saving";
        case S::Done: return "done";
        case S::Failed: return "failed";
    }
    return "idle";
}
}  // namespace

PeopleManager::PeopleManager() = default;
PeopleManager::~PeopleManager() {
    if (s_instance == this) s_instance = nullptr;
}
PeopleManager* PeopleManager::instance() { return s_instance; }

// ---------------------------------------------------------------- persistence

void PeopleManager::load() {
    std::lock_guard<std::mutex> lock(m_mx);
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return;   // first start
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Opening the people data failed: %d. Changes are refused until the next restart.", err);
        m_unreadable = true;
        return;
    }
    size_t len = 0;
    std::string text;
    err = nvs_get_blob(handle, NVS_KEY, nullptr, &len);
    if (err == ESP_OK && len > 0) {
        text.resize(len);
        err = nvs_get_blob(handle, NVS_KEY, text.data(), &len);
    }
    nvs_close(handle);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Reading the people data failed: %d. Changes are refused until the next restart.", err);
        m_unreadable = true;
        return;
    }
    if (!m_model.parse(text)) {
        ESP_LOGE(TAG, "Stored people data is damaged, starting empty. A copy is kept as '%s'.", NVS_KEY_BAD);
        if (nvs_open(NVS_NS, NVS_READWRITE, &handle) == ESP_OK) {
            if (nvs_set_blob(handle, NVS_KEY_BAD, text.data(), text.size()) == ESP_OK) nvs_commit(handle);
            nvs_close(handle);
        }
    }
    ESP_LOGI(TAG, "Loaded %u people.", (unsigned)m_model.all().size());
}

bool PeopleManager::save() {
    if (m_unreadable) { ESP_LOGE(TAG, "Not saving: the stored people could not be read."); return false; }
    const std::string text = m_model.serialize();
    if (text.size() >= MAX_DB_BYTES) { ESP_LOGE(TAG, "People data too big: %u bytes.", (unsigned)text.size()); return false; }
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &handle);
    if (err != ESP_OK) { ESP_LOGE(TAG, "NVS open failed: %d", err); return false; }
    err = nvs_set_blob(handle, NVS_KEY, text.data(), text.size());
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) { ESP_LOGE(TAG, "Saving people failed: %d", err); return false; }
    m_dirty = false;
    return true;
}

bool PeopleManager::saveOrRestore(people::Model&& before) {
    if (save()) return true;
    m_model = std::move(before);
    return false;
}

std::optional<FingerprintManager::Token> PeopleManager::loadToken() const {
    FingerprintManager::Token t{};
    size_t len = t.size();
    nvs_handle handle;
    if (nvs_open(NVS_NS, NVS_READONLY, &handle) != ESP_OK) return std::nullopt;
    const bool ok = nvs_get_blob(handle, NVS_KEY_TOKEN, t.data(), &len) == ESP_OK && len == t.size();
    nvs_close(handle);
    if (!ok) return std::nullopt;
    return t;
}

bool PeopleManager::neverPaired() const {
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        size_t len = 0;
        err = nvs_get_blob(handle, NVS_KEY_TOKEN, nullptr, &len);
        nvs_close(handle);
    }
    return err == ESP_ERR_NVS_NOT_FOUND;
}

bool PeopleManager::saveToken(const FingerprintManager::Token& token) {
    nvs_handle handle;
    if (nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(handle, NVS_KEY_TOKEN, token.data(), token.size());
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err == ESP_OK;
}

void PeopleManager::expireLearn() {
    if (m_learn != Learn::None && esp_timer_get_time() > m_learn_until) {
        m_learn = Learn::None;
        m_learn_result = "Zeit abgelaufen, nichts gespeichert";
    }
}

// ---------------------------------------------------------------- setup

void PeopleManager::begin() {
    load();
    m_nfc_sub = AppEventLoop::subscribe(NFC_EVENT, NFC_TAP_EVENT,
                                        [this](const uint8_t* d, size_t n) { onNfcTap(d, n); });
    s_instance = this;   // only now: an earlier change from the web UI would overwrite the stored people
}

void PeopleManager::bindFingerprint(FingerprintManager& fp) {
    fp.registerEnrolledCallback([this](uint16_t slot, bool viaButton) { return onFingerEnrolled(slot, viaButton); });
    fp.registerSlotsCallback([this](const std::vector<uint16_t>& s) { return onFingerSlots(s); });
    fp.registerAllowedCallback([this](uint16_t slot) { return isFingerAllowed(slot); });
    fp.registerPairingStore({
        .load = [this] { return loadToken(); },
        .save = [this](const FingerprintManager::Token& t) { return saveToken(t); },
        .mayAutoPair = [this] {
            // First start only. Once a token exists or fingers are assigned, a person has to confirm.
            // A read error is not a first start: pairing again would lock out every stored finger.
            if (!neverPaired()) return false;
            std::lock_guard<std::mutex> lock(m_mx);
            return !m_unreadable && !m_model.hasAssignedFingers();
        },
    });
}

// ---------------------------------------------------------------- fingers

bool PeopleManager::onFingerEnrolled(uint16_t slot, bool viaButton) {
    {
        std::lock_guard<std::mutex> lock(m_mx);
        // The board button never assigns to a person, whatever was started in the web UI before.
        const uint16_t pid = viaButton ? 0 : m_finger_pid;
        const std::string label = viaButton || m_finger_label.empty() ? "Finger " + std::to_string(slot) : m_finger_label;
        people::Model before = m_model;
        const std::string err = m_model.assignNewFinger(pid, slot, label);
        if (!err.empty()) ESP_LOGW(TAG, "Could not assign finger %u: %s", slot, err.c_str());
        if (!saveOrRestore(std::move(before))) {
            m_model.removeCredential(CredType::Finger, std::to_string(slot));   // a stale owner must not pass on rights
            m_dirty = true;
            return false;
        }
        if (!viaButton) {
            const people::Person* owner = m_model.findByCredential(CredType::Finger, std::to_string(slot));
            if (!owner || owner->pid != pid) m_learn_result = "Finger gespeichert, aber keiner Person zugeordnet (gesperrt)";
        }
    }
    EventFingerprint f{.id = slot, .score = 0};
    std::vector<uint8_t> d;
    alpaca::serialize(f, d);
    AppEventLoop::publish(FINGERPRINT_EVENT, FINGERPRINT_ENROLLED, d.data(), d.size());
    return true;
}

bool PeopleManager::isFingerAllowed(uint16_t slot) const {
    std::lock_guard<std::mutex> lock(m_mx);
    return m_model.decide(CredType::Finger, std::to_string(slot)) == Access::Allowed;
}

bool PeopleManager::onFingerSlots(const std::vector<uint16_t>& slots) {
    std::lock_guard<std::mutex> lock(m_mx);
    // Assignments we cannot see are still stored. Pairing a new sensor now would hand them to its slots.
    if (m_unreadable) return false;
    bool changed = m_model.pruneFingers(slots) > 0;
    for (uint16_t slot : slots) {
        const std::string id = std::to_string(slot);
        if (m_model.findByCredential(CredType::Finger, id)) continue;
        std::string err = m_model.addCredential(m_model.unassigned(), CredType::Finger, id, "Finger " + id, true);
        if (err.empty()) changed = true;
    }
    if (!changed && !m_dirty) return true;
    m_dirty = !save();   // the sensor is right, so keep the change and store it next time
    return !m_dirty;
}

bool PeopleManager::authorizeFinger(uint16_t slot, std::string& who) {
    std::string label;
    bool allowed;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        const std::string id = std::to_string(slot);
        const people::Credential* c = nullptr;
        const people::Person* p = m_model.findByCredential(CredType::Finger, id, &c);
        if (!p) {
            ESP_LOGW(TAG, "Finger %u is not assigned to a person, denying.", slot);
            who.clear();
            return false;
        }
        who = p->name;
        label = c->label;
        allowed = p->enabled && c->canUnlock;
    }
    publishAccess(who, "finger", label, allowed, allowed);
    if (!allowed) ESP_LOGW(TAG, "Finger %u of '%s' is blocked.", slot, who.c_str());
    return allowed;
}

// ---------------------------------------------------------------- NFC tags and Home Key

PeopleManager::HomeKeyTap PeopleManager::handleHomeKeyTap(const std::vector<uint8_t>& endpointId) {
    const std::string id = people::Model::toHex(endpointId);
    std::string who, label;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        expireLearn();
        const int64_t now = esp_timer_get_time();
        if (m_learn == Learn::HomeKey) {
            people::Model before = m_model;
            std::string err = m_model.addCredential(m_learn_pid, CredType::HomeKey, id, m_learn_label, true);
            if (err.empty() && !saveOrRestore(std::move(before))) err = SAVE_FAILED;
            m_learn = Learn::None;
            m_learn_result = err.empty() ? "Home Key gespeichert. iPhone wegnehmen, es oeffnet erst nach 15 Sekunden" : err;
            m_learned_hk = id;
            m_learned_hk_until = now + LEARNED_GRACE_US;
            return HomeKeyTap::Learned;
        }
        // The phone may still lie on the reader: do not open the door with the learning tap.
        if (id == m_learned_hk && now < m_learned_hk_until) {
            m_learned_hk_until = now + LEARNED_GRACE_US;
            return HomeKeyTap::Learned;
        }

        const people::Credential* c = nullptr;
        const people::Person* p = m_model.findByCredential(CredType::HomeKey, id, &c);
        if (!p) {
            ESP_LOGW(TAG, "Home Key %s is not assigned to a person, denying.", id.c_str());
            return HomeKeyTap::Denied;
        }
        if (p->enabled && c->canUnlock) return HomeKeyTap::Allowed;   // reported by reportHomeKey()
        who = p->name;
        label = c->label;
    }
    publishAccess(who, "homekey", label, false, false);
    return HomeKeyTap::Denied;
}

// Runs in the NFC task: the event loop task has too little stack for writing to NVS.
bool PeopleManager::learnTag(const std::vector<uint8_t>& uid) {
    std::lock_guard<std::mutex> lock(m_mx);
    expireLearn();
    if (m_learn != Learn::Tag) return false;
    // Tags start blocked, see class comment.
    people::Model before = m_model;
    std::string err = m_model.addCredential(m_learn_pid, CredType::Tag, people::Model::toHex(uid), m_learn_label, false);
    if (err.empty() && !saveOrRestore(std::move(before))) err = SAVE_FAILED;
    m_learn = Learn::None;
    m_learn_result = err.empty() ? "Tag gespeichert" : err;
    return true;
}

bool PeopleManager::authorizeHomeKey(const std::vector<uint8_t>& endpointId) {
    const std::string id = people::Model::toHex(endpointId);
    std::lock_guard<std::mutex> lock(m_mx);
    const people::Credential* c = nullptr;
    const people::Person* p = m_model.findByCredential(CredType::HomeKey, id, &c);
    if (!p) {
        ESP_LOGW(TAG, "Home Key %s is not assigned to a person, denying.", id.c_str());
        return false;
    }
    return p->enabled && c->canUnlock;
}

void PeopleManager::reportHomeKey(const std::vector<uint8_t>& endpointId, bool opens) {
    std::string who, label;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        const people::Credential* c = nullptr;
        const people::Person* p = m_model.findByCredential(CredType::HomeKey, people::Model::toHex(endpointId), &c);
        if (!p) return;
        who = p->name;
        label = c->label;
    }
    publishAccess(who, "homekey", label, true, opens);
}

// Tags only. Home Keys are decided and reported by LockManager.
void PeopleManager::onNfcTap(const uint8_t* data, size_t size) {
    if (size == 0 || data == nullptr) return;
    std::span<const uint8_t> payload(data, size);
    std::error_code ec;
    NfcEvent ev = alpaca::deserialize<NfcEvent>(payload, ec);
    if (ec) return;

    if (ev.type != TAG_TAP) return;
    EventTagTap t = alpaca::deserialize<EventTagTap>(ev.data, ec);
    if (ec) return;
    const std::string id = people::Model::toHex(t.uid);

    std::string who, label;
    bool known = false, allowed = false;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        expireLearn();
        const people::Credential* c = nullptr;
        const people::Person* p = m_model.findByCredential(CredType::Tag, id, &c);
        if (p) {
            known = true;
            who = p->name;
            label = c->label;
            allowed = p->enabled && c->canUnlock;
        }
    }
    if (!known) return;
    publishAccess(who, "tag", label, allowed, allowed);
    if (allowed && m_unlock) m_unlock(who, "tag");
}

void PeopleManager::publishAccess(const std::string& person, const char* method, const std::string& label, bool allowed, bool opens) {
    EventPersonAccess e{.person = person, .method = method, .label = label, .allowed = allowed, .opens = opens, .time = wallclock::now()};
    std::vector<uint8_t> d;
    alpaca::serialize(e, d);
    AppEventLoop::publish(PEOPLE_EVENT, PERSON_ACCESS, d.data(), d.size());
    if (e.time != 0) return;
    std::lock_guard<std::mutex> lock(m_undated_mx);
    if (m_undated.size() >= MAX_UNDATED) m_undated.pop_front();
    m_undated.push_back({person, method, label, allowed, esp_timer_get_time()});
}

void PeopleManager::reportUndated(bool mqttReady) {
    std::deque<Undated> list;
    const int64_t wall = wallclock::now(), up = esp_timer_get_time();
    {
        std::lock_guard<std::mutex> lock(m_undated_mx);
        if (m_undated.empty() || wall == 0) { m_undated_wait = 0; return; }
        if (m_undated_wait == 0) m_undated_wait = up;
        if (!mqttReady && up - m_undated_wait < 60LL * 1000 * 1000) return;
        m_undated_wait = 0;
        list.swap(m_undated);
    }
    for (const Undated& u : list) {
        const time_t t = static_cast<time_t>(wall - (up - u.at) / 1000000);
        struct tm parts {};
        localtime_r(&t, &parts);
        char text[24];
        strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &parts);
        ESP_LOGI(TAG, "Time added later: %s, %s (%s, %s) was %s.", text, u.person.c_str(), u.method.c_str(),
                 u.label.c_str(), u.allowed ? "accepted" : "refused");
        EventPersonAccess e{.person = u.person, .method = u.method, .label = u.label, .allowed = u.allowed, .opens = false, .time = t};
        std::vector<uint8_t> d;
        alpaca::serialize(e, d);
        AppEventLoop::publish(PEOPLE_EVENT, PERSON_LOG, d.data(), d.size());
    }
}

// ---------------------------------------------------------------- web API

std::string PeopleManager::listJson(bool canModify) {
    FingerprintManager::Status fs;
    FingerprintManager* const fp = m_fp;
    if (fp) fs = fp->status();

    std::lock_guard<std::mutex> lock(m_mx);
    expireLearn();
    auto root = JsonBuilder::object();
    root.addBool("success", true).addBool("canModify", canModify).addBool("fingerprintAvailable", fp && fp->connected() && fp->trusted())
        .addBool("fingerprintForeign", fp && fp->connected() && !fp->trusted());
    root.withObject("fingerprint", [&](JsonBuilder& o) {
        o.addString("state", stateName(fs.state)).addString("message", fs.message.c_str()).addNumber("slot", fs.slot);
    });
    root.withObject("learn", [&](JsonBuilder& o) {
        const char* mode = m_learn == Learn::Tag ? "tag" : m_learn == Learn::HomeKey ? "homekey" : "none";
        long left = 0;
        if (m_learn != Learn::None) left = (long)((m_learn_until - esp_timer_get_time()) / 1000000);
        o.addString("mode", mode).addNumber("pid", m_learn_pid).addNumber("secondsLeft", left < 0 ? 0 : left)
         .addString("result", m_learn_result.c_str());
    });
    root.withArray("people", [&](JsonBuilder& arr) {
        if (!canModify) return;   // names and copyable tag UIDs only for a protected web interface
        for (const auto& p : m_model.all()) {
            auto po = JsonBuilder::object();
            po.addNumber("pid", p.pid).addString("name", p.name.c_str()).addBool("enabled", p.enabled);
            po.withArray("credentials", [&](JsonBuilder& ca) {
                for (const auto& c : p.creds) {
                    auto co = JsonBuilder::object();
                    co.addString("type", typeName(c.type)).addString("id", c.id.c_str())
                      .addString("label", c.label.c_str()).addBool("canUnlock", c.canUnlock);
                    ca.addItemToArray(co.extractGuard());
                }
            });
            arr.addItemToArray(po.extractGuard());
        }
    });
    return root.toStringUnformatted();
}

bool PeopleManager::handleAction(cJSON* body, std::string& error) {
    const char* action = getStr(body, "action");
    if (!action) { error = "Aktion fehlt"; return false; }
    const std::string a(action);
    int pidInt = 0;
    const bool hasPid = getInt(body, "pid", pidInt) && pidInt > 0 && pidInt < 65536;
    const uint16_t pid = uint16_t(pidInt);
    const char* name = getStr(body, "name");
    const char* label = getStr(body, "label");
    const char* id = getStr(body, "id");
    CredType type = CredType::Finger;
    const bool hasType = parseType(getStr(body, "type"), type);

    FingerprintManager* const fp = m_fp;

    std::lock_guard<std::mutex> lock(m_mx);
    expireLearn();
    people::Model before = m_model;
    std::vector<uint16_t> wipe;                        // fingers to delete from the sensor once the change is stored
    bool wipeAll = false;

    if (a == "add_person") {
        if (!name) { error = "Name fehlt"; return false; }
        error = m_model.addPerson(name);
    } else if (a == "rename_person") {
        if (!hasPid || !name) { error = "Person oder Name fehlt"; return false; }
        error = m_model.renamePerson(pid, name);
    } else if (a == "set_enabled") {
        bool en;
        if (!hasPid || !getBool(body, "enabled", en)) { error = "Person oder Wert fehlt"; return false; }
        error = m_model.setEnabled(pid, en);
    } else if (a == "delete_person") {
        if (!hasPid) { error = "Person fehlt"; return false; }
        const people::Person* p = m_model.find(pid);
        if (!p) { error = "Person nicht gefunden"; return false; }
        for (const auto& c : p->creds)
            if (c.type == CredType::Finger) wipe.push_back(uint16_t(std::atoi(c.id.c_str())));
        if (!wipe.empty() && !fp) { error = "Fingerabdruck-Sensor ist nicht aktiv"; return false; }
        if (!wipe.empty() && !fp->canDelete()) { error = "Sensor beschaeftigt oder nicht verbunden"; return false; }
        std::vector<people::Credential> removed;
        error = m_model.removePerson(pid, &removed);
        if (m_learn != Learn::None && m_learn_pid == pid) {
            m_learn = Learn::None;
            m_learn_result = "Person geloescht, nichts gespeichert";
        }
        if (m_finger_pid == pid) m_finger_pid = 0;     // a running enrolment ends up unassigned
    } else if (a == "rename_credential") {
        if (!hasType || !id || !label) { error = "Angaben fehlen"; return false; }
        error = m_model.updateCredential(type, id, std::string(label), std::nullopt);
    } else if (a == "set_can_unlock") {
        bool v;
        if (!hasType || !id || !getBool(body, "canUnlock", v)) { error = "Angaben fehlen"; return false; }
        error = m_model.updateCredential(type, id, std::nullopt, v);
    } else if (a == "delete_credential") {
        if (!hasType || !id) { error = "Angaben fehlen"; return false; }
        if (type == CredType::Finger) {
            const std::string cid = people::Model::canonicalId(type, id);
            if (cid.empty() || !m_model.findByCredential(type, cid)) { error = "Eintrag nicht gefunden"; return false; }
            if (!fp || !fp->canDelete()) { error = "Sensor nicht verfuegbar oder beschaeftigt"; return false; }
            wipe.push_back(uint16_t(std::atoi(cid.c_str())));
        }
        error = m_model.removeCredential(type, id);
    } else if (a == "move_credential") {
        if (!hasType || !id || !hasPid) { error = "Angaben fehlen"; return false; }
        error = m_model.moveCredential(type, id, pid);
    } else if (a == "add_tag") {                      // UID typed in by hand
        if (!hasPid || !id) { error = "Angaben fehlen"; return false; }
        error = m_model.addCredential(pid, CredType::Tag, id, label ? label : "Tag", false);
    } else if (a == "learn_finger") {
        if (!hasPid || !m_model.find(pid)) { error = "Person nicht gefunden"; return false; }
        if (!m_model.hasRoom(pid)) { error = "Zu viele Eintraege fuer diese Person"; return false; }
        if (label && *label && !(error = people::Model::checkLabel(label)).empty()) return false;
        if (!fp) { error = "Fingerabdruck-Sensor ist nicht aktiv"; return false; }
        if (!fp->requestEnroll()) { error = "Sensor beschaeftigt oder nicht verbunden"; return false; }
        m_finger_pid = pid;
        m_finger_label = label ? label : "";
        m_learn_result.clear();
        return true;                                   // saved by onFingerEnrolled()
    } else if (a == "learn_tag" || a == "learn_homekey") {
        if (!hasPid || !m_model.find(pid)) { error = "Person nicht gefunden"; return false; }
        if (!m_model.hasRoom(pid)) { error = "Zu viele Eintraege fuer diese Person"; return false; }
        if (label && *label && !(error = people::Model::checkLabel(label)).empty()) return false;
        m_learn = (a == "learn_tag") ? Learn::Tag : Learn::HomeKey;
        m_learn_pid = pid;
        m_learn_label = (label && *label) ? label : (a == "learn_tag" ? "Tag" : "iPhone");
        m_learn_until = esp_timer_get_time() + LEARN_TIMEOUT_US;
        m_learn_result.clear();
        return true;
    } else if (a == "cancel_learn") {
        m_learn = Learn::None;
        m_learn_result.clear();
        return true;
    } else if (a == "pair_sensor") {
        if (m_unreadable) { error = UNREADABLE; return false; }
        if (!fp || !fp->requestPair()) { error = "Sensor nicht verfuegbar oder beschaeftigt"; return false; }
        return true;                                   // assignments are dropped by onFingerSlots()
    } else if (a == "delete_all_fingers") {
        if (!fp || !fp->canDeleteAll()) { error = "Sensor nicht verfuegbar oder beschaeftigt"; return false; }
        wipeAll = true;
        std::vector<uint16_t> none;
        m_model.pruneFingers(none);
    } else {
        error = "Unbekannte Aktion";
        return false;
    }

    if (!error.empty()) return false;
    if (!saveOrRestore(std::move(before))) {
        error = m_unreadable ? UNREADABLE : SAVE_FAILED;
        return false;
    }
    // Only now: a finger that is gone from the sensor cannot be brought back by a retry.
    if ((wipeAll && !fp->requestDeleteAll()) || (!wipe.empty() && !fp->requestDelete(wipe))) {
        error = STILL_IN_SENSOR;
        return false;
    }
    return true;
}
