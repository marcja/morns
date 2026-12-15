// bridge-host: the host side of the bridge wake bench (ticket #71).
// Usage: bridge-host [--blocks N] [--frames F] [--rate HZ] [--budget-pct P]
//                    [--warmup W] [--mechanism os_sync]
//                    [--stall-at SEQ --stall-ms MS]   (test hook: stall the engine once)
//                    [--crash-at SEQ]                 (test hook: engine exits at SEQ)
// Creates a POSIX shm region (/morns-<pid>-wake, DESIGN §5.2), spawns
// bridge-engine (found next to this binary) with the name, and plays a host
// audio thread: every F frames at HZ (paced with mach_wait_until) it bumps the
// request word, wakes the engine and waits for the reply with a budget of P%
// of the block (ADR 0021). Round trip = mach_absolute_time from the request
// store to seeing the reply. A reply past the budget is an xrun; unlike the
// real plugin, the host then keeps waiting (up to 1 s) so the recorded round
// trip, and max_us, is the true one rather than capped at the budget.
// Prints `bench/bench.py` suite JSON lines:
//   {"metric": "wake.<mechanism>.h<F>.{p50,p99,max}_us", ...}
//   {"metric": "wake.<mechanism>.h<F>.xruns_per_10k", ...}
//   {"correctness": ..., "detail": ...}
// Lateness (late replies, requests the engine skipped because a newer one
// arrived) only counts xruns. Correctness fails on protocol errors: a request
// neither answered nor skipped (lost), a duplicate or out-of-order reply, a
// failed wake, or an engine that does not exit cleanly. Warmup blocks count
// for correctness but not for the timing statistics.
#include "common.h"

#include <bridge/wake.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach/mach_time.h>
#include <new>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

using morns::bench::Region;
namespace wake = morns::bridge;

namespace {

struct Options {
    long blocks = 5000;
    long frames = 128;
    long rate = 48000;
    long budget_pct = 35;
    long warmup = 100;
    std::string mechanism = "os_sync";
    long stall_at = 0, stall_ms = 0, crash_at = 0;
    uint64_t period_ns = 0, period = 0, budget = 0; // derived; period/budget in ticks
};

[[noreturn]] void die(const char* msg) {
    std::fprintf(stderr, "bridge-host: %s\n", msg);
    std::exit(1);
}

long parse_long(const char* s, const char* what) {
    char* end = nullptr;
    long v = std::strtol(s, &end, 10);
    if (!s[0] || *end || v <= 0) {
        std::fprintf(stderr, "bridge-host: bad value for %s: %s\n", what, s);
        std::exit(2);
    }
    return v;
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (i + 1 >= argc) {
            std::fprintf(stderr, "bridge-host: %s needs a value\n", a.c_str());
            std::exit(2);
        }
        const char* v = argv[++i];
        if (a == "--blocks")
            o.blocks = parse_long(v, "--blocks");
        else if (a == "--frames")
            o.frames = parse_long(v, "--frames");
        else if (a == "--rate")
            o.rate = parse_long(v, "--rate");
        else if (a == "--budget-pct")
            o.budget_pct = parse_long(v, "--budget-pct");
        else if (a == "--warmup")
            o.warmup = parse_long(v, "--warmup");
        else if (a == "--stall-at")
            o.stall_at = parse_long(v, "--stall-at");
        else if (a == "--crash-at")
            o.crash_at = parse_long(v, "--crash-at");
        else if (a == "--stall-ms")
            o.stall_ms = parse_long(v, "--stall-ms");
        else if (a == "--mechanism")
            o.mechanism = v;
        else {
            std::fprintf(stderr, "bridge-host: unknown argument %s\n", a.c_str());
            std::exit(2);
        }
    }
    if (o.mechanism != "os_sync") {
        std::fprintf(stderr, "bridge-host: unknown mechanism %s (have: os_sync)\n",
                     o.mechanism.c_str());
        std::exit(2);
    }
    if (o.warmup >= o.blocks)
        o.warmup = 0;
    if (o.blocks > UINT32_MAX - 2 || o.budget_pct > 100) {
        std::fprintf(stderr, "bridge-host: --blocks or --budget-pct out of range\n");
        std::exit(2);
    }
    o.period_ns = static_cast<uint64_t>(o.frames) * 1'000'000'000ull / o.rate;
    o.period = wake::ns_to_ticks(o.period_ns);
    o.budget = wake::ns_to_ticks(o.period_ns * o.budget_pct / 100);
    if (o.period == 0 || o.budget == 0 || o.period > UINT32_MAX) {
        // thread_time_constraint_policy takes 32-bit tick counts.
        std::fprintf(stderr,
                     "bridge-host: block period out of range for a time-constraint thread\n");
        std::exit(2);
    }
    return o;
}

