#!/usr/bin/env bash
# `just worktree-init [--dry-run]`: initialize submodules (recursively) in a new
# git worktree, using the main checkout's copy of each submodule as a
# `--reference`, so worktrees don't re-clone norns, SuperCollider and friends.
# A submodule the main checkout doesn't have yet is cloned normally.
# --dry-run prints the git commands without running them.
# Portable: bash 3.2/5.
set -u
dry=0
[ "${1:-}" = "--dry-run" ] && dry=1
root=$(git rev-parse --show-toplevel) || exit 2
common=$(cd "$root" && cd "$(git rev-parse --git-common-dir)" && pwd)
main=$(dirname "$common")   # the main checkout owns the common .git dir

run() {
  if [ $dry = 1 ]; then echo "+ $*"; else "$@" || exit 1; fi
}

# init_dir DIR MAINDIR: init DIR's submodules, referencing MAINDIR's copies, then recurse.
init_dir() {
  local dir=$1 ref=$2 paths p
  [ -f "$dir/.gitmodules" ] || return 0
  paths=$(git -C "$dir" config -f .gitmodules --get-regexp '^submodule\..*\.path$' | awk '{print $2}')
  for p in $paths; do
    if [ "$ref" != "$dir" ] && [ -e "$ref/$p/.git" ]; then
      run git -C "$dir" submodule update --init --reference "$ref/$p" -- "$p"
    else
      run git -C "$dir" submodule update --init -- "$p"
    fi
    if [ $dry = 1 ] && [ ! -e "$dir/$p/.git" ]; then
      # not initialized yet, so nested .gitmodules can't be read; show intent
      echo "+ (then recurse into $p)"
      continue
    fi
    init_dir "$dir/$p" "$ref/$p"
  done
}

if [ "$main" = "$root" ]; then
  echo "worktree-init: $root is the main checkout; initializing without --reference"
else
  echo "worktree-init: $root (reference: $main)"
fi
init_dir "$root" "$main"
[ $dry = 1 ] && echo "worktree-init: dry run, nothing changed" || echo "worktree-init: done"
