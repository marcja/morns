// engine/platform/bench_rt.cpp: `morns-engine --bench-rt`; see bench_rt.h.
// Not RT code itself: it drives the RT block process from the calling
// thread and reads the thread CPU clock around each block.
#include "platform/bench_rt.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <sndfile.h>

#include <algorithm>
#include <vector>

#include "SoftcutClient.h"
#include "crone/crone_mixer.h"
#include "crone/crone_softcut.h"
#include "platform/cli.h"
#include "rt/audio_loop.h"

namespace {

constexpr int kRate = MORNS_AUDIO_RATE;
constexpr int kBlock = MORNS_AUDIO_BLOCK;
constexpr double kBudgetNs = 1e9 * kBlock / kRate;      // 1.333 ms
constexpr int64_t kWarmupBlocks = 150;                  // 0.2 s, not timed
constexpr int64_t kMaxBlocks = 3600LL * kRate / kBlock; // one hour
constexpr int64_t kWavFrames = 2LL * kRate;             // the golden length
constexpr double kSineHz = 1000.0;
constexpr double kSineAmp = 0.25118864315095801; // -12 dBFS
constexpr float kLoopSeconds = 10.f;
constexpr float kStartSeconds = 9.f;
constexpr int kVoices = 6;
constexpr float kRates[kVoices] = {0.5f, 0.75f, 1.f, 1.25f, 1.5f, 2.f};

enum Scenario { kIdle, kSoftcut6, kMixfx, kAll, kUnknown };

Scenario scenario_of(const char* name) {
    static const struct {
        const char* name;
        Scenario s;
    } kNames[] = {{"idle", kIdle}, {"softcut6", kSoftcut6}, {"mixfx", kMixfx}, {"all", kAll}};
    for (const auto& n : kNames)
        if (name && strcmp(name, n.name) == 0)
            return n.s;
    return kUnknown;
}

float sine(int64_t i) {
    return (float)(kSineAmp * sin(2.0 * M_PI * kSineHz * (double)i / kRate));
}

// The output capture: the first g_cap_frames frames of the run, copied
// from the audio loop's output ring after each block, outside the timed
// interval.
float* g_cap[MORNS_AUDIO_CHANNELS];
int64_t g_cap_frames = 0;

void drain_ring(int64_t frame) {
    float block[kBlock * MORNS_AUDIO_CHANNELS];
    const size_t n = morns_audio_ring_read(block, kBlock);
    for (size_t i = 0; i < n; ++i) {
        const int64_t at = frame + (int64_t)i;
        if (at >= g_cap_frames)
            return;
        for (int c = 0; c < MORNS_AUDIO_CHANNELS; ++c)
            g_cap[c][at] = block[i * MORNS_AUDIO_CHANNELS + c];
    }
}

// The cost of the timing itself: the median of 1001 empty intervals.
uint64_t clock_overhead_ns() {
    uint64_t d[1001];
    for (uint64_t& x : d) {
        const uint64_t t0 = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        const uint64_t t1 = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        x = t1 - t0;
    }
    std::sort(d, d + 1001);
    return d[500];
}

// Softcut voices 1-6 loop the sine in buffer 1 (as a script would set them
// up through softcut.*: the same paths, oracle_softcut.c). They start at
// kStartSeconds, so within the 2 s golden every voice but the 0.5x one
// reaches the loop end and crossfades back to the start.
void setup_softcut() {
    float* buf = crone::softcut().bufData(); // buffer 1 is the first
    const int64_t n = (int64_t)(kLoopSeconds * kRate);
    for (int64_t i = 0; i < n; ++i)
        buf[i] = sine(i);
    for (int v = 0; v < kVoices; ++v) {
        crone_softcut_send("/set/enabled/cut", v, 0, 1.f);
        crone_softcut_send("/set/param/cut/buffer", v, 0, 0.f);
        crone_softcut_send("/set/level/cut", v, 0, 0.25f);
        crone_softcut_send("/set/pan/cut", v, 0, -1.f + 2.f * (float)v / (kVoices - 1));
        crone_softcut_send("/set/param/cut/loop_start", v, 0, 0.f);
        crone_softcut_send("/set/param/cut/loop_end", v, 0, kLoopSeconds);
        crone_softcut_send("/set/param/cut/loop_flag", v, 0, 1.f);
        crone_softcut_send("/set/param/cut/fade_time", v, 0, 0.01f);
        crone_softcut_send("/set/param/cut/rate", v, 0, kRates[v]);
        crone_softcut_send("/set/param/cut/rec_flag", v, 0, 0.f);
        crone_softcut_send("/set/param/cut/position", v, 0, kStartSeconds);
        crone_softcut_send("/set/param/cut/play_flag", v, 0, 1.f);
    }
}

// The sine as the ADC input, monitored, through the reverb and compressor.
void setup_mixfx(std::vector<float>& in, int64_t frames) {
    in.resize((size_t)frames);
    for (int64_t i = 0; i < frames; ++i)
        in[(size_t)i] = sine(i);
    morns_audio_loop_set_input(in.data(), in.data(), frames);
    morns_audio_loop_set_input_start(0);
    crone_mixer_send("/set/level/monitor", 0, 1.f);
    crone_mixer_send("/set/enabled/reverb", 0, 1.f);
    crone_mixer_send("/set/level/monitor_rev", 0, 0.5f);
    crone_mixer_send("/set/level/rev_dac", 0, 1.f);
    crone_mixer_send("/set/enabled/compressor", 0, 1.f);
    crone_mixer_send("/set/level/compressor_mix", 0, 1.f);
}

// No PEAK chunk (it carries a timestamp), so equal output gives equal files.
int write_wav(const char* dir, int64_t frames) {
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "morns-engine: --bench-rt: cannot create %s: %s\n", dir, strerror(errno));
        return 1;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/audio.wav", dir);
    SF_INFO info = {};
    info.samplerate = kRate;
    info.channels = MORNS_AUDIO_CHANNELS;
    info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    SNDFILE* f = sf_open(path, SFM_WRITE, &info);
    if (!f) {
        fprintf(stderr, "morns-engine: --bench-rt: cannot write %s: %s\n", path,
                sf_strerror(nullptr));
        return 1;
    }
    sf_command(f, SFC_SET_ADD_PEAK_CHUNK, nullptr, SF_FALSE);
    std::vector<float> inter((size_t)frames * MORNS_AUDIO_CHANNELS);
    for (int64_t i = 0; i < frames; ++i)
        for (int c = 0; c < MORNS_AUDIO_CHANNELS; ++c)
            inter[(size_t)i * MORNS_AUDIO_CHANNELS + c] = g_cap[c][i];
    const sf_count_t wrote = sf_writef_float(f, inter.data(), frames);
    sf_close(f);
    if (wrote != frames) {
        fprintf(stderr, "morns-engine: --bench-rt: short write to %s\n", path);
        return 1;
    }
    return 0;
}

