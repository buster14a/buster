# Wavefront: timing a compile

How to time the compiler: `wf_bench` and its code placements, the counters by stage, the census and `wf_memtrace`. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Counters by stage and the census

- **Non-multiplexed per-stage hardware counters (`--perf-stages`):**
  ```sh
  taskset -c 2 ./build/buster-wf --perf-stages 5 /path/to/unit.c /dev/shm/out.o [flags...]
  ```
  Runs an uninstrumented 4-event reference pass (`cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`) followed by three separate non-multiplexed 4-event passes (`<= 4` hardware events per pass; fails if `running_pct < 99.5%` on any stage):
  1. Core HW: `cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`
  2. L1/TLB caches: `L1D-loads:u`, `L1D-load-misses:u`, `L1I-load-misses:u`, `dTLB-load-misses:u`
  3. Zen 5 raw: `op_cache_hit_miss.op_cache_miss` (`0x20000048f`), `de_no_dispatch_per_slot.no_ops_from_frontend` (`0x1000001a0`), `de_no_dispatch_per_slot.backend_stalls` (`0x100001ea0`), `ex_ret_ops` (`0xc1`)

- **Census and M1 trace recording (`--census`, `--census-json`, `--census-fns`, `--census-skip-tsv`, `--census-skip-expect`, `--record`):**
  ```sh
  ./build/buster-wf --census --census-json /dev/shm/census.json --census-fns /dev/shm/fns.tsv --census-skip-tsv /dev/shm/skip.tsv --record /dev/shm/trace.wfr --no-write -c [flags...] input.c ...
  ```
  Counts all nine M0 categories (statements by kind/length and `<= 64`-token slice coverage, records by operator/form/type class and cold rate, calls by arity and argument forms, member accesses and offsets/bit-fields, macro stops by plan kind, directive lines and skipped groups, file-scope declarations vs used symbols, locals/shadows per function, body tokens, and C17/GNU idioms), category 10 (`#5521` M0.3 CFG acyclicity, structured loops, forward/backward/computed `goto`, Duff's-device / jump-into-loop / Tarjan multi-entry SCC irreducibility, and true explicit+implicit leaf counts, with optional per-function TSV via `--census-fns`), and category 11, the C3 skip census (`#5715`): 34 named lowerer arms that consume tokens without emitting, by arm tokens and hits. `--census-skip-tsv` writes `arm<TAB>tokens<TAB>hits` per arm; `--census-skip-expect` requires a reviewed TSV with all 34 arms exactly once as `arm<TAB>tokens<TAB>decision<TAB>reason` (`inert`, `handled`, `fix` or `refuse`), including zero-count arms, and fails on any unknown, duplicate, missing or changed arm, so a new skip arm or count differs in review. The reviewed corpus lists live under `src/samples/compiler/skip_census/`; the `skip` gate checks SQLite, Lua, musl and c-testsuite against them. The run also writes a binary `WFR1` recording with `--record`, which the M1 kernel prototypes read (`wf_kernels.c`, deleted in #5358; [their record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-m1-2026-12-12) pins the commits that hold it). A recording is the `WfRec*` structures as they stand, so a reader refuses a `version` it was not written for; `BUSTER_WF_REC_VERSION` changes with them and is 5. Version 4 (#6202) gave symbols, parameters and members their type's code and the recording a section of the units' type rows, which those codes number, and version 5 gives a function room for 128 parameters. `buster-wf --test` (`wf_test_record_format`) reads one back. All census hooks sit under `#if BUSTER_WF_ENABLE_TRACE`, leaving `buster-cc`
  bit-identical.

## Timing and code placement (`wf_bench`, `tools/dev/pad.c`)

- **The 1% gate: `wf_bench --sweep`** (`src/buster/tools/dev/bench_sweep.c`) times a committed change against its merge base
  with `origin/main` on the 9700X, whole: it builds both at the eight standard pads, checks the placements, copies them
  to the machine, takes the lock for holds of under two minutes with pauses between them, and prints the table for the pull
  request.

  <a id="when"></a>**When: once, after the review.** Open the pull request with its gates passed and say in the body that the timing
  comes after the review. When a review has cleared the code, sweep that head once, put the table in the body, and queue
  the pull request if it is within 1%. A review that finds something changes the code, and a sweep from before it is lost.
  On December 28, 2026 the 27 sweeps sent by noon were for 13 issues, and the 17 that had been admitted by then had waited
  a median of 37 minutes for it. The linker's `wf_bench --linker` follows the same rule.
  - **A reviewer** reads the code and the tests. A sweep that is still to come is no finding, and REVIEW CLEAR doesn't wait for it.
  - **Over 1%:** fix it, have the fix reviewed, and sweep again.
  - **To tune, or where speed is the point of the change,** count instructions in your own container and time a cell or
    two on the 9700X while you work. The sweep still comes once, at the end.
  - **No more corpora than the change needs:** `sqlite3,shell`, and what **Inputs** below adds for the lexer, the
    preprocessor and large changes. The first two take 31 s of the machine for `buster-cc` and 112 s for `buster-opt`, the five for the
    lexer 2 and 5.6 minutes, and all eight 4.4 and 12.6 minutes.

  <a id="shared"></a>**Which programs: each one that compiles the changed code.** The [queue's planner](ci.md#profiles) refuses a head that lacks one.
  - **`compiler/opt/`** is only `buster-opt`'s, `compiler/cxx/` only `buster-cxx`'s, and `predefs.h` only the two C drivers'. All other files of
    `compiler/` are shared: a change there needs a sweep of `buster-cc`, one of `buster-opt` and one of `buster-cxx`, which takes 22 s, in one hold.
  - **Each change of `buster-opt`** also needs what it generates compared. If speedtest1, radbin and Lua compile to the same
    objects with both builds, that is enough and takes nothing of the 9700X. `runtime/samerun.sh` in the record
    [wavefront-vector-size-places-5573](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-vector-size-places-5573-2026-12-28)
    compares them. Otherwise they are timed: 25 pairs at three placements, about 95 s of runs. The limits are [#5520](https://github.com/buster14a/buster/issues/5520)'s.
  - The owner kept this rule on December 30, 2026, with these times known. Without it a shared change could slow the C++ driver or the generated
    code unseen.

  <a id="line"></a>**Waiting for a turn.** `--sweep`, `--linker` and `--build-times` stand in one line for the 9700X
  (`src/buster/tools/dev/bench_line.c`). Each of them always has one request at `exclusive.sh`, and whoever's request is
  granted does the hold of the one that is first in the line:

  - **The comparison with the least time left goes first.** So a sweep of a minute goes between two holds of a linker
    comparison of a hundred minutes. `run.log` says at each turn how long it waited and about how much is left.
  - **Every fourth turn goes to the one that joined the line first,** until that is finished. So the oldest always gets on, and each
    one is the oldest some day. Until then a long one can go for hours without a turn while shorter ones come.
  - **`exclusive.sh` still grants the machine alone,** one hold at a time. Everything else asks there as before, and can have one hold of
    each comparison in front of it.
  - **A job of CI goes before all comparisons** (the owner's decision of December 29, 2026). If one waits when a comparison's request is
    granted, that does no hold, gives the machine back and asks again. `line.log` says so. A job is known by its runner's hook,
    which waits as `flock LOCK bash ...`. One that is stuck and doesn't take the machine 60 times in a row holds nobody up any longer. In the
    night before, CI had waited five hours for 13 minutes of work, and two of its eight nightly runs were completed.
    A comparison sent from a checkout without this rule doesn't give way, and neither does a command that a session runs under
    `exclusive.sh` by itself. The 60 times are a count, not a time: `exclusive.sh` settles the machine before each.
  - **Who asked isn't who is timed.** `exclusive.sh` names the comparison whose request it was. The one that has the hold says so in its
    own `run.log`, with the name of the one that asked. What `exclusive.sh` said to a request is in `line.log`.
  - **A hold is its comparison's own, whoever asked:** it has its controller's environment, directory, CPUs, limits, priority and
    output, and otherwise doesn't start, which is a failed hold. Whatever `exclusive.sh` sets for what it runs stays as it has set it:
    today that is `BUSTER_9700X_HELD` alone.
  - **A failed hold** pauses for 30 s, and others go meanwhile. A controller that ends or is stopped (`SIGSTOP`) keeps nobody. A
    stopped one gets one more hold at most until it goes on.
  - **A comparison that is finished ends at once.** Its last request stays at `exclusive.sh` and serves somebody else. So a
    `wf_bench --line serve` whose comparison is over is no mistake. If its directory is gone by then, it serves nobody.

  The line is `~/buster-fast-bench/.wf-turns`, with a ticket for each controller and the count of the turns. A ticket has a command
  that others run, so the directory belongs to one user (mode 0700), and `wf_bench` refuses any other. Leave its files alone: a
  dead controller's ticket is removed by the next one that looks. A `wf_bench` from before the line asks `exclusive.sh` for
  itself, and those of December 28, 2026 have a line of their own (`.wf-line`), of which only one asks at a time. That one place
  is all they have, so merge `main` before you send a comparison.

  Leave `BUSTER_SWEEP_LOCK` unset on the 9700X. Any nonempty value selects trial mode, even a wrapper around
  `exclusive.sh`. A trial has a line beside its directory, which it shares with trials that have the same parent.
  `BUSTER_SWEEP_PAUSE` is the pause after a failed hold in a trial.

  ```sh
  clang -O2 src/buster/tools/dev/bench.c -o build/wf_bench -lm
  build/wf_bench --sweep build build/sweep-6211 /tmp/wf-inputs   # inputs: fetch-pinned wavefront /tmp/wf-inputs
  build/wf_bench --sweep send build/sweep-6211 claude-6211 "Wavefront: packed bit-fields (#6211)" https://github.com/buster14a/buster/pull/6211
  build/wf_bench --sweep report build/sweep-6211                 # 0 within 1%, 1 over it, 3 not finished
  ```

  **Optional clocks (#6528).** Put `--clocks` before `send` above, or resume on the machine with
  `./wf_bench --sweep --clocks run . >>run.log 2>&1`. Every start gets a new local ID. For sharing, extract only
  the tab-separated clock rows. The rest of the log can name other sessions.

  ```sh
  awk -F '\t' '$1=="sweep-clock-v2" && NF==8' run.log >clocks.tsv
  ```

  The columns are `sweep-clock-v2`, manifest ID, `run.turn` (16 and 8 hex digits, turn zero for the controller),
  event, begin and end in `CLOCK_MONOTONIC_RAW` nanoseconds on this boot, index and status. A point repeats its
  time. Join on machine, boot, manifest and run, then turn. Keep a missing end or a mismatched key separate.

  - `start`, `queue`, `admit` and `end` cover the controller. `queue` and `admit` are the same moment.
    `request` to `return` is from asking for a turn until the controller hears of the hold's end, so it includes the wait in the line.
    `pause` to `resume` is the sleep after a failed hold, or nothing. In `sweep-clock-v1` the wait in the line was between
    `queue` and `admit` and between `pause` and `resume`, and `request` to `return` was the call of `exclusive.sh` alone. So don't
    compare the spans of the two.
    `return` and `pause` carry the hold's status. Three consecutive failures still stop the run.
  - `entry` begins the inner command **after** the lock and any settling. Request to entry includes both, the wait in
    the line and process startup. A true lock wait needs an independent observation of blocking and acquisition.
    Never subtract the time printed for another holder.
  - `verify`, each `cell` and `held` reuse the holder's clocks and include status. Their rows are written
    after the hold timer stops. Cell indices start at zero in pad then corpus order, with the retest indices
    following all first passes. For `held` the index gives the number attempted. `oversize` repeats a cell
    over 100 s for the owner to inspect. Count its time once. A cut can lose the whole batch of rows.
  - To timestamp supersession, the **submitter** can copy the manifest ID and the controller key from the
    `start` row and, on that same machine and boot, run
    `./wf_bench --sweep superseded . MANIFEST RUN.00000000 2>>notes.tsv`. This checks the manifest and emits
    one observation. Match it to that start before using it. It neither signals a controller nor changes
    any work or result. Without an observation the owner's intent is unknown.

  Only `report` decides completeness and the gate from samples and receipts. Neither clocks nor a successful
  controller exit establish either.

  - **Order (#7192).** One cell makes two sets of four fresh copies on the first pass (four fresh sets on a retest) and
    reuses those same files across all its rounds, running each copy twice in a row and counting only the second run
    after warm-up round 0. Even sets (0, 2) run `main`, `head`, `head-again`, `main-again`; odd sets (1, 3) swap the two
    halves to run `head-again`, `main-again`, `main`, `head`, so every quartet position hits main and head equally
    without extra runs. Earlier fixed-order sweeps ran every set in the even order, where slow ends could hide a loss
    (`#6214` saw up to 0.7% by position). Standalone `--pair`, `--both-orders`, `--linker` and `--build-times` keep
    their existing schedules.
  - **The gate** reads the slowest placement using unrounded ratios (exact `1.01` passes; a value such as `1.01004`
    prints `1.0100` yet exceeds `1.01`). A corpus over 1.01 at a pad is timed there again for all 25 rounds with eight
    copies a build, and that unrounded ratio decides. The report gives both, and the second one's own control and copy
    spread.
  - **Clear passes.** The first pass takes up to 25 rounds at every placement. After odd rounds 13 through 23, a cell can
    finish if every possible completion puts the unrounded 25-round ratio strictly below 1.0075 (equality at 1.0075
    refuses, so all four `#7192` examples with `q >= 1.008` run all 25 rounds; `--self-test` verifies genuine early stops
    using those same four slow-place patterns at `q = 1.0060` across checkpoints 13..23) and within 0.5 percentage
    points of the current estimate. This leaves 0.25 percentage points clear of the 1% limit. Otherwise the same copies
    keep running; retests always run all 25 rounds. Standalone `--pair` and `--corpora` still use the requested round
    count.

    For each copy, the median of 25 after-itself times is both the 13th smallest and the 13th largest. Its smallest
    possible final value is the 13th largest time so far, and its largest possible value is the 13th smallest. Divide
    the sum of head's upper bounds by the sum of main's lower bounds for the worst ratio. The opposite bounds give
    the best ratio. The report marks shorter estimates with their round counts. The bounds apply to the gate ratio
    for those copies. They say nothing about a new set of files or the precision of the controls.
  - **Inputs.** `BUSTER_SWEEP_CORPORA` names the corpora: `sqlite3,shell` by default, and `lua33`, `musl1336`, `ctest220`,
    `raddbg`, `radbin` and `lnk`. `BUSTER_SWEEP_DRIVER=buster-opt` times the optimizing driver at `-O2`, and
    `buster-cxx` C++'s, up to its index of a unit with most of libstdc++'s headers, its one corpus `headers`.
    `BUSTER_SWEEP_BASE` names another base. All eight corpora at eight pads give 64 cells before retests. Each hold aims
    for 100 s. To decide whether another cell fits, the runner uses that corpus's time per round and allows for all
    25 rounds with the planned copy count. Until the corpus has run once, it uses the longest cell in the hold.
  - **Comparing two programs or levels (#7190).** Set `BUSTER_SWEEP_BASE_DRIVER` and `BUSTER_SWEEP_DRIVER` (and
    optionally `BUSTER_SWEEP_BASE_FLAG` and `BUSTER_SWEEP_FLAG`) to give each side its own program, optimization level,
    timed command and hot-function list; without these variables everything stays as before. One revision is allowed
    when the two sides differ in program or optimization level (`BUSTER_SWEEP_BASE=HEAD` or a commit SHA), and still
    refused when both sides have the same program and level. To time `buster-cc` against `buster-opt -O0` at one
    revision on `sqlite3,shell` at all eight pads:

    ```sh
    BUSTER_SWEEP_BASE=HEAD BUSTER_SWEEP_BASE_DRIVER=buster-cc BUSTER_SWEEP_DRIVER=buster-opt BUSTER_SWEEP_FLAG=-O0 \
      build/wf_bench --sweep build build/sweep-cc-vs-opt0 /tmp/wf-inputs
    build/wf_bench --sweep send build/sweep-cc-vs-opt0 OWNER TITLE LINK
    build/wf_bench --sweep report build/sweep-cc-vs-opt0
    ```

    When `buster-cc` is paired with `buster-opt -O0` and `BUSTER_SWEEP_BASE_FLAG` is unset, `buster-cc` also receives
    `-O0` so both sides run identical arguments. Whenever paired arms in `--corpora` or `--sweep` differ in argument
    count, argument length or executable path length (for instance `BUSTER_SWEEP_BASE_FLAG=-` with
    `BUSTER_SWEEP_FLAG=-O0`), `wf_bench` adds non-colliding `BUSTER_SWEEP_PAD_*` environment variables (chunked below
    Linux's per-string `execve` limit) so every arm starts with the same initial stack footprint (`argc + envc` pointers
    and `exec_path + argv + envp` string bytes, #445). Equal-argument sweeps and standalone `--pair` invocations keep
    their environment unchanged. The manifest begins with
    `sweep-v2` naming both sides' drivers and flags (ordinary PR sweeps keep the 4-word manifest, and `report` reads
    legacy directories byte for byte as before). Before cell 1, each side's binaries are checked independently against
    that side's program and timed level: `buster-opt -O0` must emit `-O0` code under its exact timed arguments and
    optimized code (matching `--opt-list`) when `-O2` is appended, telling it apart from `buster-cc`; a mismatch names
    the offending side (`base` or `head`) and runs zero cells. When the programs differ, placements are checked for
    eight distinct page offsets per hot function on each side independently with that side's hot list, with no
    cross-program comparison.

    **What a two-program or two-level sweep does not establish.** Its report names both programs and levels and marks
    the run diagnostic only; it emits no `evidence result speed` lines, so neither `receipt` nor the merge queue accepts
    it as pull-request speed evidence. It does not clear a pull request's 1% gate for `buster-cc` or `buster-opt -O2`,
    nor does it prove object equivalence or generated-program runtime quality (compare objects separately and use the
    runtime benchmarks for generated code). Because differing programs have different layouts and are not aligned to
    each other at individual pads, no single pad isolates the code difference from code placement (read all eight pads
    together). Finally, wall-time ratios do not separate front-end work, page faults, link flags or layout; use
    `--perf-stages` or `wf_memtrace` to attribute a difference.
  - **What counts.** `DIR/manifest` has the corpora, the driver's flag (or a `sweep-v2` header naming both sides), both revisions and the hashes of `wf_bench`, the drivers
    and the inputs. Its own hash names the sweep's directory on the 9700X and closes each corpus's samples at each pad, which
    count only with every run of every recorded round once, in order. New receipts carry `order=alternating-sets` before
    `rounds=` and validate `first`, `warmup` and `sample` arm/copy/predecessor sequences against the alternating-sets
    schedule; legacy receipts without `order=` (ordinary or `sweep-v2`) read as fixed order and reproduce archived
    reports byte for byte. Unknown, malformed or mismatched order tokens fail closed (direct `--sweep-receipt` keeps
    fixed order for an untagged prefix, requires `order=alternating-sets` with the 4-arm sweep shape for alternating
    order, and exits 2 on bad or mismatched tokens; `--sweep time` requires `order=alternating-sets`), and one sweep
    cannot mix legacy and alternating-sets cells. Use the current `wf_bench` for `report`. It checks
    the receipt's `rounds=` against the samples and recomputes both bounds for short runs. Earlier 25-round receipts
    still count. For tools that include `tools/dev/bench.c`, check `wfs_ratio`'s `read` flag and use that cell's
    `rounds` for
    both the sample count (`8 * copies * rounds`) and the medians. A retry has its own count. Historical `wall.c`,
    `split.c` and `cold.c` scripts with a fixed 25 belong with their original records. Each hold first pins itself
    to CPU 2 and checks the files there against the manifest in under 0.2 s. A mismatch stops the hold before timing.
    Then each side's driver shows that it is the one of this sweep (#7174, #7190). All are called `buster-cc` there, and the timed copies have
    names of their own, `wf_bench-…`. So it is a copy with such a name that is asked, and first with the arguments of the
    timing, on a small unit. A `buster-cc` makes `-O0`'s code of it, under `-O2` as well. A `buster-opt` at `-O2` optimizes it, and with
    `--opt-list` it says so of the same object; at `-O0` it makes `-O0`'s code under its timed arguments and optimized code (matching `--opt-list`) when `-O2` is appended. A `buster-cxx` takes a good unit and refuses a broken one. A build that is
    something else names the offending side, ends the hold before its first cell, and already ends `--sweep build` where the CPU runs the drivers. The
    copies are removed, and the timed ones are new files. A new way to choose the compiler or its mode needs its question in
    `wfs_asks`.
    Each timed cell also rechecks the selected corpus before taking any samples. SHA-256 of the files and
    descriptor uses the same implementation as `fetch-suite` on x86-64 with SHA, SSSE3 and SSE4.1, and
    the portable object-record implementation elsewhere. No digest is cached across cells.
    The last line of a hold in `run.log` says what its time went on. Put the manifest in the record beside `raw/`.
  - **After a failure.** A hold that is cut short costs one corpus at one pad: the next one goes on from there. Three failed
    holds in a row stop the sweep, and `report` shows the end of its log. Once the cause is gone, `./wf_bench --sweep run .` in
    its directory there goes on.
- **For the linker** there is `wf_bench --linker` ([guide](linker-comparison.md)).
- **The comparisons' builds: `wf_bench --check-builds DIR [REV]`** (`src/buster/tools/dev/bench_builds.c`) says whether both
  can
  still build an old revision and a new one. They compile each side from its own tree's description, so a change to how the
  programs are built can break them without anybody noticing. It builds `buster-cc` and `buster-opt` at two pads and
  `buster-ld` at its four places, of `REV` (`HEAD`) and of each revision that the file names, asks the drivers what they are
  as a sweep does, checks the places and times nothing: 77 s on four CPUs. `comparison-builds.yml` runs it on pull requests that change what the comparisons read. A step
  of [the restructuring](../structure.md) that changes how a revision is built adds the last one before it.
- **`wf_bench --corpora`** (`src/buster/tools/dev/bench_corpora.c`) runs it once for each of the seven pinned corpora,
  as
  the nightly campaign and `/bench wavefront` do; the file's comment has the environment it reads. What a corpus is stands in
  [one table](wavefront-checks.md#the-corpora). It prints each corpus's hash and times nothing if one differs.
- **`wf_bench`** (`src/buster/tools/dev/bench.c`) pins itself once to `--cpu N` (default 2). It times
  fresh processes with `posix_spawn` and `wait4`, so no launcher sits inside the timer.
  - It reports the SMT sibling's busy share over the timed window and fails above `--sibling-max`
    (default 2%). On the 9700X the sibling of CPU 2 is offline, and it says so.
  - The untimed warm-up run is printed as `first`. `--raw FILE` keeps every sample in run order.
  - `--perf-reps K` reads `perf stat -j` by key and rejects a running share that is not finite, is
    above 100 or under 99.5%, and any zero event runtime. `--self-test` checks the reader (7 cases),
    `--pair`'s split by state (2 cases), arm limit (2 cases), stack equalization (6 cases), M0 output/cycle/CI
    controls (6 cases) and `--both-orders` (26 numeric oracle rows, 8x1024 capacity, literal live run-order +
    live-vs-readback equality, positive control + 31 pre-spawn refusals, 35 corrupt/mismatched raw refusals),
    `--copies` (5 cases) and `--check-placements` (18 cases).
  - `--check-placements BIN1 BIN2... [::: HEAD1 HEAD2...]` reads ELF64 `.symtab` from each linked executable or PIE
    (`ET_EXEC`/`ET_DYN`; rejects relocatable `.o` objects). It fails unless the hot `wf_eval_expr`,
    `wf_lower_function_body_fast`, `wf_lex_tile_core`, `wf_pp_expand_raw_to_tile` and `wf_encode_flush`, and the warm
    `wf_handle_directive` and `wf_warp_inactive_if`, each have pairwise distinct `addr & 0xfff` across an arm's
    binaries. In `buster-opt` the first two are wrappers of 84 and 35 bytes, and its list has the walks behind them instead:
    `wf_eval_expr_base` and `wf_lower_function_body_base` for `-O0`'s code, B1's `wf_sink_walk_expr` and
    `wf_sink_walk_body`, and `wf_opt_ssa_finalize` for the rest of B1 (#7174). One program with any function that only
    `buster-opt` has makes all of them a `buster-opt`, so one that has lost a name is refused. If none has such a function, the
    last line says that a `buster-opt`'s walks would be unchecked, and a `--sweep` of `buster-opt` ends.
    With a second arm after `:::`, the head's binaries at the base's pads in the same order, each symbol
    must also have the same `addr & 0xfff` in both arms at each pad (#5237). It names every collision and mismatch.
    `--line-places N` in front of the binaries also asks for `N` different places of each in its 64-byte line, and `--linker`
    reads the hot functions of `buster-ld` instead. All lists are in `src/buster/tools/dev/hot_functions.h`.
  - `--perproc-list FILE` times one command a line; with `--perf-reps` the whole list is counted
    through `--run-list-once`.
  - `--pair -- LABEL cmd... ::: LABEL cmd...` interleaves builds round by round. It takes 1 to 8 arms; more exit 2
    before anything is timed (#5929; earlier builds silently dropped every arm after the eighth). A fresh process runs
    faster after a run of its own binary than after another arm's: in #5212's receipts the base by
    0.8% to 5.5%, the candidate by 0.2% to 3.1% (#5266). So each round runs every arm twice in a row,
    in the order given (`--repeat N`, 1 to 4, default 2; any other value exits 2): an arm's first run
    follows another arm, its second follows itself (`--repeat 1` times the after-other state alone, at
    half the cost, and prints GB/s beside it). After one untimed `first` run of each arm, round 0 is
    warm-up (printed as `warmup`, not counted); `--reps N` counts the rounds after it. Every sample
    line carries the arm that ran before it (`prev=`) and its state (`state=self` or `state=other`).
  - The summary gives each arm's median after itself and after another arm, with quartiles and
    counts, and each arm's ratio to the first arm's median in both states. **Ordinary `--sweep`
    gates keep those exact ratios and verdicts** (the after-itself ratio of copy means, the state a
    build is in: it starts the same compiler again and again). The after-other ratio is printed
    beside it. `--pair` before #5266 printed the median of per-round ratios; with two arms its
    rounds alternated between the two states and the median landed on round 0, so #5212's cells
    read up to 3 points off its after-itself ratios. `--self-test` checks that pattern.
  - **Output file state, whole-core cycles and matched 95% intervals (#6180 M0).**
    - `--out-state new` preflights every arm and any `--raw` path read-only before opening `--raw`
      or spawning any child: it rejects `--raw` aliasing any arm's output (exit 2) and refuses
      (exit 1) if any arm's output path already exists, leaving pre-existing files untouched
      (never truncated, unlinked or modified). Before each run (warm-ups included), it re-verifies
      the path is absent with `lstat`; after each successful run, it verifies with `lstat` that a
      regular nonempty file (never a symlink) was written and unlinks it outside the timer. Use
      `{out}` for harness-owned private `mkdtemp` outputs (which cleanup also removes on child
      failure); explicit `-o` paths assume caller-owned isolated paths on successful runs and are
      left untouched if a child fails rather than deleting an ambiguous file.
    - `--out-state existing` preflights every arm and any `--raw` path read-only before opening
      `--raw` or pre-creating outputs: it canonicalizes each parent directory (`realpath`) and
      basename, resolves existing symlinks (refusing dangling or non-regular targets), and checks
      both canonical paths and `(st_dev, st_ino)` across arms and against `--raw` both before
      pre-creation and by re-resolving all final outputs and `--raw` after the complete pre-creation
      pass. When opening `--raw`, `wf_bench` opens without `O_TRUNC`, validates the opened file
      descriptor's `(st_dev, st_ino)` against every arm's current output inode, and truncates a
      regular log only after that check passes, so aliases (`foo.o` vs `./foo.o`, symlinks, hard
      links, including aliases created during pre-creation) exit 2 without truncating pre-existing
      or pre-created targets. It pre-creates each arm's output once and checks that regular file's
      size before and after every run. Explicit `-o` outputs stay on disk; `{out}` placeholders live
      inside a fresh private `mkdtemp` subdirectory of `--copy-dir` with uniform-length names and
      are removed on exit.
    - `--core-cycles` opens a CPU-wide `cycles:u` + `cycles:k` perf group on `--cpu` across
      `posix_spawnp`..`wait4` (accounting for all user and kernel cycles on that pinned logical CPU
      including spawn/exit and interrupts), rejects multiplexing (`< 99.5%`), appends
      `cycles=... cycles_u=... cycles_k=...` to raw lines, and prints whole-core cycle summaries
      beside time.
    - **Matched fixed-round 95% intervals.** On fixed-round `--pair` runs (suppressed on shortened
      `--sweep` passes with `--sweep-receipt`, where early stopping uses the exact 25-round
      order-statistic bounds instead of fixed-sample Student-t intervals), `--pair` prints each 95%
      CI separately beside its own matching point estimate so no interval is attached to an
      unrelated marginal ratio:
      - Single-file (`--copies 0`): `paired-trim R [lo, hi]` — 20% trimmed mean of paired-round
        after-itself log-ratios with Winsorized variance and exact Student-$t$ (matching
        `wf_bench --linker`).
      - Multi-copy (`--copies >= 2`): `copy-gmean R [lo, hi]` — ratio of geometric means of copies'
        after-itself medians with two-sample log-scale Welch Student-$t$ (capturing `#5789`
        physical page-cache placement variance across copies) and `round-trim R [lo, hi]` — 20%
        trimmed mean of paired-round log-ratios of round copy geometric means (capturing
        round-to-round variance). `--copies 1` prints `round-trim` only.
      - Ordinary `--pair --core-cycles --out-state` continues to print `paired-trim` (single-file) or
        `copy-gmean` + `round-trim` (multi-copy). For `#6180`'s `-g` gate, use `--both-orders` below so slot
        order bias cancels and both intervals judge one combined B/A ratio.
  - **Both-orders four-arm comparisons (`--pair --both-orders`, `#7191`).**
    - **Arms and pre-spawn refusals.** Opt-in `--both-orders` requires `--pair`, `--repeat 2`, `--copies N` in
      `2..8` (sets of 4 fresh files, at most 32 files), `--reps R` in `2..1024` (full 1,024-round x 8-set capacity
      without truncation; 25 rounds x 8 sets = 3,200 counted-round compiles, one short 9700X hold per output state),
      and exactly four arms with canonical names and positions `A1 B1 B2 A2`. `A1` and `A2` must run one identical
      original full command and `B1` and `B2` the other identical original full command (all four may run the plain
      command for controls), compared before resolving `{out}` or creating copies. Wrong arm count, wrong/swapped/
      repeated arm names (even when all four commands are identical), leading/trailing/empty `:::` delimiters,
      unequal `A1`/`A2` or `B1`/`B2` commands, `--repeat != 2`, malformed/overflowing/out-of-range `--copies` or
      `--reps`, or `--sweep-receipt` exit 2 before touching outputs, opening `--raw`, creating copies or spawning
      any process. Pass `--equalize-stack` whenever `B1`/`B2` and `A1`/`A2` differ in command-line or path length
      (such as adding `-g`, `#445`).
    - **Orders.** After one untimed `first` run of each of the `4N` files and one uncounted `warmup` round (`round=0`,
      `F` then `R`), each counted round `r = 0..R-1` (raw rounds `1..R`) visits every set `i = 0..N-1` in increasing
      order, running `F` then `R` for even `r` (odd raw rounds) and `R` then `F` for odd `r` (even raw rounds) over
      the same four files of set `i`:
      - `F` (`order=F`): `A1 A1 B1 B1 B2 B2 A2 A2`
      - `R` (`order=R`): `B2 B2 A2 A2 A1 A1 B1 B1`
      Only the second run of each pair (`state=self`) counts; every first repeat (`state=other`) follows a different
      file, so nothing follows itself by accident.
    - **One combined B/A comparison per metric (6 decimals).** No per-B-arm ratio against `A1` is printed. From
      counted second runs only, `y(o, i, r) = (ln B1 + ln B2 - ln A1 - ln A2) / 2`:
      - `between-files R [lo, hi]`: median over the `R` rounds on the original scale for each `(order, set, file)`,
        apply `y` to each set's four medians, average equally over `F` and `R` to get `z_i`, and take Student-$t$
        over the `N` sets (`df = N - 1`, never counting files or rounds as sets).
      - `between-rounds R [lo, hi]`: mean `d_r` of `y` over all `N` sets and both orders in each round, then 20%
        trimmed mean with Winsorized variance and Student-$t$ (`k = floor(R/5)`, `df = R - 2k - 1`).
      Both live output and `--read-raw` print six decimal places (`%.6f`) for every point estimate and bound (the
      two centres can differ) for wall time and, with `--core-cycles`, for whole-core cycles.
    - **Unchanged `-g` bounds, plain controls, and 9700X locking.** `#6180`'s `-g` gate keeps the same limits on
      cold `sqlite3.c`: the upper 95% CI of **both** `between-files` and `between-rounds` in **both** wall time and
      whole-core cycles must be **<= 1.10 over an existing object (`--out-state existing`) and <= 1.11 into a new
      object (`--out-state new`)**. Run plain controls with the plain program in all four arms for both output
      states: both intervals in both metrics must hold `1.00` and stay within half a point each way; if either
      control misses `1.00` or is wider than half a point each way, repeat the run with a new unique `--raw` filename
      (never overwrite previous attempts) and retain all attempts. Run every actual 9700X measurement through
      `~/buster-fast-bench/exclusive.sh` (`EXCLUSIVE_OWNER`, `EXCLUSIVE_TITLE`, `EXCLUSIVE_LINK`) per `AGENTS.md`,
      one short hold per output state. The `-g` command below is for a build supporting real debug info (`#7191`
      itself runs plain-only controls today; `#6915` is held separately with no run).
    - **Raw format and strict readback (`--read-raw FILE`).** Every raw line is newline-terminated with no embedded
      NUL bytes:
      - Header (1 line): `both-orders sets=N rounds=R repeat=2 core_cycles=0|1 a1=A1 b1=B1 b2=B2 a2=A2`
      - Initial untimed runs (`4N` lines): `first order=initial set=S arm=A label=L wall_ns=... faults=... rss_kb=...`
      - Warm-up (`16N` lines, `round=0`) and counted rounds (`16NR` lines, `round=1..R`):
        `warmup|sample round=R order=F|R set=S slot=K arm=A label=L prev_set=PS prev_arm=PA prev=PL state=self|other wall_ns=... faults=... rss_kb=...`
      - When `core_cycles=1`, every `first`, `warmup` and `sample` line appends `cycles=... cycles_u=... cycles_k=...`
        with `cycles > 0` and `cycles_u + cycles_k == cycles`.
      - Closing footer (1 line, followed immediately by EOF):
        `both-orders-end sets=N rounds=R warmup=W samples=M`
      `--read-raw FILE` validates every line strictly without spawning processes or pinning CPUs, rejecting
      mislabeled headers or lines (even if `label=`/`prev=` agree with a wrong mapping), missing, duplicated or
      misplaced samples, single-order rounds, non-newline-terminated lines/footers, embedded NUL or hidden bytes,
      short/truncated rows, invalid state/order/values/cycles, and incomplete or missing final rounds (exit 1).

  ```sh
  # -g vs plain on a build supporting real debug info (plain-only today for #7191; #6915 held separately with no run).
  # Use --equalize-stack because -g changes command length (#445). Run separate holds for --out-state existing and new,
  # with unique --raw filenames per state and retry (e.g. g-existing-try1.raw, g-new-try1.raw, *-try2.raw):
  EXCLUSIVE_OWNER=session-id EXCLUSIVE_TITLE="buster #6180 -g existing" EXCLUSIVE_LINK=https://github.com/buster14a/buster/issues/6180 \
    ~/buster-fast-bench/exclusive.sh \
    build/wf_bench --cpu 2 --reps 25 --copies 8 --copy-dir /dev/shm --bytes 9507037 --core-cycles --equalize-stack \
      --out-state existing --raw /dev/shm/g-existing-try1.raw --pair --both-orders -- \
      A1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      B1 build/buster-cc -g -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      B2 build/buster-cc -g -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      A2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}'

  # Plain control (all four arms plain; run separate holds for --out-state existing and --out-state new with unique raw names):
  EXCLUSIVE_OWNER=session-id EXCLUSIVE_TITLE="buster #7191 control existing" EXCLUSIVE_LINK=https://github.com/buster14a/buster/issues/7191 \
    ~/buster-fast-bench/exclusive.sh \
    build/wf_bench --cpu 2 --reps 25 --copies 8 --copy-dir /dev/shm --bytes 9507037 --core-cycles \
      --out-state existing --raw /dev/shm/control-existing-try1.raw --pair --both-orders -- \
      A1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      B1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      B2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
      A2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}'

  # Strict readback and validation — run locally on copied samples (not on benchpress outside exclusive.sh):
  build/wf_bench --pair --both-orders --read-raw /path/to/copied/control-existing-try1.raw --copies 8 --reps 25 --core-cycles --bytes 9507037
  ```

  Ordinary fixed-order `--pair` remains unchanged outside `--both-orders`:

  ```sh
  build/wf_bench --reps 31 --bytes 9507037 --raw pair.raw --pair -- base build/a/buster-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/a.o ::: head build/b/buster-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/b.o
  ```
- **The same bytes in another file time differently (#5789).** On the 9700X, fresh copies of one `buster-cc`
  read `sqlite3.c` up to 1.1% apart in `--pair`'s after-itself medians. Each copy's figure holds from round to round, so
  one file per arm can put a ratio off by as much. `--pair`'s A/A control runs the first arm's file again and does not
  see this. The cause is where the file's page-cache pages sit in physical memory: the measurements are in
  [buster-performance `docs/measurements/wf-bench-copies-5789-2026-12-21`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wf-bench-copies-5789-2026-12-21).
  - No copy and no much-run original holds a large folio or THP (`/proc/kpageflags`). `buster-cc`'s text mapping
    is 1.5 MiB, under the aligned 2 MiB that khugepaged needs to fold file text (`CONFIG_READ_ONLY_THP_FOR_FS`).
  - Dropping a copy's pages (`POSIX_FADV_DONTNEED`) and reading it back moves its counts. Folding each copy's first
    2 MiB into one huge folio (`MADV_COLLAPSE`) gives every copy the same frames modulo 2 MiB, and their counts then
    agree (below).
  - perf's `L1-icache-load-misses` is raw event 0x81 on Zen 5: the kernel uses its family-17h table, and Zen 5 does
    not document 0x81. Its count is a fixed property of the frames: within 0.1% from round to round on one file,
    293 K to 483 K across files, and 281 K to 284 K across collapsed copies. Cycles follow it: the 377 K and 483 K files
    read 0.6% and 0.9% slow in two rounds each. The documented L1I miss event
    (`ic_tag_hit_miss.instruction_cache_miss`) moves about 3% between files, and not with the cycles. Don't read
    0x81 as L1I misses on this machine.
  - Physically contiguous, 16 KiB-aligned frames coalesce in the iTLB. A copy in a huge folio takes 1 K L1 iTLB
    misses on `sqlite3.c` where a copy in 4 KiB pages takes 35 K, and a much-run file with 19 such groups 20 K. The
    collapsed copies averaged 0.25% fewer cycles than fresh ones over two rounds of six, within the rounds' 0.3% noise.
- **Fresh copies (`--copies N`, `--copy-dir DIR`).** Before the first run, `--pair --copies N` (1 to 8, at most 32
  copies in all; any other count exits 2) copies each arm's executable to N new files in `--copy-dir` (default
  `$TMPDIR`, or `/tmp`). A name without a slash is looked up in `PATH`. The copies are made by `read` and `write`,
  never a reflink, and every path has the same length, so argv[0] leaves every process's stack at the same offset
  (#445). The copies are removed at the end.
  - Every copy is a unit of its own, in the order `main` copy 0, `head` copy 0, `main` copy 1, `head` copy 1 and so on.
    Each runs `--repeat` times in a row, so a run "after itself" follows its own file.
  - The summary gives one line a copy, as `--pair` gives one an arm. Then a `copies |` line for each arm gives the
    mean of its copies' medians in each state, its ratio to the first arm's mean, each copy's after-itself median
    over the first arm's mean, and its copies' spread (largest after-itself median over the smallest). **A gate reads
    the arm's after-itself ratio of means and the first arm's spread**, which `control |` repeats. A difference inside
    the first arm's spread is not shown to be the code's; take more copies.
  - A copy gets its arm's whole argument list, however long (musl's corpus passes 1,336 sources); `--self-test` sends
    1,500 through a copy of `sh`.
  - Raw lines append `copy=C prev_copy=C` after `rss_kb`, so `src/buster/tools/ci/bench-run.c`, `wf_opt_bench
    --wf-bench-aa`
    and the records' scripts read them unchanged. A copy has no sibling files: `--wf-opt`, which execs
    `buster-opt` beside the executable, fails from one.
  - `--copies 1` gives every arm one fresh file at no extra cost. An arm that repeats the first arm's command is then
    the files' A/A control. The 9700X workflow's wavefront step runs `--copies 1`, its `/dev/shm` directory the
    `--copy-dir`, in both its pair and its compare modes, so the compare's `main-again` measures another file of main's
    bytes. That exposes the file-placement noise; it does not average it out. Head and main are still one file each,
    so their ratio can be off by as much as `main-again` reads, and the workflow's numbers alone cannot clear a
    borderline 1% gate. Decide one with `--copies 4` to 8 and the base's spread.
  - #5749's head b724cfc against main 6141fb5 on `sqlite3.c`, 31 rounds. One file an arm read head 1.0071 and 1.0050
    of main at p0, and 1.0027 and 1.0030 at p1040, with `main-again` on main's file at 1.0000 to 1.0025. Four fresh
    copies an arm read 1.0054 and 1.0017 at p0 (main's copies spread 0.15% and 0.13%; one head copy read 1.013 of
    main's mean) and 1.0025 and 0.9998 at p1040 (main's copies spread 0.42% and 1.08%). So a sub-1% difference needs
    4 to 8 copies an arm, and the spread says how far to trust the mean.

  ```sh
  build/wf_bench --reps 31 --bytes 9507037 --copies 4 --copy-dir /dev/shm --raw pair.raw --pair -- main build/a/buster-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/a.o ::: head build/b/buster-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/b.o
  ```
- **Code placement** (`src/buster/tools/dev/pad.c`, `BUSTER_WF_HOT_PAD_BYTES` in
  `src/buster/compiler/engine.h`, #5237).
  - Linking `wf_pad.o` (`-DWF_PAD_BYTES=N`) before the driver shifts ordinary `.text` and
    non-page-aligned warm sections, but does not vary the low 12 address bits (`addr & 0xfff`) of
    `.text.wf_hot_be`, `.text.wf_hot_enc` or `.text.wf_hot_fe`: the hot back-end and encoder heads
    are `aligned(4096)` and `.text.wf_hot_fe` follows `.text.wf_hot_enc`, so `WF_PAD_BYTES` moves
    those sections only in whole 4 KiB pages.
  - To perturb hot sections inside their 4 KiB pages, compile the driver with the opt-in
    `-DBUSTER_WF_HOT_PAD_BYTES=N` knob (`0` or unset keeps the default production binary
    bit-for-bit unchanged with page-aligned heads). For positive plain integer `N`, module-level
    inline assembly in the unity translation unit anchors `.text.wf_hot_be`, `.text.wf_hot_enc` and
    `.text.wf_hot_fe` at 4096 bytes and emits `(N & ~63)` bytes of `0xcc` padding before any hot
    function while dropping head alignment from 4096 to 64. When `(N & 63) != 0`, hot functions
    take `(N & 63)` pre-entry NOP bytes (`patchable_function_entry`) so non-64-byte shifts (`16`,
    `32`, `48`, `1040`, `2096`) vary both L1I cache sets (`addr[11:6]`) and 64-byte fetch/op-cache
    window offsets (`addr[5:0]`) without collapsing 64-byte inter-function spacing or executing
    extra instructions. Warm-section head alignment stays unchanged, isolating hot-section placement;
    link `wf_pad.o` (`-DWF_PAD_BYTES=N`) first as well when you also want to shift `.text` and
    non-page-aligned warm sections.

  Within one section the compiler emits functions in the order of its call graph's cycles, so one new call can turn that
  around. `wf_lower_function` is page-aligned and has to come first: it once came last, behind a hole of 3.4 KB. So it and
  the walk have sections of their own, `.text.wf_hot_be_head` and `.text.wf_hot_be_walk`, and `lower.c` lists them all in
  order. After a change of L1I misses with equal instructions, compare `nm -n` of both drivers first.

  The standard sweep has eight pads, `0 528 1056 1584 2112 2640 3168 3696`: steps of 528 bytes visit the four 16-byte
  positions of a 64-byte line twice each and spread over the page. Give both pads the same value, so that the hot
  sections and the ordinary `.text` move together.

  In `buster-opt`, B1's code (`.text.wf_opt_b1`, `.text.wf_opt_ssa`) comes after the hot sections. So `wf_pad.o`
  alone never moves it within its page, and two pads can leave it at one place in its cache line, as 0 and 528 do at
  `c1bdd07`. `--check-placements` compares its two walks and `wf_opt_ssa_finalize` too.

  In `buster-cxx` two hot functions are marked cold, since C seldom runs them. They stand in `.text.unlikely`, in
  front of everything that `wf_pad.o` moves. So `--sweep` pads that section there, and all behind it moves along.

  `--sweep build` makes all these drivers. By hand, with `head` a tree at the change and `base` one at its merge base:

  ```sh
  mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
  pads="0 528 1056 1584 2112 2640 3168 3696"
  for arm in base head; do
    read -r -a compile < <(sed -n 's/^buster-cc compile //p' $arm/src/buster/app/drivers.flags)
    read -r -a link < <(sed -n 's/^buster-cc link //p' $arm/src/buster/app/drivers.flags)
    for n in $pads; do
      clang "${zen5[@]}" "${compile[@]}" -DBUSTER_WF_HOT_PAD_BYTES=$n -I$arm/src -c $arm/src/buster/app/cc.c -o build/$arm-p$n.o
      clang -DWF_PAD_BYTES=$n -c $arm/src/buster/tools/dev/pad.c -o build/$arm-pad$n.o
      clang build/$arm-pad$n.o build/$arm-p$n.o -o build/$arm-cc-p$n "${link[@]}"
    done
  done
  build/wf_bench --check-placements $(printf 'build/base-cc-p%s ' $pads) ::: $(printf 'build/head-cc-p%s ' $pads)
  ```

  A sweep that sets `BUSTER_WF_HOT_PAD_BYTES` alone, as this guide's did before #5942, now fails the check with
  collisions for `wf_handle_directive` and `wf_warp_inactive_if`: only `wf_pad.o` moves those. Link it at the same pad.

  Run the check before timing. A collision means two pads are one placement. A mismatch means the change moved that
  function, so at that pad head and base also differ in layout: the ratio there can't be read as the code's alone, and
  only the ratios over the whole sweep say anything. `wf_bench --pair` takes 8 arms, so time one pad an invocation (base
  and head, with `--copies`). Pad `0` is the shipping layout. Report the ratio at each pad rather than a single mean,
  and require the sign to hold at every pad; a difference smaller than an arm's own placement spread is decided on
  `--perf-stages` cycles and instructions, with an untouched stage as the control.

## Code layout (`wf_layout`)

Two files that a tool writes lay out `buster-cc`'s image, in every build that uses `src/buster/app/drivers.flags`.

`src/buster/app/cc.layout` says how often each block of the hot functions runs. clang reads it just before it places a
function's blocks, when inlining, instruction selection and register allocation are done, so the instructions are those of a
build without it: only the order of the blocks and the branches between them differ. It is a text sample profile of LLVM's: a
function, a line counted from the function's first, a discriminator, which tells blocks on one line apart, and a count. It
has the functions with 99% of the counts.

`src/buster/app/cc.order` names the functions and constants in the order that lld gives them: first what most small processes
use, then what only larger inputs use, hottest first. A process maps its image in parts of 64 KiB, a page fault each, and a
file of c-testsuite needs about 130 functions, which used to lie in all twenty parts of the code. `BUSTER_WF_ORDERED` leaves
every function in a section of its own for that; the drivers that aren't ordered keep the sections that
`src/buster/compiler/engine.h` names. `src/buster/app/cc.ld` and the other link options save the faults of the data segments.
What `-z relro` protects lies on pages of its own among the data, and `wf_cc_protect` makes them read-only once glibc has started.

```sh
clang -O2 -Wall -Wextra -Werror src/buster/tools/dev/layout.c -o build/wf_layout
build/fetch-pinned wavefront build/wavefront-inputs   # once; src/buster/tools/ci/fetch-pinned.c
build/wf_layout                                       # writes both files, in half a minute
```

- It needs the pinned toolchain on `PATH` (or `--clang DIR`) and a CPU that runs `buster-cc`; no Pin, no counters of the
  CPU. It counts with code of its own in front of each block, and reads the counts out of the process as it exits.
- It trains on c-testsuite, musl, Lua and SQLite's two files. The RAD Debugger's programs are left out, to show what the
  layout is worth on other code. Two runs on one tree and one directory of inputs write the same files.
- **Old files lose their worth, and do no harm.** Lines that have moved within their function find no count or a neighbour's,
  and a name that is gone is skipped. In a cloud container the counts alone gave 1.6% when new, 1.2% after 5 hours of `main`'s
  merges, 0.6% after 14 hours to three days and 0.3% after five days. Names last longer. Make the files again when the
  engine's hot code has changed much, and before a release. After a conflict take either side's and run the tool.
- A comparison of two trees with one file can charge the head up to 0.4% for lines that it moved. If a result hangs on that,
  make each side's own files, or build both with `-g0 -Wno-backend-plugin` behind the flags, which leaves the counts out.
- Without `-disable-ra-fsprofile-loader`, register allocation reads the counts too. A new file is then worth a little more,
  and one of three days adds 1% to the instructions.
- The shipped file has the names of its functions, for `perf` and `gdb`, but no line numbers. Leave `-Wl,--strip-debug` out of the
  link for those: the code and its places are the same.
- `tools/dev/pad.c`'s padding is the first name of the order, so it moves all of the code, and `BUSTER_WF_HOT_PAD_BYTES` adds
  only its part of a cache line.

## Data movement by stage and buffer (`wf_memtrace`, #5687)

`wf_memtrace` answers how many bytes one `buster-cc` compile loads and stores for each byte of source, which stage
moves them and which buffer they move through. It counts instructions and bytes, not time, so it needs neither the
9700X nor its lock; a cloud container gives the same numbers.

```sh
clang -O2 -Wall -Wextra -Werror src/buster/tools/dev/memtrace.c -o build/wf_memtrace
build/wf_memtrace --pin /path/to/pinkit --lean build/buster-cc --out /dev/shm/trace/sqlite3 -- \
    -c -w -I"$corpus/sqlite" "$corpus/sqlite/sqlite3.c" -o /dev/shm/trace/sqlite3.o > sqlite3.report.tsv
build/wf_memtrace --report /dev/shm/trace/sqlite3 --top 60 --all-rows
build/wf_memtrace --self-test
```

Everything after `--` is the compile's own command line. The first command traces it and prints the report; `--report`
prints the report of an existing trace again (other `--top`, `--all-rows`, `--src-bytes N`). `--work DIR` (default
`build/wf_memtrace_work`) takes the builds, `--clang`, `--gdb` and `--host-flags` (default the Zen 5 version's) select the
toolchain. An unknown option fails. `--self-test` runs the report on a made-up trace and checks its figures and its
refusals; it needs no Pin, and CI's `Clang Static Analyzer` job runs it and compiles the stage-marked driver
(`-fsyntax-only`), so an engine rename the tracer depends on fails there.

**What it needs.** An Intel Pin kit outside the repository (`--pin` or `PIN_ROOT`: the directory that holds `pin` and
`source/tools/Config`), `g++` and `make` for the kit's makefiles, and `gdb` and `nm` for the engine's layout. The
record below used Pin 3.32 from Intel SDE 9.58.0 (`sde-external-9.58.0-2025-06-16-lin.tar.xz`, its `pinkit/`). The kit
is Intel's, under its own license, and is never committed here; `src/buster/tools/dev/memtrace_pin.cpp` is C++ because
Pin's instrumentation API is.

**How it works.**

- *Stage marks.* `src/buster/tools/dev/memtrace_cc.c` is `src/buster/app/cc.c` compiled with the engine's trace hooks
  (`BUSTER_WF_ENABLE_TRACE 1`, which `app/cc.c` otherwise defines as 0) and a `WfPerfStages` without counters, so every
  stage switch calls `wf_perf_switch_cold` with the new stage and the Pin tool reads it there. Its objects are the lean
  driver's: `--lean PATH` runs a lean `buster-cc` on the same arguments and fails unless `-o`'s object is
  byte-identical. The marked driver retires about 0.1% more instructions than the lean one and makes one 24-byte
  `read()` of `/dev/zero` a switch, which the report leaves out. The tool reads the new stage from the first argument
  register (clang drops the constant engine argument) and checks every mark against the stage the engine then stored;
  a trace with a misread mark, or with none, fails. `src/buster/tools/dev/memtrace_cc.c` stops compiling when
  `WfStageId` changes; update `wfm_stage_names` with it.
- *The trace.* The Pin tool records every user-mode load and store by 64-byte line and stage (operations, bytes, and
  a mask of the bytes touched), the first touch of each page, every system call, calls, returns, pushes and pops, and
  per-routine totals by address class. Masked and scattered vector operands count their live elements only.
- *Names.* A line belongs to the most specific of: a field of the static `WfEngine` or of a `WfTile` (`gdb`'s
  `ptype /o` of the marked driver), a static symbol of a page or more, the buffer behind an engine pointer (the tool
  reads every data pointer of the engine and the tiles at exit; a buffer runs to the next pointer or its mapping's
  end), a mapping.
- *Caches.* `l1_fills`, `l2_fills` and `l3_fills` come from a modelled Zen 5 hierarchy (L1D 48 KiB 12 ways, L2 1 MiB
  16 ways, L3 32 MiB 16 ways; LRU, no prefetcher, each level seeing the misses of the one above). They place the
  misses; they are not hardware counts. On `sqlite3.c` the model's 1.01 M L1D fills stood against 1.12 M counted on the
  9700X (0.42 M demand, 0.67 M prefetch).

**The report** (tab-separated, on standard output): by stage; by buffer (`--top N` rows by bytes moved); stage by
buffer (entries of at least 0.5% of all bytes moved, or every entry with `--all-rows`); what the kernel moved (pages
given zeroed, `read()` and `write()` copies); first-touch pages by buffer; instructions and stack instructions (calls,
returns, pushes, pops) by stage. `load_B/src` and `store_B/src` divide by the source bytes the system calls show
(`read()` returns and source files mapped privately); `uniq_*` are distinct bytes, `rd_reuse` and `wr_reuse` bytes moved
per distinct byte, and `wr_line_amp` is 64 bytes a dirtied line over the distinct bytes written. `START` is everything
before the first mark. The raw files stay beside the report as `PREFIX.*`: `.lines` (binary, `WfMemtraceLine` in
`src/buster/tools/dev/memtrace.h`), `.pages`, `.stages` (size histograms and line splits), `.rtns` and `.rtnkinds` (by
routine), `.kinds`, `.sys`, `.maps`, `.smaps`, `.slots`, and the layout it was read with (`.engine_layout`,
`.tile_layout`, `.nm`).

**A partial trace is refused.** The Pin tool checks every open, write and close, and writes `PREFIX.manifest` (each
file with its size in bytes, then `end COUNT`) last and only when all succeeded; the harness adds the layout files it
wrote. Every report, `--report` included, first checks each listed file's size and that the manifest lists all it
reads, so a trace cut short by a full disk or copied in part fails instead of understating the traffic.

**Limits.** One process, user mode only; the kernel's work appears as page counts and copy sizes. The ELF stage depends
on the output file: an existing object of 64 KiB or more is reused in place (see
[single-threaded throughput](wavefront-throughput.md#single-threaded-throughput)), so trace with the object present or absent as the compile
you describe has it. A trace of `sqlite3.c` takes about 30 s and 2 GB.

**Check.** On the pinned corpus's `sqlite3.c` with musl's headers, at `611c17495`, the tool reads 96.08 M instructions,
18.28 M loads (186.3 MB, 19.38 bytes a source byte) and 10.11 M stores (95.9 MB, 9.98), the object's SHA-256 starting
`a0e85be1`. [The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5687-data-movement-2026-12-21)
has ten units' traces, the 9700X's counters beside them, each stage's lower bounds and the designs they point to.
