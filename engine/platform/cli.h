// morns-engine command line (ticket #110 defines it; later tickets add flags).
//   morns-engine --headless --root <dir> --script <name|path> [--out <dir>]
//                [--exit-after <s>] [--compat-log <path>]
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct morns_cli {
    bool headless;
    const char* root;       // instance root, stands in for the norns home
    const char* script_arg; // --script as given
    char script[1024];      // resolved script path
    const char* out;        // output dir, or NULL (write nothing)
    double exit_after;      // seconds after init(); < 0 means exit right away
    const char* compat_log; // compat log path, or NULL (stderr, or <out>/compat.jsonl)
};

// Parse argv into *cli. On a usage error prints to stderr and returns 2;
// returns 0 on success.
int morns_cli_parse(struct morns_cli* cli, int argc, char** argv);

// The parsed command line (valid after morns_cli_parse).
const struct morns_cli* morns_cli(void);

#ifdef __cplusplus
}
#endif
