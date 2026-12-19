// morns: copy of norns v2.9.4 matron/src/main.c. Changes: the morns-engine CLI
// (platform/cli.h) replaces args_parse, the instance root is set up and backs the
// virtual home, and after startup the engine loads --script, runs its init() and exits
// (or keeps the event loop running for --exit-after seconds). Backends that
// morns does not have yet are stubs (platform/stubs.c). cleanup() no longer
// calls exit(0), so the exit status survives. After jack_client_init the audio
// loop starts (platform/time_source.h, writing <out>/audio.wav), and
// --duration bounds the run (ticket #111). SIGINT/SIGTERM end the run
// cleanly through EVENT_QUIT, and cleanup() stops the audio loop first.
// --inputs registers the input:morns io type with the file's events and
// starts it once init() has returned; the run's duration then counts from
// that moment (ticket #114, platform/inputs.h). --grid adds the virtual grid
// through device_list once startup has run, where upstream scans for devices
// (udev's device_monitor is a no-op stand-in), and frame 0 goes to it for
// grid.jsonl; there is no virtual MIDI device until M4 (ticket #122).
// After post-startup, --script loads only once startup is ready
// (EVENT_STARTUP_READY_OK; ticket #113), as norns loads its last script then.
// A Lua error in _startup, or a boot animation that ends without a ready
// event, exits 1 instead of waiting forever or resuming a saved script (#165).
// The screen:morns io type is the display: it goes on the io queue before
// config_init, writes <out>/png/<frame>.png every --png-every ms and
// <out>/screen-final.png at exit (ticket #113, platform/screen_morns.h); the
// screen event thread draws with cairo (screen_events_init, as upstream).
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#include "devices/virtual_grid.h"
#include "platform/bench_rt.h"
#include "platform/cli.h"
#include "platform/compat_log.h"
#include "platform/home.h"
#include "platform/inputs.h"
#include "platform/screen_morns.h"
#include "platform/time_source.h"
#include "platform/wav_writer.h"
#include "rt/audio_loop.h"

void print_version(void);

void cleanup(void) {
    // morns: stop the audio loop and finish audio.wav before anything else.
    jack_client_deinit();
    morns_wav_writer_stop();
    dev_monitor_deinit();
    osc_deinit();
    o_deinit();
    w_deinit();
    morns_virtual_grid_close();

    // morns: draw what is queued, stop the screen thread, then destroy the
    // screen io (screen-final.png) with nothing painting into it (#113).
    screen_events_deinit();
    config_deinit();
    i2c_deinit();
    battery_deinit();
    stat_deinit();
    ssd1322_deinit();
    screen_results_deinit();
    morns_compat_log_close();
    fprintf(stderr, "matron shutdown complete\n");
}

// --exit-after: post EVENT_QUIT once the given wall-clock seconds have passed
// on the monotonic clock. The value is copied here at thread start, so the
// thread never reads main's stack.
static double g_exit_after;

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void* exit_after_thread(void* arg) {
    (void)arg;
    const double deadline = monotonic_seconds() + g_exit_after;
    for (double left = g_exit_after; left > 0; left = deadline - monotonic_seconds()) {
        struct timespec ts = {(time_t)left, (long)((left - (double)(time_t)left) * 1e9)};
        nanosleep(&ts, NULL); // EINTR or early return: the loop re-checks the deadline
    }
    event_post(event_data_new(EVENT_QUIT));
    return NULL;
}

// SIGINT/SIGTERM: main() blocks both before any thread exists, so every
// thread inherits the mask and only this thread takes them, with sigwait.
// event_post is not async-signal-safe; here it runs on a normal thread. The
// first signal ends the run cleanly (audio.wav gets its header) and main
// returns 128 + the signal, so a cut-off run never looks completed; a second
// one exits at once.
static sigset_t g_quit_signals;
static atomic_int g_quit_signal; // the first SIGINT/SIGTERM, or 0

static void* signal_thread(void* arg) {
    (void)arg;
    int sig = 0;
    if (sigwait(&g_quit_signals, &sig) != 0)
        return NULL;
    atomic_store(&g_quit_signal, sig);
    event_post(event_data_new(EVENT_QUIT));
    if (sigwait(&g_quit_signals, &sig) == 0)
        _exit(128 + sig);
    return NULL;
}

static int start_signal_thread(void) {
    sigemptyset(&g_quit_signals);
    sigaddset(&g_quit_signals, SIGINT);
    sigaddset(&g_quit_signals, SIGTERM);
    int err = pthread_sigmask(SIG_BLOCK, &g_quit_signals, NULL);
    pthread_t t;
    if (!err)
        err = pthread_create(&t, NULL, signal_thread, NULL);
    if (err) {
        fprintf(stderr, "morns-engine: cannot handle SIGINT/SIGTERM: %s\n", strerror(err));
        return -1;
    }
    pthread_detach(t);
    return 0;
}

