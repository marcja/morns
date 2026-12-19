/* morns: stand-in for <monome.h> so ported matron headers compile on macOS.
 * libmonome is not linked; grid/arc land in devices/. Replaced when the real backend lands
 * (engine/platform). */
#pragma once
typedef struct monome monome_t;
