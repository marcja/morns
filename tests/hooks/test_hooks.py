"""Fixture tests for .claude/hooks/ (run by tests/hooks/run.sh).

Builds a throwaway git repo (branch ticket/8-hooks) plus a clone on main,
substitutes @REPO@/@MAIN@ in each case of fixtures/cases.jsonl, pipes the
input to .claude/hooks/<hook>.sh and checks the exit code: allow = 0,
block = 2 (for pre-* hooks, stderr must name the rule). "goal": true creates
bench/.goal-active for that case; "platform": "darwin" runs the case only there
(case-insensitive path checks). Every rule in RULES needs at least one
passing allow case and one passing block case.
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
    "discard-all", "unparsed", "post-edit",
]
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
    return os.path.realpath(repo), os.path.realpath(main)


def subst(obj, repo, main):
    s = json.dumps(obj).replace("@REPO@", repo).replace("@MAIN@", main)
    return s


def main():
    with open(os.path.join(HERE, "fixtures", "cases.jsonl")) as f:
        cases = [json.loads(line) for line in f if line.strip()]
    tmp = tempfile.mkdtemp(prefix="hooks-test.")
    try:
        repo, mainrepo = make_repos(tmp)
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
            data = subst(c["input"], repo, mainrepo)
            p = subprocess.run(
                ["/bin/bash", os.path.join(HOOKS, c["hook"] + ".sh")],
                input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                universal_newlines=True, cwd=repo, env=env, timeout=60,
            )
            want = 0 if c["expect"] == "allow" else 2
            ok = p.returncode == want
            if ok and want == 2 and c["hook"] != "post-edit":
                ok = "(%s)" % GUARD_RULE.get(c["rule"], c["rule"]) in p.stderr
            if ok and want == 2 and c["hook"] == "post-edit":
                ok = "tools/bad.py:2:" in p.stderr
            inp = c["input"]["tool_input"]
            what = inp.get("command") or inp.get("file_path") or inp.get("notebook_path")
            label = "%-13s %-5s %s%s" % (c["rule"], c["expect"], what.replace("\n", "\\n"),
                                          " (%s)" % c["note"] if c.get("note") else "")
            if ok:
                covered.add((c["rule"], c["expect"]))
                print("ok   " + label)
            else:
                fails += 1
                print("FAIL %s: exit %d, want %d; stderr: %s" % (label, p.returncode, want, p.stderr.strip()))
        for r in RULES:
            for e in ("allow", "block"):
                if (r, e) not in covered:
                    fails += 1
                    print("FAIL rule %s has no passing %s case" % (r, e))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("hooks: %d cases, %d failed" % (len(cases), fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
