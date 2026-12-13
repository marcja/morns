# 0011. v1 devices: grid/arc, CoreMIDI, crow and maiden

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.9, §5.10 (D11)

## Context

41% of catalog scripts use grid, 59% MIDI, 33% reference crow (often optionally).

## Decision

v1 supports grid/arc through serialosc, direct CoreMIDI devices on ports 2–16 (host MIDI on port 1), crow over USB serial, and maiden through the morns hub (ADR 0017). HID and the computer keyboard as a norns `keyboard` device come after v1.

## Consequences

- Covers the device use of most catalog scripts.
- HID-dependent scripts (about 9) wait.

## Alternatives considered

- grid + MIDI only in v1: crow scripts deferred; rejected by Marc.
