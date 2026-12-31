// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_equiv: whether our compilers' machine code does what clang's does, for every input (#6249).
//
// For each function of a C file it compares the code of buster-cc, or of buster-opt -O2, with clang's at -O0: the same
// result, the same calls with the same arguments, and the same memory on every path. Nothing runs, so any C file is a test.
// The idea is that of Rui Ueyama's sail-x86 (arXiv 2611.40606), which proves a rewritten block of machine code equal to the
// original. Here clang's code is the original. None of its code is used.
//
//   wf_equiv [options] FILE.c ... [-- FLAGS]     judges both compilers' code. FLAGS go to clang's preprocessor
//   wf_equiv pair [options] A.c [B.c] [-- FLAGS] two versions of vector kernels, both compiled by clang: A.c for Zen 5 and as C says
//                                                it, and B.c, or A.c again, for AVX2 and as it would run
//   wf_equiv layer [options] HEADER              the same for each operation of the engine's vector layer, isa.h: whether it does
//                                                what the AVX-512 instruction of its name does. All must be proved
//   wf_equiv --self-test [options] [FILE.c ...]  the rules, on pairs that are equal and pairs that aren't, and what the tool says
//                                                that instructions do against this processor, those of the FILEs' code too
//
//   --clang P, --cc P, --opt P   the compilers. Without --cc or --opt, that one is left out
//   --other-cc P, --other-opt P  the same compilers from another build, as the engine's other host version (#6507). Each has to write the
//                                object that is judged here, byte for byte, so that the verdicts are about both builds
//   --llvm-objdump P             the decoder
//   --list F                     more units, one a line: NAME, a tab, the C file, and after another tab its flags, with tabs
//                                between them if there is one, and else with spaces
//   --known F                    what is expected: UNIT, cc, opt or both, FUNCTION, a class and a reason, with a tab between
//                                them. The classes are `differs` and `order`, for functions, for static objects as `data NAME`
//                                and for the `symbol table`, and `refused` for units that don't compile, whose function is `-`. A
//                                compiler that crashes or fails without an error has `failed`, which can't be expected.
//                                Anything else of these classes fails, and so does a line that doesn't happen. `at least` has a
//                                number instead of a reason: of the functions of a group, UNIT's name up to a '/', that must be
//                                proved. A unit with lines of the class `proved` or `proved to 3 turns` needs one for each function,
//                                and any other verdict fails.
//                                For `layer`: the name of an operation, `every input`, `chosen masks` or `no defined result`, and the
//                                immediates as 0-255 or 1,2,4,8, or - if it takes none
//   --function N                 this function alone, with the machine code of both sides
//   --jobs N                     processes (all processors)
//   --steps N                    the most that one function may take (6000000). They are counted, so a verdict is the same on
//                                every machine
//   --all                        a line for every function
//   --times                      with the last attempt's number and the microseconds taken
//   --own-preprocessor           our compilers read the C file itself, and not what clang's preprocessor makes of it
//   --first F, --second F        of a pair: the flags for the processor of each version
//   --turns N                    of a pair: how often each loop is followed (3), up to 64. A loop over the bits of a mask ends by itself
//                                after as many turns as there are bits, so that is a proof for every mask
//   --every-form                 the self-test tests all forms of vector instructions, and not one in eight
//
// The verdicts:
//
//   proved                  for every input. Our code may read something at another time than clang's where C leaves that open
//   proved to 3 turns       for every input that goes round each loop at most so often
//   proved in part          the same for fewer turns, where the steps didn't suffice for 3, or some code takes more turns to get to
//   wide                    proved, but our code also reads and writes back the rest of a bit-field's unit, which may only be
//                           padding or fields of the same run (#6255). The tool doesn't look at which it is
//   order                   there is no difference if calls, or calls and stores, leave alone what is read around them, but
//                           whether C leaves their order open isn't known
//   undefined               every path of clang's code ends in undefined behaviour
//   differs                 with what differs. There are inputs that show it
//   undecided               with the reason
//
// The files, all of one unit: tests/compiler/equiv_term.c has values, tests/compiler/equiv_x86.c instructions and tests/compiler/equiv_vector.c
// those of vectors, tests/compiler/equiv_example.c the inputs that show a difference, tests/compiler/equiv_clang.c what clang says beside
// its code, tests/compiler/equiv_order.c what the source says about the order of
// evaluation, tests/compiler/equiv_run.c paths and the comparison, tests/compiler/equiv_layer.c the vector layer's operations and their list,
// tests/compiler/equiv_test.c the self-test and tests/compiler/equiv_cpu.c its processor test. Here are objects (eq_open_object), static data
// (eq_same_data), units (eq_compile), and the processes that share the work (eq_run_units).
#define _GNU_SOURCE

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <sys/stat.h>
#include <time.h>

#include "opt/objsem.c"
#include "../../buster/tools/dev/scratch.h"

#include "equiv_term.c"
#include "equiv_x86.c"
#include "equiv_vector.c"
#include "equiv_example.c"
#include "equiv_clang.c"
#include "equiv_order.c"
#include "equiv_run.c"

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

static int eq_by_rel(const void* a, const void* b)
{
    const EqRel* const x = (const EqRel*)a;
    const EqRel* const y = (const EqRel*)b;
    return x->section != y->section ? (x->section < y->section ? -1 : 1) : (x->offset > y->offset) - (x->offset < y->offset);
}

static int eq_by_start(const void* a, const void* b)
{
    const EqFunction* const x = (const EqFunction*)a;
    const EqFunction* const y = (const EqFunction*)b;
    return x->start != y->start ? (x->start < y->start ? -1 : 1) : strcmp(x->name, y->name);
}

static const EqObject* eq_sorted; // what the comparisons below are about

static int eq_by_function_name(const void* a, const void* b)
{
    return strcmp(eq_sorted->functions[*(const uint32_t*)a].name, eq_sorted->functions[*(const uint32_t*)b].name);
}

static int eq_by_place(const void* a, const void* b)
{
    const Elf64_Sym* const x = &eq_sorted->o.syms[*(const uint32_t*)a];
    const Elf64_Sym* const y = &eq_sorted->o.syms[*(const uint32_t*)b];
    return x->st_shndx != y->st_shndx ? (x->st_shndx < y->st_shndx ? -1 : 1) : (x->st_value > y->st_value) - (x->st_value < y->st_value);
}

static int eq_by_extent(const void* a, const void* b)
{
    const EqExtent* const x = (const EqExtent*)a;
    const EqExtent* const y = (const EqExtent*)b;
    return x->section != y->section ? (x->section < y->section ? -1 : 1) : x->start != y->start ? (x->start < y->start ? -1 : 1) : (x->end > y->end) - (x->end < y->end);
}

static int eq_by_short_name(const void* a, const void* b)
{
    uint32_t la = 0u;
    uint32_t lb = 0u;
    const char* const x = eq_short_name(eq_symbol_name(eq_sorted, *(const uint32_t*)a), &la);
    const char* const y = eq_short_name(eq_symbol_name(eq_sorted, *(const uint32_t*)b), &lb);
    return eq_compare_names(x, la, y, lb);
}

// Finds the tables of the file. Returns the number of the symbol table's section, or 0 after wf_obj_fail.
static uint32_t eq_read_sections(EqObject* ob)
{
    WfObj* const o = &ob->o;
    const Elf64_Ehdr* const eh = (const Elf64_Ehdr*)(const void*)o->file;
    uint32_t symtab = 0u;
    if (o->file_bytes < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64 || eh->e_machine != EM_X86_64 ||
        eh->e_type != ET_REL || eh->e_shoff > o->file_bytes || eh->e_shoff % 8u != 0u || (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr) > o->file_bytes - eh->e_shoff ||
        eh->e_shstrndx >= eh->e_shnum)
    {
        wf_obj_fail(o, "not an x86-64 ELF relocatable object");
    }
    else
    {
        o->sections = (const Elf64_Shdr*)(const void*)(o->file + eh->e_shoff);
        o->section_count = eh->e_shnum;
        for (uint32_t i = 0u; i < o->section_count; i += 1u)
        {
            const Elf64_Shdr* const sh = &o->sections[i];
            if (sh->sh_type != SHT_NOBITS && (sh->sh_offset > o->file_bytes || sh->sh_size > o->file_bytes - sh->sh_offset))
            {
                wf_obj_fail(o, "section %u is outside the file", i);
            }
            symtab = sh->sh_type == SHT_SYMTAB ? i : symtab;
        }
        if (symtab == 0u || o->sections[symtab].sh_link >= o->section_count)
        {
            wf_obj_fail(o, "it has no symbol table");
        }
        else if (o->error[0] == '\0')
        {
            o->section_names = (const char*)o->file + o->sections[eh->e_shstrndx].sh_offset;
            o->syms = (const Elf64_Sym*)(const void*)(o->file + o->sections[symtab].sh_offset);
            o->sym_count = (uint32_t)(o->sections[symtab].sh_size / sizeof(Elf64_Sym));
            o->sym_names = (const char*)o->file + o->sections[o->sections[symtab].sh_link].sh_offset;
            for (uint32_t i = 0u; i < o->section_count; i += 1u)
            {
                o->text_section = strcmp(wf_obj_section_name(o, i), ".text") == 0 ? i : o->text_section;
            }
        }
    }
    return o->error[0] == '\0' ? symtab : 0u;
}

static void eq_read_symbols(EqObject* ob)
{
    WfObj* const o = &ob->o;
    ob->functions = (EqFunction*)calloc((size_t)o->sym_count + 1u, sizeof(EqFunction));
    ob->by_name = (uint32_t*)calloc((size_t)o->sym_count + 1u, sizeof(uint32_t));
    ob->data = (uint32_t*)calloc((size_t)o->sym_count + 1u, sizeof(uint32_t));
    ob->by_short = (uint32_t*)calloc((size_t)o->sym_count + 1u, sizeof(uint32_t));
    ob->extents = (EqExtent*)calloc((size_t)o->sym_count + 1u, sizeof(EqExtent));
    if (ob->functions == NULL || ob->by_name == NULL || ob->data == NULL || ob->by_short == NULL || ob->extents == NULL)
    {
        wf_obj_fail(o, "out of memory");
    }
    for (uint32_t i = 1u; i < o->sym_count && o->error[0] == '\0'; i += 1u)
    {
        const Elf64_Sym* const y = &o->syms[i];
        const uint32_t type = ELF64_ST_TYPE(y->st_info);
        const bool here = y->st_shndx != SHN_UNDEF && y->st_shndx < o->section_count;
        const char* const name = eq_symbol_name(ob, i);
        const bool own = strncmp(name, ".L", 2u) == 0; // a label of the compiler's
        if (here && type != STT_SECTION && type != STT_FILE && (own || y->st_size != 0u) && (o->sections[y->st_shndx].sh_flags & SHF_EXECINSTR) == 0u)
        {
            ob->extents[ob->extent_count] = (EqExtent){ .start = y->st_value, .end = y->st_value + y->st_size, .section = y->st_shndx, .sized = y->st_size != 0u };
            ob->extent_count += 1u;
        }
        if (here && (type == STT_FUNC || type == STT_GNU_IFUNC))
        {
            const bool text = y->st_shndx == o->text_section && y->st_size != 0u && y->st_value + y->st_size <= o->sections[o->text_section].sh_size;
            ob->functions[ob->function_count] = (EqFunction){ .name = name, .start = y->st_value, .end = y->st_value + y->st_size, .local = ELF64_ST_BIND(y->st_info) == STB_LOCAL };
            ob->function_count += text ? 1u : 0u;
            ob->outside += text ? 0u : 1u;
        }
        else if (here && type != STT_SECTION && type != STT_FILE && name[0] != '\0' && !own && (o->sections[y->st_shndx].sh_flags & SHF_EXECINSTR) == 0u)
        {
            ob->data[ob->data_count] = i;
            ob->data_count += 1u;
        }
    }
    if (o->error[0] == '\0')
    {
        eq_sorted = ob;
        qsort(ob->functions, ob->function_count, sizeof(EqFunction), eq_by_start);
        for (uint32_t i = 0u; i < ob->function_count; i += 1u)
        {
            ob->by_name[i] = i;
        }
        qsort(ob->by_name, ob->function_count, sizeof(uint32_t), eq_by_function_name);
        memcpy(ob->by_short, ob->data, ob->data_count * sizeof(uint32_t));
        qsort(ob->data, ob->data_count, sizeof(uint32_t), eq_by_place);
        qsort(ob->by_short, ob->data_count, sizeof(uint32_t), eq_by_short_name);
        qsort(ob->extents, ob->extent_count, sizeof(EqExtent), eq_by_extent);
        for (uint32_t i = ob->extent_count; i-- != 0u;)
        {
            // Several may start at one place, and the last of them has the end that is known.
            EqExtent* const e = &ob->extents[i];
            const EqExtent* const next = i + 1u < ob->extent_count && e[1].section == e->section ? e + 1 : NULL;
            const uint64_t behind = next == NULL ? o->sections[e->section].sh_size : next->start != e->start ? next->start : next->end;
            e->end = e->sized ? e->end : behind;
        }
    }
}

