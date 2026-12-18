// engine/rt/sc_block.h: the audio thread's per-block call into the embedded
// scsynth World (ADR 0002, DESIGN §5.6).
// Belongs here: running one 64-frame block of a World on the RT thread.
// Not here: World lifecycle, UDP port, SynthDef loading (-> engine/sc_host/).
// Called from: the engine's audio thread (later); morns-sc-spike today.
#pragma once

#include <cstdint>

struct World;

namespace morns::rt {

// The engine runs at 48 kHz in 64-frame blocks (ADR 0005).
inline constexpr int kScBlockFrames = 64;

// The caller's sample clock for one World: `sample` is the counter at the next
// block's first frame (scheduled bundles run on it), `blocks` counts the
// blocks run. Owned by the thread that calls sc_run_block.
struct ScBlockClock {
    int64_t sample = 0;
    uint64_t blocks = 0;
};

// Runs one 64-frame block of `world` on the calling thread and advances
// `clock` by one block. `in`/`out` are non-interleaved channel pointers
// (mNumInputs/mNumOutputs channels of 64 floats; `in` may be null with no
// inputs). Returns false, leaving `clock` unchanged, if `world` has no morns
// driver. noexcept: an exception escaping World_RunBlock terminates rather
// than unwinding into the audio thread.
// Not yet truly nonblocking (tracked in #83): libscsynth's World_RunBlock
// (patch supercollider/0003) is unannotated; it wakes the NRT thread each
// block through mAudioSync.Signal() (a std::mutex inside
// condition_variable_any, outside the patch's try); its catch path calls
// scprintf on the RT thread, and scsynth's default print function writes to
// stdout; and a UGen exception caught there leaves `out` unwritten. All must
// be fixed before the engine's real audio thread calls this.
bool sc_run_block(World* world, ScBlockClock& clock, const float* const* in,
                  float* const* out) noexcept [[clang::nonblocking]];

} // namespace morns::rt
