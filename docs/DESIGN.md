# morns — design (v0.6)

Status: **v0.6, all decisions agreed** (v0.6: D14 and D18 agreed; D20 performance benchmark added). Decisions are marked **[AGREED]**, **[PROPOSED]** (recommended, awaiting Marc) or **[OPEN]**. Each agreed decision gets an ADR in `docs/decisions/`. Claude Code must not implement anything that depends on a decision still marked PROPOSED or OPEN.

Companion doc: `docs/HARNESS.md` (how agents build this: context, tickets, feedback loops, guardrails, learning from friction).

Date: 2026-12-13

---

## 1. Goal

Run monome norns scripts, unmodified, inside a DAW on macOS, as a **CLAP plugin. CLAP is the only plugin format morns targets** (D16): no VST3, AU or AUv3, and no clap-wrapper in the build. Success is measured by one number: **the percentage of norns-community catalog scripts that load, run `init()`, and respond to input without errors** (see §9, compatibility harness).

### Non-goals (v1)

- Windows and Linux builds. Keep the code portable where it costs nothing, but don't test or ship them.
- Any format other than CLAP (D16). Ableton Live and Logic can't load morns. Wrapping it for VST3 or AU later would need a separate parameter design (those formats need a fixed parameter list), so it isn't a cheap add-on.
- Running Linux ARM binaries or prebuilt Linux `.scx` UGens that some scripts ship (about 6% of the catalog, §3).
- Wi-Fi, system update, hotspot, and other norns OS-management menus.
- Changing script behavior. Compatibility shims go in the runtime, never in third-party scripts.

## 2. Hard constraints

| Constraint | Consequence |
|---|---|
| norns and SuperCollider are GPL-3.0 | morns is GPL-3.0. It can be published under Dormant Audio, but it can't be closed-source or paid-only with closed code. |
| Scripts are Lua 5.3 | Vendor Lua 5.3.x. Don't use 5.4 (seamstress moved to 5.4; we can't). |
| 61% of scripts need a SuperCollider engine, and 41% ship their own engine source (§3) | Precompiled SynthDefs alone won't work. **sclang must run at runtime**, because engines execute sclang code inside `addCommand` handlers. |
| 17% of scripts hardcode 48 kHz | The internal engine always runs at **48 kHz**. The bridge resamples if the host rate differs. |
| 27% of scripts hardcode `/home/we/...` paths | Paths are translated at the C boundary in Lua, sclang and scsynth (§5.13). |
| sclang/scsynth hold process-global state, and a crash in either would take down the DAW | All norns runtime pieces run **out of process**, one engine process per plugin instance (§4). |
| The bridge needs a timed cross-process wait; macOS has no `sem_timedwait` | **[AGREED] D21: macOS 14.4 is the minimum OS**, for `os_sync_wait_on_address_with_timeout` with the shared flag (§5.2). |

## 3. Evidence: script survey

Shallow clones of all 357 entries in `monome/norns-community/community.json` (350 cloned; 7 URLs were zips, file links or dead). The scanner and raw results are in `tools/survey/`. The patterns are regex heuristics, so treat counts as approximate.

| Dependency | Repos | % of 350 |
|---|---|---|
| `clock.*` | 219 | 63% |
| SuperCollider engine (`engine.name = ...`) | 215 | 61% |
| MIDI | 206 | 59% |
| grid | 143 | 41% |
| ships its own `Engine_*.sc` | 142 | 41% |
| crow | 114 | 33% |
| softcut | 109 | 31% |
| shell commands (`os.execute`, `util.os_capture`, ...) | 104 | 30% |
| hardcoded `/home/we` | 95 | 27% |
| literal 48000 / 48k | 60 | 17% |
| OSC | 47 | 13% |
| PNG display | 39 | 11% |
| arc | 37 | 11% |
| direct `_norns.*` calls | 28 | 8% |
| mods hooks | 23 | 7% |
| ships Linux ELF binaries and/or `.scx`/`.so` | 21 | 6% |
| `sudo`/`apt`/`systemctl`/`amixer`/`nmcli`/`i2c` | 19 | 5% |
| `jack_connect` / `jack_disconnect` via shell | 6 | 2% |

Most-used engines: PolyPerc 36, MollyThePoly 12, PolySub 7, Ack 6, Passersby 6, Glut 5, MxSamples 5, TestSine 5, Thebangs 4, MxSynths 4, Timber 4, KarplusRings 3. 38 repos use only PolyPerc/TestSine/None.

Shell commands by frequency: `mkdir` 123, `jack_connect` 46, `rm` 44, `cp` 36, `jack_disconnect` 30, `cd`, `ls`, `git`, `find`, `touch`, `sudo` 8, `pkill`, `curl`, `wget`, `sox`, `ffmpeg`. The `jack_connect` calls are almost all routing among `crone`, `softcut` and `SuperCollider` ports, for example `jack_connect softcut:output_1 SuperCollider:in_1`.

SuperCollider extension UGens in engine sources: Decimator 31, MoogLadder 8, DFM1 7, Greyhole 6, JPverb 4, Fverb 4, AnalogTape 3, MiRings 3, MiClouds 2, MiPlaits/MiElements/MiVerb 1 each. **sc3-plugins and mi-UGens must be bundled.**

