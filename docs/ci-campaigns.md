# Bounded, resumable native measurement campaigns (#2036)

`9700x.yml` prepares one native campaign, runs its measurements in separate
hardware jobs, and verifies the retained evidence on a hosted runner. The
existing runner hooks acquire and release the shared machine lock for each
hardware job. There is no nested machine lock or second admission queue.

The campaign preserves its original 77 measurement steps, selector conditions,
CPU placements and inner timeouts. The whole-link case adds `--no-linker-fork`
for supervised execution. Native correctness still qualifies the
exact executable before measurements. Pull requests and merge-queue runs
continue to use their existing hosted correctness policy and do not queue
hardware jobs. The generated-program portfolio adds one case to the existing
`programs` block. Its separate verdict reports any coverage left incomplete
when that block reaches its existing limit.

## Jobs and bounds

1. `benchmark-prepare` checks admission, stages the toolchain and frozen
   inputs, builds the executables and runs the required full native inventory
   or the existing qualified backlog smoke. It publishes the preparation only
   after every identity is fixed. A valid resumed preparation skips those
   builds and native tests; its requested native mode must match.
2. `benchmark-blocks` expands the fixed inventory below, with
   `max-parallel: 1` and `fail-fast: false`. Each item takes the real machine
   lock through the runner hook, checks the Madrid window before setup,
   verifies the prepared inputs, runs its selected cases and retains evidence.
   Completing the job lets other existing lock users run before the next item.
3. `benchmarks` is the hosted collector. Its historical job name remains
   `Native tests and benchmarks on Benchpress (Ryzen 7 9700X)` for the coverage
   interface. It verifies all required block receipts and reconstructs the
   paired resource for the existing hosted performance reader. If preparation
   evidence is missing, ambiguous or fails verification, it publishes an
   incomplete report with the preparation job's outcome and fails the aggregate.

The source of the inventory is
[`tools/ci/campaign-inventory.tsv`](../tools/ci/campaign-inventory.tsv).

| Block | Cases | Measurement bound | Hardware job timeout |
| --- | ---: | ---: | ---: |
| `machine` | 11 | 300 s | 17 min |
| `object` | 16 | 300 s | 17 min |
| `frontend` | 20 | 300 s | 17 min |
| `paired` | 1 | 150 s | 15 min |
| `checker-compare` | 1 | 420 s | 19 min |
| `compiler` | 10 | 300 s | 17 min |
| `backend` | 14 | 420 s | 19 min |
| `programs` | 2 | 360 s | 18 min |
| `vectors` | 1 | 420 s | 19 min |
| `helpers` | 1 | 360 s | 18 min |

The measurement bound starts when `campaign begin` reserves an attempt. It
includes subsequent input verification, command execution, step sealing and
between-step delays. Final block publication and artifact transport are
bounded by the outer job timeout. Every step receives only the remaining
block budget.
The outer job rounds the measurement bound up to whole minutes and adds two
minutes for its other steps. GitHub starts this timer before the runner hook,
so the outer job also allows the hook's existing ten-minute wait for the
shared lock. The qualification's backend job waited about four and a half
minutes and completed whole-link measurement before its former nine-minute
timer cancelled the next stages. The measurement limits in the ledger still
start after lock acquisition. Before setup, the Madrid check requires the
full outer timeout plus the existing five-minute cleanup allowance to fit
before the cycle's 08:00 deadline. [Backend attempt](https://github.com/buster14a/buster/actions/runs/47535839861/job/145735963576)
Preparation keeps its existing 20-minute backlog or 25-minute full timeout
and its existing admission bound. It is not part of the measurement budget.

