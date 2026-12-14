#!/usr/bin/env bash
# Checks the agent-context size budgets of HARNESS §3:
#   <dir>/CLAUDE.md            <= 150 lines (root)
#   <dir>/<subdir>/CLAUDE.md   <= 60 lines (per-directory, any depth)
# Usage: check-doc-budgets.sh [dir]   (default: the repo root)
# Skips third_party/, tests/fixtures/, build/, out/ and .git. Prints
# file:line: error for each file over budget, then one summary line.
# Portable: bash 3.2/5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
dir=${1:-$root}
[ -d "$dir" ] || { echo "check-doc-budgets: no such directory: $dir"; exit 2; }
dir=$(cd "$dir" && pwd)
root_budget=150
dir_budget=60

fail=0
checked=0
while IFS= read -r f; do
  rel=${f#"$dir"/}
  if [ "$rel" = CLAUDE.md ]; then budget=$root_budget; else budget=$dir_budget; fi
  n=$(awk 'END { print NR }' "$f")
  checked=$((checked + 1))
  if [ "$n" -gt "$budget" ]; then
    echo "${f#"$root"/}:$((budget + 1)): error: $n lines, budget $budget (HARNESS §3)"
    fail=1
  fi
done < <(find "$dir" \( -name .git -o -path "$dir/third_party" -o -path "$dir/tests/fixtures" \
                       -o -path "$dir/build" -o -path "$dir/out" \) -prune \
              -o -type f -name CLAUDE.md -print | LC_ALL=C sort)

if [ $fail -ne 0 ]; then echo "DOC BUDGETS: FAIL"; exit 1; fi
echo "DOC BUDGETS: PASS ($checked files)"
