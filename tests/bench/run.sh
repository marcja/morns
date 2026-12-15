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
err() { echo "tests/bench/run.sh:1: error: $*"; fail=1; }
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

[ $fail = 0 ] && echo "bench: ok"
exit $fail
