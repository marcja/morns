# Third-party pins

Every top-level submodule under `third_party/` is pinned to an exact upstream tag.
Where upstream has no tag, the SHA is listed here with the reason.
`scripts/check-submodules.sh` enforces this: a submodule whose HEAD is not an exact
tag must have a row below whose SHA matches HEAD and whose reason is not empty.

Nested submodules (inside norns) keep upstream's pins; they are not re-pinned here.

| Submodule | Tag / SHA | Upstream | Reason |
|---|---|---|---|
| `third_party/norns` | `v2.9.4` (14bbeae8646c6717f6bb44c8cd60250bf94b6042) | https://github.com/monome/norns | Baseline per ADR 0007. |
| `third_party/lua` | `v5.3.6` (75ea9ccbea7c4886f30da147fb67b693b2624c26) | https://github.com/lua/lua | norns targets Lua 5.3; 5.3.6 is the last 5.3 release. |
| `third_party/liblo` | `0.36` (025f277275e6b81032a72dfb0b131adab80363e6) | https://github.com/radarsat1/liblo | Latest release at the time of pinning (2026-12-13). |
| `third_party/clap` | `1.2.11` (e0657772aac32bb40ab383d9bc2e342ee77aab6a) | https://github.com/free-audio/clap | Latest 1.2.x release tag at the time of pinning. |
| `third_party/clap-helpers` | a380c978f429103e08afc1d17e9efbf3e3c96ee2 | https://github.com/free-audio/clap-helpers | Upstream publishes no tags; pinned to `main` HEAD on 2026-12-13 (commit dated 2026-10-18). |

## Ableton Link

No top-level `third_party/link` submodule. The build uses norns' nested copy,
`third_party/norns/third-party/link`, at the SHA norns v2.9.4 records
(adbbb529831c22edecba20e983343b3b23a73f60, one commit after `Link-3.0.5`), with its
own nested `modules/asio-standalone`. This keeps Link in lockstep with the norns
baseline. Add a top-level copy only if a newer Link is needed, and record here which
copy the build uses.

## Nested submodules of norns v2.9.4 (upstream pins, for reference)

| Path | SHA |
|---|---|
| `third_party/norns/crone/softcut` (softcut-lib) | ce870c55fae1b58fd357ca639bbfe0754c0760e4 |
| `third_party/norns/crone/lib/readerwriterqueue` | 4927fe6d22720366aa249e1abc3d2144498dea09 |
| `third_party/norns/third-party/link` | adbbb529831c22edecba20e983343b3b23a73f60 |
| `third_party/norns/third-party/link/modules/asio-standalone` | 01b4e87c04abd4daec58e40463bcdc150085b269 |
| `third_party/norns/third-party/doctest` | 1da23a3e8119ec5cce4f9388e91b065e20bf06f5 |
| `third_party/norns/third-party/trompeloeil` | 2a633b923f32cebc336dc8a6a77e4c04f2238106 |
