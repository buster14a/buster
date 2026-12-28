# Wavefront 0C Radical Architecture Prototype (#4961)

**Pinned `main` baseline:** `1c4e6c05` (`Merge pull request #6650 from buster14a/claude/s1-small-checks`)
**Branch:** `agy/wf0c-arch-0b243954` (blind competition isolated prototype — no issue claims, no PRs).

## 1. Honest Bottom-Up Cost Floor (AMD Zen 5, Strict Single-Thread Cold `0C`)

All strict `0C` constraints hold: strictly single-threaded, cold fresh process, full C17 conformance, standalone native ELF `.o` output, zero cached/precompiled inputs, zero relaxed correctness, zero workload-specific shortcuts.

### Measured `main` Cost Profile & Irreducible Floor on `sqlite3.c` (`9.51 MB`, `687 K` post-PP tokens, `543 K` body tokens, `1.57 MB` `.o`)

Cross-referencing published Ryzen 7 9700X PMU measurements (`wavefront-5687-data-movement`, `wavefront-4961-strict-10x`, `wavefront-arch-10x-search`, `wavefront-6506-phase2`, `wavefront-5349-dense-memory`) with our pinned `1c4e6c05` local Xeon AVX-512 stage breakdown:

| Stage / Ownership | `main` 9700X `(M)` | `main` `insns/tok` | `main` `bmiss/tok` | Local Xeon `1c4e6c05` warm `(M)` | Radical Target `(P)` | Irreducible Floor `(F)` |
|---|---:|---:|---:|---:|---:|---:|
| Cold Kernel + Start + I/O + `.o` | `3.7–4.8 M` cyc | — | — | `0.45 + 0.58 ms` | `~3.5 M` cyc | `3.10 M` cyc (`#5673` Floor A) |
| `LEX` (scan + comments + `#if` warp + directives) | `9.2 M` cyc (19.8%) | ~25 | 0.18 | `4.284 ms` (21.2%) | `~5.5–6.5 M` cyc | `~4.5 M` cyc |
| `INTERN` (T1S/T1M/T1L + int parse) | `3.8 M` cyc (8.2%) | ~15 | 0.06 | `1.655 ms` (8.2%) | `~2.2–2.8 M` cyc | `~1.8 M` cyc |
| `PP` (macro expand + `alt->tile` copy + `__LINE__`) | `5.4 M` cyc (11.7%) | ~12 | 0.09 | `2.238 ms` (11.1%) | `~1.5–2.2 M` cyc | `~1.2 M` cyc |
| `STRUCT` (depth + structural masks) | `0.74 M` cyc (1.6%) | ~3.5 | 0.00 | `0.335 ms` (1.7%) | `~0.5 M` cyc | `~0.4 M` cyc |
| `FILE_SCOPE` (decls, structs, inits, defer) | `2.2 M` cyc (4.8%) | ~8 | 0.04 | (in lower) | `~1.2 M` cyc | `~0.9 M` cyc |
| `FUNC_BODY` (stmts, exprs, calls, locals) | `22.6 M` cyc (48.8%) | ~74 (92/body) | 0.55 (0.68/body) | `10.443 ms` (51.8% w/ enc) | `~10–13 M` cyc | `~8–9 M` cyc |
| `ENCODE` + `ELF_WRITE` | `2.25 M` cyc (4.9%) | ~9.5 | 0.02 | (in lower + elf) | `~1.8 M` cyc | `~1.6 M` cyc |
| **Total Cold (`sqlite3.c`)** | **`~50–51 M` cyc** (`9.0 ms`) | **`~152`** | **`~0.94`** | **`21.6 ms` cold** | **`~26–32 M` cyc (`1.6–1.9x`)** | **`~21.5–25 M` cyc (`2.0–2.3x`)** |

### Why 5–10x Is Physically Impossible Under Strict Single-Thread Cold `0C`

