// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_objcheck --faults (#5837): the test of the checker. Each fault below breaks one rule by changing a few bytes of an
// object that passes. The rule named with it must reject the changed object; where the change can also show up as another
// failure, that rule is named too. A fault that finds no place in any of the objects fails as well, so a compiler change
// that takes a shape away can't leave a rule untested. src/samples/compiler/objcheck/shapes.c has a place for every
// one.

#define BUSTER_OC_SITES 4u // the most places of one object where a fault is tried
#define BUSTER_OC_FAULT_BYTES 8u

// The bytes that a fault writes, at an offset of the file.
typedef struct OcPatch OcPatch;
struct OcPatch
{
    uint64_t at;
    uint8_t bytes[BUSTER_OC_FAULT_BYTES];
    uint32_t count; // 0: this is no place for the fault
};

typedef struct OcFault OcFault;
struct OcFault
{
    enum OcRule rule;
    enum OcRule also; // or OC_RULE_NONE
    const char* what;
    char over; // what it is tried over: 'f' the file once, 's' symbols, 'S' sections, 'r' relocations, 'i' instructions of functions, 't' jump tables, 'e' bytes of .eh_frame
    OcPatch (*make)(const Oc* c, uint32_t i);
};

static OcPatch oc_patch(uint64_t at, uint64_t value, uint32_t count)
{
    OcPatch p = {
        .at = at,
        .count = count,
    };
    memcpy(p.bytes, &value, sizeof(p.bytes));
    return p;
}

static OcPatch oc_no_patch(void)
{
    return (OcPatch){ 0 };
}

static uint64_t oc_file_at(const Oc* c, const void* field)
{
    return (uint64_t)((const uint8_t*)field - c->o.file);
}

static uint64_t oc_text_at(const Oc* c, uint64_t addr)
{
    return c->o.sections[c->o.text_section].sh_offset + addr;
}

// --- The file ---

static OcPatch oc_fault_header(const Oc* c, uint32_t i)
{
    (void)i;
    return oc_patch(offsetof(Elf64_Ehdr, e_shstrndx), c->o.section_count, 2u);
}

