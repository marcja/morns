// morns: copy of norns v2.9.4 matron/src/clocks/clock_scheduler.c (ticket #112).
// Time is the sample counter, which advances in 64-frame blocks (ADR 0025).
// Changes:
// - A sync is due once the clock beat reaches its target, give or take
//   rounding (CLOCK_SCHEDULER_BEAT_EPSILON), and a sleep once the time reaches
//   its deadline: upstream's continuous JACK time passes the target by an
//   instant, while the block-stepped counter lands on it exactly.
// - Instead of polling every 1 ms, the thread sleeps until shortly before the
//   earliest due event, then polls every 0.2 ms, so it wakes a coroutine in
//   the block its target falls in. It runs with timer (time-constraint)
//   priority so that holds on a loaded machine. Scheduling an event wakes it
//   (platform/cancellable_sleep.h).
// - Under --fast the counter outruns the wall clock, so a gate
//   (platform/time_source.h) holds the counter at a due event until the
//   scheduler has posted it and Lua has handled it
//   (clock_scheduler_resume_handled, from weaver.c): --fast clocks wake on
//   the same frames as paced ones.
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../clock.h"
#include "../events.h"

#include "clock_scheduler.h"
#include "platform/cancellable_sleep.h"
#include "platform/time_source.h"

// morns: due tolerance in beats (far above double rounding, far below a frame).
#define CLOCK_SCHEDULER_BEAT_EPSILON 1e-7
#define CLOCK_SCHEDULER_TIME_EPSILON 1e-9 // seconds
// morns: wake this long before the earliest due event, then poll.
#define CLOCK_SCHEDULER_MARGIN_S 0.002
#define CLOCK_SCHEDULER_POLL_S 0.0002
// morns: longest wait with events pending (tempo and source changes are not
// signalled), and with none (scheduling one wakes the thread).
#define CLOCK_SCHEDULER_MAX_WAIT_S 0.005
#define CLOCK_SCHEDULER_IDLE_WAIT_S 0.1

typedef enum {
    CLOCK_SCHEDULER_EVENT_SYNC,
    CLOCK_SCHEDULER_EVENT_SLEEP,
} clock_scheduler_event_type_t;

typedef struct {
    clock_scheduler_event_type_t type;
    bool ready;
    int thread_id;

    double sync_beat;
    double sync_beat_offset;
    double sync_clock_beat;

    double sleep_time;
    double sleep_clock_time;
} clock_scheduler_event_t;

static pthread_t clock_scheduler_tick_thread;
static volatile bool clock_scheduler_thread_stop = false;

static clock_scheduler_event_t clock_scheduler_events[NUM_CLOCK_SCHEDULER_EVENTS];
static pthread_mutex_t clock_scheduler_events_lock;
static morns_sleeper clock_scheduler_sleeper; // morns
// morns: resume events posted and not yet handled by Lua (the --fast gate).
static atomic_int clock_scheduler_unhandled;

static void clock_scheduler_post_clock_resume_event(int thread_id, double value) {
    atomic_fetch_add(&clock_scheduler_unhandled, 1); // morns
    union event_data* ev = event_data_new(EVENT_CLOCK_RESUME);
    ev->clock_resume.thread_id = thread_id;
    ev->clock_resume.value = value;
    event_post(ev);
}

static double clock_scheduler_next_clock_beat(double clock_beat, double sync_beat,
                                              double sync_beat_offset) {
    double next_beat;

    next_beat = ceil((clock_beat + FLT_EPSILON) / sync_beat) * sync_beat;
    next_beat = next_beat + sync_beat_offset;

    while (next_beat < (clock_beat + FLT_EPSILON)) {
        next_beat += sync_beat;
    }

    return fmax(next_beat, 0);
}

#ifdef NORNS_TEST
// expose boundary math for testing only.
double clock_scheduler_test_next_clock_beat(double clock_beat, double sync_beat,
                                            double sync_beat_offset) {
    return clock_scheduler_next_clock_beat(clock_beat, sync_beat, sync_beat_offset);
}
#endif

static clock_scheduler_event_t* clock_scheduler_find_event(int thread_id) {
    int result = -1;

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        if (clock_scheduler_events[i].thread_id == thread_id) {
            result = i;
            break;
        }

        // if an event for the given thread_id was not found,
        // return the index for the first available event
        if (clock_scheduler_events[i].thread_id == -1 && result < 0) {
            result = i;
        }
    }

    if (result > -1) {
        return &clock_scheduler_events[result];
    }

    return NULL;
}

