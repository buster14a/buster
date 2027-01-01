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
- `.github/workflows/search.yml`: hourly schedule (2 guaranteed 4-CPU, 30-minute slots plus up to 6 spare slots while
  the `main` merge queue is empty), persistent `wf_fuzz` corpus cache, and a serialized `report` job (`issues: write`
  confined to that job alone).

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
