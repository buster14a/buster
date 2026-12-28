# gcc-torture

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

`src/buster/tools/ci/gcc-torture.c` is the reusable C harness for GCC 13.2.0's
`gcc.c-torture/execute` slice ([#5637](https://github.com/buster14a/buster/issues/5637)).
It keeps the original and patched outcome of every program for every compiler,
honours the suite's directives, and refuses an incomplete or misclassified
result table. The suite itself is never committed.

## Pin and fetch

The pin lives in `src/buster/tools/ci/gcc_torture_pin.h`:

- GCC 13.2.0, release tag `releases/gcc-13.2.0`, peeled commit
  `c891d8dc23e1a46ad9f3e757d09e57b500d40044`.
- The release archive
  `https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz`, SHA-256
  `e275e76442a6067341a27f04c5c6b83d8613144004c0413528863dc6b5c743da`.
- The extracted slice has 1,680 programs: 1,613 directly under `execute` and
  67 under `execute/ieee`. `execute/builtins` needs its own support library and
  is excluded. Its sorted path-and-content digest and the whole extraction's
  digest are pinned in the same header.
- GCC's tests are GPL-3.0-or-later parts of GCC; the extraction retains GCC's
  `COPYING3` and `COPYING.RUNTIME` under `licenses/` and writes a `PIN` file
  with the revision, archive digest, execute digest, program count and licence.
  `THIRD_PARTY_NOTICES.md` records the external-input decision.

`fetch-pinned gcc-torture DESTINATION` downloads the archive through
`cached-download.c` (so `BUSTER_CI_CACHE` and `BUSTER_CI_OFFLINE` mean what
they mean to the other pins), extracts only the execute slice, the three
`gcc.dg` sources it includes, and the two licence texts, verifies both tree
digests, and writes `DESTINATION/PIN`. The destination must not exist yet.
`fetch-pinned gcc-torture --verify DESTINATION` rechecks an existing
extraction (ignoring its `PIN` marker).

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \
  src/buster/tools/ci/fetch-pinned.c -o build/fetch-pinned
BUSTER_CI_CACHE="$HOME/.cache/gcc-torture" build/fetch-pinned gcc-torture /tmp/gcc-torture
```

The extraction layout is `DESTINATION/gcc.c-torture/execute/` (with `ieee/`
and the root helpers) and `DESTINATION/gcc.dg/` for the three included sources,
so their relative `../../gcc.dg/...` includes resolve. `--require-pin` on the
harness checks the execute digest and count again before running.

## Harness

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \
  src/buster/tools/ci/gcc-torture.c -o build/gcc-torture
```

```sh
build/gcc-torture run \
  --suite /tmp/gcc-torture/gcc.c-torture/execute \
  --output /tmp/gcc-torture.tsv --work /tmp/gcc-torture-work \
  --require-pin --expect-programs 1680 --timeout 8 --jobs 4 \
  --clang "$(command -v clang)" --linker "$(command -v clang)" \
  --driver "buster-cc=build/buster-cc" \
  --driver "buster-opt=build/buster-opt" --driver-arg "buster-opt=-O2" \
  --reference "clang=$(command -v clang)" --reference-arg "clang=-std=gnu17" \
  --reference "gcc=$(command -v gcc)" --reference-arg "gcc=-std=gnu17" \
  --summary /tmp/gcc-torture-summary.md
```

- **`run`** scans `SUITE/*.c` and `SUITE/ieee/*.c` in sorted program order, and
  requires exactly one row per program and compiler. It compiles every original
  with the driver's flags and links it with the external linker (`clang -no-pie
  object -lm` by default), then executes it in its own directory under the
  timeout and file-size/stack bounds. `--jobs N` runs independent programs in
  N worker processes; the default is 1. `--driver NAME=PATH` and
  `--reference NAME=PATH` add compilers in order, with repeated
  `--driver-arg`/`--reference-arg NAME=FLAG` flags. References carry their own
  original/patched columns beside the drivers.
- **Directives** honoured from the source: `dg-options` and
  `dg-additional-options` (including `{ target ... }` guards), `dg-skip-if`,
  `dg-xfail-if`, `dg-xfail-run-if`, `dg-require-effective-target`,
  `dg-require-stack-size`, `dg-require-alias`, `dg-require-weak`,
  `dg-add-options` and `dg-prune-output`; the `ieee/` directory gets
  `-fno-inline` as its upstream expect script does, and `.x` files contribute
  their `additional_flags`. Target selectors evaluate against
  `x86_64-pc-linux-gnu`. An unsupported effective target excludes the program
  with that feature named in `feature` and `cause`; it is never counted as a
  pass or a compiler refusal.
- **Patching** starts only for a refused original. It writes out implicit
  `int` from clang's diagnostics, adds the historical libc prototypes and
  `__builtin_` mappings, applies the floating-builtin expressions (`isinf`,
  `isfinite`, `alloca`, ...), and drops an option the driver refuses. Each
  action is listed in `patch` (`implicit-int`, `decl abort`, `map strlen`,
  `macro isinf`, `opt -O2`, ...). A successful original leaves `patched` equal
  to it and `patch` as `-`. The original and patched results are always kept
  in separate columns; neither replaces the other.
- **Result table.** Tab-separated columns:
  `program kind driver area options original patched class feature cause patch`.
  `kind` is `driver` or `reference`; `original` and `patched` are `pass`,
  `compile:refused`, `link:failed`, `run:exit:N`, `run:signal:N`,
  `run:timeout`, `run:failed` or `excluded:FEATURE`. `class` is one of
  `pass`, `fails`, `refused`, `not-c17-or-gnu-only` or `reference-fails`.
  `reference-fails` means the driver did not pass and no configured reference
  passed the original either. Empty fields are `-`.
- **`verify RESULTS.tsv --suite EXECUTE`** re-reads the table and refuses a
  missing program or compiler, a duplicate or unknown row, an invalid token or
  class, a class that contradicts the recorded results, or a count mismatch.
  Pass `--driver`/`--reference` to pin the exact compiler set, plus
  `--require-pin`/`--expect-programs` for the pinned suite.
- **`--self-test`** builds a temporary suite with passing, refused-but-patched,
  failing, reference-failing, excluded and `ieee` programs plus two drivers and
  a reference. It proves both drivers cover every program, original and patched
  results stay separate, and `verify` refuses a missing row, an unknown row, a
  misclassified row and an omitted program file.

## Hosted opt-in run

`.github/workflows/gcc-torture.yml` is optional and uses only a
GitHub-hosted `ubuntu-26.04` runner. Trigger it by dispatching the workflow or
by adding the `gcc-torture` label to a pull request. It does not run on push,
schedule, merge queue or ordinary pull requests and is not part of the required
aggregate or `correctness.tests`. It restores the pinned hosted tools, builds
`buster-cc` and `buster-opt` for the AVX2 (`v3`) host, fetches and verifies the
pinned GCC slice, runs `--self-test`, classifies all 1,680 programs with both
drivers and both references, re-runs `verify`, writes the summary to the job's
step summary, and retains the results, self-test log and notices as artifacts.
