# Vectors and masks in `buster-opt`

**Status: a design that is being built** ([#6125](https://github.com/buster14a/buster/issues/6125)). It says how the
optimizing path keeps 32- and 64-byte vectors and masks in registers: the IR's rows, the machine records, the registers,
the spill slots, the calls and the encoding. Part of [#5520](https://github.com/buster14a/buster/issues/5520). There are:

- **The encoder's** vector and mask instructions.
- **Wide values in registers,** loaded, stored, copied, chosen, passed and returned, with their slots and `vzeroupper`.
- **Arithmetic without a mask,** and wide constants: from sums to square roots, shifts by a count for each lane, minima and maxima,
  conversions, fused multiply-adds and permutes. [Integer division](#integer-division) is written with them.
- **Masks in registers,** with comparisons, blends and logic.
- **Memory under a mask:** loads, stores, gathers and scatters, and compress and expand.

[Their guide](commands/wavefront-wide.md) describes all but the first, and [what is built](#what-is-built) says where they differ from
the text here. [K-Gang](commands/wavefront-wide.md#from-a-loop-to-vector-rows-6126) uses these rows for
`_Foreach` loops on AVX-512 targets.
Measurements are from the Ryzen 7 9700X.
Those without a link are in [this design's
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-vector-design-2026-12-23).

[SPMD code](spmd.md) uses the register support built in S1. The loop vectorizer of
[#6091](https://github.com/buster14a/buster/issues/6091) and C's `__m256i`, `__m512i` and vector types need it too.
For explicit C vector types, a 16-byte vector is in a register ([#5994](https://github.com/buster14a/buster/issues/5994)),
a wider one is in memory, and a mask is an integer.

**Wide** means 32 or 64 bytes here. B1 turns C into the IR, K-Match selects machine records, K-RA allocates registers,
K-Emit writes the instructions out, and K-Enc encodes them. B2 is K-Match and K-RA with their checker.

## Contents

- [Types and features](#types-and-features), [rows in the IR](#rows-in-the-ir), [the floating-point
  environment](#the-floating-point-environment)
- [Masks](#masks), [lanes that aren't there](#lanes-that-arent-there), [integer division](#integer-division)
- [Machine records](#machine-records), [registers](#registers), [borrowing and edges](#borrowing-and-edges), [gathers
  and scatters](#gathers-and-scatters)
- [Calls and upper halves](#calls-and-upper-halves), [the stack](#the-stack), [the encoder](#the-encoder)
- [Worked cases](#worked-cases), [what stage 1 runs into](#what-stage-1-runs-into), [stages](#stages), [what is
  built](#what-is-built), [evidence](#evidence), [left open](#left-open)

## Types and features

The types are the IR's `v128`, `v256`, `v512` and `k8` to `k64`. A type gives the width, and the operation gives the
size of a lane. A mask has the smallest type with a bit for each lane: `k8` for 2, 4 and 8 lanes.

Being passed in a register and being kept in one are two questions:

| | Passed in a register, by the psABI ([#5849](https://github.com/buster14a/buster/issues/5849)) | Kept in a register |
| --- | --- | --- |
| 32 bytes | AVX | AVX2 |
| 64 bytes | AVX-512F | F, BW, DQ, VL and CD, as in `x86-64-v4` |
| Masks | Never | The same set |

**One set for every mask, `k8` for 2 or 4 lanes included, is stricter than the instructions ask.** `kmovw` and `kandw` need F alone, `kmovb`
DQ, `kmovd` and `kmovq` BW, and a comparison of 16 or 32 bytes VL. It is strict on purpose. Allocation moves, saves and spills masks at
sizes that no operation names, as when it saves a borrowed register with all 8 bytes, so no step behind the verifier has to ask which part of
AVX-512 is there. A target with only a part of the set gets no masks and no 64-byte values, and keeps its vectors of 16 and 32 bytes.

An operation can need more, such as VBMI. The table below says so.

**A function has two sets of features:**

- **What its target allows,** by `-march`, `-m...` and `__attribute__((target))`. These hold on every path.
- **What its builtins name.** RAD calls AVX-512 builtins behind a CPUID check in code for baseline x86-64. These hold
  only where the program put the builtin, and the check can be in the same function.

**Wide values and masks are kept in registers only if the first set allows it.** Allocation adds instructions that the
program didn't write: it saves borrowed registers whole, reloads slots, moves values on edges, loads constants, and
clears upper halves. Those run on paths that no check guards. With this rule all of them follow from the first set.

**A builtin that only the second set covers stays isolated,** as it is today:

- A 64-byte one has its operands in memory and counts as a call (`x86.sys`, `wf_ke_x86_wide`). All its instructions are
  in the builtin's own block.
- A 16-byte one, such as `pshufb` or `sha1msg1`, is one instruction on values that baseline instructions move.
- No pass creates such a row, moves it to another block or runs it speculatively.

The IR's verifier checks an operation against both sets, and a value's type against the first alone. B2's checker allows
an instruction outside the first set only for the builtin that names it. Keeping such a builtin's values in registers
would need the IR to say which blocks a check guards. That is [left open](#left-open).

`WfOptFunc.isa` is the first set, and the binary dump has it from version 3 on. The second has no field yet.

## Rows in the IR

**One table,** `BUSTER_WF_VEC_LIST`, has a line for each operation. It has the name, the shape and the lane's size
already, and gets these columns:

| Column | Read by |
| --- | --- |
| The instruction at 16, 32 and 64 bytes: map, prefix, opcode, W | K-Emit, K-Enc's test against LLVM |
| The features it needs at each width | Verifier, K-Match |
| Whether it is a floating-point operation that can raise a flag | Verifier |
| Which operands can't be `zmm16` to `zmm31` | K-Match |
| Whether the result overwrites the first operand, and whether it must differ from another | K-Match, B2's checker |
| How far an undefined lane spreads | Verifier, interpreters |

**Seven opcodes** join `vec.un` and `vec.bin`. They are appended after the last one on `main`, since opcode numbers never
change. `load.aligned_page` and the three others without a C producer stay as they are.

| Opcode | Operands | Gives |
| --- | --- | --- |
| `vec.un`, `vec.bin`, today's | One or two vectors, masks or integers | Arithmetic, shifts, conversions, permutes of one table, mask logic, moves between masks and integers, a test of a mask, compress and expand |
| `vec.ter` | Three | Fused multiply-add, a blend by a mask, a permute of two tables |
| `vec.cmp` | Two vectors and an active mask | A mask |
| `vec.load` | Address, mask | A vector |
| `vec.store` | Address, value, mask | Nothing |
| `vec.gather` | Base, index, mask | A vector |
| `vec.mask` | The mask of the scatter below it | Nothing |
| `vec.scatter` | Base, index, value | Nothing |

- **The operation** is in the low aux word: the operation, then its immediate, which for a gather or a scatter is the scale of
  its index.
- **A scatter has four operands,** one more than a row, so [its mask has a row of its own](#gathers-and-scatters).
- **An unmasked load or store** is the ordinary `load` or `store` at the type's width.
- **A constant** is one row. A splat is stored once in `.rodata` and
  broadcast. 23% of the intrinsics in Buster's own source make a constant, and clang rematerializes them freely
  ([#1344](https://github.com/buster14a/buster/issues/1344), [#2781](https://github.com/buster14a/buster/issues/2781)).

## The floating-point environment

A widened loop runs operations in lanes that aren't there, and those can raise flags. C allows it while `FENV_ACCESS` is
off: a program that reads the flags then is undefined (C17 7.6.1). Where it is on:

- **`ON` anywhere in a function applies to all of it.** B1 sets a bit in the function's `flags`. When it has lowered the
  body, it puts `F_FP_FENV` on every floating-point row, vector rows included. B1 and the verifier share
  `wf_ir_fp_row`, which also covers conversions and mask-producing comparisons.
- **The mark says that the program itself asked for this operation in every lane.** Only B1 sets it. A pass that copies
  a row keeps it.
- **In such a function the verifier refuses a floating-point row without the mark,** at every width, comparisons that
  give a mask included. So `_mm256_add_ps` is fine there, and a row that a pass widened isn't.
- **A pass that widens** looks at the bit before it starts. K-Gang makes `FENV_ACCESS ON` at a region an error already.
- **Integer division counts as floating point here,** since it is [written with it](#integer-division). In a function with the bit it stays
  scalar. Otherwise the program could read flags that its own division doesn't raise, and where it has unmasked an exception, a divisor in a lane
  that isn't there could trap.
- **A masked operation that the program wrote keeps its mask.** `_mm512_mask_fmadd_ps` raises nothing for a lane that
  isn't there, but an unmasked operation and a blend do: infinity times zero in such a lane raises "invalid". The mark
  doesn't show the difference, since the program did ask for the operation. So in such a function B1 makes one row,
  `vec.masked`, whose list has the sources, the value for the other lanes and the mask. [Its mask goes through
  `k7`](#machine-records). Stage 3 adds the row. Until then B1 refuses a masked intrinsic there.

**B1 knows a masked intrinsic by its function,** not by its code: clang's header writes it as an unmasked operation and
a select, just as a program can write a full addition and then a blend, which has to raise every lane's flags.

The [pragma capture fix](https://github.com/buster14a/buster/issues/6124) keeps a pragma inside the body.
The [S2 gate](../src/tests/compiler/gates_spmd.c) checks both the flags left by integer division and those
raised by an explicit vector division.

## Masks

| Term | Meaning |
| --- | --- |
| Storage width | The bits that survive mask arithmetic and conversions: 8, 16, 32 or 64, by the type |
| Lane count | The bits that an instruction reads: 2 to 64 |
| Active mask | The lanes that take part. **Its bits above the lane count are zero** |

- **An active mask comes from** a comparison, a constant with only lane bits, `a & x`, or `a & ~x`, where `a` is active.
  A plain complement isn't one: of 4 lanes, `00001111` becomes `11110000`. Any other mask may hold anything above its
  lanes.
- **Any and all:** for a mask `p` and the active mask `a`, `any` is `(p & a) != 0` and `all` is `(p & a) == a`. One
  `ktest` gives both, `any` as "not zero" and `all` as "carry". `p` is its first operand in Intel's order. With the
  operands swapped, `all` is wrong in 1,345 of the 4,096 cases with 4 lanes.
- **Conversions:** to and from an integer of the storage width without a change; to a wider mask with zeros; to a
  narrower one by dropping bits. There is no sign extension.
- **In mask registers:** `and`, `or`, `xor`, `not`, `and` with a complement, shifts by a constant, `ktest`. Counting,
  adding and searching go through a general register. The way there and back takes about 10 cycles
  ([#179](https://github.com/buster14a/buster/issues/179)), so K-Match keeps logic in mask registers only if all its
  inputs and uses are masks.

## Lanes that aren't there

[The SPMD contract](spmd.md#lanes-that-arent-there) has two kinds of rows, masked and total. This adds what has to be defined, for the
verifier and both interpreters.

**Masked rows** touch memory, and depend on their mask lane by lane:

- Only the mask's lane bits must be defined.
- Only an active lane needs a defined address, a defined stored value and an access that is allowed.
- An empty mask accesses nothing, whatever the address is.
- A load or a gather gives 0 in the other lanes.

**In every other row** an undefined input makes a result undefined, not the program. How far it spreads:

| Operation | What is undefined in the result |
| --- | --- |
| Lane by lane | The same lane |
| Bit by bit, masks included | The same bit |
| An integer made wider or narrower, a shift by a count for each lane | The bits where the operand's undefined ones go: into every copy, if the sign is one. The lane, if its count has one |
| Blend | The lane, if the operand it takes is undefined there or its mask bit is |
| Permute by an index | The bits that are undefined in the element it takes. The lane, if a bit of its index is that the instruction reads |
| Two halves joined, a half or a quarter taken out | The bits that are undefined there |
| Shift by one count | Every lane, if the count is |
| Compress, reduction, move of a mask to an integer | All of it. A pass has to blend its input first |
| Expand | The lane that takes an undefined element. All of it, if one of the mask's lane bits is undefined |

**What an instruction doesn't read never counts:** the upper bits of an index, and the lanes above those that a conversion takes. So an undefined
element of a permute's table spreads to each lane that takes it, and to none if no index names it. The lanes above a shorter result are 0 and
defined.

## Integer division

**It has no row, because no instruction divides integers lane by lane.** A pass writes it with other rows, through floating point:
`src/tests/compiler/opt/vec_division.c` has them for each width, with and without a sign, and the remainder.

- **No divisor traps while every floating-point exception is masked,** as in C's default environment. A divisor of 0 gives an infinity or a NaN,
  and those convert to some integer. So no divisor has to be replaced in a lane that isn't there, and each quotient depends on its own two
  numbers alone.
- **It raises flags** that a scalar integer division doesn't: "inexact" for most quotients, "divide by zero" or "invalid" for a divisor of 0. So a
  pass may only use it [where nobody can see them](#the-floating-point-environment).
- **How the processor rounds doesn't matter.** The quotients are exact in all four modes.
- **It is 4 to 30 times as fast as a scalar division for each lane.** Cycles for each quotient, over arrays of 16 KB, by a prototype with
  intrinsics ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-vector-arithmetic-6125-2026-12-25)):

| | Through floating point | One scalar division a lane |
| --- | ---: | ---: |
| 64 bits | 1.3 to 1.5 | 6.0 to 7.9 |
| 32 bits | 0.55 | 6.0 |
| 16 bits | 0.20 | 4.0 to 6.0 |

**8, 16 and 32 bits: one division, truncated.** 8 and 16 bits as `f32` in lanes of 32 bits, 32 bits as `f64`, one half after the other. It is
exact because the significand is longer than the dividend: a quotient `a/b` that isn't whole lies at least `1/b` below the next whole number, and
rounding moves it by less than that.

**64 bits: two rounds as `f64`,** each with a quotient that is made slightly too small on purpose. `n` and `b` have no sign here. Each of the two
conversions, the division and the product in `estimate` rounds once:

```text
estimate(n) = truncate(double(n) / double(b) * (1 - 2^-50))

q0 = estimate(a)         r0 = a  - q0 * b
q1 = estimate(r0)        r1 = r0 - q1 * b
r1 >= b:  quotient q0 + q1 + 1, remainder r1 - b                   else: q0 + q1 and r1
```

Signed numbers go through their magnitudes. The quotient is negated if the signs differ, and the remainder has the dividend's.

**Why it is exact,** with `u = 2^-53`. A rounding is off by at most `u` to nearest, and by less than `2u` down, up or towards 0. `1 - 2^-50` is
`1 - 8u`.

1. **No estimate is too large.** Before it is truncated, it lies between `(1 - 14u) * n/b` and `(1 - 2u) * n/b`:

   | Rounding | More than | Less than | Since |
   | --- | --- | --- | --- |
   | To nearest | `1 - 12u` | `1 - 4u` | All four are off by `u` at most, either way |
   | Up | `1 - 10u` | `1 - 2u` | Three make it larger by less than `2u`. The divisor's makes it smaller |
   | Down, towards 0 | `1 - 14u` | `1 - 6u` | The other way round |

   This holds for any `n`, so in both rounds. What is left is never negative, and every estimate fits in 64 bits.
2. **After the first round** `r0 < b + 14u * a < b + 28672`. Truncating takes less than 1 off the quotient, which leaves less than `b` more, and
   `a < 2^64`.
3. **After the second,** for the same reason, `r1 < b + 14u * r0 < 2b`. So at most 1 is missing, and the last step adds it.

Without the factor in either round, with one round or without the last step, some quotients are wrong. The tests plant each of these four mistakes,
which numbers next to powers of two show, and divide in all four modes.

## Machine records

B2 keeps its two records, `WfOptMop` and `WfOptPhysMop`, and **its numbers stay below 128.** All 128 are taken, and its
tables have 128 entries. 101 was `AGG_STORE`, which K-Match no longer selects since #5829. The version of a dump of machine operations
(`wf_opt_b2_test --dump-mop`) says which of the two it means:

| B2's number | Sources, in order | The rest |
| --- | --- | --- |
| 127 `VEC` | One to three registers, a mask last | The operation and its immediate in `imm32` |
| The same with `HAS_MEM`, for memory under a mask | Load: base, index, mask. Store: base, value, mask. Gather: base, index. Scatter: base, index, value | The operation in `imm32`, with the scale of a vector of indexes as its immediate. In `cc_scale` the scale of a load's index, or the size of that vector. The displacement in `disp` |
| 101 `MASK_IN` | A mask, its spill slot or a constant | Writes `k7` |

- **Memory operations have no number of their own.** The operation says what it does, and the flag that every record with an
  address has says the rest.
- **At most three sources, the mask included.** So a masked store whose address has an index gets an `lea` first. A
  fused multiply-add under a mask is followed by a blend, except for `vec.masked`. A masked load reads its base, index
  and mask, and nothing else.
- **`vec.masked` takes its mask from `k7`:** a `MASK_IN` right before it, then a `VEC` with up to three other sources
  and a bit in `imm32`'s third byte that says so. The other lanes keep `v_src0` or become 0. The checker treats `k7` as
  it does for a scatter.
- **A result that overwrites a source overwrites `v_src0`.** K-Match chooses which operand that is, and so the form: `vfmadd231` over the sum or
  `213` over a factor, `vpermi2` over the index or `vpermt2` over the first table. No form writes over the second table. The operand's number in the
  row is the immediate, and the others keep their order (`wf_ir_vec_place`). K-RA then needs no table for it, and copies a value that lives on.
- **Which one K-Match takes** (`wf_b2_soa_written_over`), the sum before the factors and the index before the table:
  1. One that ends there, which costs nothing. In a loop that is one that the loop itself makes. One from in front of it, or a variable's, may
     be needed on the next turn and comes second.
  2. A constant that nothing else needs. It is loaded for this row anyway.
  3. Any other, which takes a copy.
- **A sum that goes on in a variable's register** is known only later, when K-Match joins results with their variables. There it turns the
  operation around if it has to (`wf_b2_soa_write_over`).
- **A permute whose only variable is its second table** can't write over it. The pass that makes the row can: with the tables exchanged and one bit
  of each index flipped, the variable is the first one.
- **A memory operand of `VEC`** is to replace its last source before the mask: a spill slot, an address with room for
  its registers among the three, or a constant of the function. `HAS_IMM` beside `HAS_MEM` means one element, repeated. Nothing uses this yet.
- **Never a symbol,** since `imm32` holds the operation. A global's address goes through an `lea`. For a constant of the
  function, `MEM_RIP` is set and `disp` is its number.

**K-Emit turns these into K-Enc's own numbers,** 192 to 255, as it does for 128 to 148 today. S1's encoder defines them:
the number and `cc_scale`'s top two bits name the instruction, the rest of `cc_scale` holds the scale, "zero the other
lanes" and the mask register, and `width` is the length in bytes.

## Registers

| Numbers | Registers | Used for |
| --- | --- | --- |
| 0 to 15 | General | As today |
| 16 to 31 | `zmm0` to `zmm15` | Scalars and 16-byte values. Wide values that need them or don't fit above |
| 32 to 39 | `k0` to `k7` | Masks in `k1` to `k6`. `k7` for gathers and scatters, `k0` for moves on edges |
| 48 to 63 | `zmm16` to `zmm31` | Wide values first, in functions with AVX-512 |

`BUSTER_WF_B2_PHYS_REG_COUNT` is 64, so a location from 64 on is a spill slot. A set of registers still fits 64 bits.

- **The upper half is a preference, not a rule.** In [#3826](https://github.com/buster14a/buster/issues/3826) it removed
  all 4.63 million `vzeroupper` that speedtest1 ran. Forcing it cost 1,516 more spills.
- **Some operands can only be in the lower half,** such as `vpmovmskb`'s, which has no EVEX form. That is one bit for
  each value, from K-Match. Only the path for vectors and masks reads it (`wf_b2_soa_alloc_non_gpr`). One more check in
  the loop for general registers costs K-RA 2.5 to 5% ([#5680](https://github.com/buster14a/buster/issues/5680)).
- **`k7` is reserved in every function with masks.** Giving it to functions without a gather isn't worth the code: in
  clang's build of `buster-cc`, 1 of 1,406 functions uses all seven masks and 7 spill one.
- **A mask can be evicted,** as a vector can: one that a loop needs pushes out one that it doesn't.
- **A result that overwrites a source shares a register with none but `v_src0`.** A register is free only after its value's
  last use, so K-RA keeps this already. `wf_b2_soa_emit_slow` relies on it: it copies `v_src0` to the result's register
  first. A gather's result shares none at all, and the checker has to require that.
- **Any other result** may take the register of a source that dies there. K-RA does that only if no register is free
  (`wf_b2_soa_dying_lane`).
- **A wide constant and a constant mask** weigh what their uses weigh when K-RA picks what to evict (`wf_b2_soa_vector_cost`). Every
  other constant weighs nothing, and so a loop would load its table again on each turn.

The same holds for a [home](commands/wavefront-optimizer.md#homes-5601), which stands for a variable's phis: it has one type, so
one class, one width and one size of slot.

## Borrowing and edges

An operation whose operands are all in slots borrows registers for the time it runs.

- **A borrowed register is saved whole,** whatever it is borrowed for: 8 bytes for a general register or a mask, and for
  a vector register 16 bytes, or the size of a wide slot in a function that has wide values. Saving less loses the upper
  half of a value that isn't part of the operation, which happened with 16-byte ones
  ([#6100](https://github.com/buster14a/buster/issues/6100)).
- **Masks need emergency slots too,** because `k0` can't be a write mask.
- **For a wide value,** borrow from `zmm16` to `zmm31` first (`wf_b2_first_reg`).
- **At most four registers** are borrowed by one operation: a masked comparison takes two vectors and two masks. There
  is room for six (`BUSTER_WF_B2_BORROWED`).

**On an edge,** values move between registers and slots all at once:

- **`k0` carries a mask from slot to slot,** and does nothing else.
- **A cycle is broken through an emergency slot,** for masks as for vectors. `k0` can't hold the saved mask as well: a
  cycle can contain a move from slot to slot, which would overwrite it. The experiment's checker found this.
- **A vector register is borrowed once for an edge,** not once for each move: one that none of the moves left reads or
  writes is saved for all of them. While there is none, each move saves one for itself.

## Gathers and scatters

Both read their mask register and clear it.

| Layer | A scatter |
| --- | --- |
| IR | `vec.mask`, then `vec.scatter` with base, index and value |
| K-Match | `MASK_IN`, then `VEC` with base, index and value |
| K-RA | Two records of at most three sources, at two positions |
| Machine | `k7` is written, read and cleared |

**Why two rows in the IR.** The list that calls have would hold four operands. But the passes find it by asking whether a row is a
call, at about 80 places in 14 files, some of them in hot loops. No value links the two rows, so these are their rules:

1. **They stand in one block,** and between them only constants, addresses and copies of values: what a pass makes where it is
   needed. None of these can become a call or write `k7`. Everything else is refused, a gather, a second mask and a call
   among it.
2. **Both are roots, as a store is.** Liveness keeps both or, in a block that can't run, neither.
3. **A pass that copies, moves or deletes one does so with both.** Today they are only copied, block by block and in order.
4. **The IR's verifier checks the first rule** (`wf_ir_may_split_scatter`) and the mask's type: `k16` for 16 lanes, `k8` for fewer.
   It can't check more, since a `k8` doesn't say how many lanes it was made for.
5. **B2's checker follows `k7`,** by the mask that the IR's `vec.mask` names, and not by what K-Match made of it.

**What each pass does with the two rows,** and the test that shows it:

| Pass | The pair | Test |
| --- | --- | --- |
| B1's finish, `wf_opt_ssa_finalize` | Copied: each block's rows in their order | `inlined_scatter` |
| The inliner | Copied with its block, or left out with it if an argument says that the block doesn't run. What it makes anew for the scatter stands between the two | `inlined_scatter` has all three |
| Homes to SSA, `wf_opt_homes_to_ssa`, only for T1, T3 and tests | Copied in order, with other operands | The `_rebuilt` twins, 132 functions |
| K-LiveDCE | Both live, or in a block that can't run neither | The functions with the pair around row 64, and `scatter_in_dead_block` |
| K-Match | One operation each, in order. Constants, addresses and copies between them stay there or go into an address | All functions with a scatter |
| K-RA | Reloads may come between the two, and nothing that writes `k7` | The forms with slots, and those with more values than registers |
| Text and dump | Two rows like any others | `vector_operations` |
| T1, T3 | They only look, and take no loop with such a row: T1 gives up at one, and T3's lists have them | `scan_effects`, for T3 |
| `--dump-enc`, `tests/compiler/opt/finalize.c` | Refuses the function, as any with a mask | `wf_opt_b2_test --self-test` |

**Lanes may overlap:** two at one index, or in part, where the scale is smaller than the element.

- **A scatter writes them from the lowest lane to the highest.** A byte that several lanes write gets the highest one's. The processor
  promises that order for lanes that overlap, in part too, and none for the others (Intel's manual, `VPSCATTERDD`). One thread can't see
  the difference.
- **A gather** reads its lanes in any order.
- **A scalar access to the same bytes** comes wholly before or behind all lanes of a row, as the rows stand: stores and scatters are
  barriers for loads, and B2 takes none past them. For another thread the lanes are separate accesses, and none is atomic.
- **A lane that isn't there** has no place in the order.

A gather is one row, and in B2 the same with a result. **It can't zero lanes itself:** `{z}` on a gather is an invalid instruction. So
K-Emit clears the result first. The result must not be the index's register, or that would clear the index.

The checker puts the mask's value in `k7` at `MASK_IN`, requires it at the gather or scatter, and then empties `k7`. So
a second one without its own `MASK_IN` is refused.

## Calls and upper halves

No vector or mask register survives a call by the psABI, so whatever lives across one is in a slot.

`wf_ke_x86_wide` runs the 64-byte builtins of today (`vpcmpub`, `vpermi2b` and a masked `vmovdqu8`) and writes `zmm16`
to `zmm18` and `k1`. It **counts as a call** for K-RA today, and that stays: nothing wide and no mask is in a register
across it.

**A function is dirty** if it wrote more than 16 bytes to one of `zmm0` to `zmm15`. That includes its parameters, the
results of its calls, borrowed registers and moves on edges. So it is known only once the edges are resolved. Only a
function whose target has AVX can be dirty. Two things depend on it:

**1. `vzeroupper`** clears the upper halves for code that follows. Leaving it out is never wrong. Putting it in is wrong
where a wide argument or result is in a register:

| In a dirty function, before | It is left out if |
| --- | --- |
| A call | The call **passes** a wide value in a register. If it only returns one, `vzeroupper` stays |
| A return | The function **returns** a wide value in a register. If it only takes one, `vzeroupper` stays |

K-Emit finds both out by itself. Its first pass over the records sees every write and every argument, those of the edges
too (`wf_ke_wide_needs`), so B2 reports nothing and the records need no bit for it. Library calls that K-Emit makes itself
(`wf_ke_call`, for `memcpy` or `__divti3`) pass nothing wide, and get it in every dirty function.

**2. VEX forms for scalars,** [which come last](#what-is-built). An SSE instruction keeps the upper bits of its result's register, so it waits for that
register's last writer. In a dirty function, scalar and 16-byte SSE instructions take their VEX forms. The registers and
the two-address code don't change. K-Enc does it for the instructions that it has forms of, and K-Emit for those that it
writes as bytes (`wf_ke_sse_map`). The `sha` ones have no VEX form and stay. On four kernels that mix wide and scalar
work, SSE took this many times as long as VEX:

| | 64 bytes | 32 bytes |
| --- | ---: | ---: |
| `axpy`, with a scalar rest | 1.44 | 1.24 |
| `dot`, with a scalar rest | 1.41 | 1.13 |
| `poly`, with a scalar rest | 1.75 | 1.27 |
| Wide and scalar work in every turn | 1.13 | 1.14 |
| **Geometric mean** | **1.42** [1.36, 1.48] | **1.19** [1.10, 1.29] |

With the wide work in `zmm16` to `zmm31`, SSE is within 1% of VEX. So every function with 32-byte values needs this on
an AVX2 target, and few do with AVX-512.

## The stack

```text
rbp ->  saved registers
        local objects
        16-byte slots: scalars, masks, 16-byte vectors, and their emergency slots
        K-Emit's own areas
        ...  up to 63 bytes, from rounding rsp down
        wide slots, and their emergency slots
rsp ->  outgoing arguments
```

- **16-byte slots** keep today's displacements from `rbp`. A one-byte displacement reaches 8 of them, where it would
  reach 2 of 64 bytes, and `wf_b2_soa_color_spills` puts the 8 hottest there.
- **Wide slots** are all of one size, 32 or 64 bytes, by the function's widest value. Slot `j` is at
  `rsp + outgoing + j * size`, where `outgoing` is rounded up to a multiple of `size` (`wf_ke_wide_needs`).
- **`rsp`** is rounded down after `sub rsp` to a multiple of 16, of `size`, and of what the arguments need.
  `wf_ke_align_stack` does this for arguments today. The prologue up to `sub rsp` doesn't change, because `.eh_frame` is
  read from it.
- **Aligned, because it pays where spills are hot:** a tile of a matrix product with 36 live sums takes 1.28 times as
  long [1.24, 1.32] with its slots 16 bytes off. The compiler itself, built to spill as K-RA does, loses 0.4%.
- **With `alloca` or a variable length array,** `rsp` moves. Then wide slots lie below the 16-byte ones, from `rbp`,
  unaligned. All wide spills use unaligned moves, which cost nothing extra on an aligned address.
- **Locals aligned to more than 16 bytes** go above the wide slots. Until a stage needs that, `wf_ke_unsupported`
  refuses them, as today.

**How B2 names a wide slot.** Only K-Emit knows `outgoing`, so B2 writes `j * size` as the displacement of slot `j`, and
K-Emit adds the rest. A slot of 16 bytes always has a negative one, so one of zero or more is a wide slot.
**This holds only for accesses to spill slots:** `SPILL_STORE`, `RELOAD_LOAD`, a folded spill, and an argument,
parameter or mask taken from its slot. An ordinary access to a local can have a positive displacement: `a[5]`
of an array of 4, in a branch that never runs. The checker and the interpreter work with B2's numbers and need no
`outgoing`.

## The encoder

EVEX's four prefix bytes fit bytes 0 to 3 of an instruction's 16-byte lane, so branch relaxation and packing don't
change.

- **No second scalar encoder.** A job asks once whether it has a vector or mask record. If so, today's loop runs with
  those records blank, and a separate function then fills their lanes alone. Other jobs run today's code.
- **The lane's last eight bytes** are a copy of `disp` and `imm32` (`wf_opt_enc_lanes`). That function has to rewrite
  them: a one-byte displacement counts in units of the operand's size, and an immediate byte isn't where `imm32` starts.
- **A memory operand relative to `rip` has no immediate byte beside it.** `wf_opt_enc_places` takes the displacement as
  an instruction's last four bytes. So K-Emit doesn't fold a constant into an operation with an immediate.
- **VEX forms of SSE instructions** are chosen once for a function, see [above](#calls-and-upper-halves). The extra
  operand is the result's own register where the SSE form reads it, and none for a load, a store or a copy.
- **`c_wavefront_opt_enc_wide.c` is gone (#5525).** Its tables, silicon checks and LLVM MC comparison live in K-Enc
  (`compiler/opt/x86_64/enc.c`, `tests/compiler/opt/x86_64/enc.c`,
  [#2924](https://github.com/buster14a/buster/issues/2924)).

## Worked cases

Each is a test of stage 1. The code of the first four is the experiment's, and was run; the others are written by hand
and assembled.

**1. A scatter with everything spilled, and its mask used again.** All six masks and every vector register hold values
that are needed later.

```text
kmovw     -32(%rbp), %k7               MASK_IN: from the mask's slot, which keeps it
movq      %rax, -128(%rbp)             borrow a general register for the base
movq      -16(%rbp), %rax
vmovdqu64 %zmm16, 512(%rsp)            borrow two vector registers, saved whole
vmovdqu64 0(%rsp), %zmm16
vmovdqu64 %zmm17, 576(%rsp)
vmovdqu64 64(%rsp), %zmm17
vpscatterdd %zmm17, (%rax,%zmm16,4){%k7}      62 e2 7d 47 a0 0c 80
vmovdqu64 576(%rsp), %zmm17            and back, in reverse
vmovdqu64 512(%rsp), %zmm16
movq      -128(%rbp), %rax
```

A second scatter begins with its own `kmovw` from the same slot.

**2. A gather with everything spilled.** As above, with the result in a borrowed register that is cleared, and then
stored in the result's slot:

```text
vpxord     %zmm17, %zmm17, %zmm17             62 a1 75 40 ef c9
vpgatherdd (%rax,%zmm16,4), %zmm17{%k7}       62 e2 7d 47 90 0c 80
```

**3. A comparison under a mask with all masks alive.** The most that one operation borrows:

```text
vmovdqu64 %zmm16, 512(%rsp)
vmovdqu64 0(%rsp), %zmm16
vmovdqu64 %zmm17, 576(%rsp)
vmovdqu64 64(%rsp), %zmm17
kmovq     %k1, -176(%rbp)
kmovw     -16(%rbp), %k1
kmovq     %k2, -192(%rbp)
vpcmpgtd  %zmm16, %zmm17, %k2{%k1}
kmovw     %k2, -128(%rbp)              then the four registers come back
```

**4. A cycle of masks on an edge,** with moves from slot to slot inside it:

```text
kmovw     -48(%rbp), %k0               the cycle's saved mask, to the emergency slot
kmovw     %k0, -400(%rbp)
kmovw     -16(%rbp), %k0               a move of the cycle, from slot to slot
kmovw     %k0, -48(%rbp)
...
kmovw     -400(%rbp), %k0
kmovw     %k0, -32(%rbp)
```

The same edge has cycles of 8-, 16- and 64-byte values, all in slots, while the register it borrows holds 64 bytes.

**5. A masked store with an index, and a masked load at the end of a page.**

```text
leaq      64(%rdi,%rcx,4), %rax
vmovdqu32 %zmm16, (%rax){%k1}                 62 e1 7e 49 7f 00
vmovdqu32 64(%rdi,%rcx,4), %zmm17{%k1}{z}     62 e1 7e c9 6f 4c 8f 01
```

The load's inactive lanes are on a page that can't be read. The interpreter accepts it, and it doesn't fault. The last
byte is the displacement, 64 bytes as one unit.

**6. Any and all with 4 lanes.** `p` is a comparison under `a`, and `q` is "not `p`, among `a`":

```text
vcmpltpd  %ymm17, %ymm16, %k1{%k2}            62 b1 fd 22 c2 c9 01
kandnb    %k2, %k1, %k3                       c5 f5 42 da
ktestb    %k2, %k1                            c5 f9 99 ca     any: jne    all: jb
```

Also with 2 lanes, with an active mask that is empty, and with one from a partial last turn.

**7. A fused multiply-add and a permute of two tables whose three operands all live on:**

```text
vmovdqa64   %zmm18, %zmm19                    a copy of the sum, which is written over
vfmadd231ps %zmm17, %zmm16, %zmm19            62 a2 7d 40 b8 d9
vmovdqa64   %zmm17, %zmm19                    and of the index
vpermi2d    %zmm18, %zmm16, %zmm19            62 a2 7d 40 76 da
```

A loop's `s += x[i] * y[i]` is one `vfmadd231ps` on each turn, without a copy.

**8. Upper halves.** Four callees: one takes a wide value, one returns one, one does both, one does neither. Each is
called from a function that is dirty only through a borrowed register. `vzeroupper` comes before the second and the
fourth. The same four as functions: before the return of the first and the fourth. `wide_abi.c`, which pairs our code
with clang's and gcc's, gets them.

**9. A value for the lower half** (`vpmovmskb %ymm3, %eax`) while `zmm0` to `zmm15` are all taken. K-RA evicts one of
them, though the upper half is free.

**10. Values across a call and across `_mm512_permutex2var_epi8`.** Wide values in `zmm16` to `zmm18` and a mask in `k1`
are the ones that K-RA would lose if the builtin weren't a call.

**11. `FENV_ACCESS ON` in one block of a function.** `_mm256_div_ps` in another block compiles. The same row without its
mark, as a pass would make it, is refused, and so is a comparison that gives a mask. With `_mm512_mask_fmadd_ps` (stage
3), the program clears the flags, runs it with infinity times zero in one lane, and reads them:

| Mask | "Invalid" | Result |
| --- | --- | --- |
| Every lane but that one | Not raised | The first source in that lane |
| That lane alone | Raised | NaN there, the first source elsewhere |
| Empty | Not raised, and no other flag | The first source |
| A full operation, then a blend that drops the lane | Raised | As in the first row |

The processor's own masked instruction is the oracle. Clang 23.1.8 raises the flag in every row, at `-O0` too, and gcc
in the second alone.

**12. Builtins behind checks, in a function for baseline x86-64:**

```c
for (...) { ... }                             // more than 16 doubles, a 16-byte vector and an __int128 stay alive
if (has_avx2) { ... }                         // a 32-byte builtin, and new values for some of them
for (...) { ... }
if (has_avx512)
{
    _mm512_storeu_si512(out, _mm512_permutex2var_epi8(a, table, b));
}
for (...) { ... }                             // the values from both sides are joined here
```

The scalar loops borrow registers, spill, and move values on every edge. **Outside the two builtins' blocks, the
disassembly has no instruction beyond baseline.** The function gives clang's results with both checks on, with each one
alone and with none. An emulated CPU without AVX runs it with none, so that a wide save on that path would fault.

The same function for `x86-64-v3` keeps its 32-byte values in registers and saves those whole. The AVX-512 builtin alone
stays isolated, and no instruction outside its block goes beyond v3.

## What stage 1 runs into

Places on `main` that what is left of stage 1 has to change, by file (`compiler/opt/...`):

| File | What |
| --- | --- |
| `codegen.c` | `wf_opt_codegen_append` aligns a function's constants to 16 bytes, so a wide one that is loaded whole can cross a line |
| `b2.h` | `wf_b2_type_is_wide` means `__int128` and `long double` |

`enc_wide.c` and `wf_opt_enc_wide_test.c` were removed in #5525 once Bake-Off B4 selected K-Enc
(`compiler/opt/x86_64/enc.c`).

## Stages

| | Work | Who | Gate |
| --- | --- | --- | --- |
| **1a** | Registers, both sizes of slots, saves at whole width, eviction of masks, the checker's rules, a fixture for values across `wf_ke_x86_wide`. No new operations | S1 | The objects of SQLite, Lua and RAD byte for byte the same. Compile time within 1% |
| **1b** | The table, the features, masks, K-Emit, K-Enc, both interpreters, `vzeroupper`, and VEX forms if stage 2 needs them | S1 | S1's gate in [the SPMD contract](spmd.md#milestones), and the cases above |
| **2** | Loops: K-Gang ([#6082](https://github.com/buster14a/buster/issues/6082)) and the loop vectorizer ([#6091](https://github.com/buster14a/buster/issues/6091)) | Their own plans | Theirs |
| **3** | C's `__m256i`, `__m512i`, vector types and builtins in registers, on [#5849](https://github.com/buster14a/buster/issues/5849)'s convention, and `vec.masked`. After inlining ([#6090](https://github.com/buster14a/buster/issues/6090)), since each `_mm512_add_epi32` is a call until then | Unclaimed | #5994's 32-byte loop at most 1.25 times clang's cycles at the same `-march`. It is 7.7 times today, both for baseline |
| **4** | More blends folded into their operations. Three-operand forms for scalars with AVX | Unclaimed | Runtime on the 9700X |

Every stage keeps 1a's gate for code without wide values. Stage 1a has no other effect to measure than its compile time.

## What is built

[#6125](https://github.com/buster14a/buster/issues/6125) has the pull requests of stage 1:

| | Adds |
| --- | --- |
| #6143, #6146 | The encoder, and the native runs of the generated functions |
| #6262 | Stage 1a without masks, and from 1b the moves, the calls and `vzeroupper`. It computes nothing with wide values, so that a mistake in the allocator or the frame, which silently loses half of a value, is looked for alone |
| #6324 | The table, one vector operation for each scalar one that works lane by lane without a mask, and wide constants |
| #6351 | Masks as values, comparisons and blends. They come before memory under a mask because the two fail in different ways: a mistake in the allocator loses a mask, and one in a masked store writes where nothing may be written |
| #6406 | Loads, stores, compress, expand, gathers and scatters under a mask |
| The next | Shifts by a count for each lane, conversions, minima and maxima, fused multiply-adds, square roots, roundings, permutes, two halves joined. Integer division, written with these |
| Last | VEX forms, if a loop of stage 2 shows that it needs them. SPMD code is for AVX-512, where wide values go to `zmm16` to `zmm31` first |

Where it went another way than this text first said:

- **The table names an instruction of the encoder's list** for 32 and 64 bytes, not its map, prefix and opcode. That list has
  those and the features too, so the verifier asks it (`wf_vi_has`), and the two can't disagree.
- **Two kinds of operations:** a baseline instruction on 16 bytes overwrites its first operand, and all others write to a register
  of their own. New operations are of the second kind on 16 bytes too.
- **A constant** can stand wherever a value can: as an operand, an argument, a stored value, a result, and the first value of a
  phi or a home. It isn't tied to the entry block.
- **Of two NaNs** either may come out of a wide sum or product, and both interpreters know that.
- **A comparison always has its active mask as an operand.** "Every lane" is a constant there, not a mark in the operation's word: the
  passes read all operands of a row without looking for one that isn't there. K-Match leaves the constant out.
- **Scalar operations on masks are gone from the IR,** which took `add` to `not` on them. One way to write each operation is enough, and
  nothing behind the IR knew them.
- **A test of a mask** gives an `i1`, as `icmp` does. It is `vec.bin`'s, with no opcode of its own.
- **A scatter was to be one row** with the operand list that calls have. It is [two rows](#gathers-and-scatters), and its two records
  in B2 are as planned.
- **Memory operations were to have a machine record of their own,** `VEC_MEM`. They are `VEC` with an address.
- **Integer division was to be a row of its own,** guarded against a divisor of 0. It is [written with others](#integer-division), which need no
  guard.
- **No operation takes an operand from memory yet,** but for those that load or store. A constant, a load and a spill slot are instructions of
  their own, until a loop of stage 2 shows what that costs.
- **What a mask must not have** is an undefined lane bit, for compress and expand as well, or all of their result is undefined.
- **The mark for floating-point operations** (`F_FP_FENV`) comes with the first pass that widens one.
- **K-Emit decides about `vzeroupper` alone,** without a report from B2 and without a bit in the records.
- **A value of up to 8 bytes on an edge** goes from slot to slot through a register of its own class, as before, and not
  through a general one.
- **SSE beside wide values stays SSE** until the VEX forms are there. That is right and slow, and nothing makes such code
  yet.

## Evidence

| Decision | From |
| --- | --- |
| Records of at most three sources, `MASK_IN`, saves at whole width, `k0` on edges | A throwaway copy of the optimizer. Nine functions give plain C's results in 20,000 random runs each, with wild addresses in lanes that aren't there. The checker refuses 15 planted faults |
| Two sizes of slots don't change scalar code | The same copy gives the same output for 407 fixtures, `sqlite3.c` and Lua's 34 files |
| Aligned slots, VEX forms | 25 pairs at each of four placements, two runs, rules pushed before timing. An interval above has 95% confidence |
| `k7` reserved | Clang's `-O3` build of `buster-cc`: of 1,406 functions, 331 use wide registers, 248 masks, 12 more than 16 wide registers and 1 all 32 |
| Slots from `rbp` for the hottest values | `wf_b2_soa_color_spills`, [#3826](https://github.com/buster14a/buster/issues/3826) |

**What it doesn't show.** The copy was tested on nine functions built for it, and its code was printed by a harness, not
by K-Emit. `vec.masked` wasn't in it. No compile time was measured. The kernels for the timings are small, and how often
real code puts wide and scalar work side by side isn't known.

## Left open

- **Builtins behind a check, with their values in registers.** The IR would need the blocks that a check guards, and
  every move that allocation adds would have to respect them. RAD's builtins stay isolated until then.
- **Which blends to fold.** A merge under a mask needs a fourth source in most operations. `k7` could hold it, but the
  move there costs as much as the blend.
- **Scalars and 16-byte values in `zmm16` to `zmm31`.** They need EVEX forms, one or two bytes longer.
- **Two sizes of wide slots in one function.** 32-byte values take 64 bytes in a function that also has 64-byte ones.
