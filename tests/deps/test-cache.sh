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
cp "$root/scripts/quiet-run.sh" "$root/scripts/check.sh" "$repo/scripts/"
echo ".DS_Store" > "$repo/.gitignore"
cp "$root/scripts/deps/common.sh" "$root/scripts/deps/deps.sh" "$repo/scripts/deps/"
echo "fake: fakedep" > "$repo/scripts/deps/sets.txt"
cat > "$repo/scripts/deps/fakedep.sh" <<'EOS'
DEP_SOURCE=lock:fakedep
dep_build() {
  sleep "${FAKE_SLEEP:-0}"
  echo "build $$" >> "$FAKE_COUNTER"
  echo "$PREFIX_MAP" > "${FAKE_MAPOUT:-/dev/null}"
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

orig_cache=${XDG_CACHE_HOME:-$HOME/.cache}   # as the caller set it (may hold ..)
mkdir -p "$tmp/xdg"
XDG_CACHE_HOME=$(cd "$tmp/xdg" && pwd -P)   # canonical, as deps.sh reports it
export XDG_CACHE_HOME
export MORNS_LOG_DIR=$tmp/logs
export FAKE_COUNTER=$tmp/counter
export MACOSX_DEPLOYMENT_TARGET=14.4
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
mkdir -p "$repo/patches/fakedep"; echo junk > "$repo/patches/fakedep/.DS_Store"
[ "$(deps --key fake)" = "$k0" ] && ok "key ignores git-ignored files in patches/<dep>" || bad "key ignores git-ignored files in patches/<dep>"
echo x > "$repo/patches/fakedep/0001-x.patch"; changed "patches/<dep> (new, not yet added)"
rm -rf "$repo/patches/fakedep"
MACOSX_DEPLOYMENT_TARGET=14.0 changed "MACOSX_DEPLOYMENT_TARGET"
mkdir -p "$tmp/fakebin"
# shellcheck disable=SC2016 # the $ vars belong to the fake xcrun
printf '#!/bin/sh\ncase "$*" in *sdk-version*) echo "${SDKROOT:-99.0}";; *) echo "Fake clang ${DEVELOPER_DIR:-1.0}";; esac\n' > "$tmp/fakebin/xcrun"
chmod +x "$tmp/fakebin/xcrun"
PATH="$tmp/fakebin:$PATH" changed "toolchain / SDK"
# The build unsets SDKROOT/DEVELOPER_DIR, so the key must not see them either.
kx=$(PATH="$tmp/fakebin:$PATH" deps --key fake)
ky=$(PATH="$tmp/fakebin:$PATH" SDKROOT=/x/MacOSX1.0.sdk DEVELOPER_DIR=/x/Xcode deps --key fake)
[ "$kx" = "$ky" ] && ok "key ignores SDKROOT/DEVELOPER_DIR (the build does too)" || bad "key ignores SDKROOT/DEVELOPER_DIR ($kx $ky)"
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
[ "$(XDG_CACHE_HOME=$tmp/xdg2 deps --prefix fake)" = "$(cd "$tmp/xdg2" && pwd -P)/morns/deps/$k0" ] && ok "respects XDG_CACHE_HOME" || bad "respects XDG_CACHE_HOME"

# --- 2b. Meson sets: meson/pkgconf versions are in the key (ticket #48) -------
# A set uses Meson if a member's script has the line DEP_BUILD=meson; only
# those sets get the versions, so a Meson upgrade leaves other sets alone.
mkdir -p "$tmp/mesonbin"
for t in meson pkgconf; do
  [ $t = meson ] && v='FAKE_MESON_VER' || v='FAKE_PKGCONF_VER'
  # shellcheck disable=SC2016 # the ${..} belongs to the fake tool
  printf '#!/bin/sh\necho "%s ${%s:-1.0}"\n' "$t" "$v" > "$tmp/mesonbin/$t"
  chmod +x "$tmp/mesonbin/$t"
done
printf 'DEP_SOURCE=lock:fakedep\nDEP_BUILD=meson\ndep_build() { :; }\n' > "$repo/scripts/deps/mdep.sh"
printf 'fake: fakedep\nmfake: mdep\n' > "$repo/scripts/deps/sets.txt"
git -C "$repo" add -A
mk0=$(PATH="$tmp/mesonbin:$PATH" deps --key mfake)
mk1=$(PATH="$tmp/mesonbin:$PATH" FAKE_MESON_VER=2.0 deps --key mfake)
bk1=$(PATH="$tmp/mesonbin:$PATH" FAKE_MESON_VER=2.0 deps --key fake)
[ -n "$mk0" ] && [ "$mk0" != "$mk1" ] && ok "meson version changes a Meson set's key" || bad "meson version changes a Meson set's key ($mk0 $mk1)"
[ "$bk1" = "$k0" ] && ok "meson version leaves a non-Meson set's key alone" || bad "meson version leaves a non-Meson set's key alone ($bk1 $k0)"
mk2=$(PATH="$tmp/mesonbin:$PATH" FAKE_PKGCONF_VER=2.0 deps --key mfake)
[ -n "$mk2" ] && [ "$mk2" != "$mk0" ] && ok "pkgconf version alone changes a Meson set's key" || bad "pkgconf version alone changes a Meson set's key ($mk0 $mk2)"
# No meson or pkgconf on PATH: a Meson set must fail (exit 2), not hash an empty version.
PATH=/usr/bin:/bin "$BASH" "$repo/scripts/deps/deps.sh" --key mfake >/dev/null 2>&1; rc=$?
if PATH=/usr/bin:/bin command -v meson >/dev/null; then echo "SKIP missing-meson test (meson in /usr/bin)"
else [ $rc -eq 2 ] && ok "Meson set without meson exits 2" || bad "Meson set without meson exits 2 (got $rc)"; fi
mkdir -p "$tmp/halfbin"; cp "$tmp/mesonbin/meson" "$tmp/halfbin/"
PATH="$tmp/halfbin:/usr/bin:/bin" "$BASH" "$repo/scripts/deps/deps.sh" --key mfake >/dev/null 2>&1; rc=$?
if PATH=/usr/bin:/bin command -v pkgconf pkg-config >/dev/null; then echo "SKIP missing-pkgconf test"
else [ $rc -eq 2 ] && ok "Meson set without pkgconf exits 2" || bad "Meson set without pkgconf exits 2 (got $rc)"; fi
# The DEP_BUILD marker: matches plain, quoted, indented, export and trailing-comment forms only.
for form in 'DEP_BUILD=meson' 'DEP_BUILD="meson"' "DEP_BUILD='meson'" '  DEP_BUILD=meson' 'export DEP_BUILD=meson' 'DEP_BUILD=meson # x'; do
  printf 'DEP_SOURCE=lock:fakedep\n%s\n' "$form" > "$repo/scripts/deps/mdep.sh"
  printf 'fake: fakedep\nmfake: mdep\n' > "$repo/scripts/deps/sets.txt"
  PATH="$tmp/mesonbin:$PATH" deps --manifest mfake | /usr/bin/grep '^meson:' >/dev/null && ok "marker matches: $form" || bad "marker matches: $form"
done
for form in 'DEP_BUILD=mesonx' 'DEP_BUILD=cmake' '# DEP_BUILD=meson' 'XDEP_BUILD=meson'; do
  printf 'DEP_SOURCE=lock:fakedep\n%s\n' "$form" > "$repo/scripts/deps/mdep.sh"
  PATH="$tmp/mesonbin:$PATH" deps --manifest mfake | /usr/bin/grep '^meson:' >/dev/null && bad "marker ignores: $form" || ok "marker ignores: $form"
done
printf 'DEP_SOURCE=lock:fakedep\nDEP_BUILD=meson\ndep_build() { :; }\n' > "$repo/scripts/deps/mdep.sh"
deps --manifest mfake | /usr/bin/grep '^pkgconf:' >/dev/null && ok "Meson manifest lists pkgconf" || bad "Meson manifest lists pkgconf"
deps --manifest fake | /usr/bin/grep '^meson:' >/dev/null && bad "non-Meson manifest has no meson line" || ok "non-Meson manifest has no meson line"
printf 'fake: fakedep\n' > "$repo/scripts/deps/sets.txt"
rm "$repo/scripts/deps/mdep.sh"
git -C "$repo" add -A

# --- 2c. the cache root is canonical (no .., no symlinks) ---------------------
mkdir -p "$tmp/xdg3" "$tmp/other"
ln -s "$tmp/xdg3" "$tmp/lnk"
canon=$(cd "$tmp/xdg3" && pwd -P)
for spelling in "$tmp/other/../xdg3" "$tmp/lnk"; do
  kc=$(XDG_CACHE_HOME=$spelling deps --key fake)
  pc=$(XDG_CACHE_HOME=$spelling deps --prefix fake)
  [ "$pc" = "$canon/morns/deps/$kc" ] && ok "prefix is canonical ($spelling)" || bad "prefix is canonical ($spelling: $pc)"
  rm -rf "$tmp/map" "$canon/morns"
  XDG_CACHE_HOME=$spelling FAKE_MAPOUT=$tmp/map deps fake >/dev/null 2>&1
  case $(cat "$tmp/map" 2>/dev/null) in
    "-ffile-prefix-map=$canon/morns/deps/$kc.tmp."*"=. -fdebug-prefix-map=$canon/morns/deps/$kc.tmp."*"=.") ok "prefix map is canonical ($spelling)";;
    *) bad "prefix map is canonical ($spelling: $(cat "$tmp/map" 2>/dev/null))";;
  esac
