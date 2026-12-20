#!/usr/bin/env bash
# `just test shims` (ticket #116, ADR 0023 X): the bundled GNU tools and the
# shell-string rewrite, seen from Lua.
# - The script PATH has <repo>/shims/bin, then the gnutools set's bin/: sed,
#   find and ls are GNU; children get HOME=<real root> and MORNS_GNUTOOLS_BIN.
# - io.popen/os.execute (overlay/lua/morns/shell.lua) and norns.system_cmd
#   (engine/platform/shell.c) rewrite the virtual home, and ~/ at a word
#   start, to <root>/; nothing else. Each command is a compat "shell" record.
# - util.scandir, util.make_dir and util.os_capture work on virtual paths;
#   SELECT (find -printf through norns.system_cmd) lists dust/code.
# - sudo is a no-op shim; SETTINGS > RESET removes <root>/system.state.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP shims (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/shims/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/shims.XXXXXX")
trap '[ -n "${KEEP:-}" ] || rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/shims/run.sh:1: error: $*"; fail=1; }

# The instance root: two scripts in dust/code and a WAV in dust/audio.
root="$tmp/root"
for s in shims other; do
  mkdir -p "$root/dust/code/$s"
  cp "$fx/$s.lua" "$root/dust/code/$s/$s.lua"
done
mkdir -p "$root/dust/audio"
python3 -I - "$root/dust/audio/fixture.wav" <<'PY'
import sys, wave
w = wave.open(sys.argv[1], "wb")
w.setnchannels(1); w.setsampwidth(2); w.setframerate(48000)
w.writeframes(b"\0\0" * 480)
w.close()
PY
real=$(cd "$root" && pwd -P)

# With --inputs, --duration counts from init done, not from the boot.
noinputs="$tmp/no-inputs.json"
echo '{"format": "morns-inputs/1", "events": []}' >"$noinputs"
"$bin" --headless --root "$root" --script shims --out "$tmp/out" --inputs "$noinputs" --duration 3 \
  >"$tmp/run.out" 2>"$tmp/run.err" </dev/null
rc=$?
[ "$rc" = 0 ] || err "exit $rc, want 0; stderr: $(tail -5 "$tmp/run.err")"
if /usr/bin/grep -q 'stack traceback' "$tmp/run.err"; then
  err "Lua error on stderr: $(/usr/bin/grep -B2 -m1 'stack traceback' "$tmp/run.err" | head -2)"
fi
if /usr/bin/grep -q 'Operation not supported' "$tmp/run.err"; then
  err "a child shell saw the virtual home: $(/usr/bin/grep -m1 'Operation not supported' "$tmp/run.err")"
fi

# get <tag>: the rest of the first stdout line "<tag> ...".
get() { /usr/bin/grep -m1 "^$1 " "$tmp/run.out" | cut -d' ' -f2-; }
# is <tag> <want>
is() {
  got=$(get "$1")
  [ "$got" = "$2" ] || err "$1: got '$got', want '$2'"
}
# has <tag> <pattern>: the line matches a shell pattern.
has() {
  got=$(get "$1")
  # shellcheck disable=SC2254
  case "$got" in $2) ;; *) err "$1: got '$got', want $2" ;; esac
}

is "SHIMS" "init ran"
vhome=$(get VIRTUAL_HOME)
[ -n "$vhome" ] || err "no VIRTUAL_HOME line; stdout: $(head -5 "$tmp/run.out")"

# GNU tools first on the script PATH.
has SED "sed (GNU sed) 4.10*"
has FIND "find (GNU findutils) 4.11.0*"
has LS "ls (GNU coreutils) 9.12*"
is SED_EXECUTE "true exit 0"
is CHILD_HOME "$real"
gnu=$(get CHILD_GNU)
[ -n "$gnu" ] && [ -x "$gnu/find" ] || err "CHILD_GNU '$gnu': want the gnutools bin dir holding find"

# util.* on virtual paths.
has SCANDIR "*fixture.wav*"
[ -d "$real/dust/data/x/y" ] || err "util.make_dir did not create <root>/dust/data/x/y"
is OS_CAPTURE "audio code data"

# The rewrite: virtual home and word-start ~/ only.
want="$real/a x~/b $real/c $real/d ${vhome}x /z$vhome/e"
is POPEN_REWRITE "$want"
is SYSTEM_CMD_REWRITE "$want"

