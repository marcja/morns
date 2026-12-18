// engine/sc_host/morns_sc_spike.cpp: main() of morns-sc-spike (tickets #69, #70).
//   morns-sc-spike (--synthdef <file> | --sclang <scd>) --seconds <s> --out <wav> [--udp-port <p>]
//   [--plugins <dir>]
// Renders the SynthDef through the embedded scsynth (see sc_spike.h) and prints
// one summary line. Exit: 0 ok, 1 failure, 2 bad usage.
#include "sc_host/sc_spike.h"

#include <cstdio>

int main(int argc, char** argv) {
    morns::sc_host::SpikeOptions options;
    std::string error;
    if (!morns::sc_host::parse_spike_args(argc, argv, options, error)) {
        std::fprintf(stderr, "morns-sc-spike: %s\n", error.c_str());
        return 2;
    }
    auto r = morns::sc_host::run_spike(options);
    if (!r.ok) {
        std::fprintf(stderr, "morns-sc-spike: error: %s\n", r.error.c_str());
        if (!r.sclang_log.empty())
            std::fprintf(stderr, "--- sclang (exit %d) ---\n%s", r.sclang_exit,
                         r.sclang_log.c_str());
        return 1;
    }
    std::printf("SC_SPIKE: PASS %llu blocks (%lld frames) to %s in %.3f s (%.0fx real time; %llu "
                "setup blocks)\n",
                (unsigned long long)r.render_blocks, (long long)r.frames, options.out.c_str(),
                r.render_wall_secs,
                r.render_wall_secs > 0 ? (double)r.frames / 48000.0 / r.render_wall_secs : 0.0,
                (unsigned long long)r.setup_blocks);
    return 0;
}
