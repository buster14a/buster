# buster

This file is the shared repository guide for coding agents. `CLAUDE.md` imports
it. Keep always-needed rules here and command/module details in the linked
guides under `docs/commands/`; do not maintain parallel copies.

## Goal and scope

Build a new C compiler whose **implementation runs on Linux/x86-64 first, tuned
for AMD Zen 5**, with heavy, deliberate use of SIMD intrinsics. Optimize both
single-threaded compile throughput and useful multicore scaling while preserving
C correctness and generated-program quality.

Code should aim for the **target machine's maximum achievable throughput** on
the actual workload, measured as useful work completed per second, both per core
and across cores. Design algorithms and data layouts around the relevant
execution, dependency, cache, memory-bandwidth and I/O limits; eliminate
unnecessary computation, passes, copies, allocation and synchronization. Use
representative end-to-end measurements, hardware counters and generated assembly
to identify the limiting resource and validate progress toward that ceiling,
while preserving correctness and generated-program quality.

**Single-core `0C` throughput comes first** (strictly single-threaded, cold
fresh process, full C17 conformance, standalone `.o` output, runtime-quality
gate intact). In every throughput review, plan or roadmap, start from explicit
bottom-up Zen 5 silicon arithmetic (`insns/tok`, `bmiss/tok` at `25.6–35`
cycles per mispredict, `IPC`, `L1I <= 32 KiB`, Op-Cache, `L2DC` and cold
`kernel` — measured today, planned and irreducible hardware floor, with
measured rows marked and single-stage ownership) before triaging incremental
backlog tickets or pitching multicore or relaxed-constraint multipliers. Never
invent a top-down GB/s headline and back-fit gates that do not sum to it, and
always check existing `buster-performance` records and single-stage ceilings
before filing issues or spending 9700X lock time. Challenge pass boundaries
with falsifiable `0C` censuses rather than treating them as fixed, while
distinguishing true overhead from sequential L1/L2 vectorization buffers
(`WfTile`, `T1S` SoA, `mops[]` + 16-wide `wf_encode_flush`, branchless `PP`
literal copy) that beat scalar pass deletion on Zen 5. Put multicore scaling
and relaxed-constraint wins strictly second, and claim a single-core ceiling
only when derived from explicit bottom-up `(insns/tok, bmiss/tok)` arithmetic.

