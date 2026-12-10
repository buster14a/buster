// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -S (#3817's step 2): the object the tape path made of a unit (c_tape_elf.c), printed as the text an
// assembler makes that object of again. Where the full pipeline's -S prints its symbolic view (assembly_output.c), the
// tape path has none: it writes bytes and relocations as it goes. This writer reads them back from the finished ELF
// file (CTapeRequest.object_sink hands it over in place of the file) and prints, section by section, in the file's
// order:
//   - each section's directive with its flags and type, and its alignment (`.p2align`);
//   - each symbol the section defines, at its offset, with its binding, visibility, type and size (`.globl`, `.weak`,
//     `.hidden`, `.protected`, `.type`, `.size`), and each section's symbol as a local label (`.Lbuster.s` and its
//     number), which relocations against the section name;
//   - code through the disassembler (x86_64_disassembler.c): each record in the sink's AT&T syntax
//     (assembly_instruction), a relocated field as its symbol and addend, a branch without a relocation to the label of
//     the record it reaches (`.Lbuster.` section `.` record), and int3's padding to a function as `.p2align 4, 0xcc`;
//   - data as rows of bytes (the sink's AVX-512 kernel), strings as `.string`, zero-fill as `.zero`, and relocated
//     fields as `.quad`, `.long` (`-.` for a PC-relative one) or `.reloc` and the field's bytes;
//   - `.comment` as `.ident`, and the symbols the unit names without defining them (`.globl`, `.weak`).
//
// It prints only what assembles back to the same bytes, its own check: each record the decoder reads is encoded again
// (x86_encode) and must give its bytes, else the record is printed as bytes, `.byte`, after a comment naming it, as is
// a record an assembler encodes otherwise whatever it is written as (assembly_escaped, and the register-to-register
// direction GNU as spells {load} or {store}, which clang doesn't take), and a branch to a place that is no record's
// start. A relocation that isn't on a field the record spells is printed with the record's bytes around it.
// What the writer can't print at all (a relocation type it doesn't know, two symbols of one name, a name of a local
// label's) it leaves, as the path leaves a unit, to the full pipeline: tape_assembly_print's ASSEMBLY_UNSUPPORTED, with
// the reason.
//
// `test-tape --assembly` (c_tape_assembly_test.c) holds every unit the path writes to it: clang's object of the text
// must have the sections' bytes, the symbols and the relocations of the path's own -c object. docs/commands/driver.md's
// "-S" and docs/tape-path.md say more.

#include <elf.h>

// The ELF relocation types the writer prints, and the sink's kind for those an instruction's field spells (0: none).
typedef struct TapeAssemblyType TapeAssemblyType;
struct TapeAssemblyType
{
    const char* name;
    uint8_t width;
    uint8_t kind;
};

#define BUSTER_TAPE_ASSEMBLY_TYPES 43u

static const TapeAssemblyType tape_assembly_types[BUSTER_TAPE_ASSEMBLY_TYPES] = {
    [R_X86_64_64] = { "R_X86_64_64", 8, BUSTER_LINK_FIXUP_ABS64 },
    [R_X86_64_PC32] = { "R_X86_64_PC32", 4, BUSTER_LINK_FIXUP_PC32 },
    [R_X86_64_PLT32] = { "R_X86_64_PLT32", 4, BUSTER_LINK_FIXUP_CALL },
    [R_X86_64_GOTPCREL] = { "R_X86_64_GOTPCREL", 4, BUSTER_LINK_FIXUP_GOTPCREL },
    [R_X86_64_32] = { "R_X86_64_32", 4, BUSTER_LINK_FIXUP_ABS32 },
    [R_X86_64_32S] = { "R_X86_64_32S", 4, BUSTER_LINK_FIXUP_ABS32S },
    [R_X86_64_DTPOFF64] = { "R_X86_64_DTPOFF64", 8, BUSTER_LINK_FIXUP_DTPOFF64 },
    [R_X86_64_TPOFF64] = { "R_X86_64_TPOFF64", 8, BUSTER_LINK_FIXUP_TPOFF64 },
    [R_X86_64_TLSGD] = { "R_X86_64_TLSGD", 4, BUSTER_LINK_FIXUP_TLSGD },
    [R_X86_64_TLSLD] = { "R_X86_64_TLSLD", 4, BUSTER_LINK_FIXUP_TLSLD },
    [R_X86_64_DTPOFF32] = { "R_X86_64_DTPOFF32", 4, BUSTER_LINK_FIXUP_DTPOFF32 },
    [R_X86_64_GOTTPOFF] = { "R_X86_64_GOTTPOFF", 4, BUSTER_LINK_FIXUP_GOTTPOFF },
    [R_X86_64_TPOFF32] = { "R_X86_64_TPOFF32", 4, BUSTER_LINK_FIXUP_TPOFF32 },
    [R_X86_64_PC64] = { "R_X86_64_PC64", 8, BUSTER_LINK_FIXUP_PC64 },
    [R_X86_64_SIZE32] = { "R_X86_64_SIZE32", 4, 0 },
    [R_X86_64_SIZE64] = { "R_X86_64_SIZE64", 8, 0 },
    [R_X86_64_GOTPCRELX] = { "R_X86_64_GOTPCRELX", 4, BUSTER_LINK_FIXUP_CALL_GOT },
    [R_X86_64_REX_GOTPCRELX] = { "R_X86_64_REX_GOTPCRELX", 4, BUSTER_LINK_FIXUP_LOAD_GOT },
};

// A relocation of a section: its field's offset, its symbol's number, its type and its addend.
typedef struct TapeAssemblyReloc TapeAssemblyReloc;
struct TapeAssemblyReloc
{
    uint64_t offset;
    int64_t addend;
    uint32_t symbol;
    uint32_t type;
};

// The object as the writer reads it: its sections' headers and names, its symbols and their names (the fake link the
// sink's naming reads: a symbol's number is its name's), and what the walk keeps.
typedef struct TapeAssembly TapeAssembly;
struct TapeAssembly
{
    const uint8_t* object;
    uint64_t size;
    const Elf64_Shdr* headers;
    uint32_t section_count;
    const char* section_names;
    uint64_t section_names_size;
    const Elf64_Sym* symbols;
    uint32_t symbol_count;
    const char* strings;
    uint64_t strings_size;
    // Each section's relocation section (0: none).
    uint32_t* relocations;
    // The defined symbols, by section and offset, and where each section's start in that order.
    uint32_t* defined;
    uint32_t* defined_begin;
    Link link;
    AssemblyNames names;
    const char* reason;
};

// A defined symbol's place, for its order: its section, offset and number.
typedef struct TapeAssemblyPlace TapeAssemblyPlace;
struct TapeAssemblyPlace
{
    uint64_t value;
    uint32_t section;
    uint32_t symbol;
};

static int tape_assembly_by_place(const void* left, const void* right)
{
    const TapeAssemblyPlace* x = (const TapeAssemblyPlace*)left;
    const TapeAssemblyPlace* y = (const TapeAssemblyPlace*)right;
    return x->section != y->section ? (x->section < y->section ? -1 : 1) : x->value != y->value ? (x->value < y->value ? -1 : 1) :
           x->symbol != y->symbol ? (x->symbol < y->symbol ? -1 : 1) : 0;
}

static int tape_assembly_by_offset(const void* left, const void* right)
{
    const TapeAssemblyReloc* a = (const TapeAssemblyReloc*)left;
    const TapeAssemblyReloc* b = (const TapeAssemblyReloc*)right;
    return a->offset != b->offset ? (a->offset < b->offset ? -1 : 1) : 0;
}

// A section's name, or NULL where its index into .shstrtab isn't one.
static const char* tape_assembly_section_name(const TapeAssembly* assembly, uint32_t section)
{
    const uint32_t at = assembly->headers[section].sh_name;
    return at < assembly->section_names_size && memchr(assembly->section_names + at, 0, assembly->section_names_size - at) != NULL ? assembly->section_names + at : NULL;
}

