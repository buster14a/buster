// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The object writer: relocatable ELF objects (ET_REL, what `cc -c` writes) from the link representation (link.c), for
// GNU ld, lld, mold, wild and this linker (docs/object-writer-and-linker.md, "The object writer (-c)").
//
// An object holds one unit (atoms.unit, a translation unit), in sections in this order:
//   - a section per class its atoms have (object_class_sections), in class order, or with function sections one per
//     TEXT atom, .text.<the name of its symbol at offset 0>, each followed by its .rela section if its atoms have
//     fixups. In a section, each atom starts at the next multiple of its alignment, in id order, and the gaps are int3
//     in code and zero elsewhere;
//   - with ObjectOptions.debug's entry for the unit, the DWARF of its functions (#395): debug.c's .debug_info,
//     .debug_abbrev, .debug_line, .debug_addr and .debug_rnglists, unallocated, each followed by its .rela section if it
//     has relocations (ObjectDebug says which);
//   - .note.GNU-stack, without which linkers assume the code needs an executable stack, and .comment;
//   - .symtab, then .symtab_shndx when a section's index reaches SHN_LORESERVE (65,280), .strtab and .shstrtab.
// The symbols are, in order: the null symbol; an STT_FILE with the source's name; the section symbols relocations refer
// to; the unit's local symbols, those without a name (a string literal's) named .LC0, .LC1 and so on, as GCC names
// them; then, from .symtab's sh_info, its global and weak symbols, and those its fixups refer to that it doesn't
// define, undefined, without a type but TLS's as GNU as writes them. A local symbol needs a name: wild 0.10 never
// finishes a link with a relocation against one without a name in a string pool. Past SHN_LORESERVE sections, e_shnum
// and e_shstrndx move into section 0 and a symbol's section index into .symtab_shndx, as the gABI has it.
//
// A relocation per fixup has the type its kind names (object_relocation_types: CALL_GOT's GOTPCRELX and LOAD_GOT's
// REX_GOTPCRELX only on the instructions the psABI lets a linker rewrite, which link_add_code_fixups enforces), the
// fixup's addend (relative to the field) and the target. A local target is replaced by its section's symbol, with the
// target's offset added to the addend, where GNU as and LLVM do so: for every kind but the GOT, TLS and size kinds,
// whose linkers need the symbol itself, not for an IFUNC, whose linkers resolve it through the symbol (a call or an
// address through its section's symbol would reach the resolver), and not into a string pool with a PC-relative kind or
// an addend, since linkers split pools by string and the section's symbol would then name the wrong string. The fields
// are already zero: link_add_code_fixups zeroes code's, and data's are zero, as GNU as writes them. An object that
// defines an IFUNC or GNU unique symbol, or has a section whose descriptor's flags have SHF_GNU_RETAIN (#147's retain attribute), is
// ELFOSABI_GNU, as GNU as and LLVM mark it (LLVM's markGnuAbi), and others ELFOSABI_SYSV.
//
// An absolute symbol (BUSTER_LINK_SOURCE_ABSOLUTE) is in no unit, so no object could define it as the link does:
// object_prepare refuses a link with one, rather than writing objects that leave it undefined. The direct path's
// programs have none: only an imported object's (the static runtime's) do, which no object is written for.
//
// Count, place, fill (docs/object-writer-and-linker.md, "Lanes", rule 3):
//   - object_prepare, once per link, for the units its caller says the link has (an empty translation unit, without
//     atoms, still gets its object): the atoms grouped by unit and class, the symbols defined in atoms by unit (locals
//     first) with what each one is to its unit's object, each symbol's name's bytes and each unit's, each TEXT atom's
//     name and each unit's cost, by counting sorts.
//   - object_build, per unit: counts the sections (their sizes, alignments and fixups), the symbols and the string
//     tables' bytes; places the section and symbol indices, the names and the file's ranges, with checked arithmetic;
//     then fills each range once into one buffer of exactly the object's size. Nothing is allocated per symbol or
//     relocation, and no buffer grows. One pass over the unit's fixups finds every symbol they refer to, the undefined
//     ones in the order the fixups first refer to them, and what each one is to the object (ObjectSymbols: a local, a
//     global the unit defines or an undefined one, and its place among them), which the fill then reads for each
//     relocation rather than working it out again.
//   - object_write_file: one write, over the old file in place or into a new one.
// The record writers stay scalar: the document measured the AVX-512 transpose of Elf64_Rela no faster, since writing
// the records is bound by stores.
//
// Lanes: an object is a few microseconds of work, too little to split across lanes, so object_write_units gives each
// lane whole objects, parts of the units by cost taken from the counter (rule 1). Each object is built in its lane's
// scratch arena with its lane's ObjectSymbols, and object_build writes only its own unit's entries of the shared
// per-atom columns.
//
// main.c includes this file after link.c, whose representation it reads, and lane.c, whose arenas and lanes it uses.
// Layout, in this order:
//   - API: ObjectError, ObjectDebug, ObjectOptions, ObjectUnits, the symbol codes (BUSTER_OBJECT_SYMBOL_*),
//     ObjectSymbols, Object and the entry points' prototypes.
//   - Formats: object_class_sections, object_relocation_types and the names of the other sections.
//   - Preparing: object_prepare and object_map_symbols.
//   - Building: ObjectSection, ObjectBuilder, object_count_sections,
//     object_count_symbols, object_count_debug, object_place, the fill (object_fill_sections, object_fill_relocations,
//     object_fill_debug, object_fill_symbols, object_fill_headers) and object_build.
//   - Writing: object_write_file and object_write_units.

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <errno.h>
#include <elf.h>

// OS-dependent includes
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

// CPU architecture dependent includes
#include "host_isa.h"

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef enum ObjectError
{
    OBJECT_ERROR_NONE,
    // An arena can't hold the object, or what building it needs.
    OBJECT_ERROR_FULL,
    // The unit doesn't exist, or the object would have more sections, symbols or string bytes than ELF64's 32-bit
    // fields hold, or more bytes than 64 bits count.
    OBJECT_ERROR_RANGE,
    // A system call failed writing the file; errno says why.
    OBJECT_ERROR_FILE,
    // ObjectOptions.debug's entry for the unit isn't the DWARF of its functions as ObjectDebug describes it, or the
    // entries aren't the units'.
    OBJECT_ERROR_DEBUG,
} ObjectError;

// debug.c's sections, in its order (DebugSectionKind), and the fields of a unit's .debug_info that point into the other
// four (debug.c's DebugOutput.fields, of .debug_abbrev, .debug_line, .debug_addr and .debug_rnglists).
#include "native_debug.h"

#define BUSTER_OBJECT_DEBUG_SECTIONS BUSTER_NATIVE_DEBUG_SECTIONS
#define BUSTER_OBJECT_DEBUG_FIELDS 4
#define BUSTER_OBJECT_DEBUG_INFO 0
#define BUSTER_OBJECT_DEBUG_ABBREV 1
#define BUSTER_OBJECT_DEBUG_LINE 2
#define BUSTER_OBJECT_DEBUG_ADDR 3
#define BUSTER_OBJECT_DEBUG_RNGLISTS 4

// The DWARF of the unit's functions (#395), as debug.c writes it before final layout, in units, as ExecutableDebug takes
// them: each section's slice the units' contributions one after another, each unit after the first written at its
// contributions' places (DebugOutput.bases), and `functions` and `line_addresses` the units' functions one unit after
// another, unit k having unit_functions[k] of them (unit_count 0: one unit of all of them), each line address an offset
// in the whole .debug_line slice. The object holds the five sections, unallocated, and the relocations a linker
// resolves where it puts the object's contributions and functions:
//   - each unit's four fields that point into its other sections (`fields`, unit k's from 4k: its DebugOutput.fields of
//     .debug_abbrev, .debug_line, .debug_addr and .debug_rnglists, in that order, as offsets in the whole .debug_info
//     slice), an R_X86_64_32 against that section's symbol, with the offset the field holds as its addend;
//   - each function's address, in its unit's .debug_addr contribution (unit k's after the earlier units' 8 + 8n bytes:
//     function i of it 8 + 8i into it) and in .debug_line at its line address, an R_X86_64_64 against its section's
//     symbol with its offset there as the addend, as GNU as relocates a label at a function's start: its own
//     definition's address, which no other definition of its name takes over.
// Those fields hold zero in the object, where the relocations put their values. The functions are ordinary ones
// (BUSTER_LINK_SYMBOL_FUNCTION) the unit defines in TEXT atoms: object_build refuses a descriptor that isn't the unit's,
// whose headers aren't debug.c's, or whose fields, addresses or line addresses aren't where debug.c puts them, with
// OBJECT_ERROR_DEBUG (object_debug_valid has the checks). The caller keeps the slices and columns alive and unchanged
// through object_build.
typedef struct ObjectDebug ObjectDebug;
struct ObjectDebug
{
    String8 sections[BUSTER_OBJECT_DEBUG_SECTIONS];
    NativeDebugExtra extra;
    const SymbolId* functions;
    const uint32_t* line_addresses;
    uint32_t function_count;
    const uint32_t* unit_functions;
    uint32_t unit_count;
    const uint32_t* fields;
};

// Optional producer-owned descriptors, indexed by AtomId: an atom's section, by name, type, flags and entry size. Atoms
// with equal descriptors share a section, in id order, after the atoms of their class's own (#619: -c's named sections,
// which a definition's section attribute or a #pragma clang section setting gives it): an atom without one (an empty
// name) and one whose descriptor is its class's own section's go in that, as without the table. Names are counted
// slices, not NUL-terminated strings. A non-null table must cover every atom including id 0. A descriptor with
// SHF_LINK_ORDER names in `link` an atom of its unit and of an earlier class, whose section is its sh_link (#1447:
// patchable_function_entry's entries, linked to their functions'), and descriptors of other links are other sections, as
// clang's object has one per function; any other descriptor's `link` is 0. An explicit `identity` keeps otherwise
// equal descriptors in separate sections, as the assembler needs for linked-order sections naming different labels
// in the same input section.
typedef struct ObjectAtomSection ObjectAtomSection;
struct ObjectAtomSection
{
    String8 name;
    uint32_t type;
    uint64_t flags;
    uint64_t entry_size;
    AtomId link;
    uint32_t identity;
};

typedef struct ObjectOptions ObjectOptions;
struct ObjectOptions
{
    // A section per TEXT atom, as -ffunction-sections, rather than one .text.
    bool function_sections;
    const ObjectAtomSection* atom_sections;
    uint32_t atom_section_count;
    // Optional bytes indexed by SymbolId: discard a marked local unless a relocation needs its own symbol.
    const uint8_t* temporary_symbols;
    uint32_t temporary_symbol_count;
    // Optional, for an assembler's objects (#1115): undefined symbols the object lists though no relocation refers to
    // them, after those that do, in this order (each that GNU as lists: `.globl x`, `.size x, 4`, an alias's target, the
    // _GLOBAL_OFFSET_TABLE_ it declares). A common symbol is no undefined one: BUSTER_LINK_SYMBOL_COMMON's (#147).
    const SymbolId* declared_symbols;
    uint32_t declared_symbol_count;
    // Optional, for an assembler's objects (#1115): indexed by SymbolId, a defined symbol's st_size, at least the Link's.
    // GNU as writes a size that reaches past the symbol's section end (`.size` beyond it, or `.set tail, object+2` of a
    // 4-byte object, which takes its size), where a Link symbol lies within its atom.
    const uint64_t* symbol_sizes;
    uint32_t symbol_size_count;
    // For an assembler's objects (#1115): an undefined symbol keeps its type and size, as GNU as writes `.type x,
    // @function` and `.size x, 4` of one; otherwise only TLS's, as compilers write an undefined symbol of every other.
    bool undefined_types;
    // Position-independent code's (#2101): an unwind table's PC32 to a global or weak symbol the object defines (an FDE's
    // initial location, its function) refers to the symbol's section symbol, as an assembler writes it from a local label,
    // so that a link of a shared library, where another module may preempt the symbol, takes it.
    bool local_unwind;
    // The DWARF of each unit's functions, indexed by unit (debug_count of them, the units' count), or null for none:
    // each object takes its unit's entry (in object_write_units too), and an entry without sections or functions gives
    // it none. A unit's entry describes its functions alone: object_build refuses another unit's.
    const ObjectDebug* debug;
    uint32_t debug_count;
};

// What object_prepare finds once for a link, which every unit's object reads.
typedef struct ObjectUnits ObjectUnits;
struct ObjectUnits
{
    // Units 0 to count - 1, as object_prepare was given them: every atoms.unit is one of them.
    uint32_t count;
    // The atoms by unit, then class, then id: unit u's atoms of class c are from atoms[atom_begin[u * BUSTER_LINK_CLASS_COUNT
    // + c]] up to the next entry's.
    AtomId* atoms;
    uint32_t* atom_begin;
    // The symbols defined in atoms, by unit, its local ones first, then by id: unit u's locals are from
    // symbols[symbol_begin[2 * u]], and its global and weak ones from symbols[symbol_begin[2 * u + 1]] up to
    // symbols[symbol_begin[2 * u + 2]].
    SymbolId* symbols;
    uint32_t* symbol_begin;
    // Each symbol's unit in the high 32 bits (UINT32_MAX without an atom), and in the low ones what it is to that unit's
    // object (BUSTER_OBJECT_SYMBOL_LOCAL or _GLOBAL, _IN_POOL, _IFUNC, and its place among the unit's local symbols or
    // its global and weak ones): what an object needs of a symbol it meets, in one load.
    uint64_t* symbol_info;
    // Each symbol's name's bytes in .strtab, with its NUL, or 0 without a name; and each unit's for its own symbols, the
    // names given to its local symbols without one among them.
    uint32_t* symbol_name_bytes;
    uint64_t* unit_name_bytes;
    // Each unit's object's EI_OSABI: ELFOSABI_GNU if it defines an IFUNC or UNIQUE, otherwise ELFOSABI_SYSV (and ELFOSABI_GNU
    // where a section's descriptor has SHF_GNU_RETAIN, which object_build finds: ObjectBuilder.retained).
    uint8_t* unit_abi;
    // A TEXT atom's name, for its own section with function sections: its first named symbol at offset 0's, or 0.
    NameId* atom_name;
    // The units' inclusive prefix sums of their costs (atoms' bytes, and fixups and symbols at a record's bytes each), by
    // which object_write_units cuts them into parts.
    uint64_t* cost_prefix;
    // lane_parts_by_cost's boundaries, which the lanes share: one more than the most parts it cuts the units into for a
    // group of any size, which is no more than the units and BUSTER_LANE_MAX_PARTS (two entries for one unit, as -c's).
    uint64_t* part_boundaries;
    // Each atom's section in its object, among object_build's sections of atoms (numbered from 0 in the order it makes
    // them, which is their order in the object), and its offset there. object_build writes its own unit's.
    uint32_t* atom_section;
    uint64_t* atom_offset;
};

// What a symbol is to an object (ObjectUnits.symbol_info and ObjectSymbols.entries' low 32 bits): what kind of symbol
// (in the top two bits) and its place among the object's symbols of that kind (in the bits below
// BUSTER_OBJECT_SYMBOL_IFUNC). A local one in a string pool has BUSTER_OBJECT_SYMBOL_IN_POOL too, and a local IFUNC
// BUSTER_OBJECT_SYMBOL_IFUNC, which decide whether a relocation can refer to its section's symbol instead
// (object_uses_section_symbol).
#define BUSTER_OBJECT_SYMBOL_LOCAL 0x00000000u
#define BUSTER_OBJECT_SYMBOL_GLOBAL 0x40000000u
#define BUSTER_OBJECT_SYMBOL_UNDEFINED 0x80000000u
#define BUSTER_OBJECT_SYMBOL_KIND 0xc0000000u
#define BUSTER_OBJECT_SYMBOL_KIND_SHIFT 30
#define BUSTER_OBJECT_SYMBOL_IN_POOL 0x20000000u
#define BUSTER_OBJECT_SYMBOL_IFUNC 0x10000000u
#define BUSTER_OBJECT_SYMBOL_PLACE 0x0fffffffu

// What a lane's objects know of each of the link's symbols, one object after another: entry s is the stamp of the
// object being built when it first met symbol s (in the high 32 bits) and what s is to that object (a code,
// BUSTER_OBJECT_SYMBOL_*). Each object takes the next stamp, so that no object clears what the one before it set.
typedef struct ObjectSymbols ObjectSymbols;
struct ObjectSymbols
{
    uint64_t* entries;
    uint64_t count;
    uint32_t stamp;
};

// An object in memory, as object_build returns it.
typedef struct Object Object;
struct Object
{
    // Its bytes, on the arena object_build was given, and how many.
    uint8_t* bytes;
    uint64_t size;
    uint64_t section_count;
    uint64_t symbol_count;
    uint64_t relocation_count;
    ObjectError error;
};

