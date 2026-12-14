# 0026. Harness: marker-based Stop/SubagentStop done gate

- Status: Accepted (decided by Marc in issue [#31](https://github.com/marcja/morns/issues/31) on 2026-12-14)
- Date: 2026-12-14
- Decided by: Marc
- Design reference: `docs/HARNESS.md` §6; `docs/DESIGN.md` §11 (D26)

## Context

HARNESS §6 planned a Stop hook that runs `just check`. Raised on issue #20 after its original options, and asked separately (ADR 0024 leaves it out), this can't be built as written:

- `Stop` fires at the end of **every** turn, so `just check` would run for about 2 minutes on each coordinator turn, including turns that only ask Marc a question or file a decision request with a red tree.
- A test-writer must end with failing tests, so it could never stop.
- Implementers are subagents, which fire `SubagentStop`, not `Stop`.
- "Ticket marked blocked" has no local signal.

## Decision

Replace "Stop: run `just check`" with a hardened, marker-based done gate:

1. **Done is an explicit act.** `just done <n>` runs `just check` (plus the ticket's done-when command) and writes `out/tickets/<n>.json` with `{sha, tree hash, check}`. `just blocked <n> "<reason>"` writes the same file with the reason.
2. **Stop and SubagentStop only verify**, in milliseconds. When the agent's last message says `TICKET DONE` or `TICKET BLOCKED`, they require a marker whose `sha` and tree hash match a clean tree (and `check: PASS` for done). Any other stop is allowed.
3. The hooks exit at once when `stop_hook_active` is set or no `justfile` exists. A test-writer's `TESTS RED` handoff is exempt.
4. **Hardening.** A PreToolUse hook blocks Edit, Write and Bash writes to `out/tickets/` except through `just`. The CI `check` job must be green before merge (already the ruleset).

## Consequences

- "Done" claims on a red build are stopped, without a multi-minute check on every turn, and test-first work doesn't deadlock.
- The gate covers subagents as well as the coordinator.
- A "done" claim made in other words isn't gated; CI and the PR review catch it.
- The justfile gains `done` and `blocked` recipes; the hooks land with the Stop-gate ticket split out of #8.

## Alternatives considered

- B. Run `just check` in Stop only when the tree changed since the last green check: simpler, but still slow, and it still deadlocks test-first work.
- C. No Stop gate; rely on CI plus review: removes a planned guardrail.