// Whether the section has relocations of what a program loads. clang's line table has some, too, which count for nothing here.
static bool eq_has_relocations(const WfObj* o, uint32_t section, uint32_t symtab)
{
    const Elf64_Shdr* const sh = &o->sections[section];
    return sh->sh_type == SHT_RELA && sh->sh_link == symtab && sh->sh_info < o->section_count && (o->sections[sh->sh_info].sh_flags & SHF_ALLOC) != 0u;
}

static void eq_read_relocations(EqObject* ob, uint32_t symtab)
{
    WfObj* const o = &ob->o;
    uint64_t count = 0u;
    for (uint32_t i = 1u; i < o->section_count; i += 1u)
    {
        count += eq_has_relocations(o, i, symtab) ? o->sections[i].sh_size / sizeof(Elf64_Rela) : 0u;
    }
    ob->rels = (EqRel*)calloc(count + 1u, sizeof(EqRel));
    for (uint32_t i = 1u; i < o->section_count && ob->rels != NULL; i += 1u)
    {
        const Elf64_Shdr* const sh = &o->sections[i];
        const uint64_t n = eq_has_relocations(o, i, symtab) ? sh->sh_size / sizeof(Elf64_Rela) : 0u;
        for (uint64_t k = 0u; k < n; k += 1u)
        {
            Elf64_Rela r;
            memcpy(&r, o->file + sh->sh_offset + k * sizeof(r), sizeof(r));
            const uint32_t sym = (uint32_t)ELF64_R_SYM(r.r_info);
            ob->rels[ob->rel_count] = (EqRel){ .offset = r.r_offset, .addend = r.r_addend, .section = sh->sh_info, .sym = sym < o->sym_count ? sym : 0u, .type = (uint32_t)ELF64_R_TYPE(r.r_info) };
            ob->rel_count += 1u;
        }
    }
    if (ob->rels == NULL)
    {
        wf_obj_fail(o, "out of memory");
    }
    else
    {
        qsort(ob->rels, ob->rel_count, sizeof(EqRel), eq_by_rel);
    }
}

// Finds out where a relocation leads, once PAST says how far behind its field the instruction ends, for one that is relative to
// %rip.
static void eq_find_target(EqObject* ob, EqRel* r, int64_t past)
{
    const Elf64_Sym* const y = &ob->o.syms[r->sym];
    const char* const name = eq_symbol_name(ob, r->sym);
    const bool here = y->st_shndx != SHN_UNDEF && y->st_shndx < ob->o.section_count;
    const bool named = ELF64_ST_TYPE(y->st_info) != STT_SECTION && name[0] != '\0' && !(here && strncmp(name, ".L", 2u) == 0);
    r->got = r->type == R_X86_64_GOTPCREL || r->type == R_X86_64_GOTPCRELX || r->type == R_X86_64_REX_GOTPCRELX || r->type == R_X86_64_GOTTPOFF;
    r->at = r->got ? 0 : r->addend + past;
    r->into = here ? y->st_shndx : 0u;
    r->cover = r->sym;
    if (!named)
    {
        r->at += (int64_t)y->st_value;
        r->cover = eq_covering(ob, r->into, r->at);
        r->at -= r->cover != 0u ? (int64_t)ob->o.syms[r->cover].st_value : 0;
    }
}

// Whether a relocation is of a kind that this program follows.
static bool eq_is_known_relocation(uint32_t type)
{
    static const uint8_t known[] = { R_X86_64_64, R_X86_64_PC32, R_X86_64_PLT32, R_X86_64_32, R_X86_64_32S, R_X86_64_GOTPCREL, R_X86_64_GOTPCRELX, R_X86_64_REX_GOTPCRELX, R_X86_64_TPOFF32, R_X86_64_GOTTPOFF };
    bool found = false;
    for (uint32_t i = 0u; i < sizeof(known); i += 1u)
    {
        found = found || type == known[i];
    }
    return found;
}

// Reads the instructions of every function from the listing, and gives each operand its relocation.
static void eq_read_code(EqObject* ob)
{
    WfObj* const o = &ob->o;
    const WfObjInsn* const list = (const WfObjInsn*)o->insns.data;
    ob->insns = (EqInsn*)calloc((size_t)o->insns.count + 1u, sizeof(EqInsn));
    if (ob->insns == NULL)
    {
        wf_obj_fail(o, "out of memory");
    }
    for (uint32_t f = 0u; f < ob->function_count && ob->insns != NULL; f += 1u)
    {
        EqFunction* const fn = &ob->functions[f];
        // Two names of one function share its instructions.
        const bool alias = f != 0u && ob->functions[f - 1u].start == fn->start && ob->functions[f - 1u].end == fn->end;
        fn->first = alias ? ob->functions[f - 1u].first : ob->insn_count;
        uint32_t i = wf_obj_insn_at(o, fn->start);
        uint32_t r = eq_rel_at(ob, o->text_section, fn->start);
        for (; !alias && i < o->insns.count && list[i].addr < fn->end && ob->insn_count < o->insns.count; i += 1u)
        {
            const WfObjInsn* const from = &list[i];
            EqInsn* const in = &ob->insns[ob->insn_count];
            eq_decode(in, from->mnemonic, from->operands, from->addr, from->size, from->rep, from->lock);
            for (; r < ob->rel_count && ob->rels[r].section == o->text_section && ob->rels[r].offset < from->addr + from->size; r += 1u)
            {
                EqRel* const rel = &ob->rels[r];
                EqOperand* field = NULL;
                for (uint32_t k = 0u; k < in->count; k += 1u)
                {
                    // Of a memory operand and an immediate that both could have one, the memory operand's comes first.
                    EqOperand* const v = &in->v[k];
                    const bool memory = v->kind == 'm' && v->rel == 0u;
                    const bool immediate = v->kind == 'i' && (field == NULL || field->kind != 'm');
                    field = memory || immediate ? v : field;
                }
                const bool relative = rel->type != R_X86_64_64 && rel->type != R_X86_64_32 && rel->type != R_X86_64_32S && rel->type != R_X86_64_TPOFF32;
                eq_find_target(ob, rel, relative ? (int64_t)(from->addr + from->size - rel->offset) : 0);
                if (!eq_is_known_relocation(rel->type))
                {
                    in->op = EQ_X_UNKNOWN;
                    in->name = "a relocation that isn't modelled";
                }
                else if (field != NULL)
                {
                    field->rel = r + 1u;
                }
                else
                {
                    in->rel = r + 1u;
                }
            }
            if ((in->op == EQ_X_J || in->op == EQ_X_JMP || in->op == EQ_X_CALL) && in->count == 0u && in->rel == 0u)
            {
                in->v[0].value = (int64_t)strtoull(from->operands, NULL, 16);
            }
            ob->insn_count += 1u;
            fn->count += 1u;
            fn->indirect_jumps += in->op == EQ_X_JMP && eq_is_indirect(in) ? 1u : 0u;
        }
        fn->count = alias ? ob->functions[f - 1u].count : fn->count;
        fn->indirect_jumps = alias ? ob->functions[f - 1u].indirect_jumps : fn->indirect_jumps;
        // Where jumps lead, among the function's instructions.
        for (uint32_t k = 0u; k < fn->count && !alias; k += 1u)
        {
            EqInsn* const in = &ob->insns[fn->first + k];
            if ((in->op == EQ_X_J || in->op == EQ_X_JMP) && in->count == 0u && in->rel == 0u)
            {
                const uint64_t to = (uint64_t)in->v[0].value;
                uint32_t lo = 0u;
                uint32_t hi = fn->count;
                while (lo < hi)
                {
                    const uint32_t mid = lo + (hi - lo) / 2u;
                    lo = ob->insns[fn->first + mid].addr < to ? mid + 1u : lo;
                    hi = ob->insns[fn->first + mid].addr < to ? hi : mid;
                }
                in->target = lo < fn->count && ob->insns[fn->first + lo].addr == to ? lo : UINT32_MAX;
            }
        }
    }
}

static int eq_by_number(const void* a, const void* b)
{
    const uint32_t x = *(const uint32_t*)a;
    const uint32_t y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}

// Finds the labels whose addresses the code or data have: places in functions other than their start.
static void eq_find_labels(EqObject* ob)
{
    ob->labels = (uint32_t*)calloc((size_t)ob->rel_count + ob->insn_count + 1u, sizeof(uint32_t));
    for (uint32_t i = 0u; i < ob->rel_count + ob->insn_count && ob->labels != NULL; i += 1u)
    {
        const EqRel* const r = i < ob->rel_count ? &ob->rels[i] : NULL;
        const EqInsn* const in = r == NULL ? &ob->insns[i - ob->rel_count] : NULL;
        const bool data = r != NULL && r->section != ob->o.text_section && r->into == ob->o.text_section && r->cover == 0u && r->type == R_X86_64_64;
        const bool code = in != NULL && in->op == EQ_X_LEA && in->v[0].base == BUSTER_EQ_RIP && in->v[0].rel == 0u;
        const uint64_t at = data ? (uint64_t)r->at : code ? in->addr + in->size + (uint64_t)in->v[0].value : 0u;
        const uint32_t insn = (data || code) && eq_function_at(ob, at) == UINT32_MAX ? eq_insn_at(ob, at) : UINT32_MAX;
        ob->labels[ob->label_count] = insn;
        ob->label_count += insn != UINT32_MAX ? 1u : 0u;
    }
    if (ob->labels != NULL)
    {
        qsort(ob->labels, ob->label_count, sizeof(uint32_t), eq_by_number);
        uint32_t kept = 0u;
        for (uint32_t i = 0u; i < ob->label_count; i += 1u)
        {
            const bool again = kept != 0u && ob->labels[kept - 1u] == ob->labels[i];
            ob->labels[kept] = ob->labels[i];
            kept += again ? 0u : 1u;
        }
        ob->label_count = kept;
    }
}

static void eq_close_object(EqObject* ob)
{
    free(ob->insns);
    free(ob->rels);
    free(ob->functions);
    free(ob->by_name);
    free(ob->data);
    free(ob->by_short);
    free(ob->extents);
    free(ob->settled);
    free(ob->labels);
    free(ob->signatures);
    wf_obj_free(&ob->o);
    memset(ob, 0, sizeof(*ob));
}

// Reads a text file, or returns NULL.
static char* eq_read_text(const char* path)
{
    uint64_t bytes = 0u;
    char* const text = (char*)wf_corpus_read_file(path, &bytes);
    char* const grown = text != NULL ? (char*)realloc(text, bytes + 1u) : NULL;
    if (grown != NULL)
    {
        grown[bytes] = '\0';
    }
    return grown;
}

