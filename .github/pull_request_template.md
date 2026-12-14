## Ticket

Closes #

## Done-when command

<!-- The ticket's exact "done when" command and the last lines of its output. -->

```
```

## Checklist

- [ ] `just check` passes locally
- [ ] New behavior has a test
- [ ] No edits under `third_party/` or the vendored norns `lua/` tree (overlay or `patches/` instead)
- [ ] Audio-thread changes reviewed by `rt-auditor` (if `engine/rt/` or `engine/bridge/` changed)
- [ ] Ledger entry written (`just ledger ...`, a file in `docs/harness/ledger/`)
- [ ] Friction logged (`just friction ...`, a file in `docs/harness/friction/`), or none
- [ ] ADR added or updated, if a decision was made
- [ ] Compat / benchmark impact noted, if any
