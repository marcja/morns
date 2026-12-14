# hub/

The morns hub: an on-demand macOS app for managing scripts in the shared dust folder.
It runs the bundled maiden server and relays maiden's REPL to one running instance
(ADR 0017). Nothing is built here yet. Architecture: DESIGN §5.10a. Terms: docs/GLOSSARY.md.

## Rules

- On demand only: the plugin and its engine process work without the hub running. Quitting the hub
  stops maiden.
- maiden runs on localhost only, pointed at the morns dust folder, never a norns home path
  literal.
- Instance discovery is file-based (one JSON file per running instance), so instances never
  need to know whether the hub is running. The hub never touches the bridge shared memory.
- Out of the hub: device ownership, port allocation, anything the plugin needs to run.
- Changes to maiden itself go through `patches/`, not edits under `third_party/`.