// Groups the link's atoms and symbols by unit, with what object_build needs, from `arena`, for units 0 to count - 1:
// the caller's translation units, which an atomless one is among, since its object is still written. Returns false if
// an atom's unit isn't below count, the link has an absolute symbol (see the orientation comment), or the arena can't
// hold them (or the scratch arena the counting sorts' cursors).
static __attribute__((unused)) bool object_prepare(ObjectUnits* units, const Link* link, uint32_t count, Arena* arena);
// The calling lane's ObjectSymbols for the link's symbols, from `arena`. Returns false if the arena can't hold them.
static __attribute__((unused)) bool object_map_symbols(ObjectSymbols* symbols, const Link* link, Arena* arena);
// Builds unit `unit`'s object in memory, its STT_FILE named `source_name`: its bytes are pushed on `arena`, and what
// building needs comes from a scratch arena that isn't `arena`. The link must be one link_check accepts, `units`
// object_prepare's for it, and `symbols` the calling lane's object_map_symbols for it.
static __attribute__((unused)) Object object_build(const Link* link, ObjectUnits* units, ObjectSymbols* symbols, uint32_t unit, ObjectOptions options, String8 source_name,
                                                   Arena* arena);
// Writes `size` bytes to the file at `path` (see the function for how).
static __attribute__((unused)) ObjectError object_write_file(const char* path, const uint8_t* bytes, uint64_t size);
// Every lane of the group calls it with the same arguments: it writes each unit's object to paths[unit], its STT_FILE
// named source_names[unit], each lane building whole objects in its scratch arenas, and errors[unit] gets each one's
// error (OBJECT_ERROR_FULL for every unit if a lane can't hold what it needs to start). Returns whether every object was
// written, the same on every lane; like lane_sync, it waits for every lane.
static __attribute__((unused)) bool object_write_units(const Link* link, ObjectUnits* units, ObjectOptions options, const char* const* paths, const String8* source_names,
                                                       ObjectError* errors);

// ---------------------------------------------------------------------------------------------------------------------
// Formats

// A section of atoms: its name, type and flags, and the size of its entries (for the merged strings and the arrays of
// pointers), by the class of its atoms.
typedef struct ObjectSectionFormat ObjectSectionFormat;
struct ObjectSectionFormat
{
    const char* name;
    // The name's bytes but its NUL, which the object's section names take without a strlen of each (#1629).
    uint32_t name_length;
    uint32_t type;
    uint64_t flags;
    uint64_t entry_size;
};

static const ObjectSectionFormat object_class_sections[BUSTER_LINK_CLASS_COUNT] = {
    [BUSTER_LINK_CLASS_NONE] = {
        .name = "",
        .name_length = sizeof("") - 1,
        .type = SHT_NULL,
        .flags = 0,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_RODATA] = {
        .name = ".rodata",
        .name_length = sizeof(".rodata") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC,
        .entry_size = 0,
    },
    // Strings of one-byte characters, each ending with a NUL, which linkers merge.
    [BUSTER_LINK_CLASS_STRINGS] = {
        .name = ".rodata.str1.1",
        .name_length = sizeof(".rodata.str1.1") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC | SHF_MERGE | SHF_STRINGS,
        .entry_size = 1,
    },
    // Unwind tables, the type GNU as gives .eh_frame on x86-64.
    [BUSTER_LINK_CLASS_EH_FRAME] = {
        .name = ".eh_frame",
        .name_length = sizeof(".eh_frame") - 1,
        .type = SHT_X86_64_UNWIND,
        .flags = SHF_ALLOC,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_TEXT] = {
        .name = ".text",
        .name_length = sizeof(".text") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC | SHF_EXECINSTR,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_INIT] = {
        .name = ".init",
        .name_length = sizeof(".init") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC | SHF_EXECINSTR,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_FINI] = {
        .name = ".fini",
        .name_length = sizeof(".fini") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC | SHF_EXECINSTR,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_TDATA] = {
        .name = ".tdata",
        .name_length = sizeof(".tdata") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_WRITE | SHF_ALLOC | SHF_TLS,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_TBSS] = {
        .name = ".tbss",
        .name_length = sizeof(".tbss") - 1,
        .type = SHT_NOBITS,
        .flags = SHF_WRITE | SHF_ALLOC | SHF_TLS,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_INIT_ARRAY] = {
        .name = ".init_array",
        .name_length = sizeof(".init_array") - 1,
        .type = SHT_INIT_ARRAY,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 8,
    },
    [BUSTER_LINK_CLASS_FINI_ARRAY] = {
        .name = ".fini_array",
        .name_length = sizeof(".fini_array") - 1,
        .type = SHT_FINI_ARRAY,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 8,
    },
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = {
        .name = ".preinit_array",
        .name_length = sizeof(".preinit_array") - 1,
        .type = SHT_PREINIT_ARRAY,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 8,
    },
    [BUSTER_LINK_CLASS_DATA_RELRO] = {
        .name = ".data.rel.ro",
        .name_length = sizeof(".data.rel.ro") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_DATA] = {
        .name = ".data",
        .name_length = sizeof(".data") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 0,
    },
    [BUSTER_LINK_CLASS_BSS] = {
        .name = ".bss",
        .name_length = sizeof(".bss") - 1,
        .type = SHT_NOBITS,
        .flags = SHF_WRITE | SHF_ALLOC,
        .entry_size = 0,
    },
    // LSDA bytes (#4701), as clang's .gcc_except_table.
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = {
        .name = ".gcc_except_table",
        .name_length = sizeof(".gcc_except_table") - 1,
        .type = SHT_PROGBITS,
        .flags = SHF_ALLOC,
        .entry_size = 0,
    },
};

// The relocation each fixup kind names (the table in docs/object-writer-and-linker.md, "Representation").
static const uint32_t object_relocation_types[BUSTER_LINK_FIXUP_KINDS] = {
    [BUSTER_LINK_FIXUP_NONE] = R_X86_64_NONE,
    [BUSTER_LINK_FIXUP_CALL] = R_X86_64_PLT32,
    [BUSTER_LINK_FIXUP_CALL_GOT] = R_X86_64_GOTPCRELX,
    [BUSTER_LINK_FIXUP_LOAD_GOT] = R_X86_64_REX_GOTPCRELX,
    [BUSTER_LINK_FIXUP_GOTPCREL] = R_X86_64_GOTPCREL,
    [BUSTER_LINK_FIXUP_PC32] = R_X86_64_PC32,
    [BUSTER_LINK_FIXUP_TPOFF32] = R_X86_64_TPOFF32,
    [BUSTER_LINK_FIXUP_GOTTPOFF] = R_X86_64_GOTTPOFF,
    [BUSTER_LINK_FIXUP_ABS64] = R_X86_64_64,
    [BUSTER_LINK_FIXUP_PC64] = R_X86_64_PC64,
    [BUSTER_LINK_FIXUP_ABS32] = R_X86_64_32,
    [BUSTER_LINK_FIXUP_ABS32S] = R_X86_64_32S,
    [BUSTER_LINK_FIXUP_SIZE32] = R_X86_64_SIZE32,
    [BUSTER_LINK_FIXUP_SIZE64] = R_X86_64_SIZE64,
    [BUSTER_LINK_FIXUP_TLSGD] = R_X86_64_TLSGD,
    [BUSTER_LINK_FIXUP_TLSLD] = R_X86_64_TLSLD,
    [BUSTER_LINK_FIXUP_DTPOFF32] = R_X86_64_DTPOFF32,
    [BUSTER_LINK_FIXUP_TPOFF64] = R_X86_64_TPOFF64,
    [BUSTER_LINK_FIXUP_DTPOFF64] = R_X86_64_DTPOFF64,
    [BUSTER_LINK_FIXUP_GOTPC32] = R_X86_64_GOTPC32,
    [BUSTER_LINK_FIXUP_GOT64] = R_X86_64_GOT64,
    [BUSTER_LINK_FIXUP_GOTPC64] = R_X86_64_GOTPC64,
    [BUSTER_LINK_FIXUP_GOTOFF64] = R_X86_64_GOTOFF64,
    [BUSTER_LINK_FIXUP_PLTOFF64] = R_X86_64_PLTOFF64,
    [BUSTER_LINK_FIXUP_ABS8] = R_X86_64_8,
    [BUSTER_LINK_FIXUP_ABS16] = R_X86_64_16,
    [BUSTER_LINK_FIXUP_PC8] = R_X86_64_PC8,
    [BUSTER_LINK_FIXUP_PC16] = R_X86_64_PC16,
    [BUSTER_LINK_FIXUP_GOT32] = R_X86_64_GOT32,
    [BUSTER_LINK_FIXUP_GOTPC32_TLSDESC] = R_X86_64_GOTPC32_TLSDESC,
    [BUSTER_LINK_FIXUP_TLSDESC_CALL] = R_X86_64_TLSDESC_CALL,
    // No R_X86_64_GOTOFF32 exists: 63 only round-trips the kind through an ELF32-normalized RELA stream
    // (import's inverse reads it back); this writer never generates the kind.
    [BUSTER_LINK_FIXUP_GOTOFF32] = 63,
};

// GNU .reloc's names for the same symbolic fixups. The assembly sink uses this escape where an ordinary data
// expression would select another relocation (notably signed 32-bit addresses and relaxable GOT references).
static const char* const object_relocation_names[BUSTER_LINK_FIXUP_KINDS] = {
    [BUSTER_LINK_FIXUP_NONE] = "R_X86_64_NONE",
    [BUSTER_LINK_FIXUP_CALL] = "R_X86_64_PLT32",
    [BUSTER_LINK_FIXUP_CALL_GOT] = "R_X86_64_GOTPCRELX",
    [BUSTER_LINK_FIXUP_LOAD_GOT] = "R_X86_64_REX_GOTPCRELX",
    [BUSTER_LINK_FIXUP_GOTPCREL] = "R_X86_64_GOTPCREL",
    [BUSTER_LINK_FIXUP_PC32] = "R_X86_64_PC32",
    [BUSTER_LINK_FIXUP_TPOFF32] = "R_X86_64_TPOFF32",
    [BUSTER_LINK_FIXUP_GOTTPOFF] = "R_X86_64_GOTTPOFF",
    [BUSTER_LINK_FIXUP_ABS64] = "R_X86_64_64",
    [BUSTER_LINK_FIXUP_PC64] = "R_X86_64_PC64",
    [BUSTER_LINK_FIXUP_ABS32] = "R_X86_64_32",
    [BUSTER_LINK_FIXUP_ABS32S] = "R_X86_64_32S",
    [BUSTER_LINK_FIXUP_SIZE32] = "R_X86_64_SIZE32",
    [BUSTER_LINK_FIXUP_SIZE64] = "R_X86_64_SIZE64",
    [BUSTER_LINK_FIXUP_TLSGD] = "R_X86_64_TLSGD",
    [BUSTER_LINK_FIXUP_TLSLD] = "R_X86_64_TLSLD",
    [BUSTER_LINK_FIXUP_DTPOFF32] = "R_X86_64_DTPOFF32",
    [BUSTER_LINK_FIXUP_TPOFF64] = "R_X86_64_TPOFF64",
    [BUSTER_LINK_FIXUP_DTPOFF64] = "R_X86_64_DTPOFF64",
    [BUSTER_LINK_FIXUP_GOTPC32] = "R_X86_64_GOTPC32",
    [BUSTER_LINK_FIXUP_GOT64] = "R_X86_64_GOT64",
    [BUSTER_LINK_FIXUP_GOTPC64] = "R_X86_64_GOTPC64",
    [BUSTER_LINK_FIXUP_GOTOFF64] = "R_X86_64_GOTOFF64",
    [BUSTER_LINK_FIXUP_PLTOFF64] = "R_X86_64_PLTOFF64",
    [BUSTER_LINK_FIXUP_ABS8] = "R_X86_64_8",
    [BUSTER_LINK_FIXUP_ABS16] = "R_X86_64_16",
    [BUSTER_LINK_FIXUP_PC8] = "R_X86_64_PC8",
    [BUSTER_LINK_FIXUP_PC16] = "R_X86_64_PC16",
    [BUSTER_LINK_FIXUP_GOT32] = "R_X86_64_GOT32",
    [BUSTER_LINK_FIXUP_GOTPC32_TLSDESC] = "R_X86_64_GOTPC32_TLSDESC",
    [BUSTER_LINK_FIXUP_TLSDESC_CALL] = "R_X86_64_TLSDESC_CALL",
    [BUSTER_LINK_FIXUP_GOTOFF32] = "R_386_GOTOFF",
};

// The prefix of a relocation section's name: ".rela" and its section's, which .shstrtab shares.
#define BUSTER_OBJECT_RELA_PREFIX ".rela"
#define BUSTER_OBJECT_RELA_PREFIX_BYTES (sizeof(BUSTER_OBJECT_RELA_PREFIX) - 1)
// The prefix of the names given to local symbols without one: .LC0, .LC1 and so on, in the unit's order.
#define BUSTER_OBJECT_LOCAL_LABEL ".LC"
#define BUSTER_OBJECT_LOCAL_LABEL_BYTES (sizeof(BUSTER_OBJECT_LOCAL_LABEL) - 1)
// What .comment says, after its first byte, a NUL as GNU as writes it.
#define BUSTER_OBJECT_COMMENT "buster-fast"
#define BUSTER_OBJECT_COMMENT_BYTES (1 + sizeof(BUSTER_OBJECT_COMMENT))
// The sections after the ones of atoms, in order, and the extended index table's, which only past SHN_LORESERVE
// sections follows .symtab.
static const char* const object_trailing_sections[] = {
    ".note.GNU-stack",
    ".comment",
    ".symtab",
    ".strtab",
    ".shstrtab",
};
#define BUSTER_OBJECT_EXTENDED_SECTION ".symtab_shndx"
// debug.c's sections' names, in its order (ObjectDebug.sections').
static const char* const object_debug_sections[BUSTER_OBJECT_DEBUG_SECTIONS] = {
    ".debug_info",
    ".debug_abbrev",
    ".debug_line",
    ".debug_addr",
    ".debug_rnglists",
    ".debug_loclists",
};
// A function section's name: this, then its atom's name.
#define BUSTER_OBJECT_FUNCTION_SECTION_PREFIX ".text."
#define BUSTER_OBJECT_FUNCTION_SECTION_PREFIX_BYTES (sizeof(BUSTER_OBJECT_FUNCTION_SECTION_PREFIX) - 1)
// A section's contents start at a multiple of its alignment in the file, up to this: past it, the file would pay for the
// gap, and linkers copy contents from any offset.
#define BUSTER_OBJECT_MAX_FILE_ALIGNMENT 4096
#define BUSTER_OBJECT_INT3 0xcc
// What a fixup or a symbol costs a unit in object_write_units's parts: about its record's bytes.
#define BUSTER_OBJECT_RECORD_COST 24

static bool object_class_is_zero_fill(uint8_t class)
{
    return object_class_sections[class].type == SHT_NOBITS;
}

// How many decimal digits n has.
static uint64_t object_decimal_digits(uint64_t n)
{
    uint64_t result = 1;
    while (n >= 10)
    {
        n /= 10;
        result += 1;
    }
    return result;
}

// Writes n in decimal at `output`, and returns how many digits it wrote.
static uint64_t object_write_decimal(uint8_t* output, uint64_t n)
{
    const uint64_t result = object_decimal_digits(n);
    for (uint64_t i = result; i > 0; i -= 1)
    {
        output[i - 1] = (uint8_t)('0' + n % 10);
        n /= 10;
    }
    return result;
}

