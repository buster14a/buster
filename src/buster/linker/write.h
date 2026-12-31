// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Lays out, patches and writes an executable.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/script.h>
#include <elf.h>
#include <string.h>

#define BUSTER_EXECUTABLE_PAGE_LOG2 12
// The largest atom alignment the layout buckets (#5029): 2 MiB, past a page's 4096.
#define BUSTER_EXECUTABLE_MAX_ALIGNMENT_LOG2 21

// The largest atom, and the largest TLS block: every offset from the thread pointer, from minus the block's size up to
// 0, fits in int32. .tbss takes no address space, so the image's limit doesn't bound the block. A zero-fill .bss atom may
// be larger, up to the image's bound: its size needs no address reach of its own, only room after the image.
#define BUSTER_EXECUTABLE_MAX_ATOM_BYTES (1ull << 31)

#define BUSTER_EXECUTABLE_INT3 0xcc

// The build ID's hash, and its note: Elf64_Nhdr, "GNU" and its NUL, and the hash. BUSTER_EXECUTABLE_NOTE_BYTES is
// the default style's note; a --build-id style's descriptor may be longer (#5044), up to the max the note buffer holds.
#define BUSTER_EXECUTABLE_BUILD_ID_BYTES 16
#define BUSTER_EXECUTABLE_BUILD_ID_NONE 5
#define BUSTER_EXECUTABLE_BUILD_ID_MAX_BYTES 1024

#define BUSTER_EXECUTABLE_NOTE_MAX_BYTES (sizeof(Elf64_Nhdr) + 4 + BUSTER_EXECUTABLE_BUILD_ID_MAX_BYTES)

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
    // For EXECUTABLE_ERROR_FILE: the call that failed, and its error.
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
extern const uint64_t executable_hash_constants[48] __attribute__((aligned(64)));

static inline void executable_hash_begin(ExecutableHash* hash)
{
    for (uint32_t i = 0; i < BUSTER_EXECUTABLE_HASH_LANES; i += 1)
    {
        const __m512i start = _mm512_load_si512(executable_hash_constants + 8 * (i % 4));
        hash->accumulators[i] = _mm512_xor_si512(start, _mm512_set1_epi64((long long)(i + 1)));
    }
    hash->length = 0;
}

__m512i executable_hash_key(void);

void executable_hash_strides(ExecutableHash* hash, const uint8_t* bytes, uint64_t strides);

void executable_hash_block(ExecutableHash* hash, const uint8_t* bytes, uint64_t block);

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

void executable_sha1_block(uint32_t* state, const uint8_t* block);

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

void executable_md5_block(uint32_t* state, const uint8_t* block);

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

// .shstrtab's bytes: room for every fixed section's name, note sections', identifier-named runs' and
// --emit-relocs' per-run .rela names with their NULs, which executable_lay_out refuses a layout past.
#define BUSTER_EXECUTABLE_SHSTRTAB_BYTES 8192

#define BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA4 0x1b
#define BUSTER_EXECUTABLE_EH_PE_PCREL_SDATA8 0x1c

uint32_t executable_load32(const uint8_t* bytes);

bool executable_cie_indexable(const uint8_t* bytes, uint64_t cie, uint32_t length);

uint64_t executable_align(uint64_t value, uint64_t alignment);

// ---------------------------------------------------------------------------------------------------------------------
// Patching
//
// What the patch reads: the fixup columns, the symbols' references, sizes and GOT slots, and where the GOT is. Most
// fixups are CALL and PC32: S + A - P into 4 bytes, S being the target's reference. Vector compares of an atom's kinds,
// 64 at a time, find its others (any other kind, or a wide addend). An atom without them goes through
// executable_patch_pc32, a loop built for CALL and PC32 alone (0.37 ns a fixup in L1 on the 9700X, against 0.48 with a
// branch on the kind per fixup and 0.60 with a range check of each value). An atom with them goes through
// executable_patch_mixed, which takes each fixup by its kind, CALL and PC32 inline and the others through
// executable_patch_other, once each (docs/object-writer-and-linker.md, "Patching and writing", has the variants it was
// chosen over). Neither checks a CALL's or PC32's S + A - P: executable_write does that once for every fixup, from the
// largest addend, the image's size and the farthest absolute symbols, and runs every fixup through
// executable_patch_other when it can't rule out a value outside int32.

typedef struct ExecutablePatch ExecutablePatch;
struct ExecutablePatch
{
    const uint32_t* offsets;
    const SymbolId* targets;
    const int32_t* addends;
    const uint8_t* kinds;
    const int64_t* wide_addends;
    const uint32_t* reference;
    // Full addresses of the symbols whose image offset doesn't fit a signed 32-bit reference, for the 64-bit and
    // GOT-mediated fixups that can reach them; null when no symbol is far.
    const uint64_t* far_addresses;
    const uint32_t* got_slots;
    // The TLS pairs' slots (executable_pair_slot), by symbol and independently of initial-exec slots: a shared library's,
    // and a dynamic executable's for the descriptors that don't relax; null without pairs.
    const uint32_t* tlsgd_slots;
    uint64_t tlsld_slot;
    uint64_t tls_block;
    const uint64_t* sizes;
    // The image's base address (BUSTER_EXECUTABLE_BASE, or 0 for a dynamic PIE) and the GOT's image offset.
    uint64_t base;
    uint64_t got;
    // With the static runtime and in a dynamic PIE, the link's __tls_get_addr, or 0: each call of it that follows a
    // general- or local-dynamic access (executable_relaxed_call) is the access's, which its relaxation consumes
    // (executable_relax_tls); a dynamic PIE's other calls of it are an import's.
    SymbolId relaxed;
    // A dynamic executable's bitset of its dynamic symbols, whose general-dynamic accesses relax to initial-exec and
    // whose TLS descriptors take the loader's GOT slot, or 0.
    const uint64_t* imports;
    // A static executable's TLSDESC accesses all relax to local-exec (#5579).
    bool tlsdesc_local;
    // The bitset of the symbols that the GOT's loads and calls relax to (executable_relaxes), or 0 for none.
    const uint64_t* relaxable;
    // A position-dependent dynamic executable's bitset of its dynamic symbols, whose ABS64 fields take address 0, or 0:
    // the loader's relocation fills such a field in an atom it writes whatever the field holds, and one elsewhere is a
    // weak reference to nothing's (executable_is_refused refuses an import's), which GNU ld and lld leave at 0 there,
    // where a stub's address could stand for the symbol (executable_reduce_got). The canonical PLT entries among them
    // keep their stub's address in non-writable fields (#5555).
    uint64_t* canonical;
    const uint64_t* zero_abs64;
    // Whether every fixup goes through executable_patch_other, which checks each value's range.
    bool checked;
};

