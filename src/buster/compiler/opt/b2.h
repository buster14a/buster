// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 producer-side shared state (#5520, #5523 Opt-2.3), over the layouts of
// compiler/opt/x86_64/mop.h:
//   - Native SoA IR container (WfOptSoAModule / WfOptSoAFunc, 64 B padded columns) for Arm B.
//   - Loop-depth-weighted quality stats, the persistent workspace and the kernels' opcode & predicate helpers.
// The checker (compiler/opt/b2_verify.c) does not include this file (#5834).
// Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-cc).
#pragma once

#include <buster/compiler/opt/x86_64/mop.h>
#include <buster/compiler/opt/ir.c>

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
    bool has_agg_ops;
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
    uint32_t isa;        // what K-Match may select beyond baseline x86-64 (BUSTER_WF_B2_ISA_*)
    bool unshared_slots; // the function calls setjmp: a second return may read a slot whose value the first path was done with
    const WfOptSymbol* syms; // the module's, for BUSTER_WF_IR_SYM_ADDRESS_FIRST, or NULL: any symbol may be in an operand
};

static inline bool wf_b2_work_init_ex(WfOptB2Work* w, size_t arena_bytes, bool use_huge)
{
    memset(w, 0, sizeof(*w));
    w->isa = BUSTER_WF_B2_ISA_ALL;
    return wf_opt_ir_arena_init_ex(&w->arena, arena_bytes, use_huge);
}

static inline bool wf_b2_work_init(WfOptB2Work* w, size_t arena_bytes)
{
    return wf_b2_work_init_ex(w, arena_bytes, true);
}

