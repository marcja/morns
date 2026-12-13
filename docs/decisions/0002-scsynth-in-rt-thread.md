# 0002. scsynth embedded in the engine and run in its audio thread; sclang as a child process

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §4 (D2), §5.6

## Context

61% of community scripts use a SuperCollider engine, and 41% ship their own engine source, so the real sclang must run. scsynth output has to mix with softcut and the crone mixer without extra buffering.

## Decision

Build `libscsynth` with a custom audio driver (no CoreAudio). The engine's audio thread calls the World's block function 64 frames at a time. sclang runs as a separate child process and talks to scsynth over localhost OSC, as on norns.

## Consequences

- scsynth output is sample-synchronous with softcut and the mixer.
- sclang can crash and restart without stopping audio.
- Embedding libscsynth with a custom driver is underdocumented; M0 spikes it.

## Alternatives considered

- scsynth as a separate process with its own audio driver: an extra hop and clock domain.
- Precompiled SynthDefs without sclang: breaks engines that run sclang code in `addCommand` handlers.