FixupId executable_patch_range(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end);

// Dedicated buckets for allocated identifier-named runs (#6760), one per class, laid out immediately after their
// class's default section inside the same segment so their section headers are strictly disjoint and in address order.
typedef enum ExecutableNamedSlot
{
    EXECUTABLE_NAMED_RODATA,
    EXECUTABLE_NAMED_TEXT,
    EXECUTABLE_NAMED_TDATA,
    EXECUTABLE_NAMED_TBSS,
    EXECUTABLE_NAMED_DATA_RELRO,
    EXECUTABLE_NAMED_DATA,
    EXECUTABLE_NAMED_BSS,
    EXECUTABLE_NAMED_COUNT,
} ExecutableNamedSlot;

#define BUSTER_EXECUTABLE_ALIGNMENTS (BUSTER_EXECUTABLE_PAGE_LOG2 + 1)
// One bucket per class past the ordinary alignments (#5029): atoms aligned past a page (to 2^21) go in
// their class's bucket after its ordinary ones, padded to the largest alignment, so a bucket index stays
// a byte (BUSTER_EXECUTABLE_BUCKETS below).
#define BUSTER_EXECUTABLE_BUCKET_STRIDE (BUSTER_EXECUTABLE_ALIGNMENTS + 1)
#define BUSTER_EXECUTABLE_NORMAL_BUCKETS ((BUSTER_LINK_CLASS_COUNT - 1) * BUSTER_EXECUTABLE_BUCKET_STRIDE)
// A .bss atom large enough to carry the image past the 32-bit references' reach goes after the ordinary .bss buckets,
// in a bucket per alignment of its own: it needs address space but no bytes, and the atoms before it (the runtime's, at
// ordinary sizes) must stay in that reach.
#define BUSTER_EXECUTABLE_OVERSIZED_BUCKETS BUSTER_EXECUTABLE_NORMAL_BUCKETS
// A read-only atom whose input section is a .note one goes in a note bucket, one per alignment after the oversized .bss
// ones (executable_bound_sections marks it), each the bytes of a note section of its own (executable_note_section).
// Every ordinary bucket's alignment is BUSTER_EXECUTABLE_PAGE_LOG2 less its index's remainder by
// BUSTER_EXECUTABLE_ALIGNMENTS, a class's big bucket's the largest alignment, and the last bucket's index
// plus one fits ExecutableShared.bound's byte.
// -dT's inserted note sections (#5033) have one bucket each, after the oversized .bss ones and before the
// note buckets, in script order (EXECUTABLE_SECTION_INSERTED_NOTE): executable_bound_sections marks them.
#define BUSTER_EXECUTABLE_INSERTED_BUCKETS BUSTER_EXECUTABLE_INSERTED_NOTES
#define BUSTER_EXECUTABLE_NOTE_BUCKETS (BUSTER_EXECUTABLE_OVERSIZED_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS + BUSTER_EXECUTABLE_INSERTED_BUCKETS)
// A non-alloc input section's run (#5199: __llvm_covfun and kin, executable_atom_is_nonalloc) goes in one bucket
// after the note buckets, which the layout places after every loaded segment: in the file, under its run's own
// section header, but at no address of the image and under no program header.
#define BUSTER_EXECUTABLE_NONALLOC_BUCKET (BUSTER_EXECUTABLE_NOTE_BUCKETS + BUSTER_EXECUTABLE_ALIGNMENTS)
// A bucket per insertion point (ExecutableInsertPoint, #5848), which the layout places at its point.
#define BUSTER_EXECUTABLE_INSERT_BUCKETS (BUSTER_EXECUTABLE_NONALLOC_BUCKET + 1)
// A bucket per named-run class (ExecutableNamedSlot, #6760), placed immediately after its class's section.
#define BUSTER_EXECUTABLE_NAMED_BUCKETS (BUSTER_EXECUTABLE_INSERT_BUCKETS + EXECUTABLE_INSERT_COUNT)
#define BUSTER_EXECUTABLE_BUCKETS (BUSTER_EXECUTABLE_NAMED_BUCKETS + EXECUTABLE_NAMED_COUNT)
_Static_assert(BUSTER_EXECUTABLE_BUCKETS <= UINT8_MAX, "a bucket plus one fits ExecutableShared.bound's byte");

bool executable_class_is_ordered(uint8_t class, bool crt);

uint32_t executable_alignment_log2(uint8_t class, uint8_t alignment_log2, uint64_t size, bool crt);

// A piece of the file: an atom's bytes, or bytes of the linker's own (atom 0), among them a producer's debug section's
// part (`part`: its index in ExecutableDebugSections.parts plus 1, 0 for any other piece), whose bytes are only read
// (an output written in order has the writer's copy of them: executable_debug_copies).
typedef struct ExecutablePiece ExecutablePiece;
struct ExecutablePiece
{
    uint64_t offset;
    uint64_t size;
    uint8_t* bytes;
    AtomId atom;
    uint32_t part;
};

