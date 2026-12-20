"""morns compat harness v0 (ticket #124, DESIGN §9.3, ADR 0034).

Runs each catalog repo's entry script in the headless engine, in its own
sandboxed scratch root, with a fixed input sequence, and writes compat-report.json.

    just compat [--set all|no-engine|fixtures] [--min-pass N] [--report PATH]
                [--repos KEY,KEY] [--jobs N] [--artifacts DIR] [--engine BIN]
    just compat --write-lock [--lock-until ISO8601]   # re-pin catalog.lock (needs gh)

Sets: `all` (every tools/survey/scan.json row), `no-engine` (rows with empty
`engines`), `fixtures` (tests/compat_harness/fixtures/, offline). Catalog repos
are fetched at the commit catalog.lock pins (with submodules) into
~/.cache/morns/catalog/<owner>__<repo>/; a cache dir at any other commit is
fetched again. community.json (project names) comes from the pin there too.

Before a run: a repo shipping ELF (other than cjson.so) or .scx binaries is N/A `tier3-binary`; one
with no script under the norns SELECT rule is N/A `mod-only` (it has
lib/mod.lua) or `no-script`. Otherwise its files (minus .git and any symlink
that is absolute or leaves the repo) go to <scratch>/root/dust/code/<name>/ and
`morns-engine --headless --grid --inputs tests/inputs/compat-default.json`
runs under sandbox-exec (no network, no reads of credential dirs under
$HOME, writes only to the scratch dir and the repo's artifacts dir) with an
allowlisted environment. Then:
  pass          init done within 10 s, ran to init + duration, no Lua error,
                final screen >= 16 lit pixels
  crash         exit on a signal (or 128+sig)
  init-timeout  no `init done` within 10 s (killed at 10 s)
  hang          still running at the 30 s wall limit after init done (killed)
  missing-tool  a compat `missing-tool` record or a `command not found` line,
                when the run otherwise fails
  lua-error     the first Lua error (### SCRIPT ERROR, `lua: `, a load error)
  early-exit    the engine exited (any code) before init + duration
  blank-screen  screen-final.png has < 16 lit pixels
N/A after a run: engine-unavailable (a compat record for a whole engine),
tier3-installer (the run fetches SuperCollider UGens or other Linux binaries:
scinstaller, a wget/curl of a plugin bundle or .so/.scx, or a loaded repo
file that downloads a *_scsynth.so/.scx) and needs-hardware (a nil index/call
on a norns device: see rules); the run's own outcome stays in `observed`.

pass_rate = 100 * pass / (pass + fail), N/A excluded (Decision #135): of the
repos the scan flags crow/midi/hid, only those that fail on a device are
excluded (rule "runtime"). Also reported: pass_rate_all_flagged_counted
(needs-hardware rows count as failures), pass_rate_adr_literal (ADR 0034
read literally: every crow/midi/hid-flagged repo excluded, pass or fail) and
pass_rate_engine_unavailable_counted (engine-unavailable rows count as fails).
Exit 0 iff every selected repo has a row, at least one row counts, and the
unrounded pass_rate >= --min-pass; 1 otherwise; 2 on a usage or setup error.
Python 3 stdlib only; run with python3 -I.
"""

import argparse
import concurrent.futures
import datetime
import json
import os
import pwd
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
INIT_LIMIT_S = 10.0  # init done within this many wall seconds of the start
WALL_LIMIT_S = 30.0  # init limit + 10 s inputs + 10 s margin, then SIGKILL
MIN_LIT = 16  # lit pixels on the final screen (as #123)
FORMAT = "morns-compat-report/1"
INIT_DONE = "morns-engine: init done "
SANDBOX_EXEC = "/usr/bin/sandbox-exec"
LOCK = os.path.join(HERE, "catalog.lock")
LOCK_UNTIL = "2026-12-14T00:00:00Z"  # the survey that wrote scan.json ran 2026-12-13

# --- the SELECT rule -------------------------------------------------------

_DEFINES_INIT = re.compile(r"^\s*(function\s+init\s*\(|init\s*=\s*function\b)", re.M)


def select_entry(repo_dir, name):
    """The norns SELECT rule: <name>/<name>.lua if it exists, else the
    alphabetically first top-level *.lua that defines init. None if neither."""
    if os.path.isfile(os.path.join(repo_dir, name + ".lua")):
        return name + ".lua"
    for f in sorted(os.listdir(repo_dir)):
        p = os.path.join(repo_dir, f)
        if not f.endswith(".lua") or not os.path.isfile(p):
            continue
        with open(p, encoding="utf-8", errors="replace") as fh:
            if _DEFINES_INIT.search(fh.read()):
                return f
    return None


def repo_key(url):
    """<owner>__<repo>, the survey's directory naming (its sed: drop the
    github prefix and a trailing .git, then every / becomes __)."""
    u = url.strip().replace("https://github.com/", "", 1)
    if u.endswith(".git"):
        u = u[:-4]
    return u.replace("/", "__")


