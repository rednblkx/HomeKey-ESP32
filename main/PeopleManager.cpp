#include "PeopleManager.hpp"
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

PeopleManager* PeopleManager::s_instance = nullptr;

namespace {
constexpr const char* NVS_NS = "people";
constexpr const char* NVS_KEY = "db";
constexpr const char* UNASSIGNED = "Nicht zugeordnet";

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

PeopleManager::PeopleManager() { s_instance = this; }
PeopleManager::~PeopleManager() {
    if (s_instance == this) s_instance = nullptr;
}
PeopleManager* PeopleManager::instance() { return s_instance; }

// ---------------------------------------------------------------- persistence

void PeopleManager::load() {
    std::lock_guard<std::mutex> lock(m_mx);
    nvs_handle handle;
    if (nvs_open(NVS_NS, NVS_READONLY, &handle) != ESP_OK) return;
    size_t len = 0;
    if (nvs_get_blob(handle, NVS_KEY, nullptr, &len) == ESP_OK && len > 0 && len < 16384) {
        std::string text(len, '\0');
        if (nvs_get_blob(handle, NVS_KEY, text.data(), &len) == ESP_OK) {
            text.resize(len);
            if (!m_model.parse(text)) ESP_LOGE(TAG, "Stored people data is corrupt, starting empty.");
        }
    }
    nvs_close(handle);
    ESP_LOGI(TAG, "Loaded %u people.", (unsigned)m_model.all().size());
}

void PeopleManager::save() {
    const std::string text = m_model.serialize();
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &handle);
    if (err != ESP_OK) { ESP_LOGE(TAG, "NVS open failed: %d", err); return; }
    err = nvs_set_blob(handle, NVS_KEY, text.data(), text.size());
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) ESP_LOGE(TAG, "Saving people failed: %d", err);
}

uint16_t PeopleManager::unassignedPid() {
    for (const auto& p : m_model.all())
        if (p.name == UNASSIGNED) return p.pid;
    uint16_t pid = 0;
    m_model.addPerson(UNASSIGNED, &pid);
    m_model.setEnabled(pid, false);   // nothing unlocks until it is assigned to a real person
    return pid;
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
}

void PeopleManager::attachFingerprint(FingerprintManager* fp) {
    m_fp = fp;
    if (!fp) return;
    fp->registerEnrolledCallback([this](uint16_t slot) { onFingerEnrolled(slot); });
    fp->registerSlotsCallback([this](const std::vector<uint16_t>& s) { onFingerSlots(s); });
}

// ---------------------------------------------------------------- fingers

void PeopleManager::onFingerEnrolled(uint16_t slot) {
    std::lock_guard<std::mutex> lock(m_mx);
    const std::string id = std::to_string(slot);
    uint16_t pid = m_learn_finger ? m_learn_pid : 0;
    std::string label = m_learn_finger && !m_learn_label.empty() ? m_learn_label : "Finger " + id;
    m_learn_finger = false;
    if (!m_model.find(pid)) pid = unassignedPid();   // started with the board button, or person was deleted meanwhile
    std::string err = m_model.addCredential(pid, CredType::Finger, id, label, true);
    if (!err.empty()) {
        // Slot already known to some person: keep that assignment.
        ESP_LOGW(TAG, "Could not assign finger %u: %s", slot, err.c_str());
    }
    save();
}

void PeopleManager::onFingerSlots(const std::vector<uint16_t>& slots) {
    std::lock_guard<std::mutex> lock(m_mx);
    bool changed = m_model.pruneFingers(slots) > 0;
    for (uint16_t slot : slots) {
        const std::string id = std::to_string(slot);
        if (m_model.findByCredential(CredType::Finger, id)) continue;
        std::string err = m_model.addCredential(unassignedPid(), CredType::Finger, id, "Finger " + id, true);
        if (err.empty()) changed = true;
    }
    if (changed) save();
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
    publishAccess(who, "finger", label, allowed);
    if (!allowed) ESP_LOGW(TAG, "Finger %u of '%s' is blocked.", slot, who.c_str());
    return allowed;
}

// ---------------------------------------------------------------- NFC tags and Home Key

