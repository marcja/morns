# Scripted input format (`morns-inputs/1`)

One JSON file drives a script run on reference norns (`tools/reference-norns/run.sh`, #27)
and, later, the morns headless engine, so both can be compared event for event. Time is in
audio frames at `sample_rate`, never wall time.

```json
{
  "format": "morns-inputs/1",
  "sample_rate": 48000,
  "duration_frames": 288000,
  "events": [
    { "frame": 24000, "type": "enc", "n": 2, "d": 1 },
    { "frame": 48000, "type": "key", "n": 2, "z": 1 },
    { "frame": 72000, "type": "midi", "data": [144, 60, 100] },
    { "frame": 96000, "type": "grid", "x": 1, "y": 1, "z": 1 },
    { "frame": 144000, "type": "screen" }
  ]
}
```

## Fields

| Field | Required | Meaning |
|---|---|---|
| `format` | yes | Must be `"morns-inputs/1"`. |
| `sample_rate` | no | Frames per second; default 48000. |
| `duration_frames` | no | Run length. Default: last event frame + `sample_rate` (1 s tail). Must be >= the last event frame. |
| `events` | yes | Array, sorted by `frame` (non-decreasing). Events on the same frame run in array order. |

Unknown top-level keys and unknown per-event fields are errors (exit 2 from `run.sh`,
with a message naming them), so a typo such as `evnets` or `dd` never passes silently.

Frames are integers >= 0. Frame 0 is set differently by each player:

- Reference norns (drive.py): the moment drive.py sees `# script init` in matron's log. That
  line is printed when `init` starts, and drive.py polls the log every 100 ms.
- morns-engine: the first 64-frame block boundary after `init()` returns (see below).

So the two frame 0s can differ by the length of `init` plus up to about 100 ms. Differential
tests therefore join events on their order (the n-th event of a type), never on `frame`.

## Event types

| `type` | Fields | Delivered as |
|---|---|---|
| `enc` | `n` 1..3, `d` integer delta | OSC `/remote/enc n d` to matron (UDP 10111) |
| `key` | `n` 1..3, `z` 0 or 1 | OSC `/remote/key n z` to matron |
| `midi` | `data` array of 1..3 bytes (0..255) | `_norns.midi.event` on a virtual MIDI device (vport 1) |
| `grid` | `x`, `y` >= 1, `z` 0 or 1 | `_norns.grid.key` on a virtual grid (vport 1) |
| `screen` | none | Writes the 128x64 screen to `screen-NNN.png` (NNN = 1-based count of `screen` events) |

## Reference norns outputs (`--out DIR`)

- `trace.jsonl`: one JSON object per line, each with `frame` (relative to frame 0) and `type`.
  `src` is `driver` for an event as sent (with `scheduled`, the frame in the input file) or `lua`
  for the same event as seen by the script-side handler (reference-norns Lua instrumentation).
  Bracketing records: `{"type":"start"}` and `{"type":"end"}`.
- `screen-001.png`, ...: one per `screen` event, plus `screen-final.png` at the end of the run.
  PNGs are transparent with dark marks only; composite on black to view.
- `audio.wav`: the stereo output of the run (JACK dummy backend, 48 kHz, 16-bit).

Lua-side (`src: lua`) frame numbers are derived from `/proc/uptime`, which ticks in 10 ms
steps, while the driver's come from its own monotonic clock. The two can differ by up to a few
hundred frames. Consumers must join driver and Lua records on the `scheduled` id/order (the
n-th driver event is the n-th Lua event of that type), never on `frame`.

Frames in reference outputs come from wall time (`frame = seconds * sample_rate`), so they carry
jitter; the canonical reference is linux/amd64 (CI).

## Limits for M1

- MIDI and grid are virtual devices (vport 1) injected from Lua; no real device code runs.
- Grid LED output, `midi_send` and `monome_refresh` are no-ops, so scripts' outbound device
  traffic is not recorded or compared.
- A `screen` event calls `redraw()` immediately before exporting the PNG, so a script that
  redraws lazily still shows current state; this is one extra redraw a real run would not do.

## morns-engine (`--inputs`, ticket #114)

`morns-engine --inputs FILE --out DIR` plays the same files. Code: `engine/platform/inputs.h`.
Validation follows drive.py rule for rule. Three M1 rules are added: `sample_rate` must be
48000, and `frame` and `duration_frames` must be at most 2^53. Strings must not contain
`\u0000`. An invalid file exits 2.

Frames come from the engine's sample counter, not wall time. Frame 0 is the first 64-frame
block boundary after `init()` returns. The run lasts `duration_frames` (or `--duration`) from that moment. A key or
enc event is delivered at the first 64-frame block boundary at or after its frame. With
`--fast`, the driver waits for each handler, so the `lua` frame stays in the delivery block.

`trace.jsonl` differs from reference norns as follows:

- `grid` events are delivered only with `--grid`, which adds the virtual 128 grid at boot
  (`engine/devices/virtual_grid.h`, #122). They get `driver` and `lua` records with `x`, `y`,
  `z`, and `<out>/grid.jsonl` records the key events, the LED levels at each `g:refresh()` and
  `g:intensity()`. Without `--grid`, and for `midi` (M4), an event is not delivered, has no
  `driver` or `lua` record and writes an `input-unsupported` line to `compat.jsonl`.
- The virtual grid's device id is 2 in Lua, as a grid's is on norns (1 is the virtual MIDI
  device). Reference norns' `trace.lua` grid uses id 1; traces do not record ids.
- A `screen` event also writes a `lua` record, `{"frame","src":"lua","type":"screen","file"}`,
  when `screen_export_png` has been called.
- `lua` records have the same fields as `trace.lua` writes, and their frames come from the
  sample counter.
- Without `--out`, no trace is written and `screen` events are skipped.

`<out>/audio.wav` starts with the audio loop, so it includes the boot. Once `init()` has
returned, the engine writes `<out>/run.json` (ticket #123): `{"init_frame":N,"sample_rate":48000}`.
`init_frame` is the audio-loop frame that is frame 0 above (and of `--in-wav`). A run that
lasts its full duration ends with `audio.wav` holding exactly `init_frame + duration_frames`
frames. `png/<frame>.png` names count on the same audio-loop counter.

### Screen outputs (ticket #113)

| Flag | Output | Contents |
|---|---|---|
| `--out DIR` | `<out>/screen-final.png` | The framebuffer at exit: the screen as of the last `screen.update()`. Always written with `--out`. |
| `--png-every <ms>` (needs `--out`) | `<out>/png/<frame>.png` | The framebuffer every `<ms>` of sample-counter time. `<frame>` is 9 digits, zero-padded, counted from the start of the audio loop (not frame 0 above), so the k-th file is frame `k * ms * 48`, k >= 1. |

PNGs are 128x64 RGBA, transparent where nothing was drawn, as reference norns' are. Unlike
reference norns' `screen-final.png`, morns does not call `redraw()` first. With `--fast`
the counter outruns the PNG thread, so a file shows the screen when it was written; at exit
every due frame up to the final counter has a file.

The script loads once startup is ready, as on norns: the boot animation fades out, then
`--script` loads. On an idle Mac, `init()` starts about 0.84-0.91 s of sample-counter time
after the audio loop starts; the fade-out is 64-128 ticks of a 5 ms sleep plus drawing, so
it is longer on a loaded machine (about 2 s on the CI runner). Without `--inputs`,
`--duration` still counts from the start of the audio loop, boot included (#111), so a run
meant to exercise the script needs a `--duration` well past the boot (tests use 6 s); with
`--inputs` it counts from init done, as above. `startup_status.ok` does not resume a saved script
(`overlay/lua/core/startup.lua`). A run that ends before startup is ready (a signal, or a
`--duration` shorter than the boot) does not load the script: exit 3, "script not run"
(or 128 + the signal), and `screen-final.png` is the blank screen the boot animation ends on. A Lua error in
`_startup` (core/startup.lua) also does not load the script: exit 1, "startup failed"
(#165). At exit the
screen thread draws everything queued before `screen-final.png` is written. `--fast` with
`--png-every` prints a warning (see above).

### Which clock frames are compared against

The paced loop schedules blocks on mach time (`mach_absolute_time`, from counter 0).
Tests that check the counter against "real" time compare it with that clock, exposed to Lua
as `_morns.mono_time()` (seconds since counter 0), not with the wall clock (`util.time`,
`gettimeofday`): on a VM, NTP slews the wall clock against mach time, so a wall-clock offset
grows with the time since the loop started and measures the VM instead of the counter
(#113). `tests/engine_audio` still reports the wall clock's drift against mach time, in ppm.
