// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -g tests, part of `build/compiler test-tape` (#3743): c_tape_test.c includes this file and runs them.
//
//   same     every program of the run tests compiled with -g too: without its debug sections the object is the plain
//            one (the same sections with the same bytes, the same relocations, the same symbols in the same order),
//            its bytes don't depend on the front's windows, and it runs to the frozen result.
//   read     each such object's debug sections read by the reader here, which takes nothing on trust: every
//            abbreviation, form and attribute is one it knows, every reference is to a type's entry, the entries nest
//            and end with the unit, each function's range is its symbol's, each block's is inside the entry's around
//            it, a member is inside its record, a record's other children are the types without a tag that the
//            members before them name, a name is written on the line it is said to be declared on; the line
//            program lists a file once, its addresses only rise, each function has a row at its start and a row
//            where its body starts, each row's line has a token, and the sequence ends where .text does.
//   probes   programs that call back into the test from lines they mark. The test is then a debugger stopped there:
//            from the return address and the frame pointer alone it finds the line (which must be the calling one),
//            the function, the blocks around the address and the objects they declare, reads each object from the
//            frame or from its address as its type says, and walks out through the callers. What it reads is a text
//            that is frozen with the program (c_tape_debug_test_cases.inc); one program's text has the unit's
//            typedefs, records and enums as well, each record with what its entry holds.
//
// With --cross-check, llvm-dwarfdump --verify reads every object too and must find no error and nothing to warn of.

#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

// ---------------------------------------------------------------------------------------------------------------------
// An object file's sections and symbols.

typedef struct TapeDebugElf TapeDebugElf;
struct TapeDebugElf
{
    const uint8_t* bytes;
    uint64_t size;
    uint32_t section_count;
    uint32_t symtab;           // the symbol table's section, and how many symbols it has
    uint32_t symbol_count;
    const char* names;         // the section names' table, and the symbols' names'
    uint64_t names_size;
    const char* strings;
    uint64_t strings_size;
    Elf64_Shdr sections[BUSTER_TAPE_TEST_SECTIONS];
};

