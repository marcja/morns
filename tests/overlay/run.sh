#!/usr/bin/env bash
# `just test overlay` (ticket #117): the M1 Lua overlay basics.
# - _norns.platform() is 7 (PLATFORM_MORNS, ADR 0022) and norns.is_morns is
#   true; a script gated on norns.version.update >= "250926" (as mlre is) runs.
# - The WIFI, UPDATE and SLEEP pages draw "not on morns" and their keys and
#   encoders run no shell command; the battery reads 100% with no warning.
# - _norns.restart()/reset() write compat records instead of calling systemctl.
# - system.state lives in each instance root (<root>/system.state), not the
#   shared dust/data/, and is restored at startup (mixer, clock, vports).
# - With --inputs, K1 opens the menu, E1 turns change panels and K3/K2 walk
#   every SYSTEM page and SLEEP with no Lua error on stderr.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP overlay (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/overlay/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/overlay.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/overlay/run.sh:1: error: $*"; fail=1; }

# mkroot <dir>: an instance root holding the fixture scripts as dust/code/<name>/<name>.lua.
mkroot() {
  mkdir -p "$1/dust/data" "$1/dust/audio"
  for s in gated menus walk; do
    mkdir -p "$1/dust/code/$s"
    cp "$fx/$s.lua" "$1/dust/code/$s/$s.lua"
  done
}

# run <name> <root> <script> <args...>: run the engine; sets rc.
run() {
  n=$1; r=$2; s=$3; shift 3
  "$bin" --headless --root "$r" --script "$s" --out "$tmp/$n" "$@" \
    >"$tmp/$n.out" 2>"$tmp/$n.err" </dev/null
  rc=$?
}

# ok_run <name>: exit 0 and no Lua error (a traceback) on stderr.
ok_run() {
  [ "$rc" = 0 ] || err "$1: exit $rc, want 0; stderr: $(tail -5 "$tmp/$1.err")"
  if /usr/bin/grep -q 'stack traceback' "$tmp/$1.err"; then
    err "$1: Lua error on stderr: $(/usr/bin/grep -B2 -m1 'stack traceback' "$tmp/$1.err" | head -2)"
  fi
}

# want <name> <line>: stdout of run <name> has exactly this line.
want() {
  /usr/bin/grep -qxF "$2" "$tmp/$1.out" || err "$1: stdout lacks '$2'; got: $(/usr/bin/grep -E '^[A-Z_]+ ' "$tmp/$1.out" | tr '\n' ';')"
}

# compat <name> <category>: the number of compat records of that category.
compat() {
  python3 -I - "$tmp/$1/compat.jsonl" "$2" <<'EOF'
import json, sys
try:
    recs = [json.loads(l) for l in open(sys.argv[1])]
except OSError:
    recs = []
print(sum(1 for r in recs if r.get("category") == sys.argv[2]))
EOF
}

# --- platform id, is_morns, the version gate, battery
mkroot "$tmp/a"
run gated "$tmp/a" gated
ok_run gated
want gated "GATED init ran"
want gated "PLATFORM 7 is_morns=true is_norns=false is_shield=false"
want gated "BATTERY 100"

# --- WIFI/UPDATE/SLEEP no-ops, battery warnings, reset/restart logging
mkroot "$tmp/b"
run menus "$tmp/b" menus
ok_run menus
for p in WIFI UPDATE SLEEP; do
  line=$(/usr/bin/grep "^PAGE $p " "$tmp/menus.out")
  case "$line" in
    "PAGE $p ok=true err=nil text="*"not on morns"*) ;;
    *) err "menus: $p page: '$line', want ok=true and text 'not on morns'" ;;
  esac