static inline void wf_b2_work_reset_fn(WfOptB2Work* w)
{
    w->arena.used = 0u;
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
    else if ((op == WF_IR_OP_LOAD || op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_X86_NUL) && (flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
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
    else if ((op == WF_IR_OP_LOAD || op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_X86_NUL) && (flags & BUSTER_WF_IR_F_VOLATILE) != 0u)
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
    pred &= BUSTER_WF_IR_FCMP_PRED_MASK;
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

// Where the instruction syscall has the call's number and its arguments.
static const uint8_t wf_b2_kernel_gpr_args[BUSTER_WF_IR_SYSCALL_ARGS] = {
    BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
    BUSTER_WF_B2_GPR_R10, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9,
};

// The physical return register (rax, rdx, xmm0, xmm1) for part PART of aggregate ABI class CLS, or REG_NONE.
static inline __attribute__((always_inline)) uint8_t wf_b2_abi_result_reg(uint8_t cls, uint32_t part)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t first = wf_ir_abi_part(cls, 0u);
    const bool second = part != 0u && (first == kind || (first > 1u && kind > 1u));
    return kind == 0u   ? (uint8_t)BUSTER_WF_B2_REG_NONE
           : kind == 1u ? (uint8_t)(second ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX)
                        : (uint8_t)(BUSTER_WF_B2_XMM_BASE + (second ? 1u : 0u));
}

// Whether SSA value type TY matches the register class and width of part PART of aggregate ABI class CLS.
static inline __attribute__((always_inline)) bool wf_b2_abi_part_matches_ty(uint8_t cls, uint32_t part, uint8_t ty)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t rc = wf_b2_type_rclass(ty);
    const uint8_t w = wf_b2_type_width(ty);
    bool ok = false;
    if (kind == 1u)
    {
        ok = rc == WF_B2_RC_GPR && ty != WF_IR_TY_I1 && w >= 1u && w <= 8u;
    }
    else if (kind == 2u)
    {
        ok = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
    }
    else if (kind == 3u)
    {
        ok = wf_ir_type_is_vec(ty) && w == wf_ir_abi_part_bytes(cls);
    }
    return ok;
}

// Fixed operand count (0..3) in op0/op1/op2 for standard IR opcodes (PHI, CALL*, ALLOCA handled explicitly)
static inline uint32_t wf_b2_ir_std_op_count(uint8_t op)
{
    return op < WF_IR_OP_COUNT ? (uint32_t)wf_ir_op_operand_count_tbl[op] : 0u;
}

// Four 16-byte rows per load. Only the last group of 16 can be short. Do not form a pointer past its input.
static inline __m512i wf_b2_soa_load4(const void* rows, uint32_t first, uint32_t count)
{
    __m512i v = _mm512_setzero_si512();
    if (count == 16u)
    {
        v = _mm512_loadu_si512((const uint8_t*)rows + 16u * first);
    }
    else if (first < count)
    {
        const __mmask8 mask = (__mmask8)((1u << (2u * (count - first))) - 1u);
        v = _mm512_maskz_loadu_epi64(mask, (const uint8_t*)rows + 16u * first);
    }
    return v;
}

// Separate the two 64-bit halves of each row, then the two 32-bit fields of each half.
// The last stores can extend into the padding, which the caller fills after all the rows are in place.
static inline __attribute__((always_inline)) void wf_b2_soa_transpose16(WfOptSoAFunc* sf, uint32_t i, uint32_t count)
{
    const __m512i even64 = _mm512_setr_epi64(0, 2, 4, 6, 8, 10, 12, 14);
    const __m512i odd64 = _mm512_setr_epi64(1, 3, 5, 7, 9, 11, 13, 15);
    const __m512i even32 = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    const __m512i odd32 = _mm512_setr_epi32(1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);

    const WfOptInst* const insts = sf->base_fn->insts + i;
    const __m512i a = wf_b2_soa_load4(insts, 0u, count);
    const __m512i b = wf_b2_soa_load4(insts, 4u, count);
    const __m512i c = wf_b2_soa_load4(insts, 8u, count);
    const __m512i d = wf_b2_soa_load4(insts, 12u, count);
    const __m512i lo0 = _mm512_permutex2var_epi64(a, even64, b);
    const __m512i lo1 = _mm512_permutex2var_epi64(c, even64, d);
    const __m512i hi0 = _mm512_permutex2var_epi64(a, odd64, b);
    const __m512i hi1 = _mm512_permutex2var_epi64(c, odd64, d);
    const __m512i header = _mm512_permutex2var_epi32(lo0, even32, lo1);
    _mm_storeu_si128((void*)(sf->op + i), _mm512_cvtepi32_epi8(header));
    _mm_storeu_si128((void*)(sf->ty + i), _mm512_cvtepi32_epi8(_mm512_srli_epi32(header, 8)));
    _mm256_storeu_si256((void*)(sf->flags + i), _mm512_cvtepi32_epi16(_mm512_srli_epi32(header, 16)));
    _mm512_store_si512(sf->op0 + i, _mm512_permutex2var_epi32(lo0, odd32, lo1));
    _mm512_store_si512(sf->op1 + i, _mm512_permutex2var_epi32(hi0, even32, hi1));
    _mm512_store_si512(sf->op2 + i, _mm512_permutex2var_epi32(hi0, odd32, hi1));

    const WfOptInstAux* const aux = sf->base_fn->aux + i;
    const __m512i e = wf_b2_soa_load4(aux, 0u, count);
    const __m512i f = wf_b2_soa_load4(aux, 4u, count);
    const __m512i g = wf_b2_soa_load4(aux, 8u, count);
    const __m512i h = wf_b2_soa_load4(aux, 12u, count);
    const __m512i tags0 = _mm512_permutex2var_epi64(e, odd64, f);
    const __m512i tags1 = _mm512_permutex2var_epi64(g, odd64, h);
    _mm512_store_si512(sf->imm_u64 + i, _mm512_permutex2var_epi64(e, even64, f));
    _mm512_store_si512(sf->imm_u64 + i + 8u, _mm512_permutex2var_epi64(g, even64, h));
    _mm512_store_si512(sf->alias_id + i, _mm512_permutex2var_epi32(tags0, even32, tags1));
    _mm512_store_si512(sf->meta + i, _mm512_permutex2var_epi32(tags0, odd32, tags1));
}

// One function's columns, from its rows.
static inline bool wf_b2_soa_build_func(WfOptIrArena* arena, const WfOptFunc* fn, WfOptSoAFunc* sf)
{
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
                    t->op0 >= ni && t->op0 - ni < nh)
                {
                    nt += 1u;
                }
            }
        }
    }
    const size_t nval = (size_t)ni + nh + nt;
    const size_t pad = nval == 0u ? 64u : (nval + 63u) & ~(size_t)63u;
    // The two 16-byte rows become nine columns. Each column spans a multiple of 64 bytes.
    uint8_t* const data = pad <= UINT32_MAX ? (uint8_t*)wf_opt_ir_arena_alloc(arena, 32u * pad, 64u) : NULL;
    if (data != NULL)
    {
        sf->base_fn = fn;
        sf->inst_count = ni;
        sf->inst_pad = ni == 0u ? 64u : (ni + 63u) & ~63u;
        sf->home_count = nh;
        sf->val_count = (uint32_t)nval;
        sf->val_pad = (uint32_t)pad;
        sf->block_count = fn->block_count;
        sf->has_agg_ops = (fn->flags & BUSTER_WF_IR_FN_HAS_AGG_OPS) != 0u;
        sf->op = data;
        sf->ty = data + pad;
        sf->flags = (uint16_t*)(data + 2u * pad);
        sf->op0 = (uint32_t*)(data + 4u * pad);
        sf->op1 = (uint32_t*)(data + 8u * pad);
        sf->op2 = (uint32_t*)(data + 12u * pad);
        sf->imm_u64 = (uint64_t*)(data + 16u * pad);
        sf->alias_id = (uint32_t*)(data + 24u * pad);
        sf->meta = (uint32_t*)(data + 28u * pad);

        uint32_t i = 0u;
        for (; ni - i >= 16u; i += 16u)
        {
            wf_b2_soa_transpose16(sf, i, 16u);
        }
        if (i < ni)
        {
            wf_b2_soa_transpose16(sf, i, ni - i);
        }

        // Only the suffix needs initializing, even when reusing dirty arena storage.
        const size_t tail = pad - ni;
        memset(sf->op + ni, 0, tail);
        if (nh > 0u)
        {
            memcpy(sf->ty + ni, fn->home_tys, nh);
        }
        memset(sf->ty + ni + nh, WF_IR_TY_I64, nt);
        memset(sf->ty + nval, 0, pad - nval);
        memset(sf->flags + ni, 0, tail * sizeof(*sf->flags));
        memset(sf->op0 + ni, 0xff, tail * sizeof(*sf->op0));
        memset(sf->op1 + ni, 0xff, tail * sizeof(*sf->op1));
        memset(sf->op2 + ni, 0xff, tail * sizeof(*sf->op2));
        memset(sf->imm_u64 + ni, 0, tail * sizeof(*sf->imm_u64));
        memset(sf->alias_id + ni, 0, tail * sizeof(*sf->alias_id));
        memset(sf->meta + ni, 0, tail * sizeof(*sf->meta));
    }
    return data != NULL;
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
