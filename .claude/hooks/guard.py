#!/usr/bin/env python3
"""PreToolUse guards for morns (HARNESS §6, §5a; ADR 0024 push rule).

Known limits: this is token-based, best-effort checking. It defends against
agent mistakes, not a hostile agent. Classes it does not cover: variable
indirection ($CMD push, names built at runtime), scripts and aliases run
outside `-c`/`eval` (a script file that calls git, a git alias defined in
config), and writes to protected paths made through the shell (sed -i, tee,
redirects, cp) rather than the Edit tools. CI is the backstop.

Usage: guard.py edit|bash|tests-only   (hook input JSON on stdin)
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
    ticket-marker nothing under out/tickets/ (written only by just done/blocked)
  tests-only (registered in .claude/agents/test-writer.md frontmatter, not
  settings.json, so it applies to that agent only; dispatches on tool_name):
    tests-only    Edit/Write/MultiEdit/NotebookEdit outside tests/ inside the repo,
                  and Bash redirects (> >> >|), tee, cp/mv/ln/install targets, rm,
                  touch, mkdir, chmod, truncate, sed -i / perl -i, dd of= whose
                  repo path is outside tests/. Paths outside the repo (/tmp, the
                  scratchpad) are allowed. Interpreters (python -c) and scripts
                  are not inspected; best effort like the rest.
  bash (Bash):
    push-main     git push to main / HEAD:main (incl. a bare push from main)
    push-force    -f, --force, --force-with-lease, +refspec, --mirror
    push-delete   --delete, -d, :branch refspec, --prune; also --all
    reset-hard    git reset --hard
    clean-force   git clean -f*
    branch-D      git branch -D / --delete --force
    discard-all   git checkout . / git restore . (worktree), git checkout -f,
                  git switch -f/--discard-changes
    merge-gate    gh pr merge / gh api .../pulls/<n>/merge (non-GET) / GraphQL
                  mergePullRequest|enablePullRequestAutoMerge|enqueuePullRequest
                  for a PR touching an owner-merge path (OWNER_PREFIXES, plus a
                  decision-log row in DESIGN §11 / HARNESS §11): leave for Marc
                  (ADR 0024). Files come from `gh pr diff --name-only` with the
                  same selector and -R; when they can't be determined the merge
                  is blocked (fail closed). The only rule that runs a network call.
    unparsed      a command that mentions git or gh but can't be tokenized (fail closed)
    goal          while bench/.goal-active exists: any command whose words
                  reference bench/ or tests/golden/, except `just bench ...`
                  and `just goal-check ...`
    ticket-marker a redirect into out/tickets/, or a command with an argument
                  that resolves there or to out/ itself (any string naming
                  out/tickets, for python/perl/node/...), except `just
                  done|blocked ...` and the readers cat/ls/grep/... (ADR 0026;
                  a path built at runtime or held in a variable gets past)

The repo root comes from the hook input's cwd (git rev-parse, promoted to the
superproject when cwd is inside a submodule), never $CLAUDE_PROJECT_DIR.
Paths compare case-insensitively on macOS (APFS folds case).

Bash commands are tokenized (shlex), not grepped, so quoted text, comments and
heredoc bodies don't trip the rules. Handled: backslash-newline, shell keywords
({ ! if then do ...), env/sudo/timeout/xargs prefixes, cd and git -C, bash -c,
eval, $(...), variables set by VAR=x or a for list, git's long-option prefixes
(--force-w, --del, --har) and refs/heads/ or heads/ destinations. Known
bypasses (best effort only): git aliases, scripts/functions that run git,
heredocs fed to a shell (`bash <<EOF`), variables from elsewhere (a push to an
unknown $VAR is blocked, other git commands are not), and any shell write for
the Edit rules. Merge-gate bypasses: gh aliases (`gh alias set`), merges through
curl or the web UI, and a merge selector held in a variable set elsewhere (the
gate then fails closed because gh can't resolve it). Edits to .claude/** are
allowed on purpose; the merge gate keeps such PRs owner-only. Python 3.9 stdlib only.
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
MARKER_PREFIX = "out/tickets"
MARKER_PARENTS = ("out",)
MARKER_READERS = {"cat", "ls", "head", "tail", "less", "jq", "wc", "stat", "file", "test", "[",
                  "grep", "rg", "diff"}
INTERPRETER_RE = re.compile(r"^(python[0-9.]*|perl|ruby|node|osascript|awk|gawk|php|lua[0-9.]*)$")
ADR_RE = re.compile(r"^docs/decisions/(\d{4})-[^/]+\.md$")
# Tolerates "- Status: X", "Status : X", "**Status:** X", "*Status:* X", "# Status: X".
STATUS_RE = re.compile(r"^(?P<pre>[\s>#*_-]*)Status\s*[*_]*\s*:\s*[*_]*\s*(?P<val>.*)$", re.I)
STATUS_LINES = 40
# APFS is case-insensitive by default: compare repo-relative paths folded there.
FOLD_CASE = sys.platform == "darwin"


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
    if FOLD_CASE:
        rel = rel.lower()
    return rel == prefix or rel.startswith(prefix + "/")


def goal_active(root):
    return bool(root) and os.path.exists(os.path.join(root, GOAL_MARKER))


# ---------------------------------------------------------------- edit rules


def status_of(text):
    for line in text.splitlines()[:STATUS_LINES]:
        m = STATUS_RE.match(line)
        if m:
            return m.group("val").strip().strip("*").strip()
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
    if not mo.group("val").lower().startswith("accepted"):
        return False
    m = re.match(r"^Superseded by (\d{4})$", mn.group("val").strip(), re.I)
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

    if under(rel, MARKER_PREFIX):
        raise Blocked(
            "ticket-marker",
            "%s is a done-gate marker (ADR 0026); only `just done <n>` and "
            "`just blocked <n> \"<reason>\"` write it." % rel,
        )

    if goal_active(root) and any(under(rel, p) for p in GOAL_PREFIXES):
        raise Blocked(
            "goal",
            "%s is protected while a /goal run is active (%s exists; HARNESS §5a). "
            "Benchmarks, targets, baselines, goals and golden output can't change during a goal."
            % (rel, GOAL_MARKER),
        )

    m = ADR_RE.match(rel.lower() if FOLD_CASE else rel)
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
        old_status.lower().startswith(("accepted", "superseded"))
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
    if new_status is not None and new_status.lower().startswith("accepted"):
        raise Blocked(
            "adr-new",
            "%s would be written with Status: Accepted. Agents write ADRs as "
            "'Status: Proposed'; Marc accepts them." % rel,
        )


# ---------------------------------------------------------------- bash rules

PUNCT = "();<>|&\n"
HEREDOC_RE = re.compile(r"<<(-?)\s*(?:'([^']*)'|\"([^\"]*)\"|\\?([^\s;&|<>()'\"]+))")
# Shell reserved words that can precede a command name.
KEYWORDS = {"{", "}", "!", "if", "then", "elif", "else", "fi", "do", "done", "while", "until",
            "case", "esac", "in", "select", "coproc", "function", "[[", "]]"}
GIT_RE = re.compile(r"(^|[^A-Za-z0-9_-])(git|gh)([^A-Za-z0-9_-]|$)")
WRAPPERS = {"sudo", "command", "exec", "nohup", "time", "builtin", "nice", "caffeinate", "xargs"}
SHELLS = {"bash", "sh", "zsh", "dash", "ksh"}
SCAN_TARGETS = SHELLS | {"git", "gh", "eval"}


def strip_heredocs(cmd):
    """Drop heredoc bodies. `<<` counts only outside quotes and comments. Raises
    ValueError when a heredoc has no end marker (the caller fails closed)."""
    out, pending, q, i, n = [], [], None, 0, len(cmd)
    while i < n:
        c = cmd[i]
        if q:
            out.append(c)
            if c == "\\" and q == '"' and i + 1 < n:
                out.append(cmd[i + 1])
                i += 1
            elif c == q:
                q = None
        elif c == "\\" and i + 1 < n:
            out.append(c + cmd[i + 1])
            i += 1
        elif c in "'\"":
            q = c
            out.append(c)
        elif c == "#" and (i == 0 or cmd[i - 1] in " \t\n;&|()"):
            while i < n and cmd[i] != "\n":
                out.append(cmd[i])
                i += 1
            continue
        elif cmd.startswith("<<<", i):
            out.append("<<<")
            i += 3
            continue
        elif cmd.startswith("<<", i):
            m = HEREDOC_RE.match(cmd, i)
            if m:
                pending.append((m.group(2) or m.group(3) or m.group(4) or "", m.group(1) == "-"))
                out.append(m.group(0))
                i = m.end()
                continue
            out.append(c)
        elif c == "\n" and pending:
            out.append(c)
            i += 1
            for delim, dash in pending:
                while True:
                    if i >= n:
                        raise ValueError("heredoc without end marker")
                    e = cmd.find("\n", i)
                    e = n if e < 0 else e
                    body = cmd[i:e].lstrip("\t") if dash else cmd[i:e]
                    i = e + 1
                    if body == delim:
                        break
            pending = []
            continue
        else:
            out.append(c)
        i += 1
    if pending:
        raise ValueError("heredoc without body")
    return "".join(out)


def strip_comments(cmd):
    """Drop unquoted `# ...` (a word starting with #) up to the end of the line."""
    out, q, i, n = [], None, 0, len(cmd)
    while i < n:
        c = cmd[i]
        if q:
            out.append(c)
            if c == "\\" and q == '"' and i + 1 < n:
                out.append(cmd[i + 1])
                i += 1
            elif c == q:
                q = None
        elif c == "\\" and i + 1 < n:
            out.append(c + cmd[i + 1])
            i += 1
        elif c in "'\"":
            q = c
            out.append(c)
        elif c == "#" and (i == 0 or cmd[i - 1] in " \t\n;&|()"):
            while i < n and cmd[i] != "\n":
                i += 1
            continue
        else:
            out.append(c)
        i += 1
    return "".join(out)


def tokenize(cmd):
    cmd = strip_comments(strip_heredocs(cmd.replace("\\\n", "")))
    lex = shlex.shlex(cmd, posix=True, punctuation_chars=PUNCT)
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
    """Drop reserved words, VAR=value assignments and wrappers (env/sudo/timeout/xargs).
    Returns (argv, via_xargs): with xargs, more arguments arrive on stdin."""
    i, via_xargs = 0, False
    while i < len(argv):
        w = argv[i]
        if w == "function":
            i += 2  # the function name is not a command
        elif w in KEYWORDS:
            i += 1
        elif re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", w):
            i += 1
        elif os.path.basename(w) in WRAPPERS or os.path.basename(w) in ("env", "timeout"):
            via_xargs = via_xargs or os.path.basename(w) == "xargs"
            i += 1
            # Options can take values (nice -n 5, env -u FOO, sudo -u x, timeout -s KILL 5),
            # so look ahead for the command that matters rather than parse each wrapper.
            for j in range(i, len(argv)):
                if os.path.basename(argv[j]) in SCAN_TARGETS:
                    i = j
                    break
            else:
                while i < len(argv) and (argv[i].startswith("-") or ("=" in argv[i] and os.path.basename(w) == "env")):
                    i += 1
                if os.path.basename(w) == "timeout" and i < len(argv) and re.match(r"^[0-9.]+[smhd]?$", argv[i]):
                    i += 1
        else:
            break
    return argv[i:], via_xargs


def opt(a, *names):
    """True if a (an argv word) is one of the long options names, or a prefix of one
    (git accepts unambiguous prefixes: --force-w, --del, --har)."""
    if not a.startswith("--") or a == "--":
        return False
    n = a.split("=", 1)[0]
    return len(n) >= 3 and any(full.startswith(n) for full in names)


def has_opt(args, *names):
    for a in args:
        if a == "--":
            return False
        if opt(a, *names):
            return True
    return False


CUR_BRANCH_SUBST = re.compile(
    r"\$\(\s*git\s+(branch\s+--show-current|rev-parse\s+--abbrev-ref\s+HEAD|symbolic-ref\s+--short\s+HEAD)\s*\)"
)
VAR_RE = re.compile(r"\$\{?([A-Za-z_][A-Za-z0-9_]*)\}?")


def expand(word, env):
    """Values a word can take given known shell variables (for-loop lists, VAR=x)."""
    word = CUR_BRANCH_SUBST.sub("HEAD", word)
    m = VAR_RE.search(word)
    if not m or m.group(1) not in env:
        return [word]
    out = []
    for v in env[m.group(1)]:
        out.extend(expand(word[: m.start()] + v + word[m.end() :], env))
    return out[:50]


GIT_GLOBAL_WITH_ARG = {"-C", "-c", "--git-dir", "--work-tree", "--namespace", "--exec-path", "--config-env"}
# --signed takes an optional value (--signed=...), so it never consumes the next word.
PUSH_WITH_ARG = ("--push-option", "--repo", "--receive-pack", "--exec")


def current_branch(d):
    return git_out(["symbolic-ref", "--short", "-q", "HEAD"], d)


def check_push(args, d, env=None, via_xargs=False):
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
        if opt(a, "--force", "--force-with-lease", "--mirror"):
            raise Blocked("push-force", "force push (%s) stays with Marc (ADR 0024)." % a)
        if opt(a, "--delete", "--prune"):
            raise Blocked("push-delete", "remote branch deletion (%s) stays with Marc (ADR 0024)." % a)
        if opt(a, "--all", "--branches"):
            raise Blocked("push-main", "git push %s would push main too; push your feature branch by name." % a)
        if a.startswith("--"):
            if opt(a, *PUSH_WITH_ARG) and "=" not in a:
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
    if via_xargs:
        raise Blocked("push-main", "git push under xargs gets its refspecs from stdin, so the hook "
                      "can't check them; run git push -u origin <branch> directly.")
    refspecs = []
    for w in pos[1:]:
        refspecs.extend(expand(w, env or {}))
    if not refspecs:
        refspecs = ["HEAD"]
    for spec in refspecs:
        if "$" in spec or "`" in spec:
            raise Blocked("push-main", "can't verify the push destination '%s'; spell the "
                          "branch name (git push -u origin ticket/<n>-<slug>)." % spec)
        if spec.startswith("+"):
            raise Blocked("push-force", "force push (+refspec %s) stays with Marc (ADR 0024)." % spec)
        if spec.startswith(":"):
            raise Blocked("push-delete", "deleting a remote branch (%s) stays with Marc (ADR 0024)." % spec)
        dst = spec.split(":", 1)[1] if ":" in spec else spec
        # git resolves refs/heads/main, heads/main and main to the same branch
        if dst.startswith("refs/"):
            dst = dst[len("refs/") :]
        if dst.startswith("heads/"):
            dst = dst[len("heads/") :]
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


RISKY_CONFIG = re.compile(r"^(alias\..*|remote\..*\.(push|mirror)|push\.default)$", re.I)


def check_config_key(key):
    if RISKY_CONFIG.match(key.strip()):
        raise Blocked("push-main", "git -c %s can redirect or rename a push past this hook; "
                      "run the plain git command instead." % key)


def check_git(argv, d, env=None, via_xargs=False):
    i = 1
    while i < len(argv):
        a = argv[i]
        if a in GIT_GLOBAL_WITH_ARG or a.startswith("--config-env="):
            val = a.split("=", 1)[1] if a.startswith("--config-env=") else (argv[i + 1] if i + 1 < len(argv) else "")
            if a in ("-c", "--config-env") or a.startswith("--config-env="):
                check_config_key(val.split("=", 1)[0])
            if a == "-C" and i + 1 < len(argv):
                d = os.path.join(d, os.path.expanduser(argv[i + 1]))
            i += 1 if a.startswith("--config-env=") else 2
        elif a.startswith("-"):
            i += 1
        else:
            break
    if i >= len(argv):
        return
    sub, args = argv[i], argv[i + 1 :]
    if sub == "push":
        check_push(args, d, env, via_xargs)
    elif sub == "reset":
        if has_opt(args, "--hard"):
            raise Blocked("reset-hard", "git reset --hard discards work; it stays with Marc (ADR 0024).")
    elif sub == "clean":
        if "f" in short_flags(args) or has_opt(args, "--force"):
            raise Blocked("clean-force", "git clean -f deletes untracked files; it stays with Marc (ADR 0024). Use git clean -n to preview.")
    elif sub == "branch":
        sf = short_flags(args)
        if "D" in sf or (("d" in sf or has_opt(args, "--delete")) and ("f" in sf or has_opt(args, "--force"))):
            raise Blocked("branch-D", "git branch -D stays with Marc (ADR 0024); git branch -d (merged only) is fine.")
    elif sub in ("checkout", "switch") and (
        "f" in short_flags(args) or has_opt(args, "--force", "--discard-changes")
    ):
        raise Blocked("discard-all", "git %s -f discards local changes; it stays with Marc (ADR 0024)." % sub)
    elif sub in ("checkout", "restore"):
        if sub == "restore" and (has_opt(args, "--staged") or "S" in short_flags(args)) and not (
            has_opt(args, "--worktree") or "W" in short_flags(args)
        ):
            return
        if any(is_all_paths(p) for p in pathspecs(args)):
            raise Blocked("discard-all", "git %s . discards every change in the tree; it stays with Marc (ADR 0024). Name the files." % sub)


# ---------------------------------------------------------------- merge gate

# Owner-merge paths (ADR 0024), compared lowercased (APFS folds case).
OWNER_PREFIXES = (".claude/", "docs/decisions/", ".github/", "scripts/lint-")
# Files whose decision-log table (DESIGN §11 / HARNESS §11) is owner-merge too;
# a changed line matching the regex is a change to that table.
DECISION_LOG = {
    "docs/design.md": re.compile(r"^\|\s*D\d+\s*\||^#+\s*11\.\s"),
    "docs/harness.md": re.compile(r"^\|\s*H\d+\s*\||^#+\s*11\.\s"),
}
GH_TIMEOUT = 20
MERGE_PR_VALUE = {"-A", "--author-email", "-b", "--body", "-F", "--body-file", "-t", "--subject",
                  "--match-head-commit", "-R", "--repo"}
API_VALUE = {"-X", "--method", "-f", "--raw-field", "-F", "--field", "-H", "--header", "--input",
             "-q", "--jq", "-t", "--template", "--hostname", "--cache", "-p", "--preview"}
GRAPHQL_MERGE = re.compile(r"\b(mergePullRequest|enablePullRequestAutoMerge|enqueuePullRequest)\b")
API_MERGE = re.compile(r"(?:^|/)repos/([^/]+)/([^/]+)/pulls/([^/?]+)/merge/?(?:\?.*)?$")


def gh_options(args, with_value):
    """Split gh args into ({option: [values]}, positionals). Handles --opt=v, -Xv,
    combined short booleans (-sd) and `--`."""
    opts, pos, i = {}, [], 0
    while i < len(args):
        a = args[i]
        i += 1
        if a == "--":
            pos.extend(args[i:])
            break
        if a.startswith("--"):
            name, eq, val = a.partition("=")
            if name in with_value and not eq:
                val = args[i] if i < len(args) else ""
                i += 1
            opts.setdefault(name, []).append(val)
        elif a.startswith("-") and a != "-":
            for j, ch in enumerate(a[1:], 1):
                name = "-" + ch
                if name in with_value:
                    val = a[j + 1 :]
                    if not val:
                        val = args[i] if i < len(args) else ""
                        i += 1
                    opts.setdefault(name, []).append(val)
                    break
                opts.setdefault(name, []).append("")
        else:
            pos.append(a)
    return opts, pos


def leave_for_marc(what, why):
    raise Blocked("merge-gate", "%s %s. Owner-merge paths (.claude/**, docs/decisions/**, "
                  ".github/**, scripts/lint-*, the DESIGN §11 / HARNESS §11 decision logs) "
                  "are merged by Marc only (ADR 0024): leave for Marc." % (what, why))


def gh_run(args, d, assigns):
    env = dict(os.environ)
    env.update(assigns)
    env.update(GH_PROMPT_DISABLED="1", NO_COLOR="1", GH_PAGER="cat", PAGER="cat")
    try:
        p = subprocess.run(["gh"] + args, cwd=d, env=env, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=GH_TIMEOUT)
    except (OSError, subprocess.SubprocessError) as e:
        return None, str(e)
    if p.returncode != 0:
        return None, (p.stderr.strip().splitlines() or ["exit %d" % p.returncode])[-1]
    return p.stdout, ""


def gate_pr(sel, repo, d, assigns):
    """Block the merge of PR sel (number/URL/branch; '' = current branch) if it
    touches an owner-merge path, or if its files can't be determined."""
    what = "merging PR %s" % (sel or "(current branch)")
    if repo:
        what += " in %s" % repo
    if "$" in sel or "`" in sel or "$" in repo:
        leave_for_marc(what, "can't be checked: the PR is named by a shell expression")
    base = ["pr", "diff"] + ([sel] if sel else []) + (["-R", repo] if repo else [])
    out, err = gh_run(base + ["--name-only"], d, assigns)
    if out is None:
        leave_for_marc(what, "can't be checked: `gh pr diff --name-only` failed (%s)" % err)
    files = [f.strip() for f in out.splitlines() if f.strip()]
    for f in files:
        fl = f.lower()
        if any(fl.startswith(pfx) for pfx in OWNER_PREFIXES):
            leave_for_marc(what, "touches %s" % f)
    logs = [f for f in files if f.lower() in DECISION_LOG]
    if not logs:
        return
    patch, err = gh_run(base + ["--color=never"], d, assigns)
    if not patch:
        leave_for_marc(what, "touches %s and its diff can't be read (%s)" % (logs[0], err or "empty"))
    cur = None
    for line in patch.splitlines():
        if line.startswith("diff --git "):
            m = re.match(r"^diff --git a/(.*) b/(.*)$", line)
            cur = m.group(2).lower() if m else None
        elif cur in DECISION_LOG and line[:1] in "+-" and not line.startswith(("+++", "---")):
            if DECISION_LOG[cur].search(line[1:]):
                leave_for_marc(what, "changes the decision log in %s (%s)" % (cur, line.strip()))


def strip_repo(words):
    """Remove -R/--repo (any spelling, anywhere) from gh args; return (rest, repo)."""
    rest, repo, i = [], "", 0
    while i < len(words):
        w = words[i]
        i += 1
        if w == "--":
            rest.extend(words[i - 1 :])
            break
        if w in ("-R", "--repo"):
            repo = words[i] if i < len(words) else ""
            i += 1
        elif w.startswith("--repo="):
            repo = w[7:]
        elif w.startswith("-R") and not w.startswith("--"):
            repo = w[2:]
        else:
            rest.append(w)
    return rest, repo


def graphql_endpoint(ep):
    ep = re.sub(r"^https?://[^/]+", "", ep).split("?")[0]
    return ep.strip("/") == "graphql" or ep.strip("/").endswith("/api/graphql")


def graphql_gate(opts, d, raw):
    """Block a `gh api graphql` call that is, or may be, a merge mutation."""
    fields = opts.get("-f", []) + opts.get("--raw-field", []) + opts.get("-F", []) + opts.get("--field", [])
    text, unreadable, literal_query = raw, False, False
    for f in fields:
        k, _, v = f.partition("=")
        if v.startswith("@"):
            try:
                with open(os.path.join(d, os.path.expanduser(v[1:])), encoding="utf-8") as fh:
                    v = fh.read()
            except (OSError, UnicodeDecodeError):
                unreadable = True
                continue
        if "$(" in v or "`" in v:
            unreadable = True
        elif k == "query" and v.lstrip().startswith("query") and "mutation" not in v.lower():
            literal_query = True
        text += " " + v
    for inp in opts.get("--input", []):
        try:
            with open(os.path.join(d, os.path.expanduser(inp)), encoding="utf-8") as fh:
                text += fh.read()
        except (OSError, UnicodeDecodeError):
            unreadable = True
    m = GRAPHQL_MERGE.search(text)
    if m:
        leave_for_marc("GraphQL %s" % m.group(1), "can't be checked: the hook can't map a "
                       "node id to the PR's files; use `gh pr merge <n>` for ordinary PRs")
    if unreadable or (not literal_query and (opts.get("--input") or not fields)):
        leave_for_marc("a GraphQL call whose query can't be read", "may be a merge mutation and can't be "
                       "checked (stdin, $(...) or an unreadable file); pass the query literally")


def check_gh(argv, d, root, env, via_xargs, assigns, raw=""):
    words, repo_opt = strip_repo(list(argv[1:]))
    assigns = dict(assigns)
    for k in ("GH_REPO", "GH_HOST"):
        if k not in assigns and env.get(k) and env[k][0]:
            assigns[k] = env[k][0]
    cmd = [w for w in words if not w.startswith("-")][:2]
    if not os.path.isdir(d):
        d = root or os.getcwd()
    if cmd == ["pr", "merge"]:
        i = words.index("merge")
        opts, pos = gh_options(words[i + 1 :], MERGE_PR_VALUE)
        if "-h" in opts or "--help" in opts or "--disable-auto" in opts:
            return
        if via_xargs:
            leave_for_marc("gh pr merge under xargs", "can't be checked: the PR comes from stdin")
        repo = repo_opt or assigns.get("GH_REPO", "")
        sel = pos[0] if pos else ""
        sel = (expand(sel, env) or [sel])[0]
        gate_pr(sel, repo, d, assigns)
        if "--auto" in opts and not any(opts.get("--match-head-commit", [])):
            raise Blocked("merge-gate", "gh pr merge --auto without --match-head-commit <sha>: a later "
                          "push to the branch could add owner-merge files and merge unchecked. "
                          "Add --match-head-commit <sha> of the head you checked.")
    elif cmd[:1] == ["api"]:
        i = words.index("api")
        opts, pos = gh_options(words[i + 1 :], API_VALUE)
        if not pos:
            return
        endpoint = pos[0]
        fields = opts.get("-f", []) + opts.get("--raw-field", []) + opts.get("-F", []) + opts.get("--field", [])
        method = (opts.get("-X") or opts.get("--method") or [""])[-1].upper()
        if not method:
            method = "POST" if fields or "--input" in opts else "GET"
        if graphql_endpoint(endpoint):
            graphql_gate(opts, d, raw)
            return
        endpoint = re.sub(r"^https?://[^/]+", "", endpoint)
        m = API_MERGE.search(endpoint)
        if not m or method in ("GET", "HEAD"):
            return
        if via_xargs:
            leave_for_marc("gh api merge under xargs", "can't be checked")
        owner, name, num = m.groups()
        repo = "" if owner.startswith(("{", ":")) or name.startswith(("{", ":")) else owner + "/" + name
        host = (opts.get("--hostname") or [""])[-1]
        if repo and host and host != "github.com":
            repo = host + "/" + repo
        num = (expand(num, env) or [num])[0]
        if not num.isdigit():
            leave_for_marc("merging PR %s" % num, "can't be checked: not a PR number")
        gate_pr(num, repo, d, assigns)




def references_path(words, root, d, prefixes, needles, exact=()):
    """First word naming a path under prefixes or equal to one of exact (resolved
    from d), or containing one of needles (inside a string; case-folded on macOS)."""
    for w in words:
        for c in [w] + ([w.split("=", 1)[1]] if "=" in w else []):
            if any(n in (c.lower() if FOLD_CASE else c) for n in needles):
                return c
            if c and not c.startswith("-") and not any(ch.isspace() for ch in c):
                rel = rel_to(root, os.path.join(d, os.path.expanduser(c)))
                if rel and (any(under(rel, p) for p in prefixes)
                            or (rel.lower() if FOLD_CASE else rel) in exact):
                    return c
    return None


def references_goal_path(words, root, d):
    """First word naming bench/ or tests/golden/ (as a path, or inside a string)."""
    return references_path(words, root, d, GOAL_PREFIXES, ("bench/", "tests/golden"))


def check_marker_write(argv, redir, root, d):
    """ticket-marker: out/tickets/ is written only by just done/blocked (ADR 0026)."""
    # out/ itself counts too: replacing it (cp -r, mv, ln -s, tar -C, find out -exec)
    # would swap the markers in from elsewhere.
    hit = references_path(redir, root, d, (MARKER_PREFIX,), (), MARKER_PARENTS)
    prog = os.path.basename(argv[0]) if argv else ""
    if not hit and not (prog == "just" and argv[1:2] in (["done"], ["blocked"])) and prog not in MARKER_READERS:
        # Words that resolve to a path under out/tickets/; for interpreters, also any
        # string naming it (python -c "open('out/tickets/..')"). Not for other
        # commands, so a commit message or a sed pattern that mentions it passes.
        needles = (MARKER_PREFIX,) if INTERPRETER_RE.match(prog) else ()
        hit = references_path(argv[1:], root, d, (MARKER_PREFIX,), needles, MARKER_PARENTS)
    if hit:
        raise Blocked(
            "ticket-marker",
            "'%s' touches out/tickets/, the done-gate markers (ADR 0026). Only `just done <n>` "
            "and `just blocked <n> \"<reason>\"` write them." % hit,
        )


def check_script(cmd, d, root, depth=0, env=None):
    if depth > 4:
        return d
    env = {} if env is None else env
    try:
        tokens = tokenize(cmd)
    except ValueError:
        # Fail closed only when git is involved: bash would likely refuse the
        # command too, and rephrasing costs the agent little.
        if GIT_RE.search(cmd):
            raise Blocked("unparsed", "can't parse this command (unbalanced quotes?), and it "
                          "mentions git or gh; simplify it or split it into separate commands.")
        return d
    goal = goal_active(root)
    for argv, redir in simple_commands(tokens):
        for w in argv + redir:
            for inner in substitutions(w):
                if not CUR_BRANCH_SUBST.fullmatch("$(" + inner + ")"):
                    check_script(inner, d, root, depth + 1, env)
        if argv and all(re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", w) for w in argv):
            for w in argv:
                k, v = w.split("=", 1)
                env[k] = [v]
        if argv[:1] in (["export"], ["declare"], ["typeset"], ["readonly"]):
            for w in argv[1:]:
                if re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", w):
                    k, v = w.split("=", 1)
                    env[k] = [v]
        if len(argv) >= 3 and argv[0] in ("for", "select") and argv[2] == "in":
            env[argv[1]] = argv[3:] or [""]
        full = argv
        argv, via_xargs = strip_prefix(argv)
        assigns = dict(w.split("=", 1) for w in full[: len(full) - len(argv)]
                       if re.match(r"^[A-Za-z_][A-Za-z0-9_]*=", w))
        if goal and not (argv[:1] == ["just"] and argv[1:2] in (["bench"], ["goal-check"])):
            hit = references_goal_path(argv + redir, root, d)
            if hit:
                raise Blocked(
                    "goal",
                    "'%s' touches a path protected while a /goal run is active (%s exists; "
                    "HARNESS §5a). Only `just bench` and `just goal-check` may use bench/ and "
                    "tests/golden/." % (hit, GOAL_MARKER),
                )
        check_marker_write(argv, redir, root, d)
        if not argv:
            continue
        prog = os.path.basename(argv[0])
        if prog in ("cd", "pushd"):
            tgt = argv[1] if len(argv) > 1 else os.path.expanduser("~")
            if tgt != "-":
                d = os.path.join(d, os.path.expanduser(tgt))
        elif prog == "git":
            check_git(argv, d, env, via_xargs)
        elif prog == "gh":
            check_gh(argv, d, root, env, via_xargs, assigns, cmd)
        elif prog in SHELLS:
            for k in range(1, len(argv) - 1):
                if argv[k].startswith("-") and not argv[k].startswith("--") and "c" in argv[k]:
                    check_script(argv[k + 1], d, root, depth + 1, env)
                    break
        elif prog == "eval":
            check_script(" ".join(argv[1:]), d, root, depth + 1, env)
    return d


def check_bash(data):
    cmd = (data.get("tool_input") or {}).get("command") or ""
    cwd = data.get("cwd") or os.getcwd()
    root = repo_root(cwd)
    check_script(cmd, cwd, root)


# ---------------------------------------------------------- tests-only rule

TESTS_PREFIX = "tests"
# Commands whose every non-option argument is written (or removed).
WRITE_ALL = {"tee", "rm", "rmdir", "touch", "mkdir", "chmod", "chown", "truncate", "unlink", "mv"}
# Commands whose last argument (or -t DIR) is the destination.
WRITE_LAST = {"cp", "ln", "install", "rsync"}


def outside_tests(path, d, root):
    """Repo-relative path if path is inside the repo but outside tests/, else None."""
    if not path or path.isdigit() or path == "-" or path.startswith("&") or path.startswith("/dev/"):
        return None
    full = os.path.join(d, os.path.expanduser(path))
    if re.search(r"[$`]", path):
        return None
    rel = rel_to(root, full)
    if rel is None or under(rel, TESTS_PREFIX):
        return None
    return rel or "."


def tests_only_block(rel):
    raise Blocked(
        "tests-only",
        "%s is outside tests/. test-writer may write only under tests/ (and "
        "tests/<name>/fixtures/); report what implementation change is needed in your "
        "hand-off instead." % rel,
    )


def check_tests_edit(data):
    ti = data.get("tool_input") or {}
    path = ti.get("file_path") or ti.get("notebook_path") or ""
    if not path:
        return
    cwd = data.get("cwd") or os.getcwd()
    root = repo_root(cwd)
    if not root:
        return
    rel = outside_tests(path, cwd, root)
    if rel is not None:
        tests_only_block(rel)


def check_tests_script(cmd, d, root, depth=0):
    if depth > 4:
        return d
    try:
        tokens = tokenize(cmd)
    except ValueError:
        return d
    for argv, redir in simple_commands(tokens):
        for w in argv + redir:
            for inner in substitutions(w):
                check_tests_script(inner, d, root, depth + 1)
        for t in redir:
            rel = outside_tests(t, d, root)
            if rel is not None:
                tests_only_block(rel)
        argv, _ = strip_prefix(argv)
        if not argv:
            continue
        prog = os.path.basename(argv[0])
        args = argv[1:]
        if prog in ("cd", "pushd"):
            tgt = args[0] if args else os.path.expanduser("~")
            if tgt != "-":
                d = os.path.join(d, os.path.expanduser(tgt))
            continue
        if prog in SHELLS:
            for k in range(1, len(argv) - 1):
                if argv[k].startswith("-") and not argv[k].startswith("--") and "c" in argv[k]:
                    check_tests_script(argv[k + 1], d, root, depth + 1)
                    break
            continue
        if prog == "eval":
            check_tests_script(" ".join(args), d, root, depth + 1)
            continue
        targets = []
        plain = [a for a in args if not a.startswith("-")]
        if prog in WRITE_ALL:
            targets = plain
        elif prog in WRITE_LAST:
            tdir = [args[i + 1] for i, a in enumerate(args[:-1]) if a in ("-t", "--target-directory")]
            targets = tdir or plain[-1:]
        elif prog in ("sed", "perl", "ruby") and any(
                a.startswith("-i") or (a.startswith("-") and not a.startswith("--") and "i" in a[1:] and prog == "sed")
                for a in args):
            targets = plain[1:] if plain else []
        elif prog == "dd":
            targets = [a[3:] for a in args if a.startswith("of=")]
        for t in targets:
            rel = outside_tests(t, d, root)
            if rel is not None:
                tests_only_block(rel)
    return d


def check_tests_only(data):
    tool = data.get("tool_name", "")
    if tool == "Bash":
        cwd = data.get("cwd") or os.getcwd()
        root = repo_root(cwd)
        if root:
            check_tests_script((data.get("tool_input") or {}).get("command") or "", cwd, root)
    else:
        check_tests_edit(data)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        data = json.load(sys.stdin)
        if mode == "edit":
            check_edit(data)
        elif mode == "bash":
            check_bash(data)
        elif mode == "tests-only":
            check_tests_only(data)
    except Blocked as b:
        sys.stderr.write("BLOCKED by .claude/hooks (%s): %s\n" % (b.rule, b.msg))
        return 2
    except Exception as e:  # fail open; CI is the backstop
        sys.stderr.write("guard.py: internal error, allowing: %r\n" % (e,))
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
