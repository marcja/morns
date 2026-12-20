/*
 * system_cmd.c
 *
 */
// morns: copy of norns v2.9.4 matron/src/system_cmd.c (ticket #116). Changes:
// system_cmd logs the command and rewrites its home paths
// (platform/shell.h) on the caller's thread, into a copy the worker owns and
// frees (upstream passed the Lua string itself to the worker thread). A
// command that is refused or cannot start posts an empty capture, so the Lua
// queue in norns.system_cmd moves on instead of staying busy.

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "events.h"
#include "platform/shell.h"

#if 1 // nice big buffers (allocated in worker thread)
static const size_t CMD_CAPTURE_BYTES = 8192 * 16;
static const size_t CMD_LINE_BYTES = 1024;

#else // test with stupid tiny buffers
static const size_t CMD_CAPTURE_BYTES = 128;
static const size_t CMD_LINE_BYTES = 64;
#endif

void* run_cmd(void*);

static void post_capture(const char* capture) {
    size_t len = strlen(capture) + 1;
    char* cap = malloc(len);
    if (cap == NULL) {
        return;
    }
    memcpy(cap, capture, len);
    union event_data* ev = event_data_new(EVENT_SYSTEM_CMD);
    // this will get freed when the event is handled
    ev->system_cmd.capture = cap;
    event_post(ev);
}

// extern def

void system_cmd(char* cmd) {
    pthread_t p;
    char* run = morns_shell_prepare(cmd);
    if (run == NULL) {
        post_capture("");
        return;
    }
    if (pthread_create(&p, NULL, run_cmd, run)) {
        fprintf(stderr, "system_cmd: error in pthread_create() \n");
        free(run);
        post_capture("");
        return;
    }
    // by default, a pthread is created in "joinable" state,
    // meaning it will retain its stack and other resources until joined.
    // we need to detach the thread, either manually (as below)
    // or by specificying the PTHREAD_CREATE_DETACHED attribute
    pthread_detach(p);
}

void* run_cmd(void* cmd) {
    const size_t CMD_LINE_CHARS = CMD_LINE_BYTES / sizeof(char);

    FILE* f = popen((char*)cmd, "r");
    free(cmd);
    if (f == NULL) {
        fprintf(stderr, "system_cmd: command failed\n");
        post_capture("");
        return NULL;
    }

    char* capture = (char*)malloc(CMD_CAPTURE_BYTES);
    capture[0] = '\0';

    char* line = (char*)malloc(CMD_LINE_BYTES);
    int capacity = CMD_CAPTURE_BYTES - 1;

    do {
        // "fgets() reads in at most one less than _size_ characters"
        // so `line` is always null-terminated after these next 2 calls:
        memset(line, '\0', CMD_LINE_BYTES);
        // stop on EOF....
        if (fgets(line, CMD_LINE_CHARS, f) == NULL) {
            break;
        }

        // we want to skip adding the line if it's incomplete,
        // cause that would bork later
        int len = strlen(line) * sizeof(char);
        if (capacity >= len) {
            // "if _src_ contains _n_ or more bytes,
            // strncat() writes _n+1_ bytes to _dest_"
            // which is why we initialize capacity with -1
            strncat(capture, line, capacity);
        }
        capacity -= len;
    } while (capacity > 0); // ... or, stop if buffer is full

    // just use memcpy and include the null terminator
    size_t len = strlen(capture) + 1;
    char* cap = malloc(len);
    memcpy(cap, capture, len);
    union event_data* ev = event_data_new(EVENT_SYSTEM_CMD);

    // this will get freed when the event is handled
    ev->system_cmd.capture = cap;
    event_post(ev);

    free(line);
    free(capture);
    pclose(f);

    return NULL;
}
