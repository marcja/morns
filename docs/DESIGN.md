# morns — design (v0.7)

Status: **v0.8, all logged decisions agreed** (each with an ADR in `docs/decisions/`). v0.8: GUI design final (D29–D32; renderer spec in `docs/design/GUI-SPEC.md`). v0.7: Phase 1 review fixes (no decision changes). v0.6: D14 and D18 agreed; D20 performance benchmark added.

Decisions are marked **[AGREED]**; the markers **[PROPOSED]** (recommended, awaiting Marc) and **[OPEN]** are no longer in use. New questions go through a Decision request issue (HARNESS §6). Text marked **(open: #N)** depends on such an issue. Claude Code must not implement anything that depends on an open decision request, or on anything marked PROPOSED or OPEN.

Companion doc: `docs/HARNESS.md` (how agents build this: context, tickets, feedback loops, guardrails, learning from friction).

Date: 2026-12-13

---

## 1. Goal

Run monome norns scripts, unmodified, inside a DAW on macOS, as a **CLAP plugin. CLAP is the only plugin format morns targets** (D16): no VST3, AU or AUv3, and no clap-wrapper in the build. Success is measured by one number: **the percentage of norns-community catalog scripts that load, run `init()`, and respond to input without errors** (see §9, compatibility harness).

### Non-goals (v1)

- Windows and Linux builds. Keep the code portable where it costs nothing, but don't test or ship them.
- Any format other than CLAP (D16). Ableton Live and Logic can't load morns. Wrapping it for VST3 or AU later would need a separate parameter design (those formats need a fixed parameter list), so it isn't a cheap add-on.
- Running Linux ARM binaries or prebuilt Linux `.scx` UGens that some scripts ship (21 repos, 6% of the catalog; about 10 repos, 3%, once a bundled lua-cjson covers the scripts that only ship `cjson.so`, §3, §8).
- Wi-Fi, system update, hotspot, and other norns OS-management menus.
- Changing script behavior. Compatibility shims go in the runtime, never in third-party scripts.

## 2. Hard constraints

| Constraint | Consequence |
|---|---|
| norns and SuperCollider are GPL-3.0 | morns is GPL-3.0. It can be published under Dormant Audio, but it can't be closed-source or paid-only with closed code. |
| Scripts are Lua 5.3 | Vendor Lua 5.3.x. Don't use 5.4 (seamstress moved to 5.4; we can't). |
| 61% of scripts need a SuperCollider engine (about 64% counting dynamically named engines), and 41% ship their own engine source (§3) | Precompiled SynthDefs alone won't work. **sclang must run at runtime**, because engines execute sclang code inside `addCommand` handlers. |
| 17% of scripts hardcode 48 kHz | The internal engine always runs at **48 kHz**. The bridge resamples if the host rate differs. |
| 25% of scripts hardcode `/home/we/...` paths in code | Paths are translated for Lua, sclang and scsynth (§5.13). Lua and sclang see `/home/we/...`; translation happens once, at the libc boundary (D23). |
| sclang/scsynth hold process-global state, and a crash in either would take down the DAW | All norns runtime pieces run **out of process**, one engine process per plugin instance (§4). |
| The bridge needs a timed cross-process wait; macOS has no `sem_timedwait` | **[AGREED] D21: macOS 14.4 is the minimum OS**, for `os_sync_wait_on_address_with_timeout` with the shared flag (§5.2). |

## 3. Evidence: script survey

Shallow clones of all 357 entries in `monome/norns-community/community.json` (350 cloned; 7 URLs were zips, file links or dead). The scanner and raw results are in `tools/survey/`. The patterns are regex heuristics, so treat counts as approximate. Rows marked * aren't produced by `scan.py`; they were recounted by hand in the Phase 1 review (code only, comments stripped) and should be added to the scanner.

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
| hardcoded `/home/we` (Lua and `.sc` code)* | 86 | 25% |
| literal 48000 / 48k* | 59 | 17% |
| OSC | 47 | 13% |
| PNG display | 39 | 11% |
| arc | 37 | 11% |
| direct `_norns.*` calls | 28 | 8% |
| mods hooks | 23 | 7% |
| ships Linux ELF binaries and/or `.scx`/`.so` | 21 | 6% |
| `sudo`/`apt`/`systemctl`/`amixer`/`nmcli`/`i2c`* | 20 | 6% |
| `jack_connect` / `jack_disconnect` via shell* | 6 | 2% |

The engine row counts `engine.name = "..."` literally. It includes 4 repos that only match in comments and misses 13 that set the name another way, so about 64% need SuperCollider and **about 35% use no engine** (not 39%). Of the scan's no-engine repos, many still need crow (42) or MIDI (66), or are mods (18).

Of the 21 repos with Linux binaries, 11 ship nothing but `lib/cjson.so` (lua-cjson) and append it to `package.cpath`. A macOS lua-cjson (MIT) bundled earlier on `package.cpath` makes them loadable, which leaves about 10 repos (3%) in Tier 3 (§8).

Most-used engines: PolyPerc 36, MollyThePoly 12, PolySub 7, Ack 6, Passersby 6, Glut 5, MxSamples 5, TestSine 5, Thebangs 4, MxSynths 4, Timber 4, KarplusRings 3. 38 repos use only PolyPerc/TestSine/None. 46 repos use an engine defined in *another* catalog repo, and 69 `include`/`require` Lua from another repo (§9.3).

Shell commands by frequency (occurrences / repos, first word, comments excluded): `mkdir` 119/52, `rm` 53/33, `jack_connect` 44/5, `cp` 36/25, `jack_disconnect` 28/5, `cd` 16/9, `ls` 14/9, `find` 12/6, `sox` 12/2, `curl` 11/7, `git` 11/6, `touch` 10/9, `pkill` 10/5, `sudo` 8/6, `wget` 6/4. The `jack_connect` calls are almost all routing among `crone`, `softcut` and `SuperCollider` ports, for example `jack_connect softcut:output_1 SuperCollider:in_1`. Not on a DAW's default PATH: `wget`, `sox`, `ffmpeg`, `aubioonset`, `lame`, `ogg123`, `pidof`, `nproc`, `free`, `iw`, `jack_capture`.

SuperCollider extension UGens in engine sources: Decimator 31, MoogLadder 8, DFM1 7, Greyhole 6, JPverb 4, Fverb 4, AnalogTape 3, MiRings 3, MiClouds 2, MiPlaits/MiElements/MiVerb 1 each. Resolved against the class libraries: sc3-plugins 68 repos, portedplugins 4 (AnalogTape, AnalogChew, AnalogDegrade, AnalogLoss, AnalogVintageDistortion, Fverb), mi-UGens 2, unresolved 3. **sc3-plugins, mi-UGens and portedplugins must be bundled.**

