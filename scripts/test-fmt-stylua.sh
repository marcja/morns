#!/usr/bin/env bash
# shellcheck disable=SC2016,SC2015
# Tests that scripts/fmt.sh uses the stylua pinned in tools.lock even when a
# wrong-version stylua is first on PATH, and fails closed on a SHA-256 mismatch.
# Uses a file:// fixture lock and a temp cache, so no network is needed.
# Run by `just check` (shell_tests). Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64) plat=darwin_aarch64 ;;
  Linux-x86_64) plat=linux_x86_64 ;;
  Linux-aarch64 | Linux-arm64) plat=linux_aarch64 ;;
  *) echo "SKIP test-fmt-stylua (no pinned stylua for $(uname -sm))"; exit 0 ;;
esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0
bad() { echo "scripts/test-fmt-stylua.sh:1: error: $1"; fail=1; }

# Fixture: a zip holding a fake "pinned" stylua 2.6.0 that logs its use, and a
# wrong-version stylua 2.7.0 first on PATH.
mkdir -p "$tmp/src" "$tmp/wrongbin"
printf '#!/bin/sh\n[ "$1" = --version ] && { echo "stylua 2.6.0"; exit 0; }\necho pinned-used >> "%s/used"\nexit 0\n' "$tmp" > "$tmp/src/stylua"
chmod +x "$tmp/src/stylua"
printf '#!/bin/sh\n[ "$1" = --version ] && { echo "stylua 2.7.0"; exit 0; }\necho wrong-used >> "%s/used"\nexit 1\n' "$tmp" > "$tmp/wrongbin/stylua"
chmod +x "$tmp/wrongbin/stylua"
python3 -I -c 'import sys,zipfile; z=zipfile.ZipFile(sys.argv[1],"w"); z.write(sys.argv[2],"stylua")' "$tmp/stylua.zip" "$tmp/src/stylua"
sum=$(shasum -a 256 "$tmp/stylua.zip" | awk '{print $1}')

mklock() { # mklock SHA
  printf 'stylua=2.6.0\nstylua_%s_url=file://%s/stylua.zip\nstylua_%s_sha256=%s\nclang_format=23.1\n' "$plat" "$tmp" "$plat" "$1" > "$tmp/tools.lock"
}

run() { PATH="$tmp/wrongbin:$PATH" MORNS_TOOLS_LOCK="$tmp/tools.lock" MORNS_TOOLS_CACHE="$tmp/cache" bash "$here/fmt.sh" --check 2>&1; }

mklock "$sum"
out=$(run); rc=$?
[ $rc -eq 0 ] || bad "fmt.sh failed with a wrong-version stylua first on PATH: $out"
[ -f "$tmp/used" ] && /usr/bin/grep -q pinned-used "$tmp/used" || bad "pinned stylua was not used"
/usr/bin/grep -q wrong-used "$tmp/used" 2>/dev/null && bad "wrong-version stylua was used"

# Bad checksum: must fail closed and cache nothing.
rm -rf "$tmp/cache" "$tmp/used"
mklock 0000000000000000000000000000000000000000000000000000000000000000
out=$(run); rc=$?
[ $rc -ne 0 ] || bad "fmt.sh exited 0 on a SHA-256 mismatch"
case $out in *"checksum mismatch"*) ;; *) bad "no 'checksum mismatch' message: $out" ;; esac
[ -e "$tmp/cache" ] && [ -n "$(ls -A "$tmp/cache" 2>/dev/null)" ] && bad "cached a binary despite a SHA-256 mismatch"

[ $fail = 0 ] && echo "test-fmt-stylua: PASS"
exit $fail
