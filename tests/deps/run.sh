#!/usr/bin/env bash
# `just test deps`: the dependency cache (ticket #6).
#  1. test-cache.sh: key, hit/miss, patches and lock self-test (fake set; any OS).
#  2. On macOS arm64: builds tests/deps/link/ (through cmake/deps.cmake) against
#     the cached `base` set, runs it, and fails if `otool -L` shows anything
#     outside /usr/lib and /System (e.g. /opt/homebrew).
#     With the cache missing it prints "SKIP deps_link (dependency cache
#     missing: run just deps)" and fails, unless MORNS_ALLOW_MISSING_DEPS=1.
#  3. On macOS arm64, the `supercollider` set: `otool -L` of libscsynth,
#     sclang, scsynth and the UGen plugins shows only system libraries (and
#     @rpath/libscsynth), then sclang renders a SynthDef through scsynth in
#     non-realtime mode (sc/smoke.scd). Missing: SKIP deps_sc, same rule.
#  4. On macOS arm64, the `cairo` set: builds tests/deps/cairo/ (cairo with
#     FreeType, pixman, libpng), which draws text in a FreeType face into a
#     128x64 image surface and writes a PNG; fails if `otool -L` shows
#     anything outside /usr/lib and /System. Missing: SKIP deps_cairo.
# Never builds dependencies. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)

bash "$here/test-cache.sh" || exit 1

if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP deps_link deps_sc deps_cairo (needs macOS arm64)"; exit 0
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/deps-link.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT

cached() { # set: 0 cached, 1 missing; exits on a configuration error
  bash "$root/scripts/deps/deps.sh" --check "$1" >/dev/null; local r=$?
  [ $r -le 1 ] || { echo "tests/deps/run.sh:1: error: deps.sh --check $1 exited $r"; exit 1; }
  return $r
}
missing() { # test-name: SKIP, and fail unless missing deps are allowed
  echo "SKIP $1 (dependency cache missing: run just deps)"
  [ "${MORNS_ALLOW_MISSING_DEPS:-0}" = 1 ] && return 0
  echo "tests/deps/run.sh:1: error: dependency cache missing (run just deps, or set MORNS_ALLOW_MISSING_DEPS=1)"; return 1
}
system_only() { # label files...: fail if otool -L shows a non-system library
  local label=$1 bad; shift
  echo "otool -L $label:"
  otool -L "$@" > "$tmp/otool.txt" || return 1
  sed 's/ (compatibility.*//' "$tmp/otool.txt"
  bad=$(awk '/^[[:space:]]/ {print $1}' "$tmp/otool.txt" | /usr/bin/grep -vE '^(/usr/lib/|/System/Library/|@rpath/libscsynth\.1\.dylib$)')
  if [ -n "$bad" ]; then
    echo "tests/deps/run.sh:1: error: $label links outside the system:"; echo "$bad"; return 1
  fi
}

test_link() { # 2. the `base` set through cmake/deps.cmake
  cmake -S "$here/link" -B "$tmp/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$(xcrun -f clang)" || return 1
  cmake --build "$tmp/build" || return 1
  "$tmp/build/deps_link" "$tmp/t.wav" || { echo "tests/deps/link/deps_link.c:1: error: deps_link failed"; return 1; }
  system_only deps_link "$tmp/build/deps_link" || return 1
  echo "deps_link: PASS (static lua, liblo, libsndfile; system libraries only)"
}