// Reads the object's headers, sections, symbols and names; false, with the reason, where it isn't a relocatable x86-64
// file whose tables lie within it, or where a name would print ambiguously.
static bool tape_assembly_read(TapeAssembly* assembly, Arena* scratch)
{
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)assembly->object;
    bool ok = assembly->size >= sizeof(Elf64_Ehdr) && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 &&
              header->e_type == ET_REL && header->e_machine == EM_X86_64 && header->e_shentsize == sizeof(Elf64_Shdr) && header->e_shnum != 0 &&
              header->e_shoff <= assembly->size && (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= assembly->size - header->e_shoff &&
              header->e_shoff % 8 == 0 && header->e_shstrndx < header->e_shnum;
    assembly->headers = ok ? (const Elf64_Shdr*)(assembly->object + header->e_shoff) : NULL;
    assembly->section_count = ok ? header->e_shnum : 0;
    for (uint32_t s = 1; ok && s < assembly->section_count; s += 1)
    {
        const Elf64_Shdr* section = assembly->headers + s;
        ok = section->sh_type == SHT_NOBITS || (section->sh_offset <= assembly->size && section->sh_size <= assembly->size - section->sh_offset);
        ok = ok && (section->sh_addralign & (section->sh_addralign - 1)) == 0;
    }
    if (ok)
    {
        const Elf64_Shdr* names = assembly->headers + header->e_shstrndx;
        assembly->section_names = (const char*)assembly->object + names->sh_offset;
        assembly->section_names_size = names->sh_size;
    }
    uint32_t symbol_section = 0;
    for (uint32_t s = 1; ok && s < assembly->section_count; s += 1)
    {
        symbol_section = assembly->headers[s].sh_type == SHT_SYMTAB ? s : symbol_section;
        ok = tape_assembly_section_name(assembly, s) != NULL;
    }
    ok = ok && symbol_section != 0 && assembly->headers[symbol_section].sh_entsize == sizeof(Elf64_Sym) &&
         assembly->headers[symbol_section].sh_offset % 8 == 0 && assembly->headers[symbol_section].sh_link < assembly->section_count &&
         assembly->headers[assembly->headers[symbol_section].sh_link].sh_type == SHT_STRTAB;
    if (ok)
    {
        const Elf64_Shdr* table = assembly->headers + symbol_section;
        const Elf64_Shdr* strings = assembly->headers + table->sh_link;
        assembly->symbols = (const Elf64_Sym*)(assembly->object + table->sh_offset);
        assembly->symbol_count = (uint32_t)(table->sh_size / sizeof(Elf64_Sym));
        assembly->strings = (const char*)assembly->object + strings->sh_offset;
        assembly->strings_size = strings->sh_size;
        ok = assembly->symbol_count != 0 && assembly->strings_size != 0 && assembly->strings[assembly->strings_size - 1] == 0;
    }
    assembly->reason = ok ? NULL : "an object the -S writer can't read";

    // The relocation sections, by the section they relocate.
    assembly->relocations = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, assembly->section_count) : NULL;
    if (assembly->relocations != NULL)
    {
        memset(assembly->relocations, 0, (uint64_t)assembly->section_count * sizeof(uint32_t));
    }
    for (uint32_t s = 1; ok && s < assembly->section_count; s += 1)
    {
        const Elf64_Shdr* section = assembly->headers + s;
        if (section->sh_type == SHT_RELA && section->sh_size != 0)
        {
            ok = section->sh_info != 0 && section->sh_info < assembly->section_count && section->sh_link == symbol_section &&
                 section->sh_entsize == sizeof(Elf64_Rela) && section->sh_offset % 8 == 0 && assembly->relocations[section->sh_info] == 0;
            assembly->relocations[section->sh_info] = ok ? s : 0;
            assembly->reason = ok ? NULL : "a relocation section the -S writer can't read";
        }
        else if (section->sh_type == SHT_REL || section->sh_type == SHT_GROUP || section->sh_type == SHT_SYMTAB_SHNDX)
        {
            ok = false;
            assembly->reason = "a section the -S writer doesn't print (REL, a group or extended indices)";
        }
    }

    // The fake link the sink's naming reads (assembly_name), and the names' table of uses: each symbol's own name, but
    // a section's, whose label is `.Lbuster.s` and its number.
    Link* link = &assembly->link;
    const uint32_t count = assembly->symbol_count;
    link->names.bytes = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, const uint8_t*, count) : NULL;
    link->names.length = link->names.bytes != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count) : NULL;
    link->symbols.name = link->names.length != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, NameId, count) : NULL;
    assembly->names.own = link->symbols.name != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, count) : NULL;
    uint32_t slots = 16;
    while (slots < 2u * (uint64_t)count && slots < (UINT32_C(1) << 31))
    {
        slots *= 2;
    }
    uint32_t* table = assembly->names.own != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots) : NULL;
    if (ok && table == NULL)
    {
        ok = false;
        assembly->reason = "no memory for the object's tables";
    }
    if (ok)
    {
        memset(table, 0, (uint64_t)slots * sizeof(uint32_t));
        link->symbols.count = count;
        link->names.count = count;
    }
    const uint64_t prefix = 2;
    for (uint32_t s = 0; ok && s < count; s += 1)
    {
        const Elf64_Sym* symbol = assembly->symbols + s;
        const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
        ok = symbol->st_name < assembly->strings_size;
        const char* name = ok ? assembly->strings + symbol->st_name : "";
        const uint64_t length = strlen(name);
        const bool own = s != 0 && type != STT_SECTION && type != STT_FILE;
        // (The source's STT_FILE, #4738, is the first local, absolute: `.file`'s, which tape_assembly_print writes first.)
        const bool file = type == STT_FILE && s == 1u && symbol->st_shndx == SHN_ABS && ELF64_ST_BIND(symbol->st_info) == STB_LOCAL;
        link->names.bytes[s] = (const uint8_t*)name;
        link->names.length[s] = (uint32_t)length;
        link->symbols.name[s] = s;
        assembly->names.own[s] = own ? 1 : 0;
        // A symbol the writer prints: a name of its own on one line, not a local label's (which the assembler would keep
        // out of the symbol table), and one symbol's alone.
        ok = ok && (!own || (length != 0 && length < UINT32_MAX && !(length >= prefix && name[0] == '.' && name[1] == 'L') && memchr(name, '\n', length) == NULL));
        // (A common symbol, -fcommon's (#4251), is an object's that `.comm` makes: of the global binding, its alignment
        // a power of two.)
        const bool common = symbol->st_shndx == SHN_COMMON && type == STT_OBJECT && ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL && symbol->st_value != 0 &&
                            (symbol->st_value & (symbol->st_value - 1u)) == 0 && symbol->st_value <= UINT32_MAX;
        ok = ok && (type != STT_FILE || file) && type != STT_COMMON && (symbol->st_shndx < SHN_LORESERVE || type == STT_SECTION || common || file);
        ok = ok && (symbol->st_shndx == SHN_UNDEF || symbol->st_shndx < assembly->section_count || common || file);
        ok = ok && (s == 0 || ELF64_ST_BIND(symbol->st_info) == STB_LOCAL || ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL || ELF64_ST_BIND(symbol->st_info) == STB_WEAK);
        assembly->reason = ok ? NULL : "a symbol the -S writer doesn't print (a local label's name, one with a line break, a file's, a common or absolute one)";
        if (ok && own)
        {
            uint32_t slot = (uint32_t)link_hash((const uint8_t*)name, length) & (slots - 1);
            while (table[slot] != 0 && strcmp(assembly->strings + assembly->symbols[table[slot]].st_name, name) != 0)
            {
                slot = (slot + 1) & (slots - 1);
            }
            ok = table[slot] == 0;
            table[slot] = s;
            assembly->reason = ok ? NULL : "two symbols of one name";
        }
    }

    // The defined symbols by section and offset.
    assembly->defined = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, count) : NULL;
    assembly->defined_begin = assembly->defined != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)assembly->section_count + 1) : NULL;
    if (ok && assembly->defined_begin == NULL)
    {
        ok = false;
        assembly->reason = "no memory for the object's tables";
    }
    TapeAssemblyPlace* places = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, TapeAssemblyPlace, count) : NULL;
    if (ok && places == NULL)
    {
        ok = false;
        assembly->reason = "no memory for the object's tables";
    }
    if (ok)
    {
        uint32_t defined = 0;
        for (uint32_t s = 1; s < count; s += 1)
        {
            const Elf64_Sym* symbol = assembly->symbols + s;
            if (symbol->st_shndx != SHN_UNDEF && symbol->st_shndx != SHN_COMMON && ELF64_ST_TYPE(symbol->st_info) != STT_SECTION)
            {
                places[defined] = (TapeAssemblyPlace){ .value = symbol->st_value, .section = symbol->st_shndx, .symbol = s };
                defined += 1;
            }
        }
        qsort(places, defined, sizeof(*places), tape_assembly_by_place);
        for (uint32_t d = 0; d < defined; d += 1)
        {
            assembly->defined[d] = places[d].symbol;
        }
        uint32_t at = 0;
        for (uint32_t s = 0; s <= assembly->section_count; s += 1)
        {
            while (at < defined && assembly->symbols[assembly->defined[at]].st_shndx < s)
            {
                at += 1;
            }
            assembly->defined_begin[s] = at;
        }
    }
    return ok;
}

// A section's relocations in offset order, on `scratch`; *count of them. False, with the reason, for one the writer
// doesn't print or one off the section.
static bool tape_assembly_relocations(TapeAssembly* assembly, uint32_t section, Arena* scratch, TapeAssemblyReloc** relocations, uint32_t* count)
{
    const uint32_t relocation_section = assembly->relocations[section];
    const Elf64_Shdr* header = assembly->headers + relocation_section;
    const uint64_t total = relocation_section != 0 ? header->sh_size / sizeof(Elf64_Rela) : 0;
    const Elf64_Rela* in = relocation_section != 0 ? (const Elf64_Rela*)(assembly->object + header->sh_offset) : NULL;
    TapeAssemblyReloc* out = total != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, TapeAssemblyReloc, total) : NULL;
    bool ok = total < UINT32_MAX && (total == 0 || out != NULL);
    assembly->reason = ok ? NULL : "no memory for the object's tables";
    bool ordered = true;
    const uint64_t size = assembly->headers[section].sh_size;
    for (uint64_t r = 0; ok && r < total; r += 1)
    {
        const uint32_t type = (uint32_t)ELF64_R_TYPE(in[r].r_info);
        const uint32_t symbol = (uint32_t)ELF64_R_SYM(in[r].r_info);
        const uint32_t width = type < BUSTER_TAPE_ASSEMBLY_TYPES ? tape_assembly_types[type].width : 0;
        ok = width != 0 && symbol != 0 && symbol < assembly->symbol_count && in[r].r_offset <= size && width <= size - in[r].r_offset;
        assembly->reason = ok ? NULL : "a relocation the -S writer doesn't print";
        out[r] = (TapeAssemblyReloc){
            .offset = in[r].r_offset,
            .addend = in[r].r_addend,
            .symbol = symbol,
            .type = type,
        };
        ordered = ordered && (r == 0 || out[r - 1].offset <= out[r].offset);
    }
    if (ok && !ordered)
    {
        qsort(out, total, sizeof(*out), tape_assembly_by_offset);
    }
    for (uint64_t r = 1; ok && r < total; r += 1)
    {
        ok = out[r - 1].offset + tape_assembly_types[out[r - 1].type].width <= out[r].offset;
        assembly->reason = ok ? NULL : "overlapping relocations";
    }
    *relocations = out;
    *count = (uint32_t)total;
    return ok;
}

