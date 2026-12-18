# object-writer

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/object_writer.c` is the object writer: an ELF
  relocatable object per unit of the representation (`object_prepare` once per
  link, then `object_build` per object, `object_write_file`, and
  `object_write_units` for a group of lanes). (Its input for the DWARF of a
  unit's functions, `ObjectOptions.debug`, went in #5361 with `debug.c`, the
  one producer.) `object_writer_test.c`
  holds its tests (`main.c` includes it; `./build/compiler
  test-object-writer` runs them). Its benchmark went in #5383.

## Object writer tests

`./build/compiler test-object-writer [--seed N] [--cross-check] [--keep]` checks
`object_writer.c`:

- objects: each unit's object of `test-link`'s seven programs and two shared
  libraries (with 500 workers in the one that takes `--functions`), of a link
  made by hand (gaps between atoms, an atom of no size, weak, hidden and
  protected symbols, pointers into a string pool, a call to and a pointer to a
  local IFUNC, units without atoms between and after the others) and of a link
  without atoms, with and without function sections; that link's
  `object_prepare` pushes no more than a page (its part boundaries are two,
  #1236, not `BUSTER_LANE_MAX_PARTS + 1`, which took `-c`'s scratch arena past
  its base pages into a huge page).
  Each is built twice, the second time over poisoned memory, and must come out
  the same; the test's own ELF reader reads it back and checks the rules every
  object keeps (`ELFOSABI_GNU` exactly when a symbol is an `STT_GNU_IFUNC`, has `STB_GNU_UNIQUE` binding, or
  a section has `SHF_GNU_RETAIN`, as the named sections' descriptors give a
  third of `.data`'s named atoms);
  and it is compared with the representation, from which the test works out
  every section, symbol and relocation again, with its own tables of section
  formats and relocation types. Among them, every local-exec TLS reference
  must be an `R_X86_64_TPOFF32` against its TLS symbol over a zero field, every
  call through the GOT an `R_X86_64_GOTPCRELX`, and every reference to a local
  IFUNC against the IFUNC. Then an arena too small for an object
  (`OBJECT_ERROR_FULL`), an addend past int64 (`OBJECT_ERROR_RANGE`), and links
  with an absolute symbol, referenced and not, which `object_prepare` refuses;
  and linked descriptors (#1447, `ObjectAtomSection.link`: patchable function
  entries' `SHF_LINK_ORDER` sections), a section per link whose `sh_link` is
  its atom's section (`.text`'s, or a function section's), with the malformed
  ones (no link, another unit's atom or a later class's, a link without the
  flag) refused with `OBJECT_ERROR_RANGE`;
- many sections: one unit of 33,000 functions in sections of their own, 66,041
  sections: `e_shnum` and `e_shstrndx` in section 0, and symbols' indices
  through `SHN_XINDEX` and `.symtab_shndx`;
- lanes: every unit's object of a program of 24 units and a 25th without
  atoms written by `object_write_units` with groups of 1, 2, 3 and 8 lanes,
  byte-identical to `object_build`'s; and a group in which a lane has no room
  to start, which writes no object and gives every unit `OBJECT_ERROR_FULL`;
- files: `object_write_file` into a new file, over a larger and a smaller one
  (in place: the same inode, truncated), over one with another hard link (a
  new file with its mode, and the other link keeps the old bytes), also with a
  name of `NAME_MAX` bytes, into `/dev/null`, into a pipe, and into a missing
  directory (an error);
- with `--cross-check`, which needs `readelf`, `llvm-readobj`, `as`,
  `ld.bfd`, `ld.lld`, `mold`, `wild` and `clang` on `PATH`:
  - `readelf -W` and `llvm-readobj` list every object's OS ABI, sections,
    symbols and relocations, which must be what the test's reader read, field
    by field;
  - GNU ld, lld, mold and wild link each program's objects, without errors or
    warnings: the static programs with `-static -e _start`, the ones that
    call libc through `clang` as a PIE, with `-no-pie` and with `-static`, and
    the shared libraries through `clang -shared`, each loaded by a harness that
    `clang` builds, which calls its `buster_library_main` with `main`'s
    arguments (`dlopen` and `dlsym`). The executable (or the harness) must
    exit with status 0 having printed what the program's model predicts. wild links only the programs without `SIZE32` and `SIZE64`, which
    wild 0.10 refuses, and among them one of 33,000 functions past
    `SHN_LORESERVE` sections. The same linkers link, the same three ways, a
    program whose `main` calls a local IFUNC directly and through a pointer,
    which must exit with status 42, 21 from each call (calling the resolver
    itself would return its implementation's address);
  - GNU as assembles each unit as `test-link --print-assembly` writes it, and
    its object must match the writer's: the same sections and bytes, symbols
    and relocations. They may differ where GNU as does: it orders sections as
    the source names them and places them in the file its own way, keeps an
    empty `.text`, `.data` and `.bss`, adds a `.note.gnu.property` where
    binutils is built to (as on the 9700X), writes no `.comment` or
    `STT_FILE`, keeps only the unnamed symbols relocations into `SHF_MERGE`
    sections need, and for a `.reloc` against a named local symbol keeps the
    symbol where the writer, like GNU as for an instruction, names the
    section's. So a relocation's target is compared by where it points, but
    its form must be the same for the GOT, TLS and size types and into
    `SHF_MERGE` sections.

The objects and programs go in a new directory under `$TMPDIR` (or `/tmp`),
removed at the end unless `--keep`. `--seed N` changes the programs. On the
9700X (binutils 2.47, LLVM 23.1.1, mold 3.0.0, wild 0.10.0 and GCC 16.2.1)
the checks take about 0.04 s, and 3.7 s with `--cross-check`.

