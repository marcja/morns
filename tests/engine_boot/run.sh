#!/usr/bin/env bash
# `just test engine_boot` (ticket #110): headless morns-engine boots matron's
# Lua, runs a fixture's init() and exits. Never builds: run
# `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
if [ ! -x "$bin" ]; then
  echo "tests/engine_boot/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/engine_boot.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/engine_boot/run.sh:1: error: $*"; fail=1; }

# mkroot <dir>: a fresh instance root, as the ticket describes.
mkroot() {
  mkdir -p "$1/dust/code" "$1/dust/data" "$1/dust/audio" "$1/norns"
  ln -s "$repo/third_party/norns/resources" "$1/norns/resources"
}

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
mkroot "$tmp/ra"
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
[ -f "$tmp/ra/norns/matronrc.lua" ] || err "(a) root setup did not copy norns/matronrc.lua"
[ -d "$tmp/ra/compat.jsonl" ] && err "(a) wrote output without --out"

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

# --exit-after keeps running, then exits cleanly.
run t --root "$tmp/ra" --script "$fx/init_ok.lua" --exit-after 0.2
[ "$rc" = 0 ] || err "--exit-after exit $rc, want 0"

if [ $fail = 0 ]; then echo "engine_boot: PASS"; else exit 1; fi
