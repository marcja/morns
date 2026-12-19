// The instance root behind the virtual norns home (ticket #115, ADR 0013,
// ADR 0023). home_init() checks and fills the root layout, sets the process
// environment and turns path translation on (platform/path_translate.h).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// norns.version.update: the update ID of norns v2.9.4, from its release
// asset name (norns260102.tgz). Lua reads it from <root>/version.txt.
#define MORNS_HOME_VERSION_UPDATE "260102"

// Creates root if needed and canonicalizes it (realpath), then creates any
// missing entry of: dust/code/, dust/data/, dust/audio/, dust/audio/tape/,
// norns/lua and norns/resources (symlinks into the repo's
// third_party/norns), norns/matronrc.lua (a copy) and version.txt. Existing
// entries are kept. Then it sets the real environ HOME=<real root>,
// PATH=<repo>/shims/bin:<gnutools bin>:/usr/bin:/bin and MORNS_GNUTOOLS_BIN
// (the script PATH, ADR 0023 X; command strings: platform/shell.h), and
// maps the virtual home to the root, so the interposed in-process
// getenv("HOME") returns the virtual home while children inherit the real
// root. Call before Lua starts and before other threads run. Returns 0, or
// -1 after printing the error to stderr, or -2 (also printed) if the
// canonical root holds a character outside [A-Za-z0-9/._+@%,:-]: the root
// goes into shell commands unquoted (shell.h).
//
// The script PATH has no /usr/sbin, /sbin, /usr/local/bin or Homebrew: tools
// a norns script may call that macOS lacks or keeps there (wget, iw, nmcli,
// systemctl, aplay, ...) are "command not found" unless shims/bin has one.
int home_init(const char* root);

// The canonical real root, or NULL before home_init() succeeds. The pointer
// is stable: the root is write-once (a home_init with another root fails).
const char* home_real_root(void);

// The script path Lua should load, as norns has it, so norns.state.name and
// .data come out right: for a bare name (arg without .lua),
// <virtual home>/dust/code/<arg>/<arg>.lua; else the canonical path of
// resolved, reverse-translated (unchanged if it does not exist). out may be
// resolved. Call after home_init. Returns 0, or -1 (ENAMETOOLONG).
int home_script_path(const char* arg, const char* resolved, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif
