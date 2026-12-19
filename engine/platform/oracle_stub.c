// The engine paths of matron's oracle (norns v2.9.4 matron/src/oracle.c) for
// M1, where there is no SuperCollider host (ticket #118, ADR 0033).
//
// Upstream sends /report/engines and /engine/load/name to crone over OSC and
// its OSC thread turns the replies into events: /report/engines/end posts
// EVENT_ENGINE_REPORT, and the ends of the command and poll reports post
// EVENT_ENGINE_LOADED (test_engine_load_done). Here the replies are made at
// once, with the same events: the engine report lists no engines (so
// Engine.load accepts any name, lua/core/engine.lua), and every load reports
// 0 commands and the 8 system polls (#121), so Engine.load still calls
// init(). On norns every engine, None included, reports CroneAudioContext's
// system polls (amp_in_l, ...: sc/core/CroneAudioContext.sc initPolls) ahead
// of its own, so poll.set('amp_in_l') works with no engine; platform/polls.c
// serves them. Undefined engine.<cmd> calls are no-ops logged by
// overlay/lua/core/engine.lua.
//
// This file owns o_init, o_deinit, the engine paths and the poll
// descriptors. The mixer, softcut and poll paths are in oracle_mixer.c,
// oracle_softcut.c and polls.c; tape stays in stubs.c. Real engine loading
// is M2.
//
// No engine ever loads, so the coverage report counts these as stubs (none
// calls STUB(: they do what M1 needs on purpose, without logging "stub:").
// @morns stubbed _norns.report_engines
// @morns stubbed _norns.load_engine
// @morns stubbed _norns.free_engine
// @morns stubbed _norns.send_command
#include <pthread.h>
#include <stddef.h>
#include <string.h>

#include "event_types.h"
#include "events.h"
#include "oracle.h"

#include "platform/compat_log.h"
#include "platform/polls.h"

// Upstream's descriptor capacity. The command count stays 0, but weaver's
// _send_command indexes o_get_commands() without a bounds check, so the
// arrays exist (all NULL) and an index below this reads a NULL command
// ("null format/command string") rather than a wild pointer.
#define MAX_NUM_DESC 1024

static char* engine_names[MAX_NUM_DESC];
static struct engine_command commands[MAX_NUM_DESC];
static struct engine_poll polls[MAX_NUM_DESC];
static int num_engines = 0;
static int num_commands = 0;
static int num_polls = 0;
static pthread_mutex_t desc_lock = PTHREAD_MUTEX_INITIALIZER;

// The poll report every load sends: the system polls, all values, at the
// indices polls.c serves them under. Caller holds the descriptor lock.
static void set_system_polls(void) {
    for (int i = 0; i < MORNS_NUM_SYSTEM_POLLS; ++i) {
        polls[i].name = (char*)morns_system_poll_names[i];
        polls[i].type = POLL_TYPE_VALUE;
    }
    num_polls = MORNS_NUM_SYSTEM_POLLS;
}

//--- init
void o_init(void) {
    o_lock_descriptors();
    memset(engine_names, 0, sizeof engine_names);
    memset(commands, 0, sizeof commands);
    memset(polls, 0, sizeof polls);
    num_engines = 0;
    num_commands = 0;
    num_polls = 0;
    o_unlock_descriptors();
}

// Upstream sends /engine/kill and stops its OSC server; there is neither.
// The poll thread stops here, before matron's event loop goes away.
void o_deinit(void) {
    morns_polls_deinit();
}

//--- descriptors
int o_get_num_engines(void) {
    return num_engines;
}

int o_get_num_commands(void) {
    return num_commands;
}

int o_get_num_polls(void) {
    return num_polls;
}

const char** o_get_engine_names(void) {
    return (const char**)engine_names;
}

const struct engine_command* o_get_commands(void) {
    return (const struct engine_command*)commands;
}

const struct engine_poll* o_get_polls(void) {
    return (const struct engine_poll*)polls;
}

void o_lock_descriptors(void) {
    pthread_mutex_lock(&desc_lock);
}

void o_unlock_descriptors(void) {
    pthread_mutex_unlock(&desc_lock);
}

//--- transmission to the audio engine

// The /report/engines reply: no engines (num_engines stays 0).
void o_request_engine_report(void) {
    event_post(event_data_new(EVENT_ENGINE_REPORT));
}

// The /engine/load/name reply: 0 commands and the system polls, then loaded. Asking
// for a real engine (anything but "None", which Script.run loads for a
// script without engine.name) is logged once per load as engine-unavailable.
void o_load_engine(const char* name) {
    if (name != NULL && strcmp(name, "None") != 0) {
        morns_compat_log("engine-unavailable", name);
    }
    o_lock_descriptors();
    set_system_polls();
    o_unlock_descriptors();
    event_post(event_data_new(EVENT_ENGINE_LOADED));
}

void o_free_engine(void) {}

// Unreachable while no engine reports commands (_send_command fails first on
// the NULL descriptor); kept as a no-op for the link.
void o_send_command(const char* name, lo_message msg) {
    (void)name;
    (void)msg;
}
