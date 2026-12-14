# Harness changelog

Each harness change made in response to friction (HARNESS §8.2): date, the change, the
mechanism (test, hook/lint, recipe/script, generated doc, skill, CLAUDE.md line), and the
friction ids it addresses. The next retro checks whether those kinds came back.

| Date | Change | Mechanism | Friction ids | PR |
|---|---|---|---|---|
| 2026-12-13 | Friction log and ticket ledger in `docs/harness/*.jsonl` with schemas, `just friction` / `just ledger` helpers, validated by `just check` (`harness_logs`); migrated the coordinator's interim `out/coordinator/*.jsonl` | recipe/script + check | — | #11 |
