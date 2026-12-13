# 0015. Apple Silicon (arm64) only for v1

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §6 (D15)

## Context

Universal binaries roughly double build time and size, and every bundled dependency (SuperCollider, UGens, cairo) would need both architectures.

## Decision

Build and test arm64 only in v1.

## Consequences

- Faster builds and CI.
- Intel Macs aren't supported.

## Alternatives considered

- Universal from the start: doubled cost for a shrinking user base.