done

# This can fail for real: it scans the base set built in the caller's cache
# for a "/../" path, and (when the caller's XDG_CACHE_HOME is non-canonical,
# as in the second done-when run) for that spelling itself. With a canonical
# cache it only checks for "/../", so a leak shows only in the dotted run.
# Built objects must not carry a non-canonical cache path. Needs the real base
# set built in the caller's cache; SKIP if it isn't.
if base=$(XDG_CACHE_HOME=$orig_cache bash "$root/scripts/deps/deps.sh" --prefix base 2>/dev/null) && [ -f "$base/lib/libopus.a" ]; then
  if strings "$base/lib/libopus.a" | /usr/bin/grep -q '/\.\./'; then
    bad "libopus.a has no non-canonical path"
  elif [ "$orig_cache" != "$(cd "$orig_cache" 2>/dev/null && pwd -P)" ] && strings "$base/lib/libopus.a" | /usr/bin/grep -qF "$orig_cache"; then
    bad "libopus.a has no non-canonical path ($orig_cache)"
  else
    ok "libopus.a has no non-canonical path"
  fi
else
  echo "SKIP libopus.a path check (base set not built)"
fi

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

newkey() { echo "# v$1" >> "$repo/scripts/deps/fakedep.sh"; ks=$(deps --key fake); : > "$FAKE_COUNTER"; }
deadpid=$(sh -c 'echo $$')   # a pid that has already exited
newkey 3
mkdir -p "$cache/$ks.lock" "$cache/$ks.tmp.$deadpid/junk"
echo "$deadpid Thu Jan  1 00:00:00 1970" > "$cache/$ks.lock/owner"
deps fake >/dev/null 2>&1 && [ "$(builds)" = 1 ] && ok "stale lock is broken" || bad "stale lock is broken"
[ -e "$cache/$ks.tmp.$deadpid" ] && bad "leftover <key>.tmp.<pid> is removed" || ok "leftover <key>.tmp.<pid> is removed"

