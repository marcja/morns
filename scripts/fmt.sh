#!/usr/bin/env bash
# Formats our C/C++/Objective-C (clang-format) and Lua (stylua).
#   fmt.sh            rewrite files in place (`just fmt`)
#   fmt.sh --check    change nothing; print file:line for each unformatted file
#                     and exit non-zero (`just check`)
# Only files we own: tracked or new, never ignored, never under third_party/.
# Fails if a tool's version differs from scripts/tools.lock (clang-format is
# compared on major.minor). Portable: bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
check=0
[ "${1:-}" = "--check" ] && check=1

lock() { sed -n "s/^$1=//p" scripts/tools.lock; }

own_files() { git ls-files --cached --others --exclude-standard -- "$@" | /usr/bin/grep -v '^third_party/'; }

rc=0
cfiles=$(own_files '*.c' '*.cc' '*.cpp' '*.h' '*.hpp' '*.m' '*.mm')
luafiles=$(own_files '*.lua')

if [ -n "$cfiles" ]; then
  want=$(lock clang_format)
  have=$(clang-format --version 2>/dev/null | sed -n 's/.*version \([0-9]*\.[0-9]*\).*/\1/p')
  if [ "$have" != "$want" ]; then
    echo "scripts/tools.lock:1: error: clang-format $want.x required, found '${have:-none}'"
    exit 1
  fi
  if [ $check = 1 ]; then
    # shellcheck disable=SC2086
    clang-format --dry-run -Werror $cfiles || rc=1
  else
    # shellcheck disable=SC2086
    clang-format -i $cfiles || rc=1
  fi
fi

if [ -n "$luafiles" ]; then
  want=$(lock stylua)
  have=$(stylua --version 2>/dev/null | awk '{print $2}')
  if [ "$have" != "$want" ]; then
    echo "scripts/tools.lock:1: error: stylua $want required, found '${have:-none}'"
    exit 1
  fi
  if [ $check = 1 ]; then
    # shellcheck disable=SC2086
    stylua --check $luafiles || rc=1
  else
    # shellcheck disable=SC2086
    stylua $luafiles || rc=1
  fi
fi
exit $rc
