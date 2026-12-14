#!/usr/bin/env bash
# pixman (release tarball, cmake/sources.lock) as a static libpixman-1.a,
# cairo's rasterizer. Sourced by deps.sh (see common.sh). Also defines
# dep_meson, the Meson counterpart of deps_cmake, which cairo.sh borrows by
# sourcing this file: both scripts are in the `cairo` set's key, so a change
# here rebuilds both. (Kept out of common.sh so adding Meson didn't change
# every set's key.)
#
# Meson, Ninja and pkg-config (pkgconf) are build tools only (Homebrew on a
# Mac: brew install meson pkgconf); nothing from Homebrew is linked:
# dependencies come from PKG_CONFIG_LIBDIR (the set's stage only), CMake-based
# dependency lookup is off and subproject fallbacks are refused.
# shellcheck disable=SC2034
DEP_SOURCE=lock:pixman

# Standard Meson configure for a dep: static, arm64, release, Xcode clang,
# the same deployment target and prefix map as deps_cmake.
dep_meson() { # srcdir [meson args...]
  local s=$1 meson pc f args="" ldargs
  shift
  # Xcode's clang finds the SDK through xcrun; called by path (as CMake
  # does), it needs -isysroot.
  ldargs="'-arch', '$DEPS_ARCH', '-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET', '-isysroot', '$(xcrun --show-sdk-path)'"
  meson=$(command -v meson) || { echo "scripts/deps/pixman.sh:1: error: meson not found (build tool: brew install meson)"; return 1; }
  pc=$(command -v pkgconf || command -v pkg-config) || { echo "scripts/deps/pixman.sh:1: error: pkg-config not found (build tool: brew install pkgconf)"; return 1; }
  command -v ninja >/dev/null || { echo "scripts/deps/pixman.sh:1: error: ninja not found"; return 1; }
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

dep_build() {
  dep_meson "$SRC" \
    -Dopenmp=disabled -Dgtk=disabled -Dlibpng=disabled -Dtests=disabled \
    -Ddemos=disabled -Dtimers=false -Dgnuplot=false || return 1
  [ -f "$STAGE/lib/libpixman-1.a" ] || { echo "pixman.sh:1: error: libpixman-1.a was not installed"; return 1; }
}
