# Generated-program quality portfolio

`generated-programs-v1` (#2039) compares programs emitted by two exact Buster
revisions. It reports compiler latency, generated-program runtime, code size
and selected code-quality measures separately. A quicker compiler is not
credited for producing a failed, incorrect or unmeasured program.

The frozen declaration is
[`program-quality-v1.json`](../../tools/performance/plans/program-quality-v1.json).
The C producer and its original fixtures live in
[buster-performance](https://github.com/buster14a/buster-performance/tree/da13d5efb62f05bd1540b4451a1d6b382bdee5fc/docs/measurements/generated-programs-2039-2026-11-30).
`tools/ci/program-quality.sh` pins that exact reviewed revision. The consumer is
the first-party C tool `tools/performance/programs.c`; its runtime comparisons
use the existing [paired reader](readers.md#paired-performance-verdicts).

## Portfolio and profiles

The plan fixes the case order, layouts, samples and budgets before execution.
Every report accounts for all seven cases, including those outside its selected
profile.

| Case | Work represented | Declared relative layouts | Targeted | Nightly |
| --- | --- | --- | --- | --- |
| `scalar` | Integer arithmetic with observable output | 4 | Yes | Yes |
| `vector` | Vector arithmetic kernel | 4 | Yes | Yes |
| `branches` | Branches and control flow | 4 | Yes | Yes |
| `calls` | Calls across translation units and aggregates | 4 | Yes | Yes |
| `helpers` | Relaxed atomic access and helper-call quality | 4 | Yes | Yes |
| `lua` | Lua 5.4.8 and the existing arithmetic script | 4 | No | Yes |
| `sqlite` | The frozen SQLite speedtest1 program | 1, fixed | No | Yes |

The compact sources are original fixture programs retained with the producer.
The complete-program cases reuse the sources, flags and inputs of
`measure-tier1-programs`. Lua's script comes from performance revision
`818cfbbc0be238da287c16d8e2a91fd7275cf228`, under
`docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/lua`. The existing
SQLite amalgamation, speedtest1 source and Lua release remain hash-checked
inputs. Their pins are those used by the existing workflow.

The compact Lua case supplements the existing measurements. The nightly's
five Lua scripts, SQLite case, full `measure-tier1-rows` cases and
`measure-helpers` cases remain in `9700x.yml`. Completing the compact portfolio
does not attest those other steps, and completing a targeted profile does not
attest the nightly profile.

## Correctness and comparability

For every selected case, the producer compiles an independent Clang oracle and
checks each generated executable's exit status and declared output against it
before timing. SQLite comparison uses its deterministic verification hash;
its full output is retained as well. A crash, build failure, bad output,
timeout, unsupported case or missing input stays explicit. It cannot remove a
case from the denominator or supply an improvement.

Comparable Tier 1 evidence requires complete reported function coverage, with
no fallback, unsupported, resource-failed or internally failed functions. A
program that builds through a lower-tier fallback remains `unsupported` for
this portfolio; its diagnostic report is retained. The existing nightly
program measurements keep their original behavior.

Base and candidate share the workload and configuration identities. The
records bind exact input bytes, compiler binaries, source revisions, flags,
target, linker/runtime, harness and sampling plan. The third timing role,
`main-again`, repeats the base compiler's exact binaries as the A/A control.
Clang is an independent semantic reference; any available external compiler
reference supplies context and never replaces the Buster base/candidate
comparison.

The producer selects Buster's builtin headers from the supplied Clang's
resource directory. It records that directory and the sorted header-tree hash,
then rechecks the header and compiler identities around each case. This makes
the common header selection explicit even outside the prepared CI environment.

The outer BMF holds a sealed `portfolio.json` and resources for each case's
runtime plan and BMF. Each child BMF retains its objects, executables, commands,
actual link orders, semantic outputs and raw observations. Resource lengths
and SHA-256 digests are validated before the reader uses them. The reader does
not execute commands found in evidence.

Selected cases report `complete`, `unsupported`, `invalid`, `incomplete` or
`not_measured`. Cases outside the selected profile report `not_selected`.
Missing or incompatible selected coverage prevents a portfolio pass. The JSON
contains `expected_cases`, `completed_cases`, each case's status and reason,
and the precise portfolio/profile version.
Only complete `measured` evidence can set `qualified: true`; imported evidence
can be replayed for analysis but cannot qualify a compiler revision.

## Relative layouts and uncertainty

The producer retains each revision's object set and relinks it in four
predetermined matched orders: `forward`, `reverse`, `middle` and
`middle-reverse`. Both revisions use the same object-name order for each
layout. The compact programs place their driver, kernel and inert padding
objects differently; Lua varies the order of its translation units.

The reader checks the actual linked ELF symbols. The relative position of the
declared anchors must change for each claimed independent layout on both
sides. A different file hash, a copied executable, ASLR, or padding before all
code is insufficient. The saved actual orders and linked binaries make the
layout claim inspectable.

Within each layout, the existing `time-runs` protocol warms every role and
rotates their execution in Williams order. The paired reader first takes the
within-layout median, then computes paired log ratios and their interval
across layouts, including the base/base control. Copies, repeats and sessions
do not increase the independent-layout count. The plan's runtime budget is
1%; unresolved effects and unqualified controls remain inconclusive.

SQLite deliberately has one fixed-layout unit in version 1. Its runtime is
reported as single-layout and cannot establish a layout-robust runtime
conclusion. Its semantics and deterministic code-quality comparisons remain
useful. Consequently, completing all seven nightly cases does not necessarily
produce a passing portfolio runtime verdict.

## Distinct costs and code quality

| Measure | Interpretation |
| --- | --- |
| Compile wall time | One diagnostic sum per revision of private object compiles and the first link; shared Clang objects and additional layout links are excluded; not a statistical compile-throughput verdict |
| Generated-program runtime | Existing calibrated paired estimator over independent matched layouts |
| Generated workload text bytes | Executable sections of the workload's Buster objects, compared with a 1% growth budget; legitimate different object bytes are allowed |
| Total object text bytes | Diagnostic sum including shared driver and layout padding objects |
| Helper calls | Additional helper calls are a deterministic quality regression under the declared zero-growth budget |
| Planned frame bytes | Diagnostic sum from available compiler reports, not a measured stack high-water mark |
| Spill and call stores/loads | Diagnostic compiler counts when reported |

Unavailable compiler counters are JSON `null`, never fabricated zeroes.
The primary `generated_text_bytes` measure excludes the plan's fixed common
object names: the compact cases' driver and padding, Lua's padding, and
SQLite's reset driver. The reader verifies that excluded objects are identical
to the oracle's copies and every timing role. This prevents artificial layout
padding from diluting a generated-code regression. `text_bytes` retains the
total for inspection.

Neither runtime wins nor compile-time wins erase a code-quality regression.
The report keeps the measures separate so that a deliberate tradeoff can be
reviewed with its evidence. This qualification does not replace #1572's
generated-object correctness scope and imposes no universal raw-object
equality requirement.

The named synthetic degradation is **forced atomic-access helper**. The
producer's `--degrade-helper` mode changes the candidate helper row to use
`--helper-forms=atomic-access`, retaining the same semantic checks and recording
the deliberate override. The report must expose the increased helper-call
count and the resulting quality regression. Such a capture is explicitly
synthetic and cannot qualify or promote a compiler revision. Reader fixtures
also exercise known runtime effects through the existing paired verdict path;
their invented times are labelled synthetic, not host measurements.

## Bounded work and current budget status

| Profile | Selected cases | Measured rounds | Warmups | Runtime process limit | Capture ceiling | Measured Zen 5 completion budget |
| --- | --- | --- | --- | --- | --- | --- |
| `targeted` | 5 | 3 | 1 | 240 | 120 s | Unmeasured |
| `nightly` | 7 | 5 | 1 | 450 | 600 s | Unmeasured |

The process limits count all base, candidate and base-again runtime invocations
including warmups, with one copy and one session. Build, link, output checks
and diagnostics also consume the aggregate capture deadline. Each subprocess
is bounded within it; a smaller explicit `--budget-ms` is allowed for targeted
work and failure fixtures, while an increased profile ceiling is refused.

These are configured limits, **not measured promises that the portfolio fits
them on the 9700X**. Version 1 has no new Zen 5 calibration record. A capture
records actual elapsed time and precise completed coverage. Exhaustion leaves
the active case incomplete and unstarted cases unmeasured. The run is not
credited as a full portfolio. Effects unresolved within the declared sample
and time budget leave that attempt inconclusive. A deeper diagnostic attempt
must declare its own plan and may inspect profiles, assembly or other relative
orders. Extra repetitions do not become independent layouts, and the reader
does not accumulate favourable repeats into the original result. The report's
`recorded_complete_units` counts raw completed sampling units separately from
eligible `independent_units`; failed semantic or identity gates suppress timing
claims and leave no eligible units.

The new native capture runs after the existing nightly measurements. Initially
CI caps **both profiles at 120 seconds**, preserving the nightly profile's
seven cases and five rounds. The recorded `--budget-ms` is reduced further
when the observed step/job headroom requires it; the producer never substitutes
a smaller inventory for a deadline. The standalone nightly profile retains
its 600-second ceiling for an explicitly scheduled diagnostic attempt.

The 20/25-minute job deadline and hardware admission policy remain unchanged.
Preparation's fetch and C build each have a 30-second limit; the capture step
has a three-minute outer limit and artifact upload has a one-minute limit.
The wrapper reserves fifteen seconds within its step for sealing, and ninety
seconds against its clock from the first job step for upload and cleanup. It
declines preparation if insufficient headroom remains. GitHub's job deadline
remains authoritative, including time before that first step; a job cutoff
still yields absent or incomplete evidence in the hosted report. These bounds
do not establish a measured completion budget. Raw evidence belongs in
`buster-performance/docs/measurements` when retained beyond run artifacts.

## Commands and CI artifacts

Build and exercise the ELF reader on a standard hosted Linux machine:

```sh
bash tools/performance/build.sh
build/performance/programs --self-test
build/performance/programs report \
    tools/performance/plans/program-quality-v1.json \
    /path/to/capture/manifest.bmf.json > program-quality-verdict.json
```

The producer's CLI accepts immutable base and candidate binaries/revisions,
the source tree and selected profile. Its public contract is:

```text
program-quality-capture --plan PLAN --profile targeted|nightly
  --base PATH --candidate PATH --base-revision SHA --candidate-revision SHA
  --clang PATH --src BUSTER --output NEW_DIRECTORY
  [--lua DIR --sqlite DIR --speedtest DIR --scripts DIR] [--tcc PATH]
  [--budget-ms N] [--degrade-helper]
```

Native captures follow the existing
[shared-host rules](../../AGENTS.md#sharing-the-9700x). The producer supplies no
host admission or remote execution mechanism. `tools/ci/program-quality.sh`
uses the existing prepared base/compiler build barrier and host lock. It
publishes `program-quality-ATTEMPT`, containing the request receipt,
capture log and sealed capture, and the hosted coverage job publishes
`program-quality-verdict-ATTEMPT` with the JSON report and a concise summary.
Missing preparation or capture artifacts produce an explicit incomplete
report when the attempt was requested and admitted.

The existing nightly ledger records its legacy job coverage independently.
A green benchmark job or a complete legacy ledger entry does not qualify
this portfolio; its own retained verdict and exact case coverage do.

`9700x.yml` selects the same `tier1_programs`/`helpers` groups. A snapshot or
explicit full comparison selects the nightly profile; a selected backlog
comparison selects the targeted profile. `PROGRAM_QUALITY_BASE` is independent
of the checker comparison, so a program-only change can prepare its base
without requesting checker placements. Ordinary PRs and merge-queue
candidates remain hosted-only. Hosted qualification runs the reader and
external producer's failure/layout fixtures, not a Zen 5 performance verdict.

The producer wrapper rejects compiler-build recipe fingerprints that differ
between the two source revisions, using `build-benchmarks.sh config-id`. The
hosted report additionally compares the reader's verified base, candidate and
profile against the immutable CI request. A matching request receipt cannot
qualify a capture of another revision or profile.

The immutable CLI, request receipt and report artifacts are the interfaces for
#1432's opt-in requests and #2036's bounded blocks. This change adds neither a
second command dispatcher nor another scheduler. Any future request integration
must keep the same exact source, configuration, selected profile and evidence
identities and retain the independent hosted correctness policy.