def binaries(repo_dir):
    """Tier 3 (DESIGN §8): files that are ELF binaries or named *.scx,
    relative to repo_dir, sorted. .git, symlinks and cjson.so are skipped."""
    found = []
    for dp, dns, fns in os.walk(repo_dir):
        dns[:] = [d for d in dns if d != ".git"]
        for f in fns:
            p = os.path.join(dp, f)
            if os.path.islink(p):
                continue
            rel = os.path.relpath(p, repo_dir)
            if f == "cjson.so":  # lua-cjson: morns bundles a macOS build (DESIGN §5.13)
                continue
            if f.endswith(".scx"):
                found.append(rel)
                continue
            try:
                with open(p, "rb") as fh:
                    if fh.read(4) == b"\x7fELF":
                        found.append(rel)
            except OSError:
                pass
    return sorted(found)


def scan_binaries(scan, repo_dir):
    """The scan.json fallback for binaries() when the repo on disk has none
    (the survey may have seen another commit): its elf/scx counts minus the
    cjson.so files on disk, which the survey counted as both (DESIGN §5.13).
    [] if nothing is left, else one descriptive entry."""
    scan = scan or {}
    cjson = 0
    for dp, dns, fns in os.walk(repo_dir):
        dns[:] = [d for d in dns if d != ".git"]
        cjson += fns.count("cjson.so")
    elf, scx = max(0, scan.get("elf", 0) - cjson), max(0, scan.get("scx", 0) - cjson)
    if not (elf or scx):
        return []
    return ["(scan.json: elf %d, scx %d, cjson.so %d)" % (scan.get("elf", 0), scan.get("scx", 0), cjson)]


def is_mod(repo_dir):
    return os.path.isfile(os.path.join(repo_dir, "lib", "mod.lua"))


def safe_copy(src, dst):
    """Copies src to dst without .git. Keeps a symlink only if it is relative
    and resolves inside src; returns the dropped ones (relative paths)."""
    root = os.path.realpath(src)
    dropped = []

    def ignore(d, names):
        skip = [n for n in names if n == ".git"]
        for n in names:
            p = os.path.join(d, n)
            if not os.path.islink(p):
                continue
            real = os.path.realpath(p)
            if os.path.isabs(os.readlink(p)) or not (real == root or real.startswith(root + os.sep)):
                skip.append(n)
                dropped.append(os.path.relpath(p, src))
        return skip

    shutil.copytree(src, dst, symlinks=True, ignore=ignore)
    return sorted(dropped)


def engine_env(home, tmp):
    """The engine's whole environment: an allowlist, so no tokens or CI
    variables reach scripts or their shell commands."""
    user = os.environ.get("USER") or "morns"
    return {
        "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
        "HOME": home,
        "TMPDIR": tmp.rstrip("/") + "/",
        "LANG": "en_US.UTF-8",
        "USER": user,
        "LOGNAME": user,
    }


# Credential and personal locations under a home dir that scripts may not read.
SECRET_DIRS = (".config", ".ssh", "Library", ".codex", ".local/share", ".local/state", ".aws", ".gnupg",
               ".netrc", ".git-credentials", ".docker", ".kube", ".claude", ".claude.json", ".npmrc",
               ".pypirc", ".colima", ".gitconfig", ".zsh_history", ".bash_history")


def denied_reads(homes):
    """SECRET_DIRS below each home (deduplicated, in order)."""
    out = []
    for h in homes:
        for d in SECRET_DIRS:
            p = os.path.join(h, d)
            if p not in out:
                out.append(p)
    return out


def sandbox_profile(writable, unreadable=()):
    """A sandbox-exec profile: no network at all (the headless engine opens no
    sockets; its IPC is POSIX shm), no reads below `unreadable`, writes only
    below `writable` (real paths) and to the usual /dev nodes."""

    def q(p):
        return '"%s"' % p.replace("\\", "\\\\").replace('"', '\\"')

    allow = " ".join("(subpath %s)" % q(p) for p in writable)
    prof = "(version 1)\n(allow default)\n(deny network*)\n"
    if unreadable:
        prof += "(deny file-read* %s)\n" % " ".join("(subpath %s)" % q(p) for p in unreadable)
    return prof + (
        "(deny file-write*)\n"
        "(allow file-write* %s (literal \"/dev/null\") (literal \"/dev/zero\") (literal \"/dev/tty\")"
        ' (literal "/dev/dtracehelper") (subpath "/dev/fd"))\n' % allow
    )


# --- detection -------------------------------------------------------------

_LOAD_ERR = re.compile(r"^\S+\.lua:\d+: ")
_NOT_FOUND = re.compile(r"([^\s:]+): command not found")
_AUDIO_STOP = re.compile(r"audio stop: frames=(\d+)")
# A failure caused by absent hardware: a nil index or call (or an error inside
# norns' own crow/midi/hid modules) whose message names a device field or
# global, or whose source line uses the norns device API.
_NIL = re.compile(r"attempt to (index|call) a nil value")
_DEVICE_NAME = re.compile(r"\((field|global|upvalue|local) '(device|devices|crow|midi|hid)'\)")
_DEVICE_API = re.compile(r"\b(crow\.|(midi|hid)\.(devices|vports|connect)\b|\.device\b)")
_DEVICE_CORE = re.compile(r"/lua/core/(crow|midi|hid)[\w/]*\.lua:\d+: ")
_ERR_AT = re.compile(r"/dust/code/([^/\s]+)/(\S+\.lua):(\d+): ")


