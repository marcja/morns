# morns task runner (HARNESS §5). Quiet by default: full logs go to out/logs/,
# the terminal shows failures (first error with file:line + 5 lines) and one
# summary line.
set quiet := true
set shell := ["bash", "-uc"]

build_dir := "build"
qr := "bash scripts/quiet-run.sh"

# List recipes.
default:
    just --list

# Configure (once) and build incrementally; optional target name.
build target="":
    if [ ! -f {{build_dir}}/build.ninja ]; then \
      {{qr}} configure -- cmake -S . -B {{build_dir}} -G Ninja -DCMAKE_BUILD_TYPE=Debug || { echo "BUILD: FAIL (configure) log: out/logs/configure.log"; exit 1; }; \
    fi
    {{qr}} --summary BUILD build -- cmake --build {{build_dir}} {{ if target != "" { "--target " + target } else { "" } }}

# Run tests/<name>/ (ctest label <name> for C++, tests/<name>/run.sh otherwise);
# with no name, every test except fixtures (names starting with "_").
test name="":
    #!/usr/bin/env bash
    set -u
    qr="{{qr}}"
    name="{{name}}"
    if [ -n "$name" ] && [ ! -d "tests/$name" ]; then
      echo "TEST: FAIL no such test directory: tests/$name"; exit 1
    fi
    if [ -n "$name" ] && [ -f "tests/$name/run.sh" ]; then
      exec $qr --summary TEST "test-$name" -- bash "tests/$name/run.sh"
    fi
    if ! out=$(just build 2>&1); then
      printf '%s\n' "$out" | /usr/bin/grep -v '^error: [Rr]ecipe'; echo "TEST: FAIL (build did not pass)"; exit 1
    fi
    if [ -n "$name" ]; then
      exec $qr --summary "TEST $name" "test-$name" -- ctest --test-dir {{build_dir}} -L "^$name\$" --output-on-failure --no-tests=error
    fi
    rc=0
    $qr ctest -- ctest --test-dir {{build_dir}} -LE '^_' --output-on-failure --no-tests=ignore || rc=1
    for t in tests/*/run.sh; do
      [ -f "$t" ] || continue
      d=$(basename "$(dirname "$t")")
      case $d in _*) continue ;; esac
      $qr "test-$d" -- bash "$t" || rc=1
    done
    if [ $rc -eq 0 ]; then echo "TEST: PASS"; else echo "TEST: FAIL log: out/logs/"; fi
    exit $rc

# Format, lint, build and all fast tests; ends with CHECK: PASS|FAIL.
check:
    bash scripts/check.sh

# Regenerate docs/generated/ (HARNESS §3); `--check` fails on drift (run by `just check`).
gen *args:
    python3 -B tools/gen/gen.py {{args}}

# Format our C/C++/Lua in place.
fmt:
    bash scripts/fmt.sh

# Run the compat harness (DESIGN §9.3): each catalog repo headless in its own scratch root,
# writing out/compat/compat-report.json; exit 1 unless every repo has a row and pass_rate >= N.
# e.g. just compat --set no-engine --min-pass 50 [--report <path>] [--repos a__b,c__d] [--jobs 4]
[positional-arguments]
compat *args:
    python3 -I -B tools/compat-harness/compat.py "$@"

# Rerun one test verbosely to out/logs/why-<test>.log and print the 40 most relevant lines.
why test:
    #!/usr/bin/env bash
    set -u
    t="{{test}}"
    log=out/logs/why-$t.log
    mkdir -p out/logs
    if [ -f "tests/$t/run.sh" ]; then
      bash -x "tests/$t/run.sh" > "$log" 2>&1
    else
      if ! out=$(just build 2>&1); then printf '%s\n' "$out" | /usr/bin/grep -v '^error: [Rr]ecipe'; exit 1; fi
      if [ -d "tests/$t" ]; then sel="-L ^$t\$"; else sel="-R $t"; fi
      # shellcheck disable=SC2086
      ctest --test-dir {{build_dir}} $sel -V --output-on-failure > "$log" 2>&1
    fi
    rc=$?
    bash scripts/quiet-run.sh --relevant 40 "$log"
    echo "WHY $t: exit $rc, full log: $log"

# Append a friction entry (HARNESS §8.1), or check the log with --validate [DIR|FILE], or print it with --export.
# e.g. just friction --kind env --what "..." --cost 5m --cause "..." --fix "..." [--ticket N] [--dry-run]
[positional-arguments]
[no-cd]
friction *args:
    python3 "{{justfile_directory()}}/scripts/harness_log.py" friction "$@"

# Append a ticket ledger entry (HARNESS §1), or check the log with --validate [DIR|FILE], or print it with --export.
# e.g. just ledger --ticket 4 --pr 34 --outcome merged --tokens 212000 --rework 1 --friction f-20261213-0001
[positional-arguments]
[no-cd]
ledger *args:
    python3 "{{justfile_directory()}}/scripts/harness_log.py" ledger "$@"

# On a clean, committed tree, runs the ticket's done-when (read with gh) and
# `just check`, then writes out/tickets/<n>.json bound to HEAD and the tree.
# Record ticket <n> as done for the Stop gate (ADR 0026); exit 1 unless PASS.
[positional-arguments]
done ticket:
    python3 -I -B .claude/hooks/done_gate.py done "$1"

# e.g. just blocked 33 "waiting on decision #31"
# Record ticket <n> as blocked for the Stop gate (ADR 0026), on a clean tree.
[positional-arguments]
blocked ticket reason:
    python3 -I -B .claude/hooks/done_gate.py blocked "$1" "$2"

# Build dependency sets (lua, liblo, libsndfile: `base`) into the shared cache
# ~/.cache/morns/deps/<key>; one line per set, logs in out/logs/deps-<dep>.log.
# Slow on a miss: run it in the background. `--check` never builds; `--prefix`
# prints the cache dir. See scripts/deps/common.sh.
deps *args:
    bash scripts/deps/deps.sh {{args}}

# Initialize submodules in this worktree, borrowing objects from the main checkout.
worktree-init *args:
    bash scripts/worktree-init.sh {{args}}

# Remove a linked worktree (never `git submodule deinit`: it clears the shared config).
worktree-remove *args:
    bash scripts/worktree-remove.sh {{args}}

# Run `just check` in a linux/amd64 container (portable subset).
check-portable:
    bash scripts/check-portable.sh

# Remove the build tree (keeps ccache and the shared source cache).
clean:
    rm -rf {{build_dir}}

# Performance benchmark (DESIGN 9.5): `just bench [suite] [--target spec] [--runs N]`;
# ends with BENCH RESULT: PASS|FAIL and exits non-zero on FAIL. `just bench --machine-id` prints the id.
bench *args:
    python3 -B bench/bench.py {{args}}
