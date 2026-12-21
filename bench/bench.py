#!/usr/bin/env python3
"""morns performance benchmark runner (DESIGN 9.5, ADR 0020); run via `just bench`.

Usage: just bench [suite] [--target <targets.json>] [--runs N] [--machine-id]
                  [--record-baseline] [--record-golden]
  suite   a directory name under bench/suites/ ("all" = every suite except
          selftest); default "all".
  --runs  repeats per suite (default 7; each metric is the median).
  --record-baseline  after the run, write every metric's median to this
          machine's baseline file (below), keeping metrics already there from
          suites this run did not cover (a covered suite's metrics it no
          longer emits are dropped). The file has the chip, core count and OS
          version, and per suite under "suites" its own provenance: git
          commit, whether the tree was dirty and the load average (both taken
          before the run), and the date (record only on a quiet machine, DESIGN 9.5; at a
          1-minute load of 0.25 per logical CPU or more the suite's block says
          "provisional": true). A file of the older shape (one provenance at the top level)
          gets that provenance moved to the suites it keeps. Nothing is
          written if correctness FAILs. Target verdicts still use the
          baseline from before the run.
  --record-golden  the first run of each suite records its golden output
          instead of comparing against it (BENCH_RECORD_GOLDEN=1); the other
          runs compare against what it recorded. The only way goldens change
          (tests/golden/<suite>/, DESIGN 9.5).

Suite protocol: bench/suites/<suite>/run is an executable that prints one JSON
object per line on stdout and exits 0:
  {"metric": "<scenario>.<stat>", "value": <number>}   zero or more samples
  {"correctness": true|false, "detail": "<text>"}      exactly one
  {"skip": "<scenario>", "detail": "<why>"}           zero or more (not built yet)
The runner exports BENCH_RUN (0-based run index), BENCH_SUITE_GOLDEN_DIR
(<golden root>/<suite>, where the suite keeps its golden output) and
BENCH_RECORD_GOLDEN (1: record the goldens, 0: compare), passes the targets
file's "suite_args" as arguments, and reports metrics as
<suite>.<scenario>.<stat>.
A metric's value is the median over runs; its spread is max - min; it is NOISY
only when the target limit lies within [min, max] of the runs (the verdict could
flip between runs) and spread / |median| exceeds the target's "noise" (default
0.10). When all runs are on one side of the limit it is PASS or FAIL as usual,
however large the spread (#77).

Targets file (bench/targets/*.json):
  {"suite": "...", "suite_args": [...],
   "metrics": {"<suite>.<scenario>.<stat>":
       {"op": "<=" | ">=", "limit": N, "noise": F,
        "lower_than_baseline_pct": P, "regress_pct": R}}}
Use "limit" for an absolute target, or "lower_than_baseline_pct" (op "<=": at
least P% below baseline) / "higher_than_baseline_pct" (op ">=") for a relative
one. "regress_pct" (DESIGN 9.4, "regressed beyond its noise band") adds a
regression bound to either: op "<=" also needs the median <= baseline *
(1 + R/100), op ">=" >= baseline * (1 - R/100); the stricter bound is the
limit, and the NOISY rule applies to it as to any limit. The regression bound
is left out (and the line says why) without a baseline, or when the metric's
suite baseline is provisional, which does not gate (HARNESS). Baselines:
bench/baselines/<machine-id>.json = {"suites": {suite: provenance},
"metrics": {name: N}}. A relative target without a baseline, or a target the
suite did not produce, FAILs.

Output (the only thing printed besides errors), ending with RESULT:
  BENCH <name> = <value>   target <op> <limit>   PASS|FAIL|NOISY   (baseline <b>|no baseline, spread <s>)
  BENCH <suite>.<scenario> = SKIP   (<why>)   once per skipped scenario
  BENCH correctness = <detail>   PASS|FAIL
  BENCH RESULT: PASS|FAIL (<n> of <m> targets failed; <k> noisy; correctness PASS|FAIL)
Exit 0 only on PASS; 1 on FAIL; 2 on usage or suite errors (including a
suite run that takes over 600 s). NOISY metrics are
counted but are not failures. Full results go to
bench/results/<git-sha>-<machine-id>.json (override dir: BENCH_RESULTS_DIR;
baselines dir: BENCH_BASELINES_DIR; golden root, default tests/golden:
BENCH_GOLDEN_DIR). Python 3 standard library only.
"""
import json
import math
import os
import platform
import re
import statistics
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_NOISE = 0.10
PROVENANCE = ("git", "dirty", "date", "loadavg", "provisional")  # per suite in a baseline
QUIET_LOAD_PER_CPU = 0.25  # a baseline recorded at or above this 1-minute load per CPU is provisional
SUITE_TIMEOUT = 600  # seconds per suite run; a hung suite exits 2


