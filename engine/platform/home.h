// The instance root behind the virtual norns home (ticket #115, ADR 0013,
// ADR 0023). home_init() checks and fills the root layout, sets the process
// environment and turns path translation on (platform/path_translate.h).
#pragma once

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
// entries are kept. Then it sets the real environ HOME=<real root>, puts
// <repo>/shims/bin first on PATH (once), and maps the virtual home to the
// root, so the interposed in-process getenv("HOME") returns the virtual home
// while children inherit the real root. Call before Lua starts and before
// other threads run. Returns 0, or -1 after printing the error to stderr.
int home_init(const char* root);

// The canonical real root, or NULL before home_init() succeeds.
const char* home_real_root(void);

#ifdef __cplusplus
}
#endif