_Static_assert(sizeof(ExecutablePiece) == 32, "four 64-bit lanes a piece, for executable_store_pieces");

// A CIE of an .eh_frame atom, `length` bytes from `offset` with its length field, and the fixups in it (see "Pooling
// CIEs"). `id` is the place of the first one like it among the link's distinct ones, `first` whether it is that one, and
// `dropped` whether its atom loses it.
typedef struct ExecutableCie ExecutableCie;
struct ExecutableCie
{
    AtomId atom;
    uint32_t offset;
    uint32_t length;
    FixupId fixup;
    uint32_t fixup_count;
    uint32_t hash;
    uint32_t id;
    bool first;
    bool dropped;
};

// A run of an .eh_frame atom's records that a link which pools its CIEs writes, a piece of the file: the atom's bytes
// from `from`, with their fixups and `fdes` FDEs. `address` is where the atom would start if all of it were where the run
// is, modulo 2^32, so that a field's address is the atom's rule, `address` plus its offset in the atom. `cies` are the
// atom's CIEs, to whose places the run's FDEs are pointed, or none for an atom that keeps them all; `marks` has a byte
// for each fixup of the run, 1 plus the CIE's index for an FDE's pc_begin and 0 for another, and is null if every one is
// an FDE's of the first CIE (executable_eh_frame).
typedef struct ExecutableFrameRun ExecutableFrameRun;
struct ExecutableFrameRun
{
    const uint8_t* marks;
    const ExecutableCie* cies;
    uint32_t cie_count;
    uint32_t address;
    uint32_t from;
    FixupId fixup;
    uint32_t fixup_count;
    uint32_t fdes;
};

// What a lane's share of the .eh_frame atoms has for the others, which read it after a sync: the CIEs of the share that
// are first of their like in it, in link order; how many CIEs its atoms of several have, each of which can split its
// atom; its atoms' bytes with every CIE; and whether its range of the symbols has an .eh_frame section's own symbol.
typedef struct ExecutableFrameShare ExecutableFrameShare;
struct ExecutableFrameShare
{
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) const ExecutableCie** distinct;
    uint32_t distinct_count;
    uint32_t atom_count;
    uint32_t splits;
    uint64_t bytes;
    bool section_symbols;
};

// The pooled CIEs of a link that asks for it (ExecutableOptions.pool_cies): whether each atom keeps all of its own, a
// byte each; the bitset of the symbols that are .eh_frame sections' own, each lane its range of words; the lanes' shares;
// the first of each kind of CIE's image offset, by its id; and .eh_frame's pieces' runs, from piece `piece` of the file,
// one each.
typedef struct ExecutableFramePool ExecutableFramePool;
struct ExecutableFramePool
{
    uint8_t* whole;
    uint64_t* sections;
    ExecutableFrameShare* shares;
    uint32_t* places;
    ExecutableFrameRun* runs;
    uint64_t piece;
    uint64_t piece_count;
    // Whether a lane's arena couldn't hold its part.
    bool failed;
};

// A section of the image: its image offset, file offset and size (in memory; in the file too, but for .tbss and
// .bss), and its alignment.
typedef struct ExecutableSectionLayout ExecutableSectionLayout;
struct ExecutableSectionLayout
{
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint64_t alignment;
};

// The segments, in program header order after PT_PHDR: R, RX, RELRO and RW.
typedef enum ExecutableSegment
{
    EXECUTABLE_SEGMENT_R,
    EXECUTABLE_SEGMENT_RX,
    EXECUTABLE_SEGMENT_RELRO,
    EXECUTABLE_SEGMENT_RW,
    EXECUTABLE_SEGMENTS,
} ExecutableSegment;

typedef struct ExecutableSegmentLayout ExecutableSegmentLayout;
struct ExecutableSegmentLayout
{
    uint64_t address;
    uint64_t offset;
    uint64_t file_size;
    uint64_t memory_size;
    // The largest alignment of the segment's sections (#5029): its PT_LOAD's p_align (at least a page's).
    uint64_t alignment;
};

// Program headers: PT_PHDR, a dynamic PIE's PT_INTERP, a PT_LOAD per segment with bytes, PT_TLS with TLS, a PIE's
// PT_DYNAMIC, PT_GNU_RELRO with a RELRO segment, PT_GNU_EH_FRAME with .eh_frame_hdr, PT_GNU_STACK, PT_GNU_PROPERTY and at
// most a PT_NOTE per note section (ExecutableLayout.note_starts, executable_write_headers).
#define BUSTER_EXECUTABLE_NOTE_SECTIONS (EXECUTABLE_SECTION_DYNSYM - EXECUTABLE_SECTION_ABI_NOTE)
_Static_assert(BUSTER_EXECUTABLE_NOTE_SECTIONS <= 32, "ExecutableLayout.note_starts has a bit per note section");
#define BUSTER_EXECUTABLE_MAX_PROGRAM_HEADERS (12 + BUSTER_EXECUTABLE_NOTE_SECTIONS)
// Section headers: the null one, the sections with bytes or memory, .shstrtab, plus identifier-named runs
// (#5069, #6760) and their --emit-relocs .rela sections.
#define BUSTER_EXECUTABLE_MAX_SECTION_HEADERS (EXECUTABLE_SECTION_COUNT + 2 + 512)

