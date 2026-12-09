// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The assemble-back comparison of `test-tape --assembly` (#3817's step 2, c_paths_differential.c's runs): the object the
// tape path writes with -c against an assembler's object of its -S text (c_tape_assembly.c). The two must be one object
// as a linker reads it:
//   - every section of either (but the relocation, symbol and string tables) in the other by name, with its type, flags,
//     size, alignment and (a merged one's) entry size, and its bytes;
//   - each section's relocations, by offset, type, target and addend, where a local target (a section's symbol or a
//     local one's) is its section and its offset there (its value plus the addend), as an assembler names it by its
//     section's symbol; and a PC-relative relocation of the path's to a local target in its own section, which an
//     assembler resolves in place, applied to the path's bytes first;
//   - every named symbol (but a section's and a file's) of either in the other by name, with its binding, type,
//     visibility, section, value and size.
// What differs first is said in `why`.

#include <elf.h>

// A relocatable object as the comparison reads it.
typedef struct TapeObjectView TapeObjectView;
struct TapeObjectView
{
    const uint8_t* bytes;
    uint64_t size;
    const Elf64_Shdr* headers;
    uint32_t count;
    const char* names;
    uint64_t names_size;
    const Elf64_Sym* symbols;
    uint32_t symbol_count;
    const char* strings;
    uint64_t strings_size;
};

static bool tape_object_view(TapeObjectView* view, const uint8_t* bytes, uint64_t size)
{
    *view = (TapeObjectView){ .bytes = bytes, .size = size };
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)bytes;
    bool ok = size >= sizeof(Elf64_Ehdr) && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 && header->e_type == ET_REL &&
              header->e_shentsize == sizeof(Elf64_Shdr) && header->e_shoff <= size && (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= size - header->e_shoff &&
              header->e_shoff % 8 == 0 && header->e_shstrndx < header->e_shnum;
    if (ok)
    {
        view->headers = (const Elf64_Shdr*)(bytes + header->e_shoff);
        view->count = header->e_shnum;
    }
    for (uint32_t s = 0; ok && s < view->count; s += 1)
    {
        const Elf64_Shdr* section = view->headers + s;
        ok = section->sh_type == SHT_NOBITS || (section->sh_offset <= size && section->sh_size <= size - section->sh_offset);
        if (ok && section->sh_type == SHT_SYMTAB)
        {
            ok = section->sh_entsize == sizeof(Elf64_Sym) && section->sh_offset % 8 == 0 && section->sh_link < view->count;
            if (ok)
            {
                view->symbols = (const Elf64_Sym*)(bytes + section->sh_offset);
                view->symbol_count = (uint32_t)(section->sh_size / sizeof(Elf64_Sym));
                view->strings = (const char*)bytes + view->headers[section->sh_link].sh_offset;
                view->strings_size = view->headers[section->sh_link].sh_size;
            }
        }
        if (ok && section->sh_type == SHT_RELA)
        {
            ok = section->sh_entsize == sizeof(Elf64_Rela) && section->sh_offset % 8 == 0 && section->sh_info < view->count;
        }
    }
    if (ok)
    {
        view->names = (const char*)bytes + view->headers[header->e_shstrndx].sh_offset;
        view->names_size = view->headers[header->e_shstrndx].sh_size;
        ok = view->names_size != 0 && view->names[view->names_size - 1] == 0 && view->symbols != NULL && view->strings_size != 0 &&
             view->strings[view->strings_size - 1] == 0;
    }
    for (uint32_t s = 0; ok && s < view->count; s += 1)
    {
        ok = view->headers[s].sh_name < view->names_size;
    }
    for (uint32_t s = 0; ok && s < view->symbol_count; s += 1)
    {
        ok = view->symbols[s].st_name < view->strings_size && (view->symbols[s].st_shndx < view->count || view->symbols[s].st_shndx >= SHN_LORESERVE);
    }
    return ok;
}

static const char* tape_object_section_name(const TapeObjectView* view, uint32_t section)
{
    return view->names + view->headers[section].sh_name;
}

// A section the comparison holds the two objects to: not a relocation, symbol or string table, nor the null one, nor an
// inactive header (a CET object's thread-local sections where it has none, #4251).
static bool tape_object_content(const TapeObjectView* view, uint32_t section)
{
    const uint32_t type = view->headers[section].sh_type;
    return section != 0 && type != SHT_RELA && type != SHT_REL && type != SHT_SYMTAB && type != SHT_STRTAB && type != SHT_NULL;
}

