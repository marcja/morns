# morns

morns runs monome norns scripts, unmodified, inside a DAW as a macOS CLAP plugin.
A thin plugin shell talks over shared memory to an out-of-process engine process (one
per plugin instance) that hosts a port of matron (Lua), crone/softcut and an embedded scsynth.
Apple Silicon only, CLAP only, norns v2.9.4 baseline.
Terms (matron, crone, vport, PSET, ...) are defined in [docs/GLOSSARY.md](docs/GLOSSARY.md).

## Repo map

| Path | What lives there | Local rules |
|---|---|---|
| `engine/` | C/C++ engine process: `platform/ matron/ crone/ sc_host/ bridge/ devices/ rt/` | [engine/CLAUDE.md](engine/CLAUDE.md) |
| `plugin/` | C++ CLAP shell, AppKit GUI | [plugin/CLAUDE.md](plugin/CLAUDE.md) |
| `overlay/lua/` | morns Lua overlay, ahead of vendored norns `lua/` on `package.path` | [overlay/CLAUDE.md](overlay/CLAUDE.md) |
| `hub/` | On-demand companion app: maiden + console relay | [hub/CLAUDE.md](hub/CLAUDE.md) |
| `shims/` | `jack_*` and no-op shell shims put first on the script `PATH` | |
| `patches/` | Patch files applied to upstream; the only way upstream code changes | |
| `third_party/` | Pinned submodules (norns, supercollider, sc3-plugins, mi-UGens, lua, clap, ...) | read-only |
| `tests/` | `tests/<name>/`: ctest label `<name>` or `run.sh`; `_*` and `fixtures/` are fixtures | |
| `scripts/` | Scripts behind the `just` recipes; `scripts/test-*.sh` are self-tests | |
| `tools/` | `survey/` (script catalog scanner), `compat-harness/` | |
| `bench/` | Performance benchmark (DESIGN §9.5) | |
| `docs/` | `DESIGN.md`, `HARNESS.md`, `decisions/` (ADRs), `research/`, `GLOSSARY.md` | |

## Commands

Output is quiet: full logs go to `out/logs/`; the terminal shows the first error and one summary line.
Read the log file named in a failure before rerunning with more output.

| Command | Use it to |
|---|---|
| `just worktree-init` | First thing in a new worktree: init submodules, borrowing objects from the main checkout |
| `just worktree-remove <dir>` | Remove a worktree safely (never `git submodule deinit` in one) |
| `just build [target]` | Configure once, then build incrementally |
| `just test [name]` | Run `tests/<name>/` (or all tests except fixtures) |
| `just why <test>` | Rerun one failing test verbosely; prints the 40 most relevant lines |
| `just check` | Everything a PR needs; last line is `CHECK: PASS` or `CHECK: FAIL (steps)` |
| `just fmt` | Rewrite our C/C++/Lua with clang-format and stylua |
| `just check-portable` | `just check` in a linux/amd64 container |
| `just gen [--check]` | Regenerate `docs/generated/` (never hand-edit it); `--check` fails on drift (`tools/gen/`) |
| `just friction ...` / `just ledger ...` | Write a validated entry file under `docs/harness/{friction,ledger}/`; `--validate [dir]` checks, `--export` prints JSONL |

On Linux (or `MORNS_PORTABLE=1`), `just check` runs a **portable subset**: `build` and `test`
print `SKIP` and the last line says `(portable subset)`. CI's macOS runner covers the rest.

Ending a ticket: commit, then `just done <n>` (runs the done-when and `just check`, writes
`out/tickets/<n>.json`) or `just blocked <n> "<reason>"`, then say `TICKET DONE #<n>` or
`TICKET BLOCKED #<n>`. The Stop/handback gate checks the marker against HEAD and a clean tree.

## Working a ticket

1. Read the ticket (`gh issue view <n> --repo marcja/morns`) and the ADRs it lists. The ticket is authoritative.
2. Work in the ticket's worktree on branch `ticket/<n>-<slug>`; run `just worktree-init` first.
3. Stay inside the ticket's "Files expected to change"; its "Out of scope" is binding.
4. Done means: the ticket's "Done when" command passes verbatim, `just check` passes,
   new behavior has a test. Paste the done-when output into the PR.
5. Open the PR with `.github/pull_request_template.md` and `Closes #<n>`.

**A choice the design doesn't cover:** stop guessing. Open an issue with the *Decision request*
form (options, recommendation, what it blocks), label `status:needs-decision`, and move to other
unblocked work. Nothing may depend on a decision marked PROPOSED or OPEN in DESIGN.md.

