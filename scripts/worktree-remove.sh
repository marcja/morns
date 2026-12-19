#!/usr/bin/env bash
# `just worktree-remove <dir> [--force]`: remove a linked worktree made by
# `just worktree-init`. `git worktree remove` refuses worktrees with submodules, and
# `git submodule deinit --all` inside one clears submodule.* from the shared .git/config
# (f-20261219-6ab8), so this rm -rf's the directory and prunes instead; never deinit.
# Refuses the main checkout, a dirty worktree, and a branch with commits not on main
# (a squash-merged branch needs --force). Deletes nothing but the worktree directory.
# Portable: bash 3.2/5.
set -u
force=0 dir=
for a in "$@"; do
  case $a in --force) force=1 ;; *) dir=$a ;; esac
done
[ -n "$dir" ] && [ -d "$dir" ] || { echo "usage: worktree-remove.sh <worktree-dir> [--force]" >&2; exit 2; }
dir=$(cd "$dir" && pwd -P) || exit 2
common=$(cd "$dir" && cd "$(git rev-parse --git-common-dir)" && pwd -P) || exit 2
main=$(dirname "$common")
[ "$dir" != "$main" ] || { echo "worktree-remove: $dir is the main checkout" >&2; exit 1; }
git -C "$main" worktree list --porcelain | /usr/bin/grep -q "^worktree $dir\$" ||
  { echo "worktree-remove: $dir is not a worktree of $main" >&2; exit 1; }
if [ -n "$(git -C "$dir" status --porcelain --ignore-submodules=none 2>/dev/null)" ]; then
  echo "worktree-remove: $dir has uncommitted changes" >&2; exit 1
fi
branch=$(git -C "$dir" symbolic-ref --short -q HEAD || true)
if [ $force = 0 ] && [ -n "$branch" ] &&
   [ -n "$(git -C "$main" rev-list "main..$branch" 2>/dev/null)" ]; then
  echo "worktree-remove: $branch has commits not on main (use --force if it was squash-merged)" >&2; exit 1
fi
rm -rf "$dir" && git -C "$main" worktree prune && echo "worktree-remove: removed $dir"
