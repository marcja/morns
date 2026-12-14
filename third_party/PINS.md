# Third-party pins

Every top-level submodule under `third_party/` is pinned to an exact upstream tag.
Where upstream has no tag, the SHA is listed here with the reason.
`scripts/check-submodules.sh` enforces this: a submodule whose HEAD is not an exact
tag must have a row below whose SHA matches HEAD and whose reason is not empty.

Nested submodules (inside norns, supercollider, sc3-plugins and mi-UGens) keep upstream's pins;
they are not re-pinned here.

| Submodule | Tag / SHA | Upstream | Reason |
|---|---|---|---|
| `third_party/norns` | `v2.9.4` (14bbeae8646c6717f6bb44c8cd60250bf94b6042) | https://github.com/monome/norns | Baseline per ADR 0007. |
| `third_party/lua` | `v5.3.6` (75ea9ccbea7c4886f30da147fb67b693b2624c26) | https://github.com/lua/lua | norns targets Lua 5.3; 5.3.6 is the last 5.3 release. |
| `third_party/liblo` | `0.36` (025f277275e6b81032a72dfb0b131adab80363e6) | https://github.com/radarsat1/liblo | Latest release at the time of pinning (2026-12-13). |
| `third_party/clap` | `1.2.11` (e0657772aac32bb40ab383d9bc2e342ee77aab6a) | https://github.com/free-audio/clap | Latest 1.2.x release tag at the time of pinning. |
| `third_party/clap-helpers` | a380c978f429103e08afc1d17e9efbf3e3c96ee2 | https://github.com/free-audio/clap-helpers | Upstream publishes no tags; pinned to `main` HEAD on 2026-12-13 (commit dated 2026-10-18). |
| `third_party/supercollider` | `Version-3.13.0` (31885032db394f4d2b7d39eaf90e17927383e39d) | https://github.com/supercollider/supercollider | norns v2.9.4 devices run 3.13.0-dev (an untagged develop build); 3.13.0 is the nearest release and what norns' own CI uses. See docs/research/supercollider-version.md. |
| `third_party/sc3-plugins` | `Version-3.13.0` (cd37e2f09d84085c0c72a5016310574d7e8d6d53) | https://github.com/supercollider/sc3-plugins | Matches the SC pin; norns v2.9.4 CI Dockerfile uses this tag. The device's sc3-plugins ref is unknown. |
| `third_party/mi-UGens` | `v0.0.9` (10f6824f68ad63475f67dfe3fe5016e2d2634f84) | https://github.com/v7b1/mi-UGens | Newest tag. Tags are not tied to SC versions; v0.0.9 plausibly builds against SC 3.13.0 headers (unverified until the UGen build ticket). norns-image doesn't ship it. |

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

## Nested submodules of the SuperCollider pins (upstream pins, for reference)

| Path | SHA |
|---|---|
| `third_party/supercollider/editors/sc-el` | d8296a9af54d145703726328e22b9e89a08476af |
| `third_party/supercollider/editors/scvim` | 4b738f8a13056e0a74227135ff928c0149d233eb |
| `third_party/supercollider/external_libraries/hidapi` | 7affd87c9c0426deec8a9bc7a33f5aee9eba1047 |
| `third_party/supercollider/external_libraries/link` | c1449edb28ccba86396a46a9989b8795960160a9 (`Link-3.0.2`) |
| `third_party/supercollider/external_libraries/link/modules/asio-standalone` | 722f7e2be05a51c69644662ec514d6149b2b7ef8 |
| `third_party/supercollider/external_libraries/nova-simd` | 2bdc68bc5704a42578300a4c18411df2405cb307 |
| `third_party/supercollider/external_libraries/nova-tt` | 55da93741e76632579b63004d3378139e32d634f |
| `third_party/supercollider/external_libraries/portaudio/portaudio_submodule` | 147dd722548358763a8b649b3e4b41dfffbcfbb6 |
| `third_party/supercollider/external_libraries/yaml-cpp` | 728e26e42645d4d70ca65522990f915f47b47a50 |
| `third_party/sc3-plugins/external_libraries/nova-simd` | 314068939cd52cb44cd7d46c1db309a777fd8686 |
| `third_party/sc3-plugins/external_libraries/stk` | a506acc7082f5b602a42bbecfdc586fad0228c89 |
| `third_party/mi-UGens/projects/MiBraids/libsamplerate` | 2ccde9568cca73c7b32c97fefca2e418c16ae5e3 |

Note: SuperCollider's nested Link (3.0.2) differs from norns' nested Link (see above). Which one
the SC host links against is decided when SuperCollider is built, not here.
