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
retries=0
err() { echo "tests/engine_inputs/run.sh:1: error: $*"; fail=1; }

# #151: the engine's timing threads never call sched_yield. On macOS it is
# swtch_pri(0), which depresses even a time-constraint thread for a scheduler
# quantum (~10 ms) whenever another thread is runnable.
# lint_yield.py prints file:line per call; a crash (rc 2) fails the test.
yields=$(python3 -I "$here/lint_yield.py" "$repo/engine" "$repo/plugin" 2>&1); yrc=$?
[ $yrc = 0 ] || err "lint_yield.py failed (rc $yrc): $yields"
[ -z "$yields" ] || err "sched_yield-like call in engine/ or plugin/ (use a spin hint or a wait): $yields"
# Its own fixtures: the lint must flag the bad one and pass the clean one.
ybad=$(python3 -I "$here/lint_yield.py" "$fx/yield/bad" 2>&1)
[ "$(printf '%s\n' "$ybad" | /usr/bin/grep -c 'bad.cpp.fixture:')" = 3 ] || err "lint_yield.py on yield/bad: want 3 hits, got: $ybad"
yclean=$(python3 -I "$here/lint_yield.py" "$fx/yield/clean" 2>&1); yrc=$?
{ [ $yrc = 0 ] && [ -z "$yclean" ]; } || err "lint_yield.py on yield/clean: rc $yrc: $yclean"

# xrun_excuse <stderr file> <check_trace result>: true when a late-only result
# may be retried (#159): on CI, the driver reported xruns, and the late
# records fit catch-up bursts (at most 8 per xrun: a stall of one episode is
# a few blocks). The engine logs the xrun count, not their frames, so "near
# the xrun" cannot be checked per record without a time_source.c change.
xrun_excuse() {
  [ -n "${CI:-}" ] || return 1
  nx=$(sed -n 's/.*audio stop: .* xruns=\([0-9][0-9]*\).*/\1/p' "$1" | tail -1)
  [ "${nx:-0}" -ge 1 ] || return 1
  nl=$(printf '%s' "$2" | sed -n 's/^BAD \([0-9][0-9]*\) of .*/\1/p')
  [ -n "$nl" ] && [ "$nl" -le $((8 * nx)) ]
}

mkdir -p "$tmp/root/dust/code" "$tmp/root/dust/data" "$tmp/root/dust/audio"
# Fixture script, written here so stylua and the docs checks never see it.
cat >"$tmp/handlers.lua" <<'EOF'
-- engine_inputs fixture: prints what the key and enc handlers receive.
function init() end
function key(n, z) print(string.format("KEY %d %d", n, z)) end
function enc(n, d) print(string.format("ENC %d %d", n, d)) end
EOF
# The same, after a 0.5 s busy-wait in init(): frame 0 comes late.
cat >"$tmp/slow.lua" <<'EOF'
-- engine_inputs fixture: init() takes 0.5 s of wall (and sample) time.
local util = require("util")
function init()
  local t0 = util.time()
  while util.time() - t0 < 0.5 do
  end
end
function key(n, z) print(string.format("KEY %d %d", n, z)) end
EOF

