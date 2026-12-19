// engine/platform/time_source.h: the engine's audio time source (ticket #111).
// A driver thread runs the block process (engine/rt/audio_loop.h) paced to the
// wall clock, or back to back with --fast, and so advances the 48 kHz sample
// counter that clock_get_system_time() reads (ADR 0025). This is the M1
// stand-in for the idle ticker; M3 adds the handover to host process() calls.
// time_source.c also defines jack_client.h's init/deinit, time, CPU-load and
// xrun calls under their upstream names, so ported callers stay unchanged.
// Belongs here: driving and pacing blocks, time and load queries.
// Not here: the block process itself (-> rt/audio_loop.cpp), WAV output
// (-> platform/wav_writer.cpp).
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Starts the driver thread on the counter as it stands: call
// morns_audio_loop_reset() and then morns_wav_writer_start() first.
// duration_s < 0 runs until morns_time_source_stop(); otherwise the driver
// stops after exactly round(duration_s * 48000) frames and posts EVENT_QUIT.
// fast: no wall-clock pacing once init() is done. Logs
// "audio start: wall=<epoch s>", the wall time of counter 0. Returns 0, or -1.
int morns_time_source_start(double duration_s, bool fast);

// main.c calls this once init() is done. With --fast the driver is paced
// until then, so init() runs near the start of the counter, and runs back to
// back after.
void morns_time_source_init_done(void);

// Stops and joins the driver thread (idempotent) and logs one
// "audio stop: frames=.. wall=.. drift=.." line.
void morns_time_source_stop(void);

// The sample counter in seconds (the debug binding _morns.sample_time).
double morns_sample_time(void);

#ifdef __cplusplus
}
#endif
