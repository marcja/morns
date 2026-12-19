#!/usr/bin/env bash
# `just worktree-remove <dir> [--force]`: remove a linked worktree made by
# `just worktree-init`. `git worktree remove` refuses worktrees with submodules, and
# `git submodule deinit --all` inside one clears submodule.* from the shared .git/config
# (f-20261219-6ab8), so this rm -rf's the directory and prunes instead; never deinit.
# Refuses the main checkout, a dirty worktree, ignored files other than build/ and out/logs/
# (out/tickets markers, .env, notes), HEAD commits not on main (also when detached), and
# submodule commits on no remote; --force overrides all but the main-checkout check.
# Deletes nothing but the worktree directory.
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
fetch_hint="run git fetch first if the work may already be merged, or use --force"
dirty=$(git -C "$dir" status --porcelain --ignore-submodules=none 2>/dev/null | /usr/bin/grep -v '^!!' || true)
if [ -n "$dirty" ]; then
  echo "worktree-remove: $dir has uncommitted changes" >&2; exit 1
fi
# Ignored files are deleted too: only build/ and out/logs/ are regenerable.
ignored=$(git -C "$dir" status --porcelain --ignored -uall 2>/dev/null | /usr/bin/grep '^!! ' |
  /usr/bin/grep -v -e '^!! build/' -e '^!! out/logs/' || true)
if [ $force = 0 ] && [ -n "$ignored" ]; then
  echo "worktree-remove: removing $dir would delete these ignored files (--force to delete):" >&2
  printf '%s\n' "$ignored" | sed 's/^!! /  /' >&2
  exit 1
fi
if [ $force = 0 ] && [ -n "$(git -C "$dir" rev-list "main..HEAD" 2>/dev/null)" ]; then
  echo "worktree-remove: HEAD has commits not on main ($fetch_hint; a squash-merged branch needs --force)" >&2; exit 1
fi
if [ $force = 0 ]; then
  # shellcheck disable=SC2016 # $sm_path expands in the submodule shell
  unpushed=$(git -C "$dir" submodule foreach --quiet \
    'git rev-list --branches --not --remotes 2>/dev/null | head -1 | sed "s|^|$sm_path: |"' 2>/dev/null)
  if [ -n "$unpushed" ]; then
    echo "worktree-remove: submodule commits on local branches are on no remote:" >&2
    printf '%s\n' "$unpushed" | sed 's/^/  /' >&2
    echo "  ($fetch_hint)" >&2
    exit 1
  fi
fi
rm -rf "$dir" && git -C "$main" worktree prune && echo "worktree-remove: removed $dir"
