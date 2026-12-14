/* Links against the cached cairo (with FreeType, pixman, libpng) and draws
 * like matron's screen: a 128x64 ARGB32 image surface, text in a FreeType
 * face set with cairo_ft_font_face_create_for_ft_face, written to a PNG.
 * Then reads the PNG back and checks its size and that the text left lit
 * pixels on the black background. Usage: deps_cairo <font.ttf> <out.png>.
 * Prints one "ok" line per library; exits non-zero on any failure. */
#include <cairo-ft.h>
#include <cairo.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <pixman.h>
#include <png.h>
#include <stdio.h>

static int fail(const char* what) {
    fprintf(stderr, "deps_cairo: %s\n", what);
    return 1;
}

int main(int argc, char** argv) {
    if (argc != 3)
        return fail("usage: deps_cairo <font.ttf> <out.png>");
    FT_Library ft;
    FT_Face face;
    if (FT_Init_FreeType(&ft) || FT_New_Face(ft, argv[1], 0, &face))
        return fail("FreeType could not load the font");

    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 128, 64);
    cairo_t* cr = cairo_create(s);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    cairo_font_face_t* cf = cairo_ft_font_face_create_for_ft_face(face, 0);
    cairo_set_font_face(cr, cf);
    cairo_set_font_size(cr, 16);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, 4, 40);
    cairo_show_text(cr, "morns");
    cairo_surface_flush(s);
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS)
        return fail(cairo_status_to_string(cairo_status(cr)));
    if (cairo_surface_write_to_png(s, argv[2]) != CAIRO_STATUS_SUCCESS)
        return fail("cairo_surface_write_to_png failed");
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    cairo_font_face_destroy(cf);

    cairo_surface_t* r = cairo_image_surface_create_from_png(argv[2]);
    if (cairo_surface_status(r) != CAIRO_STATUS_SUCCESS)
        return fail("cairo_image_surface_create_from_png failed");
    int w = cairo_image_surface_get_width(r), h = cairo_image_surface_get_height(r);
    int stride = cairo_image_surface_get_stride(r), lit = 0;
    const unsigned char* px = cairo_image_surface_get_data(r);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            lit += px[y * stride + x * 4 + 1] > 128; /* green channel */
    cairo_surface_destroy(r);
    FT_Done_Face(face);
    FT_Done_FreeType(ft);

    printf("ok cairo %s (%dx%d PNG, %d lit pixels)\n", cairo_version_string(), w, h, lit);
    printf("ok freetype %d.%d.%d\n", FREETYPE_MAJOR, FREETYPE_MINOR, FREETYPE_PATCH);
    printf("ok pixman %s\n", pixman_version_string());
    printf("ok libpng %s\n", png_get_libpng_ver(NULL));
    if (w != 128 || h != 64)
        return fail("PNG is not 128x64");
    if (lit < 20)
        return fail("no text was drawn");
    return 0;
}
