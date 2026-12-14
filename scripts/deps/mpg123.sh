#!/usr/bin/env bash
# mpg123 (release tarball, cmake/sources.lock) as a static libmpg123.a, the
# MPEG decoder behind libsndfile's MP3 reading. Sourced by deps.sh (see
# common.sh). Part of the codec chain libsndfile.sh links (#39). Library only
# (no libout123, libsyn123, programs), no audio output modules, no assembly
# (plain C decoder: portable and fast enough off the audio thread).
# shellcheck disable=SC2034
DEP_SOURCE=lock:mpg123

dep_build() {
  deps_cmake "$SRC/ports/cmake" \
    -DBUILD_PROGRAMS=OFF -DBUILD_LIBOUT123=OFF -DBUILD_LIBSYN123=OFF \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_TESTING=OFF \
    -DCHECK_MODULES= || return 1
  [ -f "$STAGE/lib/libmpg123.a" ] || { echo "mpg123.sh:1: error: libmpg123.a was not installed"; return 1; }
}
