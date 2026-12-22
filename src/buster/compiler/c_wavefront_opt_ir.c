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

#ifndef BUSTER_LIKELY
#define BUSTER_LIKELY(x) __builtin_expect(!!(x), 1)
#endif
#ifndef BUSTER_UNLIKELY
#define BUSTER_UNLIKELY(x) __builtin_expect(!!(x), 0)
#endif
#ifndef BUSTER_WF_COLD
#define BUSTER_WF_COLD __attribute__((noinline, cold))
#endif
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_OPT_SSA_HOT __attribute__((noinline, section(".text.wf_opt_ssa")))
#define BUSTER_WF_OPT_SSA_OS __attribute__((noinline, section(".text.wf_opt_ssa"), minsize))
#define BUSTER_WF_OPT_SSA_COLD_OZ __attribute__((noinline, cold, minsize))
#else
#define BUSTER_WF_OPT_SSA_HOT __attribute__((noinline))
#define BUSTER_WF_OPT_SSA_OS __attribute__((noinline))
#define BUSTER_WF_OPT_SSA_COLD_OZ BUSTER_WF_COLD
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
#ifdef MADV_HUGEPAGE
        if (sz >= (size_t)(UINT64_C(2) << 20))
        {
            (void)madvise(p, sz, MADV_HUGEPAGE);
        }
#endif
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
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = text,
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const char* const wf_ir_x86_names[WF_X86_COUNT] = {
#define BUSTER_WF_X86(name, text) [WF_X86_##name] = text,
    BUSTER_WF_X86_LIST(BUSTER_WF_X86)
#undef BUSTER_WF_X86
};

static const char* const wf_ir_vec_names[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane) [WF_VEC_##name] = text,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

static const uint8_t wf_ir_vec_shapes[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane) [WF_VEC_##name] = WF_VEC_SHAPE_##shape,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

static const uint8_t wf_ir_vec_lanes[WF_VEC_COUNT] = {
#define BUSTER_WF_VEC(name, text, shape, lane) [WF_VEC_##name] = lane,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
};

static const uint32_t wf_ir_op_traits[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint32_t)(traits),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const uint8_t wf_ir_op_result_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint8_t)(rt),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const uint32_t wf_ir_op_operand_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint32_t)(ot),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

static const uint8_t wf_ir_op_operand_count_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = (uint8_t)(nops),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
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
    bool terminator = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_TERMINATOR) != 0u)
    {
        terminator = true;
    }
    return terminator;
}

static bool wf_ir_op_is_phi(uint8_t op)
{
    bool phi = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_PHI) != 0u)
    {
        phi = true;
    }
    return phi;
}

static bool wf_ir_op_is_divrem(uint8_t op)
{
    bool divrem = false;
    if (op < WF_IR_OP_COUNT && (wf_ir_op_traits[op] & WF_IR_TR_DIVREM) != 0u)
    {
        divrem = true;
    }
    return divrem;
}

static bool wf_ir_inst_is_nonleaf_call(const WfOptInst* inst)
{
    bool nonleaf = false;
    const uint32_t traits = inst->op < WF_IR_OP_COUNT ? wf_ir_op_traits[inst->op] : 0u;
    if ((traits & WF_IR_TR_NONLEAF_CALL) != 0u)
    {
        nonleaf = true;
    }
    else if ((inst->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u)
    {
        nonleaf = true;
    }
    else if (inst->ty == WF_IR_TY_I128 && (traits & WF_IR_TR_I128_HELPER) != 0u)
    {
        // 128-bit division/remainder and fp -> i128 lower to __divti3/__udivti3/__modti3/__umodti3 and
        // __fix*fti/__fixuns*fti runtime calls on x86-64 (#5787). i128 -> fp carries the flag from B1.
        nonleaf = true;
    }
    return nonleaf;
}

// ---------------------------------------------------------------------------
// 3. Module Management Helpers
// ---------------------------------------------------------------------------

static bool wf_opt_mod_init_ex(WfOptModule* mod, size_t arena_bytes, uint32_t sym_cap, uint32_t func_cap,
                               uint32_t param_cap, uint32_t str_cap, uint32_t data_cap, uint32_t reloc_cap)
{
    bool ok = false;
    memset(mod, 0, sizeof(*mod));
    if (wf_opt_ir_arena_init(&mod->arena, arena_bytes))
    {
        mod->sym_cap = sym_cap < 64u ? 64u : sym_cap;
        mod->param_cap = param_cap < 256u ? 256u : param_cap;
        mod->str_cap = str_cap < 4096u ? 4096u : str_cap;
        mod->data_cap = data_cap < 4096u ? 4096u : data_cap;
        mod->reloc_cap = reloc_cap < 64u ? 64u : reloc_cap;
        mod->func_cap = func_cap < 64u ? 64u : func_cap;
        mod->syms = (WfOptSymbol*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
        mod->param_tys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap, 64u);
        mod->param_agg_sizes = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap * sizeof(uint32_t), 64u);
        mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
        mod->data_pool = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->data_cap, 64u);
        mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
        mod->funcs = (WfOptFunc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->func_cap * sizeof(WfOptFunc), 64u);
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

static bool wf_opt_mod_init(WfOptModule* mod, size_t arena_bytes)
{
    return wf_opt_mod_init_ex(mod, arena_bytes, 2048u, 1024u, 8192u, 65536u, 65536u, 2048u);
}

static bool wf_opt_mod_reset(WfOptModule* mod)
{
    bool ok = false;
    const WfOptIrArena saved_arena = mod->arena;
    const uint32_t sym_cap = mod->sym_cap != 0u ? mod->sym_cap : 2048u;
    const uint32_t param_cap = mod->param_cap != 0u ? mod->param_cap : 8192u;
    const uint32_t str_cap = mod->str_cap != 0u ? mod->str_cap : 65536u;
    const uint32_t data_cap = mod->data_cap != 0u ? mod->data_cap : 65536u;
    const uint32_t reloc_cap = mod->reloc_cap != 0u ? mod->reloc_cap : 2048u;
    const uint32_t func_cap = mod->func_cap != 0u ? mod->func_cap : 1024u;
    memset(mod, 0, sizeof(*mod));
    mod->arena = saved_arena;
    wf_opt_ir_arena_reset(&mod->arena);
    mod->sym_cap = sym_cap;
    mod->param_cap = param_cap;
    mod->str_cap = str_cap;
    mod->data_cap = data_cap;
    mod->reloc_cap = reloc_cap;
    mod->func_cap = func_cap;
    mod->syms = (WfOptSymbol*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->sym_cap * sizeof(WfOptSymbol), 64u);
    mod->param_tys = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap, 64u);
    mod->param_agg_sizes = (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->param_cap * sizeof(uint32_t), 64u);
    mod->str_pool = (char*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->str_cap, 64u);
    mod->data_pool = (uint8_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->data_cap, 64u);
    mod->relocs = (WfOptGlobalReloc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->reloc_cap * sizeof(WfOptGlobalReloc), 64u);
    mod->funcs = (WfOptFunc*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)mod->func_cap * sizeof(WfOptFunc), 64u);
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

static uint32_t wf_opt_mod_add_sym_unique(WfOptModule* mod, const char* name, uint32_t len, uint8_t kind, uint8_t ret_ty)
{
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    if (mod->sym_count < mod->sym_cap)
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
            s->data_off = UINT32_MAX;
            s->align = 1u;
        }
    }
    return sym_id;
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
    else
    {
        sym_id = wf_opt_mod_add_sym_unique(mod, name, len, kind, ret_ty);
    }
    return sym_id;
}

static uint32_t wf_opt_mod_add_global_unique(WfOptModule* mod, const char* name, uint32_t name_len, uint8_t kind,
                                             uint32_t align, const uint8_t* init_bytes, uint32_t size_bytes)
{
    uint32_t sym_id = wf_opt_mod_add_sym_unique(mod, name, name_len, kind, WF_IR_TY_PTR);
    if (sym_id != BUSTER_WF_IR_SYM_NONE)
    {
        WfOptSymbol* const s = &mod->syms[sym_id];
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
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_analyze_cfg_into_ex(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptCfgAnalysis* out,
                                                                 uint8_t* out_bb_in_cycle, uint8_t* out_bb_irreducible, bool scan_insts)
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
                if (scan_insts)
                {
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
                }
                ok = true;
            }
        }
    }
    scratch->used = saved_used;
    return ok;
}

static bool wf_opt_analyze_cfg_into(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptCfgAnalysis* out,
                                    uint8_t* out_bb_in_cycle, uint8_t* out_bb_irreducible)
{
    return wf_opt_analyze_cfg_into_ex(scratch, fn, out, out_bb_in_cycle, out_bb_irreducible, true);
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
        wf_opt_analyze_cfg_into_ex(scratch, fn, &info, in_cyc, irred, true))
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

// Fast SCC-only path for wf_opt_ssa_finalize when Step 7 already gathered calls/ind_br/addr_taken!
static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_analyze_cfg_scc_only(WfOptIrArena* scratch, WfOptFunc* fn, uint32_t calls, bool has_ind_br, bool has_addr_bb)
{
    bool ok = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    uint8_t* const in_cyc = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    uint8_t* const irred = nb != 0u ? (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u) : NULL;
    WfOptCfgAnalysis info;
    if ((nb == 0u || (in_cyc != NULL && irred != NULL)) &&
        wf_opt_analyze_cfg_into_ex(scratch, fn, &info, in_cyc, irred, false))
    {
        fn->loop_count = info.cycle_scc_count;
        fn->irreducible_scc_count = info.irreducible_scc_count;
        fn->call_site_count = calls;
        fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                       BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
        if (info.cycle_scc_count == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
        }
        if (calls == 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_LEAF;
        }
        if (info.irreducible_scc_count != 0u)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_IRREDUCIBLE;
        }
        if (has_ind_br)
        {
            fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
        }
        if (has_addr_bb)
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

// Strictly iterative RPO + Cooper-Harvey-Kennedy idom + optional dom-tree children & Euler tour (zero recursion).
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_compute_doms_opts(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                           WfOptDomTree* dt, bool need_euler,
                                                           bool need_dom_children)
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
        dt->dom_head = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        dt->dom_next = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        dt->tin = need_euler ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u) : NULL;
        dt->tout = need_euler ? (uint32_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb * sizeof(uint32_t), 64u) : NULL;
        const size_t tmp_mark = scratch->used;
        uint8_t* const vis = (uint8_t*)wf_opt_ir_arena_zalloc(scratch, (size_t)nb, 64u);
        uint32_t* const post = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        WfOptTarjanFrame* const stk =
            (WfOptTarjanFrame*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(WfOptTarjanFrame), 64u);
        if (dt->rpo_order != NULL && dt->rpo_num != NULL && dt->idom != NULL &&
            (!need_dom_children || (dt->dom_head != NULL && dt->dom_next != NULL)) &&
            (!need_euler || (dt->tin != NULL && dt->tout != NULL)) &&
            vis != NULL && post != NULL && stk != NULL)
        {
            memset(dt->rpo_num, 0xFF, (size_t)nb * sizeof(uint32_t));
            memset(dt->idom, 0xFF, (size_t)nb * sizeof(uint32_t));
            if (need_dom_children)
            {
                memset(dt->dom_head, 0xFF, (size_t)nb * sizeof(uint32_t));
                memset(dt->dom_next, 0xFF, (size_t)nb * sizeof(uint32_t));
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

            // Cooper-Harvey-Kennedy iterative dominator fixpoint (1 pass exact on acyclic CFGs!).
            dt->idom[0] = 0u;
            bool has_back_edge = false;
            bool changed = true;
            bool first_pass = true;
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
                    if (pc == 1u)
                    {
                        BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, 1u);
                        const uint32_t pred = fn->preds[po];
                        if (pred < nb)
                        {
                            const uint32_t rpred = dt->rpo_num[pred];
                            if (rpred != UINT32_MAX)
                            {
                                if (rpred >= ri)
                                {
                                    has_back_edge = true;
                                }
                                if (dt->idom[pred] != UINT32_MAX)
                                {
                                    new_idom = pred;
                                }
                            }
                        }
                    }
                    else
                    {
                        for (uint32_t p = 0u; p < pc; p += 1u)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, 1u);
                            const uint32_t pred = fn->preds[po + p];
                            if (pred < nb)
                            {
                                const uint32_t rpred = dt->rpo_num[pred];
                                if (rpred != UINT32_MAX)
                                {
                                    if (rpred >= ri)
                                    {
                                        has_back_edge = true;
                                    }
                                    if (dt->idom[pred] != UINT32_MAX)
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
                            }
                        }
                    }
                    if (new_idom != UINT32_MAX && dt->idom[b] != new_idom)
                    {
                        dt->idom[b] = new_idom;
                        changed = true;
                    }
                }
                if (first_pass && !has_back_edge)
                {
                    break;
                }
                first_pass = false;
            }

            // Build dominator-tree child adjacency lists only when requested.
            if (need_dom_children)
            {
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
            }

            // Iterative Euler tour of the dominator tree for O(1) dominance queries (skipped by finalize!).
            if (need_euler && need_dom_children)
            {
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
            }
            ok = true;
        }
        scratch->used = tmp_mark;
    }
    return ok;
}

static bool wf_opt_compute_doms_ex(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptDomTree* dt, bool need_euler)
{
    return wf_opt_compute_doms_opts(scratch, fn, dt, need_euler, true);
}

// Zero-DFS 1-pass exact dominator computation for forward-only DAG CFGs (every edge u -> v satisfies u < v!).
static BUSTER_WF_OPT_SSA_OS bool wf_opt_compute_doms_forward_dag(WfOptIrArena* scratch, const WfOptFunc* fn,
                                                                  WfOptDomTree* dt, bool any_zero_pred,
                                                                  bool need_dom_children, bool* out_has_unreach,
                                                                  bool* out_has_unreach_edge)
{
    bool ok = false;
    memset(dt, 0, sizeof(*dt));
    const uint32_t nb = fn->block_count;
    dt->nb = nb;
    *out_has_unreach = false;
    *out_has_unreach_edge = false;
    if (nb == 0u)
    {
        ok = true;
    }
    else
    {
        dt->idom = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u);
        dt->dom_head = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        dt->dom_next = need_dom_children
                           ? (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 64u)
                           : NULL;
        if (dt->idom != NULL && (!need_dom_children || (dt->dom_head != NULL && dt->dom_next != NULL)))
        {
            dt->idom[0] = 0u;
            BUSTER_WF_OPT_METRIC_ADD(dom_fixpoint_iters, 1u);
            if (!any_zero_pred)
            {
                // Every block 0..nb-1 is guaranteed reachable and topologically ordered!
                dt->rpo_count = nb;
                for (uint32_t bb = 1u; bb < nb; bb += 1u)
                {
                    const uint32_t po = fn->blocks[bb].pred_off;
                    const uint32_t pc = fn->blocks[bb].pred_count;
                    BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, pc);
                    if (pc == 1u)
                    {
                        dt->idom[bb] = fn->preds[po];
                    }
                    else
                    {
                        uint32_t cur = fn->preds[po];
                        for (uint32_t p = 1u; p < pc; p += 1u)
                        {
                            uint32_t f1 = cur;
                            uint32_t f2 = fn->preds[po + p];
                            while (f1 != f2)
                            {
                                while (f1 > f2)
                                {
                                    BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
                                    f1 = dt->idom[f1];
                                }
                                while (f2 > f1)
                                {
                                    BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
                                    f2 = dt->idom[f2];
                                }
                            }
                            cur = f1;
                        }
                        dt->idom[bb] = cur;
                    }
                }
            }
            else
            {
                bool has_u = false;
                bool has_ue = false;
                uint32_t reach_cnt = 1u;
                for (uint32_t bb = 1u; bb < nb; bb += 1u)
                {
                    const uint32_t po = fn->blocks[bb].pred_off;
                    const uint32_t pc = fn->blocks[bb].pred_count;
                    BUSTER_WF_OPT_METRIC_ADD(dom_pred_scans, pc);
                    uint32_t cur = UINT32_MAX;
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        const uint32_t pred = fn->preds[po + p];
                        if (dt->idom[pred] != UINT32_MAX)
                        {
                            if (cur == UINT32_MAX)
                            {
                                cur = pred;
                            }
                            else
                            {
                                uint32_t f1 = cur;
                                uint32_t f2 = pred;
                                while (f1 != f2)
                                {
                                    while (f1 > f2)
                                    {
                                        BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
                                        f1 = dt->idom[f1];
                                    }
                                    while (f2 > f1)
                                    {
                                        BUSTER_WF_OPT_METRIC_ADD(dom_intersect_steps, 1u);
                                        f2 = dt->idom[f2];
                                    }
                                }
                                cur = f1;
                            }
                        }
                    }
                    dt->idom[bb] = cur;
                    if (cur == UINT32_MAX)
                    {
                        has_u = true;
                        if (fn->blocks[bb].succ_count != 0u)
                        {
                            has_ue = true;
                        }
                    }
                    else
                    {
                        reach_cnt += 1u;
                    }
                }
                dt->rpo_count = reach_cnt;
                *out_has_unreach = has_u;
                *out_has_unreach_edge = has_ue;
            }
            if (need_dom_children)
            {
                memset(dt->dom_head, 0xFF, (size_t)nb * sizeof(uint32_t));
                memset(dt->dom_next, 0xFF, (size_t)nb * sizeof(uint32_t));
                for (uint32_t bb = nb; bb > 1u; bb -= 1u)
                {
                    const uint32_t b = bb - 1u;
                    const uint32_t p = dt->idom[b];
                    if (p < nb && p != b)
                    {
                        dt->dom_next[b] = dt->dom_head[p];
                        dt->dom_head[p] = b;
                    }
                }
            }
            ok = true;
        }
    }
    return ok;
}

