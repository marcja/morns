// engine/devices/monome_backend.c: picks a grid/arc backend by device path;
// see monome_backend.h.
#include "devices/monome_backend.h"

#include <string.h>

#include "devices/virtual_grid.h"

monome_t* morns_monome_open(const char* path) {
    if (path && strcmp(path, MORNS_VIRTUAL_GRID_PATH) == 0)
        return morns_virtual_grid_open();
    return NULL;
}
