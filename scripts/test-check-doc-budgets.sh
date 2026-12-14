#!/usr/bin/env bash
# Self-test for scripts/check-doc-budgets.sh:
#  - the repo passes;
#  - tests/fixtures/over-budget (root 151 lines, engine/ 61 lines) fails and
#    names both files;
#  - git-ignored trees (e.g. .claude/worktrees/) are not checked;
#  - outside git, the find fallback still checks;
#  - a directory with no CLAUDE.md files is an error (exit 2), not a pass.
# Portable bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
check="$root/scripts/check-doc-budgets.sh"
fix="$root/tests/fixtures/over-budget"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/budgets-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fails=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
lines() { i=0; while [ $i -lt "$1" ]; do echo "line $i"; i=$((i + 1)); done; }

if bash "$check" >/dev/null; then ok repo-within-budget; else bad repo-within-budget; fi

if out=$(bash "$check" "$fix"); then bad fixture-fails; else ok fixture-fails; fi
case $out in *"over-budget/CLAUDE.fixture.md:151: error"*) ok root-named ;; *) bad root-named ;; esac
case $out in *"over-budget/engine/CLAUDE.fixture.md:61: error"*) ok subdir-named ;; *) bad subdir-named ;; esac

# A git repo whose ignored worktree holds a 108-line root CLAUDE.md.
r="$tmp/repo"
mkdir -p "$r/.claude/worktrees/x" "$r/engine"
git -C "$r" init -q
echo ".claude/worktrees/" > "$r/.gitignore"
lines 100 > "$r/CLAUDE.md"
lines 40 > "$r/engine/CLAUDE.md"
lines 108 > "$r/.claude/worktrees/x/CLAUDE.md"
if bash "$check" "$r" >/dev/null; then ok ignored-worktree-skipped; else bad ignored-worktree-skipped; fi

# Outside git: the find fallback sees an over-budget file.
n="$tmp/nogit"
mkdir -p "$n/hub"
lines 61 > "$n/hub/CLAUDE.md"
bash "$check" "$n" >/dev/null
if [ $? -eq 1 ]; then ok find-fallback-fails; else bad find-fallback-fails; fi

mkdir -p "$tmp/empty"
bash "$check" "$tmp/empty" >/dev/null
if [ $? -eq 2 ]; then ok no-files-is-error; else bad no-files-is-error; fi

[ $fails -eq 0 ] || exit 1