std::string engine_path() {
    char buf[4096];
    uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0)
        die("executable path too long");
    std::string p = buf;
    size_t slash = p.rfind('/');
    return (slash == std::string::npos ? std::string(".") : p.substr(0, slash)) + "/bridge-engine";
}

double percentile_us(const std::vector<uint64_t>& sorted_ticks, double q) {
    // Nearest rank: the smallest value with at least q of the samples at or below it.
    size_t n = sorted_ticks.size();
    size_t rank = static_cast<size_t>(q * static_cast<double>(n) + 0.999999);
    rank = std::clamp<size_t>(rank, 1, n);
    return static_cast<double>(wake::ticks_to_ns(sorted_ticks[rank - 1])) / 1000.0;
}

} // namespace

int main(int argc, char** argv) {
    Options o = parse(argc, argv);
    const uint64_t period = o.period;
    const uint64_t budget = o.budget;
    const uint64_t give_up = wake::ns_to_ticks(1'000'000'000); // per block, after the request

    // Shared region. Name <= 31 chars (macOS PSHMNAMLEN).
    char name[32];
    std::snprintf(name, sizeof name, "/morns-%d-wake", static_cast<int>(getpid()));
    shm_unlink(name);
    int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0)
        die("shm_open failed");
    if (ftruncate(fd, morns::bench::kRegionBytes) != 0) {
        shm_unlink(name);
        die("ftruncate failed");
    }
    void* mem =
        mmap(nullptr, morns::bench::kRegionBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (mem == MAP_FAILED) {
        shm_unlink(name);
        die("mmap failed");
    }
    auto* r = new (mem) Region();
    r->magic = morns::bench::kMagic;
    r->host_frames = static_cast<uint32_t>(o.frames);
    r->period_ticks = period;
    r->stall_at = static_cast<uint32_t>(o.stall_at);
    r->stall_ms = static_cast<uint32_t>(o.stall_ms);
    r->crash_at = static_cast<uint32_t>(o.crash_at);

    // Spawn the engine.
    std::string exe = engine_path();
    char* child_argv[] = {exe.data(), name, nullptr};
    pid_t child = 0;
    if (posix_spawn(&child, exe.c_str(), nullptr, nullptr, child_argv, environ) != 0) {
        shm_unlink(name);
        die("cannot spawn bridge-engine");
    }
    if (wake::wait_while_equal(&r->state, morns::bench::kBooting, 5'000'000'000ull) !=
            wake::WaitResult::changed ||
        r->state.load() != morns::bench::kReady) {
        kill(child, SIGKILL);
        waitpid(child, nullptr, 0);
        shm_unlink(name);
        die("engine did not become ready");
    }
    // The engine has mapped the region; nobody else needs the name.
    shm_unlink(name);

    std::vector<uint64_t> rtt(static_cast<size_t>(o.blocks));
    long late = 0, duplicate = 0, wake_errors = 0;
    if (!morns::bench::make_time_constraint(period, budget))
        die("thread_policy_set failed (time-constraint)");

    // The host audio thread: from here to the end of the loop nothing allocates.
    uint32_t seen = 0;                                    // last reply value observed
    const uint64_t slice = wake::ns_to_ticks(10'000'000); // engine liveness check, once late
    int status = 0;
    bool reaped = false; // the engine exited (crashed) during the run
    long done = 0;       // blocks issued
    uint64_t next = mach_absolute_time() + period;
    for (long b = 0; b < o.blocks && !reaped; ++b) {
        done = b + 1;
        mach_wait_until(next);
        next += period;
        const uint32_t seq = static_cast<uint32_t>(b + 1);
        const uint64_t t0 = mach_absolute_time();
        const uint64_t deadline = t0 + budget;
        r->request.store(seq, std::memory_order_release);
        if (wake::wake_one(&r->request) != 0)
            ++wake_errors;
        // Wait for the reply: within the budget it is on time; past it, an xrun,
        // but keep waiting (bounded) so the true round trip is recorded.
        bool answered = false;
        for (;;) {
            uint32_t got = r->reply.load(std::memory_order_acquire);
            if (got != seen) {
                if (got < seen || got > seq)
                    ++duplicate; // out of order, or an answer to a request never made
                seen = got;
            }
            if (got == seq) {
                answered = true;
                break;
            }
            // Within the budget, one wait. Once late, wait in 10 ms slices and
            // check the engine is still alive, so a crash ends the run at once.
            const uint64_t now = mach_absolute_time();
            if (now >= t0 + give_up)
                break;
            uint64_t until = now < deadline ? deadline : std::min(now + slice, t0 + give_up);
            wake::WaitResult w = wake::wait_while_equal_until(&r->reply, got, until);
            if (w == wake::WaitResult::error)
                break;
            if (w == wake::WaitResult::timed_out && until > deadline &&
                waitpid(child, &status, WNOHANG) == child) {
                reaped = true; // the engine is gone: stop here
                break;
            }
        }
        const uint64_t t1 = mach_absolute_time();
        rtt[static_cast<size_t>(b)] = t1 - t0;
        if (!answered || t1 - t0 > budget)
            ++late;    // given up after 1 s: the engine may still answer or skip it
        if (next < t1) // fell behind (e.g. a stalled host): resync, don't burst
            next = t1 + period;
    }

    const bool crashed = reaped; // the engine exited before we asked it to
    bool hung = false;
    if (!crashed) {
        // Let the final reply land, then stop the engine.
        const uint32_t last_seq = static_cast<uint32_t>(o.blocks);
        const uint64_t drain = mach_absolute_time() + wake::ns_to_ticks(200'000'000);
        for (uint32_t cur = r->reply.load(); cur != last_seq; cur = r->reply.load())
            if (wake::wait_while_equal_until(&r->reply, cur, drain) != wake::WaitResult::changed)
                break;
        r->stop.store(1, std::memory_order_release);
        // A distinct value, so the engine's wait returns now and sees `stop`.
        r->request.store(last_seq + 1, std::memory_order_release);
        wake::wake_one(&r->request);
        // Bounded reap: give the engine 2 s to exit, then kill it and report it failed.
        for (int i = 0; i < 2000 && !reaped; ++i) {
            pid_t w = waitpid(child, &status, WNOHANG);
            if (w == child)
                reaped = true;
            else if (w < 0 && errno != EINTR)
                break;
            else
                usleep(1000);
        }
        if (!reaped) {
            hung = true;
            kill(child, SIGKILL);
            waitpid(child, nullptr, 0);
        }
    }
    char engine_desc[48];
    if (hung)
        std::snprintf(engine_desc, sizeof engine_desc, "hung (killed)");
    else if (WIFEXITED(status))
        std::snprintf(engine_desc, sizeof engine_desc, "%sexit %d", crashed ? "crashed, " : "",
                      WEXITSTATUS(status));
    else if (WIFSIGNALED(status))
        std::snprintf(engine_desc, sizeof engine_desc, "%ssignal %d", crashed ? "crashed, " : "",
                      WTERMSIG(status));
    else
        std::snprintf(engine_desc, sizeof engine_desc, "unknown status");

    const long answered = r->answered.load();
    const long skipped = r->skipped.load();
    // Every request is either answered or skipped (superseded while late);
    // anything else (including blocks never issued after a crash) was lost.
    const long accounted = answered + skipped;
    const long lost = o.blocks - std::min<long>(accounted, o.blocks);
    if (accounted > o.blocks)
        duplicate += accounted - o.blocks;
    const bool engine_ok = !crashed && !hung && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    const long all_wake_errors = wake_errors + r->wake_errors.load();
    const bool correct = lost == 0 && duplicate == 0 && engine_ok && all_wake_errors == 0;

    // Timing over the blocks actually issued, past warmup (all of them if a
    // crash came first; a 0 placeholder if none were).
    const long from = done > o.warmup ? o.warmup : 0;
    std::vector<uint64_t> sorted(rtt.begin() + from, rtt.begin() + done);
    if (sorted.empty())
        sorted.push_back(0);
    std::sort(sorted.begin(), sorted.end());
    char scen[64];
    std::snprintf(scen, sizeof scen, "wake.%s.h%ld", o.mechanism.c_str(), o.frames);
    std::printf("{\"metric\": \"%s.p50_us\", \"value\": %.3f}\n", scen,
                percentile_us(sorted, 0.50));
    std::printf("{\"metric\": \"%s.p99_us\", \"value\": %.3f}\n", scen,
                percentile_us(sorted, 0.99));
    std::printf("{\"metric\": \"%s.max_us\", \"value\": %.3f}\n", scen, percentile_us(sorted, 1.0));
    std::printf("{\"metric\": \"%s.xruns_per_10k\", \"value\": %.3f}\n", scen,
                10000.0 * static_cast<double>(late) / static_cast<double>(o.blocks));
    std::printf("{\"correctness\": %s, \"detail\": \"%s: %ld blocks, %ld lost, %ld duplicate, "
                "%ld late (xrun), %ld skipped, %ld wake errors, engine %s\"}\n",
                correct ? "true" : "false", scen, o.blocks, lost, duplicate, late, skipped,
                all_wake_errors, engine_desc);
    munmap(mem, morns::bench::kRegionBytes);
    return 0;
}
