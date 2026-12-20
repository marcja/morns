// morns: copy of norns v2.9.4 matron/src/clocks/clock_scheduler.c (ticket #112).
// Time is the sample counter, which advances in 64-frame blocks (ADR 0025).
// Changes:
// - A sync is due once the clock beat reaches its target, give or take
//   rounding (CLOCK_SCHEDULER_BEAT_EPSILON), and a sleep once the time reaches
//   its deadline: upstream's continuous JACK time passes the target by an
//   instant, while the block-stepped counter lands on it exactly.
// - Instead of polling every 1 ms, the thread sleeps on a timer until 6 ms
//   before the earliest due event, then wakes on every block the audio driver
//   publishes, so it wakes a coroutine in the block its target falls in. It
//   runs with timer (time-constraint) priority. Every wait is on the
//   driver's block semaphore (platform/time_source.h); scheduling an event
//   wakes a timer wait.
// - A sleep with no time to wait is due at the next block, not the one it was
//   scheduled in (#160), so a clock.sleep(0) loop resumes once per block.
// - Frame-addressed delivery (#160, decision #167): a poll posts the events
//   due at it in due-frame order, and each resume passes its due value (the
//   sync's target beat, the sleep's deadline), not the counter the poll saw.
//   A driver catching up after a stall runs blocks faster than the scheduler
//   can poll, so several events can fall due between two polls; Lua still
//   sees each one's exact time and in order. There is no wait on the driver.
// - Under --fast the counter outruns the wall clock, so a gate
//   (platform/time_source.h) holds the counter at a due event until the
//   scheduler has posted it and Lua has handled it
//   (clock_scheduler_resume_handled, from weaver.c): --fast clocks wake on
//   the same frames as paced ones. Per block it holds only for the events due
//   when that block's wait began; one scheduled during the wait (a
//   clock.sleep(0) loop) is due at the next block, so the counter advances.
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../clock.h"
#include "../events.h"

#include "clock_scheduler.h"
#include "platform/cancellable_sleep.h"
#include "platform/time_source.h"
#include "rt/audio_loop.h"

// morns: due tolerance in beats (far above double rounding, far below a frame).
#define CLOCK_SCHEDULER_BEAT_EPSILON 1e-7
#define CLOCK_SCHEDULER_TIME_EPSILON 1e-9 // seconds
// morns: one block of the sample counter, in seconds.
#define CLOCK_SCHEDULER_BLOCK_S ((double)MORNS_AUDIO_BLOCK / MORNS_AUDIO_RATE)
// morns: within this time of the earliest due event, wait on each published
// block (platform/time_source.h) instead of a timer. Timed waits overshot by
// up to 2.3 ms on the CI VM even at timer priority, and the counter lags the
// wall clock by up to a block (1.33 ms), so the timer must end at least that
// much before the due block.
#define CLOCK_SCHEDULER_APPROACH_S 0.006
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

    bool fast_hold;        // morns: the --fast gate waits for this event's resume
    bool sync_reset;       // morns: a clock start reset this sync's target (#160)
    double scheduled_time; // morns: system time of the schedule call (#160 rule, diagnostics)
} clock_scheduler_event_t;

static pthread_t clock_scheduler_tick_thread;
static volatile bool clock_scheduler_thread_stop = false;

static clock_scheduler_event_t clock_scheduler_events[NUM_CLOCK_SCHEDULER_EVENTS];
static pthread_mutex_t clock_scheduler_events_lock;
// morns: all waits are on the driver's block semaphore (#160). A schedule
// call bumps the generation and signals only while the thread is in a timer
// wait: in a block wait the next block signals anyway, and the event cannot
// be due before it.
static _Atomic uint64_t clock_scheduler_gen;
static atomic_bool clock_scheduler_timer_waiting;
// morns: the --fast gate. Resume events posted and handled so far (Lua
// handles them in post order), and the post count the current block waits
// for. posted and hold_target change under clock_scheduler_events_lock.
static _Atomic int64_t clock_scheduler_posted;
static _Atomic int64_t clock_scheduler_handled;
static _Atomic int64_t clock_scheduler_hold_target;
static int64_t clock_scheduler_gate_frame = -1; // the driver thread only
// morns: the block the --fast gate last woke the scheduler for (driver thread
// only): one signal per block, since a semaphore keeps its count.
static int64_t clock_scheduler_gate_signalled = -1;

