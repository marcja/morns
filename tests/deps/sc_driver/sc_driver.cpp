/* Drives an embedded scsynth World through the SC_AUDIO_API_MORNS driver
 * (patches/supercollider/0003-morns-audio-driver.patch), the way the engine's
 * audio thread will: World_New opens no audio device, then the caller runs one
 * 64-frame block per World_RunBlock call with its own sample counter.
 *   1. World_New at 48000 Hz / 64 frames; the driver reports no device.
 *   2. 100 blocks with no nodes: every output sample is 0 (inputs are not).
 *   3. After a 600 ms stall (host stopped calling), a bundle stamped
 *      now + 50 ms runs about 37 blocks later in a burst: oscTime resyncs to
 *      wall clock rather than lagging it.
 *   4. A jump in the sample counter (30 blocks skipped) advances oscTime by
 *      30 blocks (40 ms).
 *   5. After a 150 ms stall with a contiguous counter (under the 0.25 s that
 *      covers bursts ahead of wall clock), a bundle stamped now + 50 ms still
 *      runs about 37 blocks later: time resyncs forward instead of lagging.
 * The bounds widen by the wall time the test thread spent (preemption on a
 * loaded CI runner shifts the result by that much). No bundle is reported
 * late. Usage: deps_sc_driver <ugen plugin dir>.
 * Prints one "ok" line per check; exits non-zero on any failure. */
#include "SC_World.h"
#include "SC_WorldOptions.h"
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

static std::mutex gLogLock;
static std::string gLog;

static int capture(const char* fmt, va_list ap) {
    char buf[1024];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    std::lock_guard<std::mutex> lock(gLogLock);
    gLog += buf;
    return n;
}

static bool logHas(const char* s) {
    std::lock_guard<std::mutex> lock(gLogLock);
    return gLog.find(s) != std::string::npos;
}

static int fail(const char* what) {
    std::lock_guard<std::mutex> lock(gLogLock);
    fprintf(stderr, "scsynth log:\n%s", gLog.c_str());
    fprintf(stderr, "tests/deps/sc_driver/sc_driver.cpp:1: error: %s\n", what);
    fflush(nullptr);
    std::_Exit(1); // the World's threads are still running: skip static destructors
}

// OSC time tag for wall clock + offset (seconds since 1900, 32.32 fixed point).
static uint64_t oscTimeIn(double offsetSecs) {
    using namespace std::chrono;
    double t = duration<double>(system_clock::now().time_since_epoch()).count() + offsetSecs;
    double secs = t + 2208988800.0;
    return (uint64_t)secs << 32 | (uint64_t)((secs - (double)(uint64_t)secs) * 4294967296.0);
}

static void put32(char* p, uint32_t v) {
    p[0] = (char)(v >> 24), p[1] = (char)(v >> 16), p[2] = (char)(v >> 8), p[3] = (char)v;
}

// A bundle at <time> holding ["/c_set", bus, value]; World_SendPacket copies it.
static bool sendCSetAt(World* world, uint64_t time, int bus, float value) {
    char b[40] = {0};
    memcpy(b, "#bundle", 8);
    put32(b + 8, (uint32_t)(time >> 32));
    put32(b + 12, (uint32_t)time);
    put32(b + 16, 20);
    memcpy(b + 20, "/c_set", 7);
    memcpy(b + 28, ",if", 4);
    put32(b + 32, (uint32_t)bus);
    uint32_t v;
    memcpy(&v, &value, 4);
    put32(b + 36, v);
    return World_SendPacket(world, sizeof b, b, nullptr);
}

static float gIn[2][64], gOut[2][64];
static const float* const gIns[2] = {gIn[0], gIn[1]};
static float* const gOuts[2] = {gOut[0], gOut[1]};

static double wallSecs() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// Blocks (1.333 ms each) that <secs> of wall time can shift a result by.
static int blocksIn(double secs) {
    return (int)(secs * 48000. / 64.) + 1;
}

