# Wavefront: what makes a compile fast

The start-up, tile, header and batch paths behind the compile speed, with what each one measured. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Single-threaded throughput

The normal drivers select the SIMD paths automatically. The lexer packs runs of complete,
comma-terminated hex and decimal byte values and retains the count for unsized arrays.
The decimal decoder checks 60 bytes with four bytes of lookahead, marks the span of each
valid value and compresses the values up to the first uncovered byte. It leaves octal,
suffixes, expressions and values above 255 to the normal token path. Other decimal runs of
one to five digits use the lexer offsets directly. Small flat records use field masks and
shifts to form one output word. For large
single-TU and unity compiles targeting regular `tmpfs` files, the file drivers reserve a
`MAP_SHARED` output window (`MAP_POPULATE` when reusing an existing file `>= 64 KiB`,
chunked `MADV_POPULATE_WRITE` when extending or creating fresh unity objects) so `.text`
and ELF tail tables emit straight into the destination file without an anonymous output
buffer or `write()` copy; batches, dense initializers, non-`tmpfs` filesystems, `/dev/null`,
FIFOs and `-o -` fall back to the slab path (which passes large `.rodata`, `.data` and
`.tdata` sections straight to `writev`). Stores through the mapping leave the file's mtime alone, so when the object keeps its size (no
`ftruncate`) the driver sets its times with `utimensat(fd, NULL, NULL, 0)`; otherwise make, ninja and
`buster-ld --daemon` would take the rewritten object for the old one (#5399). The in-memory driver keeps a
contiguous ELF image.

Header text that lies in 4 KiB pages is mapped ahead of its reads, 64 KiB at a time (`MADV_POPULATE_WRITE`,
`wf_vfs_arena_alloc_cold`); a page that faults inside the kernel's copy costs about four times as much. That is
text past the first 2 MiB of a file with headers (below, 16 KiB at a time) and a batch's text past its ELF scratch. Before that shared page, when every such unit's header text lay in 4 KiB pages, mapping
ahead took 2.7%, 2.3% and 1.8% off Lua's `lstrlib.c`, `lapi.c` and `lvm.c` alone on the 9700X, 1.2% off
c-testsuite's 220 units one process each and 1.1% off Lua's 33-unit batch
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-lazy-static-2026-12-16)).

For normal C, the lexer uses two byte lookups and a mask test for two-character operators.
The preprocessor slides a padded 64-token window to the next macro and resumes just after
the consumed arguments. During template expansion it extracts the kind of 16 tokens at once,
compresses identifier and keyword positions, and copies unmodified spans in bulk.
The call parser filters separators by both parenthesis and brace depth and compresses the
argument boundaries in one vector for calls with fewer than 64 interior tokens.

The engine's tables, how large each starts for an input and where it lies are in one place,
[`compiler/tables.c`](../../src/buster/compiler/tables.c): `BUSTER_WF_TABLES` and `BUSTER_WF_COLUMNS` describe them, and `BUSTER_WF_CAPS`
has a column for each `WfPlan`. `wf_plan_of` chooses the plan: one for a file without an `#include` and one for a file with headers, both
for files of less than 64 KiB, two for large files, two for unity units (one for those of 56 files or more), two for batches (one for those of 256 files
or more), and one for the rest. `wf_grow_cold` in
[`compiler/memory.c`](../../src/buster/compiler/memory.c) makes any table larger, and `wf_tile_grow_cold` the tile, also in the middle of
an expansion: what a macro makes goes into the spill buffer only once the tile is as long as in every other unit.

