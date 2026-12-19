/* morns: stand-in for <cairo.h> so ported matron headers compile on macOS.
 * Only opaque types; the screen ticket brings real cairo. Replaced when the real backend lands
 * (engine/platform). */
#pragma once
typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;
