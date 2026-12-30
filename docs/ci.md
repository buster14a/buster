# Hosted correctness, native vector correctness and Zen 5 benchmarks

Every change reaches `main` through the merge queue (#1430). The queue's
candidate for it runs the complete hosted contract on its exact commit before
it merges: the vector pool (plain and three sanitizer configurations, which
replaced the `native` sanitizer rows, #2032, and the `x86-64` rows, which went
with the scalar host, #2924; its plain configuration replaced the `native` plain
row, #5464), the Wavefront gates' items (`w1` to `w3` on pull requests and plain scopes, with `m1` and `t1` on candidates and full runs, #5466, #5467, #5966), the same gates for the AVX2 version (`v3-1`, `v3-2` and `v3-6`, with `v3-3`, `v3-4` and the fuzzer's `v3-5` on candidates and full runs, #6270; none of them on pull requests), the performance readers' one job, the two fuzz items `fl1` and `fw1`, the Clang Static Analyzer job and each auxiliary workflow its change touches (see "The
merge queue"). Documentation-only changes run it too. Main's ruleset requires
the queue, with no bypass, and main is fast-forwarded to the commit the queue
tested. A push to `main` runs no checks (the owner's decision on 2026-11-10);
the nightly measures main's first-parent states on the 9700X.

#5156 deleted the C compile path from `main`, and with it the CI parts that
compiled C with Buster: the self-host bootstrap (`selfhost.yml`), the
profile-guided build (`build-pgo.yml`), Tier 1's machine-problem workflow
(`tier1-problem.yml`), SQLite's Tcl suite (`sqlite-full`), the c-testsuite,
SQLite and RAD Debugger tests, the compile counts and the instructions'
baseline, the paired SQLite checker, the generated-program and compiler
portfolios, the parser smoke test and the TSan/MSan `main.c` compiles. Where
this page still describes them, it is their record; [the CI command
guide](commands/ci.md) has the current rules.

Before the queue, every merge and direct push to `main` ran hosted correctness
against its own `github.sha` (#1271). In the nightly mode that was the plain
rows alone (#2057), with the sanitizer rows and fuzz items on the nightly
snapshot's daily run; before it, every row and campaign. The nightly still
reads those runs' records, and the selector keeps its push modes for them.

Candidates have separate run-id concurrency groups: none cancels or replaces
another, and each candidate's `stale` job cancels the runs of candidates GitHub
dropped. PRs keep their per-PR superseded-run cancellation. Hardware jobs still
take the shared host lock. The selector's main-policy mutants and the nightly
glue fixtures pin this contract, a push trigger included. A candidate never
runs the 9700X job (`hardware=skip`): its native correctness and targeted
measurements run in the 02:00-08:00 window as its first-parent state's (see
"Nightly main measurements"). The qualification self-test rejects a candidate
with an all-skipped suite: only pre-merge PRs can use the no-code exemption.

The workflow in `.github/workflows/9700x.yml` runs correctness tests on
GitHub-hosted `ubuntu-26.04` runners. Its matrix is the vector row alone,
`BUSTER_HOST_ARCH=vector` (see "The vector row", #2033): its plain configuration
on a pull request and in a plain-scope run, all four configurations otherwise.
The `native` plain row ran beside it until #5464, which dropped it as a
duplicate of the vector plain configuration (see "The native row").
The `x86-64` rows, the scalar host's, are gone (#2924, the owner's decision on
2026-11-17). All use the current
official stable LLVM 23.1.4 release, including its LLVM object/DWARF tools and
lld. The C++ pragma oracle, the clang server the semantic driver's checks sent
the oracle clang's runs to (#2071) and the native plain row's `--differential`
comparisons went with the C compile path's tests (#5156).
The installer runs only on disposable hosted runners. GCC remains an explicit
oracle for fixtures that require GNU C extensions.

The build pins `-fno-stack-protector` (#916). A distribution's Clang can
default to `-fstack-protector-strong` while the official release does not, so
the host's configured default would otherwise decide the compiler's code and
its measurements. The owner chose no stack protection for now, which matches
the official release's default and gives host and CI builds the same canary
count. The compiler's predefined macros still follow the host driver's
configured default (`BUSTER_HOST_SSP_DEFAULT`). The build's post-link step
checks each linked executable for a `__stack_chk_fail` reference and fails if
the policy did not take effect.

There is no baseline build any more: `isa.h` stops a build whose target
lacks its AVX-512 feature set, and the build's configuration checks that first,
so `BUSTER_HOST_ARCH=x86-64`, or `native` on a CPU without them, fails before
compiling (#2924). Generated-code ISA and ABI remain controlled by the existing
target options. Every hosted row logs its CPU, target features and selected
path, and must report `vector`: every row is drawn on CPUs its probe qualified
(see "The native row"), so the native row runs the vector path too.

Each matrix row is a call of `.github/workflows/hosted-correctness.yml`, which
runs the row's inventory as its configuration's items, a qualifying runner each
(see "The vector row" and "The native row"), dealt by `parallel --shard K/N
--costs src/buster/tools/ci/costs/ROW.costs`: the runner deals the commands to the shards by
the row's own costs on a hosted runner, the costliest first, each to the shard
that would end the earliest with it, the same deal on every shard's runner, so
that a row's shards run every command once ([parallel guide](commands/parallel.md)). Each
configuration ran as 4 items (#2031; [Shard costs](commands/ci.md#shard-costs)
has the tables and the plans) and runs as 1 since #5464: after #5396 the
inventory is 15 linker commands, and on PR run 50361712826 and queue run
50361559557 an item's setup (27-48 s), builder build (6-25 s), product publish
and wait (up to 39 s) outweighed its share of the suite, so one runner per
configuration finishes about as soon and draws a quarter of the runners. With one
item the builder publishes no product for other items to wait for
(`BUSTER_VECTOR_SHARDS` 1 skips the cross-VM publish). Unsharded, a plain row's test step took 14.6
minutes of its 18-minute job on one 4-CPU runner, and the MSan rows took up to
98 minutes. The `native` plain row's items each build the compiler themselves,
since a native build must run on the CPU model it was built for, which hosted
runners don't share. That was why the `native` sanitizer rows went (#2032, the
owner's go-ahead on 2026-11-14): their 13 shards each built an instrumented
compiler, 5 to 11 minutes, and on 160 merge-queue candidates the `native`
shards took 316 of a merged candidate's 912 runner-minutes, its MSan or TSan
row finishing last in 18 of 43 (#2703). The vector row's sanitizer
configurations test the vector path under each detector. The constrained
arenas, once-only, run on the vector plain configuration's item 1 (the `native`
row's until #5464); the performance readers, which need no AVX-512 runner, run
once in their own job (`performance`, `First-party performance readers`), on a
pull request that changes their inputs and on every candidate. Each item's
sanitizer reports are an artifact of its own.

Standard `ubuntu-26.04` runners do not promise a particular CPU model or this
feature set. The vector row draws runners until one whose CPU qualifies runs
each of its items (see "The vector row"), with no emulation.
Required native vector coverage of the measured `znver5` build comes from the real Ryzen 7 9700X, after
both hosted variants pass on the same triggering revision. The hardware job
asserts that `isa.h` takes its target, builds with `BUSTER_HOST_ARCH=znver5` and runs
the native inventory before any benchmarks. A backlog state qualified by its full
merge-queue vector run uses the [native smoke](../src/buster/tools/ci/znver5-smoke.tests). A pull request never runs it
(#2055, the owner's choice on 2026-11-10, after #1272 had dropped its native suite on
2026-11-04): its hosted rows qualify it, and native correctness and
measurements run on its merged first-parent state in the nightly window, and
on dispatched runs. Hosted and full native runs read one
suite inventory, `src/buster/tools/ci/correctness.tests`, with the same counts, seeds and
external cross-checks. There is no vector emulation.
Hosted runners are virtual machines, so the compiler runs there with
transparent huge pages off (#1109, `arena_page_policy` in `arena.c`), and the
9700X with them as its system has them.
Baseline memory boundary tests also run with undefined-behavior checks.
The hosted matrix additionally builds the entire compiler with each of
`BUSTER_SANITIZER=address|thread|memory`, for the vector row's configurations
(the `native` sanitizer rows went in #2032, the `x86-64` ones in #2924).
Every full row runs `src/buster/tools/ci/correctness.tests`, including the same seeds,
lane counts, generated-code execution and external cross-checks. These
are full suites, a row's shards together; the TSan and MSan rows are not
reduced module lists.
The `x86-64` rows' QEMU `qemu64` smoke test, and the Valgrind (Callgrind) run
of the constrained-arena harness, which runs no AVX-512 code, went with them
(#2924).
`BUSTER_CLANG_RESOURCE_DIR` selects the matching Clang builtin headers, preserving
their paths in line markers even when Clang is staged outside `/usr/lib/clang`.

A run's preparation job fetches the apt packages once, and the hosted tests
read them with no network ([Offline inputs](hosted-toolchain.md#offline-inputs-2275)).
The frozen corpus from the
[input release](https://github.com/buster14a/buster-performance/releases/tag/ci-corpora-preprocessor-391e729af658),
its fetch script and the c-testsuite and SQLite mirrors went with the C compile
path's tests (#5156).

The `benchmark-prepare` job runs native correctness and publishes immutable
prepared executables for the [bounded measurement campaign](ci-campaigns.md)
(#2036). It has
`needs: [changes, evidence, test, fuzz, prepare-zen5]` and explicitly requires
successful `test` and `fuzz` results, and the `evidence` job's success and admission.
GitHub applies these results to their entire matrices. A failure, cancellation
or skipped suite prevents the physical job from being queued, including
scheduled and manual runs whose change selector is skipped. The one skipped
suite that admits it is a nightly dispatch's: its `evidence` job found the
commit's own earlier run had passed the plain rows. A nightly backlog run and
an admitted snapshot run are in the *plain* scope, as a pull request is: plain
rows only, and no fuzzing (see "Nightly main measurements"). The hardware job checks out the same `github.sha`, verifies the Ryzen
7 9700X identity and vector eligibility, and retains the existing host lock,
CPU placements and benchmark selection. Native tests use eight CPUs under the
lock, and separate `benchmark-blocks` jobs reuse that tested executable
(a backlog's block with nothing to measure has a hosted `idle-blocks` job instead,
[campaigns](ci-campaigns.md#jobs-and-bounds)).
Each block releases the runner-hook lock when its job ends. A native test
failure prevents the measurement matrix from starting. The hosted `benchmarks`
collector requires every declared block's complete evidence. `benchmark-prepare`
runs the full nine-gate `wf_gates` suite natively on the 9700X before sealing the
preparation; `benchmark-blocks` includes the bounded `wavefront` block, which
measures `wf_bench` on the pinned SQLite, Lua 33-unit, musl 1,336-unit,
c-testsuite 220-unit and RAD `raddbg_main.c`/`radbin_main.c`/`lnk.c` corpora.
The hosted preparation and bundle build the `znver5` Wavefront binaries and
`buster-ld` alongside `build/compiler`.

An optional `measurement_bundle=qualify` dispatch also requires successful
hosted `prepare-zen5` preparation before `benchmark-prepare` can request the
runner. That job compares the bundle with its saved campaign binaries; the
hosted `zen5-bundle-report` reads the capture digest directly from preparation.
Ordinary campaigns skip the optional producer and retain the same admission.

The job stages the current official stable Clang 23.1.4 release and matching
linker and object/DWARF tools in the runner's private cache, verifying the
archive SHA-256 and preserving its licenses. A new completeness marker
upgrades older compiler-only caches. No system packages are modified.

The staged tree also keeps LLVM's static archives (`lib/libLLVM*.a`, 222
files, 338 MB), as the hosted install does, so that the build can split its
units into parts ([build guide](commands/build.md#units-in-parts)): the splitter
links them through `llvm-config --link-static`, the release having no shared
`libLLVM`. Its system libraries name the release's build machine's
`/usr/lib/x86_64-linux-gnu/libzstd.a`, which the Arch host doesn't have;
the build links that one by name, `-lzstd`, from the host's `libzstd.so`.
Without the archives the job's configure step said `parallel native
generation is off` and compiled the two units whole (#2563): a clean build
of 97.1 s against 68.9 s with the parts, measured with the same clang. A
tree staged before them is staged afresh once. Turning the parts on moved
the measured executable's code (#2058 measured the two executables within
±0.33% of each other), so measurements across that change compare
different layouts.

The job keeps its verified setup inputs in the runner's private cache
(`BUSTER_CI_CACHE`). Each one is kept under a key that identifies it, checked
on every use, published atomically, and replaced when stale or corrupt:

- **buster-performance's pinned records (#2629):** a bare mirror holding each
  pinned commit the job reads, shallow (`src/buster/tools/ci/fetch-performance.c`): the
  branch-sizing qualification's harness (`a00d16e4`; Tier 1's Lua scripts,
  `818cfbbc`, and the frozen corpus went with the C compile path, #5156). A
  step checks out its directory alone from the mirror, through
  Git's pack protocol (a partial clone, sparse), where `actions/checkout`
  fetched it from GitHub on every run.

Everything else the job uses is on the host: the official Clang release above,
CMake and Ninja (`setup-build-tools.c`, in the same cache), and the host's
packages (`gcc`, its clang, `perf`). Beyond the commits it measures, the run's and its pull
request's base (`build-benchmarks` and the branch-sizing comparison fetch
the base, shallow), the job downloads nothing a run before it already did.

The staged Clang release itself has a content manifest
(`src/buster/tools/ci/tree-manifest.c`): the SHA-256 of every file and the target of
every link, written when `setup-benchpress.c` publishes the tree. Every use
checks the tree against it (about 0.15 s for 600 MB, in 8 processes, when it
was measured; the tree is 1.6 GB with LLVM's archives) and stages it afresh
from the verified archive when anything differs. A tree staged before the
manifest is staged afresh once.

On 2026-11-03 PR jobs, the setup before native tests took about 45 s, nearly
all of it the 40 s build. The corpus and c-testsuite fetches took 0 to 1 s, and
the oracle's 2.3 s ran beside the build (#1183). So these caches remove the
host's network dependence more than they save time.

The build's critical path was one unit, `main_unit_checker.c` (35 s), until
#5156 deleted it. Only a content-addressed object cache could take time off it, and only when that
unit's preprocessed input repeats. That needs a compiler launcher, which
`build.sh` deliberately clears, so it is left as an open item. Native
correctness (about 110 s) and the runner hook (1 to 92 s, including lock waits)
are the other costs. `src/tests/tools/ci/evidence-fixtures.c` caches tests each cache's hit, miss,
corruption and changed input.

The hosted `qualification` job is the ruleset's required context,
`Integration qualification` (#1430). It was named
`Build and execute on Ryzen 7 9700X` until the merge queue, which no longer
described a job that qualifies most runs on hosted runners alone; an alias job
reported the old name until the ruleset required the new one, which it did in
the same edit that turned on the merge queue. It requires the `evidence` job's
success, successful hosted tests and fuzzing, and the hardware job: on the
daily and dispatched runs (and, before the queue, a push to main before the
nightly mode), native correctness and the measurements. A merge-queue
candidate never runs the hardware job: the context passes on the full hosted
contract, which its coverage step checks job by job (see "The merge queue").
A pull request, draft or ready, never runs
the hardware job (#2055, the owner's choice on 2026-11-10): the context passes
on its hosted plain rows with fuzzing and the hardware job skipped, and its
message says that native correctness and measurements run on the merged
first-parent state in the nightly window. A skipped hardware job after a hosted
failure therefore cannot satisfy the merge gate. Documentation-only
changes keep their explicit no-code path. A nightly dispatch reports through
its coverage record and has no such context, and neither does a scheduled run
the nightly mode retired.

Every run waits for it after its last gate, and for the drawn rows' verdict jobs
before it. So the tools that these jobs build and run once (`vector-draw.c`,
`nightly-worker.c`, `nightly.c`, `receipt.c`) are built by `cc -O0`: `nightly.c`
takes 0.7 s instead of 3.6, and the first start of `clang` on a new runner takes
3 s more than that of `cc`. Their fixtures build them with `-O2 -Werror`, for the
warnings that need it. A pull request's job checks out `qualification.c` alone;
a candidate's checks out everything, since `receipt.c` reads and includes files
of other directories.

A push to main runs no checks (#1430): its candidate's run qualified it before
it landed, and its state's nightly run qualifies it on the 9700X, recorded in
the ledger. Before the queue, a push reused no pull request's native
qualification (that run has none, and the `host-identity` job is gone); before
the nightly mode it ran native correctness on the landed commit, and in it
none in the daytime.

Draft and ready PRs alike run hosted correctness and never queue the 9700X
(#2055). Both `ready_for_review` and `converted_to_draft` still trigger the
workflow, using the same per-PR concurrency group: marking ready qualifies the
current revision, and returning to draft cancels the superseded ready run. A
code-changing draft qualifies on its hosted rows as a ready one does; GitHub
doesn't merge drafts. The selector-confirmed no-code path is still allowed; it
reports an exemption, not vector coverage. Performance-document/harness exceptions remain selector-controlled.

`src/buster/tools/ci/qualification.c` is the aggregate's fail-closed predicate. It checks
selector/event consistency as well as every required result; missing, invalid,
failed or cancelled results cannot pass. Its `--self-test` enumerates
37,500,000 combinations against the explicit allowed tuples. They span the
event, draft state, selection, dispatch purpose, the `evidence` job's hardware
decision, and seven job results.
The hosted selector job runs that test before any hardware admission, and the
selector's own policy mutants pin the draft guard and ready/draft triggers.
The evidence result it reads is the `evidence` job's where the CI glue's
fixtures (the `glue` job, `CI glue fixtures`) did what the event requires:
passed on a merge-queue candidate, and on a pull request whose selector chose
them (`glue`), skipped elsewhere (`qualification_evidence`, which the self-test
checks for every event, selection and result). The performance readers' job
(`performance`) is read the same way: passed where `performance` selected it,
skipped where the selector left it out.

A pull request's run stops at its first failure. Its test row and Wavefront
gates fail fast, and its tests wait for the policy job (`Measurement storage policy`: the
measurement storage, agent-guide size, style, inventory and DCO checks in one job, #2334), which
uses a blobless checkout (`filter: blob:none`) on pull requests, and tests don't start
when it fails. It only checks the tree. What tests a tool or a hook (the Git hook's,
the tailnet hook's and the Antigravity hooks' fixtures and `restructure --self-test`)
is a CI glue fixture, since the tests, the fuzz items and the gates of every run wait for the policy job
and none for the glue; scheduled and dispatched runs
keep `build-scenarios.c qualify` in the policy job. A
merge-queue candidate's run does the same, and its fuzz items fail fast too
(see "The merge queue"). Pushes
to main, the daily run and dispatched runs keep `fail-fast: false` and test
whatever those checks report: their sanitizer rows and fuzz items are main's
coverage, and one detector's failure must not hide what the others find.
The CI glue's fixtures are the exception (#2658): the scripts the evidence,
record and 9700X jobs run, the vector row's draws and the setup re-run's
decisions, against fixtures, plus `build-scenarios.c qualify`, in a job of
their own beside the rows, run in parallel across the runner's CPUs with isolated
temporary directories, which the required aggregate waits for. In the evidence job they held every row back by
about 4 minutes (merge-queue run 43481767714: 236 s of its 246 s, the rows
starting at 298 s), when neither a pull request nor a candidate uses the
9700X; a candidate's pull request has passed the same fixtures.
A pull request runs the glue job only when it changes the glue's inputs
(#5464; `BUSTER_CHANGES_GLUE_PATHS` in `src/buster/tools/ci/changes.c`: the workflows,
`src/buster/tools/ci/`, `src/tests/tools/ci/`, the build files and the few compiler sources the
fixtures build); every candidate runs it, so main never skips it. On PR run
50361712826 it was the critical path, 137 s against 58-87 s for the vector items.
Its fixtures' CPU time, about 400 s on that run, bounds the job on a 4-CPU
runner near 100 s however they are parallelized, so #5464's 70 s target is out
of reach without dropping fixtures. #5464 cut what was repeated instead:
`bench-request.c`'s cases compiled the controller's recipe reader (`bench-run.c`
with `changes.c`) once each, 17 of its report cases alone 63 s of its 109 s on a
4-CPU VM; the fixtures now build it once per controller (`BENCH_READER_CACHE`,
keyed by the sources' SHA-256; unset in the workflows), and the sanitized `bench.c`
builds beside the plain one, 109 s to 62 s alone.
The glue job has a 10-minute limit for the full offline fixture inventory,
including its deliberate timeout tests and cleanup. Every selected fixture
must finish successfully; cancellation or timeout makes qualification fail.

**Job limits bound a dead runner.** When a hosted runner dies, GitHub ends its
job only at the job's `timeout-minutes`, and 5 minutes later: a glue job lost
that way held the queue for 25 minutes and dropped #5911 (#5963). The glue
job's limit is 10 minutes, and that of a drawn job (the vector pool's, the
Wavefront gates', the fuzz items' and `build.yml`'s) is 15 on pull requests and
merge-queue candidates. Other events keep the longer limits, since a dispatched
fuzz item took 12 minutes. From 15 to 22 December 2026 the longest passing glue
job took 5.4 minutes and the longest passing drawn job 6.3; one candidate of
21,000 waited 5 minutes for its runner, and those of its draw may wait for it.
On a runner that lives, a glue fixture that hangs is killed after 6 minutes, or
when the step is 8 minutes old, and one that hasn't started by then isn't run,
so each fails by name and the step has about 90 s left to print every fixture's
log (#5963). A slow checkout takes from that margin: it is no guarantee.
`src/tests/tools/ci/glue-deadline.c` runs the step's own text with short limits.
The collectors (`collect-1` to `collect-4`) keep their 30 minutes: they wait up
to 25 for candidates.
Within a shard, a pull request's or a candidate's runner stops at its first
failing command too (`parallel --fail-fast`, #2703): it starts nothing more and
kills the commands running beside the failure, so the failure ends its job at
once rather than when the shard's last command does.
GitHub has no fail-fast across jobs. A job that cancels the run through the API
was considered (#1195) and dropped for pull requests and the other runs: it
needs a token with `actions: write`, which fork pull requests don't get; on a
pull request, once the policy checks gate the tests, nothing would remain for it
to stop; and on the other runs it would cut the coverage above. A merge-queue
candidate has none of those reasons, and its run is cancelled at its first
failure (#2703; see "The merge queue").

### Stalled checkouts

Now and then a `git fetch` of a checkout hangs: 21 of 20,578 took over 30 s in 228 runs of December 2026, up to 508 s, where the median is
1 s. It is that one connection. The same machines read hundreds of megabytes at full speed right after it. So the workflows whose
jobs a pull request or a candidate waits for set `GIT_HTTP_LOW_SPEED_LIMIT` and `GIT_HTTP_LOW_SPEED_TIME`: git ends a fetch that gets less than
200 kB/s for 10 s, and `actions/checkout` waits 10 to 20 s and fetches again. It gives up after the third time. A machine that is
always so slow couldn't load the 400 MB of the toolchain and the corpora either. `changes --self-test` pins both in each of these workflows.

To check CI edits locally, run the selector's self-test and validate the shell
and workflow syntax; keep Zen 5 performance measurements on
Benchpress.

## Shared row products

The address and memory rows' item 2 once built the checker unit's native object
for its owner, item 1, on a merge group's first attempt; that helper went with
the checker's unit in #5156.

On the first attempt, a vector sanitizer owner, the plain configuration's builder and the drawn linker fuzz item
`fl1` (where its address configuration and optimization 3 apply) can reuse compiler objects
from the nearest passing commit within eight first-parent links. A pull
request's plain builder reads them too, from the first-parent ancestry of its merge with its base, and publishes
none: only a passing merge group's records reach a later candidate or pull request (#4617). Its plain
configuration's other items set the same launcher, which the product's identity covers. Preparation checks each SHA in order
for a completed successful merge-group run in this repository's queue workflow. Each builder starts at its own
checkout and verifies the Git object hash of every intervening commit before following its first parent.
It then verifies the artifact's run, SHA, row, attempt and GitHub archive digest. If there is no passing source
in range, its records are unavailable, or verification fails, the compiler runs locally.
ccache 4.14.4 uses an empty local store and a read-only parent store. It hashes the current preprocessed input
and compiler options, or the bitcode for a native part, with the compiler contents, hosted toolchain digest,
runner image, package versions and build rules. The owner exports only self-contained result records whose
decoded objects match the current build's CMake unit or native-part outputs. The optional parent-object and
diagnostic preservation uploads are non-fatal (`continue-on-error: true`) and bounded to 3 minutes, so a
transient artifact-finalizer outage falls back to a local build or preserves a passing shard's evidence
instead of failing the row. Each row keeps its artifact for one day. The current commit's link, post-link verification and sanitizer tests run on every candidate.

A vector configuration builds its compiler once for its items (#2032, #2033):
its item 1's holder, on a CPU its probe qualified. The x86-64 rows' `compiler`
job, which built a portable row's compiler once for its shards, is gone with the
scalar host (#2924). The test job calls `.github/workflows/hosted-correctness.yml`
for each row; the builder sets its runner up as every item does (the verified
hosted inputs, `setup-hosted.c`, the sanitizer host report, the fatal policy and
detector proofs). The build's settings are the workflow's environment, the same
for the builder and the other items. It then builds and packs the product in
four steps, three of them `src/buster/tools/ci/hosted-product.c`'s:

- `build`: `./build.sh --config Release --jobs "$(nproc)"`, with the build
  step's checks of `build/compiler`, and its path exported. A native row's
  shards run this same command. The pragma oracle and the clang server it also
  built went with the C compile path's tests (#5156).
- `ownership`: the inventory's unity fixture ownership heading. It is the one
  heading that reads the build's tree (Ninja's dependency records) rather than
  the executable, so it runs here, on that tree, through the built executable's
  runner.
- the sanitizer report audit (sanitizer rows): the post-link step and the
  ownership heading run the instrumented executable.
- `pack`: the compiler, the build's compile commands, the product's identity
  and provenance, and the SHA-256 of every file, as a reproducible
  `product.tar.zst`. It keeps the identity and
  provenance beside the archive and exports them as `BUSTER_PRODUCT`, as an
  install does, for a suite on the same runner (a vector configuration's
  item 1).

It publishes the archive as this run's artifact
`vector-product-OOPT-ATTEMPT-CONFIGURATION-SHA256`, kept 7 days, whose name
holds the archive's SHA-256 (`src/buster/tools/ci/vector-draw.c`).

The product's identity is what the build and every item compute with the same
function and compare byte for byte:

- the repository, the run, the commit and its tree, with the tracked files
  unmodified;
- the row;
- the digest of the whole hosted toolchain installation, 2.0 GB (clang, its
  resource directory with the sanitizer runtimes, lld, mold, wild,
  libclang-cpp, LLVM's and clang's archives, CMake and Ninja), which the
  install step reports the time of;
- the baseline runtime's tree (`none`: only the x86-64 plain row had one);
- build.sh's own configuration record, the toolchain identity, the tools on
  PATH and every setting, which `./build.sh configure` writes;
- `print-compile-flags`, `print-sanitizer-flags` and `print-sources`;
- the target's flags (`print-host-flags`) and its predefined macros with
  `isa.h`, which must take them (it refuses a target without every
  AVX-512 feature it names, #2924);
- for the vector target, the row's probe's answers on the runner, every
  feature `yes`;
- `ldd`'s resolution of each executable.

Its provenance is reported but not compared: the runner, its CPU and kernel;
its image, glibc and the versions of the system packages the build reads; and
the ownership check's result. Runner images can differ between a row's jobs, as
they could between its shards when each built its own compiler, so a shard
reports where the image, glibc or packages differ from its own.

A configuration's other items build nothing. After the usual setup, sanitizer
probes and host report, they wait for its product (`vector-draw.c product`),
fail without one, download the artifact by its name, and
`hosted-product.c install` checks it. The wait ends only when
`download-artifact`'s own lookup, the Results service's `ListArtifacts` by
name (the runtime helper's `find`), serves the product, polled every 2 s for at
most 3 minutes, not when the run's listing first names it: on 2026-11-22 the
listing named a finalized product about a second before the lookup served it,
and the download, which asks once, failed "Artifact not found" (#3301). Downloads
through `.github/actions/download-artifact-retry` (shared across products,
verdicts, hosted handoffs and reports, #4537) retry transient transport errors
after 10 s and 30 s into an emptied directory before failing the step.
The install then checks:

1. the archive's SHA-256 against the one its name holds;
2. that it holds only directories and regular files under `product/`;
3. exactly the files it lists, each with its hash;
4. the identity, which a difference fails, printed;
5. the build's image, glibc and packages, whose differences are a notice;
6. the compiler, run once.

Only then does it install them where `build` puts them:
`build/compiler`, in the checkout's `build/` where the compiler finds its
headers, and `build/compile_commands.json`. It exports the same variables as `build`, and
`BUSTER_PRODUCT`. On such a shard the inventory's ownership heading checks that
the product records its pass and exits 77 (skipped); every other command runs
as before. `check-call-graph`'s `./build.sh` call configures the tree and
builds the IR it checks, which no product replaces.

Products stay in their run. No cache holds one. An item downloads only
from its own run (no `run-id` or token), by the name and SHA-256 that its
configuration's builder published, and the identity binds the product to the repository,
run, commit and tree. A pull request's run builds and tests its own products, a
merge-queue candidate or a dispatch builds its own, and no run can use
another's. The
selector's row policy (`changes_row_policy`) pins this with counterexamples.

A failed build, or a builder that ends without publishing, fails its
configuration's other items (see "The vector row"). A missing (expired),
truncated or altered archive, a partial extraction or a mismatched configuration
fails the item and says why: nothing rebuilds or refetches by itself.
`src/tests/tools/ci/hosted-product.c`, which the CI glue job runs (the x86-64 rows' build
job did before #2924), checks each of these refusals and the inventory's skip
on a fake checkout, toolchain and build.

Native rows keep their per-shard builds: each hosted CPU selects its own path.
The vector row's explicit target makes each configuration's builds one, so
each configuration shares one product. Reuse across revisions (a change to
fixture data alone) is a separate extension (#2032's discussion).

## The vector row

The [hosted host-path coverage map](hosted-coverage.md) connects the rows to
representative inventory tests and records what their evidence does not cover.

Hosted `native` rows ran the vector path at random: 62 of 105 sampled jobs did
(59%; 41% in the busiest hours). The others drew a Zen 3 EPYC 7763, or an EPYC
9V74 VM with AVX-512 masked, and ran scalar, so a defect only the vector path
has failed some runs and not others (#2033's review). The owner's decision D3
(2026-11-10) replaces that row with a deterministic vector row, with **no
emulation**: the workflow starts hosted jobs until enough of them draw a CPU
that runs the vector path.

**Scope.** The row's configurations are its sanitizers, each with 1 item
since #5464 (4 before), which one pool of draws holds:

- A pull request, and the `plain` scope (nightly backlog runs and admitted
  snapshot runs): the plain configuration alone (`none`, item `n1`).
- The runs that run the sanitizer rows (merge-queue candidates, full
  dispatches, the nightly snapshot's deferred run): the plain and the three
  sanitizer configurations (`none address thread memory`, 4 items).

Until #5464 the `native` plain row ran beside it outside pull requests, and
was the plain scope's only row; the vector plain configuration's verdict now
stands for it in `src/buster/tools/ci/nightly.c`'s plain verdict and the merge queue's
coverage (see "The native row").

The test job's matrix is that one row: one call of the row workflow, whose
`sanitizer` lists the configurations (`BUSTER_VECTOR_CONFIGURATIONS`).

**The native row** (#2924; out of the matrix since #5464, which kept the row
workflow's `native` capability, its costs table and the readers of its
historical verdicts). Once the host requires AVX-512, a `-march=native`
build can't run on a hosted CPU without it, so the native plain row draws its
runners as the vector row does (the owner's choice on 2026-11-17): the same
probe, items `n1` to `n4` (the `none` configuration), 3 candidates per item in
the first draw, collectors and a verdict. It differs in two ways. Each of its
items builds its own compiler for the CPU it drew, as its shards did, so it
has no shared product (`vector-draw.c take` makes no native item a builder,
and its evidence records the compiler it built). Its artifacts are named
by the row (`native-OOPT-ATTEMPT-...`, the vector row's `vector-OOPT-...`), so
the two rows' draws in one run never meet. Until #5156 its items alone also ran
the C compile path's oracle commands with `--differential` (#2071). Its verdict job, `Tests on Ubuntu
26.04 (native, none, O3) / Vector row verdict (Clang 23, none, O3)`, is the
native row's credit: `src/buster/tools/ci/nightly.c`'s plain verdict still reads it in
older runs, as it reads their native shards, and reads the vector row's
verdicts in newer ones: the plain-scope row's `(vector, none, O3)` verdict, or,
in a full run, the pool's verdict, whose success covers the plain configuration
(its failure may be a sanitizer's, so it proves nothing of plain). The merge
queue's coverage no longer requires a native verdict.

**Drawn AVX-512 jobs** (#2924). Every other hosted job that builds the compiler
for its runner's CPU, or runs code built for it, draws its runner the same way,
through one reusable workflow, `.github/workflows/drawn.yml`, whose `row` input
names the job: `regressions` (`build.yml`'s build regressions, which run the
compiler; three items, `r1` to `r3`, each running its shard of
`build_regression.c`'s checks, #4618), `fuzz` (`9700x.yml`'s two fuzzer items:
`fl1`, the expanded linker entry with its override and crash-replay proof in one
compiler tree, and `fw1`, the Wavefront C17 fuzzer built and run with clang for
the explicit vector target; both have planted crash-replay proofs; see
"In-process coverage-guided fuzzing"), and `wavefront` (`9700x.yml`'s Wavefront
gate items, #5466, #5467: `w1` to `w3`, which share `wf_gates`' fifteen gates
(#5966), and `m1` and
`t1`, its MemorySanitizer and ThreadSanitizer gates where the caller's
`configurations` adds them; see "Wavefront gates on hosted runners").
The `bootstrap`, `tier1-problem` and `sqlite-full` rows went with the C compile
path (#5156). The row is a
row of `vector-draw.c`'s table (`BUSTER_DRAW_ROW`), which gives its
configuration and items; its artifacts, REST ledgers and job names are the
row's (`fuzz-ATTEMPT-...`, `Vector draw 1, candidate 2 (fuzz)`), so they never
meet a hosted row's or another job's. The draws are the rows': 3 candidates per
item first (the regressions' 9 for its three items, the fuzz row's 6 for its
two, the wavefront row's 15 for its five on sanitizer runs or 9 for `w1` to `w3`
on a pull request or the plain scope),
then 4, 5 and 5 per item while one is missing, a collector each, and a verdict,
`Vector row verdict (ROW)`, which is the job's credit. Each job's own settings
(the fuzz items' `address` for the explicit vector target and optimization 3,
each linker campaign's entry its build step's) are set once the item is taken,
its steps run only for the candidate that holds it, and its evidence is the
probe's CPU and its steps' pass, with no product or kernels' run. A job without
a qualifying CPU after the last draw fails as incomplete, where before #2924
the self-host bootstrap skipped itself on such a runner and passed. The fuzz
items never run on a pull request, so their draws first run in a merge-queue
candidate or the nightly; the wavefront row runs `w1` to `w3` on a pull request and the
whole row on a merge-queue candidate and the full scope; the build regressions
run on the pull requests whose paths their workflow lists, which include
`drawn.yml`, the draw's script and its probe.

**The target.** `BUSTER_HOST_ARCH=vector` builds `-march=x86-64-v4 -maes
-mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg
-mavx512vnni -mtune=znver5`, exactly `isa.h`'s predicate, never `-march=native` or
`-march=znver5`. `BUSTER_HOST_ARCH=znver5` builds the same flags (#5827), so the row runs what ships;
configuring fails for a target `isa.h` refuses
(`cmake/BusterSettings.cmake`; since #2924, every target without its features). `./build.sh print-host-flags` prints the host
target, which the inventory's commands that compile for the build's host
(`src/buster/tools/ci/correctness.tests`) pass to clang and to the compiler, for every
row. The probe is
built with the feature flags alone, since the image's `cc` may not know the
tuning. The 9700X still runs native correctness of the measured
build in the nightly window.

**Items.** An item is a configuration's initial and its shard: `m2` was
memory's shard 2 of its 4. Since #5464 each configuration has one item,
`BUSTER_VECTOR_ITEMS: 'm1 t1 a1 n1'`, and a first draw of 3 candidates per item
(3 for a pull request's `none`, 12 for the pool); the rest of this paragraph is
the 4-item design's record. `BUSTER_VECTOR_ITEMS` listed all 16 the costliest
first, which is the order the collectors assign them in, across the
configurations: memory's, address's, thread's, then the plain one's, each
configuration's item 1 first. `costs plan` over each configuration's table
gives its longest shard of 4 (564, 439, 638 and 447 s by the tables of #2033's
first full run, 43027989712), and its build adds to each item (506, 618, 204
and 153 s there): item 1 also builds the configuration's product and runs its
once-only steps. The pool is one call of the row workflow,
so the four configurations share its draws: at a 41% rate, a first draw of 48
candidates for 16 items falls short in 10.9% of runs, where four rows' draws of
12 for 4 items each would leave at least one short in 60%.

**Draws** (`.github/workflows/hosted-correctness.yml`, `draw-1` to `draw-4`, and
`src/buster/tools/ci/vector-draw.c`). A hosted VM belongs to the job it runs, so the
candidate that probes is the one that works. Each draw starts generic
candidates, which run the shards' own steps (`*row-steps`), each step gated on
the item the candidate holds:

1. **Probe**, before the checkout but the draw's own (the script and the
   probe, by a sparse checkout of this commit): `src/buster/tools/ci/vector-probe.c`,
   built by `vector-draw.c probe` with the image's `cc` and the target's
   flags, whose `#if` is the predicate itself, asks
   `__builtin_cpu_supports` for `x86-64-v4` and each predicate feature. It
   reads what the OS enables too, so a VM that masks AVX-512 fails it, whatever
   its model. A probe that stops (a CPU without AVX2 may meet an instruction
   the flags let it use) doesn't qualify either. Its record: the level, the
   candidate, the runner, the CPU model, the verdict and the missing features.
   An ISA-qualified candidate also runs `vector-probe --speed`: three fixed
   amounts of dependent integer work, timed with `CLOCK_MONOTONIC`, with their
   median, all three samples and checksum in the record. The probe checks a
   two-second deadline between small blocks of work; the shell stops it after
   three seconds (and kills it one second later if necessary). A timing failure
   means an unknown speed, never an ISA failure. The no-argument probe that
   product installation repeats still prints only its feature answers.
2. **Publish**: every candidate uploads its record as
   `vector-OOPT-ATTEMPT-probe-LEVEL-CANDIDATE-yesK-tN|no`, with model class K
   and median nanoseconds N. An unavailable measurement uses `yesK`; the
   older `yes` and `yesK` records remain accepted.
3. **Take or redraw**: a qualifying candidate waits for its draw's assignment
   and takes the item it names: its configuration (`BUSTER_SANITIZER`), its
   shard (`BUSTER_SHARD`) of its configuration's items (`BUSTER_VECTOR_SHARDS`)
   and whether it builds (`BUSTER_VECTOR_BUILDER`, item 1), which a step checks
   before setting the configuration's linker as the workflow's environment
   gives a row of that sanitizer. The take prints
   `Vector item ITEM: SANITIZER, shard K of N`, which `src/buster/tools/ci/costs.c` reads
   for the row of the candidate's log. The candidate then gets its compiler
   (below) and runs its shard as any shard does, after the confirmation below.
   A candidate without an item ends within seconds, successfully, as a redraw,
   so that rerunning the failed jobs reruns only real failures. Every candidate
   uploads its record with its decision (`-draw-LEVEL-CANDIDATE`).

**The claim is a rendezvous by rank**, the design's fallback. Its first
candidate was artifact-name uniqueness: GitHub refuses an upload under a name
the run already has, and the candidates would have claimed an item by
uploading its name. The race fixture (below) disproved it on 2026-11-11 (run
42993863311): when 16 jobs uploaded one name within the same second, all 16
uploads succeeded, in each of 4 rounds, and the run held 16 artifacts by that
name. So no candidate claims anything. Each draw's **collector**
(`collect-1` to `collect-4`, one per draw: the pilot had none for the last
draw, whose candidates would have waited 30 minutes for nothing) starts with
its draw and polls the run's artifacts every 15 s through the same-run Results
service used by `upload-artifact` and `download-artifact`. These lookups use the
job's artifact runtime token and consume no repository REST requests (#2309).
On the first attempt, a qualified first-draw candidate also checks for its assignment five seconds into
each of the first two 15-second intervals. A failed listing ends those extra checks and doubles the
normal pause, up to 60 s. A small local Node action,
`.github/actions/vector-runtime`, runs the existing shell with the runtime
credentials that GitHub supplies to JavaScript actions. It installs no npm
packages, writes no token to files or workflow outputs, and has no REST
fallback. The script and action come from the triggering commit through a
sparse git checkout. The collector waits until as many candidates qualified as items are
missing, or every candidate has published its verdict or ended, at most 25
minutes. Only when the artifacts cannot decide does it read one optional jobs
snapshot, within the page allowance below. Then it assigns: the qualifying candidates get the missing items,
the costliest first (`BUSTER_VECTOR_ITEMS`). A candidate's verdict carries its
CPU's speed class (`-yesK`, `vector_speed`, #2658): 1 for an EPYC 9V45, 2 for an EPYC 9V74 or a Xeon 6973P-C (which
built the MSan product in 510 s against a 9V45's 348-439 s), 3 for any other. In candidate 46311997032's sanitizer pool 30 of 48 candidates qualified (7 9V45s, 14 9V74s, 8 8573Cs and an
8370C), and by number alone the 16 items took 4 8573Cs and the 8370C while 2 9V45s and 8 9V74s went unused. One
model name can also conceal a degraded runner: candidate 46344192874's 9V45
MSan builder took 45.7 minutes (#2658). The collector therefore applies the
short speed measurement before the model preference:

- Medians at most twice the fastest valid median in this draw rank first.
- Medians greater than twice that baseline rank after them.
- Unknown or malformed times rank last. They still qualify, as do slow
  runners; neither causes another draw when enough CPUs already qualified.

Each group keeps the existing model-class and numeric-candidate ordering.
The arithmetic loop only detects conspicuous current CPU degradation; it
does not replace the compiler measurements behind the model classes or
predict four-CPU build throughput. The collector does not wait for additional
candidates to finish their probes once it can assign every missing item.
Only this row, attempt and draw contribute to its baseline. Valid times are
canonical positive integers no greater than the probe's two-second deadline;
duplicate artifacts count once and contradictory times become unknown. The
assignment record includes the baseline and each candidate's classification.
When every time is unknown, the original class/number ordering applies.

One job decides, and it uploads the decision once, as an artifact whose name holds
it: `-assign-LEVEL-ITEMxCANDIDATE...`. Nothing can take an item twice. It never
waits for an item's tests. The next draw starts candidates for the items still
missing alone: 3 per item in the first draw (12 on a pull request, 48 for the
four configurations; the collector refuses fewer), then 4, 5 and 5 per missing
item. With draws independent, as #2033's 24 runs measured, a binomial model
gives, for a pull request's 4 items:

| Rate of qualifying CPUs | Runs needing a 2nd draw | a 3rd | a 4th | Still short after 4 |
| --- | ---: | ---: | ---: | ---: |
| 41% (busiest hours) | 20.5% | 2.3% | 0.16% | 0.011% |
| 59% (sampled mean) | 1.8% | 0.045% | 0.0005% | ~0 |

and, by the same model, for the pool's 16 items:

| Rate of qualifying CPUs | Runs needing a 2nd draw | a 3rd | a 4th | Still short after 4 |
| --- | ---: | ---: | ---: | ---: |
| 41% (busiest hours) | 10.9% | 1.05% | 0.072% | 0.005% |
| 59% (sampled mean) | 0.0094% | 0.0002% | ~0 | ~0 |

**One product per configuration** (#2032). The build is checked by running the
executable, so it needs a qualifying CPU too. The holder of
a configuration's item 1 builds it (`hosted-product.c build`), checks unity
fixture ownership on the build's tree, rejects any sanitizer report so far,
packs it with its identity (`hosted-product.c pack`) and publishes it as
`vector-product-OOPT-ATTEMPT-CONFIGURATION-SHA256`, kept 7 days, before its own
suite. The configuration's other items build nothing. After their own setup
(the checkout, the hosted toolchain, the detectors' proofs, the corpus) they
wait for it (`vector-draw.c product`, polling every 4 s — cut from 30 s to 10 s in #2658
and then to 4 s, with first-draw `assign` and `take` using progressive 3, 3, 5, 5, 10 s
early polls before reverting to the steady cadence — since waiting after publication sits on
the run's longest path, and backing off as the draws do), in the attempt its holder last ran in (in a rerun of the failed
jobs that didn't rerun the holder, the latest earlier attempt's: the API lists
such a job with the rerun's number, #2276), download it by that name and
install it by the SHA-256 the
name holds (`hosted-product.c install`), as a portable row's shard does. Every
item's suite, item 1's too, skips the inventory's ownership heading on the
product's record of its pass (`BUSTER_PRODUCT`, which the install exports, and
the pack, for item 1, whose tree the identity's `./build.sh configure` leaves
out of date: a check there failed in #2033's first full run). An
explicit target is shared only where it runs: `hosted-product.c` packs or
installs a vector product only where the row's probe (`BUSTER_VECTOR_PROBE`),
run again, passes, and the identity holds the target's flags
(`./build.sh print-host-flags`), `isa.h`'s macros with them and the
probe's answers, every feature `yes`. An item fails, never builds, when no candidate
can hold item 1 any more (the last draw assigned it to none), when item 1's
holder ended without publishing, when its attempt has two products, or after
90 minutes. Products stay in their run, as the portable rows' do: no cache,
and a download by name from the run alone.

After its publication step, the builder always uploads
`vector-OOPT-ATTEMPT-builder-CONFIGURATION-ended`, including after setup,
build or upload failure. A waiting item checks the product first, then this
marker; no product plus a marker fails promptly. One optional jobs snapshot
also detects a builder that already ended without its marker. If the runner
disappears after that snapshot and cannot publish the marker, the existing
90-minute product deadline applies. Jobs are never polled repeatedly.

### Vector REST budget (#2309)

The first attempt of a PR's four-item vector row makes at most **16 charged
REST requests**, regardless of how many artifact polls or candidates run:

| Caller | Maximum charged REST requests |
| --- | ---: |
| Four collectors, one optional jobs snapshot each, at most two pages | 8 |
| Three product consumers, one optional jobs snapshot each, at most two pages | 6 |
| Before/after quota observations, collector 1 and the verdict | 2 |
| Candidate assignment waits and artifact/product listings | 0 |
| **Total** | **16** |

Thirty such PR attempts per hour use at most **480** requests. Against the
conservative 1,000-request hourly budget in #2309, that leaves 520 for other
workflows; a token with a larger live limit has more room. This is the vector
row's bound, not a promise about unrelated workflows' consumption.
Since #5464 every configuration's one item is its own builder, so no item
consumes another's product: the vector pool's first-attempt bound is 10 (34 was
the sixteen-item design's, and the bounds above are its upper limits). The
native row (#2924), which ran outside pull requests, had no product consumers:
its four collectors and two quota samples make at most 10. A drawn AVX-512 job
(`drawn.yml`) has none either: at most 10 for a job with one item a
configuration, 12 for two, the fuzz row's `fl1` and `fw1` (#5468; one item was
10, #4616), and 14 for three, the wavefront row's `w1` to `w3` (#5966) and the build
regressions' three shards (#4618). So a pull request that runs the wavefront row
and the build regressions beside its vector row adds at most 28 (14 + 14), and
a merge-queue candidate runs at most 10 for the vector pool, 14 for the
wavefront row, 12 for the fuzz row and 14 for the build regressions: 50
requests for the draws (74 with the sixteen-item pool's 34 as an upper bound:
34 + 14 + 12 + 14).
The optional first-parent object handoff adds at most nine on the first attempt, bringing the candidate total
to 59 (83 with that pool bound). Preparation looks up one completed queue run and up to four named row artifacts. Each eligible
builder (the four vector configurations and the `fl1` fuzz item) downloads one archive at most. A pull request's adds three: one queue run, the plain row's
artifact and its builder's download. A miss takes the cold build path without polling. Job lists larger than their allowance remain unknown; they do not
extend the budget or permit a partial list to establish that a job is absent.

Failed-job and full reruns need additional job identity reads: the jobs API
labels carried-over jobs with the new attempt number, so their start time
must be compared with `run_started_at`. Each rerun command has at most six
requests, including failed requests and pages; collector 1 gets one extra
for the initial observation. The product resolves its builder's attempt once
per holder, then waits through the artifact service. An unavailable,
ambiguous or incomplete identity fails closed. A rerun is not covered by
the fresh-PR 16-request bound; its own count is reported separately.

Every REST call reads `X-RateLimit-Remaining` and `X-RateLimit-Reset` and
refuses another request while the observed remaining quota is at or below
100 and the reset has not arrived. Missing or malformed headers stop further
reads in that command. Optional first-attempt status reads can stop while
artifact progress continues; required rerun identity reads cannot be replaced
by a guess. The Results-service client has one 20-second request timeout and
no internal retries; the shell owns its bounded exponential back-off.

Each command keeps a TSV request ledger outside shell subshells, so requests
inside command substitutions and pipelines still count. The candidate and
collector always upload those ledgers as
`vector-OOPT-ATTEMPT-rest-draw-LEVEL-CANDIDATE` and
`vector-OOPT-ATTEMPT-rest-collect-LEVEL`. The verdict totals this attempt's
ledgers, checks that completed draw/assignment records have ledgers, enforces
the first-attempt ceiling and reports the before/after header observations.
A ledger is its job's last upload, and the verdict job starts as the last job
ends, sooner than the run's listing names what that job uploaded: on
2026-11-24 a merge-queue verdict's download listed 31 of the fuzz row's 32
records, all but the last candidate's ledger, and failed. So before its
download the verdict job waits (`vector-draw.c settle`, through the runtime
action, listing every 2 s for at most 180 s) until the listing names every
ledger the verdict requires of the records it lists; past that it warns, and
the verdict fails what is still missing.
The local request count is exact; the header delta includes other workflows
sharing the token. If the quota window changed, it reports both observations
without claiming a comparable delta.

Artifact inventories preserve every attempt and duplicate name. An invalid
or incomplete listing is never an empty inventory: collectors cannot assign
without a successful complete listing and every earlier draw's assignment.
The runtime client conservatively refuses 1,000 or more artifacts instead of
assuming completeness across many reruns; this is our safeguard, not a
documented Results-service truncation limit. A fresh workflow run clears that
condition. The exact upstream protocol references are pinned in the action's
source header; no third-party implementation is vendored.

Passing assignments through job outputs would require a different rendezvous:
a candidate must keep its qualifying VM while the collector decides, so making
it depend on that collector would create a dependency cycle. Splitting probe
and execution into different jobs would lose the CPU qualification. The
runtime artifact rendezvous retains the current assignment and product
contract while removing REST polling.

The trade-off is latency against one tested binary. Outside the address and memory checker handoff, a waiting item's runner
is idle while item 1 builds, as long as it would have taken to build its own;
it then spends the pack, the upload, a poll and the install (about 20 s in the
portable rows: 8 s of ownership check, 3 s of pack, 2 s of upload, 2 s of
download and 4 s of install) before its suite. So sharing saves no
runner-minutes and costs each waiting item about half a minute, against four
builds that each test their own binary.

**Evidence and verdict.** Before its suite, an item's candidate confirms that
`isa.h` takes the build's target and runs the vector kernel check
(`src/buster/tools/ci/vector-kernels.c`): `test-link`'s checks of the link
representation, whose programs' objects the vector import reads (the vector
encoder encoded them until #5396 deleted it), which must pass on
this CPU (`test-x86-encoder` until #5383 deleted it; until #5156 deleted the
lexer, `benchmark-lexer` on `x86_64_encoder.c`).
Once every step passed, it uploads its evidence
(`-evidence-ITEM`): the probe's verdict and CPU, its decision, the target,
`host-vector 1` (`isa.h` took it), the kernels' run, its item and configuration, the
product it built (item 1) or installed, with its SHA-256, and the suite's pass.
The `verdict` job (`vector-draw.c verdict`) requires exactly one passing
qualified execution of each item by the candidate its assignment names, item 1
with the product it built and the others with one they installed. Its summary
lists every candidate's CPU and decision and every item's configuration,
runner and product. An item no candidate held fails it as **incomplete: no
qualifying CPU drawn**, which is not a test failure; an item whose run failed
fails as such (its candidate's job failed too).

**Attempts and reruns.** Every record and product carries the run attempt.
Rerunning all jobs draws and assigns every item afresh, and every item 1
builds again. Rerunning the failed jobs reruns no collector, so the earlier
attempt's assignments stand: an item's candidate reruns it on a new runner, and
if that runner doesn't qualify, the job fails, saying that no test failed and
to rerun the failed jobs again. A rerun item installs the product its
configuration's item 1 last published: the earlier attempt's when item 1
passed, or the new one when item 1 reruns too. After an incomplete verdict the
draws all passed: re-run all jobs to draw again.

**Permissions and the race fixture.** Nothing needs write access: every record
is the run's own artifact, which a fork's pull request can upload too.
`.github/workflows/vector-claim-race.yml`, on pull requests that change the
draws (the row workflow, `src/buster/tools/ci/vector-draw.c`, the runtime action or its
fixtures) or the race fixture and on
dispatch, runs 16 racers, each on its own runner, as one draw's candidates at
one instant, through the same script: about half qualify (by a hash of the
racer and the run), the collector assigns the 4 items of its one configuration
(`race`: `r1` to `r4`), and the judge requires
each assigned item taken by exactly the racer its assignment names, only by a
qualifying racer, no racer taking two, and min(4, qualifying racers) items
assigned (`src/buster/tools/ci/claim-race.c`, which checks itself on made-up races first). Its control round uploads one name from every racer
at once and reports how many succeeded. The C fixture `src/tests/tools/ci/vector-draw.c` tests the tool's
collector, candidates (reruns among them), a pool's order, the product waits
(an earlier attempt's product, a rerun builder's, a builder that ended without
one, an item 1 no draw can assign), request budgets, quota guards, back-off,
the verdict's wait for the listing and the verdict against fake runtime and
REST services. The PR's `evidence` job
runs it and `node src/tests/tools/ci/vector-runtime.cjs`, which verifies the runtime
wire contract, duplicate/all-attempt semantics, malformed responses,
completeness bound, secret-safe errors and shell action hand-off.
The C fixture `src/tests/tools/ci/hosted-product.c` tests a vector
product's install on a qualifying runner and its refusals.

## CI latency baseline

The hosted-only `CI latency report` workflow runs at 08:37 Europe/Madrid and
on manual dispatch. Its collector, `src/buster/tools/ci/timings-worker.c`, reads Actions
metadata; `src/buster/tools/ci/timings.c --accounting` owns phase classification, interval
accounting and statistics. It covers the integration workflow's PR, queue,
historical main-push, scheduled and dispatched runs, plus the build,
preparation, nightly coordinator and reporting workflows. Reusable
workflow jobs, including hosted setup, correctness, fuzz and vector draws,
are included through their calling run's jobs.

### Samples, attempts and missing evidence

The default is the latest 10 runs per workflow/event. The primary workflow is
queried separately by event so a nightly backlog burst cannot hide PR and
queue samples. An optional UTC split queries both before and after windows;
the cohort follows the run's original creation time, including on retries.
Every sample's filters, counts and limits are recorded. These bounded samples
are not an exhaustive account utilization window or an arrival-rate survey.

The collector includes every conclusion and unfinished runs. It reads
attempt metadata and completely paginates each collected attempt's jobs;
stable IDs prevent a repeated page from adding resource use twice. The
default bounds are 16 attempts per run, 600 API requests, 600 seconds of
collection and 24 selected CPU/lock log reads. Each API request has a
30-second timeout and at most two tries. Runs are expanded sample by sample:
the newest run of every workflow/event/window cohort, then each cohort's
second newest, and so on, so an exhausted budget leaves every cohort partly
read rather than one cohort unread (#5150). An unavailable response or exhausted
budget leaves explicit missing evidence and available observations in the
report. The workflow publishes any available summary even if collection
fails.

API reads span the collection period. The recorded snapshot bounds unfinished
intervals; it is not an atomic snapshot of every run and account setting.

Raw API JSON, filtered CPU/lock evidence, `facts.tsv`, `run-links.tsv`,
request receipts, collection settings and the summary are retained as
14-day artifacts. Full job logs are not retained by this collector.
Unknown observations remain distinct from measured zero; a failed API read
does not imply an empty run, no work, or a deleted branch. A malformed,
duplicate or over-capacity facts stream fails the C reader rather than
silently changing its sample.

### Phase accounting

Every allocated job's observed execution interval is partitioned once.
Durations of failed and cancelled steps still count. Skipped steps and
unallocated jobs do not consume reported execution, even when GitHub supplies
placeholder timestamps.

| Phase | Evidence |
| --- | --- |
| Setup/build | Recorded checkout, input acquisition, installation, product handoff and build steps. No native-test endpoint is required. |
| Correctness | Test, verification, sanitizer and fuzz steps identified by the current step-name catalogue. |
| Measurement | `Benchmark`, `Measure`, `Attribute`, `Compare`, `Time`, `Profile`, `Gauge` and the Zen 5 reproduction steps, irrespective of success. |
| Uploads/reporting | Artifact publication, preserved diagnostics and evidence/report steps. |
| Other overhead | Recognized runner setup/cleanup, orchestration and coordination steps. |
| Lock wait | The runner hook's own start-to-acquisition markers, clipped to the job interval. |
| Unclassified | Unrecognized step names, gaps and missing step timestamps. |
| Overlap | Simultaneous recorded step spans, counted once in a separate bucket. |

Classification has step-level precision. A mixed build-and-qualification step
stays in one bucket; it does not expose internal build/test boundaries.

The phase sum reconciles to job execution; concurrent jobs add runner-seconds
because they occupy different runners. For a run's wall-time view, the tool
also forms the union of its allocated job intervals across attempts.
Completion-proxy wall time equals that union plus time outside execution
when all required intervals are known. That remainder can contain dependency
waits, admission and retry gaps; it is not all runner queueing.

A running job contributes elapsed occupation only through the recorded
snapshot, explicitly as a lower bound. Missing endpoints can leave only
the union of known step spans, also a lower bound. Available totals reconcile
without making the missing part disappear: incomplete jobs, step lists,
step intervals and attempts retain separate counts.

The self-hosted runner hooks emit `job-started.sh`, `this job has the
machine` and `gave the machine back` markers. Their timestamps produce
lock wait and lock hold. Hold overlaps the setup, test and measurement phases
and is never added to their sum. An absent acquisition/release is unknown.
Whole-second normalization and the hooks' own small overhead limit their
precision.

### Feedback, completion and demand

The report keeps workflow, event and before/after cohort separate, and shows
latest outcomes alongside available-duration p50/p95 and known/total sample
counts. It does not present successful-run percentiles as all-run latency.

First useful feedback means the first observed completed correctness or
measurement step, or an actionable failure. Successful checkout/setup alone
does not qualify. Completion uses the last allocated job's completion in a
fully observed terminal latest attempt: this is a **job-completion proxy**,
not GitHub's mutable `updated_at`. A missing endpoint remains unknown.
Job queue wait is creation-to-start for an allocated job; it excludes
dependencies before job creation and time waiting to enter the merge queue.

The longest observed job and last completing job are linked separately as
critical-path indicators. Neither alone reconstructs the workflow's causal
dependency path. All collected attempts contribute runner-minutes; retries
are a separately reported subset, not an extra addition. Per-head-SHA and
per-observed-merge ratios retain their sampled denominators. Different source
revisions, workflow changes, CPU mixes and missing-data rates can confound a
before/after comparison; the report itself does not establish a speedup.

Runner labels and explicit CPU-model log lines form separate report
dimensions. An Ubuntu label does not identify a processor. An absent or
unread CPU probe remains unknown, as does an unobserved runner class.

### Queue fate and finite capacity

A candidate is `merged` when its exact SHA is on main. It is `invalidated`
only when that SHA is observed not on main and its queue branch was deleted
or moved; a matching branch remains `live`. Failed reads leave `unknown`.
Test outcome and fate are independent. Discarded candidate work, failed
validation and retries remain visible without asserting that every unmerged
success was rebuilt after a failure. A cancelled older PR with a newer
same-PR/workflow observation is possible supersession, not proof of the
cancellation's cause.

The account-wide configured hosted concurrency is an explicit input with a
dated administrative source. It defaults to **unknown**. Published plan
defaults, this repository's observed peak and the older approximately 360-slot
estimate do not establish the account's actual limit. An administrator can
read the maximum in Settings → Actions → Runners → GitHub-hosted runners →
All jobs usage ([GitHub's guide](https://docs.github.com/en/actions/how-tos/manage-runners/github-hosted-runners/view-current-jobs)).
Class-specific limits and other repositories' demand also matter
([Actions limits](https://docs.github.com/en/actions/reference/limits)).

The [30 November 2026 capacity record](https://github.com/buster14a/buster-performance/blob/e31d9385af33229e3825948e61dd20654717896c/docs/measurements/2026-11-17-ci-accounting-2034/hosted-capacity-2026-11-30.md)
supplies the maintainer's dated usage reading: **16 active jobs / 360 shared
hosted slots**. Its busiest sampled hour created 24 queue candidates, whose
complete lifetimes reached 330 simultaneous hosted jobs. The observed
candidate completion proxy was 25m18s at p50 and 30m31s at p95. This establishes
the observed limit and demand for that cohort; it does not reserve the other
30 slots or establish class-specific limits or sustained account headroom.

For available eligible slots `C`, mean hosted runner-minutes per candidate
`W`, mean candidate completion minutes `T`, and at most `K` candidates in
flight, a necessary throughput ceiling is
`min(60*C/W, 60*K/T)` candidates/hour. The report supplies measured
coefficients only from complete observations. This ceiling needs headroom
for bursts and other demand; failed, invalidated and repeated work also
reduce useful merges per hour. The all-queue-work/observed-merges ratio
exposes that cost without inventing a failure rate.

Keep the existing integration limit bounded while the actual capacity or
representative cohorts remain unknown. Choose shard fan-out jointly with
account headroom and feedback latency; admit optional preparations only
within the residual budget using existing controls. A workflow's
`max-parallel` does not reserve account capacity. The report does not change
admission, coverage, cancellation, coalescing or the merge-queue ruleset.

Main backlog age comes from the latest dated
[existing nightly ledger report](https://github.com/buster14a/buster-performance/tree/nightly-ledger/nightly/reports),
owned by [#1439](https://github.com/buster14a/buster/issues/1439).
The collector preserves its reported carried-over/oldest-age and capacity
lines with that report's date and source, or explicitly says they are
unavailable. It does not create another ledger or advance an old report's
age as though it were a fresh observation.

### Running, comparing and replaying

Run the network-free C and API-boundary regressions with:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/timings.c -o /tmp/timings-test && /tmp/timings-test
```

The dispatch form accepts `split_at`, `run_limit`, `hosted_capacity`
and `capacity_source`. Scheduled reports can take the last two from
repository variables `CI_TIMINGS_HOSTED_CAPACITY` and
`CI_TIMINGS_CAPACITY_SOURCE`. Supply both together, with the source's
observation date; omitted inputs still report capacity as unknown. The dated
record above supplies an administrative source for 360 slots. These are
reporting inputs, not scheduling controls.

```sh
GITHUB_REPOSITORY=buster14a/buster \
CI_TIMINGS_SPLIT_AT=2026-11-17T00:00:00Z \
CI_TIMINGS_SINCE=2026-11-15T00:00:00Z \
CI_TIMINGS_UNTIL=2026-11-18T00:00:00Z \
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/timings-worker.c -o /tmp/timings-worker && /tmp/timings-worker build/ci-accounting

GITHUB_REPOSITORY=buster14a/buster \
CI_TIMINGS_REPLAY=build/ci-accounting \
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/timings-worker.c -o /tmp/timings-worker && /tmp/timings-worker build/ci-accounting-replay
```

Replay uses saved JSON and filtered log evidence without network calls;
its source and output directories must differ. Collection settings are
inherited unless explicitly overridden. Other bounded controls are
`CI_TIMINGS_LOG_LIMIT`, `CI_TIMINGS_MAX_REQUESTS`,
`CI_TIMINGS_MAX_SECONDS`, `CI_TIMINGS_ATTEMPT_LIMIT` and the allowlisted
`CI_TIMINGS_WORKFLOWS`. `CI_TIMINGS_NOW` pins the snapshot for fixtures.
A dispatch sets the same bounds through the `since`, `until`,
`max_requests`, `max_seconds` and `workflows` inputs; the report job's
70-minute timeout stays above the 3600-second time ceiling.
Changing a bound can expose missing saved responses during replay; those
remain unknown. Preserve raw live evidence in `buster-performance`, not
this repository's retired `docs/measurements` path.

The [2026-11-17 reconciliation capture](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/2026-11-17-ci-accounting-2034)
preserves the original API responses, derived replay inputs and an independent
interval audit for 12 selected runs. Its 483 allocated jobs account for
176,823 execution seconds without a phase gap or double count. The small,
purposive before/after cohorts demonstrate the report and its denominators;
they do not establish a speedup, an arrival rate or the account's capacity.

## The merge queue

GitHub's merge queue (#1430) tests each queued pull request on a temporary
`gh-readonly-queue/main/...` branch: main and the entries ahead of it,
merged with the pull request. It merges only what passed. `9700x.yml` runs
on that branch's `merge_group` event (type `checks_requested`, main, no path
filter), so a candidate reports both required contexts, `Integration
qualification` and `Measurement storage policy`. Main's ruleset (25225502)
requires them and the queue, with no bypass actors:

- merge commits, the method main keeps;
- only candidates that pass merge (`ALLGREEN`), one at a time;
- at most 8 candidates build at once (ruleset observed on 30 November 2026);
- a 180-minute limit for the required checks to report.

The initial four-candidate limit used the drill's measured demand: 100 jobs
and 912 runner-minutes over 37 minutes, with a peak of 72 concurrent jobs and
about 45 held until minute 21. Four candidates at that duration imply a
latency-only ceiling of about 6.5 candidates/hour, before shared-capacity
pressure, failures and rebuilds. Those are the initial drill's figures, not
the current setting. The [30 November capacity record](https://github.com/buster14a/buster-performance/blob/e31d9385af33229e3825948e61dd20654717896c/docs/measurements/2026-11-17-ci-accounting-2034/hosted-capacity-2026-11-30.md)
confirms the 360-slot shared limit and recommends retaining the current eight
builds. In its busiest sampled hour, successful candidates averaged 392.5
runner-minutes and 27.3 minutes to the last allocated job endpoint; eight
builds imply a planning ceiling of about 17.6 full candidates/hour before
shared-capacity pressure, failures and rebuilds. The cohort reached 330
simultaneous hosted jobs, so the limit does not promise spare capacity or
unbounded arrivals. Merge limits do not combine builds, so raising the batch
size alone saves no validation work.

A candidate's run is the only per-merge correctness run (the owner's decision
on 2026-11-10). It works like this:

- **Scope.** The full hosted contract runs on the candidate's exact commit:
  - the vector pool's 4 items, one per configuration (16 until #5464, beside
    the `native` plain row, which #5464 dropped; the `x86-64` rows are gone,
    #2924);
  - the Wavefront gates' items `w1` to `w3`, `m1` and `t1` in the drawn `wavefront` row
    (#5466, #5467);
  - the same gates for the AVX2 version, `v3-1` to `v3-4` and `v3-6`, and its fuzzer, `v3-5`
    (`hosts.yml`, #6270);
  - the performance readers' one job (#5464; before, each row's item 1);
  - the CI glue fixtures;
  - the two fuzz items `fl1` and `fw1` in the drawn `fuzz` row (#5468);
  - the Clang Static Analyzer job, which also analyzes `buster-ld` and the
    Wavefront drivers and checks `wf_cc.o`'s glibc references (#5465).

  A documentation-only candidate runs all of it too. SQLite's full Tcl suite
  and the frozen SQLite object guard went with the C compile path (#5156).
- **What was measured is what merges.** A pull request that moves code, by the
  restructuring's map or by one of its lists of names
  ([which ones](commands/receipt.md#when-its-needed)), has its evidence for one
  commit of main and one tree
  ([the design](structure.md)). Its last commit names both, in the lines
  `Measured-Base:` and `Measured-Tree:`. The job `changes` refuses a candidate
  that starts from another commit or has another tree, also if only the base
  differs (`changes --measured`, #6269). A third line, `Measured-Receipt:`, names
  the evidence's record on `main` of buster-performance, which `receipt check`
  then reads ([guide](commands/receipt.md)). Any other candidate needs no such
  line. That the reports are genuine is for the pull request's review.
- **A job that succeeded can have skipped a step.** `Integration qualification`
  compares the steps of a candidate's run with the inventory (`receipt queue`). It
  refuses a candidate that moves code and lacks one. Any other
  candidate only gets the list.
- **Selector.** `changes --event merge_group` sets `code`, every plain
  benchmark and the performance readers' gate, whatever the candidate changes.
  The 9700X job's other gates stay off. The `changes` job runs its self-tests
  and the `evidence` job its fixtures, as on a pull request, so a candidate
  whose merge breaks the CI tools fails.
- **Evidence.** `scope=full`, `hosted=run`, `hardware=skip`, reason
  `merge-group`. A candidate never uses the 9700X. Its merged first-parent
  state gets native correctness and measurements in the nightly window.
- **Concurrency.** Each candidate has its own run-id group, because the queue
  builds several at once: none cancels or replaces another.
- **Failing fast.** A candidate stops at its first failure, as a pull request
  does (the owner's choice on 2026-11-12). A failing candidate then leaves the
  queue sooner and holds fewer runners.
  - Its tests, fuzz items and Wavefront gates don't start when the policy job
    fails.
  - Its first failing row cancels the other rows, and within a row its first
    failing shard or vector draw cancels the rest.
  - Each fuzz item stops at its first failed step; the `fuzz` row's two items
    run in parallel on separate candidates (`drawn.yml`'s draws fail fast too,
    #4616, #5468).
  - Within a shard, its first failing command stops the shard (`parallel
    --fail-fast`, #2703): nothing more starts, and the commands beside it are
    killed.
  - Once its test rows, its fuzz items or its Wavefront gates have failed,
    `stop-tests`, `stop-fuzz` or `stop-wavefront` cancels its run, and
    `stop-analyze` does so for a failed analyzer job (#2703, #5466). GitHub's
    fail-fast works within one matrix only, so the aggregate used to wait for
    the other matrix, the glue fixtures and the auxiliary workflows: the three
    sequential fuzz campaigns alone took about 21 minutes (`frontend`). Its
    `Integration qualification` still runs (`always()`) and fails, as in the 68
    runs `stale` had cancelled by 14 November, and GitHub rebuilds the entries
    behind it at once.

  Before #2703, a failing candidate's first failed job ended 22.5 minutes in,
  on average, over 15 failures (13–14 November), though its failing command
  ran for 0.7 to 82 s. Each held about 790 runner-minutes, near a passing
  candidate's 912. Failures were 18.3% of the queue's runner time, and the
  entries cancelled behind them another 11.2%.
- **Auxiliary workflows.** A candidate also calls `build.yml` whole
  (`workflow_call`, job `auxiliary-NAME`) where its own change touches a path
  that workflow's `pull_request` trigger lists; `build-pgo.yml`, `selfhost.yml`
  and `tier1-problem.yml` went with the C compile path (#5156). Its own change is its merge against its base,
  `HEAD^1..HEAD`. The selector reads each list from the workflow itself
  (`changes_auxiliary_decide`), so each rule is written once. Its `auxiliary`
  output names them, as `,NAME,NAME,` or `,` for none. They start after the
  policy job. A pull request still runs them from its own triggers.
  A CMake file (`CMakeLists.txt`, `*.cmake`) whose change is to comments
  alone counts for none (`changes_comment_only`). The `changes` job writes
  the base's version of each changed file under `base/` (`--base-root`), and
  the selector compares both versions' code as CMake reads it: comments, and
  white space between arguments, set aside. A construct it can't read for
  certain (a make variable, a bracket right after a quoted part, an
  unterminated argument) counts as a change. Before this, #4503's comment in
  `cmake/BusterSettings.cmake` ran `build.yml`'s regressions for 35 minutes,
  `selfhost.yml`'s bootstrap and `build-pgo.yml` in the queue. Of the 48
  merges that changed a CMake file from 3 November to 8 December, two changed
  comments alone (#4160, #4503). A pull request's own triggers still run
  them: GitHub's path filters can't read comments.
- **Who is admitted, and in which order,** the queue's manager decides with a planner
  that only reads ([guide](commands/ci.md#which-pull-request-goes-next)). It
  asks for the pull request's evidence and changes none of the gates here.
- **Invalidated candidates.** GitHub never cancels a candidate's run, as the
  drill showed. When it drops a candidate, or rebuilds the entries behind a
  failed one, it deletes the candidate's branch, or points the branch at the
  rebuild when the base is the same. So each candidate's `stale` job
  (`nightly-worker.c stale`, which `nightly stale` decides) cancels the workflow's
  unfinished `merge_group` runs whose branch no longer names their commit and
  whose commit isn't on main. A rebuild starts a candidate, so the runs it
  replaces go as it starts. `.github/workflows/cancel-destroyed-queue.yml` also
  runs `nightly-worker.c stale` on `merge_group: [destroyed]` (when `reason != 'merged'`)
  so a candidate dropped from the end of the queue is cancelled promptly too
  (#4537). The job never gates, a read that fails cancels nothing, and neither
  does a merged run, which may still be uploading its record.
- **Aggregate.** `Integration qualification` runs for a candidate.
  It passes only when the hosted rows (including the Wavefront gates), the
  analyzer job, the performance readers, the fuzz items, the policy job and
  the coverage step all succeeded and the 9700X was skipped. There is no
  documentation exemption.
  - The coverage step (`nightly-worker.c coverage`, `nightly coverage`) reads the
    run's own jobs, because a test job's result alone stays green when a shard
    or a row is skipped. It validates every API page and reconciles the
    complete declared job count before emitting facts. An omitted failed
    auxiliary job cannot turn a truncated listing into successful coverage.
  - It requires the performance readers' job (`First-party performance
    readers`, #5464), exactly one, successful. A native verdict (the `native`
    plain row's until #5464) or a sharded row (a `native` sanitizer row, an
    `x86-64` row, a native row's shard) counts for nothing either way (#2032,
    #2924, #5464). It also requires the vector pool's verdict, the Wavefront
    gates' verdict (`Wavefront gates / Vector row verdict (wavefront)`, #5466)
    and the fuzz items' verdict (`libFuzzer (ASan +
    UBSan + leaks) / Vector row verdict (fuzz)`, which requires both `fl1` and `fw1` to
    have a passing qualified execution) to have completed successfully, each exactly once.
  - Each auxiliary workflow the selector named must have run at least one job,
    and every job it ran must have succeeded, but the skipped jobs of its drawn
    job's draws (`Vector draw ...`, the later draws when an earlier one held
    the item). Its drawn job's verdict (`Vector row verdict (regressions)`)
    must have run once and succeeded. One
    the selector didn't name must have run none. A missing list (no selector)
    fails.
  - A missing, skipped, cancelled, failed or timed-out job fails it, and so do
    shard counts that disagree.
  - It reads the jobs up to three times, 15 s apart, since the API may not
    show the last needs' completion yet.

  `qualification.c` reads the step's outcome. Its self-test enumerates the
  candidate's one green tuple.
- **Record.** A candidate's coverage record has purpose `queue` and coverage
  `none`. It holds the candidate's commit and tree, its base (the first
  parent: main, or the entry ahead) and its pull request's head (the second
  parent, `pr_head`). Its outcome is:
  - `deferred` when the aggregate passed it: its hardware is the window's;
  - `blocked-hosted` when a hosted job failed;
  - `interrupted` otherwise.
- **Accounting.** `ci-timings.yml`'s daily report (`timings-worker.c`,
  `timings --accounting`, #2034) samples queue runs separately from other
  events, including unfinished runs and every collected attempt. It reports
  outcomes separately from merged/live/confirmed-invalidated/unknown fate,
  runner-minutes including retries, discarded validation, first feedback and
  completion-proxy quantiles with known/total denominators. Failed reads never
  prove invalidation. Hosted job waits run from job creation to start; the
  report does not observe time waiting to enter the merge queue before a
  candidate run exists. [Metric definitions and bounds](#ci-latency-baseline).
- **Nightly credit.** The drill (12–13 November, #1430) showed that main is
  fast-forwarded to the exact commit the queue tested, with the same SHA and
  tree. So that run is the state's own:
  - the harvest credits its row to the state;
  - its plain rows qualify the state for the window, with no hosted
    preparation;
  - a backlog dispatch reuses them.

  Should main's commit ever differ, nothing would credit the run, and the
  nightly would run the state's hosted rows itself. Once any candidate's run has been credited,
  the report lists every later state without a passing candidate run of its
  own commit as a coverage gap, and the coordinator raises an alert for it.

Main's own runs alone save the hosted input caches every branch reads: a
push, a dispatch or a scheduled run on main. A candidate's caches would belong
to its branch alone, and a nightly dispatch runs on a `nightly/` branch.
`prepare-hosted-tools.yml`'s daily schedule (05:41 UTC, often hours late) keeps
them fresh, since the apt closure's key changes with each runner image. The
other keys hash files of the repository, and a push to main that changes one
starts the workflow at once: every job of every branch would miss the renamed
caches until the next daily run. After the files' move on December 27, 2026 each
gate job read 1.27 GB instead of 235 MB for a day. The owner approved this
exception to "a push to main runs nothing" on December 28; it takes about a
minute on a hosted runner, tests nothing and gates nothing. The `hosted-offline`
glue fixture fails when the push trigger's paths aren't the files that decide the
keys. A job without the reduced inputs says so in a notice.

**Hotfix entry.** The `hotfix` label lets a pull request enter the queue without waiting for its own rows, to land
a fix as fast as possible. The queue admits a pull request only once the ruleset's contexts pass on the pull
request itself, and `Integration qualification` normally waits for its hosted rows.
- **When the label is added,** `hotfix.yml` reports that context as passed on the pull request's head. With the
  policy job's `Measurement storage policy`, about 30 s, the pull request can be queued at once.
- **On later pushes while the label stays,** `9700x.yml` skips the pull request's aggregate, which counts as passed.
- **Unchanged:** its rows still run as feedback, and its candidate runs the full contract like any other. A
  `merge_group` event has no pull request labels, and nothing in `hotfix.yml` runs for a candidate or a push
  (`changes_hotfix_policy` pins this).
- **The cost:** a hotfix that fails its candidate fails in the queue, holds a candidate until then, and makes
  GitHub rebuild the entries behind it. Adding a label takes triage access.

The checking workflows have no `push` trigger: `9700x.yml`, and the auxiliary
workflows a candidate calls. `publish-hosted-inputs.yml` keeps its trigger,
since it publishes rather than checks.

## Nightly main measurements

Main's first-parent states (#1207) are measured on the 9700X between 02:00 and
08:00 Europe/Madrid, the window the owner widened from 04:00-07:00 on
2026-11-05. A branch's internal commits are not states; a merge of
them is. Each state needs **targeted** coverage: the selector's choice against
its own first parent, with native correctness first in the same job. A state
whose first-parent change is documentation alone needs no targeted measurements,
and the ledger says so; its merge-queue candidate ran the full hosted contract
on it.
The cycle's snapshot also needs **full** coverage, which adds every benchmark
and the isolated samples. Plain coverage, every plain
run as pushes measured before the nightly mode, satisfies neither.

A state is measured behind its own plain hosted rows (the hosted plain rows,
every shard), the gate a pull request needs: its merge-queue candidate's run,
whose sanitizer and fuzz results are the state's too. Before the queue they
came from the snapshot's daily run and, before the nightly mode, its pushes. They are
reported, but they don't block measurement, which was the owner's choice on
2026-11-03.

### Evidence and reuse (`src/buster/tools/ci/nightly.c`)

Every `9700x.yml` run has an `evidence` job, which must succeed:

- **Pull request:** never admitted, draft or ready (`hardware=skip`, reason
  `pull-request`, #2055): its hosted plain rows qualify it.
- **Push:** in the nightly mode, deferred (`hardware=skip`, reason
  `deferred`, outcome `deferred`): the push runs its plain hosted rows
  (`scope=plain`, #2057), and
  the window runs its native correctness and targeted measurements as its
  state's backlog run. Its plain hosted rows are the state's, so the state
  is ready without a preparation. Before the nightly mode, admitted: its 9700X
  job runs native correctness and the measurements on the landed commit.
  Since #1272 a pull request's run has no native correctness, and since
  #2055 no 9700X job, so a push reuses nothing from it; records from
  before then that say a push reused its pull request's run
  (`native-reused`, outcome `pending`) are still read by the harvest.
- **Merge-queue candidate** (#1430): never admitted (`hardware=skip`, reason
  `merge-group`). It runs the full hosted contract, its own. When main is
  fast-forwarded to its commit, its plain rows are that state's, as a push's
  are (see "The merge queue").

  Every 9700X job records its host identity in the coverage record: the
  kernel, the microcode, GCC's version and glibc, and a digest of the software
  the native inventory runs (the package database, the external tools and the
  libraries they load, the static runtime, and the files of the C toolchain's
  packages). A component that can't be read leaves no identity, never a
  placeholder.
- **Nightly dispatch:** the commit must be a first-parent state of main at or
  before the pinned snapshot, or the job fails and nothing runs. The newest
  conclusive push, dispatch or merge-queue run of that commit decides its
  hosted rows: a pass is reused and a later failure isn't hidden. The window
  must also admit the run.

  On a backlog dispatch, the measured `znver5` binary can run the
  [three-command native smoke](../src/buster/tools/ci/znver5-smoke.tests) when that same
  source is a successful merge-queue run in this repository, its Integration
  qualification passed and it has one successful explicit vector verdict
  covering plain, address, thread and memory. The record names the mode
  (`native_evidence=smoke`) and run ID (`native_source`). An incomplete API
  read reruns the hosted rows and keeps the full native inventory. A
  plain-only source or missing vector qualification also keeps the full native inventory.
  The snapshot and manual full dispatch also run the full native inventory.

  The smoke (`src/buster/tools/ci/znver5-smoke.tests`) runs `test-link` and
  `test-executable`; its C lexer and deferred checker
  cases went with the C compile path (#5156).
  The full hosted inventory covers the broader compiler suite on the same
  revision. The snapshot covers the rest of that suite on the measured host.
  In the [24 November 9700X backlog run](https://github.com/buster14a/buster/actions/runs/45341344037/job/138265644831)
  the smoke's four commands of the time passed in 3.1, 0.2, 7.1 and 0.4 seconds,
  within a 172-second native step. Those are measured command times within
  the full suite. The smoke uses the same eight-core parallel runner.

Every run's `record` job writes `coverage-record-ATTEMPT`, kept 90 days. It
holds the commit, tree, first parent and first-parent tree; the blobs of the
workflow, selector, inventory, toolchain and corpus scripts; the selection; what
the run ran, reused, admitted and deferred; the 9700X job's window, native
correctness and host identity; and the outcome. A merge-queue candidate's
record also holds its pull request's head (`pr_head`). Outcomes are `complete`,
`not-required`, `deferred` (no hardware admitted; for a merge-queue candidate,
the aggregate's pass), `pending` (before #1272: a push
qualified by reuse whose measurements weren't reusable), `blocked-hosted`,
`blocked-native`, `failed` (a measurement after native correctness),
`interrupted` (cancelled or timed out) and `rejected`. Version 2 campaign
records additionally name `hardware_protocol=campaign`: completion requires
the preparation, the hosted collector and exactly the block jobs the run's own
commit declares to succeed ("Historical campaign blocks" below).
Historical version 1 records retain their single hardware job rule (or, in
records from before #1272, a push's evidenced reuse). Version 3 records (#4428)
add `moves`: the measures past their band, `CASE:MEASURE:VERDICT` separated by
commas, or `-`. A case's `BUSTER_MOVE CASE MEASURE VERDICT` lines name them.
The three cases that printed them, c077's instruction count
(`c077:instructions:+1.253%`), the paired SQLite checker's `regression`
(`c050:sqlite-checker:regression`) and the generated-program quality's
(`c078:program-quality:regression`), went with the C compile path (#5156), so
no current case prints one. A move doesn't stop a run's completion; the ledger keeps it and the snapshot's report line names it.
They also add `paired_base`, the revision the run's paired comparisons
measured it against, or `-`. A `backlog` run names one only when it was
dispatched with a base, as a probe (stage 4 of #4428); a plain backlog run
names none, whichever paired gates its own change selected, so that the
coordinator reads every backlog record with a base as a probe. Version 2
records moved nothing and name no base.

### The coordinator (`.github/workflows/nightly-backfill.yml`)

**Scope.** The backlog's states start at the epoch: the first-parent commit of
main that added the nightly worker (`src/buster/tools/ci/nightly.c`). The worker is each
state's own `9700x.yml`, dispatched with a `backlog` or `snapshot` purpose and
checking its window after the lock. Earlier commits' workflows have neither, so
the coordinator can't measure them within the window, and they are out of
scope. Their coverage is what their pushes and the old daily run measured. The
report counts the fortnight's first-parent states before the epoch.

The coordinator is hosted, and only main's scheduled and dispatched runs write.
They create and delete `nightly/SHA` branches, and dispatch and cancel
`9700x.yml` runs on them, so that each run, its checks and its definition are
that state's own. Its run name, `Nightly PURPOSE (admit|defer) of SHA
[REQUEST]`, correlates it with the ledger.

1. **Harvest.** Each step reads a fortnight's runs (later steps a day's):
   pushes, the daily run, dispatches and merge-queue candidates. It harvests
   the records of completed runs of a state that the ledger lacks. A record
   that disagrees with the API's job conclusions is `invalid`, and so is a
   candidate's pass that its aggregate job didn't make. An `invalid` row covers
   nothing, but an admitted nightly run's counts toward its state's attempts.
   An admitted run whose record is there but can't be read is `invalid` too,
   whatever its jobs did; one with no record keeps the API's facts alone.
   Its purpose is its event's and run name's, not the record's.
2. **Pin.** The cycle (the night ahead, from noon) pins main's head as its
   snapshot once, from 22:00 Europe/Madrid the evening before the window, in
   local time whatever the clocks do that night. A step
   before then pins and plans nothing, unless an override admits work now.
   Every dispatch of the cycle names that pin, not main's head
   at dispatch, which may have moved on. The worker checks the state's
   first-parent ancestry against the pin and records it.
3. **Prepare.** Before the window, the coordinator dispatches the snapshot's
   deferred run: every hosted row, the Wavefront gates' items and the
   100,000-input fuzz items, the daily diagnostics the old schedule ran. It
   also dispatches the plain rows of
   the oldest states that have none, three at a time and forty a cycle. A
   prepare job that waits for the window plans again every five minutes until
   it opens, so each completed preparation frees its slot for the next. It
   never admits hardware, even when a step lands at 02:00 or carries an
   override: admission is the window job's alone. The window job starts from
   the prepare job's ledger and its pending dispatches, so a dispatch the API
   doesn't show yet isn't repeated. The pending dispatches come as a job
   output, with their count, not with the ledger's artifact. A valid empty list
   is still a list. A window job without a valid one plans nothing and fails,
   and the next coordinator run plans once the runs show the dispatches. The
   ledger's own fallbacks are safe: harvest reads its rows from the records
   again, and the pin comes as an output too.
4. **Measure.** Inside the window it admits one 9700X run at a time: the
   snapshot's comprehensive run first, then the oldest ready state whose own
   worker window is open and has room for the run. While the
   snapshot's hosted rows are in flight, it keeps room for the snapshot. If
   the snapshot is ineligible, it measures the newest eligible earlier state
   and says so. The comprehensive run is a daily requirement: only one
   completed in this cycle meets it. An unchanged main still gets its daily
   full run and oracle audit, though an earlier cycle measured the same
   commit. The comprehensive run is paired with the latest earlier state whose
   comprehensive run completed (#4428), usually the previous cycle's snapshot,
   so that one run compares every state between them. The dispatch passes it as
   `paired_base` where the state's own workflow takes that input, and the worker
   checks it is on protected main and in the snapshot's history. With no such
   state (the first cycle), with a code state between them whose worker measures
   no probes, where a move could never be bisected (#4476), or with a worker
   that predates the input, the run is paired with its first parent, as its
   record's `paired_base` says. On 9 December 2026 the latest comprehensive
   state was a week back, 400 first-parent states before the first worker with
   probes, so that cycle's pair starts the legacy boundary at the snapshot's
   first parent.

While exactly one admitted run is visible, the window job checks that run
at 30 and 60 seconds during the usual 90-second wait. A confirmed terminal
response starts a fresh full plan using the complete run listing and ledger.
An unsuccessful point request or a stale listing after an early wake falls
back to the scheduled full refresh.

**Historical campaign blocks (#5838).** A `nightly/SHA` dispatch runs that
commit's own workflow, so its measurement-block jobs are that commit's set, not
today's. main's history has three, each the one its commit's `src/buster/tools/ci/nightly.c`
declares in `nightly_campaign_blocks` and its campaign inventory names:

| Since | Blocks |
| --- | --- |
| #3842, 2026-12-01 | `machine`, `object`, `frontend`, `paired`, `checker-compare`, `compiler`, `backend`, `programs`, `vectors`, `helpers` |
| #5156, 2026-12-15 | `machine`, `object`, `backend` |
| #5469, 2026-12-19 | `machine`, `object`, `backend`, `wavefront` |

Earlier commits declare none: their one 9700X job needs no blocks. The
coordinator and the calendar observer read the declaration as data from each
commit's own blob, as they read its window (`nightly worker-window` prints it as
`worker-blocks`, or `-`), and the harvest judges a run by its own commit's set
alone. So a current run without `wavefront` can't pass as one of the three-block
set, and a new set needs no table entry. A missing, repeated, failed, unfinished
or undeclared block, or a mix of two sets, completes nothing, and neither does
any campaign whose commit's declaration is absent or has another form than one
quoted name a line. Until #5838 every run was judged by the coordinator's own
set: from 16 to 22 December the successful runs of two older commits were filed
as `invalid`, which then counted toward no limit, and the same commit was
dispatched again all night, 87 runs in all.

**Historical worker windows.** A `nightly/SHA` dispatch runs that state's own
workflow and tool. States before the window expansion still admit only
04:00-07:00 Europe/Madrid. The coordinator reads each state's literal
`BUSTER_NIGHTLY_WINDOW_START_HOUR` and `BUSTER_NIGHTLY_WINDOW_END_HOUR`
declarations from its immutable `src/buster/tools/ci/nightly.c` blob, once per distinct
blob in a job. `nightly worker-window` reads those bytes as data; it does not
build or execute historical code. The supported contracts are 04:00-07:00 and
02:00-08:00. Missing, malformed or unsupported declarations are reported as
unknown, and the state's hardware remains pending until reviewed.

The planner intersects the worker's civil-time window with the current
02:00-08:00 limit and reserves the whole dispatch-to-completion bound. It skips
an old worker before 04:00 or too late to finish by 07:00, considering later
eligible states immediately. If only workers whose opening is still ahead
remain, the window job waits for them. The same rule applies to the snapshot
and its substitute, and a waiting snapshot reserves room before its own
deadline. A state that cannot fit stays in the backlog; it is never marked
complete or pruned for this reason. Each job rebuilds the metadata from Git,
including after a prepare/window/continuation handoff. The worker still checks
its window independently after taking the shared lock.

**Coverage by pairs (#4428).** A comprehensive run that completed paired with
an earlier state and recorded no moves covers every state after that base, up
to its own. Those states are `covered`: they count with the measured states,
and no backlog run measures them alone. After the latest comprehensively
measured state, a state that would otherwise be retryable is `awaiting-pair`.
It gets no hosted preparation and no backlog run, because the next snapshot's
pair either covers it or names what moved. Before any comprehensive run, every
state is the backlog's.

**Legacy states (#4428).** The first snapshot pair's base ends the per-state
backlog. A code state at or before it that no run measured, covered or named
in a culprit is `legacy`: counted, never retried, its branch pruned, and left
out of the outstanding coverage, the capacity alert's oldest gap and the
arrivals, since no cycle will measure it. That includes a state that failed or
was blocked before then, and a run already in flight still completes its state.
Only a snapshot's pair, a comprehensive run of the coordinator's, sets the
boundary; a person's manual comprehensive run paired with an earlier state
covers its span but ends no backlog.

The code states before `e3964a7a9`, main's first without the C compile path
(#5160 merged #5156's deletion on 2026-12-15), are `legacy` too, the owner's
decision on #5838, since most of what they would measure is gone. They are
neither prepared, measured nor probed again, even inside an unresolved span,
whose probes are the states after the deletion; a culprit range may still
include them. What a run already measured, covered or attributed stays, and a
run in flight still completes its state. The report counts them on a line of
their own.

**Bisection on a move (#4428).** The paired measures it bisected (the paired
SQLite checker, c077's paired count and generated-program quality) went with
the C compile path (#5156), so no current case records a move; the mechanism
below is kept. A pair that recorded moves covers nothing
until probes find which states moved. A probe is a `backlog` run of a state in
the span dispatched with `paired_base`: the worker takes the base under the
same protected-main and ancestry checks as a snapshot's, and runs every paired
measure against it whatever its own gates select. Its record names the base
and the measures that moved against it. The planner reads probes back from the
ledger and narrows each moved span (base, top], seeking the measures the pair
recorded. A comprehensive run paired with an earlier state is a probe too (a
substitute for an ineligible snapshot, say), though the span's own pair is
not:

- `low` starts at the base, the last state known not to move; `high` at the
  top, the earliest state known to move. A probe applies when its base is
  `low` and its state is in (`low`, `high`]; probes apply in run order.
- A probe that records a sought measure moves `high` to its state. One that
  records none covers (`low`, state] and moves `low` to it; `high` then needs
  a probe against the new `low` to confirm it.
- The next probe is the code state nearest the middle of (`low`, `high`) that
  can be probed, or `high` itself when it still needs confirming. The window
  dispatches a span's probe before the backlog, and the evening prepares the
  next probe's plain rows and those of the probes either answer would need.
- When no state inside can be probed and `high` is confirmed (or can't be
  probed), the culprit is (`low`, `high`]: `high` alone, or a range whose
  inner states no probe could measure. Those inner code states are `moved`, a
  terminal status that links the run that confirmed `high`; `high` is complete
  by its own run. A sought measure that run didn't record is sought again in
  (`high`, top], up to eight culprits a span. Once nothing is left to seek,
  the span's latest probe covers the states after the last culprit.
- A probe of `high` that records none of the sought measures means they didn't
  reproduce, and so does a remainder where nothing after the last culprit can
  be probed: the report says so, and the span's latest probe (or the pair)
  covers its states after `low`.

A state can be probed only when its own `src/buster/tools/ci/nightly.c` declares
`#define BUSTER_NIGHTLY_WORKER_PROBES 1`: the planner reads that line as data
from the state's blob, as it reads the window hours (`nightly worker-window`
prints it as `worker-probes`), and the self-test checks that a tool declaring
it comes with the workflow lines that measure probes. Earlier workers record a
plain backlog run's first parent as its base, so their backlog rows are never
read as probes. Their states are never probed: a culprit range includes them,
or a probe or a pair covers them. A span of such states alone, its top
included, is one culprit, every inner state of which is `moved` by the pair's
run. While a span is unresolved, its code states after `low` are `bisecting`,
and no backlog run measures them alone.

**Native correctness (#4428).** A snapshot whose native correctness failed on
the 9700X measured nothing else, so its record moves nothing; the planner reads
it, paired with its base, as a span that seeks `native:correctness:fail`. A
probe whose native correctness failed records that move; one that completed is
clean for it, whatever else it measured. A probe whose native correctness failed
decides nothing in a span seeking any other measure, since it measured none.
The span narrows and names its culprit as any other, but covers no state and
marks none `moved`: the clean probes measured native correctness, not what a
pair covers. The next snapshot pairs with the latest comprehensive run before
the failure, so its pair covers the span or names what moved. A state whose
native correctness failed can't be probed again, and is reported as
`blocked-native` inside a span as outside one.

Until #5156, generated-program quality (c078) compared a probe's `targeted`
profile, not the snapshot's `nightly` one, and neither it nor the paired SQLite
checker (c050) compared a pair whose compilers' build recipes differed
(`build-benchmarks config-id`, `BUSTER_PAIRED_INCOMPARABLE`, #4476).

States move between `not-required`, `complete`, `covered`, `moved`,
`in-flight`, `ready`, `preparing`, `needs-preparation`, `awaiting-pair`,
`bisecting` and `legacy`; `blocked-hosted`,
`blocked-native` and `failed` (three failed, interrupted or `invalid` admitted
runs) are
reported and skipped, and never block later states. A state is `blocked-hosted`
when its plain rows fail, or after three of the coordinator's preparations of it
(its `defer` requests) end with no plain verdict: a job the rows need failed, or
they were cancelled or skipped. The report links the latest such preparation.
Without that limit a state whose own revision can't run its plain rows took
every preparation of every evening: #2308's merge fails its selector's self-test
(`rerun --self-test`), and from 11 to 23 November the prepare job dispatched it
every five minutes until the cycle's 40 were spent, 478 runs in all. A later
conclusive pass of the plain rows, such as a person's `full` dispatch of that
commit, still makes the state ready. A rerun keeps its run's ID and takes the
next attempt. So a state's hosted and native verdicts are its latest run's
latest attempt's, whatever order the ledger holds them in. Each failed attempt
counts toward the three, since each one occupied the 9700X. So does each
`invalid` one the coordinator admitted, whatever made it invalid, or the state
would be dispatched again until the window closes (#5838). A merge-queue
candidate's `invalid` row and a preparation's count toward nothing. The cycle's report
counts each run once, by its latest attempt. Nothing depends on dates but the
cycle, so unfinished states carry over, and a completion never moves a cursor
past an earlier gap. Pending dispatches that aren't yet visible as runs prevent
duplicates. A step whose run listing fails, even partly, plans nothing until a
full listing succeeds; otherwise a run in flight it hid would be dispatched
again. An admitted run older than two hours is cancelled.

**Refused branches.** GitHub refuses (HTTP 403, "Resource not accessible by
integration") to let the workflow token create some states' `nightly/SHA`
branches. In the 2026-11-05 cycle it refused all four merges it was asked for
whose pull request's head lacked a workflow change main already had, and none
of the three other states (two merges whose heads had main's workflow files, one
commit with a single parent). By that pattern, 27 of the cycle's 49 states would
be refused. The token can't take the `workflows` permission that GitHub asks
for to create such refs. A refused branch warns, the state is skipped for the
rest of that coordinator job, and the job plans again at once: nothing was
launched, so it doesn't wait as for a run in flight. The state neither keeps a
preparation slot nor stays the oldest ready state while later states wait. Each
job tries it once again. Any other failure to create a branch (a timeout, a 429
or 5xx, a failed lookup) is not a refusal: it warns, and a later step tries
again. A branch that another step made meanwhile is used. A `nightly/SHA`
branch that already points at another commit is never dispatched; it is an
error, and the state is skipped for the job as a refused one is, since it stays
wrong until a person fixes it. The report counts
and names the skipped states, with an alert. A refused snapshot is replaced by
the newest eligible earlier state, as an ineligible one is. With the `nightly-ledger` environment's `BUSTER_NIGHTLY_BRANCH_TOKEN`, the
coordinator creates and deletes the `nightly/SHA` branches with it instead. That
token is a fine-grained token with only `Contents: Read and write` and
`Workflows: Read and write` on this repository. Dispatches, cancellations
and reads keep the workflow's token. Without the secret, the refused states are
skipped as above. A token GitHub rejects as a credential (expired, revoked, or
without access to this repository) is warned about once and dropped for the
rest of the job, which then makes the branches with the workflow token, as
without one. A 404 alone doesn't reject it: a branch someone else deleted
before the prune is a 404 to a valid token too. The token is rejected only if
it can't read the repository itself either. Branches created with it trigger workflows,
unlike the workflow token's, but every workflow's `push` trigger is limited to
`main`.

**Time.** The tz database's Europe/Madrid is checked at three points:

- at dispatch, by the coordinator's planner;
- at admission, by the `evidence` job;
- after each 9700X job's hook took the lock, by its first step after the host's
  own check. That check reads only the operating system, the architecture and
  the CPU model. The window step compares the clock with the cycle's 02:00 and
  08:00, which the `evidence` job computed as instants. It runs before the host
  identity's package queries and hashing, and before the checkout, the cache
  and the toolchain's staging. So a job that took the lock too late does
  nothing but refuse. The self-test pins that order, and the glue test runs
  the job's first steps in order with the window closed to check that no
  package is queried and nothing is hashed.

If the database is unavailable, nothing is admitted. The self-test checks the
database against the EU's rule every hour from 2026 to 2030. Spain changes its
clocks at 02:00 local time, so the window opens at the first instant the local
time reaches 02:00. When the clocks go forward, 02:00 doesn't exist, and the
window opens at 03:00 CEST, five hours before 08:00. When they go back, it
opens at the first of the two 02:00s, seven hours before 08:00. The pin at
22:00 is four hours ahead either way. A run is admitted
only if its preparation bound still ends by 08:00: the job's timeout (20
minutes for backlog runs, 25 for the snapshot) plus 5 minutes, and the
coordinator adds the hosted jobs' time. Each subsequent measurement block
independently requires its own timeout plus 5 minutes to fit before the same
deadline. A refusal after the lock fails that job before setup, which the
record reads as a deferral; previously completed blocks remain evidence for
a resumed campaign. The job's timeout and the campaign process supervisor
bound execution and reap descendants, then the hook releases the lock. The
[campaign guide](ci-campaigns.md) specifies the separate cumulative measurement
budget and per-block limits. The lock's protocol and its
fairness to agent sessions are unchanged; nightly work is kept out of the day
rather than given priority.

The window job starts when the window opens and must end within GitHub's six
hours. So it stops once no backlog run could still end by 08:00, about 07:35,
even with a hardware run in flight. That run ends by 08:00 under its own bound,
and the next coordinator run harvests its record. The night the clocks go back,
the window is 7 hours, longer than one job. A window job that has run 345
minutes while it still waits inside the window hands over to `window-continued`,
the same way the prepare job hands over to it: the pin and its pending
dispatches go as job outputs, and the ledger comes from its artifact. The
continuation numbers its requests from 20001, so none repeats the window job's.
Two jobs hold any window.

**Late schedules.** GitHub starts this repository's scheduled runs hours late.
In the week of 2026-10-28, the former daily run's `23 7 * * *` started 6h22m to
9h53m late, and `selfhost.yml`'s `47 5 * * *` started 7h13m late. So the
coordinator has nine schedules:

- every two hours from 16:07 to 04:07;
- then 05:37 and 08:17, after the window.

A run that prepares before the window waits for it when it opens within 5 hours
55 minutes of the job's start. For any common delay up to about 15 hours, some
run starts between 20:05 and 07:35, close enough to wait or still inside the
window. Unless delayed, the earlier schedules start before 22:00: they harvest
and report, and pin nothing (step 2). Any other run waits in the concurrency
group, or reports.

**Override.** Both workflows' manual dispatches take an `override` reason for
deliberate out-of-window work. The window checks report the reason and never
pass it silently. Through the coordinator, `mode: run` with a reason
behaves as follows:

- the planner admits as if inside the window, and its report says why;
- the prepare job starts the window job at once;
- the loop ends when nothing more is admissible;
- each dispatch passes the reason on, and the run's 9700X job honours it after
  the lock.

**The ledger** carries over through the coordinator's artifacts: this run's
prepare job's, then the newest from main's previous runs. It is published to
`buster14a/buster-performance`'s `nightly-ledger` branch (`nightly/main-coverage.tsv`
and `nightly/reports/CYCLE.md`) when the `nightly-ledger` environment holds
`BUSTER_PERFORMANCE_LEDGER_TOKEN`. That token needs contents write access to
that repository alone, and the environment should allow main only. Each run's
own record is the source the ledger is rebuilt from, so a lost ledger costs
only the re-harvest. Its version 2 (#4428) adds each run row's moves and
paired base as its 17th and 18th columns; a version 1 ledger is read as moving
nothing against no recorded base and carried forward in the current version
(`nightly ledger`). Version 3 (#5838) has the same columns. Carrying an earlier
version forward drops the `invalid` rows of dispatched runs that ran on the
9700X, so that the step's harvest, which skips the runs the ledger has, reads
their records again and judges them by their own commits' blocks. That happens
once: version 3 keeps its `invalid` rows, which count toward the limit. A
dropped run older than the harvest's fortnight stays out of the ledger, where it
counted as nothing.

Publication is best effort. A refused token, a network error or a branch that
moved on meanwhile gives a warning with git's reason. It changes nothing else:
the prepare job has already handed over its outputs, the window job's night
goes ahead, and the next run publishes again. A fresh history is pushed only
to a branch that doesn't exist yet, never forced over one that does.

**The report** gives each status's count; this cycle's selected, completed,
failed and deferred runs and hosted preparations; reuse; the oldest carried-over
state; the remaining states; and evidence links. `Carried over` names the
retryable work. A separate line counts the states awaiting the next pair.
A line counts the legacy states and names the first snapshot pair's base.
`Moves` lists the ten newest moved pairs and failed snapshots: each span, its
run and what moved;
each culprit with its moves and the run that found it; a move no probe
reproduced; and for an unresolved span what it still seeks, in which range,
its next probe and whether that probe is ready, in flight or still preparing.
`Outstanding code coverage` also counts those and the blocked and failed states,
and names the oldest code state still lacking a completed targeted or full
measurement or a pair's coverage. Covered states count with the measured ones,
and each links its pair's run or the probe that covered it. Moved states count
with the measured ones too, and link the run that confirmed their culprit; the
line counts the states being bisected and those a culprit range includes that
no probe could measure. Pending work includes the states being bisected. An exhausted measurement links its latest
admitted run and the failed/interrupted/invalid attempt count. Stopping retries does not
satisfy its coverage obligation. The capacity alert includes these terminal
gaps, even when no work remains retryable.

**Full snapshot measurement** separately reports the latest admitted `snapshot`
attempt for the report's cycle: its exact target SHA, whether it is the pin or
a substitute, its run and attempt link, and its recorded coverage. Completion
requires a harvested `complete` record with `full` coverage and admitted
hardware. A targeted or plain completion, a successful coordinator, or a
workflow success awaiting its record cannot supply that verdict. A newer
unrecorded attempt remains in progress or awaiting its record; an unseen
dispatch remains pending during its visibility grace. `Not observed` means
the current inputs contain no admitted snapshot attempt. The report retains
counts of failed, blocked and interrupted snapshot records across earlier
attempts, even when a later attempt completes. This is the native correctness
and full measurement verdict; it does not certify the snapshot's separate
deferred full hosted/sanitizer/fuzz run. It uses the existing ledger and does
not detect missing past cycles or change admission, retry or recovery policy.
The independent calendar observer below supplies that historical observation.

**Capacity.** The report compares incoming code states with distinct states
first measured or covered by nightly runs over the latest seven **closed Madrid
calendar cycles**, or the shorter history since the worker's epoch. A cycle
closes at 08:00; neither a currently open cycle nor tomorrow's pin enters the
rate. Dates with no admissions or no surviving pin remain in the denominator
with zero observed completions. A missing record is not a successful run.
The report names both inclusive dates, the arrival and completion numerators,
and the calendar denominator. Before the first eligible cycle closes, the rate
is unavailable.

Arrival demand uses each enumerated first-parent code state's commit timestamp
in the half-open interval from 08:00 before the first cycle to 08:00 of the last.
It includes enumerated states after the current pin: they still add future
work. The report names the captured main head; it cannot infer arrivals beyond
that state list. The duration follows Madrid's civil clock through DST, while
the divisor remains the number of calendar cycles. Documentation-only states
add no demand, and neither do legacy states: the report counts those committed
in the interval, since they are why the arrivals fall in the week after the
first pair.

The completion numerator concerns the pinned obligations. For each code SHA, its
earliest completed targeted/full ledger row decides when coverage was first
gained, ordered by completion timestamp rather than run creation, run ID or
ledger order. A snapshot pair's run with no moves first gains coverage for every
state of its span, as well as its own. In a moved span, a state gains it at the
run that resolved it, when that completed earlier than its own row: the probe
that covered it, the run that confirmed its culprit, or the span's latest probe
for the states after the last culprit. It contributes once only if that first
row is an admitted nightly backlog/snapshot request for a date in the closed
interval. Repeated snapshots, repeated successful measurements and previously
covered states add no throughput; earlier manual or other qualifying coverage
also prevents counting a later nightly repeat. PR evidence, plain-only coverage,
documentation and states outside the pin add no nightly completion. The request
names the cycle; the ledger completion timestamp may be later than hardware
execution because report publication follows it. A future timestamp is not
observed yet, and an unknown first-completion timestamp is reported separately
without adding capacity. This accounting changes no admission, retry or coverage
policy.

The report warns when arrivals exceed observed capacity or when the oldest
unmeasured code state, including blocked/failed states, is over three days old.
These are observed rates and gaps, not a forecast that old failing source can
complete unchanged. Production verification and historical replay decisions
remain tracked in [#1439](https://github.com/buster14a/buster/issues/1439) and
[#2029](https://github.com/buster14a/buster/issues/2029).

**Rollout.** The switch is `vars.BUSTER_NIGHTLY`. Until it is `on`, scheduled
coordinator runs are dry runs: they harvest, plan and report, and pushes measure
every plain run. A dispatch with `mode: run` can try the coordinator first. With
the switch on, pushes ran hosted rows alone and kept off the 9700X (since
#1430 they run nothing), and the
coordinator dispatches their native correctness and targeted measurements into
the window. `9700x.yml`'s daily `23 7 * * *` run is removed (2026-11-05): the
snapshot's comprehensive run is the daily run, so with the switch off there is
none, and a person dispatches `purpose: full` instead.

**Open items** this repository can't close:

- the ledger's publication token;
- whether the coordinator's capacity drains the observed arrivals, which only
  enabled cycles will tell.

### Independent calendar observer (#3627)

`.github/workflows/nightly-observe.yml` observes closed nightly cycles on hosted
runners at 10:17, 14:17 and 20:17 Europe/Madrid, and on manual dispatch. Its
schedule and concurrency group are separate from the coordinator's; a green,
failed, cancelled or missing coordinator does not decide its result. It reads
the existing ledger, coverage artifacts and Actions run/job evidence through
`src/buster/tools/ci/nightly-observe.c`; `nightly observe` makes the calendar and verdict
decisions in C. It dispatches no work, changes no ledger row, and holds no
hardware lock. Incomplete and unavailable observations remain visible in its
job result, summary and retained artifacts.

**Expected dates and deadlines.** Scheduled observation starts at the fixed
date **2026-11-07**, the start of #3627's production-audit cohort. It enumerates
every Madrid calendar date through the latest closed hardware window, including
dates with no pin, no admission or no publication. After noon it still observes
the window that ended that morning; the coordinator's switch to preparing
tomorrow does not advance this observer past today's obligation. Calendar
arithmetic uses Madrid's civil dates through both DST transitions. The limit
is 1,024 cycles; exceeding it reports unavailable evidence rather than
silently dropping the oldest dates. A manual `--since` subrange is diagnostic
and is identified as a partial observation, not the scheduled history's pass.

The **hardware completion deadline is 08:00 Europe/Madrid**. An immutable
worker with the older 04:00-07:00 contract must still meet its own narrower
window; its source is read as data, never edited or executed by the observer.
A commit from before #6269's move has that source at `tools/ci/nightly.c`. The
observer asks for the old place only when the API answers 404 for the present
one, and either answer must match its path, size and blob hash.
The **publication/reporting grace is two hours**, ending at **10:00 Madrid**.
That grace allows coverage evidence to arrive after hardware has finished; it
never extends the measurement window. The native job's completion time and
the coverage artifact's publication time are separate observations. A workflow's
`updated_at` can include hosted reporting after measurement, so it cannot prove
when hardware finished. A native job that completed late remains late even if
its full record subsequently arrives. An on-time native job with a late record
can gain confirmed measurement evidence while its reporting delay remains
visible.

**Evidence and verdicts.** Each expected date retains its pin SHA and
coordinator, measured SHA, exact run/attempt, declared coverage, native
qualification, hardware completion and publication observations. The latest
admitted snapshot attempt decides the date's current measurement observation,
as in the coordinator's snapshot report; a newer attempt awaiting evidence
cannot inherit an earlier attempt's success. Earlier attempts and their
failures, interruptions and recorded operator overrides remain in the report.

| Observation | Meaning |
| --- | --- |
| `complete-at-pin` | A full native measurement of the cycle's original pin has matching evidence and met the hardware deadline. |
| `complete-substitute` | A full native measurement of an eligible substitute has matching evidence, names the original pin and met the hardware deadline. |
| `failed` | The admitted snapshot failed, was blocked or otherwise did not meet the full measurement obligation; the evidence identifies the cause. |
| `interrupted` | The admitted snapshot was cancelled, timed out or otherwise ended without completing. |
| `not-attempted` | The observed cycle has no admitted snapshot measurement; the report distinguishes a missing pin from preparation alone. |
| `awaiting-evidence` | An admission is visible but its full, matching result cannot yet be established. |
| `evidence-unavailable` | The overall report cannot substantiate its cohort because a source read failed, is stale, is incomplete, expired or malformed, or exceeded a collection limit. Affected dates remain `awaiting-evidence`; none supplies a pass. |

A completed native measurement needs the exact attempt's valid coverage
record: `purpose=snapshot`, its cycle's `admit` request, the matching pin and
measured commit, `hardware=admit`, `coverage=full`, a full measurement
selection, `native_evidence=run`, `native=passed`,
`measurement_evidence=run` and a successful benchmark result. The matching
native jobs must also succeed within the worker's window. Historical
single-job records require exact-attempt job evidence and the attempt's start
time, so an inherited successful job cannot qualify a rerun. Version 2
campaign records explicitly support failed-job reruns: independently validated
earlier jobs from the same workflow run may be retained, and the latest
execution of each required job decides. A later failure replaces its earlier
success. The hardware deadline uses actual preparation/block end times, not
the later hosted collector's completion. The required blocks are the ones the
measured commit's own `nightly.c` declares, retained in the attempt's
observation; an unknown set completes no campaign. Missing or inconsistent identity
remains unavailable evidence.

The full selection is `measure=all`, or the existing snapshot convention
`measure=-` with `changes_result=skipped`: snapshots skip the selector, and
the native job defaults the missing selector output to `all`. The record
preserves that absence rather than synthesizing a selector result. An explicit
targeted selection, or a missing selection without a skipped selector, cannot
prove the full measurement obligation. The workflow contract is checked by
the C tool's source-policy fixtures.

The snapshot's deferred full hosted/sanitizer/fuzz preparation is reported
separately. An admitted snapshot may reuse plain hosted evidence and therefore
have `scope=plain`; that says nothing about the full native measurement's
coverage. A backlog's targeted success, its native smoke, a manual full run
without the cycle's snapshot identity, and the coordinator's result cannot
replace the daily obligation. The observer rereads coverage artifacts even
when the coordinator already harvested a missing-record fallback for that
attempt. A late record can therefore resolve awaiting evidence without
rewriting the immutable ledger or hiding the earlier observation.

**Collection and retention.** A current verdict requires a collection no more
than 15 minutes old and a retained coordinator ledger artifact published no
more than 36 hours old. The artifact's creation time supplies that publication
timestamp; a failed or cancelled coordinator can still retain useful evidence.
Collection has a 2,000-request and 720-second budget, with bounded input sizes
and pagination. Partial listings, exhausted limits, unreadable jobs or
artifacts, and stale sources are unavailable evidence, never empty successful
observations.

Collection runs newest first: each UTC day's dispatch listing, then that day's
snapshot runs, with a share of the budget kept for the closing listing. History
that outgrows the budget therefore loses its oldest cycles, not its newest
([#6095](https://github.com/buster14a/buster/issues/6095)). Each failure is a
**gap** with the cycles it can hide: a run's failure hides its own cycle; an
unread or malformed day hides every cycle through the next date, the latest one
a run created that day can belong to; a ledger or closing-listing failure hides
all of them. Cycles outside every gap keep their verdicts. The report opens
with the latest closed cycle's verdict, what collection spent and each gap, and
the job's annotation names that verdict. The
observation fails with exit 2 when any cycle's evidence is unavailable, else
with exit 1 when the latest closed cycle is not complete. An older cycle whose
failure is established can never complete, so the report lists and counts it
(`latest-complete`) without failing every later observation.

Settled runs are not read again. An observation seals each run whose every
attempt and record it read without a gap, and the workflow retains them as
`nightly-evidence-RUN-ATTEMPT`. A later one takes the newest such artifact of a
scheduled or dispatched observer run on `main`, and reuses a run only when the
current listing still shows the same attempt, target, times and result, and
the run was last updated over 24 hours ago; a rerun or any other change reads it
from the API again. The newest cycle is thus always read afresh. The report
marks reused attempts as historical evidence with their collection time and
observer. The measured commit's worker declaration is never sealed: each
observation derives it from the source. Evidence sealed by a different
`nightly-observe.c`, or a cut or malformed file, is not used, and a run whose
sealed rows are damaged or lack an attempt's facts or record is dropped, which costs only
repeated reads: after such a change, one or two observations rebuild it.

The report exposes its expected date range, collection time and
source limitations so that its own stale output cannot be mistaken for a
current pass. Multiple schedules permit later observation of a missed run;
they do not guarantee delivery of GitHub schedules. If no fresh observer
report exists, treat monitoring as unavailable and run the read-only observer
manually.

The workflow retains the report and its collected inputs for **90 days**.
These are replay inputs and observation receipts, not another nightly ledger.
Keep raw evidence needed longer in `buster-performance` before artifacts
expire. Once required evidence expires, an old date remains unavailable
unless retained inputs can substantiate it (sealed evidence does, while a
later observer keeps retaining it); the fixed start date does not
move to erase that gap. Replaying inputs uses their recorded observation
epoch and answers what was known then, not whether those inputs are fresh
today. See [the commands and deterministic
fixtures](commands/ci.md#observe-closed-nightly-calendar-cycles).

**Bounded recovery.** First inspect the exact cycle, pin, run/attempt and
failure, then record the operator's decision and reason on the associated
issue or run discussion. Keep that decision linked to the original observer
receipt and failed or interrupted attempt. The observer never retries a
measurement itself.

Within the original window, an operator may request **at most one full retry
for that cycle**, after checking that no admission is still running and that
the existing worker and coordinator bounds leave enough time in both windows.
Retry the existing immutable snapshot through its normal checks, retaining
its pin, full inventory and new attempt identity. Record the reason in the
discussion; do not use an out-of-window `override` to make a retry fit. An
early failure still consumes this retry allowance, and an unknown worker
window or insufficient time leaves the obligation incomplete.

After the hardware deadline, the missed calendar obligation stays missed.
Link a later successful full run as recovery evidence on its actual date;
neither it nor a later targeted completion repairs the earlier deadline.
A lost date with no admission follows the same path. An immutable historical
worker that contains a compiler or preparation failure remains historical:
its owner fixes a new revision, and a later eligible full cycle demonstrates
recovery. No recovery edits historical workers, weakens the inventory, widens
the window, or suppresses the original failure or operator decision.

The deterministic fixtures verify the observer's implementation without
hardware. Production completion and timely report delivery still require
separate observation after deployment; they are not established by these
fixtures.

## Sanitizer builds and detection policy

Diagnostic builds default to production `-O3`, with line information, frame pointers, PIE and
`-fno-sanitize-recover=all`. Ordinary and benchmark builds retain `-O3` and their
existing fixed-address link. `build.sh print-compile-flags` and
`print-sanitizer-flags` expose the actual arguments as NUL-delimited arrays.
Instrumentation is applied to every build unit and the final link; it cannot
be combined with the private baseline runtime used for QEMU smoke tests.
`BUSTER_SANITIZER_OPTIMIZATION=1|2|3` remains available for explicitly selected
diagnostic builds. The hosted compiler matrix runs at `-O3` throughout, without separate
`-O1` sanitizer rows. Its sanitizer rows and the fuzz items run on
merge-queue candidates and on the daily and dispatched runs, not on pull
requests, whose
hosted job is the plain `vector` row. (The standalone Wavefront fuzzer target
builds with clang at `-O0 -g`, like the Wavefront sanitizer driver.)
On daily and dispatched runs the sanitizer rows' job limit is 360 minutes and
each command's is 7200 seconds, while the plain rows have a 120-minute job limit
and a 600-second command limit. On pull requests and merge-queue candidates
every row has 15 minutes and 600 seconds, so a hung command usually fails by name
before its job's limit (#5963). That is best effort: the 15 minutes also cover
the draw's wait, the build and the uploads, so in a job that spent more than 5
minutes on those the limit comes first and the command goes unnamed.
`src/buster/tools/ci/changes.c` checks which events get which limits.

| `BUSTER_SANITIZER` | Checks |
| --- | --- |
| `none` (default) | Ordinary optimized build |
| `address` | ASan, UBSan, bounds, leaks, stack use after scope and return |
| `undefined` (manual only) | Standalone UBSan and bounds for targeted investigations |
| `thread` | TSan across the correctness inventory |
| `memory` | MSan with level-two origin tracking across the correctness inventory |

The `address` mode combines ASan, UBSan, bounds and leak checking in one build
and run; its detector probes verify each kind of failure before the full suite.
TSan and MSan retain separate builds because their runtimes cannot be combined
with ASan. Removing the standalone UBSan CI rows saves eight builds and suite
runs (two architectures, each row's shards) but removes an independent instrumented
execution: standalone UBSan has a different allocation layout and can continue
past failures that would stop ASan. `BUSTER_SANITIZER=undefined` remains
available for targeted investigation.
The checks cover the host compiler implementation. Generated machine code and
external reference tools retain their own execution and validation contracts;
bootstrap instrumentation does not instrument Buster's generated instructions.
Generated entry points do not carry Clang's function-type metadata prefix.
The native-call fixtures disable only the `function` check at their call
boundaries; ASan, the other UBSan checks and MSan remain enabled there. A separate
incorrect-function-type canary proves that normal host calls retain this check.
The source call-graph capture omits bootstrap sanitizer/coverage instrumentation,
whose runtime calls and generated globals are outside the source graph; its
analyzer still runs inside the instrumented compiler.
The other resource-exhaustion fixtures retain their cases and output/fallback comparisons.
ASan, UBSan, MSan and TSan builds inject compiler-owned arena-reservation and
lane-start failures in place of process-wide address-space/process limits. ASan,
MSan and TSan need room for shadow/fake-stack memory and runtime threads; even
standalone UBSan needs address space to report allocation failures. In particular,
`RLIMIT_AS=0` caused the UBSan runtime to overflow its stack and fail to mmap its
diagnostic buffer instead of reporting the compiler's intended reservation failure.
Ordinary builds retain the actual OS-limit tests. Their reservation check's child
maps 1 MiB of stack before it lowers `RLIMIT_AS` to 0, which stops the stack
growing too: with only the pages its parent had mapped, the driver's 212 KB frame
faulted in cloud containers (#4527); a signal death is reported as one. No detector is disabled for these
cases; injection controls are absent from normal builds. The injected limits are
process-wide, since lanes reserve arenas and start on their own threads.
A few fixtures run generated programs with FS pointing at the program's own TLS
block. The detectors reach their per-thread state through FS, so the code that runs
in that window (the link tests' libc stand-ins and C-runtime startup) takes no
sanitizer instrumentation. Outside that window the fixtures stay fully
instrumented.
TSan also kills a child that starts a thread after a fork from a process of
several threads, so under it `test-lanes`' child forked from a session's lane 0
(#905) runs a group of one.
TSan doesn't see an access wider than 16 bytes, which its pass leaves without a
call, and the rows build at `-O3`, where a loop's loads are often 32 or 64. So a
passing row doesn't show that vectorized code has no race: it passed for as long
as #6628's was there, which an `-O1` build reports on every link with two lanes
or more. For a change to what the lanes share, also run its tests in a build with
`BUSTER_SANITIZER=thread BUSTER_SANITIZER_OPTIMIZATION=1`; explicit AVX-512
accesses stay unseen at any level.

Every command runs in every row. The TSan and MSan rows' exception, the
checking comparison of the compiler's own `main.c` and its `-c` compiles, which
needed more memory than a hosted runner has, went with the C compile path
(#5156).

`src/buster/tools/ci/sanitizers.c` replaces inherited runtime options with a fixed fatal
policy and matching symbolizer. Deliberate faults prove each enabled detector,
its failure exit code and source symbolization before the full suite starts.
These proofs use a separate directory. An unconditional report audit rejects
diagnostics from the actual suite even when a negative test expected its child
to fail. The libFuzzer crash-replay proof's planted abort writes its stack traces
to a directory of its own, and each one must name the probe's source. No
suppression file is used, and every command runs in every row. Reports,
detector proofs and compile commands are
retained as workflow artifacts.

Every sanitizer row and fuzz campaign first runs `src/buster/tools/ci/sanitizers.c host`,
after `src/buster/tools/ci/setup-hosted.c` and before the build, so that a report caused
by the runner can be traced to its host (#2060). It logs `uname -r`, one CPU's
model name and `flags` line, the `Seccomp:`, `Seccomp_filters:` and
`NoNewPrivs:` lines of `/proc/self/status`, `kernel.yama.ptrace_scope`, and the
container and VM that `systemd-detect-virt` reports, with the container marker
files and PID 1's `container=` variable. A missing file or tool prints
`unavailable`; the command always exits 0 and the step continues on error. It
changes no option and no audit: every non-empty report still fails the job.

For example, on a supported Linux host:

```sh
BUSTER_HOST_ARCH=vector BUSTER_SANITIZER=address ./build.sh
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/compiler test-lanes
```

Use the owner's `cores` budget where installed and the shared hardware lock on
Benchpress, as described in `AGENTS.md`.

## In-process coverage-guided fuzzing

```sh
BUSTER_FUZZ_AVAILABLE=1 ./build.sh
./build/compiler --fuzz -seed=133 -runs=10000 -max_len=65536 \
    -artifact_prefix=/absolute/crashes/ /absolute/corpus/
```

Fuzz builds default to the combined `address` mode at `-O3`. Every compiler unit receives
`-fsanitize=fuzzer-no-link`; the link uses Clang's matching no-main libFuzzer
runtime. `--fuzz` hands control to `LLVMFuzzerRunDriver` before ordinary command
dispatch, preserving engine options, coverage, mutation, crash artifacts,
minimization and replay. Other compiler commands continue to work in that
executable. A missing runtime or incompatible TSan configuration is an error.
Where LeakSanitizer is linked, `--fuzz` and the compiler's own fuzzer
(`src/tests/compiler/fuzz.c`) first run one recoverable leak scan,
before the engine arms its `-timeout` alarm. LeakSanitizer's one-time ptrace
probe forks and waits without retrying `EINTR`, and libFuzzer's `SIGALRM` has
no `SA_RESTART`, so an alarm during that wait printed a false "ptrace appears
to be blocked" report that failed the audit (#2060). A leak the early scan
finds is still reported and still fails the job.

The default original callback in `src/tests/fuzz.c` accepts inputs up
to 64 KiB and dispatches by input magic into the linker's readers (#5386): ELF
inputs through `import_elf` (`ET_REL` and `ET_DYN`), `import_library` and the
`linker/resolve.c` object section, symbol and group parse; `!<arch>` and `!<thin>`
archives through `import_archive` and `import_archive_lazy`; zlib and zstd
streams through `inflate_zlib` and `zstd_decompress`; and every other input
through `import_script`. Each input gets its own bounded 16 MiB arena, released
before the callback returns, and decompression output is bounded to 1 MiB.
Malformed files, archives, scripts and compressed streams are normal inputs; a
crash or sanitizer report is a failure. Nothing is read from or written to
files, and input-derived machine code is never executed.

To replace the callback while retaining the same instrumented compiler and
driver, provide a C file that defines
`int buster_fuzz_test_input(const uint8_t* data, size_t size)`:

```sh
BUSTER_FUZZ_AVAILABLE=1 BUSTER_FUZZ_ENTRY=src/tests/fuzz_entry_override.c ./build.sh
./build/compiler --fuzz -runs=100 /absolute/elf-corpus/
```

The file is included in the driver unit after the module interfaces, so it can
call their APIs directly. Its definition is that unit's alone (#4616): every
other unit's command is the same for every entry, so one fuzzing tree serves
them all, and switching `BUSTER_FUZZ_ENTRY` recompiles `main.c` and relinks.
The shipped override exercises the ELF object/shared header reader as a fast
build-override proof. Do not retain borrowed input pointers after the callback
returns.

The Wavefront C17 engine has its own single-translation-unit libFuzzer target,
`src/tests/compiler/fuzz.c` ([the checks guide](commands/wavefront-checks.md#c17-fuzzer-toolswavefrontwf_fuzzc)): it is
built with clang alone at `-O0 -g` for the explicit vector target,
`-fsanitize=fuzzer,address,undefined`, `-DBUSTER_WF_CHECK_LABELS=1` and the host
flags `./build.sh print-host-flags` prints, then fuzzes with `-max_len=8192
-timeout=5 -rss_limit_mb=4096`. It reuses one `WfEngine` initialized on the
engine slab, compiles each input through
`wf_load_source_buf_into_slab` and `wf_compile_memory(&eng, false)` into memory
with no disk I/O, and clears per-input engine state between inputs. Its corpus
is all 229 `.c` and `.h` fixtures under `src/samples/compiler/`; `.o`, `.so`, `.a`,
script and compressed-debug seeds cover the linker target. Setting
`BUSTER_WF_FUZZ_PROBE=1` enables its planted exact-input abort for the
crash-preservation and replay proof.

Hosted CI runs two fuzz items with seed 133 in parallel on separate drawn
candidates of `drawn.yml`'s `fuzz` row (#5468):

- `fl1` (linker) builds the compiler once for the explicit vector target and
  runs the expanded default-entry campaign, the `tests/fuzz_entry_override.c` campaign
  (100 inputs, the build-override and entry-proof contract) and the
  `tests/fuzz_entry_probe.c` planted crash/replay proof. A merge-queue candidate restores
  verified first-parent compiler objects through `src/buster/tools/ci/parent-objects.c`
  where eligible. The default corpus seeds a relocatable object, a shared
  library, an archive, a linker script and zlib/zstd streams made from real
  debug information.
- `fw1` (Wavefront) builds `src/tests/compiler/fuzz.c` with clang for the same
  target, seeds it from `src/samples/compiler/`, fuzzes it, and proves its planted
  crash preservation and exact-input replay with `BUSTER_WF_FUZZ_PROBE=1`.
  `hosts.yml`'s `v3-5` does the same for the AVX2 version, on any runner and at
  `-O1`; the queue's coverage check requires it by its job.

Merge-queue candidates (main pushes before the queue) run 10,000 inputs per
fuzzer; scheduled/manual runs use 100,000. A failed item stops its candidate's
later steps and the verdict requires one passing qualified execution of both
`fl1` and `fw1`. Every run keeps each campaign's corpus, crash inputs, logs and
the sanitizer reports and detector proofs (`RUNNER_TEMP/fuzz-*`); a failed run
also keeps the executables, `build/compiler`, the compile commands and
`fuzz-wavefront/wf_fuzz`. The campaigns must pass before hardware
qualification can start.

## Wavefront gates on hosted runners

The wavefront compiler's fifteen default gates (`src/tests/compiler/gates.c`, [guide](commands/wavefront.md#wf_gates)) run on
every pull request and merge-queue candidate that changes code, and on every other run whose hosted rows run (#5466):
9700x.yml's `wavefront` job, `Wavefront gates`, beside the rows, is drawn.yml's `wavefront` row, whose items `w1`,
`w2` and `w3` draw an AVX-512 runner each as the rows' items do ([the vector row](#the-vector-row)); a pull request therefore draws four
items, `n1` and `w1` to `w3`, 3 candidates each. Where the test job runs the sanitizer configurations (merge-queue candidates
and the full scope), `drawn.yml`'s `configurations` input switches the `wavefront` row to `wavefront memory thread`
(#5467): `w1` to `w3` (the fifteen gates, now with LeakSanitizer enabled in `san`), `m1` (`wf_gates --only msan,equiv --other-arch v3`:
MemorySanitizer with origins over `--test`, every corpus and the `batch` fixtures; and the plain drivers'
[machine code against clang's](commands/wavefront-equiv.md), here because `m1`
ended first of its row, at 150 s, about 120 s before the last one, on 24 December 2026) and `t1` (`wf_gates --only tsan,csmith,number,gen,kernels`:
ThreadSanitizer on `--wf-pipe` across SQLite at four tile sizes, Lua's units and `raddbg_main.c`, checking every object
against `buster-cc`; and [Csmith's programs for fixed
seeds](commands/wavefront-optimizer.md#differential-runs-wf_opt_diff-5524) through the plain drivers, here because `t1` ended 130 s
before the queue's last job on 22 December 2026; [the integer code for floating
constants](commands/wavefront-checks.md#floating-constants-wf_number_test-6274), #6274; and [generated expressions and
initializers](commands/wavefront-checks.md#generated-expressions-and-initializers-wf_gen-5638) against clang and gcc, #5638; and the checker's own
test, [the vector kernels and the vector layer](commands/wavefront-kernels.md), #6507). Together with the linker pool's `n1`, `a1`, `t1`, `m1`, a merge-queue candidate runs 9 items
(27 draw-1 candidates) in two drawn rows, each with its own verdict. Each `m1` and `t1` item runs
`src/buster/tools/ci/sanitizers.c host`, `configure`, `probe` and `audit` so fatal symbolized proofs and child-report
auditing
apply as on the linker sanitizer items. The `w1`, `w2` and `w3` items build `wf_gates` with the pinned Clang and share its gates:

```sh
"$RUNNER_TEMP/fetch-pinned" wavefront "$RUNNER_TEMP/wavefront-inputs"
# w1 keeps the three drivers for the comparison. Without --keep-tmp, w2 uses --only build,san, and w3 uses
# --only build,self,calls, and --only build,self on a pull request.
"$RUNNER_TEMP/wf_gates" --except self,san,calls --keep-tmp --arch vector --inputs "$RUNNER_TEMP/wavefront-inputs" --clang "$(command -v clang)" \
  --tmp /dev/shm/wf_gates --require-qemu
```

On the same AVX-512 runner, w1 also runs `--only build,versions --arch v3 --linker clang` in
`/dev/shm/wf_gates_v3`, with `--keep-tmp --require-qemu`, except on a pull request. `versions` compares the drivers in both
directories with `wf_host_diff`: a sample of their objects, `-march`'s levels, their messages and their C++ output. `m1` compares the objects of every unit
that `equiv` judges. [What w1 builds, who builds the rest, and why `equiv` runs once](ci-wavefront-builds.md) (#6507).

<a id="queue-only-checks"></a>**What a pull request leaves to the queue.** Three checks run on merge-queue candidates and on every other run, and
not on pull requests: the AVX2 jobs (`hosts.yml`), `w1`'s comparison of the Zen 5 and AVX2 output, and `w3`'s `calls`.
Between December 22 and 28, 2026 they and other new gates took a pull request's median run from 5.2 to 10.4 minutes, and
a pull request ran CI 3.2 to 3.7 times. Of the 16 pull request runs that failed from December 26 to 28, these checks
alone found the fault in one. A missing AVX2 form of an intrinsic still fails on a pull request: `w1` checks the vector
layer and every use of it before its gates. `qualification.c` requires that a pull request skipped the AVX2 jobs and that
a candidate passed them. [The wavefront guide](commands/wavefront.md#wf_gates) has the commands that run them before the
queue does.

**Three items (#5966).** The gates take all four CPUs of a runner almost all the time, so an item only ends earlier with fewer of them. On
December 28, 2026 `w1` with `self` and the C++ checks took 215 s of a pull request's gates, and `w2` with `opt` and `san` 207 s, and these two
ended last. On four CPUs of a container the two took 285 and 230 s, and the three that replaced them 181, 182 and 170 s (241 s with `calls`):

| Item | AVX2 | Gates | Why together |
| --- | --- | --- | --- |
| `w1` | `v3-1` | all but the others' | Every driver is built here, which the comparison needs |
| `w2` | `v3-2` | `san` | Its sanitized builds are nobody else's |
| `w3` | `v3-6` | `self`, and `calls` except on a pull request | Both use the C drivers |

On a candidate `v3-3` has the AVX2 `calls`, beside `msan`. In the `plain` scope, which has no `v3-3`, they are `v3-6`'s.
On a merge-queue candidate `w1` takes longest, with the comparison, and then `w3`, so they are the first to get a runner. `w1` and `v3-1` name what they leave out, so a new default gate
runs on both until assigned elsewhere. `src/buster/tools/ci/changes.c` checks both splits and rejects a missing or repeated gate.

`--arch vector` builds the drivers, the ASan+UBSan driver with the label check and `buster-ld` for build.sh's
`print-host-flags` target, which every drawn runner runs; the gates' executables link with that `buster-ld`. The `skip`
gate compares the trace skip census of SQLite, Lua, musl and c-testsuite with the reviewed lists under
`src/samples/compiler/skip_census/`; RAD is excluded because its system/GUI headers are not pinned. The `objcheck` gate (#5837) runs in `w1`. The RAD
Debugger compiles against the runner's Ubuntu headers (`--rad-system-headers`, taken because the checkout has no frozen
`headers/`). The `self` gate's `buster-wf --test` is `w3`'s vector kernel evidence ([hosted
coverage](hosted-coverage.md)). The items install no LLVM static libraries (`BUSTER_HOSTED_LLVM_LIBRARIES=0`): they build
with clang alone, never the compiler's CMake tree. `--require-qemu` fails the gate if `qemu-x86_64` is absent, so a
runner image without `qemu-user` can't pass with the CPU-start check skipped.

Its inputs are the preparation's wavefront bundle (`prepare-hosted-tools.yml`'s `prepare-wavefront` job, beside the
main one, when its caller passes `wavefront: true`; `src/buster/tools/ci/hosted-offline.c` with
`BUSTER_HOSTED_SET=wavefront`):
the apt closure of setup-hosted.c's packages and the RAD Debugger's build packages (pkg-config, FreeType, X11, Xext,
Xfixes, Xrandr, GL, EGL), `qemu-user`'s `qemu-x86_64` for the start check on CPUs without AVX-512, Csmith for the `csmith` gate, and in its `ci`
directory the corpora `fetch-pinned wavefront` reads through their pins (the
frozen SQLite and musl archive, c-testsuite's commit, Lua 5.4.8's archive and the commits of the RAD Debugger, zlib, libpng and PCRE2), about 32 MB.
It is an artifact of its own, `wavefront-inputs-RUN-ATTEMPT`, so that no other job downloads or installs it; main's
own runs of the preparation seed its two caches. The item reads it with `BUSTER_CI_OFFLINE=1`: a missing or altered
input fails, and nothing is fetched. `hosted-inputs-drill.yml` sets the item up and reads its corpora with Ubuntu's
mirrors, Lua's host and GitHub's sources down, and prepares the bundle warm with every source down.

A failed run keeps `/dev/shm/wf_gates` (every gate's log, the executables it built and the objects it compared), the
gates' output and any sanitizer reports/probes as the `wavefront-gates-ITEM-ATTEMPT` artifact. The aggregate counts
the job with the rows: both pass or both
are skipped (`src/buster/tools/ci/qualification.c`'s `qualification_tests`); a candidate's coverage requires its one
verdict, `Wavefront gates / Vector row verdict (wavefront)` (`src/buster/tools/ci/nightly.c`), and `stop-wavefront`
cancels a failing candidate's run. `src/buster/tools/ci/changes.c` pins the job, its preparation and its steps.

On the 9700X, `benchmark-prepare` stages `fetch-pinned wavefront`'s input layout into the immutable campaign directory
from the runner's verified cache (reusing `/var/lib/buster-9700x/corpora/preprocessor-391e729af658` as the corpus
when present) and runs `./build/wf_gates --inputs <campaign>/wavefront-inputs` with the default `znver5` target before
any benchmark can start. Those native jobs run the Zen 5 version and don't need `qemu-user`; they don't pass
`--require-qemu`. The `wavefront` measurement block reads the same staged corpora for `wf_bench` (using the
host's system RAD headers when the staged checkout has no frozen `headers/`), with the built `buster-cc` and
`wf_bench` binaries that `build-benchmarks` and the hosted Zen 5 bundle produce alongside `build/compiler`,
`buster-ld`, `buster-wf` and `wf_gates`; `changes.c`'s `wavefront` benchmark selects them for Wavefront-only changes
and skips linker-only changes.

## Hosted toolchain delivery

See [the hosted toolchain guide](hosted-toolchain.md) for verified preparation, the digest-pinned GHCR mirror and its promotion, cache/handoff recovery and offline shard installation.

## Requested PR benchmarks

An ordinary PR, its later pushes, and the merge queue continue to use hosted
correctness independently of optional timing. An explicit comment on an open,
ready PR targeting `main` can request measurements on the existing 9700X.
The commands are the complete comment, case-sensitive, with at most one final
newline. A quoted command, a command embedded in prose, additional flags, or
multiple commands is not accepted.

| Comment | Selection and result |
| --- | --- |
| `/bench` | Existing `src/buster/tools/ci/changes.c` selection for the pinned PR change. Documentation-only changes can select nothing; that is reported as unmeasured and schedules no native job. |
| `/bench assembler` | The named benchmark or group from the existing selector vocabulary. Unknown names get the allowlist. |
| `/bench wavefront` | Paired `wf_bench --pair` runs of the head and base `buster-cc` on the pinned SQLite, Lua 33-unit, musl 1,336-unit, c-testsuite 220-unit and RAD corpora, with SMT-sibling and CPU-pinning checks. Each arm runs from a fresh copy of its executable (`--copies 1`, #5789) and is built with its own tree's `src/buster/app/drivers.flags`; the row says when a tree has none and got the fixed copy (#5964). The harness is the controller's `wf_bench`, whatever the head's is (#5992). |
| `/bench compare` | The selected recipes on pinned base/head/base-control binaries, with matched warmups and repeated Williams ordering through the existing `time-runs` tool; Wavefront recipes use paired `wf_bench` arm rounds and report their after-itself medians. Their base control (`main-again`) runs from a copy of its own, so it also measures how far the same bytes in another file read ([`wf_bench`](commands/wavefront-timing.md#timing-and-code-placement-wf_bench-wf_padc)). One copy an arm exposes that noise without averaging it out, so these numbers alone do not clear a borderline 1% difference. |
| `/bench full` | The comprehensive existing native measurement inventory, including conditioned and external-harness recipes. It does not rerun every hosted sanitizer just to collect optional numbers. |

### Permission and code review

The requester must currently have repository `write`, `maintain` or `admin`
permission. Being the author, an organization member, or having an association
label in a webhook is insufficient. Fork PRs, drafts, closed PRs and PRs
retargeted away from `main` are refused before native admission.

A PR whose head or base is from before the files moved (#6269) is refused too,
with the way to bring it over ([restructure](commands/restructure.md)). The
selection and the harness check below know today's places alone: in an older
revision they would find nothing to measure, or another benchmark. The tools that
you start yourself (`wf_bench --sweep`, `--linker` and `--build-times`,
`same-code`) and the nightly build revisions of either layout.

Code trust is a separate condition. Before posting the command, establish one
of the following against the exact head SHA:

- An `APPROVED` GitHub PR review from a different current repository writer.
- A GitHub PR **review** with state `COMMENTED`, tied to the exact commit, whose
  complete body is `Reviewed for shared runner: FULL_HEAD_SHA`. This explicit
  review attestation can be submitted by the PR author, so a sole maintainer
  can review their own changes. It attests that the entire revision, including
  its build scripts and generated tools, has been reviewed for execution on
  the persistent shared runner. An ordinary issue comment is not a review.

The review must precede the request. A later approval needs a fresh command.
Dismissals and later decisive reviews replace earlier trust from that reviewer;
a current trusted `CHANGES_REQUESTED` review vetoes admission. Current
permissions, review state and PR state are checked again before each native
block. Authorization of the `/bench` comment itself never supplies code trust.

### Identity and request lifetime

`bench-request.yml` runs control code from the event's default-branch commit.
A first hosted probe rejects malformed or untrusted requests before they can
occupy a per-PR concurrency slot. The admitted request pins the PR head and
base commits and trees, controller commit, recipe and corpus digests, changed
paths, exact selection, original comment and requester. The recipe digest
covers the native workflow, CI helpers, performance readers/plans and the
`time-runs` protocol. External harness revisions remain the existing exact
pins in the workflow; the corpus keeps its existing content checks.

GitHub's `issue_comment` payload does not contain a historical PR head. The
hosted probe records when it first reads the live PR revisions. The required
review predates the comment and names that head. If either revision or the
target branch changes while the request waits for its admission slot, the
request is stale and needs a fresh comment. The worker checks the same pins
before each block, and historical observations retain their original SHAs.
The measured candidate is the **PR head**, distinct from a prospective merge
or queue candidate.

One fresh command authorizes one worker attempt. Re-running an Actions run or
editing an old command does not create authorization. Identical pending/active
requests are deduplicated. A newer admitted request supersedes older optional
work for that PR; an older command delivered late cannot cancel newer work.
Other PRs have independent request ownership and share the existing host lock.
The hosted claim job authenticates an older worker's workflow, source request,
PR and receipt before cancelling it; it cannot cancel nightly or correctness
work through this path.

Requests expire two hours after creation. An orphaned pending receipt whose
upload/worker was lost no longer deduplicates a new comment after that lifetime;
replaying the original comment remains forbidden. A full request has a
six-hour cooldown per PR, including failed/cancelled attempts. Native admission
is closed during the 02:00–08:00 Europe/Madrid nightly reservation and for the
preceding 30 minutes. A request that waits into that reservation is refused
under the lock before preparation; request it again after 08:00. No nightly
snapshot, first-parent backlog entry, reservation, or deadline is removed.

### Execution and evidence

`bench-run.yml` is triggered only by a successful command workflow, with no
PR, merge-group, push or schedule trigger. Its hosted resolver validates the
source workflow ID/path/event/repository/default branch, original run attempt,
controller ancestry and the exact bounded request artifact. Artifacts are data:
only named members are read, and extra/duplicate/traversal members, identity
changes, oversized data and missing evidence are rejected. A serialized hosted
claim binds one worker to the receipt. The native jobs have read-only repository
permissions; only hosted jobs can post comments or cancel superseded optional
workers. `bench-report.yml` is a distinct completion workflow, avoiding a
workflow-trigger loop and reporting cancellations as well as successes.

**A comment that asks for nothing starts no reader** (#6529). Its command run
is skipped, so its worker is too, and the worker's definition on `main` then
ends the run's title with `no-request-v1`. `bench-report.yml` leaves its job out
only for a first attempt of a worker that was skipped and has that marker. The
marker needs the *first* attempt of the command to have been skipped, and the
reader accepts a request only from a first attempt that succeeded, so there was
nothing for it to find. A skipped worker alone doesn't prove that: running an
accepted command again starts a worker that skips, and its reader can still end
the request that the first attempt accepted. Every other title, one from
before the marker too, and every other result keeps the reader.

The worker extracts the existing scripts from the **pinned trusted**
`.github/workflows/9700x.yml`, using a deliberately limited parser that rejects
unknown conditions, environment substitutions and execution forms. It never
executes command text from a comment, artifact, or candidate workflow. The
full inventory includes conditioned samples and external references, not just
the plain `measure` list. At most eight blocks run, one at a time per worker.
Every block is a separate native job, so the existing runner hook releases the
real shared lock between blocks. There is no nested-lock release or new
priority controller.

Each block uses the existing pinned Clang 23.1.4/toolchain staging,
`build-benchmarks` CPU-budgeted preparation, explicit `znver5` target and
AVX-512 eligibility check, and native smoke inventory for both binaries. Base and candidate are built once per block. The existing
9700X recipes retain their CPU placement, internal repetitions, conditioning,
reference tools and checks. Both sides run in the same pinned controller
source directory; a source edit must not change a benchmark's workload between
sides. A candidate's benchmark/profiling implementation changes make
a generic comparison incompatible rather than a claimed compiler speedup.
The protected-main base supplies the matching `time-runs` collector, so the
candidate does not supply its own sample-accounting executable. The collector
runs with `--uncounted` and opens no hardware counters: the report takes wall
time alone, and counters inherited by every process of a recipe left too few
of the 9700X's five free ones to steps that count processes of their own,
which failed `measure-tier1-rows`' lexer rows in a full request (#1432).

Default/named/compare requests use one warmup and three measured rounds per
recipe group. A comparison adds the repeated base control in Williams order.
Full requests use one outer measured round plus warmup; the existing recipes
keep their own repetitions. Reported outer values are **complete recipe process
wall times in milliseconds**, including startup, validation, internal sampling
and any external reference tools. They are distinct from the kernel throughput
rows retained in each invocation's raw output. Repeated process samples of one
binary are not independent code layouts.

Each native job has a 25-minute Actions bound. Its supervised execution is
limited to 18 minutes for selected/named/compare work and 23 minutes for full
work, including preparation, with cleanup afterward. Existing per-step bounds
are retained; otherwise a recipe step is bounded to six minutes. The shared
build supervisor forwards cancellation and reaps descendants before worktrees
are removed. As in native bundle qualification, both revisions run with
`BUSTER_EXIT_HELPER=0`, which keeps address-space teardown in the process being
measured and prevents it from overlapping the next sample. The block receipt
records this setting. Interrupted or failed blocks remain incomplete and
contribute no passing comparison.

The result comment includes exact source/tree identities, selection/recipe
identity, base/PR medians, units, signed deltas, sample counts, observed ranges,
base-control drift, run/artifact links, stale state and unavailable cases. For
latency a negative delta means lower observed time, but no generic delta is
labelled a regression or improvement: ranges are not confidence intervals and
these rows have no calibrated regression budget. The hosted reader reconstructs
expected coverage from the original controller, checks every record's identity,
verifies the raw timing resource size/digest, and replays that controller's
reader to reproduce values, ordering, warmups and exit status. Missing artifacts
cannot shrink the expected coverage or manufacture a complete result.

A comparison's checker group, which reused the paired SQLite checker's capture,
plan and #2037 reader, went with the C compile path (#5156). Host identity, binary/configuration digests, lock owner, process/load
snapshots, smoke outcomes, per-invocation logs and incomplete captures stay with
the block. The existing all-core stray-process detector surrounds each cohort;
its existing half-a-CPU rule makes detected interference incomplete. An absence
of detected strays does not establish perfect isolation: snapshots can miss
short-lived interference. Inspect the retained diagnostics and the applicable
control/uncertainty evidence before making a performance claim.

Artifacts are retained for 90 days. Preserve long-lived raw measurements in
`buster-performance/docs/measurements`, not this repository. An unavailable or
expired artifact produces an unavailable report, never reused numbers from
another head. A deleted/edited command revokes future execution but does not
prevent the immutable receipt's historical result from being finalized.

### Activation, recovery and local checks

The new workflows become comment handlers after they reach the default branch.
The native job uses the existing `buster-9700x-service-dispatch` runner group.
If that group restricts allowed workflows, an administrator must authorize
`bench-run.yml` on protected `main`; allowing `9700x.yml` alone does not grant
a different workflow access. Keep the same runner hook and shared lock. Hosted
fixture success does not establish that this organization-level allowance or
native acceptance has been exercised.

After an incomplete, stale, expired or failed attempt, read its result and raw
logs, fix the cause, review the new exact head if it changed, and post a fresh
command. Do not retry by rerunning the Actions workflow. A failed build/smoke,
unsupported recipe form, incompatible collector/harness, absent prerequisite,
lost lock-time eligibility or exhausted block budget produces no passing
performance result. The existing manual full dispatch and nightly paths remain
available.

With `BUSTER_ZEN5_BUNDLES=on`, eligible requests prepare one immutable head/base
pair on hosted runners, then verify and install it during a bounded Benchpress
job. Every block verifies that installation and releases the shared lock when
it ends. The hosted report checks that the blocks used the same runtime
digest. See [the bundle rollout gate](ci-builds.md#nightly-and-requested-benchmark-consumers).
Production acceptance of #1432 still requires real selective, named, comparison
and full requests, their returned evidence, and observation of the shared
runner and nightly obligations.

Run the network-free request/selection, workflow-boundary, evidence-replay and
recipe fixtures locally or in the existing hosted CI glue job:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/bench-request.c -o /tmp/bench-request-test && /tmp/bench-request-test
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/bench-run.c -o /tmp/bench-run-test && /tmp/bench-run-test
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/evidence-fixtures.c -o /tmp/evidence-fixtures-test && /tmp/evidence-fixtures-test build-benchmarks
```

The first two build their C tools with warnings as errors and exercise malformed
commands, permission/review changes, forks, closed/retargeted PRs, SHA/tree
changes, duplicate/competing requests, expiry/cooldown, hostile archives,
missing/partial/corrupt observations, wrong ordering and hosted/native permission
separation. Existing selector, qualification and nightly fixtures continue to
check that required PR/merge-group correctness never depends on optional
hardware.
