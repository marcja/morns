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

Frame 0 is the moment the script has finished `init`. Frames are integers >= 0.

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
