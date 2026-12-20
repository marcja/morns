// bridge-host: the host side of the bridge wake bench (tickets #71-#74, #130).
// Usage: bridge-host [--blocks N | --seconds S] [--min-timed T] [--host-block F[,F...]] [--rate HZ]
//                    [--budget-pct P] [--warmup W] [--mechanism M[,M...]]
//                    [--work-interval on|join|off[,...]] [--spin-us US]
//                    [--prewake-us L[,L...]] [--prewake-spin-us S]
//                    [--load-host-block F[,F...]]
//                    [--stall-at SEQ --stall-ms MS]   (test hook: stall the engine once)
//                    [--crash-at SEQ]                 (test hook: engine exits at SEQ)
// Creates a POSIX shm region (/morns-<pid>-wake, DESIGN §5.2), spawns
// bridge-engine (found next to this binary) with the name, and plays a host
// audio thread: every F frames at HZ (paced with mach_wait_until) it is called
// once. When the call needs new engine output it bumps the request word, wakes
// the engine and waits for the reply with a budget of P% of the host block
// (ADR 0021). Round trip = mach_absolute_time from the request store to seeing
// the reply. A reply past the budget is an xrun; unlike the real plugin, the
// host then keeps waiting (up to 1 s) so the recorded round trip, and max_us,
// is the true one rather than capped at the budget.
// Host blocks (--host-block, alias --frames; default 128): the engine works in
// 64-frame blocks (ADR 0005). A host block of 64k frames wakes the engine on
// every call to run k blocks. A smaller host block (32, or 16) wakes it only on
// the calls that need a new engine block (every other call at 32 frames; the
// rest play the block already rendered), so the round trip, the xruns and the
// correctness counts cover only the calls that wake it, with the budget still
// P% of the host block. Other sizes are rejected.
// Work interval (--work-interval, default on; tickets #73, #74, DESIGN §5.2,
// ADR 0028): with "on" (metric label wi) the engine joins its own
// AudioWorkIntervalCreate interval and runs each wake between
// os_workgroup_interval_start(request time, request time + budget) and _finish.
// "join" (label join; the ADR 0028 configuration): it joins the interval and
// never starts or finishes it. "off" (label nowi): a time-constraint thread only. Mechanisms
// (engine/bridge/ wake.h): os_sync (default), mach_sem, spin, prewake; the spin bound is --spin-us
// (default 50). prewake (option E, ticket #130): the engine predicts the next request (its last
// request time + its wake period), wakes L before it (--prewake-us, a list: one scenario per L,
// default 50), spins on the request word for at most S (--prewake-spin-us, default 200), then
// blocks; the host's reply wait is spin's (--spin-us, then os_sync), so prewake is spin plus the
// engine pre-wake. L and S must each be at most a quarter of the engine's wake period.
// Comma-separated lists run every (host block, mechanism, work interval) combination in turn, each
// with a fresh region and engine. Work interval is innermost and alternates which setting goes
// first, so on/off pairs run back to back under the same conditions; the whole order rotates by
// BENCH_RUN * n / 7 (bench.py's 7 runs spread over the list), so no scenario always runs first. CPU
// load (--load-host-block, ticket #74, DESIGN §9.2): at each listed host block (which must also be
// in --host-block), every (mechanism, work interval) scenario runs a second time, right after its
// idle run, with the load generator on (load.h: one busy thread per performance core at default
// priority plus a memory-bandwidth thread) from just before the host loop to just after it. Length
// per scenario: --blocks host calls (default 5000), or --seconds of host time; warmup (--warmup,
// default 100) counts wakes. --min-timed T then lengthens any scenario to at least T timed wakes
// after the warmup, so p99 is not just the max at big host blocks. Prints `bench/bench.py` suite
// JSON lines, per scenario (S = <mechanism>. h<F>.<wi|join|nowi>; L = idle, or load under CPU
// load):
//   {"metric": "wake.S.{p50,p99,max}_us", ...}               (idle)
//   {"metric": "wake.S.load.{p50,p99,max}_us", ...}          (load)
//   {"metric": "xruns_per_10k.S.L", ...}                     (per 10k wakes)
//   {"metric": "wake.S[.load].{fallback,engine_fallback}_pct", ...} (spin only)
// prewake scenarios carry their L: S = prewake.h<F>.<wi>.l<L>, with
//   {"metric": "wake.S[.load].{early,hit,engine_fallback,spin}_pct", ...}
// (per answered request: woken before the pre-wake, caught by the spin, blocked
// after it; spin_pct = mean spin time per wake as a % of the engine's wake period),
//   {"metric": "wake.S[.load].fallback_pct", ...} (the host reply wait, spin's)
//   {"metric": "wake.S[.load].overslept_pct", ...} (% of answered requests that came
//     after predicted - L while the timed wait still held the thread)
//   {"metric": "wake.S[.load].pred_err_{p1,p99}_us", ...} (request time - predicted)
//   {"metric": "wake.S[.load].timer_late_lb_{p50,p99}_us", ...} (how long past
//     predicted - L the timed wait held the thread: exact when its timer ended it,
//     a lower bound when the request came first; so the percentiles are lower bounds)
// (the sample metrics only when there were samples; first 8192 per scenario),
// and, after every scenario, per (F, wi, idle|load) over the swept L:
//   {"metric": "wake.prewake.h<F>.<wi>[.load].p99_us", ...}     (the worst L's p99 in this run)
//   {"metric": "xruns_per_10k.prewake.h<F>.<wi>.<idle|load>", ...} (the worst L's)
// then one {"correctness": ..., "detail": ...} line, true only if every
// scenario was correct. The detail lists each scenario when there is one, and
// otherwise a summary plus every scenario that failed. fallback_pct: wakes
// whose reply wait (host side) outlasted the spin bound and blocked;
// engine_fallback_pct: the same for the engine's request waits (expected near
// 100%: requests are a period apart).
// Lateness (late replies, requests the engine skipped because a newer one
// arrived) only counts xruns. Correctness fails on protocol errors: a request
// neither answered nor skipped (lost), a duplicate or out-of-order reply, a
// failed wake, a work interval that failed to start or finish (or was not run
// for every answered request), an engine that does not exit cleanly, or (load
// scenarios) a load thread that did not run. Warmup
// wakes count for correctness but not for the timing statistics.
#include "common.h"
#include "load.h"

