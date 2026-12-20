// engine/platform/input_morns.c: the input:morns io type (ticket #114); see
// inputs.h. It plays a morns-inputs/1 file against the sample counter:
//
// - A block hook on the audio thread (rt/input_hook.c) wakes the delivery
//   thread once per event when it falls due by the end of the current block.
// - The delivery thread (input_setup's poll thread, hardware/input.c; QoS
//   user-interactive) waits until the counter reaches init_frame + the
//   event's frame, so an event is delivered at the first 64-frame block
//   boundary at or after its frame, and posts it to the matron event queue.
//   Events run in file order.
// - Each handled event moves the handled mark (input_hook.h) to the next
//   posted event's due frame; the --fast driver waits on it, and the end of a
//   bounded run waits for events due by then (platform/time_source.c).
// - key and enc call _norns.key/_norns.enc through weaver's w_handle_key and
//   w_handle_enc (as /remote/key and /remote/enc do on norns, with the full
//   integer delta); screen redraws and calls _norns.screen_export_png with
//   <out>/screen-NNN.png. grid calls _norns.grid.key through the virtual
//   grid (devices/virtual_grid.h, ticket #122) when --grid added it;
//   without --grid, and for midi (M4), the event goes to the compat log as
//   input-unsupported.
//
// <out>/trace.jsonl gets drive.py's records: {"src":"driver","scheduled"} as
// an event is posted, {"src":"lua"} as the handler is called (weaver.c for
// key and enc, the screen and grid events here), and start/end brackets. Frames are
// sample-counter frames since frame 0 (the first block boundary after init()
// returned). Without --out there is no trace and screen events are skipped.
#include <lauxlib.h>
#include <lua.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/semaphore.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devices/virtual_grid.h"
#include "event_custom.h"
#include "events.h"
#include "hardware/input.h"
#include "platform/compat_log.h"
#include "platform/inputs.h"
#include "rt/audio_loop.h"
#include "rt/input_hook.h"
#include "weaver.h"

static const struct morns_inputs* g_in;
static const char* g_out_dir;

static semaphore_t g_sem;
static atomic_bool g_sem_made;
static atomic_bool g_stop;
static atomic_bool g_thread_running;
static _Atomic int64_t g_frame0 = -1; // counter at frame 0 of the file

static pthread_mutex_t g_trace_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE* g_trace;
static int g_screens_posted; // delivery thread
static int g_screens_run;    // main thread

// The virtual grid is added during boot, before the delivery thread starts
// (morns_input_morns_start); read once there.
static atomic_bool g_grid;

// Posted to the event queue (and so handled by weave()): key, enc, screen
// when there is an --out dir, and grid when there is a virtual grid.
static bool posted(const struct morns_input_event* e) {
    return e->type == MORNS_INPUT_KEY || e->type == MORNS_INPUT_ENC ||
           (e->type == MORNS_INPUT_SCREEN && g_out_dir) ||
           (e->type == MORNS_INPUT_GRID && atomic_load(&g_grid));
}

// Counter frame of the first posted event at index >= k, or INT64_MAX.
static int64_t posted_due_from(size_t k) {
    for (; k < g_in->count; k++)
        if (posted(&g_in->events[k]))
            return atomic_load(&g_frame0) + g_in->events[k].frame;
    return INT64_MAX;
}

static int64_t now_frame(void) {
    return morns_audio_loop_frames() - atomic_load(&g_frame0);
}

// One trace line, formatted into line (no lock, no I/O); fmt is the record
// between the braces.
static void trace_fmt(char* line, size_t size, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void trace_fmt(char* line, size_t size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    line[0] = '{';
    vsnprintf(line + 1, size - 1, fmt, ap);
    va_end(ap);
}

// Writes one formatted line (trace_fmt) to the trace.
static void trace_write(const char* line) {
    pthread_mutex_lock(&g_trace_lock);
    if (g_trace) {
        fputs(line, g_trace);
        fputs("}\n", g_trace);
        fflush(g_trace);
    }
    pthread_mutex_unlock(&g_trace_lock);
}

static void trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void trace(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    line[0] = '{';
    vsnprintf(line + 1, sizeof line - 1, fmt, ap);
    va_end(ap);
    trace_write(line);
}

// Diagnostics (#151, #159): the event whose handler is running (main thread
// only; NULL for key/enc from any other source), so a handler that runs a
// block late after its post is logged, at most 4 times, for input:morns only.
static const struct morns_input_event* g_cur;
static unsigned g_late_handlers;

void morns_input_trace_lua(const char* type, int n, int v) {
    if (atomic_load(&g_frame0) < 0)
        return;
    const bool key = strcmp(type, "key") == 0;
    const int64_t pf = g_cur ? g_cur->post_frame : 0;
    const int64_t hf = now_frame();
    if (g_cur && hf - pf >= MORNS_AUDIO_BLOCK && g_late_handlers++ < 4) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        fprintf(stderr,
                "input:morns: late handler: %s posted at frame %lld, handled at %lld, %.2f ms "
                "after the post\n",
                type, (long long)pf, (long long)hf,
                (double)(mach_absolute_time() - g_cur->post_t) * tb.numer / tb.denom / 1e6);
    }
    trace("\"frame\":%lld,\"src\":\"lua\",\"type\":\"%s\",\"n\":%d,\"%s\":%d",
          (long long)now_frame(), type, n, key ? "z" : "d", v);
}