Rough ceiling: about 89% of the catalog without running Linux binaries. Excluding scripts that need crow hardware we haven't implemented yet gives the v1 target (§8).

## 4. Architecture

Prior art checked: schollz/norns-desktop (Docker, Linux-only, browser screen, no grid/MIDI), seamstress (norns-inspired but not compatible, Lua 5.4, no engines), PluginCollider and SuperColliderAU (scsynth inside a plugin, with known multi-instance problems because scsynth assumes one per process). None of these runs norns scripts in a DAW.

norns 3.0 (prerelease since May 2026) merged matron and crone into one process that communicates through shared memory. The engine process here follows the same idea, so it isn't a departure from where upstream is heading.

```
 DAW process                                   morns-engine process (one per plugin instance)
┌──────────────────────────────┐              ┌──────────────────────────────────────────────────┐
│ plugin shell (CLAP)          │  shared mem  │  RT audio thread                                  │
│  • process(): audio + MIDI ──┼─────────────▶│   resample? ▶ crone mixer ▶ scsynth World (64-frame│
│    + transport + params      │◀─────────────┼─   blocks, in-thread) ▶ softcut ▶ fx ▶ out        │
│  • GUI: screen blit, encoders│  framebuffer │                                                   │
│    keys, log/REPL drawer     │◀─────────────┼─ Lua thread (matron port: weaver, events, menus)  │
│  • state save/restore        │  event rings │  clock/metro threads    device threads (grid/arc/ │
│  • spawns/monitors engine    │◀────────────▶│                          crow/CoreMIDI/OSC/HID)   │
└──────────────────────────────┘              │        ▲ OSC (localhost, per-instance ports)       │
                                              │  sclang child process ◀──▶ embedded scsynth (OSC)│
                                              └──────────────────────────────────────────────────┘
```

**[AGREED] D1. Out-of-process engine, one per plugin instance.** In-process would save a few microseconds of IPC. It would also mean one sclang/scsynth per DAW process (so a second instance breaks), GC pauses and crashes inside the DAW, and global-state bugs across instances. norns itself runs these as separate processes.

**[AGREED] D2. scsynth is embedded in the engine process and runs inside the RT audio thread.** Build `libscsynth` with a custom audio driver that has no CoreAudio; the engine calls the World's block function 64 frames at a time. scsynth output is then sample-synchronous with softcut and the mixer, with no extra buffering. sclang stays a separate child process, as on norns. It isn't realtime, and that lets it be restarted on its own.

**D3. Plugin shell language and framework.** Language: **C++ [AGREED]**. The whole project is then one language and one build system, since the engine is C/C++ anyway (matron is C, crone/softcut and SuperCollider are C++, Lua is C).
Framework **[AGREED]**: write against the CLAP SDK directly (`clap` + `clap-helpers`), with a plain AppKit `NSView` GUI (Core Graphics blit for the screen, `NSTextView` for the log/REPL drawer). No clap-wrapper in v1 (D16). JUCE isn't recommended: it's AGPLv3 or commercial, it's a large framework for a GUI that is mostly a 128×64 pixel blit, and CLAP is its secondary format rather than its native one.

## 5. Components

### 5.1 Plugin shell

- Format: **CLAP only [AGREED] D16.** CLAP features: `instrument`, `audio-effect`, `note-effect`. Stereo audio in, stereo audio out, one note/MIDI in port, one note/MIDI out port.
- CLAP extensions used: `audio-ports`, `note-ports`, `params`, `state`, `latency`, `gui` (cocoa), `timer-support`, `render` (declare a hard realtime requirement so the host bounces in realtime, §5.12), and `remote-controls` (norns PARAMS pages as Bitwig remote-control pages of 8).
- **[AGREED] D4. One plugin, declared as both instrument and audio effect.** No separate fx variant.
- Responsibilities: bridge I/O, spawn and supervise the engine, GUI, host parameters (§5.11), state (§5.12), latency reporting.
- If the engine dies (heartbeat lost): output silence, show "engine stopped — restarting" on the screen, respawn, and restore the last state.

### 5.2 Bridge (shared memory)

One shared-memory region per instance, created by the plugin. Its name includes the instance UUID, which is passed to the engine on the command line. Contents:

- Header: protocol version, sample rates, block size, engine state (`booting`, `ready`, `crashed`), heartbeat counter.
- Audio: SPSC float rings for input and output (2 channels each, 48 kHz side).
- Event rings (SPSC, timestamped in frames): MIDI in, MIDI out, transport (tempo, beat position, playing, time signature), host param changes, param feedback, UI input (enc/key/mouse/keyboard), log lines.
- Framebuffer: 128×64 bytes (4-bit levels stored in 8 bits) with a sequence counter. The GUI reads it lock-free.

Sync model **[AGREED] D5**: synchronous handoff with fixed internal latency. In each host `process()`, the shell writes N input frames and events, wakes the engine, and waits up to a budget (about 60% of the block period) for N output frames. The engine always works in 64-frame blocks, so the shell reports **64 frames + resampler delay** as plugin latency and the host compensates. If the engine misses the deadline, that block is silent and an xrun counter increments; it doesn't block the DAW.

