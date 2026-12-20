// Shared layout and helpers for bridge-host and bridge-engine (tickets #71-#73).
// A bench-only stand-in for the real protocol (engine/bridge/protocol.h, M1):
// one request word the host bumps, one reply word the engine answers on, each
// woken with the mechanism under test (engine/bridge/wake.h).
#pragma once

#include <bridge/wake.h>

#include <atomic>
#include <cstdint>
#include <mach/mach.h>
#include <mach/thread_policy.h>

namespace morns::bench {

constexpr uint32_t kMagic = 0x6d726e62;       // "mrnb"
constexpr int kEngineBlock = 64;              // engine frames per block (ADR 0005)
constexpr int kMaxEngineBlocks = 16;          // per wake: host blocks up to 1024 frames
constexpr uint32_t kMaxPrewakeSamples = 8192; // prewake cause samples kept per scenario

enum EngineState : uint32_t { kBooting = 0, kReady = 1, kFailed = 2 };

// The engine's own work interval (tickets #73, #74; ADR 0028):
// kWiOn joins it and starts/finishes it around every wake (DESIGN §5.2 before
// ADR 0028), kWiJoin joins it and never starts or finishes it (ADR 0028).
enum WorkInterval : uint32_t { kWiOff = 0, kWiOn = 1, kWiJoin = 2 };

struct Region {
    uint32_t magic;
    uint32_t host_frames;   // frames per host block
    uint64_t period_ticks;  // engine wake period in mach ticks (the host period, or
                            // a whole engine block's when host blocks are smaller)
    uint32_t engine_blocks; // 64-frame blocks the engine runs per wake
    uint32_t work_interval; // WorkInterval: off, on (join + start/finish per wake), join only
    uint64_t budget_ticks;  // the host's reply budget, for the interval's deadline
    uint32_t stall_at;      // test hook: engine stalls before answering this sequence (0: never)
    uint32_t stall_ms;      // test hook: for this long
    uint32_t crash_at;      // test hook: engine _exit(3)s on this sequence (0: never)
    uint32_t mechanism;     // morns::bridge::Mechanism under test
    uint64_t spin_ticks;    // spin: hard bound on each spin before the blocking fallback
    uint64_t lead_ticks;    // prewake (ticket #130): L, wake this long before the prediction
    uint64_t prewake_spin_ticks; // prewake: S, hard bound on the engine's pre-wake spin
    // Each wake word on its own cache line (Apple Silicon lines are 128 bytes).
    // mach_sem: semaphore 0 wakes `request`, semaphore 1 wakes `reply` (handed
    // to the engine at spawn, morns::bridge::adopt_semaphores).
    morns::bridge::SharedChannel request; // sequence of the latest host block
    morns::bridge::SharedChannel reply;   // sequence the engine last answered
    // Host -> engine: mach_absolute_time of the latest request, stored before
    // the request word (the interval's start; deadline = start + budget_ticks).
    alignas(128) std::atomic<uint64_t> request_time;
    alignas(128) std::atomic<uint32_t> state; // EngineState (always os_sync)
    std::atomic<uint32_t> stop;               // host -> engine: exit
    std::atomic<uint32_t> answered;           // engine: replies sent
    std::atomic<uint32_t> wake_errors;        // engine: wake_one failures
    std::atomic<uint32_t> skipped;   // engine: requests superseded before it saw them (lateness)
    std::atomic<uint32_t> fallbacks; // engine, spin: requests whose wait blocked after the spin
    std::atomic<uint32_t> intervals; // engine: work intervals started and finished cleanly
    std::atomic<uint32_t> interval_errors; // engine: os_workgroup_interval_start/finish failures
    std::atomic<uint32_t> joined;          // engine: 1 once it has joined its work interval
    // prewake (ticket #130), per answered request: which phase saw it
    // (fallbacks above counts the blocking fallback), and the total spin time.
    std::atomic<uint32_t> prewake_early;     // during the timed wait, before the pre-wake
    std::atomic<uint32_t> prewake_hits;      // during the spin
    std::atomic<uint64_t> prewake_spin_sum;  // ticks spent spinning, every wait
    std::atomic<uint32_t> prewake_overslept; // early, but the request came after predicted - L
    // Cause samples (ticket #130 review), the first kMaxPrewakeSamples of each;
    // the engine writes, the host reads after the engine has exited.
    // pred_err: request time - predicted, per answered request with a prediction.
    // late_lb: how long past predicted - L the timed wait still held the thread,
    // per wait that slept toward the pre-wake: exact when the timer ended it
    // (spin start - (predicted - L)), a lower bound when the request came first
    // (request time - (predicted - L)).
    std::atomic<uint32_t> pred_err_n;
    std::atomic<uint32_t> late_lb_n;
    int64_t pred_err[kMaxPrewakeSamples];
    uint64_t late_lb[kMaxPrewakeSamples];
    alignas(128) float out[2][kMaxEngineBlocks * kEngineBlock]; // stub output, 2 channels
};

constexpr size_t kRegionBytes = (sizeof(Region) + 16383) & ~size_t{16383};

// Make the calling thread a time-constraint (real-time) thread, as CoreAudio
// does for IO threads. ADR 0021: p99 47 µs with it, 482 µs without.
// Both values must fit in uint32 (checked by bridge-host when it parses options).
inline bool make_time_constraint(uint64_t period_ticks, uint64_t computation_ticks) {
    if (period_ticks > UINT32_MAX || computation_ticks > UINT32_MAX)
        return false;
    thread_time_constraint_policy_data_t p{};
    p.period = static_cast<uint32_t>(period_ticks);
    p.computation = static_cast<uint32_t>(computation_ticks);
    p.constraint = static_cast<uint32_t>(period_ticks);
    p.preemptible = 1;
    mach_port_t self = mach_thread_self();
    kern_return_t kr = thread_policy_set(self, THREAD_TIME_CONSTRAINT_POLICY,
                                         reinterpret_cast<thread_policy_t>(&p),
                                         THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    mach_port_deallocate(mach_task_self(), self);
    return kr == KERN_SUCCESS;
}

} // namespace morns::bench
