# 0009. Collapsible log/REPL drawer in the plugin window

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8 (D9)

## Context

Debugging scripts inside a DAW needs the engine log and a REPL without opening maiden.

## Decision

The plugin window has a collapsible drawer showing the engine log, a Lua REPL and an sclang REPL.

## Consequences

- Most of maiden's REPL use is covered in the plugin.
- The drawer is part of the GUI view model (ADR 0018).

## Alternatives considered

- Log only via maiden or files: slow to reach during a session.
