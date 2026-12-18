// engine/sc_host/scsynth_world.cpp: see scsynth_world.h.
#include "sc_host/scsynth_world.h"

#include "SC_World.h"
#include "SC_WorldOptions.h"

namespace morns::sc_host {

const char* default_plugin_dir() {
    return MORNS_SC_PLUGIN_DIR;
}

std::unique_ptr<ScWorld> ScWorld::create(const ScWorldConfig& config, std::string& error) {
    ScWorldConfig c = config;
    if (c.plugin_dir.empty())
        c.plugin_dir = default_plugin_dir();

    WorldOptions options;
    options.mPreferredSampleRate = (uint32)c.sample_rate;
    options.mBufLength = (uint32)c.block_frames;
    options.mPreferredHardwareBufferFrameSize = (uint32)c.block_frames;
    options.mNumInputBusChannels = (uint32)c.num_inputs;
    options.mNumOutputBusChannels = (uint32)c.num_outputs;
    options.mLoadGraphDefs = 0;  // SynthDefs come over OSC (/d_recv)
    options.mRendezvous = false; // no Bonjour publishing
    options.mMaxLogins = (uint32)c.max_logins;
    options.mUGensPluginPath = c.plugin_dir.c_str(); // copied by World_New
    World* world = World_New(&options);
    if (!world) {
        error = "World_New failed (plugins: " + c.plugin_dir + ")";
        return nullptr;
    }
    std::unique_ptr<ScWorld> w(new ScWorld(world, c));
    if (world->mSampleRate != (double)c.sample_rate || world->mBufLength != c.block_frames) {
        error = "World is not " + std::to_string(c.sample_rate) + " Hz / " +
                std::to_string(c.block_frames) + " frames";
        return nullptr;
    }
    if (c.udp_port != 0) {
        const int attempts = c.udp_port_attempts > 1 ? c.udp_port_attempts : 1;
        for (int i = 0; i < attempts && w->udp_port_ == 0; ++i)
            if (c.udp_port + i <= 65535 && World_OpenUDP(world, "127.0.0.1", c.udp_port + i))
                w->udp_port_ = c.udp_port + i;
        if (w->udp_port_ == 0) {
            error = "World_OpenUDP failed on 127.0.0.1:" + std::to_string(c.udp_port) +
                    (attempts > 1 ? " (+" + std::to_string(attempts - 1) + " more)" : "");
            return nullptr;
        }
    }
    return w;
}

ScWorld::~ScWorld() {
    World_Cleanup(world_, true);
}

} // namespace morns::sc_host
