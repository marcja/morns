// engine/platform/polls.c: see polls.h. Upstream runs one thread per poll
// that calls the poll and then sleeps its period (crone/src/Poll.h); here one
// thread serves every timer, sleeping to the earliest deadline on a
// cancellable sleeper (as matron/metro.c does). A started poll fires at once
// and then every period from there; a late timer skips the ticks it missed
// rather than catching up (upstream's call-then-sleep loop only drifts late).
#include "platform/polls.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "events.h"
#include "oracle.h"

#include "crone/crone_mixer.h"
#include "crone/crone_softcut.h"
#include "platform/cancellable_sleep.h"

const char* const morns_system_poll_names[MORNS_NUM_SYSTEM_POLLS] = {
    "cpu_peak",  "cpu_avg",   "amp_in_l",   "amp_in_r",
    "amp_out_l", "amp_out_r", "pitch_in_l", "pitch_in_r",
};

// Timers: the system polls, then the VU poll and the softcut phase poll.
enum {
    T_VU = MORNS_NUM_SYSTEM_POLLS,
    T_PHASE,
    T_COUNT,
};

#define NS_PER_S 1000000000ull
// Shortest period (a poll time of 0 or below would spin the thread).
#define MIN_PERIOD_NS 1000000ull
// Longest period: one day.
#define MAX_PERIOD_S 86400.0
// When nothing runs, the thread sleeps this long between checks.
#define IDLE_NS (3600ull * NS_PER_S)
// SC's registerPoll default, crone's VU and phase periods (Poll.h, ms).
#define SYSTEM_PERIOD_NS (NS_PER_S / 10)
#define VU_PERIOD_NS 50000000ull
#define PHASE_PERIOD_NS 1000000ull

struct timer {
    bool on;
    uint64_t period_ns;
    uint64_t deadline_ns;
};

// Guarded by sleeper.lock.
static morns_sleeper sleeper;
static struct timer timers[T_COUNT];
static bool thread_running = false;
static bool quit = false;
static pthread_t thread;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void init_once(void) {
    morns_sleeper_init(&sleeper);
    for (int i = 0; i < MORNS_NUM_SYSTEM_POLLS; ++i) {
        timers[i].period_ns = SYSTEM_PERIOD_NS;
    }
    timers[T_VU].period_ns = VU_PERIOD_NS;
    timers[T_PHASE].period_ns = PHASE_PERIOD_NS;
}

// The value system poll `idx` sends.
static float system_value(int idx) {
    switch (idx) {
    case 2:
    case 3:
        return crone_mixer_peak(false, idx - 2);
    case 4:
    case 5:
        return crone_mixer_peak(true, idx - 4);
    case 6:
    case 7:
        return -1.f;
    default:
        return 0.f;
    }
}

static void post_value(int idx) {
    union event_data* ev = event_data_new(EVENT_POLL_VALUE);
    ev->poll_value.idx = (uint32_t)idx;
    ev->poll_value.value = system_value(idx);
    event_post(ev);
}

// crone's vuPoll: each byte is 64 * the IEC taper position of the peak.
static void post_vu(void) {
    union event_data* ev = event_data_new(EVENT_POLL_IO_LEVELS);
    ev->poll_io_levels.value.bytes[0] = (uint8_t)(64 * crone_mixer_peak_pos(false, 0));
    ev->poll_io_levels.value.bytes[1] = (uint8_t)(64 * crone_mixer_peak_pos(false, 1));
    ev->poll_io_levels.value.bytes[2] = (uint8_t)(64 * crone_mixer_peak_pos(true, 0));
    ev->poll_io_levels.value.bytes[3] = (uint8_t)(64 * crone_mixer_peak_pos(true, 1));
    event_post(ev);
}

// crone's phasePoll: one event per voice whose quantized phase changed.
static void post_phases(void) {
    for (int i = 0; i < CRONE_SOFTCUT_NUM_VOICES; ++i) {
        float phase;
        if (crone_softcut_phase_changed(i, &phase)) {
            union event_data* ev = event_data_new(EVENT_POLL_SOFTCUT_PHASE);
            ev->softcut_phase.idx = (uint32_t)i;
            ev->softcut_phase.value = phase;
            event_post(ev);
        }
    }
}

