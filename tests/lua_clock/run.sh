#!/usr/bin/env bash
# `just test lua_clock` (ticket #112): clocks and metros run headless. The clock
# scheduler runs on the 48 kHz sample counter, metros on wall time (ADR 0025)
# except under --fast, where they too run on the counter (#148);
# the internal clock is the only source, at 90 BPM, with beat 0 at frame 0.
# Fixtures (fixtures/*.lua) run paced through the CLI with --duration.
# Clock timing is asserted on the sample counter: clock.sleep/clock.sync return
# the due value, the sleep's deadline or the sync's target beat, not the
# counter the scheduler saw when it posted the resume (frame-addressed
# delivery, decision #167). The fixtures bracket each schedule call with
# counter reads, so the expected value is exact. The Lua resume latency
# (wall-clock event delivery) is only reported.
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

# run_stalled <name> <fixture> <duration> <marker> <delay> <stops> <stop s>:
# as run (paced), stopping the engine (SIGSTOP) <stops> times for <stop s>
# each, 0.13 s apart, starting <delay> s after init() has printed <marker>
# (the boot takes seconds on CI) (#160). The driver then catches up in a
# burst of back-to-back blocks, faster than the clock scheduler polls.
run_stalled() {
  "$bin" --headless --root "$tmp/root" --script "$fx/$2.lua" --inputs "$noinputs" --duration "$3" \
    >"$tmp/$1.out" 2>"$tmp/$1.err" </dev/null &
  pid=$!
  for _ in $(seq 1 200); do
    /usr/bin/grep -q "^$4" "$tmp/$1.out" 2>/dev/null && break
    sleep 0.05
  done
  sleep "$5"
  for _ in $(seq 1 "$6"); do
    kill -STOP "$pid" 2>/dev/null; sleep "$7"; kill -CONT "$pid" 2>/dev/null; sleep 0.13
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
# late: blocks the counter stepped between Lua's read and the schedule call
# (the value is the deadline, decision #167); Lua cannot resume before it.
ok = -1e-3 <= late < 3 * 64 and lua_late > -1e-3
if '$1' == 'fast':
    ok = ok and abs(late) < 1e-3 and abs(lua_late) < 1e-3
print('ok' if ok else 'bad', '%.1f' % late, '%.1f' % lua_late)
")
  read -r verdict late lua_late <<<"$res"
  [ "$verdict" = ok ] || err "$1: clock.sleep(1) returned before + 1 s +$late frames, Lua resumed +$lua_late after it (want 0..191 and >= 0; --fast: 0 and 0)"
  echo "lua_clock: $1: clock.sleep(1) returned before + 1 s +$late frames (the schedule call's block); Lua resumed +$lua_late frames after it"
}
check_sleep paced
check_sleep fast

# stalled_xruns <name> <label>: a stalled run must have caught up (#160).
stalled_xruns() {
  xr=$(/usr/bin/grep -o 'xruns=[0-9]*' "$tmp/$1.err" | head -1)
  [ "${xr#xruns=}" -ge 1 ] 2>/dev/null || err "$2: '${xr}' after SIGSTOP: want at least one catch-up"
}

# (b) clock.sync(1/4) returns its target beat, on the quarter-beat grid,
# exactly: first the boundary after the counter the scheduler read in the
# schedule call (bracketed by the fixture), then each next boundary. The grid is anchored at frame 0, 90 BPM.
# check_sync <mode>: under --fast Lua also resumes in that block.
# stalled: paced, but the engine is stopped (SIGSTOP) for 200 ms four times,
# longer than a quarter beat (167 ms), so each stop spans a sync boundary and
# the driver catches up over it in a burst of back-to-back blocks; the values
# stay exact (#160, decision #167: no wait on the driver).
check_sync() {
case $1 in
  fast) run sync_fast sync 3 --fast; o=sync_fast ;;
  stalled) run_stalled sync_stalled sync 3 INIT-GRID 0.2 4 0.2; o=sync_stalled ;;
  *) run sync sync 3; o=sync ;;
