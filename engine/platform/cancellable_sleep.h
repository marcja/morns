// engine/platform/cancellable_sleep.h: absolute-deadline sleeps on
// CLOCK_MONOTONIC that another thread can cut short (ticket #112). Upstream
// metros sleep in clock_nanosleep and stop through pthread_cancel; on macOS
// the sleep is mach_wait_until, which is not a cancellation point (DESIGN
// §5.4, Timing), so a stopped metro would tick once more. Here each sleeper is
// a mutex and condition variable with a generation count: a sleep ends at its
// deadline or as soon as the generation moves on.
// Belongs here: the sleeper, the monotonic clock in ns, timer-thread priority.
// Not here: what the timers do (-> matron/metro.c, matron/clocks/).
#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct morns_sleeper {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint64_t gen; // bumped by morns_sleeper_cancel; guarded by lock
} morns_sleeper;

void morns_sleeper_init(morns_sleeper* s);

// CLOCK_MONOTONIC in nanoseconds.
uint64_t morns_monotonic_ns(void);

// The current generation, read under the lock.
uint64_t morns_sleeper_gen(morns_sleeper* s);

// Sleeps until CLOCK_MONOTONIC reaches deadline_ns or the sleeper's
// generation is no longer `gen`. Returns true at the deadline, false when
// cancelled. A deadline in the past returns at once.
bool morns_sleep_until(morns_sleeper* s, uint64_t gen, uint64_t deadline_ns);

// Bumps the generation and wakes every sleep on it; returns the new
// generation. The _locked form is for callers holding s->lock.
uint64_t morns_sleeper_cancel(morns_sleeper* s);
uint64_t morns_sleeper_cancel_locked(morns_sleeper* s);

// Gives the calling thread time-constraint (real-time) scheduling, for a
// timer thread that must wake within one audio block even on a loaded
// machine (the clock scheduler). Its work per wake must stay short. Returns
// 0, or -1 if the policy could not be set (the thread keeps running).
int morns_thread_set_timer_priority(void);

// Sets the user-interactive QoS class on thread attributes, for timer threads
// that run often and briefly (metros): macOS then applies little timer
// leeway and schedules them ahead of default-QoS work. Returns 0, or -1.
int morns_thread_attr_set_timer_qos(pthread_attr_t* attr);

#ifdef __cplusplus
}
#endif
