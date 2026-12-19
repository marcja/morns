/* morns: stand-in for <libevdev/libevdev.h> so ported matron headers compile on macOS.
 * libevdev does not exist on macOS; HID goes through devices/. Replaced when the real backend lands
 * (engine/platform). */
#pragma once
struct libevdev;