static bool wf_opt_compute_doms(WfOptIrArena* scratch, const WfOptFunc* fn, WfOptDomTree* dt)
{
    return wf_opt_compute_doms_ex(scratch, fn, dt, true);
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
        const uint32_t pcap = 32768u;
        const size_t pbytes = (size_t)pcap * 3u * sizeof(uint32_t);
        void* const p = mmap(NULL, pbytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED && p != NULL)
        {
            b->pers_gen_buf = (uint32_t*)p;
            b->pers_bb_cap = pcap;
            b->pers_gen = 0u;
            ok = true;
        }
        else
        {
            wf_opt_ir_arena_destroy(&b->scratch);
        }
    }
    return ok;
}

static void wf_opt_ssa_destroy(WfOptSsaBuilder* b)
{
    if (b->pers_gen_buf != NULL && b->pers_bb_cap != 0u)
    {
        (void)munmap(b->pers_gen_buf, (size_t)b->pers_bb_cap * 3u * sizeof(uint32_t));
    }
    wf_opt_ir_arena_destroy(&b->scratch);
    memset(b, 0, sizeof(*b));
}

// Non-zero for ops requiring wf_opt_ssa_note_special_cold (PARAM, CALL*, INDIRECT_BR, BLOCKADDR).
static const uint8_t wf_ir_op_special_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) \
    [WF_IR_OP_##name] = (((uint32_t)(traits) & WF_IR_TR_SPECIAL) != 0u ? 1u : 0u),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// Shared 64-byte zero dummy backing empty per-function auxiliary arrays (zero arena waste!).
static uint64_t wf_opt_empty_tbl[8];

// bit 0: remap op0; bit 1: also remap op1 & op2 (branchless!); bit 3: nonleaf call; bit 4: blockaddr; bit 5: ind_br.
static const uint8_t wf_ir_op_remap_tbl[WF_IR_OP_COUNT] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                       \
    [WF_IR_OP_##name] = (uint8_t)((((uint32_t)(traits) & WF_IR_TR_REMAP_OP0) != 0u ? 0x01u : 0u) |             \
                                  (((uint32_t)(traits) & WF_IR_TR_REMAP_OP12) != 0u ? 0x02u : 0u) |            \
                                  (((uint32_t)(traits) & WF_IR_TR_NONLEAF_CALL) != 0u ? 0x08u : 0u) |         \
                                  (((uint32_t)(traits) & WF_IR_TR_BLOCKADDR) != 0u ? 0x10u : 0u) |            \
                                  (((uint32_t)(traits) & WF_IR_TR_INDIRECT_BR) != 0u ? 0x20u : 0u)),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// Branchless unified operand remapper using id_map[0..nd-1] = draft, id_map[nd..nd+nr-1] = reads, id_map[sentinel] = NONE!
static inline __attribute__((always_inline)) uint32_t wf_opt_ssa_remap_bf(const uint32_t* id_map, uint32_t nd,
                                                                          uint32_t sentinel, uint32_t op)
{
    const uint32_t r_idx = nd + (op & ~BUSTER_WF_IR_SSA_READ_TAG);
    const uint32_t mapped_idx = (op & BUSTER_WF_IR_SSA_READ_TAG) != 0u ? r_idx : op;
    const uint32_t safe_idx = (op == BUSTER_WF_IR_VAL_NONE || mapped_idx >= sentinel) ? sentinel : mapped_idx;
    return id_map[safe_idx];
}

static inline uint8_t wf_opt_ssa_val_ty(const WfOptSsaBuilder* b, uint32_t id)
{
    return (id & BUSTER_WF_IR_SSA_READ_TAG) != 0u
               ? b->ssa_read_ty[id & ~BUSTER_WF_IR_SSA_READ_TAG]
               : b->draft_inst[id].ty;
}

// Fused zero-tail AVX-512 copy for inst[] + aux[] pairs + branch-free masked ramp fill (1 call per block!).
static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_copy_and_ramp(
    WfOptInst* dst_i, const WfOptInst* src_i, WfOptInstAux* dst_a, const WfOptInstAux* src_a,
    uint32_t* ramp_dst, uint32_t base, uint32_t cnt)
{
    const __m512i v_ramp = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m512i v_cur = _mm512_add_epi32(_mm512_set1_epi32((int)base), v_ramp);
    if (BUSTER_LIKELY(cnt <= 4u))
    {
        _mm512_storeu_si512((void*)dst_i, _mm512_loadu_si512((const void*)src_i));
        _mm512_storeu_si512((void*)dst_a, _mm512_loadu_si512((const void*)src_a));
        const __mmask16 km = (__mmask16)((1u << cnt) - 1u);
        _mm512_mask_storeu_epi32((void*)ramp_dst, km, v_cur);
    }
    else
    {
        uint32_t q = 0u;
        do
        {
            _mm512_storeu_si512((void*)(dst_i + q), _mm512_loadu_si512((const void*)(src_i + q)));
            _mm512_storeu_si512((void*)(dst_a + q), _mm512_loadu_si512((const void*)(src_a + q)));
            q += 4u;
        } while (q < cnt);
        const __m512i v_step = _mm512_set1_epi32(16);
        uint32_t k = 0u;
        do
        {
            const uint32_t rem = cnt - k;
            const __mmask16 km = rem >= 16u ? (__mmask16)0xFFFFu : (__mmask16)((1u << rem) - 1u);
            _mm512_mask_storeu_epi32((void*)(ramp_dst + k), km, v_cur);
            v_cur = _mm512_add_epi32(v_cur, v_step);
            k += 16u;
        } while (k < cnt);
    }
}

// AVX-512 SSA_READ_TAG-only flat operand patcher when draft_to_final[] is identity (4 insts / 2 cycles!).
static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_patch_reads_avx512(
    WfOptInst* insts, uint32_t inst_count, const uint32_t* read_to_final, uint32_t nr)
{
    uint32_t* const words = (uint32_t*)insts;
    const uint32_t total_words = inst_count * 4u;
    const __m512i v_top2 = _mm512_set1_epi32((int)UINT32_C(0xC0000000));
    const __m512i v_tag = _mm512_set1_epi32((int)BUSTER_WF_IR_SSA_READ_TAG);
    uint32_t w = 0u;
    while (w + 16u <= total_words)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(words + w));
        uint32_t m = (uint32_t)_mm512_cmpeq_epi32_mask(_mm512_and_si512(v, v_top2), v_tag) & 0xEEEEu;
        while (m != 0u)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(m);
            m &= m - 1u;
            const uint32_t ri = words[w + lane] & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (ri < nr)
            {
                words[w + lane] = read_to_final[ri];
            }
        }
        w += 16u;
    }
    while (w < total_words)
    {
        for (uint32_t lane = 1u; lane < 4u; lane += 1u)
        {
            const uint32_t op = words[w + lane];
            if ((op & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
            {
                const uint32_t ri = op & ~BUSTER_WF_IR_SSA_READ_TAG;
                if (ri < nr)
                {
                    words[w + lane] = read_to_final[ri];
                }
            }
        }
        w += 4u;
    }
}

// Inline AVX-512 16-byte-element copy (eliminates ~85K glibc memcpy PLT calls across sqlite3.c basic blocks!).
static inline __attribute__((always_inline)) void wf_opt_ssa_copy16_inline(void* dst, const void* src, uint32_t cnt)
{
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    uint32_t rem = cnt;
    while (rem >= 4u)
    {
        _mm512_storeu_si512((void*)d, _mm512_loadu_si512((const void*)s));
        d += 64u;
        s += 64u;
        rem -= 4u;
    }
    while (rem != 0u)
    {
        _mm_storeu_si128((__m128i*)d, _mm_loadu_si128((const __m128i*)s));
        d += 16u;
        s += 16u;
        rem -= 1u;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_alloc_slab_cold(WfOptSsaBuilder* b, uint32_t max_blocks,
                                                                 uint32_t max_insts, uint32_t max_vars)
{
    bool ok = false;
    wf_opt_ir_arena_reset(&b->scratch);
    b->slab_end_used = 0u;
    b->slab_block_cap = 0u;
    b->slab_draft_cap = 0u;
    b->slab_var_cap = 0u;

    uint32_t bcap = max_blocks < 64u ? 64u : max_blocks;
    uint32_t dcap = max_insts < 256u ? 256u : max_insts;
    uint32_t vcap = max_vars < 64u ? 64u : max_vars;
    if (b->scratch.cap >= (UINT64_C(32) << 20))
    {
        if (bcap < 2048u)
        {
            bcap = 2048u;
        }
        if (dcap < 32768u)
        {
            dcap = 32768u;
        }
        if (vcap < 2048u)
        {
            vcap = 2048u;
        }
    }
    b->block_cap = bcap;
    b->draft_cap = dcap;
    b->var_cap = vcap;
    b->ssa_read_cap = dcap;
    b->write_cap = dcap;
    b->call_arg_cap = dcap;
    b->switch_case_cap = bcap * 4u + 128u;
    b->ind_target_cap = bcap * 4u + 128u;
    b->const_pool_cap = (dcap >> 4) + 256u;

    b->vars = (WfOptSsaVar*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->var_cap * sizeof(WfOptSsaVar), 64u);
    b->draft_inst = (WfOptInst*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->draft_cap + 8u) * sizeof(WfOptInst), 64u);
    b->draft_aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->draft_cap + 8u) * sizeof(WfOptInstAux), 64u);
    b->draft_next = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->draft_cap * sizeof(uint32_t), 64u);
    b->bb_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_tail = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_count = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_flags = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_contig = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap, 64u);
    b->bb_direct_phi_cnt = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap, 64u);
    b->bb_read_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->bb_write_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->block_cap * sizeof(uint32_t), 64u);
    b->ssa_read_ty = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap, 64u);
    b->ssa_read_var = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap * sizeof(uint32_t), 64u);
    b->ssa_read_next = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ssa_read_cap * sizeof(uint32_t), 64u);
    b->writes = (WfOptSsaWriteRec*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->write_cap * sizeof(WfOptSsaWriteRec), 64u);
    b->call_args = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->call_arg_cap * sizeof(uint32_t), 64u);
    b->switch_cases =
        (WfOptSwitchCase*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->switch_case_cap * sizeof(WfOptSwitchCase), 64u);
    b->ind_targets =
        (WfOptIndTarget*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->ind_target_cap * sizeof(WfOptIndTarget), 64u);
    b->const_pool =
        (WfOptConst128*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)b->const_pool_cap * sizeof(WfOptConst128), 64u);
    if (b->vars != NULL && b->draft_inst != NULL && b->draft_aux != NULL && b->draft_next != NULL &&
        b->bb_head != NULL && b->bb_tail != NULL && b->bb_count != NULL && b->bb_flags != NULL &&
        b->bb_contig != NULL && b->bb_direct_phi_cnt != NULL && b->bb_read_head != NULL && b->bb_write_head != NULL &&
        b->ssa_read_ty != NULL && b->ssa_read_var != NULL && b->ssa_read_next != NULL && b->writes != NULL &&
        b->call_args != NULL && b->switch_cases != NULL && b->ind_targets != NULL && b->const_pool != NULL)
    {
        if (b->scratch.used * 2u <= b->scratch.cap)
        {
            b->slab_end_used = b->scratch.used;
            b->slab_block_cap = bcap;
            b->slab_draft_cap = dcap;
            b->slab_var_cap = vcap;
        }
        ok = true;
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_begin_func(WfOptSsaBuilder* b, uint32_t max_blocks, uint32_t max_insts, uint32_t max_vars)
{
    bool ok = true;
    b->var_count = 0u;
    b->draft_count = 0u;
    b->block_count = 0u;
    b->ssa_read_count = 0u;
    b->write_count = 0u;
    b->call_arg_count = 0u;
    b->switch_case_count = 0u;
    b->ind_target_count = 0u;
    b->const_pool_count = 0u;
    b->cur_bb = 0u;
    b->cur_bb_epoch = 1u;
    b->last_emit_bb = 0u;
    b->bb0_param_count = 0u;
    b->call_site_count = 0u;
    b->all_contig_in_order = true;
    b->cur_bb_contig = false;
    b->has_ind_br = false;
    b->has_addr_bb = false;

    if (BUSTER_LIKELY(b->slab_end_used != 0u && max_blocks <= b->slab_block_cap &&
                      max_insts <= b->slab_draft_cap && max_vars <= b->slab_var_cap))
    {
        b->scratch.used = b->slab_end_used;
    }
    else
    {
        ok = wf_opt_ssa_alloc_slab_cold(b, max_blocks, max_insts, max_vars);
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_HOT uint32_t wf_opt_ssa_new_block(WfOptSsaBuilder* b)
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
        b->bb_contig[bb] = 1u;
        b->bb_direct_phi_cnt[bb] = 0u;
        b->bb_read_head[bb] = UINT32_MAX;
        b->bb_write_head[bb] = UINT32_MAX;
    }
    return bb;
}

static BUSTER_WF_COLD void wf_opt_ssa_restore_reentered_bb_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    const uint32_t ep = b->cur_bb_epoch;
    for (uint32_t wi = b->bb_write_head[bb]; wi != UINT32_MAX; wi = b->writes[wi].next_in_bb)
    {
        WfOptSsaVar* const v = &b->vars[b->writes[wi].var_id];
        v->cur_bb_gen = ep;
        v->cur_bb_val = b->writes[wi].val_inst;
        v->last_write_epoch = ep;
        v->last_write_ev = wi;
    }
}

static BUSTER_WF_COLD void wf_opt_ssa_materialize_links_cold(WfOptSsaBuilder* b, uint32_t bb)
{
    if (b->bb_contig[bb] != 0u)
    {
        const uint32_t cnt = b->bb_count[bb];
        if (cnt != 0u)
        {
            const uint32_t h = b->bb_head[bb];
            for (uint32_t i = 0u; i + 1u < cnt; i += 1u)
            {
                b->draft_next[h + i] = h + i + 1u;
            }
            b->draft_next[h + cnt - 1u] = UINT32_MAX;
        }
        b->bb_contig[bb] = 0u;
    }
    if (bb == b->cur_bb)
    {
        b->cur_bb_contig = false;
    }
    b->all_contig_in_order = false;
}

