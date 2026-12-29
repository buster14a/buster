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

#include <buster/base.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <elf.h>

// OS-dependent includes
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <sys/random.h>
#include <sys/uio.h>

#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE 23
#endif
#define BUSTER_EXECUTABLE_MAP_MIN_BYTES (4ull * 1024 * 1024)

// CPU architecture dependent includes
#include <buster/isa.h>

// ---------------------------------------------------------------------------------------------------------------------
// API

// Where the image starts: GNU ld's base for an executable that isn't a PIE. A dynamic PIE starts at 0, as GNU ld's and
// lld's do, and the loader places it.
#define BUSTER_EXECUTABLE_BASE 0x400000ull
#define BUSTER_EXECUTABLE_PAGE_BYTES 4096ull
#define BUSTER_EXECUTABLE_PAGE_LOG2 12
// The largest atom alignment the layout buckets (#5029): 2 MiB, past a page's 4096.
#define BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2 21
// The image's end, as an address: every image offset and PC-relative value fits in int32 below it.
#define BUSTER_EXECUTABLE_MAX_ADDRESS (1ull << 31)
// The image's largest end, as an address. A zero-fill atom may extend the image past the 32-bit reference reach above,
// since it needs address space but no bytes; its fixups, and every symbol a fixup names, are then checked against the
// 32-bit reach, as GNU ld and lld allow a large .bss in the small code model. The image still stays inside x86-64's
// 47-bit user address space.
#define BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS (1ull << 47)
// The largest atom, and the largest TLS block: every offset from the thread pointer, from minus the block's size up to
// 0, fits in int32. .tbss takes no address space, so the image's limit doesn't bound the block. A zero-fill .bss atom may
// be larger, up to the image's bound: its size needs no address reach of its own, only room after the image.
#define BUSTER_EXECUTABLE_MAX_ATOM_BYTES (1ull << 31)
#define BUSTER_EXECUTABLE_MAX_TLS_BYTES (1ull << 31)
#define BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES (1ull << 47)
// A generous bound on the linker's own sections, which a link's atom counts don't include: if the atoms come this close
// to the 32-bit reach, GOT candidates keep slots for a symbol the linker sections may put past it.
#define BUSTER_EXECUTABLE_FAR_SLACK (64ull << 20)
// Functions start on 16 bytes and are padded with int3, as lld pads them.
#define BUSTER_EXECUTABLE_FUNCTION_ALIGNMENT_LOG2 4
#define BUSTER_EXECUTABLE_INT3 0xcc
// Patching, hashing and writing go a chunk at a time: a quarter of Zen 5's 1 MB L2.
#define BUSTER_EXECUTABLE_CHUNK_BYTES (256ull << 10)
#define BUSTER_EXECUTABLE_STAGE_LIMIT (512ull << 10)
#define BUSTER_EXECUTABLE_DEBUG_TILE_BYTES (32ull << 10)
// The build ID's hash, and its note: Elf64_Nhdr, "GNU" and its NUL, and the hash. BUSTER_EXECUTABLE_NOTE_BYTES is
// the default style's note; a --build-id style's descriptor may be longer (#5044), up to the max the note buffer holds.
#define BUSTER_EXECUTABLE_BUILD_ID_BYTES 16
#define BUSTER_EXECUTABLE_BUILD_ID_NONE 5
#define BUSTER_EXECUTABLE_BUILD_ID_MAX_BYTES 1024
#define BUSTER_EXECUTABLE_NOTE_BYTES (sizeof(Elf64_Nhdr) + 4 + BUSTER_EXECUTABLE_BUILD_ID_BYTES)
#define BUSTER_EXECUTABLE_NOTE_MAX_BYTES (sizeof(Elf64_Nhdr) + 4 + BUSTER_EXECUTABLE_BUILD_ID_MAX_BYTES)
// A dynamic PIE's stub for an import that calls reach: jmp [rip + its GOT slot] and a two-byte nop, as GNU ld's .plt.got
// entries are.
#define BUSTER_EXECUTABLE_STUB_BYTES 8

// The output sections, in the order of the file and of the addresses. .tbss takes no address space in its segment:
// the section after it starts where it does. Only a dynamic PIE has .interp, the ABI note, the dynamic symbols, their
// strings, versions and hash, the dynamic relocations, .init, .fini, the stubs and .dynamic; and only an executable
// whose link has unwind tables (EH_FRAME atoms) has .eh_frame and .eh_frame_hdr, its index. The note sections hold the
// read-only atoms whose input section is a .note one (file-scope asm's, #1848), after the build ID's note: one per
// alignment, from EXECUTABLE_SECTION_NOTE's, a page's, down to a byte's, each named after its first atom's input
// section (executable_bound_sections); only a link with such atoms has any.
// How many -dT INSERT AFTER .note.gnu.build-id note sections the writer lays out (ExecutableOptions.inserted_notes).
#define BUSTER_EXECUTABLE_INSERTED_NOTES 4

// Where a linker script's INSERT puts output sections of its own in the fixed layout (#5848), in address order. The atoms
// of the sections at one point are one bucket's runs (executable_bound_sections), and the point is a range of the image
// that no section header names (EXECUTABLE_SECTION_BEFORE_TEXT and the others): each of its runs has a header.
typedef enum ExecutableInsertPoint
{
    EXECUTABLE_INSERT_BEFORE_TEXT,
    EXECUTABLE_INSERT_AFTER_TEXT,
    EXECUTABLE_INSERT_BEFORE_DATA,
    EXECUTABLE_INSERT_AFTER_DATA,
    EXECUTABLE_INSERT_AFTER_BSS,
    EXECUTABLE_INSERT_COUNT,
} ExecutableInsertPoint;

// One more than the inserted sections a link takes, and the bytes of each one's name, which the section headers' names
// have room for.
#define BUSTER_EXECUTABLE_INSERTED_SECTIONS 33
#define BUSTER_EXECUTABLE_INSERTED_NAME_BYTES 64

// An inserted section: its name, its point, and the least alignment its script gives it.
typedef struct ExecutableInserted ExecutableInserted;
struct ExecutableInserted
{
    String8 name;
    uint8_t point;
    uint8_t alignment_log2;
};

// Where some of a link's atoms go within the fixed layout (linker/place.c), by atom id: the inserted section it is in,
// plus 1, or 0; and its rank among its output section's atoms, 0 for none: ranked atoms come first, least rank first, and
// atoms of one rank and those without one keep their order. `sections` are in address order.
typedef struct ExecutablePlacement ExecutablePlacement;
struct ExecutablePlacement
{
    const ExecutableInserted* sections;
    uint32_t section_count;
    const uint32_t* section_of;
    const uint64_t* rank;
};