def is_provisional(load1, cpus=None):
    """Not quiet (DESIGN 9.5, ADR 0036): 1-minute load of 0.25 per logical CPU or more."""
    return load1 >= QUIET_LOAD_PER_CPU * max(cpus if cpus is not None else (os.cpu_count() or 1), 1)


def die(msg):
    print("bench: error: " + msg, file=sys.stderr)
    sys.exit(2)


def run_cmd(args):
    try:
        return subprocess.run(args, capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def machine_info():
    """(chip, cores, os) of this machine; the parts of its id."""
    if platform.system() == "Darwin":
        chip = run_cmd(["sysctl", "-n", "machdep.cpu.brand_string"])
        cores = run_cmd(["sysctl", "-n", "hw.ncpu"])
        osv = "macos-" + run_cmd(["sw_vers", "-productVersion"])
    else:
        chip = ""
        try:
            with open("/proc/cpuinfo") as f:
                for line in f:
                    if line.startswith("model name"):
                        chip = line.split(":", 1)[1].strip()
                        break
        except OSError:
            pass
        cores = str(os.cpu_count() or 0)
        osv = platform.system().lower() + "-" + platform.release()
    return chip or platform.machine() or "unknown", int(cores) if cores.isdigit() else 0, osv


def machine_id():
    chip, cores, osv = machine_info()
    parts = [chip, "%dc" % cores, osv]
    slug = ".".join(re.sub(r"[^a-z0-9.]+", "-", p.lower()).strip("-.") for p in parts)
    return re.sub(r"-{2,}", "-", slug)


def load_json(path, what):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError) as e:
        die("cannot read %s %s: %s" % (what, path, e))


def run_suite(suite, args, runs, record_golden=False):
    exe = os.path.join(ROOT, "bench", "suites", suite, "run")
    if not os.access(exe, os.X_OK):
        die("unknown suite %r (no executable %s)" % (suite, os.path.relpath(exe, ROOT)))
    samples, skips, correct, detail = {}, {}, True, "no correctness line"
    seen_correct = False
    golden = os.path.join(os.environ.get("BENCH_GOLDEN_DIR") or os.path.join(ROOT, "tests", "golden"), suite)
    for i in range(runs):
        env = dict(os.environ, BENCH_RUN=str(i), BENCH_SUITE_GOLDEN_DIR=golden,
                   BENCH_RECORD_GOLDEN="1" if record_golden and i == 0 else "0")
        try:
            p = subprocess.run([exe] + args, capture_output=True, text=True, env=env, cwd=ROOT,
                               timeout=SUITE_TIMEOUT)
        except subprocess.TimeoutExpired:
            die("suite %s run %d timed out after %ds" % (suite, i, SUITE_TIMEOUT))
        if p.returncode != 0:
            die("suite %s run %d exited %d: %s" % (suite, i, p.returncode, p.stderr.strip()[:300]))
        for line in p.stdout.splitlines():
            if not line.strip():
                continue
            try:
                obj = json.loads(line)
            except ValueError:
                die("suite %s printed non-JSON line: %s" % (suite, line[:200]))
            if not isinstance(obj, dict):
                die("suite %s printed a non-object line: %s" % (suite, line[:200]))
            if "metric" in obj:
                v = obj.get("value")
                if not isinstance(obj["metric"], str) or isinstance(v, bool) or not isinstance(v, (int, float)):
                    die("suite %s printed a malformed metric line: %s" % (suite, line[:200]))
                if not math.isfinite(v):
                    die("suite %s printed a non-finite value: %s" % (suite, line[:200]))
                samples.setdefault("%s.%s" % (suite, obj["metric"]), []).append(float(v))
            elif "skip" in obj:
                if not isinstance(obj["skip"], str) or not obj["skip"]:
                    die("suite %s printed a malformed skip line: %s" % (suite, line[:200]))
                skips["%s.%s" % (suite, obj["skip"])] = str(obj.get("detail", ""))
            elif isinstance(obj.get("correctness"), bool):
                seen_correct = True
                correct = correct and obj["correctness"]
                detail = str(obj.get("detail", ""))
            else:
                die("suite %s printed an unrecognized line: %s" % (suite, line[:200]))
    if not seen_correct:
        correct = False
    return samples, skips, correct, detail


