#!/usr/bin/env python3
"""Validate .claude/agents/*.md frontmatter (see tests/agents/run.sh).

Usage: check_agents.py FILE...            generic checks
       check_agents.py --readonly NAME FILE   plus read-only checks (NAME is a label)
       check_agents.py --repo             check the real definitions
"""
import glob
import os
import re
import sys

WRITE_TOOLS = {"Edit", "Write", "MultiEdit", "NotebookEdit"}
READONLY = {"upstream-oracle", "rt-auditor"}
EXPECTED = {"upstream-oracle", "rt-auditor", "compat-triager", "test-writer"}


def frontmatter(path):
    text = open(path, encoding="utf-8").read()
    m = re.match(r"---\n(.*?)\n---\n", text, re.S)
    if not m:
        return None, text
    fm = {}
    for line in m.group(1).splitlines():
        k, sep, v = line.partition(":")
        if sep and not line.startswith(" "):
            fm[k.strip()] = v.strip()
    return fm, text


def check(path, readonly=False):
    errs = []
    fm, text = frontmatter(path)
    if fm is None:
        return ["%s: no frontmatter" % path]
    for key in ("name", "description", "tools"):
        if not fm.get(key):
            errs.append("%s: missing %s" % (path, key))
    tools = {t.strip() for t in fm.get("tools", "").split(",") if t.strip()}
    if readonly:
        bad = sorted(t for t in tools if t in WRITE_TOOLS or t == "Bash" or t.startswith("Bash("))
        if bad:
            errs.append("%s: read-only agent has write-capable tools: %s" % (path, ", ".join(bad)))
    return errs


def check_tests_only_hook(path, text):
    """test-writer's frontmatter must register tests-only.sh as a PreToolUse hook for
    the edit tools and Bash, and the script must exist."""
    m = re.match(r"---\n(.*?)\n---\n", text, re.S)
    fm = m.group(1) if m else ""
    errs = []
    if "hooks:" not in fm or "PreToolUse:" not in fm or "tests-only.sh" not in fm:
        errs.append("%s: frontmatter must register .claude/hooks/tests-only.sh under hooks: PreToolUse:" % path)
    mm = re.search(r'matcher:\s*"([^"]*)"', fm)
    have = set(mm.group(1).split("|")) if mm else set()
    for t in sorted((WRITE_TOOLS | {"Bash"}) - have):
        errs.append("%s: tests-only hook matcher does not cover %s" % (path, t))
    if not os.path.exists(".claude/hooks/tests-only.sh"):
        errs.append("missing .claude/hooks/tests-only.sh")
    return errs


def main(argv):
    if argv and argv[0] == "--repo":
        files = sorted(glob.glob(".claude/agents/*.md"))
        errs = []
        names = {os.path.basename(f)[:-3] for f in files}
        for missing in sorted(EXPECTED - names):
            errs.append("missing .claude/agents/%s.md" % missing)
        for f in files:
            base = os.path.basename(f)[:-3]
            errs += check(f, readonly=base in READONLY)
            fm, text = frontmatter(f)
            if fm and fm.get("name") and fm["name"] != base:
                errs.append("%s: name %r != file name" % (f, fm["name"]))
            if base == "test-writer" and "TESTS RED" not in text:
                errs.append("%s: must mention the TESTS RED token" % f)
            if base == "test-writer":
                errs += check_tests_only_hook(f, text)
            if base in READONLY and "file:line" not in text:
                errs.append("%s: must require file:line references" % f)
        for e in errs:
            print("FAIL " + e)
        if not errs:
            print("ok   %d agent definitions valid" % len(files))
        return 1 if errs else 0
    if argv and argv[0] == "--tests-only-hook":
        errs = check_tests_only_hook(argv[1], open(argv[1], encoding="utf-8").read())
        for e in errs:
            print(e)
        return 1 if errs else 0
    readonly = False
    if argv and argv[0] == "--readonly":
        readonly, argv = True, argv[2:]
    errs = []
    for f in argv:
        errs += check(f, readonly)
    for e in errs:
        print(e)
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
