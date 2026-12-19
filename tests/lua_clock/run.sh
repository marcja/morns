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

# Plain --duration counts from the audio loop's start, boot included (#111),
# and since #113 the script loads only after the boot animation's fade-out
# (about 0.9 s idle, 2 s or more on a loaded CI runner), so a fixed margin
# would leave the window after init() load-dependent. With --inputs the
# duration counts from init done instead (docs/harness/input-format.md), so
# every run passes an empty input file: the window after init() is exact,
# paced or --fast.
noinputs="$tmp/no-inputs.json"
echo '{"format": "morns-inputs/1", "events": []}' >"$noinputs"
# Wall seconds the paced boot may take before a --fast run goes unpaced.
boot=3

# run <name> <fixture> <seconds after init> [--fast]: run the engine (paced
# unless --fast); sets rc.
run() {
  "$bin" --headless --root "$tmp/root" --script "$fx/$2.lua" --inputs "$noinputs" --duration "$3" ${4:+"$4"} \
    >"$tmp/$1.out" 2>"$tmp/$1.err" </dev/null
  rc=$?
  [ "$rc" = 0 ] || err "$2: exit $rc; stderr: $(tail -5 "$tmp/$1.err")"
  # The MIDI, Link and crow clock sources stay stubs (M4); nothing else may.
  stubs=$(/usr/bin/grep -E 'stub: (clock_(init|set_source|get_|internal_|scheduler_)|metro)' "$tmp/$1.err")
  [ -z "$stubs" ] || err "$2: clock/metro stub called: $(echo "$stubs" | head -3)"

}

# run_stalled <name> <fixture> <duration>: as run (paced), stopping the engine
# for 200 ms four times once init() has run (its INIT-GRID line; the boot
# takes seconds on CI) (#160).
run_stalled() {
  "$bin" --headless --root "$tmp/root" --script "$fx/$2.lua" --inputs "$noinputs" --duration "$3" \
    >"$tmp/$1.out" 2>"$tmp/$1.err" </dev/null &
  pid=$!
  for _ in $(seq 1 200); do
    /usr/bin/grep -q '^INIT-GRID' "$tmp/$1.out" 2>/dev/null && break
    sleep 0.05
  done
  sleep 0.2
  for _ in 1 2 3 4; do
    kill -STOP "$pid" 2>/dev/null; sleep 0.2; kill -CONT "$pid" 2>/dev/null; sleep 0.13
  done
  wait "$pid"
  rc=$?
  [ "$rc" = 0 ] || err "$2 (stalled): exit $rc; stderr: $(tail -5 "$tmp/$1.err")"
}

# (a) clock.sleep(1) inside init() completes, 1 s later on the sample counter
# (wake within 3 blocks of the deadline). check_sleep <mode>: paced, or fast,
# where the driver waits for due clock events and their Lua handlers, so the
# wake is exact (0 frames late) and Lua resumes in the same block.
check_sleep() {
  if [ "$1" = fast ]; then run sleep_fast sleep_init 2 --fast; o="sleep_fast"; else run sleep sleep_init 2; o="sleep"; fi
  line=$(/usr/bin/grep '^SLEEP-DONE ' "$tmp/$o.out")
  if [ -z "$line" ]; then
    err "$1: clock.sleep(1) in init() never completed; out: $(tail -3 "$tmp/$o.out")"
    return
  fi
  res=$(echo "$line" | python3 -I -c "
import sys
_, before, woke, lua = sys.stdin.read().split()
late = (float(woke) - float(before) - 1.0) * 48000
lua_late = (float(lua) - float(woke)) * 48000
ok = -1e-3 <= late < 3 * 64
if '$1' == 'fast':
    ok = ok and abs(late) < 1e-3 and abs(lua_late) < 1e-3
print('ok' if ok else 'bad', '%.1f' % late, '%.1f' % lua_late)
")
  read -r verdict late lua_late <<<"$res"
  [ "$verdict" = ok ] || err "$1: clock.sleep(1) woke $late frames after its deadline, Lua +$lua_late (want 0..191; --fast: 0 and 0)"
  echo "lua_clock: $1: clock.sleep(1) woke $late frames late (Lua resumed +$lua_late frames)"
}
check_sleep paced
check_sleep fast

# (b) clock.sync(1/4) wakes on the quarter-beat grid: each wake frame is in
# [b, b+64) for the next boundary b, and consecutive wakes hit consecutive
# boundaries. The grid is anchored at frame 0, 90 BPM.
# check_sync <mode>: under --fast every wake is exactly on its boundary and
# Lua resumes in that block, as paced on an idle machine.
# stalled: paced, but the engine is stopped (SIGSTOP) for 200 ms four times,
# longer than a quarter beat (167 ms), so each stop spans a sync boundary and
# the driver catches up over it in a burst of back-to-back blocks; the paced
# hold (#160) keeps every wake exact, and must never give up on a block.
check_sync() {
case $1 in
  fast) run sync_fast sync 3 --fast; o=sync_fast ;;
  stalled) run_stalled sync_stalled sync 3; o=sync_stalled ;;
  *) run sync sync 3; o=sync ;;
