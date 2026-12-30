// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_objcheck (#5837): whether an x86-64 object is well formed, from its bytes alone and whatever path wrote it. It shares
// no table and no code with the compiler. llvm-objdump decodes the instructions, through tests/compiler/opt/objsem.c
// (#5525).
//
//   wf_objcheck [--record F] [--producer P] [--mode M] [--jobs N] [--expect F] [--objdump P] [--allow-epilogue-below-rsp] FILE.o ... [@LIST]
//                                        --expect: what doesn't pass must be F's lines for the mode M, no more and no less
//   wf_objcheck --faults FILE.o ...      seeds each rule's faults in the objects' bytes; every one must be rejected by
//                                        its rule (tests/compiler/objcheck_faults.c)
//
// The rules, in the order they are checked; the first failure is the verdict (oc_rule_names):
//   - the file: sections, symbols and relocations are inside what they refer to and agree with each other;
//   - the bytes: every one of .text belongs to an instruction or to a jump table; functions hold whole instructions and
//     don't overlap. Each relocated field gets its own number before the decoding, and an operand must then show that
//     number: a relocation that is not on an operand's field, or has another width, can't pass;
//   - references: a branch, a jump table's entry or a label's address leads to an instruction of its own function, and a
//     call or tail call to the start of one;
//   - the flow: oc_flow follows every path from a function's entry with what each general register and each saved stack
//     slot holds, as a distance from the stack pointer at entry (OcVal). From that come balance at joins and returns,
//     alignment at calls, frame bounds, the return address and the callee-saved registers;
//   - unwinding: one .eh_frame entry for each function, whose rows prove at every reachable instruction (with no fallback)
//     where the caller's frame, return address and callee-saved registers live, never reading a saved slot below rsp.
//
// It can't see a wrong value, or a wrong register that is well formed. It assumes that a store through a pointer it
// doesn't know stays in its object, and that an indexed one does. A function whose flow it can't follow is a fallback,
// counted with its reason, and still passes every other rule. docs/commands/wavefront-checks.md has the record.
#define _GNU_SOURCE
#include "opt/objsem.c"
#include "../../buster/compiler/opt/cli_objrecord.h"

#include <stddef.h>
#include <time.h>

#define BUSTER_OC_RULES_VERSION "2"
#define BUSTER_OC_BATCH BUSTER_OBJ_BATCH
#define BUSTER_OC_MAX_JOBS 64u
#define BUSTER_OC_SLOTS 32u
#define BUSTER_OC_OPERANDS 4u
#define BUSTER_OC_MARK UINT32_C(0x5A000000)
#define BUSTER_OC_RED_ZONE 128

enum OcRule
{
    OC_RULE_NONE,
    OC_RULE_FILE,
    OC_RULE_SECTION,
    OC_RULE_SYMBOL,
    OC_RULE_RELOCATION,
    OC_RULE_DECODE,
    OC_RULE_FUNCTION,
    OC_RULE_RELOC_FIELD,
    OC_RULE_RELOC_TARGET,
    OC_RULE_BRANCH_TARGET,
    OC_RULE_JUMP_TABLE,
    OC_RULE_FALL_THROUGH,
    OC_RULE_STACK_JOIN,
    OC_RULE_STACK_RETURN,
    OC_RULE_CALL_ALIGNMENT,
    OC_RULE_FRAME_BOUNDS,
    OC_RULE_RETURN_ADDRESS,
    OC_RULE_CALLEE_SAVED,
    OC_RULE_UNWIND_COVER,
    OC_RULE_UNWIND_ROW,
    OC_RULE_COUNT,
};

static const char* const oc_rule_names[OC_RULE_COUNT] = {
    "",
    "file",
    "section",
    "symbol",
    "relocation",
    "decode",
    "function",
    "reloc-field",
    "reloc-target",
    "branch-target",
    "jump-table",
    "fall-through",
    "stack-join",
    "stack-return",
    "call-alignment",
    "frame-bounds",
    "return-address",
    "callee-saved",
    "unwind-cover",
    "unwind-row",
};

typedef struct OcRel OcRel;
struct OcRel
{
    uint32_t section; // the one it applies to
    uint32_t sym;
    uint32_t type;
    uint32_t mark; // of a relocation in .text, the number in its field
    uint64_t offset;
    int64_t addend;
};

typedef struct Oc Oc;
struct Oc
{
    WfObj o; // its relocations and texts stay empty
    uint8_t* image;
    WfCorpusVec rels; // by section, then offset
    WfCorpusVec labels; // .text addresses that data or a lea names, sorted
    uint32_t symtab;
    uint32_t eh_section;
    uint32_t text_rel_first;
    uint32_t text_rel_end;
    enum OcRule rule;
    bool out_of_memory;
    bool undecoded; // its image is to be decoded
    bool allow_epilogue_below_rsp; // only for clang -O0, which omits .cfi_restore on ret
    WfRecord record;
};

static void oc_fail(Oc* c, enum OcRule rule, const char* function, uint64_t offset, const char* format, ...)
{
    if (c->rule == OC_RULE_NONE)
    {
        va_list args;
        va_start(args, format);
        (void)vsnprintf(c->record.detail, sizeof(c->record.detail), format, args);
        va_end(args);
        c->rule = rule;
        snprintf(c->record.rule, sizeof(c->record.rule), "%s", oc_rule_names[rule]);
        snprintf(c->record.function, sizeof(c->record.function), "%s", function);
        c->record.offset = offset;
    }
}

static bool oc_ok(const Oc* c)
{
    return c->rule == OC_RULE_NONE;
}

// ---------------------------------------------------------------------------
// The file: sections and symbols
// ---------------------------------------------------------------------------

typedef struct OcRange OcRange;
struct OcRange
{
    uint64_t start;
    uint64_t end;
    uint32_t section;
};

static int oc_by_start(const void* a, const void* b)
{
    const OcRange* const ra = (const OcRange*)a;
    const OcRange* const rb = (const OcRange*)b;
    return ra->start != rb->start ? (ra->start < rb->start ? -1 : 1) : (ra->end > rb->end) - (ra->end < rb->end);
}

static bool oc_is_text(const Oc* c, uint32_t section)
{
    return section != 0u && section == c->o.text_section;
}

static bool oc_has_flag(const Oc* c, uint32_t section, uint64_t flag)
{
    return section < c->o.section_count && (c->o.sections[section].sh_flags & flag) != 0u;
}

