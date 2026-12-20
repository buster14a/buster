// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path provisional SSA IR core (#5520, #5523 Opt-2.1):
//   - Persistent generation-stamped mmap arena (O(1) reset, zero per-fn memset/THP churn).
//   - Iterative Tarjan SCC acyclic fast-path detector + independent leaf detector.
//   - Iterative Cooper-Harvey-Kennedy dominators + iterative O(1) Euler tour.
//   - Sound 2-tier iterative SSA builder (#4337 dominance-frontier fix across irreducible CFGs).
//   - Neutral canonical binary dump/load (WFIRBIN1 + hardware CRC32C) for B1 -> B2 handoff.
// Zero recursion, single return per function, zero goto, zero extra glibc calls.
#pragma once

#include <immintrin.h>
#include <stdio.h>
#include <string.h>
#ifndef MAP_ANONYMOUS
#include <sys/mman.h>
#endif
#include <buster/compiler/c_wavefront_opt_ir.h>

#if defined(BUSTER_WF_OPT_TEST_METRICS) && BUSTER_WF_OPT_TEST_METRICS
typedef struct WfOptWorkMetrics WfOptWorkMetrics;
struct WfOptWorkMetrics
{
    uint64_t cfg_edges_walked;
    uint64_t dom_fixpoint_iters;
    uint64_t dom_pred_scans;
    uint64_t dom_intersect_steps;
    uint64_t df_walk_steps;
    uint64_t df_edges_emitted;
    uint64_t idf_worklist_pops;
    uint64_t idf_df_edges_scanned;
    uint64_t phi_count;
    uint64_t phi_args_total;
    uint64_t rename_blocks;
    uint64_t rename_phi_fills;
    uint64_t tarjan_steps;
    uint64_t verify_insts_checked;
    uint64_t verify_edges_checked;
    uint64_t verify_phi_args_checked;
    uint64_t ssa_scratch_peak_bytes;
    uint64_t verify_scratch_peak_bytes;
};
static WfOptWorkMetrics wf_opt_test_metrics;
static inline void wf_opt_metric_max_u64(uint64_t* dst, uint64_t val)
{
    if (val > *dst)
    {
        *dst = val;
    }
}
#define BUSTER_WF_OPT_METRIC_ADD(field, delta) (wf_opt_test_metrics.field += (uint64_t)(delta))
#define BUSTER_WF_OPT_METRIC_MAX(field, val) wf_opt_metric_max_u64(&wf_opt_test_metrics.field, (uint64_t)(val))
#else
#define BUSTER_WF_OPT_METRIC_ADD(field, delta) ((void)0)
#define BUSTER_WF_OPT_METRIC_MAX(field, val) ((void)0)
#endif

// ---------------------------------------------------------------------------
// 1. Persistent Generation-Stamped Arena
// ---------------------------------------------------------------------------

static bool wf_opt_ir_arena_init(WfOptIrArena* arena, size_t cap_bytes)
{
    bool ok = false;
    memset(arena, 0, sizeof(*arena));
    size_t sz = cap_bytes;
    if (sz < (size_t)65536u)
    {
        sz = (size_t)65536u;
    }
    sz = (sz + (size_t)4095u) & ~(size_t)4095u;
    void* const p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p != MAP_FAILED && p != NULL)
    {
        arena->base = (uint8_t*)p;
        arena->used = 0u;
        arena->cap = sz;
        arena->generation = 1u;
        arena->owned = true;
        ok = true;
    }
    return ok;
}

static void wf_opt_ir_arena_reset(WfOptIrArena* arena)
{
    arena->used = 0u;
    arena->generation += 1u;
    if (arena->generation == 0u)
    {
        arena->generation = 1u;
    }
}

static void wf_opt_ir_arena_destroy(WfOptIrArena* arena)
{
    if (arena->owned && arena->base != NULL && arena->cap != 0u)
    {
        (void)munmap(arena->base, arena->cap);
    }
    memset(arena, 0, sizeof(*arena));
}

static void* wf_opt_ir_arena_alloc(WfOptIrArena* arena, size_t bytes, size_t align)
{
    void* out = NULL;
    const size_t a = align < 8u ? 8u : align;
    const size_t off = (arena->used + (a - 1u)) & ~(a - 1u);
    if (arena->base != NULL && bytes <= arena->cap && off <= arena->cap - bytes)
    {
        out = arena->base + off;
        arena->used = off + bytes;
    }
    return out;
}

static void* wf_opt_ir_arena_zalloc(WfOptIrArena* arena, size_t bytes, size_t align)
{
    void* const p = wf_opt_ir_arena_alloc(arena, bytes, align);
    if (p != NULL && bytes != 0u)
    {
        memset(p, 0, bytes);
    }
    return p;
}

// ---------------------------------------------------------------------------
// 2. Type, Opcode & Flag Metadata Tables
// ---------------------------------------------------------------------------

static const char* const wf_ir_type_names[WF_IR_TY_COUNT] = {
    "void", "i1", "i8", "i16", "i32", "i64", "i128", "ptr",
    "f32", "f64", "f80", "v128", "v256", "v512",
    "k8", "k16", "k32", "k64", "agg",
};

static const char* const wf_ir_op_names[WF_IR_OP_COUNT] = {
    "invalid", "nop", "param", "iconst", "fconst", "symaddr", "blockaddr", "alloca", "undef",
    "phi2", "phi",
    "add", "sub", "mul", "sdiv", "udiv", "srem", "urem",
    "and", "or", "xor", "shl", "lshr", "ashr", "neg", "not",
    "i128.make", "i128.lo", "i128.hi",
    "fadd", "fsub", "fmul", "fdiv", "fneg", "fma",
    "icmp", "fcmp", "select",
    "trunc", "zext", "sext", "fptrunc", "fpext",
    "sitofp", "uitofp", "fptosi", "fptoui", "ptrtoint", "inttoptr", "bitcast",
    "ptradd", "load", "store", "memcpy", "memmove", "memset", "agg.load", "agg.store",
    "atomic.load", "atomic.store", "atomic.rmw", "atomic.cas", "fence",
    "load.aligned_page", "vbroadcast", "vextract", "vinsert",
    "call", "call.ind", "call.helper", "inline_asm",
    "va_start", "va_arg", "va_copy", "va_end",
    "br", "cond_br", "br_table", "indirect_br", "ret", "unreachable",
    "ssa.read",
};

static const char* const wf_ir_icmp_names[WF_IR_ICMP_COUNT] = {
    "eq", "ne", "slt", "sle", "sgt", "sge", "ult", "ule", "ugt", "uge",
};

static const char* const wf_ir_fcmp_names[WF_IR_FCMP_COUNT] = {
    "oeq", "one", "olt", "ole", "ogt", "oge", "ord", "uno",
    "ueq", "une", "ult", "ule", "ugt", "uge",
};

static const char* const wf_ir_rmw_names[WF_IR_RMW_COUNT] = {
    "xchg", "add", "sub", "and", "or", "xor", "nand",
};

static const char* const wf_ir_mo_names[WF_IR_MO_COUNT] = {
    "none", "relaxed", "consume", "acquire", "release", "acq_rel", "seq_cst",
};

static uint32_t wf_ir_type_bits(uint8_t ty)
{
    uint32_t bits = 0u;
    switch (ty)
    {
        case WF_IR_TY_I1: bits = 1u; break;
        case WF_IR_TY_I8:
        case WF_IR_TY_K8: bits = 8u; break;
        case WF_IR_TY_I16:
        case WF_IR_TY_K16: bits = 16u; break;
        case WF_IR_TY_I32:
        case WF_IR_TY_F32:
        case WF_IR_TY_K32: bits = 32u; break;
        case WF_IR_TY_I64:
        case WF_IR_TY_PTR:
        case WF_IR_TY_F64:
        case WF_IR_TY_K64: bits = 64u; break;
        case WF_IR_TY_F80: bits = 80u; break;
        case WF_IR_TY_I128:
        case WF_IR_TY_V128: bits = 128u; break;
        case WF_IR_TY_V256: bits = 256u; break;
        case WF_IR_TY_V512: bits = 512u; break;
        default: bits = 0u; break;
    }
    return bits;
}

static uint32_t wf_ir_type_bytes(uint8_t ty)
{
    uint32_t bytes = 0u;
    switch (ty)
    {
        case WF_IR_TY_I1:
        case WF_IR_TY_I8:
        case WF_IR_TY_K8: bytes = 1u; break;
        case WF_IR_TY_I16:
        case WF_IR_TY_K16: bytes = 2u; break;
        case WF_IR_TY_I32:
        case WF_IR_TY_F32:
        case WF_IR_TY_K32: bytes = 4u; break;
        case WF_IR_TY_I64:
        case WF_IR_TY_PTR:
        case WF_IR_TY_F64:
        case WF_IR_TY_K64: bytes = 8u; break;
        case WF_IR_TY_I128:
        case WF_IR_TY_F80:
        case WF_IR_TY_V128: bytes = 16u; break;
        case WF_IR_TY_V256: bytes = 32u; break;
        case WF_IR_TY_V512: bytes = 64u; break;
        default: bytes = 0u; break;
    }
    return bytes;
}

static bool wf_ir_type_is_int(uint8_t ty)
{
    return ty >= WF_IR_TY_I1 && ty <= WF_IR_TY_I128;
}

static bool wf_ir_type_is_fp(uint8_t ty)
{
    return ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64 || ty == WF_IR_TY_F80;
}

static bool wf_ir_type_is_vec(uint8_t ty)
{
    return ty == WF_IR_TY_V128 || ty == WF_IR_TY_V256 || ty == WF_IR_TY_V512;
}

static bool wf_ir_type_is_mask(uint8_t ty)
{
    return ty >= WF_IR_TY_K8 && ty <= WF_IR_TY_K64;
}

static bool wf_ir_op_is_terminator(uint8_t op)
{
    return op >= WF_IR_OP_BR && op <= WF_IR_OP_UNREACHABLE;
}

static bool wf_ir_op_is_phi(uint8_t op)
{
    return op == WF_IR_OP_PHI2 || op == WF_IR_OP_PHI;
}