static OcPatch oc_fault_section_size(const Oc* c, uint32_t i)
{
    const Elf64_Shdr* const sh = &c->o.sections[i];
    return i == c->o.text_section ? oc_patch(oc_file_at(c, &sh->sh_size), sh->sh_size + 64u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_section_align(const Oc* c, uint32_t i)
{
    return i == c->o.text_section ? oc_patch(oc_file_at(c, &c->o.sections[i].sh_addralign), 24u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_section_link(const Oc* c, uint32_t i)
{
    const Elf64_Shdr* const sh = &c->o.sections[i];
    return sh->sh_type == SHT_RELA ? oc_patch(oc_file_at(c, &sh->sh_link), sh->sh_link + 1u, 4u) : oc_no_patch();
}

static OcPatch oc_fault_stack_note(const Oc* c, uint32_t i)
{
    const Elf64_Shdr* const sh = &c->o.sections[i];
    return strcmp(wf_obj_section_name(&c->o, i), ".note.GNU-stack") == 0 ? oc_patch(oc_file_at(c, &sh->sh_flags), SHF_EXECINSTR, 8u) : oc_no_patch();
}

// --- Symbols ---

static bool oc_is_function(const Oc* c, uint32_t i)
{
    const Elf64_Sym* const s = &c->o.syms[i];
    return ELF64_ST_TYPE(s->st_info) == STT_FUNC && oc_is_text(c, s->st_shndx) && s->st_size != 0u;
}

static OcPatch oc_fault_symbol_size(const Oc* c, uint32_t i)
{
    const Elf64_Sym* const s = &c->o.syms[i];
    return oc_is_function(c, i) ? oc_patch(oc_file_at(c, &s->st_size), s->st_size + c->o.sections[s->st_shndx].sh_size, 8u) : oc_no_patch();
}

static OcPatch oc_fault_symbol_section(const Oc* c, uint32_t i)
{
    return oc_is_function(c, i) ? oc_patch(oc_file_at(c, &c->o.syms[i].st_shndx), c->o.section_count, 2u) : oc_no_patch();
}

static OcPatch oc_fault_symbol_twice(const Oc* c, uint32_t i)
{
    const bool pair = i > c->o.sections[c->symtab].sh_info;
    return pair ? oc_patch(oc_file_at(c, &c->o.syms[i].st_name), c->o.syms[i - 1u].st_name, 4u) : oc_no_patch();
}

static OcPatch oc_fault_symbol_local(const Oc* c, uint32_t i)
{
    const Elf64_Sym* const s = &c->o.syms[i];
    return i >= c->o.sections[c->symtab].sh_info ? oc_patch(oc_file_at(c, &s->st_info), ELF64_ST_TYPE(s->st_info), 1u) : oc_no_patch();
}

// --- Functions and the bytes ---

static OcPatch oc_fault_function_start(const Oc* c, uint32_t i)
{
    const Elf64_Sym* const s = &c->o.syms[i];
    return oc_is_function(c, i) ? oc_patch(oc_file_at(c, &s->st_value), s->st_value + 1u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_function_end(const Oc* c, uint32_t i)
{
    const Elf64_Sym* const s = &c->o.syms[i];
    return oc_is_function(c, i) ? oc_patch(oc_file_at(c, &s->st_size), s->st_size - 1u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_decode(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    return in->rel_count == 0u ? oc_patch(oc_text_at(c, in->addr), 0x06u, 1u) : oc_no_patch(); // no instruction in 64-bit mode
}

// The address that a `lea` takes from the place it is at gets a REX.B, which changes nothing.
static OcPatch oc_fault_marked(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    const uint64_t at = oc_text_at(c, in->addr);
    const uint8_t rex = c->image[at];
    const bool here = strncmp(in->mnemonic, "lea", 3u) == 0 && strstr(in->operands, "(%rip)") != NULL && (rex & 0xF0u) == 0x40u;
    return here ? oc_patch(at, rex | 1u, 1u) : oc_no_patch();
}

// --- Relocations ---

// The record in the file of the I-th relocation of the sorted ones.
static uint64_t oc_rela_at(const Oc* c, uint32_t i)
{
    const OcRel* const r = &((const OcRel*)c->rels.data)[i];
    uint64_t at = 0u;
    for (uint32_t s = 1u; s < c->o.section_count && at == 0u; s += 1u)
    {
        const Elf64_Shdr* const sh = &c->o.sections[s];
        for (uint64_t k = 0u; sh->sh_type == SHT_RELA && sh->sh_info == r->section && k < sh->sh_size && at == 0u; k += sizeof(Elf64_Rela))
        {
            Elf64_Rela rela;
            memcpy(&rela, c->o.file + sh->sh_offset + k, sizeof(rela));
            at = rela.r_offset == r->offset ? sh->sh_offset + k : 0u;
        }
    }
    return at;
}

static const OcRel* oc_rel_of(const Oc* c, uint32_t i)
{
    return &((const OcRel*)c->rels.data)[i];
}

static bool oc_rel_in_text(const Oc* c, uint32_t i)
{
    return oc_is_text(c, oc_rel_of(c, i)->section);
}

static OcPatch oc_fault_rel_symbol(const Oc* c, uint32_t i)
{
    return oc_patch(oc_rela_at(c, i) + 12u, c->o.sym_count, 4u);
}

// The only relocation of an undefined symbol of the type TYPE names another one instead.
static OcPatch oc_only_relocation(const Oc* c, uint32_t i, uint32_t type)
{
    const OcRel* const rels = (const OcRel*)c->rels.data;
    const Elf64_Sym* const syms = c->o.syms;
    const uint32_t sym = rels[i].sym;
    uint32_t times = 0u;
    uint32_t other = 0u;
    for (uint32_t k = 0u; k < c->rels.count; k += 1u)
    {
        times += rels[k].sym == sym ? 1u : 0u;
    }
    for (uint32_t k = 1u; k < c->o.sym_count && other == 0u; k += 1u)
    {
        other = k != sym && syms[k].st_shndx == SHN_UNDEF && ELF64_ST_TYPE(syms[k].st_info) == type ? k : 0u;
    }
    const bool here = times == 1u && other != 0u && syms[sym].st_shndx == SHN_UNDEF && ELF64_ST_TYPE(syms[sym].st_info) == type;
    return here ? oc_patch(oc_rela_at(c, i) + 12u, other, 4u) : oc_no_patch();
}

static OcPatch oc_fault_object_open(const Oc* c, uint32_t i)
{
    return oc_only_relocation(c, i, STT_OBJECT);
}

static OcPatch oc_fault_function_open(const Oc* c, uint32_t i)
{
    return oc_only_relocation(c, i, STT_NOTYPE);
}

static OcPatch oc_fault_rel_type(const Oc* c, uint32_t i)
{
    return oc_patch(oc_rela_at(c, i) + 8u, 200u, 4u);
}

static OcPatch oc_fault_rel_outside(const Oc* c, uint32_t i)
{
    return oc_patch(oc_rela_at(c, i), c->o.sections[oc_rel_of(c, i)->section].sh_size - 2u, 8u);
}

static OcPatch oc_fault_rel_tls(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    const Elf64_Sym* const s = &c->o.syms[r->sym];
    return s->st_shndx != SHN_UNDEF && !oc_rel_kind(r->type).tls ? oc_patch(oc_rela_at(c, i) + 8u, R_X86_64_TPOFF32, 4u) : oc_no_patch();
}

static OcPatch oc_fault_rel_overlap(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    return i != 0u && r[-1].section == r->section ? oc_patch(oc_rela_at(c, i), r[-1].offset + 2u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_field_before(const Oc* c, uint32_t i)
{
    return oc_rel_in_text(c, i) ? oc_patch(oc_rela_at(c, i), oc_rel_of(c, i)->offset - 1u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_field_after(const Oc* c, uint32_t i)
{
    return oc_rel_in_text(c, i) ? oc_patch(oc_rela_at(c, i), oc_rel_of(c, i)->offset + 1u, 8u) : oc_no_patch();
}

static OcPatch oc_fault_field_kind(const Oc* c, uint32_t i)
{
    const uint32_t type = oc_rel_of(c, i)->type;
    return oc_rel_in_text(c, i) && (type == R_X86_64_PC32 || type == R_X86_64_PLT32) ? oc_patch(oc_rela_at(c, i) + 8u, R_X86_64_32S, 4u) : oc_no_patch();
}

static OcPatch oc_fault_field_width(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    const bool room = i + 1u < c->rels.count && (r[1].section != r->section || r[1].offset >= r->offset + 8u);
    return oc_rel_in_text(c, i) && r->type == R_X86_64_PC32 && room ? oc_patch(oc_rela_at(c, i) + 8u, R_X86_64_PC64, 4u) : oc_no_patch();
}

static OcPatch oc_fault_call_addend(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    return oc_rel_in_text(c, i) && r->type == R_X86_64_PLT32 ? oc_patch(oc_rela_at(c, i) + 16u, (uint64_t)(r->addend + 1), 8u) : oc_no_patch();
}

static OcPatch oc_fault_label(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    uint64_t addr = 0u;
    const bool code = !oc_rel_in_text(c, i) && r->section != c->eh_section && oc_rel_text(c, r, 0u, &addr);
    const uint32_t at = code ? oc_insn_at(c, addr) : UINT32_MAX;
    return at != UINT32_MAX && oc_insns(c)[at].size > 1u ? oc_patch(oc_rela_at(c, i) + 16u, (uint64_t)(r->addend + 1), 8u) : oc_no_patch();
}

// --- Branches ---

// The end of the instruction IN is the end of a 4-byte distance, which N is added to.
static OcPatch oc_patch_distance(const Oc* c, const WfObjInsn* in, int64_t n)
{
    int32_t distance;
    const uint64_t at = oc_text_at(c, in->addr + in->size - 4u);
    memcpy(&distance, c->o.file + at, sizeof(distance));
    return oc_patch(at, (uint64_t)(distance + n), 4u);
}

static bool oc_resolved(const WfObjInsn* in, bool call)
{
    return in->rel_count == 0u && in->operands[0] != '*' && in->size >= 5u && oc_is_branch(in) && call == (in->mnemonic[0] == 'c');
}

static OcPatch oc_fault_jump_inside(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    const uint32_t to = oc_resolved(in, false) ? oc_insn_at(c, strtoull(in->operands, NULL, 16)) : UINT32_MAX;
    return to != UINT32_MAX && oc_insns(c)[to].size > 1u ? oc_patch_distance(c, in, 1) : oc_no_patch();
}

// Into the middle of another function, at an instruction.
static OcPatch oc_fault_jump_away(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    const WfObjFunc* const f = oc_func_at(c, in->addr);
    const WfObjFunc* const funcs = (const WfObjFunc*)c->o.funcs.data;
    const WfObjFunc* const other = f == funcs ? &funcs[1] : funcs;
    const uint64_t to = c->o.funcs.count > 1u ? oc_insns(c)[other->insn_first + 1u].addr : 0u;
    return to != 0u && oc_resolved(in, false) ? oc_patch_distance(c, in, (int64_t)(to - strtoull(in->operands, NULL, 16))) : oc_no_patch();
}

static OcPatch oc_fault_call_inside(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    return oc_resolved(in, true) ? oc_patch_distance(c, in, 2) : oc_no_patch();
}

static OcPatch oc_fault_table(const Oc* c, uint32_t i)
{
    const WfObjTable* const t = &((const WfObjTable*)c->o.tables.data)[i];
    const uint32_t e = t->entries / 2u;
    const uint32_t to = oc_insn_at(c, wf_obj_table_target(&c->o, t, e));
    int32_t distance;
    const uint64_t at = oc_text_at(c, t->start + (uint64_t)e * 4u);
    memcpy(&distance, c->o.file + at, sizeof(distance));
    return oc_insns(c)[to].size > 1u ? oc_patch(at, (uint64_t)(distance + 1), 4u) : oc_no_patch();
}

// --- The flow ---

static OcPatch oc_fault_fall_through(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    const WfObjFunc* const f = oc_func_at(c, in->addr);
    return in->size == 1u && in->mnemonic[0] == 'r' && in->addr + 1u == f->end ? oc_patch(oc_text_at(c, in->addr), 0x90u, 1u) : oc_no_patch();
}

// `add rsp, N` after a call takes back 16 bytes more.
static OcPatch oc_fault_join(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    OcOperand ops[BUSTER_OC_OPERANDS];
    const bool pops = strcmp(oc_func_at(c, in->addr)->name, "oc_join") == 0 && strcmp(in->mnemonic, "addq") == 0 && oc_operands(in, ops) == 2u && ops[0].kind == 'i' &&
                      ops[1].kind == 'r' && ops[1].reg == BUSTER_OC_RSP && in->size == 4u;
    return pops ? oc_patch(oc_text_at(c, in->addr + 3u), (uint64_t)(ops[0].value + 16), 1u) : oc_no_patch();
}

static OcPatch oc_fault_leave(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    return strcmp(in->mnemonic, "leave") == 0 ? oc_patch(oc_text_at(c, in->addr), 0x5Du, 1u) : oc_no_patch(); // pop rbp
}

static bool oc_calls(const Oc* c, const WfObjFunc* f)
{
    bool calls = false;
    for (uint32_t k = f->insn_first; k < f->insn_end; k += 1u)
    {
        calls = calls || strncmp(oc_insns(c)[k].mnemonic, "call", 4u) == 0;
    }
    return calls;
}

// Whether IN is the prologue's `sub rsp, SIZE` of a function that calls others.
static bool oc_is_frame(const Oc* c, const WfObjInsn* in, int64_t* size)
{
    const WfObjFunc* const f = oc_func_at(c, in->addr);
    OcOperand ops[BUSTER_OC_OPERANDS];
    const bool frame = strcmp(in->mnemonic, "subq") == 0 && oc_operands(in, ops) == 2u && ops[0].kind == 'i' && ops[1].kind == 'r' && ops[1].reg == BUSTER_OC_RSP;
    bool first = true;
    for (uint32_t k = f->insn_first; k < f->insn_end && frame; k += 1u)
    {
        const WfObjInsn* const other = &oc_insns(c)[k];
        first = first && (other >= in || strcmp(other->mnemonic, "subq") != 0);
    }
    *size = frame ? ops[0].value : 0;
    return frame && first && oc_calls(c, f);
}

static OcPatch oc_fault_alignment(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    int64_t size = 0;
    // Larger, since a smaller one would leave locals below the stack pointer, which is another rule's.
    const uint32_t width = in->size > 4u ? 4u : 1u;
    const bool fits = oc_is_frame(c, in, &size) && (width == 4u || size + 8 < 128);
    return fits ? oc_patch(oc_text_at(c, in->addr + in->size - width), (uint64_t)(size + 8), width) : oc_no_patch();
}

static OcPatch oc_fault_frame(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    int64_t size = 0;
    const uint32_t width = in->size > 4u ? 4u : 1u;
    const bool named = strcmp(oc_func_at(c, in->addr)->name, "oc_frame") == 0;
    return named && oc_is_frame(c, in, &size) ? oc_patch(oc_text_at(c, in->addr + in->size - width), (uint64_t)(size & 15), width) : oc_no_patch();
}

// Whether IN is a move of 8 bytes between a register and [rbp + a displacement of one byte], its last byte.
static bool oc_is_slot_move(const WfObjInsn* in, bool store, OcOperand* reg, int64_t* at)
{
    OcOperand ops[BUSTER_OC_OPERANDS];
    const bool two = strcmp(in->mnemonic, "movq") == 0 && oc_operands(in, ops) == 2u;
    const OcOperand* const m = &ops[store ? 1u : 0u];
    const OcOperand* const r = &ops[store ? 0u : 1u];
    const bool move = two && r->kind == 'r' && m->kind == 'm' && m->base == BUSTER_OC_RBP && m->index == BUSTER_OC_NONE && in->size == 4u && m->value < 0;
    *reg = move ? *r : (OcOperand){ 0 };
    *at = move ? m->value : 0;
    return move;
}

static OcPatch oc_fault_return_address(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    OcOperand reg;
    int64_t at = 0;
    return oc_is_slot_move(in, true, &reg, &at) ? oc_patch(oc_text_at(c, in->addr + 3u), 8u, 1u) : oc_no_patch();
}

static OcPatch oc_fault_restore(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    OcOperand reg;
    int64_t at = 0;
    const bool restores = oc_is_slot_move(in, false, &reg, &at) && reg.reg == BUSTER_OC_RBX && at == -8;
    // The next slot is in every frame, which is a multiple of 16 bytes.
    return restores ? oc_patch(oc_text_at(c, in->addr + 3u), 0xF0u, 1u) : oc_no_patch();
}

// `push rbx` pushes rax, so what is restored at the end is not the caller's.
static OcPatch oc_fault_save(const Oc* c, uint32_t i)
{
    const WfObjInsn* const in = &oc_insns(c)[i];
    return wf_obj_is(in, "pushq", "%rbx") ? oc_patch(oc_text_at(c, in->addr + in->size - 1u), 0x50u, 1u) : oc_no_patch();
}

// --- .eh_frame ---

static const uint8_t* oc_eh_bytes(const Oc* c, uint32_t i)
{
    return c->o.file + c->o.sections[c->eh_section].sh_offset + i;
}

// The CFI bytes that every ordinary function has: def_cfa_offset 16; offset rbp, 2; advance 3; def_cfa_register rbp.
static bool oc_is_eh_prologue(const Oc* c, uint32_t i)
{
    static const uint8_t bytes[7] = { 0x0Eu, 0x10u, 0x86u, 0x02u, 0x43u, 0x0Du, 0x06u };
    return i + 32u < c->o.sections[c->eh_section].sh_size && memcmp(oc_eh_bytes(c, i), bytes, sizeof(bytes)) == 0;
}

// Whether the prologue's bytes are there in the entry of a function with calls, where its rows are compared.
static bool oc_is_eh_caller(const Oc* c, uint32_t i)
{
    // The start's field is ten bytes before.
    const OcRel* const r = i >= 10u && oc_is_eh_prologue(c, i) ? oc_eh_rel(c, i - 10u) : NULL;
    uint64_t start = 0u;
    const WfObjFunc* const f = r != NULL && oc_rel_text(c, r, 0u, &start) ? oc_func_at(c, start) : NULL;
    return f != NULL && oc_calls(c, f);
}

static OcPatch oc_fault_cover_range(const Oc* c, uint32_t i)
{
    // Six bytes after the range, which is followed by a zero byte and an advance.
    uint32_t range = 0u;
    const bool here = i >= 6u && oc_is_eh_prologue(c, i);
    memcpy(&range, oc_eh_bytes(c, here ? i - 6u : 0u), sizeof(range));
    return here ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i - 6u)), range - 1u, 4u) : oc_no_patch();
}

static OcPatch oc_fault_cover_start(const Oc* c, uint32_t i)
{
    const OcRel* const r = oc_rel_of(c, i);
    const bool second = r->section == c->eh_section && i != 0u && r[-1].section == r->section;
    return second ? oc_patch(oc_rela_at(c, i) + 16u, (uint64_t)r[-1].addend, 8u) : oc_no_patch();
}

static OcPatch oc_fault_row_cfa(const Oc* c, uint32_t i)
{
    return oc_is_eh_caller(c, i) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i + 1u)), 0x18u, 1u) : oc_no_patch();
}

static OcPatch oc_fault_row_saved(const Oc* c, uint32_t i)
{
    // An advance over the pushes, then offset rbx, 3.
    const bool here = oc_is_eh_caller(c, i) && oc_eh_bytes(c, i)[8] == 0x83u && oc_eh_bytes(c, i)[9] == 0x03u;
    return here ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i + 9u)), 0x09u, 1u) : oc_no_patch();
}

static bool oc_eh_match(const Oc* c, uint32_t i, const uint8_t* pat, uint32_t len)
{
    return i + len <= c->o.sections[c->eh_section].sh_size && memcmp(oc_eh_bytes(c, i), pat, len) == 0;
}

// Replaces `DW_CFA_restore rbp; DW_CFA_nop` at ret (where rbp already holds entry rbp) with `DW_CFA_undefined rbp`,
// proving the checker distinguishes undefined (0x07) from same_value (0x08).
static OcPatch oc_fault_row_undefined(const Oc* c, uint32_t i)
{
    static const uint8_t pat[5] = { 0x0Cu, 0x07u, 0x08u, 0xC6u, 0x00u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i + 3u)), 0x0607u, 2u) : oc_no_patch();
}

// Drops `DW_CFA_def_cfa rsp, 8; DW_CFA_restore rbp` at ret so CFA stays stale after leave.
static OcPatch oc_fault_row_ret_cfa(const Oc* c, uint32_t i)
{
    static const uint8_t pat[4] = { 0x0Cu, 0x07u, 0x08u, 0xC6u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0u, 4u) : oc_no_patch();
}

// Drops only `DW_CFA_restore rbp` at ret while keeping `DW_CFA_def_cfa rsp, 8`, leaving rbp's slot strictly below rsp.
static OcPatch oc_fault_row_ret_below_rsp(const Oc* c, uint32_t i)
{
    static const uint8_t pat[4] = { 0x0Cu, 0x07u, 0x08u, 0xC6u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i + 3u)), 0u, 1u) : oc_no_patch();
}

