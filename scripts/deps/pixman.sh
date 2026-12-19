#!/usr/bin/env bash
# pixman (release tarball, cmake/sources.lock) as a static libpixman-1.a,
# cairo's rasterizer. Sourced by deps.sh (see common.sh). Built with dep_meson
# (common.sh); DEP_BUILD=meson puts the meson and pkgconf versions in the
# key of every set that contains this dep.
# shellcheck disable=SC2034
DEP_SOURCE=lock:pixman
DEP_BUILD=meson

dep_build() {
  dep_meson "$SRC" \
    -Dopenmp=disabled -Dgtk=disabled -Dlibpng=disabled -Dtests=disabled \
    -Ddemos=disabled -Dtimers=false -Dgnuplot=false || return 1
  [ -f "$STAGE/lib/libpixman-1.a" ] || { echo "pixman.sh:1: error: libpixman-1.a was not installed"; return 1; }
}