static bool wf_ir_inst_is_nonleaf_call(const WfOptInst* inst)
{
    bool nonleaf = false;
    if (inst->op == WF_IR_OP_CALL || inst->op == WF_IR_OP_CALL_IND ||
        inst->op == WF_IR_OP_CALL_HELPER || inst->op == WF_IR_OP_INLINE_ASM)
    {
        nonleaf = true;
    }
    else if ((inst->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u)
    {
        nonleaf = true;
    }
    else if (inst->ty == WF_IR_TY_I128 &&
             (inst->op == WF_IR_OP_SDIV || inst->op == WF_IR_OP_UDIV ||
              inst->op == WF_IR_OP_SREM || inst->op == WF_IR_OP_UREM))
    {
        // 128-bit division/remainder lowers to __divti3/__udivti3/__modti3/__umodti3 runtime calls on x86-64.
        nonleaf = true;
    }
    return nonleaf;
}

// ---------------------------------------------------------------------------
// 3. Module Management Helpers
// ---------------------------------------------------------------------------

static bool wf_opt_mod_init(WfOptModule* mod, size_t arena_bytes)
{
    bool ok = false;
    memset(mod, 0, sizeof(*mod));
    if (wf_opt_ir_arena_init(&mod->arena, arena_bytes))
    {
        mod->sym_cap = 2048u;
        mod->param_cap = 8192u;
        mod->str_cap = 65536u;
        mod->data_cap = 65536u;
        mod->reloc_cap = 2048u;
        mod->func_cap = 1024u;
        mod->syms = (WfOptSymbol*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
        mod->param_tys = (uint8_t*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->param_cap, 64u);
        mod->param_agg_sizes = (uint32_t*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->param_cap * sizeof(uint32_t), 64u);
        mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
        mod->data_pool = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->data_cap, 64u);
        mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
        mod->funcs = (WfOptFunc*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->func_cap * sizeof(WfOptFunc), 64u);
        if (mod->syms != NULL && mod->param_tys != NULL && mod->param_agg_sizes != NULL &&
            mod->str_pool != NULL && mod->data_pool != NULL && mod->relocs != NULL && mod->funcs != NULL)
        {
            ok = true;
        }
        else
        {
            wf_opt_ir_arena_destroy(&mod->arena);
        }
    }
    return ok;
}

static bool wf_opt_mod_reset(WfOptModule* mod)
{
    bool ok = false;
    const WfOptIrArena saved_arena = mod->arena;
    memset(mod, 0, sizeof(*mod));
    mod->arena = saved_arena;
    wf_opt_ir_arena_reset(&mod->arena);
    mod->sym_cap = 2048u;
    mod->param_cap = 8192u;
    mod->str_cap = 65536u;
    mod->data_cap = 65536u;
    mod->reloc_cap = 2048u;
    mod->func_cap = 1024u;
    mod->syms = (WfOptSymbol*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
    mod->param_tys = (uint8_t*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->param_cap, 64u);
    mod->param_agg_sizes = (uint32_t*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->param_cap * sizeof(uint32_t), 64u);
    mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
    mod->data_pool = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->data_cap, 64u);
    mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
    mod->funcs = (WfOptFunc*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)mod->func_cap * sizeof(WfOptFunc), 64u);
    if (mod->syms != NULL && mod->param_tys != NULL && mod->param_agg_sizes != NULL &&
        mod->str_pool != NULL && mod->data_pool != NULL && mod->relocs != NULL && mod->funcs != NULL)
    {
        ok = true;
    }
    return ok;
}

static void wf_opt_mod_destroy(WfOptModule* mod)
{
    wf_opt_ir_arena_destroy(&mod->arena);
    memset(mod, 0, sizeof(*mod));
}

static const char* wf_opt_mod_sym_name(const WfOptModule* mod, uint32_t sym_id)
{
    const char* out = "";
    if (sym_id < mod->sym_count)
    {
        out = mod->str_pool + mod->syms[sym_id].name_off;
    }
    return out;
}

static uint32_t wf_opt_mod_find_sym(const WfOptModule* mod, const char* name, uint32_t name_len)
{
    uint32_t found = BUSTER_WF_IR_SYM_NONE;
    for (uint32_t i = 0u; i < mod->sym_count; i += 1u)
    {
        const WfOptSymbol* const s = &mod->syms[i];
        if (s->name_len == name_len && memcmp(mod->str_pool + s->name_off, name, name_len) == 0)
        {
            found = i;
            break;
        }
    }
    return found;
}

static uint32_t wf_opt_mod_intern_str(WfOptModule* mod, const char* s, uint32_t len)
{
    uint32_t off = UINT32_MAX;
    if (mod->str_used + len + 1u <= mod->str_cap)
    {
        off = mod->str_used;
        if (len != 0u)
        {
            memcpy(mod->str_pool + off, s, len);
        }
        mod->str_pool[off + len] = '\0';
        mod->str_used += len + 1u;
    }
    return off;
}

static uint32_t wf_opt_mod_add_sym(WfOptModule* mod, const char* name, uint8_t kind, uint8_t ret_ty)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    const uint32_t len = (uint32_t)strlen(name);
    const uint32_t existing = wf_opt_mod_find_sym(mod, name, len);
    if (existing != BUSTER_WF_IR_SYM_NONE)
    {
        sym_id = existing;
    }
    else if (mod->sym_count < mod->sym_cap)
    {
        const uint32_t noff = wf_opt_mod_intern_str(mod, name, len);
        if (noff != UINT32_MAX)
        {
            sym_id = mod->sym_count;
            mod->sym_count += 1u;
            WfOptSymbol* const s = &mod->syms[sym_id];
            memset(s, 0, sizeof(*s));
            s->name_off = noff;
            s->name_len = len;
            s->kind = kind;
            s->ret_ty = ret_ty;
            s->func_idx = UINT32_MAX;
            s->align = 1u;
        }
    }
    return sym_id;
}

static uint32_t wf_opt_mod_add_global(WfOptModule* mod, const char* name, uint8_t kind, uint32_t align,
                                      const uint8_t* init_bytes, uint32_t size_bytes)
{
    uint32_t sym_id = wf_opt_mod_add_sym(mod, name, kind, WF_IR_TY_PTR);
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        WfOptSymbol* const s = &mod->syms[sym_id];
        s->kind = kind;
        s->align = align == 0u ? 1u : align;
        s->data_size = size_bytes;
        if (init_bytes != NULL && size_bytes != 0u)
        {
            if (mod->data_used + size_bytes <= mod->data_cap)
            {
                s->data_off = mod->data_used;
                memcpy(mod->data_pool + s->data_off, init_bytes, size_bytes);
                mod->data_used += size_bytes;
            }
            else
            {
                sym_id = BUSTER_WF_IR_SYM_NONE;
            }
        }
        else
        {
            s->data_off = UINT32_MAX;
        }
    }
    return sym_id;
}

static bool wf_opt_mod_add_global_reloc(WfOptModule* mod, uint32_t global_sym, uint32_t byte_off,
                                        uint32_t target_sym, int64_t addend)
{
    bool ok = false;
    if (global_sym < mod->sym_count && mod->reloc_count < mod->reloc_cap)
    {
        WfOptSymbol* const g = &mod->syms[global_sym];
        if (g->reloc_count == 0u)
        {
            g->reloc_off = mod->reloc_count;
        }
        if (g->reloc_off + g->reloc_count == mod->reloc_count)
        {
            WfOptGlobalReloc* const r = &mod->relocs[mod->reloc_count];
            r->byte_off = byte_off;
            r->target_sym = target_sym;
            r->addend = addend;
            mod->reloc_count += 1u;
            g->reloc_count += 1u;
            ok = true;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. CFG Edge Enumeration, Edge-Ordinal Assignment & Fast-Path Analysis
// ---------------------------------------------------------------------------

// Enumerate outgoing target BBs of a block's terminator into out_targets (returns edge count).
static uint32_t wf_opt_term_succ_count(const WfOptFunc* fn, uint32_t bb_idx)
{
    uint32_t n = 0u;
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    if (bb->inst_count != 0u && bb->inst_off + bb->inst_count <= fn->inst_count)
    {
        const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
        const WfOptInst* const term = &fn->insts[ti];
        const WfOptInstAux* const taux = &fn->aux[ti];
        if (term->op == WF_IR_OP_BR)
        {
            n = 1u;
        }
        else if (term->op == WF_IR_OP_COND_BR)
        {
            n = 2u;
        }
        else if (term->op == WF_IR_OP_BR_TABLE)
        {
            n = 1u + wf_ir_aux_hi(taux->imm_u64);
        }
        else if (term->op == WF_IR_OP_INDIRECT_BR)
        {
            n = wf_ir_aux_hi(taux->imm_u64);
        }
    }
    return n;
}

static uint32_t wf_opt_term_succ_at(const WfOptFunc* fn, uint32_t bb_idx, uint32_t slot, uint32_t* out_edge_ord)
{
    uint32_t target = BUSTER_WF_IR_BB_NONE;
    uint32_t ord = UINT32_MAX;
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
    const WfOptInst* const term = &fn->insts[ti];
    const WfOptInstAux* const taux = &fn->aux[ti];
    if (term->op == WF_IR_OP_BR && slot == 0u)
    {
        target = wf_ir_aux_lo(taux->imm_u64);
        ord = wf_ir_aux_hi(taux->imm_u64);
    }
    else if (term->op == WF_IR_OP_COND_BR && slot < 2u)
    {
        target = slot == 0u ? term->op1 : term->op2;
        ord = slot == 0u ? wf_ir_aux_lo(taux->imm_u64) : wf_ir_aux_hi(taux->imm_u64);
    }
    else if (term->op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot == 0u)
        {
            target = term->op1;
            ord = term->op2;
        }
        else if (slot - 1u < cnt && off + (slot - 1u) < fn->switch_case_count)
        {
            target = fn->switch_cases[off + (slot - 1u)].target_bb;
            ord = fn->switch_cases[off + (slot - 1u)].edge_ord;
        }
    }
    else if (term->op == WF_IR_OP_INDIRECT_BR)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot < cnt && off + slot < fn->ind_target_count)
        {
            target = fn->ind_targets[off + slot].target_bb;
            ord = fn->ind_targets[off + slot].edge_ord;
        }
    }
    if (out_edge_ord != NULL)
    {
        *out_edge_ord = ord;
    }
    return target;
}

static void wf_opt_term_set_edge_ord(WfOptFunc* fn, uint32_t bb_idx, uint32_t slot, uint32_t ord)
{
    const WfOptBlock* const bb = &fn->blocks[bb_idx];
    const uint32_t ti = bb->inst_off + bb->inst_count - 1u;
    WfOptInst* const term = &fn->insts[ti];
    WfOptInstAux* const taux = &fn->aux[ti];
    if (term->op == WF_IR_OP_BR && slot == 0u)
    {
        taux->imm_u64 = wf_ir_aux_pack(wf_ir_aux_lo(taux->imm_u64), ord);
    }
    else if (term->op == WF_IR_OP_COND_BR && slot < 2u)
    {
        if (slot == 0u)
        {
            taux->imm_u64 = wf_ir_aux_pack(ord, wf_ir_aux_hi(taux->imm_u64));
        }
        else
        {
            taux->imm_u64 = wf_ir_aux_pack(wf_ir_aux_lo(taux->imm_u64), ord);
        }
    }
    else if (term->op == WF_IR_OP_BR_TABLE)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot == 0u)
        {
            term->op2 = ord;
        }
        else if (slot - 1u < cnt && off + (slot - 1u) < fn->switch_case_count)
        {
            fn->switch_cases[off + (slot - 1u)].edge_ord = ord;
        }
    }
    else if (term->op == WF_IR_OP_INDIRECT_BR)
    {
        const uint32_t off = wf_ir_aux_lo(taux->imm_u64);
        const uint32_t cnt = wf_ir_aux_hi(taux->imm_u64);
        if (slot < cnt && off + slot < fn->ind_target_count)
        {
            fn->ind_targets[off + slot].edge_ord = ord;
        }
    }
}

