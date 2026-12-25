# Register allocation in `buster-wf-opt`

**Status: a design with measured prototypes** ([#5620](https://github.com/buster14a/buster/issues/5620)). Step 1 is
[built](https://github.com/buster14a/buster/pull/6448). Which of the others are built, and when, is the owner's decision. Measurements are
in [this design's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-registers-5620-2026-12-25):
instructions from callgrind, cycles from the Ryzen 7 9700X.

K-RA gives a value one register for its whole life, or a stack slot. Two rules make that expensive:

- **A call is a wall.** A value alive over any call may only have `rbx` or `r12` to `r15`. Once those five are taken it lives in memory
  everywhere, also on paths that never call.
- **A loser loses everywhere.** Each use loads a value from its slot again, even twice in one block.

## Contents

- [What allocation costs today](#what-allocation-costs-today), [the steps](#the-steps) and [what they save](#what-they-save)
- [Timing generated code on Zen 5](#timing-generated-code-on-zen-5)
- [Step 1: loops in one sweep](#step-1-loops-in-one-sweep), [step 4: calls have a price](#step-4-calls-have-a-price),
  [step 2: a declaration starts afresh](#step-2-a-declaration-starts-afresh), [step 3: two leaks](#step-3-two-leaks)
- [What each register holds](#what-each-register-holds), [what was dropped](#what-was-dropped), [the compile budget](#the-compile-budget),
  [tests](#tests), [traps](#traps), [found on the way](#found-on-the-way)

## What allocation costs today

In % of all instructions that the program runs. A copy, a load or a store is one instruction:

| Why K-RA adds it | Lua, 5 scripts | speedtest1 | `radbin` | `radlink` |
| --- | ---: | ---: | ---: | ---: |
| Loads and stores of values alive over a call | 2.3 | 8.6 | 0.7 | 2.6 |
| Loads and stores of any other value | 0 | 0 | 0 | 0 |
| Registers saved and given back at calls (`push`, `pop`) | 5.0 | 3.5 | 6.6 | 4.9 |
| Copies in front of operations that overwrite an operand | 3.8 | 1.1 | 2.5 | 2.0 |
| Constants and addresses made again | 0.9 | 0.2 | 2.2 | 1.3 |

**Registers never run out for any other reason than a call.** Both large interpreters, `sqlite3VdbeExec` and `luaV_execute`, keep their jump
tables today and with every step below.

## The steps

| Step | What | Status |
| --- | --- | --- |
| 1 | Loops are found in one sweep, without dominators. It pays for the others' compile time | Built |
| 4 | Calls have a price instead of being a wall | Proposed first, the main gain |
| 2 | A variable declared without a value has none, also when a loop comes by again | Proposed second |
| 3 | Two leaks: values that end too late, and loads that are repeated | Proposed last, for what is left of the budget |
| 5 | A register for a part of a value's life | Dropped |

The steps keep their numbers from the approved plan.

## What they save

**The three steps take 2% to 3% off Lua and 4% to 5% off speedtest1, and leave RAD's tools as they are.** Each step has a complete
prototype, so every version really ran. User cycles, in % of today's, with the standard error of the mean over twelve builds:

| | Builds | Lua, 5 scripts | speedtest1 | `radbin` | `radlink` |
| --- | --- | ---: | ---: | ---: | ---: |
| **Steps 4, 2 and 3** | seeded | **-2.9 ±0.3** | **-4.2 ±0.2** | -0.4 ±0.3 | +0.4 ±0.3 |
|  | plain | **-1.9 ±0.4** | **-5.0 ±0.2** | +0.6 ±0.4 | +0.6 ±0.4 |
| Step 4 alone | seeded | -1.6 ±0.4 | -3.8 ±0.2 | -0.6 ±0.4 | -0.8 ±0.6 |
|  | plain | -0.6 ±0.3 | -3.8 ±0.2 | -0.7 ±0.3 | +0.1 ±0.4 |
| Steps 4 and 2 | seeded | -2.5 ±0.3 | -3.6 ±0.2 | -0.8 ±0.3 | -0.1 ±0.4 |
|  | plain | -2.0 ±0.3 | -4.0 ±0.4 | -0.4 ±0.4 | +0.1 ±0.4 |
| Step 2 alone | seeded | -1.4 ±0.2 | +0.3 ±0.2 | -0.1 ±0.3 | +0.5 ±0.3 |
|  | plain | -1.5 ±0.4 | +1.3 ±0.3 | -0.2 ±0.3 | -0.2 ±0.4 |
| Step 2 on top of 4 | seeded | -0.9 ±0.3 | +0.2 ±0.2 | -0.2 ±0.2 | 0.0 ±0.6 |
|  | plain | -1.2 ±0.3 | -0.3 ±0.1 | +0.2 ±0.4 | -0.1 ±0.4 |
| Step 3 on top of both | seeded | -0.4 ±0.3 | -0.6 ±0.2 | +0.4 ±0.3 | +0.6 ±0.3 |
|  | plain | +0.1 ±0.3 | -1.0 ±0.3 | +1.0 ±0.4 | +0.5 ±0.5 |

- **Seeded builds** differ in placement and in the number of stores ([why](#timing-generated-code-on-zen-5)). They say what a step is worth,
  whatever later changes do to those numbers.
- **Plain builds** differ only in placement. They are what would ship.
- **Step 2 is for interpreters.** Lua's `arithmetic` takes 5% to 6% fewer cycles with it alone. It comes behind step 4, because alone it
  makes speedtest1 slower in plain builds. On top of step 4 it doesn't.
- **Step 4 is for programs like SQLite.** 8.6% of speedtest1's instructions load and store values alive over a call. `radbin` and `radlink`
  have few of those.
- **Step 3** is only worth something to speedtest1, 0.6% to 1.0% of its cycles for 1.2% of its instructions. That's why it comes last.
- **Lua's scripts with all three,** seeded and plain: `arithmetic` -7.5 ±0.4 and -7.6 ±0.3, `calls` -0.7 ±1.2 and **+6.8 ±0.6**, `closures`
  -5.6 ±0.7 and -2.9 ±1.1, `strings` +0.7 ±0.6 and +0.3 ±0.5, `tables` +0.5 ±0.7 and -1.3 ±1.1.
- **clang `-O2` is still far.** It needs 901 M cycles for the scripts and 1,211 M for speedtest1, against 1,300 M and 1,600 M today.
- **Instructions:** 2.9% fewer on Lua, 4.9% on speedtest1, 1.3% on `radbin` and `radlink`. The code gets 1% to 2% smaller.

**Both kinds of builds have to keep #5620's limits,** 1.01 of `main` for speedtest1, `radbin`, `radlink` and Lua's scripts together. A
single script may take 1.02. If one is slower than that only in plain builds, as `calls` is here, then `main`'s code has to show the same
slowdown when it gets a few stores without a purpose. That proves that it's the number of stores, and the owner decides with both numbers at
hand.

Each version gives the same output as today and passes B2's checker. 1,024 of Csmith's programs were right, each with one version or more.

## Timing generated code on Zen 5

**In a loop of one store, some others and a load of the first one's value,** the value costs nothing as long as fewer than 16 other stores
lie in between. From 16 on it takes about 8 cycles. Every store counts, also a `push` and the return address of a `call`. That's what one
microbenchmark shows on the 9700X, not a rule that AMD documents.

**So the time of a small loop depends on how many stores it makes,** and not only in one direction. Lua's `calls` makes 35 stores for each
call of a Lua function. With one store more or three fewer it's 8% slower, wherever on the path they stand. The loads, divisions and
mispredicted branches stay the same. Why fewer stores can be slower isn't known. A distance that changes from turn to turn isn't the reason:
it costs nothing.

**One build of one version therefore says little.** The first timing of step 4 read 7% to 9% slower on `calls`, at three placements and in
five link orders. But it was today's code that happened to have the best number of stores: with a few more it is as slow. So each version
was built twelve times. A seed puts 0 to 48 bytes in front of each function and 0 to 3 stores without a purpose in its prologue, the same
for every version. The standard error of a program's mean is then 0.2% to 0.7%, and of one script's up to 1.4%. Twelve more builds without
those stores show what would ship.

## Step 1: loops in one sweep

K-RA weighs a block by the loops around it. One sweep over the reverse post-order, from the last block to the first, finds them, without
dominators: a block's successors say which loop it's in. The [optimizer's guide](commands/wavefront-optimizer.md) and
`c_wavefront_opt_b2_order.c` describe it. The code that comes out is the same.

## Step 4: calls have a price

A value alive over calls may keep a register that calls destroy, if that is cheaper than a slot:

- **Behind a call that register is reserved but empty.** The next read in the block loads it from its slot. Without one, the block's end
  does, in front of the terminator, if the value is alive behind the block. So at each border between blocks it's in its register, and no
  edge needs code.
- **The slot is written only in blocks that need it:** at the block's start if the value is alive into it, or behind its definition there.
  B2's checker already accepts that, since a value is in one place at each border.

**The price** of each value over a call, in instructions times the block's weight:

| | Loads | Stores |
| --- | --- | --- |
| In a slot | The first read in each stretch between calls. A load that folds into its operation is free | Each write of the value |
| In a register that calls destroy | The first read behind each call, or one at the block's end if the value is alive behind it | One in each block that needs the slot |

An argument's move, or a move into another variable, reads the slot. It needs the store, but no load.

**The five registers that calls keep go to the values that would lose most without one.** What a value loses is the cheaper of the two rows.
When none of the five is free, the one that would lose least gives its register up and goes to its slot.

**Opening one of the five costs a `push`, and a load at the return,** but together they are counted as half an instruction. Nothing waits
for them, while a load behind a call stands in the way of whatever uses the value. Lua's `lua_pushvalue` shows it: with both counted in full
it gives up two of the five registers for two slots, runs 22 instructions instead of 21, and takes 4 cycles longer each time. All four
programs are 0.6% to 1.3% slower that way than with free pushes.

**A block that calls weighs a quarter of what its loops say.** The static weights take a call in a loop for as frequent as the loop, but
most such calls are on rare paths. Without this factor speedtest1 saves 1.1% less.

**Three refinements can wait.** Together they save another 0.6% of speedtest1's cycles, and nothing certain elsewhere:

- A loser may get a register that calls destroy and that has been free since the value began.
- The slot is written where the value is, if that runs less than writing it in the blocks that need it. B2's checker would have to learn
  that a value can be in a register and in its slot at a border.
- Vectors of up to 16 bytes stay in registers over calls in the same way. None of the four programs gains from it.

## Step 2: a declaration starts afresh

**A variable declared without a value has none there** (C17 6.2.4p6), also when a loop comes by again. Today B1 writes nothing at such a
declaration, so in a loop the variable looks alive around the back edge, with what the last turn left. Each `case` of `luaV_execute`
declares its own variables, and moves, loads and stores keep them alive for nothing.

- **B1 writes an `UNDEF` to the variable** at its declaration. No instruction comes of it.
- **Only in loops,** which B1 counts (`sink->loops`), and only for a variable without an address. In `sqlite3.c` that is at most 3,378 rows
  more, or 1.1%.
- **A jump past the declaration** doesn't come by it, so the variable keeps what it has, as C says.

**The rest of what the source says isn't needed.** A call to a `noreturn` function ends its block since
[#6319](https://github.com/buster14a/buster/issues/6319). Blocks that `__builtin_expect` or a `cold` function mark as rare, and that weigh
nothing then, change no program's time by more than the error.

## Step 3: two leaks

Both are small, 0.6% to 1.0% of speedtest1's cycles together and nothing elsewhere, so they come last, if the budget has room for them.

- **A value ends at its last use.** Today a value alive into its last block keeps its register to that block's end (`val_end`). Only one
  that is alive behind the block needs that. Three places set it: `wf_b2_soa_ra_build_intervals`, `wf_b2_soa_ra_ext_livein_wide`, and
  `wf_b2_soa_ra_build_irred`, which `sqlite3VdbeExec` goes through. Registers become free earlier, and an operation that overwrites an
  operand can take its register without a copy when the operand ends there.
- **What was loaded, stored or made stays usable.** `wf_b2_soa_emit_slow` keeps it as a copy in [the table](#what-each-register-holds),
  constants too, until the register is written, the value changes or the block ends.

## What each register holds

Steps 4 and 3 put loads where K-RA planned none. Today `wf_b2_soa_emit_sync_rmask` rebuilds which registers are in use from the definitions
alone. It wouldn't see such a load, so the next operation could take the same register as scratch. So one table comes first, with one rule:
**every write of a register goes through it.**

| State | Meaning | Usable as scratch |
| --- | --- | --- |
| Holds a value until position *e* | As allocated, or just loaded | No |
| Copy | The value is in its slot as well, or can be made again | Yes, and the copy is dropped |
| Reserved, empty | A call destroyed it (step 4) | Yes, until the load |
| Free | Nothing needs it | Yes, first choice |

**In front of each operation, a value that will be read again is in its register or in its slot, with its current content, and the table
says where.** So a register may only be "reserved, empty" while the slot is current:

- **A definition makes the slot old.** If a later call in the block destroys the register while the value is needed, the value is stored
  again right behind the definition, and so in front of that call.
- **A value alive into the block** is stored at its start, if a call in the block destroys its register while it's needed. A second call
  needs no second store.
- **A variable's move** is a definition too, also one without an instruction.
- **Argument moves and scratch registers** end copies. They never make a slot old.

**B2's checker is an independent test of this,** since it follows each register and each slot through a block by itself. Faults were planted
in the prototype, one at a time at random places of `sqlite3.c` and `lvm.c`: a store left out at a block's start or behind a definition, a
register taken for full behind a call, a load left out at a block's end, and a copy kept when its register is written. The checker refused
all 654 that made wrong code, and named the function each time. 180 others changed nothing, and 5 only picked another scratch register.

For the emitter:

- **A load** first replays the definitions in front of it. Then it sets the register's bit in `live_rmask` and its end in `reg_end_pos`. The
  other way round, replaying an earlier call would clear it again.
- **What empties registers:** every operation that counts as a call in `wf_b2_soa_mop_info`. Nine of them take the fast path today, where
  the emitter doesn't look: `MEMCPY`, `MEMMOVE`, `MEMSET`, `ATOMIC_RMW`, `VA_START`, `VA_ARG`, `VA_COPY`, `WIDE` and `X86_SYS`. They leave
  it.
- **What overwrites single registers:** argument moves, results, division (`rax`, `rdx`) and compare-exchange (`rax`).
- **Borrowed registers,** which one operation saves and restores, never count as copies.
- **Scratch registers** come in the order of the last column. Among the free ones, those that calls destroy come before those that have to
  be pushed. Today the picker takes the lowest number, so it can open `rbx` while `rsi` is free.
- **Places while a block is emitted:** `val_loc_u32` changes. "Reserved, empty" sets its sign bit, so the fast path's single test already
  sends such an operand to the slow path.

## What was dropped

| Idea | Why not |
| --- | --- |
| Each independent part of a variable gets a register of its own | speedtest1 takes 1.2% fewer cycles, but Lua's `calls` 11% more |
| A loser gets a register for one loop | At most 0.23% of the instructions after step 3, and 0.02% after step 4, even if a register were always free |
| Rare blocks from `__builtin_expect` and `cold` | At most 0.2% of the cycles, which is within the error |
| Weights from real runs instead of the quarter for blocks that call | Hardly fewer instructions, and only a profile has them |
| Splitting at the borders of regions, with moves on back edges | Zen 5 forwards most stores to their loads for free |
| Allocation block by block over SSA | It lost the bake-off, at 2.8 times the compile time |

`rbp` as a fifteenth register, later saves and frames are [#5772](https://github.com/buster14a/buster/issues/5772), and the slots' order is
[#6314](https://github.com/buster14a/buster/issues/6314).

## The compile budget

**The rule: what the other steps cost, step 1 has to have saved,** in user and kernel cycles of `sqlite3.c -O2` together. Step 1 saved 3.6 M
of 212.4 M (1.7%). A ledger in #5620 keeps the sum, and each step adds its paired difference to it. Each step's own sweep also stays within
1%, as any change's does. After the last one, the `main` of that day is timed against the same `main` with these steps taken out, so that
all other changes are on both sides.

The prototypes are slow, so their compile time says nothing. These are estimates for `sqlite3.c -O2`, from the work that was counted:

| | Work | M cycles |
| --- | --- | ---: |
| Step 4, the prices | 9,400 blocks with a call: 95,000 operations, 11,500 calls, 78,000 values alive into them | +1.2 |
| Step 4, the emitter | Each write of a register looks at the table, and values behind calls take the slow path | +1.0 |
| Less code | 1.5% fewer operations to write and encode | -0.3 |
| Step 2 | At most 3,378 rows more, of 314,723 | +0.4 |
| Step 3 | One more look at the operands of 222,000 operations, and copies in the table | +0.6 |
| **Together** | | **+2.9** |

That leaves 0.7 M of what step 1 saved. If it isn't enough, K-LiveDCE works out the variables' live blocks twice, in
`wf_b2_soa_dce_homes_fixpoint` (8.0 M) and `wf_b2_soa_live_dataflow` (3.4 M).

## Tests

- **The table:** a load, then an operation that needs a scratch register, then the value's next read. Planted faults leave out the marking
  behind a load, the emptying at one of the nine operations, and the drop at an argument's move. The five kinds
  [above](#what-each-register-holds) are planted again, at random places.
- **The price:** with `--verify`, each value's emitted loads and stores equal the counted ones.
- **The checker** (`wf_b2_verify`) accepts each function of the corpora and of Csmith's and YARPGen's programs, and `wf_objcheck` its
  object. It needs no new rule.
- **Values:** functions in `wf_opt_b2_test --exec` with more than five values over a call, over a division and over a compare-exchange, in
  loops, and with calls at a block's start, at its end and twice in it.
- **Run time:** at many placements and store counts, as [above](#timing-generated-code-on-zen-5).

## Traps

- **The emitter can run twice** when its buffer was too small. `val_loc_u32` and the table are rebuilt first, and the buffer's limit counts
  the new stores and loads.
- **Nothing may stand** between a call's argument moves and the call, or among the parameters. Stores of parameters come behind the last
  one, stores of variables behind their batch of moves.
- **A variable's move without an instruction** (it already has the register) still makes its register busy. The prototype forgot that, and
  Csmith found two values in `rbx`.
- **Functions that call `setjmp`** keep today's rule.
- **`wf_b2_soa_ra_alloc`'s loop:** one more check per value costs 2.5% to 5% of K-RA. The prices are only needed where values compete for
  the five registers, so they come from a pass of their own, and `wf_b2_soa_evict_gpr` reads them.

## Found on the way

- **Objects in memory cost more than anything above:** 3.0% to 11.5% of all instructions. Structures in registers
  ([#6315](https://github.com/buster14a/buster/issues/6315)) will also put more values over calls, so the count should be repeated after it.
- **B1 doesn't thread a condition like `(x = v, 1) : 0` through a branch.** Lua's number macros make a 0 or a 1 and test it again. In
  `arithmetic` the constants alone are 1.8% of the instructions, besides a move, a test and a branch each time.
- **Adding a constant to a value that is needed again** is a copy and an `add`. One `lea` would do: 0.15% to 0.75% of the instructions.
