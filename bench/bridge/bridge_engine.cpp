// bridge-engine: the engine side of the bridge wake bench (tickets #71-#74).
// Usage: bridge-engine <shm-name>   (spawned by bridge-host)
// Maps the host's shm region, becomes a time-constraint thread, then for each
// new request runs the region's engine_blocks 64-frame stub blocks and replies
// with the request's sequence, waiting and waking with the region's mechanism
// (for mach_sem, the semaphores the host handed over at spawn). Exits when the
// host sets `stop` or goes away.
// prewake (option E, ticket #130): the request wait is wake::wait_prewake with
// the prediction "last request time + wake period", so the thread wakes L
// before it, spins for at most S, then blocks again; per answered request the
// region counts which phase saw it and the total spin time.
// Work interval (DESIGN §5.2, tickets #73, #74, ADR 0028): unless the region
// says kWiOff, the thread creates its own (AudioWorkIntervalCreate; CLAP gives
// no host workgroup to join) and joins it. With kWiOn it also brackets each
// answered request with os_workgroup_interval_start(request_time,
// request_time + budget) and os_workgroup_interval_finish after the reply's
// wake; with kWiJoin (ADR 0028) it never starts or finishes it.
// What start/finish costs (PR #89 review, isolated instrumented h128 runs;
// join-only numbers are in docs/research/bridge-wake.md). With the
// start/finish cadence CLPC moves the thread to a faster core or clock (the
// stub work drops from 5.4 to 0.8 us), but its wake-from-idle latency
// doubles (mach_sem request-to-woken p50 12.9 -> 24.3 us, p99 27 -> 57 us),
// and interval_start adds 5.7 us on the measured path. Tight deadlines (20,
// 50 us) and starting the interval off the measured path do not recover it
// (mach_sem p50 stays about 46 us).
#include "common.h"

#include <bridge/wake.h>

#include <AudioToolbox/AudioWorkInterval.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <os/workgroup.h>
#include <sys/mman.h>
#include <unistd.h>

using morns::bench::Region;
namespace wake = morns::bridge;

