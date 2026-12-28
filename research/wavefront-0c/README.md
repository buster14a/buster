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
