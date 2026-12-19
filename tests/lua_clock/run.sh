#!/usr/bin/env bash
# `just test lua_clock` (ticket #112): clocks and metros run headless. The clock
# scheduler runs on the 48 kHz sample counter, metros on wall time (ADR 0025);
# the internal clock is the only source, at 90 BPM, with beat 0 at frame 0.
# Fixtures (fixtures/*.lua) run paced through the CLI with --duration.
# Clock timing is asserted on the sample counter: clock.sleep/clock.sync return
# the clock time/beat at which the scheduler woke the coroutine. The Lua
# resume latency (wall-clock event delivery) is only reported.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP lua_clock (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/lua_clock/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/lua_clock.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/lua_clock/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"

# run <name> <fixture> <duration>: run the engine paced; sets rc.
run() {
  "$bin" --headless --root "$tmp/root" --script "$fx/$2.lua" --duration "$3" \
    >"$tmp/$1.out" 2>"$tmp/$1.err" </dev/null
  rc=$?
  [ "$rc" = 0 ] || err "$2: exit $rc; stderr: $(tail -5 "$tmp/$1.err")"
  # The MIDI, Link and crow clock sources stay stubs (M4); nothing else may.
  stubs=$(/usr/bin/grep -E 'stub: (clock_(init|set_source|get_|internal_|scheduler_)|metro)' "$tmp/$1.err")
  [ -z "$stubs" ] || err "$2: clock/metro stub called: $(echo "$stubs" | head -3)"

}

# (a) clock.sleep(1) inside init() completes, 1 s later on the sample counter
# (wake within 3 blocks of the deadline).
run sleep sleep_init 2
line=$(/usr/bin/grep '^SLEEP-DONE ' "$tmp/sleep.out")
if [ -z "$line" ]; then
  err "clock.sleep(1) in init() never completed; out: $(tail -3 "$tmp/sleep.out")"
else
  res=$(echo "$line" | python3 -I -c "
import sys
_, before, woke, lua = sys.stdin.read().split()
late = (float(woke) - float(before) - 1.0) * 48000
print('ok' if -1e-3 <= late < 3 * 64 else 'bad', '%.1f' % late,
      '%.1f' % ((float(lua) - float(woke)) * 48000))
")
  read -r verdict late lua_late <<<"$res"
  [ "$verdict" = ok ] || err "clock.sleep(1) woke $late frames after its deadline, want 0..191"
  echo "lua_clock: clock.sleep(1) woke $late frames late (Lua resumed +$lua_late frames)"
fi

# (b) clock.sync(1/4) wakes on the quarter-beat grid: each wake frame is in
# [b, b+64) for the next boundary b, and consecutive wakes hit consecutive
# boundaries. The grid is anchored at frame 0, 90 BPM.
run sync sync 3
res=$(python3 -I - "$tmp/sync.out" <<'EOF'
import math, sys
grid = None
wakes = []
for line in open(sys.argv[1]):
    f = line.split()
    if f and f[0] == "INIT-GRID":
        grid = (float(f[1]), float(f[2]), float(f[3]))
    elif f and f[0] == "SYNC":
        wakes.append((int(f[1]), float(f[2]), float(f[3]), float(f[4])))
errors = []
if grid is None:
    errors.append("no INIT-GRID line")
else:
    s, b, tempo = grid
    if abs(tempo - 90) > 1e-9:
        errors.append("tempo %g, want 90" % tempo)
    # Beat 0 = frame 0: the beat read at init() matches the counter at
    # 1.5 beats/s, give or take the block the two reads may straddle.
    if abs(b - s * 1.5) > 64 / 32000 + 1e-9:
        errors.append("init beat %.6f vs counter %.6f s: want beat = 1.5 * s" % (b, s))
if len(wakes) < 16:
    errors.append("%d sync wakes, want 16" % len(wakes))
late_max = lua_max = 0
prev = None
for i, called, beat, lua in wakes:
    frame = round(beat * 32000)
    if prev is None:
        # The next boundary after the call; the counter may step one block
        # between the Lua read and the schedule call.
        c = round(called * 48000)
        b = (c // 8000 + 1) * 8000
        if b - c <= 64 and frame >= b + 8000:
            b += 8000
    else:
        b = prev + 8000
    late = frame - b
    late_max = max(late_max, late)
    lua_max = max(lua_max, lua * 48000 - frame)
    if not 0 <= late < 64:
        errors.append("wake %d at frame %d, boundary %d (%+d frames)" % (i, frame, b, late))
    prev = b
print("ERR" if errors else "OK", late_max, "%.0f" % lua_max, "; ".join(errors[:4]))
EOF
)
read -r verdict late_max lua_max detail <<<"$res"
[ "$verdict" = OK ] || err "clock.sync(1/4): $detail"
echo "lua_clock: clock.sync(1/4) worst wake +$late_max frames on the grid (Lua resumed up to +$lua_max frames)"

# (c) metro:stop() mid-period: no tick later than the stop + one period + 5 ms;
# the metro then restarts and ticks its count of 3.
run mstop metro_stop 1.5
res=$(python3 -I - "$tmp/mstop.out" <<'EOF'
import sys
stop = restart = period = None
before, after, again = [], [], []
for line in open(sys.argv[1]):
    f = line.split()
    if not f:
        continue
    if f[0] == "STOPPED":
        stop, period = float(f[1]), float(f[2])
    elif f[0] == "RESTART":
        restart = float(f[1])
    elif f[0] == "TICK":
        t = float(f[2])
        (again if restart is not None else after if stop is not None else before).append(t)
errors = []
if stop is None or restart is None:
    errors.append("no STOPPED/RESTART line")
else:
    if len(before) < 2:
        errors.append("%d ticks before stop, want >= 2" % len(before))
    late = [t - stop for t in after if t > stop + period + 0.005]
    if late:
        errors.append("tick %.1f ms after stop (limit %.0f ms)" % (late[0] * 1000, (period + 0.005) * 1000))
    if len(again) != 3:
        errors.append("%d ticks after restart with count 3, want 3" % len(again))
worst = max([t - stop for t in after], default=0) * 1000 if stop is not None else 0
print("ERR" if errors else "OK", len(after), "%.1f" % worst, "; ".join(errors))
EOF
)
read -r verdict nafter worst detail <<<"$res"
[ "$verdict" = OK ] || err "metro:stop(): $detail"
echo "lua_clock: metro:stop(): $nafter tick(s) after stop (latest +$worst ms)"

# (d) 32 metros at 10 ms each tick >= 95 times in 1 s of wall time.
run m32 metro32 1.5
line=$(/usr/bin/grep '^METRO32 ' "$tmp/m32.out")
read -r _ lo hi <<<"${line:-x 0 0}"
[ -n "$line" ] && [ "$lo" -ge 95 ] || err "32 metros at 10 ms: min ticks in 1 s '${lo}', want >= 95"
echo "lua_clock: 32 metros at 10 ms: $lo..$hi ticks in 1 s"

if [ $fail = 0 ]; then echo "lua_clock: PASS"; else exit 1; fi
