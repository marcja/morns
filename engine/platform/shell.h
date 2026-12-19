// Command strings of child shells (ticket #116, ADR 0023). Children are not
// interposed (platform/path_translate.h), so they see real paths: home_init
// gives them HOME=<real root> and the script PATH (GNU tools first,
// platform/home.h), and every command string is rewritten here before it
// runs. matron/system_cmd.c calls morns_shell_prepare, and so do io.popen
// and os.execute through _morns.shell_prepare (overlay/lua/morns/shell.lua).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// What a logged command containing "passwd" (chpasswd, smbpasswd, passwd)
// is replaced with. shims/bin/sudo uses the same text.
#define MORNS_SHELL_REDACTED "[redacted: password command]"

// Rewrites a command string: each occurrence of the virtual home and each
// "~/" at a word start becomes the real root (so <virtual home>/x and ~/x
// both become <real root>/x). "At a word start" means at the start of cmd or
// after a character that cannot be part of a path (anything but a letter, a
// digit or one of / . _ - ~ + @ %). The virtual home must also be followed by
// "/", the end of cmd or a non-path character, so a longer name such as
// <virtual home>x is left alone. Nothing else changes. The root needs no
// quoting: home_init refuses a root with shell metacharacters.
//
// Two differences from what sh would do with the same string on norns:
// - "~/" is rewritten inside quotes too ('~/x' becomes '<root>/x'; sh keeps
//   it literal), as a script writing it almost certainly means its home;
// - a home path glued to an option (-I<virtual home>/x, --dir=... is fine:
//   '=' is not a path character) is not rewritten, so the tool sees the
//   virtual path and fails.
//
// A matched path is checked up to the end of its shell word (whitespace or
// an operator; quotes are removed, as the shell joins quoted pieces): if its
// ".." components leave the virtual home, as morns_path_translate decides
// (EACCES), the whole command is refused.
//
// The check is lexical, so it is not containment. It does not see what the
// shell expands or resolves later: $(...) and backticks, $VAR, escaped dots
// (\.\.), brace expansion ({..,x}), globs such as .* that match "..",
// symlinks inside the root that point out of it, and a relative ".." after a
// cd (cd ~/dust && rm -r ../..). Real containment needs an OS sandbox
// (a follow-up ticket).
//
// Before home_init, out is a copy. Returns the length written, or -1 with
// errno EACCES (refused) or ENAMETOOLONG (out, with its NUL, is too small).
int morns_shell_rewrite(const char* cmd, char* out, size_t out_size);

// morns_shell_rewrite into a malloc'd string (the caller frees it), or NULL
// with errno EACCES (refused) or ENOMEM.
char* morns_shell_rewritten(const char* cmd);

// cmd, or MORNS_SHELL_REDACTED if it may hold a password.
const char* morns_shell_log_detail(const char* cmd);

// Logs cmd (redacted) as a compat "shell" record and returns
// morns_shell_rewritten(cmd). A refused command also gets a compat
// "shell-escape" record and a line on stderr; NULL, errno EACCES.
char* morns_shell_prepare(const char* cmd);

#ifdef __cplusplus
}
#endif