// What every lane computes alike from the counts: where the sections, the segments and each bucket go.
// Groups are numbered in encounter order so the stable layout is independent of hash collisions.
// Once the atoms have been placed, the two ids give a section's exact image bounds.
typedef struct ExecutableSectionGroup ExecutableSectionGroup;
struct ExecutableSectionGroup
{
    SymbolId symbol;
    AtomId first;
    AtomId last;
    uint8_t class;
    uint8_t alignment;
    // The layout bucket holding this group's atoms (executable_bound_sections).
    uint8_t bucket;
    // An identifier-named section's run (#5069, #6760) or an allocated note section's run (#5920): gets its own
    // disjoint section header at its container's address-ordered place.
    bool named_run;
    // An allocated note section's run (#5920), in its alignment's note bucket and PT_NOTE segment.
    bool note_run;
    // A link-order run (#5049), not a note section's: symbol is 0 for both, so this tells them apart.
    bool ordered_run;
    // A non-alloc section's run (#5199, executable_atom_is_nonalloc): in BUSTER_EXECUTABLE_NONALLOC_BUCKET, after the
    // loaded segments, its header without SHF_ALLOC or an address.
    bool nonalloc;
    // Whether any member of this run has non-zero size (trailing 0-byte aligned members extend a non-empty run's
    // extent, while an all-zero run emits no section header).
    bool has_bytes;
    // An inserted section's run (#5848), in its point's bucket: its start there and its size, from its first atom's
    // start to its last one's end.
    bool inserted;
    uint8_t point;
    uint64_t offset;
    uint64_t extent;
};

// Per-group --emit-relocs .rela<name> layout (allocated per lane only when --emit-relocs is active with groups).
typedef struct ExecutableNamedRela ExecutableNamedRela;
struct ExecutableNamedRela
{
    uint64_t offset;
    uint64_t size;
    uint64_t piece;
    uint16_t header_index;
};

typedef struct ExecutableSectionGroups ExecutableSectionGroups;
struct ExecutableSectionGroups
{
    LinkSectionIndex index;
    String8* names;
    ExecutableSectionGroup* groups;
    uint32_t count;
    // The inserted sections among them, the first ones, which no name finds.
    uint32_t inserted_count;
    // The alignment of each -dT inserted note section (#5033), by slot from EXECUTABLE_SECTION_INSERTED_NOTE.
    uint8_t inserted_note_log2[BUSTER_EXECUTABLE_INSERTED_NOTES];
};

// The names the linker defines (executable_linker_names).
#define BUSTER_EXECUTABLE_LINKER_NAMES 23

typedef struct ExecutableLayout ExecutableLayout;
struct ExecutableLayout
{
    // Whether it has .dynamic (`dynamic`: a PIE, dynamic or static, or a position-dependent dynamic executable); whether
    // it is position independent (`pie`: a PIE, dynamic or static, at base 0 as ET_DYN, whose own symbols' addresses the
    // loader relocates; a position-dependent dynamic executable's are the link's, at BUSTER_EXECUTABLE_BASE as ET_EXEC);
    // whether it links the C runtime (`crt`: a dynamic image, or a static executable with it); whether it links the
    // static runtime (`runtime`: a static executable with the C runtime, or a static PIE, whose stubs are its IFUNCs');
    // and the image's base address.
    bool dynamic;
    bool pie;
    bool crt;
    bool runtime;
    bool has_notes;
    // -z execstack: PT_GNU_STACK carries PF_X (#5031), set by the caller from its options.
    bool executable_stack;
    uint64_t base;
    // -z max-page-size's value, or the usual page when unset (#5045): every PT_LOAD's alignment, and the
    // granularity segment starts and the RELRO end align to.
    uint64_t page_size;
    ExecutableSectionLayout sections[EXECUTABLE_SECTION_COUNT];
    // The range of the file whose gaps are filled with int3: .text and the insertion points around it.
    ExecutableSectionLayout code;
    // Whether some symbols' sections are runs apart from their classes' sections (executable_run_section).
    bool runs_apart;
    // Each section's index among the section headers, 0 for one without bytes or memory.
    uint32_t section_index[EXECUTABLE_SECTION_COUNT];
    ExecutableSegmentLayout segments[EXECUTABLE_SEGMENTS];
    bool has_segment[EXECUTABLE_SEGMENTS];
    uint32_t program_headers;
    uint64_t header_bytes;
    // The note sections, by section from EXECUTABLE_SECTION_ABI_NOTE, at which a PT_NOTE starts.
    uint32_t note_starts;
    // The TLS segment: its alignment, its file size (.tdata + TDATA_NAMED), its memory size, and the thread pointer's
    // offset from its start (the end of the TLS block).
    uint64_t tls_alignment;
    uint64_t tls_file_size;
    uint64_t tls_size;
    uint64_t tls_block;
    // Each bucket's first image offset and first piece, summed over every lane: the bucket's start.
    uint64_t bucket_address[BUSTER_EXECUTABLE_BUCKETS];
    uint64_t bucket_piece[BUSTER_EXECUTABLE_BUCKETS];
    // What a file offset in the bucket's section is past its address there.
    uint64_t bucket_delta[BUSTER_EXECUTABLE_BUCKETS];
    const ExecutableSectionGroups* bound_sections;
    // Per-group section header index (0 if unemitted) and per-group --emit-relocs .rela layout, both allocated on the
    // lane's scratch arena when bound_sections->count != 0.
    uint16_t* named_headers;
    ExecutableNamedRela* named_relas;
    // The non-alloc runs' bucket (#5199): its atoms' addresses, from the image's end on, none of the image's, and their
    // extent.
    uint64_t nonalloc_address;
    uint64_t nonalloc_size;
    // Each of the linker's names' image offset, by its index among them: all 20 computed once a link, after the layout
    // (executable_linker_values), and each name's lookup takes its own (executable_linker_value).
    uint64_t linker_values[BUSTER_EXECUTABLE_LINKER_NAMES];
    // The note sections' names, by section from EXECUTABLE_SECTION_NOTE (ExecutableShared.note_names).
    String8 note_names[BUSTER_EXECUTABLE_ALIGNMENTS];
    // -dT's inserted note sections' names, by slot from EXECUTABLE_SECTION_INSERTED_NOTE (#5033), from the
    // options (executable_allocate); an empty slot lays out nothing.
    String8 inserted_names[BUSTER_EXECUTABLE_INSERTED_NOTES];
    // Where the prioritized init and fini array atoms start, by executable_array_index: their class's start in its
    // section, before its buckets; and their first pieces.
    uint64_t prioritized_address[2];
    uint64_t prioritized_piece[2];
    // The GOT's slots, and with the static runtime the first of its stubs' (after the GOT kinds'), one per stub in stub
    // order, which IRELATIVE relocations fill, and which the loads through the GOT of an IFUNC whose stub only calls
    // reach read too.
    uint64_t got_slots;
    uint64_t stub_slot;
    uint64_t canonical_stub_slot;
    uint64_t tlsgd_slot;
    uint64_t tlsld_slot;
    // The pieces of the linker's own: the headers (piece 0), each of its sections with bytes (0 for one without), and
    // .shstrtab and the section headers (the last two).
    uint64_t section_piece[EXECUTABLE_SECTION_COUNT];
    uint64_t shstrtab_offset;
    uint64_t shstrtab_size;
    uint64_t section_headers_offset;
    uint32_t section_header_count;
    uint32_t symbol_local_count;
    // --emit-relocs: the section symbols .symtab starts with (0 without it, when .symtab holds no section symbols),
    // and whether the rela sections are written (ExecutableOptions.emit_relocs with a .symtab).
    uint32_t section_symbol_count;
    bool emit_relocs;
    // -z stack-size's value (0 for none): PT_GNU_STACK's p_memsz, set by the caller after the layout.
    uint64_t stack_size;
    uint64_t piece_count;
    uint64_t image_size;
    uint64_t file_size;
    uint64_t chunk_count;
    // Why executable_lay_out returned false, for EXECUTABLE_ERROR_LAYOUT without an atom.
    ExecutableCause failure_cause;
    uint64_t failure_value;
    uint64_t failure_limit;
};

