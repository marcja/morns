"""Fixture tests for tools/gen (the docs/generated/ generators).

Run by tests/gen/run.sh (also part of `just check`). stdlib unittest; runs on
macOS /usr/bin/python3 (3.9).
"""

import json
import os
import shutil
import sys
import importlib.util
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FIX = os.path.join(HERE, "fixtures")
sys.path.insert(0, os.path.join(ROOT, "tools", "gen"))

import csource  # noqa: E402
import gen  # noqa: E402
import norns_api_coverage as cov  # noqa: E402
import upstream_map as umap  # noqa: E402


def _load_scan():
    spec = importlib.util.spec_from_file_location("survey_scan", os.path.join(ROOT, "tools", "survey", "scan.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


scan = _load_scan()


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


WEAVER = read(os.path.join(FIX, "weaver", "weaver.c.txt"))


class StripComments(unittest.TestCase):
    def test_keeps_lines_and_strings(self):
        src = 'a = "http://x"; // gone\n/* one\ntwo */ b;\n'
        out = csource.strip_comments(src)
        self.assertEqual(out.count("\n"), src.count("\n"))
        self.assertIn('"http://x"', out)
        self.assertNotIn("gone", out)
        self.assertNotIn("two", out)
        self.assertTrue(out.split("\n")[2].endswith("b;"))


class Symbols(unittest.TestCase):
    def setUp(self):
        self.syms = csource.symbols(read(os.path.join(FIX, "symbols", "sample.cpp.txt")))
        self.names = [(k, n) for _, k, n in self.syms]

    def test_struct_return_type(self):
        text = "struct snd_file_desc snd_file_inspect(const char* p) {\n}\nstruct foo {\n};\n"
        self.assertEqual(csource.symbols(text), [(1, "func", "snd_file_inspect"), (3, "type", "foo")])

    def test_functions(self):
        funcs = [n for k, n in self.names if k == "func"]
        self.assertEqual(
            funcs,
            ["helper", "SC_Driver::Setup", "clampit", "operator==", "PluginLoad", "inside_namespace"],
        )

    def test_types(self):
        types = [n for k, n in self.names if k == "type"]
        self.assertEqual(types, ["anon_t", "Voice", "SC_Driver", "State", "event_t"])

    def test_line_numbers(self):
        lines = {n: ln for ln, _, n in self.syms}
        self.assertEqual(lines["helper"], 25)
        self.assertEqual(lines["clampit"], 34)
        self.assertEqual(lines["Voice"], 14)
        self.assertEqual(lines["anon_t"], 10)  # the typedef line, named from `} anon_t;`
        self.assertEqual(lines["event_t"], 58)

    def test_skips_prototypes_comments_macros(self):
        flat = [n for _, n in self.names]
        for absent in ("fake_in_comment", "declared_only", "NOT_A_FUNCTION"):
            self.assertNotIn(absent, flat)
        self.assertEqual(flat.count("helper"), 1)


class Registrations(unittest.TestCase):
    def setUp(self):
        self.regs = cov.parse_registrations(WEAVER)

    def test_names_in_order(self):
        self.assertEqual(
            [r["name"] for r in self.regs],
            ["level_adc", "level_dac", "screen_update", "screen_load_png", "screen_create_image", "get_time"],
        )

    def test_fields(self):
        by = {r["name"]: r for r in self.regs}
        self.assertEqual(by["level_adc"]["cfunc"], "_set_level_adc")
        self.assertEqual(by["level_adc"]["line"], 21)
        self.assertEqual(by["level_adc"]["section"], "levels")
        self.assertEqual(by["level_dac"]["cfunc"], "_set_level_dac")
        self.assertEqual(by["screen_update"]["section"], "register screen funcs")
        self.assertEqual(by["get_time"]["section"], "get the current high-resolution CPU time")

    def test_class_functions(self):
        by = {r["name"]: r for r in self.regs}
        png = by["screen_load_png"]
        self.assertEqual(png["cfunc"], "_screen_load_png")
        self.assertEqual(png["line"], 42)  # the luaL_Reg entry
        self.assertEqual(png["section"], "image")
        self.assertEqual(png["via"], "_image_functions")

    def test_class_methods(self):
        methods = cov.parse_class_methods(WEAVER)
        self.assertEqual([(m["name"], m["cfunc"], m["line"]) for m in methods],
                         [("__gc", "_image_free", 36), ("extents", "_image_extents", 37)])

    def test_callbacks(self):
        cbs = cov.parse_callbacks(WEAVER)
        # one entry per name; every call site listed
        self.assertEqual([(c["name"], c["sites"]) for c in cbs],
                         [("grid.key", [(56, "w_handle_grid_key"), (72, "w_handle_grid_key_again")]),
                          ("key", [(61, "w_handle_key")])])

    def test_other_globals(self):
        others = cov.parse_other_globals(WEAVER)
        self.assertEqual([(c["name"], c["sites"]) for c in others],
                         [("clock.resume", [(67, "w_handle_clock_resume")]),
                          ("refresh", [(76, "w_handle_refresh")])])


class Status(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp)

    def write(self, rel, text):
        p = os.path.join(self.tmp, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)

    def test_rules(self):
        self.write("engine/matron/weaver.c",
                   'void w_init(void) {\n    lua_register_norns("level_adc", &_set_level_adc);\n}\n'
                   'void w_handle_key(int n) {\n    _push_norns_func("grid", "key");\n}\n')
        self.write("engine/matron/stubs.c", "// @morns stubbed _norns.get_time\n")
        self.write("overlay/lua/core/softcut.lua", "-- wraps upstream softcut\n")
        self.write("overlay/lua/core/clock.lua", "-- @morns stubbed core/clock\n_norns.level_dac = function() end\n")
        st = cov.scan_status(self.tmp, {"level_adc", "level_dac", "get_time", "screen_update"})
        self.assertEqual(st.get("_norns.level_adc"), "ported")
        self.assertEqual(st.get("_norns.grid.key"), "ported")
        self.assertEqual(st.get("_norns.get_time"), "stubbed")
        self.assertEqual(st.get("_norns.level_dac"), "shimmed")
        self.assertEqual(st.get("core/softcut"), "shimmed")
        self.assertEqual(st.get("core/clock"), "stubbed")
        self.assertIsNone(st.get("_norns.screen_update"))

    def test_stub_backed_registration_is_stubbed(self):
        self.write("engine/platform/stubs.c", 'void o_set_level_adc(float v) {\n    STUB("x");\n}\n')
        self.write("engine/matron/weaver.c",
                   'static int _set_level_adc(lua_State* l) {\n    o_set_level_adc(1.0f);\n    return 0;\n}\n'
                   'static int _set_level_dac(lua_State* l) {\n    o_set_level_dac(1.0f);\n    return 0;\n}\n'
                   'void w_init(void) {\n    lua_register_norns("level_adc", &_set_level_adc);\n'
                   '    lua_register_norns("level_dac", &_set_level_dac);\n}\n')
        st = cov.scan_status(self.tmp)
        self.assertEqual(st["_norns.level_adc"], "stubbed")
        self.assertEqual(st["_norns.level_dac"], "ported")
        self.write("engine/matron/weaver.c",
                   '// @morns ported _norns.level_adc\n' + open(os.path.join(self.tmp, "engine/matron/weaver.c")).read())
        self.assertEqual(cov.scan_status(self.tmp)["_norns.level_adc"], "ported")

    def test_stub_rules_edge_cases(self):
        self.write("engine/platform/stubs.c",
                   'platform_t platform(void) {\n    return 1;\n}\n'
                   'struct snd_file_desc snd_file_inspect(const char* p) {\n    STUB("snd_file_inspect");\n    return d;\n}\n')
        self.write("engine/platform/oracle_stub.c", 'void o_x(void) {\n    morns_stub_once("o_x");\n}\n')
        self.write("engine/matron/weaver.c",
                   'static int _p(lua_State* l) {\n    platform();\n    return 0;\n}\n'
                   'static int _s(lua_State* l) {\n    snd_file_inspect("x");\n    return 0;\n}\n'
                   'static int _o(lua_State* l) {\n    o_x();\n    return 0;\n}\n'
                   'void w_init(void) {\n    lua_register_norns("platform", &_p);\n'
                   '    lua_register_norns("sound_file_inspect", &_s);\n    lua_register_norns("o", &_o);\n}\n')
        self.assertEqual(cov.stub_functions(self.tmp), {"snd_file_inspect", "o_x"})
        st = cov.scan_status(self.tmp)
        self.assertEqual(st["_norns.platform"], "ported")
        self.assertEqual(st["_norns.sound_file_inspect"], "stubbed")
        self.assertEqual(st["_norns.o"], "stubbed")

    def test_overlay_callback_definition_is_not_a_shim(self):
        # A copied upstream core/norns.lua defines callbacks; only C-registered names shim.
        self.write("overlay/lua/core/norns.lua",
                   "_norns.key = function(n, z) end\n_norns.grid.key = function() end\n"
                   "_norns.level_adc = function() end\n")
        st = cov.scan_status(self.tmp, {"level_adc"})
        self.assertIsNone(st.get("_norns.key"))
        self.assertIsNone(st.get("_norns.grid.key"))
        self.assertEqual(st.get("_norns.level_adc"), "shimmed")
        self.assertEqual(st.get("core/norns"), "shimmed")

    def test_marker_problems(self):
        self.write("overlay/lua/a.lua", "-- @morns ported _norns.screen_txt\n-- @morns stubbed _norns.get_time.\n"
                   "-- @morns done core/clock\n-- @morns stubbed core/clock\n")
        self.write("engine/matron/b.c", "// @morns ported core/clock\n// @morns ported _norns.key\n")
        known = {"_norns.get_time", "_norns.key", "core/clock"}
        markers = cov.scan_markers(self.tmp)
        self.assertEqual([m["where"] for m in markers][:2], ["overlay/lua/a.lua:1", "overlay/lua/a.lua:2"])
        problems = cov.marker_problems(markers, known)
        self.assertEqual(len(problems), 4, problems)
        self.assertIn("'_norns.screen_txt'", problems[0])
        self.assertIn("'_norns.get_time.'", problems[1])
        self.assertIn("bad marker status 'done'", problems[2])
        self.assertIn("conflicting markers for core/clock", problems[3])
        self.assertEqual(cov.marker_problems([markers[4]], known), [])

    def test_marker_beats_engine(self):
        self.write("engine/matron/weaver.c",
                   '// @morns stubbed _norns.level_adc\nvoid w_init(void) {\n'
                   '    lua_register_norns("level_adc", &_set_level_adc);\n}\n')
        self.assertEqual(cov.scan_status(self.tmp)["_norns.level_adc"], "stubbed")

    def test_empty_tree_is_all_missing(self):
        self.assertEqual(cov.scan_status(self.tmp), {})


class Survey(unittest.TestCase):
    def test_flags(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        p = os.path.join(tmp, "scan.json")
        with open(p, "w") as f:
            json.dump({"b__two": {"flags": ["_norns", "softcut"]},
                       "a__one": {"flags": ["_norns"]},
                       "c__three": {"flags": ["grid"]}}, f)
        s = cov.load_survey(p)
        self.assertEqual(s["repos"], 3)
        self.assertEqual(s["flags"]["_norns"], ["a__one", "b__two"])
        self.assertEqual(s["flags"]["grid"], ["c__three"])


class SurveyUsage(unittest.TestCase):
    def test_lua_usage(self):
        calls, mods = scan.lua_usage(
            "local a = require 'core/clock'\n"
            "local b = require(\"core.softcut\")\n"
            "_norns.poll_start(1)\n"
            "_norns.grid.key = function() end\n"
            "-- _norns.commented()\n"
            "--[[ _norns.block() require 'core/arc' ]]\n"
            "local x = require 'lib/util'\n")
        self.assertEqual(calls, {"poll_start", "grid.key"})
        self.assertEqual(mods, {"core/clock", "core/softcut"})

    def test_lexer_edge_cases(self):
        def calls(src):
            return scan.lua_usage(src)[0]

        self.assertEqual(calls('print("a--b") _norns.after()'), {"after"})
        self.assertEqual(calls('x="--[["\n_norns.keep()'), {"keep"})
        self.assertEqual(calls('-- see --[[\n_norns.next_line()'), {"next_line"})
        self.assertEqual(calls('--[==[ ]] _norns.no ]==] _norns.yes()'), {"yes"})
        self.assertEqual(calls('s=[[ -- _norns.x ]] _norns.y()'), {"y"})
        self.assertEqual(calls('print("_norns.str")'), set())
        self.assertEqual(calls("print('it\\'s _norns.s') _norns.t()"), {"t"})
        self.assertEqual(calls('foo_norns.x()'), set())
        self.assertEqual(scan.lua_usage('require("core/params/x")')[1], {"core/params/x"})
        self.assertEqual(scan.lua_usage('require "core.x"')[1], {"core/x"})
        self.assertEqual(scan.lua_usage('s="require \'core/x\'"')[1], set())

    def test_scan_records_usage_and_skips_only_git_dirs(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        for rel, text in (("o__a/a.lua", "_norns.level_adc(0)\nrequire 'core/arc'\n"),
                          ("o__b.git.d/b.lua", "_norns.level_dac(0)\n"),
                          ("o__a/.git/h.lua", "_norns.hidden()\n")):
            path = os.path.join(tmp, rel)
            os.makedirs(os.path.dirname(path))
            with open(path, "w") as f:
                f.write(text)
        res = scan.scan(tmp)
        self.assertEqual(res["o__a"]["norns_calls"], {"level_adc"})
        self.assertEqual(res["o__a"]["core_modules"], {"core/arc"})
        self.assertEqual(res["o__b.git.d"]["norns_calls"], {"level_dac"})

    def test_load_survey_per_function(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp)
        p = os.path.join(tmp, "scan.json")
        with open(p, "w") as f:
            json.dump({"b": {"norns_calls": ["level_adc"], "core_modules": ["core/arc"]},
                       "a": {"norns_calls": ["level_adc", "x"], "core_modules": []},
                       "c": {}}, f)
        s = cov.load_survey(p)
        self.assertEqual(s["calls"]["level_adc"], ["a", "b"])
        self.assertEqual(s["modules"], {"core/arc": ["b"]})

    def test_committed_scan_json_has_usage(self):
        s = cov.load_survey(os.path.join(ROOT, "tools", "survey", "scan.json"))
        self.assertTrue(s["calls"])


class Driver(unittest.TestCase):
    def setUp(self):
        self.out = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.out)
        self.gens = {"a.md": lambda: "alpha\n", "b.md": lambda: "beta\n"}

    def check(self):
        return gen.check(self.gens, self.out, tracked=lambda p: True)

    def test_write_then_check_clean(self):
        gen.write(self.gens, self.out, verbose=False)
        self.assertEqual(self.check(), [])

    def test_stale_missing_stray_untracked(self):
        gen.write(self.gens, self.out, verbose=False)
        with open(os.path.join(self.out, "a.md"), "w") as f:
            f.write("edited by hand\n")
        os.remove(os.path.join(self.out, "b.md"))
        with open(os.path.join(self.out, "stray.md"), "w") as f:
            f.write("x\n")
        problems = "\n".join(self.check())
        self.assertIn("stale: ", problems)
        self.assertIn("a.md", problems)
        self.assertIn("missing: ", problems)
        self.assertIn("not produced by any generator: ", problems)
        gen.write(self.gens, self.out, verbose=False)
        os.remove(os.path.join(self.out, "stray.md"))
        problems = gen.check(self.gens, self.out, tracked=lambda p: not p.endswith("b.md"))
        self.assertEqual(len(problems), 1)
        self.assertIn("untracked", problems[0])
        self.assertEqual(gen.check(self.gens, self.out, tracked=lambda p: True, extra=["bad marker"]),
                         ["bad marker"])


@unittest.skipUnless(os.path.isfile(os.path.join(ROOT, cov.WEAVER)), "third_party/norns not checked out")
class RealTree(unittest.TestCase):
    """Against the pinned norns v2.9.4 sources."""

    def test_173_registrations(self):
        regs = cov.parse_registrations(read(os.path.join(ROOT, cov.WEAVER)))
        self.assertEqual(len(regs), 173)
        self.assertEqual(len({r["name"] for r in regs}), 173)

    def test_lua_test_dirs_excluded(self):
        uses, defs = cov.scan_lua(ROOT)
        files = set(f for v in uses.values() for f in v) | set(d for v in defs.values() for d in v)
        self.assertTrue(files)
        self.assertFalse([f for f in files if "test/" in f])

    def test_no_marker_problems(self):
        self.assertEqual(gen.marker_problems(ROOT), [])

    def test_rendered_docs_have_no_markdown_links(self):
        for text in (cov.render(ROOT, "pin"), umap.render(ROOT, {"norns": "pin", "supercollider": "pin"})):
            self.assertNotIn("](", text)
            self.assertNotIn("/home/" + "we", text)


if __name__ == "__main__":
    unittest.main()
