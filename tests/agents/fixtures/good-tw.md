---
name: test-writer
description: x
tools: Edit, Write, Bash
hooks:
  PreToolUse:
    - matcher: "Edit|Write|MultiEdit|NotebookEdit|Bash"
      hooks:
        - type: command
          command: "exec /bin/bash .claude/hooks/tests-only.sh"
---
TESTS RED
