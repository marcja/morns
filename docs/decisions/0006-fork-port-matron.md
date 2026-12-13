# 0006. Fork and port matron's C rather than reimplementing the `_norns` API

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.4 (D6)

## Context

Scripts depend on the exact behavior of matron's Lua bindings (`weaver.c`), event queue, clocks, metros and screen. 28 catalog repos call `_norns.*` directly.

## Decision

Fork matron from the v2.9.4 tag. Keep weaver, events, clocks, metros, screen (cairo) and Lua glue. Replace Linux backends (evdev/gpio, udev, ALSA, `clock_nanosleep`, the crone OSC client) behind a `platform/` layer. The vendored norns `lua/` tree stays unmodified; morns changes live in `overlay/lua/`.

## Consequences

- Behavior matches norns by construction.
- Upstream changes can be diffed and merged.
- Linux coupling must be inventoried early (M1).

## Alternatives considered

- Reimplement `_norns` from scratch: every behavior difference becomes a compatibility bug.
