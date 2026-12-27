# Foreign string merging

`link-foreign` and `buster-ld` keep each string literal and each mergeable
constant of the inputs once, as GNU ld, LLD, mold and wild do. It is on by
default, by the owner's decision in
[#5841](https://github.com/buster14a/buster/issues/5841): `--no-merge-strings`
turns it off, `--merge-strings` on again, and the last one counts. A partial
link (`-r`) merges nothing and refuses `--merge-strings`.
`linker/literals.c` implements it
([#5898](https://github.com/buster14a/buster/issues/5898); the design is on
[#5846](https://github.com/buster14a/buster/issues/5846)), with
`linker/literals_constants.c` for the constants and the strings of wider characters
([#5899](https://github.com/buster14a/buster/issues/5899)).

## What is merged

The loaded, read-only sections that are `SHF_MERGE` and whose name starts with a
dot, which is what compilers make for literals and constants:

- strings (`SHF_STRINGS`) of characters of 1, 2 or 4 bytes, `sh_entsize`;
- constants of 2 to 64 bytes, a power of two, `sh_entsize`.

There is a pool for each of these and each alignment that such sections have,
and a string or constant is in a pool once. In an aligned pool each one starts
at the alignment, as in LLD's and mold's outputs. No string shares another's
end, which GNU ld does by default and LLD only at `-O2`.

**A constant keeps its section's alignment,** which may be more than its size:
clang puts a 16-byte object of `_Alignas(64)` in a `.rodata.cst16` that is
aligned to 64. GNU ld doesn't merge such a section. LLD does, and aligns every
constant of the size to the largest alignment that one of the sections has.
buster's own 45 objects have 233 KB of constants, which take 81,132 bytes here
and 122,340 in LLD's output. Without the alignment they would take 51,588.

These stay as they are:

- a section that has relocations, isn't a whole number of entries, or is of
  strings and doesn't end with a zero character;
- a section aligned past a page;
- a section whose name is a C identifier, as those of a `__start_` and `__stop_`
  group are;
- constants and wider strings past the first 32 MB of a pool, whose places the
  maps' 32-bit entries can't say.

A `SECTIONS` script's layout merges by itself, with the option or without
(`executable_script_dedup_strings`), so the option changes nothing there.

## What refers to a string

ELF gives a reference into a section to merge one of two meanings, and both
hold for every kind of relocation:

| Reference | Its string | What changes |
| --- | --- | --- |
| By a symbol of the string's own | the one at the symbol, whatever the addend | the symbol moves |
| Through the section's own symbol | the one at the symbol plus the addend | the addend |
| A debug section's, through the section's symbol | the same | its symbol's meaning, which the writer looks up |

For the second the importer keeps a section symbol's type
(`BUSTER_LINK_SYMBOL_SECTION`). Its addend carries no instruction's bias: in
22,058 objects of GCC, GNU as, rustc and clang, all 132,306 references through a
section's symbol are to the start of a string. To a constant, compilers refer by
its own symbol, or from data by an absolute address.

**What a map can't say keeps the section's own bytes**, once more and in their
order, after its pool's strings. Only the symbols and references that need them
point there:

- a symbol whose size passes its string's or constant's end, or that is at the
  section's end;
- a reference through the section's symbol to a place outside the section, or to
  one inside a string, or in the zeros before an aligned one, where a string
  starts 4 bytes on. Hand-written assembly makes these for
  `lea .rodata.str1.1+N(%rip)`, whose addend is `N - 4`. LLD, mold, wild and
  GNU ld link a wrong string there. One case can't be told from a compiler's
  table of distances to strings, and is taken as one: where another string of
  three letters is just before the one meant;
- a PC-relative reference through the section's symbol to a constant, unless it
  is to the start of one of 16 bytes or more, which any instruction's bias stays
  in.

## How

Each step ends with every lane at a barrier (`foreign_literals_lane`):

1. **Select.** The atoms of `BUSTER_LINK_CLASS_STRINGS`, 64 classes a compare,
   and those of read-only data whose flags have `SHF_MERGE`, 8 a compare.
2. **Merge.** `foreign_debug_strings_merge` for each pool of one-byte strings:
   its bytes, and a map of each section, by which a place in it is found with
   two reads. The other pools together go through `linker/literals_constants.c`'s
   passes, which leave the same: the entries are hashed eight at a time and put
   in a table that keeps each one's first occurrence, the firsts are counted and
   copied, and the maps get their places. The kernel is the debug sections' too
   and has nothing for them (see below).
3. **Symbols.** 16 atoms a gather. A symbol in a merged section moves; a
   section's own is marked in a bitset.
4. **References.** 16 targets a gather against that bitset. One through a
   section's symbol gets its new addend.
5. **Debug information.** 8 symbols' meanings a gather against the bitset.
6. **Commit**, on lane 0: a pool's bytes become its first section's atom's, and
   its other sections are empty.

The writer sees an ordinary link, and only its debug relocations know of the
maps (`ExecutableDebugStrings.symbol`). A link with `--no-merge-strings` does none of
this. The bytes don't depend on the lanes.

## Measurements

On the Ryzen 7 9700X, ms for a whole link, with 95% intervals:

| Input | Lanes | Without | Merging adds |
| --- | --- | ---: | ---: |
| 512 C objects, `-O2` | one | 43.5 | 2.2 [2.1, 2.3] |
|  | default | 17.2 | 1.0 [1.0, 1.1] |
| 512 C objects, `-O2 -g` | one | 67.0 | 2.5 [2.2, 2.8] |
|  | default | 26.4 | 1.0 [0.9, 1.2] |
| buster's 45 objects, static, `-g` | one | 57.2 | 4.5 [3.7, 5.1] |
|  | default | 26.8 | 1.2 [1.1, 1.4] |
| 128 C++ objects, `-O2` | one | 29.2 | 0.2 [0.1, 0.2] |
|  | default | 10.5 | 0.2 [0.1, 0.2] |
| 128 C++ objects, `-O2 -g` | one | 157.6 | 0.3 [−0.8, 1.2] |
|  | default | 53.3 | 0.4 [0.2, 0.6] |

The strings then take what they take in LLD's output, but for 4 bytes and 1 in
buster's: 1,662,507 in the C programs. Links without the option, the default
then, stayed within 1% of the ones before the change.

That was before constants merged. On buster's objects, the only ones of the five
with many, their merge adds 0.38 ms [0.37, 0.39] on one lane and 0.14 ms
[0.13, 0.15] on the default lanes, by `--time`'s `merge-strings`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-constants-5899-2026-12-22)).
On one lane about half of it is the pass itself, and the rest the constants'
symbols, the references and the sections' flags.

The debug sections share the kernel, and their part of it must not change for
the literals. An alignment in the one-lane function made it 1 to 2% slower for
them, even as a constant 0, so an aligned pool takes the path of several lanes
on one lane too. The record has the
[runs, the two slower builds and the checks](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-literals-5898-2026-12-22).