// A symbol's attributes and label: its binding, visibility, type and size, then `name:`.
static void tape_assembly_label(AssemblyText* text, const TapeAssembly* assembly, uint32_t s)
{
    const Elf64_Sym* symbol = assembly->symbols + s;
    const uint8_t bind = ELF64_ST_BIND(symbol->st_info);
    const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
    const uint8_t visibility = ELF64_ST_VISIBILITY(symbol->st_other);
    static const char* const visibilities[4] = { NULL, "\t.internal ", "\t.hidden ", "\t.protected " };
    if (bind != STB_LOCAL)
    {
        BUSTER_ASSEMBLY_LITERAL_IF(text, bind == STB_WEAK, "\t.weak ");
        BUSTER_ASSEMBLY_LITERAL_IF(text, bind != STB_WEAK, "\t.globl ");
        assembly_name(text, &assembly->link, &assembly->names, s);
        BUSTER_ASSEMBLY_LITERAL(text, "\n");
    }
    if (visibility != STV_DEFAULT)
    {
        assembly_append(text, visibilities[visibility]);
        assembly_name(text, &assembly->link, &assembly->names, s);
        BUSTER_ASSEMBLY_LITERAL(text, "\n");
    }
    const char* kind = type == STT_FUNC ? ", @function\n" : type == STT_OBJECT ? ", @object\n" : type == STT_TLS ? ", @tls_object\n" :
                       type == STT_GNU_IFUNC ? ", @gnu_indirect_function\n" : NULL;
    if (kind != NULL)
    {
        BUSTER_ASSEMBLY_LITERAL(text, "\t.type ");
        assembly_name(text, &assembly->link, &assembly->names, s);
        assembly_append(text, kind);
    }
    if (symbol->st_size != 0)
    {
        BUSTER_ASSEMBLY_LITERAL(text, "\t.size ");
        assembly_name(text, &assembly->link, &assembly->names, s);
        BUSTER_ASSEMBLY_LITERAL(text, ", ");
        assembly_unsigned(text, symbol->st_size);
        BUSTER_ASSEMBLY_LITERAL(text, "\n");
    }
    assembly_name(text, &assembly->link, &assembly->names, s);
    BUSTER_ASSEMBLY_LITERAL(text, ":\n");
}

// A relocated field: `.quad` or `.long` of its symbol and addend (`-.` after a PC-relative one) where the field is zero
// and the directive makes its type, else `.reloc` of the type and the field's own bytes.
static void tape_assembly_field(AssemblyText* text, const TapeAssembly* assembly, const TapeAssemblyReloc* relocation, const uint8_t* field)
{
    const uint32_t type = relocation->type;
    const uint32_t width = tape_assembly_types[type].width;
    bool zero = true;
    for (uint32_t i = 0; i < width; i += 1)
    {
        zero = zero && field[i] == 0;
    }
    const bool directive = zero && (type == R_X86_64_64 || type == R_X86_64_32 || type == R_X86_64_PC32 || type == R_X86_64_PC64 ||
                                    type == R_X86_64_DTPOFF64 || type == R_X86_64_DTPOFF32);
    if (directive)
    {
        BUSTER_ASSEMBLY_LITERAL_IF(text, width == 8, "\t.quad ");
        BUSTER_ASSEMBLY_LITERAL_IF(text, width != 8, "\t.long ");
        assembly_name(text, &assembly->link, &assembly->names, relocation->symbol);
        BUSTER_ASSEMBLY_LITERAL_IF(text, type == R_X86_64_DTPOFF64 || type == R_X86_64_DTPOFF32, "@DTPOFF");
        assembly_addend(text, relocation->addend);
        BUSTER_ASSEMBLY_LITERAL_IF(text, type == R_X86_64_PC32 || type == R_X86_64_PC64, "-.");
        BUSTER_ASSEMBLY_LITERAL(text, "\n");
    }
    else
    {
        BUSTER_ASSEMBLY_LITERAL(text, "\t.reloc ., ");
        assembly_append(text, tape_assembly_types[type].name);
        BUSTER_ASSEMBLY_LITERAL(text, ", ");
        assembly_name(text, &assembly->link, &assembly->names, relocation->symbol);
        assembly_addend(text, relocation->addend);
        BUSTER_ASSEMBLY_LITERAL(text, "\n");
        assembly_plain_bytes(text, field, width);
    }
}

// A section's bytes from `at` to `end` with the relocated fields among them (from *cursor): rows of bytes, `.string`
// in a string section, `.zero` in a zero-fill one.
static void tape_assembly_bytes(AssemblyText* text, const TapeAssembly* assembly, const uint8_t* bytes, uint64_t at, uint64_t end, bool strings, bool zero_fill,
                                const TapeAssemblyReloc* relocations, uint32_t relocation_count, uint32_t* cursor)
{
    while (!text->full && at < end)
    {
        const bool field = *cursor < relocation_count && relocations[*cursor].offset < end;
        const uint64_t stop = field ? relocations[*cursor].offset : end;
        if (stop > at && zero_fill)
        {
            BUSTER_ASSEMBLY_LITERAL(text, "\t.zero ");
            assembly_unsigned(text, stop - at);
            BUSTER_ASSEMBLY_LITERAL(text, "\n");
        }
        else if (stop > at && strings)
        {
            assembly_strings(text, bytes + at, stop - at);
        }
        else if (stop > at)
        {
            assembly_plain_bytes(text, bytes + at, stop - at);
        }
        at = stop;
        if (field)
        {
            tape_assembly_field(text, assembly, relocations + *cursor, bytes + at);
            at += tape_assembly_types[relocations[*cursor].type].width;
            *cursor += 1;
        }
    }
}

// Whether a stretch from `at` to `stop` ends outside every relocated field from `cursor` on: a symbol inside a field
// is one the writer doesn't print.
static bool tape_assembly_whole_fields(const TapeAssemblyReloc* relocations, uint32_t relocation_count, uint32_t cursor, uint64_t stop)
{
    bool whole = true;
    for (uint32_t f = cursor; whole && f < relocation_count && relocations[f].offset < stop; f += 1)
    {
        whole = relocations[f].offset + tape_assembly_types[relocations[f].type].width <= stop;
    }
    return whole;
}

// The code's records, as the disassembler reads them and what the walk prints of each.
typedef struct TapeAssemblyCode TapeAssemblyCode;
struct TapeAssemblyCode
{
    X86Decoded* records;
    // Each record's state: TAPE_ASSEMBLY_*.
    uint8_t* state;
    // The record each branch reaches, at its own record's index, then the one each switch table entry reaches, at
    // count plus the entry's index among the tables' entries (UINT32_MAX: none); each record's displacement's and
    // immediate's relocation (UINT32_MAX: none); and the first symbol the section defines at each record's start (an
    // index of the assembly's `defined`, UINT32_MAX: none), a branch's name for its target.
    uint32_t* target;
    uint32_t* displacement;
    uint32_t* immediate;
    uint32_t* named;
    uint32_t count;
    // The switch tables inside the code (tape_assembly_dispatches): each one's offset, its entries' count (0: one
    // printed as its bytes) and its first entry's index among the tables' entries.
    uint32_t* tables;
    uint32_t* table_entries;
    uint32_t* table_first;
    uint32_t table_count;
};

// A record printed as an instruction (else as its bytes); one a branch reaches, whose label goes before it; one
// printed as its bytes under its spelling as a comment, which an assembler encodes otherwise ({load}'s direction,
// which clang doesn't take, and xchg's operands); and a spelled branch relative to its end without a relocation on its
// displacement, whose target tape_assembly_targets finds.
#define BUSTER_TAPE_ASSEMBLY_SPELLED 1u
#define BUSTER_TAPE_ASSEMBLY_TARGETED 2u
#define BUSTER_TAPE_ASSEMBLY_COMMENTED 4u
#define BUSTER_TAPE_ASSEMBLY_RELATIVE 8u

// Whether GNU as and clang encode the record's spelling differently: xchg between two registers, whose AT&T first
// operand GNU as puts in ModRM.reg and clang in ModRM.rm; and a 16-bit legacy form with a REP/REPE/REPNE or
// XACQUIRE/XRELEASE prefix, where GNU as and Buster's encoder put 66 before F2/F3 and clang puts F2/F3 before 66.
static bool tape_assembly_assemblers_differ(const X86Instruction* record, const X86FormDescription* form)
{
    const uint32_t opcode = assembly_opcode(form);
    const bool register_direct = (record->mode & BUSTER_X86_MODE_MEMORY) == 0 && form->rm != BUSTER_X86_OPERAND_NONE;
    const bool xchg = form->family == BUSTER_X86_FAMILY_LEGACY && form->opcode_bytes == 1 && (opcode == 0x86 || opcode == 0x87) && register_direct && record->reg != record->rm;
    const uint32_t second = (form->prefixes >> 8) & 0xffu;
    const bool prefixed_16 = form->family == BUSTER_X86_FAMILY_LEGACY && (form->prefixes & 0xffu) == 0x66u && (second == 0xf2u || second == 0xf3u) &&
                             strchr(form->mnemonic, ' ') != NULL;
    return xchg || prefixed_16;
}

// Tape's switch dispatch (c_tape_cc.c's tape_cc_switch_end): lea rcx, [rip + 9]; movsxd rax, dword [rcx + rax * 4];
// add rax, rcx; jmp rax, which the switch's table of offsets from itself follows in .text, after `cmp rax, range` and
// `ja` before it.
static const uint8_t tape_assembly_dispatch[16] = { 0x48, 0x8d, 0x0d, 0x09, 0x00, 0x00, 0x00, 0x48, 0x63, 0x04, 0x81, 0x48, 0x01, 0xc8, 0xff, 0xe0 };

