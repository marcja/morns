#!/usr/bin/env bash
# Self-test for the PINS.md parsing in scripts/check-submodules.sh (pin_ok).
# Feeds fixture PINS.md variants and asserts pass/fail. Portable bash 3.2/5.
set -u
here=$(cd "$(dirname "$0")" && pwd)
CHECK_SUBMODULES_LIB=1 . "$here/check-submodules.sh"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/pins-test.XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
sha=a380c978f429103e08afc1d17e9efbf3e3c96ee2
fails=0

expect() { # expect pass|fail NAME CONTENT [PATH]
  want=$1; name=$2; path=${4:-third_party/clap-helpers}
  printf '%s\n' "$3" > "$tmp/PINS.md"
  if pin_ok "$tmp/PINS.md" "$path" "$sha"; then got=pass; else got=fail; fi
  if [ "$got" = "$want" ]; then echo "ok   $name"; else echo "FAIL $name (want $want, got $got)"; fails=$((fails+1)); fi
}

hdr='| Submodule | Tag / SHA | Upstream | Reason |
|---|---|---|---|'

expect pass c1-good-row "$hdr
| \`third_party/clap-helpers\` | $sha | https://example.org | No upstream tags. |"
expect pass c2-good-row-no-backticks "$hdr
| third_party/clap-helpers | $sha | https://example.org | No upstream tags. |"
expect fail c3-no-reason-column "| \`third_party/clap-helpers\` | $sha |"
expect fail c3b-empty-reason "$hdr
| \`third_party/clap-helpers\` | $sha | https://example.org |  |"
expect fail c4-prose-only "third_party/clap-helpers is pinned to $sha because upstream has no tags."
expect fail c5-prefix-collision "$hdr
| \`third_party/clap-helpers\` | $sha | https://example.org | No upstream tags. |" third_party/clap
expect fail c6-sha-not-in-sha-column "$hdr
| \`third_party/clap-helpers\` | v1.0 | https://example.org | was $sha |"
expect fail c7-wrong-sha "$hdr
| \`third_party/clap-helpers\` | 0000000000000000000000000000000000000000 | https://example.org | reason |"

if [ "$fails" -ne 0 ]; then echo "PIN TESTS: FAIL ($fails)"; exit 1; fi
echo "PIN TESTS: PASS"
