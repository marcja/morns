// engine/platform/time_source.c: the driver thread for the audio loop, and
// jack_client.h's time, CPU-load and xrun calls; see time_source.h.
// Upstream jack_client.c was never copied (#110): JACK ports and connections
// stay stubs in platform/stubs.c.
#include "platform/time_source.h"

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "events.h"
#include "jack_client.h"
#include "platform/log.h"
#include "rt/audio_loop.h"

double jack_sample_rate = MORNS_AUDIO_RATE;

static pthread_t g_thread;
static bool g_running;
static atomic_bool g_stop;
static int64_t g_limit; // frames, or -1
static bool g_fast;
static mach_timebase_info_data_t g_tb;
static uint64_t g_t0, g_t_end; // mach ticks: driver start, driver end
static atomic_uint g_xruns;    // since the last jack_client_get_xrun_count()
static unsigned g_xruns_total;
static _Atomic float g_cpu_load; // percent of the block period, smoothed

// Mach ticks for a frame count at 48 kHz.
static uint64_t frames_to_ticks(int64_t frames) {
    __uint128_t ns = (__uint128_t)frames * 1000000000u / MORNS_AUDIO_RATE;
    return (uint64_t)(ns * g_tb.denom / g_tb.numer);
}

static double ticks_to_seconds(uint64_t ticks) {
    return (double)ticks * g_tb.numer / g_tb.denom * 1e-9;
}

// Time-constraint (real-time) scheduling for the paced driver: one block
// period, up to a quarter of it computing.
static void set_realtime(void) {
    const uint32_t period = (uint32_t)frames_to_ticks(MORNS_AUDIO_BLOCK);
    thread_time_constraint_policy_data_t p = {
        .period = period,
        .computation = period / 4,
        .constraint = period,
        .preemptible = 1,
    };
    kern_return_t kr =
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    if (kr != KERN_SUCCESS)
        morns_log("audio: real-time thread policy not set (%d); running at normal priority",
                  (int)kr);
}

static void* driver(void* arg) {
    (void)arg;
    if (!g_fast)
        set_realtime();
    const uint64_t period = frames_to_ticks(MORNS_AUDIO_BLOCK);
    for (;;) {
        if (atomic_load_explicit(&g_stop, memory_order_relaxed))
            break;
        const int64_t frames = morns_audio_loop_frames();
        int n = MORNS_AUDIO_BLOCK;
        if (g_limit >= 0) {
            if (frames >= g_limit)
                break;
            if (g_limit - frames < n)
                n = (int)(g_limit - frames);
        }
        if (!g_fast) {
            // Block k runs when the wall clock reaches the end of block k, so
            // the counter never runs ahead of wall time. Deadlines come from
            // the start time, so pacing error does not accumulate; a late
            // block runs at once (catching up) and a block more than one
            // period late counts as an xrun.
            const uint64_t deadline = g_t0 + frames_to_ticks(frames + n);
            const uint64_t now = mach_absolute_time();
            if (now < deadline)
                mach_wait_until(deadline);
            else if (now - deadline > period)
                atomic_fetch_add_explicit(&g_xruns, 1, memory_order_relaxed);
        } else {
            // Back to back, but never drop output: wait for the writer. Only
            // --fast, which runs at normal priority, may wait on the non-RT
            // writer; the paced path never waits on ring space.
            while (morns_audio_ring_space() < MORNS_AUDIO_BLOCK && morns_audio_ring_enabled() &&
                   !atomic_load_explicit(&g_stop, memory_order_relaxed)) {
                struct timespec ts = {0, 1000000};
                nanosleep(&ts, NULL);
            }
        }
        const uint64_t a = mach_absolute_time();
        morns_audio_loop_process(n);
        const uint64_t b = mach_absolute_time();
        // jack_cpu_load: DSP time as a percent of the block period, smoothed.
        const float load = (float)(100.0 * (double)(b - a) / (double)period);
        const float prev = atomic_load_explicit(&g_cpu_load, memory_order_relaxed);
        atomic_store_explicit(&g_cpu_load, prev + 0.05f * (load - prev), memory_order_relaxed);
    }
    g_t_end = mach_absolute_time();
    if (g_limit >= 0 && morns_audio_loop_frames() >= g_limit) {
        // event_post allocates and locks: leave real-time scheduling first.
        if (!g_fast) {
            thread_standard_policy_data_t sp = {0};
            thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_STANDARD_POLICY,
                              (thread_policy_t)&sp, THREAD_STANDARD_POLICY_COUNT);
        }
        event_post(event_data_new(EVENT_QUIT));
    }
    return NULL;
}

int morns_time_source_start(double duration_s, bool fast) {
    if (g_running)
        return 0;
    mach_timebase_info(&g_tb);
    g_limit = duration_s < 0 ? -1 : (int64_t)(duration_s * MORNS_AUDIO_RATE + 0.5);
    g_fast = fast;
    atomic_store(&g_stop, false);
    g_t0 = mach_absolute_time();
    g_t_end = 0;
    int err = pthread_create(&g_thread, NULL, driver, NULL);
    if (err) {
        morns_log("cannot start the audio thread: %s", strerror(err));
        return -1;
    }
    g_running = true;
    return 0;
}

void morns_time_source_stop(void) {
    if (!g_running)
        return;
    atomic_store(&g_stop, true);
    pthread_join(g_thread, NULL);
    g_running = false;
    const int64_t frames = morns_audio_loop_frames();
    const double wall = ticks_to_seconds(g_t_end - g_t0);
    const double drift_ms = ((double)frames / MORNS_AUDIO_RATE - wall) * 1000.0;
    g_xruns_total += atomic_load(&g_xruns);
    morns_log("audio stop: frames=%lld wall=%.4f s drift=%+.3f ms xruns=%u dropped=%llu mode=%s",
              (long long)frames, wall, drift_ms, g_xruns_total,
              (unsigned long long)morns_audio_ring_dropped(), g_fast ? "fast" : "paced");
}

double morns_sample_time(void) {
    return (double)morns_audio_loop_frames() / MORNS_AUDIO_RATE;
}

// --- jack_client.h
// The audio system is the time source above; main.c starts it after setup.
int jack_client_init(void) {
    jack_sample_rate = MORNS_AUDIO_RATE;
    return 0;
}

void jack_client_deinit(void) {
    morns_time_source_stop();
}

// Upstream interpolates JACK's frame time within a block; this counter moves
// in whole 64-frame blocks (1.33 ms).
double jack_client_get_current_time(void) {
    return morns_sample_time();
}

float jack_client_get_cpu_load(void) {
    return atomic_load_explicit(&g_cpu_load, memory_order_relaxed);
}

uint32_t jack_client_get_xrun_count(void) {
    uint32_t n = atomic_exchange(&g_xruns, 0);
    g_xruns_total += n;
    return n;
}
