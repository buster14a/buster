---
name: agy-github-ops
description: >-
  Pushes branches, opens pull requests, and posts issue or PR comments and reviews from Google Antigravity cloud VMs where $GH_TOKEN is a Bearer-only proxy stand-in and `gh`/`git push` fail with 401 or 403.
  Use whenever pushing a branch, opening a PR, or writing to GitHub on buster14a/* from an Antigravity cloud session.
---

# Antigravity Cloud VM GitHub Operations

In Google Antigravity cloud VMs (`/opt/antigravity` present), `$GH_TOKEN` is swapped by the egress proxy only in `Authorization: Bearer $GH_TOKEN` requests to `api.github.com`. Plain `gh` sends `token ...` (401) and `git push` sends Basic (401); the GitHub plugin (`env -u GH_TOKEN gh`) reads fine but gets 403 on comments, PRs and pushes.

## Reading from GitHub

Always clear `GH_TOKEN` for read-only `gh` and `git fetch` commands:

```sh
env -u GH_TOKEN gh pr list -R buster14a/buster
env -u GH_TOKEN git fetch origin main
```

## Pushing a branch (Git Data API)

Use [api-push.sh](./scripts/api-push.sh) to recreate a linear range `base..HEAD` through the Git Data API, verify every tree SHA matches locally, update the remote ref strictly fast-forward (`force: false`), and non-destructively align the local branch only when the worktree/index is clean, `origin` is an exact `github.com` URL for `<owner/repo>`, and the fetched ref equals the uploaded commit SHA:

```sh
.agents/skills/agy-github-ops/scripts/api-push.sh buster14a/buster agy/my-branch origin/main
# Append a fast-forward follow-up commit onto an already-pushed branch:
.agents/skills/agy-github-ops/scripts/api-push.sh buster14a/buster agy/my-branch PREVIOUS_REMOTE_SHA
```

`api-push.sh` rejects non-ancestor base refs, merge commits, and all non-fast-forward updates (GitHub's REST `GET`+`PATCH` is not an atomic compare-and-swap; for rewritten histories, push to a new branch name instead). It never runs `git reset --hard`, and fails without moving `HEAD` if a concurrent push moved the remote ref. After pushing, run `build/dco audit --base origin/main --head HEAD` to confirm every commit carries the required sign-off trailer.

## Opening a PR or posting a comment / review

Use [api-post.sh](./scripts/api-post.sh), which validates that the body includes the required `Agent session:` and `Model:` attribution footer (`AGENTS.md`, "Attribution for agent-authored GitHub activity") before posting:

```sh
# Open a pull request
.agents/skills/agy-github-ops/scripts/api-post.sh pr buster14a/buster agy/my-branch main "PR title" /tmp/pr-body.md

# Post an issue or PR comment
.agents/skills/agy-github-ops/scripts/api-post.sh comment buster14a/buster 1234 /tmp/comment.md

# Post a PR review (COMMENT, APPROVE, or REQUEST_CHANGES)
.agents/skills/agy-github-ops/scripts/api-post.sh review buster14a/buster 1234 COMMENT /tmp/review.md
```

Never ask the user to reconnect the GitHub plugin or change the secret's auth mode from Bearer.
