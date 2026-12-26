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
   cc -O2 -o build/dco tools/dco/dco.c
   build/dco audit --base origin/main --head HEAD
   ```
   (Unshallow first with `env -u GH_TOKEN git fetch --unshallow` if `audit` reports incomplete history.)
5. **9700X timings match the final head:** if default-path or wavefront code changed after the last measurement, re-run `gate-9700x` and publish raw evidence to `buster14a/buster-performance` before queueing.

## 3. Enqueue or re-queue on the merge queue

Check the PR timeline first after a queue drop (a conflict-only drop can keep an earlier auto-merge request armed). When ready to enqueue with method `MERGE`:

```sh
curl -sS -f -X PUT \
  -H "Authorization: Bearer $GH_TOKEN" \
  -H "Accept: application/vnd.github+json" \
  "https://api.github.com/repos/buster14a/buster/pulls/PR_NUMBER/ccr/auto_merge" \
  -d '{"merge_method":"merge"}'
```

Verify either a `pull_request.enqueued` timeline event or a new `gh-readonly-queue/main/pr-PR_NUMBER-*` `merge_group` run before reporting the PR queued. Once queued, keep further commits local until the PR merges.