typedef enum ExecutableSection
{
    EXECUTABLE_SECTION_INTERP,
    EXECUTABLE_SECTION_ABI_NOTE,
    EXECUTABLE_SECTION_BUILD_ID,
    // -dT's INSERT AFTER .note.gnu.build-id sections (#5033), in script order, each named by its script
    // section (ExecutableOptions.inserted_notes): notes the default script places after the build ID's.
    EXECUTABLE_SECTION_INSERTED_NOTE,
    // The merged .note.gnu.property (#5024): the writer's own bytes (ExecutableOptions.gnu_property), 8-aligned,
    // after the build ID's note and before the note buckets, with a PT_GNU_PROPERTY segment of its own.
    EXECUTABLE_SECTION_GNU_PROPERTY = EXECUTABLE_SECTION_INSERTED_NOTE + BUSTER_EXECUTABLE_INSERTED_NOTES,
    EXECUTABLE_SECTION_NOTE = EXECUTABLE_SECTION_GNU_PROPERTY + 1,
    EXECUTABLE_SECTION_DYNSYM = EXECUTABLE_SECTION_NOTE + BUSTER_EXECUTABLE_PAGE_LOG2 + 1,
    EXECUTABLE_SECTION_VERSYM,
    EXECUTABLE_SECTION_VERNEED,
    EXECUTABLE_SECTION_VERDEF,
    EXECUTABLE_SECTION_HASH,
    EXECUTABLE_SECTION_GNU_HASH,
    EXECUTABLE_SECTION_DYNSTR,
    EXECUTABLE_SECTION_RELA_DYN,
    EXECUTABLE_SECTION_RELR_DYN,
    EXECUTABLE_SECTION_RELA_IPLT,
    EXECUTABLE_SECTION_RODATA,
    EXECUTABLE_SECTION_RODATA_NAMED,
    EXECUTABLE_SECTION_EH_FRAME_HDR,
    EXECUTABLE_SECTION_EH_FRAME,
    EXECUTABLE_SECTION_BEFORE_TEXT,
    EXECUTABLE_SECTION_TEXT,
    EXECUTABLE_SECTION_TEXT_NAMED,
    EXECUTABLE_SECTION_AFTER_TEXT,
    EXECUTABLE_SECTION_INIT,
    EXECUTABLE_SECTION_FINI,
    EXECUTABLE_SECTION_PLT_GOT,
    EXECUTABLE_SECTION_TDATA,
    EXECUTABLE_SECTION_TDATA_NAMED,
    EXECUTABLE_SECTION_TBSS,
    EXECUTABLE_SECTION_TBSS_NAMED,
    EXECUTABLE_SECTION_PREINIT_ARRAY,
    EXECUTABLE_SECTION_INIT_ARRAY,
    EXECUTABLE_SECTION_FINI_ARRAY,
    EXECUTABLE_SECTION_DATA_RELRO,
    EXECUTABLE_SECTION_DATA_RELRO_NAMED,
    EXECUTABLE_SECTION_DYNAMIC,
    EXECUTABLE_SECTION_GOT,
    EXECUTABLE_SECTION_BEFORE_DATA,
    EXECUTABLE_SECTION_DATA,
    EXECUTABLE_SECTION_DATA_NAMED,
    EXECUTABLE_SECTION_AFTER_DATA,
    EXECUTABLE_SECTION_BSS,
    EXECUTABLE_SECTION_BSS_NAMED,
    EXECUTABLE_SECTION_AFTER_BSS,
    EXECUTABLE_SECTION_DEBUG_INFO,
    EXECUTABLE_SECTION_DEBUG_ABBREV,
    EXECUTABLE_SECTION_DEBUG_LINE,
    EXECUTABLE_SECTION_DEBUG_ADDR,
    EXECUTABLE_SECTION_DEBUG_RNGLISTS,
    EXECUTABLE_SECTION_DEBUG_STR_OFFSETS,
    EXECUTABLE_SECTION_DEBUG_STR,
    EXECUTABLE_SECTION_DEBUG_LINE_STR,
    EXECUTABLE_SECTION_DEBUG_LOCLISTS,
    EXECUTABLE_SECTION_DEBUG_ARANGES,
    EXECUTABLE_SECTION_DEBUG_RANGES,
    EXECUTABLE_SECTION_DEBUG_LOC,
    EXECUTABLE_SECTION_DEBUG_FRAME,
    EXECUTABLE_SECTION_DEBUG_MACRO,
    EXECUTABLE_SECTION_DEBUG_MACINFO,
    EXECUTABLE_SECTION_DEBUG_NAMES,
    EXECUTABLE_SECTION_DEBUG_TYPES,
    EXECUTABLE_SECTION_DEBUG_PUBNAMES,
    EXECUTABLE_SECTION_DEBUG_PUBTYPES,
    EXECUTABLE_SECTION_DEBUG_GNU_PUBNAMES,
    EXECUTABLE_SECTION_DEBUG_GNU_PUBTYPES,
    EXECUTABLE_SECTION_SYMTAB,
    EXECUTABLE_SECTION_STRTAB,
    // --emit-relocs' sections, after the tables: one per section that can carry an imported relocation, in the
    // order below (alloc sections first, then the DWARF kinds in theirs), present only when it has entries
    // (linker/write_impl.c builds them; the scripted writer refuses --emit-relocs).
    EXECUTABLE_SECTION_RELA_RODATA,
    EXECUTABLE_SECTION_RELA_EH_FRAME,
    EXECUTABLE_SECTION_RELA_TEXT,
    EXECUTABLE_SECTION_RELA_INIT,
    EXECUTABLE_SECTION_RELA_FINI,
    EXECUTABLE_SECTION_RELA_TDATA,
    EXECUTABLE_SECTION_RELA_INIT_ARRAY,
    EXECUTABLE_SECTION_RELA_FINI_ARRAY,
    EXECUTABLE_SECTION_RELA_DATA_RELRO,
    EXECUTABLE_SECTION_RELA_DATA,
    EXECUTABLE_SECTION_RELA_DEBUG_INFO,
    EXECUTABLE_SECTION_RELA_DEBUG_ABBREV,
    EXECUTABLE_SECTION_RELA_DEBUG_LINE,
    EXECUTABLE_SECTION_RELA_DEBUG_ADDR,
    EXECUTABLE_SECTION_RELA_DEBUG_RNGLISTS,
    EXECUTABLE_SECTION_RELA_DEBUG_STR_OFFSETS,
    EXECUTABLE_SECTION_RELA_DEBUG_STR,
    EXECUTABLE_SECTION_RELA_DEBUG_LINE_STR,
    EXECUTABLE_SECTION_RELA_DEBUG_LOCLISTS,
    EXECUTABLE_SECTION_RELA_DEBUG_ARANGES,
    EXECUTABLE_SECTION_RELA_DEBUG_RANGES,
    EXECUTABLE_SECTION_RELA_DEBUG_LOC,
    EXECUTABLE_SECTION_RELA_DEBUG_FRAME,
    EXECUTABLE_SECTION_RELA_DEBUG_MACRO,
    EXECUTABLE_SECTION_RELA_DEBUG_MACINFO,
    EXECUTABLE_SECTION_RELA_DEBUG_NAMES,
    EXECUTABLE_SECTION_RELA_DEBUG_TYPES,
    EXECUTABLE_SECTION_RELA_DEBUG_PUBNAMES,
    EXECUTABLE_SECTION_RELA_DEBUG_PUBTYPES,
    EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBNAMES,
    EXECUTABLE_SECTION_RELA_DEBUG_GNU_PUBTYPES,
    EXECUTABLE_SECTION_COUNT,
} ExecutableSection;

// The DWARF sections, EXECUTABLE_SECTION_DEBUG_INFO onwards in that order: an ExecutableDebugSections's kinds.
#define BUSTER_EXECUTABLE_DEBUG_KINDS (EXECUTABLE_SECTION_SYMTAB - EXECUTABLE_SECTION_DEBUG_INFO)

// Debug sections a producer gives as their inputs' own bytes, as a foreign link's are (linker/debug.c, #395, #4273):
// each DWARF section by kind (section EXECUTABLE_SECTION_DEBUG_INFO + kind) is `sizes[kind]` bytes (0 for none), its
// parts one after another at their offsets in it, the bytes between them zero. A part is `size` bytes read from
// `bytes`, which the writer never writes (an input file's mapping, or what the producer decompressed), and the ELF
// relocations of those bytes (`relocations`, `relocation_count` Elf64_Rela records, which needn't be aligned), whose
// r_offset is from the part's start. The writer copies each chunk of the file that holds a part's bytes into a lane's
// buffer and applies there the relocations whose fields are in it, a field that a chunk's boundary cuts in each chunk
// its bytes are in, then hashes and writes the buffer: no copy of a section is built before the write, and a chunk
// with a part is staged whatever ExecutableOptions.stage says. An output written in order (a FIFO), whose chunks are
// patched before any is written, gets a copy of each part from the writer's arena first.
//
// The producer has checked each part's relocations, and the writer relies on it: their types are R_X86_64_64,
// R_X86_64_32, R_X86_64_DTPOFF32 or R_X86_64_DTPOFF64, their fields are in the part, in the order of their offsets
// without overlapping, and their symbol indices are below `meaning_count`. (The writer checks the types, the fields
// and the indices again where it applies them, and fails the link rather than write outside its buffer.) A
// relocation's value:
//   - without a symbol (index 0), its addend;
//   - else by `meanings[index]`, what the part's object's symbol of that index means, its class in the top two bits
//     and a value in the others: BUSTER_EXECUTABLE_DEBUG_PLACE, a place in a debug section, the value plus the addend (the
//     producer has checked that a 4-byte field holds it); BUSTER_EXECUTABLE_DEBUG_SYMBOL, the link's symbol of that id (0: a
//     symbol of discarded code, which section GC dropped), whose value the layout decides: an address (R_X86_64_64,
//     and R_X86_64_32, which must fit 32 unsigned bits) of the symbol's definition (its atom's place, not a stub's, an
//     absolute symbol's value, or for a symbol without a definition its reference: address 0 for a weak one defined
//     nowhere), plus the addend, as a debugger reads it from the file (a PIE's at its base of 0: no dynamic relocation
//     reaches a section that isn't loaded); or a thread-local's offset in the TLS segment (R_X86_64_DTPOFF32, which
//     must fit 32 signed bits, and R_X86_64_DTPOFF64) plus the addend; BUSTER_EXECUTABLE_DEBUG_STRING, a place in an input
//     section whose strings the producer merged (ExecutableDebugStrings): the value's bits from
//     BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT up, below BUSTER_EXECUTABLE_DEBUG_STRING_OWN, are the section's index in
//     `strings`, and its low 32 bits the symbol's place in that input section, at most the section's size. The
//     section's own symbol names any place of it by the addend (ELF's rule for a section to merge): the reference's
//     value is where the output has the symbol's place plus the addend, which is no more than the section's size. A
//     symbol of its own (BUSTER_EXECUTABLE_DEBUG_STRING_OWN) names its string: the value is where the output has the
//     symbol's place, plus the addend, which must fit 32 unsigned bits in a 4-byte field. The output has a place where
//     it has the string that holds it (the section's end is its last string's), that far past the string's start. And
//     BUSTER_EXECUTABLE_DEBUG_NOTHING, or a symbol of id 0: lld's tombstone (executable_debug_tombstone).
// Each section's alignment (`alignments`, 0 or 1 for none, else a power of two to 4096), its parts' largest, places it
// in the file and is its sh_addralign, as GNU ld and lld align an output section. `strings` holds the `string_count`
// input sections whose strings were merged, each as a map from a place in it to its string's place in the output:
// what a part's bytes then are is the producer's own (the merged strings are a part without relocations, as any other
// bytes). `parts` holds every kind's parts,
// kind k's from part_begin[k] to part_begin[k + 1], in the order of their offsets, each of at least a byte (an empty
// contribution is no part); `owner` is the producer's own, which the writer doesn't read. The parts, their bytes,
// relocations and meanings stay alive and unchanged through executable_write.
#define BUSTER_EXECUTABLE_DEBUG_ABS64 0
#define BUSTER_EXECUTABLE_DEBUG_ABS32 1
#define BUSTER_EXECUTABLE_DEBUG_DTPOFF32 2
#define BUSTER_EXECUTABLE_DEBUG_DTPOFF64 3