// The object's headers, checked once: every section's bytes are in the file, and both name tables end with a NUL.
static bool tape_debug_elf(const uint8_t* object, uint64_t size, TapeDebugElf* elf)
{
    memset(elf, 0, sizeof(*elf));
    Elf64_Ehdr header;
    bool ok = size >= sizeof(header);
    if (ok)
    {
        memcpy(&header, object, sizeof(header));
        ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_type == ET_REL && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shnum != 0 && header.e_shnum <= BUSTER_TAPE_TEST_SECTIONS &&
             header.e_shoff <= size && (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= size - header.e_shoff && header.e_shstrndx < header.e_shnum;
    }
    if (ok)
    {
        elf->bytes = object;
        elf->size = size;
        elf->section_count = header.e_shnum;
        memcpy(elf->sections, object + header.e_shoff, (size_t)header.e_shnum * sizeof(Elf64_Shdr));
        for (uint32_t i = 1; i < elf->section_count && ok; i += 1)
        {
            const Elf64_Shdr* const section = &elf->sections[i];
            ok = section->sh_type == SHT_NOBITS || (section->sh_offset <= size && section->sh_size <= size - section->sh_offset);
            if (section->sh_type == SHT_SYMTAB)
            {
                elf->symtab = i;
            }
        }
    }
    if (ok)
    {
        const Elf64_Shdr* const names = &elf->sections[header.e_shstrndx];
        elf->names = (const char*)object + names->sh_offset;
        elf->names_size = names->sh_size;
        ok = names->sh_type == SHT_STRTAB && names->sh_size != 0 && elf->names[names->sh_size - 1u] == '\0' && elf->symtab != 0 && elf->sections[elf->symtab].sh_entsize == sizeof(Elf64_Sym) &&
             elf->sections[elf->symtab].sh_link < elf->section_count;
    }
    if (ok)
    {
        const Elf64_Shdr* const strings = &elf->sections[elf->sections[elf->symtab].sh_link];
        elf->strings = (const char*)object + strings->sh_offset;
        elf->strings_size = strings->sh_size;
        elf->symbol_count = (uint32_t)(elf->sections[elf->symtab].sh_size / sizeof(Elf64_Sym));
        ok = strings->sh_type == SHT_STRTAB && strings->sh_size != 0 && elf->strings[strings->sh_size - 1u] == '\0';
        for (uint32_t i = 1; i < elf->section_count && ok; i += 1)
        {
            ok = elf->sections[i].sh_name < elf->names_size;
        }
    }
    return ok;
}

static const char* tape_debug_section_name(const TapeDebugElf* elf, uint32_t index)
{
    return index < elf->section_count ? elf->names + elf->sections[index].sh_name : "";
}

// The section of that name, or 0.
static uint32_t tape_debug_section(const TapeDebugElf* elf, const char* name)
{
    uint32_t found = 0;
    for (uint32_t i = 1; i < elf->section_count && found == 0; i += 1)
    {
        found = strcmp(tape_debug_section_name(elf, i), name) == 0 ? i : 0u;
    }
    return found;
}

static Elf64_Sym tape_debug_symbol(const TapeDebugElf* elf, uint32_t index)
{
    Elf64_Sym symbol;
    memset(&symbol, 0, sizeof(symbol));
    if (index < elf->symbol_count)
    {
        memcpy(&symbol, elf->bytes + elf->sections[elf->symtab].sh_offset + (uint64_t)index * sizeof(Elf64_Sym), sizeof(symbol));
    }
    return symbol;
}

static const char* tape_debug_symbol_name(const TapeDebugElf* elf, const Elf64_Sym* symbol)
{
    return symbol->st_name < elf->strings_size ? elf->strings + symbol->st_name : "";
}

// Whether a symbol of one object is the same thing as a symbol of the other: its name, value, size, kind, and the
// section it is in by that section's name.
static bool tape_debug_symbols_same(const TapeDebugElf* a, const Elf64_Sym* x, const TapeDebugElf* b, const Elf64_Sym* y)
{
    const bool special = x->st_shndx == SHN_UNDEF || x->st_shndx >= SHN_LORESERVE;
    const bool sections = special ? x->st_shndx == y->st_shndx : y->st_shndx != SHN_UNDEF && y->st_shndx < SHN_LORESERVE && strcmp(tape_debug_section_name(a, x->st_shndx), tape_debug_section_name(b, y->st_shndx)) == 0;
    return sections && x->st_value == y->st_value && x->st_size == y->st_size && x->st_info == y->st_info && x->st_other == y->st_other && strcmp(tape_debug_symbol_name(a, x), tape_debug_symbol_name(b, y)) == 0;
}

// Whether the -g object is the plain one with debug sections added: every section of the plain one is there under
// its name with the same bytes (a relocation by what it names; the names' tables, which hold the new sections'
// names, by what they are used for), every symbol of the plain one in its order, and nothing else but sections
// whose name says they are debug information's and their own symbols.
static bool tape_debug_same(const uint8_t* plain_bytes, uint64_t plain_size, const uint8_t* debug_bytes, uint64_t debug_size, const char** why)
{
    TapeDebugElf plain;
    TapeDebugElf debug;
    bool ok = tape_debug_elf(plain_bytes, plain_size, &plain) && tape_debug_elf(debug_bytes, debug_size, &debug);
    *why = ok ? NULL : "an object's headers can't be read";
    for (uint32_t i = 1; i < plain.section_count && ok; i += 1)
    {
        const Elf64_Shdr* const section = &plain.sections[i];
        const char* const name = tape_debug_section_name(&plain, i);
        const uint32_t other_index = tape_debug_section(&debug, name);
        const Elf64_Shdr* const other = &debug.sections[other_index];
        const bool tables = section->sh_type == SHT_SYMTAB || section->sh_type == SHT_STRTAB;
        ok = other_index != 0 && section->sh_type == other->sh_type && section->sh_flags == other->sh_flags && section->sh_addralign == other->sh_addralign && section->sh_entsize == other->sh_entsize &&
             (tables || section->sh_size == other->sh_size);
        if (ok && section->sh_type == SHT_RELA)
        {
            ok = strcmp(tape_debug_section_name(&plain, section->sh_info), tape_debug_section_name(&debug, other->sh_info)) == 0;
            for (uint64_t r = 0; r < section->sh_size / sizeof(Elf64_Rela) && ok; r += 1)
            {
                Elf64_Rela x;
                Elf64_Rela y;
                memcpy(&x, plain_bytes + section->sh_offset + r * sizeof(Elf64_Rela), sizeof(x));
                memcpy(&y, debug_bytes + other->sh_offset + r * sizeof(Elf64_Rela), sizeof(y));
                const Elf64_Sym named = tape_debug_symbol(&plain, (uint32_t)ELF64_R_SYM(x.r_info));
                const Elf64_Sym other_named = tape_debug_symbol(&debug, (uint32_t)ELF64_R_SYM(y.r_info));
                ok = x.r_offset == y.r_offset && x.r_addend == y.r_addend && ELF64_R_TYPE(x.r_info) == ELF64_R_TYPE(y.r_info) && ELF64_R_SYM(x.r_info) < plain.symbol_count &&
                     ELF64_R_SYM(y.r_info) < debug.symbol_count && tape_debug_symbols_same(&plain, &named, &debug, &other_named);
            }
        }
        else if (ok && !tables && section->sh_type != SHT_NOBITS)
        {
            ok = memcmp(plain_bytes + section->sh_offset, debug_bytes + other->sh_offset, (size_t)section->sh_size) == 0;
        }
        if (!ok && *why == NULL)
        {
            *why = "a section of the plain object is not in the -g object as it is there";
        }
    }
    // The symbols: the plain object's, in order; the others are the debug sections' own.
    uint32_t next = 1;
    for (uint32_t i = 1; i < plain.symbol_count && ok; i += 1)
    {
        const Elf64_Sym symbol = tape_debug_symbol(&plain, i);
        bool found = false;
        while (next < debug.symbol_count && !found && ok)
        {
            const Elf64_Sym other = tape_debug_symbol(&debug, next);
            found = tape_debug_symbols_same(&plain, &symbol, &debug, &other);
            ok = found || (ELF64_ST_TYPE(other.st_info) == STT_SECTION && strncmp(tape_debug_section_name(&debug, other.st_shndx), ".debug_", 7) == 0);
            next += 1;
        }
        ok = ok && found;
        if (!ok && *why == NULL)
        {
            *why = "a symbol of the plain object is not in the -g object, or not in its order";
        }
    }
    uint32_t added = 0;
    for (uint32_t i = 1; i < debug.section_count && ok; i += 1)
    {
        const char* const name = tape_debug_section_name(&debug, i);
        if (tape_debug_section(&plain, name) == 0)
        {
            ok = strncmp(name, ".debug_", 7) == 0 || strncmp(name, ".rela.debug_", 12) == 0;
            added += 1;
        }
    }
    ok = ok && added != 0;
    if (!ok && *why == NULL)
    {
        *why = "the -g object has a section that isn't debug information's, or none that is";
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// The reader: the debug sections of an object that is loaded, with their relocations applied for where it is.

typedef struct TapeDebugCursor TapeDebugCursor;
struct TapeDebugCursor
{
    const uint8_t* at;
    const uint8_t* end;
    bool bad;                  // something was read past the end
};

static uint64_t tape_debug_fixed(TapeDebugCursor* cursor, uint32_t bytes)
{
    uint64_t value = 0;
    if ((uint64_t)(cursor->end - cursor->at) < bytes)
    {
        cursor->bad = true;
        cursor->at = cursor->end;
    }
    else
    {
        memcpy(&value, cursor->at, bytes);
        cursor->at += bytes;
    }
    return value;
}

static uint64_t tape_debug_uleb(TapeDebugCursor* cursor)
{
    uint64_t value = 0;
    uint32_t shift = 0;
    bool more = true;
    while (more)
    {
        if (cursor->at >= cursor->end || shift > 63)
        {
            cursor->bad = true;
            more = false;
        }
        else
        {
            const uint8_t byte = *cursor->at;
            cursor->at += 1;
            value |= (uint64_t)(byte & 0x7fu) << shift;
            shift += 7;
            more = (byte & 0x80u) != 0;
        }
    }
    return value;
}

static int64_t tape_debug_sleb(TapeDebugCursor* cursor)
{
    uint64_t value = 0;
    uint32_t shift = 0;
    uint8_t byte = 0;
    bool more = true;
    while (more)
    {
        if (cursor->at >= cursor->end || shift > 63)
        {
            cursor->bad = true;
            more = false;
        }
        else
        {
            byte = *cursor->at;
            cursor->at += 1;
            value |= (uint64_t)(byte & 0x7fu) << shift;
            shift += 7;
            more = (byte & 0x80u) != 0;
        }
    }
    if (shift < 64 && (byte & 0x40u) != 0)
    {
        value |= ~UINT64_C(0) << shift;
    }
    return (int64_t)value;
}

// A string with its NUL inside the section, or "" and the cursor bad.
static const char* tape_debug_text(TapeDebugCursor* cursor)
{
    const char* text = "";
    const uint8_t* const end = (const uint8_t*)memchr(cursor->at, 0, (size_t)(cursor->end - cursor->at));
    if (end == NULL)
    {
        cursor->bad = true;
        cursor->at = cursor->end;
    }
    else
    {
        text = (const char*)cursor->at;
        cursor->at = end + 1;
    }
    return text;
}

#define BUSTER_TAPE_DEBUG_ABBREVS 96u
#define BUSTER_TAPE_DEBUG_FIELDS 12u
#define BUSTER_TAPE_DEBUG_FILES 64u
#define BUSTER_TAPE_DEBUG_DEPTH 64u

// The tags the path writes (DWARF 5, table 7.3).
enum
{
    TAPE_DEBUG_ARRAY = 0x01,
    TAPE_DEBUG_ENUMERATION = 0x04,
    TAPE_DEBUG_PARAMETER = 0x05,
    TAPE_DEBUG_LABEL = 0x0a,
    TAPE_DEBUG_BLOCK = 0x0b,
    TAPE_DEBUG_MEMBER = 0x0d,
    TAPE_DEBUG_POINTER = 0x0f,
    TAPE_DEBUG_UNIT = 0x11,
    TAPE_DEBUG_STRUCTURE = 0x13,
    TAPE_DEBUG_SUBROUTINE = 0x15,
    TAPE_DEBUG_TYPEDEF = 0x16,
    TAPE_DEBUG_UNION = 0x17,
    TAPE_DEBUG_REST = 0x18,
    TAPE_DEBUG_SUBRANGE = 0x21,
    TAPE_DEBUG_BASE = 0x24,
    TAPE_DEBUG_CONST = 0x26,
    TAPE_DEBUG_ENUMERATOR = 0x28,
    TAPE_DEBUG_FUNCTION = 0x2e,
    TAPE_DEBUG_VARIABLE = 0x34,
    TAPE_DEBUG_VOLATILE = 0x35,
    TAPE_DEBUG_RESTRICT = 0x37,
    TAPE_DEBUG_UNSPECIFIED = 0x3b
};

typedef struct TapeDebugAbbrev TapeDebugAbbrev;
struct TapeDebugAbbrev
{
    uint32_t tag;              // 0: the section has no such code
    bool children;
    uint32_t count;
    uint32_t attributes[BUSTER_TAPE_DEBUG_FIELDS];
    uint32_t forms[BUSTER_TAPE_DEBUG_FIELDS];
};

typedef struct TapeDebugEntry TapeDebugEntry;
struct TapeDebugEntry
{
    uint32_t offset;           // in .debug_info
    uint32_t parent;           // the entry it is a child of (the unit's entry is its own)
    uint32_t after;            // the entry after its last descendant
    uint32_t tag;
    const char* name;          // or NULL
    uint32_t type;             // the offset of the entry that is its type, or 0
    uint32_t file;
    uint32_t line;
    uint64_t low;              // an address, where has_low
    uint64_t high;             // the length from it
    uint64_t size;             // byte_size
    uint64_t at;               // a member's offset in its record, in bytes, or in bits for a bit-field
    uint64_t bits;             // a bit-field's width, or 0
    int64_t value;             // an enumerator's value, a subrange's count
    const uint8_t* location;
    uint32_t location_size;
    uint8_t encoding;
    bool has_low;
    bool has_value;
    bool external;
    bool declaration;
    bool vector;
    bool declared;             // it says what line it is declared on
};

typedef struct TapeDebugRow TapeDebugRow;
struct TapeDebugRow
{
    uint64_t address;
    uint32_t line;
    uint32_t file;
    bool body;                 // prologue_end: a function's first row after its prologue
};

typedef struct TapeDebugInfo TapeDebugInfo;
struct TapeDebugInfo
{
    uint8_t* info;             // copies, relocated
    uint64_t info_size;
    uint8_t* line;
    uint64_t line_size;
    uint8_t* addresses;
    uint64_t addresses_size;
    const uint8_t* abbrev;
    uint64_t abbrev_size;
    TapeDebugAbbrev abbrevs[BUSTER_TAPE_DEBUG_ABBREVS];
    TapeDebugEntry* entries;
    uint32_t entry_count;
    uint32_t entry_capacity;
    TapeDebugRow* rows;
    uint32_t row_count;
    uint32_t row_capacity;
    const char* files[BUSTER_TAPE_DEBUG_FILES];
    uint32_t file_count;
    uint64_t text;             // where the loaded program's .text is, and its size
    uint64_t text_size;
    uint64_t sequence_end;     // where the line program's sequence ends
    uint64_t image;            // the loaded program
    uint64_t image_size;
    const char* why;           // the first thing that was not as it must be
};

static bool tape_debug_fail(TapeDebugInfo* info, const char* why)
{
    if (info->why == NULL)
    {
        info->why = why;
    }
    return false;
}

static void tape_debug_release(TapeDebugInfo* info)
{
    free(info->info);
    free(info->line);
    free(info->addresses);
    free(info->entries);
    free(info->rows);
    memset(info, 0, sizeof(*info));
}

// A section's bytes copied, with its relocations applied: a symbol of a loaded section is where the program has it,
// a debug section's own is the offset in that section.
static uint8_t* tape_debug_relocated(TapeDebugInfo* info, const TapeDebugElf* elf, const TapeTestProgram* program, const char* name, uint64_t* size)
{
    const uint32_t index = tape_debug_section(elf, name);
    uint8_t* bytes = NULL;
    *size = 0;
    if (index == 0)
    {
        (void)tape_debug_fail(info, "the object has not all of the debug sections");
    }
    else
    {
        const Elf64_Shdr* const section = &elf->sections[index];
        bytes = (uint8_t*)malloc((size_t)section->sh_size + 16u);
        if (bytes != NULL)
        {
            memcpy(bytes, elf->bytes + section->sh_offset, (size_t)section->sh_size);
            memset(bytes + section->sh_size, 0, 16);
            *size = section->sh_size;
        }
        for (uint32_t i = 1; i < elf->section_count && bytes != NULL; i += 1)
        {
            const Elf64_Shdr* const relocations = &elf->sections[i];
            const uint64_t count = relocations->sh_type == SHT_RELA && relocations->sh_info == index ? relocations->sh_size / sizeof(Elf64_Rela) : 0;
            for (uint64_t r = 0; r < count; r += 1)
            {
                Elf64_Rela rela;
                memcpy(&rela, elf->bytes + relocations->sh_offset + r * sizeof(Elf64_Rela), sizeof(rela));
                const Elf64_Sym symbol = tape_debug_symbol(elf, (uint32_t)ELF64_R_SYM(rela.r_info));
                const bool placed = symbol.st_shndx != SHN_UNDEF && symbol.st_shndx < elf->section_count;
                const bool loaded = placed && (elf->sections[symbol.st_shndx].sh_flags & SHF_ALLOC) != 0;
                const uint64_t value = (loaded ? (uint64_t)(uintptr_t)program->base + program->address[symbol.st_shndx] : 0u) + symbol.st_value + (uint64_t)rela.r_addend;
                const uint32_t type = (uint32_t)ELF64_R_TYPE(rela.r_info);
                const uint32_t width = type == R_X86_64_32 ? 4u : 8u;
                if (!placed || ELF64_R_SYM(rela.r_info) >= elf->symbol_count || (type != R_X86_64_32 && type != R_X86_64_64 && type != R_X86_64_DTPOFF64) || rela.r_offset > section->sh_size ||
                    section->sh_size - rela.r_offset < width || (type == R_X86_64_32 && value > UINT32_MAX))
                {
                    (void)tape_debug_fail(info, "a debug section's relocation is not one the reader applies");
                }
                else
                {
                    memcpy(bytes + rela.r_offset, &value, width);
                }
            }
        }
    }
    return bytes;
}

static bool tape_debug_read_abbrevs(TapeDebugInfo* info)
{
    TapeDebugCursor cursor = { .at = info->abbrev, .end = info->abbrev + info->abbrev_size };
    bool ok = true;
    bool more = true;
    while (ok && more)
    {
        const uint64_t code = tape_debug_uleb(&cursor);
        if (code == 0)
        {
            more = false;
        }
        else
        {
            TapeDebugAbbrev* const abbrev = code < BUSTER_TAPE_DEBUG_ABBREVS ? &info->abbrevs[code] : NULL;
            ok = abbrev != NULL && abbrev->tag == 0;
            const uint64_t tag = tape_debug_uleb(&cursor);
            const uint64_t children = tape_debug_fixed(&cursor, 1);
            bool fields = ok;
            while (fields && ok)
            {
                const uint64_t attribute = tape_debug_uleb(&cursor);
                const uint64_t form = tape_debug_uleb(&cursor);
                if (attribute == 0 && form == 0)
                {
                    fields = false;
                }
                else
                {
                    ok = !cursor.bad && abbrev->count < BUSTER_TAPE_DEBUG_FIELDS && attribute != 0 && form != 0;
                    if (ok)
                    {
                        abbrev->attributes[abbrev->count] = (uint32_t)attribute;
                        abbrev->forms[abbrev->count] = (uint32_t)form;
                        abbrev->count += 1;
                    }
                }
            }
            ok = ok && !cursor.bad && tag != 0 && children <= 1;
            if (ok)
            {
                abbrev->tag = (uint32_t)tag;
                abbrev->children = children != 0;
            }
        }
    }
    ok = ok && !cursor.bad && cursor.at == cursor.end;
    return ok || tape_debug_fail(info, ".debug_abbrev is not a table of abbreviations the reader takes");
}

// One entry's attributes, read by their forms.
static bool tape_debug_read_fields(TapeDebugInfo* info, TapeDebugCursor* cursor, const TapeDebugAbbrev* abbrev, TapeDebugEntry* entry)
{
    bool ok = true;
    for (uint32_t f = 0; f < abbrev->count && ok; f += 1)
    {
        uint64_t number = 0;
        const char* text = NULL;
        const uint8_t* block = NULL;
        switch (abbrev->forms[f])
        {
            case 0x08: text = tape_debug_text(cursor); break;
            case 0x0b: number = tape_debug_fixed(cursor, 1); break;
            case 0x05: number = tape_debug_fixed(cursor, 2); break;
            case 0x06: number = tape_debug_fixed(cursor, 4); break;
            case 0x0f: number = tape_debug_uleb(cursor); break;
            case 0x0d: number = (uint64_t)tape_debug_sleb(cursor); break;
            case 0x13: number = tape_debug_fixed(cursor, 4); break;
            case 0x17: number = tape_debug_fixed(cursor, 4); break;
            case 0x0c: number = tape_debug_fixed(cursor, 1); break;
            case 0x19: number = 1; break;
            case 0x1b: number = tape_debug_uleb(cursor); break;
            case 0x18:
            {
                number = tape_debug_uleb(cursor);
                block = cursor->at;
                if ((uint64_t)(cursor->end - cursor->at) < number)
                {
                    cursor->bad = true;
                }
                else
                {
                    cursor->at += number;
                }
                break;
            }
            default: ok = tape_debug_fail(info, "an entry has a form the reader doesn't know"); break;
        }
        ok = ok && !cursor->bad;
        // Each attribute in the one form the path writes it in.
        const uint32_t form = abbrev->forms[f];
        switch (ok ? abbrev->attributes[f] : 0u)
        {
            case 0: break;
            case 0x03: entry->name = text; ok = form == 0x08; break;
            case 0x49: entry->type = (uint32_t)number; ok = form == 0x13 && number != 0; break;
            case 0x3a: entry->file = (uint32_t)number; ok = form == 0x0f; break;
            case 0x3b: entry->line = (uint32_t)number; entry->declared = true; ok = form == 0x0f; break;
            case 0x11: entry->low = number; entry->has_low = true; ok = form == 0x1b; break;
            case 0x12: entry->high = number; ok = form == 0x06; break;
            case 0x0b: entry->size = number; ok = form == 0x0b || form == 0x0f; break;
            case 0x3e: entry->encoding = (uint8_t)number; ok = form == 0x0b; break;
            case 0x38: entry->at = number; ok = form == 0x0f; break;
            case 0x6b: entry->at = number; ok = form == 0x0f; break;
            case 0x0d: entry->bits = number; ok = form == 0x0f && number != 0; break;
            case 0x1c: entry->value = (int64_t)number; entry->has_value = true; ok = form == 0x0d || form == 0x0f; break;
            case 0x37: entry->value = (int64_t)number; entry->has_value = true; ok = form == 0x0f; break;
            case 0x02: entry->location = block; entry->location_size = (uint32_t)number; ok = form == 0x18 && number != 0; break;
            // The frame's base is rbp.
            case 0x40: ok = form == 0x18 && number == 1 && block[0] == 0x56; break;
            case 0x3f: entry->external = number != 0; ok = form == 0x0c && number <= 1; break;
            case 0x27: ok = form == 0x0c && number <= 1; break;
            case 0x3c: entry->declaration = true; ok = form == 0x19; break;
            case 0x2107: entry->vector = true; ok = form == 0x19; break;
            // The unit's own: the producer, C11, the name, the directory, the line program at its section's start, the
            // addresses after their table's header.
            case 0x25: ok = form == 0x08 && strcmp(text, "buster") == 0; break;
            case 0x13: ok = form == 0x05 && number == 0x1d; break;
            case 0x1b: ok = form == 0x08 && text[0] == '/'; break;
            case 0x10: ok = form == 0x17 && number == 0; break;
            case 0x73: ok = form == 0x17 && number == 8; break;
            default: ok = false; break;
        }
        if (!ok)
        {
            (void)tape_debug_fail(info, "an entry has an attribute the reader doesn't know, or one in a form or with a value the path doesn't write");
        }
    }
    return ok;
}

static bool tape_debug_read_entries(TapeDebugInfo* info)
{
    TapeDebugCursor cursor = { .at = info->info, .end = info->info + info->info_size };
    const uint64_t length = tape_debug_fixed(&cursor, 4);
    const uint64_t version = tape_debug_fixed(&cursor, 2);
    const uint64_t kind = tape_debug_fixed(&cursor, 1);
    const uint64_t address_size = tape_debug_fixed(&cursor, 1);
    const uint64_t abbreviations = tape_debug_fixed(&cursor, 4);
    bool ok = !cursor.bad && length == info->info_size - 4u && version == 5 && kind == 1 && address_size == 8 && abbreviations == 0;
    if (!ok)
    {
        (void)tape_debug_fail(info, ".debug_info's header is not one unit's, of DWARF 5, as long as the section");
    }
    uint32_t parents[BUSTER_TAPE_DEBUG_DEPTH];
    uint32_t depth = 0;
    bool ended = false;
    while (ok && cursor.at < cursor.end)
    {
        const uint32_t offset = (uint32_t)(cursor.at - info->info);
        const uint64_t code = tape_debug_uleb(&cursor);
        if (ended)
        {
            ok = tape_debug_fail(info, "an entry after the unit's last");
        }
        else if (code == 0)
        {
            ok = depth != 0 || tape_debug_fail(info, "an end of children where no entry has any");
            if (ok)
            {
                // (An entry that says it has children has some.)
                const uint32_t parent = parents[depth - 1u];
                ok = info->entry_count != parent + 1u || tape_debug_fail(info, "an entry says it has children and has none");
                info->entries[parent].after = info->entry_count;
                depth -= 1;
                ended = depth == 0;
            }
        }
        else
        {
            const TapeDebugAbbrev* const abbrev = code < BUSTER_TAPE_DEBUG_ABBREVS && info->abbrevs[code].tag != 0 ? &info->abbrevs[code] : NULL;
            if (info->entry_count == info->entry_capacity)
            {
                const uint32_t capacity = info->entry_capacity != 0 ? info->entry_capacity * 2u : 256u;
                TapeDebugEntry* const entries = (TapeDebugEntry*)realloc(info->entries, (size_t)capacity * sizeof(TapeDebugEntry));
                if (entries != NULL)
                {
                    info->entries = entries;
                    info->entry_capacity = capacity;
                }
            }
            ok = (abbrev != NULL && info->entry_count < info->entry_capacity && (depth != 0 || info->entry_count == 0)) || tape_debug_fail(info, "an entry's code has no abbreviation, or it is outside the unit's entry");
            if (ok)
            {
                const uint32_t index = info->entry_count;
                TapeDebugEntry* const entry = &info->entries[index];
                memset(entry, 0, sizeof(*entry));
                entry->offset = offset;
                entry->tag = abbrev->tag;
                entry->parent = depth != 0 ? parents[depth - 1u] : 0u;
                entry->after = index + 1u;
                info->entry_count = index + 1u;
                ok = tape_debug_read_fields(info, &cursor, abbrev, entry);
                if (ok && abbrev->children)
                {
                    ok = depth < BUSTER_TAPE_DEBUG_DEPTH || tape_debug_fail(info, "entries nested deeper than the reader follows");
                    parents[depth < BUSTER_TAPE_DEBUG_DEPTH ? depth : 0u] = index;
                    depth += ok ? 1u : 0u;
                }
                else
                {
                    ended = ok && depth == 0;
                }
            }
        }
    }
    ok = ok && ((!cursor.bad && depth == 0 && info->entry_count != 0 && info->entries[0].tag == TAPE_DEBUG_UNIT) || tape_debug_fail(info, "the unit's entries don't end where its children do"));
    // An address is an index into the table: the address itself from here on.
    const uint64_t address_count = info->addresses_size >= 8u ? (info->addresses_size - 8u) / 8u : 0u;
    for (uint32_t i = 0; i < info->entry_count && ok; i += 1)
    {
        TapeDebugEntry* const entry = &info->entries[i];
        if (entry->has_low)
        {
            ok = entry->low < address_count || tape_debug_fail(info, "an address's index is past the table");
            if (ok)
            {
                memcpy(&entry->low, info->addresses + 8u + entry->low * 8u, 8);
            }
        }
    }
    return ok;
}

static bool tape_debug_row_add(TapeDebugInfo* info, uint64_t address, uint64_t file, uint64_t line, bool body)
{
    if (info->row_count == info->row_capacity)
    {
        const uint32_t capacity = info->row_capacity != 0 ? info->row_capacity * 2u : 256u;
        TapeDebugRow* const rows = (TapeDebugRow*)realloc(info->rows, (size_t)capacity * sizeof(TapeDebugRow));
        if (rows != NULL)
        {
            info->rows = rows;
            info->row_capacity = capacity;
        }
    }
    const bool ok = info->row_count < info->row_capacity && file < info->file_count && line != 0 && line <= UINT32_MAX;
    if (ok)
    {
        info->rows[info->row_count] = (TapeDebugRow){ .address = address, .line = (uint32_t)line, .file = (uint32_t)file, .body = body };
        info->row_count += 1;
    }
    return ok || tape_debug_fail(info, "a row of the line program names no file of its table, or no line");
}

// The line program: its header (DWARF 5, section 6.2.4) and its one sequence run to its end.
static bool tape_debug_read_lines(TapeDebugInfo* info)
{
    TapeDebugCursor cursor = { .at = info->line, .end = info->line + info->line_size };
    const uint64_t length = tape_debug_fixed(&cursor, 4);
    const uint64_t version = tape_debug_fixed(&cursor, 2);
    const uint64_t address_size = tape_debug_fixed(&cursor, 1);
    const uint64_t selector_size = tape_debug_fixed(&cursor, 1);
    const uint64_t header_length = tape_debug_fixed(&cursor, 4);
    const uint8_t* const header_end = cursor.at + header_length;
    const uint64_t instruction = tape_debug_fixed(&cursor, 1);
    const uint64_t operations = tape_debug_fixed(&cursor, 1);
    const uint64_t statements = tape_debug_fixed(&cursor, 1);
    const int64_t line_base = (int8_t)tape_debug_fixed(&cursor, 1);
    const uint64_t line_range = tape_debug_fixed(&cursor, 1);
    const uint64_t opcode_base = tape_debug_fixed(&cursor, 1);
    uint8_t lengths[32] = { 0 };
    bool ok = !cursor.bad && length == info->line_size - 4u && version == 5 && address_size == 8 && selector_size == 0 && header_length <= (uint64_t)(cursor.end - cursor.at) + 6u && instruction == 1 &&
              operations == 1 && statements == 1 && line_range != 0 && opcode_base >= 10 && opcode_base <= 32;
    for (uint32_t i = 1; i < opcode_base && ok; i += 1)
    {
        lengths[i] = (uint8_t)tape_debug_fixed(&cursor, 1);
    }
    // One directory, the compilation's, a string; the files, each a string and that directory's index.
    ok = ok && tape_debug_fixed(&cursor, 1) == 1 && tape_debug_uleb(&cursor) == 1 && tape_debug_uleb(&cursor) == 0x08 && tape_debug_uleb(&cursor) == 1;
    const char* const directory = ok ? tape_debug_text(&cursor) : "";
    ok = ok && directory[0] == '/' && tape_debug_fixed(&cursor, 1) == 2 && tape_debug_uleb(&cursor) == 1 && tape_debug_uleb(&cursor) == 0x08 && tape_debug_uleb(&cursor) == 2 && tape_debug_uleb(&cursor) == 0x0f;
    const uint64_t file_count = ok ? tape_debug_uleb(&cursor) : 0;
    ok = ok && file_count != 0 && file_count <= BUSTER_TAPE_DEBUG_FILES;
    for (uint32_t i = 0; i < file_count && ok; i += 1)
    {
        info->files[i] = tape_debug_text(&cursor);
        ok = tape_debug_uleb(&cursor) == 0 && info->files[i][0] != '\0';
        info->file_count = i + 1u;
    }
    ok = (ok && !cursor.bad && cursor.at == header_end) || tape_debug_fail(info, ".debug_line's header is not the one the path writes");

    uint64_t address = 0;
    uint64_t file = 1;
    uint64_t line = 1;
    bool body = false;
    bool ended = false;
    bool placed = false;
    while (ok && cursor.at < cursor.end)
    {
        const uint64_t opcode = tape_debug_fixed(&cursor, 1);
        ok = !ended || tape_debug_fail(info, "the line program goes on after its sequence's end");
        if (!ok)
        {
        }
        else if (opcode >= opcode_base)
        {
            const uint64_t adjusted = opcode - opcode_base;
            address += adjusted / line_range;
            line = (uint64_t)((int64_t)line + line_base + (int64_t)(adjusted % line_range));
            ok = (placed && tape_debug_row_add(info, address, file, line, body)) || tape_debug_fail(info, "a row before the sequence's address is set, or of no file or line");
            body = false;
        }
        else if (opcode == 0)
        {
            const uint64_t size = tape_debug_uleb(&cursor);
            const uint64_t extended = tape_debug_fixed(&cursor, 1);
            if (extended == 1 && size == 1)
            {
                ended = true;
                info->sequence_end = address;
            }
            else if (extended == 2 && size == 9)
            {
                // (Once: the path's sequence is all of .text.)
                ok = !placed || tape_debug_fail(info, "the sequence's address is set twice");
                address = tape_debug_fixed(&cursor, 8);
                placed = true;
            }
            else
            {
                ok = tape_debug_fail(info, "an extended opcode the path doesn't write");
            }
        }
        else
        {
            switch (opcode)
            {
                case 2:
                {
                    const uint64_t advance = tape_debug_uleb(&cursor);
                    const uint64_t constant = (255u - opcode_base) / line_range;
                    // A special opcode after advance_pc can absorb the remaining address after const_add_pc.
                    if (cursor.at < cursor.end && *cursor.at >= opcode_base && advance >= constant &&
                        advance - constant <= (255u - *cursor.at) / line_range)
                    {
                        ok = tape_debug_fail(info, "a line row uses an explicit operand for a constant address advance");
                    }
                    address += advance;
                    break;
                }
                case 3: line = (uint64_t)((int64_t)line + tape_debug_sleb(&cursor)); break;
                case 4: file = tape_debug_uleb(&cursor); break;
                case 8: address += (255u - opcode_base) / line_range; break;
                case 10: body = true; break;
                default: ok = tape_debug_fail(info, "a standard opcode the path doesn't write"); break;
            }
        }
        ok = ok && (!cursor.bad || tape_debug_fail(info, "the line program ends inside an opcode"));
    }
    return ok && (info->row_count == 0 || ended || tape_debug_fail(info, "the line program's sequence has no end"));
}

// The object's debug sections read for the program it is loaded as.
static bool tape_debug_read(const uint8_t* object, uint64_t size, const TapeTestProgram* program, TapeDebugInfo* info)
{
    memset(info, 0, sizeof(*info));
    TapeDebugElf elf;
    bool ok = tape_debug_elf(object, size, &elf) || tape_debug_fail(info, "the object's headers can't be read");
    const uint32_t abbrev = ok ? tape_debug_section(&elf, ".debug_abbrev") : 0;
    const uint32_t text = ok ? tape_debug_section(&elf, ".text") : 0;
    ok = ok && ((abbrev != 0 && text != 0) || tape_debug_fail(info, "the object has not all of the debug sections"));
    if (ok)
    {
        info->abbrev = object + elf.sections[abbrev].sh_offset;
        info->abbrev_size = elf.sections[abbrev].sh_size;
        info->text = (uint64_t)(uintptr_t)program->base + program->address[text];
        info->text_size = elf.sections[text].sh_size;
        info->image = (uint64_t)(uintptr_t)program->base;
        info->image_size = program->size;
        info->info = tape_debug_relocated(info, &elf, program, ".debug_info", &info->info_size);
        info->line = tape_debug_relocated(info, &elf, program, ".debug_line", &info->line_size);
        info->addresses = tape_debug_relocated(info, &elf, program, ".debug_addr", &info->addresses_size);
        ok = info->info != NULL && info->line != NULL && info->addresses != NULL && info->why == NULL;
    }
    // .debug_addr's header: its length, DWARF 5, addresses of eight bytes.
    static const uint8_t table[4] = { 5, 0, 8, 0 };
    uint32_t table_length = 0;
    if (ok && info->addresses_size >= 8u)
    {
        memcpy(&table_length, info->addresses, 4);
    }
    ok = ok && ((info->addresses_size >= 8u && table_length == info->addresses_size - 4u && memcmp(info->addresses + 4, table, 4) == 0 && (info->addresses_size - 8u) % 8u == 0) ||
                tape_debug_fail(info, ".debug_addr's header is not the one the path writes"));
    return ok && tape_debug_read_abbrevs(info) && tape_debug_read_entries(info) && tape_debug_read_lines(info);
}

// ---------------------------------------------------------------------------------------------------------------------
// What the entries must say.

// The entry at an offset of the unit, or NULL where no entry starts there.
static const TapeDebugEntry* tape_debug_entry_at(const TapeDebugInfo* info, uint32_t offset)
{
    uint32_t low = 0;
    uint32_t high = info->entry_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2u;
        if (info->entries[middle].offset < offset)
        {
            low = middle + 1u;
        }
        else
        {
            high = middle;
        }
    }
    return low < info->entry_count && info->entries[low].offset == offset ? &info->entries[low] : NULL;
}

static bool tape_debug_is_type(uint32_t tag)
{
    return tag == TAPE_DEBUG_ARRAY || tag == TAPE_DEBUG_ENUMERATION || tag == TAPE_DEBUG_POINTER || tag == TAPE_DEBUG_STRUCTURE || tag == TAPE_DEBUG_SUBROUTINE || tag == TAPE_DEBUG_TYPEDEF ||
           tag == TAPE_DEBUG_UNION || tag == TAPE_DEBUG_BASE || tag == TAPE_DEBUG_CONST || tag == TAPE_DEBUG_VOLATILE || tag == TAPE_DEBUG_RESTRICT || tag == TAPE_DEBUG_UNSPECIFIED;
}

// A type's entry under its names and qualifiers: NULL for void.
static const TapeDebugEntry* tape_debug_plain(const TapeDebugInfo* info, uint32_t type)
{
    const TapeDebugEntry* entry = type != 0 ? tape_debug_entry_at(info, type) : NULL;
    uint32_t steps = 0;
    while (entry != NULL && steps < 64 && (entry->tag == TAPE_DEBUG_TYPEDEF || entry->tag == TAPE_DEBUG_CONST || entry->tag == TAPE_DEBUG_VOLATILE || entry->tag == TAPE_DEBUG_RESTRICT))
    {
        entry = entry->type != 0 ? tape_debug_entry_at(info, entry->type) : NULL;
        steps += 1;
    }
    return entry;
}

// A type's size in bytes, or 0 where it has none the entries say (void, a function, an incomplete record or array).
static uint64_t tape_debug_size(const TapeDebugInfo* info, uint32_t type)
{
    const TapeDebugEntry* entry = tape_debug_plain(info, type);
    uint64_t elements = 1;
    // An array of arrays: every bound's count, down to what isn't an array.
    for (uint32_t steps = 0; entry != NULL && entry->tag == TAPE_DEBUG_ARRAY; steps += 1)
    {
        for (uint32_t i = (uint32_t)(entry - info->entries) + 1u; i < entry->after; i += 1)
        {
            elements *= info->entries[i].tag == TAPE_DEBUG_SUBRANGE && info->entries[i].has_value ? (uint64_t)info->entries[i].value : 0u;
        }
        entry = steps < 64 ? tape_debug_plain(info, entry->type) : NULL;
    }
    const uint64_t size = entry == NULL ? 0u : (entry->tag == TAPE_DEBUG_POINTER ? 8u : entry->size);
    return size * elements;
}

// The source's line `line` (from 1): where it starts and how long it is. False where the source has no such line.
static bool tape_debug_source_line(const char* source, uint32_t line, const char** start, uint64_t* length)
{
    const char* at = source;
    for (uint32_t i = 1; i < line && at != NULL; i += 1)
    {
        at = strchr(at, '\n');
        at = at != NULL ? at + 1 : NULL;
    }
    const bool found = at != NULL && line != 0 && *at != '\0';
    if (found)
    {
        const char* const end = strchr(at, '\n');
        *start = at;
        *length = end != NULL ? (uint64_t)(end - at) : strlen(at);
    }
    return found;
}

// Whether the line has the name on it as a word of its own.
static bool tape_debug_line_names(const char* start, uint64_t length, const char* name)
{
    const uint64_t name_length = strlen(name);
    bool found = false;
    for (uint64_t i = 0; i + name_length <= length && !found; i += 1)
    {
        const bool before = i == 0 || !(start[i - 1u] == '_' || (start[i - 1u] >= '0' && start[i - 1u] <= '9') || ((start[i - 1u] | 0x20) >= 'a' && (start[i - 1u] | 0x20) <= 'z'));
        const char after = i + name_length < length ? start[i + name_length] : ' ';
        const bool ends = !(after == '_' || (after >= '0' && after <= '9') || ((after | 0x20) >= 'a' && (after | 0x20) <= 'z'));
        found = before && ends && memcmp(start + i, name, name_length) == 0;
    }
    return found;
}

// The entry around an entry that has a range: the function or block it is in, or NULL for one in the unit itself.
static const TapeDebugEntry* tape_debug_around(const TapeDebugInfo* info, const TapeDebugEntry* entry)
{
    const TapeDebugEntry* const parent = &info->entries[entry->parent];
    return parent->tag == TAPE_DEBUG_FUNCTION || parent->tag == TAPE_DEBUG_BLOCK ? parent : NULL;
}

// The function whose code an address is in, or NULL.
static const TapeDebugEntry* tape_debug_function_of(const TapeDebugInfo* info, uint64_t address)
{
    const TapeDebugEntry* found = NULL;
    for (uint32_t i = 1; i < info->entry_count && found == NULL; i = info->entries[i].after)
    {
        const TapeDebugEntry* const entry = &info->entries[i];
        found = entry->tag == TAPE_DEBUG_FUNCTION && address >= entry->low && address - entry->low < entry->high ? entry : NULL;
    }
    return found;
}

// Every entry against what it must say (the header comment's list). `source` is the unit's text where its lines are
// the file's own (no #line, nothing included): then a name is on its line and a row's line has a token.
static bool tape_debug_check(TapeDebugInfo* info, const uint8_t* object, uint64_t size, const char* source)
{
    TapeDebugElf elf;
    bool ok = tape_debug_elf(object, size, &elf);
    const TapeDebugEntry* const unit = &info->entries[0];
    ok = ok && ((unit->has_low && unit->low == info->text && unit->high == info->text_size && unit->name != NULL) || tape_debug_fail(info, "the unit's entry is not all of .text's"));
    // The line program lists a file once: an entry's or a row's file is a number, and a file with two would say that
    // something took another's for its own.
    for (uint32_t i = 0; i < info->file_count && ok; i += 1)
    {
        for (uint32_t k = i + 1u; k < info->file_count && ok; k += 1)
        {
            ok = strcmp(info->files[i], info->files[k]) != 0 || tape_debug_fail(info, "the line program lists a file twice");
        }
    }
    uint32_t functions = 0;
    for (uint32_t i = 1; i < info->entry_count && ok; i += 1)
    {
        const TapeDebugEntry* const entry = &info->entries[i];
        const TapeDebugEntry* const parent = &info->entries[entry->parent];
        const TapeDebugEntry* const type = entry->type != 0 ? tape_debug_entry_at(info, entry->type) : NULL;
        ok = entry->type == 0 || (type != NULL && tape_debug_is_type(type->tag)) || tape_debug_fail(info, "an entry's type is not the offset of a type's entry");
        ok = ok && (entry->file < info->file_count || tape_debug_fail(info, "an entry is declared in a file the line program doesn't list"));
        // Where the unit's lines are the file's own: a declared name is written on its line.
        if (ok && source != NULL && entry->line != 0 && entry->name != NULL && entry->tag != TAPE_DEBUG_STRUCTURE && entry->tag != TAPE_DEBUG_UNION && entry->tag != TAPE_DEBUG_ENUMERATION)
        {
            const char* start = NULL;
            uint64_t length = 0;
            ok = (entry->file == 0 && tape_debug_source_line(source, entry->line, &start, &length) && tape_debug_line_names(start, length, entry->name)) ||
                 tape_debug_fail(info, "a name is not written on the line its entry says it is declared on");
        }
        // A record's child is a member, or a type without a name that a member before it names: the record or the
        // enum that member's declaration defined, under the pointers, arrays and qualifiers its declarator put around.
        if (ok && (parent->tag == TAPE_DEBUG_STRUCTURE || parent->tag == TAPE_DEBUG_UNION) && entry->tag != TAPE_DEBUG_MEMBER)
        {
            bool named = false;
            for (uint32_t k = entry->parent + 1u; k < i && !named; k = info->entries[k].after)
            {
                const TapeDebugEntry* const member = &info->entries[k];
                const TapeDebugEntry* at = member->tag == TAPE_DEBUG_MEMBER && member->type != 0 ? tape_debug_entry_at(info, member->type) : NULL;
                for (uint32_t steps = 0; at != NULL && at != entry && steps < 64 && (at->tag == TAPE_DEBUG_POINTER || at->tag == TAPE_DEBUG_CONST || at->tag == TAPE_DEBUG_VOLATILE || at->tag == TAPE_DEBUG_RESTRICT ||
                                                                                      at->tag == TAPE_DEBUG_ARRAY || at->tag == TAPE_DEBUG_SUBROUTINE); steps += 1)
                {
                    at = at->type != 0 ? tape_debug_entry_at(info, at->type) : NULL;
                }
                named = at == entry;
            }
            ok = ((entry->tag == TAPE_DEBUG_STRUCTURE || entry->tag == TAPE_DEBUG_UNION || entry->tag == TAPE_DEBUG_ENUMERATION) && entry->name == NULL && named) ||
                 tape_debug_fail(info, "a record's child is neither a member nor a type without a tag that a member before it names");
        }
        switch (ok ? entry->tag : 0u)
        {
            case TAPE_DEBUG_FUNCTION:
            {
                // Its range is its symbol's.
                bool found = false;
                for (uint32_t k = 1; k < elf.symbol_count && !found; k += 1)
                {
                    const Elf64_Sym symbol = tape_debug_symbol(&elf, k);
                    found = ELF64_ST_TYPE(symbol.st_info) == STT_FUNC && entry->name != NULL && strcmp(tape_debug_symbol_name(&elf, &symbol), entry->name) == 0 &&
                            info->text + symbol.st_value == entry->low && symbol.st_size == entry->high && (ELF64_ST_BIND(symbol.st_info) != STB_LOCAL) == entry->external;
                }
                ok = (found && entry->has_low && entry->high != 0 && parent == unit && entry->line != 0) || tape_debug_fail(info, "a function's entry is not its symbol's name, range and linkage");
                functions += 1;
                break;
            }
            case TAPE_DEBUG_BLOCK:
            case TAPE_DEBUG_LABEL:
            {
                const TapeDebugEntry* const around = tape_debug_around(info, entry);
                const uint64_t length = entry->tag == TAPE_DEBUG_BLOCK ? entry->high : 0u;
                ok = (around != NULL && entry->has_low && entry->low >= around->low && entry->low + length <= around->low + around->high && (entry->tag == TAPE_DEBUG_LABEL || length != 0)) ||
                     tape_debug_fail(info, "a block or a label is not inside the function or the block around it");
                break;
            }
            case TAPE_DEBUG_PARAMETER:
            case TAPE_DEBUG_VARIABLE:
            {
                // A parameter of a function's type has no location; anything else is in the frame (DW_OP_fbreg and an
                // offset, with a DW_OP_deref for one reached through a slot), in a home's register (DW_OP_reg3 for rbx,
                // DW_OP_reg12 to DW_OP_reg15, #3820), at an address of the table, or in the thread's block
                // (DW_OP_const8u and DW_OP_GNU_push_tls_address).
                const uint8_t* const location = entry->location;
                bool placed = entry->tag == TAPE_DEBUG_PARAMETER && parent->tag == TAPE_DEBUG_SUBROUTINE && location == NULL;
                if (location != NULL && location[0] == 0x91)
                {
                    TapeDebugCursor cursor = { .at = location + 1, .end = location + entry->location_size };
                    (void)tape_debug_sleb(&cursor);
                    const bool through = cursor.at + 1 == cursor.end && cursor.at[0] == 0x06;
                    placed = !cursor.bad && (cursor.at == cursor.end || through) && (parent->tag == TAPE_DEBUG_FUNCTION || parent->tag == TAPE_DEBUG_BLOCK);
                }
                else if (location != NULL && (location[0] == 0x53 || (location[0] >= 0x5c && location[0] <= 0x5f)))
                {
                    placed = entry->location_size == 1 && (parent->tag == TAPE_DEBUG_FUNCTION || parent->tag == TAPE_DEBUG_BLOCK);
                }
                else if (location != NULL && location[0] == 0xa1)
                {
                    TapeDebugCursor cursor = { .at = location + 1, .end = location + entry->location_size };
                    const uint64_t index = tape_debug_uleb(&cursor);
                    placed = !cursor.bad && cursor.at == cursor.end && index < (info->addresses_size - 8u) / 8u && entry->tag == TAPE_DEBUG_VARIABLE;
                }
                else if (location != NULL && location[0] == 0x0e)
                {
                    placed = entry->location_size == 10 && location[9] == 0xe0 && entry->tag == TAPE_DEBUG_VARIABLE;
                }
                ok = (placed && entry->type != 0 && (entry->tag == TAPE_DEBUG_PARAMETER || entry->name != NULL)) || tape_debug_fail(info, "an object's entry has no type, no name or no location the path writes");
                break;
            }
            case TAPE_DEBUG_MEMBER:
            {
                const uint64_t record = parent->size;
                const uint64_t member = tape_debug_size(info, entry->type);
                const bool inside = entry->bits != 0 ? entry->at + entry->bits <= record * 8u : entry->at + member <= record;
                ok = ((parent->tag == TAPE_DEBUG_STRUCTURE || parent->tag == TAPE_DEBUG_UNION) && entry->type != 0 && inside) || tape_debug_fail(info, "a member is not inside its record");
                break;
            }
            case TAPE_DEBUG_ENUMERATOR:
                ok = (parent->tag == TAPE_DEBUG_ENUMERATION && entry->name != NULL && entry->has_value) || tape_debug_fail(info, "an enumerator is not an enumeration's, or has no value");
                break;
            case TAPE_DEBUG_SUBRANGE:
                ok = (parent->tag == TAPE_DEBUG_ARRAY && entry->type != 0) || tape_debug_fail(info, "a bound is not an array's");
                break;
            case TAPE_DEBUG_ARRAY:
                ok = (entry->after > i + 1u && entry->type != 0) || tape_debug_fail(info, "an array has no bound or no element type");
                break;
            case TAPE_DEBUG_BASE:
                ok = (entry->name != NULL && entry->size != 0 && entry->encoding != 0) || tape_debug_fail(info, "a base type has no name, size or encoding");
                break;
            case TAPE_DEBUG_TYPEDEF:
                ok = entry->name != NULL || tape_debug_fail(info, "a typedef has no name");
                break;
            default:
                break;
        }
    }
    // Every function the object defines has an entry, but the bodies without debug information (a nodebug
    // function's, set aside and compiled after the line program's sequence has ended).
    // (An alias is its function's range under another name: the entry is the function's.)
    uint32_t aside = 0;
    for (uint32_t k = 1; k < elf.symbol_count && ok; k += 1)
    {
        const Elf64_Sym symbol = tape_debug_symbol(&elf, k);
        if (ELF64_ST_TYPE(symbol.st_info) == STT_FUNC && symbol.st_shndx != SHN_UNDEF)
        {
            const bool after = info->row_count != 0 && info->text + symbol.st_value >= info->sequence_end;
            const TapeDebugEntry* const entry = after ? NULL : tape_debug_function_of(info, info->text + symbol.st_value);
            aside += after ? 1u : 0u;
            ok = after || (entry != NULL && entry->low == info->text + symbol.st_value && entry->high == symbol.st_size) || tape_debug_fail(info, "a function the object defines has no entry");
        }
    }
    ok = ok && (functions != 0 || info->row_count == 0 || tape_debug_fail(info, "rows, and no function's entry"));

    // The rows: addresses that only rise, inside .text; the sequence's end at .text's; each row's line one with a
    // token; a row at each function's start, and after it one where its body starts.
    for (uint32_t r = 0; r < info->row_count && ok; r += 1)
    {
        const TapeDebugRow* const row = &info->rows[r];
        ok = (row->address >= info->text && row->address < info->sequence_end && (r == 0 || row->address >= info->rows[r - 1u].address)) || tape_debug_fail(info, "a row's address is outside its sequence, or before the row's before it");
        if (ok && source != NULL)
        {
            const char* start = NULL;
            uint64_t length = 0;
            bool token = row->file == 0 && tape_debug_source_line(source, row->line, &start, &length);
            bool any = false;
            for (uint64_t k = 0; k < length && token; k += 1)
            {
                any = any || (start[k] != ' ' && start[k] != '\t');
            }
            ok = (token && any) || tape_debug_fail(info, "a row's line has no token");
        }
    }
    ok = ok && (info->row_count == 0 || (aside == 0 ? info->sequence_end == info->text + info->text_size : info->sequence_end < info->text + info->text_size) ||
                tape_debug_fail(info, "the line program's sequence doesn't end where .text does, or where the bodies without debug information begin"));
    for (uint32_t i = 1; i < info->entry_count && ok; i += 1)
    {
        const TapeDebugEntry* const entry = &info->entries[i];
        if (entry->tag == TAPE_DEBUG_FUNCTION)
        {
            bool starts = false;
            bool body = false;
            for (uint32_t r = 0; r < info->row_count; r += 1)
            {
                const TapeDebugRow* const row = &info->rows[r];
                starts = starts || (row->address == entry->low && !row->body);
                body = body || (starts && row->body && row->address > entry->low && row->address < entry->low + entry->high);
            }
            ok = (starts && body) || tape_debug_fail(info, "a function has no row at its start, or none where its body starts");
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// The probes: the test as a debugger at a breakpoint.

typedef struct TapeDebugText TapeDebugText;
struct TapeDebugText
{
    char* bytes;
    uint64_t used;
    uint64_t capacity;
};

static __attribute__((format(printf, 2, 3))) void tape_debug_print(TapeDebugText* text, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    if (text->used < text->capacity)
    {
        const int written = vsnprintf(text->bytes + text->used, (size_t)(text->capacity - text->used), format, arguments);
        text->used += written > 0 ? (uint64_t)written : 0u;
        text->used = text->used < text->capacity ? text->used : text->capacity;
    }
    va_end(arguments);
}

// The program stopped at, what the probes have read of it, and the stack between the probe and the test's call.
static const TapeDebugInfo* tape_debug_stopped;
static TapeDebugText tape_debug_seen;
static const char* tape_debug_probe_why;
static uint64_t tape_debug_stack_top;
static uint64_t tape_debug_stack_low;

// Bytes of the stopped program's, copied one at a time by code no sanitizer instruments: its frames are between
// frames whose red zones a checked copy may meet.
static __attribute__((noinline, no_sanitize("address", "memory", "thread"))) void tape_debug_copy(uint8_t* out, const volatile uint8_t* from, uint64_t size)
{
    for (uint64_t i = 0; i < size; i += 1)
    {
        out[i] = from[i];
    }
}

// Memory of the stopped program, where the address is its image's or its stack's: false elsewhere. (The generated
// code is not instrumented: what it wrote is unpoisoned for MemorySanitizer once it is copied.)
static bool tape_debug_peek(void* out, uint64_t address, uint64_t size)
{
    const TapeDebugInfo* const info = tape_debug_stopped;
    const bool image = address >= info->image && size <= info->image_size && address - info->image <= info->image_size - size;
    const bool stack = address >= tape_debug_stack_low && address < tape_debug_stack_top && size <= tape_debug_stack_top - address;
    memset(out, 0, (size_t)size);
    if (image || stack)
    {
        tape_debug_copy((uint8_t*)out, (const volatile uint8_t*)(uintptr_t)address, size);
        BUSTER_TAPE_TEST_UNPOISON(out, (size_t)size);
    }
    return image || stack;
}

// What is still to print of a type or a value: the printers below keep a stack of these, not a call of their own.
typedef enum TapeDebugItemKind
{
    TAPE_DEBUG_ITEM_TEXT,      // text
    TAPE_DEBUG_ITEM_BOUND,     // an array's bound: text is its format, address the count
    TAPE_DEBUG_ITEM_TYPE,      // the type at offset `type`, spelled
    TAPE_DEBUG_ITEM_VALUE,     // the value of that type at `address`
    TAPE_DEBUG_ITEM_BITS       // a bit-field member's (`member`) of the record at `address`
} TapeDebugItemKind;

typedef struct TapeDebugItem TapeDebugItem;
struct TapeDebugItem
{
    uint8_t kind;
    uint8_t depth;
    uint32_t type;
    uint64_t address;
    const char* text;
    const TapeDebugEntry* member;
};

#define BUSTER_TAPE_DEBUG_ITEMS 512u

typedef struct TapeDebugItems TapeDebugItems;
struct TapeDebugItems
{
    TapeDebugItem items[BUSTER_TAPE_DEBUG_ITEMS];
    uint32_t count;
    bool full;
};

static void tape_debug_push(TapeDebugItems* stack, TapeDebugItem item)
{
    if (stack->count < BUSTER_TAPE_DEBUG_ITEMS)
    {
        stack->items[stack->count] = item;
        stack->count += 1;
    }
    else
    {
        stack->full = true;
    }
}

// A type as C spells it, close enough to tell types apart: its pieces pushed so that they print in order.
static void tape_debug_type_pieces(TapeDebugText* text, const TapeDebugInfo* info, TapeDebugItems* stack, uint32_t type)
{
    const TapeDebugEntry* const entry = type != 0 ? tape_debug_entry_at(info, type) : NULL;
    const uint32_t first = entry != NULL ? (uint32_t)(entry - info->entries) + 1u : 0u;
    switch (entry != NULL ? entry->tag : 0u)
    {
        case 0:
            tape_debug_print(text, "void");
            break;
        case TAPE_DEBUG_BASE:
        case TAPE_DEBUG_TYPEDEF:
        case TAPE_DEBUG_UNSPECIFIED:
            tape_debug_print(text, "%s", entry->name != NULL ? entry->name : "?");
            break;
        case TAPE_DEBUG_STRUCTURE:
            tape_debug_print(text, "struct %s", entry->name != NULL ? entry->name : "{}");
            break;
        case TAPE_DEBUG_UNION:
            tape_debug_print(text, "union %s", entry->name != NULL ? entry->name : "{}");
            break;
        case TAPE_DEBUG_ENUMERATION:
            tape_debug_print(text, "enum %s", entry->name != NULL ? entry->name : "{}");
            break;
        case TAPE_DEBUG_POINTER:
        case TAPE_DEBUG_CONST:
        case TAPE_DEBUG_VOLATILE:
        case TAPE_DEBUG_RESTRICT:
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = entry->tag == TAPE_DEBUG_POINTER ? "*" : entry->tag == TAPE_DEBUG_CONST ? " const" : entry->tag == TAPE_DEBUG_VOLATILE ? " volatile" : " restrict" });
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->type });
            break;
        case TAPE_DEBUG_ARRAY:
        {
            // The element under every array of arrays, then each one's bounds from the outermost: pushed from the
            // innermost.
            const TapeDebugEntry* levels[16];
            uint32_t level_count = 0;
            const TapeDebugEntry* array = entry;
            while (array != NULL && array->tag == TAPE_DEBUG_ARRAY && level_count < 16)
            {
                levels[level_count] = array;
                level_count += 1;
                array = array->type != 0 ? tape_debug_entry_at(info, array->type) : NULL;
            }
            for (uint32_t level = level_count; level != 0; level -= 1)
            {
                const TapeDebugEntry* const one = levels[level - 1u];
                for (uint32_t i = one->after; i > (uint32_t)(one - info->entries) + 1u; i -= 1)
                {
                    const TapeDebugEntry* const bound = &info->entries[i - 1u];
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_BOUND, .text = !bound->has_value ? "[]" : one->vector ? "<n>" : "[n]", .address = (uint64_t)bound->value });
                }
            }
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = array != NULL ? array->offset : 0u });
            break;
        }
        case TAPE_DEBUG_SUBROUTINE:
        {
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = ")" });
            for (uint32_t i = entry->after; i > first; i -= 1)
            {
                const TapeDebugEntry* const parameter = &info->entries[i - 1u];
                if (parameter->tag == TAPE_DEBUG_REST)
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = "..." });
                }
                else
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = parameter->type });
                }
                if (i - 1u != first)
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = ", " });
                }
            }
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = " (" });
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->type });
            break;
        }
        default:
            tape_debug_print(text, "?");
            break;
    }
}

