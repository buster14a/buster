# foreign

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/linker/resolve.c` is the first part of linking other
  compilers' objects (#86, steps 1 to 5 of the design's "Linking other
  compilers' objects"): a command line of ELF objects, archives (thin ones
  too), shared libraries and `libc.so`'s script subset opened across lanes,
  each archive's symbol index read alone (`import_archive_lazy`; a member's
  header when it loads, `import_archive_member`), each round's objects'
  headers and global symbols parsed into columns of the round's own, their
  records exchanged over fixed hash partitions into each partition's tables,
  archive members loaded in frontier rounds (for the needed shared libraries'
  unversioned references too), and COMDAT groups picked by signature; GNU ld's results
  where they don't depend on the archives' order, lld's where they do.
  `tests/linker/resolve.c` holds its tests (`main.c` includes both;
  `./build/compiler test-foreign` runs them) and `tools/dev/resolve_benchmark.c`
  provides `benchmark-foreign`.
- `ForeignObject.rare` holds which of the features few objects have an object
  may have (`BUSTER_FOREIGN_RARE_*`: notes, `.gnu.warning`, kept unallocated
  sections, `.symver` definitions, `.ctors`, a crt object). The vector header
  and symbol passes, which read every section's name and every global's, set
  the bits. Support for such a feature adds a bit there and reads only the
  objects that have it: walks over every object's sections and names had made
  links 1.1 to 2.4 times as long (#5842, #5955).
- `ImportObject.executable_stack_section` preserves the first exact
  `.note.GNU-stack` section requesting `SHF_EXECINSTR` in the vector
  section pass. Foreign conversion refuses a selected requesting
  object (naming it and pointing at `-z execstack`, #5031) unless `-z execstack`
  was given -- the writer's `PT_GNU_STACK` then carries `PF_X` -- or `-z noexecstack`
  overrides the request; unextracted archive
  members do not contribute. `test-import` covers metadata and retry parity;
  `tests/linker/stack.c`, included by `test-foreign`, covers original
  direct/archive/COMDAT selection and diagnostics at 1/2/3/8 lanes. The linker
  guide's "Explicit executable-stack requests in foreign objects" records
  the conservative grouped/excluded-marker policy and the boundaries of these
  producer tests.

## Foreign tests

`tests/linker/section_flags.c` covers `SHF_EXCLUDE` in direct inputs and selected
regular/thin archive members, excluded definitions that retain their archive
selection position, replacement definitions, live references to excluded
definitions, nonallocated notes, pruned unwind records and section bounds.
The original assembly inputs live in `src/samples/linker/section-flags/`. References
retain the binding, type and visibility of excluded definitions, matching the
external linkers. An excluded global definition makes a retained weak reference
strong at final conversion; it still blocks a later replacement archive from
loading. A direct replacement definition can win instead, following GNU ld;
lld diagnoses a retained reference to the original discarded section in that
case. The oracle tests record this difference explicitly. Existing undefined
symbols retain GNU ld/LLD's archive extraction behavior; only retained
relocations require a final definition. All test lane counts (1/2/3/8) must
agree for static/shared conversion and the conversion before GC. `SHF_LINK_ORDER`
inputs in an unselected member or excluded section stay harmless; retained
`SHF_LINK_ORDER` sections are ordered by their linked sections' addresses and
kept or discarded with them under `--gc-sections`
([#4305](https://github.com/buster14a/buster/issues/4305), covered by
`tests/linker/section_order.c`).
GNU ld and lld link and run the supported controls under `--cross-check`.

`./build/compiler test-foreign [--seed N] [--functions N] [--directory PATH]
[--cross-check] [--keep]` (about 2.4 s on the 9700X, and 2.9 s with
`--cross-check`, 1.7 s of each the slow lanes' pauses below) checks
`linker/resolve.c`. Every resolution runs with groups of 1, 2, 3
and 8 lanes, with partitions of about 16 records
(`ForeignCommand.partition_records`) so that the cases' few records spread
over every lane, which must describe it byte for byte alike: the loaded
objects, every name's resolution, winner and counts, every symbol's name id
and every COMDAT group's fate.

- programs: `test-link`'s seven sets, each unit's object written by the object
  writer, resolved four ways: every unit an object; the units after the first
  in an archive after it; split between an archive and a thin archive; and an
  archive before the first unit, which only lld's back references load. Every
  name must be defined, but the linker's (`runtime_linker_name`), the weak
  references to nothing and, for the sets that call libc, libc's, which bind
  to `libc.so.6` through the system's `libc.so` script, with the crt objects
  and libgcc where GCC's driver puts them;
- compiled programs: C sources `clang` compiles (and C++ that `g++` compiles at
  `-O0`, for COMDAT groups of inline functions and templates), resolved as
  cases with what each must give (`foreign_test_outcomes`): commons of two
  sizes beside strong and weak definitions; GNU ld's common rule (a common
  symbol loads the member that defines its name as global data, not one that
  defines it as a function, weakly or as another common); weak and strong
  definitions; a name two archives define, in both orders, a member that needs
  an earlier member of its own archive, a thin archive, `--whole-archive` and
  `-u`; back references; a shared library beside an archive in all five orders
  with the object; a duplicate; undefined names; a PIE linked with libc as
  GCC's driver links one; COMDAT groups in objects and archive members,
  among them a member loaded for a later one; a strong reference before an
  archive whose member defines the name and an object after it that defines
  it too, weakly (the member loads and its definition wins) and strongly (a
  duplicate); a shared library that refers to a name an archive after it
  defines, needed and under `--as-needed` (the member loads), and under
  `--as-needed` with nothing needing it (nothing loads); a thin archive
  that holds another archive's member (GNU ar's `/N:M`); and two libraries
  that give one soname (#4194), the loader's one `DT_NEEDED` name: needed
  both, the later one's export is undefined, as GNU ld and lld refuse it; as
  needed after a needed one, skipped; as needed and unneeded before a later
  one, the later one binds it, as GNU ld (lld keeps the first, a counted
  difference); one library on both sides of its reference; a library
  shadowed in the round that needs it, whose name goes to the next library
  that exports it; and one shadowed a round after it is needed, whose name
  goes to the archive member after it, as both linkers link them;
- versioned library references (#2911): a needed library's `foo@V1` leaves
  an archive's unversioned `foo` unloaded, including when `--as-needed`
  retains the library in a later round. Regular references still extract,
  and a definition already loaded stays eligible for export by its bare name.
  The raw `link-foreign` cases run their executables and inspect `.dynsym`.
  `--cross-check` compares the no-extraction output with GNU ld/lld; the
  selected-definition controls preserve Buster's existing export-by-name
  behavior, which differs from their version-sensitive export selection;
- with `--cross-check`, which needs `ld.bfd`, `ld.lld`, `clang` and (for the C++
  cases) `g++`: each program and case linked by GNU ld (`--trace` twice, `-Map`
  and `-y`) and by lld (`--why-extract`, `-Map` and `-y`). The members each
  loads (GNU ld names a thin archive's by its path), each winner (its symbol's
  address in the output's `.symtab` within the map's input section of the
  object and section the resolution chose; TLS symbols from `PT_TLS`'s
  address; not symbols of `SHF_MERGE` sections, which linkers merge), each
  group kept exactly when its first section is in the map, and the `-y` lines
  about loaded objects (GNU ld's, every one, for names in two objects or more
  but the linker's; lld's, each one, since it prints a definition only when it
  takes the name over) must be the resolution's, and a link fails exactly when
  the resolution leaves a name undefined or defines one twice. Where a case
  says a linker differs as `linker/resolve.c` documents (GNU ld with back references
  and an archive before a shared library and its object; lld with GNU ld's
  common rule, an as-needed library nothing needs, whose references it
  counts, and a thin archive of another archive's member, which lld 23
  refuses; both for a member loaded for a later one, whose COMDAT group they
  keep), its differences are counted apart and printed as a count;
- malformed inputs, each refused naming its place (the failure's error, input
  and member, and the reader's error, section, symbol, type and offset): a
  compiled object with one field changed (a symbol's binding, type, section
  index, common alignment or name; the symbol table's first global; a
  relocation section's link, target or type), a broken archive member (refused
  only once it loads), a thin archive's missing member, a member that isn't an
  object, a script that doesn't parse, a `-l` name no directory has, a missing
  file, a FIFO (refused, not waited on), an input of four bytes (the ELF
  magic alone), an unknown option, and a shared library under `-Bstatic`, on
  the line or by a script, when the command refuses it
  (`static_refuses_libraries`); the vector path's own reports (#3453):
  2,304 copies of an object with a
  field changed (each global symbol's `st_info` at its 256 values, its name,
  section index and a common symbol's alignment; two faulty symbols of one
  batch, of which the first is reported; each section header's and the file
  header's fields), each read or refused as expected, and string
  tables that don't end with a NUL (the object's own, moved to the file's end
  with bytes after their last NUL, which must read as the object does; a
  symbol named by those bytes; a table with no NUL); and the paths of a thin archive's members
  beside it, in the root for an archive in the root (#4201); a script's
  directory without the slashes that end it, as GNU ld's `ldirname` gives it,
  and none for a script in the root or without a directory, whose inputs
  `foreign_find` then looks for at `/name` (in the root, as lld does) or in the
  working directory, as also for a script after exactly two slashes
  (`//libscript.so`, which lld takes for a network root and GNU ld's
  `ldirname` for none: both look in the working directory); and a `-L`
  directory that ends in a slash joined with a second one, as GNU ld joins it. Each malformed object and each file
  that fails is resolved again on 2 and 3 lanes, each lane in turn pausing
  2 ms at every decision to go on (`ForeignCommand.slow_lane`), so that the
  others go on to the next phase and fail there while it decides: the
  failure must be the same, and a watchdog fails the test if the lanes wait
  for each other for 60 s. Then a group that can't start (in a child whose
  `RLIMIT_NPROC` leaves no room for a thread, which doesn't bind root) must
  fail as `FOREIGN_ERROR_LANES`, with CPUs given and without;
