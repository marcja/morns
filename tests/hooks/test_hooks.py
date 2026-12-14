"""Fixture tests for .claude/hooks/ (run by tests/hooks/run.sh).

Builds a throwaway git repo (branch ticket/8-hooks) plus a clone on main,
substitutes @REPO@/@MAIN@ in each case of fixtures/cases.jsonl, pipes the
input to .claude/hooks/<hook>.sh and checks the exit code: allow = 0,
block = 2 (for pre-* hooks, stderr must name the rule). "goal": true creates
bench/.goal-active for that case; "platform": "darwin" runs the case only there
(case-insensitive path checks). Every rule in RULES needs a passing case for
each expectation it lists.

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
    "discard-all", "unparsed", "post-edit", "merge-gate", "tests-only",
]}
RULES.update({"friction-capture": ("allow",), "token-capture": ("allow",)})
FIX = os.path.join(HERE, "fixtures")
FRICTION = "docs/harness/friction"
DRAFTS = "out/harness/ledger-drafts.jsonl"
GUARD_RULE = {"goal-edit": "goal", "goal-bash": "goal", "adr-supersede": "adr-accepted"}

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
    return os.path.realpath(repo), os.path.realpath(main)


def subst(obj, repo, main):
    s = json.dumps(obj).replace("@REPO@", repo).replace("@MAIN@", main).replace("@FIX@", FIX)
    return s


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


def registration_errors():
    """Each hook script is registered for its event in .claude/settings.json."""
    with open(os.path.join(ROOT, ".claude", "settings.json")) as f:
        hooks = json.load(f)["hooks"]
    want = {"pre-edit.sh": "PreToolUse", "pre-bash.sh": "PreToolUse", "post-edit.sh": "PostToolUse",
            "post-failure.sh": "PostToolUseFailure", "subagent-stop.sh": "SubagentStop"}
    errs = []
    for script, event in sorted(want.items()):
        cmds = [h.get("command", "") for g in hooks.get(event, []) for h in g.get("hooks", [])]
        if not any(script in c for c in cmds):
            errs.append("FAIL %s is not registered for %s in .claude/settings.json" % (script, event))
    return errs


def main():
    with open(os.path.join(HERE, "fixtures", "cases.jsonl")) as f:
        cases = [json.loads(line) for line in f if line.strip()]
    tmp = tempfile.mkdtemp(prefix="hooks-test.")
    try:
        repo, mainrepo = make_repos(tmp)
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
            data = subst(c["input"], repo, mainrepo)
            before_f = len(entries(os.path.join(repo, FRICTION)))
            before_d = len(lines(os.path.join(repo, DRAFTS)))
            p = subprocess.run(
                ["/bin/bash", os.path.join(HOOKS, c["hook"] + ".sh")],
                input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                universal_newlines=True, cwd=repo, env=env, timeout=60,
            )
            want = 0 if c["expect"] == "allow" else 2
            ok = p.returncode == want
            why = check_capture(c, repo, before_f, before_d) if ok else ""
            if why:
                ok = False
            if ok and want == 2 and c["hook"] != "post-edit":
                ok = "(%s)" % GUARD_RULE.get(c["rule"], c["rule"]) in p.stderr
            if ok and want == 2 and c["hook"] == "post-edit":
                ok = "tools/bad.py:2:" in p.stderr
            inp = c["input"].get("tool_input") or {}
            what = (inp.get("command") or inp.get("file_path") or inp.get("notebook_path")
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