// x rounded up to a multiple of `alignment` (a power of two), false if that overflows.
static bool object_align(uint64_t x, uint64_t alignment, uint64_t* aligned)
{
    const bool result = x <= UINT64_MAX - (alignment - 1);
    *aligned = (x + (alignment - 1)) & ~(alignment - 1);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Preparing

static bool object_prepare(ObjectUnits* units, const Link* link, uint32_t count, Arena* arena)
{
    const LinkAtoms* atoms = &link->atoms;
    const LinkSymbols* symbols = &link->symbols;
    const uint64_t length = arena->length;
    // 64 bits, for the sizes worked out from it.
    const uint64_t unit_count = count;
    bool prepared = link_groups_valid(link);
    for (uint32_t g = 1; prepared && g < link->groups.count; g += 1)
    {
        prepared = link->groups.data[g].unit < unit_count;
    }
    for (AtomId atom = 1; prepared && atom < atoms->count; atom += 1)
    {
        prepared = atoms->unit[atom] < unit_count;
    }
    // The symbols' sources and types, 64 at a time: an absolute symbol, which no unit holds, refuses the link, an
    // IFUNC or UNIQUE makes its unit's object ELFOSABI_GNU and a common symbol leaves its atom to the linker (whose
    // atoms and units are found below, since IFUNCs, unique symbols and commons are rare).
    uint64_t absolute = 0;
    uint64_t ifunc = 0;
    uint64_t unique = 0;
    uint64_t common = 0;
    for (SymbolId first = 1; first < symbols->count; first += 64)
    {
        const uint64_t left = symbols->count - first;
        const __mmask64 valid = left >= 64 ? ~0ull : (1ull << left) - 1;
        const __m512i sources = _mm512_maskz_loadu_epi8(valid, symbols->source + first);
        const __m512i flags = _mm512_maskz_loadu_epi8(valid, symbols->flags + first);
        const __m512i types = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TYPE));
        const __m512i bindings = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_BINDING));
        absolute |= _mm512_mask_cmpeq_epi8_mask(valid, sources, _mm512_set1_epi8(BUSTER_LINK_SOURCE_ABSOLUTE));
        ifunc |= _mm512_mask_cmpeq_epi8_mask(valid, types, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_IFUNC));
        unique |= _mm512_mask_cmpeq_epi8_mask(valid, bindings, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_UNIQUE));
        common |= _mm512_mask_cmpeq_epi8_mask(valid, types, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_COMMON));
    }
    // An absolute symbol belongs to no unit: a link of one unit (an assembler's object, #5042) writes its
    // absolutes into that unit's object as SHN_ABS; a multi-unit link keeps refusing them.
    prepared = prepared && (absolute == 0 || unit_count == 1);
    ObjectUnits result = {
        .count = count,
    };
    const uint64_t keys = unit_count * BUSTER_LINK_CLASS_COUNT;
    const uint64_t parts = unit_count < BUSTER_LANE_MAX_PARTS ? unit_count : BUSTER_LANE_MAX_PARTS;
    if (prepared)
    {
        result.atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, atoms->count);
        result.atom_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, keys + 1);
        result.symbols = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, symbols->count);
        result.symbol_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, 2 * unit_count + 1);
        result.symbol_info = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, symbols->count);
        result.symbol_name_bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, symbols->count);
        result.unit_name_bytes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, unit_count);
        result.unit_abi = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, unit_count);
        result.atom_name = BUSTER_ARENA_PUSH_ARRAY(arena, NameId, atoms->count);
        result.cost_prefix = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, unit_count);
        result.part_boundaries = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, parts + 1);
        result.atom_section = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, atoms->count);
        result.atom_offset = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, atoms->count);
        prepared = result.atoms != 0 && result.atom_begin != 0 && result.symbols != 0 && result.symbol_begin != 0 && result.symbol_info != 0 &&
                   result.symbol_name_bytes != 0 && result.unit_name_bytes != 0 && result.unit_abi != 0 && result.atom_name != 0 && result.cost_prefix != 0 &&
                   result.part_boundaries != 0 &&
                   result.atom_section != 0 && result.atom_offset != 0;
    }
    Scratch scratch = scratch_begin(arena);
    uint32_t* cursors = prepared ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, keys > 2 * unit_count ? keys : 2 * unit_count) : 0;
    uint64_t* unnamed = prepared ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, unit_count) : 0;
    prepared = prepared && cursors != 0 && unnamed != 0;
    // A common symbol's atom (BUSTER_LINK_SYMBOL_COMMON, #147), which its object leaves to the linker: no section holds
    // it, and its symbol is SHN_COMMON's. Only a link with one, which the pass above found, marks them, 64 symbols'
    // types at a time.
    uint8_t* commons = prepared && common != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, atoms->count) : NULL;
    prepared = prepared && (common == 0 || commons != NULL);
    if (prepared && commons != NULL)
    {
        memset(commons, 0, atoms->count);
        for (SymbolId first = 1; first < symbols->count; first += 64)
        {
            const uint64_t left = symbols->count - first;
            const __mmask64 valid = left >= 64 ? ~0ull : (1ull << left) - 1;
            const __m512i types = _mm512_and_si512(_mm512_maskz_loadu_epi8(valid, symbols->flags + first), _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TYPE));
            for (uint64_t found = _mm512_mask_cmpeq_epi8_mask(valid, types, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_COMMON)); found != 0; found &= found - 1)
            {
                const AtomId atom = symbols->atom[first + (SymbolId)__builtin_ctzll(found)];
                commons[atom] = atom != 0 ? 1 : commons[atom];
            }
        }
    }
    // A COMMON atom has no section in this object, so it cannot supply an STT_SECTION group signature.
    for (uint32_t g = 1; prepared && commons != 0 && g < link->groups.count; g += 1)
    {
        const AtomId atom = link->groups.data[g].signature_atom;
        prepared = atom == 0 || commons[atom] == 0;
    }
    if (prepared)
    {
        // Atoms by unit and class: count each key's atoms after its entry, add up, then place them in id order.
        memset(result.atom_begin, 0, (keys + 1) * sizeof(uint32_t));
        for (AtomId atom = 1; atom < atoms->count; atom += 1)
        {
            result.atom_begin[(uint64_t)atoms->unit[atom] * BUSTER_LINK_CLASS_COUNT + atoms->class[atom] + 1] += commons == NULL || commons[atom] == 0 ? 1 : 0;
        }
        for (uint64_t key = 0; key < keys; key += 1)
        {
            result.atom_begin[key + 1] += result.atom_begin[key];
        }
        memcpy(cursors, result.atom_begin, keys * sizeof(uint32_t));
        for (AtomId atom = 1; atom < atoms->count; atom += 1)
        {
            const uint64_t key = (uint64_t)atoms->unit[atom] * BUSTER_LINK_CLASS_COUNT + atoms->class[atom];
            if (commons == NULL || commons[atom] == 0)
            {
                result.atoms[cursors[key]] = atom;
                cursors[key] += 1;
            }
            result.atom_name[atom] = 0;
        }

        // Symbols defined in atoms, by unit, local ones first: the same, and what each one is to its unit's object. A
        // symbol without an atom is in no unit, and every object that refers to it has it undefined.
        memset(result.symbol_begin, 0, (2 * unit_count + 1) * sizeof(uint32_t));
        memset(result.unit_name_bytes, 0, unit_count * sizeof(uint64_t));
        memset(result.unit_abi, ELFOSABI_SYSV, unit_count);
        memset(unnamed, 0, unit_count * sizeof(uint64_t));
        result.symbol_info[0] = (uint64_t)UINT32_MAX << 32;
        result.symbol_name_bytes[0] = 0;
        for (SymbolId symbol = 1; symbol < symbols->count; symbol += 1)
        {
            const AtomId atom = symbols->atom[symbol];
            const NameId name = symbols->name[symbol];
            result.symbol_name_bytes[symbol] = name != 0 ? link->names.length[name] + 1 : 0;
            result.symbol_info[symbol] = (uint64_t)UINT32_MAX << 32;
            if (atom != 0)
            {
                const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
                result.symbol_begin[2 * (uint64_t)atoms->unit[atom] + (local ? 0 : 1) + 1] += 1;
            }
            else if (symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE && unit_count == 1)
            {
                const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
                result.symbol_begin[(local ? 0 : 1) + 1] += 1;
            }
        }
        for (uint64_t key = 0; key < 2 * unit_count; key += 1)
        {
            result.symbol_begin[key + 1] += result.symbol_begin[key];
        }
        memcpy(cursors, result.symbol_begin, 2 * unit_count * sizeof(uint32_t));
        for (SymbolId symbol = 1; symbol < symbols->count; symbol += 1)
        {
            const AtomId atom = symbols->atom[symbol];
            const NameId name = symbols->name[symbol];
            if (atom != 0)
            {
                const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
                const uint64_t key = 2 * (uint64_t)atoms->unit[atom] + (local ? 0 : 1);
                const uint32_t place = cursors[key] - result.symbol_begin[key];
                const bool in_pool = local && atoms->class[atom] == BUSTER_LINK_CLASS_STRINGS;
                const uint32_t code = (local ? BUSTER_OBJECT_SYMBOL_LOCAL : BUSTER_OBJECT_SYMBOL_GLOBAL) | (in_pool ? BUSTER_OBJECT_SYMBOL_IN_POOL : 0) | place;
                result.symbols[cursors[key]] = symbol;
                result.symbol_info[symbol] = (uint64_t)atoms->unit[atom] << 32 | code;
                cursors[key] += 1;
                // The unit's names: a local symbol without one gets .LC<n>, n counting the unit's.
                if (name != 0)
                {
                    result.unit_name_bytes[atoms->unit[atom]] += result.symbol_name_bytes[symbol];
                }
                else if (local)
                {
                    result.unit_name_bytes[atoms->unit[atom]] += BUSTER_OBJECT_LOCAL_LABEL_BYTES + object_decimal_digits(unnamed[atoms->unit[atom]]) + 1;
                    unnamed[atoms->unit[atom]] += 1;
                }
                if (atoms->class[atom] == BUSTER_LINK_CLASS_TEXT && symbols->value[symbol] == 0 && name != 0 && result.atom_name[atom] == 0)
                {
                    result.atom_name[atom] = name;
                }
            }
            else if (symbols->source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE && unit_count == 1)
            {
                // The one unit's absolutes (#5042): placed with unit 0's symbols, name bytes counted there.
                const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
                const uint64_t key = local ? 0 : 1;
                const uint32_t place = cursors[key] - result.symbol_begin[key];
                const uint32_t code = (local ? BUSTER_OBJECT_SYMBOL_LOCAL : BUSTER_OBJECT_SYMBOL_GLOBAL) | place;
                result.symbols[cursors[key]] = symbol;
                result.symbol_info[symbol] = code;
                cursors[key] += 1;
                if (name != 0)
                {
                    result.unit_name_bytes[0] += result.symbol_name_bytes[symbol];
                }
                else if (local)
                {
                    result.unit_name_bytes[0] += BUSTER_OBJECT_LOCAL_LABEL_BYTES + object_decimal_digits(unnamed[0]) + 1;
                    unnamed[0] += 1;
                }
            }
        }
        // IFUNCs and UNIQUE definitions make their unit's object ELFOSABI_GNU. A local IFUNC's relocations name it
        // (BUSTER_OBJECT_SYMBOL_IFUNC); unique binding is global, so it never gets that relocation marker.
        for (SymbolId first = 1; (ifunc | unique) != 0 && first < symbols->count; first += 64)
        {
            const uint64_t left = symbols->count - first;
            const __mmask64 valid = left >= 64 ? ~0ull : (1ull << left) - 1;
            const __m512i flags = _mm512_maskz_loadu_epi8(valid, symbols->flags + first);
            const __m512i types = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_TYPE));
            const __m512i bindings = _mm512_and_si512(flags, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_BINDING));
            uint64_t found = _mm512_mask_cmpeq_epi8_mask(valid, types, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_IFUNC)) |
                             _mm512_mask_cmpeq_epi8_mask(valid, bindings, _mm512_set1_epi8(BUSTER_LINK_SYMBOL_UNIQUE));
            for (; found != 0; found &= found - 1)
            {
                const SymbolId symbol = first + (SymbolId)__builtin_ctzll(found);
                const AtomId atom = symbols->atom[symbol];
                const bool local = (symbols->flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL;
                if (atom != 0)
                {
                    result.unit_abi[atoms->unit[atom]] = ELFOSABI_GNU;
                    result.symbol_info[symbol] |= local ? BUSTER_OBJECT_SYMBOL_IFUNC : 0;
                }
            }
        }

        // Each unit's cost: its atoms' bytes, and its fixups and symbols at a record each.
        uint64_t cost = 0;
        for (uint64_t unit = 0; unit < unit_count; unit += 1)
        {
            for (uint32_t i = result.atom_begin[unit * BUSTER_LINK_CLASS_COUNT]; i < result.atom_begin[(unit + 1) * BUSTER_LINK_CLASS_COUNT]; i += 1)
            {
                const AtomId atom = result.atoms[i];
                cost += atoms->size[atom] + (uint64_t)atoms->fixup_count[atom] * BUSTER_OBJECT_RECORD_COST;
            }
            cost += (uint64_t)(result.symbol_begin[2 * unit + 2] - result.symbol_begin[2 * unit]) * BUSTER_OBJECT_RECORD_COST;
            result.cost_prefix[unit] = cost;
        }
    }
    scratch_end(scratch);
    if (!prepared)
    {
        arena_pop_to(arena, length);
        result = (ObjectUnits){ 0 };
    }
    *units = result;
    return prepared;
}

static bool object_map_symbols(ObjectSymbols* symbols, const Link* link, Arena* arena)
{
    *symbols = (ObjectSymbols){
        .entries = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, link->symbols.count),
        .count = link->symbols.count,
        .stamp = 0,
    };
    const bool result = symbols->entries != 0;
    if (result)
    {
        memset(symbols->entries, 0, symbols->count * sizeof(uint64_t));
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Building


// One of an object's sections of atoms: which atoms (a range of ObjectBuilder.atoms) of which class, their size, alignment
// and fixups, and once placed, its index, its .rela section's (0 without fixups), its section symbol's (0 if no
// relocation refers to it; object_count_symbols sets it to 1 first) and its name's offset in .shstrtab.
typedef struct ObjectSection ObjectSection;
struct ObjectSection
{
    uint32_t atom_begin;
    uint32_t atom_end;
    uint8_t class;
    uint64_t size;
    uint64_t alignment;
    uint64_t fixup_count;
    uint32_t index;
    uint32_t relocation_index;
    uint32_t symbol;
    uint32_t name;
    const ObjectAtomSection* explicit_section;
    uint32_t group;
};

// Per-object group layout, indexed by the producer's group id. Other units' entries remain zero. A count/place/fill
// over the sections produces the membership words without rescanning the atoms for each group.
typedef struct ObjectGroup ObjectGroup;
struct ObjectGroup
{
    SymbolId signature;
    uint32_t index;
    uint32_t symbol;
    uint32_t members;
    uint32_t written;
};

// What object_build counts and places for one object.
typedef struct ObjectBuilder ObjectBuilder;
struct ObjectBuilder
{
    const Link* link;
    ObjectUnits* units;
    uint32_t unit;
    ObjectOptions options;
    // The unit's entry of ObjectOptions.debug, or null for none.
    const ObjectDebug* debug;
    String8 source_name;
    // The unit's atoms in the object's order, which the sections' ranges index: its slice of ObjectUnits.atoms, or with
    // ObjectOptions.atom_sections that slice grouped by section (object_group_atoms).
    const AtomId* atoms;
    // The sections of atoms, in the object's order, and whether a descriptor of one has SHF_GNU_RETAIN, which makes the
    // object ELFOSABI_GNU.
    ObjectSection* sections;
    uint32_t section_count;
    ObjectGroup* groups;
    uint32_t group_count;
    uint32_t synthetic_count;
    uint64_t synthetic_base;
    bool retained;
    uint64_t fixup_count;
    // What the unit's fixups refer to: the lane's ObjectSymbols, this object's stamp there, and the undefined symbols in
    // the order the fixups first refer to them.
    ObjectSymbols* symbols;
    uint64_t stamp;
    SymbolId* undefined;
    uint64_t undefined_count;
    // The symbols: section symbols from index 2, then locals from local_base, the unit's global and weak ones from
    // global_base, and the undefined ones from undefined_base, symbol_count in all.
    uint64_t section_symbol_count;
    uint64_t local_count;
    // Original local place -> compact local place, UINT32_MAX for an elided temporary; absent on default writes.
    uint32_t* local_places;
    // Each fixup's target's code (ObjectSymbols.entries' low half) as object_count_symbols found it, with
    // BUSTER_OBJECT_FIXUP_SECTION where the relocation refers to the target's section symbol, by FixupId: what
    // object_fill_relocations reads rather than find again (#3393).
    uint64_t* fixup_codes;
    uint64_t global_count;
    uint64_t local_base;
    uint64_t global_base;
    uint64_t undefined_base;
    uint64_t symbol_count;
    // With ObjectOptions.debug, each of its sections' index, its .rela section's (0 without relocations), its section
    // symbol's (0 for .debug_info, which no field points into; object_count_debug sets the others to 1 first), its
    // name's offset in .shstrtab and its relocations.
    uint32_t debug_index[BUSTER_OBJECT_DEBUG_SECTIONS];
    uint32_t debug_relocation_index[BUSTER_OBJECT_DEBUG_SECTIONS];
    uint32_t debug_symbol[BUSTER_OBJECT_DEBUG_SECTIONS];
    uint32_t debug_name[BUSTER_OBJECT_DEBUG_SECTIONS];
    uint64_t debug_relocations[BUSTER_OBJECT_DEBUG_SECTIONS];
    // The string tables' sizes.
    uint64_t names_size;
    uint64_t section_names_size;
    // The object's section headers, all of them, and the indices of the ones after the sections of atoms
    // (extended_index is 0 without .symtab_shndx).
    Elf64_Shdr* headers;
    uint64_t header_count;
    uint32_t note_index;
    uint32_t comment_index;
    uint32_t symbol_table_index;
    uint32_t extended_index;
    uint32_t names_index;
    uint32_t section_names_index;
    uint64_t headers_offset;
    uint64_t size;
    ObjectError error;
};

// Whether a fixup of `kind` with `addend` refers to its local target (whose code is `code`) through the target's section
// symbol rather than itself (see the orientation comment): GNU as and LLVM keep the symbol for the GOT, TLS and size
// kinds and for an IFUNC, and in a string pool for a PC-relative kind or any addend.
#define BUSTER_OBJECT_FIXUP_SECTION (UINT64_C(1) << 32)
static bool object_uses_section_symbol(uint8_t kind, uint32_t code, int64_t addend)
{
    const bool kept = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL || kind == BUSTER_LINK_FIXUP_TPOFF32 ||
                      kind == BUSTER_LINK_FIXUP_GOTTPOFF || kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64 || kind == BUSTER_LINK_FIXUP_TLSGD ||
                      kind == BUSTER_LINK_FIXUP_TLSLD || kind == BUSTER_LINK_FIXUP_DTPOFF32 || kind == BUSTER_LINK_FIXUP_TPOFF64 || kind == BUSTER_LINK_FIXUP_DTPOFF64 ||
                      (code & BUSTER_OBJECT_SYMBOL_IFUNC) != 0;
    const bool pool = (code & BUSTER_OBJECT_SYMBOL_IN_POOL) != 0 && (link_fixup_kinds[kind].pc_relative || addend != 0);
    return !kept && !pool;
}

// Whether a fixup of `kind`, in an atom of an unwind table with ObjectOptions.local_unwind (`unwind`), refers to its
// target (whose code is `code`) through the target's section symbol: a PC32 to a global or weak symbol the object
// defines (#2101).
static bool object_unwind_section_symbol(bool unwind, uint8_t kind, uint32_t code)
{
    return unwind && kind == BUSTER_LINK_FIXUP_PC32 && (code & BUSTER_OBJECT_SYMBOL_KIND) == BUSTER_OBJECT_SYMBOL_GLOBAL;
}

// An empty name is no descriptor; validate every nonempty descriptor before comparing or hashing its name: its class's
// type, or for one of bytes PROGBITS or a note's (an assembler's `.note.*`, #1848).
static bool object_section_valid(const ObjectAtomSection* section, uint8_t class)
{
    return section->name.length == 0 ||
           (section->name.pointer != 0 && section->name.length < UINT32_MAX &&
            memchr(section->name.pointer, 0, section->name.length) == 0 &&
            (section->type == object_class_sections[class].type ||
             (!object_class_is_zero_fill(class) && (section->type == SHT_PROGBITS || section->type == SHT_NOTE))) &&
            ((section->flags & SHF_MERGE) == 0 || section->entry_size != 0));
}

// Whether `section` is no descriptor (an empty name) or `class`'s own section's, whose atoms share that section.
static bool object_section_is_default(const ObjectAtomSection* section, uint8_t class)
{
    const ObjectSectionFormat* format = &object_class_sections[class];
    const uint64_t length = format->name_length;
    return section->name.length == 0 ||
           (section->name.length == length && memcmp(section->name.pointer, format->name, length) == 0 && section->type == format->type &&
            section->flags == format->flags && section->entry_size == format->entry_size && section->identity == 0);
}

static bool object_sections_equal(const ObjectAtomSection* a, const ObjectAtomSection* b)
{
    return a->name.length == b->name.length && a->type == b->type && a->flags == b->flags && a->entry_size == b->entry_size && a->link == b->link &&
           a->identity == b->identity && memcmp(a->name.pointer, b->name.pointer, a->name.length) == 0;
}

// The class's atoms from `begin` to `end` of the unit's (`unit_atoms`, in id order), written to the same places of
// `order` grouped by their descriptors (ObjectOptions.atom_sections): the class's own section's first, then each other
// descriptor's, in the order of their first atoms, each group in id order. Each group's first place and descriptor (0
// for the class's own) go to `firsts` and `descriptors`, `*groups` of them, the class's own first even without atoms,
// and `firsts[*groups]` is `end`. The descriptors are told apart through a table of twice as many slots as atoms, by a
// hash of their names: this pass runs only for classes with custom descriptors or group members. Returns false
// for want of scratch memory.
static bool object_group_atoms(const ObjectBuilder* builder, uint8_t class, const AtomId* unit_atoms, uint32_t begin, uint32_t end, AtomId* order,
                               uint32_t* firsts, const ObjectAtomSection** descriptors, uint32_t* section_groups, uint32_t* groups, Arena* scratch)
{
    const ObjectAtomSection* table = builder->options.atom_sections;
    const uint32_t count = end - begin;
    uint64_t capacity = 16;
    while (capacity < 2 * (uint64_t)count)
    {
        capacity *= 2;
    }
    const uint64_t mark = scratch->length;
    uint32_t* group = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count);
    uint32_t* slots = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, capacity);
    uint32_t* sizes = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1);
    const bool result = group != 0 && slots != 0 && sizes != 0;
    if (result)
    {
        memset(slots, 0, capacity * sizeof(uint32_t));
        memset(sizes, 0, ((uint64_t)count + 1) * sizeof(uint32_t));
        uint32_t found = 1;
        descriptors[0] = 0;
        section_groups[0] = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const AtomId atom = unit_atoms[begin + i];
            const ObjectAtomSection* descriptor = table != 0 ? &table[atom] : 0;
            descriptor = descriptor != 0 && !object_section_is_default(descriptor, class) ? descriptor : 0;
            const uint32_t membership = builder->link->groups.count != 0 ? builder->link->groups.atom_groups[atom] : 0;
            uint32_t g = 0;
            if (descriptor != 0 || membership != 0)
            {
                // (A linked section's atom too: a unit's patchable function entries share a name, one section a function.)
                const uint64_t hash = (descriptor != 0 ? link_hash((const uint8_t*)descriptor->name.pointer, descriptor->name.length) ^ descriptor->flags ^
                                       ((uint64_t)descriptor->type << 32) ^ ((uint64_t)descriptor->link * UINT64_C(0xc2b2ae3d27d4eb4f)) ^
                                       ((uint64_t)descriptor->identity * UINT64_C(0x165667b19e3779f9)) : 0) ^
                                      ((uint64_t)membership * UINT64_C(0x9e3779b97f4a7c15));
                uint64_t slot = hash & (capacity - 1);
                while (slots[slot] != 0)
                {
                    const uint32_t candidate = slots[slot];
                    const ObjectAtomSection* other = descriptors[candidate];
                    if (section_groups[candidate] == membership && (descriptor == other || (descriptor != 0 && other != 0 && object_sections_equal(other, descriptor))))
                    {
                        break;
                    }
                    slot = (slot + 1) & (capacity - 1);
                }
                if (slots[slot] == 0)
                {
                    descriptors[found] = descriptor;
                    section_groups[found] = membership;
                    slots[slot] = found;
                    found += 1;
                }
                g = slots[slot];
            }
            group[i] = g;
            sizes[g] += 1;
        }
        // Each group's first place, then its atoms there in id order.
        uint32_t place = begin;
        for (uint32_t g = 0; g < found; g += 1)
        {
            firsts[g] = place;
            place += sizes[g];
            sizes[g] = firsts[g];
        }
        firsts[found] = end;
        for (uint32_t i = 0; i < count; i += 1)
        {
            order[sizes[group[i]]] = unit_atoms[begin + i];
            sizes[group[i]] += 1;
        }
        *groups = found;
    }
    arena_pop_to(scratch, mark);
    return result;
}

