# plugin/

The CLAP plugin shell (`morns.clap`): runs in the DAW process, spawns and monitors one
engine process, and moves audio, MIDI, transport and params across the bridge.
Architecture: DESIGN §5.1, §5.8, §5.11. Terms: docs/GLOSSARY.md.

## Rules

- C++ against the CLAP SDK directly (`clap` + `clap-helpers` from `third_party/`).
  No JUCE, no clap-wrapper, no other plugin formats (ADR 0003, 0016).
- One plugin, declared as both instrument and audio effect (ADR 0004).
- `process()` runs on the host's audio thread: same RT-safety rules as `engine/rt/`
  (see engine/CLAUDE.md). Its only wait is the bridge handshake. The #9 lint covers
  `engine/rt/` only, so this rule stays prose here until a lint is extended to it.
- The bridge protocol lives in `engine/bridge/protocol.h`; include it, don't redefine it.
- GUI is plain AppKit (`NSView`, Core Graphics screen blit, `NSTextView` log/REPL drawer),
  split into a view model and a renderer (ADR 0018). Logic goes in the view model so it
  is testable without a window. Visual design changes need Marc.
- Script params are real CLAP params (ADR 0012). Plugin state stores param values in the
  norns PSET text format.
- The engine process can die. On a lost heartbeat the shell outputs silence, shows "engine
  stopped", respawns the engine process and restores the last state; it never takes the DAW down with it.
- Bundle assembly: everything the engine process needs ships inside `Contents/Resources/`;
  nothing is loaded from Homebrew at runtime.