// The counts of one lane's atoms: per bucket, how many, their padded bytes and how many go in the file; per ordered
// class (executable_class_is_ordered), its atoms' largest alignment; the FDEs in its .eh_frame atoms; and the bytes
// and pieces of its prioritized init and fini array atoms (link->priorities), by executable_array_index, which no
// bucket counts (executable_place_prioritized places them).
typedef struct ExecutableCounts ExecutableCounts;
struct ExecutableCounts
{
    uint64_t bytes[BUSTER_EXECUTABLE_BUCKETS];
    uint64_t pieces[BUSTER_EXECUTABLE_BUCKETS];
    uint8_t ordered_log2[BUSTER_LINK_CLASS_COUNT];
    // The FDEs of the lane's .eh_frame atoms.
    uint64_t fdes;
    uint64_t prioritized_bytes[2];
    uint64_t prioritized_pieces[2];
};

// ---------------------------------------------------------------------------------------------------------------------
// Headers

// The bytes of the linker's own pieces: the ELF header and program headers, the build ID's note, the section headers'
// string table and the section headers.
typedef struct ExecutableHeaders ExecutableHeaders;
struct ExecutableHeaders
{
    uint8_t headers[sizeof(Elf64_Ehdr) + BUSTER_EXECUTABLE_MAX_PROGRAM_HEADERS * sizeof(Elf64_Phdr)];
    uint8_t note[BUSTER_EXECUTABLE_NOTE_MAX_BYTES];
    char shstrtab[BUSTER_EXECUTABLE_SHSTRTAB_BYTES];
    Elf64_Shdr section_headers[BUSTER_EXECUTABLE_MAX_SECTION_HEADERS];
};

// ---------------------------------------------------------------------------------------------------------------------
// Writing

// A lane's first failure in a phase: the error, and the smallest atom, symbol or fixup it was about.
typedef struct ExecutableLaneError ExecutableLaneError;
struct ExecutableLaneError
{
    // On a line of its own, since each lane writes its own.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) ExecutableError error;
    AtomId atom;
    SymbolId symbol;
    FixupId fixup;
    // The specific cause, and the value and limit it compares (ExecutableCause).
    ExecutableCause cause;
    uint64_t value;
    uint64_t limit;
    // For EXECUTABLE_ERROR_FILE: the write's error.
    int system_error;
};

