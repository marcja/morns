# 0022. `_norns.platform()` returns a new integer value on morns

- Status: Accepted (decided by Marc in issue [#18](https://github.com/marcja/morns/issues/18) on 2026-12-13)
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.13 (D22)

## Context

DESIGN §5.13 proposed that `_norns.platform()` return the string `"morns"`, but no ADR covered it. In v2.9.4, `matron/src/weaver.c` returns an **integer** platform id; the existing values distinguish norns hardware, shield and desktop/other. Core Lua and some scripts compare it numerically (`norns.platform == ...`). A string would make those comparisons fail silently, and `tonumber` or arithmetic on it would error.

## Decision

`_norns.platform()` returns a **new integer value** (the next free id) on morns. The overlay exposes `norns.is_morns` so morns-aware scripts can detect it without knowing the number.

## Consequences

- The return type is unchanged, so numeric comparisons keep working.
- Scripts that check for "real norns" treat morns as not-norns, which is accurate; hardware-only paths (gpio, battery) don't run.
- If upstream norns later assigns the same id, morns must move to another one; `norns.is_morns` hides the number from scripts.

## Alternatives considered

- B. Return an existing value (pretend to be a shield): most compatible with scripts that branch on hardware, but morns can't be told apart, and hardware-only paths may run.
- C. Return the string `"morns"` (the earlier DESIGN proposal): explicit, but it changes the type and breaks numeric comparisons.