// Disassembles the COUNT objects at PATHS, at most BUSTER_OBJ_BATCH, into files, each named as its object with ".s" after it. A
// jump table's bytes pass for instructions, which also throws off what follows them, so an object with tables is done again
// without them.
static void eq_list_objects(char (*paths)[PATH_MAX], uint32_t count, const char* objdump)
{
    EqObject* const obs = (EqObject*)calloc((size_t)count + 1u, sizeof(EqObject));
    uint8_t* images[BUSTER_OBJ_BATCH];
    bool left[BUSTER_OBJ_BATCH];
    uint32_t todo = 0u;
    for (uint32_t i = 0u; i < count && obs != NULL; i += 1u)
    {
        WfObj* const o = &obs[i].o;
        o->file = wf_corpus_read_file(paths[i], &o->file_bytes);
        images[i] = o->file != NULL ? (uint8_t*)malloc(o->file_bytes + 1u) : NULL;
        left[i] = images[i] != NULL && eq_read_sections(&obs[i]) != 0u && o->text_section != 0u && o->sections[o->text_section].sh_size != 0u;
        todo += left[i] ? 1u : 0u;
        if (left[i])
        {
            memcpy(images[i], o->file, o->file_bytes);
        }
    }
    while (todo != 0u)
    {
        WfObj* os[BUSTER_OBJ_BATCH];
        const uint8_t* bytes[BUSTER_OBJ_BATCH];
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            os[n] = &obs[i].o;
            bytes[n] = images[i];
            n += left[i] ? 1u : 0u;
        }
        const bool all = wf_obj_decode(os, bytes, n, objdump);
        for (uint32_t k = 0u; k < n && !all; k += 1u)
        {
            // It stops at an object that it can't read.
            (void)wf_obj_decode(&os[k], &bytes[k], 1u, objdump);
        }
        todo = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            WfObj* const o = &obs[i].o;
            char path[PATH_MAX + 8];
            snprintf(path, sizeof(path), "%s.s", paths[i]);
            FILE* const f = left[i] && o->decoded != NULL ? fopen(path, "wb") : NULL;
            const bool written = f != NULL && fputs(o->decoded, f) >= 0;
            const bool closed = f != NULL && fclose(f) == 0;
            left[i] = written && closed;
            if (left[i])
            {
                wf_obj_read_listing(o);
                left[i] = o->error[0] == '\0' && wf_obj_find_tables(o, images[i]) != 0u;
            }
            todo += left[i] ? 1u : 0u;
        }
    }
    for (uint32_t i = 0u; i < count && obs != NULL; i += 1u)
    {
        eq_close_object(&obs[i]);
        free(images[i]);
    }
    free(obs);
}

// Reads the object at PATH and its listing. O->error says what is wrong with it.
static void eq_open_object(EqObject* ob, const char* path)
{
    memset(ob, 0, sizeof(*ob));
    WfObj* const o = &ob->o;
    o->file = wf_corpus_read_file(path, &o->file_bytes);
    uint8_t* const image = o->file != NULL ? (uint8_t*)malloc(o->file_bytes + 1u) : NULL;
    if (image == NULL)
    {
        wf_obj_fail(o, "can't read it");
    }
    else
    {
        memcpy(image, o->file, o->file_bytes);
        const uint32_t symtab = eq_read_sections(ob);
        if (symtab != 0u)
        {
            eq_read_symbols(ob);
            eq_read_relocations(ob, symtab);
        }
        if (o->error[0] == '\0' && o->text_section != 0u && o->sections[o->text_section].sh_size != 0u)
        {
            char listing[PATH_MAX + 8];
            snprintf(listing, sizeof(listing), "%s.s", path);
            o->decoded = eq_read_text(listing);
            if (o->decoded == NULL)
            {
                wf_obj_fail(o, "llvm-objdump failed");
            }
            wf_obj_read_listing(o);
            (void)wf_obj_find_tables(o, image);
        }
        if (o->error[0] == '\0')
        {
            for (uint32_t i = 0u; i < ob->rel_count; i += 1u)
            {
                if (ob->rels[i].section != o->text_section)
                {
                    eq_find_target(ob, &ob->rels[i], 0);
                }
            }
            eq_read_code(ob);
            eq_find_labels(ob);
            ob->signatures = (uint32_t*)calloc((size_t)ob->insn_count + 1u, sizeof(uint32_t));
            if (ob->signatures == NULL || ob->labels == NULL)
            {
                wf_obj_fail(o, "out of memory");
            }
        }
    }
    free(image);
}

// ---------------------------------------------------------------------------
// Static data
// ---------------------------------------------------------------------------

// Compares the first value, size and alignment of the object SYM of clang's data with ours. WHY has what differs.
static bool eq_same_data(const EqObject* a, uint32_t sym, const EqObject* b, uint32_t ours, uint32_t align, char* why, size_t cap)
{
    const Elf64_Sym* const x = &a->o.syms[sym];
    const Elf64_Sym* const y = &b->o.syms[ours];
    const uint64_t place = y->st_value | b->o.sections[y->st_shndx].sh_addralign;
    why[0] = '\0';
    if (y->st_size != 0u && y->st_size != x->st_size)
    {
        snprintf(why, cap, "it has %llu bytes and clang's %llu", (unsigned long long)y->st_size, (unsigned long long)x->st_size);
    }
    else if (place != 0u && (place & (0u - place)) < align)
    {
        snprintf(why, cap, "it isn't aligned to %u bytes", align);
    }
    else
    {
        (void)eq_same_bytes(a, x->st_shndx, x->st_value, b, y->st_shndx, y->st_value, x->st_size, why, cap);
    }
    return why[0] == '\0';
}

// How an object has a name. If it has several symbols of one name, the first of these counts.
typedef enum EqHolds EqHolds;
enum EqHolds
{
    EQ_HOLDS_PUBLIC, // others can use it
    EQ_HOLDS_USED,   // another object has to have it, for a function that both compilers' objects have
    EQ_HOLDS_OPEN,   // another object has to have it, for anything else or for nothing
    EQ_HOLDS_LOCAL,
    EQ_HOLDS_NOT,
};

// Marks in USED the symbols of OB that its code names, in the functions that OTHER has as well.
static void eq_mark_used(const EqObject* ob, const EqObject* other, bool* used)
{
    uint32_t f = 0u;
    for (uint32_t i = 0u; i < ob->rel_count; i += 1u)
    {
        const EqRel* const r = &ob->rels[i];
        const bool code = r->section == ob->o.text_section;
        while (code && f < ob->function_count && ob->functions[f].end <= r->offset)
        {
            f += 1u;
        }
        const bool inside = code && f < ob->function_count && ob->functions[f].start <= r->offset;
        used[r->sym] = used[r->sym] || (inside && eq_function_by_name(other, ob->functions[f].name) != UINT32_MAX);
    }
}

// Puts OB's names into SORTED, each with how the object has it and what others see of it. Returns how many there are.
static uint32_t eq_sort_symbols(const EqObject* ob, const bool* used, EqSite* sorted)
{
    uint32_t count = 0u;
    for (uint32_t i = 1u; i < ob->o.sym_count; i += 1u)
    {
        const Elf64_Sym* const y = &ob->o.syms[i];
        const char* const name = eq_symbol_name(ob, i);
        const uint32_t binding = ELF64_ST_BIND(y->st_info);
        const uint32_t type = ELF64_ST_TYPE(y->st_info) == STT_COMMON ? STT_OBJECT : ELF64_ST_TYPE(y->st_info);
        const bool open = y->st_shndx == SHN_UNDEF;
        // Of one that another object has, the linker only wants to know whether it is a thread's.
        const uint32_t seen = open && type != STT_TLS ? STT_NOTYPE : type;
        const EqHolds holds = open ? (used[i] ? EQ_HOLDS_USED : EQ_HOLDS_OPEN) : binding == STB_LOCAL ? EQ_HOLDS_LOCAL : EQ_HOLDS_PUBLIC;
        sorted[count] = (EqSite){ .name = name, .length = (uint32_t)strlen(name), .order = holds, .what = binding * 64u + seen * 4u + ELF64_ST_VISIBILITY(y->st_other) };
        count += name[0] != '\0' ? 1u : 0u;
    }
    qsort(sorted, count, sizeof(EqSite), eq_by_site);
    return count;
}

// The first symbol after I that has another name.
static uint32_t eq_next_name(const EqSite* sorted, uint32_t count, uint32_t i)
{
    uint32_t next = i + 1u;
    while (next < count && eq_compare_names(sorted[i].name, sorted[i].length, sorted[next].name, sorted[next].length) == 0)
    {
        next += 1u;
    }
    return next;
}

// Whether both objects have the same symbols for others, each of one kind, and ours needs none that clang's has itself or whose
// name it doesn't have. A name that ours has open and doesn't use is for wf_objcheck to refuse. WHY has the first symbol that is wrong.
static bool eq_same_symbols(const EqObject* a, const EqObject* b, char* why, size_t cap)
{
    static const EqSite none = { .order = EQ_HOLDS_NOT };
    EqSite* const theirs = (EqSite*)calloc((size_t)a->o.sym_count + 1u, sizeof(EqSite));
    EqSite* const own = (EqSite*)calloc((size_t)b->o.sym_count + 1u, sizeof(EqSite));
    bool* const used = (bool*)calloc((size_t)a->o.sym_count + b->o.sym_count + 1u, sizeof(bool)); // clang's stay unmarked
    const bool have = theirs != NULL && own != NULL && used != NULL;
    if (have)
    {
        eq_mark_used(b, a, &used[a->o.sym_count]);
    }
    const uint32_t their_count = have ? eq_sort_symbols(a, used, theirs) : 0u;
    const uint32_t own_count = have ? eq_sort_symbols(b, &used[a->o.sym_count], own) : 0u;
    snprintf(why, cap, "%s", have ? "" : "out of memory");
    for (uint32_t i = 0u, k = 0u; why[0] == '\0' && (i < their_count || k < own_count);)
    {
        const int c = i == their_count ? 1 : k == own_count ? -1 : eq_compare_names(theirs[i].name, theirs[i].length, own[k].name, own[k].length);
        const EqSite* const x = c <= 0 ? &theirs[i] : &none;
        const EqSite* const y = c >= 0 ? &own[k] : &none;
        const char* const name = c <= 0 ? x->name : y->name;
        const bool needs = y->order == EQ_HOLDS_USED || y->order == EQ_HOLDS_OPEN;
        const bool same = x->order == EQ_HOLDS_PUBLIC ? y->order == EQ_HOLDS_PUBLIC : x->order == EQ_HOLDS_OPEN && needs;
        if (x->order != y->order && x->order == EQ_HOLDS_PUBLIC)
        {
            snprintf(why, cap, "our object doesn't have %.100s", name);
        }
        else if (x->order != y->order && y->order == EQ_HOLDS_PUBLIC)
        {
            snprintf(why, cap, "our object also has %.100s", name);
        }
        else if (x->order == EQ_HOLDS_LOCAL && needs)
        {
            snprintf(why, cap, "our object needs %.100s and doesn't have it", name);
        }
        else if (x->order == EQ_HOLDS_NOT && y->order == EQ_HOLDS_USED && eq_library_entry(name) == BUSTER_EQ_LIBRARY)
        {
            snprintf(why, cap, "our code names %.100s, and clang's object doesn't", name);
        }
        else if (same && x->what != y->what)
        {
            snprintf(why, cap, "the type, binding or visibility of %.100s", name);
        }
        i = c <= 0 ? eq_next_name(theirs, their_count, i) : i;
        k = c >= 0 ? eq_next_name(own, own_count, k) : k;
    }
    free(theirs);
    free(own);
    free(used);
    return why[0] == '\0';
}

// ---------------------------------------------------------------------------
// Units
// ---------------------------------------------------------------------------

#define BUSTER_EQ_FLAGS 64u
#define BUSTER_EQ_BATCH 8u // units whose objects one llvm-objdump disassembles
#define BUSTER_EQ_NAME 80u

typedef struct EqUnit EqUnit;
struct EqUnit
{
    char name[128];
    char source[PATH_MAX];
    char* flags[BUSTER_EQ_FLAGS];
    uint32_t flag_count;
};

typedef struct EqLayer EqLayer;

typedef struct EqOptions EqOptions;
struct EqOptions
{
    const char* clang;
    const char* ours[2]; // buster-cc and buster-opt, or NULL
    const char* others[2]; // those of another build, whose objects have to be the same, or NULL
    const char* objdump;
    const char* known;
    const char* function;
    const char* second; // of a pair: the file with the other version of the kernels, or NULL
    const char* flags[2]; // and how each file is compiled, or NULL as the engine's two versions are
    char dir[64];
    uint64_t steps;
    uint32_t jobs;
    bool all;
    bool times;
    bool own; // our compilers read the C file itself
    bool every_form; // of vector instructions, in the self-test
    uint32_t turns; // of a pair: how often each loop is followed, or 0
    bool prove; // each function has to be proved
    EqLayer* layer;        // of `layer`: the operations, which get their proofs
    const EqLayer* listed; // and what is expected of them
    const char* spoil; // of the self-test: which file of each unit is emptied before it is read
};

static const char* eq_compilers[2] = { "cc", "opt" }; // "second" for a pair

// Runs ARGV with its standard output and errors in files, if they are given. Returns its exit status, 256 more than the signal that ended
// it, or -1 if it didn't start.
static int eq_tool_status(char* const argv[], const char* out, const char* err)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int o = open(out != NULL ? out : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        const int e = open(err != NULL ? err : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (o >= 0 && e >= 0)
        {
            (void)dup2(o, STDOUT_FILENO);
            (void)dup2(e, STDERR_FILENO);
            (void)execvp(argv[0], argv);
        }
        _exit(127);
    }
    int status = -1;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    return pid <= 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 256 + WTERMSIG(status) : -1;
}

