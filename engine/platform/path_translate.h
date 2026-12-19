// The norns home path translator (ADR 0013, ADR 0023). Lua and sclang see the
// virtual norns home, /home/we; this is the one place that maps it to the
// instance's real root and back. Everything else calls these functions (the
// path lint, scripts/lint-paths.sh, keeps the literal here and in its tests).
//
// The functions live in libmorns_interpose.dylib (engine/interpose/), whose
// libc interposers call them, so there is a single copy of the root per
// process. Until morns_path_set_root() is called, nothing is translated.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The virtual home, "/home/we".
const char* morns_path_norns_home(void);

// Sets the real root the virtual home maps to: an absolute, canonical path
// (no symlinks, no trailing slash; home_init passes realpath's result). NULL
// turns translation off. Call before other threads use the file system.
// Returns 0, or -1 with errno EINVAL (relative, or "/") or ENAMETOOLONG.
int morns_path_set_root(const char* real_root);

// The current real root, or NULL when translation is off.
const char* morns_path_root(void);

// Virtual -> real. A path that is the virtual home or below it is normalized
// in virtual space ("." and empty components dropped, ".." pops one
// component, before the kernel sees any symlink) and rebased on the root.
// Other paths, relative paths included, are copied unchanged.
// Returns 1 (translated), 0 (copied unchanged) or -1: errno EACCES when ".."
// climbs above the virtual home, ENAMETOOLONG when out is too small.
int morns_path_translate(const char* path, char* out, size_t out_size);

// Real -> virtual: a path that is the root or below it is rebased on the
// virtual home; others are copied unchanged. Same return values (no EACCES).
int morns_path_reverse(const char* path, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif
