"""`just gen [--check]`: write or verify docs/generated/ (HARNESS §3).

  just gen           regenerate every file in docs/generated/
  just gen --check   exit 1 if a generated file is missing, stale, untracked by
                     git, or if docs/generated/ holds a file no generator makes

Generators are deterministic (no timestamps; submodule pins come from the
superproject's gitlinks), so regenerating unchanged inputs is a no-op.
stdlib only; macOS /usr/bin/python3 (3.9).
"""

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import norns_api_coverage  # noqa: E402
import upstream_map  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "docs", "generated")


def gitlink(root, sub):
    """The SHA the superproject pins third_party/<sub> at (index gitlink)."""
    try:
        out = subprocess.run(["git", "-C", root, "ls-files", "-s", "third_party/" + sub],
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             universal_newlines=True, check=False).stdout.split()
    except OSError:
        out = []
    return out[1] if len(out) >= 2 and out[0] == "160000" else "unknown"


def generators(root=ROOT):
    pins = {s: gitlink(root, s) for s in ("norns", "supercollider")}
    return {
        norns_api_coverage.OUTPUT: lambda: norns_api_coverage.render(root, pins["norns"]),
        upstream_map.OUTPUT: lambda: upstream_map.render(root, pins),
    }


def write(gens, out, verbose=True):
    os.makedirs(out, exist_ok=True)
    for name in sorted(gens):
        text = gens[name]()
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        if verbose:
            print("GEN: wrote %s (%d lines)" % (_rel(os.path.join(out, name)), text.count("\n")))


def _git_tracked(path):
    r = subprocess.run(["git", "-C", ROOT, "ls-files", "--error-unmatch", "--", path],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    return r.returncode == 0


def _rel(path):
    rel = os.path.relpath(path, ROOT)
    return path if rel.startswith("..") else rel


def check(gens, out, tracked=_git_tracked):
    """Problems (strings) with the generated files in out; empty means clean."""
    problems = []
    for name in sorted(gens):
        path = os.path.join(out, name)
        if not os.path.isfile(path):
            problems.append("missing: %s" % _rel(path))
            continue
        with open(path, encoding="utf-8", newline="") as f:
            if f.read() != gens[name]():
                problems.append("stale: %s" % _rel(path))
                continue
        if not tracked(path):
            problems.append("untracked: %s (git add it)" % _rel(path))
    if os.path.isdir(out):
        for f in sorted(os.listdir(out)):
            if f not in gens:
                problems.append("not produced by any generator: %s" % _rel(os.path.join(out, f)))
    return problems


def main(argv):
    if argv not in ([], ["--check"]):
        print("usage: just gen [--check]", file=sys.stderr)
        return 2
    gens = generators()
    if not argv:
        write(gens, OUT)
        return 0
    problems = check(gens, OUT)
    for p in problems:
        print("GEN: " + p)
    if problems:
        print("GEN: FAIL (%d problems; run `just gen`, then commit docs/generated/)" % len(problems))
        return 1
    print("GEN: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
