// engine/rt/sc_block.cpp: one 64-frame block of the embedded scsynth World.
// RT code: no allocation, locks or logging (engine/CLAUDE.md, lint-rt.py).
#include "rt/sc_block.h"

#include "SC_WorldOptions.h"

namespace morns::rt {

bool sc_run_block(World* world, ScBlockClock& clock, const float* const* in, float* const* out)
    [[clang::nonblocking]] {
    if (!World_RunBlock(world, in, out, clock.sample))
        return false;
    clock.sample += kScBlockFrames;
    ++clock.blocks;
    return true;
}

} // namespace morns::rt