#include <bridge/wake.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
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
    long blocks = 5000; // host calls per scenario
    double seconds = 0; // if > 0: host time per scenario, instead of --blocks
    long min_timed = 0; // if > 0: at least this many wakes after warmup
    std::vector<long> frames{128};
    long rate = 48000;
    long budget_pct = 35;
    long warmup = 100; // wakes
    std::vector<wake::Mechanism> mechanisms{wake::Mechanism::os_sync};
    std::vector<uint32_t> work_interval{morns::bench::kWiOn}; // WorkInterval values
    long spin_us = static_cast<long>(wake::kDefaultSpinNs / 1000);
    std::vector<long> prewake_us{static_cast<long>(wake::kDefaultPrewakeLeadNs / 1000)}; // L
    long prewake_spin_us = static_cast<long>(wake::kDefaultPrewakeSpinNs / 1000);        // S
    std::vector<long> load_frames; // host blocks that also run under CPU load
    long stall_at = 0, stall_ms = 0, crash_at = 0;
};

// One (host block, work interval, mechanism) combination, with derived timing.
struct Scenario {
    long frames = 0;
    uint32_t wi = morns::bench::kWiOn; // WorkInterval
    bool load = false;                 // run with the CPU-load generator on
    wake::Mechanism mech = wake::Mechanism::os_sync;
    long lead_us = 0; // prewake: L
    long calls = 0;   // host calls
    long every = 1;   // the host wakes the engine on every `every`-th call
    long wakes = 0;   // calls that wake the engine
    long warmup = 0;  // wakes left out of the timing statistics
    uint32_t engine_blocks = 1;
    uint64_t period = 0, budget = 0; // host block period and reply budget, ticks
};

// Metric label for a WorkInterval setting.
const char* wi_label(uint32_t wi) {
    return wi == morns::bench::kWiOn ? "wi" : wi == morns::bench::kWiJoin ? "join" : "nowi";
}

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

