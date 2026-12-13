# tier1-schedule

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- The operand sink (#2592, `tier1_schedule_ir_sink` in `tier1_schedule_ir.c`)
  runs on every `--tier1` function: a phi's next value moves past the last
  reader of the value it comes from, whose register it then takes.
  `--tier1-report`'s `sunk` counts its expressions; `--verify` checks its order
  with `tier1_schedule_ir_verify`. `test-ir-optimize` runs its IR fixtures
  (`tier1_sink_ir_test.c`, with #2782's joins of pc's values: `rejoin`,
  `nested`, `shared`, and the `loop` refusal; #2553's `jump` and `frame`, a
  dispatch's pc after an indexed jump and loaded from a frame, with the
  `stride`, `passed` and `later` refusals) through the verifier and the
  independent executor, with refusals; it folds their results into a frozen
  digest and checks the classification and the readers' scan against their
  definitions (#2924). `test-checker-driver`'s shuffles fixture (#4231) checks
  vector shuffles and scatters that keep values in `extra` for x86-64-v4 with
  VBMI. `tests/driver/tier1_patterns.c`'s fetch checks Lua's `i = *(pc++)`
  natively, and its `patterns_frame` Lua's `startfunc` and `OP_JMP`.
  [The allocation guide](../../docs/tier1-allocation.md) has the rule and its
  measurements; [the scheduling guide](../../docs/tier1-scheduling.md) records
  the retired #172 pre/post scheduler experiments.
