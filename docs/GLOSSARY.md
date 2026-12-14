# morns glossary

The language of morns: norns terms as morns uses them, plus the few words morns adds.
One meaning per word. Where norns and morns would collide, the entry says which wins.

## norns runtime

**matron**:
The norns process that runs Lua scripts and owns the screen, controls, clocks and devices; morns runs a port of it inside the engine process.
_Avoid_: Lua engine, interpreter

**weaver**:
matron's C file that registers the `_norns.*` Lua bindings.

**crone**:
The norns audio process: mixer, tape, effects and softcut, mixing in SuperCollider's output; morns runs a port of its DSP inside the engine process.
_Avoid_: mixer (when the whole crone is meant)

**softcut**:
crone's multi-voice sample buffer player and recorder, scripted from Lua.

**script**:
A norns program (a Lua file plus assets) under `dust/code/`, run unmodified by morns.
_Avoid_: app, patch, project

**engine**:
A SuperCollider class (`CroneEngine` subclass) that a script loads by name (`engine.name = "..."`); it exposes commands and polls to Lua.
_Avoid_: using "engine" alone for the morns process; say **engine process**.

**dust**:
The folder holding scripts (`code/`), their data (`data/`) and audio (`audio/`); in morns one dust folder is shared by all instances.

**norns home**:
The fixed home directory path that norns scripts and Lua see; morns maps it onto the user's morns folder.

**PSET**:
A saved set of a script's param values, in norns's PSET text format.
_Avoid_: preset (when the norns format is meant)

**PMAP**:
A mapping from a MIDI CC to a script param, saved per script.
_Avoid_: MIDI learn

**vport**:
A numbered virtual slot a script addresses (16 for MIDI, 4 each for grid and arc), to which a real device is assigned.
_Avoid_: port, device slot

## SuperCollider

**scsynth**:
The SuperCollider synthesis server; a separate process on norns, embedded in the engine process on morns.

**World**:
One running scsynth instance's state; morns calls the World's block function from its RT audio thread.

**sclang**:
The SuperCollider language interpreter; runs as a child process of the engine process and talks to scsynth over OSC.

## morns

**plugin shell**:
The CLAP plugin loaded by the DAW: audio and MIDI I/O, GUI, params and state; it starts and supervises one engine process.
_Avoid_: plugin (when the engine process is included), host

**engine process**:
The `morns-engine` process, one per plugin instance, that runs the matron and crone ports, scsynth and the devices.
_Avoid_: engine (see **engine**), backend, server

**bridge**:
The shared-memory channel between the plugin shell and its engine process: audio, events, params and the screen framebuffer.
_Avoid_: IPC, pipe

**RT audio thread**:
The engine process thread that computes audio, one block at a time, under hard realtime rules.
_Avoid_: audio callback (that is the DAW's thread in the plugin shell)

**overlay**:
morns Lua modules placed ahead of the vendored norns Lua on the search path, replacing or wrapping upstream modules.
_Avoid_: patch, fork

**shim**:
A stand-in for something a script expects from the norns OS (a `jack_*` command, `sudo`, a Linux path) that maps it onto morns or makes it a logged no-op.
_Avoid_: stub (for shims that do real work), mock

**patch**:
A file in `patches/` applied to pinned upstream source at build time.

**hub**:
The on-demand morns app that runs maiden and relays its REPL to one running instance.
_Avoid_: launcher, daemon

**maiden**:
norns's browser-based script editor and REPL; in morns it is run by the hub.