static uint32_t tape_object_find_section(const TapeObjectView* view, const char* name)
{
    uint32_t found = 0;
    for (uint32_t s = 1; found == 0 && s < view->count; s += 1)
    {
        found = tape_object_content(view, s) && strcmp(tape_object_section_name(view, s), name) == 0 ? s : 0;
    }
    return found;
}

// A relocation as the comparison reads it: its offset, type and target (a non-local symbol's name, or a local one's
// section's name, `local` set) and addend (a local target's offset in its section plus the addend).
typedef struct TapeObjectRelocation TapeObjectRelocation;
struct TapeObjectRelocation
{
    uint64_t offset;
    int64_t addend;
    const char* target;
    uint32_t type;
    bool local;
};

static int tape_object_relocation_order(const void* left, const void* right)
{
    const TapeObjectRelocation* a = (const TapeObjectRelocation*)left;
    const TapeObjectRelocation* b = (const TapeObjectRelocation*)right;
    return a->offset != b->offset ? (a->offset < b->offset ? -1 : 1) : 0;
}

// SECTION's relocations, normalized and in offset order, in memory the caller frees (*count of them). With `resolve`
// (the path's object), each PC-relative one to a local target in SECTION is applied to `bytes` (SECTION's copy) and
// dropped, as an assembler resolves it. Null where they can't be read.
static TapeObjectRelocation* tape_object_relocations(const TapeObjectView* view, uint32_t section, uint8_t* bytes, bool resolve, uint32_t* count)
{
    uint64_t total = 0;
    for (uint32_t r = 1; r < view->count; r += 1)
    {
        total += view->headers[r].sh_type == SHT_RELA && view->headers[r].sh_info == section ? view->headers[r].sh_size / sizeof(Elf64_Rela) : 0;
    }
    TapeObjectRelocation* out = calloc(total + 1, sizeof(TapeObjectRelocation));
    bool ok = out != NULL;
    uint32_t kept = 0;
    const uint64_t size = view->headers[section].sh_size;
    for (uint32_t r = 1; ok && r < view->count; r += 1)
    {
        const Elf64_Shdr* header = view->headers + r;
        if (header->sh_type == SHT_RELA && header->sh_info == section)
        {
            const Elf64_Rela* in = (const Elf64_Rela*)(view->bytes + header->sh_offset);
            for (uint64_t i = 0; ok && i < header->sh_size / sizeof(Elf64_Rela); i += 1)
            {
                const uint32_t symbol = (uint32_t)ELF64_R_SYM(in[i].r_info);
                const uint32_t type = (uint32_t)ELF64_R_TYPE(in[i].r_info);
                ok = symbol < view->symbol_count;
                const Elf64_Sym* target = ok ? view->symbols + symbol : NULL;
                const bool local = ok && symbol != 0 && ELF64_ST_BIND(target->st_info) == STB_LOCAL && target->st_shndx != SHN_UNDEF && target->st_shndx < view->count;
                const bool pc = type == R_X86_64_PC32 || type == R_X86_64_PLT32 || type == R_X86_64_PC64;
                const uint32_t width = type == R_X86_64_PC64 ? 8u : 4u;
                if (ok && resolve && local && pc && target->st_shndx == section && view->headers[section].sh_type != SHT_NOBITS)
                {
                    const int64_t value = (int64_t)target->st_value + in[i].r_addend - (int64_t)in[i].r_offset;
                    ok = in[i].r_offset <= size && width <= size - in[i].r_offset && (width == 8 || (value >= INT32_MIN && value <= INT32_MAX));
                    if (ok)
                    {
                        const int32_t narrow = (int32_t)value;
                        memcpy(bytes + in[i].r_offset, width == 8 ? (const void*)&value : (const void*)&narrow, width);
                    }
                }
                else if (ok)
                {
                    out[kept] = (TapeObjectRelocation){
                        .offset = in[i].r_offset,
                        .addend = local ? (int64_t)target->st_value + in[i].r_addend : in[i].r_addend,
                        .target = local ? tape_object_section_name(view, target->st_shndx) : view->strings + target->st_name,
                        .type = type,
                        .local = local,
                    };
                    kept += 1;
                }
            }
        }
    }
    if (ok)
    {
        qsort(out, kept, sizeof(*out), tape_object_relocation_order);
    }
    else
    {
        free(out);
        out = NULL;
    }
    *count = kept;
    return out;
}

