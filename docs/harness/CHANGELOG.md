# Harness changelog

Each harness change made in response to friction (HARNESS §8.2): date, the change, the
mechanism (test, hook/lint, recipe/script, generated doc, skill, CLAUDE.md line), and the
friction ids it addresses. The next retro checks whether those kinds came back.

| Date | Change | Mechanism | Friction ids | PR |
|---|---|---|---|---|
| 2026-12-13 | Friction log and ticket ledger in `docs/harness/*.jsonl` with schemas, `just friction` / `just ledger` helpers, validated by `just check` (`harness_logs`); migrated the coordinator's interim `out/coordinator/*.jsonl` | recipe/script + check | — | #11 |
| 2026-12-19 | M0 retro: HARNESS §4.1 coordinator practices (scratch names, merge etiquette, decision-request evidence, `! cmd`, bench baselines, usage stalls) | doc | f-20261215-2263, f-20261218-2f20, f-20261218-23ba, f-20261215-62ea, f-20261218-c5e8, f-20261218-9278 | #109 |
| 2026-12-19 | `just worktree-remove` and its test | recipe/script + test | f-20261219-6ab8 | #109 |
| 2026-12-19 | Done gate finds the marker in the ticket's worktree; decision-request evidence field; ticket form `! cmd` hint | hook + test, form | f-20261218-11b1, f-20261218-23ba, f-20261215-62ea | #132 |