# run <name> <args...>: run the engine on handlers.lua; sets rc.
# runs <name> <script> <args...>: the same with another script.
run() {
  n=$1; shift
  runs "$n" "$tmp/handlers.lua" "$@"
}
runs() {
  n=$1; s=$2; shift 2
  "$bin" --headless --root "$tmp/root" --script "$s" "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# check_trace <out dir> <inputs file>: prints "OK <worst latency>" or
# "BAD <reason>" for the trace and compat log of a run. Checks: start/end
# brackets (end at duration_frames, counted from init done), one driver and
# one lua record per key/enc/screen event in file order (same-frame events
# included), key/enc lua frame - scheduled in 0..63, driver records sent in
# the delivery block, one compat input-unsupported per midi/grid event.
check_trace() {
  python3 -I - "$1" "$2" <<'EOF'
import json, sys
out, inputs = sys.argv[1], sys.argv[2]
doc = json.load(open(inputs))
want = doc["events"]
dur = doc.get("duration_frames", (want[-1]["frame"] if want else 0) + 48000)
try:
    recs = [json.loads(l) for l in open(out + "/trace.jsonl")]
except (OSError, ValueError) as e:
    print("BAD trace.jsonl unreadable:", e); sys.exit()
def bad(msg):
    print("BAD", msg); sys.exit()
if not recs or recs[0].get("type") != "start" or recs[-1].get("type") != "end":
    bad("trace not bracketed by start/end records")
if recs[0].get("frame") != 0 or recs[0].get("sample_rate") != 48000 or recs[0].get("duration_frames") != dur:
    bad("start record %r" % recs[0])
if recs[-1]["frame"] != dur:
    bad("end record at frame %d, want duration_frames %d (from init done)" % (recs[-1]["frame"], dur))
drv = [r for r in recs if r.get("src") == "driver" and r["type"] not in ("start", "end")]
lua = [r for r in recs if r.get("src") == "lua"]
sent = [e for e in want if e["type"] in ("key", "enc", "screen")]
if len(drv) != len(sent):
    bad("%d driver records, want %d (key, enc, screen)" % (len(drv), len(sent)))
shots = 0
for d, e in zip(drv, sent):
    exp = dict(e); exp["scheduled"] = exp.pop("frame")
    if e["type"] == "screen":
        shots += 1
        exp["file"] = "screen-%03d.png" % shots
    got = {k: v for k, v in d.items() if k not in ("frame", "src")}
    if got != exp:
        bad("driver record %r, want fields %r" % (d, exp))
if len(lua) != len(sent):
    bad("%d lua records, want %d" % (len(lua), len(sent)))
worst, late = 0, []
for d, l in zip(drv, lua):
    f = {"key": ("type", "n", "z"), "enc": ("type", "n", "d"), "screen": ("type", "file")}[d["type"]]
    if any(l.get(k) != d.get(k) for k in f):
        bad("lua record %r does not match driver record %r (order)" % (l, d))
    if d["type"] != "screen":
        for lat in (l["frame"] - d["scheduled"], d["frame"] - d["scheduled"]):
            worst = max(worst, lat)
            if not 0 <= lat <= 63:
                late.append(lat)
if late:
    bad("%d of %d key/enc records outside 0..63 frames: %r" % (len(late), 2 * (len(sent) - shots), late[:10]))
compat = [json.loads(l) for l in open(out + "/compat.jsonl")]
unsup = [c for c in compat if c.get("category") == "input-unsupported"]
nun = len([e for e in want if e["type"] in ("midi", "grid")])
if len(unsup) != nun or not all(c["detail"].split()[0] in ("midi", "grid") for c in unsup):
    bad("compat log has %r, want %d midi/grid input-unsupported" % (unsup, nun))
print("OK", worst)
EOF
}

# trace_ok <name> <out dir> <inputs file>: check_trace, failing on BAD.
trace_ok() {
  res=$(check_trace "$2" "$3")
  case "$res" in
    OK*) echo "engine_inputs: $1: worst latency ${res#OK } frames" ;;
    *) err "$1: $res"
      # Diagnostics (#151): the late-post wake history and the driver's xruns.
      [ -n "${4:-}" ] && /usr/bin/grep -h '^input:morns: late\|audio stop\|audio xrun\|^clock_scheduler:\|^metro:' "$4" | sed 's/^/engine_inputs:   /' ;;
  esac
}

# paced_ok <name> <script> <out dir> <inputs file>: a paced run, held to the
# strict 0..63 bound. The bound assumes the driver kept time: a run whose
# driver reported an xrun (a block over a period late, so the counter caught
# up in a burst) has had the whole process stalled, which no input thread can
# beat. On the CI VM that happens (#151: xruns=1 with a 5 ms gap in the
# time-constraint clock scheduler too). Only then, only for late records and
# only on CI ($CI set; a stall on a dev machine is a real finding) and only
# when xrun_excuse holds (see above), the case
# runs once more, logged; the rerun gets no second excuse. Every retry is
# counted and the count is the last line (#159): CI prints the RETRY lines.
paced_ok() {
  runs "$1" "$2" --out "$3" --inputs "$4"
  [ "$rc" = 0 ] || { err "$1 exit $rc, want 0; stderr: $(tail -5 "$tmp/$1.err")"; return; }
  res=$(check_trace "$3" "$4")
  case "$res" in
    *"outside 0..63"*)
      if xrun_excuse "$tmp/$1.err" "$res"; then
        retries=$((retries + 1))
        echo "engine_inputs: RETRY $1 once, the driver had an xrun: $res"
        /usr/bin/grep -h '^input:morns: late\|audio stop\|audio xrun' "$tmp/$1.err" | sed 's/^/engine_inputs:   /'
        runs "$1" "$2" --out "$3-r" --inputs "$4"
        [ "$rc" = 0 ] || { err "$1 rerun exit $rc, want 0"; return; }
        trace_ok "$1 (rerun)" "$3-r" "$4" "$tmp/$1.err"
        return
      fi ;;
  esac
  trace_ok "$1" "$3" "$4" "$tmp/$1.err"
}

