# Can w1 build fewer AVX2 programs?

[Issue #6507](https://github.com/buster14a/buster/issues/6507) covers one part of the
[27 December handoff](https://github.com/buster14a/buster/issues/6269#issuecomment-8116738331).
Test whether v3-2 can own the proof for 12 compiles that w1 repeats. Keep the other 12 in w1.
A ten-second delay in proving that v3-2 finished could erase enough of the gain to miss the target.
[The hosted gates](ci.md#wavefront-gates-on-hosted-runners) still run in full. The proof needed to omit work on separate hosts does not yet exist.

## What repeats

On [the checkout before the move](https://github.com/buster14a/buster/tree/26024aa7ff434c8013c06b9e750b89f694c0c2c9)
all 12 programs that `v3-2` builds matched programs in w1's second build. The
[commands and measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-w1-v3-6507-2026-12-27/pre)
include the differences. Both select `-march=x86-64-v3 -maes`. The parent environments differ.
The ordered arguments, apart from the directory in `-o`, the dependency lists in compiler order,
the preprocessed bytes and the complete output bytes agreed on the local replay. Hosted logs give
build flags and CPU times. They cannot establish this equality across runners.

[One candidate](https://github.com/buster14a/buster/actions/runs/52104975886/attempts/1) spent 119.29 wall
seconds and 423.95 compile CPU seconds in w1's second build. The matching 12 account for 269.16 of
those CPU seconds. The 121-second step includes the comparison. The Wavefront verdict finished
98 seconds after its last competing row. No saving has been measured on hosted jobs.

`wf_build_wanted` in [the gates](../src/tests/compiler/gates.c) selects 27 possible slots. Alone, with
`--linker clang`, build takes 24. It omits the linker and the MSan and TSan drivers. The table counts a
static driver as one compile. Its link and checks are additional work. Slot numbers here are zero-based.

| Part of the 24 | Also built on a code PR | What uses it |
| --- | --- | --- |
| 1, 6, 18 | v3-1 | The C, optimizing and C++ drivers supply the local comparison |
| 0, 17, 19, 20 | v3-1 | `buster-wf`, the object checker, sanitized C++ driver and C++ checker |
| 2, 7 through 16, 22 | v3-2 | Five optimizer tests and their sanitizer builds, plus two sanitizer drivers. v3-1 also builds 15 for SQLite |
| 21, 23 through 26 | Neither PR shard | `wf_equiv`, ordinary and UBSan number tests, C and optimizer objects with `-mlong-double-64 -O0` |

The eight plus twelve of the PR shards cover **19** distinct slots. The other five are unique in this
comparison on PRs. Candidates also run `v3-3` (1, 4, 6, 21), `v3-4` (1, 5, 6, 17, 23 through 26) and
`v3-5` (a separate fuzzer). A candidate-only row cannot cover a PR. The vector build has different
flags and its own linker. Even a coincidentally identical checker there gets no credit across tiers.

## What to test

Change only the request w1 makes for the AVX2 side of its comparison. Keep standalone
`--only build`, every test invocation and the other items unchanged. There is no new shard.
In a future experiment, form the ordinary secondary set and the `v3-2` set from the same
build descriptions on the **current** checkout. Use the slot numbers above as assertions
against drift, never as the sole selector.

1. Expect the 24 and the 12 above, on an eligible code PR or full candidate that already requires
   both items. Each of the 12 must have exactly one responsible item, `v3-2`, in **this attempt**.
   It builds all of them and runs `opt` and `san` to completion. Only then can it report success.
   `wf_opt_corpus_test` also stays on `v3-1` for SQLite. Ownership of the proof does not move an
   executable between runners.
2. At the start of the comparison, use the full build unless a trusted, complete `v3-2` result
   is already available and the local plan matches it. Do not wait, add a dependency or assume
   that a job will finish. In particular, keep the full build on other events, first use of an
   unverified toolchain, unknown flags, unmodelled inputs or a changed inventory. Record the
   reason and charge the full run to its assigned trial arm.
3. On a match, w1 builds **12** slots on v3. It keeps 0, 1, 6, 17–21 and 23–26, waits for all of
   them and checks every status, including compiles that have no later user on w1. This keeps
   the five programs without a PR owner on candidates too and avoids depending on v3-1's timing.
   Leave the existing vector side alone. No cache, transfer of binaries, host change or path
   exemption is involved.
4. **Preserve the checks attached to the build.** `want[13]` currently triggers
   `wf_b2_checker_alone`. Moving the B2 test compile must still run all three isolation checks
   (verify, interpreter and structure of arrays), including their dependency checks, on w1
   as well as v3-2. Keep the host flag probes, static links, glibc allowlist, baseline start,
   instruction audit and required Haswell/Nehalem QEMU runs. Keep B1's 24,576-byte limit and
   ban on `vzeroupper`. The host-tier acceptance and refusal cases stay distinct.
5. On the same qualified AVX-512 CPU keep both sets of C, optimizing and C++ drivers, the
   vector-layer test including guard pages and AES, and the full comparison with its pinned
   corpora. Require byte-for-byte objects, exit codes, stdout and stderr. At this pin the matrix
   has 56 `-O0` and 29 `-O2` objects, 16 diagnostics, 20 token and seven declaration comparisons
   and three named tier refusals. Keep the discovery and group checks so a new fixture cannot
   disappear behind a count.

In a disposable copy of the gates, the retained 12 outputs, three static links and five probe
files all matched the full build byte for byte. Both comparisons passed the same 131 cases.
This changes the number of entries in the build tables from 65 to 53 on a PR or 89 to 77
on a candidate. Every test invocation stays. The two vector-layer tests, other compiles
outside these tables and all the checks of the static links still have to run.

### What would prove a match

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
SHA even if it tests the same tree. Bind the producer and manifest to that identity and validate contents,
counts and terminal success. A name, a green aggregate or an artifact supplied by the code under
test cannot authenticate itself. The prototype exercises comparisons on local data. The trusted
hosted producer and reader do not exist yet.

Use the attempt-specific jobs endpoint, verify all pages and IDs and require each expected proof
exactly once. Require the current successful assignment and matching `w1` evidence, including the
ISA and compare steps. Keep the current draw, collectors and verdict. Reject a missing, duplicate,
skipped, cancelled, failed, incomplete, untrusted or stale required result, even if its parent is
green. A fallback can resolve uncertainty about duplication. It cannot repair a missing required
row, a bad result or an omission already made. A partial rerun that carries an older owner cannot
qualify the partition. Require a fresh complete attempt, without automatically starting one.
This describes the experimental decision. It leaves today's qualification rules in place.

## Keep the evidence chain intact

| Scope | Drawn Wavefront items | Other hosts | Additional protections |
| --- | --- | --- | --- |
| Code PR | w1 and w2 | v3-1 and v3-2 | Plain vector tests, analyzer, policy, selected glue and performance readers |
| Candidate | w1, w2, m1 and t1 | v3-1 to v3-5 | Plain, address, thread and memory vector tests, analyzer, policy, glue, readers, both fuzz items and applicable auxiliary jobs |

- w1 and v3-1 keep `build,self,tile,ctest,sqlite,lua,musl,rad,skip,objcheck,cxx,calls`. w2 and
  v3-2 keep `build,opt,san`. Both vector-layer checks stay, including the AVX-512 requirement on w1.
  Across the 20 gate names keep all 63 inventory IDs and 64 bindings. `compiler/constant-values`
  needs both `--const` and `--const-random`. A build row covers the slots and checks it actually ran.
  The 73 relevant inventory IDs have 89 bindings in all, including 24 workflow steps and the
  vector probe fixture. Keep each binding even when two of them can show the same ID.
- m1 and v3-3 keep `msan,equiv`. t1 and v3-4 keep `tsan,csmith,number,gen`, including the other
  long-double links and object checks. Use clean directories for implicit builds. Keep each detector
  proof and the fatal report audit, including child processes. `fl1`, `fw1` and the separate
  `v3-5` campaign keep their own starts, corpora, settings, counts, planted crashes, exact replay
  and evidence retention. The extra inventory bindings live outside the gate list.
- [The draw](../src/buster/tools/ci/vector-draw.c) checks one qualified holder and passing evidence for each
  item. It can accept an earlier assignment on a failed-jobs rerun.
  [Qualification](../src/buster/tools/ci/qualification.c) requires the test, Wavefront and hosts aggregates to agree and
  a code run to succeed. It sees
  no individual PR host jobs. [Candidate coverage](../src/buster/tools/ci/nightly.c) requires each named
  host job once and successful. [The job reader](../src/buster/tools/ci/nightly-worker.c) validates pages and
  job IDs, then projects `filter=latest` results to run, status, conclusion and name. The
  [inventory receipt](../src/buster/tools/ci/receipt.c) enforces step coverage for a restructuring map change.
- Keep **Integration qualification** and **Measurement storage policy** on the exact revision.
  The extra proof belongs before qualification succeeds. Count a completion only after both required
  checks pass. Preserve review, provenance, same-code, placement and nightly/native coverage rules.

The [offline controls](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-w1-v3-6507-2026-12-27/pre)
show why a green job or a matching count is insufficient.

- Empty inputs failed v3-2. An error in `wf_equiv`, a forbidden B2 include and a missing driver
  each stopped the affected gate. One changed byte in an object or diagnostic failed both comparisons.
- Removing one discovered C++ fixture let the comparison pass 130 cases. Renaming it restored the
  count to 131. The independent case list caught both. Compare labels, inputs, outputs and verdicts.
- On saved job pages the current worker rejected a missing, failed, skipped or cancelled v3-2.
  Changing or removing its attempt and simulating a carried owner produced identical passing facts.
  Even in enforcing mode, the receipt accepted a skipped v3-2 gate when another shard showed
  `hosts/v3-gates`. Neither observation establishes that a real job was stale or incomplete.
- The stricter offline reader rejected these job and checkout mutations in PR and candidate
  exports. Test those refusals through the trusted producer and qualification path before a trial.

## Will the result arrive in time?

In the handoff's later [sample](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-w1-v3-6507-2026-12-27), v3-2
finished before w1 started the comparison on 50 of 62 successful PR runs and 19 of 25 candidates.
Only 12 candidates ran all five host jobs. Eight of those owners finished early. Job completion
is the earliest we could use a final result. Proof delivery can put it out of reach.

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
At that cutoff even a zero-length comparison would give only 28 seconds. These are sensitivity
estimates on successes with changing inventories and no added costs. Measure when the proof
actually becomes usable, its cost on each host and the frequency of full fallback.

## Trial after Mod 2

The [Mod sequence](structure.md#the-steps) stays with its owner. Coordinate before implementation.
Mod 5 moves build responsibility out of `wf_gates`. Mod 7 replaces the entry point. Carry the
inventory and negative controls into that work or stop if the contract changes. Do not mix
revisions of the build system in a comparison.

1. Re-establish the full baseline on the moved checkout. Exercise missing inputs, failed unique
   compiles, changed flags, missing rows, stale and mixed attempts, skipped steps under green jobs,
   missing comparison cases and one-byte object and diagnostic changes. Each must produce its
   intended rejection. First run both inventories in isolation, using identical full builds to
   detect measurement drift. Only then rehearse the subset with the same inputs. Prove coverage
   and measured savings off the required path before asking to change any production behavior.
2. With the owner's agreement, pre-register A (full) and B (only the w1 change). Use **at least
   20 matched pairs of distinct code PRs and 20 matched pairs of distinct candidates**. That is
   at least 20 PRs and 20 candidates in each arm, 80 observations in total. Keep PRs and candidates
   separate. Use the first eligible revision per PR and one exact merge-group SHA per candidate.
   A rerun is cost, never another observation. Keep related revisions in the same statistical cluster.
3. Match within a short time block by event, selected rows, auxiliary and reader set, change area
   and size, toolchain, image and available capacity. Randomize A/B order within blocks before
   seeing results. Use the existing stream of work. Never resubmit or queue a change to fill a cell.
   Log actual CPU models, concurrent load, redraws and runner pickup. Keep
   fallbacks, cancellations, failures and retries in the assigned arm. Report unmatched and
   unresolved observations with reasons. Collect more pairs if needed, without deleting failures.
4. Clock from the original workflow creation to the later successful completion of the two exact
   contexts. Include startup, waits, redraws, retries and verification overhead. Report each cohort's
   p50 and p95 (sorted ranks `ceil(p × n)`), maxima and paired differences. Use the difference
   between arm medians for the 30-second test. Resample whole matched blocks for uncertainty.
   At a predeclared cutoff report time to failure, unqualified counts and censored times. Report
   success-only percentiles separately. If fewer than 95% qualify, the all-entry p95 is unresolved.
   Never substitute a replay duration for live qualification.
5. For each arm report attempted, allocated and successful rows, unique inventory and comparison
   counts, failures by cause, and how often the owner was ready. Sum user plus system compile
   CPU seconds across both tiers and all attempts. Separately measure total CPU including proof
   generation where available. Mark unavailable CPU as unknown. Sum allocated job seconds across
   all attempts (`filter=all`) once per job ID, including losing draws, failures and cancellations.
   Divide by 60. Exclude unallocated and skipped jobs. Report CPU seconds and runner minutes per
   enrolled and per qualified change, including p50 and p95. Track review, provenance and native credit separately
   at 24 hours, 48 hours and seven days. A green run alone cannot establish that a landing is covered.
6. Require identical coverage and verdicts, a reduction of at least **30 seconds** in median time to
   both checks in **each** cohort, and no worse p95, failure rate, CPU demand or runner minutes.
   Treat missing data or inconclusive tails as no decision to expand. Stop on coverage drift,
   stale proof, an unauthorized queue action or starvation. Restore the full build on a failed
   trade and require fresh complete evidence for affected attempts.

This trial never waives the [native sweep](commands/wavefront-timing.md) where applicable. Keep
exclusive 9700X turns, all scoped drivers and corpora, controls, eight placements, verified bounded
first passes and required 25-round eight-copy repeats. The worst controlling placement decides at
1.01. No pooled mean or inherited exception can override it.