// The offsets in the code where the dispatch's bytes are, 64 places a step: the decoder then reads up to each, so that
// it takes the table after one as the table and not as instructions. Returns their count (at most capacity).
static uint32_t tape_assembly_dispatches(const uint8_t* bytes, uint64_t size, uint32_t* places, uint32_t capacity)
{
    uint32_t count = 0;
    const __m512i lea = _mm512_set1_epi8(0x48);
    const __m512i opcode = _mm512_set1_epi8((char)0x8d);
    const __m512i modrm = _mm512_set1_epi8(0x0d);
    const __m512i displacement = _mm512_set1_epi8(0x09);
    const uint64_t starts = size >= sizeof(tape_assembly_dispatch) ? size - sizeof(tape_assembly_dispatch) + 1 : 0;
    for (uint64_t at = 0; at < starts; at += 64)
    {
        // Each place's first four bytes, read from four loads a byte apart, none past the section's end.
        const uint64_t left = starts - at;
        const __mmask64 live = left >= 64 ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), (uint32_t)left);
        __mmask64 found = _mm512_mask_cmpeq_epi8_mask(live, _mm512_maskz_loadu_epi8(live, bytes + at), lea);
        found = _mm512_mask_cmpeq_epi8_mask(found, _mm512_maskz_loadu_epi8(found, bytes + at + 1), opcode);
        found = _mm512_mask_cmpeq_epi8_mask(found, _mm512_maskz_loadu_epi8(found, bytes + at + 2), modrm);
        found = _mm512_mask_cmpeq_epi8_mask(found, _mm512_maskz_loadu_epi8(found, bytes + at + 3), displacement);
        while (found != 0 && count < capacity)
        {
            const uint64_t place = at + (uint64_t)__builtin_ctzll(found);
            places[count] = (uint32_t)place;
            count += memcmp(bytes + place, tape_assembly_dispatch, sizeof(tape_assembly_dispatch)) == 0 ? 1u : 0u;
            found &= found - 1;
        }
    }
    return count;
}

// Whether the two records before `count` are a dispatch's bound, `cmp rax, range` (or eax's) and `ja`, ending at `at`;
// its range in *range.
static bool tape_assembly_dispatch_bound(const X86Decoded* records, uint32_t count, uint64_t at, uint64_t* range)
{
    bool bound = count >= 2 && (uint64_t)records[count - 1].offset + records[count - 1].length == at &&
                 records[count - 2].offset + records[count - 2].length == records[count - 1].offset;
    if (bound)
    {
        const X86Instruction* compare = &records[count - 2].instruction;
        const X86FormDescription* compare_form = x86_form_description(compare->form);
        const X86FormDescription* jump_form = x86_form_description(records[count - 1].instruction.form);
        bound = strcmp(compare_form->mnemonic, "cmp") == 0 && compare_form->syntax == X86_SYNTAX_RM_IMM && (compare->mode & BUSTER_X86_MODE_MEMORY) == 0 &&
                compare->rm == 0 && compare->immediate >= 0 && jump_form->syntax == X86_SYNTAX_REL && strcmp(jump_form->mnemonic, "ja") == 0;
        *range = bound ? (uint64_t)compare->immediate : 0;
    }
    return bound;
}

// The cursors of tape_assembly_merge, each over its part of the sorted targets, so that their chains of loads, compares
// and counts overlap.
#define BUSTER_TAPE_ASSEMBLY_CURSORS 4u

// Sorts the targets' keys by their high halves, the targets' places: an LSD radix pass for each byte of the places that
// varies (an OR of each key's difference from the first, eight at a time), as tape_cc_sort_keys and c_bindings_sort
// do: a counting loop, the buckets' starts by an in-register prefix sum of the 256 counts, then each key stored at its
// bucket's cursor. The counting and the stores stay a key at a time for the reason c_bindings_sort gives (#2924).
// Returns the buffer holding the sorted keys; both have count entries.
static uint64_t* tape_assembly_sort(uint64_t* keys, uint64_t* spare, uint32_t count)
{
    __m512i difference = _mm512_setzero_si512();
    const __m512i head = _mm512_set1_epi64(count != 0 ? (int64_t)keys[0] : 0);
    for (uint32_t i = 0; i < count; i += 8u)
    {
        const __mmask8 live = (__mmask8)_bzhi_u32(0xffu, count - i < 8u ? count - i : 8u);
        difference = _mm512_or_si512(difference, _mm512_maskz_xor_epi64(live, head, _mm512_maskz_loadu_epi64(live, keys + i)));
    }
    const uint64_t varying = (uint64_t)_mm512_reduce_or_epi64(difference) >> 32;
    uint64_t* input = keys;
    uint64_t* output = spare;
    for (uint32_t shift = 0; shift < 32u; shift += 8u)
    {
        if (((varying >> shift) & 255u) != 0)
        {
            const uint32_t digit = 32u + shift;
            _Alignas(64) uint32_t histogram[256];
            const __m512i zero = _mm512_setzero_si512();
            for (uint32_t bucket = 0; bucket < 256u; bucket += 16u)
            {
                _mm512_store_si512(histogram + bucket, zero);
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                histogram[(uint32_t)(input[i] >> digit) & 255u] += 1;
            }
            __m512i carry = zero;
            for (uint32_t bucket = 0; bucket < 256u; bucket += 16u)
            {
                const __m512i frequency = _mm512_load_si512(histogram + bucket);
                __m512i sum = _mm512_add_epi32(frequency, _mm512_alignr_epi32(frequency, zero, 15));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 14));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 12));
                sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 8));
                _mm512_store_si512(histogram + bucket, _mm512_add_epi32(carry, _mm512_sub_epi32(sum, frequency)));
                carry = _mm512_add_epi32(carry, _mm512_permutexvar_epi32(_mm512_set1_epi32(15), sum));
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                output[histogram[(uint32_t)(input[i] >> digit) & 255u]++] = input[i];
            }
            uint64_t* const swap = input;
            input = output;
            output = swap;
        }
    }
    return input;
}

// One sorted key's record, by a merge cursor (*at) through the records' offsets (ascending, with 16 UINT32_MAX past the
// last), which a later key's place never moves back: past each 16 offsets from it that are all below the place, then
// past those of the next 16 that are, a prefix of them. The key's source takes the record whose offset is the place
// (UINT32_MAX: none) as its target; a branch that reaches none is printed as its bytes, and the record a branch reaches
// is marked (a table's entries mark theirs once the table is known to be labels). Slot `count` of the states takes the
// writes of a table entry and of a branch that reaches nothing, and no record reads it.
static inline void tape_assembly_reach(uint8_t* state, uint32_t* target, uint32_t count, const uint32_t* offsets, uint32_t* at, uint64_t key)
{
    const uint32_t place = (uint32_t)(key >> 32);
    const uint32_t source = (uint32_t)key;
    const __m512i wanted = _mm512_set1_epi32((int32_t)place);
    uint32_t cursor = *at;
    __mmask16 below = _mm512_cmplt_epu32_mask(_mm512_loadu_si512(offsets + cursor), wanted);
    while (below == 0xffffu)
    {
        cursor += 16u;
        below = _mm512_cmplt_epu32_mask(_mm512_loadu_si512(offsets + cursor), wanted);
    }
    cursor += (uint32_t)_tzcnt_u32(~(uint32_t)below);
    *at = cursor;
    const uint32_t found = offsets[cursor] == place ? cursor : UINT32_MAX;
    const bool branch = source < count;
    target[source] = found;
    state[branch ? source : count] &= found != UINT32_MAX ? 0xffu : BUSTER_TAPE_ASSEMBLY_TARGETED;
    state[branch && found != UINT32_MAX ? found : count] |= BUSTER_TAPE_ASSEMBLY_TARGETED;
}

// The sorted keys merged with the records' offsets (`offsets`, as tape_assembly_reach reads them), by
// BUSTER_TAPE_ASSEMBLY_CURSORS cursors, each over its part of the keys and starting at the first record at or past its
// part's first place (a binary search a part), a key of each in turn; the last part's cursor takes the keys left over.
static void tape_assembly_merge(TapeAssemblyCode* code, const uint32_t* offsets, const uint64_t* keys, uint32_t key_count)
{
    const uint32_t count = code->count;
    uint8_t* const state = code->state;
    uint32_t* const target = code->target;
    const uint32_t part = key_count / BUSTER_TAPE_ASSEMBLY_CURSORS;
    uint32_t at[BUSTER_TAPE_ASSEMBLY_CURSORS];
    for (uint32_t c = 0; c < BUSTER_TAPE_ASSEMBLY_CURSORS; c += 1)
    {
        const uint32_t first = c * part;
        const uint32_t place = first < key_count ? (uint32_t)(keys[first] >> 32) : 0;
        uint32_t low = 0;
        uint32_t high = count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            if (offsets[middle] < place)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        at[c] = low;
    }
    state[count] = 0;
    for (uint32_t i = 0; i < part; i += 1)
    {
        for (uint32_t c = 0; c < BUSTER_TAPE_ASSEMBLY_CURSORS; c += 1)
        {
            tape_assembly_reach(state, target, count, offsets, at + c, keys[c * part + i]);
        }
    }
    for (uint32_t i = BUSTER_TAPE_ASSEMBLY_CURSORS * part; i < key_count; i += 1)
    {
        tape_assembly_reach(state, target, count, offsets, at + BUSTER_TAPE_ASSEMBLY_CURSORS - 1, keys[i]);
    }
    state[count] = 0;
}

