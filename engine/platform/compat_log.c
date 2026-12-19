// Compat log writer; see compat_log.h.
#include "platform/compat_log.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static FILE* g_file; // NULL: write to stderr with a "compat: " prefix
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

int morns_compat_log_open(const char* path) {
    if (!path)
        return 0;
    // Truncate, then append: child processes (shims/bin/sudo, #116) append
    // records to the same file through MORNS_COMPAT_LOG, and O_APPEND keeps
    // each whole line.
    FILE* f = fopen(path, "w");
    if (f)
        fclose(f);
    g_file = f ? fopen(path, "a") : NULL;
    if (!g_file) {
        perror(path);
        return -1;
    }
    if (setenv("MORNS_COMPAT_LOG", path, 1)) {
        perror("MORNS_COMPAT_LOG");
        return -1;
    }
    return 0;
}

void morns_compat_log_close(void) {
    pthread_mutex_lock(&g_lock);
    if (g_file)
        fclose(g_file);
    g_file = NULL;
    pthread_mutex_unlock(&g_lock);
}

static void put_json_string(FILE* f, const char* s) {
    fputc('"', f);
    for (const unsigned char* p = (const unsigned char*)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"':
            fputs("\\\"", f);
            break;
        case '\\':
            fputs("\\\\", f);
            break;
        case '\n':
            fputs("\\n", f);
            break;
        case '\r':
            fputs("\\r", f);
            break;
        case '\t':
            fputs("\\t", f);
            break;
        default:
            if (*p < 0x20)
                fprintf(f, "\\u%04x", *p);
            else
                fputc(*p, f);
        }
    }
    fputc('"', f);
}

void morns_compat_log(const char* category, const char* detail) {
    pthread_mutex_lock(&g_lock);
    FILE* f = g_file ? g_file : stderr;
    if (!g_file)
        fputs("compat: ", f);
    fputs("{\"category\":", f);
    put_json_string(f, category);
    fputs(",\"detail\":", f);
    put_json_string(f, detail);
    fputs(",\"frame\":0}\n", f);
    fflush(f);
    pthread_mutex_unlock(&g_lock);
}