Rough ceiling: about 90% of the catalog without running Linux binaries or system commands (34 repos have one or both; the two groups overlap by 7). That ignores the ~15 library/mod-only repos (§9.3), ~11 repos that need external audio tools, and network-dependent scripts, so it's an upper bound. Excluding scripts that need crow hardware we haven't implemented yet gives the v1 target (§8).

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
- If the engine dies (heartbeat lost): output silence, show "engine stopped — restarting" on the screen, respawn, and restore the last state. **[AGREED] D32:** after 3 consecutive failed restarts, stop respawning and report `failed` (the GUI shows ENGINE STOPPED with an OPEN LOG button); the count resets when the engine reaches `ready`.
- `process()` with `frames_count == 0`, or after `stop_processing`, returns without waking the engine.
- `timer-support`: hosts may clamp the period (30 Hz is the only guaranteed rate). Drive screen redraw from the view (`CVDisplayLink`/`CADisplayLink`) and keep the CLAP timer for housekeeping.

### 5.2 Bridge (shared memory)

One shared-memory region per instance, created by the plugin. macOS limits POSIX shm (and semaphore) names to 31 characters, so a full UUID doesn't fit: the name is short (e.g. `/morns-<pid>-<short id>`) and is passed to the engine on the command line, and the full instance UUID is stored in the header. Contents:

- Header: protocol version, instance UUID, sample rates, block size, engine state (`booting`, `ready`, `crashed`), heartbeat counter.
- Audio: SPSC float rings for input and output (2 channels each, 48 kHz side).
- Event rings (SPSC, timestamped in frames): MIDI in, MIDI out, transport (tempo, beat position, playing, time signature), host param changes, param feedback, UI input (enc/key/mouse/keyboard), log lines.
- Framebuffer: 128×64 bytes (4-bit levels stored in 8 bits) with a sequence counter. The GUI reads it lock-free.

Sync model **[AGREED] D5**: synchronous handoff with fixed internal latency. In each host `process()`, the shell writes N input frames and events, wakes the engine, and waits up to a budget (about 60% of the block period) for N output frames. The engine always works in 64-frame blocks, so the shell reports **64 frames + resampler delay** as plugin latency and the host compensates. If the engine misses the deadline, that block is silent and an xrun counter increments; it doesn't block the DAW.

**[AGREED] D21** (supersedes D5 in part): synchronous is the default, plus a **user-selectable pipelined mode** that adds one engine block of latency, reported to the host. The synchronous wait budget is configurable (default about 35% of the block period). Pipelined mode is auto-selected when two or more instances run or the host buffer is ≤ 64 frames. The timed wait uses `os_sync_wait_on_address_with_timeout` (macOS 14.4+). The `bridge` bench adds a "2 instances in series" scenario.

Spike before committing (M0): cross-process wake mechanism with a timed wait. D21 picks `os_sync_wait_on_address_with_timeout` with `OS_SYNC_WAIT_ON_ADDRESS_SHARED` (needs macOS 14.4+, [ADR 0021](decisions/0021-pipelined-bridge-option-macos-14-4.md)); the spike still measures it against a Mach semaphore (`semaphore_timedwait`, port handed to the engine at spawn), and a bounded spin. POSIX named semaphores are out: macOS has no `sem_timedwait`, and unnamed `sem_init` returns `ENOSYS`. A quick probe on an idle Mac measured p99 47 µs with both threads time-constraint and p99 482 µs without, so the engine RT thread must be a time-constraint thread.

CLAP has no audio-workgroup extension, so the plugin never learns the host's workgroup. The engine creates its own work interval (`AudioWorkIntervalCreate`) and joins its RT thread to it, with no per-wake `os_workgroup_interval_start`/`finish` (ADR 0028): starting and finishing it on each wake doubled wake latency in M0(b) (`docs/research/bridge-wake.md`).

The wait inside `process()` is the **single sanctioned blocking point** on the host audio thread. It lives in one function marked `[[clang::blocking]]`, called through an explicit RealtimeSanitizer suppression, and a lint checks that nothing else reachable from `process()` blocks (§9.2).

Resampling: if the host rate isn't 48 kHz, the shell resamples in both directions with a fixed-latency polyphase resampler, and that latency is included in the reported latency.

### 5.3 Engine process threads

| Thread | Job | Realtime? |
|---|---|---|
| Audio | bridge → port graph (crone mixer, scsynth World, softcut, fx; §5.5) → bridge | yes |
| Idle ticker | runs the audio graph in real time, output discarded, while the host isn't calling `process()` (§5.7) | yes, only when the host is idle |
| Lua | matron event loop. Every Lua callback runs here and only here, as on norns. | no |
| Clock / metro | Schedule clock coroutines and metros, post events to Lua | no, high priority |
| Devices | serialosc OSC, crow serial, CoreMIDI, HID, OSC server | no |
| Screen | its own thread in v2.9.4 (`screen_events.c`, a queue fed by the Lua thread); draws with cairo and copies to the framebuffer on `screen.update()` | no |
| sclang | child process | no |

### 5.4 Lua runtime (matron port)

**[AGREED] D6. Fork and port matron's C. Don't reimplement the `_norns` API from scratch.** Keep `weaver.c` (the Lua bindings), the event queue, clocks, metros, the screen (cairo) and the Lua glue. Replace the Linux backends behind a `platform/` layer: evdev/gpio (hardware keys and encoders) → UI events from the bridge; udev device discovery → serialosc + CoreMIDI + IOKit; ALSA MIDI → bridge + CoreMIDI; `clock_nanosleep` and other Linux-isms → macOS equivalents; the crone OSC client (`oracle`) → direct calls into the in-process crone port.

For the screen and keys/encoders, the `platform/` layer plugs into matron's existing `io_ops` seam (`hardware/io.c`, `matronrc.lua` `_boot.add_io`, as the `NORNS_DESKTOP` SDL build does) as new `screen:morns` and `input:morns` IO types, rather than adding a second seam.

M1 port inventory (v2.9.4 `matron/src/`). Several of these compile on macOS and then fail at runtime:

