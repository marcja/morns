// engine/platform/input_morns.c: the input:morns io type (ticket #114); see
// inputs.h. It plays a morns-inputs/1 file against the sample counter:
//
// - A block hook on the audio thread (rt/audio_loop.h) wakes the delivery
//   thread when the next event falls due by the end of the current block.
//   The hook only reads an atomic and signals a Mach semaphore.
// - The delivery thread (input_setup's poll thread, hardware/input.c) waits
//   until the counter reaches init_frame + the event's frame, so an event is
//   delivered at the first 64-frame block boundary at or after its frame, and
//   posts it to the matron event queue. Events run in file order.
// - key and enc call _norns.key/_norns.enc through weaver's w_handle_key and
//   w_handle_enc (as /remote/key and /remote/enc do on norns, with the full
//   integer delta); screen redraws and calls _norns.screen_export_png with
//   <out>/screen-NNN.png. midi and grid are not delivered in M1: each goes to
//   the compat log as input-unsupported (grid #122, MIDI M4).
//
// <out>/trace.jsonl gets drive.py's records: {"src":"driver","scheduled"} as
// an event is posted, {"src":"lua"} as the handler is called (weaver.c for
// key and enc, the screen event here), and start/end brackets. Frames are
// sample-counter frames since init() returned. Without --out there is no
// trace and screen events are skipped.
#include <lauxlib.h>
#include <lua.h>
#include <mach/mach.h>
#include <mach/semaphore.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "event_custom.h"
#include "events.h"
#include "hardware/input.h"
#include "platform/compat_log.h"
#include "platform/inputs.h"
#include "rt/audio_loop.h"
#include "weaver.h"

static const struct morns_inputs* g_in;
static const char* g_out_dir;

static semaphore_t g_sem;
static atomic_bool g_sem_made;
static atomic_bool g_stop;
static atomic_bool g_thread_running;
static _Atomic int64_t g_frame0 = -1;          // counter when init() returned
static _Atomic int64_t g_next_due = INT64_MAX; // counter frame of the next event
static atomic_bool g_signalled;                // the hook has woken the thread for g_next_due

static pthread_mutex_t g_trace_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE* g_trace;
static int g_screens_posted; // delivery thread
static int g_screens_run;    // main thread

void morns_input_morns_configure(const struct morns_inputs* in, const char* out_dir) {
    g_in = in;
    g_out_dir = out_dir;
}

static int64_t now_frame(void) {
    return morns_audio_loop_frames() - atomic_load(&g_frame0);
}

// One trace line; fmt is the record between the braces.
static void trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void trace(const char* fmt, ...) {
    pthread_mutex_lock(&g_trace_lock);
    if (g_trace) {
        va_list ap;
        va_start(ap, fmt);
        fputc('{', g_trace);
        vfprintf(g_trace, fmt, ap);
        fputs("}\n", g_trace);
        fflush(g_trace);
        va_end(ap);
    }
    pthread_mutex_unlock(&g_trace_lock);
}

void morns_input_trace_lua(const char* type, int n, int v) {
    if (atomic_load(&g_frame0) < 0)
        return;
    const bool key = strcmp(type, "key") == 0;
    trace("\"frame\":%lld,\"src\":\"lua\",\"type\":\"%s\",\"n\":%d,\"%s\":%d",
          (long long)now_frame(), type, n, key ? "z" : "d", v);
}

// --- audio thread

static void block_hook(void* ctx, int64_t frame) __attribute__((nonblocking));
static void block_hook(void* ctx, int64_t frame) {
    (void)ctx;
    // Due by the end of this block: wake the delivery thread once per event;
    // it waits for the counter to pass the block boundary. semaphore_signal
    // is a Mach trap that never allocates or waits on a user-space lock, the
    // usual way to wake a worker from a Core Audio thread.
    if (atomic_load_explicit(&g_next_due, memory_order_acquire) <= frame + MORNS_AUDIO_BLOCK &&
        !atomic_exchange_explicit(&g_signalled, true, memory_order_relaxed))
        semaphore_signal(g_sem);
}

// --- main thread: the event handler

