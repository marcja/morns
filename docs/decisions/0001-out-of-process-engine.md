# 0001. Out-of-process engine, one per plugin instance

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §4 (D1)

## Context

SuperCollider's sclang and scsynth keep process-global state and assume one copy per process. A crash or GC pause in any norns runtime piece would otherwise happen inside the DAW. norns itself runs its runtime as separate processes.

## Decision

Each plugin instance spawns its own `morns-engine` process, which hosts the Lua runtime, the crone audio graph and scsynth, and supervises an sclang child. The plugin shell talks to it only through shared memory (ADR 0005).

## Consequences

- A crash takes down one engine, not the DAW; the shell restarts it and restores state.
- Multiple instances work without global-state collisions.
- Costs: cross-process wake latency on every audio block, and per-instance memory (sclang + scsynth).

## Alternatives considered

- Everything in-process: lowest overhead, but a second instance breaks scsynth, and crashes take down the DAW.
- Hybrid (Lua in-process, SC out): two seams instead of one, for little gain.
