#!/usr/bin/env bash
# FLAC (release tarball, cmake/sources.lock) as a static libFLAC.a, built
# against the set's libogg (for Ogg FLAC). Sourced by deps.sh (see common.sh).
# Part of the codec chain libsndfile.sh links (#39). No C++ library, programs,
# examples, docs or tests.
# shellcheck disable=SC2034
DEP_SOURCE=lock:flac

dep_build() {
  deps_cmake "$SRC" \
    -DBUILD_CXXLIBS=OFF -DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF \
    -DBUILD_TESTING=OFF -DBUILD_DOCS=OFF -DINSTALL_MANPAGE=OFF \
    -DWITH_OGG=ON -DINSTALL_PKGCONFIG_MODULES=ON -DINSTALL_CMAKE_CONFIG_MODULE=ON || return 1
  [ -f "$STAGE/lib/libFLAC.a" ] || { echo "flac.sh:1: error: libFLAC.a was not installed"; return 1; }
}
