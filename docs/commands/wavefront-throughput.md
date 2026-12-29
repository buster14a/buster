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
`wf_vfs_arena_alloc_cold`); a page that faults inside the kernel's copy costs about four times as much. That is the
text of a unit the driver took to have no include, text past a medium unit's shared huge page (below), and a batch's
text past its ELF scratch. Before that shared page, when every such unit's header text lay in 4 KiB pages, mapping
ahead took 2.7%, 2.3% and 1.8% off Lua's `lstrlib.c`, `lapi.c` and `lvm.c` alone on the 9700X, 1.2% off
c-testsuite's 220 units one process each and 1.1% off Lua's 33-unit batch
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-lazy-static-2026-12-16)).

For normal C, the lexer uses two byte lookups and a mask test for two-character operators.
The preprocessor slides a padded 64-token window to the next macro and resumes just after
the consumed arguments. During template expansion it extracts the kind of 16 tokens at once,
compresses identifier and keyword positions, and copies unmodified spans in bulk.
The call parser filters separators by both parenthesis and brace depth and compresses the
argument boundaries in one vector for calls with fewer than 64 interior tokens.

The static driver shares the first 2 MiB of header storage with the hot tables for medium
units. A `MEDIUM_UNIT` compile starts its identifier, macro, string-pool,
preprocessing-token, symbol, relocation, branch-patch, struct, struct-field,
function-signature, lazy-prototype and lazy-token tables compact in that already-zeroed
shared huge page (`ident_cap` 2,048, `macro_cap` 1,024, `str_pool_cap` 32 KiB,
`pp_tok_cap` 4,096, `sym_cap` 512, `reloc_cap` 1,024, `patch_cap` 1,024, `struct_cap` 256,
`struct_field_cap` 512, `fn_sig_cap` 256, `lazy_proto_cap` 512 and `lazy_tok_cap` 4,096);
any overflow grows through the existing `wf_grow_*_cold` path in the 4 KiB slab, and those
tables no longer appear in the first-page `process_madvise` list, which drops from 62 ranges
to 33. From 16 KiB of input it also requests a huge page for the token tile. In a batch
the first header page holds the identifier cache, predefined macro snapshot and start of
the ELF buffer. Header allocation skips that buffer, and the mapping grows to preserve
header capacity. These layouts work with ordinary pages when huge pages are unavailable.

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
  compile, which carries on. Diagnostics, the allocator, `__DATE__` and threads work as before.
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
- **First pages in one call.** A unit with an include maps the first page of each tile array and of the tables the
  baked macros, the first declaration and the object are written to with one `process_madvise`
  (`wf_map_ranges_cold`; `madvise` a range on kernels before 6.14), with the identifier and macro prefixes of #5059:
  a unit with `<stdio.h>` alone 108 page faults to 59 and 2.6% fewer cycles, c-testsuite's 220 units 1.2%, 67 of
  musl's 1.5%. The same list for a unit without an include (65 faults to 31) saved nothing and is not there.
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
- **Other units** keep their packed store and the copy into the tile: musl's batch restores those tables with
  each preamble record, and aligned bodies cost it 0.6%.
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

## Header declarations are read by the phrase in front of their name (#5928)

Headers mix keyword and named types, pointers, attributes and parentheses in no order a branch predictor knows, and
most of what they declare is never used. But they spell few phrases: musl's 1,336 units have some 400 of them.
`compiler/lower_decl_phrase.c` remembers what a phrase says, and binds a declaration without a branch on its spelling.

