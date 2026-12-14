#!/usr/bin/env bash
# libsndfile (release tarball, cmake/sources.lock) as a static libsndfile.a
# with its external codecs: FLAC, Ogg/Vorbis, Opus and MPEG (MP3), the formats
# norns' Debian libsndfile reads. Sourced by deps.sh (see common.sh). The
# codecs are the set's own ogg, vorbis, flac, opus, mpg123 and lame deps
# (built before this one, found through PKG_CONFIG_LIBDIR; never Homebrew).
# SuperCollider (#5) links against this build.
#
# The codec archives are merged into libsndfile.a (libtool -static), so one
# file is all a consumer links (cmake/deps.cmake's morns::sndfile, SC's
# SNDFILE_LIBRARY). Their own archives stay in lib/ for pkg-config users.
# shellcheck disable=SC2034
DEP_SOURCE=lock:libsndfile

dep_build() {
  local l libs=""
  command -v pkgconf >/dev/null 2>&1 || command -v pkg-config >/dev/null 2>&1 \
    || { echo "scripts/deps/libsndfile.sh:1: error: pkg-config not found (build tool: brew install pkgconf)"; return 1; }
  deps_cmake "$SRC" \
    -DENABLE_EXTERNAL_LIBS=ON -DENABLE_MPEG=ON -DBUILD_PROGRAMS=OFF \
    -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF -DBUILD_REGTEST=OFF \
    -DENABLE_CPACK=OFF -DINSTALL_MANPAGES=OFF || return 1
  /usr/bin/grep -E '^(HAVE_EXTERNAL_XIPH_LIBS|HAVE_MPEG|HAVE_MPEG_LIBS)' "$BUILD/CMakeCache.txt" 2>/dev/null
  for l in libFLAC libogg libvorbis libvorbisenc libopus libmpg123 libmp3lame; do
    [ -f "$STAGE/lib/$l.a" ] || { echo "libsndfile.sh:1: error: $l.a is missing from the set"; return 1; }
    libs="$libs $STAGE/lib/$l.a"
  done
  # shellcheck disable=SC2086
  "$(xcrun -f libtool)" -static -o "$BUILD/libsndfile-merged.a" "$STAGE/lib/libsndfile.a" $libs || return 1
  mv "$BUILD/libsndfile-merged.a" "$STAGE/lib/libsndfile.a"
  # The merged archive must hold each codec, and sndfile.h must offer them.
  for l in FLAC__stream_decoder_new ogg_sync_init vorbis_info_init opus_decoder_create mpg123_new lame_init; do
    nm -g "$STAGE/lib/libsndfile.a" 2>/dev/null | /usr/bin/grep -q " T _$l\$" \
      || { echo "libsndfile.sh:1: error: libsndfile.a lacks $l (codec not built in)"; return 1; }
  done
}
