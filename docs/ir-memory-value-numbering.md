# Value numbering with memory

`ir_optimize_memory.c` is [#2718](https://github.com/buster14a/buster/issues/2718)'s
pass: the memory half of #139's value numbering, which [#866's
solver](ir-value-numbering.md) leaves out. It removes a load whose value an
earlier access of the same bytes already has: a repeated load of a field, and a
load of what was just stored there. It is a pass of the shared optimizer, the
bit `BUSTER_IR_OPTIMIZE_MEMORY` of `ir_optimize` and `ir_optimize_verified`
(`ir_optimize.c` includes the file), and runs after SCCP and the identities
(#2554) and before dead-code removal, on the analyses the optimizer has already
built: the CFG, the use lists, the dominator tree and SCCP's constants. It makes
no function of its own. A load it removes forwards its value as an identity
does (`IrOptimizeWork.forward`): its users read the value, dead-code removal
keeps the value for them, and the rewrite leaves the load out. The C driver's
`--tier1` runs it with `--tier1-passes=+memory` (or `+all`); by default it
doesn't, which "Measurements" below decided.

## Keys

A plain load or store is an access: not volatile, not atomic and not in a
segment (`BUSTER_IR_OBSERVABLE`), of a block the dominator tree reaches. Its
address is read back to a root value through the instructions that make
addresses in the lowering's IR, each a step of `ir_memory_address`:

- a copy, a bitcast, an `inttoptr` of an `i64` and a `ptrtoint` to an `i64`
  (the lowering's pointers go through `i64`s: a field's address is
  `inttoptr (ptrtoint (address p + 8))`);
- an `address` with no index, or with an index SCCP knows, whose product with
  the scale joins the offset, or with the address's first index of a value;
- an `i64` addition of a constant, either way round, and a subtraction of one.

An address is then a root, an optional index value with its scale, and a
constant offset. Every value it is read through is the identities' forwarded
one. A step whose offset would leave `int64_t`'s range doesn't happen: the value
it would have left is the root. A slot's `stack_addr`s all have the slot's first
one as their root, and a symbol's `symbol_addr`s the first of them among the
accesses' roots (#2826): the lowering takes a global's address at each use, so a
global stored and read again is one family without #866's solver merging the
two `symbol_addr`s. The access's family is (root, index, scale), and its key the
family, the offset and the access's type. Two accesses of one key read and
write the same bytes: their addresses are the same values' same arithmetic.

## Alias facts

The corpora compile with `-fno-strict-aliasing`, and two symbols may name one
object (musl's `weak_alias`), so every two accesses may meet but where these
facts say otherwise:

- **One family, bytes apart.** Two keys of one family whose byte ranges
  `[offset, offset + size)` don't meet are apart: their addresses differ by a
  constant. A key that another key of its family meets is *overlapped*, and
  any store of its family but its own key writes it. A store to a key that isn't
  overlapped writes no other key of its family. Each new key is checked against
  its family's earlier keys as it is numbered (`ir_memory_keys`); a family past
  32 keys is left to `ir_memory_overlaps`' sort of the keys and sweep of each
  family.
- **Private slots.** A slot is private where its address goes nowhere but into
  loads' and stores' addresses: every value read from its `stack_addr`s through
  the steps above is used only as a plain access's address or by the step that
  reads an address through it. `ir_memory_slots` walks from each reachable
  `stack_addr` along those uses. A call, a return, a phi, a select, a
  comparison, a stored value, an index or any other use makes it escape, and so
  do the volatile and variadic frames' slot flags. Only a private slot's own
  stores and its `lifetime` markers write it; it is a class of its own, and
  every other access is of general memory.
- **Volatile slots.** A volatile or `_Atomic` declaration's local keeps its
  accesses: the checker's lowering marks it `BUSTER_TYPED_LOCAL_VOLATILE` (with
  `ADDRESS_TAKEN`), and the IR's lowering makes its slot
  `BUSTER_IR_SLOT_VOLATILE`, which SROA and promotion refuse. Its plain loads
  and stores are observable writes here: neither forwarded nor a source. Before
  #2718 such a local was marked address-taken alone, and the IR had no way to
  tell `volatile int leaf = x; return leaf;` from any frame object
  (`test-check-debug`'s GDB read of `leaf` found the load gone).
- **Writes of general memory.** A call (and a row call and an asm body's), a
  fence (an empty asm statement's `"memory"` clobber is a signal fence, #3310),
  an atomic read/modify/write, a masked, compressing or scattering
  store, `alloca` and `stack_restore`, every observable load or store (a volatile
  lvalue's access is `BUSTER_IR_VOLATILE`, #3310), a store
  of general memory and the `lifetime` marker of a slot that isn't private.

Under these facts an access A is a load L's source when it has L's key and
class, and on every path from A to L the only writes of L's class are stores of
L's own family that don't meet its bytes (none at all where L's key is
overlapped). The source's value is the load's, or the value the store stored. A
store of an `undef` is no source: a load reads one value of it, and each use of
an `undef` may be another.

A plain `i8` or `i16` load can also take the operand of a `zext` when the
preceding memory event in its block stored that extension. On x86-64 the low
bytes start at the store's address. The family and offset must match, and the
extension's operand must have the load's exact type and must not resolve to `undef`.
The wider store still writes all its bytes. The walk records the narrow value
under the load's ordinary key so later reads can reuse it by the usual rules.

## The walk

`ir_memory_walk` visits the dominator tree in preorder, each block's events in
order, by their records (`ir_memory_keys`: an access's key, family and class,
and its value operand), with each key's last access: its value, its class's and
its family's write counts after it, and the epoch of its class's kind (general
memory or the private slots). A write adds to its class's count, a store to its
family's too, and either enters its key. A load whose key's entry has the
current epoch, and since which its class's writes are all its family's stores
(or, overlapped, none came), takes the entry's value; any other load enters
itself. Leaving a block's subtree undoes its entries and counts, by an undo log,
so a sibling subtree sees its dominator's state. Counting writes rather than
clearing entries keeps a store's work constant whatever the table holds.

The undo log has at most one record per memory event (#2826). A store records
its key's old entry and its class; undo subtracts the class and family's two
increments and restores the entry. A write or lifetime marker records only
its class, and a load that changes an entry records only that entry. A load
that reuses an entry records nothing. The two epochs are saved in the traversal
frame, and their next unused number keeps increasing across siblings.
The root and its final-child chain record nothing: once their subtree ends,
no subsequent block needs their inherited state. A child before another
sibling, and every descendant of a frame that must restore, still logs and
restores all its changes. This preserves the traversal and forwarding order.

On the x86-64 host an undo record is 24 bytes, replacing the old 32-byte record
per counter or entry change: a store needs 24 bytes instead of 96. The bound
is the event count, without the old two extra records per block for epochs.
Single-block functions and dominator chains keep no undo records.

An event's update is made by selects rather than branches (#2826): a write's
record names a spare key and family past the last, whose entry and count
nothing reads; a load that takes a value writes its entry to the spare key; and
every event writes its undo record, which the log keeps only where the frame
restores and the event changed something. A store's stored value, and the
operand a byte or word load takes from a wider store's extension, are read
through the forwards the walk has made when it reaches them, as before #2826:
a load that an earlier load forwarded is never another load's value.

Across a block boundary an entry survives where no path from the block's
immediate dominator D to the block, without D again, may write that kind's
memory (`ir_memory_clear`). Every such path ends at a predecessor P that D
dominates and passes through P and every block between P and D on the
dominator tree, each entered by such a path: the greatest fixed point of those
equations over each block's writes, in reverse postorder. Entering a block
that isn't clear for a kind takes a new epoch of that kind. So a load after a
diamond whose arms write nothing takes the value from before it, a loop's
header takes nothing across a latch that writes, and a loop's exit takes the
header's value. SCCP's unreachable blocks are walked (their writes count) but
forward nothing.

The equations use each predecessor's **last barrier** instead of repeatedly
walking its dominator ancestors (#2826). For each memory kind a block's barrier
is its own reverse-postorder rank if it writes that memory or its entry is not
clear; otherwise it inherits its immediate dominator's barrier. A reachable
predecessor's barrier must be at or before D's rank. This excludes D's own
writes, which the inherited walk state already contains. The ranks increase
along every dominator chain, so this is exactly the same path test.

The first sweep, in reverse postorder, solves each join's equation as it
reaches it: its predecessors before it have their barriers, and a back edge's
predecessor (one of the same or a later rank) counts as clear, the greatest
fixed point's start (#2826). Without a back edge that is the solution, in one
pass. With one, further sweeps read every predecessor's last barrier and update
the joins' clear bits and the barriers of their dominator descendants until no
bit changes; a back edge may read the prior sweep's barrier, which can only
delay losing a clear bit. When no bit changes, the summaries and the original
greatest-fixed-point equations agree. A sweep visits the reachable blocks and
join predecessors once, independent of dominator depth. The summaries cost
eight bytes per block. CFG-unreachable predecessors are skipped, while
CFG-reachable blocks that SCCP ruled out still contribute writes, as before.

## The phases

Before the walk, the pass reads what a function has of each kind: its blocks,
its events, its accesses and the values derived from its slots, not every
instruction (#2826):

- **Scan** (`ir_memory_scan`): the function's operations, 64 at a time, take
  their kinds from a 128-byte table's `vpermi2b` lookup, the unreachable
  blocks' masked out by a bit per operation where there are any; an observable
  load or store is a write; the events' indices and kinds and the `stack_addr`s
  are compressed in registers (`vpcompressd`, `vpcompressb`) and stored whole
  past their counts, and each block's first event is its first operation's
  chunk's count plus the events before it in the chunk (a `popcnt`). The loads
  and accesses are counted as they go.
- **Early exits:** a function with no load or one access stops after the scan;
  one whose every key is one access's, with no byte or word load the extension
  rule may serve, stops after the keys. Neither forwards anything.
- **Slots** (`ir_memory_slots`): a walk from each reachable `stack_addr` along
  the uses of the values read through it decides which slots are private.
- **Keys** (`ir_memory_keys`): one loop over each block's events reads each
  access's chain of steps to its root (`ir_memory_address`), numbers its family
  and key in open-addressed tables comparing whole keys, marks the overlaps of
  a new key with its family's earlier ones, flags the byte and word loads the
  extension rule may serve, and writes each event's record and each block's
  writes. A chain's step reads the value's operation, type and first operand
  at once, with that operand's forward, which nearly every step moves to: a
  step waits on two loads (#2826).
- **Clear entries** (`ir_memory_clear`) and **the walk** (`ir_memory_walk`),
  above.

No phase has a scalar twin or a fallback for large value spaces: the scan
compresses 32-bit indices and gathers nothing.

### SIMD: what pays

#2718's phases before the walk ran over every instruction, 16 at a time:
classification by the same table and gathers of the operands' info words,
derivation of each value's slot by pointer jumping, the escapes from the
derived values' uses, the events' compression, then a search for each block's
first event. In the C driver, where they meet inlined bodies and the inliner's
summaries, they cost more than the work they found. #2826 measured the phases on
the 9700X by the TSC (a patch over `3c81242b`, in the record below) in
`--tier1 --tier1-passes=+memory --lanes 1 -c` of speedtest1's unit
(`sqlite3.c` and `speedtest1.c`): 2,714 calls of the pass over 1.05 M IR
instructions, 107 K blocks, 122 K events and 100 K accesses. Of three compiles
by each version, the one with the median total, in millions of ticks:

| #2718's phases | M ticks | #2826's phases | M ticks |
| --- | ---: | --- | ---: |
| Classification, derivation, escapes, events, first events | 19.02 | Scan and slots | 3.29 |
| Classes, addresses, symbols, hashes and grouping | 11.03 | Keys | 14.55 |
| Overlaps | 3.39 | Overlaps (then still the sort) | 3.32 |
| Dirty bits, clear entries, the walk's columns | 8.71 | Clear entries, the walk's columns | 6.93 |
| Walk | 10.05 | Walk | 9.20 |
| Set-up, early exits, columns, identities, end | 3.20 | The same | 2.06 |
| Total | 55.39 | Total | 39.36 |

The scan and the slots' walk replace 19.0 M ticks with 3.3 M. The keys' loop
costs 3.5 M ticks more than the phases it replaces, whose steps read a
precomputed info word where it reads the operations themselves: about 26 ticks
a step in the cloud container, at 4.2 steps an access. The addresses' chains stay
scalar. Eight chains in lockstep, each step's rules selected without branches,
took 2.3 times the scalar loop's ticks in the container (38.8 M against 17 M),
and #2718's vector version that gathered a round of eight chains' next steps
took 3.5 times on the 9700X: a chain is a dependent walk of a few steps (a
field's address is an `inttoptr` of a `ptrtoint` of an `address`), whose few
shapes the branch predictor follows. The keys' overlaps are now found as each
key comes, a family of more than 32 keys going to the sort.

In the container's split of the same compile, nearly half the pass's ticks are in
the inliner's summaries of held callees (1,706 of the 2,714 calls, 47%), whose
inlined copies each caller's pass reads again. That half is not waste: a held
summary is expanded at several call sites, and skipping its pass moves the
forwarding into every expansion ("Measurements" below).

A second round (#2826, the 9700X's TSC in one executable that could select each
old phase, three compiles of speedtest1's unit each) took the pass from 39.4 M
ticks to 34.8 M, with a keys' variant that the final code doesn't keep (below).
Each gain is a dependency or a memory form, not fewer loops:

- The scan's `vpcompressd` to memory, 8 uops on Zen 5, was the pass's hottest
  instruction. Compressing in registers and storing whole vectors past the
  counts, 64 operations a time over the whole function rather than 16 a block:
  3.00 M ticks to 1.72 M.
- A chain's step chose its operand's column by a conditional move on what the
  operation and type said, then loaded the operand and its forward: five
  dependent loads a step, about 33 cycles. Reading the first operand and its forward
  with the operation leaves two: the keys' loop took 15.9 M ticks against 19.1 M
  (17 M fewer instructions in the compile). A column of each root's family with
  a walk of the family's keys in place of the two hash tables was 0.6 M ticks
  slower than the tables, which stay.
- Clear entries solve each join in the first reverse-postorder sweep: 6.9 M
  ticks to 6.1 M.
- The phases are their own functions (`noinline`), each with its registers.

The walk (8.4 M ticks) spills about ten values an event; holding the epochs in
scalars and reading a load's forward through its record changed nothing.

## Tests

- **Text fixtures** (`tests/ir/optimize/memory-*.ir`, #175's pairs): one
  block's forwarding (a load's value, a store's, a family's other offset, a
  call and another family's store between); the clobbers (an overlapping store,
  another type at one offset, volatile and atomic loads, a fence, an `undef`'s
  store, a slot's marker); byte and word loads after a zero-extended store,
  including wrong offsets, widths, observable accesses and a block boundary;
  private slots (a call between, an escape to a call
  and through a stored address, markers, an indexed store of the same slot);
  blocks (a diamond's clean and written arms, a loop's header, latch and exit);
  addresses (an index's family, a constant index, a constant out of
  `int32_t`'s range, a second index, an `inttoptr` of an `i32`); a volatile
  slot's loads, kept beside a private slot's forwarded one; and a forwarded
  load's value stored and loaded again, which the later load takes as the first
  load's (`memory-stored`, #2826: a stored value is read through the forwards
  the walk has made by then); an address read through an identity's forward
  (`memory-identities`, `mul x, 1`, with SCCP and the identities before the
  pass, as Tier 1 runs them); and an unreachable block whose narrow store would
  make a reachable key overlapped (`memory-unreachable`). Both parsers, both of
  the optimizer's paths, the canonical bytes and the shared executor on
  twenty-two inputs.
- **Generated programs** (`ir_optimize_memory_test.c`): 400 programs of
  straight blocks, diamonds and bounded loops whose loads and stores of `i32`s
  and `i64`s reach a private slot and two escaped ones at constant and indexed
  places, some through addresses that wrap around `int64_t`'s range, with calls
  and fences. With dead-code removal alone and in the optimizer's whole set,
  every result folds into a digest frozen where #2718's vector phases and their
  scalar twins agreed, which #2826's phases give unchanged
  (`test-ir-optimize`, default seed), the optimizer's
  two paths (whose other passes keep their twins) must give the same function,
  and an independent interpreter whose calls rewrite every escaped byte must
  return the same values before and after. An overflow fixture checks where the
  arithmetic stops. Breaking the calls'
  writes, the clear entries, the overlap rule or the escapes each failed
  #2718's phases (150, 3,324, 27 and 211 failures). In #2826's, counting no
  write, marking no overlap, letting no slot escape, ignoring a key's family's
  stores, dropping the extension rule or making a volatile slot's access plain
  each fails `test-ir-optimize` (136, 43, 168, 173, 3 and 3 failures), and
  reading a stored value without the walk's forwards fails `memory-stored`.
  In the second round's (#2826), a chain that follows no `inttoptr`, takes a
  left constant's addition through the wrong operand or reads no forward,
  a scan that keeps the unreachable blocks' events or counts no event before a
  block's first in its chunk, a first sweep that reads a back edge's barrier,
  and clear entries with no later sweeps each fail `test-ir-optimize` (8, 2, 4,
  4, 947, 1 and 2,177 failures).
- **Real C:** `test-ir-source --passes`'s `memory` and `tier1-memory` rows
  ([the IR guide](commands/ir.md)) run the pass alone and in Tier 1's set by
  both versions on every function of c-testsuite's subset, the frozen
  `sqlite3.c` and musl, which must give the same function and forwarded loads.
- **The driver:** `test-checker-driver`'s `--tier1-passes=` fixture reads an
  element twice in one sum, `test-ir-metamorphic`'s Tier 1 row runs the pass,
  and `test-check-debug`'s GDB reads a `volatile` local's value at its return.

## Measurements

The record is buster-performance's
[`memory-value-numbering-2718-2026-11-14`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/memory-value-numbering-2718-2026-11-14).

**#2826's re-measurement** (main `9ba3d792`, the 9700X; record
[`memory-value-numbering-2826-2026-11-23`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/memory-value-numbering-2826-2026-11-23)):
`+memory` took 0.981 to 0.994 of speedtest1's cycles and 0.982 to 0.993 of
Lua's over three runs, about the 1% between equal builds, for 3.1% of
`sqlite3.c`'s compile (603.6 to 622.4 ms). The issue's restrictions (no
forwarding from a load across blocks, from a single-use load an operation would
fold, across a call; only stores' values; only within a block) did no better,
and the last two lost Lua's gain. The pass keeps its rules and stays opt-in.
With one root per symbol, #3309's kernel of two globals ran in 137.6 M cycles
by `+memory` against 200.2 M without it (clang -O2: 187.8 M).

**#2826's run time over placements, the issue's policy, and a cheaper pass**
(main `3c81242b`, the 9700X, 2026-11-30; record
[`memory-value-numbering-2826-2026-11-30`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/memory-value-numbering-2826-2026-11-30)).
Each program was linked at eight placements (a pad of 0 to 112 bytes before its
code, #1435), and every placement of every build ran in each round of
`time-runs` on CPU 2. In two runs, `+memory` took 0.52% to 1.15% fewer of
speedtest1's cycles than `--tier1` (eight chunks of two rounds, −0.78% on
average) and 1.47% and 1.63% fewer of Lua's five scripts' (eight rounds each);
arithmetic.lua took 4.98% and 4.89% fewer, at every placement (−6.3% to −3.7%).

Its programs run more instructions (Lua's +1.8%, arithmetic.lua's +5.9%,
speedtest1's +1.2%). A forwarded byte load whose only user was a comparison
(Lua's type tags: `ttisinteger`, then `ttisfloat` of the same value) or an
extension (a `char`'s `*p`, SQLite's opcode) turns Tier 1's
`cmp byte [mem], imm` or `movsx r, byte [mem]` into a load, a copy and the
operation. Refusing such forwards (from a load whose one user dead-code
removal keeps folds it, through an extension) gave back `--tier1`'s instructions
and its cycles with them: arithmetic.lua +0.04%, Lua −0.72%, speedtest1 −0.39%.
Giving a forwarded load's extensions its source's own (no copy) took half the
added instructions and nothing measurable of the cycles (speedtest1 −0.60%, Lua
−1.47%). The pass keeps its rules.

The compile's whole cost is the pass's own work: with every forward refused,
speedtest1's `--tier1 --lanes 1 -c` took the same cycles as with them (+102 M,
3.2%), and the forwards' 49 M fewer instructions downstream changed none.
#2826's phases (above) take the same forwards (every object of musl,
`sqlite3.c`, c-testsuite's subset, Lua and speedtest1, byte for byte, with
`+memory` and `+all`) for about a third less: in `measure-compile` of znver5
builds, three runs of seven, the pass added 2.24% to speedtest1's
`--tier1 --lanes 1 -c` user cycles where main's added 3.26% (+71.7 M against
+104.2 M of 3,195.7 M), and 1.89% to Lua's build where main's added 2.81%
(+17.3 M against +25.7 M of 916.9 M). That is still more of the compile than
the run time it gains (0.8% of speedtest1's, about 1.5% of Lua's), so `--tier1`
leaves the pass off.

**#2826's held summaries and cheaper phases** (main `df6b139e`, the 9700X,
2026-11-30; record
[`memory-value-numbering-phases-2826-2026-11-30`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/memory-value-numbering-phases-2826-2026-11-30)).
Skipping the pass in held summaries does not pay. In one executable, with the
pass skipped in each summary the unit stage holds whose cost before the
optimizer is within its class's limit (so the inliner holds and expands the
same summaries; 79 of speedtest1's functions changed by a few bytes),
speedtest1's `--tier1 --lanes 1 -c` took 3,297 M user cycles against 3,300 M
with the pass everywhere, and 8 M more instructions: the pass's own ticks fell
15% (39.5 M to 33.7 M), but each expansion then carried the loads through the
caller's passes and forwarded them again (7,815 forwards against 4,886).
Skipping it in every held summary also changed 466 functions' inlining and
needed 415 own-code optimizer reruns (over their class's cost limit, or
released). A held summary's pass is paid once for its call sites.

The second round's phases forward the same loads (every object of musl,
`sqlite3.c`, Lua, c-testsuite's subset and speedtest1 by main's compiler and
this one with `+memory`, and `sqlite3.c` with `+all`, byte for byte). In
`measure-compile` of znver5 builds, three runs of eleven, the pass added 65.6 M
user cycles to speedtest1's compile (3,186.4 M with `--tier1`, 2.06%) where
main's added 71.1 M (2.23%), with 11.5 M fewer instructions (74.1 M against
85.6 M), and 13.6 M to Lua's build (913.4 M, 1.49%) where main's added 14.8 M
(1.62%); `--tier1` without the pass took the same cycles by both. Against the run
time it gains (0.8% of speedtest1's cycles, about 1.5% of Lua's), it now costs
about as much as it gains on Lua and 2.6 times as much on speedtest1, so
`--tier1` leaves it off.

**The decision** (#2826, main `7764f117`, the 9700X, 2026-11-30; record
[`memory-value-numbering-main-2826-2026-11-30`](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/memory-value-numbering-main-2826-2026-11-30)).
One executable that could stop the pass after each part split its cost in
speedtest1's `--tier1 --lanes 1 -c` (66.5 M user cycles, 2.2%): 15.1 M for the
forward column alone (the optimizer's later stages read every operand through
it), 19.0 M for the scan, the slots and the keys, 10.8 M for the clear entries
and 21.7 M for the walk and its forwards' effect downstream; Lua's build paid
14.3 M (1.6%). Making the column only where the walk forwards a load saved 7.6 M
instructions and no cycles. Over eight placements, `+memory` took 0.95% fewer of
speedtest1's cycles than `--tier1` and 0.24% fewer of Lua's five scripts'
(arithmetic.lua −4.75%, closures.lua +2.96%). #2826's criterion, fewer cycles
beyond placement noise for less of the compile than they gain, holds on neither
program, and no cut of the pass's parts reaches it: Lua's would need the pass
about seven times cheaper. `--tier1` leaves the pass off; `--tier1-passes=+memory`
(or `+all`) runs it. Folding `inttoptr(ptrtoint(x))` in the identities would
shorten each field access's chain by two of its five steps, but changes
`--tier1`'s code everywhere.

The rest of this section is #2718's.

**Run time decides the default.** On the final code (`566770b`, against main
`750f6a0`), `measure-tier1-programs --runs 11 --variant
--tier1-passes=-memory` on the 9700X gave, in user cycles with the pass and
without:

| Program | With | Without | With / without |
| --- | ---: | ---: | ---: |
| speedtest1 | 738.1 M | 736.2 M | 1.0026 |
| Lua's five scripts | 981.3 M | 984.9 M | 0.9963 |
| calls.lua | 108.4 M | 113.5 M | 0.955 |
| tables.lua | 195.8 M | 197.4 M | 0.991 |
| strings.lua | 235.2 M | 233.2 M | 1.009 |
| arithmetic.lua | 156.9 M | 154.9 M | 1.013 |
| closures.lua | 285.0 M | 286.0 M | 0.996 |

Both totals are within the runs' noise, about 1%, and the instructions go up
(+1.0% and +1.7%). A load that a comparison or an arithmetic instruction had
folded becomes a register's value, which takes a move or a longer live range.
The loads the pass removes are cheap ones: the same bytes were just read, an
L1 hit, or just written, a store Zen 5 forwards to the load.

Zen 5's dispatched loads (`ls_dispatch.ld_dispatch`, `perf stat`, ten runs
of each) confirm what the pass removes: speedtest1 0.9332 of them, Lua's five
scripts 0.9605. In those runs the cycles were 1.0074 and 0.9832: again a loss
on speedtest1 and a gain on Lua of about the noise's size.

The compile time is not within noise. `measure-compile --runs 11 --variant
--tier1-passes=-memory` of `--tier1 --lanes 1 -c sqlite3.c`, the same
executable: 653.6 ms with the pass against 634.6 ms without (1.030, 3,516.4 M
against 3,410.8 M user cycles, 8,447.5 M against 8,371.0 M instructions).
`lvm.c` took 1.011 times main's. So `--tier1` leaves the pass off, and
`--tier1-passes=+memory` (or `+all`) runs it. Off, `--tier1`'s objects are
main's byte for byte (speedtest1's unit and Lua's 33 units).

A prototype (`42a7c1e`), measured against main `1935a91`, had found every rule
paying on Lua: 0.9745 of the cycles, against 0.9961 with no forwarding from a
load a user could fold, and 0.9918 within one block and one key. Callgrind
counts nearly the same code from both versions of the pass (arithmetic.lua's
instructions +5.8% in each), but the program without the pass got faster in
between: arithmetic.lua 166.4 M to 154.9 M cycles. #2773 (#2768: Tier 1's
allocation ranges that wait in their value's slot) is main's only Tier 1
change in between.

**Compile time by both versions.** `benchmark-ir-source --passes` on
`sqlite3.c` (2,602 functions, 599,619 lowered IR instructions), medians of 21
rounds:

| Row | Vector, ms | Scalar, ms | Scalar / vector |
| --- | ---: | ---: | ---: |
| Tier 1's set (`tier1`) | 49.8 | 47.7 | 0.96 |
| Tier 1's set with the pass (`tier1-memory`) | 56.3 | 56.6 | 1.01 |
| The pass and dead-code removal (`memory`) | 31.2 | 40.3 | 1.29 |

In the driver the pass costs about twice what the `tier1-memory` row adds,
since it runs after the inlining, on larger functions: on the scalar host,
callgrind counts 203 M more instructions in `check_tier1_passes`, which the
pass is inlined into, and 100 M fewer in selection and emission.

**Loads removed.** Callgrind's exact counts of the programs' own code, pass
on against off: speedtest1's data reads 691.4 M to 647.2 M (-6.39%), Lua's
five scripts' 1,022.5 M to 974.1 M (-4.74%); instructions +1.02% and +1.88%;
text 0.58% and 0.26% smaller. In speedtest1's unit the pass forwards 3,367
loads, and the allocator's reloads go from 11,712 to 12,110. On the corpora,
`test-ir-source --passes`'s `memory` row forwards 47 loads in c-testsuite's
subset, 3,136 in `sqlite3.c` and 2,973 in musl.

The implementation is original. Forwarding loads along a dominator tree with a
scoped table is the textbook available-expression technique of early CSE
passes; no source implementation was imported.
