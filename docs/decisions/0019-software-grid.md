# 0019. Software grid panel backed by a virtual grid device

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8a (D19)

## Context

Many scripts need a grid; not every user has one. Tests also need to send grid input.

## Decision

The engine exposes a virtual grid device (64/128/256) that scripts can't tell from hardware, assignable to any grid port. The plugin shows it in a collapsible panel: click to press, Option-click to latch, drag to press across keys; held keys are shown by shape as well as brightness. The harness and tests drive the same device.

## Consequences

- Grid scripts are usable without hardware.
- The device is built in M1 (headless) and the panel in M3.
- A software arc can follow the same pattern later.

## Alternatives considered

- No software grid: grid scripts unusable without hardware, and tests need a separate fake.
