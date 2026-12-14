#!/usr/bin/env bash
# Formats our C/C++/Objective-C (clang-format) and Lua (stylua).
#   fmt.sh            rewrite files in place (`just fmt`)
#   fmt.sh --check    change nothing; print file:line for each unformatted file
#                     and exit non-zero (`just check`)
# Only files we own: tracked or new, never ignored, never under third_party/.
# Fails if a tool's version differs from scripts/tools.lock (clang-format is
# compared on major.minor). When the stylua on PATH is not the pinned version,
# the pinned release binary is downloaded (SHA-256 verified against tools.lock)
# into ${XDG_CACHE_HOME:-$HOME/.cache}/morns/tools/stylua-<version>-<platform>/
# and used instead, so a newer Homebrew stylua never changes `just check`.
# MORNS_TOOLS_LOCK and MORNS_TOOLS_CACHE override the lock file and cache dir
# (used by scripts/test-fmt-stylua.sh). Portable: bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
check=0
[ "${1:-}" = "--check" ] && check=1

lockfile=${MORNS_TOOLS_LOCK:-scripts/tools.lock}
lock() { sed -n "s/^$1=//p" "$lockfile"; }

# pinned_stylua: print the path of a stylua at the pinned version: the one on
# PATH if it matches, else the verified cached download. Non-zero on failure.
pinned_stylua() {
  want=$(lock stylua)
  have=$(stylua --version 2>/dev/null | awk '{print $2}')
  if [ "$have" = "$want" ]; then command -v stylua; return 0; fi
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) plat=darwin_aarch64 ;;
    Linux-x86_64) plat=linux_x86_64 ;;
    Linux-aarch64 | Linux-arm64) plat=linux_aarch64 ;;
    *) echo "scripts/tools.lock:1: error: stylua $want required, found '${have:-none}' (no pinned binary for $(uname -sm))" >&2; return 1 ;;
  esac
  url=$(lock "stylua_${plat}_url")
  sum=$(lock "stylua_${plat}_sha256")
  if [ -z "$url" ] || [ -z "$sum" ]; then
    echo "$lockfile:1: error: stylua_${plat}_url/_sha256 missing" >&2; return 1
  fi
  dir=${MORNS_TOOLS_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/morns/tools}/stylua-$want-$plat
  # The cached binary is trusted only if it still reports the pinned version.
  if [ -x "$dir/stylua" ] && [ "$("$dir/stylua" --version 2>/dev/null | awk '{print $2}')" = "$want" ]; then
    echo "$dir/stylua"; return 0
  fi
  tmp=$(mktemp -d) || return 1
  if ! curl -fsSL --retry 3 -o "$tmp/stylua.zip" "$url"; then
    echo "scripts/tools.lock:1: error: stylua download failed: $url" >&2; rm -rf "$tmp"; return 1
  fi
  if ! echo "$sum  $tmp/stylua.zip" | shasum -a 256 -c --quiet - >/dev/null 2>&1; then
    echo "scripts/tools.lock:1: error: stylua checksum mismatch ($url)" >&2; rm -rf "$tmp"; return 1
  fi
  if ! python3 -I -c 'import sys,zipfile; zipfile.ZipFile(sys.argv[1]).extract("stylua", sys.argv[2])' "$tmp/stylua.zip" "$tmp"; then
    echo "scripts/tools.lock:1: error: stylua archive has no stylua binary" >&2; rm -rf "$tmp"; return 1
  fi
  chmod 0755 "$tmp/stylua"
  mkdir -p "$dir" && mv -f "$tmp/stylua" "$dir/stylua"; r=$?
  rm -rf "$tmp"
  [ $r = 0 ] || return 1
  echo "$dir/stylua"
}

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
  stylua=$(pinned_stylua) || exit 1
  if [ $check = 1 ]; then
    # shellcheck disable=SC2086
    "$stylua" --check $luafiles || rc=1
  else
    # shellcheck disable=SC2086
    "$stylua" $luafiles || rc=1
  fi
fi
exit $rc