1. **Linux Kernel + I/O + Matched `.o` Floor**: Even a zero-instruction compiler reading the source files and writing matched-size `.o` files spends `3.59 M` cycles on `ctest220` (caps max speedup at `~4.1x`), `20.0 M` on `musl1336` without headers (`~6.9x`; `4.5–6.3x` with headers), `3.1–5.8 M` on `sqlite3.c` (`~8.9x`), and `20–25 M` on `raddbg` (`~7.5–9.5x`).
2. **Amdahl Across 6 Independent Stages**: On `sqlite3`, `FUNC_BODY` is 48.8% of warm user cycles; on `raddbg`, `37.7%`; on `radbin`, `29.5%`; on `musl1336`, `<20%`. Eliminating any single stage to zero cannot reach `2.0x`.
3. **Mandatory Byte-Scan + C17 Semantics Floor**: Pure raw byte lexing (`v3_scan`, deleting 100% of interning/PP/parsing/codegen) already takes ~1.65 ns/tok on Zen 5, and C17's 3 P-hard ordered dependences (macros across directives, typedef visibility, constant-dependent types) plus Zen 5's 2-port `VPERMB/VPERMD` limit and ~27-cycle mispredict penalty forbid pure branchless whole-file compilation.
4. **Honest Target**: Breaking into **`1.4x–2.0x+` end-to-end** on real corpora (and even larger on header/unity-heavy workloads like `radbin`, `lnk`, `raddbg` where 70–91% of function bodies are unused `static inline`/`static`!) requires attacking **ALL FOUR major user cost buckets simultaneously** — Frontend (`LEX+INTERN+PP`), File-Scope (`FILE_SCOPE` + unused bodies), Function Body (`FUNC_BODY` call/spill/eval/statement engine), and Backend/Init anomalies.

## 2. Pinned `main` (`1c4e6c05`) Local Baseline (Xeon 8581C AVX-512, `wf_bench --corpora`, 5 reps)

| Corpus | Units | Local Cold Median (`1c4e6c05`) | Faults | RSS (KB) | Warm Stage Breakdown (`buster-wf`) |
|---|---:|---:|---:|---:|---|
| `sqlite3` | 1 | `21.605 ms` (0.440 GB/s) | 368 | 23,068 | lex 4.28, intern 1.66, pp 2.24, struct 0.34, lower+enc 10.44, elf 0.58 |
| `shell` | 1 | `9.231 ms` (0.128 GB/s) | 208 | 12,352 | lex 1.61, intern 0.46, pp 0.48, struct 0.07, lower+enc 2.54, elf 0.22 |
| `lua33` | 33 | `19.298 ms` | 512 | 14,556 | file_scope 65.1% of toks, func_body 34.9% |
| `musl1336` | 1,336 | `63.788 ms` | 437 | 31,492 | header/batch dominated |
| `ctest220` | 220 | `6.713 ms` | 285 | 14,648 | startup + small units |
| `raddbg` | 1 | `82.303 ms` | 1,601 | 72,460 | lex 15.26, intern 9.25, pp 9.75, struct 2.04, lower+enc 37.36, elf 2.34 |
| `radbin` | 1 | `19.611 ms` | 449 | 26,016 | lex 5.64, intern 2.31, pp 3.45, struct 0.32, lower+enc 6.60, elf 0.31 |
| `lnk` | 1 | `24.226 ms` | 534 | 29,392 | lex 5.07, intern 2.55, pp 3.24, struct 0.31, lower+enc 10.13, elf 0.51 |

## 3. Architectural Redesign Plan (Wavefront-Direct)

### Pillar 1 — L1D-Pinned Zero-Copy Frontend (`LEX -> INTERN -> PP`)
1. **Direct-to-Tile L1D Micro-Batches (`<= 2,048`–`4,096` tokens)** instead of `49,152`-token `alt_kind/alt_data` detours: keeps both token arrays (`12–24 KiB`) and source bytes (`~15 KiB`) resident in 48 KiB L1D across `LEX -> INTERN -> PP`.
2. **Intern-Time Macro Classification & Zero-Copy PP Bypass**: Pack macro/var-macro bits into unused bits of `T1S.dk` / `T1M` / `T1L`; accumulate branchlessly during `INTERN`. Skip `PP` completely on macro-free chunks; expand 1-for-1 Tag-2/3 macros in-place with zero copy; detach only the tiny L1D tail on variable-length macros.
3. **Zero-Rescan Lexer Line Tracking**: Count newlines in-register during `LEX` and `wf_warp_inactive_if`, eliminating `wf_pp_count_newlines_avx512`'s full source re-read (`6.98 MB`, `111 K` L1 fills on `sqlite3`).
4. **Pipelined Prefetched `T1S` + Vector Hex/Suffixed Int Decoding**: Add depth-8 software prefetching to `wf_intern_batch_t1s_4w` and fast-path hex/`u`/`ull` ints to eliminate `wf_parse_int_slow_ext` (`8.1 M` insns on `raddbg`) and `wf_pp_spell_lit_value_cold` (`15.8 M` insns on `raddbg`).

