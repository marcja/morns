"""Generate docs/generated/upstream-map.md (HARNESS §3).

A file + symbol index of the upstream code morns ports or embeds, so agents open
the right file at the right line instead of reading whole files:
  - matron, crone and softcut: every C/C++ file under the directories in TREES;
  - SuperCollider: a curated list (CURATED) of the server driver and file I/O files.
Symbols come from tools/gen/csource.py (column-0 function definitions plus
class/struct/enum/union definitions).

Run through tools/gen/gen.py (`just gen`). stdlib only; macOS /usr/bin/python3 (3.9).
"""

import os

import csource

OUTPUT = "upstream-map.md"
EXTS = (".c", ".cc", ".cpp", ".h", ".hpp")

# (heading, what it is, submodule, [directories walked recursively])
TREES = [
    ("matron", "norns' Lua host: weaver (the `_norns` bindings), events, clocks, metros, screen, devices",
     "norns", ["third_party/norns/matron/src"]),
    ("crone", "norns' audio process: mixer, tape, effects, OSC interface; hosts softcut",
     "norns", ["third_party/norns/crone/src"]),
    ("softcut", "softcut-lib: the buffer/voice DSP crone drives",
     "norns", ["third_party/norns/crone/softcut/softcut-lib/include",
               "third_party/norns/crone/softcut/softcut-lib/src"]),
]

# (heading, what it is, submodule, [(path, note)])
CURATED = [
    ("SuperCollider: server driver",
     "the World and its audio driver, which morns replaces with an embedded driver (DESIGN §5.6)",
     "supercollider", [
         ("third_party/supercollider/include/server/SC_WorldOptions.h", "WorldOptions and the World_* C API"),
         ("third_party/supercollider/include/plugin_interface/SC_World.h", "struct World"),
         ("third_party/supercollider/server/scsynth/SC_HiddenWorld.h", "HiddenWorld: driver, NRT, ports"),
         ("third_party/supercollider/server/scsynth/SC_World.cpp", "World_New, World_Cleanup, buffers, plugins"),
         ("third_party/supercollider/server/scsynth/SC_CoreAudio.h", "SC_AudioDriver base class"),
         ("third_party/supercollider/server/scsynth/SC_CoreAudio.cpp", "SC_AudioDriver and the CoreAudio driver"),
         ("third_party/supercollider/server/scsynth/SC_AU.cpp", "AudioUnit driver: the model for the morns driver"),
         ("third_party/supercollider/server/scsynth/SC_TimeDLL.hpp", "DLL that anchors oscTime to the wall clock"),
         ("third_party/supercollider/server/scsynth/SC_Jack.cpp", "JACK driver (what norns runs)"),
         ("third_party/supercollider/server/scsynth/SC_ComPort.cpp", "OSC UDP/TCP ports"),
         ("third_party/supercollider/server/scsynth/SC_Lib_Cintf.cpp", "UGen plugin loading, command table"),
         ("third_party/supercollider/server/scsynth/scsynth_main.cpp", "command-line scsynth"),
     ]),
    ("SuperCollider: file I/O",
     "buffer read/write, disk streaming and paths: what the norns home path translation touches",
     "supercollider", [
         ("third_party/supercollider/server/scsynth/SC_MiscCmds.cpp", "OSC command handlers (meth_b_read, ...)"),
         ("third_party/supercollider/server/scsynth/SC_SequencedCommand.h", "async (staged) commands"),
         ("third_party/supercollider/server/scsynth/SC_SequencedCommand.cpp", "b_read, b_write, b_alloc*, ..."),
         ("third_party/supercollider/server/plugins/DiskIO_UGens.cpp", "DiskIn, DiskOut, VDiskIn and the disk thread"),
         ("third_party/supercollider/include/plugin_interface/SC_SndBuf.h", "SndBuf"),
         ("third_party/supercollider/common/SC_SndFileHelpers.hpp", "libsndfile helpers"),
         ("third_party/supercollider/common/SC_Filesystem.hpp", "SC_Filesystem"),
         ("third_party/supercollider/common/SC_Filesystem_macos.cpp", "SC_Filesystem, macOS"),
     ]),
]


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def _walk(root, rel):
    out = []
    for dp, dn, fn in os.walk(os.path.join(root, rel)):
        dn[:] = sorted(dn)
        for f in sorted(fn):
            if f.endswith(EXTS):
                out.append(os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/"))
    return sorted(out)


def file_entry(root, rel, note=None):
    """Markdown lines for one file: heading, optional note, types, functions."""
    path = os.path.join(root, rel)
    if not os.path.isfile(path):
        raise SystemExit("upstream_map: %s is missing (run `just worktree-init`)" % rel)
    text = _read(path)
    syms = csource.symbols(text)
    o = ["### `%s`" % rel, ""]
    summary = "%d lines" % text.count("\n")
    o.append("%s. %s" % (note, summary) if note else summary)
    types = ["`%s` %d" % (n, ln) for ln, k, n in syms if k == "type"]
    funcs = ["`%s` %d" % (n, ln) for ln, k, n in syms if k == "func"]
    if types:
        o += ["", "Types: " + ", ".join(types)]
    if funcs:
        o += ["", "Functions: " + ", ".join(funcs)]
    o.append("")
    return o


def render(root, pins):
    """pins: {"norns": sha, "supercollider": sha}."""
    o = ["# Upstream map", "",
         "<!-- Generated by tools/gen/upstream_map.py. Do not edit; run `just gen`. -->", "",
         "Where things live in `third_party/norns` (at `%s`) and `third_party/supercollider`"
         % pins["norns"],
         "(at `%s`). Each file lists its types and functions with the line they start on, so"
         % pins["supercollider"],
         "read around the symbol instead of the whole file. The `_norns.*` API itself is in",
         "`docs/generated/norns-api-coverage.md`. Symbols are found by heuristics",
         "(`tools/gen/csource.py`): column-0 function definitions and named class/struct/enum",
         "definitions; methods defined inside a class body are not listed.", "",
         "## Contents", ""]
    groups = [(h, d, sub, [(p, None) for rel in dirs for p in _walk(root, rel)]) for h, d, sub, dirs in TREES]
    groups += CURATED
    for h, d, _, files in groups:
        o.append("- %s (%d files): %s" % (h, len(files), d))
    o.append("")
    for h, d, _, files in groups:
        if not files:
            raise SystemExit("upstream_map: no files for %s (run `just worktree-init`)" % h)
        o += ["## %s" % h, "", d[0].upper() + d[1:] + ".", ""]
        for rel, note in files:
            o += file_entry(root, rel, note)
    while o and o[-1] == "":
        o.pop()
    return "\n".join(o) + "\n"
