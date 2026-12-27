# Evidence-job fixture latency

`src/tests/tools/ci/evidence-fixtures.c` remains the public fixture runner used by `9700x.yml` with the `nightly`,
`caches` and `build-benchmarks` suite arguments.
The suite bodies are the sibling C fixtures (`src/tests/tools/ci/nightly-fixtures.c`,
`src/tests/tools/ci/caches-fixtures.c` and `src/tests/tools/ci/build-benchmarks-fixtures.c`). The runner selects and
logs start/completion,
and prints the
runner's CPU model and count first, so that a suite's time compares between runs
on the same model. The elapsed time includes the child fixture's cleanup.
Failures retain their original exit status and stop the workflow step before
admission; neither cleanup nor coverage assertions are removed.

## Selection boundary

Direct/local invocations run full fixtures. `--all` also forces the full suite
inside Actions, for example `src/tests/tools/ci/evidence-fixtures nightly --all`.

Only `GITHUB_ACTIONS=true` and `GITHUB_EVENT_NAME=pull_request` may skip work.
The event must contain valid base/head commit IDs, checkout HEAD must match
`GITHUB_SHA`, and its two parents must be exactly the event's base and head.
Both parents must be readable and the tracked checkout must be clean. The diff
compares the synthetic merge with its first parent, not just the PR's latest
commit. It uses NUL-separated names and disables rename detection so a deletion
or rename out of infrastructure cannot disappear from selection.

A nonempty diff containing only `src/**/*.c`, `src/**/*.h`, unrelated Markdown
under `docs/`, or `README.md` skips the expensive fixture bodies. CI documents
(`docs/ci*` and `docs/commands/ci*`) still run them. All other paths run the
fixtures: workflows, tools, tests, build scripts, CMake, hooks, generated files
and newly introduced/unclassified paths. Missing or malformed metadata,
incomplete/shallow history, mismatched refs, Git failures and an empty or
incomplete change list also run everything. This is a narrow exclusion, not an
allowlist of infrastructure dependencies that can silently miss a new one.

The lightweight selector/reporter regression suite runs before nightly fixture
selection on every invocation, including compiler-only PRs. It covers real
merge histories, missing parents, wrong metadata, non-PR events, forced full
runs, dirty checkouts, Git failure, infrastructure renames, NUL-delimited names,
unknown paths and failure/cleanup reporting.

This selects **infrastructure regression fixtures only**. The actual
`src/buster/tools/ci/nightly-worker.c evidence` command remains unconditional in the workflow.
Hosted compiler correctness, sanitizer scope, hardware admission, required
aggregate checks, host locks and nightly windows are unchanged. No main-push
path filter or prior-run success cache is introduced.

## Nightly fixture time

The nightly suite took 382 s in hosted run
[46634067505](https://github.com/buster14a/buster/actions/runs/46634067505/job/142595839972)
and 402 s on a 4-CPU cloud machine, almost all of it one CPU's (#3873). A
timestamped trace of its top-level lines and a timing stand-in for `cc` put 357 s
of that machine's 405 s in compiling `src/buster/tools/ci/nightly.c` at `-O2`, once in each
of its 126 calls of `src/buster/tools/ci/nightly-worker.c`. Now the first call builds the tool
with the script's own command, as every job does, and the later calls copy that
build (`NIGHTLY_TEST_TOOL`), as `src/tests/tools/ci/nightly-observe.c`'s cases already
reused one (`NIGHTLY_OBSERVE_TEST_TOOL`). A broken compile line still fails the
suite at its first call.

The build with ASan and UBSan and its self-test, 8 s of one CPU, run in the
background beside the glue's cases. The suite waits for them, shows their output
and fails on their status before the planner's cases use that build; an early
failure waits for them before removing their directory. The observer's
`api-failure` case logs the collector's one-second pause before a failed read's
second try through a `sleep` on its PATH, instead of waiting it, and checks
that each failed first try pauses and that a successful collection doesn't.
The production pause is unchanged.

On that machine `src/tests/tools/ci/evidence-fixtures nightly --all` went from 419 s (nightly 402 s,
observer 16 s) to 55 s (40 s and 14 s). On a hosted AMD EPYC 9V45 runner the
fixtures took 33 s and 10 s, where main's latest 15 runs took 232-382 s and
12-16 s. What remains is real work: the `-O2` build and its checks (6 s), the
evidence cases with the first call's build (8 s), the host identity step's runs
(12 s: each hashes the runner's real toolchain files), the coordinator's 39
calls (13 s) and the observer's 22 calls (11 s). The measurements and the
profiling harness are in buster-performance's
[`docs/measurements/ci-nightly-fixtures-3873-2026-12-01`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/ci-nightly-fixtures-3873-2026-12-01).

## Download regression

The cache fixture deliberately removes its local source after corrupting its
cached copy. Applying curl's production remote retry policy to that missing
`file://` URL caused approximately 255 seconds of exponential backoff. Local
file URLs now fail immediately; HTTP/HTTPS and other remote protocols retain
`--retry 8 --retry-all-errors --retry-max-time 240`. SHA-256 checks, lock-held
publication and temporary-file cleanup are unchanged.

`src/tests/tools/ci/cached-download-retry.c` inspects the production command through a
stand-in transport before the real cache suite runs. It checks local and remote
arguments, partial-transfer rejection, digest rejection, temporary cleanup,
recovery and cache reuse without network access or real retry sleeps. The
existing real file://, Git-mirror and manifest fixtures still run afterwards.

The original observed job is
[42389315754 / 128453332149](https://github.com/buster14a/buster/actions/runs/42389315754/job/128453332149).
Its nightly success message at 16:05:06 UTC was followed by the cache suite's
success at 16:09:22, then build fixtures at 16:09:33. That quiet interval was not
proof of slow nightly cleanup; retaining separate suite timings avoids that
misattribution. Hosted job timings are CI latency observations, not compiler
performance measurements on the 9700X.
