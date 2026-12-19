// engine/platform/cancellable_sleep.c: see cancellable_sleep.h.
#include "platform/cancellable_sleep.h"

#include <time.h>

#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread/qos.h>
#endif

void morns_sleeper_init(morns_sleeper* s) {
    pthread_mutex_init(&s->lock, NULL);
#ifdef __APPLE__
    pthread_cond_init(&s->cond, NULL);
#else
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&s->cond, &a);
    pthread_condattr_destroy(&a);
#endif
    s->gen = 0;
}

uint64_t morns_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

uint64_t morns_sleeper_gen(morns_sleeper* s) {
    pthread_mutex_lock(&s->lock);
    uint64_t g = s->gen;
    pthread_mutex_unlock(&s->lock);
    return g;
}

bool morns_sleep_until(morns_sleeper* s, uint64_t gen, uint64_t deadline_ns) {
    pthread_mutex_lock(&s->lock);
    while (s->gen == gen) {
        const uint64_t now = morns_monotonic_ns();
        if (now >= deadline_ns)
            break;
#ifdef __APPLE__
        // macOS has no monotonic condattr: wait relative, and re-check the
        // monotonic deadline after every wake (spurious or early).
        const uint64_t rel = deadline_ns - now;
        struct timespec ts = {(time_t)(rel / 1000000000u), (long)(rel % 1000000000u)};
        pthread_cond_timedwait_relative_np(&s->cond, &s->lock, &ts);
#else
        struct timespec ts = {(time_t)(deadline_ns / 1000000000u),
                              (long)(deadline_ns % 1000000000u)};
        pthread_cond_timedwait(&s->cond, &s->lock, &ts);
#endif
    }
    const bool reached = s->gen == gen;
    pthread_mutex_unlock(&s->lock);
    return reached;
}

uint64_t morns_sleeper_cancel_locked(morns_sleeper* s) {
    s->gen++;
    pthread_cond_broadcast(&s->cond);
    return s->gen;
}

uint64_t morns_sleeper_cancel(morns_sleeper* s) {
    pthread_mutex_lock(&s->lock);
    uint64_t g = morns_sleeper_cancel_locked(s);
    pthread_mutex_unlock(&s->lock);
    return g;
}

int morns_thread_set_timer_priority(void) {
#ifdef __APPLE__
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    // Aperiodic: up to 0.2 ms of work, done within 1 ms of waking.
    const uint64_t us = 1000u * tb.denom / tb.numer; // mach ticks per microsecond
    thread_time_constraint_policy_data_t p = {
        .period = 0,
        .computation = (uint32_t)(200 * us),
        .constraint = (uint32_t)(1000 * us),
        .preemptible = 1,
    };
    kern_return_t kr =
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    return kr == KERN_SUCCESS ? 0 : -1;
#else
    return -1;
#endif
}

int morns_thread_attr_set_timer_qos(pthread_attr_t* attr) {
#ifdef __APPLE__
    return pthread_attr_set_qos_class_np(attr, QOS_CLASS_USER_INTERACTIVE, 0) == 0 ? 0 : -1;
#else
    (void)attr;
    return -1;
#endif
}
