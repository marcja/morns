// engine/platform/bench_rt.h: `morns-engine --bench-rt <scenario>`, the
// engine side of the bench rt suite (ticket #126, DESIGN 9.5,
// bench/suites/rt/run).
// It sets up one scenario on the crone mixer and softcut from C (no Lua,
// script or instance root), then runs the audio loop's block process
// (rt/audio_loop.h) back to back on the calling thread, with no pacing, and
// times each 64-frame block in thread CPU time:
//   idle      nothing enabled (the mixer and softcut at their defaults)
//   softcut6  buffer 1 holds 10 s of a 1 kHz sine at -12 dBFS; voices 1-6
//             loop 0-10 s at rates 0.5, 0.75, 1, 1.25, 1.5 and 2, from 9 s
//             (so all but one cross the loop point within 2 s)
//   mixfx     the same sine as the ADC input, monitored, through the reverb
//             (monitor send) and the compressor
//   all       softcut6 and mixfx at once, softcut also sent to the reverb
// The run is a 0.2 s warmup (150 blocks, not timed) and then --duration
// seconds (default 10) of timed blocks. stdout gets one JSON line:
//   {"scenario": "<s>", "blocks": <timed blocks>, "median_pct": x,
//    "p99_pct": x, "max_pct": x, "overhead_ns": n}
// each a block's thread CPU time as a percent of the 1.333 ms block period
// (p99: nearest rank), less overhead_ns, the median cost of an empty timed
// interval measured before the run. The timed interval is the block process
// with its push into the output ring (as in an engine run writing its WAV);
// copying the ring into the capture happens after it.
// With --out, <out>/audio.wav gets the first 2 s of the output from frame 0
// (warmup included): 48 kHz stereo 32-bit float with no PEAK chunk, so two
// runs give the same file.
// What the numbers mean: blocks run back to back at 100% duty on a warm,
// otherwise idle thread (caches and branch predictors primed by the block
// before, no wake-up, no other plugin's work in between, no work interval).
// That is the best case: a floor on the audio thread's cost per block, not
// what a host's paced audio thread sees. A paced variant is separate work.
// Belongs here: scenario setup, the timed loop, the statistics, the WAV.
// Not here: the block process (-> rt/), golden comparison and the bench
// protocol (-> bench/suites/rt/run).
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct morns_cli;

// True for idle, softcut6, mixfx and all.
bool morns_bench_rt_scenario_known(const char* name);

// Runs cli->bench_rt as above. Returns the process exit status: 0, 1 (a
// setup or write failure) or 2 (a duration out of range).
int morns_bench_rt_run(const struct morns_cli* cli);

#ifdef __cplusplus
}
#endif
