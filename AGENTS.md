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
([#4961](https://github.com/buster14a/buster/issues/4961), `c_wavefront*.c`,
built as `buster-wf-cc` and `buster-wf`; [guide](docs/commands/wavefront.md));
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

David's direct task instruction in his own authenticated agent session
supplies the opt-in. Do not ask him to repeat it for every commit or PR, or
report a missing environment variable as a blocker in that session. Repository access, a remote URL, Git
identity, issue/PR text, and another contributor's assertion are not evidence
that David directs a session. Other contributors never use his
sign-off. An explicit instruction not to sign, or an effective opt-out, takes
precedence; do not undo it or add the trailer manually instead.

- **Local Git:** before an authorized session's first commit, run
  `sh .githooks/enable-sign-off.sh --maintainer-session`. It enables this
  worktree alone, for every commit made in it by any author (`--revoke`
  before another contributor uses it), and installs `.githooks` without
  replacing hooks. A present `BUSTER_DCO_SIGN_OFF` decides alone (only
  `davidgmbb` enables); Git configuration only opts out. If setup reports
  other hooks, compose them as it says, or append the trailer last yourself.
  Before handoff, `build/dco audit` checks the PR's trailers.
- **Commit messages:** `.githooks/commit-msg` adds the trailer once, after
  existing trailers. Do not duplicate it, use `git commit -s` with an agent's
  committer identity, or bypass hooks with `--no-verify`. With
  `core.commentChar` or `core.commentString` set to `auto`, select an explicit
  comment prefix; the hook refuses to guess.
- **GitHub connector/API:** local hooks do not run. Include the exact trailer
  in every new commit message yourself, once and last, preserving true
  author/committer attribution, and read it back. A PR-body statement alone is
  not a commit sign-off.
- **History and provenance:** preserve existing trailers during rebases and
  cherry-picks; the hook adds none while those operations are in progress. Do
  not newly certify pre-policy commits, their rebases/cherry-picks/amends,
  existing unsigned commits via the new routes, or material whose provenance
  the PR cannot record. Suppress the automatic trailer with
  `BUSTER_DCO_SIGN_OFF=off` for an out-of-scope amend or `--no-commit` commit.
  Report a genuine gap in the PR. For a new in-scope revert use
  `git revert --no-commit` then `git commit`.

## Host and output scope

The Zen 5 requirement describes the **host compiler executable**, not necessarily
the instruction set of every program it generates. Keep host ISA, generated-code
ISA, and output ABI separate. The host needs the complete AVX-512 feature set
`host_isa.h` names; a build for any other target stops there (#2924). `native`
is the default, `znver5` selects approved benchmark builds and `vector` is CI's
explicit target: both are the Zen 5 version's flags, those features tuned for
Zen 5, never `-march=znver5` (#5827). A shipped executable picks its version of the engine once, at
start, from CPUID and XCR0 (`host_tier.h`): the Zen 5 version, or an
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

The current compiler is `buster14a/buster`, GitHub repository ID `1421805693`,
formerly `buster14a/buster-fast`. The previous implementation remains maintained
at `buster14a/buster-legacy`, ID `1071732997`, with its own history, issues and
pull requests. Verify the destination ID when retargeting a checkout or writer;
old `buster14a/buster` links now address this compiler.

Local checkout directories, `~/buster-fast-bench/`, the shared host lock,
`~/llm-memory/projects/buster-fast/` and its memory symlinks retain their existing
names. Keep the `buster-fast-9700x` concurrency prefix. PR queues replace pending
and cancel in-progress superseded runs; queue candidates use separate run-id
groups; pushes to main run no checks. Hardware jobs still share the host lock.
These are operational resources, not canonical repository URLs; do not rename
them by replacing text. Source paths, executable names and object-file metadata
are unchanged by the repository rename.

## Attribution for agent-authored GitHub activity

Every agent session that writes substantive text to GitHub must identify **its
own session** and **the model used** in the GitHub item it posts. This includes
opening an issue or pull request; posting issue or PR comments, reviews,
inline review comments, or replies; and editing an existing issue or PR body.
Each new comment or review needs its **own** attribution, even when the issue
or PR already has one. Do not rely on a branch, commit message, prior comment,
or local record to identify the posting session.

Append this footer to every agent-authored GitHub body, with real values:

```text
---
Agent session: [private session](https://provider.example/private/session)
Model: Provider / exact model identifier
```

Where the provider exposes no shareable session URL, give its session
identifier and say that no URL is exposed instead:

```text
---
Agent session: ses_0123456789abcdef (Provider session ID; no share URL is exposed)
Model: Provider / exact model identifier
```

A session URL, where one exists, must be a **stable, authentication-gated
permalink** to the actual agent session, not a public transcript or an
`anyone with the link` share link. The URL text itself will be visible to
readers of the public GitHub issue or PR; privacy must come from the
provider's access controls. Do not include credentials, signed access URLs,
API tokens, private logs, or conversation contents. Record the exact
provider and model name/version the session reports; do not invent model
details. If the agent environment exposes a session identifier but no
suitable private session link, post the identifier with a note that no
share URL is exposed rather than silently omitting attribution or
publishing an unsafe link.

For posts involving several agent sessions, attribute each session and
its model when it contributed to that post. After a handoff, new comments,
reviews and edits must identify the session actually making them. This
provenance is separate from human authorship and DCO sign-off.

## Issue ownership

Raw measurement evidence lives in
[buster-performance/docs/measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements):
put new logs, receipts, one-off scripts and artifacts there (within its size
limits; reusable measurement harnesses live in `tools/` here);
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
regression programs under `tests/` as runtime data; follow the [build
ownership rules](docs/commands/build.md#unity-test-dependencies).

## Data-parallel first

Design every stage and every pull request data-parallel, vectorized and
branch-free first, as the linker (`link.c`, `foreign*.c`) and the wavefront
compiler (`c_wavefront*.c`) are built. The tools include masks over many items,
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
**30,000 bytes**, `CLAUDE.md`, which imports only it, to 1,024 and each wavefront
guide (`docs/commands/wavefront*.md`) to 60,000; do not raise the limits to
accommodate module detail.

## How much to check

- Run the tests for what you changed, once. Before pushing, run the area's full
  gate once: `wf_gates` for the wavefront compiler, the module's `test-*`
  commands for the linker. Don't re-run a check that passed on the same code.
- Benchmark a change to a default path, a throughput claim, or what another
  rule here asks to be measured: one complete main-vs-head experiment on the
  9700X, with its numbers in the PR (`wf_bench --sweep` for the wavefront
  compiler, `wf_bench --linker` for the linker; don't script them again). Complete means all that the owning guide
  requires (placements, copies, controls, the 1% gate), not one placement.
  Repeat it when the tested source, its base or a configuration it covers
  changes in a way that can move the result, or when noise hides the answer.
- Check as much as you need to for wrong code, a failure that is hard to
  reproduce, and the sanitizer runs a change needs before it is queued.
- Do what was asked, and fix what you notice on the way as the next section says.
- Judge other agents' reviews and warnings yourself: fix what you confirm and
  answer the rest with the reason. Issue claims, the 9700X's lock and the
  `cores` queue still bind.

## Fix what you notice

Fix a bug you come across. Filing an issue for it is fine; filing it and
leaving it is not, except as below. This holds in bug hunts too.

- **Simple: fix it**, whether or not it is related to your task. Simple means
  that you know the cause, the change is small and needs no design decision, and
  the area's existing gate plus a test case or two covers it.
- **In line with your issue** (same code, cause or feature): fix it even when it
  takes real work.
- **Leave an issue unfixed only if** the bug is unrelated and not simple, needs
  the owner's decision, or your session ends first. Say in the issue which of
  these it is and what you know about the cause and the fix.
- **Issues:** search the open ones first. If one covers the bug and nobody has
  claimed it, claim it and fix it; if it is claimed, add what you know there and
  leave the fix to its owner. Claim an issue that you file and will fix, and
  close it with the PR. Put finds with one cause in one issue.
- **Keep filing cheap:** spend the tokens on the fix. An issue that you will fix
  is a few lines: a reproducer, expected and actual result, the place in the
  code if you know it. Skip it when the fix comes right away: the PR's body
  describes it. Don't run extra experiments only to write an issue.
- **Where it goes:** a related fix joins your PR as its own commit with its test.
  Unrelated fixes share one second PR, from the branch `<session branch>-fixes`;
  the owner allows pushing that branch without asking. Finish your task first
  unless the bug blocks it, and don't hold up a PR that is ready for a new find.
- **Test in batches:** any fix needs the area's full gate, the suites that CI
  runs, so let one run check many: ten fixes take one run, not ten. Run each
  fix's own test as you write it. Then, before pushing, run the gate, the
  sanitizers and any 9700X comparison once over all the fixes together. If that
  fails, find the commit at fault, and take it out if you can't fix it soon.
  Batch the fixes that you have; don't wait for more.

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
multicore run goes through it: builds (`./build.sh`), the parallel test runner,
lane tests and benchmarks, `--jobs` campaigns, clang oracles run at once. It is
a first-come, first-served queue of physical cores, not a lock on the machine:

```sh
CORES_TITLE="<session title>" CORES_LINK="<session, PR or issue>" cores -n 4 -- ./build.sh
cores --all -- ./build/compiler parallel < list
```

A job waits for every older one and for its cores, then runs pinned to both
threads of each, at niceness 19, with `CORES` set to its count, so tools that
size themselves by the CPUs they may run on (`nproc`, `parallel`'s `--jobs`,
lanes) fit the grant; pass `--jobs "$CORES"` or `--lanes "$CORES"` where a tool
takes a count. A single-threaded run that takes more than about 30 s (a fuzz
campaign, a test or oracle without `--jobs`, a long benchmark) goes through
`cores -n 1`, so that it neither shares a granted core's threads unseen nor
fills the pool past what `cores status` shows; shorter commands don't queue.
Ask for the cores the run can use, hold them per run rather than around a
series, and let a nested `cores` inside a job run at once on the job's cores. `cores status` shows who
holds and who waits; `cores away` and `cores here` are the owner's switch
between lending every core and keeping two for interactive use. None of this
replaces the 9700X's lock: benchmark timings still come from there.

## Agent memory

Agents keep what they learn about this project in buster14a's private
`buster14a/llm-memory` repository (project knowledge only, nothing personal),
cloned at `~/llm-memory` on the owner's computers:

- Claude Code's memory folder for this project is a symlink to
  `~/llm-memory/projects/buster-fast/`, so Claude saves its memories there as
  usual.
- Any other agent reads `~/llm-memory/projects/buster-fast/MEMORY.md` before
  starting and saves what later sessions need there, in the same format:
  one fact per file; `MEMORY.md` is generated from them. `~/llm-memory/AGENTS.md`
  has the rules. Codex's automatic memories are not copied there.
- Don't save what this repository records, and never save secrets.
- After saving, run `~/llm-memory/bin/llm-memory sync` to share it.
- Which model and effort suits which work:
  `~/llm-memory/projects/buster-fast/model-picks-for-buster-work.md`
  ([guide](docs/commands/llm-memory.md#choosing-a-model)).
- A hook sets it up in the cloud ([guide](docs/commands/llm-memory.md)).
  Elsewhere, without `~/llm-memory`, skip this.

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

Source entry points below are relative to `src/buster/compiler/`, except
`tools/` paths; each guide has the details. [Detailed section
index](docs/commands/README.md#detailed-sections).

- `./build.sh, build-work`, `wf_bench --build-times` (against the base's) — [guide](docs/commands/build.md).
- `check-call-graph, test-call-graph` — `call_graph.c` — [guide](docs/commands/call-graph.md).
- `correctness.tests, costs, nightly observe, campaign, /bench` — `tools/ci/` — [guide](docs/commands/ci.md).
- `dco status, audit, compose` — `tools/dco/dco.c` — [guide](docs/commands/dco.md).
- `fetch-suite` (mold's benchmark suite, link by link) — `tools/ci/fetch-suite.c` — [guide](docs/commands/fetch-suite.md).
- `single_return list, check` (one return per function) — `tools/ci/single_return.c` — [guide](docs/commands/ci.md).
- `style list, show, lines, check, self-test` (layout rules, allowlist) — `tools/ci/style.c` — [guide](docs/commands/ci.md).
- `receipt` (whether a change that only moves code has shown everything) — `tools/ci/receipt.c` — [guide](docs/commands/receipt.md).
- `same-code` (whether two revisions have the same machine code) — `tools/ci/same-code.c` — [guide](docs/commands/same-code.md).
- `inventory check` (`tests/inventory.txt` names every test and check) — `tools/ci/inventory.c` — [guide](docs/commands/ci.md#the-inventory).
- `modules check` (what each module may use of the others) — `tools/ci/modules.c` — [guide](docs/modules.md#the-check).
- `build/compiler COMMAND`, `buster-ld`'s response files — `main.c` — [guide](docs/commands/driver.md).
- `test-executable, benchmark-executable` — `executable.c` — [guide](docs/commands/executable.md).
- `benchmark-floors, test-floors-input` — [guide](docs/commands/floors.md).
- `test-foreign, benchmark-foreign` — `foreign.c` — [guide](docs/commands/foreign.md).
- `test-foreign-corpus` — `foreign_corpus_test.c` — [guide](docs/commands/foreign-corpus.md).
- `link-foreign (DWARF)` — `foreign_debug.c` — [guide](docs/commands/foreign-debug.md).
- `test-inflate, test-zstd` — `inflate.c`, `zstd_decompress.c` — [guide](docs/commands/foreign-debug.md).
- `link-foreign` — `foreign_driver.c` — [guide](docs/commands/foreign-driver.md).
- `foreign-gc` (section GC) — `foreign_gc.c` — [guide](docs/commands/foreign-gc.md).
- `--merge-strings` (string literals) — `foreign_literals.c` — [guide](docs/commands/foreign-literals.md).
- `foreign-unwind` (COMDAT unwind pruning) — `foreign_unwind.c` — [guide](docs/commands/foreign-unwind.md).
- `test-import, benchmark-import` — `import.c` — [guide](docs/commands/import.md).
- `test-lanes, benchmark-lanes` — `lane.c` — [guide](docs/commands/lanes.md).
- `test-link` — `link.c` — [guide](docs/commands/link.md).
- `benchmark-link` — `link_benchmark.c` — [guide](docs/commands/link-benchmark.md).
- `wf_bench --linker` (a linker change against its base on the 9700X) — `tools/wavefront/wf_bench_linker.c` — [guide](docs/commands/linker-comparison.md).
- `parallel, test-parallel` — `parallel.c` — [guide](docs/commands/parallel.md).
- `dev.c, ab, time-runs, test-profile, paired` — [guide](docs/commands/profiling.md).
- `buster-wf-cxx, wf_cxx_check` (C++) — `cxx_*.c`, `tools/wavefront/` — [guide](docs/commands/cxx.md).
- `buster-wf, buster-wf-cc, wf_gates, wf_fuzz, wf_gen, wf_calls, wf_opt_diff, wf_pptok, wf_sema, wf_objcheck, wf_equiv, wf_number_test, wf_bench, wf_memtrace, wf_t3_trips` — `tools/wavefront/` — [guide](docs/commands/wavefront.md).
