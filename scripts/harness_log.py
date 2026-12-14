#!/usr/bin/env python3
"""Append to and validate the harness logs (HARNESS 1 and 8.1).

  harness_log.py friction [add] --kind K --what W --cost C --cause C --fix F [--ticket N] [--dry-run]
  harness_log.py ledger   [add] --outcome O [--ticket N] [--pr N] [--tokens N] [--rework N]
                                [--friction ID[,ID]] [--failed-cmd CMD]... [--notes T] [--dry-run]
  harness_log.py friction|ledger --validate [FILE]

Entries are checked against docs/harness/schemas/<log>.schema.json before they are
written, so the logs only ever hold valid lines. --ticket defaults to $MORNS_TICKET,
then to the number in a `ticket/<n>-...` branch name (a dry run falls
back to the placeholder "unknown"). Relative paths are taken from the current directory. Errors print as FILE:LINE: msg.
Uses only the standard library (python 3.8+); implements the JSON Schema subset the
two schemas use.
"""
import argparse
import datetime
import json
import os
import re
import secrets
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HARNESS = os.path.join(ROOT, "docs", "harness")


def schema_path(log):
    return os.path.join(HARNESS, "schemas", log + ".schema.json")


def default_file(log):
    return os.path.join(HARNESS, log + ".jsonl")


# --- JSON Schema subset -------------------------------------------------------

def type_ok(value, t):
    if t == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if t == "string":
        return isinstance(value, str)
    if t == "object":
        return isinstance(value, dict)
    if t == "array":
        return isinstance(value, list)
    raise ValueError("schema type not supported: " + t)


def check(value, schema, where):
    """Return a list of error strings for value against schema."""
    errs = []
    if "oneOf" in schema:
        n = sum(1 for s in schema["oneOf"] if not check(value, s, where))
        if n != 1:
            errs.append("%s: %r matches %d of the allowed forms (need exactly 1)" % (where, value, n))
        return errs
    if "type" in schema and not type_ok(value, schema["type"]):
        return ["%s: expected %s, got %r" % (where, schema["type"], value)]
    if "enum" in schema and value not in schema["enum"]:
        errs.append("%s: %r not one of %s" % (where, value, ", ".join(schema["enum"])))
    if "pattern" in schema and isinstance(value, str) and not re.fullmatch(schema["pattern"], value):
        errs.append("%s: %r does not match %s" % (where, value, schema["pattern"]))
    if "minLength" in schema and isinstance(value, str) and len(value.strip()) < schema["minLength"]:
        errs.append("%s: must not be empty or blank" % where)
    if "minimum" in schema and isinstance(value, int) and value < schema["minimum"]:
        errs.append("%s: %r below minimum %r" % (where, value, schema["minimum"]))
    if isinstance(value, list) and "items" in schema:
        for i, item in enumerate(value):
            errs += check(item, schema["items"], "%s[%d]" % (where, i))
    if isinstance(value, dict) and "properties" in schema:
        props = schema["properties"]
        for key in schema.get("required", []):
            if key not in value:
                errs.append("%s: missing required field %r" % (where, key))
        for key, v in value.items():
            if key in props:
                errs += check(v, props[key], key)
            elif schema.get("additionalProperties", True) is False:
                errs.append("unknown field %r (allowed: %s)" % (key, ", ".join(props)))
    return errs


def load_schema(log):
    with open(schema_path(log), encoding="utf-8") as f:
        return json.load(f)


def read_entries(path):
    """Yield (lineno, text) for each line of a JSONL file."""
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            yield n, line.rstrip("\n")


def friction_ids(path):
    ids = set()
    if os.path.exists(path):
        for _, text in read_entries(path):
            try:
                ids.add(json.loads(text).get("id"))
            except (ValueError, AttributeError):
                pass
    return ids


def entry_errors(log, entry, schema, seen_ids, known_friction):
    errs = check(entry, schema, "entry")
    if errs:
        return [e[len("entry: "):] if e.startswith("entry: ") else e for e in errs]
    if log == "friction":
        if entry["id"] in seen_ids:
            errs.append("duplicate id %r" % entry["id"])
    elif known_friction is not None:
        for fid in entry.get("friction", []):
            if fid not in known_friction:
                errs.append("friction id %r not found in the friction log" % fid)
    return errs


def validate(log, path, friction_file):
    if not os.path.exists(path):
        print("%s: no such file" % path)
        return 1
    schema = load_schema(log)
    known = friction_ids(friction_file) if log == "ledger" else None
    seen, bad, count = set(), 0, 0
    for n, text in read_entries(path):
        count += 1
        try:
            entry = json.loads(text)
        except ValueError as e:
            print("%s:%d: not a JSON object: %s" % (path, n, e))
            bad += 1
            continue
        for err in entry_errors(log, entry, schema, seen, known):
            print("%s:%d: %s" % (path, n, err))
            bad += 1
        if isinstance(entry, dict) and "id" in entry:
            seen.add(entry["id"])
    if bad:
        print("%s: FAIL (%d error(s) in %d entries)" % (os.path.relpath(path), bad, count))
        return 1
    print("%s: OK (%d entries)" % (os.path.relpath(path), count))
    return 0


