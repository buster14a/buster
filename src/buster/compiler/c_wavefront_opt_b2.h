// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 producer-side shared state (#5520, #5523 Opt-2.3), over the layouts of
// c_wavefront_opt_b2_layout.h:
//   - Native SoA IR container (WfOptSoAModule / WfOptSoAFunc, 64 B padded columns) for Arm B.
//   - Loop-depth-weighted quality stats, the persistent workspace and the kernels' opcode & predicate helpers.
// The checker (c_wavefront_opt_b2_verify.c) does not include this file (#5834).
// Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-wf-cc).
#pragma once

#include <buster/compiler/c_wavefront_opt_b2_layout.h>
#include <buster/compiler/c_wavefront_opt_ir.c>

// ---------------------------------------------------------------------------
// 1. Native Columnar SoA IR Representation for Arm B (64-element padded)
// ---------------------------------------------------------------------------

typedef struct WfOptSoAFunc WfOptSoAFunc;
struct WfOptSoAFunc
{
    // Metadata mirrored from WfOptFunc (read-only CFG & aux tables)
    const WfOptFunc* base_fn;
    uint32_t inst_count;
    uint32_t inst_pad;   // inst_count rounded up to multiple of 64 for tail-free AVX-512 loads
    uint32_t home_count; // the homes, whose value IDs follow the rows'
    uint32_t val_count;  // rows, homes, and one for each terminator that may have to read a copy of a home
    uint32_t val_pad;    // val_count rounded up to multiple of 64
    uint32_t block_count;

    // 64B-aligned instruction columns (Arm B's native in-memory IR layout!)
    uint8_t* op;
    uint8_t* ty;
    uint16_t* flags;
    uint32_t* op0;
    uint32_t* op1;
    uint32_t* op2;
    uint64_t* imm_u64;
    uint32_t* alias_id;
    uint32_t* meta;
};

typedef struct WfOptSoAModule WfOptSoAModule;
struct WfOptSoAModule
{
    WfOptIrArena arena;
    const WfOptModule* base_mod;
    WfOptSoAFunc* funcs;
    uint32_t func_count;
};

// ---------------------------------------------------------------------------
// 2. Quality Stats & Kernel Selection
// ---------------------------------------------------------------------------

typedef struct WfOptB2Stats WfOptB2Stats;
struct WfOptB2Stats
{
    uint64_t funcs;
    uint64_t ir_insts;
    uint64_t ir_live_insts;
    uint64_t ir_folded_insts;
    uint64_t vmops;
    uint64_t pmops;
    uint64_t edge_mops;
    uint64_t crit_edge_stubs;
    uint64_t spill_stores;
    uint64_t reload_loads;
    uint64_t folded_spill_mem;
    uint64_t remat_ops;
    uint64_t total_spill_slots;
    uint32_t max_spill_slots;

    // Loop-depth-weighted (10^min(depth, 4)) static code quality metrics (#5523)
    uint64_t weighted_mops;
    uint64_t weighted_spills;     // spill_stores + reload_loads
    uint64_t weighted_spill_mem;  // folded_spill_mem
    uint64_t weighted_edge_moves; // edge moves + crit stub jmps

    // The same, each block's weight scaled by its fan-out frequency (#5680, wf_b2_fanout_rel), in Q16
    uint64_t fo_weighted_mops;
    uint64_t fo_weighted_spills;
    uint64_t fo_weighted_spill_mem;
    uint64_t fo_weighted_edge_moves;
};

enum WfOptB2KernelMask
{
    WF_B2_K_LIVE = 1u,
    WF_B2_K_MATCH = 2u,
    WF_B2_K_RA = 4u,
    WF_B2_K_ALL = 7u,
};

// ---------------------------------------------------------------------------
// 3. Persistent Generation-Stamped Workspace (Zero Per-Function Malloc/Memset)
// ---------------------------------------------------------------------------

#define BUSTER_WF_B2_ISA_BMI1 1u
#define BUSTER_WF_B2_ISA_BMI2 2u
#define BUSTER_WF_B2_ISA_ALL (BUSTER_WF_B2_ISA_BMI1 | BUSTER_WF_B2_ISA_BMI2)