# smoke.json, paced (real time). A busy Mac can delay a handler past one
# block (about 1 in 300 events under full CPU load, accepted for M1 on #114);
# a result of only late records (BAD ... outside 0..63) gets one logged retry
# under the same xrun_excuse rule as paced_ok; any other failure fails at once.
run smoke --out "$tmp/s" --inputs "$repo/tests/inputs/smoke.json"
if [ "$rc" = 0 ]; then
  res=$(check_trace "$tmp/s" "$repo/tests/inputs/smoke.json")
  case "$res" in
    *"outside 0..63"*)
      if xrun_excuse "$tmp/smoke.err" "$res"; then
        retries=$((retries + 1))
        echo "engine_inputs: RETRY smoke.json paced once: $res"
        run smoke --out "$tmp/s2" --inputs "$repo/tests/inputs/smoke.json"
        s_out="$tmp/s2"
      else
        s_out="$tmp/s"
      fi ;;
    *) s_out="$tmp/s" ;;
  esac
fi
if [ "$rc" != 0 ]; then
  err "smoke.json exit $rc, want 0; stderr: $(tail -5 "$tmp/smoke.err")"
else
  trace_ok "smoke.json paced" "$s_out" "$repo/tests/inputs/smoke.json"
  # The script's key() saw the key events. Its enc() sees none: norns'
  # encoders module (sensitivity 2 for scripts) swallows single steps,
  # upstream behavior; the lua trace records show _norns.enc got them.
  got=$(/usr/bin/grep -E '^(KEY|ENC) ' "$tmp/smoke.out" | tr '\n' ',')
  [ "$got" = "KEY 2 1,KEY 2 0," ] || err "handlers saw '$got'"
  # The screen event called _norns.screen_export_png (screen:morns, #113).
  [ -s "$s_out/screen-001.png" ] ||
    err "screen event: screen_export_png did not write screen-001.png"
fi

# --fast is deterministic: the driver waits for each due event's handler
# before running past its block. A dense file (an event every 50-150
# frames, some on the same frame) is handled in full, in order, in bound.
python3 -I - "$tmp/dense.json" <<'EOF'
import json, sys
ev, fr = [], 0
for k in range(400):
    fr += (50, 150, 0, 97)[k % 4]
    ev.append({"frame": fr, "type": "key", "n": 2 + k % 2, "z": k % 2} if k % 3
              else {"frame": fr, "type": "enc", "n": 1 + k % 3, "d": k % 7 - 3})
json.dump({"format": "morns-inputs/1", "events": ev}, open(sys.argv[1], "w"))
EOF
run fast --out "$tmp/f" --fast --inputs "$tmp/dense.json"
[ "$rc" = 0 ] || err "dense --fast exit $rc, want 0; stderr: $(tail -5 "$tmp/fast.err")"
trace_ok "dense.json --fast" "$tmp/f" "$tmp/dense.json"

# The run limit counts from init done: an event at frame == duration_frames
# is delivered; same-frame events run in file order.
paced_ok edge "$tmp/handlers.lua" "$tmp/e" "$fx/edge.json"
run edgef --out "$tmp/ef" --fast --inputs "$fx/edge.json"
trace_ok "edge.json --fast" "$tmp/ef" "$fx/edge.json"
# A slow init() (0.5 s) does not eat the run: its frame-0 key still arrives.
paced_ok slow "$tmp/slow.lua" "$tmp/sl" "$fx/short.json"

# #195: an xrun is logged with its frames (from init done), so a late record
# can be matched to the stall that delayed it. SIGSTOP stalls the whole
# process for 0.2 s after init done: a late episode of about 9600 frames.
# Other xruns (a slow CI boot, before init done, or a stray one) may come too.
"$bin" --headless --root "$tmp/root" --script "$tmp/handlers.lua" --out "$tmp/x" \
  --inputs "$fx/short.json" --duration 2 >"$tmp/xrun.out" 2>"$tmp/xrun.err" </dev/null &
pid=$!
# Up to 30 s for init done (the start record), so STOP never lands in boot.
for _ in $(seq 1 600); do
  [ -s "$tmp/x/trace.jsonl" ] && break
  sleep 0.05
done
if [ -s "$tmp/x/trace.jsonl" ]; then
  sleep 0.2
  kill -STOP "$pid"; sleep 0.2; kill -CONT "$pid"
  wait "$pid"; rc=$?
  [ "$rc" = 0 ] || err "xrun run exit $rc, want 0"
  ok=0
  while read -r xa xb; do
    [ -n "$xb" ] && [ $((xb - xa)) -ge 4800 ] && [ $((xb - xa)) -le 48000 ] && ok=1
  done <<EOF
