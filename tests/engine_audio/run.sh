#!/usr/bin/env bash
# `just test engine_audio` (ticket #111): the headless audio loop advances the
# 48 kHz sample counter in 64-frame blocks, paced to wall clock (ADR 0025),
# writes <out>/audio.wav and stops after --duration sample-counter seconds.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP engine_audio (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/engine_audio/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/engine_audio.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/engine_audio/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"

# Fixtures are written here so stylua and the docs checks never see them.
cat >"$tmp/silent.lua" <<'EOF'
-- engine_audio fixture: does nothing; the run is bounded by --duration.
function init() end
EOF
# Busy-waits 2 wall seconds in init() and prints how far the sample counter
# (_morns.sample_time) moved against the wall clock (util.time) meanwhile.
cat >"$tmp/drift.lua" <<'EOF'
local util = require("util")
function init()
  local t0, s0 = util.time(), _morns.sample_time()
  while util.time() - t0 < 2 do
  end
  local t1, s1 = util.time(), _morns.sample_time()
  print(string.format("DRIFT-MS %.3f", math.abs((s1 - s0) - (t1 - t0)) * 1000))
end
EOF
cat >"$tmp/sample_time.lua" <<'EOF'
function init()
  local s = _morns.sample_time()
  print("SAMPLE-TIME-TYPE " .. math.type(s) .. " " .. type(s))
  print(string.format("SAMPLE-TIME %.6f", s))
end
EOF

now() { python3 -I -c 'import time; print(time.time())'; }
# lt <a> <b>: a < b as floats.
lt() { python3 -I -c "import sys; sys.exit(0 if float('$1') < float('$2') else 1)"; }

