# overlay/

`overlay/lua/` is the morns Lua overlay. It sits ahead of the vendored norns `lua/` tree
(from `third_party/norns`) on `package.path`, so a module here replaces the upstream one.
Architecture: DESIGN §5.4, §5.13. Terms: docs/GLOSSARY.md.

## Rules

- This is where norns Lua behavior changes. The vendored `lua/` tree stays unmodified;
  to change an upstream module, put a replacement or wrapper here.
- Prefer wrapping to copying: require the upstream module, then override the few functions
  that differ. When a whole file must be copied, keep it close to upstream and note at the
  top which upstream file and tag it came from and what changed.
- Holds: host clock source, param hooks for CLAP params, path and shell shims, and stubs
  for hardware morns doesn't have. Shell-level shims (executables) go in `shims/`, not here.
- Scripts must run unmodified: fix incompatibilities here, never by asking for script changes.
- Lua 5.3, matching norns v2.9.4. Formatted by stylua (`stylua.toml`); run `just fmt`.
- The norns home path is never written literally here; use the path translator.