// A number of a base type or an enum, read from the stopped program.
static void tape_debug_print_number(TapeDebugText* text, const TapeDebugInfo* info, const TapeDebugEntry* entry, uint64_t address)
{
    uint8_t bytes[16] = { 0 };
    const uint64_t size = entry->size;
    if (entry->tag == TAPE_DEBUG_BASE && entry->encoding == 0x04 && size == 16 && tape_debug_peek(bytes, address, 10))
    {
        // A long double: the x87's ten bytes, which the host's own long double is.
        long double value = 0;
        memcpy(&value, bytes, 10);
        tape_debug_print(text, "%Lg", value);
    }
    else if (entry->tag == TAPE_DEBUG_BASE && (entry->encoding == 0x05 || entry->encoding == 0x07) && size == 16 && tape_debug_peek(bytes, address, 16))
    {
        // A 128-bit integer: its low half where that is all of it, else both in hexadecimal.
        uint64_t halves[2];
        memcpy(halves, bytes, 16);
        if (halves[1] == 0)
        {
            tape_debug_print(text, "%llu", (unsigned long long)halves[0]);
        }
        else
        {
            tape_debug_print(text, "0x%llx%016llx", (unsigned long long)halves[1], (unsigned long long)halves[0]);
        }
    }
    else if (size == 0 || size > 8 || !tape_debug_peek(bytes, address, size))
    {
        tape_debug_print(text, "<unread>");
    }
    else
    {
        uint64_t raw = 0;
        memcpy(&raw, bytes, 8);
        const int64_t wide = size == 8 ? (int64_t)raw : (int64_t)(raw << (64u - 8u * size)) >> (64u - 8u * size);
        if (entry->tag == TAPE_DEBUG_ENUMERATION)
        {
            const char* name = NULL;
            for (uint32_t i = (uint32_t)(entry - info->entries) + 1u; i < entry->after && name == NULL; i += 1)
            {
                name = info->entries[i].value == wide || (uint64_t)info->entries[i].value == raw ? info->entries[i].name : NULL;
            }
            if (name != NULL)
            {
                tape_debug_print(text, "%s", name);
            }
            else
            {
                tape_debug_print(text, "%lld", (long long)wide);
            }
        }
        else if (entry->encoding == 0x04 && size == 4)
        {
            float value;
            memcpy(&value, bytes, 4);
            tape_debug_print(text, "%g", (double)value);
        }
        else if (entry->encoding == 0x04)
        {
            double value;
            memcpy(&value, bytes, 8);
            tape_debug_print(text, "%g", value);
        }
        else if (entry->encoding == 0x02)
        {
            tape_debug_print(text, raw != 0 ? "true" : "false");
        }
        else if (entry->encoding == 0x05 || entry->encoding == 0x06)
        {
            tape_debug_print(text, "%lld", (long long)wide);
        }
        else
        {
            tape_debug_print(text, "%llu", (unsigned long long)raw);
        }
    }
}

