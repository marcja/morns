// Engine logging to stderr; see log.h.
#include "platform/log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void morns_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("morns-engine: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

// Names already reported. Stub names are string literals, so pointers suffice
// for the fast path; strcmp catches the same name from two call sites.
#define MAX_STUBS 512
static const char* g_seen[MAX_STUBS];
static int g_nseen;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

void morns_stub_once(const char* name) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nseen; i++) {
        if (g_seen[i] == name || strcmp(g_seen[i], name) == 0) {
            pthread_mutex_unlock(&g_lock);
            return;
        }
    }
    if (g_nseen < MAX_STUBS)
        g_seen[g_nseen++] = name;
    pthread_mutex_unlock(&g_lock);
    fprintf(stderr, "stub: %s\n", name);
}
