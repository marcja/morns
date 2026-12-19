// engine/devices/virtual_grid.h: the grid backend seam and the virtual 128
// grid (ticket #122, ADRs 0019 and 0030).
//
// The seam: matron's dev_monome (matron/device/device_monome.c) drives a grid
// through a monome_t, as upstream does with libmonome. On morns, monome_t
// (platform/compat/monome.h) is a struct monome whose ops table is one grid
// backend; morns_monome_open() picks the backend by device path. The virtual
// grid is the only backend in M1; M4's serialosc device adds another one
// behind the same ops. libmonome is never built or linked.
//
// The virtual grid is 16x8 (128) with levels 0-15. --grid adds it at boot
// through device_list, so grid.add fires and scripts find it on vport 1.
// Key input comes from --inputs (platform/input_morns.c) on the main thread.
// With an --out dir it writes <out>/grid.jsonl, one object per line:
//   {"frame":F,"type":"key","x":X,"y":Y,"z":Z}     a key event as delivered
//   {"frame":F,"type":"refresh","levels":[[16]x8]} the levels at g:refresh()
//   {"frame":F,"type":"intensity","i":I}            g:intensity()
// x and y are 1-based. Frames count from frame 0 as trace.jsonl does: the
// first block boundary after init() returned (morns_virtual_grid_set_frame0).
// Records made before then (boot, script load, init()) are held back and
// written with negative frames once frame 0 is known.
//
// Not here: the GUI panel (M3), serialosc and real grids/arcs (M4), the
// device ownership registry (M4, ADR 0010).
// Threads: everything here runs on the main (Lua) thread.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <monome.h> // platform/compat/monome.h: typedef struct monome monome_t

#ifdef __cplusplus
extern "C" {
#endif

struct dev_monome;

// What dev_monome asks of a grid backend: the libmonome calls that
// device_monome.c makes. Optional ops may be NULL (no-op).
struct morns_monome_ops {
    const char* (*friendly_name)(monome_t* m);
    const char* (*serial)(monome_t* m);
    int (*rows)(monome_t* m); // 0 rows and 0 cols means an arc
    int (*cols)(monome_t* m);
    // A quad of 64 levels at (x_off, y_off), 0-based, as monome_led_level_map.
    void (*led_level_map)(monome_t* m, int x_off, int y_off, const uint8_t* data);
    // Optional: the end of one dev_monome_refresh() (after its level maps).
    void (*refreshed)(monome_t* m);
    void (*led_intensity)(monome_t* m, int i);
    void (*led_ring_map)(monome_t* m, int ring, const uint8_t* data); // optional (arc)
    void (*led_ring_intensity)(monome_t* m, int i);                   // optional (arc)
    void (*set_rotation)(monome_t* m, int rotation);                  // optional
    void (*tilt_enable)(monome_t* m, int sensor);                     // optional
    void (*tilt_disable)(monome_t* m, int sensor);                    // optional
    // Optional: the device's input thread (monome_event_loop); NULL = none.
    void (*event_loop)(monome_t* m);
    void (*close)(monome_t* m);
};

struct monome {
    const struct morns_monome_ops* ops;
    struct dev_monome* dev; // set by dev_monome_init: where key events go
};

// The device path that names the virtual grid in dev_list_add.
#define MORNS_VIRTUAL_GRID_PATH "morns:virtual-grid"

// Opens the backend for a device path (as monome_open): the virtual grid for
// MORNS_VIRTUAL_GRID_PATH, else NULL.
monome_t* morns_monome_open(const char* path);

// --grid: enables the virtual grid; out_dir (or NULL) gets grid.jsonl.
// Call before the device is added. Returns 0, or -1 if grid.jsonl can't be
// opened.
int morns_virtual_grid_enable(const char* out_dir);
// True once the virtual grid's device has been opened (added).
bool morns_virtual_grid_present(void);
// Frame 0 of the run, on the sample counter (main.c, once init() returned):
// writes the held-back records.
void morns_virtual_grid_set_frame0(int64_t frame0);
// A key event from --inputs (1-based x, y; z 0 or 1): records it and calls
// _norns.grid.key. Returns false if there is no virtual grid device.
bool morns_virtual_grid_key(int x, int y, int z);
// Writes any held-back records and closes grid.jsonl (cleanup).
void morns_virtual_grid_close(void);

#ifdef __cplusplus
}
#endif
