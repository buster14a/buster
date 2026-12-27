# link

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- [docs/object-writer-and-linker.md](../object-writer-and-linker.md) is the
  design of the linker (and of the object writer, which #5396 deleted with the
  encoder), with the 9700X measurements of mold, wild, lld and the kernel's
  file costs behind it. The lane base layer, the representation, the foreign
  linker (`link-foreign`, `buster-ld`), and the executable writer are
  implemented, and `benchmark-link` measures `link-foreign` against the other
  linkers (#5001 retired the direct path's binding, runtime snapshot and dynamic
  inputs, and #5156 deleted the earlier C compile path).
- `src/buster/linker/link.c` is the representation the import and the linker
  share: names, atoms, symbols and fixups in column arrays indexed by 32-bit
  ids, in arenas, and `link_add_code_fixups`, which turns a code generator's
  marked instructions (`linker/link_x86.h`) into fixups of the design's kinds.
  `link_program.c` generates test programs (static ones without libc, and ones
  that call libc, from a seed and sizes) as GNU assembly, one file a unit,
  which clang assembles; it imports the objects into the representation and
  binds the units' references for the linker's tests and benchmarks, and
  `link_program_write_link` writes a link a test made by hand as objects the
  same way. `tests/linker/link.c` holds the tests (`main.c` includes them;
  `./build/compiler test-link` runs them).

When a serial link has more fixups than symbols, validation can keep each
symbol's target facts in scratch as it checks the symbol table. Subsequent
fixup batches gather the packed facts together. The check reads the
original columns when scratch has insufficient room for those facts.
Each atom's fixups take one pass, eight a batch, for both the record rules
and what each may refer to (`link_check_fixup_batches`, #4812). The pass reads
the link's columns from a snapshot taken once a check (`LinkCheckColumns`), so
that the ownership marks' stores don't make the compiler reload them for every
atom. On the 9700X this cut the check's time 6.1% on the full pipeline's `-c`
of sqlite3.c and 2.0% on gcc's `-O2` assembly of it
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/link-check-one-pass-4812-2026-12-13)).

## Link representation tests

`./build/compiler test-link` checks `link.c` and `link_program.c`:

- random records of every table read back from the columns, with ids from 1
  and record 0 zero;
- the name hash: `link_hash`'s values for known names, which pin it
  (originally pinned for the retired runtime snapshot format and still pinned
  by `test-link`), and `link_hash_names` against `link_hash`
  on random names of 0 to 200 bytes, every count to 40, every length in every
  lane of a batch, and names ending at a `PROT_NONE` page;
- every table at its capacity, the side table of wide addends full, a name
  arena too small, and arenas too small for the tables: each add fails with
  `LINK_ERROR_FULL` and changes nothing;
- each rule the adds and `link_check` enforce, with the error it gets;
- every fixup kind on the instructions it can patch, with the bytes, field
  offsets and addends GNU as gives (binutils 2.42), each alone and in streams
  of up to 1,000 marked instructions with unmarked ones between them (GNU as's
  bytes for each, `link_test_encode`), then
  every kind on fields it can't patch, and references that don't match the
  marked instructions;
- addends around int32's limits, which go to the side table exactly when they
  don't fit, through an instruction's distance to its end too;
- generated programs with seven sets of options: the defaults, the smallest,
  16 units, no absolute addresses, `--functions N` workers (2,000 by default)
  without `SIZE32` and `SIZE64`, which wild 0.10 doesn't link, and two that
  call libc (the defaults, and 16 units without sizes), each assembled by clang
  and imported. The same seed must give byte-identical tables and bytes, and
  another seed others. Each is laid
  out in memory as a static executable at a fixed address (`link_test_load`,
  which patches every kind and is the reference for the direct path's patch
  kernel) and run in a child process. A program that calls libc gets
  stand-ins for `write`, `strlen`, `environ` and `__errno_location`, and the
  child does what the C runtime does around `main`. Each must exit with status
  0 having printed the output the generator's model predicts, and again with
  its TLS segment starting half its alignment past a multiple of it, as a
  linker may start `.tdata` when `.tbss` is more aligned. Each unit's
  functions come one after another, each in a section of its own, as a
  compiler's object has them, with an FDE each in the unit's `.eh_frame` atom
  (clang's, from the CFI its pushes and pops give, `_start`'s saying it is the
  outermost frame). Every set with two thread-locals, an init function
  and a fini function must have every class but the C runtime's (`INIT` and
  `FINI`) and every kind its options allow, and a copy of the defaults'
  program with the hexadecimal digits' fixup one byte off must print
  something else;
- and two shared libraries, the two sets that call libc as libraries
  (`LinkProgramOptions.shared`, from seeds of their own; the other checks that
  take test-link's sets don't): position-independent code whose exports are
  its functions (the workers, `buster_mix` and the entry,
  `buster_library_main`, which takes `main`'s arguments), every other global
  symbol hidden, the thread-locals reached with initial-exec, and each
  function's FDE at a local symbol at its start. Each is generated and run as
  the others are, through its entry, and must have no local-exec access, no
  `PC32`, `PC64` or size of a symbol another object may preempt, its exports
  exactly its functions, and each FDE at a local symbol.

`--seed N` changes the random records and programs. The programs check is
what scales: `--functions 1000000` builds three programs of a million workers
each.

`--print-assembly DIR` writes the same programs (for the same `--seed` and
`--functions`) as their assembly instead: a directory for each set, with each
`unit_N.s` that clang assembles and `expected`, the output. To check
the programs with real toolchains, assemble every unit, then link each
program, run it and compare what it prints (the `static-*` directories with
`-static -e _start`, the `libc-*` ones through `clang`, and the `shared-*` ones
with `clang -shared`, each loaded by a program that calls its
`buster_library_main` with `main`'s arguments, as `test_harness`
(`tests/process.c`) builds one):

```sh
./build/compiler test-link --print-assembly build/programs
for s in build/programs/*/unit_*.s; do as $s -o ${s%.s}.o; done
for d in build/programs/static-*; do
    ld.bfd -static -e _start -o $d/program $d/unit_*.o && $d/program | cmp - $d/expected
done
for d in build/programs/libc-*; do
    clang -o $d/program $d/unit_*.o && $d/program | cmp - $d/expected
done
for d in build/programs/shared-*; do
    clang -shared -o $d/library.so $d/unit_*.o && ./harness $d/library.so | cmp - $d/expected
done
```

The same with `ld.lld`, `mold` or, for the `*-no-sizes` sets, `wild` for
`ld.bfd`, and with `-fuse-ld=lld`, `mold` or `wild` and `-no-pie` or `-static`
for `clang`. On the 9700X, GNU ld 2.47, lld 23.1.1 and mold 3.0.0 linked every
set and wild 0.10.0 the `*-no-sizes` ones, 37 links per seed, for seeds 1, 2,
3, 7, 99 and 1,000, and for seed 5 with 100,000 workers; every program printed
what its model predicts. GNU ld and lld (with `-z norelro`) also start the TLS
segment off its alignment when told where: seed 1's `static-defaults` with
`--section-start=.tdata=0x500008 --section-start=.tbss=0x500030`.
