#!/usr/bin/env bash
# Dependency cache framework (HARNESS §5, ticket #6). Sourced by deps.sh.
#
# A *set* (scripts/deps/sets.txt, "name: dep dep ...") is built into one
# content-addressed prefix:  ${XDG_CACHE_HOME:-~/.cache}/morns/deps/<set>-<hash>
# shared by every worktree. <hash> is the SHA-256 (first 16 hex) of the set's
# manifest (deps_manifest), which lists everything that can change the output:
#   - each dep's source: submodule gitlink SHA, or its cmake/sources.lock line
#   - this file, deps.sh, scripts/deps/<dep>.sh and patches/<dep>/** (by hash)
#   - build flags, arch, MACOSX_DEPLOYMENT_TARGET, `xcrun clang --version`,
#     the macOS SDK version
#   - meson and pkgconf versions, for a set with a dep script that has the
#     line DEP_BUILD=meson (dep_meson); other sets don't see Meson upgrades
#   - for each set it needs (an "@<set>" member): that set's key
# Only the set's own deps' entries count, so pinning cairo doesn't rebuild Lua.
# No absolute paths go into the manifest: every worktree gets the same key.
#
# Set dependencies: a member "@<set>" (e.g. "supercollider: @base supercollider")
# means this set builds against another set's prefix. That set is built first
# (if missing), its key is part of this set's manifest (so rebuilding it
# rebuilds this set), and its prefix is on CMAKE_PREFIX_PATH and
# PKG_CONFIG_LIBDIR and in $DEPS_PREFIX_<SET> (upper case, - as _) during the
# build. Nothing is copied: a dependent set holds only its own deps' files, so
# link needed sets statically or ship them alongside. Cycles exit 2.
#
# Each dep script scripts/deps/<dep>.sh defines:
#   DEP_SOURCE=submodule:<path> | lock:<sources.lock name>
#   dep_build   runs in $BUILD with $SRC (a patched copy of the source),
#               $PREFIX (final cache path: bake it into .pc files etc.),
#               $DESTDIR (install with DESTDIR=$DESTDIR) and $STAGE
#               (= $DESTDIR$PREFIX, where files land; earlier deps of the set
#               are already installed there), $JOBS, $DEPS_PREFIX_<SET> for
#               each needed set (see "Set dependencies").
#
# A miss builds under a mkdir lock (<key>.lock/owner = "<pid> <start time>";
# a lock whose owner is gone, or whose pid now names another process, is
# broken under a second mkdir guard, <key>.lock.break) into <key>.tmp.<pid>,
# then renames the staged prefix to <key> in one mv. A complete <key> (one
# with .morns-deps/manifest) is never removed or overwritten.
# Portable: bash 3.2/5.

: "${MACOSX_DEPLOYMENT_TARGET:=14.4}"   # ADR 0021: macOS 14.4 minimum
export MACOSX_DEPLOYMENT_TARGET
DEPS_ARCH=arm64                        # ADR 0015
DEPS_BUILD_TYPE=Release                # CMake deps: CMake's Release flags (-O3 -DNDEBUG)
DEPS_LUA_CFLAGS="-O2"                  # Lua: flags of the 5.3 release makefile
# Every C/C++ compile also gets -ffile-prefix-map/-fdebug-prefix-map=<tmp>=.
# so the per-build tmp path isn't embedded (deps_prefix_map).

deps_init() {
  # The key must describe the toolchain the build really uses, so drop every
  # environment override before computing it, not just before building.
  unset SDKROOT DEVELOPER_DIR CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH \
        PKG_CONFIG_PATH CMAKE_PREFIX_PATH CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR \
        CMAKE_INSTALL_PREFIX CFLAGS CXXFLAGS CPPFLAGS LDFLAGS CC CXX
  DEPS_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
  # Canonical (no .., no symlinks), so the prefix map matches the paths the
  # compiler records; a non-normalized XDG_CACHE_HOME leaked build paths.
  local root=${XDG_CACHE_HOME:-$HOME/.cache}
  mkdir -p "$root" 2>/dev/null
  root=$(cd "$root" 2>/dev/null && pwd -P) || root=${XDG_CACHE_HOME:-$HOME/.cache}
  DEPS_CACHE=$root/morns/deps
  DEPS_SOURCES=$root/morns/sources
  DEPS_QR="$DEPS_ROOT/scripts/quiet-run.sh"
}

