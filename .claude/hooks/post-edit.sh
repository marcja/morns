#!/bin/bash
# PostToolUse hook for Edit/Write/MultiEdit (HARNESS §6): format the edited
# file, then check it cheaply, and feed back only the first error.
#   C/C++/ObjC  clang-format -i (only at the scripts/tools.lock version), then an
#               incremental `just build` if build/ is already configured
#   Lua         stylua (only at the locked version)
#   shell       shfmt -i 2 -ci -w if installed, then shellcheck
#   Python      syntax check
# Never blocks on a missing tool. Files outside the repo or under third_party/
# are left alone. On an error it exits 2: the tool already ran, so this only
# shows the error to the agent. MORNS_HOOK_NO_BUILD=1 skips the build (tests).
# Registered in .claude/settings.json; tested by tests/hooks/. Bash 3.2.
set -u
py=/usr/bin/python3
[ -x "$py" ] || py=python3
# file_path<TAB>cwd from the hook input
info=$("$py" -I -c 'import json,sys
d=json.load(sys.stdin); t=d.get("tool_input") or {}
print("%s\t%s" % (t.get("file_path") or "", d.get("cwd") or ""))' 2>/dev/null) || exit 0
file=${info%%	*}
cwd=${info#*	}
[ -n "$file" ] || exit 0
[ -n "$cwd" ] || cwd=$PWD
case $file in /*) ;; *) file=$cwd/$file ;; esac
[ -f "$file" ] || exit 0
root=$(git -C "$cwd" rev-parse --show-toplevel 2>/dev/null) || exit 0
sup=$(git -C "$root" rev-parse --show-superproject-working-tree 2>/dev/null)
[ -n "$sup" ] && root=$sup
root=$(cd "$root" && pwd -P)
file=$(cd "$(dirname "$file")" && pwd -P)/$(basename "$file")
case $file in "$root"/third_party/*) exit 0 ;; "$root"/*) ;; *) exit 0 ;; esac
rel=${file#"$root"/}

lock() { sed -n "s/^$1=//p" "$root/scripts/tools.lock" 2>/dev/null; }
fail() { # first error only: at most 12 lines
  printf '%s\n' "$1" | head -12 >&2
  exit 2
}

case $rel in
  *.c | *.cc | *.cpp | *.h | *.hpp | *.m | *.mm)
    if command -v clang-format >/dev/null 2>&1; then
      have=$(clang-format --version 2>/dev/null | sed -n 's/.*version \([0-9]*\.[0-9]*\).*/\1/p')
      [ "$have" = "$(lock clang_format)" ] && (cd "$root" && clang-format -i "$rel")
    fi
    if [ "${MORNS_HOOK_NO_BUILD:-0}" != 1 ] && [ -f "$root/build/build.ninja" ] \
      && command -v just >/dev/null 2>&1; then
      out=$(cd "$root" && just build 2>&1) || fail "$(printf '%s\n' "$out" | /usr/bin/grep -v '^error: [Rr]ecipe')"
    fi
    ;;
  *.lua)
    if command -v stylua >/dev/null 2>&1; then
      have=$(stylua --version 2>/dev/null | awk '{print $2}')
      if [ "$have" = "$(lock stylua)" ]; then
        out=$(cd "$root" && stylua "$rel" 2>&1) || fail "$rel: stylua: $out"
      fi
    fi
    ;;
  *.sh)
    command -v shfmt >/dev/null 2>&1 && shfmt -i 2 -ci -w "$file" >/dev/null 2>&1
    if command -v shellcheck >/dev/null 2>&1; then
      out=$(cd "$root" && shellcheck -f gcc -x "$rel" 2>&1) || fail "$out"
    fi
    ;;
  *.py)
    out=$("$py" -I -c 'import ast,sys
f=sys.argv[1]
try:
    ast.parse(open(f, encoding="utf-8").read(), f)
except SyntaxError as e:
    print("%s:%s:%s: error: %s" % (sys.argv[2], e.lineno, e.offset or 0, e.msg)); sys.exit(1)' "$file" "$rel" 2>&1) || fail "$out"
    ;;
esac
exit 0