esac
res=$(python3 -I - "$tmp/$o.out" "$1" <<'EOF'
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
late_max = lua_max = lua_missed = 0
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
    if sys.argv[2] == "stalled" and late != 0 and round(called * 48000) >= b:
        # Lua itself resumed the coroutine after this boundary, so it called
        # clock.sync too late for it (upstream then wakes at once): a Lua
        # stall, not the scheduler's. Counted, not failed.
        lua_missed += 1
    elif sys.argv[2] == "stalled" and late != 0:
        errors.append("stalled: wake %d at frame %d, boundary %d (%+d frames): want exact" % (i, frame, b, late))
    elif sys.argv[2] == "fast" and (late != 0 or lua * 48000 - frame > 1e-3):
        errors.append("--fast wake %d at frame %d, boundary %d, Lua at %.0f: want exact" % (i, frame, b, lua * 48000))
    elif not 0 <= late < 64:
        errors.append("wake %d at frame %d, boundary %d (%+d frames)" % (i, frame, b, late))
    prev = b
if sys.argv[2] == "stalled":
    lua_max = "%.0f frames; %d sync(s) called after their boundary" % (lua_max, lua_missed)
    if lua_missed > 8:
        errors.append("%d of %d syncs called after their boundary, want at most 8 (2 per stop)" % (lua_missed, len(wakes)))
else:
    lua_max = "%.0f frames" % lua_max
print("|".join(["ERR" if errors else "OK", str(late_max), lua_max, "; ".join(errors[:4])]))
EOF
)
IFS='|' read -r verdict late_max lua_max detail <<<"$res"
[ "$verdict" = OK ] || err "$1: clock.sync(1/4): $detail"
if [ "$1" = stalled ]; then
  held=$(/usr/bin/grep -o 'held [0-9]* paced block(s) for a due clock event; [0-9]* cut off' "$tmp/$o.err")
  xr=$(/usr/bin/grep -o 'xruns=[0-9]*' "$tmp/$o.err")
  case "$held" in
    *"; 0 cut off") ;;
    "") err "stalled: $xr but no paced hold: each 200 ms stop spans a boundary" ;;
    *) err "stalled: the paced hold gave up: $held" ;;
  esac
  echo "lua_clock: stalled: $xr, $held"
fi
# Diagnostics: late scheduler wakes, a failed timer policy, driver xruns.
/usr/bin/grep -E '^clock_scheduler:|audio stop' "$tmp/$o.err" | sed "s/^/lua_clock: $1: /"
echo "lua_clock: $1: clock.sync(1/4) worst wake +$late_max frames on the grid (Lua resumed up to +$lua_max)"
}
check_sync paced
check_sync stalled
check_sync fast

# (c) metro:stop() mid-period: no tick after the stop (the ticket allows one
# period + 5 ms); the metro then restarts and ticks its count of 3.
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
    # The ticket allows one period + 5 ms; with the generation check under the
    # metro's lock no tick may be posted once metro_stop has returned.
    if after:
        errors.append("%d tick(s) after stop, first +%.1f ms; want none" % (len(after), (after[0] - stop) * 1000))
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
/usr/bin/grep '^METRO32-WORST ' "$tmp/m32.out" | sed 's/^/lua_clock: /'
# (d2) time = 0 is clamped to 1 ms: the zero-period metro ticks at most about
# 1000/s, and a 100 ms metro beside it still ticks on time (<= 30 ms late).
run mzero metro_zero 1.5
line=$(/usr/bin/grep '^METRO-ZERO ' "$tmp/mzero.out")
zres=$(echo "${line:-x 0 0 999}" | python3 -I -c "
import sys
_, zn, bn, worst = sys.stdin.read().split()
zn, bn, worst = int(zn), int(bn), float(worst)
print('OK' if 0 < zn <= 1100 and bn >= 8 and worst <= 30 else 'BAD', zn, bn, worst)")
case "$zres" in OK*) ;; *) err "metro time=0: '$zres' (want zero-metro ticks 1..1100, >= 8 ticks of the 100 ms metro, <= 30 ms late)";; esac
echo "lua_clock: metro time=0: zero-metro/100ms-metro ticks, worst late ms: ${zres#* }"

