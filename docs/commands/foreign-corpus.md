# foreign-corpus

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Foreign corpus test

`./build/compiler test-foreign-corpus [--sqlite DIR] [--lua DIR] [--self DIR] [--llvm DIR]
[--compilers LIST] [--linkers LIST] [--directory PATH] [--keep] [--suite DIR [LINK...]]` is #86's
differential test of `link-foreign`, and #394's. Each program of its corpus is
compiled by each compiler of `--compilers` (gcc and clang) at -O2, their
default PIEs, then linked from one command line by `link-foreign` (this
executable, as a process of its own), by lld and by mold (`--linkers`), with
GCC's crt objects and libraries around the program's objects and archives, as
each kind of output GCC's driver links: a dynamic PIE, a static executable
(`crt1.o`, `crtbeginT.o` and `--start-group -lgcc -lgcc_eh -lc --end-group`),
a static PIE (`-static -pie --no-dynamic-linker -z text`, `rcrt1.o`) and a
shared library (`-shared -soname libcorpus.so`) of the program's library part,
compiled again with `-fPIC`, which a PIE of the rest that lld links against
lld's library loads, from each linker's directory with that linker's library.
The three outputs must:

- run alike: each run's exit status, output and errors, from directories of
  the same name, with the same arguments, input and environment;
- have the same `.symtab` symbols with the same sizes: each named entry's name,
  binding, type, visibility, size and whether it is defined or absolute, as a
  multiset, but for `STT_FILE` and `STT_SECTION` entries, the names each linker
  defines for itself (`foreign_corpus_synthesized`), mold's `$` labels and
  `__abi_tag`, which the crt object's ABI note holds and `link-foreign` writes
  as a note of its own;
