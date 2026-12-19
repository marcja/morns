# 0031. GUI input: encoder keys, drag sensitivity, key latching, shortcut hints

- Status: Proposed (decided by Marc in the GUI design review on 2026-12-17; Marc flips it to Accepted on merge)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.8 (D31); `docs/design/GUI-SPEC.md` §6

## Context

norns scripts use chords: two keys together (awake: K1+K2 clears steps), a held key while turning an encoder (K1+E2, the menu's K3+E3 fine adjust) and long presses. A single mouse pointer can't make these. DESIGN.md also listed the encoder keys as "`Q/A` … down/up", which reads as Q = down.

## Decision

- Keyboard: `1` `2` `3` are K1–K3; `Q`/`W`/`E` turn E1–E3 up (+1) and `A`/`S`/`D` down (−1). Key-down and key-up reach the script exactly as typed, so held keys make chords.
- Mouse: drag an encoder vertically, 1 step per 4 pt (16 pt with Shift); scroll also turns it.
- Option-click latches a key (K1–K3, and grid keys as in ADR 0019): key down until it is clicked again. Latches release when the engine restarts, a script loads or the GUI closes.
- Holding Option for 300 ms with no click shows each control's shortcut in place of its label.
- These sensitivities are starting values, to be tuned with real scripts.

## Consequences

- One pointer can play every norns chord and long press; keyboard users get them natively.
- The view model tracks latched keys and the Option timer (GUI-SPEC §10).

## Alternatives considered

- Sticky latch that releases after one action: awkward for K1+E2 with several turns, and unlike the grid's latch.
- Right-click or long-press as "hold": undiscoverable, and Control-click is right-click on macOS.
- A separate HOLD button: adds a control the latch makes unnecessary.
