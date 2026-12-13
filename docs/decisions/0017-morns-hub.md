# 0017. morns hub: on-demand app for maiden and the console relay

- Status: Accepted
- Date: 2026-12-13
- Decided by: Marc
- Design reference: `docs/DESIGN.md` §5.10a (D17)

## Context

maiden is a long-running web server; plugins come and go with projects. Script editing and catalog installs are useful with no DAW open.

## Decision

A separate macOS app, opened on demand (not a login item). While open it runs maiden on `localhost:5000` against the morns dust folder and relays maiden's REPL to one running instance (the last-focused by default). Instances advertise themselves by writing `~/Library/Application Support/morns/instances/<uuid>.json` and deleting it on exit. The plugin never depends on the hub.

## Consequences

- Clear lifecycle for maiden.
- File-based discovery works regardless of start order.
- To verify in M4: whether maiden accepts a configurable data directory.

## Alternatives considered

- maiden served from the plugin: unclear ownership across instances and DAWs.
- Always-running menu-bar app: more than Marc wants.
