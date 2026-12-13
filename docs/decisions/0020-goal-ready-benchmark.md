# 0020. A `/goal`-ready performance benchmark with a built-in correctness check

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §9.5 (D20)

## Context

Performance optimization may later be handed to a Claude Code `/goal` session. The goal evaluator judges only what appears in the conversation; it doesn't run commands or read files.

## Decision

`just bench [suite] [--target spec]` measures audio-thread CPU, bridge latency, Lua timing, startup, memory and GUI frame time. Each metric is a median of repeated runs, marked NOISY when the spread is too wide, with per-machine baselines. Every scenario also checks audio and screen output against golden output. Runs end with one `BENCH` line per metric and `BENCH RESULT: PASS/FAIL`. A hook blocks edits to `bench/`, targets, baselines and golden output while a goal is active.

## Consequences

- Optimization can be delegated with a verifiable stop condition.
- An optimization that changes the sound fails.
- Benchmarks also feed the milestone exit gate.

## Alternatives considered

- Ad-hoc profiling only: no stable target for an agent, and no guard against gaming.