typedef struct WfOptB2Work WfOptB2Work;
struct WfOptB2Work
{
    WfOptIrArena arena;
    size_t persist_end; // arena offset after persistent generation-stamped arrays
    uint32_t isa;       // what K-Match may select beyond baseline x86-64 (BUSTER_WF_B2_ISA_*)
    bool unshared_slots; // the function calls setjmp: a second return may read a slot whose value the first path was done with

    uint32_t* gen_bb;   // generation marks per BB (len gen_bb_cap)
    uint32_t gen_bb_cap;
    uint32_t gen_bb_cur;

    uint32_t* gen_inst; // generation marks per IR inst (len gen_inst_cap)
    uint32_t gen_inst_cap;
    uint32_t gen_inst_cur;

    uint32_t* gen_val;  // secondary generation marks per IR inst
    uint32_t gen_val_cap;
    uint32_t gen_val_cur;
};

static inline bool wf_b2_work_init(WfOptB2Work* w, size_t arena_bytes)
{
    bool ok = false;
    memset(w, 0, sizeof(*w));
    w->isa = BUSTER_WF_B2_ISA_ALL;
    if (wf_opt_ir_arena_init(&w->arena, arena_bytes))
    {
        const uint32_t bcap = 16384u;
        const uint32_t icap = 262144u;
        w->gen_bb = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)bcap * sizeof(uint32_t), 64u);
        w->gen_inst = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)icap * sizeof(uint32_t), 64u);
        w->gen_val = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)icap * sizeof(uint32_t), 64u);
        if (w->gen_bb != NULL && w->gen_inst != NULL && w->gen_val != NULL)
        {
            w->gen_bb_cap = bcap;
            w->gen_inst_cap = icap;
            w->gen_val_cap = icap;
            w->gen_bb_cur = 1u;
            w->gen_inst_cur = 1u;
            w->gen_val_cur = 1u;
            w->persist_end = w->arena.used;
            ok = true;
        }
        else
        {
            wf_opt_ir_arena_destroy(&w->arena);
        }
    }
    return ok;
}

static inline void wf_b2_work_reset_fn(WfOptB2Work* w)
{
    w->arena.used = w->persist_end;
}

static inline uint32_t wf_b2_next_gen_bb(WfOptB2Work* w, uint32_t nb)
{
    w->gen_bb_cur += 1u;
    if (w->gen_bb_cur == 0u)
    {
        memset(w->gen_bb, 0, (size_t)w->gen_bb_cap * sizeof(uint32_t));
        w->gen_bb_cur = 1u;
    }
    if (nb > w->gen_bb_cap)
    {
        w->gen_bb = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)nb * sizeof(uint32_t), 64u);
        w->gen_bb_cap = nb;
        w->gen_bb_cur = 1u;
    }
    return w->gen_bb_cur;
}

static inline uint32_t wf_b2_next_gen_inst(WfOptB2Work* w, uint32_t ni)
{
    w->gen_inst_cur += 1u;
    if (w->gen_inst_cur == 0u)
    {
        memset(w->gen_inst, 0, (size_t)w->gen_inst_cap * sizeof(uint32_t));
        w->gen_inst_cur = 1u;
    }
    if (ni > w->gen_inst_cap)
    {
        w->gen_inst = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)ni * sizeof(uint32_t), 64u);
        w->gen_inst_cap = ni;
        w->gen_inst_cur = 1u;
    }
    return w->gen_inst_cur;
}

static inline uint32_t wf_b2_next_gen_val(WfOptB2Work* w, uint32_t ni)
{
    w->gen_val_cur += 1u;
    if (w->gen_val_cur == 0u)
    {
        memset(w->gen_val, 0, (size_t)w->gen_val_cap * sizeof(uint32_t));
        w->gen_val_cur = 1u;
    }
    if (ni > w->gen_val_cap)
    {
        w->gen_val = (uint32_t*)wf_opt_ir_arena_zalloc(&w->arena, (size_t)ni * sizeof(uint32_t), 64u);
        w->gen_val_cap = ni;
        w->gen_val_cur = 1u;
    }
    return w->gen_val_cur;
}

static inline void wf_b2_work_destroy(WfOptB2Work* w)
{
    wf_opt_ir_arena_destroy(&w->arena);
    memset(w, 0, sizeof(*w));
}