// A dynamic PIE's counts of one lane, each from its range of what it says: the GOT's words' stubs, and their slots that
// the loader relocates, RELATIVE, SYMBOLIC and TPOFF; the symbols' undefined .dynsym entries (the SYMBOLIC ones without
// a definition) and their names' bytes with NULs; the fixups' ABS64 ones, their ABS32 and ABS32S ones, and the others
// to a dynamic symbol or address 0 that can't reach it (executable_check_direct); the ABS64 fixups of the atoms the
// loader writes, and of those the ones .rela.dyn relocates, RELATIVE and otherwise; the relocations .relr.dyn holds
// (the GOT's and the fixups') with its words, and the GOT's words among them; and once the layout is known, the RELR
// words of its range of the pieces before the GOT's piece and after it. A static executable with the C runtime has the
// stubs too, its IFUNCs', and its IRELATIVE relocations, the slots of its IFUNCs in the lane's range of the GOT's
// words.
typedef struct ExecutableDynamicCounts ExecutableDynamicCounts;
struct ExecutableDynamicCounts
{
    // On a line of its own, since each lane writes its own.
    _Alignas(BUSTER_LANE_CACHE_LINE_BYTES) uint64_t stubs;
    uint64_t irelatives;
    // The IFUNCs with resolvers in the lane's range of the symbols' words (executable_mark_ifuncs), and the stubs of them
    // among its stubs, which go first in the stubs' section, each with a slot of its own after the GOT kinds'.
    uint64_t ifuncs;
    uint64_t ifunc_stubs;
    // Canonical PLT entries of a -no-pie executable (#6626): each stub jumps through its own JUMP_SLOT after the
    // regular GOT slots, so a GOT-reading fixup to the same symbol keeps its own GLOB_DAT slot at the stub's address.
    uint64_t canonical_stubs;
    // A static executable's and a dynamic PIE's general- and local-dynamic TLS accesses (TLSGD and TLSLD fixups), and
    // the calls that must be theirs: all fixups to an undefined static __tls_get_addr, otherwise only those that
    // follow an access (executable_relaxed_call's rule). A definition may also have ordinary calls and references.
    uint64_t tls_accesses;
    uint64_t relaxed_calls;
    // A shared library's initial-exec accesses (GOTTPOFF fixups), with which it needs static TLS (DF_STATIC_TLS).
    uint64_t initial_exec;
    uint64_t tlsld_accesses;
    uint64_t tlsgd_pairs;
    uint64_t tlsgd_relocations;
    uint64_t got_relative;
    uint64_t got_symbolic;
    // A shared library's GOT slots of its own thread-locals, which TPOFF64 relocations without a symbol fill.
    uint64_t got_tpoff;
    uint64_t symbols;
    uint64_t name_bytes;
    SymbolId unknown_version;
    uint64_t abs64_fixups;
    // A position-dependent executable's ABS64 fixups to dynamic symbols (executable_count's).
    uint64_t abs64_dynamic;
    uint64_t absolute32;
    uint64_t refused;
    uint64_t abs64_written;
    uint64_t abs64_relative;
    uint64_t abs64_symbolic;
    // The ABS64 fixups outside the atoms the loader writes that a dynamic relocation rewrites (-z notext's DT_TEXTREL).
    uint64_t text_relocations;
    uint64_t relr_relocations;
    uint64_t relr_words;
    uint64_t got_relr_words;
    uint64_t relr_before_got;
    uint64_t relr_after_got;
};

// What the lanes share, which lane 0 allocates from its scratch arena and broadcasts. Each lane writes its own row of
// the per-lane arrays, and its own range of the others.
typedef struct ExecutableShared ExecutableShared;
typedef struct ExecutableSymbolCounts ExecutableSymbolCounts;
struct ExecutableSymbolCounts
{
    uint64_t name_bytes;
    uint32_t locals;
    uint32_t tls_classes;
    uint64_t padding[6];
};

