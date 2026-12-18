// Cross-process wake and timed wait on a 32-bit word in shared memory (ticket #71).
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

// mach_absolute_time ticks <-> nanoseconds.
uint64_t ticks_to_ns(uint64_t ticks) noexcept [[clang::nonblocking]];
uint64_t ns_to_ticks(uint64_t ns) noexcept [[clang::nonblocking]];

} // namespace morns::bridge
