# tools/gen: generators for docs/generated/

`just gen` rewrites `docs/generated/`; `just gen --check` (the `gen` step of `just check`)
fails if a generated file is missing, stale or untracked, if `docs/generated/` holds a file no
generator makes, or if an `@morns` marker is invalid. Never edit `docs/generated/` by hand.

| File | Writes |
|---|---|
| `norns_api_coverage.py` | `norns-api-coverage.md`: `_norns.*` functions and callbacks from `weaver.c`, `lua/core` modules, morns status, survey counts |
| `upstream_map.py` | `upstream-map.md`: file + symbol index for matron, crone, softcut and selected SuperCollider files |
| `csource.py` | Comment stripper and column-0 symbol heuristics shared by both |
| `gen.py` | The driver behind `just gen` |

Tests: `tests/gen/` (fixtures are `*.c.txt` so clang-format leaves them alone).
Generators are stdlib-only Python that runs on macOS `/usr/bin/python3` (3.9) and are deterministic.

## Coverage status rules

Each `_norns.<name>` function or callback and each `core/<module>` gets the first status that applies:

1. **Marker.** A comment `@morns <ported|shimmed|stubbed> <target>` in any `.lua` or C/C++
   source under `overlay/` or `engine/`. `<target>` is `_norns.<name>` (e.g. `_norns.grid.key`)
   or `core/<module>`. Use it for stubs and for anything the rules below can't infer.
   `gen --check` rejects a marker with an unknown status or target, and conflicting markers for one target.
2. **ported**: C/C++ under `engine/` registers the function (`lua_register_norns` or a `luaL_Reg`
   entry) or invokes the callback (`_push_norns_func`, or `lua_getglobal(..., "_norns")` + `lua_getfield`).
   **stubbed** instead, if a registered function's C body calls a function defined in
   `engine/platform/stubs.c` or `oracle_stub.c` and that function's body calls `STUB(` or
   `morns_stub_once(` (a real implementation there, like `platform()`, stays ported); a marker can
   still override. Limits: a body is taken to run to the next column-0 definition, a `STUB(` or
   call name inside a string literal can match, and a call one level deep through a helper is not seen.
3. **shimmed**: `overlay/lua` assigns a C-registered `_norns.<name>`, or `overlay/lua/core/<module>.lua`
   exists. Defining a callback in Lua is not a shim (upstream Lua defines them too).
4. **missing**: everything else.