struct ExecutableShared
{
    ExecutableCounts* counts;
    // A cache line a lane, where the placement stores the piece's record of an atom with no bytes in the file: its
    // lane loop stores every atom's, and only the place differs (executable_place).
    ExecutablePiece* unfiled;
    // Whether the executable links the C runtime (a PIE, or a static executable with it: ExecutableLayout.crt); whether it links the static runtime (a static
    // executable with the C runtime, or a static PIE: ExecutableLayout.runtime); and which symbols are dynamic, its
    // scope (BUSTER_EXECUTABLE_SCOPE_*: none, a dynamic PIE's or a shared library's). Every executable's bitset of the
    // symbols that the GOT's loads and calls relax to (executable_relaxes), relaxable_bits, words_per_lane words: the
    // RELATIVE ones but the IFUNCs. A PIE's (0 for a static executable): the bitsets of the symbols by relocation class
    // (the dynamic ones, SYMBOLIC, the RELATIVE ones and a shared library's TPOFF ones), words_per_lane words, each
    // lane writing its range of words; each lane's part of the filters; the lanes' counts; each lane's bitset of the
    // symbols that have stubs (words_per_lane words each, reduced into row 0 as the GOT's are); each lane's bitset of
    // the library's version indices that its imports need (version_words words of indices below version_limit each),
    // and lane 0's numbers for them in the executable (from 2, 0 for an index no import needs); and with RELR, the RELR
    // words of each atom the loader writes (executable_relocated_atoms; the others' are never read), with
    // BUSTER_EXECUTABLE_RELR_DENSE and BUSTER_EXECUTABLE_RELR_RELA. With the static runtime, the filters, the counts
    // and the stubs' bitsets too, for its IFUNCs, whose bitset (words_per_lane words) is ifunc_bits; each lane's bitset
    // of the IFUNCs that a fixup reaches other than through the GOT or by a call (words_per_lane words each), whose
    // stubs then stand for their addresses, as lld's canonical PLT entries do; and after the reduction, the bitset of
    // the IFUNCs whose stubs only calls reach, whose loads through the GOT read their stubs' slots, as lld's read their
    // .got.plt entries (executable_reduce_got): they have no slot of their own.
    bool crt;
    bool runtime;
    // Whether the executable takes the IFUNCs it defines (an IFUNC with a resolver: executable_is_ifunc), with a stub
    // that its calls reach and that stands for its address when anything else takes it, and IRELATIVE relocations: with
    // the static runtime, a dynamic PIE (lld's .iplt beside its .plt), and a shared library (#5026).
    bool ifuncs;
    // --hash-style (ExecutableOptions.hash_style): which hash tables .dynamic names.
    uint8_t hash_style;
    bool no_eh_frame_hdr;
    uint8_t scope;
    // Whether the image is position independent (ExecutableLayout.pie): a dynamic image's but a position-dependent
    // executable's (ExecutableDynamic.position_dependent), whose RELATIVE symbols, the image's, need no relocation:
    // executable_slots_of_class and executable_abs64_class give them none, and executable_check_direct and
    // executable_is_refused take the fields a PIE refuses for the loader's moving them. Then RELR is off too.
    bool pie;
    uint32_t symbolic_mode;
    const uint64_t* dynamic_list_bits;
    uint64_t dynamic_list_words;
    bool relr;
    // Whether -z notext was given: ABS64 fixups take dynamic relocations in every atom, also in one that the loader
    // doesn't write otherwise (DT_TEXTREL).
    bool notext;
    // Whether the executable relaxes its general- and local-dynamic TLS accesses (with the static runtime, and a dynamic
    // PIE), and its __tls_get_addr (ExecutableRuntime.tls_get_addr, ExecutableDynamic.tls_get_addr), or 0.
    bool relaxes_tls;
    SymbolId relaxed;
    // ExecutableOptions.debug_sections, whose parts are the pieces of their sections, and for a link whose parts have
    // relocations: each symbol's address as a debug section's reference holds it, without the addend
    // (executable_debug_addresses).
    const ExecutableDebugSections* debug_sections;
    uint64_t* debug_addresses;
    // Where the producer's debug sections are in the file, from the first's start to the last's end (executable_prepare):
    // a chunk with bytes there is staged.
    uint64_t debug_begin;
    uint64_t debug_end;
    uint64_t* ifunc_bits;
    uint64_t* dynamic_bits;
    uint64_t* relative_bits;
    uint64_t* tpoff_bits;
    uint64_t* relaxable_bits;
    uint64_t* canonical_marks;
    // The imported functions a position-dependent executable reaches by address (#4950, #5555), one bit per symbol:
    // they are exported in .gnu.hash as undefined symbols with their stubs' addresses as values. Scanned from the
    // fixups at setup (ABS64 only in non-writable atoms, which take the stub; a writable ABS64 takes R_X86_64_64).
    uint64_t* canonical_bits;
    uint64_t* stub_slot_marks;
    // Each lane's part of the filters, filter_words words: a PIE's of the symbols outside the image
    // (BUSTER_EXECUTABLE_FILTER_WORDS words), and with the static runtime, from word ifunc_filter, its IFUNCs' by two
    // hashes (twice as many).
    uint32_t* filters;
    uint32_t filter_words;
    uint32_t ifunc_filter;
    uint32_t* relr_words;
    ExecutableDynamicCounts* dynamic_counts;
    uint64_t* stub_marks;
    uint64_t* versions_used;
    uint64_t version_words;
    uint32_t version_limit;
    uint16_t* version_numbers;
    // A PIE's exports (ExecutableDynamic.exports), each lane its range of them: their GNU hashes, each lane's count of
    // them in each of .gnu.hash's `buckets` (`buckets` words a lane) and of their names' bytes with NULs
    // (executable_hash_exports); then each one's place among .dynsym's exports, and each bucket's first place
    // (buckets + 1 words, the last the exports' count: executable_place_exports).
    uint32_t buckets;
    uint32_t* export_hashes;
    uint32_t* bucket_counts;
    uint64_t* export_name_bytes;
    uint32_t* export_places;
    uint32_t* bucket_starts;
    // Once the layout is known, the bytes of the linker's sections (its pieces'): the note's and the GOT's, and a
    // dynamic PIE's others.
    uint8_t* section_bytes[EXECUTABLE_SECTION_COUNT];
    // The lanes' first failures, a row per phase: lane i's in phase p at [p * lanes + i]. A phase writes only its own
    // row, so a lane that has started the next phase never changes what another still reads of the last one.
    ExecutableLaneError* errors;
    // Each lane's bitset of the symbols that a GOT kind targets, words_per_lane words each; after the reduction, row 0
    // holds them all. Then each lane's count of them in its range of words, and its largest addend magnitude. The
    // targets of the loads and calls that may relax are each lane's bitset of candidates (relax_marks), which the
    // reduction marks but for the relaxable ones.
    uint64_t* got_marks;
    // Each lane marks a shared library's TLSGD targets, then the word reduction merges row 0. The layout
    // expands these marks and the next ones into tlsgd_slots (symbols.count uint32_t values, zero for unmarked symbols).
    // Pairs follow ordinary GOT slots in symbol order; a single TLSLD pair follows them. No fixup or symbol is reordered,
    // each lane owns complete words, and the arrays live until executable_write returns. Masked tails use logical counts.
    uint64_t* tlsgd_marks;
    // The targets of the GOTPC32_TLSDESC fixups that don't relax (#4944), a dynamic executable's too: their pairs take
    // one R_X86_64_TLSDESC relocation each, where a TLSGD pair takes its DTPMOD64 (and DTPOFF64 for a dynamic symbol). A
    // symbol in both has two pairs (BUSTER_EXECUTABLE_PAIR_BOTH).
    uint64_t* tlsdesc_marks;
    uint32_t* tlsgd_slots;
    // Each atom's new id, by its old one, where executable_bound_sections reordered the atoms, or null.
    const AtomId* moved_atoms;
    // The linker's _GLOBAL_OFFSET_TABLE_, or 0, which the lane whose symbols have it sets before the count.
    SymbolId got_base;
    // Whether a fixup is a TLSDESC access's, which the lanes look for before the count, and set atomically.
    bool tlsdesc;
    // A position-dependent dynamic executable's: each lane's bitset of the weak references to nothing (dynamic symbols
    // that aren't imports) that a fixup reaches other than through the GOT, by a call or by an ABS64 (words_per_lane
    // words each, reduced into row 0 as the GOT's are), which such a fixup takes at address 0, as GNU ld and lld
    // resolve it in an executable: a call of one reaches address 0 too, without a stub (executable_reduce_got), so that
    // the symbol's reference is address 0's wherever it is taken (executable_check_direct). Null otherwise.
    uint64_t* zero_marks;
    uint64_t* relax_marks;
    uint64_t words_per_lane;
    uint64_t* got_counts;
    uint64_t* addend_magnitudes;
    // A position-dependent executable's, static or dynamic: the lowest and highest reference of an absolute symbol in
    // each lane's range of the symbols (two per lane, INT64_MAX and INT64_MIN without one), which the patch's range proof
    // takes in (a PIE refuses the fixups it would be about: executable_refuses_absolute).
    int64_t* absolute_bounds;
    ExecutablePiece* pieces;
    // Allocated by lane 0 once the layout is known: the GOT's bytes, the chunks' boundaries (chunk_count + 1) and their
    // hashes, the parts' boundaries, and each lane's order of the parts.
    uint8_t* got;
    // Full addresses of the symbols whose image offset doesn't fit a signed 32-bit reference, or null: filled before
    // the symbols' phase and read by GOT slots, dynamic relocations and the patch.
    uint64_t* far_addresses;
    // Whether any absolute symbol stands farther than int32 from the base (#5021): far_addresses is
    // allocated then, and every fixup goes through the checked patch.
    bool far_absolutes;
    uint64_t* boundaries;
    uint8_t* hashes;
    uint64_t* part_boundaries;
    uint32_t* orders;
    // Whether the output is written in order, which lane 0 does at the end, rather than chunk by chunk.
    bool sequential;
    // When non-null, a MAP_SHARED PROT_READ|PROT_WRITE mapping of the whole output file so multi-lane chunks write
    // disjoint page-aligned regions directly without kernel i_rwsem contention from concurrent pwritev calls.
    uint8_t* mapped_output;
    uint64_t mapped_existing;
    // For each atom of a bound section's run or a note section's, its bucket + 1 (0 for every other atom, and for the
    // whole link without a note atom or a bound run of more than one atom): the count and the placement place a marked
    // atom where its own alignment puts it inside the run, and not in the bucket its class's alone would give it
    // (executable_bound_sections).
    const uint8_t* bound;
    // For each marked atom, the alignment gap before it inside its run (0 for the run's first member): precomputed
    // where the run's order is known, since the bucket's own atoms keep its offset a multiple of its alignment's —
    // the run's largest member's — so the gaps are the same in the count's byte totals and the placement's addresses.
    const uint32_t* bound_pad;
    // For a bucket's last marked atom, the padding after it that the bucket's extent needs to stay a multiple of its
    // alignment's, as every other atom's padded size keeps it: layout accounting only — __stop is the member's end.
    const uint32_t* bound_tail;
    ExecutableSectionGroups bound_sections;
    // Each note section's name, by section from EXECUTABLE_SECTION_NOTE: the input section of its first note group
    // (executable_bound_sections), or none.
    String8 note_names[BUSTER_EXECUTABLE_ALIGNMENTS];
    // Each inserted note section's name, by slot from EXECUTABLE_SECTION_INSERTED_NOTE (#5033), from the
    // options (ExecutableShared.inserted_names); an empty slot is no section.
    String8 inserted_names[BUSTER_EXECUTABLE_INSERTED_NOTES];
    ExecutableSymbolCounts* symbol_counts;
    ExecutableHeaders headers;
    // --emit-relocs: per-group .rela<name> byte buffers (allocated on lane 0 in executable_prepare when active).
    uint8_t** named_rela_bytes;
    // ExecutableOptions.slot_sizes and atom_places, which executable_bound_sections reorders and fills.
    uint64_t* slot_sizes;
    AtomId* atom_places;
    // With ExecutableOptions.pool_cies, .eh_frame's pooled CIEs, whose atoms the frames' lanes count and place; or null.
    ExecutableFramePool* frame_pool;
};

