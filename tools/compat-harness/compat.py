"""morns compat harness v0 (ticket #124, DESIGN §9.3, ADR 0034).

Runs each catalog repo's entry script in the headless engine, in its own
scratch root, with a fixed input sequence, and writes compat-report.json.

    just compat [--set all|no-engine|fixtures] [--min-pass N] [--report PATH]
                [--repos KEY,KEY] [--jobs N] [--artifacts DIR] [--engine BIN]

Sets: `all` (every tools/survey/scan.json row), `no-engine` (rows with empty
`engines`), `fixtures` (tests/compat_harness/fixtures/, offline). Catalog repos
are shallow-cloned once into ~/.cache/morns/catalog/<owner>__<repo>/ and reused;
community.json comes from the pin in catalog.lock.

Per repo: copy it to <scratch>/dust/code/<project_name>/, pick the entry script
by the norns SELECT rule, run `morns-engine --headless --grid --inputs
tests/inputs/compat-default.json --out <artifacts>/<repo>/out`, then classify:
  pass          init done within 10 s, no Lua error, final screen >= 16 lit pixels
  crash         exit on a signal (or 128+sig), a nonzero exit with no Lua error,
                or still running at the 30 s wall limit (SIGKILL)
  lua-error     the first Lua error (### SCRIPT ERROR, `lua: `, a load error)
  init-timeout  no `init done` within 10 s (killed at 10 s)
  missing-tool  a compat `missing-tool` record or a `command not found` line,
                when the run otherwise fails
  blank-screen  screen-final.png has < 16 lit pixels
N/A rows (not in pass_rate): no-script (no selectable script), engine-unavailable
(a compat record for a whole engine), needs-hardware (scan flags crow/midi/hid).
An N/A row keeps the run's own outcome in `observed`.

pass_rate = 100 * pass / (pass + fail), N/A excluded (Decision #135). Exit 0
iff every selected repo has a row and pass_rate >= --min-pass; 1 otherwise;
2 on a usage or setup error.
Python 3 stdlib only; run with python3 -I.
"""

import argparse
import concurrent.futures
import datetime
import json
import os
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
HW_FLAGS = ("crow", "midi", "hid")  # scan flags that make a row N/A (ADR 0034)
FORMAT = "morns-compat-report/1"
INIT_DONE = "morns-engine: init done "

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
    """<owner>__<repo>, the survey's directory naming."""
    u = url.strip().rstrip("/")
    u = re.sub(r"^https?://github\.com/", "", u)
    if u.endswith(".git"):
        u = u[:-4]
    return u.replace("/", "__")


# --- detection -------------------------------------------------------------

_LOAD_ERR = re.compile(r"^\S+\.lua:\d+: ")
_NOT_FOUND = re.compile(r"([^\s:]+): command not found")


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


def _last_line(text):
    lines = [l for l in text.splitlines() if l.strip() and not l.startswith("stub: ")]
    return lines[-1].strip() if lines else ""


def classify(run):
    """(result, category, first_error) of a finished run: a dict with rc (None
    if killed), killed, init_done_s, stdout, stderr, compat (records), lit."""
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
        return "fail", "crash", "still running after %g s; killed" % WALL_LIMIT_S
    tools = missing_tools(run["stderr"], run["compat"])
    failed = err or rc != 0 or done is None or done > INIT_LIMIT_S or run["lit"] < MIN_LIT
    if failed and tools:
        return "fail", "missing-tool", err or "missing tool: " + ", ".join(tools)
    if err:
        return "fail", "lua-error", err
    if rc != 0:
        return "fail", "crash", "exit %d: %s" % (rc, _last_line(run["stderr"]))
    if done is None or done > INIT_LIMIT_S:
        return "fail", "init-timeout", "no init done within %g s" % INIT_LIMIT_S
    if run["lit"] < MIN_LIT:
        return "fail", "blank-screen", "final screen has %d lit pixels, want >= %d" % (run["lit"], MIN_LIT)
    return "pass", None, None


def finish_row(repo, script, classification, flags, compat):
    """The report row: the run's classification, or N/A (no-script,
    engine-unavailable, needs-hardware) with the run kept in `observed`."""
    row = {"repo": repo, "script": script}
    if script is None:
        row.update(result="na", category="no-script", first_error=None)
        return row
    result, category, first_error = classification
    engines = [r.get("detail", "") for r in compat
               if r.get("category") == "engine-unavailable" and "." not in r.get("detail", "")]
    hw = [f for f in HW_FLAGS if f in flags]
    if engines:
        row.update(result="na", category="engine-unavailable", first_error="engine " + ", ".join(engines))
    elif hw:
        row.update(result="na", category="needs-hardware", first_error=first_error)
        row["hardware"] = hw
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