static void weave(lua_State* l, void* value, void* context) {
    (void)context;
    const struct morns_input_event* e = value;
    switch (e->type) {
    case MORNS_INPUT_KEY:
        w_handle_key(e->n, e->v);
        break;
    case MORNS_INPUT_ENC:
        w_handle_enc(e->n, e->v);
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
    default:
        break;
    }
}

static struct event_custom_ops g_event_ops = {
    .type_name = "input:morns",
    .weave = weave,
    .free = NULL, // value points into the loaded file, kept until exit
};

// --- delivery thread

static void deliver(const struct morns_input_event* e) {
    const long long fr = (long long)now_frame(), at = (long long)e->frame;
    char detail[96];
    switch (e->type) {
    case MORNS_INPUT_KEY:
        trace("\"frame\":%lld,\"n\":%d,\"scheduled\":%lld,\"src\":\"driver\",\"type\":\"key\","
              "\"z\":%d",
              fr, e->n, at, e->v);
        break;
    case MORNS_INPUT_ENC:
        trace("\"d\":%d,\"frame\":%lld,\"n\":%d,\"scheduled\":%lld,\"src\":\"driver\","
              "\"type\":\"enc\"",
              e->v, fr, e->n, at);
        break;
    case MORNS_INPUT_SCREEN:
        if (!g_out_dir)
            return;
        trace("\"file\":\"screen-%03d.png\",\"frame\":%lld,\"scheduled\":%lld,\"src\":\"driver\","
              "\"type\":\"screen\"",
              ++g_screens_posted, fr, at);
        break;
    case MORNS_INPUT_MIDI:
        snprintf(detail, sizeof detail, "midi event at frame %lld not delivered (MIDI is M4)", at);
        morns_compat_log("input-unsupported", detail);
        return;
    case MORNS_INPUT_GRID:
        snprintf(detail, sizeof detail,
                 "grid x=%d y=%d z=%d at frame %lld not delivered (grid is #122)", e->x, e->y, e->z,
                 at);
        morns_compat_log("input-unsupported", detail);
        return;
    }
    event_post(event_custom_new(&g_event_ops, (void*)e, NULL));
}

// Waits until the counter reaches due; false if stopped first. Within one
// block of due it rechecks every 100 us (the hook's counter store follows its
// signal at once); further away it waits for the hook's signal, with a 1 ms
// backstop. A run that ends before due (the last block can be short) leaves
// it waiting at that rate until morns_destroy stops it.
static bool wait_for(int64_t due) {
    while (!atomic_load(&g_stop)) {
        const int64_t now = morns_audio_loop_frames();
        if (now >= due)
            return true;
        mach_timespec_t ts = {0, due - now <= MORNS_AUDIO_BLOCK ? 100000 : 1000000};
        semaphore_timedwait(g_sem, ts);
    }
    return false;
}

static void* deliver_thread(void* input) {
    (void)input;
    // Until init() has returned (morns_input_morns_start signals).
    while (atomic_load(&g_frame0) < 0) {
        if (atomic_load(&g_stop))
            return NULL;
        mach_timespec_t ts = {0, 2000000};
        semaphore_timedwait(g_sem, ts);
    }
    const int64_t f0 = atomic_load(&g_frame0);
    for (size_t k = 0; k < g_in->count; k++) {
        const struct morns_input_event* e = &g_in->events[k];
        const int64_t due = f0 + e->frame;
        atomic_store_explicit(&g_signalled, false, memory_order_relaxed);
        atomic_store_explicit(&g_next_due, due, memory_order_release);
        if (!wait_for(due))
            break;
        deliver(e);
    }
    atomic_store_explicit(&g_next_due, INT64_MAX, memory_order_release);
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
    if (!morns_audio_loop_add_hook(block_hook, NULL)) {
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
    trace("\"duration_frames\":%lld,\"frame\":0,\"sample_rate\":%d,\"src\":\"driver\","
          "\"type\":\"start\"",
          (long long)g_in->duration_frames, g_in->sample_rate);
    atomic_store(&g_frame0, frame0);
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

input_ops_t input_morns_ops = {
    .io_ops.name = "input:morns",
    .io_ops.type = IO_INPUT,
    .io_ops.data_size = 1,
    .io_ops.config = morns_config,
    .io_ops.setup = morns_setup,
    .io_ops.destroy = morns_destroy,
    .poll = deliver_thread,
};