**[AGREED] D21** (supersedes D5 in part): synchronous is the default, plus a **user-selectable pipelined mode** that adds one engine block of latency, reported to the host. The synchronous wait budget is configurable (default about 35% of the block period). Pipelined mode is auto-selected when two or more instances run or the host buffer is ≤ 64 frames. The timed wait uses `os_sync_wait_on_address_with_timeout` (macOS 14.4+). The `bridge` bench adds a "2 instances in series" scenario.

Spike before committing (M0): cross-process wake mechanism (POSIX named semaphore vs `os_sync_wait_on_address` with shared flag on macOS 14.4+ vs bounded spin). Also make the engine RT thread a time-constraint thread, and join the host audio workgroup where the format exposes one.

Resampling: if the host rate isn't 48 kHz, the shell resamples in both directions with a fixed-latency polyphase resampler, and that latency is included in the reported latency.

### 5.3 Engine process threads

| Thread | Job | Realtime? |
|---|---|---|
| Audio | bridge → crone mixer → scsynth World → softcut → fx → bridge | yes |
| Lua | matron event loop. Every Lua callback runs here and only here, as on norns. | no |
| Clock / metro | Schedule clock coroutines and metros, post events to Lua | no, high priority |
| Devices | serialosc OSC, crow serial, CoreMIDI, HID, OSC server | no |
| Screen | runs on the Lua thread (cairo); copies to the framebuffer on `screen.update()` | no |
| sclang | child process | no |

### 5.4 Lua runtime (matron port)

**[AGREED] D6. Fork and port matron's C. Don't reimplement the `_norns` API from scratch.** Keep `weaver.c` (the Lua bindings), the event queue, clocks, metros, the screen (cairo) and the Lua glue. Replace the Linux backends behind a `platform/` layer: evdev/gpio (hardware keys and encoders) → UI events from the bridge; udev device discovery → serialosc + CoreMIDI + IOKit; ALSA MIDI → bridge + CoreMIDI; `clock_nanosleep` and other Linux-isms → macOS equivalents; the crone OSC client (`oracle`) → direct calls into the in-process crone port.

Lua source tree: vendor upstream `lua/` (core + lib) unmodified from a pinned tag. Changes go in an **overlay directory** (`overlay/lua/`) placed earlier on `package.path`. The overlay holds:
- the host clock source (§5.7)
- the hook that reports param add/remove/hide/value changes to the plugin shell (§5.11)
- removal or no-op of menus that don't apply (Wi-Fi, update, sleep, battery)
- path and shell shims (§5.13)

**[AGREED] D7. norns baseline: v2.9.4.** Lua and C are both taken from the v2.9.4 tag (latest stable, Jan 2026), the version the community scripts were written against. Tracked task: re-pin to 3.x once it leaves prerelease. 3.0's matron/crone merge is closer to our design, but its beta testers report regressions (softcut polls, waveform rendering).

### 5.5 Audio graph (crone port)

Reuse crone's softcut library (portable C++) and mixer DSP: input monitor, engine level, softcut level/send, tape record and playback, reverb and compressor. Drop crone's JACK client and drive the mixer from the engine's audio callback. Port names are kept internally (`crone:*`, `softcut:*`, `SuperCollider:*`) so the `jack_connect` shim (§5.13) can map them onto routing switches.

Tape recordings go to `dust/audio/tape/`, as on norns.

### 5.6 SuperCollider

- Build SuperCollider from source, at the same minor version as the norns image (**to verify in M0**). Build `libscsynth` and `sclang` as arm64 binaries.
- Bundle sc3-plugins and mi-UGens built for macOS, plus norns' SC class extensions (`Crone`, `CroneEngine`, poll infrastructure) from the pinned norns tag.
- sclang class library path: bundled SC classes + norns classes + every `dust/code/**/lib/*.sc`. This matches norns, including its known failure mode: one broken engine or duplicate class name breaks class library compilation for all scripts. Report such failures clearly on the screen and in the log.
- Each instance gets unique ports (sclang lang port, scsynth UDP port, matron↔sclang ports), allocated from a range and recorded in the shm header.
- Boot time: sclang compiles the class library on every start (seconds). The plugin shows a boot screen and outputs silence until `ready`.

### 5.7 Time and clocks

- Add a **`host` clock source** to the existing norns clock sources (internal, MIDI, Link, crow): tempo, beat position and play state from the host transport. **[AGREED] D8:** when the plugin loads and the host provides transport, the default clock source is `host`. A script or user can still switch to another source in PARAMS > CLOCK.
- Keep Ableton Link (license is compatible with GPL).
- Lua-side time (`util.time`, metros, `clock.sleep`) uses the wall clock, as on norns. Using a sample-count clock instead would cover only part of the system, because sclang Routines use wall time, so it isn't worth doing.

### 5.8 Screen and controls (GUI)

**Functionality [AGREED]; [AGREED] D18: plain visual design for now, restyled later.** The features and controls below are fixed. The look starts simple and Marc will revise it later so it reads well on a computer screen rather than imitating the hardware. To keep that cheap, the GUI is split into:
- a **view model** (screen framebuffer, encoder/key state, panel open/closed state, grid LED levels, log lines) that holds all behavior and is unit-tested, and
- a **renderer** that only draws the view model and turns mouse/keyboard input into view-model actions.