# Diagnostics (#153): ticks the metro thread posted late, and a failed policy.
/usr/bin/grep -h '^metro:' "$tmp/mstop.err" "$tmp/m32.err" | head -5 | sed 's/^/lua_clock: /'

# (e) --fast gates clocks but not metros yet: a metro started under --fast
# logs one fast-metro-unsupported compat record.
"$bin" --headless --root "$tmp/root" --script "$fx/metro_stop.lua" --inputs "$noinputs" --duration 1 --fast \
  --out "$tmp/mfast" >"$tmp/mfast.out" 2>"$tmp/mfast.err" </dev/null
n=$(/usr/bin/grep -c '"category":"fast-metro-unsupported"' "$tmp/mfast/compat.jsonl" 2>/dev/null)
[ "${n:-0}" = 1 ] || err "--fast metro: ${n:-0} fast-metro-unsupported compat records, want 1"

# A script without metros logs none (the core metros are not the script's).
"$bin" --headless --root "$tmp/root" --script "$fx/no_metro.lua" --inputs "$noinputs" --duration 0.5 --fast \
  --out "$tmp/nfast" >"$tmp/nfast.out" 2>"$tmp/nfast.err" </dev/null
n=$(/usr/bin/grep -c '"category":"fast-metro-unsupported"' "$tmp/nfast/compat.jsonl" 2>/dev/null)
[ "${n:-0}" = 0 ] || err "--fast, no script metro: ${n} fast-metro-unsupported compat records, want 0"

# (f) A clock.sleep(0) spinner cannot hold the --fast driver: each block waits
# only for events due when its wait began. The run stays fast and a
# clock.sleep(0.5) beside the spinner wakes on its deadline frame, as paced.
for mode in paced fast; do
  t0=$(python3 -I -c 'import time; print(time.time())')
  if [ "$mode" = fast ]; then run "spin_$mode" spin 1 --fast; else run "spin_$mode" spin 1; fi
  secs=$(python3 -I -c "import time; print('%.1f' % (time.time() - $t0))")
  line=$(/usr/bin/grep '^SPIN-SLEEP ' "$tmp/spin_$mode.out")
  late=$(echo "${line:-x 0 99}" | python3 -I -c "
import sys
_, before, woke = sys.stdin.read().split()
print('%.1f' % abs((float(woke) - float(before) - 0.5) * 48000))")
  if [ -z "$line" ] || [ "$late" != 0.0 ]; then
    err "$mode spinner: clock.sleep(0.5) woke ${late} frames late, want 0"
    # Diagnostics (#160): late scheduler wakes with its poll history, xruns.
    /usr/bin/grep -E '^clock_scheduler:|audio stop' "$tmp/spin_$mode.err" | sed "s/^/lua_clock: $mode spinner: /"
  fi
  if [ "$mode" = paced ]; then
    # #160: a clock.sleep(0) loop resumes at most once per block (upstream
    # polls every 1 ms), so it cannot keep the timer-priority scheduler and
    # the Lua thread in a busy ping-pong that starves the audio driver.
    load=$(python3 -I - "$tmp/spin_$mode.err" <<'EOF'
import re, sys
t = open(sys.argv[1]).read()
f = re.search(r"audio stop: frames=(\d+)", t)
r = re.search(r"clock_scheduler: (\d+) polls, (\d+) resumes posted", t)
if not f or not r:
    print("bad no load summary")
else:
    blocks, polls, res = int(f.group(1)) // 64, int(r.group(1)), int(r.group(2))
    print("ok" if res <= blocks + 16 and polls <= 4 * blocks + 64 else "bad",
          "%d resumes and %d scheduler polls in %d blocks" % (res, polls, blocks))
EOF
)
    [ "${load%% *}" = ok ] || err "paced spinner: ${load#* }; want at most one resume and 4 polls per block"
  fi
  if [ "$mode" = fast ]; then
    # Paced through the boot (up to $boot s), then fast.
    python3 -I -c "import sys; sys.exit(0 if float('$secs') < 5 + $boot else 1)" ||
      err "--fast spinner: a 1 s run (plus boot) took ${secs} s of wall time, want < $((5 + boot))"
  fi
  echo "lua_clock: $mode spinner: clock.sleep(0.5) +$late frames, run took ${secs} s"
done

if [ $fail = 0 ]; then echo "lua_clock: PASS"; else exit 1; fi
