#include <assert.h>
#include <search.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pthread.h>

#include "platform/cancellable_sleep.h"
#include "platform/cli.h"
#include "rt/audio_loop.h"

#include "battery.h"
#include "device_monome.h"
#include "events.h"
#include "oracle.h"
#include "stat.h"
#include "weaver.h"

#include "event_custom.h"
#include "event_types.h"

//----------------------------
//--- types and variables

struct ev_node {
    struct ev_node* next;
    struct ev_node* prev;
    union event_data* ev;
    uint64_t posted_ns; // morns: monotonic time of event_post (--timing only)
};

struct ev_q {
    struct ev_node* head;
    struct ev_node* tail;
    ssize_t size;
    pthread_cond_t nonempty;
    pthread_mutex_t lock;
};

struct ev_q evq;
bool quit;

//----------------------------
//--- static function declarations

//---- handlers
static void handle_event(union event_data* ev, uint64_t posted_ns);

/// helpers
static void handle_engine_report(void);

// add an event data struct to the end of the event queue
// *does* allocate queue node memory!
// *does not* allocate event data memory!
// call with the queue locked
// morns: <out>/timing.jsonl with --timing, else NULL. Atomic: events_init
// sets it after the signal thread has started, and that thread posts events.
static _Atomic(FILE*) timing_file;

static void evq_push(union event_data* ev, uint64_t posted_ns) {
    struct ev_node* evn = calloc(1, sizeof(struct ev_node));
    evn->ev = ev;
    evn->posted_ns = posted_ns;
    if (evq.size == 0) {
        insque(evn, NULL);
        evq.head = evn;
    } else {
        insque(evn, evq.tail);
    }
    evq.tail = evn;
    evq.size += 1;
}

// remove and return the event data struct from the top of the event queue
// call with the queue locked
// *does* free queue node memory!
// *does not* free the event data memory!
static union event_data* evq_pop(uint64_t* posted_ns) {
    struct ev_node* evn = evq.head;
    if (evn == NULL) {
        return NULL;
    }
    union event_data* ev = evn->ev;
    *posted_ns = evn->posted_ns;
    evq.head = evn->next;
    if (evn == evq.tail) {
        assert(evq.size == 1);
        evq.tail = NULL;
    }
    remque(evn);
    free(evn);
    evq.size -= 1;
    return ev;
}

//-------------------------------
//-- morns: --timing (ticket #127, platform/cli.h)

static void timing_close(void) {
    FILE* f = atomic_exchange(&timing_file, NULL);
    if (f) {
        fclose(f);
    }
}

// Opens <out>/timing.jsonl with --timing. Fully buffered, so a record costs
// a formatted copy, not a write; closed at exit, after main's cleanup has
// drained the screen queue (atexit runs in reverse order of registration).
static void timing_open(void) {
    const struct morns_cli* cli = morns_cli();
    if (!cli->timing || !cli->out) {
        return;
    }
    char path[1100];
    snprintf(path, sizeof path, "%s/timing.jsonl", cli->out);
    FILE* f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "morns-engine: --timing: cannot open %s\n", path);
        return;
    }
    setvbuf(f, NULL, _IOFBF, 1 << 20);
    atomic_store(&timing_file, f); // published only once set up
    atexit(timing_close);
}

bool event_timing_enabled(void) {
    return atomic_load(&timing_file) != NULL;
}

void event_timing_record(const char* kind, int type, uint64_t start_ns, uint64_t end_ns) {
    event_timing_record_at(kind, type, start_ns, end_ns, morns_audio_loop_frames());
}

void event_timing_record_at(const char* kind, int type, uint64_t start_ns, uint64_t end_ns,
                            int64_t frame) {
    FILE* tf = atomic_load(&timing_file);
    if (!tf || start_ns == 0) {
        return;
    }
    const double us = end_ns > start_ns ? (double)(end_ns - start_ns) / 1000.0 : 0.0;
    const long long f = (long long)frame;
    // One fprintf per record: stdio locks the FILE, so lines from the Lua
    // and screen threads never interleave.
    if (type >= 0) {
        fprintf(tf, "{\"k\":\"%s\",\"type\":%d,\"f\":%lld,\"us\":%.1f}\n", kind, type, f, us);
    } else {
        fprintf(tf, "{\"k\":\"%s\",\"f\":%lld,\"us\":%.1f}\n", kind, f, us);
    }
}

