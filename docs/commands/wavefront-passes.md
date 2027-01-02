# Wavefront: `buster-opt`'s passes in front of B2

What `buster-opt` does with a function's rows between B1, which writes them, and B2, which picks instructions and registers. Part of
[the wavefront guide](wavefront.md). [The optimizer's guide](wavefront-optimizer.md) has B1, B2 and K-Emit themselves, and each file's head has the details.

| Step | File in `src/buster/compiler/opt/` | What it does |
| --- | --- | --- |
| Divisions by constants (#7019) | `divide.c` | While B1 writes the row: products, shifts and masks instead of `div` and `idiv` |
| Values that are there already (#7029, #7063) | `values.c` | An operation or a load that an earlier row has done is read from that row |
| Conditional moves (#7020) | `choose.c` | A short branch becomes one block that computes both sides and selects |
| Loops (#7030) | `hoist.c` | What is the same in each turn goes in front of the loop |
| `lea` and `bswap` (#7032) | `b2_soa.c`, `b1.c` | K-Match takes sums and products by 3, 5 and 9 as one `lea`, and B1 a written-out byte swap as one `bswap` |
| Loop tests (#6076) | `x86_64/emit.c` | K-Emit puts a loop's test behind its body, so that a turn takes one jump |

`codegen.c` runs the middle three in this order, for the functions that B1 has finished, after K-Gang and the periodic loops. The order matters: in `if (a[i] > m) m = a[i];` the
second load has to be gone before the branch can become a conditional move, and only then is the loop one block. `--opt-verify` checks the IR behind each of them.

They share `wf_values_begin`'s bit masks, a bit for each row that asks for an earlier value, writes memory or calls. A function's rows are changed in place, unless the inliner
needs them as they were: then `wf_private` (`rewrite.c`) makes a copy, which goes after code generation. The loop pass moves only affected loop ranges in place (growing into
`mod->insts_buf` when unshared at its tail), and writes a full copy only when the function is shared or guarded without tail room.

## Divisions by constants

- A power of two is a shift or a mask, with the sign's correction where the value can be negative. `x % 2^k == 0` needs no correction.
- Other 32-bit divisors take a 64-bit product and a shift, and 64-bit ones the high half of a product (`WF_IR_OP_UMULH` and `SMULH`).
- `x / c` beside `x % c` shares the quotient.
- **What stays:** zero, which is undefined, and a divisor that isn't known. Functions with `_Foreach` and `-fperiodic-loops` need whole divisions, since those passes look
  for them. There `wf_divide_try` runs behind these.

## Values that are there already

Each row gets a hash of its operation, its constant and its operands' hashes, 16 rows at a time. Rows with equal hashes on one path are then compared exactly. B1 writes each use of
an address or a constant anew, so the hash has to see through them.

- The earlier row stands in the same block, or in one of up to eight above it that lead here without another way in.
- **A load** needs memory as it was: no call, no `volatile`, and no store between, but for a few that surely go to other bytes (`wf_values_apart`).
- **Not merged:** constants, comparisons, addresses and an index's shift by its scale. They cost nothing where their one use takes them in, and a register where they have two.
  `*p == *p` has one load, and still compares.

## Conditional moves

- Both sides together may take two operations, and six if the test asks whether a number is odd, which no processor can foresee for most numbers. At most two values are selected.
- **What stays a branch:** a side with a load that isn't there already, a division, a store, a call, or anything `volatile`, and a test whether two floating point values are equal, which
  takes two flags and a jump anyway.
- A side of two blocks stays one too. B1 makes one of `c ? 9 : x` with a `long` x: the conversion of the `9` has a block of its own.
- A branch that is foreseen each time costs less than both sides do. `lru-cache` of the benchmarks loses 1% by that.

## Loops

- **Which rows:** integer and floating point operations whose operands don't change in the loop, and loads that nothing in it can write to. At most six values, since each holds a
  register for the whole loop, and none if the loop calls a function or changes more than ten variables.
- **What could fault** runs in front only if there is a turn: the test is copied there, and the rows go behind the copy. An operation that couldn't fault goes there as well if it needs
  a load that could.
- **Not moved:** a load behind another test in the loop, and anything out of a loop that `goto` enters.

## Loop tests

K-Emit's order of blocks puts the blocks that lead to a loop's test behind the body, and a jump goes to the test at the loop's start. No block is copied. Only loops whose order changes
are kept together: rare blocks of the others stay where they were.

## Direct jump chains and jumps to the next block (#7057)

After K-Emit lays out all blocks and critical-edge move stubs, `wf_ke_clean_jumps` (`compiler/opt/x86_64/emit.c`) runs over the emitted branch list:

- **Threading:** resolves `JMP` chains across emitted branches and switch jump-table entries (`out->entries[]`) with O(1)-space Floyd cycle detection and in-place chain compression (no recursion, no per-label scratch arrays).
- **Redundant jump erasure:** overwrites unreachable `JMP` trampolines, `JMP`/`JCC` to the next live op, `JCC L; JMP L`, and single-jump `JCC L1; JMP L2; L1:` inversions in place with zero-byte `WF_MOP2_NOP`, leaving `label_op[]` and `.eh_frame` event indices intact.
- **Preserved invariants:** PHI and home-write moves are already materialized before jumps (so blocks with moves are never jump-only); address-taken blocks (`BUSTER_WF_BB_ADDR_TAKEN` / `WF_MACH_LEA_LABEL`) and switch jump-table labels stay pinned so `blockaddr` tables and computed gotos keep distinct, live targets; trailing `ret` detection skips erased trailing `WF_MOP2_NOP`s to preserve compact `.eh_frame` FDEs.

## Tests

- **Samples:** `reuse.c`, `choose.c`, `turns.c`, `lea.c`, `jumps.c` and `divide.c` in `samples/compiler/opt/exec/`. The first five have each function twice: `pairs.h` compares buster-opt's with
  clang's over 3,360 calls each or more, with pointers that overlap, pointers that are null where a test guards them, and loops without a turn. They run at `-O1`, at `-O2` and for
  `-march=x86-64-v3`.
- **The code:** a line `// CODE name loads==1 branches<=2` in front of a function says what `-O2`'s may have. `wf_opt_code_counts` in `gates_opt.c` has the names of what it counts.
- `--opt-verify` and comparisons of objects can't see a store that is gone or a load that came too early. Only running programs does. Csmith's pointers are never null, so it doesn't see
  the second either.
- `wf_opt_test --ir` runs the three passes in an arena that ends after each possible number of bytes: the function stays valid, and the rows that it had are kept.
- `./build.sh check-call-graph` has to pass: the engine has no recursion, so a pass keeps what waits in an array.
- B2's checker knows each form of `lea`, and `--faults` plants wrong scales and displacements.
- [`wf_equiv`](wavefront-equiv.md) takes a product and a shift for the quotient that it is.
