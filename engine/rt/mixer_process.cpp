// engine/rt/mixer_process.cpp: see mixer_process.h.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py).
#include "rt/mixer_process.h"

#include "MixerClient.h"
#include "crone/crone_mixer.h"
#include "rt/audio_loop.h"

namespace {

constexpr int kBlock = MORNS_AUDIO_BLOCK;

// Silent sources (softcut, engine) and the sinks nothing reads yet (softcut
// input, engine input).
float g_zero[2][kBlock];
float g_cut_sink[2][kBlock];
float g_ext_sink[2][kBlock];

} // namespace

namespace morns::rt {

void mixer_process(const float* const* in, float* const* out) noexcept [[clang::nonblocking]] {
    // The ported mixer is upstream code, not annotated (as World_RunBlock in
    // sc_block.cpp). It allocates nothing per block: fixed buses, the Faust
    // effects' state arrays and a lock-free command queue (moodycamel).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-warning-option"
#pragma clang diagnostic ignored "-Wfunction-effects"
    crone::MixerClient& m = crone::mixer();
    using M = crone::MixerClient;
    m.source[M::SourceAdc][0] = in[0];
    m.source[M::SourceAdc][1] = in[1];
    m.source[M::SourceCut][0] = g_zero[0];
    m.source[M::SourceCut][1] = g_zero[1];
    m.source[M::SourceExt][0] = g_zero[0];
    m.source[M::SourceExt][1] = g_zero[1];
    m.sink[M::SinkDac][0] = out[0];
    m.sink[M::SinkDac][1] = out[1];
    m.sink[M::SinkCut][0] = g_cut_sink[0];
    m.sink[M::SinkCut][1] = g_cut_sink[1];
    m.sink[M::SinkExt][0] = g_ext_sink[0];
    m.sink[M::SinkExt][1] = g_ext_sink[1];
    m.process(kBlock);
#pragma clang diagnostic pop
}

} // namespace morns::rt
