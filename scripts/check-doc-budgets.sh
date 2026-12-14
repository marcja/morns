#!/usr/bin/env bash
# Checks the agent-context size budgets of HARNESS §3:
#   <dir>/CLAUDE.md            <= 150 lines (root)
#   <dir>/<subdir>/CLAUDE.md   <= 60 lines (per-directory, any depth)
# Usage: check-doc-budgets.sh [dir]   (default: the repo root)
# Files come from `git ls-files` (tracked or new, never ignored), so build/,
# out/ and .claude/worktrees/ drop out via .gitignore; outside a git repo it
# falls back to find. third_party/ and tests/fixtures/ are skipped.
# Fixtures are named CLAUDE.fixture.md so Claude Code never loads them as
# context; the check treats that name like CLAUDE.md.
# Exit: 0 all within budget, 1 a file over budget, 2 bad dir or no files.
# Portable: bash 3.2/5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
dir=${1:-$root}
[ -d "$dir" ] || { echo "check-doc-budgets: no such directory: $dir"; exit 2; }
dir=$(cd "$dir" && pwd)
root_budget=150
dir_budget=60

list_files() {
  if git -C "$dir" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git -C "$dir" ls-files --cached --others --exclude-standard -- \
      'CLAUDE.md' '*/CLAUDE.md' 'CLAUDE.fixture.md' '*/CLAUDE.fixture.md'
  else
    (cd "$dir" && /usr/bin/find . -name .git -prune -o -type f \
        \( -name CLAUDE.md -o -name CLAUDE.fixture.md \) -print | sed 's|^\./||')
  fi | /usr/bin/grep -v -e '^third_party/' -e '^tests/fixtures/' | LC_ALL=C sort -u
}

fail=0
checked=0
while IFS= read -r rel; do
  [ -n "$rel" ] || continue
  f="$dir/$rel"
  [ -f "$f" ] || continue   # tracked but deleted in the work tree
  case $rel in CLAUDE.md | CLAUDE.fixture.md) budget=$root_budget ;; *) budget=$dir_budget ;; esac
  n=$(awk 'END { print NR }' "$f")
  checked=$((checked + 1))
  if [ "$n" -gt "$budget" ]; then
    echo "${f#"$root"/}:$((budget + 1)): error: $n lines, budget $budget (HARNESS §3)"
    fail=1
  fi
done < <(list_files)

if [ $checked -eq 0 ]; then echo "DOC BUDGETS: ERROR no CLAUDE.md files under $dir"; exit 2; fi
if [ $fail -ne 0 ]; then echo "DOC BUDGETS: FAIL"; exit 1; fi
echo "DOC BUDGETS: PASS ($checked files)"
