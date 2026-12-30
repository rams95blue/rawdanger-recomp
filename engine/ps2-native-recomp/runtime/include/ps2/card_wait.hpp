#pragma once

// How long the drawing thread has stood still waiting for the graphics card since the start: for the next screen picture (long while the
// card is still busy with the earlier ones) and for data read back from the card. Always on: two clock reads per wait. The window
// (host/slow_hint.hpp) uses it to tell a slow graphics card from a slow processor; it works on every driver, also on those
// without timestamp queries, where gpu_busy_ms() means nothing.
#include <atomic>
#include <chrono>
#include <cstdint>

namespace ps2::card_wait {

inline std::atomic<std::uint64_t> &total_ns() {
    static std::atomic<std::uint64_t> ns{0};
    return ns;
}

inline double total_seconds() { return static_cast<double>(total_ns().load(std::memory_order_relaxed)) / 1e9; }

struct Scope {
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    Scope() = default;
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
    ~Scope() {
        total_ns().fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count()),
                             std::memory_order_relaxed);
    }
};

// v0.10.64: where the drawing thread's time goes while it hands a picture to the graphics library, always on (a few clock reads a picture):
// the [slow] line and the slow reports print it. Until now only the two waits above were counted, and a thread held in the submit or the
// present looked like one that was neither busy nor waiting.
enum Stage { kFinishing, kSubmitting, kPresenting, kAcquiring, kReadingBack, kSubmitThread, kStages };
inline std::atomic<std::uint64_t> &stage_ns(int stage) {
    static std::atomic<std::uint64_t> ns[kStages] = {};
    return ns[stage];
}
inline const char *stage_name(int stage) {
    static const char *const names[kStages] = {"finish", "submit", "present", "next screen picture", "read-backs", "waiting for the submit thread"};
    return names[stage];
}

}  // namespace ps2::card_wait