// morns: whether an event is due at this clock time and beat.
static bool clock_scheduler_event_due(const clock_scheduler_event_t* event, double clock_time,
                                      double clock_beat) {
    if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
        return clock_beat > event->sync_clock_beat - CLOCK_SCHEDULER_BEAT_EPSILON;
    }
    return clock_time >= event->sleep_clock_time - CLOCK_SCHEDULER_TIME_EPSILON;
}

// morns: the --fast gate. Holds the block starting at `frame` (the counter
// now: the driver is waiting) while a resume awaits its Lua handler or an
// event is due, and then wakes the scheduler to post it.
static bool clock_scheduler_fast_gate(int64_t frame) {
    (void)frame;
    if (atomic_load(&clock_scheduler_unhandled) > 0) {
        return true;
    }
    bool due = false;
    pthread_mutex_lock(&clock_scheduler_events_lock);
    double clock_time = clock_get_system_time();
    double clock_beat = clock_get_beats();
    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS && !due; i++) {
        due = clock_scheduler_events[i].ready &&
              clock_scheduler_event_due(&clock_scheduler_events[i], clock_time, clock_beat);
    }
    pthread_mutex_unlock(&clock_scheduler_events_lock);
    if (due) {
        morns_sleeper_cancel(&clock_scheduler_sleeper);
    }
    return due;
}

void clock_scheduler_resume_handled(void) {
    atomic_fetch_sub(&clock_scheduler_unhandled, 1);
}

static void* clock_scheduler_tick_thread_run(void* p) {
    (void)p;
    clock_scheduler_event_t* event;
    double clock_beat;
    double clock_time;

    // morns: wake within a block of the due time even on a loaded machine.
    if (morns_thread_set_timer_priority() != 0) {
        fprintf(stderr, "clock_scheduler: timer priority not set; running at normal priority\n");
    }

    while (true) {
        if (clock_scheduler_thread_stop) {
            break;
        }
        // morns: an event scheduled from here on cuts the wait short.
        uint64_t gen = morns_sleeper_gen(&clock_scheduler_sleeper);
        double wait = INFINITY; // seconds until the earliest due event
        bool pending = false;

        pthread_mutex_lock(&clock_scheduler_events_lock);

        clock_time = clock_get_system_time();
        clock_beat = clock_get_beats();
        double tempo = clock_get_tempo();
        double beat_duration = tempo > 0 ? 60.0 / tempo : INFINITY;

        for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
            event = &clock_scheduler_events[i];

            if (event->ready) {
                if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
                    if (clock_scheduler_event_due(event, clock_time, clock_beat)) {
                        clock_scheduler_post_clock_resume_event(event->thread_id, clock_beat);
                        event->ready = false;
                    } else {
                        pending = true;
                        wait = fmin(wait, (event->sync_clock_beat - clock_beat) * beat_duration);
                    }
                } else {
                    if (clock_scheduler_event_due(event, clock_time, clock_beat)) {
                        clock_scheduler_post_clock_resume_event(event->thread_id, clock_time);
                        event->ready = false;
                    } else {
                        pending = true;
                        wait = fmin(wait, event->sleep_clock_time - clock_time);
                    }
                }
            };
        }

        pthread_mutex_unlock(&clock_scheduler_events_lock);

        // morns: sleep until shortly before the earliest due event, then poll.
        if (!pending) {
            wait = CLOCK_SCHEDULER_IDLE_WAIT_S;
        } else {
            wait = fmin(wait - CLOCK_SCHEDULER_MARGIN_S, CLOCK_SCHEDULER_MAX_WAIT_S);
            wait = fmax(wait, CLOCK_SCHEDULER_POLL_S);
        }
        morns_sleep_until(&clock_scheduler_sleeper, gen,
                          morns_monotonic_ns() + (uint64_t)(wait * 1e9));
    }

    return NULL;
}

void clock_scheduler_init() {
    pthread_mutex_init(&clock_scheduler_events_lock, NULL);
    morns_sleeper_init(&clock_scheduler_sleeper);
    morns_time_source_add_fast_gate(clock_scheduler_fast_gate);

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        clock_scheduler_events[i].ready = false;
        clock_scheduler_events[i].thread_id = -1;
    }

    clock_scheduler_start();
}