// The value at `address` as its type says, read from the stopped program: a number is printed; a pointer, an array
// or a record prints what it can and pushes its parts.
static void tape_debug_value_pieces(TapeDebugText* text, const TapeDebugInfo* info, TapeDebugItems* stack, uint32_t type, uint64_t address, uint32_t depth)
{
    const TapeDebugEntry* const entry = tape_debug_plain(info, type);
    const uint32_t first = entry != NULL ? (uint32_t)(entry - info->entries) + 1u : 0u;
    if (entry == NULL || depth > 8)
    {
        tape_debug_print(text, "?");
    }
    else if (entry->tag == TAPE_DEBUG_BASE || entry->tag == TAPE_DEBUG_ENUMERATION)
    {
        tape_debug_print_number(text, info, entry, address);
    }
    else if (entry->tag == TAPE_DEBUG_POINTER)
    {
        uint64_t target = 0;
        const TapeDebugEntry* const pointee = tape_debug_plain(info, entry->type);
        const TapeDebugEntry* const function = tape_debug_peek(&target, address, 8) ? tape_debug_function_of(info, target) : NULL;
        uint8_t byte = 0;
        if (target == 0)
        {
            tape_debug_print(text, "null");
        }
        else if (function != NULL && function->low == target)
        {
            tape_debug_print(text, "&%s", function->name);
        }
        else if (pointee != NULL && pointee->tag == TAPE_DEBUG_BASE && pointee->size == 1 && tape_debug_peek(&byte, target, 1))
        {
            // A string, to its end or sixty characters.
            tape_debug_print(text, "\"");
            for (uint32_t i = 0; i < 60 && tape_debug_peek(&byte, target + i, 1) && byte >= 0x20 && byte < 0x7f; i += 1)
            {
                tape_debug_print(text, "%c", byte);
            }
            tape_debug_print(text, "\"");
        }
        else if (pointee != NULL && pointee->tag != TAPE_DEBUG_SUBROUTINE && tape_debug_peek(&byte, target, 1) && depth < 2)
        {
            tape_debug_print(text, "&");
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_VALUE, .depth = (uint8_t)(depth + 1u), .type = entry->type, .address = target });
        }
        else
        {
            tape_debug_print(text, tape_debug_peek(&byte, target, 1) ? "<inside>" : "<outside>");
        }
    }
    else if (entry->tag == TAPE_DEBUG_ARRAY)
    {
        // Its first bound's elements, eight at most, each of the type under it.
        const TapeDebugEntry* const bound = &info->entries[first];
        const uint64_t count = first < entry->after && bound->has_value ? (uint64_t)bound->value : 0u;
        const uint64_t shown = count < 8 ? count : 8;
        const uint64_t element = tape_debug_size(info, entry->type);
        tape_debug_print(text, "[");
        tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = count > 8 ? ", ...]" : "]" });
        for (uint64_t i = shown; i != 0; i -= 1)
        {
            tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_VALUE, .depth = (uint8_t)(depth + 1u), .type = entry->type, .address = address + (i - 1u) * element });
            if (i != 1)
            {
                tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = ", " });
            }
        }
    }
    else if (entry->tag == TAPE_DEBUG_STRUCTURE || entry->tag == TAPE_DEBUG_UNION)
    {
        // Its members (each is an entry without children), the last one pushed first.
        tape_debug_print(text, "{");
        tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = "}" });
        for (uint32_t i = entry->after; i > first; i -= 1)
        {
            const TapeDebugEntry* const member = &info->entries[i - 1u];
            if (member->tag == TAPE_DEBUG_MEMBER && member->parent == first - 1u)
            {
                if (member->bits != 0)
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_BITS, .address = address, .member = member });
                }
                else
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_VALUE, .depth = (uint8_t)(depth + 1u), .type = member->type, .address = address + member->at });
                }
                if (member->name != NULL)
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = " = " });
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = member->name });
                }
                if (i - 1u != first)
                {
                    tape_debug_push(stack, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TEXT, .text = ", " });
                }
            }
        }
    }
    else
    {
        tape_debug_print(text, "?");
    }
}

