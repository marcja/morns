# Architecture decision records

One file per decision. Accepted records are not edited (a hook blocks it); a change of mind is a new record that supersedes the old one.
Agents: read the records a ticket lists before starting. If a ticket needs a choice no record covers, file a decision request (issue form) instead of guessing.

| # | Decision | Status |
|---|---|---|
| [0001](0001-out-of-process-engine.md) | Out-of-process engine, one per plugin instance | Accepted |
| [0002](0002-scsynth-in-rt-thread.md) | scsynth embedded in the engine and run in its audio thread; sclang as a child process | Accepted |
| [0003](0003-cpp-clap-sdk-appkit.md) | C++ plugin shell on the CLAP SDK and clap-helpers, AppKit GUI | Accepted |
| [0004](0004-one-plugin-instrument-and-effect.md) | One plugin, declared as both instrument and audio effect | Accepted |
| [0005](0005-synchronous-bridge-48k.md) | Synchronous shared-memory bridge, 64-frame fixed latency, engine always at 48 kHz | Accepted |
| [0006](0006-fork-port-matron.md) | Fork and port matron's C rather than reimplementing the `_norns` API | Accepted |
| [0007](0007-norns-baseline-2-9-4.md) | norns v2.9.4 is the baseline; re-pin to 3.x when it's stable | Accepted |
| [0008](0008-host-clock-source.md) | Host transport as a norns clock source, default when available | Accepted |
| [0009](0009-log-repl-drawer.md) | Collapsible log/REPL drawer in the plugin window | Accepted |
| [0010](0010-device-ownership-registry.md) | File-lock registry for device ownership across instances | Accepted |
| [0011](0011-v1-device-scope.md) | v1 devices: grid/arc, CoreMIDI, crow and maiden | Accepted |
| [0012](0012-real-clap-params.md) | Expose each script's real params as CLAP params | Accepted |
| [0013](0013-shared-dust-folder.md) | Shared dust folder at ~/Documents/morns/dust | Accepted |
| [0014](0014-softcut-buffers-not-saved-v1.md) | Softcut buffers aren't saved in v1; opt-in saving after v1 | Accepted |
| [0015](0015-arm64-only-v1.md) | Apple Silicon (arm64) only for v1 | Accepted |
| [0016](0016-clap-only.md) | CLAP is the only plugin format | Accepted |
| [0017](0017-morns-hub.md) | morns hub: on-demand app for maiden and the console relay | Accepted |
| [0018](0018-plain-gui-view-model-split.md) | Plain visual design for now; GUI split into view model and renderer | Accepted |
| [0019](0019-software-grid.md) | Software grid panel backed by a virtual grid device | Accepted |
| [0020](0020-goal-ready-benchmark.md) | A `/goal`-ready performance benchmark with a built-in correctness check | Accepted |
| [0021](0021-pipelined-bridge-option-macos-14-4.md) | Synchronous bridge by default plus a user-selectable pipelined mode; macOS 14.4 minimum (supersedes 0005 in part) | Accepted |
| [0022](0022-platform-integer-value.md) | `_norns.platform()` returns a new integer value; overlay exposes `norns.is_morns` | Accepted |
| [0023](0023-path-model-libc-translation-gnu-tools.md) | Lua and sclang see `/home/we`; one path translation layer at the libc boundary; bundled GNU tools | Accepted |
| [0024](0024-harness-merge-gate-push-rule-auto-capture.md) | Harness: merge-gate hook, narrowed push rule, automatic friction and token capture | Accepted |
| [0025](0025-lua-clock-sample-counter.md) | Lua clock time base is the engine's 48 kHz sample counter, with an idle ticker (supersedes 0008 in part) | Accepted |
| [0026](0026-stop-done-gate.md) | Harness: marker-based Stop/SubagentStop done gate | Accepted |
| [0027](0027-bench-noisy-straddle.md) | Bench: a metric is NOISY only when its limit lies inside [min, max] of the runs | Proposed |
| [0028](0028-work-interval-join-no-per-wake-start.md) | Join the work interval, no per-wake start/finish; os_sync default stays (amends 0021) | Proposed |
| [0029](0029-gui-visual-design.md) | Final GUI visual design; GUI-SPEC.md is the renderer spec (supersedes 0018 in part) | Accepted |
| [0030](0030-software-grid-128-only.md) | Software grid UI offers only the 128 layout (supersedes 0019 in part) | Accepted |
| [0031](0031-gui-input-model.md) | GUI input: encoder keys, drag sensitivity, Option-click key latching, shortcut hints | Accepted |
| [0032](0032-engine-restart-limit.md) | Engine supervisor stops after 3 consecutive failed restarts | Accepted |
| [0033](0033-m1-wav-crone-mix-only.md) | M1 headless WAV holds only the crone and softcut mix; awake is silent until M2 | Accepted |
| [0034](0034-m1-no-engine-compat-baseline.md) | M1 no-engine compat: a row for every repo, pass rate at least 50%, recorded as baseline | Accepted |
| [0035](0035-clock-frame-addressed-delivery.md) | Clock resumes are frame-addressed: due order, due value, no wait on the driver | Proposed |
| [0036](0036-bench-quiet-load-scales-with-cpus.md) | Bench quiet-machine limit scales with CPUs: provisional at 1-minute load of 0.25 per logical CPU | Proposed |

## Template

New records copy [`template.md`](template.md) and take the next number.
