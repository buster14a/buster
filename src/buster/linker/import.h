// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Reads objects, archives, libraries and the C library's linker scripts.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <elf.h>
#include <string.h>
#include <x86intrin.h>

// SFrame's section type (binutils 2.40 and later), which older <elf.h> don't have.
#define BUSTER_IMPORT_SHT_GNU_SFRAME 0x6ffffff4
// Clang's .llvm_addrsig: the symbols whose addresses matter, by symbol index.
#define BUSTER_IMPORT_SHT_LLVM_ADDRSIG 0x6fff4c03
// Clang's .llvm.call-graph-profile: how often one function calls another, for the order of the code.
#define BUSTER_IMPORT_SHT_LLVM_CALL_GRAPH_PROFILE 0x6fff4c09
// Compact relocations (CREL), as clang writes them for -Wa,--crel: a number of LLVM's own until the ELF standard has one.
#define BUSTER_IMPORT_SHT_CREL 0x40000014

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef enum ImportError
{
    IMPORT_ERROR_NONE,
    // Not a file of the kind asked for: not ELF, not 64-bit little-endian x86-64, not of the type asked for, or not an
    // archive.
    IMPORT_ERROR_FORMAT,
    // An offset, size, count or index outside the file or the table it indexes, or a string without its NUL.
    IMPORT_ERROR_BOUNDS,
    // Something valid that this step doesn't import: a section, symbol or relocation type, a symbol in an absolute or
    // common section, a section group, a BSD archive's member.
    IMPORT_ERROR_UNSUPPORTED,
    // The representation refused a record (link->error says why): a table full, relocations that overlap, a symbol
    // outside its section.
    IMPORT_ERROR_LINK,
    // An arena couldn't hold what the reader allocates.
    IMPORT_ERROR_MEMORY,
    // A linker script's command or token outside the subset, or one that doesn't parse.
    IMPORT_ERROR_SCRIPT,
    // A linker script command this linker doesn't take, at the command's offset (#5036).
    IMPORT_ERROR_UNSUPPORTED_SCRIPT,
    // An ASSERT whose expression is false, at its message string's offset (#5036).
    IMPORT_ERROR_ASSERTION,
} ImportError;

// A reader's outcome, and when it failed, where: the indices of the section, symbol and relocation (in its section)
// it is about, the byte offset in the file of the header, entry or token, and the type (section, symbol or relocation)
// that isn't supported. Each is 0 when the error isn't about one.
typedef struct ImportResult ImportResult;
struct ImportResult
{
    ImportError error;
    uint32_t section;
    uint32_t symbol;
    uint32_t relocation;
    uint32_t type;
    uint64_t offset;
};

// A group (SHT_GROUP): its signature, the name of its symbol (or for a section symbol, of the section), `comdat`
// when its flags are GRP_COMDAT, and its sections, `count` indices from `first` in ImportObject.group_sections. A
// link keeps one COMDAT group of a signature, the first, and discards its sections in the others; a group without
// GRP_COMDAT is kept whole and never deduplicated against another's.
typedef struct ImportGroup ImportGroup;
struct ImportGroup
{
    String8 signature;
    uint32_t first;
    uint32_t count;
    bool comdat;
};

// What import_object made of an object's sections and symbols, by their indices in the file: the atom each section
// became and the symbol each symbol table entry became, 0 for none; and its COMDAT groups, in section order.
typedef struct ImportObject ImportObject;
struct ImportObject
{
    AtomId* section_atoms;
    uint32_t section_count;
    // First exact .note.GNU-stack with SHF_EXECINSTR, by original section index; 0 for no explicit request.
    // This is an input requirement, even for a non-ALLOC, excluded or COMDAT-discarded marker. Final consumers must
    // honor it or refuse the input; neither dropping the marker nor collecting its object's code clears it.
    uint32_t executable_stack_section;
    SymbolId* symbols;
    uint32_t symbol_count;
    ImportGroup* groups;
    uint32_t group_count;
    uint32_t* group_sections;
};

typedef struct ImportMember ImportMember;
struct ImportMember
{
    String8 name;
    String8 bytes;
    // The offset of the member's header in the archive, which the symbol index names it by.
    uint64_t offset;
    // In a thin archive, for a member of another archive (GNU ar's "/N:M", whose long name is that archive's path): the
    // member's header's offset in it plus 1; 0 for any other member.
    uint64_t nested;
};

typedef struct ImportArchiveSymbol ImportArchiveSymbol;
struct ImportArchiveSymbol
{
    String8 name;
    uint32_t member;
};

typedef struct ImportArchive ImportArchive;
struct ImportArchive
{
    ImportMember* members;
    uint32_t member_count;
    ImportArchiveSymbol* symbols;
    uint32_t symbol_count;
    // A thin archive: each member's bytes are the file its name gives, relative to the archive's directory, and its
    // `bytes` are empty.
    bool thin;
};

// An archive's symbol index alone, for a link that loads only the members it needs: each entry's name, and in `member`
// the rank of its member among the members the index names (in archive order, which is the members' offsets' order);
// each such member's header offset; the long names' table, for their names; and whether the archive is thin. A
// member's header is read when it is loaded (import_archive_member).
typedef struct ImportArchiveIndex ImportArchiveIndex;
struct ImportArchiveIndex
{
    ImportArchiveSymbol* symbols;
    uint32_t symbol_count;
    uint64_t* member_offsets;
    uint32_t member_count;
    String8 long_names;
    bool thin;
    // Whether the archive has an index, and whether it has a member past its special ones.
    bool indexed;
    bool members;
};

// The names a shared library defines at their default versions, as columns: export i's name, a slice of the library's
// .dynstr, its length and link_hash; its size; its type and binding as BUSTER_LINK_SYMBOL_* (an IFUNC as a function,
// COMMON as an object, GNU_UNIQUE as a global); and its version's index in .gnu.version (an ImportVersion's), or
// VER_NDX_GLOBAL for an unversioned name.
typedef struct ImportExports ImportExports;
struct ImportExports
{
    const uint8_t** name;
    uint32_t* length;
    uint64_t* hash;
    uint64_t* size;
    uint8_t* flags;
    uint16_t* version;
    // The definition's address in the library and its section's index (st_value and st_shndx), which a copy relocation
    // needs to find the name's aliases and the copy's alignment, as GNU ld and lld find them. Only import_library fills
    // them: a runtime snapshot doesn't keep them (null), since the direct path makes no copies.
    uint64_t* value;
    uint16_t* section;
    uint32_t count;
};

// A version the library defines: its name, its hash as the ELF hash function gives it (vd_hash, which a program's
// .gnu.version_r repeats), its index in .gnu.version, and whether it is the library's own name (VER_FLG_BASE).
typedef struct ImportVersion ImportVersion;
struct ImportVersion
{
    String8 name;
    uint32_t hash;
    uint16_t index;
    bool base;
};

// The names a shared library refers to without defining them, as columns: each one's name, length and link_hash,
// whether the reference is weak, and its index in .gnu.version without the hidden bit (VER_NDX_GLOBAL for a library
// without .gnu.version), which names the version it requires, if any, in .gnu.version_r. Only import_library fills the
// indices: a runtime snapshot doesn't keep them (null).
typedef struct ImportReferences ImportReferences;
struct ImportReferences
{
    const uint8_t** name;
    uint32_t* length;
    uint64_t* hash;
    uint8_t* weak;
    uint16_t* version;
    uint32_t count;
};

// The names a shared library defines at versions other than their defaults (name@VERSION, a .gnu.version entry with
// the hidden bit), which its exports leave out, and which the loader binds only a reference that requires that version
// to: each one's name, a slice of the library's .dynstr, and its version's index, one the library defines (an
// ImportVersion's), as an export's is. Only import_library fills them: a runtime snapshot doesn't keep them.
typedef struct ImportHiddenExports ImportHiddenExports;
struct ImportHiddenExports
{
    const uint8_t** name;
    uint64_t* hash;
    uint64_t* size;
    uint64_t* value;
    uint32_t* length;
    uint16_t* version;
    uint16_t* section;
    uint8_t* flags;
    uint32_t count;
};

// Names by hash, for a library's exports or a link's definitions: 2^bucket_bits buckets by the hash's top bits, bucket
// b's items at order[start[b]] to order[start[b + 1] - 1] in item order, each with its hash beside it in `hash`, which
// a lookup compares before the name's bytes. A bucket holds about one item.
typedef struct ImportNameIndex ImportNameIndex;
struct ImportNameIndex
{
    uint32_t* start;
    uint32_t* order;
    uint64_t* hash;
    uint32_t bucket_bits;
};

typedef struct ImportLibrary ImportLibrary;
struct ImportLibrary
{
    String8 soname;
    ImportVersion* versions;
    uint32_t version_count;
    ImportExports exports;
    ImportReferences references;
    ImportHiddenExports hidden;
    // The exports by their names' hashes.
    ImportNameIndex index;
};

typedef struct ImportScriptInput ImportScriptInput;
struct ImportScriptInput
{
    // A path, or with `library` the name after -l.
    String8 name;
    bool library;
    bool as_needed;
};

