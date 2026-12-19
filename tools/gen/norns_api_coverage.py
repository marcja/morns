"""Generate docs/generated/norns-api-coverage.md (HARNESS §3).

Inputs (all read-only):
  third_party/norns/matron/src/weaver.c   every lua_register_norns(...) call, the
                                          luaL_Reg tables passed to lua_register_norns_class,
                                          and the _norns.* callbacks matron invokes
  third_party/norns/lua/**/*.lua          Lua callers and Lua-side definitions
  tools/survey/scan.json                  per-repo flags, `_norns.*` calls and core modules required
  overlay/**, engine/**                   morns status of each function and module

Status rules: tools/gen/README.md.

Run through tools/gen/gen.py (`just gen`). stdlib only; macOS /usr/bin/python3 (3.9).
"""

import json
import os
import re

import csource

OUTPUT = "norns-api-coverage.md"
WEAVER = "third_party/norns/matron/src/weaver.c"
LUA = "third_party/norns/lua"
SCAN = "tools/survey/scan.json"
STATUSES = ("ported", "shimmed", "stubbed", "missing")

# scan.py flag -> the lua/core module it implies (tools/survey/scan.py).
FLAG_MODULE = {
    "arc": "core/arc", "audio_tape": "core/audio", "clock": "core/clock", "crow": "core/crow",
    "grid": "core/grid", "hid": "core/hid", "keyboard": "core/keyboard", "midi": "core/midi",
    "mods": "core/mods", "osc": "core/osc", "png": "core/screen", "softcut": "core/softcut",
}

_C_EXTS = (".c", ".cc", ".cpp", ".h", ".hpp", ".m", ".mm")
_REG = re.compile(r'\blua_register_norns\(\s*"(\w+)"\s*,\s*&?\s*(\w+)\s*\)')
_REG_CLASS = re.compile(r"\blua_register_norns_class\(\s*\w+\s*,\s*(\w+)\s*,\s*(\w+)\s*\)")
_REG_TABLE = re.compile(r"\bluaL_Reg\s+(\w+)\s*\[\s*\]\s*=\s*\{")
_REG_ENTRY = re.compile(r'\{\s*"(\w+)"\s*,\s*&?\s*(\w+)\s*\}')
_SECTION = re.compile(r"^\s*//\s*([^()]+?)\s*$")
_CB_PUSH = re.compile(r'\b_push_norns_func\(\s*"(\w+)"\s*,\s*"(\w+)"\s*\)')
_CB_GET = re.compile(r'\blua_getglobal\(\s*\w+\s*,\s*"_norns"\s*\)\s*;\s*lua_getfield\(\s*\w+\s*,\s*-1\s*,\s*"(\w+)"\s*\)')
_MARKER = re.compile(r"@morns\b[ \t]*(\S*)[ \t]*(\S*)")
_GLOBAL = re.compile(r'\blua_getglobal\(\s*\w+\s*,\s*"(\w+)"\s*\)\s*;(?:\s*lua_getfield\(\s*\w+\s*,\s*-1\s*,\s*"(\w+)"\s*\))?')
_LUA_DEF = re.compile(r"(?:\b_norns\.([\w.]+)\s*=(?!=)|\bfunction\s+_norns\.([\w.]+))")
_LUA_USE = re.compile(r"\b_norns\.(\w+)\b(?!\s*=[^=])")


def _reg_tables(src):
    """{table name: [(entry name, cfunc, line)]} for every luaL_Reg table."""
    tables = {}
    for m in _REG_TABLE.finditer(src):
        end = src.find("};", m.end())
        body_start = m.end()
        entries = []
        for e in _REG_ENTRY.finditer(src, body_start, end):
            entries.append((e.group(1), e.group(2), csource.line_of(src, e.start())))
        tables[m.group(1)] = entries
    return tables


