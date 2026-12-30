# Wavefront 0C after #6826: state of the work

For whoever continues this. It is removed from the branch before the pull request; the lasting parts go to buster-performance.

## The end, 30 December, 03:30 UTC

**The work ends by exhaustion: the goal isn't reached.** Two rows of eight are at 1.5 or more. `61917f93` is the state that all gates run on; it contains main `ba2f255b`. Its times (`h58`, `h59`, build `vx10` = 5c84671e, from which two repairs in cold functions are missing):

| row | A, ms | B | main | this branch | 90% interval | over main |
|---|---:|---:|---:|---:|---:|---:|
| raddbg_main.c | 35.88 | 1.019 | 0.954 | **1.046** | 1.044 to 1.046 | 1.095 |
| radbin_main.c | 10.31 | 1.011 | 0.958 | **1.099** | 1.097 to 1.101 | 1.147 |
| lnk.c | 13.60 | 1.012 | 0.963 | **1.114** | 1.113 to 1.116 | 1.158 |
| sqlite3.c | 9.43 | 1.014 | 0.981 | **1.093** | 1.092 to 1.094 | 1.114 |
| shell.c | 3.68 | 1.025 | 0.992 | **1.132** | 1.131 to 1.135 | 1.143 |
| c-testsuite, 220 files, one process | 2.72 | 1.012 | 0.947 | **1.184** | 1.177 to 1.190 | 1.246 |
| Lua, 33 files, one process | 7.98 | 1.168 | 1.128 | **1.459** | 1.452 to 1.464 | 1.295 |
| musl, 1,336 files, one process | 26.35 | 1.304 | 1.252 | **1.431** | 1.422 to 1.438 | 1.151 |
| c-testsuite, one process a file | 31.22 | 1.095 | 1.044 | **1.631** | 1.628 to 1.634 | 1.561 |
| Lua, one process a file | 26.44 | 1.040 | 1.016 | **1.375** | 1.371 to 1.380 | 1.362 |
| musl, one process a file (each fourth) | 81.07 | 1.111 | 1.084 | **1.511** | 1.508 to 1.514 | 1.393 |
| geometric mean | | 1.070 | 1.025 | **1.265** | | 1.235 |

212 rounds, four placements and file copies for each build, all copied anew before each hold (`tools/fresh.sh`). `h55` was void: inputs and old builds had been swapped out, and a file that comes back that way takes one fault for each 4 KB.

What happened since the section below was written (01:20 to 03:30 UTC):

- **Four merges of main**: #6970 and #6994 (scopes of statements, full rings, growing pools), #6656 (`vector_size` in every place), #6989 (tags declared behind what is read late). Each needed something of this branch's quick readers: room in the ring between two members of a chain; one rule
  for growth, with a mapping of its own for a piece of 16 MB; the tags that a waiting body mentions; `late_proto` for a stored prototype. `tools/ringfill.py` and `tools/latetags.py` check the first and the last.
- **The planner's second reading** had four more silent faults, all with macros that stand for `,`, `)` or `(` in or behind a call that is still to be made. It stays, since without it musl's batch is 3.4% slower, musl one file each 2.7%, radbin 1.3% and lnk 0.8% (modelled). `tools/macall.py` makes all
  short texts over 14 such macros: 2.4 million, none wrong now. The build of the day before had 5.7% of a sample wrong, main 0.7%.
- The four merges cost about 0.7% of the speed; main paid the same.

## Fixed points