static void clock_scheduler_post_clock_resume_event(int thread_id, double value) {
    atomic_fetch_add(&clock_scheduler_posted, 1); // morns: the --fast gate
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

// morns: a held event was just posted: the block now waits for its handler.
// Called with clock_scheduler_events_lock held.
static void clock_scheduler_release_hold(clock_scheduler_event_t* event) {
    if (event->fast_hold) {
        event->fast_hold = false;
        atomic_store(&clock_scheduler_hold_target, atomic_load(&clock_scheduler_posted));
    }
}

// morns: a sleep with no time to wait (clock.sleep(0) or less) (#160).
static bool clock_scheduler_event_immediate(const clock_scheduler_event_t* event) {
    return event->type == CLOCK_SCHEDULER_EVENT_SLEEP &&
           event->sleep_clock_time <= event->scheduled_time + CLOCK_SCHEDULER_TIME_EPSILON;
}

// morns: whether an event is due at this clock time and beat. A sleep with no
// time to wait is due at the next block, not the one it was scheduled in
// (#160), so a clock.sleep(0) loop resumes once per block, as upstream's 1 ms
// poll bounds it, rather than keeping this timer-priority thread and the Lua
// thread in a busy ping-pong. A sync whose boundary the counter has just
// reached stays due at once: it lands on that block.
static bool clock_scheduler_event_due(const clock_scheduler_event_t* event, double clock_time,
                                      double clock_beat) {
    if (clock_scheduler_event_immediate(event) &&
        clock_time <= event->scheduled_time + CLOCK_SCHEDULER_TIME_EPSILON) {
        return false;
    }
    if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
        return clock_beat > event->sync_clock_beat - CLOCK_SCHEDULER_BEAT_EPSILON;
    }
    return clock_time >= event->sleep_clock_time - CLOCK_SCHEDULER_TIME_EPSILON;
}

// morns: frame-addressed delivery (#160, decision #167). A due event's clock
// time, for posting in due order, and the value its resume passes to Lua: a
// sync's target beat, a sleep's deadline (for a sleep with no time to wait,
// the next block after the schedule call), not the counter this poll saw.
// A sync whose target a clock start reset to 0 passes the beat this poll saw,
// snapped down to its grid (upstream passes the beat it saw).
// The order is exact among sleeps and among syncs. Between a sleep and a
// sync it is approximate: a sync's due time comes from the tempo now, so
// after a tempo change, or for two events within a frame of each other, a
// sync and a sleep may post in either order.
typedef struct {
    double due;   // clock time the event fell due at
    double value; // what clock.sync / clock.sleep returns
    int index;    // in clock_scheduler_events
} clock_scheduler_due_t;

static clock_scheduler_due_t clock_scheduler_due_at(const clock_scheduler_event_t* event, int index,
                                                    double clock_time, double clock_beat,
                                                    double beat_duration) {
    clock_scheduler_due_t d = {.index = index};
    if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
        d.value = event->sync_clock_beat;
        if (event->sync_reset) {
            const double q = event->sync_beat, off = event->sync_beat_offset;
            d.value =
                q > 0 ? fmax(floor((clock_beat - off) / q + CLOCK_SCHEDULER_BEAT_EPSILON) * q + off,
                             0)
                      : fmax(clock_beat, 0);
        }
        d.due = clock_time - (clock_beat - d.value) * beat_duration;
        if (!isfinite(d.due) || d.due > clock_time) {
            d.due = clock_time; // no tempo (or a tempo change): order it as due now
        }
    } else if (clock_scheduler_event_immediate(event)) {
        d.due = (floor(event->scheduled_time / CLOCK_SCHEDULER_BLOCK_S + 1e-6) + 1) *
                CLOCK_SCHEDULER_BLOCK_S;
        d.value = d.due;
    } else {
        d.due = d.value = event->sleep_clock_time;
    }
    return d;
}

