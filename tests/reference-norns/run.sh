#!/usr/bin/env bash
# `just test reference-norns`: the reference norns image driver (ticket #14).
#  1. Always (no Docker): run.sh rejects bad usage and script names with exit 2
#     before touching Docker; the Dockerfile's base image is pinned by digest;
#     every sources.lock entry is a full 40-hex SHA.
#  2. With MORNS_TEST_DOCKER=1 (needs Docker; builds the image on first use,
#     about an hour): the ticket's done-when, `awake` writes a non-empty PNG
#     and an unknown script fails without leaving one.
# Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
run="$root/tools/reference-norns/run.sh"
fail=0
err() { echo "tests/reference-norns/run.sh:1: error: $*"; fail=1; }

expect_usage() { # args...: run.sh must exit 2
  bash "$run" "$@" >/dev/null 2>&1; r=$?
  [ $r = 2 ] || err "run.sh $* exited $r, want 2"
}
expect_usage
expect_usage awake
expect_usage --screenshot x.png
expect_usage awake extra --screenshot x.png
expect_usage '../etc' --screenshot x.png
expect_usage 'a b' --screenshot x.png

# --script-file (#150): usage errors and missing files exit 2 before Docker.
fx="$root/tests/screen/fixtures"
expect_usage --script-file
expect_usage --script-file "$fx/draw.lua"
expect_usage --script-file "$fx/draw.lua" --script-dir "$fx"
expect_usage awake --script-file "$fx/draw.lua" --screenshot x.png
expect_usage --script-file "$fx/expected.png" --screenshot x.png
expect_usage --script-file "$fx/nope.lua" --screenshot x.png
expect_usage --script-file "$fx/draw.lua" --script-dir "$root/nope" --screenshot x.png
expect_usage --script-dir "$fx" --screenshot x.png

# Scripted inputs (#27): validated before Docker; bad ones exit 2 and leave nothing.
expect_usage awake --inputs x.json
expect_usage awake --out d
expect_usage awake --inputs x.json --out d --screenshot y.png
expect_usage awake --inputs "$root/tests/inputs/does-not-exist.json" --out "$root/out/ref/bad"
[ ! -e "$root/out/ref/bad" ] || err "bad input left out/ref/bad"
tmpd=$(mktemp -d); trap 'rm -rf "$tmpd"' EXIT
drive="$root/tools/reference-norns/drive.py"
python3 -I "$drive" --validate "$root/tests/inputs/smoke.json" || err "smoke.json does not validate"
[ "$(python3 -I "$drive" --seconds "$root/tests/inputs/smoke.json")" = 6 ] || err "smoke.json duration is not 6 s"
n=0
for bad in '{}' '{"format":"morns-inputs/1","events":[{"frame":5,"type":"key","n":1,"z":1},{"frame":4,"type":"screen"}]}' \
  '{"format":"morns-inputs/1","events":[{"frame":0,"type":"enc","n":4,"d":1}]}' \
  '{"format":"morns-inputs/1","events":[{"frame":0,"type":"midi","data":[1,2,3,4]}]}' \
  '{"format":"morns-inputs/1","events":[{"frame":0,"type":"bogus"}]}' \
  '{"format":"morns-inputs/1","evnets":[],"events":[]}' \
  '{"format":"morns-inputs/1","events":[{"frame":0,"type":"key","n":1,"z":1,"extra":1}]}' \
  '{"format":"morns-inputs/1","events":[{"frame":0,"type":"screen","n":1}]}' \
  '{"format":"morns-inputs/1","duration_frames":1,"events":[{"frame":9,"type":"screen"}]}' 'not json'; do
  n=$((n + 1)); printf '%s' "$bad" > "$tmpd/bad$n.json"
  python3 -I "$drive" --validate "$tmpd/bad$n.json" >/dev/null 2>&1 && err "invalid input $n accepted: $bad"
done

/usr/bin/grep -Eq '^FROM [^ ]+@sha256:[0-9a-f]{64}$' "$root/tools/reference-norns/Dockerfile" \
  || err "Dockerfile FROM is not pinned by digest"
/usr/bin/grep -q "trap 'docker rm -f" "$root/tools/reference-norns/run.sh" \
  || err "run.sh has no EXIT/INT/TERM trap removing the container"
for w in 'docker stop' REFNORNS_TIMEOUT; do
  /usr/bin/grep -q "$w" "$root/tools/reference-norns/run.sh" \
    || err "run.sh has no docker-stop watchdog (missing '$w')"
done
/usr/bin/grep -q "platform=\$eplatform" "$root/tools/reference-norns/run.sh" \
  || err "image tag hash does not include the platform"
bad=$(awk '!/^#/ && NF { if ($3 !~ /^[0-9a-f]{40}$/) print $1 }' "$root/tools/reference-norns/sources.lock")
[ -z "$bad" ] || err "sources.lock entries without a full SHA: $bad"
[ $fail = 0 ] && echo "reference_norns_static: PASS"

if [ "${MORNS_TEST_DOCKER:-0}" != 1 ]; then
  echo "SKIP reference_norns_docker (set MORNS_TEST_DOCKER=1; needs Docker)"
  exit $fail
fi
out="$root/out/ref"
bash "$run" awake --screenshot "$out/awake.png" && test -s "$out/awake.png" \
  || err "awake did not produce $out/awake.png"
if bash "$run" no-such-script --screenshot "$out/none.png"; then
  err "unknown script succeeded"
fi
[ ! -e "$out/none.png" ] || err "unknown script left $out/none.png"
# --script-file (#150): a script that is not in the image runs and draws.
bash "$run" --script-file "$root/tests/screen/fixtures/draw.lua" --screenshot "$out/draw.png" && test -s "$out/draw.png" \
  || err "--script-file draw.lua did not produce $out/draw.png"
# A script file named like an installed script is refused before it runs (exit 2).
mkdir -p "$tmpd/awake" && echo 'function init() end' > "$tmpd/awake/awake.lua" && chmod 600 "$tmpd/awake/awake.lua"
bash "$run" --script-file "$tmpd/awake/awake.lua" --screenshot "$out/shadow.png" >/dev/null 2>&1; [ $? = 2 ] || err "--script-file awake.lua (installed name) did not exit 2"
# Scripted run (#27, the ticket's done-when).
if bash "$run" awake --inputs "$root/tests/inputs/smoke.json" --out "$out/awake" \
  && test -s "$out/awake/trace.jsonl" && test -s "$out/awake/audio.wav" \
  && ls "$out"/awake/screen-*.png >/dev/null 2>&1; then :; else err "scripted awake run missing outputs"; fi
for t in enc key midi grid; do
  /usr/bin/grep -Eq "\"src\": ?\"lua\", ?\"type\": ?\"$t\"" "$out/awake/trace.jsonl" 2>/dev/null \
    || err "trace has no lua-side $t event"
done
if bash "$run" awake --inputs "$root/tests/inputs/does-not-exist.json" --out "$out/bad"; then
  err "bad inputs file succeeded"
fi
[ $fail = 0 ] && echo "reference_norns_docker: PASS"
exit $fail