- **What it reads:** the first declaration of a name when it is a prototype, a `typedef` of a type name or keywords with
  pointers, an `extern` object or one-dimensional array, or a `static inline` function with parameters, whose body is
  kept back. `wf_lower_tile` reads everything else, from the declaration's first token: definitions, struct bodies, a
  second declaration of a name, lists of declarators, `__asm__` names. It also reads every declaration under the
  trace census. The optimizer uses the subset [described below](#optimizer-capture-uses-the-frontends-declarations-6546).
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

## Optimizer capture uses the frontend's declarations (#6546)

At `-O1` and above, the frontend owns the declaration grammar. A header can declare thousands of functions whose
only use in the translation unit is type checking. Capture keeps the frontend's binding, signature number or field
number. It stores a definition's body, parameter words and type codes across tile reuse. It keeps no second copy
of a header for the optimizer to parse.

- Before the first body, `wf_fs_phrase_run` can bind a plain first prototype. It leaves declarations with attributes,
  a result spelled with a typedef, `_Noreturn` and definitions to `wf_lower_tile`. After a body, the name journal
  must see later declarations. A deferred prototype uses the frontend's persistent storage because B1 reuses the tile.
- When a function uses a global, `wf_opt_ident_type` looks up the binding visible at that definition. If the
  frontend deferred a prototype, it resolves that prototype once. The cache travels with the binding through
  `wf_opt_swap_name_cold`. Zero means that this version has no optimizer type yet. A direct call through the fast
  cache can use the frontend's signature and request only its result.
- `wf_opt_project_decl` maps an unqualified scalar by rank and signedness. For other types it follows one chain of
  targets, array elements or function results, retaining qualifiers at their own level. It stops at a record's
  identity. Reading a pointer to an incomplete record leaves the body deferred. `wf_opt_field_type` uses the
  physical member index on first use. Splitting a record passed by value reads the frontend's field qualifiers
  even if no member has been requested yet. A record with atomic layout uses the same members as the original.
  Members projected from anonymous aggregates keep the universal alias class and their volatile qualifiers.
  Call conversion can read a single parameter from the frontend's signature.
- The frontend records the few facts the adjusted type omits. These include the bound of a `static` array
  parameter, the top-level qualifiers of callback results and parameters and the type a `may_alias` typedef
  names. The declarator owns these facts, since two spellings can share a C signature.
  The qualifiers in array brackets go onto the adjusted pointer. Each comma starts again with the common
  specifiers. Function attributes from earlier declarations accumulate.
- For `__typeof__` and `__auto_type`, the expression typer carries the source identifier or member number in
  the existing 16-byte expression record. Capture can look up the typedef's alias rule at that declaration.
  Applying `_Atomic` or taking a pointer to an array can change the type word. Projection matches the underlying
  word or array number so a load keeps the alias rule at the right level. A pointer typedef and its
  pointee can both carry `may_alias`. One layer fits in the declaration. Additional layers use the same
  sparse storage as callback qualifiers, in a separate list. A conditional with just one `may_alias`
  operand uses that operand's more conservative rule.
- For a deferred inline, the first reader of the parameter list can be a caller, the body builder or the
  fallback. The frontend stores its result in the captured definition for all three. An earlier complete
  prototype can already supply the call signature. In that case the body still needs its own parameter names
  and qualifiers. B1 keeps its conservative aliasing for deferred parameters.
- `wf_opt_test --opt1` checks the number of signatures before and after the first request, untouched neighbours,
  declarations on either side of a definition, long shared typedef chains across tiles, and callback and array
  adjustment up to 128 parameters. Independent checks follow 300 levels of pointers, arrays and function
  results. Projection uses room in the optimizer's existing mapping, bounded by the type table. It touches
  pages as needed. The optimizer hooks and additional state are compiled out of `buster-cc`.
- The test switch `buster-opt --opt-eager-decls` requests every resolved name and field at the end of capture.
  The frontend's deferred prototype lists retain their usual first reader. The self check compares `-O2`
  objects with and without the switch on eight regressions and 64 generated units.
- `wf_gates --only objcheck` compares the `-O2` objects of 21 generated units with default and 64-token tiles.
  An intervening declaration separates a prototype from its use in a held-back inline function. Two parameter
  types share a chain of up to 300 typedefs. Three units declare `b` with the type of `a` and redeclare `a`
  with the type of `b`, or vice versa, including volatile accesses. The frontend resolves them in order.
  With `--parent-opt` these objects also have to match the other revision's.

## Batch preamble pool (#4961 M2.6c)

In a multi-input run, a unit's leading block of `#include` lines is compiled once and its state is
written back for later units with the same block (`wf_compile_unit_pooled` in `compiler/unit.c`).

- **The key** is the block's canonical form: its `#include` lines in order, with comments and spacing
  ignored, plus the unit's directory when any include is quoted, and the configuration (`-D`, `-U`,
  `-I`, `-std`, `-nostdinc`). A key is seen once, then captured on its second sight: the block alone
  is compiled under the unit's path, its state is stored as records, and that unit and every later
  one with the key restores them and lexes from its own block's end.
