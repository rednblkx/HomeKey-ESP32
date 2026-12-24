#pragma once
#include <cstdint>

/**
 * Counts failed boots across software restarts (keep it in RTC_NOINIT memory). After a power cut the
 * memory holds random data, which the check value detects.
 */
struct BootRetry {
    static constexpr uint32_t MAX_RESTARTS = 2;
    uint32_t count;
    uint32_t check;

    /** @return true: restart and try again, false: tried often enough. */
    bool failed() {
        if (check != ~count || count > MAX_RESTARTS) count = 0;
        const bool again = count < MAX_RESTARTS;
        if (again) ++count;
        check = ~count;
        return again;
    }
    void succeeded() { count = 0; check = ~count; }
};
