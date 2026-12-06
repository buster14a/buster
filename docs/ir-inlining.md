# Bounded translation-unit inlining

`src/buster/compiler/ir_optimize_inline.c` implements the small-function
inlining slice of [#139](https://github.com/buster14a/buster/issues/139).
It consumes the shared [`IrFunction`](ir.md) representation, SSA's or the
lowering's memory form. The C driver's `--tier1` runs it on each body's calls of
the unit's always_inline functions, whatever their control flow, and of its
small internal functions, from summaries built once a unit (#1282 and #2541,
[the Tier 1 guide](tier1.md)'s "Inlining"); the larger reach, its budgets and
its corpus acceptance are [the unit inlining design](tier1-unit-inlining.md)'s
later steps.

The first scope expanded single-block leaf bodies with no stack objects; #1282
takes a straight chain of blocks, stack objects, SIMD values and machine rows,
and calls whose by-value aggregates' ABI records are the callee's own ("SIMD
callees and by-value vectors", below). #2541's general splice, behind
`IrInlineOptions.control_flow`, takes a callee of any other control flow
("Callees with control flow", below). It
preserves arbitrary valid caller control flow, including loop phis and switch
tables. A callee is rewritten before its callers, so a small acyclic function
that originally called another small function can become an eligible leaf.
Functions in recursive components remain call targets.

## Producer and API

Include the file after `ir_optimize.c`, which supplies structural validation
and the shared CFG/use/dominator verification helpers. The public entry points
are `ir_inline_options()` and:

```c
IrCheck ir_optimize_inline(const IrInlineUnit* unit, Arena* output,
                          Arena* scratch, IrInlineOptions options,
                          IrInlineResult* result, uint32_t* error_function);
```

`IrInlineUnit` borrows these arrays:

| Field | Contract |
| --- | --- |
| `functions` | Contiguous `IrFunction[count]`, already in valid SSA form. |
| `symbols` | `uint32_t[count]`, strictly increasing, nonzero IDs below `symbol_count`. |
| `flags` | `uint8_t[count]`, explicit internal-linkage, noinline and variadic facts. |
| `symbol_count` | The same exclusive symbol bound used by every body. |
| `limits` | Optional `uint32_t[count]`: each function's cost limit as a callee (#2541's classes), in place of `IrInlineOptions.maximum_cost` for all; a call whose cost is past its callee's limit is `IR_INLINE_COST`. Null for the one threshold. |
| `only` | 1 + the index of the only function rewritten, or 0 for all (#2541's summaries). The others are finished callees, taken as they are: their calls are `IR_INLINE_DISABLED` and their output function is their input's descriptor. |

With `IrInlineOptions.trusted`, the unit's functions are taken as verified IR
(a lowering's or an optimizer's output) and the rewritten functions are not
verified on the way out: the caller verifies them before anything reads them,
as `--tier1`'s driver does by SROA or promotion. Without it, every input and
every rewritten output is verified, as before.

The metadata producer is responsible for marking a definition
`BUSTER_IR_INLINE_INTERNAL` only when its binding is fixed within the unit.
External-linkage definitions, unknown symbols, indirect calls, noinline
definitions and variadic definitions remain calls, and so do calls with ABI
records (#131's `IrCall.abi`: a call that passes or returns an aggregate by
value, or passes one the convention ignores) other than those #1282 inlines:
records of the call's own that match its callee's, argument by argument, with no
hidden pointer and no ignored argument. A row call (#141) is no call site. Unknown flag bits are errors.

A known direct call whose signature isn't its callee's stays a call
(`IR_INLINE_SIGNATURE`, #2721): the call's variadic status, result type and
parameter types and count are compared with its table entry's when the call is
decided, and a mismatch keeps that call alone, not the unit, so the caller's
other calls are still candidates. An unprototyped call is variadic and its
callee isn't: it is taken where its arguments are exactly the callee's
parameters, by count and type, as a prototyped call's would be, and kept
otherwise (an argument past the parameters, or a promoted `float`). A variadic
call lists every argument's type, past the callee's parameters; a variadic
callee's calls stay calls by its flag (`IR_INLINE_VARIADIC`). A call with ABI
records has the convention's shape instead, which only its records give: its
callee takes a hidden pointer as parameter 0, or returns its result's bytes'
address to a void call, so its result and parameters' IR types aren't its
callee's, and its variadic status alone is compared. The existing verifier
checks actual argument types and counts.

The table is a shared symbol namespace, so cloned `IR_SYMBOL_ADDR` operations
retain their symbol IDs. No symbol renumbering, ABI change or linker binding
decision occurs in this pass. Inputs and their side tables are immutable and
must provide exactly their declared readable lengths; there is no padding
requirement. Result and optional error-index objects must be valid writable
objects disjoint from each other and all borrowed input storage. Neither
object may intersect the output entry tail or any of scratch. Invalid
error-index storage is rejected before allocation and left untouched.

Output and scratch arenas must be disjoint. Input storage may occupy the
retained prefix of the output arena, but cannot intersect its unused tail or
any of scratch. Every borrowed column is checked against the entry tail
before allocating output. Success publishes a fresh result and restores the
scratch length. Failure restores both entry lengths and preserves `*result`.
The optional `error_function` reports the input function index when known,
or `UINT32_MAX`; on success it is `UINT32_MAX`. Underlying `IrCheck` errors
retain their instruction/detail diagnostic fields.

## Graph, eligibility and budgets

The pass builds direct-call edges from the original bodies, including calls
in unreachable blocks. Iterative Tarjan traversal uses explicit bounded DFS
and component stacks. Self edges and components containing more than one
function identify recursive callees. Component IDs are assigned in
callee-before-caller order; members within each component are processed in
input-table order. Recursive bodies can still receive expansions of eligible
acyclic callees, but a recursive body itself is never expanded into a caller.

The algorithm reference is Tarjan, *Depth-First Search and Linear Graph
Algorithms*, SIAM Journal on Computing 1(2), 146–160, 1972,
[doi:10.1137/0201010](https://doi.org/10.1137/0201010). The implementation and
tests are original. Tarjan traversal is linear in its graph; symbol lookup,
IR verification and body rewriting are additional work.

A candidate's rewritten body must be one straight line of blocks, each but the
last ending in a `br` to the next and the last in `IR_RET` (the `br`s are
dropped), with no labels, no incoming frame of a variadic definition and no
remaining calls but row calls, phis, dynamic stack operations or other
terminators. A typed return adds a `COPY`; a void
return disappears. Each `IR_PARAM` maps directly to the already evaluated
actual argument. All other
operations, including faulting arithmetic, memory accesses and volatile
annotations, remain in their original order. Any other body is the general
splice's where `control_flow` is set and `IR_INLINE_BODY` where it isn't.
Neither expands recursive or variadic calls. Either takes, of the callee's
side tables of descriptors, arguments and fixed types, the rows its nodes name
(`IrInlineBody.descriptors`, `extra`, `types`), which are what an expansion
writes: an optimized callee copied as it is (`IrInlineUnit.only`, #2541's
summaries) may hold rows no node names any more, a deleted call's, which sized
by its whole tables would have left the caller's uninitialized (#2541 step 2,
`test-ir-inline`'s stale rows).

Each eligible call receives separate `uint32_t` cost and expansion-size
columns. Its structural cost is the number of cloned instructions, including
the result `COPY` and #1282's aggregate copies, plus all copied constant,
address, vector constant, machine row and slot rows. The default
maximum is 32 cost units. This is a provisional size rule, not a measurement
of instruction bytes, latency or profitability.

A masked 16-lane unsigned AVX-512 sweep compares cost against the threshold
(#2924 deleted its scalar twin). The last batch reads and writes only active
elements. Call-order admission then enforces:

- At most 256 additional instructions per function by default.
- At most 2²² instructions across the input plus admitted growth by default.
- At most 2²⁰ items in each bounded input/output IR column or side table.
- At most 2¹⁶ functions in the unit.

Each call charges `max(expanded_size - 1, 0)`. Shrinking calls do not refund
the budget. This conservative rule makes admission deterministic without
requiring another global selection pass. Options can lower the growth and
unit limits. An input past a representation limit is an error; reaching an
admission budget retains that call with an explicit decision. A call whose
callee's constant or address rows would carry the caller's table past 2²⁰
rows is also retained, as a growth decision, rather than failing the unit. Disabled mode
still validates and clones the unit, retaining every call.

## SIMD callees and by-value vectors (#1282)

The x86 intrinsics' wrappers are SIMD functions: vectors, masks, vector
constants and machine rows, stack objects for their by-value vectors, and a
preheader of their own. The pass verifies every function with the optimizer's
SIMD-taking preparation, and an expansion appends the callee's vector constants,
machine rows and slots to the caller's, rebasing `IR_VCONST`'s index,
`IrCall.row` and `IR_STACK_ADDR`'s and `IR_LIFETIME`'s slot. A cloned row call
gets a fresh descriptor, argument slice and fixed-type slice, as the caller's
kept calls do. A callee's slots have no lifetime markers of their own in the
caller unless they had them: they live throughout it.

A call with ABI records whose records are its callee's own (each argument's
bytes or type, its result's bytes, no hidden pointer, no ignored argument) is
expanded as the convention runs it: each aggregate argument's bytes are copied
into a fresh slot of the caller (address-taken, of its size), whose address the
callee's parameter becomes, since the callee owns its copy; and an aggregate
result's bytes are copied from the address the callee returns into the call's
destination. Where a vector register holds the aggregate whole and
`IrInlineOptions.vector_copies` allows its width (bit 0 16 bytes, bit 1 32, bit
2 64: the widths whose moves the target has, `ir_typed_vector_copies`, so 16
bytes at every target, 32 with AVX and 64 with AVX-512F, #2750), a copy is one
vector load and store; otherwise 8-, 4-, 2- and 1-byte integers, each piece past
the first through an `ADDRESS` of each side. Default options copy by integers. The
copies' instructions, addresses and slots are counted in the expansion's size,
cost and growth bounds, and the result is verified as any other.

The copies are memory: SROA with #1282's options ([the field splitting
guide](ir-scalar-replacement.md)) splits every slot whose accesses are whole
vectors into vector slots, which promotion then makes values, so an inlined
wrapper's arguments, parameter objects and result leave no memory access.
Integer copies of a vector the callee reads whole overlap its vector field and
stay memory, correctly, and slowly: the callee's 16-byte load of two 8-byte
stores can't be forwarded from the store buffer. Below AVX-512 that was every
wrapper's operands until #2750 (an SSE2 loop ran 15 times slower than Tier 0's
on the 9700X, with 14 store-to-load conflicts an iteration);
`test-checker-driver`'s vector copies' fixture holds x86-64's and x86-64-v3's
frames to x86-64-v4's. `test-ir-inline` runs a by-value unit on the IR's
interpreter before and after inlining (both copy kinds), after SROA
and after promotion, which leaves only the parameter's two loads and its store;
and checks a rows fixture's columns (the interpreter has no model of x86
records). The original aggregates fixture runs its expansions with stores and
loads compared by the memory they leave, since an inlined copy reads and writes
an aggregate's bytes otherwise than the interpreted call.

## Rewrite and consumer handoff

The rewrite computes every original value's destination before emitting
instructions. Thus a loop phi can refer to a later backedge definition after
an earlier call expands. A straight line's expansions leave the caller's block
IDs and predecessor identities unchanged; contiguous block offsets reflect the
new instruction counts. A general expansion splits its call's block, and every
later block's ID moves by the blocks it adds (below).

The caller's own nodes move by a step function of the expanded sites before
them: a caller with at most `IrInlineOptions.add_sites` sites (8, #2541 step 3's
measurement) rebases its runs 16 nodes a vector by a compare and masked add a
site, one with more by gathers through its destination tables; both write the
same columns, which `test-ir-inline` compares on every unit.

Under `-g` (a caller and a callee with source sidecars and a call with an
origin), an expansion is an instance (`IrDebugInline`, #2541 step 3): its
callee's origins move past the caller's (`IrDebugInfo.origin_count`), each
copied instruction takes its callee origin there, and the instance (the
callee's symbol, its origins, the call's origin and the instance holding that
call) and the callee's own instances, re-based and nested in it, follow the
caller's. A caller's slots take no callee local. Where both sidecars have
bindings, every local of the callee is the caller's (`IrDebugInline.local`,
`local_count`, #2541): the callee's local j is the caller's `local + j`, its own
locals flagged `BUSTER_IR_DEBUG_BIND_INSTANCE` with their callee's form
(`ENTRY` or `REGIONS`), then its own instances' locals, re-based. The bindings
and regions of the locals of a form follow the caller's in the callee's order,
their entries moved into the instance's origins as its instructions' were
(`IrDebugInline.block_end` is the callee's first block's end there), their
values and anchors their copies (a parameter's initial binding is its
argument's value; an assignment whose value has no copy has no value), and a
region's block the one its callee block became (a general expansion's each its
own, a straight line's the block it joined). A local of no form (escaped,
volatile, not a scalar) keeps no binding, as it has none in its own function's
proof. `ir_verify` checks that the instances' locals are the function's last,
in order, flagged; that their bindings follow the function's others, by
instance and each as the function's own are ordered; and that an assignment or
region is within its instance's origins, an `ENTRY` local's assignment before
its first block's end. `test-ir-inline` checks an unassigned parameter's
binding, an assigned one's assignment at the instance's origin, a formless
one's absence, and those two bounds' failures.

The four byte columns and three operand columns retain their shared IR
meanings. Constant/address rows from each expanded body are appended with
rebased indices. Existing caller slots and signature rows are copied, and so
are its labels (each at its block's first part), its ABI records and its incoming
frame. Every remaining call occurrence receives a fresh descriptor, argument
slice and fixed-type slice, with its index into the ABI records, and an
aggregate result's destination (operand `c`) remapped like any value. Phi
slices remap value IDs and name each predecessor's last part. Switch slices
preserve caller constant IDs and go to each target's first part.
Rebuilding each occurrence matters because valid source `extra` slices can
overlap while serving different roles.

`IrInlineResult.functions` has the same function order as the input. Consumers
can use it with the original symbol/flag arrays to construct the next unit
view. Rebuild CFG, use, dominance and later machine analyses from these new
bodies; input instruction IDs are invalid for rewritten bodies. The pass
verifies each output with the same reachable-SSA contract as its input and
preserves valid unreachable regions. Entry phis lack an initial-value
contract and are rejected by the shared optimizer preparation helper.

The result also retains an audit CSR indexed by original function:
`call_offsets`, `call_nodes`, `callees`, `costs`, `expanded_sizes` and
`decisions`. Call-node IDs belong to the original bodies. A missing callee
is `UINT32_MAX`; ineligible calls generally retain unknown cost
`UINT32_MAX`. Decisions are authoritative and distinguish disabled,
indirect, unknown symbol, external, noinline, variadic, another signature
than the callee's (`IR_INLINE_SIGNATURE`), recursive, ABI records
(`IR_INLINE_ABI`), unsupported body, cost threshold and growth budget cases.
`components` and `recursive` describe the original graph. Counts report
input/output instructions and selected original call sites.

`retained_bytes` is the exact output-arena length increase. `scratch_bytes`
is the greatest retained scratch length observed at this pass's phase
boundaries; it does not account for temporary peaks released inside shared
verification helpers or transient use of the output tail by those helpers.

The handoff is columnar and directly consumable by the existing IR passes.
The graph protocol and growth admission are scalar. The cost-threshold sweep,
the caller's runs and the splice of a callee with control flow are AVX-512
alone (below).
Target measurements and further work on column rebasing are required before
claiming the complete data-parallel or throughput acceptance of #139.

## Callees with control flow (#2541)

With `IrInlineOptions.control_flow` (off by default; `--tier1` sets it for all
its callees), a callee that isn't one straight line is a candidate
whatever its control flow: blocks, phis, `br`, `cbr`, `switch`, several
returns or none, `unreachable`, and calls of its own, direct, indirect, row,
body or with ABI records. It is refused (`IR_INLINE_BODY`) with labels, as a
variadic definition, or with the dynamic stack's operations (`alloca`,
`stack_save`, `stack_restore`), whose frame is its own. Each function's shape as
a candidate (`IrInlineBody`: straight line or general, its returns, its
parameters and whether they begin it, its unmarked slots and its rebuilt slices'
sizes) is computed once, from its final body, before its callers are processed.

The expansion of a call (`ir_inline_expand_general`) is laid out in three parts:

- **The head**, in the call's block: each aggregate argument's copy into a
  fresh slot (#1282's), each callee slot without lifetime markers of its own
  started (`IR_LIFETIME ... start`), then a `br` to the callee's entry, which
  ends the caller's block there.
- **The callee's blocks**, in their order: its nodes but its parameters, which
  become the arguments; values rebased to their new places, blocks to the
  expansion's, constant, vector, address, slot, row and asm-body rows to where
  they were appended, its calls with fresh descriptors and its ABI records
  appended to the caller's (each one's arguments' rows rebased). Each `ret`
  becomes a `br` to the continuation.
- **The continuation**, a new block: the result first (a phi of the returned
  values where the callee returns in two places or more, a `COPY` of the one,
  an `undef` where it never returns; for an aggregate returned in registers,
  of the returned addresses, whose bytes are then copied into the call's
  destination), then the lifetime ends of the slots the head started, after
  that copy, since a callee returns its own object's address; then the rest of
  the caller's block.

A caller block that holds K general expansions becomes K + 1 parts and the
callees' blocks: branches and switch targets into it go to its first part,
labels name its first part, and its successors' phis name its last part as
their predecessor. A debug region of a split block has no single block any
more and becomes unavailable; regions of other blocks follow their new IDs.

An asm body's scalar result projections (#2144, `IR_ASM_RESULT`) must stay in
the producer call's block. A general expansion between the producer and any
of its projections is therefore refused as `IR_INLINE_BODY`; calls before or
after that interval and straight-line expansions remain eligible. A backwards
64-node opcode scan finds the projection intervals and checks all call sites
once, reusing the decision sweep's temporary bytes. Projection parents remap
through the ordinary SSA operand table when another expansion moves them.

The callee's columns are rewritten 16 nodes a vector (`ir_inline_splice`),
whatever its shape. The four byte columns are copied, and each operand column's
kinds are looked up by opcode (`ir_lookup_bytes` over tables built from the IR's
own operand tables: a value, an optional value, a block, or a constant, vector,
slot or address row). Each kind but a value adds its base by a permute of the
bases' row. A value from the callee's last parameter on moves by the run's
shift. A value before that is a parameter, which becomes its argument, or a node
among the parameters: the table of the callee's values as the caller's has both,
its first 16 entries by a permute and the rest by a gather. The batches that
begin before the last parameter are packed (the kept lanes compressed in
registers, stored at a running position); a callee whose parameters begin it has
none, since the splice starts past them, and from the last parameter on a batch
is stored whole at its own place. Phis', switches' and calls' slices and the
returns are then rebuilt in node order (`ir_inline_rebuild`).

Until #3449 only a callee whose parameters began its body, 16 at most, was
spliced this way, and any other went a node at a time
(`ir_inline_splice_scalar`): 9.4% of the general expansions of sqlite3.c, Lua
and musl at Tier 1 (917 of 9,736, 18% of their rows). On the 9700X the splice
of those takes 0.20 to 0.45 of the ticks it took, by the callee's size (34.4
ticks a row became 7.6). The others' is at parity under 64 nodes (0.990 to
1.006 in two runs, where two builds of one source differ by more) and 1 to 3%
faster from 64 up, and over every expansion the splice takes 0.93 of the ticks
under 16 nodes, 0.24 from 512 on and 0.60 in all
([record](https://github.com/buster14a/buster-performance/tree/71904a188/docs/measurements/inliner-splice-3449-2026-12-06)).
The batches are in two loops so that the second, which every callee ends in,
is the loop it was: one loop that packed every batch cost that route 3 to 9%.
Until #2924 a scalar twin spliced every callee a node at a time; `test-ir-inline`
folds every unit's result into a digest frozen where the two agreed, and the
digest of #3449's fixtures is the one the node-at-a-time splice gave them.

The interpreter's tests cover it ("Validation", below), and the Tier 1 driver's
`test-checker-driver` fixture builds always_inline helpers with two returns, a
loop, a switch, a vector by value chosen by a branch, a local array in a loop
and nested calls, by each path, with `--verify`.

## Validation and remaining acceptance

`run_ir_optimize_inline_tests(argc, argv)` takes arguments after the command
name and currently accepts none. `./build/compiler test-ir-inline` runs it,
and the 9700X job's test step runs that command with the other optimizer tests.

Local optimized runs pass **106,931 checks**, including **14,288 independent
interpreter executions** (94,759 and 6,432 before #2541's fixtures; 59,741
checks, with ASan/UBSan too, before the side-table growth case below).
The interpreter executes calls using an explicit frame stack, and a call with
ABI records by its records: an aggregate argument's bytes (which its callees
only read), and an aggregate result's bytes, which a stub writes where `c`
points, a callee of the unit returns the address of (`IrFunction.result_size`),
or takes `c` for, as its hidden pointer. Tests cover nested arithmetic through
I128, all typed identity returns through F80 and pointers, empty void calls,
caller diamonds/switches/loop phis, overlapping side-table roles, retained
calls, volatile effects and fault order. A caller
keeps three calls with ABI records (#783) between two expanded ones, which
renumber every later value: to a callee that returns 12 bytes in registers and
takes a 16-byte aggregate, to one that returns 24 bytes through a hidden
pointer and takes the first's result, and to a stub, which takes the second's.
Each destination must follow the renumbering, the records must stay the
caller's and the callees', and the unit must run as it did. Dropping the
destination's remap, either table's copy, or the rule that keeps these calls
apart from the signature check (which kept the call as another signature)
each fails the test. A variadic call of the registers callee, which isn't
variadic, stays a call by its signature, and the caller's other calls are taken
as before. The decision tests add four calls whose signatures aren't their
callees' prototypes' (#2721): an unprototyped call of the callee's own
argument, which is taken; a variadic callee's call with an argument past its
parameter; an unprototyped call with one; and a call through a declaration of
another type, each kept, its caller as it was. Separate transitive-closure tests check 64 call graphs,
while guarded pages cover
empty and partial unsigned cost batches through 65 entries. Disabled mode,
exact thresholds, growth budgets (32,769 calls whose constant rows would
pass 2²⁰ among them), malformed metadata and many arena-failure
capacities exercise explicit decisions and transactional rollback. Every
retained body and audit column goes into the digest (above), and the caller's
two run forms must match in each.

#2541's fixtures (`ir_optimize_inline_cfg_test.c`) generate units from text
templates with random constants, at `i32` and `i64`: nine callees (a diamond,
two returns, a loop whose header's phis name its latch's values, a switch whose
targets each return, calls of an external function and of a straight-line
leaf, slots with and without lifetime markers, an unreachable path, parameters
that don't begin the body, and stores to memory through an address row) into
six callers (from the entry, from a loop's latch, twice from a phi's block,
before a branch whose successor's phi names the call's block, beside a guarded
call of a callee that never returns, and from a switch's targets). Each callee
also runs with a constant ahead of its parameters, so that its first batch is
packed (#2924). Wide callees run from a caller of their own
(`ir_inline_test_general_wide`, #3449): diamonds of 16, 17 and 40 parameters
that begin the body, and callees whose parameters are spread through it between
steps that each read an earlier parameter: one parameter first and 32 more, a
constant first and a parameter every fourth node or every thirteenth (the last
past node 64), parameters alone in nodes 16 to 32, and parameters in a second
block that begins before or after node 64. Their indices run forwards or
backwards, and no two can change places without changing the result. Each unit is
inlined without `control_flow` (every such call `IR_INLINE_BODY`) and with it
(every call expanded but the external one's), and runs on the shared IR
interpreter before inlining, after it, and after SROA and promotion of the
caller, 24 argument pairs each, with memory compared (a run is bounded at 2²⁰
steps, so that a wrong branch that loops fails at once). A by-value callee whose
two returns give the addresses of two objects of its own runs the same way with
vector and integer copies, and its continuation's lifetime ends must follow the
loads that copy the result out of those objects, which the interpreter, giving
each slot bytes of its own, can't see. Each of ten mutants of the splice failed
the suite when #2541 landed: one return's phi operand, a callee phi's block base, the caller's
predecessor remap, a switch case's constant rebase, a parameter's binding, the
vector path's value shift and one entry of its kind tables, the node-at-a-time
splice's `cbr` block base, the lifetime ends before the result's copy, and a caller
branch's remap. #3449's 27 mutants of the one splice fail it too: each column's
packing, the stored mask and the running position, the table's permute and
gather bounds, the blocks' offsets among the parameters and past them, a rebuilt
node's place, and the cursor's end (the record's `mutants/`).

The per-callee limits and the caller-only rewrite (`IrInlineUnit.limits` and
`only`, #2541 step 1) have a fixture of their own: a caller of three callees,
one under its limit, one past it (`IR_INLINE_COST`), and one that calls the
second, rewritten alone. The two others' output functions must be their input
descriptors, their calls `IR_INLINE_DISABLED`, two of the caller's calls kept,
and the unit must run on the interpreter as before (16 argument pairs); a
limits column in the output arena's tail and an `only` past the unit's count
are refused.

## Reach in `--tier1`

`--tier1` compiles each function alone, so it doesn't run this pass. In #1189's
measurement, clang -O2 makes 25.62 M of the 70.29 M calls that `--tier1`'s
speedtest1 makes into its own code, and 54.20 M of Lua 5.4.8's 91.79 M. The
calls into Tier 1's PLT stubs, the C library's, are left out (7.33 M and
14.21 M): clang's executables make them without stubs. speedtest1's include
1.37 M calls into the unit's atomic load and store helpers, which clang expands
in place; the other 68.92 M go to its functions.

The calls clang doesn't make, a callee's calls by Tier 1 less its calls by
clang, are 44.67 M and 37.60 M. Their callees' instructions in Tier 1 are
estimated at 1,121 M and 960 M: each callee's instructions times the share of
its calls clang doesn't make. A count difference alone doesn't show inlining.
Clang's inlining remarks (`-Rpass=inline`) do, from a rebuild that is byte for
byte the measured executable (the record's `scripts/inlining.sh`):
- **speedtest1:** 43.29 M of the 44.67 M calls go to callees it inlined at one
  call site or more, 1.37 M to the atomic helpers and 0.01 M to callees without
  a remark.
- **Lua:** all but 974 of the 37.60 M go to callees it inlined (`singlestep`,
  `luaS_newlstr` and the start-up code take the 974).

The match is by callee, not by call site.

The callees this scope takes (single-block leaves without stack objects) receive
9.56 M of the 68.92 M calls into speedtest1's functions (13.9%), and 1.86 M of
the 91.79 M into Lua's (2.0%), at 2 to 13 instructions a call. The atomic
helpers are left out of these, as no function of the IR. The hottest callees
clang inlines have several blocks: `index2value`, `luaV_mod`, `prepCallInfo`,
`yy_find_shift_action`, `sqlite3BtreeCursorHasMoved`. A unit-level stage before
the lanes pays only once the scope takes callees with control flow and stack
objects.

[The unit inlining design](tier1-unit-inlining.md) (#2541) is the design for
that scope: callees with control flow and calls of their own, expanded from
summaries built once a unit between the emission's halves, with what a
prototype of the block-level splice measured on the 9700X.

These are local correctness diagnostics. Full source-corpus coverage,
independent native before/after comparisons, translation-unit driver
integration, compile-time and generated-code measurements on the locked
9700X, and profitable default threshold selection remain pending. No target
measurement or end-to-end speedup is claimed by this component.
