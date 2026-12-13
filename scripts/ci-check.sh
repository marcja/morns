#!/usr/bin/env bash
# Placeholder CI check until H0 adds `just check`.
# Verifies the required docs exist and relative Markdown links resolve.
set -euo pipefail
cd "$(dirname "$0")/.."

fail=0
for f in README.md LICENSE docs/DESIGN.md docs/HARNESS.md; do
  [[ -f "$f" ]] || { echo "missing: $f"; fail=1; }
done

while IFS= read -r md; do
  dir=$(dirname "$md")
  # relative links: ](path) or ](path#anchor); skip URLs, mailto and pure anchors
  links=$(grep -oE '\]\([^)]+\)' "$md" | sed -E 's/^\]\(//; s/\)$//; s/#.*$//' \
            | grep -vE '^$|^[a-zA-Z][a-zA-Z0-9+.-]*:' || true)
  while IFS= read -r link; do
    [[ -z "$link" ]] && continue
    [[ -e "$dir/$link" ]] || { echo "broken link in $md: $link"; fail=1; }
  done <<< "$links"
done < <(git ls-files '*.md')

if [[ $fail -ne 0 ]]; then
  echo "CI CHECK: FAIL"; exit 1
fi
echo "CI CHECK: PASS"
