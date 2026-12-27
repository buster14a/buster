---
description: GitHub credentials in Antigravity cloud sessions - use Bearer curl or the plugin, never ask David to reconnect
---

# GitHub in Antigravity cloud sessions

Only Google Antigravity loads this file (Claude Code and Codex read `AGENTS.md`).
It applies in Antigravity cloud VMs (`/opt/antigravity` exists). Read it before
your first GitHub call:

- `$GH_TOKEN` is a proxy stand-in for David's valid PAT. The proxy swaps it only
  in `Authorization: Bearer $GH_TOKEN` to api.github.com. `gh` sends `token ...`
  and git sends Basic, so both get 401 while `GH_TOKEN` is set. The token is not
  expired and reconnecting the GitHub plugin does not help; don't ask David to.
  The secret's auth mode must stay Bearer (Custom Header made the proxy refuse it).
- buster14a/*: read with `env -u GH_TOKEN gh ...` (the plugin). Post issues,
  comments and PRs with curl and the Bearer header. Push a branch by recreating
  the commit through the Git Data API (blobs, tree with base_tree, commit with
  the same author/committer/message, then refs) and check the tree SHA matches.
  The plugin can read and create issues but gets 403 on comments, closing
  issues, PRs and `git push`.
- buster14a/llm-memory (moved from davidgmbb/llm-memory on 2026-12-15): both
  the PAT and the plugin can read it; check which can push before relying on
  either (`env -u GH_TOKEN bin/llm-memory sync`, or Git Data API pushes via
  Bearer curl if the plugin gets 403).

- Workspace hooks and skills: `.agents/hooks.json` bootstraps `~/llm-memory`,
  userspace `tailscaled`, and `PreToolUse` safety guards; use the
  `agy-github-ops` skill (`.agents/skills/agy-github-ops/scripts/api-push.sh`
  and `.agents/skills/agy-github-ops/scripts/api-post.sh`) instead of
  hand-crafting Git Data API curl calls. Full guide:
  [Antigravity setup](docs/commands/antigravity.md).

Details: `projects/buster-fast/antigravity-vm-github-and-benchpress.md` in buster14a/llm-memory.