// The records the section's branches and switch tables reach, found for the whole section at once rather than a
// search a branch: a key for each record marked BUSTER_TAPE_ASSEMBLY_RELATIVE (masks over 64 records' states at a time)
// and for each table entry (eight at a time), its target's place above its source (the branch's record, or count plus
// the entry's index among the tables' entries); the keys sorted by place (tape_assembly_sort), then merged with the
// records' offsets (`offsets`, ascending, with 16 UINT32_MAX past the last: tape_assembly_merge). A branch whose target
// is outside the section takes no key and is printed as its bytes; an entry's takes none and reaches nothing. False
// where the scratch has no room for the keys, which it holds only meanwhile.
static bool tape_assembly_targets(TapeAssemblyCode* code, const uint8_t* bytes, uint64_t size, const uint32_t* offsets, Arena* scratch)
{
    const uint64_t mark = scratch->length;
    const uint32_t count = code->count;
    const uint32_t table_count = code->table_count;
    const uint32_t entries = code->table_first[table_count];
    const X86Decoded* const records = code->records;
    uint8_t* const state = code->state;
    // The places a key holds: below the section's end and below UINT32_MAX, the offsets' sentinel.
    const int64_t limit = size < UINT32_MAX ? (int64_t)size : (int64_t)UINT32_MAX;
    uint64_t* const keys = BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)count + entries + 1);
    uint32_t key_count = 0;
    if (keys != NULL)
    {
        const __m512i relative = _mm512_set1_epi8((char)BUSTER_TAPE_ASSEMBLY_RELATIVE);
        for (uint32_t k = 0; k < count; k += 64u)
        {
            const uint32_t left = count - k;
            const __mmask64 live = left >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), left);
            uint64_t branches = _mm512_mask_test_epi8_mask(live, _mm512_maskz_loadu_epi8(live, state + k), relative);
            while (branches != 0)
            {
                const uint32_t r = k + (uint32_t)__builtin_ctzll(branches);
                const X86Decoded* record = records + r;
                const int64_t place = (int64_t)record->offset + record->length + record->instruction.displacement;
                const bool inside = place >= 0 && place < limit;
                keys[key_count] = (uint64_t)place << 32 | r;
                key_count += inside ? 1u : 0u;
                state[r] = inside ? state[r] : 0;
                branches &= branches - 1;
            }
        }
        // A table's entries are offsets from the table's start.
        const __m512i lanes = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
        const __m512i end = _mm512_set1_epi64(limit);
        for (uint32_t t = 0; t < table_count; t += 1)
        {
            const uint32_t start = code->tables[t];
            const uint32_t entry_count = code->table_entries[t];
            const __m512i table = _mm512_set1_epi64((int64_t)start);
            for (uint32_t e = 0; e < entry_count; e += 8u)
            {
                const __mmask8 live = (__mmask8)_bzhi_u32(0xffu, entry_count - e < 8u ? entry_count - e : 8u);
                const __m512i distance = _mm512_cvtepi32_epi64(_mm256_maskz_loadu_epi32(live, bytes + start + (uint64_t)e * 4));
                const __m512i place = _mm512_add_epi64(table, distance);
                const __mmask8 inside = _mm512_mask_cmplt_epu64_mask(live, place, end);
                const __m512i source = _mm512_add_epi64(_mm512_set1_epi64((int64_t)count + code->table_first[t] + e), lanes);
                const __m512i key = _mm512_or_si512(_mm512_slli_epi64(place, 32), source);
                const uint32_t kept = (uint32_t)__builtin_popcount(inside);
                _mm512_mask_storeu_epi64(keys + key_count, (__mmask8)_bzhi_u32(0xffu, kept), _mm512_maskz_compress_epi64(inside, key));
                key_count += kept;
            }
        }
    }
    uint64_t* const spare = keys != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, (uint64_t)key_count + 1) : NULL;
    if (spare != NULL)
    {
        tape_assembly_merge(code, offsets, tape_assembly_sort(keys, spare, key_count), key_count);
    }
    arena_pop_to(scratch, mark);
    return spare != NULL;
}

// Decodes an executable section's bytes into records, from each place the decoder stops at again past the next symbol
// there (or the section's end), and past each switch table; encodes them again, and marks each that gives its bytes
// (with {disp32} where its displacement is longer than it needs) and that the walk can spell.
static bool tape_assembly_decode(TapeAssembly* assembly, uint32_t section, const uint8_t* bytes, uint64_t size, const TapeAssemblyReloc* relocations,
                                 uint32_t relocation_count, Arena* scratch, TapeAssemblyCode* code)
{
    // The dispatches' places and the tables, before the records, which grow at the arena's end.
    const uint32_t place_capacity = (uint32_t)(size / sizeof(tape_assembly_dispatch)) + 1u;
    uint32_t* const places = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, place_capacity);
    code->tables = places != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, place_capacity) : NULL;
    code->table_entries = code->tables != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, place_capacity) : NULL;
    const uint32_t place_count = code->table_entries != NULL ? tape_assembly_dispatches(bytes, size, places, place_capacity) : 0;
    uint32_t place = 0;
    uint64_t capacity = size / 2 + 64;
    X86Decoded* records = code->table_entries != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, X86Decoded, capacity) : NULL;
    bool ok = records != NULL;
    uint32_t count = 0;
    uint64_t at = 0;
    const uint32_t begin = assembly->defined_begin[section];
    const uint32_t end = assembly->defined_begin[section + 1];
    uint32_t next_symbol = begin;
    while (ok && at < size)
    {
        while (place < place_count && places[place] < at)
        {
            place += 1;
        }
        // Up to the next dispatch's place.
        const uint64_t limit = place < place_count ? places[place] : size;
        X86DecodeResult result = { .status = X86_DECODE_OK };
        if (limit > at)
        {
            result = x86_disassemble(bytes + at, limit - at, records + count, capacity - count);
            for (uint64_t r = 0; r < result.count; r += 1)
            {
                records[count + r].offset += (uint32_t)at;
            }
            count += (uint32_t)result.count;
            at += result.consumed;
        }
        if (result.status == X86_DECODE_OK && at == limit && limit < size)
        {
            // At a dispatch: its four records, then its table, whose entries' count its bound gives.
            result = x86_disassemble(bytes + at, sizeof(tape_assembly_dispatch), records + count, capacity - count);
            uint64_t range = 0;
            const bool whole = result.status == X86_DECODE_OK && result.count == 4 && result.consumed == sizeof(tape_assembly_dispatch);
            const bool bound = whole && tape_assembly_dispatch_bound(records, count, at, &range);
            for (uint64_t r = 0; whole && r < result.count; r += 1)
            {
                records[count + r].offset += (uint32_t)at;
            }
            count += whole ? 4u : 0u;
            at += whole ? sizeof(tape_assembly_dispatch) : 0;
            const uint64_t table_end = at + (range + 1) * 4;
            if (bound && table_end <= size)
            {
                code->tables[code->table_count] = (uint32_t)at;
                code->table_entries[code->table_count] = (uint32_t)range + 1u;
                code->table_count += 1;
                at = table_end;
            }
            // Past this place, unless the room ran out (again from here, with more): where the bytes weren't a dispatch's,
            // the decoder reads on from them.
            place += result.status != X86_DECODE_OUTPUT_FULL ? 1u : 0u;
            result.status = result.status == X86_DECODE_OUTPUT_FULL ? X86_DECODE_OUTPUT_FULL : X86_DECODE_OK;
        }
        if (result.status == X86_DECODE_OUTPUT_FULL)
        {
            // More room, after the records (the arena's next push follows them).
            X86Decoded* more = BUSTER_ARENA_PUSH_ARRAY(scratch, X86Decoded, capacity);
            ok = more == records + capacity;
            capacity *= 2;
        }
        else if (result.status == X86_DECODE_TRUNCATED && at < size && limit < size)
        {
            // A record across a dispatch's place, which is then no dispatch's: read on from the record.
            place += 1;
        }
        else if (result.status != X86_DECODE_OK)
        {
            // Bytes the decoder doesn't read: printed as bytes up to the next symbol past them.
            while (next_symbol < end && assembly->symbols[assembly->defined[next_symbol]].st_value <= at)
            {
                next_symbol += 1;
            }
            at = next_symbol < end && assembly->symbols[assembly->defined[next_symbol]].st_value < size ? assembly->symbols[assembly->defined[next_symbol]].st_value : size;
        }
    }
    code->records = records;
    code->count = count;
    // Each table's first entry's index among the tables' entries, and their count after the last.
    code->table_first = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)code->table_count + 1) : NULL;
    uint32_t entries = 0;
    for (uint32_t t = 0; code->table_first != NULL && t <= code->table_count; t += 1)
    {
        code->table_first[t] = entries;
        entries += t < code->table_count ? code->table_entries[t] : 0;
    }
    code->state = code->table_first != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, (uint64_t)count + 1) : NULL;
    code->target = code->state != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + entries + 1) : NULL;
    code->displacement = code->target != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1) : NULL;
    code->immediate = code->displacement != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1) : NULL;
    // Each record's offset in the encoder's bytes, which the check below turns into its offset in the section as it goes
    // past the record: then the records' offsets in order for tape_assembly_targets, with 16 UINT32_MAX past the last.
    uint32_t* offsets = code->immediate != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 16) : NULL;
    // What only the check reads, after the offsets.
    const uint64_t checked = scratch->length;
    X86Instruction* instructions = offsets != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, X86Instruction, (uint64_t)count + 1) : NULL;
    uint8_t* encoded = instructions != NULL ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint8_t, BUSTER_X86_ENCODER_CAPACITY(count + 1)) : NULL;
    ok = ok && encoded != NULL;
    assembly->reason = ok ? NULL : "no memory for the code's records";
    if (ok)
    {
        memset(code->state, BUSTER_TAPE_ASSEMBLY_SPELLED, count);
        memset(code->target, 0xff, ((uint64_t)count + entries) * sizeof(uint32_t));
        memset(code->displacement, 0xff, (uint64_t)count * sizeof(uint32_t));
        memset(code->immediate, 0xff, (uint64_t)count * sizeof(uint32_t));
        for (uint32_t r = 0; r < count; r += 1)
        {
            instructions[r] = records[r].instruction;
        }
        const int64_t length = count != 0 ? x86_encode(instructions, count, encoded, BUSTER_X86_ENCODER_CAPACITY(count + 1), offsets, NULL) : 0;
        ok = length >= 0;
        assembly->reason = ok ? NULL : "the code's records don't encode";
        offsets[count] = (uint32_t)(length >= 0 ? length : 0);
    }
    for (uint32_t r = 0; ok && r < count; r += 1)
    {
        // A record is spelled where it encodes to its own bytes (with {disp32} where the decoder read a longer
        // displacement than the encoder writes), and isn't one an assembler encodes otherwise.
        X86Decoded* record = records + r;
        X86Instruction* instruction = &record->instruction;
        const uint8_t* own = bytes + record->offset;
        bool same = record->address32 == 0 && offsets[r + 1] - offsets[r] == record->length && memcmp(encoded + offsets[r], own, record->length) == 0;
        // The next record reads only its own and the one after: this one's is its offset in the section from here on.
        offsets[r] = record->offset;
        const uint32_t mode = instruction->mode;
        if (!same && record->address32 == 0 && (mode & BUSTER_X86_MODE_MEMORY) && (mode & BUSTER_X86_MODE_BASE) && !(mode & BUSTER_X86_MODE_DISP32))
        {
            X86Instruction longer = *instruction;
            longer.mode = (uint8_t)(mode | BUSTER_X86_MODE_DISP32);
            uint8_t again[BUSTER_X86_ENCODER_CAPACITY(1)];
            const int64_t length = x86_encode(&longer, 1, again, sizeof(again), NULL, NULL);
            same = length == record->length && memcmp(again, own, record->length) == 0;
            instruction->mode = same ? longer.mode : instruction->mode;
        }
        const X86FormDescription* form = x86_form_description(instruction->form);
        const AssemblyForm* facts = assembly_form(form);
        const bool spelled = same && (facts->flags & BUSTER_ASSEMBLY_FORM_SPELLED) != 0;
        const bool otherwise = assembly_direction(instruction, form, facts) != ASSEMBLY_DIRECTION_NONE || tape_assembly_assemblers_differ(instruction, form);
        const uint8_t plain = form->syntax == X86_SYNTAX_REL ? BUSTER_TAPE_ASSEMBLY_SPELLED | BUSTER_TAPE_ASSEMBLY_RELATIVE : BUSTER_TAPE_ASSEMBLY_SPELLED;
        code->state[r] = spelled ? (otherwise ? BUSTER_TAPE_ASSEMBLY_COMMENTED : plain) : 0;
    }
    if (ok)
    {
        _mm512_storeu_si512(offsets + count, _mm512_set1_epi32(-1));
    }
    // The check's records and bytes are done with; the first symbol at each record's start in their room.
    arena_pop_to(scratch, checked);
    code->named = ok ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)count + 1) : NULL;
    ok = ok && code->named != NULL;
    assembly->reason = ok ? assembly->reason : assembly->reason != NULL ? assembly->reason : "no memory for the code's records";
    if (ok)
    {
        memset(code->named, 0xff, ((uint64_t)count + 1) * sizeof(uint32_t));
    }
    // The relocations on records' fields: a record with one off them, or across records, is its bytes.
    uint32_t r = 0;
    for (uint32_t f = 0; ok && f < relocation_count; f += 1)
    {
        const TapeAssemblyReloc* relocation = relocations + f;
        const uint64_t field_end = relocation->offset + tape_assembly_types[relocation->type].width;
        while (r < count && (uint64_t)records[r].offset + records[r].length <= relocation->offset)
        {
            r += 1;
        }
        const bool within = r < count && records[r].offset <= relocation->offset && field_end <= (uint64_t)records[r].offset + records[r].length;
        bool placed = false;
        if (within && (code->state[r] & BUSTER_TAPE_ASSEMBLY_SPELLED) && tape_assembly_types[relocation->type].kind != 0)
        {
            const X86Instruction* instruction = &records[r].instruction;
            const X86FormDescription* form = x86_form_description(instruction->form);
            const uint64_t to_end = (uint64_t)records[r].offset + records[r].length - relocation->offset;
            const uint32_t width = tape_assembly_types[relocation->type].width;
            const bool addressed = (instruction->mode & BUSTER_X86_MODE_MEMORY) != 0 || form->syntax == X86_SYNTAX_REL;
            const uint32_t displacement_bytes = form->relative_bytes != 0 ? form->relative_bytes : 4;
            if (addressed && to_end == x86_fixup_distance(instruction->form, X86_FIXUP_DISPLACEMENT) && width == displacement_bytes && code->displacement[r] == UINT32_MAX)
            {
                // A branch's relocated displacement names its target itself.
                code->displacement[r] = f;
                code->state[r] &= (uint8_t)~BUSTER_TAPE_ASSEMBLY_RELATIVE;
                placed = true;
            }
            else if (to_end == x86_fixup_distance(instruction->form, X86_FIXUP_IMMEDIATE) && width == form->immediate_bytes && code->immediate[r] == UINT32_MAX)
            {
                code->immediate[r] = f;
                placed = true;
            }
        }
        // Every record the field touches is its bytes.
        for (uint32_t k = r; !placed && k < count && records[k].offset < field_end; k += 1)
        {
            code->state[k] = 0;
        }
    }
    // A symbol inside a record: the record is its bytes, so that the label is at its offset. A symbol at a record's
    // start: the first one there is the name a branch to the record prints.
    for (uint32_t d = assembly->defined_begin[section]; ok && d < assembly->defined_begin[section + 1]; d += 1)
    {
        const uint64_t value = assembly->symbols[assembly->defined[d]].st_value;
        uint32_t low = 0;
        uint32_t high = count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 2;
            if ((uint64_t)records[middle].offset + records[middle].length <= value)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        if (low < count && records[low].offset < value)
        {
            code->state[low] = 0;
        }
        else if (low < count && records[low].offset == value && code->named[low] == UINT32_MAX)
        {
            code->named[low] = d;
        }
    }
    // Branches without a relocation: to their target record's label where the target is a record's start (spelled or
    // not: the walk prints the label of each record a branch reaches), else their bytes (a relative displacement
    // assembles to itself wherever the bytes around it keep their places); and the tables' entries' records.
    ok = ok && tape_assembly_targets(code, bytes, size, offsets, scratch);
    assembly->reason = ok ? assembly->reason : assembly->reason != NULL ? assembly->reason : "no memory for the code's branch targets";
    // A table is its entries' labels where each reaches a record's start and no relocation or symbol is inside it, else
    // its bytes.
    uint32_t field = 0;
    uint32_t symbol = begin;
    for (uint32_t t = 0; ok && t < code->table_count; t += 1)
    {
        const uint64_t start = code->tables[t];
        const uint64_t stop = start + (uint64_t)code->table_entries[t] * 4;
        while (field < relocation_count && relocations[field].offset + tape_assembly_types[relocations[field].type].width <= start)
        {
            field += 1;
        }
        while (symbol < end && assembly->symbols[assembly->defined[symbol]].st_value <= start)
        {
            symbol += 1;
        }
        bool labeled = (field == relocation_count || relocations[field].offset >= stop) && (symbol == end || assembly->symbols[assembly->defined[symbol]].st_value >= stop);
        // The entries' records, tape_assembly_targets': none missing, 16 at a time.
        const uint32_t entry_count = code->table_entries[t];
        const uint32_t* reached = code->target + count + code->table_first[t];
        for (uint32_t entry = 0; labeled && entry < entry_count; entry += 16u)
        {
            const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, entry_count - entry < 16u ? entry_count - entry : 16u);
            labeled = _mm512_mask_cmpeq_epi32_mask(live, _mm512_maskz_loadu_epi32(live, reached + entry), _mm512_set1_epi32(-1)) == 0;
        }
        for (uint32_t entry = 0; labeled && entry < entry_count; entry += 1)
        {
            code->state[reached[entry]] |= BUSTER_TAPE_ASSEMBLY_TARGETED;
        }
        code->table_entries[t] = labeled ? entry_count : 0;
    }
    return ok;
}

