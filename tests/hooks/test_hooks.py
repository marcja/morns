"""Fixture tests for .claude/hooks/ (run by tests/hooks/run.sh).

Builds a throwaway git repo (branch ticket/8-hooks) plus a clone on main,
substitutes @REPO@/@MAIN@ in each case of fixtures/cases.jsonl, pipes the
input to .claude/hooks/<hook>.sh and checks the exit code: allow = 0,
block = 2 (for pre-* hooks, stderr must name the rule). "goal": true creates
bench/.goal-active for that case; "platform": "darwin" runs the case only there
(case-insensitive path checks). Every rule in RULES needs at least one
passing allow case and one passing block case (ALLOW_ONLY rules: allow only).

Stop cases (hook "stop") pass when stdout carries {"decision": "block"} for
block and nothing for allow (exit 0 either way); "want" must appear in the
reason. "marker" is written to out/tickets/8.json first (@HEAD@ and @TREE@
become the repo's HEAD sha and tree), "dirty" adds an untracked file, and
@PLAIN@ is a ticket-branch repo without a justfile, @MAIN@ is on main.
Hook "pre-handback" (PreToolUse on SubagentHandback) blocks with exit 2. writer_cases() then drives
`done_gate.py done|blocked` in a fresh repo with stub `just` and `gh` on PATH:
markers written by the real writer, then invalidated by edits and commits.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
HOOKS = os.path.join(ROOT, ".claude", "hooks")
RULES = [
    "third-party", "adr-accepted", "adr-supersede", "adr-new", "goal-edit", "goal-bash",
    "push-main", "push-force", "push-delete", "reset-hard", "clean-force", "branch-D",
    "discard-all", "unparsed", "post-edit", "marker-edit", "marker-bash",
    "stop-done", "stop-blocked", "stop-pass", "stop-claim", "marker-writer", "handback",
]
ALLOW_ONLY = {"stop-pass"}
GUARD_RULE = {"goal-edit": "goal", "goal-bash": "goal", "adr-supersede": "adr-accepted",
              "marker-edit": "ticket-marker", "marker-bash": "ticket-marker",
              "handback": "done-gate"}
GIT_ID = ["-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "commit.gpgsign=false"]

FILES = {
    "docs/decisions/0001-old.md": "# 0001. Old\n\n- Status: Accepted (decided by Marc in issue #1)\n"
    "- Date: 2026-12-13\n\n## Decision\n\nKeep it.\n",
    "docs/decisions/0002-draft.md": "# 0002. Draft\n\n- Status: Proposed\n\n## Decision\n\nMaybe.\n",
    "docs/decisions/0003-gone.md": "# 0003. Gone\n\n- Status: Superseded by 0001\n",
    "docs/decisions/README.md": "# Index\n",
    "third_party/bad.py": "def (:\n",
    "tools/ok.py": "x = 1\n",
    "tools/bad.py": "x = 1\ndef broken(:\n    pass\n",
    "docs/notes.md": "notes\n",
    "docs/decisions/0006-bold.md": "# 0006. Bold\n\n- **Status:** accepted\n\nKeep.\n",
    "bench/targets/cpu.json": "{}\n",
    "tests/golden/a.wav.json": "a\n",
    "justfile": "check:\n    true\n",
    ".gitignore": "/out/\n",
}


def git(args, cwd):
    subprocess.run(["git"] + args, cwd=cwd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def make_repos(tmp):
    repo = os.path.join(tmp, "repo")
    os.makedirs(repo)
    for rel, text in FILES.items():
        p = os.path.join(repo, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
    env = ["-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "commit.gpgsign=false"]
    git(["init", "-q", "-b", "main"], repo)
    git(["add", "-A"], repo)
    git(env + ["commit", "-q", "-m", "init"], repo)
    main = os.path.join(tmp, "main")
    git(["clone", "-q", repo, main], tmp)
    git(["checkout", "-q", "-b", "ticket/8-hooks"], repo)
    plain = os.path.join(tmp, "plain")
    os.makedirs(plain)
    with open(os.path.join(plain, "a.txt"), "w") as f:
        f.write("a\n")
    git(["init", "-q", "-b", "ticket/9-plain"], plain)
    git(["add", "-A"], plain)
    git(GIT_ID + ["commit", "-q", "-m", "init"], plain)
    return os.path.realpath(repo), os.path.realpath(main), os.path.realpath(plain)


def git_out(args, cwd):
    return subprocess.run(["git"] + args, cwd=cwd, stdout=subprocess.PIPE,
                          universal_newlines=True, check=True).stdout.strip()


def subst(obj, repo, main, plain=""):
    s = json.dumps(obj).replace("@REPO@", repo).replace("@MAIN@", main).replace("@PLAIN@", plain)
    s = s.replace("@FIXTURES@", os.path.join(HERE, "fixtures"))
    if "@HEAD@" in s or "@TREE@" in s:
        s = s.replace("@HEAD@", git_out(["rev-parse", "HEAD"], repo))
        s = s.replace("@TREE@", git_out(["rev-parse", "HEAD^{tree}"], repo))
    return s


def stop_decision(stdout):
    """(blocked, reason) from a Stop hook's stdout."""
    out = stdout.strip()
    if not out:
        return False, ""
    try:
        d = json.loads(out)
    except ValueError:
        return False, "unparsable stdout: " + out
    return d.get("decision") == "block", d.get("reason", "")