A restyle replaces the renderer and leaves the view model and its tests alone. Until D18 is settled, the renderer is deliberately plain.

Features:
- **Screen:** the script's 128×64, 16-level framebuffer, scaled to fit the available space while keeping its 2:1 aspect. Integer scale factors when they fit, nearest-neighbor scaling otherwise; never blurred.
- **Controls:** 3 encoders and 3 keys. Mouse: drag or scroll on an encoder, hold Shift for fine steps, click for keys. Keyboard shortcuts (when the GUI has focus): `1 2 3` for K1–K3; `Q/A`, `W/S`, `E/D` for E1–E3 down/up.
- **Menus:** the norns menu system (SELECT, PARAMS, SYSTEM) is Lua and comes with the vendored tree, so script selection needs no extra UI.
- **[AGREED] D9. Log/REPL drawer:** collapsible; engine log + Lua REPL + sclang REPL.
- **Software grid panel (§5.8a):** collapsible.
- **Resizable window [AGREED]:** implement the CLAP `gui` resize calls (`can_resize` returns true, `get_resize_hints`, `adjust_size`, `set_size`). The minimum size fits the screen at ×2 plus the controls. Opening a panel (log drawer, software grid) grows the window when the host allows it, and otherwise takes space from the screen area. Window size and open/closed panels are saved in plugin state.

### 5.8a Software grid

**[AGREED] D19. A software grid, shown as a collapsible panel in the plugin window.**
- The engine exposes it as a **virtual grid device**, registered like a serialosc grid and assignable to any of the 4 norns grid ports from SYSTEM > DEVICES > GRID. Scripts can't tell it from hardware. By default it takes port 1 when no hardware grid has claimed port 1.
- Size: 64 (8×8), 128 (16×8) or 256 (16×16), chosen in the panel, since scripts read `g.cols` / `g.rows`. Default 128.
- LEDs: 16 levels, drawn as brightness. Held keys are shown by **shape as well as brightness** (for example, an outline ring), so key state never depends on brightness alone.
- Input: click = press, release = release. Many grid gestures need two keys held at once, so **Option-click latches** a key down until it's clicked again, and **dragging** presses each key it passes over.
- Rotation and intensity behave as on a hardware grid (`g:rotation()`, `g:intensity()`).
- The compatibility harness and tests use the same virtual device to send grid input (§9). So the device is built in M1 with the headless engine; the GUI panel comes with the plugin shell in M3.
- Not in v1: a software arc. It can be added later on the same pattern.

### 5.9 MIDI

- Host MIDI in → virtual norns MIDI device "host", assigned to port 1 by default. Script MIDI out on that device → host MIDI out (CLAP note-out).
- **[AGREED, part of D11]** Direct CoreMIDI device access (ports 2–16), so scripts can talk to hardware controllers and synths the way they do on norns. CoreMIDI allows multiple clients, so the DAW and morns can both open a device.

### 5.10 Devices

- **grid / arc**: through serialosc's OSC protocol (monome's macOS installer), the same way seamstress does it. libmonome/udev isn't used. norns' SYSTEM > DEVICES pages still assign devices to ports.
- **Multi-instance device ownership**: two instances can't both drive the same grid. **[AGREED] D10:** a small shared registry (a file under the morns support folder, protected with `flock`) records which instance owns which serial number. A device goes to the first instance that claims it, and the user can move it from the DEVICES page.
- **crow**: USB serial (`/dev/cu.usbmodem*`). Port matron's crow device code (termios is portable).
- **HID**: IOKit HID → norns hid events. Low priority (9 scripts).
- **OSC**: the norns OSC server normally listens on 10111. Instance *n* uses 10111 + *n* and shows its port in SYSTEM.

**[AGREED] D11. v1 device scope: grid/arc, CoreMIDI devices, crow, and maiden.** HID and the computer keyboard as a norns `keyboard` device come after v1.

### 5.10a maiden and the companion app

**[AGREED] D17. maiden runs in a separate on-demand app ("morns hub"), not inside the plugin.** The hub is a script manager you open when you want it and quit when you're done. It is not a login item and doesn't need to be running for morns to work.

The hub does two things:
- **maiden.** While the hub is open, it runs the bundled maiden server (Go, built for arm64) on `localhost:5000`, pointed at the morns dust folder, and opens it in the browser. Quitting the hub stops maiden.
- **Console relay.** maiden's REPL websocket ports forward to one running morns instance. By default that's the instance whose GUI was focused last. A small window or menu in the hub lists running instances and lets you pick one.

Instance discovery uses files, not a socket, so instances don't need to know whether the hub is running:
- each instance writes `~/Library/Application Support/morns/instances/<uuid>.json` (pid, script name, Lua and sclang REPL ports, last-focused timestamp) and deletes it on exit
- the hub reads that folder, ignores files whose pid is dead, and watches for changes
- the plugin GUI's "Open maiden" button launches the hub

Not in the hub: device ownership (D10 stays a file-lock registry in the plugin), port allocation, or anything else the plugin needs in order to run.