| Area | Files | Linux API | macOS action |
|---|---|---|---|
| Audio clock + port graph | `jack_client.c`, `clock.c:29`, `weaver.c` `audio_*` | libjack (`jack_frame_time`, `jack_cpu_load`, `jack_get_ports`, `jack_connect`) | engine time source (§5.7) + the in-process port graph (§5.5); also backs CPU load / xrun readout |
| Device discovery | `device/device_monitor.c` | libudev | serialosc, CoreMIDI notifications, IOKit |
| MIDI | `device/device_midi.c` | ALSA rawmidi | CoreMIDI + host virtual device |
| grid/arc | `device/device_monome.c` | libmonome on tty | serialosc OSC client |
| crow / serial | `device/device_crow.c`, `device_serial.c` | evdev includes (termios is portable) | drop the evdev includes |
| HID | `device/device_hid.c` | libevdev | IOKit HID (after v1, D11) |
| Keys/encoders | `hardware/input/gpio.c`, `hardware/input.c` | evdev | `input:morns` fed by the bridge |
| Screen | `hardware/screen.c`, `hardware/screen/ssd1322.c` | fbdev, spidev, libgpiod | `screen:morns` → framebuffer in shm |
| Board | `battery.c`, `stat.c`, `i2c.c`, `platform.c` | sysfs, `/proc/stat`, `/dev/i2c-1` | stub; `platform.c` is a copied port that always reports `PLATFORM_MORNS` (D22) |
| Timing | `metro.c`, `clocks/clock_internal.c` | `clock_nanosleep(TIMER_ABSTIME)`; metros stopped with `pthread_cancel` | cancellable absolute sleep (`pthread_cond_timedwait` on a per-metro cond var, signaled on cancel). `mach_wait_until` isn't a cancellation point, so metros would never stop |
| Sync | `screen_results.c` | unnamed `sem_init` (`ENOSYS` on macOS, so `screen.text_extents`/`peek` read NULL and crash) | mutex + cond var or `dispatch_semaphore` |
| OSC / mDNS | `osc.c`, `oracle.c` | liblo, avahi-compat `dns_sd` | native `dns_sd`; per-instance ports and service name (§5.10) |
| Shell | `system_cmd.c` (`popen`) | portable | path handling (§5.13) |
| Build | `wscript` | `-mfpu=neon` (ARM32 only) | drop |

Lua source tree: vendor upstream `lua/` (core + lib) unmodified from a pinned tag. Changes go in an **overlay directory** (`overlay/lua/`) placed earlier on `package.path`. The overlay holds:
- the host clock source (§5.7)
- the hook that reports param add/remove/hide/value changes to the plugin shell (§5.11)
- removal or no-op of menus that don't apply (Wi-Fi, update, sleep, battery)
- path and shell shims (§5.13)
- `_norns.reset`/`_norns.restart` (SYSTEM > RESTART), which respawn the engine or restart sclang instead of running `systemctl` (§5.13)
- `state.lua`, so instances don't share `system.state` (§5.12)

The SuperCollider side has a matching overlay, `overlay/sc/` (§5.6).

**[AGREED] D7. norns baseline: v2.9.4.** Lua and C are both taken from the v2.9.4 tag (latest stable, Jan 2026), the version the community scripts were written against. Tracked task: re-pin to 3.x once it leaves prerelease. 3.0's matron/crone merge is closer to our design, but its beta testers report regressions (softcut polls, waveform rendering).

### 5.5 Audio graph (crone port)

Reuse crone's softcut library (portable C++) and mixer DSP: input monitor, engine level, softcut level/send, tape record and playback, reverb and compressor. Drop crone's JACK client and drive the mixer from the engine's audio callback.

On norns this is a JACK graph with cycles, not a fixed chain. The mixer (6×6) and softcut (2×2) are separate JACK clients with connections both ways, and mixer ↔ SuperCollider is also a cycle (Crone.sc connects `crone:output_5 → SuperCollider:in_1` and `SuperCollider:out_1 → crone:input_5` at every boot). JACK breaks cycles with feedback edges that carry the previous period, and the norns period is 128 frames (`norns-jack.service`: `-p 128 -n 3 -r 48000`). Scripts add their own routes (e.g. `jack_connect softcut:output_1 SuperCollider:in_1`), and connections to one input sum.

So the engine models a small **port graph with JACK semantics**: JACK-style port names (`crone:*`, `softcut:*`, `SuperCollider:*`, `system:capture_N`/`playback_N` mapped to the bridge I/O), additive connections, topological order, and explicit feedback edges with a one-period delay (period configurable; 128 to match norns). The same graph backs the `jack_*` shell shims (§5.13), `_norns.audio_connect`/`audio_disconnect`/`audio_get_*_ports`, and Crone.sc's boot-time connects.

Tape recordings go to `dust/audio/tape/`, as on norns.

### 5.6 SuperCollider

- Build SuperCollider from source, at the same version as the norns v2.9.4 image (determined in H0; evidence in `docs/research/supercollider-version.md`). norns-image clones SC at HEAD, so the version must come from a real image or release. Build `libscsynth` and `sclang` as arm64 binaries.
- Bundle sc3-plugins, mi-UGens and portedplugins built for macOS, plus norns' SC class extensions (`Crone`, `CroneEngine`, poll infrastructure) from the pinned norns tag, with the changes below in `overlay/sc/`.
- **Embedding scsynth (D2) needs more than a driver class.** Driver selection is compile-time, and SC's CMake offers no path for an externally clocked driver on Apple. So the build adds a CMake option (`SC_AUDIO_API_MORNS`) and a small driver modeled on `SC_AU.cpp` (`DriverSetup` returns 48000/64, start/stop are no-ops, the engine calls `Run`). The driver derives `oscTime` from the engine's sample counter, anchored to wall clock with a DLL (`SC_TimeDLL.hpp`), so timestamped bundles (Crone sets `server.latency = 0.05`) aren't late after bursts or xruns. `WorldOptions.mSharedMemoryID` is set to the instance's scsynth port so `Bus.getSynchronous` works.
- **SC overlay (`overlay/sc/`).** Stock `Crone.startBoot` uses `Server.local` + `waitForBoot`, which `/quit`s an already-running server and launches a separate scsynth: exactly what D2 rejects. The overlay patches Crone.sc to treat the embedded World as a remote server on the instance's port and never boot it, to read its ports from the environment (§5.10), and to make its boot-time `jack_connect` calls set the port graph defaults. `norns-config.sc` isn't shipped, because it calls `LanguageConfig.store` and would rewrite the user's sclang config.
- **Isolation from the user's own SuperCollider.** Musicians often have SuperCollider installed; its Extensions, quarks, `sclang_conf.yaml` and `startup.scd` must not load into morns. sclang starts with `-l <instance dir>/sclang_conf.yaml` (`excludeDefaultPaths: true`, explicit include paths) and with `XDG_DATA_HOME`/`XDG_CONFIG_HOME` pointing at a morns-private directory.
- sclang class library path: bundled SC classes + norns classes + **all of `dust/`**, as on norns (`norns-config.sc` includes the whole dust tree; 18 catalog repos keep their engine outside `lib/`). This matches norns, including its known failure mode: one broken engine or duplicate class name breaks class library compilation for all scripts. Report such failures clearly on the screen and in the log. "Safe mode" (§10) stays an option.
- Each instance gets unique ports (sclang lang port via `-u`, scsynth UDP port, matron↔sclang ports, crone port for sclang→crone messages), allocated from a range and recorded in the shm header. matron's ports are command-line args, but `osc.c`'s `OSC_CRONE_PORT` is compile-time and Crone.sc hardcodes 8888/57122/9999, so both are patched (matron) or overlaid (Crone.sc). Scripts that hardcode the well-known ports are covered in §5.10. A test runs two instances and checks for no cross-talk (M2).
- Boot time: sclang compiles the class library on every start (seconds). The plugin shows a boot screen and outputs silence until `ready`. matron gives sclang about 12 s to answer (`hello.c`); a first launch with many ad-hoc-signed `.scx` plus a whole-dust compile may take longer, so the timeout is configurable and measured by the `startup` bench.

