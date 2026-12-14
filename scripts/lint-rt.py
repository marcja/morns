#!/usr/bin/env python3
"""RT-safety lint for engine/rt/ (ticket #9; engine/CLAUDE.md "Rules").

Text-based so it runs on Linux without Apple clang. Per C/C++/ObjC file under
the given dir (default engine/rt):
  - every function definition carries [[clang::nonblocking]]
  - no malloc/calloc/realloc/free, new, delete (`= delete` is fine)
  - no std::mutex or other locks, condition variables, pthread mutexes
  - no printf family, puts, NSLog, iostreams
  - no std::string / std::to_string (std::string_view is fine)
  - no Objective-C (.m/.mm files, @-directives, #import, NSxxx, objc_xxx)
Comments and string literals are blanked before matching.
Usage: lint-rt.py [dir]   Exit: 0 clean, 1 findings, 2 bad usage.
"""
import os
import re
import sys

EXTS = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".m", ".mm")
FORBIDDEN = [
    (r"\b(malloc|calloc|realloc|free|aligned_alloc|posix_memalign)\s*\(", "allocation ({0})"),
    (r"\bnew\b", "allocation (new)"),
    (r"(?<!=)(?<!=\s)\bdelete\b", "allocation (delete)"),
    (r"\bstd::(recursive_|timed_|shared_)?mutex\b", "lock ({0})"),
    (r"\bstd::(lock_guard|unique_lock|scoped_lock|shared_lock|condition_variable\w*)\b", "lock ({0})"),
    (r"\bpthread_(mutex|cond|rwlock)\w*", "lock ({0})"),
    (r"\b(v?f?printf|v?s?n?printf|puts|fputs|NSLog)\s*\(", "printf/logging ({0})"),
    (r"\bstd::(cout|cerr|clog)\b", "logging ({0})"),
    (r"\bstd::(to_string|string|wstring|u8string)\b(?!_view)", "std::string ({0})"),
    (r"@(interface|implementation|autoreleasepool|selector|protocol|class|try|synchronized)\b", "Objective-C ({0})"),
    (r"\b(NS[A-Z]\w+|objc_\w+|dispatch_\w+)\b", "Objective-C/GCD ({0})"),
]
NOT_FUNC = ("if", "for", "while", "switch", "catch", "else", "do", "try")
SCOPE = re.compile(r"\b(namespace|class|struct|enum|union)\b|extern\s*\"C\"|extern\s*$")


def blank(src):
    """Replace comments and string/char literals with spaces, keeping newlines."""
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        two = src[i:i + 2]
        if two == "//":
            while i < n and src[i] != "\n":
                out.append(" ")
                i += 1
        elif two == "/*":
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in src[i:j]))
            i = j
        elif c in "\"'":
            out.append(c)
            i += 1
            while i < n and src[i] != c and src[i] != "\n":
                if src[i] == "\\":
                    out.append(" ")
                    i += 1
                out.append(" ")
                i += 1
            if i < n and src[i] == c:
                out.append(c)
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def lint(path, findings):
    def err(line, msg):
        findings.append(f"{path}:{line}: error: {msg}")

    if path.endswith((".m", ".mm")):
        err(1, "Objective-C file in engine/rt/ (ADR/engine rules: no Objective-C on the RT path)")
        return
    raw = open(path, encoding="utf-8", errors="replace").read()
    text = blank(raw)
    lines = text.split("\n")
    for ln, s in enumerate(lines, 1):
        if re.match(r"\s*#\s*(import|include\s*<(Foundation|AppKit|objc)[/>])", s):
            err(ln, "Objective-C (#import/Foundation include)")
    # Preprocessor lines are not code for the remaining checks.
    code = "\n".join("" if re.match(r"\s*#", s) else s for s in lines)
    for ln, s in enumerate(code.split("\n"), 1):
        for pat, msg in FORBIDDEN:
            m = re.search(pat, s)
            if m:
                if "delete" in pat and re.search(r"=\s*delete\b", s):
                    continue
                err(ln, "forbidden in RT code: " + msg.format(m.group(0).strip("( ")))
    # Function definitions need [[clang::nonblocking]].
    stack, start, ln = [], 0, 1  # stack of "scope"/"func"/"other"
    for i, c in enumerate(code):
        if c == "\n":
            ln += 1
        elif c in ";}{":
            if c == "{":
                stmt = code[start:i]
                kind = "other"
                if not stack or stack[-1] == "scope":
                    s = " ".join(stmt.split())
                    first = re.match(r"[\w:]+", s)
                    if SCOPE.search(s.split("(")[0]) or (first and first.group(0) == "extern"):
                        kind = "scope"
                    elif "(" in s and not s.rstrip().endswith("=") and not (
                        first and first.group(0) in NOT_FUNC
                    ):
                        kind = "func"
                        if "[[clang::nonblocking]]" not in s:
                            defl = ln - stmt.count("\n") + len(stmt.rstrip().split("\n")) - 1
                            err(defl, "function definition lacks [[clang::nonblocking]]")
                stack.append(kind)
            elif c == "}" and stack:
                stack.pop()
            start = i + 1


def main():
    d = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "engine", "rt")
    if not os.path.isdir(d):
        print(f"lint-rt: no such directory: {d}")
        return 2
    findings, n = [], 0
    for root, _, files in sorted(os.walk(d)):
        for f in sorted(files):
            if f.endswith(EXTS):
                n += 1
                lint(os.path.join(root, f), findings)
    for f in findings:
        print(f)
    if findings:
        print("LINT RT: FAIL")
        return 1
    print(f"LINT RT: PASS ({n} files)")
    return 0


sys.exit(main())