static BUSTER_WF_OPT_SSA_HOT void wf_opt_ssa_set_block(WfOptSsaBuilder* b, uint32_t bb)
{
    b->cur_bb = bb;
    b->cur_bb_epoch += 1u;
    if (BUSTER_LIKELY(bb < b->block_count))
    {
        if (BUSTER_UNLIKELY(b->bb_write_head[bb] != UINT32_MAX))
        {
            wf_opt_ssa_restore_reentered_bb_cold(b, bb);
        }
        if (BUSTER_LIKELY(b->bb_contig[bb] != 0u))
        {
            if (BUSTER_LIKELY(b->bb_count[bb] == 0u))
            {
                b->bb_head[bb] = b->draft_count;
                if (BUSTER_UNLIKELY(bb < b->last_emit_bb))
                {
                    b->all_contig_in_order = false;
                }
                b->last_emit_bb = bb;
                b->cur_bb_contig = true;
            }
            else if (b->bb_tail[bb] + 1u == b->draft_count)
            {
                b->cur_bb_contig = true;
            }
            else
            {
                b->cur_bb_contig = false;
            }
        }
        else
        {
            b->cur_bb_contig = false;
        }
    }
    else
    {
        b->cur_bb_contig = false;
    }
}

static BUSTER_WF_COLD void wf_opt_ssa_note_special_cold(WfOptSsaBuilder* b, uint32_t bb, uint8_t op, uint16_t flags,
                                                        uint64_t imm_u64)
{
    if (((uint32_t)(op - WF_IR_OP_CALL) <= 3u) || ((flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u))
    {
        b->call_site_count += 1u;
    }
    else if (op == WF_IR_OP_INDIRECT_BR)
    {
        b->has_ind_br = true;
    }
    else if (op == WF_IR_OP_BLOCKADDR)
    {
        b->has_addr_bb = true;
        const uint32_t tbb = wf_ir_aux_lo(imm_u64);
        if (tbb < b->block_count)
        {
            b->bb_flags[tbb] |= BUSTER_WF_BB_ADDR_TAKEN;
        }
    }
    else if (bb == 0u && op == WF_IR_OP_PARAM)
    {
        if (b->bb_count[0] != b->bb0_param_count)
        {
            wf_opt_ssa_materialize_links_cold(b, 0u);
        }
        b->bb0_param_count += 1u;
    }
}

static __attribute__((noinline)) uint32_t wf_opt_ssa_emit_in_bb(WfOptSsaBuilder* b, uint32_t bb, uint8_t op, uint8_t ty,
                                                                uint16_t flags, uint32_t op0, uint32_t op1, uint32_t op2,
                                                                uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (bb < b->block_count && b->draft_count < b->draft_cap)
    {
        id = b->draft_count;
        b->draft_count += 1u;
        WfOptInst* const di = &b->draft_inst[id];
        WfOptInstAux* const da = &b->draft_aux[id];
        di->op = op;
        di->ty = ty;
        di->flags = flags;
        di->op0 = op0;
        di->op1 = op1;
        di->op2 = op2;
        da->imm_u64 = imm_u64;
        da->alias_id = alias_id;
        da->meta = meta;
        b->draft_next[id] = UINT32_MAX;
        if (BUSTER_UNLIKELY((wf_ir_op_special_tbl[op] | (flags & BUSTER_WF_IR_F_IMPLICIT_HELPER)) != 0u))
        {
            wf_opt_ssa_note_special_cold(b, bb, op, flags, imm_u64);
        }
        const uint32_t tail = b->bb_tail[bb];
        if (tail == UINT32_MAX)
        {
            if (bb < b->last_emit_bb)
            {
                b->all_contig_in_order = false;
            }
            b->last_emit_bb = bb;
            b->bb_head[bb] = id;
            b->bb_tail[bb] = id;
        }
        else if (bb == 0u && !wf_ir_op_is_terminator(op) && wf_ir_op_is_terminator(b->draft_inst[tail].op))
        {
            // Hoist non-terminators (e.g. entry-block ALLOCA) right BEFORE bb0's existing terminator!
            wf_opt_ssa_materialize_links_cold(b, 0u);
            if (b->bb_head[0] == tail)
            {
                b->draft_next[id] = tail;
                b->bb_head[0] = id;
            }
            else
            {
                uint32_t prev = b->bb_head[0];
                while (prev != UINT32_MAX && b->draft_next[prev] != tail)
                {
                    prev = b->draft_next[prev];
                }
                if (prev != UINT32_MAX)
                {
                    b->draft_next[prev] = id;
                    b->draft_next[id] = tail;
                }
                else
                {
                    b->draft_next[tail] = id;
                    b->bb_tail[0] = id;
                }
            }
        }
        else
        {
            if (id != tail + 1u)
            {
                wf_opt_ssa_materialize_links_cold(b, bb);
                b->draft_next[tail] = id;
            }
            else if (b->bb_contig[bb] == 0u)
            {
                b->draft_next[tail] = id;
            }
            b->bb_tail[bb] = id;
        }
        b->bb_count[bb] += 1u;
        if (bb != b->cur_bb && b->cur_bb < b->block_count)
        {
            if (b->bb_count[b->cur_bb] == 0u)
            {
                b->bb_head[b->cur_bb] = b->draft_count;
            }
            else
            {
                b->cur_bb_contig = false;
            }
        }
    }
    return id;
}

static BUSTER_WF_COLD void wf_opt_ssa_emit_link_cold(WfOptSsaBuilder* b, uint32_t bb, uint32_t dc)
{
    const uint32_t tail = b->bb_tail[bb];
    b->draft_next[dc] = UINT32_MAX;
    if (tail == UINT32_MAX)
    {
        if (bb < b->last_emit_bb)
        {
            b->all_contig_in_order = false;
        }
        b->last_emit_bb = bb;
        b->bb_head[bb] = dc;
    }
    else
    {
        if (b->bb_contig[bb] != 0u)
        {
            wf_opt_ssa_materialize_links_cold(b, bb);
        }
        b->draft_next[tail] = dc;
    }
    b->bb_tail[bb] = dc;
    b->bb_count[bb] += 1u;
}

// Fast-path hot emitter into cur_bb: zero tail branch & zero draft_next writes on 99.5% of blocks!
static inline uint32_t wf_opt_ssa_emit(
    WfOptSsaBuilder* b, uint8_t op, uint8_t ty, uint16_t flags,
    uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64, uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const uint32_t bb = b->cur_bb;
    const uint32_t dc = b->draft_count;
    if (BUSTER_LIKELY(bb < b->block_count && dc < b->draft_cap))
    {
        id = dc;
        b->draft_count = dc + 1u;
        WfOptInst* const di = &b->draft_inst[dc];
        WfOptInstAux* const da = &b->draft_aux[dc];
        di->op = op;
        di->ty = ty;
        di->flags = flags;
        di->op0 = op0;
        di->op1 = op1;
        di->op2 = op2;
        da->imm_u64 = imm_u64;
        da->alias_id = alias_id;
        da->meta = meta;
        if (BUSTER_UNLIKELY((wf_ir_op_special_tbl[op] | (flags & BUSTER_WF_IR_F_IMPLICIT_HELPER)) != 0u))
        {
            wf_opt_ssa_note_special_cold(b, bb, op, flags, imm_u64);
        }
        if (BUSTER_LIKELY(b->cur_bb_contig))
        {
            b->bb_tail[bb] = dc;
            b->bb_count[bb] += 1u;
        }
        else
        {
            wf_opt_ssa_emit_link_cold(b, bb, dc);
        }
    }
    return id;
}

// Direct 2-predecessor PHI2 emitter for structured joins (&&, ||, ?:) with zero SSA variable / IDF overhead!
// Precondition: cur_bb is a fresh join block whose only two incoming edges are pred0_bb and pred1_bb (pred0_bb != pred1_bb).
static inline uint32_t wf_opt_ssa_emit_direct_phi2(WfOptSsaBuilder* b, uint8_t ty, uint32_t pred0_bb, uint32_t val0,
                                                   uint32_t pred1_bb, uint32_t val1)
{
    const uint32_t op0 = pred0_bb < pred1_bb ? val0 : val1;
    const uint32_t op1 = pred0_bb < pred1_bb ? val1 : val0;
    const uint32_t id = wf_opt_ssa_emit(b, WF_IR_OP_PHI2, ty, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    if (id != BUSTER_WF_IR_VAL_NONE && b->cur_bb < b->block_count)
    {
        b->bb_direct_phi_cnt[b->cur_bb] += 1u;
    }
    return id;
}

// AT, a multiple of 16 with ALIGN - 16 bytes to spare behind it, moved up to the next multiple of ALIGN, in block BB.
static uint32_t wf_opt_ssa_round_up(WfOptSsaBuilder* b, uint32_t bb, uint32_t at, uint32_t align)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    if (align > 16u && at != none)
    {
        const uint32_t from = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, 0u, at, none, none, 0u, 0u, 0u);
        const uint32_t room = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none, align - 16u, 0u, 0u);
        const uint32_t end = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ADD, WF_IR_TY_I64, 0u, from, room, none, 0u, 0u, 0u);
        const uint32_t mask = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, none, none, none, ~(uint64_t)(align - 1u), 0u, 0u);
        const uint32_t to = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_AND, WF_IR_TY_I64, 0u, end, mask, none, 0u, 0u, 0u);
        at = wf_opt_ssa_emit_in_bb(b, bb, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, to, none, none, 0u, 0u, 0u);
    }
    return at;
}

// SIZE bytes of the frame for the whole call, at a multiple of ALIGN. Returns their address, or VAL_NONE. The frame is aligned
// to 16 bytes, so an object that asks for more gets room to move up in, and an address that is rounded once, on entry.
static uint32_t wf_opt_ssa_emit_stack(WfOptSsaBuilder* b, uint32_t size, uint16_t align)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t slack = align > 16u ? align - 16u : 0u;
    const uint16_t al = align > 16u ? 16u : align;
    const uint32_t at = wf_opt_ssa_emit_in_bb(b, 0u, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, none, none, none,
                                              wf_ir_aux_pack(size + slack, (uint32_t)al), 0u, wf_ir_meta_pack(al, 0u));
    return wf_opt_ssa_round_up(b, 0u, at, align);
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
            alloca_id = wf_opt_ssa_emit_stack(b, sz, al);
            ok = (alloca_id != BUSTER_WF_IR_VAL_NONE);
        }
        if (ok)
        {
            var_id = b->var_count;
            b->var_count += 1u;
            WfOptSsaVar* const v = &b->vars[var_id];
            v->ir_ty = ir_ty;
            v->is_stack_homed = stack_homed ? 1u : 0u;
            v->has_cross_bb_read = 0u;
            v->read_before_def_bb0 = 0u;
            v->align = al;
            v->pad_v2 = 0u;
            v->size_bytes = sz;
            v->alloca_inst = alloca_id;
            v->max_read_bb = 0u;
            v->def_count = 0u;
            v->last_def_bb = BUSTER_WF_IR_BB_NONE;
            v->last_def_val = BUSTER_WF_IR_VAL_NONE;
            v->cur_bb_gen = 0u;
            v->cur_bb_val = BUSTER_WF_IR_VAL_NONE;
            v->last_write_epoch = 0u;
            v->last_write_ev = UINT32_MAX;
        }
    }
    return var_id;
}

static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_write_var(WfOptSsaBuilder* b, uint32_t var_id, uint32_t val_inst, uint16_t mem_flags, uint32_t alias_id)
{
    bool ok = false;
    const bool valid_val = (val_inst < b->draft_count) ||
                           ((val_inst & BUSTER_WF_IR_SSA_READ_TAG) != 0u &&
                            (val_inst & ~BUSTER_WF_IR_SSA_READ_TAG) < b->ssa_read_count);
    if (BUSTER_LIKELY(var_id < b->var_count && valid_val))
    {
        WfOptSsaVar* const v = &b->vars[var_id];
        if (v->is_stack_homed != 0u)
        {
            const uint32_t st = wf_opt_ssa_emit(b, WF_IR_OP_STORE, WF_IR_TY_VOID, mem_flags,
                                                v->alloca_inst, val_inst, BUSTER_WF_IR_VAL_NONE,
                                                0u, alias_id, wf_ir_meta_pack(v->align, 0u));
            ok = (st != BUSTER_WF_IR_VAL_NONE);
        }
        else if (v->last_write_epoch == b->cur_bb_epoch)
        {
            // Intra-block dedup: overwrite existing write record in-place (zero extra write/undo traffic!).
            b->writes[v->last_write_ev].val_inst = val_inst;
            v->last_def_val = val_inst;
            v->cur_bb_val = val_inst;
            ok = true;
        }
        else if (BUSTER_LIKELY(b->write_count < b->write_cap))
        {
            const uint32_t bb = b->cur_bb;
            const uint32_t rec_idx = b->write_count;
            b->write_count = rec_idx + 1u;
            WfOptSsaWriteRec* const wr = &b->writes[rec_idx];
            wr->bb = bb;
            wr->var_id = var_id;
            wr->val_inst = val_inst;
            wr->next_in_bb = b->bb_write_head[bb];
            b->bb_write_head[bb] = rec_idx;

            v->def_count += 1u;
            v->last_def_bb = bb;
            v->last_def_val = val_inst;
            v->cur_bb_gen = b->cur_bb_epoch;
            v->cur_bb_val = val_inst;
            v->last_write_epoch = b->cur_bb_epoch;
            v->last_write_ev = rec_idx;
            ok = true;
        }
    }
    return ok;
}

static BUSTER_WF_OPT_SSA_HOT uint32_t wf_opt_ssa_read_var(WfOptSsaBuilder* b, uint32_t var_id, uint16_t mem_flags, uint32_t alias_id)
{
    uint32_t val = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(var_id < b->var_count))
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
            // Fast path: intra-block def OR cached cross-BB read dominates this read -> direct SSA value!
            val = v->cur_bb_val;
        }
        else if (BUSTER_LIKELY(b->ssa_read_count < b->ssa_read_cap))
        {
            const uint32_t bb = b->cur_bb;
            const uint32_t ridx = b->ssa_read_count;
            b->ssa_read_count = ridx + 1u;
            b->ssa_read_ty[ridx] = v->ir_ty;
            b->ssa_read_var[ridx] = var_id;
            b->ssa_read_next[ridx] = b->bb_read_head[bb];
            b->bb_read_head[bb] = ridx;
            v->has_cross_bb_read = 1u;
            if (bb > v->max_read_bb)
            {
                v->max_read_bb = bb;
            }
            if (bb == 0u && v->def_count == 0u)
            {
                v->read_before_def_bb0 = 1u;
            }
            val = BUSTER_WF_IR_SSA_READ_TAG | ridx;
            v->cur_bb_gen = b->cur_bb_epoch;
            v->cur_bb_val = val;
        }
    }
    return val;
}

