"""Unit tests for tools/compat-harness/compat.py (ticket #124): the SELECT
rule, Lua error detection, classification, N/A rules, pass rate and exit code.
Needs no engine. Run: python3 -I -B tests/compat_harness/test_compat.py"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "compat-harness"))
import compat  # noqa: E402


def slurp(path):
    with open(path) as f:
        return f.read()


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
        "frames": 525000,
        "want_frames": 525000,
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
        # As the survey's sed: a trailing slash becomes a trailing "__".
        self.assertEqual(compat.repo_key("https://github.com/a/b/"), "a__b__")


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

    def test_crash_is_signals_only(self):
        self.assertEqual(compat.classify(run(rc=-11))[:2], ("fail", "crash"))
        self.assertEqual(compat.classify(run(rc=139))[:2], ("fail", "crash"))

    def test_hang(self):
        # Still running at the wall limit after init done: killed.
        self.assertEqual(compat.classify(run(rc=None, killed=True))[:2], ("fail", "hang"))

    def test_early_exit(self):
        # os.exit before init + duration, with any code, and no Lua error.
        self.assertEqual(compat.classify(run(frames=200000))[:2], ("fail", "early-exit"))
        self.assertEqual(compat.classify(run(rc=1, frames=200000))[:2], ("fail", "early-exit"))
        self.assertEqual(compat.classify(run(rc=1, init_done_s=None, frames=None, want_frames=None))[:2],
                         ("fail", "early-exit"))
        self.assertEqual(compat.classify(run(frames=None))[:2], ("fail", "early-exit"))
        self.assertEqual(compat.classify(run(frames=525001))[0], "pass")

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
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), recs)
        self.assertEqual((row["result"], row["category"]), ("na", "engine-unavailable"))
        self.assertEqual(row["first_error"], "engine PolyPerc")
        self.assertEqual(row["observed"], {"result": "pass", "category": None})

    def test_engine_command_alone_is_not_na(self):
        recs = [{"category": "engine-unavailable", "detail": "X.hz"}]
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), recs)
        self.assertEqual(row["result"], "pass")

    def test_needs_hardware_only_on_a_device_failure(self):
        nil = "attempt to index a nil value"
        for e, src in (
            ("init: /x/a.lua:5: %s (field 'device')" % nil, None),  # vport.device
            ("/x/a.lua:9: %s (global 'crow')" % nil, None),
            ("/x/a.lua:9: %s (field '?')" % nil, "  print(midi.devices[1].name)"),
            ("/x/a.lua:9: %s (field '?')" % nil, "  local n = hid.vports[2].name"),
            ("/x/a.lua:4: %s (field 'output')" % nil, "  crow.output[1].volts = 3"),
            ("/n/lua/core/midi.lua:88: %s (local 'd')" % nil, None),  # inside norns' midi
        ):
            row = compat.finish_row("a__b", "b.lua", ("fail", "lua-error", e), [], src)
            self.assertEqual((row["result"], row["category"]), ("na", "needs-hardware"), (e, src))
            self.assertEqual(row["observed"], {"result": "fail", "category": "lua-error"})
            self.assertEqual(row["first_error"], e)
        # Script variables that merely mention a device do not match.
        for e, src in (
            ("/x/a.lua:2: attempt to call a nil value (field 'midi_out')", None),
            ("/x/a.lua:2: %s (local 'midi_out')" % nil, "  midi_out:note_on(60)"),
            ("/x/midi-thing/a.lua:3: %s (local 'x')" % nil, "  x.y = 1"),
            ("/x/a.lua:3: bad argument #1 to 'crow'", "  crow.output[1].volts = x"),  # not a nil index
            ("enc: /x/a.lua:3: no hidden value", None),
        ):
            row = compat.finish_row("a__b", "b.lua", ("fail", "lua-error", e), [], src)
            self.assertEqual(row["result"], "fail", (e, src))
        # A passing repo, or a failure for another reason, counts.
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), [])
        self.assertEqual(row["result"], "pass")
        self.assertNotIn("observed", row)
        row = compat.finish_row("a__b", "b.lua", ("fail", "blank-screen", "final screen has 0 lit pixels"), [])
        self.assertEqual(row["result"], "fail")

    def test_tier3_installer(self):
        dl = [{"category": "shell", "detail": "wget -q -O /tmp/norns-installer/ignore/bundle.zip "
               "https://github.com/schollz/portedplugins/releases/download/v0.4.5/PortedPlugins-RaspberryPi.zip"}]
        why = compat.runtime_installer("", dl)
        self.assertIn("PortedPlugins-RaspberryPi.zip", why)
        self.assertIn("plugins/ignore.zip", compat.runtime_installer("", [
            {"category": "shell", "detail": "wget -q -O x.zip "
             "https://github.com/schollz/supercollider-plugins/releases/download/plugins/ignore.zip"}]))
        self.assertIsNotNone(compat.runtime_installer("", [
            {"category": "shell", "detail": "curl -L -o /tmp/u.so https://x.example/Thing_scsynth.so"}]))
        self.assertIn("scinstaller", compat.runtime_installer(
            "including /home/we/dust/code/t/lib/scinstaller/scinstaller.lua\n", []))
        # Not an installer: a missing wget alone, other downloads, other shell commands.
        for recs, out in (
            ([], "sh: wget: command not found\n"),
            ([{"category": "shell", "detail": "curl -s https://www.nyse.com/x/Volumes.csv > t.txt"}], ""),
            ([{"category": "shell", "detail": "wget -q https://x.example/samples/kick.wav"}], ""),
            ([{"category": "shell", "detail": "cp a.so b.so"}], ""),
            ([{"category": "missing-tool", "detail": "wget https://x/PortedPlugins-RaspberryPi.zip"}], ""),
        ):
            self.assertIsNone(compat.runtime_installer(out, recs), (recs, out))
        # A loaded repo file with a download command and a *_scsynth.so name.
        d = tempfile.mkdtemp()
        try:
            os.makedirs(os.path.join(d, "lib"))
            with open(os.path.join(d, "lib", "install.lua"), "w") as f:
                f.write("local c = 'wget -q -P /tmp/ ' .. url\nlocal plug = base .. 'ByteBeat_scsynth.so'\n")
            with open(os.path.join(d, "lib", "other.lua"), "w") as f:
                f.write("os.execute('wget -q ' .. url)\n")
            out = "# script load: /home/we/dust/code/bb/bb.lua\nincluding /home/we/dust/code/bb/lib/install.lua\n"
            self.assertIn("lib/install.lua", compat.runtime_installer(out, [], d, "bb"))
            self.assertIsNone(compat.runtime_installer(out, [], d, "other"))  # another repo's file
            self.assertIsNone(compat.runtime_installer("including /home/we/dust/code/bb/lib/other.lua\n", [], d, "bb"))
            self.assertIsNone(compat.runtime_installer("", [], d, "bb"))  # never loaded
        finally:
            shutil.rmtree(d)
        # The row: N/A with the run kept, ahead of needs-hardware.
        row = compat.finish_row("a__b", "b.lua", ("pass", None, None), dl, None, "downloads x")
        self.assertEqual((row["result"], row["category"], row["first_error"]), ("na", "tier3-installer", "downloads x"))
        self.assertEqual(row["observed"], {"result": "pass", "category": None})
        e = "/x/a.lua:9: attempt to index a nil value (global 'crow')"
        row = compat.finish_row("a__b", "b.lua", ("fail", "lua-error", e), [], None, "scinstaller: x")
        self.assertEqual(row["category"], "tier3-installer")

    def test_error_source_line(self):
        d = tempfile.mkdtemp()
        try:
            os.makedirs(os.path.join(d, "lib"))
            with open(os.path.join(d, "lib", "x.lua"), "w") as f:
                f.write("one\n  two = midi.devices[1].name\nthree\n")
            e = "init: /h/dust/code/repo/lib/x.lua:2: attempt to index a nil value (field '?')"
            self.assertEqual(compat.error_source_line(e, d, "repo"), "  two = midi.devices[1].name")
            self.assertIsNone(compat.error_source_line(e, d, "other"))
            self.assertIsNone(compat.error_source_line(e.replace(":2:", ":9:"), d, "repo"))
            self.assertIsNone(compat.error_source_line(None, d, "repo"))
        finally:
            shutil.rmtree(d)

    def test_na_row(self):
        row = compat.na_row("a__b", "mod-only", "lib/mod.lua and no script")
        self.assertEqual((row["result"], row["category"], row["script"]), ("na", "mod-only", None))


class Repo(unittest.TestCase):
    """Repo checks before a run: Tier 3 binaries, mods, symlinks."""

    def setUp(self):
        self.d = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.d)

    def write(self, name, data):
        p = os.path.join(self.d, "src", name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def test_binaries(self):
        self.write("a.lua", b"function init() end")
        self.write("lib/x.scx", b"whatever")
        self.write("bin/tool", b"\x7fELF\x02\x01\x01")
        self.write("lib/ok.txt", b"ELF is not at the start")
        # lua-cjson only: morns bundles a macOS cjson (DESIGN §5.13), so it counts.
        self.write("lib/cjson.so", b"\x7fELF\x02\x01\x01")
        self.assertEqual(compat.binaries(os.path.join(self.d, "src")), ["bin/tool", "lib/x.scx"])

    def test_scan_binaries_ignores_cjson(self):
        src = os.path.join(self.d, "src")
        self.write("a.lua", b"function init() end")
        self.assertEqual(compat.scan_binaries({"elf": 0, "scx": 0}, src), [])
        self.assertEqual(compat.scan_binaries(None, src), [])
        self.assertEqual(len(compat.scan_binaries({"elf": 1, "scx": 1}, src)), 1)  # survey saw another commit
        self.write("lib/cjson.so", b"\x7fELF\x02")
        self.assertEqual(compat.scan_binaries({"elf": 1, "scx": 1}, src), [])  # the survey counted cjson.so
        self.assertEqual(compat.scan_binaries({"elf": 2, "scx": 1}, src), ["(scan.json: elf 2, scx 1, cjson.so 1)"])

    def test_is_mod(self):
        self.write("lib/mod.lua", b"return {}")
        self.assertTrue(compat.is_mod(os.path.join(self.d, "src")))
        os.remove(os.path.join(self.d, "src", "lib", "mod.lua"))
        self.assertFalse(compat.is_mod(os.path.join(self.d, "src")))

    def test_copy_drops_escaping_symlinks(self):
        src, dst = os.path.join(self.d, "src"), os.path.join(self.d, "dst")
        self.write("a.lua", b"x")
        self.write("lib/b.lua", b"y")
        os.symlink("lib/b.lua", os.path.join(src, "inside"))
        os.symlink("../../outside", os.path.join(src, "lib", "up"))
        os.symlink("/tmp", os.path.join(src, "abs"))
        os.symlink(os.path.join(src, "a.lua"), os.path.join(src, "abs_inside"))
        dropped = compat.safe_copy(src, dst)
        self.assertEqual(sorted(dropped), ["abs", "abs_inside", "lib/up"])
        self.assertTrue(os.path.islink(os.path.join(dst, "inside")))
        self.assertEqual(slurp(os.path.join(dst, "inside")), "y")
        for d in dropped:
            self.assertFalse(os.path.lexists(os.path.join(dst, d)), d)


class Safety(unittest.TestCase):
    def test_env_is_an_allowlist(self):
        os.environ["GH_TOKEN"] = "secret"
        try:
            env = compat.engine_env("/s/root", "/s/tmp")
        finally:
            del os.environ["GH_TOKEN"]
        self.assertNotIn("GH_TOKEN", env)
        self.assertEqual(set(env), {"PATH", "HOME", "TMPDIR", "LANG", "USER", "LOGNAME"})
        self.assertEqual(env["TMPDIR"], "/s/tmp/")

    def test_sandbox_profile(self):
        p = compat.sandbox_profile(["/a/scratch", '/b/q"x'], ["/h/.config", "/h/.ssh"])
        self.assertIn("(deny network*)", p)
        self.assertIn('(deny file-read* (subpath "/h/.config") (subpath "/h/.ssh"))', p)
        self.assertIn("(deny file-write*)", p)
        self.assertIn('(subpath "/a/scratch")', p)
        self.assertIn('(subpath "/b/q\\"x")', p)


class Secrets(unittest.TestCase):
    def test_denied_reads(self):
        d = compat.denied_reads(["/h", "/h"])
        for sub in (".config", ".ssh", "Library", ".codex", ".local/share", ".local/state", ".aws",
                    ".gnupg", ".netrc", ".git-credentials", ".docker", ".kube", ".claude"):
            self.assertIn("/h/" + sub, d)
        self.assertEqual(len(d), len(set(d)))
        self.assertNotIn("/h/.cache", d)  # the engine's bundled tools live there


class Pinning(unittest.TestCase):
    """fetch() checks out the locked SHA and re-fetches a cache that moved."""

    def git(self, *a, cwd=None):
        subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false"] + list(a),
                       cwd=cwd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def test_fetch_pinned(self):
        d = tempfile.mkdtemp()
        try:
            up = os.path.join(d, "up")
            os.makedirs(up)
            self.git("init", "-q", cwd=up)
            self.git("config", "uploadpack.allowAnySHA1InWant", "true", cwd=up)
            with open(os.path.join(up, "f.lua"), "w") as f:
                f.write("one")
            self.git("add", ".", cwd=up)
            self.git("commit", "-qm", "one", cwd=up)
            one = subprocess.check_output(["git", "-C", up, "rev-parse", "HEAD"]).decode().strip()
            with open(os.path.join(up, "f.lua"), "w") as f:
                f.write("two")
            self.git("commit", "-qam", "two", cwd=up)
            dst = os.path.join(d, "cache", "o__r")
            os.makedirs(os.path.dirname(dst))
            self.assertIsNone(compat.fetch("file://" + up, one, dst))
            self.assertEqual(compat.head(dst), one)
            self.assertEqual(slurp(os.path.join(dst, "f.lua")), "one")
            # A cache dir at another commit is fetched again.
            self.git("fetch", "-q", "file://" + up, "HEAD", cwd=dst)
            self.git("checkout", "-q", "FETCH_HEAD", cwd=dst)
            self.assertNotEqual(compat.head(dst), one)
            self.assertIsNone(compat.fetch("file://" + up, one, dst))
            self.assertEqual(compat.head(dst), one)
            self.assertEqual(slurp(os.path.join(dst, "f.lua")), "one")
            self.assertIsNotNone(compat.fetch("file://" + up, "0" * 40, os.path.join(d, "cache", "bad")))
        finally:
            shutil.rmtree(d)

    def test_read_lock(self):
        lock = compat.read_lock()
        self.assertEqual(lock["community"]["sha"], "a45651c9c7059a590895efa4c4456bd8e4a68c21")
        self.assertEqual(len(lock["repos"]), 350)
        url, sha = lock["repos"]["tehn__awake"] if "tehn__awake" in lock["repos"] else next(iter(lock["repos"].values()))
        self.assertTrue(url.startswith("https://github.com/"))
        self.assertRegex(sha, "^[0-9a-f]{40}$")


class Totals(unittest.TestCase):
    def rows(self, *results):
        return [{"repo": "r%d" % i, "result": r, "category": None} for i, r in enumerate(results)]

    def test_pass_rate_excludes_na(self):
        self.assertAlmostEqual(compat.pass_rate(self.rows("pass", "fail", "fail", "na")), 100 / 3.0)
        self.assertEqual(compat.pass_rate(self.rows("na")), 0.0)
        self.assertEqual(compat.pass_rate([]), 0.0)

    def test_all_flagged_counted(self):
        rows = self.rows("pass", "fail", "na", "na")
        rows[2]["category"] = "needs-hardware"
        rows[3]["category"] = "no-script"
        self.assertAlmostEqual(compat.pass_rate(rows), 50.0)
        self.assertAlmostEqual(compat.pass_rate_all_flagged_counted(rows), 100 / 3.0)

    def test_adr_literal_and_engine_unavailable_rates(self):
        rows = self.rows("pass", "pass", "fail", "fail", "na", "na")
        rows[1]["hw_flags"] = ["midi"]  # a flagged pass: counted (runtime), excluded (literal)
        rows[2]["hw_flags"] = ["crow"]
        rows[4]["category"] = "engine-unavailable"
        rows[5]["category"] = "needs-hardware"
        self.assertAlmostEqual(compat.pass_rate(rows), 50.0)
        self.assertAlmostEqual(compat.pass_rate_adr_literal(rows), 50.0)  # 1 / (pass + fail)
        rows[2].pop("hw_flags")
        self.assertAlmostEqual(compat.pass_rate_adr_literal(rows), 100 / 3.0)
        self.assertAlmostEqual(compat.pass_rate_engine_unavailable_counted(rows), 40.0)

    def test_exit_code(self):
        rows = self.rows("pass", "fail", "fail")
        sel = [r["repo"] for r in rows]
        self.assertEqual(compat.exit_code(rows, sel, 0), 0)
        self.assertEqual(compat.exit_code(rows, sel, 33.33), 0)
        # Unrounded: 33.333.. < 33.334 although both round to 33.33.
        self.assertEqual(compat.exit_code(rows, sel, 33.334), 1)
        self.assertEqual(compat.exit_code(rows, sel, 34), 1)
        self.assertEqual(compat.exit_code(rows, sel + ["gone"], 0), 1)  # a missing row
        # No counted rows: FAIL, even at --min-pass 0.
        na = self.rows("na")
        self.assertEqual(compat.exit_code(na, [r["repo"] for r in na], 0), 1)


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
