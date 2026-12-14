#!/bin/bash
# PostToolUseFailure hook for Bash: appends a failed command to
# docs/harness/friction.jsonl as kind command-failed (ADR 0024; HARNESS
# §8.1). Noise filters and ticket rules: capture.py. Never blocks (exit 0).
# Registered in .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
"$py" -I "$(dirname "$0")/capture.py" failure
exit 0
