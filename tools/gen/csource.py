"""Small, deterministic C/C++ source helpers shared by the generators.

Not a C parser: a comment stripper plus line-oriented heuristics that match the
coding style of norns (matron, crone, softcut) and SuperCollider's server, where
definitions start in column 0. Tested by tests/gen/test_gen.py.

stdlib only; runs on macOS /usr/bin/python3 (3.9).
"""

import re

_KEYWORDS = {
    "if", "for", "while", "switch", "return", "else", "do", "case", "default",
    "typedef", "using", "namespace", "template", "extern", "static_assert",
    "class", "struct", "enum", "union", "public", "private", "protected", "goto",
}


def strip_comments(text):
    """Blank out // and /* */ comments, keeping newlines and string literals.

    Line numbers and columns of everything else are unchanged.
    """
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c == "/" and nxt == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(text[i:j])
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def line_of(text, pos):
    """1-based line number of character offset pos."""
    return text.count("\n", 0, pos) + 1


_TYPE_RE = re.compile(
    r"^\s*(?:typedef\s+)?(?:class|struct|union|enum(?:\s+class)?)\s+"
    r"([A-Za-z_]\w*)\s*(?:final\s*)?(?::[^;{]*)?(?:\{.*)?$"
)
_ANON_TYPEDEF = re.compile(r"^\s*typedef\s+(?:struct|union|enum)\s*(?:\{.*)?$")
_NAME_BEFORE_PAREN = re.compile(r"((?:[A-Za-z_~]\w*::)*(?:operator\s*\S+?|~?[A-Za-z_]\w*))\s*$")


def _typedef_name(src, pos):
    """The name after the closing brace of the typedef body starting at or after pos."""
    i = src.find("{", pos)
    depth = 0
    while 0 <= i < len(src):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                m = re.match(r"\s*([A-Za-z_]\w*)\s*[;,\[]", src[i + 1:])
                return m.group(1) if m else None
        i += 1
    return None


def symbols(text, lookahead=12):
    """Return [(line, kind, name)] for definitions in C/C++ source text.

    kind is "type" (class/struct/union/enum with a body; an anonymous
    `typedef struct {...} name;` is listed under name) or "func" (a function
    definition starting in column 0). Prototypes, macros, variables and code in
    comments are skipped. Sorted by line.
    """
    src = strip_comments(text)
    lines = src.split("\n")
    starts = [0]
    for line in lines:
        starts.append(starts[-1] + len(line) + 1)
    found = []
    for i, line in enumerate(lines):
        if _ANON_TYPEDEF.match(line):
            name = _typedef_name(src, starts[i])
            if name:
                found.append((i + 1, "type", name))
            continue
        m = _TYPE_RE.match(line)
        if m:
            found.append((i + 1, "type", m.group(1)))
            continue
        if not line or not (line[0].isalpha() or line[0] in "_~"):
            continue
        first = re.match(r"[A-Za-z_]\w*", line)
        if first and first.group(0) in _KEYWORDS - {"struct", "union", "enum", "class"}:
            continue
        # Join this line and the following ones up to the first { or ;.
        chunk = []
        for j in range(i, min(i + lookahead, len(lines))):
            chunk.append(lines[j])
            joined = " ".join(chunk)
            if "{" in joined or ";" in joined:
                break
        joined = " ".join(chunk)
        brace, semi = joined.find("{"), joined.find(";")
        if brace < 0 or (0 <= semi < brace):
            continue
        head = joined[:brace]
        paren = head.find("(")
        if paren < 0 or "=" in re.sub(r"\boperator\s*\S+", "", head[:paren]):
            continue
        nm = _NAME_BEFORE_PAREN.search(head[:paren])
        if not nm:
            continue
        name = re.sub(r"\s+", "", nm.group(1))
        if name in _KEYWORDS:
            continue
        found.append((i + 1, "func", name))
    return found
