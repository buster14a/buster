# foreign-debug

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/foreign_debug.c` describes `link-foreign`'s DWARF from
  the selected objects' debug sections (#395): concatenated by name in input
  order, each contribution a part that the writer reads in
  its input's mapping, with its relocations and what its object's symbols mean
  to them (#4273); `.debug_str`'s and `.debug_line_str`'s strings merged
  (`foreign_debug_strings.c`), each distinct one once, with a map a section
  that the writer takes the references through (a link's one such section
  of a name is kept whole). The conversion checks the relocations, 8 at a time
  (an `R_X86_64_NONE` and references into two sections of strings in the batch
  too), a refused one reported one at a time, and `executable_impl.c`'s writer
  applies them to each chunk of the output as it stages it
  (`executable_debug_apply`): references between debug sections, addresses of
  code and data, lld's tombstones for discarded code. `inflate.c` decompresses
  zlib-compressed sections (RFCs 1950 and 1951;
  serial within a stream, the streams spread over lanes, the Adler-32 64 bytes
  at a time; its fast loop goes by a table of steps, each two literals or a
  whole short match taken without a branch on which, #5705), and `zstd_decompress.c` zstd-compressed ones (RFC 8878; the same
  serial shape, its frame checksum verified when present: four Huffman streams are decoded side by side from tables of one or two
  symbols, and a sequence's six bit fields come from one 64-bit word). `test-inflate` checks the decompressor against gzip's streams,
  hand-made errors and every cut and changed byte at `PROT_NONE` pages;
  `test-zstd` checks the zstd decoder against the reference encoder's embedded
  frames (every literals and sequence-table mode, multi-block, checksummed and
  content-size-less frames, skippable frames), every cut of one and every
  changed bit of a checksummed one, matches at every offset from 1 to 70, a stream with a bit left over, and hand-made header errors;
  `--emit-relocs` writes the kept sections' imported relocations back as
  `.rela.*` sections (checked in `foreign_debug_test_emit_relocs`);
  `test-foreign --cross-check` (`foreign_debug_test.c`) links gcc's and clang's
  `-g` fixtures on lanes, against lld with
  `llvm-dwarfdump --verify` and gdb; checks the relocations' check and the
  writer's batches against one relocation at a time, the part whole and cut
  where a chunk boundary would cut it; and links a fixture of 340,000
  relocated fields over nine chunks, some cut by the chunks' boundaries, on 1,
  2, 3 and 8 lanes and into a FIFO, into the same bytes, each
  field holding its value. The strings' merge is checked against its rule a
  string at a time on 1, 2, 3 and 8 lanes, with a table that starts at 64
  slots and grows under the lanes, and on 80,000 strings that differ, twice;
  through `link-foreign` on assembled sections (a string several objects
  have, a place inside one, the section's and a string's own symbol with
  addends, a compressed section, one that isn't to be merged, one alone,
  and the refusals); and, with
  `--cross-check`, against lld's sections: the same sizes and the same
  strings, each once.
  The driver's contract ([Debug information](../foreign-driver.md#debug-information)) has the details.

Every part's bytes are the input object's own through the final write, or
what the conversion decompressed; the gaps between parts, alignment padding,
are the writer's zeros. Every compressed stream is checked, even one that
contributes zero bytes. An output written in order is the one case in which
the writer copies the parts, before it patches anything in place.
