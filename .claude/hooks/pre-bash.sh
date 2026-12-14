#!/bin/bash
# PreToolUse hook for Bash: the narrowed git rule (ADR 0024) and the /goal
# guard (HARNESS §5a). Blocks push to main, force push, remote branch deletion,
# reset --hard, clean -f, branch -D, checkout ./restore . and, while
# bench/.goal-active exists, commands naming bench/ or tests/golden/ (except
# just bench / just goal-check), and writes to out/tickets/ except through
# just done/blocked (ADR 0026). Rules and known bypasses: guard.py. Exit 2
# blocks. Registered in .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
exec "$py" -I "$(dirname "$0")/guard.py" bash
