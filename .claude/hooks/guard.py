#!/usr/bin/env python3
"""PreToolUse guards for morns (HARNESS §6, §5a; ADR 0024 push rule).

Usage: guard.py edit|bash   (hook input JSON on stdin)
Exit 0 = allow (no opinion), exit 2 = block; the reason goes to stderr, which
Claude Code shows to the agent. Any internal error fails open (exit 0): CI is
the real enforcement for third_party/ and the goal guard (HARNESS §6 notes).

Rules
  edit (Edit/Write/MultiEdit/NotebookEdit):
    third-party   nothing under third_party/ (use overlay/ or patches/)
    adr-accepted  an ADR whose on-disk Status is Accepted (or Superseded) is
                  frozen, except changing only its Status line from
                  "Accepted" to "Superseded by NNNN" for an existing ADR NNNN
    adr-new       no ADR may be written or edited into Status: Accepted
    goal          while bench/.goal-active exists: nothing under bench/ or
                  tests/golden/
  bash (Bash):
    push-main     git push to main / HEAD:main (incl. a bare push from main)
    push-force    -f, --force, --force-with-lease, +refspec, --mirror
    push-delete   --delete, -d, :branch refspec, --prune; also --all
    reset-hard    git reset --hard
    clean-force   git clean -f*
    branch-D      git branch -D / --delete --force
    discard-all   git checkout . / git restore . (worktree)
    goal          while bench/.goal-active exists: any command whose words
                  reference bench/ or tests/golden/, except `just bench ...`
                  and `just goal-check ...`

The repo root comes from the hook input's cwd (git rev-parse, promoted to the
superproject when cwd is inside a submodule), never $CLAUDE_PROJECT_DIR.

Bash commands are tokenized (shlex), not grepped, so quoted text and heredoc
bodies don't trip the rules. Known bypasses (best effort only): git aliases,
scripts/functions that run git, heredocs fed to a shell (`bash <<EOF`),
variables/indirection (`$CMD push`), `git -c alias...`, and any shell write
for the Edit rules. Python 3.9 stdlib only.
"""
import json
import os
import re
import shlex
import subprocess
import sys

PROTECTED_BRANCH = "main"
GOAL_MARKER = "bench/.goal-active"
GOAL_PREFIXES = ("bench", "tests/golden")
ADR_RE = re.compile(r"^docs/decisions/(\d{4})-[^/]+\.md$")
STATUS_RE = re.compile(r"^(?P<pre>\s*-?\s*)Status:\s*(?P<val>.*)$")


class Blocked(Exception):
    def __init__(self, rule, msg):
        Exception.__init__(self, msg)
        self.rule = rule
        self.msg = msg


# ---------------------------------------------------------------- repo root


def git_out(args, cwd):
    try:
        p = subprocess.run(
            ["git"] + args,
            cwd=cwd,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            universal_newlines=True,
            timeout=10,
        )
    except (OSError, subprocess.SubprocessError):
        return ""
    return p.stdout.strip() if p.returncode == 0 else ""


def repo_root(d):
    """Top-level worktree containing d, promoted out of submodules."""
    while d and not os.path.isdir(d):
        d = os.path.dirname(d)
    if not d:
        return ""
    top = git_out(["rev-parse", "--show-toplevel"], d)
    while top:
        sup = git_out(["rev-parse", "--show-superproject-working-tree"], top)
        if not sup:
            break
        top = sup
    return os.path.realpath(top) if top else ""


def rel_to(root, path):
    """path relative to root (both resolved), or None if outside."""
    if not root:
        return None
    p = os.path.realpath(path)
    if p == root:
        return ""
    if p.startswith(root + os.sep):
        return p[len(root) + 1 :]
    return None


def under(rel, prefix):
    return rel == prefix or rel.startswith(prefix + "/")


def goal_active(root):
    return bool(root) and os.path.exists(os.path.join(root, GOAL_MARKER))


# ---------------------------------------------------------------- edit rules


def status_of(text):
    for line in text.splitlines()[:20]:
        m = STATUS_RE.match(line)
        if m:
            return m.group("val").strip()
    return None


def apply_edits(old, tool, ti):
    """Content after the tool runs, or None if it can't be computed."""
    if tool == "Write":
        return ti.get("content", "")
    if tool == "Edit":
        edits = [ti]
    elif tool == "MultiEdit":
        edits = ti.get("edits") or []
    else:
        return None
    text = old
    for e in edits:
        a, b = e.get("old_string", ""), e.get("new_string", "")
        if a == "" or a not in text:
            return None
        text = text.replace(a, b) if e.get("replace_all") else text.replace(a, b, 1)
    return text


