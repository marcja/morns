# 0027. Final GUI visual design; GUI-SPEC.md is the renderer spec

- Status: Proposed (decided by Marc in the GUI design review on 2026-12-17; Marc flips it to Accepted on merge)
- Supersedes in part: 0018 (the "deliberately plain" v1 renderer; the view model / renderer split stands)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8 (D27); `docs/design/GUI-SPEC.md`

## Context

ADR 0018 fixed the GUI's features and split it into a view model and a renderer, with a plain renderer until Marc restyled it. Marc ran the restyle as a staged design review (directions, refinement, critique) on the "morns plugin window" design canvas and declared it final.

## Decision

`docs/design/GUI-SPEC.md` is the renderer's spec: tokens, layout and resize rules, every component state, interaction, rendering notes and accessibility. In summary:

- One panel: header (`MORNS / script`, MAIDEN), the screen in a recessed bezel, a controls row grouped K1 E1 · K2 K3 E2 E3, and a status band (status, xruns, Option cue, LOG, GRID).
- Silkscreen at 8 and 16 px for UI text (it is drawn on an em/8 grid); JetBrains Mono for the log. Both bundled (SIL OFL).
- One drawer below the status band holds the log or the software grid, one at a time.
- Minimum window: the screen at 3× (428 × 405 closed). The window snaps to whole screen scales; controls never scale.
- Keyboard focus is shown on the window edge; shortcut keys act only with focus.
- The view model gains the fields in GUI-SPEC §10 (focus, Option timer, hover/drag, encoder last-delta timing, latched keys, engine status and failure count, xrun count, one drawer value, grid port).

## Consequences

- The M3 renderer implements GUI-SPEC.md rather than a placeholder look.
- View-model tests cover the §10 additions.
- DESIGN.md §5.8 now says 3× minimum (was 2×).

## Alternatives considered

- Keep the plain renderer for v1: rejected; the design is done and costs no more to build than a placeholder.
- Two other directions (a Fors-like graphic layout with controls beside the screen; a strict module grid): rejected in review in favor of the faceplate direction.
- Grid panel beside the screen: rejected; one drawer below keeps the window narrow next to a DAW.
