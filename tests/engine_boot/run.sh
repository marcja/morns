#!/usr/bin/env bash
# `just test engine_boot` (ticket #110): headless morns-engine boots matron's
# Lua, runs a fixture's init() and exits. Never builds: run
# `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP engine_boot (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/engine_boot/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/engine_boot.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/engine_boot/run.sh:1: error: $*"; fail=1; }

# mkroot <dir> [bare]: a fresh instance root, as the ticket describes. With
# "bare", norns/ is left out so home_init creates every link itself.
mkroot() {
  mkdir -p "$1/dust/code" "$1/dust/data" "$1/dust/audio"
  [ "${2:-}" = bare ] && return 0
  mkdir -p "$1/norns"
  ln -s "$repo/third_party/norns/resources" "$1/norns/resources"
}

# tree <dir>: sorted list of every path under dir.
tree() { (cd "$1" && /usr/bin/find . | LC_ALL=C sort); }

# run <name> <args...>: run the engine; sets rc, out, errout.
run() {
  n=$1; shift
  "$bin" --headless "$@" >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
  out=$(cat "$tmp/$n.out"); errout=$(cat "$tmp/$n.err")
}

# line_of <file> <text>: first line number containing text (empty if none).
line_of() { /usr/bin/grep -n -F -- "$2" "$1" | head -1 | cut -d: -f1; }

# (a) + (d): init() runs, markers in order, exit 0, matronrc io types are no-ops.
mkroot "$tmp/ra" bare
tree "$tmp/ra" >"$tmp/ra.before"
run a --root "$tmp/ra" --script "$fx/init_ok.lua"
[ "$rc" = 0 ] || err "(a) exit $rc, want 0; stderr: $(tail -5 "$tmp/a.err")"
r=$(line_of "$tmp/a.out" "morns-engine: ready")
i=$(line_of "$tmp/a.out" "FIXTURE-INIT")
d=$(line_of "$tmp/a.out" "morns-engine: init done $fx/init_ok.lua")
if [ -z "$r" ] || [ -z "$i" ] || [ -z "$d" ]; then
  err "(a) missing marker (ready=$r init=$i done=$d); stdout: $out"
elif [ "$r" -ge "$i" ] || [ "$i" -ge "$d" ]; then
  err "(a) markers out of order (ready=$r init=$i done=$d)"
fi
case $errout in *"unknown io type"*) err "(d) matronrc io type not registered: $errout" ;; esac
[ -L "$tmp/ra/norns/lua" ] || err "(a) root setup did not link norns/lua"
[ -L "$tmp/ra/norns/resources" ] || err "(a) root setup did not link norns/resources"
[ -f "$tmp/ra/norns/matronrc.lua" ] || err "(a) root setup did not copy norns/matronrc.lua"
# Without --out nothing new appears in the root except norns/, dust/data/ and
# what home_init adds (#115): dust/audio/tape/ and version.txt, plus the
# instance's system.state (#117).
extra=$(tree "$tmp/ra" | /usr/bin/grep -vxF -f "$tmp/ra.before" | /usr/bin/grep -v -e '^\./norns' -e '^\./dust/data/' \
  -e '^\./dust/audio/tape$' -e '^\./version\.txt$' -e '^\./system\.state$')
[ -z "$extra" ] || err "(a) unexpected new paths in the root: $extra"

# (b): a syntax error exits nonzero with the Lua error on stderr.
# (The fixture is stored as *.lua.fixture so stylua skips it.)
mkroot "$tmp/rb"
cp "$fx/syntax_error.lua.fixture" "$tmp/syntax_error.lua"
run b --root "$tmp/rb" --script "$tmp/syntax_error.lua"
[ "$rc" != 0 ] || err "(b) exit 0, want nonzero"
case $errout in *"syntax_error.lua:"*) ;; *) err "(b) stderr lacks the Lua error: $errout" ;; esac