// The same. Returns whether it exits with 0.
static bool eq_run_tool(char* const argv[], const char* out, const char* err)
{
    return eq_tool_status(argv, out, err) == 0;
}

// clang's preprocessor with our compilers' values for the macros that a header may ask about the compiler.
#define BUSTER_EQ_LANGUAGE_FLAGS 2u // the first of them, which aren't about macros
static const char* const eq_macro_flags[] = {
    "-std=gnu17",
    "-w",
    "-U__clang__",
    "-U__clang_major__",
    "-U__clang_minor__",
    "-U__clang_patchlevel__",
    "-U__clang_version__",
    "-U__GNUC__",
    "-U__GNUC_MINOR__",
    "-U__GNUC_PATCHLEVEL__",
    "-D__GNUC__=4",
    "-D__GNUC_MINOR__=2",
    "-D__GNUC_PATCHLEVEL__=1",
    "-D__has_c_attribute(x)=0",
    "-D__PRETTY_FUNCTION__=__func__", // clang's has the parameters' types, gcc's and ours the name alone
};

static const char* const eq_clang_flags[] = {
    "-std=gnu17",
    "-w",
    "-O0",
    "-x",
    "cpp-output",
    "-fPIE",
    "-fno-builtin",
    "-fno-jump-tables",
    "-fno-stack-protector",
    "-fcf-protection=none",
    "-fno-asynchronous-unwind-tables",
    "-ffp-contract=off",
    "-Xclang",
    "-fno-elide-constructors",
    "-Wa,-L", // keeps the labels of constants without a name, whose sizes eq_literal_length asks for
    // Not alignment, null or pointer-overflow, which would leave out code that programs rely on. A shift out of a signed
    // number (shift-base) is defined for our compilers.
    "-fsanitize=signed-integer-overflow,shift-exponent,integer-divide-by-zero,bool,array-bounds,vla-bound,float-cast-overflow,builtin",
    "-fsanitize-trap=all",
    "-mllvm",
    "-trap-unreachable",
};

// Two versions of vector kernels (wf_equiv pair) are both compiled by clang, for the processors of the engine's version for Zen 5 and
// of the one for AVX2. The first is what C says, as above. The second has the code that would run.
static const char* const eq_second_flags[] = {
    "-std=gnu17", "-w", "-O2", "-fno-strict-aliasing", "-fPIE", "-fno-builtin", "-fno-jump-tables", "-fno-stack-protector", "-fcf-protection=none", "-fno-asynchronous-unwind-tables", "-ffp-contract=off", "-fno-optimize-sibling-calls",
};
static const char* const eq_version_flags[2] = {
    "-march=x86-64-v4 -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni -mgfni -mvaes -maes -mpclmul -mvpclmulqdq -mtune=znver5",
    "-march=x86-64-v3 -maes -mpclmul",
};

static void eq_unit_path(const EqOptions* opt, uint32_t unit, const char* suffix, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%s/%u.%s", opt->dir, unit, suffix);
}

// Whether a unit with the preprocessed TEXT can ask for an alignment: with `_Alignas`, `alignas`, `aligned` or `__aligned__`.
static bool eq_may_align(const char* text)
{
    return strstr(text, "lign") != NULL;
}

// Adds those of a unit's flags that are for a compiler and not for its preprocessor. Returns the count.
static uint32_t eq_add_code_flags(const EqUnit* u, char** argv, uint32_t n)
{
    for (uint32_t i = 0u; i < u->flag_count; i += 1u)
    {
        const char* const f = u->flags[i];
        argv[n] = u->flags[i];
        n += strncmp(f, "-std=", 5u) == 0 || strncmp(f, "-m", 2u) == 0 || strncmp(f, "-f", 2u) == 0 ? 1u : 0u;
    }
    return n;
}

// The first line of a compiler's message at PATH that says error, for a report.
static void eq_first_error(const char* path, char* out, size_t cap)
{
    uint64_t bytes = 0u;
    char* const text = (char*)wf_corpus_read_file(path, &bytes);
    snprintf(out, cap, "no message");
    if (text != NULL && bytes != 0u)
    {
        text[bytes - 1u] = '\0';
        const char* const error = strstr(text, "error: ");
        const char* const from = error != NULL ? error + 7 : text;
        snprintf(out, cap, "%.*s", (int)strcspn(from, "\n"), from);
    }
    free(text);
}

// What compiling a unit gave.
typedef struct EqUnitState EqUnitState;
struct EqUnitState
{
    char why[2][160]; // why a compiler of ours has no object, or clang in both
    bool failed[2];   // and that isn't since it, or clang, refuses the unit: no list can expect that
    uint32_t count;   // of clang's functions and objects of data, and 1 for the symbols
    uint32_t outside; // functions that aren't in .text, which are left out
    bool other;       // the text is what clang's own macros make of the file
    bool same[2];     // the other build's compilers give the objects that are judged
    char against[2][160]; // or why not
};

// Our compiler has an object, refuses the unit, or has no answer about it.
typedef enum EqOutcome
{
    EQ_MADE,
    EQ_REFUSED, // an exit status of 1 and a message that says error
    EQ_FAILED,
} EqOutcome;

// What a compile with STATUS and the MESSAGES in a file was.
static EqOutcome eq_outcome(int status, const char* messages)
{
    char* const text = status == 1 ? eq_read_text(messages) : NULL;
    const EqOutcome outcome = status == 0 ? EQ_MADE : text != NULL && strstr(text, "error: ") != NULL ? EQ_REFUSED : EQ_FAILED;
    free(text);
    return outcome;
}

// Why there is no object: the error of a refusal, or how it failed.
static void eq_why_no_object(EqOutcome outcome, int status, const char* messages, char* out, size_t cap)
{
    char first[120];
    eq_first_error(messages, first, sizeof(first));
    if (outcome == EQ_REFUSED)
    {
        snprintf(out, cap, "%s", first);
    }
    else
    {
        snprintf(out, cap, "no refusal, but %s %d: %s", status > 256 ? "signal" : "exit status", status > 256 ? status - 256 : status, first);
    }
}

// Where the files at two paths first differ, or -1 if they have the same bytes. A file that can't be read, or is empty, differs from every other.
static int64_t eq_first_difference(const char* a, const char* b)
{
    uint64_t bytes[2] = { 0u, 0u };
    uint8_t* const file[2] = { (uint8_t*)wf_corpus_read_file(a, &bytes[0]), (uint8_t*)wf_corpus_read_file(b, &bytes[1]) };
    const uint64_t both = bytes[0] < bytes[1] ? bytes[0] : bytes[1];
    uint64_t at = 0u;
    while (file[0] != NULL && file[1] != NULL && at < both && file[0][at] == file[1][at])
    {
        at += 1u;
    }
    const bool same = file[0] != NULL && file[1] != NULL && both != 0u && bytes[0] == bytes[1] && at == both;
    free(file[0]);
    free(file[1]);
    return same ? -1 : (int64_t)at;
}

// Writes the IR in the file FROM to the file TO, with calls that tell which bytes are _Bools. Returns whether there are any.
static bool eq_mark_file(const char* from, const char* to)
{
    char* const ir = eq_read_text(from);
    FILE* const out = ir != NULL ? fopen(to, "wb") : NULL;
    const uint32_t count = out != NULL ? eq_mark_bools(ir, out) : 0u;
    const bool written = out != NULL && fclose(out) == 0;
    free(ir);
    return written && count != 0u;
}

// Preprocesses a unit and compiles it with clang: the text as our compilers see it if AS_OURS, or else as clang does.
static bool eq_compile_with_clang(const EqOptions* opt, uint32_t number, const EqUnit* u, bool as_ours)
{
    char text[PATH_MAX];
    char object[PATH_MAX];
    char ir[PATH_MAX];
    char marked[PATH_MAX];
    char layout[PATH_MAX];
    char messages[PATH_MAX];
    char* argv[BUSTER_EQ_FLAGS + 40u];
    uint32_t n = 0u;
    eq_unit_path(opt, number, "i", text);
    eq_unit_path(opt, number, "clang.o", object);
    eq_unit_path(opt, number, "ll", ir);
    eq_unit_path(opt, number, "marked.ll", marked);
    eq_unit_path(opt, number, "layout", layout);
    eq_unit_path(opt, number, "messages", messages);
    argv[n++] = (char*)opt->clang;
    for (uint32_t i = 0u; i < (as_ours ? sizeof(eq_macro_flags) / sizeof(eq_macro_flags[0]) : BUSTER_EQ_LANGUAGE_FLAGS); i += 1u)
    {
        argv[n++] = (char*)eq_macro_flags[i];
    }
    for (uint32_t i = 0u; i < u->flag_count; i += 1u)
    {
        argv[n++] = u->flags[i];
    }
    argv[n++] = "-E";
    argv[n++] = "-P"; // so that clang's line table is about this text (tests/compiler/equiv_order.c)
    argv[n++] = (char*)u->source;
    argv[n++] = "-o";
    argv[n++] = text;
    argv[n] = NULL;
    bool ok = eq_run_tool(argv, NULL, messages);
    // The IR first. Where it loads an _Atomic _Bool, clang makes the object from that IR with the calls that say so.
    char* const seen = ok ? eq_read_text(text) : NULL;
    const bool atomics = seen != NULL && (strstr(seen, "_Atomic") != NULL || strstr(seen, "__atomic_") != NULL);
    const bool aligns = seen != NULL && eq_may_align(seen); // clang's debug information says what is aligned (eq_settle_locals)
    bool from_ir = false;
    free(seen);
    for (uint32_t pass = 0u; pass < 2u && ok; pass += 1u)
    {
        const bool last = pass == 1u;
        n = 0u;
        argv[n++] = (char*)opt->clang;
        for (uint32_t i = 0u; i < sizeof(eq_clang_flags) / sizeof(eq_clang_flags[0]); i += 1u)
        {
            argv[n++] = from_ir && strcmp(eq_clang_flags[i], "cpp-output") == 0 ? "ir" : (char*)eq_clang_flags[i];
        }
        n = eq_add_code_flags(u, argv, n);
        argv[n++] = last ? "-c" : "-S";
        argv[n++] = last ? "-Rpass-analysis=stack-frame-layout" : "-emit-llvm";
        argv[n++] = !last && aligns ? "-g" : last || atomics ? "-gline-tables-only" : "-g0";
        argv[n++] = "-fno-discard-value-names"; // of which those of bit-field accesses and of loads of a _Bool say something
        argv[n++] = from_ir ? marked : text;
        argv[n++] = "-o";
        argv[n++] = last ? object : ir;
        argv[n] = NULL;
        ok = eq_run_tool(argv, NULL, last ? layout : messages);
        from_ir = ok && !last && atomics && eq_mark_file(ir, marked);
    }
    return ok;
}

// Compiles both files of a pair. The IR and the frames' report are the first one's. WHY gets the reason if there is nothing to compare.
static void eq_compile_pair(const EqOptions* opt, uint32_t number, const EqUnit* u, char why[2][160])
{
    char object[PATH_MAX];
    char ir[PATH_MAX];
    char layout[PATH_MAX];
    char messages[PATH_MAX];
    char* argv[2u * BUSTER_EQ_FLAGS + 40u];
    eq_unit_path(opt, number, "ll", ir);
    eq_unit_path(opt, number, "layout", layout);
    eq_unit_path(opt, number, "messages", messages);
    why[0][0] = '\0';
    why[1][0] = '\0';
    for (uint32_t pass = 0u; pass < 3u && why[0][0] == '\0'; pass += 1u)
    {
        const uint32_t version = pass == 2u ? 1u : 0u;
        char flags[1024];
        char* save = NULL;
        uint32_t n = 0u;
        snprintf(flags, sizeof(flags), "%s", opt->flags[version] != NULL ? opt->flags[version] : eq_version_flags[version]);
        eq_unit_path(opt, number, version == 0u ? "clang.o" : eq_compilers[0], object);
        argv[n++] = (char*)opt->clang;
        const char* const* const own = version == 0u ? eq_clang_flags : eq_second_flags;
        for (uint32_t i = 0u; i < (version == 0u ? sizeof(eq_clang_flags) : sizeof(eq_second_flags)) / sizeof(own[0]); i += 1u)
        {
            const bool text = strcmp(own[i], "-x") == 0 || strcmp(own[i], "cpp-output") == 0; // these files aren't preprocessed
            argv[n] = (char*)own[i];
            n += text ? 0u : 1u;
        }
        for (char* f = strtok_r(flags, " ", &save); f != NULL && n < BUSTER_EQ_FLAGS; f = strtok_r(NULL, " ", &save))
        {
            argv[n++] = f;
        }
        for (uint32_t i = 0u; i < u->flag_count; i += 1u)
        {
            argv[n++] = u->flags[i];
        }
        argv[n++] = pass == 1u ? "-S" : "-c";
        argv[n++] = pass == 1u ? "-emit-llvm" : "-Rpass-analysis=stack-frame-layout";
        argv[n++] = pass == 1u ? "-g" : "-gline-tables-only"; // what asks for an alignment (eq_settle_locals)
        argv[n++] = version == 0u ? (char*)u->source : (char*)opt->second;
        argv[n++] = "-o";
        argv[n++] = pass == 1u ? ir : object;
        argv[n] = NULL;
        if (!eq_run_tool(argv, NULL, pass == 0u ? layout : messages))
        {
            char first[120];
            eq_first_error(pass == 0u ? layout : messages, first, sizeof(first));
            snprintf(why[0], sizeof(why[0]), "%s version: %s", version == 0u ? "first" : "second", first);
        }
    }
}