- **Records** hold what differs from the state reset leaves: dense table prefixes, engine fields,
  member sets, source-arena bytes, and sparse identifier-indexed entries. Tables are resolved when a
  record is written back. Records and signatures are numbered from 1, so their prefixes include the
  last entry.
  - Reset restores the predefined macros and the predefine snapshot's part of the token, parameter
    and literal pools. Those tables are recorded past the snapshot's part, plus the 8-byte words of
    that part that differ from the snapshot. A predefined macro's entry changes when its plan is
    cached or it is redefined; the pools only grow within a unit, so their words never differ.
  - The `#define` bloom is diffed against the snapshot's. The array dedup table is rebuilt from the
    arrays' slots, since reset leaves only array 1 in it. A conditional header's state is recorded
    only for the rows `cond_ran_mask` sets.
  - A 64-bit or floating constant's spelling is an offset in the VFS arena or the source arena, tagged with the unit
    that may read it (`i64_src`, `f64_src`). Both are recorded, and a restore and a sticky reset tag the kept entries
    for the next unit, eight at a time ([#6326](https://github.com/buster14a/buster/issues/6326)).
  - A sparse list that would not be smaller than its table is written dense.
  - musl's most used entry fell from 85,968 bytes to 58,400 with these, and `syn_headers_200`'s from
    207,776 to 182,272. On the 9700X musl's batch ran 0.25% to 1.0% faster than with the old records and
    `syn_headers_200` 2.2% to 3.5%. User cycles stayed flat; the kernel zeroed fewer store pages
    ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-4961-records-2026-12-13)).
