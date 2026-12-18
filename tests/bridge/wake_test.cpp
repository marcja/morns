// Function tests for engine/bridge/wake.h (ticket #71): a wake reaches another
// process through POSIX shared memory, and a timed wait returns after its
// budget when nobody wakes it. Limits are generous so the test is stable on a
// shared CI runner; timing targets live only in `just bench bridge`.
#include <bridge/wake.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <new>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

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
