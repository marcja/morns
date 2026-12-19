// engine/rt/audio_loop.cpp: the per-block audio process; see audio_loop.h.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py).
#include "rt/audio_loop.h"

#include <atomic>

#include "rt/mixer_process.h"

namespace {

constexpr int kBlock = MORNS_AUDIO_BLOCK;
constexpr int kCh = MORNS_AUDIO_CHANNELS;
constexpr uint64_t kRingFrames = MORNS_AUDIO_RING_FRAMES;
static_assert((kRingFrames & (kRingFrames - 1)) == 0, "ring size must be a power of two");
static_assert(std::atomic<uint64_t>::is_always_lock_free, "ring indices must be lock-free");
static_assert(std::atomic<int64_t>::is_always_lock_free, "the counter must be lock-free");

struct Hook {
    morns::rt::BlockHook fn;
    void* ctx;
};

// Hook list: filled before the driver starts, read by the driver thread.
Hook g_hooks[morns::rt::kMaxBlockHooks];
int g_hook_count = 0;

// C hooks (morns_audio_loop_add_hook), each called through c_hook with its
// slot as the context.
struct CHook {
    morns_block_hook_c fn;
    void* ctx;
};
CHook g_c_hooks[morns::rt::kMaxBlockHooks];
int g_c_hook_count = 0;

void c_hook(void* ctx, const morns::rt::AudioBlock& block) noexcept [[clang::nonblocking]] {
    const CHook* h = static_cast<const CHook*>(ctx);
    h->fn(h->ctx, block.frame);
}

// The block buffer the hooks see (non-interleaved).
float g_buf[kCh][kBlock];
float* const g_out[kCh] = {g_buf[0], g_buf[1]};

// The block's input (--in-wav, ticket #119), and its source: planar stereo,
// g_in_frames long, frame 0 at counter frame g_in_start.
float g_inbuf[kCh][kBlock];
const float* const g_in[kCh] = {g_inbuf[0], g_inbuf[1]};
const float* g_in_src[kCh] = {nullptr, nullptr};
int64_t g_in_frames = 0;
std::atomic<int64_t> g_in_start{INT64_MAX};

// Flush-to-zero (FPCR.FZ, bit 24) on the audio thread (#119): crone's Faust
// effects are generated without denormal protection ("-ftz 0") and the
// reverb's feedback tails decay into denormals. Set on the first block a
// thread runs (and again after a driver handover to a new thread), never
// cleared. FPCR is per thread: the Lua and other threads keep IEEE denormals.
void ensure_flush_to_zero() noexcept [[clang::nonblocking]] {
#if defined(__aarch64__)
    constexpr uint64_t kFZ = 1ull << 24;
    const uint64_t fpcr = __builtin_arm_rsr64("fpcr");
    if (!(fpcr & kFZ))
        __builtin_arm_wsr64("fpcr", fpcr | kFZ);
#endif
}

void fill_input(int64_t frame) noexcept [[clang::nonblocking]] {
    const int64_t start = g_in_start.load(std::memory_order_acquire);
    for (int i = 0; i < kBlock; ++i) {
        // pos < 0: before input frame 0 (or no start yet: INT64_MAX).
        const int64_t pos = frame + i >= start ? frame + i - start : -1;
        const bool on = pos >= 0 && pos < g_in_frames;
        for (int c = 0; c < kCh; ++c)
            g_inbuf[c][i] = on ? g_in_src[c][pos] : 0.0f;
    }
}

// The sample counter (ADR 0025). Written by the driver, read by any thread.
std::atomic<int64_t> g_frames{0};

// SPSC ring of interleaved stereo frames. head and tail count frames written
// and read since the reset; head - tail is the fill.
float g_ring[kRingFrames * kCh];
std::atomic<uint64_t> g_head{0};
std::atomic<uint64_t> g_tail{0};
std::atomic<uint64_t> g_dropped{0};
bool g_ring_enabled = false;
std::atomic<bool> g_driver_running{false};

// Debug builds trap on a call that needs the driver stopped.
void assert_driver_stopped() noexcept [[clang::nonblocking]] {
#ifndef NDEBUG
    if (g_driver_running.load(std::memory_order_relaxed))
        __builtin_trap();
#endif
}

void push_block(int frames) noexcept [[clang::nonblocking]] {
    const uint64_t head = g_head.load(std::memory_order_relaxed);
    const uint64_t tail = g_tail.load(std::memory_order_acquire);
    const uint64_t space = kRingFrames - (head - tail);
    const uint64_t n = (uint64_t)frames <= space ? (uint64_t)frames : space;
    for (uint64_t i = 0; i < n; ++i) {
        float* dst = &g_ring[((head + i) & (kRingFrames - 1)) * kCh];
        for (int c = 0; c < kCh; ++c)
            dst[c] = g_buf[c][i];
    }
    g_head.store(head + n, std::memory_order_release);
    if (n < (uint64_t)frames)
        g_dropped.fetch_add((uint64_t)frames - n, std::memory_order_relaxed);
}

} // namespace

