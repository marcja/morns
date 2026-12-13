# 0003. C++ plugin shell on the CLAP SDK and clap-helpers, AppKit GUI

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §4 (D3)

## Context

The engine is C/C++ (matron is C; crone, softcut and SuperCollider are C++; Lua is C). The plugin shell is thin: bridge I/O, GUI, params, state. The GUI is mostly a 128×64 pixel blit plus a few controls.

## Decision

Write the shell in C++ directly against the CLAP SDK (`clap`, `clap-helpers`). The GUI is a plain AppKit `NSView` (Core Graphics for the screen, `NSTextView` for the log/REPL drawer). No JUCE, no clap-wrapper.

## Consequences

- One language and one build system for the whole project.
- No framework license on top of GPL-3.0.
- GUI widgets are hand-built; acceptable given the small UI.

## Alternatives considered

- Rust + nih-plug: a second language and an FFI seam, for no gain here.
- JUCE: AGPLv3-or-commercial, large, CLAP is secondary to it.
