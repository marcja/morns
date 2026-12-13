# 0016. CLAP is the only plugin format

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §1, §5.1 (D16)

## Context

Exposing real script params (ADR 0012) needs a parameter list that can change, which CLAP supports and VST3/AU don't do well. Marc's main host is Bitwig.

## Decision

morns ships only as `morns.clap`. No VST3, AU, AUv3 or clap-wrapper in the build.

## Consequences

- Ableton Live and Logic can't load morns.
- Adding VST3/AU later would need its own fixed-parameter design.

## Alternatives considered

- CLAP + VST3 via clap-wrapper with a 64-slot param bank: wider host support, worse automation experience.
