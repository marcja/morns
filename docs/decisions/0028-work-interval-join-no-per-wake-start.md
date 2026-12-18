# 0028. Join the work interval, but no per-wake start/finish

- Status: Proposed (decision by Marc in issue [#90](https://github.com/marcja/morns/issues/90) on 2026-12-17; awaiting acceptance)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.2

## Context

ADR 0021 has the engine audio thread join the host's work interval and call `os_workgroup_interval_start`/`finish` around every bridge wake. Two benches measured that choice: #73 (PR #89) and #74 (PR #91). Per-wake start/finish makes CLPC move the thread to a faster core or clock, and wake-from-idle latency doubles.

h128 p99 wake latency (µs), 7-run medians [min-max], provisional baseline on a non-idle machine (PR #91). "wi" is the work interval with per-wake start/finish, "join" is join-only, "nowi" is no work interval:

| Wake mechanism | wi | join | nowi |
|---|---|---|---|
| os_sync | 144.0 [104-148] | 79.6 [64-82] | 79.3 [68-106] |
| mach_sem | 87.5 [64-133] | 48.2 [45-53] | 46.3 [43-54] |
| spin | 96.1 [61-147] | 58.6 [49-82] | 60.3 [51-90] |

Join-only measured about the same as no work interval. It met p99 < 100 in every run of the baseline and done-when runs. In one later rerun, os_sync join had 1 run of 7 over 100 and was flagged NOISY, so os_sync has the thinnest margin. An isolated review experiment found join-only about 15 µs above nowi for mach_sem. Ambient load moves p99 by 3-4x. Raising the time-constraint computation to 2 ms did not help. Under CPU load (default-priority load, the easy case) all configurations were at 10-49 µs, with 0 xruns in 49,500 wakes.

An earlier version of this ADR quoted the nowi numbers under the join label; the correction is in a comment on issue #90. Marc accepted option B in issue #90.

## Decision

The engine's audio thread joins the work interval, but the bridge wake path does not call `os_workgroup_interval_start` or `finish` on every wake. Start/finish may bracket only real DSP work; M1 re-measures that. `os_sync` stays the default wake mechanism, as in ADR 0021, with `mach_sem` as the fallback. os_sync has the thinnest margin, which supports keeping mach_sem as the fallback.

This amends the per-wake work-interval clause of ADR 0021 (amends 0021). The rest of 0021 stands, and 0021 is not edited.

## Consequences

- Wake-from-idle p99 at h128 drops from 87-144 µs to 48-80 µs (medians), against the start/finish configuration.
- Membership in the work interval is kept, so the scheduler still sees the thread as part of the host's audio workgroup.
- Whether start/finish around DSP work helps is open until the M1 re-measurement.
- Option E, a predictive pre-wake spin, is a follow-up to measure in M1.
- DESIGN §5.2 is reworded for this in PR #91.

## Alternatives considered

- A. Keep per-wake start/finish and change the interval's target: still pays the CLPC boost on every wake, and the measured doubling has no tuning that clearly removes it.
- C. Make pipelined mode the default: hides wake latency but costs a block of latency for every user, against ADR 0021's synchronous default.
- D. `mach_sem` with start/finish: the best of the start/finish rows (87.5 µs median), against 48.2 µs join-only.
