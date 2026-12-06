# DWARF source lines, C values and final addresses

`src/buster/compiler/debug.c` supplies a bounded part of [#88](https://github.com/buster14a/buster/issues/88):
DWARF 5 function names, ranges and source lines. It emits `.debug_info`,
`.debug_abbrev`, `.debug_line`, `.debug_addr` and `.debug_rnglists` in DWARF32
format for Linux x86-64. This core interface remains independent of C types and
storage allocation. The C producer adds types, variables and lexical scopes for
`-g` as described below, with Tier 1's expanded callees as inlined subroutines
(#2541 step 3, "Optimized Tier 1 values"). Unwind instructions
use the separate frame-event interface.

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

The C producer (`check_debug_build`) uses `debug_prepare` followed by
`debug_emit`. Preparation validates and measures once into a stack-held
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

## C types and values (`-g`)

`c_check_debug_values.c` enriches the core producer for [#1114](https://github.com/buster14a/buster/issues/1114).
It emits a DIE for each qualified `TypeId` the unit's roots reach
(`check_debug_value_roots`, #2531): its file-scope declarations that define
what it emits (a function's body, an object's storage) and everything inside
them, and the file-scope typedefs those bind (the checker's bindings,
`CheckInput.declarations`), and those that such a typedef binds in turn. As in
clang's DWARF, a prototype, an extern declaration, a typedef, a tag or an
enumeration that nothing defined in the unit names gives it nothing, and a
global variable is described where the unit defines it. The DIEs are base and
pointer types, fixed and incomplete arrays, records and unions (with byte or
bit offsets), enums and enumerators, function signatures, qualifiers, and
declaration-scoped typedef names. A bounded worklist handles recursive
records without recursion. The types' DIEs come first and are measured alone,
which fixes their CU-relative `DW_FORM_ref4` offsets, forward references among
them included; then every DIE and list is written once, into sections that grow,
and the few references to an abstract instance written later (an inline
instance's callee defined after its caller) are patched once every DIE is
written (#2542). These references need no relocation when units are
concatenated.

Named parameters and locals retain their source declarations through lowering.
Only parameters owned by a function definition contribute named values and
their qualified source types. Names in prototypes, function pointers and other
function-type declarators stay in the checker's records for semantic lookup,
but do not become locals of an enclosing body or independent debug-type roots
(#1688). Their adjusted parameter types remain reachable from the signature.
Tier 0 publishes its final local homes with source-aware output only. The C
producer describes register values with `DW_OP_regx`, and storage with
`DW_OP_bregx` plus the actual home displacement. It does not force a frame
pointer, spill a register value, or otherwise change generated instructions.
Indirect homes for variable-length arrays dereference the saved array pointer;
the variable-length bound itself is currently unspecified in the array type.

Tier 0's `.debug_loclists` restrict a home to encoded source-entry ranges after the
prologue and within the declaration's lexical scope. Shared epilogues and
whole tail-call entries are omitted: those can restore registers or destroy a
frame base. Lexical blocks use corresponding `.debug_rnglists` entries, so
nested shadowed names stop being visible on leaving their scope. Only a scope
that declares an object or a typedef of its own has a block, as clang's do:
LLVM drops a scope without children and gives the children of one that holds
only scopes to its parent, and so does `check_debug_value_own_blocks` (#2543),
which marks those blocks over each function before the writer's walk. A
block that declared nothing cost a DIE, a range list and an object's relocation
and told a debugger nothing: `-c -g sqlite3.c` wrote 24,839 blocks and now
writes 2,139 (clang -O0's 2,120), its object 20% smaller, with 17,397
relocations of `.debug_info` for 40,097, and on the 9700X its `debug` stage
takes 10.5% less and the compile 2.3% fewer cycles ([the
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/lexical-blocks-2543-2026-11-19)). The ranges
use the existing function address table. They are derived after branch sizing,
not from estimated instruction lengths.

Ordinary defined globals, file statics and block statics use `DW_OP_addr`,
relocated against their actual definition's atom and symbol offset. Debug
construction therefore follows data publication. A data-only translation unit
also retains its variable definitions. Multi-unit linking remaps these
references separately from reference binding, preserving replaced weak
definitions just as it does for function debug addresses.

`NativeDebugExtra` describes the additional `.debug_info` section-offset and
definition-address fields. Its two sorted, nonoverlapping columns remain
caller-owned through emission. Section offsets target range or location lists;
address fields target ordinary object definitions. The native executable
writer patches copies after layout. The object writer emits `R_X86_64_32` and
`R_X86_64_64` relocations against section symbols, with zeroes in the relocated
fields and their values in relocation addends. The optional sixth section is
omitted for producers which supply only the five core sections.

**Limits:** Thread-local, unresolved and common symbols without a published
ordinary object definition have no location. Values before initialization are
not guaranteed meaningful. Each function still has one source file: an inlined
subroutine is described where its call is in it. Tier 1's additional bounds are described
below; a named, typed value without a proved location remains unavailable.

`test-check-debug --cross-check` compares GDB reads against a fixture's own
printed values: integer and floating parameters, pointers, arrays, recursive
records, bit fields, unions, enums, typedefs, shadowing, statics, and aligned
and dynamic frames. It checks native executables, `-c -g` objects linked by
GNU ld, lld and `link-foreign`, and merged data-only units, together with
`llvm-dwarfdump --verify` and scalar/vector/lane determinism.
It also compares an original nested prototype/function-pointer fixture with
Clang's DWARF: function-type parameter names and otherwise unused prototype
qualifiers are absent, while real parameters, locals, their qualifiers and
callback signatures remain. The two Buster paths emit identical objects.

### Optimized Tier 1 values

With `--tier1 -g`, the typed-to-IR bridge retains an optional debug sidecar:
each IR instruction's original typed entry, each retained stack object's
original local, and source assignment identities. SSA promotion, optimization,
splitting and scheduling preserve or explicitly discard these identities.
Generated instructions have no invented source position. Inlined callee locals
do not become caller locals. An expanded callee's instructions take origins past
the function's own entries, an instance's (`IrDebugInline`, #2541 step 3): the
location proofs read them as the instance's outermost call, the rows as its
callee's entries (its lines, in the callee's file), and `check_debug_values`
writes each instance whose call has a place as a `DW_TAG_inlined_subroutine`
nested in the lexical block of its call and in its parent instance, its ranges
its code's spans, its `DW_AT_call_file` its call's file. Its abstract origin is
the callee's abstract instance (a `DW_TAG_subprogram` with `DW_AT_inline`, its
parameters and automatic locals and no code, written before the out-of-line
one), not the out-of-line `DW_TAG_subprogram`: a reader takes an attribute an
entry lacks from its origin, and gdb 18 (and CI's) takes the inherited
`DW_AT_low_pc` over the instance's `DW_AT_ranges` and drops it. A callee's
locals are the caller's past its own (#2541, `BUSTER_IR_DEBUG_BIND_INSTANCE`),
of their callee's form, their assignments and regions at the instance's origins
and a parameter's initial binding its argument's value: the value proof reads
each at a record's origin in its instance (an inner instance's code at its call
there) and not outside the instance, as it reads the function's own at the
record's entry, and the instance has a `DW_TAG_formal_parameter` or a
`DW_TAG_variable` with that location list for each one with a proven location
(its abstract instance names the others). A function every call of
which `--tier1` expanded and nothing else keeps (a dead one, `-c` only) has no
rows, address or `DW_TAG_subprogram` of its own under `-g`, its abstract
instance alone (`CheckProgramRows.dead`), so `-g` changes no code.
The emitter's record origins and the post-scheduler's final permutation carry
the surviving identities to the actual machine records. Source rows therefore
describe surviving statements, including suspended callers' call sites.
Optimization can still remove a statement or move its instructions.

`c_check_tier1_debug.c` publishes locations only from concrete machine evidence:

- A whole retained source object uses its actual frame row and displacement.
  The producer checks the instructions establishing the frame base and rejects
  a body write that invalidates it. The check uses final scheduled order;
  teardown writes are exempt only in a contiguous epilogue ending in an
  actual return, where no frame home is advertised. A branching prologue
  remains unsupported by this bounded proof. This covers fixed objects in red-zone,
  frame-pointer and realigned frames when their base stays stable. A split
  object cannot acquire a whole-object home by choosing one surviving piece.
  A row shared with another object or compiler temporary needs an additional
  proof: one explicit start/end lifetime pair in one IR block, a complete
  direct store of at most eight bytes, and a successful emitted-code
  certificate. Final scheduling shrinks that interval; a foreign overlapping
  frame write closes it. Repeated or interblock lifetimes remain unavailable
  for shared rows.
- Scalar source bindings require a normal scalar of at most eight bytes,
  without an escaped address or volatile access. Assignments confined to the
  original entry source block, with no edge back into that block, use ordered
  assignment events. Other blocks use
  sparse source windows witnessed by real local reads or direct assignments.
  A window names the exact reaching SSA value or source-width literal, ends at
  an assignment, lifetime or original block boundary, and requires a surviving
  exact block map. SSA witnesses with an undefined reaching phi are omitted.
  No debug-only read or phi is inserted to keep it available.
  A checked machine definition establishes its SSA value only after the full
  emitted sequence completes, including a call's return-value copy. Decoded
  copies, spills, reloads, clobbers and overlapping writes then update its
  concrete register and compiler-row carriers. A snapshot loaded from a source
  object keeps its own value identity when that object later changes.
- A join or loop value can use an existing semantic phi. The complete
  emitted-code certificate must prove its register at the defining block's
  entry on every incoming edge, after successor-placed edge copies. Memory-only
  phi entry carriers remain unavailable. Final scheduling cannot reopen a phi
  register that a moved successor instruction has already overwritten. Each
  fresh block entry and repeated machine definition invalidates older copies
  of that static value, including private spills from an earlier iteration.
  The machine CFG intersects facts at every predecessor and reaches a fixed
  point before publishing ranges.
- Ordinary scalar integer, pointer, `float` and `double` parameters can start
  in their ABI input registers, including at the exact function entry. An
  incoming stack parameter has no such seed. At a call instruction, only a
  proved callee-preserved register or private compiler frame row can describe
  a suspended caller's scalar; a caller-clobbered register cannot. A row
  shared with an addressable object loses a cached scalar across a call or an
  unknown pointer write.

The source assignment and the machine carrier are separate requirements.
Source origins restrict when an assignment is visible; an old assignment also
ends when a later RHS has actually completed, so moving an older source origin
after that completion cannot resurrect a stale value. Assignment instructions
themselves and unknown source spans are conservative gaps. Literal bindings
use `DW_OP_implicit_value` with their exact source bytes. Values without a
proved literal or concrete carrier, pieces of split values, and assignments
outside a witnessed source window do not receive a reconstructed value. Lost
block identities and unwitnessed paths remain unavailable. These variables can
still have a retained whole-object home where that separate proof applies.
An earlier window also ends before every later assignment completion in its
original block; a missing, unknown or hoisted later anchor can omit that window.

The CFG emitter runs the full emitted-code certificate when source metadata is
requested, including without `--verify`. Exact regenerated instruction kernels
are necessary but insufficient: the complete value-flow check must also
succeed before definition claims are published. The separate straight-line
emitter has a bounded integer proof: no calls, spills, rematerialization,
fixed-register sequences or transitions, and one uninterrupted register
fragment per interval. Its allocation certificate is followed by an actual
register-owner sweep of every selected operand, scalar regeneration of each
kernel, and exact record and clobber checks. Allocator intervals alone cannot
establish its source values either. Unsupported shapes leave definition claims
absent; independently proved parameter carriers, literals and unique retained
objects can still be described. Debug metadata does not keep a value live,
force spills, select a different frame, or add a scheduling barrier. No debug
sidecar is allocated on a compile without `-g`.

Record ranges become byte ranges only after branch sizing and encoding.
Publication groups them by source local, rejects malformed, overlapping or
out-of-bounds intervals, removes zero-byte intervals, and intersects the result
with the declaration's source scope. It keeps only the ranges the debug stage
reads (#3880): a declaration's or a parameter's local, which the stage finds by
its token, and an expanded callee's, which it reads through its instance. In
RAD's `raddbg_main.c`, 12.4 million of the original 13.0 million Tier 1 ranges
belonged to temporaries. Tier 1 now uses the lowering's token map when it
builds ranges. It checks all objects that share a frame slot, since a
temporary's writes can end a named local's lifetime. It then counts frame
ranges and tracks scalar locations for the locals the debugger can show.
Without a source map it publishes all proved ranges. Proven incoming parameter ranges also
cover entry and prologue PCs. Patchable entry padding shifts the recorded
addresses without making the inserted NOPs part of a body value's range.

The Tier 1 cross-check fixture compares debugger reads with native output for
retained scalar parameters and locals, aggregate and pointer aliases, nested
shadowing, loops, aligned storage, immutable snapshots, reassigned call
results, ABI register parameters, literal values and a computed straight-line
local. Additional scalar fixtures take no local addresses: both branch
arms and their join require different exact assigned values, and a loop checks
its counter, updated value and previous total through three iterations and the
exit. Stops inside a separate callee read the caller's frame, exercising
suspended-call locations. The
suite runs default, scalar, pre-scheduled, post-scheduled, frame-pointer and
no-rematerialization variants, plus objects linked by GNU ld, lld and
`link-foreign`. For each native variant it compares the entry point and every
allocated section with a compile without `-g`, excluding the build-ID note
whose hash includes debug bytes. It also requires whole-file equality between
one and eight lanes. These are regression assertions, not a qualification of
every optimized source shape.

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
The driver's contract ("Debug information") has the rest.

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

## The C driver's `-g` (#395)

`./build/compiler -g -o program file.c` links an executable with a unit of
the program's source functions (`c_check_debug.c`), which
`ExecutableOptions.debug` attaches. Its rows come from three passes, each a
vector path; the first two leave what they can't take to an exact path (an
origin column's raw rows, a line past the function's span):

- **Raw rows**, in `check_program_emit` after branch sizing: each typed
  entry's first record (`Tier0Code.entry_records`) at its byte offset, with
  the token whose lowering wrote it (`CheckProgramLowered.entry_tokens`;
  saved with each lowering task so that an operation's entry takes its own
  node's token, not its last operand's, and a call's its callee's, as GCC and
  clang place a call across lines), kept where the next entry's code
  starts elsewhere: an entry fused into its consumer starts none of its own.
  The prologue's row, at offset 0, takes the declaration's token, and the
  epilogue's the closing brace's.
- **Lines**: a row's token's presumed line, as the diagnostics place it:
  where its outermost macro expansion was invoked, or where it was written,
  after `#line`. The places of a function's declaration and closing brace
  bound every row's searches: a row between them in one file's range, with no
  `#line` between them, finds its history run, its macro chain's place and
  its line 16 rows at a time over just the function's runs and lines. A row
  from a file the body includes, or past a `#line` inside it, or with a chain
  of more than 8 links, takes the exact path.
- **Kept rows**: those in a file whose file or line differs from the kept
  row before's, and the row where the body starts, whatever its line, which
  the function marks `prologue_end`. A row in another file than the
  function's (an expanded callee's from a header, or a body's statement an
  `#include` put there, #2541) keeps its file (`DebugUnit.row_files`), which
  the line program sets by `DW_LNS_set_file` where it changes.
  A file is one key per name (a hash table of the files' paths and the
  `#line`s' names), so that two `#line`s naming one file keep their rows
  together, and the unit's file table is built by key without comparing
  names.

### Per-function debug work on lanes (#2540)

`check_program_debug_build` reuses the code emission's worker selection rule
for the remaining per-function debug work. A single-source command runs debug
rounds in its existing `LaneFlow`, with the extra workers held under one
worker-budget lease. In a command with several source files, a unit publishes
debug parts on `CheckEmitBoard`; workers that finished their units take those
parts through the same epoch and completion handshake as code emission.
No nested team or extra jobserver slot is created for a unit on that board.
Small units and a one-worker grant use the existing serial invocation.

The row producer resolves and compacts independent function slices. Before
dispatch, the calling thread prepares each loaded source-data record's line
index, since its lazy initialization writes the preprocessor's shared arena.
Cached failed include probes have no source data and are skipped. A failed
preparation keeps that pass serial. Each raw slice has sixteen rows of private
slack for the vector compactor's full stores; keys and lines compact in place. Once
every worker finishes, the caller packs the slices and assigns file numbers
in body order, visiting each declaration, its inline call sites, and then its
kept rows. Scheduling therefore cannot change the file table or line program.

The value writer keeps the unit's type closure, type offsets and file-scope
entries on the caller, then writes contiguous body partitions into private
section streams. Parts share prepared immutable tables; their traversal
stacks, span indexes, stream growth and failure state belong to the part.
Bodies that share source tokens, such as `target_clones` copies, stay in one
partition. Joining in body order establishes the final section bases and
rebases range/location references, relocation descriptors and abstract DIE
offsets before forward references are resolved. Neither a worker's completion
order nor its identity changes the published sections.

All borrowed inputs remain live and unchanged through the completion
handshake. Optional parallel storage is released after the join; an allocation
failure rolls back the build and retries the same producer on the calling
thread. A worker startup or pinning failure drains only unclaimed tasks.
The regression suite compares all six debug sections, relocation tables and
complete ELF objects across lane counts, including the units-board path.
Target-host performance for this parallel split is not yet measured.

The lowering and its loop over tasks are each compiled twice from one
always-inlined body (`check_program_lower_body`, `check_lower_drain_body`):
`check_program_lower` and `check_lower_drain`, which every compile without
`-g` runs, keep no tokens, and `check_program_lower_sources` and
`check_lower_drain_sources`, `-g`'s, keep them. The flag is a constant in
each, so that the plain copies are the code a compile ran before this
feature. It cost every compile while it was a value: clang kept the flag and
the tokens' column live across the lowering's loops and spilled more, and a
branch on it at every entry cost about as much as the store it skipped, as
did saving the token with every push and restoring it at every pop. Only
`-g`'s drain sets each task's token as it pops it: an expression's node's, a
statement's own, or for any other task the one it was pushed under. The
tokens settle lazily (`check_lower_settle`): when the token changes, the
entries written and the tasks pushed since it last changed take it, so that
no entry or push spends anything on them. The helpers both copies share only
test the flag where a call or an initializer part changes the token in the
middle of a task, and at a function's start and end. Each copy inlines the
tasks' work as clang inlines it into code it compiles once (six task
functions are `always_inline`): with a call in each copy, it left them out of
line, and a compile without `-g` took 2% more cycles. The copies inlined the
scalar validator too until #569, which calls `tier0_validate`'s vector path
out of line, once per function. The
emission reserves the raw rows and writes each function's out of line
(`check_program_emit_reserve_rows`, `check_program_emit_body_rows`). On the
9700X, a compile without `-g` of a generated program of 31,269 lines retired
0.004% more instructions than main, took 0.42% more wall time and wrote
main's executable; with `-g` it took 7.2% more
([the record](https://github.com/buster14a/buster-performance/tree/fec2430fdab625676f82a1226607b3ca885b1288/docs/measurements/c-driver-dwarf-395-2026-10-25)).

What `-g` adds to the emission is mostly its copy of the lowering (#456). On
`benchmark-check-debug --only emit`'s program (2,000 functions, 101,493 typed
entries, 60,031 raw rows), the emission with the raw rows took 4.76 and 4.41%
longer than without on the 9700X, in two series of five processes (each the
median of the processes' changes, every process timing both; the first series'
times had medians of 6.318 and 6.055 ms), and retired 6.24 million more of its
132.2 million user instructions. The copy that keeps the
tokens is 5.61 million of them, about 28 for each of the 197,000 tasks the
lowering pops, which settles the entries and tasks since the pop before and
picks the next token; the raw rows take 0.54 million, Tier 0's entries' first
records 0.10 million, and their room nothing measurable. The 1.1 to 1.2% that
#426 measured with `-g` in a unit of its own compared two lowerings that both
kept tokens: there the benchmark ran in that unit, whose lowering saved the
token with every push and set it at every pop, rows or none. Of the cheaper forms tried, reading the settle's
columns and bounds once (clang read them again after each store through the
writer) saved 0.33 million instructions, but on the 9700X it left the emission
with the rows as long and moved the plain loop's code, which then took 0.8%
longer; doing the work before the pop, or out of line, retired more. The cost
stays `-g`'s
([the record](https://github.com/buster14a/buster-performance/tree/6e5eec7b1354d03073684fe52a82ebc1dcd10f2d/docs/measurements/debug-row-emission-456-2026-10-26)).

A function is named by its identifier, at its declaration's line, in the
file of its declaration (a header's for a function a header defines, a
`#line`'s name after one); the unit's first file is the translation unit's.
`-c -g` writes the same unit into the object, relocated against the
functions' sections ("Relocatable objects" above). `test-check-debug
[--cross-check]` checks the raw rows and the lines against their exact
paths and the kept rows against what keeping means (at `PROT_NONE` pages), the lines
against `pp_presumed` on fixtures and generated programs, the fixtures'
functions' rows, and with `--cross-check` the executable through
`llvm-dwarfdump --verify` and gdb: a line's breakpoint, a function's on its
first statement, a step over an untaken branch and a backtrace's lines, the
header's function in the header. The fixture's `-c -g` object must be the
same bytes by both paths, its DWARF the executable's but at its relocations'
fields, and `llvm-dwarfdump --verify` must pass it. Linked by `cc` through
GNU ld and through lld, and by `link-foreign` from GCC's driver's line, it
must make programs that run and read alike in `llvm-dwarfdump` and gdb.

With several source files (#152), `-g` links an executable of the units'
DWARF, one unit each (#779): each unit builds its own on its lane as `-c -g`
writes it, keeps it with its link, and the units' merge lays their
contributions out in the command line's order and moves each one's four
fields by where its contributions start, as a linker relocates them
(`docs/translation-units.md`, "The DWARF"). `test-check-debug --cross-check`
links two units so, by `--lanes` 1 and 8 and by each path into the same
bytes, which `llvm-dwarfdump --verify` passes and gdb reads: each unit's
functions and lines in their own files, backtraces across the units.

## Prepared C debug emission (#606)

The [October 27 qualification record](https://github.com/buster14a/buster-performance/tree/ba3d5f0de24d1fd36032d5c0903c750f9ba746b4/docs/measurements/debug-plan-606-2026-10-27)
compares compiler code `7a110797` with main `92c025e7` on the approved 9700X.
The ordinary C path now prepares once and emits once, with a 160-byte stack
plan and no additional heap storage. Its validation and sizing each traverse
the retained rows once rather than twice; writing still traverses them once.
An instrumented one-executable comparison counts every traversal and separates
validation, sizing and writing from source-line mapping and object output.
The complete debug-building boundary falls from 6.445 to 6.315 ms for SQLite,
2.577 to 2.539 ms for long functions, and 4.828 to 4.587 ms for many small ones.

All 144 measured fresh compiles and 24 warm-ups succeed; their complete object
pairs are byte-identical, with and without `-g`, including DWARF relocations.
Peak RSS is essentially unchanged. Complete `-g -c` time is 157.284 → 157.972 ms
for SQLite, 98.417 → 95.934 ms for long functions, and 149.927 → 148.518 ms for
small functions. The corresponding no-debug controls move similarly: this
single-placement comparison does **not** establish a general complete-compile
speedup. The record retains paired ranges, all controls and diagnostic limits.
The target's debug/debugger, C integration, encoder and source call-graph checks
pass; focused ASan/UBSan, guarded-capacity and deliberate-fault checks pass too.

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
With `-g`, `sqlite3.c`, Lua and musl have 21% of Tier 0's rows and 7% of Tier
1's written this way; 54% and 75% of all their rows fit no special opcode, and
a function's first row seldom does.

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
`.debug_addr` header, are refused. The native fixture also checks scalar/vector and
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
(`ObjectOptions.debug`, the C driver's `-c -g`) and keeps other compilers' DWARF
through `link-foreign` (the driver's contract, "Debug information"); `Link`
still has no debug-section atom classes, since those sections are built whole
beside it.
This module does not modify the assembler-owned CFI/section adapter in #233.

The merged [Tier 0 PR #303](https://github.com/buster14a/buster/pull/303),
rechecked on main at `9857e71781447f697da87809f3262b15a82145f6`, contains real
prologue and epilogue production. `Tier0Frame` records the frame size and
callee-save mask; `tier0_emit_prologue` pushes those registers and reserves
the frame, and `tier0_emit_epilogue` reverses both. `Tier0Code` exports
instruction records, branch columns, symbolic references, status and each
typed entry's first record (`entry_records`), which the C driver's `-g` turns
into byte offsets after branch sizing and source rows ("The C driver's `-g`"
above). It also publishes its frame (`frame_saved`, `frame_size` and
`frame_pointer`, #395), from which the [native unwind module](unwind.md)'s
`unwind_tier0_frame` takes the record ends of the saves, stack adjustments and
restores, and the C driver writes every function's unwind table, by default as
clang does ("The C driver's unwind tables" there). The module's analyzer, which
derives bounded fixed-frame events from the records instead, stays an opt-in
consumer, and the tests' check of the published frame; it does not decode
emitted bytes or repeat the producer's generic validation.

Main already merges `.eh_frame` and indexes it with `.eh_frame_hdr`, including
scalar/vector validation and runtime unwind tests. The native unwind module
supplies per-function CIE/FDE contributions for that existing path; its guide
records validation and measurement status. `streaming.c` (#88) writes a Tier 0
program while it compiles, in the data-first segment order, with these
sections: a unit per 256 functions, made as they compile and finalized at
their addresses, written after the units before it. `test-streaming
--cross-check` has `llvm-dwarfdump --verify` check the units together, gdb
give every frame its function's line and perf's samples lines; the linker
design's "Streaming the output" has the comparison against writing at the
end. Its programs are generated typed streams, without source tokens, so its
rows stay a line per function. The direct path's executable of the same code
takes the same units through `executable_write`, which finalizes each at its
functions' places.
