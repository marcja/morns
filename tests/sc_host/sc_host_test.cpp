// tests/sc_host: the embedded scsynth harness (engine/sc_host/, ticket #69).
//   [sine] runs the morns-sc-spike harness in-process on fixtures/sine.scsyndef
//          (440 Hz SinOsc, amplitude 0.1, written by sine.scd): the SynthDef
//          goes to the World over UDP, the World renders 1 s in 64-frame
//          blocks, and the WAV it writes has exactly 750 blocks of audio at
//          the expected level (within 1 dB) and frequency (within 1 Hz).
//   [polyperc] (ticket #70, M0 exit a) runs the harness's --sclang mode on
//          polyperc.scd: an isolated sclang child sends norns' PolyPerc
//          SynthDef and eight notes 0.5 s apart to the World, which runs
//          paced to wall time (the last one untimestamped). The WAV has eight
//          onsets (10 ms RMS envelope) at those pitches, unclipped; the
//          median gap of the timestamped ones is 375 blocks (0.5 s).
//   [cli]  parses the harness command line.
// One World per process: scsynth leaks its UDP port object at World_Cleanup,
// so [sine] and [polyperc] each need their own process. [polyperc] is hidden
// ([.]) from a plain run and gets its own ctest entry (CMakeLists.txt).
#include "sc_host/sc_spike.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

// Pitch of x[start, start + n) by YIN (cumulative mean normalized
// difference), for 80..2000 Hz; 0 if none.
double yin_hz(const std::vector<float>& x, size_t start, size_t n, double rate) {
    const size_t min_lag = (size_t)(rate / 2000.0), max_lag = (size_t)(rate / 80.0);
    if (start + n + max_lag > x.size())
        return 0.0;
    std::vector<double> d(max_lag + 1, 0.0);
    for (size_t lag = 1; lag <= max_lag; ++lag)
        for (size_t i = 0; i < n; ++i) {
            double e = (double)x[start + i] - x[start + i + lag];
            d[lag] += e * e;
        }
    double sum = 0;
    std::vector<double> dn(max_lag + 1, 1.0);
    for (size_t lag = 1; lag <= max_lag; ++lag) {
        sum += d[lag];
        dn[lag] = sum > 0 ? d[lag] * (double)lag / sum : 1.0;
    }
    for (size_t lag = std::max<size_t>(min_lag, 2); lag < max_lag; ++lag) {
        if (dn[lag] < 0.15) {
            while (lag + 1 < max_lag && dn[lag + 1] < dn[lag])
                ++lag;
            double a = dn[lag - 1], b = dn[lag], c = dn[lag + 1];
            double den = a - 2 * b + c;
            double shift = den != 0 ? 0.5 * (a - c) / den : 0.0;
            return rate / ((double)lag + shift);
        }
    }
    return 0.0;
}

} // namespace