// Helper: remap one operand through draft_to_final[] or read_to_final[] in O(1).
static inline uint32_t wf_opt_ssa_remap_op(const uint32_t* dmap, uint32_t nd, const uint32_t* rmap, uint32_t nr, uint32_t op)
{
    uint32_t out = op;
    if (op != BUSTER_WF_IR_VAL_NONE)
    {
        if ((op & BUSTER_WF_IR_SSA_READ_TAG) != 0u)
        {
            const uint32_t ri = op & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (ri < nr)
            {
                out = rmap[ri];
            }
        }
        else if (op < nd)
        {
            out = dmap[op];
        }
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
    uint32_t in0;
    uint32_t in1;
};

typedef struct WfOptTermFix WfOptTermFix;
struct WfOptTermFix
{
    uint32_t bb;
    uint32_t op1;
    uint32_t op2;
};

// Helper: copy finalized parameter signature & symbol metadata for wf_opt_ssa_finalize.
static void wf_opt_ssa_finish_sym(WfOptModule* mod, WfOptFunc* fn, uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
                                  uint32_t fn_flags, const uint8_t* param_tys, const uint32_t* param_agg_sizes,
                                  uint32_t param_count)
{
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
    fsym->flags |= BUSTER_WF_IR_SYM_SIGNATURE_KNOWN;
    fsym->param_off = fn->param_off;
    fsym->param_count = param_count;
    fsym->is_variadic = (fn_flags & BUSTER_WF_IR_FN_VARIADIC) != 0u ? 1u : 0u;
    if ((fn_flags & BUSTER_WF_IR_FN_STATIC) != 0u)
    {
        fsym->flags |= BUSTER_WF_IR_SYM_STATIC;
    }
}

static BUSTER_WF_OPT_SSA_COLD_OZ bool wf_opt_ssa_finalize_single_bb_slow(
    WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn, uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
    uint32_t fn_flags, const uint8_t* param_tys, const uint32_t* param_agg_sizes, uint32_t param_count)
{
    bool ok = false;
    const uint32_t nd = b->draft_count;
    const uint32_t nv = b->var_count;
    const uint32_t nr = b->ssa_read_count;
    const uint32_t real_inst_count = b->bb_count[0];
    uint32_t* const draft_to_final =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nd + 1u) * sizeof(uint32_t), 64u);
    uint32_t* const read_to_final =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
    uint32_t* const cur_val =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nv + 1u) * sizeof(uint32_t), 64u);
    uint8_t* const needs_undef =
        (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(nv + 1u), 64u);

    if (draft_to_final != NULL && read_to_final != NULL && cur_val != NULL && needs_undef != NULL)
    {
        uint32_t undef_needed = 0u;
        // By theorem, every SSA_READ in bb0 strictly precedes any SSA_WRITE in bb0 -> needs UNDEF!
        for (uint32_t r = b->bb_read_head[0]; r != UINT32_MAX; r = b->ssa_read_next[r])
        {
            const uint32_t v = b->ssa_read_var[r];
            if (v < nv && needs_undef[v] == 0u)
            {
                needs_undef[v] = 1u;
                undef_needed += 1u;
            }
        }
        const uint32_t max_final = real_inst_count + undef_needed + 1u;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, sizeof(WfOptBlock), 16u);
        fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInst), 16u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInstAux), 16u);
        fn->preds = (uint32_t*)wf_opt_empty_tbl;
        fn->succs = (uint32_t*)wf_opt_empty_tbl;
        fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
        fn->call_args = b->call_arg_count == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
        fn->switch_cases = (WfOptSwitchCase*)wf_opt_empty_tbl;
        fn->ind_targets = (WfOptIndTarget*)wf_opt_empty_tbl;
        fn->const_pool = b->const_pool_count == 0u
                             ? (WfOptConst128*)wf_opt_empty_tbl
                             : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                   &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);

        if (fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->preds != NULL && fn->succs != NULL &&
            fn->phi_args != NULL && fn->call_args != NULL && fn->switch_cases != NULL && fn->ind_targets != NULL &&
            fn->const_pool != NULL)
        {
            memset(cur_val, 0xFF, (size_t)(nv + 1u) * sizeof(uint32_t));
            if (b->bb_contig[0] != 0u)
            {
                wf_opt_ssa_materialize_links_cold(b, 0u);
            }
            uint32_t out_i = 0u;
            for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
            {
                if (b->draft_inst[di].op == WF_IR_OP_PARAM)
                {
                    draft_to_final[di] = out_i;
                    fn->insts[out_i] = b->draft_inst[di];
                    fn->aux[out_i] = b->draft_aux[di];
                    out_i += 1u;
                }
            }
            for (uint32_t v = 0u; v < nv; v += 1u)
            {
                if (needs_undef[v] != 0u)
                {
                    cur_val[v] = out_i;
                    WfOptInst* const ui = &fn->insts[out_i];
                    WfOptInstAux* const ua = &fn->aux[out_i];
                    ui->op = WF_IR_OP_UNDEF;
                    ui->ty = b->vars[v].ir_ty;
                    ui->flags = 0u;
                    ui->op0 = BUSTER_WF_IR_VAL_NONE;
                    ui->op1 = BUSTER_WF_IR_VAL_NONE;
                    ui->op2 = BUSTER_WF_IR_VAL_NONE;
                    ua->imm_u64 = 0u;
                    ua->alias_id = 0u;
                    ua->meta = 0u;
                    out_i += 1u;
                }
            }
            for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
            {
                if (b->draft_inst[di].op != WF_IR_OP_PARAM)
                {
                    draft_to_final[di] = out_i;
                    fn->insts[out_i] = b->draft_inst[di];
                    fn->aux[out_i] = b->draft_aux[di];
                    out_i += 1u;
                }
            }
            for (uint32_t r = b->bb_read_head[0]; r != UINT32_MAX; r = b->ssa_read_next[r])
            {
                read_to_final[r] = cur_val[b->ssa_read_var[r]];
            }
            uint32_t calls = 0u;
            bool has_addr_bb = (b->bb_flags[0] & BUSTER_WF_BB_ADDR_TAKEN) != 0u;
            for (uint32_t fi = 0u; fi < out_i; fi += 1u)
            {
                WfOptInst* const inst = &fn->insts[fi];
                const uint8_t rm = wf_ir_op_remap_tbl[inst->op];
                if ((rm & 0x02u) != 0u)
                {
                    inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op0);
                    inst->op1 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op1);
                    inst->op2 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op2);
                }
                else if ((rm & 0x01u) != 0u)
                {
                    inst->op0 = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, inst->op0);
                }
                if (((rm & 0x08u) != 0u) || ((inst->flags & BUSTER_WF_IR_F_IMPLICIT_HELPER) != 0u))
                {
                    calls += 1u;
                }
                if ((rm & 0x10u) != 0u)
                {
                    has_addr_bb = true;
                    fn->blocks[0].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                }
            }
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = out_i;
            fn->blocks[0].dom_parent = 0u;
            fn->blocks[0].flags |= b->bb_flags[0];
            fn->block_count = 1u;
            fn->block_cap = 1u;
            fn->inst_count = out_i;
            fn->inst_cap = max_final;
            fn->pred_cap = 1u;
            fn->succ_cap = 1u;
            fn->phi_arg_cap = 1u;
            fn->call_arg_count = b->call_arg_count;
            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
            for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
            {
                fn->call_args[i] = wf_opt_ssa_remap_op(draft_to_final, nd, read_to_final, nr, b->call_args[i]);
            }
            fn->switch_case_cap = 1u;
            fn->ind_target_cap = 1u;
            fn->const_pool_count = b->const_pool_count;
            fn->const_pool_cap = b->const_pool_count == 0u ? 1u : b->const_pool_count;
            if (b->const_pool_count != 0u)
            {
                memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
            }
            fn->call_site_count = calls;
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
            fn->flags &= ~(BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
            if (has_addr_bb)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
            if (calls == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_LEAF;
            }
            else
            {
                fn->flags &= ~BUSTER_WF_IR_FN_LEAF;
            }
            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);
            ok = true;
        }
    }
    return ok;
}

// Fast 1-pass finalizer for single-block functions (nb == 1, RET/UNREACHABLE terminator): zero CFG/dom/DF/Tarjan work!
static BUSTER_WF_OPT_SSA_OS bool wf_opt_ssa_finalize_single_bb(WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn,
                                                                uint32_t fn_idx, uint32_t sym_id, uint8_t ret_ty,
                                                                uint32_t fn_flags, const uint8_t* param_tys,
                                                                const uint32_t* param_agg_sizes, uint32_t param_count)
{
    bool ok = false;
    const uint32_t nr = b->ssa_read_count;
    const uint32_t real_inst_count = b->bb_count[0];

    if (BUSTER_LIKELY(nr == 0u && b->bb_contig[0] != 0u))
    {
        const uint32_t max_final = real_inst_count + 1u;
        fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, sizeof(WfOptBlock), 16u);
        fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInst), 16u);
        fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)max_final * sizeof(WfOptInstAux), 16u);
        fn->preds = (uint32_t*)wf_opt_empty_tbl;
        fn->succs = (uint32_t*)wf_opt_empty_tbl;
        fn->phi_args = (uint32_t*)wf_opt_empty_tbl;
        fn->call_args = b->call_arg_count == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
        fn->switch_cases = (WfOptSwitchCase*)wf_opt_empty_tbl;
        fn->ind_targets = (WfOptIndTarget*)wf_opt_empty_tbl;
        fn->const_pool = b->const_pool_count == 0u
                             ? (WfOptConst128*)wf_opt_empty_tbl
                             : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                   &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);
        if (fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->preds != NULL && fn->succs != NULL &&
            fn->phi_args != NULL && fn->call_args != NULL && fn->switch_cases != NULL && fn->ind_targets != NULL &&
            fn->const_pool != NULL)
        {
            const uint32_t first = b->bb_head[0];
            if (real_inst_count != 0u)
            {
                wf_opt_ssa_copy16_inline(fn->insts, b->draft_inst + first, real_inst_count);
                wf_opt_ssa_copy16_inline(fn->aux, b->draft_aux + first, real_inst_count);
            }
            if (b->call_arg_count != 0u)
            {
                memcpy(fn->call_args, b->call_args, (size_t)b->call_arg_count * sizeof(uint32_t));
            }
            if (b->const_pool_count != 0u)
            {
                memcpy(fn->const_pool, b->const_pool, (size_t)b->const_pool_count * sizeof(WfOptConst128));
            }
            const uint32_t calls = b->call_site_count;
            const bool has_addr_bb = b->has_addr_bb || ((b->bb_flags[0] & BUSTER_WF_BB_ADDR_TAKEN) != 0u);
            fn->blocks[0].inst_off = 0u;
            fn->blocks[0].inst_count = real_inst_count;
            fn->blocks[0].dom_parent = 0u;
            fn->blocks[0].flags |= b->bb_flags[0];
            fn->block_count = 1u;
            fn->block_cap = 1u;
            fn->inst_count = real_inst_count;
            fn->inst_cap = max_final;
            fn->pred_cap = 1u;
            fn->succ_cap = 1u;
            fn->phi_arg_cap = 1u;
            fn->call_arg_count = b->call_arg_count;
            fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
            fn->switch_case_cap = 1u;
            fn->ind_target_cap = 1u;
            fn->const_pool_count = b->const_pool_count;
            fn->const_pool_cap = b->const_pool_count == 0u ? 1u : b->const_pool_count;
            fn->call_site_count = calls;
            fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
            fn->flags &= ~(BUSTER_WF_IR_FN_HAS_IRREDUCIBLE | BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
            if (has_addr_bb)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
            if (calls == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_LEAF;
            }
            else
            {
                fn->flags &= ~BUSTER_WF_IR_FN_LEAF;
            }
            wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);
            ok = true;
        }
    }
    else
    {
        ok = wf_opt_ssa_finalize_single_bb_slow(b, mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys,
                                                param_agg_sizes, param_count);
    }
    return ok;
}

// Direct CFG builder straight from b->draft_inst[b->bb_tail[bb]] into fn->blocks/preds/succs + succ_edge_ord[] + term_fix[]!
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_build_cfg_direct(WfOptSsaBuilder* b, WfOptModule* mod, WfOptFunc* fn,
                                                                  bool* out_all_forward, bool* out_any_zero_pred,
                                                                  uint32_t** out_succ_eord, WfOptTermFix** out_term_fix,
                                                                  uint32_t* out_term_fix_cnt)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    bool all_fwd = true;
    bool any_zp = false;
    uint32_t* succ_eord = NULL;
    WfOptTermFix* tfix = NULL;
    uint32_t tfix_cnt = 0u;
    fn->blocks = (WfOptBlock*)wf_opt_ir_arena_zalloc(&mod->arena, (size_t)nb * sizeof(WfOptBlock), 16u);
    if (fn->blocks != NULL)
    {
        ok = true;
        uint32_t total_edges = 0u;
        uint32_t cond_or_tbl_cnt = 0u;
        for (uint32_t bb = 0u; bb < nb && ok; bb += 1u)
        {
            const uint32_t tail = b->bb_tail[bb];
            if (tail == UINT32_MAX)
            {
                ok = false;
                break;
            }
            const WfOptInst* const t = &b->draft_inst[tail];
            const WfOptInstAux* const ta = &b->draft_aux[tail];
            uint32_t ns = 0u;
            if (t->op == WF_IR_OP_BR)
            {
                ns = 1u;
                const uint32_t dst = wf_ir_aux_lo(ta->imm_u64);
                if (dst >= nb)
                {
                    ok = false;
                }
                else
                {
                    if (dst <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[dst].pred_count += 1u;
                }
            }
            else if (t->op == WF_IR_OP_COND_BR)
            {
                ns = 2u;
                cond_or_tbl_cnt += 1u;
                if (t->op1 >= nb || t->op2 >= nb)
                {
                    ok = false;
                }
                else
                {
                    if (t->op1 <= bb || t->op2 <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[t->op1].pred_count += 1u;
                    fn->blocks[t->op2].pred_count += 1u;
                }
            }
            else if (t->op == WF_IR_OP_RET || t->op == WF_IR_OP_UNREACHABLE)
            {
                ns = 0u;
            }
            else if (t->op == WF_IR_OP_BR_TABLE)
            {
                const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                ns = 1u + cnt;
                cond_or_tbl_cnt += 1u;
                if (t->op1 >= nb || off + cnt > b->switch_case_count)
                {
                    ok = false;
                }
                else
                {
                    if (t->op1 <= bb)
                    {
                        all_fwd = false;
                    }
                    fn->blocks[t->op1].pred_count += 1u;
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        const uint32_t dst = b->switch_cases[off + k].target_bb;
                        if (dst >= nb)
                        {
                            ok = false;
                            break;
                        }
                        if (dst <= bb)
                        {
                            all_fwd = false;
                        }
                        fn->blocks[dst].pred_count += 1u;
                    }
                }
            }
            else if (t->op == WF_IR_OP_INDIRECT_BR)
            {
                const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                ns = cnt;
                if (off + cnt > b->ind_target_count)
                {
                    ok = false;
                }
                else
                {
                    for (uint32_t k = 0u; k < cnt; k += 1u)
                    {
                        const uint32_t dst = b->ind_targets[off + k].target_bb;
                        if (dst >= nb)
                        {
                            ok = false;
                            break;
                        }
                        if (dst <= bb)
                        {
                            all_fwd = false;
                        }
                        fn->blocks[dst].pred_count += 1u;
                    }
                }
            }
            else
            {
                ok = false;
            }
            fn->blocks[bb].succ_count = ns;
            total_edges += ns;
        }
        BUSTER_WF_OPT_METRIC_ADD(cfg_edges_walked, total_edges);
        if (ok)
        {
            const uint32_t alloc_e = total_edges == 0u ? 1u : total_edges;
            fn->preds = total_edges == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_edges * sizeof(uint32_t), 16u);
            fn->succs = total_edges == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_edges * sizeof(uint32_t), 16u);
            succ_eord = total_edges == 0u
                            ? (uint32_t*)wf_opt_empty_tbl
                            : (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)total_edges * sizeof(uint32_t), 16u);
            tfix = cond_or_tbl_cnt == 0u
                       ? NULL
                       : (WfOptTermFix*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)cond_or_tbl_cnt * sizeof(WfOptTermFix), 16u);
            if (fn->preds == NULL || fn->succs == NULL || succ_eord == NULL || (cond_or_tbl_cnt != 0u && tfix == NULL))
            {
                ok = false;
            }
            else
            {
                fn->block_count = nb;
                fn->block_cap = nb;
                fn->pred_count = total_edges;
                fn->pred_cap = alloc_e;
                fn->succ_count = total_edges;
                fn->succ_cap = alloc_e;
                uint32_t poff = 0u;
                uint32_t soff = 0u;
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    if (bb != 0u && fn->blocks[bb].pred_count == 0u)
                    {
                        any_zp = true;
                    }
                    fn->blocks[bb].pred_off = poff;
                    poff += fn->blocks[bb].pred_count;
                    fn->blocks[bb].pred_count = 0u;
                    fn->blocks[bb].succ_off = soff;
                    soff += fn->blocks[bb].succ_count;
                }
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    const uint32_t tail = b->bb_tail[bb];
                    WfOptInst* const t = &b->draft_inst[tail];
                    WfOptInstAux* const ta = &b->draft_aux[tail];
                    const uint32_t so = fn->blocks[bb].succ_off;
                    if (t->op == WF_IR_OP_BR)
                    {
                        const uint32_t dst = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t ord = fn->blocks[dst].pred_count++;
                        fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                        fn->succs[so] = dst;
                        succ_eord[so] = ord;
                        ta->imm_u64 = wf_ir_aux_pack(dst, ord);
                    }
                    else if (t->op == WF_IR_OP_COND_BR)
                    {
                        const uint32_t d0 = t->op1;
                        const uint32_t d1 = t->op2;
                        const uint32_t o0 = fn->blocks[d0].pred_count++;
                        fn->preds[fn->blocks[d0].pred_off + o0] = bb;
                        fn->succs[so] = d0;
                        succ_eord[so] = o0;
                        const uint32_t o1 = fn->blocks[d1].pred_count++;
                        fn->preds[fn->blocks[d1].pred_off + o1] = bb;
                        fn->succs[so + 1u] = d1;
                        succ_eord[so + 1u] = o1;
                        ta->imm_u64 = wf_ir_aux_pack(o0, o1);
                        tfix[tfix_cnt++] = (WfOptTermFix){ bb, d0, d1 };
                    }
                    else if (t->op == WF_IR_OP_BR_TABLE)
                    {
                        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                        const uint32_t d0 = t->op1;
                        const uint32_t o0 = fn->blocks[d0].pred_count++;
                        fn->preds[fn->blocks[d0].pred_off + o0] = bb;
                        fn->succs[so] = d0;
                        succ_eord[so] = o0;
                        t->op2 = o0;
                        tfix[tfix_cnt++] = (WfOptTermFix){ bb, d0, o0 };
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            const uint32_t dst = b->switch_cases[off + k].target_bb;
                            const uint32_t ord = fn->blocks[dst].pred_count++;
                            fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                            fn->succs[so + 1u + k] = dst;
                            succ_eord[so + 1u + k] = ord;
                            b->switch_cases[off + k].edge_ord = ord;
                        }
                    }
                    else if (t->op == WF_IR_OP_INDIRECT_BR)
                    {
                        const uint32_t off = wf_ir_aux_lo(ta->imm_u64);
                        const uint32_t cnt = wf_ir_aux_hi(ta->imm_u64);
                        for (uint32_t k = 0u; k < cnt; k += 1u)
                        {
                            const uint32_t dst = b->ind_targets[off + k].target_bb;
                            const uint32_t ord = fn->blocks[dst].pred_count++;
                            fn->preds[fn->blocks[dst].pred_off + ord] = bb;
                            fn->succs[so + k] = dst;
                            succ_eord[so + k] = ord;
                            b->ind_targets[off + k].edge_ord = ord;
                        }
                    }
                }
            }
        }
    }
    *out_all_forward = all_fwd;
    *out_any_zero_pred = any_zp;
    *out_succ_eord = succ_eord;
    *out_term_fix = tfix;
    *out_term_fix_cnt = tfix_cnt;
    return ok;
}

