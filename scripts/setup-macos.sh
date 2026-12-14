#!/usr/bin/env bash
# Installs the `just check` tools on macOS arm64 at the versions in
# scripts/tools.lock: just, shellcheck and stylua as release binaries (verified
# against tools.lock's SHA-256s), clang-format from PyPI into a venv (exact
# version and wheel SHA-256 from tools.lock, pip --require-hashes).
# Fails closed: any download or checksum error stops the script, non-zero.
# Used by CI (.github/workflows/ci.yml) on the macos-15 runner, whose image
# already has cmake, ninja, jq, git and python3. Local Macs use Homebrew.
#   setup-macos.sh [path/to/tools.lock]
# PREFIX (default ~/.local/share/morns-tools) gets bin/ and a venv; the script
# prints "PATH: <prefix>/bin" last so the caller can add it to PATH.
# Portable: bash 3.2/5.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
lockfile=${1:-$here/tools.lock}
prefix=${PREFIX:-$HOME/.local/share/morns-tools}

# lock NAME: set $v to NAME's value in tools.lock, or exit. Not called inside
# $(...): a subshell would swallow the exit (set -e is off there).
lock() {
  v=$(sed -n "s/^$1=//p" "$lockfile")
  [ -n "$v" ] || { echo "setup-macos: $1 missing from $lockfile" >&2; exit 1; }
}

[ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ] \
  || { echo "setup-macos: needs macOS arm64, got $(uname -sm)" >&2; exit 1; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# fetch NAME: download NAME's darwin arm64 archive and verify its SHA-256 (exits
# on any failure); sets $a to its path. Called directly, never in $(...).
fetch() {
  lock "${1}_darwin_aarch64_url"; url=$v
  lock "${1}_darwin_aarch64_sha256"; sum=$v
  a="$tmp/$(basename "$url")"
  curl -fsSL --retry 3 -o "$a" "$url" || { echo "setup-macos: download failed: $url" >&2; exit 1; }
  echo "$sum  $a" | shasum -a 256 -c --quiet - >&2 \
    || { echo "setup-macos: checksum mismatch for $1 ($url)" >&2; exit 1; }
}

mkdir -p "$prefix/bin"

fetch just
tar -xzf "$a" -C "$tmp" just
install -m 0755 "$tmp/just" "$prefix/bin/just"

fetch shellcheck
lock shellcheck
tar -xJf "$a" -C "$tmp"
install -m 0755 "$tmp/shellcheck-v$v/shellcheck" "$prefix/bin/shellcheck"

fetch stylua
unzip -q -o "$a" -d "$tmp"
install -m 0755 "$tmp/stylua" "$prefix/bin/stylua"

lock clang_format_pypi; cf=$v
lock clang_format
case $cf in "$v".*) ;; *) echo "setup-macos: clang_format_pypi $cf is not clang_format $v.x" >&2; exit 1 ;; esac
lock clang_format_pypi_darwin_aarch64_sha256
printf 'clang-format==%s --hash=sha256:%s\n' "$cf" "$v" > "$tmp/clang-format.txt"
python3 -m venv "$prefix/venv"
"$prefix/venv/bin/pip" install -q --disable-pip-version-check --no-deps --only-binary :all: \
  --require-hashes -r "$tmp/clang-format.txt"
ln -sf "$prefix/venv/bin/clang-format" "$prefix/bin/clang-format"

echo "setup-macos: just $("$prefix/bin/just" --version | awk '{print $2}')," \
  "shellcheck $("$prefix/bin/shellcheck" --version | sed -n 's/^version: //p')," \
  "stylua $("$prefix/bin/stylua" --version | awk '{print $2}')," \
  "clang-format $("$prefix/bin/clang-format" --version | sed -n 's/.*version \([0-9.]*\).*/\1/p')"
echo "PATH: $prefix/bin"
