#!/usr/bin/env bash
# ok/bad only echo, so `test && ok || bad` is a safe if-then-else here.
# shellcheck disable=SC2015
# Self-test for scripts/harness_log.py (`just friction`, `just ledger`):
#  - the committed logs (one JSON file per entry) validate;
#  - each bad fixture fails, and every bad line in it is reported by line number;
#  - add --dry-run prints a valid entry and writes nothing; add writes one new file (and never overwrites);
#  - a ledger entry citing an unknown friction id fails;
#  - off a ticket branch, --dry-run still works (placeholder ticket) but a real add needs --ticket;
#  - blank text is refused; just resolves relative paths against the caller's directory.
# Portable: bash 3.2 and 5, no GNU-only flags.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root" || exit 2
hl="python3 scripts/harness_log.py"
fx=tests/harness_log/fixtures
tmp=$(mktemp -d "${TMPDIR:-/tmp}/harness-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fails=0
ok()   { echo "ok   $1"; }
bad()  { echo "FAIL $1"; fails=$((fails + 1)); }
cnt()  { /usr/bin/find "$1" -type f | wc -l | tr -d ' '; }

# 1. committed logs are valid
$hl ledger --validate >/dev/null && ok "ledger/ valid" || bad "ledger/ valid"
$hl friction --validate >/dev/null && ok "friction/ valid" || bad "friction/ valid"

# 2. bad JSONL fixtures (the draft format; --validate FILE) report every bad line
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

# 3. a bad directory: every bad file is named
fd="$tmp/fd"; mkdir "$fd"
good='{"id":"f-20261213-0001","ticket":4,"time":"2026-12-13","kind":"env","what":"x","cost":"5m","cause":"x","fix":"x"}'
printf '%s\n' "$good" > "$fd/f-20261213-0001.json"
printf '%s\n' "${good/0001/0002}" | sed 's/"env"/"nope"/' > "$fd/f-20261213-0002.json"      # bad kind
printf '%s\n' "${good/0001/0003}" > "$fd/f-20261213-0004.json"                                # name != id
printf '%s\n' "${good/0001/0005}" > "$fd/f-20261213-0005.json"
printf '%s\n' "${good/0001/0005}" > "$fd/f-20261213-0099.json"                                # duplicate id
printf 'not json\n' > "$fd/f-20261213-0006.json"
out=$($hl friction --validate "$fd" 2>&1) && bad "bad dir fails" || ok "bad dir fails"
for f in 0002 0004 0006 0099; do
  printf '%s\n' "$out" | /usr/bin/grep -q "f-20261213-$f.json: " && ok "bad dir names $f" || bad "bad dir names $f ($out)"
done
printf '%s\n' "$out" | /usr/bin/grep -q "duplicate id" && ok "duplicate id reported" || bad "duplicate id reported ($out)"
printf '%s\n' "$out" | /usr/bin/grep -q "f-20261213-0001.json: " && bad "good file not reported" || ok "good file not reported"

# 4. add --dry-run prints a valid entry and writes nothing; add writes one new file
fdir="$tmp/friction"; ldir="$tmp/ledger"; mkdir "$fdir" "$ldir"
cp docs/harness/friction/*.json "$fdir/"
before=$(cnt "$fdir")
out=$($hl friction --dir "$fdir" --ticket 11 --kind wrong-assumption --what "a b" --cost 5m \
  --cause c --fix f --dry-run) && ok "friction dry-run exits 0" || bad "friction dry-run exits 0 ($out)"
[ "$(cnt "$fdir")" -eq "$before" ] && ok "dry-run writes nothing" || bad "dry-run writes nothing"
printf '%s\n' "$out" | python3 -c 'import json,sys; json.loads(sys.stdin.read())' && ok "dry-run prints JSON" || bad "dry-run prints JSON"

id=$($hl friction add --dir "$fdir" --ticket 11 --kind env --what w --cost 1m --cause c --fix f)
[ "$(cnt "$fdir")" -eq $((before + 1)) ] && ok "add writes one file" || bad "add writes one file"
[ -f "$fdir/$id.json" ] && ok "add names the file after the id ($id)" || bad "add names the file after the id ($id)"
/usr/bin/find "$fdir" -name '.*' -type f | /usr/bin/grep -q . && bad "no temp files left" || ok "no temp files left"
$hl friction --validate "$fdir" >/dev/null && ok "dir valid after add" || bad "dir valid after add"
id2=$($hl friction add --dir "$fdir" --ticket 11 --kind env --what w --cost 1m --cause c --fix f)
[ "$id" != "$id2" ] && ok "two adds get distinct ids" || bad "two adds get distinct ids"

# 5. invalid add writes nothing
$hl friction --dir "$fdir" --ticket 11 --kind nope --what w --cost 1m --cause c --fix f >/dev/null 2>&1 \
  && bad "invalid add refused" || ok "invalid add refused"
[ "$(cnt "$fdir")" -eq $((before + 2)) ] && ok "invalid add writes nothing" || bad "invalid add writes nothing"

# 6. ledger add, with friction cross-reference against --friction-dir
$hl ledger add --dir "$ldir" --friction-dir "$fdir" --ticket 11 --pr 99 --outcome merged \
  --tokens 1234 --rework 0 --friction "$id" >/dev/null && ok "ledger add" || bad "ledger add"
[ "$(cnt "$ldir")" -eq 1 ] && ok "ledger add writes one file" || bad "ledger add writes one file"
case $(cd "$ldir" && echo *) in 11-*.json) ok "ledger file named <ticket>-...";; *) bad "ledger file named <ticket>-... ($(cd "$ldir" && echo *))";; esac
$hl ledger --validate "$ldir" --friction-dir "$fdir" >/dev/null && ok "ledger valid after add" || bad "ledger valid after add"
$hl ledger add --dir "$ldir" --friction-dir "$fdir" --ticket 11 --outcome merged >/dev/null && ok "second ledger add" || bad "second ledger add"
[ "$(cnt "$ldir")" -eq 2 ] && ok "ledger adds never overwrite" || bad "ledger adds never overwrite"
$hl ledger --dir "$ldir" --friction-dir "$fdir" --ticket 11 --outcome merged \
  --friction f-19990101-dead >/dev/null 2>&1 && bad "unknown friction id refused" || ok "unknown friction id refused"

# 7. --export prints one JSON object per line, for every entry
n=$($hl friction --export | wc -l | tr -d ' ')
[ "$n" -eq "$(cnt docs/harness/friction)" ] && ok "export: one line per friction file" || bad "export: one line per friction file ($n)"
$hl ledger --export | python3 -c 'import json,sys; [json.loads(l) for l in sys.stdin]' && ok "export lines are JSON" || bad "export lines are JSON"

# 8. off a ticket branch, --dry-run still works (placeholder ticket) but a real add needs --ticket
mkdir -p "$tmp/repo/scripts" "$tmp/repo/docs/harness/friction"
cp scripts/harness_log.py "$tmp/repo/scripts/"; cp -R docs/harness/schemas "$tmp/repo/docs/harness/"
out=$(cd "$tmp" && MORNS_TICKET='' GIT_CEILING_DIRECTORIES="$tmp" python3 repo/scripts/harness_log.py friction \
  --kind env --what w --cost 1m --cause c --fix f --dry-run 2>&1) && ok "dry-run without ticket works" || bad "dry-run without ticket works ($out)"
case $out in *unknown*) ok "dry-run uses placeholder";; *) bad "dry-run uses placeholder ($out)";; esac
(cd "$tmp" && MORNS_TICKET='' GIT_CEILING_DIRECTORIES="$tmp" python3 repo/scripts/harness_log.py friction \
  --kind env --what w --cost 1m --cause c --fix f >/dev/null 2>&1) && bad "add without ticket refused" || ok "add without ticket refused"
[ "$(cnt "$tmp/repo/docs/harness/friction")" -eq 0 ] && ok "add without ticket writes nothing" || bad "add without ticket writes nothing"

# 9. blank text refused
$hl friction --dir "$fdir" --ticket 11 --kind env --what "   " --cost 1m --cause c --fix f >/dev/null 2>&1 \
  && bad "blank what refused" || ok "blank what refused"

# 10. just resolves relative paths against the directory it was called from
if command -v just >/dev/null 2>&1; then
  out=$(cd tests/harness_log && just friction --validate fixtures/bad-friction.jsonl 2>&1)
  case $out in *"fixtures/bad-friction.jsonl:1:"*) ok "just: relative path from subdir";; *) bad "just: relative path from subdir ($out)";; esac
  (cd docs/harness && just friction --validate friction >/dev/null 2>&1) && ok "just: relative valid path from subdir" \
    || bad "just: relative valid path from subdir"
else
  echo "skip just path tests (no just)"
fi

if [ $fails -eq 0 ]; then echo "harness logs: all passed"; exit 0; fi
echo "harness logs: $fails failed"; exit 1