# --- add ----------------------------------------------------------------------

def infer_ticket(arg, dry_run=False):
    t = arg or os.environ.get("MORNS_TICKET", "")
    if not t:
        try:
            branch = subprocess.check_output(
                ["git", "-C", ROOT, "rev-parse", "--abbrev-ref", "HEAD"],
                stderr=subprocess.DEVNULL, universal_newlines=True).strip()
        except (OSError, subprocess.CalledProcessError):
            branch = ""
        m = re.match(r"ticket/([0-9]+)-", branch)
        t = m.group(1) if m else ""
    if not t and dry_run:
        print("warning: no ticket found; using placeholder 'unknown' (dry run only)", file=sys.stderr)
        t = "unknown"
    if not t:
        sys.exit("error: no ticket: pass --ticket N (or a slug), set MORNS_TICKET, "
                 "or run on a ticket/<n>-... branch")
    return int(t) if t.isdigit() else t


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def build_entry(log, a):
    if log == "friction":
        t = a.time or now()
        e = {"id": "f-%s-%s" % (t[:10].replace("-", ""), secrets.token_hex(2))}
        e.update(ticket=infer_ticket(a.ticket, a.dry_run), time=t, kind=a.kind,
                 what=a.what, cost=a.cost, cause=a.cause, fix=a.fix)
        if a.notes:
            e["notes"] = a.notes
        return {k: v for k, v in e.items() if v is not None}
    e = {"ticket": infer_ticket(a.ticket, a.dry_run), "time": a.time or now()}
    for key in ("start", "end", "outcome", "pr", "tokens", "rework"):
        if getattr(a, key) is not None:
            e[key] = getattr(a, key)
    if a.failed_cmd:
        e["failed_commands"] = a.failed_cmd
    if a.friction:
        e["friction"] = [x for f in a.friction for x in f.split(",") if x]
    if a.notes:
        e["notes"] = a.notes
    if a.extra:
        try:
            e["extra"] = json.loads(a.extra)
        except ValueError as err:
            sys.exit("error: --extra is not JSON: %s" % err)
    return e


def add(log, a):
    entry = build_entry(log, a)
    path = a.file or default_file(log)
    seen = friction_ids(path) if log == "friction" else set()
    known = friction_ids(a.friction_file) if log == "ledger" else None
    errs = entry_errors(log, entry, load_schema(log), seen, known)
    line = json.dumps(entry, ensure_ascii=False)
    if errs:
        for err in errs:
            print("error: %s" % err, file=sys.stderr)
        print("rejected: %s" % line, file=sys.stderr)
        return 1
    if a.dry_run:
        print(line)
        return 0
    needs_nl = os.path.exists(path) and os.path.getsize(path) > 0
    if needs_nl:
        with open(path, "rb") as f:
            f.seek(-1, os.SEEK_END)
            needs_nl = f.read(1) != b"\n"
    with open(path, "a", encoding="utf-8") as f:
        f.write(("\n" if needs_nl else "") + line + "\n")
    # Print what a caller needs next: the friction id to cite, or the line written.
    print(entry["id"] if log == "friction" else line)
    return 0


def parser(log):
    p = argparse.ArgumentParser(prog="just " + log, description=__doc__.split("\n")[0])
    p.add_argument("action", nargs="?", choices=["add"], help="optional; adding is the default")
    p.add_argument("--validate", nargs="?", const="", metavar="FILE",
                   help="validate FILE (default: the committed log) and exit")
    p.add_argument("--file", help="log to append to (default docs/harness/%s.jsonl)" % log)
    p.add_argument("--friction-file", default=default_file("friction"),
                   help="friction log that ledger friction ids must exist in")
    p.add_argument("--dry-run", action="store_true", help="print the entry, write nothing")
    p.add_argument("--ticket", help="issue number or slug (default: from MORNS_TICKET or branch)")
    p.add_argument("--time", help="ISO 8601 (default: now, UTC)")
    p.add_argument("--notes")
    if log == "friction":
        p.add_argument("--kind")
        p.add_argument("--what")
        p.add_argument("--cost")
        p.add_argument("--cause")
        p.add_argument("--fix")
    else:
        p.add_argument("--outcome")
        p.add_argument("--pr", type=int)
        p.add_argument("--tokens", type=int)
        p.add_argument("--rework", type=int)
        p.add_argument("--start")
        p.add_argument("--end")
        p.add_argument("--friction", action="append", help="friction id(s), comma-separated or repeated")
        p.add_argument("--failed-cmd", action="append", help="a failed command (repeatable)")
        p.add_argument("--extra", help="JSON object of facts with no field of their own")
    return p


def main(argv):
    if not argv or argv[0] not in ("friction", "ledger"):
        sys.exit("usage: harness_log.py friction|ledger [add] [options] | --validate [FILE]")
    log = argv[0]
    a = parser(log).parse_args(argv[1:])
    if a.validate is not None:
        return validate(log, a.validate or default_file(log), a.friction_file)
    return add(log, a)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
