// engine/rt/input_hook.c: input:morns's audio-thread hook; see input_hook.h.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py),
// built with -Werror=function-effects.
#include "rt/input_hook.h"

#include <mach/semaphore.h>
#include <stdatomic.h>

#include "rt/audio_loop.h"

static semaphore_t g_sem;
static _Atomic int64_t g_next_due = INT64_MAX;
static _Atomic int64_t g_signalled_due = INT64_MIN; // due value last signalled
static _Atomic int64_t g_unhandled_due = INT64_MAX;

void morns_input_hook_set_semaphore(semaphore_t sem) [[clang::nonblocking]] {
    g_sem = sem;
}

void morns_input_hook_set_next_due(int64_t due) [[clang::nonblocking]] {
    atomic_store_explicit(&g_next_due, due, memory_order_release);
}

void morns_input_hook_set_unhandled_due(int64_t due) [[clang::nonblocking]] {
    atomic_store_explicit(&g_unhandled_due, due, memory_order_release);
}

int64_t morns_input_hook_unhandled_due(void) [[clang::nonblocking]] {
    return atomic_load_explicit(&g_unhandled_due, memory_order_acquire);
}

// Suppression: semaphore_signal is a Mach trap that takes kernel wait-queue
// locks but never allocates, waits on a user-space lock or blocks the caller;
// waking a worker this way is the usual practice on Core Audio threads.
// clang cannot see that, so the effect check is off for this one call.
static void wake(void) [[clang::nonblocking]] {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
    semaphore_signal(g_sem);
#pragma clang diagnostic pop
}

void morns_input_hook_block(void* ctx, int64_t frame) [[clang::nonblocking]] {
    (void)ctx;
    // Due by the end of this block: wake the delivery thread once for this
    // due value (it then waits for the counter to pass the block boundary).
    // Keyed on the due value, not a flag, so a new due published while an
    // older one is being signalled still gets its own wake.
    const int64_t due = atomic_load_explicit(&g_next_due, memory_order_acquire);
    if (due > frame + MORNS_AUDIO_BLOCK)
        return;
    int64_t seen = atomic_load_explicit(&g_signalled_due, memory_order_relaxed);
    if (seen != due &&
        atomic_compare_exchange_strong_explicit(&g_signalled_due, &seen, due, memory_order_relaxed,
                                                memory_order_relaxed))
        wake();
}
