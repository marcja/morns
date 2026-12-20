// morns-engine command line (ticket #110 defines it; later tickets add flags).
//   morns-engine --headless --root <dir> --script <name|path> [--out <dir>]
//                [--exit-after <s>] [--compat-log <path>]
//                [--duration <s>] [--fast] [--inputs <file>] [--grid]
//                [--png-every <ms>] [--in-wav <path>] [--timing]
//   morns-engine --bench-rt <scenario> [--duration <s>] [--out <dir>]
// --duration (ticket #111) bounds the run in sample-counter seconds; with
// --exit-after too, the run ends at whichever comes first. --fast runs the
// audio blocks back to back instead of paced to the wall clock. --inputs
// (ticket #114) plays a morns-inputs/1 file (docs/harness/input-format.md);
// with it, --duration (default: the file's duration_frames) counts from the
// moment init() returns, frame 0 of the file. --grid (ticket #122) adds the
// virtual 128 grid at boot (devices/virtual_grid.h); there is no auto-detect.
// --png-every (ticket #113, needs --out) writes <out>/png/<frame>.png every
// <ms> of sample-counter time (platform/screen_morns.h).
// --in-wav (ticket #119) is the headless audio input, the mixer's ADC: a
// 48 kHz file (otherwise exit 2), loaded whole at parse time; mono goes to
// both inputs. Frame 0 plays at the first block after init() returns (the
// frame 0 of --inputs), with silence after the file ends and no looping.
// --timing (ticket #127, needs --out) writes <out>/timing.jsonl for the
// bench lua suite: one JSON object per line, {"k":"dispatch","type":T,
// "f":F,"us":U} per Lua event (U: microseconds from event_post to the start
// of its handler, matron/events.c) and {"k":"redraw","f":F,"us":U} per
// screen update (U: from the first screen command after the previous
// update to the end of the framebuffer copy, matron/screen_events.c). F is
// the sample counter when the record is written.
// --bench-rt (ticket #126) is the bench rt suite's mode
// (platform/bench_rt.h): no script, root or Lua; it implies --headless and
// --fast, and takes only --duration (the timed seconds, default 10) and
// --out. A scenario other than idle, softcut6, mixfx or all exits 2.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct morns_cli {
    bool headless;
    const char* root;        // instance root, stands in for the norns home
    const char* script_arg;  // --script as given
    char script[1024];       // resolved script path
    const char* out;         // output dir, or NULL (write nothing)
    double exit_after;       // seconds after init(); < 0 means exit right away
    const char* compat_log;  // compat log path, or NULL (stderr, or <out>/compat.jsonl)
    double duration;         // sample-counter seconds; < 0 means unbounded
    bool fast;               // no wall-clock pacing
    const char* inputs;      // morns-inputs/1 file, or NULL
    bool grid;               // add the virtual grid at boot
    int png_every_ms;        // --png-every, or 0 (no png/ series)
    const char* in_wav;      // --in-wav path, or NULL
    long long in_wav_frames; // frames loaded from --in-wav
    const char* bench_rt;    // --bench-rt scenario, or NULL
    bool timing;             // --timing: write <out>/timing.jsonl
};

// Parse argv into *cli. On a usage error prints to stderr and returns 2;
// returns 0 on success.
int morns_cli_parse(struct morns_cli* cli, int argc, char** argv);

// The parsed command line (valid after morns_cli_parse).
const struct morns_cli* morns_cli(void);

#ifdef __cplusplus
}
#endif
