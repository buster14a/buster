# Wavefront 0C after #6826: state of the work

For whoever continues this. It is removed from the branch before the pull request; the lasting parts go to buster-performance.

## Fixed points

- **A** = `d916139e51c3dd01bd04d8f2361096fd06af9065`, main right before #6826 was merged into it (09:47 UTC on 29 December). **B** = `de36fcc4`, #6826's head. Before 12:25 UTC A was `380f326c` and B `26917b5f`, before 06:20 `46d2a75a` and `18aed4fd`.
- Objects, messages and exit codes are compared with main at `36f4fd39` (build `mn3`), which this branch contains; since then main's `0ec2b18b` is in, which only moves code.
- This branch holds B, main, the workers' heads that are merged, and the lead's work. Goal: 1.5x over A on 8 of 11 rows, 3 of the 5 single files among them, and 1.25x on every other row.
- Rows: ctest220, lua33, musl1336, sqlite3, shell, raddbg, radbin, lnk (one process each), and ctest220:1, lua33:1, musl1336:1 (one process a file; `musl1336:4` compiles every fourth).

## Where we stand (9700X, one placement and file copy an arm: tuning runs)

`h24`, 100 rounds, 14:02 UTC. "now" is `d789d96b` (all workers' branches).

| row | A ms | main over A | now over A | now over main |
|---|---:|---:|---:|---:|
| ctest220 | 2.906 | 1.009 | 1.220 | 1.187 |
| lua33 | 7.934 | 1.169 | 1.497 | 1.268 |
| musl1336 | 26.122 | 1.321 | **1.524** | 1.158 |
| sqlite3 | 9.500 | 1.010 | 1.126 | 1.115 |
| shell | 3.634 | 1.021 | 1.146 | 1.123 |
| raddbg | 36.674 | 0.983 | 1.080 | 1.098 |
| radbin | 10.382 | 0.983 | 1.133 | 1.147 |
| lnk | 13.530 | 0.989 | 1.142 | 1.155 |
| ctest220:1 | 31.696 | 1.092 | **1.565** | 1.435 |
| lua33:1 | 26.396 | 1.031 | 1.351 | 1.309 |
| musl1336:4 | 81.816 | 1.119 | **1.549** | 1.381 |
| geometric mean | | 1.062 | 1.290 | 1.213 |

User and kernel M cycles, now: raddbg 164+26, radbin 44+7, lnk 58+8, sqlite3 43+4, shell 15+2, ctest220 9.6+3.6, lua33 27+2.8, musl1336 77+19, ctest220:1 45+68, lua33:1 80+31, musl1336:4 143+157.

The holds, each against the build before it (geometric mean over the 11 rows and what stands out):

| hold | change | result |
|---|---|---|
| `h11` | skip and comment search with four blocks at once | 0.992 to 0.999: taken out |
| `h12`, `h13` | include search by what a miss and a list cost (`wf_pp_note_dir_miss_cold`) | ctest220:1 1.040, musl1336:4 1.024, lua33:1 1.020 |
| `h13` | a filter of all names met for waiting #defines | level (lua33:1 +0.6%); kept, since a build without it asks three tables |
| `h13` | `#if` by the shape of its text, on hardware this time | 0.9998: stays out |
| `h14` | the memory worker's `35648a49` and options compared by their second character | ctest220:1 1.020, musl1336:4 1.026, lnk 1.013, radbin 1.014 |
| `h15` | the next #define's place from the newlines alone | musl1336:4 1.008 |
| `h16` | macro plans (`97ec4cca`) | lua33 1.118, lua33:1 1.046, radbin 1.029, lnk 1.023; musl1336 0.976 until `522758a4` |
| `h18`, `h20` | main `816ee566`, `522758a4`, memory `f065e162` | 1.2495, then 1.264 over A |
| `h19` | limits for mapping headers | 256 KB: lnk 1.009, radbin 1.006, raddbg 0.996; never: 0.994. Stays |
| `h21` | a directive line from one vector with one jump (`2c0925bd`) | **0.990, slower in every row** (0.979 to 0.997): taken out |
| `h22` | declarations `686018f3` and memory `3a1353c7`, with that loop still in | 1.013 (lua33 1.029, musl1336 1.022, lnk 1.018) |
| `h23` | the same without the loop and with cheap carriage returns (`dd67790e`) | 1.020 over the start of `h21` (radbin 1.033, lnk 1.033, lua33 1.028, raddbg 1.025) |
| `h24` | names `6e20d50c` | 1.009 (musl1336:4 1.033, lua33:1 1.023, raddbg 1.013, radbin, lnk, shell 1.010) |

**Main became slower by itself**: raddbg 1.021 to 0.983 over A, radbin and lnk by 2%, between `816ee566` and `36f4fd39`. The cause is #6858 (lone carriage returns): the RAD files end each line with CR LF, so each of them got one more pass, a lexer core of its own that is
compiled as cold code, a second count of its lines, and the slow way for each directive line. `dd67790e` makes it cheap: one core whose table of classes goes by the text's state, a scan of 256 bytes at a time without branches, one count, the fast ways for directive lines again.

**Where the user cycles stall** (`st1`, counters of the 9700X on `vS1`): in every row 18 to 23% of them pass with nothing retired because the oldest instruction is a load that isn't complete, and 11 to 19%
because there is no instruction at all. The model has no such cost. `ld1` sampled it by address (`profile-9700x/stalls-by-function.txt`): the waits for loads are spread like the cycles, and few of those loads come from beyond L2. They are the 4
to 14 cycles that the first loads behind a misprediction take, so there is nothing to prefetch. raddbg is the exception: the model (0.19 cycles an instruction, 43 a misprediction) explains 135 of its 164 M user cycles, 96% of sqlite3.c's and
88 to 90% of radbin's and lnk's. The rest is spread too: the lexer 3.2 M, the encoder 1.8 M, the interner 3 M, copies and hex tables 2.4 M.

User cycles by kind of work (build `m2L` = `5fcffdb5`, priced at 0.19 an instruction and 43 a mispredict, which fits the 9700X; `cats.py`):

| % of user cycles | shell | sqlite3 | radbin | lnk | raddbg | lua33:1 | musl:1 | ctest:1 | ctest220 | lua33 |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| Mcycles counted | 13.71 | 40.66 | 39.48 | 52.21 | 133.1 | 28.0 (12 files) | 13.1 (24) | 13.5 (44) | 7.65 | 25.64 |
| skip untaken groups | 4.6 | 3.4 | 2.5 | 2.0 | 1.3 | 8.3 | 5.8 | 7.9 | 3.7 | 1.8 |
| #if value | 3.0 | 1.5 | 1.7 | 1.3 | 0.7 | 11.6 | 9.0 | 17.5 | 5.6 | 2.2 |
| #define/#undef | 7.0 | 4.8 | 10.9 | 8.4 | 6.5 | 20.3 | 21.3 | 14.5 | 7.0 | 12.8 |
| #include, files | 0.9 | 0.3 | 1.2 | 0.9 | 0.5 | 3.0 | 3.9 | 3.0 | 2.1 | 1.3 |
| directive lines | 6.1 | 3.7 | 4.0 | 3.1 | 2.4 | 11.4 | 8.3 | 11.0 | 4.6 | 3.0 |
| lexer | 9.3 | 8.7 | 8.2 | 7.2 | 9.0 | 5.0 | 3.7 | 5.5 | 5.0 | 3.8 |
| names | 7.5 | 7.5 | 11.6 | 10.4 | 12.7 | 11.4 | 14.9 | 11.9 | 5.8 | 4.5 |
| macro use | 6.6 | 7.5 | 14.2 | 12.0 | 12.3 | 8.2 | 7.0 | 8.9 | 14.3 | 16.4 |
| file scope | 10.3 | 10.6 | 14.8 | 15.7 | 16.1 | 8.6 | 11.2 | 9.1 | 16.1 | 11.8 |
| encode, object | 2.9 | 3.2 | 1.9 | 2.3 | 2.6 | 0.7 | 1.1 | 1.7 | 2.9 | 1.7 |
| bodies | 37.6 | 45.3 | 23.1 | 30.3 | 29.4 | 8.0 | 5.2 | 2.9 | 16.1 | 25.3 |

## Other sessions' work to watch

| branch | what | last looked at | verdict |
|---|---|---|---|
| `codex/6506-typed-tables` (#6506, Astra; David pointed to it on 29 December) | static data tables and enumerators read in columns | `296a7dc3`, its base `1c0dde19` | objects of all 8 corpora equal its base's. Instructions, modelled cycles: raddbg 0.939, 0.967; radbin 0.984, 0.994; lnk 0.994, 1.002; sqlite3 0.999, 1.001. Don't build another reader of static tables. Take it in when it settles: worth about 3% on raddbg alone. It changes the flat-structure code that #6826 changes too. |

## Workers

At most four Opus sessions at once. Neon and DeepSeek could not be started: the minipc's address can't be read from here.

| worker | session | branch | job | result |
|---|---|---|---|---|
| Opus high | `session_01TiDLnwHe1mfFor2KSFc1xW` | `wf0c-next/opus-layout` `4f68356d` | hot code in blocks by profile, without BOLT | done, merged: 1.02 to 1.10 (see `h8`). The counts are made again after merges and at the very end (`src/buster/tools/dev/layout.c`). |
| Opus xhigh | `session_01TiDLnvdteV7mU62cNnEV32` | `wf0c-next/opus-lowering` `f2eaab87` | lowering | done, merged: 4.4 to 6.8% of all user cycles of the single files against B. 68% of its remaining mispredictions ask which token comes next. |
| Opus xhigh | `session_01TiDLnspQqGjSjEtYF7BuB1` | `wf0c-next/opus-memory` `3a1353c7` | memory plan, faults, kernel | done, merged, archived. `buster-cc` has 344 MB of untouched .bss now: accepted by the lead, to be named in the pull request. Two faults of `b3177bdb` (a batch of large files 40 times slower, `--wf-pipe` wrong) are gone since `82dda32c`; don't take a state in between. |
| Opus xhigh | `session_01TiDLnuj7tQtTnGe3uRHmb2` | `wf0c-next/opus-macros` `2d35430e` | macro costs | merged. Its notes are in `macros.md`. Runs on: a fix for main (`#define J K(`), a review of the lead's lex.c, waiting #defines and growing tables. |
| Opus xhigh | `session_01TiDLnuu8eR9eM4Kh6RvctA` | `wf0c-next/opus-names` `6e20d50c` | a third off names | merged: 24 to 28% fewer cycles on names in the model. Runs on: fuzzers and the remaining gates on `d789d96b`, `names.md`. |
| Opus xhigh | `session_01TiDLnuLBznf8EZpW2xyofc` | `wf0c-next/opus-declarations` `efbdd83f` | a third off declarations | merged. Runs on: arguments of direct calls from masks, the smallest version; dropped below 1.003 on sqlite3. |
| Opus xhigh | `session_01TiDLnsG1BJ7rUZh9je6Tny` | `wf0c-next/opus-batches` `a0fa54af` | batches | done; `bbf41bef` merged. Don't take `b7f89265` without `bbf41bef`. |

Reading of headers and directives is the lead's.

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

## What the lead has built

- **Plain names** (`f909481d`): a name that is no odd one of 16 takes a short path in the interner. With the field order: 1.0075 over B (`h5`, 92 rounds, geometric mean of seven rows).
- **Conditions from packed words** (`wf_if_short`): `#if` with groups, calls, queries, sums, `?:` and splices up to 320 bytes, the words and operators packed to one string by compress. The first form was worth 1.0075 more
  (shell 1.021, musl one process a file 1.029); the general form takes 2.4% more of a Lua file's modelled user cycles, 1.6% of musl's, 0.9% of shell.c's.
  220,000 random conditions against B (`iffuzz.py`): the only differences are B's mistakes, see below.
- **#defines that wait for their names** (`wf_late_define`), in a process that compiles one small file only.

## B's mistakes that are gone here (for the pull request)

- `#if !!2 == 2` was true and `#if !1 + 1` false: a `!` was applied to the comparison or the sum. clang agrees with the new results.
- A header that starts with a string literal crashed if its text was the first in the mapping behind the static front (`wf_str_lit_prefix` read the byte before it). The memory plan has no such place. No corpus file does it; musl's `iconv.c` did with 30 KiB more of tables.

## Rejected or lost so far

- **#defines that wait in every unit** (`ld2`): shell.c +0.6 to 1.0% instructions and 2.3% slower, sqlite3 2.4%, radbin 1.9%. A large unit uses too many of them, and the tables cost 46 to 165 page faults. In small files they lost
  time too (lua33:1 0.994 of B) until their tables stood in the huge page: 20 pages more at 2,100 cycles.
- **One loop that decodes a whole directive line from one block** (`647a0870`, and `w/dir2.py`): one jump instead of three branches took 10% off its mispredicts, but the decode is 124 instructions a line and its jump hangs on a chain of
  some 50 cycles, against 2 bytes and a short switch before. Modelled cycles +0.3 to 1% on shell.c, +2.3% on Lua. Its general lesson: choose by a few early bytes, compute masks only for the kind that needs them. What stayed is the loop over
  comments between directives.
- **A skip of untaken groups with one product for the word and no comparisons** (`a340d84e`, kept since it is shorter): the mispredicts only moved, about two for each conditional line in the text.
- **Events inside a lexer window without a restart** (counted, not built): 10,000 of SQLite's 27,000 comments and strings close in their window, but the masks for that cost all 60,000 windows 28 instructions; raddbg has 337,000 windows with
  49,000 events. No gain above 0.5%.
- **Earlier loads for branches** (measured with instruction-based samples on the 9700X): a mispredicted branch waits 17 cycles from dispatch to completion on average, 12 to 13 in the expression walk, against some 7 at least. Only the lexer (34),
  the macro expansion (36) and the skip (23) wait longer. Instruction TLB misses are 0.4% of the fetches at 11 cycles: huge pages for the code would bring nothing. L1I misses are 5 to 6.5% of the fetches at 15 cycles.
- `90e2614c` (raw function bodies in headers, an older branch) against its base `1c4e6c05`: instructions radbin +6.2%, shell +2.1%, sqlite3 +0.6%. Its scanners over the raw text (`wf_lex_raw_fn_streak_cold` 5.1 M,
  `wf_raw_mac_seek_cold` 4.2 M, `wf_raw_skip_ws_cmt` 2.4 M, `wf_lex_skip_raw_body_avx512` 1.3 M) cost more than the 5 M they save in the lexer, interning and file scope. The implementation lost, not the mechanism:
  a second scan of the text has to go.
- **Headers as an index** (the first architecture; `eaf921d8`, then `4bbfa7fd`; patches in the record). The declarations of a system header wait as text and are read when something names them. Objects were equal, but it was slower: `v1` radbin +12%
  instructions over the build without it, shell +6%, Lua +9%, c-testsuite +14%; `v2` (heads and tails remembered by their text, `__MATHCALL` calls by their form) shell 0.998 of B's instructions and 1.009 of its mispredictions, sqlite3 0.976 and
  0.980, radbin 1.023 and 1.080. Units need more of their headers than I had estimated (radbin 379 of 6,069 items, shell 179 of 639), and a check of a name costs as much as interning it (28 to 35 instructions against 45). A free index
  would bring 1.5% on shell.c, 0.6% on sqlite3.c, 7.8% on radbin and 2.5 to 3.2% on a Lua file (`bound.py`). I had estimated 20% from units that only include headers. Measure a bound on the real unit first.
- **Unused functions stay text** (bound only, `bodies.py`): 56% of radbin's body tokens, 44% of lnk's and 21% of raddbg's belong to static functions that nothing calls. Without those bodies the units cost 6.7%, 4.6% and 2.5% fewer user
  cycles, before a scan that finds each body's end and a proof that its macro calls are valid. A plain body token costs only about 6 cycles in the front end. Not built.
- **`#if` by the shape of its text with truth tables** (`rejected/if-truth-tables.patch.xz`): conditions that only ask `defined` looked their shape up and indexed a truth table. The mispredictions moved to other places: lua33:1 +0.5%, c-testsuite +0.9%.
- **Gathers for names**: i32gather_epi64 of eight costs 6.95 cycles, eight loads with inserts 3.97; classifying a name with gathers 12.9 cycles against 6.3 one by one.
- **Cold blocks split off by an explicit list** (`bblayout.py`, clang's `-fbasic-block-sections=list=`): code packed by how many small processes use it would take 6.8 windows of 64 KiB a musl file where it takes 11.8 (`bbsim.py`). With two
  tiers of blocks it took 13.9 in place of 9.3 faults, and sqlite3 got 1.2% more instructions for the jumps. clang's own `-fsplit-machine-functions` made it worse, too.
- **Line columns for directives, or directives over tokens** (designed in detail, not built): a decode with all carries costs about 130 operations for 64 bytes, as much as the loop needs for each line now, and comments' ends would mispredict as
  before. The estimate shrank from 13% to 3 or 4% of a Lua file.
- **A call's six values loaded as they were stored** (`h12`): level. The samples behind it were mispredictions of the loop in front of the call.
- **Other tile sizes** (`ti2`: 32 K, 48 K and 64 K tokens): user cycles within 0.5% on sqlite3, shell, raddbg and radbin.
- **Reading large headers instead of mapping them**: raddbg maps 27 MB in 47 files at 1,040 cycles a page, in and out. Reading costs about the same: the page's descriptor misses the cache either way, and the copy needs memory that has to
  be cleared. Below 256 KB the mapping itself costs more than it saves (`h19` times three limits).
- **Small pages instead of the 2 MB page in .bss** for small processes: a musl file touches 184 small pages there, a Lua file 272, three times the price of the large one. c-testsuite's small files touch 29 and don't take it.
- **A lexer that masks comments and strings out** instead of stopping at them: 20 instructions more for each 64 bytes, against 0.8 mispredictions and 100 instructions for each comment: +0.8% on sqlite3 at best, and slower on raddbg.
- **A directive line from one vector, with one jump on its kind** (`2c0925bd`, taken out by `dec524d0`), the second try of `647a0870`'s idea: 21% fewer mispredictions in `wf_handle_directive` on shell.c, a third more instructions, modelled 0.1 to 0.5% faster,
  and 0.3 to 2.1% slower on the 9700X in every row (`h21`). The jump waits for a chain of a permute, a test, mask moves, two counts and a product. Predicting better doesn't pay if each remaining miss is found 20 cycles later.
- **The skip's look back for comments without branches** (`sk1`, `sk2`: 64 or 128 bytes in front of a `#` at once): 2.2% fewer mispredictions in Lua files, 2.1% more instructions. Modelled -0.5% on Lua files, 0 on shell.c, +0.9% on musl files, whose
  skipped text has hardly any comments. **Its levels counted without branches** (`sk3`): -0.15%, +0.15%, -0.16%.
- **Each function at the start of a cache line** (`315faf01`, `h31`): 6 to 10% fewer L1I misses in the model, expected 1.2 to 2.2% in every row, 0.998 on average on the 9700X. So an L1I miss of the model is worth 3 to 4 cycles, not 10.5.
- **Functions compiled for size by their profile** (88 or 150 with more L1I misses than instructions, by `-forceattrs-csv-path`): `minsize` +0.4 to 0.7%, `optsize` level. Other inline thresholds, `-O2`, no tail duplication, aligned loops: level or worse;
  `-fno-unroll-loops` -0.16% in the model. `preserve_none` on one function at a time (`ccs.py`): only `wf_eval_expr` gains, 0.05 to 0.15% of the instructions.
- **One question for the start of an operand** (replayed on branch traces, `replay/operand.cpp`): one jump by the token and the next one saves 7,100 mispredictions of 469,000 on sqlite3, 5,700 on lnk, 11,800 on raddbg; with what stands behind the operand in the
  class, too, 9,700, 7,600 and 14,400. That is what the token stream says, however early its class is made.
- **Asking which statement it is behind its expression** (replay): 2,400 fewer on sqlite3, 1,600 more on lnk, since the walk over the expression then doesn't know it. An edited trace has to have the same branches on each path: with a branch
  that only one kind takes left in, the replay had said 24,000.
- **`else` as one more target of the statement's jump**: 1,600 fewer mispredictions and 280,000 more instructions on sqlite3. **Half floats asked for only in types that may hold one**: -0.2% instructions, +0.7% mispredictions on the RAD units.
- **Statements that asserts leave** (bound only): sqlite3.c without its 7,039 `((void)(0));` costs 1.4% fewer mispredictions, 0.8% fewer modelled cycles. Dropping them in the expansion would lose errors in structures and at file scope.
- **Unused bodies of system headers as text** (bound only, `bodies.py` with `ONLY=^/usr/`): 5,119 bodies with 694 KB are 3.0% of radbin's user cycles, 2.2% of lnk's, before the scan for their ends, which costs about half of that.
- **`codex/6506-typed-tables` at `637764a6`**: raddbg -4.3% modelled user cycles against its base, of which the table readers are 2.4% and the rest overlaps with the declarations here; radbin -1.3%, lnk -0.6%, sqlite3 -0.35%. Left to its session: 1,700 lines
  of readers for one row.
- **raddbg's copies** (`mmv.py`): 7.8 MB. 3.2 MB are 650,000 tokens carried from one tile to the next (22% of all; 0.2 to 0.35% with their second structure pass), 1.8 MB go into the mapped output, 1.3 MB are decoded hex tables.
- **The fixed cost of a file in a batch** is 1,000 to 1,800 cycles, 3% of a c-testsuite program.

## What a directive line costs (measured cycles over the lines that `kc.py` counts)

| unit | lines handled | #defines that wait | skipped groups (bytes) | cycles a line, all directive functions |
|---|---:|---:|---:|---:|
| a musl file | 713 | 672 | 312 (29 K) | 131 |
| a Lua file | 2,501 | 1,092 | 487 (147 K) | 236 |
| a c-testsuite file | 277 | 86 | 62 (12 K) | 200 |
| shell.c | 7,092 | 0 | 1,249 (968 K) | 360 |
| sqlite3.c | 11,855 | 0 | 2,557 (3.6 M) | 370 |
| radbin | 16,259 | 0 | 1,893 (981 K) | 360 |
| lnk | 16,699 | 0 | 2,019 (1.1 M) | 323 |
| raddbg | 31,158 | 0 | 2,704 (1.9 M) | 337 |

At musl's price shell.c would take 10% less time, sqlite3.c and radbin 6 to 7%, lnk 5.6%, raddbg 4%. A worker for this starts when the memory worker is done.