**Friction:** when a command fails for a non-code reason, an assumption was wrong, docs were
missing or a hook blocked you, run `just friction --kind <k> --what .. --cost .. --cause .. --fix ..`
(kinds and fields: `docs/harness/schemas/`). It prints the id; cite it in your hand-off.

## Decisions

Settled decisions are ADRs in [docs/decisions/](docs/decisions/README.md); read the ones a
ticket lists and treat them as closed. Decisions #17–#20 are ADRs 0021–0024 (D21–D24): macOS 14.4 minimum and
pipelined bridge option, `_norns.platform()` value, the norns home path model with libc-level
translation and bundled GNU tools, and the harness merge gate and push rule. Decisions #30 and #31
are ADRs 0025 and 0026 (D25, D26): the Lua clock runs on the engine's sample counter with an idle
ticker, and the Stop/SubagentStop done gate checks `just done`/`just blocked` markers. Decision #77 is ADR 0027 (D27): bench NOISY only when the limit is straddled. Decision #90 is ADR 0028 (D28): join the work interval, no per-wake start/finish. Decision #134 is ADR 0033 (D33): the M1 WAV is the crone mix only. Decision #135 is ADR 0034 (D34): M1 no-engine compat pass rate at least 50%.

## Invariants (prose only)

These hold for every change and have no mechanical check.

- norns, SuperCollider and CLAP internals come from `third_party/`, not the web. Web lookups are
  for things outside the repo (e.g. a macOS API); write what you learn into a doc.
  (Stays prose; no hook planned.)

## Enforced by

Mechanically checked today; no need to remember these, just run `just check`:

- `fmt`: clang-format and stylua formatting, versions pinned in `scripts/tools.lock`
- `lint_shell`: shellcheck on every `*.sh` we own; `lint_python`: syntax of every `*.py`
- `docs`: required docs exist and relative Markdown links resolve (`scripts/check-docs.sh`)
- `budgets`: this file ≤ 150 lines, per-directory CLAUDE.md ≤ 60 (`scripts/check-doc-budgets.sh`)
- `gen`: `docs/generated/` matches its generators; `@morns` status markers are valid (`tools/gen/gen.py`)
- `harness_logs`: `docs/harness/{ledger,friction}/*.json` match their schemas (`scripts/harness_log.py`)
- Claude Code hooks (`.claude/hooks/`, registered in `.claude/settings.json`, tested by
  `just test hooks`; a block exits 2 with the rule name, so log it as `hook-blocked` friction):
  - `third_party/**` (incl. the vendored norns `lua/`) stays pristine: change it via `overlay/lua/` or `patches/`
  - Accepted ADRs are frozen except `Status: Accepted` -> `Superseded by NNNN`; agents write
    new ADRs as Proposed, Marc accepts them
  - Git: push feature branches freely; push to `main`, force push, remote branch deletion,
    `reset --hard`, `clean -f`, `branch -D`, `checkout .`/`restore .` stay with Marc (ADR 0024)
  - While `bench/.goal-active` exists, `bench/` and `tests/golden/` change only via `just bench`
  - After each Edit/Write the file is formatted and checked; the first error is fed back
- `lint_rt`: `engine/rt/` functions carry `[[clang::nonblocking]]`; no allocation, locks, Objective-C,
  `printf` or `std::string` there (text-based, `scripts/lint-rt.py`; RTSan and `-Wfunction-effects` come later)
- `lint_paths`: the literal norns home path appears only in the path translator, its tests,
  `tools/reference-norns/` and a fixed list of prose files (`scripts/lint-paths.sh`; fixtures in `tests/lints/`, run by `just test lints`)
- `submodules`: every submodule initialized, at an exact tag or listed in `third_party/PINS.md`;
  scaffold directories exist (`scripts/check-submodules.sh`)

## Where to look

- Architecture and why: `docs/DESIGN.md` §4–§6 (components in §5, layout in §6), tests in §9.
- How agents work here (tickets, hooks, friction): `docs/HARNESS.md`.
- Upstream behavior: read around the symbol in `third_party/norns` or `third_party/supercollider`.
- The shm protocol (once it exists): `engine/bridge/protocol.h` is the spec.

## Gotchas

- Your Bash may inherit the user's shell wrappers for `grep`/`find`. Scripts call
  `/usr/bin/grep` (or `rg`) and `/usr/bin/find` explicitly; do the same in new scripts.
- Scripts must run on macOS bash 3.2 and Linux bash 5: no GNU-only flags.