def run_stop(repo, message, event="Stop", active=False, extra=None):
    data = {"hook_event_name": event, "cwd": repo, "stop_hook_active": active,
            "last_assistant_message": message}
    data.update(extra or {})
    p = subprocess.run(["/bin/bash", os.path.join(HOOKS, "stop.sh")], input=json.dumps(data),
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True,
                       cwd=repo, timeout=60)
    blocked, reason = stop_decision(p.stdout)
    return p.returncode, blocked, reason or p.stderr.strip()


STUB_JUST = """#!/bin/bash
echo "stub just $*" >> "$STUB_LOG"
case "$1" in
  check) echo "CHECK: $STUB_CHECK"; [ "$STUB_CHECK" = PASS ] ;;
  *) [ -z "${STUB_FAIL_ARG:-}" ] || [ "$*" != "$STUB_FAIL_ARG" ] ;;
esac
"""
STUB_GH = """#!/bin/bash
[ -z "${STUB_GH_FAIL:-}" ] || { echo "gh: offline" >&2; exit 1; }
printf '%s\n' "$STUB_BODY"
"""
BODY = "### Goal\n\nx\n\n### Done when\n\n```shell\njust test hooks   # the hook tests\n" \
       "                  # (continued comment)\njust check\n```\n\n### Out of scope\n\ny\n"


