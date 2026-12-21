# 0036. Bench quiet-machine limit scales with the CPU count

- Status: Proposed (decision by Marc in issue [#204](https://github.com/marcja/morns/issues/204) on 2026-12-20; awaiting acceptance)
- Date: 2026-12-20
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §9.5; ADR 0027 (D27)

## Context

`bench --record-baseline` marked a suite's baseline provisional when the 1-minute load average was 1.0 or more. A fixed 1.0 can't be met on a 10-core Mac. Marc's machine at rest measured 1.47 to 3.16 over 34 checks 15 s apart (median about 1.9), with the busiest process at about 13% of one core. macOS load counts briefly-runnable threads, so an idle many-core Mac sits above 1.

## Decision

A suite's baseline is provisional when the 1-minute load is at or above 0.25 × logical CPUs (`os.cpu_count()`): 2.5 on the 10-core M1 Pro. This passes the idle range and still flags a suite started right after another suite (the rt and lua suites, which Marc's local `--record-baseline` run started right after another suite, saw loads of 3.23 and 3.27 on bc142e8). The ADR 0027 NOISY rule still guards the results.

## Consequences

- Baselines can be recorded as final on a machine at rest.
- The limit is not stored in the baseline; `loadavg` and the chip's `cores` are, so it can be recomputed.
- Marc re-records the bridge, rt and lua baselines under the new rule. The startup baseline (load 0.37) stays.

## Alternatives considered

- Keep a fixed 1.0: never met on this machine.
- A fixed higher limit (for example 2.5): wrong on machines with a different core count.
