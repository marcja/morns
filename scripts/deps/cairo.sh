#!/usr/bin/env bash
# cairo (release tarball, cmake/sources.lock) as a static libcairo.a with
# image surfaces, PNG functions and the FreeType font backend: what matron's
# screen uses (cairo_image_surface_create, cairo_ft_font_face_create_for_ft_face,
# cairo_surface_write_to_png / create_from_png). Built against the set's
# libpng, freetype and pixman. Sourced by deps.sh (see common.sh); borrows
# dep_meson from pixman.sh.
#
# Off: X11/xlib/xcb, Quartz, glib, fontconfig (cairo-ft without it works on
# FT_Faces; matron loads font files itself), zlib (only the script, PS, PDF
# and XML surfaces), DirectWrite, LZO, spectre, symbol lookup, tests.
# shellcheck disable=SC1091
. "$DEPS_ROOT/scripts/deps/pixman.sh"
# shellcheck disable=SC2034
DEP_SOURCE=lock:cairo

dep_build() {
  dep_meson "$SRC" \
    -Dfreetype=enabled -Dpng=enabled -Dfontconfig=disabled \
    -Dxlib=disabled -Dxcb=disabled -Dxlib-xcb=disabled -Dquartz=disabled \
    -Dglib=disabled -Dzlib=disabled -Dtee=disabled -Ddwrite=disabled \
    -Dlzo=disabled -Dspectre=disabled -Dsymbol-lookup=disabled \
    -Dtests=disabled -Dgtk2-utils=disabled -Dgtk_doc=false || return 1
  [ -f "$STAGE/lib/libcairo.a" ] || { echo "cairo.sh:1: error: libcairo.a was not installed"; return 1; }
  /usr/bin/grep -q 'CAIRO_HAS_FT_FONT 1' "$STAGE/include/cairo/cairo-features.h" \
    || { echo "cairo.sh:1: error: cairo was built without the FreeType backend"; return 1; }
}
