---
name: triage-decision
description: >-
  Fast, zero-output-cost PR review routing and GitHub issue triage using Google's Gemini Decisions API (gemini-decision-2).
  Use before launching full reasoning sessions when classifying or prioritizing batches of open PRs or issues (e.g., routing PRs to dots_only vs neon_xhigh vs astra_xhigh, or filtering moot #5156 issues).
---

# Batch Triage & Review Routing (`gemini-decision-2`)

Use generative models to write and inspect code, and `gemini-decision-2` (`POST https://generativelanguage.googleapis.com/v1beta/decisions`, zero output tokens) to pre-filter large batches of issues or pull requests before spending reasoning-session quota.

## Requirements & data notice

- `GEMINI_API_KEY` exported in the environment (or configured as a saved secret).
- `curl` and `jq` installed.
- **External service notice:** any text piped to `stdin` is sent to Google's external Gemini API (`https://generativelanguage.googleapis.com/v1beta/decisions`). Never pipe secrets, credentials, or private tokens; the endpoint is fixed in `score-decisions.sh` and cannot be redirected by environment variables.

## Usage

Pipe a PR or issue summary (title, body, changed files list) into [score-decisions.sh](./scripts/score-decisions.sh):

```sh
# Route a pull request's review tier (dots_only | neon_xhigh | astra_xhigh)
env -u GH_TOKEN gh pr view 6503 -R buster14a/buster --json title,body,files \
  | .agents/skills/triage-decision/scripts/score-decisions.sh pr

# Triage an open GitHub issue (moot #5156 check, hot-path check, 1..5 priority)
env -u GH_TOKEN gh issue view 5296 -R buster14a/buster --json title,body,labels \
  | .agents/skills/triage-decision/scripts/score-decisions.sh issue
```

## Interpreting scores

- **PR mode (`pr`):**
  - Escalate to `pr-review-neon` (`Gemini Neon Extra`) when `review_tier` selects `neon_xhigh` or `touches_hot_path` probability `>= 0.80`.
  - Flag for critical deep review when `review_tier` selects `astra_xhigh` or `silent_miscompile_risk >= 0.75`.
  - Leave routine/docs PRs to `dots` (`dots_only`).
- **Issue mode (`issue`):**
  - Skip and flag if `moot_deleted_path >= 0.85` (targets only paths deleted in `#5156`).
  - Prioritize items with `priority >= 4` and `single_core_0c >= 0.70` first.
- Recalibrate cutoffs against 10–20 labeled historical PRs/issues whenever upgrading decision model versions.