// Compiles a unit with PROGRAM, a buster-cc or, if C is 1, a buster-opt: its TEXT, or the C file itself with --own-preprocessor. Returns the
// exit status, or -1 where it is 0 without an object.
static int eq_compile_with_ours(const EqOptions* opt, const char* program, uint32_t c, const EqUnit* u, char* text, char* object, const char* messages)
{
    char* argv[BUSTER_EQ_FLAGS + 40u];
    uint32_t n = 0u;
    argv[n++] = (char*)program;
    argv[n++] = "-std=gnu17";
    argv[n++] = "-w";
    if (c == 1u)
    {
        argv[n++] = "-O2";
        argv[n++] = "-ffp-contract=off";
    }
    n = opt->own ? n : eq_add_code_flags(u, argv, n);
    for (uint32_t i = 0u; i < u->flag_count && opt->own; i += 1u)
    {
        argv[n++] = u->flags[i];
    }
    argv[n++] = "-c";
    argv[n++] = opt->own ? (char*)u->source : text;
    argv[n++] = "-o";
    argv[n++] = object;
    argv[n] = NULL;
    const int status = eq_tool_status(argv, NULL, messages);
    return status == 0 && access(object, R_OK) != 0 ? -1 : status;
}

// What a unit's text gives with the other build's compiler C, against what this build's gave: OBJECT, or with another OUTCOME its MESSAGES.
// Notes in S whether both are the same object, or what differs. Two refusals with one message are no difference, but no object either.
static void eq_note_other(const EqOptions* opt, uint32_t number, const EqUnit* u, uint32_t c, char* text, const char* object, EqOutcome outcome, const char* messages, EqUnitState* s)
{
    char other[PATH_MAX];
    char says[PATH_MAX];
    eq_unit_path(opt, number, "other.o", other);
    eq_unit_path(opt, number, "other.messages", says);
    const int status = eq_compile_with_ours(opt, opt->others[c], c, u, text, other, says);
    const EqOutcome others = eq_outcome(status, says);
    s->same[c] = false;
    s->against[c][0] = '\0';
    if (others != EQ_MADE && (others != outcome || outcome == EQ_FAILED))
    {
        eq_why_no_object(others, status, says, s->against[c], sizeof(s->against[c]));
    }
    else if (others != outcome)
    {
        snprintf(s->against[c], sizeof(s->against[c]), "it gives an object");
    }
    else
    {
        const int64_t at = outcome == EQ_MADE ? eq_first_difference(object, other) : eq_first_difference(messages, says);
        s->same[c] = outcome == EQ_MADE && at < 0;
        if (at >= 0)
        {
            snprintf(s->against[c], sizeof(s->against[c]), "its %s from byte %lld on", outcome == EQ_MADE ? "object differs" : "message is another", (long long)at);
        }
    }
    (void)unlink(other);
    (void)unlink(says);
}

// Compiles a unit with clang and with our compilers, which all get one text, and with another build's, if there are any. S gets what they gave,
// but for the numbers. Objects and texts are files in the program's directory.
static void eq_compile(const EqOptions* opt, uint32_t number, const EqUnit* u, EqUnitState* s)
{
    char text[PATH_MAX];
    char object[PATH_MAX];
    char layout[PATH_MAX];
    char messages[PATH_MAX];
    eq_unit_path(opt, number, "i", text);
    eq_unit_path(opt, number, "clang.o", object);
    eq_unit_path(opt, number, "layout", layout);
    eq_unit_path(opt, number, "messages", messages);
    // A unit may have GNU C that clang refuses, and something else for clang. Our compilers get that text, too, unless they read the file.
    const bool as_ours = eq_compile_with_clang(opt, number, u, true);
    const bool ok = as_ours || (!opt->own && eq_compile_with_clang(opt, number, u, false));
    char first[120];
    if (!ok)
    {
        eq_first_error(access(object, F_OK) == 0 || access(layout, F_OK) != 0 ? messages : layout, first, sizeof(first));
    }
    for (uint32_t c = 0u; c < 2u; c += 1u)
    {
        s->why[c][0] = '\0';
        s->failed[c] = false;
        if (!ok)
        {
            snprintf(s->why[c], sizeof(s->why[c]), "clang: %s", first);
        }
        else if (opt->ours[c] != NULL)
        {
            eq_unit_path(opt, number, eq_compilers[c], object);
            const int status = eq_compile_with_ours(opt, opt->ours[c], c, u, text, object, messages);
            const EqOutcome outcome = eq_outcome(status, messages);
            s->failed[c] = outcome == EQ_FAILED;
            if (opt->others[c] != NULL)
            {
                eq_note_other(opt, number, u, c, text, object, outcome, messages, s);
            }
            if (outcome != EQ_MADE)
            {
                eq_why_no_object(outcome, status, messages, s->why[c], sizeof(s->why[c]));
                (void)unlink(object);
            }
        }
    }
    s->other = ok && !as_ours;
}

// Disassembles the objects of COUNT units, at most BUSTER_EQ_BATCH, that eq_compile left.
static void eq_list_units(const EqOptions* opt, uint32_t first, uint32_t count)
{
    static char paths[3u * BUSTER_EQ_BATCH][PATH_MAX];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < 3u * count; i += 1u)
    {
        eq_unit_path(opt, first + i / 3u, i % 3u == 0u ? "clang.o" : eq_compilers[i % 3u - 1u], paths[n]);
        n += access(paths[n], R_OK) == 0 ? 1u : 0u;
    }
    eq_list_objects(paths, n, opt->objdump);
}

typedef struct EqLoaded EqLoaded;
struct EqLoaded
{
    EqObject clang;
    EqObject ours;
    EqFacts facts;
    EqSource source;
    uint32_t unit;     // 1 more than its number, or 0
    uint32_t compiler; // and 1 more than the compiler's
};

// Gets clang's object of a unit and compiler C's, if L doesn't have them. Returns what is wrong, or NULL.
static const char* eq_load_unit(const EqOptions* opt, EqLoaded* l, uint32_t unit, uint32_t c)
{
    char path[PATH_MAX];
    if (l->unit != unit + 1u)
    {
        eq_close_object(&l->clang);
        eq_free_facts(&l->facts);
        eq_free_text(&l->source.text);
        free(l->source.places);
        free(l->source.free_reads);
        memset(&l->source, 0, sizeof(l->source));
        eq_unit_path(opt, unit, "i", l->source.path);
        eq_unit_path(opt, unit, "clang.o", path);
        eq_open_object(&l->clang, path);
        eq_unit_path(opt, unit, "ll", path);
        char* const ir = eq_read_text(path);
        char* const text = eq_read_text(l->source.path);
        l->facts.asks = text == NULL || eq_may_align(text);
        free(text);
        eq_unit_path(opt, unit, "layout", path);
        char* const layout = eq_read_text(path);
        if (ir != NULL && layout != NULL)
        {
            eq_read_ir(&l->facts, ir);
            eq_read_layout(&l->facts, layout);
        }
        l->compiler = 0u;
    }
    if (l->compiler != c + 1u)
    {
        eq_close_object(&l->ours);
        eq_unit_path(opt, unit, eq_compilers[c], path);
        eq_open_object(&l->ours, path);
        if (l->clang.o.error[0] == '\0' && l->ours.o.error[0] == '\0')
        {
            eq_settle(&l->clang, &l->ours, opt->second != NULL);
        }
    }
    l->unit = unit + 1u;
    l->compiler = c + 1u;
    const bool frames = l->facts.slots.count != 0u || opt->second != NULL; // which a kernel may have none of
    const bool empty = l->clang.function_count != 0u && (l->facts.functions.count == 0u || !frames);
    return l->clang.o.error[0] != '\0' ? l->clang.o.error : l->ours.o.error[0] != '\0' ? l->ours.o.error : l->facts.error[0] != '\0' ? l->facts.error : l->facts.ir == NULL || empty ? "clang's IR or its report of the frames is missing" : NULL;
}

// ---------------------------------------------------------------------------
// The work
// ---------------------------------------------------------------------------

#define BUSTER_EQ_CHUNK 24u // functions and objects of a unit that a process judges in one go

typedef struct EqResult EqResult;
struct EqResult
{
    char name[BUSTER_EQ_NAME];
    char why[176];
    uint32_t unit;
    uint32_t attempt; // the last one
    uint32_t time;    // in microseconds
    uint8_t compiler;
    uint8_t verdict;
    uint8_t about; // an EqAbout
    bool used;
    bool left_out; // clang's object has the function and ours doesn't
    bool reordered; // ours reads in another order that C leaves open
};

enum EqAbout
{
    EQ_ABOUT_FUNCTION,
    EQ_ABOUT_DATA,
    EQ_ABOUT_SYMBOLS,
};

typedef struct EqTask EqTask;
struct EqTask
{
    uint32_t unit;
    uint32_t first; // of clang's functions, by address; the objects of data come after them
    uint32_t result;
    uint8_t compiler;
};

// What all processes share.
typedef struct EqShared EqShared;
struct EqShared
{
    _Atomic uint32_t next;
    _Atomic uint32_t failed;
};

// Runs WORK in OPT's number of processes, each of which takes numbers from S until COUNT.
static bool eq_in_processes(uint32_t jobs, uint32_t count, EqShared* s, void (*work)(void*, uint32_t), void* of)
{
    pid_t pids[256];
    uint32_t started = 0u;
    s->next = 0u;
    s->failed = 0u;
    fflush(stdout);
    const uint32_t n = jobs < count ? jobs : count;
    for (uint32_t i = 0u; i < n && i < 256u; i += 1u)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            for (uint32_t k = s->next++; k < count; k = s->next++)
            {
                work(of, k);
            }
            fflush(stdout);
            _exit(0);
        }
        pids[started] = pid;
        started += pid > 0 ? 1u : 0u;
    }
    bool ok = started != 0u || count == 0u;
    for (uint32_t i = 0u; i < started; i += 1u)
    {
        int status = -1;
        while (waitpid(pids[i], &status, 0) < 0 && errno == EINTR)
        {
        }
        ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    return ok && s->failed == 0u;
}

typedef struct EqWork EqWork;
struct EqWork
{
    const EqOptions* opt;
    const EqUnit* units;
    uint32_t unit_count;
    uint32_t batch; // so many units are compiled in one go
    uint32_t chunk; // and so many of a unit's functions judged
    EqUnitState* states;
    const EqTask* tasks;
    EqResult* results;
    EqLoaded* loaded;
    EqRun* run;
};

