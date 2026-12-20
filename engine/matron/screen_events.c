// morns: copy of norns v2.9.4 matron/src/screen_events.c. Changes: the queue
// lock and cond var are statically initialized; upstream leaves the lock
// zeroed, which glibc takes as a valid mutex but macOS does not (lock and cond
// wait fail with EINVAL). screen_events_deinit sets a stop flag under the
// queue lock and joins the thread, which exits once the queue is empty, so
// every queued draw lands before the screen io is destroyed (ticket #113).
// A flag rather than a queued sentinel: a full queue's emergency clear would
// wipe a sentinel and leave the join hanging.
// With --timing (ticket #127) each update records its redraw span in
// timing.jsonl (matron/events.h): from the first screen command pushed after
// the previous update (the start of a script's redraw(), which begins with a
// screen call such as screen.clear) to the end of screen_update(), the
// framebuffer copy on this thread. Lua work in redraw() before its first
// screen call is not counted.
// png/ frames (#186): each event records the sample counter at its push, read
// under the queue lock, so screen:morns can write png/<F>.png from every
// update pushed before the counter reached F and none after
// (screen_events_update_frame, screen_events_pending_update_frame).
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "events.h"
#include "platform/cancellable_sleep.h"
#include "rt/audio_loop.h"
#include "screen.h"
#include "screen_events.h"
#include "screen_events_pr.h"

#define SCREEN_Q_SIZE 16384
#define SCREEN_Q_MASK (SCREEN_Q_SIZE - 1)

static struct screen_event_data screen_q[SCREEN_Q_SIZE];
static int screen_q_wr = 0;
static int screen_q_rd = 0;

static void* screen_event_loop(void*);

static void screen_event_data_push(struct screen_event_data* src);
static void screen_event_data_pop(struct screen_event_data* dst, uint64_t* start_ns);
static void screen_event_data_init(struct screen_event_data* ev);
static void screen_event_data_free(struct screen_event_data* ev);
static void screen_event_data_move(struct screen_event_data* dst, struct screen_event_data* src);
static void handle_screen_event(struct screen_event_data* ev);

static pthread_t screen_event_thread;
static pthread_mutex_t screen_q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t screen_q_nonempty = PTHREAD_COND_INITIALIZER;
static bool screen_event_thread_started; // morns
static bool screen_q_stop;               // morns: under screen_q_lock
// morns: --timing (ticket #127), under screen_q_lock. The monotonic time of
// the first command pushed since the last update, or 0; per queue slot, the
// redraw start of an update (0 for other events).
static uint64_t screen_frame_start_ns;
static uint64_t screen_q_start_ns[SCREEN_Q_SIZE];
// morns: png/ frames (#186), under screen_q_lock. Per queue slot, the sample
// counter at the push; the push frame of the update this thread is handling,
// or INT64_MAX.
static int64_t screen_q_frame[SCREEN_Q_SIZE];
static int64_t screen_update_frame = INT64_MAX;

// clear out the Q, then populate it with a visible white flash
// call with the Q locked
static void screen_events_emergency_clear();

void screen_events_init() {
    if (pthread_create(&screen_event_thread, NULL, screen_event_loop, 0)) {
        fprintf(stderr, "SCREEN: error creating thread\n");
    } else {
        screen_event_thread_started = true;
    }
}

// morns: handles every event queued so far, then stops the thread.
void screen_events_deinit(void) {
    if (!screen_event_thread_started) {
        return;
    }
    pthread_mutex_lock(&screen_q_lock);
    screen_q_stop = true;
    pthread_cond_signal(&screen_q_nonempty);
    pthread_mutex_unlock(&screen_q_lock);
    pthread_join(screen_event_thread, NULL);
    screen_event_thread_started = false;
}

void screen_event_data_init(struct screen_event_data* ev) {
    ev->type = SCREEN_EVENT_NONE;
    ev->buf = NULL;
}

