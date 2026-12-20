# 0035. Clock resumes are frame-addressed: due order, due value, no wait on the driver

- Status: Proposed (decision by Marc in issue [#167](https://github.com/marcja/morns/issues/167) on 2026-12-20; awaiting acceptance)
- Date: 2026-12-20
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.7 (D25); ADR 0025, ADR 0021 (D21), D5

## Context

The Lua clock scheduler runs on the engine's sample counter (ADR 0025). After an xrun, the paced driver catches up by running blocks back to back, about 9 µs apart. The scheduler can't poll inside that burst. A sleep or sync that fell due in the burst was posted 64–320 frames late, and `clock.sleep`/`clock.sync` returned the late counter (#160).

PR #161 first fixed this with a paced hold: before each block, the driver waited up to 20 ms for the scheduler. That makes the real-time driver wait on a lower-priority consumer. In M3 the host's `process()` drives the blocks (D5, D21). A 512-frame host buffer is an 8-block burst on every call, so the hold would fire on most due events and blow the per-call budget. The hold also made only the reported values exact, not the side effects: the coroutine still runs whenever Lua runs.

## Decision

- Each scheduler poll posts the resumes due at it in due-frame order, not slot order. Events with the same due time keep slot order. The order is exact among sleeps and among syncs. Between a sleep and a sync it is approximate, because a sync's due time comes from the tempo now.
- Each resume passes the event's due value, not the counter the poll observed:
  - `clock.sync` gets its snapped target beat.
  - `clock.sleep` gets its deadline.
  - A sleep with no time to wait (`clock.sleep(0)` or less) is due at the next block after the schedule call, and gets that block's time.

  This matches how input events already pass their due frame (input_hook).
- After a clock start, a waiting sync's target is reset to 0, as upstream does, so it resumes at once. It then gets the beat the scheduler saw, snapped down to its own grid (`sync_beat`, offset), never below 0. Later syncs count from that value.
- The driver never waits on the scheduler, and the paced hold is dropped. The `--fast` gate stays, since `--fast` runs at normal priority.
- Side effects still run whenever Lua runs, as on norns. Lua's resume latency is reported, not bounded.

## Consequences

- `clock.sleep` and `clock.sync` return exact values under xruns and catch-up bursts, headless and in the plugin, with no real-time wait. `tests/lua_clock` asserts the exact values, using stalled runs that force catch-up bursts.
- #160's bound ("0 frames late on paced runs") applies to the returned values. It does not apply to when a coroutine's side effects happen.
- **In M3, side effects land later.** Every host `process()` call is a burst of blocks. A coroutine's side effects (notes, MIDI, screen, softcut calls) land up to one host buffer after its due frame, plus Lua's latency. The returned value still names the due frame.
- **The return value departs from upstream:**
  - **Upstream:** `clock.sync` returns the beat its 1 ms poll observed, and `clock.sleep` returns the frame time the poll observed. Both can be up to a poll late.
  - **morns:** returns the due value. That value can trail the current time by the catch-up time plus Lua's latency, so it is not a timestamp of "now". A script that wants "now" must call `clock.get_beats()` or read the counter.
  - **After a clock start:** a sync returns the beat it observed, snapped down to its grid. For the internal clock that is 0, because the start puts the beat at 0 within a tick. Upstream returns the beat it observed, slightly above 0.
  - **Chained sleeps:** each counts from the counter at its schedule call, as upstream does, so a Lua delay accumulates across a chain. Syncs stay on the grid: each later sync counts from the previous target.
  - **Is anything reading the value?** A grep of norns v2.9.4's Lua (`lua/lib/lattice.lua`, `lua/lib/timeline.lua`, `lua/extn/sky`, `lua/core/crow.lua`, `lua/core/clock.lua`, `lua/lib/reflection.lua`) found no code that reads the value `clock.sync` or `clock.sleep` returns. Sky's scheduler calls `method(when)` and discards the result. A script that measures scheduler lateness from the return value sees 0.
- This weakens ADR 0025's "matches upstream semantics" claim for reference-norns diff tests. A script that prints or uses the return value differs from a reference norns by the poll delay. Diff tests should compare side-effect timing, or exclude the returned values.

## Alternatives considered

- **A. Hold only for self-paced drivers** (headless and the idle ticker), with a separate, looser bound for host-driven blocks. That gives two behaviours, and the lateness returns in the plugin in steady state.
- **C. Relax #160's bound** to "within one driver burst" for paced runs with xruns. #160 forbids this.