### 5.7 Time and clocks

- Add a **`host` clock source** to the existing norns clock sources (internal, MIDI, Link, crow): tempo, beat position and play state from the host transport. **[AGREED] D8:** when the plugin loads and the host provides transport, the default clock source is `host`. A script or user can still switch to another source in PARAMS > CLOCK.
- Keep Ableton Link (license is compatible with GPL).
- Lua-side time follows v2.9.4 exactly. The clock scheduler (`clock.sleep`, `clock.sync`, the internal, MIDI and crow sources) runs on **JACK frame time**: `clock_get_system_time()` returns `jack_client_get_current_time()`, a frame counter divided by the sample rate. Only `util.time` (`gettimeofday`) and metros (`CLOCK_MONOTONIC`) use the wall clock. **[AGREED] D25 ([ADR 0025](decisions/0025-lua-clock-sample-counter.md), supersedes the Lua-side time sentence of ADR 0008):** in morns, `clock_get_system_time()` returns the engine's 48 kHz sample counter; `util.time` and metros stay on wall time. sclang Routines and scsynth bundle timestamps are on wall time, as on norns.
- **Idle ticker** ([AGREED] D25, [ADR 0025](decisions/0025-lua-clock-sample-counter.md)). On norns the JACK clock always runs. In a plugin, the host stops calling `process()` before `activate`, during the D12 restart cycle, on a deactivated track, or with the audio engine off, and a frame-time clock would freeze (an `init()` that calls `clock.sleep` would hang). So when no `process()` call arrives within a few milliseconds, a free-running engine thread keeps running the audio graph in real time with its output discarded. Time, scsynth, softcut and polls then behave like a norns that is always running. Test: a script that calls `clock.sleep(1)` inside `init()` completes while the shell never calls `process()`.

### 5.8 Screen and controls (GUI)

**Functionality [AGREED]; [AGREED] D18: view model / renderer split; [AGREED] D29: final visual design.** The features and controls below are fixed. The look is final: `docs/design/GUI-SPEC.md` is the renderer's spec (tokens, layout, every component state, interaction, accessibility), drawn from the "morns plugin window" design canvas. The GUI is split into:
- a **view model** (screen framebuffer, encoder/key state, panel open/closed state, grid LED levels, log lines, plus the additions in GUI-SPEC §10: keyboard focus, Option-held timer, hover/drag state, encoder last-delta timing, latched keys, engine status with failure count, xrun count, one drawer value, grid port) that holds all behavior and is unit-tested, and
- a **renderer** that only draws the view model and turns mouse/keyboard input into view-model actions.

A restyle replaces the renderer and leaves the view model and its tests alone. D29 supersedes D18's "deliberately plain" renderer: implement GUI-SPEC.md.

Features:
- **Screen:** the script's 128×64, 16-level framebuffer, scaled to fit the available space while keeping its 2:1 aspect. Integer scale factors when they fit, nearest-neighbor scaling otherwise; never blurred.
- **Controls:** 3 encoders and 3 keys. Mouse: drag or scroll on an encoder, hold Shift for fine steps, click for keys. Keyboard shortcuts (when the GUI has focus): `1 2 3` for K1–K3; `Q`/`W`/`E` turn E1–E3 up (+1) and `A`/`S`/`D` turn them down (−1) (D31). Keys are momentary; **Option-click latches** a key down until it's clicked again, so one pointer can play norns chords (K1+K2, K1+E2) and long presses (D31). Holding Option shows each control's shortcut in place of its label.
- **Menus:** the norns menu system (SELECT, PARAMS, SYSTEM) is Lua and comes with the vendored tree, so script selection needs no extra UI. But the vendored core shells out to GNU-only tools: SELECT lists scripts with `find ~/dust/code/ ... -printf`, and `util.scandir` (file browser, file params, PSET list) runs `ls -pL --group-directories-first`. With macOS `find`/`ls` both come back empty. D23 fixes this by bundling GNU coreutils and findutils in `shims/` (§5.13). A unit test checks that SELECT lists at least one script and `fileselect` lists `dust/audio`.
- **[AGREED] D9. Log/REPL drawer:** collapsible; engine log + Lua REPL + sclang REPL.
- **Software grid panel (§5.8a):** collapsible.
- **One drawer at a time (D29):** the log and the software grid open in the same drawer below the status band; opening one closes the other.
- **Resizable window [AGREED]:** implement the CLAP `gui` resize calls (`can_resize` returns true, `get_resize_hints`, `adjust_size`, `set_size`). The minimum size fits the screen at ×3 plus the controls (428 × 405 with the drawer closed; D29). Opening the drawer (log or software grid) grows the window when the host allows it, and otherwise takes space from the screen area. Window size and open/closed panels are saved in plugin state.

### 5.8a Software grid

**[AGREED] D19. A software grid, shown as a collapsible panel in the plugin window.**
- The engine exposes it as a **virtual grid device**, registered like a serialosc grid and assignable to any of the 4 norns grid ports from SYSTEM > DEVICES > GRID. Scripts can't tell it from hardware. By default it takes port 1 when no hardware grid has claimed port 1.
- Size: **128 (16×8) only** in the plugin UI (D30). Hardware grids of other sizes still work through serialosc. Scripts read `g.cols` / `g.rows` as usual.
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
- **OSC**: the norns OSC server normally listens on 10111. Instance *n* uses 10111 + *n* for external controllers (TouchOSC etc.) and shows its port in SYSTEM. The DNS-SD service name includes the instance.
- **Hardcoded well-known ports.** 28 catalog repos send from an engine straight to matron (`NetAddr("127.0.0.1", 10111)`), and 9 send from Lua straight to sclang (`osc.send({"localhost", 57120}, ...)`, mostly nb voice mods). With per-instance ports those messages reach another instance or nothing, silently, and only with two or more instances. So each instance keeps the well-known numbers in its own namespace: matron's `osc_send` and sclang's `NetAddr` send path rewrite destinations `127.0.0.1`/`localhost` port 10111 or 57120 to the instance's real ports. A two-instance harness test uses zxcvbn or amen.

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
- Loading a script adds and removes params, which CLAP only allows while the plugin is deactivated. The shell calls `host->request_restart()` (the host may delay it), waits for `deactivate()`, rescans with `CLAP_PARAM_RESCAN_ALL`, and reactivates. This adds no new interruption: loading a script already means silence while sclang boots.
- `params:hide()` / `params:show()` map to `CLAP_PARAM_IS_HIDDEN` and take effect immediately (`CLAP_PARAM_RESCAN_INFO`). Params a script creates after `init()`, or controlspec range changes, need the full restart cycle; the shell batches them.
- Script-side changes are sent back to the host as param value events.