// A record's reference for the sink: its relocation's symbol and kind, and its addend as the source writes it (a
// PC-relative field's plus the distance from the field to the record's end).
static AssemblyReference tape_assembly_reference(const TapeAssemblyReloc* relocations, uint32_t index, const X86Decoded* record)
{
    AssemblyReference reference = { 0 };
    if (index != UINT32_MAX)
    {
        const TapeAssemblyReloc* relocation = relocations + index;
        const uint8_t kind = tape_assembly_types[relocation->type].kind;
        const int64_t to_end = (int64_t)record->offset + record->length - (int64_t)relocation->offset;
        reference = (AssemblyReference){
            .addend = link_fixup_kinds[kind].pc_relative ? relocation->addend + to_end : relocation->addend,
            .target = relocation->symbol,
            .kind = kind,
            .present = true,
        };
    }
    return reference;
}

// A branch target's label, `.Lbuster.` section `.` record, as assembly_instruction names it.
static void tape_assembly_target_label(AssemblyText* text, uint32_t section, uint32_t record)
{
    BUSTER_ASSEMBLY_LITERAL(text, BUSTER_ASSEMBLY_PREFIX);
    assembly_unsigned(text, section);
    BUSTER_ASSEMBLY_LITERAL(text, ".");
    assembly_unsigned(text, record);
    BUSTER_ASSEMBLY_LITERAL(text, ":\n");
}

