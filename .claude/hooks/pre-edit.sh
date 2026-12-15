#!/bin/bash
# PreToolUse hook for Edit/Write/MultiEdit/NotebookEdit (HARNESS §6, §5a).
# Blocks third_party/**, edits to accepted ADRs (except Accepted -> Superseded
# by NNNN), new ADRs written as Accepted, and bench/ + tests/golden/ while
# bench/.goal-active exists, and the done-gate markers in out/tickets/ (ADR
# 0026). Rules and known bypasses: guard.py. Exit 2 blocks.
# Registered in .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
exec "$py" -I "$(dirname "$0")/guard.py" edit