done
want menus "SHELL 0 "
want menus "BATTERY 100 warning=false"
want menus "RESTART returned script=menus"
[ "$(compat menus restart-requested)" = 1 ] || err "menus: want one compat restart-requested record"
[ "$(compat menus reset-requested)" = 1 ] || err "menus: want one compat reset-requested record"
# Since #116 every shell command is a compat "shell" record. Loading the
# script runs exactly one, util.make_dir of its data dir; the pages add none.
vhome=$(/usr/bin/grep -m1 '^HOME ' "$tmp/menus.out" | cut -d' ' -f2-)
shells=$(python3 -I - "$tmp/menus/compat.jsonl" <<'EOF'
import json, sys
for l in open(sys.argv[1]):
    r = json.loads(l)
    if r.get("category") == "shell":
        print(r.get("detail", ""))
EOF
)
[ -n "$vhome" ] && [ "$shells" = "mkdir -p $vhome/dust/data/menus/" ] ||
  err "menus: shell records '$(echo "$shells" | tr '\n' ';')', want only the script's mkdir -p <home>/dust/data/menus/"

# --- system.state is per instance: each root keeps its own
for r in a b; do
  [ -f "$tmp/$r/system.state" ] || err "root $r: no <root>/system.state after a run"
  [ -e "$tmp/$r/dust/data/system.state" ] && err "root $r: system.state written to the shared dust/data/"
done
/usr/bin/grep -qxF "norns.state.name = 'gated'" "$tmp/a/system.state" 2>/dev/null ||
  err "root a: system.state does not name gated"
/usr/bin/grep -qxF "norns.state.name = 'menus'" "$tmp/b/system.state" 2>/dev/null ||
  err "root b: system.state does not name menus"

# --- system.state is restored at startup: mixer, clock and grid vports. The
# virtual grid (--grid) goes to the vport the saved state names (2), and the
# saved script is not resumed (--script runs).
mkroot "$tmp/c"
if [ -f "$tmp/a/system.state" ]; then
  sed -e "s/^norns.state.mix.output = .*/norns.state.mix.output = -7/" \
    -e "s/^norns.state.clock.tempo = .*/norns.state.clock.tempo = 123/" \
    -e "s/^norns.state.name = .*/norns.state.name = 'menus'/" \
    -e "s/^grid.vports\[2\].name = .*/grid.vports[2].name = 'virtual grid morns-0'/" \
    "$tmp/a/system.state" >"$tmp/c/system.state"
fi
run resume "$tmp/c" gated --grid
ok_run resume
want resume "GATED init ran"
want resume "MIX_OUTPUT -7.0"
want resume "TEMPO 123"
want resume "GRID_VPORT 1 none none"
want resume "GRID_VPORT 2 virtual grid morns-0 connected"

# --- a corrupt system.state is reported and does not stop startup: the
# rest of startup_status.ok runs and the script still loads.
mkroot "$tmp/e"
printf 'norns.state.mix.output = = 3\n' >"$tmp/e/system.state"
run corrupt "$tmp/e" gated
ok_run corrupt
want corrupt "norns.startup_status.ok"
want corrupt "GATED init ran"
[ "$(compat corrupt state-resume-failed)" = 1 ] || err "corrupt: want one compat state-resume-failed record"
[ "$(compat corrupt overlay-load-failed)" = 0 ] || err "corrupt: compat overlay-load-failed"

# --- the SYSTEM walk with --inputs (paced; --duration counts from init done)
mkroot "$tmp/d"
run walk "$tmp/d" walk --inputs "$fx/system-walk.json"
ok_run walk
pages=$(/usr/bin/grep '^PAGE ' "$tmp/walk.out" | sed 's/^PAGE //' | tr '\n' ' ')
case "$pages" in
  *"PARAMS HOME SYSTEM DEVICES SYSTEM WIFI SYSTEM MODS SYSTEM SETTINGS SYSTEM RESTART SYSTEM UPDATE SYSTEM HOME SLEEP HOME "*) ;;
  *) err "walk: pages visited '$pages'" ;;
esac
for p in WIFI UPDATE SLEEP; do
  /usr/bin/grep -q "^TEXT $p .*not on morns" "$tmp/walk.out" || err "walk: $p page did not draw 'not on morns'"
done
if /usr/bin/grep -q '^SHELL ' "$tmp/walk.out"; then
  err "walk: shell commands from a no-op page: $(/usr/bin/grep '^SHELL ' "$tmp/walk.out" | head -3 | tr '\n' ';')"
fi
[ "$(compat walk restart-requested)" = 1 ] || err "walk: K3 on RESTART: want one compat restart-requested record"

if [ $fail = 0 ]; then echo "overlay: PASS"; else exit 1; fi
