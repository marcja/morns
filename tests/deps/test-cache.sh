#!/usr/bin/env bash
# ok/bad only echo, so `test && ok || bad` is a safe if-then-else here.
# shellcheck disable=SC2015
# Self-test for the dependency cache (scripts/deps/): key computation, cache
# hit/miss, atomic install, patches and the build lock. Uses a throwaway repo
# with a fake dependency set, so it builds nothing real and runs anywhere.
# Portable: bash 3.2 and 5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/deps-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fails=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
sha256() { if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1"; else sha256sum "$1"; fi | awk '{print $1}'; }

# --- a fake repo: the real scripts/deps framework plus one fake set ----------
repo=$tmp/repo
mkdir -p "$repo/scripts/deps" "$repo/cmake" "$repo/patches"
cp "$root/scripts/quiet-run.sh" "$repo/scripts/"
cp "$root/scripts/deps/common.sh" "$root/scripts/deps/deps.sh" "$repo/scripts/deps/"
echo "fake: fakedep" > "$repo/scripts/deps/sets.txt"
cat > "$repo/scripts/deps/fakedep.sh" <<'EOS'
DEP_SOURCE=lock:fakedep
dep_build() {
  sleep "${FAKE_SLEEP:-0}"
  echo "build $$" >> "$FAKE_COUNTER"
  [ "${FAKE_FAIL:-0}" = 1 ] && { echo "fakedep.c:1:1: error: told to fail"; return 1; }
  mkdir -p "$STAGE/share"
  cp "$SRC/hello.txt" "$STAGE/share/hello.txt"
}
EOS
mkdir -p "$tmp/tarball/fakedep-1.0"
echo "hello" > "$tmp/tarball/fakedep-1.0/hello.txt"
(cd "$tmp/tarball" && tar czf "$tmp/fakedep-1.0.tar.gz" fakedep-1.0)
lockline="fakedep 1.0 file://$tmp/fakedep-1.0.tar.gz $(sha256 "$tmp/fakedep-1.0.tar.gz")"
echo "$lockline" > "$repo/cmake/sources.lock"
git -C "$repo" init -q && git -C "$repo" add -A

export XDG_CACHE_HOME=$tmp/xdg
export MORNS_LOG_DIR=$tmp/logs
export FAKE_COUNTER=$tmp/counter
export MACOSX_DEPLOYMENT_TARGET=13.0
: > "$FAKE_COUNTER"
deps() { bash "$repo/scripts/deps/deps.sh" "$@"; }
builds() { wc -l < "$FAKE_COUNTER" | tr -d ' '; }
cache=$XDG_CACHE_HOME/morns/deps

# --- 1. key: stable, and changes when each input changes ---------------------
k0=$(deps --key fake)
[ -n "$k0" ] && [ "$(deps --key fake)" = "$k0" ] && ok "key is stable" || bad "key is stable ($k0)"
case $k0 in fake-????????????????) ok "key is <set>-<16 hex>";; *) bad "key format ($k0)";; esac
deps --manifest fake | grep -q "$repo" && bad "manifest has no absolute repo paths" || ok "manifest has no absolute repo paths"

changed() { # changed NAME: key must differ from k0, then the caller restores
  k=$(deps --key fake)
  [ -n "$k" ] && [ "$k" != "$k0" ] && ok "key changes: $1" || bad "key changes: $1 ($k)"
}
cp "$repo/scripts/deps/fakedep.sh" "$tmp/fakedep.sh.orig"
echo "# tweak" >> "$repo/scripts/deps/fakedep.sh"; changed "dep script"
cp "$tmp/fakedep.sh.orig" "$repo/scripts/deps/fakedep.sh"
echo "# tweak" >> "$repo/scripts/deps/common.sh"; changed "common.sh (build flags)"
cp "$root/scripts/deps/common.sh" "$repo/scripts/deps/common.sh"
echo "${lockline/fakedep 1.0 /fakedep 1.1 }" > "$repo/cmake/sources.lock"; changed "sources.lock entry"
echo "$lockline" > "$repo/cmake/sources.lock"
echo "unrelated 1.0 file:///x 00" >> "$repo/cmake/sources.lock"
[ "$(deps --key fake)" = "$k0" ] && ok "key ignores other sources.lock entries" || bad "key ignores other sources.lock entries"
echo "$lockline" > "$repo/cmake/sources.lock"
mkdir -p "$repo/patches/fakedep"; echo x > "$repo/patches/fakedep/0001-x.patch"; changed "patches/<dep>"
rm -rf "$repo/patches/fakedep"
MACOSX_DEPLOYMENT_TARGET=14.0 changed "MACOSX_DEPLOYMENT_TARGET"
mkdir -p "$tmp/fakebin"
printf '#!/bin/sh\ncase "$*" in *sdk-version*) echo 99.0;; *) echo "Fake clang 1.0";; esac\n' > "$tmp/fakebin/xcrun"
chmod +x "$tmp/fakebin/xcrun"
PATH="$tmp/fakebin:$PATH" changed "toolchain / SDK"
[ "$(deps --key fake)" = "$k0" ] && ok "key restored" || bad "key restored"

# submodule pins: a gitlink in the index is part of the key
echo "fake: fakedep subdep" > "$repo/scripts/deps/sets.txt"
echo "DEP_SOURCE=submodule:third_party/subdep" > "$repo/scripts/deps/subdep.sh"
git -C "$repo" update-index --add --cacheinfo "160000,1111111111111111111111111111111111111111,third_party/subdep"
ks1=$(deps --key fake)
git -C "$repo" update-index --add --cacheinfo "160000,2222222222222222222222222222222222222222,third_party/subdep"
ks2=$(deps --key fake)
[ -n "$ks1" ] && [ -n "$ks2" ] && [ "$ks1" != "$ks2" ] && ok "key changes: submodule pin" || bad "key changes: submodule pin ($ks1 $ks2)"
git -C "$repo" rm -q --cached third_party/subdep
rm "$repo/scripts/deps/subdep.sh"
echo "fake: fakedep" > "$repo/scripts/deps/sets.txt"