// One section's own fields. SHNAMES is the size of the section names.
static void oc_section(Oc* c, uint32_t i, uint64_t shnames)
{
    const WfObj* const o = &c->o;
    const Elf64_Shdr* const sh = &o->sections[i];
    const uint64_t at = (uint64_t)((const uint8_t*)sh - o->file);
    const uint64_t align = sh->sh_addralign;
    const char* const name = sh->sh_name < shnames ? o->section_names + sh->sh_name : "?";
    const bool in_file = sh->sh_type == SHT_NOBITS || (sh->sh_offset <= o->file_bytes && sh->sh_size <= o->file_bytes - sh->sh_offset);
    const bool table = sh->sh_type == SHT_RELA || sh->sh_type == SHT_SYMTAB;
    if (sh->sh_name >= shnames)
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "section %u's name is outside the names", i);
    }
    else if (!in_file)
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "section '%s' is outside the file", name);
    }
    else if ((align & (align - 1u)) != 0u)
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "the alignment of section '%s', %llu, is no power of two", name, (unsigned long long)align);
    }
    else if (sh->sh_type == SHT_STRTAB && (sh->sh_size == 0u || o->file[sh->sh_offset + sh->sh_size - 1u] != 0u))
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "the strings of '%s' don't end with a zero", name);
    }
    else if (table && (sh->sh_entsize != 24u || sh->sh_size % 24u != 0u || sh->sh_offset % 8u != 0u))
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "'%s' does not hold whole entries", name);
    }
    else if (sh->sh_type == SHT_REL)
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "'%s' has relocations without addends", name);
    }
    else if (sh->sh_type == SHT_RELA && (sh->sh_link != c->symtab || sh->sh_info == 0u || sh->sh_info >= o->section_count || sh->sh_info == i ||
                                         o->sections[sh->sh_info].sh_type == SHT_NOBITS))
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "'%s' names no symbol table or no section with bytes", name);
    }
    else if ((sh->sh_flags & SHF_EXECINSTR) != 0u && (sh->sh_flags & (SHF_WRITE | SHF_ALLOC)) != SHF_ALLOC)
    {
        oc_fail(c, OC_RULE_SECTION, "", at, "'%s' is executable, and writable or not loaded", name);
    }
}

static void oc_sections(Oc* c)
{
    WfObj* const o = &c->o;
    const Elf64_Ehdr* const eh = (const Elf64_Ehdr*)(const void*)o->file;
    if (o->file_bytes < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
        eh->e_ident[EI_DATA] != ELFDATA2LSB || eh->e_ident[EI_VERSION] != EV_CURRENT || eh->e_version != EV_CURRENT || eh->e_machine != EM_X86_64 ||
        eh->e_type != ET_REL || eh->e_phnum != 0u || eh->e_ehsize != sizeof(*eh) || eh->e_shentsize != sizeof(Elf64_Shdr) || eh->e_shoff % 8u != 0u ||
        eh->e_shoff > o->file_bytes || (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr) > o->file_bytes - eh->e_shoff || eh->e_shnum == 0u ||
        eh->e_shstrndx == 0u || eh->e_shstrndx >= eh->e_shnum)
    {
        oc_fail(c, OC_RULE_FILE, "", 0u, "not an x86-64 ELF relocatable object, or its header names sections that it doesn't have");
    }
    else
    {
        o->sections = (const Elf64_Shdr*)(const void*)(o->file + eh->e_shoff);
        o->section_count = eh->e_shnum;
        const Elf64_Shdr* const names = &o->sections[eh->e_shstrndx];
        uint32_t symtabs = 0u;
        for (uint32_t i = 1u; i < o->section_count; i += 1u)
        {
            c->symtab = o->sections[i].sh_type == SHT_SYMTAB ? i : c->symtab;
            symtabs += o->sections[i].sh_type == SHT_SYMTAB ? 1u : 0u;
        }
        if (names->sh_type != SHT_STRTAB || names->sh_offset > o->file_bytes || names->sh_size > o->file_bytes - names->sh_offset || symtabs != 1u)
        {
            oc_fail(c, OC_RULE_FILE, "", 0u, "it has no section names, or not one symbol table");
        }
        else
        {
            o->section_names = (const char*)o->file + names->sh_offset;
        }
        for (uint32_t i = 1u; i < o->section_count && oc_ok(c); i += 1u)
        {
            oc_section(c, i, names->sh_size);
        }
    }
    // No two of the headers and the sections share a byte of the file.
    OcRange* const ranges = oc_ok(c) ? (OcRange*)malloc((o->section_count + 2u) * sizeof(*ranges)) : NULL;
    if (ranges != NULL)
    {
        uint32_t n = 2u;
        bool stack_note = false;
        ranges[0] = (OcRange){ .start = 0u, .end = sizeof(*eh) };
        ranges[1] = (OcRange){ .start = eh->e_shoff, .end = eh->e_shoff + (uint64_t)o->section_count * sizeof(Elf64_Shdr) };
        for (uint32_t i = 1u; i < o->section_count; i += 1u)
        {
            const Elf64_Shdr* const sh = &o->sections[i];
            const char* const name = o->section_names + sh->sh_name;
            if (sh->sh_type != SHT_NOBITS && sh->sh_size != 0u)
            {
                ranges[n] = (OcRange){ .start = sh->sh_offset, .end = sh->sh_offset + sh->sh_size, .section = i };
                n += 1u;
            }
            if (strcmp(name, ".text") == 0 && (o->text_section != 0u || sh->sh_type != SHT_PROGBITS))
            {
                oc_fail(c, OC_RULE_SECTION, "", 0u, "there are two sections .text, or it has no bytes");
            }
            o->text_section = strcmp(name, ".text") == 0 ? i : o->text_section;
            c->eh_section = strcmp(name, ".eh_frame") == 0 ? i : c->eh_section;
            stack_note = stack_note || (strcmp(name, ".note.GNU-stack") == 0 && (sh->sh_flags & SHF_EXECINSTR) == 0u);
        }
        qsort(ranges, n, sizeof(*ranges), oc_by_start);
        for (uint32_t i = 1u; i < n; i += 1u)
        {
            if (ranges[i].start < ranges[i - 1u].end)
            {
                oc_fail(c, OC_RULE_SECTION, "", ranges[i].start, "section '%s' overlaps '%s' or a header", o->section_names + o->sections[ranges[i].section].sh_name,
                        o->section_names + o->sections[ranges[i - 1u].section].sh_name);
            }
        }
        if (!stack_note)
        {
            oc_fail(c, OC_RULE_SECTION, "", 0u, "no .note.GNU-stack, so the program would get an executable stack");
        }
        if (o->text_section != 0u && !oc_has_flag(c, o->text_section, SHF_EXECINSTR))
        {
            oc_fail(c, OC_RULE_SECTION, "", 0u, ".text is not executable");
        }
        free(ranges);
    }
}

