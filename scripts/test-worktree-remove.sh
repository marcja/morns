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
$G submodule add -q "$tmp/sub" sub 2>/dev/null
printf '.env\nout/\nbuild/\n' > .gitignore && $G add .gitignore && $G commit -q -m init
$G worktree add -q -b ticket/1-x "$tmp/wt1" && $G -C "$tmp/wt1" submodule update --init -q
$G worktree add -q -b ticket/2-y "$tmp/wt2"
$G worktree add -q -b ticket/3-z "$tmp/wt3"
for n in 4 5 6 7; do $G worktree add -q -b ticket/$n-w "$tmp/wt$n"; done
echo secret > "$tmp/wt4/.env"
mkdir -p "$tmp/wt5/out/logs" "$tmp/wt5/build" && : > "$tmp/wt5/out/logs/a.log" && : > "$tmp/wt5/build/o"
mkdir -p "$tmp/wt6/out/tickets" && : > "$tmp/wt6/out/tickets/6.json"
$G -C "$tmp/wt7" submodule update --init -q
$G -C "$tmp/wt7/sub" checkout -q -b local && : > "$tmp/wt7/sub/new" && $G -C "$tmp/wt7/sub" add -A && $G -C "$tmp/wt7/sub" commit -q -m unpushed
$G -C "$tmp/wt7/sub" checkout -q --detach HEAD~1   # back at the pinned commit: the parent stays clean
echo x > "$tmp/wt2/dirty"
echo y > "$tmp/wt3/y" && $G -C "$tmp/wt3" add -A && $G -C "$tmp/wt3" commit -q -m unmerged

run() { (cd "$tmp/main" && bash "$here/worktree-remove.sh" "$@" >"$tmp/out" 2>&1); }

if run "$tmp/wt1" && [ ! -e "$tmp/wt1" ] && ! git worktree list | grep -q wt1 \
   && [ -n "$(git config --get submodule.sub.url)" ]; then ok "clean merged worktree removed, submodule config intact"; else bad "clean merged worktree removed"; cat "$tmp/out"; fi
if ! run "$tmp/wt2" && [ -e "$tmp/wt2" ]; then ok "dirty worktree refused"; else bad "dirty worktree refused"; fi
if ! run "$tmp/wt3" && [ -e "$tmp/wt3" ] && grep -q "git fetch" "$tmp/out"; then ok "unmerged branch refused with fetch hint"; else bad "unmerged branch refused"; fi
if ! run "$tmp/main" && [ -e "$tmp/main/.git" ]; then ok "main checkout refused"; else bad "main checkout refused"; fi
if ! run "$tmp/wt4" && [ -e "$tmp/wt4/.env" ] && grep -q '\.env' "$tmp/out"; then ok "ignored .env refused and listed"; else bad "ignored .env refused"; cat "$tmp/out"; fi
if run "$tmp/wt5" && [ ! -e "$tmp/wt5" ]; then ok "only build/ and out/logs/ ignored: removed"; else bad "regenerable ignored files allowed"; cat "$tmp/out"; fi
if ! run "$tmp/wt6" && [ -e "$tmp/wt6/out/tickets/6.json" ]; then ok "ignored out/tickets refused"; else bad "ignored out/tickets refused"; fi
if run "$tmp/wt4" --force && [ ! -e "$tmp/wt4" ]; then ok "--force removes ignored files"; else bad "--force removes ignored files"; fi
$G -C "$tmp/wt3" checkout -q --detach
if ! run "$tmp/wt3" && [ -e "$tmp/wt3" ]; then ok "detached HEAD with unmerged commit refused"; else bad "detached HEAD refused"; fi
if ! run "$tmp/wt7" && [ -e "$tmp/wt7" ]; then ok "unpushed submodule commit refused"; else bad "unpushed submodule commit refused"; cat "$tmp/out"; fi
[ $fails = 0 ]
