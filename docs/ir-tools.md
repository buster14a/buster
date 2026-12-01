# Text IR and execution oracles

`ir_parse.c` reads the stable `ir_print` format of [the shared IR](ir.md).
`interpreter.c` executes the existing `Tier0Function` typed stack stream;
`ir_interpreter.c` executes shared IR. These are the consumers for
[#175](https://github.com/buster14a/buster/issues/175) and
[#176](https://github.com/buster14a/buster/issues/176).

The implementation, fixtures and tests are original project material under
Apache-2.0 WITH LLVM-exception. The host C library is called at run time; no
external implementation or test corpus is incorporated.

## Commands

```sh
./build/compiler test-ir-parse
./build/compiler test-interpreter
./build/compiler test-interpreter-native
./build/compiler test-interpreter-link
./build/compiler test-ir-interpreter
./build/compiler interpret-ir --print tests/ir/arithmetic.ir
./build/compiler interpret-ir --result tests/ir/arithmetic.ir 5 7
./build/compiler interpret-ir --bind 100=printf tests/ir/hello.ir
```

Every build and test runs on the approved 9700X through the shared per-run lock.
The new test commands are also in the existing protected workflow.

`interpreter.c` runs Tier 0's masks (#179, [Tier 0's guide](tier0.md)'s "Masks"):
conversions to and from integers, `LOAD`, `STORE` and `SET` of a mask's bytes,
`AND`, `OR`, `XOR` and `NOT` of one width, and every class's `DUP`, `DISCARD` and
`JUMP_VALUE`, each mask's bits in its value's low word (zeros past its width) and
its bytes in the high word; a width other than an entry's is `INTERPRETER_INVALID`.
Like the other classes past `F80`, a mask's frame object and machine operations
(`X86` rows) aren't modelled. `test-tier0`'s masks check runs its random programs
without rows or objects through it against their native code.

Dynamic-stack text uses `alloca.ptr %size`, `stack_save.i64` and
`stack_restore.void %position` with no extra metadata, and a frame address
`stack_save.i64 frame` (#1847). A slot's lifetime marker
is `lifetime.void $N start` or `lifetime.void $N end` (#177), and a fence
`fence.void ORDER` or `fence.void ORDER signal` (#1059: `relaxed`, `consume`,
`acquire`, `release`, `acq_rel` or `seq_cst`); both interpreters
take it as reading and writing nothing. An atomic read/modify/write is
`rmw.iN %ADDRESS, %OPERAND align=N xchg|add ORDER` or a compare-exchange's
`rmw.iN %ADDRESS, %EXPECTED, %DESIRED align=N cas ORDER` (#1059, any of the six
orders), which both interpreters run as one thread does. Both interpreter fronts
execute the [shared dynamic-stack contract](ir.md#dynamic-stack-contract).
`test-ir-lowering` includes their frame/lifetime, overflow/resource, transformation
and native-refusal regressions; `test-ir-parse` includes a canonical stack fixture.
The execution oracle bounds storage by its supplied arena and live memory limit.
Restore handle values that do not match a retained capture in the current
invocation fail with `INTERPRETER_INVALID`. Numeric equality cannot establish
provenance: a fabricated integer with identical bits passes this check, so
producers must preserve captured-handle provenance. Undefined or released storage
uses the existing undefined/memory diagnostics. The verifier checks static
structure and types; execution checks live-capture membership and memory access.

`interpret-ir` reads a sequence of functions from a regular file. Their symbols
are their one-based order in that file; `--entry ID` selects one, defaulting to
1. Following arguments are integer spellings of the parameter bit patterns,
with decimal, hexadecimal and negative spellings accepted. The function's
parameter types determine their interpretation. `--result` prints the exact
two-word result as hexadecimal and returns success. Otherwise the low eight
bits of the result are the process exit status, leaving stdout for the program.
`--print` parses and prints the canonical representation without execution.

`--bind ID=HOST_SYMBOL` explicitly resolves a native function in the host process,
for example `--bind 100=printf`. A statically linked compiler (`BUSTER_HOST_STATIC`)
binds only the names `test_libm.c`'s table gives, whose functions share the
process's C library state; any other name fails with an error naming it. Native
IDs must differ from the file's function IDs. `malloc`, `calloc`, `realloc` and `free` bindings carry allocation bookkeeping.
These commands run trusted test programs in the current process, like other
native execution tests; memory diagnostics are an oracle aid, not isolation.

## Text grammar

The grammar follows the printer, with a complete instruction on each line:

```text
function (i64, ptr) -> i64 {
  slot $0 size=8 align=8 type=i64 flags=0x00
b0:
  %0 = param.i64 0
  %1 = const.i64 0x00000000000000000000000000000001
  %2 = add.i64 %0, %1
  %3 = ret.void %2
}
```

Function parameters and results use the IR type names `void`, `i1`, `i8`,
`i16`, `i32`, `i64`, `i128`, `f32`, `f64`, `f80` and `ptr`. Value IDs are
`%N`, block IDs `bN`, stack slots `$N`, and symbols `@N`. Instruction, block
and slot definitions are numbered consecutively from zero. Forward value uses
on phi backedges are permitted by the verifier's phi rules. Constants are
unsigned hexadecimal bit payloads of at most 128 bits; printing always uses
32 hexadecimal digits. Empty lines and semicolon comments are accepted.

Each instruction begins `%ID = OP.TYPE`. Unary and binary operands are value
IDs, separated by commas. Compare instructions add a predicate (`eq`, `ne`,
`lt`, `le`, `gt`, `ge`, `ult`, `ule`, `ugt`, `uge` as applicable).
`param` takes its parameter index; `stack_addr` a slot; `symbol_addr` a symbol.
`address` takes `%base + %index * SCALE offset=DISPLACEMENT`, with the index
term optional. Loads and stores carry `align=N`, optional `volatile` and, for an atomic access (#1059), `atomic ORDER`
(a fence's order names). After any segment name, `copy_piece` carries the
nonsemantic local-copy selection hint (#2818). The parser, printer and
interpreter preserve the ordinary access semantics of that flag.
Calls take `@SYMBOL(%ARGS) fixed=(TYPES) variadic=0|1`; indirect calls use
`%TARGET` instead. A phi lists `[%VALUE, bPREDECESSOR]` pairs. Branches name
blocks, conditional branches take `%CONDITION, bTRUE, bFALSE`, and switches
take `%VALUE, default bN, [HEX_CONSTANT, bTARGET], ...`. `ret` optionally
names a value; `undef` and `unreachable` have no operands.

The printer is authoritative for opcode-specific spellings. Parser syntax
diagnostics retain a byte offset and one-based line/column. Structural errors
carry the shared verifier's diagnostic and source instruction location.

## Parser contract

`ir_parse(source, output, scratch, result)` consumes one function and returns
`IrParseResult`. `consumed` lets a
caller advance through a sequence. Whitespace-only input returns `IR_PARSE_END`.
It classifies bounded 64-byte newline chunks with masked tails (#2924 removed
the scalar twin, which the newline scan beat by 7% on `tests/`' fixtures);
the ordered grammar uses an explicit state and no recursion. Geometric scratch
builders retain parsed rows and metadata during the single text pass. Final
publication uses the same exact-size `ir_create` constructor as lowering.

Source, output and scratch must be disjoint; each points to its declared logical
extent and requires no padding. Failure preserves the output view and arena
length. Scratch is restored on every return. The constructed function is checked
with the shared verifier before publication. `ir_validate.c` then builds CFG and
tree-only intervals through the shared dominator analysis. It reuses the core
verifier's scalar/vector use kernel to check reachable SSA uses, including phi
uses at predecessor ends. A live use of a dead definition is rejected. Dead use
blocks retain shape, type, phi-coverage and same-block ordering checks without
an execution-relevant cross-block dominance requirement. This preserves the
lowering producer's unreachable diagnostic regions without inventing intervals.
Two aligned, disjoint views over unused scratch hold derived columns and
temporary work; the original arena prefix/length is preserved. Matrix work is
bounded by available scratch and 16 MiB, with the existing scalar fallback.

Printing a canonical fixture after parsing reproduces its text. Structural
roundtrips preserve instruction/block/slot order, operand meanings, constant
bits, call signatures and observable attributes. The printer does not serialize
unused sparse entries, sparse-table sharing, the translation unit's symbol
capacity, or an address scale when no index exists. Parsing normalizes those
details by occurrence and infers the smallest exclusive symbol bound; physical
side-table identity and arena addresses are not text-format properties.

## Pass fixtures in the text form

`tests/ir/optimize/*.ir` are [#175](https://github.com/buster14a/buster/issues/175)'s
first [#139](https://github.com/buster14a/buster/issues/139) tests written in
this text form: a hand-written `<name>-before.ir` and `<name>-after.ir` pair per
pass, one function a file, both written as the printer writes them.
`test-ir-optimize` runs them after its constructed fixtures; no other command or
CI step is needed.

For each pair, the test reads both files, requires that they differ (a pair that
tests no transformation fails), and requires each file to be exactly one
function that the parser accepts and that a second parse into the twin arena
gives again, and whose canonical print
is the file's bytes. It then runs the pass on the parsed before
function by both optimizer twins, requires the vector twin's non-zero
transformation counter, prints the vector result and requires its bytes to equal
the after file's, parses that text again and requires it to be the after file's
function, prints the reparsed function and requires the after bytes again, and
runs both the before function and the transformed ones through
`ir_optimize_test.c`'s independent interpreter on eighteen inputs, which must
give the same returns, statuses and stores. The scalar twin's result must be
structurally the vector result's, except for value numbering: its scalar twin is
the available-expression oracle, which may find fewer congruences than the
partition refinement and may never find more (the same rule as `test-ir-gvn`).

The pairs, and what each records:

- `sccp-constant-branch` (SCCP alone): a constant fold through an integer
  addition and comparison retargets the conditional branch to its single
  executable successor, and the arm the constant condition excludes is
  unreachable and goes. DCE is not in this pass set, so live-but-unused
  instructions, including the other constant, stay.
- `dce-roots` (DCE alone): a dead multiply chain goes; the store, the load and
  the copy that the return reads stay. Loads remain roots: there is no
  dereferenceability proof.
- `cfg-threading` (CFG cleanup alone): a chain of empty jump blocks is threaded
  to its target and its blocks compact, leaving the entry block, the block with
  the computation and the return block.
- `combined-switch` (the driver's `--tier1` set, SCCP with DCE and CFG): a
  switch on a constant operand collapses to the taken edge, the case it selects
  branches straight to, and the default and other case blocks go with their
  computations and constants.
- `gvn-congruence` (value numbering): two additions that repeat a dominating
  expression, one in each arm of a diamond, become that expression's value, and
  their operands renumber with them.
- `licm-hoist` (loop-invariant motion): a loop with an existing preheader, a
  header, a latch and one exit; the header's two invariant computations move
  into the preheader before its branch, in dependency order, and every value
  id renumbers by its position.
- `sroa-private-fields` (private-field replacement): a 16-byte slot whose only
  uses are an address, constant-offset addresses, stores and loads splits into
  two 8-byte slots at offsets 0 and 8, the original slot compacts away, and
  each address becomes a stack address of its field's slot. This pass's stores
  legitimately move to another slot's address, so this pair compares values and
  statuses but not the executor's address-keyed store trace.
- `sroa-lifetimes` (private-field replacement with #177's `lifetime` markers):
  a slot that only markers refer to stays, with its markers renumbered; a
  16-byte slot that splits gives its markers to its first field and compacts
  away; an address-taken slot, which the pass refuses, keeps its markers and
  takes the freed number. It compares as `sroa-private-fields` does.
- `memory-forwarding`, `memory-clobbers`, `memory-private`, `memory-blocks`,
  `memory-addresses` and `memory-volatile` (value numbering with memory with
  dead-code removal, #2718: [its guide](ir-memory-value-numbering.md)'s
  "Tests" lists what each forwards and keeps): one block's loads of a loaded
  or stored value, the writes that stop it, private slots, a diamond's and a
  loop's blocks, the addresses' arithmetic, and a volatile slot's loads.

The text form carries no unused sparse rows: the passes keep the original
constant, slot, address and call-type indices (only new folded constants append,
and CFG cleanup compacts blocks), while a parsed file's tables hold exactly what
its text names. So the canonical bytes, not a whole-struct comparison, are the
structural contract with an after file; the reparsed text is compared with the
parsed after file as well, which checks the same structure through two parses of
the same bytes.

`./build/compiler test-ir-optimize --print-text` prints each before file's
vector result instead of running the checks, for maintaining the pairs: a review
of the printed text is what turns it into an after file; the command writes no
file and runs no transformation the normal test would not.

## Execution contract

Both fronts use `InterpreterValue` with low/high 64-bit words, explicit frame
stacks, a caller-owned scratch arena, symbol bindings and resource limits.
Program recursion creates interpreter frames without recursive C calls. The IR
front and typed front handle integer widths through 128 bits and host x87
extended precision. Typed execution does not lower to IR: only scalar payload
helpers, memory checks and the native-call bridge are shared. Typed local cells
retain both words; x87 constants read the typed function's two-word constant
pool, and x87 loads/stores touch exactly ten bytes, not the six padding bytes.
Phi operands are snapshotted before any phi destination is written. The IR
front verifies each function once per execution, at its first frame, since its
IR can't change while it runs (#134: a recursion's every call verified its
callee twice, 45% of a c-testsuite program's time).

Neither front clears what a call won't read, or keeps a step's locals in memory
([#2758](https://github.com/buster14a/buster/issues/2758)). An IR frame's values
and defined bytes start as the arena left them: the verifier proved each
reachable use dominated by its definition, and a step reads an instruction's `a`
and `b` only where the operand table has them as values. A frame's slots are
cleared by one `memset`. Scalar loads, stores and typed locals move by value
through `interpreter_load_value` and `interpreter_store_value` (two fixed-size
accesses that may overlap), values as their two words, and a typed local's cell
and defined bytes as two computed words. Under MemorySanitizer at
`-fsanitize-memory-track-origins=2`, each copy or clear of a variable size, each
16-byte copy from memory to memory, and each address-taken local of a step was a
call into the runtime, which unwound the stack. c-testsuite's `00040.c` (8 queens,
4.57 billion steps in its four forms), alone under the x86-64 MSan build in a
4-CPU container, went from 265.5 s to 122.3 s. A registered memory is looked up
first in `InterpreterRuntime.recent`: the memory that an earlier access at its
address's hashed entry found, checked before it is trusted. Only then does the
search run from the newest memory down, which reached a global or the heap last
when a step alternated between them and a frame's locals.

The step loops keep in registers what they read at every step (#2758, second
part). Neither takes the address of its status, its step count or its stack
top, so none of them lives in memory, where MemorySanitizer instruments each
access: the IR front's helpers that write them through a pointer are inlined
(the operation, a block's entry, a static chain), and the typed front's write a
local of the run's own (its arithmetic's status, its mask helper's top). The
current frame's position, its function's columns and its values are loaded when
the frame changes, at a call or a return, not at every step; a call stores the
position back. The IR front works out a step's undefined operands only when the
run asks (`check_undefined`), takes `ir_value_mask` without its branch (from
its decoded step since the third part, below), masks a value by a two-word table
(`interpreter_value_masks`) rather than a 128-bit shift, and sign-extends only
for the signed predicates. The typed front reads a kind's operand counts, its
refusal and whether it may be VOID from one table (`interpreter_typed_kinds`)
and checks an entry's shape by one switch: each compare of a chain on the kind
was checked again by the sanitizer. Each front keeps the symbols its run named
(`IrInterpreterSymbol`, `InterpreterTypedSymbol`: 256 entries by a hash of the
symbol, each checked before it is trusted), so that a global's address, a
GLOBAL's binding and a direct call's target are a search of the program once a
run, not at every step that names them. A function's SIMD scan is kept with its
verification. Frames, registered memories and typed DUP and STORE values are
written field by field or word by word, as a compound literal with padding was a
`memset` and a 16-byte copy a `memcpy`, calls into the runtime; and a frame's
return no longer copies the memories it keeps onto themselves. Under the vector
MSan build in a 4-CPU container (medians of three runs), `00040.c` alone went
from 113.2 s to 66.8 s, and CI's command on the subset's 220 programs from
140.0 s to 91.2 s; under the vector ASan build, from 114.6 s to 46.9 s and from
127.8 s to 57.3 s, as its fake stacks for each step's address-taken locals went
too.

A step reads what it would otherwise work out again at every step, decoded once
(#2758, third part). The IR front decodes a function's instructions at its first
verification in a run, into an array `ir_interpret` keeps for the run: two words
each (`IrInterpreterStep`), the operation, its type, its operands,
`ir_value_mask`'s bits for them, and whether the type is a vector's and the
instruction a scalar load or store of its frame's own slot. The typed front
decodes every function's entries at the run's start (`InterpreterTypedEntry`):
the value without the volatile mark the step ignores, and the kind and the class
as bytes, a kind or class past the tables taken as one the step refuses at the
same check. An IR step loads its two words whole, not five columns and two
tables, nor a field at a time: ThreadSanitizer's build makes each load a call
into its runtime, and a field at a time made the IR forms slower under it than
the columns had been (a typed entry's kind and class in one word instead made
the typed form slower under MemorySanitizer). Each front then loads a table row
at an address made of the operation, or of the kind and the class
(`ir_operand_table`, `interpreter_typed_kinds`,
`interpreter_typed_class_traits`): MemorySanitizer checks an address's shadow,
and past that check the optimizations it runs after its instrumentation know the
shadow clean and drop the shadow arithmetic of each later compare of the
operation, which the switches make for many of their cases. Without that load
the decoded IR steps were slower under MemorySanitizer than the columns (memory
form 58.5 to 68.9 s of CPU, SSA form 39.4 to 54.3 s), the time in the switches'
dispatch, as #3009 had found of a precomputed operand mask. A run without
`check_undefined` (test-ssa-source's) doesn't search the registered memories for
an access that finds its own: an IR load or store whose address is a
`stack_addr` of its frame's slot (not an anchor area) and whose scalar bytes fit
in it, and a typed LOCAL, STORE_LOCAL or SET_LOCAL of a local's own cell; each
is the memory its frame registered, writable, for its whole life. A memory that
starts where every memory of the disjoint prefix has ended joins it without
being compared with each (`InterpreterRuntime.prefix_end`), as a frame's locals
after its first do. In a 4-CPU container, with the vector builds and medians of
three runs (two under TSan), `00040.c` alone went from 55.4 s to 39.3 s under
MSan, from 38.5 s to 28.2 s under ASan, from 90.8 s to 55.2 s under TSan and
from 19.8 s to 16.7 s without a sanitizer. CI's command on the subset's 220
programs went from 64.5 s to 50.9 s, 40.5 s to 30.8 s, 100.2 s to 69.3 s and
20.3 s to 16.3 s. Every program's status, output and each form's step count
stayed the same. Under MSan, `00040.c` now ends well before the command does,
whose time is its CPU over its 4 CPUs. Most of the other programs' CPU there is
Tier 1's tables, built in each compile's process (`tier1_select_initialize`'s
`bcmp` calls, each of which MSan's interceptor checks by scanning both ranges'
shadow), not the interpreters.

The steps read less again (#2758, fourth part). An IR step's decoded head also
carries its value's width (its type's bits, or a void store's stored value's),
which an operation computes with rather than loading `ir_type_bits`, and which
sizes a slot's load or store: the decoder marks a slot's access only where the
slot is aligned as the access promises, so the step makes it without reading the
instruction's flags, alignment or type columns. An operation returns its integer
result unmasked, and the step masks every value it stores by its type's row of
`interpreter_value_masks`, loaded at the step's top, where MemorySanitizer
checks the type's shadow before the step's compares of the type, and applied
inline rather than through `interpreter_value_from_integer`, a call at every
step in an AddressSanitizer build. A run without `check_undefined` writes no
instruction's defined byte: only a checked run reads them. The typed front
decodes each local entry's checks with the entry (that the function has the
local, that the class is the local's or an object's view of it, and whether its
bytes are storage of their own), still refusing a bad entry at its own step, and
keeps the frame's local base with its other columns. Two variants measured worse
and were left out: the stored value's mask computed from the width made the IR
forms 14% slower under MemorySanitizer (its shift and select shadow arithmetic
at every step), and `interpreter_load_value` always inlined made the typed form
slower under AddressSanitizer. With the vector builds on `main` at 6b4138cd in a
4-CPU container (medians of three runs, two under TSan), `00040.c` alone went
from 29.5 s to 24.6 s under ASan, from 51.5 s to 44.2 s under TSan and from 38.1
s to 37.7 s under MSan, and CI's command on the subset's 220 programs from 35.2
s to 32.5 s, 65.1 s to 58.7 s and 55.0 s to 54.7 s; the build without a
sanitizer, whose wall time the typed form sets, kept it. In every sanitizer row
`00040.c` now ends well before the command does: under ASan at 27.8 s of 32.5 s,
under MSan at 43.8 s of 54.7 s and under TSan at about 48 s of 59 s, the command
bound by its CPU over its 4 CPUs. Starting `00040.c` before the other programs
(it is their 40th) was measured too and changed no row's wall time.

Static locals, copied aggregate parameters and variadic anchor areas allocate
byte-definedness maps only when the run enables `check_undefined`, as dynamic
stack and native heap allocations already do. Without that check, their memory
registrations carry a null map, so stores and representation copies maintain
only the payload. Unwritten local storage is still zero-initialized, every
object retains its exact registered extent and permissions, and memory checking
remains independent.
The option is fixed for the run; a later run with checking enabled creates fresh
empty maps. IR instruction-definedness and simultaneous phi snapshots keep their
existing representation.

Callable program mappings share one symbol namespace: IDs zero and UINT32_MAX
are reserved, and function, data and native IDs must be distinct. Different IDs
may intentionally refer to the same address.

`InterpreterOptions` bounds steps, frames, values, locals and registered memory.
Optional checks diagnose reads of undefined values/bytes and accesses outside
known writable or readable allocations. Results identify the status, function,
instruction and executed step count. Scratch allocations are reclaimed when
execution ends. Caller-provided global memory retains the program's writes.

`interpreter_native.c` marshals C scalar values into the host SysV x86-64
integer, SSE and stack argument locations, including mixed variadic calls and
wide scalar arguments/results, and with a call's ABI records its aggregates too
(below). Native function addresses are explicit bindings.
Calls accept at most 256 arguments. Variadic operands must already have
their default promotions. Because IR integers have no signedness, native i8/i16
arguments require explicit extension metadata in `native_extensions`; the typed
front supplies it from machine classes. Ambiguous narrow native calls fail with
`INTERPRETER_NATIVE`. The text command can express a promoted i32 signature.
The IR lowered from a typed stream has the stream's pointers as `i64`s: the IR
front takes a flagged native's pointer operands and result (the allocators',
the copies' and the fill's) as pointers, as the typed front takes its `U64`s.
Nor does that IR keep which of a variadic call's arguments are named (its
`IrCall` takes them all as named): such a call's named arguments are its
interpreted callee's parameters, its first, and the rest are unnamed, which a
variadic definition's frame reads, and a callee without one ignores (a variadic
function that never calls `va_start`, or a function C calls without a
prototype, which passes its arguments as a variadic call does).
`interpreter_link.c` materializes Link data atoms and symbol addresses, applies
supported data fixups, resolves global names across units and preserves local
symbol identity. Unsupported data forms are reported rather than guessed.

With undefined-byte checking enabled, heap definedness uses a byte map per allocation. Native free/realloc maintain it;
execution teardown releases those maps while preserving any unfreed program
allocation, whose ownership remains with the caller. Memory bindings remain
caller-owned. The generated-program comparison disables undefined-byte checks
to match that generator's established zero-initialization convention; the
handwritten undefined-memory cases use the enabled checks.
Flagged `memcpy`/`memmove` calls transport byte-definedness alongside the copied
representation, including overlapping moves, without consuming a scalar value.
The typed stream's `COPY` is the same representation transfer without a scalar
value: it carries the source's definedness, or defines the destination when the
source has no tracked map, accepts identical or disjoint ranges only, refuses
partial overlap but in its move form (#1373, `tier0_copy_moves`), whose ranges
may overlap as `memmove`'s, and leaves both bytes and metadata unchanged when either range
fails its bound or permission check. Typed object locals (`local_classes ==
VOID`, nonzero `local_sizes`, address-taken and with a validated alignment) own
separate frame storage. Their registered extents exclude alignment padding,
and their defined-byte maps start empty when checking is enabled. Scalar views use the same object
width rules as Tier 0. A callee's objects are reclaimed on return; failed frame
entry rolls back both the arena and memory registry without removing caller
objects. Dynamic-stack restore cannot discard the static objects preceding it.
Later typed reads retain undefined-byte diagnostics; `memset` defines its
written bytes. This is the oracle's checking policy, with the language-level questions
about indeterminate values and padding discussed separately in
[WG14 DR451](https://open-std.org/jtc1/sc22/wg14/www/docs/dr_451.htm).

### Typed execution from C

`test-interpreter` includes aligned object storage/COPY, exact extent and
undefined-padding checks, allocation rollback, repeated calls and expired
callee addresses. Its wide scalar cases cover full-word arithmetic and shifts,
signed division boundaries, checked floating-to-integer conversions, x87
constants and payloads across interpreted and native calls. Indirect scalar
calls consume a pointer below their arguments and resolve it only against the
program's interpreted-function tokens or explicitly registered native addresses;
unregistered addresses are rejected, never executed. The existing
Tier 0 comparison also copies actual object locals through the typed oracle.
`test-ir-lowering` additionally runs generated 128-bit/x87, integer aggregate
and dynamic-stack programs through the production typed front, checking their
outputs against the independent fixture machine and native Tier 0. The incoming
variadic-frame fixtures also compare the typed front's named and unnamed values,
copies, canaries and cursor movement with Tier 0's native execution.

The typed front copies aggregate parameters into aligned, frame-owned storage,
including their byte-definedness; ignored empty parameters remain undefined.
Register aggregate results copy their representation before reclaiming the
callee. Hidden results receive the caller's object as parameter zero and return
its pointer, which a void CALL discards. Incoming variadic definitions receive
their call's register save and aligned overflow areas, including named stack
arguments; the default promotions and named register counts are checked.
Computed gotos accept only this function's issued label tokens with an empty
operand stack. Native calls with actual aggregate arguments/results use the
shared bridge's ABI records; ordinary scalar calls retain its scalar path even
when an all-zero argument-size column is present. Ignored allocator/copy/fill
pointer results still reach the bookkeeping bridge before being discarded.

```sh
./build/compiler interpret-c [--steps N] [--timeout SECONDS] [--check-undefined] [preprocessor options] file...
./build/compiler test-ssa-source --typed tests/interpreter/source.c
./build/compiler interpret-c tests/interpreter/units-main.c tests/interpreter/units-library.c
```

`interpret-c` prepares each translation unit through the existing checked-source
adapter, then executes its retained typed streams directly. It constructs no IR
for execution and never executes the emitted function bytes. Preparation still
uses the existing emission adapter to retain typed streams, symbols and data;
this command does not make previously unsupported source preparation available.
Data atoms and fixups use `interpreter_link_materialize`; functions, aliases and
library symbols resolve in the same namespace with strong-over-weak selection.
Local symbols retain their unit identity. Function and label tokens live beside
the data so relative jump-table fixups can reach them. A per-function symbol
bias leaves the borrowed stream's original columns unchanged.

The command prints the program's output and returns main's low exit byte. An
interpreter or preparation failure returns 125 and reports its location; a native
`exit` retains its ordinary process status. Main receives argc=1, argv containing
`"program"`, and an empty environment. Defaults are 2^32 steps and the source
runner's time bound. Bounds checks stay enabled. Undefined-byte checks default
off because unflagged host library routines cannot report which bytes they
initialized; `--check-undefined` enables them explicitly. SIMD machine rows,
frame-address operations and tail-call intrinsics remain outside this typed
consumer's model, and unsupported execution is never replaced with native code.

`test-ssa-source --typed` adds this direct typed execution as a fourth form to the
three IR forms. It requires matching output and process status, and rejects
interpreter failures, alarms and missing records. Its CI runs cover the declared
c-testsuite subset, generated C against Clang, and source execution controls.
`test-differential --interpreter` adds `interpret-c` to both generators' normal
compiled-tier comparison and retains its selection for replay; see
[the differential guide](differential.md).

### Aggregates by value and variadic definitions

A call with ABI records (#131,
[#788](https://github.com/buster14a/buster/issues/788)) runs as the IR's records say.
Between interpreted functions, each named aggregate argument's bytes, definedness and
all, are copied into an object the callee's frame owns, aligned to 64 or, where it
says more, as the call's argument area is (its records' `stack_alignment_log2`, or
the callee's incoming frame's), so that an aggregate aligned past 64 on the stack
keeps its alignment; its address is the callee's parameter. An `IGNORE`d one, an
empty record's 1-byte object, gets a fresh undefined object whatever the call passes.
A callee that returns through a hidden pointer takes the call's destination as
parameter 0; one that returns in registers returns its bytes' address, from which
`ret` copies at most the call's room to the destination while the callee's memory
still holds them. A call that doesn't use such a result has no room for it and drops
it. The call's and the callee's records must agree (each named aggregate's size, the
result's kind), an entry can't have records of its own, since no call places them,
and a call's argument area can't be aligned past 2^30, Tier 0's and Tier 1's bound:
each is `INTERPRETER_INVALID`.

A variadic definition (#148) is entered from a call, which lays out its anchors:
the register save area holds the argument registers as the psABI saves them (rdi to
r9 at 0 to 40, xmm0 to xmm7's low eightbytes from 48), and the overflow area is the
call's argument area past the named arguments' bytes (its anchor at
`incoming.stack_bytes`, the area aligned as rsp is at the call: to 2^`stack_alignment_log2`
of the call's records, at least 16, so that `va_arg`'s rounding of an argument
aligned past 16 finds its start). Each argument's
place is the call's records' or, without records, LLVM's assignment of a scalar: the
next register of its kind (two general ones for an `i128`), or else an 8-byte stack
slot (16 bytes aligned to 16 for an `i128` and a long double). Only the bytes the
arguments write are defined. The named arguments' registers must be the
definition's `incoming` counts, which `va_start`'s offsets take, and the unnamed
ones must have their default promotions; a variadic entry, which no call lays out,
is refused.

A native called with records gets each argument where its location says (its
registers, its stack slot, a `SPLIT`'s two, nothing for `IGNORE`), an aggregate's
eightbytes from its bytes, a hidden pointer in rdi and `al` the records' vector
count. A `STACK` location flagged `HIGH` or `LOW` holds one eightbyte alone in its
8-byte slot, the aggregate's high or low one (the convention's eightbyte at a time,
#765), with that eightbyte's definedness; a variadic definition's overflow area
takes it so too. An aggregate result comes from rax, rdx, xmm0's and xmm1's low
eightbytes and st0's ten bytes, or through the hidden pointer, and its
destination's bytes are then defined. What the bridge can't place is
`INTERPRETER_NATIVE`, before the call: a register no argument goes in, a part past
its location's registers (a vector register's upper half, as an `SSEUP` part takes),
a stack part both `HIGH` and `LOW` or with no bytes, an argument area aligned past 16
or larger than 4096 bytes, and a result in st1 or in parts of other sizes.

`test-ir-interpreter` checks each against values worked out in C: calls with
records between interpreted functions (a struct in registers whose callee writes its
copy, one through a hidden pointer, an empty record's), their refusals, and a result
room smaller than its result; a variadic definition reading back eighteen unnamed
scalars from its anchors, and another two unnamed structs placed by records; an
unnamed struct aligned to 32, read as `va_arg` reads it, and a named one aligned to
128 whose callee's copy keeps that alignment, each from frames at every 16 bytes of
128 in the arena, and calls aligned past 2^30; a 16-byte object's high or low
eightbyte alone in a stack slot before a following long, taken by a native of plain
longs and by a variadic definition's overflow area, with its definedness, and both
flags, refused; and six
natives clang compiled, which take and return structs in general and vector
registers, on the stack, through a hidden pointer and in st0, against calls of them
from C, with what the bridge refuses. `test-ir-lowering` runs Tier 0's generated
programs with records (without floating values) and its variadic callees through the
interpreter against their native code ([the IR guide](ir.md)). Copying an aggregate
for its callee, the result's bytes, the hidden pointer, the overflow anchor's
offset, the named registers' check, an `IGNORE`d parameter's fresh object, a native's
result parts and the vector registers' count were each checked by mutation.

Inline assembly, threads and signals are outside this oracle's scope. Program
callbacks from libc into interpreted functions and setjmp/longjmp are not an
implemented host boundary.
Both interpreter fronts refuse a native call with a scalar pointer or
pointer-width integer argument equal to an interpreted-function token, including
aliases, before entering the host. This returns `INTERPRETER_NATIVE`, so the
reported `qsort`, `atexit` and `signal` callbacks fail cleanly instead of executing
or retaining a non-code address (#1469). Direct and indirect native calls use
the same check; interpreted indirect calls still resolve their tokens normally.
The boundary is conservative: pointer-width integers and pointers share a
representation, so an integer with exactly a token's bits is refused as well.
It does not inspect aggregate payloads or arbitrary memory reachable through
native arguments for hidden function pointers; those callbacks remain outside
the supported boundary. The native-spy fixtures check refusal before any host
entry without invoking or registering callbacks, and source execution controls
exercise the three library calls in isolated children.

## Metamorphic IR testing

`./build/compiler test-ir-metamorphic` runs the versioned, deterministic IR
campaign for [#731](https://github.com/buster14a/buster/issues/731). It consumes
the existing public IR, parser, verifier, interpreter and optimizer interfaces;
it does not replace their implementations or the C source fuzzing campaign.

```sh
./build/compiler test-ir-metamorphic --seed 731 --count 6
./build/compiler test-ir-metamorphic --seed 17 --first 24 --count 1000 \
  --max-steps 100000 --max-ms 600000 --artifacts /tmp/ir-failures \
  --revision EXACT_SOURCE_REVISION
./build/compiler test-ir-metamorphic --replay /tmp/ir-failures/CASE_DIRECTORY
```

The initial grammar subset has one `i64` parameter and result, integer bitvector
operations, diamonds and phis, bounded single/nested loops, switches, and ordinary
or volatile stack/global loads and stores. Each case has an independently stated
unsigned-C model of its result and final global bytes. Input cohorts include zero,
both branch directions, every switch arm, the maximum unsigned value and the sign
bit. Loops run at most seven outer and five inner iterations. Calls, floating
point, dynamic stack operations and native Tier1 execution are not admitted by
this initial generator. They are not counted as successful unsupported cases.

The representation variants are an identity control, instruction/block ID
renaming, independent constant reordering, unused pure-value insertion, CFG edge
splitting with phi predecessor repair, commutative operand exchange, and an
unreachable block. Rebuilding validates the original and replacement. Its
bounded SIMD ID-remap kernel has a scalar twin; canonical texts must match
exactly. The complete verifier checks reachable dominance. The text parser
must stabilize print/parse/print. For each variant, SCCP, DCE, CFG cleanup,
their combination with CFG cleanup's merges (Tier 1's, #139), GVN, LICM and
scalar replacement run through their scalar and vector paths. Optimized arrays may differ; checked execution must preserve the
independent result and guarded global-memory observations.

The default six cases cover every shape and are in the shared correctness
inventory. Larger runs have explicit case, step, time, instruction and arena
bounds: at most 100,000 cases, 128 instructions and 16 blocks per function, eight
8MiB arenas, four interpreter frames and bounded memory registrations. Time or
execution limits, unsupported consumers, undefined values, resource exhaustion and semantic
differences have distinct categories. Invalid opcode/type/value/phi/terminator
and grammar controls must be rejected with matching complete diagnostics; no
invalid IR is interpreted. Allocation failures must preserve unpublished views
and arena prefixes.

`--max-ms` is checked between bounded consumer calls, rather than interrupting
an individual public API call. Interpretation has the separate `--max-steps`
limit; the enclosing CI command also has its process timeout. Resource limits
from rebuilding, printing, either parser, verification and optimization stay
resource outcomes. Constrained-arena controls check those boundaries, and an
independent control requires rejection when a correct return value accompanies
different final global memory.

Artifact capture requires `--revision` (or `GITHUB_SHA`) to identify the source
used to build the tool. The caller is responsible for that association; it is
not inferred from a possibly newer working checkout. The record also stores
the host compiler, executable size/FNV fingerprint, generator version, seed,
case, transformation, optimizer path, input, limits, exact failure category and
observations. FNV is an identifier aid, not a correctness or collision oracle.
Fresh case directories contain `original.ir`, `variant.ir` (the optimizer
input), and `transformed.ir` (the consumer output) when those views are valid,
plus `run.txt` and its one-line replay command.
If construction failed before a valid view could be published, the artifact
states that boundary and retains the original generated text and regeneration
recipe. Existing directories/files are never overwritten. Capture failures are
reported separately from the original failure.

Replay regenerates the recorded version/seed/case under the same limits and
requires the same failure category, transformation, optimizer path, input and
complete retained canonical bytes. A trailing-byte difference fails replay too.
A different error, timeout or unsupported result is not the recorded failure.
The explicit `--inject semantics|verify|step-limit` option tests this protocol
using an intentional control in the first unoptimized candidate; manifests and
summaries identify the injection, and replay preserves it. These controls are
not enabled in ordinary campaigns. The runner's own temporary-file contracts
check capture, exact replay, overwrite refusal, malformed metadata and cleanup.
Exit0 means the campaign passed (or the recorded failure no longer reproduces),
exit1 is a classified correctness failure, and exit2 is a usage, budget,
unsupported, resource, changed-replay or artifact failure. Deterministic summary
fingerprints retain canonical generated/variant text; wall time and addresses
do not enter them.

## Acceptance boundaries

The C source adapter and default compiling driver are available. The typed
source command, source-suite comparison and external differential interpreter
mode above are the #176 acceptance paths; their results must identify the
source revision, exact selected inputs, exclusions and actual outcomes.
Source preparation failures and interpreter refusals cannot count as passing
executions. IR-only or synthetic results do not establish source acceptance.

No interpreter speed claim is made: #176 deliberately specifies a scalar oracle
off the compiler path. Parser throughput also requires separate target-host
measurements before any performance conclusion.