To verify in M4: whether maiden accepts a configurable data directory instead of `/home/we/dust`; if not, carry a small patch.

### 5.11 Parameters and host automation

norns params are created dynamically by each script. CLAP allows the parameter list to change, with a host restart when params are added or removed.

**[AGREED] D12. Automation model: expose each script's real params as CLAP params.**
- Each norns param becomes a CLAP param with its real name, range, stepped/enum flag and unit text. Its param group becomes the CLAP `module` path, so the host shows params grouped the way the norns PARAMS menu does.
- Param IDs are stable hashes of (script name, norns param id). Removed params are cleared with `clap_host_params.clear(..., CLAP_PARAM_CLEAR_ALL)`.
- Loading a script adds and removes params, which CLAP only allows while the plugin is deactivated. The shell calls `host->restart()`, waits for `deactivate()`, rescans with `CLAP_PARAM_RESCAN_ALL`, and reactivates. This adds no new interruption: loading a script already means silence while sclang boots.
- `params:hide()` / `params:show()` map to `CLAP_PARAM_IS_HIDDEN` and take effect immediately (`CLAP_PARAM_RESCAN_INFO`). Params a script creates after `init()`, or controlspec range changes, need the full restart cycle; the shell batches them.
- Script-side changes are sent back to the host as param value events.

Rejected alternative: a fixed bank of 64 generic slots with a HOST MAP mode. It was only needed for VST3.

### 5.12 State, presets and the dust folder

- **[AGREED] D13. One shared dust folder** for all instances at `~/Documents/morns/dust/` (`code/`, `data/`, `audio/`), because users edit and install scripts there by hand. The virtual norns home `/home/we` maps to `~/Documents/morns/`.
- Plugin state (saved in the DAW project): morns version, script path, full param values (norns PSET text format), clock source, device assignments, GUI scale. Restoring state loads the script, then applies the PSET.
- Not saved in the project: softcut buffer contents and the script's own files in `dust/data/`. This matches norns, but it means a project won't fully restore on another machine that doesn't have the same dust folder.
- **[AGREED] D14. Softcut buffers: not saved in v1; an opt-in setting after v1.**
  - v1: no buffer saving. Scripts that care already save their own files (for example with `softcut.buffer_write_*`), as they do on norns.
  - After v1: a per-instance "Save audio with project" setting, off by default. When on, the plugin state includes only the buffer regions written since the script loaded (tracked as dirty ranges), FLAC-compressed. Full buffers are up to about 128 MB raw (2 × 2^24 float samples), which would make every project save slow.
  - Stored inside the CLAP state, not in a sidecar file, so the DAW's "collect and save" and project copies keep it.
  - The only v1 requirement: the engine tracks which buffer ranges have been written and can read buffer contents from outside the audio thread. The feature can then be added later without reworking softcut.
- Offline bounce: hosts may call `process()` faster than realtime. The CLAP `render` extension lets the plugin declare a hard realtime requirement, which asks the host to bounce in realtime. If a host renders offline anyway, the shell waits for the engine in every block, so the bounce still runs at roughly realtime speed. Wall-clock-driven scripts stay correct; the bounce isn't faster than realtime.

### 5.13 Compatibility shims

**[AGREED] D23.** Lua and sclang always see `/home/we/...` (`os.getenv("HOME")` and `Platform.userHomeDir` return `/home/we`). Translation is one layer at the libc boundary: the engine and sclang link an interposer for `open`/`fopen`/`stat`/`opendir`/`access`/`rename`/`unlink`/`mkdir`/`realpath`/`glob` and similar calls, which calls `morns_path_translate()` and reverse-translates returned paths. Child shells get `HOME=<real root>` and rewritten command strings. GNU coreutils and findutils (and GNU sed) arm64 builds are bundled in `shims/`. This replaces the per-entry-point list below.

Path translation in **one C function, `morns_path_translate()`**, called from:
- Lua's `io`/`os` file functions (patched in our vendored Lua build), `loadfile`/`dofile`, and the norns `util` file helpers
- sclang file primitives (`File`, `SoundFile`, `PathName`) — small patch in our SC build
- scsynth buffer and disk I/O (`b_read`, `b_allocRead`, `b_write`, DiskIn cueing) — small patch in our SC build
- shell command strings, before they're passed to `/bin/sh`

Shell commands:
- `PATH` is prefixed with a morns `shims/` directory.
- `jack_connect` / `jack_disconnect` / `jack_lsp` shims send routing changes to the engine over a local socket and map known port names onto crone routing switches.
- `sudo`, `systemctl`, `amixer`, `nmcli`: no-op shims that log a warning.
- Every shell command a script runs is logged to a compat log, which the harness (§9) reads to find GNU-vs-BSD flag failures (`stat -c`, `find -printf`, `sed -i`).

**[AGREED] D22.** `_norns.platform()` returns a **new integer value** (the next free id), not a string, so numeric comparisons keep working. The overlay exposes `norns.is_morns`.

## 6. Repository layout and build