deps_sha256() {
  if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$@"; else sha256sum "$@"; fi | awk '{print $1}'
}

deps_die() { echo "deps: $*" >&2; exit 2; }

# Show $HOME as ~ in terminal output.
deps_tilde() { case $1 in "$HOME"/*) echo "~${1#"$HOME"}" ;; *) echo "$1" ;; esac; }

deps_sets() { sed -n 's/^\([A-Za-z0-9_-]*\):.*/\1/p' "$DEPS_ROOT/scripts/deps/sets.txt"; }

deps_members() { # set -> its members as written ("@<set>" and deps)
  local m
  m=$(sed -n "s/^$1:[[:space:]]*//p" "$DEPS_ROOT/scripts/deps/sets.txt")
  [ -n "$m" ] || deps_die "unknown set '$1' (see scripts/deps/sets.txt)"
  echo "$m"
}

deps_set_line() { # set -> its line number in sets.txt
  grep -n "^$1:" "$DEPS_ROOT/scripts/deps/sets.txt" | cut -d: -f1
}

deps_needs() { # set -> the sets it builds against ("@<set>" members)
  local m
  for m in $(deps_members "$1") ; do case $m in @*) echo "${m#@}" ;; esac; done
}

deps_own() { # set -> its own deps, in build order
  local m
  for m in $(deps_members "$1") ; do case $m in @*) ;; *) echo "$m" ;; esac; done
}

deps_prefix_var() { echo "DEPS_PREFIX_$(echo "$1" | tr 'a-z-' 'A-Z_')"; }

deps_source_of() { # dep -> DEP_SOURCE value
  local f="$DEPS_ROOT/scripts/deps/$1.sh"
  [ -f "$f" ] || deps_die "no build script for '$1' ($f)"
  # shellcheck disable=SC1090
  (DEP_SOURCE=""; . "$f"; echo "$DEP_SOURCE")
}

deps_lock_line() { # name -> its cmake/sources.lock line
  awk -v n="$1" '$1 == n' "$DEPS_ROOT/cmake/sources.lock"
}

deps_toolchain() {
  if command -v xcrun >/dev/null 2>&1; then
    echo "clang: $(xcrun clang --version 2>/dev/null | head -n 1)"
    echo "sdk: $(xcrun --show-sdk-version 2>/dev/null)"
  else
    echo "cc: $(cc --version 2>/dev/null | head -n 1)"
  fi
  echo "deployment_target: $MACOSX_DEPLOYMENT_TARGET"
  echo "arch: $DEPS_ARCH"
  echo "cmake: $(cmake --version 2>/dev/null | head -n 1)"
  echo "ninja: $(ninja --version 2>/dev/null)"
  echo "flags: cmake=$DEPS_BUILD_TYPE lua=$DEPS_LUA_CFLAGS prefix-map=<tmp>=."
}

# A set uses Meson if a member's script has the line DEP_BUILD=meson.
deps_uses_meson() { # set -> 0 if so
  local dep
  for dep in $(deps_own "$1"); do
    /usr/bin/grep -Eq '^[[:space:]]*(export[[:space:]]+)?DEP_BUILD=["'"'"']?meson["'"'"']?([[:space:]#]|$)' "$DEPS_ROOT/scripts/deps/$dep.sh" 2>/dev/null && return 0
  done
  return 1
}

deps_prefix_map() { echo "-ffile-prefix-map=$1=. -fdebug-prefix-map=$1=."; }

# Repo-relative files/dirs -> "file <path> <sha256>" lines. Only files git
# would track (tracked, or new and not ignored), so .DS_Store and editor
# debris don't change the key but a new, not-yet-added patch does.
deps_file_hashes() {
  git -C "$DEPS_ROOT" ls-files --cached --others --exclude-standard -- "$@" | LC_ALL=C sort -u |
    while IFS= read -r f; do
      [ -f "$DEPS_ROOT/$f" ] && echo "file $f $(deps_sha256 "$DEPS_ROOT/$f")"
    done
  return 0
}