def device_failure(first_error, source_line=None):
    e = first_error or ""
    if _DEVICE_CORE.search(e):
        return True
    message = re.split(r"\S+\.lua:\d+: ", e)[-1]
    if not _NIL.search(message):
        return False
    return bool(_DEVICE_NAME.search(message) or (source_line and _DEVICE_API.search(source_line)))


# A runtime Tier 3 installer: the script fetches compiled SuperCollider UGens
# (or another Linux-only binary) when it runs, so it cannot work on macOS
# whatever morns does. Evidence from the run, not from a missing wget alone.
_DOWNLOAD = re.compile(r"\b(?:wget|curl)\b[^\n]*?(https?://\S+)")
_BINARY_ASSET = re.compile(r"(?i)(\.so\b|\.scx\b|_scsynth|raspberry ?pi|aarch64|armv7|plugins?|ugens?)")
_SCINSTALLER = re.compile(r"^including (\S*/scinstaller\.lua)\s*$", re.M)
_INCLUDED = re.compile(r"^(?:including|# script load:) \S*/dust/code/([^/\s]+)/(\S+\.lua)\s*$", re.M)
_DOWNLOAD_CMD = re.compile(r"\b(?:wget|curl)\b")
_SC_BINARY_NAME = re.compile(r"_scsynth\.so\b|\.scx\b")


def runtime_installer(stdout, compat, repo_dir=None, name=None):
    """Why this run is a runtime Tier 3 installer, or None: a shell command
    downloads a plugin bundle or .so/.scx (wget or curl of a URL that names
    one); the run includes scinstaller; or a repo Lua file the run loaded has
    a wget/curl command and a *_scsynth.so or .scx name (an installer that
    waits for a key or for wifi)."""
    for r in compat:
        if r.get("category") != "shell":
            continue
        m = _DOWNLOAD.search(r.get("detail", ""))
        if m and _BINARY_ASSET.search(m.group(1)):
            return "downloads " + m.group(1)
    m = _SCINSTALLER.search(stdout or "")
    if m:
        return "scinstaller: " + m.group(1)
    if repo_dir and name:
        root = os.path.realpath(repo_dir)
        for repo, rel in _INCLUDED.findall(stdout or ""):
            if repo != name:
                continue
            path = os.path.realpath(os.path.join(repo_dir, rel))
            if not path.startswith(root + os.sep):
                continue
            text = _read(path)
            if _DOWNLOAD_CMD.search(text) and _SC_BINARY_NAME.search(text):
                return "installer in %s (downloads %s)" % (rel, _SC_BINARY_NAME.search(text).group(0))
    return None


def error_source_line(first_error, repo_dir, name):
    """The repo's source line an error points at (<name>/<file>.lua:<n>), or None."""
    m = _ERR_AT.search(first_error or "")
    if not m or m.group(1) != name:
        return None
    path = os.path.join(repo_dir, m.group(2))
    if not os.path.realpath(path).startswith(os.path.realpath(repo_dir) + os.sep):
        return None
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return None
    n = int(m.group(3))
    return lines[n - 1] if 0 < n <= len(lines) else None


def lua_error(stdout, stderr):
    """The first Lua error: a norns.try ### SCRIPT ERROR on stdout (with the
    message line after it), else the first `lua: ` or `<file>.lua:<n>: ` line
    on stderr. None if there is none."""
    lines = stdout.splitlines()
    for i, line in enumerate(lines):
        if line.startswith("### SCRIPT ERROR"):
            what = line[len("### SCRIPT ERROR") :].lstrip(": ").strip()
            msg = next((m.strip() for m in lines[i + 1 :] if m.strip()), "")
            return "%s: %s" % (what, msg) if what and msg else (what or msg)
    for line in stderr.splitlines():
        if line.startswith("lua: "):
            return line[5:].strip()
        if _LOAD_ERR.match(line):
            return line.strip()
    return None


def missing_tools(stderr, compat):
    tools = [r.get("detail", "") for r in compat if r.get("category") == "missing-tool"]
    tools += _NOT_FOUND.findall(stderr)
    seen = []
    for t in tools:
        if t not in seen:
            seen.append(t)
    return seen