// --- main thread: the event handler

static void weave(lua_State* l, void* value, void* context) {
    (void)context;
    const struct morns_input_event* e = value;
    switch (e->type) {
    case MORNS_INPUT_KEY:
        g_cur = e;
        w_handle_key(e->n, e->v);
        g_cur = NULL;
        break;
    case MORNS_INPUT_ENC:
        g_cur = e;
        w_handle_enc(e->n, e->v);
        g_cur = NULL;
        break;
    case MORNS_INPUT_SCREEN: {
        // As drive.py: redraw first, so a lazily redrawing script shows its
        // current state (docs/harness/input-format.md, "Limits for M1").
        char name[32], path[1100];
        snprintf(name, sizeof name, "screen-%03d.png", ++g_screens_run);
        snprintf(path, sizeof path, "%s/%s", g_out_dir, name);
        lua_getglobal(l, "redraw");
        if (lua_isfunction(l, -1) && lua_pcall(l, 0, 0, 0) != LUA_OK)
            fprintf(stderr, "redraw: %s\n", lua_tostring(l, -1));
        lua_settop(l, 0);
        lua_getglobal(l, "_norns");
        lua_getfield(l, -1, "screen_export_png");
        lua_pushstring(l, path);
        if (lua_pcall(l, 1, 0, 0) != LUA_OK)
            fprintf(stderr, "screen_export_png: %s\n", lua_tostring(l, -1));
        lua_settop(l, 0);
        trace("\"frame\":%lld,\"src\":\"lua\",\"type\":\"screen\",\"file\":\"%s\"",
              (long long)now_frame(), name);
        break;
    }
    case MORNS_INPUT_GRID:
        trace("\"frame\":%lld,\"src\":\"lua\",\"type\":\"grid\",\"x\":%d,\"y\":%d,\"z\":%d",
              (long long)now_frame(), e->x, e->y, e->z);
        morns_virtual_grid_key(e->x, e->y, e->z);
        break;
    default:
        break;
    }
    // Handled: the --fast driver may now run past this event's block.
    morns_input_hook_set_unhandled_due(posted_due_from((size_t)(e - g_in->events) + 1));
}

static struct event_custom_ops g_event_ops = {
    .type_name = "input:morns",
    .weave = weave,
    .free = NULL, // value points into the loaded file, kept until exit
};

// --- delivery thread

static void set_rt(bool on);