void screen_event_data_free(struct screen_event_data* ev) {
    if (ev->buf != NULL) {
        free(ev->buf);
    }
    screen_event_data_init(ev);
}

static void screen_event_data_move(struct screen_event_data* dst, struct screen_event_data* src) {
    assert(dst->buf == NULL && dst->type == SCREEN_EVENT_NONE);
    *dst = *src;
    screen_event_data_init(src);
}

// morns: png/ frames (#186). The screen thread, in screen_update: the push
// frame of the update it is handling.
int64_t screen_events_update_frame(void) {
    pthread_mutex_lock(&screen_q_lock);
    const int64_t f = screen_update_frame;
    pthread_mutex_unlock(&screen_q_lock);
    return f;
}

// morns: png/ frames (#186). Any thread: the push frame of the oldest update
// not yet painted (being handled or queued), or INT64_MAX; *now is the
// sample counter read under the same lock, so any later push has a frame
// >= *now.
int64_t screen_events_pending_update_frame(int64_t* now) {
    pthread_mutex_lock(&screen_q_lock);
    *now = morns_audio_loop_frames();
    int64_t f = screen_update_frame;
    for (int i = screen_q_rd; f == INT64_MAX && i != screen_q_wr; i = (i + 1) & SCREEN_Q_MASK) {
        if (screen_q[i].type == SCREEN_EVENT_UPDATE) {
            f = screen_q_frame[i];
        }
    }
    pthread_mutex_unlock(&screen_q_lock);
    return f;
}

// call from any thread; locks Q (blocking)
void screen_event_data_push(struct screen_event_data* src) {
    // morns: --timing, the redraw span's start.
    uint64_t now_ns = event_timing_enabled() ? morns_monotonic_ns() : 0;
    pthread_mutex_lock(&screen_q_lock);
    uint64_t start_ns = 0;
    if (now_ns) {
        if (screen_frame_start_ns == 0) {
            screen_frame_start_ns = now_ns;
        }
        if (src->type == SCREEN_EVENT_UPDATE) {
            start_ns = screen_frame_start_ns;
            screen_frame_start_ns = 0;
        }
    }
    screen_q_start_ns[screen_q_wr] = start_ns;
    screen_q_frame[screen_q_wr] = morns_audio_loop_frames(); // morns: #186
    struct screen_event_data* dst = &(screen_q[screen_q_wr]);
    screen_event_data_move(dst, src);
    screen_q_wr = (screen_q_wr + 1) & SCREEN_Q_MASK;
    // if these indices become equal here, we've filled the queue
    if (screen_q_wr == screen_q_rd) {
        // TODO: post some kind of error to lua?
        fprintf(stderr, "warning: screen event Q full! \n");
        screen_events_emergency_clear();
    }
    pthread_cond_signal(&screen_q_nonempty);
    pthread_mutex_unlock(&screen_q_lock);
}

// call with Q locked from screen handler thread
void screen_event_data_pop(struct screen_event_data* dst, uint64_t* start_ns) {
    *start_ns = screen_q_start_ns[screen_q_rd]; // morns: --timing
    struct screen_event_data* src = &screen_q[screen_q_rd];
    screen_event_data_move(dst, src);
    screen_q_rd = (screen_q_rd + 1) & SCREEN_Q_MASK;
}

void* screen_event_loop(void* x) {
    (void)x;
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    while (1) {
        pthread_mutex_lock(&screen_q_lock);
        while (screen_q_rd == screen_q_wr) {
            // morns: screen_events_deinit, once the queue is drained.
            if (screen_q_stop) {
                pthread_mutex_unlock(&screen_q_lock);
                return NULL;
            }
            pthread_cond_wait(&screen_q_nonempty, &screen_q_lock);
        }
        assert(screen_q_rd != screen_q_wr);
        uint64_t start_ns = 0;
        // morns: png/ frames (#186), the update stays pending until painted.
        const bool update = screen_q[screen_q_rd].type == SCREEN_EVENT_UPDATE;
        if (update) {
            screen_update_frame = screen_q_frame[screen_q_rd];
        }
        screen_event_data_pop(&ev, &start_ns);
        pthread_mutex_unlock(&screen_q_lock);
        handle_screen_event(&ev);
        if (update) {
            pthread_mutex_lock(&screen_q_lock);
            screen_update_frame = INT64_MAX;
            pthread_mutex_unlock(&screen_q_lock);
        }
        // morns: --timing, the redraw span ends with the framebuffer copy.
        if (start_ns) {
            event_timing_record("redraw", -1, start_ns, morns_monotonic_ns());
        }
    }
}

