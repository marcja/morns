#!/usr/bin/env bash
# Self-test for scripts/check-doc-budgets.sh: the repo passes, the
# tests/fixtures/over-budget tree (root 151 lines, engine/ 61 lines) fails
# and names both files. Portable bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
check="$root/scripts/check-doc-budgets.sh"
fails=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }

if bash "$check" >/dev/null; then ok repo-within-budget; else bad repo-within-budget; fi
if out=$(bash "$check" "$root/tests/fixtures/over-budget"); then bad fixture-fails; else ok fixture-fails; fi
case $out in *"over-budget/CLAUDE.md:151: error"*) ok root-named ;; *) bad root-named ;; esac
case $out in *"over-budget/engine/CLAUDE.md:61: error"*) ok subdir-named ;; *) bad subdir-named ;; esac

[ $fails -eq 0 ] || exit 1
