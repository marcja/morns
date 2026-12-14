#!/usr/bin/env bash
# Runs a norns script on reference norns v2.9.4 in Docker (DESIGN §9.1, #14).
#   tools/reference-norns/run.sh <script> --screenshot <out.png>
# Loads ~/dust/code/<script>/<script>.lua headless (matron, crone, sclang +
# scsynth on a JACK dummy backend), then writes the 128x64 screen to <out.png>.
# Exit 0: PNG written. Non-zero: no Docker, unknown script (3), build, boot or
# load failure. An unknown script never leaves a PNG behind.
# The image (morns-reference-norns:<hash of its inputs>) is built on first use:
# the context is staged in out/reference-norns/context/ from the pinned
# third_party/ submodules plus this directory, and built with the legacy
# builder (colima has no buildx). The first build takes about an hour on a
# 2-CPU colima VM. Build log: out/logs/reference-norns-build.log; container
# logs: out/logs/reference-norns/<script>/.
# Env: REFNORNS_PLATFORM (default: the Docker host's arch; CI uses linux/amd64),
#      SETTLE (seconds the script runs before the screenshot; default 2),
#      REFNORNS_TIMEOUT (seconds before a hung run is `docker stop`ped and
#      run.sh fails with exit 124; default 240).
# The PNG has a transparent background (dark marks only): consumers composite
# it on black before comparing or viewing.
# Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
qr="$root/scripts/quiet-run.sh"

usage() { echo "usage: tools/reference-norns/run.sh <script> --screenshot <out.png>" >&2; exit 2; }
script=""; png=""; mk=0
[ "${1:-}" = --make-image ] && { mk=1; shift; set -- x --screenshot x; }
while [ $# -gt 0 ]; do
  case $1 in
    --screenshot) [ $# -ge 2 ] || usage; png=$2; shift 2 ;;
    -h | --help) usage ;;
    -*) usage ;;
    *) [ -z "$script" ] || usage; script=$1; shift ;;
  esac
done
[ -n "$script" ] && [ -n "$png" ] || usage
case $script in
  *[!A-Za-z0-9_-]*) echo "reference-norns: bad script name '$script'" >&2; exit 2 ;;
esac
[ $mk = 1 ] || rm -f "$png"

if ! docker info >/dev/null 2>&1; then
  echo "REFNORNS: FAIL docker is not available (start colima or Docker Desktop)" >&2
  exit 2
fi

# lock_field NAME COLUMN: a field of tools/reference-norns/sources.lock.
lock_field() { awk -v n="$1" -v c="$2" '$1 == n { print $c }' "$here/sources.lock"; }

subs="third_party/norns third_party/supercollider third_party/sc3-plugins"
platform=${REFNORNS_PLATFORM:-}
pflag=""
[ -n "$platform" ] && pflag="--platform $platform"
# The platform (requested, else the Docker host's default) is part of the tag.
eplatform=${platform:-host-$(docker info --format '{{.Architecture}}' 2>/dev/null)}
# shellcheck disable=SC2086
tag=$( (cd "$root" && git submodule status --recursive $subs; echo "platform=$eplatform") |
  cat - "$here/Dockerfile" "$here/norns-run.sh" "$here/matronrc.lua" "$here/sources.lock" |
  cksum | awk '{print $1}')
image="morns-reference-norns:$tag"

make_image() {
  local ctx="$root/out/reference-norns/context" s
  mkdir -p "$ctx" || return 1
  for s in $subs; do
    rsync -a --delete --exclude .git "$root/$s/" "$ctx/$(basename "$s")/" || return 1
  done
  cp "$here/Dockerfile" "$here/norns-run.sh" "$here/matronrc.lua" "$ctx/" || return 1
  # shellcheck disable=SC2086
  DOCKER_BUILDKIT=0 docker build $pflag -t "$image" \
    --build-arg AWAKE_URL="$(lock_field awake 2)" --build-arg AWAKE_SHA="$(lock_field awake 3)" \
    --build-arg LIBMONOME_URL="$(lock_field libmonome 2)" --build-arg LIBMONOME_SHA="$(lock_field libmonome 3)" \
    "$ctx"
}

# Internal: quiet-run.sh needs a command, not a function.
if [ $mk = 1 ]; then make_image; exit $?; fi

if ! docker image inspect "$image" >/dev/null 2>&1; then
  echo "reference-norns: building $image (first use; log: out/logs/reference-norns-build.log)" >&2
  bash "$qr" --summary IMAGE reference-norns-build -- bash "$0" --make-image || exit 1
fi

logs="$root/out/logs/reference-norns/$script"
rm -rf "$logs"; mkdir -p "$logs" "$(dirname "$png")" || exit 2
inpng=/tmp/screen.png
# shellcheck disable=SC2086
cid=$(docker create $pflag "$image" "$script" "$inpng") || exit 1
trap 'docker rm -f "$cid" >/dev/null 2>&1' EXIT INT TERM
timeout=${REFNORNS_TIMEOUT:-240}
flag="$logs/.timed-out"
docker start -a "$cid" > "$logs/run.log" 2>&1 &
spid=$!
( sleep "$timeout"; : > "$flag"; docker stop -t 5 "$cid" >/dev/null 2>&1 ) &
wpid=$!
wait "$spid"
kill "$wpid" 2>/dev/null; wait "$wpid" 2>/dev/null
if [ -e "$flag" ]; then
  rm -f "$flag" "$png"
  tail -n 20 "$logs/run.log" >&2
  echo "REFNORNS: FAIL $script timed out after ${timeout}s (container stopped) logs: ${logs#"$root"/}" >&2
  exit 124
fi
rc=$(docker inspect -f '{{.State.ExitCode}}' "$cid")
docker cp "$cid:/tmp/norns-logs/." "$logs/" >/dev/null 2>&1
[ "$rc" = 0 ] && docker cp "$cid:$inpng" "$png" >/dev/null 2>&1
if [ "$rc" != 0 ] || [ ! -s "$png" ]; then
  rm -f "$png"
  tail -n 20 "$logs/run.log" >&2
  echo "REFNORNS: FAIL $script (exit $rc) logs: ${logs#"$root"/}" >&2
  [ "$rc" = 0 ] && rc=1
  exit "$rc"
fi
echo "REFNORNS: PASS $script -> $png"