// An ordinary class already has its final atom order. While validating the unit's descriptors, record which classes
// need grouping and how many entries their shared work tables need.
static bool object_validate_sections(const ObjectBuilder* builder, const uint32_t* bounds, bool* group_class, uint32_t* largest)
{
    const LinkAtoms* atoms = &builder->link->atoms;
    const ObjectAtomSection* table = builder->options.atom_sections;
    const uint32_t* memberships = builder->link->groups.count != 0 ? builder->link->groups.atom_groups : 0;
    bool result = true;
    for (uint8_t class = 1; result && class < BUSTER_LINK_CLASS_COUNT; class += 1)
    {
        const uint32_t count = bounds[class + 1] - bounds[class];
        bool needs_group = false;
        for (uint32_t i = bounds[class]; result && i < bounds[class + 1]; i += 1)
        {
            const AtomId atom = builder->units->atoms[i];
            const bool member = memberships != 0 && memberships[atom] != 0;
            if (table != 0)
            {
                const ObjectAtomSection* descriptor = &table[atom];
                // A linked section's target must be in this unit and an earlier class (#1447).
                const AtomId linked = descriptor->link;
                const bool ordered = (descriptor->flags & SHF_LINK_ORDER) != 0;
                const bool link_valid = ordered ? linked != 0 && linked < atoms->count && atoms->unit[linked] == builder->unit && atoms->class[linked] < class :
                                                  linked == 0;
                result = object_section_valid(descriptor, class) && ((descriptor->flags & SHF_GROUP) == 0 || member) && link_valid;
                needs_group = needs_group || member || (result && !object_section_is_default(descriptor, class));
            }
            else if (member)
            {
                needs_group = true;
                break;
            }
        }
        group_class[class] = needs_group;
        if (needs_group && count > *largest)
        {
            *largest = count;
        }
    }
    return result;
}

// The unit's sections of atoms: a section per class with atoms (with function sections, per TEXT atom), and with
// ObjectOptions.atom_sections one per other descriptor of the class after it (object_group_atoms); each atom at the next
// multiple of its alignment there, and each section's size, alignment and fixups.
static bool object_count_sections(ObjectBuilder* builder, Arena* scratch)
{
    const LinkAtoms* atoms = &builder->link->atoms;
    ObjectUnits* units = builder->units;
    const uint32_t* bounds = units->atom_begin + (uint64_t)builder->unit * BUSTER_LINK_CLASS_COUNT;
    const uint32_t unit_count = bounds[BUSTER_LINK_CLASS_COUNT] - bounds[0];
    const AtomId* unit_atoms = units->atoms + bounds[0];
    bool group_class[BUSTER_LINK_CLASS_COUNT];
    uint32_t largest = 0;
    bool result = (builder->options.atom_sections == 0 && builder->link->groups.count == 0) || object_validate_sections(builder, bounds, group_class, &largest);
    const bool reorder = result && largest != 0;
    AtomId* order = reorder ? BUSTER_ARENA_PUSH_ARRAY(scratch, AtomId, unit_count) : 0;
    const uint64_t mark = scratch->length;
    uint32_t* firsts = reorder ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)largest + 2) : 0;
    const ObjectAtomSection** descriptors = reorder ? BUSTER_ARENA_PUSH_ARRAY(scratch, const ObjectAtomSection*, (uint64_t)largest + 1) : 0;
    uint32_t* section_groups = reorder ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)largest + 1) : 0;
    bool memory = !reorder || (order != 0 && firsts != 0 && descriptors != 0 && section_groups != 0);
    result = result && memory;
    builder->atoms = reorder ? order : unit_atoms;
    for (uint8_t class = 1; result && class < BUSTER_LINK_CLASS_COUNT; class += 1)
    {
        const uint32_t begin = bounds[class] - bounds[0];
        const uint32_t end = bounds[class + 1] - bounds[0];
        uint32_t groups = begin != end ? 1 : 0;
        const bool grouped = reorder && group_class[class];
        if (grouped)
        {
            memory = object_group_atoms(builder, class, unit_atoms, begin, end, order, firsts, descriptors, section_groups, &groups, scratch);
            result = memory;
        }
        else if (order != 0 && begin != end)
        {
            memcpy(order + begin, unit_atoms + begin, (uint64_t)(end - begin) * sizeof(*order));
        }
        for (uint32_t g = 0; result && g < groups; g += 1)
        {
            // The class's own section (with function sections, a section per TEXT atom), or another descriptor's.
            const uint32_t group_begin = grouped ? firsts[g] : begin;
            const uint32_t group_end = grouped ? firsts[g + 1] : end;
            const ObjectAtomSection* explicit = grouped ? descriptors[g] : 0;
            const uint32_t membership = grouped ? section_groups[g] : 0;
            const bool apart = explicit == 0 && builder->options.function_sections && class == BUSTER_LINK_CLASS_TEXT;
            builder->retained |= explicit != 0 && (explicit->flags & SHF_GNU_RETAIN) != 0;
            for (uint32_t first = group_begin; result && first < group_end; first = apart ? first + 1 : group_end)
            {
                ObjectSection* section = &builder->sections[builder->section_count];
                *section = (ObjectSection){
                    .atom_begin = first,
                    .atom_end = apart ? first + 1 : group_end,
                    .class = class,
                    .alignment = 1,
                    .explicit_section = explicit,
                    .group = membership,
                };
                uint64_t offset = 0;
                for (uint32_t i = section->atom_begin; result && i < section->atom_end; i += 1)
                {
                    const AtomId atom = builder->atoms[i];
                    const uint64_t alignment = 1ull << atoms->alignment_log2[atom];
                    result = object_align(offset, alignment, &offset);
                    units->atom_section[atom] = builder->section_count;
                    units->atom_offset[atom] = offset;
                    result = result && !__builtin_add_overflow(offset, atoms->size[atom], &offset);
                    section->alignment = alignment > section->alignment ? alignment : section->alignment;
                    section->fixup_count += atoms->fixup_count[atom];
                }
                section->size = offset;
                builder->fixup_count += section->fixup_count;
                builder->section_count += 1;
            }
        }
    }
    arena_pop_to(scratch, mark);
    if (!result)
    {
        builder->error = memory ? OBJECT_ERROR_RANGE : OBJECT_ERROR_FULL;
    }
    return result;
}

// Section groups precede every member in the section table. Relocations are members as well, even for unallocated
// debug sections. Only this unit's groups receive indices and synthetic signature symbols.
static bool object_count_groups(ObjectBuilder* builder, Arena* scratch)
{
    const LinkGroups groups = builder->link->groups;
    bool result = true;
    if (groups.count != 0)
    {
        builder->groups = BUSTER_ARENA_PUSH_ARRAY(scratch, ObjectGroup, groups.count);
        result = builder->groups != 0;
        if (!result)
        {
            builder->error = OBJECT_ERROR_FULL;
        }
        else
        {
            memset(builder->groups, 0, groups.count * sizeof(ObjectGroup));
            for (uint32_t s = 0; s < builder->section_count; s += 1)
            {
                const ObjectSection* section = &builder->sections[s];
                if (section->group != 0)
                {
                    builder->groups[section->group].members += 1 + (section->fixup_count != 0);
                }
            }
            for (uint32_t g = 1; result && g < groups.count; g += 1)
            {
                if (groups.data[g].unit == builder->unit)
                {
                    result = builder->groups[g].members != 0;
                    builder->groups[g].index = ++builder->group_count;
                    builder->groups[g].signature = groups.data[g].signature;
                }
            }
            if (!result)
            {
                builder->error = OBJECT_ERROR_RANGE;
            }
        }
    }
    return result;
}