typedef struct ImportScript ImportScript;
// One implicit script assignment (#5036): its name, constant value, and the PROVIDE/HIDDEN wrapper's marks.
typedef struct ImportScriptAssignment ImportScriptAssignment;
struct ImportScriptAssignment
{
    String8 name;
    uint64_t value;
    bool provide;
    bool hidden;
};
struct ImportScript
{
    ImportScriptInput* inputs;
    uint32_t input_count;
    // The rest of an implicit script's commands (#5036), all borrowed from the script's bytes: ENTRY's name,
    // EXTERN's names, SEARCH_DIR's directories, INCLUDE's files (expanded after the script's own inputs),
    // numeric assignments, and VERSION's global and local patterns.
    String8 entry;
    String8* undefined;
    uint32_t undefined_count;
    String8* searches;
    uint32_t search_count;
    String8* includes;
    uint32_t include_count;
    ImportScriptAssignment* assignments;
    uint32_t assignment_count;
    String8* version_globals;
    uint32_t version_global_count;
    String8* version_locals;
    uint32_t version_local_count;
};

// Reads an archive's members and symbol index; the arrays are pushed from `arena`, the names and bytes are slices of
// the archive's. One reader, which reads every form and reports what is wrong and where; on a failure the archive has
// no members and no symbols, and the arena may hold what was pushed.
ImportResult import_archive(ImportArchive* archive, String8 bytes, Arena* arena);
// Reads an archive's symbol index alone (ImportArchiveIndex), without its members' headers: an archive without an index
// has no symbols and no members in it. The indexed members are numbered in archive order, whatever the index's order.
ImportResult import_archive_lazy(ImportArchiveIndex* index, String8 bytes, Arena* arena);
// The header of the indexed member of rank `rank`: its name, its bytes (empty for a thin archive's member) and offset.
// A header that doesn't read, or a special member's, fails at its offset.
ImportResult import_archive_member(ImportMember* member, String8 bytes, const ImportArchiveIndex* index, uint32_t rank);
// Reads a shared library's soname, versions, exports and references, and indexes the exports by hash; the arrays are
// pushed from `arena`, the names are slices of the library's bytes. One reader, eight entries at a time, which reports
// what is wrong and where (#3453).
ImportResult import_library(ImportLibrary* library, String8 bytes, Arena* arena);
// The index of the library's first export of that name plus 1, or 0 if it doesn't export it.
uint32_t import_library_find(const ImportLibrary* library, const uint8_t* name, uint64_t length, uint64_t hash);
// Indexes `count` items by their hashes (ImportNameIndex), pushed from `arena`; false if it can't hold them.
bool import_index_build(ImportNameIndex* index, const uint64_t* hashes, uint32_t count, Arena* arena);
// The places in index->order of the bucket of `hash`: from *begin to *end.
void import_index_bucket(const ImportNameIndex* index, uint64_t hash, uint32_t* begin, uint32_t* end);

// Reads a linker script's inputs; the array is pushed from `arena`, the names are slices of the script's bytes.
ImportResult import_script(ImportScript* script, String8 bytes, Arena* arena);
uint64_t import_strings_end(String8 table);

ImportResult import_fail(ImportError error, uint64_t offset);

bool import_within(uint64_t length, uint64_t offset, uint64_t size);

bool import_string(String8 table, uint64_t offset, String8* string);

bool import_equal(String8 string, const char* text);

bool import_section_family(String8 name, const char* base);

// An ELF file's header and section table, checked: the section headers lie within the file, and so does each
// section's contents (but a NOBITS section's), and the section names' table is a string table.
typedef struct ImportElf ImportElf;
struct ImportElf
{
    String8 bytes;
    uint64_t section_offset;
    uint32_t section_count;
    String8 section_names;
    // The file was ELF32, widened to this layout at identify (import_elf32_normalize): every reader speaks
    // ELF64 here, and the class is remembered for output-class checks.
    bool is32;
};

Elf64_Shdr import_section_header(const ImportElf* elf, uint32_t index);

String8 import_section_bytes(const ImportElf* elf, const Elf64_Shdr* header);

ImportResult import_elf_header(ImportElf* elf, String8 bytes, uint16_t type, uint32_t* names, Arena* arena);

bool import_elf_names(ImportElf* elf, uint32_t names);

ImportResult import_elf(ImportElf* elf, String8 bytes, uint16_t type, Arena* arena);

bool import_section_name(const ImportElf* elf, const Elf64_Shdr* header, String8* name);

bool import_table(const Elf64_Shdr* header, uint64_t entry_size, uint64_t* count);

// ---------------------------------------------------------------------------------------------------------------------
// Objects

// The bytes of a section's name the section pass compares: the longest of import_section_patterns fits.
#define BUSTER_IMPORT_PATTERN_BYTES 16

// The section names the classes and input metadata depend on, each with how many of its bytes a name must match:
// all of them and the NUL, or a dotted family prefix for .data.rel.ro, .ctors and .dtors; and the two prefixes that say
// whether an atom keeps its section's name (import_section_name_is_kept).
typedef enum ImportPattern
{
    IMPORT_PATTERN_INIT,
    IMPORT_PATTERN_FINI,
    IMPORT_PATTERN_EH_FRAME,
    IMPORT_PATTERN_SFRAME,
    IMPORT_PATTERN_DATA_RELRO,
    IMPORT_PATTERN_DATA_RELRO_DOT,
    IMPORT_PATTERN_INIT_ARRAY,
    IMPORT_PATTERN_FINI_ARRAY,
    IMPORT_PATTERN_CTORS,
    IMPORT_PATTERN_CTORS_DOT,
    IMPORT_PATTERN_DTORS,
    IMPORT_PATTERN_DTORS_DOT,
    IMPORT_PATTERN_GNU_STACK,
    IMPORT_PATTERN_DOT,
    IMPORT_PATTERN_NOTE,
    IMPORT_PATTERNS,
} ImportPattern;

extern const char import_section_patterns[IMPORT_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES];

// 0xff in each of the first `bytes` of a pattern's 16 bytes: the bytes of a name the vector passes compare with it.
#define BUSTER_IMPORT_PATTERN_MASK(bytes) \
    { \
        (uint8_t)-((bytes) > 0), \
        (uint8_t)-((bytes) > 1), \
        (uint8_t)-((bytes) > 2), \
        (uint8_t)-((bytes) > 3), \
        (uint8_t)-((bytes) > 4), \
        (uint8_t)-((bytes) > 5), \
        (uint8_t)-((bytes) > 6), \
        (uint8_t)-((bytes) > 7), \
        (uint8_t)-((bytes) > 8), \
        (uint8_t)-((bytes) > 9), \
        (uint8_t)-((bytes) > 10), \
        (uint8_t)-((bytes) > 11), \
        (uint8_t)-((bytes) > 12), \
        (uint8_t)-((bytes) > 13), \
        (uint8_t)-((bytes) > 14), \
        (uint8_t)-((bytes) > 15), \
    }

static inline bool import_type_is_unread_relocations(uint32_t type)
{
    return type == SHT_REL || type == BUSTER_IMPORT_SHT_CREL;
}

__attribute__((noinline)) bool import_relocations_unread(const ImportElf* elf, const Elf64_Shdr* header);

uint8_t import_fixup_kind(uint32_t type);

uint8_t import_got_kind(uint8_t kind, const uint8_t* bytes, uint64_t offset, int64_t addend);

// An object's symbol table: its entries, its string table, and its extended section indices (SHT_SYMTAB_SHNDX) when
// it has them.
typedef struct ImportSymbols ImportSymbols;
struct ImportSymbols
{
    uint32_t section;
    String8 entries;
    uint32_t count;
    String8 names;
    String8 extended;
};

ImportResult import_symbols(const ImportElf* elf, ImportSymbols* symbols);

Elf64_Sym import_symbol(const ImportSymbols* symbols, uint32_t index);

bool import_symbol_section(const ImportSymbols* symbols, uint32_t index, const Elf64_Sym* symbol, uint32_t* section);

ImportResult import_sections(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, ImportObject* object);

bool import_symbol_flags(const Elf64_Sym* symbol, uint8_t* flags);

ImportResult import_object_symbols(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t unit, uint8_t source, ImportObject* object);

uint32_t* import_sort_relocations(const String8 entries, uint32_t* order, uint32_t* spare, uint64_t n);

ImportResult import_relocation_entries(Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom, String8 entries, uint64_t file_offset, Arena* arena);

ImportResult import_relocations(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t index, const ImportObject* object, Arena* arena);

ImportResult import_object_groups(const ImportElf* elf, const ImportSymbols* symbols, ImportObject* object, Arena* arena);

// Extracts and validates COMDAT groups using precollected SHT_GROUP section indices and SHF_GROUP bitset, avoiding
// repeated section-header scans, and checks orphan SHF_GROUP flags 64 bytes (512 sections) at a time with AVX-512.
typedef struct ImportGroupGlobalCache ImportGroupGlobalCache;
struct ImportGroupGlobalCache
{
    const uint8_t* const* names;
    const uint32_t* lengths;
    const uint64_t* hashes;
    uint32_t first_global;
    uint32_t count;
};

