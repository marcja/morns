# 0030. Software grid UI offers only the 128 layout

- Status: Proposed (decided by Marc in the GUI design review on 2026-12-17; Marc flips it to Accepted on merge)
- Supersedes in part: 0019 (the panel's 64/128/256 size choice)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8a (D30); `docs/design/GUI-SPEC.md` §4.10

## Context

ADR 0019 let the software grid panel switch between 64, 128 and 256. In the design, a 256 grid made the window about 1070 pt tall at the default size, taller than a 14-inch laptop screen with the DAW around it, and the 64 layout added a control for little use.

## Decision

The plugin's software grid is 16 × 8 (128) only, with no size control. Hardware grids of any size still work through serialosc, and the virtual device the tests drive is unchanged apart from its fixed size.

## Consequences

- The grid drawer has no size selector; one layout to build and test.
- Scripts that need a 64 or 256 grid need hardware.

## Alternatives considered

- Keep 64/128/256 with a scrolling or shrunken 256: more UI for a minority of scripts.
