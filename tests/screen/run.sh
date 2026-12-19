#!/usr/bin/env bash
# `just test screen` (ticket #113): the screen:morns io type draws the script's
# 128x64 screen with cairo, writes <out>/png/<frame>.png every --png-every ms
# and <out>/screen-final.png at exit; screen.text_extents and
# _norns.screen_export_png work; the boot animation ends before the script
# loads and startup_status keeps the --script-loaded script.
# PNGs compare by level (compare_png.py): per pixel within 1 of 16, at most
# 0.5% of pixels further off. Never builds: run `just build morns-engine`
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
same() { python3 -I "$cmp" "$1" "$2" >"$tmp/cmp.txt" 2>&1; }

# 1. The golden fixture, PNGs every 100 ms, the final screen.
if run draw --script "$here/fixtures/draw.lua" --out "$tmp/o1" --duration 2 --png-every 100; then
  n=$(/bin/ls "$tmp/o1/png" | /usr/bin/grep -c '^[0-9]\{9\}\.png$')
  [ "$n" = 20 ] || err "draw: expected 20 png/ files at 100 ms over 2 s, got $n"
  [ -f "$tmp/o1/png/000004800.png" ] && [ -f "$tmp/o1/png/000096000.png" ] \
    || err "draw: png/ names are not 9-digit multiples of 4800 frames: $(/bin/ls "$tmp/o1/png" | head -3)"
  if [ -f "$tmp/o1/screen-final.png" ]; then
    levels=$(python3 -I "$cmp" "$tmp/o1/screen-final.png" --level 64 32 --level 2 2 --level 127 2 | tr '\n' ' ')
    # (64,32) circle center at 8, (2,2) inside the border at 0, (127,2) the
    # right edge of the level-15 border (see the PR: with aa off, as after
    # the boot animation on norns, x=0 of the stroke falls outside).
    [ "$levels" = "8 0 15 " ] || err "draw: levels at (64,32) (2,2) (127,2) are $levels, want 8 0 15"
    same "$tmp/o1/screen-final.png" "$tmp/o1/png/000096000.png" \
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
if run export --script "$tmp/export.lua" --duration 1; then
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

# 4. Boot handshake: 13 s of wall time (past matron's 12 s startup timeout).
# The script stays loaded and the boot animation is gone: every png/ frame
# from 2 s on is the fixture's screen.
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
  k=2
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

# 5. CLI: --png-every needs --out and whole milliseconds >= 1.
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --png-every 100 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every without --out should exit 2"
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --out "$tmp/o5" --png-every 0 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every 0 should exit 2"
"$bin" --headless --root "$tmp/root" --script "$here/fixtures/draw.lua" --out "$tmp/o5" --png-every 1.5 >/dev/null 2>&1
[ $? = 2 ] || err "cli: --png-every 1.5 should exit 2"

# 6. Reference norns (Docker): tools/reference-norns/run.sh loads only scripts
# installed in its image, so the fixture cannot run there yet.
if [ "${MORNS_TEST_DOCKER:-0}" != 1 ]; then
  echo "SKIP screen_reference (set MORNS_TEST_DOCKER=1; needs Docker)"
else
  echo "SKIP screen_reference (reference-norns/run.sh cannot load a fixture script yet)"
fi

if [ $fail = 0 ]; then
  echo "screen: PASS"
else
  echo "screen: FAIL"
fi
exit $fail
