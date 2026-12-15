#!/bin/bash
# PreToolUse hook for SubagentHandback: the done gate (ADR 0026) on the
# subagent's report (tool_input.message) before it is delivered. A TICKET DONE
# or TICKET BLOCKED claim needs a matching out/tickets/<n>.json; SubagentStop
# (stop.sh) is the backup. Rules: done_gate.py. Exit 2 blocks. Registered in
# .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
exec "$py" -I -B "$(dirname "$0")/done_gate.py" handback
