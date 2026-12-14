# SuperCollider version on norns v2.9.4

Researched 2026-12-13 for ticket #21 (ADRs 0002, 0007).

**Answer:** norns v2.9.4 devices run SuperCollider **3.13.0-dev**, an unreleased build from
the `develop` branch. We pin the nearest release, **`Version-3.13.0`**.

## Evidence

Each source, and what it says:

1. **Device logs.** Users' norns logs print `Welcome to SuperCollider 3.13.0-dev.` from the
   220306 image through 2026:
   - https://llllllll.co/t/22822/170 (2022-03)
   - https://llllllll.co/t/60374/118 (2023-09)
   - https://llllllll.co/t/51919/131 (2024-04)
   - https://llllllll.co/t/62726/80 (2025-06)
   - https://llllllll.co/t/63427/7 (2025-09)
   - https://llllllll.co/t/45884/200 (2026-09)
2. **monome/norns-image `build-dev-image.md`** (line 100) clones supercollider at HEAD, with no
   tag. The file was last edited 2022-02-26. Images 221214 through 250530 are all tagged at
   norns-image commit `71280e7` (2022-06-18), and none of them mention SuperCollider.
   https://github.com/monome/norns-image/blob/main/build-dev-image.md
3. **supercollider `develop` history.** `SCVersion.txt` read `3.13.0-dev` from commit
   `6e354503ca` (2022-01-11) to `1ad2c277ba` (2022-11-13). So the device build is a develop
   commit from that window, most likely February to March 2022 (matching the image build date).
   https://github.com/supercollider/supercollider/commits/develop/SCVersion.txt
4. **norns v2.9.4 `Dockerfile`** (lines 42-43, CI only, added 2025-06) installs SuperCollider
   3.13.0 and sc3-plugins `Version-3.13.0`.
   https://github.com/monome/norns/blob/v2.9.4/Dockerfile
5. **norns update tarballs** (2.9.4 = 260102) update norns only; they don't rebuild SuperCollider.
   So the SC version is fixed by the image, not by the norns release.

## Decision

| Submodule | Pin | Why |
|---|---|---|
| `third_party/supercollider` | `Version-3.13.0` (31885032db394f4d2b7d39eaf90e17927383e39d) | Nearest release to 3.13.0-dev, and what monome's CI uses. |
| `third_party/sc3-plugins` | `Version-3.13.0` (cd37e2f09d84085c0c72a5016310574d7e8d6d53) | Matches the SC pin and norns' CI. The device's sc3-plugins ref is unknown. |
| `third_party/mi-UGens` | `v0.0.9` (10f6824f68ad63475f67dfe3fe5016e2d2634f84) | Newest tag. Its tags aren't tied to SC versions. |

mi-UGens is not part of norns-image. Users install it through scripts, for example
https://github.com/schollz/supercollider-plugins, which builds it against SC 3.12.2 headers.
Whether v0.0.9 builds against 3.13.0 is checked when the UGens are built (out of scope here).

Tag SHAs were checked with `git ls-remote` on 2026-12-13. Nested submodules keep upstream's
pins; they are listed in `third_party/PINS.md`.

No decision request was needed: the evidence points clearly at 3.13.x. Choosing the nearest
tag over an untagged develop SHA is a judgement call, recorded here.

## Caveat

`Version-3.13.0` (released 2023) includes about 8 months of develop work plus release-candidate
fixes that are newer than the device build. The exact device SHA can't be recovered from public
sources. If a device is available, run `sclang -v` (or read the `Welcome to SuperCollider` line in
the log) and record the result here.
