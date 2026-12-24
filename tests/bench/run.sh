#!/usr/bin/env bash
# `just test bench`: bench/bench.py against the deterministic selftest suite
# (ticket #68). Checks the BENCH output format, exit codes, NOISY marking,
# baseline-relative targets, the machine id and error handling. Portable:
# bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
cd "$root" || exit 1
tmp=$(mktemp -d "${TMPDIR:-/tmp}/bench.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/bench/run.sh: error: $*"; fail=1; }
bench() { python3 -B bench/bench.py "$@"; }
export BENCH_RESULTS_DIR="$tmp/results" BENCH_BASELINES_DIR="$tmp/baselines"

# Pass target: exit 0, format, last line.
out=$(bench selftest --target bench/targets/selftest-pass.json); rc=$?
[ $rc = 0 ] || err "pass target exited $rc"
last=$(printf '%s\n' "$out" | tail -n 1)
case $last in
  "BENCH RESULT: PASS (0 of 2 targets failed; 0 noisy; correctness PASS)") ;;
  *) err "bad pass RESULT line: $last" ;;
esac
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH selftest\.alpha\.value += +10(\.0+)? +target <= 15 +PASS +\(no baseline, spread [0-9.]+\)$' ||
  err "metric line format wrong: $out"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness += .+ +PASS$' || err "no correctness line: $out"
[ -n "$(ls "$tmp/results" 2>/dev/null)" ] || err "no results file written"

# Fail target: exit 1, FAIL last line.
out=$(bench selftest --target bench/targets/selftest-fail.json); rc=$?
[ $rc = 1 ] || err "fail target exited $rc, want 1"
case $(printf '%s\n' "$out" | tail -n 1) in
  "BENCH RESULT: FAIL (1 of 2 targets failed;"*) ;;
  *) err "bad fail RESULT line: $out" ;;
esac

# Noisy target: NOISY line, not a failure.
out=$(bench selftest --target bench/targets/selftest-noisy.json); rc=$?
[ $rc = 0 ] || err "noisy target exited $rc, want 0"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH .* NOISY ' || err "no NOISY line: $out"
case $(printf '%s\n' "$out" | tail -n 1) in
  "BENCH RESULT: PASS (0 of 2 targets failed; "[12]" noisy;"*) ;;
  *) err "noisy RESULT line wrong: $out" ;;
esac

# Baseline-relative target: needs the baseline for this machine.
mkdir -p "$tmp/baselines"
mid=$(bench --machine-id)
printf '%s\n' "$mid" | /usr/bin/grep -Eq '^[a-z0-9.-]+$' || err "bad machine id: $mid"
cat > "$tmp/rel.json" <<'JSON'
{"suite": "selftest", "metrics": {"selftest.alpha.value": {"op": "<=", "lower_than_baseline_pct": 20}}}
JSON
echo '{"metrics": {"selftest.alpha.value": 20}}' > "$tmp/baselines/$mid.json"
out=$(bench selftest --target "$tmp/rel.json"); rc=$?
[ $rc = 0 ] || err "relative target should pass vs baseline 20 (limit 16): $out"
printf '%s\n' "$out" | /usr/bin/grep -q 'baseline 20' || err "baseline not shown: $out"
echo '{"metrics": {"selftest.alpha.value": 11}}' > "$tmp/baselines/$mid.json"
bench selftest --target "$tmp/rel.json" >/dev/null; rc=$?
[ $rc = 1 ] || err "relative target should fail vs baseline 11 (limit 8.8), rc=$rc"

# Errors.
bench no-such-suite >/dev/null 2>&1; rc=$?
[ $rc -ne 0 ] || err "unknown suite exited 0"
bench selftest --target "$tmp/missing.json" >/dev/null 2>&1; rc=$?
[ $rc -ne 0 ] || err "missing target file exited 0"

# Suite-driven error paths. mk <name> <suite args...> writes a target with suite_args.
mk() {
  n=$1; shift
  a=""; for x in "$@"; do a="$a${a:+, }\"$x\""; done
  printf '{"suite": "selftest", "suite_args": [%s], "metrics": {"selftest.alpha.value": {"op": "<=", "limit": 15}}}\n' "$a" > "$tmp/$n.json"
}
mk cfalse --correctness false
out=$(bench selftest --target "$tmp/cfalse.json" 2>&1); rc=$?
[ $rc = 1 ] || err "correctness false exited $rc, want 1"
case $(printf '%s\n' "$out" | tail -n 1) in
  "BENCH RESULT: FAIL (0 of 1 targets failed; 0 noisy; correctness FAIL)") ;;
  *) err "correctness false RESULT wrong: $out" ;;