Details for implementing D12:
- **Restore before boot.** The param list only exists after the script's `init()`, seconds after `state.load`, but hosts query `params.count`/`get_info` right after loading state and may drop automation for IDs they don't see. So the plugin state stores a **full CLAP param-info snapshot** (id, name, module, range, flags, value), and the shell serves it synchronously from `state.load` before the engine boots. It calls `request_restart` only if `init()` produces a different list. Host param events that arrive before `ready` are queued and applied after the PSET. Tested with clap-validator and Bitwig in M3.
- IDs are 32-bit hashes: detect collisions within a script and never emit `CLAP_INVALID_ID`. Escape `/` in norns group names used as the `module` path. norns `file`, `text`, `binary` and `trigger` params need an explicit mapping (skip, or momentary). Call `remote-controls.changed()` after each rescan, because pages reference param IDs.

Rejected alternative: a fixed bank of 64 generic slots with a HOST MAP mode. It was only needed for VST3.

### 5.12 State, presets and the dust folder

- **[AGREED] D13. One shared dust folder** for all instances at `~/Documents/morns/dust/` (`code/`, `data/`, `audio/`), because users edit and install scripts there by hand. The virtual norns home `/home/we` maps to `~/Documents/morns/`.
- Plugin state (saved in the DAW project): morns version, script path, full param values (norns PSET text format), the CLAP param-info snapshot (§5.11), clock source, the norns mixer and clock settings (`state.mix.*`, `state.clock.*`), device assignments, GUI scale. Restoring state loads the script, then applies the PSET.
- **`system.state` is per instance.** On norns, `state.lua` saves the current script, the mixer (levels, reverb, compressor) and clock settings to `dust/data/system.state`, and `state.resume()` reloads that script at boot. With one shared dust, instances would overwrite each other's mixer settings and every new instance would boot into the last script any instance ran. The Lua overlay changes this: in plugin mode `resume` loads no script, and mixer and clock settings live in each instance's CLAP state. Only truly global items (favorites, enabled mods) stay in the shared dust.
- Two instances running the same script share `dust/data/<script>/` (`pset-last.txt`, `params:write`, `tab.save`), so they can overwrite each other's files. This is documented, not fixed; per-instance data dirs aren't planned.
- Not saved in the project: softcut buffer contents and the script's own files in `dust/data/`. This matches norns, but it means a project won't fully restore on another machine that doesn't have the same dust folder.
- `~/Documents` is TCC-protected. The engine and sclang count the DAW as their responsible process, so the first access prompts on the DAW's behalf, and an earlier denial silently breaks D13. The engine detects `EPERM` at startup and shows a clear message.
- **[AGREED] D14. Softcut buffers: not saved in v1; an opt-in setting after v1.**
  - v1: no buffer saving. Scripts that care already save their own files (for example with `softcut.buffer_write_*`), as they do on norns.
  - After v1: a per-instance "Save audio with project" setting, off by default. When on, the plugin state includes only the buffer regions written since the script loaded (tracked as dirty ranges), FLAC-compressed. Full buffers are up to about 128 MB raw (2 × 2^24 float samples), which would make every project save slow.
  - Stored inside the CLAP state, not in a sidecar file, so the DAW's "collect and save" and project copies keep it.
  - The only v1 requirement: the engine tracks which buffer ranges have been written and can read buffer contents from outside the audio thread. The feature can then be added later without reworking softcut.
- Offline bounce: hosts may call `process()` faster than realtime. The CLAP `render` extension lets the plugin declare a hard realtime requirement, but that is only a hint, and hosts may still render offline. Waiting for the engine adds no pacing: the engine produces blocks as fast as it's fed. Unpaced, matron's frame-time clocks (§5.7) would speed up with the audio while metros, `util.time`, sclang Routines and scsynth bundle timestamps stay on wall time, giving wrong timing and late bundles with no error. So in `CLAP_RENDER_OFFLINE` mode, or whenever `process()` calls arrive faster than realtime, the shell **paces itself to the wall clock** (it sleeps until `t0 + frames / rate` before each handoff), and `render.set(OFFLINE)` returns false for hosts that honor it. The bounce isn't faster than realtime. A differential test compares a bounce with a realtime capture of a clock-driven script.

### 5.13 Compatibility shims

**[AGREED] D23.** Lua and sclang always see `/home/we/...` (`os.getenv("HOME")` and `Platform.userHomeDir` return `/home/we`). Translation is one layer at the libc boundary: the engine and sclang link an interposer for `open`/`fopen`/`stat`/`opendir`/`access`/`rename`/`unlink`/`mkdir`/`realpath`/`glob` and similar calls, which calls `morns_path_translate()` and reverse-translates returned paths. Child shells get `HOME=<real root>` and rewritten command strings. GNU coreutils and findutils (and GNU sed) arm64 builds are bundled in `shims/`. This replaces the per-entry-point list below.

Path translation in **one C function, `morns_path_translate()`**, called from:
- Lua's `io`/`os` file functions (patched in our vendored Lua build), `loadfile`/`dofile`, and the norns `util` file helpers
- sclang file primitives (`File`, `SoundFile`, `PathName`) — small patch in our SC build
- scsynth buffer and disk I/O (`b_read`, `b_allocRead`, `b_write`, DiskIn cueing) — small patch in our SC build
- shell command strings, before they're passed to `/bin/sh`

The path model is decided by D23 ([ADR 0023](decisions/0023-path-model-libc-translation-gnu-tools.md)): Lua and sclang see `/home/we/...`, and translation happens once at the libc call layer. Facts it must cover, found in the Phase 1 review:
- norns derives most paths from `$HOME`, not from the literal `/home/we`: `_path.*` and `package.path` (`lua/core/config.lua`), `$HOME/version.txt`, fonts at `$HOME/norns/resources` (`screen.c`), and sclang's `Platform.userHomeDir ++ "/dust"`. Core menus use `~` in shell strings (`select.lua`, `reset.lua`).
- 18 repos do string operations on the literal `/home/we/` prefix (e.g. `string.match(norns.state.script, "/home/we/dust/code/(.*)")`), which break if Lua sees native paths. PSETs and `system.state` store absolute paths as text.
- Routes the list above misses: matron's `screen_display_png`/`screen_load_png`/`screen_export_png`, `sound_file_inspect` (`audio.file_info`, 40 repos), `system_glob` (results need reverse translation) and `_norns.system_cmd` (C `popen`); crone's softcut `buffer_read/write_*` (51 repos) and tape open; Lua `package.searchpath`/`cpath` (`fopen`/`dlopen`); sclang `unixCmd`/`systemCmd`, `pathMatch`, `String.load`/`executeFile`.
- Non-`/home/we` Linux paths: `/dev/shm` (6 repos) and `/home/we/.local/share/SuperCollider/Extensions`, which 4 repos probe and install UGens into (some then `wget` Linux `.so` files or run `sudo shutdown now`). Bundled UGens must satisfy those probes, and a copied `.sc` that duplicates a bundled class must not break the class library.
- The vendored core relies on GNU `ls`/`find`/`uniq` flags (§5.8); scripts add `stat -c` and `find -printf`.

