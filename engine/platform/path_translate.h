// The norns home path translator (ADR 0013, ADR 0023). Lua and sclang see the
// virtual norns home, /home/we; this is the one place that maps it to the
// instance's real root and back. Everything else calls these functions (the
// path lint, scripts/lint-paths.sh, keeps the literal here and in its tests).
//
// The functions live in libmorns_interpose.dylib (engine/interpose/), whose
// libc interposers call them, so there is a single copy of the root per
// process. Until morns_path_set_root() is called, nothing is translated.
//
// Not a sandbox: ".." is resolved lexically so it cannot climb out of the
// virtual home, but a symlink inside the root that points elsewhere (such as
// norns/lua -> the repo's third_party/norns/lua) is followed by design.
//
// Interposed (engine/interpose/interpose.c): open, openat, fopen (both the
// plain and $DARWIN_EXTSN symbols), freopen, stat, lstat, fstatat, access,
// faccessat, opendir, mkdir, mkdirat, rmdir, rename, renameat, unlink,
// unlinkat, remove, realpath (both symbols), readlink, symlink, chdir,
// truncate, glob, dlopen, getenv. Results are reverse-translated (realpath,
// readlink, glob paths and its errfunc), and getenv("HOME") returns the
// virtual home, only for callers in the main executable; other images (system
// frameworks, plugins) get real paths and the real HOME.
// Deliberately not covered: popen, system, posix_spawn and exec* (children
// see real paths; #116 rewrites command strings); the $NOCANCEL variants and
// __opendir2 (libc-internal); readlinkat, symlinkat, linkat, link, chmod,
// chown, utimes, utimensat, statfs, getattrlist, mkfifo, mkstemp, clonefile,
// copyfile, renamex_np; getcwd (returns the real path after a chdir).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The virtual home, "/home/we".
const char* morns_path_norns_home(void);

// Sets the real root the virtual home maps to: an absolute, canonical path
// (no symlinks; home_init passes realpath's result). Write-once: after a root
// is set, setting the same root again returns 0 and any other fails with
// EBUSY. Returns 0, or -1 with errno EINVAL (NULL, relative, or "/"),
// ENAMETOOLONG or EBUSY.
int morns_path_set_root(const char* real_root);

// The real root, or NULL before one is set. Once non-NULL the pointer and
// its contents never change.
const char* morns_path_root(void);

// Virtual -> real. An absolute path is normalized lexically (empty and "."
// components dropped, ".." pops one, before the kernel follows any symlink);
// if the result is the virtual home or below it, it is rebased on the root.
// So "//home/we", "/home//we/x" and "/home/we/../we/x" are translated. A path
// that starts in the virtual home and whose ".." leaves it fails with EACCES.
// Other paths, relative paths included, are copied unchanged.
// Returns 1 (translated), 0 (copied unchanged) or -1: errno EACCES, or
// ENAMETOOLONG when out is too small.
int morns_path_translate(const char* path, char* out, size_t out_size);

// Real -> virtual: a path that is the root or below it is rebased on the
// virtual home; others are copied unchanged. Same return values (no EACCES).
int morns_path_reverse(const char* path, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif
