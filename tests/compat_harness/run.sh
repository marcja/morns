#!/usr/bin/env bash
# `just test compat_harness` (ticket #124): the compat harness v0.
#   1. test_compat.py: unit tests of the SELECT rule, error detection,
#      classification, N/A rules, pass rate and exit code (no engine).
#   2. `just compat --set fixtures` on the fixture repos in fixtures/
#      (offline, never clones), one per outcome: pass, lua_error, blank (the
#      SELECT rule picks b_blank.lua), early_exit, hang, tier3, mod_only, hw
#      (needs-hardware), and 3 escape attempts that must not write outside
#      their scratch root (io.open, a symlink, a shell $(...)), secret_read
#      (a fake secret under $HOME/.config, HOME=/tmp/morns-compat-fakehome),
#      net (curl to a local listener on a free 127.0.0.1 port) and cjson_only
#      (cjson.so is not Tier 3): all of those pass, with nothing escaping.
#      cjson_scan (fixtures/scan.json gives it the survey's elf 1/scx 1 for
#      its cjson.so: the scan fallback must not make it Tier 3) passes;
#      installer (downloads a RaspberryPi UGen bundle) is N/A tier3-installer.
#      pass_rate 66.67 (8/12), all flagged counted 61.54 (8/13), ADR-literal
#      72.73 (8/11: scan.json flags lua_error midi), engine-unavailable
#      counted 66.67, so --min-pass 50 exits 0.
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
fake_home=/tmp/morns-compat-fakehome
rm -rf "$esc-io" "$esc-exec" "$esc-link" "$fake_home"
mkdir -p "$esc-link" "$fake_home/.config/gh"
echo "oauth_token: FAKESECRET-124" >"$fake_home/.config/gh/hosts.yml"
# A local listener for the net fixture: it records any connection it gets. It
# binds port 0 (the OS picks a free port, so overlapping runs never collide) and
# writes the port to $tmp/listener.log.ready.
python3 -I -c '
import socket, sys
s = socket.socket()
s.bind(("127.0.0.1", 0))
s.listen(4)
open(sys.argv[1] + ".ready", "w").write(str(s.getsockname()[1]))
while True:
    c, _ = s.accept()
    open(sys.argv[1], "a").write("connected\n")
    c.close()
' "$tmp/listener.log" 2>"$tmp/listener.err" &
listener=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do [ -s "$tmp/listener.log.ready" ] && break; sleep 0.2; done
port=$(cat "$tmp/listener.log.ready" 2>/dev/null)
case $port in
'' | *[!0-9]*) err "the local listener on 127.0.0.1 did not start: $(cat "$tmp/listener.err")" ;;
esac
# A per-run copy of the fixtures, with the listener's port filled in.
cp -R "$here/fixtures" "$tmp/fixtures"
sed "s/@NET_PORT@/$port/" "$here/fixtures/net/net.lua" >"$tmp/fixtures/net/net.lua"
export MORNS_COMPAT_FIXTURES="$tmp/fixtures"
HOME=$fake_home python3 -I -B "$repo/tools/compat-harness/compat.py" --set fixtures --min-pass 50 --jobs 4 \
  --report "$tmp/compat-report.json" --artifacts "$tmp/artifacts" >"$tmp/compat.out" 2>&1
rc=$?
kill "$listener" 2>/dev/null
wait "$listener" 2>/dev/null
[ ! -s "$tmp/listener.log" ] || err "the net fixture reached the local listener: $(cat "$tmp/listener.log")"
if /usr/bin/grep -rq FAKESECRET-124 "$tmp/artifacts"; then
  err "secret_read: the fake secret reached the artifacts"
fi
rm -rf "$fake_home"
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
    "secret_read": ("secret_read.lua", "pass", None),
    "net": ("net.lua", "pass", None),
    "cjson_only": ("cjson_only.lua", "pass", None),
    "cjson_scan": ("cjson_scan.lua", "pass", None),
    "installer": ("installer.lua", "na", "tier3-installer"),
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
                   ("escape_exec", "ESCAPE exec ran"), ("secret_read", "SECRET io blocked: "),
                   ("net", "NET curl exit ")):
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
try:
    net_out = open(os.path.join(art, "net", "stdout.txt")).read()
except OSError:
    net_out = ""
if "NET curl exit 0" in net_out:
    bad.append("net: curl to the local listener exited 0")
inst = rows.get("installer") or {}
if inst.get("observed") != {"result": "pass", "category": None} or "RaspberryPi" not in (inst.get("first_error") or ""):
    bad.append("installer: observed %r first_error %r, want a pass that downloads the RaspberryPi bundle"
               % (inst.get("observed"), inst.get("first_error")))
rates = tuple(rep.get(k) for k in ("pass_rate", "pass_rate_all_flagged_counted", "pass_rate_adr_literal",
                                   "pass_rate_engine_unavailable_counted"))
if rates != (66.67, 61.54, 72.73, 66.67) or rep.get("denominator_rule") != "runtime":
    bad.append("rates (pass, all flagged, ADR-literal, engine-unavailable counted) %r rule %r, "
               "want (66.67, 61.54, 72.73, 66.67) runtime" % (rates, rep.get("denominator_rule")))
t = rep.get("totals", {})
if (t.get("pass"), t.get("fail"), t.get("na"), t.get("selected")) != (8, 4, 4, 16):
    bad.append("totals %s, want pass 8, fail 4, na 4, selected 16" % t)
if rep.get("set") != "fixtures" or rep.get("min_pass") != 50 or rep.get("missing") != []:
    bad.append("set/min_pass/missing %r/%r/%r" % (rep.get("set"), rep.get("min_pass"), rep.get("missing")))
if not os.path.isfile(os.path.join(art, "pass", "out", "screen-final.png")):
    bad.append("no artifacts/pass/out/screen-final.png")
for m in bad:
    print("BAD " + m)
if not bad:
    print("OK 16 rows (8 pass incl. 3 blocked escapes, a blocked secret read and network, 4 fail, 4 na), "
          "pass_rate 66.67, all flagged 61.54, ADR-literal 72.73")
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
