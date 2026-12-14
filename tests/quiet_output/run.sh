#!/usr/bin/env bash
# ok/bad only echo, so `test && ok || bad` is a safe if-then-else here.
# shellcheck disable=SC2015
# Self-test for scripts/quiet-run.sh: the quiet-output contract of HARNESS §5.
#  - a passing command prints only its summary line and exits 0;
#  - a failing command exits non-zero and prints the first error (file:line)
#    plus 5 lines of context and one summary line, in <= 10 lines;
#  - the full output always lands in out/logs/<name>.log.
# Also checks `check.sh` reports FAIL and exits non-zero when a step fails.
# Portable: bash 3.2 and 5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
qr="$root/scripts/quiet-run.sh"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/quiet-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
export MORNS_LOG_DIR="$tmp/logs"
fails=0
ok()   { echo "ok   $1"; }
bad()  { echo "FAIL $1"; fails=$((fails + 1)); }

# 1. pass: one summary line, exit 0, full log kept
out=$(bash "$qr" --summary BUILD pass-case -- sh -c 'i=0; while [ $i -lt 50 ]; do echo noise $i; i=$((i+1)); done')
rc=$?
[ $rc -eq 0 ] && ok "pass exits 0" || bad "pass exits 0 (got $rc)"
n=$(printf '%s\n' "$out" | wc -l | tr -d ' ')
[ "$n" -eq 1 ] && ok "pass prints one line" || bad "pass prints one line (got $n: $out)"
case $out in "BUILD: PASS"*) ok "pass summary";; *) bad "pass summary ($out)";; esac
[ "$(wc -l < "$MORNS_LOG_DIR/pass-case.log" | tr -d ' ')" -eq 50 ] && ok "pass log kept" || bad "pass log kept"

# 2. fail with a compiler-style error buried in noise
cat > "$tmp/fail.sh" <<'EOS'
i=0; while [ $i -lt 40 ]; do echo "[$i/90] Building CXX object foo$i.o"; i=$((i+1)); done
echo "engine/foo.cpp:12:5: error: use of undeclared identifier 'x'"
echo "   12 |     x = 1;"
echo "      |     ^"
echo "c1"; echo "c2"; echo "c3"; echo "c4 beyond context"; echo "c5 beyond context"
echo "engine/bar.cpp:3:1: error: second error must not be shown"
exit 3
EOS
out=$(bash "$qr" --summary BUILD fail-case -- sh "$tmp/fail.sh")
rc=$?
[ $rc -ne 0 ] && ok "fail exits non-zero" || bad "fail exits non-zero"
n=$(printf '%s\n' "$out" | wc -l | tr -d ' ')
[ "$n" -le 10 ] && ok "fail prints <= 10 lines ($n)" || bad "fail prints <= 10 lines (got $n)"
printf '%s\n' "$out" | /usr/bin/grep -q '^engine/foo.cpp:12:5: error' && ok "fail shows first file:line" || bad "fail shows first file:line"
printf '%s\n' "$out" | /usr/bin/grep -q 'c4 beyond' && bad "context limited to 5 lines" || ok "context limited to 5 lines"
printf '%s\n' "$out" | /usr/bin/grep -q 'bar.cpp' && bad "only first error shown" || ok "only first error shown"
printf '%s\n' "$out" | tail -1 | /usr/bin/grep -q '^BUILD: FAIL' && ok "fail summary last" || bad "fail summary last"

# 3. Catch2-style failure with absolute path: path is shown relative to the repo
cat > "$tmp/catch.sh" <<EOS
echo "Randomness seeded to: 1"
echo "-------------------------------------------------------------------------------"
echo "$root/tests/x/x.cpp:4"
echo "..............................................................................."
echo ""
echo "$root/tests/x/x.cpp:7: FAILED:"
echo "  REQUIRE( 1 == 2 )"
exit 1
EOS
out=$(bash "$qr" --summary TEST catch-case -- sh "$tmp/catch.sh")
printf '%s\n' "$out" | head -1 | /usr/bin/grep -q '^tests/x/x.cpp:7: FAILED:' && ok "catch2 FAILED line, repo-relative" || bad "catch2 FAILED line ($out)"

# 4. no file:line anywhere: falls back to the tail of the log
out=$(bash "$qr" --summary LINT tail-case -- sh -c 'echo one; echo two; echo the end; exit 1')
printf '%s\n' "$out" | /usr/bin/grep -q 'the end' && ok "fallback shows log tail" || bad "fallback shows log tail"

# 5. check.sh: a failing step makes it print CHECK: FAIL and exit non-zero
out=$(MORNS_CHECK_STEPS="fake_pass fake_fail" MORNS_CHECK_FAKE=1 bash "$root/scripts/check.sh" 2>&1)
rc=$?
[ $rc -ne 0 ] && ok "check fails on failing step" || bad "check fails on failing step"
printf '%s\n' "$out" | tail -1 | /usr/bin/grep -q '^CHECK: FAIL' && ok "check prints CHECK: FAIL" || bad "check prints CHECK: FAIL ($out)"
out=$(MORNS_CHECK_STEPS="fake_pass" MORNS_CHECK_FAKE=1 bash "$root/scripts/check.sh" 2>&1)
printf '%s\n' "$out" | tail -1 | /usr/bin/grep -q '^CHECK: PASS' && ok "check passes when steps pass" || bad "check passes when steps pass ($out)"

# 6. portable mode on any host: SKIP lines and the portable summary
out=$(MORNS_PORTABLE=1 MORNS_CHECK_STEPS="fake_pass build test" MORNS_CHECK_FAKE=1 bash "$root/scripts/check.sh" 2>&1)
printf '%s\n' "$out" | /usr/bin/grep -q '^SKIP build (needs macOS arm64)$' && ok "portable skips build" || bad "portable skips build ($out)"
printf '%s\n' "$out" | /usr/bin/grep -q '^SKIP test (needs macOS arm64)$' && ok "portable skips test" || bad "portable skips test"
printf '%s\n' "$out" | tail -1 | /usr/bin/grep -q '^CHECK: PASS (portable subset)' && ok "portable summary" || bad "portable summary ($out)"

if [ $fails -ne 0 ]; then echo "quiet_output: $fails failed"; exit 1; fi
echo "quiet_output: all passed"
