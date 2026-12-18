// engine/rt/sc_block.cpp: one 64-frame block of the embedded scsynth World.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py).
#include "rt/sc_block.h"

#include "SC_WorldOptions.h"

namespace morns::rt {

bool sc_run_block(World* world, ScBlockClock& clock, const float* const* in,
                  float* const* out) noexcept [[clang::nonblocking]] {
    // World_RunBlock is not annotated and not yet nonblocking (#83).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-warning-option"
#pragma clang diagnostic ignored "-Wfunction-effects"
    const bool ran = World_RunBlock(world, in, out, clock.sample);
#pragma clang diagnostic pop
    if (!ran)
        return false;
    clock.sample += kScBlockFrames;
    ++clock.blocks;
    return true;
}

} // namespace morns::rt
