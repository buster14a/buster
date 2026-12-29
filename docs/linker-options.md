# Linker options

`linker/options.c` parses the output options `link-foreign` takes as raw
linker arguments, with the meaning GNU ld gives them. The C driver,
which also forwarded them from `-Wl,a,b,...` and `-Xlinker ARG` and from the
driver's own `-rpath DIRECTORY` (#1854), was deleted with the C compile path
(#5156); its forwarding rules and their tests went with it.

### One dash or two (#5023, #6641)

`BUSTER_LINKER_LONG_OPTIONS` in that file has every long option, with whether it
takes a value. The driver's handlers compare the names it defines, so none can
take an option that the table lacks. One dash spells an option as two do. A value
stands after `=` or in the next argument, but only after `=` where the option can
go without one (`--build-id`), as in GNU ld and lld.

A word that is a long option's name is that option, even where a short one could
take the rest of it: `-emit-relocs` isn't `-e` with the name `mit-relocs`. Any
other word is the short option's, so `-emit_relocs` starts the program at
`mit_relocs`. Two words need two dashes, as in both of the other linkers:
one that starts with `-o` names the output (`-output=x` writes `utput=x`), and
`-ld-generated-unwind-info` is a library.

`BUSTER_LINKER_REFUSED_OPTIONS` has options of the other linkers that this one
doesn't take and whose first letter is a short option's. They are refused by name.
Before, `-unresolved-symbols=ignore-all` left an undefined symbol
`nresolved-symbols=ignore-all` in a shared library.

## Supported options

| Linker arguments | Effect |
| --- | --- |
| `-rpath PATH`, `--rpath PATH`, `-rpath=PATH`, `--rpath=PATH`, `-R PATH`, `-RPATH` | Append a runtime search path. Repeated paths are joined with `:` in command-line order; empty components are retained. `-R` follows lld's alias for `--rpath`; an existing non-directory argument is GNU ld's `--just-symbols` form and is refused. |
| `-rpath-link DIRS`, `--rpath-link DIRS`, `-rpath-link=DIRS`, `--rpath-link=DIRS` | Append directories searched first for a DT_NEEDED name in the library check's offline search, as GNU ld searches them; nothing is recorded in the output. Repeated paths are joined with `:`; empty components are the working directory. |
| `--enable-new-dtags`, `--disable-new-dtags` | Select `DT_RUNPATH` (the default) or `DT_RPATH`; the last selection wins. |
| `-e NAME`, `--entry NAME`, `--entry=NAME` | Select a defined, non-local code symbol as the entry point. The last selection wins. An undefined entry is an error, not a fallback to `_start`. |
| `--as-needed`, `--no-as-needed` | Select whether subsequent named libraries need a reference to be retained. A repeated library explicitly retained by any no-as-needed occurrence is kept once. |
| `-l LIB`, `-lLIB`, `-L DIR`, `-LDIR` | Library and search-directory requests, in command-line order. |
| `-u NAME`, `-uNAME`, `--undefined=NAME` | A reference to `NAME`: an archive's member that defines it is loaded, and section GC keeps it. If nothing defines it, that is no error and leaves no symbol, as in lld; `-r` keeps the reference for the last link, as GNU ld does. |
| `--require-defined=NAME` | The reference that `-u` makes, and an error if nothing defines `NAME` ([below](#required-names-6638)). |
| `--exclude-libs=LIBS` | The definitions of these archives' members aren't exported, from a shared library or an executable (#5034, #6640). `LIBS` are archives' file names, separated by `,` or `:`, or `ALL`; one may leave out its `.a`, as in GNU ld. A path or a `-l` name matches nothing, as in GNU ld and lld. An executable is refused if a needed library refers to a name that this keeps in, as both refuse it. |
| `-z now` (also joined, for example `-znow`) | Emit `DT_BIND_NOW` with `DF_BIND_NOW` and, in a PIE, `DF_1_NOW`, as GNU ld does. The writer binds eagerly in any case (no lazy PLT). |
| `-z relro`, `-z noexecstack`, `-z text` (also joined) | Request existing writer policies: RELRO, a non-executable stack, and no relocations into read-only memory. |
| `-z max-page-size=SIZE` | Set the maximum page size (plain, `0x` or K/M/G-scaled). A scripted layout uses it as its PT_LOAD alignment; the fixed layout's own alignment stands. |
| `--build-id=sha1`, `--build-id=md5`, `--build-id=uuid`, `--build-id=0xHEX` | Emit the requested build-id note (`0xHEX` writes the exact bytes, ignoring `:` or `-` between digit pairs; #5044). An unrecognized style warns and keeps the writer's own hash, as for bare `--build-id` below. |
| `--build-id=fast` | The writer's own hash of 16 bytes, as for bare `--build-id`. lld writes 8 bytes of a hash of its own (#6365). |
| `--build-id=none` | No build-id note (#5848), nor the `PT_NOTE` it would have alone. The last `--build-id` of a line counts. |
| `--no-export-dynamic` | Undoes an earlier `-E`; the last of the two counts, as in lld (#6365). |
| `-z combreloc`, `--no-call-graph-profile-sort`, `--call-graph-profile-sort=none`, `-EL` | What the writer does anyway: all dynamic relocations in one section, code not ordered by clang's call-graph profile, a little-endian output. `-z nocombreloc` and `-EB` are refused (#6365). |
| `-mllvm ARG`, `-mllvm=ARG` | Options of lld's code generator for LTO, without effect: an input that needs LTO is refused (#6365). |
| `--start-lib`, `--end-lib` | An object file between them is loaded only when something needs a name it defines, as an archive's member is, at its own place in the link order (#5848). `--whole-archive` doesn't load it, `--push-state` doesn't save the pair, and archives and libraries between them are as elsewhere. As in lld, one can't be inside another; as in gold, an unclosed one is refused (lld takes it, and leaves the driver's `crtn.o` out of the program). |
| `--threads=N`, `--threads N` | At most N lanes (#5848). As in lld it is a limit: the link still takes only the lanes its objects pay for, where `--lanes N` runs N. The last of the two counts, and N above the lanes there can be means all of them. |
| `--defsym=NAME=NUMBER` | `NAME` is absolute at a decimal or `0x` number, over an object's own definition (#5034). The last `--defsym` of a name counts, here and in the next row. No archive's member is loaded for `NAME`, unless an object refers to it, as in lld (GNU ld loads none then either); `-E` exports it. |
| `--defsym=NAME=SYMBOL`, `SYMBOL+N`, `SYMBOL-N` | `NAME` takes `SYMBOL`'s place in its section, so that it moves with it in a PIE, with size 0 and, without an offset, its type (#5848). `SYMBOL` may be another `--defsym`'s name, in any order, and an archive's member is loaded to define it, as in lld. Refused, naming the symbol: one that nothing, or only a shared library, defines (GNU ld and lld refuse both), a cycle (they define it at 0), a name the linker defines, such as `_end`, a place outside `SYMBOL`'s input section, and any other expression (they take these three). |
| `-T FILE`, `--script=FILE` with `INSERT` | A script of `SECTIONS { ... } INSERT BEFORE` or `AFTER` commands alone adds its output sections to the fixed layout ([below](#insert-scripts-and-symbol-order-5848)). Any other script is a layout of its own ([foreign-driver](foreign-driver.md)). |
| `--symbol-ordering-file=FILE`, `--symbol-ordering-file FILE` | lld's: the sections of the symbols `FILE` lists, a name a line, go first in their output sections, in its order ([below](#insert-scripts-and-symbol-order-5848)). `--warn-symbol-ordering` (the default) warns of a name the link can't order, `--no-warn-symbol-ordering` doesn't. |
| `--color-diagnostics`, `--color-diagnostics=auto`, `=always` or `=never`, `--no-color-diagnostics` | Taken with no effect (#5848): the messages have no color, with `=always` too. Another value is refused, as lld refuses it. |
| `--fatal-warnings`, `--no-warn-rwx-segments`, `--discard-none` | Taken with no effect: the writer prints none of the warnings they govern and discards no section `--discard-none` would keep. |
| `--orphan-handling=warn`, `--orphan-handling=place`, `--orphan-handling=error` | Recorded for a scripted layout's orphan sections: placed (at `warn`/`place`, without the warning), or refused at `error`. The fixed layout places every section by class. |
| `--build-id`, `--eh-frame-hdr`, `--hash-style=gnu` | Request metadata already emitted by the writer (bare `--build-id` uses the writer's own hash). Other hash-style modes are not implied. |
| `--undefined-version`, `--no-undefined-version` | Taken without effect: this linker doesn't report a version script's name that nothing defines. In GNU ld `--no-undefined-version` makes it an error, and in lld it is one unless `--undefined-version` is given. Neither has to do with the needed libraries' references, which `--no-allow-shlib-undefined` checks. |
| `--version` | Print the version line and exit with 0, whatever else the line holds (#5033). |
| `-m elf_x86_64`, `-m elf_i386` | The output's emulation, also joined (`-melf_i386`); the last counts. `elf_i386` is taken only with a `-T` script that lays out the output, which is written as ELF32: without one, or with `INSERT` scripts alone, the link is refused, since the fixed layout is written as ELF64 (#6016). |
| `-v`, `-V` | Print the version line, `-V` with the supported emulations after it, then link; a line that names no input exits with 0 (#5844). |

GNU ld gives `-R FILE` the `--just-symbols` meaning and only treats a directory
as `--rpath`; lld treats `-R` as an alias for `--rpath`. Buster accepts `-R` for
a path that is absent or a directory, and refuses an existing non-directory so
that the GNU form is never silently reinterpreted. Use `-rpath` when the
runtime search path contains a file-like name. Static executables have no
dynamic section and emit no runtime path tag; static PIEs accept the option
and may retain the tag in `.dynamic`, but have no dynamic loader to interpret
it. GNU ld and lld behave the same way.

Entry selection does not convert a C function into a process-entry ABI. A
custom entry must implement that ABI.

Unknown options and unimplemented behaviors are errors naming the requested
option. Invalid commands do not create an output or replace an existing
destination. This is an explicit supported subset, not arbitrary passthrough
to a system linker.

### INSERT scripts and symbol order (#5848)

`linker/place.c` places sections inside the fixed layout, which stays as it is
for every other section. buster's own build uses both options for the start's
code order ([build](commands/build.md#the-starts-code-order)).

An `INSERT` script takes:

- `BEFORE` or `AFTER` `.text` and `.data`, and `AFTER` `.bss`. As in GNU ld
  and lld, sections inserted after one section go in with the last command's
  nearest to it. A section takes only code beside `.text`, initialized
  writable data beside `.data` and zero-filled data after `.bss`; GNU ld and
  lld take any mix and may write a segment that is writable and executable.
- input descriptions `FILE(SECTION ...)`, with `*`, `?` and `[...]` in both.
  `FILE` is matched with an object's path as the line gives it, or with
  `ARCHIVE:MEMBER` for an archive's member: `main.o` takes no `dir/main.o`,
  which `*main.o` does. As in lld, `ARCHIVE:` takes all of an archive's members
  and `:FILE` only objects of no archive. A `FILE` of capitals and `_` alone is
  a command's name, unless it is in quotes, in which wildcards work as in GNU
  ld (lld takes them as text). The first description in script order that matches a section
  takes it, and one description's sections keep the link order. `SORT` and,
  with `--gc-sections`, `KEEP` are refused.
- `NAME = .;`, which defines `NAME` there, and `. += NUMBER;`, a gap filled
  with `int3` in code and zeros in data.
- `ALIGN(NUMBER)` as the address or before the braces, a power of two up to
  2 MB, and `(NOLOAD)` after `.bss`, where nothing has bytes anyway.
- `ASSERT(A op B, "message")`, with numbers and `SIZEOF`s of inserted sections.
  A failed one fails the link before the output is opened.

Every function is aligned to at least 16 bytes, as elsewhere in this linker's
`.text`, so a section's `SIZEOF` can be a few bytes more than lld's. An empty
section gets no header, and its labels are at the end of the inserted section
before it, as GNU ld has them.

The ordering file's lines lose their blanks; an empty line or one that starts
with `#` names nothing. A local symbol's name orders every section that
defines one of that name. A section takes its first listed symbol's place. In
an inserted section the script's order comes first. The last file given
counts. GNU ld has no such option.

Neither is taken with a layout script, `-r` or `--emit-relocs`.

### Required names (#6638)

`--require-defined=NAME` is checked once the link is resolved, with GNU ld's
message: ``required symbol `NAME' not defined``. lld has no such option.

- A global or weak definition counts, and so do a common symbol and a needed
  library's definition. An object's local symbol of that name doesn't.
- `--defsym` counts, and so does a script's assignment or `PROVIDE`, in `-r` too.
- The names that the linker defines (`_end`, `__start_NAME`) count in a link
  without a script. `-r` defines none of them, and with a `-T` script only the
  script does: `_end` by an assignment, `__start_NAME` unless it discards or
  renames that section. The writer checks what a script decides before it opens
  the output.
- `--wrap=NAME` doesn't rename it.
- A name with a version (`NAME@VERSION`) is found where an object or a needed
  library defines that version of it, the default one too. `NAME` alone is found
  only by a plain definition or a default version.

GNU ld takes `NAME@@VERSION`, too, for a definition with that default version.
Here it is always refused: ask for `NAME@VERSION`. GNU ld refuses these four, which
are taken here:

- `-r` counts a definition `NAME@@VERSION` for `NAME`, as other links do.
- `-r` allocates common symbols, so one counts there too.
- A library after `--as-needed` that only `-u` or `--require-defined` refers to is
  needed here, so its definition counts. GNU ld drops the library.
- `__ehdr_start`, `_GLOBAL_OFFSET_TABLE_`, `__dso_handle`, `data_start` and
  `_TLS_MODULE_BASE_` are always defined here without a script, and in a shared
  library `__executable_start` and the arrays' bounds, too. GNU ld defines them only
  for a link that uses them, or not at all.

It takes `_DYNAMIC` for a shared library with a `-T` script, whose layout here
leaves that name undefined, so it is refused.

### Empty runtime paths (#1534)

An explicitly empty path is intentional compatibility behavior, distinct from
an option with no argument: `-rpath ''` emits an empty `DT_RUNPATH`, and a
trailing `-rpath` is a missing-argument error. Repeated options preserve empty
components too: `-rpath '' -rpath /after` records `:/after`. Buster does not
silently remove or reject these requested bytes.

The loader interprets the result. In glibc, a wholly empty `DT_RUNPATH` or
`DT_RPATH` is ignored, whereas an empty component in a nonempty colon-separated
path searches the current working directory. These are different cases in
[`decompose_rpath` and `fillin_rpath`](https://sources.debian.org/src/glibc/2.44-1/elf/dl-load.c/).
Build recipes that do not intend a current-directory search should omit empty
components when constructing a runtime path, or omit the option altogether
when no path is wanted.

## Raw linker and writer

[`link-foreign`](foreign-driver.md) takes these options with its other input
and output options. Runtime paths apply to dynamic PIE and shared-library
output. Static executables emit no runtime path tag; static PIEs accept the
option and may retain the tag without an interpreter or dynamic loader to
interpret it, as GNU ld and lld do.

`ExecutableDynamic.runpath` is a borrowed bounded slice retained until writing
finishes. A null pointer with zero length means no tag; a non-null pointer with
zero length requests an explicit empty path. Embedded NUL bytes, null pointers
with nonzero lengths, and overflowing ELF string sizes are refused before
publication. `old_dtags` selects the tag without changing the path bytes.

## Regression coverage

The raw foreign-driver suite inspects both `DT_RUNPATH` and
`DT_RPATH`. `tests/linker/place.c`, in `test-foreign`, links a program with an
`INSERT` script and an ordering file, whose start checks the script's labels;
with `--cross-check` lld must give the same orders. `tests/linker/options.c`,
also in it, is a table of lines for required names, `-u`, the entry,
`--exclude-libs` and the options' spellings, with what each linker makes of a
line. With `--cross-check` GNU ld and lld link them as well.