def fmt(x):
    return "%.4g" % x


def base_limit(spec, baseline):
    """The limit of a target without its regression bound, or None."""
    if "limit" in spec:
        return float(spec["limit"])
    if baseline is None:
        return None
    if "lower_than_baseline_pct" in spec:
        return baseline * (1 - float(spec["lower_than_baseline_pct"]) / 100.0)
    if "higher_than_baseline_pct" in spec:
        return baseline * (1 + float(spec["higher_than_baseline_pct"]) / 100.0)
    return None


def effective_limit(spec, baseline, provisional=False):
    """(limit or None, note): the target's limit with its "regress_pct" bound
    when that applies, and a note on the bound for the output line."""
    lim = base_limit(spec, baseline)
    if "regress_pct" not in spec:
        return lim, ""
    pct = float(spec["regress_pct"])
    if baseline is None:
        return lim, "; regress +%g%%: no baseline" % pct
    if provisional:
        return lim, "; regress +%g%%: provisional baseline, not gated" % pct
    up = spec.get("op", "<=") == "<="
    r = baseline * (1 + pct / 100.0) if up else baseline * (1 - pct / 100.0)
    if lim is None:
        return r, "; regress %s%g%%" % ("+" if up else "-", pct)
    return (min(lim, r) if up else max(lim, r)), "; limit %s, regress %s%g%%" % (fmt(lim), "+" if up else "-", pct)


def suite_provisional(doc, name):
    """Whether the baseline of metric name's suite is provisional."""
    block = doc.get("suites", {}).get(name.split(".", 1)[0])
    if isinstance(block, dict):
        return bool(block.get("provisional", False))
    return bool(doc.get("provisional", False))


def record_baseline(path, mid, sha, loadavg, dirty, medians, suites):
    """Merge medians into the baseline file at path, with the machine's details.
    Metrics of the suites just run that they no longer emit are dropped."""
    old = load_json(path, "baseline") if os.path.exists(path) else {}
    metrics = {k: v for k, v in old.get("metrics", {}).items()
               if not any(k.startswith(s + ".") for s in suites)}
    metrics.update(medians)
    kept = sorted({k.split(".", 1)[0] for k in metrics} - set(suites))
    blocks = {k: v for k, v in old.get("suites", {}).items() if k in kept}
    # The older shape: one provenance at the top level, for every suite in it.
    legacy = {k: old[k] for k in PROVENANCE if k in old}
    for s in kept:
        if s not in blocks:
            blocks[s] = dict(legacy) if legacy else {k: "unknown" for k in PROVENANCE}
    for s in suites:
        blocks[s] = {"git": sha, "dirty": dirty,
                     "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                     "loadavg": [round(x, 2) for x in loadavg],
                     "provisional": is_provisional(round(loadavg[0], 2))}
    chip, cores, osv = machine_info()
    doc = {"machine_id": mid, "chip": chip, "cores": cores, "os": osv,
           "suites": {k: blocks[k] for k in sorted(blocks)},
           "metrics": {k: round(metrics[k], 3) for k in sorted(metrics)}}
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            json.dump(doc, f, indent=2)
            f.write("\n")
    except OSError as e:
        die("cannot write baseline %s: %s" % (path, e))
    print("bench: baseline recorded in %s" % os.path.relpath(path, ROOT), file=sys.stderr)