void handle_screen_event(struct screen_event_data* ev) {
    assert(ev->type != SCREEN_EVENT_NONE);
    switch (ev->type) {
    case SCREEN_EVENT_UPDATE:
        screen_update();
        break;
    case SCREEN_EVENT_SAVE:
        screen_save();
        break;
    case SCREEN_EVENT_RESTORE:
        screen_restore();
        break;
    case SCREEN_EVENT_FONT_FACE:
        screen_font_face(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_FONT_SIZE:
        screen_font_size(ev->payload.d.d1);
        break;
    case SCREEN_EVENT_AA:
        screen_aa(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_LEVEL:
        screen_level(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_LINE_WIDTH:
        screen_line_width(ev->payload.d.d1);
        break;
    case SCREEN_EVENT_LINE_CAP:
        screen_line_cap(ev->buf);
        break;
    case SCREEN_EVENT_LINE_JOIN:
        screen_line_join(ev->buf);
        break;
    case SCREEN_EVENT_MITER_LIMIT:
        screen_miter_limit(ev->payload.d.d1);
        break;
    case SCREEN_EVENT_MOVE:
        screen_move(ev->payload.d.d1, ev->payload.d.d2);
        break;
    case SCREEN_EVENT_LINE:
        screen_line(ev->payload.d.d1, ev->payload.d.d2);
        break;
    case SCREEN_EVENT_MOVE_REL:
        screen_move_rel(ev->payload.d.d1, ev->payload.d.d2);
        break;
    case SCREEN_EVENT_LINE_REL:
        screen_line_rel(ev->payload.d.d1, ev->payload.d.d2);
        break;
    case SCREEN_EVENT_CURVE:
        screen_curve(ev->payload.d.d1, ev->payload.d.d2, ev->payload.d.d3, ev->payload.d.d4,
                     ev->payload.d.d5, ev->payload.d.d6);
        break;
    case SCREEN_EVENT_CURVE_REL:
        screen_curve_rel(ev->payload.d.d1, ev->payload.d.d2, ev->payload.d.d3, ev->payload.d.d4,
                         ev->payload.d.d5, ev->payload.d.d6);
        break;
    case SCREEN_EVENT_ARC:
        screen_arc(ev->payload.d.d1, ev->payload.d.d2, ev->payload.d.d3, ev->payload.d.d4,
                   ev->payload.d.d5);
        break;
    case SCREEN_EVENT_RECT:
        screen_rect(ev->payload.d.d1, ev->payload.d.d2, ev->payload.d.d3, ev->payload.d.d4);
        break;
    case SCREEN_EVENT_STROKE:
        screen_stroke();
        break;
    case SCREEN_EVENT_FILL:
        screen_fill();
        break;
    case SCREEN_EVENT_TEXT:
        screen_text(ev->buf);
        break;
    case SCREEN_EVENT_TEXT_RIGHT:
        screen_text_right(ev->buf);
        break;
    case SCREEN_EVENT_TEXT_CENTER:
        screen_text_center(ev->buf);
        break;
    case SCREEN_EVENT_TEXT_EXTENTS:
        screen_text_extents(ev->buf);
        break;
    case SCREEN_EVENT_TEXT_TRIM:
        screen_text_trim(ev->buf, ev->payload.d.d1);
        break;
    case SCREEN_EVENT_CLEAR:
        screen_clear();
        break;
    case SCREEN_EVENT_CLOSE_PATH:
        screen_close_path();
        break;
    case SCREEN_EVENT_EXPORT_PNG:
        screen_export_png(ev->buf);
        break;
    case SCREEN_EVENT_DISPLAY_PNG:
        screen_display_png(ev->buf, ev->payload.bd.d1, ev->payload.bd.d2);
        break;
    case SCREEN_EVENT_DISPLAY_SURFACE:
        screen_surface_display(ev->buf, ev->payload.bd.d1, ev->payload.bd.d2);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_DISPLAY_SURFACE_REGION:
        screen_surface_display_region(ev->buf, ev->payload.d.d1, ev->payload.d.d2, ev->payload.d.d3,
                                      ev->payload.d.d4, ev->payload.d.d5, ev->payload.d.d6);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_SURFACE_FREE:
        screen_surface_free(ev->buf);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_SURFACE_GET_EXTENTS:
        screen_surface_get_extents(ev->buf);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_CONTEXT_FREE:
        screen_context_free(ev->buf);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_CONTEXT_NEW:
        screen_context_new(ev->buf);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_CONTEXT_GET_CURRENT:
        screen_context_get_current();
        break;
    case SCREEN_EVENT_CONTEXT_SET:
        screen_context_set(ev->buf);
        ev->buf = NULL;
        break;
    case SCREEN_EVENT_CONTEXT_SET_PRIMARY:
        screen_context_set_primary();
        break;
    case SCREEN_EVENT_ROTATE:
        screen_rotate(ev->payload.d.d1);
        break;
    case SCREEN_EVENT_TRANSLATE:
        screen_translate(ev->payload.d.d1, ev->payload.d.d2);
        break;
    case SCREEN_EVENT_SET_OPERATOR:
        screen_set_operator(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_POKE:
        screen_poke(ev->payload.bi.i1, ev->payload.bi.i2, ev->payload.bi.i3, ev->payload.bi.i4,
                    ev->buf);
        break;
    case SCREEN_EVENT_PEEK:
        screen_peek(ev->payload.bi.i1, ev->payload.bi.i2, ev->payload.bi.i3, ev->payload.bi.i4);
        break;
    case SCREEN_EVENT_CURRENT_POINT:
        screen_current_point();
        break;
    case SCREEN_EVENT_GAMMA:
        screen_gamma(ev->payload.d.d1);
        break;
    case SCREEN_EVENT_BRIGHTNESS:
        screen_brightness(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_CONTRAST:
        screen_contrast(ev->payload.i.i1);
        break;
    case SCREEN_EVENT_INVERT:
        screen_invert(ev->payload.i.i1);
        break;
    default:;
        ;
    }

    screen_event_data_free(ev);
}

//--------------------
//-- these functions allocate buffer memory as needed

// helper for null-terminated string arguments
static inline void screen_event_copy_string(struct screen_event_data* ev, const char* s) {
    size_t nb = strlen(s) + 1;
    ev->buf = malloc(nb);
    memcpy(ev->buf, s, nb);
    ev->payload.b.nb = nb;
}

void screen_event_update(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_UPDATE;
    screen_event_data_push(&ev);
}

void screen_event_save(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_SAVE;
    screen_event_data_push(&ev);
}

void screen_event_restore(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_RESTORE;
    screen_event_data_push(&ev);
}

void screen_event_font_face(int i) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_FONT_FACE;
    ev.payload.i.i1 = i;
    screen_event_data_push(&ev);
}

void screen_event_font_size(double z) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_FONT_SIZE;
    ev.payload.d.d1 = z;
    screen_event_data_push(&ev);
}

void screen_event_aa(int z) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_AA;
    ev.payload.i.i1 = z;
    screen_event_data_push(&ev);
}

void screen_event_level(int z) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LEVEL;
    ev.payload.i.i1 = z;
    screen_event_data_push(&ev);
}

void screen_event_line_width(double w) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LINE_WIDTH;
    ev.payload.d.d1 = w;
    screen_event_data_push(&ev);
}

