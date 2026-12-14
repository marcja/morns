#!/usr/bin/env bash
# Installs the `just check` tools on macOS arm64 at the versions in
# scripts/tools.lock: just, shellcheck and stylua as release binaries (verified
# against tools.lock's SHA-256s), clang-format from PyPI into a venv.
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

lock() {
  v=$(sed -n "s/^$1=//p" "$lockfile")
  [ -n "$v" ] || { echo "setup-macos: $1 missing from $lockfile" >&2; exit 1; }
  echo "$v"
}

[ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ] \
  || { echo "setup-macos: needs macOS arm64, got $(uname -sm)" >&2; exit 1; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# fetch NAME: download NAME's darwin arm64 archive, verify its SHA-256, print its path.
fetch() {
  url=$(lock "${1}_darwin_aarch64_url")
  sum=$(lock "${1}_darwin_aarch64_sha256")
  out="$tmp/$(basename "$url")"
  curl -fsSL --retry 3 -o "$out" "$url"
  echo "$sum  $out" | shasum -a 256 -c --quiet - >&2
  echo "$out"
}

mkdir -p "$prefix/bin"

a=$(fetch just)
tar -xzf "$a" -C "$tmp" just
install -m 0755 "$tmp/just" "$prefix/bin/just"

a=$(fetch shellcheck)
tar -xJf "$a" -C "$tmp"
install -m 0755 "$tmp/shellcheck-v$(lock shellcheck)/shellcheck" "$prefix/bin/shellcheck"

a=$(fetch stylua)
unzip -q -o "$a" -d "$tmp"
install -m 0755 "$tmp/stylua" "$prefix/bin/stylua"

python3 -m venv "$prefix/venv"
"$prefix/venv/bin/pip" install -q --disable-pip-version-check "clang-format==$(lock clang_format).*"
ln -sf "$prefix/venv/bin/clang-format" "$prefix/bin/clang-format"

echo "setup-macos: just $("$prefix/bin/just" --version | awk '{print $2}')," \
  "shellcheck $("$prefix/bin/shellcheck" --version | sed -n 's/^version: //p')," \
  "stylua $("$prefix/bin/stylua" --version | awk '{print $2}')," \
  "clang-format $("$prefix/bin/clang-format" --version | sed -n 's/.*version \([0-9.]*\).*/\1/p')"
echo "PATH: $prefix/bin"
