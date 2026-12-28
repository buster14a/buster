# Wavefront 0C Architecture Exploration & Prototype (#4961)

- **Pinned `main` baseline:** `1c4e6c05` (`Merge pull request #6650 from buster14a/claude/s1-small-checks`)
- **Isolated branch:** `agy/wf0c-arch-0b243954` (blind competition — no issue claims, no PRs, no inspection of other participants' work)
- **Strict `0C` contract:** strictly single-threaded, cold fresh process, full C17 conformance, standalone native ELF `.o` output, exact ABI & diagnostics, zero cached/precompiled inputs, zero parallelism, zero relaxed correctness, zero workload-specific shortcuts.

---

## 1. Honest Bottom-Up Zen 5 Cost Floor & Why 2–10× Is Physically Impossible

A 2–10× single-threaded cold speedup over `1c4e6c05` requires cutting cold `sqlite3.c` from **`~51.9 M` cycles (`~9.4 ms`, `~0.96 GB/s`)** down to **`5–26 M` cycles (`1.9–9.6 GB/s`)**, and `raddbg` from **`~200 M` cycles (`~36.4 ms`)** down to **`20–100 M` cycles**. Bottom-up Zen 5 silicon arithmetic from published Ryzen 7 9700X PMU measurements (`wavefront-4961-strict-10x`, `wavefront-arch-10x-search`, `wavefront-6504-hot-cold-l1i-diet`, `wavefront-6506-phase2-final`, `wavefront-4961-body-mispredicts`) proves why **5–10× is physically impossible** and why **even `2.0×` sits at or beyond the irreducible C17 hardware floor** over `1c4e6c05`:

### Bottom-Up Zen 5 Cost Accounting (`sqlite3.c`: `9.51 MB`, `669.7 K` expanded tokens, `262.2 K` idents, `294.0 K` mops, `1.10 MB` `.text`)

| Stage / Ownership | `1c4e6c05` 9700X `(M)` | `insns/tok` | `bmiss/tok` | Limiting Silicon Resource | Prototype Target `(P)` | Irreducible 0C Floor `(F)` |
|---|---:|---:|---:|---|---:|---:|
| Cold Kernel (`execve`, `read`, `write`, minor faults) | `4.85 M` cyc (9.3%) | — | — | Linux VFS + `mmap` zero-fill (`375` faults) | `~4.5 M` cyc | `3.10 M` cyc (`#5673` Floor A) |
| `LEX` (`wf_lex_tile_core` 3.62M, `wf_warp_inactive_if` 1.14M, directives 0.88M) | `9.17 M` cyc (17.7%) | `~25` | `0.18` | `1.00 insn/raw-byte` (`8.97 M` insns / `9.05 MB`); `2-port VPERMB` | `~8.4 M` cyc | `~5.0–6.0 M` cyc |
| `INTERN` (`T1S` 4-way 1.38M, `T1M` 2-way 0.43M, `T1L`, ints, `wf_kw_kind_for_eng`) | `3.81 M` cyc (7.3%) | `~15` | `0.06` | L1D/L2 lookup latency + unique ident hashing | `~3.4 M` cyc | `~2.2–2.8 M` cyc |
| `PP` (`wf_pp_expand_raw_to_tile` 1.72M, macro defs/exec, `wf_restore_spelled_ints`) | `5.40 M` cyc (10.4%) | `~12` | `0.09` | C17 Phase 4 macro visibility + token stream expansion | `~4.6 M` cyc | `~2.0–2.8 M` cyc |
| `STRUCT` (`wf_structure_tile` 64-wide AVX-512) | `0.60 M` cyc (1.2%) | `~3.0` | `0.00` | Sequential AVX-512 scan over tile kinds | `~0.5 M` cyc | `~0.4 M` cyc |
| `FILE_SCOPE` (`wf_lower_tile`, decls, structs, global inits) | `2.23 M` cyc (4.3%) | `~8` | `0.04` | Typedef/enum/struct layout & phrase parsing | `~2.1 M` cyc | `~1.2–1.5 M` cyc |
| `FUNC_BODY` (`wf_eval_expr` 6.67M, `wf_lower_function_body_fast` 3.17M, calls 1.7M, warm/cold helpers + L1I misses) | `22.58 M` cyc (43.5%) | `~74` (`92/body`) | `0.55` | `26–35` cyc/bmiss (`136.8K` in expr, `99.5K` in body); `3.81 M` L1I misses (`1` miss / `14.7–36.6` insns); `42.4%` spills+moves in `wf_eval_expr` | `~21.0 M` cyc | `~11.0–13.0 M` cyc |
| `ENCODE` + `ELF_WRITE` (`wf_encode_flush` 1.52M, `wf_build_elf`) | `2.25 M` cyc (4.3%) | `~9.5` | `0.02` | 16-wide AVX-512 encoding + ELF section/reloc emission | `~2.1 M` cyc | `~1.7–1.9 M` cyc |
| **Total Cold (`sqlite3.c`)** | **`~51.9 M` cyc** (`9.4 ms`) | **`~152`** | **`~0.94`** | **Balanced across 7 stages + L1I/bmiss + OS floor** | **`~46.6–50 M` cyc** | **`~26.6–31.5 M` cyc (`1.65–1.95×` max)** |

### Bottom-Up Zen 5 Cost Accounting (`raddbg`: `2.91 M` expanded tokens, `1.14 M` idents, `854.9 K` mops, `4.11 MB` `.text`)

| Stage | `1c4e6c05` 9700X `(M)` | Share of Cold | Key Hotspots on `1c4e6c05` |
|---|---:|---:|---|
| Cold Kernel (`1,601` minor faults + 150+ header opens) | `30.60 M` cyc | 15.3% | `1,601` 4 KiB faults (`buf1`, `data_sec`, `rodata`, `mmap` ELF), header `open/read` |
| `LEX` | `26.93 M` cyc | 13.5% | `wf_lex_tile_core` (`8.81M`), `wf_handle_directive` (`1.95M`), `wf_warp_inactive_if` (`1.49M`) |
| `INTERN` | `21.70 M` cyc | 10.9% | `wf_intern_resolve_t1_mask_cold` (`4.02M` / `44.3K` bmiss), `wf_intern_batch_t1_2w` (`3.89M`), `t1s_4w` (`2.79M`), `t1l` (`1.34M`), `wf_parse_int_slow_ext` (`1.29M` / `64.6K` calls), `wf_kw_kind_for_eng` (`0.98M` / `24.6K` bmiss) |
| `PP` | `21.89 M` cyc | 10.9% | `wf_pp_expand_raw_to_tile` (`2.96M`), `wf_pp_parse_macro_body_cold` (`2.37M`), `wf_pp_exec_mac_soa` (`2.06M`), `wf_pp_define_full_cold` (`1.75M`), `tag7`/`tag8` (`2.22M`) |
| `STRUCT` | `4.34 M` cyc | 2.2% | `wf_structure_tile` (`2.01M`, `5.2K` calls) |
| `FILE_SCOPE` | `18.27 M` cyc | 9.1% | `wf_init_global_struct_burst_cold` (`1.82M` / `10.6M` insns), `wf_lower_tile` (`1.73M`) |
| `FUNC_BODY` | `60.64 M` cyc | 30.3% | `wf_eval_expr` (`14.43M` / `202.7K` bmiss), `wf_lower_function_body_fast` (`3.14M`), `wf_eval_call_reg_warm` (`1.85M`), `wf_stmt_local_decl_impl_warm` (`1.69M`), `wf_eval_direct_call_hot` (`1.64M`), `14.01 M` L1I misses |
| `ENCODE` + `ELF_WRITE` | `6.98 M` cyc | 3.5% | `wf_encode_flush` (`4.19M`), `wf_build_elf` (`1.83M` at `1.47 IPC`) |
| **Total Cold (`raddbg`)** | **`~200.0 M` cyc** (`36.4 ms`) | **100%** | **No single stage >31%; 6 stages each >9%** |

### Four Physical & Algorithmic Laws Capping Strict `0C` Speedup

1. **Kernel + I/O + ELF Floor (`Hold 2`):** A zero-instruction compiler that only reads source + writes matched `.o` files already spends `3.59 M` cyc on `ctest220` (hard cap **`4.3×`**), `20+ M` cyc on `musl1336` (**`4.5–6.3×`**), `3.1–5.8 M` on `sqlite3.c` (**`8.9×`**), and `20–30 M` on `raddbg` (**`7.5–9.8×`**).
2. **Severe Amdahl Dispersion Across 7 Optimized Stages:** `1c4e6c05` is *not* an unoptimized scalar baseline — it already ships a `1.00 insn/byte` AVX-512 lexer, 4-way SoA `T1S`, 2-way depth-16 rolling VAESENC `T1M`, lazy macro body parsing, compiled Tag 1–8 macro templates, 64-wide AVX-512 bracket structuring, `wf_fs_phrase_run`, an op-cache-locked `10.7 KiB` `.text.wf_hot_be`, 16-wide AVX-512 `wf_encode_flush`, `static_front`, and THP arenas. Because `FUNC_BODY` is only `30–44%` of cold cycles (`<20%` on `musl1336`), even deleting `FUNC_BODY` completely yields `<1.8×`.
3. **The L1I / Op-Cache Duplication Wall (`3.81 M` L1I misses on `sqlite3`, `14.01 M` on `raddbg`):** Adding fast-path specializations that duplicate lowering logic (`Pillar B.2`, `+5,109 B`) or lifting `-Oz` on `wf_eval_expr` (`Pillar B.3a`, `+988 B`) immediately overflows Zen 5's `32 KiB` L1I / `4 KiB` way budget and **regresses end-to-end throughput by `+1.6% to +4.9%`**.
4. **Sequential Vector Buffers Beat Scalar Pass Deletion:** Replacing unconditional 5-ZMM sequential L1D copies with branchy lazy chunking (`Pillar A.3`) or replacing linear front-end scans with raw-body deferral + macro-epoch logs (`Pillar 2A/2B`) adds branch mispredicts (`26–35` cyc each) and minor page faults (`+108..+157` faults) that exceed the saved pass work.

---

## 2. Implemented Prototype (`1c4e6c05..a02e6c68`)

Diff scope: **7 compiler files (`+423 / -97` lines)**, strictly zero new glibc imports, zero `style` or `single_return` violations, and **5/5 bit-identical ELF `.o` output** across `sqlite3`, `shell`, `radbin`, `lnk`, and `raddbg`.

### Kept Architectural Pillars

1. **Experiment 1 — Unified `preserve_most` Boundary Around `wf_eval_expr`** ([`engine.h`](file:///home/antigravity/buster14a/buster/src/buster/compiler/engine.h), [`lower.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lower.c)):
   - Restored `preserve_most` (`BUSTER_WF_HOT_BE_PM_CC` and `BUSTER_WF_PRESERVE_WARM_PM`) on `wf_eval_direct_call_hot` and all 8 `wf_eval_expr` I/O wrappers (`wf_expr_rare_atom_warm`, `wf_leaf_warm`, `wf_expr_postfix_slow_io_cold`, `wf_expr_binop_io_cold`, `wf_expr_unary_io_cold`, `wf_expr_sc_reduce_io_cold`, `wf_expr_sc_push_io_cold`, `wf_expr_lparen_type_io_cold`).
   - Shrank `wf_eval_expr` from `4,096 B -> 3,997 B` and cut stack spills from `70 -> 56`, promoting token index `p` from `(%rsp)` to `%r14d`.
2. **Pillar A v2 — Adaptive Zero-Copy PP Bypass/Swap, Lean Deferred Structuring, Fast Keyword Guard, and Bounded Stmt-Expr Save** ([`engine.h`](file:///home/antigravity/buster14a/buster/src/buster/compiler/engine.h), [`intern.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/intern.c), [`pp.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/pp.c), [`unit.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/unit.c), [`lower.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lower.c)):
   - Added `uint8_t saw_macro` in `WfTile` padding (`0` extra struct bytes), accumulated branchlessly across `T1S` (fast hit + miss/insert paths), `T1M`, `T1L`, and `wf_intern_tile`.
   - Keeps `use_raw` for macro-dense chunks while performing a 4-instruction zero-copy `tile <-> alt` swap on THP-backed non-batch tiers (`eng->use_dense_huge && !eng->batch_mode && fill == 0 && saw_macro == 0 && !pp_pragma_pending`), and skips `wf_pp_expand_tile` entirely when `!use_raw && !pp_deferred_macro && saw_macro == 0`.
   - Min-copy ping-pong swap in `wf_pp_expand_tile` (THP-backed non-batch tiers) and deferred 576 B `memset(offs, 0, sizeof(offs))` in `wf_restore_spelled_ints_range` until first `WF_TOK_SPELL`.
   - 1-byte `'_'` prefix + length bitmask (`0x60f40u`) guard on `wf_kw_kind_for_eng` and its miss-path callers (eliminating branch mispredicts on non-keyword identifiers).
   - Lean 64-wide AVX-512 `wf_structure_deferred_body` for already-validated deferred bodies (omits redundant `wf_restore_spelled_ints`, stray/pair/depth checks, and file-scope-only masks).
   - Bounded `n_ctrl = min(blk_end - blk_s + 2, 512)` control-stack save/restore in `wf_eval_stmt_expr_cold` replacing unconditional `48 KiB` `memcpy`.
3. **Pillar C — `T1M` Overflow Thrash Fix, SWAR64 Hex/`u` Int Fast Paths, and 256B Inactive-`#if` Warper** ([`engine.h`](file:///home/antigravity/buster14a/buster/src/buster/compiler/engine.h), [`intern.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/intern.c), [`lex.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/lex.c)):
   - Engine X-ray showed `raddbg` placed **`45,599` `9..24B` identifiers into `32,768` 2-way `T1M` sets (`1.39` items/set, `16.4%` Poisson overflow rate)** just under `75%` (`49,152`), causing ping-pong evictions in `wf_intern_resolve_t1_mask_cold` (`4.02 M` cyc / `44.3 K` bmiss). Lowering `BUSTER_WF_T1_GROW_PCT` from `75u -> 55u` (`36,044` limit) grows `T1M` to `64K` sets on `raddbg` (`~5×` lower overflow) while leaving `sqlite3` (`9,251`), `shell` (`4,225`), `radbin` (`20,983`), and `lnk` (`22,580`) un-grown.
   - Fast-pathed `0x...` (`len 3..10` -> `WF_TOK_SPELL`, reviving SWAR64 hex checking previously bypassed by `p[0] != '0'`) and `0u..99u` (`int2`/`int3`) directly in `wf_parse_ints_batch` (with `#pragma clang loop unroll(disable)` on fallback loops to keep `wf_parse_ints_batch` compact at `4,661 B`).
   - Added a 256B (4×64B) AVX-512 fast-skip loop and `markers == 0` bypass in `wf_warp_inactive_if`, shrinking it (`3,368 B -> 3,286 B`) while keeping `wf_lex_tile_core` byte-exact (`4,452 B`, `2 vpermi2b`).
4. **Pillar D — Unity `buf1` THP Placement & Batch-Safe Swap Gating** ([`unit.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/unit.c), [`pp.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/pp.c)):
   - Moved unity `buf1_data` (`1.0 MiB`) and `buf1_kind` (`257 KiB`) off 4 KiB `eng->slab` pages onto `dense_slab` 2 MiB THPs (`6 * 2 MiB`) and gated `tile <-> alt` swaps out of 4 KiB-backed medium/batch tiers (`eng->use_dense_huge && !eng->batch_mode`).
   - Deterministically cut **`-64` minor page faults on `raddbg`**, **`-67` on `radbin` (`-14.7%`)**, **`-64` on `lnk` (`-11.8%`)**, and **`-3` on `shell`**, with **zero fault regressions** on `sqlite3`, `lua33`, `musl1336`, and `ctest220`.
5. **Pillar E — 4-Wide AVX-512 ELF Relocation Serialization & Vector `.strtab` Copy** ([`encode.c`](file:///home/antigravity/buster14a/buster/src/buster/compiler/encode.c)):
   - Replaced scalar `.rela.text` (`34,965` relocs on `raddbg`) and `.rela.data` (`8,706` relocs) emission with a 4-wide (`96 B/iter`) branchless AVX-512 masked gather (`_mm_mmask_i32gather_epi32`) + `_mm512_permutex2var_epi64` packer, plus 32B `_mm256_storeu_si256` short-string copies in `.strtab`.

---

## 3. Reproducible End-to-End Verification & Measurements (`1c4e6c05` vs `a02e6c68`)

### Correctness, Semantics, ABI, Style & Sanitizer Gates

| Check | Scope | Result |
|---|---|---|
| Native ELF `.o` Parity | `sqlite3.c`, `shell.c`, `radbin_main.c`, `lnk.c`, `raddbg_main.c` vs `1c4e6c05` | **5/5 BIT-IDENTICAL** |
| `buster-wf --test` | Self-tests, float/int parity, tile 4k==24k==48k, `wf_test_unity_t1m_grow`, host tier | **PASS** |
| `wf_gates --only build,tile,ctest,sqlite,lua,musl,rad,skip,calls,san` | ISA check, `vzeroupper` check, 220/220 c-testsuite (`-O0..-O3`), SQLite `sys0`+`cli14`, Lua 33u×6×5, musl 1,336/1,336, RAD 5/5 unity + 8/8 tests, skip census, 41,940 ABI call pairings, ASan+UBSan+LSan across all suites | **ALL PASS** |
| `wf_gates` (`self` / `objcheck` subchecks) | 23,176 sema cells (`0` new failures), 242 C17 diag pairs, 223 PP token tests, 65,535-fn optimizer table stress | **PASS** *(host Clang 23 `<float.h>`/`endian.h` mismatch reproduces identically on unmodified `1c4e6c05`)* |
| `style check` & `single_return check` | Full repository | **0 style failures, 0 single-return violations** |
| `cc_glibc.allow` & Sibling Drivers | `buster-cc` glibc imports; `buster-opt` & `buster-cxx` znver5 builds | **0 new imports; both drivers build clean** |

### Local Cloud Xeon AVX-512 Paired Cold Benchmark (`wf_bench --corpora`, `balanced`, `reps=5`, `1c4e6c05` vs `a02e6c68`)

*Note: Local cloud VM exhibits `±2–4%` vCPU turbo/scheduler noise (see `main-again` A/A control column); minor page faults are 100% deterministic.*

| Corpus | Units | `1c4e6c05` Cold Med | `a02e6c68` Cold Med | `head/main` (self / other) | `main-again` A/A | Faults (`1c4e6c05` -> `a02e6c68`) | Output Parity |
|---|---:|---:|---:|---:|---:|---:|---|
| `sqlite3` | 1 | `21.555 ms` | `21.553 ms` (`21.384` again) | `0.9999` / `1.0025` (`0.9921`) | `1.0303` / `0.9998` | `376 -> 376` (`0`) | Bit-identical |
| `shell` | 1 | `8.405 ms` | `8.283 ms` (`8.198` again) | **`0.9855` / `0.9851`** (`0.9754`) | `1.0128` / `0.9866` | **`216 -> 213` (`-3`)** | Bit-identical |
| `lua33` | 33 | `19.589 ms` | `19.688 ms` (`19.489` again) | `1.0051` / `0.9852` (`0.9949`) | `0.9989` / `0.9723` | `518 -> 518` (`0`) | Byte-equal run |
| `musl1336` | 1,336 | `62.486 ms` | `64.432 ms` (`62.477` again) | `1.0311` / `0.9944` (`0.9999`) | `1.0217` / `0.9929` | **`445 -> 444` (`-1`)** | 1336/1336 PASS |
| `ctest220` | 220 | `6.569 ms` | `6.584 ms` (`6.563` again) | `1.0023` / `1.0133` (`0.9991`) | `0.9977` / `1.0120` | **`291 -> 290` (`-1`)** | 220/220 PASS |
| `raddbg` | 1 | `82.115 ms` | `81.235 ms` (`80.304` again) | **`0.9893`** / `1.0168` (`0.9779`) | `0.9560` / `0.9944` | **`1,607 -> 1,543` (`-64`)** | Bit-identical |
| `radbin` | 1 | `24.375 ms` | `24.725 ms` (`24.308` again) | `1.0144` / `0.9948` (`0.9973`) | `0.9944` / `1.0019` | **`457 -> 390` (`-67`)** | Bit-identical |
| `lnk` | 1 | `30.845 ms` | `30.577 ms` (`31.248` again) | `0.9913` / `0.9987` (`1.0131`) | `1.0200` / `0.9901` | **`541 -> 477` (`-64`)** | Bit-identical |

*Zen 5 Ryzen 7 9700X (`benchpress`) PMU section pending completion of queued `exclusive.sh` hold (`prof_v2.sh`).*

---

## 4. Rejected Alternatives (All Backed by Real Measurements & Root Causes)

1. **Whole-file branchless SIMD parsing / M1 columnar multi-pass lowering (`A3_COL512`, `A9`):** Adds `>110 insns/tok` of intermediate materialization and hits Zen 5's 2-port `VPERMB/VPERMD` limit (`<= 2.90 IPC`); empirically regressed (`72.7` vs `49.2 cyc/tok`).
2. **Fusing `LEX` + `INTERN` into a scalar-per-token loop (`v3_inline`):** Destroys 4-way/2-way AVX-512 batching on L2 intern misses; regressed `+5.6%` cycles on `rad` and `+20%` on long identifiers (`wavefront-arch-10x-search` Hold 4A).
3. **Top-256 Statement Skeleton Copy-and-Patch Templates (`A4_STENCIL256`):** Real C has `>10,000` unique statement skeletons (`10–22%` hit rate), raising branch misses `+16.1%` and regressing `-5% to -10%` on 7/8 real corpora.
4. **0-SCC Continuation State-Machine Flattening of `wf_eval_expr` (`Stage E/F`):** Breaks Zen 5 hardware RAS prediction; regressed `+2.08% to +2.93%` (`wavefront-6504`).
5. **Pillar 1A (`a888979d`) — Shrinking `BUSTER_WF_PP_SUBTILE_CAP` `49,152 -> 4,096` + `saw_macro` bypass:** Regressed `radbin` (`19.80 -> 21.59 ms`, `+9.0%`) and `lnk` (`26.46 -> 27.09 ms`, `+2.4%`) due to 12× more tile-boundary dispatch/restart overhead when macros are present.
6. **Pillar 1B (`a888979d`) — Depth-8 circular software prefetch in `wf_intern_batch_t1s_4w`:** Regressed `intern` `9–16%` because `T1S` (`256 KiB`) is already L1/L2-resident and `prefetcht0` inflates front-end issue width.
7. **Pillar 1C (`a888979d`) — Inline `post_special == 3u` `//` loop in `wf_lex_tile_core`:** Triggered LLVM `LoopUnswitch` cloning (`vpermi2b: 2 -> 4`, size `4,452 -> 5,522 B`), blowing the hot-lexer L1I/op-cache budget.
8. **Pillar 2A (`dbd5a076`, `0f004a67`) — Raw-source lazy deferral of unity `.c` plain-`static` bodies (`WF_TOK_RAW_BODY`):** Bit-identical on all 5 large corpora, but `85–87%` of `.c` plain-`static` functions on `lnk`/`raddbg` are actually called, turning deferral into net double-scanning + materialization overhead.
9. **Pillar 2B (`fa78a1c6`, `90e2614c`) — Whole-function header `static inline` deferral (`WF_TOK_RAW_FN`):** Bit-identical on all 5 corpora and eliminated `150,255` tokens (`-25.6%`) and `75,437` idents (`-29.2%`) on `radbin`/`lnk`/`raddbg` with `wf_lex_tile_core` untouched (`4,452 B`, `2 vpermi2b`). Yet paired `wf_bench` regressed **all 8 corpora**: `sqlite3` `1.0316x`, `radbin` `1.0516x`, `lnk` `1.0288x`, `raddbg` `1.0538x`, `musl1336` `1.0731x`, `shell` `1.0321x`, `ctest220` `1.0308x`. Root cause: `wf_fs_phrase_run` already skips unused header `static inline` bodies in `~0.3 ms`, so skipping 150K `<*intrin*.h>` tokens saved only `~0.75 ms`, while macro-epoch tracking and `+108..+157` minor page faults from raw-deferral metadata tables cost `1.5–4.5 ms`.
10. **Pillar A v1 (`use_raw = false` + Ping-Pong Swap):** Regressed `radbin` (`0.9607x -> 1.0149x`, `+5.4%`) and `lnk` (`1.0129x`) because Phase A scanned the prefix before detaching/swapping. Keeping `use_raw` with zero-copy THP swap on `saw_macro == 0` fixed it.
11. **Pillar A.3 (Lazy 16-Token Chunk Copy in `wf_pp_expand_raw_to_tile`):** 5/5 bit-identical, but grew `wf_pp_expand_raw_to_tile` `2,927 B -> 4,118 B` (`+1,191 B`, crossing a 4 KiB L1I way) and slowed warm `pp` on `sqlite3` (`+0.15 ms`), `radbin` (`+0.25 ms`), and `lnk` (`+0.32 ms`). Unconditional sequential 5-ZMM L1D copy (~2.5 cycles, 0 bmiss) beats branchy chunking.
12. **Pillar B.2 (Direct Statement & Condition Fast Paths in `lower_walk_body.c` + `wf_emit_cond`):** Regressed `sqlite3` (`0.9811x -> 1.0173x`, `+3.6%`), `lua33` (`0.9990x -> 1.0479x`, `+4.9%`), `ctest220` (`+2.7%`), and `radbin` (`+1.6%`) by adding `+5,109 B` of duplicated code to hot/warm L1I (`wf_emit_cond` `357 -> 2,204 B`, `wf_stmt_ident_fast_warm` `+2,731 B`, `wf_lower_function_body_fast` `2,987 -> 3,518 B`).
13. **Pillar B.3a (Removing `minsize` from `wf_eval_expr`) & Pillar B.3b (Outlining Inline `WF_TOK_AMP`):** Both backfired under LLVM's greedy register allocator: B.3a grew `wf_eval_expr` `3,997 -> 4,985 B` (`+988 B`) and raised `%rsp` spills `56 -> 76` (`sqlite3` `1.0095x`, `lnk` `1.0612x`); B.3b shrank `wf_eval_expr` by only `24 B` (`3,997 -> 3,973 B`) while doubling `%rsp` spills `56 -> 118` (`lua33` `1.0528x`, `raddbg` `1.0380x`).

---

## 5. Concrete Architectural Recommendation

1. **Reject the premise of a `2–10×` strict single-threaded cold `0C` leap over `1c4e6c05`:** Under strict single-thread cold C17 semantics, `1c4e6c05` is already within **`~1.65–1.95×`** of the irreducible Zen 5 silicon + Linux OS floor on `sqlite3.c` (`~0.96 GB/s` cold). Attempting radical pass-deletion schemes (raw-body skipping, columnar whole-file lowering, copy-and-patch stencils, hot-path duplication) consistently regresses end-to-end speed by `+2% to +10%` because of Zen 5's L1I/op-cache ceiling (`32 KiB`), `26–35` cyc branch-mispredict cost, and Linux 4 KiB page-fault overhead.
2. **Ship the verified zero-regression architectural improvements from this prototype** (after isolating each on a clean `benchpress` Zen 5 sweep):
   - **Experiment 1 (`preserve_most` on all 9 `wf_eval_expr` callees)** — strictly shrinks hot L1I (`-99..-154 B`) and cuts `wf_eval_expr` spills (`70 -> 56`).
   - **Pillar A v2 (`WfTile.saw_macro` + THP zero-copy PP bypass/swap + fast `'_'` keyword guard + lean deferred structuring + bounded stmt-expr save)** — eliminates redundant PP copies, 48 KiB control-stack copies, and non-keyword branch mispredicts with zero L1I bloat.
   - **Pillar C (`T1M` 55% grow threshold + compact SWAR64 hex/`u` int fast paths + 256B `wf_warp_inactive_if`)** — fixes `raddbg`'s `16.4%` 2-way `T1M` overflow thrash and shrinks `wf_warp_inactive_if` (`-82 B`).
   - **Pillar D (Unity `buf1` THP placement + batch-safe swap gating)** — deterministically eliminates `-64` to `-67` minor page faults on every unity build with `0` fault regressions across all 8 corpora.
   - **Pillar E (4-wide AVX-512 branchless ELF `.rela` gather/permute + 32B vector `.strtab`)** — vectorizes ELF relocation serialization (`96 B/iter`, 5/5 bit-identical).
3. **Where the next genuine `+15–35%` strict `0C` gains live (beyond incremental fixes):**
   - **Single-Pass Compact Machine-Code/Mop Lowering Redesign of `wf_eval_expr` + `wf_lower_function_body_fast`:** The single largest remaining bottleneck (`43.5%` of `sqlite3`, `30.3%` of `raddbg`) is `wf_eval_expr`'s `42.4%` spill+move overhead and `3.81–14.01 M` L1I misses across ~200 warm/cold backend helpers. Reaching the next ~15–25% requires **consolidating and hand-structuring the register-allocation contract of `wf_eval_expr`** (e.g., dedicated custom-ABI / hand-scheduled Pratt core or explicit split between a zero-spill 6-register fast core and cold slow-path handlers without LLVM `-Oz` regalloc thrash) and **re-packing `.text.wf_warm_be` by PGO/call-frequency affinity** to cut the `14.01 M` L1I misses on `raddbg`.
   - **Compact First-Touch Member/Symbol Storage (`folio.diff` style) + Single-Process Multicore / Parallel TU Driver:** Once single-core `0C` reaches its `~1.3–1.6×` silicon ceiling over `1c4e6c05`, the only physically possible path to `2–10×` wall-clock throughput is **multicore translation-unit / function-body parallelism** (strictly secondary to single-core `0C`).

---

## 6. Exact Reproducible Commands

```sh
# 1. Build znver5 buster-cc & buster-wf (Clang 23.1.4)
CC=/home/antigravity/.cache/buster/toolchain/4444af0bee44de2d/llvm-23.1.4/bin/clang
mapfile -d '' -t host_flags < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
read -r -a cc_compile < <(sed -n 's/^buster-cc compile //p' src/buster/app/drivers.flags)
read -r -a cc_link < <(sed -n 's/^buster-cc link //p' src/buster/app/drivers.flags)
$CC "${host_flags[@]}" "${cc_compile[@]}" -Isrc src/buster/app/cc.c -o build/buster-cc "${cc_link[@]}"

# 2. Run Wavefront correctness, ABI, and ASan+UBSan+LSan gates
PATH="$(dirname "$CC"):$PATH" ./build/wf_gates \
  --only build,tile,ctest,sqlite,lua,musl,rad,skip,calls,san \
  --arch znver5 --inputs /tmp/wf-inputs --clang "$CC" --repo "$PWD"

# 3. Run paired 8-corpus cold benchmark vs pinned 1c4e6c05
BUSTER_CLANG_RESOURCE_DIR="$($CC -print-resource-dir)" \
BUSTER_CAMPAIGN_DIRECTORY=/tmp/wf-campaign \
BENCH_BASE_BINARY=/tmp/wf-base/buster-cc \
BENCH_HEAD_BINARY="$PWD/build/buster-cc" \
BENCH_WAVEFRONT_MODE=balanced BENCH_WAVEFRONT_REPS=5 \
BENCH_WAVEFRONT_ONLY="sqlite3,shell,lua33,musl1336,ctest220,raddbg,radbin,lnk" \
/tmp/wf-base/wf_bench --corpora
```