//-------------------------------
//-- extern function definitions

void events_init(void) {
    timing_open(); // morns
    evq.size = 0;
    evq.head = NULL;
    evq.tail = NULL;
    pthread_cond_init(&evq.nonempty, NULL);
    // morns: upstream never initializes the queue lock. A zeroed mutex works
    // on glibc, but on macOS pthread_mutex_lock returns EINVAL and does not
    // lock, so concurrent event_post calls corrupted the queue (#114).
    pthread_mutex_init(&evq.lock, NULL);
}

MATRON_API union event_data* event_data_new(event_t type) {
    // FIXME: better not to allocate here, use object pool
    union event_data* ev = calloc(1, sizeof(union event_data));
    ev->type = type;
    return ev;
}

MATRON_API union event_data* event_custom_new(struct event_custom_ops* ops, void* value,
                                              void* context) {
    assert(ops != NULL);
    union event_data* ev = event_data_new(EVENT_CUSTOM);
    ev->custom.ops = ops;
    ev->custom.value = value;
    ev->custom.context = context;
    return ev;
}

MATRON_API void event_data_free(union event_data* ev) {
    switch (ev->type) {
    case EVENT_EXEC_CODE_LINE:
        free(ev->exec_code_line.line);
        break;
    case EVENT_OSC:
        free(ev->osc_event.path);
        free(ev->osc_event.from_host);
        free(ev->osc_event.from_port);
        lo_message_free(ev->osc_event.msg);
        break;
    case EVENT_POLL_DATA:
        free(ev->poll_data.data);
        break;
    case EVENT_POLL_WAVE:
        free(ev->poll_wave.data);
        break;
    case EVENT_SYSTEM_CMD:
        free(ev->system_cmd.capture);
        break;
    case EVENT_SOFTCUT_RENDER:
        free(ev->softcut_render.data);
        break;
    case EVENT_SERIAL_CONFIG:
        free(ev->serial_config.path);
        free(ev->serial_config.name);
        free(ev->serial_config.vendor);
        free(ev->serial_config.model);
        free(ev->serial_config.serial);
        free(ev->serial_config.interface);
        break;
    case EVENT_SERIAL_REMOVE:
        free(ev->serial_remove.handler_id);
        break;
    case EVENT_SERIAL_EVENT:
        free(ev->serial_event.data);
        ev->serial_event.data = NULL;
        break;
    case EVENT_CUSTOM:
        if (ev->custom.ops->free) {
            ev->custom.ops->free(ev->custom.value, ev->custom.context);
        }
        break;
    case EVENT_TAPE_PLAY_FILE:
    case EVENT_TAPE_RECORD_FILE:
        free(ev->tape_file.path);
        break;
    }
    free(ev);
}

// add an event to the q and signal if necessary
MATRON_API void event_post(union event_data* ev) {
    assert(ev != NULL);
    // morns: --timing, stamped before the lock, so a wait for it counts.
    uint64_t posted_ns = event_timing_enabled() ? morns_monotonic_ns() : 0;
    pthread_mutex_lock(&evq.lock);
    if (evq.size == 0) {
        // signal handler thread to wake up...
        pthread_cond_signal(&evq.nonempty);
    }
    evq_push(ev, posted_ns);
    // ...handler actually wakes up once we release the lock
    pthread_mutex_unlock(&evq.lock);
}

// main loop to read events!
void event_loop(void) {
    union event_data* ev;
    while (!quit) {
        pthread_mutex_lock(&evq.lock);
        // while() because contention may produce spurious wakeup
        while (evq.size == 0) {
            //// FIXME: if we have an input device thread running,
            //// then we get segfaults here on SIGINT
            //// need to set an explicit sigint handler
            // atomically unlocks the mutex, sleeps on condvar, locks again on
            // wakeup
            pthread_cond_wait(&evq.nonempty, &evq.lock);
        }
        // fprintf(stderr, "evq.size : %d\n", (int) evq.size);
        assert(evq.size > 0);
        uint64_t posted_ns = 0;
        ev = evq_pop(&posted_ns);
        pthread_mutex_unlock(&evq.lock);
        if (ev != NULL) {
            handle_event(ev, posted_ns);
        }
    }
}

