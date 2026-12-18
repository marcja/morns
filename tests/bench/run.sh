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
import json, sys
b = json.load(open(sys.argv[1]))
m = b["metrics"]
assert m["selftest.alpha.value"] == 10 and m["selftest.beta.value"] == 20, m
assert m["other.suite.metric"] == 7, m
for k in ("machine_id", "chip", "cores", "os", "loadavg", "date", "git", "dirty"):
    assert k in b, k
assert isinstance(b["cores"], int) and b["cores"] > 0, b["cores"]
assert isinstance(b["dirty"], bool), b["dirty"]
assert b["provisional"] == (b["loadavg"][0] >= 1.0), b
assert len(b["loadavg"]) == 3, b["loadavg"]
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

[ $fail = 0 ] && echo "bench: ok"
exit $fail
