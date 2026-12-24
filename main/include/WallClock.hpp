#pragma once
#include "esp_timer.h"
#include <atomic>
#include <cstdint>
#include <ctime>

/**
 * Time of day from the time server. "Unknown" is a normal state, nothing may wait for it: the door has to
 * open without a clock. After a day without the server the time counts as unknown again, because the drift
 * could make a fresh command look old.
 */
namespace wallclock {
inline constexpr int64_t TRUST_US = 24LL * 3600 * 1000 * 1000;
inline std::atomic<int64_t> g_syncedAt{0};   // esp_timer time of the last answer, 0 = none since boot

inline void synced() { g_syncedAt = esp_timer_get_time(); }

/** Unix time in seconds, 0 = unknown. */
inline int64_t now() {
    const int64_t at = g_syncedAt;
    if (at == 0 || esp_timer_get_time() - at > TRUST_US) return 0;
    return static_cast<int64_t>(time(nullptr));
}
}  // namespace wallclock