esac
res=$(python3 -I - "$tmp/$o.out" "$1" <<'EOF'
import sys
grid = None
wakes = []
for line in open(sys.argv[1]):
    f = line.split()
    if f and f[0] == "INIT-GRID":
        grid = (float(f[1]), float(f[2]), float(f[3]))
    elif f and f[0] == "SYNC":
        wakes.append((int(f[1]), float(f[2]), float(f[3]), float(f[4]), float(f[5]), float(f[6])))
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
for i, called, beat, lua, before, after in wakes:
    exact = beat * 32000
    frame = round(exact)
    # The first sync takes the first boundary strictly after the counter the
    # scheduler read, which lies in [before, after]; each later one counts
    # from the previous target (upstream), however late Lua resumed.
    if prev is None:
        lo = (round(before * 48000) // 8000 + 1) * 8000
        hi = (round(after * 48000) // 8000 + 1) * 8000
    else:
        lo = hi = prev + 8000
    late_max = max(late_max, frame - lo)
    lua_max = max(lua_max, lua * 48000 - frame)
    if abs(exact - frame) > 1e-6 or not lo <= frame <= hi or frame % 8000:
        errors.append("wake %d returned beat %.12f (frame %.3f), want the boundary %d..%d" % (i, beat, exact, lo, hi))
    elif lua * 48000 < frame - 1e-3:
        errors.append("wake %d: Lua resumed at frame %.0f, before the returned beat's frame %d" % (i, lua * 48000, frame))
    elif sys.argv[2] == "fast" and lua * 48000 - frame > 1e-3:
        errors.append("--fast wake %d at frame %d, Lua at %.0f: want the same block" % (i, frame, lua * 48000))
    prev = frame
print("|".join(["ERR" if errors else "OK", str(late_max), "%.0f" % lua_max, "; ".join(errors[:4])]))
EOF
)
IFS='|' read -r verdict late_max lua_max detail <<<"$res"
[ "$verdict" = OK ] || err "$1: clock.sync(1/4): $detail"
[ "$1" = stalled ] && stalled_xruns "$o" "stalled sync"
# Diagnostics: late scheduler wakes, a failed timer policy, driver xruns.
/usr/bin/grep -E '^clock_scheduler:|audio stop' "$tmp/$o.err" | sed "s/^/lua_clock: $1: /"
echo "lua_clock: $1: clock.sync(1/4) values exact, worst +$late_max frames off (Lua resumed up to +$lua_max frames)"
}
check_sync paced
check_sync stalled
check_sync fast

# (b2) clock.sleep(0.1) sixteen times returns its deadline exactly: the counter
# the scheduler read in the schedule call (bracketed by the fixture) plus
# 0.1 s, on the block grid (#160). check_sleeps <mode>: paced, or stalled as
# in (b): each 200 ms stop spans a deadline.
check_sleeps() {
if [ "$1" = stalled ]; then run_stalled sleeps_stalled sleeps 2.5 SLEEPS-START 0.2 4 0.2; o=sleeps_stalled
else run sleeps sleeps 2.5; o=sleeps; fi
res=$(python3 -I - "$tmp/$o.out" <<'EOF'
import sys
errors = []
n = lua_max = 0
for line in open(sys.argv[1]):
    f = line.split()
    if not f or f[0] != "SLEEP":
        continue
    n += 1
    i, woke, lua, before, after = int(f[1]), float(f[2]), float(f[3]), float(f[4]), float(f[5])
    exact = woke * 48000 - 4800
    frame = round(exact)
    lua_max = max(lua_max, lua * 48000 - woke * 48000)
    if abs(exact - frame) > 1e-3 or frame % 64 or not round(before * 48000) <= frame <= round(after * 48000):
        errors.append("wake %d returned %.9f: deadline - 0.1 s at frame %.3f, want a block in %d..%d"
                      % (i, woke, exact, round(before * 48000), round(after * 48000)))
    elif lua < woke - 1e-9:
        errors.append("wake %d: Lua resumed at %.9f, before the returned deadline %.9f" % (i, lua, woke))
if n < 16:
    errors.append("%d sleep wakes, want 16" % n)
print("|".join(["ERR" if errors else "OK", "%.0f" % lua_max, "; ".join(errors[:4])]))
EOF
)
IFS='|' read -r verdict lua_max detail <<<"$res"
[ "$verdict" = OK ] || err "$1: clock.sleep(0.1): $detail"
[ "$1" = stalled ] && stalled_xruns "$o" "stalled sleeps"
echo "lua_clock: $1: clock.sleep(0.1) values exact (Lua resumed up to +$lua_max frames)"
}
check_sleeps paced
check_sleeps stalled

# (b3) Resumes due at the same poll reach Lua in due order (#160): two sleeps
# due two blocks apart, the later one in the lower scheduler slot, with one
# 1 s stop across both deadlines.
run_stalled order order 2 ORDER-START 0.4 1 1.0
res=$(python3 -I - "$tmp/order.out" <<'EOF'
import sys
seen = []
for line in open(sys.argv[1]):
    f = line.split()
    if f and f[0] == "ORDER":
        seen.append((f[1], round((float(f[3]) - float(f[2])) * 48000)))
names = [n for n, _ in seen]
errors = []
if names != ["early", "late"]:
    errors.append("Lua resumed %s, want early then late" % (names or "nothing"))
else:
    early, late = seen[0][1], seen[1][1]
    if not 43200 <= early <= 43200 + 256 or not 0 < late - early <= 128:
        errors.append("values %+d/%+d frames after init, want 43200.. and late after early" % (early, late))
print("|".join(["ERR" if errors else "OK", " ".join("%s:%d" % s for s in seen), "; ".join(errors)]))
EOF
)
IFS='|' read -r verdict seen detail <<<"$res"
[ "$verdict" = OK ] || err "due order: $detail"
stalled_xruns order "due order"
echo "lua_clock: due order: $seen"

# (b4) A clock start resets the beat to 0 and each waiting sync's target to 0
# (upstream): that sync resumes at once and returns the beat the scheduler
# saw snapped down to its quarter-beat grid, never more than the beat Lua
# resumed at; later syncs count from it, a quarter beat each (#160).
run reset reset 2.5
res=$(python3 -I - "$tmp/reset.out" <<'EOF'
import sys
wakes, restart = [], None
for line in open(sys.argv[1]):
    f = line.split()
    if f and f[0] == "RSYNC":
        wakes.append((int(f[1]), float(f[2]), float(f[3])))
    elif f and f[0] == "RESTART":
        restart = float(f[1])
errors = []
block = 64 / 32000  # one block in beats at 90 BPM
after = None
for n, (i, beat, lua) in enumerate(wakes):
    if abs(beat * 4 - round(beat * 4)) > 1e-6:
        errors.append("wake %d returned %.12f, off the quarter-beat grid" % (i, beat))
    if lua < beat - 1e-9:
        errors.append("wake %d: Lua resumed at beat %.9f, before the returned %.9f" % (i, lua, beat))
    if n and after is None and beat < wakes[n - 1][1]:
        after = n
        if not 0 <= beat <= max(lua, 0) + block:
            errors.append("reset wake %d returned %.12f, want the snapped beat in 0..%.6f" % (i, beat, lua))
    elif n and abs(beat - wakes[n - 1][1] - 0.25) > 1e-9:
        errors.append("wake %d returned %.12f, want the previous + 1/4" % (i, beat))
if restart is None or after is None:
    errors.append("no reset seen (restart %s, %d wakes)" % (restart, len(wakes)))
elif len(wakes) - after < 3:
    errors.append("%d wakes after the reset, want 3 or more" % (len(wakes) - after))
seen = "reset wake returned %.6f (Lua at %.6f)" % (wakes[after][1], wakes[after][2]) if after else "-"
print("|".join(["ERR" if errors else "OK", seen, "; ".join(errors[:4])]))
EOF
)
IFS='|' read -r verdict seen detail <<<"$res"
[ "$verdict" = OK ] || err "clock start: $detail"
echo "lua_clock: clock start: $seen"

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

# (e) --fast gates the driver on metro deadlines too (#148): under --fast a
# metro's deadlines are frames on the sample counter, counted from the
# metro_start call, and the driver holds at the block a tick falls due in
# until its handler has run. A 10 ms metro (480 frames) started at counter S
# ticks at S + ceil(480 k / 64) * 64 exactly under --fast, and the paced run's
# ticks land on the same frames within one block (wall-time wake-ups jitter,
# so 90% of them, and every one within 4 blocks).
run mfast_paced metro_fast 0.8
run mfast metro_fast 0.8 --fast
res=$(python3 -I - "$tmp/mfast_paced.out" "$tmp/mfast.out" <<'EOF'
import sys
def ticks(path):
    start, out = None, {}
    for line in open(path):
        f = line.split()
        if f and f[0] == "MSTART":
            start = round(float(f[1]) * 48000)
        elif f and f[0] == "MTICK" and start is not None:
            out[int(f[1])] = round(float(f[2]) * 48000) - start
    return out
paced, fast = ticks(sys.argv[1]), ticks(sys.argv[2])
errors = []
if len(fast) != 40 or len(paced) != 40:
    errors.append("%d paced / %d --fast ticks, want 40 each" % (len(paced), len(fast)))
for k in sorted(fast):
    want = -(-480 * k // 64) * 64
    if fast[k] != want:
        errors.append("--fast tick %d at start +%d frames, want +%d" % (k, fast[k], want))
        break
diffs = [paced[k] - fast[k] for k in sorted(fast) if k in paced]
near = sum(1 for d in diffs if abs(d) <= 64)
if diffs and (near < 0.9 * len(diffs) or max(abs(d) for d in diffs) > 4 * 64):
    errors.append("paced - --fast tick frames %s: want 90%% within one block, all within 4" % diffs[:12])
worst = max([abs(d) for d in diffs], default=0)
print("|".join(["ERR" if errors else "OK", "%d/%d" % (near, len(diffs)), str(worst), "; ".join(errors[:3])]))
EOF
)
IFS='|' read -r verdict near worst detail <<<"$res"
[ "$verdict" = OK ] || err "--fast metro: $detail"
echo "lua_clock: --fast metro: ticks exact on the counter; paced within one block: $near (worst $worst frames)"
/usr/bin/grep -E '^metro:|audio stop' "$tmp/mfast.err" | sed 's/^/lua_clock: --fast metro: /'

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
    err "$mode spinner: clock.sleep(0.5) returned before + 0.5 s +${late} frames, want 0"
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
  echo "lua_clock: $mode spinner: clock.sleep(0.5) returned before + 0.5 s +$late frames, run took ${secs} s"
done

if [ $fail = 0 ]; then echo "lua_clock: PASS"; else exit 1; fi