static int oc_by_string(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static void oc_symbol(Oc* c, uint32_t i)
{
    const WfObj* const o = &c->o;
    const Elf64_Sym* const s = &o->syms[i];
    const Elf64_Shdr* const table = &o->sections[c->symtab];
    const uint64_t at = table->sh_offset + (uint64_t)i * sizeof(*s);
    const uint32_t bind = ELF64_ST_BIND(s->st_info);
    const uint32_t type = ELF64_ST_TYPE(s->st_info);
    const bool local = bind == STB_LOCAL;
    const bool defined = s->st_shndx != SHN_UNDEF && s->st_shndx < SHN_LORESERVE;
    const bool code = type == STT_FUNC || type == STT_GNU_IFUNC;
    if (s->st_name >= o->sections[table->sh_link].sh_size)
    {
        oc_fail(c, OC_RULE_SYMBOL, "", at, "symbol %u's name is outside the names", i);
    }
    else
    {
        const char* const name = o->sym_names + s->st_name;
        if (local != (i < table->sh_info))
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "symbol %u is %s", i, local ? "local, after the global ones" : "global, among the local ones");
        }
        else if (bind != STB_LOCAL && bind != STB_GLOBAL && bind != STB_WEAK)
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "symbol %u has the binding %u", i, bind);
        }
        else if ((defined && s->st_shndx >= o->section_count) || (s->st_shndx >= SHN_LORESERVE && s->st_shndx != SHN_ABS && s->st_shndx != SHN_COMMON))
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "symbol %u is in the section %u, which the object doesn't have", i, s->st_shndx);
        }
        else if (s->st_shndx == SHN_UNDEF && (local || name[0] == '\0' || s->st_value != 0u))
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "undefined symbol %u is local, has no name or has a value", i);
        }
        else if (!local && name[0] == '\0')
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "global symbol %u has no name", i);
        }
        else if (defined && (s->st_value > o->sections[s->st_shndx].sh_size || s->st_size > o->sections[s->st_shndx].sh_size - s->st_value))
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "symbol %u ends outside '%s'", i, wf_obj_section_name(o, s->st_shndx));
        }
        else if (defined && ((code && !oc_has_flag(c, s->st_shndx, SHF_EXECINSTR)) || ((type == STT_TLS) != oc_has_flag(c, s->st_shndx, SHF_TLS) && type != STT_SECTION && type != STT_NOTYPE)))
        {
            oc_fail(c, OC_RULE_SYMBOL, name, at, "symbol %u, of type %u, is in '%s'", i, type, wf_obj_section_name(o, s->st_shndx));
        }
    }
}

static void oc_symbols(Oc* c)
{
    WfObj* const o = &c->o;
    const Elf64_Shdr* const table = &o->sections[c->symtab];
    const uint32_t count = (uint32_t)(table->sh_size / sizeof(Elf64_Sym));
    if (table->sh_link == 0u || table->sh_link >= o->section_count || o->sections[table->sh_link].sh_type != SHT_STRTAB || count == 0u ||
        table->sh_info == 0u || table->sh_info > count)
    {
        oc_fail(c, OC_RULE_SYMBOL, "", table->sh_offset, "the symbol table has no names, no entries or a wrong count of local ones");
    }
    else
    {
        static const Elf64_Sym zero;
        o->syms = (const Elf64_Sym*)(const void*)(o->file + table->sh_offset);
        o->sym_count = count;
        o->sym_names = (const char*)o->file + o->sections[table->sh_link].sh_offset;
        if (memcmp(&o->syms[0], &zero, sizeof(zero)) != 0)
        {
            oc_fail(c, OC_RULE_SYMBOL, "", table->sh_offset, "symbol 0 is not empty");
        }
        for (uint32_t i = 1u; i < count && oc_ok(c); i += 1u)
        {
            oc_symbol(c, i);
        }
        const uint32_t globals = count - table->sh_info;
        const char** const names = oc_ok(c) && globals != 0u ? (const char**)malloc(globals * sizeof(*names)) : NULL;
        c->out_of_memory = c->out_of_memory || (names == NULL && oc_ok(c) && globals != 0u);
        for (uint32_t i = 0u; names != NULL && i < globals; i += 1u)
        {
            names[i] = o->sym_names + o->syms[table->sh_info + i].st_name;
        }
        if (names != NULL)
        {
            qsort(names, globals, sizeof(*names), oc_by_string);
        }
        for (uint32_t i = 1u; names != NULL && i < globals; i += 1u)
        {
            if (strcmp(names[i], names[i - 1u]) == 0)
            {
                oc_fail(c, OC_RULE_SYMBOL, names[i], table->sh_offset, "two global symbols have one name");
            }
        }
        free(names);
    }
}

// ---------------------------------------------------------------------------
// Relocations
// ---------------------------------------------------------------------------

typedef struct OcRelKind OcRelKind;
struct OcRelKind
{
    uint8_t width; // 0 for a type that this tool doesn't know
    bool pcrel; // the field holds a distance from itself
    bool tls;
    bool slot; // the distance is to a slot that the linker makes, not to the symbol
};

static OcRelKind oc_rel_kind(uint32_t type)
{
    static const OcRelKind kinds[] = {
        [R_X86_64_64] = { 8u, false, false, false },
        [R_X86_64_PC32] = { 4u, true, false, false },
        [R_X86_64_PLT32] = { 4u, true, false, false },
        [R_X86_64_GOTPCREL] = { 4u, true, false, true },
        [R_X86_64_32] = { 4u, false, false, false },
        [R_X86_64_32S] = { 4u, false, false, false },
        [R_X86_64_DTPOFF64] = { 8u, false, true, false },
        [R_X86_64_TLSGD] = { 4u, true, true, true },
        [R_X86_64_TLSLD] = { 4u, true, true, true },
        [R_X86_64_DTPOFF32] = { 4u, false, true, false },
        [R_X86_64_GOTTPOFF] = { 4u, true, true, true },
        [R_X86_64_TPOFF32] = { 4u, false, true, false },
        [R_X86_64_PC64] = { 8u, true, false, false },
        [R_X86_64_GOTPCRELX] = { 4u, true, false, true },
        [R_X86_64_REX_GOTPCRELX] = { 4u, true, false, true },
    };
    return type < sizeof(kinds) / sizeof(kinds[0]) ? kinds[type] : (OcRelKind){ 0 };
}

static int oc_rel_order(const void* a, const void* b)
{
    const OcRel* const ra = (const OcRel*)a;
    const OcRel* const rb = (const OcRel*)b;
    return ra->section != rb->section ? (ra->section < rb->section ? -1 : 1) : (ra->offset > rb->offset) - (ra->offset < rb->offset);
}

static int oc_by_u64(const void* a, const void* b)
{
    const uint64_t ua = *(const uint64_t*)a;
    const uint64_t ub = *(const uint64_t*)b;
    return (ua > ub) - (ua < ub);
}

// Where R leads, when that is in .text. END is the end of the instruction it is in, from which the processor counts, or 0.
static bool oc_rel_text(const Oc* c, const OcRel* r, uint64_t end, uint64_t* addr)
{
    const Elf64_Sym* const s = &c->o.syms[r->sym];
    const OcRelKind k = oc_rel_kind(r->type);
    *addr = s->st_value + (uint64_t)r->addend + (end != 0u && k.pcrel ? end - r->offset : 0u);
    return oc_is_text(c, s->st_shndx) && !k.slot;
}

static void oc_label(Oc* c, uint64_t addr)
{
    uint64_t* const l = (uint64_t*)wf_corpus_vec_add(&c->labels, 1u, sizeof(*l));
    if (l != NULL)
    {
        *l = addr;
    }
}

