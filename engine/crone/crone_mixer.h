// engine/crone/crone_mixer.h: the morns entry points to the ported crone
// mixer (ticket #119). On norns, matron's oracle sends mixer commands to
// crone over OSC and crone's OscInterface posts them to the mixer's command
// queue; here oracle_mixer.c calls crone_mixer_send() with the same OSC path
// and arguments, and it posts the same command (Commands::mixerCommands).
// Belongs here: the path -> command table (upstream crone/src/OscInterface.cpp,
// mixer paths only) and the one mixer instance.
// Not here: running the mixer each block (-> engine/rt/mixer_process.cpp),
// the oracle calls (-> engine/platform/oracle_mixer.c).
// Called from: the matron main (Lua) thread only: the command queue is
// single-producer. The audio thread is its one consumer. Debug builds trap
// if crone_mixer_send is called from a second thread.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Posts the mixer command crone's OSC server would post for `path`.
// Paths with an "f" argument take `value` and ignore idx;
// "/set/level/monitor_mix" ("if") takes idx and value. Returns false (and
// posts nothing) for a path crone does not serve, as an unknown OSC path is
// dropped there.
bool crone_mixer_send(const char* path, int idx, float value);

#ifdef __cplusplus
} // extern "C"

namespace crone {
class MixerClient;
// The engine's one mixer, constructed at static initialization (48 kHz).
// Returns a reference to a global: nonblocking, so the audio thread may call it.
MixerClient& mixer() noexcept [[clang::nonblocking]];
} // namespace crone
#endif
