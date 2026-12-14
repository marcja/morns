#!/usr/bin/env bash
# libpng (release tarball, cmake/sources.lock) as a static libpng16.a (plus
# the libpng.a symlink), for cairo's PNG functions. Sourced by deps.sh (see
# common.sh). zlib is the macOS SDK's (/usr/lib/libz.1.dylib, a system
# library), so there is no zlib dep: consumers link -lz (cmake/deps.cmake),
# and a zlib.pc for it is installed so libpng.pc's "Requires.private: zlib"
# resolves for pkg-config users (cairo's Meson build).
# shellcheck disable=SC2034
DEP_SOURCE=lock:libpng

dep_build() {
  deps_cmake "$SRC" \
    -DPNG_SHARED=OFF -DPNG_STATIC=ON -DPNG_FRAMEWORK=OFF -DPNG_TESTS=OFF \
    -DPNG_TOOLS=OFF -DPNG_EXECUTABLES=OFF || return 1
  rm -rf "${STAGE:?}/share/man" "${STAGE:?}/bin"
  cat > "$STAGE/lib/pkgconfig/zlib.pc" <<EOP
Name: zlib
Description: zlib from the macOS SDK (/usr/lib/libz.1.dylib)
Version: $(sed -n 's/^#define ZLIB_VERSION "\(.*\)"/\1/p' "$(xcrun --show-sdk-path)/usr/include/zlib.h")
Libs: -lz
Cflags:
EOP
  [ -f "$STAGE/lib/libpng16.a" ] || { echo "libpng.sh:1: error: libpng16.a was not installed"; return 1; }
}
