# Wavefront 0C redesign: working notes (blind entry)

Isolated research branch for [#4961](https://github.com/buster14a/buster/issues/4961). No issue claim, no pull request.
Pinned base: `main` at `1c4e6c05de1031a2c9f0b822fff075fa416a6d90`. Work in progress; nothing here is a result yet.

- `tools/mkargs.py` writes each corpus's argument list as `src/buster/tools/dev/corpora.h` of the pinned revision defines it.
- `tools/xcold.c` times fresh processes (batch: one process a corpus; each: one process a unit), interleaved ABBA.

Prior evidence read before designing: the published records in `buster-performance` up to 28 December 2026, among them
`wavefront-4961-strict-10x-2026-12-26` and `wavefront-arch-10x-search-2026-12-26`. No other participant's branch was read.