def classify(run):
    """(result, category, first_error) of a finished run: a dict with rc (None
    if killed), killed, init_done_s, stdout, stderr, compat (records), lit,
    frames (the audio loop's count at stop) and want_frames (init + duration)."""
    rc, killed, done = run["rc"], run["killed"], run["init_done_s"]
    err = lua_error(run["stdout"], run["stderr"])
    if not killed and rc is not None and (rc < 0 or rc >= 128):
        sig = -rc if rc < 0 else rc - 128
        try:
            name = signal.Signals(sig).name
        except ValueError:
            name = "signal %d" % sig
        return "fail", "crash", "exit %d (%s)%s" % (rc, name, ": " + err if err else "")
    if killed:
        if done is None:
            return "fail", "init-timeout", "no init done within %g s" % INIT_LIMIT_S
        return "fail", "hang", "still running %g s after the start; killed" % WALL_LIMIT_S
    frames, want = run["frames"], run["want_frames"]
    reached = done is not None and frames is not None and want is not None and frames >= want
    slow = done is not None and done > INIT_LIMIT_S
    tools = missing_tools(run["stderr"], run["compat"])
    if tools and (err or not reached or slow or run["lit"] < MIN_LIT):
        return "fail", "missing-tool", err or "missing tool: " + ", ".join(tools)
    if err:
        return "fail", "lua-error", err
    if not reached:
        return "fail", "early-exit", "exit %s %s, at frame %s of %s" % (
            rc, "after init" if done is not None else "before init done", frames, want)
    if slow:
        return "fail", "init-timeout", "no init done within %g s" % INIT_LIMIT_S
    if run["lit"] < MIN_LIT:
        return "fail", "blank-screen", "final screen has %d lit pixels, want >= %d" % (run["lit"], MIN_LIT)
    return "pass", None, None


def na_row(repo, category, first_error):
    return {"repo": repo, "script": None, "result": "na", "category": category, "first_error": first_error}


def finish_row(repo, script, classification, compat, source_line=None, installer=None):
    """The report row of a run: its classification, or N/A (engine-unavailable,
    tier3-installer: `installer` is runtime_installer()'s reason, needs-hardware)
    with the run kept in `observed`."""
    row = {"repo": repo, "script": script}
    result, category, first_error = classification
    engines = [r.get("detail", "") for r in compat
               if r.get("category") == "engine-unavailable" and "." not in r.get("detail", "")]
    if engines:
        row.update(result="na", category="engine-unavailable", first_error="engine " + ", ".join(engines))
    elif installer:
        row.update(result="na", category="tier3-installer", first_error=installer)
    elif result == "fail" and device_failure(first_error, source_line):
        row.update(result="na", category="needs-hardware", first_error=first_error)
    else:
        row.update(result=result, category=category, first_error=first_error)
        return row
    row["observed"] = {"result": result, "category": category}
    return row


def lit_pixels(path):
    """Pixels at level >= 1 (of 0-15) in an 8-bit PNG; 0 if unreadable."""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return 0
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return 0
    pos, idat, ihdr = 8, b"", None
    while pos + 8 <= len(data):
        (n,) = struct.unpack(">I", data[pos : pos + 4])
        kind, body = data[pos + 4 : pos + 8], data[pos + 8 : pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if ihdr is None:
        return 0
    w, h, depth, ctype, _, _, interlace = ihdr
    ch = {0: 1, 2: 3, 4: 2, 6: 4}.get(ctype)
    if depth != 8 or ch is None or interlace:
        return 0
    raw = zlib.decompress(idat)
    stride = w * ch
    prev = bytearray(stride)
    lit = 0
    for y in range(h):
        ft = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - ch] if i >= ch else 0
            b = prev[i]
            c = prev[i - ch] if i >= ch else 0
            if ft == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ft == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ft == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        prev = line
        for x in range(w):
            px = line[x * ch : (x + 1) * ch]
            gray = px[0] if ch in (1, 2) else (px[0] + px[1] + px[2]) / 3.0
            alpha = px[-1] if ch in (2, 4) else 255
            if int(round(gray * alpha / 255.0 * 15 / 255.0)) > 0:
                lit += 1
    return lit


# --- totals ----------------------------------------------------------------


def _rate(p, n):
    return 100.0 * p / n if n else 0.0


def pass_rate(rows):
    """Percent passing over pass + fail rows (N/A excluded), unrounded."""
    p = sum(1 for r in rows if r["result"] == "pass")
    return _rate(p, p + sum(1 for r in rows if r["result"] == "fail"))


def pass_rate_all_flagged_counted(rows):
    """pass_rate with needs-hardware rows counted as failures."""
    p = sum(1 for r in rows if r["result"] == "pass")
    n = sum(1 for r in rows if r["result"] in ("pass", "fail") or r["category"] == "needs-hardware")
    return _rate(p, n)


HW_FLAGS = ("crow", "hid", "midi")  # scan flags ADR 0034 names


def pass_rate_adr_literal(rows):
    """ADR 0034 read literally: every repo the scan flags crow/midi/hid is
    excluded (pass or fail), as are N/A rows."""
    keep = [r for r in rows if not r.get("hw_flags")]
    return pass_rate(keep)


def pass_rate_engine_unavailable_counted(rows):
    """pass_rate with engine-unavailable rows counted as failures."""
    p = sum(1 for r in rows if r["result"] == "pass")
    n = sum(1 for r in rows if r["result"] in ("pass", "fail") or r["category"] == "engine-unavailable")
    return _rate(p, n)