// Rebuilds preds[], succs[] and assigns compact CFG edge ordinals (#4409) in O(V + E).
static bool wf_opt_func_rebuild_cfg(WfOptIrArena* arena, WfOptFunc* fn)
{
    bool ok = true;
    const uint32_t nb = fn->block_count;
    uint32_t total_edges = 0u;
    for (uint32_t b = 0u; b < nb; b += 1u)
    {
        fn->blocks[b].pred_count = 0u;
        fn->blocks[b].succ_count = wf_opt_term_succ_count(fn, b);
        total_edges += fn->blocks[b].succ_count;
    }
    for (uint32_t b = 0u; b < nb && ok; b += 1u)
    {
        const uint32_t ns = fn->blocks[b].succ_count;
        for (uint32_t s = 0u; s < ns; s += 1u)
        {
            BUSTER_WF_OPT_METRIC_ADD(cfg_edges_walked, 1u);
            const uint32_t dst = wf_opt_term_succ_at(fn, b, s, NULL);
            if (dst >= nb)
            {
                ok = false;
                break;
            }
            fn->blocks[dst].pred_count += 1u;
        }
    }
    if (ok)
    {
        const uint32_t alloc_e = total_edges == 0u ? 1u : total_edges;
        fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_e * sizeof(uint32_t), 64u);
        fn->succs = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_e * sizeof(uint32_t), 64u);
        if (fn->preds == NULL || fn->succs == NULL)
        {
            ok = false;
        }
        else
        {
            fn->pred_count = total_edges;
            fn->pred_cap = alloc_e;
            fn->succ_count = total_edges;
            fn->succ_cap = alloc_e;
            uint32_t poff = 0u;
            uint32_t soff = 0u;
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                fn->blocks[b].pred_off = poff;
                poff += fn->blocks[b].pred_count;
                fn->blocks[b].pred_count = 0u;
                fn->blocks[b].succ_off = soff;
                soff += fn->blocks[b].succ_count;
            }
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const uint32_t ns = fn->blocks[b].succ_count;
                for (uint32_t s = 0u; s < ns; s += 1u)
                {
                    BUSTER_WF_OPT_METRIC_ADD(cfg_edges_walked, 1u);
                    const uint32_t dst = wf_opt_term_succ_at(fn, b, s, NULL);
                    const uint32_t ord = fn->blocks[dst].pred_count;
                    fn->blocks[dst].pred_count = ord + 1u;
                    fn->preds[fn->blocks[dst].pred_off + ord] = b;
                    fn->succs[fn->blocks[b].succ_off + s] = dst;
                    wf_opt_term_set_edge_ord(fn, b, s, ord);
                }
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 5. Iterative Tarjan SCC Acyclic Analysis + Separate Leaf Analysis (#5523)
// ---------------------------------------------------------------------------

typedef struct WfOptTarjanFrame WfOptTarjanFrame;
struct WfOptTarjanFrame
{
    uint32_t bb;
    uint32_t succ_idx;
};

typedef struct WfOptCfgAnalysis WfOptCfgAnalysis;
struct WfOptCfgAnalysis
{
    uint32_t cycle_scc_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;
    bool has_indirect_br;
    bool has_addr_taken_bb;
};

// Strictly iterative Tarjan SCC over ALL blocks (zero recursion, O(V + E)).
static bool wf_opt_analyze_cfg_into(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptCfgAnalysis* out,
                                    uint8_t* out_bb_in_cycle, uint8_t* out_bb_irreducible)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    const uint32_t nb = fn->block_count;
    const size_t saved_used = scratch->used;
    if (nb == 0u)
    {
        ok = true;
    }
    else
    {
        uint32_t* const disc = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const low = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const scc_id = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const scc_nodes = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const tarjan_stk = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint8_t* const on_stk = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u);
        WfOptTarjanFrame* const dfs =
            (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(WfOptTarjanFrame), 64u);
        if (disc != NULL && low != NULL && scc_id != NULL && scc_nodes != NULL &&
            tarjan_stk != NULL && on_stk != NULL && dfs != NULL)
        {
            for (uint32_t i = 0u; i < nb; i += 1u)
            {
                scc_id[i] = UINT32_MAX;
                if (out_bb_in_cycle != NULL)
                {
                    out_bb_in_cycle[i] = 0u;
                }
                if (out_bb_irreducible != NULL)
                {
                    out_bb_irreducible[i] = 0u;
                }
            }
            uint32_t timer = 0u;
            uint32_t t_top = 0u;
            uint32_t next_scc = 0u;
            uint32_t scc_node_used = 0u;

            // Record (start, size) of every non-trivial SCC for multi-entry irreducibility check after all scc_id[] are assigned.
            uint32_t* const cyc_off = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
            uint32_t* const cyc_len = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
            uint32_t cyc_rec_count = 0u;
            if (cyc_off != NULL && cyc_len != NULL)
            {
                for (uint32_t root = 0u; root < nb; root += 1u)
                {
                    if (disc[root] != 0u)
                    {
                        continue;
                    }
                    uint32_t d_top = 0u;
                    timer += 1u;
                    disc[root] = timer;
                    low[root] = timer;
                    tarjan_stk[t_top++] = root;
                    on_stk[root] = 1u;
                    dfs[d_top].bb = root;
                    dfs[d_top].succ_idx = 0u;
                    d_top += 1u;

                    while (d_top != 0u)
                    {
                        WfOptTarjanFrame* const fr = &dfs[d_top - 1u];
                        const uint32_t u = fr->bb;
                        const uint32_t ns = fn->blocks[u].succ_count;
                        if (fr->succ_idx < ns)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(tarjan_steps, 1u);
                            const uint32_t v = fn->succs[fn->blocks[u].succ_off + fr->succ_idx];
                            fr->succ_idx += 1u;
                            if (v < nb)
                            {
                                if (disc[v] == 0u)
                                {
                                    timer += 1u;
                                    disc[v] = timer;
                                    low[v] = timer;
                                    tarjan_stk[t_top++] = v;
                                    on_stk[v] = 1u;
                                    dfs[d_top].bb = v;
                                    dfs[d_top].succ_idx = 0u;
                                    d_top += 1u;
                                }
                                else if (on_stk[v] != 0u && disc[v] < low[u])
                                {
                                    low[u] = disc[v];
                                }
                            }
                        }
                        else
                        {
                            d_top -= 1u;
                            if (d_top != 0u)
                            {
                                const uint32_t parent = dfs[d_top - 1u].bb;
                                if (low[u] < low[parent])
                                {
                                    low[parent] = low[u];
                                }
                            }
                            if (low[u] == disc[u])
                            {
                                const uint32_t cid = next_scc;
                                next_scc += 1u;
                                const uint32_t start = scc_node_used;
                                uint32_t w = UINT32_MAX;
                                while (t_top != 0u && w != u)
                                {
                                    BUSTER_WF_OPT_METRIC_ADD(tarjan_steps, 1u);
                                    w = tarjan_stk[--t_top];
                                    on_stk[w] = 0u;
                                    scc_id[w] = cid;
                                    scc_nodes[scc_node_used++] = w;
                                }
                                const uint32_t cnt = scc_node_used - start;
                                bool is_cycle = cnt > 1u;
                                if (!is_cycle && cnt == 1u)
                                {
                                    // Explicit self-loop detection (u -> u).
                                    const uint32_t s_off = fn->blocks[u].succ_off;
                                    const uint32_t s_cnt = fn->blocks[u].succ_count;
                                    for (uint32_t s = 0u; s < s_cnt; s += 1u)
                                    {
                                        BUSTER_WF_OPT_METRIC_ADD(tarjan_steps, 1u);
                                        if (fn->succs[s_off + s] == u)
                                        {
                                            is_cycle = true;
                                            break;
                                        }
                                    }
                                }
                                if (is_cycle)
                                {
                                    out->cycle_scc_count += 1u;
                                    cyc_off[cyc_rec_count] = start;
                                    cyc_len[cyc_rec_count] = cnt;
                                    cyc_rec_count += 1u;
                                    if (out_bb_in_cycle != NULL)
                                    {
                                        for (uint32_t k = 0u; k < cnt; k += 1u)
                                        {
                                            out_bb_in_cycle[scc_nodes[start + k]] = 1u;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Multi-entry irreducibility detection on every non-trivial SCC.
                for (uint32_t c = 0u; c < cyc_rec_count; c += 1u)
                {
                    const uint32_t start = cyc_off[c];
                    const uint32_t cnt = cyc_len[c];
                    if (cnt <= 1u)
                    {
                        continue;
                    }
                    const uint32_t cid = scc_id[scc_nodes[start]];
                    uint32_t entry_count = 0u;
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        const uint32_t b = scc_nodes[start + k];
                        bool is_entry = (b == 0u);
                        const uint32_t po = fn->blocks[b].pred_off;
                        const uint32_t pc = fn->blocks[b].pred_count;
                        for (uint32_t p = 0u; !is_entry && p < pc; p += 1u)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(tarjan_steps, 1u);
                            const uint32_t pred = fn->preds[po + p];
                            if (pred < nb && scc_id[pred] != cid)
                            {
                                is_entry = true;
                            }
                        }
                        if (is_entry)
                        {
                            entry_count += 1u;
                        }
                    }
                    if (entry_count >= 2u)
                    {
                        out->irreducible_scc_count += 1u;
                        if (out_bb_irreducible != NULL)
                        {
                            for (uint32_t k = 0u; k < cnt; k += 1u)
                            {
                                out_bb_irreducible[scc_nodes[start + k]] = 1u;
                            }
                        }
                    }
                }

                // Independent flat scan for leaf check, computed goto, and address-taken blocks.
                for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
                {
                    const WfOptInst* const inst = &fn->insts[i];
                    if (wf_ir_inst_is_nonleaf_call(inst))
                    {
                        out->call_site_count += 1u;
                    }
                    if (inst->op == WF_IR_OP_INDIRECT_BR)
                    {
                        out->has_indirect_br = true;
                    }
                    if (inst->op == WF_IR_OP_BLOCKADDR)
                    {
                        out->has_addr_taken_bb = true;
                    }
                }
                ok = true;
            }
        }
    }
    scratch->used = saved_used;
    return ok;
}

static bool wf_opt_analyze_cfg_fastpath(WfOptIrArena* scratch, WfOptFunc* fn)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    uint8_t* const in_cyc = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    uint8_t* const irred = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    WfOptCfgAnalysis info;
    if ((nb == 0u || (in_cyc != NULL && irred != NULL)) &&
        wf_opt_analyze_cfg_into(scratch, fn, &info, in_cyc, irred))
    {
        fn->loop_count = info.cycle_scc_count;
        fn->irreducible_scc_count = info.irreducible_scc_count;
        fn->call_site_count = info.call_site_count;
        fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                       BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
        if (info.cycle_scc_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
        }
        if (info.call_site_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_LEAF;
        }
        if (info.irreducible_scc_count != 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
        }
        if (info.has_indirect_br)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
        }
        if (info.has_addr_taken_bb)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
        }
        for (uint32_t b = 0u; b < nb; b += 1u)
        {
            fn->blocks[b].flags &= ~(BUSTER_WF_BB_IN_CYCLE | BUSTER_WF_BB_IRREDUCIBLE);
            if (in_cyc[b] != 0u)
            {
                fn->blocks[b].flags |= BUSTER_WF_BB_IN_CYCLE;
                fn->blocks[b].loop_depth = 1u;
            }
            else
            {
                fn->blocks[b].loop_depth = 0u;
            }
            if (irred[b] != 0u)
            {
                fn->blocks[b].flags |= BUSTER_WF_BB_IRREDUCIBLE;
            }
        }
        for (uint32_t i = 0u; i < fn->inst_count; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_BLOCKADDR)
            {
                const uint32_t tbb = wf_ir_aux_lo(fn->aux[i].imm_u64);
                if (tbb < nb)
                {
                    fn->blocks[tbb].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                }
            }
        }
        ok = true;
    }
    scratch->used = saved_used;
    return ok;
}

// ---------------------------------------------------------------------------
// 6. Iterative Cooper-Harvey-Kennedy Dominators + O(1) Iterative Euler Tour
// ---------------------------------------------------------------------------