deps_manifest() { # set -> manifest text (the key is its hash)
  local set=$1 members dep src line need k
  case " ${DEPS_CHAIN:-} " in
    *" $set "*) deps_die "set dependency cycle:${DEPS_CHAIN} $set (scripts/deps/sets.txt)" ;;
  esac
  members=$(deps_members "$set") || exit 2
  echo "set: $set"
  echo "members: $members"
  deps_toolchain
  if deps_uses_meson "$set"; then
    local mv pv
    mv=$(meson --version 2>/dev/null) && [ -n "$mv" ] || deps_die "set '$set' uses Meson but meson is not on PATH (brew install meson pkgconf)"
    pv=$(pkgconf --version 2>/dev/null || pkg-config --version 2>/dev/null) && [ -n "$pv" ] || deps_die "set '$set' uses Meson but pkgconf is not on PATH (brew install meson pkgconf)"
    echo "meson: $mv"
    echo "pkgconf: $pv"
  fi
  deps_file_hashes scripts/deps/common.sh scripts/deps/deps.sh
  for need in $(deps_needs "$set"); do
    k=$(DEPS_CHAIN="${DEPS_CHAIN:-} $set" deps_key "$need") || exit 2
    echo "needs $need $k"
  done
  for dep in $(deps_own "$set"); do
    src=$(deps_source_of "$dep") || exit 2
    case $src in
      submodule:*)
        line=$(git -C "$DEPS_ROOT" ls-files -s -- "${src#submodule:}" | awk '$1 == "160000" {print $2}')
        [ -n "$line" ] || deps_die "$dep: ${src#submodule:} is not a submodule"
        echo "source $dep $src $line" ;;
      lock:*)
        line=$(deps_lock_line "${src#lock:}")
        [ -n "$line" ] || deps_die "$dep: no '${src#lock:}' entry in cmake/sources.lock"
        echo "source $dep $line" ;;
      *) deps_die "$dep: bad DEP_SOURCE '$src'" ;;
    esac
    deps_file_hashes "scripts/deps/$dep.sh" "patches/$dep"
  done
}

deps_key() { # set -> <set>-<16 hex>
  local m
  m=$(deps_manifest "$1") || exit 2
  echo "$1-$(printf '%s\n' "$m" | deps_sha256 | cut -c1-16)"
}

deps_complete() { [ -f "$1/.morns-deps/manifest" ]; }

# --- lock ---------------------------------------------------------------------
# Owner identity "<pid> <start time>": a reused pid has a different start time.
deps_owner_of() { # pid -> identity, empty if no such process
  local st
  st=$(ps -o lstart= -p "$1" 2>/dev/null) || return 0
  [ -n "$st" ] && echo "$1 $st"
}

deps_lock() { # dir: take the lock, waiting for a live owner, breaking a dead one
  local lock=$1 owner pid said=0 empty=0
  while ! mkdir "$lock" 2>/dev/null; do
    owner=$(cat "$lock/owner" 2>/dev/null)
    pid=${owner%% *}
    if [ -z "$owner" ]; then
      # Owner is between mkdir and writing its identity, or died there.
      empty=$((empty + 1))
      [ $empty -lt 10 ] && { sleep 1; continue; }
    elif [ "$(deps_owner_of "$pid")" = "$owner" ]; then
      [ $said = 0 ] && echo "deps: waiting for $(deps_tilde "$lock") (pid $pid)" >&2
      said=1; sleep 1; continue
    fi
    [ -n "${MORNS_DEPS_TEST_BREAK_DELAY:-}" ] && sleep "$MORNS_DEPS_TEST_BREAK_DELAY"
    deps_break "$lock" "$owner"
    empty=0
  done
  deps_owner_of $$ > "$lock/owner.$$" && mv "$lock/owner.$$" "$lock/owner"
}

