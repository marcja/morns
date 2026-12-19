// morns: copy of norns v2.9.4 matron/src/metro.c (ticket #112). Metros stay on
// wall time (CLOCK_MONOTONIC, ADR 0025). Changes: upstream sleeps in
// clock_nanosleep and stops a metro with pthread_cancel; on macOS the sleep is
// not a cancellation point (DESIGN §5.4, Timing), so a stopped metro would
// tick once more. Here each metro sleeps to an absolute deadline on its own
// condition variable (platform/cancellable_sleep.h), and metro_stop bumps the
// metro's generation and signals it. A thread only bangs while its generation
// is current, checked under the metro's lock, so no tick is posted after
// metro_stop returns, and a restart never races the old thread. The sleeper's
// lock replaces the stage and status mutexes. Deadlines count from the
// metro_start call rather than from the thread's first run (upstream), so a
// thread that starts late catches up instead of shifting every tick. Metro
// threads run at the user-interactive QoS class (little timer leeway). Under --fast, metros stay on
// wall time while the counter runs free: the first start of a script metro
// (not the core menu/screen ones) logs a fast-metro-unsupported compat record (gating --fast on
// metros: follow-up).
/*
 * metro.c
 *
 * accurate metros using pthreads and clock_nanosleep.
 */

// std
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// posix / linux
#include <errno.h>
#include <pthread.h>
#include <time.h>

// norns
#include "events.h"
#include "metro.h"

#include "platform/cancellable_sleep.h"
#include "platform/compat_log.h"
#include "platform/time_source.h"

#define MAX_NUM_METROS_OK 36
// morns: PTHREAD_STACK_MIN is 16 KiB on macOS; leave room for event_post.
#define METRO_STACK_SIZE (64 * 1024)

enum { METRO_STATUS_RUNNING, METRO_STATUS_STOPPED };

const int MAX_NUM_METROS = MAX_NUM_METROS_OK;
struct metro {
    int idx;               // metro index
    int status;            // running/stopped status
    double seconds;        // period in seconds
    uint64_t count;        // total iterations ( <=0 -> infinite )
    uint64_t stage;        // current count of iterations
    uint64_t delta;        // current delta (in nsec)
    morns_sleeper sleeper; // morns: lock guards status, stage, count, delta; gen = run
};

struct metro metros[MAX_NUM_METROS_OK];

// morns: what a metro thread runs: its metro and the run generation it owns.
struct metro_run {
    struct metro* t;
    uint64_t gen;
    uint64_t start; // monotonic ns of the metro_start call: the first deadline is a period later
};

//---------------------------
//---- static declarations

static void metro_handle_error(int code, const char* msg) {
    fprintf(stderr, "error code: %d (%s) in \"%s\"\n", code, strerror(code), msg);
}

static void metro_init(struct metro* t, uint64_t gen, uint64_t start);
static void* metro_thread_loop(void* run);
static void metro_bang(struct metro* t);
static void metro_reset(struct metro* t, int stage);
static void metro_cancel(struct metro* t);

//------------------------
//---- extern definitions

void metros_init(void) {
    for (int i = 0; i < MAX_NUM_METROS_OK; i++) {
        morns_sleeper_init(&metros[i].sleeper);
        metros[i].idx = i;
        metros[i].status = METRO_STATUS_STOPPED;
        metros[i].seconds = 1.0;
    }
}

void metro_start(int idx, double seconds, int count, int stage) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        struct metro* t = &metros[idx];
        const uint64_t start = morns_monotonic_ns(); // morns: anchor at the call
        static bool fast_logged = false;             // morns: Lua thread only
        // Script metros only (ids 1-30 in Lua): the menu and screen use 31-36.
        if (morns_time_source_fast() && !fast_logged && idx < 30) {
            fast_logged = true;
            morns_compat_log(
                "fast-metro-unsupported",
                "metros run on wall time; under --fast the sample counter outruns them");
        }
        pthread_mutex_lock(&t->sleeper.lock);
        // morns: a new generation stops any running thread of this metro.
        uint64_t gen = morns_sleeper_cancel_locked(&t->sleeper);
        if (seconds > 0.0) {
            t->seconds = seconds;
        }
        t->delta = (uint64_t)(t->seconds * 1000000000.0);
        t->count = count;
        t->idx = idx;
        metro_reset(t, stage);
        t->status = METRO_STATUS_RUNNING;
        pthread_mutex_unlock(&t->sleeper.lock);
        metro_init(t, gen, start);
    } else {
        fprintf(stderr, "invalid metro index, not added. max count of metros is %d\n",
                MAX_NUM_METROS_OK);
    }
}