esac
mk cnone --correctness none
out=$(bench selftest --target "$tmp/cnone.json" 2>&1); rc=$?
[ $rc = 1 ] || err "no correctness line exited $rc, want 1"
printf '%s\n' "$out" | tail -n 1 | /usr/bin/grep -q 'correctness FAIL' || err "no correctness line not FAIL: $out"
mk omit --omit alpha.value
out=$(bench selftest --target "$tmp/omit.json" 2>&1); rc=$?
[ $rc = 1 ] || err "missing metric exited $rc, want 1"
printf '%s\n' "$out" | /usr/bin/grep -Eq 'selftest\.alpha\.value = missing +target <= 15 +FAIL' || err "missing metric line wrong: $out"
for bad in 'not json' '{"metric": "a.b", "value": NaN}' '{"metric": "a.b", "value": Infinity}' '5' '[1]' '{"metric": "a.b"}' '{"metric": "a.b", "value": true}' '{"correctness": "yes"}' '{"other": 1}'; do
  mk bad --emit "$(printf '%s' "$bad" | sed 's/"/\\"/g')"
  out=$(bench selftest --target "$tmp/bad.json" 2>&1); rc=$?
  [ $rc = 2 ] || err "bad line '$bad' exited $rc, want 2"
  case $out in *Traceback*) err "bad line '$bad' crashed: $out" ;; esac
