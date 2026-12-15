# debug

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/debug.c` emits bounded DWARF 5 function names, ranges
  and source lines, four rows a vector, with explicit late address slots.
  `ExecutableOptions.debug` attaches one unit or several (#395), each written
  after the others at its bases (`DebugOutput.bases`) and finalized at its
  functions' TEXT addresses, with nonallocated debug sections and a regular
  function symbol table; `ExecutableOptions.debug_sections` takes sections
  whose bytes are a producer's inputs' instead (`link-foreign`'s), as parts
  with their relocations, which the writer applies to each chunk it stages.
  `test-debug --cross-check` checks original fixtures, as one unit and as two,
  with readelf, GDB and perf, linked by GNU ld, by the native writer and from
  the object writer's objects (`ObjectOptions.debug`) by GNU ld and lld; a
  missing perf, or one whose `perf --version` fails, is probed once and each
  sampled section prints
  `skipped: needs perf, not found on PATH` (or
  `--version exited with status N`), while a present perf's wrong
  samples still fail. `benchmark-debug` measures validation through address
  finalization (`--body`, `--long` and `--other-file` give its input the shapes
  compiled code has). [The debug guide](../../docs/debug.md) records the contract and a function's body's row
  (`DebugFunction.prologue_end`); a unit's rows may name files of their own
  (`DebugUnit.row_files`, #2541: an expanded callee's from another file), which
  the line program follows by `DW_LNS_set_file`, test-debug's digest and decoder
  covering a change at every place of a vector group (`streaming.c`, which made
  a unit per 256 functions as they compiled, went with the C compile path in
  #5156).
