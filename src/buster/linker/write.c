// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The direct path's executables: a link (link.c) laid out, patched and written as an executable, in one call that every
// lane of a group makes (docs/object-writer-and-linker.md, "The direct path (no -c)", "Layout", "Patching and writing",
// "The first executables", "The dynamic PIE", "The static executable with libc" and "The static PIE"). Since #5001 its
// links are the foreign objects' (linker/convert.c fills ExecutableDynamic and ExecutableRuntime from the inputs); the
// direct path's binding (bind.c) and inputs (dynamic.c) that the kinds below name were retired with it. It writes six
// kinds:
//   - a static executable at a fixed address, without libc, crt objects or dynamic sections (step 4 of the plan): the
//     program's _start makes its system calls;
//   - the same with the C runtime (step 6), from a link that binding joined to the static runtime (crt1.o, libc.a's
//     members and the rest of the driver's group), with what ExecutableRuntime holds (dynamic.c's
//     dynamic_static_inputs): crt1.o's ABI note and the link's __tls_get_addr. Its IFUNCs' GOT slots and stubs get
//     IRELATIVE relocations in .rela.iplt, which libc.a's startup applies, and an IFUNC that a fixup reaches other than
//     through the GOT gets a stub in .iplt that stands for its address everywhere; its general- and local-dynamic TLS
//     accesses relax to local-exec (executable_relax_tls); its init and fini arrays' prioritized atoms go first, by
//     priority (executable_place_prioritized); and the linker defines the names libc.a's startup looks for besides
//     (executable_linker_names);
//   - a dynamic PIE against glibc (step 5), from a link that binding (bind.c) joined to the C runtime, with what
//     ExecutableDynamic holds (dynamic.c fills it): the program interpreter, libc.so.6 and its versions, Scrt1.o's ABI
//     note, DT_INIT's and DT_FINI's functions and the definitions to export; and the IFUNCs it defines (a foreign
//     link's, #394) get the static runtime's stubs, numbered before its imports', and IRELATIVE relocations, last in
//     .rela.dyn, as lld's .iplt entries have them (ExecutableShared.ifuncs); and its general- and local-dynamic TLS
//     accesses (libgcc.a's generic-morestack.o's, which split-stack code joins: #515) relax without their calls of the
//     loader's __tls_get_addr (ExecutableDynamic.tls_get_addr), to local-exec for its own thread-locals and, for an
//     imported one, to initial-exec through its GOT slot, which a TPOFF64 relocation fills, as GNU ld and lld relax
//     them (executable_relax_tls), while a call of __tls_get_addr that no access makes reaches it through its stub or
//     its slot, as any import's does;
//   - a static PIE (step 6), from a link that binding joined to the static PIE's runtime (rcrt1.o, crtbeginS.o and
//     crtendS.o with the static executable's archives), with both: an ExecutableDynamic without an interpreter, a
//     library, versions or exports, and the static executable's ExecutableRuntime (dynamic.c's
//     dynamic_static_pie_inputs). It is a PIE without dynamic symbols, which libc.a's startup relocates (its
//     _dl_relocate_static_pie applies .relr.dyn and .rela.dyn, its IFUNCs' IRELATIVE relocations last), with the static
//     executable's IFUNC stubs and TLS relaxation; and it needs its loads and calls through the GOT of the image's
//     symbols relaxed, as every kind has them (executable_relax_got), since rcrt1.o's _start calls through a slot before
//     the startup has relocated it;
//   - a shared library (step 6), with preemptible exports, initial-exec TLS slots, a distinct two-word TLSGD GOT
//     pair per referenced symbol and one TLSLD module pair. The loader fills DTPMOD64 module IDs and, for preemptible
//     TLSGD targets, DTPOFF64 offsets; a local TLSGD offset and a TLSLD access's DTPOFF32 are module-relative;
//   - a position-dependent dynamic executable (-no-pie, #1503: ExecutableDynamic.position_dependent): a dynamic PIE's
//     dynamic metadata in an ET_EXEC at BUSTER_EXECUTABLE_BASE, whose own symbols' addresses need no relocation.
// The linker defines __init_array_start, __init_array_end, __fini_array_start, __fini_array_end and
// _GLOBAL_OFFSET_TABLE_ for all six, and _DYNAMIC for the dynamic images.
//
// The image, at BUSTER_EXECUTABLE_BASE (or a PIE's at 0, which the loader places), is lld's: four PT_LOAD segments in
// lld's order, each from the next page at its file offset's place in a page. File offsets equal virtual offsets from
// the image base (4 KB-congruent), with zero-filled gaps between loads so consumers recover one mapping base:
//   - R: the ELF header and program headers (which a program finds through AT_PHDR), a PIE's .interp, .note.ABI-tag
//     (with the C runtime), .note.gnu.build-id, a PIE's .dynsym, .gnu.version, .gnu.version_r, .gnu.hash, .dynstr,
//     .rela.dyn and .relr.dyn, a static executable's .rela.iplt (with the C runtime), .rodata (RODATA atoms, then
//     STRINGS atoms), .eh_frame_hdr and .eh_frame;
//   - RX: .text, .init and .fini (with the C runtime), and a PIE's stubs, .plt.got, or a static executable's, .iplt;
//   - RW, RELRO: .tdata and .tbss (the TLS image, PT_TLS), .init_array, .fini_array, .data.rel.ro, a PIE's .dynamic,
//     and .got, its memory size running to its page's end so that PT_GNU_RELRO covers it all;
//   - RW: .data and .bss.
// Then the section headers' string table and the section headers, which no segment loads. Within a section, atoms are
// ordered by alignment, largest first, and by id within an alignment, so that each one's offset is a prefix sum of the
// sizes before it with no padding: a data atom's size is padded to a multiple of its alignment, and a function's to 16
// bytes with int3 (functions are at least 16-byte aligned). The atoms of INIT_ARRAY and FINI_ARRAY, whose order the
// program runs, keep id order, but for the prioritized ones (link->priorities), which go first, by priority: they must
// be whole 8-byte entries, aligned to at most 8. So do the .eh_frame atoms and, with the C runtime, the .init and .fini
// atoms, the fragments of one piece each, which must land on their alignment where the one before ends (on 4 bytes for
// .eh_frame's records). Atoms aligned past a page aren't supported yet. The GOT has a slot for each target of CALL_GOT,
// LOAD_GOT, GOTPCREL and GOTTPOFF that a fixup reads unrelaxed, and of a CALL to a PIE's dynamic symbol (its stub reads
// the slot), numbered from 1 in symbol order (slot 0 stays zero, so that got_slot 0 means none), then one per stub of
// the static runtime's: the target's address, its TLS offset for a TLS symbol, 0 for a dynamic symbol, which the loader
// fills, and for an IFUNC its stub's address, or 0 without one, which its IRELATIVE relocation fills. An IFUNC whose
// stub only calls reach has no slot of its own: its loads through the GOT read its stub's, as lld's read its .got.plt
// entry. Every executable relaxes its CALL_GOT and LOAD_GOT fixups with the addend -4 to the image's symbols but
// IFUNCs (executable_relaxes), as GNU ld and lld relax them in an executable, and their targets need no slot from
// them; and the static runtime's and a dynamic PIE's general- and local-dynamic TLS accesses, which call
// __tls_get_addr, whose consumed TLS calls need no slot or stub even when an input defines the function.
// On the direct path the code generator binds before it selects instructions, so the program's code reaches its own
// symbols directly: the relaxation takes the C runtime's loads and calls, and the generated programs'.
//
// A static executable needs no dynamic relocations but its IFUNCs' IRELATIVE ones, which libc.a's startup applies
// between __rela_iplt_start and __rela_iplt_end. A PIE's come from each target's relocation class
// (executable_relocation_class): RELATIVE for the image's symbols, to whose addresses the loader adds the load
// address; SYMBOLIC for the dynamic symbols (an import, or a weak reference to nothing with default visibility, which a
// library may define), .dynsym's undefined entries, which a static PIE has none of; NONE for a TLS symbol's offset, a
// weak reference to nothing that isn't dynamic and an absolute symbol's value. A GOT slot gets a RELATIVE relocation, or
// GLOB_DAT (TPOFF64 for a TLS import), or a static PIE's IFUNC's without a stub an IRELATIVE one; an ABS64 field of an
// atom the loader writes (TDATA, the init and fini arrays, DATA_RELRO and DATA), a RELATIVE relocation, or R_X86_64_64
// with the fixup's addend. With RELR (libc.so.6 defining GLIBC_ABI_DT_RELR, which the executable then needs, or a static
// PIE's libc.a relocating it with DT_RELR), the RELATIVE ones at even addresses are .relr.dyn's: each atom's encoded from
// its first, so that their words don't depend on the layout, and the GOT's a word of marks at a time. The others are
// .rela.dyn's, RELATIVE ones first, and a static PIE's IRELATIVE ones last. A CALL to a dynamic symbol goes to its stub
// in .plt.got (jmp [rip + slot], GNU ld's form). Refused (EXECUTABLE_ERROR_RELOCATION): an
// ABS64 that needs a relocation outside the atoms the loader writes (a text relocation), an ABS32 or ABS32S that needs
// one, and a fixup of another kind to a dynamic symbol, as lld refuses them; a PC32 or PC64 to address 0 (a weak
// reference to nothing that isn't dynamic), which no field measured from where the image loads reaches (GNU ld refuses
// that PC32 in code and read-only data; a PC32 in writable data and a PC64 anywhere, it and lld write off by the load
// address); and a CALL, PC32 or PC64 to an absolute symbol, for the same reason, as GNU ld and lld refuse them.
//
// A PIE's passes are data-parallel and vectorized (the exact twins that ExecutableOptions.exact selected, scalar, went
// with #2924): the symbols' classes as bitsets, 64 symbols at a time (executable_mark_symbols); the
// fixups' targets tested 16 at a time against a filter of the symbols outside the image in two registers
// (executable_filter_test), whose few hits the exact check tells apart; the atoms the loader writes found 64 at a time
// (executable_written_atoms), and a dense atom's RELR words from its fixup count alone (executable_atom_is_dense); and
// the GOT's slots by class and their RELR words from the bitsets (executable_slots_of_class, executable_got_relr). So
// are both kinds' passes over atoms and symbols: the count's and the placement's blocks of 16 atoms
// (executable_atom_block), their classes looked up in tables in a register, whose padded sizes a run of one bucket
// sums and scans in vectors and any other block adds lane by lane; and the symbols' references 16 at a time
// (executable_resolve), from gathers of their atoms' classes and addresses. And a static executable's with the C
// runtime: its IFUNCs as a bitset, 64 symbols' types at a time (and the atoms of those that have the type, 16 at a
// time), and a filter of them by two hashes that the count tests the fixups' targets against 16 at a time
// (executable_mark_ifuncs and executable_mark_ifunc_target), which in a static PIE has the symbols outside the image
// too, so that one test of each target serves both, and whose hits that aren't calls make the stubs stand for their
// IFUNCs' addresses; the IFUNCs' slots that IRELATIVE relocations fill, and those whose loads through the GOT read their
// stubs' slots, from the bitsets (executable_ifunc_slots and executable_reduce_got); and the TLS accesses and the calls
// of __tls_get_addr, counted by compares of 64 kinds and 16 targets at a time. Every executable's loads and calls
// through the GOT that may relax are found by compares of 64 kinds and addends, marked in a bitset of candidates whose
// relaxable symbols (the RELATIVE ones but the IFUNCs: executable_mark_symbols's for a PIE, executable_mark_relaxable's
// for a static executable, 64 symbols at a time) the reduction leaves out of the GOT 64 at a time (executable_unrelaxed),
// and relaxed one at a time in the patch's path for the other kinds. A TLS access's relaxation goes one access at a time
// in the patch's path for the kinds other than CALL and PC32, and lane 0 places the prioritized array atoms by a radix
// sort: both are few (docs/object-writer-and-linker.md, "The static executable with libc", has their costs).
//
// The columns it writes are the linker's: atoms' address (an image offset, the address less the base) and symbols'
// reference, got_slot and, in a PIE, dynamic_index (a dynamic symbol's or an export's .dynsym index, 0 for the others).
// A symbol's reference is its image offset, or a TLS symbol's offset from the thread pointer (variant II: from the end
// of the TLS block, which is the TLS segment's memory size rounded up to its alignment, since the segment starts on a
// multiple of its alignment), or for a weak symbol defined nowhere the image offset of address 0, or 0 if the symbol is
// thread-local, as GNU ld resolves one; in a PIE, a dynamic symbol's is its stub's image offset, or address 0's; and
// with the C runtime, an IFUNC's with a stub is its stub's image offset (an IFUNC is one with a resolver: a weak one
// defined nowhere is address 0, as any other is), and an undefined static __tls_get_addr's 0, the relaxation
// consuming its calls; and an absolute symbol's is its value less the base (one farther than int32 from the base is
// refused). Every fixup's field is patched in place, in its atom's bytes.
//
// Patching and writing go a chunk at a time (BUSTER_EXECUTABLE_CHUNK_BYTES, about 256 KB, a quarter of Zen 5's L2), in
// chunks that never split a field or a TLS access's sequence (executable_fixup_extent): boundary k is at k chunks'
// bytes, unless an atom of at most a chunk holds it, which then ends there, or a larger atom's field or sequence does,
// which then ends there. The boundaries depend on the layout alone, not
// on the lanes. For each chunk, a lane patches the fields in it (executable_patch_pc32 an atom's whose fixups are all
// CALL and PC32, executable_patch_mixed another's, each fixup by its kind), hashes it while it is in L2 and writes it
// from there with pwritev. Every lane writes the chunks it patches: the writes take turns at the file's lock in the
// kernel, but each lane's overlaps the others' patching (docs/object-writer-and-linker.md, "Patching and writing", has
// what one lane writing them all costs instead). With ExecutableOptions.stage (link-foreign's, whose atoms' bytes are
// mapped from its input files), a lane copies the chunk into its scratch and patches, hashes and writes the copy, so that
// no page of an input is copied on a write to it (executable_stage_chunk); and a producer's debug sections
// (ExecutableOptions.debug_sections) are parts of such bytes whose relocations are applied to the staged chunk
// (executable_debug_apply), so that no copy of them is built before the write. The build ID is a tree of the chunks' hashes:
// the hash of the chunks' hashes in chunk order, so that the lanes need nothing from each other to compute it and it
// doesn't depend on how many there are. Its note is hashed as zeros and written last.
//
// The file: overwritten in place (O_RDWR) when it exists as a regular file with one link that no process is running,
// then truncated to its size if that changed and given its mode; otherwise created, or written beside it and renamed
// over it (ETXTBSY: a process runs it; a file with other links, or a symbolic link). Never O_TRUNC, and closed before
// returning, since execve fails with ETXTBSY on a file open for writing. A link that fails after opening it removes it.
//
// Lanes: executable_write is one phase function, and every lane of the calling thread's group calls it with the same
// arguments (lane.c; one lane is the default). The atoms, fixups, symbols and GOT words are split once per lane
// (lane_range: each loop is a few nanoseconds per item), with count, place and fill by lane, and so are a PIE's words
// of the symbols' bitsets and its pieces of written atoms; the chunks are cut into parts by bytes and taken from the
// counter (lane_parts_by_cost and lane_take). Lane 0 writes the headers and a PIE's .dynamic, exports and .gnu.hash,
// places the prioritized array atoms and copies the ABI note with the C runtime, opens the output for every lane, and
// writes the build ID and closes it. The output is byte-identical for every lane count.
//
// main.c includes this file after the base and link.c, and its String8. executable_write takes
// BUSTER_LINKER_ENTRY rather than static: main.c's units emit it in DYNAMIC alone. This file keeps the shared API,
// hash, unwind reader and debug helpers; linker/write_impl.c keeps the writer's private implementation. DYNAMIC and
// the EXECUTABLE test owner include those bodies, as do standalone consumers and main.c's complete driver.
// The implementation's layout is:
//   - API: the base, the chunks, ExecutableSection, ExecutableError, ExecutableWrite, ExecutablePhase,
//     ExecutableDynamic, ExecutableRuntime, ExecutableOptions, ExecutableResult and executable_write's prototype.
//   - The chunk hash: ExecutableHash, executable_hash_begin, executable_hash_bytes and executable_hash_end.
//   - Patching: ExecutablePatch, executable_patch_pc32, the TLS relaxation (executable_relax_tls),
//     executable_patch_other, executable_patch_mixed and executable_patch_range.
//   - The file: executable_write_all, executable_open and executable_close.
//   - Layout: the buckets (executable_bucket), the classes' tables (executable_class_flags), the blocks of atoms
//     (executable_atom_block, executable_atom_lanes), ExecutableLayout and executable_lay_out.
//   - Headers: executable_write_headers.
//   - Chunks: executable_chunk_boundary, executable_patch_chunk and executable_chunk_runs.
//   - Writing: ExecutableShared; the relocation classes (executable_relocation_class), the filter (ExecutableFilter)
//     and a PIE's symbols (executable_mark_symbols); a static executable's IFUNCs (executable_mark_ifuncs);
//     executable_count and executable_reduce_got; RELR (ExecutableRelr) and executable_classify;
//     executable_check_relocations; .dynamic and the totals (executable_dynamic_totals); executable_place,
//     executable_place_prioritized and executable_resolve; the relocations (executable_irelative_relocations,
//     executable_dynamic_relocations and executable_relr_relocations) and executable_dynamic_sections;
//     executable_chunks and executable_write.

