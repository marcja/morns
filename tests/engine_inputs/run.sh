#!/usr/bin/env bash
# `just test engine_inputs` (ticket #114): --inputs plays a morns-inputs/1 file
# (docs/harness/input-format.md) through the input:morns io type. key and enc
# events reach the script's handlers at the next 64-frame block boundary after
# their frame (frame 0 = init() returned), and both sides are recorded in
# <out>/trace.jsonl; midi and grid go to the compat log as input-unsupported;
# invalid files exit 2, with the same verdict as tools/reference-norns/drive.py.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
drive="$repo/tools/reference-norns/drive.py"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP engine_inputs (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/engine_inputs/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/engine_inputs.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/engine_inputs/run.sh:1: error: $*"; fail=1; }

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"
# Fixture script, written here so stylua and the docs checks never see it.
cat >"$tmp/handlers.lua" <<'EOF'
-- engine_inputs fixture: prints what the key and enc handlers receive.
function init() end
function key(n, z) print(string.format("KEY %d %d", n, z)) end
function enc(n, d) print(string.format("ENC %d %d", n, d)) end
EOF

# run <name> <args...>: run the engine; sets rc.
run() {
  n=$1; shift
  "$bin" --headless --root "$tmp/root" --script "$tmp/handlers.lua" "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# check_trace <out dir>: prints "OK <max latency>" or "BAD <reason>" for the
# trace and compat log of a smoke.json run.
check_trace() {
  python3 -I - "$1" "$repo/tests/inputs/smoke.json" <<'EOF'
import json, sys
out, inputs = sys.argv[1], sys.argv[2]
want = json.load(open(inputs))["events"]
try:
    recs = [json.loads(l) for l in open(out + "/trace.jsonl")]
except (OSError, ValueError) as e:
    print("BAD trace.jsonl unreadable:", e); sys.exit()
def bad(msg):
    print("BAD", msg); sys.exit()
if not recs or recs[0].get("type") != "start" or recs[-1].get("type") != "end":
    bad("trace not bracketed by start/end records")
if recs[0].get("frame") != 0 or recs[0].get("sample_rate") != 48000 or recs[0].get("duration_frames") != 288000:
    bad("start record %r" % recs[0])
drv = [r for r in recs if r.get("src") == "driver" and r["type"] not in ("start", "end")]
lua = [r for r in recs if r.get("src") == "lua"]
sent = [e for e in want if e["type"] in ("key", "enc", "screen")]
if len(drv) != len(sent):
    bad("%d driver records, want %d (key, enc, screen)" % (len(drv), len(sent)))
for d, e in zip(drv, sent):
    exp = dict(e); exp["scheduled"] = exp.pop("frame")
    if e["type"] == "screen":
        exp["file"] = "screen-001.png"
    got = {k: v for k, v in d.items() if k not in ("frame", "src")}
    if got != exp:
        bad("driver record %r, want fields %r" % (d, exp))
    if not d["scheduled"] <= d["frame"] <= d["scheduled"] + 63:
        bad("driver record sent at frame %d, scheduled %d" % (d["frame"], d["scheduled"]))
worst = 0
for t in ("key", "enc", "screen"):
    ds = [d for d in drv if d["type"] == t]
    ls = [l for l in lua if l["type"] == t]
    if len(ls) != len(ds):
        bad("%d lua %s records, want %d" % (len(ls), t, len(ds)))
    for d, l in zip(ds, ls):
        f = {"key": ("n", "z"), "enc": ("n", "d"), "screen": ("file",)}[t]
        if any(l.get(k) != d.get(k) for k in f):
            bad("lua record %r does not match driver record %r" % (l, d))
        if t != "screen":
            lat = l["frame"] - d["scheduled"]
            worst = max(worst, lat)
            if not 0 <= lat <= 63:
                print("LATE %d %r" % (lat, l)); sys.exit()
compat = [json.loads(l) for l in open(out + "/compat.jsonl")]
unsup = [c for c in compat if c.get("category") == "input-unsupported"]
if len(unsup) != 4 or not all(c["detail"].split()[0] in ("midi", "grid") for c in unsup):
    bad("compat log has %r, want 2 midi + 2 grid input-unsupported" % unsup)
print("OK", worst)
EOF
}

# smoke.json, paced: up to 3 runs, until 2 meet the latency bound (a loaded
# Mac can delay the main thread past one block); any other problem fails.
pass=0; lats=""
for i in 1 2 3; do
  [ "$pass" -ge 2 ] && break
  run smoke$i --out "$tmp/s$i" --inputs "$repo/tests/inputs/smoke.json"
  if [ "$rc" != 0 ]; then
    err "smoke.json run $i exit $rc, want 0; stderr: $(tail -5 "$tmp/smoke$i.err")"
    break
  fi
  res=$(check_trace "$tmp/s$i")
  case "$res" in
    OK*) pass=$((pass + 1)); lats="$lats ${res#OK }" ;;
    LATE*) lats="$lats late(${res#LATE })" ;;
    *) err "smoke.json run $i: $res"; break ;;
  esac
  if [ "$i" = 1 ]; then
    # The script's key() saw the key events. Its enc() sees none: norns'
    # encoders module (sensitivity 2 for scripts) swallows single steps,
    # upstream behavior; the lua trace records show _norns.enc got them.
    got=$(/usr/bin/grep -E '^(KEY|ENC) ' "$tmp/smoke1.out" | tr '\n' ',')
    [ "$got" = "KEY 2 1,KEY 2 0," ] || err "handlers saw '$got'"
    # The screen event called _norns.screen_export_png (a stub until #113).
    /usr/bin/grep -q 'stub: screen_event_export_png' "$tmp/smoke1.err" ||
      err "screen event: screen_export_png never called"
  fi
