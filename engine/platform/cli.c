// morns-engine command line parsing; see cli.h for the flags.
#include "platform/cli.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
        "                    [--inputs <file>] [--grid] [--png-every <ms>]\n");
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
    if (!c->headless)
        return usage("only --headless is supported", NULL);
    if (!c->root)
        return usage("--root is required with --headless", NULL);
    if (!c->script_arg)
        return usage("--script is required", NULL);
    if (c->png_every_ms > 0 && !c->out)
        return usage("--png-every needs --out", NULL);
    if (c->png_every_ms > 0 && c->fast)
        fprintf(stderr, "morns-engine: warning: with --fast the sample counter outruns "
                        "--png-every; png/ frames show the screen when written, not at their "
                        "frame\n");
    if (resolve_script(c))
        return 2;
    if (c != &g_cli)
        g_cli = *c;
    return 0;
}
