# 0004. One plugin, declared as both instrument and audio effect

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.1 (D4)

## Context

norns is both a sound source and an audio processor. Bitwig handles a single plugin declared as instrument and audio effect.

## Decision

Ship one CLAP plugin with features `instrument`, `audio-effect` and `note-effect`, stereo audio in and out, one note port in and one out. No separate fx variant.

## Consequences

- One product to build and test.
- Hosts that hide audio input on instruments may need a workaround; revisit only if a CLAP host we care about has that problem.

## Alternatives considered

- Two variants (instrument / fx): more build and test surface for a problem Bitwig doesn't have.
