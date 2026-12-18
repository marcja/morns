// engine/sc_host/sc_spike.cpp: see sc_spike.h.
#include "sc_host/sc_spike.h"

#include "rt/sc_block.h"
#include "sc_host/scsynth_world.h"

#include "SC_World.h"
#include <lo/lo.h>
#include <sndfile.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace morns::sc_host {

namespace {

constexpr int kRate = 48000;
constexpr int kOutputs = 2;
constexpr int kReplyTimeoutMs = 5000;

bool parse_number(const char* s, double& v) {
    char* end = nullptr;
    v = std::strtod(s, &end);
    return end != s && *end == '\0';
}

// The name of the first SynthDef in a .scsyndef file (SCgf, version 1 or 2).
bool first_def_name(const std::vector<char>& d, std::string& name) {
    if (d.size() < 11 || std::memcmp(d.data(), "SCgf", 4) != 0)
        return false;
    size_t len = (unsigned char)d[10];
    if (d.size() < 11 + len || len == 0)
        return false;
    name.assign(d.data() + 11, len);
    return true;
}

// Replies the spike waits for from the World over UDP.
struct Replies {
    bool done_d_recv = false;
    bool synced = false;
    std::string fail;
};

int on_done(const char*, const char* types, lo_arg** argv, int argc, lo_message, void* user) {
    auto* r = static_cast<Replies*>(user);
    if (argc >= 1 && types[0] == 's' && std::strcmp(&argv[0]->s, "/d_recv") == 0)
        r->done_d_recv = true;
    return 0;
}

int on_synced(const char*, const char*, lo_arg**, int, lo_message, void* user) {
    static_cast<Replies*>(user)->synced = true;
    return 0;
}

int on_fail(const char*, const char* types, lo_arg** argv, int argc, lo_message, void* user) {
    auto* r = static_cast<Replies*>(user);
    r->fail = "/fail";
    for (int i = 0; i < argc; ++i)
        if (types[i] == 's')
            r->fail += std::string(" ") + &argv[i]->s;
    return 0;
}

} // namespace

bool parse_spike_args(int argc, char** argv, SpikeOptions& o, std::string& error) {
    bool have_def = false, have_secs = false, have_out = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (i + 1 >= argc) {
            error = "missing value for " + a;
            return false;
        }
        const char* v = argv[++i];
        double n = 0;
        if (a == "--synthdef") {
            o.synthdef = v, have_def = true;
        } else if (a == "--out") {
            o.out = v, have_out = true;
        } else if (a == "--plugins") {
            o.plugin_dir = v;
        } else if (a == "--seconds") {
            if (!parse_number(v, n) || !(n > 0)) {
                error = "--seconds needs a positive number, got " + std::string(v);
                return false;
            }
            o.seconds = n, have_secs = true;
        } else if (a == "--udp-port") {
            if (!parse_number(v, n) || n < 1 || n > 65535 || n != std::floor(n)) {
                error = "--udp-port needs a port number, got " + std::string(v);
                return false;
            }
            o.udp_port = (int)n;
        } else {
            error = "unknown option " + a;
            return false;
        }
    }
    if (!have_def || !have_secs || !have_out) {
        error =
            "usage: morns-sc-spike --synthdef <file> --seconds <s> --out <wav> [--udp-port <p>] "
            "[--plugins <dir>]";
        return false;
    }
    return true;
}

