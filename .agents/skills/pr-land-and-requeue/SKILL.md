---
name: pr-land-and-requeue
description: >-
  Checklist for resolving conflicts, verifying CI and DCO sign-offs, confirming review clearance, and enqueueing or re-queueing a buster14a/buster pull request on the merge queue.
  Use before enqueueing a PR, when a PR is dropped from the merge queue, or when main moves and creates conflicts.
---

# Land, Resolve Conflicts, and Re-Queue a PR

## 1. Check for conflicts with `main` proactively

Whenever `main` moves or before long waits:

```sh
env -u GH_TOKEN git fetch origin main
git merge-tree --write-tree HEAD origin/main
```

If there are conflicts, merge `origin/main` immediately, resolve conflicts, re-read any `main` diff touching cached inputs or structs this PR depends on, re-run the affected tests, and push.

## 2. Pre-queue checklist (all must hold before arming auto-merge)

1. **Unfiltered review check:** list every PR comment, review and inline review thread without slicing or timestamp filters so nothing is hidden:
   ```sh
   env -u GH_TOKEN gh api --paginate repos/buster14a/buster/issues/PR_NUMBER/comments
   env -u GH_TOKEN gh api --paginate repos/buster14a/buster/pulls/PR_NUMBER/reviews
   env -u GH_TOKEN gh api --paginate repos/buster14a/buster/pulls/PR_NUMBER/comments
   ```
   Every finding must be fixed or answered on the PR on the current head.
2. **Review clearance required:** do **not** arm auto-merge before a review is cleared. If the PR is green and ready but not yet reviewed, leave it unqueued and prompt the owner. Never spawn a review subagent just to obtain clearance.
3. **CI and sanitizers green on the current head:** do not push extra commits while a CI run is nearly finished (a push cancels it). Run local sanitizer rows before queueing when PR checks skip them.
4. **DCO audit clean:**
   ```sh
   cc -O2 -o build/dco src/buster/tools/ci/dco.c
   build/dco audit --base origin/main --head HEAD
   ```
   (Unshallow first with `env -u GH_TOKEN git fetch --unshallow` if `audit` reports incomplete history.)
5. **9700X timings match the final head:** if default-path or wavefront code changed after the last measurement, re-run `gate-9700x` and publish raw evidence to `buster14a/buster-performance` before queueing.

## 3. Enqueue or re-queue on the merge queue

Check the PR timeline first after a queue drop (a conflict-only drop can keep an earlier auto-merge request armed). When ready to enqueue on `buster14a/buster`'s merge queue from an Antigravity cloud VM, pin the mutation to the exact **reviewed and qualified** head SHA (`EXPECTED_HEAD`) via `expectedHeadOid` and call `enqueuePullRequest` on `https://api.github.com/graphql` with `Authorization: Bearer $GH_TOKEN` (note: `pulls/PR_NUMBER/ccr/auto_merge` is Claude Code's proxy route and is not served by `api.github.com`):

```sh
EXPECTED_HEAD="<reviewed-and-qualified-40-char-sha>"
PR_NODE_ID=$(env -u GH_TOKEN gh pr view PR_NUMBER -R buster14a/buster --json id --jq '.id')

# Enqueue a CLEAN PR directly into the merge queue, pinned to EXPECTED_HEAD:
jq -n --arg id "$PR_NODE_ID" --arg head "$EXPECTED_HEAD" \
  '{query:"mutation($id: ID!, $head: GitObjectID!) { enqueuePullRequest(input: {pullRequestId: $id, expectedHeadOid: $head}) { mergeQueueEntry { id position state } } }", variables:{id:$id, head:$head}}' \
| curl -sS -f -X POST \
    -H "Authorization: Bearer $GH_TOKEN" \
    -H "Content-Type: application/json" \
    https://api.github.com/graphql \
    --data-binary @-
```

Inspect the JSON response body for an `errors` array (GraphQL returns HTTP 200 even on errors). If the head changed (`expectedHeadOid` mismatch) or the API reports an unknown, permission, or schema error, **stop and re-evaluate** from step 1 rather than retrying or falling back.

Only when `enqueuePullRequest` fails specifically for a verified legitimate not-yet-ready condition (and **only after review clearance**, never before and never on a generic failure), fall back to `enablePullRequestAutoMerge` pinned to the same `expectedHeadOid`:

```sh
jq -n --arg id "$PR_NODE_ID" --arg head "$EXPECTED_HEAD" \
  '{query:"mutation($id: ID!, $head: GitObjectID!) { enablePullRequestAutoMerge(input: {pullRequestId: $id, expectedHeadOid: $head, mergeMethod: MERGE}) { pullRequest { headRefOid autoMergeRequest { enabledAt mergeMethod } } } }", variables:{id:$id, head:$head}}' \
| curl -sS -f -X POST \
    -H "Authorization: Bearer $GH_TOKEN" \
    -H "Content-Type: application/json" \
    https://api.github.com/graphql \
    --data-binary @-
```

Confirm both `headRefOid` and the queue or auto-merge state before reporting status:

```sh
jq -n --argjson num PR_NUMBER \
  '{query:"query($num: Int!) { repository(owner: \"buster14a\", name: \"buster\") { pullRequest(number: $num) { number state headRefOid isInMergeQueue mergeQueueEntry { position state } autoMergeRequest { enabledAt mergeMethod } } } }", variables:{num:$num}}' \
| curl -sS -f -X POST \
    -H "Authorization: Bearer $GH_TOKEN" \
    -H "Content-Type: application/json" \
    https://api.github.com/graphql \
    --data-binary @-
```

Verify `headRefOid == EXPECTED_HEAD` before reporting status:
- Report the PR as **queued** only when `isInMergeQueue: true` (or a matching `gh-readonly-queue/main/pr-PR_NUMBER-*` `merge_group` run) confirms admission.
- When the legitimate `enablePullRequestAutoMerge` fallback was used and `autoMergeRequest.enabledAt` is set while `isInMergeQueue` is `false`, report it as **auto-merge armed / waiting** (not queued) until `isInMergeQueue: true` or matching `merge_group` evidence confirms admission.

Once queued or armed, keep further commits local until the PR merges.