// Drops `DW_CFA_restore_state` after ret (realigned stub or mid-function ret in -O2) so the following code sees the ret row.
static OcPatch oc_fault_row_restore_state(const Oc* c, uint32_t i)
{
    static const uint8_t pat[2] = { 0x41u, 0x0Bu };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i + 1u)), 0u, 1u) : oc_no_patch();
}

// Drops `DW_CFA_def_cfa rbp, 16` after `mov rbp, [rbp]` in a realigned epilogue.
static OcPatch oc_fault_row_realign_epilogue(const Oc* c, uint32_t i)
{
    static const uint8_t pat[3] = { 0x0Cu, 0x06u, 0x10u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0u, 3u) : oc_no_patch();
}

// Drops `DW_CFA_def_cfa_expression [breg6 0; deref; plus_uconst 16]` on a realigned body or stub tail jump.
static OcPatch oc_fault_row_realign_expr(const Oc* c, uint32_t i)
{
    static const uint8_t pat[7] = { 0x0Fu, 0x05u, 0x76u, 0x00u, 0x06u, 0x23u, 0x10u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0u, 7u) : oc_no_patch();
}

// Drops `DW_CFA_expression rbx, [breg7 0]` around an -O0 rbx borrow (cpuid / cmpxchg16b).
static OcPatch oc_fault_row_borrow_expr(const Oc* c, uint32_t i)
{
    static const uint8_t pat[5] = { 0x10u, 0x03u, 0x02u, 0x77u, 0x00u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0u, 5u) : oc_no_patch();
}

