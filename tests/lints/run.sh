#!/usr/bin/env bash
# `just test lints`: scripts/lint-rt.py and scripts/lint-paths.sh (ticket #9).
# Fixtures live in tests/lints/fixtures/ as *.fixture files (so fmt and the
# compilers ignore them); each test copies them to a temp dir under their
# real name. Every bad rt fixture's first line is `// expect: <substring>` and
# must be reported. Clean fixtures must pass. Portable: bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
fx="$here/fixtures"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/lints.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
err() { echo "tests/lints/run.sh:1: error: $*"; fail=1; }

# copy_fixture <src> <destdir>: copy with the .fixture suffix removed.
copy_fixture() { b=$(basename "$1"); cp "$1" "$2/${b%.fixture}"; }

# --- RT lint ---
for f in "$fx"/rt/clean/*; do
  d="$tmp/rt-clean-$(basename "$f")"; mkdir -p "$d"; copy_fixture "$f" "$d"
  out=$(python3 "$root/scripts/lint-rt.py" "$d" 2>&1) || err "clean fixture $(basename "$f") was rejected: $out"
done
for f in "$fx"/rt/bad/*; do
  n=$(basename "$f")
  d="$tmp/rt-bad-$n"; mkdir -p "$d"; copy_fixture "$f" "$d"
  want=$(sed -n '1s|^// expect: ||p' "$f")
  out=$(python3 "$root/scripts/lint-rt.py" "$d" 2>&1); rc=$?
  [ $rc = 1 ] || err "bad fixture $n exited $rc, want 1"
  case $out in *"$want"*) ;; *) err "bad fixture $n: output lacks '$want': $out" ;; esac
done
python3 "$root/scripts/lint-rt.py" "$tmp/nonexistent" >/dev/null 2>&1; [ $? = 2 ] || err "lint-rt: missing dir should exit 2"
# The real tree must be clean (engine/rt/ may be empty).
out=$(python3 "$root/scripts/lint-rt.py" "$root/engine/rt" 2>&1) || err "engine/rt/ fails the RT lint: $out"

# --- Path lint ---
export LINT_PATHS_NOGIT=1
lit=/home/"we"  # not written out, so this file passes the path lint
mk_tree() { # name fixture-dir; lays files out under their encoded paths
  t="$tmp/$1"; mkdir -p "$t"
  for f in "$2"/*; do
    b=$(basename "$f"); b=${b%.fixture}
    rel=$(echo "$b" | sed 's|_|/|; s|_|/|')
    case $b in engine_matron_*) rel="engine/matron/${b#engine_matron_}" ;; overlay_*) rel="overlay/lua/${b#overlay_}" ;; *) rel=$b ;; esac
    mkdir -p "$t/$(dirname "$rel")"; cp "$f" "$t/$rel"
  done
}
mk_tree paths-clean "$fx/paths/clean"
out=$(bash "$root/scripts/lint-paths.sh" "$tmp/paths-clean" 2>&1) || err "clean path tree rejected: $out"
mk_tree paths-bad "$fx/paths/bad"
out=$(bash "$root/scripts/lint-paths.sh" "$tmp/paths-bad" 2>&1); rc=$?
[ $rc = 1 ] || err "bad path tree exited $rc, want 1"
case $out in *"engine/matron/x.c:1:"*) ;; *) err "path lint missed engine/matron/x.c: $out" ;; esac
case $out in *"overlay/lua/x.lua:1:"*) ;; *) err "path lint missed overlay/lua/x.lua: $out" ;; esac
# Exempt locations pass even though they contain the literal.
t="$tmp/paths-exempt"
for p in engine/platform/path_translate.cpp tests/path_translate/t.cpp tools/reference-norns/Dockerfile tests/lints/fixtures/x docs/DESIGN.md docs/decisions/0001-x.md tools/survey/README.md third_party/x/y.c; do
  mkdir -p "$t/$(dirname "$p")"; echo "$lit/dust" > "$t/$p"
done
out=$(bash "$root/scripts/lint-paths.sh" "$t" 2>&1) || err "exempt paths were flagged: $out"
bash "$root/scripts/lint-paths.sh" "$tmp/nonexistent" >/dev/null 2>&1; [ $? = 2 ] || err "lint-paths: missing dir should exit 2"
# Other markdown is scanned.
mkdir -p "$tmp/paths-md/docs"; echo "see $lit/dust" > "$tmp/paths-md/docs/other.md"
bash "$root/scripts/lint-paths.sh" "$tmp/paths-md" >/dev/null 2>&1; [ $? = 1 ] || err "docs/other.md should be scanned"
# The real repo must be clean.
unset LINT_PATHS_NOGIT
out=$(bash "$root/scripts/lint-paths.sh" 2>&1) || err "repo fails the path lint: $out"

[ $fail = 0 ] && echo "lints: PASS"
exit $fail
