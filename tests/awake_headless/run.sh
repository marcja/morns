#!/usr/bin/env bash
# `just test awake_headless` (ticket #123, an M1 exit criterion): awake (tehn/awake,
# pinned in tools/reference-norns/sources.lock) runs headless for smoke.json's
# duration with --png-every 250 --grid, with no Lua error:
#   - one png/*.png per 250 ms of sample time (+-1), every PNG from frame 0
#     (init done) on has >= 16 lit pixels, and the PNG after the first enc
#     event differs from the one before it;
#   - audio.wav is 48 kHz stereo and silent (ADR 0033: crone mix only,
#     PolyPerc is M2). It runs from the start of the audio loop, boot
#     included (docs/harness/input-format.md), so its length is the init
#     frame + duration_frames: the test checks the part after frame 0 is
#     duration_frames (+-64) and the boot part a plausible boot length;
#   - no stub: line beyond those any script's boot prints (a no-op script
#     run with the same flags), except the Link/MIDI/crow clock sources.
# awake is fetched once into ~/.cache/morns/sources/awake-<sha>/, then used
# offline; offline and not cached: SKIP (exit 0; #131 treats it as a failure).
# MORNS_KEEP_ARTIFACTS=<dir> copies --out (and the logs) there (#131).
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
inputs="$repo/tests/inputs/smoke.json"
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
  else
    rm -rf "$part" "$part.log"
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

newroot() { mkdir -p "$1/dust/code" "$1/dust/data" "$1/dust/audio"; }

# --- 1. awake, as the ticket runs it.
newroot "$tmp/root"
cp -R "$src" "$tmp/root/dust/code/awake"
(cd "$repo" && "$bin" --headless --root "$tmp/root" --script awake --out "$tmp/out" \
  --png-every 250 --grid --inputs tests/inputs/smoke.json) \
  >"$tmp/awake.out" 2>"$tmp/awake.err" </dev/null
rc=$?
[ $rc = 0 ] || err "awake: exit $rc, want 0: $(tail -5 "$tmp/awake.err")"
/usr/bin/grep -q '^morns-engine: init done .*awake.lua' "$tmp/awake.out" \
  || err "awake: init() never finished; stdout: $(tail -3 "$tmp/awake.out")"
lua_err=$(/usr/bin/grep -h -m3 'stack traceback\|SCRIPT ERROR\|attempt to \|\.lua:[0-9]*: ' \
  "$tmp/awake.out" "$tmp/awake.err")
[ -z "$lua_err" ] || err "awake: Lua error: $lua_err"

# --- 2. stub: lines beyond a no-op script's boot with the same flags.
newroot "$tmp/broot"
printf 'function init() end\n' >"$tmp/noop.lua"
printf '{"format":"morns-inputs/1","sample_rate":48000,"duration_frames":4800,"events":[]}\n' \
  >"$tmp/short.json"
"$bin" --headless --root "$tmp/broot" --script "$tmp/noop.lua" --out "$tmp/bout" --grid \
  --inputs "$tmp/short.json" >"$tmp/base.out" 2>"$tmp/base.err" </dev/null \
  || err "baseline: exit $?, want 0: $(tail -3 "$tmp/base.err")"
/usr/bin/grep '^stub: ' "$tmp/base.err" | LC_ALL=C sort -u >"$tmp/base.stubs"
/usr/bin/grep '^stub: ' "$tmp/awake.err" | LC_ALL=C sort -u >"$tmp/awake.stubs"
extra=$(LC_ALL=C comm -23 "$tmp/awake.stubs" "$tmp/base.stubs" \
  | /usr/bin/grep -v '^stub: clock_\(link\|midi\|crow\)_' | tr '\n' ' ')
[ -z "$extra" ] || err "awake: stub: lines beyond boot and clock sources: $extra"

