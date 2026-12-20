// Cross-process wake and timed wait (tickets #71, #72); API notes in wake.h.
#include "wake.h"

#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <mach/mach.h>
#include <mach/mach_param.h>
#include <mach/mach_time.h>
#include <mach/semaphore.h>
#include <os/os_sync_wait_on_address.h>

namespace morns::bridge {

namespace {

// mach_timebase_info reads constants from the commpage (no syscall), but it is
// not annotated, so cache it once per process outside any RT path.
struct Timebase {
    uint32_t numer = 0;
    uint32_t denom = 0;
    Timebase() noexcept {
        mach_timebase_info_data_t tb{};
        mach_timebase_info(&tb);
        numer = tb.numer;
        denom = tb.denom;
    }
};
// Set during dynamic init, before main: do not convert times from another TU's
// static initializers.
const Timebase g_timebase;

} // namespace

uint64_t ticks_to_ns(uint64_t ticks) noexcept [[clang::nonblocking]] {
    return static_cast<uint64_t>((static_cast<__uint128_t>(ticks) * g_timebase.numer) /
                                 g_timebase.denom);
}

uint64_t ns_to_ticks(uint64_t ns) noexcept [[clang::nonblocking]] {
    return static_cast<uint64_t>((static_cast<__uint128_t>(ns) * g_timebase.denom) /
                                 g_timebase.numer);
}

namespace {

// mach_absolute_time reads the commpage clock (no syscall) but is not
// annotated; this wrapper lets nonblocking code such as spin_until call it.
uint64_t now_ticks() noexcept [[clang::nonblocking]] {
    uint64_t t;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
    t = mach_absolute_time();
#pragma clang diagnostic pop
    return t;
}

} // namespace

int wake_one(std::atomic<uint32_t>* word) noexcept [[clang::nonblocking]] {
    // A kernel call that wakes a waiter; it never blocks the caller.
    int rc;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
    rc = os_sync_wake_by_address_any(word, sizeof(uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
    if (rc < 0 && errno == ENOENT)
        rc = 0; // nobody waiting yet: the waiter will see the new value
#pragma clang diagnostic pop
    return rc < 0 ? -1 : 0;
}

WaitResult wait_while_equal_until(std::atomic<uint32_t>* word, uint32_t expected,
                                  uint64_t deadline_ticks) noexcept [[clang::blocking]] {
    for (;;) {
        if (word->load(std::memory_order_acquire) != expected)
            return WaitResult::changed;
        if (mach_absolute_time() >= deadline_ticks)
            return WaitResult::timed_out;
        int rc = os_sync_wait_on_address_with_deadline(word, expected, sizeof(uint32_t),
                                                       OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                                       OS_CLOCK_MACH_ABSOLUTE_TIME, deadline_ticks);
        if (rc >= 0)
            continue; // woken (or already different): re-check the word
        switch (errno) {
        case ETIMEDOUT:
            return word->load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                     : WaitResult::timed_out;
        case EINTR:
        case EFAULT:
        case ENOMEM:
            continue; // spurious or transient early return: retry until the deadline
        default:
            return WaitResult::error;
        }
    }
}

WaitResult wait_while_equal(std::atomic<uint32_t>* word, uint32_t expected,
                            uint64_t timeout_ns) noexcept [[clang::blocking]] {
    return wait_while_equal_until(word, expected, mach_absolute_time() + ns_to_ticks(timeout_ns));
}

// ---- Mechanism selection (ticket #72) ----

const char* mechanism_name(Mechanism m) noexcept {
    switch (m) {
    case Mechanism::os_sync:
        return "os_sync";
    case Mechanism::mach_sem:
        return "mach_sem";
    case Mechanism::spin:
        return "spin";
    case Mechanism::prewake:
        return "prewake";
    }
    return "?";
}

bool parse_mechanism(const char* name, Mechanism* out) noexcept {
    for (Mechanism m :
         {Mechanism::os_sync, Mechanism::mach_sem, Mechanism::spin, Mechanism::prewake}) {
        if (std::strcmp(name, mechanism_name(m)) == 0) {
            *out = m;
            return true;
        }
    }
    return false;
}

int notify(const Channel& c) noexcept [[clang::nonblocking]] {
    switch (c.mechanism) {
    case Mechanism::os_sync:
        return wake_one(&c.shared->word);
    case Mechanism::mach_sem: {
        // Same Dekker pairing as spin: signal only when the waiter flagged that
        // it blocks, so unconsumed counts rarely pile up.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (c.shared->sleeping.load(std::memory_order_relaxed) == 0)
            return 0; // the waiter is not blocking: it sees the word
        // A kernel call that wakes the waiter (or counts the signal); it never
        // blocks the caller.
        kern_return_t kr;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
        kr = semaphore_signal(c.sem);
#pragma clang diagnostic pop
        return kr == KERN_SUCCESS ? 0 : -1;
    }
    case Mechanism::spin:
    case Mechanism::prewake:
        // Pairs with the fence in wait_until: either the waiter sees our new word
        // before it blocks, or we see its `sleeping` flag and make the syscall.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (c.shared->sleeping.load(std::memory_order_relaxed) == 0)
            return 0; // the waiter is spinning (or not waiting): it sees the word
        return wake_one(&c.shared->word);
    }
    return -1;
}

namespace {

WaitResult wait_mach_sem_flagged(const Channel& c, uint32_t expected, uint64_t deadline_ticks,
                                 int* error_code) noexcept [[clang::blocking]] {
    for (;;) {
        if (c.shared->word.load(std::memory_order_acquire) != expected)
            return WaitResult::changed;
        const uint64_t now = mach_absolute_time();
        if (now >= deadline_ticks)
            return WaitResult::timed_out;
        // Stale counts: a signal sent after we flagged `sleeping` but whose new
        // word we saw without waiting stays counted and makes one later wait
        // return early. At most one per such signal, so one extra syscall turn
        // each, bounded by the deadline; never a false `changed`.
        // semaphore_timedwait takes a relative timeout. Returning a little early
        // (rounding) only means one more turn of the loop.
        const uint64_t rem = ticks_to_ns(deadline_ticks - now);
        mach_timespec_t ts{static_cast<unsigned int>(rem / 1'000'000'000ull),
                           static_cast<clock_res_t>(rem % 1'000'000'000ull)};
        kern_return_t kr = semaphore_timedwait(c.sem, ts);
        switch (kr) {
        case KERN_SUCCESS:             // signalled (possibly a stale count): re-check
        case KERN_OPERATION_TIMED_OUT: // re-check the word and the deadline
        case KERN_ABORTED:             // interrupted: retry until the deadline
            continue;
        default: // KERN_TERMINATED (the owner died), KERN_INVALID_ARGUMENT, ...
            if (error_code)
                *error_code = kr;
            return WaitResult::error;
        }
    }
}

WaitResult wait_mach_sem(const Channel& c, uint32_t expected, uint64_t deadline_ticks,
                         int* error_code) noexcept [[clang::blocking]] {
    if (c.shared->word.load(std::memory_order_acquire) != expected)
        return WaitResult::changed;
    c.shared->sleeping.store(1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst); // pairs with notify()
    WaitResult r = wait_mach_sem_flagged(c, expected, deadline_ticks, error_code);
    c.shared->sleeping.store(0, std::memory_order_relaxed);
    return r;
}

// Spin on the word until it differs from `expected` or `spin_end` passes;
// true if it changed. On arm64 the exclusive load arms the monitor, so WFE
// sleeps until the line is written (or the next event-stream tick, well under a
// microsecond on M-series: measured mean 10 ns, max 0.2 us with no writer); the
// bound is re-checked after every WFE, so the loop ends by spin_end.
bool spin_until(const SharedChannel* sh, uint32_t expected, uint64_t spin_end) noexcept
    [[clang::nonblocking]] {
    auto* raw = reinterpret_cast<const volatile uint32_t*>(&sh->word);
    for (;;) {
#if defined(__aarch64__)
        uint32_t v = __builtin_arm_ldaex(raw);
        if (v != expected) {
            __builtin_arm_clrex();
            return true;
        }
        __builtin_arm_wfe();
#else
        if (*raw != expected)
            return true;
        __builtin_ia32_pause();
#endif
        if (now_ticks() >= spin_end)
            break;
    }
#if defined(__aarch64__)
    __builtin_arm_clrex();
#endif
    return false;
}

// The flagged os_sync wait (spin's fallback, prewake's two blocking phases):
// flag `sleeping`, re-check, block until `until`, unflag. *blocked (if given)
// is set when the word was still unchanged after flagging.
WaitResult wait_flagged(const Channel& c, uint32_t expected, uint64_t until, bool* blocked,
                        int* error_code) noexcept [[clang::blocking]] {
    c.shared->sleeping.store(1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst); // pairs with notify()
    if (c.shared->word.load(std::memory_order_relaxed) != expected) {
        // Changed before we blocked: notify() may have skipped the syscall.
        c.shared->sleeping.store(0, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        return WaitResult::changed;
    }
    if (blocked)
        *blocked = true;
    WaitResult r = wait_while_equal_until(&c.shared->word, expected, until);
    if (r == WaitResult::error && error_code)
        *error_code = errno;
    c.shared->sleeping.store(0, std::memory_order_relaxed);
    return r;
}

WaitResult wait_spin(const Channel& c, uint32_t expected, uint64_t deadline_ticks, bool* fell_back,
                     int* error_code) noexcept [[clang::blocking]] {
    // Spin phase, hard-bounded by min(now + spin_ticks, deadline).
    const uint64_t start = mach_absolute_time();
    if (start >= deadline_ticks) // already past the deadline: never spin past it
        return c.shared->word.load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                          : WaitResult::timed_out;
    const uint64_t spin_end =
        deadline_ticks - start > c.spin_ticks ? start + c.spin_ticks : deadline_ticks;
    if (spin_until(c.shared, expected, spin_end))
        return WaitResult::changed;
    if (spin_end >= deadline_ticks) // spun to the deadline: no fallback needed
        return c.shared->word.load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                          : WaitResult::timed_out;
    // Fallback: flag that we block, then block on the word with os_sync. A
    // change just as the spin ended is not counted as a fallback.
    return wait_flagged(c, expected, deadline_ticks, fell_back, error_code);
}

} // namespace

WaitResult wait_until(const Channel& c, uint32_t expected, uint64_t deadline_ticks, bool* fell_back,
                      int* error_code) noexcept [[clang::blocking]] {
    if (fell_back)
        *fell_back = false;
    switch (c.mechanism) {
    case Mechanism::os_sync: {
        WaitResult r = wait_while_equal_until(&c.shared->word, expected, deadline_ticks);
        if (r == WaitResult::error && error_code)
            *error_code = errno;
        return r;
    }
    case Mechanism::mach_sem:
        return wait_mach_sem(c, expected, deadline_ticks, error_code);
    case Mechanism::spin:
        return wait_spin(c, expected, deadline_ticks, fell_back, error_code);
    case Mechanism::prewake: // no prediction (the host's reply wait): spin's wait
        return wait_spin(c, expected, deadline_ticks, fell_back, error_code);
    }
    return WaitResult::error;
}

// Option E (ticket #130). Three phases, each bounded by the deadline:
//   1. flagged os_sync wait until wake_at = predicted - L ("early" if it ends changed);
//   2. spin for at most S from when it starts ("hit" if it ends changed);
//   3. flagged os_sync wait until the deadline ("fell_back").
// A wake_at already past (late prediction) starts the spin at once.
WaitResult wait_prewake(const Channel& c, uint32_t expected, uint64_t predicted_ticks,
                        uint64_t deadline_ticks, PrewakeStats* stats, int* error_code) noexcept
    [[clang::blocking]] {
    PrewakeStats local;
    PrewakeStats& st = stats ? *stats : local;
    st = PrewakeStats{};
    if (predicted_ticks == 0)
        return wait_flagged(c, expected, deadline_ticks, nullptr, error_code);
    const uint64_t wake_at = predicted_ticks > c.lead_ticks ? predicted_ticks - c.lead_ticks : 0;
    // Phase 1: sleep until the pre-wake.
    if (mach_absolute_time() < wake_at) {
        const uint64_t until = wake_at < deadline_ticks ? wake_at : deadline_ticks;
        WaitResult r = wait_flagged(c, expected, until, nullptr, error_code);
        if (r == WaitResult::changed) {
            st.early = true;
            return r;
        }
        if (r == WaitResult::error)
            return r;
    }
    // Phase 2: the bounded spin.
    const uint64_t start = mach_absolute_time();
    if (start >= deadline_ticks)
        return c.shared->word.load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                          : WaitResult::timed_out;
    const uint64_t spin_end =
        deadline_ticks - start > c.spin_ticks ? start + c.spin_ticks : deadline_ticks;
    st.spin_start = start;
    const bool changed = spin_until(c.shared, expected, spin_end);
    st.spin_ticks = mach_absolute_time() - start;
    if (changed) {
        st.hit = true;
        return WaitResult::changed;
    }
    if (spin_end >= deadline_ticks) // spun to the deadline: no fallback needed
        return c.shared->word.load(std::memory_order_acquire) != expected ? WaitResult::changed
                                                                          : WaitResult::timed_out;
    // Phase 3: the blocking fallback. A change just as the spin ended counts as a hit.
    bool blocked = false;
    WaitResult r = wait_flagged(c, expected, deadline_ticks, &blocked, error_code);
    st.fell_back = blocked;
    st.hit = !blocked && r == WaitResult::changed;
    return r;
}

int create_semaphore(semaphore_t* out) noexcept {
    *out = 0;
    return semaphore_create(mach_task_self(), out, SYNC_POLICY_FIFO, 0) == KERN_SUCCESS ? 0 : -1;
}

void destroy_semaphore(semaphore_t sem) noexcept {
    if (sem != 0)
        semaphore_destroy(mach_task_self(), sem);
}

// How the engine gets the semaphores: the task's registered ports.
//
// mach_ports_register() stores up to TASK_PORT_REGISTER_MAX (3) send rights on
// the calling task; a task posix_spawn creates from it (no SETEXEC) starts with
// copies, which the child reads with mach_ports_lookup(). Not fork: a forked
// child got only the first slot back in testing.
// No bootstrap server, no message protocol, works for an unsigned or sandboxed
// child, and the child keeps its normal bootstrap port. Verified on macOS 27
// (Apple Silicon) with posix_spawn (bridge_bench_*_mach_sem tests, ticket #72).
//
// Rejected:
//   - posix_spawnattr_setspecialport_np(TASK_BOOTSTRAP_PORT): replaces the
//     child's launchd bootstrap port, so the engine would have to run a
//     check-in protocol to get the real one back before it could use any
//     system service (CoreMIDI, CoreAudio, Bonjour); only the bootstrap,
//     host-exception and audit special ports are meaningful there.
//   - bootstrap_register/bootstrap_check_in a named service: deprecated, needs a
//     global name, and sandboxed hosts may not register services.
//   - Sending the rights in a Mach message: needs a receive port the child can
//     already reach, which is the same bootstrap problem.
// Caveats for M3 (the plugin runs inside a DAW's task): registered ports are
// per task, so spawns from different instances must be serialized (a
// non-RT mutex around begin/spawn/end), and any child the DAW spawns in that
// window also inherits the rights (harmless: semaphores carry no data). The
// host clears its slots right after the spawn, and the child clears its own
// (in adopt_semaphores) so the engine's later children (sclang, shell
// commands) do not inherit them either.
int handoff_semaphores_begin(const semaphore_t* sems, uint32_t n) noexcept {
    if (n == 0 || n > TASK_PORT_REGISTER_MAX)
        return -1;
    mach_port_t ports[TASK_PORT_REGISTER_MAX] = {};
    for (uint32_t i = 0; i < n; ++i)
        ports[i] = sems[i];
    return mach_ports_register(mach_task_self(), ports, n) == KERN_SUCCESS ? 0 : -1;
}

void handoff_semaphores_end() noexcept {
    mach_port_t none[TASK_PORT_REGISTER_MAX] = {};
    mach_ports_register(mach_task_self(), none, TASK_PORT_REGISTER_MAX);
}

int adopt_semaphores(semaphore_t* out, uint32_t n) noexcept {
    mach_port_array_t ports = nullptr;
    mach_msg_type_number_t count = 0;
    if (mach_ports_lookup(mach_task_self(), &ports, &count) != KERN_SUCCESS)
        return -1;
    int rc = 0;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = i < count ? ports[i] : MACH_PORT_NULL;
        if (out[i] == MACH_PORT_NULL)
            rc = -1;
    }
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(ports),
                  count * sizeof(mach_port_t));
    handoff_semaphores_end(); // our own children must not inherit them
    return rc;
}

} // namespace morns::bridge