// Compiles a batch of units, counts what clang's objects have, and disassembles them all.
static void eq_work_compile(void* of, uint32_t batch)
{
    EqWork* const w = (EqWork*)of;
    const uint32_t first = batch * w->batch;
    const uint32_t end = w->unit_count - first < w->batch ? w->unit_count : first + w->batch;
    for (uint32_t unit = first; unit < end; unit += 1u)
    {
        EqUnitState* const s = &w->states[unit];
        if (w->opt->second != NULL)
        {
            eq_compile_pair(w->opt, unit, &w->units[unit], s->why);
        }
        else
        {
            eq_compile(w->opt, unit, &w->units[unit], s);
        }
        EqObject ob;
        char path[PATH_MAX];
        eq_unit_path(w->opt, unit, "clang.o", path);
        memset(&ob, 0, sizeof(ob));
        ob.o.file = wf_corpus_read_file(path, &ob.o.file_bytes);
        if (ob.o.file != NULL && eq_read_sections(&ob) != 0u)
        {
            eq_read_symbols(&ob);
            s->count = ob.function_count + ob.data_count + 1u;
            s->outside = ob.outside;
        }
        else if (s->why[0][0] == '\0' || (w->opt->second == NULL && s->why[1][0] == '\0'))
        {
            snprintf(s->why[0], sizeof(s->why[0]), "clang's object: %s", ob.o.error);
            memcpy(s->why[1], s->why[0], sizeof(s->why[0]));
        }
        eq_close_object(&ob);
        if (w->opt->spoil != NULL)
        {
            eq_unit_path(w->opt, unit, w->opt->spoil, path);
            (void)!truncate(path, 0);
        }
    }
    eq_list_units(w->opt, first, end - first);
}

// Whether OB defines the symbol NAME.
static bool eq_defines(const EqObject* ob, const char* name)
{
    bool found = false;
    for (uint32_t i = 1u; i < ob->o.sym_count && !found; i += 1u)
    {
        found = ob->o.syms[i].st_shndx != SHN_UNDEF && strcmp(eq_symbol_name(ob, i), name) == 0;
    }
    return found;
}

// Judges function I of clang's object, or the object of data that comes after all functions, or last the symbols.
static void eq_judge_one(EqRun* run, EqLoaded* l, uint32_t i, const char* only, EqResult* r)
{
    const EqObject* const a = &l->clang;
    const EqObject* const b = &l->ours;
    if (i < a->function_count)
    {
        const char* const name = a->functions[i].name;
        const uint32_t ours = eq_function_by_name(b, name);
        // One that ours doesn't have is static and nothing needs it, or the symbols differ. But a name without code is no function.
        const bool own = run->pair && (a->functions[i].local || (ours != UINT32_MAX && b->functions[ours].local)); // compared where it is called
        r->used = ours != UINT32_MAX && !own && (only == NULL || strcmp(only, name) == 0);
        const bool empty = ours == UINT32_MAX && !own && eq_defines(b, name);
        r->left_out = ours == UINT32_MAX && !own && !empty;
        snprintf(r->name, sizeof(r->name), "%s", name);
        if (empty && (only == NULL || strcmp(only, name) == 0))
        {
            r->used = true;
            r->verdict = EQ_DIFFERS;
            snprintf(r->why, sizeof(r->why), "it has no code");
        }
        else if (r->used)
        {
            struct timespec from;
            struct timespec to;
            (void)clock_gettime(CLOCK_MONOTONIC, &from);
            run->object[0] = a;
            run->object[1] = b;
            run->facts = &l->facts;
            run->source = &l->source;
            run->function[0] = i;
            run->function[1] = ours;
            // What a crash leaves.
            r->verdict = EQ_UNDECIDED;
            snprintf(r->why, sizeof(r->why), "wf_equiv crashed");
            r->verdict = (uint8_t)eq_judge(run, &r->attempt);
            (void)clock_gettime(CLOCK_MONOTONIC, &to);
            r->time = (uint32_t)((to.tv_sec - from.tv_sec) * 1000000 + (to.tv_nsec - from.tv_nsec) / 1000);
            snprintf(r->why, sizeof(r->why), "%s", run->why);
            r->reordered = run->reordered && eq_is_proof((enum EqVerdict)r->verdict);
        }
    }
    else if (only == NULL && i == a->function_count + a->data_count)
    {
        r->used = true;
        r->about = EQ_ABOUT_SYMBOLS;
        snprintf(r->name, sizeof(r->name), "symbol table");
        r->verdict = eq_same_symbols(a, b, r->why, sizeof(r->why)) ? EQ_PROVED : EQ_DIFFERS;
    }
    else if (only == NULL)
    {
        const uint32_t sym = a->data[i - a->function_count];
        uint32_t length = 0u;
        const char* const name = eq_short_name(eq_symbol_name(a, sym), &length);
        const uint32_t ours = eq_data_by_short_name(a, name, length) != 0u ? eq_data_by_short_name(b, name, length) : 0u;
        const char* const full = eq_symbol_name(a, sym);
        const EqIrObject* const object = eq_find_object(&l->facts, full, (uint32_t)strlen(full));
        const uint32_t align = object != NULL ? object->align : 1u;
        const bool distances = object != NULL && object->distances; // between labels, which are each compiler's own
        r->used = ours != 0u && !distances;
        r->about = EQ_ABOUT_DATA;
        snprintf(r->name, sizeof(r->name), "data %.*s", (int)length, name);
        r->verdict = r->used && !eq_same_data(a, sym, b, ours, align, r->why, sizeof(r->why)) ? EQ_DIFFERS : EQ_PROVED;
    }
}

static void eq_work_judge(void* of, uint32_t task)
{
    EqWork* const w = (EqWork*)of;
    const EqTask* const t = &w->tasks[task];
    const EqUnitState* const s = &w->states[t->unit];
    if (w->run == NULL)
    {
        w->run = (EqRun*)malloc(sizeof(EqRun));
        w->loaded = (EqLoaded*)calloc(1u, sizeof(EqLoaded));
        if (w->run == NULL || w->loaded == NULL)
        {
            fprintf(stderr, "wf_equiv: out of memory\n");
            exit(2);
        }
        eq_open_run(w->run);
        w->run->explain = w->opt->function != NULL;
        w->run->pair = w->opt->second != NULL;
        w->run->most = w->opt->turns != 0u ? w->opt->turns : BUSTER_EQ_TURNS;
        w->run->limit = w->opt->steps != 0u ? w->opt->steps : w->run->pair ? BUSTER_EQ_PAIR_STEPS : w->run->limit;
    }
    const char* const wrong = eq_load_unit(w->opt, w->loaded, t->unit, t->compiler);
    for (uint32_t k = 0u; k < w->chunk && t->first + k < s->count; k += 1u)
    {
        EqResult* const r = &w->results[t->result + k];
        r->unit = t->unit;
        r->compiler = t->compiler;
        if (wrong != NULL)
        {
            r->used = k == 0u && t->first == 0u;
            r->verdict = EQ_UNREADABLE;
            snprintf(r->why, sizeof(r->why), "%s", wrong);
        }
        else
        {
            eq_judge_one(w->run, w->loaded, t->first + k, w->opt->function, r);
        }
    }
}

static void* eq_share(size_t bytes)
{
    void* const at = mmap(NULL, bytes + 1u, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (at == MAP_FAILED)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
    return at;
}

// ---------------------------------------------------------------------------
// Reports
// ---------------------------------------------------------------------------

static void eq_print_code(const char* title, const EqObject* ob, uint32_t function)
{
    printf("%s:\n", title);
    for (uint32_t i = 0u; i < ob->functions[function].count; i += 1u)
    {
        const EqInsn* const in = &ob->insns[ob->functions[function].first + i];
        const WfObjInsn* const from = (const WfObjInsn*)ob->o.insns.data;
        const uint32_t at = wf_obj_insn_at(&ob->o, in->addr);
        printf("  %4u  %s %s", i, from[at].mnemonic, from[at].operands);
        for (uint32_t k = 0u; k <= in->count && k < 4u; k += 1u)
        {
            const uint32_t rel = k == in->count ? in->rel : in->v[k].rel;
            if (rel != 0u)
            {
                const EqRel* const r = &ob->rels[rel - 1u];
                printf("  <%s%+lld>", r->cover != 0u ? eq_symbol_name(ob, r->cover) : wf_obj_section_name(&ob->o, r->into), (long long)r->at);
            }
        }
        printf("\n");
    }
}

// Reads the lines of a file, without their ends. The text is LINES's own.
static uint32_t eq_read_lines(const char* path, char*** lines)
{
    static WfCorpusVec texts; // the lines point into them until the program ends
    char* const text = eq_read_text(path);
    uint32_t count = 0u;
    uint32_t cap = 0u;
    *lines = NULL;
    if (text == NULL)
    {
        fprintf(stderr, "wf_equiv: can't read %s\n", path);
        exit(2);
    }
    char** const kept = (char**)wf_corpus_vec_add(&texts, 1u, sizeof(*kept));
    if (kept != NULL)
    {
        *kept = text;
    }
    for (char* at = text; *at != '\0';)
    {
        char* const end = at + strcspn(at, "\n");
        const bool last = *end == '\0';
        *end = '\0';
        if (at[0] != '\0' && at[0] != '#')
        {
            if (count == cap)
            {
                cap = cap != 0u ? cap * 2u : 256u;
                *lines = (char**)realloc(*lines, cap * sizeof(char*));
                if (*lines == NULL)
                {
                    fprintf(stderr, "wf_equiv: out of memory\n");
                    exit(2);
                }
            }
            (*lines)[count] = at;
            count += 1u;
        }
        at = last ? end : end + 1;
    }
    return count;
}

enum
{
    EQ_K_UNIT,
    EQ_K_COMPILER,
    EQ_K_FUNCTION,
    EQ_K_CLASS,
    EQ_K_REASON,
    EQ_K_FIELDS,
};

// How many functions of a group must be proved for every input or left out, and how many of them or proved to 3 turns.
#define BUSTER_EQ_FLOOR "at least"
#define BUSTER_EQ_FLOOR_TURNS "at least to 3 turns"

// A line of the file of --known.
typedef struct EqKnown EqKnown;
struct EqKnown
{
    const char* field[EQ_K_FIELDS];
    size_t length[EQ_K_FIELDS];
    bool is_for[2];    // the compilers
    uint32_t wanted;   // of a name that ends in * and a number: how many functions begin so and end in this class
    uint32_t times[2]; // for how many it happened with each compiler
};

static bool eq_is_field(const EqKnown* k, uint32_t field, const char* text)
{
    return eq_same_text(k->field[field], k->length[field], text, strlen(text));
}

// Whether the line is about FUNCTION, or about several that begin so.
static bool eq_is_about(const EqKnown* k, const char* function)
{
    return k->wanted != 0u ? strncmp(k->field[EQ_K_FUNCTION], function, strcspn(k->field[EQ_K_FUNCTION], "*")) == 0 : eq_is_field(k, EQ_K_FUNCTION, function);
}

// Reads the known differences. Ends the program if a line isn't one.
static uint32_t eq_read_known(const char* path, EqKnown** known)
{
    static const char* const classes[] = { "order", "differs", "refused", BUSTER_EQ_FLOOR, BUSTER_EQ_FLOOR_TURNS, "proved", "proved to 3 turns" };
    char** lines = NULL;
    const uint32_t count = eq_read_lines(path, &lines);
    *known = (EqKnown*)calloc((size_t)count + 1u, sizeof(EqKnown));
    for (uint32_t i = 0u; i < count && *known != NULL; i += 1u)
    {
        EqKnown* const k = &(*known)[i];
        const char* at = lines[i];
        for (uint32_t f = 0u; f < EQ_K_FIELDS; f += 1u)
        {
            k->field[f] = at;
            k->length[f] = f + 1u < EQ_K_FIELDS ? strcspn(at, "\t") : strlen(at);
            at += k->length[f] + (at[k->length[f]] != '\0' ? 1u : 0u);
        }
        const bool both = eq_is_field(k, EQ_K_COMPILER, "both");
        bool is_class = false;
        for (uint32_t c = 0u; c < sizeof(classes) / sizeof(classes[0]); c += 1u)
        {
            is_class = is_class || eq_is_field(k, EQ_K_CLASS, classes[c]);
        }
        k->is_for[0] = both || eq_is_field(k, EQ_K_COMPILER, eq_compilers[0]);
        k->is_for[1] = both || eq_is_field(k, EQ_K_COMPILER, eq_compilers[1]);
        const char* const star = (const char*)memchr(k->field[EQ_K_FUNCTION], '*', k->length[EQ_K_FUNCTION]);
        k->wanted = star != NULL ? (uint32_t)strtoul(star + 1, NULL, 10) : 0u;
        const bool proof = strncmp(k->field[EQ_K_CLASS], "proved", 6u) == 0; // which needs no reason
        if (!is_class || (!k->is_for[0] && !k->is_for[1]) || (k->length[EQ_K_REASON] == 0u && !proof) || (star != NULL && k->wanted == 0u))
        {
            fprintf(stderr, "wf_equiv: %s: not UNIT, cc, opt or both, FUNCTION or NAME*NUMBER, order, differs, refused, proved, proved to 3 turns, %s or %s, and a reason or number: %s\n", path, BUSTER_EQ_FLOOR, BUSTER_EQ_FLOOR_TURNS, lines[i]);
            exit(2);
        }
    }
    free(lines);
    return count;
}

// Whether a line's unit is NAME, or the group that NAME is in: what comes before its first '/'.
static bool eq_is_unit(const EqKnown* k, const char* name, bool group)
{
    const size_t length = k->length[EQ_K_UNIT];
    return strncmp(k->field[EQ_K_UNIT], name, length) == 0 && (name[length] == '\0' || (group && name[length] == '/'));
}

// Notes that FUNCTION of UNIT ended in CLASS with compiler C. Returns whether a line expects that.
static bool eq_expects(EqKnown* known, uint32_t count, const char* unit, uint32_t c, const char* function, const char* class)
{
    bool found = false;
    for (uint32_t i = 0u; i < count && !found; i += 1u)
    {
        EqKnown* const k = &known[i];
        found = k->is_for[c] && eq_is_unit(k, unit, false) && eq_is_about(k, function) && eq_is_field(k, EQ_K_CLASS, class);
        k->times[c] += found ? 1u : 0u;
    }
    return found;
}

// Whether the list has the proofs of the unit NAME as well, and so a line for each of its functions.
static bool eq_has_every_verdict(const EqKnown* known, uint32_t count, const char* name)
{
    bool found = false;
    for (uint32_t i = 0u; i < count && !found; i += 1u)
    {
        found = eq_is_unit(&known[i], name, false) && (eq_is_field(&known[i], EQ_K_CLASS, eq_verdict_names[EQ_PROVED]) || eq_is_field(&known[i], EQ_K_CLASS, eq_verdict_names[EQ_PROVED_TURNS]));
    }
    return found;
}

// Prints the commonest reasons why there is no verdict.
static void eq_report_reasons(const EqResult* results, uint32_t count)
{
    const char* reasons[256];
    uint32_t times[256];
    uint32_t reason_count = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqResult* const r = &results[i];
        const bool open = r->used && r->verdict == EQ_UNDECIDED;
        uint32_t k = 0u;
        while (open && k < reason_count && strcmp(reasons[k], r->why) != 0)
        {
            k += 1u;
        }
        if (open && k < 256u)
        {
            reasons[k] = r->why;
            times[k] = k == reason_count ? 1u : times[k] + 1u;
            reason_count += k == reason_count ? 1u : 0u;
        }
    }
    for (uint32_t shown = 0u; shown < 12u; shown += 1u)
    {
        uint32_t best = 0u;
        for (uint32_t k = 1u; k < reason_count; k += 1u)
        {
            best = times[k] > times[best] ? k : best;
        }
        if (reason_count != 0u && times[best] != 0u)
        {
            printf("  undecided %5u: %s\n", times[best], reasons[best]);
            times[best] = 0u;
        }
    }
}

