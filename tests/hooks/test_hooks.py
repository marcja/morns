"""Fixture tests for .claude/hooks/ (run by tests/hooks/run.sh).

Builds a throwaway git repo (branch ticket/8-hooks) plus a clone on main,
substitutes @REPO@/@MAIN@ in each case of fixtures/cases.jsonl, pipes the
input to .claude/hooks/<hook>.sh and checks the exit code: allow = 0,
block = 2 (for pre-* hooks, stderr must name the rule). "goal": true creates
bench/.goal-active for that case; "platform": "darwin" runs the case only there
(case-insensitive path checks). Every rule in RULES needs a passing case for
each expectation it lists.

Stop cases (hook "stop") pass when stdout carries {"decision": "block"} for
block and nothing for allow (exit 0 either way); "want" must appear in the
reason. "marker" is written to out/tickets/8.json first (@HEAD@ and @TREE@
become the repo's HEAD sha and tree), "dirty" adds an untracked file, and
@PLAIN@ is a ticket-branch repo without a justfile, @MAIN@ is on main.
Hook "pre-handback" (PreToolUse on SubagentHandback) blocks with exit 2.
writer_cases() then drives `done_gate.py done|blocked` in a fresh repo with
stub `just` and `gh` on PATH: markers written by the real writer, then
invalidated by edits and commits.

fixtures/bin/ goes first on PATH, so the merge gate's `gh pr diff` calls hit the
stub there, never the network. Capture hooks always exit 0; their cases say
what they must write: "friction": N new files in docs/harness/friction/,
"tokens": the token total of a new out/harness/ledger-drafts.jsonl line (null:
none). Both files must then pass `harness_log.py --validate`. @FIX@ is the
fixtures directory.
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
RULES = {r: ("allow", "block") for r in [
    "third-party", "adr-accepted", "adr-supersede", "adr-new", "goal-edit", "goal-bash",
    "push-main", "push-force", "push-delete", "reset-hard", "clean-force", "branch-D",
    "discard-all", "unparsed", "post-edit", "merge-gate", "marker-edit", "marker-bash",
    "tests-only", "stop-done", "stop-blocked", "stop-claim", "marker-writer", "handback",
]}
RULES.update({"friction-capture": ("allow",), "token-capture": ("allow",), "stop-pass": ("allow",)})
FIX = os.path.join(HERE, "fixtures")
FRICTION = "docs/harness/friction"
DRAFTS = "out/harness/ledger-drafts.jsonl"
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
    FRICTION + "/.gitkeep": "",
    "justfile": "check:\n    true\n",
    ".gitignore": "/out/\n",
}
# Copied from this checkout so the capture hooks can validate their entries.
COPY = ["scripts/harness_log.py", "docs/harness/schemas/friction.schema.json",
        "docs/harness/schemas/ledger.schema.json"]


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
    for rel in COPY:
        os.makedirs(os.path.dirname(os.path.join(repo, rel)), exist_ok=True)
        shutil.copy(os.path.join(ROOT, rel), os.path.join(repo, rel))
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
    s = s.replace("@FIX@", FIX).replace("@FIXTURES@", FIX)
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


def lines(path):
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return [x for x in f.read().splitlines() if x.strip()]


def entries(directory):
    """Entry texts of a one-file-per-entry log, oldest name first."""
    if not os.path.isdir(directory):
        return []
    out = []
    for n in sorted(os.listdir(directory)):
        if n.endswith(".json"):
            with open(os.path.join(directory, n)) as f:
                out.append(f.read())
    return out


def valid(log, path):
    p = subprocess.run([sys.executable, "-B", os.path.join(ROOT, "scripts", "harness_log.py"), log,
                        "--validate", path], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       universal_newlines=True)
    return p.returncode == 0, p.stdout.strip()


def check_capture(c, repo, before_f, before_d):
    """'' if the capture case wrote what it should, else why not."""
    fr, dr = entries(os.path.join(repo, FRICTION)), lines(os.path.join(repo, DRAFTS))
    if "friction" in c:
        if len(fr) - before_f != c["friction"]:
            return "wrote %d friction entries, want %d" % (len(fr) - before_f, c["friction"])
        ok, out = valid("friction", os.path.join(repo, FRICTION))
        if not ok:
            return out
        if c["friction"] and json.loads(fr[-1]).get("kind") != "command-failed":
            return "kind is not command-failed: " + fr[-1]
    if "tokens" in c:
        want = 0 if c["tokens"] is None else 1
        if len(dr) - before_d != want:
            return "wrote %d ledger drafts, want %d" % (len(dr) - before_d, want)
        if want:
            e = json.loads(dr[-1])
            if e.get("tokens") != c["tokens"] or e.get("ticket") != 32:
                return "draft %s, want tokens %s for ticket 32" % (dr[-1], c["tokens"])
            ok, out = valid("ledger", os.path.join(repo, DRAFTS))
            if not ok:
                return out
    return ""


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

    def bang_body(line):
        return "### Done when\n\n```shell\n%s\n```\n" % line

    open(log, "w").close()
    if os.path.exists(marker):
        os.remove(marker)
    rc, out = writer("done", "5", STUB_BODY=bang_body("! true"))
    with open(log) as f:
        ran = f.read()
    yield ("marker-writer", "block", "just done 5 rejects a bare '! cmd' done-when line, no marker",
           rc == 1 and not os.path.exists(marker) and ran == "" and "! true" in out
           and "! cmd || exit 1" in out, out)
    rc, out = writer("done", "5", STUB_BODY=bang_body("! true || exit 1"))
    # Accepted = the guard lets it run (`! true` really fails, so the marker says FAIL);
    # `! false || exit 1` passes.
    yield ("marker-writer", "allow", "just done 5 accepts '! cmd || exit 1' (runs it)",
           rc == 1 and read_marker().get("check") == "FAIL" and "never fail" not in out, out)
    rc, out = writer("done", "5", STUB_BODY=bang_body("! false || exit 1"))
    yield ("marker-writer", "allow", "just done 5 passes a done-when '! false || exit 1'",
           rc == 0 and read_marker().get("check") == "PASS", out)
    os.remove(marker)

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

    # A session whose cwd is another worktree (e.g. the main checkout) claims a ticket whose
    # marker lives in that ticket's own worktree (f-20261218-11b1).
    t6 = os.path.join(tmp, "t6")
    git(["worktree", "add", "-q", "-b", "ticket/6-elsewhere", t6], w)
    side = os.path.join(tmp, "side")
    git(["worktree", "add", "-q", "-b", "side", side], w)
    t6, side = os.path.realpath(t6), os.path.realpath(side)
    e = dict(os.environ, PATH=stub + os.pathsep + os.environ.get("PATH", ""), STUB_LOG=log,
             STUB_CHECK="PASS", STUB_BODY=BODY)
    p6 = subprocess.run(["python3", "-I", "-B", os.path.join(HOOKS, "done_gate.py"), "done", "6"],
                        cwd=t6, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                        universal_newlines=True, timeout=60)
    rc, blocked, reason = run_stop(side, "Done.\nTICKET DONE #6")
    yield ("stop-done", "allow", "TICKET DONE #6 from another worktree finds the ticket's marker",
           p6.returncode == 0 and rc == 0 and not blocked, p6.stdout + reason)
    with open(os.path.join(t6, "a.txt"), "a") as f:
        f.write("dirty\n")
    rc, blocked, reason = run_stop(side, "Done.\nTICKET DONE #6")
    yield ("stop-done", "block", "TICKET DONE #6 from another worktree still checks the ticket's tree",
           rc == 0 and blocked and "dirty" in reason, reason)
    rc, blocked, reason = run_stop(side, "Done.\nTICKET DONE #7")
    yield ("stop-done", "block", "TICKET DONE #7 with no worktree or marker for it",
           rc == 0 and blocked and "out/tickets/7.json" in reason, reason)


def registration_errors():
    """Each hook script is registered for its event in .claude/settings.json."""
    with open(os.path.join(ROOT, ".claude", "settings.json")) as f:
        hooks = json.load(f)["hooks"]
    want = {"pre-edit.sh": "PreToolUse", "pre-bash.sh": "PreToolUse", "post-edit.sh": "PostToolUse",
            "post-failure.sh": "PostToolUseFailure", "subagent-stop.sh": "SubagentStop"}
    want_extra = [("stop.sh", "Stop"), ("stop.sh", "SubagentStop"), ("pre-handback.sh", "PreToolUse")]
    errs = []
    for script, event in sorted(want.items()) + want_extra:
        cmds = [h.get("command", "") for g in hooks.get(event, []) for h in g.get("hooks", [])]
        if not any(script in c for c in cmds):
            errs.append("FAIL %s is not registered for %s in .claude/settings.json" % (script, event))
    return errs


def main():
    with open(os.path.join(HERE, "fixtures", "cases.jsonl")) as f:
        cases = [json.loads(line) for line in f if line.strip()]
    tmp = tempfile.mkdtemp(prefix="hooks-test.")
    try:
        repo, mainrepo, plain = make_repos(tmp)
        marker = os.path.join(repo, "bench", ".goal-active")
        env = dict(os.environ, MORNS_HOOK_NO_BUILD="1",
                   PATH=os.path.join(FIX, "bin") + os.pathsep + os.environ.get("PATH", ""),
                   GH_STUB_LOG=os.path.join(tmp, "gh.log"))
        env.pop("MORNS_TICKET", None)
        errs = registration_errors()
        for e in errs:
            print(e)
        fails, covered = len(errs), set()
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
            before_f = len(entries(os.path.join(repo, FRICTION)))
            before_d = len(lines(os.path.join(repo, DRAFTS)))
            p = subprocess.run(
                ["/bin/bash", os.path.join(HOOKS, c["hook"] + ".sh")],
                input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                universal_newlines=True, cwd=repo, env=env, timeout=60,
            )
            want = 0 if c["expect"] == "allow" or c["hook"] == "stop" else 2
            ok = p.returncode == want
            why = check_capture(c, repo, before_f, before_d) if ok else ""
            if why:
                ok = False
            if c["hook"] == "stop":
                blocked, reason = stop_decision(p.stdout)
                ok = ok and blocked == (c["expect"] == "block") and c.get("want", "") in reason
                p.stderr += reason
            elif ok and want == 2 and c["hook"] != "post-edit":
                ok = "(%s)" % GUARD_RULE.get(c["rule"], c["rule"]) in p.stderr
            if ok and want == 2 and c["hook"] == "post-edit":
                ok = "tools/bad.py:2:" in p.stderr
            inp = c["input"].get("tool_input") or {}
            what = (inp.get("command") or inp.get("file_path") or inp.get("notebook_path")
                    or inp.get("message") or c["input"].get("last_assistant_message", "")
                    or c["input"].get("agent_transcript_path", "").replace("@FIX@/", ""))
            label = "%-13s %-5s %s%s" % (c["rule"], c["expect"], what.replace("\n", "\\n"),
                                          " (%s)" % c["note"] if c.get("note") else "")
            if ok:
                covered.add((c["rule"], c["expect"]))
                print("ok   " + label)
            else:
                fails += 1
                print("FAIL %s: exit %d, want %d; %sstderr: %s" % (
                    label, p.returncode, want, why + "; " if why else "", p.stderr.strip()))
        for rule, expect, label, ok, detail in writer_cases(tmp):
            cases.append(rule)
            label = "%-13s %-5s %s" % (rule, expect, label)
            if ok:
                covered.add((rule, expect))
                print("ok   " + label)
            else:
                fails += 1
                print("FAIL %s: %s" % (label, detail))
        for r, expects in RULES.items():
            for e in expects:
                if (r, e) not in covered:
                    fails += 1
                    print("FAIL rule %s has no passing %s case" % (r, e))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("hooks: %d cases, %d failed" % (len(cases), fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