#define BUSTER_EXECUTABLE_DEBUG_NOTHING 0ull
#define BUSTER_EXECUTABLE_DEBUG_PLACE 1ull
#define BUSTER_EXECUTABLE_DEBUG_SYMBOL 2ull
#define BUSTER_EXECUTABLE_DEBUG_STRING 3ull
#define BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT 61
#define BUSTER_EXECUTABLE_DEBUG_VALUE_MASK ((1ull << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT) - 1)
#define BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT 32
#define BUSTER_EXECUTABLE_DEBUG_STRING_OWN (1ull << 60)

// An input section of strings that the producer merged with others' (SHF_MERGE | SHF_STRINGS of one-byte characters, as
// compilers emit .debug_str and .debug_line_str), as the map a reference into it goes through: the section is `size`
// bytes, every one of them in a string, which starts after the NUL before it (or at the section's start) and runs to
// its own NUL. strings[i] is the i-th string, in the order of their starts: where it starts in the section in its high
// 32 bits, and where the output section has it in its low 32, so that the strings go up as numbers. index[b] counts
// the strings that start before byte BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET b, for each b to the first whose byte is at
// or past the section's end, so that the strings that start in bucket b are index[b] to index[b + 1] - 1, and the last
// entry counts the section's. A reference to a string's start, which a compiler's are, is found by two reads from
// memory: its bucket's bounds, and the bucket's strings, eight to a cache line, compared at once.
#define BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET 128
#define BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_LIMIT (1u << 25)
#define BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK (BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_LIMIT - 1u)
typedef struct ExecutableDebugStrings ExecutableDebugStrings;
struct ExecutableDebugStrings
{
    const uint32_t* index;
    const uint64_t* strings;
    // Producers allocate 16 trailing uint32_t words past the last entry so branchless 64-byte AVX-512 bucket loads stay in bounds.
    const uint32_t* compact_strings;
    uint64_t size;
    // For a loaded section's literals (linker/literals.c): the link's symbol by which their places become addresses, and
    // the place that the symbol has. 0 for a debug section's strings, whose places are the values.
    SymbolId symbol;
    uint32_t symbol_place;
};

typedef struct ExecutableDebugPart ExecutableDebugPart;
struct ExecutableDebugPart
{
    uint64_t offset;
    uint64_t size;
    const uint8_t* bytes;
    const uint8_t* relocations;
    uint64_t relocation_count;
    const uint64_t* meanings;
    uint32_t meaning_count;
    uint32_t owner;
};

typedef struct ExecutableDebugSections ExecutableDebugSections;
struct ExecutableDebugSections
{
    uint64_t sizes[BUSTER_EXECUTABLE_DEBUG_KINDS];
    uint64_t alignments[BUSTER_EXECUTABLE_DEBUG_KINDS];
    const ExecutableDebugPart* parts;
    uint32_t part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS + 1];
    const ExecutableDebugStrings* strings;
    uint32_t string_count;
};

// Optional regular symbol table, independent of DWARF. IDs are strictly increasing and remain valid through writing.
// The writer retains declared names, sizes, bindings and visibility, emits locals first, and computes definitions
// from final atom placement (including TLS module offsets and IFUNC resolver addresses), never PLT/GOT references.
// With both attachments, this list supplies .symtab; without it, debug's function list retains its existing table.
typedef struct ExecutableSymbols ExecutableSymbols;
struct ExecutableSymbols
{
    const SymbolId* ids;
    uint32_t count;
};

typedef enum ExecutableError
{
    EXECUTABLE_ERROR_NONE,
    // Scratch memory ran out.
    EXECUTABLE_ERROR_MEMORY,
    // The image doesn't fit below BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS or the TLS block in BUSTER_EXECUTABLE_MAX_TLS_BYTES,
    // or an atom is larger than its class's limit (BUSTER_EXECUTABLE_MAX_ATOM_BYTES, or for .bss the image's) or aligned
    // past a page, an INIT_ARRAY or FINI_ARRAY atom isn't whole 8-byte entries aligned to at most 8, an atom of an
    // ordered class (EH_FRAME, and a dynamic PIE's INIT and FINI) doesn't land on its alignment where the one before it
    // ends, in a static executable an atom is of one of the C runtime's classes (INIT and FINI), which an executable
    // without libc has no section for, or a fixup names an atom or linker symbol past the 32-bit references' reach
    // (ExecutableResult.atom, .symbol and .cause).
    EXECUTABLE_ERROR_LAYOUT,
    // A symbol defined nowhere that isn't weak (ExecutableResult.symbol).
    EXECUTABLE_ERROR_UNDEFINED,
    // In a static executable, a symbol of a shared library; one the linker should define that it doesn't know; or with
    // the C runtime, an undefined __tls_get_addr called other than by as many general- and local-dynamic TLS accesses as there are
    // calls (ExecutableResult.symbol).
    EXECUTABLE_ERROR_UNSUPPORTED,
    // The entry point isn't a symbol defined in a TEXT atom.
    EXECUTABLE_ERROR_ENTRY,
    // A dynamic PIE can't relocate the fixup: an ABS64 that needs a relocation in an atom the loader doesn't write (a
    // text relocation), an ABS32 or ABS32S that needs one (no load address fits it), a fixup to a dynamic symbol of
    // another kind than a GOT kind, ABS64 and CALL, a PC32 or PC64 to address 0, or a CALL, PC32 or PC64 to an absolute
    // symbol (ExecutableResult.fixup).
    EXECUTABLE_ERROR_RELOCATION,
    // A fixup's value doesn't fit its field (ExecutableResult.fixup).
    EXECUTABLE_ERROR_FIXUP,
    // A system call on the output failed (ExecutableResult.call and system_error).
    EXECUTABLE_ERROR_FILE,
    // An EH_FRAME atom's records aren't ones .eh_frame_hdr can index, or an FDE's function is farther from the header
    // than its table's int32 reaches (see "Unwind tables"; ExecutableResult.atom).
    EXECUTABLE_ERROR_UNWIND,
} ExecutableError;

// The specific cause of an ExecutableError, where its class has several: a layout refusal names the atom's limit, an
// unwind refusal says whether the atom's size or one of its FDEs failed, and a relocation refusal says why the writer
// can't relocate the fixup. The driver prints it, so that a link's refusal names what to change.
typedef enum ExecutableCause
{
    EXECUTABLE_CAUSE_NONE,
    // EXECUTABLE_ERROR_MEMORY: the allocation that ran out, by phase (ExecutableResult.phase), or the shared state's
    // before any phase.
    EXECUTABLE_CAUSE_MEMORY_SHARED,
    EXECUTABLE_CAUSE_MEMORY_COUNT,
    EXECUTABLE_CAUSE_MEMORY_LAYOUT,
    EXECUTABLE_CAUSE_MEMORY_DYNAMIC,
    EXECUTABLE_CAUSE_MEMORY_OPEN,
    EXECUTABLE_CAUSE_MEMORY_CHUNKS,
    // EXECUTABLE_ERROR_LAYOUT, with an atom (ExecutableResult.atom): its size, its alignment, an init or fini array's
    // shape, a class this executable has no section for, an ordered class's alignment, or an atom whose start the
    // image's 32-bit references can't hold.
    EXECUTABLE_CAUSE_ATOM_TOO_LARGE,
    EXECUTABLE_CAUSE_ATOM_ALIGNMENT,
    EXECUTABLE_CAUSE_ATOM_ARRAY_ENTRY,
    EXECUTABLE_CAUSE_ATOM_CLASS,
    EXECUTABLE_CAUSE_ATOM_ORDER,
    // A fixup names an atom, or a linker-defined symbol, that starts past the 32-bit references' reach; or the atoms'
    // sizes overflow the image's address space.
    EXECUTABLE_CAUSE_ATOM_FAR,
    EXECUTABLE_CAUSE_ATOM_TOTAL_TOO_LARGE,
    EXECUTABLE_CAUSE_SYMBOL_FAR,
    EXECUTABLE_CAUSE_FAR_GOT,
    // EXECUTABLE_ERROR_LAYOUT, without an atom: the image's end, the TLS block, or the section-name table.
    EXECUTABLE_CAUSE_IMAGE_TOO_LARGE,
    EXECUTABLE_CAUSE_TLS_TOO_LARGE,
    EXECUTABLE_CAUSE_SECTION_NAMES_TOO_LARGE,
    // EXECUTABLE_ERROR_UNWIND: the atom is larger than the atom limit, its records are malformed, or an FDE's initial
    // location is outside the table's int32 range.
    EXECUTABLE_CAUSE_UNWIND_ATOM_TOO_LARGE,
    EXECUTABLE_CAUSE_UNWIND_ATOM_MALFORMED,
    EXECUTABLE_CAUSE_UNWIND_RANGE,
    // EXECUTABLE_ERROR_ENTRY: the symbol isn't defined, or it is defined in an atom that isn't TEXT.
    EXECUTABLE_CAUSE_ENTRY_UNDEFINED,
    EXECUTABLE_CAUSE_ENTRY_NOT_TEXT,
    // EXECUTABLE_ERROR_UNSUPPORTED: an unknown symbol version, debug information, a symbol table, undefined __tls_get_addr
    // called outside a TLS access, a thread-local without its empty section, a string table over 4 GB, a
    // __start_/__stop_-bound input section whose atoms one output section can't hold, or a relocation --emit-relocs
    // cannot write back (ExecutableResult.symbol and atom).
    EXECUTABLE_CAUSE_UNSUPPORTED_VERSION,
    EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG,
    EXECUTABLE_CAUSE_UNSUPPORTED_DEBUG_SYMBOL,
    EXECUTABLE_CAUSE_UNSUPPORTED_SYMBOLS,
    EXECUTABLE_CAUSE_UNSUPPORTED_TLS_CALL,
    EXECUTABLE_CAUSE_UNSUPPORTED_TLS_SECTION,
    EXECUTABLE_CAUSE_UNSUPPORTED_STRING_TABLE,
    EXECUTABLE_CAUSE_UNSUPPORTED_BOUND,
    EXECUTABLE_CAUSE_UNSUPPORTED_EMIT_RELOCS,
    EXECUTABLE_CAUSE_UNSUPPORTED_EMIT_RELOCS_FILL,
    EXECUTABLE_CAUSE_UNSUPPORTED_GOT,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_NEEDED,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_COPY,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_IFUNC,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_TLS,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_PHDRS,
    EXECUTABLE_CAUSE_UNSUPPORTED_SCRIPT_DYNAMIC,
    EXECUTABLE_CAUSE_SCRIPT_ASSERT,
    EXECUTABLE_CAUSE_SCRIPT_ORPHAN,
    EXECUTABLE_CAUSE_SCRIPT_SECTION,
    // EXECUTABLE_ERROR_RELOCATION: a text relocation, a 32-bit absolute value that needs a load address, an
    // unrelocatable use of a dynamic symbol, address 0, an absolute symbol, or a shared library's rule.
    EXECUTABLE_CAUSE_RELOCATION_TEXT,
    EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE32,
    EXECUTABLE_CAUSE_RELOCATION_DYNAMIC,
    EXECUTABLE_CAUSE_RELOCATION_ZERO,
    EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE,
    EXECUTABLE_CAUSE_RELOCATION_SHARED,
    // An 8/16-bit absolute field against a symbol that moves at load time (#5030), which no dynamic relocation can patch.
    EXECUTABLE_CAUSE_RELOCATION_ABSOLUTE_SMALL,
    // Fixups that the lanes' counts refuse (ExecutableResult.value, how many) and the walk that names them doesn't find.
    EXECUTABLE_CAUSE_RELOCATION_UNNAMED,
} ExecutableCause;

