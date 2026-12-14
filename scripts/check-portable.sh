#!/usr/bin/env bash
# Runs `just check` in a linux/amd64 container built from scripts/setup-linux.sh,
# to prove the portable subset works off macOS (what a cloud session runs).
# Exits non-zero unless that check exits 0, prints a `SKIP build` and a
# `SKIP test` line, and ends with `CHECK: PASS (portable subset)`.
# The repo is mounted read-write at its own path; in a git worktree the main
# checkout's .git dir is mounted too, so git (and submodule checks) work.
# Container logs go to out/logs/portable/. Needs Docker (e.g. colima).
# Portable: bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
qr="$root/scripts/quiet-run.sh"
platform=linux/amd64

if ! docker info >/dev/null 2>&1; then
  echo "PORTABLE: FAIL docker is not available (start colima or Docker Desktop)"
  exit 2
fi

# The image is ubuntu:24.04 plus scripts/setup-linux.sh, made with create/cp/
# start/commit rather than `docker build`, so it works with or without
# BuildKit and without mounting temp dirs into the Docker VM. Its tag is a
# hash of the inputs, so it is rebuilt only when they change.
base=ubuntu:24.04
# On an arm64 Docker host (colima on Apple Silicon) amd64 runs under qemu-user,
# which can't run the GHC-built shellcheck; use its native arm64 static build.
sc_arch=""
case $(docker info --format '{{.Architecture}}' 2>/dev/null) in
  aarch64 | arm64) sc_arch=aarch64 ;;
esac
tag=$(printf '%s %s\n' "$base" "$sc_arch" | cat - scripts/setup-linux.sh scripts/tools.lock | cksum | awk '{print $1}')
image="morns-portable:$tag"

make_image() {
  docker pull -q --platform "$platform" "$base" || return 1
  cid=$(docker create --platform "$platform" -e SHELLCHECK_ARCH="$sc_arch" "$base" bash -c \
    "bash /tmp/setup/setup-linux.sh /tmp/setup/tools.lock && git config --system --add safe.directory '*'") || return 1
  docker cp "$root/scripts/." "$cid:/tmp/setup" &&
    docker start -a "$cid" &&
    docker commit "$cid" "$image"
  rc=$?
  docker rm "$cid" >/dev/null
  return $rc
}

# Internal: quiet-run.sh needs a command, not a function.
if [ "${1:-}" = "--make-image" ]; then make_image; exit $?; fi

if ! docker image inspect "$image" >/dev/null 2>&1; then
  bash "$qr" --summary IMAGE portable-image -- bash "$0" --make-image || exit 1
fi

mounts="-v $root:$root"
common=$(cd "$(git rev-parse --git-common-dir)" && pwd)
case "$common" in
  "$root"/*) ;;
  *) mounts="$mounts -v $common:$common" ;;
esac

# Docker VMs share only some host dirs (colima: ~ only); fail clearly if the
# repo isn't one of them, instead of running against an empty mount.
# shellcheck disable=SC2086
if ! docker run --rm --platform "$platform" $mounts "$image" test -f "$root/justfile"; then
  echo "PORTABLE: FAIL $root is not shared with the Docker VM (colima shares ~ only)"
  exit 2
fi

out=$(mktemp "${TMPDIR:-/tmp}/morns-portable-out.XXXXXX") || exit 2
# shellcheck disable=SC2086
docker run --rm --platform "$platform" $mounts -w "$root" \
  -e MORNS_LOG_DIR="$root/out/logs/portable" \
  "$image" just check > "$out" 2>&1
rc=$?
cat "$out"

fail=""
[ $rc -eq 0 ] || fail="$fail; just check exited $rc"
/usr/bin/grep -q '^SKIP build' "$out" || fail="$fail; no 'SKIP build' line"
/usr/bin/grep -q '^SKIP test' "$out" || fail="$fail; no 'SKIP test' line"
tail -n 1 "$out" | /usr/bin/grep -q '^CHECK: PASS (portable subset)' || fail="$fail; last line is not 'CHECK: PASS (portable subset)'"
rm -f "$out"
if [ -n "$fail" ]; then
  echo "PORTABLE: FAIL (${fail#; })"
  exit 1
fi
echo "PORTABLE: PASS ($platform)"