bool PeopleManager::allowHomeKeyTap(const std::vector<uint8_t>& endpointId) {
    {
        std::lock_guard<std::mutex> lock(m_mx);
        expireLearn();
        if (m_learn == Learn::HomeKey) return true;
    }
    return authorizeHomeKey(endpointId);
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

void PeopleManager::onNfcTap(const uint8_t* data, size_t size) {
    if (size == 0 || data == nullptr) return;
    std::span<const uint8_t> payload(data, size);
    std::error_code ec;
    NfcEvent ev = alpaca::deserialize<NfcEvent>(payload, ec);
    if (ec) return;

    CredType type;
    std::string id;
    if (ev.type == TAG_TAP) {
        EventTagTap t = alpaca::deserialize<EventTagTap>(ev.data, ec);
        if (ec) return;
        type = CredType::Tag;
        id = people::Model::toHex(t.uid);
    } else if (ev.type == HOMEKEY_TAP) {
        EventHKTap h = alpaca::deserialize<EventHKTap>(ev.data, ec);
        if (ec || !h.status) return;
        type = CredType::HomeKey;
        id = people::Model::toHex(h.endpointId);
    } else {
        return;
    }

    std::string who, label;
    bool known = false, allowed = false;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        expireLearn();
        const Learn want = (type == CredType::Tag) ? Learn::Tag : Learn::HomeKey;
        if (m_learn == want) {
            const bool canUnlock = (type == CredType::HomeKey);   // tags start blocked, see class comment
            std::string err = m_model.addCredential(m_learn_pid, type, id, m_learn_label, canUnlock);
            m_learn = Learn::None;
            m_learn_result = err.empty() ? (type == CredType::Tag ? "Tag gespeichert" : "Home Key gespeichert") : err;
            if (err.empty()) save();
            return;
        }
        const people::Credential* c = nullptr;
        const people::Person* p = m_model.findByCredential(type, id, &c);
        if (p) {
            known = true;
            who = p->name;
            label = c->label;
            allowed = p->enabled && c->canUnlock;
        }
    }
    if (!known) return;
    publishAccess(who, typeName(type), label, allowed);
    if (type == CredType::Tag && allowed && m_unlock) m_unlock(who, "tag");
}

void PeopleManager::publishAccess(const std::string& person, const char* method, const std::string& label, bool allowed) {
    EventPersonAccess e{.person = person, .method = method, .label = label, .allowed = allowed};
    std::vector<uint8_t> d;
    alpaca::serialize(e, d);
    AppEventLoop::publish(PEOPLE_EVENT, PERSON_ACCESS, d.data(), d.size());
}

// ---------------------------------------------------------------- web API

std::string PeopleManager::listJson(bool canModify) {
    FingerprintManager::Status fs;
    if (m_fp) fs = m_fp->status();

    std::lock_guard<std::mutex> lock(m_mx);
    expireLearn();
    auto root = JsonBuilder::object();
    root.addBool("success", true).addBool("canModify", canModify).addBool("fingerprintAvailable", m_fp != nullptr);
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

    std::lock_guard<std::mutex> lock(m_mx);
    expireLearn();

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
        // Make sure the sensor can accept the deletions before touching the model.
        std::vector<uint16_t> slots;
        for (const auto& c : p->creds)
            if (c.type == CredType::Finger) slots.push_back(uint16_t(std::atoi(c.id.c_str())));
        if (!slots.empty() && !m_fp) { error = "Fingerabdruck-Sensor ist nicht aktiv"; return false; }
        for (uint16_t s : slots) {
            if (!m_fp->requestDelete(s)) { error = "Sensor ist beschaeftigt, bitte kurz warten"; return false; }
        }
        std::vector<people::Credential> removed;
        error = m_model.removePerson(pid, &removed);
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
            if (!m_fp || !m_fp->requestDelete(uint16_t(std::atoi(cid.c_str())))) {
                error = "Sensor nicht verfuegbar oder beschaeftigt";
                return false;
            }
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
        if (!m_fp) { error = "Fingerabdruck-Sensor ist nicht aktiv"; return false; }
        if (!m_fp->requestEnroll()) { error = "Sensor ist beschaeftigt"; return false; }
        m_learn_finger = true;
        m_learn_pid = pid;
        m_learn_label = label ? label : "";
        m_learn_result.clear();
        return true;                                   // saved by onFingerEnrolled()
    } else if (a == "learn_tag" || a == "learn_homekey") {
        if (!hasPid || !m_model.find(pid)) { error = "Person nicht gefunden"; return false; }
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
    } else if (a == "delete_all_fingers") {
        if (!m_fp || !m_fp->requestDeleteAll()) { error = "Sensor nicht verfuegbar oder beschaeftigt"; return false; }
        std::vector<uint16_t> none;
        m_model.pruneFingers(none);
    } else {
        error = "Unbekannte Aktion";
        return false;
    }

    if (!error.empty()) return false;
    save();
    return true;
}