typedef struct WfOptDomTree WfOptDomTree;
struct WfOptDomTree
{
    uint32_t nb;
    uint32_t rpo_count;
    uint32_t* rpo_order; // rpo_idx -> bb
    uint32_t* rpo_num;   // bb -> rpo_idx (UINT32_MAX if unreachable)
    uint32_t* idom;      // bb -> idom bb (bb 0 -> 0, unreachable -> UINT32_MAX)
    uint32_t* dom_head;  // bb -> first child in dom tree
    uint32_t* dom_next;  // bb -> next sibling in dom tree
    uint32_t* tin;       // O(1) dominance Euler tour entry (0 if unreachable)
    uint32_t* tout;      // O(1) dominance Euler tour exit
};

static inline bool wf_opt_dom_dominates(const WfOptDomTree* dt, uint32_t a, uint32_t b)
{
    return a < dt->nb && b < dt->nb && dt->tin[a] != 0u && dt->tin[a] <= dt->tin[b] && dt->tout[b] <= dt->tout[a];
}

static uint32_t wf_opt_chk_intersect(const uint32_t* idom, const uint32_t* rpo_num, uint32_t b1, uint32_t b2)
{
    uint32_t f1 = b1;
    uint32_t f2 = b2;
    while (f1 != f2)
    {
        while (rpo_num[f1] > rpo_num[f2])
        {
            BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
            f1 = idom[f1];
        }
        while (rpo_num[f2] > rpo_num[f1])
        {
            BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
            f2 = idom[f2];
        }
    }
    return f1;
}

// Strictly iterative RPO + Cooper-Harvey-Kennedy idom + iterative Euler tour (zero recursion).
static bool wf_opt_compute_doms(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptDomTree* dt)
{
    bool ok = false;
    memset(dt, 0, sizeof(*dt));
    const uint32_t nb = fn->block_count;
    dt->nb = nb;
    if (nb == 0u)
    {
        ok = true;
    }
    else
    {
        dt->rpo_order = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->rpo_num = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->idom = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->dom_head = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->dom_next = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->tin = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->tout = (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        const size_t tmp_mark = scratch->used;
        uint8_t* const vis = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u);
        uint32_t* const post = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        WfOptTarjanFrame* const stk =
            (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(WfOptTarjanFrame), 64u);
        if (dt->rpo_order != NULL && dt->rpo_num != NULL && dt->idom != NULL && dt->dom_head != NULL &&
            dt->dom_next != NULL && dt->tin != NULL && dt->tout != NULL && vis != NULL && post != NULL && stk != NULL)
        {
            for (uint32_t i = 0u; i < nb; i += 1u)
            {
                dt->rpo_num[i] = UINT32_MAX;
                dt->idom[i] = UINT32_MAX;
                dt->dom_head[i] = UINT32_MAX;
                dt->dom_next[i] = UINT32_MAX;
            }
            // Iterative postorder DFS from entry block 0.
            uint32_t top = 0u;
            uint32_t post_cnt = 0u;
            vis[0] = 1u;
            stk[top].bb = 0u;
            stk[top].succ_idx = 0u;
            top += 1u;
            while (top != 0u)
            {
                WfOptTarjanFrame* const fr = &stk[top - 1u];
                const uint32_t u = fr->bb;
                if (fr->succ_idx < fn->blocks[u].succ_count)
                {
                    const uint32_t v = fn->succs[fn->blocks[u].succ_off + fr->succ_idx];
                    fr->succ_idx += 1u;
                    if (v < nb && vis[v] == 0u)
                    {
                        vis[v] = 1u;
                        stk[top].bb = v;
                        stk[top].succ_idx = 0u;
                        top += 1u;
                    }
                }
                else
                {
                    post[post_cnt++] = u;
                    top -= 1u;
                }
            }
            dt->rpo_count = post_cnt;
            for (uint32_t i = 0u; i < post_cnt; i += 1u)
            {
                const uint32_t b = post[post_cnt - 1u - i];
                dt->rpo_order[i] = b;
                dt->rpo_num[b] = i;
            }

            // Cooper-Harvey-Kennedy iterative dominator fixpoint (sound on arbitrary/irreducible CFGs).
            dt->idom[0] = 0u;
            bool changed = true;
            while (changed)
            {
                BUSTER_WF_OPT_METRIC_ADD(dom_fixpoint_iters, 1u);
                changed = false;
                for (uint32_t ri = 1u; ri < post_cnt; ri += 1u)
                {
                    const uint32_t b = dt->rpo_order[ri];
                    const uint32_t po = fn->blocks[b].pred_off;
                    const uint32_t pc = fn->blocks[b].pred_count;
                    uint32_t new_idom = UINT32_MAX;
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, 1u);
                        const uint32_t pred = fn->preds[po + p];
                        if (pred < nb && dt->idom[pred] != UINT32_MAX)
                        {
                            if (new_idom == UINT32_MAX)
                            {
                                new_idom = pred;
                            }
                            else
                            {
                                new_idom = wf_opt_chk_intersect(dt->idom, dt->rpo_num, pred, new_idom);
                            }
                        }
                    }
                    if (new_idom != UINT32_MAX && dt->idom[b] != new_idom)
                    {
                        dt->idom[b] = new_idom;
                        changed = true;
                    }
                }
            }

            // Build dominator-tree child adjacency lists (reverse RPO preserves RPO child ordering).
            for (uint32_t ri = post_cnt; ri > 1u; ri -= 1u)
            {
                const uint32_t b = dt->rpo_order[ri - 1u];
                const uint32_t p = dt->idom[b];
                if (p < nb && p != b)
                {
                    dt->dom_next[b] = dt->dom_head[p];
                    dt->dom_head[p] = b;
                }
            }

            // Iterative Euler tour of the dominator tree for O(1) dominance queries.
            uint32_t timer = 0u;
            top = 0u;
            timer += 1u;
            dt->tin[0] = timer;
            stk[top].bb = 0u;
            stk[top].succ_idx = dt->dom_head[0];
            top += 1u;
            while (top != 0u)
            {
                WfOptTarjanFrame* const fr = &stk[top - 1u];
                const uint32_t ch = fr->succ_idx;
                if (ch != UINT32_MAX)
                {
                    fr->succ_idx = dt->dom_next[ch];
                    timer += 1u;
                    dt->tin[ch] = timer;
                    stk[top].bb = ch;
                    stk[top].succ_idx = dt->dom_head[ch];
                    top += 1u;
                }
                else
                {
                    dt->tout[fr->bb] = timer;
                    top -= 1u;
                }
            }
            ok = true;
        }
        scratch->used = tmp_mark;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 7. Sound 2-Tier Iterative SSA Builder (#4337 Dominance-Frontier Fix)
// ---------------------------------------------------------------------------

static bool wf_opt_ssa_init(WfOptSsaBuilder* b, size_t scratch_bytes)
{
    bool ok = false;
    memset(b, 0, sizeof(*b));
    if (wf_opt_ir_arena_init(&b->scratch, scratch_bytes))
    {
        ok = true;
    }
    return ok;
}

static void wf_opt_ssa_destroy(WfOptSsaBuilder* b)
{
    wf_opt_ir_arena_destroy(&b->scratch);
    memset(b, 0, sizeof(*b));
}

static bool wf_opt_ssa_begin_func(WfOptSsaBuilder* b, uint32_t max_blocks, uint32_t max_insts, uint32_t max_vars)
{
    bool ok = false;
    wf_opt_ir_arena_reset(&b->scratch);
    b->var_count = 0u;
    b->draft_count = 0u;
    b->block_count = 0u;
    b->write_count = 0u;
    b->call_arg_count = 0u;
    b->switch_case_count = 0u;
    b->ind_target_count = 0u;
    b->const_pool_count = 0u;
    b->cur_bb = 0u;
    b->cur_bb_epoch = 1u;

    b->block_cap = max_blocks < 64u ? 64u : max_blocks;
    b->draft_cap = max_insts < 256u ? 256u : max_insts;
    b->var_cap = max_vars < 64u ? 64u : max_vars;
    b->write_cap = b->draft_cap;
    b->call_arg_cap = b->draft_cap;
    b->switch_case_cap = b->block_cap * 2u;
    b->ind_target_cap = b->block_cap * 2u;
    b->const_pool_cap = 256u;

    b->vars = (WfOptSsaVar*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)b->var_cap * sizeof(WfOptSsaVar), 64u);
    b->draft = (WfOptSsaDraftInst*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->draft_cap * sizeof(WfOptSsaDraftInst), 64u);
    b->bb_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_tail = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_count = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_flags = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->writes = (WfOptSsaWriteRec*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->write_cap * sizeof(WfOptSsaWriteRec), 64u);
    b->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->call_arg_cap * sizeof(uint32_t), 64u);
    b->switch_cases =
        (WfOptSwitchCase*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
    b->ind_targets =
        (WfOptIndTarget*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ind_target_cap * sizeof(WfOptIndTarget), 64u);
    b->const_pool =
        (WfOptConst128*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->const_pool_cap * sizeof(WfOptConst128), 64u);
    if (b->vars != NULL && b->draft != NULL && b->bb_head != NULL && b->bb_tail != NULL && b->bb_count != NULL &&
        b->bb_flags != NULL && b->writes != NULL && b->call_args != NULL && b->switch_cases != NULL &&
        b->ind_targets != NULL && b->const_pool != NULL)
    {
        ok = true;
    }
    return ok;
}

static uint32_t wf_opt_ssa_new_block(WfOptSsaBuilder* b)
{
    uint32_t bb = BUSTER_WF_IR_BB_NONE;
    if (b->block_count < b->block_cap)
    {
        bb = b->block_count;
        b->block_count += 1u;
        b->bb_head[bb] = UINT32_MAX;
        b->bb_tail[bb] = UINT32_MAX;
        b->bb_count[bb] = 0u;
        b->bb_flags[bb] = 0u;
    }
    return bb;
}

static void wf_opt_ssa_set_block(WfOptSsaBuilder* b, uint32_t bb)
{
    b->cur_bb = bb;
    b->cur_bb_epoch += 1u;
}

static uint32_t wf_opt_ssa_emit_in_bb(WfOptSsaBuilder* b, uint32_t bb, uint8_t op, uint8_t ty, uint16_t flags,
                                      uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64,
                                      uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (bb < b->block_count && b->draft_count < b->draft_cap)
    {
        id = b->draft_count;
        b->draft_count += 1u;
        WfOptSsaDraftInst* const d = &b->draft[id];
        d->inst.op = op;
        d->inst.ty = ty;
        d->inst.flags = flags;
        d->inst.op0 = op0;
        d->inst.op1 = op1;
        d->inst.op2 = op2;
        d->aux.imm_u64 = imm_u64;
        d->aux.alias_id = alias_id;
        d->aux.meta = meta;
        d->bb = bb;
        d->next_in_bb = UINT32_MAX;
        d->orig_id = id;
        d->ssa_var = UINT32_MAX;
        d->final_id = BUSTER_WF_IR_VAL_NONE;
        if (b->bb_head[bb] == UINT32_MAX)
        {
            b->bb_head[bb] = id;
            b->bb_tail[bb] = id;
        }
        else
        {
            b->draft[b->bb_tail[bb]].next_in_bb = id;
            b->bb_tail[bb] = id;
        }
        b->bb_count[bb] += 1u;
    }
    return id;
}

static uint32_t wf_opt_ssa_emit(WfOptSsaBuilder* b, uint8_t op, uint8_t ty, uint16_t flags,
                                uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64,
                                uint32_t alias_id, uint32_t meta)
{
    return wf_opt_ssa_emit_in_bb(b, b->cur_bb, op, ty, flags, op0, op1, op2, imm_u64, alias_id, meta);
}