// Split a comma-separated list.
std::vector<std::string> split(const std::string& list) {
    std::vector<std::string> out;
    for (size_t at = 0; at <= list.size();) {
        size_t comma = list.find(',', at);
        if (comma == std::string::npos)
            comma = list.size();
        out.push_back(list.substr(at, comma - at));
        at = comma + 1;
    }
    return out;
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
        else if (a == "--seconds") {
            char* end = nullptr;
            o.seconds = std::strtod(v, &end);
            if (!v[0] || *end || !(o.seconds > 0) || o.seconds > 3600) {
                std::fprintf(stderr, "bridge-host: bad value for --seconds: %s\n", v);
                std::exit(2);
            }
        } else if (a == "--frames" || a == "--host-block") {
            o.frames.clear();
            for (const std::string& f : split(v))
                o.frames.push_back(parse_long(f.c_str(), a.c_str()));
        } else if (a == "--load-host-block") {
            o.load_frames.clear();
            for (const std::string& f : split(v))
                o.load_frames.push_back(parse_long(f.c_str(), a.c_str()));
        } else if (a == "--rate")
            o.rate = parse_long(v, "--rate");
        else if (a == "--budget-pct")
            o.budget_pct = parse_long(v, "--budget-pct");
        else if (a == "--min-timed")
            o.min_timed = parse_long(v, "--min-timed");
        else if (a == "--warmup")
            o.warmup = parse_long(v, "--warmup");
        else if (a == "--stall-at")
            o.stall_at = parse_long(v, "--stall-at");
        else if (a == "--crash-at")
            o.crash_at = parse_long(v, "--crash-at");
        else if (a == "--stall-ms")
            o.stall_ms = parse_long(v, "--stall-ms");
        else if (a == "--spin-us")
            o.spin_us = parse_long(v, "--spin-us");
        else if (a == "--prewake-spin-us")
            o.prewake_spin_us = parse_long(v, "--prewake-spin-us");
        else if (a == "--prewake-us") {
            o.prewake_us.clear();
            for (const std::string& l : split(v))
                o.prewake_us.push_back(parse_long(l.c_str(), a.c_str()));
        } else if (a == "--work-interval") {
            o.work_interval.clear();
            for (const std::string& w : split(v)) {
                if (w != "on" && w != "off" && w != "join") {
                    std::fprintf(
                        stderr,
                        "bridge-host: --work-interval takes on, join, off or a list of them, "
                        "not '%s'\n",
                        w.c_str());
                    std::exit(2);
                }
                o.work_interval.push_back(w == "on"     ? morns::bench::kWiOn
                                          : w == "join" ? morns::bench::kWiJoin
                                                        : morns::bench::kWiOff);
            }
        } else if (a == "--mechanism") {
            o.mechanisms.clear();
            for (const std::string& name : split(v)) {
                wake::Mechanism m{};
                if (!wake::parse_mechanism(name.c_str(), &m)) {
                    std::fprintf(stderr,
                                 "bridge-host: unknown mechanism '%s' (have: os_sync, mach_sem, "
                                 "spin, prewake)\n",
                                 name.c_str());
                    std::exit(2);
                }
                o.mechanisms.push_back(m);
            }
        } else {
            std::fprintf(stderr, "bridge-host: unknown argument %s\n", a.c_str());
            std::exit(2);
        }
    }
    // Caps keep warmup + min_timed (and their product with the wake spacing)
    // far from overflow; the scenario's host calls are range-checked after.
    if (o.blocks > UINT32_MAX - 2 || o.min_timed > UINT32_MAX || o.warmup > UINT32_MAX ||
        o.budget_pct > 100) {
        std::fprintf(stderr, "bridge-host: --blocks, --min-timed or --budget-pct out of range\n");
        std::exit(2);
    }
    for (long lf : o.load_frames)
        if (std::find(o.frames.begin(), o.frames.end(), lf) == o.frames.end()) {
            std::fprintf(
                stderr, "bridge-host: --load-host-block %ld is not one of the --host-block sizes\n",
                lf);
            std::exit(2);
        }
    return o;
}

