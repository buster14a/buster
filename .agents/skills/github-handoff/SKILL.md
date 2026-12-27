---
name: github-handoff
description: >-
  Hands off in-progress work cleanly onto GitHub by posting current state on the PR, releasing every claimed issue, cleaning up benchpress directories and one-off triggers, and syncing llm-memory before stopping.
  Use whenever the owner asks to "hand off" or stop work on an issue or pull request.
---

# Hand Off Onto GitHub

"Hand off" always means writing durable state onto GitHub and stopping cleanly — **never** spawn or fork a follow-on agent session.

## Checklist

1. **Preserve unpushed work (if any):** commit WIP cleanly (or export a verified `git format-patch` series into `buster14a/buster-performance` if no PR push was requested), and note what was tested vs. untested.
2. **Comment on the PR** (with the required `Agent session:` / `Model:` footer):
   - Exact branch name and head SHA
   - What is verified (tests, sanitizers, 9700X sweeps and links to `buster-performance` records)
   - What remains to be done in order
   - Any leftovers (directories on `benchpress`, open check-ins, worktrees)
3. **Release every claimed issue:** comment on each claimed issue that the claim is released, linking the PR handoff comment, so another session can pick it up cleanly.
4. **Clean up host & scheduler leftovers:**
   - Remove only this session's directory under `~/buster-fast-bench/` on `benchpress` (never delete another session's directory).
   - Delete any one-off scheduled check-in triggers belonging to this work.
5. **Sync `llm-memory`:** mark any relevant session memory note handed off and run `env -u GH_TOKEN ~/llm-memory/bin/llm-memory sync`.
6. **Stop:** end the turn without starting new runs or opening follow-on sessions.
