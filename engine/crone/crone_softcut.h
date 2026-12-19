// engine/crone/crone_softcut.h: the morns entry points to the ported softcut
// client (ticket #120). On norns, matron's oracle sends softcut paths to crone
// over OSC and crone's OscInterface posts most of them to the softcut command
// queue, or calls the SoftcutClient (buffer jobs, reset, phase settings) on
// its OSC thread. Here oracle_softcut.c calls these functions with the same
// path and arguments, and they do what that OSC handler does.
// Belongs here: the path -> command table (upstream crone/src/OscInterface.cpp,
// softcut paths only), the buffer calls and the one SoftcutClient instance.
// Not here: running softcut each block (-> engine/rt/mixer_process.cpp), the
// oracle calls (-> engine/platform/oracle_softcut.c), the mixer's softcut
// levels (cut_master, adc_cut, cut_rev: -> crone_mixer.cpp).
// Called from: the matron main (Lua) thread only: the command queue is
// single-producer. The audio thread is its one consumer. Debug builds trap
// if a second thread posts.
// Kept from upstream on purpose (rt-auditor, #120): reset(), phase_quant/
// phase_offset and the worker's buffer jobs touch softcut state from a
// non-audio thread while process() runs, without synchronization, as crone's
// OSC thread does. reset() runs before the clear, as upstream's /softcut/reset.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Posts the softcut command crone's OSC server would post for `path`, with
// its int arguments a (and b, for "iif" and "ii" paths) and float `value`
// ("ii" paths take b and ignore value). /set/param/cut/phase_quant and
// phase_offset set the voice directly, as upstream does. Returns false (and
// does nothing) for a path crone does not serve.
bool crone_softcut_send(const char* path, int a, int b, float value);

// Buffer jobs, run on the buffer worker thread (BufDiskWorker), as crone
// does. `ch` is 0 or 1, or -1 for both buffers.
void crone_softcut_clear(int ch);
void crone_softcut_clear_fade_region(int ch, float start, float dur, float fade_time,
                                     float preserve);
void crone_softcut_copy(int src_ch, int dst_ch, float src_start, float dst_start, float dur,
                        float fade_time, float preserve, bool reverse);

// File and render jobs (ticket #121), run on the buffer worker thread as
// crone's /softcut/buffer/* handlers do. Paths are norns paths: libsndfile
// opens them through the libc interposer (ADR 0023). Times in seconds; a
// negative dur means as much as fits. ch 0 or 1; others are ignored, as
// SoftcutClient ignores them (upstream indexes unchecked).
void crone_softcut_read_mono(const char* path, float start_src, float start_dst, float dur,
                             int ch_src, int ch_dst, float preserve, float mix);
void crone_softcut_read_stereo(const char* path, float start_src, float start_dst, float dur,
                               float preserve, float mix);
void crone_softcut_write_mono(const char* path, float start, float dur, int ch);
void crone_softcut_write_stereo(const char* path, float start, float dur);

// /softcut/buffer/render: on the worker thread, `samples` peaks of buffer
// `ch` over [start, start + dur), then cb(ch, sec_per_sample, start, count,
// data), still on the worker thread; data lives only for the call. A bad
// ch or samples < 1 does nothing; samples is capped at the buffer's frames.
typedef void (*crone_softcut_render_cb)(int ch, float sec_per_sample, float start, size_t count,
                                        const float* data);
void crone_softcut_render(int ch, float start, float dur, int samples, crone_softcut_render_cb cb);

// /softcut/query/position: voice i's position in seconds, saved at the end
// of the last block (0 for a bad index).
float crone_softcut_position(int voice);

// crone's phase poll, for platform/polls.c: true, with the voice's
// quantized phase in *phase, if it changed since the last call for that
// voice. Call from one thread (the poll thread).
#define CRONE_SOFTCUT_NUM_VOICES 6
bool crone_softcut_phase_changed(int voice, float* phase);

// /softcut/reset: resets every voice, then clears both buffers. Unlike
// crone, it returns once the clear is done, so the next script's recording
// is not overwritten by the clear of the last one.
void crone_softcut_reset(void);

// Writes both buffers once and wires them (mlock; logs once if that fails),
// so the audio thread never faults on a buffer page. Call once, before the
// audio loop starts (jack_client_init, platform/time_source.c).
void crone_softcut_init(void);

#ifdef __cplusplus
} // extern "C"

namespace crone {
class SoftcutClient;
// The engine's one softcut client, constructed at static initialization
// (48 kHz; its two 2^24-frame buffers are zero-fill-on-demand memory).
// Returns a reference to a global: nonblocking, so the audio thread may call it.
SoftcutClient& softcut() noexcept [[clang::nonblocking]];
} // namespace crone
#endif