//------------------------------
//-- static function definitions

static void handle_event(union event_data* ev, uint64_t posted_ns) {
    // morns: --timing, dispatch latency: event_post to the handler's start.
    // Stamped here, written after the handler so the write is not counted
    // in the next event's latency or this handler's time (#179).
    const int timed_type = (int)ev->type;
    const uint64_t start_ns = posted_ns ? morns_monotonic_ns() : 0;
    const int64_t start_frame = posted_ns ? morns_audio_loop_frames() : 0;
    switch (ev->type) {
    case EVENT_EXEC_CODE_LINE:
        w_handle_exec_code_line(ev->exec_code_line.line);
        break;
    case EVENT_METRO:
        w_handle_metro(ev->metro.id, ev->metro.stage);
        break;
    case EVENT_CLOCK_RESUME:
        w_handle_clock_resume(ev->clock_resume.thread_id, ev->clock_resume.value);
        break;
    case EVENT_CLOCK_START:
        w_handle_clock_start();
        break;
    case EVENT_CLOCK_STOP:
        w_handle_clock_stop();
        break;
    case EVENT_KEY:
        w_handle_key(ev->key.n, ev->key.val);
        break;
    case EVENT_ENC:
        w_handle_enc(ev->enc.n, ev->enc.delta);
        break;
    case EVENT_BATTERY:
        w_handle_battery(ev->battery.percent, ev->battery.current);
        break;
    case EVENT_POWER:
        w_handle_power(ev->power.present);
        break;
    case EVENT_STAT:
        w_handle_stat(ev->stat.disk, ev->stat.temp, ev->stat.cpu, ev->stat.cpu1, ev->stat.cpu2,
                      ev->stat.cpu3, ev->stat.cpu4);
        break;
    case EVENT_MONOME_ADD:
        w_handle_monome_add(ev->monome_add.dev);
        break;
    case EVENT_MONOME_REMOVE:
        w_handle_monome_remove(ev->monome_remove.id);
        break;
    case EVENT_GRID_KEY:
        w_handle_grid_key(ev->grid_key.id, ev->grid_key.x, ev->grid_key.y, ev->grid_key.state);
        break;
    case EVENT_GRID_TILT:
        w_handle_grid_tilt(ev->grid_tilt.id, ev->grid_tilt.sensor, ev->grid_tilt.x, ev->grid_tilt.y,
                           ev->grid_tilt.z);
        break;
    case EVENT_ARC_ENCODER_DELTA:
        w_handle_arc_encoder_delta(ev->arc_encoder_delta.id, ev->arc_encoder_delta.number,
                                   ev->arc_encoder_delta.delta);
        break;
    case EVENT_ARC_ENCODER_KEY:
        w_handle_arc_encoder_key(ev->arc_encoder_key.id, ev->arc_encoder_key.number,
                                 ev->arc_encoder_key.state);
        break;
    case EVENT_HID_ADD:
        w_handle_hid_add(ev->hid_add.dev);
        break;
    case EVENT_HID_REMOVE:
        w_handle_hid_remove(ev->hid_remove.id);
        break;
    case EVENT_HID_EVENT:
        w_handle_hid_event(ev->hid_event.id, ev->hid_event.type, ev->hid_event.code,
                           ev->hid_event.value);
        break;
    case EVENT_MIDI_ADD:
        w_handle_midi_add(ev->midi_add.dev);
        break;
    case EVENT_MIDI_REMOVE:
        w_handle_midi_remove(ev->midi_remove.id);
        break;
    case EVENT_MIDI_EVENT:
        w_handle_midi_event(ev->midi_event.id, ev->midi_event.data, ev->midi_event.nbytes);
        break;
    case EVENT_OSC:
        w_handle_osc_event(ev->osc_event.from_host, ev->osc_event.from_port, ev->osc_event.path,
                           ev->osc_event.msg);
        break;
    case EVENT_ENGINE_REPORT:
        handle_engine_report();
        break;
    case EVENT_ENGINE_LOADED:
        w_handle_engine_loaded();
        break;
    case EVENT_POLL_VALUE:
        w_handle_poll_value(ev->poll_value.idx, ev->poll_value.value);
        break;
    case EVENT_POLL_DATA:
        w_handle_poll_data(ev->poll_data.idx, ev->poll_data.size, ev->poll_data.data);
        break;
    case EVENT_POLL_IO_LEVELS:
        w_handle_poll_io_levels(ev->poll_io_levels.value.bytes);
        break;
    case EVENT_POLL_SOFTCUT_PHASE:
        w_handle_poll_softcut_phase(ev->softcut_phase.idx, ev->softcut_phase.value);
        break;
    case EVENT_TAPE_STATUS:
        w_handle_tape_status(ev->tape_status.play_state, ev->tape_status.play_pos_s,
                             ev->tape_status.play_len_s, ev->tape_status.rec_state,
                             ev->tape_status.rec_pos_s, ev->tape_status.loop_enabled);
        break;
    case EVENT_TAPE_PLAY_FILE:
        w_handle_tape_play_file(ev->tape_file.path);
        break;
    case EVENT_TAPE_RECORD_FILE:
        w_handle_tape_rec_file(ev->tape_file.path);
        break;
    case EVENT_TAPE_PLAY_CLOSE:
        w_handle_tape_play_file(NULL);
        break;
    case EVENT_TAPE_RECORD_CLOSE:
        w_handle_tape_rec_file(NULL);
        break;
    case EVENT_STARTUP_READY_OK:
        w_handle_startup_ready_ok();
        break;
    case EVENT_STARTUP_READY_TIMEOUT:
        w_handle_startup_ready_timeout();
        break;
    case EVENT_SYSTEM_CMD:
        w_handle_system_cmd(ev->system_cmd.capture);
        break;
    case EVENT_QUIT:
        quit = true;
        break;
    case EVENT_CROW_ADD:
        w_handle_crow_add(ev->crow_add.dev);
        break;
    case EVENT_CROW_REMOVE:
        w_handle_crow_remove(ev->crow_remove.id);
        break;
    case EVENT_CROW_EVENT:
        w_handle_crow_event(ev->crow_event.dev, ev->crow_event.id);
        break;
    case EVENT_SOFTCUT_RENDER:
        w_handle_softcut_render(ev->softcut_render.idx, ev->softcut_render.sec_per_sample,
                                ev->softcut_render.start, ev->softcut_render.size,
                                ev->softcut_render.data);
        break;
    case EVENT_SOFTCUT_POSITION:
        w_handle_softcut_position(ev->softcut_position.idx, ev->softcut_position.pos);
        break;
    case EVENT_CUSTOM:
        w_handle_custom_weave(&(ev->custom));
        break;
    case EVENT_SCREEN_REFRESH:
        w_handle_screen_refresh();
        break;
    case EVENT_SERIAL_CONFIG:
        w_handle_serial_config(ev->serial_config.path, ev->serial_config.name,
                               ev->serial_config.vendor, ev->serial_config.model,
                               ev->serial_config.serial, ev->serial_config.interface);
        break;
    case EVENT_SERIAL_ADD:
        w_handle_serial_add(ev->serial_add.dev);
        break;
    case EVENT_SERIAL_REMOVE:
        w_handle_serial_remove(ev->serial_remove.id, ev->serial_remove.handler_id);
        break;
    case EVENT_SERIAL_EVENT:
        w_handle_serial_event(ev->serial_event.dev, ev->serial_event.id, ev->serial_event.data,
                              ev->serial_event.len);
        break;
    } /* switch */

    event_data_free(ev);
    if (posted_ns) {
        event_timing_record_at("dispatch", timed_type, posted_ns, start_ns, start_frame);
    }
}

//---------------------------------
//---- helpers

//--- reports
void handle_engine_report(void) {
    o_lock_descriptors();
    const char** p = o_get_engine_names();
    const int n = o_get_num_engines();
    w_handle_engine_report(p, n);
    o_unlock_descriptors();
}

void event_handle_pending(void) {
    union event_data* ev = NULL;
    uint64_t posted_ns = 0;
    char done = 0;
    while (!done) {
        pthread_mutex_lock(&evq.lock);
        if (evq.size > 0) {
            ev = evq_pop(&posted_ns);
        } else {
            done = 1;
            ev = NULL;
        }
        pthread_mutex_unlock(&evq.lock);
        if (ev != NULL) {
            handle_event(ev, posted_ns);
        }
    }
}
