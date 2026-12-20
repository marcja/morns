#!/usr/bin/env python3
"""E-vs-B verdict for the bridge bench (ticket #130; ADR 0028's option E).

Usage: bench/suites/bridge/verdict.py [results.json]
  results.json  a bench.py results file from
                `just bench bridge --target bench/targets/bridge-m1.json`
                (default: bench/results/<HEAD short sha>-<machine id>.json).

Prints `BRIDGE E-vs-B: E|B (<reason>)`, then a Markdown table of the h128 join
load scenarios it compared. Not a bench target: it always exits 0 when the file
has the metrics, 2 when it cannot read them.

Criterion (ticket #130), at 128-frame host blocks, join, under load:
  E wins only if its best L (lowest median p99) has a median p99 at least 20%
  below B's best mechanism (lowest median p99 of os_sync, mach_sem, spin), and
  that L's median spin_pct (spin time per block, % of the block period) is at
  most 5, and it adds no xruns (its xruns summed over the runs are no more than
  B's best mechanism's). Otherwise B stays.
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
B_MECHS = ("os_sync", "mach_sem", "spin")
GAIN = 0.20      # E's p99 must be at least this much lower
SPIN_PCT = 5.0   # E's spin CPU per block, % of the block period, at most


def default_path():
    sys.path.insert(0, os.path.join(ROOT, "bench"))
    import bench  # noqa: E402  (bench/bench.py: machine_id)
    sha = subprocess.run(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"],
                         capture_output=True, text=True).stdout.strip()
    return os.path.join(ROOT, "bench", "results", "%s-%s.json" % (sha, bench.machine_id()))


def main(argv):
    path = argv[0] if argv else default_path()
    try:
        with open(path) as f:
            metrics = json.load(f)["metrics"]
    except (OSError, ValueError, KeyError) as e:
        print("verdict: cannot read %s: %s" % (path, e), file=sys.stderr)
        return 2

    def get(name):
        m = metrics.get("bridge." + name)
        if m is None:
            print("verdict: %s has no metric bridge.%s" % (path, name), file=sys.stderr)
            sys.exit(2)
        return m

    rows = []
    b = []
    for mech in B_MECHS:
        p = get("wake.%s.h128.join.load.p99_us" % mech)
        x = get("xruns_per_10k.%s.h128.join.load" % mech)
        b.append((p["median"], mech, p, x))
        rows.append("| B %s | %s | - | %s |" % (mech, span(p), sum(x["runs"])))
    lead_re = re.compile(r"^bridge\.wake\.prewake\.h128\.join\.l([0-9]+)\.load\.p99_us$")
    leads = sorted({int(m.group(1)) for m in map(lead_re.match, metrics) if m})
    if not leads:
        print("verdict: %s has no prewake h128 join load scenarios" % path, file=sys.stderr)
        return 2
    e = []
    for lead in leads:
        s = "prewake.h128.join.l%d.load" % lead
        p = get("wake.%s.p99_us" % s)
        x = get("xruns_per_10k.%s" % s)
        sp = get("wake.%s.spin_pct" % s)
        e.append((p["median"], lead, p, x, sp))
        rows.append("| E L=%d | %s | %.3g | %s |" % (lead, span(p), sp["median"], sum(x["runs"])))

    bp, bmech, _, bx = min(b)
    ep, elead, _, ex, esp = min(e)
    gain = 1 - ep / bp if bp > 0 else 0.0
    fails = []
    if gain < GAIN:
        rel = "%.0f%% lower" % (100 * gain) if gain >= 0 else "%.0f%% higher" % (-100 * gain)
        fails.append("p99 %.1f vs %.1f us, %s, needs >= %.0f%% lower" % (ep, bp, rel, 100 * GAIN))
    if esp["median"] > SPIN_PCT:
        fails.append("spin %.2f%% of the block, over %g%%" % (esp["median"], SPIN_PCT))
    if sum(ex["runs"]) > sum(bx["runs"]):
        fails.append("xruns %g vs %g per 10k summed over runs" % (sum(ex["runs"]), sum(bx["runs"])))
    head = "h128 join load: E best L=%d vs B best %s" % (elead, bmech)
    if fails:
        print("BRIDGE E-vs-B: B (%s: %s)" % (head, "; ".join(fails)))
    else:
        print("BRIDGE E-vs-B: E (%s: p99 %.1f vs %.1f us, %.0f%% lower; spin %.2f%% of the block; no added xruns)"
              % (head, ep, bp, 100 * gain, esp["median"]))
    print()
    print("| h128 join load | p99 us, median [min-max] | spin % of block | xruns/10k, sum of runs |")
    print("|---|---|---|---|")
    print("\n".join(rows))
    return 0


def span(m):
    return "%.1f [%.0f-%.0f]" % (m["median"], min(m["runs"]), max(m["runs"]))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
