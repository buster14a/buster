# bend-exec

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

`src/buster/tools/ci/bend-exec.c` is the reusable opt-in execution harness for
[Bend](https://github.com/bendlang/bend)'s pinned C workloads across Clang,
`buster-cc` and `buster-opt` ([#7183](https://github.com/buster14a/buster/issues/7183)).
It pins the external Bend revision, sources, generated C digests, flags,
expected exit statuses, exact expected outputs, floating-point contraction
policy and resource limits in `src/buster/tools/ci/bend-exec.tsv`. Bend's
sources are fetched from an external checkout at run time and are never
vendored.

## Manifest and pin

`src/buster/tools/ci/bend-exec.tsv` (`# buster-exec-manifest-v1`) pins:

- Upstream repository `https://github.com/bendlang/bend` at commit
  `6dda2093ab084e21529e1906b3d0e55b8b5ebe50` (`Apache-2.0`).
- SHA-256 digests of `LICENSE`, the published checksum table
  `bench/runtime/_pin_/apple_m4.txt`, and the Bend C emitter files
  (`bend2/base.bend`, `bend2/bend.ts`, `bend2/comp.ts`, `bend2/effs/print.c`).
- Two separate groups across all 17 Bend runtime workloads (34 rows total):
  - `handwritten`: the 17 hand-written `bench/runtime/*/main.c` programs,
    each pinned by `source_sha256`.
  - `generated`: C emitted from the 17 corresponding `bench/runtime/*/main.bend`
    programs, pinned by both `source_sha256` (`.bend`) and `generated_sha256`
    (exact emitted `.c`), executed single-threaded (`+RTS --threads 1 --gpu off`).
- Two suite selections: `lexer` (the default two-row lexer slice:
  `lexer-handwritten` and `lexer-generated`, expected checksum `2401049475`) and
  `all` (all 17 workloads in both groups, runnable separately).
- Explicit per-case `fp_contract` (`none` for integer workloads, `off` where
  `-ffp-contract=off` is required for bit-exact outputs such as `nbody`,
  `raytrace` and Bend-generated C), `variation` (`exact`), required extensions
  (`musttail`, `preserve_none`, `preserve_most`, `may_alias`),
  `parallel_contract` (`serial-single-thread`), compile/run timeouts, file-size
  cap (`fsize_mib`) and stack limit (`stack_kib = 8192`, strictly enforced via
  `setrlimit(RLIMIT_STACK, ...)` so an 8 MiB stack overflow like #7179 is never
  masked by a larger host default).

## Build, fetch and run

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \
  src/buster/tools/ci/bend-exec.c -o build/bend-exec
build/bend-exec --self-test
```

Fetch and verify the pinned external Bend checkout:

```sh
build/bend-exec fetch \
  --manifest src/buster/tools/ci/bend-exec.tsv \
  --dest /tmp/bend-checkout \
  --cache "$HOME/.cache/bend-exec"
build/bend-exec verify-checkout \
  --manifest src/buster/tools/ci/bend-exec.tsv \
  --bend-dir /tmp/bend-checkout --require-git
```

Run the hand-written and generated lexer groups separately against Clang,
`buster-cc` and `buster-opt`:

```sh
build/bend-exec run \
  --manifest src/buster/tools/ci/bend-exec.tsv \
  --bend-dir /tmp/bend-checkout \
  --output /tmp/bend-handwritten.tsv \
  --summary /tmp/bend-handwritten-summary.md \
  --suite lexer --group handwritten --mode strict --require-pin \
  --linker "$(command -v clang)" \
  --reference "clang=$(command -v clang)" \
  --compiler-arg "clang=-O3" --compiler-arg "clang=-fno-pie" \
  --compiler-fp-off "clang=-ffp-contract=off" --compiler-path "clang=clang-O3" \
  --driver "buster-cc=build/buster-cc" --compiler-path "buster-cc=wavefront-O0" \
  --driver "buster-opt=build/buster-opt" --compiler-arg "buster-opt=-O2" \
  --compiler-fp-off "buster-opt=-ffp-contract=off" \
  --compiler-path "buster-opt=wavefront-O2" \
  --compiler-opt-verify "buster-opt" --compiler-opt-report "buster-opt"

build/bend-exec run \
  --manifest src/buster/tools/ci/bend-exec.tsv \
  --bend-dir /tmp/bend-checkout \
  --output /tmp/bend-generated.tsv \
  --summary /tmp/bend-generated-summary.md \
  --suite lexer --group generated --mode report --require-pin \
  --generator auto --linker "$(command -v clang)" \
  --reference "clang=$(command -v clang)" \
  --compiler-arg "clang=-O3" --compiler-arg "clang=-fno-pie" \
  --compiler-fp-off "clang=-ffp-contract=off" --compiler-path "clang=clang-O3" \
  --driver "buster-cc=build/buster-cc" --compiler-path "buster-cc=wavefront-O0" \
  --driver "buster-opt=build/buster-opt" --compiler-arg "buster-opt=-O2" \
  --compiler-fp-off "buster-opt=-ffp-contract=off" \
  --compiler-path "buster-opt=wavefront-O2" \
  --compiler-opt-verify "buster-opt" --compiler-opt-report "buster-opt"
```

Pass `--suite all` to run the full 17-program group, or `--workload NAME` to
target one workload. `--skip-case CASE_ID` and `--account-all` keep skipped and
filtered rows explicitly accounted for as `unrun` rather than omitting them.
`--generator auto` emits byte-identical C from `main.bend` via `node` (with
type stripping) or `bun` and checks the emitted file against `generated_sha256`.

## Classification, flags and verification

Every `(case_id, compiler)` row in the 23-column TSV records `requested_path`,
`actual_path`, `fp_contract`, `variation`, `parallel_contract`, `class`,
`outcome`, `stage`, `expect_exit`, `actual_exit`, `expect_output`,
`actual_output`, `opt_fns`, `fallback_fns`, `fallback_detail`, `diag` and
`command`. The ten classes stay strictly separate:

| Class | Meaning |
| --- | --- |
| `pass` | Compiled with zero optimizer fallbacks, exited with `expect_exit`, and matched `expect_stdout` byte-for-byte. |
| `fallback` | Matched `expect_exit` and `expect_stdout`, but `--opt-verify` or `--opt-report` reported one or more `-O0` fallbacks (`actual_path` records `-fallback-O0`). Never counted as `pass`. |
| `unsupported-extension` | Compiler refused the input with a diagnostic naming an unsupported extension such as `musttail`, `preserve_none`, `preserve_most` or `#embed`. Never counted as `pass`. |
| `refusal` | Compiler refused the input with a non-extension diagnostic. |
| `timeout` | Generation, compilation, linking or execution exceeded its pinned timeout; the entire process group is killed. |
| `wrong-output` | Process exited with `expect_exit`, but exact stdout differed (including a changed checksum or missing trailing newline). |
| `exec-failure` | Compiled executable exited with a non-expected status or died by signal (for example `run:signal:11` on an 8 MiB stack overflow). |
| `build-failure` | Bend C emission failed, compiler exited abnormally/silently or crashed, `--opt-verify` failed, or linking failed. |
| `unrun` | Row skipped (`unrun:skipped`) or filtered under `--account-all` (`unrun:filtered`). |
| `harness-error` | Launch, working directory, stack-limit, pipe-drain, pin or `--opt-verify` record failure. Always exits `2` and fails `verify`. |

For every non-pass row, `run` prints a `bend-exec: FLAG` diagnostic naming the
workload, case, group, compiler, class, outcome, expected vs actual exit/output,
fallback count and exact command. `--mode strict` (the default) exits `1` on
any non-pass row; `--mode report` still fails if any `reference` compiler fails
or any `harness-error` occurs while recording driver status honestly.

`bend-exec verify RESULTS.tsv --manifest FILE ...` re-reads the manifest (and
re-checks the pinned checkout under `--require-pin`, which requires
`--bend-dir`), requires exact column counts and exact `(case_id, compiler)`
coverage with no missing, duplicate or unknown rows, and rejects false `pass`
labels, contradictory `requested_path`/`actual_path` values, mismatched
stage/outcome or exit/signal codes, inconsistent `opt_fns`/`fallback_fns`
counts and harness errors.

`--self-test` builds a temporary pinned fixture tree and stand-in drivers to
prove that hand-written and generated groups pass separately (including with
relative driver, generator, checkout and work-directory paths), a deliberately
changed checksum and missing trailing newline are caught as `wrong-output`,
non-zero exit / `SIGSEGV` / 8 MiB stack overflow are caught as `exec-failure`,
compile/run timeouts, optimizer fallbacks, unsupported-`musttail` diagnostics,
general refusals, build/link failures, harness errors and skipped/filtered rows
are classified separately, offline git fetch/cache reuse works, and `verify`
rejects missing, duplicate, extra-column or tampered rows (including path and
stage contradictions and missing `--bend-dir` under `--require-pin`) as well as
tampered manifests and source or generated C hashes.

## Hosted opt-in workflow

`.github/workflows/bend-exec.yml` runs only on GitHub-hosted `ubuntu-26.04`
runners when manually dispatched (`workflow_dispatch`) or when the `bend-exec`
label is added to a pull request. It has no push, schedule or merge-queue
trigger, is excluded from `9700x.yml` and `correctness.tests`, and never uses
the 9700X. It restores verified hosted inputs, installs Clang 23.1.4, runs
`--self-test`, builds `buster-cc` and `buster-opt` for the `v3` host, fetches
and verifies the pinned Bend checkout, runs the hand-written and generated
groups in separate steps, re-runs `verify` on both tables, publishes the
summary and retains the tables, summaries, self-test log and license notices as
artifacts.

## Reusing the comparison rules for L0

When the L0 language study resumes (#6434, #6438; `docs/buster-language.md`),
the same manifest and comparison schema (`# buster-exec-manifest-v1`,
`requested_path` vs `actual_path`, `fp_contract`, `variation`,
`parallel_contract`, exact exit/output checking and separate fallback, refusal,
timeout, wrong-output, execution-failure and unrun classes) extends to
interpreter, generated-C and compiled variants without merging fallback coverage
into requested-target coverage (#7182).
