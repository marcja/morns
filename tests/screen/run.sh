#!/usr/bin/env bash
# `just test screen` (ticket #113): the screen:morns io type draws the script's
# 128x64 screen with cairo, writes <out>/png/<frame>.png every --png-every ms
# and <out>/screen-final.png at exit; screen.text_extents and
# _norns.screen_export_png work; the boot animation ends before the script
# loads and startup_status keeps the --script-loaded script.
# PNGs compare by level (compare_png.py). Engine output against the
# engine-made golden must match exactly; the ticket's tolerance (per pixel
# within 1 of 16, at most 0.5% of pixels further off) is for reference norns. Never builds: run `just build morns-engine`
# first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
cmp="$here/compare_png.py"
golden="$here/fixtures/expected.png"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP screen (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/screen/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/screen.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/screen/run.sh:1: error: $*"; fail=1; }
pass() { echo "screen: PASS $*"; }

newroot() { rm -rf "${tmp:?}/root"; mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data"; }
# run <name> <args...>: runs the engine, log in $tmp/<name>.log; returns its status.
run() {
  local name=$1
  shift
  newroot
  "$bin" --headless --root "$tmp/root" "$@" >"$tmp/$name.log" 2>&1
}
same() { python3 -I "$cmp" "$1" "$2" --max-diff 0 --max-frac 0 >"$tmp/cmp.txt" 2>&1; }
# blank <png>: every pixel at level 0.
blank() { ! python3 -I "$cmp" "$1" --ascii | /usr/bin/grep -q '[^.]'; }

# 1. The golden fixture, PNGs every 100 ms, the final screen.
if run draw --script "$here/fixtures/draw.lua" --out "$tmp/o1" --duration 6 --png-every 100; then
  n=$(/bin/ls "$tmp/o1/png" | /usr/bin/grep -c '^[0-9]\{9\}\.png$')
  [ "$n" = 60 ] || err "draw: expected 60 png/ files at 100 ms over 6 s, got $n"
  [ -f "$tmp/o1/png/000004800.png" ] && [ -f "$tmp/o1/png/000288000.png" ] \
    || err "draw: png/ names are not 9-digit multiples of 4800 frames: $(/bin/ls "$tmp/o1/png" | head -3)"
  if [ -f "$tmp/o1/screen-final.png" ]; then
    levels=$(python3 -I "$cmp" "$tmp/o1/screen-final.png" --level 64 32 --level 2 2 --level 127 2 \
      --level 10 26 --level 10 27 --level 11 27 | tr '\n' ' ')
    # (64,32) circle center at 8, (2,2) inside the border at 0, (127,2) the
    # right edge of the level-15 border (see the PR: with aa off, as after
    # the boot animation on norns, x=0 of the stroke falls outside), and the
    # top-left of the "m" of the text at level 8 ((10,26), (10,27) lit,
    # (11,27) not).
    [ "$levels" = "8 0 15 8 8 0 " ] ||
      err "draw: levels at (64,32) (2,2) (127,2) (10,26) (10,27) (11,27) are $levels, want 8 0 15 8 8 0"
    same "$tmp/o1/screen-final.png" "$tmp/o1/png/000288000.png" \
      || err "draw: screen-final.png differs from the last png/ frame: $(cat "$tmp/cmp.txt")"
    if [ "${MORNS_RECORD_GOLDEN:-0}" = 1 ]; then
      cp "$tmp/o1/screen-final.png" "$golden" && echo "screen: recorded $golden"
    fi
    same "$tmp/o1/screen-final.png" "$golden" \
      || err "draw: screen-final.png differs from fixtures/expected.png: $(cat "$tmp/cmp.txt")"
    [ $fail = 0 ] && pass "draw golden ($(cat "$tmp/cmp.txt"))"
  else
    err "draw: no screen-final.png"
  fi
else
  err "draw: engine failed (status $?): $(tail -5 "$tmp/draw.log")"
fi

# 2. text_extents returns numbers (screen_results without sem_init).
cat >"$tmp/extents.lua" <<'EOF'
function init()
  screen.font_face(1)
  screen.font_size(8)
  local w, h = screen.text_extents("morns")
  print(string.format("EXTENTS %s %s", tostring(w), tostring(h)))
end
EOF
if run extents --script "$tmp/extents.lua"; then
  ext=$(/usr/bin/grep '^EXTENTS ' "$tmp/extents.log" | head -1)
  # shellcheck disable=SC2086 # split "EXTENTS w h" into words
  set -- $ext
  if [ $# = 3 ] && [ "$2" -ge 20 ] 2>/dev/null && [ "$2" -le 30 ] && [ "$3" -ge 4 ] && [ "$3" -le 8 ]; then
    pass "text_extents ($2 x $3)"
  else
    err "text_extents: want width 20..30 and height 4..8, got '$ext'"
  fi
else
  err "extents: engine failed: $(tail -5 "$tmp/extents.log")"
fi

# 3. _norns.screen_export_png to a virtual-home path lands in the root.
cat >"$tmp/export.lua" <<'EOF'
function init()
  screen.level(15)
  screen.rect(10, 10, 20, 20)
  screen.fill()
  _norns.screen_export_png(_path.data .. "export.png")
end
EOF
if run export --script "$tmp/export.lua"; then
  if [ -f "$tmp/root/dust/data/export.png" ]; then
    lv=$(python3 -I "$cmp" "$tmp/root/dust/data/export.png" --level 20 20)
    if [ "$lv" = 15 ]; then
      pass "screen_export_png"
    else
      err "export: level at (20,20) is $lv, want 15"
    fi
  else
    err "export: no <root>/dust/data/export.png"
  fi
else
  err "export: engine failed: $(tail -5 "$tmp/export.log")"
fi

# 3b. screen.peek reads levels back (screen_results without sem_init).
cat >"$tmp/peek.lua" <<'EOF'
function init()
  screen.level(15)
  screen.rect(10, 10, 4, 4)
  screen.fill()
  screen.level(5)
  screen.rect(14, 10, 2, 4)
  screen.fill()
  local s = screen.peek(12, 11, 5, 1)
  print("PEEK " .. table.concat({ s:byte(1, -1) }, " "))
end
EOF
if run peek --script "$tmp/peek.lua"; then
  got=$(/usr/bin/grep '^PEEK ' "$tmp/peek.log" | head -1)
  if [ "$got" = "PEEK 15 15 5 5 0" ]; then
    pass "screen.peek"
  else
    err "peek: got '$got', want 'PEEK 15 15 5 5 0'"
  fi
else
  err "peek: engine failed: $(tail -5 "$tmp/peek.log")"
fi

# 4. Boot handshake: 13 s of wall time (past matron's 12 s startup timeout).
# The script stays loaded and the boot animation is gone: every png/ frame
# from 4 s on is the fixture's screen (the boot takes ~0.9 s on an idle Mac,
# ~2 s on the CI runner).
if run boot --script "$here/fixtures/draw.lua" --out "$tmp/o4" --duration 13 --png-every 1000; then
  /usr/bin/grep -q 'norns.startup_status.ok' "$tmp/boot.log" || err "boot: startup_status.ok never ran"
  /usr/bin/grep -q 'NO SCRIPT\|SUPERCOLLIDER FAIL\|startup timed out' "$tmp/boot.log" \
    && err "boot: startup cleared the script: $(/usr/bin/grep 'SCRIPT ERROR\|timed out' "$tmp/boot.log" | head -2)"
  clears=$(/usr/bin/grep -c '^# script clear' "$tmp/boot.log")
  [ "$clears" = 1 ] || err "boot: '# script clear' printed $clears times, want 1 (the load itself)"
  ok_line=$(/usr/bin/grep -n 'norns.startup_status.ok' "$tmp/boot.log" | head -1 | cut -d: -f1)
  load_line=$(/usr/bin/grep -n '^# script load' "$tmp/boot.log" | head -1 | cut -d: -f1)
  [ -n "$ok_line" ] && [ -n "$load_line" ] && [ "$ok_line" -lt "$load_line" ] \
    || err "boot: the script loaded before startup was ready"
  k=4
  while [ $k -le 13 ]; do
    f=$(printf '%s/o4/png/%09d.png' "$tmp" $((k * 48000)))
    same "$f" "$golden" || err "boot: png/ at ${k} s is not the fixture's screen: $(cat "$tmp/cmp.txt")"
    k=$((k + 1))
  done
  same "$tmp/o4/screen-final.png" "$golden" || err "boot: screen-final.png is not the fixture's screen"
  [ $fail = 0 ] && pass "boot handshake (13 s, script kept, no boot animation)"
else
  err "boot: engine failed: $(tail -5 "$tmp/boot.log")"
fi

# 4b. Short runs, paced and --fast: the screen thread drains before the
# screen io is destroyed, so screen-final.png shows the script's drawing; a
# run that ends before startup is ready skips the script and leaves the blank
# screen the boot animation ends on.
loaded=0
for d in 0.3 0.7 6; do
  for mode in paced fast; do
    flag=""
    [ $mode = fast ] && flag=--fast
    name="short-$d-$mode"
    # shellcheck disable=SC2086 # $flag is empty or one word
    run "$name" --script "$here/fixtures/draw.lua" --out "$tmp/$name" --duration $d $flag
    rc=$?
    if [ $rc = 0 ] && /usr/bin/grep -q '^# script init' "$tmp/$name.log"; then
      loaded=$((loaded + 1))
      same "$tmp/$name/screen-final.png" "$golden" ||
        err "$name: script ran but screen-final.png is not its screen: $(cat "$tmp/cmp.txt")"
    elif [ $rc = 3 ] && /usr/bin/grep -q 'not loaded' "$tmp/$name.log"; then
      # Script not run (exit 3): the blank screen the boot animation ends on.
      blank "$tmp/$name/screen-final.png" || err "$name: no script, but screen-final.png is not blank"
    else
      err "$name: exit $rc, want 0 with init() run or 3 'not loaded': $(tail -3 "$tmp/$name.log")"
    fi
  done
done
[ $loaded -ge 2 ] || err "short runs: the script ran in $loaded of 6 runs, want at least the two 6 s ones"
[ $fail = 0 ] && pass "short runs ($loaded of 6 loaded the script)"

# 4c. A flooded screen queue at exit: init() posts slow text events faster
# than the screen thread draws them, so the queue (16384) fills and its
# emergency clear resets it (upstream behavior, which may drop part of the
# redraw too), and --fast ends the run right after init(). The screen thread
# must still stop (no hang in the exit join) and screen-final.png is written.
cat >"$tmp/flood.lua" <<'EOF'
dofile(FIXTURE)
local draw_init = init
function init()
  for _ = 1, 60000 do
    screen.text("flood the screen queue with slow text events")
  end
  draw_init()
end
EOF
sed "s|FIXTURE|'$here/fixtures/draw.lua'|" "$tmp/flood.lua" >"$tmp/flood2.lua"
newroot
"$bin" --headless --root "$tmp/root" --script "$tmp/flood2.lua" --out "$tmp/fl" --duration 6 --fast \
  >"$tmp/flood.log" 2>&1 &
pid=$!
waited=0
while kill -0 $pid 2>/dev/null && [ $waited -lt 300 ]; do
  sleep 0.1
  waited=$((waited + 1))
done
if kill -0 $pid 2>/dev/null; then
  kill -9 $pid 2>/dev/null
  err "flood: the engine did not exit within 30 s (screen thread join hung?)"
else
  wait $pid
  rc=$?
  clears=$(/usr/bin/grep -c 'screen event Q full' "$tmp/flood.log")
  if [ $rc != 0 ]; then
    err "flood: exit $rc, want 0: $(tail -3 "$tmp/flood.log")"
  elif [ "$clears" -lt 1 ]; then
    err "flood: the queue never filled; the test no longer floods it"
  elif [ ! -s "$tmp/fl/screen-final.png" ] || blank "$tmp/fl/screen-final.png"; then
    err "flood: screen-final.png missing or blank"
  else
    pass "flooded queue at exit ($clears emergency clears, exit join returned)"
  fi
fi

# 4d. png/<F>.png is the screen as of frame F, however late the PNG thread
# runs (#186): a key event every block (1500 in 2 s), and key() draws its
# call count in binary (bit b: an 8x8 level-15 square at x = 8b). A file
# must never show a count whose handler ran at or after its frame (the
# handler's trace.jsonl frame is before its screen.update), and the counts
# must climb. Before #186 the PNG thread wrote whatever the framebuffer held
# when it noticed the counter, often a redraw from a block past F.
cat >"$tmp/count.lua" <<'EOF'
local count = 0
local function draw()
  screen.clear()
  screen.level(15)
  for b = 0, 11 do
    if (count >> b) & 1 == 1 then
      screen.rect(b * 8, 0, 8, 8)
      screen.fill()
    end
  end
  screen.update()
end
function init()
  draw()
end
function key(_, _)
  count = count + 1
  draw()
end
EOF
python3 -I - "$tmp/count.json" <<'EOF'
import json, sys
ev = [{"frame": 64 * k, "type": "key", "n": 2, "z": k % 2} for k in range(1, 1501)]
json.dump({"format": "morns-inputs/1", "sample_rate": 48000, "duration_frames": 120000,
           "events": ev}, open(sys.argv[1], "w"))
EOF
if run count --script "$tmp/count.lua" --out "$tmp/o6" --png-every 100 --inputs "$tmp/count.json"; then
  python3 -I - "$tmp/o6" "$here" >"$tmp/count.txt" 2>&1 <<'EOF'
import json, os, sys
out = sys.argv[1]
sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[2])
from compare_png import read_png  # noqa: E402
init = json.load(open(os.path.join(out, "run.json")))["init_frame"]
hs = [init + r["frame"] for r in map(json.loads, open(os.path.join(out, "trace.jsonl")))
      if r.get("src") == "lua" and r.get("type") == "key"]
bad, seen = [], []
for f in sorted(os.listdir(os.path.join(out, "png"))):
    F = int(f[:-4])
    if F <= init:
        continue
    lv = read_png(os.path.join(out, "png", f))[2]
    n = sum(1 << b for b in range(12) if lv[4][8 * b + 4] == 15)
    seen.append(n)
    if n > len(hs):
        bad.append("png/%s shows count %d, only %d key handlers ran" % (f, n, len(hs)))
    elif n and hs[n - 1] >= F:
        bad.append("png/%s shows count %d, whose handler ran at frame %d (+%d)"
                   % (f, n, hs[n - 1], hs[n - 1] - F))
if len(seen) < 15 or seen != sorted(seen) or seen[-1] == 0:
    bad.append("counts per png/ file %s: want >= 15 files, climbing past 0" % seen)
print("\n".join("BAD " + m for m in bad[:5]) if bad else
      "OK %d png/ files, counts %d..%d, %d key handlers" % (len(seen), seen[0], seen[-1], len(hs)))
EOF
  if /usr/bin/grep -q '^OK ' "$tmp/count.txt"; then
    pass "png/ frames are frame-exact under redraws every block ($(cat "$tmp/count.txt"))"
  else
    while IFS= read -r line; do err "count: ${line#BAD }"; done <"$tmp/count.txt"
  fi
else
  err "count: engine failed (status $?): $(tail -5 "$tmp/count.log")"
fi

# 5. CLI: --png-every needs --out and whole milliseconds >= 1.
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --png-every 100 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every without --out should exit 2"
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --out "$tmp/o5" --png-every 0 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every 0 should exit 2"
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --out "$tmp/o5" --png-every 1.5 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every 1.5 should exit 2"

# 6. Reference norns (Docker, #150): the fixture runs on reference norns via
# run.sh --script-file; its screen must match the engine's within the #113
# tolerance (per pixel within 1 of 16 levels, at most 0.5% of pixels further off).
if [ "${MORNS_TEST_DOCKER:-0}" != 1 ]; then
  echo "SKIP screen_reference (set MORNS_TEST_DOCKER=1; needs Docker)"
else
  ref="$tmp/ref.png"
  if bash "$repo/tools/reference-norns/run.sh" --script-file "$here/fixtures/draw.lua" --screenshot "$ref" >"$tmp/ref.log" 2>&1 \
    && [ -s "$ref" ]; then
    if blank "$ref"; then
      err "reference: the reference norns screen is blank"
    elif python3 -I "$cmp" "$tmp/o1/screen-final.png" "$ref" --max-diff 1 --max-frac 0.005 >"$tmp/cmp.txt" 2>&1; then
      pass "reference norns ($(cat "$tmp/cmp.txt"))"
    else
      err "reference: morns differs from reference norns: $(cat "$tmp/cmp.txt")"
    fi
  else
    err "reference: run.sh failed: $(tail -5 "$tmp/ref.log")"
  fi
fi

if [ $fail = 0 ]; then
  echo "screen: PASS"
else
  echo "screen: FAIL"
fi
exit $fail