void clock_scheduler_start() {
    pthread_attr_t attr;

    pthread_attr_init(&attr);
    pthread_create(&clock_scheduler_tick_thread, &attr, &clock_scheduler_tick_thread_run, NULL);
    pthread_attr_destroy(&attr);
}

void clock_scheduler_stop() {
    clock_scheduler_thread_stop = true;
    morns_sleeper_cancel(&clock_scheduler_sleeper);
}

void clock_scheduler_join() {
    if (clock_scheduler_tick_thread) {
        pthread_join(clock_scheduler_tick_thread, NULL);
    }
    clock_scheduler_tick_thread = 0;
    clock_scheduler_thread_stop = false;
}

bool clock_scheduler_schedule_sync(int thread_id, double sync_beat, double sync_beat_offset) {
    pthread_mutex_lock(&clock_scheduler_events_lock);

    double clock_beat = clock_get_beats();
    clock_scheduler_event_t* event = clock_scheduler_find_event(thread_id);

    if (event != NULL) {
        if (event->thread_id == thread_id) {
            event->ready = true;
            event->sync_beat = sync_beat;
            event->sync_beat_offset = sync_beat_offset;

            // count from the stored sync_clock_beat when syncing the same coroutine
            if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
                event->sync_clock_beat = clock_scheduler_next_clock_beat(
                    event->sync_clock_beat, sync_beat, sync_beat_offset);
            } else {
                event->sync_clock_beat =
                    clock_scheduler_next_clock_beat(clock_beat, sync_beat, sync_beat_offset);
                event->type = CLOCK_SCHEDULER_EVENT_SYNC;
            }
        } else {
            event->thread_id = thread_id;
            event->ready = true;
            event->sync_beat = sync_beat;
            event->sync_clock_beat =
                clock_scheduler_next_clock_beat(clock_beat, sync_beat, sync_beat_offset);
            event->type = CLOCK_SCHEDULER_EVENT_SYNC;
        }

        pthread_mutex_unlock(&clock_scheduler_events_lock);
        morns_sleeper_cancel(&clock_scheduler_sleeper); // morns: re-plan the wait
        return true;
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
    return false;
}

bool clock_scheduler_schedule_sleep(int thread_id, double seconds) {
    pthread_mutex_lock(&clock_scheduler_events_lock);

    double clock_time = clock_get_system_time();
    clock_scheduler_event_t* event = clock_scheduler_find_event(thread_id);

    if (event != NULL) {
        event->ready = true;
        event->thread_id = thread_id;
        event->sleep_time = seconds;
        event->sleep_clock_time = clock_time + seconds;
        event->type = CLOCK_SCHEDULER_EVENT_SLEEP;

        pthread_mutex_unlock(&clock_scheduler_events_lock);
        morns_sleeper_cancel(&clock_scheduler_sleeper); // morns: re-plan the wait
        return true;
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
    return false;
}

void clock_scheduler_clear(int thread_id) {
    pthread_mutex_lock(&clock_scheduler_events_lock);

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        if (clock_scheduler_events[i].thread_id == thread_id) {
            clock_scheduler_events[i].ready = false;
            clock_scheduler_events[i].thread_id = -1;
        }
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
}

void clock_scheduler_clear_all() {
    pthread_mutex_lock(&clock_scheduler_events_lock);

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        clock_scheduler_events[i].ready = false;
        clock_scheduler_events[i].thread_id = -1;
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
}

void clock_scheduler_reschedule_sync_events() {
    clock_scheduler_event_t* event;

    pthread_mutex_lock(&clock_scheduler_events_lock);

    double clock_beat = clock_get_beats();

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        event = &clock_scheduler_events[i];

        if (event->ready && event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
            event->sync_clock_beat = clock_scheduler_next_clock_beat(clock_beat, event->sync_beat,
                                                                     event->sync_beat_offset);
        }
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
}

void clock_scheduler_reset_sync_events() {
    clock_scheduler_event_t* event;

    pthread_mutex_lock(&clock_scheduler_events_lock);

    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
        event = &clock_scheduler_events[i];

        if (event->ready && event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
            event->sync_clock_beat = 0;
        }
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
}
