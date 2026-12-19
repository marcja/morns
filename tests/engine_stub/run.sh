#!/usr/bin/env bash
# `just test engine_stub` (ticket #118): with no SC host (M1, ADR 0033) a
# script that sets engine.name still loads: the oracle stub
# (engine/platform/oracle_stub.c) answers the engine report with no engines
# and the load with no commands and no polls, so init() runs. Each undefined
# engine.<cmd> call is a no-op that logs once per command to the compat log
# as engine-unavailable (overlay/lua/core/engine.lua), and so does the load.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
fx="$here/fixtures"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP engine_stub (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/engine_stub/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/engine_stub.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/engine_stub/run.sh:1: error: $*"; fail=1; }

# run <name> <script>: run the engine until init() returns; sets rc, out.
run() {
  mkdir -p "$tmp/r$1/dust/code" "$tmp/r$1/dust/data" "$tmp/r$1/dust/audio"
  "$bin" --headless --root "$tmp/r$1" --script "$2" --out "$tmp/o$1" \
    >"$tmp/$1.out" 2>"$tmp/$1.err" </dev/null
  rc=$?
  out=$(cat "$tmp/$1.out")
}
has() { case $out in *"$1"*) ;; *) err "$2: stdout lacks '$1'; stdout: $out" ;; esac; }
# count <file> <text>: lines of file containing text.
count() { /usr/bin/grep -c -F -- "$2" "$1" 2>/dev/null; }

# PolyPerc: the report has no engines, the load succeeds, init() runs to the
# end, and the compat log has one line per engine name and command.
run p "$fx/polyperc.lua"
[ "$rc" = 0 ] || err "polyperc: exit $rc, want 0; stderr: $(tail -5 "$tmp/p.err")"
has "FIXTURE-REPORT 0" polyperc
has "FIXTURE-INIT PolyPerc" polyperc
has "FIXTURE-TYPE function table" polyperc
has "FIXTURE-AFTER" polyperc
has "morns-engine: init done" polyperc
log="$tmp/op/compat.jsonl"
for d in PolyPerc PolyPerc.hz PolyPerc.amp; do
  n=$(count "$log" "{\"category\":\"engine-unavailable\",\"detail\":\"$d\",")
  [ "$n" = 1 ] || err "polyperc: $n compat lines for $d, want 1; log: $(cat "$log" 2>&1)"
done
n=$(count "$log" '"engine-unavailable"')
[ "$n" = 3 ] || err "polyperc: $n engine-unavailable lines, want 3; log: $(cat "$log" 2>&1)"
# The engine paths are no longer stubs.
for f in o_init o_load_engine o_request_engine_report o_get_commands o_get_num_commands o_lock_descriptors; do
  /usr/bin/grep -q -x -F "stub: $f" "$tmp/p.err" && err "polyperc: stub $f still ran"
done

# No engine: engine.load("None") logs nothing, and engine.hz stays nil.
run n "$fx/no_engine.lua"
[ "$rc" = 0 ] || err "no_engine: exit $rc, want 0; stderr: $(tail -5 "$tmp/n.err")"
has "FIXTURE-INIT None" no_engine
has "FIXTURE-TYPE nil" no_engine
has "morns-engine: init done" no_engine
n=$(count "$tmp/on/compat.jsonl" engine-unavailable)
[ "$n" = 0 ] || err "no_engine: $n engine-unavailable lines, want 0"

# engine.load(name, cb) called directly: the callback runs, an undefined
# command logs once; once an engine reports commands, a missing one raises.
run d "$fx/direct_load.lua"
[ "$rc" = 0 ] || err "direct_load: exit $rc, want 0; stderr: $(tail -5 "$tmp/d.err")"
has "FIXTURE-CB Ack" direct_load
has "FIXTURE-REAL false nil function" direct_load
log="$tmp/od/compat.jsonl"
for d in Ack Ack.trig; do
  n=$(count "$log" "{\"category\":\"engine-unavailable\",\"detail\":\"$d\",")
  [ "$n" = 1 ] || err "direct_load: $n compat lines for $d, want 1; log: $(cat "$log" 2>&1)"
done
n=$(count "$log" '"engine-unavailable"')
[ "$n" = 2 ] || err "direct_load: $n engine-unavailable lines, want 2; log: $(cat "$log" 2>&1)"

if [ $fail = 0 ]; then echo "engine_stub: PASS"; else exit 1; fi