// Reads every relocation, checks it against its section and symbol, and writes a number of its own over the field of each
// one in .text.
static void oc_relocations(Oc* c)
{
    const WfObj* const o = &c->o;
    for (uint32_t i = 1u; i < o->section_count; i += 1u)
    {
        const Elf64_Shdr* const sh = &o->sections[i];
        const uint32_t count = sh->sh_type == SHT_RELA ? (uint32_t)(sh->sh_size / sizeof(Elf64_Rela)) : 0u;
        OcRel* const rels = count != 0u ? (OcRel*)wf_corpus_vec_add(&c->rels, count, sizeof(*rels)) : NULL;
        for (uint32_t k = 0u; rels != NULL && k < count && oc_ok(c); k += 1u)
        {
            Elf64_Rela r;
            const uint64_t at = sh->sh_offset + (uint64_t)k * sizeof(r);
            memcpy(&r, o->file + at, sizeof(r));
            const uint64_t sym = ELF64_R_SYM(r.r_info);
            const uint32_t type = (uint32_t)ELF64_R_TYPE(r.r_info);
            const OcRelKind kind = oc_rel_kind(type);
            const uint64_t room = o->sections[sh->sh_info].sh_size;
            const char* const name = wf_obj_section_name(o, sh->sh_info);
            rels[k] = (OcRel){ .section = sh->sh_info, .sym = (uint32_t)sym, .type = type, .offset = r.r_offset, .addend = r.r_addend };
            if (sym == 0u || sym >= o->sym_count)
            {
                oc_fail(c, OC_RULE_RELOCATION, "", at, "the relocation at %s+0x%llx names no symbol", name, (unsigned long long)r.r_offset);
            }
            else if (kind.width == 0u)
            {
                oc_fail(c, OC_RULE_RELOCATION, "", at, "the relocation at %s+0x%llx has the unknown type %u", name, (unsigned long long)r.r_offset, type);
            }
            else if (r.r_offset > room || kind.width > room - r.r_offset)
            {
                oc_fail(c, OC_RULE_RELOCATION, "", at, "the relocation at %s+0x%llx is outside its section", name, (unsigned long long)r.r_offset);
            }
            else
            {
                const Elf64_Sym* const s = &o->syms[sym];
                const bool tls = ELF64_ST_TYPE(s->st_info) == STT_TLS || (s->st_shndx < SHN_LORESERVE && oc_has_flag(c, s->st_shndx, SHF_TLS));
                if ((kind.tls && !tls && s->st_shndx != SHN_UNDEF) || (!kind.tls && tls && oc_has_flag(c, sh->sh_info, SHF_ALLOC)))
                {
                    oc_fail(c, OC_RULE_RELOCATION, "", at, "the relocation at %s+0x%llx, of type %u, names a symbol that is %sthread-local", name,
                            (unsigned long long)r.r_offset, type, tls ? "" : "not ");
                }
            }
        }
    }
    OcRel* const rels = (OcRel*)c->rels.data;
    c->out_of_memory = c->out_of_memory || c->rels.failed;
    if (oc_ok(c) && c->rels.count != 0u)
    {
        qsort(rels, c->rels.count, sizeof(*rels), oc_rel_order);
    }
    for (uint32_t i = 0u; i < c->rels.count && oc_ok(c); i += 1u)
    {
        OcRel* const r = &rels[i];
        const uint32_t width = oc_rel_kind(r->type).width;
        uint64_t addr = 0u;
        if (i != 0u && rels[i - 1u].section == r->section && rels[i - 1u].offset + oc_rel_kind(rels[i - 1u].type).width > r->offset)
        {
            oc_fail(c, OC_RULE_RELOCATION, "", r->offset, "two relocations at %s+0x%llx overlap", wf_obj_section_name(o, r->section), (unsigned long long)r->offset);
        }
        else if (oc_is_text(c, r->section))
        {
            r->mark = BUSTER_OC_MARK + (i & 0xFFFFFFu);
            const uint64_t field = width == 8u ? ((uint64_t)r->mark << 32) | r->mark : r->mark;
            memcpy(c->image + o->sections[r->section].sh_offset + r->offset, &field, width);
            c->text_rel_first = c->text_rel_end == 0u ? i : c->text_rel_first;
            c->text_rel_end = i + 1u;
        }
        else if (r->section != c->eh_section && oc_has_flag(c, r->section, SHF_ALLOC) && !oc_rel_kind(r->type).pcrel && oc_rel_text(c, r, 0u, &addr))
        {
            oc_label(c, addr);
        }
    }
}

// What another object would have to define has a symbol only if a relocation names it, since a linker takes a member out of a static library
// for each: no object that is only declared (#6318), and no function whose address nothing needs (#6423).
static void oc_open_symbols(Oc* c)
{
    const WfObj* const o = &c->o;
    const OcRel* const rels = (const OcRel*)c->rels.data;
    bool* const named = (bool*)calloc((size_t)o->sym_count + 1u, sizeof(bool));
    c->out_of_memory = c->out_of_memory || named == NULL;
    for (uint32_t i = 0u; i < c->rels.count && oc_ok(c); i += 1u)
    {
        named[rels[i].sym] = true;
    }
    for (uint32_t i = 1u; i < o->sym_count && oc_ok(c); i += 1u)
    {
        const Elf64_Sym* const s = &o->syms[i];
        if (s->st_shndx == SHN_UNDEF && !named[i])
        {
            oc_fail(c, OC_RULE_SYMBOL, o->sym_names + s->st_name, o->sections[c->symtab].sh_offset + (uint64_t)i * sizeof(*s), "no relocation names the undefined symbol %u", i);
        }
    }
    free(named);
}

// ---------------------------------------------------------------------------
// The bytes: functions, instructions, and the relocations in them
// ---------------------------------------------------------------------------

static void oc_functions(Oc* c)
{
    WfObj* const o = &c->o;
    for (uint32_t i = 1u; i < o->sym_count; i += 1u)
    {
        const Elf64_Sym* const s = &o->syms[i];
        const uint32_t type = ELF64_ST_TYPE(s->st_info);
        if ((type == STT_FUNC || type == STT_GNU_IFUNC) && s->st_shndx != SHN_UNDEF)
        {
            if (!oc_is_text(c, s->st_shndx))
            {
                c->record.functions += 1u;
                wf_record_fallback(&c->record, o->sym_names + s->st_name, "the function is not in .text");
            }
            else if (s->st_size != 0u)
            {
                WfObjFunc* const f = (WfObjFunc*)wf_corpus_vec_add(&o->funcs, 1u, sizeof(*f));
                if (f != NULL)
                {
                    *f = (WfObjFunc){ .name = o->sym_names + s->st_name, .start = s->st_value, .end = s->st_value + s->st_size };
                }
            }
        }
    }
    WfObjFunc* const funcs = (WfObjFunc*)o->funcs.data;
    if (o->funcs.count != 0u)
    {
        qsort(funcs, o->funcs.count, sizeof(*funcs), wf_obj_by_addr);
    }
    // Aliases are one function.
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < o->funcs.count; i += 1u)
    {
        const WfObjFunc* const last = kept != 0u ? &funcs[kept - 1u] : NULL;
        const bool alias = last != NULL && last->start == funcs[i].start && last->end == funcs[i].end;
        if (last != NULL && !alias && funcs[i].start < last->end)
        {
            oc_fail(c, OC_RULE_FUNCTION, funcs[i].name, funcs[i].start, "it overlaps '%s'", last->name);
        }
        funcs[kept] = alias ? funcs[kept] : funcs[i];
        kept += alias ? 0u : 1u;
    }
    o->funcs.count = kept;
    c->record.functions += kept;
}

