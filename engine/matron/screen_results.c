// morns: copy of norns v2.9.4 matron/src/screen_results.c. Change: the
// unnamed sem_init semaphore (ENOSYS on macOS, so screen.text_extents and
// screen.peek read NULL and crash) is a mutex + cond var with a post count
// (DESIGN §5.4, Sync row; ticket #113).
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "events.h"
#include "screen_results.h"

// instead of a queue, we just have a single event here!
// i think for the moment it is enough,
// since only one blocking request can be in flight at a time
static union screen_results_data* results_data;
static pthread_mutex_t results_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t results_posted = PTHREAD_COND_INITIALIZER;
static int results_count; // posts not yet waited for

void screen_results_init() {
    results_data = NULL;
    pthread_mutex_lock(&results_lock);
    results_count = 0;
    pthread_mutex_unlock(&results_lock);
}

void screen_results_deinit() {
    screen_results_free();
}

void screen_results_wait() {
    pthread_mutex_lock(&results_lock);
    while (results_count == 0) {
        pthread_cond_wait(&results_posted, &results_lock);
    }
    results_count--;
    pthread_mutex_unlock(&results_lock);
}

void screen_results_post(union screen_results_data* data) {
    if (results_data != NULL) {
        // the old data hasn't been handled yet!
        // this shouldn't happen
        fprintf(stderr, "SYSTEM ERROR: screen_results_post: dropping unhandled results data!\n");
        screen_results_free();
    }
    results_data = data;
    pthread_mutex_lock(&results_lock);
    results_count++;
    pthread_cond_signal(&results_posted);
    pthread_mutex_unlock(&results_lock);
}

union screen_results_data* screen_results_data_new(screen_results_t type) {
    union screen_results_data* data = calloc(1, sizeof(union screen_results_data));
    data->type = type;
    return data;
}

// only ever frees the single item in the queue
void screen_results_free() {
    if (results_data != NULL) {
        switch (results_data->type) {
        case SCREEN_RESULTS_TEXT_EXTENTS:
            break;
        case SCREEN_RESULTS_CURRENT_POINT:
            break;
        case SCREEN_RESULTS_PEEK:
            free(results_data->peek.buf);
            break;
        case SCREEN_RESULTS_CONTEXT_NEW:
            break;
        case SCREEN_RESULTS_CONTEXT_GET_CURRENT:
            break;
        case SCREEN_RESULTS_SURFACE_GET_EXTENTS:
            break;
        }
        free(results_data);
        results_data = NULL;
    }
}

union screen_results_data* screen_results_get() {
    return results_data;
}