static void fire(int t) {
    if (t == T_VU) {
        post_vu();
    } else if (t == T_PHASE) {
        post_phases();
    } else {
        post_value(t);
    }
}

static void* poll_thread(void* arg) {
    (void)arg;
    // Default priority, as crone's and SC's poll threads: a late poll only
    // delays a value, so it need not compete with the clock scheduler and
    // the metro thread at timer priority.
    pthread_mutex_lock(&sleeper.lock);
    while (!quit) {
        uint64_t now = morns_monotonic_ns();
        uint64_t next = now + IDLE_NS;
        for (int t = 0; t < T_COUNT; ++t) {
            struct timer* tm = &timers[t];
            if (!tm->on) {
                continue;
            }
            if (tm->deadline_ns <= now) {
                // Posted under the lock, so no event follows a stop.
                fire(t);
                tm->deadline_ns += tm->period_ns;
                if (tm->deadline_ns <= now) {
                    tm->deadline_ns = now + tm->period_ns;
                }
            }
            if (tm->deadline_ns < next) {
                next = tm->deadline_ns;
            }
        }
        uint64_t gen = sleeper.gen;
        pthread_mutex_unlock(&sleeper.lock);
        morns_sleep_until(&sleeper, gen, next);
        pthread_mutex_lock(&sleeper.lock);
    }
    pthread_mutex_unlock(&sleeper.lock);
    return NULL;
}

// Starts or stops timer t; a start fires at once.
static void set_state(int t, bool on) {
    pthread_once(&once, init_once);
    pthread_mutex_lock(&sleeper.lock);
    if (on && !thread_running && !quit) {
        if (pthread_create(&thread, NULL, poll_thread, NULL) == 0) {
            thread_running = true;
        }
    }
    timers[t].on = on;
    timers[t].deadline_ns = morns_monotonic_ns();
    morns_sleeper_cancel_locked(&sleeper);
    pthread_mutex_unlock(&sleeper.lock);
}

static bool system_idx_ok(int idx) {
    return idx >= 0 && idx < MORNS_NUM_SYSTEM_POLLS;
}

// Engine polls (indices from MORNS_NUM_SYSTEM_POLLS on) come with M2: no
// engine reports any, so Lua never names one.
void o_set_poll_state(int idx, bool state) {
    if (system_idx_ok(idx)) {
        set_state(idx, state);
    }
}

// As SC's CronePoll: the new period applies from the next deadline on.
void o_set_poll_time(int idx, float dt) {
    if (!system_idx_ok(idx)) {
        return;
    }
    pthread_once(&once, init_once);
    // Capped at a day before the conversion: a huge time (math.huge) would
    // overflow uint64, wrap the deadline and spin the thread. NaN is 0.
    double sec = dt > 0.f ? (double)dt : 0.0;
    if (sec > MAX_PERIOD_S) {
        sec = MAX_PERIOD_S;
    }
    uint64_t ns = (uint64_t)(sec * (double)NS_PER_S);
    if (ns < MIN_PERIOD_NS) {
        ns = MIN_PERIOD_NS;
    }
    pthread_mutex_lock(&sleeper.lock);
    timers[idx].period_ns = ns;
    pthread_mutex_unlock(&sleeper.lock);
}

// SC answers /poll/request/value with one /poll/value at once.
void o_request_poll_value(int idx) {
    if (system_idx_ok(idx)) {
        post_value(idx);
    }
}

void o_poll_start_vu(void) {
    set_state(T_VU, true);
}

void o_poll_stop_vu(void) {
    set_state(T_VU, false);
}

void o_poll_start_cut_phase(void) {
    set_state(T_PHASE, true);
}

void o_poll_stop_cut_phase(void) {
    set_state(T_PHASE, false);
}

void morns_polls_deinit(void) {
    pthread_once(&once, init_once);
    pthread_mutex_lock(&sleeper.lock);
    quit = true;
    for (int t = 0; t < T_COUNT; ++t) {
        timers[t].on = false;
    }
    bool join = thread_running;
    thread_running = false;
    morns_sleeper_cancel_locked(&sleeper);
    pthread_mutex_unlock(&sleeper.lock);
    if (join) {
        pthread_join(thread, NULL);
    }
}
