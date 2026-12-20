// engine/crone/crone_mixer.cpp: see crone_mixer.h. The table follows the
// mixer paths of norns v2.9.4 crone/src/OscInterface.cpp (addServerMethods):
// the same paths, posting the same command ids and parameter indices.
#include "crone/crone_mixer.h"

#include <pthread.h>
#include <stdint.h>
#include <string.h>

#include <atomic>

#include "Commands.h"
#include "MixerClient.h"
#include "effects/CompressorParams.h"
#include "effects/ReverbParams.h"

namespace {

crone::MixerClient g_mixer;

// How the command's index is chosen: none (-1), from the caller (the "if"
// monitor_mix path), or a fixed effect parameter.
enum IdxFrom { kNone, kArg, kFixed };

struct Route {
    const char* path;
    crone::Commands::Id id;
    IdxFrom from;
    int idx;
};

using C = crone::Commands;
const Route kRoutes[] = {
    {"/set/level/adc", C::SET_LEVEL_ADC, kNone, -1},
    {"/set/level/dac", C::SET_LEVEL_DAC, kNone, -1},
    {"/set/level/ext", C::SET_LEVEL_EXT, kNone, -1},
    {"/set/level/cut_master", C::SET_LEVEL_CUT_MASTER, kNone, -1},
    {"/set/level/ext_rev", C::SET_LEVEL_EXT_AUX, kNone, -1},
    {"/set/level/rev_dac", C::SET_LEVEL_AUX_DAC, kNone, -1},
    {"/set/level/monitor", C::SET_LEVEL_MONITOR, kNone, -1},
    {"/set/level/monitor_mix", C::SET_LEVEL_MONITOR_MIX, kArg, -1},
    {"/set/level/monitor_rev", C::SET_LEVEL_MONITOR_AUX, kNone, -1},
    {"/set/level/compressor_mix", C::SET_LEVEL_INS_MIX, kNone, -1},
    {"/set/enabled/compressor", C::SET_ENABLED_COMPRESSOR, kNone, -1},
    {"/set/enabled/reverb", C::SET_ENABLED_REVERB, kNone, -1},
    {"/set/param/compressor/ratio", C::SET_PARAM_COMPRESSOR, kFixed, crone::RATIO},
    {"/set/param/compressor/threshold", C::SET_PARAM_COMPRESSOR, kFixed, crone::THRESHOLD},
    {"/set/param/compressor/attack", C::SET_PARAM_COMPRESSOR, kFixed, crone::ATTACK},
    {"/set/param/compressor/release", C::SET_PARAM_COMPRESSOR, kFixed, crone::RELEASE},
    {"/set/param/compressor/gain_pre", C::SET_PARAM_COMPRESSOR, kFixed, crone::GAIN_PRE},
    {"/set/param/compressor/gain_post", C::SET_PARAM_COMPRESSOR, kFixed, crone::GAIN_POST},
    {"/set/param/reverb/pre_del", C::SET_PARAM_REVERB, kFixed, crone::PRE_DEL},
    {"/set/param/reverb/lf_fc", C::SET_PARAM_REVERB, kFixed, crone::LF_FC},
    {"/set/param/reverb/low_rt60", C::SET_PARAM_REVERB, kFixed, crone::LOW_RT60},
    {"/set/param/reverb/mid_rt60", C::SET_PARAM_REVERB, kFixed, crone::MID_RT60},
    {"/set/param/reverb/hf_damp", C::SET_PARAM_REVERB, kFixed, crone::HF_DAMP},
    {"/set/level/adc_cut", C::SET_LEVEL_ADC_CUT, kNone, -1},
    {"/set/level/ext_cut", C::SET_LEVEL_EXT_CUT, kNone, -1},
    {"/set/level/tape_cut", C::SET_LEVEL_TAPE_CUT, kNone, -1},
    {"/set/level/cut_rev", C::SET_LEVEL_CUT_AUX, kNone, -1},
    {"/set/level/tape", C::SET_LEVEL_TAPE, kNone, -1},
    {"/set/level/tape_rev", C::SET_LEVEL_TAPE_AUX, kNone, -1},
};

} // namespace

namespace crone {
MixerClient& mixer() noexcept [[clang::nonblocking]] {
    return g_mixer;
}
} // namespace crone

// The single producer (Commands' queue is SPSC): the first thread to send.
// Debug builds trap when another thread sends.
static void assert_one_producer() {
#ifndef NDEBUG
    static std::atomic<uint64_t> owner{0};
    uint64_t self = 0;
    pthread_threadid_np(nullptr, &self);
    uint64_t expected = 0;
    if (!owner.compare_exchange_strong(expected, self) && expected != self)
        __builtin_trap();
#endif
}

extern "C" bool crone_mixer_send(const char* path, int idx, float value) {
    if (path == nullptr)
        return false;
    assert_one_producer();
    for (const Route& r : kRoutes) {
        if (strcmp(r.path, path) != 0)
            continue;
        const int i = r.from == kArg ? idx : r.idx;
        crone::Commands::mixerCommands.post(r.id, i, value);
        return true;
    }
    return false;
}

extern "C" float crone_mixer_peak(bool out, int ch) {
    if (ch != 1)
        ch = 0;
    return out ? g_mixer.getOutputPeak(ch) : g_mixer.getInputPeak(ch);
}

extern "C" float crone_mixer_peak_pos(bool out, int ch) {
    if (ch != 1)
        ch = 0;
    return out ? g_mixer.getOutputPeakPos(ch) : g_mixer.getInputPeakPos(ch);
}
