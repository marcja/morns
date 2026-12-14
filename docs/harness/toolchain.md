# Toolchain

The compilers and tools that build and check morns, in CI and on the developer Mac.
arm64 only (ADR 0015). Tool versions for formatting and linting are pinned in
`scripts/tools.lock`; this file records the rest. Update it when either side changes.

## CI (`.github/workflows/ci.yml`, job `check`)

| Item | Version | How it's chosen |
|---|---|---|
| Runner | `macos-15` arm64 (image 20261130.0572.1 when recorded) | `runs-on` |
| Xcode | 26.3 (17C529) | `sudo xcode-select -s /Applications/Xcode_26.3.app` |
| Compiler | Apple clang 17.0.0 (clang-1700.6.4.2) | printed by the "Select Xcode" step |
| CMake, Ninja | 4.5.1, 1.13.2 (runner image) | not pinned; printed in the log |
| just, shellcheck, stylua, clang-format | `scripts/tools.lock` | `scripts/setup-macos.sh` (SHA-256-verified binaries; clang-format 23.1.5 wheel from PyPI, hash-pinned) |
| ccache | latest Homebrew | `brew install ccache`; cache dir `~/.cache/morns/ccache` restored with `actions/cache` |

## Local (Marc's Mac, recorded 2026-12-13)

| Item | Version |
|---|---|
| macOS | 27.2.1 (26B131), arm64 |
| Xcode | none: Command Line Tools 27.2.0 (`/Library/Developer/CommandLineTools`) |
| Compiler | Apple clang 21.0.0 (clang-2100.4.1.1) |
| CMake, Ninja, ccache | 4.5.1, 1.13.2, 4.14.4 (Homebrew) |
| just, shellcheck, stylua, clang-format | 1.59.0, 0.12.0, 2.7.0, 23.1.7 (Homebrew) |

Local stylua (2.7.0) is newer than `scripts/tools.lock` (2.6.0). `fmt.sh` only checks it once the
repo has Lua files of its own; pin it back (or bump the lock) before then.

CI and local use different Apple clang releases. A warning or error that shows up on only one
side is a toolchain difference: note it in the friction log and pin the CI Xcode closer if needed.
