#!/usr/bin/env bash
# `just test compat_harness` (ticket #124): the compat harness v0.
#   1. test_compat.py: unit tests of the SELECT rule, error detection,
#      classification, N/A rules, pass rate and exit code (no engine).
#   2. `just compat --set fixtures` on the 3 fixture repos in fixtures/
#      (offline, never clones): pass -> pass, lua_error -> fail/lua-error,
#      blank -> fail/blank-screen with b_blank.lua picked by the SELECT rule;
#      pass_rate 33.33, so --min-pass 33 exits 0.
# MORNS_KEEP_ARTIFACTS=<dir> keeps the report and per-repo artifacts.
# Never builds: run `just build morns-engine` first. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
bin="$repo/build/engine/morns-engine"
# The engine builds only on macOS arm64 (ADR 0015); the portable subset skips it.
if [ "${MORNS_PORTABLE:-0}" = 1 ] || [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
  echo "SKIP compat_harness (needs macOS arm64)"
  exit 0
fi
if [ ! -x "$bin" ]; then
  echo "tests/compat_harness/run.sh:1: error: $bin missing; run just build morns-engine"
  exit 1
fi
fail=0
err() { echo "tests/compat_harness/run.sh:1: error: $*"; fail=1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/compat_harness.XXXXXX")
# shellcheck disable=SC2329 # called by the EXIT trap
keep() {
  if [ -n "${MORNS_KEEP_ARTIFACTS:-}" ]; then
    mkdir -p "$MORNS_KEEP_ARTIFACTS" && cp -R "$tmp/." "$MORNS_KEEP_ARTIFACTS/"
  fi
  rm -rf "$tmp"
}
trap keep EXIT

# --- 1. unit tests.
if ! python3 -I -B "$here/test_compat.py" >"$tmp/unit.txt" 2>&1; then
  err "test_compat.py failed: $(/usr/bin/grep -m3 'FAIL:\|ERROR:\|Error' "$tmp/unit.txt" | tr '\n' ' ')"
fi

# --- 2. the fixture set through the harness.
python3 -I -B "$repo/tools/compat-harness/compat.py" --set fixtures --min-pass 33 --jobs 3 \
  --report "$tmp/compat-report.json" --artifacts "$tmp/artifacts" >"$tmp/compat.out" 2>&1
rc=$?
[ $rc = 0 ] || err "compat --set fixtures --min-pass 33: exit $rc, want 0: $(tail -3 "$tmp/compat.out")"

python3 -I - "$tmp/compat-report.json" "$tmp/artifacts" >"$tmp/check.txt" 2>&1 <<'EOF'
import json, os, sys
bad = []
try:
    rep = json.load(open(sys.argv[1]))
except (OSError, ValueError) as e:
    print("BAD no report: %s" % e)
    sys.exit(0)
rows = {r.get("repo"): r for r in rep.get("rows", [])}
want = {
    "pass": ("pass.lua", "pass", None),
    "lua_error": ("lua_error.lua", "fail", "lua-error"),
    "blank": ("b_blank.lua", "fail", "blank-screen"),
}
if sorted(rows) != sorted(want):
    bad.append("rows %s, want %s" % (sorted(rows), sorted(want)))
for repo, (script, result, cat) in want.items():
    r = rows.get(repo)
    if r is None:
        continue
    got = (r.get("script"), r.get("result"), r.get("category"))
    if got != (script, result, cat):
        bad.append("%s: (script, result, category) %s, want %s (first_error %r)"
                   % (repo, got, (script, result, cat), r.get("first_error")))
e = (rows.get("lua_error") or {}).get("first_error") or ""
if not e.startswith("init: ") or "lua_error.lua:4: attempt to index" not in e:
    bad.append("lua_error: first_error %r, want init: <path>/lua_error.lua:4: attempt to index ..." % e)
if (rows.get("pass") or {}).get("first_error") is not None:
    bad.append("pass: first_error %r, want null" % rows["pass"]["first_error"])
if rep.get("pass_rate") != 33.33:
    bad.append("pass_rate %r, want 33.33" % rep.get("pass_rate"))
t = rep.get("totals", {})
if (t.get("pass"), t.get("fail"), t.get("na"), t.get("selected")) != (1, 2, 0, 3):
    bad.append("totals %s, want pass 1, fail 2, na 0, selected 3" % t)
if rep.get("set") != "fixtures" or rep.get("min_pass") != 33 or rep.get("missing") != []:
    bad.append("set/min_pass/missing %r/%r/%r" % (rep.get("set"), rep.get("min_pass"), rep.get("missing")))
if not os.path.isfile(os.path.join(sys.argv[2], "pass", "out", "screen-final.png")):
    bad.append("no artifacts/pass/out/screen-final.png")
for m in bad:
    print("BAD " + m)
if not bad:
    print("OK 3 rows (pass, lua-error, blank-screen), pass_rate 33.33")
EOF
if /usr/bin/grep -q '^OK ' "$tmp/check.txt"; then
  echo "compat_harness: $(cat "$tmp/check.txt")"
else
  while IFS= read -r line; do err "${line#BAD }"; done <"$tmp/check.txt"
fi

if [ $fail = 0 ]; then
  echo "compat_harness: PASS"
else
  echo "compat_harness: FAIL"
fi
exit $fail
