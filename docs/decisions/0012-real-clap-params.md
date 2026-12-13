# 0012. Expose each script's real params as CLAP params

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.11 (D12)

## Context

norns params are created dynamically by each script. CLAP allows the parameter list to change while the plugin is deactivated.

## Decision

Each norns param becomes a CLAP param with its real name, range, stepped flag and unit text; its group becomes the CLAP `module` path. IDs are stable hashes of (script, param id). On script load the shell calls `host->restart()`, rescans with `CLAP_PARAM_RESCAN_ALL` while deactivated, and reactivates. Hide/show use `CLAP_PARAM_IS_HIDDEN` with `RESCAN_INFO`. Script-side changes go back to the host as param events.

## Consequences

- Automation lanes show real names and groups.
- Script load already means silence while sclang boots, so the restart cycle adds no new interruption.
- Params created after `init()` need batching through the restart cycle.

## Alternatives considered

- A fixed bank of 64 generic slots with HOST MAP: only needed for VST3, which is out of scope (ADR 0016).
