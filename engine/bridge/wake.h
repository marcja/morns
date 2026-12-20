// Cross-process wake and timed wait on a 32-bit word in shared memory (tickets #71, #72).
//
// The bridge's sanctioned blocking point (DESIGN §5.2, ADR 0021): one side changes
// a word in the shm region and calls wake_one(); the other side blocks in
// wait_while_equal() until the word changes or its budget runs out.
//
// Built on Darwin's futex-style API in <os/os_sync_wait_on_address.h> (macOS 14.4+):
//   - os_sync_wait_on_address_with_deadline(addr, expected, 4, ..._SHARED,
//     OS_CLOCK_MACH_ABSOLUTE_TIME, deadline) atomically compares *addr with expected
//     and blocks only if equal. Returns >= 0 when woken or when the value already
//     differs; -1 with ETIMEDOUT at the deadline; -1 with EINTR, EFAULT or ENOMEM on
//     a spurious or transient early return (the header says EFAULT can be
//     transient under memory pressure), after which the caller re-reads and
//     retries; we retry all three, bounded by the deadline.
//     A deadline of 0 is EINVAL. We use the deadline variant rather than
//     _with_timeout so that retries never stretch the budget.
//   - os_sync_wake_by_address_any(addr, 4, ..._SHARED) wakes one waiter; it
//     returns -1 with ENOENT when nobody waits, which is not an error here.
//   - The SHARED flags are required when the word lives in memory mapped into
//     several processes (shm_open + mmap MAP_SHARED), and both sides must pass
//     the same addr, size and sharedness, or the kernel returns EINVAL.
//   - The word must be aligned to its size. No priority inheritance: the waiter
//     and the waker should both be time-constraint threads (ADR 0021 measured
//     p99 47 µs with, 482 µs without).
// Times are mach_absolute_time ticks; ticks_to_ns/ns_to_ticks convert (valid from
// main on: the timebase is read during static init).
#pragma once

#include <atomic>
#include <cstdint>
#include <mach/mach_types.h>

namespace morns::bridge {

static_assert(sizeof(std::atomic<uint32_t>) == 4 && std::atomic<uint32_t>::is_always_lock_free,
              "the wake word must be a plain lock-free 32-bit word in shared memory");

enum class WaitResult {
    changed,   // the word differs from `expected` (woken, or it already differed)
    timed_out, // the budget ran out and the word still equals `expected`
    error,     // the kernel rejected the call (EINVAL: misaligned or inconsistent use)
};

// Wake one waiter blocked on `word` in another process. Call after storing the
// new value. Returns 0 on success or when nobody was waiting, -1 on error.
int wake_one(std::atomic<uint32_t>* word) noexcept [[clang::nonblocking]];

// Block while `*word == expected`, for at most `timeout_ns`. Returns at once if
// the word already differs. Spurious early returns are retried until the
// deadline. The only blocking call on the bridge's audio path.
// Calling it from [[clang::nonblocking]] RT code: there is deliberately no
// nonblocking wrapper. Each RT call site of the sanctioned wait suppresses the
// effect check locally, so every such site stays visible in a grep:
//   #pragma clang diagnostic push
//   #pragma clang diagnostic ignored "-Wfunction-effects"
//   auto r = morns::bridge::wait_while_equal_until(word, expected, deadline);
//   #pragma clang diagnostic pop
// (Plus the RTSan suppression for the same call, DESIGN §5.2 / §9.2, in M3.)
WaitResult wait_while_equal(std::atomic<uint32_t>* word, uint32_t expected,
                            uint64_t timeout_ns) noexcept [[clang::blocking]];

// Same, with an absolute deadline in mach_absolute_time ticks.
WaitResult wait_while_equal_until(std::atomic<uint32_t>* word, uint32_t expected,
                                  uint64_t deadline_ticks) noexcept [[clang::blocking]];

// ---- Mechanism selection (ticket #72) ----
//
// The bridge's protocol state is always a sequence word in shm; a mechanism only
// decides how a waiter blocks on it and how the other side wakes it. Same
// semantics for all three: notify() after storing a new value; wait_until()
// returns `changed` once the word differs from `expected`, `timed_out` at the
// deadline, `error` if the kernel rejects the call. Spurious wakes are retried.
//   os_sync  : os_sync_wait_on_address / os_sync_wake_by_address_any on the word
//              (the functions above).
//   mach_sem : a Mach semaphore per direction (semaphore_timedwait /
//              semaphore_signal). The host creates both and hands send rights to
//              the engine at spawn (see handoff_semaphores_begin). The waiter
//              flags `sleeping` and notify() signals only when it is set, so
//              counts rarely go stale; one that does (the waiter saw the new word
//              just after flagging) costs one extra loop turn, never a false
//              `changed`, because the waiter re-checks the word.
//   spin     : spin on the word (ARM WFE on an exclusive load, which a write to
//              the line wakes) for at most spin_ticks, then fall back to the
//              os_sync wait. The waiter flags `sleeping` before it blocks, and the
//              notifier only makes the wake syscall when the flag is set
//              (Dekker-style, with seq_cst fences on both sides).
//              spin_ticks must be far below the caller's wait budget (bridge-host
//              rejects more than a quarter of the block period). A spinning
//              waiter that shares a core with its notifier delays it by up to
//              spin_ticks. The bound holds because WFE also wakes on the arm64
//              event stream (the kernel's periodic event; tested in
//              tests/bridge); if an OS release turned it off, WFE would sleep
//              until the line is written.
//
//   prewake  : option E (ADR 0028 follow-up, ticket #130). The waiter predicts
//              when the next request comes (the caller passes it to
//              wait_prewake: last request + host block period), blocks with the
//              flagged os_sync wait until predicted - lead_ticks (L), spins as
//              `spin` does for at most spin_ticks (S), then falls back to the
//              flagged os_sync wait until the deadline. notify() makes the wake
//              syscall only while the waiter flags `sleeping` (as for spin).
//              Through wait_until (no prediction: the host's reply wait) it is
//              exactly spin's wait, so prewake = spin plus the engine pre-wake.
//              Same caveats as spin for S against the budget.
//
// Pitfall for every mechanism: pass the value you already know as `expected`.
// `while (w != n) wait_until(c, w.load(), ...)` loses wakes: if the new value
// lands between the two loads, the wait sleeps for a change that never comes.
// Write `while (w != n) wait_until(c, n - 1, ...)` (or the value you last saw).
enum class Mechanism : uint32_t { os_sync = 0, mach_sem = 1, spin = 2, prewake = 3 };

// Default hard bound on the spin before the blocking fallback.
constexpr uint64_t kDefaultSpinNs = 50'000;

// prewake defaults (ticket #130): S, and L of the swept {25, 50, 100} us.
constexpr uint64_t kDefaultPrewakeSpinNs = 200'000;
constexpr uint64_t kDefaultPrewakeLeadNs = 50'000;

// "os_sync", "mach_sem", "spin", "prewake" (or "?" for an out-of-range value).
const char* mechanism_name(Mechanism m) noexcept;
// Parse a name from mechanism_name(); false (and *out untouched) if unknown.
bool parse_mechanism(const char* name, Mechanism* out) noexcept;

// The shared-memory half of one direction of a wake channel.
struct SharedChannel {
    alignas(128) std::atomic<uint32_t> word{0}; // the sequence word (own cache line)
    std::atomic<uint32_t> sleeping{0}; // spin, mach_sem, prewake: 1 while the waiter blocks
};
// wait_spin reads `word` with an exclusive load through a plain uint32_t*.
static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t) &&
                  alignof(std::atomic<uint32_t>) == alignof(uint32_t),
              "the ldaex in wait_spin needs std::atomic<uint32_t> laid out as uint32_t");