ImportResult import_vector_groups_cached(const ImportElf* elf, const ImportSymbols* symbols,
                                                                        const uint32_t* group_headers, uint32_t group_count,
                                                                        uint64_t member_words, const uint8_t* shf_group_bits,
                                                                        const ImportGroupGlobalCache* global_cache,
                                                                        ImportObject* object, uint64_t* out_hashes, uint8_t* out_hashed, Arena* arena);

// ---------------------------------------------------------------------------------------------------------------------
// Objects, eight records at a time
//
// import_object reads the sections, the symbols and the relocations eight records at a time, one per 64-bit lane, and
// writes the link's columns directly, past their counts: the records the passes above add one at a time, in the same
// order. Each check they make is a lane mask here. A pass stops at the first record a mask refuses, the records before
// it added, and says of it what the pass above would: of a record that fails several checks, the one that pass meets
// first. What an object of a compiler never has is read all the same, off the common path: a common symbol, a second
// relocation section for a section, a names table that ends without a NUL, and tables without room for a record of
// every entry, which a batch then counts its own records for (#3453). Each pass:
//   - Sections: 8 headers, a row each, transposed (link_transpose_words) so that a vector holds one field of 8
//     sections; their bounds, alignments and classes as masks, the 16 first bytes of each name compared with the names
//     the classes depend on (import_section_patterns); the atoms compressed into the columns (vpcompressq in registers,
//     then masked stores), and each section's atom id expanded into its lane.
//   - Symbols: 8 entries of 24 bytes in 3 vectors, transposed into their 3 words (import_load_records3); each one's
//     atom by its section, with the atom's class and size, a scalar load per symbol and column rather than a gather
//     (vpgatherdd zmm is 64 µops on Zen 5); then the classification and the columns, as for sections. The names: each
//     one's length from a masked 64-byte load, their hashes 8 at a time (link_hash_names), and their bytes copied into
//     one push from the name arena for the object's names.
//   - Relocations: 8 entries in 3 vectors the same way; each type's kind and field width from a 64-byte table in a
//     register (vpermb); the order and overlap checks against the previous lane's field end (valignq); wide addends
//     numbered in the side table by expanding their ranks; then the batch's targets, one gather by the indices in its
//     entries (vpgatherqd into a ymm, eight lanes: against a scalar load per fixup it measured the same or faster,
//     docs/commands/import.md). A section whose
//     entries are out of offset order is read again from a copy sorted by an LSD radix sort of keys built 8 at a time,
//     and one the pass refuses once more in that order, for the first entry that is refused and why.

// The passes' batch: eight records, one per 64-bit lane.
#define BUSTER_IMPORT_BATCH 8

// The relocation types import_kind_table covers: every type a kind names is below it.
#define BUSTER_IMPORT_KIND_TYPES 64
// import_kind_table's entries: the kind in the low bits, whether it is a GOT kind (import_got_kind), and in the top
// bit whether its field is 8 bytes rather than 4.
#define BUSTER_IMPORT_KIND_BITS 0x1f
#define BUSTER_IMPORT_KIND_GOT 0x40
#define BUSTER_IMPORT_KIND_WIDE_SHIFT 7

// The low 32 bits of a 64-bit lane.
#define BUSTER_IMPORT_LOW32 0xffffffffull

// What the link's tables and the arenas held before an object: where its records begin, and what a caller that
// reads an object again returns them to.
typedef struct ImportMark ImportMark;
struct ImportMark
{
    uint32_t names;
    uint32_t atoms;
    uint32_t symbols;
    uint32_t fixups;
    uint32_t wide_addends;
    uint32_t priorities;
    uint64_t name_bytes;
    uint64_t arena;
};

typedef struct ImportVectorSections ImportVectorSections;
struct ImportVectorSections
{
    uint32_t* symbol_tables;
    uint32_t symbol_table_count;
    uint32_t* extended;
    uint32_t extended_count;
    uint32_t* relocations;
    uint32_t relocation_count;
    bool grouped;
};

ImportMark import_mark(const Link* link, const Arena* arena);

uint32_t import_lane_mask(uint32_t count);

uint32_t import_lanes_equal(__m512i lanes, uint64_t value);

uint32_t import_lanes_have(__m512i lanes, uint64_t bits);

void import_store64(void* destination, __m512i lanes, uint32_t count);

void import_store32(void* destination, __m512i lanes, uint32_t count);

void import_store32_batch(void* destination, __m512i lanes);

void import_store16(void* destination, __m512i lanes, uint32_t count);

void import_store8(void* destination, __m512i lanes, uint32_t count);

void import_load_records3(const char* records, uint32_t count, __m512i* words);

// Unbranched load and transpose of a full 8-record batch of 24-byte ELF entries (Elf64_Rela / Elf64_Sym).
static inline __attribute__((always_inline)) void import_load_records3_8(const char* records, __m512i* words)
{
    const __m512i r0 = _mm512_loadu_si512(records);
    const __m512i r1 = _mm512_loadu_si512(records + 64);
    const __m512i r2 = _mm512_loadu_si512(records + 128);
    const __m512i t0 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0), r1);
    const __m512i t1 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1), r1);
    const __m512i t2 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2), r1);
    words[0] = _mm512_permutex2var_epi64(t0, _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0), r2);
    words[1] = _mm512_permutex2var_epi64(t1, _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0), r2);
    words[2] = _mm512_permutex2var_epi64(t2, _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0), r2);
}

void import_load_records3_words12(const char* records, uint32_t count, __m512i* word1, __m512i* word2);

uint64_t import_name_length(String8 table, uint64_t offset);

__mmask8 import_match_names(__m512i first, __m512i second, const char* pattern, const uint8_t* mask, uint32_t bytes);

// What the section pass knows of a section's name: bit p is set when its first 16 bytes match import_section_patterns[p]
// in that pattern's bytes. A link's header pass (linker/resolve.c) keeps one per section, so that the names, which lie
// all
// over the string table and miss the caches at every section, are read once in a link and not again by the section
// pass.
typedef uint16_t ImportNameMatches;
_Static_assert(IMPORT_PATTERNS <= 8 * sizeof(ImportNameMatches), "a bit for each section name pattern");

// The first 16 bytes of the names of 8 sections, whose headers are `rows` (sh_name is a row's low 32 bits): each name's
// bytes 0 to 7 in its lane of `first` and its bytes 8 to 15 in its lane of `second`, none read past the table, and zeros
// for a lane that isn't `active` or whose name is outside the table.
static inline __attribute__((always_inline)) void import_section_name_rows_batch(String8 names, const char* row_base, const __m512i* rows, uint32_t active,
                                                                               __m512i* first, __m512i* second)
{
    __m128i name_rows[BUSTER_IMPORT_BATCH];
    bool fast_loaded = false;
    if (BUSTER_LIKELY(active == 0xff && names.length >= 16))
    {
        const uint64_t safe_end = names.length - 16;
        uint32_t n0 = 0;
        uint32_t n1 = 0;
        uint32_t n2 = 0;
        uint32_t n3 = 0;
        uint32_t n4 = 0;
        uint32_t n5 = 0;
        uint32_t n6 = 0;
        uint32_t n7 = 0;
        if (row_base != 0)
        {
            const char* p = row_base;
            __asm__("" : "+r"(p));
            memcpy(&n0, p + 0 * sizeof(Elf64_Shdr), sizeof(n0));
            memcpy(&n1, p + 1 * sizeof(Elf64_Shdr), sizeof(n1));
            memcpy(&n2, p + 2 * sizeof(Elf64_Shdr), sizeof(n2));
            memcpy(&n3, p + 3 * sizeof(Elf64_Shdr), sizeof(n3));
            memcpy(&n4, p + 4 * sizeof(Elf64_Shdr), sizeof(n4));
            memcpy(&n5, p + 5 * sizeof(Elf64_Shdr), sizeof(n5));
            memcpy(&n6, p + 6 * sizeof(Elf64_Shdr), sizeof(n6));
            memcpy(&n7, p + 7 * sizeof(Elf64_Shdr), sizeof(n7));
        }
        else
        {
            n0 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[0]));
            n1 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[1]));
            n2 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[2]));
            n3 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[3]));
            n4 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[4]));
            n5 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[5]));
            n6 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[6]));
            n7 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[7]));
        }
        const uint32_t max01 = n0 > n1 ? n0 : n1;
        const uint32_t max23 = n2 > n3 ? n2 : n3;
        const uint32_t max45 = n4 > n5 ? n4 : n5;
        const uint32_t max67 = n6 > n7 ? n6 : n7;
        const uint32_t max03 = max01 > max23 ? max01 : max23;
        const uint32_t max47 = max45 > max67 ? max45 : max67;
        const uint32_t max_n = max03 > max47 ? max03 : max47;
        if (BUSTER_LIKELY(max_n <= safe_end))
        {
            name_rows[0] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n0));
            name_rows[1] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n1));
            name_rows[2] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n2));
            name_rows[3] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n3));
            name_rows[4] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n4));
            name_rows[5] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n5));
            name_rows[6] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n6));
            name_rows[7] = _mm_loadu_si128((const __m128i*)(const void*)(names.pointer + n7));
            fast_loaded = true;
        }
    }
    if (!fast_loaded)
    {
        for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
        {
            const uint32_t name = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(rows[r]));
            const bool within = (active >> r & 1) != 0 && name < names.length;
            const uint64_t place = within ? name : 0;
            const uint64_t remaining = names.length - place;
            const __mmask16 loaded = within ? (__mmask16)_bzhi_u32(0xffff, (uint32_t)(remaining < 16 ? remaining : 16)) : 0;
            name_rows[r] = _mm_maskz_loadu_epi8(loaded, names.pointer + place);
        }
    }
    // Names 0 to 3 and 4 to 7, each in a 128-bit chunk; then the chunks' low words and their high words.
    __m512i low = _mm512_castsi128_si512(name_rows[0]);
    __m512i high = _mm512_castsi128_si512(name_rows[4]);
    low = _mm512_inserti32x4(low, name_rows[1], 1);
    low = _mm512_inserti32x4(low, name_rows[2], 2);
    low = _mm512_inserti32x4(low, name_rows[3], 3);
    high = _mm512_inserti32x4(high, name_rows[5], 1);
    high = _mm512_inserti32x4(high, name_rows[6], 2);
    high = _mm512_inserti32x4(high, name_rows[7], 3);
    *first = _mm512_permutex2var_epi64(low, _mm512_set_epi64(14, 12, 10, 8, 6, 4, 2, 0), high);
    *second = _mm512_permutex2var_epi64(low, _mm512_set_epi64(15, 13, 11, 9, 7, 5, 3, 1), high);
}