def writer_cases(tmp):
    """Markers from the real writers, then invalidated. Yields (rule, expect, label, ok, detail)."""
    w = os.path.join(tmp, "writer")
    os.makedirs(w)
    for rel, text in (("justfile", "check:\n    true\n"), (".gitignore", "/out/\n"), ("a.txt", "a\n")):
        with open(os.path.join(w, rel), "w") as f:
            f.write(text)
    git(["init", "-q", "-b", "ticket/5-writer"], w)
    git(["add", "-A"], w)
    git(GIT_ID + ["commit", "-q", "-m", "init"], w)
    w = os.path.realpath(w)
    stub = os.path.join(tmp, "stub-bin")
    os.makedirs(stub)
    for name, text in (("just", STUB_JUST), ("gh", STUB_GH)):
        with open(os.path.join(stub, name), "w") as f:
            f.write(text)
        os.chmod(os.path.join(stub, name), 0o755)
    log = os.path.join(tmp, "stub.log")
    marker = os.path.join(w, "out", "tickets", "5.json")

    def writer(*args, **env):
        e = dict(os.environ, PATH=stub + os.pathsep + os.environ.get("PATH", ""), STUB_LOG=log,
                 STUB_CHECK="PASS", STUB_BODY=BODY)
        e.update(env)
        p = subprocess.run(["python3", "-I", "-B", os.path.join(HOOKS, "done_gate.py")] + list(args),
                           cwd=w, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, timeout=60)
        return p.returncode, p.stdout.strip()

    def read_marker():
        try:
            with open(marker) as f:
                return json.load(f)
        except (OSError, ValueError):
            return {}

    def stop(msg, want_block, want=""):
        rc, blocked, reason = run_stop(w, msg)
        return rc == 0 and blocked == want_block and want in reason, reason

    rc, out = writer("blocked", "5", "waiting on #31")
    m = read_marker()
    yield ("marker-writer", "allow", "just blocked 5 writes the marker",
           rc == 0 and m.get("status") == "blocked" and m.get("reason") == "waiting on #31"
           and m.get("sha") == git_out(["rev-parse", "HEAD"], w), out)
    ok, why = stop("Filed it.\nTICKET BLOCKED", False)
    yield ("stop-blocked", "allow", "TICKET BLOCKED with the just blocked marker", ok, why)
    ok, why = stop("All green.\nTICKET DONE", True, "status 'blocked'")
    yield ("stop-done", "block", "TICKET DONE with a blocked marker", ok, why)

    rc, out = writer("done", "5", STUB_CHECK="FAIL")
    m = read_marker()
    yield ("marker-writer", "block", "just done 5 with a failing check writes check FAIL, exit 1",
           rc == 1 and m.get("status") == "done" and m.get("check") == "FAIL", out)
    ok, why = stop("TICKET DONE", True, "recorded check 'FAIL'")
    yield ("stop-done", "block", "TICKET DONE after just done failed", ok, why)

    rc, out = writer("done", "5", STUB_FAIL_ARG="test hooks")
    m = read_marker()
    yield ("marker-writer", "block", "just done 5 with a failing done-when writes check FAIL",
           rc == 1 and m.get("check") == "FAIL", out)

    open(log, "w").close()
    rc, out = writer("done", "5")
    m = read_marker()
    with open(log) as f:
        calls = f.read().splitlines()
    yield ("marker-writer", "allow", "just done 5 runs the done-when, then just check, once",
           rc == 0 and m.get("check") == "PASS" and calls == ["stub just test hooks", "stub just check"]
           and m.get("tree") == git_out(["rev-parse", "HEAD^{tree}"], w), out + " calls=%r" % calls)
    ok, why = stop("Everything passes.\nTICKET DONE", False)
    yield ("stop-done", "allow", "TICKET DONE with a fresh just done marker", ok, why)
    ok, why = stop("TICKET BLOCKED", True, "status 'done'")
    yield ("stop-blocked", "block", "TICKET BLOCKED with a done marker", ok, why)

    before = read_marker()
    rc, out = writer("done", "5", STUB_GH_FAIL="1")
    yield ("marker-writer", "block", "just done 5 without gh writes nothing",
           rc == 1 and read_marker() == before and "gh" in out, out)

    with open(os.path.join(w, "a.txt"), "a") as f:
        f.write("edit\n")
    ok, why = stop("TICKET DONE", True, "dirty")
    yield ("stop-done", "block", "TICKET DONE after an uncommitted edit", ok, why)
    rc, out = writer("done", "5")
    yield ("marker-writer", "block", "just done 5 refuses a dirty tree",
           rc == 1 and read_marker() == before and "uncommitted" in out, out)
    rc, out = writer("blocked", "5", "x")
    yield ("marker-writer", "block", "just blocked 5 refuses a dirty tree",
           rc == 1 and read_marker() == before, out)

    git(["add", "-A"], w)
    git(GIT_ID + ["commit", "-q", "-m", "edit"], w)
    ok, why = stop("TICKET DONE", True, "stale")
    yield ("stop-done", "block", "TICKET DONE after a commit (stale sha)", ok, why)
    ok, why = stop("TICKET BLOCKED", True, "")
    yield ("stop-blocked", "block", "TICKET BLOCKED after a commit (stale sha)", ok, why)

    rc, out = writer("done", "5")
    with open(os.path.join(w, "new.txt"), "w") as f:
        f.write("x\n")
    ok, why = stop("TICKET DONE", True, "dirty")
    yield ("stop-done", "block", "TICKET DONE with a new untracked file", ok, why)
    os.remove(os.path.join(w, "new.txt"))
    ok, why = stop("TICKET DONE", False)
    yield ("stop-done", "allow", "TICKET DONE again once the tree is clean", ok, why)
    rc, out = writer("blocked", "5", "")
    yield ("marker-writer", "block", "just blocked 5 with an empty reason", rc == 1, out)


