// engine/rt/input_hook.h: the audio-thread side of input:morns (ticket #114).
// The block hook wakes the delivery thread (engine/platform/input_morns.c)
// once per event when it falls due by the end of the current block, and the
// handled-event mark lets the --fast driver (platform/time_source.c) wait for
// a due event's handler before running past its block.
// Belongs here: the shared atomics and the hook. RT code: nonblocking, no
// allocation, locks or logging.
// Not here: parsing, delivery, the trace (-> engine/platform/input_morns.c).
#pragma once

#include <mach/mach_types.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MORNS_INPUT_NB __attribute__((nonblocking))

// The semaphore the hook signals; set before the hook is registered.
void morns_input_hook_set_semaphore(semaphore_t sem) MORNS_INPUT_NB;

// Counter frame at which the next undelivered event is due (INT64_MAX: none).
void morns_input_hook_set_next_due(int64_t due) MORNS_INPUT_NB;

// Counter frame of the first posted event whose handler has not run yet
// (INT64_MAX: none). Any thread.
void morns_input_hook_set_unhandled_due(int64_t due) MORNS_INPUT_NB;
int64_t morns_input_hook_unhandled_due(void) MORNS_INPUT_NB;

// The block hook (morns_block_hook_c, rt/audio_loop.h); ctx is unused.
void morns_input_hook_block(void* ctx, int64_t frame) MORNS_INPUT_NB;

#ifdef __cplusplus
}
#endif
