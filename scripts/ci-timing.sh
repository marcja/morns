#!/usr/bin/env bash
# Checks a finished CI run's `check` job (ticket #22, reused by #13).
#   ci-timing.sh <run-id> [--max-minutes N] [--expect-log TEXT] [--repo OWNER/REPO]
# Prints one line, "CI-TIMING: PASS|FAIL check <conclusion> in Ns ...", and
# exits 0 only if job `check` concluded success, ran within N minutes (when
# given) and its log contains TEXT (when given).
# Uses `gh run view <id> --json conclusion,jobs` (and `--log` for --expect-log),
# parsed with jq. GH (default: gh) overrides the gh command, for tests.
# Portable: bash 3.2/5.
set -u
usage() { echo "usage: ci-timing.sh <run-id> [--max-minutes N] [--expect-log TEXT] [--repo OWNER/REPO]" >&2; exit 2; }

run=${1:-}
case $run in '' | -*) usage ;; esac
shift
max="" expect="" repo=()
while [ $# -gt 0 ]; do
  case $1 in
    --max-minutes) [ $# -ge 2 ] || usage; max=$2; shift 2 ;;
    --expect-log) [ $# -ge 2 ] || usage; expect=$2; shift 2 ;;
    --repo) [ $# -ge 2 ] || usage; repo=(--repo "$2"); shift 2 ;;
    *) usage ;;
  esac
done
case $max in *[!0-9]*) usage ;; esac
gh=${GH:-gh}

json=$($gh run view "$run" ${repo[@]+"${repo[@]}"} --json conclusion,jobs) \
  || { echo "CI-TIMING: FAIL cannot read run $run"; exit 1; }

# conclusion, seconds (startedAt..completedAt), job id of the job named "check".
read -r concl secs job <<EOF
$(printf '%s\n' "$json" | jq -r '
  [.jobs[] | select(.name == "check")] | first // empty
  | [(.conclusion // "none" | if . == "" then "none" else . end),
     (if (.startedAt // "") != "" and (.completedAt // "") != ""
      then ((.completedAt | fromdateiso8601) - (.startedAt | fromdateiso8601)) else -1 end),
     (.databaseId // 0)]
  | @tsv')
EOF
if [ -z "${concl:-}" ]; then
  echo "CI-TIMING: FAIL run $run has no job named check"
  exit 1
fi

why=""
[ "$concl" = success ] || why="$why; conclusion is $concl"
if [ -n "$max" ]; then
  if [ "$secs" -lt 0 ]; then
    why="$why; job has no start/end time"
  elif [ "$secs" -gt $((max * 60)) ]; then
    why="$why; took ${secs}s, over ${max} min"
  fi
fi
if [ -n "$expect" ]; then
  log=$($gh run view "$run" ${repo[@]+"${repo[@]}"} --log --job "$job" 2>/dev/null) || log=""
  printf '%s\n' "$log" | grep -qF -- "$expect" || why="$why; log lacks \"$expect\""
fi

if [ -n "$why" ]; then
  echo "CI-TIMING: FAIL check $concl in ${secs}s (run $run)${why}"
  exit 1
fi
echo "CI-TIMING: PASS check $concl in ${secs}s (run $run)"
