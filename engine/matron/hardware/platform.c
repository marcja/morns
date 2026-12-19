// morns: copied from norns v2.9.4 matron/src/hardware/platform.c (ticket #117).
// Changes: there is no devicetree model to read, so the platform is always
// PLATFORM_MORNS (ADR 0022), named "morns"; morns is neither a factory norns
// nor a shield (upstream treats every non-factory platform as a shield).
#include <stdlib.h>
#include <unistd.h>

#include "platform.h"
#include <stdio.h>
#include <string.h>

static platform_t p = PLATFORM_MORNS;

void init_platform() {
    p = PLATFORM_MORNS;
}

platform_t platform() {
    return p;
}

const char* platform_name() {
    switch (platform()) {
    case PLATFORM_CM3:
        return "cm3";
    case PLATFORM_CM4:
        return "cm4";
    case PLATFORM_CM4S:
        return "cm4s";
    case PLATFORM_PI3:
        return "pi3";
    case PLATFORM_PI4:
        return "pi4";
    case PLATFORM_OTHER:
        return "other";
    case PLATFORM_MORNS:
        return "morns";
    default:
        break;
    }

    return "unknown";
}

bool platform_factory() {
    switch (platform()) {
    case PLATFORM_CM3:
    case PLATFORM_CM4:
    case PLATFORM_CM4S:
        return true;
    default:
        break;
    }
    return false;
}

bool platform_shield() {
    return !platform_factory() && platform() != PLATFORM_MORNS;
}
