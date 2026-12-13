# 0013. Shared dust folder at ~/Documents/morns/dust

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.12 (D13)

## Context

Users install and edit scripts by hand. 27% of catalog scripts hardcode `/home/we/...` paths.

## Decision

All instances share `~/Documents/morns/dust/` (`code/`, `data/`, `audio/`). The virtual norns home `/home/we` maps to `~/Documents/morns/`, translated in one C function used by Lua's io/os, sclang file primitives, scsynth buffer I/O and shell command strings.

## Consequences

- Scripts and data are easy to find in Finder.
- One translation function, linted so `/home/we` appears nowhere else.

## Alternatives considered

- Per-instance dust folders: duplicate installs and confusing data locations.
- Creating a real `/home/we`: needs admin changes to macOS automount.