__m512i import_name_matches(__m512i first, __m512i second);

__m512i import_kind_table(void);

bool import_vector_sections_mode(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, const ImportNameMatches* name_matches,
                                        const uint8_t* classed_bits, bool sections_validated, ImportObject* object, ImportVectorSections* found, ImportResult* refusal,
                                        bool skip_zero_columns, AtomId lane_atom_base);

bool import_vector_sections(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, const ImportNameMatches* name_matches,
                                   const uint8_t* classed_bits, bool sections_validated, ImportObject* object, ImportVectorSections* found, ImportResult* refusal);

bool import_vector_symbol_table(const ImportElf* elf, const ImportVectorSections* found, ImportSymbols* symbols, ImportResult* failure);

__m512i import_vector_symbol_sections(__m512i word0, const ImportSymbols* symbols, uint32_t first, uint32_t count, uint32_t* indirect);

bool import_vector_symbols_mode(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t unit, uint8_t source, bool borrow_names, ImportObject* object,
                                       Arena* scratch, ImportResult* refusal, bool skip_zero_columns, bool skip_name_hashes);

// Where a pass of import_vector_fixups stores: the fixups' columns from the first free record, the link's or a
// scratch copy's, and the side table of wide addends from its first free entry, which is entry `wide_base` of the
// link's.
typedef struct ImportFixupColumns ImportFixupColumns;
struct ImportFixupColumns
{
    uint32_t* offset;
    SymbolId* target;
    int32_t* addend;
    uint8_t* kind;
    // The input entry's ELF type per fixup (0 for R_X86_64_NONE's skipped slots never stored): --emit-relocs'
    // provenance column in the link's table.
    uint32_t* elf_type;
    int64_t* wide_addends;
    uint32_t wide_base;
};

typedef struct ImportFixupCheck ImportFixupCheck;
struct ImportFixupCheck
{
    const uint32_t* special_bits;
    const uint32_t* shared_func_bits;
    const uint8_t* sym_flags;
    const uint8_t* sym_source;
    uint32_t* copied;
    // The atoms' classes in a link that marks its read-only words' copies too (import_fixup_mark_words), or 0.
    const uint8_t* word_classes;
    SymbolId min_special_sym;
    SymbolId max_special_sym;
    SymbolId min_local_special;
    SymbolId max_local_special;
    SymbolId min_global_special;
    SymbolId max_global_special;
    uint32_t obj_special_count;
    SymbolId obj_special_sym[8];
    uint8_t obj_special_shared_func;
    uint8_t obj_special_scanned;
    bool atomic_copied;
};

typedef struct ImportFixupObjSpecial ImportFixupObjSpecial;
struct ImportFixupObjSpecial
{
    SymbolId sym[8];
    uint8_t count;
    uint8_t shared_func;
};

