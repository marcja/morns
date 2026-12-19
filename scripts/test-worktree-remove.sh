#!/usr/bin/env bash
# Self-test for scripts/worktree-remove.sh: removes a clean linked worktree that has a
# submodule without touching the shared submodule config (f-20261219-6ab8); refuses a
# dirty worktree, an unmerged branch and the main checkout. Portable bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/wtremove-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fails=0
G="git -c user.name=t -c user.email=t@example.com -c commit.gpgsign=false -c protocol.file.allow=always"
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails+1)); }

$G init -q -b main "$tmp/sub" && : > "$tmp/sub/f" && $G -C "$tmp/sub" add -A && $G -C "$tmp/sub" commit -q -m s
$G init -q -b main "$tmp/main" && cd "$tmp/main" || exit 2
$G submodule add -q "$tmp/sub" sub 2>/dev/null && $G commit -q -m init
$G worktree add -q -b ticket/1-x "$tmp/wt1" && $G -C "$tmp/wt1" submodule update --init -q
$G worktree add -q -b ticket/2-y "$tmp/wt2"
$G worktree add -q -b ticket/3-z "$tmp/wt3"
echo x > "$tmp/wt2/dirty"
echo y > "$tmp/wt3/y" && $G -C "$tmp/wt3" add -A && $G -C "$tmp/wt3" commit -q -m unmerged

run() { (cd "$tmp/main" && bash "$here/worktree-remove.sh" "$@" >"$tmp/out" 2>&1); }

if run "$tmp/wt1" && [ ! -e "$tmp/wt1" ] && ! git worktree list | grep -q wt1 \
   && [ -n "$(git config --get submodule.sub.url)" ]; then ok "clean merged worktree removed, submodule config intact"; else bad "clean merged worktree removed"; cat "$tmp/out"; fi
if ! run "$tmp/wt2" && [ -e "$tmp/wt2" ]; then ok "dirty worktree refused"; else bad "dirty worktree refused"; fi
if ! run "$tmp/wt3" && [ -e "$tmp/wt3" ]; then ok "unmerged branch refused"; else bad "unmerged branch refused"; fi
if ! run "$tmp/main" && [ -e "$tmp/main/.git" ]; then ok "main checkout refused"; else bad "main checkout refused"; fi
[ $fails = 0 ]
