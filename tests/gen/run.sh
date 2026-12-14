#!/usr/bin/env bash
# Fixture tests for tools/gen (the docs/generated/ generators): weaver.c
# registration and callback parsing, the C/C++ symbol index, coverage status
# rules, the survey loader and `just gen --check` drift detection.
# Fixtures are .c.txt/.cpp.txt so clang-format (just fmt) leaves their shapes alone.
# Portable: bash 3.2 and 5; python3 >= 3.9, stdlib only.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root" || exit 2
python3 -B tests/gen/test_gen.py 2>&1
