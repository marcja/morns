# 0024. Harness: merge-gate hook, narrowed push rule, automatic friction and token capture

- Status: Accepted (decided by Marc in issue [#20](https://github.com/marcja/morns/issues/20) on 2026-12-13)
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/HARNESS.md` §6; `docs/DESIGN.md` §11 (D24)

## Context

HARNESS §9 says adding or removing a hook needs Marc. The Phase 1 harness red team (S2, S3, S9, S11) found:

- Agents use Marc's `gh` credentials, and CODEOWNERS (`* @marcja`) can't tell an agent from Marc. The rule "don't merge PRs that weaken hooks or change ADRs" was prose only; an agent could edit `.claude/hooks/*.sh` in a PR and the coordinator could merge it.
- HARNESS §6 said "Block `git push`", while issue #8 and the kickoff say block push **to main** (implementers must push branches). The installed `git-guardrails-claude-code` skill blocks every push, isn't registered in its plugin, and its setup writes to `~/.claude`, the wrong config path on Marc's machine.
- Agents have no documented way to read their own token cost, and friction capture is self-reported, so it will decay.

## Decision

1. **Merge gate.** A PreToolUse Bash hook on `gh pr merge` and `gh api .../merge` runs `gh pr diff --name-only` and refuses if the PR touches `.claude/**`, `docs/decisions/**`, lint scripts, `.github/**` or DESIGN §11, with the message "leave for Marc".
2. **Narrowed push rule.** A project PreToolUse Bash hook (not the installed skill) blocks push to `main`/`HEAD:main`, force pushes, remote branch deletion, `reset --hard`, `clean -f`, `branch -D`, and `checkout .`/`restore .`. `git push -u origin <feature-branch>` is allowed.
3. **Automatic capture.** A PostToolUseFailure hook appends failed commands to `docs/harness/friction.jsonl`. A SubagentStop hook parses the usage fields in `transcript_path` into the ledger's token cost.

The Stop-hook redesign raised later on issue #20 is **not** part of this decision; it's asked separately in issue [#31](https://github.com/marcja/morns/issues/31).

## Consequences

- The merge rules become a mechanism rather than prose; PRs touching the gated paths (including this kind of ADR PR) are merged only by Marc.
- Implementers can push feature branches; destructive git actions stay with Marc.
- Friction and token cost are recorded without relying on agents to self-report.
- These hooks land as a follow-up ticket; #8 builds the hooks HARNESS §6 already lists.

## Alternatives considered

- 4. Do nothing and keep the rules as prose: costs nothing now, but the rules decay.
- Install the `git-guardrails-claude-code` skill as written: blocks every push, including feature branches, and writes to the wrong config path.
