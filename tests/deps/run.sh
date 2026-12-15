#!/usr/bin/env bash
# `just test deps`: the dependency cache (ticket #6).
#  1. test-cache.sh: key, hit/miss, patches and lock self-test (fake set; any OS).
#  2. On macOS arm64: builds tests/deps/link/ (through cmake/deps.cmake) against
#     the cached `base` set, runs it (Lua, OSC, WAV, and libsndfile reading the
#     link/fixtures/tone.flac and tone.ogg fixtures and round-tripping Opus
#     and MP3), and fails if `otool -L` shows anything
#     outside /usr/lib and /System (e.g. /opt/homebrew).
#     With the cache missing it prints "SKIP deps_link (dependency cache
#     missing: run just deps)" and fails, unless MORNS_ALLOW_MISSING_DEPS=1.
#  3. On macOS arm64, the `supercollider` set: `otool -L` of libscsynth,
#     sclang, scsynth and the UGen plugins shows only system libraries (and
#     @rpath/libscsynth), then sclang renders a SynthDef through scsynth in
#     non-realtime mode (sc/smoke.scd). Missing: SKIP deps_sc, same rule.
#     Then the morns driver (SC_AUDIO_API_MORNS, ticket #67): libscsynth
#     exports _World_RunBlock and imports no CoreAudio device or host-time
#     call; tests/deps/sc_driver/ (built through cmake/deps.cmake) creates a
#     World at 48000/64 without an audio device, runs 100 silent blocks and
#     checks that timestamped bundles follow the caller's sample counter,
#     anchored to wall clock. Missing: SKIP deps_sc_driver, same rule.
#  4. On macOS arm64, the `ugens` set (sc3-plugins, mi-UGens): `otool -L` of
#     every Extensions .scx shows only system libraries, then sclang (class
#     library + Extensions) renders Decimator, MoogLadder, DFM1, Greyhole,
#     MiRings and MiClouds through scsynth -U in NRT mode and fails if any
#     channel is silent (sc/ugens.scd). Missing: SKIP deps_ugens, same rule.
#  5. On macOS arm64, the `cairo` set: builds tests/deps/cairo/ (cairo with
#     FreeType, pixman, libpng), which draws text in a FreeType face into a
#     128x64 image surface and writes a PNG; fails if `otool -L` shows
#     anything outside /usr/lib and /System. Missing: SKIP deps_cairo.
# Never builds dependencies. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)

bash "$here/test-cache.sh" || exit 1

if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP deps_link deps_sc deps_sc_driver deps_ugens deps_cairo (needs macOS arm64)"; exit 0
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
  local link_build
  link_build="$root/build/tests/deps/link"   # kept, so the binary can be inspected (otool -L)
  cmake -S "$here/link" -B "$link_build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$(xcrun -f clang)" || return 1
  cmake --build "$link_build" || return 1
  "$link_build/deps_link" "$tmp/t.wav" "$here/link/fixtures" || { echo "tests/deps/link/deps_link.c:1: error: deps_link failed"; return 1; }
  system_only deps_link "$link_build/deps_link" || return 1
  # No archive may embed the per-build tmp path (<key>.tmp.<pid>): the prefix map must reach every dep.
  local base_prefix leaks
  base_prefix=$(bash "$root/scripts/deps/deps.sh" --prefix base)
  leaks=$(for a in "$base_prefix"/lib/*.a; do strings -a "$a" | /usr/bin/grep -E '\.tmp\.[0-9]+' | sed "s|^|${a##*/}: |" | head -n 3; done)
  [ -z "$leaks" ] || { echo "$leaks"; echo "tests/deps/run.sh:1: error: a base archive embeds a .tmp.<pid> build path (above)"; return 1; }
  echo "deps_link: PASS (static lua, liblo, libsndfile with FLAC, Ogg/Vorbis, Opus, MPEG; system libraries only; no build paths in archives)"
}

