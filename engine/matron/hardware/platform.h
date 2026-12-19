#pragma once

#include <stdbool.h>

typedef enum {
    PLATFORM_UNKNOWN = 0,
    PLATFORM_OTHER,
    PLATFORM_CM3,
    PLATFORM_PI3,
    PLATFORM_PI4,
    PLATFORM_CM4,
    PLATFORM_CM4S,
    // morns: the next free id (ADR 0022); upstream v2.9.4 ends at CM4S = 6.
    PLATFORM_MORNS = 7,
} platform_t;

extern void init_platform(void);
extern platform_t platform(void);
extern const char* platform_name(void);

extern bool platform_factory();
extern bool platform_shield();