// Every scenario: host block outermost, then mechanism, then work interval
// (its order alternating per pair), each idle run followed by its load run
// when the host block is in --load-host-block. Exits on a bad one.
std::vector<Scenario> scenarios(const Options& o) {
    std::vector<Scenario> out;
    size_t pairs = 0;
    for (long frames : o.frames) {
        Scenario s;
        s.frames = frames;
        // The 64-frame engine block must tile the host block, or the host block it.
        const long eb = morns::bench::kEngineBlock;
        const bool tiles = frames < eb
                               ? eb % frames == 0
                               : frames % eb == 0 && frames / eb <= morns::bench::kMaxEngineBlocks;
        if (!tiles) {
            std::fprintf(stderr,
                         "bridge-host: host block %ld: must divide 64 or be a multiple of 64 up "
                         "to %ld\n",
                         frames, eb * morns::bench::kMaxEngineBlocks);
            std::exit(2);
        }
        s.every = frames < eb ? eb / frames : 1;
        s.engine_blocks = static_cast<uint32_t>(frames < eb ? 1 : frames / eb);
        s.calls = o.seconds > 0 ? std::llround(o.seconds * static_cast<double>(o.rate)) / frames
                                : o.blocks;
        s.wakes = (s.calls + s.every - 1) / s.every;
        if (o.min_timed > 0 && s.wakes < o.warmup + o.min_timed) {
            s.wakes = o.warmup + o.min_timed;
            s.calls = s.wakes * s.every;
        }
        if (s.calls <= 0 || s.calls > UINT32_MAX - 2) {
            std::fprintf(stderr, "bridge-host: host block %ld: host calls out of range\n", frames);
            std::exit(2);
        }
        s.warmup = o.warmup < s.wakes ? o.warmup : 0;
        const uint64_t period_ns = static_cast<uint64_t>(frames) * 1'000'000'000ull / o.rate;
        s.period = wake::ns_to_ticks(period_ns);
        s.budget = wake::ns_to_ticks(period_ns * o.budget_pct / 100);
        if (s.period == 0 || s.budget == 0 || s.period * s.every > UINT32_MAX) {
            // thread_time_constraint_policy takes 32-bit tick counts.
            std::fprintf(stderr,
                         "bridge-host: block period out of range for a time-constraint thread\n");
            std::exit(2);
        }
        // The spin must stay far below the reply budget, or a spinning waiter
        // eats the block (and delays a notifier sharing its core).
        if (static_cast<uint64_t>(o.spin_us) * 1000 > period_ns / 4) {
            std::fprintf(stderr,
                         "bridge-host: --spin-us %ld is more than a quarter of the %llu us block\n",
                         o.spin_us, static_cast<unsigned long long>(period_ns / 1000));
            std::exit(2);
        }
        // prewake: L and S each within a quarter of the engine's wake period.
        const uint64_t engine_period_ns = period_ns * static_cast<uint64_t>(s.every);
        const bool any_prewake = std::find(o.mechanisms.begin(), o.mechanisms.end(),
                                           wake::Mechanism::prewake) != o.mechanisms.end();
        if (any_prewake) {
            long longest = o.prewake_spin_us;
            for (long l : o.prewake_us)
                longest = std::max(longest, l);
            if (static_cast<uint64_t>(longest) * 1000 > engine_period_ns / 4) {
                std::fprintf(stderr,
                             "bridge-host: --prewake-us/--prewake-spin-us %ld is more than a "
                             "quarter of the %llu us engine wake period\n",
                             longest, static_cast<unsigned long long>(engine_period_ns / 1000));
                std::exit(2);
            }
        }
        const bool with_load =
            std::find(o.load_frames.begin(), o.load_frames.end(), frames) != o.load_frames.end();
        for (wake::Mechanism m : o.mechanisms) {
            const std::vector<long> no_lead{0};
            for (long lead : m == wake::Mechanism::prewake ? o.prewake_us : no_lead) {
                const size_t nw = o.work_interval.size();
                const bool reverse = pairs++ % 2 == 1; // alternate which setting runs first
                for (size_t k = 0; k < nw; ++k) {
                    s.wi = o.work_interval[reverse ? nw - 1 - k : k];
                    s.mech = m;
                    s.lead_us = lead;
                    s.load = false;
                    out.push_back(s);
                    if (with_load) {
                        s.load = true;
                        out.push_back(s);
                    }
                }
            }
        }
    }
    return out;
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

// Nearest-rank percentile of sorted values (not empty).
double sample_percentile(const std::vector<double>& sorted, double q) {
    size_t rank = static_cast<size_t>(q * static_cast<double>(sorted.size()) + 0.999999);
    rank = std::clamp<size_t>(rank, 1, sorted.size());
    return sorted[rank - 1];
}

// Totals over the scenarios, for the correctness summary.
struct Totals {
    long scenarios = 0, correct = 0, wakes = 0, late = 0, skipped = 0;
};

// One scenario's p99 and xrun rate, for the prewake best/worst-of-L lines.
struct Outcome {
    double p99_us = 0, xruns_per_10k = 0;
};

// One scenario's run: prints its metric lines, returns whether it was correct
// and puts its correctness detail in `line`.
bool run_one(const Options& o, const Scenario& sc, std::string& line_out, Totals& totals,
             Outcome& outcome) {
    const wake::Mechanism mech = sc.mech;
    const uint64_t period = sc.period;
    const uint64_t budget = sc.budget;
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
    r->host_frames = static_cast<uint32_t>(sc.frames);
    r->period_ticks = period * static_cast<uint64_t>(sc.every); // the engine's wake period
    r->engine_blocks = sc.engine_blocks;
    r->work_interval = sc.wi;
    r->budget_ticks = budget;
    r->stall_at = static_cast<uint32_t>(o.stall_at);
    r->stall_ms = static_cast<uint32_t>(o.stall_ms);
    r->crash_at = static_cast<uint32_t>(o.crash_at);
    r->mechanism = static_cast<uint32_t>(mech);
    r->spin_ticks = wake::ns_to_ticks(static_cast<uint64_t>(o.spin_us) * 1000);
    r->lead_ticks = wake::ns_to_ticks(static_cast<uint64_t>(sc.lead_us) * 1000);
    r->prewake_spin_ticks = wake::ns_to_ticks(static_cast<uint64_t>(o.prewake_spin_us) * 1000);
    wake::Channel req{mech, &r->request, 0, r->spin_ticks};
    wake::Channel rep{mech, &r->reply, 0, r->spin_ticks};
    if (mech == wake::Mechanism::mach_sem) {
        if (wake::create_semaphore(&req.sem) != 0 || wake::create_semaphore(&rep.sem) != 0) {
            shm_unlink(name);
            die("semaphore_create failed");
        }
    }

    // Spawn the engine; for mach_sem, hand it send rights to both semaphores.
    std::string exe = engine_path();
    char* child_argv[] = {exe.data(), name, nullptr};
    pid_t child = 0;
    if (mech == wake::Mechanism::mach_sem) {
        semaphore_t sems[2] = {req.sem, rep.sem};
        if (wake::handoff_semaphores_begin(sems, 2) != 0) {
            shm_unlink(name);
            die("mach_ports_register failed");
        }
    }
    const int spawn_rc = posix_spawn(&child, exe.c_str(), nullptr, nullptr, child_argv, environ);
    if (mech == wake::Mechanism::mach_sem)
        wake::handoff_semaphores_end();
    if (spawn_rc != 0) {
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

    std::vector<uint64_t> rtt(static_cast<size_t>(sc.wakes));
    long late = 0, duplicate = 0, wake_errors = 0, fallbacks = 0;
    // The load threads start from this (still default-priority) thread, so
    // they do not inherit its time-constraint policy.
    morns::bench::CpuLoad load;
    bool load_ok = true;
    if (sc.load && !load.start())
        load_ok = false;
    if (!morns::bench::make_time_constraint(period, budget))
        die("thread_policy_set failed (time-constraint)");

    // The host audio thread: from here to the end of the loop nothing allocates.
    uint32_t seen = 0;                                    // last reply value observed
    const uint64_t slice = wake::ns_to_ticks(10'000'000); // engine liveness check, once late
    int status = 0;
    bool reaped = false; // the engine exited (crashed) during the run
    long done = 0;       // wakes issued
    uint64_t next = mach_absolute_time() + period;
    for (long c = 0; c < sc.calls && !reaped; ++c) {
        mach_wait_until(next);
        next += period;
        if (c % sc.every != 0) {
            // This call plays engine output rendered on an earlier wake.
            if (next < mach_absolute_time())
                next = mach_absolute_time() + period;
            continue;
        }
        const long b = done++; // this wake's index
        const uint32_t seq = static_cast<uint32_t>(b + 1);
        const uint64_t t0 = mach_absolute_time();
        const uint64_t deadline = t0 + budget;
        r->request_time.store(t0, std::memory_order_relaxed); // published by the word's release
        r->request.word.store(seq, std::memory_order_release);
        if (wake::notify(req) != 0)
            ++wake_errors;
        bool block_fell_back = false;
        // Wait for the reply: within the budget it is on time; past it, an xrun,
        // but keep waiting (bounded) so the true round trip is recorded.
        bool answered = false;
        for (;;) {
            uint32_t got = r->reply.word.load(std::memory_order_acquire);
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
            bool fell_back = false;
            wake::WaitResult w = wake::wait_until(rep, got, until, &fell_back);
            block_fell_back = block_fell_back || fell_back;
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
        if (block_fell_back && b >= sc.warmup)
            ++fallbacks; // timed blocks only, like the latency statistics
        if (!answered || t1 - t0 > budget)
            ++late;    // given up after 1 s: the engine may still answer or skip it
        if (next < t1) // fell behind (e.g. a stalled host): resync, don't burst
            next = t1 + period;
    }
    if (sc.load)
        load_ok = load.stop() && load_ok;

    const bool crashed = reaped; // the engine exited before we asked it to
    bool hung = false;
    if (!crashed) {
        // Let the final reply land, then stop the engine.
        const uint32_t last_seq = static_cast<uint32_t>(sc.wakes);
        const uint64_t drain = mach_absolute_time() + wake::ns_to_ticks(200'000'000);
        for (uint32_t cur = r->reply.word.load(); cur != last_seq; cur = r->reply.word.load())
            if (wake::wait_until(rep, cur, drain) != wake::WaitResult::changed)
                break;
        r->stop.store(1, std::memory_order_release);
        // A distinct value, so the engine's wait returns now and sees `stop`.
        r->request.word.store(last_seq + 1, std::memory_order_release);
        wake::notify(req);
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
    const long lost = sc.wakes - std::min<long>(accounted, sc.wakes);
    if (accounted > sc.wakes)
        duplicate += accounted - sc.wakes;
    const bool engine_ok = !crashed && !hung && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    const long all_wake_errors = wake_errors + r->wake_errors.load();
    // With the work interval on, every answered request ran inside one.
    const long intervals = r->intervals.load();
    const long interval_errors = r->interval_errors.load();
    const bool joined = r->joined.load() != 0;
    const bool wi_ok = sc.wi == morns::bench::kWiOff ? !joined && intervals == 0
                       : sc.wi == morns::bench::kWiJoin
                           ? joined && intervals == 0 && interval_errors == 0
                           : joined && interval_errors == 0 && intervals == answered;
    const bool correct =
        lost == 0 && duplicate == 0 && engine_ok && all_wake_errors == 0 && wi_ok && load_ok;

    // Timing over the blocks actually issued, past warmup (all of them if a
    // crash came first; a 0 placeholder if none were).
    const long from = done > sc.warmup ? sc.warmup : 0;
    std::vector<uint64_t> sorted(rtt.begin() + from, rtt.begin() + done);
    if (sorted.empty())
        sorted.push_back(0);
    std::sort(sorted.begin(), sorted.end());
    char base[64], scen[80];
    char lead[24] = "";
    if (mech == wake::Mechanism::prewake)
        std::snprintf(lead, sizeof lead, ".l%ld", sc.lead_us);
    std::snprintf(base, sizeof base, "%s.h%ld.%s%s", wake::mechanism_name(mech), sc.frames,
                  wi_label(sc.wi), lead);
    std::snprintf(scen, sizeof scen, "wake.%s%s", base, sc.load ? ".load" : "");
    std::printf("{\"metric\": \"%s.p50_us\", \"value\": %.3f}\n", scen,
                percentile_us(sorted, 0.50));
    outcome.p99_us = percentile_us(sorted, 0.99);
    outcome.xruns_per_10k = 10000.0 * static_cast<double>(late) / static_cast<double>(sc.wakes);
    std::printf("{\"metric\": \"%s.p99_us\", \"value\": %.3f}\n", scen, outcome.p99_us);
    std::printf("{\"metric\": \"%s.max_us\", \"value\": %.3f}\n", scen, percentile_us(sorted, 1.0));
    std::printf("{\"metric\": \"xruns_per_10k.%s.%s\", \"value\": %.3f}\n", base,
                sc.load ? "load" : "idle", outcome.xruns_per_10k);
    if (mech == wake::Mechanism::spin) {
        const long engine_fallbacks = r->fallbacks.load();
        std::printf("{\"metric\": \"%s.fallback_pct\", \"value\": %.3f}\n", scen,
                    done > from
                        ? 100.0 * static_cast<double>(fallbacks) / static_cast<double>(done - from)
                        : 0.0);
        std::printf("{\"metric\": \"%s.engine_fallback_pct\", \"value\": %.3f}\n", scen,
                    answered > 0 ? 100.0 * static_cast<double>(engine_fallbacks) /
                                       static_cast<double>(answered)
                                 : 0.0);
    }
    if (mech == wake::Mechanism::prewake) {
        // Per answered request; the engine's counts include warmup.
        const double n = answered > 0 ? static_cast<double>(answered) : 1.0;
        const double spin_ns = static_cast<double>(wake::ticks_to_ns(r->prewake_spin_sum.load()));
        const double engine_period_ns =
            static_cast<double>(wake::ticks_to_ns(period * static_cast<uint64_t>(sc.every)));
        std::printf("{\"metric\": \"%s.early_pct\", \"value\": %.3f}\n", scen,
                    100.0 * r->prewake_early.load() / n);
        std::printf("{\"metric\": \"%s.hit_pct\", \"value\": %.3f}\n", scen,
                    100.0 * r->prewake_hits.load() / n);
        std::printf("{\"metric\": \"%s.engine_fallback_pct\", \"value\": %.3f}\n", scen,
                    100.0 * r->fallbacks.load() / n);
        std::printf("{\"metric\": \"%s.spin_pct\", \"value\": %.3f}\n", scen,
                    100.0 * spin_ns / n / engine_period_ns);
        // The host's reply wait is spin's: how often it outlasted the spin.
        std::printf("{\"metric\": \"%s.fallback_pct\", \"value\": %.3f}\n", scen,
                    done > from
                        ? 100.0 * static_cast<double>(fallbacks) / static_cast<double>(done - from)
                        : 0.0);
        // The cause metrics (ticket #130 review): prediction error and how
        // long the timed wait held the thread past predicted - L.
        std::printf("{\"metric\": \"%s.overslept_pct\", \"value\": %.3f}\n", scen,
                    100.0 * r->prewake_overslept.load() / n);
        const uint32_t np = std::min(r->pred_err_n.load(), morns::bench::kMaxPrewakeSamples);
        if (np > 0) {
            std::vector<double> e(np);
            for (uint32_t i = 0; i < np; ++i) {
                const int64_t t = r->pred_err[i];
                const double us =
                    static_cast<double>(wake::ticks_to_ns(static_cast<uint64_t>(t < 0 ? -t : t))) /
                    1000.0;
                e[i] = t < 0 ? -us : us;
            }
            std::sort(e.begin(), e.end());
            std::printf("{\"metric\": \"%s.pred_err_p1_us\", \"value\": %.3f}\n", scen,
                        sample_percentile(e, 0.01));
            std::printf("{\"metric\": \"%s.pred_err_p99_us\", \"value\": %.3f}\n", scen,
                        sample_percentile(e, 0.99));
        }
        const uint32_t nl = std::min(r->late_lb_n.load(), morns::bench::kMaxPrewakeSamples);
        if (nl > 0) {
            std::vector<double> l(nl);
            for (uint32_t i = 0; i < nl; ++i)
                l[i] = static_cast<double>(wake::ticks_to_ns(r->late_lb[i])) / 1000.0;
            std::sort(l.begin(), l.end());
            std::printf("{\"metric\": \"%s.timer_late_lb_p50_us\", \"value\": %.3f}\n", scen,
                        sample_percentile(l, 0.50));
            std::printf("{\"metric\": \"%s.timer_late_lb_p99_us\", \"value\": %.3f}\n", scen,
                        sample_percentile(l, 0.99));
        }
    }
    char wi_desc[64];
    if (sc.wi == morns::bench::kWiOff)
        std::snprintf(wi_desc, sizeof wi_desc, "off");
    else if (sc.wi == morns::bench::kWiJoin)
        std::snprintf(wi_desc, sizeof wi_desc, "%s, %ld started", joined ? "joined" : "NOT joined",
                      intervals + interval_errors);
    else if (interval_errors == 0)
        std::snprintf(wi_desc, sizeof wi_desc, "%ld/%ld", intervals, answered);
    else
        std::snprintf(wi_desc, sizeof wi_desc, "%ld/%ld (%ld errors)", intervals, answered,
                      interval_errors);
    char load_desc[64] = "";
    if (sc.load)
        std::snprintf(load_desc, sizeof load_desc, ", load %d busy + 1 memory thread%s",
                      load.busy_threads(), load_ok ? "" : " (failed)");
    char line[384];
    std::snprintf(line, sizeof line,
                  "%s: %ld host calls, %ld wakes, %ld lost, %ld duplicate, %ld late (xrun), "
                  "%ld skipped, %ld wake errors, work interval %s, engine %s%s",
                  scen, sc.calls, sc.wakes, lost, duplicate, late, skipped, all_wake_errors,
                  wi_desc, engine_desc, load_desc);
    line_out = line;
    ++totals.scenarios;
    totals.correct += correct ? 1 : 0;
    totals.wakes += sc.wakes;
    totals.late += late;
    totals.skipped += skipped;
    munmap(mem, morns::bench::kRegionBytes);
    wake::destroy_semaphore(req.sem);
    wake::destroy_semaphore(rep.sem);
    std::fflush(stdout);
    return correct;
}

} // namespace

int main(int argc, char** argv) {
    Options o = parse(argc, argv);
    const std::vector<Scenario> all = scenarios(o);
    bool correct = true;
    std::string failures, only;
    Totals totals;
    // Rotate the order by the bench run index (bench.py sets BENCH_RUN), so no
    // scenario always runs first (cold) or last (warm) across the runs.
    const char* run_env = std::getenv("BENCH_RUN");
    const size_t n = all.size();
    const size_t run = run_env ? static_cast<size_t>(std::strtoul(run_env, nullptr, 10)) : 0;
    const size_t shift = (run * n / 7) % n; // bench.py's 7 runs start spread over the list
    std::vector<Outcome> outcomes(n);
    for (size_t i = 0; i < n; ++i) {
        std::string line;
        const size_t k = (i + shift) % n;
        const bool ok = run_one(o, all[k], line, totals, outcomes[k]);
        correct = ok && correct;
        only = line;
        if (!ok)
            failures += (failures.empty() ? "" : "; ") + line;
    }
    // prewake over the swept L, per (host block, work interval, idle|load): the
    // worst L's p99 and xruns (ticket #130's target keys; conservative: the
    // target holds only if every L meets it in that run).
    for (size_t i = 0; i < n; ++i) {
        const Scenario& a = all[i];
        if (a.mech != wake::Mechanism::prewake || a.lead_us != o.prewake_us.front())
            continue;
        Outcome agg = outcomes[i];
        for (size_t j = 0; j < n; ++j) {
            const Scenario& b = all[j];
            if (b.mech == a.mech && b.frames == a.frames && b.wi == a.wi && b.load == a.load) {
                agg.p99_us = std::max(agg.p99_us, outcomes[j].p99_us);
                agg.xruns_per_10k = std::max(agg.xruns_per_10k, outcomes[j].xruns_per_10k);
            }
        }
        std::printf("{\"metric\": \"wake.prewake.h%ld.%s%s.p99_us\", \"value\": %.3f}\n", a.frames,
                    wi_label(a.wi), a.load ? ".load" : "", agg.p99_us);
        std::printf("{\"metric\": \"xruns_per_10k.prewake.h%ld.%s.%s\", \"value\": %.3f}\n",
                    a.frames, wi_label(a.wi), a.load ? "load" : "idle", agg.xruns_per_10k);
    }
    std::string detail = only;
    if (n > 1) {
        char sum[200];
        std::snprintf(sum, sizeof sum,
                      "%ld of %ld scenarios correct; %ld wakes, %ld late (xrun), %ld skipped",
                      totals.correct, totals.scenarios, totals.wakes, totals.late, totals.skipped);
        detail = sum;
        if (std::any_of(all.begin(), all.end(), [](const Scenario& s) { return s.load; })) {
            std::snprintf(sum, sizeof sum, "; load: %d busy threads + 1 memory thread",
                          morns::bench::CpuLoad::performance_cores());
            detail += sum;
        }
        if (!failures.empty())
            detail += "; failed: " + failures;
    }
    std::printf("{\"correctness\": %s, \"detail\": \"%s\"}\n", correct ? "true" : "false",
                detail.c_str());
    return 0;
}