// Drops `DW_CFA_register rbx, r9` around an -O2 rbx borrow (cpuid / cmpxchg16b).
static OcPatch oc_fault_row_borrow_reg(const Oc* c, uint32_t i)
{
    static const uint8_t pat[3] = { 0x09u, 0x03u, 0x09u };
    return oc_eh_match(c, i, pat, sizeof(pat)) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0u, 3u) : oc_no_patch();
}

// Shifts prologue `DW_CFA_advance_loc 2` to 3 (one byte late over `mov rbp, rsp`).
static OcPatch oc_fault_row_shift_one(const Oc* c, uint32_t i)
{
    const bool here = i >= 1u && oc_is_eh_prologue(c, i) && oc_eh_bytes(c, i - 1u)[0] == 0x42u;
    return here ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i - 1u)), 0x43u, 1u) : oc_no_patch();
}

// Replaces `DW_CFA_def_cfa_offset` with an invalid CFI opcode (0x3F): must fail unwind-row, never fallback.
static OcPatch oc_fault_row_unreadable(const Oc* c, uint32_t i)
{
    return oc_is_eh_prologue(c, i) ? oc_patch(oc_file_at(c, oc_eh_bytes(c, i)), 0x3Fu, 1u) : oc_no_patch();
}

static const OcFault oc_fault_list[] = {
    { OC_RULE_FILE, OC_RULE_NONE, "the header names a section that doesn't exist", 'f', oc_fault_header },
    { OC_RULE_SECTION, OC_RULE_NONE, ".text grows over the next section", 'S', oc_fault_section_size },
    { OC_RULE_SECTION, OC_RULE_NONE, "an alignment of 24", 'S', oc_fault_section_align },
    { OC_RULE_SECTION, OC_RULE_NONE, "relocations with another symbol table", 'S', oc_fault_section_link },
    { OC_RULE_SECTION, OC_RULE_NONE, "an executable stack", 'S', oc_fault_stack_note },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "a function longer than .text", 's', oc_fault_symbol_size },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "a function in a section that doesn't exist", 's', oc_fault_symbol_section },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "two global symbols with one name", 's', oc_fault_symbol_twice },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "a local symbol among the global ones", 's', oc_fault_symbol_local },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "an undefined object that no relocation names", 'r', oc_fault_object_open },
    { OC_RULE_SYMBOL, OC_RULE_NONE, "an undefined function that no relocation names", 'r', oc_fault_function_open },
    { OC_RULE_RELOCATION, OC_RULE_NONE, "a relocation to a symbol that doesn't exist", 'r', oc_fault_rel_symbol },
    { OC_RULE_RELOCATION, OC_RULE_NONE, "a relocation of an unknown type", 'r', oc_fault_rel_type },
    { OC_RULE_RELOCATION, OC_RULE_NONE, "a relocation over its section's end", 'r', oc_fault_rel_outside },
    { OC_RULE_RELOCATION, OC_RULE_NONE, "a thread-local relocation to a common symbol", 'r', oc_fault_rel_tls },
    { OC_RULE_RELOCATION, OC_RULE_NONE, "two relocations that overlap", 'r', oc_fault_rel_overlap },
    { OC_RULE_DECODE, OC_RULE_NONE, "a byte that starts no instruction", 'i', oc_fault_decode },
    { OC_RULE_DECODE, OC_RULE_NONE, "a prefix bit that does nothing", 'i', oc_fault_marked },
    { OC_RULE_FUNCTION, OC_RULE_NONE, "a function starts a byte late", 's', oc_fault_function_start },
    { OC_RULE_FUNCTION, OC_RULE_NONE, "a function ends a byte early", 's', oc_fault_function_end },
    { OC_RULE_RELOC_FIELD, OC_RULE_DECODE, "a relocation a byte early", 'r', oc_fault_field_before },
    { OC_RULE_RELOC_FIELD, OC_RULE_DECODE, "a relocation a byte late", 'r', oc_fault_field_after },
    { OC_RULE_RELOC_FIELD, OC_RULE_NONE, "an absolute relocation of a distance", 'r', oc_fault_field_kind },
    { OC_RULE_RELOC_FIELD, OC_RULE_DECODE, "an 8-byte relocation of a 4-byte field", 'r', oc_fault_field_width },
    { OC_RULE_RELOC_TARGET, OC_RULE_NONE, "a call one byte into another object's function", 'r', oc_fault_call_addend },
    { OC_RULE_RELOC_TARGET, OC_RULE_NONE, "a label's or function's address one byte on", 'r', oc_fault_label },
    { OC_RULE_BRANCH_TARGET, OC_RULE_NONE, "a jump into an instruction", 'i', oc_fault_jump_inside },
    { OC_RULE_BRANCH_TARGET, OC_RULE_NONE, "a jump into another function", 'i', oc_fault_jump_away },
    { OC_RULE_BRANCH_TARGET, OC_RULE_NONE, "a call past a function's first instruction", 'i', oc_fault_call_inside },
    { OC_RULE_JUMP_TABLE, OC_RULE_NONE, "a jump table's entry one byte on", 't', oc_fault_table },
    { OC_RULE_FALL_THROUGH, OC_RULE_NONE, "a function without its last return", 'i', oc_fault_fall_through },
    { OC_RULE_STACK_JOIN, OC_RULE_NONE, "a call takes 16 bytes too many back", 'i', oc_fault_join },
    { OC_RULE_STACK_RETURN, OC_RULE_NONE, "a return with the frame still there", 'i', oc_fault_leave },
    { OC_RULE_CALL_ALIGNMENT, OC_RULE_NONE, "a frame 8 bytes larger", 'i', oc_fault_alignment },
    { OC_RULE_FRAME_BOUNDS, OC_RULE_NONE, "a frame that its locals don't fit", 'i', oc_fault_frame },
    { OC_RULE_RETURN_ADDRESS, OC_RULE_NONE, "a store over the return address", 'i', oc_fault_return_address },
    { OC_RULE_CALLEE_SAVED, OC_RULE_NONE, "rbx restored from another slot", 'i', oc_fault_restore },
    { OC_RULE_CALLEE_SAVED, OC_RULE_UNWIND_ROW, "another register saved in rbx's slot", 'i', oc_fault_save },
    { OC_RULE_UNWIND_COVER, OC_RULE_NONE, "an unwinding entry a byte short", 'e', oc_fault_cover_range },
    { OC_RULE_UNWIND_COVER, OC_RULE_NONE, "two unwinding entries for one function", 'r', oc_fault_cover_start },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "a row with the caller's frame 8 bytes off", 'e', oc_fault_row_cfa },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "a row with rbx in another slot", 'e', oc_fault_row_saved },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "DW_CFA_undefined for a live callee-saved register", 'e', oc_fault_row_undefined },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "a dropped ret transition leaving CFA stale after leave", 'e', oc_fault_row_ret_cfa },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "missing DW_CFA_restore at ret leaving rbp below rsp", 'e', oc_fault_row_ret_below_rsp },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "missing DW_CFA_restore_state after ret (stub or mid-function ret)", 'e', oc_fault_row_restore_state },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "stale realigned CFA after mov rbp, [rbp] in epilogue", 'e', oc_fault_row_realign_epilogue },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "dropped DW_CFA_def_cfa_expression on realigned body or stub", 'e', oc_fault_row_realign_expr },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "dropped DW_CFA_expression on -O0 rbx borrow", 'e', oc_fault_row_borrow_expr },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "dropped DW_CFA_register on -O2 rbx borrow", 'e', oc_fault_row_borrow_reg },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "prologue CFI advance shifted one byte late", 'e', oc_fault_row_shift_one },
    { OC_RULE_UNWIND_ROW, OC_RULE_NONE, "unreadable CFI opcode (must fail, not fallback)", 'e', oc_fault_row_unreadable },
};
#define BUSTER_OC_FAULTS (sizeof(oc_fault_list) / sizeof(oc_fault_list[0]))

