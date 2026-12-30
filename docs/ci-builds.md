# Benchmark compiler preparation

The 9700X campaign verifies or prepares its current compiler and comparison
base before its native correctness and measurements. The pragma oracle, the
frozen corpus and its trees, the checker placements and the Tier 1 and
generated-program harnesses it also prepared went with the C compile path
(#5156).
Build scheduling follows the [CI admission policy](commands/ci.md) and the
shared host lock.

## Immutable hosted Zen 5 bundles (#2035)

`src/buster/tools/ci/zen5-bundle.c` prepares a separate measurement product on a hosted
runner. It retains the existing build barrier below: one current/base batch,
one base shared by every requested comparison, and the same ordinary
executables. It does not extend the portable vector
correctness product's contract (`hosted-product.c`, #2032).

The [representative Benchpress capture](https://github.com/buster14a/buster-performance/tree/e6cf43e4e19a5d1d7b1f8ceea949fe32ad7b1bae/docs/measurements/zen5-bundle-2035-2026-12-02)
verified 200 compiler cases and the oracle's version and pragma cases. It
records source paths, target probes, runtime differences and the actual
manual lock holds. The rollout setting remains gated on before/after CI
runner-hook accounting for the new consumers.

### Producer and identity

`.github/workflows/prepare-zen5-bundle.yml` runs entirely on Ubuntu hosted
resources. `setup-hosted` installs the exact releases in `hosted-tools.lock` from
verified archives once, and the producer reuses that verified installation
instead of extracting it again. It freezes a private C sysroot before building,
and uses explicit
`BUSTER_HOST_ARCH=znver5`, `Release`, `BUSTER_DEBUG_INFO=0`, `BUSTER_LINKER=lld`
and the sysroot's GCC prefix. The sysroot consists of the resolved hosted
`libc6-dev` and `linux-libc-dev` files, GCC's startup objects, static support
libraries and headers. Its package versions, contents and retained notices
travel with the product. A content digest pins this resolution for both
revisions, and preparation verifies the same digest after building. The
producer also builds `buster-wf`, `buster-cc`, `wf_gates` and `wf_bench` for
`znver5` alongside `buster-ld` and `build/compiler`; `measurement-bundle`
requires all six executables on each side of the bundle.

A generic hosted CPU cannot safely execute this build unless it passes the vector
row's probe, or at all where the base is from before #5827 and is `-march=znver5`, and the build doesn't run the compiler it links
(it baked tables with it until #5396). LLVM splitters remain host tools. No target compiler
executes during preparation, packing, transfer or installation. An older base
that lacks the explicit sysroot interface is rejected; it is never silently
built against the preparation machine's default headers or libraries.

The closed, versioned identity records repository, workflow run and producer
attempt; current/base commits and trees; placement scheme; target,
configuration; toolchain and sysroot content digests;
recipe digest; and exact harness pin. The bundle contains:

| Path | Contents |
| --- | --- |
| `head/`, optional `base/` | Each revision's complete tracked source/resources, `build/compiler`, `build/buster-ld`, `build/buster-wf`, `build/buster-cc`, `build/wf_gates`, `build/wf_bench` and requested placements inside `build/placements/` |
| `toolchain/`, `sysroot/` | Pinned compiler/resource headers/linkers/build tools and the explicit C build root |
| `harness/` | The exact branch-sizing harness pin and its revision record |
| `records/` | Effective configuration, compile/link commands, target probes, source identities, generated input digests, package provenance and preparation costs |
| `identity.tsv`, `files.tsv` | Canonical identity and exact file inventory with mode, size and SHA-256 |

Source paths matter: the compiler resolves its own headers from its real
executable's path and the last `/build/` component. Both revisions and every
placement keep that layout after relocation.

### Nightly and requested benchmark consumers

`measurement_bundle=bundle` in `9700x.yml` pilots the consumer. Set the
repository variable `BUSTER_ZEN5_BUNDLES=on` after reviewing the comparison to
enable `auto` for eligible nightly states and the `/bench` request worker.
Nightly states and requests pinned before the sysroot build interface retain
host preparation. `measurement_bundle=host` selects that path for a new
manual campaign. A request resumes only the preparation it originally sealed.

The two consumers wait for the successful hosted producer before requesting
Benchpress. Under the existing runner lock they verify and install the
archive, check the exact head/base trees and placement selection, probe the
native CPU and OS state, then run each binary once on CPU 2.
The installed binaries and resources have a separate digest
for the native campaign to verify when blocks start and finish. The requested
worker installs once and shares that exact head/base pair across its blocks.
The producer runs each revision's own check of whose each source file is
(`build-regression --ownership-only`) and seals the passing records. The nightly
campaign reads the head's record for that inventory item and runs the
remaining full inventory or vector smoke against the measured binary.
Missing or changed inputs fail the selected bundle path. Restoring a saved
campaign also verifies that the installed runtime carries its passed ownership
record, rejecting an older or incomplete runtime explicitly.

Native preparation evidence records the hosted build, archive verification,
activation costs. Use the actual acquisition and release lines
from both runner hooks for lock occupation, with native correctness and the
measurement blocks reported separately. GitHub step timestamps identify the
transport span. Time spent running a measured compilation stays on Benchpress.

Publication is a same-filesystem rename after successful head/base
completion, resource verification and packing. The upload step runs only on
success. Failure or cancellation reaps the build groups, removes the recorded
base worktree, and publishes no success digest or partial handoff. The final
artifact contains `bundle.tar.zst` and `identity.tsv`; its name includes run
and producer attempt. The producer's outputs supply independent SHA-256
values for both files.

### Offline verification and qualification

The consumer receives the successful producer's artifact name and both
digests through job dependencies. Benchpress uses bounded parallel GitHub
artifact ranges and verifies the reassembled ZIP against GitHub's published
digest before reading its two expected entries. Staging checks free space on the
volumes it uses. Transfer can use `/tmp` tmpfs for the ZIP when the normal volume
only has room for the published download. Assembly retires each byte range after
appending it. The installer validates the compressed archive in one pass and extracts it in a second pass,
so neither pass writes an unpacked tar to disk. If the runner's volume cannot
hold the expanded bundle, runtime installation can use a private directory on
Benchpress's executable `/tmp` tmpfs after checking its space and available RAM.
It removes this staging directory before the native suite. The runtime consumers
release the download and extracted bundle after activation. The sealed runtime
stays in the job's normal campaign or request cache. `zen5-bundle install` checks the
admitted repository/run/producer-attempt/head/base identity. It verifies the
archive digest, rejects unsafe ustar entries before extraction, and checks
every file and required resource before an atomic installation. Symlinks,
special files, duplicate archive names, path traversal, missing or unexpected
files, changed executable modes, inconsistent closure digests and stale
identities fail explicitly. Installation executes no incoming program and
never fetches or rebuilds a replacement for a bad bundle.

The hosted-only `zen5-bundle.yml` workflow exercises real preparation and
relocation for changes to this contract. Its PR fixture prepares the exact PR
head and the merge commit. This exercises
the requested workflow's separate source and controller identities. Its manual
dispatch optionally accepts a full base SHA.
It never requests Benchpress. The existing
`9700x.yml` dispatch has an explicit `measurement_bundle=qualify` option:

1. Hosted preparation finishes before `benchmark-prepare` can request the runner.
2. The existing runner hooks acquire the shared lock. Host identity, admission
   window and correctness obligations stay in force.
3. The trusted generic `zen5-capabilities.c` probe checks the complete pinned
   Clang target's CPUID features and OS vector state before any prepared
   executable runs. It has no production bypass.
4. `zen5-qualify.c capture` copies the binaries under the lock, recording
   their identities and a first run of each. It captures the current and base binaries' behavior
   against their host-built counterparts (`zen5-qualify.c`'s cases):
   `link-foreign` of a program's object and of an object it must refuse
   (`src/samples/tools/ci/zen5-bundle/`, assembled by clang), and the program's run. It runs from the campaign's saved source tree and uses
   its verified host-built binaries, including when native preparation is resumed. Each
   qualification attempt gets a fresh capture in that job's artifact directory.
   The received bundle remains unchanged.
5. A hosted job checks the exact capture inventory and independent capture
   digest from `benchmark-prepare`, compares outputs and reports
   header/flag/probe differences. It reports incomplete evidence as failure
   and never promotes the product.

The report separates hosted preparation/build time, consumer verification,
qualification capture and original host preparation time.
On a resumed native preparation, the last duration is unknown because that
attempt performs no reference build; the current bundle capture still runs.
The existing #2034 timing collector reads the runner-hook acquisition/release
records for actual lock occupation. Missing lock evidence remains unknown;
adding phase durations is not a measurement of lock savings. After a reviewed
qualification, retain raw captures, receipts and the before/after accounting
in `buster-performance/docs/measurements` before switching any production
consumer. Host/sysroot/header/linker changes may change the compiler even when
its source commit is identical, and require explicit review.

### Commands and tests

The reusable producer supplies the run identity and pinned hosted inputs.
The installation supplies the admitted identity through `GITHUB_REPOSITORY_ID`,
`GITHUB_RUN_ID`, `GITHUB_SHA`, `BUSTER_BUNDLE_ATTEMPT` and `BUSTER_BUNDLE_BASE`.

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/zen5-bundle.c -o build/zen5-bundle
build/zen5-bundle prepare OUTPUT BASE_SHA_OR_none true false
build/zen5-bundle install DOWNLOAD ARCHIVE_SHA256 IDENTITY_SHA256 OUTPUT
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/measurement-bundle.c -o /tmp/measurement-bundle-test && /tmp/measurement-bundle-test
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/zen5-capabilities.c -o /tmp/zen5-capabilities-test && /tmp/zen5-capabilities-test
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/zen5-sysroot.c -o /tmp/zen5-sysroot-test && /tmp/zen5-sysroot-test
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/zen5-qualify.c -o /tmp/zen5-qualify-test && /tmp/zen5-qualify-test
```

The manifest/transport, capability and report fixtures need no target CPU.
The sysroot fixture uses Clang/CMake/Ninja to compile and link a tiny real ELF
and inspect the actual build graph, without running a target executable.
The existing build-barrier fixtures below retain current/base failure,
cancellation, descendant cleanup and base-reuse coverage.

## Selection and reuse

`src/buster/tools/ci/build-benchmarks.c` builds the current revision and, where the run
has a comparison base (`AB_BASE_SHA`: a pull request's, or a requested run's
paired base for `/bench` and the measurement bundle), that base in a worktree
pinned to it; the checker comparison (`build.sh shifts
--checker-placements`), the Tier 1 comparison and the pragma oracle it also
prepared went with the C compile path (#5156).

Each tree's wavefront drivers are built with that tree's flags (#5964): the
lists in its `src/buster/app/drivers.flags`, and the host target's as its own
`build.sh print-host-flags` prints them. A change to either is measured like a
change to the source. A tree from before `drivers.flags` gets a fixed copy of
the flags the file started with. The log and the job summary then say so, as do
`/bench`'s table and the bundle's `records/preparation.tsv`
(`head_wavefront_flags`, `base_wavefront_flags`: `tree` or `fixed copy`). A list that
is there and can't be read fails the build. `build-benchmarks driver-flags DIR`
prints which of the two a tree has.

The fixed copy isn't an older tree's own recipe, which may have had fewer flags:
a tree from before #5823 gets that change's options all the same. So a
comparison with a `fixed copy` side is approximate, and doesn't qualify a
change to the flags. The log and `/bench`'s row say this too.

The base worktree remains alive until the benchmark job's final cleanup step;
executables may still need their revision's source-tree resources. Failed
preparation removes it immediately. The cleanup step is idempotent and runs
on failure/cancellation too; it removes only this run's recorded directory,
not other worktrees.

## One physical-core budget

`src/buster/tools/ci/build-budget.c` reads the calling process's allowed CPU mask and
Linux package/core topology, keeping one allowed logical CPU per physical
core. Missing topology is an error, not permission to count SMT siblings as
independent cores. It divides these CPUs into disjoint command masks and
passes each build its explicit `BUSTER_BUILD_JOBS` limit, which the glue gives
to `build.sh --jobs`.

A `single` command, a one-core tool such as a bundle binary's first run, gets one
core, part of the total rather than an extra process on top of the compiler
jobs; `build` commands share the rest evenly, so on eight available cores a
current/base preparation's two builds receive 4 each, and a current build
alone all 8. These are deliberately simple,
static partitions; finishing a command does not redistribute its allocation.
With fewer cores than commands, batches serialize, including the one-core
case. No separate core reservation overrides the runner's existing affinity
or the shared host lock.

Each command gets its own process group. The supervisor propagates failures
and cancellation, terminates the remaining groups, escalates to SIGKILL after
one second if needed, and reaps orphaned descendants as a Linux child
subreaper. Nested groups created by build.sh or Ninja are handled through adopted children too.
Parent death also signals the supervisor to stop its groups. It publishes
success only after there are no children left.
The shell forwards cancellation to the supervisor and waits for it before
removing the worktree. This barrier separates compilation from timed work.
The standalone branch-sizing fixtures keep their existing, separate
build-before-timing sequence.

The supervisor prints each allocation and the preparation batch's wall time.
Use locked Benchpress runs to compare total job/preparation time against the
sequential workflow. Concurrent resource contention and static partitions
mean a speedup must be measured; no fixed speedup is claimed here.

## Regression coverage

Run `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/evidence-fixtures.c -o /tmp/evidence-fixtures-test && /tmp/evidence-fixtures-test build-benchmarks`. It builds the small C
supervisor and probe, checks plans with 1 through 16 physical cores and SMT/socket fixtures,
proves two builds overlap using a rendezvous rather than a timing threshold,
and checks a one-core fallback. Disposable Git repositories and toolchain
stand-ins exercise all selector combinations, exact base identity, every
placement, reuse, publication after all processes exit, build failure,
cancellation of grandchildren and nested process groups, and worktree cleanup. They neither build the
Buster compiler nor fetch from the network.

The workflow's hosted `evidence` job runs these fixtures on pull requests
before hardware admission. They are functional tests, not performance
evidence. Compiler correctness and actual hardware timings still belong to
the normal hosted and locked 9700X jobs.
