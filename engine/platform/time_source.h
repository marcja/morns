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
#include <stdint.h>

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

// --inputs (ticket #114): call before morns_time_source_start to count the
// duration from init done (frame 0 of the input file) instead of from the
// loop start. Until init_done the run is then unbounded.
void morns_time_source_limit_from_init(void);

// main.c calls this once init() is done, with frame 0 of --inputs (the next
// block boundary).
// With --fast the driver is paced until then, so init() runs near the start
// of the counter, and runs back to back after. With --inputs, --fast also
// never runs a block past a due input event until its handler has run
// (rt/input_hook.h), and a bounded run waits for the handlers of events due
// by its end before posting EVENT_QUIT.
void morns_time_source_init_done(int64_t init_frame);

// --fast gates (ticket #112): before each unpaced block the driver asks every
// gate whether it may run the block starting at `frame`, and waits (at most
// 2 s of wall time per block) while one says no. The clock scheduler holds
// the counter at a due event until its Lua handler has run, so --fast clocks
// wake on the same frames as paced ones. Gates may be added while the driver
// runs; at most 4.
typedef bool (*morns_fast_gate)(int64_t frame);
int morns_time_source_add_fast_gate(morns_fast_gate gate);

// The paced hold (ticket #160): before each paced block the driver asks the
// hold whether an event is due at the counter (`frame`) and not yet handed
// on; while it says yes the driver signals the block waiter and waits, at
// most one block period. A late driver runs blocks back to back to catch up,
// faster than the clock scheduler can poll between them, so without the hold
// an event due inside a catch-up burst is posted blocks late. The hold must
// not block or take locks: it runs on the real-time driver thread.
typedef bool (*morns_paced_hold)(int64_t frame);
void morns_time_source_set_paced_hold(morns_paced_hold hold);

// Block waits (ticket #112): a timer thread that must see the counter at a
// given block (the clock scheduler near a due event) waits for each block to
// be published instead of on a timer, whose wake-up can overshoot by more
// than a block on a loaded or virtualized machine. While a thread has
// declared itself waiting (morns_time_source_block_waiting(true)), the
// driver signals a semaphore after every block; morns_time_source_wait_block
// returns at the next signal, or after timeout_s (false). One waiting thread.
// morns_time_source_wake_block_waiter wakes it early (a new event).
void morns_time_source_block_waiting(bool on);
bool morns_time_source_wait_block(double timeout_s);
void morns_time_source_wake_block_waiter(void);
// Signals the block semaphore whether or not a thread has declared itself
// waiting (#160): the paced hold, a stop, or a new event wakes a timer wait on
// it too. A signal nobody waits for makes the next wait return at once.
void morns_time_source_signal_block(void);

// --fast was asked for (whether or not init() is done yet).
bool morns_time_source_fast(void);

// Stops and joins the driver thread (idempotent) and logs one
// "audio stop: frames=.. wall=.. drift=.." line.
void morns_time_source_stop(void);

// The sample counter in seconds (the debug binding _morns.sample_time).
double morns_sample_time(void);

// Seconds on the pacer's own clock (mach_absolute_time) since counter 0, the
// clock paced blocks are scheduled on; 0 before the loop starts. Tests compare
// the counter with this rather than with the wall clock, which a VM's NTP may
// slew against mach time (#113).
double morns_mono_time(void);

#ifdef __cplusplus
}
#endif
