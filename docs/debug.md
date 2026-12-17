# DWARF source lines and final addresses

`src/buster/compiler/debug.c` supplies a bounded part of [#88](https://github.com/buster14a/buster/issues/88):
DWARF 5 function names, ranges and source lines. It emits `.debug_info`,
`.debug_abbrev`, `.debug_line`, `.debug_addr` and `.debug_rnglists` in DWARF32
format for Linux x86-64. This core interface remains independent of C types and
storage allocation. Unwind instructions use the separate frame-event interface.

The C producer, which added types, variables and lexical scopes for `-g`, the
C driver's `-g` on lanes and its prepared emission, with Tier 0's and Tier 1's
code they described, were deleted with the C compile path (#5156); their
sections are in [this document as it was before the deletion](https://github.com/buster14a/buster/blob/8943d389662ccffbc61e7ff01b5182a67ba7f216/docs/debug.md).
`debug.c`, its native executable attachment and relocatable objects, and
`test-debug` and `benchmark-debug` remain.

`debug_write` emits the sections before final layout, with zeroes in address
slots. `debug_finalize` later writes the function addresses into `.debug_addr`
and the `DW_LNE_set_address` operand at the start of each line sequence. The
other bytes, including all function ranges and line-program deltas, stay
unchanged. Each range uses an address-table index plus the function size.

## Producer and consumer contract

The producer supplies a `DebugUnit`:

- bounded `String8` names, without embedded NULs, for the compilation directory,
  files and functions;
- a `DebugFunction` per function: name, encoded byte size, file index,
  declaration line, and a contiguous range of source rows;
- two contiguous `uint32_t` row columns: instruction-relative byte offsets and
  source lines. Row ranges partition those columns in function order. Offsets
  are nondecreasing within each function and strictly less than its size.
  Source lines are in `[0, INT32_MAX]`; zero means no source line.

The offsets must be produced **after branch sizing**, from the actual encoded
instruction boundaries. Each function currently has one source file, without
column numbers. A function may mark the row where its body starts
(`DebugFunction.prologue_end`, one more than the row's index, 0 for none):
`DW_LNS_set_prologue_end` goes before that row, where gdb (13 and later) and
lldb put a breakpoint on the function. Functions may be in any final address
order.
Zero-row functions and an empty unit are valid. Every line sequence explicitly
sets its zero-based file index, including file zero, and ends at the function's
exclusive end.

The consumer supplies a `DebugOutput`: a separate byte slice and capacity for
each of the five sections, plus a `uint32_t` line-address-offset slice with
one entry per function and its explicit capacity. No allocation or scratch
arena is needed by the emitter. Inputs and outputs must not overlap. Each
section is measured before any output bytes are written; a capacity failure
sets the required section sizes and leaves byte buffers and address offsets
untouched. Invalid input and format-limit failures change nothing. No buffer
padding is assumed, including for vector tails.

A producer can call `debug_prepare` followed by `debug_emit`, as the C
producer did until #5156. Preparation validates and measures once into a stack-held
`DebugPlan`: a copy of the unit descriptor and the five bases and sizes. It allocates no storage and retains no per-row
encoding. After allocating the five sections from those sizes, emission checks
their capacities and writes once. The plan and every borrowed name, file,
function and row must stay unchanged until emission finishes; changes require
a fresh preparation. Emission rejects different output bases before changing
anything. Capacity failures publish sizes only and permit a retry with new
buffers. Failed preparation leaves the plan unchanged. `debug_write` retains
the defensive validate/measure/write entry point for other callers.

After a successful write, `debug_finalize` takes that same unit, its unmodified
output, and one `uint64_t` final address per function. It checks all
address-plus-size additions before patching anything. The caller may finalize
again for a different layout. It must keep the unit and output metadata alive
until finalization completes. Different units and their buffers are independent.
A unit alone points its header and DIE at the starts of its own sections
(abbreviation offset zero, statement-list offset zero, address base eight and
range-list offset twelve). A unit written after others gives
`DebugOutput.bases`, where its contribution starts in each section of the file,
and those four offsets point there instead, so that units concatenate; every
other byte is the unit's alone, and a base that would carry a contribution past
DWARF32 is refused before anything is written. `test-debug` compares a unit
written at bases with the same unit alone, byte for byte but the four offsets.

## Native executable attachment

`ExecutableOptions.debug` accepts an `ExecutableDebug` descriptor containing
the five core section byte slices (and optional `.debug_loclists`), a function `SymbolId` column in their address-table
order, and the line-address-offset column. It attaches one unit or several
(#395): `unit_functions` and `unit_count` give each unit's function count, each
section's slice holds the units' contributions one after another (each unit
written at its `DebugOutput.bases`), the line addresses are offsets in the whole
`.debug_line` slice, and the writer finalizes each unit at its functions'
addresses, unit k's `.debug_addr` contribution after the earlier units'
8 + 8n bytes. A descriptor whose counts don't add up to the functions, or don't
match the units' `.debug_addr` headers, is refused before anything is written.
The producer must keep that function order and its emitted sizes consistent
with the corresponding definitions in `Link`.
The descriptor and bytes stay caller-owned and unchanged. The writer validates
all slices and patch slots and requires ordinary functions defined in TEXT
atoms. It copies the sections into its own arena, then patches addresses from
the actual atom placement and symbol offsets. These are definition addresses,
even where shared-library interposition changes a reference to a function.

The sections join the writer's ordinary piece, hash and output pipeline after
the loaded segments. Their `sh_addr` and allocation flags are zero, and they
do not change loaded-segment sizes, TLS or `_edata`. The writer also emits
`.symtab` and `.strtab` for the descriptor's functions, with locals before
globals, their original binding/visibility and actual sizes. This lets perf
resolve function names as well as DWARF source lines. Dynamic exports are
unchanged. An explicit `ExecutableOptions.symbols` selection can supply the
regular table independently of DWARF, or override its function-only selection;
the debug address slots still follow the debug descriptor. With neither
attachment, none of these seven sections is emitted. See
[the regular-symbol contract](executable-symbols.md).

A producer whose debug sections are other files' bytes, as `link-foreign`'s are
other compilers' objects' (`foreign_debug.c`), passes `ExecutableOptions.debug_sections`
instead: each DWARF section by kind as its parts, each a run of bytes the
writer only reads, with its ELF relocations and what each of their symbols
means (a place in a debug section, the link's symbol, or nothing). The writer
applies a part's relocations to each chunk of the output as a lane stages it
(#4273): a place plus the addend, a definition's address
(not a stub's), a thread-local's offset in the TLS segment, or lld's tombstone
for a reference to discarded code (all ones in `.debug_names`, 1 in
`.debug_ranges` and `.debug_loc`, 0 elsewhere).
The driver's contract ([Debug information](foreign-driver.md#debug-information)) has the rest.

The consumer fixture exposed an existing loaded-segment layout issue in perf
7.2.9 with libdw: compact file offsets made its mapping-base calculation differ
between segments, and every native sample failed with overlapping modules.
The writer now keeps each loaded segment's file offset equal to its relative
virtual address. This preserves virtual addresses and page congruence, while
adding page-multiple file gaps, at most 12 KiB across the three transitions.
The existing piece writer zeroes and hashes those gaps. This correction applies
with and without a debug descriptor. Linux perf's
[libdw module reporting](https://github.com/torvalds/linux/blob/master/tools/perf/util/unwind-libdw.c)
uses the executable mapping's start minus its file offset as the module base.

The format constants follow the [DWARF 5 specification](https://dwarfstd.org/doc/DWARF5.pdf),
sections 3.1, 3.3, 6.2, 7.5, 7.27 and 7.28. This is original implementation and
fixture code; no external implementation or generated external bytes are
incorporated.

## Relocatable objects

`ObjectOptions.debug` takes an `ObjectDebug` descriptor per unit of the
objects (`debug_count` of them, the units' count; each object, in
`object_build` and in `object_write_units`'s batch alike, takes its unit's,
and an entry without sections or functions gives it no DWARF), the object
writer's counterpart of `ExecutableDebug` (#395): the five sections' slices, holding
units written one after another at their bases, the functions in their
address-table order, their line addresses, the units' function counts, and
each unit's four fields that point into its other sections.
`DebugOutput.fields` says where `debug_write` put those, by the section each
points into: the header's abbreviation offset, and the DIE's line program,
address base and range lists. The object holds the five sections,
unallocated, after its sections of atoms, with the relocations a linker
resolves where it puts the object's contributions and functions:

- each field is an `R_X86_64_32` against its section's symbol, with the
  offset it held as the addend, so that a unit points at its own
  contributions whatever the objects before it contribute;
- each function's `.debug_addr` slot and `DW_LNE_set_address` operand is an
  `R_X86_64_64` against the symbol of its definition's section, with its
  offset there as the addend. That is the definition's own address, as GNU as
  relocates a label at a function's start: a relocation against the
  function's own symbol would follow a strong definition of its name in
  another object.

`.debug_rnglists` needs none, since its ranges are address-table indices and
sizes. The fields and slots hold zero in the object, as GNU as writes a RELA
relocation's field. The caller's bytes stay unchanged, so the same unit can
be attached to an executable too. `object_build` refuses a descriptor that
isn't the unit's DWARF as `debug_write` writes it, with `OBJECT_ERROR_DEBUG`:
slices missing or past DWARF32, function counts that don't add up, unit
lengths that don't match, headers that aren't debug.c's (`.debug_info`'s
DWARF 5, `DW_UT_compile` and 8-byte addresses; the line programs', the range
lists' and `.debug_addr`'s DWARF 5, 8-byte addresses and no segment selector,
and the range lists' no offset entries), a field anywhere but where debug.c
writes it (the header's abbreviation offset, and the compile unit DIE's three
section offsets one after another past its abbreviation code, its three
strings and its language), a field's value anywhere but at its unit's own
contribution to the section it points into (each unit's contributions follow
the earlier units' in every section, and its abbreviation table is read to its
zero code to find where the next starts), line addresses that aren't
`DW_LNE_set_address` operands in order, and functions that aren't ordinary
ones the unit defines in `TEXT` atoms; and entries that aren't the units'. It
checks that layout, not the DIEs past the compile unit DIE's section offsets,
the abbreviations' contents, the line programs' opcodes or the range lists'
entries.
`test-object-writer` writes every unit's object of a program of 25 units, each
with its own entry (every fourth empty), by `object_write_units` on 1, 2, 3
and 8 lanes into `object_build`'s bytes.

## Row emission and measurement

The header's line base is −5, its line range is 14 and its opcode base is 13.
A row with line delta −5 through +8 uses one special opcode when
`13 + 14 * address_delta + (line_delta + 5)` fits in a byte. The vector
writer can emit four such rows in one four-byte store. In a mixed group,
leading-zero counts determine the remaining rows' LEB128 lengths,
`vpmultishiftqb` spreads their seven-bit groups and `vpcompressb` packs
the selected bytes of all four rows. The store writes exactly that count.
The rows the groups stop before (partial groups, file changes and rows marked
with `DW_LNS_set_prologue_end`) are written one at a time in the same encoding.
The writer had an exact twin that wrote every row alone; #2924 deleted it after
`benchmark-debug` on the 9700X found the groups at least as fast at every row
count ([record](https://github.com/buster14a/buster-performance/tree/b40a8b2a2/docs/measurements/scalar-paths-removal-2924-2026-11-17/c-linker-debug-inflate)).

Those rows stay one at a time, each opcode and LEB byte alone, because neither
vector form of them is at least as fast at every row count on the 9700X (#3454,
[record](https://github.com/buster14a/buster-performance/tree/4405fc415/docs/measurements/debug-line-rows-3454-2026-12-06)).
With `-g`, `sqlite3.c`, Lua and musl had 21% of Tier 0's rows and 7% of Tier
1's written this way, when the C compile path made them; 54% and 75% of all
their rows fit no special opcode, and a function's first row seldom does.

- Groups of four throughout, with a mask of each group's rows and the body's
  flag deposited in its group, take as little as 0.73 of the cycles at 3 to 16
  rows a function where half the rows or more need LEBs, but 1.2 at one row a
  function and 1.0 to 1.4 where the rows are special opcodes: a group pays its
  64-byte pack even for a single row with LEBs.
- A row whose LEBs `PDEP` deposits, stored once, takes 0.91 to 0.93 at one row
  a function, and 1.00 to 1.16 at 4 to 129 rows where the advances fit one LEB
  byte each, which the byte loops write in one predicted pass.

`benchmark-debug [--functions N] [--rows N] [--body] [--long EIGHTHS] [--other-file EVERY]`
measures validation, size calculation, all five section
writes, and final address patching together. Its default is 4,096 functions
with 64 rows each, 21 passes, and reused caller-owned output buffers. Every row
of the default input but a function's first is a special opcode. `--body`
marks each function's second row as its body's (its only row's where it has
one), `--long EIGHTHS` gives that many eighths of the rows an address advance
past a special opcode's reach, at places that follow no group's, and
`--other-file EVERY` puts every `EVERY`th row in a second file: the shapes
compiled code has. It reports elapsed nanoseconds
per row, the range across passes, milliseconds per unit, output bytes, byte
throughput and hardware user cycles per row. Denied or multiplexed cycle counts
are reported as unavailable. The emitter needs no scratch buffer; caller-owned row columns cost
eight bytes per row and late-address offsets cost four bytes per function.

This input is synthetic. Its construction is outside the timer; source-to-row
mapping, code generation and file I/O do not exist in this measured path. These
numbers cannot establish whole `-g` compilation performance or a benefit from
streaming during compilation. Run each build, test and measurement under the
9700X's shared lock, with measurements pinned to CPU 2.

The measurement below is dated: it predates #2924's deletion of the exact
twin, which its scalar column timed, and the flags it ran with. On October
23, 2026, three separate processes on the approved 9700X, each
locked and pinned to CPU 2, measured frozen head
`7966b9f3fa87b4d3a71e0cc96262ef009c1a23ee`. The ranges below are the three
process medians, each based on 21 passes:

| Functions × rows | Output bytes | Scalar ns/row | Vector ns/row |
| --- | ---: | ---: | ---: |
| 16 × 4 | 1,232 | 6.753–6.806 | 5.689–5.714 |
| 4,096 × 64 | 1,523,425 | 4.070–4.095 | 2.143–2.148 |
| 65,536 × 64 | 24,583,906 | 4.174–4.192 | 2.207–2.226 |

The default vector runs used 11.879–11.907 user cycles per row, versus
22.551–22.671 for scalar. Separate scalar-only processes measured
4.072–4.124 ns/row; vector-only processes measured 2.141–2.152 ns/row.
Vector measurements after 100 ms of scalar emission were 2.146–2.157 ns/row.
The larger case uses 32 MiB of row input plus roughly 23.4 MiB of output,
exceeding the processor's 32 MiB L3. These are complete emitter measurements
with reused buffers, not cold-cache or whole-compilation claims. The built
compiler's SHA-256 was
`2277f30a1d90d71f6a53782dcc57179e9566f81d01d7765e75754d9108798966`.

## Checks

`test-debug` holds the units' bytes to a digest frozen while the vector writer
and its deleted exact twin agreed, independently decodes every line row, tests unsigned and signed seven-bit boundaries and integer extrema,
checks every row count through 129, and puts both input columns and the output
at protected page boundaries for counts through 65. It checks all section
capacity failures, invalid row/file/string inputs, empty units and sequences,
address overflow before any patch, and repeated finalization.

`test-debug --cross-check [--keep]` also produces an original three-function
ELF fixture, as one unit and as two (its first function's, and the other two's
written at the first's sizes). GNU as supplies its machine code and CFI; both GNU
ld and Buster's `executable_write` attach the debug sections, the latter with
its own final layout and address patches, the two units in one descriptor.
Descriptors whose unit counts don't add up, or move or don't match a unit's
`.debug_addr` header, are refused. The native fixture also checks
lane-count identity, poisoned prior output, malformed descriptors and unchanged
caller bytes. `readelf` reads the sections,
GDB sets a breakpoint by source file and line and checks all three stack
frames, and `perf record --call-graph dwarf` plus `perf script` must report a
single sampled leaf-to-outer-to-start call chain with its source line. External
command failure, missing samples or missing consumer tools fail the check.
This validates the new debug bytes and native writer attachment with real
consumers; GNU as remains the fixture's unwind-information producer.

The cross-check also writes the fixture's code, imported from GNU as's
object, as the object writer's object with the units relocated: one unit,
and the two in one descriptor. GNU ld's and lld's links of it must hold the
five debug sections of GNU ld's link of the fixture, byte for byte, and the
same gdb and perf checks run on them.

`test-object-writer` attaches a unit of each unit's functions, in a shuffled
order, to the objects of test-link's sets and of the link made by hand, as
one unit and as two, with and without function sections. It works each
object's DWARF out again from the descriptor: the sections after the
sections of atoms, their bytes with the fields and address slots zeroed, and
every relocation. It also checks the 50 changed descriptors `object_build`
must refuse, and an IFUNC's. With `--cross-check`, GNU ld, lld and mold link
the objects of two sets into programs that run. `llvm-dwarfdump --verify`
must pass each program's DWARF, which must be the objects' contributions
relocated: each field holding its section's contribution's offset plus what
it held, and each address its function's in the program's `.symtab`.

The [required 9700X run for PR #329](https://github.com/buster14a/buster/actions/runs/39937746848)
passed on October 23, 2026. It tested merge result
`b053b9a7a429a5f26f8b9f3c940b491e942f161e`, combining submitted head
`7966b9f3fa87b4d3a71e0cc96262ef009c1a23ee` with main
`6d79b50760b1e93f74d0abd8f2f20b4d6f2b081a`. All 47 test commands passed,
including 103 native debug checks, GDB and perf for both GNU ld and native
output, and 48 loaded-segment mapping checks. The executable, dynamic, static,
foreign and no-recursion checks also passed. This is merge-result correctness
evidence; the workflow's single emitter timing is not repeated CPU-2 performance
acceptance or a whole-compilation measurement.

A separate build of the exact submitted head, from a 149-file source manifest,
also passed `test-debug --cross-check --keep` under the shared lock on CPU 2.
It passed the emitter and protected-tail checks, all 103 native attachment
checks, and the GDB/perf checks for both GNU ld and Buster output. This is
standalone-head consumer evidence, separate from the hosted merge result.

## Remaining integration

[#395](https://github.com/buster14a/buster/issues/395) attaches several units
through `executable_write` (above), writes them into relocatable objects
(`ObjectOptions.debug`, which the C driver's `-c -g` used until #5156) and keeps other compilers' DWARF
through `link-foreign` (the driver's contract, [Debug information](foreign-driver.md#debug-information)); `Link`
still has no debug-section atom classes, since those sections are built whole
beside it.
This module does not modify the assembler-owned CFI/section adapter in #233.

The producers of frames and rows that this module served on `main`, Tier 0's
prologues and epilogues (#303) with their published frames (#395), the native
unwind module that read them, and `streaming.c` (#88), which wrote a Tier 0
program's units as it compiled, went with the C compile path (#5156). Main
still merges other compilers' `.eh_frame` and indexes it with
`.eh_frame_hdr` (`link-foreign`).
