"""engine_inputs helper (#159): print file:line for every sched_yield-like call
under the given dirs, ignoring comments. Exit 0 (hits or none), 2 on a crash."""
import os, re, sys

PAT = re.compile(r"\b(sched_yield|pthread_yield_np)\s*\(|this_thread::yield\s*\(")
EXT = (".c", ".cc", ".cpp", ".h", ".hpp", ".m", ".mm", ".fixture")


def blank(m):
    return re.sub(r"[^\n]", " ", m.group())


def main(roots):
    for root in roots:
        for d, _, files in os.walk(root):
            for f in sorted(files):
                if not f.endswith(EXT):
                    continue
                p = os.path.join(d, f)
                t = open(p, errors="replace").read()
                t = re.sub(r"/\*.*?\*/|//[^\n]*", blank, t, flags=re.S)
                for i, line in enumerate(t.split("\n"), 1):
                    if PAT.search(line):
                        print("%s:%d" % (p, i))


try:
    main(sys.argv[1:])
except Exception as e:  # a crash must not read as "no hits"
    print("lint_yield.py crashed: %r" % e, file=sys.stderr)
    sys.exit(2)
