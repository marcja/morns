#!/bin/bash
# Stop and SubagentStop hook: the done gate (ADR 0026, HARNESS §6). When the
# agent's last message claims TICKET DONE or TICKET BLOCKED on a ticket/<n>-*
# branch, require out/tickets/<n>.json from `just done`/`just blocked` that
# matches HEAD and a clean tree; every other stop passes. Blocks with JSON
# {"decision":"block"} on stdout. Rules: done_gate.py. Registered in
# .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
exec "$py" -I -B "$(dirname "$0")/done_gate.py" stop
