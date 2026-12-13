# Wavefront Engine (`wavefront-engine`)

Standalone single-threaded Zen 5 AVX-512 C17 compiler engine (`src/buster/compiler/c_wavefront*.c`), tracked under [#4961](https://github.com/buster14a/buster/issues/4961).

## Drivers and tools

| Tool | Source | Purpose |
| --- | --- | --- |
| `buster-wf-cc` | `tools/wavefront/wf_cc.c` | Lean static production `-c` driver (zero test/bench harness, zero `-lm`) |
| `buster-wf` | `tools/wavefront/wf_driver.c` | Driver with `--test`, `--bench-warm`, `--bench-batch`, `--perf-stages`, `--census`, `--census-json`, `--record`, `--dump-baked-predefs` |
| `wf_gates` | `tools/wavefront/wf_gates.c` | Single-command C gate runner (builds Release/static/ASan+UBSan, runs `--test`, tile invariance, c-testsuite 220/220, SQLite0/14, Lua 33u x 3 link orders, musl 1,336u + run set, RAD 5/5 + 8/8 official tests, ASan+UBSan sweep) |
| `buster-wf-graft`, `wf_graft_gates` | `tools/wavefront/wf_graft.c`, `wf_graft_gates.c` | Incremental `-c` driver over this engine and its gates: see [graft](graft.md) |

## Build commands (Zen 5 / `benchpress`)

```sh
clang -O3 -g -march=znver5 -fno-strict-aliasing -Wall -Wextra -Werror -Isrc tools/wavefront/wf_driver.c -o build/buster-wf -lm
clang -O3 -march=znver5 -fno-strict-aliasing -Wall -Wextra -Werror -static -Isrc tools/wavefront/wf_cc.c -o build/buster-wf-cc
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_gates.c -o build/wf_gates
```

## M0 instrumentation and verification commands

- **All correctness & sanitizer gates (one command):**
  ```sh
  ./build/wf_gates
  ```
  Optional filters: `--only build|self|tile|ctest|sqlite|lua|musl|rad|san`, `--repo`, `--corpus`, `--ctest`, `--lua`, `--lua-scripts`, `--rad`, `--clang`, `--tmp`, `--keep-tmp`.
- **Self-tests (differential oracle + `> 32,768` FP-literal explicit failure + tile-straddling `__LINE__` invariance across `4,096 / 24,576 / 49,152`):**
  ```sh
  ./build/buster-wf --test
  ```
- **Tile-size invariance (`--tile-target <N>`):**
  Both `buster-wf` and `buster-wf-cc` accept `--tile-target <N>` (default `24576`). Every tile target (`4096`, `24576`, `49152`) must emit bit-identical `.o` objects.
- **Non-multiplexed per-stage hardware counters (`--perf-stages`):**
  ```sh
  taskset -c 2 ./build/buster-wf --perf-stages 5 /path/to/unit.c /dev/shm/out.o [flags...]
  ```
  Runs an uninstrumented 4-event reference pass (`cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`) followed by three separate non-multiplexed 4-event passes (`<= 4` hardware events per pass; fails if `running_pct < 99.5%` on any stage):
  1. Core HW: `cycles:u`, `instructions:u`, `branches:u`, `branch-misses:u`
  2. L1/TLB caches: `L1D-loads:u`, `L1D-load-misses:u`, `L1I-load-misses:u`, `dTLB-load-misses:u`
  3. Zen 5 raw: `op_cache_hit_miss.op_cache_miss` (`0x20000048f`), `de_no_dispatch_per_slot.no_ops_from_frontend` (`0x1000001a0`), `de_no_dispatch_per_slot.backend_stalls` (`0x100001ea0`), `ex_ret_ops` (`0xc1`)
- **Census and M1 trace recording (`--census`, `--census-json`, `--record`):**
  ```sh
  ./build/buster-wf --census --census-json /dev/shm/census.json --record /dev/shm/trace.wfr --no-write -c [flags...] input.c ...
  ```
  Counts all nine M0 categories (statements by kind/length and `<= 64`-token slice coverage, records by operator/form/type class and cold rate, calls by arity and argument forms, member accesses and offsets/bit-fields, macro stops by plan kind, directive lines and skipped groups, file-scope declarations vs used symbols, locals/shadows per function, body tokens, and C17/GNU idioms) and writes a binary `WFR1` recording for M1 kernel prototyping in `tools/wavefront/wf_kernels.c`.

## Timing and code placement (`wf_bench`, `wf_pad.c`)

- **`wf_bench`** (`tools/wavefront/wf_bench.c`) pins itself once to `--cpu N` (default 2). It times
  fresh processes with `posix_spawn` and `wait4`, so no launcher sits inside the timer.
  - It reports the SMT sibling's busy share over the timed window and fails above `--sibling-max`
    (default 2%). On the 9700X the sibling of CPU 2 is offline, and it says so.
  - The untimed warm-up run is printed as `first`. `--raw FILE` keeps every sample in run order.
  - `--perf-reps K` reads `perf stat -j` by key and rejects a running share that is not finite, is
    above 100 or under 99.5%, and any zero event runtime. `--self-test` checks the reader (7 cases).
  - `--perproc-list FILE` times one command a line; with `--perf-reps` the whole list is counted
    through `--run-list-once`.
  - `--pair -- LABEL cmd... ::: LABEL cmd...` interleaves builds round by round, starting each
    round one slot later, and prints per-round ratios against the first.

  ```sh
  build/wf_bench --reps 31 --bytes 9507037 --raw pair.raw --pair -- base build/a/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/a.o ::: head build/b/buster-wf-cc -c -w -Idir dir/sqlite3.c -o /dev/shm/b.o
  ```
- **Code placement** (`tools/wavefront/wf_pad.c`). Link it before the driver so that its `.text`
  precedes the compiler's; `WF_PAD_BYTES` then moves every function after it. Save `nm` of the hot
  symbols with each result.

  ```sh
  clang -O3 -march=znver5 -fno-strict-aliasing -Isrc -c tools/wavefront/wf_cc.c -o build/wf_cc.o
  clang -O2 -c -DWF_PAD_BYTES=1040 tools/wavefront/wf_pad.c -o build/pad.o
  clang -static build/pad.o build/wf_cc.o -o build/buster-wf-cc
  ```

  A pad in a named section of the same unit lands after its functions and moves nothing. The hot
  back end (`.text.wf_hot_be`) starts 4096-aligned, so a pad moves only the front end. Use at least
  three placements per arm. A difference smaller than an arm's own placement spread (up to 2% on
  `sqlite3.c`) is decided on `--perf-stages` cycles and instructions, with an untouched stage as the
  control.