// 2-tier local declaration: non-addr-taken non-volatile scalar -> Tier 1 SSA; addr-taken/volatile/agg -> Tier 2 ALLOCA.
static uint32_t wf_opt_ssa_decl_local(WfOptSsaBuilder* b, uint8_t ir_ty, bool is_addr_taken, bool is_volatile_or_atomic,
                                      uint32_t size_bytes, uint16_t align)
{
    uint32_t var_id = UINT32_MAX;
    if (b->var_count < b->var_cap && b->block_count > 0u)
    {
        const bool stack_homed = is_addr_taken || is_volatile_or_atomic || ir_ty == WF_IR_TY_AGG || ir_ty == WF_IR_TY_VOID;
        uint32_t alloca_id = BUSTER_WF_IR_VAL_NONE;
        const uint32_t sz = size_bytes != 0u ? size_bytes : wf_ir_type_bytes(ir_ty);
        const uint16_t al = align != 0u ? align : (uint16_t)(sz >= 8u ? 8u : (sz == 0u ? 1u : sz));
        bool ok = true;
        if (stack_homed)
        {
            alloca_id = wf_opt_ssa_emit_in_bb(b, 0u, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u,
                                              BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                              wf_ir_aux_pack(sz, (uint32_t)al), 0u, wf_ir_meta_pack(al, 0u));
            ok = (alloca_id != BUSTER_WF_IR_VAL_NONE);
        }
        if (ok)
        {
            var_id = b->var_count;
            b->var_count += 1u;
            WfOptSsaVar* const v = &b->vars[var_id];
            memset(v, 0, sizeof(*v));
            v->ir_ty = ir_ty;
            v->is_stack_homed = stack_homed ? 1u : 0u;
            v->align = al;
            v->size_bytes = sz;
            v->alloca_inst = alloca_id;
            v->last_def_bb = BUSTER_WF_IR_BB_NONE;
            v->last_def_val = BUSTER_WF_IR_VAL_NONE;
            v->cur_bb_val = BUSTER_WF_IR_VAL_NONE;
        }
    }
    return var_id;
}

static bool wf_opt_ssa_write_var(WfOptSsaBuilder* b, uint32_t var_id, uint32_t val_inst, uint16_t mem_flags, uint32_t alias_id)
{
    bool ok = false;
    if (var_id < b->var_count && val_inst < b->draft_count)
    {
        WfOptSsaVar* const v = &b->vars[var_id];
        if (v->is_stack_homed != 0u)
        {
            const uint32_t st = wf_opt_ssa_emit(b, WF_IR_OP_STORE, WF_IR_TY_VOID, mem_flags,
                                                v->alloca_inst, val_inst, BUSTER_WF_IR_VAL_NONE,
                                                0u, alias_id, wf_ir_meta_pack(v->align, 0u));
            ok = (st != BUSTER_WF_IR_VAL_NONE);
        }
        else if (b->write_count < b->write_cap)
        {
            // Attach SSA write marker to a lightweight NOP anchor so ordering relative to reads in the same block is exact.
            const uint32_t rec_idx = b->write_count;
            b->write_count += 1u;
            WfOptSsaWriteRec* const w = &b->writes[rec_idx];
            w->bb = b->cur_bb;
            w->var_id = var_id;
            w->val_inst = val_inst;
            w->order_idx = b->bb_count[b->cur_bb];
            // Emit a zero-cost marker draft node (stripped during finalize) so renaming sees exact intra-block def order.
            const uint32_t mk = wf_opt_ssa_emit(b, WF_IR_OP_NOP, WF_IR_TY_VOID, 0u,
                                                val_inst, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                0u, 0u, 0u);
            if (mk != BUSTER_WF_IR_VAL_NONE)
            {
                b->draft[mk].ssa_var = var_id;
                v->def_count += 1u;
                v->last_def_bb = b->cur_bb;
                v->last_def_val = val_inst;
                v->cur_bb_gen = b->cur_bb_epoch;
                v->cur_bb_val = val_inst;
                ok = true;
            }
        }
    }
    return ok;
}