# sclang_run sc-prefix yaml name tag [VAR=value...]: run tests/deps/sc/<name>.scd
# with only the class library in <yaml>, in a test HOME; pass if it prints
# "<tag>: PASS" and exits 0. sclang's user dirs (HOME, and on macOS
# XDG_DATA_HOME before HOME) stay out of the real home: the XDG dirs of the
# calling environment point at a sentinel that must stay empty.
# sclang runs under a pty (script(1)) so its output is line-buffered: a compile
# error reaches the log at once and the wait stops early, not after 120s.
sclang_run() {
  local sc=$1 yaml=$2 name=$3 tag=$4 pid kids k i r err log="$tmp/$3.log"; shift 4
  rm -rf "${tmp:?}/home" "${tmp:?}/sentinel"; mkdir -p "$tmp/home" "$tmp/sentinel"
  (cd "$tmp" && export XDG_DATA_HOME="$tmp/sentinel/data" XDG_CONFIG_HOME="$tmp/sentinel/config" \
      XDG_STATE_HOME="$tmp/sentinel/state" XDG_CACHE_HOME="$tmp/sentinel/cache" &&
    exec env HOME="$tmp/home" XDG_DATA_HOME="$tmp/home/.local/share" XDG_CONFIG_HOME="$tmp/home/.config" \
    XDG_STATE_HOME="$tmp/home/.local/state" XDG_CACHE_HOME="$tmp/home/.cache" SC_SMOKE_OUT="$tmp/$name.wav" \
    "$@" /usr/bin/script -q /dev/null "$sc/bin/sclang" -D -l "$yaml" "$here/sc/$name.scd") \
    < /dev/null > "$log.pty" 2>&1 &
  pid=$!
  i=0
  # Stop early on a class-library or script compile error: sclang would
  # otherwise sit in its interpreter until the timeout.
  err=""
  while kill -0 $pid 2>/dev/null && [ $i -lt 120 ]; do
    err=$(tr -d '\r' < "$log.pty" | /usr/bin/grep -m 1 -E '^ERROR: (Class not defined|Parse error|syntax error)')
    [ -n "$err" ] && break
    sleep 1; i=$((i + 1))
  done
  if kill -0 $pid 2>/dev/null; then
    # Innermost first: the NRT scsynth, then sclang (script exits with it);
    # KILL after a grace.
    kids=$(pgrep -P $pid)
    for k in $kids; do pkill -TERM -P "$k" 2>/dev/null; kill -TERM "$k" 2>/dev/null; done; sleep 2
    for k in $kids; do pkill -KILL -P "$k" 2>/dev/null; kill -KILL "$k" 2>/dev/null; done
    kill -0 $pid 2>/dev/null && kill -KILL $pid 2>/dev/null
    wait $pid 2>/dev/null
    tr -d '\r' < "$log.pty" > "$log"
    if [ -n "$err" ]; then
      echo "$err"; echo "tests/deps/sc/$name.scd:1: error: sclang compile error (above)"; return 1
    fi
    tail -n 20 "$log"; echo "tests/deps/sc/$name.scd:1: error: sclang timed out (120s)"; return 1
  fi
  wait $pid; r=$?
  tr -d '\r' < "$log.pty" > "$log"
  /usr/bin/grep -E "^(sclang |$tag|compiled|ERROR)" "$log"
  if [ $r -ne 0 ] || ! /usr/bin/grep -q "^$tag: PASS" "$log"; then
    tail -n 20 "$log"; echo "tests/deps/sc/$name.scd:1: error: $name failed (sclang exit $r)"; return 1
  fi
  if [ -n "$(/usr/bin/find "$tmp/sentinel" -mindepth 1 | head -n 5)" ]; then
    /usr/bin/find "$tmp/sentinel" -mindepth 1 | head -n 5
    echo "tests/deps/run.sh:1: error: sclang wrote outside its test home (above)"; return 1
  fi
}

