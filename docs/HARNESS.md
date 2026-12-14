# morns — agent harness (v0.2)

How Claude Code agents build morns. It covers what agents read, how work is cut up, how they get feedback, what stops them making known mistakes, and how the harness improves as friction shows up. Read this together with `docs/DESIGN.md`.

Date: 2026-12-13. Status: **AGREED** (v0.2: H1–H3 agreed; `/goal` benchmarking added in §5a).

---

## 1. What the harness optimizes, and how we measure it

| Goal | Metric (tracked per ticket in `docs/harness/ledger.jsonl`) |
|---|---|
| Fewer mistakes | Rework rate: tickets reopened, CI failing after the agent said "done", reverted commits |
| Fewer tokens | Tokens per ticket (from the Claude Code session cost), and how many of them went to reading vs. editing vs. waiting on command output |
| Faster | Wall-clock time per ticket; time from edit to first test signal |
| Learning from friction | Friction entries per ticket, and whether entries of an already-fixed kind come back |
| Product progress | Compatibility pass rate (DESIGN §9.3) |

The ledger entry is written by the agent at the end of each ticket. It holds the ticket id, start/end time, token cost, commands that failed, friction entry ids, and the outcome. A retro (§7) uses it to decide what to fix in the harness.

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
- No web lookups for norns, SuperCollider or CLAP internals. The source is in `third_party/`. Web is allowed for things outside the repo (e.g. a macOS API), and what's learned goes into a doc so it isn't looked up twice.

## 4. Work decomposition: tickets