// Data-parallel 64-var bitset DF+IDF (0 df_nodes, 0 wl_queue, 1 topological pass on forward DAGs!).
static BUSTER_WF_OPT_SSA_OS bool wf_opt_ssa_compute_df_idf_bitset64(
    WfOptSsaBuilder* b, const WfOptFunc* fn, const WfOptDomTree* dt, const uint8_t* var_is_complex, bool all_forward,
    uint32_t join_blocks, uint32_t complex_ssa_vars, uint32_t* bb_phi_head, uint32_t* bb_phi_cnt,
    WfOptPhiDraft** out_phis, uint32_t* out_phi_count, uint32_t* out_multi_phi_args, uint32_t* out_df_used)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    const uint64_t phi_upper = (uint64_t)complex_ssa_vars * (uint64_t)join_blocks + 64u;
    const size_t scratch_rem = b->scratch.cap > b->scratch.used ? (b->scratch.cap - b->scratch.used) : 0u;
    const uint64_t phi_budget = (uint64_t)(scratch_rem / 2u) / sizeof(WfOptPhiDraft);
    uint32_t max_phis = (uint32_t)(phi_upper < phi_budget ? phi_upper : phi_budget);
    if (max_phis < 64u)
    {
        max_phis = 64u;
    }

    WfOptPhiDraft* const phis =
        (WfOptPhiDraft*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)max_phis * sizeof(WfOptPhiDraft), 64u);
    const size_t tmp_mark = b->scratch.used;
    uint64_t* const def_or_phi = (uint64_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint64_t), 64u);
    uint64_t* const phi_mask = (uint64_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint64_t), 64u);
    uint8_t* const var_to_bit = (uint8_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u), 64u);

    uint32_t phi_count = 0u;
    uint32_t total_multi_phi_args = 0u;
    if (phis != NULL && def_or_phi != NULL && phi_mask != NULL && var_to_bit != NULL)
    {
        uint32_t bit_to_var[64];
        uint32_t bit_max_rbb[64];
        uint32_t nbits = 0u;
        for (uint32_t v = 0u; v < b->var_count; v += 1u)
        {
            if (var_is_complex[v] != 0u)
            {
                var_to_bit[v] = (uint8_t)nbits;
                bit_to_var[nbits] = v;
                bit_max_rbb[nbits] = b->vars[v].max_read_bb;
                nbits += 1u;
            }
        }
        for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
        {
            const uint32_t v = b->writes[wi].var_id;
            if (var_is_complex[v] != 0u)
            {
                const uint32_t dbb = b->writes[wi].bb;
                if (dbb < nb && dt->idom[dbb] != UINT32_MAX)
                {
                    def_or_phi[dbb] |= UINT64_C(1) << var_to_bit[v];
                }
            }
        }
        ok = true;
        if (all_forward)
        {
            // Forward DAG: every pred & idom runner has index < bb -> 1 single pass computes exact IDF for all 64 vars!
            for (uint32_t bb = 1u; bb < nb; bb += 1u)
            {
                const uint32_t pc = fn->blocks[bb].pred_count;
                if (pc < 2u || dt->idom[bb] == UINT32_MAX)
                {
                    continue;
                }
                const uint32_t po = fn->blocks[bb].pred_off;
                const uint32_t idom_b = dt->idom[bb];
                uint64_t merged = 0u;
                if (BUSTER_LIKELY(pc == 2u))
                {
                    uint32_t r0 = fn->preds[po];
                    if (r0 < nb && dt->idom[r0] != UINT32_MAX)
                    {
                        while (r0 != idom_b && r0 != 0u && r0 != UINT32_MAX)
                        {
                            merged |= def_or_phi[r0];
                            const uint32_t nr = dt->idom[r0];
                            if (nr == r0)
                            {
                                break;
                            }
                            r0 = nr;
                        }
                    }
                    uint32_t r1 = fn->preds[po + 1u];
                    if (r1 < nb && dt->idom[r1] != UINT32_MAX)
                    {
                        while (r1 != idom_b && r1 != 0u && r1 != UINT32_MAX)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(df_walk_steps, 1u);
                            merged |= def_or_phi[r1];
                            const uint32_t nr = dt->idom[r1];
                            if (nr == r1)
                            {
                                break;
                            }
                            r1 = nr;
                        }
                    }
                }
                else
                {
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        uint32_t r = fn->preds[po + p];
                        if (r >= nb || dt->idom[r] == UINT32_MAX)
                        {
                            continue;
                        }
                        while (r != idom_b && r != 0u && r != UINT32_MAX)
                        {
                            BUSTER_WF_OPT_METRIC_ADD(df_walk_steps, 1u);
                            merged |= def_or_phi[r];
                            const uint32_t nr = dt->idom[r];
                            if (nr == r)
                            {
                                break;
                            }
                            r = nr;
                        }
                    }
                }
                if (merged != 0u)
                {
                    // Prune bits dead after max_read_bb on forward DAGs (matches exact IDF condition!).
                    uint64_t live_m = 0u;
                    uint64_t tmp = merged;
                    while (tmp != 0u)
                    {
                        const uint32_t bit = (uint32_t)__builtin_ctzll(tmp);
                        tmp &= tmp - 1u;
                        if (bb <= bit_max_rbb[bit])
                        {
                            live_m |= UINT64_C(1) << bit;
                        }
                    }
                    phi_mask[bb] = live_m;
                    def_or_phi[bb] |= live_m;
                }
            }
        }
        else
        {
            // Cyclic CFG: RPO fixed-point over 64-bit masks (zero df_nodes[], converges in ~2 passes!).
            bool changed = true;
            while (changed)
            {
                changed = false;
                for (uint32_t ri = 0u; ri < dt->rpo_count; ri += 1u)
                {
                    const uint32_t bb = dt->rpo_order[ri];
                    const uint32_t pc = fn->blocks[bb].pred_count;
                    if (pc < 2u || dt->idom[bb] == UINT32_MAX)
                    {
                        continue;
                    }
                    const uint32_t po = fn->blocks[bb].pred_off;
                    const uint32_t idom_b = dt->idom[bb];
                    uint64_t merged = 0u;
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        uint32_t r = fn->preds[po + p];
                        if (r >= nb || dt->idom[r] == UINT32_MAX)
                        {
                            continue;
                        }
                        while (r != idom_b && r != 0u && r != UINT32_MAX)
                        {
                            merged |= def_or_phi[r];
                            const uint32_t nr = dt->idom[r];
                            if (nr == r)
                            {
                                break;
                            }
                            r = nr;
                        }
                    }
                    const uint64_t add = merged & ~phi_mask[bb];
                    if (add != 0u)
                    {
                        phi_mask[bb] |= add;
                        def_or_phi[bb] |= add;
                        changed = true;
                    }
                }
            }
        }
        // Materialize WfOptPhiDraft entries from phi_mask[bb].
        for (uint32_t bb = 0u; bb < nb && ok; bb += 1u)
        {
            uint64_t pm = phi_mask[bb];
            if (pm == 0u)
            {
                continue;
            }
            const uint32_t pc = fn->blocks[bb].pred_count;
            while (pm != 0u)
            {
                const uint32_t bit = (uint32_t)__builtin_ctzll(pm);
                pm &= pm - 1u;
                if (phi_count >= max_phis)
                {
                    ok = false;
                    break;
                }
                const uint32_t pid = phi_count++;
                phis[pid].var_id = bit_to_var[bit];
                phis[pid].bb = bb;
                phis[pid].next_in_bb = bb_phi_head[bb];
                phis[pid].final_id = BUSTER_WF_IR_VAL_NONE;
                phis[pid].pred_count = pc;
                phis[pid].args_off = UINT32_MAX;
                phis[pid].in0 = BUSTER_WF_IR_VAL_NONE;
                phis[pid].in1 = BUSTER_WF_IR_VAL_NONE;
                if (pc != 2u)
                {
                    phis[pid].args_off = total_multi_phi_args;
                    total_multi_phi_args += pc;
                }
                bb_phi_head[bb] = pid;
                bb_phi_cnt[bb] += 1u;
            }
        }
    }
    const uint32_t phi_keep = phi_count == 0u ? 1u : phi_count;
    if (phis != NULL)
    {
        b->scratch.used = (size_t)((uint8_t*)phis - b->scratch.base) + (size_t)phi_keep * sizeof(WfOptPhiDraft);
    }
    else
    {
        b->scratch.used = tmp_mark;
    }
    BUSTER_WF_OPT_METRIC_ADD(phi_count, phi_count);
    BUSTER_WF_OPT_METRIC_ADD(phi_args_total, total_multi_phi_args);
    BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
    *out_phis = phis;
    *out_phi_count = phi_count;
    *out_multi_phi_args = total_multi_phi_args;
    *out_df_used = 0u;
    return ok;
}

