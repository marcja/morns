#!/usr/bin/env python3
"""Done gate for morns: ticket markers and the Stop/SubagentStop check (ADR 0026,
HARNESS §6).

Usage
  done_gate.py done <n>              `just done <n>`: run the ticket's done-when
                                     command and `just check`, then write the marker
  done_gate.py blocked <n> <reason>  `just blocked <n> "<reason>"`: write the marker
  done_gate.py stop                  Stop/SubagentStop hook (hook input JSON on stdin)

The marker is out/tickets/<n>.json in the worktree:
  {"ticket", "status": "done"|"blocked", "sha", "tree", "check": "PASS"|"FAIL"|null,
   "done_when", "reason", "branch", "time"}
`sha` is HEAD; `tree` is the hash of the whole working tree (tracked and untracked,
not ignored), computed with a throwaway index, so any later edit or commit makes the
marker stale. Both writers refuse a dirty tree: commit first.

The hook only verifies, in milliseconds. It allows the stop at once when
stop_hook_active is set, when the worktree has no justfile, when the branch is not
ticket/<n>-..., when the last message says TESTS RED (test-writer handoff), or when
it claims neither TICKET DONE nor TICKET BLOCKED. Otherwise it blocks (JSON
decision "block" on stdout, exit 0) unless out/tickets/<n>.json has the claimed
status, its sha and tree match HEAD and a clean tree, and, for done, check is PASS.
For SubagentStop the message also includes the subagent's last SubagentHandback
report, read from agent_transcript_path (best effort). Any internal error in the
hook fails open: CI's check job is the backstop. Python 3.9 stdlib only.
"""
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True  # a __pycache__ here would dirty the tree
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from guard import git_out, repo_root  # noqa: E402

MARKER_DIR = os.path.join("out", "tickets")
TICKET_BRANCH = re.compile(r"^ticket/(\d+)-")
TRANSCRIPT_TAIL = 4 << 20


# ---------------------------------------------------------------- tree state


def worktree_tree(root):
    """Tree hash of the working tree as `git add -A` would stage it, without
    touching the real index. Empty string on failure."""
    index = git_out(["rev-parse", "--path-format=absolute", "--git-path", "index"], root)
    tmp = tempfile.mkdtemp(prefix="done-gate.")
    try:
        tmp_index = os.path.join(tmp, "index")
        if index and os.path.exists(index):
            shutil.copyfile(index, tmp_index)
        env = dict(os.environ, GIT_INDEX_FILE=tmp_index)
        for args in (["add", "-A"], ["write-tree"]):
            p = subprocess.run(["git"] + args, cwd=root, env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL, universal_newlines=True, timeout=60)
            if p.returncode != 0:
                return ""
        return p.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def state(root):
    """(head sha, head tree, working tree hash, branch)."""
    return (
        git_out(["rev-parse", "-q", "--verify", "HEAD^{commit}"], root),
        git_out(["rev-parse", "-q", "--verify", "HEAD^{tree}"], root),
        worktree_tree(root),
        git_out(["symbolic-ref", "--short", "-q", "HEAD"], root),
    )


def marker_path(root, n):
    return os.path.join(root, MARKER_DIR, "%d.json" % n)


# ---------------------------------------------------------------- writers


def fail(msg):
    sys.stderr.write("%s\n" % msg)
    return 1


def ticket_arg(s):
    if not re.match(r"^#?[1-9][0-9]*$", s or ""):
        raise ValueError("ticket must be an issue number, got %r" % s)
    return int(s.lstrip("#"))


def clean_state(root, verb):
    sha, head_tree, tree, branch = state(root)
    if not sha or not tree:
        return None, "%s: can't read the git state of %s" % (verb, root)
    if tree != head_tree:
        return None, ("%s: the working tree has uncommitted changes (or untracked files). "
                      "Commit them first: the marker records HEAD and a clean tree." % verb)
    return (sha, tree, branch), None


def write_marker(root, n, status, st, check, done_when, reason):
    sha, tree, branch = st
    m = TICKET_BRANCH.match(branch or "")
    if m and int(m.group(1)) != n:
        sys.stderr.write("warning: branch %s is not ticket %d; the Stop hook checks out/tickets/%s.json\n"
                         % (branch, n, m.group(1)))
    data = {
        "ticket": n,
        "status": status,
        "sha": sha,
        "tree": tree,
        "check": check,
        "done_when": done_when,
        "reason": reason,
        "branch": branch,
        "time": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    }
    path = marker_path(root, n)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2, sort_keys=True)
        f.write("\n")
    os.replace(tmp, path)
    return path


def done_when_of(body):
    """The first fenced block under a '### Done when' heading, minus `just check`
    lines (`just done` runs `just check` itself)."""
    m = re.search(r"^#+\s*Done when\s*$(.*?)^```[^\n]*\n(.*?)^```", body or "", re.M | re.S | re.I)
    if not m or re.search(r"^#+\s", m.group(1), re.M):
        return None
    lines = [ln for ln in m.group(2).splitlines()
             if re.sub(r"\s*#.*$", "", ln).strip() != "just check"]
    return "\n".join(lines).strip()


