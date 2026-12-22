# Foreign string merging

`link-foreign --merge-strings` and `buster-ld --merge-strings` keep each string
literal of the inputs once, as GNU ld, LLD, mold and wild do by default. The
option is off by default; turning it on is the owner's decision in
[#5841](https://github.com/buster14a/buster/issues/5841).
`foreign_literals.c` implements it
([#5898](https://github.com/buster14a/buster/issues/5898); the design is on
[#5846](https://github.com/buster14a/buster/issues/5846)).

## What is merged

The loaded sections of one-byte strings: `SHF_MERGE | SHF_STRINGS` with
`sh_entsize` 1, read-only, whose name starts with a dot, which is what compilers
make for literals. There is a pool for each alignment that such sections have,
and a string is in a pool once. In an aligned pool each string starts at the
alignment, as in LLD's and mold's outputs. No string shares another's end,
which GNU ld does by default and LLD only at `-O2`.

These stay as they are:

- a section that has relocations, or whose last byte isn't a NUL;
- a section aligned past a page;
- a section whose name is a C identifier, as those of a `__start_` and `__stop_`
  group are;
- strings of wider characters and constants
  ([#5899](https://github.com/buster14a/buster/issues/5899)).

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
section's symbol are to the start of a string.

**What a map can't say keeps the section's own bytes**, once more and in their
order, after its pool's strings. Only the symbols and references that need them
point there:

- a symbol whose size passes its string's end, or that is at the section's end;
- a reference through the section's symbol to a place outside the section, or to
  one inside a string where a string starts 4 bytes on. Hand-written assembly
  makes these for `lea .rodata.str1.1+N(%rip)`, whose addend is `N - 4`. LLD,
  mold, wild and GNU ld link a wrong string there.

## How

Each step ends with every lane at a barrier (`foreign_literals_lane`):

1. **Select.** The atoms of `BUSTER_LINK_CLASS_STRINGS`, 64 classes a compare.
2. **Merge.** `foreign_debug_strings_merge` for each pool: its bytes, and a map
   of each section, by which a place in it is found with two reads.
3. **Symbols.** 16 atoms a gather. A symbol in a merged section moves; a
   section's own is marked in a bitset.
4. **References.** 16 targets a gather against that bitset. One through a
   section's symbol gets its new addend.
5. **Debug information.** 8 symbols' meanings a gather against the bitset.
6. **Commit**, on lane 0: a pool's bytes become its first section's atom's, and
   its other sections are empty.

The writer sees an ordinary link, and only its debug relocations know of the
maps (`ExecutableDebugStrings.symbol`). A link without the option does none of
this. The bytes don't depend on the lanes.

## Measurements

On the Ryzen 7 9700X, ms for a whole link, with 95% intervals:

| Input | Lanes | Default | `--merge-strings` adds |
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
buster's: 1,662,507 in the C programs. Default links stayed within 1% of the
ones before the change.

The debug sections share the kernel, and their part of it must not change for
the literals. An alignment in the one-lane function made it 1 to 2% slower for
them, even as a constant 0, so an aligned pool takes the path of several lanes
on one lane too. The record has the
[runs, the two slower builds and the checks](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-literals-5898-2026-12-22).
