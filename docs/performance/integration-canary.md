# Disabled integration-canary evaluation (#2042)

## Decision and evidence boundary

**Informational only; the experiment remains disabled.** The
[native study](#the-native-study-december-2026) of 7 December 2026 ran the
frozen three-sentinel suite on Benchpress, one whole suite per `exclusive.sh`
acquisition, and replayed this reader on its [record][native]. In 251 trials
the suite raised no false alert, detected every 3% runtime slowdown and found
the candidate acceptable, but it did not meet its statistical targets: four
inconclusive A/A trials and five missed compile slowdowns, all in one hour when
the shared host ran out of huge pages, leave the reader's verdict inconclusive.
Nothing requests a host, enables a required check, dispatches CI or promotes a
baseline: merge admission remains the [hosted merge-queue contract](../commands/ci.md#the-merge-queue),
independent of the 9700X, and the nightly inventory, long campaigns and
per-main-state coverage remain unchanged.

The 90–180 second measurement budget bounds **one whole sentinel suite**; the
native suite measured for about 35 seconds a trial and held the lock for about
37. It is not a bound on a calibration study, which ran 251 such trials.

### Evidence before the native study (30 November 2026)

| Evidence | What it establishes | What remains unknown |
| --- | --- | --- |
| The checker plan, `checker-sqlite.json` (deleted with the C compile path in #5156) | Four relative checker offsets, two copies, one warmup, five measured rounds: 144 planned processes and four independent layout units; wall time has a 1% budget. | The syntax-only SQLite case does not cover object generation, generated-program runtime, tiny invocation latency, many-TU throughput or multicore scaling. |
| The capture wrapper, `paired-checker.sh` (deleted in #5156) | A 90-second capture timeout, with a five-second kill grace; failed capture is partial. | Measured total lease, verification/release overhead, preparation and queue impact. The timeout does not bound the surrounding job's lock hold. |
| [Archived native replay][replay] | Three invocations of a different SQLite `-c --lanes 1` plan: three offsets, three copies and three measured rounds; three independent layout units per invocation. Candidate wall effects were −0.303%, −0.419%, −0.404%; verdicts were acceptable, acceptable, inconclusive. | The 1% threshold was retrospective, the exact Clang version was unrecorded, and the same layouts/host were revisited. This does not calibrate the current four-offset syntax-only plan. |
| [Replay controls][replay] | Zero A/A regression alerts in three comparisons; two controls within the symmetric budget, one crossing it. | Rare false-alert probability and detection of deliberately introduced regressions. Synthetic slowdowns in the reader tests establish software behavior only. |
| [Dated hosted-capacity report][capacity] | A 360-slot shared limit, 330 simultaneous allocated hosted jobs in the inspected burst, and a recommendation to retain eight queue builds. | A canary's native lease cost and interference with nightly/requested work; hosted spare capacity is not reserved for preparation. |

The archive's candidate is a working-tree Git tree, not a current integration
commit. Its [lock receipts][holds] record acquisition times, not release times.
Reusing its results cannot qualify a different candidate, and subtracting
successive acquisitions does not measure each lease. Even under an illustrative
independent, identical trial assumption, 0/3 alerts gives a one-sided 95% exact
upper rate bound of 63.16%; the archive does not establish that independence.

The hosted burst had 24 candidate arrivals in an hour. If each needed a 90-second
**actual** exclusive lease, that would demand 60% of one measurement host; at
180 seconds it would demand 120%, before nightly or author-requested work.
These are `arrivals × lease / 3,600` projections, not measured canary costs.

## Offline command and inputs

Use the existing [paired reader](readers.md#paired-performance-verdicts), BMF
resource verification and [profiling methodology](../commands/profiling.md).
`src/buster/tools/dev/performance/canary.c` is included by `paired.c`; there is no second
capture service, storage system, scheduler or CI dispatch.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/dev/performance/build.c -o /tmp/buster-performance-build && /tmp/buster-performance-build
build/performance/paired --self-test
build/performance/paired canary EXPERIMENT.json CAMPAIGN.json \
    --evidence-root /path/to/frozen-performance-checkout > report.json
```

Run from the Buster checkout. `paired_plan` and `manifest` filenames are resolved
from the process's working directory; they are not relative to the containing
JSON file. `--evidence-root` is optional and resolves remote BMF resources through
their declared `source.path`, with size/hash verification. It does not download
anything. Preserve raw evidence, receipts and campaign inputs in
[buster-performance](https://github.com/buster14a/buster-performance).

A structurally valid report exits zero even when its outcome is inconclusive
or a regression. Malformed input, duplicate slots/leases or reused observations
produce nonzero exit and `input_valid:false`. A readable campaign whose
manifest is missing, corrupt or incompatible retains that failed observation
and reports inconclusive coverage. Read the verdict fields, not just exit status.

The experiment and each paired plan are limited to 64 KiB. Campaign input and
the emitted report are limited to 16 MiB. The existing BMF resource bounds still
apply; rendering stops when a comparison crosses the aggregate report limit.
An over-limit report is discarded and replaced by an explicit input error.

### Frozen experiment

Freeze the original experiment bytes before capture; their SHA-256 binds every
campaign and manifest receipt. Changing a source, tree, binary, bundle, plan,
threshold or environment identity requires new matching evidence.

| Field | Contract |
| --- | --- |
| `version`, `policy` | `1`, `"disabled"`; an enabled policy is rejected. |
| `evidence_kind` | `"native"`, `"historical"` or `"synthetic"`, matching every receipt. This label is not proof of origin. |
| `base`, `candidate` | Objects with nonzero lowercase hex `source` and `tree` (40 digits each), and `bundle_sha256` (64 digits). The candidate is the exact combined integration revision being evaluated. |
| `measurement_budget_ms` | Integer 90,000–180,000 for one whole-suite attempt, including its planned warmups/controls. |
| `lease_budget_ms` | Integer at least the measurement budget, at most 86,400,000; covers the entire exclusive hold. Choose an operationally justified limit before capture. |
| `aa_trials`, `slowdown_trials` | Integers 1–256. The latter is the number of whole-suite trials for **each** sentinel's deliberate slowdown. |
| `max_false_alarm_ppm`, `min_detection_ppm` | Integers 1–999,999: upper target for suite false alerts, lower target for detection of each declared slowdown. |
| `sentinels` | Fixed roster of one to three entries, each with a unique `id`. Full declared scope requires all three categories below. |

Each sentinel has these fields:

| Field | Contract |
| --- | --- |
| `id`, `category` | Identifier and one of `compile_latency`, `compile_throughput`, `generated_runtime`. |
| `paired_plan`, `paired_plan_sha256` | Existing paired-plan file and its original-byte SHA-256. It must have exactly one primary metric, `wall_ms`; user/system metrics may be diagnostic. |
| `identity` | SHA-256 identities `host`, `toolchain`, `corpus`, `harness`, `recipe`, matched to `extensions.paired` in every manifest. |
| `base_binaries`, `candidate_binaries`, `slowdown_binaries` | Ordered arrays of distinct SHA-256s, one per paired layout. Each role must match the declared array exactly. |
| `slowdown`, `slowdown_ppm` | Deliberate-degradation build identity in the same form as `base`, and integer effect 1–1,000,000 ppm, strictly greater than this sentinel's wall regression budget. |

This abbreviated **template is not measured data or a runnable sentinel
portfolio**. Replace every angle-bracket placeholder, specify the justified
paired plans, and add the other selected categories. One entry alone cannot
establish complete canary scope. No live suite is claimed while the workload
prerequisites remain unqualified.

```json
{
  "version": 1, "policy": "disabled", "evidence_kind": "native",
  "measurement_budget_ms": 180000, "lease_budget_ms": 200000,
  "aa_trials": 100, "slowdown_trials": 50,
  "max_false_alarm_ppm": 50000, "min_detection_ppm": 900000,
  "base": {"source": "<40 hex>", "tree": "<40 hex>", "bundle_sha256": "<64 hex>"},
  "candidate": {"source": "<40 hex>", "tree": "<40 hex>", "bundle_sha256": "<64 hex>"},
  "sentinels": [{
    "id": "<selected-case-id>", "category": "compile_latency",
    "paired_plan": "<path>", "paired_plan_sha256": "<64 hex>",
    "identity": {"host": "<64 hex>", "toolchain": "<64 hex>", "corpus": "<64 hex>", "harness": "<64 hex>", "recipe": "<64 hex>"},
    "base_binaries": ["<64 hex per layout>"],
    "candidate_binaries": ["<64 hex per layout>"],
    "slowdown_binaries": ["<64 hex per layout>"],
    "slowdown": {"source": "<40 hex>", "tree": "<40 hex>", "bundle_sha256": "<64 hex>"},
    "slowdown_ppm": 50000
  }]
}
```

### Campaign registry and BMF receipts

The campaign has `version:1`, the frozen experiment's `plan_sha256`, and an
`attempts` array. Slots are fixed: `aa` trials 1 through `aa_trials`, `slowdown`
trials 1 through `slowdown_trials` for each `target`, and `candidate` trial 1.
Each attempt represents one exclusive acquisition and runs the **entire** suite.
For a slowdown trial, only its target uses the degraded build; the other cases
compare base against base. Candidate trials compare candidate against base.
Every paired comparison includes the unchanged `main-again` control.

| Attempt/result field | Meaning |
| --- | --- |
| `kind`, `trial`, `target` | Slot identity; `target` is required for a slowdown and names a sentinel. |
| `lease_id` | Unique identifier for this acquisition; duplicate slots or leases reject the registry. |
| `completed`, `contaminated` | JSON booleans. Incomplete or contaminated attempts cannot pass. |
| `measurement_ms`, `lease_ms`, `queue_ms` | Finite nonnegative durations, each at most 86,400,000; JSON `null` explicitly means unknown. A missing field is malformed. |
| `results` | At most one result per roster sentinel. Missing results are incomplete coverage. |
| Result `sentinel`, `manifest`, `manifest_sha256`, `elapsed_ms` | Sentinel ID, BMF file path, exact manifest-byte hash, and this sentinel's measurement span or `null`. |

For example, the following **template fragment** describes one uncompleted A/A
slot. It is not a successful run or the full calibration registry:

```json
{
  "version": 1, "plan_sha256": "<experiment SHA-256>",
  "attempts": [{
    "kind": "aa", "trial": 1, "lease_id": "<unique-acquisition-id>",
    "measurement_ms": null, "lease_ms": null, "queue_ms": null,
    "completed": false, "contaminated": false, "results": []
  }]
}
```

Each BMF retains the existing `extensions.paired` identity and hashed raw
observations. Its additional `extensions.canary` object supplies:

| Receipt field | Required match |
| --- | --- |
| `plan_sha256`, `evidence_kind`, `kind`, `trial`, `sentinel`, `lease_id` | Frozen experiment, exact slot/result and the same acquisition as the outer attempt. Slowdown receipts also carry the suite's `target`, including on unaffected sentinels. |
| `base_tree`, `head_tree`, `base_bundle_sha256`, `head_bundle_sha256` | Expected base and the head selected by the trial role. Source IDs and ordered binaries are checked in `extensions.paired`. |
| `slowdown_ppm` | Declared effect for the degraded target; zero for A/A, candidate and unaffected results. |
| `output_validated`, `prepared_off_host`, `host_clean` | Actual boolean `true` attestations from the producer. Strings spelling `"true"` do not qualify. |

Native evidence additionally requires BMF `kind:"measured"` and verified warmup
receipts. Observation SHA-256s and canonical parsed-sample SHA-256s cannot be
reused anywhere in the registry. Adding blank lines or unrecognized headers to
a copied log does not create another trial. Identical sample populations are
conservatively refused; distinct digests alone do not prove independence. The
manifest digest covers the exact bytes parsed, not an earlier read of its path. Freeze the
files while reading. The producer must preserve all attempts and previous
registry versions: this offline reader cannot prove an omitted run never
existed or enforce an append-only archive. Do not overwrite an adverse occupied
slot with a favorable retest; retain a new, separately identified experiment.

Receipt equality binds **claims**, not execution. The reader does not prove that
a commit produced a tree/binary, that a bundle was built off-host, that the
claimed binary ran, that outputs were correct, that the host was clean or that
the degradation had its declared effect. Those claims require the independently
reviewed preparation, capture, output-check and provenance evidence.

## Verdicts, calibration and costs

The paired fixed-sample method remains unchanged. For `m` sentinels, each wall
comparison uses the existing Student table with `m` primaries and two references,
giving a Bonferroni correction across the suite. A standalone single-case report
can therefore have a narrower interval. Layouts are independent units only where
the producer establishes that assumption; copies and inner repetitions are not
additional layout units. A/A controls must fit the symmetric practical budget.
Do not repeatedly peek and stop on a favorable ordinary fixed-sample interval.

A whole-suite trial is usable only with complete valid evidence, successful
completion, no contamination, known positive sentinel/measurement/lease spans,
`sum(elapsed_ms) <= measurement_ms <= lease_ms`, and both budgets respected.
Each elapsed span must also cover the sum of its sequential measured process
wall times, allowing half a microsecond per rounded observation. This is a
consistency lower bound; it does not measure warmups, overhead or release.
One primary regression gives a suite regression; otherwise any inconclusive
comparison prevents an acceptable outcome. A slowdown counts as detected only
when its **target** reports regression, not because another sentinel fired.

Calibration reports planned, observed, valid, missing, acceptable, regression,
inconclusive and invalid counts. Rate denominators are **valid observed
whole-suite trials**; invalid and missing slots remain explicit coverage
failures, not zero-error observations. Inconclusive valid A/A trials also prevent
the statistical targets from being met. With no valid trials, rates and bounds
are `null`. An incomplete fixed roster cannot establish calibration.

The suite's false-alert rate uses an exact binomial upper bound; each target's
detection rate uses an exact lower bound. The one-sided tail is
`0.05 / (m + 1)`, providing a Bonferroni 95% family bound for these `m+1` claims,
**conditional on independent, identically distributed valid trials**. Shared
session conditions, selection of valid trials, autocorrelation and unverified
slowdowns limit interpretation; the reader cannot establish those assumptions.

For an illustrative three-sentinel design, 100 valid A/A trials with zero alerts
give an upper bound of **4.2874%**, and 50 valid detections out of 50 per sentinel
give lower bounds of **91.6090%**. Thus 5%/90% targets are possible under ideal
outcomes and the stated assumptions. They are not native measurements. The
design requires **250 calibration leases plus one candidate lease: 251 total**,
each running the whole suite, not a single 90–180 second calibration study.
This is the initial feasibility experiment, not a production recipe to run
250 calibration trials before every integration. The reader does not transfer
calibration to another integration identity; any later reuse needs a separately
reviewed series/requalification policy.

| Report field | Interpretation |
| --- | --- |
| `candidate_verdict` | `acceptable`, `confirmed_regression` or `inconclusive` for the candidate suite alone. |
| `calibration_complete` | Every prespecified calibration slot has usable evidence. |
| `statistical_targets_met` | The rate bounds meet the frozen targets, with no inconclusive A/A trial. This does not itself imply complete coverage. |
| `scope_complete` | The roster contains compile latency, compile throughput and generated runtime; it does not prove workload representativeness. |
| `costs_complete` | Every submitted attempt has known measurement, lease and queue durations; missing planned slots remain a separate coverage failure. |
| `verdict` | Candidate verdict only when calibration, targets, scope and costs qualify; otherwise `inconclusive`. A candidate finding remains visible separately. |
| Per-result/attempt `reason`, `detected_regressions` | Reasons distinguish digest, identity/receipt, incomplete-comparison and cost failures. A trial retains eligible sentinel regressions even when another missing case makes the full trial incomplete. |
| `decision`, `required_check_enabled`, `native_acceptance_established` | Always `informational_only`, `false`, `false`, including for an otherwise acceptable native-labelled report. |

`costs` retains known measurement, full-lease and queue totals, known-value
counts, and maximum recorded lease/queue delay across **all submitted attempts**,
including invalid, contaminated, interrupted and over-budget attempts.
`sentinel_costs` gives each case's known-count, elapsed total and maximum.
Unknown values never become measured zero; interpret totals with their counts.
These durations do not replace the [existing queue/capacity accounting](../commands/ci.md#queue-and-execution-timing)
or the nightly ledger's backlog and interference evidence.

## The native study (December 2026)

The [native record][native] holds the frozen experiment, every attempt's raw
observations and receipts, the scripts that prepared, ran and replayed it, four
pilots and three noise probes. `scripts/replay.sh` rebuilds the campaign registry
and this reader's report from it.

### Suite

Each trial runs three sentinels in one `exclusive.sh` acquisition on Benchpress,
on CPU 2 with its SMT sibling offline, each in its own `time-runs` capture over
eight relative layouts with `main`, head and `main-again` roles:

| Sentinel | Category | Work | Layouts, copies, rounds | Capture |
| --- | --- | --- | --- | --- |
| `sqlite-object` | compile throughput | `--lanes 1 -c sqlite3.c` from the pinned corpus (14 ms) | 8 checker placements, 2, 11 | about 9 s |
| `lua-unit-object` | compile latency | `--tier1 --lanes 1 -c lparser.c` from Lua 5.4.8 (13.7 ms) | 8 checker placements, 2, 15 | about 11 s |
| `lua-arithmetic` | generated runtime | Lua 5.4.8 built by the compiler under test, running an integer and floating-point script (29 ms) | 8 link orders, 4, 3 | about 11 s |

The practical budget is **1.5% of wall time**. At 1%, the pilots' A/A controls
alone crossed the budget in three of nine compiler comparisons, while every 3%
slowdown's lower bound stayed at 2.17% or more. Each sentinel's distinct
executables are output-checked against digests fixed off-host before its
capture. The deliberate slowdown spins at exit for 3% of the process's own time:
in the compiler's `main` for the compile sentinels, and in an object that every
side's Lua program links last, with a data-only scale, for the runtime
sentinel. The candidate is `main` at #4362, against base `main` at #4360.

### Results

All 251 slots ran once, in schedule order, from 10:28 to 15:12 UTC, and the
reader accepted every trial's evidence: none was contaminated or over budget,
and calibration is complete. The targets are those of the frozen experiment,
the illustrative design above.

| Claim | Valid trials | Outcome | Bound (one-sided, 1.25% tail) | Target met |
| --- | --- | --- | --- | --- |
| No suite false alert (A/A) | 100 | 96 pass, 0 regressions, 4 inconclusive | ≤ 4.29% | no: an inconclusive A/A trial fails it |
| 3% `sqlite-object` slowdown detected | 50 | 47 regressions, 3 inconclusive | ≥ 81.79% | no (≥ 90%) |
| 3% `lua-unit-object` slowdown detected | 50 | 48 regressions, 2 inconclusive | ≥ 84.72% | no (≥ 90%) |
| 3% `lua-arithmetic` slowdown detected | 50 | 50 regressions | ≥ 91.61% | yes |
| Candidate, #4362 against #4360 | 1 | acceptable on all three sentinels | | |

The report's `verdict` is therefore `inconclusive`, its `candidate_verdict`
`acceptable`. Each sentinel's effects and uncertainty, on the ratio scale the
reader judges (half-widths in log-ratio percent); "flagged" and "passes" shift
its 200 comparisons of `main` with itself (A/A trials and the other sentinels'
slowdowns) by a hypothetical proportional effect:

| Sentinel | A/A effect median, half-width median (max) | 3% slowdowns, median [min, max] | Flagged in 90% / all from | Passes in 90% below | Candidate |
| --- | --- | --- | --- | --- | --- |
| `sqlite-object` | −0.04%, 0.44% (1.57) | +3.06% [+2.67, +3.37] | 2.25% / 2.78% | 0.78% | −0.03% [−0.55, +0.48] |
| `lua-unit-object` | +0.12%, 0.77% (1.27) | +2.94% [+2.46, +3.19] | 2.42% / 2.87% | 0.25% | −0.20% [−0.76, +0.37] |
| `lua-arithmetic` | −0.03%, 0.44% (1.07) | +2.92% [+2.69, +3.19] | 2.21% / 2.98% | 0.83% | +0.04% [−0.18, +0.25] |

Every inconclusive A/A trial and every missed slowdown fell in trials 159–219
(13:26–14:26 UTC). Other sessions' files then held about 15 GB of `/dev/shm`,
swap was full, and the host had almost no free 2 MB blocks: about 70% of each
trial's transparent-huge-page faults fell back to small pages, `sqlite-object`'s
capture slowed from a median 9.01 s to 9.34 s, and the compile sentinels'
intervals and controls widened. In the other 190 trials all 76 A/A trials
passed and all 113 slowdowns were detected. That split was made afterwards and
is not part of the frozen experiment; even those trials alone would bound false
alerts at ≤ 5.60% and detection at ≥ 88.23%. The trial rejects captures that
share the CPUs, not ones whose processes ran without huge pages.

### Cost and queue impact

| Per trial | Median | p90 | Max | Total over 251 |
| --- | --- | --- | --- | --- |
| Exclusive hold (lease) | 37.2 s | 37.8 s | 45.4 s | 2 h 36 min |
| Measurement, first capture to last | 35.2 s | 35.5 s | 35.7 s | 2 h 27 min |
| Wait for the lock | 0.0 s | 24.6 s | 124.2 s | 44 min |

The captures took 9.0, 11.5 and 11.3 seconds (medians), each after a one-second
quiet check; no capture met 0.25 busy CPUs elsewhere. The campaign spanned 4 h
44 min, 20 s between trials, and held the lock for 55% of it. Sessions queued
behind it: 116 of the 251 holds had someone waiting at release, 125 waiting
commands in all, each delayed about 32 s (67 minutes together). No CI job of
buster or buster-performance ran on the 9700X during the campaign, and no runner
process was among the lock's waiters. At the hosted burst's 24 candidates an
hour above, a canary per candidate would hold the host for about 25% of every
hour before any retry, recalibration or nightly work.

### What a short canary cannot protect

An acceptable canary says only that these three workloads, on one CPU of one
host, did not slow by 1.5% or more. It does not protect:

- **Smaller effects.** At the measured noise a 1% regression's head passes in
  about two trials of three on `sqlite-object` and `lua-arithmetic` (one in five
  on `lua-unit-object`) and otherwise reads inconclusive; 90% of trials flag an
  effect only from about 2.2% (2.4%). Only the declared 3% was calibrated.
- **Other work.** Multicore and lane scaling (every capture is one CPU with
  `--lanes 1`), many-unit builds, linking, debug information, unwind tables, the
  preprocessor on large header sets, other optimization tiers and other
  generated programs (Lua's runtime is one interpreter loop of integer and
  floating-point arithmetic). These stay with the nightly portfolios and
  long campaigns, which this study leaves unchanged.
- **The exit helper.** Trials run with `BUSTER_EXIT_HELPER=0`.
- **Distributed regressions.** The controlled slowdowns are proportional exit
  spins. A real change also moves code: relinking Lua's objects alone moved the
  pilot's runtime by about −2.4% to +1.9% across link orders, and such layout luck
  widens a real effect's interval.
- **Other identities.** The calibration binds this base, candidate, toolchain,
  host and harness. A new kernel, microcode, toolchain or suite needs a new
  experiment. The bounds assume independent, identically distributed trials,
  which the huge-page hour shows a shared host does not give.

### Decision

**Informational only.** The canary stays disabled and on request: a maintainer
may run the frozen scripts against an integration candidate as evidence, and
nothing gates on it. Merge admission stays the hosted merge-queue contract,
independent of the 9700X, and the nightly inventory, long campaigns and
per-main-state coverage are unchanged.

Three findings decide it. The suite missed its own targets, and on this host a
verdict depends on memory that other sessions hold: a mandatory check would
block or pass merges on conditions no author caused. Its reach is narrow: a
1.5% guard that flags effects of about 2.2–2.4% in 90% of trials, on three
single-CPU workloads, while the nightly portfolios and long campaigns cover
smaller and broader effects. And it is not free: about 37 s of the shared host
per candidate, half a minute's delay for whoever queues behind it, and a new
251-trial calibration, most of an afternoon, for every kernel, toolchain or
harness change. A narrow mandatory check would need a separately authorized
policy, a measurement host that agent sessions do not share, and memory the
trial controls: huge pages reserved for it, or a validity rule on each trial's
huge-page fallback frozen before the first trial.

### Repeating it

A later study keeps the record's order: prepare and check bundles off-host,
bake and check them in one hold, pilot the recipe outside the experiment,
freeze, then run one whole suite per hold with no retest of an attempted slot.
The pilots found four conditions that the frozen trial now controls:

- The compiler's exit helper (#2873) collapses the executable's pages into huge
  pages and stalls short compiles in direct compaction on Benchpress: a 5 ms
  compile's p90 was 3.6 times its median. Trials set `BUSTER_EXIT_HELPER=0`,
  so the canary does not cover the helper's cost or benefit.
- Objects record their source path as given, and `--lane-cpus` takes the driver
  off its tape path to another object. Compile relative names from the input's
  directory and pin by affinity, or the off-host digests will not match.
- Where each executable copy lands in memory moved its median by up to 2.7%
  (compiler) and 2.5% (Lua). Two copies of the 89 MB compiler per role already
  occupy 4.3 GB of `/dev/shm`; the Lua programs use four.
- The previous holder's btrfs compression and dm-crypt writeback can reach the
  first capture after it releases the lock. Trials `sync`, wait up to 15 s for a
  quiet second, and mark a capture contaminated at 0.25 busy CPUs elsewhere.

The campaign found a fifth that it did not control: other tenants can leave the
host without huge pages for an hour. Each trial's `/proc/vmstat` receipts give
its `thp_fault_fallback` (`scripts/thp.sh`); a later experiment should reserve
the memory or freeze a rule on that count before its first trial.

[replay]: https://github.com/buster14a/buster-performance/blob/e88d0fb8762465660c9564bd886a5d4473c1e382/docs/measurements/paired-verdicts-2037-2026-11-24/README.md
[holds]: https://github.com/buster14a/buster-performance/blob/99fafe600aef55173f54158bfc11c652c9903887/docs/measurements/branch-free-sites-892-2026-11-13/results/abtr-p1/holds.txt
[capacity]: https://github.com/buster14a/buster-performance/blob/e31d9385af33229e3825948e61dd20654717896c/docs/measurements/2026-11-17-ci-accounting-2034/hosted-capacity-2026-11-30.md
[native]: https://github.com/buster14a/buster-performance/blob/e4ee96bcd55092e551bef1873236004ace430f77/docs/measurements/integration-canary-2042-2026-12-07/README.md