// How the output was written.
typedef enum ExecutableWrite
{
    EXECUTABLE_WRITE_NONE,
    // It existed, as a regular file of one link that no process was running: overwritten.
    EXECUTABLE_WRITE_IN_PLACE,
    // It didn't exist: created.
    EXECUTABLE_WRITE_CREATED,
    // It was running, had other links, was someone else's or was a symbolic link: written beside it and renamed over it.
    EXECUTABLE_WRITE_RENAMED,
    // It is a file of another type, such as /dev/null or a FIFO: written into, in order, and never replaced or removed.
    EXECUTABLE_WRITE_SEQUENTIAL,
} ExecutableWrite;

// executable_write's phases, whose ends lane 0 timestamps for the benchmark. Each has a row of the lanes' errors.
typedef enum ExecutablePhase
{
    // Counting the atoms per bucket, the GOT's targets and the FDEs, and a dynamic PIE's symbols, stubs and relocations
    // by class.
    EXECUTABLE_PHASE_COUNT,
    // Laying out the sections and the atoms, and numbering the GOT slots and the stubs.
    EXECUTABLE_PHASE_LAYOUT,
    // The symbols' references, the GOT's slots, the chunks' boundaries and the headers, and a dynamic PIE's dynamic
    // symbols and stubs.
    EXECUTABLE_PHASE_SYMBOLS,
    // .eh_frame_hdr's table, and a dynamic PIE's relocations and the rest of its dynamic sections.
    EXECUTABLE_PHASE_DYNAMIC,
    // Sorting .eh_frame_hdr's table if it must be, and opening the output.
    EXECUTABLE_PHASE_OPEN,
    // Patching, hashing and writing the chunks.
    EXECUTABLE_PHASE_CHUNKS,
    // The build ID, and closing.
    EXECUTABLE_PHASE_FINISH,
    EXECUTABLE_PHASES,
} ExecutablePhase;

// What a dynamic PIE has that a static executable doesn't, from binding (bind.c) and the C runtime (runtime.c), as
// plain data: the program interpreter, the libraries that the imports come from (libc.so.6, and the loader that
// libc.so's script names as needed) with their versions, a note to repeat (Scrt1.o's .note.ABI-tag), DT_INIT's and
// DT_FINI's functions (crti.o's _init and _fini) and the definitions to export (Bind.exports). The imports are the
// link's symbols of source RUNTIME_SHARED or FOREIGN_SHARED, each at the version its column holds (an
// ExecutableVersion's index, or 0/VER_NDX_GLOBAL for none). An imported version above VER_NDX_GLOBAL must occur in
// the version metadata; the symbol pass refuses a missing definition before opening the output.
// One .gnu.version_d entry this link defines (#5025): its name's string and its parent node's name (empty
// for none), with the BASE entry first (flags VER_FLG_BASE, its name the soname or output name).
typedef struct ExecutableVersionDef ExecutableVersionDef;
struct ExecutableVersionDef
{
    String8 name;
    String8 parent;
    uint16_t flags;
};

typedef struct ExecutableVersion ExecutableVersion;
struct ExecutableVersion
{
    String8 name;
    // The name's ELF hash: the library's vd_hash, which the executable's vna_hash repeats.
    uint32_t hash;
    // Its index among the libraries' version definitions, which runtime.c numbers apart (the loader's after
    // libc.so.6's).
    uint16_t index;
    // The library it is a version of: its place in ExecutableDynamic.libraries.
    uint32_t library;
};

typedef struct ExecutableLibrary ExecutableLibrary;
struct ExecutableLibrary
{
    String8 name;
    // The producer already selected this library, including an unversioned --as-needed dependency. Otherwise a
    // used version selects it. The runtime uses that latter rule for libc.so's as-needed loader.
    bool required;
};

typedef struct ExecutableDynamic ExecutableDynamic;
struct ExecutableDynamic
{
    String8 interpreter;
    // Bounded, borrowed arrays, immutable until executable_write returns. Library order is DT_NEEDED order;
    // versions are grouped in that order, with unique indices above VER_NDX_GLOBAL and below 0x8000. Empty arrays
    // may be null. The producer resolves --as-needed before publishing unversioned dependencies as required.
    const ExecutableLibrary* libraries;
    uint32_t library_count;
    const ExecutableVersion* versions;
    uint32_t version_count;
    // This output's own version definitions (#5025), BASE first: their indices are 1..count, and the
    // libraries' versions above are numbered after them.
    const ExecutableVersionDef* version_defs;
    uint32_t version_def_count;
    String8 note;
    SymbolId init;
    SymbolId fini;
    const SymbolId* exports;
    uint32_t export_count;
    // Each export's version by its place in `exports` (an ExecutableVersion's index, or 0 or VER_NDX_GLOBAL for the
    // executable's own definition), or null for all VER_NDX_GLOBAL; and the copies among the exports (copy relocations,
    // a foreign producer's): each a definition in a BSS atom of the link, where the loader copies a library's data of the
    // same name before anything runs (R_X86_64_COPY, last in .rela.dyn), as GNU ld and lld write one. A copy is exported
    // at the version of the library's definition, and so are its aliases, other exports at the same address.
    const uint16_t* export_versions;
    const SymbolId* copies;
    uint32_t copy_count;
    // The library's index of GLIBC_ABI_DT_RELR, whose definition says that its loader takes DT_RELR, or 0: with it,
    // the executable needs the version.
    uint16_t relr_version;
    // Whether the executable's RELATIVE relocations at even addresses are RELR's: a dynamic PIE's with
    // GLIBC_ABI_DT_RELR, and a static PIE's when libc.a relocates it with DT_RELR (dynamic.c).
    bool relr;
    // A dynamic PIE's __tls_get_addr, or 0: each general- or local-dynamic TLS access relaxes with the call of it after
    // it, to local-exec for a thread-local of the image's and to initial-exec through a TPOFF64 slot for an import's
    // (executable_relax_tls), as GNU ld and lld relax them; any other call of it is an import's, through its stub or
    // its slot. With 0, the writer refuses the accesses (a producer that doesn't name it: link-foreign's). A shared
    // library keeps its calls.
    SymbolId tls_get_addr;
    // Whether the output is a shared library (-shared): one without an interpreter or an entry point
    // (ExecutableOptions.entry may be 0), whose global and weak definitions of default visibility are preemptible and
    // whose strong references to nothing of default visibility the loader binds (executable_relocation_class), with its
    // soname for DT_SONAME (empty for none).
    bool shared;
    String8 soname;
    // Whether the output is a position-dependent dynamic executable (-no-pie, #1503): an ET_EXEC at
    // BUSTER_EXECUTABLE_BASE, which the loader maps where it was linked, so that the image's own addresses are the
    // link's. It has a dynamic PIE's interpreter, libraries, dynamic symbols, stubs, GOT and TLS relaxation, and no
    // RELATIVE relocation, RELR or DF_1_PIE; the fields a PIE refuses because the loader moves them (an ABS32 or a
    // text ABS64 to the image, a PC32 to address 0 or to an absolute symbol) hold their values, and a field the loader
    // doesn't relocate takes a weak reference to nothing at address 0, as GNU ld and lld resolve it; its calls reach
    // address 0 too when a PC32, PC64, ABS32 or ABS32S takes it (executable_check_direct), as GNU ld's do. Not with
    // `shared` or the static runtime.
    bool position_dependent;
    // Optional runtime search path. A non-null pointer requests a tag even for an empty path; bytes are borrowed.
    String8 runpath;
    bool old_dtags;
    // Whether `-z now` was given: DT_BIND_NOW, DF_BIND_NOW and (in a PIE) DF_1_NOW, as GNU ld writes them (#4908).
    // The writer binds eagerly in any case (no lazy PLT), so this names the policy to the loader.
    bool bind_now;
    // Whether `-z origin` was given: DF_ORIGIN in DT_FLAGS and DF_1_ORIGIN in DT_FLAGS_1 (#5034).
    bool origin;
    // -Bsymbolic's mode (#5033, #5171) and --dynamic-list (#6639): 0 none, 1 functions, 2 non-weak functions,
    // 3 every defined symbol (also sets DT_SYMBOLIC and DF_SYMBOLIC), 4 every defined symbol except those
    // marked in `dynamic_list_bits` (without DT_SYMBOLIC or DF_SYMBOLIC). With modes 1..2 and non-null
    // `dynamic_list_bits`, marked symbols remain preemptible.
    uint32_t symbolic;
    // Optional per-symbol bitset of `dynamic_list_words` words (indexed by SymbolId) marking symbols that
    // remain preemptible in a shared library under --dynamic-list or -Bsymbolic* with --export-dynamic-symbol.
    const uint64_t* dynamic_list_bits;
    uint64_t dynamic_list_words;
    // Extra DT_FLAGS_1 bits from -z nodelete and kin (#5034), ORed with the PIE/NOW bits the writer owns.
    uint32_t flags_1;
};