def supersede_only(root, num, old, new):
    """True if new == old except the Status line, Accepted -> Superseded by NNNN."""
    ol, nl = old.splitlines(), new.splitlines()
    if len(ol) != len(nl) or old.endswith("\n") != new.endswith("\n"):
        return False
    diff = [i for i in range(len(ol)) if ol[i] != nl[i]]
    if len(diff) != 1:
        return False
    mo, mn = STATUS_RE.match(ol[diff[0]]), STATUS_RE.match(nl[diff[0]])
    if not mo or not mn or mo.group("pre") != mn.group("pre"):
        return False
    if not mo.group("val").startswith("Accepted"):
        return False
    m = re.match(r"^Superseded by (\d{4})$", mn.group("val").strip())
    if not m or m.group(1) == num:
        return False
    ddir = os.path.join(root, "docs", "decisions")
    try:
        return any(f.startswith(m.group(1) + "-") and f.endswith(".md") for f in os.listdir(ddir))
    except OSError:
        return False


def check_edit(data):
    tool = data.get("tool_name", "")
    ti = data.get("tool_input") or {}
    path = ti.get("file_path") or ti.get("notebook_path") or ""
    if not path:
        return
    cwd = data.get("cwd") or os.getcwd()
    if not os.path.isabs(path):
        path = os.path.join(cwd, path)
    root = repo_root(cwd)
    rel = rel_to(root, path)
    if rel is None:
        root = repo_root(os.path.dirname(path))
        rel = rel_to(root, path)
    if rel is None:
        return

    if under(rel, "third_party"):
        raise Blocked(
            "third-party",
            "%s is under third_party/, which stays pristine (D7). Change behavior through "
            "overlay/lua/ or a patch file in patches/." % rel,
        )

    if goal_active(root) and any(under(rel, p) for p in GOAL_PREFIXES):
        raise Blocked(
            "goal",
            "%s is protected while a /goal run is active (%s exists; HARNESS §5a). "
            "Benchmarks, targets, baselines, goals and golden output can't change during a goal."
            % (rel, GOAL_MARKER),
        )

    m = ADR_RE.match(rel)
    if not m:
        return
    num = m.group(1)
    old = None
    if os.path.exists(path):
        try:
            with open(path, encoding="utf-8") as f:
                old = f.read()
        except (OSError, UnicodeDecodeError):
            old = None
    old_status = status_of(old) if old is not None else None
    new = apply_edits(old or "", tool, ti)
    frozen = old_status is not None and (
        old_status.startswith("Accepted") or old_status.startswith("Superseded")
    )
    if frozen:
        if new is not None and supersede_only(root, num, old, new):
            return
        raise Blocked(
            "adr-accepted",
            "%s is %s: accepted ADRs are append-only history. Write a new ADR (Status: "
            "Proposed) that supersedes it; the only allowed edit here is the Status line "
            "'Accepted' -> 'Superseded by NNNN' for an existing ADR NNNN." % (rel, old_status),
        )
    new_status = status_of(new) if new is not None else None
    if new_status is not None and new_status.startswith("Accepted"):
        raise Blocked(
            "adr-new",
            "%s would be written with Status: Accepted. Agents write ADRs as "
            "'Status: Proposed'; Marc accepts them." % rel,
        )


# ---------------------------------------------------------------- bash rules

PUNCT = "();<>|&\n"
HEREDOC_RE = re.compile(r"<<(-?)\s*(['\"]?)([A-Za-z_][A-Za-z0-9_]*)\2")
WRAPPERS = {"sudo", "command", "exec", "nohup", "time", "builtin", "nice", "caffeinate"}
SHELLS = {"bash", "sh", "zsh", "dash", "ksh"}


def strip_heredocs(cmd):
    out, lines, i = [], cmd.split("\n"), 0
    while i < len(lines):
        line = lines[i]
        out.append(line)
        i += 1
        for m in HEREDOC_RE.finditer(line.replace("<<<", "   ")):
            delim, dash = m.group(3), m.group(1) == "-"
            while i < len(lines):
                body = lines[i].lstrip("\t") if dash else lines[i]
                i += 1
                if body == delim:
                    break
    return "\n".join(out)


def tokenize(cmd):
    lex = shlex.shlex(strip_heredocs(cmd), posix=True, punctuation_chars=PUNCT)
    lex.whitespace = " \t\r"
    lex.whitespace_split = True
    lex.commenters = ""
    return list(lex)


def is_punct(tok):
    return tok != "" and all(c in PUNCT for c in tok)