### Pillar 2 — Demand-Driven Lazy File-Scope & Raw Unused Body Skipping
1. **Raw Source-Level Skipping of Unused `static inline` & Unity `static` Bodies**: In `radbin` (`6,261 / 6,867` = 91.2% unused defs) and `raddbg` (`6,212 / 8,672` = 71.6% unused defs), skip lexing/interning/PP/struct/packing of unreferenced function bodies using a 64B AVX-512 brace/directive scanner + exact versioned macro-state check so deferred bodies expand identically to C17 Phase 4 if later referenced.
2. **Demand-Driven Struct/Union Member Table & Expanded Phrase Memoization**: Avoid eagerly populating `eng->members` for unreferenced header structs and extend `lower_decl_phrase.c` across attribute-heavy declarations (`114–119 K` `__attribute__` tokens on `radbin`/`raddbg`).

### Pillar 3 — Register-Resident Zero-Spill `FUNC_BODY` & Direct Statement/Call Lowering
1. **Eliminate the `wf_eval_stmt_expr_cold` 24 KiB Control-Stack Copy**: Use `walk_base` stacking (`0 B` copied instead of `22.7 M` loads/stores on `raddbg`).
2. **Direct Statement-Level Dispatch for Calls, Member Stores, Compound Assigns, and Simple `if` Conditions**: Bypass `wf_eval_expr`'s 6-push frame + Pratt stack on `fn(...)`, `p->f = x`, `x += y`, `x++`, `if (x == 0)`, `if (!x)`.
3. **Inline Micro-Load/Widen & Remove `minsize`/Spill Tax on `wf_eval_expr`**: Inline the 3-insn `wf_emit_load_warm` / `wf_load_widen_warm` fast paths (eliminating `~60 K` out-of-line calls and `103 K` pushes on `sqlite3`) and eliminate hot-loop stack spills in `wf_eval_expr`.
4. **Compact Fast-Type / Action Representation for `WfVal`**: Consolidate rare-type checks into a single fast-path bitmask to slash binary-op and assignment instruction counts.

### Pillar 4 — Vectorized Global Struct Init & Dense Output
- Accelerate `wf_init_global_struct_burst_cold` (`16.7 M` insns on `raddbg`) and verify `ELF_WRITE` efficiency.

