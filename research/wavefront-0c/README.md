# Wavefront 0C redesign: working notes (blind entry)

Isolated research branch for [#4961](https://github.com/buster14a/buster/issues/4961). No issue claim, no pull request.
Pinned base: `main` at `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`. Work in progress; nothing here is a result yet.

Prior evidence read before designing: the published records in `buster-performance` up to 28 December 2026, among them
`wavefront-4961-strict-10x-2026-12-26` and `wavefront-arch-10x-search-2026-12-26`. No other participant's branch was read.

## Tools

- `tools/mkargs.py` writes each corpus's argument list as `src/buster/tools/dev/corpora.h` of the pinned revision defines it.
- `tools/xcold.c` times fresh processes (batch: one process a corpus; each: one process a unit), interleaved ABBA.
- `tools/pmu/` is a software PMU for hosts without counters, a Pin tool: exact instructions, branches, loads and stores by block, and
  modelled mispredicts (TAGE), L1I, L1D and L2 misses. `tools/spmu.py` runs it and compares two builds by function. On `sqlite3.c` it
  reads 105.44 M instructions and 572 K mispredicts where the 9700X's counters read 105.13 M and 649 K.
- `tools/classify.py` groups functions by role. `tools/oracle_bodies.py` makes the source tree of the first bound below.

## Bounds measured so far

- **Function bodies that nothing uses.** `radbin_main.c` defines 6,867 functions and uses 606; 39% of its tokens are bodies that are read,
  named, expanded, stored and dropped (`lnk.c` 32%, `raddbg_main.c` 10%). Yet the oracle that blanks exactly those bodies in the text saves
  5.5% of `radbin_main.c`'s instructions, 4.4% of `lnk.c`'s and 2.1% of `raddbg_main.c`'s: such a token costs 22 instructions, not
  the average 130. Skipping them in the source is worth having and is no leap.
- **No uniform overhead.** By instruction class, pushes and pops are 5-7% of all instructions, stack loads 5-6%, stack stores 3-4%,
  register moves about 10% and loads of engine pointers 1.0-1.7%. Nothing there is one thing to remove.
- **Headers that a unit doesn't use are the largest class.** Counting what a unit's own text names, transitively:

  | corpus | header items needed | header macros needed |
  |---|---:|---:|
  | c-testsuite (220 units) | 143 of 12,873 | 8 of 18,109 |
  | Lua (33) | 2,807 of 18,893 | 2,649 of 37,562 |
  | musl (1,336) | 11,078 of 294,066 | 8,740 of 933,411 |

  `tools/oracle_env.py` leaves each unit's own text alone and reduces its headers to what that text names. The objects disassemble the
  same (c-testsuite 220 of 220, Lua 29 of 33, musl 1,275 of 1,336; the others are left out of the numbers). It is the ceiling for any
  design that avoids work on unused declarations and macros:

  | corpus | batch: instructions | batch: time | one process a unit: time |
  |---|---:|---:|---:|
  | c-testsuite | 22.16 -> 13.20 M | 1.35-1.75x | 1.73x |
  | Lua, 29 units | 64.04 -> 36.24 M | 1.90x | 2.15x |
  | musl, 1,275 units | 264.7 -> 140.3 M | 2.0x | 2.2x |
  | sqlite3.c | 105.44 -> 95.17 M | about 1.15x | the same |
  | radbin | 129.26 -> 98.29 M | not timed | the same |
  | lnk | 161.44 -> 129.88 M | not timed | the same |

## The design being built

A header is read once with all its diagnostics, as now. After that its declarations and macros stay in the process as entities, and a later
unit only switches the header on. Before a unit's own tokens are lowered, a vector scan finds the header declarations that they name; those,
and what those name in turn, are inserted in their original order in front of the unit's text. The rest is never copied, structured, typed or
bound. The token stream that is lowered equals today's minus declarations that nothing names, so objects stay byte for byte the same, and
the first full reading keeps every diagnostic that `main` gives.

Rejected: one shared environment of lowered bindings for all units with a visibility test on each lookup. It is cheaper still, but a later
header can complete a struct or merge a redeclaration, and that would leak between units.
