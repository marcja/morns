#!/usr/bin/env bash
# `just test deps`: the dependency cache (ticket #6).
#  1. test-cache.sh: key, hit/miss, patches and lock self-test (fake set; any OS).
#  2. On macOS arm64: builds tests/deps/link/ (through cmake/deps.cmake) against
#     the cached `base` set, runs it, and fails if `otool -L` shows anything
#     outside /usr/lib and /System (e.g. /opt/homebrew).
#     With the cache missing it prints "SKIP deps_link (dependency cache
#     missing: run just deps)" and fails, unless MORNS_ALLOW_MISSING_DEPS=1.
# Never builds dependencies. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)

bash "$here/test-cache.sh" || exit 1

if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP deps_link (needs macOS arm64)"; exit 0
fi
bash "$root/scripts/deps/deps.sh" --check base >/dev/null; drc=$?
[ $drc -le 1 ] || { echo "tests/deps/run.sh:1: error: deps.sh --check base exited $drc"; exit 1; }
if [ $drc -eq 1 ]; then
  echo "SKIP deps_link (dependency cache missing: run just deps)"
  [ "${MORNS_ALLOW_MISSING_DEPS:-0}" = 1 ] && exit 0
  echo "tests/deps/run.sh:1: error: dependency cache missing (run just deps, or set MORNS_ALLOW_MISSING_DEPS=1)"; exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/deps-link.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
cmake -S "$here/link" -B "$tmp/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$(xcrun -f clang)" || exit 1
cmake --build "$tmp/build" || exit 1
exe="$tmp/build/deps_link"
"$exe" "$tmp/t.wav" || { echo "tests/deps/link/deps_link.c:1: error: deps_link failed"; exit 1; }

echo "otool -L deps_link:"
otool -L "$exe" | tail -n +2 | tee "$tmp/otool.txt"
bad=$(awk '{print $1}' "$tmp/otool.txt" | /usr/bin/grep -vE '^(/usr/lib/|/System/Library/)')
if [ -n "$bad" ]; then
  echo "tests/deps/run.sh:1: error: deps_link links outside the system:"; echo "$bad"; exit 1
fi
if /usr/bin/grep -q /opt/homebrew "$tmp/otool.txt"; then
  echo "tests/deps/run.sh:1: error: deps_link links /opt/homebrew"; exit 1
fi
echo "deps_link: PASS (static lua, liblo, libsndfile; system libraries only)"