// The symbols: the unit's own (object_prepare grouped them), the section symbols the fixups need and the undefined
// symbols they refer to, found by a pass over the unit's fixups in section order; and the string table's bytes.
static bool object_count_symbols(ObjectBuilder* builder, Arena* scratch)
{
    const Link* link = builder->link;
    const LinkSymbols* symbols = &link->symbols;
    const LinkFixups* fixups = &link->fixups;
    const LinkAtoms* atoms = &link->atoms;
    ObjectUnits* units = builder->units;
    const uint32_t* begin = units->symbol_begin + 2 * (uint64_t)builder->unit;
    builder->local_count = begin[1] - begin[0];
    builder->global_count = begin[2] - begin[1];
    if (builder->options.temporary_symbols != 0)
    {
        builder->local_places = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, builder->local_count);
        for (uint32_t i = begin[0]; builder->local_places != 0 && i < begin[1]; i += 1)
        {
            builder->local_places[i - begin[0]] = !builder->options.temporary_symbols[units->symbols[i]];
        }
    }

    // Room for every fixup to refer to a different undefined symbol; and the object's stamp, after a clear once the
    // stamps have wrapped around.
    const uint64_t declared_count = builder->options.declared_symbol_count;
    const uint64_t undefined_capacity = builder->fixup_count + declared_count + builder->group_count;
    builder->undefined = BUSTER_ARENA_PUSH_ARRAY(scratch, SymbolId, undefined_capacity);
    builder->fixup_codes = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)fixups->count + 1);
    bool result = (builder->undefined != 0 || undefined_capacity == 0) && builder->fixup_codes != 0 && builder->symbols->count == symbols->count &&
                  (builder->options.temporary_symbols == 0 || builder->local_count == 0 || builder->local_places != 0);
    builder->error = result ? OBJECT_ERROR_NONE : OBJECT_ERROR_FULL;
    builder->symbols->stamp += 1;
    if (builder->symbols->stamp == 0)
    {
        memset(builder->symbols->entries, 0, builder->symbols->count * sizeof(uint64_t));
        builder->symbols->stamp = 1;
    }
    builder->stamp = (uint64_t)builder->symbols->stamp << 32;
    result = result && builder->local_count <= BUSTER_OBJECT_SYMBOL_PLACE && builder->global_count <= BUSTER_OBJECT_SYMBOL_PLACE;

    // The string table: a NUL, the source's name, then the names of the unit's symbols (which object_prepare added up)
    // and of the undefined ones.
    uint64_t names = 1 + (builder->source_name.length != 0 ? builder->source_name.length + 1 : 0) + units->unit_name_bytes[builder->unit];
    // The columns the loop reads and writes, in locals: with -fno-strict-aliasing, every store would otherwise make the
    // compiler load each of them again.
    const AtomId* unit_atoms = builder->atoms;
    const FixupId* fixup_begin = atoms->fixup_begin;
    const uint32_t* fixup_count = atoms->fixup_count;
    const SymbolId* targets = fixups->target;
    const uint8_t* kinds = fixups->kind;
    const int32_t* addends = fixups->addend;
    const int64_t* wide_addends = fixups->wide_addends;
    const uint64_t* symbol_info = units->symbol_info;
    const uint32_t* symbol_name_bytes = units->symbol_name_bytes;
    uint64_t* entries = builder->symbols->entries;
    uint64_t* fixup_codes = builder->fixup_codes;
    SymbolId* undefined = builder->undefined;
    ObjectSection* sections = builder->sections;
    const uint64_t stamp = builder->stamp;
    const uint64_t unit = builder->unit;
    uint64_t undefined_count = 0;
    for (uint32_t s = 0; result && s < builder->section_count; s += 1)
    {
        const uint32_t atom_end = sections[s].atom_end;
        for (uint32_t i = sections[s].atom_begin; result && i < atom_end; i += 1)
        {
            const AtomId atom = unit_atoms[i];
            const FixupId first = fixup_begin[atom];
            const FixupId end = first + fixup_count[atom];
            const bool unwind = builder->options.local_unwind && atoms->class[atom] == BUSTER_LINK_CLASS_EH_FRAME;
            for (FixupId fixup = first; result && fixup < end; fixup += 1)
            {
                // The first time the object meets a target, what it is: a symbol the unit defines (a local one, which
                // link_check keeps in its unit, or a global or weak one), as object_prepare found it, or an undefined
                // one, which gets the next place. (On the 9700X a version without the branch, which loads and stores
                // every time, was a third slower: the undefined symbols' count became a chain through the loop.)
                const SymbolId target = targets[fixup];
                uint64_t entry = entries[target];
                if ((entry & ~(uint64_t)UINT32_MAX) != stamp)
                {
                    const uint64_t info = symbol_info[target];
                    const bool defined = info >> 32 == unit;
                    entry = stamp | (defined ? (uint32_t)info : BUSTER_OBJECT_SYMBOL_UNDEFINED | (uint32_t)undefined_count);
                    const ObjectAtomSection* section = builder->options.atom_sections != 0 ? &builder->options.atom_sections[symbols->atom[target]] : 0;
                    if (defined && section != 0 && section->name.length != 0 && ((uint32_t)entry & BUSTER_OBJECT_SYMBOL_KIND) == BUSTER_OBJECT_SYMBOL_LOCAL)
                    {
                        // Explicit mergeable sections include fixed-width constants, not only the default string
                        // class. Their PC-relative/addended relocations need the original local target as well. An
                        // atom without a descriptor is in its class's own section, as object_prepare found it.
                        entry &= ~(uint64_t)BUSTER_OBJECT_SYMBOL_IN_POOL;
                        entry |= (section->flags & SHF_MERGE) != 0 ? BUSTER_OBJECT_SYMBOL_IN_POOL : 0;
                    }
                    entries[target] = entry;
                    if (!defined)
                    {
                        undefined[undefined_count] = target;
                        undefined_count += 1;
                        names += symbol_name_bytes[target];
                    }
                }
                // A relocation that refers to a local target's section symbol needs that symbol, and the target's offset
                // in the addend, which has to stay within 64 bits; so does an unwind table's of a global one under
                // ObjectOptions.local_unwind.
                const uint32_t code = (uint32_t)entry;
                const bool local = (code & BUSTER_OBJECT_SYMBOL_KIND) == BUSTER_OBJECT_SYMBOL_LOCAL;
                fixup_codes[fixup] = code;
                if (local || unwind)
                {
                    const uint8_t kind = kinds[fixup];
                    const int64_t addend = (kind & BUSTER_LINK_FIXUP_WIDE) != 0 ? wide_addends[(uint32_t)addends[fixup]] : addends[fixup];
                    if ((local && object_uses_section_symbol(kind & BUSTER_LINK_FIXUP_KIND, code, addend)) ||
                        object_unwind_section_symbol(unwind, kind & BUSTER_LINK_FIXUP_KIND, code))
                    {
                        fixup_codes[fixup] = code | BUSTER_OBJECT_FIXUP_SECTION;
                        const AtomId target_atom = symbols->atom[target];
                        const uint64_t place = units->atom_offset[target_atom] + symbols->value[target];
                        int64_t adjusted = 0;
                        result = place <= INT64_MAX && !__builtin_add_overflow(addend, (int64_t)place, &adjusted);
                        sections[units->atom_section[target_atom]].symbol = 1;
                    }
                    else if (local && builder->local_places != 0)
                    {
                        builder->local_places[code & BUSTER_OBJECT_SYMBOL_PLACE] = 1;
                    }
                }
            }
        }
    }
    // The undefined symbols the options declare though no relocation refers to them (ObjectOptions.declared_symbols).
    for (uint64_t i = 0; result && i < declared_count; i += 1)
    {
        const SymbolId target = builder->options.declared_symbols[i];
        if ((entries[target] & ~(uint64_t)UINT32_MAX) != stamp)
        {
            entries[target] = stamp | BUSTER_OBJECT_SYMBOL_UNDEFINED | (uint32_t)undefined_count;
            undefined[undefined_count] = target;
            undefined_count += 1;
            names += symbol_name_bytes[target];
        }
    }
    // GNU as substitutes a group-local signature if the original is absent from the symbol table, including a
    // temporary .L definition elided by normal relocation lowering. Otherwise retain the original symbol; an
    // undefined signature is a use even without relocations. Count synthetic names before compacting local places.
    for (uint32_t g = 1; result && g < link->groups.count; g += 1)
    {
        const LinkGroup group = link->groups.data[g];
        if (group.unit == builder->unit)
        {
            if (group.signature_atom != 0)
            {
                ObjectSection* section = &sections[units->atom_section[group.signature_atom]];
                const ObjectAtomSection* descriptor = section->explicit_section;
                const char* section_name = descriptor != 0 ? descriptor->name.pointer : object_class_sections[section->class].name;
                const uint64_t section_length = descriptor != 0 ? descriptor->name.length : strlen(section_name);
                result = !(descriptor == 0 && builder->options.function_sections && section->class == BUSTER_LINK_CLASS_TEXT) &&
                         section_length == link->names.length[group.name] && memcmp(section_name, link->names.bytes[group.name], section_length) == 0;
                section->symbol = 1;
                continue;
            }
            const SymbolId target = group.signature;
            const uint64_t info = target != 0 ? symbol_info[target] : 0;
            const uint32_t code = (uint32_t)info;
            const bool defined = target != 0 && info >> 32 == unit;
            const bool elided = defined && (code & BUSTER_OBJECT_SYMBOL_KIND) == BUSTER_OBJECT_SYMBOL_LOCAL &&
                                builder->local_places != 0 && builder->local_places[code & BUSTER_OBJECT_SYMBOL_PLACE] == 0;
            if (target == 0 || elided)
            {
                builder->groups[g].signature = 0;
                builder->synthetic_count += 1;
                names += (uint64_t)link->names.length[group.name] + 1;
            }
            else if (!defined && (entries[target] & ~(uint64_t)UINT32_MAX) != stamp)
            {
                entries[target] = stamp | BUSTER_OBJECT_SYMBOL_UNDEFINED | (uint32_t)undefined_count;
                undefined[undefined_count++] = target;
                names += symbol_name_bytes[target];
            }
        }
    }
    builder->undefined_count = undefined_count;
    if (builder->local_places != 0)
    {
        // Charge only retained local names, renumber unnamed locals as object_fill_symbols does.
        names -= units->unit_name_bytes[builder->unit];
        uint32_t kept = 0;
        uint64_t unnamed = 0;
        for (uint32_t i = begin[0]; i < begin[2]; i += 1)
        {
            const bool local = i < begin[1];
            const bool keep = !local || builder->local_places[i - begin[0]] != 0;
            if (local)
            {
                builder->local_places[i - begin[0]] = keep ? kept++ : UINT32_MAX;
            }
            const uint32_t bytes = symbol_name_bytes[units->symbols[i]];
            if (keep && bytes != 0)
            {
                names += bytes;
            }
            else if (keep && local)
            {
                names += BUSTER_OBJECT_LOCAL_LABEL_BYTES + object_decimal_digits(unnamed++) + 1;
            }
        }
        builder->local_count = kept;
    }
    result = result && undefined_count <= BUSTER_OBJECT_SYMBOL_PLACE;
    if (!result && builder->error == OBJECT_ERROR_NONE)
    {
        builder->error = OBJECT_ERROR_RANGE;
    }
    builder->names_size = names;
    return result;
}

// A unit's function count in an ObjectDebug (every function for a descriptor of one unit).
static uint32_t object_debug_unit_functions(const ObjectDebug* debug, uint32_t unit)
{
    return debug->unit_count != 0 ? debug->unit_functions[unit] : debug->function_count;
}

// Whether a unit's entry of ObjectOptions.debug gives it no DWARF: no sections and no functions.
static bool object_debug_absent(const ObjectDebug* debug)
{
    bool absent = debug->extra.field_count == 0 && debug->extra.address_count == 0 && debug->function_count == 0 && debug->unit_count == 0;
    for (uint32_t section = 0; section < BUSTER_OBJECT_DEBUG_SECTIONS; section += 1)
    {
        absent = absent && debug->sections[section].length == 0;
    }
    return absent;
}

// A LEB128 at `*at` in `bytes`, before `end`: its value's low 64 bits into `*value`, and `*at` past it; false if it runs
// to `end`.
static bool object_debug_leb(const uint8_t* bytes, uint64_t end, uint64_t* at, uint64_t* value)
{
    uint64_t result = 0;
    uint32_t shift = 0;
    bool more = true;
    bool valid = true;
    while (valid && more)
    {
        valid = *at < end;
        const uint8_t byte = valid ? bytes[*at] : 0;
        result |= valid && shift < 64 ? (uint64_t)(byte & 0x7f) << shift : 0;
        more = (byte & 0x80) != 0;
        *at += valid ? 1 : 0;
        shift += 7;
    }
    *value = result;
    return valid;
}

// The end of the abbreviation table at `at` in .debug_abbrev: its declarations (a code, a tag, a children byte, then
// attribute and form pairs to a pair of zeros, an implicit constant's value after its form) to the zero code that ends
// it; or 0 if one runs past the slice.
static uint64_t object_debug_abbreviations_end(String8 abbreviations, uint64_t at)
{
    const uint8_t* bytes = (const uint8_t*)abbreviations.pointer;
    const uint64_t end = abbreviations.length;
    uint64_t code = 1;
    bool valid = true;
    while (valid && code != 0)
    {
        valid = object_debug_leb(bytes, end, &at, &code);
        uint64_t tag = 0;
        valid = valid && (code == 0 || (object_debug_leb(bytes, end, &at, &tag) && at < end));
        at += valid && code != 0 ? 1 : 0;
        uint64_t name = code != 0 ? 1 : 0;
        uint64_t form = name;
        while (valid && (name != 0 || form != 0))
        {
            uint64_t constant = 0;
            valid = object_debug_leb(bytes, end, &at, &name) && object_debug_leb(bytes, end, &at, &form) &&
                    (form != 0x21 || object_debug_leb(bytes, end, &at, &constant));
        }
    }
    return valid ? at : 0;
}

// A unit's contribution with a 4-byte unit_length at `at` in `section`, with `header` more bytes of its header in it:
// whether its version (2 bytes) is 5, its address size 8 and its segment selector size 0, and its end into `*end`.
static bool object_debug_contribution(String8 section, uint64_t at, uint32_t header, uint64_t* end)
{
    uint32_t length = 0;
    uint16_t version = 0;
    bool valid = at <= section.length && section.length - at >= 4 + (uint64_t)header;
    if (valid)
    {
        memcpy(&length, section.pointer + at, 4);
        memcpy(&version, section.pointer + at + 4, 2);
        valid = length >= header && length <= section.length - at - 4 && version == 5 && section.pointer[at + 6] == 8 && section.pointer[at + 7] == 0;
        *end = at + 4 + length;
    }
    return valid;
}