def main():
    with open(os.path.join(HERE, "fixtures", "cases.jsonl")) as f:
        cases = [json.loads(line) for line in f if line.strip()]
    tmp = tempfile.mkdtemp(prefix="hooks-test.")
    try:
        repo, mainrepo, plain = make_repos(tmp)
        marker = os.path.join(repo, "bench", ".goal-active")
        env = dict(os.environ, MORNS_HOOK_NO_BUILD="1")
        fails, covered = 0, set()
        for n, c in enumerate(cases, 1):
            if c.get("platform") and not sys.platform.startswith(c["platform"]):
                print("skip %s %s (needs %s)" % (c["rule"], c["expect"], c["platform"]))
                continue
            if c.get("goal"):
                open(marker, "w").close()
            elif os.path.exists(marker):
                os.remove(marker)
            tickets = os.path.join(repo, "out", "tickets")
            shutil.rmtree(tickets, ignore_errors=True)
            dirty = os.path.join(repo, "dirty.txt")
            if c.get("dirty"):
                open(dirty, "w").close()
            elif os.path.exists(dirty):
                os.remove(dirty)
            if c.get("marker") is not None:
                os.makedirs(tickets)
                with open(os.path.join(tickets, "8.json"), "w") as f:
                    f.write(subst(c["marker"], repo, mainrepo, plain))
            data = subst(c["input"], repo, mainrepo, plain)
            p = subprocess.run(
                ["/bin/bash", os.path.join(HOOKS, c["hook"] + ".sh")],
                input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                universal_newlines=True, cwd=repo, env=env, timeout=60,
            )
            want = 0 if c["expect"] == "allow" or c["hook"] == "stop" else 2
            ok = p.returncode == want
            if c["hook"] == "stop":
                blocked, reason = stop_decision(p.stdout)
                ok = ok and blocked == (c["expect"] == "block") and c.get("want", "") in reason
                p.stderr += reason
            elif ok and want == 2 and c["hook"] != "post-edit":
                ok = "(%s)" % GUARD_RULE.get(c["rule"], c["rule"]) in p.stderr
            if ok and want == 2 and c["hook"] == "post-edit":
                ok = "tools/bad.py:2:" in p.stderr
            inp = c["input"].get("tool_input") or {}
            what = (inp.get("command") or inp.get("file_path") or inp.get("notebook_path") or inp.get("message")
                    or c["input"].get("last_assistant_message", ""))
            label = "%-13s %-5s %s%s" % (c["rule"], c["expect"], what.replace("\n", "\\n"),
                                          " (%s)" % c["note"] if c.get("note") else "")
            if ok:
                covered.add((c["rule"], c["expect"]))
                print("ok   " + label)
            else:
                fails += 1
                print("FAIL %s: exit %d, want %d; stderr: %s" % (label, p.returncode, want, p.stderr.strip()))
        for rule, expect, label, ok, detail in writer_cases(tmp):
            cases.append(rule)
            label = "%-13s %-5s %s" % (rule, expect, label)
            if ok:
                covered.add((rule, expect))
                print("ok   " + label)
            else:
                fails += 1
                print("FAIL %s: %s" % (label, detail))
        for r in RULES:
            for e in ("allow",) if r in ALLOW_ONLY else ("allow", "block"):
                if (r, e) not in covered:
                    fails += 1
                    print("FAIL rule %s has no passing %s case" % (r, e))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("hooks: %d cases, %d failed" % (len(cases), fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