SpikeResult run_spike(const SpikeOptions& o) {
    SpikeResult res;
    auto fail = [&res](std::string e) {
        res.error = std::move(e);
        return res;
    };

    std::ifstream in(o.synthdef, std::ios::binary);
    std::vector<char> def((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string name;
    if (!in.good() && !in.eof())
        return fail("cannot read " + o.synthdef);
    if (!first_def_name(def, name))
        return fail(o.synthdef + " is not a SynthDef file (SCgf)");

    ScWorldConfig cfg;
    cfg.sample_rate = kRate;
    cfg.block_frames = rt::kScBlockFrames;
    cfg.num_inputs = 0;
    cfg.num_outputs = kOutputs;
    cfg.plugin_dir = o.plugin_dir;
    cfg.udp_port = o.udp_port;
    cfg.udp_port_attempts = o.udp_port_attempts;
    std::string err;
    auto sc = ScWorld::create(cfg, err);
    if (!sc)
        return fail(err);
    res.udp_port = sc->udp_port();

    float buf[kOutputs][rt::kScBlockFrames];
    float* const outs[kOutputs] = {buf[0], buf[1]};
    rt::ScBlockClock clock;

    // OSC client: a liblo server on an ephemeral port, so the World replies to it.
    Replies replies;
    lo_server client = lo_server_new(nullptr, nullptr);
    if (!client)
        return fail("liblo: cannot open a client socket");
    lo_server_add_method(client, "/done", nullptr, on_done, &replies);
    lo_server_add_method(client, "/synced", nullptr, on_synced, &replies);
    lo_server_add_method(client, "/fail", nullptr, on_fail, &replies);
    lo_address world_addr = lo_address_new("127.0.0.1", std::to_string(res.udp_port).c_str());
    auto close_client = [&] {
        lo_address_free(world_addr);
        lo_server_free(client);
    };

    // Runs blocks (asynchronous commands finish on the RT side) until `ready`.
    // Harness-only: it interleaves blocks with OSC reply polling and a
    // timeout on one thread. In the engine, the audio thread only runs blocks;
    // OSC replies are read on a non-RT thread.
    auto pump_until = [&](const bool& ready, const char* what) -> bool {
        auto t0 = std::chrono::steady_clock::now();
        while (!ready && replies.fail.empty()) {
            if (!rt::sc_run_block(sc->world(), clock, nullptr, outs)) {
                replies.fail = "World_RunBlock failed: no morns driver";
                break;
            }
            lo_server_recv_noblock(client, 1);
            if (std::chrono::steady_clock::now() - t0 >
                std::chrono::milliseconds(kReplyTimeoutMs)) {
                replies.fail = std::string("timed out waiting for ") + what;
                break;
            }
        }
        return ready;
    };

    lo_blob blob = lo_blob_new((int32_t)def.size(), def.data());
    lo_message m = lo_message_new();
    lo_message_add_blob(m, blob);
    int sent = lo_send_message_from(world_addr, client, "/d_recv", m);
    lo_message_free(m);
    lo_blob_free(blob);
    if (sent < 0 || !pump_until(replies.done_d_recv, "/done /d_recv")) {
        close_client();
        return fail("/d_recv: " + (sent < 0 ? std::string("send failed") : replies.fail));
    }

    // /s_new <name> 1000 addToHead 0, then /sync so the node is running before
    // the render starts.
    lo_send_from(world_addr, client, LO_TT_IMMEDIATE, "/s_new", "siii", name.c_str(), 1000, 0, 0);
    lo_send_from(world_addr, client, LO_TT_IMMEDIATE, "/sync", "i", 1);
    bool ok = pump_until(replies.synced, "/synced");
    // A /fail for /s_new can arrive just before /synced.
    lo_server_recv_noblock(client, 0);
    close_client();
    if (!ok || !replies.fail.empty())
        return fail("/s_new " + name + ": " + replies.fail);
    res.setup_blocks = clock.blocks;

    // Render: no real-time pacing, blocks run back to back (~2000x real time).
    // Timed (wall-clock-stamped) bundles are therefore unreliable here: the
    // driver's clock runs ahead of wall clock and its DLL resyncs about every
    // 250 ms of wall time. Immediate messages are fine.
    const uint64_t blocks = (uint64_t)std::llround(o.seconds * kRate / rt::kScBlockFrames);
    if (blocks == 0)
        return fail("--seconds is shorter than one 64-frame block");
    std::vector<float> wav((size_t)blocks * rt::kScBlockFrames * kOutputs);
    const uint64_t first = clock.blocks;
    const int64_t first_buf_counter = sc->world()->mBufCounter;
    auto t0 = std::chrono::steady_clock::now();
    for (uint64_t b = 0; b < blocks; ++b) {
        if (!rt::sc_run_block(sc->world(), clock, nullptr, outs))
            return fail("World_RunBlock failed");
        float* dst = wav.data() + (size_t)b * rt::kScBlockFrames * kOutputs;
        for (int i = 0; i < rt::kScBlockFrames; ++i)
            for (int c = 0; c < kOutputs; ++c)
                dst[i * kOutputs + c] = buf[c][i];
    }
    res.render_wall_secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    res.render_blocks = clock.blocks - first;
    res.world_buf_counter_delta = (int64_t)sc->world()->mBufCounter - first_buf_counter;
    sc.reset(); // World_Cleanup before writing: the World's threads are done

    SF_INFO info{};
    info.samplerate = kRate;
    info.channels = kOutputs;
    info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
    SNDFILE* f = sf_open(o.out.c_str(), SFM_WRITE, &info);
    if (!f)
        return fail("cannot write " + o.out + ": " + sf_strerror(nullptr));
    const sf_count_t frames = (sf_count_t)(wav.size() / kOutputs);
    res.frames = sf_writef_float(f, wav.data(), frames);
    sf_close(f);
    if (res.frames != frames)
        return fail("short write to " + o.out);
    res.ok = true;
    return res;
}

} // namespace morns::sc_host