// A named symbol for the comparison: its number, in name order.
typedef struct TapeObjectNamed TapeObjectNamed;
struct TapeObjectNamed
{
    const TapeObjectView* view;
    uint32_t symbol;
};

static int tape_object_named_order(const void* left, const void* right)
{
    const TapeObjectNamed* a = (const TapeObjectNamed*)left;
    const TapeObjectNamed* b = (const TapeObjectNamed*)right;
    return strcmp(a->view->strings + a->view->symbols[a->symbol].st_name, b->view->strings + b->view->symbols[b->symbol].st_name);
}

// The view's named symbols (not a section's or a file's), in name order, in memory the caller frees.
static TapeObjectNamed* tape_object_named(const TapeObjectView* view, uint32_t* count)
{
    TapeObjectNamed* named = calloc((uint64_t)view->symbol_count + 1, sizeof(TapeObjectNamed));
    uint32_t kept = 0;
    for (uint32_t s = 1; named != NULL && s < view->symbol_count; s += 1)
    {
        const uint8_t type = ELF64_ST_TYPE(view->symbols[s].st_info);
        if (type != STT_SECTION && type != STT_FILE && view->strings[view->symbols[s].st_name] != 0)
        {
            named[kept] = (TapeObjectNamed){ .view = view, .symbol = s };
            kept += 1;
        }
    }
    if (named != NULL)
    {
        qsort(named, kept, sizeof(*named), tape_object_named_order);
    }
    *count = kept;
    return named;
}

static const char* tape_object_symbol_section(const TapeObjectView* view, const Elf64_Sym* symbol)
{
    return symbol->st_shndx == SHN_UNDEF ? "(undefined)" : symbol->st_shndx < view->count ? tape_object_section_name(view, symbol->st_shndx) :
           symbol->st_shndx == SHN_ABS ? "(absolute)" : symbol->st_shndx == SHN_COMMON ? "(common)" : "(reserved)";
}

