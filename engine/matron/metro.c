// morns: copy of norns v2.9.4 matron/src/metro.c (tickets #112, #153, #148).
// Metros stay on wall time (CLOCK_MONOTONIC, ADR 0025), except under --fast.
// Changes:
// - Upstream runs one thread per metro, sleeping in clock_nanosleep, and stops
//   a metro with pthread_cancel; on macOS the sleep is not a cancellation
//   point (DESIGN §5.4, Timing), so a stopped metro would tick once more.
// - #153: one metro thread serves every metro, at timer (time-constraint)
//   priority. On the CI VM, 32 default-priority metro threads were starved
//   for up to 70 ms, so ticks arrived after their window. The thread sleeps to
//   the earliest deadline on a cancellable sleeper
//   (platform/cancellable_sleep.h) and posts every tick due by then; a late
//   wake posts the missed ticks at once, as upstream's absolute deadlines do,
//   unless the metro is more than 1 s behind (a stall or system sleep): then
//   its deadline resyncs to now instead of catching up tick by tick.
// - A period under 1 ms (time = 0 or below) is clamped to 1 ms, so a bad
//   period cannot spin the thread while it holds the lock (at most ~1000
//   ticks/s per metro).
// - Late ticks are logged at most once per pass, after the lock is released.
// - The sleeper's lock guards every metro. Ticks are posted under it, and
//   metro_stop marks the metro stopped under it, so no tick is posted after
//   metro_stop returns. metro_start and metro_stop wake the thread to
//   re-plan; metro_set_time does not (the new period applies from the next
//   deadline on, as upstream).
// - Deadlines count from the metro_start call.
// - #148: under --fast, metro time is the sample counter in ns (metro_now),
//   so deadlines are counter frames counted from the metro_start call. A
//   --fast gate (platform/time_source.h) holds the driver at the block a tick
//   falls due in, wakes this thread to post it, and holds until Lua has
//   handled every posted tick (metro_tick_handled, from weaver.c): --fast
//   ticks land on the frames a paced run's do, give or take the paced run's
//   wake-up jitter. Until init() is done the --fast driver is paced, and the
//   thread sleeps the counter time left as wall time.
/*
 * metro.c
 *
 * accurate metros using pthreads and clock_nanosleep.
 */

// std
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// posix / linux
#include <pthread.h>
#include <time.h>

// norns
#include "events.h"
#include "metro.h"

#include "platform/cancellable_sleep.h"
#include "platform/time_source.h"
#include "rt/audio_loop.h"

#define MAX_NUM_METROS_OK 36
// morns: most ticks one metro posts per wake (catch-up after a stall, or a
// zero period), so one metro cannot hold the thread.
#define METRO_MAX_CATCHUP 1000
// morns: a tick posted this late is logged (diagnostics).
#define METRO_LATE_LOG_NS 20000000u
// morns: a metro more than this far behind resyncs its deadline to now.
#define METRO_RESYNC_NS 1000000000u
// morns: shortest period; time <= 0 would otherwise make the delta 0.
#define METRO_MIN_DELTA_NS 1000000u

// morns: late ticks seen in one pass of the metro thread.
struct metro_late {
    unsigned count;
    uint64_t worst; // nsec
    int idx;        // metro with the worst lateness
};

enum { METRO_STATUS_RUNNING, METRO_STATUS_STOPPED };

const int MAX_NUM_METROS = MAX_NUM_METROS_OK;
struct metro {
    int idx;        // metro index
    int status;     // running/stopped status
    double seconds; // period in seconds
    uint64_t count; // total iterations ( <=0 -> infinite )
    uint64_t stage; // current count of iterations
    uint64_t time;  // morns: next deadline (monotonic nsec)
    uint64_t delta; // current delta (in nsec)
};

struct metro metros[MAX_NUM_METROS_OK];

// morns: guards every metro; its generation re-plans the metro thread's sleep.
static morns_sleeper metro_sleeper;
static pthread_t metro_tid;
// morns (#148): the --fast gate. Ticks posted and handled so far (Lua handles
// them in post order), and the block the gate last woke the thread for (the
// driver thread only).
static _Atomic int64_t metro_posted;
static _Atomic int64_t metro_handled;
static int64_t metro_gate_woken = -1;

