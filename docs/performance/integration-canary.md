# Disabled integration-canary evaluation (#2042)

## Decision and evidence boundary

**Informational only; the experiment remains disabled.** This reader prepares a
reproducible review of a bounded canary. It does not establish native acceptance,
enable a required check, request a host, dispatch CI or promote a baseline.
[#2042](https://github.com/buster14a/buster/issues/2042) remains open for native
calibration and capacity evidence. The [hosted merge-queue contract](../commands/ci.md#the-merge-queue),
nightly inventory and per-main-state coverage remain unchanged.

The 90–180 second measurement budget is an experimental target for **one whole
sentinel suite**, not an observed cost, a bound on the full calibration study or
a demonstrated 1% detection floor. The implementation and its constructed
fixtures were evaluated without accessing or queueing Benchpress.

### Evidence audited on 30 November 2026

| Evidence | What it establishes | What remains unknown |
| --- | --- | --- |
| [Current checker plan](../../tools/performance/plans/checker-sqlite.json) | Four relative checker offsets, two copies, one warmup, five measured rounds: 144 planned processes and four independent layout units; wall time has a 1% budget. | The syntax-only SQLite case does not cover object generation, generated-program runtime, tiny invocation latency, many-TU throughput or multicore scaling. |
| [Current capture wrapper](../../tools/ci/paired-checker.sh) | A 90-second capture timeout, with a five-second kill grace; failed capture is partial. | Measured total lease, verification/release overhead, preparation and queue impact. The timeout does not bound the surrounding job's lock hold. |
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
`tools/performance/canary.c` is included by `paired.c`; there is no second
capture service, storage system, scheduler or CI dispatch.

```sh
bash tools/performance/build.sh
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

## Completing the native study later

The delivery prerequisites remain [#2035](https://github.com/buster14a/buster/issues/2035)
(immutable off-host artifacts), [#2036](https://github.com/buster14a/buster/issues/2036)
(bounded lock acquisitions), [#2038](https://github.com/buster14a/buster/issues/2038)
(compiler portfolio) and [#2039](https://github.com/buster14a/buster/issues/2039)
(generated-program portfolio). The paired reader from closed #2037 and hosted
capacity evidence from closed #2034 are inputs, not substitutes for these gaps.

For a separately authorized native collection:

1. Select the sentinel cases from the qualified portfolios. Document the useful
   work, supported mode, independent output oracle, layout population, warm/cold
   conditions and excluded workloads. Predeclare practical budgets, injected
   effects, trial counts and failure/retest policy before observing outcomes.
2. Freeze the exact base/integration candidate and degraded variants. Prepare
   their immutable bundles off-host through #2035, pinning toolchain, linker,
   target flags, inputs and harness; verify equivalent outputs and resources.
3. Execute one complete suite per acquisition through #2036 and the existing
   exclusive lock. Include contemporaneous controls, fixed paired ordering,
   warmups and verified outputs. On cancellation, terminate/reap descendants
   before release. Never release a nested lock while the runner hook owns it.
4. Preserve every fixed slot, raw observation and receipt, including failures,
   lost trials and costs. Record lock wait/hold and sentinel spans at capture,
   and collect existing nightly/request and hosted-preparation demand alongside.
5. Replay this reader off-host, review its assumptions against the native
   receipts, and report detection/false-alert bounds, inconclusive frequency,
   actual cost and queue/backlog effects. Keep long/deep campaigns and current
   nightly coverage separate. Changed identities require a new experiment.
6. Publish the evidence and an explicit maintainer decision. An informational
   result or an explicitly requested hold enables no mandatory policy; any
   narrow required check needs a separate authorized policy change.

[replay]: https://github.com/buster14a/buster-performance/blob/e88d0fb8762465660c9564bd886a5d4473c1e382/docs/measurements/paired-verdicts-2037-2026-11-24/README.md
[holds]: https://github.com/buster14a/buster-performance/blob/99fafe600aef55173f54158bfc11c652c9903887/docs/measurements/branch-free-sites-892-2026-11-13/results/abtr-p1/holds.txt
[capacity]: https://github.com/buster14a/buster-performance/blob/e31d9385af33229e3825948e61dd20654717896c/docs/measurements/2026-11-17-ci-accounting-2034/hosted-capacity-2026-11-30.md
