// engine/devices/monome_backend.h: the grid/arc backend seam (ticket #122).
//
// matron's dev_monome (matron/device/device_monome.c) drives a grid or arc
// through a monome_t, as upstream does with libmonome. On morns, monome_t
// (platform/compat/monome.h) is a struct monome whose ops table is one
// backend, and morns_monome_open() picks the backend by device path. M1 has
// one backend, the virtual grid (devices/virtual_grid.h); M4's serialosc
// device adds another behind the same ops. libmonome is never built or
// linked. The event types below carry the fields upstream's dev_monome
// handlers read, so a backend with an input thread can call them.
//
// Not here: any one backend's state (-> virtual_grid.c, later serialosc).
#pragma once

#include <stdint.h>

#include <monome.h> // platform/compat/monome.h: typedef struct monome monome_t

#ifdef __cplusplus
extern "C" {
#endif

struct dev_monome;

typedef enum {
    MONOME_BUTTON_UP,
    MONOME_BUTTON_DOWN,
    MONOME_ENCODER_DELTA,
    MONOME_ENCODER_KEY_UP,
    MONOME_ENCODER_KEY_DOWN,
    MONOME_TILT,
    MONOME_EVENT_MAX
} monome_event_type_t;

typedef struct monome_event {
    monome_t* monome;
    monome_event_type_t event_type;
    union {
        struct {
            unsigned int x, y;
        } grid;
        struct {
            unsigned int number;
            int delta;
        } encoder;
        struct {
            unsigned int sensor;
            int x, y, z;
        } tilt;
    };
} monome_event_t;

typedef void (*monome_event_callback_t)(const monome_event_t* event, void* data);

// What dev_monome asks of a backend: the libmonome calls device_monome.c
// makes. Optional ops may be NULL (no-op).
struct morns_monome_ops {
    const char* (*friendly_name)(monome_t* m);
    const char* (*serial)(monome_t* m);
    int (*rows)(monome_t* m); // 0 rows and 0 cols means an arc
    int (*cols)(monome_t* m);
    // A quad of 64 levels at (x_off, y_off), 0-based, as monome_led_level_map.
    void (*led_level_map)(monome_t* m, int x_off, int y_off, const uint8_t* data);
    // Optional: the end of one dev_monome_refresh() (after its level maps).
    void (*refreshed)(monome_t* m);
    void (*led_intensity)(monome_t* m, int i);
    void (*led_ring_map)(monome_t* m, int ring, const uint8_t* data); // optional (arc)
    void (*led_ring_intensity)(monome_t* m, int i);                   // optional (arc)
    void (*set_rotation)(monome_t* m, int rotation);                  // optional
    void (*tilt_enable)(monome_t* m, int sensor);                     // optional
    void (*tilt_disable)(monome_t* m, int sensor);                    // optional
    // Optional: as monome_register_handler, for a backend with an event loop.
    void (*register_handler)(monome_t* m, monome_event_type_t type, monome_event_callback_t cb,
                             void* data);
    // Optional: the device's input thread (monome_event_loop); NULL = none.
    void (*event_loop)(monome_t* m);
    void (*close)(monome_t* m);
};

struct monome {
    const struct morns_monome_ops* ops;
    struct dev_monome* dev; // set by dev_monome_init: the backend's device
};

// Opens the backend for a device path, as monome_open: the virtual grid for
// MORNS_VIRTUAL_GRID_PATH (devices/virtual_grid.h), else NULL.
monome_t* morns_monome_open(const char* path);

#ifdef __cplusplus
}
#endif