static inline void import_fixup_check_scan_range(const ImportFixupCheck* base, const SymbolId* symbols, uint32_t begin, uint32_t end,
                                                 SymbolId min_sym, SymbolId max_sym, ImportFixupCheck* out, uint32_t* io_count)
{
    uint32_t count = *io_count;
    if (count <= 8 && begin < end && min_sym != UINT32_MAX && min_sym <= max_sym)
    {
        const __m512i min_v = _mm512_set1_epi32((int)min_sym);
        const __m512i max_v = _mm512_set1_epi32((int)max_sym);
        for (uint32_t i = begin; count <= 8 && i < end; i += 16)
        {
            const uint32_t rem = end - i;
            const __mmask16 lanes = rem >= 16 ? 0xffffu : (__mmask16)_bzhi_u32(0xffffu, rem);
            const __m512i s = _mm512_maskz_loadu_epi32(lanes, symbols + i);
            uint32_t cand = (uint32_t)(_mm512_mask_cmp_epu32_mask(lanes, s, min_v, _MM_CMPINT_GE) &
                                       _mm512_mask_cmp_epu32_mask(lanes, s, max_v, _MM_CMPINT_LE));
            for (; cand != 0 && count <= 8; cand &= cand - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(cand);
                const SymbolId sym = symbols[i + lane];
                if ((base->special_bits[sym >> 5] & (UINT32_C(1) << (sym & 31))) != 0)
                {
                    bool seen = false;
                    for (uint32_t k = 0; k < count; k += 1)
                    {
                        if (out->obj_special_sym[k] == sym)
                        {
                            seen = true;
                        }
                    }
                    if (!seen)
                    {
                        if (count < 8)
                        {
                            out->obj_special_sym[count] = sym;
                            const uint8_t sym_flags = base->sym_flags[sym];
                            const uint8_t sym_source = base->sym_source[sym];
                            const bool is_shared = sym_source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || sym_source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
                            const bool is_func = (sym_flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
                            if (is_shared && is_func)
                            {
                                out->obj_special_shared_func |= (uint8_t)(1u << count);
                            }
                            count += 1;
                        }
                        else
                        {
                            count = 9;
                        }
                    }
                }
            }
        }
        *io_count = count;
    }
}

// Pre-scans one object's mapped symbol table for special (TLS or shared) symbols so import_vector_fixups avoids per-batch gathers.
static inline BUSTER_MAYBE_UNUSED void import_fixup_check_for_object(const ImportFixupCheck* base, const SymbolId* symbols, uint32_t first_global,
                                                                        uint32_t symbol_count, ImportFixupCheck* out)
{
    *out = *base;
    out->obj_special_count = 0;
    out->obj_special_shared_func = 0;
    out->obj_special_scanned = 1;
    if (base->special_bits != 0 && symbols != 0 && symbol_count != 0)
    {
        uint32_t count = 0;
        const uint32_t split = first_global < symbol_count ? first_global : symbol_count;
        import_fixup_check_scan_range(base, symbols, 0, split, base->min_local_special, base->max_local_special, out, &count);
        import_fixup_check_scan_range(base, symbols, split, symbol_count, base->min_global_special, base->max_global_special, out, &count);
        out->obj_special_count = count;
    }
}

// What a pass of import_vector_fixups stored: `added` fixups and `wide` wide addends, and the lanes of the entries that
// can't be fixups (`failed`) and of the fields that start before the end of the one before them (`unordered`), each
// nonzero if a batch had one, which ends the pass; whether a fixup's symbol has no record (`missing`); and what the
// check of the targets found (`binding`, BUSTER_IMPORT_BINDING_*).
typedef struct ImportVectorFixups ImportVectorFixups;
struct ImportVectorFixups
{
    uint32_t added;
    uint32_t wide;
    uint32_t failed;
    uint32_t unordered;
    uint32_t missing;
    uint32_t binding;
};

// A target rule failed; and an ABS64 names a library's variable in a link that asks for such words (word_classes).
#define BUSTER_IMPORT_BINDING_FAILED 1u
#define BUSTER_IMPORT_BINDING_WORD 2u

_Static_assert(offsetof(Elf64_Rela, r_info) == 8 && sizeof(((Elf64_Rela*)0)->r_info) == 8, "Elf64_Rela.r_info layout");

// Loads 8 target symbols directly from Elf64_Rela r_info high words via scalar loads instead of microcoded vpgatherqd.
static inline __attribute__((always_inline)) __m256i import_gather_targets_full(const char* batch, const SymbolId* imported)
{
    const char* p = batch;
    __asm__("" : "+r"(p));
    uint32_t s0, s1, s2, s3, s4, s5, s6, s7;
    memcpy(&s0, p + 0 * sizeof(Elf64_Rela) + 12, sizeof(s0));
    memcpy(&s1, p + 1 * sizeof(Elf64_Rela) + 12, sizeof(s1));
    uint64_t p01 = (uint64_t)imported[s0] | ((uint64_t)imported[s1] << 32);
    __asm__("" : "+r"(p01));
    memcpy(&s2, p + 2 * sizeof(Elf64_Rela) + 12, sizeof(s2));
    memcpy(&s3, p + 3 * sizeof(Elf64_Rela) + 12, sizeof(s3));
    uint64_t p23 = (uint64_t)imported[s2] | ((uint64_t)imported[s3] << 32);
    __asm__("" : "+r"(p23));
    memcpy(&s4, p + 4 * sizeof(Elf64_Rela) + 12, sizeof(s4));
    memcpy(&s5, p + 5 * sizeof(Elf64_Rela) + 12, sizeof(s5));
    uint64_t p45 = (uint64_t)imported[s4] | ((uint64_t)imported[s5] << 32);
    __asm__("" : "+r"(p45));
    memcpy(&s6, p + 6 * sizeof(Elf64_Rela) + 12, sizeof(s6));
    memcpy(&s7, p + 7 * sizeof(Elf64_Rela) + 12, sizeof(s7));
    uint64_t p67 = (uint64_t)imported[s6] | ((uint64_t)imported[s7] << 32);
    __asm__("" : "+r"(p67));
    return _mm256_set_epi64x((long long)p67, (long long)p45, (long long)p23, (long long)p01);
}

// Branch-free masked gather using a known-valid active lane index so inactive lanes never fault or stall on vpgatherqd.
static inline __attribute__((always_inline)) __m256i import_gather_targets_masked(const char* batch, __mmask8 named, const SymbolId* imported)
{
    __m256i result = _mm256_setzero_si256();
    if (named != 0)
    {
        const char* p = batch;
        __asm__("" : "+r"(p));
        const uint32_t m = (uint32_t)named;
        const uint32_t safe = (uint32_t)__builtin_ctz(m);
        uint32_t s0, s1, s2, s3, s4, s5, s6, s7;
        memcpy(&s0, p + (((m & (1u << 0)) != 0 ? 0u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s0));
        memcpy(&s1, p + (((m & (1u << 1)) != 0 ? 1u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s1));
        uint64_t p01 = (uint64_t)imported[s0] | ((uint64_t)imported[s1] << 32);
        __asm__("" : "+r"(p01));
        memcpy(&s2, p + (((m & (1u << 2)) != 0 ? 2u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s2));
        memcpy(&s3, p + (((m & (1u << 3)) != 0 ? 3u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s3));
        uint64_t p23 = (uint64_t)imported[s2] | ((uint64_t)imported[s3] << 32);
        __asm__("" : "+r"(p23));
        memcpy(&s4, p + (((m & (1u << 4)) != 0 ? 4u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s4));
        memcpy(&s5, p + (((m & (1u << 5)) != 0 ? 5u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s5));
        uint64_t p45 = (uint64_t)imported[s4] | ((uint64_t)imported[s5] << 32);
        __asm__("" : "+r"(p45));
        memcpy(&s6, p + (((m & (1u << 6)) != 0 ? 6u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s6));
        memcpy(&s7, p + (((m & (1u << 7)) != 0 ? 7u : safe) * sizeof(Elf64_Rela) + 12u), sizeof(s7));
        uint64_t p67 = (uint64_t)imported[s6] | ((uint64_t)imported[s7] << 32);
        __asm__("" : "+r"(p67));
        result = _mm256_maskz_mov_epi32(named, _mm256_set_epi64x((long long)p67, (long long)p45, (long long)p23, (long long)p01));
    }
    return result;
}

// Marks a library's symbol as one that a copy relocation defines (foreign_link_copies). Lanes may mark the same one.
static inline void import_mark_copy(uint32_t* copied, SymbolId target, bool atomic)
{
    const uint32_t word = target / 32;
    const uint32_t bit = UINT32_C(1) << (target % 32);
    if (!atomic)
    {
        copied[word] |= bit;
    }
    else if ((__atomic_load_n(&copied[word], __ATOMIC_RELAXED) & bit) == 0)
    {
        __atomic_fetch_or(&copied[word], bit, __ATOMIC_RELAXED);
    }
}

void import_mark_word_copies(const uint8_t* kinds, const SymbolId* targets, uint32_t count, const uint8_t* sources, const uint8_t* flags,
                                    uint32_t* copied, bool atomic);

__attribute__((noinline, cold)) void import_fixup_mark_words(const ImportFixupCheck* check, AtomId atom, const uint8_t* kinds, const SymbolId* targets, uint32_t count);

__attribute__((noinline, cold)) uint32_t import_vector_fixups_check_lanes(const ImportFixupCheck* check, __m256i kept_targets, __m512i kept_kinds, uint32_t check_lanes);

static inline __attribute__((always_inline)) uint32_t import_vector_fixups_special_check(const ImportFixupCheck* check, __mmask8 stored, __m256i kept_targets, __m512i kept_kinds)
{
    const uint64_t tls_kinds = (1ull << BUSTER_LINK_FIXUP_TPOFF32) | (1ull << BUSTER_LINK_FIXUP_GOTTPOFF) |
                               (1ull << BUSTER_LINK_FIXUP_TLSGD) | (1ull << BUSTER_LINK_FIXUP_TLSLD) |
                               (1ull << BUSTER_LINK_FIXUP_DTPOFF32) | (1ull << BUSTER_LINK_FIXUP_TPOFF64) |
                               (1ull << BUSTER_LINK_FIXUP_DTPOFF64);
    const __mmask8 tls_k = _mm512_mask_test_epi64_mask(stored, _mm512_srlv_epi64(_mm512_set1_epi64((long long)tls_kinds), kept_kinds), _mm512_set1_epi64(1));
    const uint64_t shared_func_ok_kinds = (1ull << BUSTER_LINK_FIXUP_CALL) | (1ull << BUSTER_LINK_FIXUP_CALL_GOT) |
                                          (1ull << BUSTER_LINK_FIXUP_LOAD_GOT) | (1ull << BUSTER_LINK_FIXUP_GOTPCREL) |
                                          (1ull << BUSTER_LINK_FIXUP_ABS64);
    __mmask8 special = 0;
    if (check->obj_special_count == 0)
    {
    }
    else if (check->obj_special_count <= 8)
    {
        for (uint32_t k = 0; k < check->obj_special_count; k += 1)
        {
            __mmask8 hit = _mm256_mask_cmpeq_epi32_mask(stored, kept_targets, _mm256_set1_epi32((int)check->obj_special_sym[k]));
            if (hit != 0 && ((check->obj_special_shared_func >> k) & 1u) != 0)
            {
                const __mmask8 ok_kind = _mm512_mask_test_epi64_mask(hit, _mm512_srlv_epi64(_mm512_set1_epi64((long long)shared_func_ok_kinds), kept_kinds),
                                                                     _mm512_set1_epi64(1));
                hit = (__mmask8)(hit & ~ok_kind);
            }
            special |= hit;
        }
    }
    else if (check->min_special_sym <= check->max_special_sym)
    {
        const __mmask8 spec_cand = _mm256_mask_cmp_epu32_mask(stored, kept_targets, _mm256_set1_epi32((int)check->min_special_sym), _MM_CMPINT_GE) &
                                   _mm256_mask_cmp_epu32_mask(stored, kept_targets, _mm256_set1_epi32((int)check->max_special_sym), _MM_CMPINT_LE);
        if (spec_cand != 0)
        {
            SymbolId tgts[BUSTER_IMPORT_BATCH];
            _mm256_storeu_si256((__m256i*)(void*)tgts, kept_targets);
            const uint32_t* spec_bits = check->special_bits;
            const uint32_t* sf_bits = check->shared_func_bits;
            __mmask8 sf_lanes = 0;
            for (uint32_t m = spec_cand; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                const uint32_t sym = tgts[lane];
                if (((spec_bits[sym >> 5] >> (sym & 31u)) & 1u) != 0)
                {
                    special |= (__mmask8)(1u << lane);
                    if (sf_bits != 0 && ((sf_bits[sym >> 5] >> (sym & 31u)) & 1u) != 0)
                    {
                        sf_lanes |= (__mmask8)(1u << lane);
                    }
                }
            }
            if (sf_lanes != 0)
            {
                const __mmask8 ok_kind = _mm512_mask_test_epi64_mask(sf_lanes, _mm512_srlv_epi64(_mm512_set1_epi64((long long)shared_func_ok_kinds), kept_kinds),
                                                                     _mm512_set1_epi64(1));
                special = (__mmask8)(special & ~(sf_lanes & ok_kind));
            }
        }
    }
    const uint32_t check_lanes = (uint32_t)(tls_k | special);
    uint32_t binding = 0;
    if (BUSTER_UNLIKELY(check_lanes != 0))
    {
        binding = import_vector_fixups_check_lanes(check, kept_targets, kept_kinds, check_lanes);
    }
    return binding;
}

__attribute__((noinline)) void import_vector_fixups_tail(const ImportFixupColumns* columns, const char* batch, uint32_t n, uint64_t atom_size,
                                                                const uint8_t* atom_bytes, const SymbolId* imported, uint32_t symbol_count,
                                                                __m512i last_end, __m512i kinds, const ImportFixupCheck* check, ImportVectorFixups* result);

// The batches of the relocation pass over `count` entries at `records`, the section's or their sorted copy: each entry
// but R_X86_64_NONE's stored as a fixup in `columns`, with its symbol's record in `imported` as its target and a GOT
// kind's instruction checked in the atom's bytes (`atom_bytes`, or 0), until a batch has an entry that can't be one or
// a field out of order: the first field starts at or after `fields_end`, where the atom's earlier fixups end. Nothing
// is committed: the caller decides. Inlined into each of its callers, a section's own pass and the pass of one out of
// the ordinary, so that each has it with its own constants.
static inline __attribute__((always_inline)) ImportVectorFixups import_vector_fixups(const ImportFixupColumns* columns, const char* records, uint64_t count, uint64_t atom_size,
                                                                                     const uint8_t* atom_bytes, const SymbolId* imported, uint32_t symbol_count, uint64_t fields_end,
                                                                                     __m512i kinds, const ImportFixupCheck* check)
{
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i size = _mm512_set1_epi64((long long)atom_size);
    // A symbol index names a record's symbol when it is neither 0 nor past the table: one less is below this.
    const __m512i symbol_bound = _mm512_set1_epi64(symbol_count != 0 ? symbol_count - 1 : 0);
    ImportVectorFixups result = { 0 };
    // The end of the last fixup's field, in the last lane.
    __m512i last_end = _mm512_set1_epi64((long long)fields_end);
    // The columns, in locals, which the stores can't change.
    uint32_t* offsets = columns->offset;
    SymbolId* targets = columns->target;
    int32_t* addend_column = columns->addend;
    uint8_t* kinds_column = columns->kind;
    uint32_t* elf_types = columns->elf_type;
    int64_t* wide_addends = columns->wide_addends;
    const __m512i wide_base = _mm512_set1_epi64(columns->wide_base);
    uint64_t first = 0;
    for (; (result.failed | result.unordered) == 0 && first + BUSTER_IMPORT_BATCH <= count; first += BUSTER_IMPORT_BATCH)
    {
        if (first + 32 < count)
        {
            _mm_prefetch(records + (first + 32) * sizeof(Elf64_Rela), _MM_HINT_T0);
        }
        const char* batch = records + first * sizeof(Elf64_Rela);
        __m512i words[3];
        import_load_records3_8(batch, words);
        // Elf64_Rela's words: r_offset; r_info, the type in the low 32 bits and the symbol in the high 32; r_addend.
        const __m512i offset = words[0];
        const __m512i type = _mm512_and_si512(words[1], _mm512_set1_epi64(BUSTER_IMPORT_LOW32));
        const __m512i symbol = _mm512_srli_epi64(words[1], 32);
        // R_X86_64_NONE entries are skipped.
        const __mmask8 kept = _mm512_test_epi64_mask(type, type);
        const uint32_t present = kept;
        const __m512i entry = _mm512_maskz_and_epi64(_mm512_cmplt_epu64_mask(type, _mm512_set1_epi64(BUSTER_IMPORT_KIND_TYPES)), _mm512_permutexvar_epi8(type, kinds),
                                                     _mm512_set1_epi64(0xff));
        const __m512i kind = _mm512_and_si512(entry, _mm512_set1_epi64(BUSTER_IMPORT_KIND_BITS));
        const __m512i width = _mm512_sllv_epi64(_mm512_set1_epi64(4), _mm512_srli_epi64(entry, BUSTER_IMPORT_KIND_WIDE_SHIFT));
        const __m512i end = _mm512_add_epi64(offset, width);
        // The entries that are fixups: of a kind, of a symbol of the table, their fields within the atom and 32 bits.
        const __mmask8 named = _mm512_mask_cmplt_epu64_mask(kept, _mm512_sub_epi64(symbol, _mm512_set1_epi64(1)), symbol_bound);
        const __mmask8 valid = _mm512_mask_cmple_epu64_mask(_mm512_mask_cmple_epu64_mask(_mm512_mask_test_epi64_mask(named, kind, kind), offset, _mm512_set1_epi64(UINT32_MAX)), end, size);
        result.failed = present & ~(uint32_t)valid;
        // Each target, its symbol's record: 8 scalar loads when all 8 lanes are named, avoiding microcoded vpgatherqd.
        const __m256i target = BUSTER_LIKELY((uint32_t)named == 0xffu) ?
                                   import_gather_targets_full(batch, imported) :
                                   import_gather_targets_masked(batch, named, imported);
        result.missing |= _mm256_mask_testn_epi32_mask(named, target, target);
        // A GOT kind's fixup is one only where its instruction is one a linker may rewrite (import_got_kind).
        const uint32_t got = _mm512_mask_test_epi64_mask(kept, entry, _mm512_set1_epi64(BUSTER_IMPORT_KIND_GOT));
        uint32_t plain = 0;
        if (got != 0 && result.failed == 0)
        {
            if (atom_bytes == 0)
            {
                plain = got;
            }
            else
            {
                const __mmask8 got_m = (__mmask8)got;
                const __mmask8 is_call = _mm512_mask_cmpeq_epi64_mask(got_m, kind, _mm512_set1_epi64(BUSTER_LINK_FIXUP_CALL_GOT));
                const __mmask8 is_load = got_m & (__mmask8)~is_call;
                const __mmask8 addend_ok = _mm512_mask_cmpeq_epi64_mask(got_m, words[2], _mm512_set1_epi64(-4));
                const __mmask8 call_off = _mm512_mask_cmpge_epu64_mask(is_call & addend_ok, offset, _mm512_set1_epi64(2));
                const __mmask8 load_off = _mm512_mask_cmpge_epu64_mask(is_load & addend_ok, offset, _mm512_set1_epi64(3));
                const __mmask8 check_m = call_off | load_off;
                __mmask8 relaxable = 0;
                if (check_m != 0)
                {
                    for (uint32_t m = check_m; m != 0; m &= m - 1)
                    {
                        const uint32_t lane = (uint32_t)__builtin_ctz(m);
                        uint64_t r_off = 0;
                        memcpy(&r_off, batch + (uint64_t)lane * sizeof(Elf64_Rela), sizeof(r_off));
                        const bool is_ld = ((load_off >> lane) & 1u) != 0;
                        uint32_t code = 0;
                        memcpy(&code, atom_bytes + r_off - (is_ld ? 3 : 2), sizeof(code));
                        const bool ok = is_ld ? (code & 0x00c7fff0u) == 0x00058b40u : ((code & 0xffffu) == 0x15ffu || (code & 0xffffu) == 0x25ffu);
                        relaxable |= (__mmask8)(ok ? (1u << lane) : 0u);
                    }
                }
                plain = got & ~(uint32_t)relaxable;
            }
        }
        const __m512i fixup_kind = _mm512_mask_blend_epi64((__mmask8)plain, kind, _mm512_set1_epi64(BUSTER_LINK_FIXUP_GOTPCREL));
        // Most batches have neither R_X86_64_NONE entries, which the compression drops, nor wide addends.
        __m512i fields = offset;
        __m512i ends = end;
        __m512i addends = words[2];
        __m512i kept_kinds = fixup_kind;
        __m512i kept_types = type;
        __m256i kept_targets = target;
        __m512i batch_end = end;
        uint32_t fixup_count = BUSTER_IMPORT_BATCH;
        __mmask8 stored = 0xffu;
        const bool all_kept = (uint32_t)kept == 0xffu;
        if (!BUSTER_LIKELY(all_kept))
        {
            fixup_count = (uint32_t)__builtin_popcount(present);
            stored = (__mmask8)import_lane_mask(fixup_count);
            fields = _mm512_maskz_compress_epi64(kept, offset);
            ends = _mm512_maskz_compress_epi64(kept, end);
            addends = _mm512_maskz_compress_epi64(kept, words[2]);
            kept_kinds = _mm512_maskz_compress_epi64(kept, fixup_kind);
            kept_types = _mm512_maskz_compress_epi64(kept, type);
            kept_targets = _mm256_maskz_compress_epi32(kept, target);
            // The last fixup's end, in the last lane: the last batch's still, of a batch without a fixup.
            batch_end = _mm512_mask_permutexvar_epi64(last_end, fixup_count != 0 ? 0xff : 0, _mm512_set1_epi64((long long)fixup_count - 1), ends);
        }
        // Each field starts at or after the end of the one before it: the previous lane's, or the last batch's.
        const __m512i previous = _mm512_alignr_epi64(ends, last_end, 7);
        result.unordered = _mm512_mask_cmplt_epu64_mask(stored, fields, previous);
        last_end = batch_end;
        if (check != 0 && (result.failed | result.unordered | result.missing) == 0 && stored != 0)
        {
            result.binding |= import_vector_fixups_special_check(check, stored, kept_targets, kept_kinds);
        }
        // An addend outside int32 goes to the side table, and the fixup gets its index there.
        const uint32_t wides = _mm512_mask_cmpgt_epu64_mask(stored, _mm512_add_epi64(addends, _mm512_set1_epi64(1ll << 31)), _mm512_set1_epi64(UINT32_MAX));
        __m512i field_addends = addends;
        __m512i kind_bytes = kept_kinds;
        if (wides != 0)
        {
            const uint32_t wide_count = (uint32_t)__builtin_popcount(wides);
            const __m512i places = _mm512_add_epi64(_mm512_add_epi64(lane_index, wide_base), _mm512_set1_epi64(result.wide));
            field_addends = _mm512_mask_blend_epi64((__mmask8)wides, addends, _mm512_maskz_expand_epi64((__mmask8)wides, places));
            kind_bytes = _mm512_mask_or_epi64(kept_kinds, (__mmask8)wides, kept_kinds, _mm512_set1_epi64(BUSTER_LINK_FIXUP_WIDE));
            import_store64(wide_addends + result.wide, _mm512_maskz_compress_epi64((__mmask8)wides, addends), wide_count);
            result.wide += wide_count;
        }
        if (BUSTER_LIKELY(all_kept))
        {
            _mm256_storeu_si256((__m256i*)(void*)(offsets + result.added), _mm512_cvtepi64_epi32(fields));
            if (elf_types != 0)
            {
                _mm256_storeu_si256((__m256i*)(void*)(elf_types + result.added), _mm512_cvtepi64_epi32(kept_types));
            }
            _mm256_storeu_si256((__m256i*)(void*)(targets + result.added), kept_targets);
            _mm256_storeu_si256((__m256i*)(void*)(addend_column + result.added), _mm512_cvtepi64_epi32(field_addends));
            const uint64_t kind8 = (uint64_t)_mm_cvtsi128_si64(_mm512_cvtepi64_epi8(kind_bytes));
            memcpy(kinds_column + result.added, &kind8, sizeof(kind8));
            result.added += BUSTER_IMPORT_BATCH;
        }
        else
        {
            _mm256_mask_storeu_epi32(offsets + result.added, stored, _mm512_cvtepi64_epi32(fields));
            if (elf_types != 0)
            {
                _mm256_mask_storeu_epi32(elf_types + result.added, stored, _mm512_cvtepi64_epi32(kept_types));
            }
            _mm256_mask_storeu_epi32(targets + result.added, stored, kept_targets);
            _mm256_mask_storeu_epi32(addend_column + result.added, stored, _mm512_cvtepi64_epi32(field_addends));
            _mm_mask_storeu_epi8(kinds_column + result.added, stored, _mm512_cvtepi64_epi8(kind_bytes));
            result.added += fixup_count;
        }
    }
    if ((result.failed | result.unordered) == 0 && first < count)
    {
        import_vector_fixups_tail(columns, records + first * sizeof(Elf64_Rela), (uint32_t)(count - first), atom_size, atom_bytes, imported, symbol_count,
                                  last_end, kinds, check, &result);
    }
    return result;
}

bool import_vector_relocation_entries(Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom, String8 entries, uint64_t file_offset, bool unordered,
                                             __m512i kinds, const ImportFixupCheck* check, uint32_t unit, bool* out_checked, Arena* scratch, ImportResult* refusal);

__attribute__((noinline)) bool import_vector_relocations(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t index, const ImportObject* object, bool unordered,
                                                                __m512i kinds, const ImportFixupCheck* check, uint32_t unit, bool* out_checked, Arena* scratch, ImportResult* refusal);

// What the relocation pass keeps of an object from one of its sections to the next, in its caller's locals: the
// object's section headers and maps, the fixups' columns and their room, the tables a fixup is checked against, and
// the fixups' counts, which the link's table has again after import_fixup_pass_end. No store between two sections makes
// the pass load any of them again.
typedef struct ImportFixupPass ImportFixupPass;
struct ImportFixupPass
{
    LinkFixups* fixups;
    const char* file;
    const char* headers;
    const AtomId* section_atoms;
    const SymbolId* imported;
    uint32_t* offsets;
    SymbolId* targets;
    int32_t* addends;
    uint8_t* kinds;
    uint32_t* elf_types;
    int64_t* wide_addends;
    const uint64_t* atom_sizes;
    uint8_t* const* atom_bytes;
    const uint32_t* atom_units;
    FixupId* fixup_begins;
    uint32_t* fixup_counts;
    const ImportFixupCheck* check;
    uint32_t unit;
    bool all_checked;
    uint32_t capacity;
    uint32_t wide_capacity;
    uint32_t section_count;
    uint32_t symbol_section;
    uint32_t symbol_count;
    FixupId next;
    uint32_t wide_next;
};

// The relocation pass of `object`'s sections, the file `elf`'s, whose symbol table is `symbols`, into the link's tables.
static inline __attribute__((always_inline)) ImportFixupPass import_fixup_pass_begin(Link* link, const ImportElf* elf, const ImportSymbols* symbols, const ImportObject* object)
{
    LinkFixups* fixups = &link->fixups;
    const ImportFixupPass result = {
        .fixups = fixups,
        .file = elf->bytes.pointer,
        .headers = elf->bytes.pointer + elf->section_offset,
        .section_atoms = object->section_atoms,
        .imported = object->symbols,
        .offsets = fixups->offset,
        .targets = fixups->target,
        .addends = fixups->addend,
        .kinds = fixups->kind,
        .elf_types = fixups->elf_type,
        .wide_addends = fixups->wide_addends,
        .atom_sizes = link->atoms.size,
        .atom_bytes = link->atoms.bytes,
        .atom_units = link->atoms.unit,
        .fixup_begins = link->atoms.fixup_begin,
        .fixup_counts = link->atoms.fixup_count,
        .capacity = fixups->capacity,
        .wide_capacity = fixups->wide_capacity,
        .section_count = elf->section_count,
        .symbol_section = symbols->section,
        .symbol_count = symbols->count,
        .next = fixups->count,
        .wide_next = fixups->wide_count,
    };
    return result;
}

// Gives the link's table the pass's counts: before anything else reads them, and when the pass is over.
static inline __attribute__((always_inline)) void import_fixup_pass_end(const ImportFixupPass* pass)
{
    pass->fixups->count = pass->next;
    pass->fixups->wide_count = pass->wide_next;
}

// Takes the table's counts again, after something else added to them.
static inline __attribute__((always_inline)) void import_fixup_pass_resume(ImportFixupPass* pass)
{
    pass->next = pass->fixups->count;
    pass->wide_next = pass->fixups->wide_count;
}

// A section's `count` entries at `entries`, of a table the caller checked, as the fixups of its atom, straight into the
// table's columns past the pass's count (import_vector_fixups), when the section is as a compiler writes it: its atom
// has bytes and no fixups yet, the tables have room for a fixup and a wide addend of every entry, every entry is a
// fixup or R_X86_64_NONE, and the fields are in offset order. Returns whether it took them; of a section it didn't,
// which adds nothing, `unordered` says whether the fields being out of order is all that kept it.
static inline __attribute__((always_inline)) bool import_fixup_pass_section(ImportFixupPass* pass, AtomId atom, const char* entries, uint64_t count, __m512i kinds, bool* unordered)
{
    bool taken = false;
    *unordered = false;
    const bool unit_ok = pass->check == 0 || pass->atom_units[atom] == pass->unit;
    if (count <= pass->capacity - pass->next && count <= pass->wide_capacity - pass->wide_next && pass->fixup_counts[atom] == 0 && pass->atom_bytes[atom] != 0)
    {
        const ImportFixupColumns columns = {
            .offset = pass->offsets + pass->next,
            .target = pass->targets + pass->next,
            .addend = pass->addends + pass->next,
            .kind = pass->kinds + pass->next,
            .elf_type = pass->elf_types != 0 ? pass->elf_types + pass->next : 0,
            .wide_addends = pass->wide_addends + pass->wide_next,
            .wide_base = pass->wide_next,
        };
        const ImportFixupCheck* row_check = unit_ok ? pass->check : 0;
        const ImportVectorFixups stored = import_vector_fixups(&columns, entries, count, pass->atom_sizes[atom], pass->atom_bytes[atom], pass->imported, pass->symbol_count, 0,
                                                               kinds, row_check);
        taken = (stored.failed | stored.unordered | stored.missing) == 0;
        *unordered = stored.failed == 0 && stored.unordered != 0;
        if (taken && pass->check != 0 && (!unit_ok || (stored.binding & BUSTER_IMPORT_BINDING_FAILED) != 0))
        {
            pass->all_checked = false;
        }
        if (taken && BUSTER_UNLIKELY((stored.binding & BUSTER_IMPORT_BINDING_WORD) != 0))
        {
            import_fixup_mark_words(row_check, atom, columns.kind, columns.target, stored.added);
        }
        if (taken && stored.added != 0)
        {
            pass->fixup_begins[atom] = pass->next;
            pass->fixup_counts[atom] = stored.added;
        }
        pass->next += taken ? stored.added : 0;
        pass->wide_next += taken ? stored.wide : 0;
    }
    return taken;
}

// One SHT_RELA section of the pass's object, `index`, as its atom's fixups: by import_fixup_pass_section when the section
// is a table of Elf64_Rela entries of the object's symbol table and as a compiler writes it. Any other section, and one
// whose pass has an entry it can't take or a field out of order, is import_vector_relocations', which reads it again
// and says in `refusal` what it refuses. Returns whether the section was taken.
static inline __attribute__((always_inline)) bool import_fixup_pass_relocations(ImportFixupPass* pass, Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t index,
                                                                                const ImportObject* object, __m512i kinds, Arena* scratch, ImportResult* refusal)
{
    const char* header = pass->headers + (uint64_t)index * sizeof(Elf64_Shdr);
    uint64_t entries_offset;
    uint64_t entries_size;
    uint64_t entry_size;
    uint32_t linked;
    uint32_t applied;
    memcpy(&entries_offset, header + offsetof(Elf64_Shdr, sh_offset), sizeof(entries_offset));
    memcpy(&entries_size, header + offsetof(Elf64_Shdr, sh_size), sizeof(entries_size));
    memcpy(&entry_size, header + offsetof(Elf64_Shdr, sh_entsize), sizeof(entry_size));
    memcpy(&linked, header + offsetof(Elf64_Shdr, sh_link), sizeof(linked));
    memcpy(&applied, header + offsetof(Elf64_Shdr, sh_info), sizeof(applied));
    const uint64_t count = entries_size / sizeof(Elf64_Rela);
    // A table of the object's symbol table's, for one of its sections. The file holds its entries, as the object's
    // checks found (import_elf): it is an SHT_RELA section, the only ones a caller lists.
    const bool table = (entry_size == sizeof(Elf64_Rela) || entry_size == 0) && count * sizeof(Elf64_Rela) == entries_size && pass->symbol_section != 0 &&
                       linked == pass->symbol_section && applied != SHN_UNDEF && applied < pass->section_count;
    const AtomId atom = table ? pass->section_atoms[applied] : 0;
    // A section without an atom, or without entries, has no fixups.
    const bool empty = table && (atom == 0 || count == 0);
    bool unordered = false;
    bool result = empty || (table && import_fixup_pass_section(pass, atom, pass->file + entries_offset, count, kinds, &unordered));
    if (!result)
    {
        import_fixup_pass_end(pass);
        bool fallback_checked = false;
        result = import_vector_relocations(link, elf, symbols, index, object, unordered, kinds, pass->check, pass->unit, &fallback_checked, scratch, refusal);
        if (!result || (pass->check != 0 && !fallback_checked))
        {
            pass->all_checked = false;
        }
        import_fixup_pass_resume(pass);
    }
    return result;
}

// A relocation section's `entries`, which needn't be the file's, as the fixups of `atom`: by import_fixup_pass_section
// when they are whole Elf64_Rela entries as a compiler writes them, and otherwise by
// import_vector_relocation_entries, which reads them again and says in `refusal` what it refuses. Returns whether
// they were taken.
static inline __attribute__((always_inline)) bool import_fixup_pass_entries(ImportFixupPass* pass, Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom,
                                                                            String8 entries, __m512i kinds, Arena* scratch, ImportResult* refusal)
{
    const uint64_t count = entries.length / sizeof(Elf64_Rela);
    const bool table = count * sizeof(Elf64_Rela) == entries.length && entries.pointer != 0;
    const bool empty = table && (atom == 0 || count == 0);
    bool unordered = false;
    bool result = empty || (table && import_fixup_pass_section(pass, atom, entries.pointer, count, kinds, &unordered));
    if (!result)
    {
        import_fixup_pass_end(pass);
        bool fallback_checked = false;
        result = import_vector_relocation_entries(link, symbols, object, atom, entries, 0, unordered, kinds, pass->check, pass->unit, &fallback_checked, scratch, refusal);
        if (!result || (pass->check != 0 && !fallback_checked))
        {
            pass->all_checked = false;
        }
        import_fixup_pass_resume(pass);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Archives

#define BUSTER_IMPORT_ARCHIVE_MAGIC "!<arch>\n"
#define BUSTER_IMPORT_THIN_ARCHIVE_MAGIC "!<thin>\n"
#define BUSTER_IMPORT_ARCHIVE_HEADER_BYTES 60

bool import_archive_size(const char* field, uint64_t* value);

// The special members GNU ar writes first: the symbol index, then the long names' table (their bytes are after their
// headers in a thin archive too).
typedef struct ImportArchiveSpecials ImportArchiveSpecials;
struct ImportArchiveSpecials
{
    // The symbol index's bytes, the width of its numbers (4 or 8; 0 without an index) and its header's offset.
    String8 table;
    uint32_t width;
    uint64_t table_offset;
    // Where the members start.
    uint64_t first_member;
};

__attribute__((noinline)) ImportResult import_archive_specials(ImportArchiveIndex* archive_index, String8 bytes, ImportArchiveSpecials* specials);

// Whether `length` bytes at a and b are the same: one masked 64-byte load of each for <= 64 bytes, or inline
// 64-byte AVX-512 compares and a masked tail for longer names without calling memcmp.
static inline bool import_same_bytes(const uint8_t* a, const uint8_t* b, uint64_t length)
{
    bool result = true;
    if (a != b)
    {
        if (length > 64)
        {
            if (length <= 128)
            {
                const __m512i a0 = _mm512_loadu_si512(a);
                const __m512i b0 = _mm512_loadu_si512(b);
                const __m512i a1 = _mm512_loadu_si512(a + length - 64);
                const __m512i b1 = _mm512_loadu_si512(b + length - 64);
                result = (_mm512_cmpneq_epi8_mask(a0, b0) | _mm512_cmpneq_epi8_mask(a1, b1)) == 0;
            }
            else
            {
                for (uint64_t at = 0; result && at + 64 < length; at += 64)
                {
                    result = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(a + at), _mm512_loadu_si512(b + at)) == 0;
                }
                if (result)
                {
                    const uint64_t tail = length - 64;
                    result = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(a + tail), _mm512_loadu_si512(b + tail)) == 0;
                }
            }
        }
        else if (length >= 16)
        {
            if (length >= 32)
            {
                const __m256i a0 = _mm256_loadu_si256((const __m256i*)(const void*)a);
                const __m256i b0 = _mm256_loadu_si256((const __m256i*)(const void*)b);
                const __m256i a1 = _mm256_loadu_si256((const __m256i*)(const void*)(a + length - 32));
                const __m256i b1 = _mm256_loadu_si256((const __m256i*)(const void*)(b + length - 32));
                const __m256i x = _mm256_or_si256(_mm256_xor_si256(a0, b0), _mm256_xor_si256(a1, b1));
                result = _mm256_testz_si256(x, x) != 0;
            }
            else
            {
                const __m128i a0 = _mm_loadu_si128((const __m128i*)(const void*)a);
                const __m128i b0 = _mm_loadu_si128((const __m128i*)(const void*)b);
                const __m128i a1 = _mm_loadu_si128((const __m128i*)(const void*)(a + length - 16));
                const __m128i b1 = _mm_loadu_si128((const __m128i*)(const void*)(b + length - 16));
                const __m128i x = _mm_or_si128(_mm_xor_si128(a0, b0), _mm_xor_si128(a1, b1));
                result = _mm_testz_si128(x, x) != 0;
            }
        }
        else
        {
            const __mmask16 m = (__mmask16)_bzhi_u32(0xffffu, (uint32_t)length);
            result = _mm_mask_cmpneq_epi8_mask(m, _mm_maskz_loadu_epi8(m, a), _mm_maskz_loadu_epi8(m, b)) == 0;
        }
    }
    return result;
}

// The bucket's places in order, each hash compared, then the bytes of an equal one: a bucket holds about one export. One
// whose version has a bit of `skipped` is passed over.
static inline uint32_t import_library_lookup(const ImportLibrary* library, const uint8_t* name, uint64_t length, uint64_t hash, uint16_t skipped)
{
    const ImportExports* exports = &library->exports;
    const ImportNameIndex* index = &library->index;
    uint32_t result = 0;
    uint32_t begin = 0;
    uint32_t end = 0;
    import_index_bucket(index, hash, &begin, &end);
    for (uint32_t place = begin; result == 0 && place < end; place += 1)
    {
        const uint32_t export = index->order[place];
        const bool same = (exports->version[export] & skipped) == 0 && index->hash[place] == hash && exports->length[export] == length &&
                          import_same_bytes(exports->name[export], name, length);
        result = same ? export + 1 : 0;
    }
    return result;
}

// The sections a library's reader reads: .dynsym, .gnu.version, .gnu.version_d and .dynamic, each the first of its type
// (0 for none).
typedef struct ImportLibrarySections ImportLibrarySections;
struct ImportLibrarySections
{
    uint32_t dynsym;
    uint32_t versym;
    uint32_t verdef;
    uint32_t dynamic;
};

// .dynsym's checks, and the tables it links to: its entries, its names, and .gnu.version's indices of the same count.
typedef struct ImportDynamicSymbols ImportDynamicSymbols;
struct ImportDynamicSymbols
{
    String8 entries;
    uint64_t count;
    String8 names;
    String8 versions;
};

ImportResult import_library_symbols(const ImportElf* elf, const ImportLibrarySections* sections, ImportDynamicSymbols* symbols);
