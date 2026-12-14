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
# Only the set's own deps' entries count, so pinning cairo doesn't rebuild Lua.
# No absolute paths go into the manifest: every worktree gets the same key.
#
# Each dep script scripts/deps/<dep>.sh defines:
#   DEP_SOURCE=submodule:<path> | lock:<sources.lock name>
#   dep_build   runs in $BUILD with $SRC (a patched copy of the source),
#               $PREFIX (final cache path: bake it into .pc files etc.),
#               $DESTDIR (install with DESTDIR=$DESTDIR) and $STAGE
#               (= $DESTDIR$PREFIX, where files land; earlier deps of the set
#               are already installed there), $JOBS.
#
# A miss builds under a mkdir lock (<key>.lock, holding the owner's pid; a
# lock whose pid is gone is broken) into <key>.tmp.<pid>, then renames the
# staged prefix to <key> in one mv. Portable: bash 3.2/5.

: "${MACOSX_DEPLOYMENT_TARGET:=13.0}"
export MACOSX_DEPLOYMENT_TARGET
DEPS_ARCH=arm64                        # ADR 0015
DEPS_BUILD_TYPE=Release
DEPS_CFLAGS="-O2"

deps_init() {
  DEPS_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
  DEPS_CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/morns/deps
  DEPS_SOURCES=${XDG_CACHE_HOME:-$HOME/.cache}/morns/sources
  DEPS_QR="$DEPS_ROOT/scripts/quiet-run.sh"
}

deps_sha256() {
  if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$@"; else sha256sum "$@"; fi | awk '{print $1}'
}

deps_die() { echo "deps: $*" >&2; exit 2; }

# Show $HOME as ~ in terminal output.
deps_tilde() { case $1 in "$HOME"/*) echo "~${1#"$HOME"}" ;; *) echo "$1" ;; esac; }

deps_sets() { sed -n 's/^\([A-Za-z0-9_-]*\):.*/\1/p' "$DEPS_ROOT/scripts/deps/sets.txt"; }

deps_members() { # set -> its deps, in build order
  local m
  m=$(sed -n "s/^$1:[[:space:]]*//p" "$DEPS_ROOT/scripts/deps/sets.txt")
  [ -n "$m" ] || deps_die "unknown set '$1' (see scripts/deps/sets.txt)"
  echo "$m"
}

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
  echo "flags: $DEPS_BUILD_TYPE $DEPS_CFLAGS"
}

deps_file_hashes() { # repo-relative files/dirs -> "file <path> <sha256>" lines
  local p f
  for p in "$@"; do
    [ -e "$DEPS_ROOT/$p" ] || continue
    (cd "$DEPS_ROOT" && find "$p" -type f | LC_ALL=C sort) | while IFS= read -r f; do
      echo "file $f $(deps_sha256 "$DEPS_ROOT/$f")"
    done
  done
}

deps_manifest() { # set -> manifest text (the key is its hash)
  local set=$1 members dep src line
  members=$(deps_members "$set") || exit 2
  echo "set: $set"
  echo "members: $members"
  deps_toolchain
  deps_file_hashes scripts/deps/common.sh scripts/deps/deps.sh
  for dep in $members; do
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
deps_lock() { # dir: mkdir lock with owner pid; breaks locks whose owner is gone
  local lock=$1 pid said=0 empty=0
  while ! mkdir "$lock" 2>/dev/null; do
    pid=$(cat "$lock/pid" 2>/dev/null)
    if [ -z "$pid" ]; then
      # Owner is between mkdir and writing its pid, or died there.
      empty=$((empty + 1))
      [ $empty -lt 10 ] && { sleep 1; continue; }
    elif ps -p "$pid" >/dev/null 2>&1; then
      [ $said = 0 ] && echo "deps: waiting for $(deps_tilde "$lock") (pid $pid)" >&2
      said=1; sleep 1; continue
    fi
    # Stale: rename first so only one waiter removes it.
    mv "$lock" "$lock.stale.$$" 2>/dev/null && rm -rf "$lock.stale.$$"
    empty=0
  done
  echo $$ > "$lock/pid"
}

deps_unlock() { # dir: remove only if we own it
  [ "$(cat "$1/pid" 2>/dev/null)" = "$$" ] && rm -rf "$1"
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
  export PREFIX DESTDIR STAGE SRC BUILD JOBS
  # Nothing from the environment (or Homebrew) may leak into the build.
  unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH PKG_CONFIG_PATH \
        CMAKE_PREFIX_PATH CFLAGS CXXFLAGS CPPFLAGS LDFLAGS CC CXX SDKROOT
  export PKG_CONFIG_LIBDIR="$STAGE/lib/pkgconfig"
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
    -DCMAKE_PREFIX_PATH="$STAGE" \
    -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local" \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DBUILD_SHARED_LIBS=OFF \
    "$@" && cmake --build "$BUILD" -j "$JOBS" && DESTDIR="$DESTDIR" cmake --install "$BUILD"
}

deps_build_set() { # set: build if missing; prints one line
  local set=$1 key final tmp dep members start secs
  key=$(deps_key "$set") || return 2
  final="$DEPS_CACHE/$key"
  start=$(date +%s)
  if deps_complete "$final"; then
    echo "DEPS $set: PASS (cached, 0s) $(deps_tilde "$final")"; return 0
  fi
  members=$(deps_members "$set")
  mkdir -p "$DEPS_CACHE"
  deps_lock "$final.lock"
  DEPS_HELD_LOCK="$final.lock"
  if deps_complete "$final"; then   # another worktree built it while we waited
    deps_unlock "$final.lock"; DEPS_HELD_LOCK=""
    echo "DEPS $set: PASS (cached, $(( $(date +%s) - start ))s) $(deps_tilde "$final")"; return 0
  fi
  tmp="$final.tmp.$$"
  DEPS_HELD_TMP=$tmp
  rm -rf "$tmp" "$final"            # $final without a manifest is debris
  mkdir -p "$tmp"
  for dep in $members; do
    if ! bash "$DEPS_QR" "deps-$dep" -- bash "$DEPS_ROOT/scripts/deps/deps.sh" --build-one "$set" "$dep" "$tmp" "$final"; then
      echo "DEPS $set: FAIL ($dep, $(( $(date +%s) - start ))s) log: ${MORNS_LOG_DIR:-out/logs}/deps-$dep.log"
      return 1
    fi
  done
  mkdir -p "$tmp/stage$final/.morns-deps"
  deps_manifest "$set" > "$tmp/stage$final/.morns-deps/manifest"
  mv "$tmp/stage$final" "$final" || return 1
  secs=$(( $(date +%s) - start ))
  echo "DEPS $set: PASS (built, ${secs}s) $(deps_tilde "$final")"
}

deps_cleanup() {
  [ -n "${DEPS_HELD_TMP:-}" ] && rm -rf "$DEPS_HELD_TMP"
  [ -n "${DEPS_HELD_LOCK:-}" ] && deps_unlock "$DEPS_HELD_LOCK"
  return 0
}
