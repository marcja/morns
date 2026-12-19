#!/usr/bin/env bash
# `just check`: format, lint, build and all fast tests, with quiet output.
# Each step logs to out/logs/check-<step>.log; the terminal shows only failing
# steps (first error + context) and one final line:
#   CHECK: PASS in 42s | CHECK: FAIL (step, step) in 42s
# On anything but macOS arm64 (or with MORNS_PORTABLE=1) it runs the portable
# subset: each mac-only step prints "SKIP <step> (needs macOS arm64)" and the
# final line is "CHECK: PASS (portable subset) in Ns".
# Step "deps" only verifies the dependency cache (scripts/deps/) holds the
# current key for every set; it never builds. When a set is missing it prints
# "SKIP <set> deps (dependency cache missing: run just deps)" and fails, unless
# MORNS_ALLOW_MISSING_DEPS=1 (then the dependency-linked tests skip too).
# Configuration errors (deps.sh exit 2) fail regardless.
# MORNS_CHECK_STEPS overrides the step list (used by tests/quiet_output).
# Portable: bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
qr="$root/scripts/quiet-run.sh"

# build runs before shell_tests: tests/*/run.sh never build, and some (engine_boot)
# run binaries from build/.
all_steps="fmt lint_shell lint_python docs gen budgets submodules harness_logs lint_rt lint_paths deps build shell_tests test"
mac_only=" deps build test "
steps=${MORNS_CHECK_STEPS:-$all_steps}

portable=0
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  portable=1
fi

# Files we own (tracked or new, never ignored; submodule contents are not listed).
own_files() { git ls-files --cached --others --exclude-standard -- "$@" | /usr/bin/grep -v '^third_party/'; }

step_fmt()        { bash scripts/fmt.sh --check; }
step_lint_shell() {
  files=$(own_files '*.sh')
  [ -z "$files" ] && return 0
  # shellcheck disable=SC2086
  shellcheck -f gcc -x $files
}
step_lint_python() {
  files=$(own_files '*.py')
  [ -z "$files" ] && return 0
  # shellcheck disable=SC2086
  python3 - $files <<'PY'
import ast, sys
bad = 0
for f in sys.argv[1:]:
    try:
        ast.parse(open(f, encoding="utf-8").read(), f)
    except SyntaxError as e:
        print(f"{e.filename}:{e.lineno}:{e.offset or 0}: error: {e.msg}")
        bad = 1
sys.exit(bad)
PY
}
step_docs()       { bash scripts/check-docs.sh; }
step_gen()        { python3 -B tools/gen/gen.py --check; }
step_budgets()    { bash scripts/check-doc-budgets.sh; }
step_submodules() { bash scripts/check-submodules.sh; }
step_harness_logs() { python3 scripts/harness_log.py ledger --validate && python3 scripts/harness_log.py friction --validate; }
step_lint_rt()    { python3 scripts/lint-rt.py; }
step_lint_paths() { bash scripts/lint-paths.sh; }
step_shell_tests() {
  rc=0
  for t in tests/*/run.sh scripts/test-*.sh; do
    [ -f "$t" ] || continue
    case $t in tests/_*) continue ;; esac
    echo "== $t"
    bash "$t" || { echo "$t: FAILED"; rc=1; }
  done
  return $rc
}
step_build() { just build; }
# C++ tests only: tests/*/run.sh already ran in shell_tests (which also runs
# in the portable subset), so `just check` runs each test once.
step_test()  { ctest --test-dir build -LE '^_' --output-on-failure --no-tests=ignore; }
if [ "${MORNS_CHECK_FAKE:-0}" = 1 ]; then
  step_fake_pass() { echo "fine"; }
  step_fake_fail() { echo "tests/fake/fake.cpp:3: FAILED:"; echo "  REQUIRE( false )"; return 1; }
fi

# Internal: run one step's function (quiet-run.sh needs a command, not a function).
if [ "${1:-}" = "--step" ]; then
  "step_$2"
  exit $?
fi

start=$(date +%s)
failed=""
for s in $steps; do
  if [ $portable = 1 ] && case "$mac_only" in *" $s "*) true ;; *) false ;; esac; then
    echo "SKIP $s (needs macOS arm64)"
    continue
  fi
  if [ "$s" = deps ]; then
    # Shown on the terminal (not just logged), so a missing cache is never silent.
    # MORNS_ALLOW_MISSING_DEPS masks only a missing cache (exit 1), never a
    # configuration error (exit 2: unknown set, missing script, bad pin...).
    missing=$(bash scripts/deps/deps.sh --check 2>&1); drc=$?
    if [ $drc -ne 0 ]; then
      printf '%s\n' "$missing" | sed -n 's/^DEPS \([^:]*\): MISSING.*/SKIP \1 deps (dependency cache missing: run just deps)/p'
      printf '%s\n' "$missing" | /usr/bin/grep -v '^DEPS ' || true
      if [ $drc -ne 1 ]; then
        echo "FAIL deps (scripts/deps/deps.sh --check exited $drc)"
        failed="$failed deps"
      elif [ "${MORNS_ALLOW_MISSING_DEPS:-0}" != 1 ]; then
        echo "FAIL deps (run just deps, or set MORNS_ALLOW_MISSING_DEPS=1)"
        failed="$failed deps"
      fi
    fi
    continue
  fi
  if [ "$s" = test ] && case "$failed " in *" build "*) true ;; *) false ;; esac; then
    echo "SKIP test (build failed)"
    continue
  fi
  if ! bash "$qr" "check-$s" -- bash "$0" --step "$s"; then
    echo "FAIL $s (log: ${MORNS_LOG_DIR:-out/logs}/check-$s.log)"
    failed="$failed $s"
  fi
  # Evidence that a test ran rather than skipped ("<test>: RAN ..." lines,
  # e.g. awake_headless under CI), shown on the terminal, not just logged.
  if [ "$s" = shell_tests ]; then
    /usr/bin/grep -h '^[a-z0-9_]*: RAN ' "${MORNS_LOG_DIR:-out/logs}/check-$s.log" 2>/dev/null || true
  fi
done
secs=$(( $(date +%s) - start ))

scope=""
[ $portable = 1 ] && scope=" (portable subset)"
if [ -n "$failed" ]; then
  list=${failed# }
  echo "CHECK: FAIL$scope (${list// /, }) in ${secs}s"
  exit 1
fi
echo "CHECK: PASS$scope in ${secs}s"
