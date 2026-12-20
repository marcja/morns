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
# Samples the counter between two wall-clock reads, every ~7 ms for 0.3 s:
# "ABS <wall before> <counter> <wall after>".
cat >"$tmp/abs.lua" <<'EOF'
local util = require("util")
function init()
  local t0 = util.time()
  local next = t0
  while util.time() - t0 < 0.3 do
    if util.time() >= next then
      local w1, m1 = util.time(), _morns.mono_time()
      local c = _morns.sample_time()
      local m2, w2 = _morns.mono_time(), util.time()
      print(string.format("ABS %.6f %.9f %.6f %.9f %.9f", w1, c, w2, m1, m2))
      next = next + 0.007
    end
  end
end
EOF
# Prints the counter as init() sees it.
cat >"$tmp/init_time.lua" <<'EOF'
function init()
  print(string.format("INIT-SAMPLE-TIME %.6f", _morns.sample_time()))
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

# wavinfo <file>: prints "<format> <channels> <rate> <bits> <frames> <peak>
# <header frames>" from the RIFF chunks (format 3 is IEEE float), or
# "bad <reason>". <frames> counts the data bytes present in the file,
# <header frames> what the data chunk header declares.
wavinfo() {
  python3 -I - "$1" <<'EOF'
import struct, sys
try:
    data = open(sys.argv[1], "rb").read()
except OSError as e:
    print("bad", e.strerror.replace(" ", "_")); sys.exit()
if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
    print("bad not_riff_wave"); sys.exit()
pos, fmt, frames, peak, decl = 12, None, None, 0.0, None
while pos + 8 <= len(data):
    cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
    body = data[pos + 8:pos + 8 + size]
    if cid == b"fmt ":
        tag, ch, rate, _, align, bits = struct.unpack("<HHIIHH", body[:16])
        if tag == 0xFFFE and len(body) >= 26:  # WAVE_FORMAT_EXTENSIBLE
            tag = struct.unpack("<H", body[24:26])[0]
        fmt = (tag, ch, rate, bits, align)
    elif cid == b"data" and fmt:
        decl = size // fmt[4]
        # A header left at 0 by an unclean stop: the data runs to the end.
        body = data[pos + 8:] if size == 0 else body
        frames = len(body) // fmt[4]
        if fmt[0] == 3 and fmt[3] == 32:
            vals = struct.unpack("<%df" % (len(body) // 4), body[:len(body) // 4 * 4])
            peak = max((abs(v) for v in vals), default=0.0)
    pos += 8 + size + (size & 1)
if not fmt or frames is None:
    print("bad no_fmt_or_data"); sys.exit()
print(fmt[0], fmt[1], fmt[2], fmt[3], frames, peak, decl)
EOF
}

# wav <file>: sets wf wc wr wb wn wp wh from wavinfo (format channels rate
# bits frames peak header-frames); wf is "bad" if unreadable.
wav() { read -r wf wc wr wb wn wp wh <<<"$(wavinfo "$1")"; }

# run <name> <args...>: run the engine; sets rc and secs (wall seconds).
run() {
  n=$1; shift
  t0=$(now)
  "$bin" --headless --root "$tmp/root" "$@" >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
  secs=$(python3 -I -c "import time; print(time.time() - $t0)")
}

# --duration 6 writes exactly 288000 frames of stereo 48 kHz 32-bit float
# (6 s: --duration counts from the loop start and must clear the boot).
run d6 --script "$tmp/silent.lua" --out "$tmp/o6" --duration 6
[ "$rc" = 0 ] || err "--duration 6 exit $rc, want 0; stderr: $(tail -5 "$tmp/d6.err")"
wav "$tmp/o6/audio.wav"
if [ "$wf" = bad ]; then
  err "--duration 6: audio.wav unreadable ($wc)"
else
  [ "$wf $wc $wr $wb" = "3 2 48000 32" ] || err "--duration 6: format '$wf $wc $wr $wb', want '3 2 48000 32' (float, stereo, 48 kHz, 32-bit)"
  [ "$wn" = 288000 ] || err "--duration 6: $wn frames, want 288000"
  [ "$wh" = 288000 ] || err "--duration 6: header says $wh frames, want 288000"
  # Silence: at most 1e-15 (-300 dBFS). The crone mixer's reverb, on by
  # default (norns.state.mix.aux), adds Faust's 1e-20 anti-denormal offset to
  # its delay lines, so an idle engine outputs about 6e-20 (-384 dBFS), not
  # exact zero (#119).
  python3 -I -c "import sys; sys.exit(0 if float('$wp') <= 1e-15 else 1)" ||
    err "--duration 6: peak $wp, want silence (<= 1e-15, -300 dBFS)"
fi
# Paced: 6 sample-counter seconds take at least about 6 wall seconds.
lt "$secs" 5.9 && err "--duration 6 (paced) took ${secs}s wall, want >= 6"
# The engine's own stop line: counter against the monotonic clock since the
# loop started.
stop=$(/usr/bin/grep 'audio stop: frames=288000 ' "$tmp/d6.err")
if [ -z "$stop" ]; then
  err "--duration 6: no 'audio stop: frames=288000' line: $(tail -3 "$tmp/d6.err")"
else
  d=$(printf '%s\n' "$stop" | sed -n 's/.* drift=\([-+0-9.]*\) ms.*/\1/p')
  python3 -I -c "import sys; sys.exit(0 if abs(float('${d:-1e9}')) <= 20 else 1)" ||
    err "--duration 6: loop drift ${d} ms, want <= 20"
  echo "engine_audio: --duration 6 loop drift ${d} ms"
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

# Absolute offset: the counter never runs ahead of the pacer's clock and lags
# it by less than one block (64 frames = 1.333 ms). The clock is the one the
# paced loop schedules on (mach_absolute_time since counter 0,
# _morns.mono_time), not the wall clock: on the CI VM gettimeofday is slewed
# against mach time (NTP), so a wall-clock offset grows with the time since
# the loop started (init() now runs ~2 s in, after the boot animation; #113)
# and measures the VM, not the counter. The wall clock is still read and its
# drift against mach time reported, in ppm. Tolerance: 0.1 ms ahead (clock
# reads), 0.5 ms extra lag (wake-up latency). A run passes when 80% of its
# samples do; 2 of 3 runs must pass.
okruns=0; absinfo=""
for i in 1 2 3; do
  run abs$i --script "$tmp/abs.lua" --exit-after 0
  start=$(sed -n 's/.*audio start: wall=\([0-9.]*\).*/\1/p' "$tmp/abs$i.err")
  [ -n "$start" ] || { err "abs run $i: no 'audio start: wall=' line: $(tail -3 "$tmp/abs$i.err")"; continue; }
  res=$(/usr/bin/grep '^ABS ' "$tmp/abs$i.out" | python3 -I -c "
import sys
start, block = float('$start'), 64 / 48000
good = n = 0
lo = hi = None
walls = []
for line in sys.stdin:
    _, w1, c, w2, m1, m2 = line.split()
    c, m1, m2 = float(c), float(m1), float(m2)
    ahead = c - m2  # > 0: counter ahead of the pacer's clock
    lag = m1 - c  # clock minus counter
    n += 1
    good += ahead <= 1e-4 and lag < block + 5e-4
    lo = -ahead if lo is None else min(lo, -ahead)
    hi = lag if hi is None else max(hi, lag)
    walls.append((m1, (float(w1) - start) - m1))  # wall minus mono since start
t, d = walls[-1] if walls else (1, 0)
ppm = d / t * 1e6 if t > 0 else 0
print(good, n, '%.3f' % ((lo or 0) * 1000), '%.3f' % ((hi or 0) * 1000), '%.3f' % (d * 1000), '%.2f' % t, '%.0f' % ppm)
")
  read -r good total lo hi wd wt ppm <<<"$res"
  absinfo="$absinfo [$good/$total ok, mono-counter $lo..$hi ms; wall-mono $wd ms at ${wt} s = $ppm ppm]"
  [ "${total:-0}" -ge 10 ] && [ $((good * 5)) -ge $((total * 4)) ] && okruns=$((okruns + 1))
done
[ "$okruns" -ge 2 ] || err "absolute offset: want 0 <= mono-counter < 1 block; runs:$absinfo"
echo "engine_audio: absolute offset runs:$absinfo"

# _morns.sample_time() is a float in seconds.
run st --script "$tmp/sample_time.lua"
/usr/bin/grep -q '^SAMPLE-TIME-TYPE float number' "$tmp/st.out" ||
  err "_morns.sample_time() not a float: $(cat "$tmp/st.out" "$tmp/st.err" | tail -3)"

# --fast --duration 10 runs blocks back to back: under 10 s wall, all frames.
run f10 --script "$tmp/silent.lua" --out "$tmp/o10" --fast --duration 10
[ "$rc" = 0 ] || err "--fast --duration 10 exit $rc, want 0; stderr: $(tail -5 "$tmp/f10.err")"
lt "$secs" 10 || err "--fast --duration 10 took ${secs}s wall, want < 10"
# --fast stays paced until init() is done, so init() sees an early counter:
# the boot, not the 10 s an unpaced run would reach. Since #113 the boot
# includes the boot animation's fade-out (hello.c: up to 128 ticks of a 5 ms
# usleep plus drawing; measured 0.84-0.91 s on an idle M-series Mac and
# 1.9-2.0 s on the CI runner). The 5 s bound allows for that, but it is
# load-sensitive: a busy machine stretches every tick.
run f10i --script "$tmp/init_time.lua" --fast --duration 10
it=$(sed -n 's/^INIT-SAMPLE-TIME //p' "$tmp/f10i.out")
{ [ -n "$it" ] && lt "$it" 5; } || err "--fast: init() ran at counter '${it}' s, want < 5 (load-sensitive)"
wav "$tmp/o10/audio.wav"
[ "$wn" = 480000 ] || err "--fast --duration 10: audio.wav '$wf $wc $wn', want 480000 frames"
echo "engine_audio: --fast --duration 10 took ${secs}s wall"

# SIGTERM ends a run cleanly (exit 143): the WAV header matches the data on disk.
"$bin" --headless --root "$tmp/root" --script "$tmp/silent.lua" --out "$tmp/osig" --duration 30 \
  >"$tmp/sig.out" 2>"$tmp/sig.err" </dev/null &
pid=$!
sleep 1
kill -TERM "$pid"
( sleep 10; kill -9 "$pid" 2>/dev/null && touch "$tmp/sig.killed" ) >/dev/null 2>&1 &
dog=$!
wait "$pid"; rc=$?
pkill -P "$dog" sleep 2>/dev/null; kill "$dog" 2>/dev/null; wait "$dog" 2>/dev/null
if [ -e "$tmp/sig.killed" ]; then
  err "SIGTERM: engine did not exit within 10 s"
else
  # 128 + SIGTERM: a cut-off run is told apart from a completed one.
  [ "$rc" = 143 ] || err "SIGTERM: exit $rc, want 143; stderr: $(tail -3 "$tmp/sig.err")"
  wav "$tmp/osig/audio.wav"
  if [ "$wf" = bad ] || [ "${wn:-0}" -lt 24000 ] || [ "$wn" != "$wh" ]; then
    err "SIGTERM at 1 s: audio.wav has $wn frames, header says $wh; want equal and about 48000"
  fi
fi

# --duration and --exit-after: the run ends at whichever comes first.
# --duration counts from the audio loop's start, boot included (#111), so it
# must clear the boot (up to ~2 s on CI, longer under load; see the exit 3
# case below): 6 s.
run both1 --script "$tmp/silent.lua" --out "$tmp/ob1" --duration 6 --exit-after 30
[ "$rc" = 0 ] || err "--duration 6 --exit-after 30 exit $rc, want 0"
lt "$secs" 15 || err "--duration 6 --exit-after 30 took ${secs}s, want the duration to end it"
wav "$tmp/ob1/audio.wav"
[ "$wn" = 288000 ] || err "--duration 6: audio.wav '$wf $wc $wn', want 288000 frames"
run both2 --script "$tmp/silent.lua" --out "$tmp/ob2" --duration 30 --exit-after 0.3
[ "$rc" = 0 ] || err "--duration 30 --exit-after 0.3 exit $rc, want 0"
lt "$secs" 5 || err "--duration 30 --exit-after 0.3 took ${secs}s, want --exit-after to end it"
wav "$tmp/ob2/audio.wav"
if [ "$wf" = bad ] || [ "${wn:-0}" -le 0 ] || [ "${wn:-0}" -ge 1440000 ]; then
  err "--exit-after 0.3: audio.wav '$wf $wc $wn', want some frames, fewer than 30 s"
fi

# Without --out nothing is written; bad --duration values exit 2.
run noout --script "$tmp/silent.lua" --duration 6
[ "$rc" = 0 ] || err "--duration 6 without --out exit $rc, want 0"
# A --duration shorter than the boot ends the run before the script loads:
# exit 3, "script not run" (#113).
run short --script "$tmp/silent.lua" --duration 0.1
[ "$rc" = 3 ] || err "--duration 0.1 (shorter than the boot) exit $rc, want 3"
for v in inf nan 1e30 -1 abc ""; do
  run bad --script "$tmp/silent.lua" --duration "$v"
  [ "$rc" = 2 ] || err "--duration '$v' exit $rc, want 2"
done

if [ $fail = 0 ]; then echo "engine_audio: PASS"; else exit 1; fi