// ---------------------------------------------------------------------------
// 4. Shared Pure Helpers (Bitset, Loop Weight, Opcode Properties, Remat)
// ---------------------------------------------------------------------------

static inline uint64_t wf_b2_loop_weight(uint32_t depth)
{
    static const uint64_t wtbl[5] = { 1u, 10u, 100u, 1000u, 10000u };
    return depth < 5u ? wtbl[depth] : UINT64_C(10000);
}

static inline bool wf_b2_bit_get(const uint64_t* bits, uint32_t i)
{
    return ((bits[i >> 6] >> (i & 63u)) & UINT64_C(1)) != 0u;
}

static inline void wf_b2_bit_set(uint64_t* bits, uint32_t i)
{
    bits[i >> 6] |= (UINT64_C(1) << (i & 63u));
}

static inline bool wf_b2_ir_is_root_side_effect(uint8_t op, uint16_t flags, uint32_t op0)
{
    bool root = false;
    if (op >= WF_IR_OP_BR && op <= WF_IR_OP_UNREACHABLE)
    {
        root = true;
    }
    else if (op == WF_IR_OP_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET ||
             op == WF_IR_OP_AGG_STORE || (op >= WF_IR_OP_ATOMIC_LOAD && op <= WF_IR_OP_FENCE) ||
             (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END) || op == WF_IR_OP_X86_SYS ||
             (op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM))
    {
        root = true;
    }
    else if ((op == WF_IR_OP_LOAD || op == WF_IR_OP_AGG_LOAD) && (flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
    {
        root = true;
    }
    else if (op == WF_IR_OP_ALLOCA && op0 != BUSTER_WF_IR_VAL_NONE)
    {
        root = true;
    }
    return root;
}

static inline bool wf_b2_ir_is_mem_barrier(uint8_t op, uint16_t flags)
{
    bool bar = false;
    if (op == WF_IR_OP_STORE || op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET ||
        op == WF_IR_OP_AGG_STORE || (op >= WF_IR_OP_ATOMIC_LOAD && op <= WF_IR_OP_FENCE) ||
        (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END) || op == WF_IR_OP_X86_SYS)
    {
        bar = true;
    }
    else if ((op == WF_IR_OP_LOAD || op == WF_IR_OP_AGG_LOAD) && (flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
    {
        bar = true;
    }
    return bar;
}

static inline bool wf_b2_ir_is_remat(const WfOptFunc* fn, uint32_t v)
{
    bool remat = false;
    if (v < fn->inst_count)
    {
        const uint8_t op = fn->insts[v].op;
        if (op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST || op == WF_IR_OP_SYMADDR || op == WF_IR_OP_BLOCKADDR ||
            op == WF_IR_OP_UNDEF || (op == WF_IR_OP_ALLOCA && fn->insts[v].op0 == BUSTER_WF_IR_VAL_NONE))
        {
            remat = true;
        }
    }
    return remat;
}

// The types whose arithmetic is several instructions or a library call.
static inline bool wf_b2_type_is_wide(uint8_t ty)
{
    return ty == WF_IR_TY_I128 || ty == WF_IR_TY_F80;
}

static inline bool wf_b2_fits_i32(uint64_t u)
{
    const int64_t s = (int64_t)u;
    return s >= INT32_MIN && s <= INT32_MAX;
}

static inline bool wf_b2_fits_i8(int32_t v)
{
    return v >= -128 && v <= 127;
}

// Map IR ICMP predicate to x86-64 condition code (0..15: o=0,no=1,b=2,ae=3,e=4,ne=5,be=6,a=7,s=8,ns=9,p=10,np=11,l=12,ge=13,le=14,g=15)
static inline uint8_t wf_b2_icmp_to_x86_cc(uint32_t pred)
{
    static const uint8_t tbl[WF_IR_ICMP_COUNT] = {
        [WF_IR_ICMP_EQ] = 4u,   // E
        [WF_IR_ICMP_NE] = 5u,   // NE
        [WF_IR_ICMP_SLT] = 12u, // L
        [WF_IR_ICMP_SLE] = 14u, // LE
        [WF_IR_ICMP_SGT] = 15u, // G
        [WF_IR_ICMP_SGE] = 13u, // GE
        [WF_IR_ICMP_ULT] = 2u,  // B
        [WF_IR_ICMP_ULE] = 6u,  // BE
        [WF_IR_ICMP_UGT] = 7u,  // A
        [WF_IR_ICMP_UGE] = 3u,  // AE
    };
    return pred < WF_IR_ICMP_COUNT ? tbl[pred] : 4u;
}

// The condition for operation WHAT, mask.any or mask.all, after its test: ZF says that the two masks have no bit in common, and CF that
// the first has all of the active one's.
static inline uint8_t wf_b2_mask_cc(uint32_t what)
{
    return what == WF_VEC_KANY ? 5u /* NE */ : 2u /* B */;
}

// The condition after ucomis, which sets ZF, PF and CF for a NaN: a and ae are false then, b and be true. So "less"
// must be ordered as a or ae with the operands swapped (*SWAP), and "greater" unordered as b or be (#5832).
static inline uint8_t wf_b2_fcmp_to_x86_cc(uint32_t pred, bool* swap)
{
    static const uint8_t tbl[WF_IR_FCMP_COUNT] = {
        [WF_IR_FCMP_OEQ] = BUSTER_WF_B2_CC_OEQ, [WF_IR_FCMP_ONE] = 5u,  [WF_IR_FCMP_OLT] = 7u,  [WF_IR_FCMP_OLE] = 3u,
        [WF_IR_FCMP_OGT] = 7u,                  [WF_IR_FCMP_OGE] = 3u,  [WF_IR_FCMP_ORD] = 11u, [WF_IR_FCMP_UNO] = 10u,
        [WF_IR_FCMP_UEQ] = 4u,                  [WF_IR_FCMP_UNE] = BUSTER_WF_B2_CC_UNE,
        [WF_IR_FCMP_ULT] = 2u,                  [WF_IR_FCMP_ULE] = 6u,  [WF_IR_FCMP_UGT] = 2u,  [WF_IR_FCMP_UGE] = 6u,
    };
    *swap = pred == WF_IR_FCMP_OLT || pred == WF_IR_FCMP_OLE || pred == WF_IR_FCMP_UGT || pred == WF_IR_FCMP_UGE;
    return pred < WF_IR_FCMP_COUNT ? tbl[pred] : 4u;
}

static inline uint32_t wf_b2_icmp_swap(uint32_t pred)
{
    static const uint32_t tbl[WF_IR_ICMP_COUNT] = {
        [WF_IR_ICMP_EQ] = WF_IR_ICMP_EQ,   [WF_IR_ICMP_NE] = WF_IR_ICMP_NE,   [WF_IR_ICMP_SLT] = WF_IR_ICMP_SGT,
        [WF_IR_ICMP_SLE] = WF_IR_ICMP_SGE, [WF_IR_ICMP_SGT] = WF_IR_ICMP_SLT, [WF_IR_ICMP_SGE] = WF_IR_ICMP_SLE,
        [WF_IR_ICMP_ULT] = WF_IR_ICMP_UGT, [WF_IR_ICMP_ULE] = WF_IR_ICMP_UGE, [WF_IR_ICMP_UGT] = WF_IR_ICMP_ULT,
        [WF_IR_ICMP_UGE] = WF_IR_ICMP_ULE,
    };
    return pred < WF_IR_ICMP_COUNT ? tbl[pred] : pred;
}

// SysV ABI integer/pointer arg registers (6) and FP arg registers (8)
static const uint8_t wf_b2_sysv_gpr_args[6] = {
    BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
    BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9,
};

// Fixed operand count (0..3) in op0/op1/op2 for standard IR opcodes (PHI, CALL*, ALLOCA handled explicitly)
static inline uint32_t wf_b2_ir_std_op_count(uint8_t op)
{
    return op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
}

// One function's columns, from its rows.
static inline bool wf_b2_soa_build_func(WfOptIrArena* arena, const WfOptFunc* fn, WfOptSoAFunc* sf)
{
    bool ok = true;
    const uint32_t ni = fn->inst_count;
    const uint32_t nh = fn->home_count;
    uint32_t nt = 0u;
    if (nh > 0u && fn->home_write_count > 0u)
    {
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            if (blk->hw_count > 0u && blk->inst_count > 0u)
            {
                const WfOptInst* const t = &fn->insts[blk->inst_off + blk->inst_count - 1u];
                if ((t->op == WF_IR_OP_COND_BR || t->op == WF_IR_OP_BR_TABLE || t->op == WF_IR_OP_INDIRECT_BR) &&
                    t->op0 >= ni && t->op0 < ni + nh)
                {
                    nt += 1u;
                }
            }
        }
    }
    const uint32_t nval = ni + nh + nt;
    const uint32_t np = (ni + 63u) & ~63u;
    const uint32_t vp = (nval + 63u) & ~63u;
    const uint32_t inst_alloc = np == 0u ? 64u : np;
    const uint32_t alloc_n = vp == 0u ? 64u : vp;
    sf->base_fn = fn;
    sf->inst_count = ni;
    sf->inst_pad = inst_alloc;
    sf->home_count = nh;
    sf->val_count = nval;
    sf->val_pad = alloc_n;
    sf->block_count = fn->block_count;
    sf->op = (uint8_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint8_t), 64u);
    sf->ty = (uint8_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint8_t), 64u);
    sf->flags = (uint16_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint16_t), 64u);
    sf->op0 = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
    sf->op1 = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
    sf->op2 = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
    sf->imm_u64 = (uint64_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint64_t), 64u);
    sf->alias_id = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
    sf->meta = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
    if (sf->op == NULL || sf->ty == NULL || sf->flags == NULL || sf->op0 == NULL || sf->op1 == NULL ||
        sf->op2 == NULL || sf->imm_u64 == NULL || sf->alias_id == NULL || sf->meta == NULL)
    {
        ok = false;
    }
    else
    {
        for (uint32_t i = 0u; i < ni; i += 1u)
        {
            const WfOptInst* const ins = &fn->insts[i];
            const WfOptInstAux* const aux = &fn->aux[i];
            sf->op[i] = ins->op;
            sf->ty[i] = ins->ty;
            sf->flags[i] = ins->flags;
            sf->op0[i] = ins->op0;
            sf->op1[i] = ins->op1;
            sf->op2[i] = ins->op2;
            sf->imm_u64[i] = aux->imm_u64;
            sf->alias_id[i] = aux->alias_id;
            sf->meta[i] = aux->meta;
        }
        for (uint32_t h = 0u; h < nh; h += 1u)
        {
            sf->ty[ni + h] = fn->home_tys[h];
        }
        for (uint32_t t = 0u; t < nt; t += 1u)
        {
            sf->ty[ni + nh + t] = WF_IR_TY_I64;
        }
        for (uint32_t i = ni; i < alloc_n; i += 1u)
        {
            sf->op0[i] = BUSTER_WF_IR_VAL_NONE;
            sf->op1[i] = BUSTER_WF_IR_VAL_NONE;
            sf->op2[i] = BUSTER_WF_IR_VAL_NONE;
        }
    }
    return ok;
}

// Materialize native 64B-padded SoA module from loaded WfOptModule (done once at load time before timing!).
static inline bool wf_b2_soa_build_from_mod(const WfOptModule* mod, WfOptSoAModule* out, size_t arena_bytes)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    out->base_mod = mod;
    if (wf_opt_ir_arena_init(&out->arena, arena_bytes))
    {
        out->func_count = mod->func_count;
        const size_t fbytes = (size_t)(mod->func_count == 0u ? 1u : mod->func_count) * sizeof(WfOptSoAFunc);
        out->funcs = (WfOptSoAFunc*)wf_opt_ir_arena_zalloc(&out->arena, fbytes, 64u);
        ok = (out->funcs != NULL);
        for (uint32_t fi = 0u; fi < mod->func_count && ok; fi += 1u)
        {
            ok = wf_b2_soa_build_func(&out->arena, &mod->funcs[fi], &out->funcs[fi]);
        }
        if (!ok)
        {
            wf_opt_ir_arena_destroy(&out->arena);
        }
    }
    return ok;
}

static inline void wf_b2_soa_destroy(WfOptSoAModule* sm)
{
    wf_opt_ir_arena_destroy(&sm->arena);
    memset(sm, 0, sizeof(*sm));
}
