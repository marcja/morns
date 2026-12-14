#!/usr/bin/env bash
# Tests that scripts/setup-macos.sh fails closed: a download whose SHA-256
# doesn't match tools.lock must stop the script with a non-zero exit and
# install nothing. Uses a file:// fixture, so no network is needed.
# Run by `just check` (shell_tests). macOS arm64 only (setup-macos.sh refuses
# other hosts); prints SKIP elsewhere. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP test-setup-macos (needs macOS arm64)"
  exit 0
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Fixture: a tarball holding a fake `just`, listed with a wrong SHA-256.
mkdir -p "$tmp/src"
printf '#!/bin/sh\necho "just 1.59.0"\n' > "$tmp/src/just"
chmod +x "$tmp/src/just"
tar -czf "$tmp/just.tar.gz" -C "$tmp/src" just
cat > "$tmp/tools.lock" <<EOF
just=1.59.0
just_darwin_aarch64_url=file://$tmp/just.tar.gz
just_darwin_aarch64_sha256=0000000000000000000000000000000000000000000000000000000000000000
EOF

out=$(PREFIX="$tmp/prefix" bash "$here/setup-macos.sh" "$tmp/tools.lock" 2>&1)
rc=$?
fail=0
if [ $rc -eq 0 ]; then
  echo "scripts/test-setup-macos.sh:1: error: setup-macos.sh exited 0 on a SHA-256 mismatch: $out"
  fail=1
fi
if [ -e "$tmp/prefix/bin/just" ]; then
  echo "scripts/test-setup-macos.sh:1: error: setup-macos.sh installed just despite a SHA-256 mismatch"
  fail=1
fi
case $out in
  *"checksum mismatch for just"*) ;;
  *) echo "scripts/test-setup-macos.sh:1: error: no 'checksum mismatch for just' message: $out"; fail=1 ;;
esac

[ $fail = 0 ] && echo "test-setup-macos: PASS"
exit $fail
