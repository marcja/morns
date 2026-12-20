// engine/platform/screen_morns.c: the screen:morns io type (ticket #113); see
// screen_morns.h. hardware/screen.c binds the drawing surface here and
// paints it into the framebuffer on screen.update(), on the screen event
// thread. The PNG thread and the exit path read the framebuffer under the
// same lock, so a file never shows a half-copied frame.
// png/<F>.png shows every screen.update() pushed before the sample counter
// reached F and none after (#186): the paint of an update pushed at frame c
// first writes every due F <= c from the framebuffer as it stands, and the
// PNG thread writes F only once the counter has reached it and no update
// pushed before F is left to paint (screen_events_pending_update_frame). So
// neither a late PNG thread nor a late screen thread moves a redraw into the
// wrong file.
#include "platform/screen_morns.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

#include <cairo.h>

#include "hardware/io.h"
#include "rt/audio_loop.h"
#include "screen_events.h"

#define SCREEN_W 128
#define SCREEN_H 64

static const char* g_out_dir;  // NULL: write nothing
static int64_t g_every_frames; // 0: no png/ series
static pthread_mutex_t g_fb_lock = PTHREAD_MUTEX_INITIALIZER;
static matron_fb_t* g_fb;
static pthread_t g_png_thread;
static bool g_png_thread_running;
static atomic_bool g_stop;
static int64_t g_next_due; // the next png/ frame, under g_fb_lock

// Writes the framebuffer to path; call with g_fb_lock held.
static void write_png_locked(const char* path) {
    if (!g_fb || !g_fb->surface)
        return;
    cairo_surface_flush(g_fb->surface);
    cairo_status_t st = cairo_surface_write_to_png(g_fb->surface, path);
    if (st != CAIRO_STATUS_SUCCESS)
        fprintf(stderr, "screen:morns: %s: %s\n", path, cairo_status_to_string(st));
}

// Writes every due frame up to limit; call with g_fb_lock held.
static void write_through_locked(int64_t limit) {
    if (!g_out_dir || g_every_frames <= 0)
        return;
    while (g_next_due <= limit) {
        char path[1100];
        snprintf(path, sizeof path, "%s/png/%09lld.png", g_out_dir, (long long)g_next_due);
        write_png_locked(path);
        g_next_due += g_every_frames;
    }
}

// Writes every due frame the counter has reached, short of an update pushed
// before it and not yet painted (that update's paint writes it).
static void write_reached(void) {
    int64_t now;
    const int64_t pending = screen_events_pending_update_frame(&now);
    pthread_mutex_lock(&g_fb_lock);
    write_through_locked(pending < now ? pending : now);
    pthread_mutex_unlock(&g_fb_lock);
}

// Polls the sample counter: sleeps until about 1 ms before the next due
// frame (at most 5 ms at a time, so destroy is never kept waiting), then in
// 0.2 ms steps.
static void* png_thread(void* arg) {
    (void)arg;
    while (!atomic_load(&g_stop)) {
        write_reached();
        const int64_t now = morns_audio_loop_frames();
        pthread_mutex_lock(&g_fb_lock);
        const int64_t next_due = g_next_due;
        pthread_mutex_unlock(&g_fb_lock);
        const double left_s = (double)(next_due - now) / MORNS_AUDIO_RATE;
        double sleep_s = left_s - 0.001;
        if (sleep_s < 0.0002)
            sleep_s = 0.0002;
        if (sleep_s > 0.005)
            sleep_s = 0.005;
        struct timespec ts = {0, (long)(sleep_s * 1e9)};
        nanosleep(&ts, NULL);
    }
    return NULL;
}

// --- io ops

static int morns_config(matron_io_t* io, lua_State* l) {
    (void)io;
    (void)l;
    return 0;
}

static int make_dir(const char* path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST)
        return 0;
    perror(path);
    return -1;
}