// What a static executable that links the C runtime (crt1.o, libc.a's members and the rest of the driver's group, which
// binding joined) has that one without it doesn't, as plain data: a note to repeat (crt1.o's .note.ABI-tag). Its .init
// and .fini come from the crt objects' fragments, its IFUNCs from their symbols' type, and the names its linker defines
// from their symbols' source.
typedef struct ExecutableRuntime ExecutableRuntime;
struct ExecutableRuntime
{
    String8 note;
    // The link's __tls_get_addr, or 0. General- and local-dynamic accesses relax to local-exec without their calls.
    // If undefined (as bind.c leaves it), every reference must belong to an access; a definition keeps ordinary ones.
    SymbolId tls_get_addr;
};

#include <buster/linker/script.c>

typedef struct ExecutableOptions ExecutableOptions;
struct ExecutableOptions
{
    // The output's path, which needn't be followed by a NUL.
    String8 path;
    // The entry point: a symbol defined in a TEXT atom (_start).
    SymbolId entry;
    // For a PIE, what it has besides; 0 for a static executable.
    const ExecutableDynamic* dynamic;
    // For the static runtime, what it has besides: a static executable's that links the C runtime, or with `dynamic`
    // a static PIE's (dynamic.c's dynamic_static_pie_inputs fills both); 0 for one without, and for a dynamic PIE.
    const ExecutableRuntime* runtime;
    // Optional debug sections of a producer's inputs' bytes (a foreign link's), finalized with this layout and written
    // outside the loaded segments.
    const ExecutableDebugSections* debug_sections;
    const ExecutableSymbols* symbols;
    // A linker script's layout (linker/script.c), or null for the fixed class layout: a static executable's alone.
    const LinkerScript* script;
    // Foreign links keep their input sections in link order (#5049): each named section's atoms are one
    // bound run, as a __start_ reference bounds one. The direct path keeps its alignment buckets.
    bool link_order;
    // Inserted sections and an order of the atoms (linker/place.c), or null.
    const ExecutablePlacement* placement;
    // The merged .note.gnu.property note's bytes (#5024), or empty for none: link-foreign's conversion merges
    // its inputs' property notes (the inputs' own sections make no atoms there) and hands the one note here;
    // the writer emits it as its own 8-aligned section with a PT_GNU_PROPERTY segment.
    String8 gnu_property;
    // -dT's INSERT AFTER .note.gnu.build-id sections' names (#5033), in script order, at most
    // BUSTER_EXECUTABLE_INSERTED_NOTES: link-foreign's -dT parsing fills these (borrowed from its script
    // bytes); none for no -dT. Each is laid out after the build ID's note, before the property note.
    String8 inserted_notes[BUSTER_EXECUTABLE_INSERTED_NOTES];
    uint32_t inserted_note_count;
    // -z max-page-size's value (0 to keep the layout's own alignment): a scripted layout's PT_LOAD alignment.
    uint64_t max_page_size;
    // --image-base's value (has_image_base): the image base, page-aligned down by the layout, instead of
    // the kind's own (BUSTER_EXECUTABLE_BASE, or 0 for a PIE) (#5034).
    uint64_t image_base;
    bool has_image_base;
    // -Ttext's/--section-start=.text='s value (has_text_base): the fixed layout derives the image base so the
    // .text section begins there (page-aligned; #5034). Takes precedence over image_base.
    uint64_t text_base;
    bool has_text_base;
    // -z execstack: PT_GNU_STACK gains PF_X (the stack is executable, for trampolines a nested function needs);
    // without it the segment is PF_R|PF_W (#5031).
    bool executable_stack;
    // -z common-page-size's value (0 for none): when above the page size, the fixed layout aligns segment
    // transitions to it instead of one page, as GNU ld's does (PT_LOAD p_align stays one page).
    uint64_t common_page_size;
    // -z stack-size's value (0 for none): PT_GNU_STACK's p_memsz.
    uint64_t stack_size;
    // -z noseparate-code: segment file offsets stay compact (no page of file between segments; virtual
    // addresses still advance a page per segment), as GNU ld's does. The fixed layout's default,
    // -z separate-code, puts each segment on a fresh page in both.
    bool noseparate_code;
    // --orphan-handling's: 0 unset, 1 warn/place, 2 error. Only a scripted layout places orphans.
    uint32_t orphan_handling;
    // -z norelro (#5034): no PT_GNU_RELRO segment (the loader leaves the RELRO span writable).
    bool no_relro;
    // -z notext: ABS64 fixups in sections that aren't written take dynamic relocations (DT_TEXTREL) instead of a refusal.
    bool notext;
    // --no-eh-frame-hdr: no .eh_frame_hdr section (and no PT_GNU_EH_FRAME) however many FDEs there are.
    bool no_eh_frame_hdr;
    // --dedup-unwind: of the CIEs of .eh_frame that are alike, the first in link order stays and the others' FDEs point
    // to it (linker/write_impl.c, "Pooling CIEs"). The link's atoms and bytes are only read. The fixed layout's alone,
    // and not with emit_relocs: a scripted, a 32-bit or an --emit-relocs output keeps every CIE.
    bool pool_cies;
    // --build-id's style (#5044): 0 the writer's own 16-byte hash, 1 sha1 (20 bytes), 2 md5 (16), 3 uuid (16 random
    // bytes), 4 build_id's build_id_length bytes exactly, BUSTER_EXECUTABLE_BUILD_ID_NONE no note (#5848).
    // `build_id_given` records whether --build-id (other than =none) was requested explicitly, which a scripted layout
    // uses to decide whether a script-named .note.gnu.build-id without PHDRS emits a build-id note.
    uint32_t build_id_style;
    const uint8_t* build_id;
    uint32_t build_id_length;
    bool build_id_given;
    // For a link whose atoms' bytes are borrowed from files mapped privately (link-foreign's): each chunk is copied into
    // a lane's buffer, patched there, hashed and written from it, so that the atoms' bytes are only read. Patched in
    // place, each page of a mapped file would be copied on its first write. An output written in order (a FIFO) is
    // patched in place still.
    bool stage;
    // A serial writer can stage a chunk in the unused tail of the caller's link arena.
    Arena* workspace;
    // For a link whose runtime atoms' bytes are borrowed from a runtime snapshot's mapping (bind_begin_borrowed), the
    // mapping, or null: a chunk with a piece whose bytes are in it is staged, as with `stage`, and the others patched in
    // place, so that the snapshot is only read and a large program's own bytes are copied no more than before. An output
    // written in order patches the borrowed bytes in place, in the process's private copy of the snapshot's pages,
    // which the runtime that maps them must then not bind again.
    const uint8_t* borrowed;
    uint64_t borrowed_bytes;
    // For the tests, or null: room for `boundary_capacity` of the chunks' boundaries, which lane 0 copies there (as many
    // as fit, of ExecutableResult.chunks + 1).
    uint64_t* boundaries;
    uint64_t boundary_capacity;
    // Incremental daemon: optional per-atom slot sizes (indexed by AtomId; 0, or less than the atom's size, for none),
    // the bytes the layout reserves for an atom that may grow in place, in a link-order run or out of one (#5843), and
    // optional capture destination for the emitted layout, hashes, and patch state.
    // The sizes are a column of the link's atoms: when the write reorders the atoms (executable_bound_sections), it
    // reorders them too, in place, so that each stays its atom's (#5397).
    uint64_t* slot_sizes;
    // Or null: room for link->atoms.count ids, where the write puts each atom's new id by its id before the write (the
    // identity unless executable_bound_sections reorders the atoms), for a caller that keeps atom ids of its own, as
    // an importer's section map does (#5397).
    AtomId* atom_places;
    struct ExecutableCapture* capture;
    // Caller guarantees every name in link->names has no interior NUL bytes within its declared length.
    bool names_nul_free;
    // --hash-style: 0 for .gnu.hash only (the writer's default, as lld writes), 1 for .hash only (SysV),
    // 2 for both (DT_HASH and DT_GNU_HASH), as GNU ld's --hash-style=sysv|both ask.
    uint8_t hash_style;
    // -m elf_i386: a 32-bit output (the scripted writer's Elf32 emission; inputs were widened at import).
    bool elf32;