# Remove a stale lock, but only while holding <lock>.break and only if the
# lock still has the dead owner we saw; else someone else already broke it
# and may hold a fresh lock by now.
deps_break() { # lock seen-owner
  local lock=$1 seen=$2
  if ! mkdir "$lock.break" 2>/dev/null; then
    # A breaker died holding the guard: it only lives for a moment.
    if [ -n "$(find "$lock.break" -maxdepth 0 -mmin +1 2>/dev/null)" ]; then rm -rf "$lock.break"; fi
    sleep 1; return 0
  fi
  if [ "$(cat "$lock/owner" 2>/dev/null)" = "$seen" ]; then
    rm -rf "$lock"
  fi
  rmdir "$lock.break"
}

deps_unlock() { # dir: remove only if we own it
  [ "$(cat "$1/owner" 2>/dev/null)" = "$(deps_owner_of $$)" ] && rm -rf "$1"
  return 0
}

# --- building -----------------------------------------------------------------
deps_jobs() { sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4; }

# Copy or download+extract one dep's source into $1, then apply its patches.
deps_fetch() { # dep srcdir
  local dep=$1 dst=$2 src spec name ver url sha archive p sub pin head
  src=$(deps_source_of "$dep")
  mkdir -p "$dst"
  case $src in
    submodule:*)
      sub="$DEPS_ROOT/${src#submodule:}"
      pin=$(git -C "$DEPS_ROOT" ls-files -s -- "${src#submodule:}" | awk '{print $2}')
      head=$(git -C "$sub" rev-parse HEAD 2>/dev/null)
      [ "$head" = "$pin" ] || { echo "${src#submodule:}:1: error: checked out at '${head:-nothing}', pinned $pin: run just worktree-init"; return 1; }
      [ -z "$(git -C "$sub" status --porcelain --untracked-files=no)" ] \
        || { echo "${src#submodule:}:1: error: submodule has local changes; use patches/$dep/ instead"; return 1; }
      (cd "$sub" && tar cf - --exclude .git .) | (cd "$dst" && tar xf -) || return 1 ;;
    lock:*)
      spec=$(deps_lock_line "${src#lock:}")
      # shellcheck disable=SC2086
      set -- $spec; name=$1 ver=$2 url=$3 sha=$4
      archive="$DEPS_SOURCES/$name-$ver-$sha.tar.gz"   # same name as cmake/sources.cmake
      mkdir -p "$DEPS_SOURCES"
      if [ -f "$archive" ] && [ "$(deps_sha256 "$archive")" != "$sha" ]; then rm -f "$archive"; fi
      if [ ! -f "$archive" ]; then
        echo "downloading $url"
        curl -fsSL --retry 3 -o "$archive.part.$$" "$url" || { rm -f "$archive.part.$$"; echo "cmake/sources.lock:1: error: download of $name failed"; return 1; }
        [ "$(deps_sha256 "$archive.part.$$")" = "$sha" ] \
          || { rm -f "$archive.part.$$"; echo "cmake/sources.lock:1: error: $name SHA-256 mismatch"; return 1; }
        mv "$archive.part.$$" "$archive"
      fi
      tar xf "$archive" -C "$dst" --strip-components 1 || return 1 ;;
  esac
  for p in "$DEPS_ROOT/patches/$dep"/*.patch; do
    [ -f "$p" ] || continue
    echo "applying ${p#"$DEPS_ROOT"/}"
    # Keep git from finding an enclosing repo: apply relative to $dst.
    (cd "$dst" && GIT_CEILING_DIRECTORIES=$(dirname "$dst") git apply --check "$p" && \
      GIT_CEILING_DIRECTORIES=$(dirname "$dst") git apply "$p") \
      || { echo "${p#"$DEPS_ROOT"/}:1: error: patch does not apply"; return 1; }
  done
}

# Internal step (one per dep, logged by quiet-run): fetch, patch, build, install.
deps_build_one() { # set dep tmp prefix
  local set=$1 dep=$2 tmp=$3
  PREFIX=$4
  DESTDIR="$tmp/stage"
  STAGE="$DESTDIR$PREFIX"
  SRC="$tmp/src/$dep"
  BUILD="$tmp/build/$dep"
  JOBS=$(deps_jobs)
  PREFIX_MAP=$(deps_prefix_map "$tmp")
  export PREFIX DESTDIR STAGE SRC BUILD JOBS PREFIX_MAP
  # The environment was already cleaned by deps_init (same as for the key).
  PKG_CONFIG_LIBDIR="$STAGE/lib/pkgconfig"
  DEPS_NEEDS_PATH=""   # needed sets' prefixes, ;-separated (deps_cmake)
  local need p var
  for need in $(deps_needs "$set"); do
    p="$DEPS_CACHE/$(deps_key "$need")" || return 1
    deps_complete "$p" || { echo "scripts/deps/sets.txt:$(deps_set_line "$set"): error: $set needs $need, which is not built"; return 1; }
    var=$(deps_prefix_var "$need")
    eval "$var=\$p"; export "${var?}"
    DEPS_NEEDS_PATH="$DEPS_NEEDS_PATH;$p"
    PKG_CONFIG_LIBDIR="$PKG_CONFIG_LIBDIR:$p/lib/pkgconfig"
  done
  export PKG_CONFIG_LIBDIR DEPS_NEEDS_PATH
  echo "== $set/$dep -> $PREFIX"
  deps_fetch "$dep" "$SRC" || return 1
  mkdir -p "$BUILD" "$STAGE"
  # shellcheck disable=SC1090
  . "$DEPS_ROOT/scripts/deps/$dep.sh"
  (cd "$BUILD" && dep_build)
}

# Standard CMake configure for a dep: static, arm64, Release, Xcode clang
# (the compiler in the key), and no Homebrew or environment search paths.
deps_cmake() { # srcdir [cmake args...]
  local s=$1; shift
  cmake -S "$s" -B "$BUILD" -G Ninja -Wno-dev \
    -DCMAKE_MAKE_PROGRAM="$(command -v ninja)" \
    -DCMAKE_C_COMPILER="$(xcrun -f clang)" -DCMAKE_CXX_COMPILER="$(xcrun -f clang++)" \
    -DCMAKE_BUILD_TYPE="$DEPS_BUILD_TYPE" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_OSX_ARCHITECTURES="$DEPS_ARCH" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
    -DCMAKE_PREFIX_PATH="$STAGE${DEPS_NEEDS_PATH:-}" \
    -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local" \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_C_FLAGS="$PREFIX_MAP" -DCMAKE_CXX_FLAGS="$PREFIX_MAP" \
    "$@" && cmake --build "$BUILD" -j "$JOBS" && DESTDIR="$DESTDIR" cmake --install "$BUILD"
}

# Standard Meson configure for a dep: static, arm64, release, Xcode clang,
# the same deployment target and prefix map as deps_cmake.
dep_meson() { # srcdir [meson args...]
  local s=$1 meson pc f args="" ldargs
  shift
  [ "${DEP_BUILD:-}" = meson ] || { echo "scripts/deps/common.sh:1: error: dep_meson needs DEP_BUILD=meson in the dep script"; return 1; }
  # Xcode's clang finds the SDK through xcrun; called by path (as CMake
  # does), it needs -isysroot.
  ldargs="'-arch', '$DEPS_ARCH', '-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET', '-isysroot', '$(xcrun --show-sdk-path)'"
  meson=$(command -v meson) || { echo "scripts/deps/common.sh:1: error: meson not found (build tool: brew install meson)"; return 1; }
  pc=$(command -v pkgconf || command -v pkg-config) || { echo "scripts/deps/common.sh:1: error: pkg-config not found (build tool: brew install pkgconf)"; return 1; }
  command -v ninja >/dev/null || { echo "scripts/deps/common.sh:1: error: ninja not found"; return 1; }
  for f in $PREFIX_MAP; do args="$args, '$f'"; done
  cat > "$BUILD/native.ini" <<EOI
[binaries]
c = '$(xcrun -f clang)'
cpp = '$(xcrun -f clang++)'
objc = '$(xcrun -f clang)'
ar = '$(xcrun -f ar)'
strip = '$(xcrun -f strip)'
pkg-config = '$pc'
cmake = 'false'

[built-in options]
c_args = [$ldargs$args]
cpp_args = [$ldargs$args]
c_link_args = [$ldargs]
cpp_link_args = [$ldargs]
EOI
  # .pc files in the stage name the final $PREFIX, but until the set is
  # complete the files are under $STAGE: give Meson copies that say so.
  # (pkg-config's PKG_CONFIG_SYSROOT_DIR is not applied through Meson.)
  # The cairo set needs no other set, so the stage is all there is.
  mkdir -p "$BUILD/pkgconfig"
  for f in "$STAGE"/lib/pkgconfig/*.pc; do
    [ -f "$f" ] && sed "s|$PREFIX|$STAGE|g" "$f" > "$BUILD/pkgconfig/${f##*/}"
  done
  PKG_CONFIG_LIBDIR="$BUILD/pkgconfig" "$meson" setup "$BUILD/meson" "$s" --native-file "$BUILD/native.ini" \
    --prefix "$PREFIX" --libdir lib --buildtype release -Db_ndebug=true \
    -Ddefault_library=static --wrap-mode=nofallback "$@" \
    && "$meson" compile -C "$BUILD/meson" -j "$JOBS" \
    && "$meson" install -C "$BUILD/meson" --destdir "$DESTDIR" --no-rebuild
}

