#!/usr/bin/env bash
# FreeType (release tarball, cmake/sources.lock) as a static libfreetype.a,
# for cairo's FreeType font backend (matron's screen loads TTF/BDF faces with
# FT_New_Face). Sourced by deps.sh (see common.sh). No HarfBuzz, Brotli
# (WOFF2), bzip2, PNG (color bitmap glyphs) or HVF (Apple's vector font
# library, found in newer macOS SDKs: it would add -lhvf, newer than our
# deployment target, to every consumer); gzip (compressed PCF) uses
# FreeType's internal zlib copy, so freetype2.pc requires nothing.
# shellcheck disable=SC2034
DEP_SOURCE=lock:freetype

dep_build() {
  deps_cmake "$SRC" \
    -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON \
    -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_HVF=ON || return 1
  [ -f "$STAGE/lib/libfreetype.a" ] || { echo "freetype.sh:1: error: libfreetype.a was not installed"; return 1; }
}
