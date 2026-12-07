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

The option needs `--tier1` and takes `none` or `back`. Selection is
unchanged: the sweeps read the plan `tier1_select_plan_verified` builds, and
write the records, branch columns, references, labels and frame the CFG
consumer writes, so everything after them (the frame's check, branch sizing,
the encoder, the unwind tables) is the same.

## What the sweeps do

`tier1_sweep.c`'s header has the algorithm. In short:

- **A backward pass** finds the global values' live-in blocks by walking from
  each use to its definition (SSA needs no fixed point), then scans each block
  from its end for every use's next use, the first uses of the values live into
  it, the values whose range crosses a call, and each value's hint: the
  register its first use wants (a call's argument's, a return's).
- **A forward pass** visits the blocks in reverse postorder and allocates as it
  emits: a node's operands are loaded where they are not in registers, the
  value whose next use is farthest is evicted, and the result takes its hint,
  a dying operand's register, or a free one. A block starts from its first
  emitted predecessor's registers; the others conform by a parallel move on
  their edge.
- **Stores are lazy.** A value is stored where a path first puts it out of its
  register, and which slots hold their values is the path's state (a bit a
  global value, a block's row copied from its first predecessor). A value put
  out where the code runs more often than its definition does, by an estimate
  from the block order alone (the entry's flow split evenly at each branch,
  times eight for each loop around a block), is stored once after its
  definition instead.
- **Constants, symbols' and frame objects' addresses** and short chains from
  them are recomputed where they are read: no register between uses, no slot.
- **The finish** plans the frame from the slots used, patches the places, and
  makes one copy that inserts the prologue, the late stores and the epilogues.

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
| `type` | a value that is not an integer, a pointer, a `float` or a `double` (long double, 128-bit integers, vectors, masks) |
| `rule` | a selection rule outside the sweeps' list |
| `operation` | a switch, the dynamic stack, a vector operation, an asm result, a row or body call |
| `entry-predecessors` | its entry block is a loop's header |
| `frame` | a special or over-aligned frame object, or more live stack parameters than registers |
| `size` | liveness rows past 2^24 words |
| `labels` | a label two indirect jumps reach where one edge needs moves |
| `symbol-access` | a thread-local symbol's address |

`failed` must be 0: `test-c-testsuite --tier1-sweeps` and the driver's test
fail on any other count. With `BUSTER_TIER1_SWEEP_TRACE=1` in the environment
a failure prints the function's body index, the node and the line of
`tier1_sweep.c` that found it (`=2` also prints the function's IR): a
prototype's aid, which leaves with the option's default.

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
  build; the report's counts.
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
