#!/usr/bin/env bash
# libvorbis (release tarball, cmake/sources.lock) as static libvorbis.a,
# libvorbisenc.a and libvorbisfile.a, built against the set's libogg.
# Sourced by deps.sh (see common.sh). Part of the codec chain libsndfile.sh
# links (#39).
# shellcheck disable=SC2034
DEP_SOURCE=lock:libvorbis

dep_build() {
  deps_cmake "$SRC" -DBUILD_TESTING=OFF || return 1
  [ -f "$STAGE/lib/libvorbisenc.a" ] || { echo "vorbis.sh:1: error: libvorbisenc.a was not installed"; return 1; }
}
