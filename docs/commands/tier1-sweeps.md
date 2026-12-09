# tier1-sweeps

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

`--tier1-sweeps=back` is the first running part of
[#4336](https://github.com/buster14a/buster/issues/4336)'s redesign of Tier 1
([#4410](https://github.com/buster14a/buster/issues/4410), its step 1): the
back end's liveness, allocation and emission as two passes over the selected
plan (`tier1_sweep.c`), in place of the CFG consumer's (`tier1_emit_cfg.c`).
It is **an experiment's option, off by default**: `--tier1` alone compiles as
before, and `--tier1-sweeps=none` says so.

```sh
./build/compiler --tier1 --tier1-sweeps=back --tier1-report -c file.c -o file.o
./build/compiler --tier1 --tier1-sweeps=back --tier1-function-work --lanes 1 -c file.c -o file.o
./build/compiler test-c-testsuite --tier1 --tier1-sweeps --cross-check --clang clang --subset tests/c-testsuite/subset.txt build/c-testsuite
./build/compiler measure-tier1-programs --variant --tier1-sweeps=back ...
```

The option needs `--tier1` and takes `none` or `back` (and `back:FIRST-LAST:MASK`,
[a prototype's aid](#finding-a-difference)). Selection is
unchanged: the sweeps read the plan `tier1_select_plan_verified` builds, and
write the records, branch columns, references, labels and frame the CFG
consumer writes, so everything after them (the frame's check, branch sizing,
the encoder, the unwind tables) is the same.

## What the sweeps do

`tier1_sweep.c`'s header has the algorithm. In short:

- **The order**, from the CFG alone: the blocks in reverse postorder, and each
  block's estimated frequency (the entry's flow split evenly at each branch,
  times eight for each loop around a block).
- **A backward pass** finds the global values' live-in blocks by walking from
  each use to its definition (SSA needs no fixed point), then scans each block
  from its end for every use's loop-weighted next use, the first uses of the
  values live into it, the values whose range crosses a call, each value's
  weight (its uses' blocks' frequencies summed), its hint (the register a call's
  argument or a return wants it in) and the phi that reads it along an edge.
- **A forward pass** visits the blocks in that order and allocates as it
  emits: a node's operands are loaded where they are not in registers (or folded
  as memory operands at their first reload), the value whose next use is
  farthest is evicted, and the result takes its hint, its phi's register, a
  dying operand's, or a free one. Loop headers choose demand-driven entry
  states and resident registers for the loop; non-loop blocks start from their
  first emitted predecessor's registers, and other edges conform by parallel
  moves.
- **Callee-saved registers go by weight.** A value that lives across a call
  asks for one where the frame saves a free one already or its uses weigh more
  than a register's save and restore; where none is free it takes the lightest
  holder's if it weighs twice as much. A parameter that asks for one moves
  there at the entry.
- **The loop rule.** Into a loop that calls on most of its turns, a value in a
  register the calls clobber that is read less than once a turn starts in its
  slot and is loaded where a turn reads it, instead of on every edge back to
  the header.
- **Stores are lazy and slots are colored.** A value is stored where a path
  first puts it out of its register, and which slots hold their values is the
  path's state (a bit a global value, a block's row copied from its first
  predecessor). A value put out where the code runs more often than its
  definition does, by an estimate from the block order alone (the entry's flow
  split evenly at each branch, times eight for each loop around a block), is
  stored once after its definition instead. Disjoint live ranges share spill
  slots by real-interval slot coloring.
- **Constants, symbols' and frame objects' addresses** and short chains from
  them are recomputed where they are read: no register between uses, no slot,
  and no liveness across blocks.
- **Separated emission layout and the finish.** Cold call-and-exit blocks,
  fast-path bypass diamonds, and dispatch guards are deferred out of the hot
  path (`tier1_sweep_layout`) without changing the RPO sweep order. The finish
  plans the frame from the slots used, patches the places, and makes one copy
  that inserts the prologue, the late stores and the epilogues.

## What they refuse

A function with anything outside the slice is refused whole and compiled by
the CFG consumer on the same plan; so is one the sweeps fail on (their own
error, a bug). `--tier1-report` adds a line that counts both:

```text
tier1-sweeps  functions=N  taken=N  refused.option=  refused.abi-records=  refused.variadic-definition=  refused.type=  refused.rule=  refused.operation=  refused.entry-predecessors=  refused.frame=  refused.size=  refused.labels=  refused.symbol-access=  failed=N
```

| refusal | what the function has |
| --- | --- |
| `option` | `--verify` (the allocation and code certificates), `-g` (source rows), a probed stack |
| `abi-records` | a by-value aggregate parameter or result, or a parameter the convention places in neither a register nor the stack |
| `variadic-definition` | it is a variadic function's definition |
| `type` | a value that is not an integer, a pointer, a `float` or a `double` (long double, 128-bit integers, vectors, masks); the 16-byte vectors of a large aggregate's copy are taken by default ([bit `20`](#finding-a-difference) turns them off) |
| `rule` | a selection rule outside the sweeps' list |
| `operation` | a switch, the dynamic stack, a vector operation, an asm result, a row or body call |
| `entry-predecessors` | its entry block is a loop's header |
| `frame` | a special or over-aligned frame object, or more live stack parameters than registers |
| `size` | liveness rows past 2^24 words |
| `labels` | a label two indirect jumps reach where one edge needs moves |
| `symbol-access` | a thread-local symbol's address |

`failed` must be 0: `test-c-testsuite --tier1-sweeps` and the driver's test
fail on any other count.

## Finding a difference

Two aids of the prototype, which leave with the option's default:

- `BUSTER_TIER1_SWEEP_TRACE=1` in the environment prints, for a failure, the
  function's body index, the node and the line of `tier1_sweep.c` that found
  it; `=2` also prints the function's IR; `=3` prints each refusal instead,
  with the node, operation and type that refused the function.
- `--tier1-sweeps=back:FIRST-LAST:MASK` gives the sweeps the bodies FIRST to
  LAST alone (the others are counted as `refused.option`) with the parts of
  the hexadecimal MASK turned off, so that a wrong program or a slower one is
  bisected to a body and to a part without a rebuild
  (`back:0-16777215:0` is `back`):

| bit | part |
| --- | --- |
| `01` | off: a definition's taking of a lighter holder's callee-saved register |
| `02` | off: the loop rule |
| `04` | off: the weights (a value that lives across a call asks for a callee-saved register whatever it weighs) |
| `08` | off: the stores where a value is first put out (each is stored after its definition) |
| `10` | off: a definition into the register its phi has |
| `20` | off: the 16-byte vectors of aggregates' copies |
| `40` | off: memory-operand spill folding |
| `80` | off: real-interval spill slot coloring |
| `200` | off: weighted cross-block next uses |

`--tier1-function-work` adds `sweeps=taken`, a refusal's name or `failed` to
each function's line, so that the `emit` part can be summed over the functions
the sweeps took and compared with the same functions' without the option
([tier1-work](tier1-work.md)).

## Tests

- `test-checker-driver` (`check_test_driver_tier1_sweeps`): the option's
  errors; `none` leaves the object's bytes; a fixture of arithmetic,
  fixed-register rules, stack arguments, rotating phis, register pressure
  around a call in a loop, a jump table, computed gotos and conversions, and
  the labels fixture, each built with `back` and run against clang -O0's
  build; the report's counts; `back:0-0:0`'s one body; and a fixture of large
  aggregates' copies, taken by default and refused by type when bit `20` turns
  them off, built and run.
- `test-c-testsuite --tier1 --tier1-sweeps`: every program compiled with
  `--tier1-sweeps=back` in `--verify`'s place (the sweeps refuse `--verify`),
  run, and with `--cross-check` linked from its object; the report adds how
  many functions the sweeps took and failed on.

## What is not here yet

Step 1's second part (#4410): the backward sweep's own cover in place of
`tier1_select_plan_verified`'s, which is where the rest of the back half's
instructions are. The certificates (`--verify`), `-g`, and the refused
families above stay the CFG consumer's until the sweeps cover them (#4340).
The measurements are in buster-performance's records, linked from #4410.
