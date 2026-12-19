// Command strings of child shells (ticket #116, ADR 0023). Children are not
// interposed (platform/path_translate.h), so they see real paths: home_init
// gives them HOME=<real root> and the script PATH (GNU tools first,
// platform/home.h), and every command string is rewritten here before it
// runs. overlay/lua/morns/shell.lua applies the same rewrite to io.popen and
// os.execute; matron/system_cmd.c calls morns_shell_prepare.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Rewrites a command string: each occurrence of the virtual home and each
// "~/" at a word start becomes the real root (so <virtual home>/x and ~/x
// both become <real root>/x). "At a word start" means at the start of cmd or
// after a character that cannot be part of a path (anything but a letter, a
// digit or one of / . _ - ~ + @ %). The virtual home must also be followed by
// "/", the end of cmd or a non-path character, so a longer name such as
// <virtual home>x is left alone. Nothing else changes. Before
// home_init, out is a copy. Returns the length written, or -1 (ENAMETOOLONG)
// if out (with its NUL) is too small.
int morns_shell_rewrite(const char* cmd, char* out, size_t out_size);

// Logs cmd to the compat log as {"category":"shell","detail":cmd} and
// returns a malloc'd rewritten copy (the caller frees it), or NULL.
char* morns_shell_prepare(const char* cmd);

#ifdef __cplusplus
}
#endif
