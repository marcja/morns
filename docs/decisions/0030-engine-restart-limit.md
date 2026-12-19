# 0030. Engine supervisor stops after 3 consecutive failed restarts

- Status: Proposed (decided by Marc in the GUI design review on 2026-12-17; Marc flips it to Accepted on merge)
- Date: 2026-12-17
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.1 (D30); `docs/design/GUI-SPEC.md` §6.6

## Context

DESIGN.md §5.1 says the shell respawns the engine when its heartbeat is lost. With no limit, an engine that crashes on startup (a bad script or class library) respawns forever and the window shows RESTARTING with no way forward.

## Decision

After 3 consecutive failed restarts the shell stops respawning and reports `failed`. The GUI shows ENGINE STOPPED with an OPEN LOG button. The count resets when the engine reaches `ready`.

## Consequences

- A crash loop ends in a visible, explainable state instead of silent churn.
- The supervisor tracks consecutive failures; loading another script (or reopening the plugin) starts a fresh attempt.

## Alternatives considered

- Unlimited restarts: hides the problem and burns CPU.
- Stop after the first failure: one transient crash would need manual recovery.
