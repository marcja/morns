// engine/devices/virtual_grid.h: the virtual 128 grid (ticket #122, ADRs
// 0019 and 0030), one backend behind the grid seam (devices/monome_backend.h).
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
// Records made before then (boot, script load, init()) are held back, at
// most 4096 (the rest are dropped and counted in one grid-boot-overflow
// compat record), and written with negative frames once frame 0 is known.
// Compat records (grid-rotation) name the same grid.jsonl frame in their
// detail, as the compat log has no frames yet.
//
// Not here: the GUI panel (M3), serialosc and real grids/arcs (M4), the
// device ownership registry (M4, ADR 0010).
// Threads: everything here runs on the main (Lua) thread.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "devices/monome_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

// The device path that names the virtual grid in dev_list_add.
#define MORNS_VIRTUAL_GRID_PATH "morns:virtual-grid"

// The virtual grid's monome_t (for morns_monome_open), or NULL without
// --grid or if it is already open.
monome_t* morns_virtual_grid_open(void);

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