def parse_registrations(text):
    """Every _norns.* function weaver.c registers, in registration order.

    Returns dicts: name, cfunc, line (of the call or luaL_Reg entry), section (the
    nearest preceding `// comment` in the raw source), via (luaL_Reg table or None).
    Registrations inside comments are ignored.
    """
    src = csource.strip_comments(text)
    raw = text.split("\n")
    tables = _reg_tables(src)
    events = [(m.start(), "reg", m) for m in _REG.finditer(src)]
    events += [(m.start(), "class", m) for m in _REG_CLASS.finditer(src)]
    events.sort(key=lambda e: e[0])
    regs = []
    for pos, kind, m in events:
        line = csource.line_of(src, pos)
        section = ""
        for k in range(line - 2, -1, -1):
            s = _SECTION.match(raw[k])
            if s:
                section = s.group(1)
                break
        if kind == "reg":
            regs.append({"name": m.group(1), "cfunc": m.group(2), "line": line,
                         "section": section, "via": None})
        else:
            for name, cfunc, eline in tables.get(m.group(2), []):
                regs.append({"name": name, "cfunc": cfunc, "line": eline,
                             "section": section, "via": m.group(2)})
    return regs


def parse_class_methods(text):
    """Methods of classes registered with lua_register_norns_class (e.g. image)."""
    src = csource.strip_comments(text)
    tables = _reg_tables(src)
    out = []
    for m in _REG_CLASS.finditer(src):
        for name, cfunc, line in tables.get(m.group(1), []):
            out.append({"name": name, "cfunc": cfunc, "line": line, "table": m.group(1)})
    return out


def parse_callbacks(text):
    """_norns.* Lua functions that matron calls: [{name (dotted), sites: [(line, C function)]}]."""
    src = csource.strip_comments(text)
    funcs = [(ln, n) for ln, k, n in csource.symbols(text) if k == "func"]
    found = [(m.start(), m.group(1) + "." + m.group(2)) for m in _CB_PUSH.finditer(src)]
    found += [(m.start(), m.group(1)) for m in _CB_GET.finditer(src)]
    return _sites(src, funcs, found)


def _sites(src, funcs, found):
    """Merge (pos, name) hits by name: [{name, sites: [(line, enclosing C function)]}]."""
    out, index = [], {}
    for pos, name in sorted(found):
        line = csource.line_of(src, pos)
        handler = ""
        for fl, fn in funcs:
            if fl <= line:
                handler = fn
        if name not in index:
            index[name] = {"name": name, "sites": []}
            out.append(index[name])
        index[name]["sites"].append((line, handler))
    return out


def parse_other_globals(text):
    """Lua globals other than _norns that matron calls (e.g. clock.resume, refresh)."""
    src = csource.strip_comments(text)
    funcs = [(ln, n) for ln, k, n in csource.symbols(text) if k == "func"]
    found = [(m.start(), m.group(1) + ("." + m.group(2) if m.group(2) else ""))
             for m in _GLOBAL.finditer(src) if m.group(1) != "_norns"]
    return _sites(src, funcs, found)


def _walk(root, rel, exts):
    base = os.path.join(root, rel)
    for dp, dn, fn in os.walk(base):
        dn[:] = sorted(d for d in dn if not d.startswith("."))
        for f in sorted(fn):
            if f.endswith(exts):
                yield os.path.join(dp, f)


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def scan_markers(root):
    """Every `@morns <status> <target>` marker in overlay/ and engine/ sources.

    [{status, target, where}] in path order; validate with marker_problems.
    """
    out = []
    for rel in ("overlay", "engine"):
        for p in _walk(root, rel, _C_EXTS + (".lua",)):
            text = _read(p)
            for m in _MARKER.finditer(text):
                out.append({"status": m.group(1), "target": m.group(2),
                            "where": "%s:%d" % (os.path.relpath(p, root).replace(os.sep, "/"),
                                                csource.line_of(text, m.start()))})
    return out


def known_targets(root):
    """Every valid marker target: registered functions, callbacks, lua/core modules."""
    text = _read(os.path.join(root, WEAVER))
    known = {"_norns." + r["name"] for r in parse_registrations(text)}
    known |= {"_norns." + c["name"] for c in parse_callbacks(text)}
    known |= {m for m, _ in core_modules(root)}
    return known