`main` holds the linker (`link-foreign` and `buster-ld`: the link
representation, the import, the foreign linker and the executable writer), whose
tests' programs clang assembles
([#5383](https://github.com/buster14a/buster/issues/5383) deleted the
assembler, disassembler, x86 semantics, target tables and branch sizing, and
[#5396](https://github.com/buster14a/buster/issues/5396) the x86-64 encoder and
the object writer, which no product used). The C compiler is the wavefront engine
([#4961](https://github.com/buster14a/buster/issues/4961), `compiler/`,
built as `buster-cc` and `buster-wf`; [guide](docs/commands/wavefront.md));
the earlier C compile path was deleted in
[#5156](https://github.com/buster14a/buster/issues/5156). C++ and then Rust
front ends are being added to the same engine, one approved step at a time
([#6135](https://github.com/buster14a/buster/issues/6135),
[design](docs/cxx-rust-frontends.md)). They leave C's objects unchanged and its
speed within 1%. A new [structure](docs/structure.md), more
[hosts](docs/hosts.md) and more [targets](docs/targets.md) come one step at a
time ([#6265](https://github.com/buster14a/buster/issues/6265)).

This is a fresh compiler, not a compatibility branch of `buster14a/buster-legacy`.
Do not inherit that repository's frameworks, historical token parsers, CI
matrices, benchmark services, or acceptance bureaucracy. Reuse an idea only when
it earns its place here. Do not copy implementation code without checking its
license; do not select or change this repository's license on the owner's behalf.

## Licensing and contributions

Read [LICENSING.md](LICENSING.md), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
and [CONTRIBUTING.md](CONTRIBUTING.md) before importing, submitting or merging material.
Original contributions use `Apache-2.0 WITH LLVM-exception`; identified
components and local changes to their portions follow their retained terms.
Do not add the LLVM exception over Apache-only upstream material or label a
mixed-source file as wholly first-party.

Record the sources and revisions of imports, adaptations and generated data,
including generator inputs, and preserve copyright, license, attribution and
modification notices. Changes to the license remain the owner's decision.
Follow the prospective DCO policy and its in-flight-PR transition. Never
fabricate sign-offs, treat agent co-author trailers as human certification, or
retroactively certify historical commits. Add David's sign-off to a commit only
as "David's sign-off" below says.

## David's sign-off

Under "The maintainer's standing certification" in
[CONTRIBUTING.md](CONTRIBUTING.md), David's own directed agent sessions sign
off their new, in-scope commits with:

```text
Signed-off-by: David Gonzalez Martin <davidgmbb@gmail.com>
```

David's direct task instruction in his own authenticated agent session supplies
the opt-in; do not ask him to repeat it or report a missing environment
variable as a blocker. Other contributors never use his sign-off, and an
explicit opt-out always takes precedence. Before an authorized session's first
commit, run `sh .githooks/enable-sign-off.sh --maintainer-session` (do not
bypass hooks with `--no-verify` or use `git commit -s` with an agent identity);
for GitHub API commits, append the trailer last yourself and read it back.
Before handoff, run `build/dco audit`. Full local-Git, API and history rules:
[DCO mechanics](docs/commands/dco.md#maintainer-sign-off-mechanics).

## Host and output scope

The Zen 5 requirement describes the **host compiler executable**, not necessarily
the instruction set of every program it generates. Keep host ISA, generated-code
ISA, and output ABI separate. The host needs the complete AVX-512 feature set
`isa.h` names; a build for any other target stops there (#2924). `native`
is the default, `znver5` selects approved benchmark builds and `vector` is CI's
explicit target: both are the Zen 5 version's flags, those features tuned for
Zen 5, never `-march=znver5` (#5827). A shipped executable picks its version of the engine once, at
start, from CPUID and XCR0 (`cpu.h`): the Zen 5 version, or an
x86-64-v3 version that
[#5672](https://github.com/buster14a/buster/issues/5672) is building (until
then such a CPU is refused by name, not by SIGILL). Never dispatch per
function or inside compiler hot paths.
Other hosts and output targets come only by the steps of
[docs/hosts.md](docs/hosts.md) and [docs/targets.md](docs/targets.md)
([#6265](https://github.com/buster14a/buster/issues/6265)): the owner starts the
host steps' sessions, and each target step starts only when the owner says so.
Extra applications are outside the current scope.

## Repository identity

The current compiler is `buster14a/buster` (GitHub ID `1421805693`, formerly
`buster14a/buster-fast`); the previous implementation stays at
`buster14a/buster-legacy` (ID `1071732997`). Verify the destination ID when
retargeting a checkout or writer. Keep operational names unchanged
(`~/buster-fast-bench/`, `~/llm-memory/projects/buster-fast/`, the
`buster-fast-9700x` concurrency prefix, source paths and executable names);
details in [agent sessions](docs/commands/agent-sessions.md#repository-identity).

## Attribution for agent-authored GitHub activity

Every agent session that opens or edits an issue/PR or posts a comment, review
or reply on GitHub must append its **own** attribution footer with a real
auth-gated session permalink (or session ID noting no share URL is exposed) and
the exact provider/model reported to the session:

```text
---
Agent session: [private session](https://provider.example/private/session)
Model: Provider / exact model identifier
```

Never post public transcripts, credentials, signed URLs or invented model
names; attribute every contributing session after a handoff. Templates and full
rules: [GitHub attribution](docs/commands/agent-sessions.md#github-attribution-templates).

## Writing for maintainers

Write issues, PR descriptions, reviews, replies and commit messages in clear,
natural, precise English. Lead with the change, problem or decision; explain
the mechanism and its consequences. Use concrete evidence, not stock praise,
generic summaries or repeated checklists. Distinguish measured, reproduced,
reported and proposed results. Reviews lead with an explicit **REVIEW CLEAR**,
**REVIEW BLOCKED** or **REVIEW INCOMPLETE** verdict and exact head SHA; source
clearance is not CI or merge clearance. See [writing for maintainers](docs/commands/agent-sessions.md#writing-for-maintainers)
for the issue, PR, review and commit conventions.

## Issue ownership

Raw measurement evidence lives in
[buster-performance/docs/measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements):
put new logs, receipts, one-off scripts and artifacts there (within its size
limits; reusable measurement harnesses live in `src/buster/tools/dev/` here);
push that repo and `buster14a/llm-memory` straight to `main` (rebase,
`git push origin HEAD:main`; no PRs there), keep design summaries/links
here, and migrate PR evidence there before merging it (the
`Measurement storage policy` check rejects `docs/measurements` here).
Pin CI harnesses to an exact commit; updates must enable their `9700x.yml`
qualification.

Claim every issue before working on it: read its comments/linked PRs, then
comment taker and scope (plan/branch/PR/assignee alone does not count; claim
each covered issue). Respect existing claims: coordinate before taking over,
keep the claim current, and comment on handoff or stopping.

The C compile path (the tape path, the full pipeline and legacy front ends,
Tier 0, all of Tier 1, the IR middle-end and the C front end) was deleted from
`main` in #5156. Issues whose only subject is that code are moot: do not open
or claim them. Wavefront issues go to #4961. Kept paths:
[CONTRIBUTING.md](CONTRIBUTING.md#reporting-issues-in-paths-being-deleted).

## Coding standards

Write code in **C** unless the goal or action explicitly disallows C or requires
another language. This applies to supporting tools, tests, and automation as
well as compiler code.

Follow [the C coding style](docs/coding-style.md): 4-space Allman formatting,
`snake_case` functions, `PascalCase` types, `BUSTER_` macros, one return per
function, explicit control flow, bounded slices, arena allocation and safe SIMD
memory accesses. Prefer simple layouts, measured end-to-end improvements,
readable single-line statements, declarations and function headers, and one
aggregate field or initializer entry per line. Do not import buster-legacy's
portability or infrastructure to match its style.

Keep private test and benchmark fixtures in their owning unity unit, and
regression programs under `src/samples/` as runtime data; follow the [build
ownership rules](docs/commands/build.md#unity-test-dependencies).

## Data-parallel first

Design every stage and every pull request data-parallel, vectorized and
branch-free first, as the linker (`linker/`) and the wavefront
compiler (`compiler/`) are built. The tools include masks over many items,
prefix sums, in-register permutes as table lookups, compress and expand,
sorting and segmented scans, bitsets, nearest-smaller-values and pointer
jumping. Each function has one
implementation, the vector one: no scalar twin, oracle or `--scalar` mode
([#2924](https://github.com/buster14a/buster/issues/2924)); tests use external
oracles, frozen outputs or semantic checks. Versions for other CPUs compile the
same source through [the vector layer](docs/hosts.md#the-vector-layer). An AVX2
kernel beside an AVX-512 one is written only if the owner picks it from the
ranked list of that document's step Host 4.

No stage is assumed inherently sequential. Where C fixes an order (macro state,
typedef visibility), vectorize within each step and keep the ordered part small.
A part that stays scalar says why with measurements on the 9700X, as "SIMD: what
pays" in `docs/object-writer-and-linker.md` does. The owner set this rule
against [#15](https://github.com/buster14a/buster/issues/15)'s
premise that the parser and type checker are inherently sequential.
"SIMD and Zen 5" in [the C coding style](docs/coding-style.md) has the Zen 5
costs that shape these designs and the compilers already built this way.

## Reading and maintaining this guide

Read the command/module guide relevant to your change before editing or testing
that area; do not load the whole guide directory into every session. The
[command index](docs/commands/README.md) links the detailed sections and their
existing design guides. Commands and source paths in those guides are relative
to the repository root. Keep detailed flags, fixtures, acceptance boundaries and
benchmark recipes in the owning guide, not in this file. A new command adds or
updates its guide and one compact index line here. CI limits this file to
**24,000 bytes** (Google Antigravity's per-file rule cap, so nothing truncates
silently), `CLAUDE.md`, which imports only it, to 1,024 and each wavefront
guide (`docs/commands/wavefront*.md`) to 60,000; do not raise the limits to
accommodate module detail.

## How much to check

- Run the tests for what you changed, once. Before a PR push, run the area's full
  gate once: `wf_gates` for the wavefront compiler, the module's `test-*`
  commands for the linker. Don't re-run a check that passed on the same code.
- Benchmark a change to a default path, a throughput claim, or what another
  rule here asks to be measured: one complete main-vs-head experiment on the
  9700X, with its numbers in the PR (`wf_bench --sweep` for the wavefront
  compiler, `wf_bench --linker` for the linker; don't script them again). Complete means all that the owning guide
  requires (placements, copies, controls, the 1% gate), not one placement.
  Repeat it when the tested source, its base or a configuration it covers
  changes in a way that can move the result, or noise hides the answer.
- Check as much as needed for wrong code, a hard-to-reproduce failure, and the
  sanitizer runs a change needs before it is queued.
- Do what was asked; fix what you notice (next section).
- Push unfinished work each step or 20 min, with no gate or PR
  ([how](docs/commands/agent-sessions.md#checkpoints)).
- Judge other agents' reviews and warnings yourself: fix what you confirm and
  answer the rest with the reason. Issue claims, the 9700X's lock and the
  `cores` queue still bind.

## Fix what you notice

Fix simple bugs (related or not) and bugs in line with your issue instead of
filing and leaving them; search open issues first and respect existing claims.
Related fixes join your PR as separate commits; unrelated fixes share one
second PR from `<session branch>-fixes` (pushed without asking). Run each fix's
test as you write it, then run the full gate, sanitizers and any 9700X
comparison once over the batch. Full rules:
[Fix what you notice](docs/commands/agent-sessions.md#fix-what-you-notice).

## Sharing the 9700X

Agent sessions and CI share the Ryzen 7 9700X, `benchpress`. Sessions reach it
themselves: `tailscale ssh david@benchpress` ([guide](docs/commands/benchpress.md)).
**Every build, test, benchmark and perf run there** goes through
`EXCLUSIVE_OWNER=<name> ~/buster-fast-bench/exclusive.sh COMMAND...`, with
`EXCLUSIVE_TITLE` (session title) and `EXCLUSIVE_LINK` (session, PR or issue).
The runner hooks take the same lock; sessions and CI wait alike. Hold it **per
run, never around a series of runs**: CI times out waiting after 10 minutes.
One paired comparison, base and head interleaved, counts as one run when the
whole hold stays under about 2 minutes. Keep PR jobs short. Timings of the Zen 5
version come from this host under that lock, not cloud runners or the owner's
desktop. GitHub's runners may time the other [hosts](docs/hosts.md).
The `cores` queue doesn't replace it.

Read [CI and benchmark selection](docs/commands/ci.md) before changing gates,
suite inventory, benchmark steps or harness pins; it retains the full hosted
correctness, sanitizer, native qualification and measurement rules. For tuning,
also read [profiling](docs/commands/profiling.md) and [the CI guide](docs/ci.md).

## Sharing the owner's machines' cores

Where `cores` is on `PATH` (the owner's own machines; `cores help`), every
multicore run (`./build.sh`, `parallel`, lane tests/benchmarks, `--jobs`
campaigns) and every single-threaded run over ~30 s (`cores -n 1`) goes through
the first-come physical-core queue, held per run:

```sh
CORES_TITLE="<session title>" CORES_LINK="<session, PR or issue>" cores -n 4 -- ./build.sh
```

Pass `--jobs "$CORES"` / `--lanes "$CORES"` where supported. Details:
[cores queue](docs/commands/agent-sessions.md#sharing-the-owners-machines-cores).

## Agent memory

Project knowledge (nothing personal, no secrets, nothing already in this repo)
lives in `buster14a/llm-memory` (`~/llm-memory/projects/buster-fast/`): read
`MEMORY.md` before starting, save one fact per note file (following
`~/llm-memory/AGENTS.md`) and run `~/llm-memory/bin/llm-memory sync`. Model
picks: `~/llm-memory/projects/buster-fast/model-picks-for-buster-work.md`.
Cloud hook setup: [agent memory guide](docs/commands/llm-memory.md). Skip if
`~/llm-memory` is absent.

## DeepSeek workers

Frontier models (Opus, Fable, Sol, Astra, Neon, Carbon), at any effort, may hand
investigation, code searches, independent reviews and simple fixes to DeepSeek
subagents on the owner's minipc, without asking, through its `deepseek` command.
Other or unknown models and the workers themselves may not. Check their claims,
review every diff, and run the gate and commit yourself; never time anything there.
Read `~/llm-memory/projects/buster-fast/deepseek-flash-workers.md` first
(connection, commands, limits); without it, start none. Use them only while the
minipc is up (`tailscale status`). Other subagents still need the owner's ask.

## Build

Use `./build.sh` (CI's toolchain): Develop (parts at `-O3`) by default;
`--config Release` for **every timing and benchmark**; `--config Debug` for a
debugger; incremental in `build/cmake/VARIANT`, published as
`build/compiler`, under the lock and `cores` rules. `BUSTER_DEBUG_INFO=0`
omits Release's `-g`. Read [build details](docs/commands/build.md) before
changing translation units, flags or code-placement experiments.
`build/` is disposable; never commit generated binaries or captures.

## Current repository and exact smoke commands

From the repository root, on the approved Linux Ryzen 7 9700X host. This is a
list to pick from, not a checklist: build, then run the commands of the module
you changed, and its benchmark only where "How much to check" asks for one. The
wavefront compiler's gate is `wf_gates` ([guide](docs/commands/wavefront.md#wf_gates)).

```sh
./build.sh --config Release
./build/compiler test-call-graph
./build.sh check-call-graph --config Release
./build/compiler test-profile
./build/compiler test-parallel
./build/compiler test-lanes
./build/compiler benchmark-lanes
./build/compiler test-link
./build/compiler test-import --cross-check
./build/compiler benchmark-import
./build/compiler test-executable
./build/compiler test-inflate
./build/compiler test-zstd
./build/compiler benchmark-executable
./build/compiler benchmark-link
./build/compiler benchmark-floors
./build/compiler test-foreign --cross-check
./build/compiler test-foreign-corpus
./build/compiler benchmark-foreign --linkers
```

## Command and module index

Source entry points below are relative to `src/buster/`, those of tests to
`src/`; each guide has the details. [Detailed section
index](docs/commands/README.md#detailed-sections).

- `./build.sh, build-work`, `wf_bench --build-times` (against the base's) — [guide](docs/commands/build.md).
- `check-call-graph, test-call-graph` — `call_graph.c` — [guide](docs/commands/call-graph.md).
- `correctness.tests, costs, nightly observe, nightly-incident, queue-conflicts, campaign, /bench` — `src/buster/tools/ci/` —
  [guide](docs/commands/ci.md).
- `dco status, audit, compose` — `src/buster/tools/ci/dco.c` — [guide](docs/commands/dco.md).
- `fetch-suite` (mold's benchmark suite, link by link) — `src/buster/tools/ci/fetch-suite.c` —
  [guide](docs/commands/fetch-suite.md).
- `check-linked` (whether an output of it is right), `sandbox` — `src/buster/tools/ci/` —
  [guide](docs/commands/check-linked.md).
- `single_return list, check` (one return per function) — `src/buster/tools/ci/single_return.c` —
  [guide](docs/commands/ci.md).
- `style list, show, lines, check, self-test` (layout rules, allowlist) — `src/buster/tools/ci/style.c` —
  [guide](docs/commands/ci.md).
- `receipt` (whether a change that only moves code has shown everything) — `src/buster/tools/ci/receipt.c` —
  [guide](docs/commands/receipt.md).
- `same-code` (whether two revisions have the same machine code) — `src/buster/tools/ci/same-code.c` —
  [guide](docs/commands/same-code.md).
- `inventory check` (`src/tests/inventory.txt` names every test and check) — `src/buster/tools/ci/inventory.c` —
  [guide](docs/commands/ci.md#the-inventory).
- `modules check` (what each module may use of the others) — `src/buster/tools/ci/modules.c` —
  [guide](docs/modules.md#the-check).
- `restructure merge COMMIT` (a branch from before the files moved, #6269), `check` —
  `src/buster/tools/ci/restructure.c` — [guide](docs/commands/restructure.md).
- `build/compiler COMMAND`, `buster-ld`'s response files — `main.c` — [guide](docs/commands/driver.md).
- `test-executable, benchmark-executable` — `linker/write.c` — [guide](docs/commands/executable.md).
- `benchmark-floors, test-floors-input` — [guide](docs/commands/floors.md).
- `test-foreign, benchmark-foreign` — `linker/resolve.c` — [guide](docs/commands/foreign.md).
- `test-foreign-corpus` — `tests/linker/corpus.c` — [guide](docs/commands/foreign-corpus.md).
- `link-foreign (DWARF)` — `linker/debug.c` — [guide](docs/commands/foreign-debug.md).
- `test-inflate, test-zstd` — `inflate.c`, `linker/zstd.c` — [guide](docs/commands/foreign-debug.md).
- `link-foreign` — `linker/driver.c` — [guide](docs/commands/foreign-driver.md).
- `foreign-gc` (section GC) — `linker/gc.c` — [guide](docs/commands/foreign-gc.md).
- `--merge-strings` (string literals) — `linker/literals.c` — [guide](docs/commands/foreign-literals.md).
- `foreign-unwind` (COMDAT unwind pruning) — `linker/unwind.c` — [guide](docs/commands/foreign-unwind.md).
- `test-import, benchmark-import` — `import.c` — [guide](docs/commands/import.md).
- `test-lanes, benchmark-lanes` — `lane.c` — [guide](docs/commands/lanes.md).
- `test-link` — `link.c` — [guide](docs/commands/link.md).
- `benchmark-link` — `link_benchmark.c` — [guide](docs/commands/link-benchmark.md).
- `wf_bench --linker` (a linker change against its base on the 9700X) — `src/buster/tools/dev/bench_linker.c` —
  [guide](docs/commands/linker-comparison.md).
- `parallel, test-parallel` — `parallel.c` — [guide](docs/commands/parallel.md).
- `dev.c, ab, time-runs, test-profile, paired` — [guide](docs/commands/profiling.md).
- `buster-cxx, wf_cxx_check` (C++) — `compiler/cxx/`, `tests/compiler/cxx/` — [guide](docs/commands/cxx.md).
- `buster-wf, buster-cc, wf_gates, wf_fuzz, wf_gen, wf_calls, wf_opt_diff, wf_pptok, wf_sema, wf_objcheck, wf_equiv, wf_number_test, wf_bench, wf_memtrace, wf_t3_trips` — `compiler/`, `tests/compiler/`, `tools/dev/` — [guide](docs/commands/wavefront.md).
