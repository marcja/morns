// morns-engine command line parsing; see cli.h for the flags.
#include "platform/cli.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sndfile.h>

#include "platform/bench_rt.h"
#include "rt/audio_loop.h"

static struct morns_cli g_cli;

const struct morns_cli* morns_cli(void) {
    return &g_cli;
}

static int usage(const char* msg, const char* arg) {
    fprintf(stderr, "morns-engine: %s%s%s\n", msg, arg ? ": " : "", arg ? arg : "");
    fprintf(
        stderr,
        "usage: morns-engine --headless --root <dir> --script <name|path> [--out <dir>]\n"
        "                    [--exit-after <s>] [--compat-log <path>] [--duration <s>] [--fast]\n"
        "                    [--inputs <file>] [--grid] [--png-every <ms>] [--in-wav <path>]\n"
        "                    [--timing]\n"
        "       morns-engine --bench-rt idle|softcut6|mixfx|all [--duration <s>] [--out <dir>]\n");
    return 2;
}

static bool ends_with(const char* s, const char* suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

// A bare name resolves as norns does: <root>/dust/code/<name>/<name>.lua.
static int resolve_script(struct morns_cli* c) {
    const char* s = c->script_arg;
    int n;
    if (ends_with(s, ".lua")) {
        // norns treats a relative path as relative to dust/; we use the cwd.
        char cwd[1024];
        if (s[0] == '/' || !getcwd(cwd, sizeof cwd)) {
            n = snprintf(c->script, sizeof c->script, "%s", s);
        } else {
            n = snprintf(c->script, sizeof c->script, "%s/%s", cwd, s);
        }
    } else if (*s != '\0' && strchr(s, '/') == NULL && strchr(s, '.') == NULL) {
        n = snprintf(c->script, sizeof c->script, "%s/dust/code/%s/%s.lua", c->root, s, s);
    } else {
        return usage("--script must be a .lua path or a bare script name", s);
    }
    if (n < 0 || (size_t)n >= sizeof c->script) {
        return usage("--script path too long", s);
    }
    return 0;
}

// --png-every: whole milliseconds in [1, 3600000] (one hour).
static bool parse_ms(const char* v, int* out) {
    char* end = NULL;
    long ms = strtol(v, &end, 10);
    if (end == v || *end != '\0' || ms < 1 || ms > 3600000)
        return false;
    *out = (int)ms;
    return true;
}

// Seconds for --exit-after and --duration: finite and in [0, 1e9] (~31
// years), so they fit a timespec and a 64-bit frame count.
static bool parse_seconds(const char* v, double* out) {
    char* end = NULL;
    *out = strtod(v, &end);
    return end != v && *end == '\0' && isfinite(*out) && *out >= 0 && *out <= 1e9;
}

// --in-wav: reads the whole file into planar buffers (kept for the life of
// the process) and hands them to the audio loop. 48 kHz only; mono feeds
// both inputs, a file with more than two channels its first two.
static int load_in_wav(struct morns_cli* c) {
    SF_INFO info;
    memset(&info, 0, sizeof info);
    SNDFILE* f = sf_open(c->in_wav, SFM_READ, &info);
    if (!f)
        return usage("--in-wav: cannot open", c->in_wav);
    if (info.samplerate != 48000 || info.channels < 1 || info.frames < 0) {
        sf_close(f);
        return usage("--in-wav must be a 48 kHz sound file", c->in_wav);
    }
    const sf_count_t n = info.frames;
    const int ch = info.channels;
    float* inter = malloc((size_t)(n > 0 ? n : 1) * (size_t)ch * sizeof(float));
    float* left = malloc((size_t)(n > 0 ? n : 1) * sizeof(float));
    float* right = ch > 1 ? malloc((size_t)(n > 0 ? n : 1) * sizeof(float)) : left;
    if (!inter || !left || !right) {
        sf_close(f);
        fprintf(stderr, "morns-engine: --in-wav: out of memory\n");
        return 2;
    }
    const sf_count_t got = sf_readf_float(f, inter, n);
    sf_close(f);
    for (sf_count_t i = 0; i < got; i++) {
        left[i] = inter[i * ch];
        if (ch > 1)
            right[i] = inter[i * ch + 1];
    }
    free(inter);
    c->in_wav_frames = (long long)got;
    morns_audio_loop_set_input(left, right, (int64_t)got);
    return 0;
}

int morns_cli_parse(struct morns_cli* c, int argc, char** argv) {
    memset(c, 0, sizeof *c);
    c->exit_after = -1.0;
    c->duration = -1.0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (strcmp(a, "--headless") == 0) {
            c->headless = true;
            continue;
        }
        if (strcmp(a, "--fast") == 0) {
            c->fast = true;
            continue;
        }
        if (strcmp(a, "--grid") == 0) {
            c->grid = true;
            continue;
        }
        if (strcmp(a, "--timing") == 0) {
            c->timing = true;
            continue;
        }
        double* secs = NULL;
        const char** dst = NULL;
        if (strcmp(a, "--root") == 0)
            dst = &c->root;
        else if (strcmp(a, "--script") == 0)
            dst = &c->script_arg;
        else if (strcmp(a, "--out") == 0)
            dst = &c->out;
        else if (strcmp(a, "--compat-log") == 0)
            dst = &c->compat_log;
        else if (strcmp(a, "--inputs") == 0)
            dst = &c->inputs;
        else if (strcmp(a, "--in-wav") == 0)
            dst = &c->in_wav;
        else if (strcmp(a, "--bench-rt") == 0)
            dst = &c->bench_rt;
        else if (strcmp(a, "--exit-after") == 0)
            secs = &c->exit_after;
        else if (strcmp(a, "--duration") == 0)
            secs = &c->duration;
        else if (strcmp(a, "--png-every") == 0) {
            if (i + 1 >= argc)
                return usage("missing value for", a);
            if (!parse_ms(argv[++i], &c->png_every_ms))
                return usage("--png-every needs whole milliseconds in [1, 3600000]", argv[i]);
            continue;
        } else
            return usage("unknown argument", a);
        if (i + 1 >= argc)
            return usage("missing value for", a);
        const char* v = argv[++i];
        if (dst) {
            *dst = v;
            continue;
        }
        if (!parse_seconds(v, secs))
            return usage(secs == &c->duration ? "--duration needs finite seconds in [0, 1e9]"
                                              : "--exit-after needs finite seconds in [0, 1e9]",
                         v);
    }
    if (c->bench_rt) {
        // The bench rt mode (platform/bench_rt.h): headless and --fast by
        // definition, and nothing of a script run.
        if (!morns_bench_rt_scenario_known(c->bench_rt))
            return usage("--bench-rt scenario must be idle, softcut6, mixfx or all", c->bench_rt);
        if (c->root || c->script_arg || c->compat_log || c->inputs || c->grid ||
            c->png_every_ms > 0 || c->in_wav || c->exit_after >= 0 || c->timing)
            return usage("--bench-rt takes only --duration and --out", NULL);
        c->headless = true;
        c->fast = true;
        if (c != &g_cli)
            g_cli = *c;
        return 0;
    }
    if (!c->headless)
        return usage("only --headless is supported", NULL);
    if (!c->root)
        return usage("--root is required with --headless", NULL);
    if (!c->script_arg)
        return usage("--script is required", NULL);
    if (c->png_every_ms > 0 && !c->out)
        return usage("--png-every needs --out", NULL);
    if (c->timing && !c->out)
        return usage("--timing needs --out", NULL);
    if (c->png_every_ms > 0 && c->fast)
        fprintf(stderr, "morns-engine: warning: with --fast the sample counter outruns "
                        "--png-every; png/ frames show the screen when written, not at their "
                        "frame\n");
    if (resolve_script(c))
        return 2;
    if (c->in_wav && load_in_wav(c))
        return 2;
    if (c != &g_cli)
        g_cli = *c;
    return 0;
}
