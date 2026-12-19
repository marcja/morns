"""Unit tests for tools/compat-harness/compat.py (ticket #124): the SELECT
rule, Lua error detection, classification, N/A rules, pass rate and exit code.
Needs no engine. Run: python3 -I -B tests/compat_harness/test_compat.py"""

import os
import shutil
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "compat-harness"))
import compat  # noqa: E402


def run(**kw):
    """A finished engine run, by default a clean pass."""
    r = {
        "rc": 0,
        "killed": False,
        "init_done_s": 1.5,
        "stdout": "morns-engine: ready\nmorns-engine: init done x.lua\n",
        "stderr": "",
        "compat": [],
        "lit": 200,
    }
    r.update(kw)
    return r


class Select(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.d)

    def write(self, name, text):
        p = os.path.join(self.d, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)

    def test_named_script_wins(self):
        self.write("aaa.lua", "function init() end\n")
        self.write("repo.lua", "-- no init here\n")
        self.assertEqual(compat.select_entry(self.d, "repo"), "repo.lua")

    def test_first_defining_init(self):
        self.write("a.lua", "return {}\n")
        self.write("c.lua", "function init()\nend\n")
        self.write("b.lua", "init = function()\nend\n")
        self.write("lib/x.lua", "function init() end\n")
        self.assertEqual(compat.select_entry(self.d, "repo"), "b.lua")

    def test_none(self):
        self.write("lib/mod.lua", "function init() end\n")
        self.write("a.lua", "-- function init() commented\n")
        self.assertIsNone(compat.select_entry(self.d, "repo"))


class Keys(unittest.TestCase):
    def test_repo_key(self):
        self.assertEqual(compat.repo_key("https://github.com/tehn/awake"), "tehn__awake")
        self.assertEqual(compat.repo_key("https://github.com/a/b.git"), "a__b")
        self.assertEqual(compat.repo_key("https://github.com/a/b/"), "a__b")


class LuaError(unittest.TestCase):
    def test_script_error_on_stdout(self):
        out = "# script init\n### SCRIPT ERROR: init\n/x/a.lua:3: attempt to index a nil value\nstack traceback:\n"
        self.assertEqual(compat.lua_error(out, ""), "init: /x/a.lua:3: attempt to index a nil value")

    def test_lua_prefix_on_stderr(self):
        err = "init weaver...\nlua: /x/a.lua:2: boom\nstack traceback:\n"
        self.assertEqual(compat.lua_error("", err), "/x/a.lua:2: boom")

    def test_load_error_on_stderr(self):
        err = "morns-engine: audio start\n/x/syn.lua:2: ')' expected near '='\n"
        self.assertEqual(compat.lua_error("", err), "/x/syn.lua:2: ')' expected near '='")

    def test_none(self):
        self.assertIsNone(compat.lua_error("m.read: /x/a.pmap not read, using defaults.\n", "stub: adc_rev\n"))


class Classify(unittest.TestCase):
    def test_pass(self):
        self.assertEqual(compat.classify(run()), ("pass", None, None))

    def test_blank(self):
        r, c, e = compat.classify(run(lit=3))
        self.assertEqual((r, c), ("fail", "blank-screen"))
        self.assertIn("3 lit", e)

    def test_lua_error_in_init(self):
        r = run(rc=1, init_done_s=None, stdout="### SCRIPT ERROR: init\n/x/a.lua:3: boom\n")
        self.assertEqual(compat.classify(r), ("fail", "lua-error", "init: /x/a.lua:3: boom"))

    def test_lua_error_during_inputs(self):
        r = run(stderr="lua: /x/a.lua:9: bad enc\n")
        self.assertEqual(compat.classify(r), ("fail", "lua-error", "/x/a.lua:9: bad enc"))

    def test_init_timeout(self):
        r, c, _ = compat.classify(run(rc=None, killed=True, init_done_s=None))
        self.assertEqual((r, c), ("fail", "init-timeout"))
        r, c, _ = compat.classify(run(init_done_s=compat.INIT_LIMIT_S + 1))
        self.assertEqual((r, c), ("fail", "init-timeout"))

    def test_crash_on_signal_or_code(self):
        self.assertEqual(compat.classify(run(rc=-11))[:2], ("fail", "crash"))
        self.assertEqual(compat.classify(run(rc=139))[:2], ("fail", "crash"))
        self.assertEqual(compat.classify(run(rc=1, init_done_s=None))[:2], ("fail", "crash"))
        # Hung after init done: the wall timeout killed it.
        self.assertEqual(compat.classify(run(rc=None, killed=True))[:2], ("fail", "crash"))

    def test_signal_beats_lua_error(self):
        r = run(rc=-6, stderr="lua: /x/a.lua:1: boom\n")
        self.assertEqual(compat.classify(r)[:2], ("fail", "crash"))

    def test_missing_tool(self):
        recs = [{"category": "missing-tool", "detail": "jack_lsp"}]
        r, c, e = compat.classify(run(lit=0, compat=recs))
        self.assertEqual((r, c, e), ("fail", "missing-tool", "missing tool: jack_lsp"))
        r, c, e = compat.classify(run(lit=0, stderr="sh: line 1: foo: command not found\n"))
        self.assertEqual((r, c), ("fail", "missing-tool"))
        # A missing tool that does not break the script is not a failure.
        self.assertEqual(compat.classify(run(compat=recs))[0], "pass")