// morns: the --fast gate. Holds the block starting at `frame` (the counter
// now: the driver is waiting) until every resume posted before the wait
// began, and every event due when it began, has been handled by Lua. Events
// scheduled during the wait are left to the next block, so a clock.sleep(0)
// loop gets one resume per block and cannot hold the counter.
static bool clock_scheduler_fast_gate(int64_t frame) {
    bool hold = false;
    pthread_mutex_lock(&clock_scheduler_events_lock);
    if (frame != clock_scheduler_gate_frame) {
        clock_scheduler_gate_frame = frame;
        atomic_store(&clock_scheduler_hold_target, atomic_load(&clock_scheduler_posted));
        double clock_time = clock_get_system_time();
        double clock_beat = clock_get_beats();
        for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
            clock_scheduler_event_t* event = &clock_scheduler_events[i];
            event->fast_hold =
                event->ready && clock_scheduler_event_due(event, clock_time, clock_beat);
        }
    }
    for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS && !hold; i++) {
        hold = clock_scheduler_events[i].ready && clock_scheduler_events[i].fast_hold;
    }
    pthread_mutex_unlock(&clock_scheduler_events_lock);
    if (hold) {
        // due but not posted yet: wake the scheduler to post it, once per
        // block (the gate is asked every 20 us; the count would pile up).
        if (frame != clock_scheduler_gate_signalled) {
            clock_scheduler_gate_signalled = frame;
            morns_time_source_signal_block();
        }
        return true;
    }
    return atomic_load(&clock_scheduler_handled) < atomic_load(&clock_scheduler_hold_target);
}

void clock_scheduler_resume_handled(void) {
    atomic_fetch_add(&clock_scheduler_handled, 1);
}

// morns: diagnostics (#160): the scheduler's recent polls, dumped once per
// poll with late wakes: wall ms before the late poll, counter frames relative
// to it, how the wait before that poll ended (b: block signal, B: block wait timed out, s:
// signal in a timer wait, t: timer, g: re-poll after a schedule call, -:
// none), and its lock wait in us.
#define CLOCK_SCHEDULER_POLL_LOG 20
static struct {
    uint64_t ns;
    double time;
    char how;
    uint32_t lock_us;
} clock_scheduler_polls[CLOCK_SCHEDULER_POLL_LOG];
static unsigned clock_scheduler_npolls;
static unsigned clock_scheduler_late_dumps;

static void clock_scheduler_note_poll(uint64_t ns, double time, char how, uint64_t lock_ns) {
    unsigned i = clock_scheduler_npolls++ % CLOCK_SCHEDULER_POLL_LOG;
    clock_scheduler_polls[i].ns = ns;
    clock_scheduler_polls[i].time = time;
    clock_scheduler_polls[i].how = how;
    clock_scheduler_polls[i].lock_us = (uint32_t)(lock_ns / 1000);
}

static void clock_scheduler_dump_polls(void) {
    if (clock_scheduler_late_dumps++ >= 3 || clock_scheduler_npolls == 0) {
        return;
    }
    unsigned last = (clock_scheduler_npolls - 1) % CLOCK_SCHEDULER_POLL_LOG;
    unsigned first = clock_scheduler_npolls > CLOCK_SCHEDULER_POLL_LOG
                         ? clock_scheduler_npolls - CLOCK_SCHEDULER_POLL_LOG
                         : 0;
    char buf[1400];
    int len = snprintf(buf, sizeof buf,
                       "clock_scheduler: polls (ms before, frames before, how, lock us):");
    for (unsigned k = first; k < clock_scheduler_npolls && len < (int)sizeof buf - 48; k++) {
        unsigned i = k % CLOCK_SCHEDULER_POLL_LOG;
        len += snprintf(
            buf + len, sizeof buf - (size_t)len, " %.2f/%.0f/%c/%u",
            (double)(clock_scheduler_polls[last].ns - clock_scheduler_polls[i].ns) * 1e-6,
            (clock_scheduler_polls[last].time - clock_scheduler_polls[i].time) * MORNS_AUDIO_RATE,
            clock_scheduler_polls[i].how, clock_scheduler_polls[i].lock_us);
    }
    fprintf(stderr, "%s\n", buf);
}

// morns: frames after the block its due time falls in that an event is
// posted, 0 if on time (or scheduled after its due time: caught up at once).
static double clock_scheduler_late_frames(const clock_scheduler_event_t* event, double due_time,
                                          double clock_time) {
    const double block = CLOCK_SCHEDULER_BLOCK_S;
    double due_block = ceil(due_time / block - 1e-6) * block;
    double late = (clock_time - due_block) * MORNS_AUDIO_RATE;
    return late < 0.5 || due_block <= event->scheduled_time ? 0 : late;
}