// How many places of its kind the object has. Place I of kind 'i' is an instruction, which must be in a function.
static uint32_t oc_places(const Oc* c, char over)
{
    return over == 'f'   ? 1u
           : over == 's' ? c->o.sym_count
           : over == 'S' ? c->o.section_count
           : over == 'r' ? c->rels.count
           : over == 'i' ? c->o.insns.count
           : over == 't' ? c->o.tables.count
           : c->eh_section != 0u ? (uint32_t)c->o.sections[c->eh_section].sh_size
                                 : 0u;
}

static bool oc_is_place(const Oc* c, char over, uint32_t i)
{
    const uint64_t addr = over == 'i' ? oc_insns(c)[i].addr : 0u;
    return over != 'i' || (oc_func_at(c, addr) != NULL && oc_insn_at(c, addr) == i);
}

// Checks N changed objects, the I-th with the fault WHICH[I] at AT[I] of its file, and frees them. Returns how many their
// rule did not reject.
static uint32_t oc_faults_judge(Oc* const* cs, const uint32_t* which, const uint64_t* at, uint32_t n, const char* path, const char* objdump)
{
    uint32_t missed = 0u;
    oc_decode(cs, n, objdump);
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const OcFault* const fault = &oc_fault_list[which[i]];
        oc_end(cs[i]);
        const enum OcRule rule = cs[i]->rule;
        if (rule == OC_RULE_NONE || (rule != fault->rule && rule != fault->also))
        {
            printf("%s: MISSED %s (%s), seeded at 0x%llx of the file: %s %s\n", path, oc_rule_names[fault->rule], fault->what, (unsigned long long)at[i],
                   rule == OC_RULE_NONE ? "accepted" : oc_rule_names[rule], cs[i]->record.detail);
            missed += 1u;
        }
        oc_free(cs[i]);
    }
    return missed;
}

