// engine/sc_host/sc_spike.h: the morns-sc-spike harness (tickets #69, #70),
// callable in-process so tests/sc_host runs it without a harness child process.
// Belongs here: the spike's command line and its render-to-WAV runs.
// Not here: World lifecycle (-> scsynth_world.h), the per-block call (-> rt/sc_block.h),
// the sclang process (-> sclang_child.h).
// Used by: morns_sc_spike.cpp (main), tests/sc_host.
#pragma once

#include <cstdint>
#include <string>

namespace morns::sc_host {

struct SpikeOptions {
    std::string synthdef; // --synthdef: a .scsyndef file; its first def is played
    // --sclang: instead of --synthdef, an .scd script run by an sclang child
    // (its argument: the World's UDP port); the render then lasts until the
    // child exits, at most --seconds.
    std::string sclang_script;
    double seconds = 1.0;      // --seconds: audio to render (--sclang: the timeout)
    std::string out;           // --out: the WAV (48 kHz, 2 channels, 32-bit float)
    int udp_port = 57110;      // --udp-port: the World's OSC port on 127.0.0.1
    int udp_port_attempts = 1; // ports tried from udp_port up if a bind fails
    std::string plugin_dir;    // --plugins: UGen plugin dir (default: dependency cache)
};

struct SpikeResult {
    bool ok = false;
    std::string error;
    uint64_t setup_blocks = 0;           // blocks run while /d_recv, /s_new and /sync completed
    uint64_t render_blocks = 0;          // blocks written to the WAV: seconds * 48000 / 64
    int64_t world_buf_counter_delta = 0; // World::mBufCounter change over the render
    int udp_port = 0;                    // the port the World bound
    int64_t frames = 0;                  // frames written to the WAV
    double render_wall_secs = 0;         // wall time of the render loop
    // --sclang only:
    int sclang_exit = -1;   // its exit status (128 + signal if killed)
    std::string sclang_log; // its stdout and stderr
};

// Parses `(--synthdef <file> | --sclang <scd>) --seconds <s> --out <wav>
// [--udp-port <p>] [--plugins <dir>]`. False with `error` set on a missing or bad argument.
bool parse_spike_args(int argc, char** argv, SpikeOptions& options, std::string& error);

// Creates the World (48 kHz, 64 frames, 2 outputs), opens its UDP port, sends
// it /d_recv <synthdef> and /s_new over UDP from a liblo client (running
// blocks until /sync answers), then runs seconds * 48000 / 64 blocks back to
// back and writes the output to `out`. Creates one World per call; call it at
// most once per process (see ScWorld).
SpikeResult run_spike(const SpikeOptions& options);

} // namespace morns::sc_host