// Step 2 & 3 general fallback for cyclic CFGs or >64 complex SSA vars: CHK Dominance Frontier + IDF worklist!
static BUSTER_WF_OPT_SSA_OS bool wf_opt_ssa_compute_df_idf(
    WfOptSsaBuilder* b, const WfOptFunc* fn, const WfOptDomTree* dt, const uint8_t* var_is_complex, bool all_forward,
    uint32_t join_blocks, uint32_t complex_ssa_vars, uint32_t* bb_phi_head, uint32_t* bb_phi_cnt,
    WfOptPhiDraft** out_phis, uint32_t* out_phi_count, uint32_t* out_multi_phi_args, uint32_t* out_df_used)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    const uint64_t df_upper = (uint64_t)join_blocks * (uint64_t)nb + (uint64_t)fn->pred_count + 64u;
    const size_t scratch_rem = b->scratch.cap > b->scratch.used ? (b->scratch.cap - b->scratch.used) : 0u;
    const uint64_t df_budget = (uint64_t)(scratch_rem / 4u) / sizeof(WfOptDfNode);
    uint32_t max_df_edges = (uint32_t)(df_upper < df_budget ? df_upper : df_budget);
    if (max_df_edges < 64u)
    {
        max_df_edges = 64u;
    }
    const uint64_t phi_upper = (uint64_t)complex_ssa_vars * (uint64_t)join_blocks + 64u;
    const size_t scratch_rem2 = b->scratch.cap > b->scratch.used ? (b->scratch.cap - b->scratch.used) : 0u;
    const uint64_t phi_budget = (uint64_t)(scratch_rem2 / 2u) / sizeof(WfOptPhiDraft);
    uint32_t max_phis = (uint32_t)(phi_upper < phi_budget ? phi_upper : phi_budget);
    if (max_phis < 64u)
    {
        max_phis = 64u;
    }

    // Allocate persistent output phis[] FIRST so temporary DF buffers can be reclaimed cleanly after IDF!
    WfOptPhiDraft* const phis =
        (WfOptPhiDraft*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)max_phis * sizeof(WfOptPhiDraft), 64u);
    const size_t tmp_mark = b->scratch.used;
    uint32_t* const df_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
    WfOptDfNode* const df_nodes =
        (WfOptDfNode*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)max_df_edges * sizeof(WfOptDfNode), 64u);
    uint32_t* const wl_queue = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
    uint32_t* const var_wr_head =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
    uint32_t* const var_wr_next =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->write_count + 1u) * sizeof(uint32_t), 64u);

    uint32_t* df_seen_gen = NULL;
    uint32_t* has_phi_gen = NULL;
    uint32_t* in_wl_gen = NULL;
    const bool use_pers = (b->pers_gen_buf != NULL && nb <= b->pers_bb_cap);
    if (use_pers)
    {
        const uint32_t need_gens = join_blocks + complex_ssa_vars + 4u;
        if (b->pers_gen >= UINT32_C(0xF0000000) - need_gens)
        {
            memset(b->pers_gen_buf, 0, (size_t)b->pers_bb_cap * 3u * sizeof(uint32_t));
            b->pers_gen = 0u;
        }
        df_seen_gen = b->pers_gen_buf;
        has_phi_gen = b->pers_gen_buf + b->pers_bb_cap;
        in_wl_gen = b->pers_gen_buf + (size_t)b->pers_bb_cap * 2u;
    }
    else
    {
        df_seen_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        has_phi_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
        in_wl_gen = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
    }

    uint32_t df_used = 0u;
    uint32_t phi_count = 0u;
    uint32_t total_multi_phi_args = 0u;
    if (phis != NULL && df_head != NULL && df_nodes != NULL && wl_queue != NULL &&
        var_wr_head != NULL && var_wr_next != NULL && df_seen_gen != NULL &&
        has_phi_gen != NULL && in_wl_gen != NULL)
    {
        ok = true;
        memset(df_head, 0xFF, (size_t)nb * sizeof(uint32_t));
        memset(var_wr_head, 0xFF, (size_t)(b->var_count + 1u) * sizeof(uint32_t));
        for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
        {
            const uint32_t v = b->writes[wi].var_id;
            if (var_is_complex[v] != 0u)
            {
                var_wr_next[wi] = var_wr_head[v];
                var_wr_head[v] = wi;
            }
        }

        uint32_t cur_gen = use_pers ? b->pers_gen : 0u;
        for (uint32_t bb = 0u; bb < nb && ok; bb += 1u)
        {
            if (dt->idom[bb] == UINT32_MAX || fn->blocks[bb].pred_count < 2u)
            {
                continue;
            }
            const uint32_t po = fn->blocks[bb].pred_off;
            const uint32_t pc = fn->blocks[bb].pred_count;
            const uint32_t idom_b = dt->idom[bb];
            cur_gen += 1u;
            for (uint32_t p = 0u; p < pc; p += 1u)
            {
                uint32_t runner = fn->preds[po + p];
                if (runner >= nb || dt->idom[runner] == UINT32_MAX)
                {
                    continue;
                }
                while (runner != idom_b && runner != UINT32_MAX)
                {
                    BUSTER_WF_OPT_METRIC_ADD(df_walk_steps, 1u);
                    if (df_seen_gen[runner] != cur_gen)
                    {
                        df_seen_gen[runner] = cur_gen;
                        if (df_used >= max_df_edges)
                        {
                            ok = false;
                            break;
                        }
                        df_nodes[df_used].target_bb = bb;
                        df_nodes[df_used].next = df_head[runner];
                        df_head[runner] = df_used;
                        df_used += 1u;
                        BUSTER_WF_OPT_METRIC_ADD(df_edges_emitted, 1u);
                    }
                    if (runner == 0u || dt->idom[runner] == runner)
                    {
                        break;
                    }
                    runner = dt->idom[runner];
                }
            }
        }

        for (uint32_t v = 0u; v < b->var_count && ok; v += 1u)
        {
            if (var_is_complex[v] == 0u)
            {
                continue;
            }
            cur_gen += 1u;
            uint32_t q_head = 0u;
            uint32_t q_tail = 0u;
            for (uint32_t wi = var_wr_head[v]; wi != UINT32_MAX; wi = var_wr_next[wi])
            {
                const uint32_t dbb = b->writes[wi].bb;
                if (dbb < nb && dt->idom[dbb] != UINT32_MAX && in_wl_gen[dbb] != cur_gen)
                {
                    in_wl_gen[dbb] = cur_gen;
                    wl_queue[q_tail++] = dbb;
                }
            }
            const uint32_t max_rbb = all_forward ? b->vars[v].max_read_bb : UINT32_MAX;
            while (q_head < q_tail && ok)
            {
                BUSTER_WF_OPT_METRIC_ADD(idf_worklist_pops, 1u);
                const uint32_t x = wl_queue[q_head++];
                for (uint32_t e = df_head[x]; e != UINT32_MAX; e = df_nodes[e].next)
                {
                    BUSTER_WF_OPT_METRIC_ADD(idf_df_edges_scanned, 1u);
                    const uint32_t y = df_nodes[e].target_bb;
                    if (y <= max_rbb && has_phi_gen[y] != cur_gen && fn->blocks[y].pred_count >= 2u)
                    {
                        has_phi_gen[y] = cur_gen;
                        if (phi_count >= max_phis)
                        {
                            ok = false;
                            break;
                        }
                        const uint32_t pid = phi_count;
                        phi_count += 1u;
                        phis[pid].var_id = v;
                        phis[pid].bb = y;
                        phis[pid].next_in_bb = bb_phi_head[y];
                        phis[pid].final_id = BUSTER_WF_IR_VAL_NONE;
                        phis[pid].pred_count = fn->blocks[y].pred_count;
                        phis[pid].args_off = UINT32_MAX;
                        phis[pid].in0 = BUSTER_WF_IR_VAL_NONE;
                        phis[pid].in1 = BUSTER_WF_IR_VAL_NONE;
                        if (fn->blocks[y].pred_count != 2u)
                        {
                            phis[pid].args_off = total_multi_phi_args;
                            total_multi_phi_args += fn->blocks[y].pred_count;
                        }
                        bb_phi_head[y] = pid;
                        bb_phi_cnt[y] += 1u;
                        if (in_wl_gen[y] != cur_gen)
                        {
                            in_wl_gen[y] = cur_gen;
                            wl_queue[q_tail++] = y;
                        }
                    }
                }
            }
        }
        if (use_pers)
        {
            b->pers_gen = cur_gen;
        }
    }
    if (phis != NULL)
    {
        const uint32_t phi_keep = phi_count == 0u ? 1u : phi_count;
        b->scratch.used = (size_t)((uint8_t*)phis - b->scratch.base) + (size_t)phi_keep * sizeof(WfOptPhiDraft);
    }
    else
    {
        b->scratch.used = tmp_mark;
    }
    BUSTER_WF_OPT_METRIC_ADD(phi_count, phi_count);
    BUSTER_WF_OPT_METRIC_ADD(phi_args_total, total_multi_phi_args);
    BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
    *out_phis = phis;
    *out_phi_count = phi_count;
    *out_multi_phi_args = total_multi_phi_args;
    *out_df_used = df_used;
    return ok;
}

// Compact single-copy dom-tree preorder SSA renamer with split read/write lists & branch-free PHI2 fill!
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_run_rename(
    WfOptSsaBuilder* b, WfOptFunc* fn, const WfOptDomTree* dt, WfOptPhiDraft* phis, const uint32_t* bb_phi_head,
    const uint32_t* bb_phi_cnt, uint32_t phi_count, const uint32_t* succ_eord, const uint8_t* var_is_complex,
    const uint32_t* var_undef_id, const uint32_t* id_map, uint32_t nd, uint32_t sentinel, uint32_t* read_to_final,
    uint32_t* cur_val, bool draft_is_identity, bool has_unreach)
{
    bool ok = false;
    const uint32_t nb = b->block_count;
    const size_t tmp_mark = b->scratch.used;
    uint8_t* const bb_work = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb, 64u);
    uint32_t* const bb_cwr_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
    uint32_t* const cwr_next =
        (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->write_count + 1u) * sizeof(uint32_t), 64u);
    WfOptUndoRec* const undo_stk = (WfOptUndoRec*)wf_opt_ir_arena_alloc(
        &b->scratch, (size_t)(phi_count + b->write_count + 1u) * sizeof(WfOptUndoRec), 64u);
    WfOptDomRenameFrame* const r_stk =
        (WfOptDomRenameFrame*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(WfOptDomRenameFrame), 64u);

    if (bb_work != NULL && bb_cwr_head != NULL && cwr_next != NULL && undo_stk != NULL && r_stk != NULL)
    {
        memset(bb_cwr_head, 0xFF, (size_t)nb * sizeof(uint32_t));
        // Pre-filter complex writes into per-block lists once (eliminates var_is_complex[] & read/write tag branches in DFS!).
        for (uint32_t wi = 0u; wi < b->write_count; wi += 1u)
        {
            const uint32_t v = b->writes[wi].var_id;
            if (var_is_complex[v] != 0u)
            {
                const uint32_t wbb = b->writes[wi].bb;
                cwr_next[wi] = bb_cwr_head[wbb];
                bb_cwr_head[wbb] = wi;
                bb_work[wbb] |= 8u;
            }
        }
        for (uint32_t bb = 0u; bb < nb; bb += 1u)
        {
            if (b->bb_read_head[bb] != UINT32_MAX)
            {
                bb_work[bb] |= 2u;
            }
        }
        if (phi_count != 0u)
        {
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                if (bb_phi_cnt[bb] != 0u)
                {
                    bb_work[bb] |= 1u;
                    const uint32_t po = fn->blocks[bb].pred_off;
                    const uint32_t pc = fn->blocks[bb].pred_count;
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        const uint32_t pr = fn->preds[po + p];
                        if (pr < nb)
                        {
                            bb_work[pr] |= 4u;
                        }
                    }
                }
            }
        }
        // Pre-populate cur_val[] for non-complex single-def-in-bb0 vars (zero undo_stk churn!).
        for (uint32_t v = 0u; v < b->var_count; v += 1u)
        {
            if (b->vars[v].is_stack_homed == 0u && b->vars[v].has_cross_bb_read != 0u &&
                var_is_complex[v] == 0u && b->vars[v].def_count != 0u)
            {
                const uint32_t dv = b->vars[v].last_def_val;
                cur_val[v] = draft_is_identity ? dv : id_map[dv];
            }
        }

        uint32_t r_top = 0u;
        uint32_t u_top = 0u;
        uint32_t cur_bb = 0u;
        BUSTER_WF_OPT_METRIC_MAX(ssa_scratch_peak_bytes, b->scratch.used);
        for (;;)
        {
            BUSTER_WF_OPT_METRIC_ADD(rename_blocks, 1u);
            const uint32_t mark = u_top;
            const uint8_t wk = bb_work[cur_bb];
            if (wk != 0u)
            {
                if ((wk & 1u) != 0u)
                {
                    for (uint32_t pid = bb_phi_head[cur_bb]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                    {
                        const uint32_t v = phis[pid].var_id;
                        undo_stk[u_top].var_id = v;
                        undo_stk[u_top].prev_val = cur_val[v];
                        u_top += 1u;
                        cur_val[v] = phis[pid].final_id;
                    }
                }
                if ((wk & 2u) != 0u)
                {
                    // Zero-branch read resolution: all reads strictly precede all writes in cur_bb!
                    for (uint32_t r = b->bb_read_head[cur_bb]; r != UINT32_MAX; r = b->ssa_read_next[r])
                    {
                        read_to_final[r] = cur_val[b->ssa_read_var[r]];
                    }
                }
                if ((wk & 8u) != 0u)
                {
                    // Pure complex writes (at most 1 per var per block): zero read/write tag or var_is_complex branch!
                    for (uint32_t wi = bb_cwr_head[cur_bb]; wi != UINT32_MAX; wi = cwr_next[wi])
                    {
                        const uint32_t v = b->writes[wi].var_id;
                        const uint32_t raw_v = b->writes[wi].val_inst;
                        const uint32_t fval =
                            draft_is_identity
                                ? (((raw_v & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                                       ? read_to_final[raw_v & ~BUSTER_WF_IR_SSA_READ_TAG]
                                       : raw_v)
                                : wf_opt_ssa_remap_bf(id_map, nd, sentinel, raw_v);
                        undo_stk[u_top].var_id = v;
                        undo_stk[u_top].prev_val = cur_val[v];
                        u_top += 1u;
                        cur_val[v] = fval;
                    }
                }
                if ((wk & 4u) != 0u)
                {
                    const uint32_t so = fn->blocks[cur_bb].succ_off;
                    const uint32_t sc = fn->blocks[cur_bb].succ_count;
                    for (uint32_t si = 0u; si < sc; si += 1u)
                    {
                        const uint32_t dst = fn->succs[so + si];
                        if (bb_phi_head[dst] != UINT32_MAX)
                        {
                            const uint32_t e_ord = succ_eord[so + si];
                            for (uint32_t pid = bb_phi_head[dst]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                            {
                                BUSTER_WF_OPT_METRIC_ADD(rename_phi_fills, 1u);
                                const uint32_t val = cur_val[phis[pid].var_id];
                                if (BUSTER_LIKELY(phis[pid].pred_count == 2u))
                                {
                                    (&phis[pid].in0)[e_ord] = val;
                                }
                                else if (e_ord < phis[pid].pred_count)
                                {
                                    fn->phi_args[phis[pid].args_off + e_ord] = val;
                                }
                            }
                        }
                    }
                }
            }

            const uint32_t ch = dt->dom_head[cur_bb];
            if (ch != UINT32_MAX)
            {
                r_stk[r_top].bb = cur_bb;
                r_stk[r_top].child_bb = dt->dom_next[ch];
                r_stk[r_top].undo_mark = mark;
                r_top += 1u;
                cur_bb = ch;
                continue;
            }
            while (u_top > mark)
            {
                u_top -= 1u;
                cur_val[undo_stk[u_top].var_id] = undo_stk[u_top].prev_val;
            }
            bool found_next = false;
            while (r_top != 0u)
            {
                WfOptDomRenameFrame* const fr = &r_stk[r_top - 1u];
                const uint32_t sib = fr->child_bb;
                if (sib != UINT32_MAX)
                {
                    fr->child_bb = dt->dom_next[sib];
                    cur_bb = sib;
                    found_next = true;
                    break;
                }
                while (u_top > fr->undo_mark)
                {
                    u_top -= 1u;
                    cur_val[undo_stk[u_top].var_id] = undo_stk[u_top].prev_val;
                }
                r_top -= 1u;
            }
            if (!found_next)
            {
                break;
            }
        }

        // 6d. Resolve SSA_READs in unreachable blocks to entry UNDEF (or bb0 single-def).
        if (has_unreach)
        {
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                if (dt->idom[bb] == UINT32_MAX && b->bb_read_head[bb] != UINT32_MAX)
                {
                    for (uint32_t r = b->bb_read_head[bb]; r != UINT32_MAX; r = b->ssa_read_next[r])
                    {
                        const uint32_t v = b->ssa_read_var[r];
                        if (v < b->var_count)
                        {
                            read_to_final[r] = (var_is_complex[v] != 0u || b->vars[v].def_count == 0u)
                                                   ? var_undef_id[v]
                                                   : cur_val[v];
                        }
                    }
                }
            }
        }
        ok = true;
    }
    b->scratch.used = tmp_mark;
    return ok;
}

// Fast O(V + E) natural-loop analyzer for reducible CFGs using precomputed dt.rpo_num / dt.idom!
// Returns true iff every RPO back-edge (u -> h) has h dominating u (100% proven reducible); else caller runs Tarjan.
static BUSTER_WF_OPT_SSA_OS bool wf_opt_analyze_reducible_loops(WfOptIrArena* scratch, WfOptFunc* fn,
                                                                     const WfOptDomTree* dt, uint32_t calls,
                                                                     bool has_ind_br, bool has_addr_bb)
{
    bool reducible = false;
    const size_t saved_used = scratch->used;
    const uint32_t nb = fn->block_count;
    const uint32_t max_be = fn->succ_count + 1u;
    uint32_t* const hdr_head = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 16u);
    uint32_t* const be_tail = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)max_be * sizeof(uint32_t), 16u);
    uint32_t* const be_next = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)max_be * sizeof(uint32_t), 16u);
    uint32_t* const bfs_q = (uint32_t*)wf_opt_ir_arena_alloc(scratch, (size_t)nb * sizeof(uint32_t), 16u);
    if (hdr_head != NULL && be_tail != NULL && be_next != NULL && bfs_q != NULL)
    {
        memset(hdr_head, 0xFF, (size_t)nb * sizeof(uint32_t));
        uint32_t be_cnt = 0u;
        reducible = true;
        for (uint32_t ri = 0u; ri < dt->rpo_count && reducible; ri += 1u)
        {
            const uint32_t u = dt->rpo_order[ri];
            const uint32_t so = fn->blocks[u].succ_off;
            const uint32_t sc = fn->blocks[u].succ_count;
            for (uint32_t si = 0u; si < sc; si += 1u)
            {
                const uint32_t h = fn->succs[so + si];
                if (h < nb && dt->rpo_num[h] <= ri)
                {
                    // Check if h dominates u via idom chain!
                    uint32_t cur = u;
                    const uint32_t rh = dt->rpo_num[h];
                    while (cur != h && dt->rpo_num[cur] > rh)
                    {
                        cur = dt->idom[cur];
                    }
                    if (cur != h)
                    {
                        reducible = false;
                        break;
                    }
                    be_tail[be_cnt] = u;
                    be_next[be_cnt] = hdr_head[h];
                    hdr_head[h] = be_cnt;
                    be_cnt += 1u;
                }
            }
        }
        if (reducible)
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                fn->blocks[b].flags &= ~(BUSTER_WF_BB_IN_CYCLE | BUSTER_WF_BB_IRREDUCIBLE);
                fn->blocks[b].loop_depth = 0u;
            }
            uint32_t loop_cnt = 0u;
            for (uint32_t ri = 0u; ri < dt->rpo_count; ri += 1u)
            {
                const uint32_t h = dt->rpo_order[ri];
                if (hdr_head[h] == UINT32_MAX || (fn->blocks[h].flags & BUSTER_WF_BB_IN_CYCLE) != 0u)
                {
                    continue;
                }
                loop_cnt += 1u;
                fn->blocks[h].flags |= BUSTER_WF_BB_IN_CYCLE;
                fn->blocks[h].loop_depth = 1u;
                uint32_t qh = 0u;
                uint32_t qt = 0u;
                for (uint32_t e = hdr_head[h]; e != UINT32_MAX; e = be_next[e])
                {
                    const uint32_t u = be_tail[e];
                    if ((fn->blocks[u].flags & BUSTER_WF_BB_IN_CYCLE) == 0u)
                    {
                        fn->blocks[u].flags |= BUSTER_WF_BB_IN_CYCLE;
                        fn->blocks[u].loop_depth = 1u;
                        bfs_q[qt++] = u;
                    }
                }
                while (qh < qt)
                {
                    const uint32_t x = bfs_q[qh++];
                    const uint32_t po = fn->blocks[x].pred_off;
                    const uint32_t pc = fn->blocks[x].pred_count;
                    for (uint32_t p = 0u; p < pc; p += 1u)
                    {
                        const uint32_t pred = fn->preds[po + p];
                        if (pred < nb && dt->rpo_num[pred] != UINT32_MAX &&
                            (fn->blocks[pred].flags & BUSTER_WF_BB_IN_CYCLE) == 0u)
                        {
                            fn->blocks[pred].flags |= BUSTER_WF_BB_IN_CYCLE;
                            fn->blocks[pred].loop_depth = 1u;
                            bfs_q[qt++] = pred;
                        }
                    }
                }
            }
            fn->loop_count = loop_cnt;
            fn->irreducible_scc_count = 0u;
            fn->call_site_count = calls;
            fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                           BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
            if (loop_cnt == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
            }
            if (calls == 0u)
            {
                fn->flags |= BUSTER_WF_IR_FN_LEAF;
            }
            if (has_ind_br)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
            }
            if (has_addr_bb)
            {
                fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
            }
        }
    }
    scratch->used = saved_used;
    return reducible;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_emit_undefs_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, const uint8_t* var_need_undef, uint32_t* var_undef_id, uint32_t* cur_val,
    uint32_t out_i)
{
    for (uint32_t v = 0u; v < b->var_count; v += 1u)
    {
        if (var_need_undef[v] != 0u)
        {
            var_undef_id[v] = out_i;
            if (cur_val != NULL)
            {
                cur_val[v] = out_i;
            }
            WfOptInst* const ui = &fn->insts[out_i];
            WfOptInstAux* const ua = &fn->aux[out_i];
            ui->op = WF_IR_OP_UNDEF;
            ui->ty = b->vars[v].ir_ty;
            ui->flags = 0u;
            ui->op0 = BUSTER_WF_IR_VAL_NONE;
            ui->op1 = BUSTER_WF_IR_VAL_NONE;
            ui->op2 = BUSTER_WF_IR_VAL_NONE;
            ua->imm_u64 = 0u;
            ua->alias_id = 0u;
            ua->meta = 0u;
            out_i += 1u;
        }
    }
    return out_i;
}