// Seeds every fault in the good object GOOD, at up to BUSTER_OC_SITES places each. Counts the places in SITES, by fault.
// Returns how many were not rejected by their rule.
static uint32_t oc_faults_of(const Oc* good, const char* path, const char* objdump, uint32_t* sites)
{
    static Oc bad[BUSTER_OC_BATCH];
    Oc* cs[BUSTER_OC_BATCH];
    uint32_t which[BUSTER_OC_BATCH];
    uint64_t at[BUSTER_OC_BATCH];
    uint32_t missed = 0u;
    uint32_t n = 0u;
    for (uint32_t k = 0u; k < BUSTER_OC_FAULTS; k += 1u)
    {
        const OcFault* const fault = &oc_fault_list[k];
        const uint32_t places = oc_places(good, fault->over);
        uint32_t tried = 0u;
        for (uint32_t i = fault->over == 's' || fault->over == 'S' ? 1u : 0u; i < places && tried < BUSTER_OC_SITES; i += 1u)
        {
            const OcPatch p = oc_is_place(good, fault->over, i) ? fault->make(good, i) : oc_no_patch();
            uint8_t* const file = p.count != 0u ? (uint8_t*)malloc(good->o.file_bytes + 1u) : NULL;
            if (file != NULL)
            {
                memcpy(file, good->o.file, good->o.file_bytes);
                memcpy(file + p.at, p.bytes, p.count);
                cs[n] = &bad[n];
                at[n] = p.at;
                which[n] = k;
                oc_begin(cs[n], file, good->o.file_bytes);
                n += 1u;
                tried += 1u;
            }
            if (n == BUSTER_OC_BATCH)
            {
                missed += oc_faults_judge(cs, which, at, n, path, objdump);
                n = 0u;
            }
        }
        sites[k] += tried;
    }
    return missed + oc_faults_judge(cs, which, at, n, path, objdump);
}

