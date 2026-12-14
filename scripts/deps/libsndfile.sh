#!/usr/bin/env bash
# libsndfile (release tarball, cmake/sources.lock) as a static libsndfile.a.
# Sourced by deps.sh (see common.sh). Built without external codecs (FLAC,
# Ogg/Vorbis, Opus, MPEG): WAV, AIFF and the other built-in formats only.
# Add a codec here (built into this set, never from Homebrew) when an engine
# needs it. SuperCollider (#5) links against this build.
# shellcheck disable=SC2034
DEP_SOURCE=lock:libsndfile

dep_build() {
  deps_cmake "$SRC" \
    -DENABLE_EXTERNAL_LIBS=OFF -DENABLE_MPEG=OFF -DBUILD_PROGRAMS=OFF \
    -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF -DBUILD_REGTEST=OFF \
    -DENABLE_CPACK=OFF -DINSTALL_MANPAGES=OFF || return 1
  [ -f "$STAGE/lib/libsndfile.a" ] || { echo "libsndfile.sh:1: error: libsndfile.a was not installed"; return 1; }
}
