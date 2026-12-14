#!/usr/bin/env python3
"""Automatic friction and token capture for morns (ADR 0024 item 3; HARNESS §8.1, §1).

Usage: capture.py failure|subagent   (hook input JSON on stdin)
Always exits 0 and prints nothing: capture must never get in an agent's way, so
any error is swallowed (the agent can still log by hand with `just friction`).

failure  (PostToolUseFailure, matcher Bash): appends a `kind: command-failed`
         entry file under docs/harness/friction/ of the repo the command ran in,
         through scripts/harness_log.py (so it is schema-checked and gets an id).
         The ticket comes from $MORNS_TICKET or a ticket/<n>-... branch; with
         neither (e.g. the coordinator on main) nothing is written. Skipped as
         noise: interrupts; exit 1 from search/compare commands (grep, rg, test,
         diff, cmp, ...); build/test iteration (just test|why|check|build, ctest,
         make, ninja, cmake --build, pytest), whose failures are usually the code
         under work; and a command already logged as command-failed for the
         ticket. cause/fix say "not triaged": the agent rewrites or deletes the
         entry before committing.
subagent (SubagentStop): sums the usage fields of the subagent's transcript
         (agent_transcript_path, else transcript_path), counting each API message
         id once (a streamed message repeats its usage per content block; the last
         copy wins), and appends a ledger-schema-valid draft
         {ticket, time, outcome: "other", tokens, notes, extra} to
         out/harness/ledger-drafts.jsonl in the hook's repo (gitignored). tokens =
         input + output + cache creation + cache read. The ticket is the last
         ticket/<n>-... gitBranch recorded in the transcript, else $MORNS_TICKET,
         else "unticketed". The coordinator copies tokens into `just ledger`.

Known limits: the transcript is written asynchronously and may lag by the last
message; a failed command's text is logged verbatim (don't put secrets on a
command line). Python 3.9 stdlib only.
"""
import datetime
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir
import guard  # noqa: E402  (repo_root, tokenizer)

NOISE_ON_EXIT_1 = {"grep", "egrep", "fgrep", "rg", "ag", "test", "[", "[[", "diff", "cmp", "false",
                   "pgrep", "which", "command", "type"}
ITERATION = {"ctest", "make", "ninja", "pytest"}
ITERATION_JUST = {"test", "why", "check", "build"}
DRAFTS = os.path.join("out", "harness", "ledger-drafts.jsonl")
USAGE_KEYS = ("input_tokens", "output_tokens", "cache_creation_input_tokens", "cache_read_input_tokens")


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def programs(cmd):
    """(prog, args) of each simple command, prefixes (env, sudo, VAR=) dropped."""
    try:
        tokens = guard.tokenize(cmd)
    except ValueError:
        return []
    out = []
    for argv, _ in guard.simple_commands(tokens):
        argv, _ = guard.strip_prefix(argv)
        if argv:
            out.append((os.path.basename(argv[0]), argv[1:]))
    return out


def is_noise(cmd, code):
    for prog, args in programs(cmd):
        if prog in ITERATION or (prog == "just" and args[:1] and args[0] in ITERATION_JUST):
            return True
        if prog == "cmake" and "--build" in args:
            return True
        if code == 1 and prog in NOISE_ON_EXIT_1:
            return True
    return False


def clip(s, n):
    s = " ".join(s.split())
    return s if len(s) <= n else s[: n - 3] + "..."


def already_logged(directory, what_prefix):
    try:
        names = os.listdir(directory)
    except OSError:
        return False
    for name in names:
        if not name.endswith(".json"):
            continue
        try:
            with open(os.path.join(directory, name), encoding="utf-8") as f:
                e = json.load(f)
        except (OSError, ValueError):
            continue
        if isinstance(e, dict) and e.get("kind") == "command-failed" \
                and e.get("what", "").startswith(what_prefix):
            return True
    return False


def on_failure(data):
    if data.get("tool_name") != "Bash" or data.get("is_interrupt"):
        return
    cmd = ((data.get("tool_input") or {}).get("command") or "").strip()
    if not cmd:
        return
    err = (data.get("error") or "").strip()
    lines = [x for x in err.splitlines() if x.strip()]
    m = re.match(r"^Exit code (\d+)", lines[0]) if lines else None
    code = int(m.group(1)) if m else None
    if is_noise(cmd, code):
        return
    root = guard.repo_root(data.get("cwd") or os.getcwd())
    tool = os.path.join(root, "scripts", "harness_log.py") if root else ""
    if not tool or not os.path.isfile(tool):
        return
    head = "`%s` failed" % clip(cmd, 200)
    if already_logged(os.path.join(root, "docs", "harness", "friction"), head):
        return
    detail = "; ".join(clip(x, 200) for x in lines[:2]) or "no error text"
    ms = data.get("duration_ms")
    cost = ("%.0fs run; retry cost unknown" % (ms / 1000.0)) if isinstance(ms, (int, float)) else "unknown"
    subprocess.run(
        [sys.executable, "-I", tool, "friction", "--kind", "command-failed",
         "--what", "%s: %s" % (head, detail), "--cost", cost,
         "--cause", "not triaged (auto-captured by the PostToolUseFailure hook)",
         "--fix", "triage: rewrite cause/fix, or delete this entry if the failure was the code under work",
         "--notes", "auto: .claude/hooks/capture.py"],
        cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        timeout=20,
    )


def ticket_of(branch):
    m = re.match(r"^ticket/([0-9]+)-", branch or "")
    return int(m.group(1)) if m else None


def on_subagent(data):
    path = data.get("agent_transcript_path") or data.get("transcript_path") or ""
    path = os.path.expanduser(path)
    if not os.path.isfile(path):
        return
    usage, ticket = {}, None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            try:
                e = json.loads(line)
            except ValueError:
                continue
            if not isinstance(e, dict) or e.get("type") != "assistant":
                continue
            ticket = ticket_of(e.get("gitBranch")) or ticket
            msg = e.get("message") or {}
            u = msg.get("usage")
            if isinstance(u, dict):
                usage[msg.get("id") or e.get("uuid") or len(usage)] = u
    if not usage:
        return
    sums = {k: sum(int(u.get(k) or 0) for u in usage.values()) for k in USAGE_KEYS}
    env_t = os.environ.get("MORNS_TICKET", "")
    if ticket is None:
        ticket = int(env_t) if env_t.isdigit() else (env_t if re.match(r"^[a-z][a-z0-9-]*$", env_t) else "unticketed")
    root = guard.repo_root(data.get("cwd") or os.getcwd())
    if not root:
        return
    extra = dict(sums, messages=len(usage), agent_id=data.get("agent_id", ""),
                 agent_type=data.get("agent_type", ""), transcript=path)
    entry = {
        "ticket": ticket, "time": now(), "outcome": "other", "tokens": sum(sums.values()),
        "notes": "draft from the SubagentStop hook (token capture); copy tokens into the "
                 "ticket's `just ledger` entry",
        "extra": extra,
    }
    out = os.path.join(root, DRAFTS)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "a", encoding="utf-8") as f:
        f.write(json.dumps(entry, ensure_ascii=False) + "\n")


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        data = json.load(sys.stdin)
        if mode == "failure":
            on_failure(data)
        elif mode == "subagent":
            on_subagent(data)
    except Exception:  # never block or disturb the agent
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