static BUSTER_WF_OPT_SSA_COLD_OZ uint32_t wf_opt_ssa_copy_noncontig_bb0_cold(
    const WfOptSsaBuilder* b, WfOptFunc* fn, uint32_t* draft_to_final, uint32_t undef_needed,
    const uint8_t* var_need_undef, uint32_t* var_undef_id, uint32_t* cur_val, uint32_t out_i)
{
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        if (b->draft_inst[di].op == WF_IR_OP_PARAM)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = b->draft_inst[di];
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    if (undef_needed != 0u)
    {
        out_i = wf_opt_ssa_emit_undefs_cold(b, fn, var_need_undef, var_undef_id, cur_val, out_i);
    }
    for (uint32_t di = b->bb_head[0]; di != UINT32_MAX; di = b->draft_next[di])
    {
        if (b->draft_inst[di].op != WF_IR_OP_PARAM)
        {
            draft_to_final[di] = out_i;
            fn->insts[out_i] = b->draft_inst[di];
            fn->aux[out_i] = b->draft_aux[di];
            out_i += 1u;
        }
    }
    return out_i;
}

// Finalizes a drafted 2-tier SSA function into mod->funcs[fn_idx] with sound #4337 dominance-frontier SSA.
static BUSTER_WF_OPT_SSA_HOT bool wf_opt_ssa_finalize(WfOptSsaBuilder* b, WfOptModule* mod, uint32_t sym_id, uint8_t ret_ty,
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

        const uint32_t tail0 = b->bb_tail[0];
        if (nb == 1u && tail0 != UINT32_MAX &&
            (b->draft_inst[tail0].op == WF_IR_OP_RET || b->draft_inst[tail0].op == WF_IR_OP_UNREACHABLE))
        {
            if (wf_opt_ssa_finalize_single_bb(b, mod, fn, fn_idx, sym_id, ret_ty, fn_flags,
                                              param_tys, param_agg_sizes, param_count))
            {
                mod->func_count += 1u;
                if (out_fn_idx != NULL)
                {
                    *out_fn_idx = fn_idx;
                }
                ok = true;
            }
        }
        else
        {
        // Step 0: Classify Tier-1 cross-BB SSA vars BEFORE CFG/dom work (separates read-only params/entry-defs from complex vars!).
        const uint32_t nr = b->ssa_read_count;
        uint32_t complex_ssa_vars = 0u;
        uint32_t zero_def_vars = 0u;
        uint8_t* var_is_complex = NULL;
        bool prep_ok = true;
        if (nr != 0u)
        {
            var_is_complex = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(b->var_count + 1u), 64u);
            if (var_is_complex == NULL)
            {
                prep_ok = false;
            }
            else
            {
                for (uint32_t v = 0u; v < b->var_count; v += 1u)
                {
                    const WfOptSsaVar* const sv = &b->vars[v];
                    if (sv->is_stack_homed == 0u && sv->has_cross_bb_read != 0u)
                    {
                        if (sv->def_count == 0u)
                        {
                            zero_def_vars += 1u;
                        }
                        else if (!(sv->def_count == 1u && sv->last_def_bb == 0u && sv->read_before_def_bb0 == 0u &&
                                   (sv->last_def_val & BUSTER_WF_IR_SSA_READ_TAG) == 0u))
                        {
                            var_is_complex[v] = 1u;
                            complex_ssa_vars += 1u;
                        }
                    }
                }
            }
        }
        const bool need_rename = (complex_ssa_vars != 0u);

        // Step 1: Build CFG directly into fn->blocks/preds/succs + zero-DFS forward-DAG or general CHK dominators.
        WfOptDomTree dt;
        bool all_forward = false;
        bool any_zero_pred = false;
        uint32_t* succ_eord = NULL;
        WfOptTermFix* term_fix = NULL;
        uint32_t term_fix_cnt = 0u;
        const bool cfg_ok = prep_ok && wf_opt_ssa_build_cfg_direct(b, mod, fn, &all_forward, &any_zero_pred,
                                                                   &succ_eord, &term_fix, &term_fix_cnt);
        bool has_unreach = false;
        bool has_unreach_edge = false;
        bool has_back_edge = false;
        bool dom_ok = false;
        memset(&dt, 0, sizeof(dt));
        if (cfg_ok)
        {
            if (all_forward && !need_rename)
            {
                // Forward-only DAG with zero complex SSA vars: 100% acyclic, zero dominator computation needed!
                dom_ok = true;
            }
            else if (all_forward)
            {
                dom_ok = wf_opt_compute_doms_forward_dag(&b->scratch, fn, &dt, any_zero_pred, need_rename,
                                                         &has_unreach, &has_unreach_edge);
            }
            else
            {
                dom_ok = wf_opt_compute_doms_opts(&b->scratch, fn, &dt, false, need_rename);
            }
        }
        if (dom_ok)
        {
        // Step 2: Detect join blocks (and unreachable/back-edges when !all_forward).
        uint32_t join_blocks = 0u;
        if (all_forward)
        {
            if (need_rename)
            {
                for (uint32_t bb = 0u; bb < nb; bb += 1u)
                {
                    if (dt.idom[bb] != UINT32_MAX && fn->blocks[bb].pred_count >= 2u)
                    {
                        join_blocks += 1u;
                    }
                }
            }
        }
        else
        {
            for (uint32_t bb = 0u; bb < nb; bb += 1u)
            {
                const uint32_t r_u = dt.rpo_num[bb];
                if (r_u == UINT32_MAX)
                {
                    has_unreach = true;
                    if (fn->blocks[bb].succ_count != 0u)
                    {
                        has_unreach_edge = true;
                    }
                }
                else
                {
                    if (fn->blocks[bb].pred_count >= 2u)
                    {
                        join_blocks += 1u;
                    }
                    const uint32_t so = fn->blocks[bb].succ_off;
                    const uint32_t sc = fn->blocks[bb].succ_count;
                    for (uint32_t si = 0u; si < sc; si += 1u)
                    {
                        const uint32_t sv = fn->succs[so + si];
                        if (sv < nb && dt.rpo_num[sv] <= r_u)
                        {
                            has_back_edge = true;
                        }
                    }
                }
            }
        }
        const bool need_phis = (join_blocks != 0u && complex_ssa_vars != 0u);
        uint32_t* bb_phi_head = NULL;
        uint32_t* bb_phi_cnt = NULL;
        WfOptPhiDraft* phis = NULL;
        uint32_t phi_count = 0u;
        uint32_t total_multi_phi_args = 0u;
        bool tables_ok = true;

        if (need_phis)
        {
            bb_phi_head = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
            bb_phi_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)nb * sizeof(uint32_t), 64u);
            tables_ok = (bb_phi_head != NULL && bb_phi_cnt != NULL);
            if (tables_ok)
            {
                memset(bb_phi_head, 0xFF, (size_t)nb * sizeof(uint32_t));
            }
        }

        if (tables_ok && need_phis)
        {
            uint32_t df_used = 0u;
            if (BUSTER_LIKELY(all_forward && complex_ssa_vars <= 64u))
            {
                tables_ok = wf_opt_ssa_compute_df_idf_bitset64(b, fn, &dt, var_is_complex, true, join_blocks,
                                                               complex_ssa_vars, bb_phi_head, bb_phi_cnt, &phis,
                                                               &phi_count, &total_multi_phi_args, &df_used);
            }
            else
            {
                tables_ok = wf_opt_ssa_compute_df_idf(b, fn, &dt, var_is_complex, all_forward, join_blocks,
                                                      complex_ssa_vars, bb_phi_head, bb_phi_cnt, &phis, &phi_count,
                                                      &total_multi_phi_args, &df_used);
            }
        }

        if (tables_ok)
        {
            // Step 4: Only emit entry-block UNDEF for complex/zero-def cross-bb-read vars not guaranteed defined in bb0.
            uint32_t undef_needed = 0u;
            uint32_t* var_undef_id = NULL;
            uint8_t* var_need_undef = NULL;
            if (complex_ssa_vars != 0u || zero_def_vars != 0u)
            {
                var_undef_id = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
                var_need_undef = (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(b->var_count + 1u), 64u);
                if (var_undef_id == NULL || var_need_undef == NULL)
                {
                    tables_ok = false;
                }
                else if (complex_ssa_vars == 0u)
                {
                    for (uint32_t v = 0u; v < b->var_count; v += 1u)
                    {
                        var_undef_id[v] = BUSTER_WF_IR_VAL_NONE;
                        if (b->vars[v].is_stack_homed == 0u && b->vars[v].has_cross_bb_read != 0u && b->vars[v].def_count == 0u)
                        {
                            var_need_undef[v] = 1u;
                            undef_needed += 1u;
                        }
                    }
                }
                else
                {
                    uint8_t* const var_def_bb0 =
                        (uint8_t*)wf_opt_ir_arena_zalloc(&b->scratch, (size_t)(b->var_count + 1u), 64u);
                    if (var_def_bb0 == NULL)
                    {
                        tables_ok = false;
                    }
                    else
                    {
                        for (uint32_t wi = b->bb_write_head[0]; wi != UINT32_MAX; wi = b->writes[wi].next_in_bb)
                        {
                            const uint32_t v = b->writes[wi].var_id;
                            if (v < b->var_count)
                            {
                                var_def_bb0[v] = 1u;
                            }
                        }
                        for (uint32_t r = b->bb_read_head[0]; r != UINT32_MAX; r = b->ssa_read_next[r])
                        {
                            const uint32_t v = b->ssa_read_var[r];
                            if (v < b->var_count)
                            {
                                var_need_undef[v] = 1u;
                            }
                        }
                        for (uint32_t v = 0u; v < b->var_count; v += 1u)
                        {
                            var_undef_id[v] = BUSTER_WF_IR_VAL_NONE;
                            if (b->vars[v].is_stack_homed == 0u && b->vars[v].has_cross_bb_read != 0u)
                            {
                                if (b->vars[v].def_count == 0u ||
                                    (var_is_complex[v] != 0u && (var_def_bb0[v] == 0u || has_unreach || var_need_undef[v] != 0u)))
                                {
                                    var_need_undef[v] = 1u;
                                    undef_needed += 1u;
                                }
                                else
                                {
                                    var_need_undef[v] = 0u;
                                }
                            }
                            else
                            {
                                var_need_undef[v] = 0u;
                            }
                        }
                    }
                }
            }

            // O(1) finalized instruction exact count (+4 slack for zero-tail AVX-512 copy!).
            const uint32_t max_final_insts = nd + phi_count + undef_needed + 1u;

            fn->insts = (WfOptInst*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(max_final_insts + 4u) * sizeof(WfOptInst), 16u);
            fn->aux = (WfOptInstAux*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)(max_final_insts + 4u) * sizeof(WfOptInstAux), 16u);
            fn->phi_args = total_multi_phi_args == 0u
                               ? (uint32_t*)wf_opt_empty_tbl
                               : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)total_multi_phi_args * sizeof(uint32_t), 16u);
            fn->call_args = b->call_arg_count == 0u
                                ? (uint32_t*)wf_opt_empty_tbl
                                : (uint32_t*)wf_opt_ir_arena_alloc(&mod->arena, (size_t)b->call_arg_count * sizeof(uint32_t), 16u);
            fn->switch_cases = b->switch_case_count == 0u
                                   ? (WfOptSwitchCase*)wf_opt_empty_tbl
                                   : (WfOptSwitchCase*)wf_opt_ir_arena_alloc(
                                         &mod->arena, (size_t)b->switch_case_count * sizeof(WfOptSwitchCase), 16u);
            fn->ind_targets = b->ind_target_count == 0u
                                  ? (WfOptIndTarget*)wf_opt_empty_tbl
                                  : (WfOptIndTarget*)wf_opt_ir_arena_alloc(
                                        &mod->arena, (size_t)b->ind_target_count * sizeof(WfOptIndTarget), 16u);
            fn->const_pool = b->const_pool_count == 0u
                                 ? (WfOptConst128*)wf_opt_empty_tbl
                                 : (WfOptConst128*)wf_opt_ir_arena_alloc(
                                       &mod->arena, (size_t)b->const_pool_count * sizeof(WfOptConst128), 16u);

            const bool fast_whole_contig = (phi_count == 0u && undef_needed == 0u && b->all_contig_in_order);
            const uint32_t sentinel = nd + nr;
            uint32_t* id_map = NULL;
            uint32_t* draft_to_final = NULL;
            uint32_t* read_to_final = NULL;
            if (!fast_whole_contig)
            {
                id_map = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(sentinel + 17u) * sizeof(uint32_t), 64u);
                draft_to_final = id_map;
                read_to_final = id_map != NULL ? (id_map + nd) : NULL;
            }
            else if (nr != 0u)
            {
                read_to_final = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(nr + 1u) * sizeof(uint32_t), 64u);
            }
            uint32_t* cur_val = NULL;
            if (need_rename)
            {
                cur_val = (uint32_t*)wf_opt_ir_arena_alloc(&b->scratch, (size_t)(b->var_count + 1u) * sizeof(uint32_t), 64u);
            }

            if (tables_ok && fn->insts != NULL && fn->aux != NULL && fn->phi_args != NULL && fn->call_args != NULL &&
                fn->switch_cases != NULL && fn->ind_targets != NULL && fn->const_pool != NULL &&
                (!fast_whole_contig ? (id_map != NULL) : (nr == 0u || read_to_final != NULL)) &&
                (!need_rename || cur_val != NULL))
            {
                if (id_map != NULL)
                {
                    id_map[sentinel] = BUSTER_WF_IR_VAL_NONE;
                }
                if (need_rename)
                {
                    memset(cur_val, 0xFF, (size_t)(b->var_count + 1u) * sizeof(uint32_t));
                    memset(read_to_final, 0xFF, (size_t)nr * sizeof(uint32_t));
                }

                // Step 5: Whole-function contiguous copy OR fused zero-tail AVX-512 per-block copy + masked ramp fill!
                uint32_t out_i = 0u;
                bool draft_is_identity = false;
                if (fast_whole_contig)
                {
                    if (nd != 0u)
                    {
                        memcpy(fn->insts, b->draft_inst, (size_t)nd * sizeof(WfOptInst));
                        memcpy(fn->aux, b->draft_aux, (size_t)nd * sizeof(WfOptInstAux));
                    }
                    for (uint32_t bb = 0u; bb < nb; bb += 1u)
                    {
                        fn->blocks[bb].inst_off = b->bb_head[bb];
                        fn->blocks[bb].inst_count = b->bb_count[bb];
                        fn->blocks[bb].phi_count = b->bb_direct_phi_cnt[bb];
                        fn->blocks[bb].flags = b->bb_flags[bb];
                        fn->blocks[bb].dom_parent = dt.idom != NULL ? dt.idom[bb] : UINT32_MAX;
                    }
                    out_i = nd;
                    draft_is_identity = true;
                }
                else
                {
                    draft_is_identity = (phi_count == 0u && undef_needed == 0u);
                    for (uint32_t bb = 0u; bb < nb; bb += 1u)
                    {
                        const uint32_t idf_pc = bb_phi_cnt != NULL ? bb_phi_cnt[bb] : 0u;
                        fn->blocks[bb].inst_off = out_i;
                        fn->blocks[bb].phi_count = idf_pc + b->bb_direct_phi_cnt[bb];
                        fn->blocks[bb].flags = b->bb_flags[bb];
                        fn->blocks[bb].dom_parent = dt.idom != NULL ? dt.idom[bb] : UINT32_MAX;

                        // Place IDF phis strictly at block start.
                        if (idf_pc != 0u)
                        {
                            for (uint32_t pid = bb_phi_head[bb]; pid != UINT32_MAX; pid = phis[pid].next_in_bb)
                            {
                                phis[pid].final_id = out_i;
                                const uint8_t vty = b->vars[phis[pid].var_id].ir_ty;
                                WfOptInst* const pi = &fn->insts[out_i];
                                WfOptInstAux* const pa = &fn->aux[out_i];
                                pi->ty = vty;
                                pi->flags = 0u;
                                pi->op0 = BUSTER_WF_IR_VAL_NONE;
                                pi->op1 = BUSTER_WF_IR_VAL_NONE;
                                pi->op2 = BUSTER_WF_IR_VAL_NONE;
                                pa->alias_id = 0u;
                                pa->meta = 0u;
                                if (phis[pid].pred_count == 2u)
                                {
                                    pi->op = WF_IR_OP_PHI2;
                                    pa->imm_u64 = 0u;
                                }
                                else
                                {
                                    pi->op = WF_IR_OP_PHI;
                                    pa->imm_u64 = wf_ir_aux_pack(phis[pid].args_off, phis[pid].pred_count);
                                }
                                out_i += 1u;
                            }
                        }

                        const uint32_t cnt = b->bb_count[bb];
                        if (bb == 0u)
                        {
                            if (b->bb_contig[0] != 0u && undef_needed == 0u)
                            {
                                const uint32_t first = b->bb_head[0];
                                if (first != out_i)
                                {
                                    draft_is_identity = false;
                                }
                                if (cnt != 0u)
                                {
                                    wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                             fn->aux + out_i, b->draft_aux + first,
                                                             draft_to_final + first, out_i, cnt);
                                    out_i += cnt;
                                }
                            }
                            else if (b->bb_contig[0] != 0u)
                            {
                                const uint32_t first = b->bb_head[0];
                                const uint32_t np = b->bb0_param_count;
                                if (np != 0u)
                                {
                                    wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                             fn->aux + out_i, b->draft_aux + first,
                                                             draft_to_final + first, out_i, np);
                                    out_i += np;
                                }
                                out_i = wf_opt_ssa_emit_undefs_cold(b, fn, var_need_undef, var_undef_id, cur_val, out_i);
                                const uint32_t rem = cnt - np;
                                if (rem != 0u)
                                {
                                    wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first + np,
                                                             fn->aux + out_i, b->draft_aux + first + np,
                                                             draft_to_final + first + np, out_i, rem);
                                    out_i += rem;
                                }
                            }
                            else
                            {
                                draft_is_identity = false;
                                out_i = wf_opt_ssa_copy_noncontig_bb0_cold(b, fn, draft_to_final, undef_needed,
                                                                           var_need_undef, var_undef_id, cur_val, out_i);
                            }
                        }
                        else if (b->bb_contig[bb] != 0u)
                        {
                            if (cnt != 0u)
                            {
                                const uint32_t first = b->bb_head[bb];
                                if (first != out_i)
                                {
                                    draft_is_identity = false;
                                }
                                if (idf_pc == 0u)
                                {
                                    uint32_t run_cnt = cnt;
                                    fn->blocks[bb].inst_count = cnt;
                                    uint32_t bb2 = bb + 1u;
                                    while (bb2 < nb && (bb_phi_cnt == NULL || bb_phi_cnt[bb2] == 0u) &&
                                           b->bb_contig[bb2] != 0u && b->bb_count[bb2] != 0u &&
                                           b->bb_head[bb2] == first + run_cnt)
                                    {
                                        fn->blocks[bb2].inst_off = out_i + run_cnt;
                                        fn->blocks[bb2].inst_count = b->bb_count[bb2];
                                        fn->blocks[bb2].phi_count = b->bb_direct_phi_cnt[bb2];
                                        fn->blocks[bb2].flags = b->bb_flags[bb2];
                                        fn->blocks[bb2].dom_parent = dt.idom != NULL ? dt.idom[bb2] : UINT32_MAX;
                                        run_cnt += b->bb_count[bb2];
                                        bb2 += 1u;
                                    }
                                    wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                             fn->aux + out_i, b->draft_aux + first,
                                                             draft_to_final + first, out_i, run_cnt);
                                    out_i += run_cnt;
                                    bb = bb2 - 1u;
                                    continue;
                                }
                                wf_opt_ssa_copy_and_ramp(fn->insts + out_i, b->draft_inst + first,
                                                         fn->aux + out_i, b->draft_aux + first,
                                                         draft_to_final + first, out_i, cnt);
                                out_i += cnt;
                            }
                        }
                        else
                        {
                            draft_is_identity = false;
                            for (uint32_t di = b->bb_head[bb]; di != UINT32_MAX; di = b->draft_next[di])
                            {
                                draft_to_final[di] = out_i;
                                fn->insts[out_i] = b->draft_inst[di];
                                fn->aux[out_i] = b->draft_aux[di];
                                out_i += 1u;
                            }
                        }
                        fn->blocks[bb].inst_count = out_i - fn->blocks[bb].inst_off;
                    }
                }
                fn->inst_count = out_i;
                fn->inst_cap = max_final_insts;
                fn->phi_arg_count = total_multi_phi_args;
                fn->phi_arg_cap = total_multi_phi_args == 0u ? 1u : total_multi_phi_args;

                // Initialize phi args to UNDEF (handles unreachable predecessor edges; PHI2 waits in phis[].in0/in1!).
                for (uint32_t pid = 0u; pid < phi_count; pid += 1u)
                {
                    const uint32_t uv = var_undef_id[phis[pid].var_id];
                    if (phis[pid].pred_count == 2u)
                    {
                        phis[pid].in0 = uv;
                        phis[pid].in1 = uv;
                    }
                    else
                    {
                        for (uint32_t k = 0u; k < phis[pid].pred_count; k += 1u)
                        {
                            fn->phi_args[phis[pid].args_off + k] = uv;
                        }
                    }
                }

                // Step 6: Flat O(nr) resolution for single-def-in-bb0 functions, or compact bb_work dom-tree renamer!
                bool step6_ok = true;
                if (nr != 0u && !need_rename)
                {
                    for (uint32_t r = 0u; r < nr; r += 1u)
                    {
                        const uint32_t v = b->ssa_read_var[r];
                        const uint32_t dv = b->vars[v].last_def_val;
                        read_to_final[r] = b->vars[v].def_count != 0u
                                               ? (draft_is_identity ? dv : draft_to_final[dv])
                                               : var_undef_id[v];
                    }
                }
                else if (need_rename)
                {
                    step6_ok = wf_opt_ssa_run_rename(b, fn, &dt, phis, bb_phi_head, bb_phi_cnt, phi_count, succ_eord,
                                                     var_is_complex, var_undef_id, id_map, nd, sentinel, read_to_final,
                                                     cur_val, draft_is_identity, has_unreach);
                }

                if (step6_ok)
                {
                    // Step 7: Identity zero-work / AVX-512 SSA_READ patcher / 100% branch-free FLAT remap + restore!
                    const uint32_t calls = b->call_site_count;
                    const bool has_ind_br = b->has_ind_br;
                    const bool has_addr_bb = b->has_addr_bb;
                    if (draft_is_identity && nr == 0u)
                    {
                        if (b->call_arg_count != 0u)
                        {
                            memcpy(fn->call_args, b->call_args, (size_t)b->call_arg_count * sizeof(uint32_t));
                        }
                    }
                    else if (draft_is_identity)
                    {
                        wf_opt_ssa_patch_reads_avx512(fn->insts, out_i, read_to_final, nr);
                        for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
                        {
                            const uint32_t op = b->call_args[i];
                            fn->call_args[i] = ((op & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                                                   ? read_to_final[op & ~BUSTER_WF_IR_SSA_READ_TAG]
                                                   : op;
                        }
                    }
                    else
                    {
                        for (uint32_t fi = 0u; fi < out_i; fi += 1u)
                        {
                            WfOptInst* const inst = &fn->insts[fi];
                            inst->op0 = wf_opt_ssa_remap_bf(id_map, nd, sentinel, inst->op0);
                            inst->op1 = wf_opt_ssa_remap_bf(id_map, nd, sentinel, inst->op1);
                            inst->op2 = wf_opt_ssa_remap_bf(id_map, nd, sentinel, inst->op2);
                        }
                        for (uint32_t k = 0u; k < term_fix_cnt; k += 1u)
                        {
                            const uint32_t tbb = term_fix[k].bb;
                            WfOptInst* const ti =
                                &fn->insts[fn->blocks[tbb].inst_off + fn->blocks[tbb].inst_count - 1u];
                            ti->op1 = term_fix[k].op1;
                            ti->op2 = term_fix[k].op2;
                        }
                        for (uint32_t pid = 0u; pid < phi_count; pid += 1u)
                        {
                            if (phis[pid].pred_count == 2u)
                            {
                                WfOptInst* const pi = &fn->insts[phis[pid].final_id];
                                pi->op0 = phis[pid].in0;
                                pi->op1 = phis[pid].in1;
                            }
                        }
                        for (uint32_t i = 0u; i < b->call_arg_count; i += 1u)
                        {
                            fn->call_args[i] = wf_opt_ssa_remap_bf(id_map, nd, sentinel, b->call_args[i]);
                        }
                    }
                    if (has_addr_bb)
                    {
                        for (uint32_t fi = 0u; fi < out_i; fi += 1u)
                        {
                            if (fn->insts[fi].op == WF_IR_OP_BLOCKADDR)
                            {
                                const uint32_t tbb = wf_ir_aux_lo(fn->aux[fi].imm_u64);
                                if (tbb < nb)
                                {
                                    fn->blocks[tbb].flags |= BUSTER_WF_BB_ADDR_TAKEN;
                                }
                            }
                        }
                    }

                    fn->call_arg_count = b->call_arg_count;
                    fn->call_arg_cap = b->call_arg_count == 0u ? 1u : b->call_arg_count;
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

                    wf_opt_ssa_finish_sym(mod, fn, fn_idx, sym_id, ret_ty, fn_flags, param_tys, param_agg_sizes, param_count);

                    if (all_forward || (!has_back_edge && !has_unreach_edge))
                    {
                        // Proven 100% acyclic (zero back-edges in RPO and zero edges from unreachable blocks): skip Tarjan!
                        fn->loop_count = 0u;
                        fn->irreducible_scc_count = 0u;
                        fn->call_site_count = calls;
                        fn->flags &= ~(BUSTER_WF_IR_FN_ACYCLIC | BUSTER_WF_IR_FN_LEAF | BUSTER_WF_IR_FN_HAS_IRREDUCIBLE |
                                       BUSTER_WF_IR_FN_HAS_INDIRECT_BR | BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB);
                        fn->flags |= BUSTER_WF_IR_FN_ACYCLIC;
                        if (calls == 0u)
                        {
                            fn->flags |= BUSTER_WF_IR_FN_LEAF;
                        }
                        if (has_ind_br)
                        {
                            fn->flags |= BUSTER_WF_IR_FN_HAS_INDIRECT_BR;
                        }
                        if (has_addr_bb)
                        {
                            fn->flags |= BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB;
                        }
                        mod->func_count += 1u;
                        if (out_fn_idx != NULL)
                        {
                            *out_fn_idx = fn_idx;
                        }
                        ok = true;
                    }
                    else if (!has_unreach_edge &&
                             wf_opt_analyze_reducible_loops(&b->scratch, fn, &dt, calls, has_ind_br, has_addr_bb))
                    {
                        mod->func_count += 1u;
                        if (out_fn_idx != NULL)
                        {
                            *out_fn_idx = fn_idx;
                        }
                        ok = true;
                    }
                    else if (wf_opt_analyze_cfg_scc_only(&b->scratch, fn, calls, has_ind_br, has_addr_bb))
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