DEPS_DONE=" "   # sets already handled by this deps.sh run
deps_build_set() { # set: build if missing (needed sets first); one line per set
  local set=$1 key final tmp dep members start secs need r
  case $DEPS_DONE in *" $set "*) return 0 ;; esac
  key=$(deps_key "$set") || return 2
  final="$DEPS_CACHE/$key"
  start=$(date +%s)
  if deps_complete "$final"; then
    DEPS_DONE="$DEPS_DONE$set "
    echo "DEPS $set: PASS (cached, 0s) $(deps_tilde "$final")"; return 0
  fi
  for need in $(deps_needs "$set"); do
    deps_build_set "$need"; r=$?
    deps_cleanup; DEPS_HELD_TMP=""; DEPS_HELD_LOCK=""
    [ $r -eq 0 ] || { echo "DEPS $set: FAIL (needs $need)"; return $r; }
  done
  start=$(date +%s)   # time this set's own build, not its needs'
  members=$(deps_own "$set")
  mkdir -p "$DEPS_CACHE"
  deps_lock "$final.lock"
  DEPS_HELD_LOCK="$final.lock"
  if deps_complete "$final"; then   # another worktree built it while we waited
    deps_unlock "$final.lock"; DEPS_HELD_LOCK=""; DEPS_DONE="$DEPS_DONE$set "
    echo "DEPS $set: PASS (cached, $(( $(date +%s) - start ))s) $(deps_tilde "$final")"; return 0
  fi
  # Holding the lock, any other <key>.tmp.* is left over from a killed build.
  rm -rf "$final".tmp.*
  [ -e "$final" ] && rm -rf "$final"   # not complete (checked above): debris
  tmp="$final.tmp.$$"
  DEPS_HELD_TMP=$tmp
  mkdir -p "$tmp"
  for dep in $members; do
    if ! bash "$DEPS_QR" "deps-$dep" -- bash "$DEPS_ROOT/scripts/deps/deps.sh" --build-one "$set" "$dep" "$tmp" "$final"; then
      echo "DEPS $set: FAIL ($dep, $(( $(date +%s) - start ))s) log: ${MORNS_LOG_DIR:-out/logs}/deps-$dep.log"
      return 1
    fi
  done
  mkdir -p "$tmp/stage$final/.morns-deps"
  deps_manifest "$set" > "$tmp/stage$final/.morns-deps/manifest"
  if [ -e "$final" ]; then
    # Should be impossible under the lock; never replace or nest into it.
    deps_complete "$final" && { echo "DEPS $set: PASS (cached, $(( $(date +%s) - start ))s) $(deps_tilde "$final")"; return 0; }
    echo "deps: $final appeared during the build without a manifest" >&2; return 1
  fi
  mv "$tmp/stage$final" "$final" || return 1
  DEPS_DONE="$DEPS_DONE$set "
  secs=$(( $(date +%s) - start ))
  echo "DEPS $set: PASS (built, ${secs}s) $(deps_tilde "$final")"
}

deps_cleanup() {
  [ -n "${DEPS_HELD_TMP:-}" ] && rm -rf "$DEPS_HELD_TMP"
  [ -n "${DEPS_HELD_LOCK:-}" ] && deps_unlock "$DEPS_HELD_LOCK"
  return 0
}
