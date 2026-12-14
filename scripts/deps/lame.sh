#!/usr/bin/env bash
# LAME (release tarball, cmake/sources.lock) as a static libmp3lame.a, the
# MP3 encoder behind libsndfile's MPEG writing. Sourced by deps.sh (see
# common.sh). Part of the codec chain libsndfile.sh links (#39). LAME has no
# CMake build, so this is its autotools configure: library only (no frontend,
# decoder, nasm assembly or GTK analyzer), static only. LAME 3.100 (2017)
# calls memset without <string.h> in mpglib; clang 16+ makes that an error, so
# it is a warning here (nothing else is touched).
# shellcheck disable=SC2034
DEP_SOURCE=lock:lame

dep_build() {
  local flags sdk
  sdk=$(xcrun --show-sdk-path)
  flags="-arch $DEPS_ARCH -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET -isysroot $sdk -O2 -Wno-implicit-function-declaration $PREFIX_MAP"
  # Build in a copy of the source: configure is run from $BUILD.
  "$SRC/configure" --prefix="$PREFIX" --libdir="$PREFIX/lib" \
    --disable-shared --enable-static --disable-frontend --disable-decoder \
    --disable-gtktest --disable-nasm --disable-dependency-tracking \
    CC="$(xcrun -f clang)" CFLAGS="$flags" LDFLAGS="-arch $DEPS_ARCH" || return 1
  make -j "$JOBS" || return 1
  make install DESTDIR="$DESTDIR" || return 1
  [ -f "$STAGE/lib/libmp3lame.a" ] || { echo "lame.sh:1: error: libmp3lame.a was not installed"; return 1; }
}
