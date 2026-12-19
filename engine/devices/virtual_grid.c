// engine/devices/virtual_grid.c: the virtual 128 grid backend and
// <out>/grid.jsonl; see virtual_grid.h. Main thread only.
#include "devices/virtual_grid.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device_monome.h"
#include "platform/compat_log.h"
#include "rt/audio_loop.h"
#include "weaver.h"

enum { COLS = 16, ROWS = 8, MAX_HELD = 4096 };

// A record made before frame 0 was known: its counter frame and the JSON
// after the frame field.
struct held {
    int64_t at;
    char* rest;
};

static struct {
    bool enabled; // --grid
    bool open;    // the device has been opened (added)
    monome_t m;
    uint8_t levels[ROWS][COLS];
    FILE* out; // grid.jsonl, or NULL
    bool have_frame0;
    int64_t frame0;
    struct held* held; // MAX_HELD slots, allocated on first use
    size_t n_held;
    long long dropped;  // records past MAX_HELD before frame 0
    int64_t rotated_at; // counter frame of the first g:rotation(!= 0), or -1
    int rotation;       // its value
    bool rotation_logged;
} g = {.rotated_at = -1};

static void put(int64_t at, const char* rest) {
    fprintf(g.out, "{\"frame\":%lld,%s}\n", (long long)(at - g.frame0), rest);
}

// One grid.jsonl record; fmt is the record after the frame field.
static void record(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void record(const char* fmt, ...) {
    if (!g.out)
        return;
    const int64_t at = morns_audio_loop_frames();
    if (!g.have_frame0 && g.n_held == MAX_HELD) {
        g.dropped++;
        return;
    }
    char* rest = NULL;
    va_list ap;
    va_start(ap, fmt);
    const int n = vasprintf(&rest, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (g.have_frame0) {
        put(at, rest);
        fflush(g.out);
        free(rest);
        return;
    }
    if (!g.held && !(g.held = calloc(MAX_HELD, sizeof *g.held))) {
        free(rest);
        g.dropped++;
        return;
    }
    g.held[g.n_held++] = (struct held){at, rest};
}

// The compat records, once frame 0 is known; their details name the
// grid.jsonl frame (the compat log's own frame is not wired yet).
static void log_compat(void) {
    char detail[160];
    if (g.rotated_at >= 0 && !g.rotation_logged) {
        g.rotation_logged = true;
        snprintf(detail, sizeof detail,
                 "rotation %d at grid frame %lld: the virtual grid stays 16x8 unrotated",
                 g.rotation, (long long)(g.rotated_at - g.frame0));
        morns_compat_log("grid-rotation", detail);
    }
    if (g.dropped) {
        snprintf(detail, sizeof detail,
                 "%lld grid.jsonl records before frame 0 dropped (only the first %d are kept)",
                 g.dropped, MAX_HELD);
        morns_compat_log("grid-boot-overflow", detail);
        g.dropped = 0;
    }
}

static void flush_held(void) {
    for (size_t k = 0; k < g.n_held; k++) {
        put(g.held[k].at, g.held[k].rest);
        free(g.held[k].rest);
    }
    g.n_held = 0;
    free(g.held);
    g.held = NULL;
    if (g.out)
        fflush(g.out);
    log_compat();
}

// --- backend ops

static const char* vg_name(monome_t* m) {
    (void)m;
    return "virtual grid";
}
static const char* vg_serial(monome_t* m) {
    (void)m;
    return "morns-0"; // as tools/reference-norns/trace.lua names its grid
}
static int vg_rows(monome_t* m) {
    (void)m;
    return ROWS;
}
static int vg_cols(monome_t* m) {
    (void)m;
    return COLS;
}

// Levels outside 0-15 (an absolute g:led() with 16 or more, or a negative
// one stored as uint8) are clamped to 15. Unverified against hardware:
// libmonome is not in third_party, and its mext protocol may instead keep
// the low nibble (20 -> 4). Quads off the 16x8 board (rows 8 and up, or a
// rotated layout) are dropped.
static void vg_level_map(monome_t* m, int x_off, int y_off, const uint8_t* data) {
    (void)m;
    for (int i = 0; i < 64; i++) {
        const int x = x_off + (i & 7), y = y_off + (i >> 3);
        if (x >= 0 && x < COLS && y >= 0 && y < ROWS)
            g.levels[y][x] = data[i] > 15 ? 15 : data[i];
    }
}

static void vg_refreshed(monome_t* m) {
    (void)m;
    char buf[512]; // 8 rows of 16 levels: at most about 440 bytes
    size_t n = (size_t)snprintf(buf, sizeof buf, "\"type\":\"refresh\",\"levels\":[");
    for (int y = 0; y < ROWS; y++) {
        n += (size_t)snprintf(buf + n, sizeof buf - n, y ? ",[" : "[");
        for (int x = 0; x < COLS; x++)
            n += (size_t)snprintf(buf + n, sizeof buf - n, x ? ",%d" : "%d", g.levels[y][x]);
        n += (size_t)snprintf(buf + n, sizeof buf - n, "]");
    }
    snprintf(buf + n, sizeof buf - n, "]");
    record("%s", buf);
}

static void vg_intensity(monome_t* m, int i) {
    (void)m;
    record("\"type\":\"intensity\",\"i\":%d", i);
}

static void vg_rotation(monome_t* m, int rotation) {
    (void)m;
    if (rotation == 0 || g.rotated_at >= 0)
        return;
    g.rotated_at = morns_audio_loop_frames();
    g.rotation = rotation;
    if (g.have_frame0)
        log_compat();
}

static void vg_close(monome_t* m) {
    (void)m;
    g.open = false;
}

static const struct morns_monome_ops vg_ops = {
    .friendly_name = vg_name,
    .serial = vg_serial,
    .rows = vg_rows,
    .cols = vg_cols,
    .led_level_map = vg_level_map,
    .refreshed = vg_refreshed,
    .led_intensity = vg_intensity,
    .set_rotation = vg_rotation,
    .close = vg_close,
};

// --- API

monome_t* morns_virtual_grid_open(void) {
    if (!g.enabled || g.open)
        return NULL;
    g.m.ops = &vg_ops;
    g.m.dev = NULL;
    memset(g.levels, 0, sizeof g.levels);
    g.open = true;
    return &g.m;
}

int morns_virtual_grid_enable(const char* out_dir) {
    g.enabled = true;
    if (!out_dir)
        return 0;
    char path[1100];
    snprintf(path, sizeof path, "%s/grid.jsonl", out_dir);
    g.out = fopen(path, "w");
    if (!g.out) {
        perror(path);
        return -1;
    }
    return 0;
}

bool morns_virtual_grid_present(void) {
    return g.open && g.m.dev;
}

void morns_virtual_grid_set_frame0(int64_t frame0) {
    g.frame0 = frame0;
    g.have_frame0 = true;
    flush_held();
}

bool morns_virtual_grid_key(int x, int y, int z) {
    if (!morns_virtual_grid_present())
        return false;
    record("\"type\":\"key\",\"x\":%d,\"y\":%d,\"z\":%d", x, y, z);
    // As a libmonome key event (0-based) reaches weaver on norns.
    w_handle_grid_key((int)g.m.dev->dev.id, x - 1, y - 1, z);
    return true;
}

void morns_virtual_grid_close(void) {
    // The run ended before frame 0 (the script failed to load): count back
    // from where frame 0 would have been, so held records stay negative.
    if (!g.have_frame0)
        morns_virtual_grid_set_frame0(morns_audio_loop_frames() + MORNS_AUDIO_BLOCK);
    if (g.out)
        fclose(g.out);
    g.out = NULL;
}
