# engine/

The engine process (`morns-engine`), one per plugin instance. C/C++, built by CMake.
Architecture: DESIGN §4–§5. Terms: docs/GLOSSARY.md.

## Subdirectories

| Dir | Holds |
|---|---|
| `rt/` | Everything that runs on the RT audio thread |
| `bridge/` | Shared-memory protocol with the plugin shell; `protocol.h` is the spec |
| `matron/` | Port of norns matron (weaver, events, clocks, metros, screen) |
| `platform/` | macOS replacements for matron's Linux backends |
| `crone/` | Port of crone's mixer DSP and softcut, driven from `rt/` |
| `sc_host/` | Embedded scsynth World (custom audio driver) and the sclang child process |
| `devices/` | grid/arc, CoreMIDI, crow, HID, OSC device threads |

## Rules

- RT safety: code in `rt/` is `[[clang::nonblocking]]`. No allocation (`malloc`, `new`,
  `std::string` construction), no locks (`std::mutex`), no Objective-C, no `printf`/logging,
  no unbounded loops. Pass data in and out through preallocated lock-free rings.
  `just check` enforces the basics with `scripts/lint-rt.py` (text-based); RTSan at test time will enforce the rest.
- Any diff touching `rt/` or `bridge/` gets an `rt-auditor` review before the PR is marked ready.
- Port matron and crone by copying upstream C/C++ from `third_party/norns` into `matron/` or
  `crone/` and changing the copy. Linux-isms (evdev, udev, ALSA, JACK, `clock_nanosleep`)
  go behind `platform/`, never inline `#ifdef`s in ported code.
- Keep ported code close to upstream (names, structure), so a re-pin to norns 3.x stays a diff.
  The copies in `matron/` are clang-formatted by `just fmt`: clang-format the upstream files
  first when diffing them against a re-pin.
- The bridge header is the protocol spec. Docs and comments link to `bridge/protocol.h`
  rather than restating it.
- The norns home path is translated in one place (path model ADR pending in PR #35);
  other code calls the translator.

## Tests

C++ tests live under `tests/<name>/` with ctest label `<name>`; run `just test <name>`.