def exit_code(rows, selected, min_pass):
    have = set(r["repo"] for r in rows)
    if any(s not in have for s in selected):
        return 1
    if not any(r["result"] in ("pass", "fail") for r in rows):
        return 1  # nothing counted: no rate to compare
    return 0 if pass_rate(rows) >= min_pass else 1


# --- running ---------------------------------------------------------------


def _read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def run_engine(engine, root, script_path, out_dir, inputs, duration_frames, log_dir, scratch):
    """Runs one script under sandbox-exec; returns the run dict classify() takes."""
    os.makedirs(out_dir, exist_ok=True)
    out_path, err_path = os.path.join(log_dir, "stdout.txt"), os.path.join(log_dir, "stderr.txt")
    tmp = os.path.join(scratch, "tmp")
    os.makedirs(tmp, exist_ok=True)
    homes = [os.path.realpath(h) for h in (os.path.expanduser("~"), pwd.getpwuid(os.getuid()).pw_dir)]
    profile = sandbox_profile([os.path.realpath(scratch), os.path.realpath(log_dir)], denied_reads(homes))
    cmd = [SANDBOX_EXEC, "-p", profile, engine, "--headless", "--root", root, "--script", script_path,
           "--out", out_dir, "--grid", "--inputs", inputs]
    start = time.monotonic()
    done = [None]
    with open(out_path, "w") as out_f, open(err_path, "w") as err_f:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=err_f,
                             start_new_session=True, cwd=root, env=engine_env(root, tmp))

        def read():
            for raw in iter(p.stdout.readline, b""):
                line = raw.decode("utf-8", "replace")
                if done[0] is None and line.startswith(INIT_DONE):
                    done[0] = time.monotonic() - start
                out_f.write(line)

        t = threading.Thread(target=read, daemon=True)
        t.start()
        killed = False
        while p.poll() is None:
            now = time.monotonic() - start
            if (done[0] is None and now > INIT_LIMIT_S) or now > WALL_LIMIT_S:
                killed = True
                try:
                    os.killpg(p.pid, signal.SIGKILL)
                except OSError:
                    pass
                p.wait()
                break
            time.sleep(0.05)
        t.join(5)
    # Children (shell commands) may outlive the engine: clear the group.
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except OSError:
        pass
    stderr = _read(err_path)
    compat = []
    for line in _read(os.path.join(out_dir, "compat.jsonl")).splitlines():
        try:
            compat.append(json.loads(line))
        except ValueError:
            pass
    stops = _AUDIO_STOP.findall(stderr)
    try:
        init_frame = json.loads(_read(os.path.join(out_dir, "run.json")))["init_frame"]
    except (ValueError, KeyError, TypeError):
        init_frame = None
    return {
        "rc": None if killed else p.returncode,
        "killed": killed,
        "init_done_s": done[0],
        "stdout": _read(out_path),
        "stderr": stderr,
        "compat": compat,
        "lit": lit_pixels(os.path.join(out_dir, "screen-final.png")),
        "frames": int(stops[-1]) if stops else None,
        "want_frames": None if init_frame is None else init_frame + duration_frames,
        "seconds": round(time.monotonic() - start, 2),
    }


def run_repo(entry, engine, inputs, duration_frames, artifacts):
    """entry: {key, name, dir, commit, scan}. Returns the report row."""
    key, name, src = entry["key"], entry["name"], entry["dir"]
    art = os.path.join(artifacts, key)
    shutil.rmtree(art, ignore_errors=True)
    os.makedirs(art)
    bins = binaries(src)
    scan = entry.get("scan") or {}
    if not bins:
        bins = scan_binaries(scan, src)
    script = None if bins else select_entry(src, name)
    if bins:
        row = na_row(key, "tier3-binary", "ships binaries: " + ", ".join(bins[:5]))
        row["binaries"] = bins
    elif script is None:
        row = na_row(key, "mod-only" if is_mod(src) else "no-script", None)
    else:
        scratch = os.path.realpath(tempfile.mkdtemp(prefix="morns-compat."))
        try:
            root = os.path.join(scratch, "root")
            for d in ("data", "audio"):
                os.makedirs(os.path.join(root, "dust", d))
            dst = os.path.join(root, "dust", "code", name)
            dropped = safe_copy(src, dst)
            run = run_engine(engine, root, os.path.join(dst, script), os.path.join(art, "out"), inputs,
                             duration_frames, art, scratch)
        finally:
            shutil.rmtree(scratch, ignore_errors=True)
        cls = classify(run)
        row = finish_row(key, script, cls, run["compat"], error_source_line(cls[2], src, name),
                         runtime_installer(run["stdout"], run["compat"], src, name))
        row["init_s"] = None if run["init_done_s"] is None else round(run["init_done_s"], 2)
        row["seconds"] = run["seconds"]
        if dropped:
            row["dropped_symlinks"] = dropped
    row["commit"] = entry.get("commit")
    hw = sorted(set(scan.get("flags") or ()) & set(HW_FLAGS))
    if hw:
        row["hw_flags"] = hw
    return row


# --- catalog ---------------------------------------------------------------


