# 0008. Host transport as a norns clock source, default when available

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.7 (D8)

## Context

norns clock sources are internal, MIDI, Link and crow. In a DAW, scripts should follow the host's tempo and transport.

## Decision

Add a `host` clock source (tempo, beat position, play state from the CLAP transport). When the host provides transport, it's the default at load; users and scripts can still switch in PARAMS > CLOCK. Link stays available. Lua-side time stays on the wall clock, as on norns.

## Consequences

- Scripts sync to the DAW without setup.
- A sample-count clock was rejected because sclang Routines use wall time anyway.

## Alternatives considered

- Default to internal clock: every user would have to change it.
