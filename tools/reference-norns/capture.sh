#!/usr/bin/env bash
# In-image wrapper for scripted runs (ticket #27); run.sh docker-cp's it and its
# siblings to /tmp/ref and uses it as the entrypoint. Usage:
#   capture.sh <script> <inputs.json>   (outputs in /tmp/out)
# Runs the stock norns-run driver (boot, load, final screenshot) with SETTLE set to
# the input duration (env SETTLE, REC_SECONDS from run.sh), and beside it drive.py (events, trace) and jack_rec (audio).
set -u
script=$1
inputs=$2
out=/tmp/out
mkdir -p "$out" /tmp/norns-logs

SETTLE=${SETTLE:-10} /usr/local/bin/norns-run "$script" "$out/screen-final.png" &
nr=$!

# Audio: record crone's outputs from init until the input's duration has passed.
(
  until grep -q '^# script init' /tmp/norns-logs/matron.log 2>/dev/null; do sleep 0.1; done
  ports=$(jack_lsp | grep -E '^(crone|system):(output|playback)_[12]$' | sort | head -2 | tr '\n' ' ')
  # shellcheck disable=SC2086
  jack_rec -f "$out/audio.wav" -b 16 -d "${REC_SECONDS:-5}" $ports > /tmp/norns-logs/jack_rec.log 2>&1
) &
ar=$!

python3 -I /tmp/ref/drive.py "$inputs" "$out" > /tmp/norns-logs/drive.log 2>&1
dr=$?
wait "$ar"
wait "$nr"
rc=$?
[ "$rc" = 0 ] && [ "$dr" != 0 ] && { cat /tmp/norns-logs/drive.log >&2; rc=$dr; }
exit "$rc"
