// morns: copy of norns v2.9.4 matron/src/main.c. Changes: the morns-engine CLI
// (platform/cli.h) replaces args_parse, the instance root is set up and used as
// HOME, and after startup the engine loads --script, runs its init() and exits
// (or keeps the event loop running for --exit-after seconds). Backends that
// morns does not have yet are stubs (platform/stubs.c). cleanup() no longer
// calls exit(0), so the exit status survives.
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "args.h"
#include "battery.h"
#include "clock.h"
#include "clocks/clock_crow.h"
#include "clocks/clock_internal.h"
#include "clocks/clock_link.h"
#include "clocks/clock_midi.h"
#include "clocks/clock_scheduler.h"
#include "config.h"
#include "device.h"
#include "device_hid.h"
#include "device_list.h"
#include "device_midi.h"
#include "device_monitor.h"
#include "device_monome.h"
#include "events.h"
#include "hardware/screen/ssd1322.h"
#include "hello.h"
#include "i2c.h"
#include "input.h"
#include "jack_client.h"
#include "metro.h"
#include "osc.h"
#include "platform.h"
#include "screen.h"
#include "screen_events.h"
#include "screen_results.h"
#include "stat.h"

#include "oracle.h"
#include "weaver.h"

#include "platform/cli.h"
#include "platform/compat_log.h"
#include "platform/root_setup.h"

void print_version(void);

void cleanup(void) {
    dev_monitor_deinit();
    osc_deinit();
    o_deinit();
    w_deinit();

    config_deinit();
    i2c_deinit();
    battery_deinit();
    stat_deinit();
    jack_client_deinit();
    ssd1322_deinit();
    screen_results_deinit();
    morns_compat_log_close();
    fprintf(stderr, "matron shutdown complete\n");
}

// --exit-after: post EVENT_QUIT after the given wall-clock seconds.
static void* exit_after_thread(void* arg) {
    double s = *(const double*)arg;
    struct timespec ts = {(time_t)s, (long)((s - (double)(time_t)s) * 1e9)};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
    event_post(event_data_new(EVENT_QUIT));
    return NULL;
}

static int make_dir(const char* path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST)
        return 0;
    perror(path);
    return -1;
}

int main(int argc, char** argv) {
    struct morns_cli cli;
    int rc = morns_cli_parse(&cli, argc, argv);
    if (rc)
        return rc;

    if (morns_root_setup(cli.root, MORNS_REPO_DIR)) {
        fprintf(stderr, "morns-engine: instance root setup failed: %s\n", cli.root);
        return 1;
    }
    // Until path translation (#115), Lua sees the instance root as HOME.
    setenv("HOME", cli.root, 1);

    char compat_path[1024];
    const char* compat = cli.compat_log;
    if (cli.out) {
        if (make_dir(cli.out))
            return 1;
        if (!compat) {
            snprintf(compat_path, sizeof compat_path, "%s/compat.jsonl", cli.out);
            compat = compat_path;
        }
    }
    if (morns_compat_log_open(compat))
        return 1;

    print_version();
    init_platform();
    printf("platform: %s (%d)\n", platform_name(), platform());

    events_init(); // <-- must come first!
    if (config_init()) {
        fprintf(stderr, "configuration failed\n");
        return 1;
    }

    metros_init();

    battery_init();
    stat_init();
    osc_init();
    ssd1322_init();
    if (jack_client_init()) {
        fprintf(stderr, "audio system fail.\n");
        return 1;
    }
    clock_init();
    clock_internal_init();
    clock_midi_init();
    clock_crow_init();
#if HAVE_ABLETON_LINK
    clock_link_init();
    clock_link_start();
#endif
    clock_scheduler_init();

    fprintf(stderr, "init oracle...\n");
    o_init(); // oracle (audio)

    fprintf(stderr, "init weaver...\n");
    w_init(); // weaver (scripting)

    dev_list_init();
    dev_list_add(DEV_TYPE_MIDI_VIRTUAL, NULL, "virtual", NULL);

    fprintf(stderr, "init dev_monitor...\n");
    dev_monitor_init();

    // start listening for screen events
    screen_results_init();
    screen_events_init();

    // now is a good time to set our cleanup
    fprintf(stderr, "setting cleanup...\n");
    atexit(cleanup);

    fprintf(stderr, "init input...\n");
    // start reading input to interpreter
    input_init();

    i2c_init();

    fprintf(stderr, "running startup...\n");
    // i/o subsystems are ready; run user startup routine
    w_startup();

    // scan for connected input devices
    fprintf(stderr, "scanning devices...\n");
    dev_monitor_scan();

    // handle all resulting events, then run "post-startup"
    fprintf(stderr, "handling pending events...\n");
    event_handle_pending();

    fprintf(stderr, "running post-startup...\n");
    w_post_startup();

    printf("morns-engine: ready\n");
    fflush(stdout);

    // Load the script; the engine-loaded event it triggers runs init().
    if (w_morns_load_script(cli.script))
        return 1;
    event_handle_pending();
    int status = w_morns_init_status();
    if (status != 1) {
        fprintf(stderr, "morns-engine: %s: %s\n", cli.script,
                status == 0 ? "init() failed" : "script did not load");
        return 1;
    }
    printf("morns-engine: init done %s\n", cli.script);
    fflush(stdout);

    if (cli.exit_after >= 0) {
        pthread_t t;
        pthread_create(&t, NULL, exit_after_thread, &cli.exit_after);
        pthread_detach(t);
        event_loop();
    }
    return 0;
}

void print_version(void) {
    printf("MATRON\n");
    printf("norns version: %d.%d.%d\n", VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    printf("git hash: %s\n\n", VERSION_HASH);
}