def pass_rate(rows):
    """Percent passing over pass + fail rows (N/A excluded), 2 decimals."""
    p = sum(1 for r in rows if r["result"] == "pass")
    n = p + sum(1 for r in rows if r["result"] == "fail")
    return round(100.0 * p / n, 2) if n else 0.0


def exit_code(rows, selected, min_pass):
    have = set(r["repo"] for r in rows)
    if any(s not in have for s in selected):
        return 1
    return 0 if pass_rate(rows) >= min_pass else 1


# --- running ---------------------------------------------------------------


def run_engine(engine, root, script_path, out_dir, inputs, log_dir):
    """Runs one script; returns the run dict classify() takes."""
    os.makedirs(log_dir, exist_ok=True)
    out_path, err_path = os.path.join(log_dir, "stdout.txt"), os.path.join(log_dir, "stderr.txt")
    cmd = [engine, "--headless", "--root", root, "--script", script_path, "--out", out_dir,
           "--grid", "--inputs", inputs]
    start = time.monotonic()
    done = [None]
    with open(out_path, "w") as out_f, open(err_path, "w") as err_f:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=err_f,
                             start_new_session=True)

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
    with open(out_path, encoding="utf-8", errors="replace") as f:
        stdout = f.read()
    with open(err_path, encoding="utf-8", errors="replace") as f:
        stderr = f.read()
    compat = []
    try:
        with open(os.path.join(out_dir, "compat.jsonl"), encoding="utf-8", errors="replace") as f:
            for line in f:
                try:
                    compat.append(json.loads(line))
                except ValueError:
                    pass
    except OSError:
        pass
    return {
        "rc": None if killed else p.returncode,
        "killed": killed,
        "init_done_s": done[0],
        "stdout": stdout,
        "stderr": stderr,
        "compat": compat,
        "lit": lit_pixels(os.path.join(out_dir, "screen-final.png")),
        "seconds": round(time.monotonic() - start, 2),
    }


def run_repo(entry, engine, inputs, artifacts):
    """entry: {key, name, dir, flags, commit}. Returns the report row."""
    key, name, src = entry["key"], entry["name"], entry["dir"]
    art = os.path.join(artifacts, key)
    shutil.rmtree(art, ignore_errors=True)
    script = select_entry(src, name)
    if script is None:
        row = finish_row(key, None, None, entry["flags"], [])
    else:
        scratch = tempfile.mkdtemp(prefix="morns-compat.")
        try:
            root = os.path.join(scratch, "root")
            for d in ("code", "data", "audio"):
                os.makedirs(os.path.join(root, "dust", d))
            dst = os.path.join(root, "dust", "code", name)
            shutil.copytree(src, dst, symlinks=True, ignore=shutil.ignore_patterns(".git"))
            run = run_engine(engine, root, os.path.join(dst, script), os.path.join(art, "out"), inputs, art)
        finally:
            shutil.rmtree(scratch, ignore_errors=True)
        row = finish_row(key, script, classify(run), entry["flags"], run["compat"])
        row["init_s"] = None if run["init_done_s"] is None else round(run["init_done_s"], 2)
        row["seconds"] = run["seconds"]
    row["commit"] = entry.get("commit")
    return row


# --- catalog ---------------------------------------------------------------


def read_lock():
    with open(os.path.join(HERE, "catalog.lock")) as f:
        for line in f:
            parts = line.split()
            if parts and parts[0] == "community":
                return {"url": parts[1], "sha": parts[2], "date": parts[3]}
    raise SystemExit("compat: catalog.lock has no community line")


def cache_dir():
    base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "morns", "catalog")


def community(lock):
    """community.json at the pin, cached per SHA."""
    path = os.path.join(cache_dir(), "community-%s.json" % lock["sha"])
    if not os.path.isfile(path):
        os.makedirs(cache_dir(), exist_ok=True)
        slug = re.sub(r"^https://github\.com/", "", lock["url"]).rstrip("/")
        url = "https://raw.githubusercontent.com/%s/%s/community.json" % (slug, lock["sha"])
        with urllib.request.urlopen(url, timeout=60) as r:
            data = r.read()
        json.loads(data)  # valid before it is cached
        tmp = path + ".part%d" % os.getpid()
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, path)
    with open(path) as f:
        return json.load(f)["entries"]