// What the stack holds, printed until it is empty: `first` is a type to spell or a value to read.
static void tape_debug_print_items(TapeDebugText* text, const TapeDebugInfo* info, TapeDebugItem first)
{
    static TapeDebugItems stack;
    stack.count = 0;
    stack.full = false;
    tape_debug_push(&stack, first);
    while (stack.count != 0)
    {
        stack.count -= 1;
        const TapeDebugItem item = stack.items[stack.count];
        switch (item.kind)
        {
            case TAPE_DEBUG_ITEM_TEXT:
                tape_debug_print(text, "%s", item.text);
                break;
            case TAPE_DEBUG_ITEM_BOUND:
                if (item.text[1] == ']')
                {
                    tape_debug_print(text, "[]");
                }
                else if (item.text[0] == '<')
                {
                    tape_debug_print(text, "<%llu>", (unsigned long long)item.address);
                }
                else
                {
                    tape_debug_print(text, "[%llu]", (unsigned long long)item.address);
                }
                break;
            case TAPE_DEBUG_ITEM_TYPE:
                tape_debug_type_pieces(text, info, &stack, item.type);
                break;
            case TAPE_DEBUG_ITEM_VALUE:
                tape_debug_value_pieces(text, info, &stack, item.type, item.address, item.depth);
                break;
            default:
            {
                // A bit-field: its bits from the record's, extended as its type says.
                const TapeDebugEntry* const member = item.member;
                const TapeDebugEntry* const base = tape_debug_plain(info, member->type);
                uint64_t raw = 0;
                (void)tape_debug_peek(&raw, item.address + member->at / 8u, (member->at % 8u + member->bits + 7u) / 8u);
                raw >>= member->at % 8u;
                raw &= member->bits < 64 ? (UINT64_C(1) << member->bits) - 1u : ~UINT64_C(0);
                if (base != NULL && (base->encoding == 0x05 || base->encoding == 0x06))
                {
                    tape_debug_print(text, "%lld", (long long)((int64_t)(raw << (64u - member->bits)) >> (64u - member->bits)));
                }
                else
                {
                    tape_debug_print(text, "%llu", (unsigned long long)raw);
                }
                break;
            }
        }
    }
    if (stack.full)
    {
        tape_debug_print(text, "<more than the test prints>");
    }
}