// Copies GOOD's ELF bytes with a relocated .eh_frame at EOF where [EH_OFF, EH_OFF + DEL_LEN) inside its owning FDE
// is replaced by INS[0..INS_LEN), padding the FDE to a 4-byte boundary and adjusting later FDE cie_ptrs and .rela.eh_frame
// r_offsets. Returns a malloc'd ELF image (with *OUT_BYTES set) or NULL if EH_OFF is not inside an FDE.
static uint8_t* oc_eh_splice(const Oc* good, uint32_t eh_off, uint32_t del_len, const uint8_t* ins, uint32_t ins_len, uint64_t* out_bytes)
{
    uint8_t* result = NULL;
    const Elf64_Shdr* const eh_sh = good->eh_section != 0u ? &good->o.sections[good->eh_section] : NULL;
    const uint32_t eh_size = eh_sh != NULL ? (uint32_t)eh_sh->sh_size : 0u;
    const uint8_t* const eh_src = eh_sh != NULL ? good->o.file + eh_sh->sh_offset : NULL;
    uint32_t fde_start = UINT32_MAX;
    uint32_t fde_end = 0u;
    for (uint32_t pos = 0u; eh_src != NULL && pos + 8u <= eh_size && fde_start == UINT32_MAX;)
    {
        uint32_t len = 0u;
        uint32_t cie = 0u;
        memcpy(&len, eh_src + pos, 4u);
        memcpy(&cie, eh_src + pos + 4u, 4u);
        const uint32_t end = len != 0u && len <= eh_size - pos - 4u ? pos + 4u + len : eh_size;
        if (len != 0u && cie != 0u && eh_off >= pos + 8u && eh_off + del_len <= end)
        {
            fde_start = pos;
            fde_end = end;
        }
        pos = len != 0u ? end : eh_size;
    }
    if (fde_start != UINT32_MAX)
    {
        const uint32_t old_body = fde_end - fde_start - 4u;
        const uint32_t raw_body = old_body - del_len + ins_len;
        const uint32_t new_body = (raw_body + 3u) & ~3u;
        const int64_t delta = (int64_t)new_body - (int64_t)old_body;
        const uint32_t new_eh_size = (uint32_t)((int64_t)eh_size + delta);
        const uint64_t new_eh_off = (good->o.file_bytes + 7u) & ~UINT64_C(7);
        const uint64_t total = new_eh_off + new_eh_size;
        uint8_t* const img = (uint8_t*)calloc(1u, total + 1u);
        if (img != NULL)
        {
            memcpy(img, good->o.file, good->o.file_bytes);
            uint8_t* const dst = img + new_eh_off;
            memcpy(dst, eh_src, eh_off);
            if (ins_len != 0u)
            {
                memcpy(dst + eh_off, ins, ins_len);
            }
            const uint32_t tail_in_fde = fde_end - (eh_off + del_len);
            memcpy(dst + eh_off + ins_len, eh_src + eh_off + del_len, tail_in_fde);
            memcpy(dst + fde_start, &new_body, 4u);
            const uint32_t new_fde_end = fde_start + 4u + new_body;
            memcpy(dst + new_fde_end, eh_src + fde_end, eh_size - fde_end);
            for (uint32_t pos = new_fde_end; pos + 8u <= new_eh_size;)
            {
                uint32_t len = 0u;
                uint32_t cie = 0u;
                memcpy(&len, dst + pos, 4u);
                memcpy(&cie, dst + pos + 4u, 4u);
                if (len != 0u && cie != 0u)
                {
                    cie = (uint32_t)((int64_t)cie + delta);
                    memcpy(dst + pos + 4u, &cie, 4u);
                }
                pos = len != 0u && len <= new_eh_size - pos - 4u ? pos + 4u + len : new_eh_size;
            }
            const Elf64_Ehdr* const ehdr = (const Elf64_Ehdr*)(const void*)img;
            Elf64_Shdr* const shdrs = (Elf64_Shdr*)(void*)(img + ehdr->e_shoff);
            shdrs[good->eh_section].sh_offset = new_eh_off;
            shdrs[good->eh_section].sh_size = new_eh_size;
            for (uint32_t s = 1u; s < good->o.section_count; s += 1u)
            {
                if (shdrs[s].sh_type == SHT_RELA && shdrs[s].sh_info == good->eh_section)
                {
                    for (uint64_t k = 0u; k + sizeof(Elf64_Rela) <= shdrs[s].sh_size; k += sizeof(Elf64_Rela))
                    {
                        Elf64_Rela rela;
                        memcpy(&rela, img + shdrs[s].sh_offset + k, sizeof(rela));
                        if (rela.r_offset >= fde_end)
                        {
                            rela.r_offset = (uint64_t)((int64_t)rela.r_offset + delta);
                            memcpy(img + shdrs[s].sh_offset + k, &rela, sizeof(rela));
                        }
                    }
                }
            }
            *out_bytes = total;
            result = img;
        }
    }
    return result;
}

typedef struct OcExprCase OcExprCase;
struct OcExprCase
{
    const char* what;
    uint32_t rel_off;
    uint32_t del_len;
    uint32_t ins_len;
    uint8_t ins[12];
    enum OcRule want_rule;
    bool allow_epilogue_below;
};

