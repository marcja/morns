# 0018. Plain visual design for now; GUI split into view model and renderer

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8 (D18)

## Context

Marc will restyle the plugin later so it reads well on a computer screen rather than imitating the hardware. Features and controls are fixed now.

## Decision

The GUI has a view model (framebuffer, encoder/key state, panel state, grid LEDs, log lines) holding all behavior, unit-tested; and a renderer that only draws it and maps input to view-model actions. v1 ships a deliberately plain renderer. The window is resizable via the CLAP gui resize calls.

## Consequences

- A restyle replaces only the renderer.
- Behavior is testable headless.

## Alternatives considered

- Design the final look now: premature; Marc wants to revise it.