extern "C" {

void morns_audio_loop_reset(void) noexcept [[clang::nonblocking]] {
    g_frames.store(0, std::memory_order_release);
    g_head.store(0, std::memory_order_relaxed);
    g_tail.store(0, std::memory_order_relaxed);
    g_dropped.store(0, std::memory_order_relaxed);
}

int64_t morns_audio_loop_process(int frames) noexcept [[clang::nonblocking]] {
    if (frames < 1)
        frames = 1;
    if (frames > kBlock)
        frames = kBlock;
    const int64_t frame = g_frames.load(std::memory_order_relaxed);
    ensure_flush_to_zero();
    fill_input(frame);
    // The crone mixer writes the whole output block (#119).
    // All 64 frames run, as they do through the hooks.
    morns::rt::mixer_process(g_in, g_out, kBlock);
    const morns::rt::AudioBlock block{frame, g_out, g_in};
    for (int h = 0; h < g_hook_count; ++h)
        g_hooks[h].fn(g_hooks[h].ctx, block);
    if (g_ring_enabled)
        push_block(frames);
    const int64_t next = frame + frames;
    g_frames.store(next, std::memory_order_release);
    return next;
}

int64_t morns_audio_loop_frames(void) noexcept [[clang::nonblocking]] {
    return g_frames.load(std::memory_order_acquire);
}

void morns_audio_loop_set_ring_enabled(bool on) noexcept [[clang::nonblocking]] {
    assert_driver_stopped();
    g_ring_enabled = on;
}

void morns_audio_loop_set_driver_running(bool running) noexcept [[clang::nonblocking]] {
    g_driver_running.store(running, std::memory_order_relaxed);
}

bool morns_audio_ring_enabled(void) noexcept [[clang::nonblocking]] {
    return g_ring_enabled;
}

size_t morns_audio_ring_space(void) noexcept [[clang::nonblocking]] {
    return (size_t)(kRingFrames - (g_head.load(std::memory_order_relaxed) -
                                   g_tail.load(std::memory_order_acquire)));
}

size_t morns_audio_ring_available(void) noexcept [[clang::nonblocking]] {
    return (size_t)(g_head.load(std::memory_order_acquire) -
                    g_tail.load(std::memory_order_relaxed));
}

size_t morns_audio_ring_read(float* dst, size_t max_frames) noexcept [[clang::nonblocking]] {
    const uint64_t tail = g_tail.load(std::memory_order_relaxed);
    const uint64_t head = g_head.load(std::memory_order_acquire);
    const uint64_t n = (head - tail) < max_frames ? (head - tail) : (uint64_t)max_frames;
    for (uint64_t i = 0; i < n; ++i) {
        const float* src = &g_ring[((tail + i) & (kRingFrames - 1)) * kCh];
        for (int c = 0; c < kCh; ++c)
            dst[i * kCh + c] = src[c];
    }
    g_tail.store(tail + n, std::memory_order_release);
    return (size_t)n;
}

void morns_audio_loop_set_input(const float* left, const float* right, int64_t frames) noexcept
    [[clang::nonblocking]] {
    assert_driver_stopped();
    g_in_src[0] = left;
    g_in_src[1] = right;
    g_in_frames = left && right && frames > 0 ? frames : 0;
}

void morns_audio_loop_set_input_start(int64_t frame) noexcept [[clang::nonblocking]] {
    g_in_start.store(frame, std::memory_order_release);
}

uint64_t morns_audio_ring_dropped(void) noexcept [[clang::nonblocking]] {
    return g_dropped.load(std::memory_order_relaxed);
}

bool morns_audio_loop_add_hook(morns_block_hook_c hook, void* ctx) noexcept [[clang::nonblocking]] {
    if (!hook || g_c_hook_count >= morns::rt::kMaxBlockHooks)
        return false;
    // No driver runs while hooks are added, so the slot can be filled after
    // add_block_hook has accepted it, and stays untouched when it refuses.
    CHook* slot = &g_c_hooks[g_c_hook_count];
    if (!morns::rt::add_block_hook(c_hook, slot))
        return false;
    *slot = CHook{hook, ctx};
    g_c_hook_count++;
    return true;
}

} // extern "C"

namespace morns::rt {

bool add_block_hook(BlockHook hook, void* ctx) noexcept [[clang::nonblocking]] {
    assert_driver_stopped();
    if (!hook || g_hook_count >= kMaxBlockHooks || g_driver_running.load(std::memory_order_relaxed))
        return false;
    g_hooks[g_hook_count++] = Hook{hook, ctx};
    return true;
}

void clear_block_hooks() noexcept [[clang::nonblocking]] {
    g_hook_count = 0;
    g_c_hook_count = 0;
}

} // namespace morns::rt
