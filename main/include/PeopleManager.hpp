#pragma once

#include "FingerprintManager.hpp"
#include "PeopleModel.hpp"
#include "app_event_loop.hpp"
#include "cJSON.h"
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

/**
 * @class PeopleManager
 * @brief Groups credentials (fingers, NFC tags, Home Key endpoints) into people and decides who may unlock.
 *
 * - Persists the model in NVS (namespace "people").
 * - Fingers: enrolled through FingerprintManager; slots are kept in sync with the sensor.
 * - NFC tags: unlock only when the tag is assigned to an enabled person AND its "canUnlock" flag is set
 *   (new tags start with canUnlock = false because a UID can be copied).
 * - Home Key: only endpoints assigned to an enabled person unlock (checked in LockManager).
 * - One web endpoint pair (GET list / POST action) drives everything, see handleAction().
 */
class PeopleManager {
public:
    using UnlockFn = std::function<void(const std::string& person, const char* method)>;

    PeopleManager();
    ~PeopleManager();
    static PeopleManager* instance();

    /** Loads the model and subscribes to NFC events. */
    void begin();
    void attachFingerprint(FingerprintManager* fp);
    void registerUnlockCallback(UnlockFn fn) { m_unlock = std::move(fn); }

    /** Decision for a matched finger. Only slots assigned to an enabled person unlock. */
    bool authorizeFinger(uint16_t slot, std::string& who);

    /** Reader side: lets a Home Key tap through when the endpoint is allowed OR a Home Key is currently being learned. */
    bool allowHomeKeyTap(const std::vector<uint8_t>& endpointId);
    /** Home Key decision: only endpoints assigned to an enabled person unlock. */
    bool authorizeHomeKey(const std::vector<uint8_t>& endpointId);

    /** Full state for the web UI. `canModify` tells the UI whether write actions are permitted. */
    std::string listJson(bool canModify);
    /** Executes one action from the web UI. Returns true on success; otherwise `error` is set. */
    bool handleAction(cJSON* body, std::string& error);

private:
    static constexpr const char* TAG = "PeopleManager";
    static constexpr int64_t LEARN_TIMEOUT_US = 30LL * 1000 * 1000;
    enum class Learn : uint8_t { None, Tag, HomeKey };   // fingers are tracked via m_learn_finger

    void load();
    void save();                                   // caller holds m_mx
    uint16_t unassignedPid();                      // caller holds m_mx
    void expireLearn();                            // caller holds m_mx
    void onNfcTap(const uint8_t* data, size_t size);
    void onFingerEnrolled(uint16_t slot);
    void onFingerSlots(const std::vector<uint16_t>& slots);
    void publishAccess(const std::string& person, const char* method, const std::string& label, bool allowed);

    mutable std::mutex m_mx;
    people::Model m_model;
    FingerprintManager* m_fp = nullptr;
    UnlockFn m_unlock;

    Learn m_learn = Learn::None;
    bool m_learn_finger = false;
    uint16_t m_learn_pid = 0;
    std::string m_learn_label;
    int64_t m_learn_until = 0;
    std::string m_learn_result;

    AppEventLoop::SubscriptionHandle m_nfc_sub;
    static PeopleManager* s_instance;
};