test_sc() { # 3. the `supercollider` set: link check, then sclang -> scsynth NRT
  local sc res exports
  sc=$(bash "$root/scripts/deps/deps.sh" --prefix supercollider)
  res="$sc/share/SuperCollider/Resources"
  exports=$(nm -gU "$sc/lib/libscsynth.dylib" | awk '{print $3}' | /usr/bin/grep -vE '^_(World_|SetPrintFunc$|scprintf$)')
  [ -z "$exports" ] || { echo "$exports" | head -n 5; echo "tests/deps/run.sh:1: error: libscsynth exports more than SC's C API (above)"; return 1; }
  system_only "libscsynth sclang scsynth" "$sc"/lib/libscsynth.dylib "$sc/bin/sclang" "$sc/bin/scsynth" || return 1
  system_only "$(find "$res/plugins" -name '*.scx' | wc -l | tr -d ' ') UGen plugins (quiet)" "$res"/plugins/*.scx >/dev/null \
    || { echo "tests/deps/run.sh:1: error: a UGen plugin links outside the system"; return 1; }
  "$sc/bin/scsynth" -v || { echo "tests/deps/run.sh:1: error: scsynth -v failed"; return 1; }
  printf 'includePaths:\n  - %s\nexcludeDefaultPaths: true\n' "$res/SCClassLibrary" > "$tmp/sclang.yaml"
  sclang_run "$sc" "$tmp/sclang.yaml" smoke SC_SMOKE || return 1
  echo "deps_sc: PASS (libscsynth, sclang, scsynth, plugins: system libraries only; NRT render)"
}

test_sc_driver() { # 3b. the morns driver: exports, no CoreAudio, a World run block by block
  local sc build bad
  sc=$(bash "$root/scripts/deps/deps.sh" --prefix supercollider)
  nm -gU "$sc/lib/libscsynth.dylib" | /usr/bin/grep -qE ' _World_RunBlock$' \
    || { echo "tests/deps/run.sh:1: error: libscsynth does not export _World_RunBlock (built without SC_AUDIO_API_MORNS?)"; return 1; }
  bad=$(nm -u "$sc/lib/libscsynth.dylib" | /usr/bin/grep -E '^_Audio(Device|Object|Hardware|GetCurrentHostTime|ConvertHostTime)')
  [ -z "$bad" ] || { echo "$bad" | head -n 5; echo "tests/deps/run.sh:1: error: libscsynth still calls CoreAudio devices or host time (above)"; return 1; }
  build="$root/build/tests/deps/sc_driver"   # kept, so the binary can be inspected
  cmake -S "$here/sc_driver" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="$(xcrun -f clang++)" || return 1
  cmake --build "$build" || return 1
  "$build/deps_sc_driver" "$sc/share/SuperCollider/Resources/plugins" \
    || { echo "tests/deps/sc_driver/sc_driver.cpp:1: error: deps_sc_driver failed"; return 1; }
  echo "deps_sc_driver: PASS (World_RunBlock exported; World at 48000/64 with no audio device; silent blocks; bundles on the sample counter)"
}

test_ugens() { # 4. the `ugens` set: link check, then extension UGens in an NRT render
  local sc res ext n f c=0
  sc=$(bash "$root/scripts/deps/deps.sh" --prefix supercollider)
  res="$sc/share/SuperCollider/Resources"
  ext="$(bash "$root/scripts/deps/deps.sh" --prefix ugens)/share/SuperCollider/Extensions"
  n=$(/usr/bin/find "$ext" -name '*.scx' | wc -l | tr -d ' ')
  [ "$n" -gt 0 ] || { echo "tests/deps/run.sh:1: error: no .scx under $ext"; return 1; }
  # sc3-plugins: SC3plugins/[<group>/]*.scx; mi-UGens: mi-UGens/*.scx.
  for f in "$ext"/SC3plugins/*.scx "$ext"/SC3plugins/*/*.scx "$ext"/mi-UGens/*.scx; do [ -f "$f" ] && c=$((c + 1)); done
  [ "$c" = "$n" ] \
    || { echo "tests/deps/run.sh:1: error: a .scx outside SC3plugins/[<group>/] or mi-UGens/"; return 1; }
  system_only "$n extension UGen plugins (quiet)" "$ext"/SC3plugins/*.scx "$ext"/SC3plugins/*/*.scx "$ext"/mi-UGens/*.scx >/dev/null \
    || { echo "tests/deps/run.sh:1: error: an extension UGen plugin links outside the system"; return 1; }
  printf 'includePaths:\n  - %s\n  - %s\nexcludeDefaultPaths: true\n' "$res/SCClassLibrary" "$ext" > "$tmp/ugens.yaml"
  sclang_run "$sc" "$tmp/ugens.yaml" ugens SC_UGENS SC_UGEN_PATH="$res/plugins:$ext" || return 1
  echo "deps_ugens: PASS ($n extension plugins: system libraries only; NRT render of 6 UGens, none silent)"
}

test_cairo() { # 5. the `cairo` set: FreeType text into a 128x64 PNG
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
if cached supercollider; then test_sc || rc=1; test_sc_driver || rc=1; else missing deps_sc || rc=1; missing deps_sc_driver || rc=1; fi
if cached ugens; then test_ugens || rc=1; else missing deps_ugens || rc=1; fi
if cached cairo; then test_cairo || rc=1; else missing deps_cairo || rc=1; fi
exit $rc