# A runtime error in init() also exits nonzero; norns.try prints the error
# (to stdout, as on norns) and morns-engine names the failure on stderr.
mkroot "$tmp/rx"
run x --root "$tmp/rx" --script "$fx/init_error.lua"
[ "$rc" != 0 ] || err "(init error) exit 0, want nonzero"
case $out in *"FIXTURE-INIT-ERROR"*) ;; *) err "(init error) output lacks the error: $out" ;; esac
case $errout in *"init() failed"*) ;; *) err "(init error) stderr lacks 'init() failed': $errout" ;; esac

# (c): a bare name resolves under --root; --out gets compat.jsonl.
mkroot "$tmp/rc"
mkdir -p "$tmp/rc/dust/code/boot_bare"
cp "$fx/boot_bare.lua" "$tmp/rc/dust/code/boot_bare/boot_bare.lua"
run c --root "$tmp/rc" --script boot_bare --out "$tmp/outc"
[ "$rc" = 0 ] || err "(c) exit $rc, want 0; stderr: $(tail -5 "$tmp/c.err")"
case $out in *FIXTURE-BARE*) ;; *) err "(c) bare name did not run: $out" ;; esac
[ -f "$tmp/outc/compat.jsonl" ] || err "(c) $tmp/outc/compat.jsonl missing"

# (e): _morns.compat_log('x','y') writes that line to compat.jsonl.
mkroot "$tmp/re"
run e --root "$tmp/re" --script "$fx/compat_log.lua" --out "$tmp/oute"
[ "$rc" = 0 ] || err "(e) exit $rc, want 0; stderr: $(tail -5 "$tmp/e.err")"
/usr/bin/grep -q '"category":"x","detail":"y","frame":' "$tmp/oute/compat.jsonl" 2>/dev/null ||
  err "(e) compat.jsonl lacks the x/y line: $(cat "$tmp/oute/compat.jsonl" 2>&1)"
# Without --out the compat log goes to stderr.
run e2 --root "$tmp/re" --script "$fx/compat_log.lua"
case $errout in *'compat: {"category":"x","detail":"y"'*) ;; *) err "(e) no compat line on stderr: $errout" ;; esac

# --script that is neither *.lua nor a bare name exits 2; --root is required.
run s --root "$tmp/re" --script "a/b"
[ "$rc" = 2 ] || err "--script a/b exit $rc, want 2"
run s2 --script "$fx/init_ok.lua"
[ "$rc" = 2 ] || err "--headless without --root exit $rc, want 2"

# --exit-after rejects values that are not finite or are above 1e9 s.
for v in inf nan 1e30 -1 abc; do
  run s3 --root "$tmp/re" --script "$fx/init_ok.lua" --exit-after "$v"
  [ "$rc" = 2 ] || err "--exit-after $v exit $rc, want 2"
done

# --exit-after keeps running for at least the given time, then exits 0. A
# watchdog kills it after 10 s, which counts as a fail.
start=$(python3 -c 'import time; print(time.time())')
"$bin" --headless --root "$tmp/ra" --script "$fx/init_ok.lua" --exit-after 0.2 \
  >"$tmp/t.out" 2>"$tmp/t.err" </dev/null &
pid=$!
( sleep 10; kill -9 "$pid" 2>/dev/null && touch "$tmp/t.killed" ) >/dev/null 2>&1 &
dog=$!
wait "$pid"; rc=$?
pkill -P "$dog" sleep 2>/dev/null; kill "$dog" 2>/dev/null; wait "$dog" 2>/dev/null
elapsed=$(python3 -c "import time; print(time.time() - $start)")
if [ -e "$tmp/t.killed" ]; then
  err "--exit-after 0.2 did not exit within 10 s"
else
  [ "$rc" = 0 ] || err "--exit-after exit $rc, want 0"
  python3 -c "import sys; sys.exit(0 if $elapsed >= 0.2 else 1)" ||
    err "--exit-after 0.2 exited after ${elapsed}s, want >= 0.2"
fi

