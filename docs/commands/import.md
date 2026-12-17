# import

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/import.c` holds the import path's readers: ELF
  relocatable objects into the representation, archives' members and symbol
  index, shared libraries' exports at their default versions (indexed by name
  hash), version definitions and references, and the commands of the linker
  scripts that `libc.so` and GCC's `_asneeded` libraries are. The object
  reader (`import_object`) is one path, eight records at a time, which
  reports what it refuses and where ([the object
  reader](#the-object-reader); the design's "Step 5's phases,
  data-parallel"). The reader of an archive's index alone
  (`import_archive_lazy`) is one path: an index out of archive order is
  ranked by a sort in registers (#3453). The reader of a whole archive
  (`import_archive`) is one path too ([the archive
  reader](#the-archive-reader)). A shared library's reader
  (`import_library`) is one path too, eight `.dynsym` entries at a time,
  which reads every form and reports what is wrong and where
  ([the library reader](#the-library-reader)). `runtime.c` finds the C runtime's files as GCC's driver
  does (`Scrt1.o`, `crti.o`, `crtbeginS.o`, `crtendS.o` and `crtn.o`, GCC's
  `libgcc.a`, which the driver names around `libc.so`, `libgcc_s.so.1`, which
  it names as needed after each `libgcc.a`, where the system has one, and the
  `libc.so.6`, `libc_nonshared.a` and loader that `libc.so` names, the loader
  as needed) and imports them into a link of their own, with what each name
  they refer to binds to (the first part of step 5 of the design's plan), each
  object's records as a piece, and an index and a filter of their global
  names and the libraries' (the loader's version indices numbered after
  `libc.so.6`'s, and `libgcc_s.so.1`'s after both);
  `runtime_import_static` does the same for a static executable's runtime
  (`crt1.o`, `crtbeginT.o` and `crtend.o`, and the archives of GCC's group:
  `libgcc.a`, `libgcc_eh.a`, `libatomic.a` where GCC has it, and `libc.a`),
  with each member's strong references and COMDAT groups (step 6's first
  part), `runtime_import_static_pie` for a static PIE's (`rcrt1.o`,
  `crtbeginS.o` and `crtendS.o` with the same archives; step 6's fifth part),
  and `runtime_import_shared` for a shared library's (the dynamic runtime
  without `Scrt1.o`, its unit and piece empty).
  The object reader gives `GOTPCRELX` and `REX_GOTPCRELX` relocations the
  kinds a linker may rewrite (`CALL_GOT` and `LOAD_GOT`) only on the
  instructions those kinds are (`call` or `jmp` through the slot, a `mov`
  from it with `REX.W`), and `GOTPCREL` on any other.
  `import_test.c` holds their tests (`main.c` includes it; `./build/compiler
  test-import` runs them) and `import_benchmark.c` provides
  `benchmark-import`.

## The object reader

`import_object` reads a relocatable object on one path (#3453). Before, a
vector path read the objects a compiler writes, and a reader of a record at
a time read the others, after the vector path had given the link's tables
back, and was the vector path's check. Of the 9700X's 11,057 x86-64
relocatable objects (13,362 members of 270 archives among them, under
`/usr/lib` and `/usr/local/lib`), the vector path left 362 to it, each for a
common symbol (368 symbols; ncurses' debug archives and `libisl.a` have 350
of them). None has two relocation sections for a section, fields that
overlap, a second symbol table, an `SHT_SYMTAB_SHNDX` or `SHT_REL` section
or a relocation type without a kind; 1,473 have fields out of offset order,
which the vector path sorted already; and 333 have a `STB_GNU_UNIQUE`
symbol, which neither path read. The reader now:

- gives a common symbol its record with its batch and its atom after it
  (`import_vector_symbol_commons`), a `.bss` atom of the symbol's size and
  alignment, out of line: a batch without one tests a mask;
- reads a names' table that ends without a NUL up to its last NUL
  (`import_strings_end`): a name that ends within it is a name, and the
  first symbol whose name doesn't is out of bounds;
- adds a second relocation section's fixups after the first's when those
  are the table's last, and refuses them otherwise, as the link's tables do;
- reads into tables without room for a record of every entry: a batch of
  symbols counts its own records, and a relocation section's fixups go to a
  scratch copy of the columns first, since its `R_X86_64_NONE` entries take
  no room;
- reads an object's relocation sections in one pass
  (`import_vector_relocation_sections`) that keeps the object's tables, the
  fixups' columns and their counts in locals from one section to the next
  (`ImportFixupPass`). A section as a compiler writes it stores its fixups
  straight into the columns (`import_fixup_pass_section`), eight entries a
  batch (`import_vector_fixups`). A batch's targets are one gather of its
  symbols' records by the indices in its entries (`vpgatherqd` into a
  `ymm`; a scalar load per fixup measured the same on a program's objects
  and 1 to 5% slower on objects of many sections), and a GOT kind's
  instruction is read from the atom's bytes at the offset in its entry,
  into a mask of the batch's lanes that blends `GOTPCREL` into the kinds
  before their store: neither loads what the batch has just stored
  (["SIMD and Zen 5"](../coding-style.md#simd-and-zen-5)). A section out of
  the ordinary (a second one for its section, an atom without bytes, tables
  without room for a fixup of every entry, an entry the reader refuses,
  fields out of offset order) is read again on its own
  (`import_vector_relocations`), which is told when the fields were out of
  order and reads their sorted copy first. The foreign linker's conversion
  reads its objects' relocation sections by the same pass
  (`foreign_link_relocations_range_checked`). Before, every section set the pass up again
  and a pass over the stored kinds, 64 at a time, found the GOT kinds:
  about 500 instructions a section of a `-ffunction-sections` object, so
  that one import of an object of 400 functions (410 relocation sections,
  5,257 relocations) was 425,908 instructions and is 336,264
  ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/object-reader-relocation-pass-3453-2026-12-07));
- copies an object's names into one push from the name arena, of the bytes
  their lengths sum to, where a push a batch was a call in the names' loop
  with the batch's vectors saved around it; and the loops carry what would
  refuse a name (one of 4 GiB, a table or an arena without room) and find
  which one between them (`import_vector_name_stop`), so that a name pays
  no test of its own: 138 instructions a symbol of a program's object,
  where the pass was 151;
- stops at the first section or symbol it refuses, in the file's order, and
  at a section's first relocation in offset order, and says of it what the
  reader of a record at a time said: the error, the index, the type and the
  byte offset, with the records before it left in the link's tables. A
  batch's masks give the lane; the report is made out of line
  (`import_vector_section_refusal`, `import_vector_symbol_refusal`,
  `import_vector_relocations_refusal`).

The order within a record is the old reader's: a section is out of bounds
before it is unsupported, and unsupported before the link refuses its atom;
a symbol likewise, a section symbol's missing atom being a link error; and
a relocation is unsupported, then out of bounds, then refused by the link.

A loop's refusal is kept out of its body. Written as `if (bad) { refused =
…; error = …; limit = …; }` inside the loop, clang turned the three
assignments into conditional moves on values kept in the stack frame, 12
instructions a batch that every batch ran; the loops carry a mask instead,
their condition tests it, and the lane and the error are worked out after
the loop. The parts no compiler's object reaches (commons, a batch with a
symbol the reader refuses, a names' arena without room) are calls out of
line behind one test of a mask.

## The library reader

`import_library` reads a shared library on one path (#3453). Before, a
vector path read the libraries whose form it knew, and a reader of an entry
at a time read the others and was the vector path's check. On the 9700X's
1,019 shared libraries the vector path read every one and was the slower of
the two on 415, every library of fewer than eight exports and references
among them, so neither could go as it was. The reader now:

- reads the ELF header's fields from the file's bytes, with no copy of the
  header (read back from a copy, each field waited for the 64-byte store
  that had made it), and finds `.dynsym`, `.gnu.version`, `.gnu.version_d`
  and `.dynamic` eight section headers at a time, a table's last batch
  being its last eight headers, so that no load is masked. A table of fewer
  than eight is read by masked loads out of line (no library here has
  one);
- reads the version definitions an entry at a time: they are a chain that
  only `vd_next` places, 47 entries in glibc 2.44's;
- finds the soname by comparing `.dynamic`'s tags eight entries at a time;
- pushes the exports', references' and hidden exports' fifteen columns as
  one block sized by `.dynsym`'s count. Fifteen pushes were a chain of
  fifteen loads and stores of the arena's length, which a library of a few
  names waited for;
- finds every entry's name's length and hash ([the names'
  pass](#the-names-pass));
- reads every entry's fields in 64-bit lanes, sorts the entries into
  exports, references and hidden exports by masks, checks each export's
  version against a 512-bit set of the defined versions' indices, and
  writes each kind's columns with a compress and a masked store. A batch
  with no reference skips the references' five columns, and one with no
  hidden export the hidden exports' two: a library's references are its
  first entries and few libraries have a hidden export, so the two
  branches are taken a handful of times a library;
- builds the exports' index, its three columns one push and its buckets'
  counts in the column of their starts: three pushes and a scratch array of
  the buckets were most of what a library of a few names waited for.

A library of one export took 983 cycles on main's vector path and takes 413
now; the pushes, the header's copy and the masks made for whole batches
were the difference, not the entries.

It reports the first entry whose name isn't a string of the table or whose
export's version the library doesn't define, where the reader before left
such a library to the entry-at-a-time one.

On the 9700X (Release, CPU 2, cycles a read, the median of 21 runs of 5 to
200,000 reads in a row; main's two paths are main at `21d11ac55` with the
same loop):

| Library | Exports, references | Main: entry at a time | Main: vector | This reader |
| --- | ---: | ---: | ---: | ---: |
| `libicudata.so.78.3` | 1, 0 | 586 | 983 | 413 |
| `libunwind-setjmp.so.0.0.0` | 2, 0 | 641 | 1,002 | 418 |
| `plugin_jbd2.so` | 2, 3 | 842 | 1,409 | 419 |
| `libgcc_s.so.1` | 190, 27 | 15,240 | 6,340 | 4,600 |
| `libc.so.6` | 2,630, 21 | 235,380 | 66,870 | 59,530 |
| `libstdc++.so.6` | 6,139, 206 | 1,130,240 | 382,630 | 186,270 |

Over the 9700X's 1,019 shared libraries, each read 5 to 20,000 times in a
row by this reader and by main's two paths, the three give the same counts
of exports and references for every library, and this reader takes 0.159
to 0.717 of the entry-at-a-time reader's cycles and 0.259 to 0.903 of the
vector path's. By exports and references, the median library's cycles a
read:

| Exports and references | Libraries | Main: entry at a time | Main: vector | This reader |
| --- | ---: | ---: | ---: | ---: |
| 0–7 | 25 | 950 | 1,456 | 435 |
| 8–31 | 472 | 1,336 | 1,642 | 593 |
| 32–127 | 263 | 4,450 | 2,632 | 1,472 |
| 128–1,023 | 208 | 18,927 | 7,724 | 5,494 |
| 1,024 and more | 51 | 171,145 | 66,533 | 43,938 |

The [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/library-reader-3453-2026-12-07)
has every library's row, the forms tried on the way and their counters.

### The names' pass

The first pass over `.dynsym` (`import_library_names`) was most of a read:
at libc's size 37,500 of 71,000 cycles before the changes below. For each
batch of eight entries it loads each name's first 64 bytes, cuts each row
at its NUL, transposes the eight rows into the names' words, and mixes the
words into the eight hashes, a word a step. A name of 64 bytes or more
(none of `libc.so.6`'s 3,189 entries' and 1,664 of `libstdc++.so.6`'s
6,373) is finished out of line. What the counters showed on the 9700X, and
what each change bought:

- **The vector scheduler was the limit, not the loads or the branches.** A
  batch is 150 to 170 vector operations on a chain of about 95 cycles (the
  loads, the cut, three layers of the transpose, four to eight multiplies
  and the finish), and with the hash's steps waiting for one another the
  scheduler filled: dispatch stalled for a vector scheduler entry in 44% of
  the cycles (`de_dispatch_stall_cycle_dynamic_tokens_part1.fp_sch_rsrc_stall`),
  so batches ran one at a time; it is 22% with the changes below. The mix
  loop's branch mispredicted 18 times a read of libc.
- **The rows are cut at their NULs before the transpose, in mask
  registers.** The bytes kept are the ones below the lowest NUL:
  `nuls ^ (nuls + ~0)` by `kaddq` and `kxorq`, less the NUL's own byte,
  which is zero as it is, so the mask never goes through a general
  register; only the length does (`tzcnt`). The form before found the NULs
  after the transpose, each word's first zero byte by
  `(word - 0x01…01) & ~word & 0x80…80` in its lane, with the lengths summed
  from the last word back, all of it on the chain between the loads and
  the hash: libc 71,000 → 66,600 cycles a read.
- **A step's lanes come from its word.** A name cut at its NUL has a word
  where the word isn't zero, so a step mixes the lanes of `vptestmq` of its
  own word and waits for no length. Four steps are fixed, and four more run
  when any name of the batch has over 32 bytes (30 of libc's entries, 4,494
  of libstdc++'s): a count of steps by the batch's longest name was another
  count in two batches of three of libc's.
- **The names two batches ahead are prefetched.** `.dynsym` is in the
  dynamic hash table's order, so its names are all over `.dynstr` (libc's
  is 35 KB beside 77 KB of `.dynsym`, libstdc++'s 313 KB), and a batch
  waits for its names' lines before anything else in it can run. Fills from
  the second cache a read of libc: 5,600 before, 4,300 to 4,800 after;
  libc 66,600 → 59,700 cycles a read with the skipped columns above, and
  libstdc++ 227,400 → 215,700.
- **A turn loads the next batch before it hashes this one.** Written after
  the hash's steps, the next batch's loads, cuts and transpose waited
  outside the scheduler until the steps left it; written before them, they
  run while the steps wait for one another. The batch between its two
  halves is ten registers. libstdc++, most of whose names take all eight
  steps: 215,700 → 186,300 cycles a read; libc, whose names take four:
  59,700 → 59,500. Kept in memory instead (two batches' state on the
  stack, a store and a load of each word), the same order gained as much
  at libstdc++ and cost libc 2% and the small libraries 5%: 64-byte stores
  to the stack, still in flight, held up the names' 64-byte loads
  (`ls_bad_status2.stli_other` 148 → 3,400 a read of libc).
- **A masked load that keeps no byte isn't made.** Where the file ends
  within 64 bytes of a name, each load is masked to the file, and a lane
  with no byte left takes a zero row without a load. `link_hash_names` does
  the same for a last batch's missing lanes: a load that keeps no byte
  still has an address, and from address 0 it takes Zen 5's
  fault-suppressing path, hundreds of cycles.

## The archive reader

`import_archive` reads a whole archive on one path (#3453). Before, a vector
path read the archives whose special members come first and whose index is
in archive order, and a reader of a member at a time read the others and was
the vector path's check: an archive without an index or with an empty one,
an index out of archive order, a special member past the first ones, and
every damaged one. Of the 9700X's 269 archives the vector path read 250; 18
have no index or an empty one (five of them are their magic and nothing
else), and one is damaged. The reader now:

- returns at once for a file that is its magic and nothing else (glibc's
  `libdl.a`, `libpthread.a`, `librt.a`, `libutil.a` and `libanl.a`);
- reads the special members (`import_archive_specials`), then the index in
  archive order (`import_archive_index_ordered`) or, when it isn't, by the
  lazy reader's sort (`import_archive_index_sorted`); an archive without an
  index calls neither;
- reads each indexed member's header on its own, at the index's offset, and
  walks the members between two indexed ones, as the vector path did.
  Without an index the walk is one gap, the whole file, each header's size
  parsed in a vector (`import_vector_member`): 56 cycles a member, where the
  reader before took 100;
- leaves a header `import_vector_member` doesn't read to
  `import_archive_other`, out of line: a special member past the first ones,
  which replaces the index or the names' table in force, as GNU ar's readers
  have it; a member whose name starts as a special member's does or isn't in
  the table; or the header's error;
- settles what such a walk leaves, out of line too
  (`import_archive_settle`): the header that doesn't read, which is reported
  first; the file's last index, read again when it is past the first special
  members, its members found among the walked ones by a binary search; the
  names of the members before the first names' table, from the file's last;
  the first name that doesn't read; and an index that doesn't account for
  itself, at its first entry without a name or whose offset is no member's
  header.

The walk's state for the two readers out of line (`ImportArchiveWalk`) is
made when the first of them is called, and the loop's cursor and count are
copied into it for the call, so that they stay in registers. An archive as
ar writes it pays for none of it: after the loop it takes one test, the
members' copy and the symbols' members. A first version that set the state
up for every archive and tested its flags one by one ran 263 instructions of
its own for an archive of one member, where main's vector path ran 176, and
was 1 to 17% above main on the archives of a few members.

On the 9700X (Release, CPU 2, cycles a read, the median of six rounds of 21
runs of 16 to 65,536 reads in a row; main is `f384341da`, and its reader of
a member at a time alone is the same build with the benchmark calling it;
the one reader is this change's build):

| Archive | Members, index entries | Main | Main, a member at a time | This reader |
| --- | ---: | ---: | ---: | ---: |
| `libdl.a` (the magic alone) | 0, 0 | 59 | 28 | 3 |
| `libclang_rt.asan-preinit-x86_64.a` (an empty index) | 1, 0 | 456 | 351 | 212 |
| Go's `test_go1.11_0i.a` (no index) | 2, 0 | 279 | 241 | 141 |
| `libitclstub4.3.2.a` | 1, 3 | 218 | 289 | 218 |
| `libc_nonshared.a` | 4, 5 | 427 | 815 | 423 |
| `libgcc.a` | 289, 847 | 20,150 | 65,878 | 19,822 |
| `libpython3.14.a` | 190, 3,311 | 40,087 | 133,806 | 38,920 |
| `libstdc++.a` | 199, 8,086 | 98,511 | 322,333 | 95,707 |
| `libc.a` | 2,231, 4,880 | 153,552 | 608,985 | 149,387 |
| No index, 1 member | 1, 0 | 158 | 126 | 91 |
| No index, 4,096 members | 4,096, 0 | 413,299 | 409,459 | 230,504 |
| Index reversed, 2 members | 2, 2 | 479 | 368 | 354 |
| Index reversed, 4,096 members | 4,096, 4,096 | 737,981 | 932,834 | 356,903 |
| Index and names after the members, 1 member | 1, 3 | 424 | 392 | 464 |
| The same, 2 members | 2, 6 | 620 | 587 | 608 |
| The same, 3 members | 3, 9 | 814 | 778 | 762 |
| The same, 4,096 members | 4,096, 10,752 | 1,630,142 | 1,781,900 | 1,092,321 |

The gate reads 369 archives: the 268 of the 9700X's that read, and 101 made
for it, of 1 to 4,096 members (as ar writes them, with three symbols a member
and long names, without an index, with the index reversed, and with the index
and the names after the members). Over six builds and placements of the
code, the reader is at or below the reader of a member at a time on every
one but the last shape's of one and two members, a shape no archive of the
machine's has. Against main, 20 to 26 archives are above it at a placement,
a different set at each and by 3% at most but for that one-member file
(1.094 at each); over the placements no other archive's mean ratio is above
1.01, and the median is 0.976. Over four placements `benchmark-import`'s
rows for the runtime's archives are 0.971 to 0.991 of main's and
`runtime_import_static`, end to end, 0.995; `runtime_import`, whose one
archive is `libc_nonshared.a`, is at main's time within both builds' spread
(367.3 and 367.7 µs)
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/archive-reader-3453-2026-12-07)).

## Import tests

`SHF_EXCLUDE` sections do not create atoms, definitions or fixups in final
links. The symbol importer drops global and weak definitions from them too.

`./build/compiler test-import [--seed N] [--cross-check]` (about 0.21 s on
the 9700X, and 0.32 s with `--cross-check`) checks `import.c` and
`runtime.c`:

- round trips: each unit's object of `test-link`'s seven programs (with 500
  workers in the one that takes `--functions`), with and without function
  sections, and the object writer's unit of 33,000 functions in sections of
  their own (past `SHN_LORESERVE` sections), imported into a link of its own.
  Each of the unit's atoms must be in the atom its section became, byte for
  byte where the writer put it, each symbol at the same place with the same
  name, flags and size, and each fixup at its place, of its kind, pointing at
  the same place with the same addend, and no other fixups;
- an object made by hand with a section of every class, the sections the
  import drops (`.sframe` with its relocations, a note, `.note.GNU-stack` and
  `.comment`), every kind of symbol (an IFUNC and absolute ones among them)
  and every relocation type the representation has, out of order, with
  `R_X86_64_NONE` and addends past int32, a COMDAT group and prioritized init
  and fini arrays: each section, symbol, fixup, group and priority imported
  exactly, the atoms' bytes in place in the file; among them `GOTPCRELX` and
  `REX_GOTPCRELX` relocations on a `call`, a `jmp` and a `mov` through the GOT,
  which import as `CALL_GOT` and `LOAD_GOT`, and on a `push`, an `add` and a
  `mov` whose addend isn't -4, which import as `GOTPCREL`; the same with its
  relocations in order, with `e_shnum` and `e_shstrndx` in section 0, with
  `.eh_frame` as `SHT_PROGBITS` and with tables' `sh_entsize` 0; and one
  without a symbol table, as `crtn.o` is. Then each check a well-formed object
  never trips, one change at a time, with the error, the index of the
  section, symbol or relocation, the type and the byte offset it reports;
- common symbols (#1849): the hand-made object's global object made an
  `SHN_COMMON` one of alignment 8 (and `STT_COMMON`), which the reader
  imports as a `BUSTER_LINK_SYMBOL_COMMON` symbol of its own `.bss` atom of its
  size and alignment; a common of
  alignment 0 or 3, a weak one and a function's, which are unsupported; and the
  object writer's object of a common and a function that refers to it, read
  back to the same common and its fixup;
- archives made by hand (a 32-bit index, a 64-bit one and none, long names
  with and without GNU ar's trailing `'/'` on a reference field (#4953),
  an odd member's padding, a member of no bytes, a member without a symbol,
  an index of several batches with a member's symbols
  across them, and no members), then malformed ones. Each read is checked
  against the file (`import_test_archive_reads`): the thin flag against the
  magic, each member's header, terminator, size, bytes and order, each
  symbol's name a string of the file and its member one of the archive's,
  and the index against `import_archive_lazy`'s where that reads the same
  one;
- archives in other orders (`import_test_archive_orders`), thin and not: a
  second index and a second names' table past the first members, each of
  which replaces the one before it (the members before the first names'
  table get their names from the file's last one, and every symbol its
  member from the file's last index); a name that doesn't read before a
  header that doesn't (the header's error is the one reported); and index
  entries that name no member's header, a special member's, a place past
  the file or a name without its NUL, at both widths, each with its error,
  offset and symbol;
- 20,000 archives at random (`import_test_archive_mutations`): one to six
  members, an index of either width or none, in order or not, long names,
  thin or not, then one to three changes each (a header's byte, a size, an
  index entry, a special member moved or repeated, the file cut short).
  Each one that reads is checked against the file, and the reads' digests
  are folded into one, which for seed 1 must be the digest the exact,
  member-at-a-time reader gave before it went (3,621 of them read; #3453,
  the trailing-`'/'` reads of #4953 among them);
- the section names' patterns (`import_name_matches`): each pattern's mask
  must cover the bytes its length says, and each pattern's own name, the name
  less its last byte and the name with a byte more, in each of the eight lanes
  with the others empty, must match the patterns a byte compare gives;
- archives' indexes alone (`import_archive_lazy`, and its sort,
  `import_archive_index_sorted`, on every index, in order or not): 32- and
  64-bit indexes of 1
  to 40, 63 to 65, 100, 513 and 4,097 symbols in archive order, descending,
  all of one member, with the last two swapped and at random over few and
  many members (offsets past 2^32 and the largest one among the 64-bit
  ones). The members must be in ascending order, each one named, and each
  symbol's member the one its index entry gave. Then damaged ones in both
  orders, each with its error, offset and symbol: an empty index, a name
  without its NUL, names missing, a count past the index, a broken header, a
  wrong magic and the magic alone;
- a shared library made by hand: version definitions, a name at a default
  version and at a hidden one (kept apart, with its version's index), IFUNC,
  `GNU_UNIQUE`, `COMMON`, TLS and absolute symbols, weak and protected ones,
  hidden and local ones and one at `VER_NDX_LOCAL`, which aren't exported,
  references (with their versions' indices), and a name exported twice (the
  index finds the first); the same without `.gnu.version`; then malformed
  ones, each with its error and place; then 20,000 copies with one to three
  changes each at random (a field's value, a version's index below, at or
  past the 512 a register's set holds, or fewer sections), each read's index
  checked against a scan and the reads' digests folded into one, which for
  seed 1 must be the frozen digest over the mixed stream every seed starts
  (8,077 of the copies read; #4401 — over the old shared stream it was the
  exact, entry-at-a-time reader's digest before it went, 8,131 reads; #3453);
- linker scripts: `libc.so`'s and GCC's `_asneeded` ones, commas, comments
  and `OUTPUT_FORMAT`; quoted names, each one word with its spaces and never
  a `-l` name or a keyword, as GNU ld reads them (#4199); then each error at
  its offset, an unterminated quote's among them;
- page edges: every prefix of each input made by hand (the object also with
  its relocations in order), and the input with each byte set to 0, 0xff and
  a random value, ending at a `PROT_NONE` page, through every reader: each
  succeeds, or fails reporting a place within its input. A read past the end
  faults; the command then names the input and exits with status 1;
- the object reader, which is one path (#3453): tables without room
  (`import_test_object_rooms`): the hand-made object into exactly the room
  it needs, then with one record less of each table in turn (names, atoms,
  symbols, fixups, wide addends and priorities), which must be a link error
  at the last named symbol, the last section with an atom, the last symbol
  with a record, the relocations of the last fixup and of the last wide
  addend, and the prioritized array; forms a compiler doesn't write
  (`import_test_object_forms`): a names' table that ends without a NUL
  (imported the same while each name ends within it, and out of bounds at
  the first symbol whose name doesn't), and a second relocation section for
  a section, whose fixups follow the first's or are refused where they
  don't; 20,000 copies of the hand-made object with one to three changes
  drawn at random (a field's value, a common symbol, two relocations
  exchanged, a relocation at another's offset, a relocation section given
  another's section, fewer sections), one in four into a table with less
  room than it needs: seed 1's reads, results and records, must give the
  digest the reader of a record at a time gave for them before it went, and
  each must report a place within the file; and each crt object and member
  of this system's runtimes must read into the room
  `import_object_capacity` counts for it. A library has one reader: each
  library above that reads, this system's among them, must have an index
  that finds what a linear scan of its exports finds. An archive has one
  too: each archive that reads, this system's runtime's and static
  runtime's among them, is checked against its file as above;
- discovery: GCC's search under a directory of the test's own, whose newer
  version's directory has no `crtbeginS.o`: the search picks the older
  version and probes the newer one's `crtbeginS.o` too, so that installing it
  leaves the probes stale (`runtime_probes_current`) and a fresh search picks
  it;
- the runtime: `runtime_import` on this system's files. Each crt object must
  import with what it is for (`_start`, `_init` and `_fini` in `.init` and
  `.fini` atoms, crti.o's fragment first, `__dso_handle`, `__TMC_END__`),
  `libc.so.6` with its soname, `write`, `strlen`, `environ` and
  `__errno_location` at `GLIBC_2.2.5`, `__libc_start_main` at `GLIBC_2.34`
  and `GLIBC_ABI_DT_RELR`, the loader with its soname, `__tls_get_addr` at
  `GLIBC_2.3` and `_r_debug` and `__libc_stack_end` at `GLIBC_2.2.5`, its
  version indices past `libc.so.6`'s, `libgcc_s.so.1` with its soname,
  `_Unwind_Resume` and `__udivti3` at `GCC_3.0`, `_Unwind_Backtrace` at
  `GCC_3.3` and `__gcc_personality_v0` at `GCC_3.3.1`, its version indices
  past both libraries' and none of its exports one of theirs (binding takes
  theirs first, where the driver's order has `libgcc_s.so.1` first),
  `libgcc.a` then `libc_nonshared.a`, `libc_nonshared.a` with `atexit` in its
  index, `__udivti3` a member's of `libgcc.a` and `libgcc_s.so.1`'s export
  after it, `_Unwind_Backtrace` `libgcc_s.so.1`'s alone, and none of
  `libgcc.a`'s names an export of `libc.so.6` or the loader (binding takes
  an export before a member, which the driver's order, `libgcc.a` first,
  agrees with only so), and every reference to each name bound: `main` to the program,
  `__libc_start_main` and `__cxa_finalize` to libc, `__gmon_start__` and the
  `_ITM_` functions to nothing, `__TMC_END__` to `crtendS.o`, and
  `_GLOBAL_OFFSET_TABLE_`, which the crt objects that use the GOT name, to the
  linker. Each object's piece must follow the one before, with its atoms in
  its own unit and its names' bytes one run, and the global names (binding's
  index of the runtime's names and libc's) must hold each name once, found by
  its bytes and in its filter, each global symbol's its own: `main` defined by
  none of them, `__libc_start_main` libc.so.6's, `_r_debug` the loader's,
  numbered after `libc.so.6`'s exports, `__dso_handle` crtbeginS.o's, `atexit`
  a member's, and `_GLOBAL_OFFSET_TABLE_` and the init and fini arrays' bounds
  the linker's, whether or not the runtime refers to them;
- the static runtime: `runtime_import_static` on this system's files.
  `crt1.o`, `crtbeginT.o` and `crtend.o` with `_start`, `_init`,
  `__dso_handle` and `__TMC_END__`, and `crt1.o`'s ABI note; the archives in
  GCC's group order, each one's members one after another; `main` bound to
  the program, `__libc_start_main` to `libc.a`'s member,
  `__gmon_start__` to nothing, `__TMC_END__` to `crtend.o`,
  `_dl_relocate_static_pie` to `crt1.o`'s empty one, and
  `_GLOBAL_OFFSET_TABLE_` and the IRELATIVE relocations' bounds to the
  linker, and nothing to a shared library; the names its linker defines
  among the global names, the linker's, and no other; `memcpy` an IFUNC of
  `libc.a`'s, `_nl_current_LC_CTYPE_used` absolute, and `libgcc.a`'s
  priorities; each object's COMDAT groups as its `ImportObject` has them,
  with the same signature numbers for groups of the same signature and
  different ones otherwise; each piece's strong references as a scan of its
  symbols finds them, with the member each loads, and each global name's
  defining member; `link_check` on the whole runtime; and every crt object
  and member read on its own;
- the static PIE's runtime: `runtime_import_static_pie`, checked as the
  static runtime is: `rcrt1.o`, `crtbeginS.o` and `crtendS.o`, with the
  same archives; `_dl_relocate_static_pie` bound to `libc.a`'s
  `dl-reloc-static-pie.o`, which relocates the executable, and its
  `_DYNAMIC` to the linker; the IRELATIVE relocations' bounds, which
  `libc.a` refers to weakly and a static PIE's linker doesn't define, to
  nothing; and with `--cross-check`, every relocation compared with
  readelf's, as the static runtime's are;
- the shared library's runtime: `runtime_import_shared`, without a start
  object (its piece empty, no ABI note); `crti.o`, `crtbeginS.o`, `crtendS.o`
  and `crtn.o`; `libgcc.a`, `libgcc_s.so.1`, `libc.so.6`, the loader and
  `libc_nonshared.a`; nothing referring to `main`, which is no global name,
  only `libgcc.a`'s members referring to names nothing in the runtime
  defines, and `morestack.o`'s `_Unwind_Resume` bound to `libgcc_s.so.1`;
  `_init` crti.o's and
  `__dso_handle` crtbeginS.o's; the names its linker defines (`_DYNAMIC`
  among them), and no other; and every crt object and member read on its
  own.

`--cross-check`, which needs `readelf`, compares `libc.so.6`'s, the
loader's and `libgcc_s.so.1`'s exports (name, version, type, binding and
size) and references with
`readelf -W --dyn-syms`, and every relocation of the crt objects and the
archives' members, the static runtime's among them, with `readelf -W -r`:
each one must be a fixup of its kind at its offset (a `GOTPCRELX` or
`REX_GOTPCRELX` one's by the instruction before it, as the test reads it: 379
of `libgcc.a`'s are `GOTPCREL` on the 9700X, adds of slots), against the
symbol (or the section) readelf names, with its addend, and there must be no
other fixups. `--seed N` changes the programs
and the random bytes. The 9700X job's test step runs it with `--cross-check`.

## Import benchmark

`./build/compiler benchmark-import [--units N] [--functions N] [--seed N]
[--library PATH]... [--archive PATH]...` reports 21-run medians of the
objects' one reader, the libraries' and the archives' (time, cycles,
instructions, IPC):

- objects: the object writer's objects of a generated program of `--units`
  units (64) of `--functions` workers (200), each about one of synth's
  translation units; the same with function sections; one of 33,000
  functions in sections of their own; this system's crt objects and
  `libc_nonshared.a`'s members; and a static executable's crt objects and
  archives' members, per symbol table entry and relocation;
- `libc.so.6` and each `--library` (per export and reference), with its
  exports' index against the open-addressing table it replaced, built and
  looked up for every name (the table leaves out non-default versions, as
  the index's lookup skips them); both must agree, and a disagreement
  names its first lookup and both answers; `libc_nonshared.a` and each `--archive` (per
  index entry, or per member when it has no index); `libc.so`'s script,
  read a byte at a time;
  `runtime_import` end to end; the static runtime's archives; and
  `runtime_import_static` and `runtime_import_static_pie` end to end (a
  static PIE's runtime is the static executable's archives with other crt
  objects, so the archives' rows are its too).

Run it under the 9700X's lock with `taskset -c 2`. With `--library
/usr/lib/libstdc++.so.6 --library /usr/lib/libLLVM.so.23.1 --archive
/usr/lib/libc.a` it measures the larger files the design's "Step 5's phases,
data-parallel" has the numbers for. The default 9700X job runs it after the
tests, pinned to one allowed CPU; like the others, its measurements are
informational.

`./build/compiler benchmark-import --reads N [--library PATH]...
[--archive PATH]...` does nothing but read each library and each archive N
times in a row, 21 times, and prints a line a file: its path, whether it
read, its exports and references (an archive's members and index entries),
and the median run's cycles and instructions a read. It is for
counters and profiles of files too small for one read to time; scale N
to the file (200,000 for a library of an export, 1,000 for
`libstdc++.so.6`, 50 for `libc.a`) so that a hold of the lock stays short.