// An executable section: its records, its symbols' labels at their offsets, and its bytes where a record isn't spelled.
static bool tape_assembly_code(AssemblyText* text, TapeAssembly* assembly, uint32_t section, const uint8_t* bytes, uint64_t size,
                               const TapeAssemblyReloc* relocations, uint32_t relocation_count, Arena* scratch)
{
    TapeAssemblyCode code = { 0 };
    bool ok = tape_assembly_decode(assembly, section, bytes, size, relocations, relocation_count, scratch, &code);
    uint32_t label = assembly->defined_begin[section];
    const uint32_t labels_end = assembly->defined_begin[section + 1];
    uint32_t cursor = 0;
    uint32_t r = 0;
    uint32_t t = 0;
    uint64_t at = 0;
    while (ok && !text->full && at < size)
    {
        while (label < labels_end && assembly->symbols[assembly->defined[label]].st_value == at)
        {
            tape_assembly_label(text, assembly, assembly->defined[label]);
            label += 1;
        }
        ok = label == labels_end || assembly->symbols[assembly->defined[label]].st_value > at;
        assembly->reason = ok ? NULL : "a symbol inside a relocated field";
        if (!ok)
        {
            break;
        }
        while (r < code.count && code.records[r].offset < at)
        {
            r += 1;
        }
        while (t < code.table_count && code.tables[t] < at)
        {
            t += 1;
        }
        if (t < code.table_count && code.tables[t] == at && code.table_entries[t] != 0)
        {
            // A switch table: each entry its case's label less the table's own.
            BUSTER_ASSEMBLY_LITERAL(text, BUSTER_ASSEMBLY_PREFIX);
            assembly_unsigned(text, section);
            BUSTER_ASSEMBLY_LITERAL(text, ".j");
            assembly_unsigned(text, t);
            BUSTER_ASSEMBLY_LITERAL(text, ":\n");
            const uint32_t* reached = code.target + code.count + code.table_first[t];
            for (uint32_t entry = 0; entry < code.table_entries[t]; entry += 1)
            {
                BUSTER_ASSEMBLY_LITERAL(text, "\t.long " BUSTER_ASSEMBLY_PREFIX);
                assembly_unsigned(text, section);
                BUSTER_ASSEMBLY_LITERAL(text, ".");
                assembly_unsigned(text, reached[entry]);
                BUSTER_ASSEMBLY_LITERAL(text, "-" BUSTER_ASSEMBLY_PREFIX);
                assembly_unsigned(text, section);
                BUSTER_ASSEMBLY_LITERAL(text, ".j");
                assembly_unsigned(text, t);
                BUSTER_ASSEMBLY_LITERAL(text, "\n");
            }
            at += (uint64_t)code.table_entries[t] * 4;
            continue;
        }
        const bool starts = r < code.count && code.records[r].offset == at;
        const bool spelled = starts && (code.state[r] & BUSTER_TAPE_ASSEMBLY_SPELLED) != 0;
        const uint64_t next_label = label < labels_end ? assembly->symbols[assembly->defined[label]].st_value : size;
        if (starts && (code.state[r] & BUSTER_TAPE_ASSEMBLY_TARGETED))
        {
            tape_assembly_target_label(text, section, r);
        }
        // int3's padding up to a function's 16 bytes: `.p2align 4, 0xcc`, as the full pipeline prints it.
        uint64_t padding = 0;
        if (spelled && bytes[at] == 0xcc && (at & 15) != 0)
        {
            const uint64_t aligned = (at + 15) & ~UINT64_C(15);
            padding = aligned <= size && aligned <= next_label ? aligned - at : 0;
            for (uint64_t k = 0; padding != 0 && k < padding; k += 1)
            {
                const uint32_t index = r + (uint32_t)k;
                padding = index < code.count && code.records[index].offset == at + k && code.records[index].length == 1 && bytes[at + k] == 0xcc &&
                          (code.state[index] & BUSTER_TAPE_ASSEMBLY_SPELLED) != 0 && (k == 0 || (code.state[index] & BUSTER_TAPE_ASSEMBLY_TARGETED) == 0) ? padding : 0;
            }
        }
        if (padding != 0)
        {
            BUSTER_ASSEMBLY_LITERAL(text, "\t.p2align 4, 0xcc\n");
            at += padding;
        }
        else if (spelled)
        {
            const X86Decoded* record = code.records + r;
            const AssemblyReference displacement = tape_assembly_reference(relocations, code.displacement[r], record);
            const AssemblyReference immediate = tape_assembly_reference(relocations, code.immediate[r], record);
            const X86FormDescription* form = x86_form_description(record->instruction.form);
            const bool referenced = displacement.present || immediate.present;
            const uint64_t mark = text->arena->length;
            const char* reason = NULL;
            bool printed = !(referenced && assembly_escaped(&record->instruction, form, assembly_form(form), immediate.present)) &&
                           assembly_instruction(text, &assembly->link, &assembly->names, &record->instruction, bytes + at, record->length, false,
                                                &displacement, &immediate, section, code.target[r], &reason);
            const uint32_t named = printed && code.target[r] != UINT32_MAX ? code.named[code.target[r]] : UINT32_MAX;
            if (named != UINT32_MAX && !text->full)
            {
                // A branch to a symbol's place (a call of a function the unit defines, resolved in place): its name after
                // the line.
                text->arena->length -= 1;
                BUSTER_ASSEMBLY_LITERAL(text, "\t# ");
                assembly_name(text, &assembly->link, &assembly->names, assembly->defined[named]);
                BUSTER_ASSEMBLY_LITERAL(text, "\n");
            }
            if (!printed && !text->full)
            {
                // A reference the record's operand doesn't spell: its bytes and fields.
                arena_pop_to(text->arena, mark);
                BUSTER_ASSEMBLY_LITERAL(text, "\t# ");
                assembly_append(text, form->mnemonic);
                BUSTER_ASSEMBLY_LITERAL(text, "\n");
                tape_assembly_bytes(text, assembly, bytes, at, at + record->length, false, false, relocations, relocation_count, &cursor);
            }
            while (cursor < relocation_count && relocations[cursor].offset < at + record->length)
            {
                cursor += 1;
            }
            at += record->length;
        }
        else
        {
            // Bytes, up to the next spelled record, the next record a branch reaches, or the next label, none of which may
            // be inside a field (a field is in no spelled record: tape_assembly_decode).
            uint32_t next = r;
            while (next < code.count && (code.records[next].offset <= at || (code.state[next] & (BUSTER_TAPE_ASSEMBLY_SPELLED | BUSTER_TAPE_ASSEMBLY_TARGETED)) == 0))
            {
                next += 1;
            }
            uint64_t stop = next < code.count ? code.records[next].offset : size;
            stop = next_label < stop ? next_label : stop;
            for (uint32_t k = t; k < code.table_count && code.tables[k] < stop; k += 1)
            {
                stop = code.tables[k] > at && code.table_entries[k] != 0 ? code.tables[k] : stop;
            }
            ok = tape_assembly_whole_fields(relocations, relocation_count, cursor, stop);
            assembly->reason = ok ? NULL : "a symbol or a branch's target inside a relocated field";
            if (!ok)
            {
                break;
            }
            if (starts)
            {
                // One record's bytes at a time where no field goes on past it, under its comment: its spelling where it has one
                // and no field, else its mnemonic.
                const X86Decoded* record = code.records + r;
                const uint64_t record_end = at + record->length;
                stop = record_end < stop && tape_assembly_whole_fields(relocations, relocation_count, cursor, record_end) ? record_end : stop;
                const bool fielded = cursor < relocation_count && relocations[cursor].offset < record_end;
                const X86FormDescription* form = x86_form_description(record->instruction.form);
                const uint64_t mark = text->arena->length;
                bool commented = false;
                if ((code.state[r] & BUSTER_TAPE_ASSEMBLY_COMMENTED) && !fielded)
                {
                    // The sink's line, "\t" and the spelling, after "\t# ".
                    const AssemblyReference none = { 0 };
                    const char* reason = NULL;
                    BUSTER_ASSEMBLY_LITERAL(text, "\t#");
                    commented = assembly_instruction(text, &assembly->link, &assembly->names, &record->instruction, bytes + at, record->length,
                                                     false, &none, &none, section, UINT32_MAX, &reason) &&
                                !text->full;
                    if (commented)
                    {
                        // "\t#\t..." to "\t# ...".
                        text->arena->base[mark + 2] = ' ';
                    }
                    else
                    {
                        arena_pop_to(text->arena, mark);
                    }
                }
                if (!commented)
                {
                    BUSTER_ASSEMBLY_LITERAL(text, "\t# ");
                    assembly_append(text, form->mnemonic);
                    BUSTER_ASSEMBLY_LITERAL(text, "\n");
                }
            }
            tape_assembly_bytes(text, assembly, bytes, at, stop, false, false, relocations, relocation_count, &cursor);
            at = stop;
        }
    }
    while (ok && label < labels_end && assembly->symbols[assembly->defined[label]].st_value == size)
    {
        tape_assembly_label(text, assembly, assembly->defined[label]);
        label += 1;
    }
    ok = ok && (text->full || label == labels_end);
    assembly->reason = ok ? assembly->reason : assembly->reason != NULL ? assembly->reason : "a symbol past its section";
    return ok;
}

// A data section: its symbols' labels at their offsets, and its bytes and fields between them. False, with the reason,
// for a symbol inside a relocated field or past the section's end.
static bool tape_assembly_data(AssemblyText* text, TapeAssembly* assembly, uint32_t section, const uint8_t* bytes, uint64_t size, bool strings, bool zero_fill,
                               const TapeAssemblyReloc* relocations, uint32_t relocation_count)
{
    uint32_t label = assembly->defined_begin[section];
    const uint32_t labels_end = assembly->defined_begin[section + 1];
    uint32_t cursor = 0;
    uint64_t at = 0;
    bool ok = true;
    bool done = false;
    while (ok && !done && !text->full)
    {
        while (label < labels_end && assembly->symbols[assembly->defined[label]].st_value == at)
        {
            tape_assembly_label(text, assembly, assembly->defined[label]);
            label += 1;
        }
        done = at >= size && label == labels_end;
        const uint64_t stop = label < labels_end ? assembly->symbols[assembly->defined[label]].st_value : size;
        ok = done || (stop > at && stop <= size && tape_assembly_whole_fields(relocations, relocation_count, cursor, stop));
        assembly->reason = ok ? NULL : "a symbol inside a relocated field or past its section";
        if (ok && !done)
        {
            tape_assembly_bytes(text, assembly, bytes, at, stop, strings, zero_fill, relocations, relocation_count, &cursor);
            at = stop;
        }
    }
    return ok;
}

// `.comment`'s strings, after its leading NUL, as `.ident`, which makes the section as assemblers make it; false where
// the section isn't such strings.
static bool tape_assembly_ident(AssemblyText* text, const Elf64_Shdr* header, const uint8_t* bytes)
{
    const bool strings = header->sh_type == SHT_PROGBITS && header->sh_flags == (SHF_MERGE | SHF_STRINGS) && header->sh_entsize == 1 && header->sh_size >= 2 &&
                         bytes[0] == 0 && bytes[header->sh_size - 1] == 0;
    for (uint64_t at = 1; strings && at < header->sh_size;)
    {
        const uint64_t length = strlen((const char*)bytes + at);
        BUSTER_ASSEMBLY_LITERAL(text, "\t.ident \"");
        for (uint64_t i = at; i < at + length; i += 1)
        {
            const uint8_t c = bytes[i];
            if (c == '"' || c == '\\' || c < 32 || c >= 127)
            {
                const char octal[4] = { '\\', (char)('0' + (c >> 6)), (char)('0' + ((c >> 3) & 7)), (char)('0' + (c & 7)) };
                assembly_bytes(text, octal, 4);
            }
            else
            {
                assembly_bytes(text, &c, 1);
            }
        }
        BUSTER_ASSEMBLY_LITERAL(text, "\"\n");
        at += length + 1;
    }
    return strings;
}

