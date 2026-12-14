#!/bin/bash
# PreToolUse hook scoped to the test-writer agent (declared in its frontmatter in
# .claude/agents/test-writer.md, not in settings.json). Blocks Edit/Write/MultiEdit/
# NotebookEdit and Bash writes to repo paths outside tests/. Rules and known bypasses:
# guard.py (tests-only). Exit 2 blocks. Tested by tests/hooks/. Bash 3.2.
py=/usr/bin/python3
[ -x "$py" ] || py=python3
exec "$py" -I "$(dirname "$0")/guard.py" tests-only
