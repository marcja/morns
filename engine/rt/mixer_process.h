// engine/rt/mixer_process.h: one block of the ported crone mixer (ticket
// #119), called by the audio loop (rt/audio_loop.cpp) each block. It stands in
// for crone's two JACK process callbacks: it hands softcut and the mixer
// their port buffers and runs SoftcutClient::process and MixerClient::process
// (engine/crone/), which first apply the commands queued by
// crone_softcut_send() and crone_mixer_send().
// Belongs here: the per-block call and its preallocated port buffers. RT
// code: nonblocking, no allocation, locks or logging.
// Not here: the mixer DSP (-> engine/crone/), the command table
// (-> engine/crone/crone_mixer.cpp).
#pragma once

namespace morns::rt {

// Runs the mixer, then softcut (#120), over `frames` frames
// (1..MORNS_AUDIO_BLOCK; clamped): `in` is the stereo ADC input, `out`
// receives the stereo DAC output (its first `frames` frames are
// overwritten). The mixer hears softcut's output one block late, as on
// norns (see mixer_process.cpp). The engine (ext) source is silent until M2.
void mixer_process(const float* const* in, float* const* out, int frames) noexcept
    [[clang::nonblocking]];

} // namespace morns::rt