// morns: logs one poll's late wakes, after the events lock is released: the
// worst lateness and how many, the wall time since the previous poll, how far
// that poll's sleep overshot, how long this poll waited for locks, and how
// many frames the counter moved meanwhile (more than one block in less than a
// block of wall time: the audio driver caught up back to back); then the
// poll history (once per poll).
static void clock_scheduler_log_late(double worst, int nlate, double clock_time, double prev_time,
                                     uint64_t now_ns, uint64_t prev_ns, uint64_t asked,
                                     uint64_t lock_ns) {
    if (nlate == 0 || prev_ns == 0) {
        return;
    }
    fprintf(stderr,
            "clock_scheduler: late wake +%.0f frames (%d event(s)): poll gap %.3f ms, sleep "
            "overshoot %.3f ms, lock wait %.3f ms, counter +%.0f frames since the previous poll\n",
            worst, nlate, (double)(now_ns - prev_ns) * 1e-6,
            ((double)now_ns - (double)asked) * 1e-6, (double)lock_ns * 1e-6,
            (clock_time - prev_time) * MORNS_AUDIO_RATE);
    clock_scheduler_dump_polls();
}

static void* clock_scheduler_tick_thread_run(void* p) {
    (void)p;
    clock_scheduler_event_t* event;
    double clock_beat;
    double clock_time;

    // morns: wake within a block of the due time even on a loaded machine.
    if (morns_thread_set_timer_priority(200, 1000) != 0) {
        fprintf(stderr, "clock_scheduler: timer priority not set; running at normal priority\n");
    }
    // morns: diagnostics for wakes after the block their target falls in.
    double prev_time = 0;            // counter seconds at the previous poll
    uint64_t prev_ns = 0, asked = 0; // monotonic ns: previous poll, its planned wake
    char how = '-';                  // how the previous wait ended (diagnostics)

    while (true) {
        if (clock_scheduler_thread_stop) {
            break;
        }
        // morns: an event scheduled from here on cuts the wait short.
        uint64_t gen = atomic_load(&clock_scheduler_gen);
        double wait = INFINITY; // seconds until the earliest due event
        bool pending = false;

        uint64_t wake_ns = morns_monotonic_ns();
        pthread_mutex_lock(&clock_scheduler_events_lock);

        clock_time = clock_get_system_time();
        clock_beat = clock_get_beats();
        double tempo = clock_get_tempo();
        double beat_duration = tempo > 0 ? 60.0 / tempo : INFINITY;
        uint64_t now_ns = morns_monotonic_ns();
        uint64_t lock_ns = now_ns - wake_ns; // lock waits (diagnostics)
        clock_scheduler_note_poll(now_ns, clock_time, how, lock_ns);

        // morns: collect the due events in due order, then post them (#160).
        clock_scheduler_due_t due[NUM_CLOCK_SCHEDULER_EVENTS];
        int ndue = 0, nlate = 0;
        double worst_late = 0;
        for (int i = 0; i < NUM_CLOCK_SCHEDULER_EVENTS; i++) {
            event = &clock_scheduler_events[i];

            if (event->ready) {
                if (clock_scheduler_event_due(event, clock_time, clock_beat)) {
                    clock_scheduler_due_t d =
                        clock_scheduler_due_at(event, i, clock_time, clock_beat, beat_duration);
                    double late = clock_scheduler_late_frames(event, d.due, clock_time);
                    if (late > 0) {
                        nlate++;
                        worst_late = fmax(worst_late, late);
                    }
                    int k = ndue++;
                    for (; k > 0 && due[k - 1].due > d.due; k--) {
                        due[k] = due[k - 1]; // stable: equal due times keep slot order
                    }
                    due[k] = d;
                } else if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
                    pending = true;
                    wait = fmin(wait, (event->sync_clock_beat - clock_beat) * beat_duration);
                } else {
                    pending = true;
                    wait = fmin(wait, event->sleep_clock_time - clock_time);
                }
            }
        }
        for (int k = 0; k < ndue; k++) {
            event = &clock_scheduler_events[due[k].index];
            clock_scheduler_post_clock_resume_event(event->thread_id, due[k].value);
            if (event->type == CLOCK_SCHEDULER_EVENT_SYNC) {
                event->sync_clock_beat = due[k].value; // the next sync counts from it
                event->sync_reset = false;
            }
            event->ready = false;
            clock_scheduler_release_hold(event); // morns
        }

        pthread_mutex_unlock(&clock_scheduler_events_lock);
        clock_scheduler_log_late(worst_late, nlate, clock_time, prev_time, now_ns, prev_ns, asked,
                                 lock_ns);

        prev_time = clock_time;
        prev_ns = now_ns;
        // morns: near the earliest due event, wake on each published block;
        // before that, sleep on a timer until the approach begins. Within a
        // block of the approach, wait for the block: the counter only moves
        // per block, so a shorter timer would re-poll the same counter.
        if (pending && wait <= CLOCK_SCHEDULER_APPROACH_S + CLOCK_SCHEDULER_BLOCK_S) {
            morns_time_source_block_waiting(true);
            asked = morns_monotonic_ns(); // diagnostics: no planned wake time
            how = morns_time_source_wait_block(CLOCK_SCHEDULER_MAX_WAIT_S) ? 'b' : 'B';
            continue;
        }
        morns_time_source_block_waiting(false);
        wait = pending ? fmin(wait - CLOCK_SCHEDULER_APPROACH_S, CLOCK_SCHEDULER_MAX_WAIT_S)
                       : CLOCK_SCHEDULER_IDLE_WAIT_S;
        asked = morns_monotonic_ns() + (uint64_t)(wait * 1e9);
        atomic_store(&clock_scheduler_timer_waiting, true);
        if (atomic_load(&clock_scheduler_gen) != gen) {
            how = 'g'; // scheduled during the poll: poll again
        } else {
            how = morns_time_source_wait_block(wait) ? 's' : 't';
        }
        atomic_store(&clock_scheduler_timer_waiting, false);
    }

    return NULL;
}