// Runs as the wait ends, still time-constraint (wait_for), so an event the
// main thread handles is posted at the boundary. Dropping the policy before
// the post let other threads take the CPU under load (a parallel `just
// check`): posts went out up to 4 ms, a block or more, after the boundary
// with no xrun (#195). The driver record is formatted first and written after
// the post: the trace lock and its fflush, shared with the main thread, never
// delay the post. Readers join driver and lua records on order per type, not
// on file position (docs/harness/input-format.md).
static void deliver(struct morns_input_event* e) {
    const long long fr = (long long)now_frame(), at = (long long)e->frame;
    char detail[96], line[256];
    if (!posted(e))
        set_rt(false); // compat log only: no deadline
    switch (e->type) {
    case MORNS_INPUT_KEY:
        trace_fmt(line, sizeof line,
                  "\"frame\":%lld,\"n\":%d,\"scheduled\":%lld,\"src\":\"driver\",\"type\":\"key\","
                  "\"z\":%d",
                  fr, e->n, at, e->v);
        break;
    case MORNS_INPUT_ENC:
        trace_fmt(line, sizeof line,
                  "\"d\":%d,\"frame\":%lld,\"n\":%d,\"scheduled\":%lld,\"src\":\"driver\","
                  "\"type\":\"enc\"",
                  e->v, fr, e->n, at);
        break;
    case MORNS_INPUT_SCREEN:
        if (!g_out_dir)
            return;
        trace_fmt(
            line, sizeof line,
            "\"file\":\"screen-%03d.png\",\"frame\":%lld,\"scheduled\":%lld,\"src\":\"driver\","
            "\"type\":\"screen\"",
            ++g_screens_posted, fr, at);
        break;
    case MORNS_INPUT_MIDI:
        snprintf(detail, sizeof detail, "midi event at frame %lld not delivered (MIDI is M4)", at);
        morns_compat_log("input-unsupported", detail);
        return;
    case MORNS_INPUT_GRID:
        if (!atomic_load(&g_grid)) {
            snprintf(detail, sizeof detail,
                     "grid x=%d y=%d z=%d at frame %lld not delivered (no --grid)", e->x, e->y,
                     e->z, at);
            morns_compat_log("input-unsupported", detail);
            return;
        }
        trace_fmt(line, sizeof line,
                  "\"frame\":%lld,\"scheduled\":%lld,\"src\":\"driver\",\"type\":\"grid\","
                  "\"x\":%d,\"y\":%d,\"z\":%d",
                  fr, at, e->x, e->y, e->z);
        break;
    }
    e->post_frame = now_frame();
    e->post_t = mach_absolute_time();
    event_post(event_custom_new(&g_event_ops, (void*)e, NULL));
    trace_write(line);
}

// Waits until the counter reaches due; false if stopped first. It waits for
// the hook's signal (10 ms backstop; one block within a block of due, in case
// due was published after that block's hook ran). Once signalled within one
// block of due it spins up to 120 us, then rechecks every 100 us (the hook's
// counter store follows its signal at once). A run that ends before due (the
// last block can be short) leaves it waiting at that rate until morns_destroy
// stops it.
static uint64_t g_spin_ticks;                // 120 us in mach ticks, set by setup
static uint32_t g_period;                    // one block in mach ticks, set by setup
static bool g_rt;                            // the delivery thread runs time-constraint
static kern_return_t g_rt_kr = KERN_SUCCESS; // last time-constraint request (#151)

