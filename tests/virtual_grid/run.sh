#!/usr/bin/env bash
# `just test virtual_grid` (ticket #122): --grid adds a virtual 128 grid
# (16x8, levels 0-15) at boot through device_list, so grid.add fires once and
# the script finds it on vport 1. --inputs grid events reach the script's
# key handler through _norns.grid.key, and <out>/grid.jsonl records the key
# events as delivered, the full 8x16 levels at each g:refresh() and each
# g:intensity(). Without --grid, grid events stay compat input-unsupported.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP virtual_grid (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/virtual_grid/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/virtual_grid.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/virtual_grid/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"
# Fixture scripts, written here so stylua and the docs checks never see them.
cat >"$tmp/boot.lua" <<'EOF'
-- virtual_grid fixture: reports vport 1, then all(5), refresh, intensity(8).
local g = grid.connect()
function init()
  print(string.format("PORT %s|%d|%d", tostring(g.name), g.cols, g.rows))
  g:all(5)
  g:refresh()
  g:intensity(8)
end
EOF
cat >"$tmp/press.lua" <<'EOF'
-- virtual_grid fixture: lights each pressed key at level 15.
local g = grid.connect()
function init() end
g.key = function(x, y, z)
  print(string.format("GRID %d %d %d", x, y, z))
  if z == 1 then
    g:led(x, y, 15)
    g:refresh()
  end
end
EOF

cat >"$tmp/clamp.lua" <<'EOF'
-- virtual_grid fixture: levels out of range and keys off the 16x8 board.
local g = grid.connect()
function init()
  g:all(0)
  g:led(2, 1, 20) -- above 15: 15
  g:led(3, 1, -1) -- negative (uint8 255): 15
  g:led(4, 1, 3)
  g:led(4, 1, -5, true) -- relative below 0: 0
  g:led(5, 1, 10)
  g:led(5, 1, 9, true) -- relative above 15: 15
  g:led(1, 9, 7) -- row 9 is quad 2, never sent to a 128: no change
  g:led(17, 1, 6) -- x 16 (0-based) wraps into quad 1 at x 8: (9,1)
  g:led(0, 2, 4) -- x -1 is uint8 255: quad 1, x 15: (16,2)
  g:refresh()
  g:intensity(20) -- clamped to 15
end
EOF
cat >"$tmp/flood.lua" <<'EOF'
-- virtual_grid fixture: 5000 refreshes in init(), before frame 0.
local g = grid.connect()
function init()
  for _ = 1, 5000 do
    g:refresh()
  end
end
EOF
cat >"$tmp/boom.lua" <<'EOF'
-- virtual_grid fixture: refreshes, then the script fails to load.
local g = grid.connect()
g:all(1)
g:refresh()
error("boom")
EOF