void metro_stop(int idx) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        pthread_mutex_lock(&(metros[idx].sleeper.lock));
        if (metros[idx].status == METRO_STATUS_STOPPED) {
            ; // nothing to do
        } else {
            metro_cancel(&metros[idx]);
        }
        pthread_mutex_unlock(&(metros[idx].sleeper.lock));
    } else {
        fprintf(stderr, "metro_stop(): invalid metro index, max count of metros is %d\n",
                MAX_NUM_METROS_OK);
    }
}

void metro_set_time(int idx, float sec) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        pthread_mutex_lock(&(metros[idx].sleeper.lock));
        metros[idx].seconds = sec;
        metros[idx].delta = (uint64_t)(sec * 1000000000.0);
        pthread_mutex_unlock(&(metros[idx].sleeper.lock));
    }
}

//------------------------
//---- static definitions

// morns: called with the metro's lock held.
static void metro_reset(struct metro* t, int stage) {
    if (stage > 0) {
        t->stage = stage;
    } else {
        t->stage = 0;
    }
}

static void metro_init(struct metro* t, uint64_t gen, uint64_t start) {
    int res;
    pthread_attr_t attr;
    pthread_t tid;

    struct metro_run* run = malloc(sizeof *run);
    if (run == NULL) {
        metro_handle_error(ENOMEM, "metro_init");
        goto fail;
    }
    run->t = t;
    run->gen = gen;
    run->start = start;

    res = pthread_attr_init(&attr);
    if (res != 0) {
        metro_handle_error(res, "pthread_attr_init");
        goto fail;
    }
    res = pthread_attr_setstacksize(&attr, METRO_STACK_SIZE);
    res |= pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    morns_thread_attr_set_timer_qos(&attr); // morns: little timer leeway
    if (res != 0) {
        metro_handle_error(res, "pthread_attr_init");
        pthread_attr_destroy(&attr);
        goto fail;
    }
    res = pthread_create(&tid, &attr, &metro_thread_loop, run);
    pthread_attr_destroy(&attr);
    if (res != 0) {
        metro_handle_error(res, "pthread_create");
        goto fail;
    }
    return;

fail:
    free(run);
    pthread_mutex_lock(&t->sleeper.lock);
    if (t->sleeper.gen == gen) {
        t->status = METRO_STATUS_STOPPED;
    }
    pthread_mutex_unlock(&t->sleeper.lock);
}

static void* metro_thread_loop(void* arg) {
    struct metro_run* run = (struct metro_run*)arg;
    struct metro* t = run->t;
    const uint64_t gen = run->gen;
    // morns: deadlines count from the metro_start call, not from when this
    // thread first runs, so a slow thread start does not shift every tick.
    uint64_t time = run->start; // current time (in nsec)
    free(run);

    while (true) {
        pthread_mutex_lock(&t->sleeper.lock);
        time += t->delta;
        pthread_mutex_unlock(&t->sleeper.lock);

        // metro_sleep: absolute deadline; false once stopped or restarted.
        if (!morns_sleep_until(&t->sleeper, gen, time)) {
            break;
        }

        pthread_mutex_lock(&t->sleeper.lock);
        if (t->sleeper.gen != gen) {
            pthread_mutex_unlock(&t->sleeper.lock);
            break;
        }
        if ((t->stage >= t->count) && (t->count > 0)) {
            t->status = METRO_STATUS_STOPPED;
            pthread_mutex_unlock(&t->sleeper.lock);
            break;
        }
        // morns: posted under the lock, so metro_stop cannot slip in between.
        metro_bang(t);
        t->stage += 1;
        pthread_mutex_unlock(&t->sleeper.lock);
    }
    return NULL;
}

static void metro_bang(struct metro* t) {
    union event_data* ev = event_data_new(EVENT_METRO);
    ev->metro.id = t->idx;
    ev->metro.stage = t->stage;
    event_post(ev);
}

// morns: called with the metro's lock held; wakes and retires its thread.
static void metro_cancel(struct metro* t) {
    morns_sleeper_cancel_locked(&t->sleeper);
    t->status = METRO_STATUS_STOPPED;
}

#undef MAX_NUM_METROS_OK