# --- 3. PNGs and audio.wav.
python3 -I - "$tmp/out" "$inputs" "$repo/tests/screen" >"$tmp/check.txt" 2>&1 <<'EOF'
import json, os, struct, sys
out, inputs = sys.argv[1], sys.argv[2]
sys.dont_write_bytecode = True  # no __pycache__ in tests/screen
sys.path.insert(0, sys.argv[3])
from compare_png import read_png  # noqa: E402

bad = []
dur = json.load(open(inputs))["duration_frames"]
every = 250 * 48

# audio.wav: RIFF/WAVE, 48 kHz stereo; frames, peak.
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
# Frame 0 of --inputs = the init frame (a block boundary); the run ends at the
# first block boundary at or after frame 0 + duration_frames.
init = frames - dur
if not (0.3 * 48000 <= init <= 13 * 48000):
    bad.append("audio.wav has %d frames: %d before frame 0, want a boot of 0.3..13 s"
               % (frames, init))
init = init - init % 64  # the boundary frame 0 is on, if the end overran by < 64
after = frames - init
if abs(after - dur) > 64:
    bad.append("audio.wav after frame 0 is %d frames, want %d +-64" % (after, dur))

# png/: one per 250 ms of sample time.
pngs = sorted(f for f in os.listdir(os.path.join(out, "png")) if f.endswith(".png"))
want = frames // every
if abs(len(pngs) - want) > 1:
    bad.append("%d png/ files, want %d +-1 (one per 250 ms of %d frames)"
               % (len(pngs), want, frames))
fr = []
for f in pngs:
    n = int(f[:-4])
    if n % every:
        bad.append("png/%s is not a multiple of %d frames" % (f, every))
    fr.append(n)

def lit(f):
    return sum(1 for r in read_png(os.path.join(out, "png", f))[2] for v in r if v > 0)

# >= 16 lit from frame 0 on; the first may predate init()'s redraw (ticket note).
counts = [(f, lit(f)) for f, n in zip(pngs, fr) if n >= init]
dim = [c for c in counts if c[1] < 16]
if dim and dim[0] is counts[0]:
    dim = dim[1:]
if not counts:
    bad.append("no png/ files after frame 0 (%d)" % init)
for f, c in dim:
    bad.append("png/%s has %d lit pixels, want >= 16" % (f, c))

# The PNG after the first enc (lua record) differs from the one before it.
enc = None
for line in open(os.path.join(out, "trace.jsonl")):
    r = json.loads(line)
    if r.get("src") == "lua" and r.get("type") == "enc":
        enc = init + r["frame"]
        break
if enc is None:
    bad.append("trace.jsonl has no lua enc record")
else:
    before = [f for f, n in zip(pngs, fr) if n <= enc]
    after_ = [f for f, n in zip(pngs, fr) if n > enc]
    if not before or not after_:
        bad.append("no png/ on both sides of the first enc (frame %d)" % enc)
    else:
        a = read_png(os.path.join(out, "png", before[-1]))[2]
        z = read_png(os.path.join(out, "png", after_[0]))[2]
        if a == z:
            bad.append("png/%s (after the first enc) equals png/%s (before it)"
                       % (after_[0], before[-1]))

for m in bad:
    print("BAD " + m)
if not bad:
    lits = sorted(set(c for _, c in counts))
    print("OK %d png (lit %s), audio.wav %d frames (%d boot + %d), %d Hz %d ch, peak %.3g"
          % (len(pngs), "/".join(map(str, lits)), frames, init, after, rate, ch, peak))
EOF
if /usr/bin/grep -q '^OK ' "$tmp/check.txt"; then
  echo "awake_headless: $(cat "$tmp/check.txt")"
else
  while IFS= read -r line; do err "awake: ${line#BAD }"; done <"$tmp/check.txt"
fi
[ -s "$tmp/out/screen-final.png" ] || err "awake: no screen-final.png"
[ -s "$tmp/out/screen-001.png" ] || err "awake: no screen-001.png (the smoke.json screen event)"

if [ $fail = 0 ]; then
  echo "awake_headless: PASS"
else
  echo "awake_headless: FAIL"
fi
exit $fail