def main(argv):
    runs, target_path, suite, want_id, record, record_golden = 7, None, None, False, False, False
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--machine-id":
            want_id = True
        elif a == "--record-baseline":
            record = True
        elif a == "--record-golden":
            record_golden = True
        elif a in ("--target", "--runs"):
            i += 1
            if i >= len(argv):
                die(a + " needs a value")
            if a == "--target":
                target_path = argv[i]
            else:
                if not argv[i].isdigit() or int(argv[i]) < 1:
                    die("--runs needs a positive integer")
                runs = int(argv[i])
        elif a.startswith("-") or suite is not None:
            die("unexpected argument: " + a)
        else:
            suite = a
        i += 1
    mid = machine_id()
    if want_id:
        print(mid)
        return 0

    suite = suite or "all"
    targets = load_json(target_path, "target") if target_path else {}
    tmetrics = targets.get("metrics", {})
    sargs = [str(x) for x in targets.get("suite_args", [])]
    if suite == "all":
        sdir = os.path.join(ROOT, "bench", "suites")
        names = sorted(d for d in os.listdir(sdir) if d != "selftest" and os.path.isdir(os.path.join(sdir, d)))
        if not names:
            die("no suites to run")
    else:
        names = [suite]

    loadavg = list(os.getloadavg()) if hasattr(os, "getloadavg") else [0.0, 0.0, 0.0]
    # The tree as measured: before --record-golden rewrites any golden.
    dirty = run_cmd(["git", "-C", ROOT, "status", "--porcelain"]) != ""
    samples, skips, correct, details = {}, {}, True, []
    for s in names:
        sm, sk, ok, detail = run_suite(s, sargs, runs, record_golden)
        samples.update(sm)
        skips.update(sk)
        correct = correct and ok
        details.append(detail)

    base_path = os.path.join(os.environ.get("BENCH_BASELINES_DIR") or os.path.join(ROOT, "bench", "baselines"), mid + ".json")
    base_doc = load_json(base_path, "baseline") if os.path.exists(base_path) else {}
    baselines = base_doc.get("metrics", {})

    lines, results, failed, noisy = [], {}, 0, 0
    for name in sorted(set(samples) | set(tmetrics)):
        spec = tmetrics.get(name)
        vals = samples.get(name)
        base = baselines.get(name)
        if vals is None:
            op = spec.get("op", "<=")
            if op not in ("<=", ">="):
                die("bad op %r for %s" % (op, name))
            lim, _ = effective_limit(spec, base, suite_provisional(base_doc, name))
            lines.append("BENCH %s = missing   target %s %s   FAIL   (metric not produced by suite)" % (name, op, fmt(lim) if lim is not None else "?"))
            failed += 1
            continue
        med = statistics.median(vals)
        spread = max(vals) - min(vals)
        rel = spread / abs(med) if med else (0.0 if spread == 0 else float("inf"))
        bdesc = "baseline %s" % fmt(base) if base is not None else "no baseline"
        status, tdesc = "", "no target"
        if spec is not None:
            op = spec.get("op", "<=")
            if op not in ("<=", ">="):
                die("bad op %r for %s" % (op, name))
            status = "PASS"
            limit, note = effective_limit(spec, base, suite_provisional(base_doc, name))
            tdesc = "%s %s" % (op, fmt(limit) if limit is not None else "?")
            bdesc += note
            if limit is None:
                status = "FAIL"
            elif min(vals) <= limit <= max(vals) and rel > float(spec.get("noise", DEFAULT_NOISE)):
                status = "NOISY"
            elif (op == "<=" and med > limit) or (op == ">=" and med < limit):
                status = "FAIL"
        if status == "FAIL":
            failed += 1
        elif status == "NOISY":
            noisy += 1
        results[name] = {"median": med, "spread": spread, "runs": vals, "status": status}
        lines.append("BENCH %s = %s   %s   %s(%s, spread %s)" % (name, fmt(med), ("target " + tdesc) if spec is not None else tdesc, (status + "   ") if status else "", bdesc, fmt(spread)))

    for name in sorted(skips):
        lines.append("BENCH %s = SKIP   (%s)" % (name, skips[name]))
    cstat = "PASS" if correct else "FAIL"
    lines.append("BENCH correctness = %s   %s" % ("; ".join(d for d in details if d) or "no detail", cstat))
    total = len(tmetrics)
    verdict = "PASS" if failed == 0 and correct else "FAIL"
    lines.append("BENCH RESULT: %s (%d of %d targets failed; %d noisy; correctness %s)" % (verdict, failed, total, noisy, cstat))

    sha = run_cmd(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"]) or "nogit"
    rdir = os.environ.get("BENCH_RESULTS_DIR") or os.path.join(ROOT, "bench", "results")
    try:
        os.makedirs(rdir, exist_ok=True)
        with open(os.path.join(rdir, "%s-%s.json" % (sha, mid)), "w") as f:
            json.dump({"suite": suite, "machine_id": mid, "runs": runs, "loadavg": os.getloadavg(),
                       "metrics": results, "correctness": correct, "lines": lines}, f, indent=2)
    except OSError as e:
        print("bench: warning: cannot write results: %s" % e, file=sys.stderr)

    if record:
        if not correct:
            print("bench: warning: correctness FAIL, baseline not recorded", file=sys.stderr)
        else:
            record_baseline(base_path, mid, sha, loadavg, dirty,
                            {n: statistics.median(v) for n, v in samples.items()}, names)

    print("\n".join(lines))
    return 0 if verdict == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