// The object `object`, `size` bytes, as assembly text on `output` (one run of its bytes: nothing else may push on it
// meanwhile), with its tables on `scratch`, which it leaves as it was. ASSEMBLY_UNSUPPORTED (with the reason) where it
// prints the object only otherwise; on failure `output` is as it was too.
static __attribute__((unused)) AssemblyResult tape_assembly_print(const uint8_t* object, uint64_t size, Arena* output, Arena* scratch)
{
    const uint64_t output_mark = output->length;
    const uint64_t scratch_mark = scratch->length;
    AssemblyResult result = { .error = ASSEMBLY_OK };
    TapeAssembly assembly = {
        .object = object,
        .size = size,
    };
    bool ok = (x86_encoder_initialized || x86_encoder_initialize()) && x86_disassembler_initialize();
    assembly.reason = ok ? NULL : "the encoder's tables";
    ok = ok && tape_assembly_read(&assembly, scratch);
    AssemblyText text = {
        .arena = output,
    };
    uint8_t* const start = (uint8_t*)output->base + output->length;
    // The source's name (#4738): `.file "name"`, its STT_FILE, its bytes escaped as .ident's.
    if (ok && assembly.symbol_count > 1u && ELF64_ST_TYPE(assembly.symbols[1].st_info) == STT_FILE)
    {
        const uint8_t* const name = (const uint8_t*)assembly.strings + assembly.symbols[1].st_name;
        BUSTER_ASSEMBLY_LITERAL(&text, "\t.file\t\"");
        for (uint64_t i = 0; name[i] != 0; i += 1)
        {
            const uint8_t c = name[i];
            if (c == '"' || c == '\\' || c < 32 || c >= 127)
            {
                const char octal[4] = { '\\', (char)('0' + (c >> 6)), (char)('0' + ((c >> 3) & 7)), (char)('0' + (c & 7)) };
                assembly_bytes(&text, octal, 4);
            }
            else
            {
                assembly_bytes(&text, &c, 1);
            }
        }
        BUSTER_ASSEMBLY_LITERAL(&text, "\"\n");
    }
    for (uint32_t s = 1; ok && !text.full && s < assembly.section_count; s += 1)
    {
        const Elf64_Shdr* header = assembly.headers + s;
        const char* name = tape_assembly_section_name(&assembly, s);
        const uint32_t type = header->sh_type;
        // (An inactive header, SHT_NULL: a CET object's thread-local sections where it has no thread-local objects, #4251.)
        if (type == SHT_RELA || type == SHT_SYMTAB || type == SHT_STRTAB || type == SHT_NULL)
        {
            continue;
        }
        const uint8_t* bytes = type == SHT_NOBITS ? NULL : object + header->sh_offset;
        TapeAssemblyReloc* relocations = NULL;
        uint32_t relocation_count = 0;
        const uint64_t section_scratch = scratch->length;
        ok = tape_assembly_relocations(&assembly, s, scratch, &relocations, &relocation_count);
        ok = ok && !(type == SHT_NOBITS && relocation_count != 0);
        assembly.reason = ok ? assembly.reason : assembly.reason != NULL ? assembly.reason : "relocations in a zero-fill section";
        const bool comment = ok && strcmp(name, ".comment") == 0 && relocation_count == 0 && assembly.defined_begin[s] == assembly.defined_begin[s + 1] &&
                             tape_assembly_ident(&text, header, bytes);
        if (ok && !comment && strchr(name, '\\') != NULL)
        {
            // A section's name with a backslash (#4252: a section attribute's `literal\x`) has no spelling GNU as, clang
            // and Buster's assembler read alike: GNU as and Buster's read a quoted name's escapes, which clang's
            // ELFAsmParser takes as they are, and Buster's refuses one unquoted. The full pipeline's -S prints GNU as's.
            ok = false;
            assembly.reason = "a section's name with a backslash, which GNU as and clang read apart";
        }
        if (ok && !comment)
        {
            // A section linked to another (SHF_LINK_ORDER, -fpatchable-function-entry's, #4251) names it by its section's
            // symbol.
            uint32_t linked = 0;
            for (uint32_t k = 1; (header->sh_flags & SHF_LINK_ORDER) != 0 && linked == 0 && k < assembly.symbol_count; k += 1)
            {
                const Elf64_Sym* symbol = assembly.symbols + k;
                linked = ELF64_ST_TYPE(symbol->st_info) == STT_SECTION && symbol->st_shndx == header->sh_link ? k : 0u;
            }
            const AssemblySection directive = {
                .name = name,
                .name_length = strlen(name),
                .flags = header->sh_flags,
                .entry_size = header->sh_entsize,
                .type = type,
                .link = linked != 0 ? header->sh_link : 0u,
            };
            ok = (header->sh_flags & SHF_LINK_ORDER) == 0 || linked != 0;
            ok = ok && assembly_section_directive(&text, directive, linked, 0, &assembly.link, &assembly.names);
            assembly.reason = ok ? NULL : "a section's flags or type the -S writer doesn't print";
        }
        if (ok && !comment)
        {
            if (header->sh_addralign > 1)
            {
                BUSTER_ASSEMBLY_LITERAL(&text, "\t.p2align ");
                assembly_unsigned(&text, (uint64_t)__builtin_ctzll(header->sh_addralign));
                BUSTER_ASSEMBLY_LITERAL(&text, "\n");
            }
            // The section's symbols, which relocations against the section name.
            for (uint32_t k = 1; k < assembly.symbol_count; k += 1)
            {
                const Elf64_Sym* symbol = assembly.symbols + k;
                if (ELF64_ST_TYPE(symbol->st_info) == STT_SECTION && symbol->st_shndx == s)
                {
                    assembly_name(&text, &assembly.link, &assembly.names, k);
                    BUSTER_ASSEMBLY_LITERAL(&text, ":\n");
                }
            }
            if ((header->sh_flags & SHF_EXECINSTR) != 0 && type == SHT_PROGBITS)
            {
                ok = tape_assembly_code(&text, &assembly, s, bytes, header->sh_size, relocations, relocation_count, scratch);
            }
            else
            {
                const bool strings = (header->sh_flags & SHF_STRINGS) != 0 || strncmp(name, ".rodata.str", 11) == 0;
                ok = tape_assembly_data(&text, &assembly, s, bytes, header->sh_size, strings, type == SHT_NOBITS, relocations, relocation_count);
            }
        }
        arena_pop_to(scratch, section_scratch);
    }
    // The symbols the unit names without defining them: their binding (and that it names them at all), visibility and
    // type. Then its common symbols (-fcommon, #4251): `.comm` with their size and alignment, and their visibility.
    for (uint32_t s = 1; ok && !text.full && s < assembly.symbol_count; s += 1)
    {
        const Elf64_Sym* symbol = assembly.symbols + s;
        if (symbol->st_shndx == SHN_COMMON)
        {
            const uint8_t visibility = ELF64_ST_VISIBILITY(symbol->st_other);
            BUSTER_ASSEMBLY_LITERAL(&text, "\t.type ");
            assembly_name(&text, &assembly.link, &assembly.names, s);
            BUSTER_ASSEMBLY_LITERAL(&text, ", @object\n\t.comm ");
            assembly_name(&text, &assembly.link, &assembly.names, s);
            char numbers[48];
            const int length = snprintf(numbers, sizeof(numbers), ", %llu, %llu\n", (unsigned long long)symbol->st_size, (unsigned long long)symbol->st_value);
            assembly_append(&text, length > 0 && (size_t)length < sizeof(numbers) ? numbers : "\n");
            if (visibility != STV_DEFAULT)
            {
                assembly_append(&text, visibility == STV_HIDDEN ? "\t.hidden " : visibility == STV_PROTECTED ? "\t.protected " : "\t.internal ");
                assembly_name(&text, &assembly.link, &assembly.names, s);
                BUSTER_ASSEMBLY_LITERAL(&text, "\n");
            }
        }
        if (symbol->st_shndx == SHN_UNDEF)
        {
            const uint8_t bind = ELF64_ST_BIND(symbol->st_info);
            const uint8_t visibility = ELF64_ST_VISIBILITY(symbol->st_other);
            ok = bind != STB_LOCAL;
            assembly.reason = ok ? NULL : "an undefined local symbol";
            BUSTER_ASSEMBLY_LITERAL_IF(&text, bind == STB_WEAK, "\t.weak ");
            BUSTER_ASSEMBLY_LITERAL_IF(&text, bind != STB_WEAK, "\t.globl ");
            assembly_name(&text, &assembly.link, &assembly.names, s);
            BUSTER_ASSEMBLY_LITERAL(&text, "\n");
            if (visibility != STV_DEFAULT)
            {
                assembly_append(&text, visibility == STV_HIDDEN ? "\t.hidden " : visibility == STV_PROTECTED ? "\t.protected " : "\t.internal ");
                assembly_name(&text, &assembly.link, &assembly.names, s);
                BUSTER_ASSEMBLY_LITERAL(&text, "\n");
            }
            if (ELF64_ST_TYPE(symbol->st_info) == STT_TLS)
            {
                BUSTER_ASSEMBLY_LITERAL(&text, "\t.type ");
                assembly_name(&text, &assembly.link, &assembly.names, s);
                BUSTER_ASSEMBLY_LITERAL(&text, ", @tls_object\n");
            }
        }
    }
    if (!ok || text.full)
    {
        result.error = !ok ? ASSEMBLY_UNSUPPORTED : ASSEMBLY_FULL;
        result.reason = !ok ? (assembly.reason != NULL ? assembly.reason : "an object the -S writer can't print") : "no memory for the text";
        arena_pop_to(output, output_mark);
    }
    else
    {
        result.bytes = start;
        result.length = output->length - output_mark;
    }
    arena_pop_to(scratch, scratch_mark);
    return result;
}
