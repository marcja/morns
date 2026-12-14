# 0005. Synchronous shared-memory bridge, 64-frame fixed latency, engine always at 48 kHz

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.2 (D5)

## Context

17% of scripts hardcode 48 kHz. scsynth processes fixed 64-frame blocks while hosts use variable block sizes.

## Decision

Each host `process()` writes input and events to shared memory, wakes the engine, and waits up to about 60% of the block period for output. The engine always runs at 48 kHz in 64-frame blocks; the shell resamples when the host rate differs. Reported latency is 64 frames plus resampler delay. A missed deadline outputs silence for that block and increments an xrun counter; it never blocks the DAW.

## Consequences

- Scripts that assume 48 kHz work at any host rate.
- The wake mechanism must be fast and consistent; M0 measures it (target p99 < 100 µs at 128-frame host blocks).
- Fallback if M0 fails: pipelined mode with one extra block of latency.

## Alternatives considered

- Run at the host rate: breaks 60 catalog scripts.
- Always pipelined: an extra block of latency for everyone.