// Verifies DWARF expression stack-slot lifetime enforcement (DW_CFA_val_expression, DW_CFA_expression intermediate
// DW_OP_deref and final address, DW_CFA_def_cfa_expression, with and without the clang-O0 epilogue waiver) plus positive
// controls for a valid live-slot expression and a valid realigned-CFA DW_OP_deref. Returns missed/failed count.
static uint32_t oc_expr_lifetime_checks(const Oc* good, const char* path, const char* objdump, uint32_t* controls, uint32_t* realign_controls, uint32_t* faults_checked)
{
    static const uint8_t realign_pat[7] = { 0x0Fu, 0x05u, 0x76u, 0x00u, 0x06u, 0x23u, 0x10u };
    static const uint8_t ret_pat[4] = { 0x0Cu, 0x07u, 0x08u, 0xC6u };
    static const OcExprCase cases[] = {
        {
            .what = "live-slot DW_CFA_val_expression control ([rsp+0] for rip at ret)",
            .rel_off = 4u,
            .del_len = 0u,
            .ins_len = 6u,
            .ins = { 0x16u, 0x10u, 0x03u, 0x77u, 0x00u, 0x06u },
            .want_rule = OC_RULE_NONE,
            .allow_epilogue_below = false,
        },
        {
            .what = "DW_CFA_val_expression reading dead saved slot below rsp ([rsp-8])",
            .rel_off = 3u,
            .del_len = 1u,
            .ins_len = 6u,
            .ins = { 0x16u, 0x06u, 0x03u, 0x77u, 0x78u, 0x06u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = false,
        },
        {
            .what = "DW_CFA_val_expression below rsp still rejected under clang-O0 waiver",
            .rel_off = 3u,
            .del_len = 1u,
            .ins_len = 6u,
            .ins = { 0x16u, 0x06u, 0x03u, 0x77u, 0x78u, 0x06u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = true,
        },
        {
            .what = "DW_CFA_expression with intermediate DW_OP_deref below rsp and live final address",
            .rel_off = 4u,
            .del_len = 0u,
            .ins_len = 9u,
            .ins = { 0x10u, 0x10u, 0x06u, 0x77u, 0x78u, 0x06u, 0x13u, 0x77u, 0x00u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = false,
        },
        {
            .what = "DW_CFA_expression intermediate DW_OP_deref below rsp rejected under clang-O0 waiver",
            .rel_off = 4u,
            .del_len = 0u,
            .ins_len = 9u,
            .ins = { 0x10u, 0x10u, 0x06u, 0x77u, 0x78u, 0x06u, 0x13u, 0x77u, 0x00u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = true,
        },
        {
            .what = "DW_CFA_expression final address below rsp rejected under clang-O0 waiver",
            .rel_off = 3u,
            .del_len = 1u,
            .ins_len = 5u,
            .ins = { 0x10u, 0x06u, 0x02u, 0x77u, 0x78u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = true,
        },
        {
            .what = "DW_CFA_def_cfa_expression with DW_OP_deref below rsp",
            .rel_off = 0u,
            .del_len = 3u,
            .ins_len = 8u,
            .ins = { 0x0Fu, 0x06u, 0x77u, 0x78u, 0x06u, 0x13u, 0x77u, 0x08u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = false,
        },
        {
            .what = "DW_CFA_def_cfa_expression below rsp still rejected under clang-O0 waiver",
            .rel_off = 0u,
            .del_len = 3u,
            .ins_len = 8u,
            .ins = { 0x0Fu, 0x06u, 0x77u, 0x78u, 0x06u, 0x13u, 0x77u, 0x08u },
            .want_rule = OC_RULE_UNWIND_ROW,
            .allow_epilogue_below = true,
        },
    };
    const uint32_t eh_size = good->eh_section != 0u ? (uint32_t)good->o.sections[good->eh_section].sh_size : 0u;
    uint32_t ret_off = UINT32_MAX;
    bool has_realign = false;
    for (uint32_t i = 0u; i < eh_size; i += 1u)
    {
        has_realign = has_realign || oc_eh_match(good, i, realign_pat, sizeof(realign_pat));
        ret_off = ret_off == UINT32_MAX && oc_eh_match(good, i, ret_pat, sizeof(ret_pat)) ? i : ret_off;
    }
    *realign_controls += has_realign ? 1u : 0u;
    uint32_t missed = 0u;
    if (ret_off != UINT32_MAX)
    {
        static Oc items[8];
        Oc* cs[8];
        const uint32_t n = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
        uint32_t built = 0u;
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            uint64_t bytes = 0u;
            uint8_t* const img = oc_eh_splice(good, ret_off + cases[k].rel_off, cases[k].del_len, cases[k].ins, cases[k].ins_len, &bytes);
            if (img != NULL)
            {
                cs[built] = &items[built];
                oc_begin(cs[built], img, bytes);
                cs[built]->allow_epilogue_below_rsp = cases[k].allow_epilogue_below;
                built += 1u;
            }
            else
            {
                printf("%s: FAILED to splice %s\n", path, cases[k].what);
                missed += 1u;
            }
        }
        if (built == n)
        {
            oc_decode(cs, built, objdump);
            for (uint32_t k = 0u; k < built; k += 1u)
            {
                oc_end(cs[k]);
                const bool detail_ok = cases[k].want_rule == OC_RULE_NONE || strstr(cs[k]->record.detail, "below the stack pointer") != NULL;
                const bool pass = cs[k]->rule == cases[k].want_rule && detail_ok && (cases[k].want_rule != OC_RULE_NONE || cs[k]->record.reason_count == 0u);
                if (!pass)
                {
                    printf("%s: MISSED expression-lifetime check (%s): got %s %s\n", path, cases[k].what,
                           cs[k]->rule == OC_RULE_NONE ? "accepted" : oc_rule_names[cs[k]->rule], cs[k]->record.detail);
                    missed += 1u;
                }
                *controls += cases[k].want_rule == OC_RULE_NONE ? 1u : 0u;
                *faults_checked += cases[k].want_rule != OC_RULE_NONE ? 1u : 0u;
                oc_free(cs[k]);
            }
        }
        else
        {
            for (uint32_t k = 0u; k < built; k += 1u)
            {
                oc_free(cs[k]);
            }
        }
    }
    return missed;
}

static int oc_faults(char** paths, uint32_t count, const char* objdump)
{
    uint32_t sites[BUSTER_OC_FAULTS] = { 0 };
    uint32_t missed = 0u;
    uint32_t total = 0u;
    uint32_t expr_controls = 0u;
    uint32_t realign_controls = 0u;
    uint32_t expr_faults = 0u;
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        static Oc good;
        Oc* const one[1] = { &good };
        uint64_t bytes = 0u;
        uint8_t* const file = wf_corpus_read_file(paths[i], &bytes);
        oc_begin(&good, file, bytes);
        oc_decode(one, 1u, objdump);
        oc_end(&good);
        if (oc_ok(&good) && good.record.reason_count == 0u)
        {
            missed += oc_faults_of(&good, paths[i], objdump, sites);
            missed += oc_expr_lifetime_checks(&good, paths[i], objdump, &expr_controls, &realign_controls, &expr_faults);
        }
        else
        {
            printf("%s: the object must pass before faults are seeded: %s %s\n", paths[i], good.record.rule, good.record.detail);
            ok = false;
        }
        oc_free(&good);
    }
    bool ruled[OC_RULE_COUNT] = { true };
    for (uint32_t k = 0u; k < BUSTER_OC_FAULTS; k += 1u)
    {
        total += sites[k];
        ruled[oc_fault_list[k].rule] = true;
        if (sites[k] == 0u)
        {
            printf("MISSED %s (%s): none of the objects has a place for it\n", oc_rule_names[oc_fault_list[k].rule], oc_fault_list[k].what);
            ok = false;
        }
    }
    for (uint32_t r = 0u; r < OC_RULE_COUNT; r += 1u)
    {
        if (!ruled[r])
        {
            printf("MISSED %s: no fault is seeded for it\n", oc_rule_names[r]);
            ok = false;
        }
    }
    if (expr_controls == 0u || realign_controls == 0u || expr_faults == 0u)
    {
        printf("MISSED expression-lifetime regressions/controls: expr_controls=%u realign_controls=%u expr_faults=%u\n", expr_controls, realign_controls, expr_faults);
        ok = false;
    }
    ok = ok && missed == 0u;
    printf("wf_objcheck --faults: %u faults of %u rules, seeded at %u places (+%u expr-lifetime faults, %u live/realigned controls), %u missed: %s\n",
           (uint32_t)BUSTER_OC_FAULTS, (uint32_t)OC_RULE_COUNT - 1u, total, expr_faults, expr_controls + realign_controls, missed, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
