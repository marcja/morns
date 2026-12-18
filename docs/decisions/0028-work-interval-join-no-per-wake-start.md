# 0028. Join the work interval, but no per-wake start/finish

- Status: Proposed (decision by Marc in issue [#90](https://github.com/marcja/morns/issues/90) on 2026-12-17; awaiting acceptance)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.2

## Context

ADR 0021 has the engine audio thread join the host's work interval and call `os_workgroup_interval_start`/`finish` around every bridge wake. Two benches measured that choice: #73 (PR #89) and #74 (PR #91). Per-wake start/finish makes CLPC move the thread to a faster core or clock, and wake-from-idle latency doubles.

h128 p99 wake latency (µs):

| Wake mechanism | With start/finish | Without work interval |
|---|---|---|
| os_sync | 105.8 | 73.9 |
| mach_sem | 93.5 | 45.6 |
| spin | 119.7 (bimodal) | 62.2 |

Joining the work interval without calling start/finish measured the same as no work interval. Under CPU load every mechanism measured 10-27 µs, with 0 xruns. Marc accepted option B in issue #90.

## Decision

The engine's audio thread joins the work interval, but the bridge wake path does not call `os_workgroup_interval_start` or `finish` on every wake. Start/finish may bracket only real DSP work; M1 re-measures that. `os_sync` stays the default wake mechanism, as in ADR 0021, with `mach_sem` as the fallback.

This amends the per-wake work-interval clause of ADR 0021 (amends 0021). The rest of 0021 stands, and 0021 is not edited.

## Consequences

- Wake-from-idle p99 at h128 drops by roughly 30 to 50 µs for each mechanism.
- Membership in the work interval is kept, so the scheduler still sees the thread as part of the host's audio workgroup.
- Whether start/finish around DSP work helps is open until the M1 re-measurement.
- DESIGN §5.2 is reworded for this in PR #91.

## Alternatives considered

- A. Keep per-wake start/finish and change the interval's target: still pays the CLPC boost on every wake, and the measured doubling has no tuning that clearly removes it.
- C. Make pipelined mode the default: hides wake latency but costs a block of latency for every user, against ADR 0021's synchronous default.
- D. `mach_sem` with start/finish: the best of the start/finish rows (93.5 µs), still about twice the 45.6 µs without it.