```
morns/
  docs/DESIGN.md              this file
  docs/decisions/             ADRs, one per agreed decision
  docs/research/              script survey results
  third_party/                git submodules pinned to tags:
                              norns, supercollider, sc3-plugins, mi-UGens, lua 5.3, link, liblo
  engine/                     C/C++, CMake → morns-engine
    platform/  matron/  crone/  sc_host/  bridge/  devices/
  overlay/lua/                morns Lua overlay (host clock, param hooks, shims)
  shims/                      jack_* and no-op shell shims
  plugin/                     C++ CLAP shell (clap + clap-helpers, AppKit GUI)
  hub/                        on-demand script manager app: maiden + console relay (D17)
  tools/survey/               catalog scanner (exists)
  tools/compat-harness/       §9
  tests/
```

- Build: CMake for engine, SuperCollider and dependencies (cairo, liblo and libsndfile built static or bundled with fixed install names, not taken from Homebrew at runtime). The plugin build then assembles `morns.clap`, with `morns-engine`, sclang, the SC class libraries, UGens, norns Lua and fonts inside `Contents/Resources/`.
- Architecture: **[AGREED] D15** arm64 only for v1. Universal binaries roughly double build time and size, and are only worth it if Intel Macs matter.
- Signing: ad-hoc signing for local use in v1. Developer ID signing and notarization (helper, sclang, every `.scx`) only if morns is distributed.

## 7. Milestones

Each milestone ends with something runnable and a measurable exit criterion.

| # | Milestone | Exit criterion |
|---|---|---|
| H0 | Agent harness | Repo scaffold, dependency cache, `just` commands, CLAUDE.md files, ADRs, hooks, CI, reference-norns Docker image, M0 tickets. See `docs/HARNESS.md` §10. |
| M0 | Spikes | (a) libscsynth with a custom driver, driven 64 frames at a time from a C harness, plays PolyPerc via sclang. (b) Cross-process wake latency measured. Pick a mechanism: p99 under 100 µs at 128-frame host blocks. (c) Confirm the SC version used on norns. |
| M1 | Headless engine, Lua + crone | `morns-engine --headless --script awake` runs, writes the screen to PNG every N ms, renders audio to WAV. Virtual grid device works, driven from tests. Scripts with no engine (39% of catalog) are runnable. |
| M2 | SuperCollider | Engines load. `engine.*` commands and polls work. `jack_connect` shim works. Catalog scripts using PolyPerc, MollyThePoly and Timber pass the harness. |
| M3 | Plugin shell | Loads in Bitwig as CLAP. Audio, MIDI in/out, host clock, resizable GUI with screen, controls, log drawer and software grid panel, save/restore state. Passes `clap-validator` and our CLAP test host. |
| M4 | Devices and maiden | grid/arc via serialosc. CoreMIDI. crow over USB serial. Multi-instance device ownership. morns hub with maiden + REPL proxy, tested with two instances running. |
| M5 | Automation and robustness | Real CLAP params with restart-on-script-load, engine crash recovery, offline bounce, two or more instances running together. |
| M6 | Compatibility push | Iterate the harness against the full catalog. Fix the top failure causes. Target: **≥ 80% of catalog repos pass** (excluding the 6% with Linux binaries). |

## 8. Compatibility tiers