//---------------------------
//---- static declarations

static void* metro_thread_loop(void* p);
static void metro_bang(struct metro* t);
static void metro_reset(struct metro* t, int stage);
static uint64_t metro_delta(double seconds);
static uint64_t metro_now(void);
static bool metro_fast_gate(int64_t frame);

//------------------------
//---- extern definitions

void metros_init(void) {
    morns_sleeper_init(&metro_sleeper);
    morns_time_source_add_fast_gate(metro_fast_gate); // morns (#148)
    for (int i = 0; i < MAX_NUM_METROS_OK; i++) {
        metros[i].idx = i;
        metros[i].status = METRO_STATUS_STOPPED;
        metros[i].seconds = 1.0;
    }
    int res = pthread_create(&metro_tid, NULL, &metro_thread_loop, NULL);
    if (res != 0) {
        fprintf(stderr, "error code: %d (%s) in \"metros_init\"\n", res, strerror(res));
    }
}

void metro_start(int idx, double seconds, int count, int stage) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        struct metro* t = &metros[idx];
        const uint64_t start = metro_now(); // morns: anchor at the call
        pthread_mutex_lock(&metro_sleeper.lock);
        if (seconds > 0.0) {
            t->seconds = seconds;
        }
        t->delta = metro_delta(t->seconds);
        t->count = count;
        t->idx = idx;
        metro_reset(t, stage);
        t->time = start + t->delta;
        t->status = METRO_STATUS_RUNNING;
        morns_sleeper_cancel_locked(&metro_sleeper); // re-plan
        pthread_mutex_unlock(&metro_sleeper.lock);
    } else {
        fprintf(stderr, "invalid metro index, not added. max count of metros is %d\n",
                MAX_NUM_METROS_OK);
    }
}

void metro_stop(int idx) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        pthread_mutex_lock(&metro_sleeper.lock);
        if (metros[idx].status != METRO_STATUS_STOPPED) {
            metros[idx].status = METRO_STATUS_STOPPED;
            morns_sleeper_cancel_locked(&metro_sleeper); // re-plan
        }
        pthread_mutex_unlock(&metro_sleeper.lock);
    } else {
        fprintf(stderr, "metro_stop(): invalid metro index, max count of metros is %d\n",
                MAX_NUM_METROS_OK);
    }
}

void metro_set_time(int idx, float sec) {
    if ((idx >= 0) && (idx < MAX_NUM_METROS_OK)) {
        // As upstream: the new period applies from the next deadline on.
        pthread_mutex_lock(&metro_sleeper.lock);
        metros[idx].seconds = sec;
        metros[idx].delta = metro_delta(sec);
        pthread_mutex_unlock(&metro_sleeper.lock);
    }
}

void metro_tick_handled(void) {
    atomic_fetch_add(&metro_handled, 1);
}

//------------------------
//---- static definitions

// morns (#148): a counter frame in ns (exact for whole periods: 48 kHz).
static uint64_t metro_frames_ns(int64_t frames) {
    return (uint64_t)frames * 1000000000u / MORNS_AUDIO_RATE;
}

// morns (#148): metro time in ns: CLOCK_MONOTONIC, or the sample counter
// under --fast.
static uint64_t metro_now(void) {
    return morns_time_source_fast() ? metro_frames_ns(morns_audio_loop_frames())
                                    : morns_monotonic_ns();
}

// morns (#148): the --fast gate. Holds the block starting at `frame` (the
// counter now: the driver is waiting) while a running metro has a deadline
// at or before it, waking the metro thread once per block to post the tick,
// and then until Lua has handled every tick posted.
static bool metro_fast_gate(int64_t frame) {
    const uint64_t at = metro_frames_ns(frame);
    bool due = false;
    pthread_mutex_lock(&metro_sleeper.lock);
    for (int i = 0; i < MAX_NUM_METROS_OK && !due; i++) {
        due = metros[i].status == METRO_STATUS_RUNNING && metros[i].time <= at;
    }
    if (due && frame != metro_gate_woken) {
        // The thread reads the counter under this lock, so either its next
        // pass sees `frame`, or its sleep returns at once on the new generation.
        metro_gate_woken = frame;
        morns_sleeper_cancel_locked(&metro_sleeper);
    }
    pthread_mutex_unlock(&metro_sleeper.lock);
    return due || atomic_load(&metro_handled) < atomic_load(&metro_posted);
}

