# Hosted toolchain delivery

`src/buster/tools/ci/hosted-tools.lock` is the authority for the official release inputs
(LLVM and its license, CMake, Ninja, mold and wild) and for their GHCR mirror.
This change does not upgrade them. `prepare-hosted-tools` restores the exact
manifest-keyed Actions cache, checks every artifact's SHA-256, and acquires only
absent or damaged inputs, in this order:

**exact verified Actions cache → digest-pinned GHCR mirror → original upstream URL.**

#5156 deleted the C compile path and, with it, the inputs only its tests read:
the frozen corpus, the c-testsuite, SQLite and RAD Debugger mirrors, Lua's
archive, their fetch scripts and cache, and the code-size qualification. The
offline bundle holds the apt closure alone.

The test rows and fuzz items (`9700x.yml`, whose rows' jobs are
`hosted-correctness.yml`'s and whose campaigns are `drawn.yml`'s) depend on
successful preparation; they never independently fall back to a remote source.
`build.yml`'s regressions, the one drawn job that holds them (`drawn.yml`'s
`regressions` row), are their workflow's only consumer, so the `hosted-tools`
action, given an empty `artifact-name`, runs the same preparation inside that
job. The 9700X needs only CMake and Ninja: `setup-build-tools.c` without `BUSTER_HOSTED_RELEASES` acquires each
from the mirror, then upstream, with the same checks.