- agree on the dynamic section (`DT_NEEDED` in order, `DT_SONAME`, the PIE
  flag, `DT_INIT`, `DT_FINI` and the arrays' sizes), on `.dynsym`'s names at
  their versions, with an export's version default or hidden and an import's
  library, and on the dynamic relocations by symbol and class (a GOT
  slot, `GLOB_DAT` or `JUMP_SLOT`; `COPY`; `R_X86_64_64`; `TPOFF64`;
  `DTPMOD64`; `DTPOFF64`; `IRELATIVE`, in `.rela.iplt` too, where a static
  executable of `link-foreign`'s has them as GNU ld does, each by its
  resolver's name and whether it writes a GOT slot or a pointer in data, and
  each writing a place of its own), with as many relative ones as lld's. A
  resolver's name is the first of the names the image's `.symtab` gives its
  address that the other image gives one of its resolvers too, since lld
  moves an IFUNC whose address is taken to its stub, and so does mold every
  IFUNC of a static executable. The comparison reads static executables
  (`ET_EXEC`) too, and fails an output it can't read.

And `link-foreign`'s program must come out byte for byte the same when it links
on eight lanes (`--lanes=8`), through the resolution's, the conversion's and
the writer's lane paths, as on one. Each kind but the shared one is also linked
with `--incremental` (#5397), whose slack slots must stay their own atoms' when
the writer reorders the atoms for link order: its runs must be `link-foreign`'s
own, and its `.text` at least 256 bytes larger, so that a link that reserves
nothing fails (#5843).

What a reference linker writes as its own valid choice is classified, counted
and printed as documented ("differs, as documented"), never dropped silently
(`foreign_corpus_reason`): mold leaves weak undefined names without a version
out of `.dynsym`, keeps COMDAT groups' signatures as absolute locals, drops
`__FRAME_END__` (and `crtbeginT.o`'s `__EH_FRAME_BEGIN__`), binds a copy's
aliases weakly, writes internal visibility as hidden and the
`__start_`/`__stop_` names local (and defines them for every section named as
a C identifier, though nothing refers to them), and keeps a few GOT slots that
lld relaxes; in a static executable and a static PIE it writes a hidden
symbol made local with default visibility, in a static executable an IFUNC
as a function at its stub, and in the PIEs a pointer to an IFUNC outside the
GOT with an `IRELATIVE` relocation of its own, where `link-foreign` and lld
relocate it relative to the IFUNC's stub (each such row of mold's must be one
of `link-foreign`'s stub pointers, one for one, by the IFUNC's resolver);
lld leaves an `R_X86_64_64` to a library's data that it scanned before the
reference that copies it symbolic, gives a function that code both calls and
loads from the GOT a second slot, writes an IFUNC whose address is taken
as a function of no size at its stub, relaxes a GOT load of a name the output
defines to its address where `link-foreign` and GNU ld keep the slot, and
binds a vague-linkage definition's references symbolic where `link-foreign`
binds one locally; both keep the symbols of `libc.a`'s
`.gnu.warning` sections, which `link-foreign` leaves out with them. A weak
definition whose copies in the inputs differ in size (a header instantiation
compiled differently in different members) is kept from another input than
another linker keeps it from, and a member extracted for a vague-linkage name
another loaded member also defines brings definitions the other linkers leave
out, which is counted as documented only where `link-foreign`'s and lld's
`--trace` say that one side alone loaded a file that defines the name. Of a
COMDAT group that several loaded files have, each linker may keep another's copy,
and one copy may refer by name to what another refers to by section: a GOT slot
that one side has alone is documented for such a name. Any other
row one side has alone fails the test, and the first 12 are printed.

**The contents** of each output, the other linkers' too, are checked for a part
of its relocated fields (`tests/linker/corpus_contents.c`): in the sections that
a strong global function or object outside COMDAT groups names, once in the
output, each field must reach its symbol, directly, through a stub, by the
dynamic relocation there or through the symbol's GOT slot, and the other bytes
must be the input's.

- **An instruction with a GOT slot** may become one of those that the psABI allows, with the same
  register and width (`foreign_corpus_rewrite`). The test's table of them is from GNU ld's, lld's, mold's and wild's outputs.
- **A dynamic relocation's type** has to write the address that is read there: a `JUMP_SLOT`, which may wait for its
  stub's first call, is only for stubs. In an output that moves, an address without a relocation is wrong.
- **The output's names** are the files'. Each name that it defines, local ones too, is one that a file defines, a linker's own, or a
  library's data that it copies. Each import is one that a file refers to (`tests/linker/corpus_names.c`). mold's `--trace` also names members that
  it didn't load, so its output is checked against `link-foreign`'s files, which this confirms.
- **What it skips:** thread-local fields, those to sections whose place isn't
  sure (merged strings and constants) and those to names without one definition. The report counts all of them. An output in
  which no field was checked, though its files have some, fails.

**Faults are planted** into copies of `link-foreign`'s outputs, and each has to
be seen, and it alone: swapped versions, a default version made hidden, imports
from another library, a symbol of a name that no file defines, a longer data
symbol, a relative relocation left out, a slot for another import, a wrong
value in the first checked field of each kind, and at the right address another register, another call or another type
of dynamic relocation. For the reasons above, functions get the names of others that garbage collection dropped. A definition and an
import get a name that no file has. Whole debug sections are left out, one alone and all of them, one is added that no object has, and
`.debug_aranges` is cut off at the end of the file after each of its sets.

**Debug sections** are checked in full, whatever order a linker gives them. An object's `.debug_info` is where the output has a
unit of its size with the same bytes, and its fields say where the object's other parts are. Then an address has to reach
its symbol, where that has a sure place, an offset the same object's part of the other section, and one into merged
strings the same string. Nothing else may be in those sections. What has to be there comes from the objects alone, so a section that
the whole output lacks is missing, unless the link drops debug sections (`-S`), or makes an index in place of the names (`--gdb-index`). That goes for each section, also in an
object without a `.debug_info`. One that nothing leads to can't be found, and counts as missing. Of a COMDAT group's copies (`-g3`'s `.debug_macro`) lld,
auld and `buster-ld` keep one and write 0 for the others, and mold, wild and bald keep all.

**Compressed debug sections** of the inputs (zlib or zstd) are decompressed first and then checked like the others. Whether GCC's
objects have them without being asked is up to how the host's binutils were configured: the 9700X's `as` compresses, Ubuntu's doesn't. So
the corpus has its two programs a second time, as PIEs, with `-gz=zlib` (C) and `-gz=zstd` (C++). In those, faults are planted in
the fields that a compressed section has, and the inputs' `.debug_info` is damaged: a byte of its stream, its type, its
sizes, its place in the file. One that can't be decompressed is wrong, not skipped. The decoders are `buster-ld`'s own, so each section that they make is
compared with what GNU `objcopy --decompress-debug-sections` makes of the same file.

To try another default than the host's, put an `as` that runs `/usr/bin/as --compress-debug-sections=zlib "$@"` in a folder and name
the folder in `COMPILER_PATH`, which GCC reads.

**In the kinds that the contents check skips** a wrong value has to change what a program of the corpus does, in its status or
what it prints: for a thread-local field, one to a merged string or constant, and one to a name without one definition.

**`--output FOLDER FILE TRACE`** checks the contents of an output that some linker has made of a suite's link. `TRACE` names
the files that the link loads, as `buster-ld --trace` prints them. A stripped output needs `--twin FILE`, the same linker's
without `-s`: both have to be the same program, and the twin's fields are checked. `--redirects` is for lld and the
linkers made from it (`--wrap`). `--line FILE` has the link's whole line where it isn't the folder's `rsp` alone, and `--opened TRACE` names files that
may have been loaded beside `TRACE`'s, for imports. [`check-linked`](check-linked.md) calls it. Where an archive has several members of the name that the trace gives,
all of them are looked at, here and in `--suite`: `check-linked` gives them names of their own first.

**`--suite DIR [LINK...]`** takes mold's benchmark suite
([#6363](https://github.com/buster14a/buster/issues/6363)) or a folder like it in place of the corpus: each
folder in `DIR` with a response file `rsp`, or each one named, is linked there by
the `buster-ld` beside the test, on 1, 3 and all lanes with the same bytes, and by
each reference linker, then compared and checked as above. Outputs may have any
size and lie on a disk: a `--directory` in memory is refused. They are deleted
after their link, but with `--keep`. The corpus runs a suite of one link of its own.

- lld's output is compared symbol by symbol. Every other linker's gets the contents check alone,
  since their garbage collection keeps other sections.
- A link with `-s` is made once more without it, and has to have the same code.
- `--wrap` in the response file is heeded. lld also redirects an object's references
  to its own definitions, unlike GNU ld, mold and `buster-ld`.
- With `--gc-sections`, up to one symbol and one relative relocation in 10,000 may be
  on one side alone, and each such symbol needs a reason that the files prove (`tests/linker/corpus_reach.c`):
  - Files have different copies of a COMDAT group or a weak definition, and each linker keeps its own. One copy refers to
    the symbol, directly or through other sections that this side has alone, or has it as a second name, and another copy doesn't.
  - GNU ld and lld keep a COMDAT group as a whole, `buster-ld`, mold and wild each of its sections by itself.

  Each reference on the way has to be seen in the output, reaching the symbol, and the symbol's own bytes too, by the rules of the
  contents check. A reference in a section without a name can't be seen, so a symbol that only such a one explains fails.
  Of a local name that the output has several times, the check can't tell which one is the extra one. A dropped section that is
  still needed shows in the contents.

The corpus is two original programs, always, each also with compressed debug sections: C, of three translation units
and an archive (two members that load, one that doesn't), with threads,
thread-locals, libc's and libm's data and functions, constructors and
destructors, a weak reference, a `__start_`/`__stop_` registry and two
IFUNCs (an `ifunc` attribute's and `target_clones`'), called, loaded from the
GOT and pointed to from data, whose pointers must compare equal; and C++,
of two translation units, with iostream, exceptions across them, RTTI,
templates in COMDAT groups, inline variables and a thread. With `--llvm DIR`
(an LLVM installation prefix, its `include/` and `lib/` beside `bin/`), three
more, compiled by clang alone: `llvm`, an original C++ fixture that parses,
verifies and reassociates IR, writes and rereads bitcode, emits an object file
with the native target machine, reads it back and JIT-compiles a function with
MCJIT, linked against the shared `libLLVM` (the static kinds left out: no
archive of the whole of libLLVM is shipped beside it); `llvm-clang`, the same
shape over libclang's C API (`-lclang`), likewise dynamic kinds only; and
`llvm-support`, over `libLLVMSupport.a` and `libLLVMDemangle.a` alone (JSON,
memory buffers, paths and demangling), linked in every kind. With `--sqlite DIR`
the SQLite amalgamation's shell (`sqlite3.c` and `shell.c`), with `--lua DIR`
Lua's interpreter (its library as an archive) and with `--self DIR` this
repository's compiler, built by clang alone, join it, each with runs of its
own; the library parts are the C program's three archived units and its
counter, the C++ program's thrower, SQLite's `sqlite3.c` and Lua's library
(this compiler has none, and isn't linked as a library). The files go in a
directory under `--directory` (`TMPDIR` or `/tmp`), kept with `--keep` or on
a failure. The 9700X job's test step runs the original programs.
