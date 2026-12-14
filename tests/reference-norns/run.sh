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
[ $fail = 0 ] && echo "reference_norns_docker: PASS"
exit $fail
