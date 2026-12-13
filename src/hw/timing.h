/*
 * RTX Analyzer - small monotonic timing helpers for bit-banged protocols.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <thread>

#if defined(__linux__)
#include <ctime>
#endif

namespace hw {

inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

inline uint64_t now_ms() {
    return now_ns() / 1000000ULL;
}

// Sleeps until an absolute monotonic time. Short waits (< 80 us) spin,
// because the scheduler cannot wake us up that precisely.
inline void sleep_until_ns(uint64_t deadline) {
    constexpr uint64_t kSpinWindow = 80000ULL;
    const uint64_t now = now_ns();
    if (deadline > now + kSpinWindow) {
        const uint64_t wake = deadline - kSpinWindow;
#if defined(__linux__)
        // steady_clock is CLOCK_MONOTONIC on Linux.
        timespec ts{};
        ts.tv_sec = static_cast<time_t>(wake / 1000000000ULL);
        ts.tv_nsec = static_cast<long>(wake % 1000000000ULL);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
#else
        std::this_thread::sleep_for(std::chrono::nanoseconds(wake - now));
#endif
    }
    while (now_ns() < deadline) {
    }
}

inline void delay_ns(uint64_t duration) {
    sleep_until_ns(now_ns() + duration);
}

} // namespace hw