double pct(uint64_t ns) {
    return 100.0 * (double)ns / kBudgetNs;
}

} // namespace

extern "C" bool morns_bench_rt_scenario_known(const char* name) {
    return scenario_of(name) != kUnknown;
}

extern "C" int morns_bench_rt_run(const struct morns_cli* cli) {
    const Scenario s = scenario_of(cli->bench_rt);
    if (s == kUnknown)
        return 2;
    const double seconds = cli->duration < 0 ? 10.0 : cli->duration;
    const int64_t timed = llround(seconds * kRate / kBlock);
    if (timed < 1 || timed > kMaxBlocks) {
        fprintf(stderr, "morns-engine: --bench-rt: --duration must give 1 to %lld blocks\n",
                (long long)kMaxBlocks);
        return 2;
    }
    const int64_t total = kWarmupBlocks + timed;

    // As the engine does before its first block (jack_client_init).
    crone_softcut_init();
    std::vector<float> in;
    if (s == kSoftcut6 || s == kAll)
        setup_softcut();
    if (s == kMixfx || s == kAll)
        setup_mixfx(in, total * kBlock);
    if (s == kAll)
        crone_mixer_send("/set/level/cut_rev", 0, 0.5f);

    // The ring is on in every run, with or without --out, as in an engine
    // run that writes its WAV: the block push is part of what is timed.
    std::vector<float> cap[MORNS_AUDIO_CHANNELS];
    morns_audio_loop_reset();
    morns_audio_loop_set_ring_enabled(true);
    g_cap_frames = cli->out ? std::min(kWavFrames, total * kBlock) : 0;
    for (int c = 0; c < MORNS_AUDIO_CHANNELS; ++c) {
        cap[c].assign((size_t)g_cap_frames + 1, 0.f);
        g_cap[c] = cap[c].data();
    }

    // The audio thread of a host runs on a performance core; ask for one.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    std::vector<uint64_t> ns((size_t)timed);
    const uint64_t overhead = clock_overhead_ns();
    morns_audio_loop_set_driver_running(true);
    for (int64_t b = 0; b < total; ++b) {
        const uint64_t t0 = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        morns_audio_loop_process(kBlock);
        const uint64_t t1 = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        if (b >= kWarmupBlocks)
            ns[(size_t)(b - kWarmupBlocks)] = t1 - t0 > overhead ? t1 - t0 - overhead : 0;
        drain_ring(b * kBlock);
    }
    morns_audio_loop_set_driver_running(false);
    morns_audio_loop_set_ring_enabled(false);

    std::sort(ns.begin(), ns.end());
    const size_t n = ns.size();
    const double median = n % 2 ? pct(ns[n / 2]) : 0.5 * (pct(ns[n / 2 - 1]) + pct(ns[n / 2]));
    const size_t rank = (size_t)ceil(0.99 * (double)n); // nearest rank, 1-based
    const double p99 = pct(ns[rank - 1]);
    const double max = pct(ns[n - 1]);
    if (cli->out && write_wav(cli->out, g_cap_frames))
        return 1;
    printf("{\"scenario\": \"%s\", \"blocks\": %lld, \"median_pct\": %.6f, \"p99_pct\": %.6f, "
           "\"max_pct\": %.6f, \"overhead_ns\": %llu}\n",
           cli->bench_rt, (long long)timed, median, p99, max, (unsigned long long)overhead);
    fflush(stdout);
    return 0;
}