- page edges: inputs given in memory (`ForeignArgument.bytes`) ending at a
  `PROT_NONE` page: every prefix of an object and of an archive, and the object
  with each byte set to 0, 0xff and a random value, and after a whole object a
  `--whole-archive` member that is a prefix of one up to its first section
  header, and an object whose `e_shoff` and
  `e_shnum` put its table across or past its end (the header pass reads the
  next object's while it reads one, #4393), each resolved or refused cleanly;
  a read past the end faults;
- extended sections: an object made by hand of 65,527 sections, its global
  symbols in sections 65522 and 65521 through `SHN_XINDEX` (the values of
  `SHN_COMMON` and `SHN_ABS`) beside an absolute and a common one: each must
  be what its `st_shndx` says, and with a second object that
  defines the first strongly too, a duplicate;
- shared libraries' versions (`tests/linker/versions.c`, #1590), with
  `ForeignCommand.library_versions` enabled:
  libraries `clang` builds with version scripts, libA's `foo@V1` of
  `libB.so` against libBs of `foo@V1` alone and of `foo@@V2` alone, a libC of
  `foo@@V1` and 40 libraries of another name, under `--as-needed`. The
  failure (the library, its reference or need, and the provider) or the
  libraries needed must be the case's: libB not kept for `foo@V1` (libA's
  `DT_NEEDED` names it), libC kept for it, also as the 42nd library;
  `foo@V1` refused where no library exports it; libA's need of `V1` refused
  against a libB without it; the same linked without the flag, as
  `link-foreign` links it; and libA's references unchecked without a libB on
  the line. The unversioned cases add a searched library's reference to the
  on-line as-needed library only it names (QEMU's libmvec shape, #4952),
  the same through a searched provider, and that referrer refused where no
  search finds the library it names; and a DT_NEEDED dependency found only
  through `-rpath-link`, which is searched before `-rpath`'s directories
  as GNU ld searches it (#4958).
- unversioned library references (the same file, #2910): needed libraries'
  missing strong references are refused after the executable winners are
  known. Default library exports satisfy them, including a default version,
  but non-default-only exports do not. Visible strong, weak, protected and
  absolute executable definitions satisfy them and suppress unnecessary
  providers; hidden/internal definitions do neither. A definition after
  the provider, an object's or a late archive member's, leaves it needed
  for a root's reference, as GNU ld needs it when it comes (#4631; lld
  drops it). Cases cover weak
  references, dropped libraries, the `DT_NEEDED` and unknown-dependency
  exemptions, transitive and reversed providers, archive-extracted
  definitions, two references with only one executable-satisfied, and the
  unchanged raw mode. Each runs on 1/2/3/8 lanes (the C source driver's
  `check_test_driver_unversioned_libraries` was retired with that driver in
  #5156).
- version script tests (#6372) check the winning version against libc's `fnmatch` on 4,096 generated names,
  including a script with 97 patterns. Names of 0 through 320 bytes end at a guard page to test short
  tails, matches across 64-byte boundaries and bytes that collide in the filter. The command driver
  checks the shared library's exports and versions on one and three lanes.

The files go in a new directory under `--directory` (`TMPDIR` or `/tmp`),
removed unless `--keep`. `--seed N` changes the generated programs, and
`--functions N` the workers of the set that takes them. The default 9700X job
runs it with `--cross-check`.

## Foreign benchmark

`./build/compiler benchmark-foreign [--functions LIST] [--filler N] [--seed N]
[--lanes LIST] [--cpus LIST] [--runs N] [--directory PATH] [--kinds LIST]
[--linkers] [--keep]` (about 9.3 s on the 9700X with `--linkers`) resolves
`link_program.c`'s programs that call libc, written as objects, 200 workers
per unit: one worker, 2,000, and synth's shape (102,400 workers in 512 units,
up to 64 filler instructions each), or with `--functions` a program of each
count. Each is resolved as GCC's driver links it (`--kinds`: `dynamic`, a PIE
against `libc.so`'s script, libgcc and the crt objects; `static`, against
`libgcc.a`, `libgcc_eh.a` and `libc.a` in a group, whose members the rounds
load; and `members`, the dynamic one with every unit but the first in an
archive), for each lane count of `--lanes` (1 by default), the
lanes pinned to `--cpus` in order. It reports what the resolution did (its
inputs, objects, members, rounds, global symbols, groups, names and
partitions) and medians of `--runs` runs (21) after a warm-up: the whole
resolution and each phase (open, indices, headers, symbols, exchange, resolve,
load, groups and winners), the slowest lane's. With `--linkers`, mold
(`--perf`) and wild (`--time`) link the same command lines on one thread, 11
runs after a warm-up, and the medians of their phases that do the same work
are printed: mold's `read_input_files` and `resolve_symbols`, wild's opening,
loading, resolving and section resolution. Run it under the 9700X's lock with
`taskset -c 2` for one lane, or with `--cpus` for several.
`docs/object-writer-and-linker.md` ("Steps 1 to 5, as built") has the numbers.
The default 9700X job runs it after `benchmark-executable`, pinned to one allowed
CPU: with `--linkers` on the daily and dispatched runs and on pull requests
that change `tools/dev/resolve_benchmark.c`, since mold's and wild's times don't depend
on a pull request, and without it on other pull requests. Like the others,
its measurements are informational.