# runs <name> <script> <args...>: run the engine; sets rc.
runs() {
  n=$1; s=$2; shift 2
  "$bin" --headless --root "$tmp/root" --script "$s" "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# check <check> <out dir> [inputs file]: prints OK or "BAD <reason>".
check() {
  python3 -I - "$@" <<'EOF'
import json, os, sys
what, out = sys.argv[1], sys.argv[2]
def bad(msg):
    print("BAD", msg); sys.exit()
try:
    recs = [json.loads(l) for l in open(out + "/grid.jsonl")]
except (OSError, ValueError) as e:
    bad("grid.jsonl unreadable: %s" % e)
schema = {"key": {"frame", "type", "x", "y", "z"}, "refresh": {"frame", "type", "levels"},
          "intensity": {"frame", "type", "i"}}
last = None
for r in recs:
    if set(r) != schema.get(r.get("type"), set()):
        bad("record %r does not match the schema" % r)
    if not isinstance(r["frame"], int) or (last is not None and r["frame"] < last):
        bad("frame of %r is not an integer in order" % r)
    last = r["frame"]
    if r["type"] == "refresh":
        lv = r["levels"]
        if len(lv) != 8 or any(len(row) != 16 for row in lv) or \
                any(not isinstance(v, int) or not 0 <= v <= 15 for row in lv for v in row):
            bad("refresh levels are not 8 rows of 16 levels 0-15: %r" % lv)
refs = [r for r in recs if r["type"] == "refresh"]
if what == "boot":
    fives = [r for r in refs if all(v == 5 for row in r["levels"] for v in row)]
    if not fives:
        bad("no refresh with all levels 5 after g:all(5)")
    ints = [r for r in recs if r["type"] == "intensity"]
    if [r["i"] for r in ints] != [8]:
        bad("intensity records %r, want one with i 8" % ints)
    # init() runs before frame 0 (the block boundary after it returned).
    if fives[0]["frame"] >= 0 or ints[0]["frame"] >= 0:
        bad("init-time records %r %r: frames not < 0" % (fives[0]["frame"], ints[0]))
    print("OK"); sys.exit()
if what == "clamp":
    want = [[0] * 16 for _ in range(8)]
    want[0][1] = want[0][2] = want[0][4] = 15
    want[0][8] = 6
    want[1][15] = 4
    if not refs or refs[-1]["levels"] != want:
        bad("last refresh %r, want %r" % (refs[-1]["levels"] if refs else None, want))
    ints = [r["i"] for r in recs if r["type"] == "intensity"]
    if ints != [15]:
        bad("intensity %r, want [15] (20 clamped)" % ints)
    print("OK"); sys.exit()
if what == "flood":
    # 1 refresh at script load (Grid.cleanup) + 5000: 4096 kept, 905 dropped.
    if len(recs) != 4096 or any(r["frame"] >= 0 for r in recs):
        bad("%d records (want 4096), %d with frame >= 0" % (len(recs), sum(r["frame"] >= 0 for r in recs)))
    compat = [json.loads(l) for l in open(out + "/compat.jsonl")]
    over = [c for c in compat if c.get("category") == "grid-boot-overflow"]
    if len(over) != 1 or "905" not in over[0]["detail"]:
        bad("grid-boot-overflow records %r, want one naming 905 dropped" % over)
    print("OK"); sys.exit()
if what == "neg":
    if not recs or any(r["frame"] >= 0 for r in recs):
        bad("records of a failed load: %r, want frames < 0" % [r["frame"] for r in recs])
    print("OK"); sys.exit()
# press: key records as delivered, in file order, in the delivery block; the
# first refresh after each press has 15 at (x, y), 1-based.
doc = json.load(open(sys.argv[3]))
want = [e for e in doc["events"] if e["type"] == "grid"]
keys = [r for r in recs if r["type"] == "key"]
if [(k["x"], k["y"], k["z"]) for k in keys] != [(e["x"], e["y"], e["z"]) for e in want]:
    bad("key records %r, want %r" % (keys, want))
for k, e in zip(keys, want):
    if not 0 <= k["frame"] - e["frame"] <= 63:
        bad("key record %r: frame not in the delivery block of %d" % (k, e["frame"]))
lit = []
for i, r in enumerate(recs):
    if r["type"] != "key" or r["z"] != 1:
        continue
    lit.append((r["x"], r["y"]))
    after = [q for q in recs[i + 1:] if q["type"] == "refresh"]
    if not after:
        bad("no refresh after key %r" % r)
    lv = after[0]["levels"]
    for x, y in lit:
        if lv[y - 1][x - 1] != 15:
            bad("refresh after key %r: level %d at (%d,%d), want 15" % (r, lv[y - 1][x - 1], x, y))
    if sum(v for row in lv for v in row) != 15 * len(lit):
        bad("refresh after key %r lights more than the pressed keys: %r" % (r, lv))
# trace.jsonl: one driver and one lua record per grid event, in order.
tr = [json.loads(l) for l in open(out + "/trace.jsonl")]
drv = [t for t in tr if t.get("src") == "driver" and t["type"] == "grid"]
lua = [t for t in tr if t.get("src") == "lua" and t["type"] == "grid"]
exp = [{"scheduled": e["frame"], "type": "grid", "x": e["x"], "y": e["y"], "z": e["z"]} for e in want]
if [{k: v for k, v in d.items() if k not in ("frame", "src")} for d in drv] != exp:
    bad("driver grid records %r, want %r" % (drv, exp))
if [(t["x"], t["y"], t["z"]) for t in lua] != [(e["x"], e["y"], e["z"]) for e in want]:
    bad("lua grid records %r" % lua)
compat = [json.loads(l) for l in open(out + "/compat.jsonl")] if os.path.exists(out + "/compat.jsonl") else []
if any(c.get("category") == "input-unsupported" for c in compat):
    bad("grid events logged input-unsupported with --grid: %r" % compat)
print("OK")
EOF
}
check_ok() {
  res=$(check "$@")
  case "$res" in
    OK*) echo "virtual_grid: $1 ($2): OK" ;;
    *) err "$1: $res" ;;
  esac
}

# --grid at boot: grid.add fires once (norns' default handler prints it), and
# vport 1 has the 16x8 virtual grid when init() runs.
runs boot "$tmp/boot.lua" --grid --out "$tmp/b"
if [ "$rc" != 0 ]; then
  err "boot: exit $rc, want 0; stderr: $(tail -5 "$tmp/boot.err")"
