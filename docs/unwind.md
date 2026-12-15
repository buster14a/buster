# Native unwind information

`unwind_tier0.c` derives call-frame transitions from successful Tier0 instruction
records after branch sizing, and `unwind_frame.c` reads them from the frame a
`Tier0Code` published (`unwind_tier0_frame`, #395; outside Tier 0's files since
#5003, as the assembly templates' and the builtins' helpers' frames are read the
same way). `unwind.c` turns those descriptors into native
`.eh_frame` contributions. The C driver writes them for every function it
compiles, as clang has unwind tables ("The C driver's unwind tables" below); the
analyzer stays an opt-in consumer, which recovers no source rows. The companion
[debug emitter](debug.md) gives the source rows.

## Producer contract

Initialize the encoder, semantics, Tier0 and unwind tables once before concurrent
use. Pass a valid baseline `Tier0Code`, the `count` final offsets from successful
branch sizing, and the sized byte length. Freeze those records through encoding.
The offsets have no trailing sentinel. The consumer does not decode bytes,
remeasure lengths, or independently verify branch displacements and symbolic
references supplied by the producer.

`unwind_tier0` writes one `UnwindFunction`, only on
success. It resolves the records' effects in batches (`x86_instructions_effects`);
its scalar twin, which resolved them a record at a time, took 1.11 to 2.54 times
its ticks at every size on the 9700X and went (#2924, [the gate](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/scalar-paths-removal-2924-2026-11-17/c-tier0-gate)). They recognize an ordered subset of pushes of RBX, RBP, R12–R15, an
optional fixed positive stack allocation, and the matching final release,
reverse pops and return. The body must keep that frame. Every direct branch must
appear exactly once in the ordered branch columns, and its target must be in the
body or at the beginning of the common epilogue. Branches into a partially
restored frame, unlisted branches, extra returns and unsupported control flow
are refused. Early source returns are supported through Tier0's jumps to its
common epilogue. A frameless function (no push or allocation) may end in a
`ud2` rather than the return: the terminal builtins' helper
(`c_builtin_terminal_helpers.c`, `__builtin_trap()`'s and
`__builtin_unreachable()`'s, #523) is a `ud2` alone, whose descriptor has no
transitions, its CFA RSP + 8 throughout. A `ud2` anywhere else is refused.

The vector path resolves body effects eight records at a time, with a scalar
twin. It rejects unknown effects, body writes to RSP or unsaved nonvolatile
registers, and implicit stack operations except the producer's calls: its marked
direct call and its indirect one through r11. Calls use the normal
returning SysV convention; their fallthrough frame is unchanged. Explicit
RSP-relative stores must have a known fixed interval outside the saved-register
and return-address slots. Compiler-private slots must also remain intact
through ordinary pointer stores and callees. This is a contract for valid
generated code, not a proof of arbitrary memory aliases or a
validator for hostile machine instructions. Raw process entry, special calling
conventions, inline assembly and post-sizing transformations are outside it.

The descriptor's `saved` bits follow RBX, RBP, R12, R13, R14, R15. Its at most 14
offsets are instruction-end PCs: pushes, optional allocation, optional release,
then reverse pops. Unused offsets and `reserved` are zero. `unwind_check` is a
separate diagnostic boundary. The trusted writer does not repeat that proof;
it checks representability and output capacity before stores.

A function with a frame pointer (`UnwindFunction.pointer`) pushes RBP and points
it at the push first, then pushes an ordered subset of the other five (`saved`
without RBP's bit); its reservation, and whatever its body allocates on the stack
as it runs (a variable-length array's storage), are below the pushes, so its CFA
is RBP + 16 from the mov until RBP's pop, wherever RSP goes, and `frame_size` is
0. Its 2n + 3 offsets are RBP's push, the mov, the other pushes, the other pops
and RBP's pop: the release before the pops (`lea rsp, [rbp - 8n]`, or
`mov rsp, rbp` without other pushes) moves no CFA and has none. A realigned frame
(an object, or a call's outgoing area, aligned past 16 bytes: the Tier 0 guide's
"Realigned frames") is a frame pointer's: its `and rsp, -alignment` after the
reservation, and its base's `mov r15, rsp` after that (r15 among the pushes), are
part of the reservation and have no offsets either.

### The published frame

`unwind_tier0_frame(code, offsets, size, output)` takes the frame Tier 0
published with its code (`Tier0Code.frame_saved`, `frame_size`, `frame_pointer`,
`frame_alignment_log2` and `frame_base`: what `tier0_emit_prologue` pushed,
reserved and realigned) instead of proving one. A published alignment past 16
bytes must have a frame pointer and fit the `and`'s immediate, and a base needs
r15 among the pushes. Tier 0's prologue is the code's first records and its epilogue's
release, pops and ret its last, so each transition is the end of a record the
frame names by its index: the reader checks that each of those records is the
instruction it must be (and that the last is the ret, or a frameless function's
`ud2`) and takes each end from
the final offsets, with no pass over the body. It takes the producer's word that
the body keeps the frame, which `unwind_tier0` proves for the fixed frames it
takes: the tests compare the two on every function both take
(`unwind_tier0_test_generated`), check every frame pointer's body against the
semantics tables' effects (no write to RBP), and run both kinds under GDB.
Its work is constant per function and scalar: there is no column of many items to
take in lanes. It refuses a frame its records aren't (`UNSUPPORTED`), invalid
inputs (`INVALID`) and sizes past the format's (`LIMIT`), each leaving the
descriptor alone.

A preserving frame (#147, `Tier0Code.frame_preserved`, the Tier 0 guide's
"Preserving frames") has a frame pointer. It pushes caller-saved registers
after the callee-saved ones, then reserves a block below them and stores its
vector and mask registers there. The release steps over the block and the
caller-saved registers are popped first. The reader checks each push, the
block's sub, and each pop in place. It also compares each store and load
whole with the emitter's record (`tier0_preserve_move`), so that a masked,
partial move isn't described as a save. None is a transition, since rbp holds
the CFA.

The emission gives every kept register a rule at every boundary
(`emitted_tier0_preserve_rows`): `same_value` from the entry, its slot after
its save, and `same_value` after its reload. The row checker admits DWARF's
vector and mask registers (17 to 32, 67 to 82, 118 to 125) for slots and
caller's values, never `DW_CFA_restore` or another register's. The verifier
proves their rules by their whole, undecorated stores and loads
(`emitted_verify_saved_vectors`).
Such a frame has no tail calls and no `eh_return`.

An interrupt service routine's frame (`Tier0Code.frame_interrupt`, the Tier 0
guide's "Interrupt service routines") is a preserving frame whose epilogue
ends in `iretq`, after an add over the error code where there is one. With an
error code, its CFA is 8 bytes further up than a call's frame's
(`emitted_tier0_interrupt_rows`): the processor's frame holds the interrupted
rip, the routine's return address, above the error code. The verifier starts
such a frame with rsp 16 below the CFA (`EmittedCode.entry_error_code`).

### Tail calls (#147)

A function with tail calls (clang's `musttail`, the Tier 0 guide's "Tail calls")
releases its frame before each tail call's jump as its epilogue does before its
ret, somewhere in its body, after which the body's frame holds again.
`UnwindFunction.tails` gives, for each of its `tail_count` tail calls in order,
the instruction-end PCs of its teardown's transitions (without a frame pointer
the release, when `frame_size` isn't 0, and each pop; with one each pop and
rbp's) and of its jump: `unwind_tail_events` of them each, all after the
prologue's last transition and before the epilogue's first, which
`unwind_check` checks. Their CFI remembers the body's rules before the teardown
(`DW_CFA_remember_state`), follows the teardown as the epilogue's does, and
restores the rules after the jump (`DW_CFA_restore_state`), where the body's
code goes on. The writer takes a function with tail calls in parts
(`unwind_function_parts`): its template's bytes through the prologue, its tail
calls' CFI from their own templates, as many tail calls a step as sixteen events
and 64 bytes hold (`unwind_tails_vector`), and the template's epilogue.

`unwind_tier0_frame_tails` reads them from Tier 0's published frame and its
`Tier0Code.tail_records`: each teardown's records are checked as the epilogue's
are, and each jump must be a direct `jmp` or one through r11, or a `ret`. Their
ends go into a column of `unwind_tier0_tail_room`'s room, which the C driver's
emission takes from the lane's scratch for a function with tail calls. Without
that column, such a function is `UNWIND_ERROR_INVALID`; `unwind_tier0_frame` is
the reader of a function without tail calls.

### Early returns and open frames (#177)

An early return's teardown and `ret` are a tail's: the same release and pops,
after which the body's rules hold again. A function whose code doesn't end in
its last epilogue's `ret` (a loop's latch last, a call that doesn't return, a
trap) is open: `UnwindFunction.open`, whose events are the prologue's alone
(`n + 1` or `n`, and with a frame pointer `n + 2`), whose CFI has no epilogue at
its end, and every one of whose returns is a tail. `unwind_tier0_frame_tails`
refuses an open frame whose last record is a `ret`, which would be an epilogue
read as the body's. A frameless function's open description is the closed one
(no transitions either way), one template's bytes; any other open function is
written in parts as a function with tail calls is, with no epilogue after them.
Tier 1's code no longer publishes its frame as Tier
0's: its frame emitter's own events say the same ("Row programs (#1056)" below).

### Row programs (#1056)

The C driver's emission reads every function's frame as frame events at record
boundaries (`EmittedCode`, [the emission metadata guide](emission-metadata.md)),
but a Tier 0 frame of the fixed shape alone ("A fixed frame from Tier 0's frame"
below): Tier 0's, which its adapter derives from the published frame through
`unwind_tier0_frame_tails` (its transitions at their records' boundaries when
given no final offsets), and Tier 1's, its frame emitter's own. After branch
sizing they resolve into rows (`EmissionFrameRow`: an offset and a rule change)
and lower to a descriptor (`unwind_rows_function`): the fixed shape where the
rows are exactly one's (`unwind_function_rows` of it: pushes, one allocation,
its release and pops), which the vector writer takes, and otherwise a row
program (`UnwindFunction.open == BUSTER_UNWIND_ROWS`, its rows in `rows`). The
row writer packs CFI opcodes with their LEB operands and stores instructions in
order (`unwind_rows`). For any fixed shape's rows (a frame pointer's, tail
calls', open ones) a row program is the fixed writer's bytes, which
`test-emitted-code` checks for every descriptor `test-unwind` writes and
`test-unwind` for 6,272 shapes written in parts; so the driver's tables are the
same bytes as before. A shape the fixed descriptor can't express, a probe loop's
CFA in r11 between the loop's bound and its exit, is a row program only: Tier
1's probed frames', and Tier 0's under `-fstack-clash-protection` without a
frame pointer (#177), whose fixed reader checks the probed records and whose
emission adds the loop's two rows (`emitted_tier0_probe_rows`).
`unwind_rows_check` refuses rows the writer can't encode (a saved register's
offset that isn't a multiple of the data alignment, a negative CFA offset, rsp's
or the return address's own rule, states remembered deeper than 16), and
`unwind_rows_canonical` drops rows at a function's end (a closed frame's last
epilogue's restored state, with its remembering). Rows carry signed 64-bit
values (#1149), including CFA offsets past `INT32_MAX` for every supported imm32
allocation plus the pushes and return address. Those fixed shapes retain the
fixed writer's bytes and vector lowering; larger row-only offsets use 64-bit LEB
operands and cannot narrow into a fixed allocation.

### A fixed frame from Tier 0's frame (#2874)

A Tier 0 frame that is pushes, a reservation, a frame pointer and a
realignment, and nothing the adapter adds rows to that shape for (a probed
reservation's loop, preserved registers or tail calls, `emitted_tier0_frame_direct`),
has no frame events: its rows would be the fixed descriptor's exactly. The
emission makes that descriptor after branch sizing from the published frame at
the final offsets (`EmittedCode.frame_direct`, `unwind_tier0_frame_tails` with
the offsets, which checks each prologue and epilogue record as it does where it
makes the events), with no events made, resolved or lowered. With `--verify`,
where Tier 0's fixed-frame analyzer (`unwind_tier0`, which reads the records
alone) takes the function, its CFI must be the same, as for any Tier 0 frame;
there are no events for the frame verifier to prove. All of `sqlite3.c`'s
2,602 functions take it, and their objects are the same bytes; the [emission
metadata guide](emission-metadata.md)'s "Cost and what remains" has what it
saves.

## Format and linker handoff

Every function gets an original eight-byte-aligned CIE/FDE pair. The CIE uses
version 1, `zR`, code alignment 1, data alignment −8, RIP as the return register,
and PC-relative signed four-byte initial addresses. The function range is
absolute. These fields follow the
[LSB exception-frame format](https://refspecs.linuxfoundation.org/LSB_5.0.0/LSB-Core-generic/LSB-Core-generic/ehframechpt.html).

The initial row defines CFA = RSP + 8, return address at CFA − 8, and explicit
same-value rules for the six nonvolatile registers. Every transition follows
its machine instruction. Pops restore the CIE's initial rule; this matters
because `DW_CFA_restore` restores that rule, not necessarily a register's prior
stack location. CFA offsets, advances and register rules follow
[DWARF 5, section 6.4](https://dwarfstd.org/doc/DWARF5.pdf).

Each PC advance uses the shortest encoding of its delta (#1377). With the
CIE's code alignment of 1, the delta is the number of bytes between successive
transition PCs:

| Delta | Instruction | Total bytes |
|---|---|---:|
| Below 64 | `DW_CFA_advance_loc`, delta in the opcode | 1 |
| 64–255 | `DW_CFA_advance_loc1` | 2 |
| 256–65,535 | `DW_CFA_advance_loc2` | 3 |
| 65,536 and above | `DW_CFA_advance_loc4` | 5 |

Fixed descriptions, frame pointers, open frames, tail teardowns and row
programs use the same encoding rule. A row at the current PC adds no advance;
remembering a state still takes none. Only the representation changes: each
rule takes effect at the same instruction boundary as before.

`unwind_write(functions, count, output)` fills caller-owned byte and
location slices. A capacity result reports the required byte size while
preserving both slices. Other errors preserve the output descriptor too. Inputs
and the two output slices must be disjoint. Empty input needs no storage.
Function sizes and frame allocations are limited to `INT32_MAX`; the complete
batch must fit `UINT32_MAX` bytes.

`output.locations[i]` names the zero initial-address field for function `i`.
Attach a Link PC32 fixup there, targeting that function's symbol with addend 0.
The corresponding pair begins 48 bytes before the location and ends at the
next pair, or `output.size` for the final pair. Use a separate EH_FRAME atom per
pair, aligned to eight bytes, so function ownership and section GC stay
explicit and the executable writer's bounded CIE walk stays small. No final
terminator is emitted. Late layout resolves these fixups and builds the existing
native unwind index; the emitter does not need final text addresses.

With `output.shared` (#395), the batch is one CIE and the FDEs after it, each
pointing back to it, as a compiler's `.eh_frame` is: the CIE first, each FDE 8
bytes before its location, to the next FDE or `output.size`. Keep the whole batch
as one EH_FRAME atom: an object's `.eh_frame` holds its atoms as one section,
which a linker's CIE walk would otherwise count by the function (the executable
writer's indexes at most eight CIEs per atom, and `link-foreign` refused the
pairs of more functions), and an executable's index takes one CIE and its FDEs
in its vector path. A shared batch is the pairs' less 40 bytes per function but
the first.

The writer classifies eight descriptors, forms CFA LEB bytes and expands original
templates of FDEs with byte permutations (the CIE's bytes are `unwind_cie`'s,
which every path copies). Its 448 shapes cover 64 save masks and no allocation
or one of five CFA LEB widths, and a frame pointer's 64 by its other saves. The
advance opcodes, deltas, FDE length, CIE pointer, function range and CFA bytes
fill the templates' holes. Register compaction removes unused delta operand
bytes from each expanded chunk before a bounded store; only the compact record
receives its final eight-byte alignment padding. The CIE is copied before each
FDE, or once for a shared batch.

A function with tail calls or an open frame is written in parts
(`unwind_function_parts`, #3454): its template's bytes through the prologue
(`unwind_prologues`), then its tail calls', then the template's epilogue unless
the function is open, each compacted after the one before. A tail call's CFI
has its own templates, 192 of them by the function's saves and whether it
allocates or has a frame pointer (`unwind_tail_shape`), each holding as many
tail calls one after another as sixteen events and 64 bytes do: a step loads
their events' ends, subtracts each one's predecessor in the register, and fills,
compacts and stores them as one template's chunk is. A frameless function's
template is its 17-byte header alone, with no advances to compact: it is stored
from its CIE pointer and range in one masked store, without the template's
holes, and its tail calls follow (#4334). Until 2026-12-06 an exact
writer appended those functions' instructions one by one in their lanes
(`unwind_fixed_scalar`, `unwind_tails_scalar`); "Checks and measurements" has
its gate.

The capacity pass computes each FDE's compact size from its transition deltas
before any output store. The emission pass recomputes the fixed lanes' bounded
batch sizes and places consecutive FDEs from them, so every published
relocation and backward CIE pointer uses the compact layout; a function in
parts and a row program are sized once, in the capacity pass: their writers
return the bytes they wrote, and a part's FDE stores its length last (#4334).
A function in parts has its
template's sizes (`unwind_prologues`, `unwind_ends`) and its tail calls'
segments less the operand bytes its deltas don't need, counted sixteen deltas
a comparison (`unwind_parts_bytes`). General row programs keep the row writer
in their lanes; its size calculation is its emission without the stores.
A closed fixed-shape FDE occupies 24–144 bytes, and a pair 40 more, with the
actual size determined by its PC deltas and CFA operand width. Initialization
tables are shared and immutable afterward. Compaction needs no input or output
padding and adds no persistent per-function metadata; its scratch is bounded
by a batch.

## The C driver's unwind tables

The C driver (`run_check_command`) writes unwind tables when clang's driver would
have them (`predefines_unwind_tables`, the rule `__GCC_HAVE_DWARF2_CFI_ASM`
follows): asynchronous ones by default, unless `-ffreestanding`, the last of
`-fasynchronous-unwind-tables` and `-fno-asynchronous-unwind-tables` saying
otherwise; synchronous ones with `-funwind-tables`; and with `-fexceptions`, `-g`
or `-gmodules`. Where clang's tables would be off, the driver's are a superset of
clang's call frame information: with debug information alone, clang writes it to
`.debug_frame`, which only debuggers read, and the driver to `.eh_frame`, which
debuggers read too, and so does the runtime's unwinder (`backtrace()`, a C++
exception or a thread's cancellation passing through the function); with
`-fexceptions` alone, clang gives an FDE only to a function that may unwind (one
that calls), and the driver to every function.

`check_program_emit` (with `unwind`) resolves each function's frame events
after branch sizing, or describes a fixed Tier 0 frame from the frame ("Row
programs" and "A fixed frame from Tier 0's frame" above), its bodies' then its helpers' (a
frame its producer couldn't describe is an internal compiler error, and with
`--verify` so are events its records don't establish, `emitted_verify_frames`), and after the last function writes their
FDEs with one shared CIE into one EH_FRAME atom, each FDE's initial location a
PC32 fixup to its function's symbol. An executable's writer indexes them in
`.eh_frame_hdr` with the C runtime's; `-c`'s object has them as its `.eh_frame`,
with a relocation per function.

### Landing pads (#4701)

Under `-fexceptions`, a function with `cleanup` variables gets landing pads
in the full pipeline (Tier 0; Tier 1 leaves it, and neither inliner splices
it or into it): the lowering writes one pad per set of cleanups live at its
calls after its body's entries, each saving the exception object the
personality leaves in rax (`FRAME_ADDRESS` of value 1), running its set
innermost-first, and calling `_Unwind_Resume` with it; an abort pad follows
for an exception raised in a pad's own cleanup call. The emission resolves
the pads' entry ranges to bytes and writes a second, augmented batch in the
same EH_FRAME atom (`zPLR` CIE, `__gcc_personality_v0` indirect through a
`DW.ref.__gcc_personality_v0` slot, FDE augmentation an LSDA pointer): one
LSDA per such function in `.gcc_except_table` (an omitted LPStart, call
sites in ULEB128, one cleanup action record a pad, no catch types), its
ranges the body's call sites by live set and its pads' cleanup calls to the
abort pad. Functions without pads keep the plain batch's bytes. Only with
`-fexceptions`, which also requests the tables above; the tape path leaves
such a unit.

`test-check-debug --cross-check` (`c_check_unwind_test.c`) runs a fixture whose
function counts the frames above it with glibc's `backtrace()`, from `main`,
from a function with a variable-length array that each of a computed goto's
labels calls, from one with values live across the call (called with a
positive and a negative argument, so that both arms of its last `?:` run), and
from one of 128-bit integers (Tier 0's `I128` and `U128`, in their frame slots,
four of them live across the call, its division and remainder libgcc's calls),
from one with an array aligned to 64 (a realigned frame) and from one with an
array aligned to 4096 and a variable-length array (a realigned frame with a
base, r15):
by default and with `-funwind-tables` or `-g` after
`-fno-asynchronous-unwind-tables`, the unwinder walks through every function to
libc's start (by each path, the same bytes); with
`-fno-asynchronous-unwind-tables` alone, it stops at the first. The object has
one CIE and an FDE per function, each relocated, and walks alike linked by GNU
ld, lld and `link-foreign`; without tables, it has no `.eh_frame`. The options'
rule is checked on objects against clang's of the same fixture with the same
options (those, `-ffreestanding` and `-fasynchronous-unwind-tables` after it,
`-fexceptions`, each order of `-fasynchronous-unwind-tables` and
`-fno-asynchronous-unwind-tables`, and `-fno-unwind-tables` after
`-funwind-tables` with the asynchronous tables on and off): clang's object has
an FDE per function exactly where ours has, in `.debug_frame` for `-g` alone.
Every function of the fixture calls, so `-fexceptions`'s FDEs are every
function's in clang's object too. GDB's backtrace at every instruction each
function runs, stepping over calls through as many of its calls as its paths
need, gives the function and its callers, and the steps must reach every
instruction of GDB's disassembly of the function.

A second fixture calls `__builtin_trap()` and `__builtin_unreachable()`
(#523), whose calls reach the terminal helper, a `ud2` with an FDE of no
transitions: its `SIGILL` handler counts its frames with `backtrace()`, which
from the trap's address (a signal frame's, through libc's trampoline) must walk
through the helper and its caller to `main`, by each path into the same bytes
and from its object linked by GNU ld; without unwind tables, the trap still
reaches the handler.

A third, compiled by `--tier1 --verify` (#177), has every function but `main`
by Tier 1: a frame of spill slots alone, one with pushes, two returns each after
its own epilogue, an open frame whose loop's latch comes last, a realigned frame,
the same open and with two returns, and a leaf whose spills are in the red zone,
whose shapes `--tier1-report`'s counts must show, and each function's FDE as
`readelf -wF` interprets it: a row with the CFA rsp+8 at each return's `ret`,
a last row with another CFA exactly for the open frames, the CFA rbp's exactly
for the realigned ones, and the leaf's one row. By each path (whose frames may
be colored apart, so not the same bytes), by `--lanes 1` and 8 into the vector
path's bytes, and from its object linked by GNU ld and lld, `backtrace()` walks
through every frame to `main`, and without unwind tables stops at the first;
GDB's backtrace at every instruction of each of the nine, without `-g`, gives
the function and `main`.

## Checks and measurements

`test-unwind` checks the emitters' bytes against frozen digests (the exact
writer's, which wrote them until #3454), an independent CFI interpreter,
all 64 save masks across CFA LEB boundaries and the 32 a frame pointer leaves,
as pairs and with one CIE, capacity refusal, signed limits, each rule a frame
pointer's descriptor must keep, and protected descriptor/byte/location tails
from zero through 65 functions, a frame pointer's every third, a tail call's
every fifth and an open function's every seventh; and open descriptions of every
save mask, with and without a frame pointer, with no returns to three, and their
descriptors' rules (#177); and each of 6,272 shapes written in parts (64 save
masks with no allocation, one of 16 bytes and one of 4,096, and a frame
pointer's 32; closed and open; with none to 28 tail calls, which cross the tail
templates' steps)
against the row writer's bytes for that descriptor's rows
(`unwind_function_rows`), by the interpreter too, their tail events ending at a
protected page. The generated transition deltas cover both sides of
the 63/64, 255/256 and 65,535/65,536 encoding boundaries in mixed-width
templates. The independent interpreter rejects unnecessarily wide advances.
A short-advance fixture checks an 80-byte FDE at exact output capacity across
a full batch and a partial batch, as pairs and with one CIE. A literal row
program checks each width, rows at PC zero and repeated PCs, record lengths
and final padding. The interpreter
checks every row transition, including stack release and pops, and the
constant state between transitions; a frame pointer's rows by the CFA's register
too. Corrupted return rules and ranges are negative controls for the
interpreter. Separate analyzer tests use real generated typed functions and
deliberate frame, control and store mutations. The published frame's reader
gets the analyzer's descriptor on every generated function the analyzer takes
(fixed frames, among programs with records by value, deep values and symbols
through the GOT and TLS), and on those with variable-length arrays, which have a
frame pointer and which the analyzer refuses, its prologue's and epilogue's
records' ends, their bodies leaving RBP alone (realigned frames' among them,
with and without a base, from a shape of objects aligned past 16); then every
mask's fixture with and without a frame pointer, and realigned (to 32 and to
4096, the `and`'s two forms, with a base where the mask has r15), at every kind
of reservation, 34 changes to prologues, epilogues, frames and inputs (33
refused with the descriptor left alone; a frame pointer's reservation the
producer doesn't publish, which its CFA doesn't follow, taken), 15 to a realigned
frame's realignment and to what its frame publishes of it (13 refused; a base
the producer doesn't publish, whose `mov` is then the body's, taken), and the
guarded tails.

`test-unwind --cross-check` constructs two actual Tier0 functions, including a
loop with a stack local and all six nonvolatile saves, then again with a leaf
that allocates on the stack first, which has a frame pointer and its other five
saves, its CFI with one shared CIE, and again with a leaf that also has an
object aligned to 64, a realigned frame whose base is r15. Their instruction bytes come from the native
encoder and their CFI comes from this emitter, each leaf's from the published
frame (and the fixed one's from the analyzer too, the same). GNU as supplies
only an ELF container and the special process-entry wrapper's code and CFI. The
native executable writer attaches fixture source rows and checks lane and
scalar/vector byte identity. GDB stops at every instruction of the leaf outside
its loop (its entry and every stack transition among them), checking the
three-frame chain and the caller's six register values. Perf must recover a
sampled leaf → outer → process-entry chain with source locations. The leaf that
allocates writes its allocation: perf's samples copy the stack from RSP, and the
kernel copies nothing of a page never touched (it can't fault one in at the
sample), so an untouched allocation's samples have no stack to unwind. Those
explicit fixture rows do not establish automatic source-row production.

`benchmark-unwind` uses frozen typed programs with integer, floating, call,
loop and pointer work. It compares the same vector Tier0 producer, branch sizing
and encoding with no CFI, scalar analysis/emission, vector analysis/emission,
and the C driver's: the published frame and the vector writer's batch with one
CIE (`published`), whose descriptors must be the analyzer's.
Per-function allocation and cleanup are inside timing. Program generation,
signature assignment, initialization and byte-identity preflight are outside.
It reports 21-pass median and range, nanoseconds and user cycles per typed entry,
whole-unit time, code/CFI bytes and temporary arena use. Options are
`--functions N`, `--only baseline|vector|published` and `--after-scalar MS`.
The latter runs the CFI writer alone (`unwind_write` of the analyzer's
descriptions) before every timed path, with the same duration for each; it does
not condition with the vector backend chain. (Until #2924 it ran the exact
writer, which `unwind_write`'s `exact` selected for every function.)

`benchmark-unwind --writer` times `unwind_write` alone, with one CIE, on
`--functions N` descriptors of one shape: `--saved MASK`, `--frame BYTES`,
`--pointer`, `--open`, `--tails N` tail calls each (at most 1,024) and
`--delta BYTES` between transitions (4 by default, an advance's one-byte
form; 100, 300 and 70,000 take its one-, two- and four-byte operands). It
prints the CFI's bytes and their hash, and the 21-pass median and range of
nanoseconds and user cycles per function.

### Frame pointers, tail calls and open frames from templates (#3454)

Until 2026-12-06 an exact writer (`unwind_fixed_scalar`, `unwind_tails_scalar`)
appended those functions' instructions one by one. With `-g`, the 6,521
functions of `sqlite3.c`, Lua's units and musl's at Tier 0 are 6,514 from
templates and 7 with a frame pointer, none with tail calls or open; Tier 1's
3,857 are 2,507 from templates and 1,350 row programs. On the 9700X (Release,
the lock, CPU 2; main `61a04307e` against the change, 234 configurations of
`benchmark-unwind --writer`, the same bytes in each, five rounds' median cycles
per function) the change takes 0.56 to 0.89 of main's cycles on the shapes the
templates already had, at one to 1,024 functions a call, 0.33 to 0.79 with a
frame pointer, 0.46 to 1.00 open, and 0.18 to 0.99 with one to 256 tail calls;
but 1.26 and 1.02 for a frameless function's one tail call and two in calls of
64 functions, whose few bytes the exact writer stored faster than the parts'
sizing and three stores do. No function of the corpus has tail calls in a fixed
descriptor, so under #2924's rule the templates cover that shape and
`test-unwind`'s shapes reach it (#4334 is to bring it under main's). The backend
chain with CFI (`benchmark-unwind`, 256 and 4,096 functions) is 0.98 to 0.99 of
main's; `-c -g` of `sqlite3.c` is main's within the runs' spread at both tiers,
its objects the same bytes. [The
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/unwind-parts-3454-2026-12-06)
has the census, the gates and the profiles.

A constant `__mmask16` is not free in a loop: clang materializes it as `mov
$imm16, %r16w`, a write of a register's low 16 bits that keeps the rest as an
input, and where that register last held a lane's result the lanes chain (the
change's first form took 1.2 to 1.5 times main's cycles on the plain shapes from
eight functions a call, with fewer instructions). The writer's deltas and holes
are formed without mask constants: the offsets' load is the whole 64 bytes
within the descriptor, their predecessors come by `valignd` with zero, and the
holes' last lanes by a two-source permute and an OR with a constant vector.

All builds, tests and measurements use the approved 9700X through the shared
lock; measurements use CPU 2. File I/O, source-map production, parsing and
compilation/output overlap are excluded from this bounded backend comparison.

### Qualification on 2026-10-23

[Required run 39959200295](https://github.com/buster14a/buster/actions/runs/39959200295)
passed all 57 test commands on merge result
`0324a8514398a5e38b5d4b0165724d9ae900d2cb`, combining submitted
`02f25658311a2385376af8f56a13885a85d7684e` with main
`de751b9996157d61d3a112f91a5d7d86e056811e`. It passed 704 emitter combinations,
protected tails, 3,631 analyzer checks across 79 actual functions, native writer
checks, GDB at entry and all 14 stack transitions, and the native perf chain.
The GDB fixture checks all six caller registers as well as the three frames.

The controlled measurements below use the separately frozen source checkpoint
`422d099500db10578d6722dfb2261589f48d2948`, whose six unwind modules and
Tier0/branch-sizing/semantics/encoder producers match that submitted head.
Other main changes are present in the hosted merge, so its evidence is kept
separate. The 155-file source/build archive has SHA256
`13fa05ee0f19780308880a633ae551797a7568e469a69dae61f7f24d1a16cca4`;
the resulting compiler has SHA256
`bf349d71d5c0267f570f5d33dd1e0812db78b7411bd2978b3b07aa15124d3cd0`.
Its independently locked `test-unwind --cross-check --keep` also passed all
checks, including native GDB and perf, on CPU 2.

Three independent processes ran each workload. Each command took the shared
lock separately; each process rotated the three paths over 21 samples after
the byte-identity preflight. The table gives the range of process medians in
nanoseconds per typed entry, with all analysis, emission and per-function arena
cleanup charged to the relevant path.

| Functions | Typed entries | Without CFI | Scalar CFI | Vector CFI |
|---:|---:|---:|---:|---:|
| 8 | 202 | 16.812–16.911 | 24.950–25.149 | 22.168–22.515 |
| 256 | 20,299 | 19.543–19.703 | 33.219–33.339 | 28.153–28.203 |
| 4,096 | 337,279 | 20.521–20.549 | 33.907–34.024 | 28.974–29.085 |

Using the median of each three-process set, vector CFI lowers the complete
backend time versus scalar CFI by 10.7%, 15.2% and 14.5%, respectively. It still
adds 32.6%, 44.2% and 41.5% versus producing no CFI. This is a material cost of
deriving frame information from records, and the consumer remains opt-in.
Publishing frame events directly from a future producer could avoid part of
that analysis; these results do not measure such an interface.

The 4,096-function unit emits 1,460,104 code bytes and 490,376 CFI bytes. Its
peak per-function temporary arena use is 21,373 bytes; that excludes retained
typed inputs, descriptors and caller output buffers. Each descriptor is 68
bytes and each fixup location is four bytes. These are bounded synthetic typed
units, not a corpus compilation or a claim of DRAM throughput.

Separate 256-function processes measured 19.398–19.450 ns/entry without CFI,
33.289–33.523 with scalar CFI, and 28.204–28.364 with vector CFI. Vector runs
after 100 ms of scalar-emitter work before every sample measured
30.252–30.412 ns/entry. Their corresponding user-cycle ranges were
107.334–107.735, 184.645–185.912, 156.413–157.274 and 167.754–168.475.
Conditioning changed the observed cost; it does not by itself identify a power
or frequency mechanism. The raw measurement report has SHA256
`ab1a0efe11957a1d674f450bad827f1292cd6c4170697f53fff6ea7a0fa8f365`.

The same binary's assembly inlines effects resolution and eliminates unused
read-set work. It still constructs the complete write-resource set before the
CFI GPR check, then performs the bounded per-record checks. The eight-result
write array is an intentional vector-to-scalar handoff. Template expansion uses
aligned template/index loads, `vpermi2b`, masked merging and masked stores,
without stack spills in that expansion loop. A separate locked user-cycle
profile of the 4,096-function vector process lost no samples and attributed
23.01% of self samples to frame analysis; the emitter was below its 0.5% display
threshold. That profile includes generation and all preflight paths, so those
shares are not fractions of just the timed vector chain. The disassembly report
has SHA256 `1f78a179ac56d426cb9d2db9b667bb3b4b9aaece39b11ff76e1f9061ba4af72c`.

All implementation, templates, fixtures and test oracles here are original.
The format documents supply facts; GNU as, GDB and perf run externally. No
external implementation or fixture corpus is incorporated.