class NotApplicable(unittest.TestCase):
    def test_engine_unavailable(self):
        recs = [{"category": "engine-unavailable", "detail": "PolyPerc"},
                {"category": "engine-unavailable", "detail": "PolyPerc.hz"}]
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), [], recs)
        self.assertEqual((row["result"], row["category"]), ("na", "engine-unavailable"))
        self.assertEqual(row["first_error"], "engine PolyPerc")
        self.assertEqual(row["observed"], {"result": "pass", "category": None})

    def test_engine_command_alone_is_not_na(self):
        recs = [{"category": "engine-unavailable", "detail": "X.hz"}]
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), [], recs)
        self.assertEqual(row["result"], "pass")

    def test_needs_hardware(self):
        for flag in ("crow", "midi", "hid"):
            row = compat.finish_row("a__b", "b.lua", ("fail", "lua-error", "x"), ["grid", flag], [])
            self.assertEqual((row["result"], row["category"]), ("na", "needs-hardware"))
            self.assertEqual(row["observed"], {"result": "fail", "category": "lua-error"})
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), ["grid", "softcut"], [])
        self.assertEqual(row["result"], "pass")
        self.assertNotIn("observed", row)

    def test_no_script(self):
        row = compat.finish_row("a__b", None, None, ["midi"], [])
        self.assertEqual((row["result"], row["category"], row["script"]), ("na", "no-script", None))


class Totals(unittest.TestCase):
    def rows(self, *results):
        return [{"repo": "r%d" % i, "result": r, "category": None} for i, r in enumerate(results)]

    def test_pass_rate_excludes_na(self):
        self.assertEqual(compat.pass_rate(self.rows("pass", "fail", "fail", "na")), 33.33)
        self.assertEqual(compat.pass_rate(self.rows("na")), 0.0)
        self.assertEqual(compat.pass_rate([]), 0.0)

    def test_exit_code(self):
        rows = self.rows("pass", "fail", "fail")
        sel = [r["repo"] for r in rows]
        self.assertEqual(compat.exit_code(rows, sel, 0), 0)
        self.assertEqual(compat.exit_code(rows, sel, 33), 0)
        self.assertEqual(compat.exit_code(rows, sel, 34), 1)
        self.assertEqual(compat.exit_code(rows, sel + ["gone"], 0), 1)  # a missing row


class Png(unittest.TestCase):
    def test_lit_pixels(self):
        import struct
        import zlib

        w, h = 4, 2
        raw = b"\x00" + bytes([0, 255, 0, 17]) + b"\x00" + bytes([0, 0, 0, 0])
        def chunk(k, b):
            return struct.pack(">I", len(b)) + k + b + struct.pack(">I", zlib.crc32(k + b) & 0xFFFFFFFF)
        png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
               + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
        d = tempfile.mkdtemp()
        try:
            p = os.path.join(d, "s.png")
            with open(p, "wb") as f:
                f.write(png)
            self.assertEqual(compat.lit_pixels(p), 2)  # 255 and 17 (level >= 1)
            self.assertEqual(compat.lit_pixels(os.path.join(d, "none.png")), 0)
        finally:
            shutil.rmtree(d)


if __name__ == "__main__":
    unittest.main(verbosity=1)
