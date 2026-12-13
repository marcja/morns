# 0010. File-lock registry for device ownership across instances

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.10 (D10)

## Context

Two morns instances must not both drive the same grid, arc or crow.

## Decision

A small registry file in `~/Library/Application Support/morns/`, protected with `flock`, records which instance owns which device serial. First claim wins; users can move a device from SYSTEM > DEVICES. It lives in the plugin, not the hub.

## Consequences

- Works whether or not the morns hub is running.
- Stale entries are cleaned up by checking whether the owning pid is alive.

## Alternatives considered

- Ownership in the hub: grids would stop working when the hub isn't open.