## 4. Rejected Alternatives (Backed by Existing & Local Evidence)
- **Whole-file branchless SIMD parsing / M1 columnar multi-pass lowering (`A3_COL512`, `A9`)**: Adds `>110 insns/tok` of intermediate materialization and hits Zen 5's 2-port permute wall (`<= 2.90 IPC`); empirically regressed (`72.7` vs `49.2 cyc/tok` in M1).
- **Fusing `LEX` + `INTERN` into one scalar-per-token loop (`v3_inline`)**: Destroys AVX-512 batching on L2 intern misses; regressed `+5.6%` cycles on `rad` and `+20%` on long identifiers (`wavefront-arch-10x-search` Hold 4A).
- **Top-256 Statement Skeleton Copy-and-Patch Templates (`A4_STENCIL256`)**: Real C has `>10,000` unique skeletons (`10–22%` hit rate), increasing branch misses `+16.1%` and regressing `-5% to -10%` on 7/8 real corpora.
- **0-SCC Continuation State-Machine Flattening of `wf_eval_expr` (`Stage E/F`)**: Breaks Zen 5 hardware RAS prediction and adds `+2.08% to +2.93%` cycles (`wavefront-6504`).
- **Narrow/Masked Token Stores (`#5221`) / Smaller Mop Ring (`#5241`)**: Full-width sequential L1/L2 stores already beat guarded/narrow stores on Zen 5.
- **Pillar 1A (`a888979d`) — Shrinking `BUSTER_WF_PP_SUBTILE_CAP` `49152 -> 4096` + `saw_macro` PP bypass**: Regressed `radbin` (`19.80 -> 21.59 ms`) and `lnk` (`26.46 -> 27.09 ms`) due to 12× more tile-boundary dispatch/restart overhead when macros are present; `wf_pp_expand_tile` already scans 64 tok/cycle in-place and patches Tag 2/3 macros with zero literal copies.
- **Pillar 1B (`a888979d`) — Depth-8 circular software prefetch in `wf_intern_batch_t1s_4w`**: Regressed `intern` `9–16%` because T1S (`256 KiB`) is already L1/L2-resident and extra `prefetcht0` instructions inflate front-end issue/uop count.
- **Pillar 1C (`a888979d`) — Inline `post_special == 3u` `//` comment loop in `wf_lex_tile_core`**: Triggered LLVM `LoopUnswitch` cloning (`vpermi2b: 2 -> 4`, code size `4,452 -> 5,522 B`), blowing hot-lexer L1I/op-cache budget.
- **Pillar 2A (`dbd5a076`, `0f004a67`) — Raw-source lazy deferral of unity `.c` plain-`static` bodies (`WF_TOK_RAW_BODY`)**: On unity builds (`lnk`, `raddbg`), `85–87%` of `.c` plain-`static` functions are called, turning deferral into net double-scanning + materialization overhead despite bit-identical output.
- **Pillar 2B (`fa78a1c6`, `90e2614c`) — Whole-function header `static inline` deferral (`WF_TOK_RAW_FN`)**: Achieved 100% bit-identical ELF `.o` parity across all 5 large corpora and eliminated `150,255` tokens (`-25.6%`) and `75,437` idents (`-29.2%`) on `radbin`/`lnk`/`raddbg` with `wf_lex_tile_core` untouched (`4,452 B`, `vpermi2b: 2`). Yet paired interleaved `wf_bench` regressed every corpus: `sqlite3` `1.0316x` (`21.435 -> 22.113 ms`), `radbin` `1.0516x` (`24.540 -> 25.807 ms`), `lnk` `1.0288x` (`32.802 -> 33.746 ms`), `raddbg` `1.0538x` (`84.124 -> 88.646 ms`), `musl1336` `1.0731x`, `shell` `1.0321x`, `ctest220` `1.0308x`. Root cause: `wf_fs_phrase_run` (`lower_decl_phrase.c`) already skips unused header `static inline` declarations in `~0.3 ms`, so skipping 150K `<*intrin*.h>` tokens saved only `~0.75 ms` across `intern+pp+struct` (`0.00 ms` in `lower+enc`), while per-`#define` epoch/brace tracking and `+108..+157` extra minor page faults from raw-deferral tables (`raw_mac_birth`, `raw_mac_hdr_safe`, `raw_bodies`, `raw_mat_*`) cost `1.5–4.5 ms`.
- **Pillar A v1 (`use_raw = false` with Ping-Pong Swap)**: Unconditionally lexing into `tile->kind` and swapping on variable-length macros regressed macro-heavy `radbin` (`0.9607x -> 1.0149x`, `+5.4%`) and `lnk` (`1.0129x`) because Phase A scanned the prefix before detaching/copying it; keeping `use_raw` with zero-copy `tile <-> alt` swap on `fill == 0 && saw_macro == 0` eliminated the regression completely.
- **Pillar B.2 — Direct Statement & Condition Lowering Fast Paths (`wf_emit_cond` + `wf_stmt_ident_fast_warm` + direct `fn(...)` statement call in `lower_walk_body.c`)**: Regressed `sqlite3` (`0.9811x -> 1.0173x`, `+3.6%`), `lua33` (`0.9990x -> 1.0479x`, `+4.9%`), `ctest220` (`0.9756x -> 1.0025x`, `+2.7%`), and `radbin` (`1.0001x -> 1.0164x`, `+1.6%`). Symbol measurements proved why: duplicating lowering logic bloated `wf_emit_cond` (`357 B -> 2,204 B`), added `wf_stmt_ident_fast_warm` (`2,731 B`), and grew `wf_lower_function_body_fast` (`2,987 B -> 3,518 B`) — `+5,109 B` of duplicated code in hot/warm L1I plus extra unpredictable branches in `wf_lower_function_body_fast`. Confirms the L1I/op-cache duplication law: speedup in `FUNC_BODY` must come from shrinking/de-spilling the ONE unified lowering core, never duplicating it.