// morns: period in nsec, at least METRO_MIN_DELTA_NS (also for NaN).
static uint64_t metro_delta(double seconds) {
    if (!(seconds * 1e9 >= (double)METRO_MIN_DELTA_NS)) {
        return METRO_MIN_DELTA_NS;
    }
    if (seconds > 1e9) {
        seconds = 1e9;
    }
    return (uint64_t)(seconds * 1000000000.0);
}

// morns: called with the metros' lock held.
static void metro_reset(struct metro* t, int stage) {
    if (stage > 0) {
        t->stage = stage;
    } else {
        t->stage = 0;
    }
}

// morns: posts the ticks of `t` due by `now`; returns its next deadline, or
// UINT64_MAX once it has stopped. Called with the metros' lock held.
static uint64_t metro_service(struct metro* t, uint64_t now, struct metro_late* late) {
    for (int n = 0; t->status == METRO_STATUS_RUNNING && t->time <= now; n++) {
        if (n == METRO_MAX_CATCHUP) {
            return now; // the rest on the next pass
        }
        if ((t->stage >= t->count) && (t->count > 0)) {
            t->status = METRO_STATUS_STOPPED;
            break;
        }
        const uint64_t behind = now - t->time;
        if (behind > METRO_LATE_LOG_NS) {
            late->count++;
            if (behind > late->worst) {
                late->worst = behind;
                late->idx = t->idx;
            }
        }
        if (behind > METRO_RESYNC_NS) {
            t->time = now; // too far behind: skip the missed ticks
        }
        metro_bang(t);
        t->stage += 1;
        t->time += t->delta;
    }
    return t->status == METRO_STATUS_RUNNING ? t->time : UINT64_MAX;
}

static void* metro_thread_loop(void* p) {
    (void)p;
    // morns: timer priority, so ticks are posted on time on a loaded machine.
    if (morns_thread_set_timer_priority(500, 2000) != 0) {
        fprintf(stderr, "metro: timer priority not set; running at normal priority\n");
    }
    pthread_mutex_lock(&metro_sleeper.lock);
    while (true) {
        const uint64_t now = metro_now();
        uint64_t next = now + 1000000000u; // nothing running: re-check in 1 s
        struct metro_late late = {0, 0, 0};
        for (int i = 0; i < MAX_NUM_METROS_OK; i++) {
            const uint64_t t = metro_service(&metros[i], now, &late);
            if (t < next) {
                next = t;
            }
        }
        const uint64_t gen = metro_sleeper.gen;
        pthread_mutex_unlock(&metro_sleeper.lock);
        if (late.count > 0) { // one line per pass, outside the lock
            fprintf(stderr, "metro: %u tick(s) posted late, worst %.1f ms (metro %d)\n", late.count,
                    (double)late.worst * 1e-6, late.idx + 1);
        }
        if (morns_time_source_fast()) {
            // morns (#148): counter time; sleep the time left as wall time
            // (the gate wakes the thread when the unpaced counter gets there).
            next = morns_monotonic_ns() + (next > now ? next - now : 0);
        }
        morns_sleep_until(&metro_sleeper, gen, next);
        pthread_mutex_lock(&metro_sleeper.lock);
    }
    return NULL;
}

static void metro_bang(struct metro* t) {
    atomic_fetch_add(&metro_posted, 1); // morns (#148): the --fast gate
    union event_data* ev = event_data_new(EVENT_METRO);
    ev->metro.id = t->idx;
    ev->metro.stage = t->stage;
    event_post(ev);
}

#undef MAX_NUM_METROS_OK