// morns: load summary (#160), at exit: polls and resumes over the run.
static void clock_scheduler_summary(void) {
    fprintf(stderr, "clock_scheduler: %u polls, %lld resumes posted\n", clock_scheduler_npolls,
            (long long)atomic_load(&clock_scheduler_posted));
}

void clock_scheduler_init() {
    atexit(clock_scheduler_summary);
    pthread_mutex_init(&clock_scheduler_events_lock, NULL);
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
    morns_time_source_signal_block();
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
            event->fast_hold = false; // morns: due at the next block at the earliest
            event->sync_reset = false;
            event->scheduled_time = clock_get_system_time();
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
            event->fast_hold = false; // morns: due at the next block at the earliest
            event->sync_reset = false;
            event->scheduled_time = clock_get_system_time();
            event->sync_beat = sync_beat;
            event->sync_clock_beat =
                clock_scheduler_next_clock_beat(clock_beat, sync_beat, sync_beat_offset);
            event->type = CLOCK_SCHEDULER_EVENT_SYNC;
        }

        pthread_mutex_unlock(&clock_scheduler_events_lock);
        // morns: re-plan a timer wait (see clock_scheduler_gen).
        atomic_fetch_add(&clock_scheduler_gen, 1);
        if (atomic_load(&clock_scheduler_timer_waiting)) {
            morns_time_source_signal_block();
        }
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
        event->fast_hold = false; // morns: due at the next block at the earliest
        event->scheduled_time = clock_time;
        event->thread_id = thread_id;
        event->sleep_time = seconds;
        event->sleep_clock_time = clock_time + seconds;
        event->type = CLOCK_SCHEDULER_EVENT_SLEEP;

        pthread_mutex_unlock(&clock_scheduler_events_lock);
        // morns: re-plan a timer wait (see clock_scheduler_gen).
        atomic_fetch_add(&clock_scheduler_gen, 1);
        if (atomic_load(&clock_scheduler_timer_waiting)) {
            morns_time_source_signal_block();
        }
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
            event->sync_reset = false; // morns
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
            event->sync_reset = true; // morns: resumes with the snapped beat (#160)
        }
    }

    pthread_mutex_unlock(&clock_scheduler_events_lock);
}