// Whether the unit's entry of ObjectOptions.debug is the DWARF of its functions as debug.c writes it: the slices not
// empty and within DWARF32's offsets; the units' function counts adding up to the functions; each unit's contributions,
// one after another in each section and filling it:
//   - .debug_info's, by its unit_length, its header DWARF 5, DW_UT_compile and 8-byte addresses, holding its four fields
//     where debug.c writes them: the abbreviation offset 8 bytes in, and the compile unit DIE's line program, address
//     base and range lists one after another past its abbreviation code (1), its three strings and its language; each
//     the place of the unit's own contribution to the section it points into: its abbreviation table's start, its line
//     program's, its address table's past its 8-byte header and its range lists' past their 12-byte header;
//   - its abbreviation table, read declaration by declaration to its zero code;
//   - its line program and range lists, by their unit_lengths, their headers DWARF 5 with 8-byte addresses and no
//     segment selector, and the range lists' without offset entries;
//   - .debug_addr's, its header (unit_length 4 + 8n, DWARF 5, 8-byte addresses, no segment selector) and its addresses;
// the line addresses ascending, each a DW_LNE_set_address operand inside .debug_line; and each function an ordinary
// function the unit defines in a TEXT atom, at an offset inside it. These checks hold a descriptor to the layout
// debug.c writes, its headers and its contributions' places, which keeps a malformed one's relocations inside its
// sections, at its own contributions and on the unit's definitions; they don't decode the DIEs past the compile unit
// DIE's section offsets, the abbreviations' contents, the line programs' opcodes or the range lists' entries.
static bool object_debug_valid(const ObjectDebug* debug, const Link* link, uint32_t owning_unit)
{
    bool valid = true;
    for (uint32_t section = 0; section < BUSTER_OBJECT_DEBUG_SECTIONS; section += 1)
    {
        valid &= (section >= BUSTER_NATIVE_DEBUG_CORE_SECTIONS && debug->sections[section].length == 0) ||
                     (debug->sections[section].pointer != 0 && debug->sections[section].length != 0 && debug->sections[section].length < 0xfffffff0u);
    }
    const uint32_t units = debug->unit_count != 0 ? debug->unit_count : 1;
    valid &= (debug->function_count == 0 || (debug->functions != 0 && debug->line_addresses != 0)) && (debug->unit_count == 0 || debug->unit_functions != 0) &&
             debug->fields != 0;
    const String8 infos = debug->sections[BUSTER_OBJECT_DEBUG_INFO];
    const String8 addresses = debug->sections[BUSTER_OBJECT_DEBUG_ADDR];
    const String8 line = debug->sections[BUSTER_OBJECT_DEBUG_LINE];
    uint64_t functions = 0;
    uint64_t info = 0;
    uint64_t abbreviations = 0;
    uint64_t lines = 0;
    uint64_t addr = 0;
    uint64_t ranges = 0;
    for (uint32_t unit = 0; valid && unit < units; unit += 1)
    {
        const uint64_t count = object_debug_unit_functions(debug, unit);
        uint32_t info_length = 0;
        uint32_t addr_length = 0;
        uint16_t version = 0;
        valid = info <= infos.length && infos.length - info >= 8 && addr + 8 + 8 * count <= addresses.length;
        if (valid)
        {
            memcpy(&info_length, infos.pointer + info, 4);
            memcpy(&addr_length, addresses.pointer + addr, 4);
            memcpy(&version, addresses.pointer + addr + 4, 2);
            valid = info_length >= 4 && info_length <= infos.length - info - 4 && addr_length == 4 + 8 * count && version == 5 && addresses.pointer[addr + 6] == 8 &&
                    addresses.pointer[addr + 7] == 0;
            memcpy(&version, infos.pointer + info + 4, 2);
            valid = valid && version == 5 && infos.pointer[info + 6] == 1 && infos.pointer[info + 7] == 8;
        }
        // The unit's other contributions: where each starts and ends.
        const uint64_t abbreviations_end = valid ? object_debug_abbreviations_end(debug->sections[BUSTER_OBJECT_DEBUG_ABBREV], abbreviations) : 0;
        uint64_t lines_end = 0;
        uint64_t ranges_end = 0;
        uint32_t offsets = 1;
        valid = valid && abbreviations_end != 0 && object_debug_contribution(line, lines, 4, &lines_end) &&
                object_debug_contribution(debug->sections[BUSTER_OBJECT_DEBUG_RNGLISTS], ranges, 8, &ranges_end);
        if (valid)
        {
            memcpy(&offsets, debug->sections[BUSTER_OBJECT_DEBUG_RNGLISTS].pointer + ranges + 8, 4);
            valid = offsets == 0;
        }
        // Where the four fields are: the header's abbreviation offset 8 bytes in, then the compile unit DIE's line
        // program, address base and range lists, one after another past its abbreviation code (1), its name,
        // compilation directory and producer strings and its language's 2 bytes.
        const uint64_t end = info + 4 + info_length;
        uint64_t die = info + 12;
        uint64_t code = 0;
        valid = valid && object_debug_leb((const uint8_t*)infos.pointer, end, &die, &code) && code == 1;
        for (uint32_t string = 0; valid && string < 3; string += 1)
        {
            const char* nul = die < end ? memchr(infos.pointer + die, 0, end - die) : 0;
            valid = nul != 0;
            die = valid ? (uint64_t)(nul - infos.pointer) + 1 : die;
        }
        const uint64_t places[BUSTER_OBJECT_DEBUG_FIELDS] = { info + 8, die + 2, die + 6, die + 10 };
        const uint64_t expected[BUSTER_OBJECT_DEBUG_FIELDS] = { abbreviations, lines, addr + 8, ranges + 12 };
        for (uint32_t field = 0; valid && field < BUSTER_OBJECT_DEBUG_FIELDS; field += 1)
        {
            const uint64_t at = debug->fields[(uint64_t)BUSTER_OBJECT_DEBUG_FIELDS * unit + field];
            uint32_t value = 0;
            valid = at == places[field] && at + 4 <= end;
            if (valid)
            {
                memcpy(&value, infos.pointer + at, 4);
                valid = value == expected[field];
            }
        }
        functions += count;
        info = end;
        abbreviations = abbreviations_end;
        lines = lines_end;
        addr += 8 + 8 * count;
        ranges = ranges_end;
    }
    valid &= functions == debug->function_count && info == infos.length && abbreviations == debug->sections[BUSTER_OBJECT_DEBUG_ABBREV].length &&
             lines == line.length && addr == addresses.length && ranges == debug->sections[BUSTER_OBJECT_DEBUG_RNGLISTS].length;
    valid = valid && native_debug_extra_valid(debug->sections, &debug->extra);
    for (uint32_t a = 0; valid && a < debug->extra.address_count; a += 1)
    {
        const NativeDebugAddress address = debug->extra.addresses[a];
        valid = address.symbol < link->symbols.count;
        const AtomId atom = valid ? link->symbols.atom[address.symbol] : 0;
        valid = valid && atom != 0 && atom < link->atoms.count && link->atoms.unit[atom] == owning_unit &&
                (link->symbols.flags[address.symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_OBJECT &&
                link->symbols.value[address.symbol] <= link->atoms.size[atom] && address.addend <= link->atoms.size[atom] - link->symbols.value[address.symbol];
    }
    uint64_t previous_end = 0;
    for (uint32_t function = 0; valid && function < debug->function_count; function += 1)
    {
        const SymbolId symbol = debug->functions[function];
        const uint64_t offset = debug->line_addresses[function];
        valid = symbol != 0 && symbol < link->symbols.count && offset >= 3 && offset >= previous_end &&
                offset + 8 <= line.length;
        if (valid)
        {
            const AtomId atom = link->symbols.atom[symbol];
            valid = atom != 0 && atom < link->atoms.count && link->atoms.unit[atom] == owning_unit && link->atoms.class[atom] == BUSTER_LINK_CLASS_TEXT &&
                    (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_FUNCTION &&
                    link->symbols.value[symbol] < link->atoms.size[atom] && line.pointer[offset - 3] == 0 && line.pointer[offset - 2] == 9 && line.pointer[offset - 1] == 2;
        }
        previous_end = offset + 8;
    }
    return valid;
}

// With the unit's DWARF: whether it is valid (OBJECT_ERROR_DEBUG if not), each of its sections' relocations, and the
// section symbols they refer to: those of the four sections the units' fields point into, and each function's section's.
static bool object_count_debug(ObjectBuilder* builder)
{
    const ObjectDebug* debug = builder->debug;
    const bool result = debug == 0 || object_debug_valid(debug, builder->link, builder->unit);
    memset(builder->debug_relocations, 0, sizeof(builder->debug_relocations));
    memset(builder->debug_symbol, 0, sizeof(builder->debug_symbol));
    if (debug != 0 && result)
    {
        const uint64_t units = debug->unit_count != 0 ? debug->unit_count : 1;
        builder->debug_relocations[BUSTER_OBJECT_DEBUG_INFO] = BUSTER_OBJECT_DEBUG_FIELDS * units + debug->extra.field_count + debug->extra.address_count;
        builder->debug_relocations[BUSTER_OBJECT_DEBUG_LINE] = debug->function_count;
        builder->debug_relocations[BUSTER_OBJECT_DEBUG_ADDR] = debug->function_count;
        for (uint32_t section = BUSTER_OBJECT_DEBUG_INFO + 1; section < BUSTER_OBJECT_DEBUG_SECTIONS; section += 1)
        {
            builder->debug_symbol[section] = debug->sections[section].length != 0 ? 1 : 0;
        }
        for (uint32_t function = 0; function < debug->function_count; function += 1)
        {
            const AtomId atom = builder->link->symbols.atom[debug->functions[function]];
            builder->sections[builder->units->atom_section[atom]].symbol = 1;
        }
    }
    if (debug != NULL && result)
    {
        for (uint32_t a = 0; a < debug->extra.address_count; a += 1)
        {
            const AtomId atom = builder->link->symbols.atom[debug->extra.addresses[a].symbol];
            builder->sections[builder->units->atom_section[atom]].symbol = 1;
        }
    }
    if (!result)
    {
        builder->error = OBJECT_ERROR_DEBUG;
    }
    return result;
}

// The length of a section of atoms' name, which a function section takes from its atom's.
static uint64_t object_section_name_bytes(const ObjectBuilder* builder, const ObjectSection* section)
{
    uint64_t result = object_class_sections[section->class].name_length;
    if (section->explicit_section != 0)
    {
        result = section->explicit_section->name.length;
    }
    else if (builder->options.function_sections && section->class == BUSTER_LINK_CLASS_TEXT)
    {
        const NameId name = builder->units->atom_name[builder->atoms[section->atom_begin]];
        result = name != 0 ? BUSTER_OBJECT_FUNCTION_SECTION_PREFIX_BYTES + builder->link->names.length[name] : result;
    }
    return result;
}

// Places what was counted: the section indices (each section of atoms followed by its .rela section), the section
// symbols and the other symbols' indices, the section names' offsets in .shstrtab (a .rela section's name holds its
// section's at BUSTER_OBJECT_RELA_PREFIX_BYTES), and each section's range of the file after the ELF header, in index
// order, then the section headers. Every sum is checked.
static bool object_place(ObjectBuilder* builder, Arena* scratch)
{
    bool result = true;
    uint64_t index = 1 + (uint64_t)builder->group_count;
    uint64_t symbol = 2;
    uint64_t name = 1 + (builder->group_count != 0 ? sizeof(".group") : 0);
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        ObjectSection* section = &builder->sections[s];
        const uint64_t bytes = object_section_name_bytes(builder, section) + 1;
        section->index = (uint32_t)index;
        section->relocation_index = section->fixup_count != 0 ? (uint32_t)(index + 1) : 0;
        section->name = (uint32_t)(name + (section->fixup_count != 0 ? BUSTER_OBJECT_RELA_PREFIX_BYTES : 0));
        index += section->fixup_count != 0 ? 2 : 1;
        name += bytes + (section->fixup_count != 0 ? BUSTER_OBJECT_RELA_PREFIX_BYTES : 0);
        section->symbol = section->symbol != 0 ? (uint32_t)symbol : 0;
        symbol += section->symbol != 0 ? 1 : 0;
        result = result && index < UINT32_MAX && name < UINT32_MAX;
    }
    // The DWARF's sections, the same way, after them.
    for (uint32_t s = 0; builder->debug != 0 && s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
    {
        if (builder->debug->sections[s].length != 0)
        {
            const bool relocated = builder->debug_relocations[s] != 0;
            builder->debug_index[s] = (uint32_t)index;
            builder->debug_relocation_index[s] = relocated ? (uint32_t)(index + 1) : 0;
            builder->debug_name[s] = (uint32_t)(name + (relocated ? BUSTER_OBJECT_RELA_PREFIX_BYTES : 0));
            index += relocated ? 2 : 1;
            name += strlen(object_debug_sections[s]) + 1 + (relocated ? BUSTER_OBJECT_RELA_PREFIX_BYTES : 0);
            builder->debug_symbol[s] = builder->debug_symbol[s] != 0 ? (uint32_t)symbol : 0;
            symbol += builder->debug_symbol[s] != 0 ? 1 : 0;
            result = result && index < UINT32_MAX && name < UINT32_MAX;
        }
    }
    // .symtab_shndx only when a section's index needs it.
    const bool extended = index - 1 >= SHN_LORESERVE;
    builder->note_index = (uint32_t)index;
    builder->comment_index = (uint32_t)(index + 1);
    builder->symbol_table_index = (uint32_t)(index + 2);
    builder->extended_index = extended ? (uint32_t)(index + 3) : 0;
    builder->names_index = (uint32_t)(index + (extended ? 4 : 3));
    builder->section_names_index = builder->names_index + 1;
    builder->header_count = builder->section_names_index + 1;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(object_trailing_sections); i += 1)
    {
        name += strlen(object_trailing_sections[i]) + 1;
    }
    name += extended ? sizeof(BUSTER_OBJECT_EXTENDED_SECTION) : 0;
    builder->section_names_size = name;
    builder->section_symbol_count = symbol - 2;
    builder->local_base = symbol;
    builder->synthetic_base = builder->local_base + builder->local_count;
    builder->global_base = builder->synthetic_base + builder->synthetic_count;
    builder->undefined_base = builder->global_base + builder->global_count;
    builder->symbol_count = builder->undefined_base + builder->undefined_count;
    result = result && index + 5 < UINT32_MAX && name < UINT32_MAX && builder->names_size < UINT32_MAX && builder->symbol_count < UINT32_MAX;

    // The headers, with every field but the offsets.
    builder->headers = result ? BUSTER_ARENA_PUSH_ARRAY(scratch, Elf64_Shdr, builder->header_count) : 0;
    if (result && builder->headers == 0)
    {
        builder->error = OBJECT_ERROR_FULL;
        result = false;
    }
    if (result)
    {
        Elf64_Shdr* headers = builder->headers;
        headers[0] = (Elf64_Shdr){
            .sh_size = builder->header_count >= SHN_LORESERVE ? builder->header_count : 0,
            .sh_link = builder->section_names_index >= SHN_LORESERVE ? builder->section_names_index : 0,
        };
        uint64_t synthetic = builder->synthetic_base;
        for (uint32_t g = 1; g < builder->link->groups.count; g += 1)
        {
            ObjectGroup* placed = &builder->groups[g];
            if (placed->index != 0)
            {
                const SymbolId signature = placed->signature;
                const AtomId signature_atom = builder->link->groups.data[g].signature_atom;
                uint64_t symbol = synthetic;
                if (signature_atom != 0)
                {
                    symbol = builder->sections[builder->units->atom_section[signature_atom]].symbol;
                }
                else if (signature == 0)
                {
                    synthetic += 1;
                }
                else
                {
                    const uint64_t info = builder->units->symbol_info[signature];
                    const uint32_t code = info >> 32 == builder->unit ? (uint32_t)info : (uint32_t)builder->symbols->entries[signature];
                    const uint32_t kind = code & BUSTER_OBJECT_SYMBOL_KIND;
                    const uint32_t place = code & BUSTER_OBJECT_SYMBOL_PLACE;
                    symbol = kind == BUSTER_OBJECT_SYMBOL_LOCAL ? builder->local_base + (builder->local_places != 0 ? builder->local_places[place] : place) :
                             kind == BUSTER_OBJECT_SYMBOL_GLOBAL ? builder->global_base + place : builder->undefined_base + place;
                }
                placed->symbol = (uint32_t)symbol;
                headers[placed->index] = (Elf64_Shdr){
                    .sh_name = 1,
                    .sh_type = SHT_GROUP,
                    .sh_size = ((uint64_t)placed->members + 1) * sizeof(uint32_t),
                    .sh_link = builder->symbol_table_index,
                    .sh_info = placed->symbol,
                    .sh_addralign = 4,
                    .sh_entsize = sizeof(uint32_t),
                };
            }
        }
        for (uint32_t s = 0; s < builder->section_count; s += 1)
        {
            const ObjectSection* section = &builder->sections[s];
            const ObjectSectionFormat* format = &object_class_sections[section->class];
            const ObjectAtomSection* explicit = section->explicit_section;
            // A linked section's sh_link is its atom's section's index (#1447, ObjectAtomSection.link).
            const AtomId linked = explicit != 0 ? explicit->link : 0;
            headers[section->index] = (Elf64_Shdr){
                .sh_name = section->name,
                .sh_type = explicit != 0 ? explicit->type : format->type,
                .sh_flags = (explicit != 0 ? explicit->flags : format->flags) | (section->group != 0 ? SHF_GROUP : 0),
                .sh_size = section->size,
                .sh_link = linked != 0 ? builder->sections[builder->units->atom_section[linked]].index : 0,
                .sh_addralign = section->alignment,
                .sh_entsize = explicit != 0 ? explicit->entry_size : format->entry_size,
            };
            if (section->relocation_index != 0)
            {
                headers[section->relocation_index] = (Elf64_Shdr){
                    .sh_name = section->name - (uint32_t)BUSTER_OBJECT_RELA_PREFIX_BYTES,
                    .sh_type = SHT_RELA,
                    .sh_flags = SHF_INFO_LINK | (section->group != 0 ? SHF_GROUP : 0),
                    .sh_size = section->fixup_count * sizeof(Elf64_Rela),
                    .sh_link = builder->symbol_table_index,
                    .sh_info = section->index,
                    .sh_addralign = 8,
                    .sh_entsize = sizeof(Elf64_Rela),
                };
            }
        }
        for (uint32_t s = 0; builder->debug != 0 && s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
        {
            if (builder->debug->sections[s].length != 0)
            {
                headers[builder->debug_index[s]] = (Elf64_Shdr){
                    .sh_name = builder->debug_name[s],
                    .sh_type = SHT_PROGBITS,
                    .sh_size = builder->debug->sections[s].length,
                    .sh_addralign = 1,
                };
                if (builder->debug_relocation_index[s] != 0)
                {
                    headers[builder->debug_relocation_index[s]] = (Elf64_Shdr){
                        .sh_name = builder->debug_name[s] - (uint32_t)BUSTER_OBJECT_RELA_PREFIX_BYTES,
                        .sh_type = SHT_RELA,
                        .sh_flags = SHF_INFO_LINK,
                        .sh_size = builder->debug_relocations[s] * sizeof(Elf64_Rela),
                        .sh_link = builder->symbol_table_index,
                        .sh_info = builder->debug_index[s],
                        .sh_addralign = 8,
                        .sh_entsize = sizeof(Elf64_Rela),
                    };
                }
            }
        }
        uint64_t trailing_name = builder->section_names_size - (extended ? sizeof(BUSTER_OBJECT_EXTENDED_SECTION) : 0);
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(object_trailing_sections); i += 1)
        {
            trailing_name -= strlen(object_trailing_sections[i]) + 1;
        }
        headers[builder->note_index] = (Elf64_Shdr){
            .sh_name = (uint32_t)trailing_name,
            .sh_type = SHT_PROGBITS,
            .sh_addralign = 1,
        };
        trailing_name += strlen(object_trailing_sections[0]) + 1;
        headers[builder->comment_index] = (Elf64_Shdr){
            .sh_name = (uint32_t)trailing_name,
            .sh_type = SHT_PROGBITS,
            .sh_flags = SHF_MERGE | SHF_STRINGS,
            .sh_size = BUSTER_OBJECT_COMMENT_BYTES,
            .sh_addralign = 1,
            .sh_entsize = 1,
        };
        trailing_name += strlen(object_trailing_sections[1]) + 1;
        headers[builder->symbol_table_index] = (Elf64_Shdr){
            .sh_name = (uint32_t)trailing_name,
            .sh_type = SHT_SYMTAB,
            .sh_size = builder->symbol_count * sizeof(Elf64_Sym),
            .sh_link = builder->names_index,
            .sh_info = (uint32_t)builder->global_base,
            .sh_addralign = 8,
            .sh_entsize = sizeof(Elf64_Sym),
        };
        trailing_name += strlen(object_trailing_sections[2]) + 1;
        headers[builder->names_index] = (Elf64_Shdr){
            .sh_name = (uint32_t)trailing_name,
            .sh_type = SHT_STRTAB,
            .sh_size = builder->names_size,
            .sh_addralign = 1,
        };
        trailing_name += strlen(object_trailing_sections[3]) + 1;
        headers[builder->section_names_index] = (Elf64_Shdr){
            .sh_name = (uint32_t)trailing_name,
            .sh_type = SHT_STRTAB,
            .sh_size = builder->section_names_size,
            .sh_addralign = 1,
        };
        trailing_name += strlen(object_trailing_sections[4]) + 1;
        if (extended)
        {
            headers[builder->extended_index] = (Elf64_Shdr){
                .sh_name = (uint32_t)trailing_name,
                .sh_type = SHT_SYMTAB_SHNDX,
                .sh_size = builder->symbol_count * sizeof(uint32_t),
                .sh_link = builder->symbol_table_index,
                .sh_addralign = 4,
                .sh_entsize = sizeof(uint32_t),
            };
        }

        // The file's ranges, after the ELF header, in index order: each section's contents at the next multiple of its
        // alignment (up to BUSTER_OBJECT_MAX_FILE_ALIGNMENT), and a zero-fill one where its contents would start.
        uint64_t offset = sizeof(Elf64_Ehdr);
        for (uint64_t i = 1; result && i < builder->header_count; i += 1)
        {
            Elf64_Shdr* header = &headers[i];
            const uint64_t alignment = header->sh_addralign < BUSTER_OBJECT_MAX_FILE_ALIGNMENT ? header->sh_addralign : BUSTER_OBJECT_MAX_FILE_ALIGNMENT;
            result = object_align(offset, alignment, &offset);
            header->sh_offset = offset;
            result = result && (header->sh_type == SHT_NOBITS || !__builtin_add_overflow(offset, header->sh_size, &offset));
        }
        result = result && object_align(offset, 8, &builder->headers_offset) &&
                 !__builtin_add_overflow(builder->headers_offset, builder->header_count * sizeof(Elf64_Shdr), &builder->size);
    }
    if (!result && builder->error == OBJECT_ERROR_NONE)
    {
        builder->error = OBJECT_ERROR_RANGE;
    }
    return result;
}

// A section index as st_shndx holds it: SHN_XINDEX from SHN_LORESERVE on, with the index in .symtab_shndx.
static uint16_t object_symbol_section_index(uint32_t index)
{
    return index >= SHN_LORESERVE ? SHN_XINDEX : (uint16_t)index;
}

// The sections of atoms' contents: each atom's bytes at its offset, int3 in code's gaps and zero in the others'.
static void object_fill_sections(const ObjectBuilder* builder, uint8_t* bytes)
{
    const LinkAtoms* atoms = &builder->link->atoms;
    const ObjectUnits* units = builder->units;
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        const ObjectSection* section = &builder->sections[s];
        if (!object_class_is_zero_fill(section->class))
        {
            uint8_t* contents = bytes + builder->headers[section->index].sh_offset;
            const uint8_t gap = section->class == BUSTER_LINK_CLASS_TEXT ? BUSTER_OBJECT_INT3 : 0;
            uint64_t end = 0;
            for (uint32_t i = section->atom_begin; i < section->atom_end; i += 1)
            {
                const AtomId atom = builder->atoms[i];
                const uint64_t offset = units->atom_offset[atom];
                memset(contents + end, gap, offset - end);
                if (atoms->size[atom] != 0)
                {
                    memcpy(contents + offset, atoms->bytes[atom], atoms->size[atom]);
                }
                end = offset + atoms->size[atom];
            }
        }
    }
}

// The relocations of each section of atoms, in order: its atoms', each atom's fixups in offset order. The columns the
// loops read are in locals: with -fno-strict-aliasing, each store would otherwise make the compiler load them again.
static void object_fill_relocations(const ObjectBuilder* builder, uint8_t* bytes)
{
    const Link* link = builder->link;
    const ObjectUnits* units = builder->units;
    const AtomId* unit_atoms = builder->atoms;
    const uint64_t* atom_offset = units->atom_offset;
    const uint32_t* atom_section = units->atom_section;
    const FixupId* fixup_begin = link->atoms.fixup_begin;
    const uint32_t* fixup_count = link->atoms.fixup_count;
    const uint32_t* offsets = link->fixups.offset;
    const SymbolId* targets = link->fixups.target;
    const uint8_t* kinds = link->fixups.kind;
    const int32_t* addends = link->fixups.addend;
    const int64_t* wide_addends = link->fixups.wide_addends;
    const AtomId* symbol_atoms = link->symbols.atom;
    const uint64_t* symbol_values = link->symbols.value;
    const uint64_t* fixup_codes = builder->fixup_codes;
    const ObjectSection* sections = builder->sections;
    // Each kind of symbol's first index, by its code's top bits.
    const uint64_t bases[4] = {
        builder->local_base,
        builder->global_base,
        builder->undefined_base,
        0,
    };
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        const ObjectSection* section = &sections[s];
        if (section->relocation_index != 0)
        {
            Elf64_Rela* relocation = (Elf64_Rela*)(bytes + builder->headers[section->relocation_index].sh_offset);
            for (uint32_t i = section->atom_begin; i < section->atom_end; i += 1)
            {
                const AtomId atom = unit_atoms[i];
                const uint64_t base = atom_offset[atom];
                const FixupId first = fixup_begin[atom];
                const FixupId end = first + fixup_count[atom];
                for (FixupId fixup = first; fixup < end; fixup += 1)
                {
                    // What object_count_symbols found the target to be: its index is its kind's first plus its place,
                    // unless the relocation refers to a local target's section symbol.
                    const SymbolId target = targets[fixup];
                    const uint64_t found = fixup_codes[fixup];
                    const uint32_t code = (uint32_t)found;
                    const uint8_t kind_bits = kinds[fixup];
                    const uint8_t kind = kind_bits & BUSTER_LINK_FIXUP_KIND;
                    int64_t addend = (kind_bits & BUSTER_LINK_FIXUP_WIDE) != 0 ? wide_addends[(uint32_t)addends[fixup]] : addends[fixup];
                    uint64_t index = bases[code >> BUSTER_OBJECT_SYMBOL_KIND_SHIFT] + (code & BUSTER_OBJECT_SYMBOL_PLACE);
                    if ((code & BUSTER_OBJECT_SYMBOL_KIND) == BUSTER_OBJECT_SYMBOL_LOCAL && builder->local_places != 0)
                    {
                        index = builder->local_base + builder->local_places[code & BUSTER_OBJECT_SYMBOL_PLACE];
                    }
                    if ((found & BUSTER_OBJECT_FIXUP_SECTION) != 0)
                    {
                        const AtomId target_atom = symbol_atoms[target];
                        index = sections[atom_section[target_atom]].symbol;
                        // object_count_symbols checked that this stays within 64 bits.
                        addend += (int64_t)(atom_offset[target_atom] + symbol_values[target]);
                    }
                    *relocation = (Elf64_Rela){
                        .r_offset = base + offsets[fixup],
                        .r_info = ELF64_R_INFO(index, object_relocation_types[kind]),
                        .r_addend = addend,
                    };
                    relocation += 1;
                }
            }
        }
    }
}