def read_lock(path=LOCK):
    """{"community": {url, sha, date}, "repos": {key: (url, sha)}}."""
    lock = {"community": None, "repos": {}}
    with open(path) as f:
        for line in f:
            parts = line.split()
            if parts and parts[0] == "community":
                lock["community"] = {"url": parts[1], "sha": parts[2], "date": parts[3]}
            elif parts and parts[0] == "repo":
                lock["repos"][parts[1]] = (parts[2], parts[3])
    if lock["community"] is None:
        raise SystemExit("compat: catalog.lock has no community line")
    return lock


def cache_dir():
    base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "morns", "catalog")


def community(pin):
    """community.json at the pin, cached per SHA."""
    path = os.path.join(cache_dir(), "community-%s.json" % pin["sha"])
    if not os.path.isfile(path):
        os.makedirs(cache_dir(), exist_ok=True)
        slug = re.sub(r"^https://github\.com/", "", pin["url"]).rstrip("/")
        url = "https://raw.githubusercontent.com/%s/%s/community.json" % (slug, pin["sha"])
        with urllib.request.urlopen(url, timeout=60) as r:
            data = r.read()
        json.loads(data)  # valid before it is cached
        tmp = path + ".part%d" % os.getpid()
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, path)
    with open(path) as f:
        return json.load(f)["entries"]


