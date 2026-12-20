#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "event_types.h"
#include "matron.h"

// number of bytes in waveform data blob
#define EVENT_WAVE_DISPLAY_BYTES 128

extern void events_init(void);
extern void event_loop(void);
MATRON_API extern union event_data* event_data_new(event_t evcode);
MATRON_API extern union event_data* event_custom_new(struct event_custom_ops* ops, void* value,
                                                     void* context);
MATRON_API extern void event_data_free(union event_data* ev);
MATRON_API extern void event_post(union event_data* ev);
extern void event_handle_pending(void);

// morns: --timing (ticket #127, platform/cli.h). Appends one record to
// <out>/timing.jsonl: kind, the event type (omitted when type < 0), the
// sample counter now, and end_ns - start_ns in microseconds (monotonic ns,
// platform/cancellable_sleep.h). No-op without --timing or when start_ns is 0.
// Any thread. event_timing_record_at takes the counter value to write, for a
// record written after the span ended (dispatch, #179).
extern bool event_timing_enabled(void);
extern void event_timing_record(const char* kind, int type, uint64_t start_ns, uint64_t end_ns);
extern void event_timing_record_at(const char* kind, int type, uint64_t start_ns, uint64_t end_ns,
                                   int64_t frame);
