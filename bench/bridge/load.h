// CPU-load generator for the bridge bench (ticket #74, DESIGN §9.2 "Bridge timing"):
// one busy thread per performance core at default priority, plus one thread
// that streams memory through a buffer far larger than the caches. bridge-host
// runs it while a load scenario's host loop runs.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <vector>

namespace morns::bench {

class CpuLoad {
  public:
    // Performance cores (hw.perflevel0.logicalcpu; hw.ncpu where that is missing).
    static int performance_cores();

    // Starts the busy threads and the memory thread. False if a thread
    // could not be created or the buffer allocated (any started are stopped).
    bool start();
    // Stops and joins every thread. True only if each one did work while it ran.
    bool stop();
    int busy_threads() const { return busy_; }

    ~CpuLoad() { stop(); }

  private:
    static void* busy_main(void* arg);
    static void* memory_main(void* arg);

    struct Worker {
        CpuLoad* load = nullptr;
        pthread_t thread{};
        std::atomic<uint64_t> iterations{0};
    };

    std::atomic<bool> stop_{false};
    std::vector<Worker*> workers_; // busy threads first, the memory thread last
    std::vector<unsigned char> buffer_;
    int busy_ = 0;
};

} // namespace morns::bench
