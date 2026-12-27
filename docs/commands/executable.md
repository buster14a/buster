# executable

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `ExecutableOptions.symbols` provides optional regular symbol output without
  DWARF. `test-executable` covers the attachment and unchanged-destination
  refusal. The
  [symbol-output contract](../../docs/executable-symbols.md) records producer
  ownership, supported definitions and pending parallel/performance gates.

- `src/buster/linker/write.c` provides the writer's shared types and
  declaration, section names, hash helpers and unwind/debug readers.
  `src/buster/linker/write_impl.c` contains the private layout, patching
  and output implementation. DYNAMIC emits the same `executable_write` entry
  point, while EXECUTABLE retains the private bodies for its direct tests.
  Standalone consumers and a configured fuzz DRIVER retain the complete
  implementation; other unity units use the shared interface. See the
  [build ownership rules](build.md#production-parsing-and-implementation-dependencies).

  The writer produces the direct path's executables: a
  link in that representation laid out, patched and written with a build ID
  by every lane of a group, as a static executable without libc (step 4 of
  the design's plan), as a dynamic PIE against glibc (step 5's third part),
  with its dynamic symbols, stubs and relocations, RELR among them, as a
  static executable with the C runtime (step 6's third part), with its
  IFUNCs' stubs and IRELATIVE relocations, its general- and local-dynamic
  TLS accesses relaxed to local-exec and its init and fini arrays' priorities,
  as a static PIE (step 6's fifth part): the PIE's layout and RELATIVE
  relocations without dynamic symbols, and the static runtime's IFUNCs with
  their IRELATIVE relocations last in `.rela.dyn`. Every kind's loads and
  calls through the GOT of the image's symbols are relaxed, as GNU ld and lld
  relax them, and an IFUNC whose stub only calls reach reads the stub's slot
  through the GOT, as lld's does; a dynamic PIE takes its own IFUNCs too, their
  stubs before its imports' and their `IRELATIVE` relocations last in
  `.rela.dyn`, and relaxes its general- and local-dynamic TLS accesses
  (`ExecutableDynamic.tls_get_addr`, #515): to local-exec, or to initial-exec
  through a `TPOFF64` slot for an imported thread-local; all from vector
  passes (#2924 deleted their exact twins).
  It also writes position-dependent dynamic executables (`-no-pie`, #1503:
  `ExecutableDynamic.position_dependent`, which `linker/convert.c` sets for a
  runtime of `RUNTIME_KIND_NO_PIE`): the layout's `dynamic` (it has `.dynamic`)
  and `pie` (it is at base 0 as `ET_DYN`, its own symbols relocated) are
  separate, and such an image is an `ET_EXEC` at `BUSTER_EXECUTABLE_BASE` with
  a dynamic PIE's interpreter, libraries, dynamic symbols, stubs, GOT, copies
  and TLS relaxation, and no `RELATIVE` relocation, RELR (nor its version need)
  or `DF_1_PIE`: `executable_slots_of_class` and `executable_abs64_class` give
  the image's symbols no relocation. The fields a PIE refuses because the
  loader moves them (an `ABS32` or a text `ABS64` to the image, a `PC32` to
  address 0 or to an absolute symbol) hold their values; a fixup to an import
  other than through the GOT, a call or a written `ABS64` is still refused. A
  weak reference to nothing stays dynamic, as lld keeps it, and a field the
  loader doesn't relocate takes it at address 0 (`ExecutablePatch.zero_abs64`
  for an `ABS64`), as GNU ld and lld resolve it; one that a `PC32`, `PC64`,
  `ABS32` or `ABS32S` takes (`crtbegin.o`'s `_ITM_` names, GCC's `-fno-pie`
  `mov $f`) has no stub or slot of its own (`ExecutableShared.zero_marks`), its
  calls reaching address 0 as GNU ld's do. The refusal walk runs for an `ABS64`
  to a dynamic symbol outside the atoms the loader writes, which the count
  finds 16 targets at a time against the filter.
  The lanes' counts say whether a link has a fixup that nothing relocates, and
  the walk (`executable_check_relocations`) then names the first one. Its rule,
  `executable_is_refused`, is the counts': a kind or a symbol that one of them
  treats on its own needs the same in the other. If the counts refuse a fixup
  and the walk finds none, the link fails without a name
  (`EXECUTABLE_CAUSE_RELOCATION_UNNAMED`, #5885).
  It also writes shared libraries (`ExecutableDynamic.shared`, with optional
  `soname`): default-visibility global and weak definitions are preemptible,
  calls use non-lazy GOT stubs, and initial-exec TLS uses TPOFF64 slots.
  General-dynamic TLS uses a separate two-word GOT pair per symbol and
  local-dynamic TLS one module pair, preserving `__tls_get_addr` calls;
  DTPMOD64/DTPOFF64 relocations and module offsets are emitted as appropriate.
  Regular shared-library outputs use a new file and rename, preserving any
  old inode that a process still maps.
  A `__start_NAME` or `__stop_NAME` reference that binding gave the linker
  (#1122) is the section's lowest atom's image offset or its highest end.
  Before the layout, a referenced section's atoms become one run of their
  bucket, so that no other atom falls inside the bounds. The run's first atom
  starts at the section's largest member alignment, as its output section
  would; each later atom keeps its own alignment, so the bounds hold no
  padding GNU ld wouldn't. A bound section whose atoms would need more than
  one bucket (mixed classes, or TLS and non-TLS) is refused with
  `EXECUTABLE_CAUSE_UNSUPPORTED_BOUND`.
  Read-only atoms whose input section is a `.note*` one (file-scope asm's
  `.pushsection .note.NAME,"a",@note`, #1848) go the same way, even alone, into
  note buckets of their own, one per alignment: each non-empty one is an
  `SHT_NOTE` section after `.note.gnu.build-id`, named after its first input
  section, as lld names it. The one of 4 that directly follows the build ID
  shares its `PT_NOTE`; each other has a `PT_NOTE` of its own alignment, so
  `readelf -n` lists every note. Note sections of different names but the same
  largest alignment share one output section (named after the first), since
  the writer's section table is fixed; their notes stay whole and covered. A
  link whose atoms never received input section names skips section grouping.
  For named inputs the writer indexes the section names, assigns each atom to
  its group once and records the first and last members for boundary symbols.
  Local-exec accesses and undefined DTPOFF32 module offsets in shared
  libraries are refused. Distinct general-/initial-exec slot columns allow
  both models to reference the same symbol. TLSGD target bitsets are reduced
  by whole symbol words, then expanded into slots.
  The foreign objects' link (`linker/convert.c`) gives it what a dynamic
  executable, a static executable, a static PIE or a shared library needs from
  its inputs (`ExecutableDynamic`, `ExecutableRuntime`); the direct path's
  `dynamic.c`, which gave it the same from the C runtime's snapshot and
  binding, and its tests (`test-dynamic`, `test-static`) went with the direct
  path (#5001). `tests/linker/write.c` holds the static executables' tests
  without libc (`./build/compiler test-executable` runs them),
  `tests/linker/dynamic_image.c` the dynamic files' readers that the foreign linker's
  and the driver's tests share, and `tools/dev/write_benchmark.c` provides
  `benchmark-executable`.
  `ExecutableDynamic` borrows counted library/version arrays, so foreign
  producers can supply selected dependencies in input order. A version's
  library is a 32-bit array index; version indices are unique 2..0x7fff and
  grouped by library. Required libraries include unversioned dependencies;
  optional ones are selected by used versions. Missing import
  version definitions are refused in the existing symbol pass before output.

## Direct executable tests

With `--keep`, ordinary runs and shared-library loads use separate copies of
their ELF files so profilers can reopen them after later writes. The check that
replaces a running executable restores the original image at its recorded path
after verifying the replacement.
Setting `BUSTER_TEST_PROFILE_DIR` to an existing writable absolute directory
also enables retention for `test-executable`, including when the correctness
suite invokes it.

`./build/compiler test-executable` (about 0.5 s on the 9700X) checks
the shared interface and private implementation in a directory of its own under
`--directory` (`TMPDIR` or `/tmp` by default), which it removes unless `--keep`
says to leave it:

- the build ID's chunk hash: every length up to 2,100 bytes, cut at random
  places, hashes as it does whole, and zeros of each length up to a page hash
  apart from the next length's;
- test-link's program sets, and one of 50,000 workers in 38 chunks, each
  written by groups of 1, 2, 3 and 8 lanes, every time from zeroed fields over
  the last file scribbled over, so that a lane that skipped a field or a chunk
  shows. The files and build IDs must be byte-identical, and each program must
  run and print what its model predicts. In each file every fixup's field must
  hold its kind's value; a load or call through the GOT that relaxes (a
  `CALL_GOT` or `LOAD_GOT` with the addend -4 to a symbol of the image's that
  isn't an IFUNC: `executable_test_relaxes`, the test's own rule) must have its
  instruction rewritten (`mov` to `lea`, `call` to `addr32 call`, `jmp` to
  `jmp` and a `nop`) and every other must keep its own; the GOT must have a
  slot for each target of a GOT kind that a fixup reads unrelaxed (numbered
  from 1 in symbol order, holding its value), the headers must
  have lld's layout, no chunk boundary may split a field, and the build ID
  must be the tree of the file's chunks. The unwind tables, read back as an
  unwinder reads them (`executable_test_unwind`): `PT_GNU_EH_FRAME` exactly
  over `.eh_frame_hdr`; its version, encodings, pointer to `.eh_frame` and
  count of the FDEs that a walk of `.eh_frame` finds (a terminator only last);
  its table sorted, each entry an FDE and its initial location, each FDE
  once; a lookup of each FDE's first and last byte, by libgcc's binary
  search, finding it, and one of each function finding its FDE, of the
  function's size; and the write's count of FDEs, which must have come in
  order. A copy
  of the defaults' program with one pointer 8 bytes off must print something
  else, and the two sets that call libc (step 5's) must be refused, an import
  named, without creating the output;
- chunk boundaries: programs with a call's rel32 0 to 4 bytes before the
  nominal 256 KB boundary and an `ABS64` 0 to 8 bytes before 512 KB, both in
  atoms larger than a chunk, and with a call through the GOT (`call [rip +
  slot]`, which relaxes to `addr32 call` and so rewrites the 2 bytes before
  its field) whose 6 bytes start 0 to 6 bytes before 256 KB. A boundary must
  move to the end of a field (or such an instruction) that crosses it and stay
  where it is otherwise, with every lane count, and the program must run;
- the output file: created; overwritten in place by a smaller program (and
  truncated) and with its mode restored; written beside it and renamed over it
  when it has another link (which keeps its bytes), when it is a symbolic link,
  when a process runs it (which runs on), when it is someone else's (checked
  only when the test may `chown`, as root), past a file a killed link left
  under the name without random digits, and with a name of `NAME_MAX` bytes.
  The running child's `/proc/PID/exe` must match the output's device and inode
  before replacement: probing with a writable open can itself make `execve`
  fail with `ETXTBSY` (#1421);
  and written in order into a FIFO, which a failed link leaves in place: for
  a reader that opens it and reads to the first end of file, with inotify
  counting one close after writing, and for one that holds the read end of a
  FIFO that may be written but not read (which only binds a user other than
  root). A directory and a path under a regular file are refused, naming the
  call. A link with an undefined symbol fails, naming it, and leaves the
  output alone; one whose `ABS32` falls below 0 removes it, and so does one
  whose `PC32` leaves int32's range, which only the checked path sees; one
  that fails while writing beside the output leaves the output, its other
  link, and nothing beside them;
- limits: a weak thread-local symbol defined nowhere (offset 0 in its field
  and its GOT slot); TLS blocks of 2 GB (linked) and past it, a `.tbss` atom
  past 2 GB and a `.bss` atom whose padding wraps (refused), and `.bss` atoms
  of exactly 2 GB and past it (linked and run by every lane count, with their
  `.bss` and writable segment sizes and an `ABS64` to a symbol at the atom's
  last byte checked); a bad entry point, the first of two
  symbols defined nowhere in different lanes' ranges, the smallest failing
  fixup, an atom aligned past a page, a bad init array atom and an atom of
  each of the C runtime's classes (`.init` and `.fini`), which step 4's
  executables have no section for, each reported alike with every lane count;
  and a lane with no scratch memory to spare, then 64 bytes more at a time,
  until the link succeeds: every failure must be `EXECUTABLE_ERROR_MEMORY` and
  leave no output;
- section bounds (#1122) cover interleaved sections sharing a bucket,
  members with different alignments, a singleton and a section with an aligned
  empty last member. The first start/stop pair straddles a 64-symbol scan
  boundary. The test counts all linker-defined bounds and checks `__start_` and `__stop_` against each
  section's span, checks that a missing weak reference resolves to zero, and
  compares and runs the executables across lane counts.
- the unwind scanner: `.eh_frame` atoms of each CIE `.eh_frame_hdr` indexes
  (GCC's in versions 1 and 3, with a personality, an LSDA and a signal frame,
  and with a personality's pointer absolute or a LEB128) and of seven it
  doesn't, with up to 40 FDEs and with or without a terminator, each as built
  and changed in each of 19 ways: records too short, cut after `pc_begin`, too long,
  pointing into their CIE or past themselves, without `pc_begin`'s fixup or
  with an `ABS32` there, trailing bytes and one CIE past the walk's eight
  (refused); a terminator at the end or before an FDE, a second CIE, eight
  CIEs, a fixup among the instructions and a wide addend; and initial
  locations at int32's limits from the header and one past each. The count
  must be the FDEs the test knows of, or refuse the atom: the vector path's
  for every atom of one CIE and its FDEs, which must write no marks, and the
  walk's for the others, whose marks must be 1 for the FDEs' fixups and 0 for
  the atom's others, no byte past them written. The table entries, from every
  fixup of the first and from the marked fixups of the others, must be a
  reference's, or refuse an entry outside int32;
- the sort: tables sorted with equal neighbors, sorted but for one pair,
  reversed, random, all equal, and from `INT32_MIN` to `INT32_MAX`, of every
  count to 200 and some to 5,000: the check must say whether they are sorted,
  and the sort give a stable sort's order;
- unwind links: 40 functions aligned so that the layout's buckets put them
  out of their FDEs' order, in 12 `.eh_frame` atoms of the CIEs the header
  indexes, written by every lane count into the same
  file, whose table must come out sorted and whose program must run; the
  same with its CIEs pooled (`pool_cies`), staged and patched in place, on 1
  and 3 lanes, the same bytes each time, and a write without pooling after
  them, which must give what it gave before; an
  initial location at `INT32_MAX` from the header (linked) and one past it
  (refused, naming its atom), and one from a wide addend (linked); and the
  first of two atoms the header can't index, in different lanes' ranges,
  refused alike by every lane count, and one before a symbol defined nowhere,
  refused for the atom: by the count, before the layout;
- blocks: 24 random links from the seed and 24 from seed 116 (whose links
  once outgrew the test's arena for their bytes) for the vector passes over
  blocks of 16 atoms (the count's and the placement's) and 16 symbols (their
  references): atoms of every class a static executable takes, in runs of
  random lengths so that blocks change bucket at every lane, of sizes from 0,
  zero-fill ones among them, aligned up to a page; symbols in half of them,
  thread-local or not, weak ones defined nowhere, absolute ones, four of the
  linker's names, GOT slots for some, and a table pointing at every one;
  every other link's atom table no larger than its atoms, whose last three
  (each with a symbol) are past the class gather's limit. Each is written by
  every lane count into the same file, which runs, and whose table and GOT
  slots must hold what each symbol means: its atom's address plus its value,
  a thread-local's offset from the TLS segment's end, an absolute value, 0, or
  the name's address read from the file's headers. Then 80 links of two to
  eight atoms' tables, whose first atoms' classes (thread-local or not, in
  every pair) no gather reads; a link whose symbols past 2 GiB share a block
  with a weak one defined nowhere, their GOT slots holding addresses no
  reference does; a PC32 to an absolute symbol near the top of the
  references' reach and to one below address 0, refused for the addend that
  passes it though the image is small; and three symbols without a reference
  in one block (defined nowhere, an absolute one too far, a name the linker
  doesn't have) in each of their six orders, refused for the first one alike
  by every lane count; a shared library's absolute definition, whose GOT slot
  stays 0 for the loader to fill, and a call to one, refused; a
  `__tls_get_addr` defined as an absolute symbol (in a static executable and
  in a dynamic PIE) or in a thread-local atom, which has its value as any
  other symbol does; a thread-local reference to `_end` in a static
  executable and in a shared library, whose GOT slot holds the name's
  reference as a thread-local's (plus the library's TLS block's size); and
  each of the linker's 20 names matched to its own
  row (`executable_linker_index`), with six names near it (a byte changed, a
  byte more, a byte fewer, a zero byte more, and 32 and 40 bytes that start
  as it does) matched to none;
- the patch kernel: the fast path against the checked one, on random fixups
  of every kind with wide addends, at every count from 0 to 199 from four
  starts, with the kind column ending at a `PROT_NONE` page;
- `benchmark-executable --only references`, run as a process: it exits with 0
  and its first line, before the rows, is the core's ramp (#4481); Develop's
  and a sanitizer build's stand-in for the benchmark's unit passes.

`--seed N` changes the programs and the random inputs, and `--functions N`
the workers of the set named after it (2,000 by default).

## Executable benchmark

`./build/compiler benchmark-executable [--directory PATH] [--functions LIST]
[--lanes N] [--seed N] [--only kernels|hash|unwind|references|links]
[--after-scalar MS]` (about 6 s)
reports medians of:

- the patch kernel and the variants it was chosen over (a branch on the kind,
  the checked path, 64-bit targets, and gathers with scalar stores or
  scatters) on the design's three synthetic sizes, each variant's bytes
  checked against the kernel's first;
- the chunk hash: 256 KB in L2, whole and in pieces, and 64 MB;
- links of generated programs of 1, 64, 2,000 and 180,000 workers
  (`--functions` takes a list), written into `--directory` (`TMPDIR` or
  `/tmp`) by a group of `--lanes` lanes that runs every write of a case, as a
  compiler runs its phases on one group: in place and as a new file, phase by
  phase, against the floor, one `pwrite` of the same bytes; and with one lane,
  the patch kernel on each program's own mix of kinds, three ways: relaxing
  the loads and calls through the GOT from the code generator's instructions
  (put back before each run, outside the time), relaxing them over the forms
  the relaxation wrote, and without relaxing them; and the unwind tables'
  passes: the FDEs counted, their table entries, and the table's sorted check
  and sort. `--only unwind` runs the count, and the count and then the
  entries, as the link does, over `.eh_frame` atoms made by hand in six shapes
  that linked objects have, of 1 to 1,024 FDEs each: a C object's CIE and its
  FDEs, which the vector path counts; and the walk's, a C++ object's two CIEs
  with half or a sixteenth of the FDEs with an LSDA, a library member's CIE
  with a personality, every FDE or two in three with an LSDA's fixup, and an
  assembly member's two CIEs. `--only references` runs the symbols'
  references and GOT slots (`executable_resolve_symbols`) over 4,096 symbols
  made by hand, by the nanoseconds a block of 16: blocks of symbols in atoms,
  and blocks in which 1, 2, 3, 4, 8 or 16 symbols are something else (in a
  thread-local atom, weak and defined nowhere, absolute, an IFUNC, one of the
  linker's names, or a static runtime's mix of these), in every block or in
  one of four, with the sum of what the pass wrote, for two builds' rows to
  agree on.

Its rows of programs that call libc (`--only dynamic`, `static`, `static-pie`
and `shared`, with `--tls`) bound them against the C runtime by the direct
path's binding, and went with it (#5001).

Before its first row the benchmark keeps the core busy for 10 ms, by slices of
20,000 dependent multiplies, and its first line gives a slice's time at the
start and at the end: 21.1 and 14.4 us on the 9700X (#4481). There a core that
was idle runs a process's first 0.1 to over 0.8 ms at its 3.8 GHz base clock,
then at up to 5.58 GHz. Without the ramp, `--only references`' first row (11
runs of about 70 us) read 16.7 ns a block instead of 11.4 in the processes
whose clock stepped up after the row's sixth run: 18 of 44 on main, 0 of 44
with the ramp, whose other 72 rows' medians are 0.988 to 1.013 of main's over
four placements of the unit.

Executable writes after a case's first reuse the last one's file, whose loads
and calls through the GOT the writer relaxed already. Run it under the 9700X's lock
with `taskset -c 2` for one lane, or with `taskset -c 0-7` for 8 (one CPU per
core), since the lanes' threads keep the affinity they start with.
`docs/object-writer-and-linker.md` ("Patching and writing", "The first
executables", "The dynamic PIE", "The static executable with libc", "The
static PIE", "GOT relaxation in every executable" and "The shared library") has
the numbers.
The default 9700X job runs it after the tests, pinned to one allowed CPU;
like the others, its measurements are informational.
