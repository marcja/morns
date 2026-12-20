# 0035. Clock resumes are frame-addressed: due order, due value, no wait on the driver

- Status: Proposed (decision by Marc in issue [#167](https://github.com/marcja/morns/issues/167) on 2026-12-20; awaiting acceptance)
- Date: 2026-12-20
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.7 (D25); ADR 0025, ADR 0021 (D21), D5

## Context

The Lua clock scheduler runs on the engine's sample counter (ADR 0025). After an xrun the paced driver catches up by running blocks back to back, about 9 µs apart. The scheduler cannot poll inside that burst, so a sleep or sync that falls due in it was posted 64–320 frames late, and `clock.sleep`/`clock.sync` returned the late counter (#160). PR #161 first fixed this with a paced hold: before each block the driver waited up to 20 ms for the scheduler. That makes the real-time driver wait on a lower-priority consumer. In M3 the host's `process()` drives blocks (D5, D21), and a 512-frame host buffer is an 8-block burst on every call, so the hold would fire on most due events and blow the per-call budget. The hold also made only the reported values exact, not the side effects: the coroutine still runs whenever Lua runs.

## Decision

- Each scheduler poll posts the resumes due at it in due-frame order, not slot order. Events with the same due time keep slot order.
- Each resume passes the event's due value, not the counter the poll observed: the snapped target beat for `clock.sync`, and the deadline for `clock.sleep`. A sleep with no time to wait (`clock.sleep(0)` or less) is due at the next block after the schedule call, and its value is that block's time. This matches how input events already pass their due frame (input_hook).
- The driver never waits on the scheduler. The paced hold is dropped. The `--fast` gate stays, since `--fast` runs at normal priority.
- Side effects still run whenever Lua runs, as on norns. Lua's resume latency is reported, not bounded.

## Consequences

- `clock.sleep` and `clock.sync` return exact values under xruns and catch-up bursts, headless and in the plugin, with no real-time wait. The same rule carries over to host-driven blocks in M3.
- #160's bound ("0 frames late on paced runs") applies to the returned values, and `tests/lua_clock` asserts it exactly, with stalled runs that force catch-up bursts.
- The returned values differ from upstream in one way. Upstream returns the frame time its 1 ms poll saw, which is up to a poll late. morns returns the due value. A script that measures the scheduler's lateness through the return value sees 0.
- A coroutine resumed after a burst still runs late in wall time, and its sound or output lands then.

## Alternatives considered

- A. Hold the driver only for self-paced drivers (headless and the idle ticker), with a separate, looser bound for host-driven blocks: two behaviours, and the lateness returns in the plugin in steady state.
- C. Relax #160's bound to "within one driver burst" for paced runs with xruns: #160 forbids it.