// events.c: set when EVENT_QUIT has been handled.
extern bool quit;

// Cut off by a signal: 128 + the signal, once cleanup() (atexit) has run.
static int quit_status(void) {
    int sig = atomic_load(&g_quit_signal);
    return sig ? 128 + sig : 0;
}

// Handles events until startup_status ok or timeout has run, so the boot
// animation (hello.c) no longer draws. An EVENT_QUIT meanwhile (a signal or a
// --duration shorter than the boot) does not cut the wait short: the caller
// then skips the script, and nothing else draws while the screen io is torn
// down. hello.c bounds the wait itself (its timeout counts 2400 ticks of a
// 5 ms sleep plus drawing, then fades out) and posts the ready event as it
// ends. Returns 0 once ready (ok or timeout), or -1 if the boot animation is
// not running and posted nothing, so no ready event can come (#165).
static int wait_startup_ready(void) {
    for (;;) {
        // Read before handling events: hello.c posts its event, then clears
        // the flag, so an event posted by then is handled below.
        int active = norns_hello_active();
        event_handle_pending();
        int ready = w_morns_startup_ready();
        if (ready) {
            if (ready == 2)
                fprintf(stderr, "morns-engine: startup timed out\n");
            return 0;
        }
        if (!active)
            return -1;
        struct timespec ts = {0, 1000000}; // 1 ms
        nanosleep(&ts, NULL);
    }
}

