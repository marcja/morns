// morns (ticket #119): copied from norns v2.9.4 crone/src/PeakMeter.h. #121:
// `val` is stored and loaded with relaxed atomics (marked "morns:"), as the
// poll thread (platform/polls.c) reads it while the audio thread writes it.
#pragma once

#include "Taper.h"
#include "Utilities.h"

namespace crone {

class PeakMeter {
    float val;
    Slew slew;

  public:
    PeakMeter()
        : val(0),
          // hackery: hard-coded block size, samplerate, and rise/fall
          slew(48000 / 128, 0, 0.3) {}

    void update(float* src, size_t numFrames) {
        float max = getMax(src, numFrames);
        // morns: relaxed atomic store (upstream: val = ...).
        float v = slew.process(max);
        __atomic_store(&val, &v, __ATOMIC_RELAXED);
    }

    // morns: relaxed atomic loads (upstream: plain reads of val).
    float get() const {
        float v;
        __atomic_load(&val, &v, __ATOMIC_RELAXED);
        return v;
    }
    float getPos() const { return Taper::Vu::getPos(get()); }

  private:
    // get max value in audio block
    static float getMax(float* src, size_t numFrames) {
        float fmax = 0.f;
        float f;
        for (size_t i = 0; i < numFrames; ++i) {
            f = fabsf(src[i]);
            if (f > fmax) {
                fmax = f;
            }
        }
        return fmax;
    }
};
} // namespace crone