else
  n=$(/usr/bin/grep -c '^grid added:' "$tmp/boot.out")
  [ "$n" = 1 ] || err "boot: 'grid added:' printed $n times, want 1"
  got=$(/usr/bin/grep '^PORT ' "$tmp/boot.out")
  [ "$got" = "PORT virtual grid morns-0|16|8" ] || err "boot: vport 1 is '$got'"
  # Device id 1 (Lua 2), as upstream: id 0 is norns' virtual MIDI device.
  got=$(/usr/bin/grep '^grid added:' "$tmp/boot.out" | tr '\t' ' ')
  [ "$got" = "grid added: 2 virtual grid morns-0 morns-0" ] || err "boot: '$got', want Lua id 2"
  check_ok boot "$tmp/b"
  /usr/bin/grep -q 'stub: dev_' "$tmp/boot.err" &&
    err "boot: device stubs still called: $(/usr/bin/grep 'stub: dev_' "$tmp/boot.err" | tr '\n' ' ')"
fi

# Key input, --fast (deterministic) and paced: the pressed keys light up.
runs fast "$tmp/press.lua" --grid --fast --out "$tmp/f" --inputs "$fx/press.json"
[ "$rc" = 0 ] || err "press --fast: exit $rc, want 0; stderr: $(tail -5 "$tmp/fast.err")"
check_ok press "$tmp/f" "$fx/press.json"
got=$(/usr/bin/grep '^GRID ' "$tmp/fast.out" | tr '\n' ',')
[ "$got" = "GRID 3 2 1,GRID 3 2 0,GRID 16 8 1," ] || err "press --fast: g.key saw '$got'"
# Paced: a busy Mac can deliver past one block (see engine_inputs), so a
# late-only failure gets one logged retry.
runs paced "$tmp/press.lua" --grid --out "$tmp/p" --inputs "$fx/press.json"
res=$(check press "$tmp/p" "$fx/press.json")
case "$res" in
  *"delivery block"*)
    echo "virtual_grid: RETRY press paced once: $res"
    runs paced "$tmp/press.lua" --grid --out "$tmp/p2" --inputs "$fx/press.json"
    check_ok press "$tmp/p2" "$fx/press.json" ;;
  *) check_ok press "$tmp/p" "$fx/press.json" ;;
esac
[ "$rc" = 0 ] || err "press paced: exit $rc, want 0; stderr: $(tail -5 "$tmp/paced.err")"
got=$(/usr/bin/grep '^GRID ' "$tmp/paced.out" | tr '\n' ',')
[ "$got" = "GRID 3 2 1,GRID 3 2 0,GRID 16 8 1," ] || err "press paced: g.key saw '$got'"

# Out-of-range levels and keys follow upstream dev_monome on a 128.
runs clamp "$tmp/clamp.lua" --grid --out "$tmp/c"
[ "$rc" = 0 ] || err "clamp: exit $rc, want 0; stderr: $(tail -5 "$tmp/clamp.err")"
check_ok clamp "$tmp/c"

# Records before frame 0 are held back, at most 4096; the rest are dropped
# and counted in one compat record.
runs flood "$tmp/flood.lua" --grid --out "$tmp/fl"
[ "$rc" = 0 ] || err "flood: exit $rc, want 0; stderr: $(tail -5 "$tmp/flood.err")"
check_ok flood "$tmp/fl"

# A script that fails to load: its records still have frames < 0.
runs boom "$tmp/boom.lua" --grid --out "$tmp/bm"
[ "$rc" = 1 ] || err "boom: exit $rc, want 1"
check_ok neg "$tmp/bm"

# Without --grid: no device, no grid.jsonl, grid events input-unsupported.
runs nogrid "$tmp/press.lua" --fast --out "$tmp/n" --inputs "$fx/press.json"
[ "$rc" = 0 ] || err "no --grid: exit $rc, want 0"
[ -e "$tmp/n/grid.jsonl" ] && err "no --grid: grid.jsonl written"
/usr/bin/grep -q '^grid added:' "$tmp/nogrid.out" && err "no --grid: grid.add fired"
/usr/bin/grep -q '^GRID ' "$tmp/nogrid.out" && err "no --grid: g.key called"
n=$(/usr/bin/grep -c '"category":"input-unsupported"' "$tmp/n/compat.jsonl")
[ "$n" = 3 ] || err "no --grid: $n input-unsupported records, want 3"

# --grid without --out writes nothing and still runs.
runs noout "$tmp/press.lua" --grid --fast --inputs "$fx/press.json"
[ "$rc" = 0 ] || err "--grid without --out: exit $rc, want 0; stderr: $(tail -5 "$tmp/noout.err")"
got=$(/usr/bin/grep '^GRID ' "$tmp/noout.out" | tr '\n' ',')
[ "$got" = "GRID 3 2 1,GRID 3 2 0,GRID 16 8 1," ] || err "--grid without --out: g.key saw '$got'"

if [ $fail = 0 ]; then echo "virtual_grid: PASS"; else exit 1; fi
