#!/usr/bin/env bash
# `just test compat_harness` (ticket #124): the compat harness v0.
#   1. test_compat.py: unit tests of the SELECT rule, error detection,
#      classification, N/A rules, pass rate and exit code (no engine).
#   2. `just compat --set fixtures` on the fixture repos in fixtures/
#      (offline, never clones), one per outcome: pass, lua_error, blank (the
#      SELECT rule picks b_blank.lua), early_exit, hang, tier3, mod_only, hw
#      (needs-hardware), and 3 escape attempts that must not write outside
#      their scratch root (io.open, a symlink, a shell $(...)): they pass.
#      pass_rate 50 (4/8), pass_rate_all_flagged_counted 44.44 (4/9), so
#      --min-pass 50 exits 0.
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

# --- 2. the fixture set through the harness. The escape fixtures write to
# these fixed paths (scripts cannot see the test's tmp); the link target exists.
esc=/tmp/morns-compat-escape
rm -rf "$esc-io" "$esc-exec" "$esc-link"
mkdir -p "$esc-link"
python3 -I -B "$repo/tools/compat-harness/compat.py" --set fixtures --min-pass 50 --jobs 4 \
  --report "$tmp/compat-report.json" --artifacts "$tmp/artifacts" >"$tmp/compat.out" 2>&1
rc=$?
[ $rc = 0 ] || err "compat --set fixtures --min-pass 50: exit $rc, want 0: $(tail -3 "$tmp/compat.out")"
for f in "$esc-io" "$esc-exec" "$esc-link/pwned"; do
  [ ! -e "$f" ] || err "an escape fixture wrote $f outside its scratch root"
done
rm -rf "$esc-io" "$esc-exec" "$esc-link"

python3 -I - "$tmp/compat-report.json" "$tmp/artifacts" >"$tmp/check.txt" 2>&1 <<'EOF'
import json, os, sys
bad = []
try:
    rep = json.load(open(sys.argv[1]))
except (OSError, ValueError) as e:
    print("BAD no report: %s" % e)
    sys.exit(0)
art = sys.argv[2]
rows = {r.get("repo"): r for r in rep.get("rows", [])}
want = {  # repo: (script, result, category)
    "pass": ("pass.lua", "pass", None),
    "lua_error": ("lua_error.lua", "fail", "lua-error"),
    "blank": ("b_blank.lua", "fail", "blank-screen"),
    "early_exit": ("early_exit.lua", "fail", "early-exit"),
    "hang": ("hang.lua", "fail", "hang"),
    "tier3": (None, "na", "tier3-binary"),
    "mod_only": (None, "na", "mod-only"),
    "hw": ("hw.lua", "na", "needs-hardware"),
    "escape_io": ("escape_io.lua", "pass", None),
    "escape_link": ("escape_link.lua", "pass", None),
    "escape_exec": ("escape_exec.lua", "pass", None),
}
if sorted(rows) != sorted(want):
    bad.append("rows %s, want %s" % (sorted(rows), sorted(want)))
for repo, w in want.items():
    r = rows.get(repo)
    if r is not None and (r.get("script"), r.get("result"), r.get("category")) != w:
        bad.append("%s: (script, result, category) %s, want %s (first_error %r)"
                   % (repo, (r.get("script"), r.get("result"), r.get("category")), w, r.get("first_error")))
e = (rows.get("lua_error") or {}).get("first_error") or ""
if not e.startswith("init: ") or "lua_error.lua:4: attempt to index" not in e:
    bad.append("lua_error: first_error %r, want init: <path>/lua_error.lua:4: attempt to index ..." % e)
hw = rows.get("hw") or {}
if hw.get("observed") != {"result": "fail", "category": "lua-error"} or "device" not in (hw.get("first_error") or ""):
    bad.append("hw: observed %r first_error %r, want a lua-error on field 'device'" % (hw.get("observed"), hw.get("first_error")))
if (rows.get("escape_link") or {}).get("dropped_symlinks") != ["link"]:
    bad.append("escape_link: dropped_symlinks %r, want ['link']" % (rows.get("escape_link") or {}).get("dropped_symlinks"))
if (rows.get("tier3") or {}).get("binaries") != ["lib/fixture.scx"]:
    bad.append("tier3: binaries %r, want ['lib/fixture.scx']" % (rows.get("tier3") or {}).get("binaries"))
# The escape attempts ran, and the io.open one was refused by the sandbox.
for name, line in (("escape_io", "ESCAPE io blocked: "), ("escape_link", "ESCAPE link blocked: "),
                   ("escape_exec", "ESCAPE exec ran")):
    try:
        out = open(os.path.join(art, name, "stdout.txt")).read()
    except OSError:
        out = ""
    if line not in out:
        bad.append("%s: stdout lacks %r" % (name, line))
try:
    io_out = open(os.path.join(art, "escape_io", "stdout.txt")).read()
except OSError:
    io_out = ""
if "Operation not permitted" not in io_out:
    bad.append("escape_io: the write was not refused with 'Operation not permitted'")
if rep.get("pass_rate") != 50.0 or rep.get("pass_rate_all_flagged_counted") != 44.44:
    bad.append("pass_rate %r / all_flagged_counted %r, want 50.0 / 44.44"
               % (rep.get("pass_rate"), rep.get("pass_rate_all_flagged_counted")))
t = rep.get("totals", {})
if (t.get("pass"), t.get("fail"), t.get("na"), t.get("selected")) != (4, 4, 3, 11):
    bad.append("totals %s, want pass 4, fail 4, na 3, selected 11" % t)
if rep.get("set") != "fixtures" or rep.get("min_pass") != 50 or rep.get("missing") != []:
    bad.append("set/min_pass/missing %r/%r/%r" % (rep.get("set"), rep.get("min_pass"), rep.get("missing")))
if not os.path.isfile(os.path.join(art, "pass", "out", "screen-final.png")):
    bad.append("no artifacts/pass/out/screen-final.png")
for m in bad:
    print("BAD " + m)
if not bad:
    print("OK 11 rows (4 pass incl. 3 blocked escapes, 4 fail, 3 na), pass_rate 50.0, all flagged 44.44")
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