Preparation verifies the restored cache as the consumers will. Only when it
doesn't verify (a miss or a damaged entry) does preparation publish its
acquired inputs as a run-scoped artifact; on a verified hit every consumer
restores the same immutable key, and the artifact would go unread. Every run
used to publish it: 1.27 GB, uncompressed, kept 7 days, about 400 GB in the
five hours of 2026-11-11's busiest wave (#2372). It then optionally saves the
reusable cache. Only the workflow's own runs on main (daily, by dispatch, or for
a push that changes a key's files) seed that cache. An
artifact publication failure fails preparation. Consumers try the cache,
verify it, and fall back to that run's artifact. On a cache-hit run there is
none, so a consumer whose cache read fails fails its setup step, which the
setup re-run (`rerun.yml`, #2276) retries once; an outage of the cache service
long enough to outlast that also reaches the artifact service. The artifact
name is a job output from the successful preparation attempt, not a name
reconstructed from the consumer's attempt number: rerunning a failed shard can
still read the original preparation. The run's artifacts are kept 1 day.
No credentials are cached. The only executables cached outside an original
release archive are the official LLVM release's own, unmodified, in the reduced
inputs below, which the owner allowed on 2026-12-22 (#5967).

The cache key includes the exact lock-file identity and the platform/schema,
not the Buster revision, shard, sanitizer or optimization mode. Original input
archives are cached; recipe changes do not make those bytes stale. Restored
bytes are verified even on an exact key hit, once per runner: the action's
`hosted-release.c verify-once` leaves a receipt beside the directory (the
lock's SHA-256 and each input's device, inode, size and modification and change
times, to the nanosecond), and `setup-hosted.c` and `install-hosted-tools.c`,
which used to hash the same 1.27 GB twice more, about a second each, take it
while every input is the file it verified (#4617). Any difference, or no
receipt (a standalone install), verifies in full again. There are no broad restore keys,
and a version string or `.complete` file never authenticates an input. PRs can
read eligible main caches but cannot publish to the trusted default-branch
cache through this workflow. GitHub's branch and fork access restrictions still
apply; this is not a repository-wide cross-PR filesystem.

### Reduced inputs (#5967)

An item that installs none of LLVM's static libraries
(`BUSTER_HOSTED_LLVM_LIBRARIES=0`: the wavefront items, the static analyzer and
the performance readers) used to restore, hash and decompress all of LLVM's
1.19 GB archive for the few members it installs. It now tries a second cache
entry first, `hosted-tools-v1-linux-x64-…`: the same original inputs, but for
LLVM's archive, in whose place are

- `llvm-tools`, a zstd archive (about 280 MB) of exactly the members such an install
  extracts and of clang's C library, with the official archive's order, modes and
  times;
- `llvm-tools.record`, which names the official archive's SHA-256, the member
  list's and `llvm-tools`' own.

`hosted-release.c` owns the member list, for both archives and for
`install-hosted-tools.c` (`extract-llvm`). Its `reduce` makes the entry only
from inputs that verify against the lock. `verify-once` recomputes the whole
record, so another lock, another member list or other bytes are refused, and
it checks the other inputs against the lock as always. `verify`, `prepare` and
`publish` take the official archive alone, and an install that asks for the
static libraries from reduced inputs fails. `lib/libclang.so*` is installed only
with `BUSTER_HOSTED_LIBCLANG=1`, from either archive: `modules.c` parses with it
in the static analyzer's job ([modules](modules.md#the-check)), and no other job
has to write its 207 MB. The record isn't signed: as for
the apt closure, its trust is the cache's, where only main's runs write what
other branches read.

The key hashes the lock and `hosted-release.c`, which holds the member list and
the recipe. Only `prepare-hosted-tools.yml`'s own runs on main (its daily
schedule, a dispatch, or a push that changes one of the keys' files) make and
save the entry, so no run's preparation waits for it. Without it those
items read the full inputs, 1.27 GB instead of 235 MB, and say so in a notice.
Dispatch the workflow then. An entry that doesn't verify is dropped and the item
falls back the same way: `.github/actions/release-inputs` verifies it before it
decides whether to restore the full cache, for the `hosted-tools` action and the
two jobs that read the caches alone. Delete a corrupt entry as below.

`hosted-inputs-drill.yml`'s `reduced` job compares the two installed trees on a
real runner, entry by entry, and times both. It also restores over a damaged
entry with every release source down, which must end on the full cache.

## Failure and recovery

A cold workflow has one acquisition sequence per missing input (mirror, then
upstream, each with bounded retries); concurrent cold workflows can each acquire their own inputs. No
repository-wide concurrency group cancels unrelated required runs. A curl
attempt has connection, transfer and stalled-transfer limits, and an outer
300-second deadline with a five-second kill grace bounds the entire sequence.
The preparation job also has a 20-minute overall bound. HTTP/transport failures
and integrity failures identify their component; bytes/time reported by curl
are for its final attempt, not a fabricated total across retries.

A corrupted cache entry is rejected and reacquired by preparation. Actions
caches are immutable, so an already occupied corrupt key cannot be repaired by
saving over it. Delete that exact cache entry through GitHub's cache management
and rerun preparation; the run-scoped handoff remains usable meanwhile. A cache
write denial or eviction does not invalidate a published artifact. If the
artifact has expired and no valid cache remains, rerun the preparation job (or
the workflow), not just a consumer. Never remove hash checks to recover a run.

`setup-hosted.c` installs system packages from the run's offline inputs, with
no download ([Offline inputs](#offline-inputs-2275)), and applies the existing
sysctl policy. `install-hosted-tools.c` only extracts verified releases into a private
staging tree, checks versions/runtimes and publishes the completed tree. Relative
linker links survive relocation. A failed extraction publishes no installation.
The selected compiler, resource directory, runtime/library path and tools remain
explicit; no runner-provided Clang is silently substituted.

Of the LLVM release the tree holds the compilers, lld, the object and DWARF
tools, the headers, clang's resource directory and sanitizer runtimes, and
LLVM's static libraries, which the codegen tools link
(`cmake/BusterCodegen.cmake`). Clang's own libraries, `libclang-cpp` (the
pragma oracle's) and clang's static archives (the clang server's, #2071), went
with the C compile path's tests (#5156): `src/tests/tools/ci/hosted-tools.c` checks
that the installed tree has LLVM's and Polly's archives and none of clang's
libraries, and that `hosted-product.c toolchain-digest` hashes the tree as
installed.

For standalone hosted-environment preparation, first prepare a private input
directory with `hosted-release.c prepare DIRECTORY` and set
`BUSTER_HOSTED_RELEASES` to it. A set-but-empty or missing input directory is an
error. The standalone/self-hosted `setup-build-tools.c` path acquires its
inputs (mirror, then upstream) when that variable is unset. The 9700X's private cache and
admission/lock policy are unchanged.

## GHCR mirror (#1768)

`ghcr.io/buster14a/buster-hosted-inputs` holds the **original, unmodified
release files** as OCI blobs, one manifest layer per lock component (titled by
its name), with an empty `{}` config. A blob's OCI digest is the SHA-256 the lock
already pins, so the mirror adds no second identity for the payload, and the
upstream fallback reconstructs exactly the same bytes and the same installed
tree. The lock's `mirror` record pins the reviewed **manifest digest**:

```text
mirror ghcr.io/buster14a/buster-hosted-inputs sha256:<manifest digest>
```

`unpublished` in its place disables the mirror (preparation logs
`source=mirror unavailable reason=unpublished`). Consumers read anonymously, so
no secret reaches any preparation job, including fork PRs. They fetch the
manifest by digest, never by tag, check its SHA-256 against the pin and that it
lists the component, then fetch the blob by the lock digest and verify it before
use. A manifest or blob that does not match, or a pinned manifest that omits a
component, is an **integrity failure that fails preparation**; it is not hidden
as a fallback. An unpublished pin, a denied read (`reason=denied`), a missing
object (`reason=missing`) or a transport failure (`reason=transport`) falls back
to upstream with that reason in the log. Signed storage redirects and tokens are
never logged. `BUSTER_HOSTED_MIRROR=off` disables the mirror for an outage drill.

The blobs are the original archives, not a reduced bundle. That keeps one trust
anchor (the lock's SHA-256), byte-identical fallback and the upstream license
files as shipped. Only the preparation job (or a single-job workflow) reads the
mirror; shards read the run artifact, so a reduced bundle would mainly shorten
that one transfer. Reduce only after measuring that transfer's cost.

### Publication and promotion

`publish-hosted-inputs.yml` is the only writer. It runs on pushes to `main` that
change the lock, `hosted-release.c` or itself, and on dispatch, which publishes
nothing unless the ref is `main`. It has no `pull_request` trigger, so PR code
never holds `packages: write`. It runs the fixtures, acquires the inputs from
the cache or upstream with the mirror disabled, uploads only absent blobs, puts
the manifest under the tag `inputs-<hash of the component records>`, reads it
back by digest, and writes the `mirror` line to its job summary. It then tries
an anonymous read and reports whether the package is public. The manifest
depends only on the inputs, so republishing after a pin change is a no-op with
the same digest.

1. A reviewed PR changes the component pins (or `hosted-release.c`) and merges.
2. The publisher runs on `main`. On the package's first publication, the owner
   sets its visibility to **public** under the organization's packages (a new
   GHCR package may start private; consumers then report `reason=denied`).
3. A reviewed PR replaces the lock's `mirror` line with the summary's pin; its
   hosted CI is the qualification of that pin.

A moved tag changes nothing: consumers use only the pinned digest. To roll back,
restore an earlier reviewed `mirror` line (its manifest stays in the package).

### Retention and limits

Do not delete a package version whose manifest digest is pinned by `main`, a
supported branch, the nightly backlog or a rollback pin; the tag names the input
set it holds. Public GHCR packages have no storage charge; check the
organization's current packages billing before making it private. Pinning the
mirror changes the lock and so the Actions cache key once; that run fills the
cache from the mirror. GHCR, Actions caches/artifacts and GitHub release
downloads are all GitHub services: the mirror is a separate, repository-retained
service path, not an independent failure domain. A platform-wide GitHub outage
still fails setup. The jobs' other input, the apt closure, comes from the same
preparation ([Offline inputs](#offline-inputs-2275)), so a
consumer's remaining network dependencies are GitHub's checkout, cache and
artifact services.

## Validation and limits

`clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/hosted-tools.c -o /tmp/hosted-tools-fixtures && /tmp/hosted-tools-fixtures` runs network-free cold/warm,
corrupt/missing, wrong-schema, changed-response, symlink, handoff, relocation and incomplete
extraction fixtures. A fake registry checks publication (and that republishing
uploads nothing and keeps the digest), pinned consumption with upstream absent,
tampered blobs and manifests, a manifest without a component, missing, denied,
unreachable and disabled mirrors, no source at all, the standalone path, and that
no credential reaches a command line. Tiny fake tools qualify installer mechanics only. Real
hosted runs must still pass the actual compiler, Clang API, sanitizer and fuzzer
probes; setup success is not compiler correctness qualification.

`hosted-inputs-drill.yml` rehearses the outages on real hosted runners with no
Actions cache, on PRs that change the acquisition path, weekly and on dispatch.
It takes a source down by pointing its hosts at the loopback address in
`/etc/hosts`. With upstream down, every input must come from the pinned mirror
and nothing from upstream. With the mirror down, the log must report
`reason=transport` and every input must come from upstream. Both successful
rows install, compile and link with lld and mold, and inventory the tree (type,
mode, path, link target and SHA-256 of every entry); a final job requires the two
inventories to be identical. With both down, preparation must fail, publish
nothing, and do so within 420 s: one mirror attempt plus one bounded upstream
sequence for the first input. The weekly run also catches a pinned publication
that has gone missing.

The workflow preserves all existing hosted rows, fuzzing and aggregate failure
semantics. Cache hits remove upstream **release** downloads; the offline inputs
below remove the apt fetches, leaving checkout and GitHub's cache and artifact
services. What the change bought is upstream
traffic and reliability, not per-shard latency: a warm shard spends about as
long restoring 1.2 GB from the cache as it once spent downloading it, and the
preparation job adds a short serial step. The measured cold/warm costs, transfer
counts and cache size are in `buster-performance`
(`docs/measurements/hosted-toolchain-2026-11-08/`); raw evidence belongs there.

## Offline inputs (#2275)

The hosted jobs' other external inputs are acquired once per run too, by the
same preparation job, and every job reads them with no network. Until this
change each job fetched them itself, so on 2026-11-11 a 10-minute failure to
resolve Ubuntu's mirrors failed every hosted job of four main runs in setup.
`src/buster/tools/ci/hosted-offline.c` owns the bundle:

| Input | Acquired by | Pinned by |
| --- | --- | --- |
| apt closure of `setup-hosted.c`'s packages, and the image's packages it pins exactly or needs above the release's versions | `apt-get install --download-only` and `apt-get download` on the preparation's runner | the package list (in `hosted-offline.c`) and the runner image |
| The wavefront bundle (#5466, `BUSTER_HOSTED_SET=wavefront`, its own artifact and job): the same closure with the RAD Debugger's build packages, `qemu-user` and Csmith added, and `fetch-pinned wavefront`'s corpora in `ci/` | the same, and `fetch-pinned wavefront` allowed to fetch, on the `prepare-wavefront` job's runner | the longer list and the image; the fetch scripts' URLs, commits and SHA-256 digests (`ci-key`) |

The optional ccache 4.14.4 for merge groups' object handoff is not in the
bundle: `parent-objects.c prepare` downloads it through `cached-download.c`,
pinned by the x86-64 glibc release archive's SHA-256 digest, and a product
builds with the normal compiler where it is unavailable.

**Layout.** The bundle's `apt/` holds the downloaded `.deb`s and `MANIFEST`,
which records the runner (`ImageOS`, `ImageVersion`, release, architecture),
the package list, each `.deb`'s package, version and SHA-256 (`bundle`
records, carried packages among them), and the version of each listed package
the image already has (`image` records).

**Preparation.** `prepare-hosted-tools.yml` restores one cache,
`hosted-apt-v3-IMAGEOS-IMAGEVERSION-LIST` (`hosted-offline.c keys`): the apt
closure, which is the image's, since it holds what that image lacks. Version 2
carries pinned packages (#2974), and version 3 floors (#4650). It then runs
`hosted-offline.c prepare`. The closure is first read as a consumer reads it,
offline, and acquired only where that fails; the log names its source.

- **Cache hit.** The closure is the cache's, and the job contacts no external
  host.
- **Cache miss.** `apt-get update` and `--download-only` are tried up to 3
  times, each bounded to 8 minutes, with pauses of 20 and 40 s. The closure
  then **carries** each of the image's packages that it pins exactly, as
  `apt-get download NAME=VERSION`, retried the same way, until nothing more
  is pinned. A package is pinned when a `.deb` of the closure depends on its
  installed version with `=`, or when it depends with `=` on a carried or
  bundled package's version. `libtcl8.6` was one, which `tcl8.6-dev` pinned
  until #5156 took the SQLite suite's packages off the list.
  The same loop carries the image's **floors**: a package that a `.deb` of
  the closure needs at least at a version (`>=`, `>>`) that the image's own
  meets and the release's own doesn't. The release's is the lowest that
  `apt-cache madison` lists, and every image of the release has at least that
  version of a package it has, so only such a relation can fail on another
  image. On image `20261207.23.1` the floors were `libdrm2`,
  `libdrm-amdgpu1`, `libdrm-intel1` and `libdrm-common` at 2.4.134, which
  mesa 26.2.4 needs where the release has 2.4.131 (#4650). A floor whose
  image version the archive no longer has can't be carried: the preparation
  warns and goes on without it. The log names each carried package
  (`carrying NAME=VERSION`) and why. Before each network attempt, an apt host the runner
  can't resolve is pinned in `/etc/hosts` to the address Cloudflare's
  DNS-over-HTTPS resolver gives it, else Google's. This is the pin
  `setup-hosted.c` had (eb105d93), now in the only job that still reaches the
  mirrors. It brings in nothing unverified: apt checks the archive's signed
  Release files, and every download keeps its SHA-256.

The acquired closure is checked as its consumers will use it: it must install
from the bundle alone on the preparation's image: an `apt-get --simulate` with no package lists. It must also carry every
package it pins; a cached bundle that doesn't is acquired again. Its floors
are not checked again on a hit, which reads no package lists: the format
says the resolution carried them. The job then publishes
the bundle as the attempt's companion artifact, `ARTIFACT-NAME-offline`, on
every run (kept 1 day). As for the release inputs, only a push, dispatch or
scheduled run on `main` saves the cache: `prepare-hosted-tools.yml`'s own daily
schedule (05:41 UTC) keeps it fresh, and a push that changes one of the files
that decide the keys starts it too. `hosted-offline key-files` prints those
files for the two sets' keys. The fixtures compare them, the workflow itself and
the files its keys hash with the trigger's paths, so a file added to a key also
has to be added there.

**Consumers.** The `hosted-tools` action downloads the companion artifact. It
reads no cache: the artifact is this run's resolution, so every job of the run
installs the same versions. It checks the manifest
(`hosted-offline.c verify`): the format, the package list, the release and
architecture, every `.deb`'s SHA-256, and no file the manifest doesn't list.
It then sets `BUSTER_HOSTED_OFFLINE` for every later step.

- `setup-hosted.c` runs `hosted-offline.c apt-install`. That is
  `apt-get install --no-download --allow-downgrades --no-remove` of the
  manifest's `.debs`, but for those the image keeps newer (see Image
  rollouts), resolved against the installed packages alone: an empty
  `Dir::State::Lists`, so neither the image's lists nor its sources play any
  part, and there is no `apt-get update`. Its own configuration file clears the
  image's `DPkg::Post-Invoke` hooks, which change nothing a job reads:
  PackageKit's `gdbus` call, which timed out after 7 s in every hosted job's
  setup ("Error: Timeout was reached", run 49297474084), and needrestart's
  restart of the runner's services for the libc the bundle upgrades (#4617).
  The image's other apt settings stay. It then compares every recorded
  version with dpkg's, and lists them in the step summary. Where the bundle
  replaced the image's own version, the summary says so ("the image had …").
- A single-job workflow (`build.yml`, an empty `artifact-name`) is its own
  preparation. It restores the same caches and runs `prepare` itself.

**Image rollouts.** GitHub rolls a new runner image out over several days, so a
shard can draw a different image from its preparation's. Each job draws its
own: in one run the preparation can draw the new image and every shard the
old one, and a workflow that prepares its own inputs, such as `build.yml` in
the merge queue, can draw another image from the main preparation's. A
shard on another image still installs the bundle's `.deb`s, with a warning,
and every `bundle` record must hold, but for a package it keeps newer (below).
An image package whose version differs from its `image` record is reported,
but only on another image; on the bundle's own image it fails.

A package the closure pins exactly is why the bundle carries it. On
2026-11-18, `valgrind`'s `libc6-dbg` pinned `libc6 (= 2.43-2ubuntu2.4)`.
Shards on the next image, whose `libc6` was `2.43-2ubuntu2.7`, could not
install the bundle without a download. A merge-queue candidate ends at its
first failed job, so four candidates were dropped (#2974). Now, on another
image, a carried package moves to the bundle's version: up from an older
image, down from a newer one (`--allow-downgrades`). Its exact pinners move
with it, because they are carried too. Nothing of the image's is removed to
make room (`--no-remove`). `valgrind` left the package list: nothing hosted
had run it since #2924.

A package the closure needs at least at a version above the release's is why
the bundle carries floors. On 2026-12-09 the X and GL development packages
that the RAD Debugger's build needed (#3880; off the list since #5156) brought
in `libegl-mesa0`, which
pins the image's `libgbm1` and `mesa-libgallium` exactly, so the bundle
carried mesa 26.2.4. On image `20261207.23.1` its `libdrm2 (>= 2.4.134-3~)`
held: that image had resolute-updates' `libdrm2`, so the bundle left it out.
Shards on `20261129.15.1`, which had the release's 2.4.131-1, could not
install the bundle without a download. Two merge-queue runs of #4585 lost 19
jobs so, and the queue dropped the candidates (#4650). Now the bundle
carries `libdrm2`, `libdrm-amdgpu1`, `libdrm-intel1` and `libdrm-common` at
the preparation's image's versions, and an older image's packages move up to
them.

In the other direction, a bundle resolved on an older image moves nothing
down that a newer image's own packages may need. A package of the bundle
that the image has at a newer version stays as it is when every relation of
the `.deb`s being installed accepts that version and its own relations accept
the bundle's versions. The step warns, and the summary says "the runner image
(newer than the bundle's …)". A package that the bundle pins exactly still
moves down to the bundle's version, with its exact pinners. A floor therefore
only ever lifts a package.

Where the closure still doesn't install on the other image, the step fails,
naming both images. That leaves two cases. Another image may have an exact
pinner the preparation's image lacks. Or it may lack a package that the
closure needs and the preparation's image has, at any version. Rerunning
the failed jobs may draw the bundle's image; a new run resolves the closure
for whatever image its preparation draws.

**Recovery.** A corrupt restored cache entry is reacquired by the preparation.
Actions caches are immutable, so delete that exact entry to stop reacquiring it
on every run. A consumer never repairs anything: rerun the workflow, or its
preparation job, not just a shard.

**Validation.** `clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/tests/tools/ci/hosted-offline.c -o /tmp/hosted-offline-fixtures && /tmp/hosted-offline-fixtures` takes about 20 s
and needs no network. It stands in for `apt-get`, `apt-cache`, `dpkg-query`, `sudo` and `curl`, uses real
`.deb`s and Git upstreams, and covers:

- a cold preparation through retried failures, and a warm one with every source
  gone;
- a consumer reading an artifact-shaped copy;
- a missing file, a bad hash and an unlisted `.deb`;
- a changed image, for both the preparation and a consumer;
- a package the closure pins exactly, and its own exact pinner: carried, moved
  down and up on images that have other versions, a bundle without them failing
  there and refused by the preparation, and one the archive lacks;
- a floor, and the floor it needs in turn: carried, lifting an older image's
  versions, a bundle without them (format 2's) failing there, kept as a newer
  image has them beside a package that needs those, and left out with a
  warning where the archive no longer has the image's version. A relation the
  release's version meets carries nothing;
- a package the image has newer than the bundle's: kept on another image, and
  refused on the bundle's own;
- a changed package list, release or format;
- the repair of a damaged bundle.

The preparation job runs it before preparing. `hosted-inputs-drill.yml` adds
two real-runner jobs:

- **A shard's setup.** It takes Ubuntu's mirrors (every host apt's sources name,
  and plain HTTP), packages.microsoft.com and GitHub's release, raw and
  package hosts down before the handoff's restore, and github.com and
  codeload.github.com right after it. Setup must still succeed. (Its fetches
  of the corpus, the c-testsuite, SQLite and RAD Debugger mirrors and Lua went
  with the C compile path, #5156.) (The baseline runtime's `.deb`s, for the
  scalar host's emulation, went with it, #2924.)
- **A warm preparation.** It prepares cold, keeps the bundle in a cache of its
  own, takes every source down, and requires a fresh restore to prepare with
  its apt closure from the cache.