namespace {

// The wake's 64-frame stub blocks: a cheap sine so the engine does a little real work.
void run_stub_blocks(Region* r, uint32_t blocks, float& phase) {
    for (uint32_t b = 0; b < blocks; ++b) {
        for (int i = 0; i < morns::bench::kEngineBlock; ++i) {
            float s = 0.1f * std::sin(phase);
            phase += 0.0575f; // ~440 Hz at 48 kHz
            if (phase > 6.2831853f)
                phase -= 6.2831853f;
            r->out[0][b * morns::bench::kEngineBlock + i] = s;
            r->out[1][b * morns::bench::kEngineBlock + i] = s;
        }
    }
}

// prewake cause samples (common.h): fixed arrays in the region, first N kept.
void record_pred_err(Region* r, int64_t ticks) {
    const uint32_t i = r->pred_err_n.load(std::memory_order_relaxed);
    if (i < morns::bench::kMaxPrewakeSamples) {
        r->pred_err[i] = ticks;
        r->pred_err_n.store(i + 1, std::memory_order_relaxed);
    }
}

void record_late(Region* r, uint64_t ticks) {
    const uint32_t i = r->late_lb_n.load(std::memory_order_relaxed);
    if (i < morns::bench::kMaxPrewakeSamples) {
        r->late_lb[i] = ticks;
        r->late_lb_n.store(i + 1, std::memory_order_relaxed);
    }
}

void fail(Region* r, const char* msg) {
    r->state.store(morns::bench::kFailed, std::memory_order_release);
    wake::wake_one(&r->state);
    std::fprintf(stderr, "bridge-engine: %s\n", msg);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: bridge-engine <shm-name>\n");
        return 2;
    }
    int fd = shm_open(argv[1], O_RDWR, 0);
    if (fd < 0) {
        std::perror("bridge-engine: shm_open");
        return 1;
    }
    void* p = mmap(nullptr, morns::bench::kRegionBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        std::perror("bridge-engine: mmap");
        return 1;
    }
    auto* r = static_cast<Region*>(p);
    if (r->magic != morns::bench::kMagic) {
        std::fprintf(stderr, "bridge-engine: bad region magic\n");
        return 1;
    }
    const auto mech = static_cast<wake::Mechanism>(r->mechanism);
    const bool prewake = mech == wake::Mechanism::prewake;
    wake::Channel req{mech, &r->request, 0, prewake ? r->prewake_spin_ticks : r->spin_ticks};
    req.lead_ticks = r->lead_ticks;
    wake::Channel rep{mech, &r->reply, 0, r->spin_ticks};
    if (mech == wake::Mechanism::mach_sem) {
        semaphore_t sems[2] = {0, 0};
        if (wake::adopt_semaphores(sems, 2) != 0) {
            fail(r, "no semaphores from the host");
            return 1;
        }
        req.sem = sems[0];
        rep.sem = sems[1];
    }
    // Fault in the output pages now, not on the first RT block.
    std::memset(r->out, 0, sizeof r->out);
    // The engine's RT thread: about 0.5 ms of computation per host period.
    uint64_t comp = wake::ns_to_ticks(500'000);
    if (comp >= r->period_ticks)
        comp = r->period_ticks / 2;
    if (!morns::bench::make_time_constraint(r->period_ticks, comp)) {
        fail(r, "thread_policy_set failed");
        return 1;
    }
    const uint32_t engine_blocks = r->engine_blocks;
    if (engine_blocks == 0 || engine_blocks > morns::bench::kMaxEngineBlocks) {
        fail(r, "engine_blocks out of range");
        return 1;
    }
    // The engine's own work interval, joined by this (time-constraint) thread.
    os_workgroup_interval_t wi = nullptr;
    os_workgroup_join_token_s join_token{};
    const bool per_wake = r->work_interval == morns::bench::kWiOn;
    if (r->work_interval != morns::bench::kWiOff) {
        wi = AudioWorkIntervalCreate("morns.bridge-engine", OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
        if (wi == nullptr) {
            fail(r, "AudioWorkIntervalCreate failed");
            return 1;
        }
        if (os_workgroup_join(wi, &join_token) != 0) {
            fail(r, "os_workgroup_join failed");
            return 1;
        }
        r->joined.store(1, std::memory_order_relaxed);
    }
    const uint64_t budget = r->budget_ticks;
    r->state.store(morns::bench::kReady, std::memory_order_release);
    wake::wake_one(&r->state);

    uint32_t last = r->request.word.load(std::memory_order_acquire);
    float phase = 0.0f;
    pid_t parent = getppid();
    uint64_t predicted = 0; // prewake: when the next request should come (0: unknown)
    while (r->stop.load(std::memory_order_acquire) == 0) {
        // Bounded wait so a vanished host is noticed within 20 ms.
        bool fell_back = false;
        int err = 0;
        const uint64_t until = mach_absolute_time() + wake::ns_to_ticks(20'000'000);
        wake::WaitResult w;
        wake::PrewakeStats pst;
        uint64_t used_prediction = 0, wake_at = 0;
        bool slept = false; // the timed wait slept toward the pre-wake
        if (prewake) {
            used_prediction = predicted;
            wake_at = predicted > req.lead_ticks ? predicted - req.lead_ticks : 0;
            slept = predicted != 0 && mach_absolute_time() < wake_at;
            w = wake::wait_prewake(req, last, predicted, until, &pst, &err);
            r->prewake_spin_sum.fetch_add(pst.spin_ticks, std::memory_order_relaxed);
            if (slept && pst.spin_start != 0) // the timer ended the timed wait: exact
                record_late(r, pst.spin_start - wake_at);
            fell_back = pst.fell_back;
            predicted = 0; // a timed-out wait does not predict the next one
        } else {
            w = wake::wait_until(req, last, until, &fell_back, &err);
        }
        if (w == wake::WaitResult::error) {
            // err is errno (os_sync, spin) or a kern_return_t (mach_sem): no perror.
            std::fprintf(stderr, "bridge-engine: %s wait error %d\n", wake::mechanism_name(mech),
                         err);
            return 1;
        }
        if (w == wake::WaitResult::timed_out) {
            if (getppid() != parent)
                return 1; // host died
            continue;
        }
        if (r->stop.load(std::memory_order_acquire) != 0)
            break; // the host bumps request after setting stop
        uint32_t seq = r->request.word.load(std::memory_order_acquire);
        if (seq == last)
            continue;
        if (fell_back)
            r->fallbacks.fetch_add(1, std::memory_order_relaxed);
        if (prewake) {
            if (pst.early)
                r->prewake_early.fetch_add(1, std::memory_order_relaxed);
            if (pst.hit)
                r->prewake_hits.fetch_add(1, std::memory_order_relaxed);
            const uint64_t req_time = r->request_time.load(std::memory_order_relaxed);
            if (used_prediction != 0)
                record_pred_err(r, static_cast<int64_t>(req_time - used_prediction));
            if (slept && pst.early && req_time >= wake_at) {
                // The request came after the pre-wake was due, and the timed
                // wait still held the thread: a lower bound on its lateness.
                r->prewake_overslept.fetch_add(1, std::memory_order_relaxed);
                record_late(r, req_time - wake_at);
            }
            predicted = req_time + r->period_ticks;
        }
        if (seq - last > 1) // superseded while we were late: an xrun, not a protocol error
            r->skipped.fetch_add(seq - last - 1, std::memory_order_relaxed);
        // The interval runs from the host's request to its reply deadline
        // (a stall below counts as work inside it).
        bool in_interval = false;
        if (per_wake) {
            const uint64_t start = r->request_time.load(std::memory_order_relaxed);
            if (os_workgroup_interval_start(wi, start, start + budget, nullptr) == 0)
                in_interval = true;
            else
                r->interval_errors.fetch_add(1, std::memory_order_relaxed);
        }
        if (seq == r->crash_at) // test hook (bridge-host --crash-at)
            _exit(3);
        if (seq == r->stall_at) // test hook (bridge-host --stall-at/--stall-ms)
            mach_wait_until(mach_absolute_time() + wake::ns_to_ticks(r->stall_ms * 1'000'000ull));
        run_stub_blocks(r, engine_blocks, phase);
        r->answered.fetch_add(1, std::memory_order_relaxed);
        r->reply.word.store(seq, std::memory_order_release);
        if (wake::notify(rep) != 0)
            r->wake_errors.fetch_add(1, std::memory_order_relaxed);
        if (in_interval) {
            if (os_workgroup_interval_finish(wi, nullptr) == 0)
                r->intervals.fetch_add(1, std::memory_order_relaxed);
            else
                r->interval_errors.fetch_add(1, std::memory_order_relaxed);
        }
        last = seq;
    }
    if (wi != nullptr) {
        os_workgroup_leave(wi, &join_token);
        os_release(wi);
    }
    munmap(p, morns::bench::kRegionBytes);
    return 0;
}