def _git(args, cwd, timeout=300):
    p = subprocess.run(["git"] + args, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, timeout=timeout, env=dict(os.environ, GIT_TERMINAL_PROMPT="0"))
    out = [l for l in p.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
    return p.returncode, (out[-1].strip() if out else "")


def head(d):
    if not os.path.exists(os.path.join(d, ".git")):
        return None
    p = subprocess.run(["git", "-C", d, "rev-parse", "HEAD"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    if p.returncode != 0:
        return None
    return p.stdout.decode().strip() or None


def _at_pin(d, sha):
    if head(d) != sha:
        return False
    if not os.path.isfile(os.path.join(d, ".gitmodules")):
        return True
    p = subprocess.run(["git", "-C", d, "submodule", "status", "--recursive"], stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL)
    return p.returncode == 0 and not any(l[:1] in (b"-", b"+", b"U") for l in p.stdout.splitlines())


def fetch(url, sha, dst):
    """dst holds url at commit sha, with submodules. A cache dir at another
    commit is fetched again. Returns an error string, or None."""
    try:
        if os.path.isdir(dst):
            if _at_pin(dst, sha):
                return None
            shutil.rmtree(dst)
        part = tempfile.mkdtemp(prefix=".fetch.", dir=os.path.dirname(dst))
        try:
            for step in (["init", "-q"], ["fetch", "-q", "--depth", "1", url, sha], ["checkout", "-q", "FETCH_HEAD"]):
                rc, last = _git(step, part)
                if rc:
                    return "git %s failed: %s" % (step[0], last)
            if os.path.isfile(os.path.join(part, ".gitmodules")):
                rc, last = _git(["submodule", "update", "-q", "--init", "--recursive", "--depth", "1"], part)
                if rc:  # a submodule commit that is not a branch tip
                    rc, last = _git(["submodule", "update", "-q", "--init", "--recursive"], part)
                if rc:
                    return "git submodule update failed: %s" % last
            if head(part) != sha:
                return "checked out %s, want %s" % (head(part), sha)
            try:
                os.rename(part, dst)
            except OSError:
                if not _at_pin(dst, sha):  # else another run won the race
                    raise
        finally:
            shutil.rmtree(part, ignore_errors=True)
    except (OSError, subprocess.TimeoutExpired) as e:
        return "fetch failed: %s" % e
    return None


def write_lock(until):
    """Re-pins every scan.json repo to its default branch's last commit before
    `until` (gh api), keeping the community line."""
    lock = read_lock()
    with open(os.path.join(REPO, "tools", "survey", "scan.json")) as f:
        scan = json.load(f)
    urls = {repo_key(e["project_url"]): e["project_url"] for e in community(lock["community"])}

    def sha_of(k):
        slug = urls[k].replace("https://github.com/", "", 1).rstrip("/")
        slug = slug[:-4] if slug.endswith(".git") else slug
        p = subprocess.run(["gh", "api", "repos/%s/commits?until=%s&per_page=1" % (slug, until), "-q", ".[0].sha"],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        return k, p.stdout.decode().strip()

    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as ex:
        shas = dict(ex.map(sha_of, sorted(k for k in scan if k in urls)))
    bad = sorted(k for k in scan if not re.match(r"^[0-9a-f]{40}$", shas.get(k, "")))
    if bad:
        print("compat: error: no commit for %s" % ", ".join(bad), file=sys.stderr)
        return 1
    c = lock["community"]
    lines = [
        "# The catalog the compat harness runs (ticket #124, DESIGN §9.3). Every report states these SHAs.",
        "# community: monome/norns-community community.json at this commit (2026-11-24, the latest",
        "# before the 2026-12-13 survey that wrote tools/survey/scan.json).",
        "# repo: each scan.json repo at its default branch's last commit before %s." % until,
        "# Format: community <url> <sha> <date> | repo <key> <url> <sha>.",
        "# Written by `just compat --write-lock --lock-until %s` (needs gh); read by compat.py." % until,
        "community %s %s %s" % (c["url"], c["sha"], c["date"]),
    ]
    lines += ["repo %s %s %s" % (k, urls[k], shas[k]) for k in sorted(shas)]
    with open(LOCK, "w") as f:
        f.write("\n".join(lines) + "\n")
    print("compat: wrote %s (%d repos)" % (LOCK, len(shas)))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(prog="just compat", description=__doc__.split("\n\n")[0])
    ap.add_argument("--set", choices=("all", "no-engine", "fixtures"), default="all")
    ap.add_argument("--min-pass", type=float, default=0.0, metavar="N",
                    help="exit 1 unless pass_rate >= N percent (default 0)")
    ap.add_argument("--report", default=os.path.join(REPO, "out", "compat", "compat-report.json"))
    ap.add_argument("--artifacts", help="per-repo stdout/stderr/out (default: next to the report)")
    ap.add_argument("--repos", help="comma-separated repo keys: run only these (of the set)")
    ap.add_argument("--jobs", type=int, default=1, help="repos run in parallel (default 1)")
    ap.add_argument("--engine", default=os.path.join(REPO, "build", "engine", "morns-engine"))
    ap.add_argument("--inputs", default=os.path.join(REPO, "tests", "inputs", "compat-default.json"))
    ap.add_argument("--write-lock", action="store_true", help="re-pin catalog.lock's repo SHAs and exit")
    ap.add_argument("--lock-until", default=LOCK_UNTIL, help="--write-lock: pin the last commit before this")
    args = ap.parse_args(argv)
    if args.write_lock:
        return write_lock(args.lock_until)
    if not os.access(args.engine, os.X_OK):
        print("compat: error: %s missing; run just build morns-engine" % args.engine, file=sys.stderr)
        return 2
    if not os.access(SANDBOX_EXEC, os.X_OK):
        print("compat: error: %s missing; scripts run only sandboxed" % SANDBOX_EXEC, file=sys.stderr)
        return 2
    report_path = os.path.abspath(args.report)
    artifacts = os.path.abspath(args.artifacts or os.path.join(os.path.dirname(report_path), args.set))
    engine, inputs = os.path.abspath(args.engine), os.path.abspath(args.inputs)
    try:
        with open(inputs) as f:
            duration_frames = int(json.load(f)["duration_frames"])
    except (OSError, ValueError, KeyError) as e:
        print("compat: error: %s: no duration_frames: %s" % (inputs, e), file=sys.stderr)
        return 2

    entries, missing = {}, {}
    if args.set == "fixtures":
        # MORNS_COMPAT_FIXTURES: a per-run copy of the fixtures (the test fills in a free port).
        fx = os.environ.get("MORNS_COMPAT_FIXTURES") or os.path.join(REPO, "tests", "compat_harness", "fixtures")
        keys = sorted(d for d in os.listdir(fx) if os.path.isdir(os.path.join(fx, d)))
        try:  # optional scan.json rows for fixtures (e.g. the survey's elf/scx counts)
            with open(os.path.join(fx, "scan.json")) as f:
                fscan = json.load(f)
        except OSError:
            fscan = {}
        for k in keys:
            entries[k] = {"key": k, "name": k, "dir": os.path.join(fx, k), "commit": None, "scan": fscan.get(k)}
        info = {"source": "tests/compat_harness/fixtures", "sha": None}
    else:
        lock = read_lock()
        with open(os.path.join(REPO, "tools", "survey", "scan.json")) as f:
            scan = json.load(f)
        keys = sorted(k for k, v in scan.items() if args.set == "all" or not v.get("engines"))
        info = dict(lock["community"], source=lock["community"]["url"], repos_until=LOCK_UNTIL)
        del info["url"]
    if args.repos:
        want = [k for k in args.repos.split(",") if k]
        unknown = [k for k in want if k not in keys]
        if unknown:
            print("compat: error: not in --set %s: %s" % (args.set, ", ".join(unknown)), file=sys.stderr)
            return 2
        keys = want
    if args.set != "fixtures":
        try:
            names = {repo_key(e["project_url"]): e.get("project_name") for e in community(lock["community"])}
        except (OSError, ValueError, KeyError) as e:
            print("compat: error: community.json at %s: %s" % (lock["community"]["sha"], e), file=sys.stderr)
            return 1
        os.makedirs(cache_dir(), exist_ok=True)
        for k in keys:
            if k not in lock["repos"]:
                missing[k] = "not in catalog.lock"
                continue
            url, sha = lock["repos"][k]
            entries[k] = {"key": k, "name": names.get(k) or k.split("__")[-1], "dir": os.path.join(cache_dir(), k),
                          "url": url, "commit": sha, "scan": scan[k]}

    def one(k):
        ent = entries[k]
        if "url" in ent:
            why = fetch(ent["url"], ent["commit"], ent["dir"])
            if why:
                return k, None, why
        return k, run_repo(ent, engine, inputs, duration_frames, artifacts), None

    rows = []
    todo = [k for k in keys if k in entries]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        for k, row, why in ex.map(one, todo):
            if row is None:
                missing[k] = why
                print("compat: %s MISSING %s" % (k, why), flush=True)
                continue
            rows.append(row)
            print("compat: %s %s%s%s" % (k, row["result"], " " + row["category"] if row["category"] else "",
                                         ": " + row["first_error"][:160] if row.get("first_error") else ""),
                  flush=True)

    rate, rate_all = pass_rate(rows), pass_rate_all_flagged_counted(rows)
    rate_adr, rate_eu = pass_rate_adr_literal(rows), pass_rate_engine_unavailable_counted(rows)
    lit = [r for r in rows if not r.get("hw_flags")]
    by_cat = {}
    for r in rows:
        if r["category"]:
            by_cat[r["category"]] = by_cat.get(r["category"], 0) + 1
    n = {x: sum(1 for r in rows if r["result"] == x) for x in ("pass", "fail", "na")}
    report = {
        "format": FORMAT,
        "generated": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "set": args.set,
        "catalog": info,
        "engine_commit": head(REPO),
        "inputs": os.path.relpath(inputs, REPO),
        "rules": {
            "init_limit_s": INIT_LIMIT_S,
            "wall_limit_s": WALL_LIMIT_S,
            "min_lit_pixels": MIN_LIT,
            "pass": "init done within init_limit_s, the run reaches init + duration_frames, no Lua error, "
                    "screen-final.png has >= min_lit_pixels",
            "window": "the run ends at init + duration_frames: errors after the input window are not seen",
            "pass_rate": "100 * pass / (pass + fail); na rows excluded (Decision #135, ADR 0034)",
            "pass_rate_all_flagged_counted": "as pass_rate, with needs-hardware rows counted as fail",
            "denominator_rule": "runtime: pass_rate excludes a crow/midi/hid-flagged repo only when its run "
                                "fails on a device (needs-hardware); flagged repos that pass or fail otherwise "
                                "count. pass_rate_adr_literal applies ADR 0034 literally: every flagged repo "
                                "is excluded. engine-unavailable rows (scripts that set an engine at runtime) "
                                "are excluded from both; pass_rate_engine_unavailable_counted counts them as fail",
            "pass_rate_adr_literal": "100 * pass / (pass + fail) over rows without hw_flags (scan flags crow, "
                                     "midi or hid)",
            "pass_rate_engine_unavailable_counted": "as pass_rate, with engine-unavailable rows counted as fail",
            "tier3_installer": "na: the run fetches SuperCollider UGens or Linux binaries (a wget/curl of a "
                               "plugin bundle, .so or .scx; scinstaller; or a loaded repo file with a wget/curl "
                               "command and a *_scsynth.so/.scx name)",
            "needs_hardware": "na only for a failed run whose first error is a nil index/call on a norns device "
                              "(field/global device, devices, crow, midi, hid; a source line using crow., "
                              "midi./hid. devices/vports/connect or .device) or comes from lua/core/crow|midi|hid",
            "tier3_binary": "na: ships ELF or .scx files (DESIGN §8); cjson.so is not counted (§5.13)",
            "sandbox": "sandbox-exec: no network; no reads of credential dirs under $HOME (%s); writes only "
                       "to the scratch root and the repo's artifacts dir; environment allowlist; symlinks that "
                       "are absolute or leave the repo are dropped" % ", ".join(SECRET_DIRS),
        },
        "pass_rate": round(rate, 2),
        "pass_rate_all_flagged_counted": round(rate_all, 2),
        "pass_rate_adr_literal": round(rate_adr, 2),
        "pass_rate_engine_unavailable_counted": round(rate_eu, 2),
        "denominator_rule": "runtime",
        "min_pass": int(args.min_pass) if args.min_pass == int(args.min_pass) else args.min_pass,
        "totals": dict(selected=len(keys), rows=len(rows), counted=n["pass"] + n["fail"],
                       by_category=dict(sorted(by_cat.items())),
                       counted_adr_literal=sum(1 for r in lit if r["result"] in ("pass", "fail")),
                       pass_adr_literal=sum(1 for r in lit if r["result"] == "pass"),
                       hw_flagged=len(rows) - len(lit), **n),
        "missing": sorted(missing),
        "missing_reasons": dict(sorted(missing.items())),
        "rows": sorted(rows, key=lambda r: r["repo"]),
    }
    os.makedirs(os.path.dirname(report_path), exist_ok=True)
    with open(report_path, "w") as f:
        json.dump(report, f, indent=1)
        f.write("\n")
    rc = exit_code(rows, keys, args.min_pass)
    print("COMPAT: %s pass_rate %.2f%% (all flagged counted %.2f%%, ADR-literal %.2f%%, engine-unavailable "
          "counted %.2f%%; %d/%d counted, %d na, %d missing; min %g) set=%s report=%s"
          % ("PASS" if rc == 0 else "FAIL", rate, rate_all, rate_adr, rate_eu, n["pass"], n["pass"] + n["fail"],
             n["na"], len(missing), args.min_pass, args.set, report_path))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