TEST_CASE("sclang child plays PolyPerc through the embedded World", "[.][polyperc]") {
    namespace fs = std::filesystem;
    constexpr double kRate = 48000.0;
    constexpr long kGapBlocks = 375; // 0.5 s / 64 frames
    const std::vector<double> sent_hz = {220, 330, 440, 660, 330, 440, 220, 660}; // polyperc.scd
    fs::path wav =
        fs::temp_directory_path() / ("morns-sc-polyperc-" + std::to_string(getpid()) + ".wav");
    SpikeOptions opts;
    opts.sclang_script = MORNS_SC_HOST_DIR "/polyperc.scd";
    opts.seconds = 60.0; // timeout: class library compile (seconds) + 2.5 s of notes
    opts.out = wav.string();
    opts.udp_port = free_udp_port();
    opts.udp_port_attempts = 2;

    auto r = run_spike(opts);
    // sclang's exit code and output go to the test log.
    std::printf("--- sclang exit %d, %.2f s paced render, %llu blocks ---\n%s--- end sclang ---\n",
                r.sclang_exit, r.render_wall_secs, (unsigned long long)r.render_blocks,
                r.sclang_log.c_str());
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(r.sclang_exit == 0);
    CHECK(r.world_buf_counter_delta == (int64_t)r.render_blocks);

    SF_INFO info{};
    SNDFILE* f = sf_open(wav.c_str(), SFM_READ, &info);
    REQUIRE(f);
    CHECK(info.samplerate == 48000);
    REQUIRE(info.channels == 2);
    std::vector<float> inter((size_t)info.frames * 2);
    CHECK(sf_readf_float(f, inter.data(), info.frames) == info.frames);
    sf_close(f);
    if (std::getenv("MORNS_KEEP_WAV") == nullptr)
        fs::remove(wav);
    else
        std::printf("WAV kept: %s\n", wav.c_str());

    std::vector<float> ch[2];
    double sumsq[2] = {0, 0};
    float peak = 0.f;
    for (int c = 0; c < 2; ++c) {
        ch[c].resize((size_t)info.frames);
        for (sf_count_t i = 0; i < info.frames; ++i) {
            float v = inter[(size_t)i * 2 + c];
            ch[c][(size_t)i] = v;
            sumsq[c] += (double)v * v;
            peak = std::max(peak, std::fabs(v));
        }
    }
    std::printf("WAV: %.3f s, 48000 Hz, 2 ch; peak %.4f (%.1f dBFS); RMS L %.1f R %.1f dBFS\n",
                (double)info.frames / kRate, peak, db(peak),
                db(std::sqrt(sumsq[0] / (double)info.frames)),
                db(std::sqrt(sumsq[1] / (double)info.frames)));
    CHECK(peak < 1.0f); // not clipped
    CHECK(peak > 0.05f);
    // Pan 0: both channels carry the same signal.
    CHECK_THAT(db(std::sqrt(sumsq[0] / sumsq[1])), Catch::Matchers::WithinAbs(0.0, 0.1));

    // RMS envelope per 10 ms; an onset is a window rising above 25% of the
    // loudest window after the envelope fell below 5% (PolyPerc's 0.5 s
    // release, curve -4, is down to ~2% before the next note).
    const size_t win = 480;
    std::vector<double> env;
    for (size_t w = 0; (w + 1) * win <= ch[0].size(); ++w) {
        double s2 = 0;
        for (size_t i = w * win; i < (w + 1) * win; ++i)
            s2 += (double)ch[0][i] * ch[0][i];
        env.push_back(std::sqrt(s2 / (double)win));
    }
    const double env_max = env.empty() ? 0.0 : *std::max_element(env.begin(), env.end());
    std::vector<size_t> onsets; // sample index
    bool armed = true;
    for (size_t w = 0; w < env.size(); ++w) {
        if (armed && env[w] > 0.25 * env_max) {
            // Refine to the first sample above 2% of the peak, from the
            // window before.
            size_t i = w > 0 ? (w - 1) * win : 0;
            while (i < (w + 1) * win && std::fabs(ch[0][i]) < 0.02f * peak)
                ++i;
            onsets.push_back(i);
            armed = false;
        } else if (!armed && env[w] < 0.05 * env_max) {
            armed = true;
        }
    }
    std::printf("onsets: %zu\n", onsets.size());
    std::vector<long> gap_blocks; // gaps of the timestamped notes, in 64-frame blocks
    for (size_t k = 0; k < onsets.size(); ++k) {
        double t = (double)onsets[k] / kRate;
        double hz = yin_hz(ch[0], onsets[k] + 960, 2400, kRate); // 20..70 ms after onset
        double gap = k > 0 ? t - (double)onsets[k - 1] / kRate : 0.0;
        std::printf("  note %zu: onset %.4f s (gap %.4f s, error %+.1f ms), %.2f Hz (sent %.0f)\n",
                    k + 1, t, gap, k > 0 ? (gap - 0.5) * 1000.0 : 0.0, hz,
                    k < sent_hz.size() ? sent_hz[k] : 0.0);
        if (k < sent_hz.size()) {
            INFO("note " << k + 1 << ": " << hz << " Hz");
            CHECK_THAT(hz, Catch::Matchers::WithinRel(sent_hz[k], 0.01));
        }
        if (k > 0) {
            INFO("note " << k + 1 << " gap " << gap << " s");
            // Notes 1..7 are timestamped bundles; note 8 is sent plain, so it
            // lands whenever sclang wakes and the datagram arrives.
            const bool plain = k == sent_hz.size() - 1;
            if (!plain)
                gap_blocks.push_back(std::lround(gap * kRate / 64.0));
            // Outlier bound: a dropped, doubled or reordered note is off by
            // hundreds of ms. 100 ms is ~3x the worst timestamped gap error
            // measured under `yes` x 2*ncpu (36 ms; #142). The plain note can
            // only be late, and sclang woke it 0.1-0.26 s late in 3 of 8 runs
            // under load plus other agents' work, so it is checked for presence,
            // not early (>100 ms), and not more than 0.5 s late.
            if (plain)
                CHECK((gap - 0.5 > -0.100 && gap - 0.5 < 0.500));
            else
                CHECK(std::fabs(gap - 0.5) < 0.100);
        }
    }
    REQUIRE(onsets.size() == sent_hz.size());
    // The timing check proper is the signed median of the six timestamped
    // gaps, in whole blocks: 0.5 s is exactly 375 blocks. The median is 375
    // or 375.5 in every idle and loaded run (the World places a bundle on a
    // block, so single gaps are 374..377). A consistent gap error of a block
    // or more, or a clock rate off by 0.2% (0.75 block per gap), moves it
    // past 375.5; load outliers do not. A constant onset offset cannot show
    // in gaps, only rate or drift errors can.
    std::sort(gap_blocks.begin(), gap_blocks.end());
    const size_t n = gap_blocks.size();
    std::printf("gap blocks (want 375), sorted:");
    for (long g : gap_blocks)
        std::printf(" %ld", g);
    std::printf("\n");
    REQUIRE(n == 6);
    // Median of an even count: the mean of the middle two, within half a block.
    const double median_blocks = 0.5 * (double)(gap_blocks[n / 2 - 1] + gap_blocks[n / 2]);
    CHECK(std::fabs(median_blocks - (double)kGapBlocks) <= 0.5);
}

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
    SECTION("--sclang instead of --synthdef") {
        const char* argv[] = {"morns-sc-spike", "--sclang", "p.scd", "--seconds", "30",
                              "--out",          "b"};
        REQUIRE(parse_spike_args(7, const_cast<char**>(argv), o, err));
        CHECK(o.sclang_script == "p.scd");
        CHECK(o.synthdef.empty());
    }
    SECTION("bad seconds") {
        const char* argv[] = {"morns-sc-spike", "--synthdef", "a", "--seconds", "x", "--out", "b"};
        CHECK_FALSE(parse_spike_args(7, const_cast<char**>(argv), o, err));
    }
}