#include <buster/linker/write.h>
#include <buster/linker/write_internal.h>
#include <buster/base.h>
#include <buster/isa.h>
#include <string.h>
#include <sys/mman.h>

#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif

const uint64_t executable_hash_constants[48] __attribute__((aligned(64))) = {
    0xe220a8397b1dcdafull, 0x6e789e6aa1b965f4ull, 0x06c45d188009454full, 0xf88bb8a8724c81ecull,
    0x1b39896a51a8749bull, 0x53cb9f0c747ea2eaull, 0x2c829abe1f4532e1ull, 0xc584133ac916ab3cull,
    0x3ee5789041c98ac3ull, 0xf3b8488c368cb0a6ull, 0x657eecdd3cb13d09ull, 0xc2d326e0055bdef6ull,
    0x8621a03fe0bbdb7bull, 0x8e1f7555983aa92full, 0xb54e0f1600cc4d19ull, 0x84bb3f97971d80abull,
    0x7d29825c75521255ull, 0xc3cf17102b7f7f86ull, 0x3466e9a083914f64ull, 0xd81a8d2b5a4485acull,
    0xdb01602b100b9ed7ull, 0xa9038a921825f10dull, 0xedf5f1d90dca2f6aull, 0x54496ad67bd2634cull,
    0xdd7c01d4f5407269ull, 0x935e82f1db4c4f7bull, 0x69b82ebc92233300ull, 0x40d29eb57de1d510ull,
    0xa2f09dabb45c6316ull, 0xee521d7a0f4d3872ull, 0xf16952ee72f3454full, 0x377d35dea8e40225ull,
    0x0c7de8064963bab0ull, 0x05582d37111ac529ull, 0xd254741f599dc6f7ull, 0x69630f7593d108c3ull,
    0x417ef96181daa383ull, 0x3c3c41a3b43343a1ull, 0x6e19905dcbe531dfull, 0x4fa9fa7324851729ull,
    0x84eb4454a792922aull, 0x134f7096918175ceull, 0x07dc930b302278a8ull, 0x12c015a97019e937ull,
    0xcc06c31652ebf438ull, 0xecee65630a691e37ull, 0x3e84ecb1763e79adull, 0x690ed476743aae49ull,
};

