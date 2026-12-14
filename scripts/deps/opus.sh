#!/usr/bin/env bash
# Opus (release tarball, cmake/sources.lock) as a static libopus.a. Sourced by
# deps.sh (see common.sh). Part of the codec chain libsndfile.sh links (#39).
# shellcheck disable=SC2034
DEP_SOURCE=lock:opus

dep_build() {
  deps_cmake "$SRC" \
    -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_INSTALL_PKG_CONFIG_MODULE=ON \
    -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=ON || return 1
  [ -f "$STAGE/lib/libopus.a" ] || { echo "opus.sh:1: error: libopus.a was not installed"; return 1; }
}
