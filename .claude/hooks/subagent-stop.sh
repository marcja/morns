#!/bin/bash
# SubagentStop hook: sums the subagent transcript's token usage into a ledger
# draft, out/harness/ledger-drafts.jsonl (ADR 0024; HARNESS §1). Details:
# capture.py. Never blocks (exit 0).
# Registered in .claude/settings.json; tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
"$py" -I "$(dirname "$0")/capture.py" subagent
exit 0
