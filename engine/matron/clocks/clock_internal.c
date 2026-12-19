// morns: copy of norns v2.9.4 matron/src/clocks/clock_internal.c (ticket #112).
// Time is the sample counter (clock_get_system_time, ADR 0025). Changes:
// - Beats are anchored on the scheduled tick times, from counter 0, not on the
//   time the tick thread happened to wake, so the beat is an exact linear
//   function of the counter: at 90 BPM beat k is frame k * 32000. Tick times
//   are computed from the start of the current tempo segment, so they do not
//   drift by summing.
// - The tick thread starts at the norns default tempo, 90 BPM
//   (norns.state.clock.tempo; the CLOCK params set it again at script load),
//   with beat 0 at counter 0, so the beat does not run at 120 BPM until then.
// - Catch-up after a time jump (or --fast, where the counter outruns the wall
//   clock) counts the ticks it skips, so catch-up never steps the beat
//   backwards. A tempo change still can, as upstream: the beat jumps to
//   ticks/24 at the next tick (about -0.6 beat for a large tempo drop).
// - The sleep is platform/cancellable_sleep.h instead of clock_nanosleep.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "clock.h"
#include "clock_internal.h"
#include "clock_scheduler.h"
#include "platform/cancellable_sleep.h"

#define CLOCK_INTERNAL_TICKS_PER_BEAT 24
#define CLOCK_INTERNAL_DEFAULT_BPM 90 // morns: norns.state.clock.tempo

typedef struct {
    double beat_duration;
    double tick_duration;
} clock_internal_tempo_t;

static pthread_t clock_internal_thread;
static bool clock_internal_thread_started = false;
static clock_reference_t clock_internal_reference;
static bool clock_internal_restarted;

static clock_internal_tempo_t clock_internal_tempo;
static pthread_mutex_t clock_internal_tempo_lock;

#ifdef NORNS_TEST
// test synchronization and state variables
static bool clock_internal_threadless = false;
static uint64_t clock_internal_test_ticks = 0;
static _Atomic uint64_t clock_internal_published_ticks = 0;
static volatile bool clock_internal_thread_stop = false;
static volatile double clock_internal_last_sleep_s = 0.0;
static volatile double clock_internal_last_next_tick_time = 0.0;
static volatile double clock_internal_last_current_time = 0.0;
static volatile double clock_internal_last_tick_duration = 0.0;
#endif

// morns: a wall-clock sleep on the monotonic clock; never cancelled.
static morns_sleeper clock_internal_sleeper;

static void clock_internal_sleep(double seconds) {
    // clamp to zero if sleep is negative. happens after time jumps.
    if (seconds <= 0) {
        return;
    }
    morns_sleep_until(&clock_internal_sleeper, morns_sleeper_gen(&clock_internal_sleeper),
                      morns_monotonic_ns() + (uint64_t)llround(seconds * 1e9));
}

static void* clock_internal_thread_run(void* p) {
    (void)p;

    double current_time;
    double next_tick_time; // morns: the time of the last tick published

    double beat_duration;
    double tick_duration;
    double reference_beat;

    uint64_t ticks = 0;

    // morns: ticks run from counter 0 in segments of constant tick duration.
    double segment_time = 0;
    double segment_tick_duration = 0;
    uint64_t segment_ticks = 0;
    next_tick_time = 0;

    while (true) {
#ifdef NORNS_TEST
        // allow tests to stop the thread loop cleanly.
        if (clock_internal_thread_stop) {
            break;
        }
#endif
        current_time = clock_get_system_time();

        pthread_mutex_lock(&clock_internal_tempo_lock);
        beat_duration = clock_internal_tempo.beat_duration;
        tick_duration = clock_internal_tempo.tick_duration;
        pthread_mutex_unlock(&clock_internal_tempo_lock);

        // morns: a tempo change starts a new segment at the last tick.
        if (tick_duration != segment_tick_duration) {
            segment_time = next_tick_time;
            segment_tick_duration = tick_duration;
            segment_ticks = 0;
        }

        // sleep until the next tick is due.
        double raw_sleep_s = segment_time + (segment_ticks + 1) * tick_duration - current_time;
        double sleep_s = raw_sleep_s < 0 ? 0 : raw_sleep_s;

#ifdef NORNS_TEST
        // expose loop internals to validate scheduling.
        clock_internal_last_current_time = current_time;
        clock_internal_last_next_tick_time = next_tick_time;
        clock_internal_last_tick_duration = tick_duration;
        // expose pre-clamp sleep value.
        clock_internal_last_sleep_s = raw_sleep_s;
#endif
        clock_internal_sleep(sleep_s);

        // morns: publish the due tick, or, if the schedule is >1 tick behind
        // (time jump, --fast), every tick due by now at once, counting the
        // skipped ones so the beat stays linear in time.
        uint64_t due = 1;
        current_time = clock_get_system_time();
        double first = segment_time + (segment_ticks + 1) * tick_duration;
        if (first + tick_duration < current_time) {
            due += (uint64_t)floor((current_time - first) / tick_duration);
        }
        segment_ticks += due;
        next_tick_time = segment_time + segment_ticks * tick_duration;

        if (clock_internal_restarted) {
            ticks = 0;
            reference_beat = 0;

            clock_update_source_reference_at(&clock_internal_reference, reference_beat,
                                             beat_duration, next_tick_time);
            clock_start_from_source(CLOCK_SOURCE_INTERNAL);

            clock_internal_restarted = false;
        } else {
            ticks += due;
            reference_beat = (double)ticks / CLOCK_INTERNAL_TICKS_PER_BEAT;
            clock_update_source_reference_at(&clock_internal_reference, reference_beat,
                                             beat_duration, next_tick_time);
        }

#ifdef NORNS_TEST
        // count publishes so tests can wait for progress without sleeps.
        atomic_fetch_add(&clock_internal_published_ticks, 1);
#endif
    }

    return NULL;
}