// One process's view of one direction. Plain value; set up off the RT path.
struct Channel {
    Mechanism mechanism = Mechanism::os_sync;
    SharedChannel* shared = nullptr;
    semaphore_t sem = 0;     // mach_sem: this process's name for the semaphore
    uint64_t spin_ticks = 0; // spin, prewake: hard bound on the spin (S), mach ticks
    uint64_t lead_ticks = 0; // prewake: wake this long before the predicted request (L)
};

// Wake the waiter on `c` (call after storing the new word). 0, or -1 on error.
int notify(const Channel& c) noexcept [[clang::nonblocking]];

// Wait while c.shared->word == expected, until `deadline_ticks`. *fell_back (if
// given) is set when the spin mechanism ran out its bound and blocked. On
// `error`, *error_code (if given) gets errno (os_sync, spin) or the
// kern_return_t (mach_sem).
// RT call sites suppress -Wfunction-effects locally, as for wait_while_equal_until.
WaitResult wait_until(const Channel& c, uint32_t expected, uint64_t deadline_ticks,
                      bool* fell_back = nullptr, int* error_code = nullptr) noexcept
    [[clang::blocking]];

// What one wait_prewake did (ticket #130). At most one of early, hit,
// fell_back is set: early if the word changed during the timed wait before the
// pre-wake, hit if during the spin (or just as it ended), fell_back if the wait
// blocked after the spin. None is set when there was no prediction, when the
// deadline passed before the spin, or when the spin ran to the deadline.
struct PrewakeStats {
    uint64_t spin_start = 0; // mach ticks when the spin began (0: no spin)
    uint64_t spin_ticks = 0; // time spent spinning (bounded by c.spin_ticks)
    bool early = false;      // the word changed during the timed wait, before the pre-wake
    bool hit = false;        // the word changed during the spin
    bool fell_back = false;  // the spin ran out and the wait blocked again
};

// Option E on a prewake channel: block until predicted_ticks - c.lead_ticks
// (or the deadline), spin for at most c.spin_ticks, then block until the
// deadline. predicted_ticks == 0 means no prediction (no spin). *stats (if
// given) is reset and filled in. RT call sites suppress -Wfunction-effects
// locally, as for wait_until.
WaitResult wait_prewake(const Channel& c, uint32_t expected, uint64_t predicted_ticks,
                        uint64_t deadline_ticks, PrewakeStats* stats = nullptr,
                        int* error_code = nullptr) noexcept [[clang::blocking]];

// Mach semaphores (mach_sem). Create one owned by this task (count 0); 0 or -1.
int create_semaphore(semaphore_t* out) noexcept;
// Destroy one made by create_semaphore; 0 is ignored.
void destroy_semaphore(semaphore_t sem) noexcept;

// Spawn handoff (host side): make up to 3 semaphores visible to the next child
// this task posix_spawns, then call handoff_semaphores_end() right after
// posix_spawn. Not thread-safe: serialize spawns (why this handoff, in wake.cpp).
int handoff_semaphores_begin(const semaphore_t* sems, uint32_t n) noexcept;
void handoff_semaphores_end() noexcept;
// Spawn handoff (child side): fetch the n semaphores the parent handed over,
// as send rights in this task, then clear this task's registered slots so its
// own children do not inherit them. 0, or -1 if fewer than n arrived.
int adopt_semaphores(semaphore_t* out, uint32_t n) noexcept;

// mach_absolute_time ticks <-> nanoseconds.
uint64_t ticks_to_ns(uint64_t ticks) noexcept [[clang::nonblocking]];
uint64_t ns_to_ticks(uint64_t ns) noexcept [[clang::nonblocking]];

} // namespace morns::bridge
