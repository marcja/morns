// engine/rt/block_wake.h: the audio driver's side of block waits (#112, #148).
// A timer thread (the clock scheduler near a due event) declares itself
// waiting (platform/time_source.h, morns_time_source_block_waiting), and the
// driver wakes it after the next published block, once per declaration.
// Belongs here: the waiting flag and the wake the driver calls. RT code:
// nonblocking, no allocation, locks or logging.
// Not here: creating the semaphore and waiting on it (-> platform/time_source.c).
#pragma once

#include <mach/mach_types.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MORNS_BLOCK_WAKE_NB __attribute__((nonblocking))

// The semaphore to signal; set once, before the driver starts. Until then (or
// if it could not be created) the wake does nothing.
void morns_block_wake_set_semaphore(semaphore_t sem) MORNS_BLOCK_WAKE_NB;

// Declares (true) or withdraws (false) the one waiting thread. Any thread.
void morns_block_wake_set_waiting(bool on) MORNS_BLOCK_WAKE_NB;

// The driver, after each block: signals the semaphore if a thread has
// declared itself waiting, and clears the declaration in the same step, so
// signals never pile up while nobody waits.
void morns_block_wake_waiter(void) MORNS_BLOCK_WAKE_NB;

#ifdef __cplusplus
}
#endif
