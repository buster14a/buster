# Hosted compiler search (`search`, #5715 G1)

Version-0 continuous correctness search running the existing Wavefront tools (`wf_gen`, `wf_calls`, `wf_tokfuzz`,
`wf_opt_diff csmith` and optimizing `wf_fuzz`) on GitHub hosted runners (`ubuntu-26.04`) with reproducible fresh seeds
and per-mode command lines.

## Files

- `src/buster/tools/ci/search.c`: host tier detector, slot planner, 90%/10% budgeted slot runner, deduplicating GitHub
  issue reporter and operational cohort evaluator.
- `src/tests/compiler/search.h`: shared tab-separated mode command parser (`wf_search_open`), non-zero 24-bit seed
  validator (`wf_search_seed`) and per-observation TSV writer (`wf_search_event`, `wf_search_total`).
- `src/samples/compiler/search/modes.tsv`: per-mode driver `argv` table (`PROFILE<TAB>LEVEL<TAB>WORD...`), so joining
  `buster-cc` and `buster-opt` into `buster cc` (#7187) updates only this file.
- `src/samples/compiler/search/known.tsv`: cause-and-message glob table (`TOOL<TAB>KIND<TAB>CAUSE_GLOB<TAB>MSG_GLOB<TAB>DISPOSITION<TAB>REF<TAB>NOTE`)
  without case numbers. Each observation in a case is classified independently so a known refusal or fallback never
  hides a wrong result in the same case.
- `.github/workflows/search.yml`: hourly schedule (GitHub `:11` cron plus fallback Cloudflare Worker at `:25` UTC; 2
  guaranteed 4-CPU, 30-minute slots plus up to 6 spare slots while the `main` merge queue is empty), race-safe `guard`
  job before fan-out, persistent `wf_fuzz` corpus cache, and a serialized `report` job (`issues: write` confined to
  that job alone).
- `src/buster/tools/ci/search-scheduler/`: zero-dependency free-tier Cloudflare Worker (`worker.mjs`, `wrangler.toml`),
  shared scheduling/guard policy (`policy.mjs`) and GitHub Actions guard CLI (`guard.mjs`).

## Hourly search scheduler (#5715, G1)

GitHub Actions' `cron: '11 * * * *'` stays in `.github/workflows/search.yml` but can skip or delay hours. The
free-tier Cloudflare Worker in `src/buster/tools/ci/search-scheduler/` runs at `25 * * * *` (UTC) and dispatches
`search.yml` on `main` with workflow defaults (`{"ref":"main"}`) only when no full search on `main` is queued,
waiting, requested, pending, `in_progress`, or already `completed`/`success` with confirmed `plan` and `report`
execution for that UTC hour. It ignores PR fixtures, dry runs, manual replays (explicit `seed` or non-default
`budget`/`guaranteed`/`spare`), guard-skipped runs, failed runs, and unrecognized `workflow_dispatch` titles. It
fails closed on any API error, malformed/truncated payload, or pagination overflow, and never blindly retries
`POST .../dispatches`. It exposes no HTTP trigger endpoint (`workers_dev = false`, `fetch` returns `404`).

Both the Worker and the workflow's `guard` job import the same `policy.mjs`. In `search.yml`:

- `run-name` tags PR fixtures, dry runs, manual replays, scheduled runs, bot hourly dispatches, and human default runs.
- Workflow-level `concurrency` serializes only automated hourly runs on `main` (`schedule` and `[bot]` default
  `workflow_dispatch`) under `hosted-search-hourly-main` (`cancel-in-progress: false`). PR fixtures keep
  per-PR cancel-in-progress groups; dry runs, manual replays, human default runs, and non-`main` dispatches keep
  isolated groups so they are never blocked, skipped, or evicted.
- The `guard` job runs on every non-PR invocation on `main` before `test`, `plan`, `prepare`, and `search` fan-out
  (`permissions: contents: read, actions: read`). For non-automated dispatches (dry runs, manual replays, and human
  default runs) it bypasses checkout and API calls and exits `success` with `proceed=true` (`reason=manual_bypass`),
  avoiding a skipped ancestor that would suppress `plan`, `prepare`, `search`, and `report`. For automated hourly runs
  it excludes itself, ignores queued waiters behind its concurrency lock, checks its own `created_at` UTC hour
  (handling cross-hour waits), skips duplicates when another full search is `in_progress` or already covered that hour,
  and fails closed on API error or incomplete/short run listings.

### Setup (not deployed by agents)

1. Create a GitHub App owned by `buster14a` (no webhook needed):
   - Repository permissions: **Actions: Read and write** (Metadata: Read is added automatically). Grant no other
     permissions.
   - Install the app with **Only select repositories** set to `buster14a/buster`.
   - Record the numeric App ID, Installation ID, and download the PEM private key (PKCS#1 from GitHub and PKCS#8 are
     both accepted by `worker.mjs`).
   - On every run the Worker also explicitly downscopes the minted installation token to
     `{"repositories":["buster"],"permissions":{"actions":"write"}}`.
2. From `src/buster/tools/ci/search-scheduler/` on a machine logged into the target Cloudflare free-tier account:

   ```sh
   wrangler secret put GITHUB_APP_ID
   wrangler secret put GITHUB_APP_INSTALLATION_ID
   wrangler secret put GITHUB_APP_PRIVATE_KEY
   wrangler deploy
   ```

   Do not commit secrets or put them in `wrangler.toml`. Keep `workers_dev = false` and `crons = ["25 * * * *"]`.
3. Verify after the owner deploys:
   - Cloudflare Workers dashboard shows one Cron Trigger `25 * * * *` (UTC) and no public `workers.dev` route.
   - After an hour where GitHub's `:11` cron already ran or is running, the Worker logs `action: "skip"` and
     `dispatched: false`.
   - After an hour where GitHub's `:11` cron missed, the Worker logs `action: "dispatch"` and `dispatched: true`,
     and the run appears as `Hosted compiler search (hourly dispatch)` on `main` with defaults.
   - A manual `workflow_dispatch` with explicit `seed` or `dry_run: true` runs immediately in its own group and is not
     suppressed or skipped.

### Rollback

The GitHub `:11` cron stays active throughout, so rolling back the Worker restores prior behavior immediately:

1. Disable the cron trigger by deploying with `crons = []` (or remove the Worker entirely with
   `wrangler delete buster-search-scheduler` from `src/buster/tools/ci/search-scheduler/`).
2. Suspend or uninstall the GitHub App installation on `buster14a/buster` (and revoke its private key if retiring it).
3. If needed, revert the `guard` job and `run-name`/`concurrency` changes in `.github/workflows/search.yml`.

### Tests

```sh
node --test src/tests/tools/ci/search-scheduler.test.mjs
```

## Commands

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror src/buster/tools/ci/search.c -lm -o build/search
build/search --self-test
build/search host
build/search plan --revision HEAD --run-id 1 --attempt 1 --queue-count 0 --out-tsv /tmp/plan.tsv
build/search run --slot 0 --attempt 1 --seed 571501 --budget 1800 --out-dir /tmp/slot0 --corpus /tmp/corpus
build/search report --plan /tmp/plan.tsv --in-root /tmp/slots --out-dir /tmp/report --dry-run
build/search cohort --defects defects.tsv
```

`version_hash` hashes the search policy, `known.tsv` and the frozen generator/search sources without `modes.tsv` so
`#7187` mode-table updates do not fork the version cohort; `modes_hash` tracks `modes.tsv` separately. `search report`
matches slot artifacts strictly against `--plan` rows (`slot`, `seed`, `budget`, `revision`, `version_hash`,
`modes_hash`, and `attempt >= plan.attempt`), reusing earlier matching slots on partial reruns while rejecting stale
slots from changed-plan full reruns, and records `complete`, `partial` or `incomplete` run status alongside
`report.tsv` and `summary.md`. Issue creation never blindly retries `POST /repos/.../issues`: on a lost response or
`5xx`, `search report` refreshes open issues and reconciles by the embedded key marker, recording `unresolved` if
unconfirmed.

## Tool mode flags

Every standalone search tool accepts `--modes FILE --profile HOST/TARGET/RELOCATION` and `--events FILE` without
altering its existing fixed-seed gate behavior. `wf_search_event` and `wf_search_total` flush completed rows so a
timed-out child preserves completed observations while `search` ignores any unterminated torn tail:

- `wf_gen`: adds `--modes`, `--profile`, `--level O0..O3`, `--seed N` (non-zero 24-bit), `--events FILE`, and
  `replay TOKEN --shrink`. Reference compiler crashes are isolated per case (`kind=reference`). Batch-only `beside`
  failures preserve the batch seed, mode and case range for standalone replay.
- `wf_calls`: adds `--modes`, `--profile`, `--seed N`, `--events FILE`, and `replay TOKEN --shrink`. Emits each
  refusal, crash, fallback, reference failure and wrong pairing as its own observation row.
- `wf_tokfuzz`: adds `--modes`, `--profile`, `--clang BIN`, `--gcc BIN`, `--events FILE` and `--unit-file FILE` (for
  standalone `replay` from the recorded revision without ephemeral work files). Driver `split` rows are confirmed
  in-process on the full untruncated mutant with the unit's flags and `-iquote` directory against `clang` and `gcc`
  (`-fsyntax-only`), separating reference crashes (`reference`) and setup errors (`setup-error`) from true splits.
- `wf_opt_diff`: adds `--modes`, `--profile`, `--events FILE` for `csmith`, `yarpgen` and `units`.
- `wf_fuzz`: opt-in `-DBUSTER_WF_FUZZ_OPT=1` (built with `-fno-sanitize-recover=all`) runs both direct `-O0` and
  optimizing `-O2 --opt-verify` engines in process with `BUSTER_WF_FUZZ_OPT_PROBE=1` verifying optimized emission and
  byte-identical warm resets.

## Shared scalar arguments and results (#5715, first part of G2)

The opt-in `abi-v1` cases use the same numbers in all three tools. Case 19, for example, passes a
`signed char` read through a pointer. [The tables](../../src/tests/compiler/gen_model.h) give each type
its spelling, width, signedness, default promotion, ABI comparison and positions in the frozen tables.
The form selects the operand. The place selects which side of a call supplies it.

| Cases | Operand | Place |
| --- | --- | --- |
| 1–14 | Object | Argument |
| 15–28 | Pointer read | Argument |
| 29–42 | Object | Return value |
| 43–56 | Pointer read | Return value |

Within each group the order is `int`, `long`, `unsigned`, `unsigned long`, signed and unsigned `char`,
signed and unsigned `short`, `_Bool`, `float`, `double`, signed and unsigned `__int128`, `long double`.
The cycle repeats every 56 cases. The case number and optional seed vary the value in `wf_gen` and
how the call is made and read in `wf_calls`. Neither run uses a numbered `--known` list.

Build the [standalone tools](wavefront-checks.md#generated-expressions-and-initializers-wf_gen-5638)
and the drivers for the selected profile as in the hosted search job. On the vector host, run one cycle
and replay case 19 with its tokens from seed 5715.

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode abi-v1 --cases 1..56 --seed 5715 --modes "$modes" --profile vector/base/plain --level O0
build/wf_gen run --mode abi-v1 --cases 1..56 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode abi-v1 --cases 1..56 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay abi-v1:41 --modes "$modes" --profile vector/base/plain --level O0
build/wf_calls replay base:01000061021 --modes "$modes" --profile vector/base/plain
```

`wf_gen` puts type, form and place first on its new `abi-v1:` tape and uses the wide value generator,
predictor, judge and shrinker. Both references must agree with the prediction for every case.
`wf_calls` starts an ordinary signature tape with one argument or one result. The base configuration
checks all 16 caller–callee pairings per signature, 896 in one cycle. Its `base:` tokens replay
on G1 too.

`wf_sema --unit abi-v1 N` isolates the same source and destination type in the existing `convert` cell.
The other side is still built by clang from `convert.c`. Compare the four answers for each case.

```sh
(
    set -e
    clang -std=c17 -O2 -Wall -Wextra -Werror src/tests/compiler/sema.c -o build/wf_sema
    sema=src/samples/compiler/sema
    clang -std=gnu17 -w -c "$sema/convert.c" -o build/convert.o
    for n in $(seq 1 56); do
        build/wf_sema --unit abi-v1 "$n" > build/abi.c
        for driver in clang gcc build/vector/buster-cc build/vector/buster-opt; do
            level=-O0
            if test "$driver" = build/vector/buster-opt; then level=-O2; fi
            "$driver" "$level" -std=gnu17 -w -I"$sema" -c build/abi.c -o build/abi.o
            clang -no-pie build/abi.o build/convert.o -latomic -o build/abi
            build/abi > "build/abi.${driver##*/}"
            cmp build/abi.clang "build/abi.${driver##*/}"
        done
    done
)
```

The original modes keep their choice order. The generator self-tests fingerprint the tokens and
generated lines of all 12,000 programs and 2,700 signatures from G1 (`886c9a140`), including the
calls' observers. The semantic matrices retain their digest and frozen answers. The shared header
participates in `version_hash`. The hourly search and queue still select the original modes. This
slice checks which programs are drawn and the values they produce. A comparison of defect detection needs a later
[cohort](../coverage-model.md#comparing-two-versions).

## Statements and scopes (#5715, G2)

In `scope-v1` the value crossing the call records which object each read of `x` found. For example,
case 15 visits a block twice in a `for` loop. At scale 1, the automatic `x` starts at 2 each time
and becomes 7. The static local `n` starts at zero once and takes the values 2 and 4. After the loop,
`x` again names the outer 1. Appending each read in order gives **72741**. Restarting `n` on each visit
would give **72721**.

The [shared tables](../../src/tests/compiler/gen_model.h) draw 320 cases per cycle. The first
four cases use a plain block. The same four bodies follow in an `if`, a `switch`, a `for` with
its own `x`, then a `do` loop. Both loops enter the body twice.

| First case | What the body tests | One entry | Two entries |
| --- | --- | ---: | ---: |
| 1 | Two nested declarations of `x` and the binding restored at each exit | 321 | 32321 |
| 2 | Writing through a saved pointer while a different `x` is visible | 455 | 45455 |
| 3 | Automatic initialization and static storage duration | 721 | 72741 |
| 4 | Reusing a local name in sibling blocks | 891 | 89891 |

Each group of 20 changes the object type, in order `int`, `signed char`, `unsigned short`, `long`.
Cases 81–160 repeat the first 80 with the final read through the saved pointer. The first 160
pass the trace as an argument. Cases 161–320 return it from the callee. Case 321 starts over
and case 0 selects the last row of the previous cycle.

The first five tape choices select body, statement, type, final read and call position. The next
choice scales the values by 1 through 13, independently in the two tape generators. Even the
largest value of `x`, 117, fits in `signed char`. The table predicts the trace multiplied by the same
factor. Only the static counter's address outlives its declaring block. The program uses it to
reset the counter after recording the trace, so `wf_calls` can repeat the call four times.

Use the [build instructions above](#shared-scalar-arguments-and-results-5715-first-part-of-g2).
The following commands run a cycle and replay case 15 at seed 5715. Both tokens happen to
select a factor of 12. The isolated `wf_sema` program uses a factor of 1 and checks the restored
type with `_Generic`.

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode scope-v1 --cases 1..320 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode scope-v1 --cases 1..320 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay scope-v1:23000b --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls replay base:scope-v1:23000b22 --modes "$modes" --profile vector/base/plain
build/wf_sema --unit scope-v1 15 > build/scope.c
clang -std=c17 build/scope.c -o build/scope && build/scope
```

`wf_gen` requires both references to agree with the prediction. For each caller–callee pairing,
`wf_calls` checks the received `unsigned long` against the prediction in a separate translation
unit. Its tokens carry `scope-v1:` after the configuration, including
when shrinking removes all the choices. Earlier tokens keep their grammar. The three self-tests
also fingerprint the `abi-v1` programs from `3725e507f`. The new units stay outside the frozen
semantic matrices, numbered known lists and scheduled modes.

To see a planted error, run either command below. Each must exit 1 with `wrong`. Only the
stand-in compiler changes a read or update. The references run the original program.

```sh
build/wf_gen replay scope-v1:000009 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg outer --wf-arg clang
build/wf_gen replay scope-v1:23000b --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg restart --wf-arg clang
```

The first shrinks to `scope-v1:` and reads the outer 1 in place of the inner 3, giving 121
instead of 321. The second shrinks to `scope-v1:23` and produces 72721. `wf_calls self-test`
plants these mistakes on the argument and result sides separately and checks which pairings fail.

## Preprocessing (#5715, G2)

In `pp-v1` the value crossing the call records the result of C17 macro rescanning, token pasting or
stringification. For example, case 17 wraps stringification with phase-2 line splices:
`PP_STR(  le\<newline>ft/**/ri\<newline>ght  )`, `"|"`, and `PP_STR( a   /* c */   b )`.
Phase 2 deletes the line splices, phase 3 turns `/**/` into a single space, phase 4 stringifies the
two arguments separately (`"left right"` and `"a b"`), and phase 6 joins the adjacent literals into
`"left right|a b"`. Starting from 1, folding all `sizeof(PP_LIT) - 1` bytes and then `bias = 3 * step`
with base 131 modulo `1000000007` gives **225622170** at scale 1 (and **225622173** at scale 2).
Dropping the comment separator yields `"leftright|a b"` and **103493721** at scale 1.

The [shared tables](../../src/tests/compiler/gen_model.h) draw 576 cases per cycle, crossing nine
preprocessing rules with four directive wrappers, four scalar types, two operand forms and two call
positions.

| First case | Rule | What it tests (C17) | Scale-1 value |
| --- | --- | --- | ---: |
| 1 | Rescan | Argument prescan vs self-referential hideset (`PP_H(PP_H(v))`, 6.10.3.1, 6.10.3.4) | 9 |
| 2 | Rescan | Deferred invocation formed on rescan (`PP_EXPAND(PP_DEFER(PP_COMB)(...))`, 6.10.3.4) | 11 |
| 3 | Rescan | Mutual object-like hideset propagation in both directions (`pp_a`, `pp_b`, 6.10.3.4) | 710 |
| 4 | Paste | Direct `##` suppresses prescan vs indirect `PP_XCAT` prescans first (6.10.3.1, 6.10.3.3) | 307 |
| 5 | Paste | Pasting (`##` and `a##b##c`) into a macro name rescanned with following `(` (6.10.3.3, 6.10.3.4) | 508 |
| 6 | Paste | Empty-argument placemarker paste, operator paste (`+=`) and pp-number paste (`12`, 6.10.3.3) | 10412 |
| 7 | Stringify | Direct `#` suppresses prescan vs indirect `PP_XSTR`, plus empty `#` (`"PP_TOK\|alpha\|"`, 6.10.3.2) | 669363769 |
| 8 | Stringify | Comment-to-single-space and whitespace collapsing (`"left right\|a b"`, 5.1.1.2, 6.10.3.2) | 225622170 |
| 9 | Stringify | Quote and backslash escaping in string and char literals (`"a\\b" '"' '\\' +`, 6.10.3.2) | 274128810 |

Cases 1–9 define the active macros directly. Cases 10–18 splice `#define` directives and case-17
stringification tokens across `\` + newline. Cases 19–27 first define wrong macros, expand them inside
an unevaluated `sizeof` expression (or a dead `if (0)` block for the operator-paste rule), `#undef` them and redefine
the active ones. Cases 28–36 wrap the definitions in `#if 0` / `#elif PP_ON` / `#else` / `#endif` with
poison definitions in the inactive arms. Every group of 36 changes `T` across `int`, `signed char`,
`unsigned short` and `long`. Cases 145–288 repeat 1–144 reading values through pointers. Cases 1–288
pass `trace` as an argument; cases 289–576 return it from the callee. Every case `#undef`s its macros
so batched units never leak definitions across cases.

The first five tape choices select rule, wrapper, type, form and call position. The sixth choice scales
`step` from 1 through 9 (largest `T` value `11 * 9 = 99`, fitting in `signed char`), independently in
`wf_gen` and `wf_calls`. Use the [build instructions above](#shared-scalar-arguments-and-results-5715-first-part-of-g2).
The commands below run a full cycle and replay case 17 at seed 5715 (`wf_gen` draws scale 2, `wf_calls`
draws scale 1, and `wf_sema` checks `T` with `_Generic` at scale 1).

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode pp-v1 --cases 1..576 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode pp-v1 --cases 1..576 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay pp-v1:710001 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls replay base:pp-v1:7100003 --modes "$modes" --profile vector/base/plain
build/wf_sema --unit pp-v1 17 > build/pp.c
clang -std=c17 build/pp.c -o build/pp && build/pp
```

`wf_gen` tracks each case's physical line range in batched units so multi-line preprocessing cases map
reference diagnostics back to the exact case. `wf_calls` tokens carry `pp-v1:` after the configuration,
including when shrinking removes every choice. The three self-tests fingerprint G1 (`886c9a140`),
`abi-v1` (`3725e507f`) and `scope-v1` (`dc328c55f`). The new cases stay outside the frozen semantic
matrices, numbered known lists and scheduled modes.

To see planted expansion errors caught, shrunk and replayed, run the commands below. Each exits 1 with
`wrong` on the stand-in compiler while the references run the original program.

```sh
build/wf_gen replay pp-v1:032117 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg pp-rescan --wf-arg clang
build/wf_gen replay pp-v1:321015 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg pp-paste --wf-arg clang
build/wf_gen replay pp-v1:712116 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg pp-space --wf-arg clang
```

`pp-rescan` suppresses inner argument prescan and shrinks to `pp-v1:` (5 instead of 9). `pp-paste`
prescans the operand of `##` and shrinks to `pp-v1:3` (707 instead of 307). `pp-space` drops the
comment separator `/**/` and shrinks to `pp-v1:7` (103493721 instead of 225622170). `wf_calls self-test`
plants all three on the argument or result side and verifies that only the affected side's pairings fail
and shrink (`base:pp-v1:`, `base:pp-v1:3`, `base:pp-v1:70001`).

## Batches and state isolation (#5715, G2)

In `batch-v1` each unit is compiled in the same compiler mode both alone (`-c .../cur/target.c`) and
in a warm two-input batch (`-c .../pre/pre.c .../cur/target.c`). Different predecessor CLI flags
apply to a **separate** stale-output setup invocation (`pre.c` compiled with `pre_flags` to
`-o target.o` before the batch), while both inputs in the warm two-input batch share one flag set
(`target_flags`). Every case verifies that the stale-output setup actually wrote `batch/target.o`
(and `batch/target.d` under `-MD`), that the two-input batch produced fresh, nonempty `batch/pre.o`
(and `batch/pre.d` under `-MD`), and that `alone/target.o` and `batch/target.o` are byte-for-byte
identical (along with `alone/target.d` and `batch/target.d` under `-MD`), in addition to matching
the predicted runtime trace. For example, case 17 runs `flag-pack` under the `inc-dirs` flag set
(`-std=c17 -ffreestanding -I .../inc -iquote .../qdir -isystem .../sdir -idirafter .../adir -include .../inc/batch_force.h -DBATCH_CLI=3`)
after the separate stale-output run compiles `pre.c` with `-std=gnu17 -fhosted -I .../pre_inc -I .../inc -DBATCH_CLI=83`
and the warm batch compiles `pre.c` (leaving `#pragma pack(1)` active at EOF around `batch_pack_hdr.h`)
ahead of `cur/target.c`. The target observes `sizeof(struct BatchPackCheck) == 12`,
`offsetof(b) == 4`, `sizeof(struct BatchHdrAligned) == 6` and `batch_cli_sig() == 15313`, producing
**53315313** at scale 1 and **54015313** at scale 2. A leaked `#pragma pack(1)` shrinks `sizeof` to 7
and `offset` to 1, giving **18315313** at scale 1 (**19015313** at scale 2) and differing object bytes.

The [shared tables](../../src/tests/compiler/gen_model.h) draw 384 cases per cycle, crossing six
predecessor-contamination scenarios with four CLI flag profiles, four scalar types, two operand forms
and two call positions.

| First case | Scenario | What the predecessor leaves behind | Scale-1 value (`flags 0`) |
| --- | --- | --- | ---: |
| 1 | `macro-leak` | Object-like, function-like, `__LINE__` and type-name macros at EOF | 304412 |
| 2 | `macro-hdr` | Shared guarded header `batch_cond.h` recorded under different `#if` / `__has_include` macros | 2804412 |
| 3 | `hdr-shadow` | Directory-local `batch_local.h` shadow, `#pragma once`, predecessor-only header and poisoned guard macro | 7904412 |
| 4 | `hdr-chain` | Nested `<batch_chain.h>` chain under different `BATCH_CHAIN_ALT` and repeated unguarded `batch_step.h` | 2804412 |
| 5 | `flag-pack` | Unbalanced `#pragma pack(1)` left active at EOF around `batch_pack_hdr.h` push/pop | 53304412 |
| 6 | `flag-state` | Diagnostic pragmas, `STDC FP_CONTRACT OFF`, dense/expr `.data`, `.bss`, `.rodata` and `used`/`inline` state | 15404412 |

Cases 1–6 use `plain` (`-std=gnu17 -I .../inc`, after predecessor `-std=c17 -ffreestanding -I .../pre_inc -I .../inc -DBATCH_CLI=91 -DBATCH_DROP=88`).
Cases 7–12 use `c17-def` (`-std=c17 -I .../inc -DBATCH_CLI=5 -DBATCH_DROP=99 -UBATCH_DROP`, after `-std=c99 ... -DBATCH_CLI=87 -DBATCH_DROP=77`).
Cases 13–18 use `inc-dirs` (`-std=c17 -ffreestanding -I .../inc -iquote .../qdir -isystem .../sdir -idirafter .../adir -include .../inc/batch_force.h -DBATCH_CLI=3`, after `-std=gnu17 -fhosted ... -DBATCH_CLI=83`).
Cases 19–24 use `dep-md` (`-std=gnu17 -MD -I .../inc -isystem .../sdir -DBATCH_CLI=7`, checking `.d` depfile parity too, after `-std=c11 -MD ... -DBATCH_CLI=89`).
Every group of 24 changes `T` across `int`, `signed char`, `unsigned short` and `long`. Cases 97–192
repeat 1–96 reading values through pointers. Cases 1–192 pass `trace` as an argument; cases 193–384
return it from the callee.

The first five tape choices select scenario, flag profile, type, form and call position. The sixth
scales `step` from 1 through 7 (largest `T` value `9 * 7 = 63`, fitting in `signed char`). Use the
[build instructions above](#shared-scalar-arguments-and-results-5715-first-part-of-g2). The commands
below run a full cycle, replay case 17 at seed 5715 (scale 2 in both `wf_gen` and `wf_calls`), inspect
the standalone `wf_sema` unit (scale 1, with `_Generic` type check) and run `wf_sema --batch` across
all 384 cases.

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode batch-v1 --cases 1..384 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode batch-v1 --cases 1..384 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay batch-v1:420001 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls replay base:batch-v1:4200013 --modes "$modes" --profile vector/base/plain
build/wf_sema --unit batch-v1 17
build/wf_sema --batch build/vector/buster-opt clang 1..384 -- -O2
```

In `wf_calls`, the active half (caller for argument cases, callee for return cases) is checked for
alone-vs-batch object parity in the same mode while the other half stays an unmodified observer unit.
The three self-tests fingerprint G1 (`886c9a140`), `abi-v1` (`3725e507f`), `scope-v1` (`dc328c55f`)
and `pp-v1` (`6db27d655`). The new cases stay outside the frozen semantic matrices, numbered known
lists and scheduled modes.

To see planted state leaks caught, shrunk and replayed, run the commands below. Each exits 1 with
`wrong` on the stand-in compiler while the references run the original program.

```sh
build/wf_gen replay batch-v1:033116 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-last-only --wf-arg clang
build/wf_gen replay batch-v1:033116 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-macro --wf-arg clang
build/wf_gen replay batch-v1:122015 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-hdr --wf-arg clang
build/wf_gen replay batch-v1:411014 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-pack --wf-arg clang
build/wf_gen replay batch-v1:313115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-flag --wf-arg clang
build/wf_gen replay batch-v1:523116 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg batch-obj --wf-arg clang
build/wf_sema --batch build/wf_sema clang 6 -- --fault-batch batch-obj clang
```

`batch-last-only` skips the predecessor in the two-input batch and fails the fresh `pre.o` check
(`batch-v1:` / `base:batch-v1:`). `batch-macro` leaks `#define BATCH_LEAK 73` into the target and
shrinks to `batch-v1:` (305412 vs 304412). `batch-hdr` replays `batch_cond.h` under predecessor
macros and shrinks to `batch-v1:1` (60204412 vs 2804412). `batch-pack` leaks `#pragma pack(1)` and
shrinks to `batch-v1:4` (18304412 vs 53304412). `batch-flag` leaks the separate stale-output run's
`-DBATCH_DROP` past `-UBATCH_DROP` and shrinks to `batch-v1:01` (305115 vs 304615). `batch-obj`
keeps the exact `target.c` spelling (first verified by a passing `batch-noop` rewrite control across
all 24 scenario/flag pairs) and emits extra predecessor-triggered data into the target object
without changing the runtime value; it shrinks to `batch-v1:5` and is caught solely by the
alone-vs-batch object-byte comparison in `wf_gen`, `wf_calls` (`base:batch-v1:5`) and `wf_sema`.
`wf_gen` and `wf_calls` self-tests also verify that a two-case-only batch object mismatch keeps its
group reproducer (range, seed and configuration) both when isolated cases pass and alongside an
unrelated singleton refusal or optimizer fallback.

## Numbers (#5715, G2)

In `num-v1` each case constructs an exact numeric boundary value (compile-time `static const` or
runtime via `volatile`), copies its representation bytes (`memcpy` of `sizeof(T)` bytes, or the 10
value bytes of x87 `long double` so the 6 unspecified padding bytes are excluded), compares every
copied byte directly against the shared table's exact byte array (`nb_exp`), and folds matching
bytes with base 131 modulo `1000000007` plus the tape's scale factor `step` (1–7). Any byte mismatch
propagates a distinct out-of-range value (`1000000007 + (((k + 1) << 8) | got)`) independently of
the hash, so hash collisions cannot mask a wrong representation. Because the `long double` table
models x86-64's 80-bit x87 representation (10 value bytes), `wf_calls` rejects `--config aarch64
--mode num-v1` and `aarch64:num-v1:...` up front. Every bit of an integer endpoint, sign-bit
neighbor, IEEE-754 tie-to-even midpoint, subnormal boundary or integer-to-float rounding boundary
is verified directly against the shared table's exact byte pattern across `clang`, `gcc`,
`buster-cc` and `buster-opt`.

The [shared tables](../../src/tests/compiler/gen_model.h) draw 896 cases per cycle, crossing all 14
shared scalar types (`BUSTER_GEN_ABI_TYPES`) with 8 boundary points per type, 2 evaluation modes
(compile-time constant vs runtime), 2 operand forms (direct vs pointer read) and 2 call positions
(argument vs return).

| Group | Types | 8 boundary points per type |
| --- | --- | --- |
| Signed integers | `int`, `long`, `signed char`, `short`, `__int128` | `0`, `1`, `-1`, `MIN`, `MIN + 1`, `MAX - 1`, `MAX`, width-transition neighbor (`-32769`, `2147483648L`, `-2`, `-129`, `1 << 63`) |
| Unsigned integers | `unsigned`, `unsigned long`, `unsigned char`, `unsigned short`, `unsigned __int128` | `0`, `1`, narrower-width wrap (`65536U`, `4294967296UL`, `2`, `256`, `1 << 64`), `SIGN_BIT - 1`, `SIGN_BIT`, `SIGN_BIT + 1`, `MAX - 1`, `MAX` |
| Boolean | `_Bool` | `0`, `1`, `2`, `-1`, `256`, `4294967296UL`, `0.5`, `-0.0` |
| Floating-point | `float`, `double`, `long double` | Hex tie-to-even down and up, hex half + sticky bit, decimal exact tie-to-even down and up, decimal half + sticky, subnormal boundary (`0x1.000001p-150f`, `0x1.000001p-1075`, `0x1.000001p-16446L`), integer-to-float tie-to-even midpoint |

Cases 1–112 cover all 14 types × 8 points at compile time (direct, argument); 113–224 repeat them at
runtime. Cases 225–448 repeat 1–224 through a pointer read (`*npv`). Cases 1–448 pass `trace` as an
argument; cases 449–896 return it from the callee. For example, case 43 tests `INT_MIN`
(`-2147483647 - 1`, bytes `00 00 00 80`, scale-1 hash **579506154**); case 53 tests the exact
53-bit `double` decimal midpoint `1.00000000000000011102230246251565404236316680908203125`
(rounding ties-to-even to `1.0`, scale-1 hash **912348447**).

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode num-v1 --cases 1..896 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode num-v1 --cases 1..896 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay num-v1:030004 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls replay base:num-v1:03000021 --modes "$modes" --profile vector/base/plain
build/wf_sema --unit num-v1 43 > build/num.c
clang -std=c17 -pedantic-errors -Wall -Wextra -Werror build/num.c -o build/num && build/num
```

To see planted numeric off-by-one and hash-collision faults caught, shrunk and replayed across
`wf_gen`, `wf_calls` and `wf_sema`, run:

```sh
build/wf_gen replay num-v1:030115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg num-int-obo --wf-arg clang
build/wf_gen replay num-v1:900115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg num-fp-mid --wf-arg clang
build/wf_gen replay num-v1:a30115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg num-dec-mid --wf-arg clang
build/wf_gen replay num-v1:171115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg num-rt-obo --wf-arg clang
build/wf_gen replay num-v1:710115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg num-hash-col --wf-arg clang
```

They shrink to `num-v1:03` (`INT_MIN` off by one), `num-v1:9` (`float` hex midpoint), `num-v1:a3`
(`double` decimal midpoint), `num-v1:171` (runtime `2147483648L` off by one) and `num-v1:71`
(case 22 `(unsigned short)1` -> `33536`, bytes `01 00` vs `00 83`, which collide at base-131 hash
`2265253` and are caught by the direct byte comparison); `wf_calls self-test` plants all five across
caller and callee sides (`base:num-v1:03`, `base:num-v1:90001`, `base:num-v1:a3`,
`base:num-v1:17101`, `base:num-v1:71`) and `wf_sema --self-test` verifies all five as `wrong value`.

## Limits (#5715, G2)

In `limit-v1` each of the 32 registered Wavefront compiler limits in
[`gen_limit_registry`](../../src/tests/compiler/gen_model.h) is exercised in isolation just below
(`below`), at (`at`) and just above (`above`) its documented bound across direct vs pointer reads and
argument vs return call positions (32 × 3 × 2 × 2 = **384** cases per cycle). Every `below`, `at` and
`above` case is valid C17 that `clang` and `gcc` must compile, link and execute to the predicted
value. The compiler under test must:

- **`below` and `at`**: exit 0, emit a valid ELF object, link, execute and match the predicted value
  (in `wf_calls`, `--opt-report` checks only the numbered `c0`/`f0`/`g0` call-boundary wrappers, not
  the `lim_run`/`lim_*` probe helpers; on `buster-opt -O2`, 62 of 64 `below`/`at` probes have zero
  fallbacks inside `lim_*` and only `cleanups` emits `'lim_run' takes -O0's code: a local
  declaration's attribute`);
- **`above`**: exit **1** (never 0, never crash), emit **no** object file, and print a diagnostic
  containing the registry's exact message (`entry.diag`). In `wf_calls`, expected above-limit
  refusals are tracked separately from executed pairings (`ran`), so a sound four-compiler 384-case
  cycle executes **5,120** pairings (`256 × 16 + 128 × 8`, with `cc` and `opt` participating in 320
  cases as caller and 320 as callee).

| Cases (below / at / above) | Registered limit | Bounds (`below` / `at` / `above`) |
| --- | --- | --- |
| 1 / 33 / 65 | `fn-params` (`BUSTER_WF_MAX_PARAMS`) | 127 / 128 / 129 |
| 2 / 34 / 66 | `call-args` (`BUSTER_WF_MAX_PARAMS`) | 127 / 128 / 129 |
| 3 / 35 / 67 | `pp-params` (`BUSTER_WF_PP_MAX_PARAMS`) | 127 / 128 / 129 |
| 4 / 36 / 68 | `array-dims-row` (`BUSTER_WF_MAX_DIMS`) | 15 / 16 / 17 |
| 5 / 37 / 69 | `array-dims-total` (`BUSTER_WF_DECL_DIMS`) | 63 / 64 / 65 |
| 6 / 38 / 70 | `qualified-stars` (`BUSTER_WF_QUALIFIED_STARS`) | 15 / 16 / 17 |
| 7 / 39 / 71 | `decl-parens` (`BUSTER_WF_DECL_LEVELS - 1`) | 62 / 63 / 64 |
| 8 / 40 / 72 | `struct-nest` (`BUSTER_WF_STRUCT_NEST_MAX`) | 63 / 64 / 65 |
| 9 / 41 / 73 | `paren-depth` (`BUSTER_WF_PLACE_DEPTHS - 1`) | 254 / 255 / 256 |
| 10 / 42 / 74 | `brace-depth` (`BUSTER_WF_PLACE_DEPTHS - 2`) | 252 / 253 / 254 |
| 11 / 43 / 75 | `expr-stack` (`BUSTER_WF_EXPR_OSP_LIMIT + 1`) | 62 / 63 / 64 |
| 12 / 44 / 76 | `pp-if-depth` (`pp_if_stack`, `#if 0`/`#elif 1`) | 63 / 64 / 65 |
| 13 / 45 / 77 | `include-depth` (`BUSTER_WF_MAX_INC_DEPTH - 1`) | 62 / 63 / 64 |
| 14 / 46 / 78 | `pragma-pack-stack` (`pragma_pack_stk`) | 15 / 16 / 17 |
| 15 / 47 / 79 | `pragma-vis-stack` (`pragma_visibility_stk`) | 15 / 16 / 17 |
| 16 / 48 / 80 | `push-macro-stack` (`BUSTER_WF_MAX_PUSH_MACROS`) | 127 / 128 / 129 |
| 17 / 49 / 81 | `pragma-weak` (`BUSTER_WF_MAX_PRAGMA_WEAK`) | 63 / 64 / 65 |
| 18 / 50 / 82 | `init-fns` (`BUSTER_WF_MAX_INIT_FNS`) | 63 / 64 / 65 |
| 19 / 51 / 83 | `extra-sections` (`BUSTER_WF_MAX_EXTRA_SECS`) | 31 / 32 / 33 |
| 20 / 52 / 84 | `section-objs` (`BUSTER_WF_MAX_SEC_OBJS`) | 255 / 256 / 257 |
| 21 / 53 / 85 | `align-bytes` (`wf_req_align_check_cold`) | 2048 / 4096 / 8192 |
| 22 / 54 / 86 | `vector-bytes` (`BUSTER_WF_MAX_VECTOR`) | 2048 / 4096 / 8192 |
| 23 / 55 / 87 | `offsetof-dyn` (`wf_offsetof_dyn_subscripts`) | 7 / 8 / 9 |
| 24 / 56 / 88 | `desig-ranges` (`BUSTER_WF_INIT_RANGES`) | 2 / 3 / 4 |
| 25 / 57 / 89 | `cleanups` (`BUSTER_WF_MAX_CLEANUPS`) | 511 / 512 / 513 |
| 26 / 58 / 90 | `sym-aliases` (`BUSTER_WF_MAX_SYM_ALIASES`) | 255 / 256 / 257 |
| 27 / 59 / 91 | `fn-aligns` (`BUSTER_WF_MAX_FN_ALIGNS`) | 1023 / 1024 / 1025 |
| 28 / 60 / 92 | `cli-inc-dirs` (`BUSTER_WF_MAX_INC_DIRS`, `-I`) | 63 / 64 / 65 |
| 29 / 61 / 93 | `cli-undefs` (`BUSTER_WF_CLI_MAX_UNDEFS`, `-U`) | 63 / 64 / 65 |
| 30 / 62 / 94 | `cli-includes` (`BUSTER_WF_CLI_MAX_INCLUDES`, `-include`) | 15 / 16 / 17 |
| 31 / 63 / 95 | `cli-dep-targets` (`BUSTER_WF_CLI_MAX_TARGETS`, `-MD -MT`) | 15 / 16 / 17 |
| 32 / 64 / 96 | `cli-defines` (`BUSTER_WF_MAX_CLI_DEFS`, `-D`) | 253 / 254 / 255 |

Cases 97–192 repeat 1–96 reading `lim_v` through a pointer (`*lim_p`). Cases 1–192 pass `trace` as
an argument; cases 193–384 return it from the callee. High-count entries (`init-fns`, `section-objs`,
`cleanups`, `sym-aliases`, `fn-aligns`) expand through a compact macro ladder and observe both the
first and last items so silent truncation is caught.

```sh
modes=src/samples/compiler/search/modes.tsv
build/wf_gen run --mode limit-v1 --cases 1..384 --seed 5715 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls run --config base --mode limit-v1 --cases 1..384 --seed 5715 --modes "$modes" --profile vector/base/plain
build/wf_gen replay limit-v1:02002 --modes "$modes" --profile vector/base/plain --level O2
build/wf_calls replay base:limit-v1:0200311 --modes "$modes" --profile vector/base/plain
build/wf_sema --unit limit-v1 65
build/wf_sema --limits build/vector/buster-opt clang 1..384 -- -O2 --opt-verify
```

The three self-tests fingerprint G1 (`886c9a140`), `abi-v1` (`3725e507f`), `scope-v1` (`dc328c55f`),
`pp-v1` (`6db27d655`) and `batch-v1` (`7e222ee5a`). The new modes stay outside the frozen semantic
matrices, numbered known lists and scheduled modes.

To see planted limit off-by-ones caught, shrunk and replayed (via structural checking in
`gen_limit_standin_check`, with no magic comments), run:

```sh
build/wf_gen replay limit-v1:31115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg limit-obo-tight --wf-arg clang
build/wf_gen replay limit-v1:02115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg limit-obo-loose --wf-arg clang
build/wf_gen replay limit-v1:r2115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg limit-obo-cli --wf-arg clang
build/wf_gen replay limit-v1:b2115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg limit-obo-diag --wf-arg clang
build/wf_gen replay limit-v1:91115 --shrink --wf-cc build/wf_gen --wf-arg fault --wf-arg limit-obo-wrap --wf-arg clang
build/wf_sema --limits build/wf_sema clang 36 -- --fault-limit limit-obo-tight clang
```

`limit-obo-tight` refuses `array-dims-row` at 16 (`at`) and shrinks to `limit-v1:31` (`refused`).
`limit-obo-loose` accepts `fn-params` at 129 (`above`) and shrinks to `limit-v1:02` (`wrong`).
`limit-obo-cli` accepts 65 `-I` directories (`above`) and shrinks to `limit-v1:r2` (`wrong`).
`limit-obo-diag` refuses `pp-if-depth` at 65 with `#endif without #if` instead of the registered
diagnostic and shrinks to `limit-v1:b2` (`wrong`). `limit-obo-wrap` silently miscompiles
`brace-depth` at 253 (`at`) and shrinks to `limit-v1:91` (`wrong`). `wf_calls self-test` plants all
five across caller and callee sides (`base:limit-v1:31`, `base:limit-v1:02`, `base:limit-v1:r201`,
`base:limit-v1:b2`, `base:limit-v1:9101`) alongside a passing `limit-sound` control on both halves,
and `wf_sema --self-test` verifies `limit-sound` across all 96 `(limit, pos)` pairs and all five
planted faults.

## G2 freeze, equal-budget comparison and four-way report (#5715, G2)

Once all six shared G2 modes (`abi-v1`, `scope-v1`, `pp-v1`, `batch-v1`, `num-v1`, `limit-v1`) are
frozen, `build/search` pins version `v0` (G1) and version `v1` (G2) independently and runs the
prospective comparative protocol of `PROTOCOL.md` (A1–A8) without changing the scheduled operational
G1 search defaults:

- **`version-hash`**: computes the frozen 64-hex `version_hash` for `--version v0` or `--version v1`
  over the version policy tag, `known.tsv`, and the eight frozen tool sources (`search.c`, `search.h`,
  `gen_model.h`, `gen.c`, `calls.c`, `tokfuzz.c`, `opt/diff.c`, `fuzz.c`), excluding `modes.tsv` so
  `#7187` driver renames never fork the cohort. `v1` schedules all six G2 modes in `wf_gen` and
  `wf_calls` alongside G1 modes using seed-and-pass cycle offsets across each table (`limit-v1` on
  `plain` relocation profiles so documented `-fPIE`/`-fPIC` refusals do not preempt above-limit
  diagnostics).
- **`tool-record`**: binds each frozen version's source `version_hash` and `known.tsv` SHA-256 to
  the exact SHA-256 digests of the built `search`, `wf_gen`, `wf_calls`, `wf_tokfuzz`, and
  `wf_opt_diff` executables, producing a signed 9-row build record with a canonical `tools_hash`.
  The snapshot compiler binaries in `modes.tsv` (`buster-cc`, `buster-opt`) and `wf_fuzz` stay
  outside the record so the compiler under test advances freely while any substituted search or
  generator executable fails before scoring.
- **`compare-plan`**: plans a 6-hour snapshot's equal-budget paired jobs (default 12 jobs × 1800 s
  wall = 900 s per version per job on 4 CPUs, range `1..16` = **12.0 CPU-h per 6h snapshot per
  version** = 10.8 discover + 1.2 shrink = 48.0 CPU-h/day per version). Accepts
  `--old-tools-record` / `--new-tools-record` to pin `old_tools_hash` and `new_tools_hash` alongside
  the source hashes, rejects odd budgets, odd job counts, out-of-range CPUs, and identical hashes;
  alternates `old-first` / `new-first` 50/50 within every snapshot and across snapshot indices;
  derives disjoint non-zero 24-bit seeds for `old` and `new`; and names separate `old` and `new`
  stores disjoint from `operational`.
- **`compare-run`**: executes one paired job (`--job N`) for both versions sequentially on the same
  host with identical `--budget`, separate output directories and separate corpus directories.
  Scoring runs require `--old-tools-record` and `--new-tools-record`, hash `known.tsv` and all five
  selected executables (`--old-search`/`--new-search`, `--*-wf-gen`, `--*-wf-calls`,
  `--*-wf-tokfuzz`, `--*-wf-opt-diff`) against their records before launching either arm, and pass
  `--tools-record` / `--strict-scoring` into each arm (which re-checks `/proc/self/exe` and all four
  generators). Leaving `--old-version-root` / `--new-version-root` unset lets a moving snapshot
  checkout run unchanged frozen binaries against the advancing compiler in `modes.tsv`. Filtered,
  capped or unbound runs require `--allow-smoke`, remain visibly non-scoring (`scoring_eligible=0`,
  `status=smoke`), and write only a per-job `paired.tsv` (never a snapshot row).
- **`compare-aggregate`**: reconciles all planned job directories (`0..jobs_per_snapshot-1`) against
  a `compare-plan` TSV and both arms' `old/run.tsv` + `new/run.tsv` into one checked 22-column
  6-hour snapshot row carrying `cohort_id`, `snapshot_index`, `old_tools_hash`, `new_tools_hash`,
  planned `cpus`, and summed budgets (`old_budget_sec = new_budget_sec = jobs_complete *
  per_version_budget_sec`, e.g. `10800` × `4` CPUs = 12.0 allocated CPU-h for 12 × 900 s). Verifies
  `cohort_id`, `revision`, `snapshot_id`, job IDs, effective `slot == job`, planned worker count
  (`jobs == cpus`), seeds, alternating order balance, complete non-truncated arm counters, version
  and tool hashes, arm parity and recomputed `scoring_eligible`; missing, duplicated, half-run,
  truncated, mismatched, unbound or smoke-only jobs never produce a `complete` snapshot.
- **`compare-checkpoint`**: blinded A8 extension checkpoint (`--manifest`, `--snapshots`,
  `--defects`). Runs the full manifest, snapshot and defect validation and prints only exposure,
  unexposed, unjudged and late counts plus the `empty` / `extend_7d` / `ready_to_score` decision
  (never summing separate populations, distinguishing empty registrations from nonempty partial or
  linker tables, and withholding `both`, `only_old`, `only_new`, `neither`, rates, intervals, miss
  reasons and losses).
- **`compare`**: final comparative four-way evaluator (`--manifest`, `--snapshots`, `--defects`,
  optional `--final-after-extension`). Refuses to unblind any valid cohort with exposed defects when
  `primary_exposed_judged < min_exposed` (including partial-only or linker-only inputs) unless
  `--final-after-extension` is explicitly passed after the 7-day extension window; verifies planned
  `cpus == cpus_per_job` and `budget_per_snapshot_sec` (checking allocated CPU-hours without
  requiring observed child CPU times to be equal); rejects foreign cohorts, duplicate or out-of-bin
  6-hour `snapshot_index` slots, snapshots outside `entry_start_utc..snapshot_end_utc`, pre-entry
  defects, inconsistent exposure counts, hits attributed to `lost`/`partial`/`smoke` snapshots,
  `full_budget=1` claims with lost or omitted 6-hour slots, `older` exposures after `entry_end_utc`
  and `introduced` full-budget claims with fewer than 4 consecutive complete slots; classifies
  `older`/`stopped` reports after `entry_end_utc` and `introduced` reports after `detect_end_utc` as
  `late`; enforces mid-cohort source or tool-binary drift invalidation (`comparison_valid=0`,
  `invalid_version_drift`), domain/stratum/inclusion/population separation, merged-alias
  deduplication, required explanations for every `only_old` loss, 7-reason miss accounting, Wilson
  95% intervals and Newcombe 1998 method 10 paired 95% confidence intervals (`gain` iff `ci_lo > 0`,
  `loss` iff `ci_hi < 0`, `no_difference` otherwise).

```sh
build/search tool-record --version v0 --out build/tools-v0.tsv
build/search tool-record --version v1 --out build/tools-v1.tsv
build/search compare-plan --cohort-id g2-2027-01-02 --revision HEAD --snapshot-index 0 \
  --old-tools-record build/tools-v0.tsv --new-tools-record build/tools-v1.tsv --out-tsv build/cplan.tsv
old_hash=$(awk -F'\t' '$1=="old_version_hash"{print $2}' build/cplan.tsv)
new_hash=$(awk -F'\t' '$1=="new_version_hash"{print $2}' build/cplan.tsv)
old_thash=$(awk -F'\t' '$1=="old_tools_hash"{print $2}' build/cplan.tsv)
new_thash=$(awk -F'\t' '$1=="new_tools_hash"{print $2}' build/cplan.tsv)
cpus=$(awk -F'\t' '$1=="cpus"{print $2}' build/cplan.tsv)
awk -F'\t' '$1=="job"{print $2, $3, $4, $5, $6}' build/cplan.tsv |
while read -r job order budget old_seed new_seed; do
    build/search compare-run --cohort-id g2-2027-01-02 --snapshot-id snap-00 --job "$job" \
        --revision HEAD --timestamp-utc 1800000000 --jobs "$cpus" \
        --old-tools-record build/tools-v0.tsv --new-tools-record build/tools-v1.tsv \
        --expected-old-hash "$old_hash" --expected-new-hash "$new_hash" \
        --expected-old-tools-hash "$old_thash" --expected-new-tools-hash "$new_thash" \
        --old-seed "$old_seed" --new-seed "$new_seed" --budget "$budget" --order "$order" \
        --out-dir "build/snap-00/job-$job"
done
build/search compare-aggregate --plan build/cplan.tsv --in-root build/snap-00 \
  --snapshot-id snap-00 --timestamp-utc 1800000000 --out-row build/snap-00-row.tsv
build/search compare-checkpoint --manifest manifest.tsv --snapshots snapshots.tsv --defects defects.tsv \
  --out-tsv build/checkpoint.tsv --out-md build/checkpoint.md
build/search compare --manifest manifest.tsv --snapshots snapshots.tsv --defects defects.tsv \
  --out-tsv build/fourway.tsv --out-md build/fourway.md
```

## Fixtures and planted-fault proof

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror src/tests/tools/ci/search-modes.c -o build/search-modes && build/search-modes
clang -std=c17 -O2 -Wall -Wextra -Werror src/tests/tools/ci/search-policy.c -o build/search-policy && build/search-policy build/search
clang -std=c17 -O2 -Wall -Wextra -Werror src/tests/tools/ci/search.c -o build/test-search && build/test-search --search build/search --wf-gen build/wf_gen --wf-tokfuzz build/wf_tokfuzz
```

`src/tests/tools/ci/search.c` starts a loopback POSIX HTTP mock of GitHub's GraphQL and REST APIs and proves that
distinct same-mode planted wrong results (including same-destination `{1}` vs `{2.9}` initializers) — alongside
co-occurring known refusals, reference compiler crashes, batch-only `beside` failures, quoted-header `wf_tokfuzz`
controls and post-cleanup `--unit-file` replay, binary `wf_fuzz` artifacts, flushed-vs-torn event tails, partial and
changed-plan reruns, lost-response marker reconciliation, and multi-page REST pagination behind a `#7187` multi-word
`buster cc` command — stay distinct while each reports once across multiple hits, slots, seeds and consecutive runs.