// Time-constraint scheduling (like the audio thread) for the timing wait and
// the post: QoS user-interactive was not enough on the CI runner (a 3-vCPU
// VM), where the thread sat 8 ms unscheduled while the audio thread ran. The
// budget, a quarter block, covers the 120 us spin below, or one trace line and
// event_post (deliver), which take locks shared with the main thread and
// allocate, briefly, once per event. Compat-log-only events and the wait for a
// stopped counter run under the standard policy (QoS user-interactive).
static void set_rt(bool on) {
    if (on == g_rt)
        return;
    g_rt = on;
    const thread_act_t self = pthread_mach_thread_np(pthread_self());
    if (on) {
        thread_time_constraint_policy_data_t p = {
            .period = g_period,
            .computation = g_period / 4,
            .constraint = g_period,
            .preemptible = 1,
        };
        g_rt_kr = thread_policy_set(self, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p,
                                    THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    } else {
        thread_standard_policy_data_t p = {0};
        thread_policy_set(self, THREAD_STANDARD_POLICY, (thread_policy_t)&p,
                          THREAD_STANDARD_POLICY_COUNT);
    }
}

// Diagnostics (#151): the delivery thread's last wakes, as (wall, counter)
// pairs, printed when an event is posted a block or more late, so a late post
// shows whether the thread slept through the boundary or the counter jumped.
#define WAKE_LOG 24
static struct {
    uint64_t t;
    int64_t frames;
    char tag;
} g_wakes[WAKE_LOG];
static unsigned g_nwakes;
static unsigned g_late_logged;

static void note_wake(char tag) {
    g_wakes[g_nwakes % WAKE_LOG].t = mach_absolute_time();
    g_wakes[g_nwakes % WAKE_LOG].frames = morns_audio_loop_frames();
    g_wakes[g_nwakes % WAKE_LOG].tag = tag;
    g_nwakes++;
}

static void log_late(int64_t due, int64_t at) {
    if (g_late_logged++ >= 4)
        return;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const uint64_t now = mach_absolute_time();
    char buf[1024];
    int len = snprintf(buf, sizeof buf,
                       "input:morns: late post: due %lld, posted at %lld (+%lld frames); rt kr %d;"
                       " wakes (ms before post, counter - due, tag):",
                       (long long)due, (long long)at, (long long)(at - due), (int)g_rt_kr);
    const unsigned first = g_nwakes > WAKE_LOG ? g_nwakes - WAKE_LOG : 0;
    for (unsigned i = first; i < g_nwakes && len < (int)sizeof buf - 40; i++) {
        const double ms = (double)(now - g_wakes[i % WAKE_LOG].t) * tb.numer / tb.denom / 1e6;
        len += snprintf(buf + len, sizeof buf - (size_t)len, " %.2f/%+lld/%c", ms,
                        (long long)(g_wakes[i % WAKE_LOG].frames - due), g_wakes[i % WAKE_LOG].tag);
    }
    fprintf(stderr, "%s\n", buf);
}

// One busy-wait step: the CPU's yield hint, no system call (#151).
static inline void spin_hint(void) {
#if defined(__aarch64__)
    __builtin_arm_yield();
#endif
}

static bool wait_for(int64_t due) {
    int64_t last = -1;
    uint64_t moved = 0;     // mach time the counter was last seen to move
    bool signalled = false; // the last wait ended on a signal, not its timeout
    bool spinning = false;  // signalled within a block of due: poll from here
    while (!atomic_load(&g_stop)) {
        const int64_t now = morns_audio_loop_frames();
        note_wake('w');
        const uint64_t t = mach_absolute_time();
        if (now != last) {
            last = now;
            moved = t;
        }
        // The counter stood still for two blocks or more (a backstop wait):
        // the run ended (its last block can stop short of due) or the driver
        // is paused. Wait under the standard policy until it moves again.
        // Not after one 100 us poll: within the last block before due the
        // counter stands still between polls as a rule, and dropping the
        // policy there let posts slip a block under load (#195).
        // Set before the due check: an event due on the same frame as the
        // one just delivered returns at once, and is posted time-constraint.
        set_rt(t - moved < 2 * (uint64_t)g_period);
        if (now >= due)
            return true;
        const bool near = due - now <= MORNS_AUDIO_BLOCK;
        spinning = spinning || (near && signalled);
        if (spinning) {
            // The hook has signalled and its counter store follows within
            // microseconds. Only then: a backstop wake can land anywhere in
            // the last block, and polling time-constraint from there to the
            // boundary (spin, 100 us wait, repeat) runs far past the thread's
            // quarter-block budget; under load it then lost the CPU for 3 ms
            // at the boundary (#195). Spin for up to 120 us rather than
            // sleep: a short timed wait can overshoot a whole block on a
            // loaded or virtual Mac (CI), which made deliveries one block
            // late. Spin with the CPU's yield hint, never sched_yield: on
            // macOS that is swtch_pri(0), which depresses the caller's
            // priority, time-constraint included, for a scheduler quantum
            // (~10 ms) if any other thread is runnable. On the CI VM that
            // held the delivery thread off the CPU for 8-10 ms, so posts were
            // 284-448 frames late (#151).
            const uint64_t until = mach_absolute_time() + g_spin_ticks;
            while (morns_audio_loop_frames() < due && mach_absolute_time() < until &&
                   !atomic_load(&g_stop))
                spin_hint();
            if (morns_audio_loop_frames() >= due)
                return true;
        }
        mach_timespec_t ts = {0, spinning ? 100000 : near ? 1333334 : 10000000};
        signalled = semaphore_timedwait(g_sem, ts) == KERN_SUCCESS;
    }
    return false;
}

static void* deliver_thread(void* input) {
    (void)input;
    // Delivery latency is bounded by this thread's wake-up: QoS
    // user-interactive always, time-constraint while waiting (set_rt).
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    // Until init() has returned (morns_input_morns_start signals).
    while (atomic_load(&g_frame0) < 0) {
        if (atomic_load(&g_stop))
            return NULL;
        mach_timespec_t ts = {0, 10000000};
        semaphore_timedwait(g_sem, ts);
        note_wake('0');
    }
    const int64_t f0 = atomic_load(&g_frame0);
    for (size_t k = 0; k < g_in->count; k++) {
        struct morns_input_event* e = &g_in->events[k];
        const int64_t due = f0 + e->frame;
        // Drain signals for earlier dues (one the thread saw through the
        // counter before it waited), so wait_for's first wake within a block
        // of due is this due's signal, not a stale one (#195). Before the new
        // due is published, so its own signal cannot be drained.
        mach_timespec_t zero = {0, 0};
        while (semaphore_timedwait(g_sem, zero) == KERN_SUCCESS)
            ;
        morns_input_hook_set_next_due(due);
        if (!wait_for(due))
            break;
        const int64_t at = morns_audio_loop_frames();
        deliver(e);
        if (at - due >= MORNS_AUDIO_BLOCK) {
            set_rt(false); // logging: wait_for sets it again
            log_late(due, at);
        }
    }
    set_rt(false);
    morns_input_hook_set_next_due(INT64_MAX);
    return NULL;
}

// --- io ops

static int morns_config(matron_io_t* io, lua_State* l) {
    (void)io;
    (void)l;
    return g_in ? 0 : -1;
}

static int morns_setup(matron_io_t* io) {
    if (semaphore_create(mach_task_self(), &g_sem, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) {
        fprintf(stderr, "input:morns: cannot create semaphore\n");
        return -1;
    }
    atomic_store(&g_sem_made, true);
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    g_spin_ticks = 120000ull * tb.denom / tb.numer;
    g_period = (uint32_t)((uint64_t)MORNS_AUDIO_BLOCK * 1000000000u / MORNS_AUDIO_RATE * tb.denom /
                          tb.numer);
    morns_input_hook_set_semaphore(g_sem);
    if (!morns_audio_loop_add_hook(morns_input_hook_block, NULL)) {
        fprintf(stderr, "input:morns: cannot add the block hook\n");
        return -1;
    }
    if (g_out_dir) {
        char path[1100];
        snprintf(path, sizeof path, "%s/trace.jsonl", g_out_dir);
        g_trace = fopen(path, "w");
        if (!g_trace) {
            perror(path);
            return -1;
        }
    }
    int err = input_setup(io);
    if (!err)
        atomic_store(&g_thread_running, true);
    return err;
}

void morns_input_morns_start(int64_t frame0) {
    // Called on the main thread, which runs the handlers: it gets the same
    // QoS as the delivery thread, or under load the handler lags the boundary.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    trace("\"duration_frames\":%lld,\"frame\":0,\"sample_rate\":%d,\"src\":\"driver\","
          "\"type\":\"start\"",
          (long long)g_in->duration_frames, g_in->sample_rate);
    atomic_store(&g_grid, morns_virtual_grid_present());
    atomic_store(&g_frame0, frame0);
    morns_input_hook_set_unhandled_due(posted_due_from(0));
    if (atomic_load(&g_sem_made))
        semaphore_signal(g_sem);
}

// Stops and joins the delivery thread (input_destroy would cancel it, which
// semaphore waits do not honour), then closes the trace with the end record.
static void morns_destroy(matron_io_t* io) {
    atomic_store(&g_stop, true);
    if (atomic_exchange(&g_thread_running, false)) {
        semaphore_signal(g_sem);
        pthread_join(((matron_input_t*)io)->poll_thread, NULL);
    }
    if (atomic_load(&g_frame0) >= 0)
        trace("\"frame\":%lld,\"src\":\"driver\",\"type\":\"end\"", (long long)now_frame());
    pthread_mutex_lock(&g_trace_lock);
    if (g_trace)
        fclose(g_trace);
    g_trace = NULL;
    pthread_mutex_unlock(&g_trace_lock);
}

static input_ops_t input_morns_ops = {
    .io_ops.name = "input:morns",
    .io_ops.type = IO_INPUT,
    .io_ops.data_size = 1,
    .io_ops.config = morns_config,
    .io_ops.setup = morns_setup,
    .io_ops.destroy = morns_destroy,
    .poll = deliver_thread,
};

// As io_create (hardware/io.c) does for matronrc's devices, without a Lua
// state: config cannot fail here, and io_destroy_all frees both blocks.
int morns_input_morns_register(const struct morns_inputs* in, const char* out_dir) {
    g_in = in;
    g_out_dir = out_dir;
    matron_input_t* input = calloc(1, sizeof *input);
    void* data = calloc(1, input_morns_ops.io_ops.data_size);
    if (!input || !data) {
        free(input);
        free(data);
        return -1;
    }
    input->io.ops = (io_ops_t*)&input_morns_ops;
    input->io.data = data;
    TAILQ_INSERT_TAIL(&io_queue, &input->io, entries);
    return 0;
}
