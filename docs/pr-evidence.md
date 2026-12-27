# What is still open on this pull request?

This is the paper checklist for [#6530](https://github.com/buster14a/buster/issues/6530).
Use it to hand an owner a short list of unanswered questions, each with a link and someone who can answer it.
It gives no permission to act. [The trial](pr-evidence-trial.md) follows two different outcomes.
On #6539 the deciding retest failed after merge. On #6543 the same files acquired a valid measurement
receipt on a new head. The new head still needed its own review and checks.

## One card per observation

Read published records and Git objects. Never run a branch's code, commands in comments or downloaded scripts to
fill the card. Keep it local. It does not post, trigger a check, queue, approve or merge anything.

- **PR and time** — repository ID, number and URL, observed at UTC, evidence cutoff UTC, draft status.
- **Change** — target ref and exact intended tip, common ancestor, head commit and tree, changed paths.
- **Order** — named predecessors and their tips, combined tests, holds, who set them and what releases them.
- **Candidate, when available** — actual commit, ordered parents, tree and changes relative to its first parent.
- **Open now** — one line per failure, wait, unknown or disputed exclusion. What would settle it, and who can do it?
- **Owner decision** — exact scope, head, base and order, actor, time and permalink, or unknown.

Use full object IDs on the card. Short IDs in the examples are for reading. At the end, recheck the refs,
order, latest attempts and discussion. If they changed during collection, date the old card and start another.
For a replay use only versions visible by the cutoff. Keep later corrections alongside the original.

### Short form to copy

| PR, observation and cutoff | Head and tree | Target, tip and predecessors | Candidate and parents if known |
| --- | --- | --- | --- |
| | | | |

| Open item and scope | Which exact inputs? | Result, source, who and when | What changed? | Next proof and contact |
| --- | --- | --- | --- | --- |
| Order and holds | | | | |
| Review and unresolved findings | | | | |
| DCO and provenance | | | | |
| PR checks, one per job | | | | |
| Local tests and sanitizers | | | | |
| 9700X comparisons and retests | | | | |
| Move receipt if applicable | | | | |
| Candidate checks and coverage | | | | |
| Owner decision or unknown | | | | |

Split rows whenever inputs, results or responsible people differ. Keep supporting detail with the record.
Lead the handoff with the unresolved items. Mark a later stage **future** while its inputs do not yet exist.

### Example handoff

> **[#6539](https://github.com/buster14a/buster/pull/6539) at 11:18:03 UTC, December 27, 2026** — head
> `6f836b4da` with timing in progress against `9dbbb6926`. [Source clear](https://github.com/buster14a/buster/pull/6539#issuecomment-8118162879).
> [Both PR checks passed](https://github.com/buster14a/buster/actions/runs/52095116805/attempts/1).
>
> - **Author** — revised O2 sweep and YARPGen verification pending. Link the final samples and rebuild record.
> - **Reviewer** — confirm the integrated pair, 0C identity, sanitizer timeout change and disposition of the
>   earlier over-limit cell. Keep the optional nested-join and dense-switch suggestions separate.
> - **Owner** — decision unknown. The reported Lua arithmetic ratios of 1.0240 and 1.0239 exceed 1.02.
>   Keep the [#6462 ordering constraint](https://github.com/buster14a/buster/pull/6539#issuecomment-8118903674)
>   in view. Candidate results are still ahead.

### One line per obligation or finding

| What to record | How to read it |
| --- | --- |
| Obligation and source | Name the applicable rule, inventory revision, reviewer request or owner instruction. Record **in scope**, **scope undecided** or **reviewed out of scope**. An exclusion needs the responsible person's reason, exact scope and link. |
| Identity and origin | Record what was actually checked, including the relevant inputs below, who said so, event time, immutable reference and retrieval time. Distinguish **reported**, **artifact inspected** and **independently reproduced**. |
| Evidence at the cutoff | **Current** requires a match on the relevant inputs. **Missing** means a named item is absent in a complete record. **Unknown** covers incomplete history, inaccessible evidence and ambiguous identity. **Pending** needs positive evidence of work outstanding. **Stale** names a changed input and preserves the earlier result. |
| Test result | Record **passed**, **failed**, **inconclusive** or **no result**, with any actual numbers. A complete, independently verified record can show a failure. A passing result can be stale. |
| Disposition | Keep the adverse result, any later fix or explicit exception and its authority in separate fields. A scope decision supplies no test result. Link the next proof or decision needed. Leave a claimed private exception unverified. |

### Read in this order

1. **Integration and provenance.** Check the target against main and the stack. Compare both the branch diff and
   the intervening changes, including shared definitions and build inputs. Distinguish the requested order from
   what actually landed. Check the [contribution terms](../CONTRIBUTING.md), origins of imports and
   [DCO audit](commands/dco.md) of all commits reachable from the head but absent from the base, including
   merges. A trailer records a claim. Verify authority separately.
2. **Review.** Read all pages of issue discussion, formal reviews, inline threads and edits. Record each
   reviewer's exact revision, scope, verdict and conditions. Track findings through replies, fixes, verification,
   dismissals and reopenings. Preserve unanswered items even on outdated lines. Distinguish the author's response,
   a self-check and a reviewer's disposition. If a link or revision is missing, ask for it. An empty list
   of objections gives no clearance.
3. **Required checks.** Read the applicable main rules and the [event's contract](commands/ci.md#the-merge-queue).
   Match each context to the app, workflow revision, event, ref, head, tested checkout, run, attempt, job,
   conclusion and completion time. Record **Integration qualification** and **Measurement storage policy**
   separately. Inspect selector, coverage and skipped steps. Trace any carried job to its original execution.
   Record a contradictory status or incomplete page as unknown. Follow a replacement candidate even when
   the PR stayed in the queue.
   Never splice attempts or count a cancellation, skipped test or superseded run as a pass. Log legitimate
   exemptions with their reasons. For example, the `hotfix` label can supply a PR qualification status without
   the underlying PR rows. Keep PR feedback, the later merge group's full hosted run on its own commit and
   nightly native work separate. Before entry the candidate is a future stage.
4. **Local checks.** Use the [area rules](../AGENTS.md#how-much-to-check) and the
   [test inventory](commands/ci.md#the-inventory) at that revision. List focused regressions, the area's full
   gate (Wavefront `wf_gates` or the linker's applicable `test-*` commands), sanitizer coverage and any additional
   requirements. For each, record command, build, flags, tools, inputs, host, log, exit status, missing cases
   and retries. Explain timeouts and exclusions. Compare actual coverage to expected coverage. Do not copy
   hosted results into local rows.
5. **Measurements.** Resolve default-path, throughput and specific review requirements under the same rules.
   Bind each 9700X comparison to the exact main and change, program hashes, build configuration, toolchain,
   machine, lock, input manifest and controls. Pin the [performance repository](https://github.com/buster14a/buster-performance)
   commit and record path. Check revisions, completeness and raw receipts against the report. Keep every failure,
   retest and open row. Separate code identity, compile time, generated-program behavior and runtime.

   - For a [compiler sweep](commands/wavefront-timing.md), match drivers, corpora and every required placement.
     Verify rounds and copy counts, bounds on shortened cells, output checks, controls and spread. Under the
     December 27 rule a first ratio above 1.01 requires 25 rounds with eight copies per build at that pad.
     Compare before rounding. The retest decides there. The slowest pad decides the corpus. Record the separate
     [optimizer guard](https://github.com/buster14a/buster/issues/5520) by workload and placement when applicable.
   - For a [linker comparison](commands/linker-comparison.md#reading-the-report), check links and required daemon
     relinks, outputs, paths, blocks, both controls and intervals. An undecided row stays open.
   - For a change to the move map, follow the [Mod 1 receipt contract](commands/receipt.md). Use the map
     path and inventory in the candidate's workflow. The last PR commit must contain one line each for
     `Measured-Base`, `Measured-Tree` and `Measured-Receipt`. Match the first parent **commit** and
     candidate **tree**. Record the measured revision separately. Check the pin on performance main, the
     directory at that pin, the report hashes, renamed-parent patch, required results and actual candidate steps.
     Code compares to the name-only parent. Placement compares to the unchanged parent and determines required
     timings. Check the [build comparisons](commands/build.md#comparing-build-times) as well. A clean build
     with wall time still open after 15 rounds can be decided by CPU time under that contract. Preserve the
     open wall result. Check authenticity and any owner exceptions separately.

## What survives a change?

Keep the old observation. Carry forward only what can still be tied to the same inputs under the applicable
contract. Document any allowed equivalence and its reviewer. When the effect is unclear, surface it for review.

| Change | Revisit |
| --- | --- |
| New commit, even with the same tree | Head-specific reviews and CI, findings, provenance and commit range. An unchanged measured tree can still match a move receipt on the same base. Recheck the trailers. |
| Source, target, base, predecessor or order | Scope, integration diff, combined tests and affected comparisons. A different first parent invalidates a move receipt outright. |
| Rule, workflow, inventory or harness | Expected rows, selectors, attempt coverage, definitions and any derived verdicts. Keep previous results under their own version. |
| Flags, tools, data, host or placement | Dependent builds, tests, controls and measurements. Resolve comparability or obtain fresh evidence. |
| New review event, exception, artifact edit or retry | Reopen the affected lines, preserve superseded evidence and revisit any decision that relied on it. |

Finish by listing outstanding questions and the last observed decision separately. If the list is empty, the card
can say only what was checked. The owner still decides, including who may attest each field in a future trial.