def cmd_done(root, n):
    st, err = clean_state(root, "just done")
    if err:
        return fail(err)
    p = subprocess.run(["gh", "issue", "view", str(n), "--json", "body", "-q", ".body"],
                       cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       universal_newlines=True)
    if p.returncode != 0:
        return fail("just done: can't read issue #%d with gh (%s); no marker written."
                    % (n, p.stderr.strip() or "exit %d" % p.returncode))
    when = done_when_of(p.stdout)
    if when is None:
        return fail("just done: issue #%d has no '### Done when' code block; no marker written." % n)
    check = "PASS"
    if when:
        print("just done: running the done-when of #%d" % n, flush=True)
        if subprocess.run(["bash", "-e", "-c", when], cwd=root).returncode != 0:
            check = "FAIL"
            print("DONE-WHEN: FAIL", flush=True)
    if check == "PASS":
        if subprocess.run(["just", "check"], cwd=root).returncode != 0:
            check = "FAIL"
    st2, err = clean_state(root, "just done")
    if err or st2[:2] != st[:2]:
        return fail("just done: the tree changed while the checks ran (formatter?); "
                    "commit and run just done %d again. No marker written." % n)
    path = write_marker(root, n, "done", st, check, when, None)
    print("DONE %d: %s (%s @ %s)" % (n, check, os.path.relpath(path, root), st[0][:12]))
    return 0 if check == "PASS" else 1


def cmd_blocked(root, n, reason):
    reason = (reason or "").strip()
    if not reason:
        return fail('just blocked: give a reason: just blocked %d "<reason>"' % n)
    st, err = clean_state(root, "just blocked")
    if err:
        return fail(err)
    path = write_marker(root, n, "blocked", st, None, None, reason)
    print("BLOCKED %d: %s (%s @ %s)" % (n, reason, os.path.relpath(path, root), st[0][:12]))
    return 0


# ---------------------------------------------------------------- stop hook


def handback_text(path):
    """The last SubagentHandback message in a subagent transcript (JSONL)."""
    if not path or not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        f.seek(0, 2)
        size = f.tell()
        f.seek(max(0, size - TRANSCRIPT_TAIL))
        raw = f.read().decode("utf-8", "replace")
    last = ""
    for line in raw.splitlines():
        if "SubagentHandback" not in line:
            continue
        try:
            entry = json.loads(line)
        except ValueError:
            continue
        content = ((entry.get("message") or {}).get("content")) or []
        for c in content if isinstance(content, list) else []:
            if isinstance(c, dict) and c.get("type") == "tool_use" and c.get("name") == "SubagentHandback":
                last = str((c.get("input") or {}).get("message") or "")
    return last


def verdict(data):
    """None to allow, or the reason to block."""
    if data.get("stop_hook_active"):
        return None
    msg = str(data.get("last_assistant_message") or "")
    if data.get("hook_event_name") == "SubagentStop":
        try:
            msg += "\n" + handback_text(data.get("agent_transcript_path"))
        except OSError:
            pass
    if "TESTS RED" in msg:
        return None
    claims = [s for s in ("done", "blocked") if "TICKET " + s.upper() in msg]
    if not claims:
        return None
    root = repo_root(data.get("cwd") or os.getcwd())
    if not root or not os.path.isfile(os.path.join(root, "justfile")):
        return None
    m = TICKET_BRANCH.match(git_out(["symbolic-ref", "--short", "-q", "HEAD"], root))
    if not m:
        return None
    n = int(m.group(1))
    claim = " or ".join("TICKET " + c.upper() for c in claims)
    how = "just done %d" % n if "done" in claims else 'just blocked %d "<reason>"' % n
    path = marker_path(root, n)
    try:
        with open(path, encoding="utf-8") as f:
            mk = json.load(f)
        if not isinstance(mk, dict):
            raise ValueError("not an object")
    except (OSError, ValueError):
        return ("You said %s, but out/tickets/%d.json is missing or unreadable. Commit your work, "
                "run `%s`, then stop again." % (claim, n, how))
    status = mk.get("status")
    if status not in claims:
        return ("You said %s, but out/tickets/%d.json records status %r. Run `%s` (or say what "
                "the marker says)." % (claim, n, status, how))
    sha, head_tree, tree, _ = state(root)
    if tree != head_tree:
        return ("You said %s, but the working tree is dirty (uncommitted or untracked files). "
                "Commit, then run `%s` again." % (claim, how))
    if mk.get("sha") != sha:
        return ("You said %s, but out/tickets/%d.json is stale: it records %s and HEAD is %s. "
                "Run `%s` again." % (claim, n, str(mk.get("sha"))[:12], sha[:12], how))
    if mk.get("tree") != tree:
        return ("You said %s, but out/tickets/%d.json was recorded for another tree. Run `%s` again."
                % (claim, n, how))
    if status == "done" and mk.get("check") != "PASS":
        return ("You said TICKET DONE, but `just done %d` recorded check %r. Fix the failures, "
                "commit and run `just done %d` again, or record `just blocked %d \"<reason>\"`."
                % (n, mk.get("check"), n, n))
    return None


def cmd_stop():
    try:
        why = verdict(json.load(sys.stdin))
    except Exception as e:  # fail open; CI is the backstop
        sys.stderr.write("done_gate.py: internal error, allowing: %r\n" % (e,))
        return 0
    if why:
        print(json.dumps({"decision": "block", "reason": "Done gate (ADR 0026): " + why}))
    return 0


def main(argv):
    mode = argv[1] if len(argv) > 1 else ""
    if mode == "stop":
        return cmd_stop()
    try:
        if mode == "done" and len(argv) == 3:
            n = ticket_arg(argv[2])
        elif mode == "blocked" and len(argv) == 4:
            n = ticket_arg(argv[2])
        else:
            return fail('usage: done_gate.py done <n> | blocked <n> "<reason>" | stop')
    except ValueError as e:
        return fail(str(e))
    root = repo_root(os.getcwd())
    if not root:
        return fail("%s: not inside a git worktree" % mode)
    return cmd_done(root, n) if mode == "done" else cmd_blocked(root, n, argv[3])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