A process that `buster-cc` starts for one file of the first two plans maps nothing. A page of 4 KiB costs about 2,100 cycles by a fault and
1,750 with `MADV_POPULATE_WRITE` on the 9700X, and a huge page about 90,000, as much as 43 small ones (#4961). So the first 2 MiB of
`WfStaticFront` hold all that such a unit writes to, side by side: the compile's stack, the main file's text, the tables, then the headers'
text and what has outgrown its first place, in the order in which they are needed, and the engine. With headers they are one huge page:

| Small pages a process, with an empty environment | before | now |
|---|---:|---:|
| c-testsuite, 157 files without an `#include` | 69.0 | 30.2 |
| c-testsuite, 63 files with headers | 34.9 | 5.2 |
| musl, 1,336 files | 35.7 | 5.0 |
| Lua, 33 files | 113.0 | 7.8 |

| Huge and small pages of a larger compile | before | now |
|---|---:|---:|
| `sqlite3.c` | 5 + 167 | 3 + 102 |
| `shell.c` | 4 + 146 | 3 + 51 |
| `radbin_main.c` | 9 + 312 | 8 + 132 |
| `lnk.c` | 10 + 380 | 8 + 138 |
| `raddbg_main.c` | 17 + 569 | 16 + 346 |
| batch of c-testsuite, 220 files | 6 + 240 | 3 + 87 |
| batch of Lua, 33 files | 6 + 297 | 4 + 60 |
| batch of musl, 1,336 files | 6 + 1,031 | 6 + 175 |

These are what `/proc/PID/smaps` says when a process that has compiled everything exits. Check that it has: a compile that stops with an
error touches less.

What keeps it that way:

- **The engine's fields stand by how much of them a unit writes** (the comments in `WfEngine`). A new small field goes to the small ones,
  never behind an array. The engine lies across the end of the 2 MiB, with the arrays that few units need outside.
- **A table starts as large as nine in ten such files need,** and grows by half. Its columns move, so an address into one may not be kept
  across anything that can add to the table; an entry's number stays valid.
- **What two stages need at different times has one place:** the depths of braces and parentheses that of the tokens' lengths and raw kinds,
  the interner's queues and `wf_build_elf`'s lists that of the micro-ops, a finished object that of the tile, `.rodata` the page into which
  the first page of the file was read.
- **What is rarely large starts small on the stack,** as the macro expander's buffers, and starts again where there is room for everything.
- **The object stays where it starts** while its text surely fits. A micro-op may take nine bytes and mostly takes four, so the encoder goes
  as far as there is room for nine each, and then looks again (`wf_encode_go_on_cold`).
- **What doesn't fit goes on behind the engine,** and after 160 KiB there in huge pages (`wf_front_past_cold`).

The same engine compiles the text again to find the place of an error (`wf_diag_compile`), so nothing here may assume that a process
compiles one text once. `buster-opt` and the in-memory driver use the first two plans too, with a mapping in place of the static front.

The other plans have the same order in huge pages: the stack, the engine and the hash tables of names in the front's first 2 MiB, then one
region at the start of the header area with every other table, the tile and the raw tokens, and the headers' text behind it in the same huge
page. A batch has the first 96 KiB of each object, a large one 160 KiB, at the end of these pages, which header text skips. The tables start with a
little more than units of that kind use, and grow into the memory of the header text. A table that grows past 1 MiB gets room for 8 MiB at
once: what it doesn't touch costs nothing in huge pages, and each copy takes new ones. In a batch a table doubles, and the headers' text never
starts again in front of a table that grew (`vfs_floor`).
**`-DBUSTER_WF_CHECK_TABLES=1`** (`wf_gates`' ASan+UBSan and MSan drivers have it) looks for the two mistakes that growing tables invite. Every table that
can grow and the tile start as small as a small unit's and grow by a sixteenth, large ones by a quarter, so that they move often. What they leave is overwritten, so a pointer that is
kept across a move reads garbage. And 64 bytes behind each column may not be written: the process ends with the table's number if they were, at the
table's next move or at the end of the unit. `values/nested_room.c` has a record whose members went past the end, over the types of the unit's arrays: room
was asked for once for eight members, and one of them was a record whose own members were read only then. The texts and plans of macros and the signatures of
functions keep their old place, as who holds one while others are made reads on there; nothing changes them.
Two pairs of stages share memory in a small unit: the raw tokens' data and the stack of the constants' evaluator, and the interner's queues and the
micro-ops. That build fills it with garbage where the first one's time ends, so a third user shows (`values/many_waiting.c`).
With `--wf-pipe` every table and the tile have their full size before the two threads start, and only the front end's thread takes memory
there. These layouts work with ordinary pages when huge pages are unavailable.

On the 9700X, cold paired `wf_bench --pair` after-itself ratios for head against base read
0.986 on `<stdio.h>` + `main`, 0.970 on a 16.5 KiB included unit and 0.964 on a 49.5 KiB
one; the seven full corpora read 0.994 to 1.002. `wf_driver --test`'s
`wf_test_medium_compact_growth` forces every compact cap past its initial value and grows all
twelve tables under the ASan+UBSan gate (#5349; [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5349-medium-tables-2026-12-21)).
A medium unit enters `--wf-pipe` only after all table promotions (including the 8 MiB string pool) succeed;
a failed promotion keeps the compact pool and falls back to the serial path.

Against `b4465d4dd` on a Ryzen 7 9700X, fresh processes creating new tmpfs objects gained
3.9% throughput on Lua, 4.3% on c-testsuite and 1.1% on musl in one invocation per project.
SQLite and the largest RAD unit stayed within 1% of baseline. Two generated tables of
1,048,576 decimal values reached 2.37× and 1.88× baseline throughput. Those runs had
resident inputs and used 25 interleaved pairs at each of three link pads.

Starting a fresh compiler for each source increased throughput by 6.7% on Lua, 2.4% on
c-testsuite and 2.6% on musl. With one invocation per project and cold private copies of
the compiler and inputs, the gains were 3.0%, 0.7% and 0.6% respectively. The cold-file
check used 13 pairs at one link pad and verified zero resident file pages with `mincore`
before each launch. System headers and filesystem metadata could remain cached.

On the 9700X, against `05b17d7e`, the static driver took 1.884 ms for 10,001,428 bytes
of mixed tables (5.31 GB/s, previously 3.799 ms) and 9.823 ms for 9,507,037 bytes of
`sqlite3.c` (0.968 GB/s, previously 9.955 ms). These are medians of the medians at
three code placements, each with 25 interleaved pairs in fresh processes. Inputs were
in the page cache and objects went to tmpfs. For comparisons use the same source mix.
On SQLite the function bodies alone took 24.8 million user cycles in the warm stage
profile. The entire 5 GB/s budget at 5.3 GHz is about 10.1 million cycles.

The brace and parenthesis depths of a tile come from one scan of 64 tokens (`wf_scan_depths`), which also
gives the depths the next 64 start with. It adds one to each token's step, so a close, any other token and
an open count 0, 1 and 2 and no byte can borrow or carry. A multiplication by `0x0101010101010101` then sums
each group of eight, a second one sums the groups, and subtracting each token's position takes the ones out
again. A full block takes 104 instructions instead of 140. On the 9700X the eight corpora gained 0.24%
with equal weights. The three RAD units gained 0.4% to 0.5% on average and were faster at every placement,
the other five were within 0.25% either way, and the slowest of 64 comparisons read 1.0044
([record](https://github.com/buster14a/buster-performance/tree/1870b5d297006b67a9305855d3314c39ec30199d/docs/measurements/wavefront-byte-depths-followup-2026-12-26)).

## Start-up: a compile ends before glibc starts (#4961)

A process that compiles one small unit spends most of its cycles starting and faulting pages in. On the 9700X, a
static program with no libc that only exits costs 0.029 M cycles and 1 page fault, a static glibc program that only
returns 0.168 M and 26, and `buster-cc` on `int x;` cost 0.385 M and 117; a first-touch page fault there is
about 2,100 cycles.

- **Own entry.** The kernel enters `wf_cc_start` (`src/buster/app/cc_start.c`), which moves the stack pointer
  256 KiB down and runs the driver. An ordinary compile ends in `exit_group` having run none of glibc.
- **The CPU is asked first** ([#5672](https://github.com/buster14a/buster/issues/5672)). The first C that runs,
  `wf_cc_start_c` (and `main` in a link without `-Wl,-e,wf_cc_start`), is baseline x86-64 on general registers
  (`BUSTER_HOST_BASELINE`, `src/buster/cpu.h`). It reads CPUID leaves 1, 7 and 0x80000001 and XCR0
  and selects the engine's version: the Zen 5 version where the CPU and the OS have `isa.h`'s features (Zen 4
  and Intel's AVX-512 CPUs from Ice Lake on too, since the version is built with those features and no others), the
  x86-64-v3 version otherwise. A build holds the Zen 5 version
  alone until #5672's later steps, so an x86-64-v3 CPU, or an OS or hypervisor that hides AVX-512's state, gets
  `buster-cc: error: this build has no x86-64-v3 version yet ...` and exit status 1, and anything older a line
  that names what buster needs; neither reaches the engine's code or SIGILL. `--host-tier=zen5` or `--host-tier=v3`
  **as the first argument** forces a version (refused where the CPU doesn't run it or the build doesn't hold it) and
  is dropped before the driver reads its options; anywhere else it is an unsupported option. Static `buster-ld` enters
  at `buster_ld_entry`, which does the same before glibc starts (an amd64v3 libc's startup would itself need
  instructions an older CPU lacks); a link without that entry checks in `main`. `wf_gates`' build gate disassembles
  each static driver's `.text.buster_host_start` and `main`, and the linked `buster-ld`'s entry, `main` and
  `cpu.h` functions, and fails on a vector or mask register, a
  general-register instruction newer than baseline, or a call of the unit's AVX-512 `memcpy` family. It also assembles
  each linked executable's disassembly again with GNU `as` and `-march=` those features alone, and fails on an
  instruction `as` refuses outside glibc's and libgcc's own functions, which ask the CPU themselves (#5827). Where
  `qemu-x86_64` is installed it then runs the three linked executables under `-cpu Haswell` and `-cpu Nehalem`,
  which have no AVX-512 and where QEMU raises SIGILL at any AVX-512 instruction: each must print its case's refusal
  and exit 1 (without QEMU the gate prints a note that it didn't, unless `--require-qemu` makes the missing emulator
  a failure). The hosted `w1` item passes `--require-qemu`; the 9700X jobs run the Zen 5 version natively and don't
  need QEMU. `buster-wf --test` checks the selection over
  CPUID values frozen from the 9700X and a cloud container with each needed bit cleared in turn, and this CPU's
  against the compiler runtime's CPU model; the `driver` fixtures check the option.
  - **The engine's code doesn't move for it.** The check's code is in its own section after the unit's, `main`
    stays in `.text` at its size, and the engine starts on the entry's own aligned stack, not under the check's
    frame, so every other function of the unit keeps its address. On the 9700X the check is about 100 user
    instructions a process: `int x;` reads 0.998 to 1.007 of main's user cycles at three placements (a second copy
    of main's binary 1.000 to 1.003), with the same page faults (65) and kernel cycles; `#include <stdio.h>` 0.997
    to 1.006 (the copy 0.990 to 1.004); `sqlite3.c` 0.998 to 1.000 in `wf_bench --pair` (the copy 0.998 to 1.003).
    Two earlier forms, with `main` in the start section (which moved `memcpy` and what follows it 32 bytes) or the
    engine called under the check's frame, read up to 1.6% more user cycles on `#include <stdio.h>` at one
    placement and less at another
    ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/host-tier-start-check-5672-2026-12-21)).
- **glibc starts late and in place.** The first call of a gated glibc function saves the compile's callee-saved
  registers and stack pointer and jumps to crt1's `_start` with the kernel's stack pointer, as the kernel would
  have. glibc initialises (4.7 KiB of stack with glibc 2.39), calls `main`, and `main` returns into the saved
  compile, which carries on. Diagnostics, the allocator and threads work as before. `__DATE__` and `__TIME__` read the clock and
  `/etc/localtime` themselves (`wf_os_local_time`), and need glibc only where `TZ` is set or the zone's table doesn't say it.
- **Raw system calls.** `os.h` gives the engine and every driver inline `syscall` wrappers under
  glibc's names (function-like macros: `open`, `read`, `mmap`, `madvise`, `fstat`, ...). They return what glibc's
  do (-1 for an error) and do not set `errno`; the engine never read it. Under Clang's static analyzer,
  MemorySanitizer and ThreadSanitizer (`BUSTER_WF_LIBC_SYSCALLS`), which can't see what an inline `syscall` wrote,
  they call glibc's wrappers instead; every other build's code is unchanged (#5465).
- **The gate.** `snprintf`, `fprintf`, `fwrite`, `strtoul`, `time`, `localtime_r`, `clock_gettime`,
  `malloc`, `realloc`, `free`, `pthread_create` and `pthread_join` are macros that call `wf_libc_need()` first.
  **A new glibc function needs a line in `os.h`**: before glibc has started there is no thread
  pointer, and glibc's string functions are unrelocated IFUNCs. `wf_gates`' build gate and the `Clang Static
  Analyzer` job fail when `nm -u` of the driver's object names anything outside `src/buster/app/cc_glibc.allow`.
- **Memory and string functions.** `app/cc_start.c` defines `memcpy`, `memmove`, `memset`, `memcmp`, `bcmp`,
  `strlen`, `memchr`, `strchr`, `strrchr`, `strcmp`, `strncmp` and `strstr` for the static driver, in AVX-512, since
  the compiler emits calls to the first four by name. `buster-wf` and the sanitizer build keep glibc's.
- **What no longer needs glibc.** Include paths and `-D` lines are joined with `wf_str_put`, not `snprintf`. A
  decimal floating constant whose digits make an integer below 2^53 with a power of ten within 10^22 is one exact
  IEEE operation (`wf_parse_short_double`, equal to `strtod` on 20 million random constants); the rest go to
  `wf_real_parse` ([#6274](https://github.com/buster14a/buster/issues/6274)), in integer code: 60 to 500 ns each, where
  glibc's `strtod` takes 45 to 190 ns once glibc has started. A constant with an `l`/`L` suffix has its 80-bit x87 value in the
  floating literal pool's significand and separate sign/exponent word (`f64_ld_hi`), and has type `long double`.
  The overflow array for prototypes of nine parameters or more is a 256 KiB reservation, all a signature's 16-bit
  offset can address, and a unit past it fails instead of reading the wrong types.
- **Fewer pages.** The baked macro tables are copied in when a tile first names a macro
  (`wf_pp_materialize_for_tile_cold`). `WfEngine`'s large inline arrays follow its scalars, which were spread
  between them over 150 KiB. The source is mapped with `MADV_POPULATE_WRITE` before its read and before its copy.
- **Header descriptors.** A process that compiles one unit leaves its header descriptors for the kernel to close at
  exit (`wf_hdr_fd_done`), up to half its descriptor limit and 2,048, unless the limit is under 512: on top of the
  table below, c-testsuite's 220 units and 67 of musl's 0.9% fewer cycles each, a unit with `<stdio.h>` alone 1.7%,
  and RAD's `radbin_main.c`, `lnk.c` and `raddbg_main.c` 0.43 M, 0.34 M and 0.45 M fewer kernel cycles.
- **The object file.** It is written over what the file holds and cut with `ftruncate` only if the file was longer
  (one `fstat` asks): `ftruncate` to a file's own size still walks its pages. musl's 1,336-unit batch 2.2% fewer
  cycles (kernel 25.81 M to 23.29 M), Lua's batch 0.9%.

Of c-testsuite's 220 units none starts glibc, of Lua's 34 one (`lmathlib.c`, a 37-digit constant), of musl's 1,336
units 141 (hexadecimal and long decimal constants in `src/math`).

Cold, user plus kernel cycles in millions, mean of three code placements, 15 runs each, 9700X; the two one-line
units at one placement, 500 runs
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-start-2026-12-16)):

| Input | before | after | |
| --- | --- | --- | --- |
| c-testsuite, 220 units, one process each | 260.28 | 215.95 | -17.0% |
| musl, 67 units, one process each | 113.10 | 101.27 | -10.5% |
| `int x;` (page faults 117 to 65) | 0.385 | 0.213 | -44.7% |
| `#include <stdio.h>` (144 to 108) | 1.521 | 1.324 | -13.0% |
| Lua `lstrlib.c`, `lapi.c`, `lvm.c` alone | 5.586, 5.449, 10.704 | 5.308, 5.146, 10.397 | -5.0%, -5.6%, -2.9% |
| `sqlite3.c` | 46.87 | 46.78 | -0.2% |
| RAD `raddbg_main.c`, `radbin_main.c`, `lnk.c` | 186.60, 55.62, 69.67 | 186.31, 55.44, 69.58 | -0.2%, -0.3%, -0.1% |
| Lua's 33-unit batch, musl's 1,336-unit batch | 51.15, 156.69 | 50.80, 156.10 | -0.7%, -0.4% |

Objects are byte-identical to the previous driver's on 1,657 units, and `wf_gates` passes 9 of 9.

Merged with `main` at `61b855bf` (#5210's shared huge page and vector paths), against that `main`: c-testsuite's
220 units one process each 257.52 to 212.75 (-17.4%), 67 of musl's units 111.36 to 99.18 (-10.9%), Lua's
`lstrlib.c`, `lapi.c` and `lvm.c` alone -6.3%, -6.2% and -3.6%, `sqlite3.c` -0.5%, `shell.c` -1.0%, musl's batch
154.12 to 150.91 (-2.1%), Lua's batch -1.2%; with the unity change below, `radbin_main.c` -6.9% and `lnk.c` -5.2%.

## Unity units: a static function is emitted once something names it (#4961)

A unity unit is one whose text has three `#include "x.c"` lines within its first 64 KiB (`wf_unit_is_unity`,
decided once a unit at its first lowered tile, from the unit's own text alone, so every driver, tile target and batch
decides alike). There a plain `static` function is kept back like a `static inline` one in any unit, and emitted
at the unit's end only if something named it. clang and gcc leave such functions out at `-O0` too; wavefront
compiled them all.

- **What is kept back:** a `static` function that nothing has named when its definition is lowered
  (`wf_flush_queued_fns`). One that earlier code already named is lowered where it stands, and so is one marked
  `used`, `constructor` or `destructor`. `used` on a declaration apart from the definition, and on a `static inline`
  function in any unit, names the function at the unit's end: `link_log` has its
  mark, so no number of them is too many (#6580).
- **The store (#5487):** in unity units, `wf_inl_store_body_packed_cold` stores each deferred body contiguously
  inside `eng->inl_data` (`BUSTER_WF_INL_DATA_PACKED`) as `[kind bytes][0..3 B align][VPCOMPRESSD payload dwords]`,
  compressing out zero-payload `tile->data` dwords (only token kinds `< 16` or `>= 142` carry a payload, ~30% of
  unity tokens) and leaving `eng->inl_kind` untouched. When a body is lowered (`wf_emit_referenced_inlines_cold`),
  `wf_inl_expand_data_cold` expands it into the tile's L1/L2-hot `own_kind`/`own_data` under the `#pragma pack` of
  its definition. Definitions are walked from the last one down, since a unity unit's callers follow their callees:
  `raddbg_main.c` takes six passes that way and ten upward. The next named body's packed bytes are prefetched one
  body ahead (`wf_inl_prefetch_body`). On the 9700X this shrinks unity deferred-store RSS by 6 MiB on `raddbg_main.c`
  (5 to 2 huge pages) and 4 MiB on `lnk.c` and `radbin_main.c` (3 to 1 huge page).
- **Other units** keep their packed store and the copy into the tile. Aligned bodies cost musl's batch 0.6% when
  they were measured, while its units still copied those tables from a pool.
- **Measured** on the 9700X against `b4465d4d`, cold `buster-cc`, user plus kernel cycles, mean of three code
  placements with 21 runs each ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-lazy-static-2026-12-16)):

  | RAD unit | functions emitted | `.text` bytes | cycles (millions) | user cycles |
  | --- | --- | --- | --- | --- |
  | `radbin_main.c` | 1,686 to 662 | 2,069,385 to 1,372,247 | 60.40 to 55.60 (-7.9%) | -11.5% |
  | `metagen_main.c` | 944 to 299 | 728,041 to 481,097 | 33.98 to 32.02 (-5.8%) | -9.6% |
  | `lnk.c` | 2,614 to 1,720 | 2,734,517 to 2,038,330 | 74.34 to 70.23 (-5.5%) | -8.4% |
  | `raddbg_server_main.c` | 1,039 to 462 | 846,928 to 603,686 | 39.18 to 37.66 (-3.9%) | -7.5% |
  | `raddbg_main.c` | 3,477 to 2,515 | 6,659,483 to 5,803,140 | 188.08 to 186.89 (-0.6%) | -2.5% |

  Paired wall time (`wf_bench --pair`'s per-round median before #5266, three placements): `radbin_main.c` 0.904 to
  0.907 of the base's, `lnk.c` 0.926 to 0.934, `raddbg_main.c` 0.986 to 0.994. `raddbg_main.c` keeps 1.72 million
  tokens back and lowers 81% of them at its end, so the store's round trip (8.6 MB written, read back from memory,
  and 3.0 million kernel cycles to map it) takes most of what its 962 unlowered functions save; `radbin_main.c`
  lowers 59% of the 0.65 million it keeps.
- **Other corpora compile to the same objects** (1,651 of 1,657 compared objects are byte-identical; the five RAD
  units and the new fixture differ). They retire 0.05% to 0.25% more instructions (the scan of the unit's first
  64 KiB and the queue's test). `sqlite3.c`, `shell.c` and a Lua unit alone measured within 0.2%; Lua's and musl's
  batches read 0.5% and 0.6% slower as the mean of three placements, each build's best placement matching the
  base's, and the same binary without the scan read the same.
- **Fixture:** `src/samples/compiler/values/unity.c` ([the code fixtures](wavefront-fixtures-code.md)).

## Names get their numbers 64 at a time

Each name in the text becomes an identifier's number and a kind: a plain name, a keyword or a macro. That is `compiler/intern.c`, and it took 8 to 19%
of the modelled cycles of a single file. Which name comes next can't be predicted, so no branch depends on it but on the rare ways, and since a
table's line that no cache has costs more than everything else, many look-ups are under way at once.

`wf_intern_tile` takes the tokens in blocks. `wf_intern_block_scan` queues them by the length of their names, and each length has a table:

| length | table | looked up by | found or made by |
| --- | --- | --- | --- |
| 1 to 8 bytes | `t1s_sets`: four keys and four entries in a line | `wf_intern_t1s_batch` | `wf_intern_short_misses` |
| 9 to 24 | `t1_sets`: two names with their entries in a line | `wf_intern_t1m_batch` | `wf_intern_medium_misses` |
| 25 to 56 | `t1_long`: one name in a line, the last that went there; behind it `l2_idents` | `wf_intern_batch_t1l` | `wf_intern_l2` |
| more | `l2_idents`: eight hashes and eight numbers with their lengths in a line | - | `wf_intern_l2` |

- **The look-ups** hash 64 names, or as many long ones, before the first of them is looked up. A short or medium name that isn't in its home set
  leaves its token with kind 0 and its place in the text. `wf_intern_missed` collects these tokens afterwards, so that kind 0 means nothing else in
  between.
- **A missed name** is found or made on one path. The next identifier is written in any case and counted only if the name is new. A full home set, a
  macro with a `__LINE__`, a `#define` that waits and a table that has to grow each have a way of their own (`wf_intern_short_far`,
  `wf_intern_miss_slow`).
- **Single names** (`wf_intern_one`) take the same steps. The block functions and these have to agree on what stands in a set, so a change to one is a
  change to both.
- **Predefined names** have fixed numbers. A small process doesn't put them into its tables: `wf_baked_candidate` says by a perfect hash which one
  alone a name can be, and two dense tables have their entries. All of that is in `predefs.h`, which `buster-wf --dump-baked-predefs` makes.

What a change here has to keep:

- **A new keyword, or a word with a kind of its own,** gets its kind in `wf_ident_kinds`, for GNU modes and for ISO C17. One that isn't a C keyword
  gets a fixed number, too: it goes to the end of `wf_pp_seed_words_cold`, and `BUSTER_WF_WORD_COUNT` counts it. Then no look-up has to ask for it.
  `BUSTER_WF_FIRST_WORD_ID` is the number behind the other predefined names, so it moves with each of those that is added. The build or the generator
  stops if it is wrong, and `wf_test_baked_names` looks every one up.
- **Whoever makes an identifier** notes its name in the filter of all names met (`wf_note_named`). Otherwise a later `#define` of the name could wait
  for its first use, which was before.
- **Whoever fills the first place of a set** notes the set (`wf_note_t1s_set`, `wf_note_l2_set`). A batch that gives up its identifiers clears only
  the sets of that list, and a name that stays behind is another name in a later file. The list of short names' sets holds 2,047, that of long names
  4,095. Behind that it counts as full, and the whole table is cleared. A process that compiles one file has a full list from the start, and must not
  touch its page.
- **A new table** needs a rule for the reset (a list like these, or a generation in the entry as `t1_sets` has it), its full size before `--wf-pipe`
  starts its threads, and an owner there: the front end's thread has the tables of names, and the lowering asks for a name only through
  `wf_lower_name_cold`.
- **A small process pays for pages, not for instructions.** Each page that it touches for the first time costs some 2,400 cycles. The queues stand
  close together for that (`WfQueue`), with blocks of 512 tokens instead of 2,048.
- **Counts mislead here.** A version with fewer instructions and mispredictions was 1.5 to 7% slower in a container, since it touched one more line
  for each new name and hashed and looked up in turn.

**A macro whose name is odd.** While a word like `__float128` or `typeof` is a macro, its entry has the kind of a macro. `#undef` gives it its own
kind back (`wf_kw_kind_for_eng`), and in a batch, whose identifiers outlive their macros, the look-up takes the kind of the moment
(`wf_batch_tag_macro_kind`). A macro that needs the line of its use, as its text has a `__LINE__`, is marked in the key or the generation of its
entry. So the look-ups of a block never find it, and it comes to `wf_tile_record_dyn_line_cold` through the misses each time.

On the 9700X this was 1.4% faster than the look-ups one by one before it (geometric mean of eleven rows; lnk 2.2%, musl with one process a file 2.1%),
and in the counts names cost 24 to 28% less on single files. `wf_test_noted_name_sets` and the batch group `words` have what went wrong on the way:
sets that no list had, and words that a file before had as macros.

## Header declarations are read by the phrase in front of their name (#5928)

Headers mix keyword and named types, pointers, attributes and parentheses in no order a branch predictor knows, and
most of what they declare is never used. But they spell few phrases: musl's 1,336 units have some 400 of them.
`compiler/lower_decl_phrase.c` remembers what a phrase says, and binds a declaration without a branch on its spelling.

- **What it reads:** the first declaration of a name when it is a prototype, a `typedef` of a type name or keywords with
  pointers, an `extern` object or one-dimensional array, or a `static inline` function with parameters, whose body is
  kept back. It also reads the definition of a function whose parameters are plain (`wf_fs_define`), and a structure or
  union without attributes (`wf_fs_record`), whose members are kept. `wf_lower_tile` reads everything else, from the
  declaration's first token: a definition with `inline`, which means something else behind other declarations, a second
  prototype of a name, lists of declarators, `__asm__` names. It also reads everything under the trace census
  and for the optimizing path, which note each declaration there.
- **The phrase** (`WfPhraseMemo`, `wf_fs_phrase`) is the kinds of the up to eight tokens to the first `(` or the `;`,
  `extern const char * f (`, and what is bound to the first name from there on. That is the type's name, or behind
  keywords the declared name itself, which is then new. The memo's result depends on nothing else, so it holds in
  every unit. A phrase this file does not read is remembered as refused. The table is direct-mapped with 256 entries:
  with 128, musl's units learned the same phrases 6,000 times over.
- **Attribute lists** (`WfAttrMemo`) are known by their tokens' kinds and values. One that does nothing here, or only
  gives a visibility or makes a function inline, is remembered; a list with any other attribute `wf_attr_kind` knows is
  refused, so a new attribute needs no change here. A list with a string holds for its unit, since a string's value is
  a place in the unit's text. Any other holds until a reset gives identifiers new numbers (`attr_memo_gen`).
- **The loop** (`wf_fs_phrase_run`) takes a declaration's end from `top_end_mask`, not from reading it, so the core
  starts the next declaration while it still reads this one. A plain prototype or typedef is 172 instructions, 219 with
  a list behind it, where `wf_lower_tile` takes 340 to 1,720. `wf_fs_listed_decl` gathers the tokens around attribute
  lists into the same phrase: the intrinsics' functions, objects, and results of type `struct tag *`.
- **Measured** on the 9700X against `e54ca6b4`, cold `buster-cc`, `wf_bench --pair --copies 4` at the eight standard
  placements, head over main ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5928-header-phrases-2026-12-22)):

  | | `sqlite3.c` | `shell.c` | `radbin` | `lnk` | Lua, 33 units | musl, 1,336 units | `raddbg` | mean |
  | --- | --- | --- | --- | --- | --- | --- | --- | --- |
  | mean of placements | 0.9993 | 0.9983 | 0.9901 | 0.9935 | 0.9658 | 0.9647 | 0.9981 | 0.9871 |
  | slowest placement | 1.0012 | 1.0016 | 0.9923 | 0.9975 | 0.9733 | 0.9699 | 1.0004 | 0.9894 |

  Objects are byte-identical. Branch-free reading without the memo took 432 instructions a declaration and was 0.4%
  slower than main: only one declaration then fits the core's window. The same memo for definitions' parameters
  removed their mispredictions from the reader and none from the compile, and was not kept.
- **Fixtures:** `src/samples/compiler/values/decl_phrase.c` compares types, qualifiers and calls with clang, at every
  tile target. `buster-wf --test` has two: `wf_test_decl_phrase_parity` compiles seven texts at four tile targets both
  ways, since the trace census sends every declaration to `wf_lower_tile`, and compares each name's binding, type
  extras, symbol and waiting parameters; `wf_test_attr_memo_renumbered` has a warm reset that gives a remembered list's
  identifiers to other names. A new form of declaration belongs in the first one's text.

## Parameters and members are read eight at a time

A parameter list and a record's body are both lists of `type *name` with a separator behind each. How long one is, and how each type is spelled, is hard
to predict. `wf_items_read` (`compiler/lower_items.c`) reads up to 32 tokens and eight such items at once, without a branch on any of them:

- Masks over the tokens' kinds say what each token would be if its item were a plain one: the first behind the leading `const`s is its type, the last
  its name, the ones between are stars and qualifiers. A token that is none of these spoils its item's lane.
- Each lane takes its type's word from the typedef's binding, the tag's record or a table of the keywords, and adds the pointer levels.
- The reader stops in front of the first item it can't read, and says where that is. The caller reads this one by the general way and goes on behind it,
  so there is no second set of rules: arrays, bit-fields, function pointers, `aligned` types and unknown names all go there.

Parameter lists (`wf_parse_fn_params_cold`), kept prototypes, the parameters of function pointers, plain function definitions and record bodies
(`wf_plain_members_warm`) use it.

What a change here has to keep:

- **The general readers decide.** The reader may refuse an item, which only costs time, but what it takes has to be what they would say. In the sanitizers'
  builds (`BUSTER_WF_CHECK_DECLARATORS`) `wf_check_items` asks them about each item that it took, and ends the compile if they differ. So a new
  kind of type or qualifier needs no change here until it is worth one.
- **An invalid program keeps its messages,** so a list that isn't closed, an item without a name where one is needed and a type that needs a look at its
  target are all left to the general way.
- **A small file is another case.** A process that compiles one runs each function for the first time, and pays for its cache lines and pages. So a tile of
  less than 8,192 tokens takes a definition by its phrase only if a prototype has taught the phrase (`wf_fs_define`).
- **A new form belongs in the text of `wf_test_decl_phrase_parity`,** and before a pull request two builds are compared over generated declarations and over
  changed tokens of C files: exit codes, messages and objects. The fuzzers for that (`declfuzz.py`, `exprfuzz.py`, `callfuzz.py`) are in the record of #4961.

## Headers on demand (#4961)

In a batch (several inputs, or a manifest) a header's text is read in full once, with everything that the compiler checks and says
about it. After that a unit only switches the header on, and takes from it what it names (`compiler/demand.c`; the recordings and the
walk are in `compiler/pp.c`). Of musl's 294,066 header declarations in 1,336 units, the units name 11,078. The units keep their order.

- **Recordings.** The first reading leaves a header's *segments*: the stretches of its own text between its `#include` lines. A segment
  has the tokens that it left, the macros that it defined and undefined, and what it needs of the state before it: macros that are
  defined, that aren't, or that have one definition, and names that are no macros.
  - An included header can change every macro, so each segment notes what it needs anew, even of a macro that its own header defined
    further up. Where a need doesn't hold, the header goes on as text from that line on and is recorded again, up to 16 times.
  - Recordings name identifiers by number. A batch's identifiers keep their numbers until they fill three quarters of the table (98,304
    of 131,072). Then the numbers and all recordings go. A unit that fails behind that mark is compiled again with the table to itself.
  - The tables grow, so a header with 66,000 names, or with 300 `#include` lines, is recorded like any other, and so is one at any depth of
    includes.
  - A header inside a declaration, behind a `{`, a comma, a `=` or a `(`, is recorded at its second reading, since most of those are the
    table of one unit. musl's `iconv.c` has 130,000 tokens in such headers, more than half of what all of musl's leave.
  - The recorder notes names by their words of 64 (`WfHdrSegWord`): it gathers the names of a stretch of tokens, then their words, and only
    then looks at what the segment noted before. So few branches depend on a name.
  - A header is read as text each time where it uses `#pragma weak`, `push_macro`, `pop_macro`, `#line` or, outside a definition,
    `__COUNTER__`, `__DATE__`, `__TIME__` or `__BASE_FILE__`. The recording of one with `__FILE__` holds for the path that it was found by.
- **Macros wait in every unit.** A segment's definitions set the bits that say which identifiers are macros, so that is always exact. A
  definition is filled in when something first asks for it. Every reader of `macro_of_ident` goes through `wf_mid_of` or
  `wf_mac_hash_of`. Behind a macro with `__LINE__` in the unit's own text they come at once, since the lexer must know each one like it.
- **Declarations wait** as *items*, one declaration or definition at file scope each, in an index by the names that they declare. Before
  a tile is lowered, `wf_dm_fill_cold` follows the names among its tokens, those that the items mention in turn, and puts the items where
  the header had them. The lowering sees the same tokens as before without the declarations that nothing names, so the objects are the
  same bytes. A unit that goes on into another tile takes its headers whole.
  - A segment is split at the `;` and the `}` that stand outside all brackets. `wf_dm_marks_cold` finds the depth of every bracket and the
    tokens that matter to the split, 64 tokens at a time, so the splitter goes from mark to mark and never through a body.
  - A definition, an assertion, a pragma, or an attribute like `used` or `section` acts without being named: such an item always comes,
    and those around it wait.
  - A segment comes in full where one of its declarations ends outside it, or where an attribute names another declaration by a string
    (`alias`, `ifunc`, `weakref`).
- **Contexts.** A declaration that was right in one unit can be wrong in the next one, although the header's text is the same:
  `extern int a[N];` without `N`, `extern T b[2];` where `T` is a struct that nothing completes. So items wait only where each name that
  they use, wherever they use it, means what it meant when they were compiled.
  - The index knows which segments declare a name that a segment mentions. In a unit a segment's context is a hash of the segment and of
    the contexts of those that it uses among the active ones before it. A later segment that declares a name which an earlier one mentions
    (it completes a struct, say) changes the context of that one and of all that use it, for the segments that follow.
  - The first unit that has a segment in a new context compiles all its items. If that unit compiles, they may wait there from then on.
    The header's first reading as text counts, too.
  - The unit's own text before a header is split into items as well. A segment that uses a name which it declares, or that uses such a
    segment, always comes whole in that unit. Where the splitter can't tell what the text declares, all that follow do.
  - The relations are a matrix of bits and the active segments a set, so a context is an AND of a few 64-byte rows.
- **The walk** runs a header's recording like a small program: test a segment's needs, set its macros' bits, mark it active, go into an
  `#include` or skip one whose guard is defined. A conditional header (musl's `alltypes.h`) is one mask operation. A step that can't be
  taken hands over to the ordinary include code at that line. With `-MD` the ordinary code does each step, for the files' list.
- **Kept includes.** The state after one of the unit's own `#include` lines depends only on the state before it, which a hash over its
  own macro lines and headers numbers. A second walk from one state in which everything may wait is kept as one merged effect
  (`WfDmEdge`), with the contexts behind it.
- **In one huge page** stand the recordings, the index and the recorders of a batch (`wf_hdr_pool_ensure_cold`; two for a large one). The row
  of an identifier (`WfHdrIdent`, 40 bytes) has all that a walk or the index asks about it. Each table starts small. A full
  one moves into a larger place behind the others (`BUSTER_WF_DM_FITS`, `wf_hr_ensure_arr`), so an address into one may not be kept
  across anything that can add to it.
- **In full.** A unit that fails is compiled again with every declaration, so its messages are those of a unit alone. So is one where the
  lowering calls a function that no token names (`memcpy` for a structure's copy) and a header gives it a visibility or an assembler
  name. `buster-opt` above `-O0`, the C++ front end and a unit from a pipe always take every declaration.
- **Flags** of `buster-cc`, `buster-opt` and `buster-wf`: `--no-demand` takes every declaration, and `--demand-stats` prints counts.
- **The batch's templates and parsed bodies** (`wf_pp_batch_*`) hold only what later units can read: text in the VFS arena, and constants
  with their offsets there ([#6326](https://github.com/buster14a/buster/issues/6326)). A plan that names the unit's own text is made
  again. Their tokens are packed and unpacked 16 at a time.
- **`buster-wf --check-batch [--demand-stats] FLAGS -c UNITS`** compiles the units in one process with headers in full and on demand, a
  second time, with every other unit in full, backwards and shuffled, and compares each unit's objects. After a change to recordings, to
  the index or to what a unit resets, run it over the corpora as well.
- **Fixtures:** `src/samples/compiler/batch`, run by `wf_gates --fixture batch BUSTER_WF_CC CLANG BUSTER_WF` in the `self` gate, and in
  `san` and `msan` with their driver as both. Every group's units are compiled alone and as one batch, whose objects (and depfiles, where
  the group asks for them) must be the same, and by `--check-batch`:
  - `groups`: records and signatures, an asm rename, `#pragma pack`, `__COUNTER__`, `__FILE__`, `__LINE__` and assert-like macros, a
    declaration that ends in the unit, emitted bytes, a predefined macro that a header redefines, and a unit past 64 KB;
  - `prefixes`: include blocks that begin alike, and a header that another directory has too;
  - `waiting`: what each kind of declaration is asked for by: a macro's body, `##`, an alias's string, a builtin's library function, a
    test with `#ifdef`; and the same header inside a structure, in a function and under another macro;
  - `refused`: a unit that must be refused behind valid ones, in the words that it is refused with alone;
  - `contexts`: declarations that are right in the units before and wrong in the last one, which doesn't name them;
  - `literals`: 3 MB of headers that each begin with a string literal. Its reader looks at the bytes in front of it, and those of a header
    that is the first behind the arena's hole weren't mapped;
  - `huge`: headers beyond the first size of each of a recording's tables, and `nested`: 40 headers, each inside the one before;
  - `full`: a unit that leaves no room in its tile for what it names of its header, between small ones;
  - `large`: 260 units, for which the tables start larger, from two directories with a header of one name. The later of two objects with
    one name stays, a unit that isn't there ends the batch at its place, and a manifest gives the same objects;
  - `spell` (#6326): `#` and `##` on every kind of constant, in units whose own strings differ in length, so that one written over a kept
    plan's text shows; one value in five spellings, and empty arguments. Each unit must spell its string as clang does. `ldstr` keeps
    `1.2500L` as it is written, and `wide` the prefix of a string that a header's macro makes (`L ## x`), which the recording has to copy with the text;
  - `paste` ([#6207](https://github.com/buster14a/buster/issues/6207)): macros' plans with a paste in a call's argument, taken over from
    the units before, whose names other units define otherwise;
  - `quals` ([#6008](https://github.com/buster14a/buster/issues/6008)): two headers in turn give the same names different qualifiers
    behind more than three pointers, and each unit adds its own, so the numbers that a remembered phrase keeps must still name the right
    types;
  - `rows` ([#6202](https://github.com/buster14a/buster/issues/6202)): the same with every kind of type that has a row, with an enum that
    each unit completes in its own way or not at all, and with `weak` and hidden names. Each unit's string says in the object which of its
    types is wrong. `aligns` ([#6063](https://github.com/buster14a/buster/issues/6063)) does so for what objects ask for with `aligned`;
  - `bodies`: an enum that a header only declares loses the body that a unit gave it, also for the header's prototypes, and a unit behind
    it that needs the enum's size is refused;
  - `neighbours`, `siblings` and `links`, written at run time, whose units couldn't share one table: 9,000 enums each, 8,000 deeply
    qualified types ([#6194](https://github.com/buster14a/buster/issues/6194)), and 2,000 weak and hidden names in each of 72;
  - `dense` ([#5349](https://github.com/buster14a/buster/issues/5349)): 44 headers and 12 units, whose linked program prints what clang's
    does;
  - `behind`: an `#include` right behind a comment, whose header has only directives in front of one that is taken by its conditions;
  - `mac`, `hdr`, `stk`, `dead`, `used` and `stray`: what a unit does to macros, headers, types, symbols and `used` marks is gone in the
    next one.

  The [value fixtures](wavefront-fixtures-code.md) are compiled as one batch, too, and must give the objects that they give alone.

  ```sh
  ./build/wf_gates --fixture batch build/buster-cc clang build/buster-wf
  ```
