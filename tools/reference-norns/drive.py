#!/usr/bin/env python3
"""Scripted-input driver for reference norns (ticket #27).

  drive.py --validate INPUTS.json | --seconds INPUTS.json
  drive.py INPUTS.json OUTDIR            (in the image, by capture.sh)

Format: docs/harness/input-format.md. Events are paced by wall time from frame 0
(the script's init), sent to matron as OSC (/remote/enc, /remote/key) or as Lua on
matron's stdin fifo (midi, grid, screen), and logged to OUTDIR/trace.jsonl.
Python 3.8+, stdlib only.
"""
import json
import socket
import struct
import sys
import time

FORMAT = "morns-inputs/1"
TOP_KEYS = {"format", "sample_rate", "duration_frames", "events"}
EVENT_KEYS = {"enc": {"n", "d"}, "key": {"n", "z"}, "midi": {"data"},
              "grid": {"x", "y", "z"}, "screen": set()}
MATRON_IN = "/tmp/matron.in"
MATRON_LOG = "/tmp/norns-logs/matron.log"


def load(path):
    """Parse and validate an input file; returns (sample_rate, duration_frames, events)."""
    try:
        with open(path) as f:
            doc = json.load(f)
    except (OSError, ValueError) as e:
        raise SystemExit("input: cannot read %s: %s" % (path, e))
    if not isinstance(doc, dict) or doc.get("format") != FORMAT:
        raise SystemExit("input: 'format' must be %r" % FORMAT)
    extra = sorted(set(doc) - TOP_KEYS)
    if extra:
        raise SystemExit("input: unknown top-level key(s): %s" % ", ".join(map(repr, extra)))
    rate = doc.get("sample_rate", 48000)
    if not isinstance(rate, int) or rate <= 0:
        raise SystemExit("input: bad sample_rate")
    events = doc.get("events")
    if not isinstance(events, list):
        raise SystemExit("input: 'events' must be an array")
    last = 0
    for i, e in enumerate(events):
        where = "events[%d]" % i
        if not isinstance(e, dict):
            raise SystemExit("input: %s is not an object" % where)
        fr = e.get("frame")
        if not isinstance(fr, int) or isinstance(fr, bool) or fr < 0:
            raise SystemExit("input: %s.frame must be an integer >= 0" % where)
        if fr < last:
            raise SystemExit("input: %s.frame goes backwards" % where)
        last = fr
        t = e.get("type")
        if t in EVENT_KEYS:
            extra = sorted(set(e) - EVENT_KEYS[t] - {"frame", "type"})
            if extra:
                raise SystemExit("input: %s (%s) has unknown field(s): %s" % (
                    where, t, ", ".join(map(repr, extra))))
        if t in ("enc", "key"):
            ok = _int(e.get("n"), 1, 3) and (
                _int(e.get("d"), -(1 << 20), 1 << 20) if t == "enc" else _int(e.get("z"), 0, 1))
        elif t == "midi":
            d = e.get("data")
            ok = isinstance(d, list) and 1 <= len(d) <= 3 and all(_int(b, 0, 255) for b in d)
        elif t == "grid":
            ok = _int(e.get("x"), 1, 256) and _int(e.get("y"), 1, 256) and _int(e.get("z"), 0, 1)
        elif t == "screen":
            ok = True
        else:
            raise SystemExit("input: %s has unknown type %r" % (where, t))
        if not ok:
            raise SystemExit("input: %s (%s) has bad fields" % (where, t))
    dur = doc.get("duration_frames", last + rate)
    if not isinstance(dur, int) or dur < last:
        raise SystemExit("input: duration_frames must be an integer >= the last event frame")
    return rate, dur, events


def _int(v, lo, hi):
    return isinstance(v, int) and not isinstance(v, bool) and lo <= v <= hi


def osc(path, *ints):
    def pad(b):
        return b + b"\0" * (4 - len(b) % 4)
    return (pad(path.encode()) + pad(b"," + b"i" * len(ints)) +
            b"".join(struct.pack(">i", i) for i in ints))


def uptime():
    with open("/proc/uptime") as f:
        return float(f.read().split()[0])


def main(argv):
    if len(argv) == 3 and argv[1] == "--validate":
        load(argv[2])
        return 0
    if len(argv) == 3 and argv[1] == "--seconds":  # run length, rounded up
        rate, dur, _ = load(argv[2])
        print(-(-dur // rate))
        return 0
    if len(argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    rate, dur, events = load(argv[1])
    out = argv[2]

    # Frame 0 is the script's init, as seen in matron's log.
    deadline = time.monotonic() + 180
    while True:
        try:
            with open(MATRON_LOG, errors="replace") as f:
                if any(line.startswith("# script init") for line in f):
                    break
        except OSError:
            pass
        if time.monotonic() > deadline:
            sys.stderr.write("drive: script never reached init\n")
            return 1
        time.sleep(0.1)
    t0 = time.monotonic()
    with open("/tmp/trace.t0", "w") as f:
        f.write("%.2f\n" % uptime())

    trace = open(out + "/trace.jsonl", "a")
    fifo = open(MATRON_IN, "w")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def frame():
        return int((time.monotonic() - t0) * rate)

    def log(**kw):
        kw["frame"] = frame()
        kw.setdefault("src", "driver")
        trace.write(json.dumps(kw, sort_keys=True) + "\n")
        trace.flush()

    def lua(code):
        fifo.write(code + "\n")
        fifo.flush()

    lua("dofile('/tmp/ref/trace.lua')")
    log(type="start", sample_rate=rate, duration_frames=dur)
    shots = 0
    for e in events:
        wait = t0 + e["frame"] / rate - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        t = e["type"]
        rec = dict(e)
        rec["scheduled"] = rec.pop("frame")
        if t == "enc":
            sock.sendto(osc("/remote/enc", e["n"], e["d"]), ("127.0.0.1", 10111))
        elif t == "key":
            sock.sendto(osc("/remote/key", e["n"], e["z"]), ("127.0.0.1", 10111))
        elif t == "midi":
            lua("_trace_midi({%s})" % ",".join(str(b) for b in e["data"]))
        elif t == "grid":
            lua("_trace_grid(%d,%d,%d)" % (e["x"], e["y"], e["z"]))
        else:
            shots += 1
            name = "screen-%03d.png" % shots
            lua("redraw(); _norns.screen_export_png('%s/%s')" % (out, name))
            rec["file"] = name
        log(**rec)
    wait = t0 + dur / rate - time.monotonic()
    if wait > 0:
        time.sleep(wait)
    log(type="end")
    trace.close()
    fifo.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