- **Tier 1 (v1 target):** Lua + softcut + bundled or script-shipped engines + MIDI + grid/arc.
- **Tier 2:** scripts using portable shell commands, crow, HID, PNG, OSC.
- **Tier 3 (unsupported v1):** scripts shipping Linux ELF binaries or `.scx` (21 repos), and scripts that require `sudo`, package installs, or system services. A later "compat pack" could rebuild the most popular ones (mostly schollz's scripts, which use Go helpers and custom UGens).

## 9. Testing and validation

Two questions drive the strategy: **does morns behave like a real norns**, and **is it safe to run inside a DAW**. Every layer below answers one of them. Everything except the manual checklist runs headless, so agents can run it without a DAW or hardware.

### 9.1 Reference oracle: real norns in Docker

Build a Docker image of upstream norns **v2.9.4** on Linux, starting from the existing schollz/norns-desktop and winder/norns-dev work. It runs in CI on a Linux runner and is the ground truth for **differential tests**: the same script and the same input sequence run on reference norns and on morns, and the outputs are compared.
- **Screen:** PNG snapshots via `_norns.screen_export_png` (already in the norns API). Both sides render with cairo and the same fonts, so the comparison is pixel-exact, with a small allow-list for known differences.
- **Lua-visible behavior:** a JSON-lines trace of callbacks fired, param values, and MIDI/grid/OSC output, diffed between the two.
- **Audio:** sample-exact for deterministic paths (softcut, mixer, deterministic SynthDefs). For engines with noise or free-running oscillators, compare features instead (RMS envelope per 10 ms, spectral centroid, onset times) within tolerances.

If Marc has a norns or norns shield, it can serve as a second reference for spot checks. CI never depends on it.

### 9.2 Test layers

| Layer | What it checks | Tooling | When it runs |
|---|---|---|---|
| Unit (C/C++) | Ring buffers, shm protocol, path translation, param ID hashing, GUI view model, resampler | Catch2 | Every build (seconds) |
| Unit (Lua) | Overlay modules (host clock, param hooks, shims); upstream norns Lua tests from `third_party/norns/tests` | upstream's runner, or busted | Every build |
| RT safety | No allocation, locks, Objective-C or blocking syscalls on the audio thread | Audio-thread functions annotated `[[clang::nonblocking]]`; a RealtimeSanitizer build (`-fsanitize=realtime`, LLVM 20+; use Homebrew LLVM if Apple clang lacks it; verify in H0); ASan/UBSan and TSan builds | Every PR |
| Bridge timing | Wake latency, xruns under CPU load, host block sizes 32–2048, host rates 44.1/48/96 kHz | Bench tool that plays the host side of the bridge, plus a CPU-load generator | Every PR (short); nightly (long) |
| Engine integration | Headless engine boots, loads scripts, survives an sclang crash and restart, shuts down cleanly | Headless engine + scripted inputs | Every PR |
| Differential | morns vs reference norns (§9.1) on a curated set of about 30 scripts covering softcut, each common engine, clocks, grid, MIDI, PNG and params | Docker reference + headless morns | Every PR (curated set); nightly (larger set) |
| Plugin conformance | CLAP spec compliance, state round-trip, param rescan cycle, activate/deactivate, threading rules, reported latency, GUI resize | `clap-validator`, plus a small CLAP test host of our own that loads `morns.clap`, plays audio and MIDI, saves and restores state, switches scripts and resizes the GUI | Every PR |
| Compatibility sweep | Whole catalog (§9.3) | compat harness | Nightly |
| Soak | 2+ instances for 8 hours: memory growth, xruns, leaked processes, shm regions and file descriptors | headless engine + CLAP test host; `leaks`, `vmmap` | Weekly and before milestone exits |
| Manual (DAW + hardware) | Bitwig session use, real grid/arc/crow, GUI feel | Written checklist per milestone | Milestone exits only |

Automated tests replace hardware with fakes: a fake serialosc (OSC on localhost) for grid/arc, a pseudo-terminal that speaks the crow protocol, and virtual CoreMIDI ports.

### 9.3 Compatibility harness (the north-star metric)

`tools/compat-harness` runs the headless engine against every catalog script:
1. Install the script into its own scratch dust folder, so a broken engine can't affect the next script.
2. Boot, select the script, wait for `init()`.
3. Send a fixed input sequence: encoder turns, key presses, MIDI notes, presses on the virtual grid.
4. Record Lua errors, sclang errors, shell commands run, unknown `_norns` calls, silent audio, and a screen PNG after each step.
5. Write `compat-report.json` and an HTML report: one row per script with pass/fail, first error, tier, failure category, and the change since the previous run.

A script **passes** when `init()` completes, no Lua or sclang errors occur during the input sequence, the screen isn't blank, and audio isn't silent (for scripts that make sound). The harness groups failures by root cause, and each group becomes a ticket. Every compatibility fix names the scripts it unblocks. The nightly run fails if a previously passing script regresses.

### 9.4 Milestone exit gate

A milestone exits only when its exit criterion in §7 is met, every layer that applies to it is green, the compatibility pass rate hasn't dropped, no benchmark has regressed beyond its noise band (§9.5), the soak run is clean, and Marc has signed off on the manual checklist.

### 9.5 Performance benchmark (`/goal`-ready)

**[AGREED] D20. A performance benchmark suite that a Claude Code `/goal` session can optimize against.** It isn't an optimization plan; it's the measuring stick, so optimization can be handed to an agent later if it's needed.

How `/goal` constrains the design: the goal evaluator is a separate model that judges the condition **only from what appears in the conversation**. It doesn't run commands or read files. So the benchmark must print its own verdict, in a form that is unambiguous when read from a transcript.

**Command:** `just bench [suite] [--target <spec>]`. Suites: `rt`, `bridge`, `lua`, `startup`, `memory`, `gui`, `all`.

**What it measures**

| Suite | Metric | Scenarios |
|---|---|---|
| `rt` | Audio-thread CPU time per 64-frame block (median, p99, max), as % of the 1.333 ms real-time budget at 48 kHz | idle; 6 softcut voices; PolyPerc 16 notes; MollyThePoly 8 voices; Timber 8 voices; mixer + reverb + compressor; all at once |
| `bridge` | Wake round-trip latency (p50, p99, max); xruns per 10,000 blocks under CPU load | host blocks 32, 64, 128, 512; 44.1/48/96 kHz (resampler on/off) |
| `lua` | Event dispatch latency; `redraw()` time (cairo + framebuffer copy); `clock.sync` jitter | awake, a softcut-heavy script, a grid-heavy script |
| `startup` | Engine spawn to `ready`; sclang class-library compile; script load to `init()` done | no engine; PolyPerc; a script with its own engine |
| `memory` | RSS per instance (engine + sclang) | idle; after loading each `startup` scenario |
| `gui` | Renderer frame time; view-model update time | window at minimum, default and large sizes, panels open (from M3) |

The `rt` suite runs the engine headless and as fast as possible, measuring thread CPU time per block, so results don't depend on real-time pacing.

**Keeping results trustworthy**
- Each metric is the median of N repeated runs (default 7). The tool reports the spread and marks a metric **NOISY** when the spread exceeds a threshold, rather than reporting a pass or fail it can't support.
- Results depend on the machine, so baselines are stored per machine: `bench/baselines/<machine-id>.json` (chip, core count, macOS version). Targets can be absolute ("p99 ≤ 25% of budget") or relative to the baseline ("median ≥ 20% lower than baseline").
- **Correctness check built in.** Every scenario also renders its audio and screen output and compares it to the golden output (same rules as the differential tests, §9.1). An optimization that changes the sound or the screen fails the benchmark, however fast it is.
- Full results go to `bench/results/<git-sha>-<machine-id>.json` for history and charts.

**Output format (what the `/goal` evaluator reads).** The last lines of every run are always:

```
BENCH rt.polyperc16.p99_pct      = 18.4   target <= 15.0   FAIL   (baseline 21.0, spread 0.6)
BENCH rt.softcut6.median_pct     =  6.1   target <= 8.0    PASS   (baseline 6.3, spread 0.2)
BENCH correctness                 = all 7 scenarios match golden output   PASS
BENCH RESULT: FAIL (1 of 2 targets failed; 0 noisy; correctness PASS)
```

**Guarding against gaming.** While a performance goal runs, a hook blocks edits to `bench/`, the golden outputs, the target specs, and the baselines. The agent can only make the number move by changing the code being measured.

**Example goal** (stored as a template in `bench/goals/`):

```
/goal `just bench rt --target bench/targets/rt-v1.json` prints "BENCH RESULT: PASS"
with correctness PASS and no NOISY metrics; `just check` exits 0; `just compat --curated`
passes at least as many scripts as before; no files under bench/, third_party/ or
tests/golden/ are modified; or stop after 30 turns
```

**When it's built:** the `bridge` suite comes out of the M0 spike; `rt`, `lua`, `startup` and `memory` in M1–M2; `gui` in M3. Baselines are recorded at each milestone exit, so regressions show up in the milestone gate (§9.4) even when nobody is optimizing.

## 10. Risks

| Risk | Mitigation |
|---|---|
| Cross-process wake jitter causes xruns at small host buffers | M0 spike before building on it. Fallback: pipelined mode with one extra block of latency, reported to the host. |
| libscsynth custom-driver embedding is underdocumented | SuperColliderAU and PluginCollider show it can work. Spike it in M0. |
| sclang boot time per instance (seconds) and memory (~100–200 MB) | Accept for v1. Show a boot screen. Could share one compiled class library cache later. |
| matron C has more Linux coupling than expected | `platform/` layer. Grep for Linux headers in M1 and list what needs porting before starting. |
| One bad `.sc` file in dust breaks every engine (norns behavior) | Clear error screen. The harness isolates scripts in scratch dust folders. Optional "safe mode" that only compiles the selected script's `lib/`. |
| Upstream norns 3.x diverges | Lua overlay instead of edits. Pinned submodules. Periodic re-pin task. |
| GPL obligations | Publish source with every binary release. |

## 11. Decision log

| ID | Decision | Status |
|---|---|---|
| D1 | Out-of-process engine, one per instance | AGREED |
| D2 | scsynth embedded and run in the engine's RT thread; sclang as a child process | AGREED |
| D3 | C++ shell on the CLAP SDK + clap-helpers, AppKit GUI, no JUCE, no clap-wrapper | AGREED |
| D4 | One plugin, declared as instrument and audio effect | AGREED |
| D5 | Synchronous bridge with 64-frame fixed latency; engine always at 48 kHz | AGREED |
| D6 | Fork and port matron C rather than reimplement `_norns` | AGREED |
| D7 | norns baseline v2.9.4, re-pin to 3.x when stable | AGREED |
| D8 | Host transport as a new clock source, default when available | AGREED |
| D9 | Log/REPL drawer in the GUI | AGREED |
| D10 | File-lock registry for device ownership across instances | AGREED |
| D11 | v1 devices: grid/arc, CoreMIDI, crow, maiden (HID later) | AGREED |
| D12 | Script params exposed as real CLAP params | AGREED |
| D13 | Shared dust at `~/Documents/morns/dust`, `/home/we` → `~/Documents/morns` | AGREED |
| D14 | Softcut buffers not saved in v1; opt-in, dirty-region, FLAC-in-CLAP-state after v1 | AGREED |
| D15 | arm64 only for v1 | AGREED |
| D16 | CLAP is the only plugin format | AGREED |
| D17 | morns hub: on-demand app running maiden + console relay only; plugin never depends on it | AGREED |
| D18 | Plain visual design now, restyle later; view model / renderer split | AGREED |
| D19 | Software grid panel, backed by a virtual grid device | AGREED |
| D20 | `/goal`-ready performance benchmark (`just bench`), with built-in correctness check | AGREED |
| D21 | Synchronous bridge by default plus user-selectable pipelined mode (auto for ≥2 instances or host buffer ≤64); macOS 14.4 minimum; supersedes D5 in part | AGREED |
| D22 | `_norns.platform()` returns a new integer value; overlay exposes `norns.is_morns` | AGREED |
| D23 | Lua/sclang see `/home/we`; one libc-boundary path translator; bundled GNU coreutils/findutils/sed in `shims/` | AGREED |
| D24 | Harness: merge-gate hook, narrowed push rule, automatic friction and token capture | AGREED |
