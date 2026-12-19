#!/usr/bin/env bash
# GNU coreutils (release tarball, cmake/sources.lock), installed with plain
# names (ls, stat, ...) into the gnutools set's bin/. Sourced by deps.sh (see
# common.sh). ADR 0023 X: the engine puts this bin/ ahead of the system tools
# on the script PATH (platform/home.c), so norns' GNU-only flags work (#116).
# The release tarball ships a generated configure: only make and clang are
# needed. CPPFLAGS carries the SDK too: configure's preprocessor-only checks
# (PATH_MAX, for one) see no headers without it. No NLS, SELinux, GMP or OpenSSL, so nothing outside the SDK links.
# shellcheck disable=SC2034
DEP_SOURCE=lock:coreutils

dep_build() {
  local flags sdk
  sdk=$(xcrun --show-sdk-path)
  flags="-arch $DEPS_ARCH -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET -isysroot $sdk -O2 $PREFIX_MAP"
  "$SRC/configure" --prefix="$PREFIX" --disable-nls --without-selinux \
    --without-libgmp --without-openssl --disable-dependency-tracking \
    CC="$(xcrun -f clang)" CPPFLAGS="-isysroot $sdk" CFLAGS="$flags" LDFLAGS="-arch $DEPS_ARCH" || return 1
  make -j "$JOBS" || return 1
  make install DESTDIR="$DESTDIR" || return 1
  [ -x "$STAGE/bin/ls" ] || { echo "coreutils.sh:1: error: ls was not installed"; return 1; }
}