// Whether the path's object `path` (its -c's) and the assembler's `assembled` (of its -S text) are one object, as the
// file says above; false with the first difference in `why`.
static bool tape_assembly_same(const uint8_t* path, uint64_t path_size, const uint8_t* assembled, uint64_t assembled_size, char* why, size_t why_capacity)
{
    TapeObjectView tape = { 0 };
    TapeObjectView other = { 0 };
    bool same = tape_object_view(&tape, path, path_size);
    if (!same)
    {
        snprintf(why, why_capacity, "the -c object doesn't read as a relocatable ELF file");
    }
    if (same && !tape_object_view(&other, assembled, assembled_size))
    {
        same = false;
        snprintf(why, why_capacity, "the assembler's object doesn't read as a relocatable ELF file");
    }
    // Every section of the assembler's object is one of the path's.
    for (uint32_t s = 1; same && s < other.count; s += 1)
    {
        if (tape_object_content(&other, s) && tape_object_find_section(&tape, tape_object_section_name(&other, s)) == 0)
        {
            same = false;
            snprintf(why, why_capacity, "the assembler's object has a section %s the -c object hasn't", tape_object_section_name(&other, s));
        }
    }
    for (uint32_t s = 1; same && s < tape.count; s += 1)
    {
        if (!tape_object_content(&tape, s))
        {
            continue;
        }
        const char* name = tape_object_section_name(&tape, s);
        const uint32_t o = tape_object_find_section(&other, name);
        const Elf64_Shdr* a = tape.headers + s;
        const Elf64_Shdr* b = o != 0 ? other.headers + o : NULL;
        if (b == NULL)
        {
            same = false;
            snprintf(why, why_capacity, "section %s isn't in the assembler's object", name);
        }
        else if (a->sh_type != b->sh_type || a->sh_flags != b->sh_flags || a->sh_size != b->sh_size || a->sh_addralign != b->sh_addralign ||
                 ((a->sh_flags & SHF_MERGE) != 0 && a->sh_entsize != b->sh_entsize))
        {
            same = false;
            snprintf(why, why_capacity, "section %s: type %u flags %#llx size %llu align %llu entsize %llu, the assembler's type %u flags %#llx size %llu align %llu entsize %llu",
                     name, a->sh_type, (unsigned long long)a->sh_flags, (unsigned long long)a->sh_size, (unsigned long long)a->sh_addralign,
                     (unsigned long long)a->sh_entsize, b->sh_type, (unsigned long long)b->sh_flags, (unsigned long long)b->sh_size,
                     (unsigned long long)b->sh_addralign, (unsigned long long)b->sh_entsize);
        }
        uint8_t* bytes = same && a->sh_type != SHT_NOBITS ? malloc(a->sh_size + 1) : NULL;
        if (bytes != NULL)
        {
            memcpy(bytes, path + a->sh_offset, a->sh_size);
        }
        uint32_t tape_count = 0;
        uint32_t other_count = 0;
        TapeObjectRelocation* tape_relocations = same ? tape_object_relocations(&tape, s, bytes, bytes != NULL, &tape_count) : NULL;
        TapeObjectRelocation* other_relocations = same ? tape_object_relocations(&other, o, NULL, false, &other_count) : NULL;
        if (same && (tape_relocations == NULL || other_relocations == NULL || (a->sh_type != SHT_NOBITS && bytes == NULL)))
        {
            same = false;
            snprintf(why, why_capacity, "section %s: its relocations don't read", name);
        }
        if (same && bytes != NULL && memcmp(bytes, assembled + b->sh_offset, a->sh_size) != 0)
        {
            uint64_t at = 0;
            while (bytes[at] == assembled[b->sh_offset + at])
            {
                at += 1;
            }
            same = false;
            snprintf(why, why_capacity, "section %s: byte %#llx is %#x, the assembler's %#x", name, (unsigned long long)at, bytes[at], assembled[b->sh_offset + at]);
        }
        for (uint32_t r = 0; same && r < tape_count && r < other_count; r += 1)
        {
            const TapeObjectRelocation* x = tape_relocations + r;
            const TapeObjectRelocation* y = other_relocations + r;
            if (x->offset != y->offset || x->type != y->type || x->addend != y->addend || x->local != y->local || strcmp(x->target, y->target) != 0)
            {
                same = false;
                snprintf(why, why_capacity, "section %s: relocation at %#llx is type %u to %s%s%+lld, the assembler's at %#llx type %u to %s%s%+lld", name,
                         (unsigned long long)x->offset, x->type, x->local ? "local " : "", x->target, (long long)x->addend, (unsigned long long)y->offset, y->type,
                         y->local ? "local " : "", y->target, (long long)y->addend);
            }
        }
        if (same && tape_count != other_count)
        {
            same = false;
            snprintf(why, why_capacity, "section %s: %u relocations (resolved in place left out), the assembler's %u", name, tape_count, other_count);
        }
        free(bytes);
        free(tape_relocations);
        free(other_relocations);
    }
    uint32_t tape_named = 0;
    uint32_t other_named = 0;
    TapeObjectNamed* x = same ? tape_object_named(&tape, &tape_named) : NULL;
    TapeObjectNamed* y = same ? tape_object_named(&other, &other_named) : NULL;
    if (same && (x == NULL || y == NULL))
    {
        same = false;
        snprintf(why, why_capacity, "no memory for the symbols");
    }
    for (uint32_t i = 0; same && i < tape_named && i < other_named; i += 1)
    {
        const Elf64_Sym* a = tape.symbols + x[i].symbol;
        const Elf64_Sym* b = other.symbols + y[i].symbol;
        const char* a_name = tape.strings + a->st_name;
        const char* b_name = other.strings + b->st_name;
        const char* a_section = tape_object_symbol_section(&tape, a);
        const char* b_section = tape_object_symbol_section(&other, b);
        if (strcmp(a_name, b_name) != 0 || a->st_info != b->st_info || (a->st_other & 3) != (b->st_other & 3) || strcmp(a_section, b_section) != 0 ||
            a->st_value != b->st_value || a->st_size != b->st_size)
        {
            same = false;
            snprintf(why, why_capacity, "symbol %s: info %#x visibility %u in %s at %#llx size %llu, the assembler's %s: info %#x visibility %u in %s at %#llx size %llu", a_name,
                     a->st_info, a->st_other & 3, a_section, (unsigned long long)a->st_value, (unsigned long long)a->st_size, b_name, b->st_info, b->st_other & 3, b_section,
                     (unsigned long long)b->st_value, (unsigned long long)b->st_size);
        }
    }
    if (same && tape_named != other_named)
    {
        same = false;
        snprintf(why, why_capacity, "%u named symbols, the assembler's %u", tape_named, other_named);
    }
    free(x);
    free(y);
    return same;
}