// morns: <out>/run.json, facts about the run a test cannot derive from the
// other outputs (ticket #123): init_frame is the audio-loop frame that is
// frame 0 of --inputs and --in-wav, so audio.wav holds init_frame +
// duration frames. Written once init() has returned; tmp + rename.
static int write_run_json(const char* out, int64_t init_frame) {
    char path[1024], tmp[1040];
    snprintf(path, sizeof path, "%s/run.json", out);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = fopen(tmp, "w");
    int bad = !f;
    if (f) {
        bad = fprintf(f, "{\"init_frame\":%lld,\"sample_rate\":%d}\n", (long long)init_frame,
                      (int)MORNS_AUDIO_RATE) < 0;
        bad = (fclose(f) != 0) || bad;
    }
    if (bad || rename(tmp, path) != 0) {
        fprintf(stderr, "morns-engine: cannot write %s: %s\n", path, strerror(errno));
        return 1;
    }
    return 0;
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
    // --bench-rt (#126): the bench rt suite's mode, no script or Lua.
    if (cli.bench_rt)
        return morns_bench_rt_run(&cli);
    // --inputs: an invalid file exits 2 before anything starts, as drive.py.
    // duration_frames bounds the run unless --duration is given.
    static struct morns_inputs inputs;
    if (cli.inputs) {
        char err[512];
        if (morns_inputs_load(cli.inputs, &inputs, err, sizeof err)) {
            fprintf(stderr, "morns-engine: %s\n", err);
            return 2;
        }
        if (cli.duration < 0)
            cli.duration = (double)inputs.duration_frames / inputs.sample_rate;
    }
    if (start_signal_thread())
        return 1;

    // The instance root backs the virtual norns home (#115): the environ gets
    // HOME=<real root>, the interposed getenv("HOME") the virtual home.
    int home_rc = home_init(cli.root);
    if (home_rc) {
        fprintf(stderr, "morns-engine: instance root setup failed: %s\n", cli.root);
        return home_rc == -2 ? 2 : 1; // -2: an unusable root, a usage error (#116)
    }
    cli.root = home_real_root();
    // Lua loads the script by its virtual path, so norns.state is as on norns.
    if (home_script_path(cli.script_arg, cli.script, cli.script, sizeof cli.script)) {
        fprintf(stderr, "morns-engine: script path too long: %s\n", cli.script_arg);
        return 1;
    }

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
    if (cli.grid && morns_virtual_grid_enable(cli.out))
        return 1;

    print_version();
    init_platform();
    printf("platform: %s (%d)\n", platform_name(), platform());

    events_init(); // <-- must come first!
    if (cli.inputs) {
        // input:morns goes on the io queue ahead of matronrc's devices;
        // config_init sets it up (its thread waits for init() to return).
        if (morns_input_morns_register(&inputs, cli.out)) {
            fprintf(stderr, "morns-engine: cannot create input:morns\n");
            return 1;
        }
    }
    // The display: screen.c binds and paints it (screen_init in config_init).
    if (morns_screen_morns_register(cli.out, cli.png_every_ms)) {
        fprintf(stderr, "morns-engine: cannot create screen:morns\n");
        return 1;
    }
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
    // morns: start the audio loop (the M1 stand-in for the idle ticker, ADR
    // 0025), so the sample counter runs from here on, init() included.
    // Reset with no producer or consumer running; the writer turns the ring
    // on before the first block runs.
    morns_audio_loop_reset();
    if (cli.out) {
        char wav_path[1024];
        snprintf(wav_path, sizeof wav_path, "%s/audio.wav", cli.out);
        if (morns_wav_writer_start(wav_path))
            return 1;
    }
    // --inputs: the duration counts from init done, frame 0 of the file.
    if (cli.inputs)
        morns_time_source_limit_from_init();
    if (morns_time_source_start(cli.duration, cli.fast)) {
        morns_wav_writer_stop();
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
    // morns: no virtual MIDI device until M4 (dev_midi_virtual_init is a stub).
    // dev_list_add(DEV_TYPE_MIDI_VIRTUAL, NULL, "virtual", NULL);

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
    if (w_startup()) {
        // A Lua error in _startup (shown above): startup can never be ready
        // as morns needs (before start_audio the boot animation never runs;
        // after it the overlay's startup_status handlers are not installed,
        // so the upstream ok would resume a saved script). Let a running boot
        // animation end first, handling no events, so nothing draws while
        // the screen io is torn down (#165).
        while (norns_hello_active()) {
            struct timespec ts = {0, 1000000}; // 1 ms
            nanosleep(&ts, NULL);
        }
        fprintf(stderr, "morns-engine: startup failed (a Lua error in _startup); %s not loaded\n",
                cli.script);
        return quit_status() ? quit_status() : 1;
    }

    // scan for connected input devices
    fprintf(stderr, "scanning devices...\n");
    dev_monitor_scan();
    // morns: --grid, the virtual grid (dev_monome_init frees and replaces the name).
    if (cli.grid)
        dev_list_add(DEV_TYPE_MONOME, MORNS_VIRTUAL_GRID_PATH, strdup("virtual grid"), NULL);

    // handle all resulting events, then run "post-startup"
    fprintf(stderr, "handling pending events...\n");
    event_handle_pending();

    fprintf(stderr, "running post-startup...\n");
    w_post_startup();

    printf("morns-engine: ready\n");
    fflush(stdout);

    // As on norns, the script loads once startup is ready: the oracle stub
    // answers /ready at once, the boot animation (hello.c) fades out and
    // posts EVENT_STARTUP_READY_OK; the overlay's startup_status.ok does not
    // resume a saved script (#113). hello.c's 12 s timeout bounds the wait.
    if (wait_startup_ready()) {
        if (quit_status())
            return quit_status();
        fprintf(stderr,
                "morns-engine: startup failed: the boot animation ended with no ready "
                "event; %s not loaded\n",
                cli.script);
        return 1;
    }
    if (quit) {
        // Ended before startup was ready: the script did not run (exit 3, or
        // 128 + the signal); screen-final.png is the blank screen the boot
        // animation leaves.
        fprintf(stderr, "morns-engine: the run ended before startup was ready; %s not loaded\n",
                cli.script);
        return quit_status() ? quit_status() : 3;
    }

    // Load the script; the engine-loaded event it triggers runs init().
    if (w_morns_load_script(cli.script))
        return 1;
    event_handle_pending();
    // Frame 0 of --inputs: the first block boundary after init() returned.
    // The counter still reads the boundary the current block started from,
    // so an event at frame 0 gets a whole block to reach its handler, as
    // every later event does, instead of whatever is left of this one.
    const int64_t init_frame = morns_audio_loop_frames() + MORNS_AUDIO_BLOCK;
    // Inputs first: --fast must see the first event's due frame before it
    // runs unpaced.
    morns_virtual_grid_set_frame0(init_frame);
    // --in-wav (#119) starts at the same frame 0, before --fast runs unpaced.
    morns_audio_loop_set_input_start(init_frame);
    if (cli.inputs)
        morns_input_morns_start(init_frame);
    morns_time_source_init_done(init_frame); // --fast: unpaced from here on
    int status = w_morns_init_status();
    if (status != 1) {
        fprintf(stderr, "morns-engine: %s: %s\n", cli.script,
                status == 0 ? "init() failed" : "script did not load");
        return 1;
    }
    if (cli.out && write_run_json(cli.out, init_frame))
        return 1;
    printf("morns-engine: init done %s\n", cli.script);
    fflush(stdout);

    // --duration alone runs until the audio loop has run that long (it posts
    // EVENT_QUIT); with --exit-after too, whichever comes first ends the run.
    if (cli.exit_after >= 0 || cli.duration >= 0) {
        g_exit_after = cli.exit_after;
        if (cli.exit_after >= 0) {
            pthread_t t;
            int err = pthread_create(&t, NULL, exit_after_thread, NULL);
            if (err) {
                fprintf(stderr, "morns-engine: cannot start --exit-after thread: %s\n",
                        strerror(err));
                return 1;
            }
            pthread_detach(t);
        }
        event_loop();
    }
    // Cut off by a signal: report it once cleanup() (atexit) has finished.
    return quit_status();
}

void print_version(void) {
    printf("MATRON\n");
    printf("norns version: %d.%d.%d\n", VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    printf("git hash: %s\n\n", VERSION_HASH);
}
