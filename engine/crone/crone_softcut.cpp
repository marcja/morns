// engine/crone/crone_softcut.cpp: see crone_softcut.h. The table follows the
// softcut paths of norns v2.9.4 crone/src/OscInterface.cpp (addServerMethods):
// the same paths, posting the same command ids to the softcut queue.
#include "crone/crone_softcut.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#include <atomic>
#include <mutex>

#include "BufDiskWorker.h"
#include "Commands.h"
#include "SoftcutClient.h"
#include "platform/log.h"

namespace {

crone::SoftcutClient g_softcut;

// Argument shape of a path: "if" (voice, value), "iif" (a, b, value) or "ii"
// (a, b).
enum Args { kIF, kIIF, kII };

struct Route {
    const char* path;
    crone::Commands::Id id;
    Args args;
};

using C = crone::Commands;
const Route kRoutes[] = {
    {"/set/enabled/cut", C::SET_ENABLED_CUT, kIF},
    {"/set/level/cut", C::SET_LEVEL_CUT, kIF},
    {"/set/pan/cut", C::SET_PAN_CUT, kIF},
    {"/set/level/in_cut", C::SET_LEVEL_IN_CUT, kIIF},
    {"/set/level/cut_cut", C::SET_LEVEL_CUT_CUT, kIIF},
    {"/set/param/cut/rate", C::SET_CUT_RATE, kIF},
    {"/set/param/cut/loop_start", C::SET_CUT_LOOP_START, kIF},
    {"/set/param/cut/loop_end", C::SET_CUT_LOOP_END, kIF},
    {"/set/param/cut/loop_flag", C::SET_CUT_LOOP_FLAG, kIF},
    {"/set/param/cut/fade_time", C::SET_CUT_FADE_TIME, kIF},
    {"/set/param/cut/rec_level", C::SET_CUT_REC_LEVEL, kIF},
    {"/set/param/cut/pre_level", C::SET_CUT_PRE_LEVEL, kIF},
    {"/set/param/cut/rec_flag", C::SET_CUT_REC_FLAG, kIF},
    {"/set/param/cut/play_flag", C::SET_CUT_PLAY_FLAG, kIF},
    {"/set/param/cut/rec_offset", C::SET_CUT_REC_OFFSET, kIF},
    {"/set/param/cut/position", C::SET_CUT_POSITION, kIF},
    {"/set/param/cut/pre_filter_fc", C::SET_CUT_PRE_FILTER_FC, kIF},
    {"/set/param/cut/pre_filter_fc_mod", C::SET_CUT_PRE_FILTER_FC_MOD, kIF},
    {"/set/param/cut/pre_filter_rq", C::SET_CUT_PRE_FILTER_RQ, kIF},
    {"/set/param/cut/pre_filter_lp", C::SET_CUT_PRE_FILTER_LP, kIF},
    {"/set/param/cut/pre_filter_hp", C::SET_CUT_PRE_FILTER_HP, kIF},
    {"/set/param/cut/pre_filter_bp", C::SET_CUT_PRE_FILTER_BP, kIF},
    {"/set/param/cut/pre_filter_br", C::SET_CUT_PRE_FILTER_BR, kIF},
    {"/set/param/cut/pre_filter_dry", C::SET_CUT_PRE_FILTER_DRY, kIF},
    {"/set/param/cut/post_filter_fc", C::SET_CUT_POST_FILTER_FC, kIF},
    {"/set/param/cut/post_filter_rq", C::SET_CUT_POST_FILTER_RQ, kIF},
    {"/set/param/cut/post_filter_lp", C::SET_CUT_POST_FILTER_LP, kIF},
    {"/set/param/cut/post_filter_hp", C::SET_CUT_POST_FILTER_HP, kIF},
    {"/set/param/cut/post_filter_bp", C::SET_CUT_POST_FILTER_BP, kIF},
    {"/set/param/cut/post_filter_br", C::SET_CUT_POST_FILTER_BR, kIF},
    {"/set/param/cut/post_filter_dry", C::SET_CUT_POST_FILTER_DRY, kIF},
    {"/set/param/cut/voice_sync", C::SET_CUT_VOICE_SYNC, kIIF},
    {"/set/param/cut/level_slew_time", C::SET_CUT_LEVEL_SLEW_TIME, kIF},
    {"/set/param/cut/pan_slew_time", C::SET_CUT_PAN_SLEW_TIME, kIF},
    {"/set/param/cut/recpre_slew_time", C::SET_CUT_RECPRE_SLEW_TIME, kIF},
    {"/set/param/cut/rate_slew_time", C::SET_CUT_RATE_SLEW_TIME, kIF},
    {"/set/param/cut/buffer", C::SET_CUT_BUFFER, kII},
};

// The single producer (Commands' queue is SPSC): the first thread to post.
// Debug builds trap when another thread posts.
void assert_one_producer() {
#ifndef NDEBUG
    static std::atomic<uint64_t> owner{0};
    uint64_t self = 0;
    pthread_threadid_np(nullptr, &self);
    uint64_t expected = 0;
    if (!owner.compare_exchange_strong(expected, self) && expected != self)
        __builtin_trap();
#endif
}

// The buffer worker thread starts on the first buffer call (crone starts it
// at launch: BufDiskWorker::init in main.cpp).
void ensure_worker() {
    static std::once_flag once;
    std::call_once(once, [] { crone::BufDiskWorker::init(48000); });
}

// A voice index crone's handlers would accept (SoftcutClient clamps the
// command index; the direct calls below index arrays unchecked upstream).
bool voice_ok(int v) {
    return v >= 0 && v < crone::SoftcutClient::NumVoices;
}

} // namespace

