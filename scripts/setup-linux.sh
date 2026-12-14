#!/usr/bin/env bash
# Installs the Linux tooling for the portable `just check` subset:
# just, jq, git, python3, shellcheck, and clang-format and stylua at the
# versions in scripts/tools.lock (binaries are verified against its SHA-256s).
# Used by the scripts/check-portable.sh container and by cloud-session setup.
# Debian/Ubuntu (apt), x86_64 or aarch64. Runs as root, or via sudo.
#   setup-linux.sh [path/to/tools.lock]
# PREFIX (default /usr/local) is where binaries go; clang-format is installed
# from PyPI into $PREFIX/lib/morns-tools (a venv) and linked into $PREFIX/bin.
# SHELLCHECK_ARCH=aarch64 installs the arm64 shellcheck instead: shellcheck is a
# static GHC binary that qemu-user can't run (the OOM killer stops it), so an
# emulated linux/amd64 container on an arm64 Docker host runs the native
# arm64 build of the same pinned version (see scripts/check-portable.sh).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
lockfile=${1:-$here/tools.lock}
prefix=${PREFIX:-/usr/local}
sudo=""
[ "$(id -u)" -eq 0 ] || sudo=sudo

lock() {
  v=$(sed -n "s/^$1=//p" "$lockfile")
  [ -n "$v" ] || { echo "setup-linux: $1 missing from $lockfile" >&2; exit 1; }
  echo "$v"
}

case $(uname -m) in
  x86_64 | amd64) arch=x86_64 ;;
  aarch64 | arm64) arch=aarch64 ;;
  *) echo "setup-linux: unsupported architecture $(uname -m)" >&2; exit 1 ;;
esac

export DEBIAN_FRONTEND=noninteractive
$sudo apt-get update -qq
$sudo apt-get install -y -qq --no-install-recommends \
  bash ca-certificates curl git jq python3 python3-venv unzip xz-utils >/dev/null

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# fetch NAME [ARCH]: download NAME's archive for ARCH (default: this machine's),
# verify its SHA-256 against tools.lock, print its path.
fetch() {
  a=${2:-$arch}
  url=$(lock "${1}_linux_${a}_url")
  sum=$(lock "${1}_linux_${a}_sha256")
  out="$tmp/$(basename "$url")"
  curl -fsSL --retry 3 -o "$out" "$url"
  echo "$sum  $out" | sha256sum -c --quiet - >&2
  echo "$out"
}

$sudo mkdir -p "$prefix/bin"

a=$(fetch just)
tar -xzf "$a" -C "$tmp" just
$sudo install -m 0755 "$tmp/just" "$prefix/bin/just"

a=$(fetch shellcheck "${SHELLCHECK_ARCH:-$arch}")
tar -xJf "$a" -C "$tmp"
$sudo install -m 0755 "$tmp/shellcheck-v$(lock shellcheck)/shellcheck" "$prefix/bin/shellcheck"

a=$(fetch stylua)
unzip -q -o "$a" -d "$tmp"
$sudo install -m 0755 "$tmp/stylua" "$prefix/bin/stylua"

venv="$prefix/lib/morns-tools"
$sudo python3 -m venv "$venv"
$sudo "$venv/bin/pip" install -q --disable-pip-version-check "clang-format==$(lock clang_format).*"
$sudo ln -sf "$venv/bin/clang-format" "$prefix/bin/clang-format"

echo "setup-linux: just $("$prefix/bin/just" --version | awk '{print $2}')," \
  "shellcheck $("$prefix/bin/shellcheck" --version | sed -n 's/^version: //p')," \
  "stylua $("$prefix/bin/stylua" --version | awk '{print $2}')," \
  "clang-format $("$prefix/bin/clang-format" --version | sed -n 's/.*version \([0-9.]*\).*/\1/p')"