- **A** = `d916139e51c3dd01bd04d8f2361096fd06af9065`, main right before #6826 was merged into it (09:47 UTC on 29 December). **B** = `de36fcc4`, #6826's head. Before 12:25 UTC A was `380f326c` and B `26917b5f`, before 06:20 `46d2a75a` and `18aed4fd`.
- Objects, messages and exit codes are compared with main at `8ecc33ec` (build `mn10`, `w/tools/chkm9.sh`), which this branch contains since 20:25 UTC (`871e7c09`), with `__attribute__((overloadable))` (#6927), nested `sizeof` (#6499) and members `[0]` (#6495).
- This branch holds B, main, the workers' heads that are merged, and the lead's work. Goal: 1.5x over A on 8 of 11 rows, 3 of the 5 single files among them, and 1.25x on every other row.
- Rows: ctest220, lua33, musl1336, sqlite3, shell, raddbg, radbin, lnk (one process each), and ctest220:1, lua33:1, musl1336:1 (one process a file; `musl1336:4` compiles every fourth).

## Where we stood at 20:00 (9700X, one placement and file copy an arm: tuning runs)

`h44`, 108 rounds, 19:52 UTC. "main" is `e0ea14e5`, "now" is `03ff207c`.

| row | A ms | B over A | main over A | now over A | now over main |
|---|---:|---:|---:|---:|---:|
| ctest220 | 2.881 | 1.034 | 0.959 | 1.249 [1.222 1.278] | 1.323 |
| lua33 | 7.892 | 1.166 | 1.146 | **1.506** [1.495 1.522] | 1.311 |
| musl1336 | 26.080 | 1.296 | 1.263 | 1.472 | 1.165 |
| sqlite3 | 9.456 | 1.009 | 0.995 | 1.126 | 1.131 |
| shell | 3.630 | 1.023 | 1.012 | 1.165 | 1.149 |
| raddbg | 36.562 | 1.016 | 0.967 | 1.067 | 1.103 |
| radbin | 10.353 | 1.006 | 0.976 | 1.128 | 1.160 |
| lnk | 13.432 | 1.005 | 0.972 | 1.132 | 1.165 |
| ctest220:1 | 31.702 | 1.098 | 1.075 | **1.661** | 1.547 |
| lua33:1 | 26.260 | 1.030 | 1.023 | 1.403 | 1.371 |
| musl1336:4 | 81.919 | 1.119 | 1.105 | **1.562** | 1.416 |
| geometric mean | | 1.070 | 1.041 | **1.3005** | **1.251** |

User and kernel M cycles of `751f7fae` (`h38`): sqlite3 43.2, 3.7; shell 15.3, 2.2; raddbg 167.2, 26.5; radbin 44.1, 7.3; lnk 57.9, 8.5; lua33 26.4, 2.8; musl1336 78.5, 20.1; ctest220 9.1, 4.0; for each process
ctest220:1 0.176, 0.304; lua33:1 2.242, 0.917; musl1336:4 0.399, 0.473. The kernel's part of ctest220 swings between 3.3 and 9 M cycles from run to run, so that row's ratio is good to 3% only.

**Main itself gets slower**: from `0ec2b18b` to `cca7475a` it lost 2% on raddbg, radbin, musl's batch and the small processes, and what it added costs this branch as much. The largest part is the new walk over initializers (#6916:
`wf_init_next` and what it calls, 1.7% of raddbg), then `wf_const_val_lookup_cold` (#6942, 0.4%), `wf_check_stored_protos` and `wf_scope_of_token_cold`.

**Prices for a change** (fitted on 578 timed cells, then corrected): 0.235 cycles an instruction, 29.4 a misprediction. The fit gives an L1I miss of the model 10.5 cycles, but two changes that touch nothing else say 3 to 4: functions on 64 bytes
(predicted 2%, `h31`: nothing) and an order of the functions found by simulation (predicted 2.5 to 3.4%, `h30`: 0.5 to 1.5%). In processes with one small file the 9700X mispredicts four to five times less than the model, since each runs the
same headers through a warm predictor: count instructions there.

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
| `h26` | names, macros, declarations of the early afternoon (`f41addf6`) | 1.285 over A |
| `h27` | code prefetched at the start, 128 to 512 KB | 0.998 to 1.003: rejected |
| `h28` | conditions by `wf_if_tree` and packed words (`2c664752`) | 1.0105 over `h26`'s (ctest220:1 1.033, lua33:1 1.033, ctest220 1.027, lua33 1.011) |
| `h29` | main `3ee23462`, conditions `t9` | 0.991: main's changes cost more than the conditions bring (radbin, lnk 0.983, musl1336 0.975) |
| `h30` | functions in an order found by simulation (`tools/pin/place.c`) | 1.007 (radbin 1.015, ctest220 1.014, lnk 1.013, sqlite3 1.012, shell 1.011; musl1336:4 0.995) |
| `h31` | main `cca7475a`; and functions on 64 bytes | the merge costs 1.7%; the alignment 0.998: rejected |
| `h32` | names looked up among waiting functions, body pragmas 64 at a time (`ce42b18a`); one jump for the statement loop (`a496826e`) | level; then sqlite3 1.004, radbin 1.007, lnk 1.003, shell and raddbg 1.002, small processes 0.994 to 0.996 |
| `h33`, `h34` | constants and code in one segment, code on 64 KiB (`bf6e2e53`) | ctest220:1 1.009, lua33:1 1.007, musl1336:4 1.014, ctest220 1.007 |
| `h35` | trivial files | a program that only exits 1 K user + 85 K kernel cycles; `int x;` 24 + 187 K; `hello.c` 378 + 441 K |
| `h36` | the text's readers with prefetches 1 KB or 4 KB ahead; no start of glibc (`95ffb437`) | 0.996, 1.001 (radbin, lnk 1.004): the scan for lone carriage returns alone may gain, by crossing its page; radbin 1.011, lnk 1.007, raddbg 1.004 without the start: kept |
| `h37` | the head `751f7fae` without one part each | without waiting #defines lua33:1 0.976, musl1336:4 0.948; without the borrowed entry at a first use ctest220:1 0.987, lua33:1 0.990; with main's include search ctest220:1 0.963, lua33:1 0.977, musl1336:4 0.986; without the layout and the order ctest220:1 0.886, musl1336:4 0.907, lua33:1 0.953, ctest220 0.959, lua33 0.976, musl1336 0.978, sqlite3 0.990, radbin 0.994 |
| `h38` | the head against A, B and main | the table above |
| `h39`, `h40` | the head `28125d10` against `751f7fae` (scans over whole tables, enumerators in runs, the initializers' stack in the plan) | lua33:1 1.012, musl1336:4 1.010, shell 1.009, radbin 1.006, lua33 1.007, ctest220:1 1.006, lnk 1.004; raddbg 0.999, sqlite3 0.997, musl1336 0.996 |
| `h39`, `h40` | without one part each | without macro plans lua33 0.948, lua33:1 0.958, ctest220:1 0.984, ctest220 and shell 0.988, radbin 0.991, lnk 0.994; without the kept calls in conditions ctest220:1 0.915, lua33:1 0.940, ctest220 0.969, shell 0.978, lua33 and musl1336:4 0.989; without header items by masks lua33 0.990; without runs of enumerators lnk 0.993, radbin 0.994, raddbg 0.996 |
| `h41` | the baked tables of predefined macros (43 KB) fetched ahead, into L2, into L1, and with the destination's lines | 1.000, 1.001, 0.997: out |
| `h42` | the walk for assembler names over a column of their own; raddbg's hex text fetched ahead | raddbg 1.002, lnk 1.003: kept; 1.001: out |
| `h43` | the text checked for lone carriage returns just in front of the lexer, not as a whole before it | raddbg 1.014, ctest220 1.011, sqlite3 0.995, the others level: kept |
| `h44` | the head against A, B and main | the table above |
| `h45` | functions in an order that `wf_layout` searches for (7 to 15% fewer L1I misses in the model) | 0.9994, no row beyond 0.7%: out |
| `h46`, `h48` | the walk over initializers keeps how the last value began (`6dc95e21`; raddbg -0.8% instructions) | over four placements raddbg 1.002, musl1336 1.002, ctest220:1 and lua33:1 0.998: out |

**Where the user cycles stall** (`st1`, counters of the 9700X on `vS1`): in every row 18 to 23% of them pass with nothing retired because the oldest instruction is a load that isn't complete, and 11 to 19%
because there is no instruction at all. `ld1` sampled it by address (`profile-9700x/stalls-by-function.txt`): the waits for loads are spread like the cycles, and few of those loads come from beyond L2. They are the 4
to 14 cycles that the first loads behind a misprediction take, so there is nothing to prefetch.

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

At most four Opus sessions at once. Neon and DeepSeek could not be started: the minipc's address can't be read from here. A session may push to the branch it was started with only.

| worker | session | branch, last merged | done | now |
|---|---|---|---|---|
| macros | `session_01TiDLnuj7tQtTnGe3uRHmb2` | `wf0c-next/opus-macros` `68bc8a3e` | macro plans, waiting #defines, two merges of main, header declarations by masks, the checking build of the tables; reviews of the conditions, the memory plan, the interner; notes in `macros.md`, `demand.md` | a review of the declarations' code, the text checks and the start of a process |
| names | `session_01TiDLnuu8eR9eM4Kh6RvctA` | `wf0c-next/opus-names` `ba3846cd` | a quarter off names, the pipe's repair, text checked in front of the lexer, two of main's crashes; `breakfuzz.py` on all corpora; the initializers' step (out, `h48`) | main's search for the place of an error, for the fixes' pull request |
| declarations | `session_01TiDLnuLBznf8EZpW2xyofc` | `wf0c-next/opus-declarations` `d7424bc4` | a third off declarations; statement jump, one file's names, scans over whole tables, runs of enumerators; review of macro plans and header items | deletes what the new code made superfluous |
| series | `session_01TiDLnspv6gjuGJaPtu8b6n` | `wf0c-next/opus-series` | the search for the functions' order (out, `h45`); 17 clean commits, tried on `5d2fbb57` | the series on the final head |
| layout, lowering, memory, batches | ended, all merged | `opus-layout` `4f68356d`, `opus-lowering` `f2eaab87`, `opus-memory` `3a1353c7`, `opus-batches` `bbf41bef` | hot blocks by profile 1.02 to 1.10; lowering 4.4 to 6.8% of user cycles; faults and kernel; batches | |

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
- **The rest of the conditions** (`wf_if_tree`, `wf_if_one_defined`, `wf_pp_if_call`): what isn't a chain of `defined` goes through one operator-precedence reader over the packed words, and how the call of a macro is evaluated is kept for eight
  macros (`WfIfCall`: a text of numbers such as `__GNUC_PREREQ (4, 3)`, a query with the parameter as its operand, a name that `##` makes). A file with `<stdio.h>` alone: 1,376 K instructions before, 1,153 K now. Headers that are recorded in a
  batch use the same ways (`wf_pp_if_notes_names`), which took 3% off c-testsuite's batch. `condfuzz3.py` (random conditions against clang, with queries that are defined or undefined) and `condbatch.py` (the same in batches) check them; both find
  planted faults.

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
- **The question for a postfix operator asked of the token itself** (`->` and `.` first, or a set of six tokens in a register): the same mispredictions (23,500 on sqlite3, the most of the walk), known 4 cycles earlier, but three ways to write
  it cost the walk 9 to 13 more instructions an operand in spills: +0.3 to 0.5%.
- **An expression of one token without the walk**: 2,823 of 50,674 calls on sqlite3, 3,496 of 50,278 on lnk.
- **The names whose address is taken, 16 at once instead of 64**: a branch on their number in each declaration, +0.4 to 2.3 K mispredictions. The places of `&` made ahead for a whole tile cost headers more than bodies save.
- **`wf_const_val_lookup_cold` with a filter** (1.35 M instructions on raddbg, 0.4% of it): 5,685 look-ups, mostly for `float` values in statements with up to 16 `float` literals, find 900. A Bloom filter by value, an answer from the last micro-op and
  one from the last eight all came out level, since those values lie in r8 to r10, written by raw bytes or some places back; what is left is the decoding of raw bytes in `wf_const_reg_live_from`. At most 0.15% of one unit.
- **`(T)offsetof(S, m)` in tables** (375 on raddbg, 0.3% of it): only there. Not built.
- **Statements that asserts leave** (bound only): sqlite3.c without its 7,039 `((void)(0));` costs 1.4% fewer mispredictions, 0.8% fewer modelled cycles. Dropping them in the expansion would lose errors in structures and at file scope.
- **Unused bodies of system headers as text** (bound only, `bodies.py` with `ONLY=^/usr/`): 5,119 bodies with 694 KB are 3.0% of radbin's user cycles, 2.2% of lnk's, before the scan for their ends, which costs about half of that.
- **`codex/6506-typed-tables` at `637764a6`**: raddbg -4.3% modelled user cycles against its base, of which the table readers are 2.4% and the rest overlaps with the declarations here; radbin -1.3%, lnk -0.6%, sqlite3 -0.35%. Left to its session: 1,700 lines
  of readers for one row.
- **raddbg's copies** (`mmv.py`): 7.8 MB. 3.2 MB are 650,000 tokens carried from one tile to the next (22% of all; 0.2 to 0.35% with their second structure pass), 1.8 MB go into the mapped output, 1.3 MB are decoded hex tables.
- **The fixed cost of a file in a batch** is 1,000 to 1,800 cycles, 3% of a c-testsuite program.
- **#defines that wait in every unit**, a second try with their tables in the huge page and growing by themselves (`LATE` caps for the large plans in `tables.c`): shell +2.3% modelled, sqlite3 +3.4%, radbin +3.8%, lnk +3.2%. A note costs as much as the registration it saves, and the
  interner takes its slower way for each new name.
- **Code prefetched at the start** (`MADV_POPULATE_READ` on the image and prefetches of the first 128 to 512 KB): 0.998 to 1.003 (`h27`).
- **The counts of `cc.layout` used by the inliner too** (`-fprofile-sample-use`): 0 to 0.9% fewer instructions, 4 to 10% more L1I misses, +1.1 to 2.1% modelled.
- **Functions on 64 bytes** (`315faf01`): L1I misses -6 to -10% in the model, 0.998 on the 9700X (RAD units 1.004, small processes 0.983 to 0.993), `h31`.
- **clang's options for conditional moves, early if-conversion, select optimization, tail duplication, higher folding thresholds, `minsize` by profile, other inline thresholds, -O2**: all within 0.3% or slower in the model.
- **Unneeded text of headers** (bound only, `unneed.py`: static functions, long macros and declarations of `/usr` that nothing needs taken out by hand): functions radbin -8.0%, lnk -5.9%, raddbg -2.5%; long macros -1.9, -1.2, -0.7%; everything
  radbin -13.3%. Main reports wrong tokens, unbalanced brackets and wrong macro calls in such text, so it can't be skipped unread; reading it for that is what the header index did, and lost.
- **Superfluous parentheses** (bound: 1.5% of the tokens in SQLite, 10.9% in Lua, 65 instructions a pair): `g((a), (b))` gets other code than `g(a, b)` in main, so the walk has to see them.
- **The first meeting of a name** in a small process: 125 to 146 instructions, some 66 of them needed; the best of three versions saves 0.2 to 0.3% of a small process's instructions (`names.md`).
- **raddbg's tables through a reused buffer** instead of a mapping (bound: at most 3% of raddbg; mapping costs 1,040 cycles a page in and out): names, macros and literals point into the text, so only files that are nothing but rows could go that way.
- **A batch in stages** (all files of a group through the preprocessor, then through the lowering, then written; bound only, `w/pmu/stages.c` on instruction traces): groups of 16 files have 28% fewer L1I misses in c-testsuite's batch, 8% in musl's, 1% in Lua's.
  That is 3.0% and 1.4% of the time at 4 cycles a miss, before the system call a file that would show whether a later input is an earlier output or a pipe (2.5% and 2.1%); main opens no input before its turn since `df497fd3`.
- **raddbg's tables**: its 6.3 MB of `0x00,0x01,...` are 0.4% of the user cycles (main reads them from the text). zydis.c's 33,000 rows are 13.5%, some 510,000 fields at 38 cycles for lexer, names, macros and initializer together; a look-up by a field's text couldn't cost much less than 25. Left to `codex/6506-typed-tables`.
- **A column of the values in `const_vals`**: the look-up's scan wasn't its cost; the walk over the micro-ops behind an entry is (2,150 of a musl file's 177,000 instructions, 26 look-ups a file). At best 0.3% of musl's batch.
- **Data from beyond L2 in small processes** (`w/ship/tools/ibsa.c`: sampled loads with their data address): a Lua process makes 8,800 such loads, a musl process 3,000, a c-testsuite one 1,000. The latency of those that retire right behind their completion adds up to 141,000, 55,000 and
  18,000 cycles, 4 to 6% of the process, a third to two thirds of it for the copy of the baked macro tables. Fetching those ahead brought nothing (`h41`), as fetching code did (`h27`): what the samples show is no time that an earlier load gets back. In the raw samples the miss latency has a wrong bit now and then (4,096 or 2,048 too much).
- **raddbg's huge pages**: 16 of them at exit, each 320,000 cycles to clear there. Tighter tables could save two or three, 0.4%.
- **Headers on demand at half the price** (the macros worker, `demand.md`): what a declaration's reading, relating and mentions cost is 3.5% of Lua's batch, recording 2.3%; the declarations read by masks brought 0.6 to 1.0% in the model, no other step has 1%.
- **An order of the functions by search** (`h45`; `wf0c-next/opus-series` `3d2c1cf2`, 850 lines in `layout.c`): 14.6% fewer modelled L1I misses on sqlite3, 13.3% on Lua's batch, 12% on radbin, and 0.9994 on the 9700X. With 64-byte alignment (`h31`) and code fetched
  ahead (`h27`) that is the third change that touches only these misses and brings nothing: one that L2 answers costs next to nothing.
- **What the image touches in 64 KB windows**: ordered by how many processes use a function 8.4 windows in place of 8.9 a c-testsuite process, 12.4 in place of 13.4 a musl one; the constants 3 in place of 4 at best. 0.8% each.
- **`immintrin.h`** is 13% of radbin's user cycles, 10% of lnk's, 3.4% of raddbg's: 3.06 MB, 5,119 functions, some 3,000 macros, 18.9 M instructions, 42,000 mispredictions, about 1,100 cycles an item, spread flat over lexer (16%), names, declarations and
  #defines. An index made when the compiler is built, for the files whose content it knows, would save nearly all of it. It would be a shortcut for one version of clang's own headers, so it was left out by the task's rule.
- **The initializers' step** (`6dc95e21`, `h48`): a value that begins like the last one isn't typed again. 0.8% of raddbg's instructions, 0.2% of its time, 130 lines.
- **Fewer system calls**: a musl file alone makes 90 (7 directories, 15 misses, 18 headers, 12 lists). The second `getdents64` of each directory is needed, since file systems may return a list in parts. Nothing there is worth 1%.

## What a directive line costs (measured cycles over the lines that `kc.py` counts, at noon)

By kind, with today's code (`kinds.py`, `kline.py`; a mark costs 73 cycles a line, which is taken off here): SQLite's 11,900 directive lines are 10% of its user cycles, radbin's 16,300 13%. A `#define` costs 320 to 335 cycles, a `#if` with what it skips 1,050,
`#ifdef` 135 to 260, `#endif` 60, `#include` 1,000 to 1,300. In a small process a waiting `#define` costs 226 instructions, a `defined` alone 454, `__GNUC_PREREQ (4, 3)` 1,620.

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

## Notes of 21:00 UTC

- **`codex/6506-typed-tables`, timed** (`h49`, `637764a6` against its base `dcd5860e`, three placements): raddbg 1.024, radbin 1.003, lnk 0.995, sqlite3 1.002. So it isn't 3% either, and part of it overlaps with what is here.
- **musl's batch** reads 249 headers for 1,336 files (242 of them once), makes 7 system calls a file, and spends 59 K user and 15 K kernel cycles a file. To get from 1.47 to 1.5 it would need 1,400 cycles a file less. Not found.
- **AVX2 version**: vector operations that aren't in `isa.h` are only seen by a build with `BUSTER_HOST_ARCH=v3`; the prover of the layer (`wf_gates --only kernels`) needs an operation with an immediate in its table (`equiv_layer.c`).

## Notes of 22:10 UTC

- **Head**: `9a4336d3` has main `3204fc70` (`overloadable`, parameters with an alignment of their own), the fixes of #6976 (`41cd6fc2`), names' `45bcba20`, `6829d0c4`, `d868e747` and macros' `f64bc2bf`, `2d4a43e9`.
  The usual 16 gates passed on `be688090`. #6976 is review clear and waits for the queue.
- **`h50`** (113 rounds, head `3ea4ecbe` with a layout of its own, over A): c-testsuite one file each 1.657, musl one file each 1.553, Lua's batch 1.490, musl's batch 1.478, Lua one file each 1.398, c-testsuite's batch 1.222,
  shell 1.155, lnk 1.130, radbin 1.127, sqlite3 1.122, raddbg 1.066; geometric mean 1.294 (main `8ecc33ec`: 1.034).
- **Faults of this branch that the names session's campaign found** after all corpora and generators had passed: `h(q->m, a]);` compiled (`d868e747`); a batch whose second file defines about 1,000 macros behind a header with 300 that wait
  gave wrong values (the fix is under way there: `macro_waits`); a pointer into the table of macros kept across an expansion in the `#if` evaluator.
- **The declarations session's deletions** (`761349f9`): the first plan compiler is gone, 3,000 lines less. Trial merge in `/dev/shm/wtd` (`79e1b6a1`): corpora equal main; lnk, radbin, lua33, c-testsuite 0.2 to 0.4% fewer instructions, musl's
  batch 0.45% more. Timed next (`h51`: `vz3` against `vd1`), then reviewed by the macros session before it goes in.
- **Tried and dropped**: one rule for when a directory is listed (large units list the same ones later, after 150 more misses).
- **Next**: names' fix, the deletions if they are level, then the freeze: series on the final head, all gates, final timing, record, pull request.

## Notes of 23:00 UTC

- **Head** `ed805d24` (main `3204fc70`): the declarations session's deletions are in (`33cfac42`), the tokens of nested plans share one set of arrays, and the macros session's rule for elements that take no value (`a7ff9602`) replaced
  `45bcba20`, which refused `struct { char a[0]; } g[] = { "x" };`.
- **`h51`** (200 rounds, four placements, `vz3` = `9a4336d3` against `vd1` = the deletions on it): 0.9995 over the eleven rows; musl one file each 0.991, radbin and raddbg 0.996, c-testsuite's batch 1.012, others within 0.3%.
  **`h52`**: with the shared arrays (`vd2`) musl one file each 0.997; the frames of nested plans had reached four pages below the part of the stack that is ready at the start.
- **A plan only from a macro's second use** (tried on the deletions, nothing kept): +2.1% instructions on musl one file each, +5.4% on Lua's, +3.1% on radbin. Expanding a call token by token costs more than writing its plan and running it once.
- **Smaller tiles** (`h53`, 24, 32 and 40 K tokens in place of 48): radbin +0.5%, lnk -0.5%, shell.c, sqlite3.c and raddbg level. It is where the tables meet borders of 2 MB.
- **Campaign of the names session** (`campaign.md`): 466,000 programs with each of two builds, 135,000 conditions, 3,450 batches; seven faults, all fixed.
- **Reviews under way on `ed805d24`**: the macros session reads the one planner, the declarations session goes through every mask over token kinds, the names session runs a second round. Heavy gates run in `/dev/shm/hv3`.

## Notes of 01:20 UTC, 30 December

- **Head** `c3925504`, main `e5cb1f1a` (#6986, #6991, #6993, #6992 and the linker's #6959 since the evening). No further main is taken before the pull request. #6976 still waits for the queue.
- **Reviews by sessions that hadn't written the part** found, after everything had been clean: rows taken between the question for room and the write (`202a6e3d` signatures, `85738b07` the encoder behind `rsp`, wrong code from ten calls with seven
  arguments on), a table row as long as a tile (`246b1452`), seven kinds of wrong expansion in the one planner (`84755f27`, `c240481d`), types and keywords as values (`a1ba911f`, `df8ae5e1`, `a4d0b2a5` and the one after it), and what `main`'s new
  checks need in the quick readers after each merge (`wf_fs_record`, `wf_plain_members_warm`, `wf_params_fit_registers`). The README of the record has the table.
- **Macros** agree with clang in 957,910 random programs (`callfuzz.py`); #6635 is fixed on the way, in the general expander.
- **Command lines and surroundings** (`cmdfuzz.py`, `envcheck.py`, `sysfail.py`, `limits.py`): 36,000 lines, 57 surroundings, each system call failing once: as main, no crash.
- **`h54`** (115 rounds, four placements, `vu7` = `4adc1635`): 1.277 over A, 1.287 for the state before the reviews in the same rounds; the difference is main's new checks and one page fault a process, which `own_text` caused and which is gone again.
- **Not worth it**: the check of stored prototypes without a branch for two names (more instructions, the same mispredictions).
- **Left before the pull request**: the last random runs (macros, names, declarations), `build/wf_layout` on the final code, `/dev/shm/full.sh` (all gates, with `versions` and `objcheck` against main), series, final hold with A, B, main and head (`tools/final_table.py`),
  profile (`tools/profkind.py`), record, pull request.