static const WfObjInsn* oc_insns(const Oc* c)
{
    return (const WfObjInsn*)c->o.insns.data;
}

static bool oc_in_table(const Oc* c, uint64_t addr)
{
    bool inside = false;
    for (uint32_t i = 0u; i < c->o.tables.count; i += 1u)
    {
        const WfObjTable* const t = &((const WfObjTable*)c->o.tables.data)[i];
        inside = inside || (addr >= t->start && addr < t->start + (uint64_t)t->entries * 4u);
    }
    return inside;
}

static bool oc_is_prefix(const WfObjInsn* in)
{
    return strncmp(in->mnemonic, "rep", 3u) == 0;
}

// The instruction that starts at ADDR, or UINT32_MAX. The bytes of a jump table are none, nor is what follows a rep prefix.
static uint32_t oc_insn_at(const Oc* c, uint64_t addr)
{
    const uint32_t i = wf_obj_insn_at(&c->o, addr);
    const bool starts = i < c->o.insns.count && oc_insns(c)[i].addr == addr && !oc_in_table(c, addr) && (i == 0u || !oc_is_prefix(&oc_insns(c)[i - 1u]));
    return starts ? i : UINT32_MAX;
}

static const WfObjFunc* oc_func_at(const Oc* c, uint64_t addr)
{
    const WfObjFunc* const f = wf_obj_func_at(&c->o, addr);
    return f != NULL && addr < f->end ? f : NULL;
}

static const char* oc_func_name(const Oc* c, uint64_t addr)
{
    const WfObjFunc* const f = oc_func_at(c, addr);
    return f != NULL ? f->name : "";
}

static bool oc_is_filler(const WfObjInsn* in)
{
    return in->padding || wf_obj_is(in, "int3", "") || wf_obj_is(in, "addb", "%al, (%rax)") || (strstr(in->mnemonic, "nop") != NULL);
}

// Whether IN takes an address from the place it is at, with a REX.B, which does nothing there. buster-cc marks some of these while it compiles
// a unit, and takes the marks out at its end (#6423).
static bool oc_is_marked(const Oc* c, const WfObjInsn* in)
{
    const uint8_t rex = c->image[c->o.sections[c->o.text_section].sh_offset + in->addr];
    return (rex & 0xF1u) == 0x41u && strncmp(in->mnemonic, "lea", 3u) == 0 && strstr(in->operands, "(%rip)") != NULL;
}

// Every byte of .text is in an instruction, functions start and end with one, and nothing but filler is outside them.
static void oc_layout(Oc* c)
{
    WfObj* const o = &c->o;
    WfObjFunc* const funcs = (WfObjFunc*)o->funcs.data;
    const WfObjInsn* const insns = oc_insns(c);
    uint64_t at = 0u;
    uint32_t k = 0u;
    for (uint32_t i = 0u; i < o->insns.count && oc_ok(c); i += 1u)
    {
        const WfObjInsn* const in = &insns[i];
        while (k < o->funcs.count && funcs[k].end <= in->addr)
        {
            k += 1u;
        }
        const WfObjFunc* const f = k < o->funcs.count && funcs[k].start < in->addr + in->size ? &funcs[k] : NULL;
        if (in->addr != at || in->mnemonic[0] == '<' || in->size == 0u)
        {
            oc_fail(c, OC_RULE_DECODE, f != NULL ? f->name : "", at, "the bytes are no instruction");
        }
        else if (f == NULL && !oc_is_filler(in))
        {
            oc_fail(c, OC_RULE_FUNCTION, "", at, "there is code outside the functions: %s %s", in->mnemonic, in->operands);
        }
        else if (f != NULL && (f->start > in->addr || f->end < in->addr + in->size))
        {
            oc_fail(c, OC_RULE_FUNCTION, f->name, at, "it starts or ends inside an instruction");
        }
        else if (f != NULL && oc_is_marked(c, in))
        {
            oc_fail(c, OC_RULE_DECODE, f->name, at, "a REX.B that does nothing: %s %s", in->mnemonic, in->operands);
        }
        at = in->addr + in->size;
    }
    if (o->text_section != 0u && at != o->sections[o->text_section].sh_size)
    {
        oc_fail(c, OC_RULE_DECODE, "", at, "the decoding ends before .text does");
    }
    for (uint32_t i = 0u; i < o->funcs.count && oc_ok(c); i += 1u)
    {
        funcs[i].insn_first = wf_obj_insn_at(o, funcs[i].start);
        funcs[i].insn_end = wf_obj_insn_at(o, funcs[i].end);
    }
}

static bool oc_is_branch(const WfObjInsn* in)
{
    return in->mnemonic[0] == 'j' || strncmp(in->mnemonic, "call", 4u) == 0 || strncmp(in->mnemonic, "loop", 4u) == 0;
}

// Whether the operands of IN show NUMBER as VALUE after START, which is where an operand's number starts.
static bool oc_shows(const char* text, uint64_t number)
{
    char* end = NULL;
    const uint64_t value = strtoull(text, &end, 16);
    return end != text && value == number;
}

// Whether the field of R is the operand of IN that its type calls for: a branch's target, a displacement from %rip, a
// displacement or a constant. The number that was written over the field shows it.
static bool oc_rel_in_operand(const WfObjInsn* in, const OcRel* r)
{
    const OcRelKind k = oc_rel_kind(r->type);
    const char* const ops = in->operands;
    const uint64_t end = in->addr + in->size;
    bool found = false;
    if (oc_is_branch(in) && ops[0] != '*')
    {
        found = k.pcrel && !k.slot && oc_shows(ops, end + r->mark) && r->offset + k.width == end;
    }
    else
    {
        const uint64_t number = k.width == 8u ? ((uint64_t)r->mark << 32) | r->mark : r->mark;
        for (const char* p = strstr(ops, "0x"); p != NULL && !found; p = strstr(p + 2, "0x"))
        {
            const bool constant = p != ops && p[-1] == '$';
            const bool wide = strncmp(in->mnemonic, "movabs", 6u) == 0;
            const bool rip = !constant && strncmp(p + 2u + strspn(p + 2, "0123456789abcdef"), "(%rip", 5u) == 0;
            found = oc_shows(p, number) && wide == (k.width == 8u) && rip == k.pcrel && (p == ops || p[-1] != '-');
        }
    }
    return found;
}

// A direct branch at IN to ADDR: a jump stays in its function or starts another one, a call starts one.
static void oc_branch(Oc* c, const WfObjInsn* in, uint64_t addr, enum OcRule rule)
{
    const WfObjFunc* const from = oc_func_at(c, in->addr);
    const WfObjFunc* const to = oc_func_at(c, addr);
    const bool call = strncmp(in->mnemonic, "call", 4u) == 0;
    const bool starts = to != NULL && to->start == addr;
    const bool inside = !call && to != NULL && to == from && oc_insn_at(c, addr) != UINT32_MAX;
    if (from != NULL && !starts && !inside)
    {
        oc_fail(c, rule, from->name, in->addr, "%s to .text+0x%llx, which is %s", in->mnemonic, (unsigned long long)addr,
                to == NULL ? "in no function" : call || to != from ? "not the start of a function" : "inside an instruction or a jump table");
    }
}

