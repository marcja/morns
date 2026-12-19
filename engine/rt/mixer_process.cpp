// engine/rt/mixer_process.cpp: see mixer_process.h.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py).
#include "rt/mixer_process.h"

#include "MixerClient.h"
#include "SoftcutClient.h"
#include "crone/crone_mixer.h"
#include "crone/crone_softcut.h"
#include "rt/audio_loop.h"

namespace {

constexpr int kBlock = MORNS_AUDIO_BLOCK;

// The silent engine source (M2) and the engine input nothing reads yet.
float g_zero[2][kBlock];
float g_ext_sink[2][kBlock];

// The mixer -> softcut and softcut -> mixer connections (crone's JACK ports
// between its two clients). On norns the two clients form a cycle (mixer
// cut out -> softcut in -> softcut out -> mixer cut in) and JACK runs the
// mixer first, so softcut -> mixer is the edge that costs one period. Here
// too: the mixer runs first and writes g_cut_sink, softcut reads it in the
// same block, and the mixer hears softcut's g_cut_out in the next block.
float g_cut_sink[2][kBlock];
float g_cut_out[2][kBlock];

} // namespace

namespace morns::rt {

void mixer_process(const float* const* in, float* const* out, int frames) noexcept
    [[clang::nonblocking]] {
    if (frames < 1)
        return;
    if (frames > kBlock)
        frames = kBlock;
    crone::SoftcutClient& sc = crone::softcut();
    sc.source[crone::SoftcutClient::SourceAdc][0] = g_cut_sink[0];
    sc.source[crone::SoftcutClient::SourceAdc][1] = g_cut_sink[1];
    sc.sink[0][0] = g_cut_out[0];
    sc.sink[0][1] = g_cut_out[1];
    crone::MixerClient& m = crone::mixer();
    using M = crone::MixerClient;
    m.source[M::SourceAdc][0] = in[0];
    m.source[M::SourceAdc][1] = in[1];
    // Softcut's output of the previous block (see above).
    m.source[M::SourceCut][0] = g_cut_out[0];
    m.source[M::SourceCut][1] = g_cut_out[1];
    m.source[M::SourceExt][0] = g_zero[0];
    m.source[M::SourceExt][1] = g_zero[1];
    m.sink[M::SinkDac][0] = out[0];
    m.sink[M::SinkDac][1] = out[1];
    m.sink[M::SinkCut][0] = g_cut_sink[0];
    m.sink[M::SinkCut][1] = g_cut_sink[1];
    m.sink[M::SinkExt][0] = g_ext_sink[0];
    m.sink[M::SinkExt][1] = g_ext_sink[1];
    // SoftcutClient::process and MixerClient::process are upstream code, not
    // annotated (as World_RunBlock in sc_block.cpp). They allocate nothing per
    // block: fixed buses and buffers, the voices' and Faust effects' state,
    // and lock-free command queues (moodycamel), each drained at most
    // COMMAND_Q_CAPACITY per block (Commands.cpp). Softcut's per-voice
    // std::function holds a lambda capturing only `this` (no heap).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-warning-option"
#pragma clang diagnostic ignored "-Wfunction-effects"
    m.process(static_cast<size_t>(frames));
    sc.process(static_cast<size_t>(frames));
#pragma clang diagnostic pop
}

} // namespace morns::rt
