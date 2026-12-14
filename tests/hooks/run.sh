#!/usr/bin/env bash
# `just test hooks`: feeds the JSON fixtures in tests/hooks/fixtures/cases.jsonl
# to the hooks in .claude/hooks/ and asserts each exit code (0 allow, 2 block);
# fails unless every rule has a passing allowed case and a blocked case.
# Portable: bash 3.2 and 5; python3 >= 3.9, stdlib only.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root" || exit 2
python3 -B tests/hooks/test_hooks.py 2>&1