void screen_event_line_cap(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LINE_CAP;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_line_join(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LINE_JOIN;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_miter_limit(double limit) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_MITER_LIMIT;
    ev.payload.d.d1 = limit;
    screen_event_data_push(&ev);
}

void screen_event_move(double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_MOVE;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_line(double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LINE;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_move_rel(double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_MOVE_REL;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_line_rel(double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_LINE_REL;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_curve(double x1, double y1, double x2, double y2, double x3, double y3) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CURVE;
    ev.payload.d.d1 = x1;
    ev.payload.d.d2 = y1;
    ev.payload.d.d3 = x2;
    ev.payload.d.d4 = y2;
    ev.payload.d.d5 = x3;
    ev.payload.d.d6 = y3;
    screen_event_data_push(&ev);
}

void screen_event_curve_rel(double dx1, double dy1, double dx2, double dy2, double dx3,
                            double dy3) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CURVE_REL;
    ev.payload.d.d1 = dx1;
    ev.payload.d.d2 = dy1;
    ev.payload.d.d3 = dx2;
    ev.payload.d.d4 = dy2;
    ev.payload.d.d5 = dx3;
    ev.payload.d.d6 = dy3;
    screen_event_data_push(&ev);
}

void screen_event_arc(double x, double y, double r, double a1, double a2) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_ARC;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    ev.payload.d.d3 = r;
    ev.payload.d.d4 = a1;
    ev.payload.d.d5 = a2;
    screen_event_data_push(&ev);
}

void screen_event_rect(double x, double y, double w, double h) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_RECT;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    ev.payload.d.d3 = w;
    ev.payload.d.d4 = h;
    screen_event_data_push(&ev);
}

void screen_event_stroke(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_STROKE;
    screen_event_data_push(&ev);
}

void screen_event_fill(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_FILL;
    screen_event_data_push(&ev);
}

void screen_event_text(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TEXT;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_text_right(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TEXT_RIGHT;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_text_center(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TEXT_CENTER;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_text_extents(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TEXT_EXTENTS;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_text_trim(const char* s, double w) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TEXT_TRIM;
    screen_event_copy_string(&ev, s);
    ev.payload.d.d1 = w;
    screen_event_data_push(&ev);
}

void screen_event_clear(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CLEAR;
    screen_event_data_push(&ev);
}

void screen_event_close_path(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CLOSE_PATH;
    screen_event_data_push(&ev);
}

void screen_event_export_png(const char* s) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_EXPORT_PNG;
    screen_event_copy_string(&ev, s);
    screen_event_data_push(&ev);
}

void screen_event_display_png(const char* s, double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_DISPLAY_PNG;
    screen_event_copy_string(&ev, s);
    ev.payload.bd.d1 = x;
    ev.payload.bd.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_display_surface(void* surface, double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_DISPLAY_SURFACE;
    ev.buf = surface;
    ev.payload.bd.d1 = x;
    ev.payload.bd.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_display_surface_region(void* surface, double left, double top, double width,
                                         double height, double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_DISPLAY_SURFACE_REGION;
    ev.buf = surface;
    ev.payload.d.d1 = left;
    ev.payload.d.d2 = top;
    ev.payload.d.d3 = width;
    ev.payload.d.d4 = height;
    ev.payload.d.d5 = x;
    ev.payload.d.d6 = y;
    screen_event_data_push(&ev);
}

void screen_event_surface_free(void* surface) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_SURFACE_FREE;
    ev.buf = surface;
    screen_event_data_push(&ev);
}

void screen_event_surface_get_extents(void* surface) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_SURFACE_GET_EXTENTS;
    ev.buf = surface;
    screen_event_data_push(&ev);
}

void screen_event_context_free(void* screen_context) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTEXT_FREE;
    ev.buf = screen_context;
    screen_event_data_push(&ev);
}

void screen_event_context_new(void* target) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTEXT_NEW;
    ev.buf = target;
    screen_event_data_push(&ev);
}

void screen_event_context_get_current(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTEXT_GET_CURRENT;
    screen_event_data_push(&ev);
}

void screen_event_context_set(void* screen_context) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTEXT_SET;
    ev.buf = screen_context;
    screen_event_data_push(&ev);
}