# sudo: the shim, which runs nothing.
is SUDO "$repo/shims/bin/sudo"

# The rewrite table and escapes (refused through io.popen, os.execute and
# norns.system_cmd, as path_translate refuses them with EACCES).
for i in 1 2 3 4 5 6 7 8 9; do
  /usr/bin/grep -qx "REWRITE_CASE $i ok" "$tmp/run.out" || err "rewrite case $i: $(/usr/bin/grep -m1 "^REWRITE_CASE $i " "$tmp/run.out")"
done
is POPEN_ESCAPE "nil true"
has EXECUTE_ESCAPE "nil*"
is REWRITE_ESCAPE "nil"
is REWRITE_ESCAPE_DQ "nil"
is REWRITE_ESCAPE_SQ "nil"
is REWRITE_QUOTED_OK "true"
is SYSTEM_CMD_ESCAPE "[]"
/usr/bin/grep -q ESCAPED "$tmp/run.out" && err "an escaping command ran: $(/usr/bin/grep -m1 ESCAPED "$tmp/run.out")"
is SHUTDOWN "cleanup=false state=false"

# SELECT lists both fixture scripts.
sel=$(get SELECT)
case "$sel" in
  [0-9]*" "*shims*) case "$sel" in *other*) ;; *) err "SELECT: '$sel' lacks other" ;; esac ;;
  *) err "SELECT: got '$sel', want a count and both fixture scripts" ;;
esac
is RESET "state_before=true state_after=false"

# Each command is one compat "shell" record holding the command as written.
python3 -I - "$tmp/out/compat.jsonl" <<'PY' || fail=1
import json, sys
try:
    recs = [json.loads(l) for l in open(sys.argv[1])]
except OSError as e:
    print("tests/shims/run.sh:1: error: no compat log: %s" % e); sys.exit(1)
shell = [r.get("detail", "") for r in recs if r.get("category") == "shell"]
bad = 0
for want in ("find ~/dust/code/ -mindepth 2", "sed --version | grep -q 'GNU sed'", "mkdir -p "):
    n = sum(1 for d in shell if d.startswith(want))
    if n < 1:
        print("tests/shims/run.sh:1: error: no compat shell record starting %r; have %r" % (want, shell[:8])); bad = 1
def count(cat):
    return sum(1 for r in recs if r.get("category") == cat)
for cat, n in (("shell-escape", 3), ("password-change-requested", 1), ("shutdown-requested", 1)):
    if count(cat) != n:
        print("tests/shims/run.sh:1: error: want %d compat %s records, got %d" % (n, cat, count(cat))); bad = 1
sudo = [r.get("detail") for r in recs if r.get("category") == "sudo"]
if "echo ran" not in sudo:
    print("tests/shims/run.sh:1: error: no compat sudo record 'echo ran' from the shim; have %r" % sudo); bad = 1
text = open(sys.argv[1]).read()
if "supersecret-116" in text:
    print("tests/shims/run.sh:1: error: a password reached the compat log"); bad = 1
if not any("passwd" not in d and "redacted" in d for d in shell):
    print("tests/shims/run.sh:1: error: no redacted shell record for the chpasswd command"); bad = 1
probe = [d for d in shell if d.startswith("echo ~/a x~/b ")]
if len(probe) != 2:
    print("tests/shims/run.sh:1: error: want 2 shell records of the rewrite probe (popen, system_cmd), got %d" % len(probe)); bad = 1
sys.exit(bad)
PY

# A root that would split or expand in a shell command is refused (exit 2).
mkdir -p "$tmp/a b"
"$bin" --headless --root "$tmp/a b" --script shims --exit-after 0 >"$tmp/space.out" 2>"$tmp/space.err" </dev/null
rc=$?
[ "$rc" = 2 ] || err "root with a space: exit $rc, want 2; stderr: $(tail -3 "$tmp/space.err")"
/usr/bin/grep -q "characters a shell" "$tmp/space.err" || err "root with a space: no clear error; stderr: $(tail -3 "$tmp/space.err")"
[ -e "$tmp/a b/dust" ] && err "root with a space: the root was filled anyway"

if [ $fail = 0 ]; then echo "shims: PASS"; else exit 1; fi
