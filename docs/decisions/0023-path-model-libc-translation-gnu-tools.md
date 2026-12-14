# 0023. Lua and sclang see `/home/we`; one path translation layer at the libc boundary; bundled GNU tools

- Status: Accepted (decided by Marc in issue [#19](https://github.com/marcja/morns/issues/19) on 2026-12-13)
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.13 (D23)

## Context

ADR 0013 (D13) maps `/home/we` to `~/Documents/morns/` through one C function, but doesn't say which paths Lua and sclang *see*, and the Phase 1 reviews (compat B1, S1, S2; feasibility F11) found that the listed entry points miss most real routes:

- norns builds every path from `$HOME` (`lua/core/config.lua`, fonts in `screen.c`, `version.txt` in `norns.lua`, `sc/norns-config.sc`).
- 18 catalog repos do string operations on the literal `/home/we/...` prefix. PSETs and `system.state` store absolute paths as text.
- Missed entry points include PNG display, `audio.file_info`, `system_glob`, the C-side `system_cmd`, softcut and tape files, `require`/`package.cpath`, sclang `unixCmd`/`pathMatch`, and `/dev/shm`.
- The vendored norns Lua itself uses GNU-only flags: `util.scandir` and the SELECT menu (`find -printf`, `ls --group-directories-first`) fail on macOS's BSD tools, which leaves SELECT and file pickers empty (53 repos use the file picker).

## Decision

- **A. Lua and sclang always see `/home/we/...`.** `os.getenv("HOME")` and `Platform.userHomeDir` return `/home/we`; translation happens below them.
- **2. One translation layer at the libc boundary.** The engine and sclang link a small interposer for `open`/`fopen`/`stat`/`opendir`/`access`/`rename`/`unlink`/`mkdir`/`realpath`/`glob` and similar calls, which calls `morns_path_translate()`. Outputs that return paths (such as glob results) are reverse-translated. Child shells get `HOME=<real root>` and rewritten command strings.
- **X. Bundle GNU coreutils and findutils (and GNU sed) arm64 builds in `shims/`,** ahead of the system tools on `PATH`.

## Consequences

- Literal-prefix scripts work, and PSETs and data files stay portable to a real norns.
- Every file syscall goes through the translator, and path-returning calls need reverse translation; the interposer must cover each libc entry point the runtime uses, and tests must prove it.
- D13's "one function, linted so `/home/we` appears nowhere else" still holds; the per-entry-point patch list in DESIGN §5.13 is replaced by the interposer.
- The bundled GNU tools are GPL-3.0 like morns. They fix core menus and the `stat -c`/`sed -i`/`find -printf` failures in scripts, and add their build and size to the release.

## Alternatives considered

- B. Lua sees native paths (`HOME=~/Documents/morns`): less translation, but it breaks the 18 literal-prefix repos and makes PSETs non-portable.
- 1. Patch each listed entry point (the earlier DESIGN): the reviews showed it misses routes.
- Y. Flag-translating wrappers for the few commands used: smaller, but an endless tail of edge cases.
