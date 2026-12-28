# Can w1 build fewer AVX2 programs?

**Keep the full hosted comparison.** On [Mod 2 main](https://github.com/buster14a/buster/tree/afae25a2cfdcaa8aee6354ef988c7c01085ee021),
12 of w1's 24 secondary compiles matched v3-2 locally. Separate hosted jobs do not yet
supply enough evidence to omit any of them. [Issue #6507](https://github.com/buster14a/buster/issues/6507)
and the [27 December handoff](https://github.com/buster14a/buster/issues/6269#issuecomment-8116738331)
set the coverage and timing targets.

The measurements and slot owners below describe Mod 2. In the
[current split](ci.md#wavefront-gates-on-hosted-runners) there are three items for each version. `self` and
`calls` run on w3 and v3-6, `san` runs alone on w2 and v3-2, and the optimizer's and C++ builds (slots 7 to 16 and
18 to 20) are on w1 and v3-1. So the owners named below have changed too. The comparison still builds all 24 slots.
Since December 28, 2026 [pull requests run neither the comparison nor the AVX2 jobs](ci.md#queue-only-checks),
so what follows about pull requests is history and the plan is about candidates.
Before using this plan, check which builds still match and when their results become available.

## What repeats

Compare [w1's second build](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/second.argv.tsv)
with [v3-2](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/v3-2.argv.tsv).
[This index](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/matches.tsv)
gives the line in each command trace for every w1 slot in the secondary build.
Both target `-march=x86-64-v3 -maes`. The parent environments differ. On the
[local replay](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post), the 12 commands differed only in the directory in `-o`.
All 3,798 dependency entries agreed in order and content, as did the preprocessed bytes
and complete executables. Repeating the [pre-move comparison](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/pre)
mattered. Ten commands lost an include directory. Of 94 repository inputs, 93 moved and
84 changed bytes. **All 12 binaries changed across the move.**

A [subsequent change to lowering](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/changed/README.md)
left all 24 secondary compile commands unchanged. Three source files changed. The 13
compiles reading those files produced different bytes, including six of the 12 shared with
v3-2. All three linked drivers changed too. All 12 pairs agreed within the new checkout.
The inventory check refused both pairings across checkouts. A command match alone
would have missed this.

[The candidate](https://github.com/buster14a/buster/actions/runs/52129751548/attempts/1) spent
158.04 wall seconds and 556.40 compile CPU seconds in w1's second build. The matching 12
account for 357.71 of those CPU seconds. The comparison step took 160 seconds. The whole
workflow used 92.55 runner minutes and reached both required checks in 699 seconds.
No hosted saving has been measured.

`wf_build_wanted` in [the gates](../src/tests/compiler/gates.c) selects from 27 slots. Build alone
with `--linker clang` takes 24. It omits the linker and the MSan and TSan drivers. Each static
driver counts once. Its link and checks are additional work. These are zero-based slots with
[compile CPU seconds](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/cpu.tsv) from the candidate's second build.

| Slots | Also built on a code PR | CPU (s) | What uses them |
| --- | --- | ---: | --- |
| 1, 6, 18 | v3-1 | 92.71 | C, optimizing and C++ drivers for the local comparison |
| 0, 17, 19, 20 | v3-1 | 68.42 | `buster-wf`, the object checker, sanitized C++ driver and C++ checker |
| 7 through 16 | v3-2 | 279.35 | Optimizer, encoder, B1, B2 and corpus tests, plain and sanitized. v3-1 also builds 15 for SQLite |
| 2, 22 | v3-2 | 78.36 | `buster-wf-san` and `buster-opt-san` for `san` |
| 21, 23 through 26 | Neither PR shard | 37.56 | `wf_equiv`, ordinary and UBSan number tests, C and optimizer objects with `-mlong-double-64 -O0` |

The two PR shards cover **19** distinct slots because both build slot 15. The other five have
no other AVX2 owner on a PR. Candidates also run `v3-3` (1, 4, 6, 21), `v3-4` (1, 5, 6, 17, 23 through 26) and
`v3-5` (a separate fuzzer). A candidate-only row cannot cover a PR. The vector build has different
flags and its own linker. Even the optimization levels can differ. The sanitizer builds of
the encoder and B2 tests use `-O0` on w2 and `-O1` on v3-2. The [sanitized corpus test](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/tier-overlap.tsv)
produced the same executable with different preprocessed input. The C++ checker and both
number tests matched even on the literal arguments. Keep all four on their respective tiers.

## What to test

Change only the request w1 makes for the AVX2 side of its comparison. Keep standalone
`--only build`, every test invocation and the other items unchanged. There is no new shard.
In a future experiment, form the ordinary secondary set and the `v3-2` set from the same
build descriptions on the **current** checkout. Use the slot numbers above as assertions
against drift, never as the sole selector.

1. Expect the 24 and the 12 above on a code PR or full candidate that already requires both
   items. A PR using the `hotfix` bypass is ineligible. For each of the 12 compiles, require
   exactly one responsible item, `v3-2`, in **this attempt**.
   It builds all of them and runs `opt` and `san` to completion. Only then can it report success.
   `wf_opt_corpus_test` also stays on `v3-1` for SQLite. The two sanitizer drivers stay on
   v3-2 for `san` and on w2 in their vector versions. `wf_host_diff` uses neither sanitizer build.
2. At the start of the comparison, use the full build unless a trusted, complete `v3-2` result
   is already available and the local plan matches it. Do not wait, add a dependency or assume
   that a job will finish. In particular, keep the full build on other events, first use of an
   unverified toolchain, unknown flags, unmodelled inputs or a changed inventory. Record the
   decision, its time, the inventory and the owner job if used. Verify the same choice at
   completion, including the full set on a fallback. Charge it to its assigned trial arm.
3. On a match, w1 builds **12** slots on v3. It keeps 0, 1, 6, 17–21 and 23–26, waits for all of
   them and checks every status. Keep the five outputs with no other PR owner on candidates too.
   Keeping the v3-1 overlaps avoids depending on that job's timing.
   Leave the existing vector side alone. No cache, transfer of binaries, host change or path
   exemption is involved.
4. **Preserve the checks attached to the build.** `want[13]` currently triggers
   `wf_b2_checker_alone`. Moving the B2 test compile must still run all three isolation checks
   (verify, interpreter and structure of arrays), including their dependency checks, on w1
   as well as v3-2. Keep the host flag probes, static links, [glibc allowlist](../src/buster/app/cc_glibc.allow),
   baseline start, instruction audit and required Haswell/Nehalem QEMU runs. Keep B1's 24,576-byte limit and
   ban on `vzeroupper`. The host-tier acceptance and refusal cases stay distinct.
5. On the same qualified AVX-512 CPU keep both sets of C, optimizing and C++ drivers, the
   vector-layer test including guard pages and AES, and the full comparison with its pinned
   corpora. Require byte-for-byte objects, exit codes, stdout and stderr. At this pin the matrix
   has 56 `-O0` and 29 `-O2` objects, 16 diagnostics, 20 token and seven declaration comparisons
   and three named tier refusals. Keep the discovery and group checks so a new fixture cannot
   disappear behind a count.

In a disposable copy of the gates, the retained 12 outputs, three static links and five probe
files all matched the full build byte for byte. Both comparisons passed the same 131 cases.
This would change the number of entries in the build tables from 65 to 53 on a PR or 89 to 77
on a candidate. Every test invocation stays. The two vector-layer tests, other compiles
outside these tables and all the checks of the static links still have to run.

### What would prove a match

Today [the two rows](../.github/workflows/9700x.yml) start from the same prerequisites.
Neither waits for the other. [The hosts workflow](../.github/workflows/hosts.yml) keeps
v3-2's reproducers on failure. A successful job supplies no trusted input manifest. Do not
take a green log line as permission to omit a build. On the moved checkout the local v3-2
build gate reported success after 5.79 seconds. Its users waited for the compiles and
completed `opt` and `san` at 457.70 seconds.

Print the old and proposed inventories before running either. For each slot compare the logical
target and its users, ordered argument vector, working directory, target CPU features, ABI and
sanitizer defines, source and all headers including generated files, include order and preprocessed
bytes. Compare the resolved tool paths, binary and resource hashes, driver flag files, toolchain
and corpus pins, system headers, runtime libraries, startup objects, linker, image and effective
compiler environment. Prove the same target with explicit flags and the effective compiler
invocation even on different CPU models. Treat native tuning, time-dependent inputs, unexplained
environment differences or a path embedded in output as a mismatch. Allow only the demonstrated
`-o` directory difference, preserving the basename. Compare the actual binaries on full paired
runs before using any rule for omission. An omitted binary has no observed second hash.

Use a trusted enumerator independent of the change to bind expected items to actual jobs and
their completed steps. The identity includes repository, workflow revision and event, tested
`github.sha` and tree, run ID and attempt, job ID, matrix item or draw assignment and holder,
target, inventory and input fingerprints. A PR binds the head and base to the tested merge SHA.
The Actions head can be the branch tip. A candidate needs fresh proof for the exact merge-group
SHA even if it tests the same tree. Bind the producer and manifest to that identity. Validate
contents, counts and terminal success. A name, a green aggregate or an artifact supplied by the code under
test cannot authenticate itself. The prototype exercises comparisons on local data. The trusted
hosted producer and reader do not exist yet.

Read `actions/runs/{run_id}/attempts/{attempt_number}/jobs`. Verify all pages, IDs and draw
assignments. At decision time check the snapshot covering w1 and v3-2. The other items may
still be running. Use the independent inventory for what will be required at the end.
At the final check require every expected result exactly once, including w1's
ISA and comparison steps. Keep the existing draw, collectors and verdict. The additional
decision for an experiment would work as follows. Record a cutoff before w1 asks for proof.
Only a result already available before that cutoff can count. Require
`owner completion ≤ proof availability < comparison start < w1 completion`, all from trusted
observations on the same clock. The lookup must show when the proof first became readable.
A job's completion time alone cannot establish that. A tie at the cutoff takes the full path.
Include the lookup and all local comparisons in the step's measured duration.

| Evidence | Decision |
| --- | --- |
| At comparison start, one authenticated and complete v3-2 matches | Build the retained 12. Bind the decision to this owner and w1 assignment. |
| At comparison start, proof is absent, late or uncertain | Build all 24 without waiting. Record the fallback. |
| At final verification, all required evidence is current and successful | Check the actual inventory against the recorded choice, including all 24 on fallback. Only a match can pass. |
| At final verification, any required result is missing, repeated, incomplete, untrusted, skipped, cancelled, failed or from another attempt | Reject even with a green parent job or all 24 compiles. |
| A late match appears after an unproved omission | Reject. The decision cannot be backdated. |

The [selector control](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/selector-controls.txt)
exercises the subtraction itself. On both pinned exports, flipping one answer at a time
from either selector prevented omission. The local rehearsal switch supplies no CI proof.

A late v3-2 success is valid on the full path. A late failure rejects both paths.
A partial rerun that carries an older owner cannot qualify the partition. Require a fresh
complete attempt without automatically starting one. Today's qualification rules stay in place.

## Keep the evidence chain intact

| Scope | Drawn Wavefront items | Other hosts | Additional protections |
| --- | --- | --- | --- |
| Code PR | w1, w2 and w3, without `calls` and the comparison | None | Plain vector tests, analyzer, policy, selected glue and performance readers |
| Candidate | w1, w2, w3, m1 and t1 | v3-1 to v3-6 | Plain, address, thread and memory vector tests, analyzer, policy, glue, readers, both fuzz items and applicable auxiliary jobs |

- Keep `build,tile,ctest,sqlite,lua,musl,rad,libraries,skip,objcheck,opt,cxx` on w1 and v3-1,
  `build,san` on w2 and v3-2, and `build,self,calls` on w3 and v3-6.
  Both vector-layer checks stay, including the AVX-512 requirement on w1.
  Across the 20 gate names keep all 63 inventory IDs and 64 bindings. `compiler/constant-values`
  needs both `--const` and `--const-random`. A build row covers the slots and checks it actually ran.
  The 73 relevant IDs have **90 bindings** at Mod 2. In addition to the 64, keep 24 workflow
  steps, the vector probe and the newly listed sanitizer detector fixture. Keep each binding
  even when two of them can show the same ID.
- m1 and v3-3 keep `msan,equiv`. t1 and v3-4 keep `tsan,csmith,number,gen`, including the other
  long-double links and object checks. Use clean directories for implicit builds. Keep each detector
  proof and the fatal report audit, including child processes. `fl1`, `fw1` and the separate
  `v3-5` campaign keep their own starts, corpora, settings, counts, planted crashes, exact replay
  and evidence retention. The extra inventory bindings live outside the gate list.
- Pin the ordered fuzz seed paths and bytes too. [Both Wavefront campaigns](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/README.md#a-seed-moved-out-of-the-search)
  started from 812 files before Mod 2 and 811 afterwards. The driver fixture still builds
  `manifest_tool.c`, now outside the seed search. Of the 811 other files, 21 changed contents.
  Keep both campaigns on the exact trial revision even when their reported run counts agree.
- [The draw](../src/buster/tools/ci/vector-draw.c) checks one qualified holder and passing evidence for each
  item. It can accept an earlier assignment on a failed-jobs rerun.
  [Qualification](../src/buster/tools/ci/qualification.c) requires the test, Wavefront and hosts
  aggregates to agree and a code run to succeed. It sees no individual PR host jobs.
  [Candidate coverage](../src/buster/tools/ci/nightly.c) requires each named
  host job once and successful. [The job reader](../src/buster/tools/ci/nightly-worker.c) validates pages and
  job IDs, then projects `filter=latest` results to run, status, conclusion and name. The
  [inventory receipt](../src/buster/tools/ci/receipt.c) enforces step coverage for a restructuring map change.
- Keep **Integration qualification** and **Measurement storage policy** on the exact revision.
  Validate the extra proof inside qualification, before it can succeed. An observer can
  then count the completion when both required checks have passed. Preserve review, provenance, same-code, placement and nightly/native coverage rules.

The [offline controls](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post)
show why a green job or a matching count is insufficient.

- Empty inputs failed v3-2. An error in `wf_equiv`, a forbidden B2 include and a missing driver
  each stopped the affected gate. One changed byte in an object or diagnostic failed both comparisons.
- On the [local vector control](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/README.md#timeouts-in-the-vector-control),
  w2's sanitized B2 execution hit its 120-second limit in six full runs. A separate invocation
  finished in 123.172 seconds. The complete [sanitizer gate alone](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/post/w2-only-san.txt)
  passed on the same binaries under the original limit. The [hosted job on that commit](https://github.com/buster14a/buster/actions/runs/52129751548/job/161194084943)
  passed. Each local timeout remains a failure.
- Removing one discovered C++ fixture let the comparison pass 130 cases. Renaming it restored the
  count to 131. The independent case list caught both. Compare labels, inputs, outputs and verdicts.
- On saved job pages the current worker rejected a missing, failed, skipped or cancelled v3-2.
  Changing or removing its attempt and simulating a carried owner produced identical passing facts.
  Even in enforcing mode, the receipt accepted a skipped v3-2 gate when another shard showed
  `hosts/v3-gates`. Neither observation establishes that a real job was stale or incomplete.
- The stricter reader rejected the job and checkout mutations in PR and candidate exports.
  The [decision fixture](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/scripts/attempt.c) binds the owner and selected slots at step
  start to the result w1 reports. It checks the deciding job, holder, attempt and start time on
  both paths. It refuses premature or late proof, changes to any slot and missing, failed
  or wrong-attempt results for each of the four PR roles and nine candidate roles.
  Exercise these refusals through the trusted producer and qualification path before a trial.

## Will the result arrive in time?

In [two runs of PR #6543](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/pr), v3-2 finished 28 and 24 seconds **after** the start
of the comparison. Both would need the full build. On the candidate it finished 120 seconds
**before**. All three tested the same tree. Each needs its own proof. Two later main candidates gave v3-2 a lead of
[65 seconds](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/after) and
[129 seconds](https://github.com/buster14a/buster-performance/tree/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/changed). In all six detailed observations,
including the pre-move candidate, v3-1 finished late.

In the handoff's later [sample](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/timing.md), v3-2
finished before w1 started the comparison on 50 of 62 successful PR runs and 19 of 25 candidates.
Only 12 candidates ran all five host jobs. Eight of those v3-2 jobs finished early. Requiring
[both owners](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/timing.md#which-host-can-supply-an-answer)
to finish in time would leave just 15 of 62 PRs and **one of 25 candidates**. Job completion
is the earliest we could use a final result. Proof delivery can put it out of reach.

Here are [observed p50 / p95 values](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/observed.tsv)
for that later window. Both groups ran the **full** build. Each row includes successes only.
Check time is from workflow creation to the later required success. Runner minutes cover
the whole workflow. CPU seconds cover only the 24 compiles in w1's second build.

| Event | Runs | Seconds to both checks | Allocated runner minutes | Compile CPU seconds |
| --- | ---: | ---: | ---: | ---: |
| PR | 62 | 580 / 682 | 33.15 / 37.35 | 439.57 / 531.69 |
| Candidate | 25 | 567 / 599 | 67.07 / 72.50 | 426.95 / 477.81 |

### How much could the median move?

Assume 65 seconds remain in the comparison step. Cap each reduction by the time from the last
other Wavefront candidate finishing to w1 finishing and from the last competing row finishing
to the Wavefront verdict. Floor at zero and give no credit on a fallback. Recompute the median
of the resulting times to both checks.

| Required lead for delivery | PR median reduction | Candidate median reduction |
| --- | ---: | ---: |
| More than 0 seconds | 38 s | 31 s |
| More than 10 seconds | 32 s | 28 s |
| More than 15 seconds | 26 s | 26 s |

[One candidate](https://github.com/buster14a/buster/actions/runs/52027311740) had exactly ten
seconds of lead. Losing that opportunity alone takes the candidate estimate below 30 seconds.
At that cutoff even a zero-length comparison would give only 28 seconds. With immediate
delivery, [the later candidates](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/timing.md#how-short-must-the-remaining-step-be)
need 12 more runs to finish in 537 seconds or less. Only 12 can do it. The largest common
residual that gets them there is 67 seconds.

The original 14 candidates had only two AVX2 jobs. With immediate delivery and 65 seconds left,
their median drops by just **eight seconds**. That group would need at most 24 seconds left.
In [the limiting run](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/timing.md#does-the-remaining-cpu-work-fit),
the retained compiles used 170.05 CPU seconds. At unchanged CPU cost they would take at
least 42.51 seconds on its four CPUs. These estimates use successes with changing inventories
and no added costs. Measure when the proof actually becomes usable, its cost on each host and
the frequency of full fallback.

## Trial after Mod 2

The [Mod sequence](structure.md#the-steps) stays with its owner. As of the [move](https://github.com/buster14a/buster/issues/6269#issuecomment-8123978820),
Mods 1 and 2 have landed and Mod 3 is next. Coordinate before implementation. Mod 4
introduces the build table.
Mod 5 moves build responsibility out of `wf_gates`. At that point regenerate the inventory
from the build table for [each required build](structure.md#which-builds-are-tested). Keep
the glibc check at whole-program scope and the normal startup for sanitizer drivers. Preserve
the C++ engine's own flags. Mod 7 replaces the entry point. Carry the negative controls into
that work. Stop and start a fresh comparison at any change to the build contract.

1. Refresh the full baseline on the exact trial checkout. Exercise missing inputs, failed unique
   compiles, changed flags, missing rows, stale and mixed attempts, skipped steps under green jobs,
   missing comparison cases and one-byte object and diagnostic changes. Each must produce its
   intended rejection. First run both inventories in isolation, using identical full builds to
   detect measurement drift. Only then rehearse the subset with the same inputs.
   Randomize the order of full and reduced runs within pairs on matched AVX-512 hosts.
   Use clean output directories. Time the entire comparison including proof checks, links
   and QEMU. Measure the cost of publishing proof on v3-2 as well. Prove coverage and net
   savings off the required path before asking to change any production behavior.
2. With the owner's agreement, pre-register A (full) and B (only the w1 change). Use **at least
   20 matched pairs of distinct code PRs and 20 matched pairs of distinct candidates**. That is
   at least 20 PRs and 20 candidates per arm, or 80 observations at minimum. Keep the cohorts
   separate. Use the first eligible revision per PR and one exact merge-group SHA per candidate.
   A rerun is cost, never another observation. Keep related revisions in the same statistical cluster.
3. Match within a 12-hour UTC block by event, expected rows, auxiliary and reader set, change
   area and size, corpus and seed hashes, toolchain and runner image specification. Randomize
   A/B order within blocks before seeing results. Assign the next match to the other arm
   without delaying either entry.
   Use the existing stream of work. Never resubmit or queue a change to fill a cell.
   Log CPU models, load, redraws and runner pickup. Keep fallbacks, cancellations, failures and
   retries in the assigned arm. Report unmatched and unresolved observations with reasons.
   Close each cohort at the end of the first block with at least 20 pairs in total.
   After 14 days close enrollment and report any shortfall as incomplete. Show results for all
   assignments as well as matched pairs.
4. Clock from the original workflow creation to the later successful completion of the two exact
   contexts. Include startup, waits, redraws, retries and verification overhead. Report each cohort's
   p50 and p95 (sorted ranks `ceil(p × n)`), maxima and paired differences. Use the difference
   between arm medians for the 30-second test. Resample whole matched blocks for uncertainty.
   Use a common 24-hour follow-up for this endpoint. Keep unqualified entries in the denominator,
   after all observed successes. Report time to failure, unqualified counts and censored times.
   Give success-only percentiles separately. If fewer than 95% qualify, the all-entry p95 is
   unresolved. At 20 entries p95 is only the second slowest. Never substitute
   replay time for live qualification.
5. For each arm report attempted, allocated and successful rows, unique inventory and comparison
   counts, failures by cause, and how often the owner was ready. Sum user plus system compile
   CPU seconds across both tiers and all attempts. Separately measure total CPU including proof
   generation where available. Mark unavailable CPU as unknown. Sum allocated job seconds across
   all attempts (`filter=all`) once per job ID, including losing draws, failures and cancellations.
   Divide by 60. Exclude unallocated and skipped jobs. Report p50 and p95 cost per entry and
   total CPU seconds and runner minutes divided by enrollment and by qualified changes. Track
   review, provenance and native credit separately at 24 hours, 48 hours and seven days.
6. Require identical coverage and verdicts, a reduction of at least **30 seconds** in median time to
   both checks in **each** cohort, and no worse p95, failure rate, CPU demand or runner minutes.
   Do not expand on missing data or inconclusive tails. Stop on coverage drift, missing or
   stale proof, an unauthorized queue action or starvation. Restore the full build if any
   criterion fails and require fresh complete evidence for affected attempts.

The [trial notes](https://github.com/buster14a/buster-performance/blob/95c6769dbde50c19c988b1d4b7f1c5cc9f3ac5c3/docs/measurements/ci-w1-v3-6507-2026-12-27/timing.md#what-to-collect-in-a-future-trial)
give the per-entry records and denominators. This trial never waives the
[native sweep](commands/wavefront-timing.md) where applicable. Keep exclusive 9700X turns,
all scoped drivers and corpora, controls, eight placements, verified bounded first passes and
required 25-round eight-copy repeats. The worst controlling placement decides at 1.01.
No pooled mean or inherited exception can override it.
