// engine/platform/device_monitor_stub.c: replaces matron's udev
// device_monitor.c (ticket #122). macOS has no udev and morns copies no udev
// code: libudev is never linked. Devices come from explicit flags instead
// (--grid adds the virtual grid at boot, main.c), so there is nothing to
// watch or scan. M4's serialosc and CoreMIDI devices bring their own
// discovery.
#include "device_monitor.h"

void dev_monitor_init(void) {}

void dev_monitor_deinit(void) {}

void dev_monitor_scan(void) {}
