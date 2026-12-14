# 0025. Lua clock time base is the engine's 48 kHz sample counter, with an idle ticker

- Status: Accepted (decided by Marc in issue [#30](https://github.com/marcja/morns/issues/30) on 2026-12-14)
- Supersedes in part: 0008 (the "Lua-side time stays on the wall clock" sentence and the rejected sample-count alternative)
- Date: 2026-12-14
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.7 (D25)

## Context

ADR 0008 (D8) says "Lua-side time stays on the wall clock, as on norns" and rejects a sample-count clock because sclang Routines use wall time anyway. The Phase 1 feasibility and compat reviews (F7, S13) found that the premise is wrong:

- In norns v2.9.4 the clock scheduler runs on **JACK frame time**, not wall clock (`matron/src/clock.c:29-31`). `clock_get_system_time()` returns `jack_client_get_current_time()`, a frame counter divided by the sample rate. `clock.sleep`, `clock.sync` and the internal, MIDI and crow sources all run on it. Only `util.time` (`gettimeofday`) and metros (`CLOCK_MONOTONIC`) use the wall clock.
- In morns, frame time only advances when the host calls `process()`. The host stops calling it before `activate`, during the D12 restart cycle, on a deactivated track, or with the audio engine off. A frame-time clock would then freeze, and an `init()` that calls `clock.sleep` would hang.

## Decision

- `clock_get_system_time()` returns the engine's **48 kHz sample counter** divided by 48000, so the Lua clock scheduler runs on frame time as on norns. `util.time` and metros stay on wall time. sclang Routines and scsynth bundle timestamps stay on wall time, as on norns.
- **Idle ticker.** When no `process()` call arrives within a few milliseconds, a free-running engine thread keeps running the audio graph in real time with its output discarded. Time, scsynth, softcut and polls then behave like a norns that is always running.
- The rest of 0008 stands: the `host` clock source, default when the host provides transport, and Link stays available.

## Consequences

- Clock timing is sample-accurate relative to audio and matches upstream semantics, so differential tests on clock-driven scripts are less noisy.
- The engine gains an idle-ticker thread and the handover between it and host-driven `process()` calls. Test: a script that calls `clock.sleep(1)` inside `init()` completes while the shell never calls `process()`.
- Offline bounce must pace to the wall clock (DESIGN §5.12), or frame-time clocks would run faster than metros, `util.time` and sclang.
- The M1 clock port is unblocked.

## Alternatives considered

- B. Keep the wall clock (0008 as written): simpler, and sclang Routines are wall-clock anyway, but timing differs from real norns and differential tests on clock-driven scripts get noisier.
- Sample counter without an idle ticker: clocks freeze whenever the host stops calling `process()`, so `init()` can hang.