# wavinfo <file>: prints "<format> <channels> <rate> <bits> <frames> <peak>"
# from the RIFF chunks (format 3 is IEEE float), or "bad <reason>".
wavinfo() {
  python3 -I - "$1" <<'EOF'
import struct, sys
try:
    data = open(sys.argv[1], "rb").read()
except OSError as e:
    print("bad", e.strerror.replace(" ", "_")); sys.exit()
if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
    print("bad not_riff_wave"); sys.exit()
pos, fmt, frames, peak = 12, None, None, 0.0
while pos + 8 <= len(data):
    cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
    body = data[pos + 8:pos + 8 + size]
    if cid == b"fmt ":
        tag, ch, rate, _, align, bits = struct.unpack("<HHIIHH", body[:16])
        if tag == 0xFFFE and len(body) >= 26:  # WAVE_FORMAT_EXTENSIBLE
            tag = struct.unpack("<H", body[24:26])[0]
        fmt = (tag, ch, rate, bits, align)
    elif cid == b"data" and fmt:
        frames = len(body) // fmt[4]
        if fmt[0] == 3 and fmt[3] == 32:
            vals = struct.unpack("<%df" % (len(body) // 4), body[:len(body) // 4 * 4])
            peak = max((abs(v) for v in vals), default=0.0)
    pos += 8 + size + (size & 1)
if not fmt or frames is None:
    print("bad no_fmt_or_data"); sys.exit()
print(fmt[0], fmt[1], fmt[2], fmt[3], frames, peak)
EOF
}

# wav <file>: sets wf wc wr wb wn wp from wavinfo (format channels rate bits
# frames peak); wf is "bad" if unreadable.
wav() { read -r wf wc wr wb wn wp <<<"$(wavinfo "$1")"; }

# run <name> <args...>: run the engine; sets rc and secs (wall seconds).
run() {
  n=$1; shift
  t0=$(now)
  "$bin" --headless --root "$tmp/root" "$@" >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
  secs=$(python3 -I -c "import time; print(time.time() - $t0)")
}

# --duration 2 writes exactly 96000 frames of stereo 48 kHz 32-bit float.
run d2 --script "$tmp/silent.lua" --out "$tmp/o2" --duration 2
[ "$rc" = 0 ] || err "--duration 2 exit $rc, want 0; stderr: $(tail -5 "$tmp/d2.err")"
wav "$tmp/o2/audio.wav"
if [ "$wf" = bad ]; then
  err "--duration 2: audio.wav unreadable ($wc)"
else
  [ "$wf $wc $wr $wb" = "3 2 48000 32" ] || err "--duration 2: format '$wf $wc $wr $wb', want '3 2 48000 32' (float, stereo, 48 kHz, 32-bit)"
  [ "$wn" = 96000 ] || err "--duration 2: $wn frames, want 96000"
  [ "$wp" = 0.0 ] || err "--duration 2: peak $wp, want silence"
fi
# Paced: 2 sample-counter seconds take at least about 2 wall seconds.
lt "$secs" 1.9 && err "--duration 2 (paced) took ${secs}s wall, want >= 2"
# The engine's own stop line: counter against the monotonic clock since the
# loop started.
stop=$(/usr/bin/grep 'audio stop: frames=96000 ' "$tmp/d2.err")
if [ -z "$stop" ]; then
  err "--duration 2: no 'audio stop: frames=96000' line: $(tail -3 "$tmp/d2.err")"
else
  d=$(printf '%s\n' "$stop" | sed -n 's/.* drift=\([-+0-9.]*\) ms.*/\1/p')
  python3 -I -c "import sys; sys.exit(0 if abs(float('${d:-1e9}')) <= 20 else 1)" ||
    err "--duration 2: loop drift ${d} ms, want <= 20"
  echo "engine_audio: --duration 2 loop drift ${d} ms"
fi

# Paced: the counter tracks the wall clock within 20 ms over 2 s. Three
# runs, pass if 2 of 3 are within, so a loaded Mac doesn't flake.
ok=0; drifts=""
for i in 1 2 3; do
  run drift$i --script "$tmp/drift.lua" --exit-after 0
  d=$(sed -n 's/^DRIFT-MS //p' "$tmp/drift$i.out")
  [ -n "$d" ] || { err "drift run $i printed no DRIFT-MS (rc $rc): $(tail -3 "$tmp/drift$i.err")"; continue; }
  drifts="$drifts $d"
  lt "$d" 20 && ok=$((ok + 1))
done
[ "$ok" -ge 2 ] || err "paced drift (ms):$drifts; want <= 20 in 2 of 3 runs"
echo "engine_audio: paced drift over 2 s (ms):$drifts"

# _morns.sample_time() is a float in seconds.
run st --script "$tmp/sample_time.lua"
/usr/bin/grep -q '^SAMPLE-TIME-TYPE float number' "$tmp/st.out" ||
  err "_morns.sample_time() not a float: $(cat "$tmp/st.out" "$tmp/st.err" | tail -3)"

# --fast --duration 10 runs blocks back to back: under 10 s wall, all frames.
run f10 --script "$tmp/silent.lua" --out "$tmp/o10" --fast --duration 10
[ "$rc" = 0 ] || err "--fast --duration 10 exit $rc, want 0; stderr: $(tail -5 "$tmp/f10.err")"
lt "$secs" 10 || err "--fast --duration 10 took ${secs}s wall, want < 10"
wav "$tmp/o10/audio.wav"
[ "$wn" = 480000 ] || err "--fast --duration 10: audio.wav '$wf $wc $wn', want 480000 frames"
echo "engine_audio: --fast --duration 10 took ${secs}s wall"

# --duration and --exit-after: the run ends at whichever comes first.
run both1 --script "$tmp/silent.lua" --out "$tmp/ob1" --duration 0.5 --exit-after 30
[ "$rc" = 0 ] || err "--duration 0.5 --exit-after 30 exit $rc, want 0"
lt "$secs" 5 || err "--duration 0.5 --exit-after 30 took ${secs}s, want the duration to end it"
wav "$tmp/ob1/audio.wav"
[ "$wn" = 24000 ] || err "--duration 0.5: audio.wav '$wf $wc $wn', want 24000 frames"
run both2 --script "$tmp/silent.lua" --out "$tmp/ob2" --duration 30 --exit-after 0.3
[ "$rc" = 0 ] || err "--duration 30 --exit-after 0.3 exit $rc, want 0"
lt "$secs" 5 || err "--duration 30 --exit-after 0.3 took ${secs}s, want --exit-after to end it"
wav "$tmp/ob2/audio.wav"
if [ "$wf" = bad ] || [ "${wn:-0}" -le 0 ] || [ "${wn:-0}" -ge 1440000 ]; then
  err "--exit-after 0.3: audio.wav '$wf $wc $wn', want some frames, fewer than 30 s"
fi

# Without --out nothing is written; bad --duration values exit 2.
run noout --script "$tmp/silent.lua" --duration 0.1
[ "$rc" = 0 ] || err "--duration 0.1 without --out exit $rc, want 0"
for v in inf nan 1e30 -1 abc ""; do
  run bad --script "$tmp/silent.lua" --duration "$v"
  [ "$rc" = 2 ] || err "--duration '$v' exit $rc, want 2"
done

if [ $fail = 0 ]; then echo "engine_audio: PASS"; else exit 1; fi
