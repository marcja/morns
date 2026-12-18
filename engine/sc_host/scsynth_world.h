// engine/sc_host/scsynth_world.h: lifecycle of the embedded scsynth World
// (ADR 0002, DESIGN §5.6) built with the morns driver (SC_AUDIO_API_MORNS).
// Belongs here: World_New options, the localhost UDP port, World_Cleanup.
// Not here: running blocks (-> engine/rt/sc_block.h), the spike's SynthDef
// and WAV handling (-> sc_spike.h).
// Used by: morns-sc-spike (tickets #69, #70); later the engine.
#pragma once

#include <memory>
#include <string>

struct World;

namespace morns::sc_host {

struct ScWorldConfig {
    int sample_rate = 48000; // ADR 0005
    int block_frames = 64;
    int num_inputs = 0;
    int num_outputs = 2;
    // UGen plugins (*.scx); defaults to the `supercollider` dependency set's
    // share/SuperCollider/Resources/plugins.
    std::string plugin_dir;
    // UDP port on 127.0.0.1 for OSC clients (the spike, then sclang); 0: none.
    int udp_port = 0;
    // Ports tried, from udp_port up, on the same World if a bind fails (a
    // second World in the process could not serve UDP; see ScWorld).
    int udp_port_attempts = 1;
    // OSC clients that may /notify (scsynth -l). 1, as sclang's ServerOptions
    // default passes when it boots scsynth (norns does too); sclang rejects a
    // server reporting more than 32, and scsynth's own default is 64.
    int max_logins = 1;
};

// Owns one World. Only one World with a UDP port per process: scsynth leaks
// its port object (bound socket, pointer to the World) at World_Cleanup, and
// World_Cleanup's stopAsioThread() stops the global asio ioService for good
// (SC_ComPort.cpp:463-468: stop() without restart()), so a later World's
// ports would never receive.
// The thread that destroys it must have stopped calling sc_run_block.
class ScWorld {
  public:
    // nullptr with `error` set if World_New or World_OpenUDP fails.
    static std::unique_ptr<ScWorld> create(const ScWorldConfig& config, std::string& error);
    ~ScWorld(); // World_Cleanup(world, true): required before exit
    ScWorld(const ScWorld&) = delete;
    ScWorld& operator=(const ScWorld&) = delete;

    World* world() const { return world_; }
    const ScWorldConfig& config() const { return config_; }
    int udp_port() const { return udp_port_; } // the port bound; 0: none

  private:
    ScWorld(World* world, const ScWorldConfig& config) : world_(world), config_(config) {}
    World* world_;
    ScWorldConfig config_;
    int udp_port_ = 0;
};

// The default UGen plugin dir compiled in from the dependency cache.
const char* default_plugin_dir();

} // namespace morns::sc_host
