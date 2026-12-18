# 0027. Bench: a metric is NOISY only when its limit is straddled

- Status: Proposed (decision by Marc in issue [#77](https://github.com/marcja/morns/issues/77) on 2026-12-14; awaiting acceptance)
- Date: 2026-12-14
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §9.5

## Context

DESIGN §9.5 and ticket #68 (PR #76) say a bench metric whose spread relative to its median exceeds the noise threshold reads NOISY. NOISY is not a failure and takes precedence over PASS/FAIL. The review of PR #76 found that a median of 150 against a limit of `<= 5` reads NOISY, with `RESULT PASS`.

Under `/goal` benchmarking (`bench/.goal-active`), an agent could turn any FAIL into a PASS by adding variance to its runs. Marc accepted option B in issue #77.

## Decision

A metric reads NOISY only when both hold:

1. its target limit lies inside `[min, max]` of the runs, so the runs disagree on the verdict; and
2. its relative spread exceeds the noise threshold.

Otherwise every run agrees, and the metric reads PASS or FAIL as usual. NOISY stays a non-failure. `bench/bench.py` implements the rule with one test; the DESIGN §9.5 wording is changed in PR #76.

## Consequences

- The intent of NOISY is kept: no verdict on borderline, noisy data.
- The `/goal` loophole is closed: a clear FAIL cannot be hidden by adding variance, because all runs lie on the failing side of the limit.
- A metric with high variance whose runs all pass or all fail now gets a definite verdict, which is correct but may look surprising next to a large spread figure.

## Alternatives considered

- A. NOISY always wins (the ticket as written): simple, but gameable under `/goal`.
- C. NOISY counts as a failure under `/goal` (`bench/.goal-active`) and as a non-failure otherwise: closes the loophole, but the same data gets different verdicts depending on mode, and borderline noise fails a goal run that has done nothing wrong.