- **What a sticky reset keeps** of a preamble's macros is what the last units parsed (bodies) and expanded (plans) of
  them. `wf_pre_keep_macro_text_cold` reserves the text that those wrote to the source arena, such as the string a `#`
  made; code that caches anything else for a preamble's macro has to call it too, or the next unit writes over that
  text (#6326). A restored unit's own text starts at `BUSTER_WF_PRE_SRC_BASE` or later, so that it can be kept.
- **The batch's templates and parsed bodies** (`wf_pp_batch_*`, without the pool as well) hold only what later units can
  read: text in the VFS arena, and constants with their offsets there. A plan that names the unit's own text is made again.
- **Refused**, and compiled as before:
  - a block that emits bytes, relocations or aliases;
  - one that leaves function or preprocessor state, or ends inside an item;
  - one that defines a macro using `__LINE__` outright, or expands `__DATE__`, `__TIME__` or
    `__BASE_FILE__`;
  - any block under `-include`.

  The census and the recorder turn the pool off.
- **Flags** for `buster-cc` and the `-c` form of `buster-wf`:
  - `--no-preamble-pool`;
  - `--preamble-stats`, which prints restores, captures, refusals by reason and first sights;
  - `--preamble-trace` (`buster-cc` only), one line a unit.
- **First-seen preamble bucketing** (`buster-cc` and `buster-wf -c`, unordered CLI batches with `>= 256` inputs, `#6333`):
  - When the pool is active without `-include`, `-o`, `@manifest`, special inputs or duplicate `.o` basenames, `wf_batch_preread_cold` reads the batch once in original directory order (matching `wf_read_source_into_slab`'s `#5247` 64 KiB read-without-`fstat` fast path) into a bounded `8 MiB` source buffer inside the pool's THP mapping, scans each unit's preamble while hot in L1D, caches `#define`-free scans, and groups units in `O(N)` first-seen exact-key order so identical preambles compile consecutively and hit sticky warm resets (`wf_engine_reset_sticky_cold`).
  - Passing `--no-preamble-pool`, hitting the `8 MiB` cap, duplicate `.o` basenames (checked by path spelling; distinct `.o` basenames in the working directory are assumed not to alias through pre-existing symlinks or hardlinks), or a read failure preserves CLI order (reusing already-buffered sources). Once all inputs read cleanly, a compile error stops in first-seen bucket order (so earlier-bucket peers may emit `.o`/`.d` before stopping, and multiple errors report the first failing bucket member); `@manifest` or `--no-preamble-pool` keeps strict input order when error-stop order or aliased outputs matter.
- **Header replay variants** (`compiler/pp.c`, batches only):
  - A header records at most 4 replay variants.
  - Recordings are compositional. A recording keeps each `#include` in its header's own text as an include point:
    the directive, the line after it and the `#if` levels open there. The child's tokens, definitions and
    dependencies stay out of the variant, and its segments' dependencies are recorded again after each point.
  - A replay applies the first segment, then pushes a continuation frame: an empty range with the header's path
    and directory.
  - When the frame comes back to the top of the include stack, it runs the next `#include` again through the usual
    handler (guard, replay, conditional header or full processing). Then it checks the following segment's
    dependencies against the state the child left, and replays it.
  - When a segment does not hold, the frame becomes the header's own frame again at the line after the include, with
    its `#if` levels restored, and the lexer goes on with the header's text.
  - On musl's 1,336-unit batch this is 20% faster in the given order and 15% shuffled, and Lua's and c-testsuite's
    batches are 3% faster. `--no-hdr-compose` (`buster-cc`) records flat variants as before.
  - Variants live in one process. `--hdr-cache`, which saved them to disk for later processes, is gone: it replayed
    changed headers and was slower on real projects (#5825). #5254 is its replacement.
- **`--bench-restore ROUNDS [--reps N] [flags] -- units...`** (`buster-wf`) checks and times the pool:
  - plain and pooled batches in given, reverse and shuffled order against a plain reference, with
    the plain batches showing what order dependence the engine has without the pool;
  - a diff of the engine struct after a block's compile against reset plus restore;
  - the most used entry's reset plus restore, and its record bytes by table;
  - both batches end to end.
- **Fixtures**: `src/samples/compiler/preamble`, run by `wf_gates --fixture preamble BUSTER_WF_CC CLANG BUSTER_WF` in the `self` gate,
  and in
  `msan` with its driver as both. It
  asserts the pool's counts after the first pooled batch (`--expect 12,5,5`), compares pooled and
  plain batches in three orders, and compares each unit alone with the production driver's pooled
  batch.
  - **Refusals reached:**
    - `__BASE_FILE__` (`b_*`, unit names of different lengths);
    - an item that ends in the unit (`s_*`);
    - emitted bytes (`t_*`);
    - a `__LINE__` macro defined while the block's header is parsed fresh (`r_*`, whose header the
      replay recorder gives up on);
    - a `__LINE__` macro the header expands at file scope (`e_*`).
  - **Restored:**
    - `a_*` and `big_1.c`: laid-out records, signatures, an asm rename, `#pragma pack`, `__COUNTER__`
      and `__FILE__`, and a unit past 64 KB;
    - `l_*`: a `__LINE__` macro the header replay defines lazily, used twice on different lines, with
      a plain unit (`m_mid.c`) defining its own `__LINE__` macro in between;
    - `f_*`: an assert-shaped macro with `__FILE__` and `__LINE__`;
    - `d_*`: a predefined macro redefined in the block, whose changed words the restore must write
      back (dropping them from the record makes `d_2.c` and `d_3.c` differ);
    - `c_*`: a block that ends inside a conditional header's run, so `cond_ran_mask` is set at the
      capture. This only exercises the path: a header's rows read the same in every run of a batch,
      so a missed row changes no object;
    - the `ldstr` check: a header macro written as `1.2500L` keeps that spelling when stringized in a
      fresh, restored or sticky preamble unit, matching the unit compiled alone;
    - `spell` (#6326), by both drivers: `#` and `##` on every kind of constant, from a header that is replayed and one that
      isn't, in units whose own strings differ in length, so that one written over a kept plan's text shows; one value in
      five spellings, and empty arguments. Batches run with and without the pool, in both orders, and each unit alone must
      spell its string as clang does. The 260 units of the grouped batch (#6333) spell a constant too;
    - `paste` ([#6207](https://github.com/buster14a/buster/issues/6207)), by both drivers: macros' plans with a paste in a
      call's argument, taken over from the units before, whose names other units define otherwise;
    - `quals` ([#6008](https://github.com/buster14a/buster/issues/6008)): two headers in turn give the same names
      different qualifiers behind more than three pointers, and each unit adds its own, so the numbers that a
      restored preamble and a remembered phrase keep must still name the right types;
    - `rows` ([#6202](https://github.com/buster14a/buster/issues/6202)): the same with every kind of type that has a row, with
      an enum that each unit completes in its own way or not at all, and with `weak` and hidden names. Each unit's string says
      in the object which of its types is wrong;
    - `aligns` ([#6063](https://github.com/buster14a/buster/issues/6063)): units that raise the alignment of the headers'
      objects, and units behind them that ask for it;
    - `bodies`: an enum that the preamble only declares loses the body that a unit gave it, also for the preamble's prototypes,
      and a unit behind it that needs the enum's size is refused;
    - `neighbours`, `siblings` and `links`, written at run time, whose units couldn't share one table: 9,000 enums each, 8,000
      deeply qualified types ([#6194](https://github.com/buster14a/buster/issues/6194)), and 2,000 weak and hidden names in each
      of 72. The siblings also have a preamble in common, and no room for a second row of each of its types.
    - `dead` ([#6319](https://github.com/buster14a/buster/issues/6319)): code that can't run names symbols which are
      taken back. The objects are right either way, so the group counts `sticky=4`: putting a name's symbol number back
      through `wf_set_ident_sym_idx` made it 0, and cost musl's batch 99 restores and 0.4% of its instructions.
  - **Not reached by a fixture:** relocations and aliases, left function or preprocessor state, and
    a full store. `-include` turns the pool off.

  ```sh
  ./build/wf_gates --fixture preamble build/buster-cc clang build/buster-wf
  ```
