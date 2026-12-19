// engine/platform/wav_writer.cpp: drains the output ring into a WAV file; see
// wav_writer.h.
#include "platform/wav_writer.h"

#include <sndfile.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "platform/log.h"
#include "rt/audio_loop.h"

namespace {

constexpr size_t kChunkFrames = 4096;

SNDFILE* g_file = nullptr;
std::thread g_thread;
std::atomic<bool> g_stop{false};
float g_chunk[kChunkFrames * MORNS_AUDIO_CHANNELS];

// Writes everything waiting in the ring; returns the frames written.
size_t drain() {
    size_t total = 0;
    for (;;) {
        const size_t n = morns_audio_ring_read(g_chunk, kChunkFrames);
        if (n == 0)
            return total;
        sf_writef_float(g_file, g_chunk, (sf_count_t)n);
        total += n;
    }
}

void run() {
    while (!g_stop.load(std::memory_order_acquire)) {
        // The ring holds 1.37 s; 5 ms keeps it nearly empty.
        if (drain() == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace

extern "C" int morns_wav_writer_start(const char* path) {
    if (g_file)
        return 0;
    SF_INFO info = {};
    info.samplerate = MORNS_AUDIO_RATE;
    info.channels = MORNS_AUDIO_CHANNELS;
    info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    g_file = sf_open(path, SFM_WRITE, &info);
    if (!g_file) {
        morns_log("cannot write %s: %s", path, sf_strerror(nullptr));
        return -1;
    }
    g_stop.store(false);
    morns_audio_loop_set_ring_enabled(true);
    g_thread = std::thread(run);
    return 0;
}

extern "C" void morns_wav_writer_stop(void) {
    if (!g_file)
        return;
    g_stop.store(true, std::memory_order_release);
    g_thread.join();
    drain();
    morns_audio_loop_set_ring_enabled(false);
    sf_close(g_file);
    g_file = nullptr;
}