// The number of a sorted column's offsets below `value`: a record's place in .rela.debug_info is its index in its
// column plus these counts over the other two columns. Each column is sorted and the three are disjoint (debug.c's
// fields, and native_debug_extra_valid's), so the places are a permutation in offset order (#4353), and each count is
// a binary search that doesn't depend on the others.
static uint64_t object_debug_below_core(const uint32_t* offsets, uint64_t count, uint64_t value)
{
    uint64_t low = 0;
    uint64_t high = count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        const bool below = offsets[middle] < value;
        low = below ? middle + 1 : low;
        high = below ? high : middle;
    }
    return low;
}

static uint64_t object_debug_below_fields(const NativeDebugField* fields, uint64_t count, uint64_t value)
{
    uint64_t low = 0;
    uint64_t high = count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        const bool below = fields[middle].offset < value;
        low = below ? middle + 1 : low;
        high = below ? high : middle;
    }
    return low;
}

static uint64_t object_debug_below_addresses(const NativeDebugAddress* addresses, uint64_t count, uint64_t value)
{
    uint64_t low = 0;
    uint64_t high = count;
    while (low < high)
    {
        const uint64_t middle = low + (high - low) / 2;
        const bool below = addresses[middle].offset < value;
        low = below ? middle + 1 : low;
        high = below ? high : middle;
    }
    return low;
}