def marker_problems(markers, known):
    """Problem strings for markers with a bad status, an unknown target, or conflicting statuses."""
    problems, seen = [], {}
    for mk in markers:
        if mk["status"] not in STATUSES[:3]:
            problems.append("bad marker status %r at %s (want ported, shimmed or stubbed)"
                            % (mk["status"], mk["where"]))
        elif mk["target"] not in known:
            problems.append("marker target %r at %s is not a registered _norns function, "
                            "callback or core module" % (mk["target"], mk["where"]))
        else:
            seen.setdefault(mk["target"], []).append(mk)
    for target in sorted(seen):
        if len({mk["status"] for mk in seen[target]}) > 1:
            problems.append("conflicting markers for %s: %s" % (target, ", ".join(
                "%s at %s" % (mk["status"], mk["where"]) for mk in seen[target])))
    return problems


STUB_FILES = ("stubs.c", "oracle_stub.c")
_CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")


_STUB_CALL = re.compile(r"\b(?:STUB|morns_stub_once)\s*\(")


def stub_functions(root):
    """Names of functions in engine/platform/{stubs,oracle_stub}.c whose body calls STUB( or morns_stub_once(.

    A function defined there without such a call is a real implementation (e.g. platform()).
    Static helpers are included; they are never registered, so they never match a body call.
    """
    names = set()
    for f in STUB_FILES:
        p = os.path.join(root, "engine", "platform", f)
        if not os.path.isfile(p):
            continue
        text = _read(p)
        lines = csource.strip_comments(text).split("\n")
        funcs = [(ln, n) for ln, k, n in csource.symbols(text) if k == "func"]
        for i, (ln, name) in enumerate(funcs):
            end = funcs[i + 1][0] - 1 if i + 1 < len(funcs) else len(lines)
            if _STUB_CALL.search("\n".join(lines[ln - 1:end])):
                names.add(name)
    return names


def stub_backed(text, regs, stubs):
    """Registered C functions (cfunc names) in text whose body calls a function in stubs."""
    if not stubs:
        return set()
    src = csource.strip_comments(text)
    funcs = [(ln, n) for ln, k, n in csource.symbols(text) if k == "func"]
    lines = src.split("\n")
    out = set()
    for i, (ln, name) in enumerate(funcs):
        if name not in {r["cfunc"] for r in regs}:
            continue
        end = funcs[i + 1][0] - 1 if i + 1 < len(funcs) else len(lines)
        calls = set(_CALL.findall("\n".join(lines[ln - 1:end])))
        if (calls - {name}) & stubs:
            out.add(name)
    return out


def scan_status(root, registered=()):
    """{target: status} for `_norns.<name>` and `core/<module>` targets with a non-missing status.

    registered: names of C-registered _norns functions. Only those count as shimmed when
    overlay/lua assigns them; callbacks are defined in Lua upstream too, so a Lua definition
    of one is not a shim.
    """
    ported, shimmed = set(), set()
    registered = set(registered)
    stubbed = set()
    stubs = stub_functions(root)
    for p in _walk(root, "engine", _C_EXTS):
        text = _read(p)
        regs = parse_registrations(text)
        ported.update("_norns." + r["name"] for r in regs)
        backed = stub_backed(text, regs, stubs)
        stubbed.update("_norns." + r["name"] for r in regs if r["cfunc"] in backed)
        ported.update("_norns." + c["name"] for c in parse_callbacks(text))
    for p in _walk(root, "overlay", (".lua",)):
        for m in _LUA_DEF.finditer(_strip_lua_comments(_read(p))):
            name = m.group(1) or m.group(2)
            if name in registered:
                shimmed.add("_norns." + name)
    core = os.path.join(root, "overlay", "lua", "core")
    for p in _walk(root, os.path.join("overlay", "lua", "core"), (".lua",)):
        shimmed.add("core/" + os.path.relpath(p, core)[: -len(".lua")].replace(os.sep, "/"))
    status = {}
    for t in shimmed:
        status[t] = "shimmed"
    for t in ported:
        status[t] = "ported"
    for t in stubbed:
        status[t] = "stubbed"
    for mk in scan_markers(root):
        if mk["status"] in STATUSES[:3]:
            status[mk["target"]] = mk["status"]
    return status


def core_modules(root):
    """[(core/<module>, line count)] for every lua/core/**/*.lua."""
    core_dir = os.path.join(root, LUA, "core")
    out = []
    for p in _walk(root, LUA + "/core", (".lua",)):
        rel = os.path.relpath(p, core_dir).replace(os.sep, "/")
        out.append(("core/" + rel[: -len(".lua")], _read(p).count("\n")))
    return out