# Two waiters see the same dead owner. The first breaks it and takes the lock;
# the second must not break the first's live lock (the break delay widens
# the window between reading the owner and breaking it).
newkey 4
mkdir -p "$cache/$ks.lock"
echo "$deadpid Thu Jan  1 00:00:00 1970" > "$cache/$ks.lock/owner"
MORNS_DEPS_TEST_BREAK_DELAY=1 FAKE_SLEEP=2 deps fake > "$tmp/a.out" 2>&1 & a=$!
sleep 0.4
MORNS_DEPS_TEST_BREAK_DELAY=1 FAKE_SLEEP=2 deps fake > "$tmp/b.out" 2>&1 & b=$!
wait $a; ra=$?; wait $b; rb=$?
[ $ra -eq 0 ] && [ $rb -eq 0 ] && [ "$(builds)" = 1 ] && ok "two waiters on a stale lock build once" \
  || bad "two waiters on a stale lock build once (rc $ra/$rb, builds $(builds): $(cat "$tmp/a.out" "$tmp/b.out"))"
[ -f "$cache/$ks/share/hello.txt" ] && [ ! -e "$cache/$ks/$ks" ] && ok "complete prefix intact" || bad "complete prefix intact"

# A reused pid: alive, but not the process that took the lock.
newkey 5
sleep 30 & live=$!
mkdir -p "$cache/$ks.lock"
echo "$live Thu Jan  1 00:00:00 1970" > "$cache/$ks.lock/owner"
deps fake >/dev/null 2>&1 && [ "$(builds)" = 1 ] && ok "lock held by a reused pid is broken" || bad "lock held by a reused pid is broken"
kill $live 2>/dev/null