// An object's line: its name, its type and its value, read from where its location says it is. `frame` is the
// frame's base (rbp) for one in a frame, and `homes` the addresses that hold the frame's values of rbx and r12 to r15
// (by register number) for one in a home's register (#3820).
static void tape_debug_print_object(TapeDebugText* text, const TapeDebugInfo* info, const TapeDebugEntry* entry, uint64_t frame, const uint64_t* homes)
{
    const uint8_t* const location = entry->location;
    uint64_t address = 0;
    bool placed = false;
    if (location != NULL && location[0] == 0x91)
    {
        TapeDebugCursor cursor = { .at = location + 1, .end = location + entry->location_size };
        address = frame + (uint64_t)tape_debug_sleb(&cursor);
        placed = cursor.at == cursor.end || tape_debug_peek(&address, address, 8);
    }
    else if (location != NULL && location[0] >= 0x50 && location[0] < 0x60)
    {
        address = homes[location[0] - 0x50];
        placed = address != 0;
    }
    else if (location != NULL && location[0] == 0xa1)
    {
        TapeDebugCursor cursor = { .at = location + 1, .end = location + entry->location_size };
        memcpy(&address, info->addresses + 8u + tape_debug_uleb(&cursor) * 8u, 8);
        placed = true;
    }
    tape_debug_print(text, "    %s: ", entry->name != NULL ? entry->name : "(unnamed)");
    tape_debug_print_items(text, info, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->type });
    tape_debug_print(text, " = ");
    if (placed)
    {
        tape_debug_print_items(text, info, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_VALUE, .type = entry->type, .address = address });
    }
    else
    {
        tape_debug_print(text, "<no place>");
    }
    tape_debug_print(text, "\n");
}