static void clock_internal_start() {
    pthread_attr_t attr;

#ifdef NORNS_TEST
    // in tests, skip background thread creation.
    if (clock_internal_threadless) {
        return;
    }
#endif

    pthread_attr_init(&attr);
    pthread_create(&clock_internal_thread, &attr, &clock_internal_thread_run, NULL);
    pthread_attr_destroy(&attr);
    clock_internal_thread_started = true;
}

void clock_internal_init() {
    pthread_mutex_init(&clock_internal_tempo_lock, NULL);
    morns_sleeper_init(&clock_internal_sleeper);
    clock_internal_set_tempo(CLOCK_INTERNAL_DEFAULT_BPM);
    clock_reference_init(&clock_internal_reference);
    // morns: beat 0 at counter 0, at the default tempo.
    clock_update_source_reference_at(&clock_internal_reference, 0,
                                     60.0 / CLOCK_INTERNAL_DEFAULT_BPM, 0);
    clock_internal_start();
}

void clock_internal_set_tempo(double bpm) {
    pthread_mutex_lock(&clock_internal_tempo_lock);

    clock_internal_tempo.beat_duration = 60.0 / bpm;
    clock_internal_tempo.tick_duration =
        clock_internal_tempo.beat_duration / CLOCK_INTERNAL_TICKS_PER_BEAT;

    pthread_mutex_unlock(&clock_internal_tempo_lock);
}

void clock_internal_restart() {
    clock_internal_restarted = true;
}

void clock_internal_stop() {
    clock_stop_from_source(CLOCK_SOURCE_INTERNAL);
}

double clock_internal_get_beat() {
    return clock_get_reference_beat(&clock_internal_reference);
}

double clock_internal_get_tempo() {
    return clock_get_reference_tempo(&clock_internal_reference);
}

// -----------------------------------------------------------------------------
// test seams
// test-only code. compiled only with NORNS_TEST.
// -----------------------------------------------------------------------------

#ifdef NORNS_TEST
// allow disabling background thread. step one tick manually.
// expose internals and counters for test synchronization.

void clock_internal_test_enable_threadless(bool enable) {
    clock_internal_threadless = enable;
}

// step single tick without background thread.
void clock_internal_test_tick_once() {
    double beat_duration;
    double tick_duration;

    pthread_mutex_lock(&clock_internal_tempo_lock);
    beat_duration = clock_internal_tempo.beat_duration;
    tick_duration = clock_internal_tempo.tick_duration;
    pthread_mutex_unlock(&clock_internal_tempo_lock);

    (void)tick_duration; // unused in test stepping.

    if (clock_internal_restarted) {
        clock_internal_test_ticks = 0;
        double reference_beat = 0;

        clock_update_source_reference(&clock_internal_reference, reference_beat, beat_duration);
        clock_start_from_source(CLOCK_SOURCE_INTERNAL);

        clock_internal_restarted = false;
    } else {
        clock_internal_test_ticks++;
        double reference_beat = (double)clock_internal_test_ticks / CLOCK_INTERNAL_TICKS_PER_BEAT;
        clock_update_source_reference(&clock_internal_reference, reference_beat, beat_duration);
    }
    atomic_fetch_add(&clock_internal_published_ticks, 1);
}

// set internal tick counter. simulate uptime and boundary cases.
void clock_internal_test_set_ticks(uint64_t v) {
    clock_internal_test_ticks = v;
}

// read published ticks for test sync.
uint64_t clock_internal_test_get_published_ticks(void) {
    return atomic_load(&clock_internal_published_ticks);
}

// reset published tick counter.
void clock_internal_test_reset_published_ticks(void) {
    atomic_store(&clock_internal_published_ticks, 0);
}

// stop background thread. join for clean teardown.
void clock_internal_test_stop_thread(void) {
    clock_internal_thread_stop = true;
    // join thread only if started.
    // no background thread in threadless mode.
    if (clock_internal_thread_started) {
        pthread_join(clock_internal_thread, NULL);
        clock_internal_thread_started = false;
    }
    clock_internal_thread_stop = false;
}

// expose last computed sleep (seconds) before clamping.
double clock_internal_test_get_last_sleep_s(void) {
    return clock_internal_last_sleep_s;
}
// expose last scheduled next_tick_time.
double clock_internal_test_get_last_next_tick_time(void) {
    return clock_internal_last_next_tick_time;
}
// expose last sampled current_time.
double clock_internal_test_get_last_current_time(void) {
    return clock_internal_last_current_time;
}
// expose current tick_duration.
double clock_internal_test_get_last_tick_duration(void) {
    return clock_internal_last_tick_duration;
}
#endif // NORNS_TEST