done
[ "$fail" = 0 ] && [ "$pass" -lt 2 ] &&
  err "key/enc latency (frames, worst per run):$lats; want 0..63 in 2 of 3 runs"
echo "engine_inputs: key/enc delivery latency, worst per run (frames):$lats"

# duration_frames sets --duration; --duration wins when given.
run short --out "$tmp/short" --inputs "$fx/short.json"
[ "$rc" = 0 ] || err "short.json exit $rc, want 0; stderr: $(tail -5 "$tmp/short.err")"
/usr/bin/grep -q 'audio stop: frames=9600 ' "$tmp/short.err" ||
  err "short.json: duration_frames 9600 not used: $(/usr/bin/grep 'audio stop' "$tmp/short.err")"
/usr/bin/grep -q '"src":"lua","type":"key","n":1,"z":1' "$tmp/short/trace.jsonl" ||
  err "short.json: a frame-0 key event was not delivered"
run shortd --inputs "$fx/short.json" --duration 0.1
[ "$rc" = 0 ] || err "short.json --duration 0.1 exit $rc, want 0"
/usr/bin/grep -q 'audio stop: frames=4800 ' "$tmp/shortd.err" ||
  err "--duration 0.1 did not win over duration_frames: $(/usr/bin/grep 'audio stop' "$tmp/shortd.err")"

# Invalid files exit 2 before the engine starts, with a message naming the
# problem, and reference norns' drive.py rejects them too.
for f in "$fx"/*.json; do
  name=$(basename "$f" .json)
  [ "$name" = short ] && continue
  run "bad_$name" --inputs "$f"
  [ "$rc" = 2 ] || err "$name.json: exit $rc, want 2"
  /usr/bin/grep -q '^morns-engine: input: ' "$tmp/bad_$name.err" ||
    err "$name.json: no 'input:' message: $(head -3 "$tmp/bad_$name.err")"
  # sample_rate 44100 is valid upstream; M1 accepts only 48000.
  if [ "$name" != rate_44100 ] && python3 -I "$drive" --validate "$f" >/dev/null 2>&1; then
    err "$name.json: drive.py accepts it, the engine rejects it"
  fi
done
python3 -I "$drive" --validate "$fx/short.json" || err "drive.py rejects short.json"
run missing --inputs "$tmp/nope.json"
[ "$rc" = 2 ] || err "missing inputs file: exit $rc, want 2"
run noval --inputs
[ "$rc" = 2 ] || err "--inputs without a value: exit $rc, want 2"

if [ $fail = 0 ]; then echo "engine_inputs: PASS"; else exit 1; fi
