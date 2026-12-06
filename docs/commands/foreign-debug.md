# foreign-debug

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/foreign_debug.c` describes `link-foreign`'s DWARF from
  the selected objects' debug sections (#395): concatenated by name in input
  order (strings not merged), each contribution a part that the writer reads in
  its input's mapping, with its relocations and what its object's symbols mean
  to them (#4273). The conversion checks the relocations, 8 at a time with a
  one-at-a-time check for the rare ones, and `executable_impl.c`'s writer
  applies them to each chunk of the output as it stages it
  (`executable_debug_apply`): references between debug sections, addresses of
  code and data, lld's tombstones for discarded code. `inflate.c` decompresses
  zlib-compressed sections (RFCs 1950 and 1951;
  serial within a stream, the streams spread over lanes, the Adler-32 64 bytes
  at a time). `test-inflate` checks the decompressor against gzip's streams,
  hand-made errors and every cut and changed byte at `PROT_NONE` pages;
  `test-foreign --cross-check` (`foreign_debug_test.c`) links gcc's and clang's
  `-g` fixtures by both paths and on lanes, against lld with
  `llvm-dwarfdump --verify` and gdb; checks the relocations' check and the
  writer's batches against one relocation at a time, the part whole and cut
  where a chunk boundary would cut it; and links a fixture of 340,000
  relocated fields over nine chunks, some cut by the chunks' boundaries, on 1,
  2, 3 and 8 lanes, by `--scalar` and into a FIFO, into the same bytes, each
  field holding its value.
  The driver's contract ("Debug information") has the details.

Every part's bytes are the input object's own through the final write, or
what the conversion decompressed; the gaps between parts, alignment padding,
are the writer's zeros. Every compressed stream is checked, even one that
contributes zero bytes. An output written in order is the one case in which
the writer copies the parts, before it patches anything in place.