void executable_sort_ranks(uint64_t* keys, uint32_t* values, uint64_t* spare_keys, uint32_t* spare_values, uint32_t count);

// Which of a PIE's symbols are dynamic, its scope (ExecutableShared.scope): none in a static PIE (nor in a static
// executable); in a dynamic PIE, its imports and its weak references to nothing of default visibility, which a library
// may define; in a shared library, those, its strong references to nothing of default visibility, which -shared leaves
// to the loader (lld's -z undefs), and its global and weak definitions of default visibility, in an atom or absolute,
// which an object before it in the loader's order may preempt, as lld's computeIsPreemptible takes them without
// -Bsymbolic: the preemptible ones.
#define BUSTER_EXECUTABLE_SCOPE_STATIC 0
#define BUSTER_EXECUTABLE_SCOPE_IMPORTS 1
#define BUSTER_EXECUTABLE_SCOPE_SHARED 2

#define BUSTER_EXECUTABLE_RELOCATION_RELATIVE 1

uint8_t executable_relocation_class(const Link* link, SymbolId symbol, uint8_t scope, uint32_t symbolic_mode,
                                           const uint64_t* dynamic_list_bits, uint64_t dynamic_list_words);

bool executable_kind_reads_got(uint8_t kind);

bool executable_is_got_base(const Link* link, SymbolId target);

bool executable_is_ifunc(const Link* link, SymbolId symbol);

bool executable_is_refused(const Link* link, const ExecutableShared* shared, uint8_t kind, SymbolId target, uint8_t atom_class, ExecutableCause* cause);

bool executable_debug_string_place(const ExecutableDebugStrings* strings, uint64_t at, uint64_t* place);

// What applying the parts' relocations reads: the link and its layout, the producer's sections, and every symbol's
// address (ExecutableShared.debug_addresses), which the batches gather.
typedef struct ExecutableDebugPatch ExecutableDebugPatch;
struct ExecutableDebugPatch
{
    const Link* link;
    const ExecutableLayout* layout;
    const ExecutableDebugSections* debug;
    const uint64_t* addresses;
};

bool executable_debug_exact(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, Elf64_Rela relocation, uint8_t* bytes, uint64_t lo,
                                   uint64_t hi, SymbolId* symbol);

void executable_debug_apply_cursor(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset, uint8_t* bytes,
                                          uint64_t lo, uint64_t hi, uint64_t* reloc_cursor, ExecutableLaneError* error);

bool executable_write(Link* link, const ExecutableOptions* options, ExecutableResult* result);
