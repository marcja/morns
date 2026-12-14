#!/usr/bin/env bash
# Runs a command with quiet output (HARNESS §5).
#
#   quiet-run.sh [--summary LABEL] NAME -- CMD [ARGS...]
#       Full output goes to $MORNS_LOG_DIR/NAME.log (default out/logs/).
#       Success prints nothing (or "LABEL: PASS (Ns)").
#       Failure prints the first error line with file:line plus 5 lines of
#       context (or the last 15 lines when no file:line is found), then
#       "LABEL: FAIL (Ns) log: <path>". Exit status is the command's.
#   quiet-run.sh --excerpt LOGFILE      print the first-error excerpt only
#   quiet-run.sh --relevant N LOGFILE   print the N most relevant lines
#
# Paths under the repo root are printed repo-relative. Portable: bash 3.2/5.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)

# Strip the repo root and leading ../ (ccache base_dir rewrites) from paths.
relpaths() {
  awk -v root="$root/" '{
    while ((i = index($0, root)) > 0) $0 = substr($0, 1, i - 1) substr($0, i + length(root))
    sub(/^(\.\.\/)+/, "")
    print
  }'
}

# First error with file:line and 5 lines of context. Priority: a line that is
# both file:line and says error/FAILED; then any file:line: line; else the tail.
excerpt() {
  log=$1
  n=$(awk '
    /[A-Za-z0-9_.\/+-]+:[0-9]+(:[0-9]+)?: *(fatal error|error|Error|FAILED)/ { print NR; exit }
  ' "$log")
  if [ -z "$n" ]; then
    n=$(awk '/^[^ :]+\.[A-Za-z0-9]+:[0-9]+(:[0-9]+)?:/ { print NR; exit }' "$log")
  fi
  if [ -n "$n" ]; then
    sed -n "${n},$((n + 5))p" "$log" | relpaths
  else
    tail -n 15 "$log" | relpaths
  fi
}

# The N most relevant lines: error/failure lines with 2 lines of context after,
# in order, de-duplicated; falls back to the tail when nothing matches.
relevant() {
  max=$1 log=$2
  sel=$(awk '
    /(error|Error|ERROR|FAILED|failed|Failure|FAIL|assert|Assertion|SUMMARY|Sanitizer|[A-Za-z0-9_\/.-]+:[0-9]+)/ {
      for (i = NR; i <= NR + 2; i++) want[i] = 1
    }
    { line[NR] = $0 }
    END { for (i = 1; i <= NR; i++) if (want[i]) print line[i] }
  ' "$log")
  if [ -n "$sel" ]; then
    printf '%s\n' "$sel" | head -n "$max" | relpaths
  else
    tail -n "$max" "$log" | relpaths
  fi
}

case "${1:-}" in
  --excerpt) excerpt "$2"; exit 0 ;;
  --relevant) relevant "$2" "$3"; exit 0 ;;
esac

label=""
if [ "${1:-}" = "--summary" ]; then label=$2; shift 2; fi
name=${1:?usage: quiet-run.sh [--summary LABEL] NAME -- CMD...}
shift
[ "${1:-}" = "--" ] && shift
logdir=${MORNS_LOG_DIR:-$root/out/logs}
mkdir -p "$logdir"
log="$logdir/$name.log"

start=$(date +%s)
"$@" > "$log" 2>&1
rc=$?
secs=$(( $(date +%s) - start ))
shown=$(printf '%s\n' "$log" | relpaths)

if [ $rc -eq 0 ]; then
  [ -n "$label" ] && echo "$label: PASS (${secs}s)"
else
  excerpt "$log"
  [ -n "$label" ] && echo "$label: FAIL (${secs}s) log: $shown"
fi
exit $rc
