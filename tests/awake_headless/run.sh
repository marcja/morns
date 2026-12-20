#!/usr/bin/env bash
# `just test awake_headless` (ticket #123, an M1 exit criterion): awake (tehn/awake,
# pinned in tools/reference-norns/sources.lock) runs headless with
# --png-every 250 --grid --inputs fixtures/awake.json (smoke.json's events,
# but enc d=2: script.lua sets encoder sensitivity 2, so d=1 never reaches
# enc()), with no Lua error. Asserts:
#   - PNGs: one png/*.png per 250 ms of sample time (+-1); >= 16 lit pixels
#     in every PNG from frame 0 (init done) on; the clock moves the level-15
#     playhead across PNGs; E2 (d=2) moves awake's edit cursor (row 32) from
#     step 1 (columns 32-35) to step 2 (38-41);
#   - grid: grid.jsonl has refresh records, and the grid press reaches
#     awake's g.key (a refresh in the press's delivery block);
#   - audio.wav: 48 kHz stereo, silent (ADR 0033: crone mix only, PolyPerc
#     is M2), exactly init_frame (<out>/run.json) + duration_frames frames;
#   - compat.jsonl: exactly 1 shell mkdir, 8 engine-unavailable (PolyPerc and
#     7 commands), 2 input-unsupported (the midi events);
#   - stub: lines only from fixtures/boot-stubs.txt (stubs every boot prints)
#     and the Link/MIDI/crow clock sources.
# awake is fetched once into ~/.cache/morns/sources/awake-<sha>/, then used
# offline. Offline and not cached: SKIP (exit 0), except under CI (CI or
# GITHUB_ACTIONS set), where it fails. A run prints "awake_headless: RAN sha=<sha>"
# (scripts/check.sh repeats it in the check summary).
# MORNS_KEEP_ARTIFACTS=<dir> copies --out (and the logs) there (#131).
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
inputs="$here/fixtures/awake.json"
lock="$repo/tools/reference-norns/sources.lock"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP awake_headless (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/awake_headless/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
fail=0
err() { echo "tests/awake_headless/run.sh:1: error: $*"; fail=1; }

# --- awake source: sources.lock pin, cached per SHA.
url=$(awk '$1 == "awake" { print $2 }' "$lock")
sha=$(awk '$1 == "awake" { print $3 }' "$lock")
case $sha in
  [0-9a-f]*) [ ${#sha} = 40 ] || { err "sources.lock: awake SHA '$sha' is not 40 hex digits"; exit 1; } ;;
  *) err "sources.lock: no awake entry"; exit 1 ;;
esac
cache_root=${XDG_CACHE_HOME:-$HOME/.cache}/morns/sources
src="$cache_root/awake-$sha"
if [ ! -f "$src/awake.lua" ]; then
  mkdir -p "$cache_root"
  part=$(mktemp -d "$cache_root/.awake-$sha.XXXXXX")
  if git -C "$part" init -q && git -C "$part" fetch -q --depth 1 "$url" "$sha" >"$part.log" 2>&1 \
    && git -C "$part" checkout -q FETCH_HEAD 2>>"$part.log" && [ -f "$part/awake.lua" ]; then
    rm -rf "$part/.git" "$part.log"
    mv "$part" "$src" 2>/dev/null || rm -rf "$part" # another run won the race
    echo "awake_headless: fetched $url $sha"
  else
    why=$(tail -2 "$part.log" 2>/dev/null)
    rm -rf "$part" "$part.log"
    if [ -n "${CI:-}${GITHUB_ACTIONS:-}" ]; then
      echo "tests/awake_headless/run.sh:1: error: awake fetch failed under CI: $why"
      exit 1
    fi
    echo "SKIP (awake not cached; run once online)"
    exit 0
  fi
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/awake_headless.XXXXXX")
# shellcheck disable=SC2329 # called by the EXIT trap
keep() {
  if [ -n "${MORNS_KEEP_ARTIFACTS:-}" ] && [ -d "$tmp/out" ]; then
    mkdir -p "$MORNS_KEEP_ARTIFACTS" && cp -R "$tmp/out/." "$MORNS_KEEP_ARTIFACTS/" \
      && cp "$tmp/awake.out" "$tmp/awake.err" "$MORNS_KEEP_ARTIFACTS/" 2>/dev/null
  fi
  rm -rf "$tmp"
}
trap keep EXIT

# --- 1. awake.
mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"
cp -R "$src" "$tmp/root/dust/code/awake"
"$bin" --headless --root "$tmp/root" --script awake --out "$tmp/out" \
  --png-every 250 --grid --inputs "$inputs" >"$tmp/awake.out" 2>"$tmp/awake.err" </dev/null
rc=$?
echo "awake_headless: RAN sha=$sha exit=$rc"
[ $rc = 0 ] || err "awake: exit $rc, want 0: $(tail -5 "$tmp/awake.err")"
/usr/bin/grep -q '^morns-engine: init done .*awake.lua' "$tmp/awake.out" \
  || err "awake: init() never finished; stdout: $(tail -3 "$tmp/awake.out")"
lua_err=$(/usr/bin/grep -h -m3 'stack traceback\|SCRIPT ERROR\|attempt to \|\.lua:[0-9]*: ' \
  "$tmp/awake.out" "$tmp/awake.err")
[ -z "$lua_err" ] || err "awake: Lua error: $lua_err"

# --- 2. stub: lines: only the committed boot list and the clock sources.
extra=$(/usr/bin/grep '^stub: ' "$tmp/awake.err" | sed 's/^stub: //' | LC_ALL=C sort -u \
  | /usr/bin/grep -v '^clock_\(link\|midi\|crow\)_' \
  | LC_ALL=C comm -23 - <(/usr/bin/grep -v '^#' "$here/fixtures/boot-stubs.txt" | LC_ALL=C sort -u) \
  | tr '\n' ' ')
[ -z "$extra" ] || err "awake: stub: lines beyond fixtures/boot-stubs.txt and clock sources: $extra"

# --- 3. PNGs, grid, audio.wav, compat.
python3 -I - "$tmp/out" "$inputs" "$repo/tests/screen" >"$tmp/check.txt" 2>&1 <<'EOF'
import json, os, struct, sys
out, inputs = sys.argv[1], sys.argv[2]
sys.dont_write_bytecode = True  # no __pycache__ in tests/screen
sys.path.insert(0, sys.argv[3])
from compare_png import read_png  # noqa: E402


def parser_error(kind, exc, tb):
    # One clear BAD line instead of a traceback (the run's outputs did not
    # have the shape this parser expects).
    line = tb.tb_lineno if tb else 0
    while tb and tb.tb_next:
        tb = tb.tb_next
        line = tb.tb_lineno
    print("BAD parser error at check line %d: %s: %s" % (line, kind.__name__, exc))


sys.excepthook = parser_error

bad = []
dur = json.load(open(inputs))["duration_frames"]
every = 250 * 48

def jsonl(name):
    with open(os.path.join(out, name)) as f:
        return [json.loads(l) for l in f if l.strip()]

# run.json: the absolute frame (audio-loop counter) of --inputs frame 0.
try:
    init = json.load(open(os.path.join(out, "run.json")))["init_frame"]
except (OSError, ValueError, KeyError) as e:
    print("BAD no init_frame in run.json: %s" % e)
    sys.exit(0)

# audio.wav: RIFF/WAVE, 48 kHz stereo, init_frame + duration_frames, silent.
b = open(os.path.join(out, "audio.wav"), "rb").read()
fmt = data = None
i = 12
while i + 8 <= len(b):
    cid, sz = b[i : i + 4], struct.unpack("<I", b[i + 4 : i + 8])[0]
    if cid == b"fmt ":
        fmt = struct.unpack("<HHIIHH", b[i + 8 : i + 24])
    elif cid == b"data":
        data = b[i + 8 : i + 8 + sz]
    i += 8 + sz + (sz & 1)
if b[:4] != b"RIFF" or b[8:12] != b"WAVE" or fmt is None or data is None:
    print("BAD audio.wav is not a RIFF/WAVE file with fmt and data")
    sys.exit(0)
tag, ch, rate, _, align, bits = fmt
if rate != 48000 or ch != 2:
    bad.append("audio.wav is %d Hz %d ch, want 48000 Hz 2 ch" % (rate, ch))
frames = len(data) // align
if frames != init + dur:
    bad.append("audio.wav has %d frames, want init_frame %d + %d = %d"
               % (frames, init, dur, init + dur))
if tag == 3 and bits == 32:
    vals = struct.unpack("<%df" % (len(data) // 4), data)
elif tag == 1 and bits == 16:
    vals = [v / 32768.0 for v in struct.unpack("<%dh" % (len(data) // 2), data)]
else:
    vals = []
    bad.append("audio.wav format tag %d, %d bits: unsupported" % (tag, bits))
peak = max(abs(v) for v in vals) if vals else 0.0
if peak > 1e-15:
    bad.append("audio.wav peak %.3g, want <= 1e-15 (silent, ADR 0033)" % peak)

# png/: one per 250 ms of sample time.
pngs = sorted(f for f in os.listdir(os.path.join(out, "png")) if f.endswith(".png"))
if abs(len(pngs) - frames // every) > 1:
    bad.append("%d png/ files, want %d +-1 (one per 250 ms of %d frames)"
               % (len(pngs), frames // every, frames))
shots = []  # (frame, levels) from frame 0 on
for f in pngs:
    n = int(f[:-4])
    if n % every:
        bad.append("png/%s is not a multiple of %d frames" % (f, every))
    if n >= init:
        shots.append((n, read_png(os.path.join(out, "png", f))[2]))
if len(shots) < 8:
    bad.append("%d png/ files after frame 0 (%d), want >= 8" % (len(shots), init))
    shots = shots or [(0, [[0] * 128 for _ in range(64)])]

# >= 16 lit from frame 0 on; the first may predate init()'s redraw (ticket note).
dim = [(n, c) for n, c in ((n, sum(v > 0 for r in l for v in r)) for n, l in shots) if c < 16]
if dim and dim[0][0] == shots[0][0]:
    dim = dim[1:]
for n, c in dim:
    bad.append("png/%09d has %d lit pixels, want >= 16" % (n, c))

# The clock moves the playhead: the level-15 step of track one (rows 0-31).
# None: no level-15 step in that PNG (one.pos is 0 until the first step).
def playhead(l):
    xs = [x for y in range(32) for x in range(128) if l[y][x] == 15]
    return min(xs) if xs else None
heads = [playhead(l) for _, l in shots]
moves = sum(1 for a, z in zip(heads, heads[1:]) if a is not None and z is not None and a != z)
if len(set(h for h in heads if h is not None)) < 4 or moves < len(heads) // 2:
    bad.append("the playhead does not advance: level-15 x per PNG %s" % heads)

# E2 (d=2) moves the edit cursor (row 32) from step 1 to step 2.
tr = jsonl("trace.jsonl")
def cursor(l):
    on = lambda x0: all(l[32][x] == 15 for x in range(x0, x0 + 4))
    return 1 if on(32) and not on(38) else 2 if on(38) and not on(32) else None
enc = [r["frame"] for r in tr if r.get("src") == "lua" and r.get("type") == "enc" and r.get("n") == 2]
key = [r["frame"] for r in tr if r.get("src") == "lua" and r.get("type") == "key"]
if not enc or not key:
    bad.append("trace.jsonl lacks lua enc 2 or key records")
else:
    # png/<n> shows the updates pushed before frame n (#186): pre is every PNG
    # up to E2's handler; post starts half a PNG period after it, so awake's
    # redraw (pushed during the handler, after its trace record) is in, and
    # ends at key 2's handler, which later moves the cursor to track two.
    e, k = init + enc[0], init + key[0]
    pre = [cursor(l) for n, l in shots if n <= e]
    post = [cursor(l) for n, l in shots if e + every // 2 < n <= k]
    if not pre or not post or set(pre) != {1} or set(post) != {2}:
        bad.append("E2 did not move the edit cursor from step 1 to 2 (row 32): before %s, after %s"
                   % (pre, post))

# grid: refresh records, and the press reaches g.key (refresh in its block).
grid = jsonl("grid.jsonl")
press = [r["frame"] for r in tr if r.get("src") == "lua" and r.get("type") == "grid" and r.get("z") == 1]
refresh = [r["frame"] for r in grid if r.get("type") == "refresh"]
if len(refresh) < 10:
    bad.append("grid.jsonl has %d refresh records, want >= 10" % len(refresh))
if not press:
    bad.append("trace.jsonl has no lua grid press record")
elif not any(press[0] <= f < press[0] + 64 for f in refresh):
    bad.append("no grid refresh in the press's block (frame %d): g.key did not run" % press[0])

# compat.jsonl: exact records.
cats = {}
for r in jsonl("compat.jsonl"):
    cats.setdefault(r["category"], []).append(r["detail"])
want_eng = ["PolyPerc"] + ["PolyPerc." + c for c in ("amp", "pw", "release", "cutoff", "gain", "pan", "hz")]
sh = cats.get("shell", [])
if len(sh) != 1 or not sh[0].startswith("mkdir -p ") or not sh[0].rstrip("/").endswith("/dust/data/awake"):
    bad.append("compat shell records %s, want one mkdir -p <home>/dust/data/awake/" % sh)
if sorted(cats.get("engine-unavailable", [])) != sorted(want_eng):
    bad.append("compat engine-unavailable %s, want %s" % (cats.get("engine-unavailable"), want_eng))
iu = cats.get("input-unsupported", [])
if len(iu) != 2 or not all(d.startswith("midi ") for d in iu):
    bad.append("compat input-unsupported %s, want the 2 midi events" % iu)
other = sorted(set(cats) - {"shell", "engine-unavailable", "input-unsupported"})
if other:
    bad.append("unexpected compat categories %s" % other)

for m in bad:
    print("BAD " + m)
if not bad:
    lits = sorted(set(sum(v > 0 for r in l for v in r) for _, l in shots))
    print("OK %d png (%d from frame 0, lit %s, playhead x %s), cursor step 1->2, "
          "%d grid refreshes, audio.wav %d frames = init %d + %d, %d Hz %d ch, peak %.3g, "
          "compat 1 shell + 8 engine-unavailable + 2 input-unsupported"
          % (len(pngs), len(shots), "/".join(map(str, lits)),
             "/".join(str(h) for h in sorted(set(h for h in heads if h is not None))), len(refresh), frames, init, dur,
             rate, ch, peak))
EOF
if /usr/bin/grep -q '^OK ' "$tmp/check.txt"; then
  echo "awake_headless: $(cat "$tmp/check.txt")"
else
  while IFS= read -r line; do err "awake: ${line#BAD }"; done <"$tmp/check.txt"
fi
[ -s "$tmp/out/screen-final.png" ] || err "awake: no screen-final.png"
[ -s "$tmp/out/screen-001.png" ] || err "awake: no screen-001.png (the fixture's screen event)"

if [ $fail = 0 ]; then
  echo "awake_headless: PASS"
else
  echo "awake_headless: FAIL"
fi
exit $fail