// The last row at or before an address, or NULL.
static const TapeDebugRow* tape_debug_row_at(const TapeDebugInfo* info, uint64_t address)
{
    const TapeDebugRow* found = NULL;
    for (uint32_t r = 0; r < info->row_count && info->rows[r].address <= address; r += 1)
    {
        found = &info->rows[r];
    }
    return found;
}

static const char* tape_debug_file_name(const char* path)
{
    const char* const slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// The registers that hold homes (#3820), in the order a function's prologue saves them, and the prologue's pushes of
// them after `push rbp; mov rbp, rsp`: rbx's one byte, then two bytes each.
static const uint8_t tape_debug_home_registers[5] = { 3, 12, 13, 14, 15 };
static const uint8_t tape_debug_home_pushes[10] = { 0x53, 0x00, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57 };

// What a program calls from a line it marks, with that line (through tape_debug_probe_entry, `saved` the registers it
// pushed). The test stops here: the frames from the caller out, each with its function, its line (the innermost one's
// must be the marked one), its parameters and the objects of the blocks around its address that are declared by that
// line; then the unit's own objects.
static __attribute__((noinline)) void tape_debug_probe(int64_t marked, const uint64_t* saved)
{
    const TapeDebugInfo* const info = tape_debug_stopped;
    TapeDebugText* const text = &tape_debug_seen;
    uint64_t line = 0;
    uint64_t frame[2] = { 0, 0 };
    memcpy(&line, &marked, 8);
    BUSTER_TAPE_TEST_UNPOISON(&line, sizeof(line));
    // The entry's frame: the caller's frame pointer, then the address the call returns to, above the five registers.
    memcpy(frame, saved + 5, 16);
    BUSTER_TAPE_TEST_UNPOISON(frame, sizeof(frame));
    tape_debug_stack_low = (uint64_t)(uintptr_t)__builtin_frame_address(0);
    // Where each home's register is kept for the frame being read: the caller's own, as the entry pushed them; an outer
    // frame's where the frames inside it saved them.
    uint64_t homes[16] = { 0 };
    for (uint32_t k = 0; k < 5; k += 1)
    {
        homes[tape_debug_home_registers[k]] = (uint64_t)(uintptr_t)(saved + k);
    }
    tape_debug_print(text, "at line %llu\n", (unsigned long long)line);
    uint32_t depth = 0;
    bool walking = info != NULL;
    while (walking && depth < 16)
    {
        // (An address inside the calling instruction: the one it returns to may be the next row's.)
        const uint64_t address = frame[1] - 1u;
        const TapeDebugEntry* const function = tape_debug_function_of(info, address);
        const TapeDebugRow* const row = tape_debug_row_at(info, address);
        if (function == NULL || row == NULL)
        {
            walking = false;
            if (depth == 0)
            {
                tape_debug_probe_why = "a probe's caller is in no function of the unit, or before every row";
            }
        }
        else
        {
            if (depth == 0 && row->line != line && tape_debug_probe_why == NULL)
            {
                tape_debug_probe_why = "a probe's calling line is not the row's its return address is in";
            }
            // (The unit's own file by its line alone: the tests' file has a name of its run.)
            tape_debug_print(text, "  #%u %s (%s%s%u)\n", depth, function->name, row->file != 0 ? tape_debug_file_name(info->files[row->file]) : "", row->file != 0 ? ":" : "line ", row->line);
            const uint32_t first = (uint32_t)(function - info->entries) + 1u;
            for (uint32_t i = first; i < function->after; i += 1)
            {
                const TapeDebugEntry* const entry = &info->entries[i];
                // In scope: every block around it has the address, and it is declared by the frame's line.
                bool inside = entry->tag == TAPE_DEBUG_PARAMETER || (entry->tag == TAPE_DEBUG_VARIABLE && (entry->file != row->file || entry->line <= row->line));
                for (uint32_t parent = entry->parent; inside && parent != (uint32_t)(function - info->entries); parent = info->entries[parent].parent)
                {
                    const TapeDebugEntry* const block = &info->entries[parent];
                    inside = block->tag == TAPE_DEBUG_BLOCK && address >= block->low && address - block->low < block->high;
                }
                if (inside)
                {
                    tape_debug_print_object(text, info, entry, frame[0], homes);
                }
            }
            // The registers this function saved for its caller: below its base, in the order its prologue pushed them
            // (the pushes the generator dropped are nops). A debugger reads the same from the function's CFI rows.
            uint8_t code[14] = { 0 };
            bool pushed = tape_debug_peek(code, function->low, sizeof(code)) && memcmp(code, "\x55\x48\x89\xe5", 4) == 0;
            uint32_t at = 4;
            for (uint32_t k = 0; k < 5 && pushed; k += 1)
            {
                const uint32_t length = k == 0 ? 1u : 2u;
                pushed = memcmp(code + at, tape_debug_home_pushes + 2u * k, length) == 0;
                homes[tape_debug_home_registers[k]] = pushed ? frame[0] - 8u * (k + 1u) : homes[tape_debug_home_registers[k]];
                at += length;
            }
            // The caller's frame: where this one's base points.
            walking = tape_debug_peek(frame, frame[0], 16);
            depth += 1;
        }
    }
    if (info != NULL)
    {
        tape_debug_print(text, "  the unit's\n");
        for (uint32_t i = 1; i < info->entry_count; i = info->entries[i].after)
        {
            if (info->entries[i].tag == TAPE_DEBUG_VARIABLE)
            {
                tape_debug_print_object(text, info, &info->entries[i], 0, homes);
            }
        }
    }
}

// What the program calls (its probe's address): rbx and r12 to r15 as its code left them, pushed in that order below a
// frame of the entry's own, then tape_debug_probe with the marked line (rdi, untouched) and their address.
static __attribute__((naked, noinline)) void tape_debug_probe_entry(int64_t marked __attribute__((unused)))
{
    __asm__("pushq %%rbp\n\t"
            "movq %%rsp, %%rbp\n\t"
            "pushq %%r15\n\t"
            "pushq %%r14\n\t"
            "pushq %%r13\n\t"
            "pushq %%r12\n\t"
            "pushq %%rbx\n\t"
            "movq %%rsp, %%rsi\n\t"
            "subq $8, %%rsp\n\t"
            "call %P0\n\t"
            "addq $8, %%rsp\n\t"
            "popq %%rbx\n\t"
            "popq %%r12\n\t"
            "popq %%r13\n\t"
            "popq %%r14\n\t"
            "popq %%r15\n\t"
            "popq %%rbp\n\t"
            "ret\n\t"
            :
            : "i"(tape_debug_probe));
}

// Each function's rows' lines in their order, the row where its body starts marked: where the generator said the
// lines' code is.
static void tape_debug_print_rows(TapeDebugText* text, const TapeDebugInfo* info)
{
    for (uint32_t i = 1; i < info->entry_count; i = info->entries[i].after)
    {
        const TapeDebugEntry* const entry = &info->entries[i];
        if (entry->tag == TAPE_DEBUG_FUNCTION)
        {
            tape_debug_print(text, "rows of %s:", entry->name);
            for (uint32_t r = 0; r < info->row_count; r += 1)
            {
                const TapeDebugRow* const row = &info->rows[r];
                if (row->address >= entry->low && row->address - entry->low < entry->high)
                {
                    tape_debug_print(text, " %s%s%u", row->file != 0 ? tape_debug_file_name(info->files[row->file]) : "", row->file != 0 ? ":" : "", row->line);
                    tape_debug_print(text, row->body ? "^" : "");
                }
            }
            tape_debug_print(text, "\n");
        }
    }
}

// The unit's typedefs, records and enums as its entries have them, a line each, a child under its parent: a typedef
// with what it names, a record with its members and with the types its members' declarations defined inside it, an
// enum with its enumerators. (What a reader that takes a record's members from its entry's subtree sees.)
static void tape_debug_print_types(TapeDebugText* text, const TapeDebugInfo* info)
{
    tape_debug_print(text, "types:\n");
    uint32_t i = 1;
    while (i < info->entry_count)
    {
        const TapeDebugEntry* const entry = &info->entries[i];
        uint32_t depth = 1;
        for (uint32_t parent = entry->parent; parent != 0; parent = info->entries[parent].parent)
        {
            depth += 1;
        }
        bool inside = false;
        switch (entry->tag)
        {
            case TAPE_DEBUG_TYPEDEF:
                tape_debug_print(text, "%*stypedef %s = ", (int)(depth * 2u), "", entry->name != NULL ? entry->name : "?");
                tape_debug_print_items(text, info, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->type });
                // (One of the compiler's own is declared nowhere, and its entry says nothing of where.)
                if (entry->declared)
                {
                    tape_debug_print(text, ", line %u", entry->line);
                }
                tape_debug_print(text, "\n");
                break;
            case TAPE_DEBUG_STRUCTURE:
            case TAPE_DEBUG_UNION:
            case TAPE_DEBUG_ENUMERATION:
                tape_debug_print(text, "%*s", (int)(depth * 2u), "");
                tape_debug_print_items(text, info, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->offset });
                tape_debug_print(text, entry->declaration ? ", declared\n" : ", %llu bytes\n", (unsigned long long)entry->size);
                inside = true;
                break;
            case TAPE_DEBUG_MEMBER:
                tape_debug_print(text, "%*s%s: ", (int)(depth * 2u), "", entry->name != NULL ? entry->name : "<anonymous>");
                tape_debug_print_items(text, info, (TapeDebugItem){ .kind = TAPE_DEBUG_ITEM_TYPE, .type = entry->type });
                if (entry->bits != 0)
                {
                    tape_debug_print(text, " at bit %llu, %llu bits\n", (unsigned long long)entry->at, (unsigned long long)entry->bits);
                }
                else
                {
                    tape_debug_print(text, " at %llu\n", (unsigned long long)entry->at);
                }
                break;
            case TAPE_DEBUG_ENUMERATOR:
                tape_debug_print(text, "%*s%s = %lld\n", (int)(depth * 2u), "", entry->name != NULL ? entry->name : "?", (long long)entry->value);
                break;
            default:
                break;
        }
        // (Anything else is passed with what is under it: a function's objects, an array's bounds.)
        i = inside ? i + 1u : entry->after;
    }
}