Shell commands:
- `PATH` is prefixed with a morns `shims/` directory, set in the engine's environment at spawn so it covers `io.popen`, `util.os_capture`, `os.execute` and `_norns.system_cmd`, and is inherited by the sclang child (Crone.sc runs `jack_connect` through sclang's `Pipe`). Absolute paths bypass it; only 3 catalog commands use them.
- `jack_connect` / `jack_disconnect` / `jack_lsp [-c]` shims talk to the engine's port graph (§5.5) over a local socket. They identify their instance through an environment variable, support summing (several sources into one input), the `system:*` ports, and print `jack_lsp -c` output in JACK's format (one mod parses it). Startup's `reverse.txt` stereo swap on `system:playback`/`capture` goes through the same graph.
- `sudo` and `systemctl`: `systemctl restart norns-*` (and `_norns.reset`) respawns the engine or restarts sclang, because installing an engine via maiden (D17) and pressing RESTART must work. `shutdown`/`reboot`, `amixer`, `nmcli`: no-op shims that log a warning. `pkill`/`kill` shims are scoped to the instance's process group; on a Mac `pkill -f` would otherwise match other instances' helpers.
- Missing tools: `wget` maps to `curl`; `git` fails fast with a message if the Command Line Tools are absent (otherwise macOS opens an install dialog inside the DAW); other missing tools (`sox`, `ffmpeg`, `lame`, `aubioonset`, `pidof`, `nproc`, ...) are stubs that log a distinct compat-log category so the harness can tier them. D23 bundles GNU coreutils, findutils and sed.
- Every shell command a script runs is logged to a compat log, which the harness (§9) reads to find GNU-vs-BSD flag failures (`stat -c`, `find -printf`, `sed -i`).

Other shims:
- `version.txt` in the virtual home carries the update ID of the pinned tag (confirm the v2.9.4 ID; `releases.txt` names `250926` for v2.9.3). Without it `norns.version.update` is `"000000"` and version-gated scripts (mlre, faeng, cheat_codes_2, dreamsequence, terrarium) refuse to load. A test checks that mlre's `init()` runs.
- lua-cjson (MIT) for arm64 is bundled on the default `package.cpath`, ahead of script-appended paths, so scripts that ship a Linux `cjson.so` load the macOS one (§3). Files with ELF magic are never `dlopen`ed; that gets a clear compat-log message.

**[AGREED] D22.** `_norns.platform()` returns a **new integer value** (the next free id), not a string, so numeric comparisons keep working. The overlay exposes `norns.is_morns`. In v2.9.4 it returns an integer enum (`platform.h`), and `norns.is_shield` is derived from `platform_factory()`.

## 6. Repository layout and build

```
morns/
  docs/DESIGN.md, docs/HARNESS.md, docs/GLOSSARY.md
  docs/decisions/             ADRs, one per agreed decision
  docs/design/                GUI-SPEC.md: the plugin GUI renderer spec (D29)
  docs/research/              research notes (e.g. supercollider-version.md, the matron port inventory)
  docs/generated/             generated docs (API coverage, upstream map); never hand-edited
  docs/harness/               ledger and friction entries, schemas, CHANGELOG.md (HARNESS §1, §8)
  third_party/                git submodules pinned to tags (a SHA plus a reason where there is no tag):
                              norns, supercollider, sc3-plugins, mi-UGens, portedplugins, lua 5.3,
                              link, liblo, clap, clap-helpers
                              sources.lock: pinned tarballs for non-submodule deps (see Build)
  patches/                    patches applied to third_party sources in the build dir, never in-tree
  cmake/, scripts/            build helpers, dependency-cache and check scripts
  engine/                     C/C++, CMake → morns-engine
    rt/  platform/  matron/  crone/  sc_host/  bridge/  devices/
  overlay/lua/                morns Lua overlay (host clock, param hooks, shims, state, restart)
  overlay/sc/                 morns SC overlay (Crone.sc changes, ports from env; §5.6)
  shims/                      jack_*, restart, missing-tool and no-op shell shims
  plugin/                     C++ CLAP shell (clap + clap-helpers, AppKit GUI)
  hub/                        on-demand script manager app: maiden + console relay (D17)
  bench/                      benchmark suites, targets/, baselines/, goals/ (§9.5)
  tools/survey/               catalog scanner (exists)
  tools/gen/                  doc generators
  tools/compat-harness/       §9
  tools/reference-norns/      reference norns Docker image (§9.1)
  tests/                      unit tests, golden/, inputs/, hooks/, lints/
  .claude/                    hooks, settings, subagents (HARNESS §6, §7)
```

`engine/rt/` holds every function morns owns that runs on the audio thread: the audio callback, the crone mixer port, the port graph, the bridge's RT side, the resampler and the scsynth driver callback. These are `[[clang::nonblocking]]` and RT-linted. `engine/crone/`, `engine/sc_host/` and `engine/bridge/` hold the non-RT parts. Vendored RT code (softcut, the scsynth World) can't be annotated, so RealtimeSanitizer covers it at test time.

- Build: CMake for engine, SuperCollider and dependencies (cairo, liblo and libsndfile built static or bundled with fixed install names, not taken from Homebrew at runtime). Dependencies that aren't submodules (cairo, pixman, freetype, libpng, zlib, libsndfile, Catch2) are fetched as release tarballs pinned by URL and SHA-256 in `third_party/sources.lock`. Sources are copied into the build dir and `patches/<dep>/*.patch` applied there, so submodules stay clean. The dependency cache key is a hash of the submodule SHAs, `sources.lock`, `patches/**`, build flags and the toolchain (Xcode/clang version, SDK, deployment target). Build tools (cmake, ninja, meson, pkg-config) may come from Homebrew; nothing from Homebrew is linked at runtime. The plugin build then assembles `morns.clap`, with `morns-engine`, sclang, the SC class libraries, UGens, norns Lua and fonts inside `Contents/Resources/`.
- Architecture: **[AGREED] D15** arm64 only for v1. Universal binaries roughly double build time and size, and are only worth it if Intel Macs matter.
- Signing: ad-hoc signing for local use in v1. Developer ID signing and notarization (helper, sclang, every `.scx`) only if morns is distributed. If the engine and sclang are signed with the hardened runtime, loading ad-hoc `.scx` needs the `com.apple.security.cs.disable-library-validation` entitlement.

## 7. Milestones

Each milestone ends with something runnable and a measurable exit criterion.