static uint32_t wf_opt_ssa_read_var(WfOptSsaBuilder* b, uint32_t var_id, uint16_t mem_flags, uint32_t alias_id)
{
    uint32_t val = BUSTER_WF_IR_VAL_NONE;
    if (var_id < b->var_count)
    {
        WfOptSsaVar* const v = &b->vars[var_id];
        if (v->is_stack_homed != 0u)
        {
            val = wf_opt_ssa_emit(b, WF_IR_OP_LOAD, v->ir_ty, mem_flags,
                                  v->alloca_inst, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, alias_id, wf_ir_meta_pack(v->align, 0u));
        }
        else if (v->cur_bb_gen == b->cur_bb_epoch && v->cur_bb_val != BUSTER_WF_IR_VAL_NONE)
        {
            // Fast path: intra-block def already dominates this read -> direct SSA value!
            val = v->cur_bb_val;
        }
        else
        {
            val = wf_opt_ssa_emit(b, WF_IR_OP_SSA_READ, v->ir_ty, 0u,
                                  var_id, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            if (val != BUSTER_WF_IR_VAL_NONE)
            {
                b->draft[val].ssa_var = var_id;
            }
        }
    }
    return val;
}

// Helper: remap one operand through draft_to_final[] (which resolves SSA_READ chains in O(1)).
static uint32_t wf_opt_ssa_remap_op(const uint32_t* map, uint32_t draft_cnt, uint32_t op)
{
    uint32_t out = op;
    if (op != BUSTER_WF_IR_VAL_NONE && op < draft_cnt)
    {
        out = map[op];
    }
    return out;
}

typedef struct WfOptDomRenameFrame WfOptDomRenameFrame;
struct WfOptDomRenameFrame
{
    uint32_t bb;
    uint32_t child_bb;
    uint32_t undo_mark;
};

typedef struct WfOptUndoRec WfOptUndoRec;
struct WfOptUndoRec
{
    uint32_t var_id;
    uint32_t prev_val;
};

typedef struct WfOptDfNode WfOptDfNode;
struct WfOptDfNode
{
    uint32_t target_bb;
    uint32_t next;
};

typedef struct WfOptPhiDraft WfOptPhiDraft;
struct WfOptPhiDraft
{
    uint32_t var_id;
    uint32_t bb;
    uint32_t next_in_bb;
    uint32_t final_id;
    uint32_t args_off;
    uint32_t pred_count;
};

// Finalizes a drafted 2-tier SSA function into mod->funcs[fn_idx] with sound #4337 dominance-frontier SSA.
static bool wf_opt_ssa_finalize(WfOptSsaBuilder* b, WfOptModule* mod, uint32_t sym_id, uint8_t ret_ty,
                                uint32_t ret_agg_size, uint32_t fn_flags, const uint8_t* param_tys,
                                const uint32_t* param_agg_sizes, uint32_t param_count, uint32_t* out_fn_idx)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    const uint32_t nd = b->draft_count;
    const size_t scratch_mark = b->scratch.used;
    if (nb != 0u && mod->func_count < mod->func_cap && sym_id < mod->sym_count &&
        mod->param_used + param_count <= mod->param_cap)
    {
        const uint32_t fn_idx = mod->func_count;
        WfOptFunc* const fn = &mod->funcs[fn_idx];
        memset(fn, 0, sizeof(*fn));
        fn->sym_id = sym_id;
        fn->ret_ty = ret_ty;
        fn->ret_agg_size = ret_agg_size;
        fn->flags = fn_flags;
        fn->param_off = mod->param_used;
        fn->param_count = param_count;

        // Step 1: Build a temporary skeleton CFG in scratch so we can run CHK dominators & Dominance Frontiers.
        WfOptFunc skel;
        memset(&skel, 0, sizeof(skel));
        skel.block_count = nb;
        skel.inst_count = nb;
        skel.blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(WfOptBlock), 64u);
        skel.insts = (WfOptInst*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(WfOptInst), 64u);
        skel.aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(WfOptInstAux), 64u);
        skel.switch_cases = b->switch_cases;
        skel.switch_case_count = b->switch_case_count;
        skel.ind_targets = b->ind_targets;
        skel.ind_target_count = b->ind_target_count;

        bool skel_ok = (skel.blocks != NULL && skel.insts != NULL && skel.aux != NULL);
        for (uint32_t bb = 0u; bb < nb && skel_ok; bb += 1u)
        {
            const uint32_t tail = b->bb_tail[bb];
            if (tail == UINT32_MAX || !wf_ir_op_is_terminator(b->draft[tail].inst.op))
            {
                skel_ok = false;
                break;
            }
            skel.blocks[bb].inst_off = bb;
            skel.blocks[bb].inst_count = 1u;
            skel.insts[bb] = b->draft[tail].inst;
            skel.aux[bb] = b->draft[tail].aux;
        }

        WfOptDomTree dt;
        if (skel_ok && wf_opt_func_rebuild_cfg(&b->scratch, &skel) && wf_opt_compute_doms(&b->scratch, &skel, &dt))
    {
        // Copy assigned edge ordinals from skel back to draft terminators!
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            const uint32_t tail = b->bb_tail[bb];
            b->draft[tail].inst = skel.insts[bb];
            b->draft[tail].aux = skel.aux[bb];
        }

        // Step 2: Compute Dominance Frontiers DF[] and size tables against exact (vars x joins) & scratch budget.
        uint32_t join_blocks = 0u;
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            if (dt.rpo_num[bb] != UINT32_MAX && skel.blocks[bb].pred_count >= 2u)
            {
                join_blocks += 1u;
            }
        }
        uint32_t active_ssa_vars = 0u;
        for (uint32_t v = 0u; v < b->var_count; v += 1u)
        {
            if (b->vars[v].is_stack_homed == 0u && b->vars[v].def_count != 0u)
            {
                active_ssa_vars += 1u;
            }
        }
        uint32_t* const df_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const df_seen_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const bb_phi_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const bb_phi_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const has_phi_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const in_wl_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        uint32_t* const wl_queue = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);

        // Per-var write lists for O(defs) worklist seeding
        uint32_t* const var_wr_head =
            (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
        uint32_t* const var_wr_next =
            (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->write_count + 1u) * sizeof(uint32_t), 64u);

        // Allocate df_nodes at the arena tail so Step 2 can reclaim its unused reservation immediately.
        const uint64_t df_upper = (uint64_t)join_blocks * (uint64_t)nb + (uint64_t)skel.pred_count + 64u;
        const size_t scratch_rem = b->scratch.cap > b->scratch.used ? (b->scratch.cap - b->scratch.used) : 0u;
        const uint64_t df_budget = (uint64_t)(scratch_rem / 4u) / sizeof(WfOptDfNode);
        uint32_t max_df_edges = (uint32_t)(df_upper < df_budget ? df_upper : df_budget);
        if (max_df_edges < 64u)
        {
            max_df_edges = 64u;
        }
        WfOptDfNode* const df_nodes =
            (WfOptDfNode*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)max_df_edges * sizeof(WfOptDfNode), 64u);
        uint32_t df_used = 0u;
        uint32_t df_gen = 0u;

        bool tables_ok = (df_head != NULL && df_nodes != NULL && df_seen_gen != NULL &&
                          bb_phi_head != NULL && bb_phi_cnt != NULL && has_phi_gen != NULL &&
                          in_wl_gen != NULL && wl_queue != NULL && var_wr_head != NULL && var_wr_next != NULL);
        if (tables_ok)
        {
            for (uint32_t i = 0u; i < nb; i += 1u)
            {
                df_head[i] = UINT32_MAX;
                bb_phi_head[i] = UINT32_MAX;
            }
            for (uint32_t v = 0u; v < b->var_count; v += 1u)
            {
                var_wr_head[v] = UINT32_MAX;
            }
            for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
            {
                const uint32_t v = b->writes[wi].var_id;
                var_wr_next[wi] = var_wr_head[v];
                var_wr_head[v] = wi;
            }

            // Fill DF[] using CHK join-point algorithm (handles irreducible CFGs accurately!).
            for (uint32_t bb = 0u; bb < nb && tables_ok; bb += 1u)
            {
                if (dt.rpo_num[bb] == UINT32_MAX || skel.blocks[bb].pred_count < 2u)
                {
                    continue;
                }
                const uint32_t po = skel.blocks[bb].pred_off;
                const uint32_t pc = skel.blocks[bb].pred_count;
                const uint32_t idom_b = dt.idom[bb];
                df_gen += 1u;
                for (uint32_t p = 0u; p < pc; p += 1u)
                {
                    uint32_t runner = skel.preds[po + p];
                    if (runner >= nb || dt.rpo_num[runner] == UINT32_MAX)
                    {
                        continue;
                    }
                    while (runner != idom_b && runner != UINT32_MAX)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(df_walk_steps, 1u);
                        if (df_seen_gen[runner] != df_gen)
                        {
                            df_seen_gen[runner] = df_gen;
                            if (df_used >= max_df_edges)
                            {
                                tables_ok = false;
                                break;
                            }
                            df_nodes[df_used].target_bb = bb;
                            df_nodes[df_used].next = df_head[runner];
                            df_head[runner] = df_used;
                            df_used += 1u;
                            BUSTER_WF_OPT_METRIC_ADD(df_edges_emitted, 1u);
                        }
                        if (runner == 0u || dt.idom[runner] == runner)
                        {
                            break;
                        }
                        runner = dt.idom[runner];
                    }
                }
            }

            // Shrink df_nodes reservation back to its live count so sparse CFGs keep O(N) scratch usage.
            const uint32_t df_keep = df_used == 0u ? 1u : df_used;
            b->scratch.used = (size_t)((uint8_t*)df_nodes - b->scratch.base) + (size_t)df_keep * sizeof(WfOptDfNode);
            BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);

            // Step 3: Insert phis at Iterated Dominance Frontier IDF(defs(v)) for every Tier-1 SSA variable.
            // Phi draft storage: exact worst-case bound is active_ssa_vars * join_blocks, bounded by remaining scratch arena.
            const uint64_t phi_upper = (uint64_t)active_ssa_vars * (uint64_t)join_blocks + 64u;
            const size_t scratch_rem2 = b->scratch.cap > b->scratch.used ? (b->scratch.cap - b->scratch.used) : 0u;
            const uint64_t phi_budget = (uint64_t)(scratch_rem2 / 2u) / sizeof(WfOptPhiDraft);
            uint32_t max_phis = (uint32_t)(phi_upper < phi_budget ? phi_upper : phi_budget);
            if (max_phis < 64u)
            {
                max_phis = 64u;
            }
            WfOptPhiDraft* const phis =
                (WfOptPhiDraft*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)max_phis * sizeof(WfOptPhiDraft), 64u);
            if (phis == NULL)
            {
                tables_ok = false;
            }
            uint32_t phi_count = 0u;
            uint32_t total_multi_phi_args = 0u;
            uint32_t gen = 0u;
            for (uint32_t v = 0u; v < b->var_count && tables_ok; v += 1u)
            {
                if (b->vars[v].is_stack_homed != 0u || b->vars[v].def_count == 0u)
                {
                    continue;
                }
                gen += 1u;
                uint32_t q_head = 0u;
                uint32_t q_tail = 0u;
                for (uint32_t wi = var_wr_head[v]; wi != UINT32_MAX; wi = var_wr_next[wi])
                {
                    const uint32_t dbb = b->writes[wi].bb;
                    if (dbb < nb && dt.rpo_num[dbb] != UINT32_MAX && in_wl_gen[dbb] != gen)
                    {
                        in_wl_gen[dbb] = gen;
                        wl_queue[q_tail++] = dbb;
                    }
                }
                while (q_head < q_tail && tables_ok)
                {
                    BUSTER_WF_OPT_METRIC_ADD(idf_worklist_pops, 1u);
                    const uint32_t x = wl_queue[q_head++];
                    for (uint32_t e = df_head[x]; e != UINT32_MAX; e = df_nodes[e].next)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(idf_df_edges_scanned, 1u);
                        const uint32_t y = df_nodes[e].target_bb;
                        if (has_phi_gen[y] != gen && skel.blocks[y].pred_count >= 2u)
                        {
                            has_phi_gen[y] = gen;
                            if (phi_count >= max_phis)
                            {
                                tables_ok = false;
                                break;
                            }
                            const uint32_t pid = phi_count;
                            phi_count += 1u;
                            BUSTER_WF_OPT_METRIC_ADD(phi_count, 1u);
                            phis[pid].var_id = v;
                            phis[pid].bb = y;
                            phis[pid].next_in_bb = bb_phi_head[y];
                            phis[pid].final_id = BUSTER_WF_IR_VAL_NONE;
                            phis[pid].pred_count = skel.blocks[y].pred_count;
                            phis[pid].args_off = UINT32_MAX;
                            if (skel.blocks[y].pred_count != 2u)
                            {
                                phis[pid].args_off = total_multi_phi_args;
                                total_multi_phi_args += skel.blocks[y].pred_count;
                            }
                            bb_phi_head[y] = pid;
                            bb_phi_cnt[y] += 1u;
                            if (in_wl_gen[y] != gen)
                            {
                                in_wl_gen[y] = gen;
                                wl_queue[q_tail++] = y;
                            }
                        }
                    }
                }
            }
            if (phis != NULL)
            {
                const uint32_t phi_keep = phi_count == 0u ? 1u : phi_count;
                b->scratch.used = (size_t)((uint8_t*)phis - b->scratch.base) + (size_t)phi_keep * sizeof(WfOptPhiDraft);
            }
            BUSTER_WF_OPT_METRIC_ADD(phi_args_total, total_multi_phi_args);
            BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);

            // Step 4: Determine which Tier-1 SSA variables might need an entry-block UNDEF (read before def).
            uint32_t undef_needed = 0u;
            uint32_t* const var_undef_id =
                (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
            if (tables_ok && var_undef_id != NULL)
            {
                for (uint32_t v = 0u; v < b->var_count; v += 1u)
                {
                    var_undef_id[v] = BUSTER_WF_IR_VAL_NONE;
                    if (b->vars[v].is_stack_homed == 0u)
                    {
                        // Conservative: allocate one UNDEF slot per SSA var if needed; we only emit UNDEF if actually used!
                        undef_needed += 1u;
                    }
                }
            }
            else
            {
                tables_ok = false;
            }

            // Count finalized real instructions (excluding SSA_READ placeholders and SSA-write NOP markers).
            uint32_t real_inst_count = 0u;
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                real_inst_count += bb_phi_cnt[bb];
                for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft[di].next_in_bb)
                {
                    const WfOptSsaDraftInst* const d = &b->draft[di];
                    if (d->inst.op == WF_IR_OP_SSA_READ || (d->inst.op == WF_IR_OP_NOP && d->ssa_var != UINT32_MAX))
                    {
                        continue;
                    }
                    real_inst_count += 1u;
                }
            }
            const uint32_t max_final_insts = real_inst_count + undef_needed + 1u;

            // Allocate finalized arrays inside mod->arena!
            fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)nb * sizeof(WfOptBlock), 64u);
            fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final_insts * sizeof(WfOptInst), 64u);
            fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final_insts * sizeof(WfOptInstAux), 64u);
            fn->phi_args = (uint32_t*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)(total_multi_phi_args == 0u ? 1u : total_multi_phi_args) * sizeof(uint32_t), 64u);
            fn->call_args = (uint32_t*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)(b->call_arg_count == 0u ? 1u : b->call_arg_count) * sizeof(uint32_t), 64u);
            fn->switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)(b->switch_case_count == 0u ? 1u : b->switch_case_count) * sizeof(WfOptSwitchCase), 64u);
            fn->ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)(b->ind_target_count == 0u ? 1u : b->ind_target_count) * sizeof(WfOptIndTarget), 64u);
            fn->const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
                &mod->arena, (size_t)(b->const_pool_count == 0u ? 1u : b->const_pool_count) * sizeof(WfOptConst128), 64u);

            uint32_t* const draft_to_final =
                (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nd + 1u) * sizeof(uint32_t), 64u);
            uint32_t* const cur_val =
                (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
            WfOptUndoRec* const undo_stk = (WfOptUndoRec*)wf_opt_ir_arena_alloc(
                &b->scratch, (size_t)(phi_count + b->write_count + 1u) * sizeof(WfOptUndoRec), 64u);
            WfOptDomRenameFrame* const r_stk =
                (WfOptDomRenameFrame*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(WfOptDomRenameFrame), 64u);

            if (tables_ok && fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->phi_args != NULL &&
                fn->call_args != NULL && fn->switch_cases != NULL && fn->ind_targets != NULL && fn->const_pool != NULL &&
                draft_to_final != NULL && cur_val != NULL && undo_stk != NULL && r_stk != NULL)
            {
                for (uint32_t i = 0u; i < nd; i += 1u)
                {
                    draft_to_final[i] = BUSTER_WF_IR_VAL_NONE;
                }
                for (uint32_t v = 0u; v < b->var_count; v += 1u)
                {
                    cur_val[v] = BUSTER_WF_IR_VAL_NONE;
                }

                // Step 5: Assign final instruction IDs in canonical block order (entry bb0 starts with any UNDEF + PARAM + ALLOCA).
                uint32_t out_i = 0u;
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    fn->blocks[bb].inst_off = out_i;
                    fn->blocks[bb].phi_count = bb_phi_cnt[bb];
                    fn->blocks[bb].flags = b->bb_flags[bb];
                    fn->blocks[bb].dom_parent = dt.idom[bb];

                    // Place phis strictly at block start.
                    for (uint32_t pid = bb_phi_head[bb]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                    {
                        phis[pid].final_id = out_i;
                        const uint8_t vty = b->vars[phis[pid].var_id].ir_ty;
                        WfOptInst* const pi = &fn->insts[out_i];
                        WfOptInstAux* const pa = &fn->aux[out_i];
                        memset(pi, 0, sizeof(*pi));
                        memset(pa, 0, sizeof(*pa));
                        pi->ty = vty;
                        pi->op0 = BUSTER_WF_IR_VAL_NONE;
                        pi->op1 = BUSTER_WF_IR_VAL_NONE;
                        pi->op2 = BUSTER_WF_IR_VAL_NONE;
                        if (phis[pid].pred_count == 2u)
                        {
                            pi->op = WF_IR_OP_PHI2;
                        }
                        else
                        {
                            pi->op = WF_IR_OP_PHI;
                            pa->imm_u64 = wf_ir_aux_pack(phis[pid].args_off, phis[pid].pred_count);
                        }
                        out_i += 1u;
                    }

                    // For bb0, emit UNDEF values for Tier-1 SSA variables right after PARAMs (or at block start before non-param).
                    // Place PARAMs first in bb0 so PARAM indices stay leading.
                    if (bb == 0u)
                    {
                        for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft[di].next_in_bb)
                        {
                            if (b->draft[di].inst.op == WF_IR_OP_PARAM)
                            {
                                draft_to_final[di] = out_i;
                                fn->insts[out_i] = b->draft[di].inst;
                                fn->aux[out_i] = b->draft[di].aux;
                                out_i += 1u;
                            }
                        }
                        for (uint32_t v = 0u; v < b->var_count; v += 1u)
                        {
                            if (b->vars[v].is_stack_homed == 0u)
                            {
                                var_undef_id[v] = out_i;
                                cur_val[v] = out_i;
                                WfOptInst* const ui = &fn->insts[out_i];
                                WfOptInstAux* const ua = &fn->aux[out_i];
                                memset(ui, 0, sizeof(*ui));
                                memset(ua, 0, sizeof(*ua));
                                ui->op = WF_IR_OP_UNDEF;
                                ui->ty = b->vars[v].ir_ty;
                                ui->op0 = BUSTER_WF_IR_VAL_NONE;
                                ui->op1 = BUSTER_WF_IR_VAL_NONE;
                                ui->op2 = BUSTER_WF_IR_VAL_NONE;
                                out_i += 1u;
                            }
                        }
                    }

                    // Emit remaining real instructions in block order.
                    for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft[di].next_in_bb)
                    {
                        const WfOptSsaDraftInst* const d = &b->draft[di];
                        if (d->inst.op == WF_IR_OP_SSA_READ ||
                            (d->inst.op == WF_IR_OP_NOP && d->ssa_var != UINT32_MAX) ||
                            (bb == 0u && d->inst.op == WF_IR_OP_PARAM))
                        {
                            continue;
                        }
                        draft_to_final[di] = out_i;
                        fn->insts[out_i] = d->inst;
                        fn->aux[out_i] = d->aux;
                        out_i += 1u;
                    }
                    fn->blocks[bb].inst_count = out_i - fn->blocks[bb].inst_off;
                }
                fn->block_count = nb;
                fn->block_cap = nb;
                fn->inst_count = out_i;
                fn->inst_cap = max_final_insts;
                fn->phi_arg_count = total_multi_phi_args;
                fn->phi_arg_cap = total_multi_phi_args == 0u ? 1u : total_multi_phi_args;

                // Initialize multi-phi args to UNDEF (in case of unreachable predecessor edges).
                for (uint32_t pid = 0u; pid < phi_count; pid += 1u)
                {
                    const uint32_t uv = var_undef_id[phis[pid].var_id];
                    if (phis[pid].pred_count == 2u)
                    {
                        fn->insts[phis[pid].final_id].op0 = uv;
                        fn->insts[phis[pid].final_id].op1 = uv;
                    }
                    else
                    {
                        for (uint32_t k = 0u; k < phis[pid].pred_count; k += 1u)
                        {
                            fn->phi_args[phis[pid].args_off + k] = uv;
                        }
                    }
                }

                // Step 6: Iterative dominator-tree preorder renaming (#4337 sound dominance guarantee!).
                uint32_t r_top = 0u;
                uint32_t u_top = 0u;
                r_stk[r_top].bb = 0u;
                r_stk[r_top].child_bb = dt.dom_head[0];
                r_stk[r_top].undo_mark = 0u;
                r_top += 1u;

                // Enter bb0 before loop starts (push block 0 phis & walk block 0 instructions).
                uint8_t* const entered = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb, 64u);
                if (entered != NULL)
                {
                    BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
                    while (r_top != 0u)
                    {
                        WfOptDomRenameFrame* const fr = &r_stk[r_top - 1u];
                        const uint32_t bb = fr->bb;
                        if (entered[bb] == 0u)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(rename_blocks, 1u);
                            entered[bb] = 1u;
                            fr->undo_mark = u_top;
                            // 6a. Push phi defs of bb onto cur_val[].
                            for (uint32_t pid = bb_phi_head[bb]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                            {
                                const uint32_t v = phis[pid].var_id;
                                undo_stk[u_top].var_id = v;
                                undo_stk[u_top].prev_val = cur_val[v];
                                u_top += 1u;
                                cur_val[v] = phis[pid].final_id;
                            }
                            // 6b. Walk draft instructions in bb: resolve SSA_READ, push SSA writes.
                            for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft[di].next_in_bb)
                            {
                                const WfOptSsaDraftInst* const d = &b->draft[di];
                                if (d->inst.op == WF_IR_OP_SSA_READ)
                                {
                                    draft_to_final[di] = cur_val[d->ssa_var];
                                }
                                else if (d->inst.op == WF_IR_OP_NOP && d->ssa_var != UINT32_MAX)
                                {
                                    const uint32_t v = d->ssa_var;
                                    const uint32_t fval = wf_opt_ssa_remap_op(draft_to_final, nd, d->inst.op0);
                                    undo_stk[u_top].var_id = v;
                                    undo_stk[u_top].prev_val = cur_val[v];
                                    u_top += 1u;
                                    cur_val[v] = fval;
                                }
                            }
                            // 6c. Fill outgoing successor phi incoming slots at exact CFG edge ordinal!
                            const uint32_t ns = skel.blocks[bb].succ_count;
                            for (uint32_t s = 0u; s < ns; s += 1u)
                            {
                                uint32_t e_ord = 0u;
                                const uint32_t succ = wf_opt_term_succ_at(&skel, bb, s, &e_ord);
                                if (succ < nb)
                                {
                                    for (uint32_t pid = bb_phi_head[succ]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                                    {
                                        BUSTER_WF_OPT_METRIC_ADD(rename_phi_fills, 1u);
                                        const uint32_t val = cur_val[phis[pid].var_id];
                                        if (phis[pid].pred_count == 2u)
                                        {
                                            if (e_ord == 0u)
                                            {
                                                fn->insts[phis[pid].final_id].op0 = val;
                                            }
                                            else if (e_ord == 1u)
                                            {
                                                fn->insts[phis[pid].final_id].op1 = val;
                                            }
                                        }
                                        else if (e_ord < phis[pid].pred_count)
                                        {
                                            fn->phi_args[phis[pid].args_off + e_ord] = val;
                                        }
                                    }
                                }
                            }
                        }

                        const uint32_t ch = fr->child_bb;
                        if (ch != UINT32_MAX)
                        {
                            fr->child_bb = dt.dom_next[ch];
                            r_stk[r_top].bb = ch;
                            r_stk[r_top].child_bb = dt.dom_head[ch];
                            r_stk[r_top].undo_mark = u_top;
                            r_top += 1u;
                        }
                        else
                        {
                            while (u_top > fr->undo_mark)
                            {
                                u_top -= 1u;
                                cur_val[undo_stk[u_top].var_id] = undo_stk[u_top].prev_val;
                            }
                            r_top -= 1u;
                        }
                    }

                    // Step 7: Remap all instruction operands & call_args from draft IDs to final SSA IDs.
                    for (uint32_t bb = 0u; bb < nb; bb += 1u)
                    {
                        for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft[di].next_in_bb)
                        {
                            const WfOptSsaDraftInst* const d = &b->draft[di];
                            if (d->inst.op == WF_IR_OP_SSA_READ ||
                                (d->inst.op == WF_IR_OP_NOP && d->ssa_var != UINT32_MAX))
                            {
                                continue;
                            }
                            const uint32_t fi = draft_to_final[di];
                            WfOptInst* const inst = &fn->insts[fi];
                            const uint8_t op = inst->op;
                            if (op == WF_IR_OP_COND_BR)
                            {
                                inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op0);
                            }
                            else if (op == WF_IR_OP_BR_TABLE)
                            {
                                inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op0);
                            }
                            else if (op == WF_IR_OP_INDIRECT_BR)
                            {
                                inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op0);
                            }
                            else if (op != WF_IR_OP_BR && op != WF_IR_OP_PARAM && op != WF_IR_OP_ICONST &&
                                     op != WF_IR_OP_FCONST && op != WF_IR_OP_SYMADDR && op != WF_IR_OP_BLOCKADDR &&
                                     op != WF_IR_OP_ALLOCA && op != WF_IR_OP_UNDEF && op != WF_IR_OP_FENCE &&
                                     op != WF_IR_OP_UNREACHABLE && op != WF_IR_OP_NOP)
                            {
                                inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op0);
                                inst->op1 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op1);
                                inst->op2 = wf_opt_ssa_remap_op(draft_to_final, nd, inst->op2);
                            }
                        }
                    }

                    fn->call_arg_count = b->call_arg_count;
                    fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
                    for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
                    {
                        fn->call_args[i] = wf_opt_ssa_remap_op(draft_to_final, nd, b->call_args[i]);
                    }
                    fn->switch_case_count = b->switch_case_count;
                    fn->switch_case_cap = b->switch_case_count == 0u ? 1u : b->switch_case_count;
                    if (b->switch_case_count != 0u)
                    {
                        memcpy(fn->switch_cases, b->switch_cases, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase));
                    }
                    fn->ind_target_count = b->ind_target_count;
                    fn->ind_target_cap = b->ind_target_count == 0u ? 1u : b->ind_target_count;
                    if (b->ind_target_count != 0u)
                    {
                        memcpy(fn->ind_targets, b->ind_targets, (size_t)b->ind_target_count * sizeof(WfOptIndTarget));
                    }
                    fn->const_pool_count = b->const_pool_count;
                    fn->const_pool_cap = b->const_pool_count == 0u ? 1u : b->const_pool_count;
                    if (b->const_pool_count != 0u)
                    {
                        memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
                    }

                    // Copy parameter signature metadata to module.
                    for (uint32_t p = 0u; p < param_count; p += 1u)
                    {
                        mod->param_tys[mod->param_used + p] = param_tys != NULL ? param_tys[p] : WF_IR_TY_I64;
                        mod->param_agg_sizes[mod->param_used + p] = param_agg_sizes != NULL ? param_agg_sizes[p] : 0u;
                    }
                    mod->param_used += param_count;

                    WfOptSymbol* const fsym = &mod->syms[sym_id];
                    fsym->kind = WF_IR_SYM_FUNC_DEF;
                    fsym->ret_ty = ret_ty;
                    fsym->func_idx = fn_idx;
                    fsym->param_off = fn->param_off;
                    fsym->param_count = param_count;
                    fsym->is_variadic = (fn_flags & BUSTER_WF_IR_FN_VARIADIC) != 0u ? 1u : 0u;
                    if ((fn_flags & BUSTER_WF_IR_FN_STATIC) != 0u)
                    {
                        fsym->flags |= BUSTER_WF_IR_SYM_STATIC;
                    }

                    if (wf_opt_func_rebuild_cfg(&mod->arena, fn) && wf_opt_analyze_cfg_fastpath(&b->scratch, fn))
                    {
                        mod->func_count += 1u;
                        if (out_fn_idx != NULL)
                        {
                            *out_fn_idx = fn_idx;
                        }
                        ok = true;
                    }
                }
            }
        }
        }
    }
    b->scratch.used = scratch_mark;
    return ok;
}

