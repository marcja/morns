# 0021. Synchronous bridge by default plus a user-selectable pipelined mode; macOS 14.4 minimum

- Status: Accepted (decided by Marc in issue [#17](https://github.com/marcja/morns/issues/17) on 2026-12-13)
- Supersedes in part: 0005 (pipelined mode was only a fallback)
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §2, §5.2 (D21)

## Context

ADR 0005 (D5) lets each instance block the host thread for up to about 60% of the block period, with pipelined mode only as a fallback if the M0 spike fails. The Phase 1 feasibility review (F1, F3) found:

- Two morns instances in series (instrument → morns effect, which D4 invites) can legally take 120% of the block, which causes a DAW-wide xrun, not only a morns one. The shell can't know how much of the host cycle remains.
- macOS has no `sem_timedwait`, and `sem_init` returns ENOSYS, so named POSIX semaphores can't do D5's timed wait. The clean timed cross-process wait is `os_sync_wait_on_address_with_timeout(..., SHARED)`, which needs macOS 14.4+. Measured on Marc's Mac (idle, 20k round trips): p99 47 µs with time-constraint threads, 482 µs without.
- CLAP has no audio-workgroup extension, so the engine creates its own work interval (`AudioWorkIntervalCreate`) rather than joining the host's.

## Decision

- **Synchronous by default, plus a user-selectable pipelined mode.** The synchronous wait budget is configurable (default about 35% of the block period). Pipelined mode adds one engine block of latency, which is reported to the host.
- **Auto-select pipelined mode** when two or more morns instances run or the host buffer is ≤ 64 frames. The user can override the choice.
- **macOS 14.4 is the minimum OS.** The bridge's timed cross-process wait uses `os_sync_wait_on_address_with_timeout` with the shared flag.
- The rest of 0005 stands: engine always at 48 kHz in 64-frame blocks, resampling in the shell, a missed deadline outputs silence and counts an xrun.

## Consequences

- Several instances no longer risk a DAW-wide xrun by default, and users have an escape hatch at small buffers.
- Reported latency depends on the mode, so switching modes changes the latency reported to the host (CLAP `latency` extension).
- The `bridge` benchmark suite gains a "2 instances in series" scenario. The M0 wake spike still measures both wake mechanisms.
- Users on macOS 13 and earlier can't run morns.
- DESIGN §2 lists the macOS 14.4 minimum.

## Alternatives considered

- A. Keep D5 as is (synchronous only, 60% budget): lowest latency, but risks DAW-wide xruns with several instances and gives users no escape hatch.
- C. Pipelined only: simplest timing and never blocks the host, but always costs an extra block of latency.
- (ii) macOS 13+ with a Mach semaphore (`semaphore_timedwait`, port handed over at spawn) or bounded spin plus `sem_trywait` polling: wider OS support, more complex and less clean wait.