# timed <name> <limit> <args...>: run the engine with a watchdog that kills
# it after <limit> s; sets rc, out, errout and killed (1 if it was killed).
timed() {
  n=$1 limit=$2; shift 2
  rm -f "$tmp/$n.killed"
  "$bin" --headless "$@" >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null &
  pid=$!
  ( sleep "$limit"; kill -9 "$pid" 2>/dev/null && touch "$tmp/$n.killed" ) >/dev/null 2>&1 &
  dog=$!
  wait "$pid"; rc=$?
  pkill -P "$dog" sleep 2>/dev/null; kill "$dog" 2>/dev/null; wait "$dog" 2>/dev/null
  killed=0; [ -e "$tmp/$n.killed" ] && killed=1
  out=$(cat "$tmp/$n.out"); errout=$(cat "$tmp/$n.err")
}

# #165: a bare --root (a new directory: home_init creates all of it) with
# --fast --duration 4 exits 0 within 30 s wall time.
timed bare 30 --root "$tmp/bare-new" --script "$fx/init_ok.lua" --duration 4 --fast --out "$tmp/obare"
if [ "$killed" = 1 ]; then
  err "(#165) bare --root --fast --duration 4 did not exit within 30 s"
else
  [ "$rc" = 0 ] || err "(#165) bare --root exit $rc, want 0; stderr: $(tail -5 "$tmp/bare.err")"
fi

# #165: a Lua error in _startup fails the run (exit 1, a clear error, the
# script not loaded) within 30 s. Before _norns.start_audio() the boot
# animation never starts, so startup could never become ready; after it the
# overlay's startup_status handlers are not installed, so the upstream ok
# would resume a saved script. The root's own norns/lua (kept by home_init)
# is the vendored tree with a replaced core/startup.lua, as in friction
# f-20261219-9695. mkstartup <root> <startup.lua body>.
mkstartup() {
  mkdir -p "$1/norns/lua/core"
  for e in "$repo"/third_party/norns/lua/*; do
    [ "$(basename "$e")" = core ] || ln -s "$e" "$1/norns/lua/"
  done
  for e in "$repo"/third_party/norns/lua/core/*; do
    [ "$(basename "$e")" = startup.lua ] || ln -s "$e" "$1/norns/lua/core/"
  done
  printf '%s\n' "$2" >"$1/norns/lua/core/startup.lua"
}
# startup_fails <name> <label>: the assertions for a failed startup run.
startup_fails() {
  if [ "$killed" = 1 ]; then
    err "(#165 $2) a failed startup with --duration 4 --fast did not exit within 30 s"
    return
  fi
  [ "$rc" = 1 ] || err "(#165 $2) failed startup exit $rc, want 1; stderr: $(tail -3 "$tmp/$1.err")"
  case $errout in *"startup failed"*) ;; *) err "(#165 $2) stderr lacks 'startup failed': $(tail -5 "$tmp/$1.err")" ;; esac
  case $out in *FIXTURE-INIT*) err "(#165 $2) the script ran after a failed startup" ;; esac
}
mkstartup "$tmp/rf" 'local missing
missing()'
timed sf 30 --root "$tmp/rf" --script "$fx/init_ok.lua" --duration 4 --fast --out "$tmp/osf"
startup_fails sf "error before start_audio"
mkstartup "$tmp/rg" "dofile('$repo/third_party/norns/lua/core/startup.lua')
error('FIXTURE-AFTER-START-AUDIO')"
timed sg 30 --root "$tmp/rg" --script "$fx/init_ok.lua" --duration 4 --fast --out "$tmp/osg"
startup_fails sg "error after start_audio"
case $errout in *FIXTURE-AFTER-START-AUDIO*) ;; *) err "(#165 after start_audio) the Lua error is not on stderr" ;; esac
case $out in *start_audio*) ;; *) err "(#165 after start_audio) start_audio() did not run first" ;; esac

if [ $fail = 0 ]; then echo "engine_boot: PASS"; else exit 1; fi