// Compares KNOWN with what happened: lines that no longer do, and numbers of proved functions. Returns how many are wrong.
static uint32_t eq_check_known(const EqOptions* opt, const EqKnown* known, uint32_t known_count, const EqUnit* units, uint32_t unit_count, const EqResult* results, uint32_t count)
{
    uint32_t wrong = 0u;
    for (uint32_t i = 0u; i < known_count; i += 1u)
    {
        const EqKnown* const k = &known[i];
        const bool turns = eq_is_field(k, EQ_K_CLASS, BUSTER_EQ_FLOOR_TURNS);
        const bool floor = turns || eq_is_field(k, EQ_K_CLASS, BUSTER_EQ_FLOOR);
        bool here = false; // the run has the unit
        for (uint32_t u = 0u; u < unit_count && !here; u += 1u)
        {
            here = eq_is_unit(k, units[u].name, floor);
        }
        for (uint32_t c = 0u; c < 2u; c += 1u)
        {
            const bool asked = here && k->is_for[c] && opt->ours[c] != NULL && opt->function == NULL;
            uint32_t proved = 0u;
            for (uint32_t n = 0u; n < count && floor && asked; n += 1u)
            {
                const EqResult* const r = &results[n];
                const bool counts = r->about == EQ_ABOUT_FUNCTION && r->compiler == c && (r->left_out || (r->used && (r->verdict == EQ_PROVED || (turns && r->verdict == EQ_PROVED_TURNS))));
                proved += counts && eq_is_unit(k, units[r->unit].name, true) ? 1u : 0u;
            }
            if (asked && floor && proved < strtoul(k->field[EQ_K_REASON], NULL, 10))
            {
                printf("%.*s, %s: %u functions proved%s or left out, and not at least %s\n", (int)k->length[EQ_K_UNIT], k->field[EQ_K_UNIT], eq_compilers[c], proved, turns ? " to 3 turns or more" : " for every input", k->field[EQ_K_REASON]);
                wrong += 1u;
            }
            else if (asked && !floor && (k->wanted != 0u ? k->times[c] != k->wanted : k->times[c] == 0u))
            {
                printf("known, but it happens %u times with %s: %s\n", k->times[c], eq_compilers[c], k->field[EQ_K_UNIT]);
                wrong += 1u;
            }
        }
    }
    return wrong;
}

// Prints which units were compared as clang's own macros have them, and how many of the proofs are theirs: about a text that our compilers
// wouldn't make of the file.
static void eq_report_others(const EqUnit* units, uint32_t unit_count, const EqUnitState* states, const EqResult* results, uint32_t count)
{
    uint32_t others = 0u;
    uint32_t proved = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqResult* const r = &results[i];
        proved += r->used && r->about == EQ_ABOUT_FUNCTION && states[r->unit].other && eq_is_proof((enum EqVerdict)r->verdict) ? 1u : 0u;
    }
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        others += states[u].other ? 1u : 0u;
    }
    if (others != 0u)
    {
        printf("  other macros %5u units, which clang takes with its own alone, with %u of the proofs:", others, proved);
        for (uint32_t u = 0u; u < unit_count; u += 1u)
        {
            printf("%s%s", states[u].other ? " " : "", states[u].other ? units[u].name : "");
        }
        printf("\n");
    }
}

#include "equiv_layer.c"

// Prints for which units the other build's compilers don't give what this build's do, and how many objects are the same. Returns how many
// aren't, with those that nothing was compared for. A unit without an object here has its reason in the report already.
static uint32_t eq_report_same(const EqOptions* opt, const EqUnit* units, uint32_t unit_count, const EqUnitState* states)
{
    uint32_t wrong = 0u;
    uint32_t same[2] = { 0u };
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        for (uint32_t c = 0u; c < 2u; c += 1u)
        {
            const EqUnitState* const s = &states[u];
            const bool missing = !s->same[c] && s->against[c][0] == '\0' && s->why[c][0] == '\0';
            if (opt->others[c] != NULL && (missing || s->against[c][0] != '\0'))
            {
                printf("%s\t%s\t-\tother build\t%s\n", units[u].name, eq_compilers[c], missing ? "nothing was compared" : s->against[c]);
                wrong += 1u;
            }
            same[c] += s->same[c] ? 1u : 0u;
        }
    }
    if (opt->others[0] != NULL || opt->others[1] != NULL)
    {
        printf("  other build  %5u objects of buster-cc and %u of buster-opt -O2 are the same bytes, %u aren't\n", same[0], same[1], wrong);
    }
    return wrong;
}

// Prints the results and returns whether all is as expected.
static bool eq_report(const EqOptions* opt, const EqUnit* units, uint32_t unit_count, const EqUnitState* states, const EqResult* results, uint32_t count)
{
    uint32_t totals[2][EQ_VERDICTS] = { { 0u } };
    uint32_t objects[2][2] = { { 0u } };
    uint32_t left_out[2] = { 0u };
    uint32_t reordered[2] = { 0u };
    uint32_t outside = 0u;
    EqKnown* known = NULL;
    const uint32_t known_count = opt->known != NULL ? eq_read_known(opt->known, &known) : 0u;
    uint32_t unexpected = 0u;
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        outside += states[u].outside;
        for (uint32_t c = 0u; c < 2u; c += 1u)
        {
            if (opt->ours[c] != NULL && states[u].why[c][0] != '\0' && (states[u].failed[c] || !eq_expects(known, known_count, units[u].name, c, "-", "refused")))
            {
                printf("%s\t%s\t-\t%s\t%.*s\n", units[u].name, eq_compilers[c], states[u].failed[c] ? "failed" : "refused", (int)strcspn(states[u].why[c], "\n"), states[u].why[c]);
                unexpected += 1u;
            }
        }
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqResult* const r = &results[i];
        left_out[r->compiler] += r->left_out ? 1u : 0u;
        reordered[r->compiler] += r->reordered ? 1u : 0u;
        if (r->left_out && opt->all)
        {
            printf("%s\t%s\t%s\tleft out\t\n", units[r->unit].name, eq_compilers[r->compiler], r->name);
        }
        if (r->used)
        {
            const bool unproved = r->verdict == EQ_DIFFERS || r->verdict == EQ_ORDER || r->verdict == EQ_UNREADABLE || (opt->prove && r->verdict != EQ_PROVED);
            const bool exact = r->about == EQ_ABOUT_FUNCTION && eq_has_every_verdict(known, known_count, units[r->unit].name);
            const bool wrong = (unproved || exact) && !eq_expects(known, known_count, units[r->unit].name, r->compiler, r->name, eq_verdict_names[r->verdict]);
            totals[r->compiler][r->verdict] += r->about == EQ_ABOUT_FUNCTION ? 1u : 0u;
            objects[r->compiler][r->verdict == EQ_DIFFERS ? 1u : 0u] += r->about == EQ_ABOUT_DATA ? 1u : 0u;
            unexpected += wrong ? 1u : 0u;
            if (opt->all || wrong)
            {
                printf("%s\t%s\t%s\t%s\t%s", units[r->unit].name, eq_compilers[r->compiler], r->name, eq_verdict_names[r->verdict], r->why);
                printf(opt->times ? "\t%u\t%u\n" : "\n", r->attempt, r->time);
            }
        }
    }
    unexpected += eq_report_same(opt, units, unit_count, states);
    unexpected += eq_check_known(opt, known, known_count, units, unit_count, results, count);
    for (uint32_t i = 0u; i < count && opt->layer != NULL; i += 1u)
    {
        const EqResult* const r = &results[i];
        if (r->used && r->about == EQ_ABOUT_FUNCTION && r->verdict == EQ_PROVED && !eq_note_proof(opt->layer, r->name))
        {
            printf("%s: no operation of the layer, or one that is proved already\n", r->name);
            unexpected += 1u;
        }
    }
    unexpected += opt->layer != NULL ? eq_check_layer(opt->layer, opt->listed) : 0u;
    for (uint32_t c = 0u; c < 2u; c += 1u)
    {
        uint32_t sum = 0u;
        for (uint32_t v = 0u; v < EQ_VERDICTS; v += 1u)
        {
            sum += totals[c][v];
        }
        if (opt->ours[c] != NULL)
        {
            printf("%s: %u functions:", opt->second != NULL ? "second version" : c == 0u ? "buster-cc" : "buster-opt -O2", sum);
            for (uint32_t v = 0u; v < EQ_VERDICTS; v += 1u)
            {
                printf(" %u %s (%.1f%%)%s", totals[c][v], eq_verdict_names[v], sum != 0u ? 100.0 * totals[c][v] / sum : 0.0, v + 1u < EQ_VERDICTS ? "," : "");
            }
            printf("; %u of the proofs with reads in another order that C leaves open; %u that ours leaves out; static objects: %u equal, %u different\n", reordered[c], left_out[c], objects[c][0], objects[c][1]);
        }
    }
    if (outside != 0u)
    {
        printf("  not compared %5u: outside .text\n", outside);
    }
    eq_report_others(units, unit_count, states, results, count);
    eq_report_reasons(results, count);
    free(known);
    return unexpected == 0u;
}

// ---------------------------------------------------------------------------
// The program
// ---------------------------------------------------------------------------