namespace crone {
SoftcutClient& softcut() noexcept [[clang::nonblocking]] {
    return g_softcut;
}
} // namespace crone

extern "C" bool crone_softcut_send(const char* path, int a, int b, float value) {
    if (path == nullptr)
        return false;
    // Set directly on the voice by crone's OSC thread (not queued).
    if (strcmp(path, "/set/param/cut/phase_quant") == 0) {
        if (voice_ok(a))
            g_softcut.setPhaseQuant(a, value);
        return true;
    }
    if (strcmp(path, "/set/param/cut/phase_offset") == 0) {
        if (voice_ok(a))
            g_softcut.setPhaseOffset(a, value);
        return true;
    }
    assert_one_producer();
    for (const Route& r : kRoutes) {
        if (strcmp(r.path, path) != 0)
            continue;
        switch (r.args) {
        case kIF:
            crone::Commands::softcutCommands.post(r.id, a, value);
            break;
        case kIIF:
            crone::Commands::softcutCommands.post(r.id, a, b, value);
            break;
        case kII:
            crone::Commands::softcutCommands.post(r.id, a, b);
            break;
        }
        return true;
    }
    return false;
}

extern "C" void crone_softcut_clear(int ch) {
    ensure_worker();
    if (ch < 0) {
        g_softcut.clearBuffer(0);
        g_softcut.clearBuffer(1);
    } else {
        g_softcut.clearBuffer(ch);
    }
}

extern "C" void crone_softcut_clear_fade_region(int ch, float start, float dur, float fade_time,
                                                float preserve) {
    ensure_worker();
    if (ch < 0) {
        g_softcut.clearBufferWithFade(0, start, dur, fade_time, preserve);
        g_softcut.clearBufferWithFade(1, start, dur, fade_time, preserve);
    } else {
        g_softcut.clearBufferWithFade(ch, start, dur, fade_time, preserve);
    }
}

extern "C" void crone_softcut_copy(int src_ch, int dst_ch, float src_start, float dst_start,
                                   float dur, float fade_time, float preserve, bool reverse) {
    ensure_worker();
    g_softcut.copyBuffer(src_ch, dst_ch, src_start, dst_start, dur, fade_time, preserve, reverse);
}

extern "C" void crone_softcut_reset(void) {
    ensure_worker();
    // morns: the voices first, so none keeps recording during the clear,
    // then wait for the clear (crone returns at once; see the header).
    g_softcut.reset();
    g_softcut.clearBuffer(0, 0, -1);
    g_softcut.clearBuffer(1, 0, -1);
    crone::BufDiskWorker::waitIdle();
}

extern "C" void crone_softcut_init(void) {
    float* data = g_softcut.bufData();
    const size_t bytes = crone::SoftcutClient::BufBytes;
    // Every page written once here, so the audio thread never takes a
    // first-touch fault in the zero-fill-on-demand buffers.
    memset(data, 0, bytes);
    // Wired, so the pages are never compressed or paged out either; without
    // it (a memlock limit, low memory) the buffers still work.
    if (mlock(data, bytes) != 0)
        morns_log("softcut: mlock of the buffers failed (%s); they may page out", strerror(errno));
}

// Buffer channel indices crone's handlers pass on (SoftcutClient's read and
// write index bufIdx[] unchecked).
static bool chan_ok(int ch) {
    return ch == 0 || ch == 1;
}

extern "C" void crone_softcut_read_mono(const char* path, float start_src, float start_dst,
                                        float dur, int ch_src, int ch_dst, float preserve,
                                        float mix) {
    if (path == nullptr || !chan_ok(ch_dst))
        return;
    ensure_worker();
    g_softcut.readBufferMono(path, start_src, start_dst, dur, ch_src, ch_dst, preserve, mix);
}

extern "C" void crone_softcut_read_stereo(const char* path, float start_src, float start_dst,
                                          float dur, float preserve, float mix) {
    if (path == nullptr)
        return;
    ensure_worker();
    g_softcut.readBufferStereo(path, start_src, start_dst, dur, preserve, mix);
}

extern "C" void crone_softcut_write_mono(const char* path, float start, float dur, int ch) {
    if (path == nullptr || !chan_ok(ch))
        return;
    ensure_worker();
    g_softcut.writeBufferMono(path, start, dur, ch);
}

extern "C" void crone_softcut_write_stereo(const char* path, float start, float dur) {
    if (path == nullptr)
        return;
    ensure_worker();
    g_softcut.writeBufferStereo(path, start, dur);
}

extern "C" void crone_softcut_render(int ch, float start, float dur, int samples,
                                     crone_softcut_render_cb cb) {
    if (cb == nullptr || !chan_ok(ch) || samples < 1)
        return;
    // At most one sample per buffer frame (the worker clamps to the range
    // too; this bounds the request itself).
    if (samples > crone::SoftcutClient::BufFrames)
        samples = crone::SoftcutClient::BufFrames;
    ensure_worker();
    g_softcut.renderSamples(ch, start, dur, samples,
                            [ch, cb](float secPerSample, float st, size_t count, float* data) {
                                cb(ch, secPerSample, st, count, data);
                            });
}

extern "C" float crone_softcut_position(int voice) {
    return voice_ok(voice) ? g_softcut.getPosition(voice) : 0.f;
}

static_assert(CRONE_SOFTCUT_NUM_VOICES == crone::SoftcutClient::NumVoices, "voice count");

extern "C" bool crone_softcut_phase_changed(int voice, float* phase) {
    if (!voice_ok(voice) || !g_softcut.checkVoiceQuantPhase(voice))
        return false;
    *phase = g_softcut.getQuantPhase(voice);
    return true;
}
