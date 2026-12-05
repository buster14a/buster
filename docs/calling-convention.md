# The System V calling convention

`src/buster/compiler/calling_convention.c` is
[#137](https://github.com/buster14a/buster/issues/137)'s System V AMD64
calling convention: where each argument and result of a call, or of a
function's entry, is passed, as data for Tier 0's code generator
([#136](https://github.com/buster14a/buster/issues/136)), which emits every
instruction. It is contract 3 of
[the coordination comment on #135](https://github.com/buster14a/buster/issues/135#issuecomment-6293200394),
and it builds on contract 5, [#132](https://github.com/buster14a/buster/issues/132)'s
type table (`c_types.c`, `docs/c-types.md`): it classifies `TypeId`s and reads
their sizes, alignments and members from the table's columns.

The reference is clang 23 on x86-64 Linux, as
[#154](https://github.com/buster14a/buster/issues/154) decided. clang's
`X86_64ABIInfo` (`clang/lib/CodeGen/Targets/X86.cpp`: `classify`, `merge`,
`postMerge`, `classifyArgumentType`, `classifyReturnType`, `getIndirectResult`,
`getIndirectReturnResult`, `computeInfo` and `EmitVAArg`) decides how each
value is passed, and LLVM's `CC_X86_64_C` and `RetCC_X86_64_C`
(`llvm/lib/Target/X86/X86CallingConv.td`) place what clang leaves to them.
Their sources were read for these rules; none of them is copied. This
document's statements about them were checked against their sources at
`llvmorg-23.1.3` and against clang 23.1.3's output. Where clang and GCC pass a
value differently, the module follows clang: "Where GCC passes otherwise"
lists the cases found so far. `test-calling-convention` checks the module
against a transcription of clang's classifier and against fixtures read from
clang's IR, and links code generated from its locations with C that clang and
GCC compiled (see "Tests").

## What Tier 0 gets

Data, not instructions:

- **Classes, per `TypeId`, in a column.** `abi_initialize` pushes the table's
  columns from an arena, sized for the type table's capacity
  (`abi_capacity_bytes`: 42 bytes a type, and 448 for the columns' alignment),
  and copies the immutable builtin ABI facts; it fails, leaving the arena as it was, if
  the arena can't hold them. `abi_classify_all` then classifies every complete
  type the table has that isn't classified yet. Each type gets its row of
  classes, its pass bits, its stack slot's size, its canonical alignment, its
  result, and what passing needs of clang's LLVM type for it (see
  "Representation"). `abi_classes(abi, type, named)` gives a type's two
  classes as a named argument or a result sees them, or as an unnamed
  (variadic) argument does.
- **Locations, per call and per function entry.** `abi_assign` takes many
  calls' signatures as columns (`AbiSignatures`: each call's result type, its
  argument count, how many of them are named, whether the callee's type has
  `...`, and every call's argument types one after another) and writes each
  argument's `AbiLocation` and each call's `AbiCall`: the size and alignment
  of its argument area, the general and vector registers its arguments use
  (the hidden pointer's among them) and its result. A function's entry is the
  call of its own type; the callee finds each stack argument 8 bytes further
  from `rsp` than the caller put it, past the return address.
- **Results:** `AbiReturn`, per type in the table and in each `AbiCall`:
  nothing, registers (rax and rdx, xmm0 and xmm1, st0 and st1, the vector
  registers LLVM splits a vector into, or those of the elements it scalarizes
  one into: rax, rdx and rcx, or xmm0, xmm1 and st0), or memory, whose address
  the caller passes in rdi and the callee returns in rax.
- **al.** A variadic call sets al to an upper bound on the vector registers
  its arguments use; `AbiCall.vector_registers` is LLVM's exact count.
- **Variadic functions:** the register save area's layout, `va_list`
  (`AbiVaList`), where `va_start`'s offsets start (`AbiCall`'s register
  counts), and `abi_va_arg`, `va_arg`'s plan for a type (see "va_arg").
- **The constants:** the argument and result registers, the callee-saved set,
  the red zone, the stack's alignment at a call and the save area's offsets
  (see "Registers and constants").

#136 emits the call sequences, prologues, epilogues and `va_arg`'s code from
these. Before it assigns a call it classifies its types and refuses two kinds
of type the module can't place: `UNSUPPORTED` ones (see "Pass bits") and ones
of 4 GB or more, whose stack size is `UINT32_MAX`. The table is the code
generator's: it classifies after the front end has made the types, and a tag
once it is complete (the type table's columns never change once written, but
a tag's at its completion). Lanes may read the table while none writes it.

A transparent union passes as its first member: clang classifies an argument,
a parameter and `va_arg`'s type that is one as the member
(`useFirstFieldIfTransparentUnion`), but a result as the union, as it does a
struct that holds one. The table keeps the union's own row, which those take,
and the code generator gives `abi_assign` and `abi_va_arg` the member's type
(`check_lower_passed_as`; the checker guide's "Transparent unions (#147)").
A union aligned or packed otherwise than its member has a slot of its own
(`AbiTable.transparent`): the per-call kernel, `abi_assign_lanes`, assigns
the member's registers (its eightbytes, a pair's two or a vector's one), and
where clang has none for them the union's byval slot, or the member's
alignment for an aggregate member in memory. An atomic scalar instead keeps
its uncounted value's registers and overflow slot; an atomic long double
keeps its 16-byte stack slot. These value slots never copy the larger union
whole. Named wide vector arguments of variadic calls also occupy their
vector value's slot, while unnamed wide aggregate members use a byval slot
of the union's bytes.

The locations preserve the member's transport independently of the union's
object size. Eightbyte pairs and split values past 16 bytes carry only the
first 16 (`BUSTER_ABI_FLAG_FIRST`, #1844). A single scalar or vector uses
`PREFIX` when the union's slot is larger than its payload: bit 7 of the
location's flags tags the exact byte count in bits 0–6, with no independent
flags. This includes LLVM's 24/40/48/56-byte vector payloads; their value
slots round up to 32/64 bytes. `abi_location_flags` and
`abi_location_size` decode the tagged form for Tier 0, Tier 1 and the
interpreter's native bridge, keeping `AbiLocation` eight bytes. A packed
union that changes alignment without growing preserves the full member
payload. Unsupported member representations, such as an atomic vector
LLVM splits beyond the target's registers, retain their existing named
boundary. Signatures arranged before a late transparent attribute use
ordinary ABI aliases; these extra rows belong to the code generator and
are not additional types in `TypeTable`.
A member in memory may be `LARGER` (#3400): `getIndirectResult` reads its C
size and alignment, not its copy's, and the byval slot is the union's bytes
(a union is never `LARGER`: clang lays it out in its own bytes), so a `GROWN`
member is the integer of its C size once clang has no general register, in
the register LLVM has left or an 8-byte slot, as it is alone. clang 23.1.4
passes `union __attribute__((transparent_union, aligned(16))) { struct
__attribute__((packed)) { _Atomic(struct { long x[0]; }) z; } g; }` after four
longs, a `nullptr` and an `__int128` as `i8` in r9.

`vector_bytes`, which `abi_initialize` takes, is the widest vector register
the generated code may use: 16, 32 or 64 (no AVX, AVX, AVX-512F), clang's
`AVXLevel` (`getNativeVectorSizeForAVXABI`). It decides how vectors of 32 and
64 bytes pass, and it belongs to the generated code's ISA, not the host's.

`AbiSignatures.variadic` is a call's own: LLVM's assignment depends on whether
the callee's type has `...` even where the call passes nothing past the named
arguments. In C17, clang calls a function without a prototype as a variadic
one with every argument named, and sets al, unless an argument passes in a
register wider than 16 bytes (`isNoProtoCallVariadic`; clang 23.1.3 calls
`f(d, 1)` for `void f();` as `void (double, i32, ...)` with al 1, and
`f(v, 2.0)` with a 32-byte vector `v` as a call that isn't variadic).

## Representation

### Classes and rows

The classes are clang's (`X86_64ABIInfo::Class`), in its order: `INTEGER` 0,
`SSE`, `SSEUP`, `X87`, `X87UP`, `COMPLEX_X87`, `NO_CLASS` and `MEMORY` 7. A
type's two classes, its low eightbyte's and its high one's, are an
`AbiClasses` byte: the low one in bits 0 to 2 and the high one in bits 4 to 6.

clang classifies a member at its offset within the outermost aggregate: the
offset decides which eightbyte gets its class and whether it straddles both.
So each type is classified once into a **row**: its classes at each byte
offset 0 to 15 of an enclosing aggregate of at most 16 bytes (row[0] is the
type's own). Sixteen offsets are every place where clang's recursion can ask
for a type's classes and use them:

- an aggregate passed in registers is at most 16 bytes, or larger and SSE,
  SSEUP: a struct whose named members are each as large as it is, a union, or
  an array of one element, all with their members at offset 0;
- every other aggregate larger than 16 bytes is MEMORY whatever its members'
  classes, or, if it is an array, NO_CLASS without a look at its elements
  (see below), so a type's classes at an offset past 0 where it would end
  beyond 16 bytes change nothing: its row holds MEMORY there
  (`BUSTER_ABI_IN_MEMORY`);
- a member of no size can also be at 16, the end of a 16-byte aggregate,
  where it has its classes at 0 (the row is read modulo 16), unless it is
  `END_MEMORY` (see "Records and arrays").

A record's or an array's row is then a merge of its members' rows, each
shifted by its member's offset: n members cost n merges of a row whatever the
nesting, since a nested record's row is already folded.

MEMORY is canonical: a pair with MEMORY in either half is MEMORY in both
(0x77). clang passes an argument whose low class is MEMORY in memory whatever
its high one, and an aggregate with a member that has MEMORY in either half
stops merging there and ends with MEMORY in its low class after `postMerge`;
so one byte value means "in memory" everywhere. clang's `merge` asserts that
the accumulated class isn't MEMORY, since its loops stop at it; the module's
`abi_merge_class` makes MEMORY absorb on either side instead, as the vector
fold needs, since it doesn't stop. `abi_post_merge` is clang's `postMerge` as
Linux has it, with revision 0.98's rule that an `X87UP` not preceded by `X87`
is MEMORY (`honorsRevision0_98` holds everywhere but on Darwin).

### Pass bits

`AbiTable.pass` says how a classified type is passed, from its classes and
what it is (`abi_finish`):

| Bits | Name | Meaning |
| --- | --- | --- |
| 0 to 3 | `LOW_INTEGER`, `LOW_SSE`, `HIGH_INTEGER`, `HIGH_SSE` | the register class of each eightbyte passed in a register; a high eightbyte without a low one (padding) passes alone |
| 4 | `VECTOR` | SSE then SSEUP: one vector register holds the value's payload (`abi_vector_payload_bytes`: the value, or a record's `<size / 8 x double>`, see "Where clang's LLVM types decide") |
| 5 | `WIDE` | a `VECTOR` whose payload is past 16 bytes, in a YMM or a ZMM register (`abi_vector_register_bytes`) |
| 6 | `MEMORY` | on the stack as an argument: the classes MEMORY, X87 and COMPLEX_X87 |
| 7 | `UNCOUNTED` | MEMORY by its class, but a scalar clang passes as its value, in a register clang doesn't count, or on the stack once LLVM has none: `nullptr_t` and `_Atomic` scalars |
| 8 | `IGNORE` | nothing to pass: both classes NO_CLASS (an empty struct, a struct of unnamed bit-fields) |
| 9 | `PAIR` | one 128-bit integer value (clang's `i128`), which LLVM never splits between a register and the stack; with a NO_CLASS or SSE high eightbyte too (an `i128` a union stores), which clang counts and passes as two INTEGER eightbytes |
| 10, 11 | `SIGN`, `ZERO` | clang's `Extend`: the caller extends the value to 32 bits; for a result, what clang's IR asks of the callee, which LLVM's x86-64 code doesn't do (see "Extension") |
| 12 | `AGGREGATE` | clang's `byval`: in memory as an argument, a copy on the stack (or an integer value: see "Two counts") |
| 13 | `END_MEMORY` | a type of no size that is MEMORY at offset 16 though not at 0 |
| 14 | `UNSUPPORTED` | what the module doesn't place as clang and LLVM do, which the code generator refuses: an `UNCOUNTED` value LLVM splits into more parts than a location holds, as no class says (an `_Atomic` vector wider than 16 bytes and than the target's vector registers, or one LLVM breaks into its elements, and an integer of more than 128 bits); a vector SSE, SSEUP by its classes that LLVM breaks up (of bools or of `_BitInt`s narrower than a byte, of long doubles, of two or more `__float128`s, of `_BitInt`s wider than 128 bits), and a record or an array of one such member, which clang passes as it; and one of `_BitInt(128)`s, whose `i64`s LLVM puts in general registers once clang has no vector register for it; a type holding a `LARGER` one that clang lays out otherwise than the C type, or whose LLVM size the module doesn't keep; and one whose INTEGER high eightbyte clang reads as an `i128` from offset 8, under an SSE or NO_CLASS low one (see "Where clang's LLVM types decide") |
| 15 | `CLASSIFIED` | the row and these bits are in the table |
| 16 to 18 | `VALUE` | the kind of value a scalar in memory passes as: a general register (`GENERAL`), two (`PAIR`), a vector register (`VECTOR`), x87's (`X87`), which always goes on the stack, so that such a type isn't `UNCOUNTED`, or two halves, each in a general register while one is left and then on the stack (`HALVES`: a `<1 x i128>`, which LLVM splits as it never does an `i128`) |
| 20 to 25 | `ALIGNMENT` | the log2 of the stack slot's alignment: 3, or the type's own if larger (an aggregate's own, an `_Atomic` one's canonical type's, a scalar's value's natural one) |
| 26 | `EMPTY` | a type of no size: in memory it takes an 8-byte slot, or none as an `i0` (see "Two counts") |
| 27 | `LOW_GENERAL` | the low eightbyte, SSE by its class and counted so by clang, goes in a general register: clang's type for it is narrow and the high part's isn't aligned to 8, or it is a union's 16-byte `fp128` (see "Where clang's LLVM types decide") |
| 28 | `GROWN` | a `LARGER` type of 8 bytes or less, aligned to 8 or less, whose copy takes more than 8 bytes, so that its slot depends on clang's count: a `byval` copy of `stack_bytes` while clang has a general register free, and once it has none an integer of its size (`getIndirectResult`), in a general register LLVM has left or 8 bytes of the stack |
| 29 | `LARGER` | clang's LLVM type for it is larger than its C type, and `stack_bytes` that type's size, which a `byval` copy takes, rounded up to 8: an `_Atomic` of a type of no size, and a struct that ends in one running past its end (see "Where clang's LLVM types decide") |
| 30 | `SMALLER` | clang's LLVM type for it is smaller than its C type, and `stack_bytes` that type's size, rounded up to 8: a vector whose elements LLVM packs in memory (of bools, of `_BitInt`s narrower than a byte, of long doubles), whose objects clang makes that small though `sizeof` says more. A copy of it takes those bytes, and so does what a callee stores through a hidden pointer; the rest of the C type is padding (see "Where clang's LLVM types decide") |

Beside the pass bits, per type: `stack_bytes`, the slot's size (the type's
size, or a `LARGER` or `SMALLER` type's LLVM size, rounded up to 8; 8 for a
type of no size, as LLVM gives a `byval` of no size 8 bytes; `UINT32_MAX` for
4 GB or more), `alignment_log2`, its canonical alignment (an aligned typedef
looked through, as clang's canonical types have no typedefs, an array's
element's, and an `_Atomic` type's as of its value without one), and
`results`, its `AbiReturn`. An aligned typedef (`ALIGNED`) passes as its base:
`abi_copy` gives it its base's row, bits, slot, result and LLVM type.

An uncounted atomic vector uses its legalized register type's overflow slot.
Genuine short vectors widen to a 128-bit type, including a single `_Float16`
or `__bf16`, so their slot is 16 bytes aligned to 16 even when the memory
object is smaller. A vector of a single ordinary scalar of at most 8 bytes keeps that scalar's
8-byte slot, and a builtin-bool vector keeps its integer representation.
Vectors of an enum backed by bool retain `<N x i1>` and therefore take the
vector slot. This is register spilling, without the `LARGER` copy flag.
`abi_test_atomic_vector_overflow` checks two spilled values after eight
vector arguments and six integer arguments, including the following integer:
16-byte slots put it at offset 32, while the scalar controls put it at 16.
The rule follows LLVM's `getRegisterTypeForCallingConv` and
`CC_X86_64_C` at [LLVM revision 0d261d1](https://github.com/llvm/llvm-project/blob/0d261d1ca552c95a8f007e061c787ac7132fbcbc/llvm/lib/Target/X86/X86CallingConv.td#L477-L554).


### clang's LLVM types

Some of clang's and LLVM's choices follow from the LLVM IR type clang gives a
C type, not from its classes (see "Where clang's LLVM types decide"). Two more
columns keep what those choices need, which `abi_finish` works out from the
members' own:

- **`storage`**, a byte: the log2 of the type's alignment in LLVM's layout,
  `STORAGE_I128` when its storage at offset 0 is an `i128` (`abi_storage`),
  and `STORAGE_EMPTY` for a record clang's layout counts empty
  (`isEmptyRecordForLayout`: each member a zero-width bit-field or of such a
  record's type). An `__int128` is an `i128` aligned to 16, and so is a
  `_BitInt` of 65 to 128 bits as LLVM stores it; a wider one is an integer of
  its size, aligned to 16, where that is a multiple of 16 bytes, and otherwise
  an array of its bytes, aligned to 1 (`_BitInt(129)` is `[24 x i8]`). A
  struct's storage at offset 0 is its first member's there, and the
  struct is aligned to its members' largest alignment unless `determinePacked`
  packs it (a member off its own alignment, or a size that isn't a multiple of
  it). A struct's bit-fields are stored in access units (see "Bit-fields'
  access units" below), each a member of the struct's LLVM type with an
  alignment of its own. A union is stored as the member LLVM aligns most, then
  the largest, the first of equals
  (`CGRecordLowering::lowerUnion`); a bit-field there is an `iN` of its width,
  or of its type's bits if fewer, rounded up to bytes (`getIntNType`: 121 to
  128 bits make an `i128`). An array, a complex type, an enum and an `_Atomic`
  type take their element's, underlying type's or value's, never
  `STORAGE_EMPTY`. A record larger than 16 bytes gets none, and is
  `STORAGE_INEXACT`: only a type of 16 bytes or less passes by these columns,
  and such a type holds a larger record only as an array of none of them, a
  zero-length array or a flexible array member (a larger record is never
  empty, which takes a size of 0). clang keeps that array in its LLVM type, as
  `[0 x %struct.big]`, aligned as the record, so the array's storage is the
  record's alignment, which counts in the smaller record's alignment and in a
  union's choice of its storage member; the array works it out when it is
  finished (`abi_wide_alignment`: the record's members' storage alignments, a
  bit-field's access unit's among them, a larger record walked in turn on an
  explicit stack, or 1 if packed), and waits in the levels until everything
  the walk reads is classified. The walk keeps the records it has finished,
  a sparse set in scratch memory, and takes each distinct one once, however
  many paths lead to it: `union W1 {W0 a, b;}`, `union W2 {W1 a, b;}` and so
  on have 2^n of them. `union {struct {long a, b; struct {__int128 x;
  long y;} z[0];} s; __int128 i;}` passes as two `i64`s (the struct is aligned
  to 16 and comes first) where `union {__int128 i; ...}` passes as one `i128`.
  A record with a flexible array member and a size gets no storage either
  (`STORAGE_INEXACT`: its members may be classified after it, see "Levels"),
  and the walk takes it as it takes a larger record (`abi_wide_record`), its
  flexible array member as an array of none of its element, whose storage it
  reads or, for a record it keeps none for, walks in turn: `union {struct
  {long a, b; struct {int i; __int128 q[];} z[0];} s; __int128 i;}` passes as
  two `i64`s, as clang 23 passes it. `STORAGE_INEXACT` also marks a type
  aligned past the 2^15 the storage holds, and what holds one: LLVM aligns a
  vector as large as itself, so one of 64 KB or more. An `_Atomic` of a type
  of no size takes its value's alignment as its size, and is refused for an
  inexact one. A vector is aligned as in C, but a
  vector of bools is the integer of its bits clang stores it as (aligned as
  LLVM aligns integers, an `i128` at 128 bits), and one of long doubles or of
  `_BitInt`s narrower than a byte, whose elements LLVM packs, is aligned to
  its bytes rounded up to a power of two (`abi_vector_llvm`).
  Wide
  `_BitInt` storage uses LLVM's memory type: alignment 16 for sizes divisible
  by 16 bytes, and a byte array aligned to 1 otherwise. An enum backed by bool
  keeps vector storage; only a vector written with builtin bool elements uses
  the atomic integer-coercion rule.
- **`layout`**, 8 bytes, which only a type of 16 bytes or less gets, since
  only such types read their own and their members' and elements': the scalars
  of the LLVM type, as `GetSSETypeAtOffset` and `GetINTEGERTypeAtOffset` find
  them (`abi_layout`): a 4-bit kind at each even offset (`i8` to `i64`,
  `half`, `bfloat`, `float`, `double`, or another), and which of the 16 bytes
  hold the C type's data (`BitsContainNoUserData`'s view, which takes a
  bit-field as its whole declared type, not its width). A struct's padding
  holds `i8`s, as the byte arrays clang pads with do; its bit-fields' access
  units are the integer of their bytes at their offset, or `i8`s for an array
  of bytes. A union's scalars are its storage member's. A vector is another
  kind of scalar, but a vector of bools is its integer: an `i8` for 8 bools or
  fewer, an `i16`, `i32` or `i64` for 16, 32 or 64, and another for an `i9` and
  the like, which `GetINTEGERTypeAtOffset` doesn't take as one of those.

#### Bit-fields' access units

clang stores a struct's bit-fields in access units
(`CGRecordLowering::accumulateBitFields`, with x86-64's cheap unaligned
accesses), which `abi_bit_field_unit` works out the same way, one unit at a
time: `abi_storage`, `abi_layout`, `abi_wide_alignment` and the fold's
`abi_member_part` call it at a unit's first bit-field and keep
the unit for the bit-fields after it. The checker's lowering reads and writes a
bit-field through the same unit (#1372, `check_lower_bit_units`), as
clang's code does ([the checker's guide](c-checker.md)'s "Bit-fields").

- A **run** is a bit-field that starts at a byte and those after it that start
  inside one: they share bytes, so they share a unit.
- A **span** starts with a run (after a member that isn't a bit-field, after a
  zero-width bit-field, or where the unit before it ended) and takes each run
  after it while the span's bytes are no more than a register's, 8 (its first
  run may be wider).
- The **unit** is the span's longest integer that fits: the integer of its
  bytes, at LLVM's size for them (an `i24` takes an `i32`'s 4 bytes, an `i40`
  to an `i56` an `i64`'s 8, and 9 to 16 bytes an `i128`), before the next
  member clang stores, or the struct's end (`abi_unit_limit`;
  `isEmptyFieldForLayout`: a zero-width bit-field and a member of an empty
  record don't count, a zero-length array does; a C record's tail padding is
  usable). Where none fits, it is an array of the first run's bytes, aligned
  to 1.
- A **zero-width bit-field** at a byte, or a member that isn't a bit-field,
  ends a span: no unit reaches past it, though the room before the next member
  clang stores still counts.

So `struct { unsigned a : 8, b : 8, c : 8; }` stores an `i32`, where
`struct { unsigned char a : 8, b : 8, c : 8; }`, of 3 bytes, stores an `i16`
and an `i8`, as does `struct { unsigned a : 8, b : 8, c : 8; char d; }` (an
`i24`'s 4 bytes don't fit before `d`), `struct { unsigned a : 24; char c; }` a
`[3 x i8]`, `struct { long a : 8; }` an `i8` (aligned to 1, though the C
struct is aligned to 8), and `struct { unsigned __int128 x : 65; }` an
`i128`, where packed, or followed by a `char` or an `int[0]`, it is a `[9 x
i8]`. A unit's integer may be off its own alignment: `struct { char c; int
a : 16; }` stores an `i16` at 1, so LLVM's struct is packed, aligned to 1,
and a union of it and a `short` stores the `short`. The units count wherever
an LLVM type does: a struct's alignment and packing (`storage`), the scalars
`GetSSETypeAtOffset` and `GetINTEGERTypeAtOffset` find (`layout`, where a
unit's integer, `i8` to `i64` or an `i128`, is at its offset, and an array's
bytes are `i8`s), a union's choice of its storage member, and the `i128` at
offset 0 (`PAIR`). In passing that decides `LOW_GENERAL` too (see "Where
clang's LLVM types decide").

### Results, locations and calls

`AbiReturn`, 8 bytes:

- **kind:** `IGNORE` (void, or nothing to return), `REGISTERS` or `MEMORY`
  (the caller passes the result's address in rdi, and the callee returns it in
  rax);
- **registers[4]**, in order, each holding `part_bytes` of the value, part `i`
  at byte `i × part_bytes` (past the low eightbyte with `HIGH`): an eightbyte,
  what a vector register holds of it, or for an x87 register 16 bytes for an
  80-bit value, 10 for one of a vector of long doubles (packed 10 bytes
  apart), and 8 for a double (the third of a `<3 x double>`, after xmm0 and
  xmm1). For a record classified SSE, SSEUP of a size no vector register has,
  `part_bytes` is its payload (#2113): 16 for 17 to 23 bytes, in xmm0, and
  past them its size rounded down to 8, in ymm0 to 39 bytes and in zmm0 from
  40, while its local storage and stack copies keep the C size;
- **flags:** `SIGN` or `ZERO` (clang's IR has the callee extend to 32 bits,
  which neither its x86-64 code nor GCC's does: a caller extends a narrow
  result itself, as "Extension" says), `HIGH` (the
  value's low eightbyte is padding: the register holds its high one), and
  `DEMOTED`: a value clang returns as a value and LLVM through a hidden
  pointer, which clang doesn't count (see "Two counts").

`AbiLocation`, 8 bytes: `stack_offset` (from rsp at the call), `registers[2]`,
`kind` and `flags`. The kinds:

- **`IGNORE`:** nothing is passed.
- **`REGISTERS`:** `registers[0]` holds the first part and `registers[1]` the
  second, or none: an eightbyte each, one vector register for a `VECTOR`, two
  general registers for a `PAIR`.
- **`STACK`:** the whole value at `stack_offset`. With `HIGH`, the value's
  high eightbyte alone, in an 8-byte slot; with `LOW`, its low eightbyte alone,
  in an 8-byte slot, though the value is larger (rule 6, below): the next
  argument's slot starts 8 bytes after it, which a copy of the value would run
  into. With `PAYLOAD`, a record's vector payload alone (rule 5, below), in a
  slot of its vector register's width.
- **`SPLIT`:** one part in its register and the other, `NONE` in its place, in
  the 8-byte slot at `stack_offset`, where clang's count runs ahead of LLVM's
  registers (see "Two counts").

The flags are `SIGN` and `ZERO` (the caller extends the value to 32 bits),
`HIGH` (the parts are the value's high eightbyte alone), `LOW` (the part is
the low eightbyte alone of a value larger than 8 bytes, in a `STACK`
location's slot) and `PAYLOAD` (a `STACK` location's slot holds a record's
`<size / 8 x double>` alone, the C type's bytes past it lost as in a register:
#2113).

`AbiCall`, 16 bytes: `stack_bytes` (the argument area's size, a multiple of
8, whose start is rsp at the call), `stack_alignment_log2` (4, or more when an
argument is aligned more), `integer_registers` and `vector_registers` (the
registers the arguments use, the hidden pointer among the first), and the
result's `AbiReturn`.

### Registers and constants

Registers are numbers as the encoder has them: a general register's
`X86Register` (RAX 0 to R15 15), a vector register's number plus
`BUSTER_ABI_REGISTER_VECTOR` (0x20; XMM, YMM or ZMM by the value's size), an
x87 register's plus `BUSTER_ABI_REGISTER_X87` (0x40, ST0 0), and
`BUSTER_ABI_REGISTER_NONE` (0xff). The constants:

| Constant | Value |
| --- | --- |
| `abi_integer_arguments` (`BUSTER_ABI_INTEGER_ARGUMENTS`) | rdi, rsi, rdx, rcx, r8, r9 |
| `BUSTER_ABI_VECTOR_ARGUMENTS` | 8: xmm0 to xmm7 |
| `abi_integer_results` (`BUSTER_ABI_INTEGER_RESULTS`) | rax, rdx (and xmm0, xmm1, st0 and st1 by the result's classes) |
| `BUSTER_ABI_CALLEE_SAVED` | a bit per general register: rbx, rbp, r12 to r15 (also preserved: the x87 control word and MXCSR's control bits) |
| `BUSTER_ABI_RED_ZONE_BYTES` | 128, below rsp, for a leaf function |
| `BUSTER_ABI_STACK_ALIGNMENT_LOG2` | 4: rsp at a call is 16-byte aligned, or more for an argument aligned more |
| `BUSTER_ABI_SLOT_BYTES` | 8: a stack argument's size rounds up to it, and its slot is aligned to it or to its own alignment if larger |
| `BUSTER_ABI_VARIADIC_COUNT_REGISTER` | rax: al |
| `BUSTER_ABI_REGISTER_BYTES`, `BUSTER_ABI_MAX_CLASSIFIED_BYTES` | 16 and 64: the largest aggregate passed in registers but as one vector, and the largest clang classifies (Rule 1) |

### The register save area and va_list

A variadic function's prologue fills a 176-byte register save area
(`BUSTER_ABI_SAVE_AREA_BYTES`): rdi to r9 at 0 to 40, then xmm0 to xmm7 in
16-byte slots from 48 (`BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET` and
`_VECTOR_SLOT_BYTES`), the vector ones only when al isn't 0. `va_list` is a
one-element array of `AbiVaList`, the psABI's 24 bytes (`gp_offset`,
`fp_offset`, `overflow_arg_area` and `reg_save_area`; the type table's
`type_builtin_va_list` makes the same type for the front end). `va_start` sets
`gp_offset` to 8 times the entry's `integer_registers`, `fp_offset` to 48 plus
16 times its `vector_registers`, `overflow_arg_area` to the first stack
argument past the named ones and `reg_save_area` to the save area.

## Classification

### Simple types

Everything but records and arrays is a simple type (`abi_simple`), whose
classes at an offset follow from what it is, by one of two rules: `FIXED`
gives both classes wherever the type is (such types are 16 bytes or more, so
only offset 0 counts, or MEMORY), and `CURRENT` gives its class to the
eightbyte the offset falls in, and to the high one too when the type crosses
into it (offset + span > 8). The span is 1 for a scalar, which clang never
splits; the element's size plus 1 for a complex type, whose imaginary part's
start decides; and the size for a vector, whose last byte does.

| Type | Classes |
| --- | --- |
| `void` | NO_CLASS, NO_CLASS |
| the integer types, pointers, enums (as their integer type) and `_BitInt(N)` to 64 bits | INTEGER, current |
| `__int128` and `_BitInt(N)` of 65 to 128 bits | INTEGER, INTEGER |
| `_BitInt(N)` past 128 bits | MEMORY |
| `float`, `double`, `_Float16` and `__bf16` | SSE, current |
| `__float128` | SSE, SSEUP |
| `long double` | X87, X87UP |
| `__fp16`, `nullptr_t` and every `_Atomic` type | MEMORY |
| `_Complex` of an integer type | INTEGER, current, to 8 bytes; INTEGER, INTEGER to 16; then MEMORY |
| `_Complex float`, `_Float16` and `__bf16` | SSE, current |
| `_Complex double` | SSE, SSE |
| `_Complex long double` | COMPLEX_X87, COMPLEX_X87 |
| `_Complex __float128` | MEMORY |
| vectors of 1 to 4 bytes | INTEGER, current, whatever their elements |
| vectors of 8 bytes | SSE, current (`<1 x long long>` too); `<1 x double>` MEMORY |
| vectors of 16 bytes | SSE, SSEUP |
| vectors of 32 and 64 bytes | SSE, SSEUP up to `vector_bytes`, but MEMORY with `__int128` elements; MEMORY past it |

As an unnamed argument a vector of 32 or 64 bytes is MEMORY (clang's
`classify` with `isNamedArg` false), which `abi_classes` gives for a `WIDE`
type; the row has the named classes. `abi_simple_row` gives a simple type's
classes at all 16 offsets at once with byte compares and blends.

### Records and arrays

clang classifies a record or an array from its members' or elements' classes,
which are classified first. The vector fold below applies these rules at all 16
offsets at once; since #2957 it is the only classification (the scalar one,
an offset at a time, went in #2924's phase D). A record at byte offset o:

1. is MEMORY if it can't be there (o isn't 0 and it would end past 16 bytes),
   is larger than 64 bytes or has a flexible array member;
2. otherwise merges its members in order, skipping unnamed bit-fields:
   - in a record larger than 16 bytes, a member that isn't the record's size
     (in a struct; a union's may be smaller) or any member of a record wider
     than `vector_bytes` is MEMORY;
   - a bit-field is INTEGER in each eightbyte it touches: bit-fields straddle,
     and their alignment is never checked;
   - a member that isn't at a multiple of its canonical alignment is MEMORY;
   - any other member has the classes its row gives at o plus its offset;
3. and is post-merged.

An array at byte offset o is MEMORY if it can't be there, is larger than 64
bytes, or o isn't a multiple of its element's alignment as written (an aligned
typedef's included); NO_CLASS, NO_CLASS, unmerged and not post-merged, if it
is larger than 16 bytes but isn't one element the target's vectors hold
(clang's `classify` returns there); and otherwise its elements' rows at o plus
each element's offset, merged and post-merged.

The two alignment checks differ as clang's do: a record checks a member's
offset against its canonical type's alignment
(`getTypeAlign(i->getType().getCanonicalType())`), without an aligned typedef
and, for an array member, its element's, while an array checks its own offset
against its element type as written (`getTypeAlign(AT->getElementType())`).
That gives `END_MEMORY`. Take an array of no size of `T`, a typedef of
`struct {char c[32];}` aligned to 32, at offset 16 of a packed 16-byte struct:
the struct checks it against its canonical type's alignment, the `char`
struct's 1, and the array checks itself against `T`'s, 32, which 16 isn't a
multiple of, so the struct is MEMORY. At offset 0 the array is NO_CLASS, and
the row, read modulo 16, would give it those classes at 16 too.
`abi_member_entry` reads such a member's classes at 16 as MEMORY instead,
and `abi_end_memory` marks the types it applies to: such arrays, arrays of no
size of elements that are such, and records of no size with such a member or
with a member whose canonical alignment passes 16 bytes.

### The vector fold

`abi_classify` takes a level of types, whose members, elements and bases are
classified, and folds its records and arrays four at a time in ZMM registers,
one type per 128-bit lane, the lane's 16 bytes the type's 16 offsets. It needs
no memory but its stack, so it never refuses a level:

1. **Groups.** A first pass gives simple types and the records and arrays
   that need no fold their rows (below), and lists the others in a window of
   256 on the stack, which it folds whenever it fills. They are sorted
   by how many entries they fold (a record's members, or an array's
   elements), a counting sort over 64 buckets, whose last takes every count
   from 63 up and whose prefix sums stop at the last bucket in use, and
   grouped four at a time, so that a group's lanes end together. Each step of
   a group is a ZMM register of four entries; a lane that ends early, or has
   no type, merges `NOTHING` (NO_CLASS, NO_CLASS), which changes nothing.
2. **Entries.** At each step, each lane's member's or element's entry, its
   classes at the enclosing type's 16 offsets by the rules above, 16 offsets
   at once (`abi_member_entry`, `abi_fold_entry`), goes into its 128-bit lane
   of the step's register (`vinserti32x4`), from where each lane's walk along
   its type (`AbiFoldLane`) has got to. That is the member's row shifted
   by its byte offset with one `vpshufb` (lane o reads offset (o + shift) mod
   16, `abi_shifted_row`), MEMORY where it would be misaligned, by a
   `vptestnmb` of o + shift against its canonical alignment's mask
   (`abi_aligned_lanes`); a bit-field's two classes from the offsets where it
   starts in the low eightbyte and ends in the high one, two byte compares
   (`NOTHING` for an unnamed one, which clang skips); or an element's row
   shifted by the element's offset. A member that can't be in a record larger
   than 16 bytes is MEMORY at every offset.
3. **Parts.** For a record or an array of 16 bytes or less, the only types
   whose `storage` and `layout` passing reads, the lane's walk reduces each
   member's or element's part as it makes the entry (`abi_member_part`,
   `abi_element_part`): two 64-bit words of what it adds to the type's LLVM
   type, by `abi_member_storage`'s, `abi_storage`'s and `abi_layout`'s rules
   for the member alone. The layout word holds, as `layout` has them, the
   scalars it puts at the even offsets (a member's type's where it is; a
   bit-field's access unit's integer at the unit's offset, the unit the pass
   keeps along a struct's members, from `abi_bit_field_unit`) and its data
   bytes, and in a struct the bytes its storage covers.
   The storage word holds, in a struct, a bit for its storage's alignment
   (bit 32 plus the log2), whether it is off that alignment
   (`determinePacked`) and the i128 of the first member at offset 0 with
   bytes; in a union, the member as a candidate for the union's storage
   member: its alignment, bytes and the steps left after it from the top bit
   down, then its i128 and its scalars, so that the largest word, unsigned, is
   `lowerUnion`'s member (most aligned, then largest, then first) and carries
   what the union takes from it. A struct's storage word and a union's layout
   word, in bits neither uses otherwise, also say whether the member keeps the
   record from being `STORAGE_EMPTY` and whether its storage is
   `STORAGE_INEXACT`. The words are ORed, but a union's storage
   words, of which the pass keeps the largest; then `abi_finish_parts` makes
   the two its type's `storage` and `layout`: a struct's alignment is its
   highest alignment bit's, a union's its storage member's, either 1 if
   packed (a member off its own, or a size the alignment doesn't divide); a
   union takes its scalars, covered bytes and `i128` from its storage
   member's key; and the padding's even offsets get `i8`s (a `pext` and a
   `pdep`). The pass works the parts out a member at a time anyway, and an OR
   (or a max) there is cheaper than handing them to the fold: reducing them
   four lanes at a time in the merge loop, from a second 64-byte block per
   step, measured slower on the 9700X (see "Measurements on the 9700X").
4. **Merging** (`abi_fold_group`): each step is clang's merge in all 64
   bytes at once (`abi_merge_vector`). The table
   `merge[accumulated << 3 | field]`, 64 bytes in the `AbiTable`, is one ZMM
   register: a `vpternlogd` builds each byte's low-eightbyte index from the
   accumulated class's bits shifted left 3 and the field's, another its high
   one's from bits 4 to 6 of both, two `vpermb` look them up (they read an
   index's low 6 bits only), and an OR recombines them.
5. **Post-merging** (`abi_post_merge_vector`): clang's four rules by byte
   compares and masks, with a group's offsets that its types can't be at (and
   an array's misaligned ones) forced to MEMORY and, for types larger than 16
   bytes, offset 0 required to be SSE, SSEUP. Each lane's 16 bytes are then
   stored as its type's row. Then `abi_finish_passing` finishes each folded
   type with parts, and `abi_finish` each one without: the records and arrays
   larger than 16 bytes, whose `storage` takes no loop (a record has none, an
   array its element's), and a union of 16 bytes or less with more members
   than its keys' 22 bits of steps count, which `abi_finish` reduces with
   `abi_storage`'s and `abi_layout`'s loops.

Records and arrays whose rows need no fold get them directly: a record larger
than 64 bytes, with a flexible array member, or larger than 16 bytes and than
`vector_bytes` is MEMORY everywhere; an array larger than 64 bytes MEMORY too;
one larger than 16 bytes that isn't a passable vector `NOTHING` at 0 and
MEMORY elsewhere; one of some elements of no size its element's row where it
is aligned (the merge of n copies of one row is that row). Simple types get
`abi_simple_row`. A type classified already is classified again to the same
result.

### Levels

`abi_classify_all` schedules complete object types and `void` in vector
frontiers. A census (`abi_census`) first looks for a `LARGER` root and for the
zero-length arrays whose wide-storage reads only the levels order. Then each
scan (`abi_classify_scan`) visits the types left, 16 pass words at a time
(`abi_unclassified`, a `vptestnmd`), and hands each whose dependencies are
classified to a window of 1,024 on the stack, which `abi_classify` takes when
it fills and at the scan's end; a type the window classified is classified for
the rest of the scan, so a table in order takes a scan or two. Shallow graphs
retain the scan path for at most 16 scans, including the early-classification
shortcut for wide records whose rows need no member data when no `LARGER` root
exists.
Forcing every wide record to wait lost that batching and regressed the general
ABI benchmark; the rejected all-member experiment is retained in the evidence.

After 16 scans, `abi_classify_pending` computes topological levels with an
explicit stack and per-type member cursors, then counting-sorts the remaining
types into frontiers. It walks every by-value dependency, including descendants
of already-classified wide records, but emits and counts only pending types.
A flexible array member uses its element because the incomplete array itself
is never classified. This also orders transitive `abi_wide_alignment` reads.
Potential wide-storage reads by zero-length arrays or empty flexible records
select the topological path immediately, avoiding repeated readiness walks.
The wrapper probe that selects that path is itself bounded at 16 steps; an
unresolved longer chain conservatively selects the graph walk.

Scheduling therefore has O(types + members) work: at most 16 scans plus one
memoized graph traversal and counting sort. Forward and reverse type-ID chains
have the same bound. The scans need no memory but the stack. The topological
path takes levels, cursors and an explicit stack from scratch, 12 bytes per
entry plus one cursor slot, and its frontiers in the stack's column after the
walk. These are private arena allocations sized to the smaller of the current
type count and ABI capacity, without tail padding reads or an edge array. No
graph state survives the call; incremental completion observes the next
snapshot and retains existing ABI rows. Types beyond an `abi_initialize_types`
table's capacity remain untouched. When scratch can't hold the levels'
columns, the scans go on while they classify a type: the same vector fold, but
a scan per level, with no linear-time guarantee (#2957).

The source lowering's `check_lower_prepare` omits the ABI table altogether
when the selected program has no function bodies. Static object initializers
and generated helpers do not consume it; semantic checking and object emission
still run.

The source snapshots, qualification receipts and before/after scaling campaign
for #613 are tracked in [buster-performance#30](https://github.com/buster14a/buster-performance/pull/30).

### Finishing a type

`abi_finish` derives the rest from a type's row[0] and what it is, the scalar
classification's way for every type (the vector path's for the types it doesn't reduce parts
for):

- **`storage` and `layout`** (see "clang's LLVM types"), from its members',
  elements' or base's, which the levels classify first: `abi_storage` and
  `abi_layout`, loops over a record's members and an array's elements (and a
  union's, twice more, for its storage member), which the vector path
  reduces as it writes the fold's entries instead (its step 3);

and then `abi_finish_passing`, which both paths share:

- **the pass bits** of its classes, and `AGGREGATE` for records, arrays,
  complex types, `_Atomic` ones of those and `_BitInt`s
  (`isAggregateTypeForABI`, and `getIndirectResult`'s and
  `getIndirectReturnResult`'s `isBitIntType`), and for clang's illegal
  vectors (`IsIllegalVectorType`: 8 bytes or less, wider than the target's
  vectors, or of `__int128`s), which go in memory as `byval` copies too,
  though they return as their values;
- **`PAIR`** when clang passes two INTEGER eightbytes as one `i128`
  (`abi_is_pair`): `__int128` and `_BitInt(128)` by themselves, and aggregates
  whose `storage` at offset 0 is an `i128` (`GetINTEGERTypeAtOffset` returns
  the `i128` it finds there): a struct whose first member is an `__int128`, a
  `_BitInt` of 65 to 128 bits or an aggregate stored so, or whose first access
  unit is one; a union that stores one; an array of them.
  `_BitInt(65)` to `_BitInt(127)` by themselves pass as two `i64`s, which LLVM
  can split. A union stored as an `i128` whose high eightbyte is NO_CLASS
  (`union { int a; unsigned _BitInt(128) b : 127; }`) or SSE (a `struct {
  long l; double d; }` beside the struct of an unnamed bit-field that holds
  the `i128`) is a `PAIR` too, with `HIGH_INTEGER` and without `HIGH_SSE`:
  `classifyArgumentType` returns the `i128` an INTEGER low eightbyte reads
  before it looks at the high one, and clang counts and passes two INTEGER
  eightbytes. Under an SSE or NO_CLASS low eightbyte, an INTEGER high one
  reads the `i128` from offset 8, which the module refuses (`UNSUPPORTED`);
- **`LOW_GENERAL`** when the low eightbyte is SSE but clang's type for it, by
  `GetSSETypeAtOffset` over `layout`, is narrow (a `bfloat`, `<2 x half>` or
  `<2 x bfloat>`) and the high part's isn't aligned to 8, or is the 16-byte
  `fp128` of a union stored as a `__float128` (`abi_low_general`):
  `GetX86_64ByValArgumentPair` widens such a low part to an `i64`, which goes
  in a general register;
- **`SIGN` or `ZERO`** for `bool`, the character and short types, enums of
  them and `_BitInt`s narrower than `int`, by their signedness (plain `char`
  is signed on x86-64): clang's `isPromotableIntegerTypeForABI`;
- **`UNCOUNTED`** and the value's kind for `nullptr_t` and `_Atomic` scalars
  in memory (an `_Atomic` vector of bools is the integer of its bits clang
  stores it as), and `UNSUPPORTED` for one that LLVM splits into more parts
  than a location holds (`abi_value_splits`);
- **the slot's alignment**: an aggregate's or an illegal vector's own
  alignment, as clang's `byval` takes the larger of it and 8, and a scalar's
  value's natural one (an enum's integer type's, not its aligned attribute's),
  as LLVM's stack slots for its IR types have. An `_Atomic` aggregate's is
  its canonical type's, `getTypeInfo`'s for an `_Atomic` of its value without
  a typedef (`abi_atomic_alignment_log2`): the value's for one of no size or
  past 16 bytes, its size rounded up to a power of two otherwise. So for
  `_Atomic(T)` with `T` an aligned(64) typedef of a struct of 32 bytes, as for
  one of an empty struct, the typedef's attribute doesn't count, and the slot
  is aligned to 8;
- **the slot's size and `LARGER`** (`abi_copy_bytes`): the bytes of clang's
  LLVM type, which a `byval` copy takes, where they aren't the C size;
  `GROWN` where that copy passes 8 bytes for a type of 8 or less, aligned to
  8 or less; and `UNSUPPORTED` where the module can't give them (see "Where
  clang's LLVM types decide"). While the table has classified no `LARGER`
  type (`AbiTable.larger`), no struct holds one, and `abi_finish` doesn't look
  at a struct's members for one;
- **a vector's LLVM type** (`abi_vector_llvm`): the storage, layout, copy
  (`SMALLER`), result and `UNSUPPORTED` of a vector LLVM packs or breaks up
  (see "Where clang's LLVM types decide"), and `UNSUPPORTED` with its result
  for a record or an array SSE, SSEUP of one such member, which clang passes
  as that member (`abi_single_member`: `isSingleElementStruct`, which skips
  unnamed bit-fields and members of no class of 16 bytes or less, as
  `isEmptyField` does). Only these, `_Atomic` types and, once the table has a
  `LARGER` type or a refused vector (`AbiTable.rare`), records and arrays take
  this rare path, `abi_finish_rare`, out of line;
- **the result** (`abi_result`, clang's `classifyReturnType` with LLVM's
  registers): `IGNORE`; `MEMORY` for an aggregate in memory (`sret`); for a
  scalar in memory, the registers LLVM returns its value in
  (`abi_value_result`): rax, rax and rdx for an `i128` and for a `<1 x i128>`,
  a vector of one element where its element would go (LLVM scalarizes `<1 x
  T>`), st0, or as many of the target's widest vector registers as the value
  needs, which LLVM splits it into (`RetCC_X86Common` has four of each width),
  and `MEMORY` with `DEMOTED` for a vector that would need more than four, or
  of `__int128`s wider than 16 bytes, which LLVM returns through a hidden
  pointer (and for the vectors LLVM breaks up, `abi_vector_llvm`'s registers
  or hidden pointer); st0 for X87; st0 and st1 for COMPLEX_X87; one vector
  register for SSE, SSEUP; otherwise an eightbyte a register, INTEGER in rax
  then rdx and SSE in xmm0 then xmm1 (a `LOW_GENERAL` low eightbyte in rax,
  and a `PAIR`'s high one in rdx, NO_CLASS or not), with `HIGH` when the low
  one is padding;
- **`EMPTY`** and **`END_MEMORY`** for a type of no size, and the canonical
  alignment.

## Assignment

### Two counts: clang's and LLVM's

clang decides from its count of free registers whether an argument's
eightbytes go to registers (`computeInfo`: all of them if every register they
need is free, otherwise the whole argument to memory, its registers staying
free for the arguments after it); LLVM then gives each value clang passes it
the next register of its kind or, once there is none, a stack slot of its
own. The two counts differ wherever clang counts otherwise than LLVM assigns:

- **LLVM uses registers clang doesn't count.** `nullptr_t` and `_Atomic`
  scalars are MEMORY by their classes, and clang's `getIndirectResult` passes
  a scalar in memory as its value ("assume LLVM will pass it in the right
  place naturally", with the FIXME of PR12193), which `CC_X86_64_C` puts in
  the next register of its kind (`UNCOUNTED`). A `DEMOTED` result's hidden
  pointer takes rdi, which clang, returning a value, doesn't count. A
  `LOW_GENERAL` low eightbyte takes a general register where clang counted a
  vector one.
- **clang counts registers LLVM doesn't use.** A named `WIDE` vector of a
  variadic call goes on the stack, clang having counted a vector register for
  it, and a `PAIR` that LLVM can't give two general registers goes on the
  stack whole, clang having counted two. The values clang then sends to
  memory find LLVM's registers free: a scalar or a vector that clang passes
  as its value takes the next vector register, an integer the next general
  one, and an aggregate of 8 bytes or less aligned to at most 8, which
  `getIndirectResult` passes as an integer of its size once clang's count has
  no general register left (MEMORY or not), takes a general register too, or
  8 bytes of the stack (a `GROWN` one too, whose copy would take more); one
  of no size is an `i0`, which takes none (`EMPTY`).

So the per-call kernel, `abi_assign_lanes`, which takes the calls the prefix
sums below can't place, keeps both counts: clang's free registers, 6 and 8 (5
general with a hidden pointer that isn't `DEMOTED`), and LLVM's used ones. For
each argument in order (each rule a mask over 16 of a call's arguments: see
"The per-call kernel" below for how it takes them at once):

1. `IGNORE`: nothing.
2. `UNCOUNTED`: its value takes LLVM's next general register, its next two
   for a `PAIR` (consecutive, or none), the next for each half of `HALVES`
   (which may leave it `SPLIT`), or its next vector register (in a variadic
   call only up to 16 bytes, as `CCIfNotVarArg` keeps YMM and ZMM registers
   from variadic calls); otherwise a stack slot. clang's counts don't change.
3. A scalar or a vector that needs vector registers alone, with none left in
   clang's count, takes LLVM's next one if it has one (but a `WIDE` vector of
   a variadic call); an integer or a pointer, with clang's general count at 0,
   takes LLVM's next general register if it has one.
4. MEMORY (by its class, or `WIDE` and unnamed), or clang's counts short of
   its needs: a stack slot of its size (a `LARGER` one's LLVM size), aligned
   to its slot's alignment; but with clang's general count at 0, an aggregate
   of 8 bytes or less aligned to at most 8, `GROWN` ones among them, takes
   LLVM's next general register, or an 8-byte slot, or nothing if it is
   `EMPTY`.
5. A `VECTOR` or a `PAIR`, one value: clang's counts drop; LLVM's next vector
   register, or two consecutive general ones; otherwise the whole value on
   the stack, as `CC_X86_64_I128` never splits an `i128`, in a slot aligned to
   16 at least (`AllocateStack(16, Align(16))`). A `WIDE` vector in a variadic
   call always goes on the stack, clang having counted a vector register for
   it all the same (the psABI, and GCC, pass a named one in a register: LLVM's
   FIXME on `CCIfNotVarArg`). A `VECTOR` value on the stack takes a slot of its
   vector register's width, aligned to it (`CCAssignToStack<16, 16>`, `<32,
   32>` and `<64, 64>`), whatever the record's own alignment: a record's
   `<size / 8 x double>` holds its payload alone there, `PAYLOAD` where the C
   type's bytes run past it (#2113).
6. Otherwise an eightbyte at a time, each a value of its own (clang coerces
   such an argument to `{i64, double}` and the like): clang's counts drop;
   the low eightbyte (unless it is padding) and then the high one each take
   LLVM's next register of its class (a general one for a `LOW_GENERAL` low
   eightbyte), or an 8-byte slot. The location is `REGISTERS`, `STACK` (both
   on the stack) or `SPLIT`. A value larger than 8 bytes whose high eightbyte
   is NO_CLASS that goes on the stack so is `STACK` with `LOW`: its low
   eightbyte alone, an `i64` or a `double`, in one 8-byte slot (clang copies
   the whole value only once its own count has no register: rule 4's slot of
   its size). That NO_CLASS eightbyte may hold bytes of a scalar that starts in
   the low one, which clang classifies by its start (an 8-byte enum at offset 2
   of a packed record), and which neither register nor slot passes.

For `f(long, long, long, long, nullptr_t, struct {long, long}, long)` the
struct is `SPLIT` between r9 and the stack's first slot, and the last `long`,
which clang sends to memory, takes the second slot; for `f(double × 7,
_Atomic double, struct {long, double}, long)` the struct is `SPLIT` between
rdi and the stack (xmm7 went to the `_Atomic double`). The other way, for
`f(long × 4, nullptr_t, __int128, long)` LLVM has r9 alone for the `__int128`,
which goes on the stack at 0, and the last `long`, which clang sends to
memory as a value, takes r9. Each slot is placed by `abi_lanes_place` (16 at
once; `abi_stack_place`, the interpreter's, one): aligned up to its
alignment, the area growing past it and its alignment to the slot's.

### The per-call kernel: rounds of prefix sums

The rules above go through a call's arguments in order, but an argument's
location depends on the arguments before it only through the four register
counts, clang's free ones and LLVM's used ones of each class, and on those only
through a few thresholds: LLVM's general registers below 6 or 5 (one, or two
for a `PAIR`, a `HALVES` value's second half or an eightbyte after a general
one), its vector ones below 8 or 7, and clang's short of the argument's needs
or out of general registers. The stack slots before it set its offset alone,
and nothing decides by them. So `abi_assign_lanes` (#3375) takes a call's
arguments 16 at a time, one per 32-bit lane, with the four counts as the four
bytes of a word (`BUSTER_ABI_LANES_LLVM_VECTOR`'s comment):

1. **Loads:** a masked load of 16 `TypeId`s and three `vpgatherdd`, of the
   transparent unions' members, then of the pass bits and the stack bytes of
   what each lane passes as; the unions' own bytes and alignment, and the
   results of vectors on the stack, only for a vector that has such lanes.
2. **What doesn't depend on the counts** (`AbiLanesArguments`): each rule's
   candidate lanes, from the pass bits, the call's named count and whether it
   is variadic, worked out once.
3. **Rounds:** `abi_lanes_decide` takes each lane's counts and gives, by the
   rules as masks, which rule takes it and what it adds to the counts (a byte
   each, 0 to 2). Each lane's counts are the call's counts before the vector
   plus the inclusive sums of the lanes before it (`abi_lanes_sum`, four
   `valignd` and adds), so the rules decide again from the sums of their last
   decisions until those come out the same, which is then the sequential
   answer. Lane i's counts are right once every lane before it decided right,
   so a vector takes at most 17 rounds; the first sums are what the prefix sums
   would take (every argument not in memory its registers, an `UNCOUNTED` one
   its value's), and a call takes one round where those are right and about
   one more for each argument that changes them otherwise, all the lanes after
   it changing in the same round.
4. **Locations:** the registers from each lane's counts (a `vpermd` from a
   16-entry table for the general ones, an OR for the vector ones), and each
   lane's one stack slot (its value's, or the 8 or 16 bytes of the eightbytes
   on the stack) placed by `abi_lanes_place`: the slots' sums from the call's
   stack so far, in two vectors of 8 64-bit lanes (an alignment may be 2^32
   or more), then, while some slot's offset isn't aligned, the lanes from the
   first such one moved up by its padding. Two masked stores write the 16
   locations, which are consecutive: no scatter.

The vector's last lane's counts, stack and alignment carry to the next 16
arguments, and after the last they are the call's totals. A call's cost
follows its arguments, not the rules' count: the eight-call kernel #2958
merged before (one call per 64-bit lane, an argument of each per step, with a
gather per column and a scatter of the locations per step) ran one lane of
eight for a call alone, about 585 instructions per argument on the 9700X.

### The vector path: segmented prefix sums

`abi_assign` takes every call's arguments in order, 16 at a time whatever call
they belong to, in windows of 4,096 arguments whose marks are on its stack: it
needs no other memory (#2958). Before each window, a scalar setup over the
calls that start in it, with no loop over a call's arguments, it writes each call's result, starting totals and first
argument, and its marks, a byte per argument (zeroed first): at the call's
first argument `START`, `HIDDEN` (its result goes in memory: the hidden pointer
takes rdi before it), `DEMOTED`, `VARIADIC` and `LONG` (more arguments than
its 16-bit register sums count), and `UNNAMED` at its first unnamed one. Past
the window's last argument, a `START` where a call starts (or the arguments
end); a call's `UNNAMED` mark past its window waits for the window it falls in.

1. **Loads:** a masked load of 16 `TypeId`s, two `vpgatherdd` of their pass
   bits and stack bytes, and the marks of the 16 arguments and of the 16
   after each: a lane whose next argument starts a call ends its own.
2. **Needs:** per lane, the general registers it needs in the low 16 bits and
   the vector ones in the high 16 (0 for an argument in memory), plus 1
   general at a call's first lane after a hidden pointer.
3. **A segmented scan** (`abi_scan_add`): four steps of `valignd` by 1, 2, 4
   and 8 lanes and a masked add, each lane adding the partial sum 2^k lanes
   below it only when no call starts after that lane and up to it; then the
   lanes before the vector's first call start add the carry, the previous
   vector's last lane's sum (broadcast with `vpermd`). Inclusive sums less the
   needs give each argument its first register of each class. A segmented OR
   scan (`abi_scan_or`) of the marks gives each lane its call's `VARIADIC`
   and, from the call's first unnamed argument on, `UNNAMED`.
4. **Fit:** an argument whose registers fit (first plus need at most 6 for
   the general ones it needs and 8 for the vector ones) gets them, by a
   `vpermd` from a 16-entry table (rdi to r9, then none) for general ones and
   an OR of 0x20 for vector ones; one that needs registers and doesn't fit
   goes to the stack. Each class is tested only where the argument needs it:
   a `long` after nine `double`s fits, though the vector sum is past 8.
5. **The stack:** the slots of the arguments on the stack in another
   segmented scan, whose exclusive sums are their offsets, and an OR scan of
   their alignments, whose highest bit is the call's, with bit 0 (below every
   slot's alignment, 8 or more) set by a lane `abi_assign_lanes` must assign.
6. **Stores:** each lane's 8-byte location (its offset, and a word of its
   registers, kind and flags), interleaved with `vpermt2d` and stored with two
   masked 64-bit stores of 8; and at the lanes that end a call, the three
   scans' inclusive values, its totals, compressed (`vpcompressd`) into 16
   entries on the stack, in the order of the calls that have arguments.

Each vector's ended calls then take their totals from those entries (a call
without arguments keeps its starting ones): the registers used, clamped to 6
and 8, the stack bytes and the largest alignment. A call with bit 0 set goes
to a window of 64 deferred calls, which `abi_assign_lanes` assigns, a call at
a time, when it fills and at the end, over what the sums wrote. The setup's
marks replace a loop over each call's arguments, whose random lengths
mispredicted at their exits.

Where nothing makes clang's and LLVM's counts differ, the per-call rules' two
counts are complements, so one sum serves both; an argument that spills adds its
needs to the sums, but only past a class's limit, where no argument after it
finds a register of that class anyway; and with every slot a multiple of 8
and every offset its alignment divides, its padding is zero, so the slots'
sums are its placements. That is exactly its assignment unless a lane:

- doesn't fit while a register it needs is still free (a two-eightbyte one
  with one free, or one of both classes with one class full), which the sums
  count as used though it stays free for the arguments after;
- is on the stack at an offset its alignment doesn't divide, where
  the per-call rules would pad, or aligned to 2^32 or more, which a 32-bit lane can't hold;
- makes the counts differ: it is `UNCOUNTED` or `LOW_GENERAL`, a named
  `WIDE` vector in a variadic call, or the first of a call whose result is
  `DEMOTED`;
- is `EMPTY` or `GROWN` on the stack, whose slot depends on clang's count;
- or is the first of a call of more than 32,767 arguments
  (`BUSTER_ABI_COUNTED_ARGUMENTS`), whose sums 16 bits a class can't hold: an
  argument needs at most two registers of a class and the hidden pointer one
  more, 65,535 in all, and past that the general registers' sum would carry
  into the vector ones'.

A call with such a lane carries bit 0 in its totals, and `abi_assign_lanes`
assigns it again, over what the sums wrote: 1.7% of the benchmark's calls,
which hold 5.2% of its arguments (see "Measurements on the 9700X"), and in
real compiles almost none (#2958, by a counting build: none of sqlite3.c's
16,104 calls or Lua's 11,440, and 7 of the 13,927 in this compiler's
`main.c`, all inexact). The kernel takes any alignment and any count, so no
call needs another assignment, and `abi_assign_call` and
`abi_assign_scalar`, the per-call assignment the vector path fell back to,
went in #2958.

## va_arg

`abi_va_arg` is clang's `EmitVAArg` as a plan for the code generator, its
kind a location's, for a type after the default argument promotions:

- **`IGNORE`:** nothing to read, and `va_list` stays as it is (an empty
  struct, which the call didn't pass either).
- **`REGISTERS`:** from the register save area if `gp_offset <= 48 - 8 ×
  integer_registers` and `fp_offset <= 176 - 16 × vector_registers`, which
  then advance by 8 and 16 times those counts; otherwise from the overflow
  area, as for `STACK`. `sources[i]` says where eightbyte i comes from:
  `gp_offset`'s next 8-byte slot (`BUSTER_ABI_VA_GENERAL`), `fp_offset`'s next
  16-byte slot (`BUSTER_ABI_VA_VECTOR`; a `VECTOR` takes one slot for both
  eightbytes) or none; and `HIGH` says that the low eightbyte is padding and
  the register holds the high one.
- **`STACK`:** from `overflow_arg_area`, aligned up to
  2^`overflow_alignment_log2` (8, or the canonical type's alignment if larger:
  `EmitVAArg` classifies and aligns the canonical type, so an aligned
  typedef's attribute doesn't count), which then advances by `stack_bytes`,
  the type's size rounded up to 8. Types in memory, `WIDE` ones among them, go
  here.

clang's `va_arg` differs from clang's own calls in five places. The module
keeps both sides as clang has them in the first four, and takes GCC's memory
in the fifth (the vectors LLVM breaks up, which an unnamed argument's call
passes as values too, are refused: see "Where clang's LLVM types decide"):

- **`nullptr_t`**: the call passes it in a general register (`UNCOUNTED`),
  but its `va_arg`, which sees MEMORY, reads it from the overflow area.
- **A type of no size in memory** (a struct of a flexible array member alone):
  the call gives it an 8-byte slot (the `byval` minimum), its `va_arg` reads
  and skips none.
- **A `LARGER` or `SMALLER` type in memory**: the call gives it its LLVM
  type's copy (24 bytes for a packed struct of `_Atomic(struct { __int128
  x[0]; })`, 48 for a vector of 257 bools, of 64), and its `va_arg` skips the
  C size rounded up to 8 (`EmitX86_64VAArgFromMemory` takes `getTypeSize`),
  as `abi_va_arg`'s `stack_bytes` does.
- **After the counts differ.** `va_start` starts at the registers LLVM gave
  the named arguments and the hidden pointer, and `va_arg` reads each unnamed
  argument from the save area if all the registers its classes need remain
  there, else from the overflow area: clang's count, by the classes. Past an
  argument the call placed by LLVM's registers otherwise (`SPLIT`,
  `UNCOUNTED`, `LOW_GENERAL`, a `PAIR` on the stack, or after a `DEMOTED`
  result), the two can disagree; a scalar, which both place by LLVM's
  registers, still agrees. So can such an argument itself: a value whose low
  eightbyte is padding, to which clang's count gives a general register that
  LLVM hasn't, has its high eightbyte alone in an 8-byte slot (`HIGH`), which
  `va_arg`, reading the whole value from the overflow area, finds 8 bytes past
  the slot even when the slot is where it reads (the cross-check's seed 11 at
  32 bytes found one after an uncounted `_Atomic __int128`).
- **A `WIDE` union of a 16-byte member and a long array** (SSE, SSEUP, since
  the array adds NO_CLASS): as an unnamed argument clang classifies it so,
  counts a vector register, and its call puts it on the stack while its
  `va_arg` reads it from the save area. And a `WIDE` vector of
  `_BitInt(128)`s, MEMORY as an unnamed argument but no illegal vector: its
  call passes it as its value, `<N x i128>`, whose `i64`s go in general
  registers clang doesn't count (`rsi`, `rdx`, `rcx` and `r8` after an `int`,
  for two of them at `-march=x86-64-v3`), while its `va_arg` reads it from
  the overflow area. There is no convention there to follow but GCC's, memory,
  which the module takes for every unnamed `WIDE` type.

## clang's and LLVM's rules, and where they come from

Each rule the module reproduces, with what in clang 23 or LLVM 23 gives it:

- **The merge and post-merge** (the psABI's rules 4 and 5): `merge` and
  `postMerge`, with revision 0.98's `X87UP` rule (`honorsRevision0_98`).
- **Rule 1:** records and arrays larger than 64 bytes are MEMORY (`classify`).
- **Records:** a flexible array member makes a record MEMORY
  (`hasFlexibleArrayMember`); unnamed bit-fields are skipped
  (`isUnnamedBitField`); a bit-field is INTEGER in each eightbyte it touches
  and is never misaligned; a member is checked against its canonical type's
  alignment; a record larger than 16 bytes is MEMORY unless each named member
  is its size (a struct) and it fits the target's vectors.
- **Arrays:** checked against their element's alignment as written; larger
  than 16 bytes and not one element the target's vectors hold, NO_CLASS
  without merging, so that `union {float x8; char c[20];}` is one YMM register
  with AVX; elements of no size all at the array's offset. Hence `END_MEMORY`.
- **MEMORY where `classify` sets no class**, which starts each type at MEMORY:
  `__fp16` (`BuiltinType::Half` isn't among its kinds), `nullptr_t`
  (`NullPtr` neither), every `_Atomic` type (it has no `AtomicType` case),
  `_BitInt`s past 128 bits, `_Complex __float128`, and `<1 x double>` ("gcc
  passes <1 x double> in memory").
- **`UNCOUNTED`:** a scalar in memory is passed as its value
  (`getIndirectResult`'s first case), which `computeInfo` doesn't count:
  `nullptr_t` in a general register, an `_Atomic` scalar as its value type
  passes (a general register, two for an `i128`, a vector register, or, for
  `_Atomic long double`, x87's on the stack, which leaves it plain MEMORY; a
  vector of one element as its element, as LLVM scalarizes `<1 x T>`, and a
  `<1 x i128>` as two `i64`s; a vector of bools as the integer clang stores
  it as, `ConvertTypeForMem`'s; and refused where `getVectorTypeBreakdown`
  splits it into more values than a location holds, or promotes the elements
  of `_BitInt`s narrower than a byte); and the `SPLIT` and shifted arguments
  after them.
- **Vectors:** of 4 bytes or less INTEGER whatever their elements ("gcc
  passes the following as integer"); `<1 x long long>` SSE on Linux
  (`classifyIntegerMMXAsSSE`); of `__int128` and wider than 16 bytes MEMORY
  on Linux (`passInt128VectorsInMem`); of 32 and 64 bytes SSE, SSEUP only when
  named and within `vector_bytes`; illegal vectors (`IsIllegalVectorType`)
  `byval` in memory and returned as values.
- **In memory:** an aggregate or an illegal vector as a `byval` copy aligned
  to the larger of 8 and its alignment (`getIndirectResult`), of its LLVM
  type's alloc size (`getTypeAllocSize`), at least 8 bytes
  (`CCIfByVal<CCPassByVal<8, 8>>`); `_BitInt`s as aggregates
  (`isBitIntType`, for results too); other scalars in LLVM's slots for their
  types, each aligned to its size (`CCAssignToStack`: 8 bytes for `i32`,
  `i64`, `f32` and `f64`, 16 for `f80`, `f128` and 16-byte vectors, 32 and 64
  for wide vectors; and 16 for an `i128`, `CC_X86_64_I128`'s
  `AllocateStack(16, Align(16))`).
- **Registers:** an `i128` in two consecutive registers or on the stack
  (`CC_X86_64_I128`); a `WIDE` vector of a variadic call on the stack
  (`CCIfNotVarArg`); a value whose low eightbyte is padding in its high one's
  register alone (`getDirect(HighPart, 8)`); narrow integers extended
  (`isPromotableIntegerTypeForABI`, `getExtend`).
- **Results:** rax and rdx, xmm0 and xmm1, st0 and st1 (`classifyReturnType`,
  `RetCC_X86_64_C`, `RetCC_X86Common`'s `f80` registers); scalars in memory as
  their values (`getIndirectReturnResult`), split across up to four vector
  registers, or through a hidden pointer where LLVM can't return them in
  registers; `long double` in st0 and `_Complex long double` in st0 and st1,
  though both go in memory as arguments. A vector's elements, where LLVM
  scalarizes it, in rax, rdx and rcx for integers, xmm0 and xmm1 then st0 and
  st1 for doubles, xmm0 and xmm1 for `fp128`s, and st0 and st1 for `f80`s.
- **`va_arg`:** `EmitVAArg` and `EmitX86_64VAArgFromMemory`, which classify
  the canonical type as an unnamed argument and read the overflow area aligned
  to its alignment past 8.
- **clang's LLVM types:** `getIndirectResult`'s integers, which LLVM may give
  a register clang didn't count; `GetX86_64ByValArgumentPair`'s widened low
  parts, by `GetSSETypeAtOffset` and `GetINTEGERTypeAtOffset` over the
  record's LLVM type (`CGRecordLowering`); `CC_X86_64_I128`'s unsplit `i128`
  and its slot aligned to 16; results LLVM demotes to a hidden pointer
  (`CanLowerReturn`, then `sret` added by LLVM); `CodeGenTypes`'
  `{T, [1 x i8]}` for an `_Atomic` of a type of no size, and the capstone
  `CGRecordLowering`'s `insertPadding` leaves in a struct after an overrun;
  `getVectorTypeBreakdown`'s values for an `_Atomic` vector, and for a vector
  that `GetByteVectorType` passes as its own type (a record of one, through
  `isSingleElementStruct`) or `getIndirectReturnResult` returns as its value;
  `ConvertTypeForMem`'s integer for a vector of bools and LLVM's packed
  vectors of `x86_fp80`s and narrow integers, smaller than the C types; and
  LLVM's own placement of values clang didn't count (`CC_X86_64_C`): see
  "Where clang's LLVM types decide".

## Where clang's LLVM types decide

The cross-check found these rules, in which the LLVM IR type clang gives an
argument or a result, not its classes, decides where it goes. None is in the
psABI. Each was confirmed with `clang -S -emit-llvm` probes of clang 23.1.3
and has a fixture:

- **Integer values instead of copies.** Once clang's count has no general
  register left, `getIndirectResult` passes an aggregate of 8 bytes or less,
  aligned to at most 8, as an integer of its size, MEMORY or not. LLVM gives
  it a general register if it still has one (after the counts differ), and 8
  bytes of the stack otherwise. A struct of a flexible array member alone is
  an `i0`, which takes no slot (`EMPTY`); clang crashes now and then on `i0`
  arguments (in `LowerArguments` and in `ADCE`), so the cross-check passes a
  `long` in their place.
- **Widened low parts.** `GetX86_64ByValArgumentPair` widens a low part
  narrower than 8 bytes when the high part's type isn't aligned to 8: a
  `half` or a `float` to a `double`, which changes nothing, and anything else
  to an `i64`, which goes in a general register though clang counted a
  vector one (`LOW_GENERAL`). That is a `bfloat`, `<2 x half>` or `<2 x
  bfloat>` before an `i32`, a `float` or the like: `struct { __bf16 a, b;
  _Alignas(8) int c; }` passes in rdi and rsi. Bit-fields' access units
  decide the high part's type: `struct { _Complex _Float16 h; _Complex long
  z[0]; _BitInt(8) a : 3; unsigned char b : 8; }` is `(i64, i16)`, its two
  runs one `i16` alone in the high eightbyte, and with `union { short s;
  struct { unsigned char a : 8, b : 8, c : 8, d : 8; } p; }` there in their
  place, `(i64, i32)`: LLVM stores the union as the struct's `i32`, aligned
  to 4, over the `short`. `struct { _Complex _Float16 h; long z[0]; unsigned
  a : 24; char c; }` keeps its `<2 x half>`: its unit, a `[3 x i8]` before
  the `char`, leaves the high part an `i64`.
  And it is the `fp128` that
  `getFPTypeAtOffset` finds at offset 0 of a union stored as a `__float128`
  (`abi_layout`'s `FP128` leaf) with SSE, SSE or SSE, INTEGER classes: 16
  bytes, so that the high part can't start at 8, and the low part widens to
  an `i64` (the assertion that it is an integer is off in release builds).
  `union { __float128 q; double d[2]; }` is `{i64, double}`, in rdi and xmm0,
  and `union { __float128 q; struct { double d; long l; } s; }` is `{i64,
  i64}`. A vector of one `__float128` is no `fp128` to it: a union of one and
  `double[2]` passes in xmm0 and xmm1.
- **Records SSE, SSEUP of a size no vector register has.** A union of a
  16-byte vector and a longer array, packed or aligned below its size, is SSE,
  SSEUP at 17 to 63 bytes but 32 where the target's vectors are as wide (the
  array, past 16 bytes and not one element, adds NO_CLASS: a union up to the
  target's width, 32 bytes at `-march=x86-64-v3` and 64 at `-v4`).
  `GetByteVectorType` gives it `<size / 8 x double>`, which LLVM widens to the
  register of the next power of two and passes with only those doubles'
  bytes, its payload (`abi_vector_payload_bytes`, #2113): 17 to 23 bytes as
  `<2 x double>` in xmm0, losing the rest; 24 to 31 as `<3 x double>` in ymm0;
  33 to 39 as `<4 x double>` in ymm0 too; and 40 to 63 as `<5 x double>` to
  `<7 x double>` in zmm0. Its result's `part_bytes` is its payload. Its pass
  bits are `VECTOR` and, past 16 bytes of payload, `WIDE`. Where LLVM puts the
  vector on the stack, a named one of a variadic call (`CCIfNotVarArg`) or one
  that clang's count gave a vector register LLVM no longer has (after
  `UNCOUNTED` `_Atomic` doubles), it takes a slot of its register's width,
  aligned to it (16 bytes for `<2 x double>`, 32 for a ymm register's and 64
  for a zmm one's) and holding the payload alone, `PAYLOAD` where the C type's
  bytes run past it. A byval copy, once clang's count has no vector register
  for it, and `va_arg`'s overflow area keep every byte of the C type in a
  slot of its size rounded up to 8; `va_arg` takes a 17–23-byte one's 16 bytes
  from one save-area slot, and a `WIDE` one as an unnamed argument goes in
  memory (see "va_arg", the `WIDE` union). Keeping the C size is
  necessary: clang's local objects and byval arguments still contain all of
  its bytes. At x86-64's 16-byte target width these records are MEMORY and
  keep every byte for arguments and results, as those past the target's width
  do. Tier 0 loads a payload no register is as wide as, 24, 40, 48 or 56
  bytes, in pieces that don't read past the record (a broadcast of its last 8
  or 16 bytes, then inserts of the lanes before them: `tier0_payload_load`)
  and stores it in pieces that don't write past it (`tier0_payload_store`).
  Tier 1 takes them too (#2798), each payload a part of its register's width
  (`tier1_select_part_width`): a call's argument waits in that many staging
  slots, or a zmm one's in zmm16 and on, loaded there in those pieces; a
  call's result is stored in them; a parameter's copy is as wide as its
  register and takes it whole; the function's own result is loaded in them
  from its address; and a `PAYLOAD` slot is a part of the payload's bytes
  alone, which a call copies into it and a parameter's copy takes from it
  whole, through the vector scratch register. `tests/calling-convention/short-sse.c`
  and `wide-sse.c` cross clang in both directions, with strict Tier 1, and
  clang's cross-check worlds pass such records of 20 to 63 bytes
  (`abi_test_world_sse_records`).
- **`i128` storage.** An `i128` at a record's offset 0 makes the record one
  `i128` value (`PAIR`), which LLVM never splits, in a stack slot aligned to
  16 whatever the record's alignment. With a NO_CLASS high eightbyte too, as
  in a union stored as an `i128`, clang still counts and passes two INTEGER
  eightbytes: a probe after five `long`s tells, since the union then goes
  `byval` rather than in r9. So it does with an SSE high eightbyte, since
  `classifyArgumentType` returns the `i128` an INTEGER low eightbyte reads
  before it looks at the high one: a union of `struct { unsigned __int128 :
  125; }`, which has no class and is an `i128` to LLVM, and `struct { long l;
  double d; }` passes in rdi and rsi, and a `double` after it takes xmm0. An
  INTEGER high eightbyte under another low one reads that `i128` too, from
  offset 8 (`GetINTEGERTypeAtOffset` returns an `i128` at any offset into
  it): after an SSE low eightbyte the value is `{i64, i128}`, three general
  registers that hold none of the high eightbyte's bytes, and alone it is an
  `i128` in two general registers that clang counts as one. The module
  refuses both (`UNSUPPORTED`). An access unit is an `i128` only where its 16
  bytes fit (see "Bit-fields' access units"): after an uncounted `_Atomic
  int` and four `long`s, `struct { unsigned __int128 x : 65; }` goes whole on
  the stack and a `long` after it takes r9, while packed (an `i64` and an
  `i8`) it is split between r9 and the stack, as is `{ unsigned __int128 x :
  65; char c; }`, and `{ unsigned __int128 a : 60, b : 10; }` is one `i128`.
- **Zero-length arrays.** clang keeps one in its LLVM type of a record, as
  `[0 x %struct.big]`, aligned as its element however large: `struct {long
  a, b; struct {__int128 x; long y;} z[0];}` is aligned to 16 there, so in a
  union with an `__int128` it ties, and the first of the two is the union's
  storage: two `i64`s, or one `i128` (`PAIR`). A packed element, aligned to 1,
  leaves the struct at 8, and the `__int128` wins wherever it is; so does an
  element whose access unit is bytes, as in `{unsigned __int128 x : 65;
  char c; long d;}`, which LLVM's type aligns to 8, or one that a unit off its
  alignment packs, as `{char c; unsigned __int128 a : 16; char d[20];}` (an
  `i16` at 1). An `_Atomic` of a struct of no size takes that alignment as its
  size: `_Atomic(struct {struct {__int128 x; char c[100];} z[0];})` is 16
  bytes to LLVM, as `_Atomic(struct {__int128 x[0];})` is.
- **Demoted results.** A vector result that would need more than four
  registers, or of `__int128`s wider than 16 bytes, is a value in clang's IR,
  and LLVM's demotion adds the hidden pointer, which clang doesn't count
  (`DEMOTED`): for a `struct {long, long}` after four `long`s, returning
  `float __attribute__((vector_size(128)))` without AVX, clang splits the
  struct between r9 and the stack. GCC 16 returns such a vector through the
  psABI's hidden pointer, which it counts.
- **Vectors of one element.** LLVM scalarizes `<1 x T>`: an `_Atomic` vector
  of one `short` goes in a general register, and a `<1 x i128>` (of an
  `__int128` or a `_BitInt(128)`) splits into two `i64`s (`HALVES`), as a
  real `i128` never does. One of a wider `_BitInt` is more parts than a
  location holds (`UNSUPPORTED`).
- **LLVM's free registers.** Where clang counts registers that LLVM doesn't
  use (for a named `WIDE` vector of a variadic call, a `PAIR` on the stack),
  the values clang then sends to memory as values take the registers LLVM
  still has.
- **Copies larger than the C type.** clang's LLVM type for an `_Atomic` of a
  type of no size is `{T, [1 x i8]}` (`CodeGenTypes`; `getTypeInfo` gives
  such an `_Atomic` a byte), as large as LLVM aligns `T`: 16 bytes for
  `_Atomic(struct { __int128 x[0]; })`, of 1. A `byval` copy takes LLVM's
  size, a slot of 16 here (`LARGER`). Of a packed `T`, aligned to 1, it takes
  16 while clang has a general register free, and once it has none an `i8`'s
  8 bytes, since `getIndirectResult`'s integer has the C size (`GROWN`).
  `CGRecordLowering` lays out a struct's members at their C offsets with
  their LLVM types, and a capstone at its size. Where a member's type runs
  past the next member's offset, `insertPadding` records a negative padding
  at its end, which the sort puts after the capstone and `pop_back` drops in
  the capstone's place. So a struct that ends in such an `_Atomic`, which
  only a packed one can, is the `_Atomic`'s LLVM type and an `i8` past the
  `_Atomic`'s offset: `packed { char c; _Atomic(struct { __int128 x[0]; })
  a; }` is 18 bytes to LLVM, of 2, a slot of 24, and `GROWN`. Where a member
  follows the overrun, clang moves it and those after it to other offsets
  than `offsetof` gives. For `{ char c; _Atomic(...) a; char d; }` (64 bytes
  to LLVM, of 32), `p->d` reads byte 32 where `offsetof` says 17, a clang bug
  that only builds with assertions catch. The struct's LLVM size can also wrap
  past 2^64, as a negative padding left in it is
  `[18446744073709551601 x i8]`. There is no layout to follow, and the module
  refuses such a struct (`UNSUPPORTED`). It also refuses one holding a type it
  keeps no LLVM size of: an array of them, an `_Atomic` of a `LARGER` struct,
  or a `LARGER` struct, unless the next member leaves that struct's slot
  room; and an `_Atomic` of a type of no size whose alignment comes from a
  vector of 64 KB or more, aligned past the 2^15 the storage holds
  (`STORAGE_INEXACT`; through an array of none of them, a larger record's or a
  record's with a flexible array member and a size comes from its members',
  `abi_wide_alignment`'s walk). A union is never
  larger: `lowerUnion` cuts its storage to its size.
- **Vectors LLVM breaks up.** clang passes a vector as its LLVM type, `<N x
  T>`: an `_Atomic` one always, as its value, and another where its classes
  are SSE, SSEUP (`GetByteVectorType`, `<2N x i64>` for `i128`s) and as a
  result in memory (`getIndirectReturnResult`). A record or an array of one
  such vector (`isSingleElementStruct`: but empty members, as large as it,
  through nested ones) passes and returns as the vector. Up to 8 bytes the
  classes coerce a vector that isn't `_Atomic` to an integer or a `double` of
  its size instead. `getVectorTypeBreakdown` gives `<N x T>` one vector
  register when LLVM has a vector type of N elements or of the next power of
  two: 16 bytes always, 32 and 64 within the target's registers, and v8f16 for
  16-bit floating elements, fewer than eight (X86's override). Otherwise LLVM
  passes each element as a value of its own:
  - `_Atomic` `<3 x i8>`, `<5 x i8>` to `<7 x i8>` and `<3 x i16>` go in a
    general register an element at every width; three of them return in al,
    dl and cl, more through a hidden pointer.
  - Two or more elements of 16 bytes or more go as `i64` halves, 16-byte stack
    slots or a vector register each. A vector of long doubles passes as
    `f80`s, each in a 16-byte stack slot, though clang counted a vector
    register (even for one of them, 16 bytes, which LLVM scalarizes), and
    returns in st0, in st0 and st1 (10 bytes apart, as clang packs them in
    memory: `part_bytes` 10), or through a hidden pointer. A vector of two or
    more `__float128`s passes an `fp128` in each of LLVM's next vector
    registers, where clang counted one for them all, and returns in xmm0 and
    xmm1 or through a hidden pointer. A vector of `_BitInt`s wider than 128
    bits passes as `i64`s in general registers (four for `<1 x _BitInt(256)>`
    at `-march=x86-64-v3`) and returns through a hidden pointer, as does one
    of `_BitInt(128)`s in memory, like one of `__int128`s.
  - A vector in memory whose length isn't a power of two returns an element at
    a time: three 8-byte integers in rax, rdx and rcx (`ext_vector_type(3)` of
    `long` at `-march=x86-64`), three doubles in xmm0, xmm1 and st0 (`fldl` of
    the third: `part_bytes` 8), and five floats or more through a hidden
    pointer, as no return registers are left.
  - A vector of `_BitInt(128)`s isn't an illegal vector (that takes
    `__int128`s), so once clang's count has no vector register for it, clang
    passes it as its value, `<N x i128>`, rather than `GetByteVectorType`'s
    `<2N x i64>`: after eight `double`s one goes in rdi and rsi (r9 and a
    stack slot with one general register left), two in four general registers
    at `-march=x86-64-v3`, four in six and two stack slots at `-v4`. A record
    of one passes as a copy then.

  No location holds more than two registers, nor gives clang's count of one
  vector register where LLVM uses others, so the module refuses these as
  arguments (`UNSUPPORTED`), as it does a vector wider than the target's
  registers, which LLVM splits across several, and keeps their results.
- **Vectors of bools and of narrow `_BitInt`s.** clang stores a vector of
  bools as an integer of its bits, at least 8 (`ConvertTypeForMem`): its
  storage and layout are that integer's. An `i8` (8 bools or fewer), `i16`,
  `i32` or `i64` is a leaf `GetINTEGERTypeAtOffset` takes, so that `struct {
  __bf16 a, b; _Alignas(8) bool v __attribute__((ext_vector_type(8))); }`
  widens its low part into rdi (`LOW_GENERAL`), which an `i9` for 9 bools
  doesn't; and 128 bools are an `i128`, so that a union of them and a `long`
  is one `PAIR`, in rdi and rsi. An `_Atomic` vector of bools passes as that
  integer. Up to 64 bits it is one general register: an `i10` goes in r9 after
  five `long`s, uncounted, and ax holds one as a result. From 65 to 127 bits
  it is two halves, which LLVM splits as it never does an `i128` (`HALVES`).
  128 bits are one `i128` (`PAIR`), and past them more parts (`UNSUPPORTED`).
  clang's atomic loads of most of them (every width that isn't 8, 16, 32, 64 or
  128 bits) crash its instruction selection, so a caller clang compiles can't
  pass one. Its callee compiles. A vector of bools that isn't `_Atomic` is
  `<N x i1>`: up to 8 bytes the classes' integer or `double`, and from 16
  bytes up N values, each an `i8` in a general register or an 8-byte slot (65
  bools take edi to r9d and 59 slots), returned through a hidden pointer that
  clang doesn't count (`DEMOTED`). A vector of `_BitInt`s narrower than a byte
  is `<N x iK>`, its elements packed in memory, and promoted to a byte each in
  a vector register (`<16 x i4>` in xmm0), or to 16 bits in an `_Atomic` one's
  (`<8 x i4>`): no copy of the C type's bytes gives those, and the module
  refuses them (`UNSUPPORTED`).
- **Copies smaller than the C type** (`SMALLER`). A vector of bools, of long
  doubles (`<N x x86_fp80>`, 10 bytes an element) or of narrow `_BitInt`s is
  smaller to LLVM than to `sizeof`: 48 bytes for 257 bools, of 64, 80 for 513,
  of 128, 32 for `ext_vector_type(3)` of long double, of 64, and 16 for 32
  `unsigned _BitInt(4)`s, of 32, each LLVM's bytes rounded up to a power of
  two (to 16 past 64 bits for an integer). A `byval` copy takes those bytes,
  and the arguments after it follow them (the `long` after 513 bools at 80).
  clang's own objects of these types are that small too: its locals take the
  LLVM type (`alloca i257` for 257 bools), so that a `memcpy` of `sizeof`
  bytes into one runs past it, and a callee must store no more than LLVM's
  bytes through a hidden pointer.

## Where GCC passes otherwise

GCC 16.2 lays out or passes these otherwise than clang 23. The module follows
clang in every one, and the cross-check's GCC worlds leave them out, each
named in the test where it is. Six are GCC bugs, which crash GCC or make it
disagree with itself.

**Classification:**

- **`_Atomic` types and `nullptr_t`:** clang makes every one MEMORY, so
  `_Atomic` aggregates and records with an `_Atomic` or `nullptr_t` member go
  in memory and `_Atomic` scalars and `nullptr_t` pass uncounted; GCC
  classifies them as their values.
- **Flexible array members:** clang puts the record in memory; GCC classifies
  the rest.
- **Vectors of 4 bytes or less of floating elements:** clang INTEGER (GCC's
  rule once), GCC 16 SSE.
- **Bit-fields:** clang skips unnamed ones; GCC classifies those of a nonzero
  width, and a union's by their declared type, not their width (a zero-width
  one too).
- **A vector of one `__int128` in an aggregate:** GCC classifies it as one
  eightbyte.
- **Members of no size:** GCC ignores them, where clang makes a record larger
  than 16 bytes MEMORY, or a member that ends one at 16 (see `END_MEMORY`).
- **Misaligned members:** clang checks each member at an offset its type's
  alignment divides, GCC each scalar at one its size divides (and no
  `_BitInt`). They agree for scalars and arrays of them, but not for records,
  unions and aligned typedefs that packing, or a typedef that lowers an
  alignment, moves off their alignment.
- **Wide unions with a long array:** clang classifies an array wider than 16
  bytes in a union as nothing, so `union { __m128 v; char c[24]; }` is SSE,
  SSEUP to clang and MEMORY to GCC. They agree on a vector wrapped in records
  of one member its size.
- **Narrow low parts:** GCC passes a `LOW_GENERAL` type's low eightbyte in a
  vector register, as the psABI says.
- **`_Complex _Float16` in an aggregate (a GCC bug):** GCC 16 classifies one
  at any offset but an eightbyte's start as two classes, the second the next
  eightbyte's (`classify_argument`'s `HCmode`).
- **Arrays of complex chars and shorts (a GCC bug):** GCC classifies an array
  member by its first element and repeats that element's classes, and a
  `_Complex char` or `_Complex short` element that crosses an eightbyte gives
  the next one GCC's INTEGERSI class, of which it passes 4 bytes once the
  record is 16: in `struct { char c[6]; _Complex short s[2]; }` aligned to 4,
  `s[1]`'s imaginary part, at bytes 12 and 13, reaches neither GCC's callee
  nor, from GCC's caller, clang's. GCC's worlds pass no type that holds an
  array of a type holding one (`abi_test_holds`).

**Passing:**

- **Vector results MEMORY by their size:** clang returns them as values
  (xmm0 for `<1 x double>`, xmm0 and on for one wider than the target's), GCC
  through a hidden pointer. GCC also counts the hidden pointer of a result
  clang `DEMOTED`s.
- **Named `WIDE` arguments of variadic calls:** LLVM on the stack, GCC in a
  YMM or ZMM register, as the psABI says.
- **Unnamed `WIDE` aggregates (a GCC bug):** GCC gives a union of vectors as
  wide as a vector register an integer mode, so its caller passes it in a
  register and its `va_arg` reads 32 or 64 bytes from the register save
  area, past the 16 a register has there; GCC 16 crashes calling itself so.
- **`_Complex __bf16` (a GCC bug):** GCC passes it in two SSE registers but
  counts one, as neither its `va_arg` nor clang reads it.
- **`va_arg` of a raised alignment (a GCC bug):** both compilers place a
  typedef that raises a type's alignment by the type's own, but GCC 16's
  `va_arg` copies one raised to 16 or more from the overflow area with an
  aligned load (`movdqa`), which faults at an offset 16 doesn't divide; at
  `-O1` and `-O2` GCC crashes calling itself so.

**Layout and spelling:**

- **What GCC can't spell:** `__fp16` on x86-64, `_Complex __float128`,
  clang's `ext_vector_type` and complex `_BitInt`s.
- **Arrays:** GCC refuses an array of length 0 before a struct's last member,
  and an array whose element's size isn't a multiple of its alignment.
- **Enums:** GCC ignores `aligned` on an enum, and gives one whose values no
  64-bit type holds `__int128`, where clang gives it `long`.
- **Bit-fields:** GCC places a bit-field of an aligned typedef by the
  typedef's alignment, clang by its type's. Clang checks that a bit-field fits
  its type's storage unit before it aligns the field as an `aligned` attribute
  on it says, and GCC after: a field aligned below its type's alignment, which
  crosses the unit only once aligned, is moved to the next unit by GCC and
  left across it by clang. So
  `struct { char c; unsigned long f : 45 __attribute__((aligned(4))); }` has
  `f` at byte 8 in GCC and at byte 4 in clang, and GCC's worlds give a
  bit-field no alignment below its type's. The plain test checks the rule
  without compilers (`abi_test_gcc_bit_fields`), whatever `--seed` says: on
  fixed fields, then on worlds from the fixed seeds 1 to 16, where GCC's must
  have no such field and clang's some. And
  GCC 16 gives a `_BitInt(128)` bit-field of all 128 bits, at an offset 16
  divides, TImode's alignment, 16, which raises its record's:
  `struct { _BitInt(128) x : 128; char c; }` is 32 bytes aligned to 16 there,
  and 24 aligned to 8 to clang (and to GCC with a 127-bit field, or with the
  field at 8).
- **Declarators' attributes:** GCC applies a declarator's attributes before
  the `vector_size` of its declaration's specifiers, dropping the `aligned` of
  `typedef long __attribute__((vector_size(8))) *T __attribute__((aligned(32)))`
  and the `packed` of a member `unsigned char __attribute__((vector_size(16)))
  m __attribute__((packed))`, which it sees on an `unsigned char`.
- **A crash:** GCC 16's `bitintlower` pass fails on a `_BitInt` as wide as a
  vector register copied into place with `memcpy` before a call whose result
  is an aggregate, so the test's C loads such an argument as its type.

## Tests

`./build/compiler test-calling-convention [--seed N] [--count N]
[--cross-check] [--signatures N] [--clang PATH] [--gcc PATH] [--buster PATH]
[--keep]`. `--seed N` changes every random input, `--count N` the random
worlds' sizes and how many random calls are assigned (2,000 by default),
`--signatures N` the cross-check's signatures per run (400), `--clang` and
`--gcc` its compilers, `--buster` the compiler of our side's C in the compiled
runs (this executable, `/proc/self/exe`, by default), and `--keep` keeps its
files. The counts below are the defaults'
(seed 1).

- **Merge** (192 checks): clang's `merge` and `postMerge` written again as
  clang writes them, against the module's on every pair of classes and both
  kinds of size; the module's merge must equal clang's but where clang stops
  at MEMORY.
- **Builtin projection:** independently recomputed scalar rows and all metadata
  at each supported width and both char modes, including zero and partial
  builtin prefixes, reserved holes, small/requested capacities and refusals,
  poisoned padding and tails, and the first derived type's ordinary scheduling.
- **Fixtures** (3,662 checks): types whose classes, pass bits and
  results clang's IR shows (`clang -O1 -S -emit-llvm` of functions that take
  and return them, read for `byval`, `sret`, the coerced types and the
  attributes), at each of the three vector widths, by `abi_classify_all` and
  by its scan alone (`abi_classify_scan`, the route without scratch for the
  levels), each on its own: every scalar, `_BitInt` and complex type, `__fp16`, `nullptr_t`
  and `_Atomic` ones, small and wide vectors, vectors of one element, and
  records with bit-fields, padding, packing, alignment, flexible and `_Atomic`
  members, x87 members in unions, wide vectors in records and unions, nesting,
  `i128` storage (`_BitInt`s and bit-fields in structs and unions, runs of
  bit-fields that are an `i128` or, packed, followed by a member or split at a
  byte, not, unions of a struct of an unnamed bit-field, one `PAIR` under an
  SSE high eightbyte too and refused with an INTEGER high eightbyte under
  another low one, and unions whose struct holds a zero-length array of a
  larger record, plain (of 32 bytes, and of 80, whose row doesn't wait for its
  members), nested, packed or with a run of bit-fields that is an `i128` or
  bytes, which ties with an `__int128` or doesn't, and four whose larger
  record one of `abi_wide_alignment`'s rules alone aligns to 1: a member off
  its own alignment, a record off its own, a size its alignment doesn't
  divide, and a union's members) and narrow low parts (`{__bf16, _Alignas(8)
  char}` and its kin). Then structs' bit-fields in
  access units (`abi_test_build_units`), each with its LLVM type as the module
  keeps it, its `storage` and `layout`'s scalars (`abi_test_llvm`), as clang's
  IR has it: runs merged into an `i16` and an `i32` in an INTEGER high
  eightbyte, which widen a `<2 x half>` low part (`LOW_GENERAL`), and a `[3 x
  i8]` there, which doesn't; a union in the high eightbyte whose storage member
  the merged unit's alignment decides; merging that stops at a struct's end and
  before a `char`; `{long : 8}`, an `i8`; a zero-width bit-field between two
  units; an `i16` at 1 that packs `{char, int : 16}`, and one that packs a
  struct aligned to 16 by its `unsigned __int128 : 16` (a union of it and an
  `__int128` stores the `__int128` either way round: `PAIR`), and in a record
  larger than 16 bytes in a zero-length array (`abi_wide_alignment`);
  `{__int128 : 8}`, an `i8` aligned to 1, which a union with an `__int128`
  doesn't store; and an `_Atomic` of a struct of no size whose zero-length
  array's element has such a unit, a copy of a byte. Then the `_Atomic`
  types clang's LLVM types decide, with the slots that `-mllvm -stop-after=finalize-isel`'s fixed stack objects
  show: `_Atomic`s of structs of no size, `LARGER` and `GROWN` ones among them
  (of a packed one, of a flexible array member's `unsigned _BitInt(127)`, of
  one aligned by an array of none of a record larger than 64 bytes, and of an
  array of none of a 32 KB vector or of a record holding one, 32 KB to LLVM),
  and of aligned typedefs of an empty struct and of a 32-byte one, aligned to
  8; packed structs ending in one (17 to 117 bytes to LLVM, and 32 KB and a
  byte), structs and a union with room for one, the C layout, and the structs
  refused (a member after the overrun, a member of no size or a flexible one,
  a struct ending in one, an `_Atomic` of one; and `_Atomic`s of structs of no size aligned by a
  vector of 64 KB, past what the storage holds, or by a record holding one,
  and a packed struct ending in the first); a union at offset 1 of an empty
  struct and an array of none of an `_Atomic` of an `aligned(16)` typedef of
  one (through an `aligned(1)` typedef), which passes as an `i8`, since clang
  checks a member's offset against its canonical type's alignment, and the
  canonical `_Atomic` drops its value's typedefs; and `_Atomic` vectors in one
  register (`<8 x i8>`, `<9 x i8>`, `<3 x half>`, `<17 x i8>` with AVX),
  refused (`<3 x i8>`, `<5 x i8>`, `<3 x i16>`, two `__int128`s, `long
  double`s or `__float128`s, a `_BitInt(256)`, `<17 x i8>` without AVX, eight
  `_BitInt(4)`s), in two halves (`<1 x _BitInt(128)>`), of one `_BitInt(4)` as
  its integer, and of bools (10 and 64 in a general register, 65 in halves,
  128 a `PAIR`, 129 refused). Then the vectors that aren't `_Atomic` which
  LLVM breaks up or packs (`abi_test_build_split_vectors`): of bools (8 in
  rax, 64 in xmm0, 65 refused, 129, 257 and 513 in memory where the target's
  registers don't hold them, copies of 32, 48 and 80 bytes, `SMALLER` but the
  first, and a hidden pointer as a result); records of 128 bools refused with
  them (a struct, a union, beside an `int[0]`, a struct of a struct, a struct
  of an array of one of 65), but not a union of them and a `float` vector or
  of 256 bools and a `char[20]`; a union of 128 bools and a `long` one `PAIR`,
  of 100 not; a struct of two `__bf16`s and 8 bools aligned to 8
  `LOW_GENERAL`, of 9 not; long doubles (one refused, st0; two in memory or
  refused, st0 and st1 10 bytes apart; three and four in memory, copies of 32
  and 64 bytes, or refused, through a hidden pointer; a struct of one refused,
  a union of one and a `double` not); `__float128`s (one in xmm0, two in
  memory or refused, xmm0 and xmm1, four through a hidden pointer); `_BitInt`s
  (one of 256 bits refused or in memory; one, two and four of 128 refused in a
  vector register, a struct of one not, and in memory through a hidden
  pointer; `unsigned _BitInt(4)`s: eight in xmm0, `SMALLER`, sixteen refused,
  32 a copy of 16 bytes); and lengths that aren't a power of two in memory
  (five floats and five doubles through a hidden pointer, three `long`s in
  rax, rdx and rcx, three doubles in xmm0, xmm1 and st0). Then thirty-two calls
  whose locations clang and LLVM give, with their totals: an `UNCOUNTED`
  `nullptr_t` that splits a struct; a `PAIR` on the stack with r9 taken by the
  `long` after it; a high eightbyte alone on the stack; an `UNCOUNTED`
  `_Atomic double` in xmm7; a hidden pointer; a struct of a flexible array
  member alone, in an 8-byte slot while a general register is free and in none
  after (an `i0`); a `LOW_GENERAL` struct in two general registers; a union
  stored as an `i128`, counted as two registers, on the stack after five
  `long`s; after an `UNCOUNTED` `_Atomic int` and four `long`s, a packed run
  of bit-fields split between r9 and the stack, and a run that is an `i128` on
  the stack with r9 taken by the `long` after it; the `LARGER` copies' slots
  after five and six `long`s (16 bytes for `_Atomic(struct { __int128 x[0];
  })`, 24 and 32 for packed structs ending in one, and a `GROWN` one's 16 or
  its integer's 8 by clang's count); and `_Atomic` bool vectors after five
  `long`s (an `i10` in r9, which leaves the `long` after it on the stack; an
  `i65` `SPLIT`; an `i128` whole on the stack, the `long` after it in r9); and
  a union stored as an `i128` with an SSE high eightbyte, counted as two
  general registers too, on the stack after five `long`s and in rdi and rsi
  before a `double` in xmm0; a vector of 4,096 bools, which isn't `_Atomic`,
  returned through the hidden pointer LLVM demotes it to, in rdi, with the
  `long` after it in rsi (and one of 1,024, at every width); the 32 KB copy of
  an `_Atomic` aligned to 32 KB after six `long`s, the `long` after it at 32
  KB, and a packed struct ending in it, 32 KB and a byte in a slot of 32,776
  after five `long`s, with r9 left for the `long` after it, and an `i8` after
  six; and after a result of two `__int128`s in a vector, which LLVM demotes
  to a hidden pointer clang doesn't count (`DEMOTED`), and five `long`s, a
  struct aligned to 16 that clang counts in a register, an `i64` at stack 0
  (`LOW`), and the `long` after it at 8; and 513 bools after six `long`s, a
  copy of 80 bytes aligned to 128, the `long` after it at 80, and as a result,
  whose hidden pointer clang doesn't count, the sixth `long` on the stack; and
  that struct aligned to 16 after six `long`s, a copy of its 16 bytes at stack 0
  (not `LOW`: clang's count has no register), the `long` after it at 16; and two
  that access units decide, the union of `{__int128 : 8}` and an `__int128`
  whole on the stack after an `UNCOUNTED` `_Atomic int` and four `long`s, the
  `long` after it in r9, and that `_Atomic`'s byte in a slot of 8 after six
  `long`s, the `long` after it at 8. And
  `va_arg`'s plans for a `long` aligned to 32, which reads the overflow area
  aligned to 8, and for that union, from two general registers' slots. Last
  the levels across four calls by each path: a struct of 101 bytes ending in
  `packed {packed {_Atomic {__int128[0]}}}`, refused once it waits for that
  member, which it does because an earlier call classified a `LARGER` type;
  and `_Atomic`s of structs of no size classified two calls before, aligned to
  16 by the struct two levels deep in them: a flexible array's element, and in
  a struct of 128 bytes, which doesn't wait for it, a flexible array's and a
  zero-length array's element, whose structs of no size wait for what
  `abi_wide_alignment` reads. And the walk without scratch memory for its
  stack: with the thread's first scratch arena of 64 bytes and up, every type
  must be classified all the same, and the `_Atomic` that an array of none of
  a record of 116 bytes aligns must have its 16 bytes or be refused. And a
  chain of 80 records against the table's order (tags made first, then each
  completed with the next as its member, from the last), which
  `abi_classify_all`'s levels order and its scan, the fallback when 64 bytes
  of scratch can't hold the levels' columns, takes a pass per link: by each,
  and by the test's own scan, every type must be classified and every link
  be `{int}`'s INTEGER in a register. And records that many paths lead to: over a struct of 32 bytes aligned to 16, 64
  unions of two members of the one before, 2^64 paths, under a 60-second alarm
  (a walk per path wouldn't end), where by each path every type must be
  classified, and an `_Atomic` of a struct of no size that an array of none of
  the last aligns be a `LARGER` copy of 16 bytes.
- **Worlds and the oracle** (206,110 offsets compared, 275,180 checks): random
  worlds of types (scalars, vectors, complex types, `_BitInt`s, `_Atomic` and
  aligned types, structs of arrays of no size and `_Atomic`s of them, the
  vectors LLVM breaks up or packs in clang's worlds: of bools, of `_BitInt`s
  of 1 to 4 bits and of 128 to 512, of long doubles, of `__float128`s, and of
  lengths that aren't a power of two past 16 bytes; any of the worlds' types
  made `_Atomic`, and records and unions of them, small ones mostly, with
  bit-fields, arrays, nesting, packing, alignment and flexible array members,
  and in clang's worlds now and then an array of no elements of any type, a
  large record's among them), one at each vector width, one shaped for GCC and
  a rootless one at 32 bytes, without `_Atomic`s of types of no size,
  classified by `abi_classify_all` into one table and by its scan alone
  (`abi_classify_scan`, as it runs without scratch for the levels) into another,
  each checked on its own, never against the other: every classifiable type
  classified, and each classified type at each offset it can be at with the
  oracle's classes: clang's `classify` transcribed as clang has it, its
  recursion over members and elements a stack of frames, from the type table
  alone (no rows); and as an unnamed argument too. At seed 1 and the default
  count each table, column by column (rows, pass bits, stack bytes,
  alignments, `storage`, `layout` and results), must match a digest frozen
  from main, where the vector path and the twin #2924 removed agreed. Then
  every type is classified again, all at once with everything it reads
  classified, and neither table may change: only this shows a type the levels
  took before what it reads, and only in the rootless world: in the others an `_Atomic` of a type of no size makes
  every record wait for its members (see "Levels"). Without the zero-length
  array's wait, the rootless world fails at 9 of seeds 1 to 20, and the
  fixtures' levels at every seed; only the levels catch the flexible array
  member's.
- **Assignment** (33,417 arguments of random calls, 473,942 checks): random
  calls over a world's types, at each vector width, named and variadic, short
  and past the registers, with results in memory and in registers, assigned by
  `abi_assign` and by its per-call kernel over every call (`abi_assign_lanes`,
  with every scratch arena exhausted), each on its own:
  at seed 1, locations and totals against digests frozen from main; at any
  seed, every call within the registers there are, its stack arguments
  aligned, in order and within its stack bytes, and a call assigned again
  alone as in its batch; calls around the vector path's most arguments, which
  each route must assign as the frozen digest says: 65,542 `long`s (the last six of which would take rdi to r9
  again if the vector path kept them), 32,767 `__int128`s after a hidden
  pointer (65,535 general registers in its sum) and 32,768 without one, and
  the same of `_Complex double`; and the vector path on every prefix of up to
  40 arguments, with the argument and location columns ending at a `PROT_NONE`
  page, as on the same calls in ordinary memory.

### The cross-check

`--cross-check`, contract 4 on #135, needs no front end for its record runs;
its compiled runs put this compiler's own C on our side (below). For each
compiler (clang and GCC; `--clang`, `--gcc`) and each vector width it builds a
world of
types (600 random ones beside the builtin, `_BitInt` and vector ones),
signatures over its passable ones (`--signatures`, 400 by default), and their
locations from `abi_assign`. clang's first five are directed
(`abi_test_world_directed`): `(nullptr_t, long × 4, R, long)` for five structs
R of runs of bit-fields wider than an eightbyte (an `i128`, packed, followed
by a `char`, two bit-fields in one run, and a packed `_BitInt(128)` one),
which the uncounted `nullptr_t` leaves one general register where clang counts
two; in the compiled runs against clang, the first is `(nullptr_t, long × 5, U,
long)` (`abi_test_world_directed_compiled`) for a union U of 16 bytes whose high
eightbyte is padding, an `int` beside an empty struct aligned to 16, which clang
passes as its low eightbyte alone, an `i64`, there with a general register left
in its count and none in LLVM's: in one 8-byte stack slot, the last `long`'s
after it. clang's worlds, compiled ones too, also have eight packed unions of a
16-byte vector and 20 to 63 chars (`abi_test_world_sse_records`, #2113), which
the random records hardly make: records SSE, SSEUP of sizes no vector register
has up to the run's width, and MEMORY past it. The rest are random, with up to
21 named arguments and 6 unnamed, a fifth of the results `void`:

- **The C file** has the world's typedefs, written by `c_types_test.c`'s
  oracle, every signature's argument and result bytes (each value a valid
  representation of its type, floating values finite so that no copy through a
  register quiets a NaN's payload, with a mask of its meaningful bits: no
  padding, nor a `_BitInt`'s bits past its width, nor bytes clang doesn't
  pass: a NO_CLASS eightbyte's, and an SSE one's past its LLVM type's part, as
  `union { struct { char __attribute__((vector_size(16))) z[0]; _Complex float
  c; float f; } s; long __attribute__((vector_size(16))) w; }`, stored as its
  struct (the array aligns it to 16 in LLVM), passes as `(<2 x float>,
  float)`, without the vector's bytes 12 to 15), and per signature a C callee,
  which checks its parameters and its `va_arg`s, a C caller of our callee,
  which checks what our callee stored of its arguments, the al it got and the
  result it returned, and `main`, which runs them and checks what our caller
  stored of the C callee's result and the hidden pointer it got back.
- **Our object** has, per signature, a caller of the C callee and a callee of
  the C caller, generated as encoder records from the locations: stack
  arguments copied with `rep movsb`, register ones loaded (extended as their
  flags say), the hidden pointer and al set, the result stored (x87 parts with
  `fstp`, 80 bits each `part_bytes` apart, or a double's 64 for a part of 8)
  or copied through the hidden pointer, which our callee returns in rax.
  The records go through `x86_encode`, `link_add_code_fixups` and the object
  writer. This emitter is test code; production emission is #136's.
- The compiler's driver compiles the C (`-std=gnu23 -O1 -fno-strict-aliasing`
  and `-march=x86-64`, `-march=x86-64-v3` or `-march=x86-64-v4` for 16, 32 or
  64 bytes) and links it with our object and `-latomic`; the program runs
  every signature both ways and fails if a value differs where its mask says
  it means something, or a hidden pointer comes back wrong.

clang's signatures pass `_Atomic` types themselves as named arguments and
results, as well as records of `_Atomic` members and aligned typedefs of
`_Atomic` types (at seed 1, 82 to 117 `_Atomic` arguments and 9 to 19 `_Atomic`
results a run; GCC's worlds make no `_Atomic`, which GCC classifies as its
value). The clang worlds' `_Atomic`s of structs of no size reach them: at
seeds 1 to 20, 330 `LARGER` arguments, 167 of them `GROWN`, for which our side
copies a stack argument's own bytes, fewer than its slot's. clang's worlds
leave out a type passed in registers that holds an array of elements of no
size (`abi_test_empty_arrays`), on which clang 23 crashes now and then:
`getFPTypeAtOffset` and `GetINTEGERTypeAtOffset` divide an offset by such an
element's LLVM size, 0, where they look into it, as `GetSSETypeAtOffset` does
after the `_Float16` in `struct { long l; _Float16 h; struct {} e[1]; }`
passed by value. Their signatures pass no aligned typedef of an `_Atomic`
vector of bools, whose atomic loads crash its instruction selection, or a
union that holds a
vector LLVM packs into fewer bits than its bytes (of bools, but for a multiple
of 8 that fills them, of narrow `_BitInt`s or of long doubles): clang's LLVM
type for a union is its most aligned member's, the first of them, and its
copies through such a vector lose the other members' bits past it, as `union {
bool b __attribute__((ext_vector_type(9))); __bf16 h; }`'s `i9` loses `h`'s
top 7 bits. Nor do they pass a complex `_BitInt` past 128 bits of an odd number
of 64-bit limbs (129 to 192 bits, 257 to 320, ...): clang 23 types a complex
`_BitInt(N)` as LLVM's `{ iN, iN }`, whose parts LLVM aligns to 16 bytes, so
that its imaginary part isn't where the type's size puts it. For 129 bits,
`sizeof` gives 48 bytes, two parts of 24, but clang's code stores the
imaginary part at 32, 8 bytes past the object's end, and passes the value in
64 bytes. They make the vectors LLVM breaks up or packs, whose refused ones
no signature passes. For a `SMALLER` type the C side copies and checks LLVM's
bytes, as clang's own objects of it are no larger, and our callee stores those
through a hidden pointer. The unnamed arguments leave out the types the
default argument promotions change, `nullptr_t` and `_Atomic` ones, types
wider than 23 bytes that are SSE, SSEUP as unnamed arguments, types of no
size, `SMALLER` ones and `WIDE` vectors of `_BitInt(128)`s, whose calls and
`va_arg`s clang passes differently (see "va_arg"), and `LOW_GENERAL` ones. Two
kinds of argument become `long`s, since clang disagrees with itself on them:
one that clang would pass as an `i0`, which its passes crash on now and then,
and an unnamed one that clang's `va_arg` reads elsewhere than its call puts it
(`abi_test_va_disagreement`, from `abi_va_arg`'s plans and the named
arguments' totals; see "va_arg"), which is also where the cross-check runs
`abi_va_arg`. GCC's worlds leave out what "Where GCC passes otherwise" lists.
The cross-check doesn't see a missing extension (each side compares a value's
own bytes), which the fixtures' `SIGN` and `ZERO` check instead. The files go
in a directory under `$TMPDIR` (or `/tmp`), removed unless `--keep` or a
failure.

**The compiled runs** (#137): four more runs, against clang and against GCC at
16 bytes and at 64 (`-march=x86-64-v4`, both sides), put C that this compiler
compiles on our side. Their worlds (`AbiTestWorld.compiled`,
`abi_test_compiled_passes`) hold what its C passes: integers of up to 64 bits,
and `_BitInt`s of 2 to 256 bits, the world's widths (#534's lowering, in the
classes of 8 to 64 bits, the 128-bit classes for 65 to 128, and past 128 bits
frame objects of their limbs, #137), `__int128` and `unsigned __int128` (#133's lowering to Tier 0's I128
and U128), enums, pointers, clang's `nullptr_t`, `_Float16` and `__bf16`
(#136's half-precision values, their 16 bits on the integer stack, in an XMM
register's low 16 bits as arguments and results), `float`, `double` and
`long double` (#136's item 8), `_Complex _Float16`, `float`, `double` and
`long double` (#133's lowering, as aggregates of their two parts; GCC's runs
pass a `_Complex _Float16` but make no member of one, as GCC classifies one off
an eightbyte's start otherwise) and, in clang's runs, the `_Complex __bf16`
the usual arithmetic conversions make (`__typeof__((_Complex int)0 +
(__bf16)0)`, which GCC passes otherwise, carried as a `_Complex _Float16` is)
and `_Complex __float128` (#137), GNU's complex integer
types (`_Complex char` to `_Complex unsigned __int128`, the same, those of
`__int128` spelled as the usual arithmetic conversions make them, #137) and,
in clang's runs, complex `_BitInt`s of 13 to 256 bits (past 128 bits, those
of an even number of 64-bit limbs), spelled so too,
`__float128` (an aggregate's value in this compiler's C, whose arithmetic and
conversions are libgcc's, #137), at 64 bytes the vectors
the producer lowers with AVX-512 (#717: GNU's of 4, 8, 16, 32 and 64 bytes of
`char`, `short`, `int`, `long`, `_Float16`, `float` and `double` elements
(one `long` is MMX's `__m64`, as clang classifies a `long long` alike), whose
classes the record runs' worlds already drew: an INTEGER eightbyte for 4
bytes, an SSE one for 8 and MEMORY for one `double`; and clang's extended ones
of 16, 32 and 64 bytes in clang's runs,
`AbiTestWorld.vectors`), and at 16 bytes the same vectors (`-march=x86-64`,
`AbiTestWorld.narrow_vectors`): those of 32 and 64 bytes are arguments in
memory and results LLVM splits over two or four of SSE's registers, which
Tier 0 returns and stores a register after another (`tier0_vector_result_parts`),
and clang's extended vectors of three doubles and three longs, whose results
LLVM returns an element a register, in xmm0, xmm1 and st0 and in rax, rdx and
rcx (`tier0_element_parts`, an `fld` and an `fstp` of 8 bytes for st0's), in clang's runs `_Atomic`s of every type C makes
atomic but a `_BitInt`, which clang refuses (#720's lowering of C11's atomics,
`abi_test_compiled_atomic`: integers, `bool` and the 128-bit ones among them,
enums, pointers, every floating type, `_Float16` and `__bf16` among them,
complex types, vectors, structs and unions), which the signatures pass as the
record runs' do: themselves, as named arguments and results, records holding
them and aligned typedefs of them, and the structs, unions, arrays and aligned
typedefs made of them, aligned as the clang worlds' are (to 64: Tier 0
realigns a frame for an object or a call's outgoing area aligned past 16, and
a value aligned past 8 is an object), with flexible array members,
bit-fields, packing and member alignments. Vectors of 1 and 2 bytes and of
`bool`, which Tier 0's VECTOR has no width for, are among their types too: the
producer passes, returns, copies and stores them by their bytes, as an
aggregate's value (#137, `check_lower_transport_type`), at the locations the
module gives them (`bool`'s eight to 64 as an integer or an SSE eightbyte; the
signatures pass none the module refuses, which records hold), and computes
with them into frame objects of their types (`c_check_program_transport.c`,
docs/c-lowering.md's "Computing with transport vectors"), which
`test-checker --program-vectors` runs against clang at every level. They leave out
what the producer refuses by name: a complex `_BitInt` past 128 bits of an odd number of limbs,
which clang lays out wrong (above); and the record
runs' directed records, whose bit-fields span more than 8 bytes, but a directed record
of their own (above). C23's enums of a fixed underlying type, structs
whose only named member is a flexible array member (a GNU extension) and
bit-fields with attributes after their widths are among their types, as
clang and GCC write them. Tier 0 holds a call's arguments on its stacks at once (15
integer and 16 floating values, 14 integer ones in a realigned frame, whose
rbp is the table's last), and takes those past them to its frame's deep slots
(#712), but not in a function with values of a memory class (long double's,
the 128-bit integers' and the vectors'), whose slots its depths index; and our
caller's `r = c_callee(...)` holds `r`'s address under
the arguments when the result is a struct, a union, a `long double` or a
128-bit integer. So a compiled world's signature with a `long double`, a
128-bit integer (a `_BitInt` of 65 to 128 bits too) or a vector, or an
`_Atomic` of one, whose loads and stores are its value's, among its
arguments or as its result
(`abi_test_tier0_memory`) passes at most 12 integer values (an aggregate is
its address, and a `long double` or a 128-bit integer takes an integer depth)
and 15 floating ones, an argument past them becoming one of the other stack's,
and the others pass their 21 named and 6 unnamed arguments as drawn. A
`_BitInt` of 65 to 127 bits is never the 12th: its value extends from its width
as it loads (the convention leaves the bits past it unspecified), through
128-bit shifts whose count takes the depth above it, one more than a
128-bit integer's value takes. An `_Atomic`, or an aligned typedef of one, is
never past the 8th: it loads atomically as it passes, an exchange of 16 bytes
in rax, rdx, rbx and rcx or a call of libatomic's for an odd size, which takes
up to four depths more. Our side is C (`abi_test_write_ours`): per signature, a callee
that stores each named parameter's bytes as it arrived (its incoming copy's,
which the C caller checks against the data), its unnamed ones read with
`va_arg`, then writes each named parameter's bytes from the signature's data,
the last first, and stores them again, which the C caller checks too (a
parameter kept in a home shorter than its object would overwrite the
parameters after it), and returns the result's from the data, and a caller that copies each
argument's bytes into a local of its type, calls the C callee with them and
stores the result's bytes. This executable (or `--buster PATH`) compiles it
with `--verify -std=gnu23 -w -c` and the run's `-march`, the vector paths'
records checked by `x86_validate`, and again with `--scalar`, whose object
must be the same bytes; the compiler's driver links the object with the C
side, which checks every argument and result both ways as in the record runs.
C names neither the al our caller sets nor the hidden pointer our callee gets
back, so those checks are the record runs' alone. The runs at 64 bytes execute
where the host has x86-64-v4's features (AVX-512F, BW, CD, DQ and VL), and
elsewhere compile and link, as the record runs at 32 and 64 bytes do.

On the cloud VM (not the 9700X: Intel, clang 23.1.5, this compiler under
Intel SDE for its AVX-512), the compiled runs pass at seeds 1 to 11, with both
paths' objects the same bytes every time: against clang, 4,400 signatures of
26,801 arguments, 60,660 checks; against GCC's worlds, compiled there by GCC 13
(`-std=gnu2x` for `-std=gnu23`), 4,400 signatures of 25,907 arguments, 58,842
checks. On the 7940HS (2026-10-26, clang 23.1.4 and GCC 16.2.1), once the
compiled worlds took `__int128` and `_Complex`, every run passes at seeds 1 to
100. The eight runs of random signatures (the six record runs and the two
compiled ones) make 320,000 signatures and 4,465,433 checks, of which the
compiled runs' are 80,000 signatures and 1,080,346 checks; the two extension
runs ("Extension", below) pass as well.

On the 7940HS again (2026-10-30, clang 23.1.4 and GCC 16.2.1), once the
compiled worlds took `_Float16`, `__bf16`, their complex types, vectors of 4
and 8 bytes and, against clang, `_Atomic`s of every type but `_BitInt`s, every
run passes at seeds 1 to 36. Against clang, the compiled runs' 28,800
signatures of 173,491 arguments make 544,954 checks; against GCC, 28,800
signatures of 170,607 arguments make 536,762; the record runs make 610,406
checks against clang and 609,530 against GCC, and the extension runs 72,288.
Over seeds 21 to 36, the kept C files' typedefs show what the compiled runs
passed as named arguments and as callees' results: against clang, 93 and 16
`_Float16`s, 90 and 17 `__bf16`s, 122 and 16 `_Complex _Float16`s, 115 and 16
`_Complex __bf16`s, 425 and 68 vectors of 4 bytes, 669 and 76 of 8, and 2,238
and 354 `_Atomic`s (999 and 153 of them of records, the others of pointers,
complex types, enums, integers, half-precision types, 128-bit integers, floats
and doubles, vectors, `__float128`, `bool` and long double); against GCC, 107
and 13 `_Float16`s, 116 and 15 `__bf16`s, 129 and 18 `_Complex _Float16`s, 302
and 45 vectors of 4 bytes and 662 and 65 of 8.

On the 9700X (2026-11-02, clang 23.1.1 and GCC 16.2.1), once the compiled
worlds at 16 bytes took every vector (`AbiTestWorld.narrow_vectors`, with
Tier 0's results split over several vector registers) and the producer took
an `_Atomic` `<1 x i128>` result in rax and rdx, which stopped the compiled
clang run at 64 bytes at seed 8, every run passes at seeds 1 to 12. The
compiled runs make, against clang at 16 bytes, 4,800 signatures of 28,253
arguments and 88,733 checks; against GCC at 16, 4,800 of 28,849 and 90,863;
against clang at 64, 4,800 of 29,242 and 91,609; and against GCC at 64, 4,800
of 28,388 and 89,309.

Again on the 9700X (2026-11-02, the same compilers), once the producer passed
vectors of 1 and 2 bytes and of `bool` by their bytes (#137), and returned
three doubles' and three longs' elements a register each at 16 bytes
(`tier0_element_parts`), and the compiled worlds drew them all (clang's of
`bool` too), every run passes at seeds 1 to 12. The compiled runs make,
against clang at 16 bytes, 4,800 signatures of 28,900 arguments and 90,779
checks; against GCC at 16, 4,800 of 28,792 and 90,415;
against clang at 64, 4,800 of 28,820 and 90,623; and against GCC at 64, 4,800
of 28,323 and 89,183. At seed 1 the compiled clang runs' callees take 23 and
17 vectors of 1 or 2 bytes and 13 and 17 of `bool` themselves (at 16 and 64
bytes), and more in records and aligned typedefs.

With the defaults (seed 1), each run of random signatures has 400 of 2,100 to
2,600 arguments, and the ten make about 55,000 checks, besides the two
extension runs' 1,004 each; on the 9700X the six record runs took 4.8 s, about
a clang run's time. The twelve runs are independent and nearly all of each one's
time is its compiler's, so they go at once, a child process each (the six
record runs one after another took 18.1 s); the test prints their lines and
adds their counts in the runs' order (clang's, then GCC's, each at 16, 32 and
64 bytes, then the compiled runs against clang and against GCC at 16 bytes,
then at 64, then the extension runs), and a run that fails keeps its files. The record runs passed
seeds 1 to 100 with clang 23.1.3 and GCC 16.2.1, before the compiled runs.

Capture descriptors stay above stderr, even when the command starts with
standard streams closed. Before the ordinary cross-check, bounded child
processes exercise all eight combinations of open/closed standard descriptors
with `/bin/false` as every compiler. Each must exit 1, preserve the standard
descriptors' state and retain all twelve runs' failure files; the regression
then removes its own files. A 10-second alarm and an 8 MiB file-size limit
bound a replay that regresses into writing back into its capture. Two more
children exhaust the descriptor limit at duplication and at the second
capture, checking cleanup and failure accounting. These checks have their
own tally and were added after the timings above.

### Extension

clang extends a `_Bool`, a character type, a `short` or an `unsigned short`
argument, an enum of one and a `_BitInt` narrower than `int` (its `Extend`) to
32 bits, by its signedness, plain `char`'s with `-funsigned-char` too; its
callee takes the 32 bits as they come (`int f(char c) { return c; }` is
`movl %edi, %eax`), so a caller must extend them as the flags say. A result is
the other way round: clang's IR has the callee extend it (`signext`,
`zeroext`), but LLVM's x86-64 code doesn't (`char g(long v) { return v; }` is
`movq %rdi, %rax`, and a load of `v` back from its slot at `-O0`), nor does
GCC's (`movl %edi, %eax`), and clang's caller extends
what it gets back (`movsbl %al, %eax`). A caller reads a narrow result's bits
alone and extends them itself, as Tier 0 does, its narrow values' upper bits
unspecified; its own `RETURN` extends, which no caller needs.

The cross-check's two extension runs (`abi_test_cross_extension`), with plain
`char` signed and unsigned (`TypeTable.char_unsigned` and the C compilers'
`-fsigned-char` or `-funsigned-char`), check these on `char`, `signed char`,
`unsigned char`, enums of a fixed underlying `char` and `signed char`, `short`,
`unsigned short` and `bool`, at 17 values with bits set past the type's: a
record callee returns the 32 bits its argument arrived in from clang's caller,
which must be the flags' extension; a record caller extends as the flags say
before calling clang's callee, which must then return the value, and the other
way (the control), which must show; a record caller returns the 32 bits of
clang's result, whose low bits must be the value's; and this compiler's C,
compiled with each signedness by both paths into the same bytes, passes,
takes, returns and gets back each type with clang's code. Each run makes
1,004 checks, and 71 of clang's 136 results come back unextended. A mutant of
the module that ignores `char_unsigned`, one of the type table that does, and
one of Tier 0 that doesn't extend a narrow argument each fail them.

## Measurements on the 9700X

Until #2924 the benchmark timed each vector path beside its scalar twin, with
`--path` to time one alone and `--after-scalar MS` to run the twin before each
vector sample; the tables and profiles below are from then. #2924's gate
measured the twins once more before they went (buster-performance's
[`c-calling-convention-gate`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/scalar-paths-removal-2924-2026-11-17/c-calling-convention-gate)):
the vector paths took 0.54 to 0.68 of the twins' time per type and 0.32 to
0.36 per argument, and on real compiles, with the checker's three calls sent
to one or the other in one executable, the same objects for sqlite3.c, Lua and
musl (1,371 of them) in 0.9991, 0.9938 and 0.9978 of the user cycles. Since
then `benchmark-calling-convention` times the vector paths alone, with the
checks its guide gives.

`benchmark-calling-convention` ([its guide](commands/calling-convention.md)
has its options) on the Ryzen 7 9700X, pinned to CPU 2, with clang 23.1.1's `-O3 -march=native` build of this
module as it is now, each process run under the host's lock on its own. A
process gives the medians of 21 passes that take turns going first, per type
for the classification and per argument for the assignment. The table has the
medians of three processes in the default state, with their range, and the
times of two processes that time each path alone, back to back (`--path`),
and two that run the twin for 100 ms before each sample of the vector path
(`--after-scalar 100`):

| Case | Path | ns | cycles | instructions | IPC | alone | after 100 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| classify-all, 16 B | vector | 39.38 [39.04–39.56] | 218.4 | 607 | 2.78 | 39.12 | 39.44 |
|  | scalar | 67.72 [67.31–67.81] | 375.6 | 1,379 | 3.67 | 67.33 | 67.48 |
| classify-all, 32 B | vector | 43.68 [43.24–43.78] | 242.1 | 648 | 2.68 | 43.36 | 43.65 |
|  | scalar | 68.57 [67.98–68.96] | 380.0 | 1,384 | 3.64 | 68.07 | 68.28 |
| classify-all, 64 B | vector | 46.86 [46.39–47.02] | 259.9 | 710 | 2.73 | 46.55 | 46.82 |
|  | scalar | 68.92 [68.53–69.18] | 381.9 | 1,387 | 3.63 | 68.47 | 68.72 |
| batches of 1 | vector | 31.40 [31.31–31.53] | 173.7 | 724 | 4.17 | 30.89 | 31.65 |
|  | scalar | 53.54 [53.36–53.87] | 296.6 | 1,309 | 4.41 | 53.34 | 53.20 |
| batches of 4 | vector | 30.55 [30.17–30.56] | 169.2 | 612 | 3.61 | 29.41 | 30.58 |
|  | scalar | 55.17 [54.55–55.28] | 305.9 | 1,287 | 4.21 | 54.48 | 54.28 |
| batches of 16 | vector | 28.38 [28.32–28.52] | 157.3 | 548 | 3.48 | 27.66 | 28.50 |
|  | scalar | 53.92 [53.18–53.98] | 298.9 | 1,279 | 4.28 | 53.01 | 53.50 |
| assign | vector | 3.28 [3.27–3.28] | 18.2 | 46 | 2.54 | 3.15 | 3.29 |
|  | scalar | 7.47 [7.46–7.50] | 41.4 | 149 | 3.59 | 7.46 | 7.49 |
| assign-simple | vector | 2.84 [2.83–2.84] | 15.7 | 39 | 2.48 | 2.81 | 2.84 |
|  | scalar | 6.94 [6.90–6.94] | 38.4 | 152 | 3.96 | 6.94 | 6.92 |

The twin's time over the vector path's, default state: 1.72, 1.57 and 1.47 for
`classify-all` at 16, 32 and 64 bytes; 1.71, 1.81 and 1.90 for batches of 1, 4
and 16 types (1.00, 2.76 and 8.17 types per call); 2.28 for `assign` and 2.44
for `assign-simple`.

Against main with #267's `_Atomic` rules, before the members' parts and the
assignment's marks, three processes of each by turns, the vector paths in ns
per type or argument, with their instructions and mispredictions:

| Case | before | after | | instructions | mispredictions |
| --- | ---: | ---: | ---: | ---: | ---: |
| classify-all, 16 B | 59.58 | 39.38 | 1.51× | 932 → 607 | 4.72 → 2.86 |
| classify-all, 32 B | 65.01 | 43.68 | 1.49× | 969 → 648 | 5.23 → 3.34 |
| classify-all, 64 B | 69.66 | 46.86 | 1.49× | 1,027 → 710 | 5.47 → 3.45 |
| batches of 1 | 54.45 | 31.40 | 1.73× | 1,084 → 724 | 3.27 → 1.48 |
| batches of 4 | 53.05 | 30.55 | 1.74× | 960 → 612 | 4.17 → 1.90 |
| batches of 16 | 49.36 | 28.38 | 1.74× | 884 → 548 | 4.15 → 2.08 |
| assign | 4.99 | 3.28 | 1.52× | 56 → 46 | 0.37 → 0.03 |
| assign-simple | 4.26 | 2.84 | 1.50× | 48 → 39 | 0.31 → 0.01 |

No row's ranges overlap. Where the code lands moves these rows by a few
percent, so the same three processes of each ran again with every function
aligned to 64 bytes in both builds (`-falign-functions=64`): 1.55 and 1.56 for
`classify-all`, 1.69 to 1.73 for the batches, 1.48 for `assign` and 1.45 for
`assign-simple`. The twin is 16% faster for `classify-all` and 20 to 21% for
the batches (19% and 22 to 23% aligned), as it no longer works out the storage
of records larger than 16 bytes, and as fast as before for the assignment.

- **The classification's table:** 32,756 types to classify, 26,779 of them
  records (4,383 unions) with 107,818 members, in 13 levels of nesting; 18,045
  of the records are MEMORY at 16 bytes. Up to about 4,096 types the branch
  predictor learns the table from one run to the next, and both paths look
  1.4 to 2.3 times as fast as they are; from 16,384 types on the costs stay
  within about 10%, hence the default of 32,768.
- **Where the classification's time goes:** in a profile of the vector
  classification (`perf record` of `--only classification --path vector`),
  the finishing step both paths share, `abi_finish_passing`, takes 43% of the
  cycles, 94% of them at the instruction where `abi_result`'s branches on the
  classes join; the levels' scans 18%; the pre-pass's entries and parts 17%;
  the merges and the post-merge 5%; and the rest of `abi_classify_vector`,
  its sort and dispatch, 5%.
- **What lost, measured and dropped:**
  - The members' parts reduced in the fold, from a second 64-byte block per
    step, ORed (with a masked `vpmaxuq` for a union's storage words) beside
    the merges, rather than as the pre-pass writes the entries: 1.7% to 7.4%
    slower, three processes of each by turns before #267's rules
    (`classify-all` 38.97 against 38.25 ns at 16 bytes, batches of 16 29.72
    against 27.66), with 559 instructions and 3.03 mispredictions per type
    against 551 and 2.91.
  - Every record's exact storage, those larger than 64 bytes waiting in the
    levels for their members: 110 more instructions and 2 more mispredictions
    per type on the laptop's counts, the levels taking 13 rounds where they
    take 7. `abi_wide_alignment` works out only what an array of no elements
    needs.
  - At the work both paths share, on the laptop's counts: a table of the
    folded aggregates' pass bits and results by their classes (554 → 547
    instructions per type, as many mispredictions); each pending record's
    scan of its members resumed where it stopped (no change); levels from
    lists of dependents, Kahn's way (835 instructions and 8.7 mispredictions
    per type, from a loop of random length per type); and `abi_result`'s
    `AbiReturn` kept out of memory, two ways (no change: the cost is the
    mispredicted branches, not a store waiting to forward).
  - Merging #267's rules first made `abi_dependencies_classified` too large
    for clang to inline into the levels' loop, and its walk's readiness came
    back through a local's address, which gave it a stack protector's
    canary: 656 instructions per type in `classify-all` at 16 bytes and 41.03
    ns. With the rare waits out of line (`abi_wide_classified`,
    `abi_members_classified`) and the readiness a flag in the walk's result,
    it inlines again: 607 and 39.38.
- **The assignment:** the vector path leaves 567 of the 32,768 calls (1.7%,
  with 5.2% of the arguments) to the twin: 219 for a register its sums count
  as used though it is free, 364 for padding on the stack and 18 for an
  `EMPTY` or `GROWN` argument there; `assign-simple` leaves none. In a
  profile of the vector assignment, its loop over the arguments takes 58% of
  the cycles (the segmented prefix sums 20 of them), the setup's pass over the
  calls 15%, the last pass over the calls 8% and the twin, for the deferred
  calls, 6%; before the marks, the setup's loops over each call's arguments
  took about 30% of the vector path's time, mostly at their mispredicted
  exits.
- **The per-call kernel on a lone call (#3375):** #2958's kernel, eight calls
  at a time, ran one lane of eight for a call assigned alone. A call's
  arguments 16 at a time (see "The per-call kernel"), against main's
  per-call scalar code before #3364 and #3364's kernel, six runs of each by
  turns, ns per argument (buster-performance's
  [`calling-convention-lone-call-3375-2026-11-23`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/calling-convention-lone-call-3375-2026-11-23)):

  | Row | scalar | eight calls | 16 arguments | instructions |
  | --- | ---: | ---: | ---: | ---: |
  | `deferred-alone` | 11.77 | 54.41 | 10.89 | 233 → 585 → 134 |
  | `assign-alone` | 14.67 | 16.01 | 13.80 | 187 → 154 → 130 |
  | `assign` | 3.37 | 3.42 | 3.22 | 48 → 48 → 47 |

  `deferred-alone` assigns the 567 calls the prefix sums leave (14.1
  arguments each) one at a time; its mispredictions per argument fell from
  0.134 and 0.076 to 0.001. Real compiles barely reach the kernel (7 calls
  of this compiler's `main.c`, none of sqlite3.c's), and their objects are
  the same bytes.
- **The power cap (#199):** the throttle takes 0.056 to 0.062 of the vector
  classification's dispatch slots per cycle in `classify-all`, 0.010 to 0.024
  in the batches and 0.009 to 0.010 in the assignment, in every state. These
  are short AVX-512 phases, too light to need a state of their own: after 100
  ms of the twin each vector row is within 1% of its default state, as are the
  base's; alone, the vector paths are up to 4% faster (the batches of 4 and
  `assign`), and the twin as fast. The clock is 5.55 GHz throughout.

## Other calling conventions

The type table keeps a function type's calling convention from its attribute
(`ms_abi`, `vectorcall`, `regcall`, `preserve_most`, `preserve_all`,
`preserve_none`, `intel_ocl_bicc`, `swiftcall`, `swiftasynccall`, or
`sysv_abi`, which is System V's: `TypeFunctionABI`), and the module classifies
and assigns System V's alone. clang 23 on x86-64 Linux compiles each of them.
`ms_abi`, `vectorcall`, `regcall` and `preserve_none` pass arguments in
registers of their own. `swiftcall` lowers aggregates its own way (a struct of
up to four registers in them, its result too), passes `swift_context` in r13
and `swift_error_result` in r12, which the callee writes the error into and
the caller stores back; `swiftasynccall` (LLVM's `swifttailcc`) passes
`swift_async_context` in r14, keeps neither r13 nor r14 and pops its own
frame (`retq $8`). `preserve_most`, `preserve_all` and `intel_ocl_bicc` pass
System V's arguments in System V's registers, and their callee keeps more
registers than System V's callee does.

The function type's convention is no longer three flag bits, all of whose
values the first eight took (#1447): a function whose convention isn't System
V's, or whose parameters have infos, has `BUSTER_TYPE_FLAG_FUNCTION_INFO`
and an info word after its parameters, the convention in its low byte, then a
word of four 8-bit parameter infos per four parameters where any isn't
ordinary: a Swift ABI (`TypeParameterABI`, clang's `ParameterABI`) in the low
bits, and `noescape` and `pass_object_size` (#1844), clang's
`ExtParameterInfo`. A System V function without them, almost every function,
is hashed, stored and compared as before.

A definition with `swift_async_context` has an extended frame record when it
uses rbp. Bit 60 of the saved frame link marks the record, and the incoming
r14 value is immediately below it. The next slot holds the canonical saved
rbp for DWARF unwinding and native return. The return address remains at
`rbp+8`. Both compiler tiers describe the pushes and epilogue in their frame
rows and validate the shape before emitting unwind information.

The producer compiles synchronous Swift prototypes with integer values up to
64 bits, pointers, `float`, `double` and `void` results
(`check_lower_swift_signature`). These values use the ordinary System V
locations on x86-64, including a `swift_indirect_result` pointer. Definitions,
direct calls and calls through pointers share that location plan. The producer
places `swift_context` in r13 and `swift_async_context` in r14 independently
of the ordinary argument sequence. A later parameter with the same context
attribute takes an ordinary location. The same `swift_async_context`
placement applies to ordinary System V calls. Caller frames preserve the
context registers across the argument setup. Both native tiers pass the pointer
stored through a `swift_error_result` parameter in r12. The callee exposes
the incoming value through its own local slot, and its epilogue loads the
updated value into r12. The caller copies that value back through the
original pointer before restoring live registers. Strict Tier 1 represents the
error pointer explicitly in IR and checks the register transfers in its emitted
code certificate. An explicitly over-aligned
error parameter still needs its own parameter object layout.

For both Swift conventions, a flat struct up to 16 bytes can pass directly
when each occupied eightbyte supplies a single component at its start.
Integer fields within an eightbyte coalesce. A single aligned float or double
uses an SSE register. Fixed-size arrays of those scalar fields follow the
same rule. The components take general registers, SSE registers, or individual
eight-byte stack slots in declaration order. A two-component argument may
straddle the register and stack boundary. A pair of adjacent four-byte
scalar fields with at least one float, including a two-float array, also
passes in two independent locations. Its fields are four bytes apart in
memory and eight bytes apart when both spill to the stack.

Records of aligned integer and floating fields, fixed arrays and nested
records can use up to four independent components. Each floating component
takes the next SSE register and each integer component takes the next general
register. Either class can spill while the other still has registers free.
The result uses xmm0 through xmm3 for floating components, and rax, rdx, rcx
and r8 for integer components. Overlapping union fields with different
representations use integer storage. Complex float and double fields contribute
their real and imaginary parts, and four- or eight-byte GNU vectors with multiple
elements contribute their scalar lanes. The layout records field offsets independently of trailing padding.
The first sixteen bytes and a second sixteen-byte region beginning at a
power-of-two offset can each contain integer or floating components. This covers
both the first 32 bytes of an ordinary record and gaps from explicit member alignment. Integer bit-field storage coalesces with nearby integer fields.

A naturally aligned wrapper around one 128-bit GNU vector, `__float128`,
`__int128`, or `long double` uses that value's existing ABI on x86-64.
The integer needs two general registers or a single aligned stack slot.
The vector and quad-precision float use one SSE register or the stack.
Records containing these 128-bit components and scalars occupying separate
eightbytes can return up to four components directly. When the fourth SSE
component is a half, pinned Clang returns the record through a pointer in rax
while its arguments retain their register and stack assignments. A spilled 128-bit component
starts at a sixteen-byte boundary, including after an eight-byte scalar spill.
Swift splits 32-byte and wider vectors of ordinary integer or floating lanes
into 16-byte SSE components, independently of the caller's AVX setting.
A 32-byte vector of 128-bit integers instead contributes two integer pairs.
A record requiring more than four components uses private argument and result
storage. When LLVM demotes an otherwise direct result, the hidden pointer
can address a smaller coercion object. For example, a double, a 32-byte
vector and a half occupy C offsets 0, 32 and 64. The hidden return stores
the double at 0, the two vector parts at 16 and 32, and the half at 48.
Buster packs the fields on return and restores their C offsets at the call.
[Vector chunk fixture](../tests/calling-convention/swift-vector-chunks.c)

An aligned 128-bit integer inside a record consumes two consecutive general
registers together. With a single register left it spills to a sixteen-byte
stack boundary, leaving the register available for a later scalar. Its result
occupies two successive general result registers.

Each extended-precision field occupies a sixteen-byte-aligned stack slot
independently of the integer and SSE argument registers. Up to two such
fields return in st0 and st1, alongside any general and SSE result registers.
The first field occupies st0. A third extended-precision result component
uses a hidden pointer in rax, while the arguments still use the same stack
slots. The native interpreter bridge copies each x87 result's ten value bytes
to its field offset and pops both registers when the result contains two.
A naturally aligned wrapper around a single binary16 or bfloat16 value uses
one SSE register or an eight-byte stack slot. Adjacent half fields in a
record up to sixteen bytes keep independent SSE registers or stack slots.
Such a record can include aligned floats, doubles and an isolated integer per
eightbyte. Argument and result copies access each half at its
two-byte offset. In a larger or sparsely aligned record, a half can occupy its
own four-byte lane alongside the other scalar components. A fourth half in the SSE result sequence uses the hidden
result pointer described above.

When narrow fields and sixteen-byte fields cross the lane windows, their
natural alignments can give each component's exact offset instead. This
covers adjacent halves next to two extended-precision fields, byte integers
separated by half fields, and a pair of floats between extended values.
The callee stores each narrow field at its own width, including after a spill.
A rounded integer component can also cover a neighboring half field. The
integer and SSE registers both carry the overlapping bytes in source field
order. The same offsets and widths apply to the interpreter's native bridge.

For unions, bit-fields and packed or sparse records, overlapping value bytes
determine which typed components survive. A union of a long double and a
double passes the ten extended-precision value bytes in an eight-byte and a
two-byte integer. A conflicting member can split a vector, leaving unaffected
floating lanes in SSE registers. Empty records consume no argument or result
registers. When the register representation has different offsets or extends
past the C object, the caller and callee copy the value bytes into their
respective layouts. This preserves holes and avoids reading past a packed
object to fill its final register.
[Storage fixture](../tests/calling-convention/swift-storage.c)

On x86-64, GNU and extended vectors of `long double` store each lane’s ten
value bytes consecutively. A scalar array of `long double` has a sixteen-byte
stride. For a Swift record containing two vector lanes, the first lane passes
as an x87 value on the stack. The remaining bytes pass in integer components
starting at offsets eight and sixteen. The result uses st0, rax and edx.
Buster uses the same ten-byte lane offsets in C initializers, subscripts,
conversions and shuffles. Assignment to a three-lane vector writes its thirty
value bytes. This preserves the following element in a Clang array.
[Extended vector fixture](../tests/calling-convention/swift-x87-vectors.c)

Arrays of three-lane extended vectors of `long double` use a 32-byte stride.
Six-lane vectors use a 64-byte stride. Their C `sizeof` values are 64 and
128 bytes, respectively. Fixed and variable-length array rows use the compact
stride, including arrays inside a Swift record. Subsequent record fields keep
their C offsets. Buster uses the physical stride for address constants, indexed
`offsetof` and pointer differences. For a three-lane vector, pinned Clang
23.1.4 emits a 64-byte addend for a constant pointer to the second element.
Its dynamic pointer addresses that element at 32 bytes and subtracting the two
successive typed pointers can yield zero at both `-O0` and `-O2`.
[Array stride fixture](../tests/calling-convention/swift-x87-arrays.c)

Dense packed records up to sixteen bytes with integer or unaligned floating-point fields
use integer argument and result registers. Each integer eightbyte can spill independently.
In mixed records, a float or double at a naturally aligned offset keeps its SSE
component even when the record has byte alignment. An unaligned floating-point
field shares integer storage with adjacent integer fields.

Pinned Clang 23.1.4 misadjusts the caller’s stack for an x86-64
`swiftasynccall` taking two records of two 128-bit integers followed by a
`long`. Its callee pops the stack argument area with `ret $24`, while its
caller at `-O0` subtracts 40 bytes after the call. The Clang-only executable
faults at both `-O0` and `-O2`. Buster uses the 24-byte argument area
consistently and returns all four high and low words correctly.
[Async integer-pair fixture](../tests/calling-convention/swift-async-integer-pair.c)

The x86-64 Linux `swiftcall` regression passes two three-byte records, each
containing the signed bytes `{3, 4, 5}`, with one general argument register
left. Adding the corresponding fields and the offsets 1, 2 and 3 returns
`{7, 10, 13}` in every pairing of Buster’s scalar and vector paths in both
native tiers. Clang 23.1.4 compiles both translation units without diagnostics.
When it compiles and links its own caller and callee, the same source returns
`{4, 10, 13}` at `-O0` and `{0, 0, 0}` at `-O2`.
The Clang-only control also loses fields for packed five-, nine- and thirteen-byte
arguments in the second fixture. With two 21-byte packed arguments, its callee
stores the second argument's final eight bytes across the first one's initial
byte. A Buster caller and Clang callee produced 11 where the two input bytes
7 and 11 should sum to 18. Buster tests these field values across both native tiers.
[Three-byte fixture](../tests/calling-convention/swift-three-byte.c) and
[packed fixture](../tests/calling-convention/swift-packed-odd.c)

A struct or union passes indirectly when its occupied scalar storage proves
that more than four components are needed. Unaligned fields and whole bytes
of bit-field storage contribute to the integer byte count. The lower bound accounts for
nested records, repeated array elements, and overlapping union members.
Five half-precision fields need an indirect result even when the record is only
ten bytes. A naturally aligned 128-bit vector, extended-precision or quad-precision
value contributes one component to this count, and a 128-bit integer contributes two.
The caller copies each by-value argument to a separate object. A pointer to that copy occupies an ordinary argument location.
For an indirect result, the caller supplies the destination in rax, leaving
rdi available for the first ordinary argument. Both native tiers and the
interpreter's native bridge use this register assignment. A `musttail` call
requiring a private argument copy is diagnosed because the copy belongs to
the departing frame. A tail call with an indirect result forwards the original
destination in rax after staging its ordinary arguments and checking its stack guard.

The interpreter's native bridge transports all sixteen bytes of an argument or
result in a single xmm register, including the upper lanes of a Swift vector wrapper.
It places Swift context arguments in their
recorded registers and restores the host registers and stack after scalar
Swift asynchronous calls.

Scalar `swiftasynccall` definitions and ordinary calls share the scalar
argument locations and fixed-context placements. The callee pops the stack
argument area padded so its size plus the return address is a multiple of 16.
The caller keeps a frame pointer across the stack adjustment and preserves
r13 and r14, which an asynchronous callee may overwrite. An asynchronous
`musttail` jump forwards new r13 and r14 context values through teardown.
When its two padded stack areas differ, it relocates the return address and
arguments so the target returns to the original caller's stack position.
During growth, xmm8 through xmm15 can carry up to 128 bytes across teardown.
The emitted unwind rows describe the return address and CFA throughout both
growth and shrinkage. A synchronous Swift tail call can forward an unchanged
context. A changed preserved context and a Swift error-result cleanup both
receive diagnostics. `check_lower_convention`
refuses other Swift aggregate layouts, `ms_abi`, `vectorcall`, `regcall` and `preserve_none`.

`intel_ocl_bicc` uses clang's System V type classifier on x86-64 Linux.
LLVM's `CC_Intel_OCL_BI` gives i32 and i64 the first free register of rdi,
rsi, rdx and rcx. It assigns i32 to packed 4-byte stack slots when those
registers are occupied. Its floating-point arguments and vectors first take
xmm0 to xmm3 (ymm or zmm by width). Other assignments delegate to
`CC_X86_64_C`. Buster uses that placement in callers and definitions on
baseline x86-64 and AVX-512, with four-byte slots also for aggregate parts
coerced to i32. A by-value object that LLVM tries to assign to an early
general register would arrive without its stack copy. Packed integers in a
variadic signature disagree with the locations used by `va_start` and
`va_arg`. Buster diagnoses those layouts before emission. Its callee keeps xmm8 to xmm15
(`CSR_64_Intel_OCL_BI`), whole YMMs with AVX (`_AVX`), and with AVX-512F
(`_AVX512`) rbx, rsi, r14 and r15 of the general registers, zmm16 to zmm31 and
k4 to k7: rbp, r12 and r13 are the caller's to keep then. A definition compiles
with Tier 0's preserving frame (the general registers System V's frame keeps,
rsi with AVX-512, and the vector registers by their bits; the block keeps k0 to
k7, a superset). A caller on an AVX-512 target saves the three registers in its
frame, with distinct spills for calls that may be resumed after later calls.
In a frame that uses rbp, the caller holds the frame pointer in r14 across the
call, or rbx when a Swift context may need r14, and emits unwind rows for the
temporary CFA change. An OpenCL scalar signature puts `swift_async_context`
in the next available one of rdi, rsi, rdx and rcx, then r14. The ordinary
OpenCL placement applies to the remaining arguments, including packed integer
slots. Aggregate signatures with OpenCL context parameters are refused. Tier 0
emits these calls. Ordinary Tier 1 delegates them to Tier 0.

The `interpret-c` foreign-call bridge still assigns ordinary scalar arguments
using System V's layout, including on baseline x86-64. It refuses foreign
AVX-512 OpenCL calls because its frame relies on registers those callees can
clobber.

A call of a `preserve_most` or `preserve_all` function, or of a
`no_caller_saved_registers` one, compiles as a System V call, since its callee
keeps everything a System V caller expects. A definition of one compiles with
Tier 0's preserving frame (#147, #1447,
[the Tier 0 guide](tier0.md#preserving-frames-147)). The producer passes the
registers LLVM's frames of the three keep (`check_lower_preserve`):

- `preserve_most`: rax, rcx, rdx, rsi, rdi and r8 to r10, past System V's
  callee-saved ones (LLVM's `CSR_64_RT_MostRegs`). r11 is the callee's to use.
- `preserve_all`: those and xmm0 to xmm15, whole YMMs where the function's
  instruction set has AVX (`CSR_64_RT_AllRegs` and its `_AVX`). AVX-512 keeps
  the YMMs alone, not the ZMMs' upper halves, zmm16 to zmm31 or the masks.
- `no_caller_saved_registers`: every register (`CSR_64_AllRegs` and its `_AVX`
  and `_AVX512`). That is preserve_most's and r11, xmm0 to xmm15 or whole YMMs
  with AVX, and with AVX-512F whole ZMMs, zmm0 to zmm31, and k0 to k7: a
  `kmovq`'s 8 bytes with BW, a `kmovw`'s 16 bits without. LLVM's `_NoSSE` set,
  for `-mgeneral-regs-only`, never applies: the checker takes no target
  without SSE.

`no_caller_saved_registers` is clang's function type bit beside the calling
convention. Here it is `TYPE_FUNCTION_ABI_NO_CALLER_SAVED`, a convention of its
own: a System V function whose callee keeps every register. With `sysv_abi` or
`cdecl` it is that type. Beside another convention (#1447) it is that
convention's ABI value with `TYPE_FUNCTION_ABI_KEEPS_REGISTERS`, a bit of the
function type's info word past every convention: `type_function_convention`
gives the convention and `type_function_keeps_registers` the bit. A definition
takes the convention's arguments and keeps every register, as LLVM's
`getCalleeSavedRegs` takes `x86_intrcc`'s set for the attribute whatever the
convention: `preserve_most`'s, `preserve_all`'s and `intel_ocl_bicc`'s compile
with that preserving frame (and an `intel_ocl_bicc` callee's call on an
AVX-512 target, which then keeps rbp, r12 and r13 too), and the others stay
refused by their convention's name.

A call in a `no_caller_saved_registers` function, or in an x86 `interrupt`
service routine, of a callee without the attribute on its declaration is
clang's `-Wexcessive-regsave` warning (#147, `docs/c-checker.md`): the
callee may clobber the vector registers the caller keeps. An interrupt
service routine's definition keeps that same set of every register in Tier
0's handler frame (`check_program_interrupt`, `Tier0Function.interrupt`,
`docs/tier0.md`), which returns with `iretq`; a variadic one's list starts
at the interrupted code's argument registers, as LLVM's `x86_intrcc` has it
(#1447).

Tier 0 leaves out the result's registers, which the caller reads (LLVM's
return lowering takes them out of the set). A definition whose frame Tier 0's
preserving frame doesn't take is refused by name: one that makes a musttail
call, calls `__builtin_eh_return` or calls `__builtin_setjmp`. Tier 1 leaves
such a function to Tier 0.

`test-checker-driver` checks each refusal against clang, which compiles every
one of them. It also runs both paths' calls of clang's `preserve_most` and
`preserve_all` callees against clang's build, with values live across the
calls. And `check_test_driver_preserving_frames` runs both paths' definitions
from a harness clang builds, which sets every general register and vector
register, calls the function and reads them all back. It also recovers the
caller's general registers through the frame's unwind rules. It runs on
x86-64, with probes, frame pointers and `-g`, on x86-64-v3 where the host has
AVX2, and on x86-64-v4 where it has AVX-512's F, BW, DQ and VL. There the
harness also sets and checks zmm0 to zmm31 and k0 to k7 around the
`no_caller_saved_registers` definitions, and r11, which holds the called
function.

clang 23's own -O0 frames differ from these contracts in two places this
work found, so the harness checks the contract rather than clang's code. In
clang's build of the test's AVX `preserve_all` function that calls
`snprintf`, ymm14 and ymm15 come back changed. And clang's -O0 code for a
`no_caller_saved_registers` function restores rax or xmm0 over its result.

## Next steps

- **The finishing step's branches.** `abi_finish_passing`, which both paths
  share, is now the largest part of the vector classification's time: 43% of
  its cycles in a profile of the benchmark, 94% of them at the instruction
  where `abi_result`'s branches on the classes join (keeping the result out
  of memory changed nothing on the laptop, so it isn't a store waiting to be
  forwarded). #1832 tried `abi_result`'s registers from a table of 64
  templates indexed by the classes (branch `claude/psabi-result-table-1832`,
  `4da833f`): on the 9700X it was within noise on classify-all and 0.5%
  slower on batches of 16, and the mispredicts didn't move, so those branches
  aren't where they come from, and it wasn't kept. The fold's vectors four
  types at a time, `abi_result` and the pass bits together, are what's left.
- **The levels.** The historical scans took 18% of this profile's vector
  classification cycles. #613 bounds the scan prefix and uses a topological
  schedule for deep graphs, retaining the shallow path and wide-record shortcut.
  The all-member wait-list experiment was rejected after a measured regression.
- **What computes with the vectors passed by their bytes.** The producer
  passes, returns, copies and stores vectors of 1 and 2 bytes, of `bool` and of
  more than 64 bytes (#137), and computes with them as clang -O0 does (#1445),
  their builtins and logical and conditional operators among them (#1454).
  What it still refuses by name are the operations pinned clang rejects,
  crashes on or miscomputes: compound assignments of `bool` elements and some
  of the `bool` vectors' `__builtin_elementwise_clzg` and `ctzg` cases. The
  compiled runs, whose C only moves values, don't need them.
- **Plain `char`:** `abi_extension` takes it as signed, as x86-64 has it, or
  as unsigned where the type table says so (`TypeTable.char_unsigned`, from
  `-funsigned-char`). The cross-check's worlds keep signed char; its extension
  runs check plain char with each signedness (see "Extension").

## Boundary audit #298

Audit pin: `42630114aeb0553c3e2fabfd7fe9bc84b0ce6126`;
[scope and evidence](simd-boundary-audit.md).
[Classification, assignment and ownership](https://github.com/buster14a/buster/blob/42630114aeb0553c3e2fabfd7fe9bc84b0ce6126/src/buster/compiler/calling_convention.c#L4)
are implemented; source-to-function construction is still an integration.

| Producer → consumer | Data and batch conditions |
| --- | --- |
| Completed TypeTable rows → `abi_classify` / `abi_classify_all` | Type-indexed 16-byte class rows plus pass/storage/layout/result metadata. Member/element dependencies must be classified first; level discovery is part of the cost. |
| Classified member rows → aggregate fold → `abi_finish` | Reuses shifted rows instead of recursive reclassification. LLVM-shape/storage exceptional rules still inspect member/type data; psABI classes alone are insufficient. |
| Signature ranges/types → `abi_assign` → argument locations and `AbiCall` | Contiguous arguments and per-call boundaries, named/variadic counts and result metadata. Register demand is a segmented scan; a call the sums can't place goes whole to the per-call kernel, `abi_assign_lanes`, its arguments 16 at a time. |
| ABI metadata → Tier 0 generated-function inputs / frame planner / `abi_va_arg` | Consumers use locations, hidden result, outgoing bytes/alignment, variadic state and copy/storage rules; they must not reclassify from size alone. Cross-link tests are real machine-code consumers. |

The ABI table is caller-owned arena storage tied to the same live TypeTable;
IDs from another table are invalid. `abi_initialize` sizes columns from type
capacity, seeds builtins and accepts vector widths 16, 32 or 64 bytes;
failure restores its arena. Rows and metadata include u8 class/alignment/storage,
u32 pass/stack bytes, u64 layout and `AbiReturn` records. One writer classifies;
readers cannot race classification or tag completion. `abi_assign` is a trusted
consumer: all referenced types must already be classified, pass must not have
`BUSTER_ABI_PASS_UNSUPPORTED` set, and stack bytes must not be `UINT32_MAX`. Its producer
must reject unsupported types before assignment.

### Immutable builtin facts (#442)

`calling_convention_builtins.c` is an original projection of this project's
builtin type and ABI rules, not a cache of another unit's TypeIds. Its 64 reserved
indices contain 42 present builtin types and zeroed holes. Initialization copies
all seven columns (classes, pass bits, stack bytes, canonical alignment, storage,
layout and results) and the class-merge table. Plain char's signedness is the one
builtin configuration choice: unsigned-char mode patches its pass extension and
result flags. The builtins contain no vector kinds, so these facts are the same
at vector widths 16, 32 and 64; the chosen width still governs derived types.

Copies are bounded by the logical type count, including a zero or partial builtin
prefix. Existing capacity and width validation runs before any copy. Pass, storage
and layout remain zero through the requested capacity, while other unclassified
tails remain untouched. No derived row is shared: incomplete tags, dependency
levels, completion and the larger/rare summaries retain their caller-owned rules.
There is no mutable global initialization, lock or TypeTable lifetime assumption.

The facts were first projected from `e7f89091648f68940b595aadd648841c1ffc3ec5`'s
`c_types.c` and `calling_convention.c`. `tools/generate_builtin_abi.c` recomputes
the facts from those modules' current scalar rules before writing them. It includes
the existing projection while compiling, so build the generator first, write to a
temporary file, check its status, and then compare or replace the source. Never
redirect its compiler command onto the included source. From the repository root:

```sh
clang -O3 -march=native -Isrc -fwrapv -funsigned-char -fno-strict-aliasing \
  -Wno-unused-function -pthread tools/generate_builtin_abi.c -o build/generate-builtin-abi
./build/generate-builtin-abi > build/calling-convention-builtins.c
cmp src/buster/compiler/calling_convention_builtins.c build/calling-convention-builtins.c
```

Run each command only after the preceding command succeeds. A nonzero generator
status leaves the tracked projection untouched. When rules deliberately change,
review the generated difference, replace the tracked file with the completed
temporary output, and run `test-calling-convention`. Its builtin test clears all
seven columns and recomputes every present row by the scalar classifier and
finisher. It checks both char modes, all supported widths, reserved holes,
zero/small prefixes, capacities below and around 64, rejected widths/capacities,
poisoned padding/tails and the first derived type's unchanged scheduling.

The [frozen #442 record](https://github.com/buster14a/buster-performance/tree/d8adf0e6e8cd7eb0c33f49c3df03fced471cb0e7/docs/measurements/builtin-abi-init-442-2026-10-28)
compares `73b6ba60` with `e7f89091` on the locked 9700X: repeated 64-row
initialization takes 486.55–503.23 ns before and 18.18–19.42 ns after, excluding
allocation, type construction and the rest of compilation. The local ELF has
five 2,752-byte copies, 13,760 bytes of read-only data in total. This trades
repeated computation for static data and a maintained projection/oracle pair.
The whole-process controls establish neither a general CLI speedup nor neutral
equivalence; their mismatched local screens and first-image faults are retained.
These frozen results do not qualify later main compositions or a demand-driven
classifier.

Natural typed-column strides and explicit counts/capacities apply;
assignment's masked tails do not require caller padding. Its padded internal
scratch is private; scratch allocation failure uses the exact scalar path.
Empty signatures and partial batches are tested. A call is not
splittable into independent batches because earlier arguments consume registers;
only full independent call ranges may be repartitioned.

A future frontend can collect signatures across a unit, avoiding a one-call API
that underfills vector work. It must expose real completion/ready frontiers,
not sort types through dependencies or give later tag completion to earlier
source contexts. Classification bounds readiness scans and constructs private
topological frontiers for deep graphs; a producer completion list could remove
that construction. `abi_finish`'s
storage/LLVM-shape work is retained for correctness and must be charged, even
when the two-byte class result looks cheap.

Disposition: retain the shared ABI result rather than force each emitter to
reconstruct it. `test-calling-convention --cross-check` validates generated
callers/callees against Clang/GCC, including variadics, guards and exceptional
counts; `test-types` covers its producer. Existing bulk and incremental type
benchmarks and call batches are synthetic. [#133](https://github.com/buster14a/buster/issues/133)/[#137](https://github.com/buster14a/buster/issues/137)/[#136](https://github.com/buster14a/buster/issues/136)/[#177](https://github.com/buster14a/buster/issues/177) retain real
source-signature production, whole type + ABI + emission costs, small/large
occupancy, scratch/allocations and generated-program qualification.
