// engine/platform/time_source.c: the driver thread for the audio loop, and
// jack_client.h's time, CPU-load and xrun calls; see time_source.h.
// Upstream jack_client.c was never copied (#110): JACK ports and connections
// stay stubs in platform/stubs.c.
#include "platform/time_source.h"

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/semaphore.h>
#include <mach/task.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "crone/crone_softcut.h"
#include "events.h"
#include "jack_client.h"
#include "platform/cancellable_sleep.h"
#include "platform/log.h"
#include "rt/audio_loop.h"
#include "rt/block_wake.h"
#include "rt/input_hook.h"

double jack_sample_rate = MORNS_AUDIO_RATE;

static pthread_t g_thread;
static bool g_running;
static atomic_bool g_stop;
static _Atomic int64_t g_limit; // frames, or -1
static int64_t g_duration;      // frames, or -1 (as given to start)
static bool g_from_init;        // the limit counts from init done
static atomic_bool g_fast;      // --fast was asked for (read by timer threads)
static atomic_bool g_fast_on;   // --fast and init() is done: run back to back
static bool g_went_fast;        // the driver ran unpaced blocks
static mach_timebase_info_data_t g_tb;
static uint64_t g_t0, g_t_end; // mach ticks: driver start, driver end
static atomic_uint g_xruns;    // since the last jack_client_get_xrun_count()
static atomic_uint g_xruns_total;
// Each late episode's frames (#195), from init done once it is known: the
// counter stood at `from` while the process stalled and caught up by `to`
// (the first block on time again). Written by the driver only, logged by
// stop after the join.
enum { MAX_XRUN_LOG = 8 };
struct xrun_span {
    int64_t from, to; // to: -1 while the episode lasts
};
static struct xrun_span g_xrun_log[MAX_XRUN_LOG];
static unsigned g_nxrun_log;
static _Atomic int64_t g_init_frame = -1; // counter at init done, or -1
static unsigned g_input_stalls;           // --fast waits on an input handler cut off at 2 s
static unsigned g_gate_stalls;            // --fast waits on a gate (#112) cut off at 2 s
enum { MAX_FAST_GATES = 4 };
static _Atomic(morns_fast_gate) g_gates[MAX_FAST_GATES];
static atomic_int g_num_gates;
static _Atomic float g_cpu_load; // percent of the block period, smoothed
// Results of the driver's thread_policy_set calls, logged by stop (the
// driver itself never logs).
static kern_return_t g_rt_kr, g_std_kr;

// Mach ticks for a frame count at 48 kHz.
static uint64_t frames_to_ticks(int64_t frames) {
    __uint128_t ns = (__uint128_t)frames * 1000000000u / MORNS_AUDIO_RATE;
    return (uint64_t)(ns * g_tb.denom / g_tb.numer);
}

static void sleep_us(long us) {
    struct timespec ts = {0, us * 1000};
    nanosleep(&ts, NULL);
}

// A bounded run is over: let the handlers of input events due by now run
// before EVENT_QUIT is queued behind them (at most 2 s of wall time).
static void wait_for_due_inputs(void) {
    const int64_t end = morns_audio_loop_frames();
    for (int i = 0; i < 20000 && morns_input_hook_unhandled_due() <= end; i++)
        sleep_us(100);
}

static double ticks_to_seconds(uint64_t ticks) {
    return (double)ticks * g_tb.numer / g_tb.denom * 1e-9;
}