    // --emit-relocs: after the layout, write each kept section's imported relocations back as .rela.<name>
    // sections rewritten against the output's symbols (linker/write_impl.c's script layout). Only fixups imported
    // from other objects carry an ELF type to write; synthesized ones are skipped.
    bool emit_relocs;
};

// A CIE of an .eh_frame atom that lost one to the pool (ExecutableOptions.pool_cies): where it is in the atom, the bytes
// of its record, and the image offset of the CIE that its FDEs point to, which is its own if it stayed.
typedef struct ExecutableCaptureCie ExecutableCaptureCie;
struct ExecutableCaptureCie
{
    uint32_t offset;
    uint32_t length;
    uint32_t place;
    bool dropped;
};

typedef struct ExecutableCapture ExecutableCapture;
struct ExecutableCapture
{
    Arena* arena;
    bool captured;
    bool pie;
    bool scope_imports;
    bool scope_static;
    bool checked;
    bool crt;
    bool has_build_id;
    bool has_tls;
    uint32_t section_count;
    uint32_t section_header_count;
    uint32_t chunk_count;
    uint32_t atom_count;
    uint32_t symbol_count;
    uint32_t selected_symbol_count;
    uint32_t symtab_local_count;
    uint32_t lane_count;
    uint32_t words_per_lane;
    uint32_t relaxed_symbol;
    uint32_t symbolic_mode;
    uint64_t file_size;
    uint64_t header_bytes;
    uint64_t image_base;
    uint64_t entry_address;
    uint64_t tls_alignment;
    uint64_t tls_size;
    uint64_t tls_block;
    uint64_t tlsld_slot;
    uint64_t got_offset;
    uint64_t got_address;
    uint64_t shstrtab_offset;
    uint64_t shstrtab_size;
    uint64_t section_headers_offset;
    uint64_t build_id_digest_offset;
    uint64_t* section_offsets;
    uint64_t* section_addresses;
    uint64_t* section_sizes;
    uint32_t* section_indices;
    uint64_t* chunk_boundaries;
    uint8_t* chunk_hashes;
    uint64_t* atom_file_offsets;
    uint64_t* atom_addresses;
    uint64_t* atom_padded_sizes;
    // With ExecutableOptions.pool_cies, each atom's bytes in the output, which an .eh_frame atom that lost a CIE has
    // fewer of than its size; null without it.
    uint64_t* atom_kept_sizes;
    // And the CIEs of each such atom, in the atom's order: atom a's are cies[cie_begin[a]] to cies[cie_begin[a + 1] - 1].
    uint32_t* cie_begin;
    ExecutableCaptureCie* cies;
    uint64_t* debug_addresses;
    uint64_t* far_addresses;
    uint32_t* tlsgd_slots;
    uint32_t* got_slots;
    uint32_t* references;
    uint64_t* dynamic_bits;
    uint64_t* dynamic_list_bits;
    uint64_t dynamic_list_words;
    uint64_t* canonical_bits;
    uint64_t* relaxable_bits;
    // The symbols that have stubs, or null in an image without any.
    uint64_t* stub_bits;
    uint32_t* selected_symbol_ids;
    uint32_t* symbol_symtab_index;
};

