// morns (ticket #119): copied unchanged from norns v2.9.4 crone/src/effects/CompressorParams.h.
#pragma once

namespace crone {
typedef enum {
    RATIO = 0,
    THRESHOLD = 1,
    ATTACK = 2,
    RELEASE = 3,
    GAIN_PRE = 4,
    GAIN_POST = 5,
} CompressorParam;
} // namespace crone
