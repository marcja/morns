#!/usr/bin/env bash
# `just test agents`: every .claude/agents/*.md must have frontmatter with name
# (matching the file name), description and a tools allowlist; upstream-oracle and
# rt-auditor must be read-only (no Edit/Write/MultiEdit/NotebookEdit, and no Bash
# at all, since an unrestricted Bash can write); test-writer must name TESTS RED and register the tests-only hook.
# The checker is tested against tests/agents/fixtures/ first.
# Portable: bash 3.2 and 5; python3 >= 3.9, stdlib only.
# ok/bad only echo, so `test && ok || bad` is a safe if-then-else here.
# shellcheck disable=SC2015
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root" || exit 2
chk="python3 -B tests/agents/check_agents.py"
fails=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }

# 1. the checker rejects each bad fixture and accepts the good one
fx=tests/agents/fixtures
$chk --readonly good-ro "$fx/good.md" >/dev/null 2>&1 && ok "good fixture passes" || bad "good fixture passes"
for f in no-name no-description no-tools; do
  $chk "$fx/bad-$f.md" >/dev/null 2>&1 && bad "bad-$f fails" || ok "bad-$f fails"
done
for f in write bash; do
  $chk --readonly bad-ro-$f "$fx/bad-ro-$f.md" >/dev/null 2>&1 && bad "bad-ro-$f fails" || ok "bad-ro-$f fails"
done

# test-writer's hook registration check rejects a definition without the hook
$chk --tests-only-hook "$fx/bad-tw-nohook.md" >/dev/null 2>&1 && bad "bad-tw-nohook fails" || ok "bad-tw-nohook fails"
$chk --tests-only-hook "$fx/good-tw.md" >/dev/null 2>&1 && ok "good-tw passes" || bad "good-tw passes"

# 2. the real definitions
$chk --repo || fails=$((fails + 1))

[ "$fails" -eq 0 ] && echo "agents: PASS" && exit 0
echo "agents: FAIL ($fails)"
exit 1
