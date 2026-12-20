// engine/platform/screen_morns.h: the screen:morns io type (ticket #113).
//
// screen:morns is the display: hardware/screen.c draws the 128x64 screen with
// cairo into its drawing surface, and screen.update() (screen_update) copies
// that surface into this in-process framebuffer, as the SDL screen does on
// norns desktop. The framebuffer is ARGB32 with the drawing surface's alpha,
// so PNGs are transparent where nothing was drawn, as reference norns' are.
//
// With an output dir:
//   - png_every_ms > 0: <out>/png/<frame>.png, the framebuffer at each multiple
//     of png_every_ms on the sample counter. <frame> is the 9-digit, zero-padded
//     sample-counter frame (frames since the audio loop started, 48 kHz), so
//     the k-th file is frame k * png_every_ms * 48 (k >= 1). File F shows
//     every screen.update() pushed while the counter was below F and none
//     pushed later, however late the PNG or screen thread runs (#186). With
//     --fast the counter outruns Lua, so that is fewer updates than a paced
//     run's. At exit every due frame up to the final counter has a file.
//   - <out>/screen-final.png: the framebuffer at exit (the last screen.update).
// Without one, nothing is written.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Puts screen:morns on the io queue (call before config_init, which sets it
// up and binds it to the drawing surface). out_dir may be NULL. Returns 0, or
// -1 when out of memory.
int morns_screen_morns_register(const char* out_dir, int png_every_ms);

#ifdef __cplusplus
}
#endif