__m512i executable_hash_key(void)
{
    return _mm512_load_si512(executable_hash_constants + 32);
}

__m512i executable_hash_round(__m512i accumulator, __m512i block, __m512i key)
{
    return _mm512_aesenc_epi128(_mm512_aesenc_epi128(accumulator, block), key);
}

// Whole strides of 8 blocks from `bytes`, the first going to accumulator 0: the stream is at a stride's start. The
// accumulators stay in registers.
void executable_hash_strides(ExecutableHash* hash, const uint8_t* bytes, uint64_t strides)
{
    const __m512i key = executable_hash_key();
    __m512i a0 = hash->accumulators[0];
    __m512i a1 = hash->accumulators[1];
    __m512i a2 = hash->accumulators[2];
    __m512i a3 = hash->accumulators[3];
    __m512i a4 = hash->accumulators[4];
    __m512i a5 = hash->accumulators[5];
    __m512i a6 = hash->accumulators[6];
    __m512i a7 = hash->accumulators[7];
    // Clang unrolls this loop four times otherwise, which on the 9700X hashes 256 KB in L2 at 176 GB/s rather than 257.
#pragma clang loop unroll(disable)
    for (uint64_t i = 0; i < strides; i += 1)
    {
        const uint8_t* stride = bytes + i * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        a0 = executable_hash_round(a0, _mm512_loadu_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a1 = executable_hash_round(a1, _mm512_loadu_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a2 = executable_hash_round(a2, _mm512_loadu_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a3 = executable_hash_round(a3, _mm512_loadu_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a4 = executable_hash_round(a4, _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a5 = executable_hash_round(a5, _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a6 = executable_hash_round(a6, _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
        a7 = executable_hash_round(a7, _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), key);
    }
    hash->accumulators[0] = a0;
    hash->accumulators[1] = a1;
    hash->accumulators[2] = a2;
    hash->accumulators[3] = a3;
    hash->accumulators[4] = a4;
    hash->accumulators[5] = a5;
    hash->accumulators[6] = a6;
    hash->accumulators[7] = a7;
}

// Block number `block` of the stream, whole, from `bytes`.
void executable_hash_block(ExecutableHash* hash, const uint8_t* bytes, uint64_t block)
{
    const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
    hash->accumulators[i] = executable_hash_round(hash->accumulators[i], _mm512_loadu_si512(bytes), executable_hash_key());
}

// Hashes and non-temporally streams `length` bytes from `src` to `dest` in one pass, handling arbitrary `dest` alignment
// and partial-block `hash->carry` mismatches via VBMI permute.
void executable_hash_stream_unaligned(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    const uint64_t head = (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - ((uint64_t)(uintptr_t)dest & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1))) &
                          (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1);
    if (length < head + BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        if (length != 0)
        {
            executable_hash_bytes(hash, src, length);
            if (length <= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
            {
                const __mmask64 mask = _bzhi_u64(~0ull, (uint32_t)length);
                _mm512_mask_storeu_epi8(dest, mask, _mm512_maskz_loadu_epi8(mask, src));
            }
            else
            {
                memcpy(dest, src, length);
            }
        }
    }
    else
    {
        if (head != 0)
        {
            executable_hash_bytes(hash, src, head);
            const __mmask64 mask = _bzhi_u64(~0ull, (uint32_t)head);
            _mm512_mask_storeu_epi8(dest, mask, _mm512_maskz_loadu_epi8(mask, src));
            dest += head;
            src += head;
            length -= head;
        }
        const __m512i key = executable_hash_key();
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        uint64_t used = 0;
        uint64_t block = hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried == 0)
        {
            while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
            {
                const __m512i v = _mm512_loadu_si512(src + used);
                const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
                hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
                _mm512_stream_si512((void*)(dest + used), v);
                used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
                block += 1;
            }
            __m512i a0 = hash->accumulators[0];
            __m512i a1 = hash->accumulators[1];
            __m512i a2 = hash->accumulators[2];
            __m512i a3 = hash->accumulators[3];
            __m512i a4 = hash->accumulators[4];
            __m512i a5 = hash->accumulators[5];
            __m512i a6 = hash->accumulators[6];
            __m512i a7 = hash->accumulators[7];
            const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
            for (uint64_t s = 0; s < strides; s += 1)
            {
                const uint8_t* stride = src + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
                uint8_t* out = dest + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
                const __m512i b0 = _mm512_loadu_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b1 = _mm512_loadu_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b2 = _mm512_loadu_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b3 = _mm512_loadu_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b4 = _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b5 = _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b6 = _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b7 = _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                a0 = executable_hash_round(a0, b0, key);
                a1 = executable_hash_round(a1, b1, key);
                a2 = executable_hash_round(a2, b2, key);
                a3 = executable_hash_round(a3, b3, key);
                a4 = executable_hash_round(a4, b4, key);
                a5 = executable_hash_round(a5, b5, key);
                a6 = executable_hash_round(a6, b6, key);
                a7 = executable_hash_round(a7, b7, key);
                _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
                _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
                _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
                _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
                _mm512_stream_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
                _mm512_stream_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
                _mm512_stream_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
                _mm512_stream_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
            }
            hash->accumulators[0] = a0;
            hash->accumulators[1] = a1;
            hash->accumulators[2] = a2;
            hash->accumulators[3] = a3;
            hash->accumulators[4] = a4;
            hash->accumulators[5] = a5;
            hash->accumulators[6] = a6;
            hash->accumulators[7] = a7;
            used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            block += strides * BUSTER_EXECUTABLE_HASH_LANES;
            while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
            {
                const __m512i v = _mm512_loadu_si512(src + used);
                const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
                hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
                _mm512_stream_si512((void*)(dest + used), v);
                used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
                block += 1;
            }
            const uint64_t tail = length - used;
            if (tail != 0)
            {
                memcpy(hash->carry, src + used, tail);
                const __mmask64 mask = _bzhi_u64(~0ull, (uint32_t)tail);
                _mm512_mask_storeu_epi8(dest + used, mask, _mm512_maskz_loadu_epi8(mask, src + used));
            }
            hash->length += length;
        }
        else
        {
            uint8_t init_prev[BUSTER_EXECUTABLE_HASH_BLOCK_BYTES] = { 0 };
            const uint64_t shift = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            memcpy(init_prev + shift, hash->carry, carried);
            __m512i prev = _mm512_loadu_si512(init_prev);
            const __m512i iota = _mm512_set_epi8(63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32,
                                                 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
            const __m512i perm = _mm512_add_epi8(iota, _mm512_set1_epi8((char)shift));
            while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
            {
                const __m512i b = _mm512_loadu_si512(src + used);
                const __m512i h = _mm512_permutex2var_epi8(prev, perm, b);
                prev = b;
                const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
                hash->accumulators[i] = executable_hash_round(hash->accumulators[i], h, key);
                _mm512_stream_si512((void*)(dest + used), b);
                used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
                block += 1;
            }
            __m512i a0 = hash->accumulators[0];
            __m512i a1 = hash->accumulators[1];
            __m512i a2 = hash->accumulators[2];
            __m512i a3 = hash->accumulators[3];
            __m512i a4 = hash->accumulators[4];
            __m512i a5 = hash->accumulators[5];
            __m512i a6 = hash->accumulators[6];
            __m512i a7 = hash->accumulators[7];
            const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
            for (uint64_t s = 0; s < strides; s += 1)
            {
                const uint8_t* stride = src + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
                uint8_t* out = dest + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
                const __m512i b0 = _mm512_loadu_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b1 = _mm512_loadu_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b2 = _mm512_loadu_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b3 = _mm512_loadu_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b4 = _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b5 = _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b6 = _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i b7 = _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
                const __m512i h0 = _mm512_permutex2var_epi8(prev, perm, b0);
                const __m512i h1 = _mm512_permutex2var_epi8(b0, perm, b1);
                const __m512i h2 = _mm512_permutex2var_epi8(b1, perm, b2);
                const __m512i h3 = _mm512_permutex2var_epi8(b2, perm, b3);
                const __m512i h4 = _mm512_permutex2var_epi8(b3, perm, b4);
                const __m512i h5 = _mm512_permutex2var_epi8(b4, perm, b5);
                const __m512i h6 = _mm512_permutex2var_epi8(b5, perm, b6);
                const __m512i h7 = _mm512_permutex2var_epi8(b6, perm, b7);
                prev = b7;
                a0 = executable_hash_round(a0, h0, key);
                a1 = executable_hash_round(a1, h1, key);
                a2 = executable_hash_round(a2, h2, key);
                a3 = executable_hash_round(a3, h3, key);
                a4 = executable_hash_round(a4, h4, key);
                a5 = executable_hash_round(a5, h5, key);
                a6 = executable_hash_round(a6, h6, key);
                a7 = executable_hash_round(a7, h7, key);
                _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
                _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
                _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
                _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
                _mm512_stream_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
                _mm512_stream_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
                _mm512_stream_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
                _mm512_stream_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
            }
            hash->accumulators[0] = a0;
            hash->accumulators[1] = a1;
            hash->accumulators[2] = a2;
            hash->accumulators[3] = a3;
            hash->accumulators[4] = a4;
            hash->accumulators[5] = a5;
            hash->accumulators[6] = a6;
            hash->accumulators[7] = a7;
            used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            block += strides * BUSTER_EXECUTABLE_HASH_LANES;
            while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
            {
                const __m512i b = _mm512_loadu_si512(src + used);
                const __m512i h = _mm512_permutex2var_epi8(prev, perm, b);
                prev = b;
                const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
                hash->accumulators[i] = executable_hash_round(hash->accumulators[i], h, key);
                _mm512_stream_si512((void*)(dest + used), b);
                used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
                block += 1;
            }
            uint8_t last_buf[BUSTER_EXECUTABLE_HASH_BLOCK_BYTES];
            _mm512_storeu_si512(last_buf, prev);
            memcpy(hash->carry, last_buf + shift, carried);
            hash->length += used;
            const uint64_t tail = length - used;
            if (tail != 0)
            {
                executable_hash_bytes(hash, src + used, tail);
                const __mmask64 mask = _bzhi_u64(~0ull, (uint32_t)tail);
                _mm512_mask_storeu_epi8(dest + used, mask, _mm512_maskz_loadu_epi8(mask, src + used));
            }
        }
    }
}

void executable_sha1_block(uint32_t* state, const uint8_t* block)
{
    uint32_t words[80];
    for (uint32_t i = 0; i < 16; i += 1)
    {
        words[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16) | ((uint32_t)block[4 * i + 2] << 8) | block[4 * i + 3];
    }
    for (uint32_t i = 16; i < 80; i += 1)
    {
        const uint32_t joined = words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16];
        words[i] = (joined << 1) | (joined >> 31);
    }
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    for (uint32_t i = 0; i < 80; i += 1)
    {
        const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
        const uint32_t k = i < 20 ? 0x5a827999u : i < 40 ? 0x6ed9eba1u : i < 60 ? 0x8f1bbcdcu : 0xca62c1d6u;
        const uint32_t rotated = (a << 5) | (a >> 27);
        const uint32_t next = rotated + f + e + k + words[i];
        e = d;
        d = c;
        c = (b << 30) | (b >> 2);
        b = a;
        a = next;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static const uint32_t executable_md5_round[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u,
    0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u,
    0xd8a1e681u, 0xe7d3fbc8u, 0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u,
    0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u,
    0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u, 0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du,
    0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
};

static const uint8_t executable_md5_shift[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

void executable_md5_block(uint32_t* state, const uint8_t* block)
{
    uint32_t words[16];
    for (uint32_t i = 0; i < 16; i += 1)
    {
        words[i] = (uint32_t)block[4 * i] | ((uint32_t)block[4 * i + 1] << 8) | ((uint32_t)block[4 * i + 2] << 16) | ((uint32_t)block[4 * i + 3] << 24);
    }
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    for (uint32_t i = 0; i < 64; i += 1)
    {
        uint32_t f = 0;
        uint32_t at = 0;
        if (i < 16)
        {
            f = (b & c) | (~b & d);
            at = i;
        }
        else if (i < 32)
        {
            f = (d & b) | (~d & c);
            at = (5 * i + 1) % 16;
        }
        else if (i < 48)
        {
            f = b ^ c ^ d;
            at = (3 * i + 5) % 16;
        }
        else
        {
            f = c ^ (b | ~d);
            at = (7 * i) % 16;
        }
        const uint32_t summed = a + f + executable_md5_round[i] + words[at];
        const uint32_t shift = executable_md5_shift[i];
        const uint32_t rotated = (summed << shift) | (summed >> (32 - shift));
        a = d;
        d = c;
        c = b;
        b += rotated;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

const char* const executable_section_names[EXECUTABLE_SECTION_COUNT] = {
    [EXECUTABLE_SECTION_INTERP] = ".interp",
    [EXECUTABLE_SECTION_ABI_NOTE] = ".note.ABI-tag",
    [EXECUTABLE_SECTION_BUILD_ID] = ".note.gnu.build-id",
    // A placeholder: an inserted note section takes its -dT script section's name (ExecutableLayout.inserted_names).
    [EXECUTABLE_SECTION_INSERTED_NOTE ... EXECUTABLE_SECTION_GNU_PROPERTY - 1] = ".note",
    [EXECUTABLE_SECTION_GNU_PROPERTY] = ".note.gnu.property",
    // A placeholder: a note section takes its atoms' input section's name (ExecutableLayout.note_names).
    [EXECUTABLE_SECTION_NOTE ... EXECUTABLE_SECTION_DYNSYM - 1] = ".note",
    [EXECUTABLE_SECTION_DYNSYM] = ".dynsym",
    [EXECUTABLE_SECTION_VERSYM] = ".gnu.version",
    [EXECUTABLE_SECTION_VERNEED] = ".gnu.version_r",
    [EXECUTABLE_SECTION_VERDEF] = ".gnu.version_d",
    [EXECUTABLE_SECTION_HASH] = ".hash",
    [EXECUTABLE_SECTION_GNU_HASH] = ".gnu.hash",
    [EXECUTABLE_SECTION_DYNSTR] = ".dynstr",
    [EXECUTABLE_SECTION_RELA_DYN] = ".rela.dyn",
    [EXECUTABLE_SECTION_RELR_DYN] = ".relr.dyn",
    [EXECUTABLE_SECTION_RELA_IPLT] = ".rela.iplt",
    [EXECUTABLE_SECTION_RODATA] = ".rodata",
    [EXECUTABLE_SECTION_RODATA_NAMED] = "",
    [EXECUTABLE_SECTION_EH_FRAME_HDR] = ".eh_frame_hdr",
    [EXECUTABLE_SECTION_EH_FRAME] = ".eh_frame",
    // Placeholders: no header names an insertion point or a named-run container, whose runs have their own.
    [EXECUTABLE_SECTION_BEFORE_TEXT] = "",
    [EXECUTABLE_SECTION_TEXT] = ".text",
    [EXECUTABLE_SECTION_TEXT_NAMED] = "",
    [EXECUTABLE_SECTION_AFTER_TEXT] = "",
    [EXECUTABLE_SECTION_INIT] = ".init",
    [EXECUTABLE_SECTION_FINI] = ".fini",
    [EXECUTABLE_SECTION_PLT_GOT] = ".plt.got",
    [EXECUTABLE_SECTION_TDATA] = ".tdata",
    [EXECUTABLE_SECTION_TDATA_NAMED] = "",
    [EXECUTABLE_SECTION_TBSS] = ".tbss",
    [EXECUTABLE_SECTION_TBSS_NAMED] = "",
    [EXECUTABLE_SECTION_PREINIT_ARRAY] = ".preinit_array",
    [EXECUTABLE_SECTION_INIT_ARRAY] = ".init_array",
    [EXECUTABLE_SECTION_FINI_ARRAY] = ".fini_array",
    [EXECUTABLE_SECTION_DATA_RELRO] = ".data.rel.ro",
    [EXECUTABLE_SECTION_DATA_RELRO_NAMED] = "",
    [EXECUTABLE_SECTION_DYNAMIC] = ".dynamic",
    [EXECUTABLE_SECTION_GOT] = ".got",
    [EXECUTABLE_SECTION_BEFORE_DATA] = "",
    [EXECUTABLE_SECTION_DATA] = ".data",
    [EXECUTABLE_SECTION_DATA_NAMED] = "",
    [EXECUTABLE_SECTION_AFTER_DATA] = "",
    [EXECUTABLE_SECTION_BSS] = ".bss",
    [EXECUTABLE_SECTION_BSS_NAMED] = "",
    [EXECUTABLE_SECTION_AFTER_BSS] = "",
    [EXECUTABLE_SECTION_DEBUG_INFO] = ".debug_info",
    [EXECUTABLE_SECTION_DEBUG_ABBREV] = ".debug_abbrev",
    [EXECUTABLE_SECTION_DEBUG_LINE] = ".debug_line",
    [EXECUTABLE_SECTION_DEBUG_ADDR] = ".debug_addr",
    [EXECUTABLE_SECTION_DEBUG_RNGLISTS] = ".debug_rnglists",
    [EXECUTABLE_SECTION_DEBUG_STR_OFFSETS] = ".debug_str_offsets",
    [EXECUTABLE_SECTION_DEBUG_STR] = ".debug_str",
    [EXECUTABLE_SECTION_DEBUG_LINE_STR] = ".debug_line_str",
    [EXECUTABLE_SECTION_DEBUG_LOCLISTS] = ".debug_loclists",
    [EXECUTABLE_SECTION_DEBUG_ARANGES] = ".debug_aranges",
    [EXECUTABLE_SECTION_DEBUG_RANGES] = ".debug_ranges",
    [EXECUTABLE_SECTION_DEBUG_LOC] = ".debug_loc",
    [EXECUTABLE_SECTION_DEBUG_FRAME] = ".debug_frame",
    [EXECUTABLE_SECTION_DEBUG_MACRO] = ".debug_macro",
    [EXECUTABLE_SECTION_DEBUG_MACINFO] = ".debug_macinfo",
    [EXECUTABLE_SECTION_DEBUG_NAMES] = ".debug_names",
    [EXECUTABLE_SECTION_DEBUG_TYPES] = ".debug_types",
    [EXECUTABLE_SECTION_DEBUG_PUBNAMES] = ".debug_pubnames",
    [EXECUTABLE_SECTION_DEBUG_PUBTYPES] = ".debug_pubtypes",
    [EXECUTABLE_SECTION_DEBUG_GNU_PUBNAMES] = ".debug_gnu_pubnames",
    [EXECUTABLE_SECTION_DEBUG_GNU_PUBTYPES] = ".debug_gnu_pubtypes",
    [EXECUTABLE_SECTION_SYMTAB] = ".symtab",
    [EXECUTABLE_SECTION_STRTAB] = ".strtab",
    [EXECUTABLE_SECTION_RELA_RODATA] = ".rela.rodata",
    [EXECUTABLE_SECTION_RELA_EH_FRAME] = ".rela.eh_frame",
    [EXECUTABLE_SECTION_RELA_TEXT] = ".rela.text",
    [EXECUTABLE_SECTION_RELA_INIT] = ".rela.init",
    [EXECUTABLE_SECTION_RELA_FINI] = ".rela.fini",
    [EXECUTABLE_SECTION_RELA_TDATA] = ".rela.tdata",
    [EXECUTABLE_SECTION_RELA_INIT_ARRAY] = ".rela.init_array",
    [EXECUTABLE_SECTION_RELA_FINI_ARRAY] = ".rela.fini_array",
    [EXECUTABLE_SECTION_RELA_DATA_RELRO] = ".rela.data.rel.ro",
    [EXECUTABLE_SECTION_RELA_DATA] = ".rela.data",
    [EXECUTABLE_SECTION_RELA_DEBUG_INFO] = ".rela.debug_info",
    [EXECUTABLE_SECTION_RELA_DEBUG_ABBREV] = ".rela.debug_abbrev",
    [EXECUTABLE_SECTION_RELA_DEBUG_LINE] = ".rela.debug_line",
    [EXECUTABLE_SECTION_RELA_DEBUG_ADDR] = ".rela.debug_addr",
    [EXECUTABLE_SECTION_RELA_DEBUG_RNGLISTS] = ".rela.debug_rnglists",
    [EXECUTABLE_SECTION_RELA_DEBUG_STR_OFFSETS] = ".rela.debug_str_offsets",
    [EXECUTABLE_SECTION_RELA_DEBUG_STR] = ".rela.debug_str",
    [EXECUTABLE_SECTION_RELA_DEBUG_LINE_STR] = ".rela.debug_line_str",
    [EXECUTABLE_SECTION_RELA_DEBUG_LOCLISTS] = ".rela.debug_loclists",
    [EXECUTABLE_SECTION_RELA_DEBUG_ARANGES] = ".rela.debug_aranges",
    [EXECUTABLE_SECTION_RELA_DEBUG_RANGES] = ".rela.debug_ranges",
    [EXECUTABLE_SECTION_RELA_DEBUG_LOC] = ".rela.debug_loc",
    [EXECUTABLE_SECTION_RELA_DEBUG_FRAME] = ".rela.debug_frame",
    [EXECUTABLE_SECTION_RELA_DEBUG_MACRO] = ".rela.debug_macro",
    [EXECUTABLE_SECTION_RELA_DEBUG_MACINFO] = ".rela.debug_macinfo",
    [EXECUTABLE_SECTION_RELA_DEBUG_NAMES] = ".rela.debug_names",
    [EXECUTABLE_SECTION_RELA_DEBUG_TYPES] = ".rela.debug_types",
    [EXECUTABLE_SECTION_RELA_DEBUG_PUBNAMES] = ".rela.debug_pubnames",
    [EXECUTABLE_SECTION_RELA_DEBUG_PUBTYPES] = ".rela.debug_pubtypes",
    [EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBNAMES] = ".rela.debug_gnu_pubnames",
    [EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES] = ".rela.debug_gnu_pubtypes",
};

uint32_t executable_load32(const uint8_t* bytes)
{
    uint32_t result;
    memcpy(&result, bytes, sizeof(result));
    return result;
}

// Reads the LEB128 at *position, before `end`, past it: its value if `value` (unsigned, its first 64 bits). False if it
// runs past `end`.
static bool executable_leb128(const uint8_t* bytes, uint64_t end, uint64_t* position, uint64_t* value)
{
    uint64_t at = *position;
    uint64_t result = 0;
    uint32_t shift = 0;
    bool more = true;
    while (more && at < end)
    {
        result |= shift < 64 ? (uint64_t)(bytes[at] & 0x7f) << shift : 0;
        more = (bytes[at] & 0x80) != 0;
        shift += 7;
        at += 1;
    }
    *position = at;
    if (value != 0)
    {
        *value = result;
    }
    return !more;
}

// The bytes of a pointer of DWARF encoding `encoding`, by its low bits: absptr, udata2, udata4, udata8, sdata2, sdata4
// and sdata8 by their sizes, uleb128 and sleb128 as 0 (a LEB128's), and UINT32_MAX for the others.
static uint32_t executable_pointer_bytes(uint8_t encoding)
{
    static const uint32_t bytes[16] = { 8, 0, 2, 4, 8, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0, 2, 4, 8, UINT32_MAX, UINT32_MAX, UINT32_MAX };
    return bytes[encoding & 0x0f];
}

// The FDE pointer width of the record at `cie`, a CIE of `length` bytes past its length field, if the header can
// index it: version 1 or 3, an augmentation of 'z' then 'R', 'P', 'L' and 'S', 'R''s FDE pointers pc-relative sdata4
// (4) or sdata8 (8), as GCC's and clang's large code model gives them. 'P''s personality pointer and 'L''s LSDA
// encoding are skipped within the augmentation data's length. Zero for an unsupported or malformed CIE.
uint32_t executable_cie_fde_width(const uint8_t* bytes, uint64_t cie, uint32_t length)
{
    const uint64_t end = cie + 4 + (uint64_t)length;
    uint64_t position = cie + 8;
    const uint8_t version = position < end ? bytes[position] : 0;
    position += 1;
    const uint64_t augmentation = position;
    while (position < end && bytes[position] != 0)
    {
        position += 1;
    }
    bool valid = (version == 1 || version == 3) && position < end && bytes[augmentation] == 'z';
    position += 1;
    // The code and data alignments, and the return address register: a byte in version 1, a LEB128 in 3.
    valid = valid && executable_leb128(bytes, end, &position, 0) && executable_leb128(bytes, end, &position, 0);
    valid = valid && (version == 3 ? executable_leb128(bytes, end, &position, 0) : position < end);
    position += version == 1 ? 1 : 0;
    uint64_t data_length = 0;
    valid = valid && executable_leb128(bytes, end, &position, &data_length) && data_length <= end - position;
    const uint64_t data_end = valid ? position + data_length : 0;
    bool encoded = false;
    uint32_t width = 0;
    for (uint64_t a = augmentation + 1; valid && bytes[a] != 0; a += 1)
    {
        const uint8_t letter = bytes[a];
        const uint8_t datum = position < data_end ? bytes[position] : 0;
        const uint32_t pointer = letter == 'P' ? executable_pointer_bytes(datum) : 0;
        const bool wide = datum == BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA8;
        const bool narrow = datum == BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA4;
        valid = (letter == 'S' || position < data_end) && (letter == 'R' || letter == 'P' || letter == 'L' || letter == 'S') && pointer != UINT32_MAX;
        encoded = encoded || (letter == 'R' && (narrow || wide));
        valid = valid && (letter != 'R' || narrow || wide);
        width = letter == 'R' && (narrow || wide) ? (wide ? 8 : 4) : width;
        position += letter == 'S' ? 0 : 1;
        if (valid && letter == 'P' && pointer == 0)
        {
            valid = executable_leb128(bytes, data_end, &position, 0);
        }
        position += letter == 'P' ? pointer : 0;
    }
    return valid && encoded && position <= data_end ? width : 0;
}

bool executable_cie_indexable(const uint8_t* bytes, uint64_t cie, uint32_t length)
{
    return executable_cie_fde_width(bytes, cie, length) != 0;
}
