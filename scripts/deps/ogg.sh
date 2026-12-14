#!/usr/bin/env bash
# libogg (release tarball, cmake/sources.lock) as a static libogg.a, the Ogg
# container under Vorbis, Opus and FLAC-in-Ogg. Sourced by deps.sh (see
# common.sh). Part of the codec chain that libsndfile.sh links (#39).
# shellcheck disable=SC2034
DEP_SOURCE=lock:libogg

dep_build() {
  deps_cmake "$SRC" -DINSTALL_DOCS=OFF -DBUILD_TESTING=OFF || return 1
  [ -f "$STAGE/lib/libogg.a" ] || { echo "ogg.sh:1: error: libogg.a was not installed"; return 1; }
}
