// Cross-process wake and timed wait (ticket #71); API notes in wake.h.
#include "wake.h"

#include <cerrno>
#include <mach/mach_time.h>
#include <os/os_sync_wait_on_address.h>

namespace morns::bridge {

namespace {

// mach_timebase_info reads constants from the commpage (no syscall), but it is
// not annotated, so cache it once per process outside any RT path.
struct Timebase {
    uint32_t numer = 0;
    uint32_t denom = 0;
    Timebase() noexcept {
        mach_timebase_info_data_t tb{};
        mach_timebase_info(&tb);
        numer = tb.numer;
        denom = tb.denom;
    }
};
// Set during dynamic init, before main: do not convert times from another TU's
// static initializers.
const Timebase g_timebase;

} // namespace

uint64_t ticks_to_ns(uint64_t ticks) noexcept [[clang::nonblocking]] {
    return static_cast<uint64_t>((static_cast<__uint128_t>(ticks) * g_timebase.numer) /
                                 g_timebase.denom);
}

uint64_t ns_to_ticks(uint64_t ns) noexcept [[clang::nonblocking]] {
    return static_cast<uint64_t>((static_cast<__uint128_t>(ns) * g_timebase.denom) /
                                 g_timebase.numer);
}

int wake_one(std::atomic<uint32_t>* word) noexcept [[clang::nonblocking]] {
    // A kernel call that wakes a waiter; it never blocks the caller.
    int rc;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
    rc = os_sync_wake_by_address_any(word, sizeof(uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
    if (rc < 0 && errno == ENOENT)
        rc = 0; // nobody waiting yet: the waiter will see the new value
#pragma clang diagnostic pop
    return rc < 0 ? -1 : 0;
}

WaitResult wait_while_equal_until(std::atomic<uint32_t>* word, uint32_t expected,
                                  uint64_t deadline_ticks) noexcept [[clang::blocking]] {
    for (;;) {
        if (word->load(std::memory_order_acquire) != expected)
            return WaitResult::changed;
        if (mach_absolute_time() >= deadline_ticks)
            return WaitResult::timed_out;
        int rc = os_sync_wait_on_address_with_deadline(word, expected, sizeof(uint32_t),
                                                       OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                                       OS_CLOCK_MACH_ABSOLUTE_TIME, deadline_ticks);
        if (rc >= 0)
            continue; // woken (or already different): re-check the word
        switch (errno) {
        case ETIMEDOUT:
            return word->load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                     : WaitResult::timed_out;
        case EINTR:
        case EFAULT:
        case ENOMEM:
            continue; // spurious or transient early return: retry until the deadline
        default:
            return WaitResult::error;
        }
    }
}

WaitResult wait_while_equal(std::atomic<uint32_t>* word, uint32_t expected,
                            uint64_t timeout_ns) noexcept [[clang::blocking]] {
    return wait_while_equal_until(word, expected, mach_absolute_time() + ns_to_ticks(timeout_ns));
}

} // namespace morns::bridge
