// engine/rt/block_wake.c: the driver's block-wait wake; see block_wake.h.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py),
// built with -Werror=function-effects.
#include "rt/block_wake.h"

#include <mach/semaphore.h>
#include <stdatomic.h>

static _Atomic semaphore_t g_sem; // MACH_PORT_NULL: no wake
static atomic_bool g_waiting;

void morns_block_wake_set_semaphore(semaphore_t sem) [[clang::nonblocking]] {
    atomic_store_explicit(&g_sem, sem, memory_order_release);
}

void morns_block_wake_set_waiting(bool on) [[clang::nonblocking]] {
    atomic_store_explicit(&g_waiting, on, memory_order_release);
}

// Suppression: semaphore_signal is a Mach trap that takes kernel wait-queue
// locks but never allocates, waits on a user-space lock or blocks the caller;
// waking a worker this way is the usual practice on Core Audio threads
// (as rt/input_hook.c). clang cannot see that, so the effect check is off for
// this one call.
static void wake(semaphore_t sem) [[clang::nonblocking]] {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
    semaphore_signal(sem);
#pragma clang diagnostic pop
}

void morns_block_wake_waiter(void) [[clang::nonblocking]] {
    // Exchange, not load: one signal per declared wait (#148), so a waiter
    // that withdrew or already woke never finds stale counts on the semaphore.
    if (!atomic_exchange_explicit(&g_waiting, false, memory_order_acq_rel))
        return;
    const semaphore_t sem = atomic_load_explicit(&g_sem, memory_order_acquire);
    if (sem != MACH_PORT_NULL)
        wake(sem);
}
