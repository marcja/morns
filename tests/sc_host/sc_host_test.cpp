// tests/sc_host: the embedded scsynth harness (engine/sc_host/, ticket #69).
//   [sine] runs the morns-sc-spike harness in-process on fixtures/sine.scsyndef
//          (440 Hz SinOsc, amplitude 0.1, written by sine.scd): the SynthDef
//          goes to the World over UDP, the World renders 1 s in 64-frame
//          blocks, and the WAV it writes has exactly 750 blocks of audio at
//          the expected level (within 1 dB) and frequency (within 1 Hz).
//   [cli]  parses the harness command line.
// One World per process: scsynth leaks its UDP port object at World_Cleanup,
// so only the [sine] case creates a World.
#include "sc_host/sc_spike.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <arpa/inet.h>
#include <cmath>
#include <filesystem>
#include <netinet/in.h>
#include <sndfile.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using morns::sc_host::parse_spike_args;
using morns::sc_host::run_spike;
using morns::sc_host::SpikeOptions;

namespace {

// A UDP port on 127.0.0.1 that was free a moment ago.
int free_udp_port() {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    REQUIRE(fd >= 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    REQUIRE(bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    socklen_t len = sizeof a;
    REQUIRE(getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) == 0);
    close(fd);
    return ntohs(a.sin_port);
}

double db(double x) {
    return 20.0 * std::log10(x);
}

// Frequency from rising zero crossings, interpolated between samples.
double zero_crossing_hz(const std::vector<float>& x, double rate) {
    double first = -1, last = -1;
    int n = 0;
    for (size_t i = 1; i < x.size(); ++i) {
        if (x[i - 1] < 0.f && x[i] >= 0.f) {
            double t = (double)(i - 1) + x[i - 1] / (x[i - 1] - x[i]);
            if (first < 0)
                first = t;
            last = t;
            ++n;
        }
    }
    return n < 2 ? 0.0 : (n - 1) * rate / (last - first);
}

} // namespace

TEST_CASE("harness renders a SynthDef received over UDP into a WAV", "[sine]") {
    namespace fs = std::filesystem;
    fs::path wav =
        fs::temp_directory_path() / ("morns-sc-sine-" + std::to_string(getpid()) + ".wav");
    SpikeOptions opts;
    opts.synthdef = MORNS_SC_HOST_FIXTURES "/sine.scsyndef";
    opts.seconds = 1.0;
    opts.out = wav.string();
    opts.udp_port = free_udp_port();
    // The port was free a moment ago; if another process took it, try the
    // next one on the same World (a second World could not serve UDP).
    opts.udp_port_attempts = 2;

    auto r = run_spike(opts);
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(r.render_blocks == 750);           // 1 s * 48000 / 64
    CHECK(r.world_buf_counter_delta == 750); // the World itself ran 750 blocks
    CHECK(r.frames == 48000);

    SF_INFO info{};
    SNDFILE* f = sf_open(wav.c_str(), SFM_READ, &info);
    REQUIRE(f);
    CHECK(info.samplerate == 48000);
    REQUIRE(info.channels == 2);
    CHECK(info.frames == 750 * 64);
    std::vector<float> inter((size_t)info.frames * 2);
    CHECK(sf_readf_float(f, inter.data(), info.frames) == info.frames);
    sf_close(f);
    fs::remove(wav);

    // The synth runs from the first rendered block (/sync answered first), and
    // nothing clips: peak is the SinOsc amplitude.
    float first_peak = 0.f, peak = 0.f;
    for (size_t i = 0; i < inter.size(); ++i) {
        float a = std::fabs(inter[i]);
        peak = a > peak ? a : peak;
        if (i < 64 * 2)
            first_peak = a > first_peak ? a : first_peak;
    }
    CHECK(first_peak > 0.05f);
    CHECK_THAT(peak, Catch::Matchers::WithinAbs(0.1, 0.001));

    const double expected_db = db(0.1 / std::sqrt(2.0)); // -23.0 dBFS
    for (int c = 0; c < 2; ++c) {
        std::vector<float> ch((size_t)info.frames);
        double sum = 0;
        for (sf_count_t i = 0; i < info.frames; ++i) {
            ch[(size_t)i] = inter[(size_t)i * 2 + c];
            sum += (double)ch[(size_t)i] * ch[(size_t)i];
        }
        double rms_db = db(std::sqrt(sum / (double)info.frames));
        double hz = zero_crossing_hz(ch, 48000.0);
        INFO("channel " << c << ": RMS " << rms_db << " dBFS, " << hz << " Hz");
        CHECK_THAT(rms_db, Catch::Matchers::WithinAbs(expected_db, 1.0));
        CHECK_THAT(hz, Catch::Matchers::WithinAbs(440.0, 1.0));
    }
}

TEST_CASE("harness command line", "[cli]") {
    SpikeOptions o;
    std::string err;
    SECTION("all options") {
        const char* argv[] = {"morns-sc-spike", "--synthdef", "a.scsyndef", "--seconds", "2.5",
                              "--out",          "b.wav",      "--udp-port", "57999"};
        REQUIRE(parse_spike_args(9, const_cast<char**>(argv), o, err));
        CHECK(o.synthdef == "a.scsyndef");
        CHECK(o.seconds == 2.5);
        CHECK(o.out == "b.wav");
        CHECK(o.udp_port == 57999);
    }
    SECTION("default port") {
        const char* argv[] = {"morns-sc-spike", "--synthdef", "a", "--seconds", "1", "--out", "b"};
        REQUIRE(parse_spike_args(7, const_cast<char**>(argv), o, err));
        CHECK(o.udp_port == 57110);
    }
    SECTION("missing --out") {
        const char* argv[] = {"morns-sc-spike", "--synthdef", "a", "--seconds", "1"};
        CHECK_FALSE(parse_spike_args(5, const_cast<char**>(argv), o, err));
        CHECK_FALSE(err.empty());
    }
    SECTION("bad seconds") {
        const char* argv[] = {"morns-sc-spike", "--synthdef", "a", "--seconds", "x", "--out", "b"};
        CHECK_FALSE(parse_spike_args(7, const_cast<char**>(argv), o, err));
    }
}
