#!/usr/bin/env bash
# `just deps [--check|--prefix|--key|--manifest] [set...]`: the shared
# dependency cache (see common.sh for the key and layout).
#
#   deps.sh [set...]            build missing sets (default: all in sets.txt);
#                               one line per set, logs in out/logs/deps-<dep>.log
#   deps.sh --check [set...]    exit 0 if every set is cached, 1 if any is
#                               missing; never builds
#   deps.sh --prefix set        print the set's cache dir; exit 1 if missing
#   deps.sh --key set           print <set>-<hash>
#   deps.sh --manifest set      print the key inputs
# Exit 2 on usage or configuration errors. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$here/common.sh"
deps_init

mode=build
case "${1:-}" in
  --check|--prefix|--key|--manifest) mode=${1#--}; shift ;;
  --build-one) shift; deps_build_one "$@"; exit $? ;;
  -*) echo "usage: deps.sh [--check|--prefix|--key|--manifest] [set...]" >&2; exit 2 ;;
esac
sets=$*
[ -n "$sets" ] || sets=$(deps_sets)

trap 'deps_cleanup' EXIT
trap 'exit 130' INT TERM

rc=0
for set in $sets; do
  key=$(deps_key "$set") || exit 2
  dir="$DEPS_CACHE/$key"
  case $mode in
    key) echo "$key" ;;
    manifest) deps_manifest "$set" ;;
    prefix)
      mkdir -p "$DEPS_CACHE"   # so CMake can watch it for new keys (cmake/deps.cmake)
      echo "$dir"
      deps_complete "$dir" || rc=1 ;;
    check)
      if deps_complete "$dir"; then
        echo "DEPS $set: PASS (cached) $(deps_tilde "$dir")"
      else
        echo "DEPS $set: MISSING $key (run: just deps $set)"; rc=1
      fi ;;
    build)
      deps_build_set "$set"; r=$?
      deps_cleanup; DEPS_HELD_TMP=""; DEPS_HELD_LOCK=""
      [ $r -gt $rc ] && rc=$r ;;
  esac
done
exit $rc
