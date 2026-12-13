#!/usr/bin/env bash
# Checks that third-party submodules are initialized and pinned (ticket #3, reused by #21).
#  - every submodule is initialized and at its recorded commit
#    (`git submodule status --recursive` has no line starting with + - U);
#  - every top-level submodule HEAD is an exact tag, or its SHA is listed in
#    third_party/PINS.md with a reason;
#  - the scaffold directories from DESIGN §6 exist.
# Checks whatever submodules exist; there is no hard-coded list.
# Portable: macOS bash 3.2 and Linux bash 5, no GNU-only flags.
set -u

# pin_ok PINS_FILE PATH SHA: succeed if PINS_FILE has a Markdown table row
#   | PATH | ...SHA... | ... | reason |
# whose first cell is exactly PATH (backticks optional), whose second cell
# contains SHA, with at least 4 cells and a non-empty last (reason) cell.
pin_ok() {
  awk -F'|' -v path="$2" -v sha="$3" '
    function trim(x) { gsub(/^[ \t]+|[ \t]+$/, "", x); return x }
    {
      line = trim($0)
      if (substr(line, 1, 1) != "|") next
      n = split(line, c, "|")
      # c[1] is empty (leading pipe); drop an empty trailing cell from a closing pipe
      last = n; if (trim(c[last]) == "") last--
      if (last - 1 < 4) next
      p = trim(c[2]); gsub(/`/, "", p)
      if (p != path) next
      if (index(c[3], sha) == 0) next
      if (trim(c[last]) == "") next
      found = 1
    }
    END { exit found ? 0 : 1 }
  ' "$1"
}

# Sourced for tests: define functions only.
[ "${CHECK_SUBMODULES_LIB:-0}" = 1 ] && return 0

cd "$(dirname "$0")/.." || exit 2

fail=0
err() { echo "check-submodules: $*" >&2; fail=1; }

pins=third_party/PINS.md

# 1. top-level submodules must exist
paths=$(git config --file .gitmodules --get-regexp '^submodule\..*\.path$' 2>/dev/null \
          | awk '{print $2}')
if [ -z "$paths" ]; then
  err "no submodules registered in .gitmodules"
fi

# 2. recursive status: no uninitialized (-), out-of-date (+) or conflicted (U) entries
status=$(git submodule status --recursive 2>&1) || err "git submodule status failed: $status"
bad=$(printf '%s\n' "$status" | grep -E '^[-+U]' || true)
if [ -n "$bad" ]; then
  while IFS= read -r line; do
    err "submodule not clean: $line"
  done <<EOF
$bad
EOF
fi

# 3. each top-level submodule HEAD is an exact tag or a recorded pin
for p in $paths; do
  if [ ! -e "$p/.git" ]; then
    err "$p: not initialized"
    continue
  fi
  sha=$(git -C "$p" rev-parse HEAD 2>/dev/null) || { err "$p: cannot read HEAD"; continue; }
  if tag=$(git -C "$p" describe --tags --exact-match HEAD 2>/dev/null); then
    :
  elif [ -f "$pins" ] && pin_ok "$pins" "$p" "$sha"; then
    :
  else
    err "$p: HEAD $sha is not an exact tag and not listed in $pins (table row: path | SHA | ... | reason)"
  fi
done

# 4. scaffold directories (ticket #3)
for d in third_party \
         engine/platform engine/matron engine/crone engine/sc_host \
         engine/bridge engine/devices engine/rt \
         overlay/lua shims plugin hub tools/compat-harness tests patches bench \
         third_party/norns/third-party/link; do
  [ -d "$d" ] || err "missing directory: $d"
done
[ -f "$pins" ] || err "missing file: $pins"

if [ "$fail" -ne 0 ]; then
  echo "SUBMODULES: FAIL"
  exit 1
fi
echo "SUBMODULES: PASS"
