// CPU-load generator for the bridge bench (ticket #74); see load.h.
#include "load.h"

#include <cstring>
#include <sys/sysctl.h>

namespace morns::bench {

namespace {
// 64 MiB, copied half to half: far past the M-series last-level caches, so the
// memory thread keeps the memory bus busy rather than hitting in cache.
constexpr size_t kBufferBytes = size_t{64} << 20;
} // namespace

int CpuLoad::performance_cores() {
    int n = 0;
    size_t len = sizeof n;
    if (sysctlbyname("hw.perflevel0.logicalcpu", &n, &len, nullptr, 0) == 0 && n > 0)
        return n;
    len = sizeof n;
    if (sysctlbyname("hw.ncpu", &n, &len, nullptr, 0) == 0 && n > 0)
        return n;
    return 1;
}

void* CpuLoad::busy_main(void* arg) {
    auto* w = static_cast<Worker*>(arg);
    // Floating-point work the compiler cannot drop (x is volatile).
    volatile double x = 1.0;
    while (!w->load->stop_.load(std::memory_order_relaxed)) {
        for (int i = 0; i < 4096; ++i)
            x = x * 1.0000001 + 0.5;
        if (x > 1e300)
            x = 1.0;
        w->iterations.fetch_add(1, std::memory_order_relaxed);
    }
    return nullptr;
}

void* CpuLoad::memory_main(void* arg) {
    auto* w = static_cast<Worker*>(arg);
    unsigned char* buf = w->load->buffer_.data();
    const size_t half = kBufferBytes / 2;
    bool flip = false;
    while (!w->load->stop_.load(std::memory_order_relaxed)) {
        std::memcpy(flip ? buf : buf + half, flip ? buf + half : buf, half);
        flip = !flip;
        w->iterations.fetch_add(1, std::memory_order_relaxed);
    }
    return nullptr;
}

bool CpuLoad::start() {
    stop();
    stop_.store(false);
    buffer_.assign(kBufferBytes, 1); // touch every page before the scenario starts
    busy_ = performance_cores();
    for (int i = 0; i <= busy_; ++i) {
        auto* w = new Worker;
        w->load = this;
        // Default attributes: default priority and QoS, as an ordinary app thread.
        if (pthread_create(&w->thread, nullptr, i < busy_ ? busy_main : memory_main, w) != 0) {
            delete w;
            stop();
            return false;
        }
        workers_.push_back(w);
    }
    return true;
}

bool CpuLoad::stop() {
    stop_.store(true);
    bool all_ran = !workers_.empty();
    for (Worker* w : workers_) {
        pthread_join(w->thread, nullptr);
        all_ran = all_ran && w->iterations.load() > 0;
        delete w;
    }
    workers_.clear();
    buffer_.clear();
    buffer_.shrink_to_fit();
    return all_ran;
}

} // namespace morns::bench
