#!/usr/bin/env bash
# Path lint (ADR 0023 / 0013): the literal norns home path may appear only in
# the path translator (engine/platform/path_translate.*), its tests
# (tests/path_translate*/), tests/lints/fixtures/ (contain it on purpose),
# tools/reference-norns/ (deliberate deviation: the reference image runs real
# norns paths) and the exact prose files listed in the case below. Everything
# else, including other *.md, must call the translator.
# Usage: lint-paths.sh [dir]   (default: the repo root; the dir is the repo root
#   for the exemption globs, so fixtures can be scanned in isolation)
# Files come from `git ls-files` (tracked or new, never ignored), or find
# outside a git repo. third_party/ is skipped.
# Exit: 0 clean, 1 literal found, 2 bad dir.
# Portable: bash 3.2/5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
dir=${1:-$root}
[ -d "$dir" ] || { echo "lint-paths: no such directory: $dir"; exit 2; }
dir=$(cd "$dir" && pwd)
lit="/home/""we"  # two parts, so this file does not contain the literal

list_files() {
  if [ -z "${LINT_PATHS_NOGIT:-}" ] && git -C "$dir" rev-parse --show-toplevel >/dev/null 2>&1 \
    && [ "$(git -C "$dir" rev-parse --show-toplevel)" = "$dir" ]; then
    git -C "$dir" ls-files --cached --others --exclude-standard
  else
    (cd "$dir" && /usr/bin/find . -name .git -prune -o -type f -print | sed 's|^\./||')
  fi | /usr/bin/grep -v '^third_party/' | LC_ALL=C sort -u
}

fail=0
checked=0
while IFS= read -r rel; do
  [ -f "$dir/$rel" ] || continue
  case $rel in
    engine/platform/path_translate* | tests/path_translate*/* | tests/lints/fixtures/* \
      | tools/reference-norns/* \
      | docs/DESIGN.md | docs/HARNESS.md | docs/decisions/* | tools/survey/README.md) continue ;;
  esac
  checked=$((checked + 1))
  out=$(/usr/bin/grep -nI -F -- "$lit" "$dir/$rel" 2>/dev/null) || continue
  while IFS= read -r l; do
    echo "$rel:${l%%:*}: error: literal norns home path; call the path translator (ADR 0023)"
  done <<EOF2
$out
EOF2
  fail=1
done < <(list_files)

if [ $fail -ne 0 ]; then echo "LINT PATHS: FAIL"; exit 1; fi
echo "LINT PATHS: PASS ($checked files)"