// ---------------------------------------------------------------------------
// 8. Neutral Canonical Binary Dump & Load (WFIRBIN1 + Hardware CRC32C)
// ---------------------------------------------------------------------------

typedef struct WfOptBinHdr WfOptBinHdr;
struct WfOptBinHdr
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t version;
    uint32_t crc32c;
    uint32_t sym_count;
    uint32_t param_used;
    uint32_t str_used;
    uint32_t data_used;
    uint32_t reloc_count;
    uint32_t func_count;
    uint32_t reserved0;
    uint32_t reserved1;
};

typedef struct WfOptBinFuncHdr WfOptBinFuncHdr;
struct WfOptBinFuncHdr
{
    uint32_t sym_id;
    uint8_t ret_ty;
    uint8_t pad0[3];
    uint32_t ret_agg_size;
    uint32_t flags;
    uint32_t param_off;
    uint32_t param_count;
    uint32_t loop_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;
    uint32_t block_count;
    uint32_t inst_count;
    uint32_t pred_count;
    uint32_t succ_count;
    uint32_t phi_arg_count;
    uint32_t call_arg_count;
    uint32_t switch_case_count;
    uint32_t ind_target_count;
    uint32_t const_pool_count;
};

static uint32_t wf_opt_crc32c(const uint8_t* data, size_t len)
{
    uint64_t crc = UINT64_C(0xFFFFFFFF);
    size_t i = 0u;
    while (i + 8u <= len)
    {
        uint64_t w = 0u;
        memcpy(&w, data + i, 8u);
        crc = _mm_crc32_u64(crc, w);
        i += 8u;
    }
    while (i < len)
    {
        crc = (uint64_t)_mm_crc32_u8((uint32_t)crc, data[i]);
        i += 1u;
    }
    return (uint32_t)(crc ^ UINT64_C(0xFFFFFFFF));
}