| # | Milestone | Exit criterion |
|---|---|---|
| H0 | Agent harness | Repo scaffold, SuperCollider version determined and pinned, dependency cache, `just` commands, CLAUDE.md files, ADRs, hooks, CI, reference-norns Docker image, M0 tickets. See `docs/HARNESS.md` §10. |
| M0 | Spikes | (a) libscsynth with a custom driver, driven 64 frames at a time from a C harness, plays PolyPerc via sclang. (b) Cross-process wake latency measured. Pick a mechanism: p99 under 100 µs at 128-frame host blocks, with the engine's RT thread joined to its own work interval and no per-wake start/finish (ADR 0028). |
| M1 | Headless engine, Lua + crone | `morns-engine --headless --script awake` runs, writes the screen to PNG every N ms, renders audio to WAV. Virtual grid device works, driven from tests. Scripts with no engine (about 35% of the catalog; many also need crow or MIDI) are runnable. |
| M2 | SuperCollider | Engines load. `engine.*` commands and polls work. `jack_connect` shim works. Catalog scripts using PolyPerc, MollyThePoly and Timber pass the harness. |
| M3 | Plugin shell | Loads in Bitwig as CLAP. Audio, MIDI in/out, host clock, resizable GUI with screen, controls, log drawer and software grid panel, save/restore state. Passes `clap-validator` and our CLAP test host. |
| M4 | Devices and maiden | grid/arc via serialosc. CoreMIDI. crow over USB serial. Multi-instance device ownership. morns hub with maiden + REPL proxy, tested with two instances running. |
| M5 | Automation and robustness | Real CLAP params with restart-on-script-load, engine crash recovery, offline bounce, two or more instances running together. |
| M6 | Compatibility push | Iterate the harness against the full catalog. Fix the top failure causes. Target: **≥ 80% of catalog repos pass**, over the denominator defined in §9.3 (Tier 3 and library/mod-only repos excluded). |

## 8. Compatibility tiers

- **Tier 1 (v1 target):** Lua + softcut + bundled or script-shipped engines + MIDI + grid/arc.
- **Tier 2:** scripts using portable shell commands, crow, HID, PNG, OSC.
- **Tier 3 (unsupported v1):** scripts shipping Linux ELF binaries or `.scx` (21 repos, about 10 once the bundled lua-cjson covers the `cjson.so`-only ones, §5.13), and scripts that require `sudo`, package installs, or system services. A later "compat pack" could rebuild the most popular ones (mostly schollz's scripts, which use Go helpers and custom UGens).
- Deferred devices: 22 repos reference the `keyboard` device and 13 use HID/gamepad; both come after v1 (D11), so those scripts fall in Tier 2 or fail until then.

## 9. Testing and validation

Two questions drive the strategy: **does morns behave like a real norns**, and **is it safe to run inside a DAW**. Every layer below answers one of them. Everything except the manual checklist runs headless, so agents can run it without a DAW or hardware.

### 9.1 Reference oracle: real norns in Docker

Build a Docker image of upstream norns **v2.9.4** on Linux, starting from upstream's own CI `Dockerfile` (in the v2.9.4 tree; it pins SuperCollider and sc3-plugins 3.13.0, which H0's SC version check should confirm against a real image) alongside the schollz/norns-desktop and winder/norns-dev work. Building v2.9.4 matron on x86_64 or arm64 Linux needs patches (e.g. `-mfpu=neon` in `matron/wscript` is ARM32-only). It runs in CI on a Linux runner and is the ground truth for **differential tests**: the same script and the same input sequence run on reference norns and on morns, and the outputs are compared. Reference outputs are produced on linux/amd64 in CI; local arm64 runs are for debugging only.

