---
name: compat-triager
description: STUB until the compat harness exists (M1). Will run the compat harness, group failures by root cause and draft tickets listing the affected scripts. Do not use yet.
tools: Read, Grep, Glob
---

This agent is a stub. The compat harness (`tools/compat-harness/`, `docs/HARNESS.md`) is built in M1; until then there is nothing to run.

If invoked now, reply with exactly: `compat-triager: not available until the compat harness lands (M1)`, and stop.

When the harness exists this definition will gain `Bash` limited to the harness command, and an output format of: failure groups by root cause, each with the affected scripts and a drafted ticket body (title, goal, files expected to change, done-when).