// The DWARF's sections and their relocations (ObjectDebug): the descriptor's bytes with its fields and address slots
// zeroed, each unit's fields relocated against the sections they point into, by the offsets they held, and each
// function's address slot and line address against its section's symbol, in unit order. .rela.debug_info holds the
// unit fields, the extra fields and the extra addresses merged by offset (#4353: a link-foreign input whose fields
// are in order takes the common path).
static void object_fill_debug(const ObjectBuilder* builder, uint8_t* bytes)
{
    const ObjectDebug* debug = builder->debug;
    const Link* link = builder->link;
    const ObjectUnits* units = builder->units;
    const Elf64_Shdr* headers = builder->headers;
    uint8_t* contents[BUSTER_OBJECT_DEBUG_SECTIONS];
    for (uint32_t s = 0; s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
    {
        contents[s] = bytes + headers[builder->debug_index[s]].sh_offset;
        if (debug->sections[s].length != 0)
        {
            memcpy(contents[s], debug->sections[s].pointer, debug->sections[s].length);
        }
    }
    Elf64_Rela* fields = (Elf64_Rela*)(bytes + headers[builder->debug_relocation_index[BUSTER_OBJECT_DEBUG_INFO]].sh_offset);
    const uint64_t core_fields = (uint64_t)BUSTER_OBJECT_DEBUG_FIELDS * (debug->unit_count != 0 ? debug->unit_count : 1);
    const uint64_t extra_fields = debug->extra.field_count;
    const uint64_t extra_addresses = debug->extra.address_count;
    for (uint64_t f = 0; f < core_fields; f += 1)
    {
        const uint32_t at = debug->fields[f];
        uint32_t value = 0;
        memcpy(&value, contents[BUSTER_OBJECT_DEBUG_INFO] + at, 4);
        memset(contents[BUSTER_OBJECT_DEBUG_INFO] + at, 0, 4);
        const uint64_t place = f + object_debug_below_fields(debug->extra.fields, extra_fields, at) +
                               object_debug_below_addresses(debug->extra.addresses, extra_addresses, at);
        fields[place] = (Elf64_Rela){
            .r_offset = at,
            .r_info = ELF64_R_INFO(builder->debug_symbol[f % BUSTER_OBJECT_DEBUG_FIELDS + 1], R_X86_64_32),
            .r_addend = value,
        };
    }
    for (uint32_t f = 0; f < debug->extra.field_count; f += 1)
    {
        const NativeDebugField field = debug->extra.fields[f];
        uint32_t value = 0;
        memcpy(&value, contents[0] + field.offset, 4);
        memset(contents[0] + field.offset, 0, 4);
        const uint64_t place = f + object_debug_below_core(debug->fields, core_fields, field.offset) +
                               object_debug_below_addresses(debug->extra.addresses, extra_addresses, field.offset);
        fields[place] = (Elf64_Rela){
            .r_offset = field.offset,
            .r_info = ELF64_R_INFO(builder->debug_symbol[field.section], R_X86_64_32),
            .r_addend = value,
        };
    }
    for (uint32_t a = 0; a < debug->extra.address_count; a += 1)
    {
        const NativeDebugAddress address = debug->extra.addresses[a];
        const AtomId atom = link->symbols.atom[address.symbol];
        memset(contents[0] + address.offset, 0, 8);
        const uint64_t place = a + object_debug_below_core(debug->fields, core_fields, address.offset) +
                               object_debug_below_fields(debug->extra.fields, extra_fields, address.offset);
        fields[place] = (Elf64_Rela){
            .r_offset = address.offset,
            .r_info = ELF64_R_INFO(builder->sections[units->atom_section[atom]].symbol, R_X86_64_64),
            .r_addend = (int64_t)(units->atom_offset[atom] + link->symbols.value[address.symbol] + address.addend),
        };
    }
    const bool any = debug->function_count != 0;
    Elf64_Rela* lines = any ? (Elf64_Rela*)(bytes + headers[builder->debug_relocation_index[BUSTER_OBJECT_DEBUG_LINE]].sh_offset) : 0;
    Elf64_Rela* slots = any ? (Elf64_Rela*)(bytes + headers[builder->debug_relocation_index[BUSTER_OBJECT_DEBUG_ADDR]].sh_offset) : 0;
    const uint32_t unit_count = debug->unit_count != 0 ? debug->unit_count : 1;
    uint32_t function = 0;
    uint64_t base = 0;
    for (uint32_t unit = 0; unit < unit_count; unit += 1)
    {
        const uint32_t count = object_debug_unit_functions(debug, unit);
        for (uint32_t i = 0; i < count; i += 1)
        {
            const SymbolId symbol = debug->functions[function];
            const AtomId atom = link->symbols.atom[symbol];
            const uint64_t info = ELF64_R_INFO(builder->sections[units->atom_section[atom]].symbol, R_X86_64_64);
            const int64_t addend = (int64_t)(units->atom_offset[atom] + link->symbols.value[symbol]);
            const uint64_t slot = base + 8 + 8ull * i;
            const uint32_t line = debug->line_addresses[function];
            memset(contents[BUSTER_OBJECT_DEBUG_ADDR] + slot, 0, 8);
            memset(contents[BUSTER_OBJECT_DEBUG_LINE] + line, 0, 8);
            slots[function] = (Elf64_Rela){
                .r_offset = slot,
                .r_info = info,
                .r_addend = addend,
            };
            lines[function] = (Elf64_Rela){
                .r_offset = line,
                .r_info = info,
                .r_addend = addend,
            };
            function += 1;
        }
        base += 8 + 8ull * count;
    }
}

// Copies a name of `bytes` bytes, its NUL among them: one masked 64-byte load and store for a name of up to 64 bytes,
// as most C names are, rather than a call to memcpy, and memcpy for a longer one. A masked load and store touch nothing
// past `bytes`, so they are safe at the end of a page.
static void object_copy_name(uint8_t* destination, const uint8_t* source, uint64_t bytes)
{
    if (bytes <= 64)
    {
        const __mmask64 mask = _bzhi_u64(UINT64_MAX, (uint32_t)bytes);
        _mm512_mask_storeu_epi8(destination, mask, _mm512_maskz_loadu_epi8(mask, source));
    }
    else
    {
        memcpy(destination, source, bytes);
    }
}

// .symtab, .symtab_shndx and .strtab: the symbols in their order (object_place), and their names in the same order. The
// columns the loops read are in locals, as in object_fill_relocations.
static void object_fill_symbols(const ObjectBuilder* builder, uint8_t* bytes)
{
    const Link* link = builder->link;
    const ObjectUnits* units = builder->units;
    const NameId* symbol_names = link->symbols.name;
    const AtomId* symbol_atoms = link->symbols.atom;
    const uint64_t* symbol_values = link->symbols.value;
    const uint64_t* symbol_sizes = link->symbols.size;
    const uint64_t* elf_sizes = builder->options.symbol_sizes;
    const uint8_t* symbol_flags = link->symbols.flags;
    const uint8_t* const* name_bytes = link->names.bytes;
    const uint32_t* symbol_name_bytes = units->symbol_name_bytes;
    const uint32_t* atom_section = units->atom_section;
    const uint64_t* atom_offset = units->atom_offset;
    const SymbolId* unit_symbols = units->symbols;
    const ObjectSection* sections = builder->sections;
    Elf64_Sym* entries = (Elf64_Sym*)(bytes + builder->headers[builder->symbol_table_index].sh_offset);
    uint32_t* extended = builder->extended_index != 0 ? (uint32_t*)(bytes + builder->headers[builder->extended_index].sh_offset) : 0;
    uint8_t* names = bytes + builder->headers[builder->names_index].sh_offset;
    uint64_t name = 1;
    names[0] = 0;
    entries[0] = (Elf64_Sym){ 0 };
    entries[1] = (Elf64_Sym){
        .st_name = builder->source_name.length != 0 ? 1 : 0,
        .st_info = ELF64_ST_INFO(STB_LOCAL, STT_FILE),
        .st_shndx = SHN_ABS,
    };
    if (builder->source_name.length != 0)
    {
        memcpy(names + name, builder->source_name.pointer, builder->source_name.length);
        names[name + builder->source_name.length] = 0;
        name += builder->source_name.length + 1;
    }
    if (extended != 0)
    {
        memset(extended, 0, builder->symbol_count * sizeof(uint32_t));
    }
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        const ObjectSection* section = &sections[s];
        if (section->symbol != 0)
        {
            entries[section->symbol] = (Elf64_Sym){
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                .st_shndx = object_symbol_section_index(section->index),
            };
            if (extended != 0 && section->index >= SHN_LORESERVE)
            {
                extended[section->symbol] = section->index;
            }
        }
    }
    for (uint32_t s = 0; builder->debug != 0 && s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
    {
        if (builder->debug->sections[s].length != 0)
        {
            if (builder->debug_symbol[s] != 0)
            {
                entries[builder->debug_symbol[s]] = (Elf64_Sym){
                    .st_info = ELF64_ST_INFO(STB_LOCAL, STT_SECTION),
                    .st_shndx = object_symbol_section_index(builder->debug_index[s]),
                };
                if (extended != 0 && builder->debug_index[s] >= SHN_LORESERVE)
                {
                    extended[builder->debug_symbol[s]] = builder->debug_index[s];
                }
            }
        }
    }
    // The unit's symbols, locals first, as object_prepare grouped them: each at its atom's offset in its section, and
    // the locals without a name named .LC<n>.
    const uint32_t* begin = units->symbol_begin + 2 * (uint64_t)builder->unit;
    Elf64_Sym* entry = entries + builder->local_base;
    uint64_t unnamed = 0;
    for (uint32_t i = begin[0]; i < begin[2]; i += 1)
    {
        if (i == begin[1])
        {
            entry = entries + builder->global_base;
        }
        if (i < begin[1] && builder->local_places != 0 && builder->local_places[i - begin[0]] == UINT32_MAX)
        {
            continue;
        }
        const SymbolId symbol = unit_symbols[i];
        const uint32_t name_bytes_with_nul = symbol_name_bytes[symbol];
        const bool labelled = name_bytes_with_nul == 0 && i < begin[1];
        const AtomId atom = symbol_atoms[symbol];
        const uint8_t flags = symbol_flags[symbol];
        // A common symbol is SHN_COMMON's, its value its atom's alignment, as GNU as writes .comm's (object_prepare
        // places no section of its atom). An absolute symbol is SHN_ABS's, its value itself (#5042).
        const bool common = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_COMMON;
        const bool absolute = link->symbols.source[symbol] == BUSTER_LINK_SOURCE_ABSOLUTE;
        const uint32_t section = common ? SHN_COMMON : absolute ? SHN_ABS : sections[atom_section[atom]].index;
        *entry = (Elf64_Sym){
            .st_name = name_bytes_with_nul != 0 || labelled ? (uint32_t)name : 0,
            .st_info = link_symbol_elf_info(flags),
            .st_other = flags >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT,
            .st_shndx = (uint16_t)(common ? SHN_COMMON : absolute ? SHN_ABS : object_symbol_section_index(section)),
            .st_value = common ? UINT64_C(1) << link->atoms.alignment_log2[atom] : absolute ? symbol_values[symbol] : atom_offset[atom] + symbol_values[symbol],
            .st_size = elf_sizes != 0 ? elf_sizes[symbol] : symbol_sizes[symbol],
        };
        if (extended != 0 && !common && !absolute && section >= SHN_LORESERVE)
        {
            extended[entry - entries] = section;
        }
        if (name_bytes_with_nul != 0)
        {
            object_copy_name(names + name, name_bytes[symbol_names[symbol]], name_bytes_with_nul);
            name += name_bytes_with_nul;
        }
        else if (labelled)
        {
            memcpy(names + name, BUSTER_OBJECT_LOCAL_LABEL, BUSTER_OBJECT_LOCAL_LABEL_BYTES);
            name += BUSTER_OBJECT_LOCAL_LABEL_BYTES;
            name += object_write_decimal(names + name, unnamed);
            names[name] = 0;
            name += 1;
            unnamed += 1;
        }
        entry += 1;
    }
    for (uint32_t g = 1; g < link->groups.count; g += 1)
    {
        const LinkGroup group = link->groups.data[g];
        const ObjectGroup placed = builder->groups[g];
        if (placed.index != 0 && placed.signature == 0 && group.signature_atom == 0)
        {
            entries[placed.symbol] = (Elf64_Sym){
                .st_name = (uint32_t)name,
                .st_info = ELF64_ST_INFO(STB_LOCAL, STT_NOTYPE),
                .st_shndx = object_symbol_section_index(placed.index),
            };
            if (extended != 0 && placed.index >= SHN_LORESERVE)
            {
                extended[placed.symbol] = placed.index;
            }
            const uint64_t length = (uint64_t)link->names.length[group.name] + 1;
            object_copy_name(names + name, link->names.bytes[group.name], length);
            name += length;
        }
    }
    entry = entries + builder->undefined_base;
    // The undefined symbols: no type but TLS (or each its own, and its size, ObjectOptions.undefined_types), with their
    // binding and visibility.
    const SymbolId* undefined = builder->undefined;
    const bool typed = builder->options.undefined_types;
    for (uint64_t i = 0; i < builder->undefined_count; i += 1)
    {
        const SymbolId symbol = undefined[i];
        const uint32_t name_bytes_with_nul = symbol_name_bytes[symbol];
        const uint8_t flags = symbol_flags[symbol];
        const bool tls = (flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS;
        *entry = (Elf64_Sym){
            .st_name = name_bytes_with_nul != 0 ? (uint32_t)name : 0,
            .st_info = typed ? link_symbol_elf_info(flags) : (uint8_t)((flags & BUSTER_LINK_SYMBOL_BINDING) | (tls ? STT_TLS : STT_NOTYPE)),
            .st_other = flags >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT,
            .st_shndx = SHN_UNDEF,
            .st_value = 0,
            .st_size = typed ? symbol_sizes[symbol] : 0,
        };
        if (name_bytes_with_nul != 0)
        {
            object_copy_name(names + name, name_bytes[symbol_names[symbol]], name_bytes_with_nul);
            name += name_bytes_with_nul;
        }
        entry += 1;
    }
}

static void object_fill_groups(ObjectBuilder* builder, uint8_t* bytes)
{
    const LinkGroups groups = builder->link->groups;
    for (uint32_t g = 1; g < groups.count; g += 1)
    {
        ObjectGroup* group = &builder->groups[g];
        if (group->index != 0)
        {
            uint32_t* words = (uint32_t*)(bytes + builder->headers[group->index].sh_offset);
            words[0] = groups.data[g].flags;
            group->written = 1;
        }
    }
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        const ObjectSection* section = &builder->sections[s];
        if (section->group != 0)
        {
            ObjectGroup* group = &builder->groups[section->group];
            uint32_t* words = (uint32_t*)(bytes + builder->headers[group->index].sh_offset);
            words[group->written++] = section->index;
            if (section->relocation_index != 0)
            {
                words[group->written++] = section->relocation_index;
            }
        }
    }
}

// The ELF header, .note.GNU-stack's nothing, .comment, .shstrtab and the section headers.
static void object_fill_headers(const ObjectBuilder* builder, uint8_t* bytes)
{
    *(Elf64_Ehdr*)bytes = (Elf64_Ehdr){
        .e_ident = {
            ELFMAG0,
            ELFMAG1,
            ELFMAG2,
            ELFMAG3,
            ELFCLASS64,
            ELFDATA2LSB,
            EV_CURRENT,
            builder->retained ? ELFOSABI_GNU : builder->units->unit_abi[builder->unit],
        },
        .e_type = ET_REL,
        .e_machine = EM_X86_64,
        .e_version = EV_CURRENT,
        .e_shoff = builder->headers_offset,
        .e_ehsize = sizeof(Elf64_Ehdr),
        .e_shentsize = sizeof(Elf64_Shdr),
        .e_shnum = builder->header_count < SHN_LORESERVE ? (uint16_t)builder->header_count : 0,
        .e_shstrndx = builder->section_names_index < SHN_LORESERVE ? (uint16_t)builder->section_names_index : SHN_XINDEX,
    };
    uint8_t* comment = bytes + builder->headers[builder->comment_index].sh_offset;
    comment[0] = 0;
    memcpy(comment + 1, BUSTER_OBJECT_COMMENT, sizeof(BUSTER_OBJECT_COMMENT));

    // .shstrtab: a NUL, each section of atoms' name (after ".rela" if it has relocations), then the trailing sections'.
    uint8_t* names = bytes + builder->headers[builder->section_names_index].sh_offset;
    uint64_t name = 1;
    names[0] = 0;
    if (builder->group_count != 0)
    {
        memcpy(names + name, ".group", sizeof(".group"));
        name += sizeof(".group");
    }
    for (uint32_t s = 0; s < builder->section_count; s += 1)
    {
        const ObjectSection* section = &builder->sections[s];
        if (section->relocation_index != 0)
        {
            memcpy(names + name, BUSTER_OBJECT_RELA_PREFIX, BUSTER_OBJECT_RELA_PREFIX_BYTES);
            name += BUSTER_OBJECT_RELA_PREFIX_BYTES;
        }
        const NameId atom_name = builder->units->atom_name[builder->atoms[section->atom_begin]];
        if (section->explicit_section != 0)
        {
            const String8 text = section->explicit_section->name;
            memcpy(names + name, text.pointer, text.length);
            names[name + text.length] = 0;
            name += text.length + 1;
        }
        else if (builder->options.function_sections && section->class == BUSTER_LINK_CLASS_TEXT && atom_name != 0)
        {
            memcpy(names + name, BUSTER_OBJECT_FUNCTION_SECTION_PREFIX, BUSTER_OBJECT_FUNCTION_SECTION_PREFIX_BYTES);
            memcpy(names + name + BUSTER_OBJECT_FUNCTION_SECTION_PREFIX_BYTES, builder->link->names.bytes[atom_name], (uint64_t)builder->link->names.length[atom_name] + 1);
            name += BUSTER_OBJECT_FUNCTION_SECTION_PREFIX_BYTES + (uint64_t)builder->link->names.length[atom_name] + 1;
        }
        else
        {
            const uint64_t bytes_with_nul = (uint64_t)object_class_sections[section->class].name_length + 1;
            memcpy(names + name, object_class_sections[section->class].name, bytes_with_nul);
            name += bytes_with_nul;
        }
    }
    for (uint32_t s = 0; builder->debug != 0 && s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
    {
        if (builder->debug->sections[s].length != 0)
        {
            if (builder->debug_relocation_index[s] != 0)
            {
                memcpy(names + name, BUSTER_OBJECT_RELA_PREFIX, BUSTER_OBJECT_RELA_PREFIX_BYTES);
                name += BUSTER_OBJECT_RELA_PREFIX_BYTES;
            }
            const uint64_t bytes_with_nul = strlen(object_debug_sections[s]) + 1;
            memcpy(names + name, object_debug_sections[s], bytes_with_nul);
            name += bytes_with_nul;
        }
    }
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(object_trailing_sections); i += 1)
    {
        const uint64_t bytes_with_nul = strlen(object_trailing_sections[i]) + 1;
        memcpy(names + name, object_trailing_sections[i], bytes_with_nul);
        name += bytes_with_nul;
    }
    if (builder->extended_index != 0)
    {
        memcpy(names + name, BUSTER_OBJECT_EXTENDED_SECTION, sizeof(BUSTER_OBJECT_EXTENDED_SECTION));
    }
    memcpy(bytes + builder->headers_offset, builder->headers, builder->header_count * sizeof(Elf64_Shdr));
}

static Object object_build(const Link* link, ObjectUnits* units, ObjectSymbols* symbols, uint32_t unit, ObjectOptions options, String8 source_name, Arena* arena)
{
    Object result = { 0 };
    Scratch scratch = scratch_begin(arena);
    ObjectBuilder builder = {
        .link = link,
        .units = units,
        .unit = unit,
        .options = options,
        .source_name = source_name,
        .symbols = symbols,
        .error = OBJECT_ERROR_NONE,
    };
    bool built = unit < units->count && (options.atom_sections == 0 || options.atom_section_count == link->atoms.count) &&
                 (options.temporary_symbols == 0 || options.temporary_symbol_count == link->symbols.count) &&
                 (options.symbol_sizes == 0 || options.symbol_size_count == link->symbols.count) &&
                 (options.declared_symbol_count == 0 || options.declared_symbols != 0);
    for (uint32_t i = 0; built && options.symbol_sizes != 0 && i < options.symbol_size_count; i += 1)
    {
        built = options.symbol_sizes[i] >= link->symbols.size[i];
    }
    for (uint32_t i = 0; built && i < options.declared_symbol_count; i += 1)
    {
        built = options.declared_symbols[i] != 0 && options.declared_symbols[i] < link->symbols.count && link->symbols.atom[options.declared_symbols[i]] == 0;
    }
    if (!built)
    {
        builder.error = OBJECT_ERROR_RANGE;
    }
    else if (options.debug != 0 && options.debug_count != units->count)
    {
        builder.error = OBJECT_ERROR_DEBUG;
        built = false;
    }
    else if (options.debug != 0 && !object_debug_absent(&options.debug[unit]))
    {
        builder.debug = &options.debug[unit];
    }
    if (built)
    {
        // A section per atom at most, and one per class.
        const uint64_t key = (uint64_t)unit * BUSTER_LINK_CLASS_COUNT;
        const uint64_t atom_count = units->atom_begin[key + BUSTER_LINK_CLASS_COUNT] - units->atom_begin[key];
        builder.sections = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ObjectSection, atom_count + BUSTER_LINK_CLASS_COUNT);
        built = builder.sections != 0;
        builder.error = built ? OBJECT_ERROR_NONE : OBJECT_ERROR_FULL;
    }
    built = built && object_count_sections(&builder, scratch.arena);
    built = built && object_count_groups(&builder, scratch.arena);
    built = built && object_count_symbols(&builder, scratch.arena);
    built = built && object_count_debug(&builder);
    built = built && object_place(&builder, scratch.arena);
    uint8_t* bytes = built ? arena_push(arena, builder.size, 64) : 0;
    if (built && bytes == 0)
    {
        builder.error = OBJECT_ERROR_FULL;
        built = false;
    }
    if (built)
    {
        // The gaps between the ranges are zero; then every range is filled once.
        uint64_t end = sizeof(Elf64_Ehdr);
        for (uint64_t i = 1; i < builder.header_count; i += 1)
        {
            const Elf64_Shdr* header = &builder.headers[i];
            if (header->sh_type != SHT_NOBITS)
            {
                memset(bytes + end, 0, header->sh_offset - end);
                end = header->sh_offset + header->sh_size;
            }
        }
        memset(bytes + end, 0, builder.headers_offset - end);
        object_fill_groups(&builder, bytes);
        object_fill_sections(&builder, bytes);
        object_fill_relocations(&builder, bytes);
        if (builder.debug != 0)
        {
            object_fill_debug(&builder, bytes);
        }
        object_fill_symbols(&builder, bytes);
        object_fill_headers(&builder, bytes);
        uint64_t debug_relocations = 0;
        for (uint32_t s = 0; s < BUSTER_OBJECT_DEBUG_SECTIONS; s += 1)
        {
            debug_relocations += builder.debug_relocations[s];
        }
        result = (Object){
            .bytes = bytes,
            .size = builder.size,
            .section_count = builder.header_count,
            .symbol_count = builder.symbol_count,
            .relocation_count = builder.fixup_count + debug_relocations,
        };
    }
    result.error = builder.error;
    scratch_end(scratch);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Writing

// The new file beside one with other links, in the same directory: mkstemp's template, under NAME_MAX whatever the
// destination's name is.
#define BUSTER_OBJECT_TEMPORARY_NAME ".buster-object-XXXXXX"

// One open, with O_CREAT but never O_TRUNC, which on btrfs costs as much as writing again; then by what fstat finds
// (docs/object-writer-and-linker.md, "The object writer (-c)"):
//   - a regular file with one link, or the empty one open just made, is written in place, and truncated only if it was
//     longer: in place is 1.6 to 2.2 times as fast as a new file on the 9700X, and ftruncate to the same size isn't free
//     either (a transaction on btrfs, about 1 µs), so a rebuild's object, which keeps its size or grows, skips it;
//   - a regular file with other links gets a new file beside it, with its mode, renamed over it, so that the other links
//     keep the old contents;
//   - anything else is written as it is, in order: write rather than pwrite, which a pipe or a terminal refuses.
// One write: an object is one buffer, and pwrite or write returns early only for more than 2 GB, on an error, or into a
// pipe, which the loop handles.
static ObjectError object_write_file(const char* path, const uint8_t* bytes, uint64_t size)
{
    ObjectError result = OBJECT_ERROR_NONE;
    char temporary[PATH_MAX];
    bool replace = false;
    bool truncate = false;
    bool sequential = false;
    struct stat stats;
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
    if (fd == -1 || fstat(fd, &stats) != 0)
    {
        result = OBJECT_ERROR_FILE;
    }
    else if (S_ISREG(stats.st_mode) && stats.st_nlink > 1)
    {
        close(fd);
        const char* slash = strrchr(path, '/');
        const int directory_bytes = slash != 0 ? (int)(slash - path) + 1 : 0;
        const int length = snprintf(temporary, sizeof(temporary), "%.*s%s", directory_bytes, path, BUSTER_OBJECT_TEMPORARY_NAME);
        replace = length > 0 && length < (int)sizeof(temporary);
        fd = replace ? mkstemp(temporary) : -1;
        if (fd == -1 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || fchmod(fd, stats.st_mode & 07777) != 0)
        {
            result = OBJECT_ERROR_FILE;
        }
    }
    else
    {
        truncate = S_ISREG(stats.st_mode) && (uint64_t)stats.st_size > size;
        sequential = !S_ISREG(stats.st_mode);
    }
    uint64_t written = 0;
    while (result == OBJECT_ERROR_NONE && written < size)
    {
        const ssize_t count = sequential ? write(fd, bytes + written, size - written) : pwrite(fd, bytes + written, size - written, (off_t)written);
        if (count > 0)
        {
            written += (uint64_t)count;
        }
        else if (count == 0 || errno != EINTR)
        {
            result = OBJECT_ERROR_FILE;
        }
    }
    if (result == OBJECT_ERROR_NONE && truncate && ftruncate(fd, (off_t)size) != 0)
    {
        result = OBJECT_ERROR_FILE;
    }
    // A failed close loses nothing written to a local file, but report it: on NFS it is where errors show.
    if (fd != -1 && close(fd) != 0 && result == OBJECT_ERROR_NONE)
    {
        result = OBJECT_ERROR_FILE;
    }
    if (replace && fd != -1)
    {
        if (result != OBJECT_ERROR_NONE || rename(temporary, path) != 0)
        {
            const int error = errno;
            unlink(temporary);
            errno = error;
            result = OBJECT_ERROR_FILE;
        }
    }
    return result;
}

static bool object_write_units(const Link* link, ObjectUnits* units, ObjectOptions options, const char* const* paths, const String8* source_names, ObjectError* errors)
{
    Scratch scratch = scratch_begin(0);
    uint32_t* order = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)BUSTER_LANE_PARTS_PER_LANE * lane_count());
    ObjectSymbols symbols;
    const bool ready = order != 0 && object_map_symbols(&symbols, link, scratch.arena);
    // Every lane needs its order to take parts, and its symbols, so a lane without them makes all of them give up,
    // together: each lane hears every lane's (and makes every broadcast, which waits for all of them).
    bool result = true;
    for (uint32_t lane = 0; lane < lane_count(); lane += 1)
    {
        result = lane_broadcast(ready ? 0 : 1, lane) == 0 && result;
    }
    if (result)
    {
        const uint64_t parts = lane_parts_by_cost(units->cost_prefix, units->count, units->part_boundaries, order);
        for (uint64_t taken = lane_take(parts); taken < parts; taken = lane_take(parts))
        {
            const uint32_t part = order[taken];
            for (uint64_t unit = units->part_boundaries[part]; unit < units->part_boundaries[part + 1]; unit += 1)
            {
                const uint64_t length = scratch.arena->length;
                const Object object = object_build(link, units, &symbols, (uint32_t)unit, options, source_names[unit], scratch.arena);
                errors[unit] = object.error == OBJECT_ERROR_NONE ? object_write_file(paths[unit], object.bytes, object.size) : object.error;
                arena_pop_to(scratch.arena, length);
            }
        }
        lane_sync();
        for (uint64_t unit = 0; unit < units->count; unit += 1)
        {
            result = result && errors[unit] == OBJECT_ERROR_NONE;
        }
    }
    else
    {
        // No object is written: every unit's error says so, each lane writing a range of them before any lane returns.
        const Range64 range = lane_range(units->count);
        for (uint64_t unit = range.begin; unit < range.end; unit += 1)
        {
            errors[unit] = OBJECT_ERROR_FULL;
        }
        lane_sync();
    }
    scratch_end(scratch);
    return result;
}
