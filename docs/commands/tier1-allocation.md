# tier1-allocation

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `tier1_allocate.c` and `tier1_rematerialize.c` supply bounded interval
  allocation, required-use reload splitting, parallel moves and baseline-x86
  rematerialization: constants, symbols' addresses (from rip, or their GOT
  slots) and frame objects', the recipes' costs from the Zen 5 model where it
  has them. The CFG consumer recomputes them through the copies the typed
  stream puts around addresses, and leaves out definitions nothing reads (#178,
  `tier1_emit_cfg_recipes`). `test-tier1-allocation` includes native execution,
  guarded tails, and constrained hint traces for unused recipes, simultaneous
  register claims and stored-value continuations. `benchmark-tier1-allocation`
  measures full preparation and allocation (`--after-scalar MS` runs scalar
  integer work before each sample); `test-checker-driver`'s Tier 1
  fixture runs every recipe through `--tier1` against clang. A frame address
  at offset 0 from rsp, rbp, r12 or r13 is the base's register copy, `mov r64,
  base`, a byte shorter than its lea (#3149): `test-tier1-allocation` checks
  every base's copies against the encoder and the Zen 5 model's price of them,
  and runs one natively, and `test-checker-driver`'s frame fixture
  (`check_test_driver_tier1_frame`) compiles four functions that recompute one
  after a call by `--tier1 --verify`, against clang.
  Folded frame-address leas also retain their recipes when selection covers the
  original address node (#2610). `test-tier1-emit` checks their constant offsets,
  indexed and incoming-address exclusions, and native recomputation under pressure
  across a hostile call, with rsp, a kept frame pointer and a realigned dynamic
  frame as the stable base (`tier1_frame_recipe_test.c`).
  [The allocation guide](../../docs/tier1-allocation.md)
  records producer constraints and the corpora's spills with and without
  rematerialization. Its clobbers (#2574), where a call evicts a recomputable
  value from a caller-saved register, have their traces, refusals and random
  properties in `tier1_allocate_clobbers_test.c`, and a recipe that gives its
  register to a value its hint names (#2618), one that waits for its read
  (#2618, #2735), a range that waits in its value's slot for its next required
  use (#2768) but not where its hint names another value's range (#2784), and a
  victim that continues in its slot and a range following an interval evicted
  where it starts (#2774: `continuation_intervals`, which the random inputs take
  with required uses too) and a range of its own value named to another value's
  recipe, which takes the recipe's register only (#2834) have their traces in
  `tier1_allocate_hints_test.c`, as does a range's alternate (#2734:
  `alternate_intervals`, taken where its interval's value still holds the
  register and it is free), which the random inputs and their reference model
  too; avoided registers (#2767: `avoided_registers`, a range live across a fixed
  register's sequence) have their traces on the scan and the common path and their
  random properties in `tier1_allocate_avoided_test.c`; a range that rests in its
  slot at its start unless a use there needs a register (#3824: `resting`, a crowded
  dispatch loop's rarely used values at its handlers' entries, each problem's own,
  the verdict's too) puts its class on the scan and has `test-tier1-cfg`'s
  dispatch-rests fixture and its control; a call's argument that
  nothing else hints avoids the registers its call reads the other arguments in,
  as does its tie's operand (#2823: `tier1_cfg_argument_avoidance`), with
  `test-tier1-cfg`'s call-arguments and argument-exclusions fixtures and reference, and a leaf's callee-saved
  registers, which every range of a looping leaf that spills avoids in its second
  allocation (#2819: `Tier1CfgInput.avoided_general`, `tier1_emit_cfg_leaf`), only where
  its plain allocation moves a spilled value inside a loop and first only inside loops
  (#3479: `tier1_emit_cfg_looped_spills`, `Tier1CfgInput.looped_general`), have
  `test-checker-driver`'s leaf fixture (`tier1_leaf_guarded` and `tier1_leaf_matmul`, #3479, among them) and `test-tier1-pipeline`'s loop past five
  registers; `test-tier1-emit` checks
  which values the CFG consumer finds read on every iteration of their loops
  (`tier1_hot_recipes_test.c`). Use the shared 9700X lock per build/test/measurement and
  CPU 2 for timing.

## Derived interval capacity

The input-row limit remains `1 << 20` for values, fixed ranges, clobbers and
parallel moves. A CFG value may have many disjoint live intervals, so the
derived interval count has its own bound (#2995). The allocator's event tag
leaves 30 bits for an interval id. The independent interval certificate imposes
a tighter limit: two events for each interval, fragment and fixed range, with
at most two fragments per interval and two more per required use. The bound is
therefore `(UINT32_MAX - 4 * MAX_USES - 2 * MAX_INPUTS) / 6`; compile-time checks
also keep the allocator events and fragment counts representable. Available
arena storage remains a separate limit and retains transactional capacity
failure behavior.

`tier1_allocate_capacity_test.c` allocates `2^20 + 17` disjoint intervals of one
value, with required uses at both ends and hints naming earlier interval exits.
It checks every fragment, verifies the independent certificate through the
test coordinator, and checks rollback on insufficient storage and rejection of
counts outside the representation. The CFG suite's nested-loop fixture reaches
more than one million intervals at depth 2,000 without requiring one million
input values.
