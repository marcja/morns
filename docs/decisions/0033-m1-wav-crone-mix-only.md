# 0033. M1 headless WAV holds only the crone and softcut mix

- Status: Proposed (decision by Marc in issue [#134](https://github.com/marcja/morns/issues/134) on 2026-12-18; awaiting acceptance)
- Date: 2026-12-18
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §7 (M1, M2)

## Context

DESIGN §7 M1 says `morns-engine --headless --script awake` "renders audio to WAV". The milestone is "Headless engine, Lua + crone"; engines (SuperCollider) are M2. awake makes its sound only through the PolyPerc engine, so nothing in §7, §9.4 or the ADRs said whether the M1 WAV must contain awake's notes. Marc accepted option A in issue #134.

## Decision

In M1 the headless WAV holds only the crone output: the mixer, softcut and the input monitor. awake loads with the engine-unavailable stub (#118) and renders silent. The M1 exit checks that the WAV exists at the right length and that the screen and inputs work. PolyPerc and SuperCollider audio from awake is verified at the M2 exit. DESIGN §7 is reworded to "renders the crone output to WAV".

## Consequences

- M1 stays on the Lua + crone critical path; #83 and #86 (RT hazards, sclang lifecycle) stay in M2.
- #118 (stub behavior), #123 (awake assertions) and #131 (exit check 1) assert a silent awake WAV, not notes.
- M2's exit ("Engines load") gains the PolyPerc audio check.
- The M1 exit says nothing about whether awake sounds right.

## Alternatives considered

- B. Pull minimal engine loading (the M0 sclang + embedded scsynth path, #69/#70) into M1: awake would play, but it drags #83 and #86 into M1 and adds roughly 3-4 tickets.
- C. Swap the exit script to a no-engine softcut script for the audio criterion, with awake for screen and inputs: needs two scripts for one exit and still leaves awake's audio unchecked until M2.