done
# Large spread, every run past the limit: FAIL (not NOISY). Straddling: NOISY (above).
echo '{"suite_args": ["--spread", "0.5"], "metrics": {"selftest.alpha.value": {"op": "<=", "limit": 3, "noise": 0.05}}}' > "$tmp/past.json"
out=$(bench selftest --target "$tmp/past.json" 2>&1); rc=$?
[ $rc = 1 ] || err "large spread past limit exited $rc, want 1"
printf '%s\n' "$out" | /usr/bin/grep -Eq 'selftest\.alpha\.value = .* FAIL ' || err "large spread past limit not FAIL: $out"
# Large spread, every run on the passing side: PASS.
echo '{"suite_args": ["--spread", "0.5"], "metrics": {"selftest.alpha.value": {"op": "<=", "limit": 99, "noise": 0.05}}}' > "$tmp/side.json"
out=$(bench selftest --target "$tmp/side.json" 2>&1) || err "large spread on passing side failed: $out"
printf '%s\n' "$out" | /usr/bin/grep -Eq 'selftest\.alpha\.value = .* PASS ' || err "large spread passing side not PASS: $out"
# Bad op dies; metrics without a target say "no target".
echo '{"metrics": {"selftest.alpha.value": {"op": "<", "limit": 15}}}' > "$tmp/op.json"
bench selftest --target "$tmp/op.json" >/dev/null 2>&1; rc=$?
[ $rc = 2 ] || err "bad op exited $rc, want 2"
out=$(bench selftest 2>&1) || err "no-target run failed: $out"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH selftest\.beta\.value = 20 +no target +\(no baseline' || err "no-target line wrong: $out"

# --record-baseline (ticket #74): writes the medians, with the machine's chip,
# core count, OS version and load average, to <baselines>/<machine-id>.json;
# keeps other metrics already there; the next run shows them as the baseline.
rm -rf "$tmp/baselines"; mkdir -p "$tmp/baselines"
echo '{"metrics": {"other.suite.metric": 7}}' > "$tmp/baselines/$mid.json"
out=$(bench selftest --record-baseline 2>&1) || err "--record-baseline failed: $out"
python3 -B - "$tmp/baselines/$mid.json" <<'PY' || err "baseline file wrong: $(cat "$tmp/baselines/$mid.json")"
import json, os, sys
b = json.load(open(sys.argv[1]))
m = b["metrics"]
assert m["selftest.alpha.value"] == 10 and m["selftest.beta.value"] == 20, m
assert m["other.suite.metric"] == 7, m
for k in ("machine_id", "chip", "cores", "os", "suites"):
    assert k in b, k
assert "git" not in b and "provisional" not in b, b  # provenance is per suite (#126)
assert isinstance(b["cores"], int) and b["cores"] > 0, b["cores"]
p = b["suites"]["selftest"]
for k in ("loadavg", "date", "git", "dirty", "provisional"):
    assert k in p, k
assert isinstance(p["dirty"], bool), p["dirty"]
assert p["provisional"] == (p["loadavg"][0] >= 0.25 * os.cpu_count()), p
assert len(p["loadavg"]) == 3, p["loadavg"]
# A suite kept from a file with no provenance at all is marked unknown.
assert b["suites"]["other"] == {k: "unknown" for k in ("git", "dirty", "date", "loadavg", "provisional")}, b
PY
# The quiet limit scales with the CPU count (ADR 0036): 0.25 per logical CPU.
python3 -B - <<'PY' || err "quiet load limit wrong"
import sys
sys.path.insert(0, "bench")
import bench
assert not bench.is_provisional(2.0, cpus=10) and bench.is_provisional(3.0, cpus=10)
assert bench.is_provisional(2.5, cpus=10) and not bench.is_provisional(2.49, cpus=10)
assert bench.is_provisional(0.25, cpus=1) and not bench.is_provisional(0.24, cpus=1)
assert bench.is_provisional(0.25, cpus=0)  # unknown count counts as 1 CPU
PY
out=$(bench selftest --target bench/targets/selftest-pass.json) || err "run after recording failed"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH selftest\.alpha\.value += .*\(baseline 10,' || err "recorded baseline not used: $out"
# Recording again prunes this suite's metrics it no longer emits (selftest.gone.value),
# and keeps other suites' metrics.
python3 -B - "$tmp/baselines/$mid.json" <<'PY'
import json, sys
b = json.load(open(sys.argv[1])); b["metrics"]["selftest.gone.value"] = 3
json.dump(b, open(sys.argv[1], "w"))
PY
bench selftest --record-baseline >/dev/null 2>&1 || err "second --record-baseline failed"
python3 -B - "$tmp/baselines/$mid.json" <<'PY' || err "stale metric not pruned: $(cat "$tmp/baselines/$mid.json")"
import json, sys
m = json.load(open(sys.argv[1]))["metrics"]
assert "selftest.gone.value" not in m, m
assert m["other.suite.metric"] == 7 and m["selftest.alpha.value"] == 10, m
PY
# A run that fails correctness records nothing.
mk cfalse2 --correctness false
cp "$tmp/baselines/$mid.json" "$tmp/before.json"
python3 -B bench/bench.py selftest --target "$tmp/cfalse2.json" --record-baseline >/dev/null 2>&1
cmp -s "$tmp/before.json" "$tmp/baselines/$mid.json" || err "baseline recorded from an incorrect run"

# An older baseline file (one provenance at the top level) has it moved to
# the suites it keeps; the suite just recorded gets its own (#126).
cat > "$tmp/baselines/$mid.json" <<'JSON'
{"git": "abc1234", "dirty": true, "date": "2026-12-18T05:14:28Z", "loadavg": [1.39, 2.66, 3.5],
 "provisional": true, "metrics": {"bridge.x.p99_us": 40, "selftest.alpha.value": 9}}
JSON
bench selftest --record-baseline >/dev/null 2>&1 || err "--record-baseline over an old-shape file failed"
python3 -B - "$tmp/baselines/$mid.json" <<'PY' || err "old-shape baseline not migrated: $(cat "$tmp/baselines/$mid.json")"
import json, sys
b = json.load(open(sys.argv[1]))
assert "git" not in b, b
assert b["suites"]["bridge"] == {"git": "abc1234", "dirty": True, "date": "2026-12-18T05:14:28Z",
                                 "loadavg": [1.39, 2.66, 3.5], "provisional": True}, b
assert b["suites"]["selftest"]["git"] != "abc1234", b
assert b["metrics"]["bridge.x.p99_us"] == 40 and b["metrics"]["selftest.alpha.value"] == 10, b
PY

# regress_pct (#126): an absolute limit plus a bound relative to the baseline;
# the stricter one applies. A 2x regression fails even far inside the limit.
cat > "$tmp/reg.json" <<'JSON'
{"metrics": {"selftest.alpha.value": {"op": "<=", "limit": 15, "regress_pct": 25}}}
JSON
# regbase <value> <provisional>: the selftest suite's baseline.
regbase() { printf '{"suites": {"selftest": {"provisional": %s}}, "metrics": {"selftest.alpha.value": %s}}\n' "$2" "$1" > "$tmp/baselines/$mid.json"; }
regbase 5 false
out=$(bench selftest --target "$tmp/reg.json" 2>&1); rc=$?
[ $rc = 1 ] || err "2x regression (10 vs baseline 5) exited $rc, want 1: $out"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH selftest\.alpha\.value = 10 +target <= 6\.25 +FAIL +\(baseline 5; limit 15, regress \+25%, spread' || err "regression line wrong: $out"
regbase 9 false
out=$(bench selftest --target "$tmp/reg.json" 2>&1) || err "11% over baseline should pass a 25% bound: $out"
# A provisional suite baseline does not gate: only the absolute limit applies.
regbase 5 true
out=$(bench selftest --target "$tmp/reg.json" 2>&1) || err "regression vs a provisional baseline should not gate: $out"
printf '%s\n' "$out" | /usr/bin/grep -q 'provisional baseline, not gated' || err "provisional note missing: $out"
# No baseline: the absolute limit only.
rm -f "$tmp/baselines/$mid.json"
out=$(bench selftest --target "$tmp/reg.json" 2>&1) || err "regress_pct without a baseline should use the limit: $out"
# Straddling the regression bound with a wide spread is NOISY (ADR 0027).
echo '{"suite_args": ["--spread", "0.5"], "metrics": {"selftest.alpha.value": {"op": "<=", "limit": 99, "regress_pct": 25, "noise": 0.05}}}' > "$tmp/regn.json"
regbase 8 false
out=$(bench selftest --target "$tmp/regn.json" 2>&1) || err "straddled regression bound should be NOISY, not FAIL: $out"
printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH selftest\.alpha\.value = .* NOISY ' || err "straddled regression bound not NOISY: $out"
rm -f "$tmp/baselines/$mid.json"

# Goldens (ticket #126): bench.py exports BENCH_SUITE_GOLDEN_DIR
# (<BENCH_GOLDEN_DIR or tests/golden>/<suite>) and BENCH_RECORD_GOLDEN (1 on
# the first run of --record-golden, else 0). The selftest suite's --golden
# records or compares <dir>/selftest.txt.
export BENCH_GOLDEN_DIR="$tmp/golden"
mk golden --golden
out=$(bench selftest --target "$tmp/golden.json" 2>&1); rc=$?
[ $rc = 1 ] || err "missing golden exited $rc, want 1: $out"
printf '%s\n' "$out" | /usr/bin/grep -q 'record-golden' || err "missing golden detail does not say how to record: $out"
out=$(bench selftest --target "$tmp/golden.json" --record-golden --runs 3 2>&1); rc=$?
[ $rc = 0 ] || err "--record-golden exited $rc: $out"
[ -f "$tmp/golden/selftest/selftest.txt" ] || err "--record-golden wrote no golden"
printf '%s\n' "$out" | /usr/bin/grep -q 'compared' || err "runs after the recording one did not compare: $out"
out=$(bench selftest --target "$tmp/golden.json" 2>&1) || err "run against recorded golden failed: $out"
echo "alpha 11" > "$tmp/golden/selftest/selftest.txt"
out=$(bench selftest --target "$tmp/golden.json" 2>&1); rc=$?
[ $rc = 1 ] || err "changed golden exited $rc, want 1: $out"
unset BENCH_GOLDEN_DIR

# Skipped scenarios (ticket #126): {"skip": "<scenario>", "detail": ".."}
# prints one BENCH <suite>.<scenario> = SKIP line, not counted as a target.
mk skip --skip polyperc16
out=$(bench selftest --target "$tmp/skip.json" 2>&1) || err "skip run failed: $out"
n=$(printf '%s\n' "$out" | /usr/bin/grep -Ec '^BENCH selftest\.polyperc16 += SKIP +\(selftest: not yet\)$')
[ "$n" = 1 ] || err "want one SKIP line for polyperc16, got $n: $out"
case $(printf '%s\n' "$out" | tail -n 1) in
  "BENCH RESULT: PASS (0 of 1 targets failed; 0 noisy; correctness PASS)") ;;
  *) err "skip RESULT line wrong: $out" ;;
esac
for bad in '{"skip": 5}' '{"skip": ""}'; do
  mk bad --emit "$(printf '%s' "$bad" | sed 's/"/\\"/g')"
  bench selftest --target "$tmp/bad.json" >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "bad skip line '$bad' exited $rc, want 2"
done

# morns-engine --bench-rt (ticket #126) and the rt suite: macOS arm64 with the
# engine built (`just build morns-engine`); skipped elsewhere.
engine="$root/build/engine/morns-engine"
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP bench rt engine checks (needs macOS arm64)"
elif [ ! -x "$engine" ]; then
  err "$engine missing; run just build morns-engine"
else
  # wavpeak <wav>: "<frames> <peak dBFS>" of a 48 kHz stereo float WAV.
  wavpeak() { python3 -I bench/suites/rt/run --wav-peak "$1"; }
  "$engine" --bench-rt nosuch >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "--bench-rt nosuch exited $rc, want 2"
  "$engine" --bench-rt polyperc16 >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "--bench-rt polyperc16 (M2) exited $rc, want 2"
  "$engine" --bench-rt idle --script x.lua >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "--bench-rt with --script exited $rc, want 2"
  out=$("$engine" --bench-rt idle --duration 0.5 --out "$tmp/idle" 2>"$tmp/idle.err"); rc=$?
  [ $rc = 0 ] || err "--bench-rt idle exited $rc: $(cat "$tmp/idle.err")"
  python3 -I - "$out" <<'PY' || err "--bench-rt idle stdout wrong: $out"
import json, math, sys
lines = [l for l in sys.argv[1].splitlines() if l.strip()]
assert len(lines) == 1, lines
d = json.loads(lines[0])
assert d["scenario"] == "idle", d
assert d["blocks"] == 375, d  # 0.5 s of 64-frame blocks, after the warmup
for k in ("median_pct", "p99_pct", "max_pct"):
    assert isinstance(d[k], float) and math.isfinite(d[k]) and d[k] > 0, (k, d)
assert d["median_pct"] <= d["p99_pct"] <= d["max_pct"], d
PY
  # The WAV is the first 2 s from frame 0 (here the whole run: warmup + 0.5 s).
  read -r frames peak <<EOF
$(wavpeak "$tmp/idle/audio.wav")
EOF
  [ "${frames:-0}" = 33600 ] || err "idle WAV has ${frames:-?} frames, want 33600 (0.2 s warmup + 0.5 s)"
  python3 -I -c "import sys; sys.exit(0 if float('$peak') <= -120 else 1)" || err "idle WAV not silent: $peak dBFS"
  for s in softcut6 mixfx all; do
    "$engine" --bench-rt $s --duration 2 --out "$tmp/$s.1" >/dev/null 2>&1 || err "--bench-rt $s failed"
    "$engine" --bench-rt $s --duration 2 --out "$tmp/$s.2" >/dev/null 2>&1 || err "--bench-rt $s (2nd) failed"
    read -r frames peak <<EOF
$(wavpeak "$tmp/$s.1/audio.wav")
EOF
    [ "${frames:-0}" = 96000 ] || err "$s WAV has ${frames:-?} frames, want 96000 (2 s)"
    python3 -I -c "import sys; sys.exit(0 if -30 <= float('$peak') <= 12 else 1)" || err "$s WAV peak $peak dBFS out of range"
    cmp -s "$tmp/$s.1/audio.wav" "$tmp/$s.2/audio.wav" || err "$s WAV differs between runs"
  done
  # The suite against goldens it records (BENCH_GOLDEN_DIR), on the debug
  # engine (MORNS_BENCH_ENGINE), so the test never builds.
  export BENCH_GOLDEN_DIR="$tmp/rtgolden" MORNS_BENCH_ENGINE="$engine"
  echo '{"suite_args": ["--seconds", "2", "--scenarios", "idle,softcut6"]}' > "$tmp/rt.json"
  out=$(bench rt --target "$tmp/rt.json" --runs 2 --record-golden 2>&1); rc=$?
  [ $rc = 0 ] || err "rt --record-golden exited $rc: $out"
  [ -f "$tmp/rtgolden/rt/softcut6.wav" ] || err "rt --record-golden wrote no softcut6 golden"
  for m in idle.median_pct idle.p99_pct idle.max_pct softcut6.median_pct softcut6.p99_pct softcut6.max_pct; do
    printf '%s\n' "$out" | /usr/bin/grep -Eq "^BENCH rt\\.$m = [0-9.e+-]+ +no target" || err "no rt.$m line: $out"
  done
  for m in polyperc16 molly8 timber8; do
    printf '%s\n' "$out" | /usr/bin/grep -Eq "^BENCH rt\\.$m = SKIP " || err "no rt.$m SKIP line: $out"
  done
  out=$(bench rt --target "$tmp/rt.json" --runs 1 2>&1); rc=$?
  [ $rc = 0 ] || err "rt against its goldens exited $rc: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness = rt: 2 scenarios null against golden .* PASS$' || err "rt correctness line wrong: $out"
  # A golden with a different sound fails correctness.
  cp "$tmp/rtgolden/rt/idle.wav" "$tmp/rtgolden/rt/softcut6.wav"
  out=$(bench rt --target "$tmp/rt.json" --runs 1 2>&1); rc=$?
  [ $rc = 1 ] || err "rt against a wrong golden exited $rc, want 1: $out"
  printf '%s\n' "$out" | /usr/bin/grep -q 'softcut6' || err "wrong-golden detail does not name softcut6: $out"
  unset BENCH_GOLDEN_DIR MORNS_BENCH_ENGINE

  # morns-engine --timing (ticket #127): needs --out; not a --bench-rt flag.
  "$engine" --headless --root "$tmp" --script x --timing >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "--timing without --out exited $rc, want 2"
  "$engine" --bench-rt idle --timing --out "$tmp/t" >/dev/null 2>&1; rc=$?
  [ $rc = 2 ] || err "--bench-rt with --timing exited $rc, want 2"
  # The lua suite (#127) on its two committed fixtures, short (48 clock.sync
  # wakes), against goldens it records; --keep keeps each run's --out.
  export BENCH_GOLDEN_DIR="$tmp/luagolden" MORNS_BENCH_ENGINE="$engine"
  echo '{"suite_args": ["--wakes", "48", "--scenarios", "softcut_heavy,grid_heavy", "--keep", "'"$tmp/luakeep"'"]}' > "$tmp/lua.json"
  out=$(bench lua --target "$tmp/lua.json" --runs 2 --record-golden 2>&1); rc=$?
  [ $rc = 0 ] || err "lua --record-golden exited $rc: $out"
  for s in softcut_heavy grid_heavy; do
    [ -f "$tmp/luagolden/lua/$s.png" ] || err "lua --record-golden wrote no $s golden"
    for m in dispatch.p99_ms redraw.p99_ms clock_sync_jitter.p99_ms excess_blocks.max excess_blocks.p99; do
      printf '%s\n' "$out" | /usr/bin/grep -Eq "^BENCH lua\\.$s\\.$m = [0-9.e+-]+ +no target" || err "no lua.$s.$m line: $out"
    done
  done
  # Each kept run: run.json, screen-final.png, timing.jsonl with dispatch
  # records (grid_heavy: grid keys) and redraw spans after init, and the
  # probe's 48 sync lines on stdout.
  python3 -I - "$tmp/luakeep" <<'PY' || err "lua suite outputs wrong (see above)"
import json, os, sys
keep = sys.argv[1]
for s in ("softcut_heavy", "grid_heavy"):
    d = os.path.join(keep, "0", s)
    init = json.load(open(os.path.join(d, "run.json")))["init_frame"]
    assert os.path.getsize(os.path.join(d, "screen-final.png")) > 0, s
    recs = [json.loads(l) for l in open(os.path.join(d, "timing.jsonl"))]
    for r in recs:
        assert r["k"] in ("dispatch", "redraw"), r
        assert isinstance(r["f"], int) and r["us"] >= 0, r
        assert r["k"] != "dispatch" or isinstance(r["type"], int), r
    after = [r for r in recs if r["f"] >= init]
    nd = sum(r["k"] == "dispatch" for r in after)
    nr = sum(r["k"] == "redraw" for r in after)
    assert nd > 50 and nr >= 3, (s, nd, nr)
    sync = [l for l in open(os.path.join(d, "stdout.txt")) if l.startswith("bench-lua: sync ")]
    assert len(sync) == 48, (s, len(sync))
    assert all(abs(float(l.split()[2])) < 48000 for l in sync), s
    # #179: "sync <late> <target frame> <wake frame>"; the wake is read on a
    # block boundary, and late = wake - target.
    for l in sync:
        late, target, wake = float(l.split()[2]), float(l.split()[3]), int(l.split()[4])
        assert wake % 64 == 0 and wake > 0, (s, l)
        assert abs(wake - target - late) <= 1, (s, l)
PY
  # excess_blocks (#179), deterministic: --replay DIR reads a kept run
  # instead of running the engine. Every wake on the first block boundary at
  # or after its target reads 0 and passes the committed lua-m1 target; one
  # wake a block (64 frames) later fails excess_blocks.max.
  rp="$tmp/luareplay"
  mkdir -p "$rp"
  cp -R "$tmp/luakeep/0/softcut_heavy" "$rp/softcut_heavy"
  cp "$tmp/luagolden/lua/softcut_heavy.png" "$rp/golden-softcut_heavy.png"
  # synth <late wake index or -1>: 1000 wakes 750 frames apart, targets off the
  # block grid, each woken on the first boundary at or after its target.
  synth() {
    python3 -I - "$rp/softcut_heavy/stdout.txt" "$1" <<'PY'
import sys
out, late = sys.argv[1], int(sys.argv[2])
with open(out, "w") as f:
    for i in range(1000):
        t = 100000 + 750 * i + 0.5
        w = -(-int(t) // 64) * 64 + (64 if i == late else 0)
        f.write("bench-lua: sync %.1f %.1f %d\n" % (w - t, t, w))
    f.write("bench-lua: done\n")
PY
  }
  python3 -I - "$rp/target.json" "$rp" <<'PY'
import json, sys
t = json.load(open("bench/targets/lua-m1.json"))
m = {k: v for k, v in t["metrics"].items() if k.startswith("lua.softcut_heavy.excess_blocks.")}
assert set(m) == {"lua.softcut_heavy.excess_blocks.max", "lua.softcut_heavy.excess_blocks.p99"}, m
json.dump({"suite": "lua", "suite_args": ["--wakes", "1000", "--scenarios", "softcut_heavy", "--replay", sys.argv[2]],
           "metrics": m}, open(sys.argv[1], "w"))
PY
  export BENCH_GOLDEN_DIR="$tmp/replaygolden"
  mkdir -p "$tmp/replaygolden/lua"
  cp "$rp/golden-softcut_heavy.png" "$tmp/replaygolden/lua/softcut_heavy.png"
  synth -1
  out=$(bench lua --target "$rp/target.json" --runs 1 2>&1); rc=$?
  [ $rc = 0 ] || err "replay with every wake on time exited $rc: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH lua\.softcut_heavy\.excess_blocks\.max = 0 +target <= 0 +PASS' || err "on-time excess_blocks.max line wrong: $out"
  synth 417
  out=$(bench lua --target "$rp/target.json" --runs 1 2>&1); rc=$?
  [ $rc = 1 ] || err "replay with one wake a block late exited $rc, want 1: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH lua\.softcut_heavy\.excess_blocks\.max = 1 +target <= 0 +FAIL' || err "one-block-late excess_blocks.max not FAIL: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH lua\.softcut_heavy\.excess_blocks\.p99 = 0 +target <= 0 +PASS' || err "one late wake moved excess_blocks.p99: $out"
  export BENCH_GOLDEN_DIR="$tmp/luagolden"
  out=$(bench lua --target "$tmp/lua.json" --runs 1 2>&1); rc=$?
  [ $rc = 0 ] || err "lua against its goldens exited $rc: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness = lua: 2 scenarios match golden .* PASS$' || err "lua correctness line wrong: $out"
  # A golden with a different screen fails correctness.
  cp "$tmp/luagolden/lua/grid_heavy.png" "$tmp/luagolden/lua/softcut_heavy.png"
  out=$(bench lua --target "$tmp/lua.json" --runs 1 2>&1); rc=$?
  [ $rc = 1 ] || err "lua against a wrong golden exited $rc, want 1: $out"
  printf '%s\n' "$out" | /usr/bin/grep -q 'softcut_heavy' || err "wrong-golden detail does not name softcut_heavy: $out"
  unset BENCH_GOLDEN_DIR MORNS_BENCH_ENGINE

  # The startup suite (#128) on its minimal scenario (tests/engine_boot's
  # init_ok.lua), 2 spawns per run: spawn to "ready" and to "init done".
  export MORNS_BENCH_ENGINE="$engine"
  echo '{"suite_args": ["--spawns", "2", "--scenarios", "bare"]}' > "$tmp/startup.json"
  out=$(bench startup --target "$tmp/startup.json" --runs 2 2>&1); rc=$?
  [ $rc = 0 ] || err "startup exited $rc: $out"
  for m in ready init load; do
    printf '%s\n' "$out" | /usr/bin/grep -Eq "^BENCH startup\\.bare\\.$m\\.median_ms = [0-9.e+-]+ +no target" || err "no startup.bare.$m line: $out"
  done
  for s in polyperc own_engine sclang_compile; do
    printf '%s\n' "$out" | /usr/bin/grep -Eq "^BENCH startup\\.$s = SKIP +\\(M2: " || err "no startup.$s SKIP (M2) line: $out"
  done
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness = startup: 1 scenarios? .* PASS$' || err "startup correctness line wrong: $out"
  # ready and init count from the spawn: 0 < ready < init; load (script
  # load to init done) is shorter than init.
  python3 -I - "$out" <<'PY' || err "startup medians out of order: $out"
import re, sys
v = {m: float(re.search(r"^BENCH startup\.bare\.%s\.median_ms = (\S+)" % m, sys.argv[1], re.M).group(1))
     for m in ("ready", "init", "load")}
assert 0 < v["ready"] < v["init"] < 60000, v
assert 0 < v["load"] < v["init"], v
PY
  # An engine that prints "ready" and exits 1 before init: correctness FAIL
  # naming the scenario, and the init metric is missing.
  printf '#!/bin/sh\necho "morns-engine: ready"\nexit 1\n' > "$tmp/fake-engine"
  chmod +x "$tmp/fake-engine"
  echo '{"suite_args": ["--spawns", "1", "--scenarios", "bare"], "metrics": {"startup.bare.init.median_ms": {"op": "<=", "limit": 1000}}}' > "$tmp/startup-fail.json"
  out=$(MORNS_BENCH_ENGINE="$tmp/fake-engine" bench startup --target "$tmp/startup-fail.json" --runs 1 2>&1); rc=$?
  [ $rc = 1 ] || err "startup with a failing engine exited $rc, want 1: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness = startup: bare: .*exit.* FAIL$' || err "failing-engine correctness line wrong: $out"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH startup\.bare\.init\.median_ms = missing ' || err "failing engine still reported init: $out"
  # An engine that hangs after "ready": killed at the spawn timeout,
  # correctness FAIL naming the scenario.
  printf '#!/bin/sh\necho "morns-engine: ready"\nexec sleep 600\n' > "$tmp/hang-engine"
  chmod +x "$tmp/hang-engine"
  start=$(date +%s)
  out=$(MORNS_BENCH_ENGINE="$tmp/hang-engine" MORNS_BENCH_SPAWN_TIMEOUT=2 bench startup --target "$tmp/startup-fail.json" --runs 1 2>&1); rc=$?
  [ $rc = 1 ] || err "startup with a hung engine exited $rc, want 1: $out"
  [ $(( $(date +%s) - start )) -lt 30 ] || err "hung engine not killed at the timeout"
  printf '%s\n' "$out" | /usr/bin/grep -Eq '^BENCH correctness = startup: bare: killed after 2 s timeout.* FAIL$' || err "hung-engine correctness line wrong: $out"
  unset MORNS_BENCH_ENGINE
fi

[ $fail = 0 ] && echo "bench: ok"
exit $fail