## Intentional RAD Debugger predefines (`__GNUC__ 4`, no `__clang__` / `__SSE2__`)

`c_wavefront_pp.c` (and baked `c_wavefront_predefs_baked.h`) intentionally predefines `__GNUC__=4` and omits `__clang__` and `__SSE2__`:

- Defining `__clang__` causes RAD Debugger's `base_context_cracking.h` to take the Clang intrinsic path and `#include <immintrin.h>`.
- Defining `__SSE2__` pulls `<emmintrin.h>` into six RAD files.
- Because the wavefront engine does not implement x86 SIMD intrinsics, omitting `__clang__` and `__SSE2__` selects RAD's portable C fallbacks. As a result, RAD compiles 2% to 9% fewer functions under `wavefront-engine` than under `--tape`. This is recorded as intentional for fair cross-compiler comparisons rather than treated as a bug.

## Explicit hard-limit failures

Every fixed capacity across `c_wavefront_{base.h,lex.c,intern.c,pp.c,c17_cold.c,lower.c,encode.c}` (floating and integer literal pools, macros, hide-set pool, header cache, pragma-pack stack, string pool, structs/unions, struct fields, arrays, function signatures and `BUSTER_WF_MAX_PARAMS`, undo log, control frames, goto labels, switch cases, label data fixups, symbol aliases, section buffers, `label_off`, `patches`, `relocs`, `syms`, and dynamic `__LINE__` slots) sets `eng->failed = true` and `eng->fail_reason` via `wf_fail_cold` instead of silently dropping or clamping data.
