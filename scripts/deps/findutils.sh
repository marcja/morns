#!/usr/bin/env bash
# GNU findutils (release tarball, cmake/sources.lock): find (with -printf)
# and xargs, plain names, into the gnutools set's bin/. Sourced by deps.sh
# (see common.sh). Built like coreutils.sh (ADR 0023 X, #116).
# shellcheck disable=SC2034
DEP_SOURCE=lock:findutils

dep_build() {
  local flags sdk
  sdk=$(xcrun --show-sdk-path)
  flags="-arch $DEPS_ARCH -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET -isysroot $sdk -O2 $PREFIX_MAP"
  "$SRC/configure" --prefix="$PREFIX" --disable-nls --without-selinux \
    --disable-dependency-tracking \
    CC="$(xcrun -f clang)" CPPFLAGS="-isysroot $sdk" CFLAGS="$flags" LDFLAGS="-arch $DEPS_ARCH" || return 1
  make -j "$JOBS" || return 1
  make install DESTDIR="$DESTDIR" || return 1
  [ -x "$STAGE/bin/find" ] || { echo "findutils.sh:1: error: find was not installed"; return 1; }
}