def simple_commands(tokens):
    """Yield (argv, redirect_targets) per simple command."""
    argv, redir, skip_comment, want_target = [], [], False, False
    for tok in tokens:
        if skip_comment:
            if "\n" in tok and is_punct(tok):
                skip_comment = False
            else:
                continue
        if is_punct(tok):
            if "<" in tok or ">" in tok:
                if argv and argv[-1].isdigit():
                    argv.pop()
                want_target = True
                continue
            if argv or redir:
                yield argv, redir
            argv, redir, want_target = [], [], False
            continue
        if want_target:
            redir.append(tok)
            want_target = False
            continue
        if tok.startswith("#") and not argv:
            skip_comment = True
            continue
        if tok.startswith("#"):
            skip_comment = True
            if argv or redir:
                yield argv, redir
            argv, redir = [], []
            continue
        argv.append(tok)
    if argv or redir:
        yield argv, redir


def substitutions(word):
    """Inner text of $(...) and `...` in a word (best effort, no nesting)."""
    out = re.findall(r"\$\(([^()]*)\)", word)
    out += re.findall(r"`([^`]*)`", word)
    return out


def strip_prefix(argv):
    """Drop VAR=value assignments and wrappers like env/sudo/timeout."""
    i = 0
    while i < len(argv):
        w = argv[i]
        if re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", w):
            i += 1
        elif os.path.basename(w) == "env":
            i += 1
            while i < len(argv) and (argv[i].startswith("-") or "=" in argv[i]):
                i += 1
        elif os.path.basename(w) == "timeout":
            i += 1
            while i < len(argv) and (argv[i].startswith("-") or re.match(r"^[0-9.]+[smhd]?$", argv[i])):
                i += 1
        elif os.path.basename(w) in WRAPPERS:
            i += 1
            while i < len(argv) and argv[i].startswith("-"):
                i += 1
        else:
            break
    return argv[i:]


GIT_GLOBAL_WITH_ARG = {"-C", "-c", "--git-dir", "--work-tree", "--namespace", "--exec-path", "--config-env"}
PUSH_WITH_ARG = {"-o", "--push-option", "--repo", "--receive-pack", "--exec", "--signed"}


def current_branch(d):
    return git_out(["symbolic-ref", "--short", "-q", "HEAD"], d)


def check_push(args, d):
    pos, i, opts_done = [], 0, False
    while i < len(args):
        a = args[i]
        i += 1
        if opts_done or not a.startswith("-") or a == "-":
            pos.append(a)
            continue
        if a == "--":
            opts_done = True
            continue
        name = a.split("=", 1)[0]
        if name in ("--force", "--force-with-lease", "--mirror"):
            raise Blocked("push-force", "force push (%s) stays with Marc (ADR 0024)." % a)
        if name in ("--delete", "--prune"):
            raise Blocked("push-delete", "remote branch deletion (%s) stays with Marc (ADR 0024)." % a)
        if name == "--all" or name == "--branches":
            raise Blocked("push-main", "git push %s would push main too; push your feature branch by name." % a)
        if a.startswith("--"):
            if name in PUSH_WITH_ARG and "=" not in a:
                i += 1
            continue
        for j, c in enumerate(a[1:]):
            if c == "f":
                raise Blocked("push-force", "force push (%s) stays with Marc (ADR 0024)." % a)
            if c == "d":
                raise Blocked("push-delete", "remote branch deletion (%s) stays with Marc (ADR 0024)." % a)
            if c == "o":
                if j == len(a) - 2:
                    i += 1
                break
    refspecs = pos[1:]
    if not refspecs:
        refspecs = ["HEAD"]
    for spec in refspecs:
        if spec.startswith("+"):
            raise Blocked("push-force", "force push (+refspec %s) stays with Marc (ADR 0024)." % spec)
        if spec.startswith(":"):
            raise Blocked("push-delete", "deleting a remote branch (%s) stays with Marc (ADR 0024)." % spec)
        dst = spec.split(":", 1)[1] if ":" in spec else spec
        if dst.startswith("refs/heads/"):
            dst = dst[len("refs/heads/") :]
        if dst in ("HEAD", "@"):
            dst = current_branch(d) or dst
        if dst == PROTECTED_BRANCH:
            raise Blocked(
                "push-main",
                "pushing to %s stays with Marc (ADR 0024). Push a feature branch "
                "(git push -u origin ticket/<n>-<slug>) and open a PR." % PROTECTED_BRANCH,
            )


def short_flags(args):
    s = set()
    for a in args:
        if a == "--":
            break
        if a.startswith("-") and not a.startswith("--"):
            s.update(a[1:])
    return s


def pathspecs(args):
    out, seen_dd = [], False
    for a in args:
        if a == "--":
            seen_dd = True
            continue
        if seen_dd or not a.startswith("-"):
            out.append(a)
    return out