static bool eq_run_units(const EqOptions* opt, const EqUnit* units, uint32_t unit_count)
{
    EqShared* const shared = (EqShared*)eq_share(sizeof(EqShared));
    EqUnitState* const states = (EqUnitState*)eq_share(unit_count * sizeof(EqUnitState));
    const uint32_t share = unit_count / (opt->jobs * 8u) + 1u;
    EqWork w = { .opt = opt, .units = units, .unit_count = unit_count, .batch = share < BUSTER_EQ_BATCH ? share : BUSTER_EQ_BATCH, .states = states };
    w.chunk = opt->layer != NULL ? 1u : BUSTER_EQ_CHUNK; // the vector layer is one unit, whose nine slowest operations stand together
    bool ok = eq_in_processes(opt->jobs, (unit_count + w.batch - 1u) / w.batch, shared, eq_work_compile, &w);
    uint32_t tasks = 0u;
    uint32_t results = 0u;
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        tasks += 2u * (states[u].count / w.chunk + 1u);
    }
    EqTask* const list = (EqTask*)calloc((size_t)tasks + 1u, sizeof(EqTask));
    uint32_t n = 0u;
    for (uint32_t u = 0u; u < unit_count && list != NULL; u += 1u)
    {
        for (uint8_t c = 0u; c < 2u; c += 1u)
        {
            const uint32_t count = opt->ours[c] != NULL && states[u].why[c][0] == '\0' ? states[u].count : 0u;
            for (uint32_t first = 0u; first < count; first += w.chunk)
            {
                list[n] = (EqTask){ .unit = u, .first = first, .result = results + first, .compiler = c };
                n += 1u;
            }
            results += count;
        }
    }
    w.tasks = list;
    w.results = (EqResult*)eq_share(((size_t)results + 1u) * sizeof(EqResult));
    ok = ok && list != NULL && eq_in_processes(opt->jobs, n, shared, eq_work_judge, &w);
    if (!ok)
    {
        printf("wf_equiv: a process failed\n");
    }
    const bool expected = eq_report(opt, units, unit_count, states, w.results, results);
    if (opt->function != NULL)
    {
        EqLoaded l;
        memset(&l, 0, sizeof(l));
        for (uint32_t c = 0u; c < 2u; c += 1u)
        {
            const bool have = opt->ours[c] != NULL && states[0].why[c][0] == '\0' && eq_load_unit(opt, &l, 0u, c) == NULL;
            const uint32_t a = have ? eq_function_by_name(&l.clang, opt->function) : UINT32_MAX;
            const uint32_t b = have ? eq_function_by_name(&l.ours, opt->function) : UINT32_MAX;
            if (a != UINT32_MAX && b != UINT32_MAX)
            {
                if (c == 0u || opt->ours[0] == NULL)
                {
                    eq_print_code(opt->second != NULL ? "first version" : "clang -O0", &l.clang, a);
                }
                eq_print_code(opt->second != NULL ? "second version" : c == 0u ? "buster-cc" : "buster-opt -O2", &l.ours, b);
            }
        }
    }
    free(list);
    return ok && expected;
}

static void eq_remove_directory(const char* path)
{
    DIR* const dir = opendir(path);
    for (struct dirent* e = dir != NULL ? readdir(dir) : NULL; e != NULL; e = readdir(dir))
    {
        char file[PATH_MAX];
        snprintf(file, sizeof(file), "%s/%s", path, e->d_name);
        (void)unlink(file);
    }
    if (dir != NULL)
    {
        (void)closedir(dir);
    }
    (void)rmdir(path);
}

// Adds a unit. FLAGS, if any, are split at tabs if there is one, or at spaces, and become the unit's own.
static void eq_add_unit(EqUnit** units, uint32_t* count, const char* name, size_t name_length, const char* source, size_t source_length, char* flags)
{
    if (*count % 256u == 0u)
    {
        *units = (EqUnit*)realloc(*units, (*count + 256u) * sizeof(EqUnit));
    }
    EqUnit* const u = &(*units)[*count];
    memset(u, 0, sizeof(*u));
    snprintf(u->name, sizeof(u->name), "%.*s", (int)name_length, name);
    snprintf(u->source, sizeof(u->source), "%.*s", (int)source_length, source);
    char* save = NULL;
    const char* const between = flags != NULL && strchr(flags, '\t') != NULL ? "\t" : " ";
    for (char* f = flags != NULL ? strtok_r(flags, between, &save) : NULL; f != NULL && u->flag_count < BUSTER_EQ_FLAGS; f = strtok_r(NULL, between, &save))
    {
        u->flags[u->flag_count] = f;
        u->flag_count += 1u;
    }
    *count += 1u;
}

// Proves the vector layer in U's header, and compares what is proved with the list of --known. Returns the program's result.
static int eq_run_layer(EqOptions* opt, EqUnit* u)
{
    static EqLayer layer;
    static EqLayer list;
    char header[PATH_MAX];
    const bool listed = opt->known != NULL;
    const bool read = (!listed || eq_read_layer_list(opt->known, &list)) && realpath(u->source, header) != NULL;
    snprintf(u->source, sizeof(u->source), "%s/layer.c", opt->dir);
    snprintf(u->name, sizeof(u->name), "layer");
    FILE* const out = read ? fopen(u->source, "w") : NULL;
    const enum EqLayerState state = out != NULL ? eq_write_layer(out, header, &layer) : EQ_LAYER_BROKEN;
    const bool written = out != NULL && fclose(out) == 0;
    int rc = 2;
    opt->known = NULL;
    if (!written)
    {
        fprintf(stderr, "wf_equiv: can't read the header or the list, or write %s\n", u->source);
    }
    else if (state == EQ_LAYER_NONE)
    {
        printf("vector layer: %s has none%s%s\n", header, listed ? ", but its operations are in " : "", listed ? list.path : "");
        rc = listed ? 1 : 2;
    }
    else if (state == EQ_LAYER_THERE)
    {
        opt->layer = &layer;
        opt->listed = listed ? &list : NULL;
        rc = eq_run_units(opt, u, 1u) ? 0 : 1;
    }
    free(layer.lines);
    free(list.lines);
    return rc;
}

#include "equiv_cpu.c"
#include "equiv_test.c"

int main(int argc, char** argv)
{
    EqOptions opt = { .clang = "clang", .objdump = "llvm-objdump" };
    EqUnit* units = NULL;
    uint32_t unit_count = 0u;
    char* flags[BUSTER_EQ_FLAGS];
    uint32_t flag_count = 0u;
    bool self_test = false;
    const bool layer = argc > 1 && strcmp(argv[1], "layer") == 0;
    const bool pair = layer || (argc > 1 && strcmp(argv[1], "pair") == 0);
    bool usage = false;
    bool rest = false;
    opt.jobs = (uint32_t)sysconf(_SC_NPROCESSORS_ONLN);
    for (int i = pair ? 2 : 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        const char** const value = strcmp(a, "--clang") == 0 ? &opt.clang : strcmp(a, "--cc") == 0 ? &opt.ours[0] : strcmp(a, "--opt") == 0 ? &opt.ours[1] : strcmp(a, "--llvm-objdump") == 0 ? &opt.objdump
                                 : strcmp(a, "--known") == 0 ? &opt.known : strcmp(a, "--function") == 0 ? &opt.function
                                 : strcmp(a, "--other-cc") == 0 ? &opt.others[0] : strcmp(a, "--other-opt") == 0 ? &opt.others[1]
                                 : strcmp(a, "--first") == 0 ? &opt.flags[0] : strcmp(a, "--second") == 0 ? &opt.flags[1] : NULL;
        const bool more = i + 1 < argc;
        if (rest)
        {
            usage = usage || flag_count == BUSTER_EQ_FLAGS;
            flags[flag_count < BUSTER_EQ_FLAGS ? flag_count : 0u] = argv[i];
            flag_count += 1u;
        }
        else if (strcmp(a, "--") == 0)
        {
            rest = true;
        }
        else if (value != NULL && more)
        {
            i += 1;
            *value = argv[i];
        }
        else if (strcmp(a, "--jobs") == 0 && more)
        {
            i += 1;
            opt.jobs = (uint32_t)strtoul(argv[i], NULL, 10);
        }
        else if (strcmp(a, "--steps") == 0 && more)
        {
            i += 1;
            opt.steps = strtoull(argv[i], NULL, 10);
        }
        else if (strcmp(a, "--turns") == 0 && more && pair)
        {
            i += 1;
            opt.turns = (uint32_t)strtoul(argv[i], NULL, 10);
            usage = usage || opt.turns < BUSTER_EQ_TURNS || opt.turns > BUSTER_EQ_PAIR_TURNS;
        }
        else if (strcmp(a, "--list") == 0 && more)
        {
            i += 1;
            char** lines = NULL;
            const uint32_t n = eq_read_lines(argv[i], &lines);
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                const size_t name = strcspn(lines[k], "\t");
                char* const source = lines[k] + name + (lines[k][name] != '\0' ? 1u : 0u);
                const size_t length = strcspn(source, "\t");
                eq_add_unit(&units, &unit_count, lines[k], name, source, length, source[length] != '\0' ? source + length + 1u : NULL);
            }
            free(lines); // but not the text, which the units keep
        }
        else if (strcmp(a, "--all") == 0)
        {
            opt.all = true;
        }
        else if (strcmp(a, "--times") == 0)
        {
            opt.times = true;
        }
        else if (strcmp(a, "--own-preprocessor") == 0)
        {
            opt.own = true;
        }
        else if (strcmp(a, "--self-test") == 0)
        {
            self_test = true;
        }
        else if (strcmp(a, "--every-form") == 0)
        {
            opt.every_form = true;
        }
        else if (a[0] != '-' && pair && !layer && unit_count == 1u && opt.second == NULL)
        {
            opt.second = a;
        }
        else if (a[0] != '-')
        {
            const char* const slash = strrchr(a, '/');
            const char* const name = slash != NULL ? slash + 1 : a;
            eq_add_unit(&units, &unit_count, name, strlen(name), a, strlen(a), NULL);
        }
        else
        {
            usage = true;
        }
    }
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        for (uint32_t k = 0u; k < flag_count && units[u].flag_count < BUSTER_EQ_FLAGS; k += 1u)
        {
            units[u].flags[units[u].flag_count] = flags[k];
            units[u].flag_count += 1u;
        }
    }
    if (pair && unit_count == 1u)
    {
        opt.second = opt.second != NULL ? opt.second : units[0].source; // one file, whose functions are other ones with the other flags
        opt.ours[0] = opt.clang;
        opt.ours[1] = NULL;
        eq_compilers[0] = "second";
        opt.prove = layer;
        opt.turns = layer && opt.turns == 0u ? BUSTER_EQ_LAYER_TURNS : opt.turns;
    }
    int rc = 2;
    for (uint32_t c = 0u; c < 2u; c += 1u)
    {
        usage = usage || (opt.others[c] != NULL && (pair || self_test || opt.ours[c] == NULL)); // there is nothing to compare it with
    }
    usage = usage || opt.jobs == 0u || (pair && unit_count != 1u) || (!self_test && (unit_count == 0u || (opt.ours[0] == NULL && opt.ours[1] == NULL)));
    if (usage)
    {
        fprintf(stderr, "usage: wf_equiv [--clang P] [--cc P] [--opt P] [--other-cc P] [--other-opt P] [--llvm-objdump P] [--list F] [--known F] [--function N] [--jobs N] [--steps N] [--all] [--times] [--own-preprocessor] FILE.c ... [-- FLAGS]\n"
                        "       wf_equiv pair [--clang P] [--llvm-objdump P] [--first FLAGS] [--second FLAGS] [--function N] [--jobs N] [--steps N] [--turns N] [--all] [--times] A.c [B.c] [-- FLAGS]\n"
                        "       wf_equiv layer [--clang P] [--llvm-objdump P] [--function N] [--jobs N] [--steps N] [--turns N] [--all] [--times] isa.h [-- FLAGS]\n"
                        "       wf_equiv --self-test [--every-form] [--clang P] [--cc P] [--opt P] [--llvm-objdump P] [--list F] [FILE.c ...] [-- FLAGS]\n");
    }
    else
    {
        const char* const shm = access("/dev/shm", W_OK) == 0 ? "/dev/shm" : "/tmp";
        snprintf(opt.dir, sizeof(opt.dir), "%s/wf_equiv_XXXXXX", shm);
        if (mkdtemp(opt.dir) == NULL)
        {
            fprintf(stderr, "wf_equiv: can't make a directory under %s\n", shm);
        }
        else
        {
            const WfScratch scratch = wf_scratch_watch(opt.dir, false);
            rc = layer ? eq_run_layer(&opt, &units[0]) : (self_test ? eq_self_test(&opt, units, unit_count) : eq_run_units(&opt, units, unit_count)) ? 0 : 1;
            (void)wf_scratch_end(scratch, opt.dir);
        }
    }
    free(units);
    return rc;
}
