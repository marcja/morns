#!/usr/bin/env bash
# In-image driver for the reference norns image (ticket #14); the image's
# ENTRYPOINT. Usage: norns-run <script> <png-path>
# Boots norns headless the way the device's services do (jackd -> crone ->
# sclang -> matron), loads ~/dust/code/<script>/<script>.lua through matron's
# stdin REPL, waits for its init, lets it run SETTLE seconds, calls redraw()
# and writes the screen with _norns.screen_export_png.
# Exit: 0 PNG written; 3 unknown script; 1 boot, load or export failed.
# Logs: /tmp/norns-logs/{jackd,crone,sclang,matron}.log (run.sh copies them out).
set -u
script=${1:-}
png=${2:-}
settle=${SETTLE:-2}
logs=/tmp/norns-logs
mkdir -p "$logs"

if [ -z "$script" ] || [ -z "$png" ]; then
  echo "usage: norns-run <script> <png-path>" >&2; exit 2
fi
file="$HOME/dust/code/$script/$script.lua"
if [ ! -f "$file" ]; then
  echo "norns-run: unknown script '$script' (no $file); installed:" >&2
  ls "$HOME/dust/code" >&2
  exit 3
fi

fail() { echo "norns-run: FAIL $*" >&2; tail -n 30 "$logs/matron.log" >&2; exit 1; }

# wait_for FILE PATTERN SECONDS [FROM_LINE]: grep PATTERN in FILE after line FROM_LINE.
wait_for() {
  local i=0 from=${4:-0}
  while [ $i -lt $(( $3 * 10 )) ]; do
    tail -n +"$((from + 1))" "$1" 2>/dev/null | grep -q -- "$2" && return 0
    sleep 0.1; i=$((i + 1))
  done
  return 1
}

# -w: the dummy driver's cycle wait in usec, 128 frames at 48 kHz (its default
# assumes 1024 frames, which makes every cycle an xrun).
jackd --no-realtime -d dummy -r 48000 -p 128 -w 2666 > "$logs/jackd.log" 2>&1 &
i=0
until jack_lsp > /dev/null 2>&1; do
  i=$((i + 1)); [ $i -lt 100 ] || fail "jackd did not start (see jackd.log)"; sleep 0.1
done

"$HOME/norns/build/crone/crone" > "$logs/crone.log" 2>&1 &
wait_for "$logs/crone.log" "connecting ports" 10 || fail "crone did not start"

# -D: daemon mode, no stdin; the Crone class boots scsynth on JACK.
(cd "$HOME" && exec sclang -D) > "$logs/sclang.log" 2>&1 &

mkfifo /tmp/matron.in
"$HOME/norns/build/matron/matron" < /tmp/matron.in > "$logs/matron.log" 2>&1 &
matron=$!
exec 3> /tmp/matron.in

wait_for "$logs/matron.log" "norns.startup_status.ok" 90 || fail "matron/sclang startup (see sclang.log)"
mark=$(wc -l < "$logs/matron.log")
echo "norns.script.load('$file')" >&3
if ! wait_for "$logs/matron.log" "^# script init" 60 "$mark"; then
  fail "script did not reach init"
fi
sleep "$settle"
if tail -n +"$((mark + 1))" "$logs/matron.log" | grep -q '^### SCRIPT ERROR\|^lua: '; then
  fail "script error after load"
fi
echo "redraw(); _norns.screen_export_png('$png')" >&3
i=0
while [ ! -s "$png" ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
sleep 0.5 # let cairo finish the file
[ -s "$png" ] || fail "no PNG at $png"
echo "q" >&3
kill "$matron" 2>/dev/null
echo "norns-run: wrote $png ($script)"
exit 0