static int morns_setup(matron_io_t* io) {
    matron_fb_t* fb = (matron_fb_t*)io;
    fb->surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SCREEN_W, SCREEN_H);
    if (cairo_surface_status(fb->surface) != CAIRO_STATUS_SUCCESS) {
        fprintf(stderr, "screen:morns: cannot create the framebuffer\n");
        return -1;
    }
    fb->cairo = cairo_create(fb->surface);
    // A new image surface is cleared to transparent black: the blank screen.
    pthread_mutex_lock(&g_fb_lock);
    g_fb = fb;
    pthread_mutex_unlock(&g_fb_lock);
    if (g_out_dir && g_every_frames > 0) {
        char dir[1100];
        snprintf(dir, sizeof dir, "%s/png", g_out_dir);
        if (make_dir(dir))
            return -1;
        pthread_mutex_lock(&g_fb_lock);
        g_next_due = g_every_frames;
        pthread_mutex_unlock(&g_fb_lock);
        atomic_store(&g_stop, false);
        if (pthread_create(&g_png_thread, NULL, png_thread, NULL)) {
            fprintf(stderr, "screen:morns: cannot start the PNG thread\n");
            return -1;
        }
        g_png_thread_running = true;
    }
    return 0;
}

// Called from cleanup() after the audio loop has stopped, so the counter is
// final: the PNG thread stops, the remaining due frames and screen-final.png
// are written.
static void morns_destroy(matron_io_t* io) {
    matron_fb_t* fb = (matron_fb_t*)io;
    const bool series = g_png_thread_running;
    if (series) {
        atomic_store(&g_stop, true);
        pthread_join(g_png_thread, NULL);
        g_png_thread_running = false;
    }
    pthread_mutex_lock(&g_fb_lock);
    // The screen thread has drained (screen_events_deinit): every due frame
    // up to the final counter.
    if (series)
        write_through_locked(morns_audio_loop_frames());
    if (g_out_dir) {
        char path[1100];
        snprintf(path, sizeof path, "%s/screen-final.png", g_out_dir);
        write_png_locked(path);
    }
    g_fb = NULL;
    if (fb->cairo)
        cairo_destroy(fb->cairo);
    if (fb->surface)
        cairo_surface_destroy(fb->surface);
    fb->cairo = NULL;
    fb->surface = NULL;
    pthread_mutex_unlock(&g_fb_lock);
}

// The drawing surface becomes the paint source, as screen:sdl does.
static void morns_bind(matron_fb_t* fb, cairo_surface_t* surface) {
    pthread_mutex_lock(&g_fb_lock);
    if (fb->cairo) {
        cairo_set_operator(fb->cairo, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(fb->cairo, surface, 0, 0);
    }
    pthread_mutex_unlock(&g_fb_lock);
}

// screen.update(): copy the drawing surface, alpha included. First the due
// png/ frames this update must not show: those at or before its push frame.
static void morns_paint(matron_fb_t* fb) {
    const int64_t pushed = screen_events_update_frame();
    pthread_mutex_lock(&g_fb_lock);
    if (pushed != INT64_MAX)
        write_through_locked(pushed);
    if (fb->cairo) {
        cairo_paint(fb->cairo);
        cairo_surface_flush(fb->surface);
    }
    pthread_mutex_unlock(&g_fb_lock);
}

static screen_ops_t screen_morns_ops = {
    .io_ops.name = "screen:morns",
    .io_ops.type = IO_SCREEN,
    .io_ops.data_size = 1,
    .io_ops.config = morns_config,
    .io_ops.setup = morns_setup,
    .io_ops.destroy = morns_destroy,
    .paint = morns_paint,
    .bind = morns_bind,
};

// As io_create (hardware/io.c) does for matronrc's devices, without a Lua
// state; io_destroy_all frees both blocks.
int morns_screen_morns_register(const char* out_dir, int png_every_ms) {
    g_out_dir = out_dir;
    g_every_frames = png_every_ms > 0 ? (int64_t)png_every_ms * (MORNS_AUDIO_RATE / 1000) : 0;
    matron_fb_t* fb = calloc(1, sizeof *fb);
    void* data = calloc(1, screen_morns_ops.io_ops.data_size);
    if (!fb || !data) {
        free(fb);
        free(data);
        return -1;
    }
    fb->io.ops = (io_ops_t*)&screen_morns_ops;
    fb->io.data = data;
    TAILQ_INSERT_TAIL(&io_queue, &fb->io, entries);
    return 0;
}