$(sed -n 's/.*audio xrun: frames \([0-9]*\) to \([0-9]*\) from init done.*/\1 \2/p' "$tmp/xrun.err")
EOF
  /usr/bin/grep -q 'audio stop: .* xruns=[1-9]' "$tmp/xrun.err" && [ $ok = 1 ] ||
    err "SIGSTOP 0.2 s: want xruns>=1 and an 'audio xrun: frames A to B from init done' line with B-A in 4800..48000; got: $(/usr/bin/grep 'audio' "$tmp/xrun.err" | tr '\n' '|')"
else
  kill "$pid" 2>/dev/null; wait "$pid"
  err "xrun run: no trace.jsonl start record after 30 s"
fi

# duration_frames sets the run length (from init done); --duration wins.
paced_ok short "$tmp/handlers.lua" "$tmp/short" "$fx/short.json"
run shortd --out "$tmp/shortd" --inputs "$fx/short.json" --duration 0.1
[ "$rc" = 0 ] || err "short.json --duration 0.1 exit $rc, want 0"
end=$(tail -1 "$tmp/shortd/trace.jsonl")
[ "$end" = '{"frame":4800,"src":"driver","type":"end"}' ] ||
  err "--duration 0.1 with --inputs: end record '$end', want frame 4800 from init done"

# Invalid files exit 2 before the engine starts, with a message naming the
# problem; drive.py rejects them too, except the engine-only M1 rules.
expect() {
  case "$1" in
    backwards) echo "events[1].frame goes backwards" ;;
    bad_format) echo "'format' must be 'morns-inputs/1'" ;;
    duration_short) echo "duration_frames must be an integer >= the last event frame" ;;
    duration_2p53) echo "duration_frames must be <= 2^53" ;;
    enc_n_range) echo "events[0] (enc) has bad fields" ;;
    events_missing) echo "'events' must be an array" ;;
    frame_bool | frame_float | frame_negative) echo "events[0].frame must be an integer >= 0" ;;
    frame_2p53) echo "events[0].frame must be <= 2^53" ;;
    grid_zero) echo "events[0] (grid) has bad fields" ;;
    key_z_range) echo "events[0] (key) has bad fields" ;;
    midi_long) echo "events[0] (midi) has bad fields" ;;
    not_json) echo "not valid JSON: unexpected character at byte 37" ;;
    nul_key | nul_type | nul_format) echo "not valid JSON: \\u0000 in a string" ;;
    rate_44100) echo "sample_rate must be 48000 in M1 (got 44100)" ;;
    trailing) echo "not valid JSON: extra data after the document" ;;
    unknown_field) echo "events[0] (enc) has unknown field(s): 'dd'" ;;
    unknown_top) echo "unknown top-level key(s): 'evnets'" ;;
    unknown_type) echo "events[0] has unknown type 'knob'" ;;
    *) echo "?" ;;
  esac
}
for f in "$fx"/*.json; do
  name=$(basename "$f" .json)
  case "$name" in
    short | edge) continue ;;
    ok_*)
      # Valid for both: the engine runs it (no time after init) and exits 0.
      run "$name" --inputs "$f" --duration 0
      [ "$rc" = 0 ] || err "$name.json: exit $rc, want 0: $(/usr/bin/grep 'input' "$tmp/$name.err" | head -2)"
      python3 -I "$drive" --validate "$f" >/dev/null 2>&1 || err "$name.json: drive.py rejects it"
      continue ;;
  esac
  run "bad_$name" --inputs "$f"
  [ "$rc" = 2 ] || err "$name.json: exit $rc, want 2"
  want="morns-engine: input: $(expect "$name")"
  got=$(head -1 "$tmp/bad_$name.err")
  case "$got" in
    "$want"*) ;;
    *) err "$name.json: message '$got', want '$want'" ;;
  esac
  case "$name" in
    rate_44100 | frame_2p53 | duration_2p53) ;; # M1 rules; drive.py accepts these
    *)
      python3 -I "$drive" --validate "$f" >/dev/null 2>&1 &&
        err "$name.json: drive.py accepts it, the engine rejects it" ;;
  esac
done
python3 -I "$drive" --validate "$fx/short.json" || err "drive.py rejects short.json"
run missing --inputs "$tmp/nope.json"
[ "$rc" = 2 ] || err "missing inputs file: exit $rc, want 2"
run noval --inputs
[ "$rc" = 2 ] || err "--inputs without a value: exit $rc, want 2"

echo "engine_inputs: RETRIES $retries"
if [ $fail = 0 ]; then echo "engine_inputs: PASS"; else exit 1; fi