# --- 2. miss, build, hit -----------------------------------------------------
deps --check fake >/dev/null; rc=$?
[ $rc -eq 1 ] && ok "--check on a miss exits 1" || bad "--check on a miss exits 1 (got $rc)"
out=$(deps fake); rc=$?
[ $rc -eq 0 ] && [ "$(builds)" = 1 ] && ok "miss builds once" || bad "miss builds once (rc $rc, builds $(builds): $out)"
[ "$(printf '%s\n' "$out" | wc -l | tr -d ' ')" = 1 ] && ok "build prints one line" || bad "build prints one line ($out)"
[ -f "$cache/$k0/share/hello.txt" ] && ok "installed at <cache>/<key>" || bad "installed at <cache>/<key>"
[ -f "$MORNS_LOG_DIR/deps-fakedep.log" ] && ok "build log in log dir" || bad "build log in log dir"
ls -d "$cache/$k0".tmp.* "$cache/$k0".lock >/dev/null 2>&1 && bad "no tmp or lock left" || ok "no tmp or lock left"
out=$(deps fake); rc=$?
[ $rc -eq 0 ] && [ "$(builds)" = 1 ] && ok "second run is a hit" || bad "second run is a hit (rc $rc, builds $(builds))"
deps --check fake >/dev/null && ok "--check on a hit exits 0" || bad "--check on a hit exits 0"
[ "$(deps --prefix fake)" = "$cache/$k0" ] && ok "--prefix prints the cache dir" || bad "--prefix ($(deps --prefix fake))"
mkdir -p "$tmp/xdg2"
[ "$(XDG_CACHE_HOME=$tmp/xdg2 deps --prefix fake)" = "$tmp/xdg2/morns/deps/$k0" ] && ok "respects XDG_CACHE_HOME" || bad "respects XDG_CACHE_HOME"

# --- 3. patches are applied to the copy; a bad patch fails cleanly -----------
mkdir -p "$repo/patches/fakedep"
cat > "$repo/patches/fakedep/0001-greet.patch" <<'EOS'
--- a/hello.txt
+++ b/hello.txt
@@ -1 +1 @@
-hello
+hello, patched
EOS
kp=$(deps --key fake)
deps fake >/dev/null && [ "$(cat "$cache/$kp/share/hello.txt")" = "hello, patched" ] && ok "patch applied" || bad "patch applied"
[ "$(cat "$tmp/tarball/fakedep-1.0/hello.txt")" = hello ] && ok "pristine source untouched" || bad "pristine source untouched"
sed 's/^-hello$/-goodbye/' "$repo/patches/fakedep/0001-greet.patch" > "$tmp/bad.patch"
mv "$tmp/bad.patch" "$repo/patches/fakedep/0001-greet.patch"
kb=$(deps --key fake)
deps fake >/dev/null 2>&1 && bad "bad patch fails" || ok "bad patch fails"
[ -e "$cache/$kb" ] && bad "failed build leaves no cache dir" || ok "failed build leaves no cache dir"
ls -d "$cache/$kb".tmp.* "$cache/$kb".lock >/dev/null 2>&1 && bad "failed build leaves no tmp or lock" || ok "failed build leaves no tmp or lock"
rm -rf "$repo/patches/fakedep"

# --- 4. failing build: one summary line naming the log, no cache dir ---------
echo "# v2" >> "$repo/scripts/deps/fakedep.sh"
kf=$(deps --key fake)
out=$(FAKE_FAIL=1 deps fake 2>&1); rc=$?
[ $rc -ne 0 ] && ok "failing build exits non-zero" || bad "failing build exits non-zero"
case $out in *"fakedep.c:1:1: error"*"DEPS fake: FAIL"*"deps-fakedep.log"*) ok "failure shows error and log";; *) bad "failure shows error and log ($out)";; esac
[ -e "$cache/$kf" ] && bad "failing build leaves no cache dir" || ok "failing build leaves no cache dir"

# --- 5. lock: concurrent misses build once; stale locks are broken -----------
: > "$FAKE_COUNTER"
FAKE_SLEEP=1 deps fake > "$tmp/a.out" 2>&1 & a=$!
sleep 0.3
FAKE_SLEEP=1 deps fake > "$tmp/b.out" 2>&1 & b=$!
wait $a; ra=$?; wait $b; rb=$?
[ $ra -eq 0 ] && [ $rb -eq 0 ] && [ "$(builds)" = 1 ] && ok "concurrent misses build once" \
  || bad "concurrent misses build once (rc $ra/$rb, builds $(builds): $(cat "$tmp/a.out" "$tmp/b.out"))"

echo "# v3" >> "$repo/scripts/deps/fakedep.sh"
ks=$(deps --key fake)
mkdir -p "$cache/$ks.lock"
sh -c 'echo $$' > "$cache/$ks.lock/pid"   # a pid that has already exited
: > "$FAKE_COUNTER"
deps fake >/dev/null 2>&1 && [ "$(builds)" = 1 ] && ok "stale lock is broken" || bad "stale lock is broken"

# --- 6. unknown set ----------------------------------------------------------
deps nosuchset >/dev/null 2>&1; rc=$?
[ $rc -eq 2 ] && ok "unknown set exits 2" || bad "unknown set exits 2 (got $rc)"

if [ $fails -eq 0 ]; then echo "deps cache self-test: PASS"; else echo "deps cache self-test: FAIL ($fails)"; fi
[ $fails -eq 0 ]
