// Function tests for engine/bridge/wake.h (ticket #71): a wake reaches another
// process through POSIX shared memory, and a timed wait returns after its
// budget when nobody wakes it. Limits are generous so the test is stable on a
// shared CI runner; timing targets live only in `just bench bridge`.
#include <bridge/wake.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <new>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using morns::bridge::WaitResult;

struct Shared {
    alignas(128) std::atomic<uint32_t> ping{0};
    alignas(128) std::atomic<uint32_t> pong{0};
};

// A fresh POSIX shm region holding one Shared, unlinked right after mapping.
Shared* map_shared() {
    char name[32];
    std::snprintf(name, sizeof name, "/morns-%d-test", static_cast<int>(getpid()));
    shm_unlink(name);
    int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(ftruncate(fd, 16384) == 0);
    void* p = mmap(nullptr, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    shm_unlink(name);
    REQUIRE(p != MAP_FAILED);
    return new (p) Shared();
}

uint64_t ns_since(uint64_t t0) {
    return morns::bridge::ticks_to_ns(mach_absolute_time() - t0);
}

} // namespace

TEST_CASE("a wait returns at once when the word already differs", "[bridge]") {
    Shared* s = map_shared();
    s->ping.store(5);
    uint64_t t0 = mach_absolute_time();
    REQUIRE(morns::bridge::wait_while_equal(&s->ping, 4, 1'000'000'000) == WaitResult::changed);
    REQUIRE(ns_since(t0) < 100'000'000);
    munmap(s, 16384);
}

TEST_CASE("a timed wait times out after its budget when nobody wakes", "[bridge]") {
    Shared* s = map_shared();
    const uint64_t budget_ns = 20'000'000; // 20 ms
    uint64_t t0 = mach_absolute_time();
    REQUIRE(morns::bridge::wait_while_equal(&s->ping, 0, budget_ns) == WaitResult::timed_out);
    uint64_t elapsed = ns_since(t0);
    REQUIRE(elapsed >= budget_ns);
    REQUIRE(elapsed < 2'000'000'000);
    munmap(s, 16384);
}

TEST_CASE("waking with no waiter is not an error", "[bridge]") {
    Shared* s = map_shared();
    REQUIRE(morns::bridge::wake_one(&s->ping) == 0);
    munmap(s, 16384);
}

TEST_CASE("a wake reaches a waiter in another process", "[bridge]") {
    Shared* s = map_shared();
    pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        // Child: wait (bounded) for ping to leave 0, then answer on pong.
        WaitResult r = WaitResult::timed_out;
        uint64_t t0 = mach_absolute_time();
        while (ns_since(t0) < 10'000'000'000ull) {
            r = morns::bridge::wait_while_equal(&s->ping, 0, 1'000'000'000);
            if (r != WaitResult::timed_out)
                break;
        }
        if (r != WaitResult::changed)
            _exit(2);
        s->pong.store(s->ping.load() + 1, std::memory_order_release);
        morns::bridge::wake_one(&s->pong);
        _exit(0);
    }
    // Parent: give the child time to block, then wake it and wait for the answer.
    usleep(50'000);
    s->ping.store(41, std::memory_order_release);
    REQUIRE(morns::bridge::wake_one(&s->ping) == 0);
    WaitResult r = WaitResult::timed_out;
    uint64_t t0 = mach_absolute_time();
    while (s->pong.load(std::memory_order_acquire) == 0 && ns_since(t0) < 10'000'000'000ull)
        r = morns::bridge::wait_while_equal(&s->pong, 0, 1'000'000'000);
    (void)r;
    REQUIRE(s->pong.load() == 42);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    REQUIRE(WEXITSTATUS(status) == 0);
    munmap(s, 16384);
}

// ---- Mechanism selection (ticket #72): os_sync, mach_sem, spin ----

namespace {

using morns::bridge::Channel;
using morns::bridge::Mechanism;
using morns::bridge::SharedChannel;

struct SharedPair {
    SharedChannel ping;
    SharedChannel pong;
};

SharedPair* map_pair() {
    static_assert(sizeof(SharedPair) <= 16384);
    char name[32];
    std::snprintf(name, sizeof name, "/morns-%d-tpair", static_cast<int>(getpid()));
    shm_unlink(name);
    int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(ftruncate(fd, 16384) == 0);
    void* p = mmap(nullptr, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    shm_unlink(name);
    REQUIRE(p != MAP_FAILED);
    return new (p) SharedPair();
}

const Mechanism kAll[] = {Mechanism::os_sync, Mechanism::mach_sem, Mechanism::spin,
                          Mechanism::prewake};

// Channels for both directions; for mach_sem, two fresh semaphores.
void make_channels(Mechanism m, SharedPair* s, Channel& ping, Channel& pong) {
    ping = Channel{m, &s->ping, 0, morns::bridge::ns_to_ticks(morns::bridge::kDefaultSpinNs)};
    pong = Channel{m, &s->pong, 0, ping.spin_ticks};
    if (m == Mechanism::mach_sem) {
        REQUIRE(morns::bridge::create_semaphore(&ping.sem) == 0);
        REQUIRE(morns::bridge::create_semaphore(&pong.sem) == 0);
    }
}

void free_channels(Channel& ping, Channel& pong) {
    morns::bridge::destroy_semaphore(ping.sem);
    morns::bridge::destroy_semaphore(pong.sem);
}

} // namespace

TEST_CASE("mechanism names round-trip and unknown names are rejected", "[bridge]") {
    for (Mechanism m : kAll) {
        Mechanism back = Mechanism::os_sync;
        REQUIRE(morns::bridge::parse_mechanism(morns::bridge::mechanism_name(m), &back));
        REQUIRE(back == m);
    }
    Mechanism out = Mechanism::spin;
    REQUIRE_FALSE(morns::bridge::parse_mechanism("posix_sem", &out));
    REQUIRE_FALSE(morns::bridge::parse_mechanism("", &out));
    REQUIRE(out == Mechanism::spin);
    REQUIRE(std::string(morns::bridge::mechanism_name(Mechanism::mach_sem)) == "mach_sem");
}

TEST_CASE("every mechanism returns at once when the word already differs", "[bridge]") {
    SharedPair* s = map_pair();
    for (Mechanism m : kAll) {
        Channel ping, pong;
        make_channels(m, s, ping, pong);
        s->ping.word.store(5);
        bool fell_back = true;
        uint64_t t0 = mach_absolute_time();
        REQUIRE(morns::bridge::wait_until(ping, 4, t0 + morns::bridge::ns_to_ticks(1'000'000'000),
                                          &fell_back) == WaitResult::changed);
        REQUIRE(ns_since(t0) < 100'000'000);
        REQUIRE_FALSE(fell_back);
        free_channels(ping, pong);
    }
    munmap(s, 16384);
}

TEST_CASE("every mechanism times out after its budget when nobody signals", "[bridge]") {
    SharedPair* s = map_pair();
    for (Mechanism m : kAll) {
        Channel ping, pong;
        make_channels(m, s, ping, pong);
        s->ping.word.store(0);
        const uint64_t budget_ns = 20'000'000; // 20 ms, well past the spin bound
        bool fell_back = false;
        uint64_t t0 = mach_absolute_time();
        REQUIRE(morns::bridge::wait_until(ping, 0, t0 + morns::bridge::ns_to_ticks(budget_ns),
                                          &fell_back) == WaitResult::timed_out);
        uint64_t elapsed = ns_since(t0);
        REQUIRE(elapsed >= budget_ns);
        REQUIRE(elapsed < 2'000'000'000);
        // Only spin has a fallback; past its bound it must take it. prewake
        // through wait_until (no prediction: the host's reply wait) is spin's
        // wait (#130 review), so it falls back too.
        REQUIRE(fell_back == (m == Mechanism::spin || m == Mechanism::prewake));
        REQUIRE(s->ping.sleeping.load() == 0);
        free_channels(ping, pong);
    }
    munmap(s, 16384);
}

TEST_CASE("signalling with no waiter is not an error, and a stale mach_sem count is harmless",
          "[bridge]") {
    SharedPair* s = map_pair();
    for (Mechanism m : kAll) {
        Channel ping, pong;
        make_channels(m, s, ping, pong);
        s->ping.word.store(0);
        // Pretend a waiter is asleep, so mach_sem really signals (notify skips
        // the signal while `sleeping` is 0) and leaves a count of 2 behind.
        s->ping.sleeping.store(1);
        REQUIRE(morns::bridge::notify(ping) == 0);
        REQUIRE(morns::bridge::notify(ping) == 0);
        s->ping.sleeping.store(0);
        // The word is unchanged, so a wait still times out (stale signals are retried).
        uint64_t t0 = mach_absolute_time();
        REQUIRE(morns::bridge::wait_until(ping, 0, t0 + morns::bridge::ns_to_ticks(5'000'000)) ==
                WaitResult::timed_out);
        REQUIRE(ns_since(t0) >= 5'000'000); // the stale count did not end the wait early
        free_channels(ping, pong);
    }
    munmap(s, 16384);
}

TEST_CASE("the semaphore handoff publishes ports that adopt_semaphores reads back", "[bridge]") {
    semaphore_t a = 0, b = 0;
    REQUIRE(morns::bridge::create_semaphore(&a) == 0);
    REQUIRE(morns::bridge::create_semaphore(&b) == 0);
    semaphore_t sems[2] = {a, b};
    REQUIRE(morns::bridge::handoff_semaphores_begin(sems, 2) == 0);
    semaphore_t got[2] = {0, 0};
    REQUIRE(morns::bridge::adopt_semaphores(got, 2) == 0); // same task: same names
    REQUIRE(got[0] == a);
    REQUIRE(got[1] == b);
    morns::bridge::handoff_semaphores_end();
    REQUIRE(morns::bridge::adopt_semaphores(got, 2) == -1);          // slots cleared
    REQUIRE(morns::bridge::handoff_semaphores_begin(sems, 4) == -1); // at most 3 slots
    morns::bridge::destroy_semaphore(a);
    morns::bridge::destroy_semaphore(b);
}

// os_sync and spin across fork. mach_sem needs the posix_spawn handoff (fork
// does not carry registered ports reliably), so its cross-process round trip is
// covered by the bridge_bench_*_mach_sem tests, which spawn bridge-engine.
TEST_CASE("os_sync, spin and prewake round-trip to another process", "[bridge]") {
    for (Mechanism m : {Mechanism::os_sync, Mechanism::spin, Mechanism::prewake}) {
        INFO("mechanism " << morns::bridge::mechanism_name(m));
        SharedPair* s = map_pair();
        Channel ping, pong;
        make_channels(m, s, ping, pong);
        pid_t child = fork();
        REQUIRE(child >= 0);
        if (child == 0) {
            // Ten ping-pongs: answer each ping n with pong n.
            for (uint32_t n = 1; n <= 10; ++n) {
                uint64_t deadline =
                    mach_absolute_time() + morns::bridge::ns_to_ticks(10'000'000'000ull);
                if (morns::bridge::wait_until(ping, n - 1, deadline) != WaitResult::changed)
                    _exit(2);
                s->pong.word.store(s->ping.word.load(), std::memory_order_release);
                if (morns::bridge::notify(pong) != 0)
                    _exit(4);
            }
            _exit(0);
        }
        for (uint32_t n = 1; n <= 10; ++n) {
            if (n == 1)
                usleep(50'000); // let the child block first
            s->ping.word.store(n, std::memory_order_release);
            REQUIRE(morns::bridge::notify(ping) == 0);
            uint64_t deadline =
                mach_absolute_time() + morns::bridge::ns_to_ticks(10'000'000'000ull);
            while (s->pong.word.load() != n && mach_absolute_time() < deadline)
                morns::bridge::wait_until(pong, n - 1, deadline); // pong goes n-1 -> n
            REQUIRE(s->pong.word.load() == n);
        }
        int status = 0;
        REQUIRE(waitpid(child, &status, 0) == child);
        REQUIRE(WIFEXITED(status));
        REQUIRE(WEXITSTATUS(status) == 0);
        free_channels(ping, pong);
        munmap(s, 16384);
    }
}

// The spin is bounded only because WFE wakes on the arm64 event stream; pin
// that: with no writer and a spin bound longer than the deadline, the wait must
// return close to the deadline, without a fallback. Judged on the median of 20
// waits so one preempted wait under machine load cannot fail it (#142).
// Measured, 2 ms deadline: idle 2.00-2.01 ms over 1000 waits; under `yes` x
// 2*ncpu median 2.00, p95 2.00, max 5.2 ms over 1000 waits. A wait that ignores
// the deadline lasts the 100 ms spin bound, so the median bound sits between.
TEST_CASE("a spin with no writer returns at its deadline", "[bridge]") {
    SharedPair* s = map_pair();
    s->ping.word.store(0);
    Channel c{Mechanism::spin, &s->ping, 0, morns::bridge::ns_to_ticks(100'000'000)};
    std::vector<uint64_t> elapsed;
    for (int i = 0; i < 20; ++i) {
        bool fell_back = true;
        uint64_t t0 = mach_absolute_time();
        REQUIRE(morns::bridge::wait_until(c, 0, t0 + morns::bridge::ns_to_ticks(2'000'000),
                                          &fell_back) == WaitResult::timed_out);
        elapsed.push_back(ns_since(t0));
        // The 100 ms spin bound is never reached, so there is no fallback.
        REQUIRE_FALSE(fell_back);
        // No wait may reach the spin bound, even preempted (a loaded machine
        // delays a wake by tens of ms, not by the 100 ms bound).
        REQUIRE(elapsed.back() < 90'000'000);
    }
    std::sort(elapsed.begin(), elapsed.end());
    REQUIRE(elapsed[elapsed.size() / 2] < 10'000'000);
    // A deadline already in the past returns at once (best of 3 under load).
    uint64_t best = UINT64_MAX;
    for (int i = 0; i < 3; ++i) {
        uint64_t t0 = mach_absolute_time();
        REQUIRE(morns::bridge::wait_until(c, 0, t0 - 1) == WaitResult::timed_out);
        best = std::min(best, ns_since(t0));
    }
    REQUIRE(best < 50'000'000);
    munmap(s, 16384);
}

// ---- Option E, the predictive pre-wake spin (ticket #130, ADR 0028) ----
//
// wait_prewake blocks (flagged os_sync wait) until predicted - L, spins on the
// word for at most S, then falls back to the blocking wait until the deadline.
// Bounds are generous so a loaded CI runner cannot fail them; a broken bound
// (an unbounded spin, or no pre-wake) is off by far more.

namespace {

using morns::bridge::ns_to_ticks;
using morns::bridge::PrewakeStats;

Channel prewake_channel(SharedPair* s, uint64_t lead_ns, uint64_t spin_ns) {
    Channel c{Mechanism::prewake, &s->ping, 0, ns_to_ticks(spin_ns)};
    c.lead_ticks = ns_to_ticks(lead_ns);
    return c;
}

// Store `value` into the channel's word at `at` (mach ticks) and notify.
std::thread write_at(const Channel& c, uint64_t at, uint32_t value) {
    return std::thread([&c, at, value] {
        mach_wait_until(at);
        c.shared->word.store(value, std::memory_order_release);
        morns::bridge::notify(c);
    });
}

} // namespace

TEST_CASE("prewake with no writer wakes at predicted - L, spins for S, then blocks to the deadline",
          "[bridge]") {
    SharedPair* s = map_pair();
    const Channel c = prewake_channel(s, 100'000, 200'000); // L 100 us, S 200 us
    const uint64_t t0 = mach_absolute_time();
    const uint64_t predicted = t0 + ns_to_ticks(5'000'000);
    const uint64_t deadline = t0 + ns_to_ticks(50'000'000);
    PrewakeStats st;
    REQUIRE(morns::bridge::wait_prewake(c, 0, predicted, deadline, &st) == WaitResult::timed_out);
    REQUIRE(ns_since(t0) >= 50'000'000);
    // The spin began no earlier than predicted - L ...
    REQUIRE(st.spin_start >= predicted - c.lead_ticks);
    // ... and ran its full bound S, but not on to the deadline.
    REQUIRE(st.spin_ticks >= c.spin_ticks);
    REQUIRE(morns::bridge::ticks_to_ns(st.spin_ticks) < 20'000'000);
    REQUIRE(st.fell_back);
    REQUIRE_FALSE(st.early);
    REQUIRE_FALSE(st.hit);
    REQUIRE(s->ping.sleeping.load() == 0);
    munmap(s, 16384);
}

TEST_CASE("prewake catches a request in its spin window without falling back", "[bridge]") {
    SharedPair* s = map_pair();
    // The writer does not trust timing: the timed wait's timer has leeway
    // (about a quarter of its timeout, so it can end after any fixed write
    // time). It waits until the waiter flags `sleeping` (the timed wait), then
    // clears it (the spin began), then writes. S is wide so a writer delayed
    // by a loaded runner still lands in the spin; best of 3.
    const Channel c = prewake_channel(s, 1'000'000, 20'000'000); // L 1 ms, S 20 ms
    bool hit = false;
    for (uint32_t n = 1; n <= 3 && !hit; ++n) {
        const uint64_t t0 = mach_absolute_time();
        const uint64_t predicted = t0 + ns_to_ticks(3'000'000);
        std::thread w([&c, n, t0] {
            const uint64_t give_up = t0 + ns_to_ticks(1'000'000'000);
            while (c.shared->sleeping.load() == 0 && mach_absolute_time() < give_up) {
            }
            while (c.shared->sleeping.load() != 0 && mach_absolute_time() < give_up) {
            }
            c.shared->word.store(n, std::memory_order_release);
            morns::bridge::notify(c);
        });
        PrewakeStats st;
        REQUIRE(morns::bridge::wait_prewake(c, n - 1, predicted, t0 + ns_to_ticks(2'000'000'000),
                                            &st) == WaitResult::changed);
        w.join();
        REQUIRE(st.spin_ticks <= c.spin_ticks + ns_to_ticks(50'000'000));
        hit = st.hit && !st.fell_back && !st.early;
    }
    REQUIRE(hit);
    REQUIRE(s->ping.sleeping.load() == 0);
    munmap(s, 16384);
}

TEST_CASE("prewake: a request before the pre-wake ends the timed wait without a spin", "[bridge]") {
    SharedPair* s = map_pair();
    const Channel c = prewake_channel(s, 1'000'000, 200'000);
    const uint64_t t0 = mach_absolute_time();
    const uint64_t predicted = t0 + ns_to_ticks(500'000'000); // far off
    std::thread w = write_at(c, t0 + ns_to_ticks(2'000'000), 1);
    PrewakeStats st;
    REQUIRE(morns::bridge::wait_prewake(c, 0, predicted, t0 + ns_to_ticks(1'000'000'000), &st) ==
            WaitResult::changed);
    w.join();
    REQUIRE(ns_since(t0) < 400'000'000); // notify woke the timed wait, long before the pre-wake
    REQUIRE(st.early);
    REQUIRE(st.spin_ticks == 0);
    REQUIRE_FALSE(st.fell_back);
    REQUIRE(s->ping.sleeping.load() == 0);
    munmap(s, 16384);
}

TEST_CASE("prewake: a request after the spin window wakes the blocking fallback", "[bridge]") {
    SharedPair* s = map_pair();
    const Channel c = prewake_channel(s, 100'000, 200'000);
    const uint64_t t0 = mach_absolute_time();
    const uint64_t predicted = t0 + ns_to_ticks(2'000'000);
    std::thread w = write_at(c, predicted + ns_to_ticks(20'000'000), 1);
    PrewakeStats st;
    REQUIRE(morns::bridge::wait_prewake(c, 0, predicted, t0 + ns_to_ticks(2'000'000'000), &st) ==
            WaitResult::changed);
    w.join();
    REQUIRE(ns_since(t0) < 1'000'000'000); // woken by notify, not by the deadline
    REQUIRE(st.fell_back);
    REQUIRE(st.spin_ticks >= c.spin_ticks);
    REQUIRE(morns::bridge::ticks_to_ns(st.spin_ticks) < 15'000'000); // bounded by S, not 20 ms
    REQUIRE(s->ping.sleeping.load() == 0);
    munmap(s, 16384);
}

TEST_CASE("prewake: a pre-wake already past spins at once, and never past the deadline",
          "[bridge]") {
    SharedPair* s = map_pair();
    const Channel c = prewake_channel(s, 100'000, 100'000'000); // S 100 ms > deadline
    std::vector<uint64_t> elapsed;
    for (int i = 0; i < 5; ++i) {
        const uint64_t t0 = mach_absolute_time();
        PrewakeStats st;
        REQUIRE(morns::bridge::wait_prewake(c, 0, t0, t0 + ns_to_ticks(2'000'000), &st) ==
                WaitResult::timed_out);
        elapsed.push_back(ns_since(t0));
        REQUIRE(st.spin_start >= t0);
        REQUIRE_FALSE(st.fell_back); // spun to the deadline: no fallback
        REQUIRE(elapsed.back() < 90'000'000);
    }
    std::sort(elapsed.begin(), elapsed.end());
    REQUIRE(elapsed[elapsed.size() / 2] < 10'000'000);
    munmap(s, 16384);
}
