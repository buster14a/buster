# Generated-program quality portfolio

`generated-programs-v1` (#2039) compares programs emitted by two exact Buster
revisions. It reports compiler latency, generated-program runtime, code size
and selected code-quality measures separately. A quicker compiler is not
credited for producing a failed, incorrect or unmeasured program.

The frozen declaration is
[`program-quality-v1.json`](../../tools/performance/plans/program-quality-v1.json).
The C producer and its original fixtures live in
[buster-performance](https://github.com/buster14a/buster-performance/tree/72f97e966723f5ef22318144344dee9619e603a3/docs/measurements/generated-programs-2039-2026-12-02).
`tools/ci/program-quality.sh` pins that exact revision. The consumer is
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
The complete-program cases reuse the sources, flags and workload arguments of
`measure-tier1-programs`. SQLite is compiled as two objects, linked using
Clang and GNU ld, and reset by a shared driver that removes database files
before entering speedtest1. The timed SQLite process includes that reset.
Lua's script comes from performance revision
`818cfbbc0be238da287c16d8e2a91fd7275cf228`, under
`docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/lua`. The SQLite amalgamation, speedtest1 source and Lua release use the existing
workflow’s hash-checked pins.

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
resource directory. It records that directory and the sorted builtin-header contents and the linker and runtime digests. It
rechecks both Buster compiler identities and Clang after every case. This makes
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

CI caps both capture profiles at 120 seconds and gives sealing time within
the remaining block or request budget. The nightly capture uses the existing
360-second `programs` block after the legacy Lua and SQLite steps. The
`/bench compare` capture uses one of the selected programs or helpers blocks
after its legacy measurements. It uses only remaining time in that block's
18-minute supervisor limit. Preparation fetch and compilation each have a
30-second limit. Insufficient time leaves explicit incomplete evidence. The
standalone nightly profile permits up to 600 seconds for a separate diagnostic
attempt.

The hosted forced-helper fixture verifies actual Buster code generation and
saved semantic outputs. Its verdict is diagnostic.

Raw evidence belongs in `buster-performance/docs/measurements` when retained
beyond run artifacts.

## Commands and CI artifacts

Build and exercise the ELF reader on a standard hosted Linux machine:

```sh
bash tools/performance/build.sh
build/performance/programs --self-test
build/performance/programs report \
    tools/performance/plans/program-quality-v1.json \
    /path/to/capture/manifest.bmf.json > program-quality-verdict.json
```

The producer accepts prepared base and candidate binaries, their exact
revisions, and the fixture directory at the performance pin.
`--recipe` identifies the shared compiler build configuration and `--host`
identifies the measurement environment.

```text
program-quality-capture --plan PLAN --profile targeted|nightly
  --base /COMPILER --candidate /COMPILER --base-revision SHA --candidate-revision SHA
  --clang /CLANG --fixtures /DIR --recipe SHA256 --host SHA256 --output /NEW_DIRECTORY
  [--lua DIR --sqlite DIR --speedtest DIR --scripts DIR]
  [--budget-ms N] [--degrade-helper] [--diagnostic]
```

`--diagnostic` imports the evidence for replay without qualifying any revision.
`--degrade-helper` records the synthetic compiler override in the capture.
Native measurements follow the [shared-host rules](../../AGENTS.md#sharing-the-9700x).

### Nightly and requested reports

A nightly snapshot or explicit full comparison with a pinned base selects all
seven cases. A selected backlog comparison uses the targeted profile. The
campaign hashes its verified host label for the producer's SHA-256 identity.
It archives raw evidence from the `programs` block and validates its
accepted attempt and manifest digest before hosted replay. The hosted aggregate
publishes `program-quality-verdict-ATTEMPT`. A missing capture produces an
explicit incomplete verdict. This verdict is separate from legacy campaign
coverage.

A trusted `/bench compare` request that selects `tier1_programs` or `helpers`
requests exactly one targeted capture. The runner uses binaries already built
for the exact base and head. The existing result artifact retains the capture,
and the hosted result comment reports the replayed verdict and completed case
count. Ordinary PR and merge-queue qualification remains hosted.

The wrapper compares no compilers built by different recipes
(`build-benchmarks.sh config-id`). It records such a pair as `incomparable`, the
request's status, with the reason; it captures nothing and the case succeeds.
The hosted report then gives the incomplete verdict with that reason. A nightly
pair spans a day's merges or more (#4428), and recipes changed on 8 of the 14
days from 24 November to 7 December 2026: a failed case would fail the
snapshot, which then never becomes the next pair's base (#4476). Hosted
replay verifies base, candidate and profile against the immutable request.
Captured Clang runs supply semantic reference data. Clang and TCC timings in the
legacy nightly cases provide additional context. All new regression verdicts
use Buster base and candidate.
