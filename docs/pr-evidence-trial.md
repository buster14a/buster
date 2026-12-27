# Can a checklist shorten the handoff?

**Keep [#6530](https://github.com/buster14a/buster/issues/6530) manual.** The
[checklist](pr-evidence.md) exposed two unfinished sweeps at merge, one subsequently over the limit.
It did not establish how much work it would save. We have **zero owner-confirmed handoffs in either arm**.
There is no basis yet for a command, a ranked implementation plan or a change to the checks.

## What the owner could have seen on #6539

All times are UTC on 27 December 2026 unless stated otherwise. Use the edit history of
[#6539](https://github.com/buster14a/buster/pull/6539), including the versions that were later replaced.

| At | Evidence available then | Still open |
| --- | --- | --- |
| 10:33:01 | [Source review](https://github.com/buster14a/buster/pull/6539#issuecomment-8118162879) covers `6f836b4da`. The [binary IR finding](https://github.com/buster14a/buster/pull/6539#issuecomment-8105825213) had been [resolved by version 5](https://github.com/buster14a/buster/pull/6539#issuecomment-8117231392). | Reviewer asks for integrated O2 timing, the runtime guard and 0C identity or qualification. Also suggests a dense switch with a long branch. |
| 10:41:07 | [PR run 52095116805, attempt 1](https://github.com/buster14a/buster/actions/runs/52095116805/attempts/1) finishes both required checks. Storage finished at 10:30:22. | No final sweep proof. |
| 10:44:40 | Author reports 14 local gates, identical unoptimized driver object, Csmith results and the two Lua outliers below. Sanitized B2 had a 360 s allowance after two 120 s timeouts on the preceding revision. Optional local QEMU unavailable. | Revised YARPGen verification, sweep and immutable evidence pending. The prior head `8347a33c3` had exceeded the limit on retest, 1.0148 → 1.0113. |
| 11:18:03 | Last queue entry. The [hold notice](https://github.com/buster14a/buster/pull/6539#issuecomment-8118903674) applies **after** #6462, still to come. | Same outstanding evidence. Entry gives no owner disposition. |
| 11:24:26 | Body reports YARPGen completion and links the rebuild comparison. The suggested nested-join and dense-switch cases have matching output hashes in the [local records][local]. The [interim sweep directory](https://github.com/buster14a/buster-performance/tree/ebd55cc708701e1a27e3bcc599ae7e8ba9d25e49/docs/measurements/wavefront-static-labels-6065-2026-12-27/sweep) holds a manifest and revisions. | Sweep still running. No deciding samples in that directory. |
| 11:28:20 | [Candidate run 52100539101, attempt 1](https://github.com/buster14a/buster/actions/runs/52100539101/attempts/1) finished both checks at 11:28:12. [Merge](https://github.com/buster14a/buster/commit/1e570ee17efc568b7b071835f5d5306ec1f1231b) 12 h 25 min 3 s after opening. | The author later confirmed the retest finished after landing. |
| 11:38:42 | Body now links the [completed sweep][labels]. The earlier gate log still shows 14 passes and the four YARPGen logs total 1,097 matches and 26 known refusals per level. | **Failed** compilation timing on one of 64 cells. Preserve the runtime outliers separately. |

**Three different comparisons.** Eight signed commits and 22 changed paths from `9dbbb6926`, the measured
base. The [PR selector](https://github.com/buster14a/buster/actions/runs/52095116805/job/161082829151)
checked out `336c089c2` over `f6afd2c65`. The
[candidate selector](https://github.com/buster14a/buster/actions/runs/52100539101/job/161100201220)
checked out `1e570ee17` over `69c57d1c6`. Their trees `b18fcca71` and `d2e9b2b2c` differ from each other
and from the head tree `954002546`. The eight intervening paths were guides and linker tests. No paths
intersected the branch changes. A reviewer still needs to justify applying the measured pair to this integration.

**Reproduction.** Using only the frozen main's local report calculations on archived files, I reproduced the
[O2 report][sweep] byte for byte. On musl1336 at p2112 the first ratio was 1.0165. Withholding only
`p2112-musl1336-again.raw` produced exit 3 and named the missing retest. With that file present, eight copies
per build over 25 rounds gave **1.0104**, control 1.0012 and spread 0.81%. Exit 1. The musl mean was 0.9981.
The [reporting fix](https://github.com/buster14a/buster/pull/6549) restored revision information without
changing that verdict. I read the same samples with the versions on main before and after the fix.
Only the `evidence head` line changed. Neither the blank fields nor their repair warranted new timings.

For the [runtime guard](https://github.com/buster14a/buster/issues/5520), I recomputed the 21 ratios of medians
from the three 25-pair [sample files][runtime]. Lua arithmetic read **1.0240 and 1.0239** at two placements
against 1.02, despite a 1.0094 geometric mean. I also checked the eight fresh copies per arm. The two high
readings remained above 1.02. At 64 further placements with 25 pairs each, 20 exceeded 1.02.
These runs used the programs from `8347a33c3`. The [rebuild log][rebuild] shows
100 of 109 object and executable pairs with identical hashes. The author attributes the remaining differences
to a build time string. Keep both the applicability of that evidence and the outliers visible for adjudication.

## #6543 before the receipt

[Mod 2](https://github.com/buster14a/buster/pull/6543) changes the move map. The
[hold](https://github.com/buster14a/buster/issues/6269#issuecomment-8119934643) fixed main after #6462.
At **12:41:14** I could distinguish four facts on this pair.

| Question | Record at that cutoff |
| --- | --- |
| Which code? | Base `26024aa7ff434c8013c06b9e750b89f694c0c2c9`, tree `88f62c4c5838f55b4fb26499b9b5d36a74a40844`. Head `5f985d08083e72b7322bdecd39d2d2b11064f6c3`, tree `d69f1f326069a2f46a5d1c5c37f1faef5c22cdde`. Three signed commits. |
| Which review? | [12:11:43 source clearance](https://github.com/buster14a/buster/pull/6543#issuecomment-8120001954) names that head and explicitly leaves final proof open. The earlier preservation, sample rewrite and cross-layout findings had [received fixes](https://github.com/buster14a/buster/pull/6543#issuecomment-8115060739). |
| Which CI? | [PR run 52106365384, attempt 1](https://github.com/buster14a/buster/actions/runs/52106365384/attempts/1). [Storage job 161118968747](https://github.com/buster14a/buster/actions/runs/52106365384/job/161118968747) checked out `5b6123f5b` with that same tree and passed at 12:10:26. Qualification job 161123007487 passed at 12:20:50. No queue candidate yet. |
| Which hardware evidence? | [Author report](https://github.com/buster14a/buster/pull/6543#issuecomment-8119968517) of five programs, 16 object sets, 30 links and 38 C++ outputs. Two compiler hot functions moved. The eight-corpus sweep and build comparisons were pending. All three measured trailers were missing. |

After the first source clearance, the move was regenerated on three new bases. From each force-push to
the corresponding [second](https://github.com/buster14a/buster/pull/6543#issuecomment-8116097856),
[third](https://github.com/buster14a/buster/pull/6543#issuecomment-8116849026) and fourth clearance took
110, 113 and 123 seconds. I compared Git blobs. The tool, map, guide, receipt checker, same-code checker
and module checker were unchanged across all four clearances. The module table changed once. These are
publication gaps. Fresh integration review was still warranted, and no active reviewer time can be inferred.

## Other attempts to falsify the checklist

| Test | Result of reading the pinned records |
| --- | --- |
| Pending, then favorable | [#6521](https://github.com/buster14a/buster/pull/6521#issuecomment-8100548642) had an earlier pair at source review. It entered two seconds after the final checks and [merged during the sweep](https://github.com/buster14a/buster/pull/6521#issuecomment-8101804827). Only later could I verify the landing's first parent and same head tree against [64 optimizing and 16 control cells][columns], worst 1.0043 and 1.0055. Retain the p3232 substitution for p3168 after a placement collision. |
| Retarget a stack | [#6387](https://github.com/buster14a/buster/pull/6387#issuecomment-8052754150) still needed combined qualification. On December 25 the 02:45:59 edit reported both sweeps on `9f10350c5` → `04e5c57ae`. Entry was 06:20:15. Only at 06:28:21 did the body explicitly put #6415 first. [Landing](https://github.com/buster14a/buster/commit/bf4e2bed896afa91399ec30e69593404a7ffff8e) at 06:30:53 preceded #6415, with eight paths shared with intervening changes. The 09:18:12 edit and [landed-pair replay][stack] over `e91559581` give 1.0056 and 1.0088 worst. Neither edit travels back in time. |
| Favorable review, then silence | [#6102](https://github.com/buster14a/buster/pull/6102#issuecomment-7972769787) resolved the capacity finding. The author reports the then-current 12 gates. [Five placements on SQLite and shell][case] give 1.0047 and 1.0028 worst for `df17369f6` → `eb3241a1f`. Integration used `c8dac4c9d` with three overlapping paths. No evidence that the 7 h 40 min 58 s from green to entry was idle. |
| Wrong attempt or run | [#6122, attempt 1](https://github.com/buster14a/buster/actions/runs/51324296414/attempts/1) failed qualification. [Attempt 2](https://github.com/buster14a/buster/actions/runs/51324296414/attempts/2) passed with storage carried from the first. On #6518, [cancelled](https://github.com/buster14a/buster/actions/runs/51987590227) and [successful](https://github.com/buster14a/buster/actions/runs/51987629089) runs shared a head. Keep the failed job and the later success distinct. |
| Reopen a finding or add a commit | Reopening the binary-format finding on the #6539 card returns it to review. Replacing `8347a33c3` with `6f836b4da` invalidates the earlier head's clearance and checks. The new review alone leaves measurements open. |
| Change a workflow | [#6524's successful candidate](https://github.com/buster14a/buster/actions/runs/51994306166/attempts/1) has no v3-5 job. [#6526](https://github.com/buster14a/buster/pull/6526) adds three AVX2 fuzz steps. Only the [new job](https://github.com/buster14a/buster/actions/runs/52001628852/job/160783377738) shows the build, campaign and replay on that configuration. |
| Missing sign-off | The range audit of [#5906](https://github.com/buster14a/buster/pull/5906) found 17 of 18 signed. [Nested merge](https://github.com/buster14a/buster/commit/685680096acc3401a60478ac209399463898074a) needs provenance review. This says nothing by itself about authorization. |
| Scope and exceptions | [#6532](https://github.com/buster14a/buster/pull/6532#issuecomment-8110585077) has a blocked verdict and a later author explanation of three O2 corpora and the #6541 deferral. [#6536](https://github.com/buster14a/buster/pull/6536#issuecomment-8112426981) reports a private runtime exception for that PR alone. Neither supplies a general waiver. |

**Rounding also matters.** Across 14 archived sweeps for #6387, #6521 and #6539, 11 of 632 first readings
needed a retest. Six came back within the limit and five remained over. On #6387 the first musl reading at
p2640 in `6ebc867aff99162a` prints as 1.0100. The raw samples give 1.010004828, above the limit.
The eight-copy retest gave 1.005776922. Use the actual verdict and full precision for the decision.

## Time and repeated work

The unit is one landed main PR. First reproduce the issue's week by GitHub merge time, December 19 through 25 UTC
inclusive. Then take the 33 consecutive first-parent landings after [the issue's reference][reference] through
[the frozen base][frozen]. These are two historical samples, **neither an intervention nor a control group**.

| Elapsed time in minutes, median / p90 | 407 in the week | 33 later |
| --- | ---: | ---: |
| Open to merge | 42.7 / 323.1 | 75.4 / 3,416.3 |
| Last PR run creation to both checks complete | 4.8 / 7.0 | 9.8 / 10.9 |
| Both checks complete to last queue entry | 3.1 / 99.5 | 3.0 / 339.4 |
| Last entry to merge | 5.7 / 7.9 | 10.0 / 10.8 |

Use the nearest rank, rounding the rank up. Phase percentiles need not add. Match the last PR run by branch,
head and time, and the merge-group run separately by the landed Git commit and queue ref. Use the two successful
job completion times of the matching attempt, taking the later. Check event, workflow `386441181` and app
`15368` against the [contract][contract]. Use actual queue-add events, including retries. On #6057 and #6026
the API's merge field pointed at the next first-parent commit. Git parents and the
candidate runs for [#6057](https://github.com/buster14a/buster/actions/runs/51156271482)
and [#6026](https://github.com/buster14a/buster/actions/runs/51121677257) identify the relevant commits.
Only #6057 has a matching merge event in the timeline. #6026 has a close event pointing at #6025.

For the 33 later PRs I also read the storage job's checkout in each log and reproduced its tree from
the recorded parents. **19 of 33** PR checkouts differed from the eventual candidate tree. In six cases
(#6512, #6488, #6485, #6518, #6532 and #6539) the head, checkout and candidate were three distinct trees.
This identifies what needs comparison. It does not show that an intervening change affected a result.

I checked the 66 complete job lists for those PRs and candidates. The candidate coverage step was skipped
on all 33 PR runs and succeeded on all 33 candidates. The separate step inventory check existed on the last
13 candidates, from #6464 onward. Replaying those 13 lists against their inventory showed 138 of 175 entries
through steps, three in the job doing the checking and 34 outside the queue. In a copy of #6539's list I
changed only the inventory test to skipped. The successful job then showed one fewer entry. The reader
reported the gap but exited successfully because #6539 left the move map alone. Read the finding and its
scope even when the process exits successfully.

The interval from both checks to entry adds to **243.49 and 80.00 PR-hours**. Concurrent waits add, too.
Owner availability is unknown. As a sensitivity check only, splitting at weekdays 08:00–18:00 UTC gives
85.92 hours inside and 157.58 outside for the week. All 80.00 later hours fall outside.

Four later PRs account for **67.92 hours (84.9%)**. In [#6462, #6411 and #6412][linker] the descriptions
changed from timing outstanding to 35 rows reported within the limit. I replayed all 105 rows from the
archived samples. I reconstructed the two local merge trees for #6411 and #6462 from their named inputs.
Both matched the archived tree IDs. The actual landing trees still differ from the measured changes on
50, 5 and 129 paths respectively. The author reports identical linkers. On #6532 the edit
reports a scope decision. Those edits preceded entry by **19, 14, 14 and 2 seconds**, respectively.
That dates publication only.

Suppose we could remove every second from the last visible update to entry, holding everything else fixed.
Start at the later of green and any subsequent pre-entry body edit, issue comment creation or formal review
submission. This erases even legitimate waits and misses work before publication. Recomputing p90 for green
to entry gives 5,970 → 1,544 seconds in the week but 20,364 → 20,362 later. Open-to-merge p90 changes from
19,387 → 13,309 and 204,978 → 204,964. The two samples give very different answers to the same assumption.

| Observed exposure | Week | Later |
| --- | ---: | ---: |
| PRs with more than one head in a PR workflow | 331 | 22 |
| Additional distinct heads beyond one per PR | 705 | 96 |
| Earlier successful runs on other heads, finished before final run creation | 514 | 72 |
| Cancelled PR runs | 153 | 22 |
| Extra entries beyond one per PR | 51 | 2 |
| Common ancestor differed from landing parent / also had paths in common | 312 / 235 | 24 / 9 |

Count runs on the PR branch during its lifetime. Count paths without rename detection. These are indicators of
possible rechecking. A correction can save work, and two changes to the same file can be independent.

**Could the earlier successes cover the final change?** None of the 586 earlier successful runs in the table
had the final head's Git tree. In 20 comparisons across 17 PRs the two heads had the same common ancestor
with the landing parent and differed only in Markdown under `docs/`. Seven of those PRs changed C sources or
headers. Of the seven, #5911, #6021, #6108 and #6518 used those edits to record measurements. Their final
PR checks took 563, 289, 278 and 627 seconds, **29 min 17 s combined**. This locates a place to check for
repeated evidence gathering. It establishes neither that the numbers were available earlier nor that any CI
could be skipped. Definitions in a guide can themselves change what is required.

The queue tells a different story. Three later runs repeated a tree and both parents during the week
(#5543, #5653, #6291), none in the later sample. In every case the preceding run was cancelled. A repeated
entry and a repeated test of the same inputs are different counts.

On #6539, summing `wall_ns` on sample lines gives 709.50, 795.40 and 706.45 seconds across three sweeps.
The first two cost 25.08 sample-minutes and the second exposed a regression that changed the code. On #6387
the final branch pair and landed pair cost 643.42 and 674.01 sample-seconds on different bases. These sums
exclude builds, warmup and waiting. **No repeat was demonstrated to be safely avoidable.** Active labor, repeat
status queries, extra pushes attributable to missing information and time saved remain unmeasured.

**How cheaply would a card have to work?** The [earlier study](https://github.com/buster14a/buster/issues/6269#issuecomment-8116738331)
modeled 8.99 PR-hours of possible delay across 16 quiet cases. Take that as an assumption. If 25%, 50% or
75% were removable and the card added serial delay on all 407 PRs, the break-even cost per PR would be
**20, 40 or 60 seconds** (8.99 hours × fraction ÷ 407). A minute per PR would itself add 6.78 PR-hours.
These calculations concern elapsed time alone. They put a price on a blanket rollout even under favorable
assumptions about what could be saved.

## What would justify another step?

The owner would first choose who may attest each field. For comparable handoffs, assign usual practice or
the paper card before seeing the outcome. Keep stacks together and record scope, availability and hold periods.
For each exact revision collect separate UTC times for the last applicable obligation actually satisfied,
the owner's decision, each entry and merge. If evidence expires, preserve the old interval and record the
new one and its cause. Keep missing times unknown and report incomplete cases, drops and reversals by arm.

With at least 30 owner-confirmed handoffs **per arm**, compare median and p90 from last obligation to entry,
split at the decision. Report off-hours separately using actual availability, alongside total time to merge.
Count repeat questions on unchanged evidence, extra pushes, invalidations, repeated work, time filling the
card and missed obligations. Require at least 20% lower handoff p90 without extra rework or missed obligations.
Stop at any false all-clear. Historical replays cannot meet this test.

[Build planning](https://github.com/buster14a/buster/issues/6507) and the
[Mod work](https://github.com/buster14a/buster/issues/6269) own their inventories and implementation.
No benefit here is attributed to changing builds, review diffs (#6511) or conflict detection (#6513).

[labels]: https://github.com/buster14a/buster-performance/tree/3a07e72b4c8a80213785be275137ed0f28431968/docs/measurements/wavefront-static-labels-6065-2026-12-27
[local]: https://github.com/buster14a/buster-performance/tree/ebd55cc708701e1a27e3bcc599ae7e8ba9d25e49/docs/measurements/wavefront-static-labels-6065-2026-12-27/checks
[sweep]: https://github.com/buster14a/buster-performance/blob/3a07e72b4c8a80213785be275137ed0f28431968/docs/measurements/wavefront-static-labels-6065-2026-12-27/sweep/report.md
[runtime]: https://github.com/buster14a/buster-performance/tree/3a07e72b4c8a80213785be275137ed0f28431968/docs/measurements/wavefront-static-labels-6065-2026-12-27/runtime/data
[rebuild]: https://github.com/buster14a/buster-performance/blob/3a07e72b4c8a80213785be275137ed0f28431968/docs/measurements/wavefront-static-labels-6065-2026-12-27/runtime/final-comparison
[columns]: https://github.com/buster14a/buster-performance/tree/a35344c9fce55ea482b276db222bf366d8700f44/docs/measurements/wavefront-b2-columns-6521-merge-2026-12-26
[stack]: https://github.com/buster14a/buster-performance/tree/9c1daae8f1cfee09aa7a1333f5c8ba0e823060f1/docs/measurements/wavefront-fixes-6387-2026-12-25
[case]: https://github.com/buster14a/buster-performance/blob/7fd6bc3002dacbd407ef73b7b0c99fdc59a08b06/docs/measurements/wavefront-6079-case-conditional-2026-12-22/README.md
[linker]: https://github.com/buster14a/buster-performance/tree/564d0fa5df183349ce5dafee7962e0eb1111f76e/docs/measurements/linker-mold-fixes-6363-2026-12-27
[reference]: https://github.com/buster14a/buster/tree/8671b803caeeabb82d07de577e7214394ef0c2b3
[frozen]: https://github.com/buster14a/buster/commit/26024aa7ff434c8013c06b9e750b89f694c0c2c9
[contract]: https://github.com/buster14a/buster/blob/26024aa7ff434c8013c06b9e750b89f694c0c2c9/docs/commands/ci.md