def _strip_lua_comments(text):
    text = re.sub(r"--\[(=*)\[.*?\]\1\]", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    return re.sub(r"--[^\n]*", "", text)


def load_survey(path):
    """{"repos", "flags", "calls", "modules"} from tools/survey/scan.json.

    flags/calls/modules map a scan flag, `_norns.` name or core module to the sorted repos using it.
    """
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    flags, calls, modules = {}, {}, {}
    for repo in sorted(data):
        for fl in data[repo].get("flags", []):
            flags.setdefault(fl, []).append(repo)
        for name in data[repo].get("norns_calls", []):
            calls.setdefault(name, []).append(repo)
        for mod in data[repo].get("core_modules", []):
            modules.setdefault(mod, []).append(repo)
    return {"repos": len(data), "flags": flags, "calls": calls, "modules": modules}


def scan_lua(root):
    """(uses, defs): {name: {file}} of _norns.<name> uses, {dotted: [file:line]} of definitions."""
    base = os.path.join(root, LUA)
    uses, defs = {}, {}
    for p in _walk(root, LUA, (".lua",)):
        rel = os.path.relpath(p, base).replace(os.sep, "/")
        if "test" in rel.split("/")[:-1]:
            continue
        src = _strip_lua_comments(_read(p))
        for m in _LUA_USE.finditer(src):
            uses.setdefault(m.group(1), set()).add(rel)
        for m in _LUA_DEF.finditer(src):
            name = m.group(1) or m.group(2)
            defs.setdefault(name, []).append("%s:%d" % (rel, csource.line_of(src, m.start())))
    return uses, defs


def _code(s):
    return "`%s`" % s


def _site_list(entry):
    return ", ".join(":%d (`%s`)" % (ln, h) for ln, h in entry["sites"])


def _status_counts(statuses):
    return " · ".join("%s %d" % (s, statuses.count(s)) for s in STATUSES)


def render(root, pin):
    text = _read(os.path.join(root, WEAVER))
    regs = parse_registrations(text)
    methods = parse_class_methods(text)
    callbacks = parse_callbacks(text)
    defs_c = {n: ln for ln, k, n in csource.symbols(text) if k == "func"}
    status = scan_status(root, {r["name"] for r in regs})
    others = parse_other_globals(text)
    survey = load_survey(os.path.join(root, SCAN))
    uses, defs_lua = scan_lua(root)
    norns_repos = survey["flags"].get("_norns", [])
    modules = core_modules(root)
    reg_names = {r["name"] for r in regs}
    cb_names = {c["name"] for c in callbacks}
    lua_only = sorted(n for n in defs_lua if n not in reg_names and n not in cb_names)

    def st(target):
        return status.get(target, "missing")

    o = []
    w = o.append
    w("# norns API coverage")
    w("")
    w("<!-- Generated by tools/gen/norns_api_coverage.py. Do not edit; run `just gen`. -->")
    w("")
    w("Every `_norns.*` function matron registers, every `_norns.*` callback it invokes, and every")
    w("Lua core module, with its morns status. Source: norns at `%s` (`third_party/norns`)." % pin)
    w("Line numbers point into `%s` unless a path is given; Lua paths are under `%s/`" % (WEAVER, LUA))
    w("(its `test/` directories are left out).")
    w("")
    w("Status: **ported** (engine/ registers or invokes it), **shimmed** (overlay/lua replaces it),")
    w("**stubbed** (registered, but its C backend is a stub in `engine/platform/stubs.c` or `oracle_stub.c`), **missing**. A marker comment")
    w("`@morns <status> _norns.<name>` or `@morns <status> core/<module>` in overlay/ or engine/")
    w("overrides the inferred status. Rules: `tools/gen/README.md`.")
    w("")
    w("## Summary")
    w("")
    w("| Kind | Count | Status |")
    w("|---|---|---|")
    w("| `_norns.*` functions | %d | %s |" % (len(regs), _status_counts([st("_norns." + r["name"]) for r in regs])))
    w("| `_norns.*` callbacks | %d | %s |" % (len(callbacks), _status_counts([st("_norns." + c["name"]) for c in callbacks])))
    w("| Lua core modules | %d | %s |" % (len(modules), _status_counts([st(m) for m, _ in modules])))
    w("")
    w("Survey: %d of %d catalog repos call `_norns.*` directly (listed at the end)." % (len(norns_repos), survey["repos"]))
    w("The Survey column counts the catalog repos that mention that `_norns.` name in their Lua")
    w("(`tools/survey/scan.json`, `norns_calls`), comments excluded.")
    w("")
    w("## `_norns.*` functions (%d)" % len(regs))
    w("")
    w("Registered in `w_init`. Section is the comment above the registration in `weaver.c`.")
    w("C function line is its definition in `weaver.c`.")
    w("")
    w("| Function | Status | Section | Registered | C function | Lua callers | Survey |")
    w("|---|---|---|---|---|---|---|")
    for r in regs:
        cdef = defs_c.get(r["cfunc"])
        cfunc = _code(r["cfunc"]) + (" :%d" % cdef if cdef else "")
        callers = ", ".join(_code(c) for c in sorted(uses.get(r["name"], ()))) or "—"
        where = ":%d" % r["line"] + (" (%s)" % _code(r["via"]) if r["via"] else "")
        w("| `_norns.%s` | %s | %s | %s | %s | %s | %d |" % (
            r["name"], st("_norns." + r["name"]), r["section"], where, cfunc, callers,
            len(survey["calls"].get(r["name"], ()))))
    w("")
    w("### Methods of classes registered with `lua_register_norns_class`")
    w("")
    w("| Method | Table | Entry | C function |")
    w("|---|---|---|---|")
    for m in methods:
        cdef = defs_c.get(m["cfunc"])
        w("| `%s` | `%s` | :%d | %s |" % (m["name"], m["table"], m["line"],
                                          _code(m["cfunc"]) + (" :%d" % cdef if cdef else "")))
    w("")
    w("## `_norns.*` callbacks matron invokes (%d)" % len(callbacks))
    w("")
    w("Lua defines these; matron calls them from the C handler named here.")
    w("")
    w("| Callback | Status | Invoked (C handler) | Lua definitions |")
    w("|---|---|---|---|")
    for c in callbacks:
        ldefs = ", ".join(_code(d) for d in defs_lua.get(c["name"], [])) or "—"
        w("| `_norns.%s` | %s | %s | %s |" % (c["name"], st("_norns." + c["name"]), _site_list(c), ldefs))
    w("")
    w("### Other Lua globals matron calls (%d)" % len(others))
    w("")
    w("Outside `_norns`, so they have no status here; port them with the callbacks above.")
    w("")
    w("| Global | Invoked (C handler) |")
    w("|---|---|")
    for c in others:
        w("| `%s` | %s |" % (c["name"], _site_list(c)))
    w("")
    w("## `_norns.*` defined only in Lua (%d)" % len(lua_only))
    w("")
    w("Neither registered nor invoked by matron: Lua helpers or state hung on `_norns`.")
    w("")
    w("| Name | Lua definitions |")
    w("|---|---|")
    for n in lua_only:
        w("| `_norns.%s` | %s |" % (n, ", ".join(_code(d) for d in defs_lua[n])))
    w("")
    w("## Lua core modules (%d)" % len(modules))
    w("")
    w("Under `%s/core/`. Survey: repos that `require` the module, then repos whose scan flag implies it (`tools/survey/scan.py`)." % LUA)
    w("")
    w("| Module | Status | Lines | Survey |")
    w("|---|---|---|---|")
    mod_flags = {}
    for fl, mod in FLAG_MODULE.items():
        mod_flags.setdefault(mod, []).append(fl)
    for mod, nlines in modules:
        cells = ["%d (`require`)" % len(survey["modules"].get(mod, ()))]
        cells += ["%d (`%s`)" % (len(survey["flags"].get(fl, [])), fl) for fl in sorted(mod_flags.get(mod, []))]
        w("| `%s` | %s | %d | %s |" % (mod, st(mod), nlines, ", ".join(cells) or "—"))
    w("")
    w("## Survey repos that call `_norns.*` directly (%d)" % len(norns_repos))
    w("")
    w(", ".join(_code(r) for r in norns_repos) if norns_repos else "None.")
    return "\n".join(o) + "\n"