def is_all_paths(p):
    return p in (".", "./", ":/", ":/.", "*", ":(top)") or re.match(r"^(\./)+\.?$", p) is not None


def check_git(argv, d):
    i = 1
    while i < len(argv):
        a = argv[i]
        if a in GIT_GLOBAL_WITH_ARG:
            if a == "-C" and i + 1 < len(argv):
                d = os.path.join(d, os.path.expanduser(argv[i + 1]))
            i += 2
        elif a.startswith("-"):
            i += 1
        else:
            break
    if i >= len(argv):
        return
    sub, args = argv[i], argv[i + 1 :]
    if sub == "push":
        check_push(args, d)
    elif sub == "reset":
        if "--hard" in args:
            raise Blocked("reset-hard", "git reset --hard discards work; it stays with Marc (ADR 0024).")
    elif sub == "clean":
        if "f" in short_flags(args) or "--force" in args:
            raise Blocked("clean-force", "git clean -f deletes untracked files; it stays with Marc (ADR 0024). Use git clean -n to preview.")
    elif sub == "branch":
        sf = short_flags(args)
        if "D" in sf or (("d" in sf or "--delete" in args) and ("f" in sf or "--force" in args)):
            raise Blocked("branch-D", "git branch -D stays with Marc (ADR 0024); git branch -d (merged only) is fine.")
    elif sub in ("checkout", "restore"):
        if sub == "restore" and ("--staged" in args or "S" in short_flags(args)) and not (
            "--worktree" in args or "W" in short_flags(args)
        ):
            return
        if any(is_all_paths(p) for p in pathspecs(args)):
            raise Blocked("discard-all", "git %s . discards every change in the tree; it stays with Marc (ADR 0024). Name the files." % sub)


def references_goal_path(words, root, d):
    """First word naming bench/ or tests/golden/ (as a path, or inside a string)."""
    for w in words:
        for c in [w] + ([w.split("=", 1)[1]] if "=" in w else []):
            if any(p + "/" in c for p in GOAL_PREFIXES) or "tests/golden" in c:
                return c
            if c and not c.startswith("-") and not any(ch.isspace() for ch in c):
                rel = rel_to(root, os.path.join(d, os.path.expanduser(c)))
                if rel and any(under(rel, p) for p in GOAL_PREFIXES):
                    return c
    return None


def check_script(cmd, d, root, depth=0):
    if depth > 4:
        return d
    try:
        tokens = tokenize(cmd)
    except ValueError:
        return d  # unbalanced quotes: bash would refuse it too
    goal = goal_active(root)
    for argv, redir in simple_commands(tokens):
        for w in argv + redir:
            for inner in substitutions(w):
                check_script(inner, d, root, depth + 1)
        argv = strip_prefix(argv)
        if goal and not (argv[:1] == ["just"] and argv[1:2] in (["bench"], ["goal-check"])):
            hit = references_goal_path(argv + redir, root, d)
            if hit:
                raise Blocked(
                    "goal",
                    "'%s' touches a path protected while a /goal run is active (%s exists; "
                    "HARNESS §5a). Only `just bench` and `just goal-check` may use bench/ and "
                    "tests/golden/." % (hit, GOAL_MARKER),
                )
        if not argv:
            continue
        prog = os.path.basename(argv[0])
        if prog in ("cd", "pushd"):
            tgt = argv[1] if len(argv) > 1 else os.path.expanduser("~")
            if tgt != "-":
                d = os.path.join(d, os.path.expanduser(tgt))
        elif prog == "git":
            check_git(argv, d)
        elif prog in SHELLS:
            for k in range(1, len(argv) - 1):
                if argv[k].startswith("-") and not argv[k].startswith("--") and "c" in argv[k]:
                    check_script(argv[k + 1], d, root, depth + 1)
                    break
        elif prog == "eval":
            check_script(" ".join(argv[1:]), d, root, depth + 1)
    return d


def check_bash(data):
    cmd = (data.get("tool_input") or {}).get("command") or ""
    cwd = data.get("cwd") or os.getcwd()
    root = repo_root(cwd)
    check_script(cmd, cwd, root)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        data = json.load(sys.stdin)
        if mode == "edit":
            check_edit(data)
        elif mode == "bash":
            check_bash(data)
    except Blocked as b:
        sys.stderr.write("BLOCKED by .claude/hooks (%s): %s\n" % (b.rule, b.msg))
        return 2
    except Exception as e:  # fail open; CI is the backstop
        sys.stderr.write("guard.py: internal error, allowing: %r\n" % (e,))
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