typedef struct TapeDebugCase TapeDebugCase;
struct TapeDebugCase
{
    const char* name;
    bool own_lines;            // the unit's lines are the file's own: tape_debug_check's `source`
    bool types;                // the frozen text has the unit's types too (tape_debug_print_types)
    int64_t expected;          // what run returns
    const char* source;
    const char* seen;          // what the probes must read, then each function's rows, then the types where asked
};

static const TapeDebugCase tape_debug_cases[] = {
#include "buster/compiler/c_tape_debug_test_cases.inc"
};

// One compile of the source file by the path with -g (tape_test_compile's request).
static int tape_debug_compile(const TapeTestPaths* paths, uint32_t window_tokens, uint32_t segment_tokens, const char** bail)
{
    const CTapeRequest request = {
        .input_path = paths->source,
        .output_path = paths->object,
        .directories = tape_test_directories,
        .directory_count = tape_test_directory_count,
        .directory_system = tape_test_directory_system,
        .predefines_text = "",
        .predefines_length = 0,
        .pic = false,
        .unwind_tables = true,
        .quiet = true,
        .release = true,
        .raw_strings = 1,
        .trigraphs = false,
        .tape_pipe = tape_test_pipe,
        .tape_pipe_thread = tape_test_pipe_thread,
        .out_bail_reason = bail,
        .assemble = c_tape_assemble,
    };
    *bail = NULL;
    (void)unlink(paths->object);
    return c_tape_compile_g(&request, window_tokens, segment_tokens);
}

// llvm-dwarfdump --verify of the object: no error, and nothing it warns of. (Its output goes to a file beside the
// object, read for the two words.)
static bool tape_debug_verify(const TapeTestPaths* paths, const char* name)
{
    char output[600];
    const int length = snprintf(output, sizeof(output), "%s.verify", paths->object);
    bool ok = length > 0 && (size_t)length < sizeof(output);
    posix_spawn_file_actions_t actions;
    if (ok && posix_spawn_file_actions_init(&actions) == 0)
    {
        char tool[] = "llvm-dwarfdump";
        char option[] = "--verify";
        char object[512];
        memcpy(object, paths->object, sizeof(object));
        char* const arguments[] = { tool, option, object, NULL };
        pid_t child = 0;
        int status = -1;
        ok = posix_spawn_file_actions_addopen(&actions, 1, output, O_WRONLY | O_CREAT | O_TRUNC, 0600) == 0 && posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 &&
             posix_spawnp(&child, tool, &actions, NULL, arguments, environ) == 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        (void)posix_spawn_file_actions_destroy(&actions);
        uint64_t size = 0;
        uint8_t* const said = tape_test_read(output, &size);
        const bool clean = said != NULL && memmem(said, (size_t)size, "No errors.", 10) != NULL && memmem(said, (size_t)size, "warning:", 8) == NULL && memmem(said, (size_t)size, "error:", 6) == NULL;
        if (!ok || !clean)
        {
            fprintf(stderr, "test-tape: %s: llvm-dwarfdump --verify %s\n", name, !ok ? "did not run, or found errors" : "has an error or a warning");
        }
        ok = ok && clean;
        free(said);
        (void)unlink(output);
    }
    return ok;
}

// The source compiled with -g and the front on a thread of its own, at the given window sizes, twice: as asked, where a
// unit that ends in its first window starts no thread, and with the thread from the first window
// (tape_test_pipe_thread): whether both objects are the given bytes, with a message printed where one isn't.
static bool tape_debug_piped(const TapeTestPaths* paths, const char* name, uint32_t window_tokens, uint32_t segment_tokens, const uint8_t* object, uint64_t size)
{
    bool same = true;
    for (uint32_t forced = 0; forced < 2 && same; forced += 1)
    {
        const char* bail = NULL;
        uint64_t other_size = 0;
        tape_test_pipe = true;
        tape_test_pipe_thread = forced != 0;
        const int status = tape_debug_compile(paths, window_tokens, segment_tokens, &bail);
        tape_test_pipe_thread = false;
        tape_test_pipe = false;
        uint8_t* const other = status == 0 ? tape_test_read(paths->object, &other_size) : NULL;
        same = other != NULL && other_size == size && memcmp(other, object, (size_t)size) == 0;
        if (!same)
        {
            fprintf(stderr, "test-tape: %s: with -g, the front on a thread of its own%s, windows of %u tokens and segments of %u, the path answered %d (%s) and its object differs\n", name,
                    forced != 0 ? " (forced)" : "", window_tokens, segment_tokens, status, bail != NULL ? bail : "no reason");
        }
        free(other);
    }
    return same;
}

// A program with -g: compiled at each window size, on one thread and with the front on a thread of its own, to the
// same bytes, the plain object but for its debug sections (where `plain` is given), its debug sections as
// tape_debug_check wants them; loaded with them read (`info`, which the caller releases with the program). `source`
// as tape_debug_check takes it.
static uint8_t* tape_debug_object(const TapeTestPaths* paths, const char* name, const uint8_t* plain, uint64_t plain_size, const char* source, bool verify, uint64_t* size, TapeTestProgram* program,
                                  TapeDebugInfo* info)
{
    const char* bail = NULL;
    uint8_t* object = NULL;
    memset(program, 0, sizeof(*program));
    memset(info, 0, sizeof(*info));
    const int status = tape_debug_compile(paths, 0, 0, &bail);
    if (status != 0)
    {
        fprintf(stderr, "test-tape: %s: with -g the path answered %d (%s)\n", name, status, bail != NULL ? bail : "no reason");
    }
    else
    {
        object = tape_test_read(paths->object, size);
    }
    bool ok = object != NULL && (!verify || tape_debug_verify(paths, name));
    ok = ok && tape_debug_piped(paths, name, 0, 0, object, *size);
    for (uint32_t w = 0; w < sizeof(tape_test_windows) / sizeof(tape_test_windows[0]) && ok; w += 1)
    {
        uint64_t other_size = 0;
        const int other_status = tape_debug_compile(paths, tape_test_windows[w][0], tape_test_windows[w][1], &bail);
        uint8_t* const other = other_status == 0 ? tape_test_read(paths->object, &other_size) : NULL;
        ok = other != NULL && other_size == *size && memcmp(other, object, (size_t)other_size) == 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: %s: with -g, windows of %u tokens and segments of %u the path answered %d (%s) and its object differs\n", name, tape_test_windows[w][0], tape_test_windows[w][1], other_status,
                    bail != NULL ? bail : "no reason");
        }
        ok = ok && tape_debug_piped(paths, name, tape_test_windows[w][0], tape_test_windows[w][1], object, *size);
        free(other);
    }
    const char* why = NULL;
    if (ok && plain != NULL && !tape_debug_same(plain, plain_size, object, *size, &why))
    {
        fprintf(stderr, "test-tape: %s: with -g: %s\n", name, why != NULL ? why : "the object is not the plain one with debug sections");
        ok = false;
    }
    if (ok && !tape_test_load(object, *size, program, &why))
    {
        fprintf(stderr, "test-tape: %s: with -g: %s\n", name, why != NULL ? why : "the object could not be loaded");
        ok = false;
    }
    if (ok && !(tape_debug_read(object, *size, program, info) && tape_debug_check(info, object, *size, source)))
    {
        fprintf(stderr, "test-tape: %s: with -g: %s\n", name, info->why != NULL ? info->why : "the debug sections can't be read");
        ok = false;
    }
    if (!ok)
    {
        free(object);
        object = NULL;
    }
    return object;
}

// Whether a unit's lines are its file's own: it has no #line, includes nothing and expands no macro of its own
// (a macro's body may declare a name where the name isn't written).
static bool tape_debug_own_lines(const char* source)
{
    return strstr(source, "#line") == NULL && strstr(source, "#include") == NULL && strstr(source, "#define") == NULL && strstr(source, "# ") == NULL;
}

// The -g tests. `plains` are the run tests' programs; returns how many programs passed, or UINT32_MAX after a failure.
static __attribute__((no_sanitize("function"))) uint32_t tape_debug_tests(const TapeTestPaths* paths, bool verify)
{
    bool ok = true;
    uint32_t passed = 0;
    for (uint32_t i = 0; i < sizeof(tape_test_cases) / sizeof(tape_test_cases[0]) && ok; i += 1)
    {
        const TapeTestCase* const test = &tape_test_cases[i];
        const char* bail = NULL;
        uint64_t plain_size = 0;
        uint64_t size = 0;
        TapeTestProgram program = { 0 };
        TapeDebugInfo info = { 0 };
        uint8_t* source_bytes = NULL;
        const char* const source = tape_test_case_source(test, &source_bytes);
        uint8_t* const plain = source != NULL && tape_test_write(paths->source, source, strlen(source)) && tape_test_compile(paths, 0, 0, &bail) == 0 ? tape_test_read(paths->object, &plain_size) : NULL;
        uint8_t* const object = plain != NULL ? tape_debug_object(paths, test->name, plain, plain_size, tape_debug_own_lines(source) ? source : NULL, verify, &size, &program, &info) : NULL;
        ok = object != NULL;
        if (ok)
        {
            int64_t result = program.run(test->argument);
            BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
            ok = result == test->expected;
            if (!ok)
            {
                fprintf(stderr, "test-tape: %s: with -g, run(%lld) is %lld, expected %lld\n", test->name, (long long)test->argument, (long long)result, (long long)test->expected);
            }
        }
        tape_debug_release(&info);
        tape_test_unload(&program);
        free(object);
        free(plain);
        free(source_bytes);
        passed += ok ? 1u : 0u;
    }
    const uint64_t capacity = UINT64_C(1) << 20;
    char* const seen = (char*)malloc((size_t)capacity);
    ok = ok && seen != NULL;
    for (uint32_t i = 0; i < sizeof(tape_debug_cases) / sizeof(tape_debug_cases[0]) && ok; i += 1)
    {
        const TapeDebugCase* const test = &tape_debug_cases[i];
        uint64_t size = 0;
        TapeTestProgram program;
        TapeDebugInfo info;
        uint8_t* const object = tape_test_write(paths->source, test->source, strlen(test->source)) ? tape_debug_object(paths, test->name, NULL, 0, test->own_lines ? test->source : NULL, verify, &size, &program, &info) : NULL;
        ok = object != NULL;
        if (ok)
        {
            // The program runs with the probe's address as its argument, and calls it from the lines it marks.
            tape_debug_stopped = &info;
            tape_debug_seen = (TapeDebugText){ .bytes = seen, .capacity = capacity - 1u };
            tape_debug_probe_why = NULL;
            tape_debug_stack_top = (uint64_t)(uintptr_t)__builtin_frame_address(0);
            void (* const probe)(int64_t) = tape_debug_probe_entry;
            int64_t hook = 0;
            memcpy(&hook, &probe, sizeof(probe));
            int64_t result = program.run(hook);
            BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
            tape_debug_stopped = NULL;
            tape_debug_print_rows(&tape_debug_seen, &info);
            if (test->types)
            {
                tape_debug_print_types(&tape_debug_seen, &info);
            }
            seen[tape_debug_seen.used] = '\0';
            if (tape_debug_probe_why != NULL || result != test->expected)
            {
                fprintf(stderr, "test-tape: %s: %s (run returned %lld, expected %lld)\n", test->name, tape_debug_probe_why != NULL ? tape_debug_probe_why : "the program's result is not the frozen one", (long long)result,
                        (long long)test->expected);
                ok = false;
            }
            else if (getenv("BUSTER_TEST_TAPE_DEBUG_PRINT") != NULL)
            {
                // (To freeze a text again: what was read, for every program.)
                printf("%s:\n%s", test->name, seen);
            }
            else if (strcmp(seen, test->seen) != 0)
            {
                fprintf(stderr, "test-tape: %s: the probes read something else than the frozen text. They read:\n%s", test->name, seen);
                ok = false;
            }
        }
        tape_debug_release(&info);
        tape_test_unload(&program);
        free(object);
        passed += ok ? 1u : 0u;
    }
    free(seen);
    return ok ? passed : UINT32_MAX;
}