The December 1 unchunked snapshot spent 243 seconds on whole-link measurement
and 54 seconds on floors. The December 5 campaign receipts added about six
seconds per case outside the measured process. The whole-link variants run
in `backend` so neither block has to fit both the full link and floors
measurements. The 420-second backend bound allows about 80 seconds above the
historical step costs and observed per-case overhead for its full selection.
[Unchunked snapshot](https://github.com/buster14a/buster/actions/runs/46550395145) · [Campaign receipts](https://github.com/buster14a/buster/actions/runs/47516949997)

The cumulative measurement budget is 1,200 seconds for a backlog campaign
and 1,500 seconds for a full campaign, across all retained attempts. These
are budgets, not expected runtimes. An interrupted attempt without a sealed
result consumes its entire reserved budget; interruption cannot reset it.
An exhausted campaign remains incomplete. Starting a distinct request
creates separately identified evidence and does not erase the old campaign.

All ten blocks are represented, including blocks whose cases the existing
selector skips. A skipped case has no execution receipt. A failed or
partially executed case cannot be relabeled as skipped. An already accepted
block is verified and returns `run=false`; it is not measured again. Such a
verification job still incurs the runner hook and setup costs.

## Immutable preparation and request identity

The private cache stores campaigns under
`$BUSTER_CI_CACHE/campaigns-v1/REQUEST_SHA256` (or the existing per-user CI
cache default). The request key includes the repository. Manual dispatches
default to their workflow run ID, which survives GitHub reruns. The optional
`campaign_request` input lets a caller resume the same request in a later
dispatch of the same source and configuration. Distinct manual dispatches
have distinct concurrency identities; a later request cannot replace an
earlier pending request merely because both target one branch.

Nightly backlog and snapshot requests without an explicit campaign ID use
the existing coordinator's calendar date, purpose, measured first-parent SHA
and snapshot pin. A retry in that cycle resumes the same state. A new date
or a different pin creates a new campaign. The parsed cycle is also bound
in the specification when a caller supplies an explicit request ID: reusing
that ID on another date fails, even when source and snapshot pin repeat.
Run/sequence changes within the same cycle remain resumable. This consumes
the existing request identity; it does not change planner admission, snapshot reservation
or the first-parent backlog.

`specification.json` binds the source and base revisions, request, purpose,
snapshot, selector outputs, measurement selection, required native mode,
workflow/harness recipe, build configuration and native target. Reusing the
same request with different values fails. The preparation retains a private
detached source tree and the actual prepared executables; a resumed block
never silently rebuilds them.

`contract.json` adds the complete ordered case inventory and block bounds,
the campaign budget, and SHA-256 identities for the actual executables,
toolchain commands, paired plan, saved environment and source manifests.
Its exact byte digest is the campaign ID. The saved environment binds the
host fingerprint, native qualification mode, corpus and executable paths.
Every executed case verifies the pinned input bytes before and after the
command. The check hashes the inputs on parallel threads, one per CPU the
process may run on and at most 16: with a full campaign's 27 inputs (1.19 GB,
ten of them compiler executables), a case's time outside its command on the
9700X fell from 5.6 s, one file at a time, to 1.5 s (#2029).
Every block also verifies source contents and the directory/file/
symlink inventory of the source directories and external c-testsuite, SQLite
and RAD Debugger checkouts.
An extra file that a wildcard benchmark could read therefore invalidates
reuse even if all previously listed files remain unchanged.

The frozen corpus is verified before and after each block using
`fetch-corpus.sh --verify DESTINATION`. This mode performs no fetch or
extraction. It checks the original manifest digests, every input byte,
file counts, file kinds and pinned predefines at the actual input root.
The top-level manifest's historical absolute paths are provenance, not
locations to read. Both the staged corpus and the historical absolute corpus
used by existing measurement recipes are verified.

`prepared.complete` is the final durable publication marker. A crash before
that marker preserves the unfinished preparation under `preparations/` and
allows a clean preparation attempt. A missing marker after any accepted
block is treated as damage and cannot discard that evidence to start over.

Preparation currently uses the existing native build barrier once. The
optional `measurement_bundle=qualify` path from #2035 prepares a hosted bundle
before requesting the hardware runner, then compares it against the campaign's
saved source and native binaries inside `benchmark-prepare`. A resumed
preparation still captures the current bundle attempt; its reference build
duration is unknown because that attempt performs no build. The capture stays
in the job's artifact directory, and the hosted `zen5-bundle-report` consumes
the preparation job's independent digest. Production measurements continue
to use the sealed native binaries. A future qualified producer can retain
this consumer contract: exact source/configuration identities, verified
executable bytes, qualified native mode and the complete case inventory.

## Paired units and cancellation

The SQLite checker case remains one indivisible `time-runs` acquisition:
fresh warmups, all configured main/head/main-again observations, and all four
verified checker offsets. Resuming an incomplete block starts a new whole
attempt. It never completes an old pair with a new observation, combines
unfinished units, or retries an accepted comparison to seek a favorable
effect.

The existing paired reader validates the acquisition before its case can
complete. Complete regressions and complete inconclusive comparisons count
as executed measurement coverage; their verdict remains visible. Invalid
or incomplete observations fail the case. The sealed case log binds the
exact manifest and observation resource digests, and the hosted collector
checks both again before handing them to the reader. Baseline promotion
continues to require the [existing explicit decision](performance/readers.md#input-identity-and-baseline-promotion).

`campaign_process.h` uses a Linux subreaper, process groups and repeated
adopted-child cleanup. Timeout and cancellation terminate and reap escaped
children, including double-fork/`setsid` descendants, before the supervisor
returns. A command that exits while leaving children behind cannot receive
a clean receipt. Parent-death handling is armed at CLI entry, before contract
reads or hashing, so an orphan cannot later start work. The supervisor checks
the parent process when Linux sends a parent-death notification because the
runner's launching thread can exit while the job process is still alive.
The runner hook continues to own release of the actual machine lock. Final
evidence is required even if a kernel or hardware failure interrupts the job.

Measurement cases set `BUSTER_EXIT_HELPER=0` for every executable in the
case. Buster normally lets an orphan finish its address-space teardown while
the parent proceeds, which can overlap the next sample. The pinned
performance checkout also disables automatic Git maintenance so its fetches
cannot leave background maintenance behind. Use the same settings for both
recipes when comparing a chunked run to an unchunked run. Historical results
with the exit helper enabled measured a different process-exit recipe. The
paired checker and generated-program manifests bind the exit-helper setting
in their recipe digests. The whole-link case also keeps mold and wild in the
foreground for warmups and measured invocations, so their timings include
teardown. Use the same foreground setting for a paired recipe comparison.

## Evidence, reruns and coverage

Each block retains all attempts in its artifact, not only the accepted one:

```text
state/contract.json
state/blocks/BLOCK/complete.json
state/blocks/BLOCK/attempts/ATTEMPT/begin.json
state/blocks/BLOCK/attempts/ATTEMPT/CASE.argv.json
state/blocks/BLOCK/attempts/ATTEMPT/CASE.log
state/blocks/BLOCK/attempts/ATTEMPT/CASE.result.json
state/blocks/BLOCK/attempts/ATTEMPT/outcomes.json
state/blocks/BLOCK/attempts/ATTEMPT/result.json
```

The GitHub-generated shell body is retained separately in the attempt's raw
directory. Its digest is bound into the recorded command and log. JSON
receipts are atomic, no-clobber envelopes containing the record and its
SHA-256. A block completion names exactly one complete attempt and its
receipt digest. The report verifies the complete chain and raw logs without
requiring the original machine's binaries to remain available.

Artifacts are named `campaign-prepare-ATTEMPT`,
`campaign-block-BLOCK-ATTEMPT` and `campaign-report-ATTEMPT`, retained for
90 days. The collector downloads only its own workflow run's campaign
artifacts. GitHub's failed-job rerun keeps successful jobs from earlier
attempts, so the collector selects the latest eligible numeric artifact
attempt per item, rejects incompatible identities and verifies the accepted
evidence chains and every attempt's accounting receipts.
The current preparation and block matrix must still have successful results;
old receipts cannot excuse a currently failed or cancelled hardware job.

Coverage records use version 3 with `hardware_protocol=campaign` and the
measures past their band, `moves` ([CI](ci.md)); version 2 records have the
same protocol and moved nothing. Historical version 1 records remain the
original single-job protocol. Campaign coverage
requires the preparation, all ten distinct declared block jobs, the hosted
collector and the valid coverage record. Missing or extra blocks, duplicates,
unknown protocol values and incomplete artifacts never imply completion.

For a version 2 or 3 failed-job rerun, the coordinator and calendar observer use
the latest execution of each stable job name within that same run, bounded
by the recorded attempt. A later failure overrides an earlier success.
The observer independently validates earlier attempts before folding them;
unreadable attempts make evidence unavailable. Historical single-job records
keep their existing strict attempt rule. Hardware completion is the actual
end of the preparation and block jobs, so later hosted reporting does not
turn work completed before 08:00 into work performed outside the window.

An incomplete campaign keeps the nightly state pending/deferred/interrupted
as appropriate; it never completes that first-parent state or the full
snapshot obligation. The coordinator's existing time window, snapshot
reservation, request budget and retry decisions remain in charge.

## Offline replay and validation

The command is C; shell provides Git, environment and artifact transport.
It reuses the performance tools' JSON and SHA-256 implementation.

```sh
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -pthread \
    tools/ci/campaign.c -lm -o build/campaign
build/campaign init CONTRACT STATE
build/campaign begin CONTRACT STATE BLOCK ATTEMPT
build/campaign step CONTRACT STATE BLOCK ATTEMPT CASE -- COMMAND ARG...
build/campaign finish CONTRACT STATE BLOCK ATTEMPT OUTCOMES_JSON
build/campaign report CONTRACT STATE

bash tests/ci/campaign.sh
bash tests/ci/campaign-transport.sh
cc -std=c17 -O2 -Wall -Wextra -Werror tools/ci/changes.c -o build/changes
build/changes --self-test
bash tests/ci/nightly.sh
bash tests/ci/nightly-observe.sh
```

The campaign tests cover process cancellation, escaped descendants, parent
death before admission, immutable identities, complete/skipped case rules,
interrupted budget accounting, whole-block retry, tampered logs and receipts,
saved-source closure, preparation recovery and failed-job artifact reuse.
The selector fixtures pin every measurement case, its original guard,
supervision, sequential matrix and hosted collector. Nightly fixtures cover
every record format, all required jobs, window refusal, real hardware end
times, rerun inheritance boundaries and a version 1 ledger carried forward;
the transport fixture covers a case's move.

The full Benchpress qualification accepted all ten blocks with 73 executed
cases and five selector skips. The ledger charged 1,448.710 of 1,500 seconds.
The longest measurement lock hold was 355.200 seconds. Median elapsed time
outside each supervised command was 6.087 seconds, including verification
and receipt handling. The paired checker completed its fixed plan with both
contemporaneous reference series. [Qualification](https://github.com/buster14a/buster/actions/runs/47542141834/attempts/3)

The historical unchunked run used a different revision and process-exit
recipe, which limits comparisons of total throughput and statistical power.
The measurement record retains the lock timings, raw receipts, incomplete
attempts and paired observations. [Measurement record](https://github.com/buster14a/buster-performance/tree/770a7bd48de3f36bd6f74ed35495621205ace1dd/docs/measurements/campaign-blocks-2036-2026-12-05)
