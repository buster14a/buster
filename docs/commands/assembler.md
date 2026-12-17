# assembler

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/assembler.c` is the callable GNU assembly frontend, in
  AVX-512 (its layout's passes take sixteen events at a time, #3429; a directive is found by one compare of its
  name with all of them, #4363, which `asm_test_directive_numbers` checks against the table read a name at a time;
  a mnemonic's facts are kept from its first instruction, #3452, and `asm_test_mnemonic_table` checks that an
  instruction's bytes are the same with them),
  with shared form
  matching in `x86_match.c`, whose value immediates follow #221's rule
  (`x86_immediate_encodes`). Its syntax is
  the form table's own (#1134, `x86_match_supported`: every 64-bit form whose
  operands the parser reads), intersected with the target table, which fails
  closed; a new form that the target table classifies is admitted, and
  `assembler_round_trip_test.c` round-trips it.
  `./build/compiler assemble -o output.o input.s` uses it through the existing
  executable. `test-assembler` checks a digest of its outputs (recorded where
  the scalar paths agreed), round-trips every
  admitted form in Intel and AT&T syntax (against GNU as with `--cross-check`),
  and links/runs fixtures. With `--cross-check` it also
  assembles GCC's and Clang's `-S` output of `examples/assembler/program-*.c`
  (`assembler_programs_test.c`, #1115/#1268: 160 sources, at `-O0`, `-O2`, `-O2 -fPIC`,
  `-O3 -march=x86-64-v4`, `-O0` and `-O2` with `-g`, `-O2 -g3`, and `-O2 -g` without unwind
  tables, in both syntaxes),
  compares each object with GNU
  as's, and runs the program linked from it against GNU as's; on a GNU as that
  pads code unlike binutils 2.47, its padding is taken as ours first. It also
  compares 300 random programs of labels, branches, filler and int3-filled
  alignments with GNU as, whose branch sizes follow GNU as's pass order (the
  round-based layout before it differed on about 2 in 100), and 200 more with
  line rows, view numbers and LEB128s of distances, constants and view numbers
  in a debug section and an aligned data section (#3429; without
  `--cross-check` their objects give a recorded digest).

  GNU as writes some `.sleb128` values of a label difference above zero in ten
  bytes (#4361); buster writes the shortest form, and no compiler output has the
  form. We don't emulate it. The issue's rule (both labels in one frag) is not
  GNU as's rule: probed on GNU as 2.47, two labels with only `nop`s, `.byte`s or
  `addl` between them give the short form, while a `.skip` between them (`.skip 5`,
  `.skip 83`), a `.rept 5000` of `nop`s, or a constant addend (`.Lb-.La-10`, which
  is −5, in ten bytes) do not. A `.rept 100` of `nop`s is short, a `.p2align`,
  `.uleb128` or `jmp` between the labels is short, and a label defined after the
  directive is short. Reproducing that means modelling GNU as's frag capacity and
  its folding order, which would be neither precise nor cheap, and an equivalence
  compare would have to decode both encodings and still shift later offsets. So
  the cross-check keeps to differences at or below zero without an addend
  (`.sleb128 .Ll[min]-.Ll[max]`, `assembler_programs_test.c`), which GNU as writes
  short in every probe here, including `.La-.Lb` across a `.skip`, a `.rept 5000` of
  `nop`s and a zero difference.

  `benchmark-assembler [--external]` reports phases,
  initialization/memory and optionally fresh-process GNU as/Clang comparisons.
  Run these through the shared lock; pin benchmarks to CPU 2. The supported
  syntax, limitations, example and measurement method are in
  [docs/assembler.md](../../docs/assembler.md). `assemble [--intel]
  [-march=CPU] [-mtune=CPU] [--timing] -o output.o input.s` takes assembly
  source alone: a `.S` file is refused ("a .S file needs a C preprocessor;
  preprocess it first", `clang -E -x assembler-with-cpp`), since #5156 deleted
  the C preprocessor, and there is no `-I`, `-D`, `-U` or `-MD`. `-march`
  takes `x86-64`, `x86-64-v2`, `x86-64-v3`, `x86-64-v4`, `znver5` or `native`
  (`--isa=x86-64`, `--isa=avx2` and `--isa=avx512f` alias the first, third and
  fourth); `-mtune` changes nothing an assembler emits.
  The in-memory printer's cookie callback marks only its appended destination
  bytes initialized under MSan, preserving the original stdio input's shadow.
  Reader tests retain the large-stream byte comparison and add exact-range,
  source-poison and guard controls (#1605).

The section-group fixtures (`assembler_groups_test.c`, #1268) validate duplicate
section names, `SHT_GROUP` signatures and relocation membership, malformed
metadata and section-index growth. With `--cross-check` they compare against
GNU as and link two COMDAT definitions in both input orders to check whole-group
code/data/relocation selection.

The signed division fixtures under `tests/assembler/` pair each expression with
its recorded 64-bit result (#4310), checked on every `test-assembler` run and
against GNU as with `--cross-check`. They cover high-bit numerator and divisor
spellings, prior arithmetic, and signed-minimum / minus-one without host
overflow. Clang 23.1.4 and GNU as agree on the ordinary fixture; GNU as supplies
the signed-minimum fixture because Clang 23.1.4 faults on that quotient.
Generated zero-divisor cases also preserve division-by-zero and earlier
expression-overflow diagnostics.
