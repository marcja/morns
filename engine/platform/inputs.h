// engine/platform/inputs.h: scripted input files (`morns-inputs/1`, format in
// docs/harness/input-format.md) and the input:morns io type that plays them
// (ticket #114).
// Belongs here: the file's parser and validator (inputs.c, a one-for-one port
// of tools/reference-norns/drive.py's rules), input:morns's interface and the
// run trace, <out>/trace.jsonl (input_morns.c).
// Not here: device input (grid #122, MIDI M4, the bridge UI ring M3), the
// compat log (-> compat_log.h).
// Called from: main.c (load, register, start), weaver.c (the `lua` trace
// records), the audio thread (input:morns's block hook, see input_morns.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum morns_input_type {
    MORNS_INPUT_ENC,
    MORNS_INPUT_KEY,
    MORNS_INPUT_MIDI,
    MORNS_INPUT_GRID,
    MORNS_INPUT_SCREEN,
};

struct morns_input_event {
    int64_t frame; // frames after the first block boundary after init()
    enum morns_input_type type;
    int n, v;        // enc: n, d; key: n, z
    int x, y, z;     // grid
    int nbytes;      // midi: 1..3
    uint8_t data[3]; // midi
    // Set by the delivery thread as it posts the event (#159); read by the handler.
    int64_t post_frame;
    uint64_t post_t;
};

struct morns_inputs {
    int sample_rate;         // 48000 (the only rate M1 accepts)
    int64_t duration_frames; // run length, >= the last event frame
    size_t count;
    struct morns_input_event* events; // sorted by frame, file order on ties
};

// Reads and validates path. Returns 0, or -1 with a message naming the
// problem in err (the caller exits 2, as drive.py does).
int morns_inputs_load(const char* path, struct morns_inputs* in, char* err, size_t errlen);
// The same for a JSON text of len bytes.
int morns_inputs_parse(const char* text, size_t len, struct morns_inputs* in, char* err,
                       size_t errlen);
void morns_inputs_free(struct morns_inputs* in);

// --- input:morns (input_morns.c)

// Puts input:morns on matron's io queue with the events (kept until exit) and
// the --out dir (NULL: no trace and no screen files); config_init's
// io_setup_all then starts it. Call after events_init, before config_init.
// Returns 0, or -1 when out of memory.
int morns_input_morns_register(const struct morns_inputs* in, const char* out_dir);

// init() has returned at sample-counter frame frame0: write the start record
// and begin delivering events relative to it. Call before
// morns_time_source_init_done, so --fast never runs ahead of the first event.
void morns_input_morns_start(int64_t frame0);

// weaver.c: the key or enc handler is being called with (n, v); writes the
// `{"src":"lua"}` trace record. No-op unless input:morns runs with --out.
void morns_input_trace_lua(const char* type, int n, int v);

#ifdef __cplusplus
}
#endif