typedef struct ExecutableResult ExecutableResult;
struct ExecutableResult
{
    ExecutableError error;
    // What the error is about, when it is about one of them.
    AtomId atom;
    SymbolId symbol;
    FixupId fixup;
    // What the error is specifically (ExecutableCause), and the value and limit it compares, or the phase that failed
    // for EXECUTABLE_ERROR_MEMORY.
    ExecutableCause cause;
    ExecutablePhase phase;
    uint64_t value;
    uint64_t limit;
    // For EXECUTABLE_ERROR_FILE: the call that failed, and its errno.
    const char* call;
    int system_error;
    ExecutableWrite write;
    uint64_t file_size;
    uint64_t image_size;
    uint64_t chunks;
    uint64_t got_slots;
    // A dynamic PIE's dynamic symbols (but the null one), .rela.dyn's relocations (RELATIVE ones among them), the
    // RELATIVE relocations that .relr.dyn holds and its words, and the stubs.
    uint64_t dynamic_symbols;
    uint64_t relocations;
    uint64_t relative_relocations;
    uint64_t relr_relocations;
    uint64_t relr_words;
    uint64_t stubs;
    // The FDEs that .eh_frame_hdr's table indexes, and whether their entries came out sorted in .eh_frame's order, so
    // that the table didn't need its sort.
    uint64_t fdes;
    bool fdes_in_order;
    uint8_t build_id[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
    // CLOCK_MONOTONIC in nanoseconds when executable_write started, and when each phase ended, on lane 0.
    uint64_t start_time;
    uint64_t phase_times[EXECUTABLE_PHASES];
};

// Lays out the link, fills its linker columns, patches its atoms' bytes and writes the executable to options->path.
// Every lane of the calling thread's group calls it, with the same arguments, and it returns once the file is written
// and closed, with the same value on every lane: whether it succeeded. Lane 0 fills *result; read it after the call.
// The link must have passed link_check, and must not change while it runs.
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DYNAMIC || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
BUSTER_LINKER_ENTRY BUSTER_MAYBE_UNUSED bool executable_write(Link* link, const ExecutableOptions* options, ExecutableResult* result);
#else
BUSTER_MAYBE_UNUSED bool executable_write(Link* link, const ExecutableOptions* options, ExecutableResult* result);
#endif

// The writer's clock, which its phases read (linker/write_impl.c) and its benchmark: a unit that has neither has no
// call.
static BUSTER_MAYBE_UNUSED uint64_t executable_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

// ---------------------------------------------------------------------------------------------------------------------
// The chunk hash
//
// 128 bits of a byte stream that arrives in pieces: the same however the stream is cut. BUSTER_EXECUTABLE_HASH_LANES
// ZMM accumulators take the stream's 64-byte blocks in turn, block i going to accumulator i % 8, each block as the round
// key of one AES round of its accumulator and then one more round with a constant key; a partial last block is padded
// with zeros. Then the accumulators are folded into one with AES rounds in order, the length goes in, and its four
// 128-bit lanes are folded into one. On the 9700X it hashes a 256 KB chunk in L2 at 257 GB/s, as fast as reading it
// (docs/object-writer-and-linker.md, "Patching and writing"). It isn't a cryptographic hash: a build ID only has to
// tell builds apart.

#define BUSTER_EXECUTABLE_HASH_LANES 8
#define BUSTER_EXECUTABLE_HASH_BLOCK_BYTES 64
#define BUSTER_EXECUTABLE_HASH_STRIDE_BYTES (BUSTER_EXECUTABLE_HASH_LANES * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)

typedef struct ExecutableHash ExecutableHash;
struct ExecutableHash
{
    __m512i accumulators[BUSTER_EXECUTABLE_HASH_LANES];
    // The stream's bytes after its last whole block.
    uint8_t carry[BUSTER_EXECUTABLE_HASH_BLOCK_BYTES];
    uint64_t length;
};

// The first 48 outputs of splitmix64 from state 0: the accumulators' starting values (qwords 0 to 31), the round key
// (32 to 39) and the length's key (40 to 47).
static const uint64_t executable_hash_constants[48] __attribute__((aligned(64))) = {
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

static inline void executable_hash_begin(ExecutableHash* hash)
{
    for (uint32_t i = 0; i < BUSTER_EXECUTABLE_HASH_LANES; i += 1)
    {
        const __m512i start = _mm512_load_si512(executable_hash_constants + 8 * (i % 4));
        hash->accumulators[i] = _mm512_xor_si512(start, _mm512_set1_epi64((long long)(i + 1)));
    }
    hash->length = 0;
}

static __m512i executable_hash_key(void)
{
    return _mm512_load_si512(executable_hash_constants + 32);
}

static __m512i executable_hash_round(__m512i accumulator, __m512i block, __m512i key)
{
    return _mm512_aesenc_epi128(_mm512_aesenc_epi128(accumulator, block), key);
}

// Whole strides of 8 blocks from `bytes`, the first going to accumulator 0: the stream is at a stride's start. The
// accumulators stay in registers.
static void executable_hash_strides(ExecutableHash* hash, const uint8_t* bytes, uint64_t strides)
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
static void executable_hash_block(ExecutableHash* hash, const uint8_t* bytes, uint64_t block)
{
    const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
    hash->accumulators[i] = executable_hash_round(hash->accumulators[i], _mm512_loadu_si512(bytes), executable_hash_key());
}

// The next `length` bytes of the stream. Every load is within the bytes, or within the carry.
static inline void executable_hash_bytes(ExecutableHash* hash, const uint8_t* bytes, uint64_t length)
{
    uint64_t used = 0;
    const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
    if (carried != 0)
    {
        const uint64_t room = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
        used = length < room ? length : room;
        memcpy(hash->carry + carried, bytes, used);
        if (used == room)
        {
            executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        }
    }
    uint64_t block = (hash->length + used) / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
    // Single blocks up to a stride's start, whole strides, then single blocks again.
    while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
    {
        executable_hash_block(hash, bytes + used, block);
        used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        block += 1;
    }
    const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
    executable_hash_strides(hash, bytes + used, strides);
    used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
    block += strides * BUSTER_EXECUTABLE_HASH_LANES;
    while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        executable_hash_block(hash, bytes + used, block);
        used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        block += 1;
    }
    memcpy(hash->carry + (hash->length + used) % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES, bytes + used, length - used);
    hash->length += length;
}

// Hashes and non-temporally streams 64-byte-aligned `src` to `dest`, equivalent to executable_hash_bytes on a fresh hash
// followed by copying `src` to `dest`. Both `dest` and `src` must be 64-byte aligned and `hash->length == 0`.
static inline void executable_hash_stream_aligned(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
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
    const uint64_t strides = length / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
    for (uint64_t i = 0; i < strides; i += 1)
    {
        const uint8_t* stride = src + i * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        uint8_t* out = dest + i * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        const __m512i b0 = _mm512_load_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b1 = _mm512_load_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b2 = _mm512_load_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b3 = _mm512_load_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        a0 = executable_hash_round(a0, b0, key);
        a1 = executable_hash_round(a1, b1, key);
        a2 = executable_hash_round(a2, b2, key);
        a3 = executable_hash_round(a3, b3, key);
        _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
        _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
        _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
        _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
        const __m512i b4 = _mm512_load_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b5 = _mm512_load_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b6 = _mm512_load_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b7 = _mm512_load_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        a4 = executable_hash_round(a4, b4, key);
        a5 = executable_hash_round(a5, b5, key);
        a6 = executable_hash_round(a6, b6, key);
        a7 = executable_hash_round(a7, b7, key);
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
    uint64_t used = strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
    uint64_t block = strides * BUSTER_EXECUTABLE_HASH_LANES;
    while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const __m512i v = _mm512_load_si512(src + used);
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
        memcpy(dest + used, src + used, tail);
    }
    hash->length = length;
}

// Copies `src` to `dest` via non-temporal 64-byte stores for aligned 64-byte interior blocks.
static inline void executable_stream_copy(uint8_t* dest, const uint8_t* src, uint64_t length)
{
    const uint64_t misalign = (uint64_t)((uintptr_t)dest & 63);
    const uint64_t head = misalign == 0 ? 0 : 64 - misalign;
    if (length < head + 64)
    {
        if (length != 0)
        {
            memcpy(dest, src, length);
        }
    }
    else
    {
        if (head != 0)
        {
            memcpy(dest, src, head);
        }
        uint64_t offset = head;
        const uint64_t limit = head + ((length - head) & ~UINT64_C(63));
        while (offset + 256 <= limit)
        {
            const __m512i v0 = _mm512_loadu_si512(src + offset + 0 * 64);
            const __m512i v1 = _mm512_loadu_si512(src + offset + 1 * 64);
            const __m512i v2 = _mm512_loadu_si512(src + offset + 2 * 64);
            const __m512i v3 = _mm512_loadu_si512(src + offset + 3 * 64);
            _mm512_stream_si512((void*)(dest + offset + 0 * 64), v0);
            _mm512_stream_si512((void*)(dest + offset + 1 * 64), v1);
            _mm512_stream_si512((void*)(dest + offset + 2 * 64), v2);
            _mm512_stream_si512((void*)(dest + offset + 3 * 64), v3);
            offset += 256;
        }
        while (offset < limit)
        {
            const __m512i v = _mm512_loadu_si512(src + offset);
            _mm512_stream_si512((void*)(dest + offset), v);
            offset += 64;
        }
        if (limit < length)
        {
            memcpy(dest + limit, src + limit, length - limit);
        }
    }
}

// Hashes and non-temporally streams `src` into mapped `dest`, advancing an active chunk hash across tiles.
// Produces the exact same hash as executable_hash_bytes(hash, src, length) followed by memcpy(dest, src, length).
static inline void executable_hash_stream_continue(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    if ((((uintptr_t)dest ^ hash->length) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 && length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t head = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            memcpy(hash->carry + carried, src, head);
            memcpy(dest, src, head);
            executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            hash->length += head;
            dest += head;
            src += head;
            length -= head;
        }
        const __m512i key = executable_hash_key();
        uint64_t used = 0;
        uint64_t block = hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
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
            a0 = executable_hash_round(a0, b0, key);
            a1 = executable_hash_round(a1, b1, key);
            a2 = executable_hash_round(a2, b2, key);
            a3 = executable_hash_round(a3, b3, key);
            _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
            _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
            _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
            _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
            const __m512i b4 = _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b5 = _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b6 = _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b7 = _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            a4 = executable_hash_round(a4, b4, key);
            a5 = executable_hash_round(a5, b5, key);
            a6 = executable_hash_round(a6, b6, key);
            a7 = executable_hash_round(a7, b7, key);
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
            memcpy(dest + used, src + used, tail);
        }
        hash->length += length;
    }
    else
    {
        executable_hash_bytes(hash, src, length);
        executable_stream_copy(dest, src, length);
    }
}