// Runs blocks from *sample until control bus <bus> reads 1; returns the
// number of blocks run (the firing block included), or -1 after <limit>.
static int blocksUntilSet(World* world, int64 sample, int bus, int limit) {
    for (int i = 1; i <= limit; ++i, sample += 64) {
        if (!World_RunBlock(world, gIns, gOuts, sample))
            return -1;
        if (world->mControlBus[bus] == 1.f)
            return i;
    }
    return -1;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: deps_sc_driver <ugen plugin dir>\n");
        return 2;
    }
    SetPrintFunc(capture);

    WorldOptions options;
    options.mNumInputBusChannels = 2;
    options.mNumOutputBusChannels = 2;
    options.mLoadGraphDefs = 0;
    options.mRendezvous = false;
    options.mUGensPluginPath = argv[1];
    World* world = World_New(&options);
    if (!world)
        return fail("World_New failed with the morns driver");
    if (world->mSampleRate != 48000. || world->mBufLength != 64)
        return fail("World is not 48000 Hz / 64 frames");
    if (!logHas("sample rate = 48000.000000, driver's block size = 64"))
        return fail("driver did not report 48000 Hz / 64 frames");
    // SC_CoreAudio.cpp's DriverSetup prints "Number of Devices" and the device names.
    if (logHas("Device"))
        return fail("the driver touched a CoreAudio device");
    printf("ok World_New: 48000 Hz, 64 frames, no audio device\n");

    // 2. silence with no nodes, whatever the input
    int64 sample = 0;
    for (int b = 0; b < 100; ++b, sample += 64) {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 64; ++i)
                gIn[c][i] = 0.5f, gOut[c][i] = 7.f;
        if (!World_RunBlock(world, gIns, gOuts, sample))
            return fail("World_RunBlock returned false");
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 64; ++i)
                if (gOut[c][i] != 0.f)
                    return fail("output is not silent with no nodes");
    }
    printf("ok 100 blocks: silent output\n");

    // 3. stall, then a bundle 50 ms ahead (2400 samples = 37.5 blocks)
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    double t0 = wallSecs();
    if (!sendCSetAt(world, oscTimeIn(0.05), 0, 1.f))
        return fail("World_SendPacket failed");
    int n = blocksUntilSet(world, sample, 0, 1000);
    int slack = blocksIn(wallSecs() - t0);
    sample += 64 * (n > 0 ? n : 0);
    printf("bundle at +50 ms after a 600 ms stall ran in block %d (slack %d)\n", n, slack);
    if (n < 34 - slack || n > 41)
        return fail("bundle after a 600 ms stall did not run about 38 blocks later");
    printf("ok after a 600 ms stall: bundle at +50 ms ran in block %d\n", n);

    // 4. skip 30 blocks (40 ms) in the sample counter after a resync block
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    t0 = wallSecs();
    World_RunBlock(world, gIns, gOuts, sample); // resync after the stall
    sample += 64;
    if (!sendCSetAt(world, oscTimeIn(0.05), 1, 1.f))
        return fail("World_SendPacket failed");
    int late = blocksIn(wallSecs() - t0); // a later stamp runs later
    n = blocksUntilSet(world, sample + 64 * 30, 1, 1000);
    slack = blocksIn(wallSecs() - t0);
    sample += 64 * 30 + 64 * (n > 0 ? n : 0);
    printf("bundle at +50 ms ran %d blocks after skipping 30 blocks (slack %d)\n", n, slack);
    if (n < 4 - slack || n > 10 + late)
        return fail("a sample counter jump did not advance oscTime");
    printf("ok sample counter jump: bundle ran %d blocks later\n", n);

    // 5. a 150 ms stall with a contiguous counter
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    World_RunBlock(world, gIns, gOuts, sample); // resync after the long stall
    sample += 64;
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    t0 = wallSecs();
    if (!sendCSetAt(world, oscTimeIn(0.05), 2, 1.f))
        return fail("World_SendPacket failed");
    n = blocksUntilSet(world, sample, 2, 1000);
    slack = blocksIn(wallSecs() - t0);
    printf("bundle at +50 ms after a 150 ms stall ran in block %d (slack %d)\n", n, slack);
    if (n < 34 - slack || n > 41)
        return fail("after a 150 ms stall oscTime lagged wall clock (bundle ran late)");
    printf("ok after a 150 ms stall: bundle at +50 ms ran in block %d\n", n);

    if (logHas("late "))
        return fail("a bundle was reported late");
    printf("ok no late bundles\n");

    World_Cleanup(world, true);
    return 0;
}
