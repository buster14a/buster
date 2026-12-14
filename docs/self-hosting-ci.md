# Self-host qualification (#1111)

`.github/workflows/selfhost.yml` runs entirely on GitHub-hosted `ubuntu-26.04`
runners. It never takes the shared 9700X: hosted capacity can run this
qualification beside every other job, so a long bootstrap cannot hold up other
work or wait behind the host lock.

The workflow runs when the gate, its tests, the build script or the correctness
inventory changes, on the daily schedule (to catch compiler drift), and on a
manual dispatch. It is not a required per-PR check. The daily schedule is the
backstop for compiler changes that never touch the gate itself.

## Hosted hardware and the two host paths

The bootstrap job runs with `BUSTER_HOST_ARCH=native`, which qualifies the
vector host path and needs the complete `host_isa.h` host vector feature set.
Hosted CPU models vary, so the bootstrap draws a runner that has it, as the
hosted correctness rows do: it is `drawn.yml`'s `bootstrap` row, whose
candidates probe their CPUs and whose collector gives the job to a qualifying
one (#2924; [the CI guide](ci.md), "Drawn AVX-512 jobs"). The holder still
checks that `host_isa.h` takes the staged official Clang's native target before
building, and fails if it doesn't. No bootstrap is skipped any more: one
without a qualifying CPU after the last draw fails its verdict as incomplete.
The `x86-64` bootstrap of the baseline scalar host path (#1193) is gone with
the scalar host (#2924).

The inexpensive harness job runs regardless. The bootstrap uploads its own
artifact, named by its `BUSTER_HOST_ARCH`.

## What must pass

`tools/ci/selfhost.c` consumes `build.sh print-sources` and
`build.sh print-compile-flags` as NUL-delimited argument vectors. There is no
copied 41-unit source list, shell reevaluation or wildcard link order. It
compiles every listed unit separately with the Clang-built Buster and
`--lanes 1`, then links the objects in source-list order using
`clang -no-pie`, `-lm`, `-ldl` and `-lpthread`. Sequential, single-lane unit
compilation avoids the multi-unit memory multiplication in #1109; it does not
claim to fix that issue or cap the memory required by one large unit. Do not
replace it with one multi-unit command before that path has its own memory
qualification.

The default-tier bootstrap follows #1111's working recipe: it omits Clang's
`-O3`, `-Wall` and `-Werror`, while preserving the explicit overflow,
unsigned-char, aliasing, stack-protector and recorded host-default flags.
Debug, sanitizer and fuzz exports are rejected. This is not a Tier 1
self-host qualification.

The self-hosted compiler must pass 14 smoke commands from the correctness
inventory: lexer, refinement on `src`, baked tables, branch sizing, encoder,
x86 semantics, dataflow, diagnostics, lanes, types, link, calling convention,
IR and bindings. The tool verifies that each command still exists in
`tools/ci/correctness.tests`; commented-out or `-old` inventory lines do not
count. Costly optional cross-check flags are omitted. The smoke commands, whose
peaks are a few hundred MiB, run at once (#4618): as many as the CPUs the gate
may run on, or the optional argument after the timeout, the longest first.
One at a time they took 603 s of a merge-queue job's 922 s step on a Xeon
8573C, `test-lexer` 277 s of it, and 80 s on an EPYC 9V45. Their logs, timing
rows and lines keep the list's order and sequence numbers, whatever order they
end in. The first that fails, or passes its deadline, stops the others with
SIGKILL to their groups, and the gate fails once it has reaped and recorded
every one it started.

Five original deterministic probes cover wrapping arithmetic/unsigned char,
aggregate calls and floating point, static-data/function-pointer relocations,
8,000 called functions and an 8,000-case switch. Both compilers build each
probe as an object and an executable. All ten pairs must be byte-identical,
and both executables in every pair must exit zero against the probe's embedded
independent expectation. The generator is `write_probe` in the harness; its
fixed integer constants are its only inputs. No external fixture or
implementation is imported.

Both compilers receive the same source and output paths. Each result is moved
aside before the next compiler runs; missing or empty outputs cannot reuse the
previous stage's file. The entire output directory must be new. The
environment fixes locale, timezone and `SOURCE_DATE_EPOCH`. Each command runs
in a process group under a monotonic deadline owned by the gate, with a
10-second termination grace. Timeout cleanup kills the remaining group members
even if the leader exits during the grace period. The leader is observed with
`waitid(WNOWAIT)` and reaped only after the final group signal, keeping its PID
reserved throughout cleanup; `wait4` still reports the command's own peak
RSS rather than a `timeout(1)` wrapper's. This checks **probe-output
equivalence**, not a rebuild and comparison of complete stage-2/stage-3
compiler binaries, and not a proof of correctness for every compiler path.

## Evidence and local reproduction

The artifact retains the exact revision and toolchain, host model and CPU
count, exported argv, all command logs, per-command monotonic wall time, the
command's peak RSS and its status, generated probe sources, and both compared
outputs. `PASS` is written only after every check succeeds; partial reports
survive errors and timeouts. The summary separates bootstrap compilation, host
linking, smoke tests (their wall time, with how many ran at once) and probes, and records both compiler sizes. Large
bootstrap objects/compiler binaries are not uploaded by default. Raw timings
are CI artifacts, not checked-in measurements. Any durable performance
campaign belongs in `buster14a/buster-performance` under its measurement
policy.

The job limit is 120 minutes on a hosted runner, with a 900-second limit per
subprocess and a 10-second termination grace. These are safety bounds, not
performance acceptance thresholds. The first successful artifact supplies the
compile/link/smoke/probe times needed to decide whether a tighter budget or a
different cadence is warranted.

From the repository root on an eligible native Linux host with Clang 23 on
`PATH`, use these single-line commands (choose an unused absolute output path).
For the baseline bootstrap, set `BUSTER_HOST_ARCH=x86-64` in all three
`build.sh` commands instead; it runs on any Linux/x86-64 host:

```sh
BUSTER_HOST_ARCH=native BUSTER_DEBUG_INFO=0 BUSTER_SANITIZER=none BUSTER_FUZZ_AVAILABLE=0 ./build.sh --config Release
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing tools/ci/selfhost.c -o /tmp/buster-selfhost-gate
BUSTER_HOST_ARCH=native BUSTER_DEBUG_INFO=0 BUSTER_SANITIZER=none BUSTER_FUZZ_AVAILABLE=0 ./build.sh print-sources > /tmp/buster-selfhost-sources.argv
BUSTER_HOST_ARCH=native BUSTER_DEBUG_INFO=0 BUSTER_SANITIZER=none BUSTER_FUZZ_AVAILABLE=0 ./build.sh print-compile-flags --config Release > /tmp/buster-selfhost-flags.argv
/tmp/buster-selfhost-gate "$PWD/build/compiler" /tmp/buster-selfhost-sources.argv /tmp/buster-selfhost-flags.argv /tmp/buster-selfhost-result 900
```

The standalone harness tests require only a C compiler (`cc`), not a built
Buster or AVX-512. They use subprocess stand-ins to test failures, signals, timeouts,
missing/empty outputs, failed smoke/execution, object/executable byte
differences, invalid lists, duplicate/missing sources, stale directories,
inventory drift and argv containing spaces/quotes. The passing case's smoke
commands each see another running and never more than the harness's 4 jobs,
and its timing rows keep the list's order; a failing smoke command stops a
30-second one in under 10 seconds, a smoke command past its deadline keeps
status 124, and a job count of 0 is refused. Two timeout cases fork a
SIGTERM-ignoring descendant: one parent exits on SIGTERM and the other ignores
it. A test-only child subreaper verifies that both descendants die from SIGKILL
and reaps them, cleaning up even if the runner regresses; both timing rows must
retain status 124. The five generated probes
also compile and execute independently with the host's `cc`. The hosted job runs
these checks with fatal AddressSanitizer, UndefinedBehaviorSanitizer and leak
detection:

```sh
cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all tests/ci/selfhost.c -o /tmp/test-selfhost
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 /tmp/test-selfhost
```
