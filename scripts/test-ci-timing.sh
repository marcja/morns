#!/usr/bin/env bash
# Tests scripts/ci-timing.sh against a fake gh (GH=...) that serves canned
# run JSON and logs, so no network is needed. Run by `just check` (shell_tests).
# Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Fake gh: `gh run view <id> [--repo R] --json ...` prints $tmp/<id>.json;
# `... --log --job J` prints $tmp/<id>.log.
cat > "$tmp/gh" <<EOF
#!/usr/bin/env bash
id=\$3
case " \$* " in
  *" --log "*) cat "$tmp/\$id.log" ;;
  *" --json "*) cat "$tmp/\$id.json" 2>/dev/null || { echo "no run \$id" >&2; exit 1; } ;;
esac
EOF
chmod +x "$tmp/gh"

job() { # id conclusion startedAt completedAt
  printf '{"conclusion":"%s","jobs":[{"name":"check","conclusion":"%s","startedAt":"%s","completedAt":"%s","databaseId":7}]}\n' \
    "$2" "$2" "$3" "$4" > "$tmp/$1.json"
}
job ok success 2026-12-14T00:00:00Z 2026-12-14T00:05:30Z
echo "CHECK: PASS in 300s" > "$tmp/ok.log"
job bad failure 2026-12-14T00:00:00Z 2026-12-14T00:01:00Z
echo '{"conclusion":"success","jobs":[{"name":"lint","conclusion":"success"}]}' > "$tmp/nocheck.json"

fail=0
expect() { # want_rc args...
  want=$1; shift
  out=$(GH="$tmp/gh" bash "$here/ci-timing.sh" "$@" 2>&1); rc=$?
  if [ "$want" = 0 ] && [ $rc -ne 0 ] || [ "$want" != 0 ] && [ $rc -eq 0 ]; then
    echo "scripts/test-ci-timing.sh:1: error: ci-timing.sh $* exited $rc, want $want: $out"
    fail=1
  fi
}

expect 0 ok
expect 0 ok --max-minutes 6
expect 1 ok --max-minutes 5
expect 1 ok --max-minutes 0
expect 0 ok --expect-log "CHECK: PASS" --repo o/r
expect 1 ok --expect-log "cache hit"
expect 1 bad
expect 1 nocheck
expect 1 missing
expect 2 ok --max-minutes x
expect 2

[ $fail = 0 ] && echo "test-ci-timing: PASS"
exit $fail
