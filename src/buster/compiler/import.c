// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The import path's readers (docs/object-writer-and-linker.md, "Linking other compilers' objects" and "The runtime
// snapshot"): ELF relocatable objects into the link representation (link.c), archives' members and symbol index,
// shared libraries' dynamic symbols and version definitions, and the commands of the linker scripts that libc.so and
// GCC's _asneeded scripts are. Step 5 imports the C runtime's files with them (runtime.c); step 7 extends them to
// foreign inputs, with resolution, COMDAT groups, relaxations and the vector parse.
//
// Every reader takes a file's bytes as a slice and checks each offset, size, count and index it reads against the
// slice or the table it indexes, with checked arithmetic, before it reads there. A malformed file gets an ImportResult
// that says what is wrong and where (the section, symbol or relocation index, and the byte offset), never a read
// outside its bytes. Fields are read with memcpy, so nothing is assumed about the bytes' alignment.
//
// Objects (import_object), into the tables of a link with room for them (import_object_capacity says how much):
//   - Sections: each allocated section the representation has a class for becomes one atom of that class, the class lld
//     would give its output section, by type, flags and name (import_section_class). Its bytes point into the file's
//     bytes, which the caller keeps for as long as the link and lets the link write: an executable patches atoms in
//     place. Unallocated sections, notes and .sframe are dropped: GCC 16's crt objects have an .sframe, which lld copies
//     and GNU ld merges, and which the representation has no class for (libc.a's .gnu.warning.* and .note.stapsdt go
//     too). An init or fini array's .init_array.N or .fini_array.N gets priority N (link_add_priority), as a
//     legacy .ctors.N/.dtors.N gets 65535-N in its array class (#5028; the conversion reverses their entries).
//     A SHT_PREINIT_ARRAY section's entries keep link order in the preinit class, with no priorities (buster#5027).
//     SHT_REL sections are unsupported.
//   - Groups (libc.a's DW.ref.__gcc_personality_v0 and .stapsdt.base are COMDAT): each becomes an ImportGroup with
//     its sections, which are imported as any others; the caller keeps the first COMDAT group of each signature
//     and discards the rest, while a group without GRP_COMDAT (clang's profile-instrumentation groups) is never
//     deduplicated, its signature irrelevant (buster#5048). A section with SHF_GROUP in no group or in two, and a
//     group with flags other than GRP_COMDAT or none, are unsupported.
//   - Symbols: each one defined in an atom becomes a symbol of the given source there, with its name, value, size,
//     type (an IFUNC's among them), binding and visibility; each absolute one (SHN_ABS), a symbol of source ABSOLUTE
//     with its value and without an atom; each undefined one, a symbol of source NONE without an atom; and each section
//     symbol, an unnamed local at its atom's start, which relocations against the section refer to. FILE symbols, and
//     locals defined in dropped sections, become none. A global common one (SHN_COMMON, its value a power of two)
//     becomes a BUSTER_LINK_SYMBOL_COMMON symbol of its own zero-filled atom, of its size and alignment, as the
//     emission and the assembler make one (#1849). GNU_UNIQUE symbols, other commons, and absolute TLS symbols and
//     IFUNCs, are unsupported.
//   - Relocations: each entry of an atom's .rela section becomes one of its fixups, of the kind its type names (the
//     inverse of the object writer's object_relocation_types), with its target and addend, in offset order: sorted
//     if the file's aren't. Other types are unsupported.
// Nothing is resolved: a reference to a name that another file defines stays a reference to this object's undefined
// symbol, which the caller binds.
//
// Archives (import_archive): GNU's format, with its symbol index (32- or 64-bit) and its table of long names. The
// members are slices of the archive's bytes, and the index maps each name to the member that defines it. A thin
// archive (!<thin>, ar's T) has the same index and long names, but its members' bytes are files of their own, named by
// paths relative to the archive's directory, and only their headers are in the archive: each member's bytes are then
// empty, at the end of its header, and ImportArchive.thin tells the caller to open the file its name gives.
//
// Shared libraries (import_library): the soname, the version definitions, and from .dynsym the names it defines, each
// with its default version (name@@VERSION, or unversioned), type and size, indexed by link_hash (ImportNameIndex), and
// the names it refers to without defining them, which decide what a program exports (docs/object-writer-and-linker.md,
// "Exports"), each with its .gnu.version index; and apart, the names it defines at versions other than their defaults
// (name@VERSION), which only a reference that requires that version binds to. An IFUNC is exported as a function, as
// linkers show it in a program's .dynsym.
//
// Each file has one reader (docs/object-writer-and-linker.md, "Step 5's phases, data-parallel"; #3453): an object's
// reads eight records at a time in 64-bit lanes, a shared library's eight entries at a time, and an archive's its index
// eight entries at a time and each header's size in a vector. Each reads every form and reports what is wrong and
// where itself. The passes of an object a record at a time (import_sections, import_object_symbols,
// import_relocations) are link-foreign's exact path's (#4359), and the order the reader refuses things in is theirs.
//
// Linker scripts (import_script): OUTPUT_FORMAT, GROUP and INPUT, whose inputs are paths or -l names, each of which
// AS_NEEDED can mark, and comments. A name in double quotes is one word, spaces and all, without its quotes and with no
// escapes inside them, as GNU ld and lld read it (#4199); quoted, it is a path, never a -l name or AS_NEEDED, as GNU ld
// takes it. Any other command is an error.
//
// main.c includes this file after link.c, whose representation it fills, lane.c, whose arenas it uses, and
// object_writer.c, whose relocation types it reads the other way. import_object takes BUSTER_LINKER_ENTRY rather than
// static: main.c's units compile it in one unit alone (link.c). Layout, in this order:
//   - API: ImportError, ImportResult, the readers' outputs and the entry points' prototypes.
//   - Bytes: bounded reads, strings and the ELF header and section table (ImportElf).
//   - Objects: import_section_class, import_fixup_kind, import_object_capacity and the passes a record at a time.
//   - Objects, eight records at a time: ImportMark, the vector helpers (import_load_records3, import_name_rows,
//     import_kind_table), the section, symbol and relocation passes and import_object.
//   - Archives: import_archive_size and import_vector_member, the index (import_archive_specials,
//     import_archive_index_ordered, import_archive_index_sorted, import_archive_lazy) and import_archive.
//   - Shared libraries: the versions, the names' index (import_exclusive_scan, import_index_build,
//     import_index_bucket), import_library_find, the sections, the soname, the names' pass (import_library_names) and
//     import_library.
//   - Linker scripts: import_script.

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <elf.h>

#include "buster/compiler/inflate.h"

// SFrame's section type (binutils 2.40 and later), which older <elf.h> don't have.
#define BUSTER_IMPORT_SHT_GNU_SFRAME 0x6ffffff4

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
    // A symbol-valued right-hand side (`alias = dupfn;`, `x = ABSOLUTE(dupfn);`): the target's name, valued
    // by the conversion at the target's definition (#5036). Empty for a folded constant.
    String8 expr;
    // `alias = dupfn + 4;`'s offset from the target's definition (0 for a lone symbol).
    int64_t addend;
    // A right-hand side naming output sections (`x = ADDR(.text) + 0x1000;`): expr is the whole expression's
    // text, valued after layout (#5036); no constant folds from it and no compound op takes it as a base.
    bool section_expr;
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

// How many records importing the object can add to each table: what a link the caller makes for it needs room for.
static __attribute__((unused)) ImportResult import_object_capacity(String8 bytes, LinkCapacity* capacity, Arena* arena);
// Imports a relocatable object into `link` as input `unit`, its defined symbols of `source`; object->section_atoms and
// symbols are pushed from `arena`. One reader, eight records at a time, which reads every form and reports what is
// wrong and where: the first thing wrong in the order of the sections, then of the symbols, then of each relocation
// section's entries by offset. On failure, what was added before it stays in the link, and the tables may hold more
// past their counts.
BUSTER_LINKER_ENTRY __attribute__((unused)) ImportResult import_object(Link* link, String8 bytes, uint32_t unit, uint8_t source, Arena* arena, ImportObject* object);
// Reads an archive's members and symbol index; the arrays are pushed from `arena`, the names and bytes are slices of
// the archive's. One reader, which reads every form and reports what is wrong and where; on a failure the archive has
// no members and no symbols, and the arena may hold what was pushed.
static __attribute__((unused)) ImportResult import_archive(ImportArchive* archive, String8 bytes, Arena* arena);
// Reads an archive's symbol index alone (ImportArchiveIndex), without its members' headers: an archive without an index
// has no symbols and no members in it. The indexed members are numbered in archive order, whatever the index's order.
static __attribute__((unused)) ImportResult import_archive_lazy(ImportArchiveIndex* index, String8 bytes, Arena* arena);
// The header of the indexed member of rank `rank`: its name, its bytes (empty for a thin archive's member) and offset.
// A header that doesn't read, or a special member's, fails at its offset.
static __attribute__((unused)) ImportResult import_archive_member(ImportMember* member, String8 bytes, const ImportArchiveIndex* index, uint32_t rank);
// Reads a shared library's soname, versions, exports and references, and indexes the exports by hash; the arrays are
// pushed from `arena`, the names are slices of the library's bytes. One reader, eight entries at a time, which reports
// what is wrong and where (#3453).
static __attribute__((unused)) ImportResult import_library(ImportLibrary* library, String8 bytes, Arena* arena);
// The index of the library's first export of that name plus 1, or 0 if it doesn't export it.
static __attribute__((unused)) uint32_t import_library_find(const ImportLibrary* library, const uint8_t* name, uint64_t length, uint64_t hash);
// Indexes `count` items by their hashes (ImportNameIndex), pushed from `arena`; false if it can't hold them.
static __attribute__((unused)) bool import_index_build(ImportNameIndex* index, const uint64_t* hashes, uint32_t count, Arena* arena);
// The places in index->order of the bucket of `hash`: from *begin to *end.
static __attribute__((unused)) void import_index_bucket(const ImportNameIndex* index, uint64_t hash, uint32_t* begin, uint32_t* end);

// Reads a linker script's inputs; the array is pushed from `arena`, the names are slices of the script's bytes.
static __attribute__((unused)) ImportResult import_script(ImportScript* script, String8 bytes, Arena* arena);
static uint64_t import_strings_end(String8 table);

// ---------------------------------------------------------------------------------------------------------------------
// Bytes

static ImportResult import_fail(ImportError error, uint64_t offset)
{
    ImportResult result = {
        .error = error,
        .offset = offset,
    };
    return result;
}

// Whether [offset, offset + size) lies within `length` bytes.
static bool import_within(uint64_t length, uint64_t offset, uint64_t size)
{
    return offset <= length && size <= length - offset;
}

// The string at `offset` in a string table, without its NUL: false if the offset is outside the table or no NUL ends
// the string in it.
static bool import_string(String8 table, uint64_t offset, String8* string)
{
    bool result = offset < table.length;
    if (result)
    {
        const char* start = table.pointer + offset;
        const uint64_t remaining = table.length - offset;
        uint64_t length = 0;
        uint64_t found_nul = 0;
        uint64_t at = 0;
        while (at < remaining && found_nul == 0)
        {
            const uint64_t left = remaining - at;
            const __mmask64 mk = left >= 64 ? ~0ull : _bzhi_u64(~0ull, (uint32_t)left);
            const __m512i chunk = left >= 64 ? _mm512_loadu_si512(start + at) : _mm512_maskz_loadu_epi8(mk, start + at);
            found_nul = _mm512_mask_testn_epi8_mask(mk, chunk, chunk);
            if (found_nul != 0)
            {
                length = at + _tzcnt_u64(found_nul);
            }
            else
            {
                at += 64;
            }
        }
        result = found_nul != 0;
        string->pointer = (char*)start;
        string->length = result ? length : 0;
    }
    return result;
}

static bool import_equal(String8 string, const char* text)
{
    const uint64_t length = strlen(text);
    return string.length == length && memcmp(string.pointer, text, length) == 0;
}

static bool import_starts_with(String8 string, const char* text)
{
    const uint64_t length = strlen(text);
    return string.length >= length && memcmp(string.pointer, text, length) == 0;
}

static bool import_section_family(String8 name, const char* base)
{
    const uint64_t length = strlen(base);
    return import_starts_with(name, base) && (name.length == length || name.pointer[length] == '.');
}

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

static Elf64_Shdr import_section_header(const ImportElf* elf, uint32_t index)
{
    Elf64_Shdr header;
    memcpy(&header, elf->bytes.pointer + elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr), sizeof(header));
    return header;
}

// A section's contents: within the file, as import_elf checked, or empty for NOBITS.
static String8 import_section_bytes(const ImportElf* elf, const Elf64_Shdr* header)
{
    String8 result = { 0 };
    if (header->sh_type != SHT_NOBITS)
    {
        result.pointer = elf->bytes.pointer + header->sh_offset;
        result.length = header->sh_size;
    }
    return result;
}

// The contents of a table whose type its caller checked (a symbol, string, version or dynamic table, none of them
// NOBITS): the file's bytes at its offset, which import_elf checked.
static String8 import_table_bytes(const ImportElf* elf, const Elf64_Shdr* header)
{
    const String8 result = {
        .pointer = elf->bytes.pointer + header->sh_offset,
        .length = header->sh_size,
    };
    return result;
}

// Reads and checks the header of an ELF file of `type` (ET_REL or ET_DYN): 64-bit, little-endian, x86-64, the current
// version, with a table of Elf64_Shdr entries within the file. Past SHN_LORESERVE sections, the count and the names'
// index (*names) come from section 0, as the gABI has it. The sections themselves are import_elf's to check.
// The fixup kind an ELF32 (i386) relocation type names, or UINT32_MAX where the 32-bit type has no kind
// here (COPY/GLOB_DAT/JUMP_SLOT/RELATIVE/DTPMOD and the TLS descriptor forms live only in dynamic inputs).
static uint32_t import_elf32_kind(uint32_t type)
{
    uint32_t result = UINT32_MAX;
    switch (type)
    {
    case 0: result = BUSTER_LINK_FIXUP_NONE; break;
    case 1: result = BUSTER_LINK_FIXUP_ABS32; break;
    case 2: result = BUSTER_LINK_FIXUP_PC32; break;
    case 3: result = BUSTER_LINK_FIXUP_GOT32; break;
    case 4: result = BUSTER_LINK_FIXUP_CALL; break;
    case 9: result = BUSTER_LINK_FIXUP_GOTOFF32; break;
    case 10: result = BUSTER_LINK_FIXUP_GOTPC32; break;
    case 14: result = BUSTER_LINK_FIXUP_TPOFF32; break;
    case 15: result = BUSTER_LINK_FIXUP_GOTTPOFF; break;
    case 17: result = BUSTER_LINK_FIXUP_TPOFF32; break;
    case 20: result = BUSTER_LINK_FIXUP_ABS16; break;
    case 21: result = BUSTER_LINK_FIXUP_PC16; break;
    case 22: result = BUSTER_LINK_FIXUP_ABS8; break;
    case 23: result = BUSTER_LINK_FIXUP_PC8; break;
    case 24: result = BUSTER_LINK_FIXUP_TLSGD; break;
    case 28: result = BUSTER_LINK_FIXUP_TLSLD; break;
    case 36: result = BUSTER_LINK_FIXUP_DTPOFF32; break;
    case 37: result = BUSTER_LINK_FIXUP_TPOFF32; break;
    case 38: result = BUSTER_LINK_FIXUP_SIZE32; break;
    case 43: result = BUSTER_LINK_FIXUP_GOT32; break;
    default: break;
    }
    return result;
}

// An ELF32 file widened to the ELF64 layout every reader here speaks: headers and program headers widened,
// symbol and relocation entries expanded (relocation types translated to the 64-bit numbers their kinds
// name), section contents copied after the headers. The copy lives in `arena` (the scan's or the link's).
static ImportResult import_elf32_normalize(String8 bytes, uint16_t type, Arena* arena, String8* normalized)
{
    ImportResult result = { 0 };
    Elf32_Ehdr header;
    memset(&header, 0, sizeof(header));
    if (bytes.length >= sizeof(header))
    {
        memcpy(&header, bytes.pointer, sizeof(header));
    }
    const bool identified = bytes.length >= sizeof(Elf32_Ehdr) && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 &&
                            header.e_ident[EI_CLASS] == ELFCLASS32 && header.e_ident[EI_DATA] == ELFDATA2LSB &&
                            header.e_ident[EI_VERSION] == EV_CURRENT && header.e_type == type && header.e_machine == EM_386 &&
                            header.e_version == EV_CURRENT;
    uint64_t count = 0;
    uint64_t phnum = 0;
    if (!identified || header.e_shoff == 0 || header.e_shentsize != sizeof(Elf32_Shdr) ||
        !import_within(bytes.length, header.e_shoff, sizeof(Elf32_Shdr)))
    {
        result = import_fail(IMPORT_ERROR_FORMAT, 0);
    }
    else
    {
        Elf32_Shdr first;
        memcpy(&first, bytes.pointer + header.e_shoff, sizeof(first));
        count = header.e_shnum != 0 ? header.e_shnum : first.sh_size;
        phnum = header.e_phnum != PN_XNUM ? header.e_phnum : first.sh_info;
        if (count == 0 || count > UINT32_MAX || !import_within(bytes.length, header.e_shoff, count * sizeof(Elf32_Shdr)) ||
            (phnum != 0 && (header.e_phentsize != sizeof(Elf32_Phdr) || !import_within(bytes.length, header.e_phoff, phnum * sizeof(Elf32_Phdr)))))
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf32_Ehdr, e_shnum));
            count = 0;
        }
    }
    Elf32_Shdr* sections = NULL;
    uint64_t* offsets = NULL;
    uint64_t* sizes = NULL;
    // The normalized layout: header, program headers, contents in section order, section headers last.
    uint64_t cursor = sizeof(Elf64_Ehdr) + phnum * sizeof(Elf64_Phdr);
    if (result.error == IMPORT_ERROR_NONE)
    {
        sections = arena_push(arena, count * sizeof(Elf32_Shdr), 8);
        offsets = arena_push(arena, count * sizeof(uint64_t), 8);
        sizes = arena_push(arena, count * sizeof(uint64_t), 8);
        if (sections == NULL || offsets == NULL || sizes == NULL)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
            count = 0;
        }
        else
        {
            memcpy(sections, bytes.pointer + header.e_shoff, count * sizeof(Elf32_Shdr));
        }
    }
    for (uint64_t i = 0; i < count && result.error == IMPORT_ERROR_NONE; i += 1)
    {
        const Elf32_Shdr* section = &sections[i];
        uint64_t size = section->sh_size;
        if (section->sh_type == SHT_SYMTAB || section->sh_type == SHT_DYNSYM)
        {
            if (section->sh_entsize != sizeof(Elf32_Sym) || size % sizeof(Elf32_Sym) != 0)
            {
                result = import_fail(IMPORT_ERROR_FORMAT, header.e_shoff + i * sizeof(Elf32_Shdr));
            }
            size = size / sizeof(Elf32_Sym) * sizeof(Elf64_Sym);
        }
        else if (section->sh_type == SHT_RELA)
        {
            if (section->sh_entsize != sizeof(Elf32_Rela) || size % sizeof(Elf32_Rela) != 0)
            {
                result = import_fail(IMPORT_ERROR_FORMAT, header.e_shoff + i * sizeof(Elf32_Shdr));
            }
            size = size / sizeof(Elf32_Rela) * sizeof(Elf64_Rela);
        }
        else if (section->sh_type == SHT_REL)
        {
            // i386 files carry SHT_REL: widened below to RELA with each entry's addend read from its field.
            if (section->sh_entsize != sizeof(Elf32_Rel) || size % sizeof(Elf32_Rel) != 0)
            {
                result = import_fail(IMPORT_ERROR_FORMAT, header.e_shoff + i * sizeof(Elf32_Shdr));
            }
            size = size / sizeof(Elf32_Rel) * sizeof(Elf64_Rela);
        }
        else if ((section->sh_flags & SHF_COMPRESSED) != 0)
        {
            // A zlib-compressed section normalizes uncompressed, its stream decompressed below: a REL section
            // against it reads its addends out of the decompressed bytes, and zstd's decoder stays with the
            // 64-bit debug path. The bound keeps a lying header from wrapping the layout's cursor.
            Elf32_Chdr chdr;
            memset(&chdr, 0, sizeof(chdr));
            if (size >= sizeof(Elf32_Chdr) && import_within(bytes.length, section->sh_offset, sizeof(Elf32_Chdr)))
            {
                memcpy(&chdr, bytes.pointer + section->sh_offset, sizeof(chdr));
            }
            if (size < sizeof(Elf32_Chdr) || chdr.ch_type != ELFCOMPRESS_ZLIB)
            {
                result = import_fail(IMPORT_ERROR_UNSUPPORTED, header.e_shoff + i * sizeof(Elf32_Shdr));
                result.section = (uint32_t)i;
                result.type = chdr.ch_type;
            }
            else if (chdr.ch_size > bytes.length * 64 + 1048576)
            {
                result = import_fail(IMPORT_ERROR_BOUNDS, header.e_shoff + i * sizeof(Elf32_Shdr));
                result.section = (uint32_t)i;
            }
            size = chdr.ch_size;
        }
        if (result.error == IMPORT_ERROR_NONE && section->sh_type != SHT_NOBITS && !import_within(bytes.length, section->sh_offset, section->sh_size))
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, header.e_shoff + i * sizeof(Elf32_Shdr));
            result.section = (uint32_t)i;
        }
        sizes[i] = size;
        offsets[i] = 0;
        if (i != 0)
        {
            cursor = (cursor + 7) & ~(uint64_t)7;
            offsets[i] = cursor;
        }
        if (i != 0 && section->sh_type != SHT_NOBITS)
        {
            cursor += size;
        }
    }
    const uint64_t shoff = (cursor + 7) & ~(uint64_t)7;
    const uint64_t total = shoff + count * sizeof(Elf64_Shdr);
    uint8_t* buffer = NULL;
    if (result.error == IMPORT_ERROR_NONE)
    {
        buffer = arena_push(arena, total, 8);
        if (buffer == NULL)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
        }
    }
    if (result.error == IMPORT_ERROR_NONE)
    {
        memset(buffer, 0, total);
        Elf64_Ehdr out;
        memset(&out, 0, sizeof(out));
        memcpy(out.e_ident, header.e_ident, EI_NIDENT);
        out.e_ident[EI_CLASS] = ELFCLASS64;
        out.e_type = header.e_type;
        out.e_machine = EM_X86_64;
        out.e_version = EV_CURRENT;
        out.e_entry = header.e_entry;
        out.e_phoff = phnum != 0 ? sizeof(Elf64_Ehdr) : 0;
        out.e_shoff = shoff;
        out.e_flags = header.e_flags;
        out.e_ehsize = sizeof(Elf64_Ehdr);
        out.e_phentsize = phnum != 0 ? sizeof(Elf64_Phdr) : 0;
        out.e_phnum = phnum < PN_XNUM ? (uint16_t)phnum : PN_XNUM;
        out.e_shentsize = sizeof(Elf64_Shdr);
        out.e_shnum = count < SHN_LORESERVE ? (uint16_t)count : 0;
        out.e_shstrndx = header.e_shstrndx;
        memcpy(buffer, &out, sizeof(out));
        for (uint64_t i = 0; i < phnum; i += 1)
        {
            Elf32_Phdr phdr;
            memcpy(&phdr, bytes.pointer + header.e_phoff + i * sizeof(Elf32_Phdr), sizeof(phdr));
            Elf64_Phdr converted = {
                .p_type = phdr.p_type,
                .p_flags = phdr.p_flags,
                .p_offset = phdr.p_offset,
                .p_vaddr = phdr.p_vaddr,
                .p_paddr = phdr.p_paddr,
                .p_filesz = phdr.p_filesz,
                .p_memsz = phdr.p_memsz,
                .p_align = phdr.p_align,
            };
            memcpy(buffer + sizeof(Elf64_Ehdr) + i * sizeof(Elf64_Phdr), &converted, sizeof(converted));
        }
    }
    for (uint64_t i = 1; i < count && result.error == IMPORT_ERROR_NONE; i += 1)
    {
        const Elf32_Shdr* section = &sections[i];
        if (section->sh_type == SHT_NOBITS)
        {
            continue;
        }
        uint8_t* place = buffer + offsets[i];
        const uint8_t* source = (const uint8_t*)bytes.pointer + section->sh_offset;
        if (section->sh_type == SHT_SYMTAB || section->sh_type == SHT_DYNSYM)
        {
            const uint64_t entries = section->sh_size / sizeof(Elf32_Sym);
            for (uint64_t e = 0; e < entries; e += 1)
            {
                Elf32_Sym sym;
                memcpy(&sym, source + e * sizeof(Elf32_Sym), sizeof(sym));
                Elf64_Sym converted = {
                    .st_name = sym.st_name,
                    .st_info = sym.st_info,
                    .st_other = sym.st_other,
                    .st_shndx = sym.st_shndx,
                    .st_value = sym.st_value,
                    .st_size = sym.st_size,
                };
                memcpy(place + e * sizeof(Elf64_Sym), &converted, sizeof(converted));
            }
        }
        else if (section->sh_type == SHT_REL)
        {
            const Elf32_Shdr* home = &sections[section->sh_info];
            const uint64_t entries = section->sh_size / sizeof(Elf32_Rel);
            // A compressed home's fields sit in its zlib stream: the addends come from the decompressed bytes.
            const uint8_t* home_bytes = (const uint8_t*)bytes.pointer + home->sh_offset;
            uint64_t home_length = home->sh_size;
            if ((home->sh_flags & SHF_COMPRESSED) != 0 && result.error == IMPORT_ERROR_NONE)
            {
                Elf32_Chdr chdr;
                memcpy(&chdr, home_bytes, sizeof(chdr));
                uint8_t* inflated = arena_push(arena, chdr.ch_size, 8);
                if (inflated == NULL || inflate_zlib == NULL || inflate_zlib(home_bytes + sizeof(chdr), home->sh_size - sizeof(chdr), inflated, chdr.ch_size) != INFLATE_ERROR_NONE)
                {
                    result = import_fail(inflated == NULL ? IMPORT_ERROR_MEMORY : IMPORT_ERROR_FORMAT, section->sh_offset);
                    result.section = (uint32_t)i;
                }
                else
                {
                    home_bytes = inflated;
                    home_length = chdr.ch_size;
                }
            }
            for (uint64_t e = 0; e < entries && result.error == IMPORT_ERROR_NONE; e += 1)
            {
                Elf32_Rel rela;
                memcpy(&rela, source + e * sizeof(Elf32_Rel), sizeof(rela));
                const uint32_t kind = import_elf32_kind(ELF32_R_TYPE(rela.r_info));
                if (kind == UINT32_MAX)
                {
                    result = import_fail(IMPORT_ERROR_FORMAT, section->sh_offset + e * sizeof(Elf32_Rel));
                    result.section = (uint32_t)i;
                    break;
                }
                const uint32_t width = link_fixup_kinds[kind].width;
                const uint64_t at = home->sh_offset + rela.r_offset;
                const bool home_compressed = (home->sh_flags & SHF_COMPRESSED) != 0;
                if (width == 0 || width > 8 || at > bytes.length || width > bytes.length - at ||
                    (home_compressed && (rela.r_offset > home_length || width > home_length - rela.r_offset)))
                {
                    result = import_fail(IMPORT_ERROR_BOUNDS, section->sh_offset + e * sizeof(Elf32_Rel));
                    result.section = (uint32_t)i;
                    break;
                }
                uint64_t field = 0;
                memcpy(&field, home_compressed ? home_bytes + rela.r_offset : (const uint8_t*)bytes.pointer + at, width);
                // A REL field holds a signed addend (a `.long sym - salign` is the field 0xfffff000 = -4096, as
                // GNU ld reads it): sign-extend below eight bytes whatever the kind.
                const int64_t addend = width < 8 && (field & (1ull << (width * 8 - 1))) != 0 ? (int64_t)(field | (~0ull << (width * 8))) : (int64_t)field;
                Elf64_Rela converted = {
                    .r_offset = rela.r_offset,
                    .r_info = ELF64_R_INFO(ELF32_R_SYM(rela.r_info), object_relocation_types[kind]),
                    .r_addend = addend,
                };
                memcpy(place + e * sizeof(Elf64_Rela), &converted, sizeof(converted));
            }
        }
        else if (section->sh_type == SHT_RELA)
        {
            const uint64_t entries = section->sh_size / sizeof(Elf32_Rela);
            for (uint64_t e = 0; e < entries; e += 1)
            {
                Elf32_Rela rela;
                memcpy(&rela, source + e * sizeof(Elf32_Rela), sizeof(rela));
                const uint32_t kind = import_elf32_kind(ELF32_R_TYPE(rela.r_info));
                if (kind == UINT32_MAX)
                {
                    result = import_fail(IMPORT_ERROR_FORMAT, section->sh_offset + e * sizeof(Elf32_Rela));
                    result.section = (uint32_t)i;
                    break;
                }
                Elf64_Rela converted = {
                    .r_offset = rela.r_offset,
                    .r_info = ELF64_R_INFO(ELF32_R_SYM(rela.r_info), object_relocation_types[kind]),
                    .r_addend = rela.r_addend,
                };
                memcpy(place + e * sizeof(Elf64_Rela), &converted, sizeof(converted));
            }
        }
        else if ((section->sh_flags & SHF_COMPRESSED) != 0)
        {
            Elf32_Chdr chdr;
            memcpy(&chdr, source, sizeof(chdr));
            if (inflate_zlib == NULL || inflate_zlib(source + sizeof(chdr), section->sh_size - sizeof(chdr), place, sizes[i]) != INFLATE_ERROR_NONE)
            {
                result = import_fail(IMPORT_ERROR_FORMAT, section->sh_offset);
                result.section = (uint32_t)i;
            }
        }
        else
        {
            memcpy(place, source, section->sh_size);
        }
    }
    if (result.error == IMPORT_ERROR_NONE)
    {
        for (uint64_t i = 0; i < count; i += 1)
        {
            const Elf32_Shdr* section = &sections[i];
            Elf64_Shdr converted = {
                .sh_name = section->sh_name,
                .sh_type = section->sh_type == SHT_REL ? SHT_RELA : section->sh_type,
                .sh_flags = section->sh_flags & ~(uint64_t)SHF_COMPRESSED,
                .sh_addr = section->sh_addr,
                .sh_offset = i == 0 ? 0 : offsets[i],
                .sh_size = i == 0 ? (count >= SHN_LORESERVE ? count : 0) : sizes[i],
                .sh_link = i == 0 ? (header.e_shstrndx == SHN_XINDEX ? header.e_shstrndx : 0) : section->sh_link,
                .sh_info = i == 0 ? (uint32_t)phnum : section->sh_info,
                .sh_addralign = section->sh_addralign,
                .sh_entsize = section->sh_type == SHT_SYMTAB || section->sh_type == SHT_DYNSYM     ? sizeof(Elf64_Sym)
                              : section->sh_type == SHT_RELA || section->sh_type == SHT_REL       ? sizeof(Elf64_Rela)
                                                                                                  : section->sh_entsize,
            };
            memcpy(buffer + shoff + i * sizeof(Elf64_Shdr), &converted, sizeof(converted));
        }
        *normalized = (String8){ .pointer = (char*)buffer, .length = total };
    }
    return result;
}

static ImportResult import_elf64_header(ImportElf* elf, String8 bytes, uint16_t type, uint32_t* names)
{
    ImportResult result = { 0 };
    *elf = (ImportElf){ 0 };
    *names = 0;
    elf->bytes = bytes;
    const bool header_fits = bytes.length >= sizeof(Elf64_Ehdr);
    // The header's fields are read from the file's bytes, and no copy of it is kept: read back from one in *elf, each
    // field waited for the 64-byte store that had copied it there (docs/commands/import.md).
    Elf64_Ehdr copy = { 0 };
    if (header_fits)
    {
        memcpy(&copy, bytes.pointer, sizeof(Elf64_Ehdr));
    }
    const Elf64_Ehdr* header = &copy;
    const bool identified = header_fits && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 &&
                            header->e_ident[EI_DATA] == ELFDATA2LSB && header->e_ident[EI_VERSION] == EV_CURRENT;
    if (!identified || header->e_type != type || header->e_machine != EM_X86_64 || header->e_version != EV_CURRENT)
    {
        result = import_fail(IMPORT_ERROR_FORMAT, 0);
    }
    else if (header->e_shoff == 0 || header->e_shentsize != sizeof(Elf64_Shdr) || !import_within(bytes.length, header->e_shoff, sizeof(Elf64_Shdr)))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shoff));
    }
    else
    {
        elf->section_offset = header->e_shoff;
        elf->section_count = 1;
        const Elf64_Shdr first = import_section_header(elf, 0);
        const uint64_t count = header->e_shnum != 0 ? header->e_shnum : first.sh_size;
        *names = header->e_shstrndx != SHN_XINDEX ? header->e_shstrndx : first.sh_link;
        if (count == 0 || count > UINT32_MAX || !import_within(bytes.length, header->e_shoff, count * sizeof(Elf64_Shdr)))
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shnum));
        }
        else
        {
            elf->section_count = (uint32_t)count;
        }
    }
    return result;
}

// An ELF file's header, an ELF32 one read through its ELF64 normalization (in `arena`, which it needs).
static ImportResult import_elf_header(ImportElf* elf, String8 bytes, uint16_t type, uint32_t* names, Arena* arena)
{
    ImportResult result = { 0 };
    if (bytes.length > EI_CLASS && bytes.pointer[EI_CLASS] == ELFCLASS32)
    {
        *elf = (ImportElf){ 0 };
        *names = 0;
        elf->bytes = bytes;
        String8 normalized = { 0 };
        result = arena != NULL ? import_elf32_normalize(bytes, type, arena, &normalized) : import_fail(IMPORT_ERROR_FORMAT, 0);
        if (result.error == IMPORT_ERROR_NONE)
        {
            result = import_elf64_header(elf, normalized, type, names);
            elf->is32 = true;
        }
    }
    else
    {
        result = import_elf64_header(elf, bytes, type, names);
    }
    return result;
}

// Whether section `names` can be the section names' table: a string table within the file. import_elf checks its bytes
// with every other section's, and import_object before it reads the names.
static bool import_elf_names(ImportElf* elf, uint32_t names)
{
    const bool result = names != SHN_UNDEF && names < elf->section_count && import_section_header(elf, names).sh_type == SHT_STRTAB;
    if (result)
    {
        const Elf64_Shdr table = import_section_header(elf, names);
        elf->section_names = import_within(elf->bytes.length, table.sh_offset, table.sh_size) ? import_section_bytes(elf, &table) : (String8){ 0 };
    }
    return result;
}

// Reads and checks the header and the section table of an ELF file of `type` (import_elf_header), each section's
// contents within the file (but a NOBITS section's), and the section names' table.
static ImportResult import_elf(ImportElf* elf, String8 bytes, uint16_t type, Arena* arena)
{
    uint32_t names = 0;
    ImportResult result = import_elf_header(elf, bytes, type, &names, arena);
    bytes = elf->bytes;
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < elf->section_count; index += 1)
    {
        const Elf64_Shdr section = import_section_header(elf, index);
        if (section.sh_type != SHT_NOBITS && !import_within(bytes.length, section.sh_offset, section.sh_size))
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
            result.section = index;
        }
    }
    if (result.error == IMPORT_ERROR_NONE && !import_elf_names(elf, names))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shstrndx));
    }
    return result;
}

// A section's name; false if it isn't a string of the names' table.
static bool import_section_name(const ImportElf* elf, const Elf64_Shdr* header, String8* name)
{
    return import_string(elf->section_names, header->sh_name, name);
}

// The table of `entry_size` entries a section holds: its entry count, or false if its size isn't a multiple of
// entry_size or its sh_entsize says another size.
static bool import_table(const Elf64_Shdr* header, uint64_t entry_size, uint64_t* count)
{
    const bool result = (header->sh_entsize == entry_size || header->sh_entsize == 0) && header->sh_size % entry_size == 0;
    *count = result ? header->sh_size / entry_size : 0;
    return result;
}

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
    IMPORT_PATTERN_COVERAGE,
    IMPORT_PATTERNS,
} ImportPattern;

static const char import_section_patterns[IMPORT_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES] = {
    [IMPORT_PATTERN_INIT] = ".init",
    [IMPORT_PATTERN_FINI] = ".fini",
    [IMPORT_PATTERN_EH_FRAME] = ".eh_frame",
    [IMPORT_PATTERN_SFRAME] = ".sframe",
    [IMPORT_PATTERN_DATA_RELRO] = ".data.rel.ro",
    [IMPORT_PATTERN_DATA_RELRO_DOT] = ".data.rel.ro.",
    [IMPORT_PATTERN_INIT_ARRAY] = ".init_array",
    [IMPORT_PATTERN_FINI_ARRAY] = ".fini_array",
    [IMPORT_PATTERN_CTORS] = ".ctors",
    [IMPORT_PATTERN_CTORS_DOT] = ".ctors.",
    [IMPORT_PATTERN_DTORS] = ".dtors",
    [IMPORT_PATTERN_DTORS_DOT] = ".dtors.",
    [IMPORT_PATTERN_GNU_STACK] = ".note.GNU-stack",
    [IMPORT_PATTERN_DOT] = ".",
    [IMPORT_PATTERN_NOTE] = ".note",
    [IMPORT_PATTERN_COVERAGE] = "__llvm_cov",
};

static const uint8_t import_section_pattern_bytes[IMPORT_PATTERNS] = {
    [IMPORT_PATTERN_INIT] = sizeof(".init"),
    [IMPORT_PATTERN_FINI] = sizeof(".fini"),
    [IMPORT_PATTERN_EH_FRAME] = sizeof(".eh_frame"),
    [IMPORT_PATTERN_SFRAME] = sizeof(".sframe"),
    [IMPORT_PATTERN_DATA_RELRO] = sizeof(".data.rel.ro"),
    [IMPORT_PATTERN_DATA_RELRO_DOT] = sizeof(".data.rel.ro.") - 1,
    [IMPORT_PATTERN_INIT_ARRAY] = sizeof(".init_array"),
    [IMPORT_PATTERN_FINI_ARRAY] = sizeof(".fini_array"),
    [IMPORT_PATTERN_CTORS] = sizeof(".ctors"),
    [IMPORT_PATTERN_CTORS_DOT] = sizeof(".ctors.") - 1,
    [IMPORT_PATTERN_DTORS] = sizeof(".dtors"),
    [IMPORT_PATTERN_DTORS_DOT] = sizeof(".dtors.") - 1,
    [IMPORT_PATTERN_GNU_STACK] = sizeof(".note.GNU-stack"),
    [IMPORT_PATTERN_DOT] = sizeof(".") - 1,
    [IMPORT_PATTERN_NOTE] = sizeof(".note") - 1,
    [IMPORT_PATTERN_COVERAGE] = sizeof("__llvm_cov") - 1,
};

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

// import_section_pattern_bytes as masks, which test-import checks. The vector passes read these and the patterns where
// they compare, and build no copy of them for each object (docs/object-writer-and-linker.md).
static const uint8_t import_section_pattern_masks[IMPORT_PATTERNS][BUSTER_IMPORT_PATTERN_BYTES] __attribute__((aligned(64))) = {
    [IMPORT_PATTERN_INIT] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".init")),
    [IMPORT_PATTERN_FINI] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".fini")),
    [IMPORT_PATTERN_EH_FRAME] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".eh_frame")),
    [IMPORT_PATTERN_SFRAME] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".sframe")),
    [IMPORT_PATTERN_DATA_RELRO] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".data.rel.ro")),
    [IMPORT_PATTERN_DATA_RELRO_DOT] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".data.rel.ro.") - 1),
    [IMPORT_PATTERN_INIT_ARRAY] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".init_array")),
    [IMPORT_PATTERN_FINI_ARRAY] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".fini_array")),
    [IMPORT_PATTERN_CTORS] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".ctors")),
    [IMPORT_PATTERN_CTORS_DOT] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".ctors.") - 1),
    [IMPORT_PATTERN_DTORS] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".dtors")),
    [IMPORT_PATTERN_DTORS_DOT] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".dtors.") - 1),
    [IMPORT_PATTERN_GNU_STACK] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".note.GNU-stack")),
    [IMPORT_PATTERN_DOT] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".") - 1),
    [IMPORT_PATTERN_NOTE] = BUSTER_IMPORT_PATTERN_MASK(sizeof(".note") - 1),
    [IMPORT_PATTERN_COVERAGE] = BUSTER_IMPORT_PATTERN_MASK(sizeof("__llvm_cov") - 1),
};

// A section without an init or fini array's priority.
#define BUSTER_IMPORT_NO_PRIORITY UINT32_MAX

// An init or fini array's priority from its section's name: none for `base` itself (.init_array), N for base.N with N
// of 1 to 5 decimal digits up to 65535 (GCC's .init_array.00101, clang's .init_array.101), and false for any other name.
static bool import_array_priority(String8 name, const char* base, uint32_t* priority)
{
    const uint64_t length = strlen(base);
    bool result = import_starts_with(name, base);
    uint32_t value = 0;
    *priority = BUSTER_IMPORT_NO_PRIORITY;
    if (result && name.length > length)
    {
        const uint64_t digits = name.length - length - 1;
        result = name.pointer[length] == '.' && digits >= 1 && digits <= 5;
        for (uint64_t i = 0; result && i < digits; i += 1)
        {
            const char digit = name.pointer[length + 1 + i];
            result = digit >= '0' && digit <= '9';
            value = value * 10 + (uint32_t)(digit - '0');
        }
        result = result && value <= UINT16_MAX;
        *priority = result ? value : BUSTER_IMPORT_NO_PRIORITY;
    }
    return result;
}

// The class lld would give an input section's output section, from its type, flags and name, or
// BUSTER_LINK_CLASS_NONE for one that is dropped (a group's own SHT_GROUP section among them); *supported is false for
// one that can't be imported, and *priority is an init or fini array's priority, or BUSTER_IMPORT_NO_PRIORITY.
static uint8_t import_section_class(const Elf64_Shdr* header, String8 name, bool* supported, uint32_t* priority)
{
    const uint64_t flags = header->sh_flags;
    const uint32_t type = header->sh_type;
    const bool allocated = (flags & SHF_ALLOC) != 0;
    const bool contents = type == SHT_PROGBITS || type == SHT_NOBITS || type == SHT_INIT_ARRAY || type == SHT_FINI_ARRAY || type == SHT_PREINIT_ARRAY || type == SHT_X86_64_UNWIND;
    uint8_t result = BUSTER_LINK_CLASS_NONE;
    *supported = true;
    *priority = BUSTER_IMPORT_NO_PRIORITY;
    if ((flags & SHF_EXCLUDE) != 0)
    {
        result = BUSTER_LINK_CLASS_NONE;
    }
    else if (type == SHT_REL)
    {
        *supported = false;
    }
    else if (type == SHT_NOTE && allocated)
    {
        // An allocated note (#4993): rodata bytes (its atom keeps SHT_NOTE type, as the scripted path's do),
        // so symbols defined in it resolve; a non-allocated note falls to the dropped branch below.
        result = BUSTER_LINK_CLASS_RODATA;
    }
    else if (type == SHT_PROGBITS && name.length >= 10 && memcmp(name.pointer, "__llvm_cov", 10) == 0)
    {
        // Coverage mapping sections (#5069): non-alloc, but they carry defined symbols (__covrec) and
        // relocations the link resolves; as rodata atoms they keep their name for the scripted layout
        // (the fixed layout folds them into .rodata, where llvm-cov cannot find them by name).
        result = BUSTER_LINK_CLASS_RODATA;
    }
    else if (type == SHT_GROUP || !allocated || type == SHT_NOTE || type == BUSTER_IMPORT_SHT_GNU_SFRAME || import_equal(name, import_section_patterns[IMPORT_PATTERN_SFRAME]))
    {
        result = BUSTER_LINK_CLASS_NONE;
    }
    else if (!contents)
    {
        *supported = false;
    }
    else if (type == SHT_X86_64_UNWIND || import_equal(name, import_section_patterns[IMPORT_PATTERN_EH_FRAME]))
    {
        result = BUSTER_LINK_CLASS_EH_FRAME;
    }
    // Legacy .ctors/.dtors (#5028): GNU ld's default script puts them in .init_array/.fini_array, .ctors.N sorting
    // as priority 65535-N by SORT_BY_INIT_PRIORITY. The conversion reverses their entries (foreign_link.c).
    else if ((type == SHT_PROGBITS || type == SHT_INIT_ARRAY) && import_section_family(name, import_section_patterns[IMPORT_PATTERN_CTORS]))
    {
        *supported = import_array_priority(name, import_section_patterns[IMPORT_PATTERN_CTORS], priority);
        *priority = *priority == BUSTER_IMPORT_NO_PRIORITY ? *priority : UINT16_MAX - *priority;
        result = BUSTER_LINK_CLASS_INIT_ARRAY;
    }
    else if ((type == SHT_PROGBITS || type == SHT_FINI_ARRAY) && import_section_family(name, import_section_patterns[IMPORT_PATTERN_DTORS]))
    {
        *supported = import_array_priority(name, import_section_patterns[IMPORT_PATTERN_DTORS], priority);
        *priority = *priority == BUSTER_IMPORT_NO_PRIORITY ? *priority : UINT16_MAX - *priority;
        result = BUSTER_LINK_CLASS_FINI_ARRAY;
    }
    else if (type == SHT_INIT_ARRAY)
    {
        *supported = import_array_priority(name, import_section_patterns[IMPORT_PATTERN_INIT_ARRAY], priority);
        result = BUSTER_LINK_CLASS_INIT_ARRAY;
    }
    else if (type == SHT_FINI_ARRAY)
    {
        *supported = import_array_priority(name, import_section_patterns[IMPORT_PATTERN_FINI_ARRAY], priority);
        result = BUSTER_LINK_CLASS_FINI_ARRAY;
    }
    else if (type == SHT_PREINIT_ARRAY)
    {
        result = BUSTER_LINK_CLASS_PREINIT_ARRAY;
    }
    else if ((flags & SHF_TLS) != 0)
    {
        result = type == SHT_NOBITS ? BUSTER_LINK_CLASS_TBSS : BUSTER_LINK_CLASS_TDATA;
    }
    else if ((flags & SHF_EXECINSTR) != 0)
    {
        // A writable and executable section ("awx", #5022) is refused rather than placed where its write
        // flag is lost, as an executable stack is: no output section here is both.
        if ((flags & SHF_WRITE) != 0)
        {
            *supported = false;
        }
        const bool init = import_equal(name, import_section_patterns[IMPORT_PATTERN_INIT]);
        const bool fini = import_equal(name, import_section_patterns[IMPORT_PATTERN_FINI]);
        result = init ? BUSTER_LINK_CLASS_INIT : fini ? BUSTER_LINK_CLASS_FINI : BUSTER_LINK_CLASS_TEXT;
    }
    else if ((flags & SHF_WRITE) != 0)
    {
        const bool relro = import_section_family(name, import_section_patterns[IMPORT_PATTERN_DATA_RELRO]);
        result = type == SHT_NOBITS ? BUSTER_LINK_CLASS_BSS : relro ? BUSTER_LINK_CLASS_DATA_RELRO : BUSTER_LINK_CLASS_DATA;
    }
    else if (type == SHT_NOBITS)
    {
        *supported = false;
    }
    else
    {
        const bool strings = (flags & (SHF_MERGE | SHF_STRINGS)) == (SHF_MERGE | SHF_STRINGS) && header->sh_entsize == 1;
        result = strings ? BUSTER_LINK_CLASS_STRINGS : BUSTER_LINK_CLASS_RODATA;
    }
    return result;
}

// The fixup kind a relocation type names (the inverse of the object writer's object_relocation_types), or
// BUSTER_LINK_FIXUP_NONE for one the representation doesn't have.
static uint8_t import_fixup_kind(uint32_t type)
{
    uint8_t result = BUSTER_LINK_FIXUP_NONE;
    for (uint8_t kind = 1; kind < BUSTER_LINK_FIXUP_KINDS; kind += 1)
    {
        result = object_relocation_types[kind] == type ? kind : result;
    }
    return result;
}

// The kind of a fixup that R_X86_64_GOTPCRELX or R_X86_64_REX_GOTPCRELX names (CALL_GOT or LOAD_GOT), from its
// instruction, the bytes of its atom before its field at `offset`: those kinds are the instructions a linker may
// rewrite (link.c), call or jmp [rip + slot] (ff 15, ff 25) and mov r64, [rip + slot] (REX.W 8b with a RIP-relative
// ModRM), whose field ends the instruction (an addend of -4). GNU as marks test, binops (libgcc.a's decimal floating
// point adds slots so) and a mov without REX.W with them too, and those read the slot as GOTPCREL does, which no linker
// rewrites in a PIE. Every other kind is its own.
static uint8_t import_got_kind(uint8_t kind, const uint8_t* bytes, uint64_t offset, int64_t addend)
{
    const bool call = kind == BUSTER_LINK_FIXUP_CALL_GOT && bytes != 0 && offset >= 2 && bytes[offset - 2] == 0xff && (bytes[offset - 1] == 0x15 || bytes[offset - 1] == 0x25);
    const bool load = kind == BUSTER_LINK_FIXUP_LOAD_GOT && bytes != 0 && offset >= 3 && (bytes[offset - 3] & 0xf8) == 0x48 && bytes[offset - 2] == 0x8b &&
                      (bytes[offset - 1] & 0xc7) == 0x05;
    const bool got = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
    return got && !((call || load) && addend == -4) ? BUSTER_LINK_FIXUP_GOTPCREL : kind;
}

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

// Finds and checks the object's symbol table: exactly one, of Elf64_Sym entries, linked to a string table, with an
// extended index table, if there is one, of one entry per symbol.
static ImportResult import_symbols(const ImportElf* elf, ImportSymbols* symbols)
{
    ImportResult result = { 0 };
    *symbols = (ImportSymbols){ 0 };
    uint32_t found = 0;
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < elf->section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        uint64_t count = 0;
        if (header.sh_type == SHT_SYMTAB)
        {
            found += 1;
            const bool table = import_table(&header, sizeof(Elf64_Sym), &count) && count >= 1 && count <= UINT32_MAX;
            const bool linked = header.sh_link != SHN_UNDEF && header.sh_link < elf->section_count && import_section_header(elf, header.sh_link).sh_type == SHT_STRTAB;
            if (found > 1 || !table || !linked)
            {
                result = import_fail(found > 1 ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
                result.section = index;
            }
            else
            {
                const Elf64_Shdr names = import_section_header(elf, header.sh_link);
                symbols->section = index;
                symbols->entries = import_section_bytes(elf, &header);
                symbols->count = (uint32_t)count;
                symbols->names = import_section_bytes(elf, &names);
            }
        }
    }
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && found == 1 && index < elf->section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        uint64_t count = 0;
        if (header.sh_type == SHT_SYMTAB_SHNDX && header.sh_link == symbols->section)
        {
            if (!import_table(&header, sizeof(uint32_t), &count) || count != symbols->count)
            {
                result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
                result.section = index;
            }
            else
            {
                symbols->extended = import_section_bytes(elf, &header);
            }
        }
    }
    return result;
}

static Elf64_Sym import_symbol(const ImportSymbols* symbols, uint32_t index)
{
    Elf64_Sym symbol;
    memcpy(&symbol, symbols->entries.pointer + (uint64_t)index * sizeof(Elf64_Sym), sizeof(symbol));
    return symbol;
}

// A symbol's section index, through the extended table for SHN_XINDEX: false if the table is missing.
static bool import_symbol_section(const ImportSymbols* symbols, uint32_t index, const Elf64_Sym* symbol, uint32_t* section)
{
    *section = symbol->st_shndx;
    const bool extended = symbol->st_shndx == SHN_XINDEX;
    if (extended && symbols->extended.length != 0)
    {
        memcpy(section, symbols->extended.pointer + (uint64_t)index * sizeof(uint32_t), sizeof(*section));
    }
    return !extended || symbols->extended.length != 0;
}

static ImportResult import_object_capacity(String8 bytes, LinkCapacity* capacity, Arena* arena)
{
    ImportElf elf;
    ImportResult result = import_elf(&elf, bytes, ET_REL, arena);
    ImportSymbols symbols = { 0 };
    if (result.error == IMPORT_ERROR_NONE)
    {
        result = import_symbols(&elf, &symbols);
    }
    *capacity = (LinkCapacity){ 0 };
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < elf.section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, index);
        uint64_t count = 0;
        // At most an atom per section, a priority per init or fini array, and a fixup per relocation, each of which may
        // need a wide addend.
        capacity->atoms += 1;
        capacity->priorities += header.sh_type == SHT_INIT_ARRAY || header.sh_type == SHT_FINI_ARRAY ? 1 : 0;
        if (header.sh_type == SHT_RELA && import_table(&header, sizeof(Elf64_Rela), &count) && count <= UINT32_MAX - capacity->fixups)
        {
            capacity->fixups += (uint32_t)count;
            capacity->wide_addends += (uint32_t)count;
        }
    }
    // At most a symbol and a name per entry of the symbol table, section symbols among them, and an atom of each common
    // symbol's own (SHN_COMMON, #1849): a branch-free count of their section indices, 2 bytes of each 24-byte entry.
    if (result.error == IMPORT_ERROR_NONE)
    {
        capacity->names = symbols.count;
        capacity->symbols = symbols.count;
        uint32_t commons = 0;
        for (uint32_t index = 1; index < symbols.count; index += 1)
        {
            uint16_t section = 0;
            memcpy(&section, symbols.entries.pointer + (uint64_t)index * sizeof(Elf64_Sym) + offsetof(Elf64_Sym, st_shndx), sizeof(section));
            commons += section == SHN_COMMON ? 1 : 0;
        }
        capacity->atoms += commons;
    }
    return result;
}

// Whether an atom keeps its input section's name: only a name a link can observe is one. A __start_ or __stop_
// reference bounds a section whose name is an identifier (link_bound_suffix), and a read-only atom of a .note section
// is a note (executable_atom_is_note); every other name starts with a dot, and nothing looks one up. A C++ object has
// a section a function, each with its mangled name, so keeping those would read every one of them to its NUL.
static bool import_section_name_is_kept(String8 name)
{
    const uint64_t note = import_section_pattern_bytes[IMPORT_PATTERN_NOTE];
    return name.length != 0 && (name.pointer[0] != '.' || (name.length >= note && memcmp(name.pointer, import_section_patterns[IMPORT_PATTERN_NOTE], note) == 0));
}

// Imports the sections, one at a time, for link-foreign's exact path (#4359): an atom for each one with a class, but
// those `discarded` marks (a byte a section, or none): a COMDAT group's copy that lost is checked as the others are and
// makes no atom.
static __attribute__((unused)) ImportResult import_sections(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, ImportObject* object)
{
    ImportResult result = { 0 };
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < elf->section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        const uint64_t header_offset = elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
        String8 name = { 0 };
        bool supported = true;
        uint32_t priority = BUSTER_IMPORT_NO_PRIORITY;
        const bool named = import_section_name(elf, &header, &name);
        const uint8_t class = named ? import_section_class(&header, name, &supported, &priority) : BUSTER_LINK_CLASS_NONE;
        const uint64_t alignment = header.sh_addralign == 0 ? 1 : header.sh_addralign;
        const uint32_t alignment_log2 = (uint32_t)__builtin_ctzll(alignment);
        if (!named || (alignment & (alignment - 1)) != 0 || alignment_log2 > BUSTER_LINK_MAX_ALIGNMENT_LOG2)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
            result.section = index;
        }
        else if (!supported)
        {
            result = import_fail(IMPORT_ERROR_UNSUPPORTED, header_offset);
            result.section = index;
            result.type = header.sh_type;
        }
        else if (class != BUSTER_LINK_CLASS_NONE)
        {
            const String8 contents = import_section_bytes(elf, &header);
            uint8_t* section_bytes = link_class_is_zero_fill(class) || header.sh_size == 0 ? 0 : (uint8_t*)contents.pointer;
            const bool zero_fill_matches = link_class_is_zero_fill(class) == (header.sh_type == SHT_NOBITS);
            const bool kept = discarded == 0 || discarded[index] == 0;
            const AtomId atom = zero_fill_matches && kept ? link_add_atom(link, class, (uint8_t)alignment_log2, header.sh_size, section_bytes, unit) : 0;
            const bool sectioned = atom != 0 && (!import_section_name_is_kept(name) || link_set_atom_section(link, atom, name));
            const bool prioritized = sectioned && (priority == BUSTER_IMPORT_NO_PRIORITY || link_add_priority(link, atom, priority));
            if (kept ? atom == 0 || !prioritized : !zero_fill_matches)
            {
                result = import_fail(zero_fill_matches ? IMPORT_ERROR_LINK : IMPORT_ERROR_UNSUPPORTED, header_offset);
                result.section = index;
                result.type = header.sh_type;
            }
            object->section_atoms[index] = atom;
            if (atom != 0)
            {
                link->atoms.type[atom] = header.sh_type;
                link->atoms.entsize[atom] = header.sh_entsize;
                link->atoms.flags[atom] = header.sh_flags;
            }
        }
        if (result.error == IMPORT_ERROR_NONE && object->executable_stack_section == 0 && (header.sh_flags & SHF_EXECINSTR) != 0 &&
            import_equal(name, import_section_patterns[IMPORT_PATTERN_GNU_STACK]))
        {
            object->executable_stack_section = index;
        }
    }
    return result;
}

// The symbol flags of an ELF symbol's type, binding and visibility, or false for a type or binding the representation
// doesn't have (COMMON, which import_object_symbols takes at SHN_COMMON alone, and GNU_UNIQUE).
static bool import_symbol_flags(const Elf64_Sym* symbol, uint8_t* flags)
{
    const uint32_t type = ELF64_ST_TYPE(symbol->st_info);
    const uint32_t binding = ELF64_ST_BIND(symbol->st_info);
    const uint32_t visibility = ELF64_ST_VISIBILITY(symbol->st_other);
    const bool type_known = type == STT_NOTYPE || type == STT_OBJECT || type == STT_FUNC || type == STT_TLS || type == STT_GNU_IFUNC;
    const bool binding_known = binding == STB_LOCAL || binding == STB_GLOBAL || binding == STB_WEAK;
    *flags = (uint8_t)((type & BUSTER_LINK_SYMBOL_TYPE) | (binding << 4) | (visibility << BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT));
    return type_known && binding_known;
}

// Imports the symbols, one at a time, for link-foreign's exact path (#4359): one for each that names a place in an
// atom, a value (SHN_ABS) or a reference, none for FILE symbols and locals of dropped sections.
static __attribute__((unused)) ImportResult import_object_symbols(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t unit, uint8_t source, ImportObject* object)
{
    ImportResult result = { 0 };
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < symbols->count; index += 1)
    {
        const Elf64_Sym symbol = import_symbol(symbols, index);
        const uint64_t offset = (uint64_t)((const uint8_t*)symbols->entries.pointer - (const uint8_t*)elf->bytes.pointer) + (uint64_t)index * sizeof(Elf64_Sym);
        const uint32_t type = ELF64_ST_TYPE(symbol.st_info);
        const uint32_t binding = ELF64_ST_BIND(symbol.st_info);
        uint32_t section = SHN_UNDEF;
        const bool indexed = import_symbol_section(symbols, index, &symbol, &section);
        const bool reserved = section >= SHN_LORESERVE && symbol.st_shndx != SHN_XINDEX;
        const bool absolute = reserved && section == SHN_ABS;
        // A common symbol (SHN_COMMON, #1849): a global object's, its value its alignment, a power of two, as GNU as and
        // LLVM write .comm's (an STT_COMMON one too, as ELF allows).
        const bool common = reserved && section == SHN_COMMON;
        const bool common_valid = common && binding == STB_GLOBAL && (type == STT_OBJECT || type == STT_NOTYPE || type == STT_COMMON) &&
                                  symbol.st_value != 0 && (symbol.st_value & (symbol.st_value - 1)) == 0 &&
                                  (uint32_t)__builtin_ctzll(symbol.st_value) <= BUSTER_LINK_MAX_ALIGNMENT_LOG2;
        const AtomId atom = section != SHN_UNDEF && !reserved && section < elf->section_count ? object->section_atoms[section] : 0;
        const bool excluded = section != SHN_UNDEF && !reserved && section < elf->section_count &&
                              (import_section_header(elf, section).sh_flags & SHF_EXCLUDE) != 0;
        String8 name = { 0 };
        uint8_t flags = 0;
        const bool named = symbol.st_name == 0 || import_string(symbols->names, symbol.st_name, &name);
        const bool known = import_symbol_flags(&symbol, &flags) || common_valid;
        SymbolId added = 0;
        bool failed = false;
        if (!named || !indexed || (section != SHN_UNDEF && !reserved && section >= elf->section_count))
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, offset);
        }
        else if (excluded || type == STT_FILE || (type == STT_SECTION && atom == 0) || (binding == STB_LOCAL && section != SHN_UNDEF && !reserved && atom == 0))
        {
            added = 0;
        }
        else if (type == STT_SECTION)
        {
            // The section's own symbol: an unnamed local at the atom's start, a TLS symbol for a TLS section.
            const uint8_t tls = link_class_is_tls(link->atoms.class[atom]) ? BUSTER_LINK_SYMBOL_TLS : BUSTER_LINK_SYMBOL_NOTYPE;
            added = link_add_symbol(link, 0, atom, 0, 0, (uint8_t)(BUSTER_LINK_SYMBOL_LOCAL | tls), source);
            failed = added == 0;
        }
        else if (!known || (reserved && !absolute && !common_valid) || (absolute && !link_absolute_fits(0, flags)) || (section != SHN_UNDEF && !reserved && atom == 0) ||
                 (section == SHN_UNDEF && binding == STB_LOCAL) || (common_valid && name.length == 0))
        {
            result = import_fail(IMPORT_ERROR_UNSUPPORTED, offset);
            result.type = type;
        }
        else
        {
            const NameId name_id = name.length != 0 ? link_add_name(link, (const uint8_t*)name.pointer, (uint32_t)(name.length <= UINT32_MAX ? name.length : 0)) : 0;
            failed = name.length != 0 && name_id == 0;
            if (!failed && atom != 0)
            {
                added = link_add_symbol(link, name_id, atom, symbol.st_value, symbol.st_size, flags, source);
            }
            else if (!failed && common_valid)
            {
                // The common's own zero-filled atom, BUSTER_LINK_SYMBOL_COMMON's, as the emission and the assembler make
                // one: the object writer gives it back SHN_COMMON, and a link allocates it in .bss.
                const AtomId own = link_add_atom(link, BUSTER_LINK_CLASS_BSS, (uint8_t)__builtin_ctzll(symbol.st_value), symbol.st_size, 0, unit);
                const uint8_t common_flags = (uint8_t)((flags & ~BUSTER_LINK_SYMBOL_TYPE) | BUSTER_LINK_SYMBOL_COMMON);
                added = own != 0 ? link_add_symbol(link, name_id, own, 0, symbol.st_size, common_flags, source) : 0;
            }
            else if (!failed && absolute)
            {
                added = link_add_symbol(link, name_id, 0, symbol.st_value, symbol.st_size, flags, BUSTER_LINK_SOURCE_ABSOLUTE);
            }
            else if (!failed)
            {
                added = link_add_symbol(link, name_id, 0, 0, 0, flags, BUSTER_LINK_SOURCE_NONE);
            }
            failed = failed || added == 0;
        }
        if (failed)
        {
            result = import_fail(IMPORT_ERROR_LINK, offset);
        }
        result.symbol = result.error != IMPORT_ERROR_NONE ? index : 0;
        object->symbols[index] = added;
    }
    return result;
}

// Sorts n relocation indices by their entries' offsets, stably, bottom-up (no recursion), between `order` and
// `spare`; returns which of the two holds the result.
static uint32_t* import_sort_relocations(const String8 entries, uint32_t* order, uint32_t* spare, uint64_t n)
{
    uint32_t* from = order;
    uint32_t* to = spare;
    for (uint64_t width = 1; width < n; width *= 2)
    {
        for (uint64_t start = 0; start < n; start += 2 * width)
        {
            const uint64_t middle = start + width < n ? start + width : n;
            const uint64_t end = start + 2 * width < n ? start + 2 * width : n;
            uint64_t left = start;
            uint64_t right = middle;
            for (uint64_t out = start; out < end; out += 1)
            {
                bool take_left = left < middle;
                if (take_left && right < end)
                {
                    Elf64_Rela a;
                    Elf64_Rela b;
                    memcpy(&a, entries.pointer + (uint64_t)from[left] * sizeof(Elf64_Rela), sizeof(a));
                    memcpy(&b, entries.pointer + (uint64_t)from[right] * sizeof(Elf64_Rela), sizeof(b));
                    take_left = a.r_offset <= b.r_offset;
                }
                to[out] = take_left ? from[left] : from[right];
                left += take_left ? 1 : 0;
                right += take_left ? 0 : 1;
            }
        }
        uint32_t* swap = from;
        from = to;
        to = swap;
    }
    return from;
}

// Imports a bounded sequence of Elf64_Rela records as one atom's fixups, in offset order. The symbol map has
// symbols->count entries, atom is zero or a valid id, and entries has no readable padding requirement. file_offset
// locates a failing original record for callers importing an ELF section; transformed records can supply zero.
// The separate entry point lets unwind filtering hand off its packed records without constructing another ELF.
static ImportResult import_relocation_entries(Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom, String8 entries, uint64_t file_offset, Arena* arena)
{
    ImportResult result = { 0 };
    const uint64_t count = entries.length / sizeof(Elf64_Rela);
    if (entries.length % sizeof(Elf64_Rela) != 0 || count > UINT32_MAX || (count != 0 && entries.pointer == 0))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, file_offset);
    }
    else if (atom != 0 && count != 0)
    {
        uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
        uint32_t* spare = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
        if (order == 0 || spare == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, file_offset);
        }
        else
        {
            for (uint64_t i = 0; i < count; i += 1)
            {
                order[i] = (uint32_t)i;
            }
            const uint32_t* sorted = import_sort_relocations(entries, order, spare, count);
            for (uint64_t i = 0; result.error == IMPORT_ERROR_NONE && i < count; i += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, entries.pointer + (uint64_t)sorted[i] * sizeof(Elf64_Rela), sizeof(relocation));
                const uint64_t symbol = ELF64_R_SYM(relocation.r_info);
                const uint32_t type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
                // The field's bytes are the atom's when link_add_fixup takes it: within its size, at most 2^32.
                const bool within = relocation.r_offset <= link->atoms.size[atom];
                const uint8_t kind = import_got_kind(import_fixup_kind(type), within ? link->atoms.bytes[atom] : 0, relocation.r_offset, relocation.r_addend);
                const SymbolId target = symbol < symbols->count ? object->symbols[symbol] : 0;
                const uint64_t entry_offset = file_offset + (uint64_t)sorted[i] * sizeof(Elf64_Rela);
                if (type == R_X86_64_NONE)
                {
                    // Nothing to patch.
                }
                else if (kind == BUSTER_LINK_FIXUP_NONE)
                {
                    result = import_fail(IMPORT_ERROR_UNSUPPORTED, entry_offset);
                    result.type = type;
                }
                else if (symbol == 0 || symbol >= symbols->count || target == 0 || relocation.r_offset > UINT32_MAX)
                {
                    result = import_fail(IMPORT_ERROR_BOUNDS, entry_offset);
                    result.symbol = (uint32_t)(symbol <= UINT32_MAX ? symbol : 0);
                }
                else if (link_add_fixup(link, atom, (uint32_t)relocation.r_offset, kind, target, relocation.r_addend) == 0)
                {
                    result = import_fail(IMPORT_ERROR_LINK, entry_offset);
                    result.type = type;
                }
                else
                {
                    // The input's own type, for --emit-relocs to write back (link.c's elf_type column).
                    if (link->fixups.elf_type != 0)
                    {
                        link->fixups.elf_type[link->fixups.count - 1] = type;
                    }
                }
                result.relocation = result.error != IMPORT_ERROR_NONE ? sorted[i] : 0;
            }
        }
    }
    return result;
}

// Imports one .rela section's entries as its atom's fixups, in offset order, one at a time, for link-foreign's exact
// path (#4359).
static __attribute__((unused)) ImportResult import_relocations(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t index, const ImportObject* object, Arena* arena)
{
    const Elf64_Shdr header = import_section_header(elf, index);
    const uint64_t header_offset = elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
    uint64_t count = 0;
    const bool table = import_table(&header, sizeof(Elf64_Rela), &count) && count <= UINT32_MAX;
    const AtomId atom = header.sh_info != SHN_UNDEF && header.sh_info < elf->section_count ? object->section_atoms[header.sh_info] : 0;
    ImportResult result = { 0 };
    if (!table || symbols->section == 0 || header.sh_link != symbols->section || header.sh_info == SHN_UNDEF || header.sh_info >= elf->section_count)
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
    }
    else
    {
        result = import_relocation_entries(link, symbols, object, atom, import_section_bytes(elf, &header), header.sh_offset, arena);
        // The legacy section wrapper reports an allocation failure at the section header.
        result.offset = result.error == IMPORT_ERROR_MEMORY ? header_offset : result.offset;
    }
    result.section = result.error != IMPORT_ERROR_NONE && result.error != IMPORT_ERROR_MEMORY ? index : 0;
    return result;
}

// Reads the object's groups into object->groups and group_sections, in section order (see the orientation
// comment): each SHT_GROUP section's flag word, which must be GRP_COMDAT or none; its sections, each within the table,
// with SHF_GROUP and in no other group; and its signature, the name of its symbol (sh_info, in the symbol table sh_link
// names), or for a section symbol, the section's. Every section with SHF_GROUP must be in a group. Both paths read the
// groups this way: an object has a few.
static ImportResult import_object_groups(const ImportElf* elf, const ImportSymbols* symbols, ImportObject* object, Arena* arena)
{
    ImportResult result = { 0 };
    const uint32_t count = elf->section_count;
    uint32_t group_count = 0;
    uint64_t member_total = 0;
    for (uint32_t index = 1; index < count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        group_count += header.sh_type == SHT_GROUP ? 1 : 0;
        member_total += header.sh_type == SHT_GROUP ? header.sh_size / sizeof(uint32_t) : 0;
    }
    object->groups = BUSTER_ARENA_PUSH_ARRAY(arena, ImportGroup, group_count);
    object->group_sections = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, member_total);
    object->group_count = 0;
    Scratch scratch = scratch_begin(arena);
    uint8_t* grouped = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, count);
    if ((group_count != 0 && object->groups == 0) || (member_total != 0 && object->group_sections == 0) || grouped == 0)
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    else
    {
        memset(grouped, 0, count);
    }
    uint32_t placed = 0;
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(elf, index);
        const uint64_t header_offset = elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
        if (header.sh_type == SHT_GROUP)
        {
            const String8 contents = import_section_bytes(elf, &header);
            const uint64_t words = contents.length / sizeof(uint32_t);
            const bool linked = symbols->section != 0 && header.sh_link == symbols->section && header.sh_info != 0 && header.sh_info < symbols->count;
            uint32_t flags = 0;
            if (contents.length >= sizeof(uint32_t))
            {
                memcpy(&flags, contents.pointer, sizeof(flags));
            }
            String8 signature = { 0 };
            if (linked)
            {
                const Elf64_Sym symbol = import_symbol(symbols, header.sh_info);
                uint32_t section = 0;
                const bool section_symbol = ELF64_ST_TYPE(symbol.st_info) == STT_SECTION;
                const bool indexed = import_symbol_section(symbols, header.sh_info, &symbol, &section);
                if (section_symbol && indexed && section != 0 && section < count)
                {
                    const Elf64_Shdr named = import_section_header(elf, section);
                    import_section_name(elf, &named, &signature);
                }
                else if (!section_symbol)
                {
                    import_string(symbols->names, symbol.st_name, &signature);
                }
            }
            if (!linked || contents.length % sizeof(uint32_t) != 0 || words == 0 || signature.length == 0)
            {
                result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
            }
            else if (flags != GRP_COMDAT && flags != 0)
            {
                result = import_fail(IMPORT_ERROR_UNSUPPORTED, header_offset);
                result.type = header.sh_type;
            }
            ImportGroup* group = &object->groups[object->group_count];
            if (result.error == IMPORT_ERROR_NONE)
            {
                *group = (ImportGroup){
                    .signature = signature,
                    .first = placed,
                    .count = 0,
                    .comdat = flags == GRP_COMDAT,
                };
                object->group_count += 1;
            }
            for (uint64_t w = 1; result.error == IMPORT_ERROR_NONE && w < words; w += 1)
            {
                uint32_t member = 0;
                memcpy(&member, contents.pointer + w * sizeof(uint32_t), sizeof(member));
                const bool valid = member != 0 && member < count && member != index && grouped[member] == 0 &&
                                   (import_section_header(elf, member).sh_flags & SHF_GROUP) != 0;
                if (!valid)
                {
                    result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
                }
                else
                {
                    grouped[member] = 1;
                    object->group_sections[placed] = member;
                    placed += 1;
                    group->count += 1;
                }
            }
            result.section = result.error != IMPORT_ERROR_NONE ? index : 0;
        }
    }
    for (uint32_t index = 1; result.error == IMPORT_ERROR_NONE && index < count; index += 1)
    {
        if ((import_section_header(elf, index).sh_flags & SHF_GROUP) != 0 && grouped[index] == 0)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
            result.section = index;
        }
    }
    scratch_end(scratch);
    return result;
}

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

static __attribute__((unused)) ImportResult import_vector_groups_cached(const ImportElf* elf, const ImportSymbols* symbols,
                                                                        const uint32_t* group_headers, uint32_t group_count,
                                                                        uint64_t member_words, const uint8_t* shf_group_bits,
                                                                        const ImportGroupGlobalCache* global_cache,
                                                                        ImportObject* object, uint64_t* out_hashes, uint8_t* out_hashed, Arena* arena)
{
    ImportResult result = { 0 };
    const uint32_t count = elf->section_count;
    const uint64_t shf_group_bytes = ((uint64_t)count + 7) / 8;
    object->groups = BUSTER_ARENA_PUSH_ARRAY(arena, ImportGroup, group_count);
    object->group_sections = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, member_words);
    object->group_count = 0;
    Scratch scratch = scratch_begin(arena);
    uint8_t* grouped_bits = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, shf_group_bytes);
    if ((group_count != 0 && object->groups == 0) || (member_words != 0 && object->group_sections == 0) || grouped_bits == 0)
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    else
    {
        memset(grouped_bits, 0, shf_group_bytes);
    }
    uint32_t placed = 0;
    for (uint32_t g = 0; result.error == IMPORT_ERROR_NONE && g < group_count; g += 1)
    {
        if (g + 24 < group_count)
        {
            _mm_prefetch((const char*)(elf->bytes.pointer + elf->section_offset + (uint64_t)group_headers[g + 24] * sizeof(Elf64_Shdr)), _MM_HINT_T0);
        }
        if (g + 12 < group_count)
        {
            const char* pf_hdr = elf->bytes.pointer + elf->section_offset + (uint64_t)group_headers[g + 12] * sizeof(Elf64_Shdr);
            uint32_t pf_type = 0;
            uint32_t pf_info = 0;
            uint64_t pf_offset = 0;
            uint64_t pf_size = 0;
            memcpy(&pf_type, pf_hdr + offsetof(Elf64_Shdr, sh_type), sizeof(pf_type));
            memcpy(&pf_offset, pf_hdr + offsetof(Elf64_Shdr, sh_offset), sizeof(pf_offset));
            memcpy(&pf_size, pf_hdr + offsetof(Elf64_Shdr, sh_size), sizeof(pf_size));
            memcpy(&pf_info, pf_hdr + offsetof(Elf64_Shdr, sh_info), sizeof(pf_info));
            if (pf_type != SHT_NOBITS && pf_size >= sizeof(uint32_t) && pf_offset < elf->bytes.length)
            {
                _mm_prefetch((const char*)(elf->bytes.pointer + pf_offset), _MM_HINT_T0);
            }
            const bool cached_pf = global_cache != 0 && pf_info >= global_cache->first_global &&
                                   pf_info - global_cache->first_global < global_cache->count;
            if (cached_pf)
            {
                const uint32_t pf_gi = pf_info - global_cache->first_global;
                _mm_prefetch((const char*)(global_cache->names + pf_gi), _MM_HINT_T0);
                _mm_prefetch((const char*)(global_cache->lengths + pf_gi), _MM_HINT_T0);
                _mm_prefetch((const char*)(global_cache->hashes + pf_gi), _MM_HINT_T0);
            }
            else if (pf_info != 0 && pf_info < symbols->count)
            {
                _mm_prefetch((const char*)(symbols->entries.pointer + (uint64_t)pf_info * sizeof(Elf64_Sym)), _MM_HINT_T0);
            }
        }
        const uint32_t index = group_headers[g];
        const Elf64_Shdr header = import_section_header(elf, index);
        const uint64_t header_offset = elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
        const String8 contents = import_section_bytes(elf, &header);
        const uint64_t words = contents.length / sizeof(uint32_t);
        const bool linked = symbols->section != 0 && header.sh_link == symbols->section && header.sh_info != 0 && header.sh_info < symbols->count;
        uint32_t flags = 0;
        if (contents.length >= sizeof(uint32_t))
        {
            memcpy(&flags, contents.pointer, sizeof(flags));
        }
        String8 signature = { 0 };
        bool cached_hash = false;
        uint64_t signature_hash = 0;
        if (linked)
        {
            if (global_cache != 0 && header.sh_info >= global_cache->first_global && header.sh_info - global_cache->first_global < global_cache->count)
            {
                const uint32_t gi = header.sh_info - global_cache->first_global;
                signature = (String8){
                    .pointer = (char*)(uintptr_t)global_cache->names[gi],
                    .length = global_cache->lengths[gi],
                };
                signature_hash = global_cache->hashes[gi];
                cached_hash = true;
            }
            else
            {
                const Elf64_Sym symbol = import_symbol(symbols, header.sh_info);
                uint32_t section = 0;
                const bool section_symbol = ELF64_ST_TYPE(symbol.st_info) == STT_SECTION;
                const bool indexed = section_symbol ? import_symbol_section(symbols, header.sh_info, &symbol, &section) : true;
                if (section_symbol && indexed && section != 0 && section < count)
                {
                    const Elf64_Shdr named = import_section_header(elf, section);
                    import_section_name(elf, &named, &signature);
                }
                else if (!section_symbol)
                {
                    import_string(symbols->names, symbol.st_name, &signature);
                }
            }
        }
        if (!linked || contents.length % sizeof(uint32_t) != 0 || words == 0 || signature.length == 0)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
        }
        else if (flags != GRP_COMDAT && flags != 0)
        {
            result = import_fail(IMPORT_ERROR_UNSUPPORTED, header_offset);
            result.type = header.sh_type;
        }
        ImportGroup* group = result.error == IMPORT_ERROR_NONE ? &object->groups[object->group_count] : 0;
        if (group != 0)
        {
            *group = (ImportGroup){
                .signature = signature,
                .first = placed,
                .count = 0,
                .comdat = flags == GRP_COMDAT,
            };
            if (out_hashes != 0 && cached_hash)
            {
                out_hashes[g] = signature_hash;
            }
            if (out_hashed != 0)
            {
                out_hashed[g] = cached_hash ? 1 : 0;
            }
            object->group_count += 1;
        }
        const bool has_group_bits = shf_group_bits != 0;
        for (uint64_t w = 1; result.error == IMPORT_ERROR_NONE && w < words; w += 1)
        {
            uint32_t member = 0;
            memcpy(&member, contents.pointer + w * sizeof(uint32_t), sizeof(member));
            const uint32_t byte_index = member >> 3;
            const uint8_t bit = (uint8_t)(1u << (member & 7));
            const bool valid = member != 0 && member < count && member != index && (grouped_bits[byte_index] & bit) == 0 &&
                               has_group_bits && (shf_group_bits[byte_index] & bit) != 0;
            if (!valid)
            {
                result = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
            }
            else
            {
                grouped_bits[byte_index] |= bit;
                object->group_sections[placed] = member;
                placed += 1;
                group->count += 1;
            }
        }
        result.section = result.error != IMPORT_ERROR_NONE ? index : 0;
    }
    for (uint64_t base = 0; result.error == IMPORT_ERROR_NONE && shf_group_bits != 0 && base < shf_group_bytes; base += 64)
    {
        const uint64_t remaining = shf_group_bytes - base;
        const uint32_t take = remaining < 64 ? (uint32_t)remaining : 64;
        const __mmask64 mask = _bzhi_u64(~0ull, take);
        const __m512i flagged = _mm512_maskz_loadu_epi8(mask, shf_group_bits + base);
        const __m512i grouped = _mm512_maskz_loadu_epi8(mask, grouped_bits + base);
        const __m512i orphans = _mm512_andnot_si512(grouped, flagged);
        const uint64_t bad = _mm512_mask_test_epi8_mask(mask, orphans, orphans);
        if (bad != 0)
        {
            const uint64_t byte_index = base + _tzcnt_u64(bad);
            const uint32_t bit = (uint32_t)__builtin_ctz((uint32_t)(shf_group_bits[byte_index] & ~grouped_bits[byte_index]));
            const uint32_t orphan = (uint32_t)(byte_index * 8 + bit);
            result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)orphan * sizeof(Elf64_Shdr));
            result.section = orphan;
        }
    }
    scratch_end(scratch);
    return result;
}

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
// A batch's lanes, when every one has a record.
#define BUSTER_IMPORT_FULL ((1u << BUSTER_IMPORT_BATCH) - 1)
// The relocation types import_kind_table covers: every type a kind names is below it.
#define BUSTER_IMPORT_KIND_TYPES 64
// import_kind_table's entries: the kind in the low bits, whether it is a GOT kind (import_got_kind), and in the top
// bit whether its field is 8 bytes rather than 4.
#define BUSTER_IMPORT_KIND_BITS 0x1f
#define BUSTER_IMPORT_KIND_GOT 0x40
#define BUSTER_IMPORT_KIND_WIDE_SHIFT 7
#define BUSTER_IMPORT_KIND_WIDE_FIELD (1u << BUSTER_IMPORT_KIND_WIDE_SHIFT)
_Static_assert(BUSTER_LINK_FIXUP_KINDS <= BUSTER_IMPORT_KIND_BITS + 1, "a kind fits in import_kind_table's low bits");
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

// What the section pass found besides the atoms: the symbol tables, the extended index tables and the relocation
// sections, each a list of section indices in section order, and whether a section is a group's or has SHF_GROUP. A
// list has room for a batch past the object's sections (BUSTER_IMPORT_SECTION_LIST), as the pass stores a whole batch
// of indices at a time (import_store32_batch).
#define BUSTER_IMPORT_SECTION_LIST(section_count) ((uint64_t)(section_count) + BUSTER_IMPORT_BATCH)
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

static ImportMark import_mark(const Link* link, const Arena* arena)
{
    ImportMark result = {
        .names = link->names.count,
        .atoms = link->atoms.count,
        .symbols = link->symbols.count,
        .fixups = link->fixups.count,
        .wide_addends = link->fixups.wide_count,
        .priorities = link->priorities.count,
        .name_bytes = link->name_arena != 0 ? link->name_arena->length : 0,
        .arena = arena->length,
    };
    return result;
}

static uint32_t import_lane_mask(uint32_t count)
{
    return _bzhi_u32(0xff, count);
}

static uint32_t import_lanes_equal(__m512i lanes, uint64_t value)
{
    return _mm512_cmpeq_epi64_mask(lanes, _mm512_set1_epi64((long long)value));
}

// The lanes with any of `bits` set.
static uint32_t import_lanes_have(__m512i lanes, uint64_t bits)
{
    return _mm512_test_epi64_mask(lanes, _mm512_set1_epi64((long long)bits));
}

// Stores the first `count` lanes, or their low 32, 16 or 8 bits.
static void import_store64(void* destination, __m512i lanes, uint32_t count)
{
    _mm512_mask_storeu_epi64(destination, (__mmask8)import_lane_mask(count), lanes);
}

// The narrower stores are vpmovqd, vpmovqw and vpmovqb to memory with a mask: 2 µops each on Zen 5 (uops.info), as
// many as a permute and a masked store.
static void import_store32(void* destination, __m512i lanes, uint32_t count)
{
    _mm256_mask_storeu_epi32(destination, (__mmask8)import_lane_mask(count), _mm512_cvtepi64_epi32(lanes));
}

// The low 32 bits of all eight lanes, where there is room for them past the ones that count: a load of one of them
// that follows is forwarded a whole store's, as it isn't a store's with part of a mask, for which it waits until the
// store has retired (some hundred cycles behind a cache miss, on the 9700X: "The object reader" in
// docs/commands/import.md). The lanes past the ones that count are zeros or are written again.
static void import_store32_batch(void* destination, __m512i lanes)
{
    _mm256_storeu_si256((__m256i*)destination, _mm512_cvtepi64_epi32(lanes));
}

static void import_store16(void* destination, __m512i lanes, uint32_t count)
{
    _mm_mask_storeu_epi16(destination, (__mmask8)import_lane_mask(count), _mm512_cvtepi64_epi16(lanes));
}

static void import_store8(void* destination, __m512i lanes, uint32_t count)
{
    _mm_mask_storeu_epi8(destination, (__mmask16)import_lane_mask(count), _mm512_cvtepi64_epi8(lanes));
}

// Empties `count` strings, up to 8: two words each, and no byte past them.
static void import_clear_strings(String8* destination, uint32_t count)
{
    _Static_assert(sizeof(String8) == 2 * sizeof(uint64_t), "a String8 is a pointer and a length");
    const uint32_t words = _bzhi_u32(0xffff, 2 * count);
    _mm512_mask_storeu_epi64(destination, (__mmask8)words, _mm512_setzero_si512());
    _mm512_mask_storeu_epi64(destination + 4, (__mmask8)(words >> 8), _mm512_setzero_si512());
}

// Loads `count` records of three 64-bit words (Elf64_Rela, Elf64_Sym), up to 8, and transposes them: words[j] lane i is
// word j of record i, and 0 past `count`. The masked loads read nothing past the count'th record.
static void import_load_records3(const char* records, uint32_t count, __m512i* words)
{
    __m512i r0;
    __m512i r1;
    __m512i r2;
    // Every batch but a table's last is whole.
    if (count == BUSTER_IMPORT_BATCH)
    {
        r0 = _mm512_loadu_si512(records);
        r1 = _mm512_loadu_si512(records + 64);
        r2 = _mm512_loadu_si512(records + 128);
    }
    else
    {
        // The words that count of the 24, a bit each: the low eight are the first load's, and so on.
        const uint32_t loaded = _bzhi_u32(0xffffff, 3 * count);
        r0 = _mm512_maskz_loadu_epi64((__mmask8)loaded, records);
        // A load that keeps no word reads the first one's place again: past the records it would still read the lines
        // there, which nothing else wants (docs/coding-style.md). The second load keeps a word from three records, the
        // third from six.
        r1 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 8), records + ((uint64_t)(count > 2) << 6));
        r2 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 16), records + ((uint64_t)(count > 5) << 7));
    }
    // Word j of record i is word 3i + j of the 24: words 0 to 7 are r0's, 8 to 15 r1's and 16 to 23 r2's. A permute takes
    // each field's words from r0 and r1, and another adds r2's (_mm512_set_epi64 lists the last lane first).
    const __m512i t0 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 15, 12, 9, 6, 3, 0), r1);
    const __m512i t1 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1), r1);
    const __m512i t2 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2), r1);
    words[0] = _mm512_permutex2var_epi64(t0, _mm512_set_epi64(13, 10, 5, 4, 3, 2, 1, 0), r2);
    words[1] = _mm512_permutex2var_epi64(t1, _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0), r2);
    words[2] = _mm512_permutex2var_epi64(t2, _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0), r2);
}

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

static __attribute__((unused)) __m512i import_load_records3_word1(const char* records, uint32_t count)
{
    __m512i r0;
    __m512i r1;
    __m512i r2;
    if (count == BUSTER_IMPORT_BATCH)
    {
        r0 = _mm512_loadu_si512(records);
        r1 = _mm512_loadu_si512(records + 64);
        r2 = _mm512_loadu_si512(records + 128);
    }
    else
    {
        const uint32_t loaded = _bzhi_u32(0xffffff, 3 * count);
        r0 = _mm512_maskz_loadu_epi64((__mmask8)loaded, records);
        r1 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 8), records + ((uint64_t)(count > 2) << 6));
        r2 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 16), records + ((uint64_t)(count > 5) << 7));
    }
    const __m512i t1 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1), r1);
    return _mm512_permutex2var_epi64(t1, _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0), r2);
}

static __attribute__((unused)) void import_load_records3_words12(const char* records, uint32_t count, __m512i* word1, __m512i* word2)
{
    __m512i r0;
    __m512i r1;
    __m512i r2;
    if (count == BUSTER_IMPORT_BATCH)
    {
        r0 = _mm512_loadu_si512(records);
        r1 = _mm512_loadu_si512(records + 64);
        r2 = _mm512_loadu_si512(records + 128);
    }
    else
    {
        const uint32_t loaded = _bzhi_u32(0xffffff, 3 * count);
        r0 = _mm512_maskz_loadu_epi64((__mmask8)loaded, records);
        r1 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 8), records + ((uint64_t)(count > 2) << 6));
        r2 = _mm512_maskz_loadu_epi64((__mmask8)(loaded >> 16), records + ((uint64_t)(count > 5) << 7));
    }
    const __m512i t1 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 13, 10, 7, 4, 1), r1);
    const __m512i t2 = _mm512_permutex2var_epi64(r0, _mm512_set_epi64(0, 0, 0, 14, 11, 8, 5, 2), r1);
    *word1 = _mm512_permutex2var_epi64(t1, _mm512_set_epi64(14, 11, 8, 4, 3, 2, 1, 0), r2);
    *word2 = _mm512_permutex2var_epi64(t2, _mm512_set_epi64(15, 12, 9, 4, 3, 2, 1, 0), r2);
}

// The length of the name at `offset` in a string table that ends with a NUL, the offset within it: the first NUL of a
// masked 64-byte load, none past the table, or memchr's past them for a longer name.
static uint64_t import_name_length(String8 table, uint64_t offset)
{
    const uint64_t remaining = table.length - offset;
    const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(remaining < 64 ? remaining : 64));
    const __m512i row = _mm512_maskz_loadu_epi8(loaded, table.pointer + offset);
    const uint64_t nuls = _mm512_mask_testn_epi8_mask(loaded, row, row);
    uint64_t result = _tzcnt_u64(nuls);
    if (nuls == 0 && remaining > 64)
    {
        const uint64_t more = remaining - 64;
        const __mmask64 second_loaded = _bzhi_u64(~0ull, (uint32_t)(more < 64 ? more : 64));
        const __m512i second = _mm512_maskz_loadu_epi8(second_loaded, table.pointer + offset + 64);
        const uint64_t second_nuls = _mm512_mask_testn_epi8_mask(second_loaded, second, second);
        result = 64 + _tzcnt_u64(second_nuls);
        if (second_nuls == 0 && remaining > 128)
        {
            const char* end = memchr(table.pointer + offset + 128, 0, remaining - 128);
            result = end != 0 ? (uint64_t)(end - (table.pointer + offset)) : remaining;
        }
        else if (second_nuls == 0)
        {
            result = remaining;
        }
    }
    else if (nuls == 0)
    {
        result = remaining;
    }
    return result;
}

// Loads eight names for link_hash_rows: rows[lane] the first 64 bytes of the name at names[lane] of lengths[lane]
// bytes, zero past its length, for the first `count` lanes, and empty rows after them. Returns the lanes whose names are
// longer than 63 bytes.
static uint32_t import_name_rows(const char* table, const uint32_t* offsets, const uint32_t* lengths, uint32_t count, __m512i* rows)
{
    uint32_t result = 0;
    for (uint32_t lane = 0; lane < BUSTER_IMPORT_BATCH; lane += 1)
    {
        const uint32_t length = lane < count ? lengths[lane] : 0;
        const uint64_t place = lane < count ? offsets[lane] : 0;
        rows[lane] = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, length < 64 ? length : 64), table + place);
        result |= (length >= 64 ? 1u : 0u) << lane;
    }
    return result;
}

// Which of 8 names match a pattern: `first` holds each name's bytes 0 to 7 in its 64-bit lane and `second` its bytes 8
// to 15; `pattern` is the pattern's 16 bytes, zeros past its `bytes`, and `mask` 0xff in each of its first `bytes`
// (import_section_patterns and import_section_pattern_masks' rows). A pattern of up to 8 bytes is two operations on the
// eight names, and a longer one four, their operands broadcast from the tables; names four to a vector, each in a
// 128-bit chunk, took sixteen (docs/object-writer-and-linker.md).
static __mmask8 import_match_names(__m512i first, __m512i second, const char* pattern, const uint8_t* mask, uint32_t bytes)
{
    uint64_t words[2];
    uint64_t masks[2];
    memcpy(words, pattern, sizeof(words));
    memcpy(masks, mask, sizeof(masks));
    __mmask8 result = _mm512_cmpeq_epi64_mask(_mm512_and_si512(first, _mm512_set1_epi64((long long)masks[0])), _mm512_set1_epi64((long long)words[0]));
    if (bytes > 8)
    {
        result = _mm512_mask_cmpeq_epi64_mask(result, _mm512_and_si512(second, _mm512_set1_epi64((long long)masks[1])), _mm512_set1_epi64((long long)words[1]));
    }
    return result;
}

// What the section pass knows of a section's name: bit p is set when its first 16 bytes match import_section_patterns[p]
// in that pattern's bytes. A link's header pass (foreign.c) keeps one per section, so that the names, which lie all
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
    if (__builtin_expect(active == 0xff && names.length >= 16, 1))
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
        if (__builtin_expect(max_n <= safe_end, 1))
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

static inline __attribute__((always_inline)) void import_section_name_rows(String8 names, const __m512i* rows, uint32_t active, __m512i* first, __m512i* second)
{
    import_section_name_rows_batch(names, 0, rows, active, first, second);
}

static inline __m512i import_apply_pattern(__m512i result, __m512i first, __m512i second, uint32_t p)
{
    const __mmask8 matched = import_match_names(first, second, import_section_patterns[p], import_section_pattern_masks[p], import_section_pattern_bytes[p]);
    return _mm512_mask_or_epi64(result, matched, result, _mm512_set1_epi64(1ll << p));
}

// The ImportNameMatches of 8 names (import_section_name_rows), one in each 64-bit lane.
static __m512i import_name_matches(__m512i first, __m512i second)
{
    const __m256i low32 = _mm512_cvtepi64_epi32(first);
    const __mmask8 dot_lanes = _mm256_cmpeq_epi32_mask(_mm256_and_si256(low32, _mm256_set1_epi32(0xff)), _mm256_set1_epi32('.'));
    __m512i result = _mm512_maskz_set1_epi64(dot_lanes, 1ll << IMPORT_PATTERN_DOT);
    const __m256i c1 = _mm256_and_si256(_mm256_srli_epi32(low32, 8), _mm256_set1_epi32(0xff));
    const __m256i idx = _mm256_sub_epi32(c1, _mm256_set1_epi32('c'));
    const uint32_t special_c1 = (1u << ('c' - 'c')) | (1u << ('d' - 'c')) | (1u << ('e' - 'c')) |
                                (1u << ('f' - 'c')) | (1u << ('i' - 'c')) | (1u << ('n' - 'c')) | (1u << ('s' - 'c'));
    const __mmask8 special_cand = dot_lanes & _mm256_test_epi32_mask(_mm256_srlv_epi32(_mm256_set1_epi32((int)special_c1), idx), _mm256_set1_epi32(1));
    {
        // Coverage mapping names (__llvm_cov*): no leading dot, so outside the special_cand gate below.
        const __mmask8 m_cov = _mm512_cmpeq_epi64_mask(first, _mm512_set1_epi64((int64_t)0x635f6d766c6c5f5fll)) &
                               _mm512_cmpeq_epi64_mask(_mm512_and_si512(second, _mm512_set1_epi64(0xffffll)), _mm512_set1_epi64(0x766fll));
        if (m_cov != 0)
        {
            result = import_apply_pattern(result, first, second, IMPORT_PATTERN_COVERAGE);
        }
    }
    if (__builtin_expect(special_cand != 0, 0))
    {
        const __m256i p3 = _mm256_and_si256(low32, _mm256_set1_epi32(0xffffff));
        const __mmask8 m_in = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'i' << 8) | ((uint32_t)'n' << 16))));
        const __mmask8 m_fi = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'f' << 8) | ((uint32_t)'i' << 16))));
        const __mmask8 m_eh = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'e' << 8) | ((uint32_t)'h' << 16))));
        const __mmask8 m_sf = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'s' << 8) | ((uint32_t)'f' << 16))));
        const __mmask8 m_da = _mm512_cmpeq_epi64_mask(first, _mm512_set1_epi64(0x65722e617461642ell));
        const __mmask8 m_ct = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'c' << 8) | ((uint32_t)'t' << 16))));
        const __mmask8 m_dt = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'d' << 8) | ((uint32_t)'t' << 16))));
        const __mmask8 m_no = _mm256_cmpeq_epi32_mask(p3, _mm256_set1_epi32((int)((uint32_t)'.' | ((uint32_t)'n' << 8) | ((uint32_t)'o' << 16))));
        if ((m_in | m_fi | m_eh | m_sf | m_da | m_ct | m_dt | m_no) != 0)
        {
            if (m_in != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_INIT);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_INIT_ARRAY);
            }
            if (m_fi != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_FINI);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_FINI_ARRAY);
            }
            if (m_eh != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_EH_FRAME);
            }
            if (m_sf != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_SFRAME);
            }
            if (m_da != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_DATA_RELRO);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_DATA_RELRO_DOT);
            }
            if (m_ct != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_CTORS);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_CTORS_DOT);
            }
            if (m_dt != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_DTORS);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_DTORS_DOT);
            }
            if (m_no != 0)
            {
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_GNU_STACK);
                result = import_apply_pattern(result, first, second, IMPORT_PATTERN_NOTE);
            }
        }
    }
    return result;
}

// The kinds of relocation types for the relocation pass: entry `type` is the kind that names it (object_relocation_types),
// with BUSTER_IMPORT_KIND_WIDE_FIELD for an 8-byte field and BUSTER_IMPORT_KIND_GOT for a GOT kind, or 0. Every type a
// kind names is below 64, which test-import checks.
static __m512i import_kind_table(void)
{
    uint8_t table[BUSTER_IMPORT_KIND_TYPES] = { 0 };
    for (uint8_t kind = 1; kind < BUSTER_LINK_FIXUP_KINDS; kind += 1)
    {
        const uint32_t type = object_relocation_types[kind];
        const bool got = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
        table[type % BUSTER_IMPORT_KIND_TYPES] = (uint8_t)(kind | (link_fixup_kinds[kind].width == 8 ? BUSTER_IMPORT_KIND_WIDE_FIELD : 0) | (got ? BUSTER_IMPORT_KIND_GOT : 0));
    }
    return _mm512_loadu_si512(table);
}

// What the section pass says of the section it refuses, `index`, from its lane's bits in the masks: a name outside the
// names' table, an alignment that isn't a power of two or is past the largest (`malformed`), and contents outside the
// file, are out of bounds; a type, a name or flags no class has (`unsupported`) are unsupported; and what is left is a
// record the link's tables didn't take. import_sections words a section the same way, in the same order.
static __attribute__((noinline)) ImportResult import_vector_section_refusal(const ImportElf* elf, uint32_t index, bool malformed, bool unsupported)
{
    const Elf64_Shdr header = import_section_header(elf, index);
    ImportResult result = import_fail(malformed ? IMPORT_ERROR_BOUNDS : unsupported ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_LINK, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
    result.section = index;
    result.type = malformed ? 0 : header.sh_type;
    return result;
}

// The section pass: the checks import_elf makes of each section and import_sections of each one's name, alignment and
// class, and the atoms, eight sections at a time, none for a section `discarded` marks; and the lists of the sections
// the other passes read. With `name_matches`, one per section from a pass that read the names already, it reads no
// name but the few an atom keeps. It stops at the first section it refuses, with the atoms of the ones before it added,
// and says of it in `refusal` what import_sections would (import_vector_section_refusal). Like the other passes, it
// returns whether it took them all and writes `refusal` only when it didn't: a result returned by value is copied
// through the stack by loads that the stores before them don't forward to, a wait of some hundred cycles a call on
// the 9700X ("The object reader" in docs/commands/import.md).
static bool import_vector_sections_mode(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, const ImportNameMatches* name_matches,
                                        const uint8_t* classed_bits, bool sections_validated, ImportObject* object, ImportVectorSections* found, ImportResult* refusal,
                                        bool skip_zero_columns, AtomId lane_atom_base)
{
    LinkAtoms* atoms = &link->atoms;
    const char* table = elf->bytes.pointer + elf->section_offset;
    const String8 names = elf->section_names;
    const uint32_t count = elf->section_count;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i file_bytes = _mm512_set1_epi64((long long)elf->bytes.length);
    const __m512i file_base = _mm512_set1_epi64((long long)(uintptr_t)elf->bytes.pointer);
    // An offset starts a name of the table when a NUL follows it: any offset within a table that ends with one, as a
    // linker's and an assembler's do, and otherwise the ones up to the table's last NUL.
    const uint64_t names_end = names.length != 0 && names.pointer[names.length - 1] == 0 ? names.length : import_strings_end(names);
    const bool fast_skip = sections_validated && classed_bits != 0 && found == 0;
    bool result = true;
    for (uint32_t first = 0; result && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH;
        // Section 0 is the null section.
        uint32_t active = import_lane_mask(n) & (first == 0 ? 0xfe : 0xff);
        if (fast_skip)
        {
            uint32_t batch_kept = classed_bits[first >> 3] & active;
            if (discarded != 0 && batch_kept != 0)
            {
                const __m128i marks = _mm_maskz_loadu_epi8((__mmask16)import_lane_mask(n), discarded + first);
                batch_kept &= ~(uint32_t)_mm_test_epi8_mask(marks, marks);
            }
            if (batch_kept == 0)
            {
                continue;
            }
            active = batch_kept;
        }
        __m512i rows[BUSTER_IMPORT_BATCH];
        __m512i words[BUSTER_IMPORT_BATCH];
        for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
        {
            const bool load = fast_skip ? (active >> r & 1) != 0 : r < n;
            // A row past the last reads the first's place: a load masked to no lanes still reads its lines.
            rows[r] = load ? _mm512_loadu_si512(table + (uint64_t)(first + r) * sizeof(Elf64_Shdr)) : zero;
        }
        link_transpose_words(rows, words);
        // What the names match: as an earlier pass found it, or from each name's first 16 bytes.
        __m512i name_bits;
        if (name_matches != 0)
        {
            name_bits = _mm512_cvtepu16_epi64(_mm_maskz_loadu_epi16((__mmask8)import_lane_mask(n), name_matches + first));
        }
        else
        {
            __m512i first_bytes;
            __m512i second_bytes;
            import_section_name_rows_batch(names, active == 0xff ? table + (uint64_t)first * sizeof(Elf64_Shdr) : 0, rows, active, &first_bytes,
                                           &second_bytes);
            name_bits = import_name_matches(first_bytes, second_bytes);
        }
        uint32_t matches[IMPORT_PATTERNS];
        for (uint32_t p = 0; p < IMPORT_PATTERNS; p += 1)
        {
            matches[p] = _mm512_test_epi64_mask(name_bits, _mm512_set1_epi64(1ll << p));
        }
        // Elf64_Shdr's words: sh_name and sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link and sh_info,
        // sh_addralign, sh_entsize.
        const __m512i type = _mm512_srli_epi64(words[0], 32);
        const __m512i flags = words[1];
        const __m512i offset = words[3];
        const __m512i size = words[4];
        const __m512i alignment = _mm512_max_epu64(words[6], one);
        const __m512i entry_size = words[7];
        const uint32_t nobits = import_lanes_equal(type, SHT_NOBITS);
        const __m512i alignment_log2 = _mm512_sub_epi64(_mm512_set1_epi64(63), _mm512_lzcnt_epi64(alignment));
        const uint32_t unwind = import_lanes_equal(type, SHT_X86_64_UNWIND);
        const uint32_t init_array = import_lanes_equal(type, SHT_INIT_ARRAY);
        const uint32_t fini_array = import_lanes_equal(type, SHT_FINI_ARRAY);
        const uint32_t preinit_array = import_lanes_equal(type, SHT_PREINIT_ARRAY);
        const uint32_t merged_strings = _mm512_cmpeq_epi64_mask(_mm512_and_si512(flags, _mm512_set1_epi64(SHF_MERGE | SHF_STRINGS)), _mm512_set1_epi64(SHF_MERGE | SHF_STRINGS)) &
                                        import_lanes_equal(entry_size, 1);
        uint32_t left = active;
        uint32_t named = active;
        uint32_t group = 0;
        uint32_t unsupported = 0;
        uint32_t no_contents = 0;
        uint32_t malformed = 0;
        if (!fast_skip)
        {
            const uint32_t in_file = _mm512_cmple_epu64_mask(offset, file_bytes) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(file_bytes, offset));
            named = _mm512_cmplt_epu64_mask(_mm512_and_si512(words[0], _mm512_set1_epi64(BUSTER_IMPORT_LOW32)), _mm512_set1_epi64((long long)names_end));
            const uint32_t power_of_two = _mm512_testn_epi64_mask(alignment, _mm512_sub_epi64(alignment, one));
            const uint32_t aligned = power_of_two & _mm512_cmple_epu64_mask(alignment_log2, _mm512_set1_epi64(BUSTER_LINK_MAX_ALIGNMENT_LOG2));
            const uint32_t contents = import_lanes_equal(type, SHT_PROGBITS) | nobits | init_array | fini_array | preinit_array | unwind | import_lanes_equal(type, SHT_NOTE);
            group = import_lanes_equal(type, SHT_GROUP);
            const uint32_t excluded = import_lanes_have(flags, SHF_EXCLUDE);
            unsupported = ~excluded & (import_lanes_equal(type, SHT_REL) |
                                       // A writable+executable section is refused, as the exact pass refuses it (#5022).
                                       (import_lanes_have(flags, SHF_ALLOC) & import_lanes_have(flags, SHF_WRITE) & import_lanes_have(flags, SHF_EXECINSTR) & contents));
            const uint32_t coverage = active & import_lanes_equal(type, SHT_PROGBITS) & ~excluded & matches[IMPORT_PATTERN_COVERAGE];
            const uint32_t dropped = (excluded | ~import_lanes_have(flags, SHF_ALLOC) | group |
                                      import_lanes_equal(type, BUSTER_IMPORT_SHT_GNU_SFRAME) | matches[IMPORT_PATTERN_SFRAME]) &
                                     ~coverage;
            // import_section_class's order: each mask takes its lanes from what the ones before it left.
            left = active & ~unsupported & ~dropped;
            no_contents = left & ~contents;
            left &= contents;
            malformed = active & ((~in_file & ~nobits) | ~named | ~aligned);
        }
        const uint32_t eh_frame = left & (unwind | matches[IMPORT_PATTERN_EH_FRAME]);
        left &= ~eh_frame;
        // Legacy .ctors/.dtors (#5028) in the array classes, as the exact path classes them.
        const uint32_t progbits = import_lanes_equal(type, SHT_PROGBITS);
        const uint32_t ctors_init = left & (matches[IMPORT_PATTERN_CTORS] | matches[IMPORT_PATTERN_CTORS_DOT]) & (progbits | init_array);
        left &= ~ctors_init;
        const uint32_t dtors_fini = left & (matches[IMPORT_PATTERN_DTORS] | matches[IMPORT_PATTERN_DTORS_DOT]) & (progbits | fini_array);
        left &= ~dtors_fini;
        const uint32_t init_arrays = (left & init_array) | ctors_init;
        left &= ~init_array;
        const uint32_t fini_arrays = (left & fini_array) | dtors_fini;
        left &= ~fini_array;
        const uint32_t preinit_arrays = left & preinit_array;
        left &= ~preinit_arrays;
        const uint32_t tls = left & import_lanes_have(flags, SHF_TLS);
        left &= ~tls;
        const uint32_t code = left & import_lanes_have(flags, SHF_EXECINSTR);
        left &= ~code;
        const uint32_t data = left & import_lanes_have(flags, SHF_WRITE);
        left &= ~data;
        const uint32_t read_only_nobits = fast_skip ? 0 : left & nobits;
        left &= ~read_only_nobits;
        // What is left is read-only data.
        __m512i class = zero;
        class = _mm512_mask_mov_epi64(class, (__mmask8)eh_frame, _mm512_set1_epi64(BUSTER_LINK_CLASS_EH_FRAME));
        class = _mm512_mask_mov_epi64(class, (__mmask8)init_arrays, _mm512_set1_epi64(BUSTER_LINK_CLASS_INIT_ARRAY));
        class = _mm512_mask_mov_epi64(class, (__mmask8)fini_arrays, _mm512_set1_epi64(BUSTER_LINK_CLASS_FINI_ARRAY));
        class = _mm512_mask_mov_epi64(class, (__mmask8)preinit_arrays, _mm512_set1_epi64(BUSTER_LINK_CLASS_PREINIT_ARRAY));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(tls & ~nobits), _mm512_set1_epi64(BUSTER_LINK_CLASS_TDATA));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(tls & nobits), _mm512_set1_epi64(BUSTER_LINK_CLASS_TBSS));
        class = _mm512_mask_mov_epi64(class, (__mmask8)code, _mm512_set1_epi64(BUSTER_LINK_CLASS_TEXT));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(code & matches[IMPORT_PATTERN_INIT]), _mm512_set1_epi64(BUSTER_LINK_CLASS_INIT));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(code & matches[IMPORT_PATTERN_FINI]), _mm512_set1_epi64(BUSTER_LINK_CLASS_FINI));
        class = _mm512_mask_mov_epi64(class, (__mmask8)data, _mm512_set1_epi64(BUSTER_LINK_CLASS_DATA));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(data & (matches[IMPORT_PATTERN_DATA_RELRO] | matches[IMPORT_PATTERN_DATA_RELRO_DOT])),
                                      _mm512_set1_epi64(BUSTER_LINK_CLASS_DATA_RELRO));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(data & nobits), _mm512_set1_epi64(BUSTER_LINK_CLASS_BSS));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(left & ~merged_strings), _mm512_set1_epi64(BUSTER_LINK_CLASS_RODATA));
        class = _mm512_mask_mov_epi64(class, (__mmask8)(left & merged_strings), _mm512_set1_epi64(BUSTER_LINK_CLASS_STRINGS));
        const uint32_t zero_fill = (tls | data) & nobits;
        uint32_t prioritized = 0;
        uint32_t priorities[BUSTER_IMPORT_BATCH] = { 0 };
        uint32_t classless = 0;
        uint32_t kept = active;
        if (!fast_skip)
        {
            const uint32_t classed = eh_frame | init_arrays | fini_arrays | preinit_arrays | tls | code | data | left;
            // A zero-fill class exactly for a NOBITS section.
            const uint32_t mismatched = classed & ~zero_fill & nobits;
            // An init or fini array named other than .init_array and .fini_array has a priority, its name's number, read a
            // section at a time: an object has a few. A name that isn't a priority's is unsupported, as a type without a
            // class is.
            prioritized = active & named & ((init_arrays & ~matches[IMPORT_PATTERN_INIT_ARRAY]) | (fini_arrays & ~matches[IMPORT_PATTERN_FINI_ARRAY])) &
                          ~(matches[IMPORT_PATTERN_CTORS] | matches[IMPORT_PATTERN_DTORS]);
            uint32_t numberless = 0;
            for (uint32_t rare = prioritized; rare != 0; rare &= rare - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(rare);
                const Elf64_Shdr header = import_section_header(elf, first + lane);
                const bool ctor = (ctors_init >> lane & 1) != 0;
                const bool dtor = (dtors_fini >> lane & 1) != 0;
                const char* base = ctor ? import_section_patterns[IMPORT_PATTERN_CTORS] :
                                   dtor ? import_section_patterns[IMPORT_PATTERN_DTORS] :
                                   (init_arrays >> lane & 1) != 0 ? import_section_patterns[IMPORT_PATTERN_INIT_ARRAY] :
                                                                   import_section_patterns[IMPORT_PATTERN_FINI_ARRAY];
                String8 name = { 0 };
                const bool numbered = import_section_name(elf, &header, &name) && import_array_priority(name, base, &priorities[lane]);
                if (numbered && (ctor || dtor) && priorities[lane] != BUSTER_IMPORT_NO_PRIORITY)
                {
                    priorities[lane] = UINT16_MAX - priorities[lane];
                }
                numberless |= numbered ? 0 : 1u << lane;
            }
            classless = active & (unsupported | no_contents | read_only_nobits | mismatched | numberless);
            // A discarded section was checked above like the others, and makes no atom.
            const __m128i marks = discarded != 0 ? _mm_maskz_loadu_epi8((__mmask16)import_lane_mask(n), discarded + first) : _mm_setzero_si128();
            kept = classed & ~(uint32_t)_mm_test_epi8_mask(marks, marks);
        }
        uint32_t atom_count = (uint32_t)__builtin_popcount(kept);
        const uint32_t room = atoms->capacity - atoms->count;
        // The lane of the first section the pass refuses, or the batch's size: the first whose checks fail or whose
        // atom the table has no room for, or an earlier one whose name or priority the link doesn't take below. The
        // sections before it are imported.
        uint32_t stop = BUSTER_IMPORT_BATCH;
        if ((malformed | classless) != 0 || atom_count > room)
        {
            const uint32_t roomless = atom_count > room ? kept & ~_pdep_u32(_bzhi_u32(0xff, room), kept) : 0;
            stop = (uint32_t)__builtin_ctz(malformed | classless | roomless);
            active &= _bzhi_u32(0xff, stop);
            kept &= active;
            atom_count = (uint32_t)__builtin_popcount(kept);
        }
        if (atom_count != 0)
        {
            const uint32_t at = atoms->count;
            const __m512i bytes = _mm512_maskz_add_epi64((__mmask8)(kept & ~zero_fill & _mm512_test_epi64_mask(size, size)), file_base, offset);
            import_store8(atoms->class + at, _mm512_maskz_compress_epi64((__mmask8)kept, class), atom_count);
            import_store8(atoms->alignment_log2 + at, _mm512_maskz_compress_epi64((__mmask8)kept, alignment_log2), atom_count);
            import_store32(atoms->unit + at, _mm512_set1_epi64(unit), atom_count);
            import_store64(atoms->size + at, _mm512_maskz_compress_epi64((__mmask8)kept, size), atom_count);
            import_store64(atoms->bytes + at, _mm512_maskz_compress_epi64((__mmask8)kept, bytes), atom_count);
            // The section type, entry size and flags the scripted layout inherits (the scalar pass sets them
            // per atom; the vector pass owes them too, or every output section reads PROGBITS).
            import_store32(atoms->type + at, _mm512_maskz_compress_epi64((__mmask8)kept, type), atom_count);
            import_store64(atoms->flags + at, _mm512_maskz_compress_epi64((__mmask8)kept, flags), atom_count);
            import_store64(atoms->entsize + at, _mm512_maskz_compress_epi64((__mmask8)kept, entry_size), atom_count);
            if (!skip_zero_columns)
            {
                import_store32(atoms->fixup_begin + at, zero, atom_count);
                import_store32(atoms->fixup_count + at, zero, atom_count);
                import_store64(atoms->address + at, zero, atom_count);
            }
            import_store32(object->section_atoms + first, _mm512_maskz_expand_epi64((__mmask8)kept, _mm512_add_epi64(lane_index, _mm512_set1_epi64(at))), n);
            atoms->count += atom_count;
            // The names the atoms keep (import_section_name_is_kept) and the arrays' priorities, a section at a time, in
            // the sections' order: there are a few in an object, where a section a function has thousands of the others.
            // An atom without a name has none.
            const uint32_t named_atoms = kept & (~matches[IMPORT_PATTERN_DOT] | matches[IMPORT_PATTERN_NOTE]);
            if (!skip_zero_columns || link->has_section_names)
            {
                import_clear_strings(atoms->section + at, atom_count);
            }
            else if (named_atoms != 0)
            {
                // The lane's atoms before this batch, which no batch cleared while the lane had no name, and this
                // batch's: import_clear_strings takes at most a batch, so the ones before it are cleared apart.
                const AtomId clear_at = lane_atom_base != 0 && lane_atom_base <= at ? lane_atom_base : at;
                memset(atoms->section + clear_at, 0, (uint64_t)(at - clear_at) * sizeof(*atoms->section));
                import_clear_strings(atoms->section + at, atom_count);
            }
            for (uint32_t rare = named_atoms | (kept & prioritized); rare != 0; rare &= rare - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(rare);
                const Elf64_Shdr header = import_section_header(elf, first + lane);
                String8 name = { 0 };
                const AtomId atom = at + (AtomId)__builtin_popcount(kept & ((1u << lane) - 1));
                bool taken = import_section_name(elf, &header, &name) && ((named_atoms >> lane & 1) == 0 || link_set_atom_section(link, atom, name));
                taken = taken && ((prioritized >> lane & 1) == 0 || link_add_priority(link, atom, priorities[lane]));
                if (!taken)
                {
                    // The sections before it stay, and their atoms.
                    stop = lane;
                    active &= _bzhi_u32(0xff, stop);
                    atoms->count = atom;
                    rare = 1u << lane;
                }
            }
        }
        if (stop != BUSTER_IMPORT_BATCH)
        {
            *refusal = import_vector_section_refusal(elf, first + stop, (malformed >> stop & 1) != 0, (classless >> stop & 1) != 0);
            result = false;
        }
        if (!fast_skip)
        {
            const uint32_t executable_stack = active & matches[IMPORT_PATTERN_GNU_STACK] & import_lanes_have(flags, SHF_EXECINSTR);
            if (object->executable_stack_section == 0 && executable_stack != 0)
            {
                object->executable_stack_section = first + (uint32_t)__builtin_ctz(executable_stack);
            }
        }
        if (found != 0)
        {
            found->grouped = found->grouped || (active & (group | import_lanes_have(flags, SHF_GROUP))) != 0;
            const __m512i index = _mm512_add_epi64(lane_index, _mm512_set1_epi64(first));
            const uint32_t symbol_tables = active & import_lanes_equal(type, SHT_SYMTAB);
            const uint32_t extended = active & import_lanes_equal(type, SHT_SYMTAB_SHNDX);
            const uint32_t relocations = active & import_lanes_equal(type, SHT_RELA);
            const uint32_t symbol_table_count = (uint32_t)__builtin_popcount(symbol_tables);
            const uint32_t extended_count = (uint32_t)__builtin_popcount(extended);
            const uint32_t relocation_count = (uint32_t)__builtin_popcount(relocations);
            import_store32_batch(found->symbol_tables + found->symbol_table_count, _mm512_maskz_compress_epi64((__mmask8)symbol_tables, index));
            import_store32_batch(found->extended + found->extended_count, _mm512_maskz_compress_epi64((__mmask8)extended, index));
            import_store32_batch(found->relocations + found->relocation_count, _mm512_maskz_compress_epi64((__mmask8)relocations, index));
            found->symbol_table_count += symbol_table_count;
            found->extended_count += extended_count;
            found->relocation_count += relocation_count;
        }
    }
    return result;
}

static bool import_vector_sections(Link* link, const ImportElf* elf, uint32_t unit, const uint8_t* discarded, const ImportNameMatches* name_matches,
                                   const uint8_t* classed_bits, bool sections_validated, ImportObject* object, ImportVectorSections* found, ImportResult* refusal)
{
    return import_vector_sections_mode(link, elf, unit, discarded, name_matches, classed_bits, sections_validated, object, found, refusal, false, 0);
}

// import_symbols, from the lists the section pass made: the same table where import_symbols succeeds, and false with
// its failure in *failure (written then alone) where it fails.
static bool import_vector_symbol_table(const ImportElf* elf, const ImportVectorSections* found, ImportSymbols* symbols, ImportResult* failure)
{
    bool result = true;
    *symbols = (ImportSymbols){ 0 };
    if (found->symbol_table_count != 0)
    {
        const uint32_t index = found->symbol_tables[0];
        const Elf64_Shdr header = import_section_header(elf, index);
        uint64_t count = 0;
        const bool table = import_table(&header, sizeof(Elf64_Sym), &count) && count >= 1 && count <= UINT32_MAX;
        const bool linked = header.sh_link != SHN_UNDEF && header.sh_link < elf->section_count && import_section_header(elf, header.sh_link).sh_type == SHT_STRTAB;
        // The first table malformed, or a second one: what import_symbols meets first in the sections' order.
        const uint32_t refused = !table || !linked ? index : found->symbol_table_count > 1 ? found->symbol_tables[1] : 0;
        if (refused != 0)
        {
            result = false;
            *failure = import_fail(refused == index ? IMPORT_ERROR_BOUNDS : IMPORT_ERROR_UNSUPPORTED, elf->section_offset + (uint64_t)refused * sizeof(Elf64_Shdr));
            failure->section = refused;
        }
        else
        {
            const Elf64_Shdr names = import_section_header(elf, header.sh_link);
            symbols->section = index;
            symbols->entries = import_table_bytes(elf, &header);
            symbols->count = (uint32_t)count;
            symbols->names = import_table_bytes(elf, &names);
        }
        // Each extended index table of the symbol table must fit it, and the last one is the one import_symbols keeps.
        for (uint32_t i = 0; result && i < found->extended_count; i += 1)
        {
            const uint32_t at = found->extended[i];
            const Elf64_Shdr extended = import_section_header(elf, at);
            uint64_t entries = 0;
            if (extended.sh_link == index && (!import_table(&extended, sizeof(uint32_t), &entries) || entries != symbols->count))
            {
                result = false;
                *failure = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)at * sizeof(Elf64_Shdr));
                failure->section = at;
            }
            else if (extended.sh_link == index)
            {
                symbols->extended = import_section_bytes(elf, &extended);
            }
        }
    }
    return result;
}

// Eight symbols' section indices, from st_shndx (word 0's top 16 bits) or for SHN_XINDEX the extended index table:
// *indirect gets those lanes, among the first `count`.
static __m512i import_vector_symbol_sections(__m512i word0, const ImportSymbols* symbols, uint32_t first, uint32_t count, uint32_t* indirect)
{
    const __m512i shndx = _mm512_srli_epi64(word0, 48);
    const uint32_t extended = import_lanes_equal(shndx, SHN_XINDEX) & import_lane_mask(count);
    __m512i result = shndx;
    if (extended != 0 && symbols->extended.length != 0)
    {
        const __m256i indices = _mm256_maskz_loadu_epi32((__mmask8)import_lane_mask(count), symbols->extended.pointer + (uint64_t)first * sizeof(uint32_t));
        result = _mm512_mask_mov_epi64(shndx, (__mmask8)extended, _mm512_cvtepu32_epi64(indices));
    }
    *indirect = extended;
    return result;
}

// What the symbol pass says of the symbol it refuses, `index`, as import_object_symbols words it: where its entry is,
// and for an unsupported one, its type.
static __attribute__((noinline)) ImportResult import_vector_symbol_refusal(const ImportElf* elf, const ImportSymbols* symbols, uint32_t index, ImportError error)
{
    const Elf64_Sym symbol = import_symbol(symbols, index);
    ImportResult result = import_fail(error, (uint64_t)((const uint8_t*)symbols->entries.pointer - (const uint8_t*)elf->bytes.pointer) + (uint64_t)index * sizeof(Elf64_Sym));
    result.symbol = index;
    result.type = error == IMPORT_ERROR_UNSUPPORTED ? ELF64_ST_TYPE(symbol.st_info) : 0;
    return result;
}

// The index of the first of `count` values that is `value`, or `count`: sixteen at a time, none read past them.
static uint32_t import_find_id(const uint32_t* values, uint32_t count, uint32_t value)
{
    uint32_t result = count;
    for (uint32_t first = 0; result == count && first < count; first += 16)
    {
        const __mmask16 loaded = (__mmask16)_bzhi_u32(0xffff, count - first < 16 ? count - first : 16);
        const uint32_t equal = _mm512_mask_cmpeq_epi32_mask(loaded, _mm512_maskz_loadu_epi32(loaded, values + first), _mm512_set1_epi32((int)value));
        result = equal != 0 ? first + (uint32_t)__builtin_ctz(equal) : result;
    }
    return result;
}

// The lanes of a batch of symbols that import_vector_symbol_refusals reads.
typedef struct ImportSymbolLanes ImportSymbolLanes;
struct ImportSymbolLanes
{
    // Sections' symbols, and the others that aren't skipped.
    uint32_t section_symbols;
    uint32_t regular;
    // Those of a reserved section index, the ones the masks make no record of, those of an atom and the ones within it.
    uint32_t reserved;
    uint32_t unsupported;
    uint32_t has_atom;
    uint32_t fits;
    // Every lane, for a source no symbol of an atom can have.
    uint32_t sourceless;
    // The records the symbols' table still takes.
    uint32_t room;
};

// What it makes of them: the lanes that get records, the common symbols among them, and the lane of the first symbol
// refused, or BUSTER_IMPORT_BATCH, with why.
typedef struct ImportSymbolBatch ImportSymbolBatch;
struct ImportSymbolBatch
{
    uint32_t section_symbols;
    uint32_t regular;
    uint32_t commons;
    uint32_t stop;
    ImportError error;
};

// The record loop's rare batch: one with a symbol that isn't a record as the masks have it, or met without room for a
// record of every symbol, or from a source no symbol of an atom can have. `word0`, `section` and `value` are its
// symbols' first words, section indices and values; `first` is its first symbol.
static __attribute__((noinline)) ImportSymbolBatch import_vector_symbol_refusals(const ImportSymbols* symbols, uint32_t first, const ImportSymbolLanes* lanes, __m512i word0, __m512i section,
                                                                                 __m512i value)
{
    const String8 names = symbols->names;
    const __m512i one = _mm512_set1_epi64(1);
    const __m512i info = _mm512_and_si512(_mm512_srli_epi64(word0, 32), _mm512_set1_epi64(0xff));
    const __m512i type = _mm512_and_si512(info, _mm512_set1_epi64(0x0f));
    const __m512i binding = _mm512_srli_epi64(info, 4);
    const uint32_t regular = lanes->regular;
    const uint32_t defined = regular & lanes->has_atom;
    // A common symbol (#1849): a global object's, its value its alignment, a power of two, as GNU as and LLVM write
    // .comm's (an STT_COMMON one too, as ELF allows). It gets a record, and its atom after the batch's records.
    const __m512i alignment_log2 = _mm512_sub_epi64(_mm512_set1_epi64(63), _mm512_lzcnt_epi64(value));
    uint32_t commons = regular & lanes->reserved & import_lanes_equal(section, SHN_COMMON) & import_lanes_equal(binding, STB_GLOBAL) &
                       (import_lanes_equal(type, STT_OBJECT) | import_lanes_equal(type, STT_NOTYPE) | import_lanes_equal(type, STT_COMMON)) & _mm512_test_epi64_mask(value, value) &
                       _mm512_testn_epi64_mask(value, _mm512_sub_epi64(value, one)) & _mm512_cmple_epu64_mask(alignment_log2, _mm512_set1_epi64(BUSTER_LINK_MAX_ALIGNMENT_LOG2));
    // One without a name is unsupported, as any the masks don't make a record of.
    uint32_t anonymous = 0;
    for (uint32_t rare = commons; rare != 0; rare &= rare - 1)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(rare);
        const uint32_t name_offset = import_symbol(symbols, first + lane).st_name;
        anonymous |= name_offset == 0 || names.pointer[name_offset] == 0 ? 1u << lane : 0;
    }
    commons &= ~anonymous;
    const uint32_t strange = regular & lanes->unsupported & ~commons;
    const uint32_t all = lanes->section_symbols | regular;
    const uint32_t roomless = (uint32_t)__builtin_popcount(all) > lanes->room ? all & ~_pdep_u32(_bzhi_u32(0xff, lanes->room), all) : 0;
    const uint32_t unlinked = (defined & ~lanes->fits) | ((lanes->section_symbols | defined | commons) & lanes->sourceless) | roomless;
    ImportSymbolBatch result = {
        .section_symbols = lanes->section_symbols,
        .regular = regular,
        .commons = commons,
        .stop = BUSTER_IMPORT_BATCH,
        .error = IMPORT_ERROR_NONE,
    };
    if ((strange | unlinked) != 0)
    {
        // The first symbol that is refused: unsupported before its record is tried.
        const uint32_t stop = (uint32_t)__builtin_ctz(strange | unlinked);
        const uint32_t before = _bzhi_u32(0xff, stop);
        result.section_symbols &= before;
        result.regular &= before;
        result.commons &= before;
        result.stop = stop;
        result.error = (strange >> stop & 1) != 0 ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_LINK;
    }
    return result;
}

// The atoms of a batch's common symbols, the lanes `commons` of the symbols from `first`, whose records are `records`
// from record `at`, one at a time: an object has a few (ncurses' debug archives and isl have one in a member, of the
// 13,362 members of a system's archives). Each gets a zero-filled atom of its own, BUSTER_LINK_SYMBOL_COMMON's, as the
// emission and the assembler make one: the object writer gives it back SHN_COMMON, and a link allocates it in .bss.
// Returns the lane of the first one whose atom the table doesn't take, or BUSTER_IMPORT_BATCH.
static __attribute__((noinline)) uint32_t import_vector_symbol_commons(Link* link, const ImportSymbols* symbols, uint32_t first, uint32_t commons, uint32_t records, SymbolId at,
                                                                       uint32_t unit, uint8_t source)
{
    LinkSymbols* table = &link->symbols;
    uint32_t result = BUSTER_IMPORT_BATCH;
    for (uint32_t rare = commons; rare != 0; rare &= rare - 1)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(rare);
        const Elf64_Sym symbol = import_symbol(symbols, first + lane);
        const SymbolId record = at + (SymbolId)__builtin_popcount(records & ((1u << lane) - 1));
        const AtomId own = link_add_atom(link, BUSTER_LINK_CLASS_BSS, (uint8_t)__builtin_ctzll(symbol.st_value), symbol.st_size, 0, unit);
        if (own == 0)
        {
            result = lane;
            rare = 1u << lane;
        }
        else
        {
            table->atom[record] = own;
            table->size[record] = symbol.st_size;
            table->flags[record] = (uint8_t)((table->flags[record] & ~BUSTER_LINK_SYMBOL_TYPE) | BUSTER_LINK_SYMBOL_COMMON);
            table->source[record] = source;
        }
    }
    return result;
}

// How many of `named` names, of `lengths` bytes each (0 for a symbol without one), come before the first one the link's
// tables don't take, as link_add_name takes them one at a time: the names' table has `room` more names, and the name
// arena takes a copy of each (none with `borrow_names`), of which the first is at `copies`. A stop pushes the copies of
// the names before it one at a time, which puts them where a push of them all would have.
static __attribute__((noinline)) uint32_t import_vector_name_stop(Arena* name_arena, const uint32_t* lengths, uint32_t named, uint32_t room, bool borrow_names, uint8_t** copies)
{
    uint32_t result = 0;
    uint32_t taken = 0;
    bool stopped = false;
    uint8_t* first_copy = 0;
    while (!stopped && result < named)
    {
        const uint32_t length = lengths[result];
        uint8_t* copy = 0;
        stopped = length != 0 && taken == room;
        if (!stopped && length != 0 && !borrow_names)
        {
            copy = arena_push(name_arena, (uint64_t)length + 1, 1);
            stopped = copy == 0;
            first_copy = first_copy == 0 ? copy : first_copy;
        }
        taken += !stopped && length != 0 ? 1 : 0;
        result += stopped ? 0 : 1;
    }
    *copies = first_copy;
    return result;
}

// The symbol pass: the checks and records of import_object_symbols, eight symbols at a time, then their names. With
// `borrow_names` a name's bytes stay where the object has them, in its string table, which the caller keeps for as
// long as the link (a foreign link's inputs stay mapped through the write, as its atoms' bytes need); otherwise they
// are copied into the link's name arena. It stops at the first symbol it refuses, in the table's order, with the
// records of the ones before it added, and says of it what import_object_symbols would (import_vector_symbol_refusal):
// one out of bounds, found before any record is made; one that is unsupported, or whose record or common symbol's atom
// the link's tables don't take; or one whose name they don't. Returns whether it took them all; `refusal` is written
// only when it didn't.
_Static_assert(offsetof(Elf64_Sym, st_shndx) == 6 && sizeof(((Elf64_Sym*)0)->st_shndx) == 2, "Elf64_Sym.st_shndx layout");
_Static_assert(BUSTER_LINK_CLASS_TBSS == BUSTER_LINK_CLASS_TDATA + 1, "TLS atom classes contiguous");

static bool import_vector_symbols_mode(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t unit, uint8_t source, bool borrow_names, ImportObject* object,
                                       Arena* scratch, ImportResult* refusal, bool skip_zero_columns, bool skip_name_hashes)
{
    LinkSymbols* table = &link->symbols;
    LinkNames* link_names = &link->names;
    const uint32_t count = symbols->count;
    const String8 names = symbols->names;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i low32 = _mm512_set1_epi64(BUSTER_IMPORT_LOW32);
    // Per record, its name's offset if it gets one.
    uint32_t* name_offsets = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + BUSTER_IMPORT_BATCH);
    const bool pushed = name_offsets != 0;
    // An offset starts a name of the table when a NUL follows it (import_vector_sections).
    const uint64_t names_end = names.length == 0 || names.pointer[names.length - 1] == 0 ? names.length : import_strings_end(names);
    // A source no symbol of an atom can have.
    const uint32_t sourceless = source >= BUSTER_LINK_SOURCE_COUNT || source == BUSTER_LINK_SOURCE_ABSOLUTE ? 0xff : 0;
    // Every batch is looked at with care (import_vector_symbol_refusals) for such a source, or without room for a
    // record of every symbol: each batch then counts its own.
    const SymbolId base = table->count;
    const uint32_t capacity = table->capacity;
    const uint32_t wary = sourceless != 0 || count > capacity - base ? 0xff : 0;
    // What the batches read, kept from their stores.
    const char* entries = symbols->entries.pointer;
    const uint32_t unindexed = symbols->extended.length == 0 ? 0xff : 0;
    const __m512i section_count = _mm512_set1_epi64(elf->section_count);
    const __m512i names_limit = _mm512_set1_epi64((long long)names_end);
    // The symbols the loop reads: all of them, until one is refused, then the ones before it. Symbol 0 is the null
    // symbol, which none refuses.
    uint32_t limit = pushed ? count : 0;
    uint32_t refused = 0;
    ImportError error = pushed ? IMPORT_ERROR_NONE : IMPORT_ERROR_MEMORY;
    const AtomId* section_atoms = object->section_atoms;
    const uint8_t* atom_classes = link->atoms.class;
    const uint64_t* atom_sizes = link->atoms.size;
    // The records, in symbol order: `added` of them from record `base`, in the table's columns.
    NameId* record_names = table->name;
    AtomId* record_atoms = table->atom;
    uint64_t* record_values = table->value;
    uint64_t* record_sizes = table->size;
    uint8_t* record_flags = table->flags;
    uint8_t* record_sources = table->source;
    uint32_t* record_got_slots = table->got_slot;
    uint32_t* record_dynamic_indices = table->dynamic_index;
    uint16_t* record_versions = table->version;
    uint32_t* record_references = table->reference;
    SymbolId* object_symbols = object->symbols;
    const char* section_flags_base = elf->bytes.pointer + elf->section_offset + offsetof(Elf64_Shdr, sh_flags);
    const __m512i sources_in_atoms = _mm512_set1_epi64(source);
    uint32_t added = 0;
    for (uint32_t first = 0; first < limit; first += BUSTER_IMPORT_BATCH)
    {
        uint32_t n = limit - first < BUSTER_IMPORT_BATCH ? limit - first : BUSTER_IMPORT_BATCH;
        uint32_t active = import_lane_mask(n) & (first == 0 ? 0xfe : 0xff);
        __m512i words[3];
        uint32_t indirect = 0;
        import_load_records3(entries + (uint64_t)first * sizeof(Elf64_Sym), n, words);
        // Elf64_Sym's words: st_name, st_info, st_other and st_shndx; st_value; st_size.
        const __m512i section = import_vector_symbol_sections(words[0], symbols, first, n, &indirect);
        const __m512i name = _mm512_and_si512(words[0], low32);
        const uint32_t reserved = _mm512_cmpge_epu64_mask(section, _mm512_set1_epi64(SHN_LORESERVE)) & ~indirect;
        const uint32_t undefined = _mm512_testn_epi64_mask(section, section);
        const uint32_t ordinary = ~reserved & ~undefined;
        const uint32_t outside = ordinary & _mm512_cmpge_epu64_mask(section, section_count);
        const uint32_t unnamed = _mm512_test_epi64_mask(name, name) & _mm512_cmpge_epu64_mask(name, names_limit);
        const uint32_t malformed = active & ((indirect & unindexed) | outside | unnamed);
        if (__builtin_expect(malformed != 0, 0))
        {
            const uint32_t stop = (uint32_t)__builtin_ctz(malformed);
            refused = first + stop;
            error = IMPORT_ERROR_BOUNDS;
            limit = refused;
            active &= _bzhi_u32(0xff, stop);
            n = stop;
        }
        if (n != 0)
        {
            const __m512i info = _mm512_and_si512(_mm512_srli_epi64(words[0], 32), _mm512_set1_epi64(0xff));
            const __m512i type = _mm512_and_si512(info, _mm512_set1_epi64(0x0f));
            const __m512i binding = _mm512_srli_epi64(info, 4);
            const __m512i visibility = _mm512_and_si512(_mm512_srli_epi64(words[0], 40), _mm512_set1_epi64(0x03));
            const __m512i value = words[1];
            const __m512i size = words[2];
            const __mmask8 ord_m = (__mmask8)(active & ordinary);
            uint32_t a0 = 0;
            uint32_t a1 = 0;
            uint32_t a2 = 0;
            uint32_t a3 = 0;
            uint32_t a4 = 0;
            uint32_t a5 = 0;
            uint32_t a6 = 0;
            uint32_t a7 = 0;
            if (__builtin_expect(ord_m == 0xff && indirect == 0, 1))
            {
                const char* p = entries + (uint64_t)first * sizeof(Elf64_Sym);
                __asm__("" : "+r"(p));
                uint16_t s0;
                uint16_t s1;
                uint16_t s2;
                uint16_t s3;
                uint16_t s4;
                uint16_t s5;
                uint16_t s6;
                uint16_t s7;
                memcpy(&s0, p + 0 * sizeof(Elf64_Sym) + 6, sizeof(s0));
                memcpy(&s1, p + 1 * sizeof(Elf64_Sym) + 6, sizeof(s1));
                a0 = section_atoms[s0];
                a1 = section_atoms[s1];
                memcpy(&s2, p + 2 * sizeof(Elf64_Sym) + 6, sizeof(s2));
                memcpy(&s3, p + 3 * sizeof(Elf64_Sym) + 6, sizeof(s3));
                a2 = section_atoms[s2];
                a3 = section_atoms[s3];
                memcpy(&s4, p + 4 * sizeof(Elf64_Sym) + 6, sizeof(s4));
                memcpy(&s5, p + 5 * sizeof(Elf64_Sym) + 6, sizeof(s5));
                a4 = section_atoms[s4];
                a5 = section_atoms[s5];
                memcpy(&s6, p + 6 * sizeof(Elf64_Sym) + 6, sizeof(s6));
                memcpy(&s7, p + 7 * sizeof(Elf64_Sym) + 6, sizeof(s7));
                a6 = section_atoms[s6];
                a7 = section_atoms[s7];
            }
            else if (ord_m != 0)
            {
                uint32_t secs[BUSTER_IMPORT_BATCH];
                import_store32_batch(secs, section);
                a0 = (ord_m & (1u << 0)) != 0 ? section_atoms[secs[0]] : 0;
                a1 = (ord_m & (1u << 1)) != 0 ? section_atoms[secs[1]] : 0;
                a2 = (ord_m & (1u << 2)) != 0 ? section_atoms[secs[2]] : 0;
                a3 = (ord_m & (1u << 3)) != 0 ? section_atoms[secs[3]] : 0;
                a4 = (ord_m & (1u << 4)) != 0 ? section_atoms[secs[4]] : 0;
                a5 = (ord_m & (1u << 5)) != 0 ? section_atoms[secs[5]] : 0;
                a6 = (ord_m & (1u << 6)) != 0 ? section_atoms[secs[6]] : 0;
                a7 = (ord_m & (1u << 7)) != 0 ? section_atoms[secs[7]] : 0;
            }
            uint64_t ap01 = (uint64_t)a0 | ((uint64_t)a1 << 32);
            __asm__("" : "+r"(ap01));
            uint64_t ap23 = (uint64_t)a2 | ((uint64_t)a3 << 32);
            __asm__("" : "+r"(ap23));
            uint64_t ap45 = (uint64_t)a4 | ((uint64_t)a5 << 32);
            __asm__("" : "+r"(ap45));
            uint64_t ap67 = (uint64_t)a6 | ((uint64_t)a7 << 32);
            __asm__("" : "+r"(ap67));
            const __m256i atom256 = _mm256_set_epi64x((long long)ap67, (long long)ap45, (long long)ap23, (long long)ap01);
            const __m512i atom = _mm512_cvtepu32_epi64(atom256);
            const uint32_t has_atom = active & _mm256_test_epi32_mask(atom256, atom256);
            const uint32_t local = import_lanes_equal(binding, STB_LOCAL);
            const SymbolId at = base + added;
            if (has_atom != 0 || (active & ~(ordinary & local)) != 0)
            {
                __m512i atom_size = zero;
                uint32_t tls_atom = 0;
                if (has_atom != 0)
                {
                    uint64_t sz0 = atom_sizes[a0];
                    __asm__("" : "+r"(sz0));
                    uint64_t sz1 = atom_sizes[a1];
                    __asm__("" : "+r"(sz1));
                    uint64_t sz2 = atom_sizes[a2];
                    __asm__("" : "+r"(sz2));
                    uint64_t sz3 = atom_sizes[a3];
                    __asm__("" : "+r"(sz3));
                    uint64_t sz4 = atom_sizes[a4];
                    __asm__("" : "+r"(sz4));
                    uint64_t sz5 = atom_sizes[a5];
                    __asm__("" : "+r"(sz5));
                    uint64_t sz6 = atom_sizes[a6];
                    __asm__("" : "+r"(sz6));
                    uint64_t sz7 = atom_sizes[a7];
                    __asm__("" : "+r"(sz7));
                    atom_size = _mm512_set_epi64((long long)sz7, (long long)sz6, (long long)sz5, (long long)sz4,
                                                 (long long)sz3, (long long)sz2, (long long)sz1, (long long)sz0);
                    tls_atom = has_atom & ((((uint32_t)(uint8_t)(atom_classes[a0] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 0) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a1] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 1) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a2] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 2) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a3] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 3) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a4] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 4) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a5] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 5) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a6] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 6) : 0u) |
                                           (((uint32_t)(uint8_t)(atom_classes[a7] - BUSTER_LINK_CLASS_TDATA) <= 1u) ? (1u << 7) : 0u));
                }
                const uint32_t section_type = import_lanes_equal(type, STT_SECTION);
                const uint32_t dropped_globals = active & ordinary & ~has_atom & ~local;
                uint32_t excluded = 0;
                if (dropped_globals != 0)
                {
                    uint32_t secs[BUSTER_IMPORT_BATCH];
                    import_store32_batch(secs, section);
                    for (uint32_t m = dropped_globals; m != 0; m &= m - 1)
                    {
                        const uint32_t lane = (uint32_t)__builtin_ctz(m);
                        uint64_t sh_flags = 0;
                        memcpy(&sh_flags, section_flags_base + (uint64_t)secs[lane] * sizeof(Elf64_Shdr), sizeof(sh_flags));
                        excluded |= (sh_flags & SHF_EXCLUDE) != 0 ? (1u << lane) : 0u;
                    }
                }
                // import_object_symbols' order: FILE symbols and those of dropped sections are skipped, a section's symbol is a
                // local at its atom's start, and the others are records or unsupported.
                const uint32_t skipped = excluded | import_lanes_equal(type, STT_FILE) | (section_type & ~has_atom) | (local & ordinary & ~has_atom);
                uint32_t section_symbols = active & section_type & ~skipped;
                uint32_t regular = active & ~skipped & ~section_type;
                const uint32_t tls_type = import_lanes_equal(type, STT_TLS);
                const uint32_t ifunc_type = import_lanes_equal(type, STT_GNU_IFUNC);
                const uint32_t known = (import_lanes_equal(type, STT_NOTYPE) | import_lanes_equal(type, STT_OBJECT) | import_lanes_equal(type, STT_FUNC) | tls_type | ifunc_type) &
                                       _mm512_cmple_epu64_mask(binding, _mm512_set1_epi64(STB_WEAK));
                // An absolute symbol (SHN_ABS) is its value, and can't be a TLS variable or an IFUNC (link_absolute_fits). A
                // common one (SHN_COMMON) is told from the other reserved indices where a batch has one
                // (import_vector_symbol_refusals).
                const uint32_t absolute = reserved & import_lanes_equal(section, SHN_ABS);
                const uint32_t unsupported = ~known | (reserved & ~absolute) | (absolute & (tls_type | ifunc_type)) | (ordinary & ~has_atom) | (undefined & local);
                // link_symbol_fits: within the atom, and a TLS symbol exactly in a TLS atom.
                const uint32_t fits = _mm512_cmple_epu64_mask(value, atom_size) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(atom_size, value)) & ~(tls_type ^ tls_atom);
                // What isn't a record as it stands: an object's symbols have none, but for its common symbols.
                const uint32_t unfit = regular & (unsupported | (has_atom & ~fits));
                uint32_t commons = 0;
                if (__builtin_expect((unfit | wary) != 0, 0))
                {
                    const ImportSymbolLanes lanes = {
                        .section_symbols = section_symbols,
                        .regular = regular,
                        .reserved = reserved,
                        .unsupported = unsupported,
                        .has_atom = has_atom,
                        .fits = fits,
                        .sourceless = sourceless,
                        .room = capacity - at,
                    };
                    const ImportSymbolBatch batch = import_vector_symbol_refusals(symbols, first, &lanes, words[0], section, value);
                    section_symbols = batch.section_symbols;
                    regular = batch.regular;
                    commons = batch.commons;
                    if (batch.stop != BUSTER_IMPORT_BATCH)
                    {
                        refused = first + batch.stop;
                        error = batch.error;
                        limit = refused;
                    }
                }
                const uint32_t defined = regular & has_atom;
                const uint32_t valued = defined | (regular & absolute);
                const uint32_t records = section_symbols | regular;
                uint32_t record_count = (uint32_t)__builtin_popcount(records);
                const __mmask8 kept = (__mmask8)records;
                const __m512i flags = _mm512_mask_mov_epi64(_mm512_or_si512(_mm512_or_si512(type, _mm512_slli_epi64(binding, 4)), _mm512_slli_epi64(visibility, BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT)),
                                                            (__mmask8)section_symbols, _mm512_maskz_mov_epi64((__mmask8)tls_atom, _mm512_set1_epi64(BUSTER_LINK_SYMBOL_TLS)));
                const uint32_t in_atom = defined | section_symbols;
                import_store32(object_symbols + first, _mm512_maskz_expand_epi64(kept, _mm512_add_epi64(lane_index, _mm512_set1_epi64(at))), n);
                import_store32(record_names + at, zero, record_count);
                import_store32(record_atoms + at, _mm512_maskz_compress_epi64(kept, _mm512_maskz_mov_epi64((__mmask8)in_atom, atom)), record_count);
                import_store64(record_values + at, _mm512_maskz_compress_epi64(kept, _mm512_maskz_mov_epi64((__mmask8)valued, value)), record_count);
                import_store64(record_sizes + at, _mm512_maskz_compress_epi64(kept, _mm512_maskz_mov_epi64((__mmask8)valued, size)), record_count);
                import_store8(record_flags + at, _mm512_maskz_compress_epi64(kept, flags), record_count);
                const __m512i sources = _mm512_mask_mov_epi64(_mm512_maskz_mov_epi64((__mmask8)in_atom, sources_in_atoms), (__mmask8)(regular & absolute), _mm512_set1_epi64(BUSTER_LINK_SOURCE_ABSOLUTE));
                import_store8(record_sources + at, _mm512_maskz_compress_epi64(kept, sources), record_count);
                if (!skip_zero_columns)
                {
                    import_store32(record_got_slots + at, zero, record_count);
                    import_store32(record_dynamic_indices + at, zero, record_count);
                    import_store16(record_versions + at, zero, record_count);
                    import_store32(record_references + at, zero, record_count);
                }
                import_store32_batch(name_offsets + added, _mm512_maskz_compress_epi64(kept, _mm512_maskz_mov_epi64((__mmask8)regular, name)));
                if (__builtin_expect(commons != 0, 0))
                {
                    // One whose atom the table doesn't take ends the pass at its record.
                    const uint32_t lane = import_vector_symbol_commons(link, symbols, first, commons, records, at, unit, source);
                    if (lane != BUSTER_IMPORT_BATCH)
                    {
                        refused = first + lane;
                        error = IMPORT_ERROR_LINK;
                        limit = refused;
                        record_count = (uint32_t)__builtin_popcount(records & ((1u << lane) - 1));
                    }
                }
                added += record_count;
            }
            else
            {
                import_store32(object_symbols + first, zero, n);
            }
        }
    }
    table->count = base + added;
    // The names, in their symbols' order: each one's length first, a masked 64-byte load per name; then eight at a
    // time, the ids of the ones that aren't empty, their hashes (link_hash_rows) from a second masked load of each
    // (rather than the lengths' vector loaded back from the eight scalar stores that wrote them, which can't forward),
    // and their copies, in one push from the name arena for the object's names, which is where link_add_name's pushes
    // would put them. A name past 63 bytes takes memchr, link_hash and memcpy. The first record whose name the tables
    // don't take (`nameless`) ends them: the loops carry what would refuse one, and which one is told between them, so
    // that a name pays no test of its own.
    uint32_t nameless = UINT32_MAX;
    const uint8_t** name_bytes = link_names->bytes;
    uint32_t* name_lengths = link_names->length;
    uint64_t* name_hashes = link_names->hash;
    NameId at = link_names->count;
    if (borrow_names)
    {
        const uint32_t name_cap = link_names->capacity;
        const bool has_safe = names.length >= 64;
        const uint64_t safe_end = has_safe ? names.length - 64 : 0;
        for (uint32_t first = 0; nameless == UINT32_MAX && first < added; first += BUSTER_IMPORT_BATCH)
        {
            const uint32_t n = added - first < BUSTER_IMPORT_BATCH ? added - first : BUSTER_IMPORT_BATCH;
            const uint32_t* offsets = name_offsets + first;
            if (names.length != 0 && first + 16 + BUSTER_IMPORT_BATCH <= added)
            {
                const uint32_t* pf = name_offsets + first + 16;
                for (uint32_t k = 0; k < BUSTER_IMPORT_BATCH; k += 1)
                {
                    _mm_prefetch(names.pointer + pf[k], _MM_HINT_T0);
                }
            }
            __m512i rows[BUSTER_IMPORT_BATCH];
            const uint8_t* ptrs[BUSTER_IMPORT_BATCH];
            uint32_t lengths[BUSTER_IMPORT_BATCH];
            uint32_t nonempty_mask = 0;
            uint32_t bad_lane = UINT32_MAX;
            uint32_t room_left = name_cap - at;
            for (uint32_t lane = 0; lane < n; lane += 1)
            {
                const uint32_t offset = offsets[lane];
                const char* ptr = names.pointer + offset;
                ptrs[lane] = (const uint8_t*)ptr;
                uint64_t len = 0;
                if (offset != 0)
                {
                    if (has_safe && offset <= safe_end)
                    {
                        const __m512i r0 = _mm512_loadu_si512(ptr);
                        const uint64_t nuls0 = _mm512_testn_epi8_mask(r0, r0);
                        if (nuls0 != 0)
                        {
                            len = _tzcnt_u64(nuls0);
                            if (!skip_name_hashes)
                            {
                                rows[lane] = _mm512_maskz_mov_epi8(_bzhi_u64(~0ull, (uint32_t)len), r0);
                            }
                        }
                        else
                        {
                            if (!skip_name_hashes)
                            {
                                rows[lane] = r0;
                            }
                            len = import_name_length(names, offset);
                        }
                    }
                    else
                    {
                        const uint64_t remaining = names.length - offset;
                        const __mmask64 m0 = _bzhi_u64(~0ull, (uint32_t)remaining);
                        const __m512i r0 = _mm512_maskz_loadu_epi8(m0, ptr);
                        const uint64_t nuls0 = _mm512_mask_testn_epi8_mask(m0, r0, r0);
                        if (nuls0 != 0)
                        {
                            len = _tzcnt_u64(nuls0);
                            if (!skip_name_hashes)
                            {
                                rows[lane] = _mm512_maskz_mov_epi8(_bzhi_u64(~0ull, (uint32_t)len), r0);
                            }
                        }
                        else
                        {
                            if (!skip_name_hashes)
                            {
                                rows[lane] = r0;
                            }
                            len = import_name_length(names, offset);
                        }
                    }
                }
                else if (!skip_name_hashes)
                {
                    rows[lane] = zero;
                }
                if (len >> 32 != 0 || (len != 0 && room_left == 0))
                {
                    if (bad_lane == UINT32_MAX)
                    {
                        bad_lane = lane;
                    }
                }
                else if (len != 0)
                {
                    room_left -= 1;
                    nonempty_mask |= 1u << lane;
                }
                lengths[lane] = (uint32_t)len;
            }
            const uint32_t valid_n = bad_lane != UINT32_MAX ? bad_lane : n;
            if (bad_lane != UINT32_MAX)
            {
                nameless = first + bad_lane;
                for (uint32_t l = valid_n; l < n; l += 1)
                {
                    lengths[l] = 0;
                    if (!skip_name_hashes)
                    {
                        rows[l] = zero;
                    }
                }
            }
            if (!skip_name_hashes)
            {
                for (uint32_t lane = n; lane < BUSTER_IMPORT_BATCH; lane += 1)
                {
                    rows[lane] = zero;
                }
            }
            const __mmask8 nonempty = (__mmask8)(nonempty_mask & import_lane_mask(valid_n));
            uint64_t hashes[BUSTER_IMPORT_BATCH] = { 0 };
            if (nonempty != 0 && !skip_name_hashes)
            {
                const __m512i length_vec = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)import_lane_mask(valid_n), lengths));
                _mm512_storeu_si512(hashes, link_hash_batch_rows(rows, length_vec, ptrs, lengths, valid_n));
            }
            import_store32(record_names + base + first, _mm512_maskz_expand_epi64(nonempty, _mm512_add_epi64(lane_index, _mm512_set1_epi64(at))), valid_n);
            uint32_t rank = 0;
            for (uint32_t m = nonempty; m != 0; m &= m - 1)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(m);
                name_bytes[at + rank] = ptrs[lane];
                name_lengths[at + rank] = lengths[lane];
                if (!skip_name_hashes)
                {
                    name_hashes[at + rank] = hashes[lane];
                }
                rank += 1;
            }
            at += rank;
        }
        link_names->count = at;
    }
    else
    {
        uint32_t* name_lengths_scratch = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, added);
        uint32_t named = name_lengths_scratch != 0 ? added : 0;
        error = name_lengths_scratch != 0 ? error : IMPORT_ERROR_MEMORY;
        uint64_t oversized = 0;
        for (uint32_t i = 0; i < named; i += 1)
        {
            const uint32_t offset = name_offsets[i];
            const uint64_t length = offset != 0 ? import_name_length(names, offset) : 0;
            name_lengths_scratch[i] = (uint32_t)length;
            oversized |= length >> 32;
        }
        if (__builtin_expect(oversized != 0, 0))
        {
            // The first name of 4 GiB or more: no table has one.
            uint32_t i = 0;
            while (name_offsets[i] == 0 || import_name_length(names, name_offsets[i]) >> 32 == 0)
            {
                i += 1;
            }
            nameless = i;
            named = i;
        }
        // The names that aren't empty and their copies' bytes, a NUL after each.
        __m512i name_counts = zero;
        __m512i copy_bytes = zero;
        for (uint32_t first = 0; first < named; first += BUSTER_IMPORT_BATCH)
        {
            const uint32_t n = named - first < BUSTER_IMPORT_BATCH ? named - first : BUSTER_IMPORT_BATCH;
            const __m512i length = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)import_lane_mask(n), name_lengths_scratch + first));
            const __mmask8 nonempty = _mm512_test_epi64_mask(length, length);
            name_counts = _mm512_mask_add_epi64(name_counts, nonempty, name_counts, _mm512_set1_epi64(1));
            copy_bytes = _mm512_add_epi64(copy_bytes, length);
        }
        const uint64_t name_total = (uint64_t)_mm512_reduce_add_epi64(name_counts);
        Arena* name_arena = link->name_arena;
        const uint32_t name_room = link_names->capacity - at;
        uint8_t* copies = name_total <= name_room ? arena_push(name_arena, (uint64_t)_mm512_reduce_add_epi64(copy_bytes) + name_total, 1) : 0;
        if (__builtin_expect(name_total > name_room || (copies == 0 && name_total != 0), 0))
        {
            nameless = import_vector_name_stop(name_arena, name_lengths_scratch, named, name_room, false, &copies);
            named = nameless;
        }
        for (uint32_t first = 0; first < named; first += BUSTER_IMPORT_BATCH)
        {
            const uint32_t n = named - first < BUSTER_IMPORT_BATCH ? named - first : BUSTER_IMPORT_BATCH;
            const uint32_t* offsets = name_offsets + first;
            const uint32_t* lengths = name_lengths_scratch + first;
            __m512i rows[BUSTER_IMPORT_BATCH];
            uint64_t hashes[BUSTER_IMPORT_BATCH];
            const uint32_t long_names = import_name_rows(names.pointer, offsets, lengths, n, rows);
            const __m512i length = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)import_lane_mask(n), lengths));
            const __mmask8 nonempty = _mm512_test_epi64_mask(length, length);
            _mm512_storeu_si512(hashes, link_hash_rows(rows, length));
            import_store32(record_names + base + first, _mm512_maskz_expand_epi64(nonempty, _mm512_add_epi64(lane_index, _mm512_set1_epi64(at))), n);
            uint32_t rank = 0;
            for (uint32_t lane = 0; lane < n; lane += 1)
            {
                const uint32_t name_length = lengths[lane];
                const char* name_source = names.pointer + offsets[lane];
                const bool long_name = (long_names >> lane & 1) != 0;
                const uint8_t* kept = (const uint8_t*)name_source;
                if (name_length != 0 && long_name)
                {
                    hashes[lane] = link_hash((const uint8_t*)name_source, name_length);
                }
                if (name_length != 0)
                {
                    if (long_name)
                    {
                        memcpy(copies, name_source, (uint64_t)name_length + 1);
                    }
                    else
                    {
                        // The row's bytes past the length are zero: its NUL among them.
                        _mm512_mask_storeu_epi8(copies, _bzhi_u64(~0ull, name_length + 1), rows[lane]);
                    }
                    kept = copies;
                    copies += (uint64_t)name_length + 1;
                }
                if (name_length != 0)
                {
                    name_bytes[at + rank] = kept;
                    name_lengths[at + rank] = name_length;
                    name_hashes[at + rank] = hashes[lane];
                    rank += 1;
                }
            }
            at += rank;
        }
        link_names->count = at;
    }
    if (nameless != UINT32_MAX && error != IMPORT_ERROR_MEMORY)
    {
        // The symbol of that record: before any the records' loop refused, whose names come after it.
        const uint32_t found = import_find_id(object->symbols, count, base + nameless);
        refused = found < count ? found : 0;
        error = IMPORT_ERROR_LINK;
    }
    if (error == IMPORT_ERROR_MEMORY)
    {
        *refusal = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    else if (error != IMPORT_ERROR_NONE)
    {
        *refusal = import_vector_symbol_refusal(elf, symbols, refused, error);
    }
    return error == IMPORT_ERROR_NONE;
}

static bool import_vector_symbols(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t unit, uint8_t source, bool borrow_names, ImportObject* object,
                                  Arena* scratch, ImportResult* refusal)
{
    return import_vector_symbols_mode(link, elf, symbols, unit, source, borrow_names, object, scratch, refusal, false, false);
}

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
static inline __attribute__((unused)) void import_fixup_check_for_object(const ImportFixupCheck* base, const SymbolId* symbols, uint32_t first_global,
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
// nonzero if a batch had one, which ends the pass; whether a fixup's symbol has no record (`missing`); and whether
// any checked target rule failed (`binding_failed`).
typedef struct ImportVectorFixups ImportVectorFixups;
struct ImportVectorFixups
{
    uint32_t added;
    uint32_t wide;
    uint32_t failed;
    uint32_t unordered;
    uint32_t missing;
    uint32_t binding_failed;
};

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

static __attribute__((noinline, cold)) uint32_t import_vector_fixups_check_lanes(const ImportFixupCheck* check, __m256i kept_targets, __m512i kept_kinds, uint32_t check_lanes)
{
    const uint64_t tls_kinds = (1ull << BUSTER_LINK_FIXUP_TPOFF32) | (1ull << BUSTER_LINK_FIXUP_GOTTPOFF) |
                               (1ull << BUSTER_LINK_FIXUP_TLSGD) | (1ull << BUSTER_LINK_FIXUP_TLSLD) |
                               (1ull << BUSTER_LINK_FIXUP_DTPOFF32) | (1ull << BUSTER_LINK_FIXUP_TPOFF64) |
                               (1ull << BUSTER_LINK_FIXUP_DTPOFF64);
    const uint64_t size_kinds = (1ull << BUSTER_LINK_FIXUP_SIZE32) | (1ull << BUSTER_LINK_FIXUP_SIZE64);
    const uint64_t shared_reaching_kinds = (1ull << BUSTER_LINK_FIXUP_CALL_GOT) | (1ull << BUSTER_LINK_FIXUP_LOAD_GOT) |
                                           (1ull << BUSTER_LINK_FIXUP_GOTPCREL) | (1ull << BUSTER_LINK_FIXUP_GOTTPOFF) |
                                           (1ull << BUSTER_LINK_FIXUP_TLSGD) | (1ull << BUSTER_LINK_FIXUP_ABS64);
    const uint64_t direct_copy_kinds = (1ull << BUSTER_LINK_FIXUP_CALL) | (1ull << BUSTER_LINK_FIXUP_PC32) |
                                       (1ull << BUSTER_LINK_FIXUP_PC64) | (1ull << BUSTER_LINK_FIXUP_ABS32) |
                                       (1ull << BUSTER_LINK_FIXUP_ABS32S);
    SymbolId batch_targets[BUSTER_IMPORT_BATCH];
    uint64_t batch_kinds[BUSTER_IMPORT_BATCH];
    _mm256_storeu_si256((__m256i*)(void*)batch_targets, kept_targets);
    _mm512_storeu_si512(batch_kinds, kept_kinds);
    uint32_t binding_failed = 0;
    for (; check_lanes != 0; check_lanes &= check_lanes - 1)
    {
        const uint32_t lane = (uint32_t)__builtin_ctz(check_lanes);
        const SymbolId target_sym = batch_targets[lane];
        const uint8_t fk = (uint8_t)batch_kinds[lane];
        const uint8_t sym_flags = check->sym_flags[target_sym];
        const uint8_t sym_source = check->sym_source[target_sym];
        const bool is_tls = (sym_flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
        const bool is_tls_kind = fk < 64 && ((tls_kinds >> fk) & 1) != 0;
        const bool is_size_kind = fk < 64 && ((size_kinds >> fk) & 1) != 0;
        const bool typed = is_size_kind || (is_tls_kind == is_tls);
        const bool is_shared = sym_source == BUSTER_LINK_SOURCE_RUNTIME_SHARED || sym_source == BUSTER_LINK_SOURCE_FOREIGN_SHARED;
        bool need_copy = false;
        bool shared_ok = true;
        if (is_shared)
        {
            const bool is_func = (sym_flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION;
            need_copy = check->copied != 0 && sym_source == BUSTER_LINK_SOURCE_FOREIGN_SHARED &&
                        fk < 64 && ((direct_copy_kinds >> fk) & 1) != 0 && (fk != BUSTER_LINK_FIXUP_CALL || !is_func);
            if (need_copy)
            {
                const uint32_t word = target_sym / 32;
                const uint32_t bit = UINT32_C(1) << (target_sym % 32);
                if (check->atomic_copied)
                {
                    if ((__atomic_load_n(&check->copied[word], __ATOMIC_RELAXED) & bit) == 0)
                    {
                        __atomic_fetch_or(&check->copied[word], bit, __ATOMIC_RELAXED);
                    }
                }
                else
                {
                    check->copied[word] |= bit;
                }
            }
            else
            {
                shared_ok = fk < 64 && (((shared_reaching_kinds >> fk) & 1) != 0 || (fk == BUSTER_LINK_FIXUP_CALL && is_func));
            }
        }
        if (!typed || !shared_ok)
        {
            binding_failed = 1;
        }
    }
    return binding_failed;
}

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
    uint32_t binding_failed = 0;
    if (__builtin_expect(check_lanes != 0, 0))
    {
        binding_failed = import_vector_fixups_check_lanes(check, kept_targets, kept_kinds, check_lanes);
    }
    return binding_failed;
}

static __attribute__((noinline)) void import_vector_fixups_tail(const ImportFixupColumns* columns, const char* batch, uint32_t n, uint64_t atom_size,
                                                                const uint8_t* atom_bytes, const SymbolId* imported, uint32_t symbol_count,
                                                                __m512i last_end, __m512i kinds, const ImportFixupCheck* check, ImportVectorFixups* result)
{
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i size = _mm512_set1_epi64((long long)atom_size);
    const __m512i symbol_bound = _mm512_set1_epi64(symbol_count != 0 ? symbol_count - 1 : 0);
    const __m512i wide_base = _mm512_set1_epi64(columns->wide_base);
    __m512i words[3];
    import_load_records3(batch, n, words);
    const __m512i offset = words[0];
    const __m512i type = _mm512_and_si512(words[1], _mm512_set1_epi64(BUSTER_IMPORT_LOW32));
    const __m512i symbol = _mm512_srli_epi64(words[1], 32);
    const __mmask8 kept = _mm512_test_epi64_mask(type, type);
    const uint32_t present = kept;
    const __m512i entry = _mm512_maskz_and_epi64(_mm512_cmplt_epu64_mask(type, _mm512_set1_epi64(BUSTER_IMPORT_KIND_TYPES)), _mm512_permutexvar_epi8(type, kinds),
                                                 _mm512_set1_epi64(0xff));
    const __m512i kind = _mm512_and_si512(entry, _mm512_set1_epi64(BUSTER_IMPORT_KIND_BITS));
    const __m512i width = _mm512_sllv_epi64(_mm512_set1_epi64(4), _mm512_srli_epi64(entry, BUSTER_IMPORT_KIND_WIDE_SHIFT));
    const __m512i end = _mm512_add_epi64(offset, width);
    const __mmask8 named = _mm512_mask_cmplt_epu64_mask(kept, _mm512_sub_epi64(symbol, _mm512_set1_epi64(1)), symbol_bound);
    const __mmask8 valid = _mm512_mask_cmple_epu64_mask(_mm512_mask_cmple_epu64_mask(_mm512_mask_test_epi64_mask(named, kind, kind), offset, _mm512_set1_epi64(UINT32_MAX)), end, size);
    result->failed = present & ~(uint32_t)valid;
    const uint32_t fixup_count = (uint32_t)__builtin_popcount(present);
    const __m256i target = import_gather_targets_masked(batch, named, imported);
    result->missing |= _mm256_mask_testn_epi32_mask(named, target, target);
    const uint32_t got = _mm512_mask_test_epi64_mask(kept, entry, _mm512_set1_epi64(BUSTER_IMPORT_KIND_GOT));
    uint32_t plain = 0;
    if (got != 0 && result->failed == 0)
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
                    const bool ok = is_ld ? (code & 0x00c7fff8u) == 0x00058b48u : ((code & 0xffffu) == 0x15ffu || (code & 0xffffu) == 0x25ffu);
                    relaxable |= (__mmask8)(ok ? (1u << lane) : 0u);
                }
            }
            plain = got & ~(uint32_t)relaxable;
        }
    }
    const __m512i fixup_kind = _mm512_mask_blend_epi64((__mmask8)plain, kind, _mm512_set1_epi64(BUSTER_LINK_FIXUP_GOTPCREL));
    __m512i fields = offset;
    __m512i ends = end;
    __m512i addends = words[2];
    __m512i kept_kinds = fixup_kind;
    __m512i kept_types = type;
    __m256i kept_targets = target;
    if (fixup_count != n)
    {
        fields = _mm512_maskz_compress_epi64(kept, offset);
        ends = _mm512_maskz_compress_epi64(kept, end);
        addends = _mm512_maskz_compress_epi64(kept, words[2]);
        kept_kinds = _mm512_maskz_compress_epi64(kept, fixup_kind);
        kept_types = _mm512_maskz_compress_epi64(kept, type);
        kept_targets = _mm256_maskz_compress_epi32(kept, target);
    }
    const __mmask8 stored = (__mmask8)import_lane_mask(fixup_count);
    const __m512i previous = _mm512_alignr_epi64(ends, last_end, 7);
    result->unordered = _mm512_mask_cmplt_epu64_mask(stored, fields, previous);
    if (check != 0 && (result->failed | result->unordered | result->missing) == 0 && stored != 0)
    {
        result->binding_failed |= import_vector_fixups_special_check(check, stored, kept_targets, kept_kinds);
    }
    const uint32_t wides = _mm512_mask_cmpgt_epu64_mask(stored, _mm512_add_epi64(addends, _mm512_set1_epi64(1ll << 31)), _mm512_set1_epi64(UINT32_MAX));
    __m512i field_addends = addends;
    __m512i kind_bytes = kept_kinds;
    if (wides != 0)
    {
        const uint32_t wide_count = (uint32_t)__builtin_popcount(wides);
        const __m512i places = _mm512_add_epi64(_mm512_add_epi64(lane_index, wide_base), _mm512_set1_epi64(result->wide));
        field_addends = _mm512_mask_blend_epi64((__mmask8)wides, addends, _mm512_maskz_expand_epi64((__mmask8)wides, places));
        kind_bytes = _mm512_mask_or_epi64(kept_kinds, (__mmask8)wides, kept_kinds, _mm512_set1_epi64(BUSTER_LINK_FIXUP_WIDE));
        import_store64(columns->wide_addends + result->wide, _mm512_maskz_compress_epi64((__mmask8)wides, addends), wide_count);
        result->wide += wide_count;
    }
    _mm256_mask_storeu_epi32(columns->offset + result->added, stored, _mm512_cvtepi64_epi32(fields));
    if (columns->elf_type != 0)
    {
        _mm256_mask_storeu_epi32(columns->elf_type + result->added, stored, _mm512_cvtepi64_epi32(kept_types));
    }
    _mm256_mask_storeu_epi32(columns->target + result->added, stored, kept_targets);
    _mm256_mask_storeu_epi32(columns->addend + result->added, stored, _mm512_cvtepi64_epi32(field_addends));
    _mm_mask_storeu_epi8(columns->kind + result->added, stored, _mm512_cvtepi64_epi8(kind_bytes));
    result->added += fixup_count;
}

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
        const __m256i target = __builtin_expect((uint32_t)named == 0xffu, 1) ?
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
                        const bool ok = is_ld ? (code & 0x00c7fff8u) == 0x00058b48u : ((code & 0xffffu) == 0x15ffu || (code & 0xffffu) == 0x25ffu);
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
        if (!__builtin_expect(all_kept, 1))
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
            result.binding_failed |= import_vector_fixups_special_check(check, stored, kept_targets, kept_kinds);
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
        if (__builtin_expect(all_kept, 1))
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

// Sorts `count` keys, each an entry's offset above its index, by an LSD radix sort on the offset's bytes, as many passes
// as `offset_limit`, the largest, has bytes, between `keys` and the `count` words after them: returns where they are.
static uint64_t* import_sort_keys(uint64_t* keys, uint64_t count, uint64_t offset_limit)
{
    const uint32_t passes = (uint32_t)((64 - __builtin_clzll(offset_limit | 1) + 7) / 8);
    uint64_t* from = keys;
    uint64_t* to = keys + count;
    for (uint32_t pass = 0; pass < passes; pass += 1)
    {
        uint64_t starts[257] = { 0 };
        const uint32_t shift = 32 + 8 * pass;
        for (uint64_t e = 0; e < count; e += 1)
        {
            starts[((from[e] >> shift) & 0xff) + 1] += 1;
        }
        for (uint32_t digit = 0; digit < 256; digit += 1)
        {
            starts[digit + 1] += starts[digit];
        }
        for (uint64_t e = 0; e < count; e += 1)
        {
            const uint32_t digit = (uint32_t)((from[e] >> shift) & 0xff);
            to[starts[digit]] = from[e];
            starts[digit] += 1;
        }
        uint64_t* swapped = from;
        from = to;
        to = swapped;
    }
    return from;
}

// What import_vector_sort_fixups makes of a relocation section's entries.
typedef struct ImportSortedRelocations ImportSortedRelocations;
struct ImportSortedRelocations
{
    // The entries that are fixups (every one but R_X86_64_NONE's) at offsets up to UINT32_MAX, copied in offset order,
    // stably, as import_sort_relocations orders them; 0 if the arena has no room.
    const char* entries;
    // Their keys in that order: each entry's offset above its index in the section.
    const uint64_t* order;
    uint64_t count;
    // The section's index of the first of the other fixups in that order, which come after all of those: of the ones
    // of the smallest offset, the earliest. UINT64_MAX without one.
    uint64_t far;
};

// The fixups among `count` entries at `records` in offset order: each one's key, its offset above its index, built 8 at
// a time, then sorted (import_sort_keys), and the entries copied in the keys' order. An offset past UINT32_MAX, which
// no fixup has, fits no key: the first such entry in the order is found on the way.
static ImportSortedRelocations import_vector_sort_fixups(const char* records, uint64_t count, Arena* arena)
{
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 2 * count);
    char* sorted = BUSTER_ARENA_PUSH_ARRAY(arena, char, count * sizeof(Elf64_Rela));
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i limit = _mm512_set1_epi64(UINT32_MAX);
    ImportSortedRelocations result = {
        .far = UINT64_MAX,
    };
    uint64_t far_offset = UINT64_MAX;
    __m512i largest = _mm512_setzero_si512();
    for (uint64_t first = 0; keys != 0 && sorted != 0 && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = (uint32_t)(count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH);
        __m512i words[3];
        import_load_records3(records + first * sizeof(Elf64_Rela), n, words);
        const __m512i type = _mm512_and_si512(words[1], _mm512_set1_epi64(BUSTER_IMPORT_LOW32));
        const uint32_t present = _mm512_test_epi64_mask(type, type) & import_lane_mask(n);
        const uint32_t within = present & _mm512_cmple_epu64_mask(words[0], limit);
        const uint32_t beyond = present & ~within;
        const uint32_t kept = (uint32_t)__builtin_popcount(within);
        const __m512i batch_keys = _mm512_or_si512(_mm512_slli_epi64(words[0], 32), _mm512_add_epi64(lane_index, _mm512_set1_epi64((long long)first)));
        largest = _mm512_mask_max_epu64(largest, (__mmask8)within, largest, words[0]);
        import_store64(keys + result.count, _mm512_maskz_compress_epi64((__mmask8)within, batch_keys), kept);
        result.count += kept;
        const uint64_t smallest = beyond != 0 ? _mm512_mask_reduce_min_epu64((__mmask8)beyond, words[0]) : UINT64_MAX;
        if (beyond != 0 && (result.far == UINT64_MAX || smallest < far_offset))
        {
            far_offset = smallest;
            result.far = first + (uint64_t)__builtin_ctz(beyond & _mm512_cmpeq_epi64_mask(words[0], _mm512_set1_epi64((long long)smallest)));
        }
    }
    if (keys != 0 && sorted != 0)
    {
        result.order = import_sort_keys(keys, result.count, _mm512_reduce_max_epu64(largest));
        result.entries = sorted;
        for (uint64_t e = 0; e < result.count; e += 1)
        {
            memcpy(sorted + e * sizeof(Elf64_Rela), records + (result.order[e] & BUSTER_IMPORT_LOW32) * sizeof(Elf64_Rela), sizeof(Elf64_Rela));
        }
    }
    return result;
}

// What the relocation pass says of the entries it refuses: the first one, in offset order, that import_relocation_entries
// would refuse, worded as it words it. The fixups are read again in that order (import_vector_sort_fixups), eight at a
// time: one whose type no kind names is unsupported; one whose symbol is none of the table's or has no record is out of
// bounds; and one the link's tables don't take is a link error: when its atom has no bytes or its earlier fixups aren't
// the table's last (`unusable`), its field ends past the atom's size or starts before `fields_end` or the end of the
// field before it, or the tables have no room for it or its wide addend. After all of those comes the first whose
// offset is past UINT32_MAX: unsupported without a kind, and otherwise out of bounds.
static __attribute__((noinline)) ImportResult import_vector_relocations_refusal(const Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom, String8 entries,
                                                                                uint64_t file_offset, bool unusable, uint64_t fields_end, __m512i kinds, Arena* scratch)
{
    const uint64_t count = entries.length / sizeof(Elf64_Rela);
    const uint64_t atom_size = link->atoms.size[atom];
    const ImportSortedRelocations sorted = import_vector_sort_fixups(entries.pointer, count, scratch);
    ImportResult result = import_fail(sorted.entries == 0 ? IMPORT_ERROR_MEMORY : IMPORT_ERROR_NONE, file_offset);
    // The entry that is refused, its index in the section, and the fixups and wide addends the ones before it are.
    uint64_t refused = UINT64_MAX;
    ImportError error = IMPORT_ERROR_NONE;
    uint64_t added = 0;
    uint64_t wide = 0;
    const uint64_t room = link->fixups.capacity - link->fixups.count;
    const uint64_t wide_room = link->fixups.wide_capacity - link->fixups.wide_count;
    __m512i last_end = _mm512_set1_epi64((long long)fields_end);
    for (uint64_t first = 0; sorted.entries != 0 && refused == UINT64_MAX && first < sorted.count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = (uint32_t)(sorted.count - first < BUSTER_IMPORT_BATCH ? sorted.count - first : BUSTER_IMPORT_BATCH);
        const uint32_t present = import_lane_mask(n);
        __m512i words[3];
        import_load_records3(sorted.entries + first * sizeof(Elf64_Rela), n, words);
        const __m512i offset = words[0];
        const __m512i type = _mm512_and_si512(words[1], _mm512_set1_epi64(BUSTER_IMPORT_LOW32));
        const __m512i symbol = _mm512_srli_epi64(words[1], 32);
        const __m512i entry = _mm512_maskz_and_epi64(_mm512_cmplt_epu64_mask(type, _mm512_set1_epi64(BUSTER_IMPORT_KIND_TYPES)), _mm512_permutexvar_epi8(type, kinds),
                                                     _mm512_set1_epi64(0xff));
        const __m512i kind = _mm512_and_si512(entry, _mm512_set1_epi64(BUSTER_IMPORT_KIND_BITS));
        const __m512i width = _mm512_sllv_epi64(_mm512_set1_epi64(4), _mm512_srli_epi64(entry, BUSTER_IMPORT_KIND_WIDE_SHIFT));
        const __m512i end = _mm512_add_epi64(offset, width);
        const uint32_t unsupported = present & _mm512_testn_epi64_mask(kind, kind);
        // Each symbol's record, for the ones of the table.
        const uint32_t indexed = _mm512_test_epi64_mask(symbol, symbol) & _mm512_cmplt_epu64_mask(symbol, _mm512_set1_epi64(symbols->count));
        const __m256i target = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), (__mmask8)(present & indexed), symbol, object->symbols, sizeof(SymbolId));
        const uint32_t unbound = present & (~indexed | (uint32_t)_mm256_testn_epi32_mask(target, target));
        const __m512i previous = _mm512_alignr_epi64(end, last_end, 7);
        const uint32_t overlapping = _mm512_cmplt_epu64_mask(offset, previous) & present;
        const uint32_t wides = ~_mm512_cmpeq_epi64_mask(words[2], _mm512_cvtepi32_epi64(_mm512_cvtepi64_epi32(words[2]))) & present;
        const uint64_t room_left = room - added;
        const uint64_t wide_left = wide_room - wide;
        const uint32_t roomless = present & ~_bzhi_u32(0xff, (uint32_t)(room_left < BUSTER_IMPORT_BATCH ? room_left : BUSTER_IMPORT_BATCH));
        const uint32_t wideless = wides & ~_pdep_u32(_bzhi_u32(0xff, (uint32_t)(wide_left < BUSTER_IMPORT_BATCH ? wide_left : BUSTER_IMPORT_BATCH)), wides);
        const uint32_t unlinked = present & ((unusable ? 0xff : 0) | _mm512_cmpgt_epu64_mask(end, _mm512_set1_epi64((long long)atom_size)) | overlapping | roomless | wideless);
        const uint32_t stops = unsupported | unbound | unlinked;
        if (stops != 0)
        {
            const uint32_t stop = (uint32_t)__builtin_ctz(stops);
            refused = sorted.order[first + stop] & BUSTER_IMPORT_LOW32;
            error = (unsupported >> stop & 1) != 0 ? IMPORT_ERROR_UNSUPPORTED : (unbound >> stop & 1) != 0 ? IMPORT_ERROR_BOUNDS : IMPORT_ERROR_LINK;
        }
        last_end = _mm512_permutexvar_epi64(_mm512_set1_epi64((long long)n - 1), end);
        added += n;
        wide += (uint32_t)__builtin_popcount(wides);
    }
    if (sorted.entries != 0 && refused == UINT64_MAX && sorted.far != UINT64_MAX)
    {
    }
    if (sorted.entries != 0 && refused == UINT64_MAX && sorted.far != UINT64_MAX)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, entries.pointer + sorted.far * sizeof(Elf64_Rela), sizeof(relocation));
        refused = sorted.far;
        error = import_fixup_kind((uint32_t)ELF64_R_TYPE(relocation.r_info)) == BUSTER_LINK_FIXUP_NONE ? IMPORT_ERROR_UNSUPPORTED : IMPORT_ERROR_BOUNDS;
    }
    if (refused != UINT64_MAX)
    {
        Elf64_Rela relocation;
        memcpy(&relocation, entries.pointer + refused * sizeof(Elf64_Rela), sizeof(relocation));
        result = import_fail(error, file_offset + refused * sizeof(Elf64_Rela));
        result.type = error == IMPORT_ERROR_BOUNDS ? 0 : (uint32_t)ELF64_R_TYPE(relocation.r_info);
        result.symbol = error == IMPORT_ERROR_BOUNDS ? (uint32_t)ELF64_R_SYM(relocation.r_info) : 0;
        result.relocation = (uint32_t)refused;
    }
    else if (sorted.entries != 0)
    {
        // Nothing the walk refuses: the tables, then, as its caller found them.
        result = import_fail(IMPORT_ERROR_LINK, file_offset);
    }
    return result;
}

// The relocation pass for one .rela section's entries, at `file_offset` in their file: the checks and fixups of
// import_relocation_entries, eight entries at a time, in the file's order when its fields are in offset order, as a
// compiler's objects have them, and otherwise from a copy sorted by offset (GNU as writes a relaxed branch's relocation
// after the section's others, and glibc's and libgcc's archives have a tenth of their members so). Sorted, the fields
// must not overlap. An atom that has fixups takes more after them when they are the table's last, as a second
// relocation section of its section brings them. The fixups are written past the table's count and counted when
// every entry is one; without room for a fixup of every entry, R_X86_64_NONE's among them, they are written to a
// scratch copy of the columns first. With `unordered`, a pass over the entries as the section has them has found a
// field out of order already (import_vector_relocation_sections), and the first is the sorted copy's. Entries it
// refuses add nothing, and it says of them in `refusal`, which it writes only then, what import_relocation_entries
// would (import_vector_relocations_refusal). Returns whether it took them all.
static bool import_vector_relocation_entries(Link* link, const ImportSymbols* symbols, const ImportObject* object, AtomId atom, String8 entries, uint64_t file_offset, bool unordered,
                                             __m512i kinds, const ImportFixupCheck* check, uint32_t unit, bool* out_checked, Arena* scratch, ImportResult* refusal)
{
    LinkFixups* fixups = &link->fixups;
    LinkAtoms* atoms = &link->atoms;
    const uint64_t count = entries.length / sizeof(Elf64_Rela);
    bool result = true;
    bool checked = true;
    if (entries.length % sizeof(Elf64_Rela) != 0 || count > UINT32_MAX || (count != 0 && entries.pointer == 0))
    {
        *refusal = import_fail(IMPORT_ERROR_BOUNDS, file_offset);
        checked = false;
        result = false;
    }
    else if (atom != 0 && count != 0)
    {
        const FixupId begin = fixups->count;
        const uint64_t length = scratch->length;
        const uint32_t room = fixups->capacity - begin;
        const uint32_t wide_room = fixups->wide_capacity - fixups->wide_count;
        const bool tight = count > room || count > wide_room;
        // The atom's earlier fixups: these follow them, in the table and in the atom.
        const uint32_t earlier = atoms->fixup_count[atom];
        uint64_t fields_end = 0;
        bool apart = false;
        if (earlier != 0)
        {
            const FixupId last = atoms->fixup_begin[atom] + earlier - 1;
            fields_end = (uint64_t)fixups->offset[last] + link_fixup_kinds[fixups->kind[last] & BUSTER_LINK_FIXUP_KIND].width;
            apart = last + 1 != begin;
        }
        ImportFixupColumns columns = {
            .offset = fixups->offset + begin,
            .target = fixups->target + begin,
            .addend = fixups->addend + begin,
            .kind = fixups->kind + begin,
            .elf_type = fixups->elf_type != 0 ? fixups->elf_type + begin : 0,
            .wide_addends = fixups->wide_addends + fixups->wide_count,
            .wide_base = fixups->wide_count,
        };
        bool pushed = true;
        if (tight)
        {
            columns.offset = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
            columns.target = BUSTER_ARENA_PUSH_ARRAY(scratch, SymbolId, count);
            columns.addend = BUSTER_ARENA_PUSH_ARRAY(scratch, int32_t, count);
            columns.kind = BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, count);
            columns.elf_type = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
            columns.wide_addends = BUSTER_ARENA_PUSH_ARRAY(scratch, int64_t, count);
            pushed = columns.offset != 0 && columns.target != 0 && columns.addend != 0 && columns.kind != 0 && columns.elf_type != 0 && columns.wide_addends != 0;
        }
        const bool unit_ok = check == 0 || atoms->unit[atom] == unit;
        const ImportFixupCheck* row_check = unit_ok ? check : 0;
        // The entries as the section has them, then, where their fields are out of order, their sorted copy.
        ImportVectorFixups pass = { 0 };
        const char* records = entries.pointer;
        uint64_t record_count = count;
        bool taken = pushed;
        bool sort = unordered;
        bool sorted = false;
        bool again = pushed;
        while (again)
        {
            if (sort)
            {
                const ImportSortedRelocations order = import_vector_sort_fixups(entries.pointer, count, scratch);
                records = order.entries;
                record_count = order.count;
                sorted = true;
                taken = order.entries != 0 && order.far == UINT64_MAX;
            }
            if (taken)
            {
                pass = import_vector_fixups(&columns, records, record_count, atoms->size[atom], atoms->bytes[atom], object->symbols, symbols->count, fields_end, kinds, row_check);
            }
            sort = taken && !sorted && pass.failed == 0 && pass.unordered != 0;
            again = sort;
        }
        // An atom takes fixups when it has bytes for them to patch, and more of them after its own.
        const bool unusable = pass.added != 0 && (atoms->bytes[atom] == 0 || apart);
        taken = taken && pass.failed == 0 && pass.unordered == 0 && pass.missing == 0 && !unusable && (!tight || (pass.added <= room && pass.wide <= wide_room));
        const uint32_t added = taken ? pass.added : 0;
        checked = taken && (added == 0 || (check != 0 && unit_ok && pass.binding_failed == 0));
        if (taken && tight)
        {
            // The fixups fit after all: into the table's columns.
            memcpy(fixups->offset + begin, columns.offset, (uint64_t)added * sizeof(*columns.offset));
            memcpy(fixups->target + begin, columns.target, (uint64_t)added * sizeof(*columns.target));
            memcpy(fixups->addend + begin, columns.addend, (uint64_t)added * sizeof(*columns.addend));
            memcpy(fixups->kind + begin, columns.kind, (uint64_t)added * sizeof(*columns.kind));
            if (fixups->elf_type != 0 && columns.elf_type != 0)
            {
                memcpy(fixups->elf_type + begin, columns.elf_type, (uint64_t)added * sizeof(*columns.elf_type));
            }
            memcpy(fixups->wide_addends + fixups->wide_count, columns.wide_addends, (uint64_t)pass.wide * sizeof(*columns.wide_addends));
        }
        if (taken && added != 0)
        {
            atoms->fixup_begin[atom] = earlier != 0 ? atoms->fixup_begin[atom] : begin;
            atoms->fixup_count[atom] = earlier + added;
        }
        if (taken)
        {
            fixups->count = begin + added;
            fixups->wide_count += pass.wide;
        }
        else
        {
            *refusal = pushed ? import_vector_relocations_refusal(link, symbols, object, atom, entries, file_offset, atoms->bytes[atom] == 0 || apart, fields_end, kinds, scratch) :
                                import_fail(IMPORT_ERROR_MEMORY, file_offset);
            result = false;
        }
        arena_pop_to(scratch, length);
    }
    if (out_checked != 0)
    {
        *out_checked = checked;
    }
    return result;
}

// One .rela section's entries as its atom's fixups (import_vector_relocation_entries, which `unordered` is for), with
// what it refuses worded in `refusal` as import_relocations words it. Returns whether it took them all. Out of line:
// import_vector_relocation_sections calls it for the sections out of the ordinary alone.
static __attribute__((noinline)) bool import_vector_relocations(Link* link, const ImportElf* elf, const ImportSymbols* symbols, uint32_t index, const ImportObject* object, bool unordered,
                                                                __m512i kinds, const ImportFixupCheck* check, uint32_t unit, bool* out_checked, Arena* scratch, ImportResult* refusal)
{
    const Elf64_Shdr header = import_section_header(elf, index);
    const uint64_t header_offset = elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr);
    uint64_t count = 0;
    const bool table = import_table(&header, sizeof(Elf64_Rela), &count) && count <= UINT32_MAX;
    bool result = true;
    if (!table || symbols->section == 0 || header.sh_link != symbols->section || header.sh_info == SHN_UNDEF || header.sh_info >= elf->section_count)
    {
        *refusal = import_fail(IMPORT_ERROR_BOUNDS, header_offset);
        if (out_checked != 0)
        {
            *out_checked = false;
        }
        result = false;
    }
    else
    {
        result = import_vector_relocation_entries(link, symbols, object, object->section_atoms[header.sh_info], import_section_bytes(elf, &header), header.sh_offset, unordered, kinds,
                                                  check, unit, out_checked, scratch, refusal);
    }
    if (!result && refusal->error == IMPORT_ERROR_MEMORY)
    {
        // An allocation failure is reported at the section's header.
        refusal->offset = header_offset;
    }
    else if (!result)
    {
        refusal->section = index;
    }
    return result;
}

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
        if (taken && pass->check != 0 && (!unit_ok || stored.binding_failed != 0))
        {
            pass->all_checked = false;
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

// The relocation pass: each of the object's .rela sections, `sections`, in section order
// (import_fixup_pass_relocations), until one is refused, which `refusal` then says. Out of line: the passes before it
// don't share its registers.
static __attribute__((noinline)) bool import_vector_relocation_sections(Link* link, const ImportElf* elf, const ImportSymbols* symbols, const uint32_t* sections, uint32_t section_count,
                                                                        const ImportObject* object, Arena* scratch, ImportResult* refusal)
{
    const __m512i kinds = import_kind_table();
    ImportFixupPass pass = import_fixup_pass_begin(link, elf, symbols, object);
    bool result = true;
    for (uint32_t i = 0; result && i < section_count; i += 1)
    {
        result = import_fixup_pass_relocations(&pass, link, elf, symbols, sections[i], object, kinds, scratch, refusal);
    }
    import_fixup_pass_end(&pass);
    return result;
}

// What import_object says of an object whose section names' table isn't one (`named` false), or whose sections the
// section pass refused (`refused`): what the reader that took the sections one at a time said first. A section whose
// contents are outside the file comes before the names' table, the names' table before the symbol table, and the
// symbol table before any section's name, alignment or class; so the headers are read again, eight at a time, for the
// first section outside the file and the lists of the symbol tables (`found`, made anew).
static __attribute__((noinline)) ImportResult import_object_sections_refusal(const ImportElf* elf, bool named, ImportVectorSections* found, ImportResult refused)
{
    const char* table = elf->bytes.pointer + elf->section_offset;
    const uint32_t count = elf->section_count;
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i file_bytes = _mm512_set1_epi64((long long)elf->bytes.length);
    uint32_t outside = 0;
    found->symbol_table_count = 0;
    found->extended_count = 0;
    for (uint32_t first = 0; outside == 0 && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH;
        const uint32_t active = import_lane_mask(n) & (first == 0 ? 0xfe : 0xff);
        __m512i rows[BUSTER_IMPORT_BATCH];
        __m512i words[BUSTER_IMPORT_BATCH];
        for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
        {
            rows[r] = _mm512_maskz_loadu_epi64(r < n ? 0xff : 0, table + (uint64_t)(first + (r < n ? r : 0)) * sizeof(Elf64_Shdr));
        }
        link_transpose_words(rows, words);
        const __m512i type = _mm512_srli_epi64(words[0], 32);
        const __m512i offset = words[3];
        const __m512i size = words[4];
        const uint32_t in_file = _mm512_cmple_epu64_mask(offset, file_bytes) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(file_bytes, offset));
        const uint32_t beyond = active & ~in_file & ~import_lanes_equal(type, SHT_NOBITS);
        const __m512i index = _mm512_add_epi64(lane_index, _mm512_set1_epi64(first));
        const uint32_t symbol_tables = active & import_lanes_equal(type, SHT_SYMTAB);
        const uint32_t extended = active & import_lanes_equal(type, SHT_SYMTAB_SHNDX);
        const uint32_t symbol_table_count = (uint32_t)__builtin_popcount(symbol_tables);
        const uint32_t extended_count = (uint32_t)__builtin_popcount(extended);
        import_store32_batch(found->symbol_tables + found->symbol_table_count, _mm512_maskz_compress_epi64((__mmask8)symbol_tables, index));
        import_store32_batch(found->extended + found->extended_count, _mm512_maskz_compress_epi64((__mmask8)extended, index));
        found->symbol_table_count += symbol_table_count;
        found->extended_count += extended_count;
        outside = beyond != 0 ? first + (uint32_t)__builtin_ctz(beyond) : 0;
    }
    ImportSymbols symbols;
    ImportResult result = refused;
    if (outside != 0)
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)outside * sizeof(Elf64_Shdr));
        result.section = outside;
    }
    else if (!named)
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shstrndx));
    }
    else
    {
        // The symbol table's failure, if it has one: *result is written then alone.
        import_vector_symbol_table(elf, found, &symbols, &result);
    }
    return result;
}

// Reads a relocatable object into the link: an atom for each section with a class, a symbol for each that names a
// place, a value or a reference, a fixup for each relocation, and its COMDAT groups. One reader, eight records at a
// time (see "Objects, eight records at a time" above), which reports what it refuses and where (#3453): the first
// section or symbol, in the file's order, or the first relocation of a section, in offset order, that it can't import,
// with the records of the ones before it left in the link's tables.
BUSTER_LINKER_ENTRY ImportResult import_object(Link* link, String8 bytes, uint32_t unit, uint8_t source, Arena* arena, ImportObject* object)
{
    ImportElf elf;
    ImportSymbols symbols = { 0 };
    ImportVectorSections found = { 0 };
    uint32_t names = 0;
    *object = (ImportObject){ 0 };
    ImportResult result = import_elf_header(&elf, bytes, ET_REL, &names, arena);
    Scratch scratch = scratch_begin(arena);
    if (result.error == IMPORT_ERROR_NONE)
    {
        object->section_atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, elf.section_count);
        found.symbol_tables = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_IMPORT_SECTION_LIST(elf.section_count));
        found.extended = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_IMPORT_SECTION_LIST(elf.section_count));
        found.relocations = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, BUSTER_IMPORT_SECTION_LIST(elf.section_count));
        if (object->section_atoms == 0 || found.symbol_tables == 0 || found.extended == 0 || found.relocations == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
        }
    }
    if (result.error == IMPORT_ERROR_NONE)
    {
        memset(object->section_atoms, 0, (uint64_t)elf.section_count * sizeof(AtomId));
        object->section_count = elf.section_count;
        const bool named = import_elf_names(&elf, names);
        if (!named || !import_vector_sections(link, &elf, unit, 0, 0, 0, false, object, &found, &result))
        {
            result = import_object_sections_refusal(&elf, named, &found, result);
        }
    }
    // Whether each pass took what it read: the passes' refusals are in `result`.
    bool taken = false;
    if (result.error == IMPORT_ERROR_NONE && import_vector_symbol_table(&elf, &found, &symbols, &result))
    {
        object->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, symbols.count);
        if (object->symbols == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
        }
        else
        {
            memset(object->symbols, 0, (uint64_t)symbols.count * sizeof(SymbolId));
            object->symbol_count = symbols.count;
            taken = import_vector_symbols(link, &elf, &symbols, unit, source, false, object, scratch.arena, &result);
        }
    }
    taken = taken && import_vector_relocation_sections(link, &elf, &symbols, found.relocations, found.relocation_count, object, scratch.arena, &result);
    // The groups, which few objects have, a section at a time.
    if (taken && found.grouped)
    {
        result = import_object_groups(&elf, &symbols, object, arena);
    }
    scratch_end(scratch);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Archives

#define BUSTER_IMPORT_ARCHIVE_MAGIC "!<arch>\n"
#define BUSTER_IMPORT_THIN_ARCHIVE_MAGIC "!<thin>\n"
#define BUSTER_IMPORT_ARCHIVE_HEADER_BYTES 60

// A member's name, from its header's field: up to the '/' that ends it (GNU), or from the long names' table for "/N".
// In a thin archive, "/N:M" names a member of another archive (GNU ar's when a regular archive is added to a thin one):
// the long name is that archive's path, and M is the member's header's offset in it, which *nested gets plus 1 (0 for
// any other name).
static bool import_archive_name(const char* field, String8 long_names, bool thin, String8* name, uint64_t* nested)
{
    bool result = true;
    *nested = 0;
    if (field[0] == '/' && field[1] >= '0' && field[1] <= '9')
    {
        // The offset's digits, in a thin archive maybe ':' and the member's digits, then spaces to the field's end.
        uint64_t offset = 0;
        uint64_t member = 0;
        uint32_t at = 1;
        uint32_t member_digits = 0;
        for (; at < 16 && field[at] >= '0' && field[at] <= '9'; at += 1)
        {
            offset = offset * 10 + (uint64_t)(field[at] - '0');
        }
        const bool reference = thin && at < 16 && field[at] == ':';
        at += reference ? 1 : 0;
        for (; reference && at < 16 && field[at] >= '0' && field[at] <= '9'; at += 1)
        {
            member = member * 10 + (uint64_t)(field[at] - '0');
            member_digits += 1;
        }
        bool spaces = true;
        bool slash = false;
        for (; at < 16; at += 1)
        {
            // GNU ar may end the field with '/' after the spaces, as it ends a name written in full.
            spaces = spaces && (field[at] == ' ' || (field[at] == '/' && !slash));
            slash = slash || field[at] == '/';
        }
        result = spaces && (!reference || member_digits != 0) && offset < long_names.length;
        *nested = result && reference ? member + 1 : 0;
        if (result)
        {
            const char* start = long_names.pointer + offset;
            const char* end = memchr(start, '\n', long_names.length - offset);
            result = end != 0 && end > start && end[-1] == '/';
            name->pointer = (char*)start;
            name->length = result ? (uint64_t)(end - 1 - start) : 0;
        }
    }
    else
    {
        const char* end = memchr(field, '/', 16);
        uint64_t length = end != 0 ? (uint64_t)(end - field) : 16;
        while (end == 0 && length > 0 && field[length - 1] == ' ')
        {
            length -= 1;
        }
        name->pointer = (char*)field;
        name->length = length;
        result = length != 0;
    }
    return result;
}

// The index of the member whose header is at `offset`, by binary search, or member_count if none is.
static uint32_t import_archive_member_at(const ImportArchive* archive, uint64_t offset)
{
    uint32_t low = 0;
    uint32_t high = archive->member_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        if (archive->members[middle].offset < offset)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < archive->member_count && archive->members[low].offset == offset ? low : archive->member_count;
}

static uint64_t import_big_endian(const char* bytes, uint32_t width)
{
    uint64_t result = 0;
    for (uint32_t i = 0; i < width; i += 1)
    {
        result = (result << 8) | (uint8_t)bytes[i];
    }
    return result;
}

// A size field of an archive header, ten bytes of digits followed by spaces, in one 16-byte load: false if it has no
// digit, or anything else. The digits' mask must be a run from the first byte and the rest spaces; the digits,
// right-aligned by a shuffle, become the number by multiply-adds of pairs, fours and eights (the 10, 100 and 10,000
// steps).
static bool import_archive_size(const char* field, uint64_t* value)
{
    const __mmask16 within = 0x3ff;
    const __m128i bytes = _mm_maskz_loadu_epi8(within, field);
    const __m128i values = _mm_sub_epi8(bytes, _mm_set1_epi8('0'));
    const uint32_t digits = _mm_mask_cmplt_epu8_mask(within, values, _mm_set1_epi8(10));
    const uint32_t spaces = _mm_mask_cmpeq_epi8_mask(within, bytes, _mm_set1_epi8(' '));
    const uint32_t count = (uint32_t)__builtin_popcount(digits);
    const bool result = (digits | spaces) == within && digits != 0 && (digits & (digits + 1)) == 0;
    // Position p of 16 takes digit p - (16 - count); a negative index, its top bit set, takes 0.
    const __m128i positions = _mm_sub_epi8(_mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), _mm_set1_epi8((char)(16 - count)));
    const __m128i aligned = _mm_shuffle_epi8(_mm_maskz_mov_epi8((__mmask16)digits, values), positions);
    const __m128i pairs = _mm_maddubs_epi16(aligned, _mm_setr_epi8(10, 1, 10, 1, 10, 1, 10, 1, 10, 1, 10, 1, 10, 1, 10, 1));
    const __m128i fours = _mm_madd_epi16(pairs, _mm_setr_epi16(100, 1, 100, 1, 100, 1, 100, 1));
    const __m128i eights = _mm_madd_epi16(_mm_packus_epi32(fours, fours), _mm_setr_epi16(10000, 1, 10000, 1, 10000, 1, 10000, 1));
    *value = (uint64_t)(uint32_t)_mm_cvtsi128_si32(eights) * 100000000ull + (uint32_t)_mm_extract_epi32(eights, 1);
    return result;
}

// A regular member's header at `at`, on its own: within the file with its bytes (a thin archive's member has none
// there), its size, and its name, not a special member's or a BSD one. *end is where the next header is.
static bool import_vector_member(String8 bytes, String8 long_names, uint64_t at, bool thin, ImportMember* member, uint64_t* end)
{
    const char* header = bytes.pointer + at;
    uint64_t size = 0;
    String8 name = { 0 };
    uint64_t nested = 0;
    bool result = import_within(bytes.length, at, BUSTER_IMPORT_ARCHIVE_HEADER_BYTES) && header[58] == '`' && header[59] == '\n' && import_archive_size(header + 48, &size) &&
                  (thin || import_within(bytes.length, at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, size));
    result = result && header[0] != '#' && !(header[0] == '/' && (header[1] == ' ' || header[1] == '/' || header[1] == 'S')) &&
             import_archive_name(header, long_names, thin, &name, &nested);
    const uint64_t length = thin ? 0 : size;
    if (result)
    {
        *member = (ImportMember){
            .name = name,
            .bytes = {
                .pointer = (char*)header + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES,
                .length = length,
            },
            .offset = at,
            .nested = nested,
        };
        *end = at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + length + (length & 1);
    }
    return result;
}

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

// Reads an archive's magic and its special members, at most three of them, into `specials` and `archive_index` (thin,
// the long names, whether it has an index and members); a special member's header that doesn't read fails at its
// offset. Never inlined, as import_archive_index_ordered isn't: inlined into the whole archive's reader, this parse cost the
// walk of the members after it 7 instructions a member (libc.a: 138.1 instructions an index entry against 135.5, and
// 32.3 to 32.5 cycles against 32.0 to 32.1 on the 9700X), and every reader then runs the code the gate measured.
static __attribute__((noinline)) ImportResult import_archive_specials(ImportArchiveIndex* archive_index, String8 bytes, ImportArchiveSpecials* specials)
{
    ImportResult result = { 0 };
    const uint64_t magic = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
    *archive_index = (ImportArchiveIndex){ 0 };
    const bool thin = bytes.length >= magic && memcmp(bytes.pointer, BUSTER_IMPORT_THIN_ARCHIVE_MAGIC, magic) == 0;
    if (!thin && (bytes.length < magic || memcmp(bytes.pointer, BUSTER_IMPORT_ARCHIVE_MAGIC, magic) != 0))
    {
        result = import_fail(IMPORT_ERROR_FORMAT, 0);
    }
    archive_index->thin = thin;
    String8 table = { 0 };
    String8 long_names = { 0 };
    uint32_t width = 0;
    uint64_t table_offset = 0;
    uint64_t offset = magic;
    bool special = true;
    for (uint32_t step = 0; result.error == IMPORT_ERROR_NONE && special && step < 3 && offset < bytes.length; step += 1)
    {
        // The first header without a special member's name ends the special ones; a regular member's header is checked
        // when the member is read.
        const char* header = bytes.pointer + offset;
        const String8 field = {
            .pointer = (char*)header,
            .length = import_within(bytes.length, offset, 16) ? 16 : 0,
        };
        const bool index32 = import_starts_with(field, "/ ");
        const bool index64 = import_starts_with(field, "/SYM64/ ");
        const bool names = import_starts_with(field, "// ");
        special = index32 || index64 || names;
        uint64_t size = 0;
        const bool valid = !special || (import_within(bytes.length, offset, BUSTER_IMPORT_ARCHIVE_HEADER_BYTES) && header[58] == '`' && header[59] == '\n' &&
                                        import_archive_size(header + 48, &size) && import_within(bytes.length, offset + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, size));
        const String8 data = {
            .pointer = (char*)header + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES,
            .length = size,
        };
        if (!valid)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, offset);
        }
        else if (special)
        {
            table = index32 || index64 ? data : table;
            table_offset = index32 || index64 ? offset : table_offset;
            width = index32 ? 4 : index64 ? 8 : width;
            long_names = names ? data : long_names;
            offset += BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + size + (size & 1);
        }
    }
    archive_index->long_names = long_names;
    archive_index->indexed = width != 0;
    archive_index->members = offset < bytes.length;
    *specials = (ImportArchiveSpecials){
        .table = table,
        .width = width,
        .table_offset = table_offset,
        .first_member = offset,
    };
    return result;
}

// An index of a symbol or more in archive order, as ar writes it: the symbols, each with its member's rank among the
// indexed members. Anything else is import_archive_index_sorted's.
static __attribute__((noinline)) bool import_archive_index_ordered(ImportArchiveIndex* archive_index, const ImportArchiveSpecials* specials, Arena* arena)
{
    const String8 index = specials->table;
    const uint32_t width = specials->width;
    const uint64_t count = width != 0 && index.length >= width ? import_big_endian(index.pointer, width) : 0;
    // An index of at least one symbol.
    bool result = width != 0 && count != 0 && count <= (index.length - width) / width && count <= UINT32_MAX;
    Scratch scratch = scratch_begin(arena);
    uint32_t* ranks = result ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, count) : 0;
    archive_index->member_offsets = result ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count) : 0;
    archive_index->symbols = result ? BUSTER_ARENA_PUSH_ARRAY(arena, ImportArchiveSymbol, count) : 0;
    result = result && ranks != 0 && archive_index->member_offsets != 0 && archive_index->symbols != 0;
    const __m256i reverse32 = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
    const __m512i reverse64 = _mm512_broadcast_i32x4(_mm_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8));
    const char* table = index.pointer + width;
    // In archive order, and the indexed members: each offset where it changes, ranked by an expand of the changes and a
    // prefix maximum.
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    __m512i previous = _mm512_set1_epi64(-1);
    __m512i last_rank = _mm512_set1_epi64(-1);
    uint32_t indexed = 0;
    uint32_t failed = 0;
    for (uint64_t first = 0; result && failed == 0 && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = (uint32_t)(count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH);
        const __mmask8 loaded = (__mmask8)import_lane_mask(n);
        __m512i lanes;
        if (width == 4)
        {
            const __m256i words = _mm256_maskz_loadu_epi32(loaded, table + first * 4);
            lanes = _mm512_cvtepu32_epi64(_mm256_shuffle_epi8(words, reverse32));
        }
        else
        {
            lanes = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi64(loaded, table + first * 8), reverse64);
        }
        // Each lane against the one before it, the last batch's last for lane 0; the first offset has none before it.
        const __m512i before = _mm512_alignr_epi64(lanes, previous, 7);
        const uint32_t compared = loaded & (first == 0 ? 0xfe : 0xff);
        const uint32_t changes = (_mm512_cmpneq_epi64_mask(lanes, before) & compared) | (first == 0 ? 1u : 0u);
        failed |= _mm512_cmplt_epu64_mask(lanes, before) & compared;
        const uint32_t new_members = (uint32_t)__builtin_popcount(changes);
        // The prefix maximum within the vector (shifts by 1, 2 and 4 lanes), then the last batch's rank, which the shifts
        // bring only into some lanes.
        const __m512i none = _mm512_set1_epi64(-1);
        __m512i rank = _mm512_mask_mov_epi64(none, (__mmask8)changes, _mm512_maskz_expand_epi64((__mmask8)changes, _mm512_add_epi64(lane_index, _mm512_set1_epi64(indexed))));
        rank = _mm512_max_epi64(rank, _mm512_alignr_epi64(rank, none, 7));
        rank = _mm512_max_epi64(rank, _mm512_alignr_epi64(rank, none, 6));
        rank = _mm512_max_epi64(rank, _mm512_alignr_epi64(rank, none, 4));
        rank = _mm512_max_epi64(rank, last_rank);
        import_store32(ranks + first, rank, n);
        import_store64(archive_index->member_offsets + indexed, _mm512_maskz_compress_epi64((__mmask8)changes, lanes), new_members);
        indexed += new_members;
        previous = _mm512_permutexvar_epi64(_mm512_set1_epi64(n - 1), lanes);
        last_rank = _mm512_permutexvar_epi64(_mm512_set1_epi64(n - 1), rank);
    }
    result = result && failed == 0;
    archive_index->member_count = result ? indexed : 0;
    // The names after the offsets, split at their NULs, 64 bytes at a time.
    const String8 names = {
        .pointer = index.pointer + width + count * width,
        .length = result ? index.length - width - count * width : 0,
    };
    uint64_t name_start = 0;
    uint32_t named = 0;
    for (uint64_t first = 0; result && named < count && first < names.length; first += 64)
    {
        const uint64_t remaining = names.length - first;
        const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(remaining < 64 ? remaining : 64));
        const __m512i block = _mm512_maskz_loadu_epi8(loaded, names.pointer + first);
        uint64_t nuls = _mm512_mask_testn_epi8_mask(loaded, block, block);
        while (nuls != 0 && named < count)
        {
            const uint64_t end = first + _tzcnt_u64(nuls);
            archive_index->symbols[named] = (ImportArchiveSymbol){
                .name = {
                    .pointer = names.pointer + name_start,
                    .length = end - name_start,
                },
                .member = ranks[named],
            };
            name_start = end + 1;
            named += 1;
            nuls &= nuls - 1;
        }
    }
    result = result && named == count;
    archive_index->symbol_count = result ? (uint32_t)count : 0;
    archive_index->member_count = result ? archive_index->member_count : 0;
    scratch_end(scratch);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Archives' indices alone
//
// A link that loads only the members it needs reads an archive's symbol index and nothing else up front: reading every
// member's header, as import_archive does, touches a page of the file per member (2,231 of glibc's libc.a's), where the
// index is a few pages at the start. An index of a symbol or more in archive order, as ar writes it, is read by
// import_archive_index_ordered (the offsets byte-swapped eight at a time, vpshufb, and ranked by an expand of their
// changes and a prefix maximum, the names split at their NULs 64 bytes at a time). Any other archive
// is import_archive_index_sorted's: one without an index or with an empty one (glibc's libdl.a and libpthread.a are an
// archive's magic and nothing else), an index out of archive order, which it sorts, and a damaged one. A member's
// header is read when it is loaded.

// One layer of a sorting network over 8 pairs of a key and a payload: each lane against its partner (`partners`), the
// lanes of `lower` taking the pair of the smaller key of the two and the others the larger's. The keys go by a minimum
// and a maximum, which the next layer waits for; the payloads follow by the keys' compare. Equal keys keep their own
// payloads.
static void import_sort_layer(__m512i* keys, __m512i* payloads, __m512i partners, __mmask8 lower)
{
    const __m512i other_keys = _mm512_permutexvar_epi64(partners, *keys);
    const __m512i other_payloads = _mm512_permutexvar_epi64(partners, *payloads);
    const __mmask8 take = (__mmask8)(_mm512_mask_cmplt_epu64_mask(lower, other_keys, *keys) | _mm512_mask_cmpgt_epu64_mask((__mmask8)~lower, other_keys, *keys));
    *keys = _mm512_mask_min_epu64(_mm512_max_epu64(*keys, other_keys), lower, *keys, other_keys);
    *payloads = _mm512_mask_mov_epi64(*payloads, take, other_payloads);
}

// The last layers of a bitonic network of 8: lanes 4, 2 and 1 apart. They sort 8 pairs that rise and then fall, or fall
// and then rise.
static void import_sort_halves(__m512i* keys, __m512i* payloads)
{
    import_sort_layer(keys, payloads, _mm512_setr_epi64(4, 5, 6, 7, 0, 1, 2, 3), 0x0f);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(2, 3, 0, 1, 6, 7, 4, 5), 0x33);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(1, 0, 3, 2, 5, 4, 7, 6), 0x55);
}

// Sorts 8 pairs: a bitonic network's six layers.
static void import_sort_block(__m512i* keys, __m512i* payloads)
{
    import_sort_layer(keys, payloads, _mm512_setr_epi64(1, 0, 3, 2, 5, 4, 7, 6), 0x55);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(3, 2, 1, 0, 7, 6, 5, 4), 0x33);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(1, 0, 3, 2, 5, 4, 7, 6), 0x55);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(7, 6, 5, 4, 3, 2, 1, 0), 0x0f);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(2, 3, 0, 1, 6, 7, 4, 5), 0x33);
    import_sort_layer(keys, payloads, _mm512_setr_epi64(1, 0, 3, 2, 5, 4, 7, 6), 0x55);
}

// Two sorted blocks of 8 pairs into the 8 smallest of the 16, sorted, and the 8 largest, sorted: each lane of one
// against the other block reversed, then each half's last layers.
static void import_sort_merge(__m512i* low_keys, __m512i* low_payloads, __m512i* high_keys, __m512i* high_payloads)
{
    const __m512i reverse = _mm512_setr_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i other_keys = _mm512_permutexvar_epi64(reverse, *high_keys);
    const __m512i other_payloads = _mm512_permutexvar_epi64(reverse, *high_payloads);
    const __mmask8 less = _mm512_cmplt_epu64_mask(other_keys, *low_keys);
    *high_keys = _mm512_max_epu64(*low_keys, other_keys);
    *high_payloads = _mm512_mask_mov_epi64(other_payloads, less, *low_payloads);
    *low_keys = _mm512_min_epu64(*low_keys, other_keys);
    *low_payloads = _mm512_mask_mov_epi64(*low_payloads, less, other_payloads);
    import_sort_halves(low_keys, low_payloads);
    import_sort_halves(high_keys, high_payloads);
}

// Sorts by key `blocks` blocks of 8 pairs, each block already sorted (import_sort_block): runs of blocks are merged,
// twice as long each pass, 8 pairs a step: the two runs' next blocks are merged in registers, the lower half goes out,
// and the block that takes its place is the next one of the run whose next key is smaller. Each pass goes from one pair
// of buffers to the other; whether the sorted pairs are in the spare ones.
static bool import_sort_pairs(uint64_t* keys, uint64_t* payloads, uint64_t* spare_keys, uint64_t* spare_payloads, uint64_t blocks)
{
    uint64_t* from_keys = keys;
    uint64_t* from_payloads = payloads;
    uint64_t* to_keys = spare_keys;
    uint64_t* to_payloads = spare_payloads;
    for (uint64_t width = 1; width < blocks; width *= 2)
    {
        for (uint64_t start = 0; start < blocks; start += 2 * width)
        {
            const uint64_t middle = start + width < blocks ? start + width : blocks;
            const uint64_t end = start + 2 * width < blocks ? start + 2 * width : blocks;
            if (middle == end)
            {
                // A run without another to merge with.
                memcpy(to_keys + start * 8, from_keys + start * 8, (end - start) * 8 * sizeof(uint64_t));
                memcpy(to_payloads + start * 8, from_payloads + start * 8, (end - start) * 8 * sizeof(uint64_t));
            }
            else
            {
                uint64_t left = start + 1;
                uint64_t right = middle + 1;
                __m512i low_keys = _mm512_loadu_si512(from_keys + start * 8);
                __m512i low_payloads = _mm512_loadu_si512(from_payloads + start * 8);
                __m512i high_keys = _mm512_loadu_si512(from_keys + middle * 8);
                __m512i high_payloads = _mm512_loadu_si512(from_payloads + middle * 8);
                for (uint64_t out = start; out + 1 < end; out += 1)
                {
                    import_sort_merge(&low_keys, &low_payloads, &high_keys, &high_payloads);
                    _mm512_storeu_si512(to_keys + out * 8, low_keys);
                    _mm512_storeu_si512(to_payloads + out * 8, low_payloads);
                    if (out + 2 < end)
                    {
                        const bool take_left = right == end || (left != middle && from_keys[left * 8] <= from_keys[right * 8]);
                        const uint64_t next = take_left ? left : right;
                        left += take_left ? 1 : 0;
                        right += take_left ? 0 : 1;
                        low_keys = _mm512_loadu_si512(from_keys + next * 8);
                        low_payloads = _mm512_loadu_si512(from_payloads + next * 8);
                    }
                }
                _mm512_storeu_si512(to_keys + (end - 1) * 8, high_keys);
                _mm512_storeu_si512(to_payloads + (end - 1) * 8, high_payloads);
            }
        }
        uint64_t* swap_keys = from_keys;
        from_keys = to_keys;
        to_keys = swap_keys;
        uint64_t* swap_payloads = from_payloads;
        from_payloads = to_payloads;
        to_payloads = swap_payloads;
    }
    return from_keys != keys;
}

// An archive's index whatever it is, where import_archive_index_ordered reads only an index of a symbol or more in
// archive order: no index or an empty one (no symbols, no members), an index out of archive order, and a damaged
// one, which fails at what is wrong. The offsets are byte-swapped 8 at a time and sorted with their symbols' places
// (import_sort_block, import_sort_pairs); the indexed members are the sorted offsets where they change, compressed, and a symbol's member
// is its offset's rank among them, the count of changes up to it; the names are split at their NULs 64 bytes at a
// time.
static ImportResult import_archive_index_sorted(ImportArchiveIndex* index, const ImportArchiveSpecials* specials, Arena* arena)
{
    ImportResult result = { 0 };
    const String8 table = specials->table;
    const uint32_t width = specials->width;
    const uint64_t table_offset = specials->table_offset;
    index->symbols = 0;
    index->symbol_count = 0;
    index->member_offsets = 0;
    index->member_count = 0;
    const uint64_t count = width != 0 && table.length >= width ? import_big_endian(table.pointer, width) : 0;
    if (width != 0 && (table.length < width || count > (table.length - width) / width || count > UINT32_MAX))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, table_offset);
    }
    if (result.error == IMPORT_ERROR_NONE && count != 0)
    {
        Scratch scratch = scratch_begin(arena);
        // The offsets, their symbols' places and a spare of each, and the symbols' ranks, in whole blocks of 8.
        const uint64_t blocks = (count + 7) / 8;
        uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, blocks * 8 * 5);
        uint64_t* places = keys != 0 ? keys + blocks * 8 : 0;
        uint64_t* spare_keys = keys != 0 ? keys + blocks * 8 * 2 : 0;
        uint64_t* spare_places = keys != 0 ? keys + blocks * 8 * 3 : 0;
        uint32_t* ranks = keys != 0 ? (uint32_t*)(keys + blocks * 8 * 4) : 0;
        index->symbols = BUSTER_ARENA_PUSH_ARRAY(arena, ImportArchiveSymbol, count);
        index->member_offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count);
        if (keys == 0 || index->symbols == 0 || index->member_offsets == 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
        }
        const __m256i reverse32 = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
        const __m512i reverse64 = _mm512_broadcast_i32x4(_mm_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8));
        const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
        const __m512i none = _mm512_set1_epi64(-1);
        const char* entries = table.pointer + width;
        // Each block's offsets with their symbols' places, sorted in the register. The last block's lanes past the count
        // repeat its first offset, which adds no member, at places past the symbols'.
        for (uint64_t first = 0; result.error == IMPORT_ERROR_NONE && first < count; first += BUSTER_IMPORT_BATCH)
        {
            const uint32_t n = (uint32_t)(count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH);
            const __mmask8 loaded = (__mmask8)import_lane_mask(n);
            __m512i lanes;
            if (width == 4)
            {
                const __m256i words = _mm256_maskz_loadu_epi32(loaded, entries + first * 4);
                lanes = _mm512_cvtepu32_epi64(_mm256_shuffle_epi8(words, reverse32));
            }
            else
            {
                lanes = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi64(loaded, entries + first * 8), reverse64);
            }
            __m512i block_keys = _mm512_mask_mov_epi64(_mm512_broadcastq_epi64(_mm512_castsi512_si128(lanes)), loaded, lanes);
            __m512i block_places = _mm512_add_epi64(lane_index, _mm512_set1_epi64((int64_t)first));
            import_sort_block(&block_keys, &block_places);
            _mm512_storeu_si512(keys + first, block_keys);
            _mm512_storeu_si512(places + first, block_places);
        }
        const bool spare = result.error == IMPORT_ERROR_NONE && import_sort_pairs(keys, places, spare_keys, spare_places, blocks);
        const uint64_t* sorted_keys = spare ? spare_keys : keys;
        const uint64_t* sorted_places = spare ? spare_places : places;
        // The indexed members: each sorted offset where it changes; a symbol's member is the count of changes up to its
        // offset, less one: the changes' mask in each lane, cut to the lanes up to it and counted. Whole blocks: the
        // lanes past the count are among their offset's others.
        const __m512i lanes_up_to = _mm512_setr_epi64(1, 3, 7, 15, 31, 63, 127, 255);
        __m512i previous = none;
        uint32_t members = 0;
        for (uint64_t first = 0; result.error == IMPORT_ERROR_NONE && first < count; first += BUSTER_IMPORT_BATCH)
        {
            const __m512i lanes = _mm512_loadu_si512(sorted_keys + first);
            const __m512i before = _mm512_alignr_epi64(lanes, previous, 7);
            const uint32_t changes = (_mm512_cmpneq_epi64_mask(lanes, before) & (first == 0 ? 0xfe : 0xff)) | (first == 0 ? 1u : 0u);
            const uint32_t new_members = (uint32_t)__builtin_popcount(changes);
            const __m512i rank = _mm512_add_epi64(_mm512_popcnt_epi64(_mm512_and_si512(_mm512_set1_epi64(changes), lanes_up_to)), _mm512_set1_epi64((int64_t)members - 1));
            import_store64(index->member_offsets + members, _mm512_maskz_compress_epi64((__mmask8)changes, lanes), new_members);
            // Each lane's rank to its symbol's place: a store a lane, which a scatter of 8 would not beat.
            uint64_t lane_ranks[8];
            _mm512_storeu_si512(lane_ranks, rank);
            for (uint32_t lane = 0; lane < 8; lane += 1)
            {
                ranks[sorted_places[first + lane]] = (uint32_t)lane_ranks[lane];
            }
            members += new_members;
            previous = _mm512_permutexvar_epi64(_mm512_set1_epi64(7), lanes);
        }
        // The names after the offsets, split at their NULs, 64 bytes at a time.
        const String8 names = {
            .pointer = table.pointer + width + count * width,
            .length = result.error == IMPORT_ERROR_NONE ? table.length - width - count * width : 0,
        };
        uint64_t name_start = 0;
        uint32_t named = 0;
        for (uint64_t first = 0; named < count && first < names.length; first += 64)
        {
            const uint64_t remaining = names.length - first;
            const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(remaining < 64 ? remaining : 64));
            const __m512i block = _mm512_maskz_loadu_epi8(loaded, names.pointer + first);
            uint64_t nuls = _mm512_mask_testn_epi8_mask(loaded, block, block);
            while (nuls != 0 && named < count)
            {
                const uint64_t end = first + _tzcnt_u64(nuls);
                index->symbols[named] = (ImportArchiveSymbol){
                    .name = {
                        .pointer = names.pointer + name_start,
                        .length = end - name_start,
                    },
                    .member = ranks[named],
                };
                name_start = end + 1;
                named += 1;
                nuls &= nuls - 1;
            }
        }
        if (result.error == IMPORT_ERROR_NONE && named != count)
        {
            // The first symbol whose name the table doesn't hold.
            result = import_fail(IMPORT_ERROR_BOUNDS, table_offset);
            result.symbol = named;
        }
        index->member_count = result.error == IMPORT_ERROR_NONE ? members : 0;
        index->symbol_count = result.error == IMPORT_ERROR_NONE ? (uint32_t)count : 0;
        scratch_end(scratch);
    }
    return result;
}

static ImportResult import_archive_lazy(ImportArchiveIndex* index, String8 bytes, Arena* arena)
{
    const uint64_t length = arena->length;
    ImportArchiveSpecials specials;
    ImportResult result = import_archive_specials(index, bytes, &specials);
    if (result.error == IMPORT_ERROR_NONE && !import_archive_index_ordered(index, &specials, arena))
    {
        arena_pop_to(arena, length);
        result = import_archive_index_sorted(index, &specials, arena);
    }
    return result;
}

static ImportResult import_archive_member(ImportMember* member, String8 bytes, const ImportArchiveIndex* index, uint32_t rank)
{
    const uint64_t at = rank < index->member_count ? index->member_offsets[rank] : bytes.length;
    uint64_t end = 0;
    ImportResult result = { 0 };
    *member = (ImportMember){ 0 };
    if (!import_vector_member(bytes, index->long_names, at, index->thin, member, &end))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, at);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Whole archives
//
// Every member, for --whole-archive and the runtime's archives. The symbol index lists the header offset of each member
// that defines a global symbol: those members' headers are read on their own, from the index's offsets in ascending
// order (import_archive_index_ordered's, or import_archive_index_sorted's of an index out of archive order), rather
// than by walking the chain of headers from the start, and from each one only the members up to the next indexed one
// are walked, the members without a global symbol (122 of glibc 2.39's libc.a's 2,211, none of libc_nonshared.a's). An
// archive without an index is walked from its first member. Each header's size is parsed in a vector
// (import_archive_size). import_vector_member reads a regular member's header, and what it leaves is
// import_archive_other's: a special member past the first ones (the archive's index is the file's last, and a member's
// long name is in the last table before it, or in the file's last when none is before it), a name that starts as a
// special member's does, a name the long names' table doesn't hold and a header that doesn't read. A header that
// doesn't read, anywhere in the file, is reported before a name that doesn't, and that before the index: its first
// entry without a name or whose offset is not a member's header.

// What a walk of an archive's headers has met besides its regular members, and what it hands the readers out of line.
// Nothing of it is made before the first of them needs it (`begun`; the index's result is the reader's own): an
// archive as ar writes it never does.
typedef struct ImportArchiveWalk ImportArchiveWalk;
struct ImportArchiveWalk
{
    bool begun;
    // The index's own result: a header or a name that doesn't read is reported before it.
    ImportResult index_result;
    // The long names' table in force, and whether there is one yet.
    String8 long_names;
    bool named;
    // When the first table is past members: how many, whose long names are in the file's last table.
    uint64_t unnamed;
    bool renamed;
    // The symbol index, the file's last: its bytes, its numbers' width (0 without one) and its header's offset; and
    // whether it is past the first special members.
    String8 table;
    uint32_t width;
    uint64_t table_offset;
    bool reindexed;
    // The first member whose name doesn't read, before there is a table and with one: its header's offset, or
    // UINT64_MAX.
    uint64_t unnamed_failure;
    uint64_t named_failure;
    // The header that doesn't read.
    ImportResult failure;
    // The loop's own, copied here for a call and back after it, so that they stay in registers in the loop: where
    // import_archive_other reads and how many members there are; and for import_archive_settle whether the walk
    // reached the file's end, each indexed member's place, how many indexed offsets are no member's, and the arena's
    // length before the index.
    uint64_t cursor;
    uint64_t member_count;
    bool walking;
    uint32_t* places;
    uint32_t strays;
    uint64_t start;
};

static void import_archive_walk_begin(ImportArchiveWalk* walk, const ImportArchiveIndex* index, const ImportArchiveSpecials* specials)
{
    if (!walk->begun)
    {
        walk->begun = true;
        walk->long_names = index->long_names;
        walk->named = index->long_names.pointer != 0;
        walk->unnamed = 0;
        walk->renamed = false;
        walk->table = specials->table;
        walk->width = specials->width;
        walk->table_offset = specials->table_offset;
        walk->reindexed = false;
        walk->unnamed_failure = UINT64_MAX;
        walk->named_failure = UINT64_MAX;
        walk->failure = (ImportResult){ 0 };
    }
}

// The header at walk->cursor, which import_vector_member left: a special member past the first ones, which the walk
// takes in; a member, added to `members`, whose name starts as a special member's does or doesn't read (recorded: a
// header that doesn't read later in the file is reported first); or a header that doesn't read, the walk's failure.
// Whether the walk goes on, at walk->cursor.
static __attribute__((noinline)) bool import_archive_other(ImportArchiveWalk* walk, const ImportArchiveIndex* index, const ImportArchiveSpecials* specials, String8 bytes, ImportMember* members)
{
    import_archive_walk_begin(walk, index, specials);
    const bool thin = index->thin;
    const uint64_t at = walk->cursor;
    const char* header = bytes.pointer + at;
    const bool header_fits = import_within(bytes.length, at, BUSTER_IMPORT_ARCHIVE_HEADER_BYTES);
    const String8 field = {
        .pointer = (char*)header,
        .length = header_fits ? 16 : 0,
    };
    const bool index32 = import_starts_with(field, "/ ");
    const bool index64 = import_starts_with(field, "/SYM64/ ");
    const bool names = import_starts_with(field, "// ");
    // A thin archive's special members have their bytes after their headers, and its regular members only their headers.
    const bool inline_bytes = !thin || index32 || index64 || names;
    uint64_t size = 0;
    bool result = header_fits && header[58] == '`' && header[59] == '\n' && import_archive_size(header + 48, &size) &&
                  (!inline_bytes || import_within(bytes.length, at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES, size));
    if (!result)
    {
        walk->failure = import_fail(IMPORT_ERROR_BOUNDS, at);
    }
    else if (import_starts_with(field, "#1/"))
    {
        walk->failure = import_fail(IMPORT_ERROR_UNSUPPORTED, at);
        result = false;
    }
    else
    {
        const String8 data = {
            .pointer = (char*)header + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES,
            .length = inline_bytes ? size : 0,
        };
        if (index32 || index64)
        {
            walk->table = data;
            walk->width = index32 ? 4 : 8;
            walk->table_offset = at;
            walk->reindexed = true;
        }
        else if (names)
        {
            walk->unnamed = walk->named ? walk->unnamed : walk->member_count;
            walk->renamed = walk->renamed || !walk->named;
            walk->long_names = data;
            walk->named = true;
        }
        else
        {
            String8 name = { 0 };
            uint64_t nested = 0;
            if (!import_archive_name(header, walk->long_names, thin, &name, &nested))
            {
                uint64_t* failure = walk->named ? &walk->named_failure : &walk->unnamed_failure;
                *failure = *failure == UINT64_MAX ? at : *failure;
            }
            members[walk->member_count] = (ImportMember){
                .name = name,
                .bytes = data,
                .offset = at,
                .nested = nested,
            };
            walk->member_count += 1;
        }
        // Members start at even offsets: one padding byte after an odd size.
        walk->cursor = at + BUSTER_IMPORT_ARCHIVE_HEADER_BYTES + data.length + (data.length & 1);
    }
    return result;
}

// An archive whose index is past its first special members: the index again, from the file's last, and each of its
// members' place among the walked ones (UINT32_MAX and a stray for an offset that is none's header).
static ImportResult import_archive_reindex(ImportArchiveIndex* index, ImportArchiveWalk* walk, const ImportArchive* walked, Arena* arena, Arena* scratch)
{
    const ImportArchiveSpecials last = {
        .table = walk->table,
        .width = walk->width,
        .table_offset = walk->table_offset,
    };
    arena_pop_to(arena, walk->start);
    ImportResult result = { 0 };
    if (!import_archive_index_ordered(index, &last, arena))
    {
        arena_pop_to(arena, walk->start);
        result = import_archive_index_sorted(index, &last, arena);
    }
    uint32_t* found = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)index->member_count + 1);
    uint32_t missing = 0;
    if (found == 0)
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    for (uint32_t rank = 0; found != 0 && rank < index->member_count; rank += 1)
    {
        const uint32_t member = import_archive_member_at(walked, index->member_offsets[rank]);
        found[rank] = member != walked->member_count ? member : UINT32_MAX;
        missing += member != walked->member_count ? 0 : 1;
    }
    walk->places = found;
    walk->strays = missing;
    return result;
}

// The first of an index's first `limit` entries whose offset is not a member's header, or `limit` when each is one's:
// the entry an index that doesn't account for itself is reported at.
static uint32_t import_archive_first_stray(const ImportArchive* archive, String8 table, uint32_t width, uint32_t limit)
{
    uint32_t result = 0;
    while (result < limit && import_archive_member_at(archive, import_big_endian(table.pointer + width + (uint64_t)result * width, width)) != archive->member_count)
    {
        result += 1;
    }
    return result;
}

// What a walk leaves to settle before its members are the archive's, when it met a header import_archive_other read,
// or its index doesn't account for itself: the header that doesn't read; the file's last index, when it is past the
// first special members; the names of the members before the first long names' table, from the file's last; then the
// first name that doesn't read (the members before a table are before the others) and the index's own error, at its
// first entry without a name or, before it, the first whose offset is not a member's header.
static __attribute__((noinline)) ImportResult import_archive_settle(ImportArchiveWalk* walk, ImportArchiveIndex* index, const ImportArchiveSpecials* specials, String8 bytes, ImportMember* members, Arena* arena, Arena* scratch)
{
    import_archive_walk_begin(walk, index, specials);
    ImportResult result = { 0 };
    if (!walk->walking)
    {
        result = walk->failure;
    }
    else if (walk->member_count > UINT32_MAX)
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, 0);
    }
    else
    {
        const ImportArchive walked = {
            .members = members,
            .member_count = (uint32_t)walk->member_count,
        };
        if (walk->reindexed)
        {
            walk->index_result = import_archive_reindex(index, walk, &walked, arena, scratch);
        }
        if (walk->renamed)
        {
            walk->unnamed_failure = UINT64_MAX;
            for (uint64_t m = 0; m < walk->unnamed; m += 1)
            {
                ImportMember* member = &members[m];
                const bool named = import_archive_name(bytes.pointer + member->offset, walk->long_names, index->thin, &member->name, &member->nested);
                walk->unnamed_failure = named || walk->unnamed_failure != UINT64_MAX ? walk->unnamed_failure : member->offset;
            }
        }
        const uint64_t unnamed = walk->unnamed_failure < walk->named_failure ? walk->unnamed_failure : walk->named_failure;
        const ImportResult index_result = walk->index_result;
        if (unnamed != UINT64_MAX)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, unnamed);
        }
        else if (index_result.error == IMPORT_ERROR_MEMORY)
        {
            result = index_result;
        }
        else if (index_result.error != IMPORT_ERROR_NONE || walk->strays != 0)
        {
            const uint32_t limit = index_result.error != IMPORT_ERROR_NONE ? index_result.symbol : index->symbol_count;
            result = import_fail(IMPORT_ERROR_BOUNDS, walk->table_offset);
            result.symbol = import_archive_first_stray(&walked, walk->table, walk->width, limit);
        }
    }
    return result;
}

// An archive of more than its magic.
static ImportResult import_archive_members(ImportArchive* archive, String8 bytes, Arena* arena)
{
    *archive = (ImportArchive){ 0 };
    ImportArchiveIndex index;
    ImportArchiveSpecials specials;
    ImportArchiveWalk walk;
    walk.begun = false;
    walk.index_result = (ImportResult){ 0 };
    walk.start = arena->length;
    ImportResult result = import_archive_specials(&index, bytes, &specials);
    // An archive without an index has no symbols and no indexed members, as import_archive_specials leaves them.
    if (result.error == IMPORT_ERROR_NONE && specials.width != 0 && !import_archive_index_ordered(&index, &specials, arena))
    {
        arena_pop_to(arena, walk.start);
        walk.index_result = import_archive_index_sorted(&index, &specials, arena);
    }
    const bool thin = index.thin;
    archive->thin = thin;
    // Into scratch memory first, as many members as there is room for after the special ones, each a header's bytes at
    // least, then the exact count into the arena; places[j] is the member that indexed offset j is.
    Scratch scratch = scratch_begin(arena);
    const uint64_t first_member = specials.first_member;
    const uint64_t most = (first_member < bytes.length ? (bytes.length - first_member) / BUSTER_IMPORT_ARCHIVE_HEADER_BYTES : 0) + 1;
    ImportMember* members = result.error == IMPORT_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ImportMember, most) : 0;
    uint32_t* places = members != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)index.member_count + 1) : 0;
    if (result.error == IMPORT_ERROR_NONE && places == 0)
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    else if (result.error == IMPORT_ERROR_NONE)
    {
        const uint64_t* member_offsets = index.member_offsets;
        // The indexed offsets are ascending: the ones past the file, which are no member's, are the last.
        uint32_t indexed = index.member_count;
        uint32_t strays = 0;
        while (indexed != 0 && member_offsets[indexed - 1] >= bytes.length)
        {
            indexed -= 1;
            places[indexed] = UINT32_MAX;
            strays += 1;
        }
        String8 long_names = index.long_names;
        uint64_t member_count = 0;
        uint64_t cursor = first_member;
        bool walking = true;
        // Each indexed member's header on its own, and the members before the next indexed one walked: none, unless a
        // member has no global symbol.
        for (uint32_t j = 0; walking && j <= indexed; j += 1)
        {
            const uint64_t next = j < indexed ? member_offsets[j] : bytes.length;
            while (walking && cursor < next)
            {
                if (import_vector_member(bytes, long_names, cursor, thin, &members[member_count], &cursor))
                {
                    member_count += 1;
                }
                else
                {
                    walk.cursor = cursor;
                    walk.member_count = member_count;
                    walking = import_archive_other(&walk, &index, &specials, bytes, members);
                    cursor = walk.cursor;
                    member_count = walk.member_count;
                    long_names = walk.long_names;
                }
            }
            if (walking && j < indexed)
            {
                places[j] = (uint32_t)member_count;
                if (cursor == next && import_vector_member(bytes, long_names, next, thin, &members[member_count], &cursor))
                {
                    member_count += 1;
                }
                else
                {
                    // An offset the chain of headers passes, or a header import_archive_other reads: no member's, unless
                    // it adds one.
                    const uint64_t before = member_count;
                    if (cursor == next)
                    {
                        walk.cursor = cursor;
                        walk.member_count = member_count;
                        walking = import_archive_other(&walk, &index, &specials, bytes, members);
                        cursor = walk.cursor;
                        member_count = walk.member_count;
                        long_names = walk.long_names;
                    }
                    if (member_count == before)
                    {
                        places[j] = UINT32_MAX;
                        strays += 1;
                    }
                }
            }
        }
        if (walk.begun || walk.index_result.error != IMPORT_ERROR_NONE || strays != 0 || member_count > UINT32_MAX)
        {
            walk.walking = walking;
            walk.member_count = member_count;
            walk.places = places;
            walk.strays = strays;
            result = import_archive_settle(&walk, &index, &specials, bytes, members, arena, scratch.arena);
            places = walk.places;
        }
        ImportMember* copied = result.error == IMPORT_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, ImportMember, member_count) : 0;
        if (result.error == IMPORT_ERROR_NONE && copied == 0 && member_count != 0)
        {
            result = import_fail(IMPORT_ERROR_MEMORY, 0);
        }
        else if (result.error == IMPORT_ERROR_NONE)
        {
            if (member_count != 0)
            {
                memcpy(copied, members, member_count * sizeof(ImportMember));
            }
            archive->members = copied;
            archive->member_count = (uint32_t)member_count;
            // Each symbol's member, from its rank among the indexed members.
            ImportArchiveSymbol* symbols = index.symbols;
            const uint32_t symbol_count = index.symbol_count;
            for (uint32_t i = 0; i < symbol_count; i += 1)
            {
                symbols[i].member = places[symbols[i].member];
            }
            archive->symbols = symbols;
            archive->symbol_count = symbol_count;
        }
    }
    if (result.error != IMPORT_ERROR_NONE)
    {
        *archive = (ImportArchive){
            .thin = thin,
        };
    }
    scratch_end(scratch);
    return result;
}

static ImportResult import_archive(ImportArchive* archive, String8 bytes, Arena* arena)
{
    // An archive that is its magic and nothing else has no members and no symbols: glibc's libdl.a, libpthread.a,
    // librt.a, libutil.a and libanl.a, which a static link that names them reads.
    const uint64_t magic = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
    const bool thin = bytes.length == magic && memcmp(bytes.pointer, BUSTER_IMPORT_THIN_ARCHIVE_MAGIC, magic) == 0;
    ImportResult result = { 0 };
    if (thin || (bytes.length == magic && memcmp(bytes.pointer, BUSTER_IMPORT_ARCHIVE_MAGIC, magic) == 0))
    {
        *archive = (ImportArchive){
            .thin = thin,
        };
    }
    else
    {
        result = import_archive_members(archive, bytes, arena);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Shared libraries

// The library's version definitions (SHT_GNU_verdef): a chain of Elf64_Verdef entries, sh_info of them, each with its
// name in its first Elf64_Verdaux, a string of the table the section links to. Entries don't overlap, so no more of
// them fit than the section has room for. Each entry checks that the next one lies within the section, so an error is
// reported at an entry, never past the section's end.
static ImportResult import_library_versions(ImportLibrary* library, const ImportElf* elf, uint32_t index, Arena* arena)
{
    ImportResult result = { 0 };
    const Elf64_Shdr header = import_section_header(elf, index);
    const String8 section = import_table_bytes(elf, &header);
    const uint64_t count = header.sh_info;
    const bool linked = header.sh_link != SHN_UNDEF && header.sh_link < elf->section_count && import_section_header(elf, header.sh_link).sh_type == SHT_STRTAB;
    const Elf64_Shdr strings = linked ? import_section_header(elf, header.sh_link) : header;
    const String8 names = linked ? import_table_bytes(elf, &strings) : (String8){ 0 };
    if (!linked || count > section.length / sizeof(Elf64_Verdef))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
        result.section = index;
    }
    else
    {
        library->versions = BUSTER_ARENA_PUSH_ARRAY(arena, ImportVersion, count);
        result = library->versions == 0 ? import_fail(IMPORT_ERROR_MEMORY, header.sh_offset) : result;
    }
    uint64_t offset = 0;
    for (uint64_t i = 0; result.error == IMPORT_ERROR_NONE && i < count; i += 1)
    {
        Elf64_Verdef definition = { 0 };
        Elf64_Verdaux auxiliary = { 0 };
        String8 name = { 0 };
        const bool fits = import_within(section.length, offset, sizeof(definition));
        if (fits)
        {
            memcpy(&definition, section.pointer + offset, sizeof(definition));
        }
        const bool auxiliary_fits = fits && definition.vd_version == VER_DEF_CURRENT && definition.vd_cnt >= 1 &&
                                    import_within(section.length, offset + definition.vd_aux, sizeof(auxiliary));
        if (auxiliary_fits)
        {
            memcpy(&auxiliary, section.pointer + offset + definition.vd_aux, sizeof(auxiliary));
        }
        const bool next_fits = i + 1 == count || (definition.vd_next != 0 && import_within(section.length, offset + definition.vd_next, sizeof(definition)));
        if (!auxiliary_fits || !import_string(names, auxiliary.vda_name, &name) || !next_fits)
        {
            result = import_fail(IMPORT_ERROR_BOUNDS, header.sh_offset + offset);
            result.section = index;
        }
        else
        {
            library->versions[i] = (ImportVersion){
                .name = name,
                .hash = definition.vd_hash,
                .index = definition.vd_ndx,
                .base = (definition.vd_flags & VER_FLG_BASE) != 0,
            };
            offset += definition.vd_next;
        }
    }
    library->version_count = result.error == IMPORT_ERROR_NONE ? (uint32_t)count : 0;
    return result;
}

// An exclusive prefix sum of `count` 32-bit values in place, sixteen at a time: each vector's inclusive sum in four
// shifts and adds (valignd by 1, 2, 4 and 8 lanes), plus the total of the vectors before it.
static void import_exclusive_scan(uint32_t* values, uint64_t count)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i carry = zero;
    for (uint64_t first = 0; first < count; first += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, (uint32_t)(count - first < 16 ? count - first : 16));
        const __m512i loaded = _mm512_maskz_loadu_epi32(lanes, values + first);
        __m512i sum = _mm512_add_epi32(loaded, _mm512_alignr_epi32(loaded, zero, 15));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 14));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 12));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 8));
        // Exclusive: each lane gets the sum before it.
        _mm512_mask_storeu_epi32(values + first, lanes, _mm512_add_epi32(_mm512_sub_epi32(sum, loaded), carry));
        carry = _mm512_add_epi32(carry, _mm512_permutexvar_epi32(_mm512_set1_epi32(15), sum));
    }
}

// One bucket per item, rounded up to a power of two (16 at least), filled by a counting sort: the counts, an exclusive
// prefix sum (import_exclusive_scan), then each item placed in item order, so that a name that two items share comes
// first at the first of them. An item's bucket is its hash's top bits, shifted out where it is counted and where it is
// placed. The index is one push, the hashes before the starts and the order: three pushes and a scratch array of the
// buckets were most of what a library of a few names waited for (docs/commands/import.md). Split across lanes, the
// counts would be per lane, summed by the prefix sum, as rule 4's exchange is (docs/object-writer-and-linker.md,
// "Lanes").
static bool import_index_build(ImportNameIndex* index, const uint64_t* hashes, uint32_t count, Arena* arena)
{
    const uint32_t bits = count > 16 ? 64 - (uint32_t)_lzcnt_u64((uint64_t)count - 1) : 4;
    const uint32_t shift = 64 - bits;
    const uint64_t buckets = (uint64_t)1 << bits;
    const uint64_t hash_bytes = (uint64_t)count * sizeof(uint64_t);
    const uint64_t start_bytes = (buckets + 1) * sizeof(uint32_t);
    uint8_t* bytes = arena_push(arena, hash_bytes + start_bytes + (uint64_t)count * sizeof(uint32_t), _Alignof(uint64_t));
    const bool result = bytes != 0;
    index->bucket_bits = bits;
    index->hash = (uint64_t*)bytes;
    index->start = result ? (uint32_t*)(bytes + hash_bytes) : 0;
    index->order = result ? (uint32_t*)(bytes + hash_bytes + start_bytes) : 0;
    if (result)
    {
        uint32_t* start = index->start;
        memset(start, 0, start_bytes);
        // Bucket b counted in start[b + 1], whose exclusive sum is then where b's items go. Each item placed moves it on
        // by one, so that it ends as b's end, which is b + 1's start; start[0] stays 0.
        for (uint32_t i = 0; i < count; i += 1)
        {
            start[(hashes[i] >> shift) + 1] += 1;
        }
        import_exclusive_scan(start + 1, buckets);
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint64_t hash = hashes[i];
            const uint32_t place = start[(hash >> shift) + 1];
            start[(hash >> shift) + 1] = place + 1;
            index->order[place] = i;
            index->hash[place] = hash;
        }
    }
    return result;
}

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

static void import_index_bucket(const ImportNameIndex* index, uint64_t hash, uint32_t* begin, uint32_t* end)
{
    const uint64_t bucket = index->start != 0 ? hash >> (64 - index->bucket_bits) : 0;
    *begin = index->start != 0 ? index->start[bucket] : 0;
    *end = index->start != 0 ? index->start[bucket + 1] : 0;
}

static bool import_library_index(ImportLibrary* library, Arena* arena)
{
    return import_index_build(&library->index, library->exports.hash, library->exports.count, arena);
}

// The bucket's places in order, each hash compared, then the bytes of an equal one: a bucket holds about one export.
static uint32_t import_library_find(const ImportLibrary* library, const uint8_t* name, uint64_t length, uint64_t hash)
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
        // A non-default-version export (the versym hidden bit in its version, #4949) does not satisfy an
        // unversioned lookup; the versioned probe scans the bucket itself.
        const bool same = (exports->version[export] & 0x8000) == 0 && index->hash[place] == hash && exports->length[export] == length &&
                          import_same_bytes(exports->name[export], name, length);
        result = same ? export + 1 : 0;
    }
    return result;
}

// The bytes one entry takes in the exports', references' and hidden exports' columns together: seven columns of 8
// bytes, two of 4, four of 2 and two of 1.
#define BUSTER_IMPORT_LIBRARY_COLUMN_BYTES (10 * 8 + 3 * 4 + 5 * 2 + 3 * 1)

// Pushes the exports', references' and hidden exports' columns, with room for `count` of each (at most UINT32_MAX): one
// push, the columns in it by falling alignment. Fifteen pushes were a chain of fifteen loads and stores of the arena's
// length, which a library of a few names waited for (docs/commands/import.md).
static bool import_library_columns(ImportLibrary* library, uint64_t count, Arena* arena)
{
    ImportExports* exports = &library->exports;
    ImportReferences* references = &library->references;
    ImportHiddenExports* hidden = &library->hidden;
    uint8_t* bytes = arena_push(arena, count * BUSTER_IMPORT_LIBRARY_COLUMN_BYTES, _Alignof(uint64_t));
    const bool result = bytes != 0;
    if (result)
    {
        exports->name = (const uint8_t**)bytes;
        exports->hash = (uint64_t*)(bytes + count * 8);
        exports->size = (uint64_t*)(bytes + count * 16);
        exports->value = (uint64_t*)(bytes + count * 24);
        references->name = (const uint8_t**)(bytes + count * 32);
        references->hash = (uint64_t*)(bytes + count * 40);
        hidden->name = (const uint8_t**)(bytes + count * 48);
        hidden->hash = (uint64_t*)(bytes + count * 56);
        hidden->size = (uint64_t*)(bytes + count * 64);
        hidden->value = (uint64_t*)(bytes + count * 72);
        exports->length = (uint32_t*)(bytes + count * 80);
        references->length = (uint32_t*)(bytes + count * 84);
        hidden->length = (uint32_t*)(bytes + count * 88);
        exports->version = (uint16_t*)(bytes + count * 92);
        exports->section = (uint16_t*)(bytes + count * 94);
        references->version = (uint16_t*)(bytes + count * 96);
        hidden->version = (uint16_t*)(bytes + count * 98);
        hidden->section = (uint16_t*)(bytes + count * 100);
        exports->flags = bytes + count * 102;
        references->weak = bytes + count * 103;
        hidden->flags = bytes + count * 104;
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

static ImportResult import_library_symbols(const ImportElf* elf, const ImportLibrarySections* sections, ImportDynamicSymbols* symbols)
{
    ImportResult result = { 0 };
    *symbols = (ImportDynamicSymbols){ 0 };
    const Elf64_Shdr header = sections->dynsym != 0 ? import_section_header(elf, sections->dynsym) : (Elf64_Shdr){ 0 };
    const bool fits = sections->dynsym != 0 && import_table(&header, sizeof(Elf64_Sym), &symbols->count) && symbols->count <= UINT32_MAX && header.sh_link != SHN_UNDEF &&
                      header.sh_link < elf->section_count && import_section_header(elf, header.sh_link).sh_type == SHT_STRTAB;
    if (!fits)
    {
        result = import_fail(sections->dynsym == 0 ? IMPORT_ERROR_FORMAT : IMPORT_ERROR_BOUNDS, sections->dynsym == 0 ? 0 : header.sh_offset);
        result.section = sections->dynsym;
        symbols->count = 0;
    }
    else
    {
        const Elf64_Shdr names = import_section_header(elf, header.sh_link);
        symbols->names = import_table_bytes(elf, &names);
        symbols->entries = import_table_bytes(elf, &header);
    }
    const Elf64_Shdr versions = sections->versym != 0 ? import_section_header(elf, sections->versym) : (Elf64_Shdr){ 0 };
    uint64_t version_count = 0;
    if (result.error == IMPORT_ERROR_NONE && sections->versym != 0 && (!import_table(&versions, sizeof(uint16_t), &version_count) || version_count != symbols->count))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, versions.sh_offset);
        result.section = sections->versym;
    }
    else if (result.error == IMPORT_ERROR_NONE && sections->versym != 0)
    {
        symbols->versions = import_table_bytes(elf, &versions);
    }
    return result;
}

// The headers of a table of fewer than eight sections, which no library of the census has: a row past the last reads
// the first's place with no lane kept (docs/coding-style.md). Out of line, so that the masks it loads by aren't made
// where every table's eight whole headers are loaded.
static __attribute__((noinline)) void import_library_section_rows_few(const char* table, uint32_t lanes, __m512i* rows)
{
    for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
    {
        rows[r] = _mm512_maskz_loadu_epi64(r < lanes ? 0xff : 0, table + (uint64_t)(r < lanes ? r : 0) * sizeof(Elf64_Shdr));
    }
}

// Loads the section headers `at` to `at + lanes - 1`, each within the file as import_elf_header checked, and transposes
// the words the reader wants: each one's type, offset and size, zero in the lanes past them. Eight are loaded whole;
// fewer, which only a table of fewer than eight has, from its start (import_library_section_rows_few).
static void import_library_section_words(const char* table, uint32_t at, uint32_t lanes, __m512i* type, __m512i* offset, __m512i* size)
{
    __m512i rows[BUSTER_IMPORT_BATCH];
    __m512i words[BUSTER_IMPORT_BATCH];
    if (lanes == BUSTER_IMPORT_BATCH)
    {
        for (uint32_t r = 0; r < BUSTER_IMPORT_BATCH; r += 1)
        {
            rows[r] = _mm512_loadu_si512(table + (uint64_t)(at + r) * sizeof(Elf64_Shdr));
        }
    }
    else
    {
        import_library_section_rows_few(table, lanes, rows);
    }
    link_transpose_words(rows, words);
    *type = _mm512_srli_epi64(words[0], 32);
    *offset = words[3];
    *size = words[4];
}

// The library's section table, eight headers at a time as the object path's (link_transpose_words): each section's
// bounds, and the first of each type import_library reads. A table's last batch is its last eight headers, so that no
// load is masked: the headers it reads again were within the file, and a type's first section was found before them.
// The error is the first section's whose contents aren't within the file.
static ImportResult import_library_sections(const ImportElf* elf, ImportLibrarySections* sections)
{
    ImportResult result = { 0 };
    const char* table = elf->bytes.pointer + elf->section_offset;
    const uint32_t count = elf->section_count;
    const uint32_t lanes = count < BUSTER_IMPORT_BATCH ? count : BUSTER_IMPORT_BATCH;
    const __m512i file_bytes = _mm512_set1_epi64((long long)elf->bytes.length);
    const uint32_t types[4] = {
        SHT_DYNSYM,
        SHT_GNU_versym,
        SHT_GNU_verdef,
        SHT_DYNAMIC,
    };
    uint32_t found[4] = { 0 };
    for (uint32_t first = 0; result.error == IMPORT_ERROR_NONE && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t at = first < count - lanes ? first : count - lanes;
        const uint32_t active = import_lane_mask(lanes) & (at == 0 ? 0xfe : 0xff);
        __m512i type;
        __m512i offset;
        __m512i size;
        import_library_section_words(table, at, lanes, &type, &offset, &size);
        const uint32_t in_file = _mm512_cmple_epu64_mask(offset, file_bytes) & _mm512_cmple_epu64_mask(size, _mm512_sub_epi64(file_bytes, offset));
        const uint32_t outside = active & ~in_file & ~import_lanes_equal(type, SHT_NOBITS);
        if (outside != 0)
        {
            const uint32_t index = at + _tzcnt_u32(outside);
            result = import_fail(IMPORT_ERROR_BOUNDS, elf->section_offset + (uint64_t)index * sizeof(Elf64_Shdr));
            result.section = index;
        }
        for (uint32_t t = 0; t < 4; t += 1)
        {
            const uint32_t of_type = active & import_lanes_equal(type, types[t]);
            found[t] = found[t] == 0 && of_type != 0 ? at + _tzcnt_u32(of_type) : found[t];
        }
    }
    sections->dynsym = found[0];
    sections->versym = found[1];
    sections->verdef = found[2];
    sections->dynamic = found[3];
    return result;
}

// The library's soname, DT_SONAME in its .dynamic, a string of the table the section links to: the last DT_SONAME
// before the first DT_NULL. Eight entries a batch, two vectors of four: an Elf64_Dyn is d_tag then d_val, so the even
// words of each vector are the tags, compared whole, and a DT_SONAME's value is read from its entry. A table's last
// batch is its last eight entries, which reads again only entries before a DT_NULL that didn't end the table, in
// order. The error is the first DT_SONAME's whose value isn't a string of the table.
static ImportResult import_library_soname(ImportLibrary* library, const ImportElf* elf, uint32_t index)
{
    ImportResult result = { 0 };
    const Elf64_Shdr header = import_section_header(elf, index);
    const String8 section = import_table_bytes(elf, &header);
    uint64_t count = 0;
    const bool table = import_table(&header, sizeof(Elf64_Dyn), &count);
    const bool linked = header.sh_link != SHN_UNDEF && header.sh_link < elf->section_count && import_section_header(elf, header.sh_link).sh_type == SHT_STRTAB;
    if (!table || !linked)
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, header.sh_offset);
        result.section = index;
    }
    const Elf64_Shdr strings = linked ? import_section_header(elf, header.sh_link) : header;
    const String8 names = linked ? import_table_bytes(elf, &strings) : (String8){ 0 };
    const uint32_t lanes = (uint32_t)(count < BUSTER_IMPORT_BATCH ? count : BUSTER_IMPORT_BATCH);
    const uint32_t words = _bzhi_u32(0xffff, 2 * lanes);
    const uint32_t tag_words = words & 0x5555;
    bool ended = false;
    for (uint64_t first = 0; result.error == IMPORT_ERROR_NONE && !ended && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint64_t at = first < count - lanes ? first : count - lanes;
        const char* entries = section.pointer + at * sizeof(Elf64_Dyn);
        // A vector of which no word is kept reads the first one's place again (docs/coding-style.md).
        const __m512i low = _mm512_maskz_loadu_epi64((__mmask8)words, entries);
        const __m512i high = _mm512_maskz_loadu_epi64((__mmask8)(words >> 8), entries + (lanes > 4 ? 64 : 0));
        const uint32_t nulls = (import_lanes_equal(low, DT_NULL) | import_lanes_equal(high, DT_NULL) << 8) & tag_words;
        // The tags up to and including the first DT_NULL.
        const uint32_t before = nulls != 0 ? _blsmsk_u32(nulls) : tag_words;
        uint32_t sonames = (import_lanes_equal(low, DT_SONAME) | import_lanes_equal(high, DT_SONAME) << 8) & before & tag_words;
        while (result.error == IMPORT_ERROR_NONE && sonames != 0)
        {
            const uint64_t entry = at + _tzcnt_u32(sonames) / 2;
            uint64_t value = 0;
            memcpy(&value, section.pointer + entry * sizeof(Elf64_Dyn) + offsetof(Elf64_Dyn, d_un), sizeof(value));
            if (!import_string(names, value, &library->soname))
            {
                result = import_fail(IMPORT_ERROR_BOUNDS, header.sh_offset + entry * sizeof(Elf64_Dyn));
                result.section = index;
            }
            sonames &= sonames - 1;
        }
        ended = nulls != 0;
    }
    return result;
}

// The bytes of a string table up to and including its last NUL, 0 for a table without one: an offset below it starts a
// string of the table. Sixty-four bytes at a time from the table's end, where a table that ends with a NUL has it.
static uint64_t import_strings_end(String8 table)
{
    uint64_t result = 0;
    uint64_t end = table.length;
    while (result == 0 && end != 0)
    {
        const uint64_t take = end < 64 ? end : 64;
        const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)take);
        const __m512i row = _mm512_maskz_loadu_epi8(loaded, table.pointer + end - take);
        const uint64_t nuls = _mm512_mask_testn_epi8_mask(loaded, row, row);
        result = nuls != 0 ? end - take + 64 - _lzcnt_u64(nuls) : 0;
        end -= take;
    }
    return result;
}

// The version indices an export may have, VER_NDX_GLOBAL and the library's definitions', as a 512-bit set in a register:
// each index below 512 sets its bit of its word. *high says whether a definition's index is past the set, which no
// library of the census has.
static __m512i import_library_defined(const ImportLibrary* library, bool* high)
{
    __m512i result = _mm512_maskz_set1_epi64(1, (long long)1 << VER_NDX_GLOBAL);
    *high = false;
    for (uint32_t v = 0; v < library->version_count; v += 1)
    {
        const uint32_t index = library->versions[v].index;
        const bool low = index < 64 * BUSTER_IMPORT_BATCH;
        result = _mm512_mask_or_epi64(result, (__mmask8)((low ? 1u : 0u) << (index / 64 % BUSTER_IMPORT_BATCH)), result, _mm512_set1_epi64((long long)((uint64_t)1 << (index % 64))));
        *high = *high || !low;
    }
    return result;
}

// The lanes of `lanes` whose version index is one the library defines: its word of the set by vpermq and its bit by a
// variable shift; with `high`, an index past the set is compared with each definition's, eight lanes at a time.
static uint32_t import_library_defined_lanes(const ImportLibrary* library, __m512i set, bool high, __m512i version_index, uint32_t lanes)
{
    const __m512i word = _mm512_permutexvar_epi64(_mm512_srli_epi64(version_index, 6), set);
    const uint32_t low = _mm512_cmplt_epu64_mask(version_index, _mm512_set1_epi64(64 * BUSTER_IMPORT_BATCH));
    uint32_t result = low & _mm512_test_epi64_mask(_mm512_srlv_epi64(word, _mm512_and_si512(version_index, _mm512_set1_epi64(63))), _mm512_set1_epi64(1));
    const uint32_t past = lanes & ~low;
    for (uint32_t v = 0; high && past != 0 && v < library->version_count; v += 1)
    {
        result |= past & import_lanes_equal(version_index, library->versions[v].index);
    }
    return lanes & result;
}

// A name's first 64 bytes cut at its NUL, and how many bytes it has before it: 64 for a name with no NUL there. The
// bytes kept are the ones below the lowest NUL's bit in the 64 bytes' mask of NULs, nuls ^ (nuls - 1) less that bit's
// byte, which is zero as it is; the mask stays in a mask register (kaddq, kxorq), and only the count goes through a
// general one (docs/commands/import.md, "The names' pass").
static __m512i import_library_name_row(__m512i row, uint64_t* length)
{
    const __mmask64 nuls = _mm512_testn_epi8_mask(row, row);
    const __mmask64 kept = _kxor_mask64(nuls, _kadd_mask64(nuls, _cvtu64_mask64(~0ull)));
    *length = _tzcnt_u64(_cvtmask64_u64(nuls));
    return _mm512_maskz_mov_epi8(kept, row);
}

// `steps` words of eight strings mixed into their hashes, each string cut at its NUL: words[j] holds the strings' word
// j, zero from a string's NUL on. A string has a word where the word isn't zero, since its bytes before the NUL aren't,
// so each step's lanes come from its own word and wait for no length.
static __m512i import_library_hash_mix(__m512i hash, const __m512i* words, uint64_t steps)
{
    const __m512i multiplier = _mm512_set1_epi64((long long)BUSTER_LINK_HASH_MULTIPLIER);
    __m512i result = hash;
    for (uint64_t j = 0; j < steps; j += 1)
    {
        const __mmask8 active = _mm512_test_epi64_mask(words[j], words[j]);
        __m512i mixed = _mm512_mullo_epi64(_mm512_xor_si512(result, words[j]), multiplier);
        mixed = _mm512_xor_si512(mixed, _mm512_srli_epi64(mixed, 32));
        result = _mm512_mask_mov_epi64(result, active, mixed);
    }
    return result;
}

// The lengths of the names of `long_names`, which go on past their first 64 bytes: each one's NUL, which the table has
// (import_strings_end), found 64 bytes at a time, none read past the table.
static __m512i import_library_long_lengths(String8 table, __m512i name_offsets, __m512i length, uint32_t long_names)
{
    uint64_t offsets[BUSTER_IMPORT_BATCH];
    uint64_t lengths[BUSTER_IMPORT_BATCH];
    _mm512_storeu_si512(offsets, name_offsets);
    _mm512_storeu_si512(lengths, length);
    for (uint32_t rest = long_names; rest != 0; rest &= rest - 1)
    {
        const uint32_t lane = _tzcnt_u32(rest);
        uint64_t at = offsets[lane] + 64;
        for (uint64_t nuls = 0; nuls == 0; at += 64)
        {
            const uint64_t remaining = table.length - at;
            const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(remaining < 64 ? remaining : 64));
            const __m512i row = _mm512_maskz_loadu_epi8(loaded, table.pointer + at);
            nuls = _mm512_mask_testn_epi8_mask(loaded, row, row);
            lengths[lane] += _tzcnt_u64(nuls);
        }
    }
    return _mm512_loadu_si512(lengths);
}

// The words past the first eight of the names of `long_names`, mixed into their hashes: 64 bytes of each a round,
// loaded up to its length and transposed as the first were, until none has more.
static __m512i import_library_long_hash(String8 table, __m512i name_offsets, __m512i length, __m512i word_counts, uint32_t long_names, __m512i hash)
{
    uint64_t offsets[BUSTER_IMPORT_BATCH];
    uint64_t lengths[BUSTER_IMPORT_BATCH];
    _mm512_storeu_si512(offsets, name_offsets);
    _mm512_storeu_si512(lengths, length);
    __m512i result = hash;
    uint32_t more = long_names;
    for (uint64_t done = 64; more != 0; done += 64)
    {
        __m512i rows[BUSTER_IMPORT_BATCH];
        __m512i words[BUSTER_IMPORT_BATCH];
        const uint32_t reading = more;
        more = 0;
        for (uint32_t lane = 0; lane < BUSTER_IMPORT_BATCH; lane += 1)
        {
            rows[lane] = _mm512_setzero_si512();
            if ((reading >> lane & 1) != 0)
            {
                const uint64_t left = lengths[lane] - done;
                rows[lane] = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)(left < 64 ? left : 64)), table.pointer + offsets[lane] + done);
                more |= (left > 64 ? 1u : 0u) << lane;
            }
        }
        link_transpose_words(rows, words);
        result = link_hash_mix(result, words, word_counts, done / 8);
    }
    return result;
}

// A batch of eight names between the first pass's two halves: the names' words (words[j] the names' word j, zero from
// a name's NUL on), their offsets in the table and lengths, the entry the batch starts at, and the lanes whose names
// go on past 64 bytes.
typedef struct ImportLibraryNameBatch ImportLibraryNameBatch;
struct ImportLibraryNameBatch
{
    __m512i words[BUSTER_IMPORT_BATCH];
    __m512i name_offsets;
    __m512i length;
    uint64_t at;
    uint32_t long_names;
};

// The first pass over .dynsym: every entry's name's length and link_hash, eight entries a batch, stored at the entry's
// index in `lengths` and `hashes`, which have room for the table's count. A batch has two halves. The first loads it:
// the entries' st_name come as the second pass's fields do (import_load_records3), and each is then moved to a
// register to load its name's row from. An entry whose st_name is at or past `strings_end` (import_strings_end) isn't
// a string of the table; it reads the table's first one, and the second pass refuses it. The eight names are loaded
// 64 bytes each, whole where the file has 64 bytes after any name (`available`, the bytes from the table's start to
// the file's end), whatever follows the table there, since each name ends in the table; otherwise each load is masked
// to the file. Each row is cut at its NUL (import_library_name_row) and the rows are transposed into the names'
// words. The second half mixes the words into the hashes, a word a step (import_library_hash_mix), and stores them
// with the lengths. A table's last batch is its last eight entries, some hashed again; a table of fewer than eight
// has the table's first name in the lanes past them, which aren't stored.
//
// Each turn loads a batch and then hashes the one before it, the last turn only hashing; the batch between the two
// halves is in registers. A hash's steps wait for one another, and on the 9700X they fill the vector scheduler while
// they wait: written after them, the next batch's loads waited outside it, a batch at a time; written before them,
// they run while the steps do (docs/commands/import.md, "The names' pass").
static void import_library_names(const ImportDynamicSymbols* symbols, uint64_t strings_end, uint64_t available, uint32_t* lengths, uint64_t* hashes)
{
    const String8 names = symbols->names;
    const uint64_t count = symbols->count;
    const uint32_t lanes = (uint32_t)(count < BUSTER_IMPORT_BATCH ? count : BUSTER_IMPORT_BATCH);
    const uint64_t batch_count = (count + BUSTER_IMPORT_BATCH - 1) / BUSTER_IMPORT_BATCH;
    const bool whole = available >= (strings_end != 0 ? strings_end : 1) + 63;
    const __m512i strings_end_lanes = _mm512_set1_epi64((long long)strings_end);
    const __m512i low32 = _mm512_set1_epi64(BUSTER_IMPORT_LOW32);
    ImportLibraryNameBatch current = { 0 };
    for (uint64_t turn = 0; count != 0 && turn <= batch_count; turn += 1)
    {
        ImportLibraryNameBatch next = current;
        if (turn < batch_count)
        {
            const uint64_t first = turn * BUSTER_IMPORT_BATCH;
            const uint64_t at = first < count - lanes ? first : count - lanes;
            __m512i fields[3];
            __m512i rows[BUSTER_IMPORT_BATCH];
            uint64_t row_lengths[BUSTER_IMPORT_BATCH];
            // The names of the batch after the next one, asked for now: .dynsym is in the dynamic hash table's order,
            // so its names are all over .dynstr, which is past the first cache's size in any library of a few thousand
            // entries, and a batch waits for its eight names' lines before anything else in it can run. Each name's 64
            // bytes are on two lines. A prefetch reads nothing, so an st_name is taken as it is.
            if (first + 3 * BUSTER_IMPORT_BATCH <= count)
            {
                const char* ahead = symbols->entries.pointer + (first + 2 * BUSTER_IMPORT_BATCH) * sizeof(Elf64_Sym);
                for (uint32_t lane = 0; lane < BUSTER_IMPORT_BATCH; lane += 1)
                {
                    uint32_t st_name;
                    memcpy(&st_name, ahead + lane * sizeof(Elf64_Sym) + offsetof(Elf64_Sym, st_name), sizeof(st_name));
                    const uintptr_t name = (uintptr_t)names.pointer + st_name;
                    _mm_prefetch((const char*)name, _MM_HINT_T0);
                    _mm_prefetch((const char*)(name + 63), _MM_HINT_T0);
                }
            }
            import_load_records3(symbols->entries.pointer + at * sizeof(Elf64_Sym), lanes, fields);
            const __m512i name = _mm512_and_si512(fields[0], low32);
            const __m512i name_offsets = _mm512_maskz_mov_epi64(_mm512_cmplt_epu64_mask(name, strings_end_lanes), name);
            const __m256i low_offsets = _mm512_castsi512_si256(name_offsets);
            const __m256i high_offsets = _mm512_extracti64x4_epi64(name_offsets, 1);
            const uint64_t offsets[BUSTER_IMPORT_BATCH] = {
                (uint64_t)_mm256_extract_epi64(low_offsets, 0),
                (uint64_t)_mm256_extract_epi64(low_offsets, 1),
                (uint64_t)_mm256_extract_epi64(low_offsets, 2),
                (uint64_t)_mm256_extract_epi64(low_offsets, 3),
                (uint64_t)_mm256_extract_epi64(high_offsets, 0),
                (uint64_t)_mm256_extract_epi64(high_offsets, 1),
                (uint64_t)_mm256_extract_epi64(high_offsets, 2),
                (uint64_t)_mm256_extract_epi64(high_offsets, 3),
            };
            if (whole)
            {
                for (uint32_t lane = 0; lane < BUSTER_IMPORT_BATCH; lane += 1)
                {
                    rows[lane] = import_library_name_row(_mm512_loadu_si512(names.pointer + offsets[lane]), &row_lengths[lane]);
                }
            }
            else
            {
                for (uint32_t lane = 0; lane < BUSTER_IMPORT_BATCH; lane += 1)
                {
                    const uint64_t remaining = available - offsets[lane];
                    const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(remaining < 64 ? remaining : 64));
                    // No load where no byte is left: one that keeps no byte still has an address (link_hash_names).
                    const __m512i row = loaded != 0 ? _mm512_maskz_loadu_epi8(loaded, names.pointer + offsets[lane]) : _mm512_setzero_si512();
                    rows[lane] = import_library_name_row(row, &row_lengths[lane]);
                }
            }
            __m512i length = _mm512_set_epi64((long long)row_lengths[7], (long long)row_lengths[6], (long long)row_lengths[5], (long long)row_lengths[4], (long long)row_lengths[3],
                                              (long long)row_lengths[2], (long long)row_lengths[1], (long long)row_lengths[0]);
            link_transpose_words(rows, next.words);
            // Without a NUL in the table no entry's name is a string of it, and none is read past its first 64 bytes.
            const uint32_t long_names = strings_end != 0 ? _mm512_cmpeq_epi64_mask(length, _mm512_set1_epi64(64)) : 0;
            if (long_names != 0)
            {
                length = import_library_long_lengths(names, name_offsets, length, long_names);
            }
            next.name_offsets = name_offsets;
            next.length = length;
            next.at = at;
            next.long_names = long_names;
        }
        if (turn != 0)
        {
            // Four words of every name, then four more where a name of the batch has over 32 bytes: as many steps as
            // the batch's longest name has words would be another count in two batches of three of libc's, and the
            // loop's branch mispredicted at each (docs/commands/import.md).
            __m512i hash = import_library_hash_mix(_mm512_xor_si512(_mm512_set1_epi64((long long)BUSTER_LINK_HASH_SEED), current.length), current.words, BUSTER_IMPORT_BATCH / 2);
            if (_mm512_test_epi64_mask(current.words[BUSTER_IMPORT_BATCH / 2], current.words[BUSTER_IMPORT_BATCH / 2]) != 0)
            {
                hash = import_library_hash_mix(hash, current.words + BUSTER_IMPORT_BATCH / 2, BUSTER_IMPORT_BATCH / 2);
            }
            if (current.long_names != 0)
            {
                hash = import_library_long_hash(names, current.name_offsets, current.length, link_hash_word_counts(current.length), current.long_names, hash);
            }
            import_store64(hashes + current.at, link_hash_finish_vector(hash), lanes);
            import_store32(lengths + current.at, current.length, lanes);
        }
        current = next;
    }
}

// Two passes over .dynsym, eight entries a batch. The first finds each name's length and hash (import_library_names).
// The second has the fields in 64-bit lanes, sorts the entries into exports, references and hidden exports by masks,
// and writes each kind's columns with a compress and a masked store. The error is the first entry's whose name isn't
// a string of the table, or whose export's version the library doesn't define.
static ImportResult import_library(ImportLibrary* library, String8 bytes, Arena* arena)
{
    ImportElf elf;
    ImportLibrarySections sections = { 0 };
    ImportDynamicSymbols symbols = { 0 };
    uint32_t names_index = 0;
    *library = (ImportLibrary){ 0 };
    ImportResult result = import_elf_header(&elf, bytes, ET_DYN, &names_index, arena);
    if (result.error == IMPORT_ERROR_NONE)
    {
        result = import_library_sections(&elf, &sections);
    }
    if (result.error == IMPORT_ERROR_NONE && !import_elf_names(&elf, names_index))
    {
        result = import_fail(IMPORT_ERROR_BOUNDS, offsetof(Elf64_Ehdr, e_shstrndx));
    }
    if (result.error == IMPORT_ERROR_NONE)
    {
        result = import_library_symbols(&elf, &sections, &symbols);
    }
    const uint64_t versions_offset = sections.versym != 0 ? import_section_header(&elf, sections.versym).sh_offset : 0;
    const uint64_t symbols_offset = sections.dynsym != 0 ? import_section_header(&elf, sections.dynsym).sh_offset : 0;
    // The version definitions are a chain of entries that only vd_next places, read an entry at a time.
    if (result.error == IMPORT_ERROR_NONE && sections.verdef != 0)
    {
        result = import_library_versions(library, &elf, sections.verdef, arena);
    }
    if (result.error == IMPORT_ERROR_NONE && sections.dynamic != 0)
    {
        result = import_library_soname(library, &elf, sections.dynamic);
    }
    if (result.error == IMPORT_ERROR_NONE && !import_library_columns(library, symbols.count, arena))
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    const String8 names = symbols.names;
    // The bytes from the names' start to the file's end, where a name's 64 bytes may be loaded.
    const uint64_t available = names.length != 0 ? (uint64_t)(bytes.pointer + bytes.length - names.pointer) : 0;
    bool defined_high = false;
    const __m512i defined_set = import_library_defined(library, &defined_high);
    const uint64_t names_end = result.error == IMPORT_ERROR_NONE ? import_strings_end(names) : 0;
    const __m512i strings_end = _mm512_set1_epi64((long long)names_end);
    const __m512i low32 = _mm512_set1_epi64(BUSTER_IMPORT_LOW32);
    const __m512i names_base = _mm512_set1_epi64((long long)(uintptr_t)names.pointer);
    ImportExports* exports = &library->exports;
    ImportReferences* references = &library->references;
    ImportHiddenExports* hidden = &library->hidden;
    if (result.error == IMPORT_ERROR_NONE)
    {
        // Every entry's name's length and hash, in the exports' columns, which have room for them all.
        import_library_names(&symbols, names_end, available, exports->length, exports->hash);
    }
    uint32_t e = 0;
    uint32_t r = 0;
    uint32_t h = 0;
    for (uint64_t first = 0; result.error == IMPORT_ERROR_NONE && first < symbols.count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = (uint32_t)(symbols.count - first < BUSTER_IMPORT_BATCH ? symbols.count - first : BUSTER_IMPORT_BATCH);
        const uint32_t active = import_lane_mask(n) & (first == 0 ? 0xfe : 0xff);
        __m512i fields[3];
        import_load_records3(symbols.entries.pointer + first * sizeof(Elf64_Sym), n, fields);
        const __m512i name = _mm512_and_si512(fields[0], low32);
        const __m512i info = _mm512_and_si512(_mm512_srli_epi64(fields[0], 32), _mm512_set1_epi64(0xff));
        const __m512i type = _mm512_and_si512(info, _mm512_set1_epi64(0x0f));
        const __m512i binding = _mm512_srli_epi64(info, 4);
        const __m512i visibility = _mm512_and_si512(_mm512_srli_epi64(fields[0], 40), _mm512_set1_epi64(0x03));
        const __m512i shndx = _mm512_srli_epi64(fields[0], 48);
        __m512i version = _mm512_set1_epi64(VER_NDX_GLOBAL);
        if (symbols.versions.length != 0)
        {
            version = _mm512_cvtepu16_epi64(_mm_maskz_loadu_epi16((__mmask8)import_lane_mask(n), symbols.versions.pointer + first * sizeof(uint16_t)));
        }
        const __m512i version_index = _mm512_and_si512(version, _mm512_set1_epi64(0x7fff));
        // Every entry's name is a string of the table, st_name 0 among them, which is the empty name only in a table that
        // starts with a NUL.
        const uint32_t strings = active & _mm512_cmplt_epu64_mask(name, strings_end);
        const uint32_t unnamed = active & ~strings;
        // The first pass's lengths and hashes of these entries, read before the stores below, which write no entry past
        // them: an export's go where the entries before it left room, in the same columns.
        const __m512i length = _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32((__mmask8)import_lane_mask(n), exports->length + first));
        const __m512i hash = _mm512_maskz_loadu_epi64((__mmask8)import_lane_mask(n), exports->hash + first);
        const uint32_t named = strings & _mm512_test_epi64_mask(length, length);
        const uint32_t global = import_lanes_equal(binding, STB_GLOBAL) | import_lanes_equal(binding, STB_WEAK) | import_lanes_equal(binding, STB_GNU_UNIQUE);
        const uint32_t undefined = _mm512_testn_epi64_mask(shndx, shndx);
        const uint32_t hidden_bit = _mm512_test_epi64_mask(version, _mm512_set1_epi64(0x8000));
        // A name@VERSION entry (the hidden bit) isn't its name's default; VER_NDX_LOCAL entries aren't exported.
        const uint32_t default_version = ~hidden_bit & _mm512_test_epi64_mask(version_index, version_index);
        const uint32_t hidden_version = hidden_bit & _mm512_cmpgt_epu64_mask(version_index, _mm512_set1_epi64(VER_NDX_GLOBAL));
        const uint32_t visible = import_lanes_equal(visibility, STV_DEFAULT) | import_lanes_equal(visibility, STV_PROTECTED);
        const uint32_t referenced = active & named & undefined & global;
        const uint32_t exported = active & named & ~undefined & global & default_version & visible;
        const uint32_t hidden_export = active & named & ~undefined & global & hidden_version & visible;
        // Each export's version, at its name's default or not, is one the library defines: GNU ld and lld refuse a
        // library whose export names another.
        const uint32_t versioned = exported | hidden_export;
        const uint32_t undefined_version = versioned & ~import_library_defined_lanes(library, defined_set, defined_high, version_index, versioned);
        const uint32_t wrong = unnamed | undefined_version;
        if (wrong != 0)
        {
            const uint32_t lane = _tzcnt_u32(wrong);
            const uint64_t entry = first + lane;
            result = (unnamed >> lane & 1) != 0 ? import_fail(IMPORT_ERROR_BOUNDS, symbols_offset + entry * sizeof(Elf64_Sym)) : import_fail(IMPORT_ERROR_BOUNDS, versions_offset + entry * sizeof(uint16_t));
            result.symbol = (uint32_t)entry;
        }
        const __m512i pointers = _mm512_add_epi64(names_base, name);
        const __m512i exported_type = _mm512_mask_mov_epi64(_mm512_mask_mov_epi64(type, (__mmask8)import_lanes_equal(type, STT_GNU_IFUNC), _mm512_set1_epi64(STT_FUNC)),
                                                            (__mmask8)import_lanes_equal(type, STT_COMMON), _mm512_set1_epi64(STT_OBJECT));
        const uint32_t weak = import_lanes_equal(binding, STB_WEAK);
        const __m512i exported_binding = _mm512_mask_mov_epi64(_mm512_set1_epi64(STB_GLOBAL), (__mmask8)weak, _mm512_set1_epi64(STB_WEAK));
        // As import_symbol_flags packs an object's symbols: type, binding and visibility, which the copy-relocation
        // refusal of a protected definition reads (foreign_link_copies_marked, #4905).
        const __m512i flags = _mm512_or_si512(_mm512_or_si512(exported_type, _mm512_slli_epi64(exported_binding, 4)),
                                             _mm512_slli_epi64(visibility, BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT));
        const uint32_t export_count = (uint32_t)__builtin_popcount(exported);
        const uint32_t reference_count = (uint32_t)__builtin_popcount(referenced);
        const uint32_t hidden_count = (uint32_t)__builtin_popcount(hidden_export);
        import_store64(exports->name + e, _mm512_maskz_compress_epi64((__mmask8)exported, pointers), export_count);
        import_store32(exports->length + e, _mm512_maskz_compress_epi64((__mmask8)exported, length), export_count);
        import_store64(exports->hash + e, _mm512_maskz_compress_epi64((__mmask8)exported, hash), export_count);
        import_store64(exports->size + e, _mm512_maskz_compress_epi64((__mmask8)exported, fields[2]), export_count);
        import_store8(exports->flags + e, _mm512_maskz_compress_epi64((__mmask8)exported, flags), export_count);
        import_store16(exports->version + e, _mm512_maskz_compress_epi64((__mmask8)exported, version_index), export_count);
        import_store64(exports->value + e, _mm512_maskz_compress_epi64((__mmask8)exported, fields[1]), export_count);
        import_store16(exports->section + e, _mm512_maskz_compress_epi64((__mmask8)exported, shndx), export_count);
        // A library's references are its first entries, and few have a hidden export: most batches have neither, and
        // skip their seven columns' compresses and stores (docs/commands/import.md).
        if (referenced != 0)
        {
            import_store64(references->name + r, _mm512_maskz_compress_epi64((__mmask8)referenced, pointers), reference_count);
            import_store32(references->length + r, _mm512_maskz_compress_epi64((__mmask8)referenced, length), reference_count);
            import_store64(references->hash + r, _mm512_maskz_compress_epi64((__mmask8)referenced, hash), reference_count);
            import_store8(references->weak + r, _mm512_maskz_compress_epi64((__mmask8)referenced, _mm512_maskz_mov_epi64((__mmask8)weak, _mm512_set1_epi64(1))), reference_count);
            import_store16(references->version + r, _mm512_maskz_compress_epi64((__mmask8)referenced, version_index), reference_count);
        }
        if (hidden_export != 0)
        {
            import_store64(hidden->name + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, pointers), hidden_count);
            import_store32(hidden->length + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, length), hidden_count);
            import_store64(hidden->hash + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, hash), hidden_count);
            import_store64(hidden->size + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, fields[2]), hidden_count);
            import_store8(hidden->flags + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, flags), hidden_count);
            import_store16(hidden->version + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, version_index), hidden_count);
            import_store64(hidden->value + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, fields[1]), hidden_count);
            import_store16(hidden->section + h, _mm512_maskz_compress_epi64((__mmask8)hidden_export, shndx), hidden_count);
        }
        e += export_count;
        r += reference_count;
        h += hidden_count;
    }
    exports->count = e;
    references->count = r;
    hidden->count = h;
    if (result.error == IMPORT_ERROR_NONE && h != 0)
    {
        // The non-default-version exports join the exports table after the defaults (#4949): an unversioned
        // first match still takes a default, and a versioned reference's bucket scan finds its version here,
        // with the record conversion reads (version, size, value for a copy). The hidden table stays for the
        // snapshot and version-check paths that already read it.
        memcpy(exports->name + e, hidden->name, h * sizeof(hidden->name[0]));
        memcpy(exports->length + e, hidden->length, h * sizeof(hidden->length[0]));
        memcpy(exports->hash + e, hidden->hash, h * sizeof(hidden->hash[0]));
        memcpy(exports->size + e, hidden->size, h * sizeof(hidden->size[0]));
        memcpy(exports->flags + e, hidden->flags, h * sizeof(hidden->flags[0]));
        memcpy(exports->version + e, hidden->version, h * sizeof(hidden->version[0]));
        memcpy(exports->value + e, hidden->value, h * sizeof(hidden->value[0]));
        memcpy(exports->section + e, hidden->section, h * sizeof(hidden->section[0]));
        // Marked with the versym hidden bit, as in the file: import_library_find skips them (an unversioned
        // reference takes a default version only), and the versioned probe and conversion mask it off.
        for (uint32_t i = 0; i < h; i += 1)
        {
            exports->version[e + i] = (uint16_t)(exports->version[e + i] | 0x8000);
        }
        exports->count = e + h;
    }
    if (result.error == IMPORT_ERROR_NONE && !import_library_index(library, arena))
    {
        result = import_fail(IMPORT_ERROR_MEMORY, 0);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Linker scripts

typedef enum ImportToken
{
    IMPORT_TOKEN_END,
    IMPORT_TOKEN_WORD,
    IMPORT_TOKEN_OPEN,
    IMPORT_TOKEN_CLOSE,
    IMPORT_TOKEN_COMMA,
    IMPORT_TOKEN_ERROR,
} ImportToken;

typedef struct ImportLexer ImportLexer;
struct ImportLexer
{
    String8 bytes;
    uint64_t position;
    // The last token's text and offset, and whether the word was in double quotes (its text without them, its offset
    // the opening one's).
    String8 word;
    uint64_t start;
    bool quoted;
};

// The next token, after whitespace and comments; an unterminated comment is an error, at the comment's start, and so is
// an unterminated quote, at the quote. A bare word ends where a quote starts, as in GNU ld and lld.
static ImportToken import_next_token(ImportLexer* lexer)
{
    const String8 bytes = lexer->bytes;
    ImportToken result = IMPORT_TOKEN_END;
    uint64_t comment_start = 0;
    bool skipping = true;
    while (skipping)
    {
        const uint64_t p = lexer->position;
        const char c = p < bytes.length ? bytes.pointer[p] : 0;
        const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        const bool comment = c == '/' && p + 1 < bytes.length && bytes.pointer[p + 1] == '*';
        if (space)
        {
            lexer->position += 1;
        }
        else if (comment)
        {
            uint64_t end = p + 2;
            while (end + 1 < bytes.length && !(bytes.pointer[end] == '*' && bytes.pointer[end + 1] == '/'))
            {
                end += 1;
            }
            const bool closed = end + 1 < bytes.length;
            comment_start = p;
            lexer->position = closed ? end + 2 : bytes.length;
            result = closed ? result : IMPORT_TOKEN_ERROR;
            skipping = closed;
        }
        else
        {
            skipping = false;
        }
    }
    lexer->start = result == IMPORT_TOKEN_ERROR ? comment_start : lexer->position;
    lexer->quoted = false;
    if (result != IMPORT_TOKEN_ERROR && lexer->position < bytes.length)
    {
        const char c = bytes.pointer[lexer->position];
        if (c == '(' || c == ')' || c == ',')
        {
            result = c == '(' ? IMPORT_TOKEN_OPEN : c == ')' ? IMPORT_TOKEN_CLOSE : IMPORT_TOKEN_COMMA;
            lexer->position += 1;
        }
        else if (c == '"')
        {
            const uint64_t open = lexer->position;
            const char* close = memchr(bytes.pointer + open + 1, '"', bytes.length - open - 1);
            const uint64_t end = close != 0 ? (uint64_t)(close - bytes.pointer) : bytes.length;
            lexer->word.pointer = bytes.pointer + open + 1;
            lexer->word.length = close != 0 ? end - open - 1 : 0;
            lexer->quoted = close != 0;
            lexer->position = close != 0 ? end + 1 : bytes.length;
            result = close != 0 ? IMPORT_TOKEN_WORD : IMPORT_TOKEN_ERROR;
        }
        else
        {
            uint64_t end = lexer->position;
            bool word = true;
            while (word && end < bytes.length)
            {
                const char d = bytes.pointer[end];
                word = !(d == ' ' || d == '\t' || d == '\n' || d == '\r' || d == '\f' || d == '\v' || d == '(' || d == ')' || d == ',' || d == '"');
                end += word ? 1 : 0;
            }
            lexer->word.pointer = bytes.pointer + lexer->position;
            lexer->word.length = end - lexer->position;
            lexer->position = end;
            result = IMPORT_TOKEN_WORD;
        }
    }
    return result;
}

// An implicit script's further commands (#5036), parsed over the raw bytes from a statement's start: the
// import lexer above only knows words and parentheses, and assignments, ASSERTs and VERSION blocks need
// their operators and braces. Constant expressions evaluate here (numbers, arithmetic, comparisons,
// ABSOLUTE of one); a symbol or ADDR/SIZEOF in one is refused as unsupported at the statement.

// The scan state: a byte position and the failure it met, at the statement's start.
typedef struct ImportScriptScan ImportScriptScan;
struct ImportScriptScan
{
    String8 bytes;
    uint64_t position;
    uint64_t start;
    ImportResult result;
    // Assignments seen so far in this parse (compound ops' base), in the caller's arena.
    Arena* arena;
    ImportScriptAssignment* seen;
    uint32_t seen_count;
    uint32_t seen_capacity;
    // Nesting open in the expression scanner (parentheses, ABSOLUTE, unary chains), capped below.
    uint32_t depth;
    // The expression being scanned named an output section (ADDR/SIZEOF/LOADADDR, #5036): its folded
    // value is a placeholder, and the assignment records the expression instead.
    bool section_calls;
};

// The expression scanner's nesting cap (#5036), as the linker script parser's: past it the scan fails
// instead of recursing on a script's bracket depth.
#define BUSTER_IMPORT_SCRIPT_MAX_EXPR_DEPTH 256

// Skips whitespace and comments; an unterminated comment fails at its start, as the lexer reports it.
static void import_scan_skip(ImportScriptScan* scan)
{
    bool again = scan->result.error == IMPORT_ERROR_NONE;
    while (again && scan->position < scan->bytes.length)
    {
        const char c = scan->bytes.pointer[scan->position];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v')
        {
            scan->position += 1;
        }
        else if (c == '/' && scan->position + 1 < scan->bytes.length && scan->bytes.pointer[scan->position + 1] == '*')
        {
            const uint64_t comment = scan->position;
            uint64_t end = scan->position + 2;
            while (end + 1 < scan->bytes.length && !(scan->bytes.pointer[end] == '*' && scan->bytes.pointer[end + 1] == '/'))
            {
                end += 1;
            }
            if (end + 1 >= scan->bytes.length)
            {
                scan->result = import_fail(IMPORT_ERROR_SCRIPT, comment);
                again = false;
            }
            else
            {
                scan->position = end + 2;
            }
        }
        else
        {
            again = false;
        }
    }
}

// The next non-space byte, or 0 at the end.
static char import_scan_peek(ImportScriptScan* scan)
{
    import_scan_skip(scan);
    return scan->result.error == IMPORT_ERROR_NONE && scan->position < scan->bytes.length ? scan->bytes.pointer[scan->position] : 0;
}

// Consumes `text` here (after space), or fails as a script error at the statement.
static bool import_scan_take(ImportScriptScan* scan, const char* text)
{
    const uint64_t length = strlen(text);
    import_scan_skip(scan);
    const bool took = scan->result.error == IMPORT_ERROR_NONE && scan->position + length <= scan->bytes.length &&
                      memcmp(scan->bytes.pointer + scan->position, text, length) == 0;
    if (took)
    {
        scan->position += length;
    }
    else if (scan->result.error == IMPORT_ERROR_NONE)
    {
        scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
    }
    return took;
}

// A bare or quoted word: names and paths stop at whitespace and the scripts' punctuation; a quoted word
// keeps its spaces. Empty when none is here.
static String8 import_scan_word(ImportScriptScan* scan)
{
    String8 result = { 0 };
    import_scan_skip(scan);
    if (scan->result.error == IMPORT_ERROR_NONE && scan->position < scan->bytes.length)
    {
        const char c = scan->bytes.pointer[scan->position];
        if (c == '"')
        {
            const uint64_t open = scan->position;
            const char* close = memchr(scan->bytes.pointer + open + 1, '"', scan->bytes.length - open - 1);
            if (close != 0)
            {
                result = (String8){ .pointer = scan->bytes.pointer + open + 1, .length = (uint64_t)(close - (scan->bytes.pointer + open + 1)) };
                scan->position = (uint64_t)(close - scan->bytes.pointer) + 1;
            }
            else
            {
                scan->result = import_fail(IMPORT_ERROR_SCRIPT, open);
            }
        }
        else
        {
            uint64_t end = scan->position;
            while (end < scan->bytes.length)
            {
                const char d = scan->bytes.pointer[end];
                if (d == ' ' || d == '\t' || d == '\n' || d == '\r' || d == '\f' || d == '\v' || d == '(' || d == ')' || d == ',' || d == ';' ||
                    d == '{' || d == '}' || d == '"')
                {
                    break;
                }
                end += 1;
            }
            result = (String8){ .pointer = scan->bytes.pointer + scan->position, .length = end - scan->position };
            scan->position = end;
        }
    }
    return result;
}

// A constant expression's value (#5036): numbers (decimal, 0x, K/M suffixes), arithmetic and comparisons,
// parentheses, unary operators, ABSOLUTE and ALIGN of one, and ADDR/SIZEOF/LOADADDR of a section (whose
// placeholder 0 sets section_calls: the assignment records the expression for after layout). A symbol name
// is unsupported at the statement; a malformed one is a script error there.
static uint64_t import_scan_expression(ImportScriptScan* scan);
static uint64_t import_scan_seen(const ImportScriptScan* scan, String8 name, bool* found);

static uint64_t import_scan_primary(ImportScriptScan* scan)
{
    uint64_t result = 0;
    const char c = import_scan_peek(scan);
    if (scan->result.error == IMPORT_ERROR_NONE && c == '(')
    {
        scan->position += 1;
        if (scan->depth >= BUSTER_IMPORT_SCRIPT_MAX_EXPR_DEPTH)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
        }
        else
        {
            scan->depth += 1;
            result = import_scan_expression(scan);
            scan->depth -= 1;
        }
        import_scan_take(scan, ")");
    }
    else if (scan->result.error == IMPORT_ERROR_NONE && c >= '0' && c <= '9')
    {
        char* end = NULL;
        result = strtoull(scan->bytes.pointer + scan->position, &end, 0);
        scan->position += (uint64_t)(end - (scan->bytes.pointer + scan->position));
        const char suffix = import_scan_peek(scan);
        if (suffix == 'K' || suffix == 'M')
        {
            scan->position += 1;
            result *= suffix == 'K' ? 1024 : 1024 * 1024;
        }
    }
    else if (scan->result.error == IMPORT_ERROR_NONE &&
             ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.'))
    {
        String8 word = import_scan_word(scan);
        bool seen = false;
        const uint64_t seen_value = import_scan_seen(scan, word, &seen);
        const bool section_call = ((word.length == 4 && memcmp(word.pointer, "ADDR", 4) == 0) ||
                                   (word.length == 6 && memcmp(word.pointer, "SIZEOF", 6) == 0) ||
                                   (word.length == 8 && memcmp(word.pointer, "LOADADDR", 8) == 0)) &&
                                  import_scan_peek(scan) == '(';
        if (seen && !section_call)
        {
            // A name an earlier assignment in this script gave a constant (#5036).
            result = seen_value;
        }
        else if (section_call && import_scan_take(scan, "("))
        {
            // The section's name (a word, dots and all); its value is the layout's, so the fold is a
            // placeholder and the assignment records the expression (#5036).
            scan->section_calls = true;
            (void)import_scan_word(scan);
            import_scan_take(scan, ")");
            result = 0;
        }
        else if (word.length == 5 && memcmp(word.pointer, "ALIGN", 5) == 0 && import_scan_take(scan, "("))
        {
            if (scan->depth >= BUSTER_IMPORT_SCRIPT_MAX_EXPR_DEPTH)
            {
                scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
            }
            else
            {
                scan->depth += 1;
                const uint64_t value = import_scan_expression(scan);
                scan->depth -= 1;
                if (import_scan_take(scan, ","))
                {
                    scan->depth += 1;
                    const uint64_t alignment = import_scan_expression(scan);
                    scan->depth -= 1;
                    result = alignment == 0 ? value : value + ((alignment - value % alignment) % alignment);
                }
                else if (scan->result.error == IMPORT_ERROR_NONE)
                {
                    // ALIGN of one argument aligns to the section's alignment, which an implicit script
                    // has no section for: unsupported, named at the statement.
                    scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
                }
            }
            import_scan_take(scan, ")");
        }
        else if (word.length == 8 && memcmp(word.pointer, "ABSOLUTE", 8) == 0 && import_scan_take(scan, "("))
        {
            if (scan->depth >= BUSTER_IMPORT_SCRIPT_MAX_EXPR_DEPTH)
            {
                scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
            }
            else
            {
                scan->depth += 1;
                result = import_scan_expression(scan);
                scan->depth -= 1;
            }
            import_scan_take(scan, ")");
        }
        else if (scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
        }
    }
    else if (scan->result.error == IMPORT_ERROR_NONE)
    {
        scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
    }
    return result;
}

static uint64_t import_scan_unary(ImportScriptScan* scan)
{
    const char c = import_scan_peek(scan);
    uint64_t result = 0;
    if (c == '+' || c == '-' || c == '~' || c == '!')
    {
        scan->position += 1;
        if (scan->depth >= BUSTER_IMPORT_SCRIPT_MAX_EXPR_DEPTH)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
        }
        else
        {
            scan->depth += 1;
            const uint64_t operand = import_scan_unary(scan);
            scan->depth -= 1;
            result = c == '-' ? (uint64_t)0 - operand : c == '~' ? ~operand : c == '!' ? (operand == 0) : operand;
        }
    }
    else
    {
        result = import_scan_primary(scan);
    }
    return result;
}

static uint64_t import_scan_binary(ImportScriptScan* scan, int level)
{
    // One precedence level per row, loosest first; level 9 is unary. Longer operators of a level come first,
    // and a single-character bitwise operator never takes the first half of its doubled logical form.
    static const char* const operators[][6] = {
        { "||" },
        { "&&" },
        { "|" },
        { "^" },
        { "&" },
        { "==", "!=", "<=", ">=", "<", ">" },
        { "<<", ">>" },
        { "+", "-" },
        { "*", "/", "%" },
    };
    uint64_t result = level >= 9 ? import_scan_unary(scan) : import_scan_binary(scan, level + 1);
    while (level < 9 && scan->result.error == IMPORT_ERROR_NONE)
    {
        import_scan_skip(scan);
        const char* op = 0;
        uint64_t oplen = 0;
        for (uint32_t o = 0; o < sizeof(operators[level]) / sizeof(operators[level][0]) && operators[level][o] != 0; o += 1)
        {
            const char* candidate = operators[level][o];
            const uint64_t length = strlen(candidate);
            if (scan->position + length > scan->bytes.length || memcmp(scan->bytes.pointer + scan->position, candidate, length) != 0)
            {
                continue;
            }
            const char doubled = length == 1 ? candidate[0] : 0;
            if (doubled != 0 && scan->position + 1 < scan->bytes.length && scan->bytes.pointer[scan->position + 1] == doubled &&
                (doubled == '|' || doubled == '&' || doubled == '<' || doubled == '>'))
            {
                continue;
            }
            op = candidate;
            oplen = length;
            break;
        }
        if (op == 0)
        {
            break;
        }
        scan->position += oplen;
        const uint64_t right = level >= 9 ? import_scan_unary(scan) : import_scan_binary(scan, level + 1);
        if ((op[0] == '/' || op[0] == '%') && oplen == 1 && right == 0)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
            break;
        }
        result = strcmp(op, "||") == 0        ? (result != 0 || right != 0) :
                 strcmp(op, "&&") == 0        ? (result != 0 && right != 0) :
                 strcmp(op, "|") == 0         ? result | right :
                 strcmp(op, "^") == 0         ? result ^ right :
                 strcmp(op, "&") == 0         ? result & right :
                 strcmp(op, "==") == 0        ? result == right :
                 strcmp(op, "!=") == 0        ? result != right :
                 strcmp(op, "<=") == 0        ? result <= right :
                 strcmp(op, ">=") == 0        ? result >= right :
                 strcmp(op, "<") == 0         ? result < right :
                 strcmp(op, ">") == 0         ? result > right :
                 strcmp(op, "<<") == 0        ? result << right :
                 strcmp(op, ">>") == 0        ? result >> right :
                 strcmp(op, "+") == 0         ? result + right :
                 strcmp(op, "-") == 0         ? result - right :
                 strcmp(op, "*") == 0         ? result * right :
                 strcmp(op, "/") == 0         ? result / right :
                                                result % right;
    }
    return result;
}

static uint64_t import_scan_expression(ImportScriptScan* scan)
{
    return import_scan_binary(scan, 0);
}

// One assignment of the scan's seen constants (compound ops' base, #5036): the last assignment of a name
// that folded to a constant (a section expression's placeholder never folds, #5036).
static uint64_t import_scan_seen(const ImportScriptScan* scan, String8 name, bool* found)
{
    uint64_t result = 0;
    *found = false;
    for (uint32_t i = 0; i < scan->seen_count; i += 1)
    {
        if (!scan->seen[i].section_expr && scan->seen[i].name.length == name.length &&
            memcmp(scan->seen[i].name.pointer, name.pointer, name.length) == 0)
        {
            result = scan->seen[i].value;
            *found = true;
        }
    }
    return result;
}

// One assignment statement's tail (the name is `name`): op, constant expression, ';'. The value folds a
// compound op against the scan's seen constants; recorded in `slot` when fill (null to only count).
static void import_scan_assignment(ImportScriptScan* scan, String8 name, bool provide, bool hidden, ImportScriptAssignment* slot)
{
    static const char* const ops[] = { "<<=", ">>=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "=" };
    scan->section_calls = false;
    import_scan_skip(scan);
    const char* op = 0;
    uint64_t oplen = 0;
    for (uint32_t o = 0; o < sizeof(ops) / sizeof(ops[0]); o += 1)
    {
        const uint64_t length = strlen(ops[o]);
        if (scan->position + length <= scan->bytes.length && memcmp(scan->bytes.pointer + scan->position, ops[o], length) == 0)
        {
            op = ops[o];
            oplen = length;
            break;
        }
    }
    if (op == 0)
    {
        if (scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
        }
    }
    else
    {
        scan->position += oplen;
        if (strcmp(op, "=") == 0)
        {
            // A lone symbol (optionally ABSOLUTE-wrapped, optionally followed by one signed constant) the
            // scan has not folded to a constant: record it by name for the conversion to alias (#5036).
            import_scan_skip(scan);
            const uint64_t expr_start = scan->position;
            bool absolute_wrap = false;
            if (scan->bytes.length - scan->position >= 9 && memcmp(scan->bytes.pointer + scan->position, "ABSOLUTE(", 9) == 0)
            {
                absolute_wrap = true;
                scan->position += 9;
                import_scan_skip(scan);
            }
            const uint64_t name_start = scan->position;
            uint64_t end_of_name = scan->position;
            while (end_of_name < scan->bytes.length)
            {
                const char c = scan->bytes.pointer[end_of_name];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$'))
                {
                    break;
                }
                end_of_name += 1;
            }
            bool found_constant = false;
            (void)import_scan_seen(scan, (String8){ .pointer = (char*)scan->bytes.pointer + scan->position, .length = end_of_name - scan->position }, &found_constant);
            const char first_char = scan->position < end_of_name ? scan->bytes.pointer[scan->position] : 0;
            const bool identifier_start = ((first_char >= 'A' && first_char <= 'Z') || (first_char >= 'a' && first_char <= 'z') ||
                                           first_char == '_' || first_char == '.' || first_char == '$') &&
                                          !(end_of_name - scan->position == 1 && first_char == '.');
            if (identifier_start && end_of_name > scan->position && !found_constant)
            {
                uint64_t after = end_of_name;
                int64_t addend = 0;
                bool shaped = true;
                // `dupfn + 4;` / `ABSOLUTE(dupfn - 4);`: one signed constant may follow the name (folded
                // now, seen constants included); a section call inside it defers the whole right-hand side.
                uint64_t tail = after;
                while (tail < scan->bytes.length && (scan->bytes.pointer[tail] == ' ' || scan->bytes.pointer[tail] == '\t'))
                {
                    tail += 1;
                }
                if (tail < scan->bytes.length && (scan->bytes.pointer[tail] == '+' || scan->bytes.pointer[tail] == '-') &&
                    (tail + 1 >= scan->bytes.length || scan->bytes.pointer[tail + 1] != scan->bytes.pointer[tail]))
                {
                    scan->position = tail + 1;
                    const uint64_t operand = import_scan_binary(scan, 8);
                    if (scan->result.error == IMPORT_ERROR_NONE && !scan->section_calls)
                    {
                        addend = scan->bytes.pointer[tail] == '-' ? -(int64_t)operand : (int64_t)operand;
                        after = scan->position;
                    }
                    else
                    {
                        shaped = false;
                    }
                }
                if (shaped && absolute_wrap)
                {
                    while (after < scan->bytes.length && (scan->bytes.pointer[after] == ' ' || scan->bytes.pointer[after] == '\t'))
                    {
                        after += 1;
                    }
                    if (after < scan->bytes.length && scan->bytes.pointer[after] == ')')
                    {
                        after += 1;
                    }
                    else
                    {
                        shaped = false;
                    }
                }
                if (shaped)
                {
                    uint64_t terminator = after;
                    while (terminator < scan->bytes.length &&
                           (scan->bytes.pointer[terminator] == ' ' || scan->bytes.pointer[terminator] == '\t' || scan->bytes.pointer[terminator] == '\r'))
                    {
                        terminator += 1;
                    }
                    // Only a lone identifier (plus the optional wrap and offset) terminated by ';' or the
                    // line counts.
                    const bool lone = terminator >= scan->bytes.length || scan->bytes.pointer[terminator] == ';' ||
                                      scan->bytes.pointer[terminator] == '\n' || scan->bytes.pointer[terminator] == ')';
                    if (lone)
                    {
                        String8 expr = { .pointer = (char*)scan->bytes.pointer + name_start, .length = end_of_name - name_start };
                        if (slot != NULL)
                        {
                            *slot = (ImportScriptAssignment){ .name = name, .value = 0, .provide = provide, .hidden = hidden, .expr = expr, .addend = addend };
                        }
                        scan->position = terminator;
                        if (scan->position < scan->bytes.length && scan->bytes.pointer[scan->position] == ';')
                        {
                            scan->position += 1;
                        }
                        return;
                    }
                }
            }
            // Any other shape folds (or, with a section call, defers) from the right-hand side's start: the
            // look-ahead above may have advanced past ABSOLUTE( and the name.
            scan->position = expr_start;
        }
        scan->section_calls = false;
        const uint64_t rhs_start = scan->position;
        const uint64_t value = import_scan_expression(scan);
        // A section expression's fold is a placeholder: recorded by its text for after layout (#5036).
        const bool deferred = scan->section_calls && scan->result.error == IMPORT_ERROR_NONE;
        uint64_t combined = value;
        bool failed = false;
        if (strcmp(op, "=") != 0)
        {
            bool found = false;
            const uint64_t base = import_scan_seen(scan, name, &found);
            if (!found)
            {
                scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
                failed = true;
            }
            else
            {
                combined = strcmp(op, "+=") == 0    ? base + value :
                           strcmp(op, "-=") == 0    ? base - value :
                           strcmp(op, "*=") == 0    ? base * value :
                           strcmp(op, "/=") == 0    ? (value != 0 ? base / value : 0) :
                           strcmp(op, "%=") == 0    ? (value != 0 ? base % value : 0) :
                           strcmp(op, "&=") == 0    ? base & value :
                           strcmp(op, "|=") == 0    ? base | value :
                           strcmp(op, "^=") == 0    ? base ^ value :
                           strcmp(op, "<<=") == 0   ? base << value :
                                                      base >> value;
                if ((strcmp(op, "/=") == 0 || strcmp(op, "%=") == 0) && value == 0)
                {
                    scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
                    failed = true;
                }
            }
        }
        if (deferred && strcmp(op, "=") != 0 && !failed)
        {
            // A compound op on a section expression has no folded base to combine with (#5036).
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
            failed = true;
        }
        if (!failed)
        {
            const uint64_t expr_end = scan->position;
            if (import_scan_peek(scan) == ';')
            {
                scan->position += 1;
            }
            const ImportScriptAssignment recorded = deferred
                ? (ImportScriptAssignment){ .name = name, .value = 0, .provide = provide, .hidden = hidden,
                                            .expr = { .pointer = (char*)scan->bytes.pointer + rhs_start, .length = expr_end - rhs_start },
                                            .section_expr = true }
                : (ImportScriptAssignment){ .name = name, .value = combined, .provide = provide, .hidden = hidden };
            if (slot != NULL)
            {
                *slot = recorded;
            }
            if (scan->seen_count == scan->seen_capacity)
            {
                const uint32_t capacity = scan->seen_capacity != 0 ? scan->seen_capacity * 2 : 16;
                ImportScriptAssignment* grown = BUSTER_ARENA_PUSH_ARRAY(scan->arena, ImportScriptAssignment, capacity);
                if (grown == 0)
                {
                    scan->result = import_fail(IMPORT_ERROR_MEMORY, scan->start);
                    failed = true;
                }
                else
                {
                    if (scan->seen_count != 0)
                    {
                        memcpy(grown, scan->seen, (uint64_t)scan->seen_count * sizeof(ImportScriptAssignment));
                    }
                    scan->seen = grown;
                    scan->seen_capacity = capacity;
                }
            }
            if (!failed)
            {
                scan->seen[scan->seen_count++] = recorded;
            }
        }
    }
}


static void import_script_directive(ImportScript* script, ImportScriptScan* scan, String8 word, bool fill);

// An assignment's name: up to whitespace or an operator character (the import lexer's words glue `foo=1;`
// into one, so the statement is re-read from its start when it is one).
static String8 import_scan_assignment_name(ImportScriptScan* scan)
{
    import_scan_skip(scan);
    const uint64_t begin = scan->position;
    while (scan->result.error == IMPORT_ERROR_NONE && scan->position < scan->bytes.length)
    {
        const char c = scan->bytes.pointer[scan->position];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == '=' || c == '<' || c == '>' || c == '+' || c == '-' ||
            c == '*' || c == '/' || c == '%' || c == '&' || c == '|' || c == '^' || c == ';' || c == '(' || c == ')' || c == ',' || c == '{' ||
            c == '}' || c == '"')
        {
            break;
        }
        scan->position += 1;
    }
    return (String8){ .pointer = scan->bytes.pointer + begin, .length = scan->position - begin };
}

// One VERSION block's tail (#5036): '{' node '{' (global|local ':' names ';')* '}' ';'? '}' — the node name
// is not kept (no version definitions are emitted yet, #5025), its patterns are, as --version-script's are.
static void import_script_version(ImportScript* script, ImportScriptScan* scan, bool fill)
{
    import_scan_take(scan, "{");
    while (scan->result.error == IMPORT_ERROR_NONE && import_scan_peek(scan) != '}')
    {
        String8 node = import_scan_word(scan);
        if (node.length == 0 || import_scan_peek(scan) != '{')
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
            break;
        }
        scan->position += 1;
        bool global = true;
        while (scan->result.error == IMPORT_ERROR_NONE && import_scan_peek(scan) != '}')
        {
            if (import_scan_peek(scan) == ';')
            {
                scan->position += 1;
                continue;
            }
            String8 pattern = import_scan_word(scan);
            if (pattern.length == 0)
            {
                scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
                break;
            }
            // `global:`/`local:` with the colon glued to the word or standing alone, as scripts write both.
            if ((pattern.length == 6 && memcmp(pattern.pointer, "global", 6) == 0 && import_scan_peek(scan) == ':') ||
                (pattern.length == 7 && memcmp(pattern.pointer, "global:", 7) == 0))
            {
                if (pattern.length == 6)
                {
                    scan->position += 1;
                }
                global = true;
                continue;
            }
            if ((pattern.length == 5 && memcmp(pattern.pointer, "local", 5) == 0 && import_scan_peek(scan) == ':') ||
                (pattern.length == 6 && memcmp(pattern.pointer, "local:", 6) == 0))
            {
                if (pattern.length == 5)
                {
                    scan->position += 1;
                }
                global = false;
                continue;
            }
            if (pattern.length == 6 && memcmp(pattern.pointer, "extern", 6) == 0)
            {
                scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
                break;
            }
            if (fill)
            {
                if (global)
                {
                    script->version_globals[script->version_global_count] = pattern;
                }
                else
                {
                    script->version_locals[script->version_local_count] = pattern;
                }
            }
            if (global)
            {
                script->version_global_count += 1;
            }
            else
            {
                script->version_local_count += 1;
            }
            if (import_scan_peek(scan) == ',')
            {
                scan->position += 1;
            }
        }
        import_scan_take(scan, "}");
        if (import_scan_peek(scan) == ';')
        {
            scan->position += 1;
        }
    }
    import_scan_take(scan, "}");
    if (import_scan_peek(scan) == ';')
    {
        scan->position += 1;
    }
}

// One statement beyond OUTPUT_FORMAT/INPUT/GROUP (#5036), `word` its first word (scan past it): ENTRY,
// EXTERN, SEARCH_DIR, INCLUDE, OUTPUT_ARCH, TARGET, ASSERT, NOCROSSREFS, VERSION, the PROVIDE/HIDDEN
// wrappers, and a bare assignment. In pass 0 (fill false) it only counts and validates; `slot` naming in
// assignments is the seen list's own record.
static void import_script_directive(ImportScript* script, ImportScriptScan* scan, String8 word, bool fill)
{
    const bool named = word.length == 5 && memcmp(word.pointer, "ENTRY", 5) == 0;
    const bool externs = word.length == 6 && memcmp(word.pointer, "EXTERN", 6) == 0;
    const bool searches = word.length == 10 && memcmp(word.pointer, "SEARCH_DIR", 10) == 0;
    const bool includes = word.length == 7 && memcmp(word.pointer, "INCLUDE", 7) == 0;
    const bool arch = (word.length == 11 && memcmp(word.pointer, "OUTPUT_ARCH", 11) == 0) || (word.length == 6 && memcmp(word.pointer, "TARGET", 6) == 0);
    const bool asserts = word.length == 6 && memcmp(word.pointer, "ASSERT", 6) == 0;
    const bool nocross = word.length == 11 && memcmp(word.pointer, "NOCROSSREFS", 11) == 0;
    const bool version = word.length == 7 && memcmp(word.pointer, "VERSION", 7) == 0;
    const bool hidden_wrap = word.length == 6 && memcmp(word.pointer, "HIDDEN", 6) == 0;
    const bool provide_wrap = word.length == 7 && memcmp(word.pointer, "PROVIDE", 7) == 0;
    const bool provide_hidden_wrap = word.length == 14 && memcmp(word.pointer, "PROVIDE_HIDDEN", 14) == 0;
    if (named || externs || searches)
    {
        import_scan_take(scan, "(");
        String8 value = import_scan_word(scan);
        if (value.length == 0 && scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
        }
        if (named)
        {
            script->entry = value;
        }
        else if (externs)
        {
            if (fill)
            {
                script->undefined[script->undefined_count] = value;
            }
            script->undefined_count += 1;
        }
        else
        {
            if (fill)
            {
                script->searches[script->search_count] = value;
            }
            script->search_count += 1;
        }
        import_scan_take(scan, ")");
    }
    else if (includes)
    {
        String8 value = import_scan_word(scan);
        if (value.length == 0 && scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
        }
        if (fill)
        {
            script->includes[script->include_count] = value;
        }
        script->include_count += 1;
    }
    else if (arch)
    {
        import_scan_take(scan, "(");
        bool x86_64 = false;
        while (scan->result.error == IMPORT_ERROR_NONE && import_scan_peek(scan) != ')' && import_scan_peek(scan) != 0)
        {
            String8 value = import_scan_word(scan);
            if (value.length == 0)
            {
                break;
            }
            for (uint64_t i = 0; i + 6 <= value.length; i += 1)
            {
                x86_64 = x86_64 || memcmp(value.pointer + i, "x86-64", 6) == 0;
            }
            if (import_scan_peek(scan) == ',')
            {
                scan->position += 1;
            }
        }
        import_scan_take(scan, ")");
        if (!x86_64 && scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
        }
    }
    else if (asserts)
    {
        import_scan_take(scan, "(");
        scan->section_calls = false;
        const uint64_t value = import_scan_expression(scan);
        import_scan_take(scan, ",");
        import_scan_skip(scan);
        const uint64_t message_at = scan->position;
        String8 message = import_scan_word(scan);
        const bool said = message.length != 0 || (message_at < scan->bytes.length && scan->bytes.pointer[message_at] == '"');
        if (!said && scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_SCRIPT, scan->start);
        }
        import_scan_take(scan, ")");
        if (scan->section_calls && scan->result.error == IMPORT_ERROR_NONE)
        {
            // An ASSERT over a section's address or size is valued after layout, which the scan cannot do.
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
        }
        if (value == 0 && scan->result.error == IMPORT_ERROR_NONE)
        {
            scan->result = import_fail(IMPORT_ERROR_ASSERTION, message_at);
        }
    }
    else if (nocross)
    {
        // Accepted without the cross-reference check (documented): the listed sections' cross references
        // are not searched for in the fixed layout.
        import_scan_take(scan, "(");
        while (scan->result.error == IMPORT_ERROR_NONE && import_scan_peek(scan) != ')' && import_scan_peek(scan) != 0)
        {
            if (import_scan_word(scan).length == 0)
            {
                break;
            }
            if (import_scan_peek(scan) == ',')
            {
                scan->position += 1;
            }
        }
        import_scan_take(scan, ")");
    }
    else if (version)
    {
        import_script_version(script, scan, fill);
    }
    else if (hidden_wrap || provide_wrap || provide_hidden_wrap)
    {
        import_scan_take(scan, "(");
        String8 name = import_scan_assignment_name(scan);
        ImportScriptAssignment slot = { 0 };
        import_scan_assignment(scan, name, provide_wrap || provide_hidden_wrap, hidden_wrap || provide_hidden_wrap, fill ? &slot : NULL);
        if (fill && scan->result.error == IMPORT_ERROR_NONE)
        {
            script->assignments[script->assignment_count] = slot;
        }
        script->assignment_count += 1;
        import_scan_take(scan, ")");
        if (import_scan_peek(scan) == ';')
        {
            scan->position += 1;
        }
    }
    else
    {
        // A bare assignment, or a command this linker doesn't take. Re-read from the statement's start:
        // the lexer may have glued the name, operator and value into one word.
        scan->position = scan->start;
        const String8 name = import_scan_assignment_name(scan);
        ImportScriptAssignment slot = { 0 };
        import_scan_assignment(scan, name, false, false, fill ? &slot : NULL);
        if (scan->result.error == IMPORT_ERROR_NONE)
        {
            if (fill)
            {
                script->assignments[script->assignment_count] = slot;
            }
            script->assignment_count += 1;
        }
        else if (scan->result.error == IMPORT_ERROR_SCRIPT && scan->result.offset == scan->start)
        {
            scan->result = import_fail(IMPORT_ERROR_UNSUPPORTED_SCRIPT, scan->start);
        }
    }
}

static ImportResult import_script(ImportScript* script, String8 bytes, Arena* arena)
{
    ImportResult result = { 0 };
    *script = (ImportScript){ 0 };
    // Two passes: count the inputs, then fill them.
    for (uint32_t pass = 0; result.error == IMPORT_ERROR_NONE && pass < 2; pass += 1)
    {
        if (pass == 1)
        {
            script->inputs = BUSTER_ARENA_PUSH_ARRAY(arena, ImportScriptInput, script->input_count);
            script->undefined = BUSTER_ARENA_PUSH_ARRAY(arena, String8, script->undefined_count);
            script->searches = BUSTER_ARENA_PUSH_ARRAY(arena, String8, script->search_count);
            script->includes = BUSTER_ARENA_PUSH_ARRAY(arena, String8, script->include_count);
            script->assignments = BUSTER_ARENA_PUSH_ARRAY(arena, ImportScriptAssignment, script->assignment_count);
            script->version_globals = BUSTER_ARENA_PUSH_ARRAY(arena, String8, script->version_global_count);
            script->version_locals = BUSTER_ARENA_PUSH_ARRAY(arena, String8, script->version_local_count);
            result = (script->inputs == 0 && script->input_count != 0) || (script->undefined == 0 && script->undefined_count != 0) ||
                             (script->searches == 0 && script->search_count != 0) || (script->includes == 0 && script->include_count != 0) ||
                             (script->assignments == 0 && script->assignment_count != 0) ||
                             (script->version_globals == 0 && script->version_global_count != 0) ||
                             (script->version_locals == 0 && script->version_local_count != 0)
                         ? import_fail(IMPORT_ERROR_MEMORY, 0)
                         : result;
            script->input_count = 0;
            script->undefined_count = 0;
            script->search_count = 0;
            script->include_count = 0;
            script->assignment_count = 0;
            script->version_global_count = 0;
            script->version_local_count = 0;
        }
        ImportLexer lexer = {
            .bytes = bytes,
        };
        ImportScriptScan scan = { .bytes = bytes, .arena = arena };
        ImportToken token = import_next_token(&lexer);
        while (result.error == IMPORT_ERROR_NONE && token != IMPORT_TOKEN_END)
        {
            const bool command = token == IMPORT_TOKEN_WORD && !lexer.quoted;
            const String8 name = lexer.word;
            const uint64_t command_start = lexer.start;
            const bool format = command && import_equal(name, "OUTPUT_FORMAT");
            const bool inputs = command && (import_equal(name, "GROUP") || import_equal(name, "INPUT"));
            if (!format && !inputs && command)
            {
                // A further command or an assignment (#5036), parsed over the raw bytes from the word's end.
                scan.position = lexer.position;
                scan.start = command_start;
                scan.result = (ImportResult){ 0 };
                import_script_directive(script, &scan, name, pass == 1);
                result = scan.result;
                lexer.position = scan.position;
                token = result.error == IMPORT_ERROR_NONE ? import_next_token(&lexer) : token;
                result = token == IMPORT_TOKEN_ERROR && result.error == IMPORT_ERROR_NONE ? import_fail(IMPORT_ERROR_SCRIPT, lexer.start) : result;
                continue;
            }
            if ((!format && !inputs) || import_next_token(&lexer) != IMPORT_TOKEN_OPEN)
            {
                result = import_fail(IMPORT_ERROR_SCRIPT, command_start);
            }
            // The command's arguments up to its ')': for OUTPUT_FORMAT, names; for GROUP and INPUT, inputs, which
            // AS_NEEDED ( ... ) marks. Commas separate arguments or not, as in GNU ld.
            bool as_needed = false;
            bool closed = false;
            while (result.error == IMPORT_ERROR_NONE && !closed)
            {
                token = import_next_token(&lexer);
                const bool needed_group = inputs && token == IMPORT_TOKEN_WORD && !lexer.quoted && import_equal(lexer.word, "AS_NEEDED");
                if (token == IMPORT_TOKEN_CLOSE)
                {
                    closed = !as_needed;
                    as_needed = false;
                }
                else if (needed_group && as_needed)
                {
                    result = import_fail(IMPORT_ERROR_SCRIPT, lexer.start);
                }
                else if (needed_group)
                {
                    as_needed = import_next_token(&lexer) == IMPORT_TOKEN_OPEN;
                    result = as_needed ? result : import_fail(IMPORT_ERROR_SCRIPT, lexer.start);
                }
                else if (token == IMPORT_TOKEN_WORD && inputs && script->input_count == UINT32_MAX)
                {
                    result = import_fail(IMPORT_ERROR_SCRIPT, lexer.start);
                }
                else if (token == IMPORT_TOKEN_WORD && inputs)
                {
                    const bool library = !lexer.quoted && import_starts_with(lexer.word, "-l") && lexer.word.length > 2;
                    if (pass == 1)
                    {
                        script->inputs[script->input_count] = (ImportScriptInput){
                            .name = {
                                .pointer = lexer.word.pointer + (library ? 2 : 0),
                                .length = lexer.word.length - (library ? 2 : 0),
                            },
                            .library = library,
                            .as_needed = as_needed,
                        };
                    }
                    script->input_count += 1;
                }
                else if (token != IMPORT_TOKEN_COMMA && token != IMPORT_TOKEN_WORD)
                {
                    result = import_fail(IMPORT_ERROR_SCRIPT, lexer.start);
                }
            }
            token = result.error == IMPORT_ERROR_NONE ? import_next_token(&lexer) : token;
            result = token == IMPORT_TOKEN_ERROR ? import_fail(IMPORT_ERROR_SCRIPT, lexer.start) : result;
        }
    }
    return result;
}
