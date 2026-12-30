# Agent sessions

Shared operational details moved out of [AGENTS.md](../../AGENTS.md) so the root
instruction file stays under 24,000 bytes (documented as Google Antigravity's
per-file rule limit in [Antigravity Rules](https://antigravity.google/docs/rules/)
and observed directly when the previous 28,165-byte `AGENTS.md` was truncated
by 4,187 bytes in Antigravity sessions). [Command index](README.md).

## Repository identity

The current compiler is `buster14a/buster` (GitHub repository ID `1421805693`,
formerly `buster14a/buster-fast`). The previous implementation remains
maintained at `buster14a/buster-legacy` (ID `1071732997`) with its own
history, issues and pull requests. Verify the destination ID when retargeting a
checkout or writer; old `buster14a/buster` links now address this compiler.

Operational names that stay unchanged after the rename:

- Local checkout directories, `~/buster-fast-bench/`, the shared host lock,
  `~/llm-memory/projects/buster-fast/` and its memory symlinks.
- The `buster-fast-9700x` concurrency prefix. PR queues replace pending and
  cancel in-progress superseded runs; queue candidates use separate run-id
  groups; pushes to main run no checks. Hardware jobs still share the host lock.
- Source paths, executable names and object-file metadata.

Do not rename these operational resources by text replacement.

## GitHub attribution templates

Every agent session that opens an issue or pull request, posts a comment,
review, inline review comment or reply, or edits an existing issue or PR body
must append its **own** attribution footer with real values:

```text
---
Agent session: [private session](https://provider.example/private/session)
Model: Provider / exact model identifier
```

Where the provider exposes no shareable session URL, post the session
identifier and state that no share URL is exposed:

```text
---
Agent session: ses_0123456789abcdef (Provider session ID; no share URL is exposed)
Model: Provider / exact model identifier
```

Rules for the footer:

- A session URL must be a **stable, authentication-gated permalink** to the
  actual session, never a public transcript or an `anyone with the link` share
  link. Privacy comes from provider access controls, because the URL text is
  visible on public GitHub.
- Never include credentials, signed access URLs, API tokens, private logs or
  conversation contents.
- Record the exact provider and model name/version reported to the session; do
  not invent model details.
- For posts involving several sessions, attribute each contributing session and
  model. After a handoff, new comments, reviews and edits identify the session
  actually making them. Do not rely on a branch, commit message, prior comment
  or local record to identify the posting session.
- This provenance is separate from human authorship and DCO sign-off.

## Writing for maintainers

Write like an engineer explaining a change to another engineer who knows the
project but has not read the session. Use plain, exact language. Start with the
answer, then explain why it matters and how the code behaves. A short paragraph
that names the mechanism is worth more than a long list of changed files.
Use headings, tables and lists when they help the reader compare facts or find
a decision; omit them when two sentences are enough. Avoid generic praise,
marketing language, filler, repeated summaries, and formulaic contrasts.
Do not imitate a provider's branding or claim to be another model.

- **Issues:** use a specific title naming the affected path and failure or
  opportunity. For a bug, state the expected and actual behavior, the smallest
  useful reproducer, affected revision and code location, and the impact.
  Separate a confirmed cause from a hypothesis. For a performance or design
  issue, name the limiting resource, pinned baseline, proposed mechanism,
  measured evidence versus estimates, and a falsifiable success criterion.
  Specify scope, constraints, dependencies and what is deliberately excluded
  when they matter. Keep simple issues short; the existing issue-claim and
  fix-what-you-notice rules still apply.
- **Pull requests:** start with what the patch changes and why, then explain
  non-obvious choices and invariants. Show what was verified on the stated
  revision, using concrete commands or evidence links; name failed, skipped or
  pending checks. For timings, include exact base/head, host, methodology,
  placements, meaningful deltas and the applicable gate. Do not mix simulated
  results, replay estimates, author reports and measured hardware results.
  Use closing keywords only for issues fully resolved; name partial slices
  without claiming closure.
- **Reviews:** lead with **REVIEW CLEAR**, **REVIEW BLOCKED** or
  **REVIEW INCOMPLETE**, followed by the reviewed head SHA. CLEAR means no
  outstanding material review findings, not that CI or 9700X qualification is
  complete; state those separately. BLOCKED means a material finding remains:
  name the code location, triggering input or state, consequence, and focused
  fix or test. INCOMPLETE means necessary evidence or source was unavailable;
  say what is missing. Label optional suggestions as nonblocking. Follow-up
  reviews name the current head and explicitly say whether earlier findings
  are resolved. Review deeply, but do not manufacture findings for length.
- **Commits:** use a brief, imperative subject with the affected subsystem,
  for example `Wavefront: preserve signed wide operands in CAS loops`.
  Add a body when it explains why the change is necessary: describe the old
  behavior, the invariant the fix preserves, and relevant verification or
  issue references. Do not merely restate the diff or put session narration in
  the message. Keep commits coherent and preserve all required attribution and
  DCO trailers, with the sign-off last where applicable.

Before posting, read the text as someone encountering it for the first time.
Remove claims the evidence does not establish, distinguish what you ran from
what CI or another agent reported, and preserve the original source links.
Keep the [attribution footer](#github-attribution-templates) on all agent
GitHub posts and follow the [DCO mechanics](dco.md#maintainer-sign-off-mechanics).

### Links in GitHub posts

Keep every URL in an issue, pull request description, comment or review under
150 characters. Posts from cloud sessions have come back with longer links
wrapped in backticks, which GitHub stores and shows as code instead of a link.
Files pushed with git are not affected.

A link to a measurement record with a full commit hash has 112 characters
before the record's name, so a file inside it is over the limit. Pin it with
a 10-character hash, link only the record's directory, and name its files as
paths, such as `sweep/report.md`.

Before posting the text in `FILE`, this must print nothing:

```sh
grep -oE '\]\(https?://[^)]{142,}' FILE
```

After posting, compare the stored body with `FILE`. To repair a broken link,
edit the post with a shorter URL: the same one is wrapped again.

## Fix what you notice

Fix a bug you come across instead of filing an issue and walking away:

- **Simple: fix it**, related or not. Simple means you know the cause, the
  change is small and needs no design decision, and the area's existing gate
  plus a test case or two covers it.
- **In line with your issue** (same code, cause or feature): fix it even when
  it takes real work.
- **Leave an issue unfixed only if** the bug is unrelated and not simple, needs
  the owner's decision, or your session ends first. State which of these it is
  and what you know about the cause and fix in the issue.
- **Issues:** search open issues first. Claim and fix an unclaimed issue; add
  what you know to a claimed one and leave the fix to its owner. Claim an issue
  you file and will fix, and close it with the PR. Group finds with one cause
  into one issue.
- **Keep filing cheap:** spend tokens on the fix. An issue you will fix needs
  only a few lines (reproducer, expected vs. actual result, code location).
  Skip filing when the fix comes right away and describe it in the PR body. Do
  not run extra experiments just to write an issue.
- **Where it goes:** related fixes join your PR as their own commits with
  tests. Unrelated fixes share one second PR from `<session branch>-fixes` (the
  owner allows pushing that branch without asking). Finish your task first
  unless the bug blocks it, and do not hold up a ready PR for a new find.
- **Test in batches:** run each fix's own test as you write it, then run the
  area's full gate, sanitizers and any 9700X comparison once over all fixes
  together before pushing. If the batch fails, bisect the commit at fault and
  drop it if you cannot fix it soon. Batch the fixes you have; do not wait for
  more.

## PR updates

Before a long sweep or first PR push, check the committed work against
[`queue-conflicts --local`](ci.md#will-a-queued-change-conflict-with-mine).
Resolve conflicts with main before spending machine time. A queued change
can still drop out, so coordinate with its owner on overlapping edits.

Include the tests and fixes already in hand when opening the PR. The 9700X
comparison comes [once, after the review](wavefront-timing.md#when): say so in
the body. While it is open, collect the review findings you have, fix them
together in separate commits, and validate the resulting head once. Push that
batch once. Keep intermediate checkpoints on `-wip`. When the required
checks and reviews clear, follow the owner's queue instructions promptly. If
there are none, [Dot queues it](#queueing).
Do not wait for hypothetical feedback.

Avoid merging or rebasing solely to refresh a clean PR. If in doubt,
[`queue-conflicts --compare`](ci.md#would-a-refresh-change-what-lands)
shows whether your proposed update changes the tree that would land.
Put a report link or clarification in the PR body when it needs no tracked
change. Resolve real conflicts, required base updates and review requests.
Preserve necessary history and redo affected checks and measurements when
their inputs change. The queue still checks its exact candidate.

## Queueing

**Dot manages the merge queue:** an automatic task of the owner's on ChatGPT
that reviews PRs and queues what qualifies, in the order of
[the planner](ci.md#which-pull-request-goes-next). Don't queue your PR beside
it. If yours is urgent or has to wait, tell the owner: only the owner's own word
to Dot changes the order, and a comment or a label doesn't.

**If Dot is silent, finished work mustn't lie there.** If your own PR has been
ready for an hour and nobody has acted on it, queue it yourself (the owner's
rule of December 29, 2026).

- **Ready** means all of this, for the PR's current head:
  - the review is clear (**REVIEW CLEAR** with that SHA) and no finding or
    question on the PR is open;
  - CI is green;
  - a 9700X comparison that [the rules ask for](wavefront-timing.md#when) is
    done and within its limit;
  - it doesn't conflict with main, and waits for no other PR.
- **The hour** begins when the last of these became true. A new head begins it
  again.
- **Somebody has acted on it** if they queued it, asked something, or said why it
  waits or is held, on the PR or to you. A reason that Dot has given counts for
  as long as it's true: a place behind others, a conflict with one of them, a
  predecessor, or a hold. Then it's theirs to decide. What the owner has said
  about this PR goes before this rule, to hold it or to queue it at once.
- **Come back for it.** Don't wait in the session: set a check for the time when
  the hour is over and go on with other work. Read the PR again right before you
  queue it: its head, its comments and whether it still merges.
- **Never** queue another agent's PR this way, a draft, one that was taken out
  of the queue on purpose, or one that needs an exception, such as a result over
  the 1% limit. Ask the owner about those. A jump to the front is the owner's
  decision alone.

From December 28 to 29, 2026, half of the 938 hours that 158 merged PRs were
open went by after they were clear and green, the wait for the 9700X included.

## Checkpoints

A session can end at any moment: its usage runs out, its container is
discarded, or its provider stops it. Work that exists only in that session is
then lost, or takes hours to rebuild: an exported Codex transcript has the
commands and the prose, but no diffs and no command output.
So in any task longer than a few minutes, keep the unfinished work on GitHub:

- **When:** commit and push after each step that works, before each long run
  (a gate, a fuzz campaign, a 9700X sweep), as soon as a plan is frozen, and at
  least every 20 minutes in which something changed or was learned. A failed
  experiment, an investigation without a build and a finished sweep count too.
  If the tree doesn't build, the message says so. A checkpoint needs no gate or
  benchmark: those come once, before the pull request.
- **Where:** the session's own branch until its pull request is open. After
  that, `<session branch>-wip`, because each push to a pull request restarts
  its CI. The owner allows pushing that branch without asking. Open no pull
  request for a checkpoint, and push none to another session's branch.
- **Message:** start the subject with `WIP:`. The body lets a new session go on
  without the transcript: the goal, what is done, what was tried and rejected,
  what is next, and the exact commands with their results. An empty commit
  (`--allow-empty`) carries findings that changed no file, but never goes to a
  pull request's branch.
- **Raw results:** push them to `buster-performance` when a run ends, rejected
  experiments included, and name the record in the message. A folder on
  `benchpress` or in a container is not a backup: both get deleted.
- **Claim:** name the branch in the issue's claim comment, once, so that the
  next session finds it.
- **Cleaning up:** squash the `WIP:` commits into coherent ones before the pull
  request opens, keeping their trailers. Delete the `-wip` branch only when
  everything in it has merged or is recorded elsewhere. Rewrite only your own
  branch, never one that another session has taken over.

After an ordinary interruption, a new session goes on from the branch and its
last message. First look at what finished without it: the worktree, the branch,
subagents, and sweeps on `benchpress`, which run on.

Checkpoints are for durability, not for getting around a safety restriction. If
a provider blocked a request, don't repeat or disguise it in a new session.
If the block looks wrong, report it through the provider's feedback or support
and tell the owner. The saved work stays usable for whatever is permitted.

## Sharing the owner's machines' cores

Where `cores` is on `PATH` (the owner's own machines; `cores help`), every
multicore run goes through it: builds (`./build.sh`), the parallel test runner,
lane tests and benchmarks, `--jobs` campaigns and parallel clang oracles. It is
a first-come, first-served queue of physical cores, not a host lock:

```sh
CORES_TITLE="<session title>" CORES_LINK="<session, PR or issue>" cores -n 4 -- ./build.sh
cores --all -- ./build/compiler parallel < list
```

- A job waits for older jobs and its requested cores, then runs pinned to both
  threads of each at niceness 19 with `CORES` set to its count so tools that
  size by allowed CPUs (`nproc`, `parallel`'s `--jobs`, lanes) fit the grant.
  Pass `--jobs "$CORES"` or `--lanes "$CORES"` where a tool takes a count.
- A single-threaded run taking more than ~30 s (a fuzz campaign, a test or
  oracle without `--jobs`, a long benchmark) goes through `cores -n 1` so it
  neither shares a granted core's threads unseen nor overfills the pool past
  what `cores status` shows; shorter commands do not queue.
- Request only the cores the run can use, hold them per run rather than around
  a series, and let nested `cores` inside a job run immediately on the job's
  cores.
- `cores status` shows holders and waiters; `cores away` and `cores here` are
  the owner's switch between lending every core and keeping two interactive.
- None of this replaces the 9700X's lock: Zen 5 timings still come from
  `benchpress` under `exclusive.sh`.
