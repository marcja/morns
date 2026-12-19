#!/usr/bin/env bash
# `just test path_translate` (ticket #115, ADR 0023): the Catch2 unit tests for
# the path translator, the libc interposer and home_init (ctest label
# path_translate), then a Lua fixture in morns-engine: os.getenv('HOME') is the
# virtual home, io.open on it writes under --root, norns.version.update is the
# pinned ID, and children inherit the real root. Never builds: run
# `just build` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
build="$repo/build"
bin="$build/engine/morns-engine"
# The interposer and the engine build only on macOS arm64 (ADR 0015).
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP path_translate (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/path_translate/run.sh:1: error: $bin missing; run just build"
  exit 1
fi
fail=0
err() { echo "tests/path_translate/run.sh:1: error: $*"; fail=1; }

ctest --test-dir "$build" -L '^path_translate$' --output-on-failure --no-tests=error ||
  err "ctest -L path_translate failed (output above)"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/path_translate.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
root="$tmp/root"
mkdir -p "$root/dust/code/foo"
cp "$here/fixtures/home.lua" "$root/dust/code/foo/foo.lua"
real=$(cd "$root" && pwd -P)

# check_run <label> <--script value>: run the fixture and check its lines.
check_run() {
  rm -f "$real/dust/data/x"
  "$bin" --headless --root "$root" --script "$2" >"$tmp/out" 2>"$tmp/err" </dev/null
  rc=$?
  [ "$rc" = 0 ] || err "$1: engine exit $rc, want 0; stderr: $(tail -5 "$tmp/err")"
  /usr/bin/grep -q '^HOME-CHECK done$' "$tmp/out" || err "$1: fixture did not finish; stdout: $(cat "$tmp/out")"
  bad=$(/usr/bin/grep '^HOME-CHECK .* FAIL' "$tmp/out")
  [ -z "$bad" ] || err "$1: fixture checks failed: $bad"
  for c in getenv version norns_home real_root path_home state_script state_name state_data \
    io_open io_read os_rename os_remove child_home child_path; do
    /usr/bin/grep -q "^HOME-CHECK $c ok\$" "$tmp/out" || err "$1: check $c did not pass"
  done
  [ "$(cat "$real/dust/data/x" 2>/dev/null)" = written-by-lua ] ||
    err "$1: io.open on the virtual home did not write $real/dust/data/x"
}
# A bare name, and an explicit path through the non-canonical root spelling.
check_run bare foo
check_run path "$root/dust/code/foo/foo.lua"
[ "$(cat "$real/version.txt" 2>/dev/null)" = 260102 ] || err "version.txt missing or wrong"
[ -d "$real/dust/audio/tape" ] || err "dust/audio/tape not created"

if [ $fail = 0 ]; then echo "path_translate: PASS"; else exit 1; fi
