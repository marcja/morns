// bridge-engine: the engine side of the bridge wake bench (tickets #71, #72).
// Usage: bridge-engine <shm-name>   (spawned by bridge-host)
// Maps the host's shm region, becomes a time-constraint thread, then for each
// new request runs two 64-frame stub blocks and replies with the request's
// sequence, waiting and waking with the region's mechanism (for mach_sem, the
// semaphores the host handed over at spawn). Exits when the host sets `stop`
// or goes away.
#include "common.h"

#include <bridge/wake.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <sys/mman.h>
#include <unistd.h>

using morns::bench::Region;
namespace wake = morns::bridge;

namespace {

// Two 64-frame stub blocks: a cheap sine so the engine does a little real work.
void run_stub_blocks(Region* r, float& phase) {
    for (int b = 0; b < 2; ++b) {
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
    wake::Channel req{mech, &r->request, 0, r->spin_ticks};
    wake::Channel rep{mech, &r->reply, 0, r->spin_ticks};
    if (mech == wake::Mechanism::mach_sem) {
        semaphore_t sems[2] = {0, 0};
        if (wake::adopt_semaphores(sems, 2) != 0) {
            r->state.store(morns::bench::kFailed, std::memory_order_release);
            wake::wake_one(&r->state);
            std::fprintf(stderr, "bridge-engine: no semaphores from the host\n");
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
        r->state.store(morns::bench::kFailed, std::memory_order_release);
        wake::wake_one(&r->state);
        std::fprintf(stderr, "bridge-engine: thread_policy_set failed\n");
        return 1;
    }
    r->state.store(morns::bench::kReady, std::memory_order_release);
    wake::wake_one(&r->state);

    uint32_t last = r->request.word.load(std::memory_order_acquire);
    float phase = 0.0f;
    pid_t parent = getppid();
    while (r->stop.load(std::memory_order_acquire) == 0) {
        // Bounded wait so a vanished host is noticed within 20 ms.
        bool fell_back = false;
        int err = 0;
        wake::WaitResult w = wake::wait_until(
            req, last, mach_absolute_time() + wake::ns_to_ticks(20'000'000), &fell_back, &err);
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
        if (seq - last > 1) // superseded while we were late: an xrun, not a protocol error
            r->skipped.fetch_add(seq - last - 1, std::memory_order_relaxed);
        if (seq == r->crash_at) // test hook (bridge-host --crash-at)
            _exit(3);
        if (seq == r->stall_at) // test hook (bridge-host --stall-at/--stall-ms)
            mach_wait_until(mach_absolute_time() + wake::ns_to_ticks(r->stall_ms * 1'000'000ull));
        run_stub_blocks(r, phase);
        r->answered.fetch_add(1, std::memory_order_relaxed);
        r->reply.word.store(seq, std::memory_order_release);
        if (wake::notify(rep) != 0)
            r->wake_errors.fetch_add(1, std::memory_order_relaxed);
        last = seq;
    }
    munmap(p, morns::bench::kRegionBytes);
    return 0;
}
