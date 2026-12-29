# foreign-driver

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `--icf=all` folds identical code and address-insignificant constants in a
  final link with the fixed layout. `--print-icf-sections` lists the selected
  sections and their duplicates. See [the folding pass and its tests](foreign-gc.md#identical-code-folding-6369).
- `src/buster/linker/driver.c` supplies `link-foreign`, a raw input
  command using the built-in resolver/converter/writer. The caller supplies
  startup objects and libraries in order, as GCC's driver hands them to GNU ld,
  whose `--eh-frame-hdr`, `--hash-style=gnu`, `-m elf_x86_64`, and whose
  `--no-eh-frame-hdr` suppresses the `.eh_frame_hdr` it otherwise emits (#5034),
  and `-z relro`/`noexecstack`/`text` it takes as what its output is
  already, whose `-z execstack`/`noexecstack` (last of them) set `PT_GNU_STACK`'s
  `PF_X` and govern executable-stack inputs (#5031), whose `-z notext` takes the ABS64 relocations of every section that isn't written as `DT_TEXTREL` dynamic relocations (#5034), and so makes no copy for them,
  whose `--build-id` styles it honors (`sha1` 20 bytes, `md5`/`uuid`
  16, `0xHEX` exactly those bytes; an unrecognized style warns and keeps its
  own hash, #5044; bare `--build-id` keeps its own hash over the chunks),
  whose `-z defs`/`undefs` and `--no-undefined` refuse the link's own unresolved references
  (in `-shared` too, naming the symbol and its object) and whose `--no-allow-shlib-undefined` alone checks
  needed libraries' references (#5043, splitting #4977's merged check), whose `--sysroot` directory absolute
  linker-script members resolve under (#4983), whose `--version-script`
  global patterns export and local patterns hide (#4989) by one rule, GNU ld's, lld's and mold's: an
  exact name counts before a wildcard and that before a bare `*`, a global wildcard before a local one, of
  equal wildcards the last (of bare `*`s the last node's, global or local), and a name that no pattern has is exported (a localized definition's own references bind
  locally, hidden rather than through a `.dynsym` entry it has none of, #5147), whose named
  version nodes write `.gnu.version_d` with each export at its node's
  version, and whose `.symver` definitions (`name@VER` hidden, `name@@VER`
  default) export at their versions (#5025), where a reference to the bare name reaches
  the default version, without also exporting a bare copy of a name that only versioned aliases define (#5554),
  nor of one beside its own version at the same place or in the same object. Two strong definitions of one version, or of
  the bare name, which a default version and a plain definition both are, fail the link unless one object has the plain one and its
  default version, as `.symver f,f@@V1` makes them. With `--allow-multiple-definition` the first one in the link wins, and
  each version is exported once, at its default definition if it has one,
  whose refusals name their causes — a TLS
  mismatch by symbol, both inputs and the defining section; a discarded-COMDAT reference by symbol,
  referencing section and the discarded section; other relocations by section name and offset (#5037) —
  whose `--wrap=SYM` sends undefined references
  to `__wrap_SYM` and `__real_SYM` ones to `SYM` itself (#5034), whose `--defsym=SYM=number` defines an absolute
  symbol over an object's own (#5034) and `--defsym=SYM=OTHER[+N]` one at another symbol's place, which moves with
  it (`foreign_link_defsyms`, #5848), and whose `-z now` it emits as
  `DT_BIND_NOW` with `DF_BIND_NOW` and, in a PIE, `DF_1_NOW` (#4908), whose `-z origin` it emits as
  `DF_ORIGIN` with `DF_1_ORIGIN` (#5034), whose `-O<level>` and
  `--sort-common` it takes as the hints they are, whose long options also take
  one dash ([which words](../linker-options.md#one-dash-or-two-5023-6641)), and whose bare `-z KEYWORD` and `-zKEYWORD` forward as
  `-Wl,-z,KEYWORD` does (#5034), whose `-z pack-relative-relocs` packs RELATIVE
  relocations into `DT_RELR` with its `GLIBC_ABI_DT_RELR` version need where a needed library
  defines it, whose `-Bsymbolic-functions`/`-Bsymbolic-non-weak-functions`/`-Bsymbolic` protect a
  shared library's own definitions so its references bind locally (`-Bsymbolic` also setting
  `DF_SYMBOLIC`), whose `--version` prints the version line and exits (#5033), and whose `-v` and `-V`
  (which also lists the emulations) print it and link, or exit 0 without an input (#5844),
  whose `--allow-multiple-definition`/`-z muldefs` let the first definition win,
  `-z stack-size=N` sets `PT_GNU_STACK`'s memory size, `-z separate-code` (the
  fixed layout) and `-z noseparate-code` (compact segment file offsets,
  addresses still a page apart) choose the segment spacing in that layout,
  `-z common-page-size=N` (a power of two) aligns its segment transitions to
  it, `-x`/`--discard-all` leaves no local in the symbol table while
  `-X`/`--discard-locals` is the default (only `.L` temporaries dropped) and
  `--discard-none` keeps even those, `--exclude-libs=LIBS`
  keeps the definitions of the archives it names out of the dynamic symbols
  ([its names](../linker-options.md#supported-options)), and `-b binary` embeds each following input as a
  synthetic object with `_binary_<mangled name>_start`/`_end`/`_size` symbols
  (#5034). It writes every kind (#394): static executables (with `libc.a` or
  without libc, `-static`), static PIEs (`-static -pie`), dynamic PIEs (`-pie`),
  position-dependent dynamic executables (`-no-pie`, #1503: `ET_EXEC` at a
  fixed address with the interpreter; the last of `-pie` and `-no-pie` counts,
  `-static` makes either static and `-shared` a library, as lld takes them;
  a static kind starts its inputs under `-Bstatic` for the `-l` search and
  refuses a needed shared library; `ForeignCommand.static_refuses_libraries`,
  used by the deleted C source driver's mixed links before #5156 and covered by
  `test-foreign`, refuses any shared library opened under `-Bstatic`, given by
  path, by `-l` or by a script, needed or not, as GNU ld and lld do)
  and shared libraries (`-shared`, `-soname`), with copy relocations and their
  aliases, `__start_`/`__stop_`, `STB_GNU_UNIQUE`, lld's rule for libraries'
  own references, lld's regular symbol table, and a dynamic PIE's own IFUNCs
  through the writer's stubs and `IRELATIVE` relocations; a shared library
  refuses an IFUNC that isn't preemptible, and a static link refuses every
  IFUNC a fixup reaches unless its entry is glibc's startup, recognized by its
  files (the system's `crt1.o` or `rcrt1.o`, by identity, then `libc.a`'s
  `__libc_start_main`), which applies their `IRELATIVE` relocations, or
  `--startup-applies-irelative` says the program's own does. It keeps the
  inputs' DWARF (`linker/debug.c`), which `-S` and `-s` leave out and which
  `--compress-debug-sections=none` leaves uncompressed as written (a
  compressor is refused by name, #5034). It takes
  GCC's `collect2` LTO plugin options (`-plugin` for `liblto_plugin.so` or
  `LLVMgold.so`, and `-plugin-opt=...`) when no input needs the plugin, and
  refuses a direct object or loaded archive member that is a slim LTO object
  (one defining `__gnu_lto_slim`), or raw LLVM bitcode, by input, member and
  section (#816). A fat LTO object's ordinary sections link and its
  `.gnu.lto_*`/`.llvm.lto` sections drop (#5032). It refuses
  relocations that it doesn't read, clang's compact ones (`-Wa,--crel`,
  `SHT_CREL`) and `SHT_REL`, by input, member and section, but takes those that
  apply to an `SHF_EXCLUDE` section, as `-fprofile-use` objects have them (#6305). The needed libraries' reference and version check for executable
  kinds is on by default (#4947; `--allow-shlib-undefined` and `-z undefs`
  turn it off, `--no-undefined`/`--no-allow-shlib-undefined` and `-z defs`
  on, the last against `--allow-shlib-undefined`), and `--dynamic-list FILE` exports its listed defined
  names in a dynamic executable's and a static PIE's `.dynsym` (#4955);
  `-rpath-link DIRS` is searched first for DT_NEEDED names in that check,
  as GNU ld searches them (#4958). A non-alloc PROGBITS section carrying
  defined symbols, or named as an identifier (`__llvm_covfun` and kin),
  keeps its atoms with relocations resolved and is emitted as a named
  section (#5069); identifier-named mergeable sections are not string-pooled.
  The fixed layout writes such a section, when it has no relocations, as GNU
  ld and lld do (#5199): one non-alloc output section per name, in link
  order, after every loaded segment, at address 0 and under no program
  header, its symbols at their offsets in it, so `llvm-cov` reads a
  fixed-linked `-fcoverage-mapping` binary. One with relocations stays in
  `.rodata` under its name, where they resolve as before.
  `--image-base=ADDR` sets the image base
  (page-aligned down in the layout; a PIE given a nonzero base becomes
  ET_EXEC at it, as GNU ld writes it), while `-Ttext=ADDR` (and
  `--section-start=.text=ADDR`) derive the image base so `.text` begins at
  ADDR, for a position-dependent executable (a PIE at a nonzero address
  becomes ET_EXEC there; a shared library, a static PIE, a script and an
  unaligned address refuse it by name). `-Tdata`/`-Tbss`/`-Ttext-segment`
  and `--section-start` for another section refuse by name — the fixed
  layout packs its segments, so a section address is a linker script's to
  give (#5034). `--require-defined=SYM` refers to SYM as `-u` does, so that an
  archive's member that defines it is loaded and section GC keeps it, and refuses the
  link when nothing defines it
  ([the rules](../linker-options.md#required-names-6638)); `--undefined-version` and
  `--no-undefined-version` are taken without effect
  ([what the others do](../linker-options.md#supported-options)).
  `--trace` (`-t`) prints the objects and archive members that the link loads and the libraries that it needs,
  `-Map FILE`, `--print-map` and `--cref`
  write GNU ld's map after a successful link (#5034): memory configuration,
  output sections with their input sections, discarded input sections, and
  the cross-reference table with `--cref`; the format is an approximation of
  GNU ld's, for diagnostics. In a `-T` script, a section whose `AT`
  breaks the LMA delta of the sections before it starts its own `PT_LOAD`
  with `p_paddr` its LMA and a VMA-congruent file offset, and keeps its
  flags (#5054).
  With `PHDRS`, an output section without a `:phdr` list is in the segments of
  the last list before it, or of the first one where none comes before, as GNU
  ld places it, also where the section that has the list is empty and dropped
  (lld takes the first `PT_LOAD` where no list comes before). `:NONE` keeps a
  section, and those that take its list, in the file but in no segment.
  A `-T` script's link gets `.eh_frame_hdr`, as GNU ld's
  `--eh-frame-hdr` builds it, wherever it has an `.eh_frame` output section
  with records (#5201): 4-aligned in the section the script names, right after
  `.eh_frame` where it names only that, or after an orphan `.eh_frame`. Without
  `PHDRS` the header gets its own `PT_GNU_EH_FRAME`; with `PHDRS` the script
  declares it or goes without, as GNU ld does.
  It also gets `__start_NAME` and `__stop_NAME` for an output section `NAME`, a C
  identifier, that holds the input sections `NAME`, one that the script names or
  an orphan, as GNU ld defines them (#6309): an object's definition, `--defsym`
  and the script's assignment come before them, a `PROVIDE` doesn't. Where the
  script discards the input's section or renames it, a strong reference is
  refused as undefined and a weak one is 0. An assignment, `PROVIDE` or `ASSERT`
  that reads what isn't placed yet waits for the orphans, and reads `.` where it
  stands. An absolute definition of 0 comes before a `PROVIDE` too. Orphans of
  the name of a section that the script has, but whose name no pattern matches,
  go into that section, after its contents, by GNU ld's rule: where it has no
  contents, or its first input has their type and it isn't `(NOLOAD)`.
  `-m elf_i386` writes ELF32 through a `-T` script's layout alone, and is refused
  without one, as the fixed layout is ELF64 (#6016).
  Literals and constants are merged ([guide](foreign-literals.md)), CIEs pooled
  and the debug sections' strings merged by default, as the other linkers do
  (#5841): `--no-merge-strings`, `--no-dedup-unwind` and
  `--no-merge-debug-strings` turn them off. `-r` does neither of the first two,
  and refuses `--merge-strings` and `--dedup-unwind`; it drops clang's
  `.llvm_addrsig`, whose symbol indices it would make wrong, and its
  `.llvm.call-graph-profile` (#6305), and refuses an
  object with any other `SHF_EXCLUDE` section, which the import gives no atom,
  by its file and section, unless the section goes with a COMDAT group that
  lost (#5909). Section GC is off by default. Its process
  leaves its inputs' mappings and its arenas to its exit, with the exit helper
  where it started no lane, but not its output's shared mapping, which would
  hold the output open for writing (`ETXTBSY`) until the address space's
  teardown, after the caller's wait where another holder of the address space
  ends it (#5055); and takes its arenas' huge pages unadvised where
  the host gives them to every mapping (#4273; the contract's "Memory and the
  process's exit"); its path tests link with the helper forced and refused and
  with the advice kept and left out, on one lane and on three, into the same
  bytes. Its threads test also runs each program from the command's exit,
  where ptrace stops it before its address space goes
  (`foreign_driver_test_link_traced`; untraced under AddressSanitizer, whose
  leak check ptrace-attaches the threads at the exit), and its run checks
  report how a failed run ended: the spawn's error, the exit status or
  signal, a timeout, and the program's first line of standard error.
  It runs on the lanes its objects pay for (#594, `foreign_driver_lanes`): one,
  and one more per 3 MB of its objects, their compressed sections counted at
  their decompressed size (#5847), and the most where its archives have 5 MiB
  of symbol indexes (#6429); at most 8 and one per core of the CPUs
  it may run on, which lane 0 decides by opening the command line's first inputs
  (`foreign_open_first`) before starting session threads, so that a link of a
  few objects runs on one lane with zero worker threads (#4273); or with
  `--lanes N` on N, at most one per CPU. Its session (#905, `lane.c`) creates
  only the chosen lanes once (`0` threads for 1 lane or one CPU), its lane 1
  counting the cores without `--lanes` (`BUSTER_LANE_SESSION_PER_CORE`), and
  runs it on one lane if they can't start, `--lanes` or not.
  On more than one lane on the vector path, the conversion
  (`linker/convert.c`) runs its global names, objects' maps, relocations and
  `link_check_lanes` (`link.c`) on that many lanes (`linker/convert_lanes.c`,
  #87), into the exact path's link; the resolution, the conversion and the
  write are rounds of the link's flow (a `LaneFlow`) on the session's lanes,
  which keep their scratch arenas from one to the next (#501), and `--time` reports
  the lanes, the session's start, the first inputs' opening with their
  objects' bytes and the resolution's, the conversion's and the writer's
  phases.
  With `--version-script`, the conversion compiles the patterns once and each lane records the winning
  rule for its names (#6372). Visibility, version assignment and export collection share that decision.
  A `.symver` definition's visibility follows its own version's node instead (#6408), and an executable exports it only if
  this decision or another option exports its name. The [pattern matcher](../linker-suite.md#version-script-patterns)
  uses the linker's name table for exact names and scans for required substrings 64 bytes at a time.
  [The command contract](../../docs/foreign-driver.md) has the details. Its tests
  (`tests/linker/driver*.c`, `tests/linker/options.c`, `tests/linker/copy.c`, `tests/linker/bounds.c`)
  run through `test-foreign --cross-check`, and `test-foreign-corpus`
  (`tests/linker/corpus.c`) compares it with lld and mold on a corpus
  ([Foreign corpus test](foreign-corpus.md#foreign-corpus-test)).
  Static inputs may define `__tls_get_addr` as an ordinary function: its
  calls, address, GOT slot and unwind/debug references are preserved while
  general- and local-dynamic TLS accesses still relax. The driver tests cover
  definition-only, ordinary-call and mixed TLS-access links, with and without
  debug information, on both paths and all lane counts, against GNU ld and lld.
  Its path tests link `-pie -no-pie` as a position-dependent executable (at
  `BUSTER_EXECUTABLE_BASE`, with `.dynamic` and no `DF_1_PIE`, RELR or
  RELATIVE relocation) and `-no-pie -pie` as a PIE, by both paths and every
  lane count into the same bytes, which run. Two libraries of one soname from
  two directories, given by path (#4194), link in four orders as GNU ld links
  them: both needed, refused for the later one's export; and both needed with
  the exporter first, the first under `--as-needed` and unneeded before the
  later one, and one library given before and after its reference, each
  needing one library and running; and both under
  `--as-needed`, needed in one round, the second's name going to a third
  library, needed beside the first, as both linkers link it. A script names a
  library by a quoted name with spaces (#4199). The mixed-driver tests link #4325's cases
  with buster and with GNU ld 2.42 (`clang -fuse-ld=bfd`) and compare the
  acceptance, the `DT_NEEDED` entries and every run: a provider decided after a
  later referrer of its pass is followed, an unversioned reference's provider
  listing names for the versioned ones, a lister that a later round needs (for
  an `--as-needed` library's late references or a member's), and GNU ld's
  `DT_NEEDED` search (`-lm`'s `libm.so.6`, `-rpath`, `DT_RUNPATH` and `$ORIGIN`,
  a dependency no search finds, a found library's own references), an
  archive member that loads past a namesake GNU ld passes over (#4630: the
  issue's line, a member refused for its own undefined reference, no later
  exporter, the member between two namesakes, and a regular reference that
  needs the namesake), and a provider with a name of its own needed for a
  reference a later member or object defines, and its own provider in turn
  (#4631), and a library of a soname of its own that a needed library lists,
  passed over as GNU ld's needed list passes it (#4652).
  `SHF_LINK_ORDER` sections (#4305) are ordered by their linked sections'
  addresses, and kept by section GC exactly when those are, as lld keeps them;
  `tests/linker/section_order.c` (`src/samples/linker/link-order`) links the issue's
  reproducers and its own tables as static executables, static PIEs and shared
  libraries, with and without GC, on both paths and one and three lanes, and
  with `--cross-check` against GNU ld and lld.
