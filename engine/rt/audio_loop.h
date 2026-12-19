// engine/rt/audio_loop.h: the engine's per-block audio process (ticket #111).
// Each call runs one 64-frame stereo block at 48 kHz (ADR 0005): it fills the
// input from --in-wav, runs the crone mixer into the output (#119,
// rt/mixer_process.h), calls the registered block hooks in order, pushes the output into a
// preallocated SPSC ring and advances the 48 kHz sample counter that the Lua
// clock reads (ADR 0025).
// Belongs here: the block process, the hook list, the sample counter, the
// output ring. All of it is RT code: [[clang::nonblocking]], no allocation,
// locks or logging.
// Not here: who calls the block process and when (pacing, the M1 stand-in for
// the idle ticker -> engine/platform/time_source.c; later the bridge), the
// ring's consumer (-> engine/platform/wav_writer.cpp).
// Called from: one driver thread at a time (time_source.c today; M3 hands
// over between the idle ticker and the bridge). The counter and ring reads
// are safe from any thread.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// C++ callers see the C functions as nonblocking too; C has no such type.
#ifdef __cplusplus
#define MORNS_RT_NONBLOCKING noexcept [[clang::nonblocking]]
extern "C" {
#else
#define MORNS_RT_NONBLOCKING
#endif

// The engine runs at 48 kHz in 64-frame blocks (ADR 0005), stereo out.
enum {
    MORNS_AUDIO_RATE = 48000,
    MORNS_AUDIO_BLOCK = 64,
    MORNS_AUDIO_CHANNELS = 2,
    // Output ring capacity in frames (a power of two): 1.37 s at 48 kHz.
    MORNS_AUDIO_RING_FRAMES = 65536,
};

// Resets the counter to 0, empties the ring and clears its counters. Call
// with no driver and no ring consumer running (it writes the consumer's
// index). Keeps the registered hooks.
void morns_audio_loop_reset(void) MORNS_RT_NONBLOCKING;

// Runs one block and advances the counter by `frames` (1..64; less than 64
// only for the last block of a bounded run, which still runs all 64 frames
// through the hooks but keeps only the first `frames`). Returns the counter
// after the block.
int64_t morns_audio_loop_process(int frames) MORNS_RT_NONBLOCKING;

// The sample counter: frames run since the last reset. Any thread.
int64_t morns_audio_loop_frames(void) MORNS_RT_NONBLOCKING;

// Turns pushing output into the ring on or off (off by default: with no
// consumer the ring would only fill up). Call with no driver running.
void morns_audio_loop_set_ring_enabled(bool on) MORNS_RT_NONBLOCKING;
bool morns_audio_ring_enabled(void) MORNS_RT_NONBLOCKING;

// The driver says when it runs. While it does, set_ring_enabled and
// add_block_hook trap in debug builds (and add_block_hook fails in any build):
// both are published only by thread start and join.
void morns_audio_loop_set_driver_running(bool running) MORNS_RT_NONBLOCKING;

// Free ring space in frames (producer view) and frames waiting to be read.
size_t morns_audio_ring_space(void) MORNS_RT_NONBLOCKING;
size_t morns_audio_ring_available(void) MORNS_RT_NONBLOCKING;

// Consumer: copies up to max_frames interleaved stereo frames into dst and
// returns how many. One consumer thread.
size_t morns_audio_ring_read(float* dst, size_t max_frames) MORNS_RT_NONBLOCKING;

// --in-wav (ticket #119): planar stereo input of `frames` frames, the ADC
// input of the mixer. Frame 0 plays at the counter frame given to
// morns_audio_loop_set_input_start (none until then); silence before it and
// after the last frame, no looping. set_input: no driver running; the
// buffers stay owned by the caller and must outlive the driver.
void morns_audio_loop_set_input(const float* left, const float* right,
                                int64_t frames) MORNS_RT_NONBLOCKING;
// The counter frame of input frame 0. Any thread, before or while the
// driver runs (a block that has started keeps the old value).
void morns_audio_loop_set_input_start(int64_t frame) MORNS_RT_NONBLOCKING;

// Frames dropped because the ring was full when a block was pushed.
uint64_t morns_audio_ring_dropped(void) MORNS_RT_NONBLOCKING;

// A block hook for C callers (#114 input:morns): called once per block on the
// audio thread, after the C++ hooks registered before it, with the counter at
// the block's first frame. It must be nonblocking, as morns::rt::BlockHook.
typedef void (*morns_block_hook_c)(void* ctx, int64_t frame) __attribute__((nonblocking));

// Registers a C block hook; the rules of morns::rt::add_block_hook apply
// (register before the driver starts; false when full or running).
bool morns_audio_loop_add_hook(morns_block_hook_c hook, void* ctx) MORNS_RT_NONBLOCKING;

#ifdef __cplusplus
} // extern "C"

namespace morns::rt {

// One block as the hooks see it. `out` holds MORNS_AUDIO_CHANNELS
// non-interleaved channels of MORNS_AUDIO_BLOCK floats, holding the crone
// mixer's output before the first hook; each hook adds to or replaces it.
// `in` is the block's input (--in-wav, else silence), read-only. `frame` is
// the counter at the block's first frame.
struct AudioBlock {
    int64_t frame;
    float* const* out;
    const float* const* in;
};

// A block hook: called once per block on the audio thread, in registration
// order. ctx is the pointer given at registration.
using BlockHook = void (*)(void* ctx, const AudioBlock& block) noexcept [[clang::nonblocking]];

// Hook list capacity; the list is preallocated.
inline constexpr int kMaxBlockHooks = 16;

// Registers a hook before the driver starts (#114 input, #119 mixer, M2
// scsynth). Returns false if the list is full or a driver is running:
// register first, then start. The hook list and the ring
// switch are plain globals published by thread start/join; a second driver
// or live registration (M3 handover) must make them atomics first.
bool add_block_hook(BlockHook hook, void* ctx) noexcept [[clang::nonblocking]];

// Removes every hook (tests, and engine shutdown). No driver running.
void clear_block_hooks() noexcept [[clang::nonblocking]];

} // namespace morns::rt
#endif