// Whether R names a place in another section of code by the section, as a compiler does for the cold part of a function.
static bool oc_to_section(const Oc* c, const OcRel* r)
{
    const Elf64_Sym* const s = &c->o.syms[r->sym];
    return ELF64_ST_TYPE(s->st_info) == STT_SECTION && !oc_is_text(c, s->st_shndx) && oc_has_flag(c, s->st_shndx, SHF_EXECINSTR);
}

static void oc_text_relocations(Oc* c)
{
    WfObj* const o = &c->o;
    WfObjInsn* const insns = (WfObjInsn*)o->insns.data;
    const OcRel* const rels = (const OcRel*)c->rels.data;
    uint32_t r = c->text_rel_first;
    for (uint32_t i = 0u; i < o->insns.count && oc_ok(c); i += 1u)
    {
        WfObjInsn* const in = &insns[i];
        const uint64_t end = in->addr + in->size;
        in->rel_first = r;
        for (; r < c->text_rel_end && rels[r].offset < end && oc_ok(c); r += 1u)
        {
            const Elf64_Sym* const s = &o->syms[rels[r].sym];
            const OcRelKind k = oc_rel_kind(rels[r].type);
            const char* const name = oc_func_name(c, in->addr);
            const bool branch = oc_is_branch(in) && in->operands[0] != '*';
            uint64_t addr = 0u;
            in->rel_count += 1u;
            if (oc_in_table(c, in->addr) || !oc_rel_in_operand(in, &rels[r]))
            {
                oc_fail(c, OC_RULE_RELOC_FIELD, name, rels[r].offset, "a relocation of type %u and %u bytes is not on such an operand of '%s'", rels[r].type, k.width,
                        in->mnemonic);
            }
            else if (oc_rel_text(c, &rels[r], end, &addr))
            {
                if (branch)
                {
                    oc_branch(c, in, addr, OC_RULE_RELOC_TARGET);
                }
                else
                {
                    oc_label(c, addr);
                }
            }
            else if (branch && !oc_to_section(c, &rels[r]) && (addr != s->st_value || ELF64_ST_TYPE(s->st_info) == STT_OBJECT || ELF64_ST_TYPE(s->st_info) == STT_TLS))
            {
                oc_fail(c, OC_RULE_RELOC_TARGET, name, rels[r].offset, "%s to %lld bytes from '%s', or to data", in->mnemonic, (long long)(addr - s->st_value),
                        o->sym_names + s->st_name);
            }
        }
        if (in->rel_count == 0u && oc_is_branch(in) && in->operands[0] != '*')
        {
            oc_branch(c, in, strtoull(in->operands, NULL, 16), OC_RULE_BRANCH_TARGET);
        }
        else if (in->rel_count == 0u && strncmp(in->mnemonic, "lea", 3u) == 0 && strstr(in->operands, "(%rip)") != NULL && wf_obj_table_at(o, end + (uint64_t)strtoll(in->operands, NULL, 16)) == NULL &&
                 !oc_in_table(c, end + (uint64_t)strtoll(in->operands, NULL, 16)))
        {
            oc_label(c, end + (uint64_t)strtoll(in->operands, NULL, 16));
        }
    }
    if (r < c->text_rel_end)
    {
        oc_fail(c, OC_RULE_RELOC_FIELD, "", rels[r].offset, "a relocation is not in an instruction");
    }
    for (uint32_t i = 0u; i < o->tables.count && oc_ok(c); i += 1u)
    {
        const WfObjTable* const t = &((const WfObjTable*)o->tables.data)[i];
        const WfObjFunc* const f = oc_func_at(c, t->start);
        for (uint32_t e = 0u; e < t->entries && oc_ok(c); e += 1u)
        {
            const uint64_t addr = wf_obj_table_target(o, t, e);
            if (f == NULL || t->start + (uint64_t)t->entries * 4u > f->end || oc_func_at(c, addr) != f || oc_insn_at(c, addr) == UINT32_MAX)
            {
                oc_fail(c, OC_RULE_JUMP_TABLE, f != NULL ? f->name : "", t->start + (uint64_t)e * 4u, "entry %u leads to .text+0x%llx, no instruction of the function", e,
                        (unsigned long long)addr);
            }
        }
    }
    uint64_t* const labels = (uint64_t*)c->labels.data;
    if (c->labels.count != 0u)
    {
        qsort(labels, c->labels.count, sizeof(*labels), oc_by_u64);
    }
    for (uint32_t i = 0u; i < c->labels.count && oc_ok(c); i += 1u)
    {
        if (oc_func_at(c, labels[i]) == NULL || oc_insn_at(c, labels[i]) == UINT32_MAX)
        {
            oc_fail(c, OC_RULE_RELOC_TARGET, oc_func_name(c, labels[i]), labels[i], "an address in the code is taken that is no instruction's");
        }
    }
}

#include "objcheck_flow.c"

// ---------------------------------------------------------------------------
// One object
// ---------------------------------------------------------------------------

// Everything before the decoding. FILE becomes C's own.
static void oc_begin(Oc* c, uint8_t* file, uint64_t bytes)
{
    memset(c, 0, sizeof(*c));
    c->o.file = file;
    c->o.file_bytes = bytes;
    c->image = file != NULL ? (uint8_t*)malloc(bytes + 1u) : NULL;
    if (file == NULL)
    {
        oc_fail(c, OC_RULE_FILE, "", 0u, "can't read it");
    }
    else if (c->image != NULL)
    {
        memcpy(c->image, file, bytes);
        wf_sha256_hex(file, bytes, c->record.object_sha256);
        oc_sections(c);
        if (oc_ok(c))
        {
            oc_symbols(c);
        }
        if (oc_ok(c))
        {
            oc_relocations(c);
            oc_open_symbols(c);
        }
        if (oc_ok(c))
        {
            oc_functions(c);
        }
    }
    c->out_of_memory = c->out_of_memory || (file != NULL && c->image == NULL);
}

static bool oc_has_code(const Oc* c)
{
    return oc_ok(c) && c->o.text_section != 0u && c->o.sections[c->o.text_section].sh_size != 0u;
}

// Decodes those of COUNT objects that need it.
static void oc_decode_once(Oc* const* cs, uint32_t count, const char* objdump)
{
    WfObj* os[BUSTER_OC_BATCH];
    const uint8_t* images[BUSTER_OC_BATCH];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        if (cs[i]->undecoded)
        {
            os[n] = &cs[i]->o;
            images[n] = cs[i]->image;
            n += 1u;
        }
    }
    (void)wf_obj_decode(os, images, n, objdump);
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        if (os[i]->decoded == NULL)
        {
            wf_obj_fail(os[i], "'%s' failed", objdump);
        }
    }
}

