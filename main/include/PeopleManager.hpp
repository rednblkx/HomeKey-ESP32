#pragma once

#include "FingerprintManager.hpp"
#include "PeopleModel.hpp"
#include "app_event_loop.hpp"
#include "cJSON.h"
#include <atomic>
#include <cstdint>
#include <deque>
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

    /** Loads the model and subscribes to NFC events. instance() returns this object only afterwards. */
    void begin();
    /** Registers the callbacks. Call before FingerprintManager::begin(). */
    void bindFingerprint(FingerprintManager& fp);
    /** Makes the sensor available to the web API. Call only after begin() succeeded. */
    void setFingerprint(FingerprintManager* fp) { m_fp = fp; }
    /** Call before begin(). */
    void registerUnlockCallback(UnlockFn fn) { m_unlock = std::move(fn); }

    /** Decision for a matched finger. Only slots assigned to an enabled person unlock. */
    bool authorizeFinger(uint16_t slot, std::string& who);

    enum class HomeKeyTap : uint8_t { Denied, Allowed, Learned };
    /** Reader side, called once per authenticated tap. While learning, the device is stored here and the
     *  tap must NOT be published, otherwise the lock would toggle as well. */
    HomeKeyTap handleHomeKeyTap(const std::vector<uint8_t>& endpointId);
    /** Reader side, called for every generic tag. Returns true when the tag was just learned: do not publish it. */
    bool learnTag(const std::vector<uint8_t>& uid);
    /** Home Key decision: only endpoints assigned to an enabled person unlock. */
    bool authorizeHomeKey(const std::vector<uint8_t>& endpointId);
    /** Publishes an accepted Home Key tap. `opens`: this tap unlocks (it may also lock, a tap toggles). */
    void reportHomeKey(const std::vector<uint8_t>& endpointId, bool opens);

    /** Call regularly. Once the clock is set, reports the accesses made without a clock as PERSON_LOG with
     *  their real time. Waits up to a minute for `mqttReady`. */
    void reportUndated(bool mqttReady);

    /** Full state for the web UI. `canModify` tells the UI whether write actions are permitted. */
    std::string listJson(bool canModify);
    /** Executes one action from the web UI. Returns true on success; otherwise `error` is set. */
    bool handleAction(cJSON* body, std::string& error);

private:
    static constexpr const char* TAG = "PeopleManager";
    static constexpr int64_t LEARNED_GRACE_US = 15LL * 1000 * 1000;   // longer than the 10 s after which the reader drops a resting phone
    static constexpr int64_t LEARN_TIMEOUT_US = 30LL * 1000 * 1000;
    enum class Learn : uint8_t { None, Tag, HomeKey };   // fingers are tracked via m_finger_pid

    void load();
    /** Caller holds m_mx. False = nothing was stored; roll back or set m_dirty. */
    [[nodiscard]] bool save();
    bool saveOrRestore(people::Model&& before);    // caller holds m_mx
    void expireLearn();                            // caller holds m_mx
    void onNfcTap(const uint8_t* data, size_t size);
    bool onFingerEnrolled(uint16_t slot, bool viaButton);
    bool isFingerAllowed(uint16_t slot) const;
    bool onFingerSlots(const std::vector<uint16_t>& slots);
    std::optional<FingerprintManager::Token> loadToken() const;
    bool neverPaired() const;
    bool saveToken(const FingerprintManager::Token& token);
    void publishAccess(const std::string& person, const char* method, const std::string& label, bool allowed, bool opens);

    mutable std::mutex m_mx;
    people::Model m_model;
    bool m_unreadable = false;       // stored people could not be read: never overwrite them
    bool m_dirty = false;            // m_model holds changes that could not be stored yet
    std::atomic<FingerprintManager*> m_fp{nullptr};
    UnlockFn m_unlock;

    Learn m_learn = Learn::None;
    uint16_t m_finger_pid = 0;       // separate from m_learn_pid: a tag may be learned meanwhile
    std::string m_finger_label;
    std::string m_learned_hk;        // just learned device, ignored for a moment
    int64_t m_learned_hk_until = 0;
    uint16_t m_learn_pid = 0;
    std::string m_learn_label;
    int64_t m_learn_until = 0;
    std::string m_learn_result;

    struct Undated { std::string person, method, label; bool allowed; int64_t at; };   // at: esp_timer time
    static constexpr size_t MAX_UNDATED = 32;
    std::mutex m_undated_mx;
    std::deque<Undated> m_undated;
    int64_t m_undated_wait = 0;

    AppEventLoop::SubscriptionHandle m_nfc_sub;
    static std::atomic<PeopleManager*> s_instance;
};