void screen_event_context_set_primary(void) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTEXT_SET_PRIMARY;
    screen_event_data_push(&ev);
}

void screen_event_peek(int x, int y, int w, int h) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_PEEK;
    ev.payload.bi.i1 = x;
    ev.payload.bi.i2 = y;
    ev.payload.bi.i3 = w;
    ev.payload.bi.i4 = h;
    screen_event_data_push(&ev);
}

void screen_event_poke(int x, int y, int w, int h, unsigned char* buf) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_POKE;
    size_t nb = w * h;
    ev.payload.bd.nb = nb;
    ev.buf = malloc(nb);
    memcpy(ev.buf, buf, nb);
    ev.payload.bi.i1 = x;
    ev.payload.bi.i2 = y;
    ev.payload.bi.i3 = w;
    ev.payload.bi.i4 = h;
    screen_event_data_push(&ev);
}

void screen_event_rotate(double r) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_ROTATE;
    ev.payload.d.d1 = r;
    screen_event_data_push(&ev);
}

void screen_event_translate(double x, double y) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_TRANSLATE;
    ev.payload.d.d1 = x;
    ev.payload.d.d2 = y;
    screen_event_data_push(&ev);
}

void screen_event_set_operator(int i) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_SET_OPERATOR;
    ev.payload.i.i1 = i;
    screen_event_data_push(&ev);
}