def clone(url, dst):
    """Shallow clone into dst once; returns an error string or None."""
    if os.path.isdir(dst):
        return None
    part = tempfile.mkdtemp(prefix=".clone.", dir=os.path.dirname(dst))
    try:
        p = subprocess.run(["git", "clone", "-q", "--depth", "1", "--recurse-submodules", "--shallow-submodules", url, part], stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300,
                           env=dict(os.environ, GIT_TERMINAL_PROMPT="0"))
        if p.returncode != 0:
            return "git clone failed: " + _last_line(p.stdout.decode("utf-8", "replace"))
        try:
            os.rename(part, dst)
        except OSError:
            if not os.path.isdir(dst):  # else another run won the race
                raise
    except (OSError, subprocess.TimeoutExpired) as e:
        return "git clone failed: %s" % e
    finally:
        shutil.rmtree(part, ignore_errors=True)
    return None


def head(d):
    p = subprocess.run(["git", "-C", d, "rev-parse", "HEAD"], stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL)
    if p.returncode != 0:
        return None
    return p.stdout.decode().strip() or None


def select(args):
    """(catalog info, the set's keys, entries); catalog entries come later."""
    if args.set == "fixtures":
        fx = os.path.join(REPO, "tests", "compat_harness", "fixtures")
        keys = sorted(d for d in os.listdir(fx) if os.path.isdir(os.path.join(fx, d)))
        entries = {k: {"key": k, "name": k, "dir": os.path.join(fx, k), "flags": [], "commit": None} for k in keys}
        return {"source": "tests/compat_harness/fixtures", "sha": None}, keys, entries
    with open(os.path.join(REPO, "tools", "survey", "scan.json")) as f:
        scan = json.load(f)
    keys = sorted(k for k, v in scan.items() if args.set == "all" or not v.get("engines"))
    lock = read_lock()
    return {"source": lock["url"], "sha": lock["sha"], "date": lock["date"]}, keys, {}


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
    args = ap.parse_args(argv)
    if not os.access(args.engine, os.X_OK):
        print("compat: error: %s missing; run just build morns-engine" % args.engine, file=sys.stderr)
        return 2
    report_path = os.path.abspath(args.report)
    artifacts = os.path.abspath(args.artifacts or os.path.join(os.path.dirname(report_path), args.set))
    engine, inputs = os.path.abspath(args.engine), os.path.abspath(args.inputs)

    info, keys, entries = select(args)
    if args.repos:
        want = [k for k in args.repos.split(",") if k]
        unknown = [k for k in want if k not in keys]
        if unknown:
            print("compat: error: not in --set %s: %s" % (args.set, ", ".join(unknown)), file=sys.stderr)
            return 2
        keys = want
    missing = {}
    if args.set != "fixtures":
        try:
            catalog = {repo_key(e["project_url"]): e for e in community(read_lock())}
        except (OSError, ValueError, KeyError) as e:
            print("compat: error: community.json at %s: %s" % (info["sha"], e), file=sys.stderr)
            return 1
        with open(os.path.join(REPO, "tools", "survey", "scan.json")) as f:
            scan = json.load(f)
        os.makedirs(cache_dir(), exist_ok=True)
        for k in keys:
            e = catalog.get(k)
            if e is None:
                missing[k] = "not in community.json at the pin"
                continue
            entries[k] = {"key": k, "name": e.get("project_name") or k.split("__")[-1],
                          "dir": os.path.join(cache_dir(), k), "url": e["project_url"],
                          "flags": scan[k].get("flags", [])}

    def one(k):
        ent = entries[k]
        if "url" in ent:
            why = clone(ent["url"], ent["dir"])
            if why:
                return k, None, why
            ent["commit"] = head(ent["dir"])
        return k, run_repo(ent, engine, inputs, artifacts), None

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

    rate = pass_rate(rows)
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
        "rules": {"init_limit_s": INIT_LIMIT_S, "wall_limit_s": WALL_LIMIT_S, "min_lit_pixels": MIN_LIT,
                  "na_hardware_flags": list(HW_FLAGS),
                  "pass_rate": "100 * pass / (pass + fail); na rows excluded (Decision #135)"},
        "pass_rate": rate,
        "min_pass": int(args.min_pass) if args.min_pass == int(args.min_pass) else args.min_pass,
        "totals": dict(selected=len(keys), rows=len(rows), counted=n["pass"] + n["fail"],
                       by_category=dict(sorted(by_cat.items())), **n),
        "missing": sorted(missing),
        "missing_reasons": dict(sorted(missing.items())),
        "rows": sorted(rows, key=lambda r: r["repo"]),
    }
    os.makedirs(os.path.dirname(report_path), exist_ok=True)
    with open(report_path, "w") as f:
        json.dump(report, f, indent=1)
        f.write("\n")
    rc = exit_code(rows, keys, args.min_pass)
    print("COMPAT: %s pass_rate %.2f%% (%d/%d counted, %d na, %d missing; min %g) set=%s report=%s"
          % ("PASS" if rc == 0 else "FAIL", rate, n["pass"], n["pass"] + n["fail"], n["na"], len(missing),
             args.min_pass, args.set, report_path))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
