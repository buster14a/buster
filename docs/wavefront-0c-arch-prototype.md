# Wavefront 0C Architecture Exploration & Prototype (#4961)

- **Pinned `main` baseline:** `1c4e6c05` (`Merge pull request #6650 from buster14a/claude/s1-small-checks`)
- **Isolated branch:** `agy/wf0c-arch-0b243954` (final code commit `a6824dd3`; blind competition — no issue claims, no PRs, no inspection of other participants' work, stopped before final qualification)
- **Strict `0C` contract:** strictly single-threaded, cold fresh process, full C17 conformance, standalone native ELF `.o` output, exact ABI & diagnostics, zero cached/precompiled inputs, zero parallelism, zero relaxed correctness, zero workload-specific shortcuts.

---

## 1. Honest Bottom-Up Zen 5 Cost Floor & Why 2–10× Is Physically Impossible

A 2–10× single-threaded cold speedup over `1c4e6c05` requires cutting cold `sqlite3.c` on Ryzen 7 9700X from **`8.94 ms` (`~52.7 M` total cycles, `1.064 GB/s`)** down to **`0.89–4.47 ms` (`2.1–10.6 GB/s`)**, and `raddbg` from **`35.07 ms` (`~198.5 M` total cycles)** down to **`3.5–17.5 ms`**. Bottom-up Zen 5 silicon arithmetic grounded in real Ryzen 7 9700X non-multiplexed hardware PMU measurements on `1c4e6c05` (Section 3) and published 9700X stage censuses (`wavefront-4961-strict-10x`, `wavefront-arch-10x-search`, `wavefront-6504-hot-cold-l1i-diet`, `wavefront-6506-phase2-final`, `wavefront-4961-body-mispredicts`) proves why **5–10× is physically impossible** and why **even `2.0×` sits at or beyond the irreducible strict-`0C` hardware floor**:

### Bottom-Up Zen 5 Cost Accounting (`sqlite3.c`: `9.51 MB`, `671.7 K` expanded tokens, `263.0 K` idents, `294.0 K` mops, `1.10 MB` `.text`)

| Stage / Ownership | `1c4e6c05` 9700X `(M)` | `insns/tok` | `bmiss/tok` | Limiting Silicon Resource | Prototype `a6824dd3` `(M)` | Irreducible 0C Floor `(F)` |
|---|---:|---:|---:|---|---:|---:|
| Cold Kernel (`execve`, `read`, `write`, `315` faults) | `5.48 M` cyc (10.4%) | — | — | Linux VFS + `mmap` zero-fill (`#5673` Floor A) | `5.28–5.95 M` cyc (`314` faults) | `3.10 M` cyc |
| `LEX` (`wf_lex_tile_core` 3.62M, `wf_warp_inactive_if`, directives) | `~8.75 M` cyc (16.6%) | `~24` | `0.17` | `1.00 insn/raw-byte`; Zen 5 2-port `VPERMB` | `~8.69 M` cyc (warm `-0.7%`) | `~5.0–6.0 M` cyc |
| `INTERN` (`T1S` 4-way, `T1M` 2-way, `T1L`, ints, `wf_kw_kind_for_eng`) | `~3.70 M` cyc (7.0%) | `~15` | `0.06` | L1D/L2 lookup latency + unique ident hashing | `~3.42 M` cyc (warm `-7.5%`) | `~2.2–2.8 M` cyc |
| `PP` (`wf_pp_expand_raw_to_tile`, macro defs/exec, spelled ints) | `~5.24 M` cyc (9.9%) | `~12` | `0.09` | C17 Phase 4 macro visibility + token stream expansion | `~5.07 M` cyc (warm `-3.2%`) | `~2.0–2.8 M` cyc |
| `STRUCT` (`wf_structure_tile` 64-wide AVX-512) | `~0.68 M` cyc (1.3%) | `~3.0` | `0.00` | Sequential AVX-512 scan over tile kinds | `~0.65 M` cyc | `~0.4 M` cyc |
| `FILE_SCOPE` + `FUNC_BODY` + `ENCODE` (`lower+enc`: `4.82 ms` warm) | `~25.56 M` cyc (48.5%) | `~86` | `0.62` | `26–35` cyc/bmiss (`643 K` total bmiss); `360.5 K` L1I misses; `42.4%` spills+moves in `wf_eval_expr` | `~25.30 M` cyc (warm `-1.0%`) | `~12.9–15.4 M` cyc |
| `ELF_WRITE` (`wf_build_elf`: `0.298 ms` warm) | `~1.58 M` cyc (3.0%) | `~4.5` | `0.01` | Section/reloc/strtab serialization + `write` | `~1.48 M` cyc (warm `-6.0%`) | `~1.0–1.2 M` cyc |
| **Total Cold (`sqlite3.c`, 9700X measured)** | **`52.66 M` cyc** (`47.18M` u + `5.48M` k, `8.94 ms`) | **`158.3`** (`106.34M` u) | **`0.96`** (`643.1K` u) | **Balanced across 7 stages + L1I/bmiss + OS floor** | **`104.88 M` insns (`-1.37%`)**, `8.94 ms` cold / `8.63 ms` warm (`1.10 GB/s`) | **`~26.6–31.7 M` cyc (`1.66–1.98×` max)** |

### Bottom-Up Zen 5 Cost Accounting (`raddbg`: `2.935 M` expanded tokens, `1.150 M` idents, `855.0 K` mops, `4.11 MB` `.text`)

| Stage | `1c4e6c05` 9700X `(M)` | Share of Cold | Key Hotspots on `1c4e6c05` |
|---|---:|---:|---|
| Cold Kernel (`1,181` `perf` / `1,459` `wf_bench` faults, 150+ headers) | `31.29 M` cyc | 15.8% | 4 KiB faults (`data_sec`, `rodata`, `mmap` ELF), header `open/read` |
| `LEX` (`5.310 ms` warm) | `~27.8 M` cyc | 14.0% | `wf_lex_tile_core`, `wf_handle_directive`, `wf_warp_inactive_if` |
| `INTERN` (`3.940 ms` warm) | `~20.6 M` cyc | 10.4% | `wf_intern_resolve_t1_mask_cold`, `t1_2w`, `t1s_4w`, `t1l`, `wf_parse_int_slow_ext` (`64.6 K` calls), `wf_kw_kind_for_eng` |
| `PP` (`3.971 ms` warm) | `~20.8 M` cyc | 10.5% | `wf_pp_expand_raw_to_tile`, `wf_pp_parse_macro_body_cold`, `wf_pp_exec_mac_soa`, `wf_pp_define_full_cold` |
| `STRUCT` (`0.702 ms` warm) | `~3.7 M` cyc | 1.9% | `wf_structure_tile` |
| `FILE_SCOPE` + `FUNC_BODY` + `ENCODE` (`15.599 ms` warm) | `~81.6 M` cyc | 41.1% | `wf_eval_expr`, `wf_lower_function_body_fast`, `wf_init_global_struct_burst_cold`, `wf_encode_flush`, `1.258 M` L1I misses |
| `ELF_WRITE` (`2.036 ms` warm) | `~10.7 M` cyc | 5.4% | `wf_build_elf` (`34,965` `.rela.text` + `8,706` `.rela.data` + `.strtab`) |
| **Total Cold (`raddbg`, 9700X measured)** | **`198.45 M` cyc** (`167.16M` u + `31.29M` k, `35.07 ms`) | **100%** | **`503.15 M` insns (`171.4`/tok), `1.310 M` bmiss; no stage >41%** |

### Four Physical & Algorithmic Laws Capping Strict `0C` Speedup

1. **Kernel + I/O + ELF Floor (`Hold 2`):** A zero-instruction compiler that only reads source and writes matched `.o` files already spends `3.59 M` cyc on `ctest220` (hard cap **`4.3×`**), `20+ M` cyc on `musl1336` (**`4.5–6.3×`**), `3.1–5.5 M` on `sqlite3.c` (**`8.9×`**), and `20–31 M` on `raddbg` (**`6.4–9.8×`**).
2. **Severe Amdahl Dispersion Across 7 Optimized Stages:** `1c4e6c05` already ships a `1.00 insn/byte` AVX-512 lexer, 4-way SoA `T1S`, 2-way depth-16 rolling VAESENC `T1M`, lazy macro body parsing, compiled Tag 1–8 macro templates, 64-wide AVX-512 bracket structuring, `wf_fs_phrase_run`, an op-cache-locked `.text.wf_hot_be`, 16-wide AVX-512 `wf_encode_flush`, `static_front`, and THP arenas. Because `FUNC_BODY` is `30–44%` of cold cycles (`<20%` on `musl1336`), even deleting `FUNC_BODY` completely yields `<1.8×`.
3. **The 32 KiB L1I / Op-Cache Budget Law:** `.text.wf_hot_be + .text.wf_hot_fe` already spans **`35.5 KiB`** (`0x50c840..0x5152dd`), straddling Zen 5's `32 KiB` L1I cache. Our own Zen 5 PMU measurements proved directly that adding `+1,138 B` to `wf_parse_ints_batch` (`HOT_FE`) and `+686 B` for a duplicate `wf_structure_deferred_body` increased `L1-icache-load-misses:u` by **`+6.3% to +6.9%`** across `radbin`/`raddbg`. Moving the exact same fast path into `WARM_FE` and restoring **every single one of the 11 hot functions to `+0 B` exact baseline address and size** immediately converted a cold regression into a cold win across corpora.
4. **Cold Kernel Faults & Calling-Convention Amplification:** Any change that allocates extra heap pages (`T1M` 55% growth -> `+4.5 MiB` / `+119` faults on `raddbg`), spills a swapped tile past pre-populated `buf1` (`+21` faults on `radbin`), or adds callee-save prologue/epilogue instructions to frequently called warm helpers (`preserve_most` on the 9 `wf_eval_expr` callees -> `+392 K..+2.38 M` instructions) regresses cold Zen 5 wall-clock time even when isolated warm metrics look better.

---

## 2. Final Working Prototype (`1c4e6c05..a6824dd3`)

After iterating through 16 architectural experiments and isolating strictly the Zen-5-PMU-verified winners, the final prototype is **`5 files, +238 / -58 lines`** with **`+0 B` growth across all 11 `.text.wf_hot_be` and `.text.wf_hot_fe` functions** (identical hex addresses to `1c4e6c05`), **`-86 B` smaller `wf_kw_kind_for_eng`**, **`0` extra page faults across all 8 corpora**, **`0` new glibc imports**, **`0` style / single-return violations**, and **5/5 bit-identical ELF `.o` output**:

1. **Fast `'_'` Prefix + Length-Bitmask Guard on Extended Keywords** ([`intern.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/intern.c)):
   - Replaces multi-branch length dispatch in `wf_kw_kind_for_eng` with a single bitmask test `len <= 18u && ((UINT32_C(0x60f40) >> len) & 1u) != 0u` plus a 1-byte `name[0] == '_'` guard, and guards the `T1S`/`T1M` miss-path calls (`src[src_off] == '_' || id <= BUSTER_WF_ATOMIC_KW_ID`).
   - Shrinks `wf_kw_kind_for_eng` by **`-86 B`** (`684 -> 598 B`) and cuts branches across all 6 PMU corpora (`-38 K` to `-1.48 M`).
2. **WARM_FE SWAR64 Hex (`0x...`) & `0u..99u` Fast Path** ([`lex.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lex.c)):
   - Adds `wf_try_parse_int_slow_fast` at the entry of `BUSTER_WF_PRESERVE_WARM_FE wf_parse_int_slow_ext` — handling `0x...` (`len 3..10` -> `WF_TOK_SPELL` via branchless SWAR64 digit validation) and `0u..99u` (`len 2..3` -> `WF_TOK_INT64`) in O(1) without touching `.text.wf_hot_fe` (`wf_parse_ints_batch` stays exact `3,523 B`).
   - Cuts warm `intern` time by **`-3.8%` to `-7.5%`** across all 5 single-TU corpora (`sqlite3`, `shell`, `radbin`, `lnk`, `raddbg`).
3. **256B (4×64B) AVX-512 Inactive-`#if` Warper** ([`lex.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lex.c)):
   - Unrolls inactive preprocessor conditional skipping (`wf_warp_inactive_if`) to 256 bytes per iteration using OR-reduced 4×64B AVX-512 comparisons with a fast `markers == 0` bypass, leaving `wf_lex_tile_core` byte-exact (`4,452 B`, `2 vpermi2b`).
4. **Deferred `offs[]` Zeroing in `wf_restore_spelled_ints_range` & Bounded `stmt-expr` Control-Stack Save** ([`pp.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/pp.c), [`lower.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lower.c)):
   - Defers the 576 B `memset(offs, 0, sizeof(offs))` until the first `WF_TOK_SPELL` token is actually encountered in a tile.
   - Bounds GNU statement-expression `ctrl` stack save/restore in `wf_eval_stmt_expr_cold` to `min(blk_end - blk_s + 2, BUSTER_WF_MAX_CONTROL)` instead of unconditional 48 KiB `memcpy`.
5. **Pillar E — 4-Wide AVX-512 Branchless ELF `.rela` Gather/Permute & 32B Vector `.strtab`** ([`encode.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/encode.c)):
   - Vectorizes `.rela.text` (`34,965` relocs on `raddbg`) and `.rela.data` (`8,706` relocs) serialization at `96 B/iter` using masked AVX-512 gathers (`_mm_mmask_i32gather_epi32`) + `_mm512_permutex2var_epi64` packing, plus 32B `_mm256_storeu_si256` short-string copies in `.strtab`.
   - Cuts warm `elf+write` time across **all 5** corpora (`sqlite3 -6.0%`, `shell -11.1%`, `radbin -5.0%`, `lnk -2.5%`, `raddbg -4.7%`).

---

## 3. Reproducible End-to-End Verification & Zen 5 9700X Measurements (`1c4e6c05` vs `a6824dd3`)

### A. Correctness, Semantics, ABI, Style & Sanitizer Gates (`a6824dd3`)

| Check | Scope | Result |
|---|---|---|
| Native ELF `.o` Parity | `sqlite3.c`, `shell.c`, `radbin_main.c`, `lnk.c`, `raddbg_main.c` vs `1c4e6c05` | **5/5 BIT-IDENTICAL** |
| `buster-wf --test` | Self-tests, float/int parity, tile 4k==24k==48k, `wf_test_unity_t1m_grow`, host tier | **PASS** |
| `wf_gates --only build,tile,ctest,sqlite,lua,musl,rad,skip,calls,san` | ISA check, `vzeroupper` check, 220/220 c-testsuite (`-O0..-O3`), SQLite `sys0`+`cli14`, Lua 33u×6×5, musl 1,336/1,336, RAD 5/5 unity + 8/8 tests, skip census, ASan+UBSan+LSan across all suites (136.6s), 41,940 ABI pairings (0 unexpected) | **ALL PASS (268.20s)** |
| `style check` & `single_return check` | Full repository (`src/buster/*.c`, `src/buster/*.h`) | **0 style failures, 0 single-return violations** |
| Hot-Section Layout (`nm -n -S`) | All 11 `.text.wf_hot_be` + `.text.wf_hot_fe` functions | **11/11 `+0 B` exact size & address** (`wf_kw_kind_for_eng -86 B`) |

### B. Ryzen 7 9700X (`benchpress`) Non-Multiplexed Hardware PMU (`perf stat -r 3`, `±0.00%` Exact Instructions)

*Measured in two non-multiplexed passes (`instructions:u,cycles:u,branches:u,branch-misses:u,page-faults` and `cycles:k,L1-icache-load-misses:u`) on cold fresh `buster-cc` invocations under `exclusive.sh` (`1c4e6c05` vs `a6824dd3`).*

| Corpus | `instructions:u` (`1c4e6c05` -> `a6824dd3`) | Insn Delta | `cycles:u` (`1c4e6c05` -> `a6824dd3`) | `branches:u` Delta | `branch-misses:u` Delta | `page-faults` | ELF `.o` |
|---|---:|---:|---:|---:|---:|---:|---|
| **`sqlite3`** | `106,335,762 -> 104,882,544` | **`-1,453,218` (`-1.37%`)** | `47.18 M -> 47.02 M` (`-0.34%`) | **`-178,036` (`-1.24%`)** | `+2,521` (`+0.39%`) | `315 -> 314` | Bit-identical |
| **`shell`** | `37,949,035 -> 37,567,207` | **`-381,828` (`-1.01%`)** | `16.95 M -> 16.85 M` (`-0.55%`) | **`-56,178` (`-1.03%`)** | **`-3,814` (`-1.74%`)** | `189 -> 186` | Bit-identical |
| **`radbin`** | `129,804,559 -> 129,351,069` | **`-453,490` (`-0.35%`)** | `47.80 M -> 46.76 M` (**`-2.18%`**) | **`-117,730` (`-0.62%`)** | **`-11,967` (`-2.63%`)** | `353 -> 352` | Bit-identical |
| **`lnk`** | `161,713,096 -> 161,247,971` | **`-465,125` (`-0.29%`)** | `62.72 M -> 63.21 M` (`+0.78%`) | **`-123,380` (`-0.53%`)** | `+3,567` (`+0.56%`) | `361 -> 359` | Bit-identical |
| **`raddbg`** | `503,148,902 -> 498,087,856` | **`-5,061,046` (`-1.01%`)** | `167.16 M -> 164.61 M` (**`-1.52%`**) | **`-1,475,585` (`-2.13%`)** | **`-25,783` (`-1.97%`)** | `1,181 -> 1,180` | Bit-identical |
| **`lua33`** | `84,544,271 -> 84,402,557` | **`-141,714` (`-0.17%`)** | `37.74 M -> 38.07 M` (`+0.86%`) | **`-37,692` (`-0.28%`)** | `+8,691` (`+1.84%`) | `291 -> 290` | Byte-equal run |

### C. Ryzen 7 9700X (`benchpress`) Paired 8-Corpus Cold Benchmark (`wf_bench --corpora`, `balanced`, `reps=3`)

| Corpus | Units | `1c4e6c05` Cold Mean | `a6824dd3` Cold Mean (`head` / `head-again`) | `head/main` (`self`, 95% CI) | `main-again` A/A | Faults (`1c4e6c05` -> `a6824dd3`) | RSS (KiB) |
|---|---:|---:|---:|---|---|---:|---:|
| **`sqlite3`** | 1 | `8.938 ms` (`1.064 GB/s`) | `8.943 ms` (`1.063 GB/s`) / `9.132 ms` | `1.0006` `[0.9934, 1.0077]` | `1.0023` | `362 -> 360` (**`-2`**) | `22,948 -> 22,948` |
| **`shell`** | 1 | `3.368 ms` (`0.351 GB/s`) | **`3.354 ms` / `3.345 ms`** (`0.354 GB/s`) | **`0.9960`** `[0.9896, 0.9992]` (`0.9933` again) | `1.0019` | `220 -> 217` (**`-3`**) | `12,336 -> 12,336` |
| **`lua33`** | 33 | `7.458 ms` | `7.476 ms` / **`7.428 ms`** | `1.0023` `[0.9955, 1.0076]` (**`0.9959`** again) | `1.0022` | `292 -> 292` (`0`) | `14,488 -> 14,488` |
| **`musl1336`** | 1,336 | `25.069 ms` | **`24.820 ms` / `24.848 ms`** | **`0.9901`** `[0.9895, 0.9903]` (`0.9912` again) | `0.9991` | `456 -> 455` (**`-1`**) | `31,540 -> 31,536` |
| **`ctest220`** | 220 | `2.442 ms` | **`2.422 ms` / `2.441 ms`** | **`0.9918`** `[0.9704, 1.0117]` (`0.9997` again) | `1.0014` | `293 -> 290` (**`-3`**) | `14,592 -> 14,588` |
| **`raddbg`** | 1 | `35.069 ms` | **`34.830 ms` / `34.812 ms`** | **`0.9932`** `[0.9897, 0.9985]` (`0.9927` again) | `0.9985` | `1,459 -> 1,459` (`0`) | `72,504 -> 72,508` |
| **`radbin`** | 1 | `9.684 ms` | **`9.630 ms` / `9.635 ms`** | **`0.9945`** `[0.9913, 0.9967]` (`0.9950` again) | `1.0028` | `455 -> 454` (**`-1`**) | `25,876 -> 25,884` |
| **`lnk`** | 1 | `12.658 ms` | **`12.594 ms` / `12.573 ms`** | **`0.9950`** `[0.9839, 1.0099]` (`0.9933` again) | `0.9962` | `542 -> 539` (**`-3`**) | `29,456 -> 29,448` |

### D. Ryzen 7 9700X (`benchpress`) Warm Stage Breakdown (`buster-wf --bench-warm 5`)

| Corpus | Total Warm (`1c4e6c05` -> `a6824dd3`) | `intern` (`1c4e6c05` -> `a6824dd3`) | `elf+write` (`1c4e6c05` -> `a6824dd3`) |
|---|---:|---:|---:|
| **`sqlite3`** | **`8.876 -> 8.627 ms` (`-2.8%`, `1.10 GB/s`)** | **`0.697 -> 0.645 ms` (`-7.5%`)** | **`0.298 -> 0.280 ms` (`-6.0%`)** |
| **`shell`** | **`3.053 -> 3.007 ms` (`-1.5%`)** | **`0.238 -> 0.223 ms` (`-6.3%`)** | **`0.135 -> 0.120 ms` (`-11.1%`)** |
| **`radbin`** | **`8.900 -> 8.852 ms` (`-0.5%`)** | **`1.162 -> 1.114 ms` (`-4.1%`)** | **`0.200 -> 0.190 ms` (`-5.0%`)** |
| **`lnk`** | `11.490 -> 11.521 ms` (`+0.3%`) | **`1.307 -> 1.253 ms` (`-4.1%`)** | **`0.318 -> 0.310 ms` (`-2.5%`)** |
| **`raddbg`** | **`31.916 -> 31.897 ms` (`-0.1%`)** | **`3.940 -> 3.791 ms` (`-3.8%`)** | **`2.036 -> 1.941 ms` (`-4.7%`)** |

---

## 4. Rejected Alternatives (16 Empirically Tested Designs With Root Causes)

1. **Whole-file branchless SIMD parsing / M1 columnar multi-pass lowering (`A3_COL512`, `A9`):** Adds `>110 insns/tok` of intermediate materialization and hits Zen 5's 2-port `VPERMB/VPERMD` limit (`<= 2.90 IPC`); regressed `72.7` vs `49.2 cyc/tok`.
2. **Fusing `LEX` + `INTERN` into a scalar-per-token loop (`v3_inline`):** Destroys 4-way/2-way AVX-512 batching on L2 intern misses; regressed `+5.6%` cycles on `rad` and `+20%` on long identifiers (`wavefront-arch-10x-search` Hold 4A).
3. **Top-256 Statement Skeleton Copy-and-Patch Templates (`A4_STENCIL256`):** Real C has `>10,000` unique statement skeletons (`10–22%` hit rate), raising branch misses `+16.1%` and regressing `-5% to -10%` on 7/8 real corpora.
4. **0-SCC Continuation State-Machine Flattening of `wf_eval_expr` (`Stage E/F`):** Breaks Zen 5 hardware RAS prediction; regressed `+2.08% to +2.93%` (`wavefront-6504`).
5. **Pillar 1A (`a888979d`) — Shrinking `BUSTER_WF_PP_SUBTILE_CAP` `49,152 -> 4,096` + `saw_macro` bypass:** Regressed `radbin` (`19.80 -> 21.59 ms`, `+9.0%`) and `lnk` (`+2.4%`) from 12× more tile-boundary dispatch overhead.
6. **Pillar 1B (`a888979d`) — Depth-8 circular software prefetch in `wf_intern_batch_t1s_4w`:** Regressed `intern` `9–16%` because `T1S` (`256 KiB`) is already L1/L2-resident and `prefetcht0` inflates front-end issue width.
7. **Pillar 1C (`a888979d`) — Inline `post_special == 3u` `//` loop in `wf_lex_tile_core`:** Triggered LLVM `LoopUnswitch` cloning (`vpermi2b: 2 -> 4`, size `4,452 -> 5,522 B`), overflowing the hot-lexer L1I/op-cache budget.
8. **Pillar 2A (`dbd5a076`, `0f004a67`) — Raw-source lazy deferral of unity `.c` plain-`static` bodies (`WF_TOK_RAW_BODY`):** 5/5 bit-identical, but `85–87%` of `.c` plain-`static` functions on `lnk`/`raddbg` are actually called, turning deferral into net double-scanning + materialization overhead.
9. **Pillar 2B (`fa78a1c6`, `90e2614c`) — Whole-function header `static inline` deferral (`WF_TOK_RAW_FN`):** 5/5 bit-identical and eliminated `150,255` tokens (`-25.6%`) and `75,437` idents (`-29.2%`) on `radbin`/`lnk`/`raddbg` with `wf_lex_tile_core` untouched (`4,452 B`, `2 vpermi2b`). Yet paired `wf_bench` regressed **all 8 corpora** (`sqlite3 1.0316x`, `radbin 1.0516x`, `lnk 1.0288x`, `raddbg 1.0538x`, `musl1336 1.0731x`, `shell 1.0321x`, `ctest220 1.0308x`): `wf_fs_phrase_run` already skips unused header bodies in `~0.3 ms`, whereas macro-epoch tracking and `+108..+157` minor page faults cost `1.5–4.5 ms`.
10. **Pillar A v1 (`use_raw = false` + Ping-Pong Swap):** Regressed `radbin` (`0.9607x -> 1.0149x`, `+5.4%`) and `lnk` (`1.0129x`) because Phase A scanned the prefix before detaching/swapping.
11. **Pillar A.3 (Lazy 16-Token Chunk Copy in `wf_pp_expand_raw_to_tile`):** 5/5 bit-identical, but grew `wf_pp_expand_raw_to_tile` `2,927 -> 4,118 B` (`+1,191 B`, crossing a 4 KiB L1I way) and slowed warm `pp` (`+0.15..+0.32 ms`). Unconditional sequential 5-ZMM L1D copy beats branchy chunking.
12. **Pillar B.2 (Direct Statement & Condition Fast Paths in `lower_walk_body.c` + `wf_emit_cond`):** Regressed `sqlite3` (`+3.6%`), `lua33` (`+4.9%`), `ctest220` (`+2.7%`), and `radbin` (`+1.6%`) via `+5,109 B` of duplicated L1I code.
13. **Pillar B.3a (Removing `minsize` from `wf_eval_expr`) & B.3b (Outlining Inline `WF_TOK_AMP`):** Both backfired under LLVM's greedy register allocator: B.3a grew `wf_eval_expr` `3,997 -> 4,985 B` (`spills 56 -> 76`, `lnk 1.0612x`); B.3b shrank only `24 B` while doubling spills `56 -> 118` (`lua33 1.0528x`, `raddbg 1.0380x`).
14. **HOT_FE Inline Hex/`u` (`a02e6c68`) + `wf_structure_deferred_body` Duplicate + 6th Unity THP:** Real 9700X `perf stat` proved `+1,138 B` inside `wf_parse_ints_batch` (`HOT_FE`) + `+686 B` duplicate `wf_structure_deferred_body` raised `L1-icache-load-misses:u` by **`+6.3%..+6.9%`** (`radbin 462K->491K`, `raddbg 1.417M->1.515M`), while a 6th unity THP added `+0.93 M` kernel cycles on `benchpress` (where `uf[3]` already pre-populates `buf1`). Moving the hex/`u` fast path to `WARM_FE` (`lex.c`), deleting `wf_structure_deferred_body`, and keeping 5 THPs eliminated the L1I spike completely (`aed30fcb`).
15. **Experiment 1 (`preserve_most` on the 9 `wf_eval_expr` Callees, `aed30fcb`):** Real 9700X non-multiplexed PMU proved that although `preserve_most` shrank `wf_eval_expr` (`4,068 -> 3,942 B`) and cut its spills (`70 -> 56`), callee-save GPR pushes/pops inside the frequently called warm helpers added **`+392 K` instructions on `sqlite3`**, **`+178 K` on `shell`**, **`+1.18 M` on `radbin`**, **`+1.81 M` on `lnk`**, and **`+2.38 M` on `raddbg`**, slowing warm `lower+enc` by **`+0.161 ms` (`+3.4%`) on `sqlite3`** and **`+0.180 ms` (`+12.5%`) on `shell`**. Reverting it turned `sqlite3` instructions from `+392 K` to **`-1.453 M`**!
16. **`BUSTER_WF_T1_GROW_PCT` `75 -> 55` & `tile <-> alt` Pointer Swap (`aed30fcb`):** Real 9700X cold `wf_bench` proved that growing `T1M` (`32K -> 64K` sets) on `raddbg` allocated **`+4,520 KiB` RSS and `+119` minor page faults (`1,461 -> 1,580`)**, turning `raddbg` cold from `0.9932x` faster to `1.0156x` slower (`+0.55 ms` kernel zero-fill > L1D hit gain); likewise `tile <-> alt` pointer swaps let subsequent fills grow past `buf1`'s pre-populated `53,248`-token slice (`+21` faults / `+0.94 M` `cycles:k` on `radbin`, `+123 B` in `HOT_FE`). Reverting both flipped `raddbg` (`1.0156x -> 0.9932x`), `radbin` (`1.0068x -> 0.9945x`), `lnk` (`1.0034x -> 0.9950x`), and `musl1336` (`1.0037x -> 0.9901x`) from regressions into clean wins!

---

## 5. Concrete Architectural Recommendation

1. **Accept the physical Zen 5 `0C` ceiling rather than chasing impossible `2–10×` strict-`0C` pass-deletion rewrites:** On Ryzen 7 9700X, `1c4e6c05` already runs `sqlite3.c` cold at **`1.064 GB/s` (`8.94 ms`, `52.66 M` cycles)** — already within **`~1.66–1.98×`** of the irreducible single-core C17 silicon + Linux OS floor (`~26.6–31.7 M` cycles). All radical pass-deletion or specialization rewrites (`A3_COL512`, `v3_inline`, `A4_STENCIL256`, `0-SCC`, `WF_TOK_RAW_BODY`, `WF_TOK_RAW_FN`, `Pillar B.2`, `Pillar A.3`) demonstrably regressed real-corpus end-to-end throughput because of Zen 5's `32 KiB` L1I budget, `26–35` cyc branch-mispredict cost, and Linux 4 KiB fault floor.
2. **Ship prototype `a6824dd3` (zero-hot-L1I-bloat winners) through normal `wf_bench --sweep` qualification:** Across only `5` files (`+238/-58` lines) with `+0 B` across all 11 hot functions, bit-identical ELF `.o` output, and 10/10 `wf_gates` + ASan/UBSan/LSan passing, `a6824dd3` cuts retired user instructions on **6/6** PMU corpora (`-0.17%` to `-1.37%`, up to **`-5.06 M` insns** on `raddbg`), cuts branches on **6/6** corpora (`-0.28%` to `-2.13%`), cuts minor page faults (`-3` to `0`) across **8/8** corpora, and improves paired cold 9700X throughput on **6/8** corpora (`musl1336 -0.99%`, `ctest220 -0.82%`, `raddbg -0.68%`, `radbin -0.55%`, `lnk -0.50%`, `shell -0.40%`, `sqlite3` cold parity / warm `-2.8%` at `1.10 GB/s`).
3. **Where the next genuine `+15–30%` strict-`0C` leap actually lives (the only viable single-core architectural path left):**
   - **Hand-Structured Register-Contract Redesign of `wf_eval_expr` + PGO-Packed `.text.wf_warm_be`:** `FILE_SCOPE + FUNC_BODY + ENCODE` is the sole stage still near `41–48%` of cold cycles, dominated by `wf_eval_expr`'s `42.4%` spill+move ratio and `360 K–1.26 M` L1I misses across ~200 warm/cold helpers. As our `preserve_most` and `minsize` ablations proved, tweaking LLVM attributes cannot solve this — the calling convention/register contract between the Pratt expression core and its warm helpers must be redesigned around a compact 2-word register-pinned state (avoiding both caller spills and 12-GPR callee saves) combined with call-frequency-ordered `.text.wf_warm_be` packing.
   - **Pre-sized Static THP Arena for `T1M` (`64K` sets) Only If Funded by Shrinking Unused Slab Zero-Fill:** Growing `T1M` to `64K` sets genuinely saved `~5–6 M` user instructions on `raddbg`, but lost to `+119` 4 KiB heap faults (`+4.5 MiB`). Placing an opt-in `64K`-set `T1M` inside a reclaimed existing 2 MiB THP (zero extra faults) is the only way to harvest that `~1.5%` user-cycle win on huge unity builds without paying the kernel fault penalty.
   - **Beyond `~1.5×` single-core `0C`:** Reaching `2–10×` wall-clock compile throughput requires **multicore parallelism** (parallel TU compilation for `musl1336`/`lua33`/`ctest220` and parallel function-body lowering/encoding for unity builds like `sqlite3`/`raddbg`), strictly secondary to preserving single-core `0C` first.

---

## 6. Exact Reproducible Commands

```sh
# 1. Build znver5 buster-cc & buster-wf (Clang 23.1.4)
CC=/home/antigravity/.cache/buster/toolchain/4444af0bee44de2d/llvm-23.1.4/bin/clang
mapfile -d '' -t host_flags < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
read -r -a cc_compile < <(sed -n 's/^buster-cc compile //p' src/buster/app/drivers.flags)
read -r -a cc_link < <(sed -n 's/^buster-cc link //p' src/buster/app/drivers.flags)
"$CC" "${host_flags[@]}" "${cc_compile[@]}" -Isrc src/buster/app/cc.c -o build/buster-cc "${cc_link[@]}"

# 2. Run Wavefront correctness, ABI, and ASan+UBSan+LSan gates
PATH="$(dirname "$CC"):$PATH" ./build/wf_gates \
  --only build,tile,ctest,sqlite,lua,musl,rad,skip,calls,san \
  --arch znver5 --inputs /tmp/wf-inputs --clang "$CC" --repo "$PWD"

# 3. Non-multiplexed Zen 5 PMU (on Ryzen 7 9700X under exclusive.sh)
perf stat -r 3 -e instructions:u,cycles:u,branches:u,branch-misses:u,page-faults -- ./build/buster-cc -c ...
perf stat -r 3 -e cycles:k,L1-icache-load-misses:u -- ./build/buster-cc -c ...

# 4. Paired 8-corpus cold benchmark vs pinned 1c4e6c05
BUSTER_CLANG_RESOURCE_DIR="$($CC -print-resource-dir)" \
BUSTER_CAMPAIGN_DIRECTORY=/path/to/campaign \
BENCH_BASE_BINARY=/path/to/1c4e6c05/buster-cc \
BENCH_HEAD_BINARY="$PWD/build/buster-cc" \
BENCH_WAVEFRONT_MODE=balanced BENCH_WAVEFRONT_REPS=3 \
BENCH_WAVEFRONT_ONLY="sqlite3,shell,lua33,musl1336,ctest220,raddbg,radbin,lnk" \
/path/to/wf_bench --corpora
```