static bool wf_opt_bin_write(uint8_t* dst, size_t cap, size_t* pos, const void* src, size_t n)
{
    bool ok = false;
    if (n <= cap && *pos <= cap - n)
    {
        if (n != 0u)
        {
            memcpy(dst + *pos, src, n);
        }
        *pos += n;
        ok = true;
    }
    return ok;
}

static bool wf_opt_bin_read(const uint8_t* src, size_t len, size_t* pos, void* dst, size_t n)
{
    bool ok = false;
    if (n <= len && *pos <= len - n)
    {
        if (n != 0u)
        {
            memcpy(dst, src + *pos, n);
        }
        *pos += n;
        ok = true;
    }
    return ok;
}

// Neutral canonical binary dump (B1 -> B2 AoS/SoA standalone tool handoff).
static bool wf_opt_dump_bin(const WfOptModule* mod, uint8_t* out_buf, size_t out_cap, size_t* out_len)
{
    bool ok = false;
    size_t pos = 0u;
    WfOptBinHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic0 = BUSTER_WF_IR_BIN_MAGIC0;
    hdr.magic1 = BUSTER_WF_IR_BIN_MAGIC1;
    hdr.version = BUSTER_WF_IR_BIN_VERSION;
    hdr.sym_count = mod->sym_count;
    hdr.param_used = mod->param_used;
    hdr.str_used = mod->str_used;
    hdr.data_used = mod->data_used;
    hdr.reloc_count = mod->reloc_count;
    hdr.func_count = mod->func_count;

    if (wf_opt_bin_write(out_buf, out_cap, &pos, &hdr, sizeof(hdr)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->syms, (size_t)mod->sym_count * sizeof(WfOptSymbol)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->param_tys, (size_t)mod->param_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->param_agg_sizes, (size_t)mod->param_used * sizeof(uint32_t)) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->str_pool, (size_t)mod->str_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->data_pool, (size_t)mod->data_used) &&
        wf_opt_bin_write(out_buf, out_cap, &pos, mod->relocs, (size_t)mod->reloc_count * sizeof(WfOptGlobalReloc)))
    {
        ok = true;
        for (uint32_t fi = 0u; fi < mod->func_count && ok; fi += 1u)
        {
            const WfOptFunc* const fn = &mod->funcs[fi];
            WfOptBinFuncHdr fh;
            memset(&fh, 0, sizeof(fh));
            fh.sym_id = fn->sym_id;
            fh.ret_ty = fn->ret_ty;
            fh.ret_agg_size = fn->ret_agg_size;
            fh.flags = fn->flags;
            fh.param_off = fn->param_off;
            fh.param_count = fn->param_count;
            fh.loop_count = fn->loop_count;
            fh.irreducible_scc_count = fn->irreducible_scc_count;
            fh.call_site_count = fn->call_site_count;
            fh.block_count = fn->block_count;
            fh.inst_count = fn->inst_count;
            fh.pred_count = fn->pred_count;
            fh.succ_count = fn->succ_count;
            fh.phi_arg_count = fn->phi_arg_count;
            fh.call_arg_count = fn->call_arg_count;
            fh.switch_case_count = fn->switch_case_count;
            fh.ind_target_count = fn->ind_target_count;
            fh.const_pool_count = fn->const_pool_count;
            ok = wf_opt_bin_write(out_buf, out_cap, &pos, &fh, sizeof(fh)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->blocks, (size_t)fn->block_count * sizeof(WfOptBlock)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->insts, (size_t)fn->inst_count * sizeof(WfOptInst)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->aux, (size_t)fn->inst_count * sizeof(WfOptInstAux)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->preds, (size_t)fn->pred_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->succs, (size_t)fn->succ_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->phi_args, (size_t)fn->phi_arg_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->call_args, (size_t)fn->call_arg_count * sizeof(uint32_t)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->switch_cases,
                                  (size_t)fn->switch_case_count * sizeof(WfOptSwitchCase)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->ind_targets,
                                  (size_t)fn->ind_target_count * sizeof(WfOptIndTarget)) &&
                 wf_opt_bin_write(out_buf, out_cap, &pos, fn->const_pool,
                                  (size_t)fn->const_pool_count * sizeof(WfOptConst128));
        }
        if (ok)
        {
            hdr.crc32c = wf_opt_crc32c(out_buf + sizeof(hdr), pos - sizeof(hdr));
            memcpy(out_buf, &hdr, sizeof(hdr));
            if (out_len != NULL)
            {
                *out_len = pos;
            }
        }
    }
    return ok;
}

static bool wf_opt_load_bin(const uint8_t* buf, size_t len, WfOptModule* mod)
{
    bool ok = false;
    size_t pos = 0u;
    WfOptBinHdr hdr;
    if (wf_opt_bin_read(buf, len, &pos, &hdr, sizeof(hdr)) &&
        hdr.magic0 == BUSTER_WF_IR_BIN_MAGIC0 && hdr.magic1 == BUSTER_WF_IR_BIN_MAGIC1 &&
        hdr.version == BUSTER_WF_IR_BIN_VERSION &&
        hdr.crc32c == wf_opt_crc32c(buf + sizeof(hdr), len - sizeof(hdr)) &&
        wf_opt_mod_reset(mod) &&
        hdr.sym_count <= mod->sym_cap && hdr.param_used <= mod->param_cap &&
        hdr.str_used <= mod->str_cap && hdr.data_used <= mod->data_cap &&
        hdr.reloc_count <= mod->reloc_cap && hdr.func_count <= mod->func_cap)
    {
        mod->sym_count = hdr.sym_count;
        mod->param_used = hdr.param_used;
        mod->str_used = hdr.str_used;
        mod->data_used = hdr.data_used;
        mod->reloc_count = hdr.reloc_count;
        mod->func_count = hdr.func_count;
        ok = wf_opt_bin_read(buf, len, &pos, mod->syms, (size_t)hdr.sym_count * sizeof(WfOptSymbol)) &&
             wf_opt_bin_read(buf, len, &pos, mod->param_tys, (size_t)hdr.param_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->param_agg_sizes, (size_t)hdr.param_used * sizeof(uint32_t)) &&
             wf_opt_bin_read(buf, len, &pos, mod->str_pool, (size_t)hdr.str_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->data_pool, (size_t)hdr.data_used) &&
             wf_opt_bin_read(buf, len, &pos, mod->relocs, (size_t)hdr.reloc_count * sizeof(WfOptGlobalReloc));
        for (uint32_t fi = 0u; fi < hdr.func_count && ok; fi += 1u)
        {
            WfOptBinFuncHdr fh;
            WfOptFunc* const fn = &mod->funcs[fi];
            memset(fn, 0, sizeof(*fn));
            ok = wf_opt_bin_read(buf, len, &pos, &fh, sizeof(fh));
            if (ok)
            {
                fn->sym_id = fh.sym_id;
                fn->ret_ty = fh.ret_ty;
                fn->ret_agg_size = fh.ret_agg_size;
                fn->flags = fh.flags;
                fn->param_off = fh.param_off;
                fn->param_count = fh.param_count;
                fn->loop_count = fh.loop_count;
                fn->irreducible_scc_count = fh.irreducible_scc_count;
                fn->call_site_count = fh.call_site_count;
                fn->block_count = fh.block_count;
                fn->block_cap = fh.block_count == 0u ? 1u : fh.block_count;
                fn->inst_count = fh.inst_count;
                fn->inst_cap = fh.inst_count == 0u ? 1u : fh.inst_count;
                fn->pred_count = fh.pred_count;
                fn->pred_cap = fh.pred_count == 0u ? 1u : fh.pred_count;
                fn->succ_count = fh.succ_count;
                fn->succ_cap = fh.succ_count == 0u ? 1u : fh.succ_count;
                fn->phi_arg_count = fh.phi_arg_count;
                fn->phi_arg_cap = fh.phi_arg_count == 0u ? 1u : fh.phi_arg_count;
                fn->call_arg_count = fh.call_arg_count;
                fn->call_arg_cap = fh.call_arg_count == 0u ? 1u : fh.call_arg_count;
                fn->switch_case_count = fh.switch_case_count;
                fn->switch_case_cap = fh.switch_case_count == 0u ? 1u : fh.switch_case_count;
                fn->ind_target_count = fh.ind_target_count;
                fn->ind_target_cap = fh.ind_target_count == 0u ? 1u : fh.ind_target_count;
                fn->const_pool_count = fh.const_pool_count;
                fn->const_pool_cap = fh.const_pool_count == 0u ? 1u : fh.const_pool_count;

                fn->blocks = (WfOptBlock*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->block_cap * sizeof(WfOptBlock), 64u);
                fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInst), 64u);
                fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->inst_cap * sizeof(WfOptInstAux), 64u);
                fn->preds = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->pred_cap * sizeof(uint32_t), 64u);
                fn->succs = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->succ_cap * sizeof(uint32_t), 64u);
                fn->phi_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->phi_arg_cap * sizeof(uint32_t), 64u);
                fn->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)fn->call_arg_cap * sizeof(uint32_t), 64u);
                fn->switch_cases = (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
                fn->ind_targets = (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->ind_target_cap * sizeof(WfOptIndTarget), 64u);
                fn->const_pool = (WfOptConst128*)wf_opt_ir_arena_alloc(
                    &mod->arena, (size_t)fn->const_pool_cap * sizeof(WfOptConst128), 64u);

                ok = fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->preds != NULL &&
                     fn->succs != NULL && fn->phi_args != NULL && fn->call_args != NULL &&
                     fn->switch_cases != NULL && fn->ind_targets != NULL && fn->const_pool != NULL &&
                     wf_opt_bin_read(buf, len, &pos, fn->blocks, (size_t)fh.block_count * sizeof(WfOptBlock)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->insts, (size_t)fh.inst_count * sizeof(WfOptInst)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->aux, (size_t)fh.inst_count * sizeof(WfOptInstAux)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->preds, (size_t)fh.pred_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->succs, (size_t)fh.succ_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->phi_args, (size_t)fh.phi_arg_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->call_args, (size_t)fh.call_arg_count * sizeof(uint32_t)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->switch_cases,
                                     (size_t)fh.switch_case_count * sizeof(WfOptSwitchCase)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->ind_targets,
                                     (size_t)fh.ind_target_count * sizeof(WfOptIndTarget)) &&
                     wf_opt_bin_read(buf, len, &pos, fn->const_pool,
                                     (size_t)fh.const_pool_count * sizeof(WfOptConst128));
            }
        }
        ok = ok && (pos == len);
    }
    return ok;
}
