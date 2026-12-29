# Wavefront 0C after #6826: state of the work

For whoever continues this. It is removed from the branch before the pull request; the lasting parts go to buster-performance.

## Fixed points

- **A** is `main` without #6826: `46d2a75afa9e34e0e8cd4d44b35216cb227f7e3c`. **B** is #6826's head: `18aed4fda1a9c8a38e25826ccd18fd2752c1185a`.
  Another session merges `main` into #6826's branch (`claude/relaxed-einstein-ylnb4l-4961`). Don't push there; take its new head when it lands.
- This branch starts at B. Goal: 1.5x over A on 8 of 11 rows, 3 of the 5 single files among them, and 1.25x on every other row.
- Rows: ctest220, lua33, musl1336, sqlite3, shell, raddbg, radbin, lnk (one process each), and ctest220:1, lua33:1, musl1336:1 (one process a file).

## Other sessions' work to watch

| branch | what | last looked at | verdict |
|---|---|---|---|
| `codex/6506-typed-tables` (#6506, Astra; David pointed to it on 29 December) | static data tables and enumerators read in columns | `296a7dc3`, its base `1c0dde19` | objects of all 8 corpora equal its base's. Instructions, modelled cycles: raddbg 0.939, 0.967; radbin 0.984, 0.994; lnk 0.994, 1.002; sqlite3 0.999, 1.001. Don't build another reader of static tables. Take it in when it settles: worth about 3% on raddbg alone. It changes the flat-structure code that #6826 changes too. |

## Workers

At most four Opus sessions at once. Neon and DeepSeek could not be started: the minipc's address can't be read from here.

| worker | session | branch | job | result |
|---|---|---|---|---|
| Opus high | `session_01TiDLnwHe1mfFor2KSFc1xW` | `wf0c-next/opus-layout` | hot code in blocks by profile in the normal build, without BOLT; the image in at most 6 faults for a c-testsuite unit and 8 for a musl or Lua file | running |
| Opus xhigh | `session_01TiDLnvdteV7mU62cNnEV32` | `wf0c-next/opus-lowering` | 10% or more of the modelled cycles off lowering on the single files and the Lua batch | running |
| Opus xhigh | `session_01TiDLnspQqGjSjEtYF7BuB1` | `wf0c-next/opus-memory` | memory plan: at most 35 pages for units without `#include`, 5 small pages for musl and c-testsuite, 10 for Lua beside the huge page | running |

Reading of headers is the lead's.

## Where the time goes (9700X, 57 rounds, one placement each: tuning runs)

| row | A ms | B ms | B over A | BOLT's layout over B | A Mcycles user+kernel | B Mcycles user+kernel | ms for 1.5x |
|---|---:|---:|---:|---:|---|---|---:|
| ctest220 | 2.847 | 2.712 | 1.053 | 1.041 | 10.4+5.0 | 10.4+4.8 | 1.90 |
| lua33 | 7.675 | 6.386 | 1.206 | 1.025 | 38.9+3.7 | 31.9+3.5 | 5.12 |
| musl1336 | 24.926 | 18.066 | 1.385 | 1.011 | 114.9+23.1 | 78.8+21.2 | 16.6 |
| sqlite3 | 9.370 | 9.228 | 1.016 | 1.013 | 47.7+4.3 | 46.9+4.3 | 6.25 |
| shell | 3.584 | 3.495 | 1.027 | 1.014 | 17.2+2.7 | 16.7+2.7 | 2.39 |
| raddbg | 36.137 | 35.571 | 1.017 | 1.012 | 171.3+29.2 | 168.3+28.9 | 24.1 |
| radbin | 10.252 | 10.183 | 1.007 | 1.017 | 48.4+8.4 | 48.0+8.4 | 6.83 |
| lnk | 13.321 | 13.211 | 1.008 | 1.019 | 64.1+9.9 | 63.6+9.7 | 8.88 |
| ctest220:1 | 31.470 | 28.332 | 1.112 | 1.010 | 62.0+112.3 | 54.6+102.6 | 20.98 |
| lua33:1 | 26.022 | 25.018 | 1.040 | 1.028 | 97.0+47.7 | 92.7+46.1 | 17.35 |
| musl1336:4 | 79.679 | 71.120 | 1.120 | 1.022 | 186.6+255.5 | 169.6+224.5 | 53.1 |

(`musl1336:4` compiles every fourth file.) Geometric means: B over A 1.085, BOLT's block layout over B 1.019, only the order of whole functions over B 1.001.
A process that only exits takes 18.3 us, about 100,000 cycles.

- Kernel: ctest220:1 spends 72.8% there (faults 31%, 89 of them a process: 40 mmap tables, 19.5 image, 17 engine and front, 6.7 stack; exit of the address space 10%, exec, fork and wait about 16%).
  musl1336:1 59.8% (faults 20%, 58 a process, openat 9.6%, the 2 MiB fault 7.6%, exit 7.4%). lua33:1 34%. Single files 8% to 15%.
- Page costs: a 4 KiB page about 2,100 cycles by fault, 1,750 by MADV_POPULATE_WRITE, 280 more at exit; a 2 MiB page about 90,000 cycles.
- System headers' share of the modelled cycles: sqlite3 7%, raddbg 13%, lnk 19%, shell 24%, radbin 26%. `immintrin.h` alone is 16% of radbin, 12% of lnk, 5% of raddbg.
- A Lua file alone: 4.83 M instructions, 35,600 mispredicts, 75% of the user cycles before lowering. A musl file alone: 1.26 M, 8,800, 69%.
- Lowering is 50% to 61% of the single files, with a flat profile (radbin's top function has 7.5%).
- Checks for constructs that are absent (`wf_check_half_float*`, the scan of library names, inferred types, `sizeof`) cost 2% to 3.5% on the RAD units.

## Rejected or lost so far

- `90e2614c` (raw function bodies in headers, an older branch) against its base `1c4e6c05`: instructions radbin +6.2%, shell +2.1%, sqlite3 +0.6%. Its scanners over the raw text (`wf_lex_raw_fn_streak_cold` 5.1 M,
  `wf_raw_mac_seek_cold` 4.2 M, `wf_raw_skip_ws_cmt` 2.4 M, `wf_lex_skip_raw_body_avx512` 1.3 M) cost more than the 5 M they save in the lexer, interning and file scope. The implementation lost, not the mechanism:
  a second scan of the text has to go.
