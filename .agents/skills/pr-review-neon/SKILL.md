---
name: pr-review-neon
description: >-
  Structured three-pass code review for buster14a/buster pull requests (especially hot paths, wavefront codegen, optimizer, and linker changes), building and exercising the branch and always posting the review on GitHub.
  Use when asked to review a pull request or check follow-up pushes on a PR.
---

# Pull Request Review (3-Pass Build-and-Break)

## 1. Fetch and inspect the exact head

Read the PR description, existing comments and reviews unfiltered before checking the diff:

```sh
env -u GH_TOKEN gh pr view PR_NUMBER -R buster14a/buster --comments
env -u GH_TOKEN gh pr diff PR_NUMBER -R buster14a/buster
```

Record the exact head SHA you review so follow-up rounds know what was verified.

## 2. Run three separate review passes

1. **Pass 1 — Wrong code & soundness:** look for silent miscompiles, undefined behavior, ABI/calling-convention bugs, alias/lifetime mistakes, uninitialized lanes, integer overflow, missing error checks, or stale cache keys when `main` moves.
2. **Pass 2 — Zen 5 performance & layout:** inspect for added branches/mispredicts, spills, extra passes, scalar fallbacks on vector paths, L1I hot-`.text` bloat (> 32 KiB / hot section cap), or missing 9700X `main`-vs-`head` evidence on default-path changes. Remember: reading code cannot prove a speedup; require controlled 9700X measurements.
3. **Pass 3 — Verification & tests:** check whether edge cases, negative/diagnostic cases, sanitizers, and style/one-return/DCO/inventory rules are covered.

## 3. Build and try to break the change

Do not review by reading the diff alone. Check out the PR head, build it, run the affected tests/gates (`wf_gates` or the owning linker `test-*` commands), and run targeted adversarial inputs against the changed paths where feasible.

## 4. Always post the review on GitHub

A chat-only summary is never sufficient. Write the review to a temporary file (including verified head SHA, commands run, blocking findings vs. non-blocking nits, and the required `Agent session:` / `Model:` footer) and post it on the PR itself:

- In an Antigravity cloud VM: `.agents/skills/agy-github-ops/scripts/api-post.sh review buster14a/buster PR_NUMBER COMMENT /tmp/review.md`
- Outside an Antigravity cloud VM: `gh pr review PR_NUMBER --comment --body-file /tmp/review.md`

*(GitHub refuses self-approval when authenticated as the PR author; use `COMMENT` in that case.)*