Neither side is bit-exact with the other: norns builds crone with `-ffast-math` for Cortex-A53, morns is an arm64 clang build, and cairo/FreeType/pixman versions change glyph pixels. So comparisons use tolerances:
- **Screen:** PNG snapshots via `_norns.screen_export_png` (already in the norns API; it's a queued screen event that writes the drawing surface, so snapshots are taken after `redraw`/`update`). Both sides render with cairo, FreeType and pixman pinned to the same versions and the same fonts, so the comparison is near pixel-exact, with a small tolerance and an allow-list for known differences.
- **Lua-visible behavior:** a JSON-lines trace of callbacks fired, param values, and MIDI/grid/OSC output, diffed between the two.
- **Audio:** null tests for deterministic paths (softcut, mixer, deterministic SynthDefs), passing when the residual is below a threshold (e.g. −90 dBFS) after removing a documented constant offset per path. The offset comes from JACK's cycle handling (§5.5), unless the port graph reproduces it exactly. For engines with noise or free-running oscillators, compare features instead (RMS envelope per 10 ms, spectral centroid, onset times) within tolerances.

If Marc has a norns or norns shield, it can serve as a second reference for spot checks. CI never depends on it.

### 9.2 Test layers

| Layer | What it checks | Tooling | When it runs |
|---|---|---|---|
| Unit (C/C++) | Ring buffers, shm protocol, path translation, param ID hashing, GUI view model, resampler | Catch2 | Every build (seconds) |
| Unit (Lua) | Overlay modules (host clock, param hooks, shims); upstream norns Lua tests from `third_party/norns/tests` | upstream's runner, or busted | Every build |
| RT safety | No allocation, locks, Objective-C or blocking syscalls on the audio thread, except the one sanctioned bridge wait (§5.2) | Audio-thread functions annotated `[[clang::nonblocking]]`; the bridge wait is one `[[clang::blocking]]` function behind an explicit RTSan suppression, and a lint checks nothing else in `process()` blocks; a RealtimeSanitizer build (`-fsanitize=realtime`, LLVM 20+; use Homebrew LLVM if Apple clang lacks it; verify in H0); ASan/UBSan and TSan builds | Every PR |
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
1. Install the script into its own scratch dust folder, so a broken engine can't affect the next script, together with the catalog repos it depends on. 46 repos use an engine defined in another catalog repo (MollyThePoly, Ack, Passersby, MxSamples, Glut, ...) and 69 `include`/`require` Lua from another repo (midigrid, molly_the_poly, mx.samples, ...). The harness builds a **dependency map** from the scanner (engine defined by, include targets) plus a hand-maintained list for dynamic names, and installs those dependencies too.
2. Boot, select the script, wait for `init()`.
3. Send a fixed input sequence: encoder turns, key presses, MIDI notes, presses on the virtual grid.
4. Record Lua errors, sclang errors, shell commands run, unknown `_norns` calls, silent audio, and a screen PNG after each step.
5. Write `compat-report.json` and an HTML report: one row per script with pass/fail, first error, tier, failure category, and the change since the previous run.

A script **passes** when `init()` completes, no Lua or sclang errors occur during the input sequence, the screen isn't blank, and audio isn't silent (for scripts that make sound). The harness groups failures by root cause, and each group becomes a ticket. Every compatibility fix names the scripts it unblocks. The nightly run fails if a previously passing script regresses.

**Denominator.** The pass rate is over: catalog entries at a frozen `community.json` snapshot (its commit SHA is recorded with each report; 357 entries, 350 cloned at the survey), minus Tier 3 repos (§8), minus library and mod-only repos. About 15 repos have no selectable script under norns' own SELECT rule (libraries such as ack, r, midigrid, and nb voices); they count as **N/A**. Mods (20 repos with `lib/mod.lua`) are tested by enabling them and running a reference host script, or counted N/A until that exists. Every report states the base it used.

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
| `bridge` | Wake round-trip latency (p50, p99, max); xruns per 10,000 blocks under CPU load | host blocks 32, 64, 128, 512; 44.1/48/96 kHz (resampler on/off); 2 instances in series at 64- and 128-frame host blocks |
| `lua` | Event dispatch latency; `redraw()` time (cairo + framebuffer copy); `clock.sync` jitter | awake, a softcut-heavy script, a grid-heavy script |
| `startup` | Engine spawn to `ready`; sclang class-library compile; script load to `init()` done | no engine; PolyPerc; a script with its own engine |
| `memory` | RSS per instance (engine + sclang) | idle; after loading each `startup` scenario |
| `gui` | Renderer frame time; view-model update time | window at minimum, default and large sizes, panels open (from M3) |

The `rt` suite runs the engine headless and as fast as possible, measuring thread CPU time per block, so results don't depend on real-time pacing.

**Keeping results trustworthy**
- Each metric is the median of N repeated runs (default 7). The tool reports the spread and marks a metric **NOISY** when the spread exceeds a threshold and the target limit lies within the range the runs covered (so the verdict could flip between runs), rather than reporting a pass or fail it can't support. When every run is on the same side of the limit it is PASS or FAIL as usual.
- Results depend on the machine, so baselines are stored per machine: `bench/baselines/<machine-id>.json` (chip, core count, macOS version). Targets can be absolute ("p99 ≤ 25% of budget") or relative to the baseline ("median ≥ 20% lower than baseline").
- **Correctness check built in.** Every scenario also renders its audio and screen output and compares it to the golden output (same rules as the differential tests, §9.1). An optimization that changes the sound or the screen fails the benchmark, however fast it is.
- Full results go to `bench/results/<git-sha>-<machine-id>.json` locally (gitignored, so they don't survive a clean); the final `BENCH` lines go into the ticket's ledger entry, which is the history that's kept.
- Up to three agents may share the Mac (H2), and parallel builds skew timings. `just bench` takes an exclusive machine lock (`~/.cache/morns/bench.lock`) that build recipes hold shared, so a bench waits for running builds. It records the load average and marks results NOISY above a threshold. Baselines are recorded only with no other agents running.

**Output format (what the `/goal` evaluator reads).** The last lines of every run are always:

```
BENCH rt.polyperc16.p99_pct      = 18.4   target <= 15.0   FAIL   (baseline 21.0, spread 0.6)
BENCH rt.softcut6.median_pct     =  6.1   target <= 8.0    PASS   (baseline 6.3, spread 0.2)
BENCH correctness                 = all 7 scenarios match golden output   PASS
BENCH RESULT: FAIL (1 of 2 targets failed; 0 noisy; correctness PASS)
```

**Guarding against gaming.** While a performance goal runs, a hook blocks edits to `bench/`, `tests/golden/`, `bench/targets/`, `bench/baselines/` and `bench/goals/`. Edit/Write hooks don't see shell writes (`sed -i`, `rm`, `git checkout --`), so a Bash hook blocks commands that touch those paths too, except `just bench` and `just goal-check` (HARNESS §5a). Hooks reduce the chance of gaming; the guarantee is the **post-run diff check** in `just goal-check`, which fails if any protected path changed since the goal started, whether committed or not.

**Goal check.** The evaluator can't run commands, and a long goal's early output may be compacted away, so the condition must rest on one line printed by one command. `just goal-start <template>` records the base commit and the current compat pass count and prints the exact `/goal` line with those values written in literally. `just goal-check` then runs the bench, `just check`, the compat comparison against that literal count, and `git diff --name-only <base>...HEAD` plus `git status --porcelain` on the protected paths and `third_party/`, and ends with one line:

```
GOAL CHECK: PASS (bench PASS; check PASS; compat 41>=41; guard: 0 protected files changed)
```

**Example goal** (stored as a template in `bench/goals/`; `just goal-start` fills in the values):

```
/goal the most recent output of `just goal-check rt --target bench/targets/rt-v1.json
--base 1a2b3c4 --compat-min 41` in this conversation ends with "GOAL CHECK: PASS",
or stop after 30 turns
```

`/goal` is itself a session-scoped Stop hook, so it runs alongside the project's Stop hook every turn (HARNESS §6). The turn limit is judged from the conversation, not counted, so unattended runs also get a hard external cap (e.g. `claude -p` with a turn or time limit).

**When it's built:** the `bridge` suite comes out of the M0 spike; `rt`, `lua`, `startup` and `memory` in M1–M2; `gui` in M3. Baselines are recorded at each milestone exit, so regressions show up in the milestone gate (§9.4) even when nobody is optimizing.

## 10. Risks

| Risk | Mitigation |
|---|---|
| Cross-process wake jitter causes xruns at small host buffers | M0 spike before building on it. Fallback: pipelined mode with one extra block of latency, reported to the host. D21 makes pipelined mode a user option too, auto-selected for two or more instances or host buffers ≤ 64 frames. |
| The synchronous wait budget (D5) is per instance, so two instances in series can together exceed the host's cycle | Measured by the `bridge` bench (2 instances in series). D21 sets the default budget to about 35% of the block period and auto-selects pipelined mode for two or more instances. |
| libscsynth custom-driver embedding is underdocumented | SuperColliderAU and PluginCollider show it can work. Spike it in M0. |
| sclang boot time per instance (seconds) and memory (~100–200 MB) | Accept for v1. Show a boot screen. Could share one compiled class library cache later. |
| matron C has more Linux coupling than expected | `platform/` layer on matron's `io_ops` seam. The port inventory in §5.4 lists what is known, including the parts that compile and then fail at runtime. |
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
| D25 | Lua clock time base is the engine's 48 kHz sample counter, with an idle ticker; supersedes D8 in part (Lua-side time) | AGREED |
| D26 | Harness: marker-based Stop/SubagentStop done gate (`just done`/`just blocked` markers, verify-only hooks) | AGREED |
| D29 | Final GUI visual design; `docs/design/GUI-SPEC.md` is the renderer spec; 3× minimum; one drawer at a time; view-model additions; supersedes D18 in part (plain renderer) | AGREED |
| D30 | Software grid UI offers only the 128 (16×8) layout; supersedes D19 in part | AGREED |
| D31 | GUI input: Q/W/E up, A/S/D down; drag 4 pt per step (16 pt with Shift); Option-click latches keys for chords; Option shows shortcuts | AGREED |
| D32 | Engine supervisor stops after 3 consecutive failed restarts (ENGINE STOPPED, OPEN LOG); count resets on `ready` | AGREED |