test_sc() { # 3. the `supercollider` set: link check, then sclang -> scsynth NRT
  local sc res pid i out exports
  sc=$(bash "$root/scripts/deps/deps.sh" --prefix supercollider)
  res="$sc/share/SuperCollider/Resources"
  exports=$(nm -gU "$sc/lib/libscsynth.dylib" | awk '{print $3}' | /usr/bin/grep -vE '^_(World_|SetPrintFunc$|scprintf$)')
  [ -z "$exports" ] || { echo "$exports" | head -n 5; echo "tests/deps/run.sh:1: error: libscsynth exports more than SC's C API (above)"; return 1; }
  system_only "libscsynth sclang scsynth" "$sc"/lib/libscsynth.dylib "$sc/bin/sclang" "$sc/bin/scsynth" || return 1
  system_only "$(find "$res/plugins" -name '*.scx' | wc -l | tr -d ' ') UGen plugins (quiet)" "$res"/plugins/*.scx >/dev/null \
    || { echo "tests/deps/run.sh:1: error: a UGen plugin links outside the system"; return 1; }
  "$sc/bin/scsynth" -v || { echo "tests/deps/run.sh:1: error: scsynth -v failed"; return 1; }
  # Only the cached class library; keep sclang's user dirs (HOME, and on
  # macOS XDG_DATA_HOME before HOME) out of the real home. The XDG dirs of
  # the calling environment point at a sentinel that must stay empty.
  printf 'includePaths:\n  - %s\nexcludeDefaultPaths: true\n' "$res/SCClassLibrary" > "$tmp/sclang.yaml"
  mkdir -p "$tmp/home" "$tmp/sentinel"
  out="$tmp/smoke.wav"
  (cd "$tmp" && export XDG_DATA_HOME="$tmp/sentinel/data" XDG_CONFIG_HOME="$tmp/sentinel/config" \
      XDG_STATE_HOME="$tmp/sentinel/state" XDG_CACHE_HOME="$tmp/sentinel/cache" &&
    HOME="$tmp/home" XDG_DATA_HOME="$tmp/home/.local/share" XDG_CONFIG_HOME="$tmp/home/.config" \
    XDG_STATE_HOME="$tmp/home/.local/state" XDG_CACHE_HOME="$tmp/home/.cache" SC_SMOKE_OUT="$out" \
    exec "$sc/bin/sclang" -D -l "$tmp/sclang.yaml" "$here/sc/smoke.scd") > "$tmp/sclang.log" 2>&1 &
  pid=$!
  i=0
  while kill -0 $pid 2>/dev/null && [ $i -lt 120 ]; do sleep 1; i=$((i + 1)); done
  if kill -0 $pid 2>/dev/null; then
    # sclang's children (the NRT scsynth) first, then sclang; KILL after a grace.
    pkill -TERM -P $pid 2>/dev/null; kill -TERM $pid 2>/dev/null; sleep 2
    pkill -KILL -P $pid 2>/dev/null; kill -KILL $pid 2>/dev/null
    tail -n 20 "$tmp/sclang.log"; echo "tests/deps/sc/smoke.scd:1: error: sclang timed out (120s)"; return 1
  fi
  wait $pid; local r=$?
  /usr/bin/grep -E '^(sclang |SC_SMOKE|compiled|ERROR)' "$tmp/sclang.log"
  if [ $r -ne 0 ] || ! /usr/bin/grep -q '^SC_SMOKE: PASS' "$tmp/sclang.log"; then
    tail -n 20 "$tmp/sclang.log"; echo "tests/deps/sc/smoke.scd:1: error: smoke failed (sclang exit $r)"; return 1
  fi
  if [ -n "$(find "$tmp/sentinel" -mindepth 1 | head -n 5)" ]; then
    find "$tmp/sentinel" -mindepth 1 | head -n 5
    echo "tests/deps/run.sh:1: error: sclang wrote outside its test home (above)"; return 1
  fi
  echo "deps_sc: PASS (libscsynth, sclang, scsynth, plugins: system libraries only; NRT render)"
}

test_cairo() { # 4. the `cairo` set: FreeType text into a 128x64 PNG
  local font="$root/third_party/norns/resources/Roboto-Regular.ttf"
  [ -f "$font" ] || { echo "tests/deps/run.sh:1: error: $font missing (run just worktree-init)"; return 1; }
  cmake -S "$here/cairo" -B "$tmp/cairo" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$(xcrun -f clang)" || return 1
  cmake --build "$tmp/cairo" || return 1
  "$tmp/cairo/deps_cairo" "$font" "$tmp/cairo.png" || { echo "tests/deps/cairo/deps_cairo.c:1: error: deps_cairo failed"; return 1; }
  file "$tmp/cairo.png" | /usr/bin/grep -q 'PNG image data, 128 x 64' \
    || { file "$tmp/cairo.png"; echo "tests/deps/run.sh:1: error: deps_cairo did not write a 128x64 PNG"; return 1; }
  system_only deps_cairo "$tmp/cairo/deps_cairo" || return 1
  echo "deps_cairo: PASS (static cairo, freetype, pixman, libpng; 128x64 PNG; system libraries only)"
}

rc=0
if cached base; then test_link || rc=1; else missing deps_link || rc=1; fi
if cached supercollider; then test_sc || rc=1; else missing deps_sc || rc=1; fi
if cached cairo; then test_cairo || rc=1; else missing deps_cairo || rc=1; fi
exit $rc
