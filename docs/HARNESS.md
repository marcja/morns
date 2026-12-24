# morns — agent harness (v0.3)

How Claude Code agents build morns. It covers what agents read, how work is cut up, how they get feedback, what stops them making known mistakes, and how the harness improves as friction shows up. Read this together with `docs/DESIGN.md`.

Date: 2026-12-13. Status: **AGREED** (v0.3: Phase 1 review fixes (no decision changes). v0.2: H1–H3 agreed; `/goal` benchmarking added in §5a). Text marked **(open: #N)** depends on an open Decision request issue.

---

## 1. What the harness optimizes, and how we measure it

| Goal | Metric (tracked per ticket in `docs/harness/ledger/`) |
|---|---|
| Fewer mistakes | Rework rate: tickets reopened, CI failing after the agent said "done", reverted commits |
| Fewer tokens | Tokens per ticket (from the Agent tool's usage report), and how many of them went to reading vs. editing vs. waiting on command output |
| Faster | Wall-clock time per ticket; time from edit to first test signal |
| Learning from friction | Friction entries per ticket, and whether entries of an already-fixed kind come back |
| Product progress | Compatibility pass rate (DESIGN §9.3) |

The ledger entry is written by the **coordinator**, in the ticket's own PR before merge, from the implementing subagent's report and the Agent tool's result (`totalTokens`, `usage`, `totalDurationMs`). An agent can't see its own token spend, so it never types the number. The entry holds the ticket id, start/end time, token cost, commands that failed, friction entry ids, and the outcome. A retro (§8.2) uses it to decide what to fix in the harness. Capturing cost and friction automatically with hooks is decided (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md), §6) but not built yet.

Ledger and friction entries are one JSON file each, in `docs/harness/ledger/` (`<ticket>-<time>-<hex>.json`) and `docs/harness/friction/` (`<id>.json`), with schemas in `docs/harness/schemas/` (#11, #64). One file per entry means parallel PRs never conflict on a shared log (GitHub ignores merge drivers, so an appended-to log made every open PR CONFLICTING after each merge). `just ledger ...` and `just friction ...` write one schema-checked file atomically and never overwrite; `just ledger --validate` and `just friction --validate` check a whole directory, `--export` prints it as JSONL for readers, and `just check` runs the validation.

## 2. Principles

1. **Enforce mechanically, not in prose.** A rule that can be a test, a hook, a lint or a script becomes one. CLAUDE.md holds only what can't be enforced.
2. **Fast, quiet feedback.** Every check has a command that answers in seconds and prints only what failed, plus a one-line summary. Full logs go to files the agent reads only when it needs them.
3. **One source of truth, generated where possible.** Facts that drift (API coverage, protocol layout, upstream locations) are generated from code, not hand-maintained.
4. **Small, local context.** Agents read the files a ticket names, not the whole repo. Upstream source is vendored and read locally, never looked up on the web.
5. **Ask instead of guess.** When a ticket needs a choice the design doesn't cover, the agent stops and raises it (§6), instead of picking silently.

## 3. Context layer: what agents read

| File | Content | Budget |
|---|---|---|
| `CLAUDE.md` (root) | What morns is in 5 lines; repo map; the `just` commands; the invariants that aren't mechanically enforced yet; where to look for what | ≤ 150 lines |
| `engine/CLAUDE.md`, `plugin/CLAUDE.md`, `overlay/CLAUDE.md`, `hub/CLAUDE.md` | Local rules for that subtree (e.g. "audio-thread code lives in `engine/rt/` and is `[[clang::nonblocking]]`") | ≤ 60 lines each |
| `docs/DESIGN.md` | Architecture and agreed decisions | — |
| `docs/decisions/NNNN-*.md` | One ADR per decision, so agents don't reopen settled questions | 1 page each |
| `docs/GLOSSARY.md` | matron, crone, softcut, dust, engine, PSET, PMAP, vport, World, etc. One line each | — |
| `docs/generated/norns-api-coverage.md` | **Generated** from `weaver.c` registrations and the overlay: every `_norns.*` function and Lua core module, with status `ported / shimmed / stubbed / missing` and the scripts that call it (from the survey) | generated |
| `docs/generated/upstream-map.md` | **Generated** index of where things live in `third_party/norns` and `third_party/supercollider` (file + symbol), so agents jump straight to the right file | generated |
| `engine/bridge/protocol.h` | The shm protocol. The header is the spec; the docs link to it rather than restating it | — |

Rules:
- Agents don't read whole upstream files when the upstream map points to a symbol; they read around it.
- Generated docs and research notes write upstream locations as code spans (`third_party/norns/matron/src/weaver.c:518`), not Markdown links: CI checks links without submodules checked out.
- No web lookups for norns, SuperCollider or CLAP internals. The source is in `third_party/`. Web is allowed for things outside the repo (e.g. a macOS API), and what's learned goes into a doc so it isn't looked up twice.

## 4. Work decomposition: tickets

- Milestones (DESIGN §7) are broken into **tracer-bullet tickets**, each finishable in one agent session, with blocking edges between them. Marc's installed `to-tickets` skill does this decomposition, and `wayfinder` fits for milestones too big to plan in one go. Both are **human-invoked only** (`disable-model-invocation`): Marc runs them, or the coordinator decomposes by hand using the ticket issue form (`.github/ISSUE_TEMPLATE/ticket.yml`) and the repo's `status:*` labels. `to-tickets` needs `/setup-matt-pocock-skills` once, with its `ready-for-agent` label mapped to `status:ready`.
- Tickets live in GitHub Issues in `marcja/morns` (H1), managed with `gh`.
- Each ticket has:
  - **Goal**, one sentence.
  - **Files** it's expected to touch, and the ADRs it depends on.
  - **Done when**: an exact command that passes (e.g. `just test engine/bridge && just compat awake`).
  - **Out of scope**: what not to change.
  - **Size**: S or M. Anything bigger is split before work starts.
  - **Runs on**: label `runs-on:mac` if it needs a Mac to build or test (native build, plugin, Apple clang, real-time or hardware work), otherwise `runs-on:any`. `runs-on:any` means the ticket's done-when command runs on Linux x86_64, so the ticket can go to a Claude Code cloud session (Ubuntu x86_64); there `just check` runs its portable subset (§5) and CI's macOS `check` must be green before merge. `runs-on:mac` means a local Claude Code session on the Mac (or Remote Control into one). A cloud session connected to the Mac doesn't count: edits happen in the cloud copy, the repo's hooks run in the cloud VM, and the dependency cache and ccache are on the Mac.
- **Parallel work** uses one git worktree per ticket. Tickets that touch the same module are serialized through their blocking edges, which avoids merge fights. A new worktree needs its submodules: `just worktree-init` runs `git submodule update --init --recursive` with `--reference` to the main checkout, so SuperCollider isn't cloned again per worktree.
- **Definition of done**: the "done when" command passes; `just check` passes (portable subset off the Mac, full in CI); new behavior has a test; `just done <ticket>` has recorded it (§6); friction is logged; an ADR exists if a decision was made. The coordinator writes the ledger entry (§1).

### 4.1 Coordinator practices (M0 retro, `docs/harness/retros/M0.md`)

- **Unique scratch names.** Subagents share the session scratchpad. Briefs name every scratch file with the ticket number (`pr-<n>.md`, `pr-<n>-owner.md`, `notes-<n>.md`), never `pr.md`. Our scripts use `mktemp`, never a fixed scratch name.
- **Merging.** The repo requires branches to be up to date before merge, so each merge turns the next open PR BEHIND and costs a CI rerun. The coordinator merges in a batch: update the branches once, wait for green, then merge in order without `update-branch` in between. While an owner PR with Marc's auto-merge is waiting, the coordinator doesn't merge or update anything else. A merge queue (a repo setting) would remove the churn; that is Marc's call.
- **Decision requests cite only reproducible data.** Each number comes with the command that prints it and the label the tool prints (the form has an "Evidence and reproducing command" field). If the code can't produce the measurement (no such bench mode), say so, or build the mode first. The coordinator sends the data to an adversarial review before filing.
- **Done-when runs under `bash -e`**, which ignores a bare `! cmd`. Write `! cmd || exit 1`. `just done` rejects a done-when line that starts with `! ` and has no `|| exit`, and writes no marker.
- **Bench baselines need an idle machine** (1-minute load below 0.25 per logical CPU, 2.5 on a 10-core Mac; ADR 0036). Concurrent agent sessions make p99 move 3-4x. `bench --record-baseline` marks the file `"provisional": true` itself when the 1-minute load is at or above that limit, and records the load; a provisional baseline doesn't gate. Re-record it in a dedicated session with no other agents (or on a CI runner) before the milestone exit, drop the marker, and say so in the ledger entry.
- **Usage-limit stalls.** A weekly or session limit kills running subagents and stalls the pipeline until the reset. Re-verification and routine review passes use Sonnet; Opus is for design and adversarial review. Bench runs inside a review use `--runs 1`. A stalled or killed agent is resumed with SendMessage (its context is kept), not respawned cold.
- **Removing a worktree:** `just worktree-remove <dir>`. Never `git submodule deinit` in a linked worktree: it clears `submodule.*` in the shared `.git/config`.

## 5. Feedback loop: commands agents run

One task runner (`just`) with recipes designed for agents:

| Command | Does | Target time |
|---|---|---|
| `just build [target]` | Incremental build; prints the first error with file:line and 5 lines of context, nothing else | < 30 s warm incremental; < 3 min first build in a fresh worktree with warm ccache |
| `just test [path]` | Unit tests for a path; prints failures + one summary line | < 20 s |
| `just check` | Format, lint, build, all fast tests; prints its own duration | < 2 min warm |
| `just deps [--check] [set]` | Builds missing dependency sets into the shared cache (or only checks); one line per set | cached: < 1 s |
| `just run <script> [--inputs file]` | Headless engine: runs a script with scripted input; writes `out/<script>/screen-*.png`, `audio.wav`, `trace.jsonl`, and a short summary | < 30 s |
| `just diff <script>` | Differential run against reference norns (DESIGN §9.1); prints only differences | < 1 min |
| `just compat [script…]` | Compatibility harness for given scripts (or the curated set); prints pass/fail per script and the first error | varies |
| `just bench [suite] [--target spec]` | Performance benchmark (DESIGN §9.5); ends with a `BENCH RESULT: PASS/FAIL` line | suite-dependent |
| `just why <test>` | Re-runs one failing test with verbose output to a file and prints the 40 most relevant lines | — |
| `just done <ticket>` / `just blocked <ticket> "<reason>"` | Record the ticket's end state for the Stop hook (§6) | `done`: as `just check` |

**`just check` is portable.** On macOS it runs everything. On Linux it runs the portable subset (formatters at pinned versions, shell/Python lints, the RT and path lints, hook and lint tests, doc budgets, the `just gen` drift check), prints one `SKIP <steps> (needs macOS arm64)` line for each step it skips, and ends with `CHECK: PASS (portable subset)`. CI's macOS job runs the full check. Tool versions (clang-format, stylua, ...) are pinned in one lock file used by the Mac, CI and the cloud setup script, and CI pins its Xcode so the RT annotations behave the same locally and in CI.

How this saves tokens and time:
- **Quiet output by default.** Builds and tests write full logs to `out/logs/` and print only failures. Most token waste in agent loops is reading walls of passing output.
- **The headless engine is the agent's eyes.** Screen PNGs (which the agent can view), WAV summaries (RMS, peak, silence detection) and the JSON trace let an agent check its work without a DAW or a human.
- **Expensive dependencies are built once.** Every native dependency (DESIGN §6: SuperCollider, sc3-plugins, mi-UGens, portedplugins, cairo and its libraries, libsndfile, liblo, Lua) is built into a shared cache, `~/.cache/morns/deps/<key>`. The key hashes the submodule SHAs, `cmake/sources.lock`, `patches/**`, build flags and the toolchain (Xcode/clang version, SDK, deployment target). Builds go to a temporary dir and are moved into place atomically under a lock, so two worktrees missing the same key don't collide. Worktrees reuse it. `ccache` covers our own code, with `CCACHE_BASEDIR` set to the worktree root so hits work across worktrees. Rebuilding SuperCollider per worktree would cost far more time than anything else in the loop. `just deps [set]` builds a missing set (it logs to a file and prints one line; agents run it in the background), `just deps --check` only verifies, and `just check` never builds: it fails on a missing set unless `MORNS_ALLOW_MISSING_DEPS=1`. The key and layout are documented in `scripts/deps/common.sh`.
- **CI builds the cache separately.** A cold dependency build won't fit the `check` job's timeout, and GitHub caches saved on a PR branch aren't visible to other PRs. So a separate `deps` workflow (on pushes to main that change pins, `sources.lock`, `patches/` or dep scripts; on demand; and weekly so the cache isn't evicted) builds and saves the cache with a long timeout and no cancel-in-progress. `check` only restores it. The key of a Meson set (a dep script with `DEP_BUILD=meson`, today `cairo`) includes the meson and pkgconf versions, and both workflows `brew install` them before computing it. So `check` fails on a cache miss until the post-merge `deps` run for a key-changing merge is green, and a runner-image bump of meson or pkgconf needs a manual `deps` dispatch.

## 5a. Optimizing with `/goal`

Performance work, when it's needed, runs as a Claude Code `/goal` session against `just bench` (DESIGN §9.5). The goal evaluator only reads the transcript (and may see a compacted one), so:
- the goal condition is a single line: the most recent `just goal-check ...` output ends with `GOAL CHECK: PASS`, or a turn limit. `just goal-check` bundles the bench, `just check`, the compat count and the protected-path diff (DESIGN §9.5); the base commit and compat count are written into the condition literally by `just goal-start`
- the agent must run `just goal-check` in the session so its output is in the transcript; a claim without the output doesn't count
- `just goal-start <template>` switches the goal guard on (it records the base commit and the marker in `out/goal/<worktree>.json`); while it's on, PreToolUse hooks on Edit/Write/NotebookEdit **and** Bash block changes to `bench/`, `tests/golden/`, `bench/targets/`, `bench/baselines/` and `bench/goals/`, except through `just bench` and `just goal-check`. The post-run diff in `goal-check` is the actual guarantee
- `/goal` is a session-scoped Stop hook itself, so it runs alongside the project's Stop hook every turn; that's why the project's Stop hook must be cheap (§6). `/goal` needs workspace trust and doesn't run when `disableAllHooks` is set, so a debugging session with hooks off silently drops the goal. The turn limit is judged from the conversation, so unattended runs also get an external cap (`claude -p` with a turn or time limit)
- goal templates live in `bench/goals/`; each run's final `BENCH` lines and token spend go into the ticket's ledger entry, so optimization cost is visible next to the gain

## 6. Guardrails: Claude Code hooks and checks

| Hook / check | Rule | Why |
|---|---|---|
| PreToolUse on Edit/Write/NotebookEdit | Block edits under `third_party/` (which includes the vendored norns `lua/` tree, `third_party/norns/lua`); the message says to use `overlay/` or a patch file in `patches/` | Upstream stays pristine so re-pinning to norns 3.x stays possible (D7) |
| PreToolUse on Edit/Write/NotebookEdit | Block edits to ADRs marked accepted | Settled decisions change only through Marc |
| PreToolUse on Bash | Block push to `main`/`HEAD:main`, force pushes, remote branch deletion, `reset --hard`, `clean -f`, `branch -D`, `checkout .`/`restore .`; allow `git push -u origin <feature-branch>`. A project hook, not the `git-guardrails-claude-code` skill (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Keep destructive actions with Marc; implementers must push branches |
| PreToolUse on Bash (merge gate) | On `gh pr merge` / `gh api .../merge`, run `gh pr diff --name-only` and refuse with "leave for Marc" if the PR touches `.claude/**`, `docs/decisions/**`, lint scripts, `.github/**` or DESIGN §11 (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Agents use Marc's `gh` credentials, so CODEOWNERS can't tell them apart; this makes the merge rules a mechanism |
| PostToolUseFailure; SubagentStop | Append failed commands to `docs/harness/friction/`; parse `transcript_path` usage fields into the ledger's token cost (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Self-reported friction and cost decay |
| PostToolUse on Edit/Write | Run `clang-format`/`stylua` on the file and an incremental build of its target; feed back only the first error | Catches breakage at the edit that caused it |
| Stop and SubagentStop | Verify, don't build. If the agent's last message claims `TICKET DONE`, require `out/tickets/<n>.json` written by `just done <n>` with `check: PASS` and a `sha` and tree hash that match the worktree's `HEAD` and a clean tree; if it says `TICKET BLOCKED`, require the file written by `just blocked <n> "<reason>"`. Any other stop is allowed. Exit at once when `stop_hook_active` is set or no `justfile` exists. A test-writer's `TESTS RED` handoff is exempt (D26, [ADR 0026](decisions/0026-stop-done-gate.md)) | Stops "done" claims on a red build, without a 2-minute check on every turn |
| PreToolUse on Edit/Write/NotebookEdit and Bash | Block writes to `out/tickets/` except through `just done`/`just blocked` (D26, [ADR 0026](decisions/0026-stop-done-gate.md)) | The done markers can't be forged; CI `check` must still be green before merge |
| Lint: RT safety | Code in `engine/rt/` must be `[[clang::nonblocking]]`; a check script rejects `malloc`/`new`/`std::mutex`/Objective-C/`printf`/`std::string` construction there; RTSan catches the rest at test time | Audio-thread mistakes are the costliest bugs in this project and the easiest for an agent to introduce |
| Lint: path rule | No literal `/home/we` outside the path translator and its tests | One place for the translation (DESIGN §5.13) |

Notes on the hooks:
- **Why the Stop hook only verifies** (D26, [ADR 0026](decisions/0026-stop-done-gate.md)). `Stop` fires at the end of every turn, not only when a ticket ends, including turns where the agent asks Marc a question or files a decision request with a red tree. Implementers are subagents, which fire `SubagentStop`, not `Stop`; a plain `Stop` hook would gate only the coordinator in the main checkout. Running `just check` there would cost minutes per turn, deadlock a test-writer that must finish red, and hit Claude Code's block cap in cloud sessions anyway. So "done" is an explicit act (`just done` runs `just check` once per ticket), and the hook only checks its record.
- Edit/Write hooks don't see shell writes (`sed -i`, `cat >`, `git checkout`). For `third_party/`, CI is the real enforcement: no diff under `third_party/` and no submodule drift unless the PR is an intended pin bump. For the goal guard, see §5a.
- Hooks resolve file paths relative to the worktree they run in (`git -C <dir> rev-parse --show-toplevel`), never `$CLAUDE_PROJECT_DIR`, which points at the main checkout. Hook scripts must run on macOS's `/bin/bash` 3.2, or be `python3 -I` scripts.
- The `git push` row and the mechanical merge gate (blocking merges of PRs that touch `.claude/`, `docs/decisions/` or `.github/`) follow D24 ([ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)).

**Escalation instead of guessing.** When a ticket needs a choice the design doesn't cover, the agent files a **Decision request** issue (`.github/ISSUE_TEMPLATE/decision-request.yml`: question, options, recommendation, tickets it blocks; label `status:needs-decision`), relabels the affected tickets `status:blocked` with a link to the request, and moves to other unblocked work. Marc answers on the issue; the answer becomes an ADR.

**Review.** Marc's installed `mattpocock-skills:code-review` skill (not Claude Code's built-in `code-review`, which only looks for correctness bugs) reviews each finished ticket on two axes: repo standards and the ticket's spec. A separate RT-safety review (§7, `rt-auditor`) runs on any diff that touches `engine/rt/` or `engine/bridge/`.

## 7. Specialized agents and skills

Subagents (`.claude/agents/`), each with a narrow job and the minimum tools:
- **upstream-oracle**: answers "how does norns/SuperCollider/softcut do X?" by reading `third_party/` with the upstream map. Read-only. Returns file:line references and a short answer, so the main agent doesn't pull large upstream files into its own context.
- **rt-auditor**: reviews diffs touching the audio thread or bridge for allocation, locking, unbounded loops, and priority inversion. Read-only.
- **compat-triager**: runs the compat harness, groups failures by root cause, and drafts tickets with the affected scripts listed.
- **test-writer**: writes the failing test first for a ticket, so the implementing agent works test-first (Marc's installed `tdd` skill). It finishes red by design and hands off with `TESTS RED`, which the Stop hook exempts (§6).

Project skills (`.claude/skills/`) are written when a procedure has been done twice, not before:
- likely early candidates: `port-matron-subsystem`, `add-norns-binding`, `add-compat-shim`, `triage-compat-failure`, `add-differential-test`, `bump-upstream-pin`
- each skill ends with the command that proves the procedure worked

Marc's installed skills that fit directly (from the `mattpocock-skills` plugin, which is user-level, so cloud sessions may not have it):
- usable by agents: `tdd`, `mattpocock-skills:code-review`, `diagnosing-bugs`, `domain-modeling` (glossary and ADRs), `writing-for-agents` (for CLAUDE.md and skills)
- **human-invoked only**: `to-tickets`, `wayfinder`, `retro`. Agents can't start them. Instead, the coordinator decomposes tickets by hand (§4), and an agent-run retro follows §8.2 directly
- **not registered**: `git-guardrails-claude-code` is on disk but not in the plugin manifest, so it isn't installed as a skill. The hooks in §6 are written for this repo directly. As the skill ships, it blocks every `git push`, which is why D24 uses a project hook instead

If a procedure from these is needed in cloud sessions or by subagents, it is vendored as a thin project skill in `.claude/skills/`.

## 8. Learning from friction

### 8.1 Capturing friction

Agents add a friction entry (`just friction --kind <k> --what .. --cost .. --cause .. --fix ..`, one file in `docs/harness/friction/`, §1) whenever one of these happens. It prints the entry's id (`f-YYYYMMDD-xxxx`); cite it in the hand-off. Automatic capture of the mechanical kinds (failed commands, hook blocks) is decided (D24, §6) but not built yet; until then entries are self-reported, and a ticket with none says so explicitly in its ledger entry (`friction: []`).
- a command failed for a reason unrelated to the code being written (wrong flags, missing dependency, flaky test)
- the agent acted on a wrong assumption and had to undo work
- information was missing, wrong, or hard to find in the docs
- the same file or upstream symbol had to be searched for more than twice
- Marc corrected the agent
- a hook blocked something the agent thought was right (the hook may be wrong)

Each entry: `{id, ticket, time, kind, what, cost (rough minutes or tokens), cause (suspected root cause), fix (suggested fix)}`; kinds are listed in `docs/harness/schemas/friction.schema.json`. Writing an entry should take the agent under a minute; a terse entry is better than none.

### 8.2 Turning friction into harness changes

A retro runs at every milestone exit and after every 10 tickets. `just ledger` prints `RETRO DUE: 10 tickets since <last retro>` when the count is reached, and the coordinator files a retro ticket. The retro is run by an agent (H3) reading the friction entries and the ledger; Marc's `retro` skill is human-invoked only and reads session logs, so it's an optional extra. It groups entries by root cause and fixes each recurring group with the **strongest mechanism that works**, in this order:
1. **A test** that fails when the mistake is made
2. **A hook or lint** that blocks it
3. **A `just` recipe or script** that makes the right way the easy way
4. **Generated docs** that keep a drifting fact correct
5. **A skill** for a multi-step procedure
6. **A line in CLAUDE.md**, only when none of the above works

Each change is recorded in `docs/harness/CHANGELOG.md` with the friction ids it addresses. The next retro checks whether those kinds of friction came back. If they did, the fix didn't work and gets a stronger mechanism.

### 8.3 Keeping the harness small

Context costs tokens on every session, so the harness is pruned as well as grown:
- CLAUDE.md lines that were turned into tests or hooks are deleted.
- At each retro, CLAUDE.md lines and skills that no friction entry has cited for two milestones are candidates for removal.
- Size budgets (§3) are checked by `just check`.

## 9. Human checkpoints

Marc is involved at these points and no others by default:
- approving ADRs and answering decision requests
- milestone exit sign-off, including the manual DAW/hardware checklist
- the visual design of the plugin window (D18)
- harness changes that add a new hook or remove an existing one

## 10. Bootstrapping: milestone H0 (before M0)

The harness is built first, small, and grows from friction:
1. Repo scaffold matching DESIGN §6; submodules pinned (norns v2.9.4, SuperCollider at the version norns uses, sc3-plugins, mi-UGens, portedplugins, Lua 5.3, Link, liblo, clap, clap-helpers). Determining the norns SuperCollider version moved here from M0(c); evidence goes in `docs/research/supercollider-version.md`.
2. Dependency build into the shared cache; `just build` / `just test` / `just check` working on an empty engine and plugin, with `just check` portable (§5).
3. Root and per-directory CLAUDE.md, GLOSSARY.md. (ADRs 0001–0020 from the decision log: done.)
4. Hooks from §6, the RT-safety lint, and the git guardrails.
5. Generators for `norns-api-coverage.md` and `upstream-map.md`.
6. Ledger and friction logs, their schemas and helpers (#11), and the ticket template.
7. CI on GitHub Actions: macOS arm64 runner for build and tests, running `just check` as soon as a `justfile` exists; a separate `deps` workflow that builds and saves the dependency cache (§5); Linux runner for the reference-norns Docker image (built and cached in H0, used from M1).
8. Tickets for M0.

Exit criterion: an agent given only the M0 tickets can start the first spike without asking where anything is, and `just check` is green.

## 11. Agreed settings

| ID | Setting |
|---|---|
| H1 | Tickets are GitHub Issues in `marcja/morns`, managed with `gh` (REST API) |
| H2 | One agent through M1; up to three in parallel worktrees from M2 on |
| H3 | Retros are run by an agent, which proposes harness changes; Marc approves them |
