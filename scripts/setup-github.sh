#!/usr/bin/env bash
# Create and configure github.com/marcja/morns.
# Run once from the repo root on your Mac:  ./scripts/setup-github.sh
# Safe to re-run: each step skips or overwrites what already exists.
# Needs: gh (logged in as marcja, with the default scopes), git.
set -euo pipefail

OWNER=marcja
REPO=morns
FULL="$OWNER/$REPO"
cd "$(dirname "$0")/.."

step() { printf '\n==> %s\n' "$*"; }

step "Checking gh login"
gh auth status >/dev/null
[[ "$(gh api user --jq .login)" == "$OWNER" ]] || { echo "gh is not logged in as $OWNER"; exit 1; }

# ---------------------------------------------------------------- local repo
step "LICENSE (GPL-3.0 text from GitHub's license API)"
[[ -f LICENSE ]] || gh api licenses/gpl-3.0 --jq .body > LICENSE

step "Local git repo and first commit"
[[ -d .git ]] || git init -b main
chmod +x scripts/*.sh
if [[ -d scripts/dot-github ]]; then   # remote tools can't write .github/, so it arrives here
  mkdir -p .github
  cp -R scripts/dot-github/. .github/
  rm -rf scripts/dot-github
fi
git add -A
if ! git diff --cached --quiet; then
  git commit -m "Design, harness plan, script survey and repo scaffolding"
fi

# ---------------------------------------------------------------- create
step "Creating $FULL (public) and pushing main"
if gh repo view "$FULL" >/dev/null 2>&1; then
  echo "exists; skipping create"
  git remote get-url origin >/dev/null 2>&1 || git remote add origin "https://github.com/$FULL.git"
  git push -u origin main
else
  gh repo create "$FULL" --public --source=. --remote=origin --push \
    --description "monome norns as a macOS CLAP plugin: run norns scripts inside a DAW"
fi

# ---------------------------------------------------------------- settings
step "Repo features and merge settings (squash only, auto-merge, delete merged branches)"
gh repo edit "$FULL" \
  --enable-issues=true --enable-wiki=false --enable-projects=false --enable-discussions=false \
  --enable-squash-merge=true --enable-merge-commit=false --enable-rebase-merge=false \
  --enable-auto-merge=true --delete-branch-on-merge=true --allow-update-branch=true \
  --add-topic monome,norns,clap,audio-plugin,supercollider,softcut,lua,macos
gh api -X PATCH "repos/$FULL" \
  -f squash_merge_commit_title=PR_TITLE -f squash_merge_commit_message=PR_BODY >/dev/null

step "Security: Dependabot alerts and fixes, secret scanning, push protection, private vulnerability reporting"
gh api -X PUT "repos/$FULL/vulnerability-alerts" >/dev/null
gh api -X PUT "repos/$FULL/automated-security-fixes" >/dev/null
gh api -X PUT "repos/$FULL/private-vulnerability-reporting" >/dev/null
gh api -X PATCH "repos/$FULL" --input - >/dev/null <<'JSON'
{"security_and_analysis": {
  "secret_scanning": {"status": "enabled"},
  "secret_scanning_push_protection": {"status": "enabled"}}}
JSON

step "Actions: only GitHub-owned and verified actions; read-only default token"
gh api -X PUT "repos/$FULL/actions/permissions" -F enabled=true -f allowed_actions=selected >/dev/null
gh api -X PUT "repos/$FULL/actions/permissions/selected-actions" \
  -F github_owned_allowed=true -F verified_allowed=true >/dev/null
gh api -X PUT "repos/$FULL/actions/permissions/workflow" \
  -f default_workflow_permissions=read -F can_approve_pull_request_reviews=false >/dev/null

# ---------------------------------------------------------------- labels
step "Labels"
for l in bug documentation enhancement; do   # replaced by type:* labels
  gh label delete "$l" --repo "$FULL" --yes >/dev/null 2>&1 || true
done
label() { gh label create "$1" --repo "$FULL" --color "$2" --description "$3" --force >/dev/null; }
label "type:feature"   1d76db "New behavior"
label "type:bug"       d73a4a "Something morns does wrong"
label "type:chore"     c5def5 "Maintenance, dependencies, tooling"
label "type:spike"     5319e7 "Time-boxed investigation (M0-style)"
label "type:docs"      0075ca "Documentation only"
for a in engine bridge matron crone sc plugin gui devices hub harness compat bench; do
  label "area:$a" ededed "Area: $a"
done
label "status:ready"          0e8a16 "Unblocked and ready to pick up"
label "status:in-progress"    fbca04 "An agent or person is working on it"
label "status:blocked"        b60205 "Waiting on another ticket"
label "status:needs-decision" d93f0b "Needs a decision from Marc (becomes an ADR)"
label "size:S"                bfd4f2 "Small: well under one session"
label "size:M"                bfd4f2 "Medium: about one session"
label "compat"                006b75 "Compatibility failure group from the harness"
label "harness-friction"      cccccc "Recurring friction to fix in the harness (retro)"

# ---------------------------------------------------------------- milestones
step "Milestones (from DESIGN.md section 7)"
existing=$(gh api "repos/$FULL/milestones?state=all&per_page=100" --jq '.[].title')
milestone() {
  grep -qxF "$1" <<<"$existing" && return 0
  gh api -X POST "repos/$FULL/milestones" -f title="$1" -f description="$2" >/dev/null
}
milestone "H0 Agent harness"          "Scaffold, dependency cache, just commands, CLAUDE.md, ADRs, hooks, CI, reference-norns Docker image, M0 tickets. HARNESS.md section 10."
milestone "M0 Spikes"                 "libscsynth custom driver plays PolyPerc via sclang; cross-process wake latency p99 < 100 us; confirm norns SC version."
milestone "M1 Headless engine"        "Lua + crone headless; screen PNG, WAV out; virtual grid; no-engine scripts run."
milestone "M2 SuperCollider"          "Engines, commands, polls, jack_connect shim; PolyPerc/MollyThePoly/Timber scripts pass."
milestone "M3 Plugin shell"           "CLAP in Bitwig: audio, MIDI, host clock, resizable GUI with log drawer and software grid, state; clap-validator."
milestone "M4 Devices and maiden"     "grid/arc, CoreMIDI, crow, device ownership, morns hub with maiden and console relay."
milestone "M5 Automation, robustness" "Real CLAP params with restart-on-load, crash recovery, offline bounce, multi-instance."
milestone "M6 Compatibility push"     "At least 80% of catalog scripts pass (excluding Linux-binary scripts)."

# ---------------------------------------------------------------- ruleset
step "Ruleset for main: PRs only, CI 'check' must pass, linear history, no force-push or deletion"
if gh api "repos/$FULL/rulesets" --jq '.[].name' | grep -x main >/dev/null; then
  echo "ruleset 'main' exists; skipping"
else
  gh api -X POST "repos/$FULL/rulesets" --input - >/dev/null <<'JSON'
{
  "name": "main",
  "target": "branch",
  "enforcement": "active",
  "conditions": {"ref_name": {"include": ["~DEFAULT_BRANCH"], "exclude": []}},
  "bypass_actors": [],
  "rules": [
    {"type": "deletion"},
    {"type": "non_fast_forward"},
    {"type": "required_linear_history"},
    {"type": "pull_request", "parameters": {
      "required_approving_review_count": 0,
      "dismiss_stale_reviews_on_push": true,
      "require_code_owner_review": false,
      "require_last_push_approval": false,
      "required_review_thread_resolution": true}},
    {"type": "required_status_checks", "parameters": {
      "strict_required_status_checks_policy": true,
      "required_status_checks": [{"context": "check", "integration_id": 15368}]}}
  ]
}
JSON
fi

step "Done"
echo "https://github.com/$FULL"
echo "Next: tell Claude the repo exists, so it can attach it and file the ADRs and H0 tickets."
