# Raw foreign linker command

`build/compiler link-foreign` links other compilers' objects: it connects the
foreign input resolver, conversion and optional transformations to the
built-in executable writer. It takes raw linker inputs, as GCC's and clang's
drivers hand them to GNU ld; callers supply startup objects and libraries in
link order. It does not invoke a system linker to produce its output.

```text
build/compiler link-foreign [-o OUTPUT] [-e ENTRY] [-static] [-pie|-no-pie] [-shared]
    [-soname NAME] [--dynamic-linker PATH] [--no-dynamic-linker]
    [--lanes N|--threads N] [-s|--strip-all] [-S|--strip-debug] [--time]
    [--gc-sections|--no-gc-sections]
    [--icf=all|--icf=none] [--print-icf-sections|--no-print-icf-sections]
    [--merge-strings|--no-merge-strings]
    [--merge-debug-strings|--no-merge-debug-strings]
    [--dedup-unwind|--no-dedup-unwind] [--startup-applies-irelative]
    INPUT... [-L DIR] [-l LIB] [-u NAME]
```

Defaults are a static executable (or a dynamic position-dependent executable
when the command line names a dynamic linker or a shared library, with neither
`-static` nor `-pie`, #5050) named `a.out`, entry `_start`, the lanes
its objects pay for (below), and three merges, which the other linkers do by
default too (#5841): the debug sections' strings' ("Merged debug strings";
`--no-merge-debug-strings` concatenates them), string literals' and mergeable
constants', each kept once in every kind of output but `-r`'s
([foreign string merging](foreign-string-merging.md); `--no-merge-strings`), and
the CIEs' of `.eh_frame` (`--no-dedup-unwind`). Section GC and identical code folding are off. `-pie` makes a dynamic PIE,
`-no-pie` (or `--no-pie`, `--no-pic-executable`) a position-dependent dynamic
executable (#1503): an `ET_EXEC` at a fixed address with the interpreter, as
GNU ld writes a dynamically linked executable that isn't a PIE, the last of
`-pie` and `-no-pie` counting, as GNU ld and lld take them. `-static` with
`-pie` makes a static PIE (as GNU ld and lld read the two together; GCC's
`-static-pie` line is `-static -pie --no-dynamic-linker -z text`), `-static`
with `-no-pie` or alone a static executable, and `-shared` a shared library,
whatever `-no-pie` says (as lld takes it), which has no entry point unless
`-e` names one, with `-soname NAME` (or GNU ld's `-h NAME`, `--soname=NAME`)
for its `DT_SONAME`. `-shared` with `-static` or `-pie`, and
`--no-dynamic-linker` without `-static -pie`, are refused. Named regular symbols and the inputs'
DWARF are emitted by default (below, "Debug information"); `-s` and
`--strip-all` omit `.symtab`, `.strtab` and the DWARF while preserving the
dynamic symbol table and runtime dependencies, and `-S` and `--strip-debug`
omit the DWARF alone. `--lanes N` runs the resolution,
the conversion and the writer on N lanes, at most one per CPU the process
may run on: lanes past those share CPUs, and each of their syncs waits for a
lane the scheduler has set aside. `--threads N` is lld's: at most N of the lanes
the link would take without either (#5848). Without `--lanes`, a link runs on the lanes its
objects pay for (#594, `foreign_driver_lanes`): one, and one more per 3 MB of
its objects, a compressed section counted at its decompressed size
(`foreign_object_weight`, #5847), and of the archives whose members it all
reads; and the most where its archives' indexes come to 5 MiB
(`BUSTER_FOREIGN_DRIVER_LANE_BYTES`, `foreign_index_weight`, #6429); at most 8 (`BUSTER_FOREIGN_DRIVER_LANES`:
on the 9700X the whole link of synth's shape is fastest on 7 or 8 lanes, one
per core, and slower on their SMT siblings, [linker
scaling](linker-scaling.md)'s "Complete foreign links") and one per core of
the CPUs the process may run on (#905, `BUSTER_LANE_SESSION_PER_CORE`). Lane
0 decides them before any other lane works: it opens the command line's inputs
in link order, as one lane's open phase would (`foreign_open_first`), until
they come to the bytes that pay for the most lanes, and the lanes open
the rest, and the scripts' inputs. A link of a few objects so runs on one lane
and opens each input once, as with `--lanes 1`.

The command's threads are its session's (#905, "The session owns the threads"
in the linker's design): started once as many as the link will take
(`--lanes N`'s, at most one per CPU, or without `--lanes` the lanes its first
inputs' objects paid for, at most 8 and one per core), none for one; without
`--lanes`, lane 0 probes the first inputs (`foreign_open_first` up to
`BUSTER_FOREIGN_DRIVER_LANE_BYTES`) before creating any session threads so
small links spawn zero worker threads, and otherwise continues opening while
workers start (#4273). When more than one lane is asked for, lane 0 creates
lane 1, which without `--lanes` counts the cores from sysfs' sibling lists, a
read per core off lane 0's path (`lane_core_count`), creates the others
(`BUSTER_LANE_SESSION_LAZY`), and lane 0 learns how they started before the
link sets its lanes up. The three stages are rounds of the link's flow on them
in turn (a `LaneFlow`, `lane.c`): lane 0 links alone and runs its part of each
round itself, and the other lanes follow the rounds by their kinds
(`ForeignFlowRound`: the resolution's, the conversion's and the write's),
sleeping between them and keeping their scratch arenas from one to the next
(#501); when
the link is done they stay parked, and the process's exit ends them. A session
whose threads can't start runs the link on one lane, `--lanes` or not, and no
stage tries to start them again. On the 9700X, against the cold group per stage
before it, the team that preceded the session took 6.8% to 17.7% off links on
eight lanes of `benchmark-link`'s programs of 1, 2,000 and 102,400 workers,
dynamic and static, and nothing off one lane ([the
record](https://github.com/buster14a/buster-performance/tree/21cbae65445094687ccbef371942deed2cd6a651/docs/measurements/link-foreign-team-501-2026-10-26)).
`--time` reports, on standard
error after the link, each stage's wall time (the arguments, the session's
start, with its lanes against those asked for (`session 1 of 8` after a failed
start), the interpreter's discovery, the first inputs' opening, with their
objects' bytes when they chose the lanes, the resolution with each of its phases on the
slowest lane, the conversion, the optional passes, the write with each of the
writer's phases on lane 0, and the release), as wild's `--time` and mold's
`--perf` report theirs. The CIEs' pooling has no stage of its own since #5897:
its cost is in the write's `count`, `layout` and `chunks`, and is the
difference to the same link without the option. `--startup-applies-irelative` says that a static link's own startup
applies its `IRELATIVE` relocations (below, "What a static executable and a
static PIE hold"). `--help` describes the supported
command forms. The entry is a forced undefined reference during resolution,
so an archive can supply it; final entry lookup is repeated after symbol
remapping.

The options GCC's driver gives GNU ld that describe what every output of this
command is already are taken and change nothing: `--build-id`,
`--eh-frame-hdr`, `--hash-style=gnu`, `-m elf_x86_64` (and `-melf_x86_64`),
and `-z relro`, `-z noexecstack` and `-z text` (the writer never
writes a relocation in read-only memory). `-z now` is emitted as `DT_BIND_NOW`
with `DF_BIND_NOW` and, in a PIE, `DF_1_NOW` (#4908). `-dynamic-linker` is
`--dynamic-linker`. Any other `-m` or `-z` keyword is refused, naming it. So
a driver's command line for supported inputs can be passed directly: `-pie`
for a PIE, `-static`, `-static -pie` and `-shared` for the others, and
a line of `clang -no-pie`'s or `gcc -no-pie`'s, which names neither `-static`
nor `-pie`, links as a position-dependent dynamic executable once it names a
dynamic linker or shared library (#5050). GCC's
`collect2` line's LTO plugin options are taken too: `-plugin PATH` (or
`--plugin PATH`, joined as `-plugin=PATH` too) when PATH names GCC's
`liblto_plugin.so` (or a versioned `liblto_plugin.so.N`) or LLVM's
`LLVMgold.so`, and `-plugin-opt=...` (or `-plugin-opt VALUE`), which change
nothing when no input needs the plugin. An accepted plugin is identified by
its basename and never opened, so a missing file, or different content under
that name, is ignored. Any other plugin may transform ordinary inputs, which
this command doesn't run, so it is refused by name. An
input that does need the plugin is refused too, naming the input and archive
member: a slim LTO object (one defining `__gnu_lto_slim`) or raw LLVM bitcode;
a fat LTO object's ordinary sections link with its `.gnu.lto_*` or `.llvm.lto`
sections dropped. An archive member
that the link doesn't load isn't an object of the link, so a lazy or thin
archive may hold LTO members nothing needs; a `--whole-archive` member is
loaded and checked. `--no-undefined` and `--no-allow-shlib-undefined` turn
on the libraries' version and reference check below for this command too
(the last of them and `--allow-shlib-undefined` wins); without them
`link-foreign` keeps its raw behavior and leaves a needed library's
unsatisfiable references to the loader. `--dynamic-list FILE` (or
`--dynamic-list=FILE`, repeatable) exports the names it lists where the link
defines them visibly, as GNU ld does: the file is groups of
`{ name; ... };`, names the link doesn't define are ignored, and anything
else — a version node's name alone, a name outside a group — is a syntax
error naming the file, as GNU ld's is. A name's `@version` suffix is
dropped: no export carries a version from a list here. `-E` and
`--export-dynamic` export every global a regular object defines, as GNU
ld does (#4973): a dynamic executable's extension points, which a shared
library already has. `-rpath-link DIRS`
(and `--rpath-link=DIRS`, repeatable) are searched first for DT_NEEDED
names in the offline search below, as GNU ld searches them (#4958);
without the check above they change nothing, and nothing is recorded in
the output for them. `-z max-page-size=N` sets a scripted layout's segment
alignment and `--orphan-handling=` is recorded for its orphans;
`--fatal-warnings`, `--no-warn-rwx-segments` and `--discard-none` are taken as
what the output already is (#4962); `--build-id=<kind>` selects `sha1`, `md5`,
`uuid` or `0xHEX`, or with `none` no note (#5848); an unrecognized style warns
and keeps the writer's own hash (#5044).

Runtime search paths use `-rpath PATH`, `--rpath PATH`, either equals form,
or `-R PATH` / `-RPATH`. `-R` follows lld's alias for `--rpath`; an existing
non-directory argument is GNU ld's `--just-symbols` form and is refused rather
than silently reinterpreted. Repeated paths are joined with `:` without expansion.
Dynamic executable and shared-library output record `DT_RUNPATH` by default;
`--disable-new-dtags` selects `DT_RPATH`, and `--enable-new-dtags` restores
RUNPATH. The last dtags option wins. Static executables emit no runtime path tag;
static PIEs accept the option and may retain the tag in `.dynamic` with no
interpreter or dynamic loader to interpret it, as GNU ld and lld do.
See [the linker-option contract](linker-options.md) for the shared writer's
ownership and validation rules.

## Input order and output boundary

Driver options are removed without reordering paths, `-L`, `-l`, `-u`,
`--undefined`, archive groups, whole-archive, as-needed or library-search
controls. The static kinds (a static executable and a static PIE) start
library search with archives only; a dynamic executable and a shared library
start with the resolver's ordinary DSO preference. Explicit ordered `-Bstatic`/`-Bdynamic`
override that initial choice. An explicit `-static` also stays in the input
stream, preserving its existing search effect. `--push-state` saves the
as-needed, library-search and whole-archive settings; `--pop-state` restores
them, and pairs can nest. A pop with no saved state is refused. Static output
that selects a needed DSO reports the incompatible input.

An executable refers to its entry, `_start` without `-e`, so that an archive
can define it. A shared library and `-r`'s output refer only to one that `-e`
names.

Every kind accepts explicit C runtime startup objects, the program objects,
libraries and closing CRT objects in the caller's chosen order: `crt1.o`,
`crti.o`, `crtbeginT.o` and the archive group `-lgcc -lgcc_eh -lc` with
`crtend.o` and `crtn.o` for a static executable, `rcrt1.o`, `crtbeginS.o` and
`crtendS.o` with the same group for a static PIE, and `crti.o`, `crtbeginS.o`,
`crtendS.o` and `crtn.o` around a shared library's libraries, as GCC's driver
gives them. A static program without libc links too. `--dynamic-linker PATH`
supplies a dynamic PIE's interpreter directly; otherwise the command finds the
system interpreter as [the interpreter note](foreign-interpreter.md)
describes. Neither form inserts startup objects or libraries into the foreign
command. The caller retains responsibility for an appropriate startup/library
sequence.

Strip flags take no value; joined forms such as `--strip-all=false` are
refused. A strip-looking argument consumed by `-u`, `--undefined` or another
value-taking option remains that option's value.

## What a dynamic PIE holds

The conversion (`linker/convert.c`) makes of the resolved inputs what GNU ld and
lld make of them, where the corpus test below compares it:

- **Libraries:** each needed library once, by its soname (or its path
  without one), in the resolver's order: g++'s driver names `-lgcc_s` twice,
  and the output has one `DT_NEEDED` for it. Version requirements are grouped
  by library, with the executable's own numbering.
- **Exports:** a definition that a needed library refers to, or a name that
  a library defines and the executable interposes, is exported once at its
  version, in canonical name order; so is a visible definition a
  `--dynamic-list` names, at no version. A position-dependent executable's
  imported function reached by address takes a canonical PLT stub, exported
  as an undefined symbol with the stub's value and size 0 and a `JUMP_SLOT`
  slot (#5553, #5555).
- **Names with versions in the objects** (`.symver`, #6408): `f@V1`, a hidden
  version, is a name of its own, in the resolution, in the archives and in
  the output. Only a reference to `f@V1` binds to it or loads its member.
  `f@@V2`, the default version, is the definition of `f` and of `f@V2`. A
  strong reference to a version that no object or library on the line has is
  refused, in a shared library too, as the loader couldn't be asked for it
  without the library's name. So is a weak one in a dynamic output, and in a
  static program it is 0, as with GNU ld. A library's export at a version is
  imported once, whether objects refer to it as `f`, `f@V2` or both.
  Where objects define both `f@V1` and `f@@V1`, a shared library has one name, as
  with GNU ld and lld: the strong definition wins, and the default one of two weak
  ones. Two strong ones are refused, a plain `f` included. A program keeps the two
  apart, as with lld and mold.
- **Exports of `.symver` definitions:** each at its version, once. A version
  script's patterns decide about them by the definition's own node, as with
  GNU ld: `local: *` in another node doesn't hide them. The plain `f` that
  `.symver f,f@V1` leaves beside the hidden version isn't exported besides it,
  and a script can't give `V1` to another plain `f`. A weak default version
  gives way to a strong one at another version, and stands at the place of a
  strong plain `f`, which the library's own calls reach. A script may name a
  symbol in two versions, global in one and local in the other: the first one
  counts, as with lld and mold. GNU ld refuses such a script.
- **Thread-locals' general- and local-dynamic accesses** (`-fPIC`'s objects',
  #2101) relax as GNU ld and lld relax them in an executable: the conversion
  names the link's `__tls_get_addr` (`ExecutableDynamic.tls_get_addr`), as
  `dynamic.c` did for the direct path before #5001, and the writer rewrites each access to
  local-exec for the executable's own thread-local, or to initial-exec through
  its GOT slot for a library's, consuming its call.
- **A library's own references** require nothing of the output: the loader
  binds them among the libraries, and a name that only libraries refer to gets
  no symbol, as lld leaves it under its default `--allow-shlib-undefined` for
  an executable whose libraries' dependencies it doesn't see. A library's
  reference doesn't make an `--as-needed` library needed either; only a
  regular object's or the command line's does.
- **Versions (#1590).** With
  `ForeignCommand.library_versions`, which `--no-undefined` and
  `--no-allow-shlib-undefined` set (as the C source driver's mixed links also
  did before #5156), the resolution checks the libraries' versions (linker/resolve.c's
  "Shared libraries' versions"): a needed library's strong reference that requires a version
  binds only to an export at that version, its name's default or not, of the
  first library on the line that has one, which an `--as-needed` library is
  then kept for unless the referring library's `DT_NEEDED` names it, as GNU ld
  keeps it; such a reference that no library exports is refused
  (`FOREIGN_ERROR_LIBRARY_UNDEFINED`, `PATH: undefined reference to
  'foo@V1'`), unless, for an executable, a library that GNU ld's `DT_NEEDED`
  search loads exports it: a `DT_NEEDED` name no file on the line has is looked
  for in `-rpath`'s directories, `LD_RUN_PATH`'s without them,
  `LD_LIBRARY_PATH`'s, the naming library's `DT_RUNPATH` or `DT_RPATH` (with
  `$ORIGIN`), `/etc/ld.so.conf`'s and GNU ld's own directories, never `-L`'s,
  all but the environment's below `--sysroot` where they are absolute (#6365),
  and the libraries found are checked alike (#4325); a library the search
  loads names files too, and an on-line library only it names is loaded
  beside the program, so its exports answer the searched libraries'
  references (#4952); version needs that don't
  read are malformed; and the version
  needs of the libraries the program loads, the needed ones and those their
  `DT_NEEDED` entries name, must be defined by the library each entry's file
  names, unless it defines no versions or the need is weak
  (`FOREIGN_ERROR_LIBRARY_VERSION`, `PATH: version 'V1' not found (required
  by PATH)`, as glibc's loader words it). A refusal comes before the
  conversion, so the output that was there stays.
- **Copy relocations,** as both linkers make them, in a dynamic PIE and in a
  position-dependent executable (`-no-pie`) alike: a library's data that a
  retained fixup reaches other than through the GOT or by an address the
  loader relocates (GCC's `-fPIE` code reads `stdout` and `environ` by
  `PC32`, and `-fno-pie` code by `PC32` or `ABS32`) gets a copy in `.bss`, an `R_X86_64_COPY` relocation and an export,
  so that the library's own references bind to the copy. The library's other
  names at the same address (`environ`'s `_environ` and `__environ`), all of
  them, are defined at the copy and exported too, as lld's `getSymbolsAt`
  defines them; of those the link has no symbol of, a copy takes up to four,
  and refuses more.
  The copy is aligned by the largest power of two that divides the
  definition's address, at most its section's alignment, as lld aligns it,
  and is as large as the largest of its names. A function reached that way,
  which would need a canonical PLT entry, and a definition of no size are
  refused, naming the symbol. The imports are tested as a bitset, 16 fixups
  at a time on the vector path; only the hits, a few in a program, and the
  aliases (the library's export addresses compared eight at a time) are
  handled one at a time.
- **`__start_` and `__stop_`:** when something refers to `__start_NAME` or
  `__stop_NAME` and input sections are named `NAME`, a C identifier, those
  sections become one atom of their class, in input order, each at its
  alignment, with their symbols and fixups moved into it, and the two names
  are defined at its ends, global and protected, of no size, as GNU ld and
  lld define them, or local where a version script says so, as with GNU ld and
  mold. Each section is that atom to the passes after the
  conversion: GC roots a retained one's atom and keeps the FDEs of the code in
  it, and literal pooling leaves the atom's bytes as they are. Only an undefined name with one of the prefixes asks for
  this, so a link without one reads no section's name.
  A name whose sections are all `SHF_LINK_ORDER` ones is the writer's instead
  (#4305): they stay atoms, which it orders by their linked sections'
  addresses and bounds as one run; one whose sections mix them with others is
  refused.
- **`SHF_LINK_ORDER`:** such sections of an output section are ordered by
  their `sh_link` sections' addresses, and `--gc-sections` keeps one exactly
  when its linked section is kept, as lld does (docs/object-writer-and-linker.md,
  after the patchable entries).
- **`STB_GNU_UNIQUE`** definitions keep their binding in `.symtab` and
  `.dynsym`.
- **The linker's names** (`_DYNAMIC`, `_GLOBAL_OFFSET_TABLE_`, the arrays',
  the ELF header's and the image's bounds) are defined with lld's
  visibilities: `end`, `_end`, `etext`, `_etext`, `edata`, `_edata` and
  `__bss_start` default, the others hidden. `_DYNAMIC` is defined whether or
  not anything refers to it.
- **IFUNCs:** a defined IFUNC that a fixup reaches gets a stub, as lld's
  `.iplt` entry, beside the imports' stubs: its calls go through it, and it
  stands for the IFUNC's address when anything else takes it (lld's canonical
  PLT entry). Its slot, after the GOT kinds', gets an `R_X86_64_IRELATIVE`
  relocation whose addend is the resolver, last in `.rela.dyn` (after the
  copies, as lld's `.rela.dyn` has its `.iplt` relocations last), and an
  IFUNC loaded through the GOT without a stub gets one for its own slot. The
  writer numbers the IFUNCs' stubs before the imports', so that a PIE without
  IFUNCs keeps its layout.

## What a static executable and a static PIE hold

The conversion gives the writer the static runtime inputs (`ExecutableRuntime`,
the same fields `dynamic.c` gave the direct path's static kinds before #5001): the
start file's ABI note (`crt1.o`'s or `rcrt1.o`'s), and the link's
`__tls_get_addr`, which `libc.a` doesn't define and which stays undefined:
the writer relaxes each general- and local-dynamic access to local-exec,
consuming its call, as GNU ld and lld relax them in a static link. Every
other strong reference that nothing defines is still an error. The writer's
static runtime handling does the rest: IFUNCs' stubs in `.iplt` with
`IRELATIVE` relocations, which `libc.a`'s startup applies, in `.rela.iplt`
between `__rela_iplt_start` and `__rela_iplt_end` (lld and mold put them in
`.rela.dyn`), the prioritized init and fini array entries, and the names
`libc.a`'s startup looks for (the ELF header's and the image's bounds). A
static PIE also gets `DT_INIT` and `DT_FINI` from `crti.o`'s `_init` and
`_fini` and its `RELATIVE` relocations in `.rela.dyn` without RELR, as lld
writes `-static-pie` without `-z pack-relative-relocs`; `rcrt1.o`'s startup
applies them before anything else runs. A static program without libc takes
the same handling, which changes nothing for it, but for IFUNCs. The kernel
applies no relocations, so something in the program must apply their
`IRELATIVE` ones before it calls them, and the conversion takes them only from
a startup it recognizes (`foreign_link_startup_applies`): glibc's, by the files
its code comes from. The entry must be defined by the system's start file,
`crt1.o` for a static executable and `rcrt1.o` for a static PIE, the first
library directory's, where GCC's driver finds it (`runtime_library_identity`),
compared by identity with the file the resolution opened (device and inode,
from the open's `fstat`: a symbolic link to it counts, a copy elsewhere
doesn't), whose `_start` calls `__libc_start_main`. That must be defined by a
member of the system's `libc.a`, found the same way (one only in GCC's
installation isn't recognized, which can only refuse), whose `libc-start.o`
applies a static executable's relocations between `__rela_iplt_start` and
`__rela_iplt_end`,
which no input may define (the linker puts them around `.rela.iplt`). In a
static PIE it calls `_dl_relocate_static_pie`, which must come from `libc.a`
too (`dl-reloc-static-pie.o`) and applies the image's relocations through
`_DYNAMIC`, the linker's; glibc 2.44's also calls
`_dl_relocate_static_pie_ifunc` for the `IRELATIVE` ones, which must then come
from `libc.a` as well rather than be an empty one like `crt1.o`'s. Each step's
reference to the next name is checked too. Names alone prove nothing (#405's
reviews): a `_start` of its own that mentions `__libc_start_main` only in data
makes `libc.a`'s join, which refers on to everything above, but never runs it.
Another C library's startup isn't these files (musl's `__libc_start_main`
applies no `IRELATIVE` relocation), nor is a glibc installed elsewhere (a
sysroot's): a program whose startup applies them otherwise says so with
`--startup-applies-irelative`. The system's files are looked up (a few `stat`
calls) only for a static link with an IFUNC that a fixup reaches. Otherwise the
first IFUNC a fixup reaches is refused, naming it and why, where lld writes a
program whose call through the slot that nothing filled faults.

## What a shared library holds

A shared library's libraries and versions are a dynamic PIE's, without the
interpreter, the ABI note or copy relocations. Every global, weak and unique
definition of default or protected visibility is exported, as lld's `-shared`
exports them without a version script, and the writer makes the default ones
preemptible: their calls go through stubs reading GOT slots that the loader
fills, and their initial-exec, general- and local-dynamic TLS accesses get
their slots' relocations. A gnu2 descriptor access to a static thread-local
uses the linker-defined local hidden TLS symbol `_TLS_MODULE_BASE_`, whose
shared library relocation is a symbol-less `R_X86_64_TLSDESC` with addend 0
and whose executable access relaxes to local-exec (#5579). A strong
reference of default visibility to a name
nothing defines is left for the loader to bind (lld's `-z undefs`, its
default for `-shared`); one of another visibility is refused. `_init` and
`_fini` give `DT_INIT` and `DT_FINI`. A preemptible IFUNC binds as a dynamic
symbol, whose `GLOB_DAT` the loader binds by calling the resolver; one that
isn't preemptible (local, hidden or protected) needs an `IRELATIVE`
relocation, which the writer's shared mode doesn't write, and the first one a
fixup reaches is refused, naming it.

**Not supported in a shared library, though LLD and GNU ld link it** (#5885).
Each is refused by the symbol's name and has no output, so none of them counts as
a link that agrees with theirs:

- **A `TLSGD` or TLS descriptor access to a hidden weak thread-local that nothing
  defines.** The other linkers write a pair of the library's own module, whose
  address is that of another thread-local or outside the library's: the reference
  reads as defined. An executable takes both accesses, at the thread pointer, as they do.
- **A `CALL` or `PLTOFF64` to a preemptible absolute symbol.** It would need a
  stub, and the writer exports a symbol that has one at the stub's address, not at
  the symbol's value.

## Transformation and ownership contract

Conversion first resolves the selected objects and prunes discarded COMDAT
unwind records. Optional section GC uses the entry plus the adapter's normal
explicit, constructor/destructor, retained and dynamic-export roots. Its
deferred conversion mode lets GC discard unreachable strong references
before reporting remaining undefined symbols.

`--icf=all` folds matching live code sections and read-only constants whose
addresses are insignificant. A dynamic export protects its read-only data
section even if no input records the address in `.llvm_addrsig`. Distinct
functions can still receive the same address.
`--icf=none` disables it again. The last option wins. With
`--print-icf-sections`, the linker prints each winner and the sections it
replaces to standard output in link order. Folding requires a final link
with the fixed layout and no INSERT script.

Folding runs after marking and before compaction. With section GC off, all
sections start live. The lanes hash the candidates and group them by exact
contents, relocation shapes, fixed destinations and unwind records. Then they
split each group by the previous round's groups at the relocation targets.
The first input atom names each group. All lanes finish reading the old groups
before publishing any new ones. The first round without a split ends the
search, even when two functions call each other. A hash collision only adds
comparisons. The symbols of a folded section move to its winner while its
unwind entries and debug ranges are treated as discarded.

Literal pooling follows GC and folding. Unsupported pooling inputs leave the
prior link intact; malformed input, memory and capacity failures stop the
command. Literal pooling does not authorize replay of original relocations or
unwind offsets. No such pass runs after it. The final writer uses the selected
lane count, and without `--no-dedup-unwind` pools the CIEs as it lays `.eh_frame`
out ("Pooling CIEs" in `docs/object-writer-and-linker.md`): in executables and
shared libraries, after literal pooling and with or without `.eh_frame_hdr`,
but not with a linker script, in a 32-bit output or with `--emit-relocs`, which
keep every CIE. (`--emit-relocs` has a fault of its own, pooling or not: on more
than one lane its relocations' addresses are wrong,
[#5932](https://github.com/buster14a/buster/issues/5932).)

The original `Foreign`, its input mappings, the names arena, every compact
link and the CIE history remain alive through writing. A caller that goes on
running (the tests, and before #5156 the C source driver's mixed links) releases them after the
writer returns, including error paths; `link-foreign`'s own process leaves
them to its exit ("Memory and the process's exit").

## Debug information

The importer leaves the inputs' non-allocated sections out of the link, so the
conversion describes the output's DWARF beside it (`linker/debug.c`, #395): each
selected object's debug sections (`.debug_info`, `.debug_abbrev`,
`.debug_line`, `.debug_str`, `.debug_line_str`, `.debug_loclists`,
`.debug_rnglists`, `.debug_aranges`, `.debug_addr`, `.debug_str_offsets`,
`.debug_ranges`, `.debug_loc` and the rest of DWARF 4's and 5's), concatenated
by name in input order, each contribution at its alignment after the one
before, as GNU ld and lld concatenate them. `.debug_str`'s and
`.debug_line_str`'s strings are merged, as those linkers merge them ("Merged
debug strings"): the sections have lld's sizes and strings, in another
order. A section of a COMDAT group
the resolution discarded goes with its group, and an excluded one
(`SHF_EXCLUDE`) is left out, as GNU ld and lld leave it out of a final link.
An empty one keeps its place, which a reference into it takes. Each output
section has its contributions' largest alignment (a compressed one's
`ch_addralign`), in the file and in its `sh_addralign`, as GNU ld and lld
align it.

No byte of a debug section is copied before the write (#4273). Each
contribution is a part of its output section (`ExecutableDebugPart`) that the
writer reads where the input has it, in its file's mapping, with its
relocation section's entries and a table of what each of its object's symbols
means to them. As a lane stages a chunk of the output that holds a part's
bytes, it copies them into its buffer, applies the relocations whose fields
are in the chunk, hashes the buffer and writes it (`executable_debug_apply`).
A relocation's value:

- a reference into a debug section (`DW_FORM_sec_offset`'s and `DW_FORM_strp`'s
  `R_X86_64_32`, or `R_X86_64_64` in 64-bit DWARF) is that section's place in
  its output section plus the symbol's value and the addend;
- a reference into a section whose strings are merged (`DW_FORM_strp`'s and
  `DW_FORM_line_strp`'s, and `.debug_str_offsets`' entries) is where the
  output has the string it names ("Merged debug strings");
- a reference to code or data the link keeps (a `DW_AT_low_pc`'s or a line
  program's `R_X86_64_64`, an `R_X86_64_32` address, a thread-local's
  `R_X86_64_DTPOFF32` or `_64`) is the link's symbol's: the definition's
  address, or the thread-local's offset in the TLS segment, which the lanes
  work out for every symbol once the layout is known
  (`executable_debug_addresses`);
- a reference to a section that COMDAT selection or `--gc-sections` dropped, or
  to an excluded debug section, or to a symbol the link has none of, gets lld's
  tombstone: all ones in `.debug_names`, whose name index would read 0 as its
  first unit's offset (an `R_X86_64_32`'s 32 bits of it, as lld truncates it),
  1 in `.debug_ranges` and `.debug_loc`, whose lists 0 would end, and 0
  elsewhere.

Relocation types that DWARF doesn't use are refused, naming the object, the
section and the relocation, and so are a thread-local offset into a debug
section and a 4-byte field's value past its range: `R_X86_64_32`'s unsigned,
`R_X86_64_DTPOFF32`'s signed, as GNU ld and lld check them. So are two fields
of a section that overlap, which GNU ld and lld write in the relocations'
order and compilers never emit: their bytes would otherwise depend on which of
the output's chunks they fell in. Fields out of order that don't overlap are
taken: the writer gets a sorted copy of their relocations. A relocation
without a symbol is its addend, as GNU ld writes an address's (lld writes its
tombstone for any relocation without a symbol in a debug section). A compressed section (`SHF_COMPRESSED` of type `ELFCOMPRESS_ZLIB`, which
GNU as writes for `-g` by default and GCC's and clang's `-gz` ask for, or
`ELFCOMPRESS_ZSTD`, which `-gz=zstd` asks for)
is a part whose bytes `inflate.c` or `linker/zstd.c` decompresses (written from RFCs 1950 and
1951, and RFC 8878), at the size and alignment its compression header gives; another
compression is refused, and so is a stream that doesn't
decompress to its size, whose Adler-32 differs, or whose frame checksum differs, even where the header
declares no bytes. With `--emit-relocs`, each kept section's imported
relocations are written back as `.rela.*` sections over the output's symbols
(section symbols added to `.symtab` for it; a local target folds to its
output section's symbol with the addend adjusted, a PC-relative relocation
so folded into the field's own section is dropped, as GNU ld and lld drop
it); fields are relocated as usual, synthesized relocations (the C
compiler's own fixups) are not written back, and a linker script refuses
the option for now. With `-r` (partial linking) the inputs merge into one
relocatable object instead: sections merged by name in first-appearance
order (commons allocated into `.bss`, compressed debug sections
decompressed), defined globals and undefined symbols kept by name, a version
in it (`name@VERSION`, `name@@VERSION`) included, `__start_` and `__stop_`
names left undefined, since the final link may have more of the section,
locals kept in their inputs' symbol order under every FILE symbol an input
carries (an `-r` output's input has one per file it merged, as GNU ld keeps
them, #5200), locals folded to merged section symbols in the relocations
(a named local in an `SHF_MERGE` section stays the target, as GNU ld keeps
`.LC0 - 4`, whose section-symbol form it refuses), every relocation kept
(a PC-relative one folded into its own output section too: `-r` leaves the
field unresolved, so only `--emit-relocs` may drop it), COMDAT groups
preserved (`.group` sections rewritten, member sections and their relocations'
flagged, and none merged with another section, whose name two groups may share),
hidden symbols still global, as GNU ld and lld keep them, a linker
script placing sections, and no entry point required; `--build-id` (any
style) writes a `.note.gnu.build-id` after `.note.gnu.property`, or first,
appended after an input's own build-id notes, its digest over the written
file with the descriptor read as zeros. `-r` is not taken with
`--gc-sections`, `--dedup-unwind`, `--merge-strings`, stripping or an
incremental link. Global symbol order is the link's id order, not GNU
ld's hash order.

An unwinder has to find the same functions after `-r` and a final link as after
a final link of the inputs ([#6598](https://github.com/buster14a/buster/issues/6598)).
Four zero bytes in `.eh_frame` are its terminator, where every reader stops, and
an input's records often end 4 bytes short of the next one's 8-byte alignment.
So `-r` makes that padding part of the record before it, by its length, where it
reads as `DW_CFA_nop`s; GNU ld does the same. An input that doesn't end with a
record, as `crtend.o`, whose `.eh_frame` is a terminator, ends its output
section: the next input's frames start another `.eh_frame`, so that a terminator
ends only the records it ended in its own object. An empty `.eh_frame` starts
another one too, with the frames after it, whose place its symbol names
(`crtbeginT.o`'s `__EH_FRAME_BEGIN__`): no padding can then come between them,
whatever those frames' alignment is. Otherwise all frames keep the inputs' order
in one section, of the first one's type, whether theirs is GNU as's `PROGBITS` or
clang's and ours, `X86_64_UNWIND`. `ld.lld -r` 23 leaves padding as a terminator,
and the records after it in that input stay lost, as they are without `-r`.

The conversion's part is a plan and two passes. The plan, on the calling thread
or lane 0, places each section in its output section, lists the parts by kind
and resolves each object's symbols once into the table of what they mean (a
place in a debug section, the link's symbol, nothing, or left to the check
below). The streams pass decompresses the compressed contributions, and the
relocations pass checks each relocation section's entries, so that the writer,
which has opened the output by then, meets none it can't apply but one whose
value the layout decides (an address past an `R_X86_64_32`'s 4 bytes, a
thread-local offset of a symbol that isn't thread-local). On lanes, each
pass's items go costliest first (a large object's sections are separate
streams to decompress) with a sync between the passes; the calling thread takes
them in order. The check takes a section's relocations eight at a time, the
last ones under a mask: a batch takes one gather of its symbols' meanings and
compares each value it knows with its field's range. Fields out of order are
a batch's as any others, noted for the writer (#4353 has our own objects'). A
batch with a rare relocation (a type DWARF doesn't use, `R_X86_64_NONE`, a
field outside the section, a symbol through `SHN_XINDEX` without its table, a
value that doesn't fit) is checked one relocation at a time from the symbols
themselves (as the retired `--scalar` path checked all of them): by masks over the batch's lanes
it cost 40 ticks on the 9700X against 14 for a batch of one relocation and 27
for one of two, and no real link has one (#3453). A
DEFLATE stream is one chain of dependent codes, so its decoding stays serial,
spread over the lanes stream by stream; its Adler-32 is computed 64 bytes at a
time. `-S` and `-s` skip the whole build, and `--time` reports the
conversion's part as its `debug` phase.

The writer finds a chunk's first relocation of a part by a binary search of the
entries' offsets, which the check found in order, and takes them eight at a
time from there: the records de-interleaved by permutes, the meanings and the
symbols' addresses by gathers, the fields by scatters. A field that a chunk
boundary cuts is written in both chunks, each the bytes it holds; that lane of
its batch, a thread-local offset and a value that doesn't fit go one at a
time. An output written in order (a FIFO), whose chunks are patched before
any is written, gets a copy of the parts in the writer's arena first.

Before #4273 the conversion built every output debug section whole in the
link's arena, and the writer copied it from there: on that issue's 128 C++
objects at `-g`, 770 MB of debug sections, the build was 198 ms of a 345 ms
link on one lane and 181 ms on eight, and the link's memory peaked at 1.9 GB
where it now peaks at 1.1 GB. On the 9700X, `--time` had main's `debug` at
101.5 ms in one hold and at 412 ms in another, in which the kernel compacted
memory for its arenas, and its write's `chunks` at 73 to 77 ms, on one lane;
this change has 25.4 and 126.6 ms there, the check, and the chunks with the
debug bytes' one copy in them. On eight lanes main had 75.3 and 71.1 ms, and this change has 6.5
and 71.7.

Whole processes on the 9700X, main `d9e33d54` against this change alone,
timed in turn from one list an input with bald's, wild's, mold's and lld's
links of it, every link over the same output path on tmpfs, medians of 15 to
31 links in ms ([the
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/link-foreign-kernel-4273-2026-12-06)).
The kernel stalled in compaction 2,258 times during the C++ program's
one-lane list, which main's 1.9 GB of advised arenas wait for; an earlier
list, with 182 stalls, had 266.2 and 221.3 ms there. The RAD Debugger unit's default-lanes row
is within the lists' spread (3.239 and 3.171 ms in the earlier one). The last
two rows have no debug sections:

| Input | 1 lane, CPU 2: main | this | | Default lanes: main | this | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite `-O2 -g` | 2.237 | 1.732 | −22.6% | 2.589 | 2.372 | −8.4% |
| RAD Debugger unit, `-O0 -g` | 3.279 | 2.872 | −12.4% | 3.201 | 3.327 | +3.9% |
| 512 C objects `-O2 -g` | 97.77 | 90.46 | −7.5% | 58.72 | 48.18 | −18.0% |
| buster's 45 objects, static `-g` | 71.70 | 67.35 | −6.1% | 57.02 | 45.49 | −20.2% |
| 128 C++ objects `-O2 -g` | 351.6 | 223.5 | −36.4% | 212.7 | 125.4 | −41.0% |
| 512 C objects `-O2` | 58.86 | 58.66 | −0.3% | 29.98 | 30.23 | +0.9% |
| 128 C++ objects `-O2` | 58.37 | 57.81 | −1.0% | 34.18 | 33.74 | −1.3% |

## Merged debug strings

A `-g` object has every string its DWARF names, and a C++ program's objects
have the same ones over and over: #4273's 128 C++ objects carry 333 MB of
`.debug_str`, 3.16 million strings of which 140,000 are distinct, 12 MB. GNU
ld, lld, mold, wild and bald write each once; `link-foreign` does too
(`linker/debug_strings.c`), unless `--no-merge-debug-strings` asks for the
objects' sections one after another.

- **What is merged.** A kept debug section of strings to merge, as compilers
  emit `.debug_str` and `.debug_line_str`: `SHF_MERGE | SHF_STRINGS` with
  one-byte characters, unaligned, not empty, compressed or not, and without a
  relocation section of its own. Another section of the name is concatenated
  as before, ahead of the kind's merged block, and so is a link's one such
  section of a name, whole: a compiler has each of a section's strings once,
  so there is nothing to merge it with, and a link of one unit with `-g`
  (RAD Debugger's is 436 KB of 24,600 strings) reads none of them. (lld
  merges a section's own repeats too, and refuses one that doesn't end with
  a NUL; a section alone here is bytes.) A string is the bytes from the
  section's start, or from after a NUL, to the next NUL, which is what lld
  merges. The block has each distinct string where its first occurrence in
  link order (object, then offset) puts it, so its bytes don't depend on the
  lanes.
- **References.** ELF has two ways to name a place in a section to merge,
  and both are taken as GNU ld and lld take them. The section's own symbol
  names a place by the addend, which is what compilers' references are: the
  value is where the output has that place, its string's place plus its
  distance from the string's start. A symbol of the place's own names its
  string: the value is where the output has the symbol, plus the addend
  (which the writer adds, and checks against a 4-byte field then). The
  section's end is its last string's end, where lld has a symbol there (by
  the section's symbol lld writes the addend alone, GNU ld the output
  section's end). A place by the section's symbol past the section's end is
  refused by the relocations' check, naming the object and the relocation,
  as lld refuses it; and so is a section whose last
  byte isn't a NUL. The writer gets a map
  for each such section (`ExecutableDebugStrings`): each string's start
  beside its place in the output, in the order of the starts, and the
  strings that start before each 128 bytes of the section. As it applies a
  chunk's relocations it takes eight references through the map: their
  buckets' bounds by one gather, then the buckets' strings in turn, a
  gather each, until each reference has its start (a C++ program's buckets
  hold a string or two); a place inside a string, which no compiler emits,
  goes one at a time.
- **How.** Each lane reads its sections once, 32 KB at a time, so that the
  bytes are in its caches for everything it does with them: the strings'
  starts from the NULs, 64 bytes a compare and a compress; each string's hash, two AES
  rounds a 64 bytes; and its slot in one table the lanes share, a 64-bit
  word that a compare and swap takes from empty and that keeps the smallest
  occurrence of its string. The strings go 32 at a time, their slots and
  then the strings those hold asked for ahead of the compares. The table
  starts at two and a half slots for each distinct string there may be (the
  largest section's strings, by the NULs of its first 32 KB, and a 32nd of
  the others') and stays under half full: a
  lane that can't reserve a tile's insertions asks for a larger one, the
  lanes stop at their next tile, lane 0 moves the words to a table of four
  times the slots, and each lane moves the slots it has recorded. The
  occurrences that hold their slots at the end are the first ones: each lane
  copies its own into the block, at places lane 0 gives the sections in
  order.
- **What it costs and saves, on the 9700X**
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/link-foreign-debug-strings-4273-2026-12-07)).
  The outputs' `.debug_str` are the size every other linker writes: 328 →
  12.0 MB for the 128 C++ objects (the output 777.6 → 461.5 MB, lld's
  461.4), 3.9 → 1.0 MB for the 512 C objects (123.6 → 120.7 MB) and 9.8 →
  1.6 MB for buster's 45 (209.3 → 201.0 MB). The merge reads every string
  once, 48 ms of one core for the C++ objects' 333 MB, a quarter of it the
  bytes' way from memory; what it saves is the write of the bytes that are
  gone, which is most where the output's pages are new. Median milliseconds
  without and with it, each link over its own last output and, after the
  slash, with no output there:

  | Input | one lane | default lanes |
  | --- | --- | --- |
  | 128 C++ objects `-O2 -g` | 207.2 → 240.9 / 245.6 → 261.0 | 90.1 → 85.0 / 146.8 → 125.1 |
  | 512 C objects `-O2 -g` | 85.8 → 93.2 / 93.3 → 101.9 | 39.7 → 41.1 / 43.8 → 46.9 |
  | buster's 45 objects, static `-g` | 62.9 → 69.4 / 75.0 → 80.1 | 38.2 → 40.0 / 48.8 → 51.1 |

  The C programs' strings are short and mostly their own (107,000 distinct
  of 420,000 in 3.5 MB), so their links pay for the strings' read and get
  3 MB less to write. In lists whose configurations share an output path
  (the C++ link on one lane, main at 231): two reads of the strings, one
  for the hashes and a count to size the table by and one to insert them,
  took 297 ms; one read with a map of the starts as a bit a byte and the
  strings before each 64 bytes, 63 MB to write for that link against 36 MB,
  265 to 274; this, 246 to 252.

## Regular symbols

Regular-symbol selection follows all three optional transformations and uses
the final `Link` IDs, names, definitions and sizes, and the table is the one
lld writes for the same inputs, but for `STT_FILE` and unnamed `STT_SECTION`
bookkeeping, which aren't recovered:

- every named symbol but ID zero and the assembler's temporary labels, the
  locals named `.L...` that GNU as keeps only for relocations into
  `SHF_MERGE` sections (GCC's `.LC0` strings), which GNU ld and lld leave
  out;
- a hidden or internal global written as a local, as lld writes it;
- an undefined symbol of size 0, whatever an import's definition says;
- the linker's names with the visibilities above, and dead GC symbols absent
  rather than recreated as undefined rows; pooled literal symbols at their
  final shared addresses.

Locals, globals, weak definitions, imports, unresolved weak references, TLS,
absolute symbols, IFUNC resolvers and linker-defined image boundaries retain
the semantics of the [regular-symbol writer](executable-symbols.md).

`foreign_driver_symbols` runs in the existing writer lane group. Each vector
lane counts the selected names in a disjoint contiguous range using bounded
16-element loads; a named local of two bytes or more has the first two bytes
of its name tested for `.L`, eight names at a time, by gathers of the aligned
eight bytes that hold them, which never read outside a block the name has a
byte in. Lane zero prefixes those counts and makes one checked arena
allocation of exactly four bytes per selected ID. After publication, lanes
compact their ranges into disjoint output slices; another barrier makes the
increasing IDs visible to `executable_write` (the lane-zero exact twin was
removed in #2924). Empty selection is valid and needs no ID
allocation. `-s` skips selection, its barriers and its allocation entirely.

The existing writer refuses a selected zero-sized TLS definition if its TLS
class has no output section, preserving an existing destination. Default
symbol output inherits that restriction; the same otherwise-supported input
can be written with `-s`.

## Validation

`test-foreign --cross-check` includes command parsing/defaults, ordered
archive and DSO search, entry extraction, failures, dynamic CRT execution,
1/2/3/8-lane output identity, and GC and CIE option toggles
with retained unwind records. It also covers the LTO plugin options' accepted
and refused forms, the `--dynamic-list` exports and syntax refusals,
`--no-undefined`'s library check beside its unchecked default,
`.gnu.lto_*` and `.llvm.lto` objects, raw
and wrapper bitcode, lazy, thin and whole archives, and a refusal on several
lanes. Named-symbol fixtures independently inspect
sizes, type, binding, visibility, final addresses, local ordering and imported
definitions, and the temporary labels' filter on every tail and split through
65 entries and at a `PROT_NONE` page. Both strip spellings must omit the
regular tables while leaving dynamic sections byte-identical. A combined
fixture checks all four CIE/literal pooling states, with and without GC,
across all four lane counts. `tests/linker/copy.c` links
assembly that reads a library of its own by `PC32`, as GCC's `-fPIE` code
reads a library's data (data with aliases, a weak alias, a 64-byte
alignment, read-only data and a version script, which the library reads back
through its GOT; and an object of eleven names, ten of them read through the
program's GOT, each of which the library reads back through its own), a C
program that reads libc's stdio streams and `environ`,
a program that needs the loader by a reference of its own, and the refusals
of a function and of an object of no size reached that way. Each, on 1/2/3/8
lanes, writes a PIE that the loader runs, byte for byte
alike; with `--cross-check`, lld links the same inputs, and its copied names
(each one's version and size) and the names its COPY relocations copy must
be ours. `tests/linker/bounds.c` links a table in a section of one name from
two objects and an archive member that loads (and one that doesn't, whose
entry mustn't count) at alignments 8 and 16, a section writable in one object
and read-only in another, which merges into one writable section, a weak
reference to the bounds of a name no section has, which stays zero, an IFUNC
called and one that nothing refers to, each linked as a PIE that the loader
runs, and a shared library's hidden IFUNC called by its exported function
(refused, naming it); with `--cross-check`, lld's links of the same inputs
must run alike and define the bounds alike. The driver's own tests link a
shared library with `-soname` and with `-h`, check its `DT_SONAME`, export,
missing entry point and interpreter, and run a PIE that calls it; check that
`-pie` with `-static` writes a static PIE; link `-pie -no-pie` as a
position-dependent executable (an `ET_EXEC` at the fixed base with the
interpreter, `.dynamic` and no `DF_1_PIE`, RELR or RELATIVE relocation) and
`-no-pie -pie` as a PIE, each on every lane count into the
same bytes, which run; refuse `-shared` with `-static`,
`--no-dynamic-linker` with `-pie` and `-soname` without a value; and link
programs without libc whose `_start` calls an IFUNC. They are refused, naming
the IFUNC and why, as a static executable and as a static PIE, with a pointer
to `__rela_iplt_start` or to `_DYNAMIC` that nothing reads, with a pointer to
`__libc_start_main` that nothing reads and a `__libc_start_main` of their own
that mentions what `libc.a`'s refers to (and a static PIE's relocator, which
mentions `_DYNAMIC`), and with a `_start` that applies the relocations itself
but without `--startup-applies-irelative`.
With it, a static executable whose `_start` applies those between
`__rela_iplt_start` and `__rela_iplt_end`, and a static PIE whose `_start`
applies `.rela.dyn`'s `RELATIVE` and `IRELATIVE` relocations through
`_DYNAMIC` from wherever the loader put it, link and run with their status;
the corpus links glibc's startup in both. With GCC's line around them in both
static modes (`foreign_driver_test_startup`: `crti.o`, crtbegin, libgcc and
`libc.a` in a group, crtend, `crtn.o`), `main` calling an IFUNC after the
system's start file links and runs, and so it does through a symbolic link to
the start file on 3 lanes, while a copy of the start file, a `_start` of its
own that mentions `__libc_start_main` only in data (on 3 lanes too) and the
system's start file with a `__libc_start_main` of the test's own are refused,
saying why. Its threads (#501): a counter of `pthread_create` preloaded into
`link-foreign` must find a thread per lane past the first, started once for
the whole command (none on one lane), for a static executable, a PIE, and
with GC, unwind deduplication and string merging; by default (#594), none for
a small object, and for a large one (`_start` and twice 3 MB of data) a thread
per lane its bytes pay for past the first, whose output must be its link's on
one lane, byte for byte; and a link whose threads can't start (a child limited
by `RLIMIT_NPROC`, which doesn't bind root) must, on 3 lanes, fail before its
resolution, saying so, and leave the output as it was, while one on one lane
links, and so do by default the large object (on one lane) and a small one.
An input that doesn't open must fail alike by default and on 1 and 3 lanes:
a file missing after an object, after the large one and after four of it
(whose bytes pay for the most lanes, so that the lanes open the missing file),
and a `-l` name no directory has. Its section GC case collects a link
after the merge: a
retained section whose bounds only dead code refers to must keep its bytes,
and a hook in a merged code section its FDE, while the dead code goes.

`tests/linker/relink_frames.c` walks the stack through three functions whose
objects went through `-r`, in seventeen ways for one input's frames to end where the
next one's don't start: padding of 3 to 12 bytes, empty sections with a symbol,
terminators in each place, both section types, a script that gives another
section the frames' name, a discarded COMDAT function, groups whose members share
a name, and an `-r` of an `-r`. On 1, 2, 3 and 8 lanes the merged objects and the programs
must be the same bytes; the merged object's records, each function's entry in
`.eh_frame_hdr` and its instructions are read back; and with `--cross-check` GNU
ld and lld link the merged objects too, and those programs must find the same
functions. C++ exceptions cross such an object as well.

`test-foreign-corpus` is the differential test against lld and mold: [the
foreign-corpus guide](commands/foreign-corpus.md#foreign-corpus-test) has its rules. Each program of the corpus, compiled by
gcc and by clang at `-O2` as their default PIEs, is linked from one command
line by `link-foreign`, lld and mold as each kind of output: a dynamic PIE, a
static executable, a static PIE and a shared library of its library part
(compiled again with `-fPIC`), which a PIE of the rest loads; the three
outputs must run alike, have the same `.symtab` symbols with the same sizes,
and agree on the dynamic section, `.dynsym`'s versions and the dynamic
relocations, `IRELATIVE` ones among them, each by its resolver and whether
it writes a GOT slot or a pointer in data. What a reference
linker writes as its own valid choice is classified and counted, never
dropped silently: mold's `IRELATIVE` relocation of a pointer to an IFUNC
outside the GOT in a PIE, where `link-foreign` and lld relocate the pointer
relative to the IFUNC's stub, must be one of `link-foreign`'s stub pointers,
one for one. The foreign DWARF case (`tests/linker/debug.c`) compiles original C and
C++ fixtures with `-g` by gcc, whose GNU as compresses the debug sections, and by
clang, which doesn't, at `-O0` and `-O2`, in DWARF 5 and 4, and with
`-gz=zlib` and `-gz=none`, and links each as a PIE on 1 lane and on 8:
the same bytes, which run and print what the program computes. The
C++ fixture's inline functions are COMDAT groups in both units, whose losing
copies' DWARF keeps tombstones; `--gc-sections` keeps the DWARF of what it
collects the same way; `-S` leaves the debug sections out. Assembly fixtures
check excluded debug sections (left out, with lld's tombstones in the
references into them, `.debug_names`' all ones among them, as by section GC),
an empty section's place, and empty relocation
sections, also where no other section of the empty one's kind has bytes and the
link has no debug relocation, each as lld links them. A zstd section (objcopy's)
decompresses and links, a damaged zlib stream is refused, and so is a section whose header declares no
bytes but whose stream gives some or isn't one; with an empty stream, it links.
The relocation passes' vector path is checked
against one relocation at a time on each debug relocation section of a `-g` object, which
ends at a `PROT_NONE` page, as compiled, cut to each length short of a batch,
and with each rare relocation at each of a batch's places, alone and with a
second one or three relocations later. With
`--cross-check`, lld links the same objects: `llvm-dwarfdump --verify` finds no
error in either output, their `--statistics` agree but for the string sections'
sizes, and gdb, stopped in a function of each, gives the same backtrace,
arguments and locals but for addresses. `test-inflate` checks the decompressor
against gzip's streams of generated inputs at levels 1, 6 and 9, streams made by
hand bit by bit for each error, every cut and three changes of each byte of
streams to 4 KB ending at `PROT_NONE` pages, and the Adler-32's vector path
against RFC 1950's definition.
The corpus is its two original programs (C, with threads,
thread-locals, an archive, constructors, a weak reference, a registry and
IFUNCs called, loaded from the GOT and pointed to from data, and
C++, with iostream, exceptions across translation units, RTTI, templates in
COMDAT groups and a thread), and on request SQLite's shell, Lua's interpreter
and this repository's compiler, built by clang alone.

## Cost

`benchmark-link` times `link-foreign` beside GNU ld, lld, mold and wild on the
design's generated programs, from one command line, as a process of its own
by default, with `--lanes=8` and with `--lanes=1`. On the 9700X, one lane links the programs of
1 worker, 2,000 workers and synth's shape in 0.60, 1.12 and 55.2 ms, against
wild's 1.35, 2.56 and 99.9 ms and mold's 2.44, 3.31 and 99.9 ms on one thread:
0.89 GB/s of output per lane on the largest, against mold's 0.54; as a
static executable, a static PIE and a shared library, synth's shape takes
58.3, 59.3 and 65.6 ms on one lane, against mold's 100.1, 106.6 and 116.6 and
lld's 98.3, 102.5 and 128.2 on one thread. "Foreign executables, as built" in
the linker design has the tables, the appendix's own inputs and where the time
goes. GC, string pooling and CIE pooling remain
disabled by default; their own measurements are in the linker design.

With DWARF, SQLite's shell compiled by GCC at `-O2 -g` (GNU as's
zlib-compressed sections) links in 9.20 ms on one lane, 6.84 of them the
`debug` phase, mostly decompressing about 5 MB of DWARF, against lld's 29.3 ms
on one thread and 15.0 on eight and mold's 25.8 and 16.4; from uncompressed
sections (`-gz=none`), in 3.38 ms (0.96 of DWARF) against lld's 18.2 and 11.8
and mold's 14.7 and 13.1; with `-S`, in 1.76 ms. The relocations' vector path
takes the uncompressed DWARF in 0.96 ms against the exact path's 1.40
([the record](https://github.com/buster14a/buster-performance/tree/cabd9313cbdf76b566c0d63ed990c15925d466cf/docs/measurements/foreign-dwarf-395-2026-10-25)).

## Memory and the process's exit

`link-foreign` is a process that exits when its link is done, so it leaves its
inputs' mappings and its arenas to the exit rather than unmap them first
(#4273, `ForeignDriverRun.terminal`). The unmapping was `--time`'s `release`,
which the caller waited for on any lane count: 5.1 ms of the 512 C objects'
`-g` link and 20.5 ms of the 128 C++ objects' in #4273's comparison. The
kernel now tears the address space down once, off the caller's wait: a
process whose session started its lanes leaves it to the kernel's own worker,
as a compile's did before #5156 (#1444), and one that ran on lane 0 alone starts the exit
helper (`lane_exit_helper_start`, in `main.c` after the command), a process
that shares the address space and ends as the command does. The work moves
rather than disappears: a link started on the same CPU as another ends shares
it with that one's teardown. Links of the C++ `-g` program on CPU 2, each
started as the one before ended, took 217.5 ms by `--time` (their resolution
42.7 ms) against 205.2 ms (30.6 ms) with 200 ms between them. A sanitizer
build releases as before, for its leak check, and `BUSTER_EXIT_HELPER=0`
keeps the helper from starting.

Its output is not left to the exit (#5055). A link on several lanes of an
output of 4 MB or more writes it through a `MAP_SHARED` mapping, whose
reference to the file, opened for writing, keeps the output open for writing
until the mapping goes: an exec of the output fails with `ETXTBSY` until
then. Whoever drops the last reference to the address space tears it down,
which can be after the caller's wait has returned: a reader of the
process's `/proc/PID/stat` as it exits, the exit helper, or the kernel's
worker where it takes the teardown. Running each output at once after its
link, with one thread reading the linker's `/proc/PID/stat` through its
life, failed 37 of 5,000 runs of the large driver fixture's 3-lane link with
`ETXTBSY` (each for 0.5 to 3.6 ms) while the output was left mapped, and
none on one lane, which writes the output with `pwritev`. The merge-queue
candidates of 2026-12-12 and 2026-12-14 that failed the driver test's run of
that link, its link and its bytes right, fit this; their logs recorded no
errno. So the writer unmaps the output before it closes it, on every
link, the lanes first dropping its pages in parallel, each its 2 MB blocks
(`executable_close`), and a build that runs what it has just linked, as a
configure check or a test does, finds the output closed once `link-foreign`
has exited. The driver test links its threads links traced and runs each
program from the command's exit as well, stopped with ptrace before the
address space goes (`foreign_driver_test_link_traced`), where an output
still held open for writing fails every time.

Its arenas take huge pages unadvised where the host gives them to every
mapping (`arena_pages_unadvised`, as a compile's did before #5156, #1213). On the 9700X,
whose `enabled` is `always` and `defrag` `madvise`, a fault of an advised
arena may reclaim and compact memory before it falls back to base pages:
#4273's profile of the C++ `-g` link, taken with 6.6 to 8.9 GB free, had
direct compaction at 18% of one lane's samples and 24% of eight lanes', and the
link took 251 to 671 ms across holds. Unadvised, a fault takes a free 2 MB
block where one is at hand and a base page otherwise. Where the kernel
doesn't compact, the two are the same link: with 12.6 to 13.2 GB free and two
compaction stalls in all, one build with the advice kept
(`BUSTER_TEST_HUGE_ADVICE=1`) and without it took 232.66 and 232.73 ms on one
lane and 183.05 and 183.43 ms on its lanes for the C++ `-g` program. Where it
does, the advised link waits for it: in the timing below, with 11 to 14 GB
free, the kernel stalled in compaction 2,258 times during that program's
one-lane list, in which main's links took 327 to 652 ms and this change's 262
to 313.

On the 9700X, main `d9e33d54` against it with both changes, as
whole processes timed in turn from one list an input, each list with bald's,
wild's, mold's and lld's links of the same input, 50, 20 or 10 ms apart,
every link over the same output path on tmpfs; medians of 15 to 31 links, in
ms ([the
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/link-foreign-kernel-4273-2026-12-06)).
An earlier list of the C++ `-g` program, during which nothing stalled in
compaction, had 265.1 and 234.6 ms on one lane and 198.7 and 184.1 ms on its
lanes.

| Input | 1 lane, CPU 2: main | this | | Default lanes: main | this | |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| hello, PIE | 0.711 | 0.564 | −20.8% | 1.228 | 1.018 | −17.1% |
| hello, static | 1.723 | 1.543 | −10.4% | 2.205 | 1.933 | −12.3% |
| SQLite `-O2` | 1.354 | 1.136 | −16.1% | 1.864 | 1.624 | −12.9% |
| SQLite `-O2 -g` | 2.237 | 1.849 | −17.4% | 2.589 | 2.401 | −7.2% |
| RAD Debugger unit, `-O0 -g` | 3.279 | 2.766 | −15.6% | 3.201 | 2.979 | −6.9% |
| 512 C objects `-O2` | 58.86 | 56.10 | −4.7% | 29.98 | 27.91 | −6.9% |
| 512 C objects `-O2`, static | 62.04 | 58.92 | −5.0% | 31.84 | 28.06 | −11.8% |
| 512 C objects `-O2 -g` | 97.77 | 89.36 | −8.6% | 58.72 | 50.97 | −13.2% |
| buster's 45 objects, static `-g` | 71.70 | 65.66 | −8.4% | 57.02 | 51.33 | −10.0% |
| 128 C++ objects `-O2` | 58.37 | 55.96 | −4.1% | 34.18 | 32.34 | −5.4% |
| 128 C++ objects `-O2 -g` | 351.6 | 264.4 | −24.8% | 212.7 | 187.4 | −11.9% |

## The default lanes

Without `--lanes`, a link's objects choose its lanes (#594): one, and one
more per 3 MB, at most 8. The threshold comes from a sweep on the 9700X of
`benchmark-link`'s programs that call libc, of 1 to 102,400 workers, written
as objects by its `--keep` and linked from its command lines by main
([`d8805cb7`](https://github.com/buster14a/buster/tree/d8805cb7436542f16e1015c29f66feb15dac7c81)),
each a process of its own: with `--lanes=1` pinned to CPU 2, as
`benchmark-link` runs one thread, and with `--lanes=2` to `8` on every CPU,
as it runs threads ([the
record](https://github.com/buster14a/buster-performance/tree/1fa1ba42d296cb6607f1da10563ffc192dd3f8e3/docs/measurements/link-foreign-lanes-594-2026-10-27)).
Medians of 36 links (8 from 10,000 workers), in µs, as dynamic PIEs, the
fastest in bold, and the lanes the default takes:

| Workers | Objects | 1 lane | 2 | 3 | 4 | 6 | 8 | Default |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 14 KB | **1,024** | 1,345 | 1,409 | 1,504 | 1,567 | 1,692 | 1 |
| 2,000 | 1.34 MB | **1,716** | 1,826 | 1,801 | 1,873 | 2,005 | 2,211 | 1 |
| 2,000 | 1.68 MB | 1,887 | **1,827** | 1,918 | 1,965 | 2,117 | 2,256 | 1 |
| 5,000 | 4.33 MB | 3,149 | 2,693 | **2,597** | 2,714 | 3,099 | 3,389 | 2 |
| 10,000 | 8.76 MB | 5,728 | 4,826 | **4,303** | 4,422 | 4,775 | 4,928 | 3 |
| 20,000 | 18.0 MB | 10,946 | 8,618 | 7,584 | 7,477 | **7,128** | 7,410 | 6 |
| 40,000 | 36.7 MB | 22,562 | 16,257 | 14,321 | 13,822 | **13,051** | 13,513 | 8 |
| 102,400 | 96.2 MB | 60,391 | 42,106 | 36,064 | 33,221 | **31,733** | 32,046 | 8 |

The programs of 1 and 2,000 workers (1.34 MB) are `benchmark-link`'s, of up
to 8 filler instructions a worker; the others have up to 64, as its
102,400's. The default's lanes' time against the fastest count's in the
sweep, each kind (0 where the default takes the fastest count):

| Kind | 1 | 2,000 | 2,000 (1.68 MB) | 5,000 | 10,000 | 20,000 | 40,000 | 102,400 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Dynamic PIE | 0 | 0 | +3.3% | +3.7% | 0 | 0 | +3.5% | +1.0% |
| Static executable | +5.4% | +9.8% | +10.6% | 0 | +4.9% | +2.8% | 0 | 0 |
| Static PIE | 0 | +2.7% | +3.8% | +3.0% | +2.0% | +2.5% | 0 | 0 |
| Shared library | 0 | +0.1% | +7.7% | +1.3% | 0 | 0 | +1.7% | 0 |

Against one lane, the default takes 7.6% to 14.7% off at 5,000 workers and
31% to 47% off at 40,000 and more. A static executable of up to 1.7 MB of
objects is faster on 2 lanes: its runtime's members of `libc.a`, which the
objects' bytes don't count, are about as much work as 2.5 MB of objects (the
1-worker static executable takes 1.25 ms longer than the dynamic PIE on one
lane).

What a lane costs a small link: the 1-worker dynamic PIE's `--time` took
0.794 ms on 2 lanes against 0.487 on one: the team's start 0.066 ms, the
resolution 0.043 more, the conversion 0.106 more (0.080 of them in its first
phase, lane 0's own work after it has woken the worker from its futex) and
the release 0.041 more (the worker's arenas and its join).

A link that runs one lane by default runs where the scheduler puts it, which
on the 9700X is slower than CPU 2 for a link of a few milliseconds: in a
first confirmation (main and the head, 40 rounds), main's own default, one
lane, took 24% to 59% longer unpinned than with `--lanes=1` pinned to CPU 2,
on `benchmark-link`'s programs of 1 and 2,000 workers. At one placement the
head's default is one lane's link: pinned to CPU 2, its time against
`--lanes=1`'s was −8.6% to +6.3% (paired medians, within the runs' spread),
and unpinned, against main's default, −2.8% to +5.0%. So `benchmark-link`
times link-foreign's `--lanes=1` on every CPU too ("1 thread, its CPUs"),
beside its default, its `--lanes=8` and its pinned one thread. On 102,400
workers the default, 8 lanes, took 37% to 46% off one lane pinned to CPU 2,
every kind, and was `--lanes=8`'s time within 1.5% (5 rounds).

The [completed redesigned confirmation](https://github.com/buster14a/buster-performance/tree/7d88ad05cf3b8a6461b79762db73231b5dd92ebb/docs/measurements/link-foreign-lanes-594-2026-10-27/confirmation2)
on October 28 retains 7,750 successful processes and 6,560 non-warm-up
samples. Every one of 28 output families is byte-identical across variants.
For small links, default against forced one at the same unpinned placement
is −1.58% to +5.21% in paired medians; pinned against pinned, −3.10% to
+2.63%. Every interquartile range spans zero: these noisy results establish
neither exact neutrality nor a universal never-slower guarantee. At 10,000
workers the default improves 7.10% to 19.76% against unpinned one; at
40,000, 28.14% to 38.84%; at 102,400, 37.28% to 46.53%.

The first-input opening retains a cost against forcing eight: at 40,000
workers, +1.60% to +5.85% in paired medians; at 102,400, −1.12% to +2.12%.
The largest shared case's interval is positive. This supports the adaptive
default against the previous one-lane policy, not an optimal lane count for
every input. The report retains all placement comparisons and phase costs.
Its preserved executable matches every PR-head compiler source except the
later benchmark-row change; the final four benchmark rows are separately
qualified by [the successful PR-head hardware job](https://github.com/buster14a/buster/actions/runs/40577932661/job/122449332690).

### Archives

A link's archives count too, although their members are chosen only by the
resolution, which runs on the lanes (#6429). What is known before is the size
of each archive's symbol index. Every link reads all of that, and it goes with the
code that a link may load. From 5 MiB of indexes on, all archives together, a link
gets the most lanes, and below that they count as nothing
(`foreign_archive_weight`, `foreign_index_weight`). An archive under
`--whole-archive` or without an index counts with all its bytes, as the link reads
each of its members. A thin archive has an index like any other, which counts the same. But
its bytes are only the container's: under `--whole-archive` or without an index, its
members' own files, which aren't open yet, don't count, so that such a link may
run on fewer lanes than its members would pay for.

**What it gives.** Before, a link whose code is in archives ran on the lanes of its few
objects. Three links of mold's benchmark suite on the 9700X, default lanes, medians:

| Link | Objects | Archives | Indexes | Before | After |
| --- | ---: | ---: | ---: | ---: | ---: |
| Clang | 1 MB | 454 MB | 19.9 MB | 218 ms on one lane | 84 on eight |
| Godot | 4 MB | 450 MB | 22.0 MB | 168 on two | 83 |
| Blender | 1 MB | 608 MB | 43.1 MB | 503 on one | 182 |

**Why a step, and why there.** Links that load little of their archives must not get
slower. This is a small program linked with a part of the Clang link's archives, of
which it needs nothing: a build that takes all lanes from 3 MiB of indexes on
against one lane, both at four places of their code, 170 rounds in each of two holds.

| Indexes, MB | 3.4 or 3.5 | 3.9 or 4.0 | 4.4 or 4.5 | 4.9 or 5.0 | 5.8 or 6.0 | 8.0 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Many small archives, 151 to 172 | 0.962, 0.982 | 0.883, 0.879 | 0.839, 0.868 | 0.871, 0.869 | 0.818, 0.819 | 0.733, 0.742 |
| Few large ones, 4 to 10 | **1.061, 1.055** | 1.020, 1.012 | 0.978, 1.028 | 0.919, 0.975 | 0.838, 0.875 | 0.709, 0.713 |

The final build, just below its step with 5.14 MB, takes one lane and reads 0.996 and 0.991 (many
and few archives). Just above, with 5.32 MB, it takes eight and reads 0.865 and 0.930.

Two to four lanes are slower than one on such links under 1.5 ms, so all lanes come at once.
With steps at 200 and 350 KB, links between the step and 1 MB got 5 to 27% slower.

**What it leaves.** A static C++ `hello`, with 0.5 MB of indexes, takes 4.7 ms on its one
lane and 3.5 on all, as it loads much of what it has. The size of an index can't tell it
from a link that loads nothing. #6450 is about choosing the lanes when that is known.

[The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-archive-lanes-6429-2026-12-25)
has all measurements.

### Compressed inputs

A `-gz` object is smaller in the file and more work: its streams are read,
decompressed and written, so the sum above counts each `SHF_COMPRESSED`
section at its `ch_size` (`foreign_object_weight`, #5847), which lane 0 reads
from the opened objects' section headers. It does so only where their stored
bytes don't already pay for the most lanes, so that a larger link reads none
there. A header may say
anything there: a section adds at most 4 GB, DWARF32's reach, a stream outside
the file nothing, and the sum chooses the lanes and nothing else. Archives'
members and ELF32 objects count as stored.

On the 9700X, SQLite's shell and `sqlite3.c` (`-O2 -g`) and buster's 10 Release
objects, their debug sections compressed by `llvm-objcopy`, on
main's `c03ccb09`: process wall ms, medians of 600 and 360 links, every lane
count in turn in a new order each round, the fastest in bold:

| Input | Stored | Decompressed | 2 | 3 | 4 | 5 | 6 | 7 | 8 | Default before | Now |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| SQLite, zlib | 4.9 MB | 6.9 MB | 4.060 | 3.242 | 2.929 | 2.882 | **2.686** | 2.728 | 2.746 | 2 lanes | 3 lanes |
| SQLite, zstd | 5.0 MB | 6.9 MB | 7.037 | 5.276 | 4.816 | 4.791 | **4.577** | 4.626 | 4.651 | 2 lanes | 3 lanes |
| buster, zlib | 15.8 MB | 22.3 MB | 14.183 | 11.256 | 9.860 | 8.963 | 7.545 | 7.347 | **7.319** | 6 lanes | 8 lanes |
| buster, zstd | 15.9 MB | 22.3 MB | 22.526 | 16.997 | 14.160 | 12.408 | 10.526 | **10.447** | 10.489 | 6 lanes | 8 lanes |

A stream decodes on one lane, so the longest bounds what lanes give:
`.debug_loclists` of `sqlite3.o` takes 0.76 ms with zlib and 2.54 ms with zstd
(its `.debug_info` 2.83 ms), and of buster's `native.o` 1.46 and 4.92 ms.
SQLite's links are still fastest on 6 lanes: a decompressed byte is more work
than a stored one, which this sum doesn't count.

On its default lanes against main's, SQLite's link takes 21.6% less with zlib
and 26.3% less with zstd, and buster's 3.1% and 0.6%. Links without compressed
sections stay within the gate: over hello, SQLite's, buster's and two C++ links
the highest 95% upper bound is +0.44%. Reading the headers of every opened
object took 32 µs of lane 0's opening on a C++ link of 12,000 sections and 29 MB,
which is why a link whose stored bytes pay for 8 lanes skips it ([the
record](https://github.com/buster14a/buster-performance/tree/489097b9c436131d2fed9db96b4cab7d7590a893/docs/measurements/lanes-compressed-5847-2026-12-22)).
