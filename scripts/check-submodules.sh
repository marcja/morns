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
  elif [ -f "$pins" ] && grep -F "$p" "$pins" | grep -qF "$sha"; then
    # a recorded SHA pin must carry a reason (a non-empty last column)
    row=$(grep -F "$p" "$pins" | grep -F "$sha" | head -n 1)
    reason=$(printf '%s\n' "$row" | awk -F'|' '{ r=$(NF-1); gsub(/^[ \t]+|[ \t]+$/, "", r); print r }')
    [ -n "$reason" ] || err "$p: SHA $sha listed in $pins without a reason"
  else
    err "$p: HEAD $sha is not an exact tag and not listed in $pins"
  fi
done

# 4. scaffold directories (ticket #3)
for d in third_party \
         engine/platform engine/matron engine/crone engine/sc_host \
         engine/bridge engine/devices engine/rt \
         overlay/lua shims plugin hub tools/compat-harness tests patches bench; do
  [ -d "$d" ] || err "missing directory: $d"
done
[ -f "$pins" ] || err "missing file: $pins"

if [ "$fail" -ne 0 ]; then
  echo "SUBMODULES: FAIL"
  exit 1
fi
echo "SUBMODULES: PASS"
