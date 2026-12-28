# Register allocation in `buster-opt`

**Status** ([#5620](https://github.com/buster14a/buster/issues/5620)): finished. Steps 1 ([#6448](https://github.com/buster14a/buster/pull/6448)),
4 ([#6485](https://github.com/buster14a/buster/pull/6485)) and 2 ([#6536](https://github.com/buster14a/buster/pull/6536)) are built. The owner dropped step 3
on 27 December 2026, and step 5 before that. Measurements are in the records of [the design](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-registers-5620-2026-12-25),
of [step 4](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-registers-step4-6460-2026-12-25),
of [step 2](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-6075-tested-joins-2026-12-26)
and of [all together](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-registers-closing-5620-2026-12-27): instructions from callgrind or the processor's counter, cycles from
the Ryzen 7 9700X.

K-RA gives a value one register for its whole life, or a stack slot. Before step 4, two rules made that expensive:

- **A call was a wall.** A value alive over any call could only have `rbx` or `r12` to `r15`. Once those five were taken it lived in memory
  everywhere, also on paths that never call. That's still so for vectors and masks, which no register keeps over a call.
- **A loser loses everywhere.** Each use loads a value from its slot again, even twice in one block.

## Contents

- [What allocation cost before step 4](#what-allocation-cost-before-step-4), [the steps](#the-steps) and [what they save](#what-they-save)
- [Timing generated code on Zen 5](#timing-generated-code-on-zen-5)
- [Step 1: loops in one sweep](#step-1-loops-in-one-sweep), [step 4: calls have a price](#step-4-calls-have-a-price),
  [step 2: conditions that branch at once](#step-2-conditions-that-branch-at-once), [step 3: two leaks, not built](#step-3-two-leaks-not-built)
- [What each register holds](#what-each-register-holds), [what was dropped](#what-was-dropped), [the compile budget](#the-compile-budget),
  [tests](#tests), [traps](#traps), [found on the way](#found-on-the-way)

## What allocation cost before step 4

In % of all instructions that the program runs. A copy, a load or a store is one instruction:

| Why K-RA adds it | Lua, 5 scripts | speedtest1 | `radbin` | `radlink` |
| --- | ---: | ---: | ---: | ---: |
| Loads and stores of values alive over a call | 2.3 | 8.6 | 0.7 | 2.6 |
| Loads and stores of any other value | 0 | 0 | 0 | 0 |
| Registers saved and given back at calls (`push`, `pop`) | 5.0 | 3.5 | 6.6 | 4.9 |
| Copies in front of operations that overwrite an operand | 3.8 | 1.1 | 2.5 | 2.0 |
| Constants and addresses made again | 0.9 | 0.2 | 2.2 | 1.3 |

**Registers never ran out for any other reason than a call.** Both large interpreters, `sqlite3VdbeExec` and `luaV_execute`, keep their jump
tables with every step below.

## The steps

| Step | What | Status |
| --- | --- | --- |
| 1 | Loops are found in one sweep, without dominators. It pays for the others' compile time | Built |
| 4 | Calls have a price instead of being a wall | Built. It is the main gain |
| 2 | A condition branches at its operands instead of testing a number that it made of them. It replaces "a variable declared without a value has none" | Built |
| 3 | Two leaks: values that end too late, and loads that are repeated | Dropped. It gains 0.6% to 1.0% on speedtest1 and nothing elsewhere, and `radbin` could get up to 1.0% slower |
| 5 | A register for a part of a value's life | Dropped |

The steps keep their numbers from the approved plan.

## What they save

**Steps 4 and 2 together,** in % of the same `main` (`045c85cb7`) with both pull requests taken out. User cycles over twelve builds of each kind, six runs
each, with the standard error of the mean. All measured program means improved. For Lua's `strings` in plain builds (-0.4 ±0.7) that is within the error:

| | Lua, 5 scripts | speedtest1 | `radbin` | `radlink` |
| --- | ---: | ---: | ---: | ---: |
| Seeded builds | **-4.5 ±0.2** | **-5.0 ±0.1** | -1.5 ±0.3 | -0.3 ±0.2 |
| Plain builds | **-4.1 ±0.2** | **-4.9 ±0.2** | -2.2 ±0.2 | -0.6 ±0.2 |
| Instructions | -5.7 | -5.3 | -2.9 | -2.4 |

**Step 4 as built,** in % of the `main` that it went into (`8671b803c`). User cycles, with the standard error of the mean over twelve builds:

| | Lua, 5 scripts | speedtest1 | `radbin` | `radlink` |
| --- | ---: | ---: | ---: | ---: |
| Seeded builds | -0.7 ±0.5 | **-5.6 ±0.1** | -0.9 ±0.4 | -0.1 ±0.5 |
| Plain builds | +0.2 ±0.3 | **-4.8 ±0.2** | -0.2 ±0.4 | +0.1 ±0.5 |
| Instructions | -1.9 | -4.4 | -1.1 | -0.8 |

**The prototypes say what all three are worth:** 2% to 3% of Lua's time and 4% to 5% of speedtest1's, and nothing for RAD's tools. Each step
had a complete prototype, so every version really ran. In % of the `main` before step 4 ("today" below):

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
- **Step 2's prototype is for interpreters.** Lua's `arithmetic` takes 5% to 6% fewer cycles with it alone. It comes behind step 4, because alone it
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

**`calls` with step 4 as built** takes about 119 M or 130 M cycles, and nothing in between. In plain builds `main` is in the fast state at 11 of 12
placements and step 4 at 3, so step 4 reads +5.8 ±1.4 there. With two, four or eight stores more in `luaD_precall`, `main` is in the slow one
everywhere and takes 7.6%, 8.1% and 10.6% longer. With one more, step 4 is 0.7% ±0.8 faster than `main`. Over seeded builds step 4 reads
-2.5 ±1.4.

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
`compiler/opt/b2_order.c` describe it. The code that comes out is the same.

## Step 4: calls have a price

**An integer or pointer alive over calls may stay in a register that calls destroy,** if that is cheaper than a slot:

- **Behind a call that register is free** until something in the block needs the value again. A read loads it back from its slot if another
  one follows before the next call. Otherwise the read takes the slot as its operand, or loads it into any free register.
- **At a block's end it's back in its register,** if it is alive behind the block. That load stands in front of the terminator, and of the compare
  that belongs to it, since Zen 5 can't fuse the two otherwise. So at each border between blocks a value is in its one place, no edge needs
  code, and B2's checker needed no new rule.
- **The slot is written only in blocks that need it:** at the block's start if the value is alive into it, or behind its definition there.

**The price** of each value over a call, in instructions times the block's weight. K-RA counts it in quarters of an instruction:

| | Loads | Stores |
| --- | --- | --- |
| In a slot | One for each operation that reads it. One that takes the slot as its second operand is free | Each write of the value |
| In a register that calls destroy | One behind each call, if an operation reads the value before the next one. Behind the last call also if it's alive behind the block | One in each block that needs the slot |

An argument's move, or a move into another variable, reads the slot. It needs the store, but no load. An operation whose operands can change
places may fold the slot although its price has a load, so the code can have a load less than its price, and never more.

**Who gets which register:**

1. A value over calls takes one of the five that calls keep, if the function saves one anyway and it's free.
2. Another one of them is saved if that spares the value more than half an instruction for each `push`.
3. Otherwise the value that would lose least gives its register up. What it loses is the cheaper of the two rows, and it may move to a register that
   calls destroy, if one has been free since it started.
4. If the new value itself would lose least, it goes to a register that calls destroy, if that is cheaper than a slot. If none is free, the value that
   would lose least there leaves its own, and the new one's price includes that.

**Rule 4's second half isn't in the prototype,** and it left the move in rule 3 for later. Without the two, speedtest1 ran 2.7% fewer instructions
on this `main` instead of 4.2%, and Lua the same. `sqlite3VdbeExec` has 279 values over calls, and which of them had the registers when they ran out
was a matter of their order.

**Opening one of the five costs a `push`, and a load at the return,** but together they are counted as half an instruction. Nothing waits
for them, while a load behind a call stands in the way of whatever uses the value. Lua's `lua_pushvalue` shows it: with both counted in full
it gives up two of the five registers for two slots, runs 22 instructions instead of 21, and takes 4 cycles longer each time. All four
programs are 0.6% to 1.3% slower that way than with free pushes.

**A block that calls weighs a quarter of what its loops say.** The static weights take a call in a loop for as frequent as the loop, but
most such calls are on rare paths. Without this factor speedtest1 saves 1.1% less.

**How K-RA does it** (`compiler/opt/b2_soa.c`):

- **Prices** (`wf_b2_soa_ra_over_calls`). The pass that finds out over which calls a value is alive goes through every block with a call anyway. It
  adds the stores and loads for up to 64 values at a time. The slots' prices come from one pass over the operations
  (`wf_b2_soa_ra_price_slots`), and only where registers run short.
- **The choice** (`wf_b2_soa_over_call`) is the rare path of `wf_b2_soa_ra_alloc`, whose loop has no new check.
- **Stores and loads are operations** (`wf_b2_soa_place_moves`). A block that needs some gets a copy of its operations with them in it, and an
  operand that reads the slot names that. So both emitters see a load as one more write of its register, and need no table of what each register
  holds. All other blocks are written as before.
- **Two changes for all functions:** scratch registers come first from those that calls destroy, so that none is saved for nothing. And a first
  operand in a slot is loaded straight into the result's register, where the operation overwrites it.

**As before** for constants and addresses, which are made again where they're used, for vectors and masks, for functions that call `setjmp`,
and for those with more calls or divisions than K-RA's counters hold.

**Two refinements can wait:**

- The slot is written where the value is, if that runs less than writing it in the blocks that need it. B2's checker would have to learn
  that a value can be in a register and in its slot at a border.
- Vectors of up to 16 bytes stay in registers over calls in the same way. None of the four programs gains from it.

## Step 2: conditions that branch at once

**The prototype of step 2 let a variable declared without a value start afresh when a loop comes by again.** Lua's variables looked alive
around the interpreter's whole loop, with what the last turn left, and moves, loads and stores kept them alive for nothing.

**The cause was elsewhere, in conditions.** Only the variables of the arithmetic instructions were affected, and they are all set like this:

```c
#define tonumberns(o,n) (ttisfloat(o) ? ((n) = fltvalue(o), 1) : (ttisinteger(o) ? ((n) = cast_num(ivalue(o)), 1) : 0))
if (tonumberns(v1, n1) && tonumberns(v2, n2)) { /* uses n1 and n2 */ }
```

B1 joined the 1 and the 0 into a number and tested that. So one way seemed to lead from the 0 to the use of `n1`, and on that way nothing set it.
In `luaV_execute` 29 of 67 variables looked alive before anything wrote them.

**Now a join that is only tested is taken back** ([#6075](https://github.com/buster14a/buster/issues/6075), `wf_sink_decide` in
`compiler/opt/b1_sink.c`):

- **B1 can't know ahead who reads a value.** So `&&`, `||` and `?:` still make their join, and B1 remembers it (`WfB1SinkJoin`). When the next
  thing that happens to its value is a branch, the join goes. That is so for the left operand of `&&`, `||` and `?:`, and for the conditions of
  `if`, `while`, `do` and `for`.
- **A side that is a constant** jumps straight to where a 1 or a 0 leads. If the side is nothing else, its block goes too, and the branch that led
  there takes its place.
- **A side that is a comparison** branches on it where it is.
- **The second side's block is still the last one.** B1 opens it again (`wf_opt_ssa_go_back`) and goes on there. If its value is a join too,
  as in `a ? 1 : b ? 1 : 0`, that is taken back next. `!` in between turns everything around.
- **A join stays if anything else has its value,** such as an assignment in `if ((x = a && b))`.
- **Conditions without a join pay one comparison** (`wf_sink_is_join`). The first version searched the remembered joins and had 3.5 KB of rare code
  between functions that every unit runs. The rare code lies elsewhere now. The c-testsuite still takes 0.2% to 0.7% longer on average, with
  hardly more instructions (0.08%).

**What it brings:** in Lua's `lvm.c` no variable looks alive before it's written any more, and 8 of 95 places are left that test a constant
which they have just made. In % of the `main` that it went into (`8ce35e5c6`), user cycles over twelve builds:

| | Lua, 5 scripts | `arithmetic` | speedtest1 | `radbin` | `radlink` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Seeded builds | **-3.2 ±0.3** | -7.5 ±0.6 | -0.4 ±0.1 | -0.3 ±0.2 | -0.8 ±0.4 |
| Plain builds | **-4.1 ±0.3** | -9.0 ±0.5 | -0.5 ±0.2 | -0.8 ±0.3 | -1.1 ±0.3 |
| Instructions | -3.8 | | -0.8 | -1.7 | -1.6 |

That includes a second change of #6075, which uses a comparison itself where its number is tested right away, also behind `!`. On an earlier `main`
(`9ef886cfb`) that alone gave Lua -2.0 ±0.3 and -2.0 ±0.4. Taking the joins back gave another -1.3 ±0.3 and -1.9 ±0.4,
where the prototype of the declarations gave -0.9 ±0.3 and -1.2 ±0.3.

**Why not the declaration:** C (6.2.4p6) would allow it. But clang and gcc at `-O2` keep the value from the loop's last turn, so a program that wrongly
relies on it runs with them and would break here. It would also cost an estimated 0.4 M cycles of `sqlite3.c -O2`.

**The rest of what the source says isn't needed.** A call to a `noreturn` function ends its block since
[#6319](https://github.com/buster14a/buster/issues/6319). Blocks that `__builtin_expect` or a `cold` function mark as rare, and that weigh
nothing then, change no program's time by more than the error.

## Step 3: two leaks, not built

Both are small, 0.6% to 1.0% of speedtest1's cycles together and nothing elsewhere, and `radbin`'s prototype was up to 1.0% slower. So the owner dropped this step.
What follows is what the prototype did, for whoever looks at these leaks again.

- **A value ends at its last use.** Today a value alive into its last block keeps its register to that block's end (`val_end`). Only one
  that is alive behind the block needs that. Three places set it: `wf_b2_soa_ra_build_intervals`, `wf_b2_soa_ra_ext_livein_wide`, and
  `wf_b2_soa_ra_build_irred`, which `sqlite3VdbeExec` goes through. Registers become free earlier, and an operation that overwrites an
  operand can take its register without a copy when the operand ends there.
- **What was loaded, stored or made stays usable.** `wf_b2_soa_emit_slow` keeps it as a copy in [the table](#what-each-register-holds),
  constants too, until the register is written, the value changes or the block ends.

## What each register holds

**Step 4 needs no table of that.** Its stores and loads are operations among the block's others. `wf_b2_soa_emit_sync_rmask`, which rebuilds the
registers in use from the definitions, sees each load as one. **Step 3 would need a table first,** since it keeps copies that no operation makes.
It has one rule: every write of a register goes through it.

| State | Meaning | Usable as scratch |
| --- | --- | --- |
| Holds a value until position *e* | As allocated, or loaded back | No |
| Copy | The value is in its slot as well, or can be made again | Yes, and the copy is dropped |
| Free | Nothing needs it | Yes, first choice |

**In front of each operation, a value that will be read again is in its register or in its slot, with its current content.** Step 4 keeps to that
as well:

- **A definition makes the slot old.** If a later call in the block destroys the register while the value is needed, the value is stored
  right behind the definition, and so in front of that call.
- **A value alive into the block** is stored at its start, if a call in the block destroys its register while it's needed. A second call
  needs no second store.
- **Argument moves and scratch registers** end copies. They never make a slot old.

**B2's checker is an independent test of this,** since it follows each register and each slot through a block by itself.

For step 3's emitter:

- **A copy** first replays the definitions in front of it. Then it sets the register's bit in `live_rmask` and its end in `reg_end_pos`. The
  other way round, replaying an earlier call would clear it again.
- **What empties registers:** every operation that counts as a call in `wf_b2_soa_mop_info`. Nine of them take the fast path today, where
  the emitter doesn't look: `MEMCPY`, `MEMMOVE`, `MEMSET`, `ATOMIC_RMW`, `VA_START`, `VA_ARG`, `VA_COPY`, `WIDE` and `X86_SYS`. They leave
  it.
- **What overwrites single registers:** argument moves, results, division (`rax`, `rdx`) and compare-exchange (`rax`).
- **Borrowed registers,** which one operation saves and restores, never count as copies.
- **A variable's move without an instruction** (it already has the register) still makes its register busy. The prototype forgot that, and
  Csmith found two values in `rbx`.

## What was dropped

| Idea | Why not |
| --- | --- |
| Each independent part of a variable gets a register of its own | speedtest1 takes 1.2% fewer cycles, but Lua's `calls` 11% more |
| A loser gets a register for one loop | At most 0.23% of the instructions after step 3, and 0.02% after step 4, even if a register were always free |
| Rare blocks from `__builtin_expect` and `cold` | At most 0.2% of the cycles, which is within the error |
| Weights from real runs instead of the quarter for blocks that call | Hardly fewer instructions, and only a profile has them |
| Splitting at the borders of regions, with moves on back edges | Zen 5 forwards most stores to their loads for free |
| Allocation block by block over SSA | It lost the bake-off, at 2.8 times the compile time |
| [Sharing identical tails after allocation](wavefront-tail-merging.md) | Short returns saved 9,008 bytes in SQLite but gave no suite speedup and missed the compile limit on retest |

`rbp` as a fifteenth register, later saves and frames are [#5772](https://github.com/buster14a/buster/issues/5772), and the slots' order is
[#6314](https://github.com/buster14a/buster/issues/6314).

## The compile budget

**The rule: what the other steps cost, step 1 has to have saved,** in user and kernel cycles of `sqlite3.c -O2` together. Step 1 saved 3.6 M
of 212.4 M (1.7%). A ledger in #5620 keeps the sum, and each step adds its paired difference to it. Each step's own sweep also stays within
1%, as any change's does.

**What is built,** in M cycles of `sqlite3.c -O2`:

| | M cycles |
| --- | ---: |
| Step 1 | -3.6 |
| Step 4 with what comes with it | -0.9 |
| Step 2 as conditions, with a saving for small files | -0.5 |
| **Together** | **-5.0** |

**The closing sweep** times the `main` of 27 December (`045c85cb7`) against the same `main` without steps 4 and 2, so that all other changes are on both sides.
Step 1 is on both sides too, since later changes build on it. Mean over eight placements, and the slowest:

| | `sqlite3.c` | shell | Lua | musl | c-testsuite | `raddbg` | `radbin` | RAD's linker |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Mean | 0.9953 | 0.9866 | 0.9857 | 0.9883 | 0.9650 | 0.9972 | 0.9859 | 0.9915 |
| Slowest | 0.9984 | 0.9900 | 0.9899 | 0.9933 | 0.9729 | 1.0008 | 0.9918 | 0.9955 |

Step 4 alone cost 5.2 M. What comes with it paid for that: K-LiveDCE's rows of variables are one word where that is enough (-4.5 M), and K-RA does less for
the same code (-1.3 M, and more since). By the sweep over eight placements `sqlite3.c` compiles 0.4% faster, `radbin` 1.0%, and Lua and `raddbg` as fast as before.

**K-RA gives its working memory back.** The code generator's peak stands on what B2 leaves in the arena, and each page of 2 MiB costs half a million cycles.
So K-RA's results come first in its block, and all behind the last operation goes back. The peak fell by a fifth, from 51.6 to 40.5 MiB in `raddbg`.

**K-LiveDCE was the reserve,** and part of it is spent. Up to 64 variables have rows of one word now, and a block has another turn only where an edge goes back.
In nearly all functions with variables a word is enough for every value that is alive between blocks. Then the same rows also say what is alive into each
block, and nothing is solved twice. More variables still go through `wf_b2_soa_dce_homes_fixpoint`, 12.6 M cycles in `raddbg`. The new way with
rows of several words took 70% longer there. Otherwise what is alive into each block takes two passes since
[#5692](https://github.com/buster14a/buster/issues/5692), which starts from the variables' rows of either kind.

**Small units paid for memory that they hardly touch,** in `main` as well, since the kernel clears a huge page whole. Now each function asks for huge pages by its
own rows, a batch's tokens have none until a unit is large, and the two tables that are cleared for every unit are as small as the unit. That took 0.9% off
Lua's files, 2.3% off musl and 2.8% off the c-testsuite.

**The c-testsuite pays for step 2 with its headers.** Where each declaration of a header ends was found token by token, with 3.9% of all instructions that its
files take. `wf_opt_decl_item_end` looks only at the brackets and separators among 64 tokens at once and skips a pair of parentheses as a whole, and
`wf_opt_find_matching_rparen` uses the same masks. That saves 2.1% to 2.6% of the instructions, and no object changes.

**What step 3 would cost** is estimated from the work that was counted: +0.6 M for one more look at the operands of 222,000 operations, and about +1.0 M for the
table, which each write of a register goes through.

## Tests

- **Prices** (`tests/compiler/opt/b2_prices.c`): 20 small functions have theirs worked out by hand, over loops, in one block, for variables that trade
  values and where only a phi takes the value. `--verify` and `--exec` work out each price again from the operations, in another way than
  K-RA. The stores and
  the loads back into the register have to be exactly those of the price, and the loads of last reads at most.
- **The choice:** two functions by hand, in which each of the four rules has to give the registers to the values that would lose most.
- **What is alive** (`tests/compiler/opt/b2_graphs.c`): 20,000 functions of random rows, phis, variables and writes on random graphs, with the answers
  worked out from the definitions. In 14,000 of them one word holds all values, 7,900 with phis. And 18 functions with exactly 63, 64 or 65 values
  between blocks.
- **Small units with many symbols:** `opt/exec/symbols.c` and the sizes around the first table's, also with each growth of a table refused.
- **Size:** one function has 2100 values over calls in two loops, more than a vector of rows and the table of values hold.
- **Too little memory:** 23 functions get every limit of memory up to what K-RA takes, and fail or keep their prices and operations. One without prices would
  pass the check above.
- **Values** (`tests/compiler/opt/b2_exec_calls.c`): 464 functions with 3 to 13 values over calls, which run in the interpreter and natively: over one call
  and two, over a division and a compare-exchange, in loops, in both arms of a branch, for parameters, results and values that only
  arguments read.
- **The checker** (`wf_b2_verify`) accepts each function of the corpora and of Csmith's and YARPGen's programs, and `wf_objcheck` its
  object. `--faults` has a class for a register that is read as if the call hadn't destroyed it.
- **Run time:** at many placements and store counts, as [above](#timing-generated-code-on-zen-5).
- **For step 3's table:** a copy, then an operation that needs a scratch register, then the value's next read. Planted faults leave out the marking
  behind a load, the emptying at one of the nine operations, and the drop at an argument's move.

## Traps

- **Nothing may stand** between a call's argument moves and the call, or among the parameters. Stores of parameters come behind the last one, and argument
  moves and an indirect callee read the slot, so no load lands there.
- **`rax` and `rdx`:** a value that also lives over a division may get neither, and one over a compare-exchange not `rax`
  (`wf_b2_soa_gpr_allowed_lut`), also not when it moves.
- **A register that has been free since a value started** is one whose last value ended before that. The new value's own start isn't enough to ask for.
- **Room for a table that few functions need** costs every run a page of 2 MiB if it moves the peak over a border: 0.5 M cycles. It's taken where the table
  is made.
- **The table of values with a number is folded** in functions with 2048 values or more, so a value without one can pass. Over calls a second look drops it.
  What it adds to number 0's price of a slot nobody reads.
- **`wf_b2_soa_ra_alloc`'s loop:** one more check per value costs 2.5% to 5% of K-RA. So the prices come from a pass of their own, and only
  the rare path asks for them.

## Found on the way

- **Objects in memory cost more than anything above:** 3.0% to 11.5% of all instructions. Structures in registers
  ([#6315](https://github.com/buster14a/buster/issues/6315)) will also put more values over calls, so the count should be repeated after it.
- **B1 tested the constants of a condition like `(x = v, 1) : 0`.** That became [step 2](#step-2-conditions-that-branch-at-once).
- **Adding a constant to a value that is needed again** is a copy and an `add`. One `lea` would do: 0.15% to 0.75% of the instructions.
