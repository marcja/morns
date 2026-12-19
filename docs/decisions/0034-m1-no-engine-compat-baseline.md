# 0034. M1 no-engine compat: a row for every repo, pass rate at least 50%

- Status: Proposed (decision by Marc in issue [#135](https://github.com/marcja/morns/issues/135) on 2026-12-18; awaiting acceptance)
- Date: 2026-12-18
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §7 (M1), §9.3, §9.4

## Context

DESIGN §7 M1 says scripts with no engine (about 35% of the catalog; many also need crow or MIDI) are "runnable". §9.3 defines a per-script pass and its denominator but sets a target (at least 80%) only for M6. M1 had no number. `scan.json` lists 133 of 350 repos with no `engine.name`. Marc accepted option B, with option A's baseline rule, in issue #135.

## Decision

- Every no-engine repo gets a row in the compat report, so the harness covers 100% of the set.
- The M1 threshold is a pass rate of at least 50% over the no-engine set, excluding repos the scan flags as needing crow, MIDI or HID, and repos that are §9.3 N/A.
- The result is recorded as the compat baseline at `tests/compat_baseline/no-engine.json`. As §9.4 says, the baseline must not drop.
- #124 implements `--min-pass`; #125 uses it as its done-when, with N=50.

The 50% figure is a guess at what the M1 shims (#115-#117) reach without per-script fixes. Revisit it after #125's first run, by a new ADR if it changes.

## Consequences

- M1 has a measurable, checkable exit (#125, #131 exit check 3).
- Hardware-flagged and N/A repos have rows but do not count against the rate.
- Later milestones ratchet up from the recorded baseline toward the M6 target of 80%.

## Alternatives considered

- A. No threshold, only a report and a baseline: the exit then checks nothing about how many scripts run.
- C. At least 80% on the reduced set (the M6 target, early): too high for M1 shims without per-script fixes.