// Decodes COUNT objects, at most BUSTER_OC_BATCH, and finds their jump tables. A table's bytes also throw off the decoding
// of what follows them, another table among it, so an object with tables is decoded again without them.
static void oc_decode(Oc* const* cs, uint32_t count, const char* objdump)
{
    uint32_t left = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        cs[i]->undecoded = oc_has_code(cs[i]);
        left += cs[i]->undecoded ? 1u : 0u;
    }
    while (left != 0u)
    {
        oc_decode_once(cs, count, objdump);
        left = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            if (cs[i]->undecoded)
            {
                wf_obj_read_listing(&cs[i]->o);
                cs[i]->undecoded = cs[i]->o.error[0] == '\0' && !cs[i]->out_of_memory && wf_obj_find_tables(&cs[i]->o, cs[i]->image) != 0u;
                left += cs[i]->undecoded ? 1u : 0u;
            }
        }
    }
}

// Everything after the decoding.
static void oc_end(Oc* c)
{
    WfObj* const o = &c->o;
    if (oc_has_code(c))
    {
        if (o->error[0] != '\0')
        {
            oc_fail(c, OC_RULE_DECODE, "", 0u, "%s", o->error);
        }
        if (oc_ok(c))
        {
            oc_layout(c);
        }
        if (oc_ok(c))
        {
            oc_text_relocations(c);
        }
        if (oc_ok(c))
        {
            oc_flow(c);
        }
    }
    if (c->out_of_memory || o->funcs.failed || o->insns.failed || o->tables.failed || c->labels.failed)
    {
        c->rule = OC_RULE_NONE;
        oc_fail(c, OC_RULE_FILE, "", 0u, "out of memory");
    }
    c->record.checked = c->rule == OC_RULE_NONE ? c->record.checked : 0u;
}

static void oc_free(Oc* c)
{
    wf_obj_free(&c->o);
    free(c->image);
    free(c->rels.data);
    free(c->labels.data);
}

#include "objcheck_faults.c"

// ---------------------------------------------------------------------------
// The program
// ---------------------------------------------------------------------------

typedef struct OcOptions OcOptions;
struct OcOptions
{
    const char* objdump;
    const char* record;
    uint32_t jobs;
    bool faults;
    bool allow_epilogue_below_rsp;
    const char* expect;
    const char* mode;
    WfCorpusVec paths; // char*
    WfCorpusVec lists; // the text of each @LIST, which the paths point into
};

static void oc_add_path(OcOptions* opt, char* path)
{
    char** const p = (char**)wf_corpus_vec_add(&opt->paths, 1u, sizeof(*p));
    if (p != NULL)
    {
        *p = path;
    }
}

static bool oc_add_list(OcOptions* opt, const char* path)
{
    uint64_t bytes = 0u;
    char* const text = (char*)wf_corpus_read_file(path, &bytes);
    char** const kept = (char**)wf_corpus_vec_add(&opt->lists, 1u, sizeof(*kept));
    if (kept != NULL)
    {
        *kept = text;
    }
    char* rest = NULL;
    for (char* line = text != NULL ? strtok_r(text, "\n", &rest) : NULL; line != NULL; line = strtok_r(NULL, "\n", &rest))
    {
        oc_add_path(opt, line);
    }
    return text != NULL;
}

// Hashes the file at PATH; false, after a message, when it can't.
static bool oc_hash_file(const char* path, char out[65])
{
    uint64_t bytes = 0u;
    uint8_t* const data = wf_corpus_read_file(path, &bytes);
    if (data != NULL)
    {
        wf_sha256_hex(data, bytes, out);
    }
    else
    {
        fprintf(stderr, "wf_objcheck: can't read '%s'\n", path);
    }
    free(data);
    return data != NULL;
}

// Checks every JOBS-th batch of the objects, from the JOB-th on.
static void oc_work(const OcOptions* opt, uint32_t job, WfRecord* records)
{
    char** const paths = (char**)opt->paths.data;
    const uint32_t count = opt->paths.count;
    static Oc objects[BUSTER_OC_BATCH];
    Oc* cs[BUSTER_OC_BATCH];
    for (uint32_t first = job * BUSTER_OC_BATCH; first < count; first += opt->jobs * BUSTER_OC_BATCH)
    {
        const uint32_t n = count - first < BUSTER_OC_BATCH ? count - first : BUSTER_OC_BATCH;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            uint64_t bytes = 0u;
            uint8_t* const file = wf_corpus_read_file(paths[first + i], &bytes);
            cs[i] = &objects[i];
            oc_begin(cs[i], file, bytes);
            cs[i]->allow_epilogue_below_rsp = opt->allow_epilogue_below_rsp;
        }
        oc_decode(cs, n, opt->objdump);
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            oc_end(cs[i]);
            records[first + i] = cs[i]->record;
            oc_free(cs[i]);
        }
    }
}

// The lines of --expect's file: MODE, OBJECT, RULE or "fallback", FUNCTION and why, with tabs between. An object is named by
// the end of its path. A # starts a comment.
typedef struct OcExpectLine OcExpectLine;
struct OcExpectLine
{
    char* field[5];
    bool used;
};

typedef struct OcExpect OcExpect;
struct OcExpect
{
    char* text;
    WfCorpusVec lines;
};

static bool oc_expect_read(OcExpect* e, const char* path)
{
    uint64_t bytes = 0u;
    e->text = (char*)wf_corpus_read_file(path, &bytes);
    bool ok = e->text != NULL;
    char* rest = NULL;
    for (char* line = ok ? strtok_r(e->text, "\n", &rest) : NULL; line != NULL && ok; line = strtok_r(NULL, "\n", &rest))
    {
        OcExpectLine* const l = line[0] != '#' ? (OcExpectLine*)wf_corpus_vec_add(&e->lines, 1u, sizeof(*l)) : NULL;
        for (uint32_t k = 0u; k < 5u && l != NULL && ok; k += 1u)
        {
            l->field[k] = line;
            line = k < 4u ? strchr(line, '\t') : line;
            ok = line != NULL;
            if (ok && k < 4u)
            {
                *line = '\0';
                line += 1;
            }
        }
    }
    return ok && !e->lines.failed;
}

static bool oc_expected(OcExpect* e, const char* mode, const char* path, const char* rule, const char* function)
{
    bool found = false;
    for (uint32_t i = 0u; i < e->lines.count && !found; i += 1u)
    {
        OcExpectLine* const l = &((OcExpectLine*)e->lines.data)[i];
        const size_t tail = strlen(l->field[1]);
        const size_t len = strlen(path);
        found = !l->used && mode != NULL && strcmp(l->field[0], mode) == 0 && len > tail && path[len - tail - 1u] == '/' && strcmp(path + len - tail, l->field[1]) == 0 &&
                strcmp(l->field[2], rule) == 0 && strcmp(l->field[3], function) == 0;
        l->used = l->used || found;
    }
    return found;
}

// How many of MODE's lines nothing matched, which it prints.
static uint32_t oc_expected_left(const OcExpect* e, const char* mode)
{
    uint32_t left = 0u;
    for (uint32_t i = 0u; i < e->lines.count; i += 1u)
    {
        const OcExpectLine* const l = &((const OcExpectLine*)e->lines.data)[i];
        if (!l->used && mode != NULL && strcmp(l->field[0], mode) == 0)
        {
            printf("expected, but did not happen: %s %s in %s\n", l->field[2], l->field[3], l->field[1]);
            left += 1u;
        }
    }
    return left;
}