# --- 6. set dependencies ("@<set>" members) -----------------------------------
cat > "$repo/scripts/deps/usedep.sh" <<'EOS'
DEP_SOURCE=lock:fakedep
dep_build() {
  echo "use $$" >> "$FAKE_COUNTER"
  mkdir -p "$STAGE/share"
  cp "$DEPS_PREFIX_FAKE/share/hello.txt" "$STAGE/share/from-fake.txt"
  case $DEPS_NEEDS_PATH in *";$DEPS_PREFIX_FAKE") ;; *) echo "usedep.sh:1: error: needs path '$DEPS_NEEDS_PATH'"; return 1 ;; esac
}
EOS
printf 'fake: fakedep\nuser: @fake usedep\n' > "$repo/scripts/deps/sets.txt"
newkey 7
ku=$(deps --key user)
deps --manifest user | grep "^needs fake $ks\$" >/dev/null && ok "manifest records the needed set's key" || bad "manifest records the needed set's key"
out=$(deps user); rc=$?
[ $rc -eq 0 ] && [ "$(grep -c build "$FAKE_COUNTER")" = 1 ] && [ "$(grep -c use "$FAKE_COUNTER")" = 1 ] \
  && ok "dependent set builds its need first" || bad "dependent set builds its need first (rc $rc: $out)"
[ "$(printf '%s\n' "$out" | sed -n 's/^DEPS \([a-z]*\): PASS.*/\1/p' | tr '\n' ' ')" = "fake user " ] \
  && ok "one line per set, need first" || bad "one line per set, need first ($out)"
[ -f "$cache/$ku/share/from-fake.txt" ] && [ ! -e "$cache/$ku/share/hello.txt" ] \
  && ok "need's prefix visible, not copied" || bad "need's prefix visible, not copied"
out=$(deps fake user)
[ "$(printf '%s\n' "$out" | wc -l | tr -d ' ')" = 2 ] && ok "need is reported once per run" || bad "need is reported once per run ($out)"
newkey 8
[ "$(deps --key user)" != "$ku" ] && ok "key changes: needed set's key" || bad "key changes: needed set's key"
printf 'fake: @user fakedep\nuser: @fake usedep\n' > "$repo/scripts/deps/sets.txt"
deps --key user >/dev/null 2>&1; rc=$?
[ $rc -eq 2 ] && ok "set dependency cycle exits 2" || bad "set dependency cycle exits 2 (got $rc)"
echo "fake: fakedep" > "$repo/scripts/deps/sets.txt"
rm "$repo/scripts/deps/usedep.sh"

# --- 7. unknown set ----------------------------------------------------------
deps nosuchset >/dev/null 2>&1; rc=$?
[ $rc -eq 2 ] && ok "unknown set exits 2" || bad "unknown set exits 2 (got $rc)"

# --- 8. check.sh: MORNS_ALLOW_MISSING_DEPS masks a miss, not a config error --
if [ "${MORNS_PORTABLE:-0}" != 1 ] && [ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ]; then
  newkey 6
  chk() { MORNS_CHECK_STEPS=deps bash "$repo/scripts/check.sh" >/dev/null 2>&1; }
  MORNS_ALLOW_MISSING_DEPS=1 chk && ok "check: allow masks a missing cache" || bad "check: allow masks a missing cache"
  MORNS_ALLOW_MISSING_DEPS=0 chk && bad "check: missing cache fails without allow" || ok "check: missing cache fails without allow"
  echo "fake: fakedep nosuch" > "$repo/scripts/deps/sets.txt"
  MORNS_ALLOW_MISSING_DEPS=1 chk && bad "check: allow never masks a config error" || ok "check: allow never masks a config error"
  echo "fake: fakedep" > "$repo/scripts/deps/sets.txt"
else
  echo "skip check.sh deps step (needs macOS arm64)"
fi

if [ $fails -eq 0 ]; then echo "deps cache self-test: PASS"; else echo "deps cache self-test: FAIL ($fails)"; fi
[ $fails -eq 0 ]