// Hashes and non-temporally streams `length` bytes from `src` to `dest` in one pass, handling arbitrary `dest` alignment
// and partial-block `hash->carry` mismatches via VBMI permute.
static void executable_hash_stream_unaligned(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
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

// Hashes `length` repeated `fill` bytes into `hash` in registers without reading a fill table.
static inline void executable_hash_fill_bytes(ExecutableHash* hash, uint8_t fill, uint64_t length)
{
    if (length != 0)
    {
        uint64_t used = 0;
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t room = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            used = length < room ? length : room;
            memset(hash->carry + carried, fill, used);
            if (used == room)
            {
                executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            }
        }
        uint64_t block = (hash->length + used) / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        const __m512i key = executable_hash_key();
        const __m512i v = _mm512_set1_epi8((char)fill);
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
        {
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        if (strides != 0)
        {
            __m512i a0 = hash->accumulators[0];
            __m512i a1 = hash->accumulators[1];
            __m512i a2 = hash->accumulators[2];
            __m512i a3 = hash->accumulators[3];
            __m512i a4 = hash->accumulators[4];
            __m512i a5 = hash->accumulators[5];
            __m512i a6 = hash->accumulators[6];
            __m512i a7 = hash->accumulators[7];
#pragma clang loop unroll(disable)
            for (uint64_t s = 0; s < strides; s += 1)
            {
                a0 = executable_hash_round(a0, v, key);
                a1 = executable_hash_round(a1, v, key);
                a2 = executable_hash_round(a2, v, key);
                a3 = executable_hash_round(a3, v, key);
                a4 = executable_hash_round(a4, v, key);
                a5 = executable_hash_round(a5, v, key);
                a6 = executable_hash_round(a6, v, key);
                a7 = executable_hash_round(a7, v, key);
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
        }
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        if (length > used)
        {
            memset(hash->carry + (hash->length + used) % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES, fill, length - used);
        }
        hash->length += length;
    }
}

// Hashes `length` bytes of `fill` into `hash` and fills `dest` (using aligned 64-byte non-temporal stores when
// `non_temporal` is true).
static inline void executable_hash_stream_fill(ExecutableHash* hash, uint8_t* dest, uint8_t fill, uint64_t length, bool non_temporal)
{
    if (length != 0)
    {
        executable_hash_fill_bytes(hash, fill, length);
        const uint64_t head = (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - ((uint64_t)(uintptr_t)dest & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1))) &
                              (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1);
        const __m512i v = _mm512_set1_epi8((char)fill);
        if (length < head + BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            if (length <= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
            {
                _mm512_mask_storeu_epi8(dest, _bzhi_u64(~0ull, (uint32_t)length), v);
            }
            else
            {
                memset(dest, fill, length);
            }
        }
        else
        {
            if (head != 0)
            {
                _mm512_mask_storeu_epi8(dest, _bzhi_u64(~0ull, (uint32_t)head), v);
            }
            uint64_t offset = head;
            const uint64_t limit = head + ((length - head) & ~UINT64_C(63));
            if (non_temporal)
            {
                while (offset + 256 <= limit)
                {
                    _mm512_stream_si512((void*)(dest + offset + 0 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 1 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 2 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 3 * 64), v);
                    offset += 256;
                }
                while (offset < limit)
                {
                    _mm512_stream_si512((void*)(dest + offset), v);
                    offset += 64;
                }
            }
            else
            {
                while (offset + 256 <= limit)
                {
                    _mm512_store_si512((void*)(dest + offset + 0 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 1 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 2 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 3 * 64), v);
                    offset += 256;
                }
                while (offset < limit)
                {
                    _mm512_store_si512((void*)(dest + offset), v);
                    offset += 64;
                }
            }
            if (limit < length)
            {
                _mm512_mask_storeu_epi8(dest + limit, _bzhi_u64(~0ull, (uint32_t)(length - limit)), v);
            }
        }
    }
}

// Single-pass AVX-512 load + AES hash + temporal stores for unpatched mapped chunks on freshly populated pages.
static inline void executable_hash_copy_regular(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    if (length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t head = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            memcpy(hash->carry + carried, src, head);
            memcpy(dest, src, head);
            executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            hash->length += head;
            dest += head;
            src += head;
            length -= head;
        }
        const __m512i key = executable_hash_key();
        uint64_t used = 0;
        uint64_t block = hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
        {
            const __m512i v = _mm512_loadu_si512(src + used);
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            _mm512_storeu_si512((void*)(dest + used), v);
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
            _mm512_storeu_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
            _mm512_storeu_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
            _mm512_storeu_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
            _mm512_storeu_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
            _mm512_storeu_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
            _mm512_storeu_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
            _mm512_storeu_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
            _mm512_storeu_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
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
            _mm512_storeu_si512((void*)(dest + used), v);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        const uint64_t tail = length - used;
        if (tail != 0)
        {
            memcpy(hash->carry, src + used, tail);
            memcpy(dest + used, src + used, tail);
        }
        hash->length += length;
    }
    else
    {
        executable_hash_bytes(hash, src, length);
        if (length != 0)
        {
            memcpy(dest, src, length);
        }
    }
}

// Dispatches 1-pass chunk hash+write onto regular stores, aligned/continued non-temporal stores, or arbitrary VBMI stream.
BUSTER_INLINE void executable_hash_stream_any(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length, bool non_temporal)
{
    if (!non_temporal)
    {
        executable_hash_copy_regular(hash, dest, src, length);
    }
    else if (hash->length == 0 && (((uintptr_t)dest | (uintptr_t)src) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 &&
             length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        executable_hash_stream_aligned(hash, dest, src, length);
    }
    else if ((((uintptr_t)dest ^ hash->length) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 && length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        executable_hash_stream_continue(hash, dest, src, length);
    }
    else
    {
        executable_hash_stream_unaligned(hash, dest, src, length);
    }
}

static inline void executable_hash_end(ExecutableHash* hash, uint8_t* output)
{
    const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
    if (carried != 0)
    {
        memset(hash->carry + carried, 0, BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried);
        executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
    }
    __m512i x = hash->accumulators[0];
    for (uint32_t i = 1; i < BUSTER_EXECUTABLE_HASH_LANES; i += 1)
    {
        x = _mm512_aesenc_epi128(x, hash->accumulators[i]);
    }
    const __m512i length_key = _mm512_xor_si512(_mm512_load_si512(executable_hash_constants + 40), _mm512_set1_epi64((long long)hash->length));
    x = _mm512_aesenc_epi128(_mm512_aesenc_epi128(x, length_key), executable_hash_key());
    const __m128i key = _mm512_castsi512_si128(executable_hash_key());
    __m128i folded = _mm512_castsi512_si128(x);
    folded = _mm_aesenc_si128(folded, _mm512_extracti32x4_epi32(x, 1));
    folded = _mm_aesenc_si128(folded, _mm512_extracti32x4_epi32(x, 2));
    folded = _mm_aesenc_si128(folded, _mm512_extracti32x4_epi32(x, 3));
    folded = _mm_aesenclast_si128(_mm_aesenc_si128(folded, key), key);
    _mm_storeu_si128((__m128i*)output, folded);
}

// SHA-1 (FIPS 180-1) and MD5 (RFC 1321), scalar streaming digests for --build-id=sha1/=md5 (#5044): computed once
// per link over the output, so the writer's vector hash does not apply. Neither is a security boundary here.
typedef struct ExecutableSha1 ExecutableSha1;
struct ExecutableSha1
{
    uint32_t state[5];
    uint8_t block[64];
    uint64_t length;
    uint32_t queued;
};

static void executable_sha1_block(uint32_t* state, const uint8_t* block)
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

static inline void executable_sha1_begin(ExecutableSha1* sha1)
{
    *sha1 = (ExecutableSha1){
        .state = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u },
    };
}

static inline void executable_sha1_bytes(ExecutableSha1* sha1, const uint8_t* bytes, uint64_t length)
{
    sha1->length += length;
    while (length != 0)
    {
        const uint32_t room = 64 - sha1->queued;
        const uint32_t take = length < room ? (uint32_t)length : room;
        memcpy(sha1->block + sha1->queued, bytes, take);
        sha1->queued += take;
        bytes += take;
        length -= take;
        if (sha1->queued == 64)
        {
            executable_sha1_block(sha1->state, sha1->block);
            sha1->queued = 0;
        }
    }
}

static inline void executable_sha1_end(ExecutableSha1* sha1, uint8_t* output)
{
    const uint64_t bits = sha1->length * 8;
    const uint8_t mark = 0x80;
    executable_sha1_bytes(sha1, &mark, 1);
    const uint8_t zero = 0;
    while (sha1->queued != 56)
    {
        executable_sha1_bytes(sha1, &zero, 1);
    }
    uint8_t tail[8];
    for (uint32_t i = 0; i < 8; i += 1)
    {
        tail[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    executable_sha1_bytes(sha1, tail, 8);
    for (uint32_t i = 0; i < 5; i += 1)
    {
        output[4 * i] = (uint8_t)(sha1->state[i] >> 24);
        output[4 * i + 1] = (uint8_t)(sha1->state[i] >> 16);
        output[4 * i + 2] = (uint8_t)(sha1->state[i] >> 8);
        output[4 * i + 3] = (uint8_t)sha1->state[i];
    }
}

typedef struct ExecutableMd5 ExecutableMd5;
struct ExecutableMd5
{
    uint32_t state[4];
    uint8_t block[64];
    uint64_t length;
    uint32_t queued;
};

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

static void executable_md5_block(uint32_t* state, const uint8_t* block)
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

static inline void executable_md5_begin(ExecutableMd5* md5)
{
    *md5 = (ExecutableMd5){
        .state = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u },
    };
}

static inline void executable_md5_bytes(ExecutableMd5* md5, const uint8_t* bytes, uint64_t length)
{
    md5->length += length;
    while (length != 0)
    {
        const uint32_t room = 64 - md5->queued;
        const uint32_t take = length < room ? (uint32_t)length : room;
        memcpy(md5->block + md5->queued, bytes, take);
        md5->queued += take;
        bytes += take;
        length -= take;
        if (md5->queued == 64)
        {
            executable_md5_block(md5->state, md5->block);
            md5->queued = 0;
        }
    }
}

static inline void executable_md5_end(ExecutableMd5* md5, uint8_t* output)
{
    const uint64_t bits = md5->length * 8;
    const uint8_t mark = 0x80;
    executable_md5_bytes(md5, &mark, 1);
    const uint8_t zero = 0;
    while (md5->queued != 56)
    {
        executable_md5_bytes(md5, &zero, 1);
    }
    uint8_t tail[8];
    for (uint32_t i = 0; i < 8; i += 1)
    {
        tail[i] = (uint8_t)(bits >> (8 * i));
    }
    executable_md5_bytes(md5, tail, 8);
    for (uint32_t i = 0; i < 4; i += 1)
    {
        output[4 * i] = (uint8_t)md5->state[i];
        output[4 * i + 1] = (uint8_t)(md5->state[i] >> 8);
        output[4 * i + 2] = (uint8_t)(md5->state[i] >> 16);
        output[4 * i + 3] = (uint8_t)(md5->state[i] >> 24);
    }
}

// The sections' names, types and flags, for .shstrtab and the section headers.
static const char* const executable_section_names[EXECUTABLE_SECTION_COUNT] = {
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

// .shstrtab's bytes: room for every fixed section's name, note sections', identifier-named runs' and
// --emit-relocs' per-run .rela names with their NULs, which executable_lay_out refuses a layout past.
#define BUSTER_EXECUTABLE_SHSTRTAB_BYTES 8192

// .eh_frame_hdr's first 12 bytes: version 1; the encodings of .eh_frame's address (pc-relative sdata4), of the count
// (udata4) and of the table's entries (datarel sdata4: from the header's start); .eh_frame's address and the count.
// Then the table, two int32 per FDE: its function's initial location and its own address.
#define BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES 12
#define BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA4 0x1b
#define BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA8 0x1c
#define BUSTER_EXECUTABLE_EH_PE_UDATA4 0x03
#define BUSTER_EXECUTABLE_EH_PE_DATAREL_SDATA4 0x3b
// The CIEs an atom's walk keeps in its vector register (and the most an atom pools); further CIEs spill to the overflow index.
#define BUSTER_EXECUTABLE_EH_FRAME_CIES 8
// An FDE's distance back to its CIE, between its length and its pc_begin.
#define BUSTER_EXECUTABLE_CIE_POINTER_BYTES 4

static uint32_t executable_load32(const uint8_t* bytes)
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
static uint32_t executable_cie_fde_width(const uint8_t* bytes, uint64_t cie, uint32_t length)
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

static BUSTER_MAYBE_UNUSED bool executable_cie_indexable(const uint8_t* bytes, uint64_t cie, uint32_t length)
{
    return executable_cie_fde_width(bytes, cie, length) != 0;
}

#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_DYNAMIC || BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
#include <buster/linker/write_impl.c>
#endif