// Checks the objects, in several processes, and writes their records. Returns the exit status.
static int oc_check(const OcOptions* opt, const WfRecordRun* run)
{
    char** const paths = (char**)opt->paths.data;
    const uint32_t count = opt->paths.count;
    const size_t bytes = (size_t)count * sizeof(WfRecord);
    WfRecord* const records = (WfRecord*)mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    bool ok = records != MAP_FAILED;
    OcExpect expect = { 0 };
    if (ok && opt->expect != NULL && !oc_expect_read(&expect, opt->expect))
    {
        fprintf(stderr, "wf_objcheck: '%s' can't be read, or has a line without five fields\n", opt->expect);
        ok = false;
    }
    struct timespec t0;
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid_t pids[BUSTER_OC_MAX_JOBS];
    const uint32_t batches = (count + BUSTER_OC_BATCH - 1u) / BUSTER_OC_BATCH;
    const uint32_t started = !ok ? 0u : batches < opt->jobs ? batches : opt->jobs;
    fflush(NULL);
    for (uint32_t j = 0u; j < started; j += 1u)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            oc_work(opt, j, records);
            _exit(0);
        }
    }
    for (uint32_t j = 0u; j < started; j += 1u)
    {
        int status = -1;
        while (pids[j] > 0 && waitpid(pids[j], &status, 0) < 0 && errno == EINTR)
        {
        }
        ok = ok && pids[j] > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!ok)
    {
        fprintf(stderr, "wf_objcheck: a worker failed\n");
    }
    FILE* const out = ok && opt->record != NULL ? fopen(opt->record, "w") : NULL;
    if (ok && opt->record != NULL && out == NULL)
    {
        fprintf(stderr, "wf_objcheck: can't write '%s'\n", opt->record);
        ok = false;
    }
    uint32_t failed = 0u;
    uint32_t functions = 0u;
    uint32_t checked = 0u;
    uint32_t fallbacks = 0u;
    uint32_t unexpected = 0u;
    bool written = true;
    for (uint32_t i = 0u; ok && i < count; i += 1u)
    {
        const WfRecord* const r = &records[i];
        functions += r->functions;
        checked += r->checked;
        if (r->rule[0] != '\0')
        {
            failed += 1u;
            unexpected += oc_expected(&expect, opt->mode, paths[i], r->rule, r->function) ? 0u : 1u;
            printf("%s: FAIL %s: %s%s0x%llx: %s\n", paths[i], r->rule, r->function, r->function[0] != '\0' ? " at " : "", (unsigned long long)r->offset, r->detail);
        }
        for (uint32_t k = 0u; k < r->reason_count; k += 1u)
        {
            fallbacks += r->fallbacks[k].count;
            unexpected += opt->expect != NULL && (r->fallbacks[k].count != 1u || !oc_expected(&expect, opt->mode, paths[i], "fallback", r->fallbacks[k].first)) ? 1u : 0u;
            printf("%s: %u function%s not followed: %s (%s)\n", paths[i], r->fallbacks[k].count, r->fallbacks[k].count != 1u ? "s" : "", r->fallbacks[k].reason, r->fallbacks[k].first);
        }
        if (out != NULL)
        {
            static char text[BUSTER_WF_RECORD_TEXT];
            const size_t length = wf_record_text(text, sizeof(text), run, paths[i], r);
            written = written && length != 0u && fwrite(text, 1u, length, out) == length;
        }
    }
    if (out != NULL && (fclose(out) != 0 || !written))
    {
        fprintf(stderr, "wf_objcheck: can't write '%s'\n", opt->record);
        ok = false;
    }
    if (ok)
    {
        printf("wf_objcheck: %u objects, %u failed; %u functions, %u checked, %u not followed; %.2f s\n", count, failed, functions, checked, fallbacks,
               (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9);
    }
    if (ok && opt->expect != NULL)
    {
        const uint32_t stale = oc_expected_left(&expect, opt->mode);
        printf("wf_objcheck: %u of these are not in '%s', and %u of its lines did not happen\n", unexpected, opt->expect, stale);
        ok = unexpected == 0u && stale == 0u;
    }
    if (records != MAP_FAILED)
    {
        (void)munmap(records, bytes);
    }
    free(expect.lines.data);
    free(expect.text);
    // Without a list, a failure fails and a fallback is only printed.
    return ok && unexpected == 0u ? 0 : 1;
}

int main(int argc, char** argv)
{
    OcOptions opt = {
        .objdump = "llvm-objdump",
        .jobs = 1u,
    };
    WfRecordRun run = {
        .tool = "wf_objcheck",
        .rules = BUSTER_OC_RULES_VERSION,
    };
    bool usage = false;
    for (int i = 1; i < argc && !usage; i += 1)
    {
        const bool more = i + 1 < argc;
        if (strcmp(argv[i], "--faults") == 0)
        {
            opt.faults = true;
        }
        else if (strcmp(argv[i], "--allow-epilogue-below-rsp") == 0)
        {
            opt.allow_epilogue_below_rsp = true;
        }
        else if (strcmp(argv[i], "--expect") == 0 && more)
        {
            opt.expect = argv[++i];
        }
        else if (strcmp(argv[i], "--record") == 0 && more)
        {
            opt.record = argv[++i];
        }
        else if (strcmp(argv[i], "--producer") == 0 && more)
        {
            run.producer = argv[++i];
        }
        else if (strcmp(argv[i], "--mode") == 0 && more)
        {
            run.mode = argv[++i];
            opt.mode = run.mode;
        }
        else if (strcmp(argv[i], "--objdump") == 0 && more)
        {
            opt.objdump = argv[++i];
        }
        else if (strcmp(argv[i], "--jobs") == 0 && more)
        {
            opt.jobs = (uint32_t)strtoul(argv[++i], NULL, 10);
            usage = opt.jobs == 0u || opt.jobs > BUSTER_OC_MAX_JOBS;
        }
        else if (argv[i][0] == '@')
        {
            usage = !oc_add_list(&opt, argv[i] + 1);
        }
        else
        {
            usage = argv[i][0] == '-';
            oc_add_path(&opt, argv[i]);
        }
    }
    int result;
    if (usage || opt.paths.count == 0u || opt.paths.failed || opt.lists.failed)
    {
        fprintf(stderr, "usage: wf_objcheck [--record F] [--producer PATH] [--mode MODE] [--jobs N] [--expect F] [--objdump PATH] [--allow-epilogue-below-rsp] FILE.o ... [@LIST]\n"
                        "       wf_objcheck --faults [--objdump PATH] FILE.o ...\n");
        result = 2;
    }
    else if (opt.faults)
    {
        result = oc_faults((char**)opt.paths.data, opt.paths.count, opt.objdump);
    }
    else
    {
        const bool hashed = oc_hash_file("/proc/self/exe", run.tool_sha256) && (run.producer == NULL || oc_hash_file(run.producer, run.producer_sha256));
        result = hashed ? oc_check(&opt, &run) : 1;
    }
    for (uint32_t i = 0u; i < opt.lists.count; i += 1u)
    {
        free(((char**)opt.lists.data)[i]);
    }
    free(opt.lists.data);
    free(opt.paths.data);
    return result;
}