- Milestones (DESIGN §7) are broken into **tracer-bullet tickets**, each finishable in one agent session, with blocking edges between them. Your installed `to-tickets` skill does this decomposition; `wayfinder` fits for milestones too big to plan in one go.
- Tickets live in GitHub Issues (or `docs/tickets/` if you'd rather keep everything in the repo; **[OPEN] H1**).
- Each ticket has:
  - **Goal**, one sentence.
  - **Files** it's expected to touch, and the ADRs it depends on.
  - **Done when**: an exact command that passes (e.g. `just test engine/bridge && just compat awake`).
  - **Out of scope**: what not to change.
  - **Size**: S or M. Anything bigger is split before work starts.
  - **Runs on**: label `runs-on:mac` if it needs a Mac to build or test (native build, plugin, real-time or hardware work), otherwise `runs-on:any`. `runs-on:any` tickets can go to Claude Code cloud sessions, which run on Linux; CI's macOS runner checks the result. `runs-on:mac` tickets run in local Claude Code, or in a cloud session connected to the Mac through Claude Desktop (started outside a Claude Code project).
- **Parallel work** uses one git worktree per ticket. Tickets that touch the same module are serialized through their blocking edges, which avoids merge fights.
- **Definition of done**: the "done when" command passes; `just check` passes; new behavior has a test; the ledger entry is written; any friction is logged; an ADR exists if a decision was made.

## 5. Feedback loop: commands agents run

One task runner (`just`) with recipes designed for agents:

| Command | Does | Target time |
|---|---|---|
| `just build [target]` | Incremental build; prints the first error with file:line and 5 lines of context, nothing else | < 30 s incremental |
| `just test [path]` | Unit tests for a path; prints failures + one summary line | < 20 s |
| `just check` | Format, lint, build, all fast tests | < 2 min |
| `just deps [--check] [set]` | Builds missing dependency sets into the shared cache (or only checks); one line per set | cached: < 1 s |
| `just run <script> [--inputs file]` | Headless engine: runs a script with scripted input; writes `out/<script>/screen-*.png`, `audio.wav`, `trace.jsonl`, and a short summary | < 30 s |
| `just diff <script>` | Differential run against reference norns (DESIGN §9.1); prints only differences | < 1 min |
| `just compat [script…]` | Compatibility harness for given scripts (or the curated set); prints pass/fail per script and the first error | varies |
| `just bench [suite] [--target spec]` | Performance benchmark (DESIGN §9.5); ends with a `BENCH RESULT: PASS/FAIL` line | suite-dependent |
| `just why <test>` | Re-runs one failing test with verbose output to a file and prints the 40 most relevant lines | — |

How this saves tokens and time:
- **Quiet output by default.** Builds and tests write full logs to `out/logs/` and print only failures. Most token waste in agent loops is reading walls of passing output.
- **The headless engine is the agent's eyes.** Screen PNGs (which the agent can view), WAV summaries (RMS, peak, silence detection) and the JSON trace let an agent check its work without a DAW or a human.
- **Expensive dependencies are built once.** SuperCollider, sc3-plugins, mi-UGens, cairo and Lua are built into a shared cache (`~/.cache/morns/deps/<hash of submodule pins + build flags>`). Worktrees reuse it. `just deps [set]` builds a missing set (run it in the background), `just deps --check` only verifies, and `just check` never builds: it fails on a missing set unless `MORNS_ALLOW_MISSING_DEPS=1`. The key and layout are documented in `scripts/deps/common.sh`. `ccache` covers our own code. Rebuilding SuperCollider per worktree would cost far more time than anything else in the loop.

## 5a. Optimizing with `/goal`

Performance work, when it's needed, runs as a Claude Code `/goal` session against `just bench` (DESIGN §9.5). The goal evaluator only reads the transcript, so:
- the goal condition names the exact command and the exact line that proves success (`BENCH RESULT: PASS`), plus the constraints that must still hold (`just check` green, compat count not lower, protected paths untouched) and a turn limit
- the agent must run those commands in the session so their output is in the transcript; a claim without the output doesn't count
- a PreToolUse hook, switched on by a `bench/.goal-active` marker file, blocks edits to `bench/`, golden outputs, targets and baselines for the duration of the goal
- goal templates live in `bench/goals/`; each run's final `BENCH` lines and token spend are appended to the ledger, so optimization cost is visible next to the gain

## 6. Guardrails: Claude Code hooks and checks

| Hook / check | Rule | Why |
|---|---|---|
| PreToolUse on Edit/Write | Block edits under `third_party/` and in the vendored norns `lua/` tree; the message says to use `overlay/` or a patch file in `patches/` | Upstream stays pristine so re-pinning to norns 3.x stays possible (D7) |
| PreToolUse on Edit/Write | Block edits to ADRs marked accepted | Settled decisions change only through Marc |
| PreToolUse on Bash | Block push to `main`/`HEAD:main`, force pushes, remote branch deletion, `reset --hard`, `clean -f`, `branch -D`, `checkout .`/`restore .`; allow `git push -u origin <feature-branch>`. A project hook, not the `git-guardrails-claude-code` skill (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Keep destructive actions with Marc; implementers must push branches |
| PreToolUse on Bash (merge gate) | On `gh pr merge` / `gh api .../merge`, run `gh pr diff --name-only` and refuse with "leave for Marc" if the PR touches `.claude/**`, `docs/decisions/**`, lint scripts, `.github/**` or DESIGN §11 (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Agents use Marc's `gh` credentials, so CODEOWNERS can't tell them apart; this makes the merge rules a mechanism |
| PostToolUseFailure; SubagentStop | Append failed commands to `docs/harness/friction.jsonl`; parse `transcript_path` usage fields into the ledger's token cost (D24, [ADR 0024](decisions/0024-harness-merge-gate-push-rule-auto-capture.md)) | Self-reported friction and cost decay |
| PostToolUse on Edit/Write | Run `clang-format`/`stylua` on the file and an incremental build of its target; feed back only the first error | Catches breakage at the edit that caused it |
| Stop | Run `just check`; if it fails, the agent can't end the session as "done" and must either fix it or mark the ticket blocked with the reason | Stops "done" claims on a red build |
| Lint: RT safety | Code in `engine/rt/` must be `[[clang::nonblocking]]`; a check script rejects `malloc`/`new`/`std::mutex`/Objective-C/`printf`/`std::string` construction there; RTSan catches the rest at test time | Audio-thread mistakes are the costliest bugs in this project and the easiest for an agent to introduce |
| Lint: path rule | No literal `/home/we` outside the path translator and its tests | One place for the translation (DESIGN §5.13) |

**Escalation instead of guessing.** When a ticket needs a choice the design doesn't cover, the agent writes a short decision request (options, recommendation, what it blocks) to `docs/decisions/requests/`, labels the ticket `needs-decision`, and moves to other unblocked work. Marc answers; the answer becomes an ADR.

**Review.** Your installed `code-review` skill reviews each finished ticket on two axes: repo standards and the ticket's spec. A separate RT-safety review (§7, `rt-auditor`) runs on any diff that touches `engine/rt/` or `engine/bridge/`.

## 7. Specialized agents and skills

Subagents (`.claude/agents/`), each with a narrow job and the minimum tools:
- **upstream-oracle**: answers "how does norns/SuperCollider/softcut do X?" by reading `third_party/` with the upstream map. Read-only. Returns file:line references and a short answer, so the main agent doesn't pull large upstream files into its own context.
- **rt-auditor**: reviews diffs touching the audio thread or bridge for allocation, locking, unbounded loops, and priority inversion. Read-only.
- **compat-triager**: runs the compat harness, groups failures by root cause, and drafts tickets with the affected scripts listed.
- **test-writer**: writes the failing test first for a ticket, so the implementing agent works test-first (your installed `tdd` skill).

Project skills (`.claude/skills/`) are written when a procedure has been done twice, not before:
- likely early candidates: `port-matron-subsystem`, `add-norns-binding`, `add-compat-shim`, `triage-compat-failure`, `add-differential-test`, `bump-upstream-pin`
- each skill ends with the command that proves the procedure worked

Your installed skills that fit directly: `to-tickets`, `wayfinder`, `tdd`, `code-review`, `diagnosing-bugs`, `domain-modeling` (glossary and ADRs), `git-guardrails-claude-code`, `writing-for-agents` (for CLAUDE.md and skills), `retro`.

## 8. Learning from friction

### 8.1 Capturing friction

Agents append to `docs/harness/friction.jsonl` whenever one of these happens:
- a command failed for a reason unrelated to the code being written (wrong flags, missing dependency, flaky test)
- the agent acted on a wrong assumption and had to undo work
- information was missing, wrong, or hard to find in the docs
- the same file or upstream symbol had to be searched for more than twice
- Marc corrected the agent
- a hook blocked something the agent thought was right (the hook may be wrong)

Each entry: `{ticket, time, kind, what happened, cost (rough minutes or tokens), suspected root cause, suggested fix}`. Writing an entry should take the agent under a minute; a terse entry is better than none.

### 8.2 Turning friction into harness changes

A retro runs at every milestone exit and after every 10 tickets (your installed `retro` skill, pointed at the friction log and the ledger). It groups entries by root cause and fixes each recurring group with the **strongest mechanism that works**, in this order:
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
1. Repo scaffold matching DESIGN §6; submodules pinned (norns v2.9.4, SuperCollider at the version norns uses, sc3-plugins, mi-UGens, Lua 5.3, Link, liblo, clap, clap-helpers).
2. Dependency build into the shared cache; `just build` / `just test` / `just check` working on an empty engine and plugin.
3. Root and per-directory CLAUDE.md, GLOSSARY.md, ADRs 0001–0020 from the decision log.
4. Hooks from §6, the RT-safety lint, and the git guardrails.
5. Generators for `norns-api-coverage.md` and `upstream-map.md`.
6. `friction.jsonl`, `ledger.jsonl` and the ticket template.
7. CI on GitHub Actions: macOS arm64 runner for build and tests; Linux runner for the reference-norns Docker image (built and cached in H0, used from M1).
8. Tickets for M0.

Exit criterion: an agent given only the M0 tickets can start the first spike without asking where anything is, and `just check` is green.

## 11. Agreed settings

| ID | Setting |
|---|---|
| H1 | Tickets are GitHub Issues in `marcja/morns`, managed with `gh` (REST API) |
| H2 | One agent through M1; up to three in parallel worktrees from M2 on |
| H3 | Retros are run by an agent, which proposes harness changes; Marc approves them |
