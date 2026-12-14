#!/usr/bin/env bash
# ok/bad only echo, so `test && ok || bad` is a safe if-then-else here.
# shellcheck disable=SC2015
# Self-test for scripts/harness_log.py (`just friction`, `just ledger`):
#  - the committed logs validate;
#  - each bad fixture fails, and every bad line in it is reported by line number;
#  - add --dry-run prints a valid entry and writes nothing; add appends one line;
#  - a ledger entry citing an unknown friction id fails;
#  - off a ticket branch, --dry-run still works (placeholder ticket) but a real add needs --ticket;
#  - blank text is refused; just resolves relative paths against the caller's directory.
# Portable: bash 3.2 and 5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root" || exit 2
hl="python3 scripts/harness_log.py"
fx=tests/harness/fixtures
tmp=$(mktemp -d "${TMPDIR:-/tmp}/harness-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fails=0
ok()   { echo "ok   $1"; }
bad()  { echo "FAIL $1"; fails=$((fails + 1)); }

# 1. committed logs are valid
$hl ledger --validate >/dev/null && ok "ledger.jsonl valid" || bad "ledger.jsonl valid"
$hl friction --validate >/dev/null && ok "friction.jsonl valid" || bad "friction.jsonl valid"

# 2. bad fixtures fail, each bad line reported
out=$($hl ledger --validate "$fx/bad-ledger.jsonl" 2>&1) && bad "bad-ledger fails" || ok "bad-ledger fails"
for n in 1 2 3 4 5 6 7; do
  printf '%s\n' "$out" | /usr/bin/grep -q "bad-ledger.jsonl:$n:" && ok "bad-ledger line $n reported" \
    || bad "bad-ledger line $n reported ($out)"
done
out=$($hl friction --validate "$fx/bad-friction.jsonl" 2>&1) && bad "bad-friction fails" || ok "bad-friction fails"
for n in 1 2 3 4 5 6 7 8; do
  printf '%s\n' "$out" | /usr/bin/grep -q "bad-friction.jsonl:$n:" && ok "bad-friction line $n reported" \
    || bad "bad-friction line $n reported ($out)"
done

# 3. dry run prints valid JSON and writes nothing
cp docs/harness/friction.jsonl "$tmp/f.jsonl"
before=$(wc -l < "$tmp/f.jsonl")
out=$($hl friction --file "$tmp/f.jsonl" --ticket 11 --kind wrong-assumption --what "a b" --cost 5m \
  --cause c --fix f --dry-run) && ok "friction dry-run exits 0" || bad "friction dry-run exits 0 ($out)"
[ "$(wc -l < "$tmp/f.jsonl")" -eq "$before" ] && ok "dry-run writes nothing" || bad "dry-run writes nothing"
case $out in *'"what": "a b"'*|*'"what":"a b"'*) ok "dry-run prints entry";; *) bad "dry-run prints entry ($out)";; esac

# 4. add appends exactly one valid line; the id it prints is in the file
id=$($hl friction add --file "$tmp/f.jsonl" --ticket 11 --kind env --what w --cost 1m --cause c --fix f)
[ "$(wc -l < "$tmp/f.jsonl")" -eq $((before + 1)) ] && ok "add appends one line" || bad "add appends one line"
/usr/bin/grep -q "\"id\": *\"$id\"" "$tmp/f.jsonl" && ok "add prints id ($id)" || bad "add prints id ($id)"
$hl friction --validate "$tmp/f.jsonl" >/dev/null && ok "appended file valid" || bad "appended file valid"

# 5. add refuses an invalid entry and leaves the file alone
$hl friction --file "$tmp/f.jsonl" --ticket 11 --kind nope --what w --cost 1m --cause c --fix f >/dev/null 2>&1 \
  && bad "invalid add refused" || ok "invalid add refused"
[ "$(wc -l < "$tmp/f.jsonl")" -eq $((before + 1)) ] && ok "invalid add writes nothing" || bad "invalid add writes nothing"

# 6. ledger add, with friction cross-reference against --friction-file
cp docs/harness/ledger.jsonl "$tmp/l.jsonl"
$hl ledger add --file "$tmp/l.jsonl" --friction-file "$tmp/f.jsonl" --ticket 11 --pr 99 --outcome merged \
  --tokens 1234 --rework 0 --friction "$id" >/dev/null && ok "ledger add" || bad "ledger add"
$hl ledger --validate "$tmp/l.jsonl" --friction-file "$tmp/f.jsonl" >/dev/null && ok "ledger valid after add" \
  || bad "ledger valid after add"
$hl ledger --file "$tmp/l.jsonl" --friction-file "$tmp/f.jsonl" --ticket 11 --outcome merged \
  --friction f-19990101-dead >/dev/null 2>&1 && bad "unknown friction id refused" || ok "unknown friction id refused"

# 7. off a ticket branch (copy outside any git repo): dry-run uses a placeholder, add needs a ticket
mkdir -p "$tmp/repo/scripts" "$tmp/repo/docs/harness"
cp scripts/harness_log.py "$tmp/repo/scripts/"; cp -R docs/harness/schemas "$tmp/repo/docs/harness/"
: > "$tmp/repo/docs/harness/friction.jsonl"
out=$(cd "$tmp" && MORNS_TICKET='' GIT_CEILING_DIRECTORIES="$tmp" python3 repo/scripts/harness_log.py friction \
  --kind env --what w --cost 1m --cause c --fix f --dry-run 2>/dev/null) && ok "dry-run without ticket exits 0" \
  || bad "dry-run without ticket exits 0 ($out)"
case $out in *'"ticket": "unknown"'*) ok "dry-run placeholder ticket";; *) bad "dry-run placeholder ticket ($out)";; esac
(cd "$tmp" && MORNS_TICKET='' GIT_CEILING_DIRECTORIES="$tmp" python3 repo/scripts/harness_log.py friction \
  --kind env --what w --cost 1m --cause c --fix f >/dev/null 2>&1) && bad "add without ticket refused" \
  || ok "add without ticket refused"
[ ! -s "$tmp/repo/docs/harness/friction.jsonl" ] && ok "add without ticket writes nothing" || bad "add without ticket writes nothing"

# 8. blank text refused
$hl friction --file "$tmp/f.jsonl" --ticket 11 --kind env --what "   " --cost 1m --cause c --fix f >/dev/null 2>&1 \
  && bad "blank what refused" || ok "blank what refused"

# 9. just resolves relative paths against the directory it was called from
if command -v just >/dev/null 2>&1; then
  out=$(cd tests/harness && just friction --validate fixtures/bad-friction.jsonl 2>&1)
  case $out in *"fixtures/bad-friction.jsonl:1:"*) ok "just: relative path from subdir";; *) bad "just: relative path from subdir ($out)";; esac
  (cd docs/harness && just friction --validate friction.jsonl >/dev/null 2>&1) && ok "just: relative valid path from subdir" \
    || bad "just: relative valid path from subdir"
else
  echo "skip just path tests (no just)"
fi

if [ $fails -eq 0 ]; then echo "harness logs: all passed"; exit 0; fi
echo "harness logs: $fails failed"; exit 1
