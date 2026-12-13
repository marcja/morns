# 0007. norns v2.9.4 is the baseline; re-pin to 3.x when it's stable

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.4 (D7)

## Context

v2.9.4 (January 2026) is the latest stable release and what community scripts target. v3.0.x (prerelease since May 2026) merges matron and crone into one process; its beta testers report regressions.

## Decision

Pin `third_party/norns` to v2.9.4 for both the Lua tree and the forked C. Track a task to re-pin to 3.x once it leaves prerelease.

## Consequences

- A stable target for compatibility work.
- The overlay-only rule (ADR 0006) keeps the later re-pin tractable.

## Alternatives considered

- v3.0.x now: closer to the morns architecture, but a moving prerelease target.