// Time-constraint (real-time) scheduling for the paced driver: one block
// period, up to a quarter of it computing.
static kern_return_t set_realtime(void) {
    const uint32_t period = (uint32_t)frames_to_ticks(MORNS_AUDIO_BLOCK);
    thread_time_constraint_policy_data_t p = {
        .period = period,
        .computation = period / 4,
        .constraint = period,
        .preemptible = 1,
    };
    return thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                             (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

// True while any --fast gate holds the block starting at `frame`.
static bool fast_gates_hold(int64_t frame) {
    const int n = atomic_load_explicit(&g_num_gates, memory_order_acquire);
    for (int i = 0; i < n; i++) {
        morns_fast_gate g = atomic_load_explicit(&g_gates[i], memory_order_acquire);
        if (g && g(frame))
            return true;
    }
    return false;
}

int morns_time_source_add_fast_gate(morns_fast_gate gate) {
    const int i = atomic_load(&g_num_gates);
    if (i >= MAX_FAST_GATES)
        return -1;
    atomic_store_explicit(&g_gates[i], gate, memory_order_release);
    atomic_store_explicit(&g_num_gates, i + 1, memory_order_release);
    return 0;
}

// Block waits (#112): a mach semaphore, which the driver signals through
// rt/block_wake.h. If it cannot be created (#148), waits fall back to a
// cancellable sleep, so the clock scheduler, at time-constraint priority,
// sleeps out each wait instead of spinning on a failing semaphore call.
static semaphore_t g_block_sem = MACH_PORT_NULL;
static bool g_block_sem_ok;
static morns_sleeper g_block_fallback;
static pthread_once_t g_block_once = PTHREAD_ONCE_INIT;
static kern_return_t g_block_sem_kr = KERN_SUCCESS; // logged by start

static void block_sem_create(void) {
    morns_sleeper_init(&g_block_fallback);
    g_block_sem_kr = semaphore_create(mach_task_self(), &g_block_sem, SYNC_POLICY_FIFO, 0);
    g_block_sem_ok = g_block_sem_kr == KERN_SUCCESS;
    morns_block_wake_set_semaphore(g_block_sem_ok ? g_block_sem : MACH_PORT_NULL);
}

void morns_time_source_block_waiting(bool on) {
    pthread_once(&g_block_once, block_sem_create);
    morns_block_wake_set_waiting(on);
}

bool morns_time_source_wait_block(double timeout_s) {
    pthread_once(&g_block_once, block_sem_create);
    if (!g_block_sem_ok) {
        // No per-block signal: the wait ends at its timeout or at
        // morns_time_source_signal_block.
        const uint64_t gen = morns_sleeper_gen(&g_block_fallback);
        return !morns_sleep_until(&g_block_fallback, gen,
                                  morns_monotonic_ns() + (uint64_t)(timeout_s * 1e9));
    }
    mach_timespec_t ts = {(unsigned)timeout_s, (int)((timeout_s - (unsigned)timeout_s) * 1e9)};
    return semaphore_timedwait(g_block_sem, ts) == KERN_SUCCESS;
}

void morns_time_source_signal_block(void) {
    pthread_once(&g_block_once, block_sem_create);
    if (g_block_sem_ok)
        semaphore_signal(g_block_sem);
    else
        morns_sleeper_cancel(&g_block_fallback);
}

bool morns_time_source_fast(void) {
    return g_fast;
}

static void* driver(void* arg) {
    (void)arg;
    // --fast runs at normal priority throughout, paced or not.
    if (!g_fast)
        g_rt_kr = set_realtime();
    const uint64_t period = frames_to_ticks(MORNS_AUDIO_BLOCK);
    bool late = false; // inside a late episode (one xrun per episode)
    for (;;) {
        if (atomic_load_explicit(&g_stop, memory_order_relaxed))
            break;
        const int64_t frames = morns_audio_loop_frames();
        const int64_t limit = atomic_load_explicit(&g_limit, memory_order_acquire);
        int n = MORNS_AUDIO_BLOCK;
        if (limit >= 0) {
            if (frames >= limit)
                break;
            if (limit - frames < n)
                n = (int)(limit - frames);
        }
        if (!atomic_load_explicit(&g_fast_on, memory_order_acquire)) {
            // Block k runs when the wall clock reaches the end of block k, so
            // the counter never runs ahead of wall time. Deadlines come from
            // the start time, so pacing error does not accumulate. A late
            // block runs at once: catch-up is unbounded on purpose, so the
            // counter keeps agreeing with wall-time metros and util.time
            // (ADR 0025). mach_absolute_time stops during system sleep, so
            // only a stall of this process (SIGSTOP, a debugger) causes a
            // long catch-up. One xrun per late episode: from the first block
            // more than a period late until a block is on time again.
            const uint64_t deadline = g_t0 + frames_to_ticks(frames + n);
            const uint64_t now = mach_absolute_time();
            if (now < deadline) {
                if (late && g_nxrun_log <= MAX_XRUN_LOG)
                    g_xrun_log[g_nxrun_log - 1].to = frames;
                late = false;
                mach_wait_until(deadline);
            } else if (now - deadline > period && !late) {
                late = true;
                atomic_fetch_add_explicit(&g_xruns, 1, memory_order_relaxed);
                if (g_nxrun_log < MAX_XRUN_LOG)
                    g_xrun_log[g_nxrun_log] = (struct xrun_span){frames, -1};
                g_nxrun_log++;
            }
        } else {
            g_went_fast = true;
            // Back to back, but never drop output: wait for the writer. Only
            // --fast, which runs at normal priority, may wait on the non-RT
            // writer; the paced path never waits on ring space.
            while (morns_audio_ring_space() < MORNS_AUDIO_BLOCK && morns_audio_ring_enabled() &&
                   !atomic_load_explicit(&g_stop, memory_order_relaxed)) {
                struct timespec ts = {0, 1000000};
                nanosleep(&ts, NULL);
            }
            // --inputs: an event due by this block's start was delivered at
            // that boundary; run on only once its handler has (the lua frame
            // then stays in the block it was due in).
            // At most 2 s of wall time per block: a stuck handler stalls
            // the run, not hangs it (counted, logged at stop).
            const uint64_t give_up = mach_absolute_time() + frames_to_ticks(2 * MORNS_AUDIO_RATE);
            while (morns_input_hook_unhandled_due() <= frames &&
                   !atomic_load_explicit(&g_stop, memory_order_relaxed)) {
                if (mach_absolute_time() >= give_up) {
                    g_input_stalls++;
                    break;
                }
                sleep_us(20);
            }
            // Clock events (#112): a gate holds the counter at a due event
            // until its handler has run. Same 2 s cut-off per block.
            const uint64_t gate_give_up =
                mach_absolute_time() + frames_to_ticks(2 * MORNS_AUDIO_RATE);
            while (fast_gates_hold(frames) &&
                   !atomic_load_explicit(&g_stop, memory_order_relaxed)) {
                if (mach_absolute_time() >= gate_give_up) {
                    g_gate_stalls++;
                    break;
                }
                sleep_us(20);
            }
        }
        const uint64_t a = mach_absolute_time();
        morns_audio_loop_process(n);
        // #112: the clock scheduler waits on published blocks near a due event.
        morns_block_wake_waiter();
        const uint64_t b = mach_absolute_time();
        // jack_cpu_load: DSP time as a percent of the block period, smoothed.
        const float load = (float)(100.0 * (double)(b - a) / (double)period);
        const float prev = atomic_load_explicit(&g_cpu_load, memory_order_relaxed);
        atomic_store_explicit(&g_cpu_load, prev + 0.05f * (load - prev), memory_order_relaxed);
    }
    g_t_end = mach_absolute_time();
    const int64_t limit = atomic_load(&g_limit);
    if (limit >= 0 && morns_audio_loop_frames() >= limit) {
        // event_post allocates and locks: leave real-time scheduling first.
        if (!g_fast) {
            thread_standard_policy_data_t sp = {0};
            g_std_kr =
                thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_STANDARD_POLICY,
                                  (thread_policy_t)&sp, THREAD_STANDARD_POLICY_COUNT);
        }
        // Still real-time if the policy could not be dropped: don't sleep.
        if (g_std_kr == KERN_SUCCESS)
            wait_for_due_inputs();
        event_post(event_data_new(EVENT_QUIT));
    }
    return NULL;
}

int morns_time_source_start(double duration_s, bool fast) {
    if (g_running)
        return 0;
    mach_timebase_info(&g_tb);
    g_duration = duration_s < 0 ? -1 : (int64_t)(duration_s * MORNS_AUDIO_RATE + 0.5);
    atomic_store(&g_limit, g_from_init ? -1 : g_duration);
    g_fast = fast;
    g_went_fast = false;
    g_rt_kr = g_std_kr = KERN_SUCCESS;
    g_input_stalls = 0;
    g_gate_stalls = 0;
    g_nxrun_log = 0;
    atomic_store(&g_init_frame, -1);
    atomic_store(&g_fast_on, false);
    atomic_store(&g_stop, false);
    // The wall time of counter 0, for tests that compare util.time() with
    // _morns.sample_time(): read next to the mach start time.
    struct timeval tv;
    gettimeofday(&tv, NULL);
    g_t0 = mach_absolute_time();
    g_t_end = 0;
    pthread_once(&g_block_once, block_sem_create); // before the driver signals it
    morns_audio_loop_set_driver_running(true);
    int err = pthread_create(&g_thread, NULL, driver, NULL);
    if (err) {
        morns_audio_loop_set_driver_running(false);
        morns_log("cannot start the audio thread: %s", strerror(err));
        return -1;
    }
    g_running = true;
    if (g_block_sem_kr != KERN_SUCCESS)
        morns_log("audio: block semaphore not created (%d); block waits fall back to timed sleeps",
                  (int)g_block_sem_kr);
    morns_log("audio start: wall=%.6f mode=%s", (double)tv.tv_sec + (double)tv.tv_usec * 1e-6,
              fast ? "fast" : "paced");
    return 0;
}

void morns_time_source_limit_from_init(void) {
    g_from_init = true;
}

void morns_time_source_init_done(int64_t init_frame) {
    atomic_store_explicit(&g_init_frame, init_frame, memory_order_release);
    if (g_from_init && g_duration >= 0)
        atomic_store_explicit(&g_limit, init_frame + g_duration, memory_order_release);
    if (g_fast)
        atomic_store_explicit(&g_fast_on, true, memory_order_release);
}

void morns_time_source_stop(void) {
    if (!g_running)
        return;
    atomic_store(&g_stop, true);
    pthread_join(g_thread, NULL);
    morns_audio_loop_set_driver_running(false);
    g_running = false;
    if (g_rt_kr != KERN_SUCCESS)
        morns_log("audio: real-time thread policy not set (%d); ran at normal priority",
                  (int)g_rt_kr);
    if (g_std_kr != KERN_SUCCESS)
        morns_log("audio: could not drop real-time policy before quitting (%d)", (int)g_std_kr);
    if (g_gate_stalls)
        morns_log("audio: --fast gave up waiting for a clock event %u time(s) (2 s each)",
                  g_gate_stalls);
    if (g_input_stalls)
        morns_log("audio: --fast gave up waiting for an input handler %u time(s) (2 s each)",
                  g_input_stalls);
    const int64_t frames = morns_audio_loop_frames();
    const double wall = ticks_to_seconds(g_t_end - g_t0);
    char drift[32] = "n/a"; // unpaced blocks: counter and wall clock part ways
    if (!g_went_fast)
        snprintf(drift, sizeof drift, "%+.3f ms",
                 ((double)frames / MORNS_AUDIO_RATE - wall) * 1000.0);
    atomic_fetch_add(&g_xruns_total, atomic_exchange(&g_xruns, 0));
    morns_log("audio stop: frames=%lld wall=%.4f s drift=%s xruns=%u dropped=%llu mode=%s",
              (long long)frames, wall, drift, atomic_load(&g_xruns_total),
              (unsigned long long)morns_audio_ring_dropped(), g_fast ? "fast" : "paced");
    // Trace frames (input:morns's trace.jsonl) count from init done.
    const int64_t f0 = atomic_load(&g_init_frame);
    for (unsigned i = 0; i < g_nxrun_log && i < MAX_XRUN_LOG; i++) {
        const int64_t from = g_xrun_log[i].from;
        const int64_t to = g_xrun_log[i].to >= 0 ? g_xrun_log[i].to : frames; // late to the end
        if (f0 >= 0 && from >= f0)
            morns_log("audio xrun: frames %lld to %lld from init done", (long long)(from - f0),
                      (long long)(to - f0));
        else
            morns_log("audio xrun: counter frames %lld to %lld, before init done", (long long)from,
                      (long long)to);
    }
    if (g_nxrun_log > MAX_XRUN_LOG)
        morns_log("audio xrun: %u more not logged", g_nxrun_log - MAX_XRUN_LOG);
}

double morns_sample_time(void) {
    return (double)morns_audio_loop_frames() / MORNS_AUDIO_RATE;
}

double morns_mono_time(void) {
    return g_t0 ? ticks_to_seconds(mach_absolute_time() - g_t0) : 0.0;
}

// --- jack_client.h
// The audio system is the time source above; main.c starts it after setup.
// Softcut's buffers are paged in and wired here, before the first block.
int jack_client_init(void) {
    jack_sample_rate = MORNS_AUDIO_RATE;
    crone_softcut_init();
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
    atomic_fetch_add(&g_xruns_total, n);
    return n;
}