void screen_event_current_point() {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CURRENT_POINT;
    screen_event_data_push(&ev);
}

void screen_event_gamma(double g) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_GAMMA;
    ev.payload.d.d1 = g;
    screen_event_data_push(&ev);
}

void screen_event_brightness(int b) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_BRIGHTNESS;
    ev.payload.i.i1 = b;
    screen_event_data_push(&ev);
}

void screen_event_contrast(int c) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_CONTRAST;
    ev.payload.i.i1 = c;
    screen_event_data_push(&ev);
}

void screen_event_invert(int i) {
    struct screen_event_data ev;
    screen_event_data_init(&ev);
    ev.type = SCREEN_EVENT_INVERT;
    ev.payload.i.i1 = i;
    screen_event_data_push(&ev);
}

// assumption: Q is locked
void screen_events_emergency_clear() {
    struct screen_event_data* ev;
    // morns: #186, the flash's updates count as pushed now.
    const int64_t now = morns_audio_loop_frames();
    for (int i = 0; i < 8; ++i) {
        screen_q_frame[i] = now;
    }
    memset(screen_q_start_ns, 0, sizeof screen_q_start_ns); // morns: --timing
    screen_frame_start_ns = 0;
    for (int i = 0; i < SCREEN_Q_SIZE; ++i) {
        ev = &screen_q[i];
        screen_event_data_free(ev);
    }
    screen_q[0].type = SCREEN_EVENT_CLEAR;
    screen_q[1].type = SCREEN_EVENT_LEVEL;
    screen_q[1].payload.i.i1 = 15;
    screen_q[2].type = SCREEN_EVENT_RECT;
    screen_q[2].payload.d.d1 = 1;
    screen_q[2].payload.d.d2 = 1;
    screen_q[2].payload.d.d3 = 62;
    screen_q[2].payload.d.d4 = 126;
    screen_q[3].type = SCREEN_EVENT_UPDATE;
    screen_q[4].type = SCREEN_EVENT_UPDATE;
    screen_q[5].type = SCREEN_EVENT_UPDATE;
    screen_q[6].type = SCREEN_EVENT_UPDATE;
    screen_q[7].type = SCREEN_EVENT_UPDATE;

    screen_q_wr = 8;
    screen_q_rd = 0;
}
