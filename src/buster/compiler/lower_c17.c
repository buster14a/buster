// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 4/5 Cold C17 Codegen & Semantics Module:
//   - Raw x86-64 SSE2 scalar FP (NaN-exact comparisons, int/u64 <-> float/double), movabs, rep movsb, bsr/bsf/bswap
//   - Bitfield load/store, C17 integer/FP/bool casts, SysV x86-64 variadic prologue & va_start/va_arg/va_copy
//   - Attributes/asm symbol renaming, WfArrayInfo & WfFnSig tables, __builtin_offsetof, _Generic
//   - Full C17 call lowering (indirect calls, >6 stack args, FP xmm0..7 + al=n_xmm, struct pass/return)
// Every function lives in .text.wf_cold (BUSTER_WF_PRESERVE_WARM) -> ZERO hot OpCache/L1I impact!
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_INCOMPLETE_CALL "a function takes or returns an incomplete type"

// Forward declarations from compiler/lower.c (included after this file's declarations or via lower.c):
static inline __attribute__((always_inline)) void wf_check_result_type(WfEngine* eng, uint32_t rty);
BUSTER_WF_PRESERVE_COLD static void wf_eval_builtin_arg_cold(WfEngine* eng, uint8_t type, uint32_t as, uint32_t ae, uint8_t reg, uint32_t outer_live);
BUSTER_WF_PRESERVE_TAIL_COLD static uint32_t wf_shuffle_type_cold(WfEngine* eng, uint32_t vty, uint32_t lanes);
static inline __attribute__((always_inline)) WfVal wf_lower_expr_slice(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg);
static inline __attribute__((always_inline)) bool wf_convert_arg_invalid(WfEngine* eng, uint32_t dst, WfVal v);
static inline void wf_convert_string_arg(WfEngine* eng, uint32_t dst, uint32_t p);
static inline __attribute__((always_inline)) void wf_check_open_arg(WfEngine* eng, uint32_t src);
BUSTER_WF_PRESERVE_COLD_OZ static void wf_call_through_check_cold(WfEngine* eng, uint32_t ty, uint32_t nargs);
static inline __attribute__((always_inline)) WfVal wf_lower_expr_complex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);
static int64_t wf_eval_const_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next);
BUSTER_WF_COLD_OZ static bool wf_arg_needs_eval_cold(const WfEngine* eng, uint32_t start, uint32_t end);
BUSTER_WF_COLD_OZ static WfVal wf_emit_assign_op(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg);
BUSTER_WF_WARM_OZ static uint32_t wf_type_byte_size(WfEngine* eng, uint32_t t);
static inline uint32_t wf_type_align(WfEngine* eng, uint32_t t);
static inline __attribute__((always_inline)) WfVal wf_member_lookup(WfEngine* eng, uint32_t struct_id, uint32_t field_id);
BUSTER_WF_COLD_OZ static uint32_t wf_intern_undef_sym_cold(WfEngine* eng, uint32_t ident_id);
BUSTER_WF_UNLIKELY_OZ static void wf_call_save_regs_cold(WfEngine* eng, uint32_t save_mask);
BUSTER_WF_UNLIKELY_OZ static void wf_call_restore_regs_cold(WfEngine* eng, uint32_t save_mask);
BUSTER_WF_COLD_OZ static uint32_t wf_unescape_str_cold(WfEngine* eng, const uint8_t* sp, uint32_t slen, uint8_t* dp);
BUSTER_WF_COLD_OZ static uint32_t wf_unescape_adj_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* dst, uint32_t dst_cap);
BUSTER_WF_COLD_OZ static uint32_t wf_parse_type_name_cold(WfEngine* eng, uint32_t cp, uint32_t end, WfWalk walk, WfType* out);
BUSTER_WF_WARM_OZ static WfVal wf_lower_expr_slice_ex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);
BUSTER_WF_PRESERVE_COLD static WfVal wf_emit_atomic_read_cold(WfEngine* eng, WfVal v);
BUSTER_WF_PRESERVE_COLD static WfVal wf_emit_atomic_argument_cold(WfEngine* eng, WfVal av, uint32_t pty);
// What outer_live may say besides, to have an object's place and not what an atomic one has (compiler/lower_atomic.c),
// or for an expression whose value nobody uses.
#define BUSTER_WF_LIVE_PLACE (UINT32_C(1) << 30)
#define BUSTER_WF_LIVE_UNUSED (UINT32_C(1) << 31)
BUSTER_WF_PRESERVE_COLD static WfVal wf_cx_convert_cold(WfEngine* eng, WfVal v, uint32_t cty);
BUSTER_WF_PRESERVE_COLD static WfVal wf_cx_to_real_cold(WfEngine* eng, WfVal v, uint32_t dst_ty, uint8_t dst_reg);
BUSTER_WF_PRESERVE_COLD static WfVal wf_cx_truth_cold(WfEngine* eng, WfVal v, uint8_t dst_reg);
BUSTER_WF_COLD_END_OZ static bool wf_dead_begin_cold(WfEngine* eng);
BUSTER_WF_COLD_END_OZ static void wf_dead_end_cold(WfEngine* eng, bool outermost, bool declares);

// ---------------------------------------------------------------------------
// 1. Raw x86-64 Cold Emitters (movabs, rep movsb, SSE2 FP, bsr/bsf/bswap)
// ---------------------------------------------------------------------------

BUSTER_WF_COLD_OZ
static void wf_emit_movabs_i64_cold(WfEngine* eng, uint8_t reg, uint64_t val)
{
    const uint32_t w0 = (uint32_t)(0x48u | ((reg >> 3) & 1u)) |
                        ((uint32_t)(0xB8u | (reg & 7u)) << 8) |
                        ((uint32_t)(val & 0xFFFFu) << 16);
    const uint32_t w1 = (uint32_t)(val >> 16);
    const uint32_t w2 = (uint32_t)(val >> 48);
    const uint32_t mc = eng->mop_count;
    wf_store_mop32(eng, mc, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w0);
    wf_store_mop32(eng, mc + 1u, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w1);
    wf_store_mop32(eng, mc + 2u, (2u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w2);
    eng->mop_count = mc + 3u;
    if (BUSTER_UNLIKELY(mc + 3u >= BUSTER_WF_MOP_MID_FLUSH_AT))
    {
        wf_encode_flush(eng);
    }
}

// A constant byte offset or 64-bit immediate fits the 32-bit sign-extended field when it round-trips through int32_t (#5310, #5309).
static inline bool wf_disp_fits32(uint64_t disp)
{
    return (int64_t)disp == (int64_t)(int32_t)disp;
}

// Decode a scalar integer WF_VAL_IMM to its exact 64-bit value:
// sub-64 unsigned values (u8/u16/u32/_Bool) zero-extend; signed values and all 64-bit immediates sign-extend (#5309).
static inline uint64_t wf_imm_to_u64(WfVal v, uint32_t ty)
{
    const int32_t d = wf_val_disp(v);
    const bool zext = ((ty & BUSTER_WF_TY_UNSIGNED) != 0u) && ((ty & 3u) < 3u);
    return zext ? (uint64_t)(uint32_t)d : (uint64_t)(int64_t)d;
}

// Pack a 64-bit integer constant as WF_VAL_IMM when it fits sign-extended int32_t; otherwise materialize into dst_reg
// with 32-bit zero-extending mov (0x80000000..0xffffffff) or movabs (#5309).
static inline WfVal wf_pack_or_emit_i64(WfEngine* eng, uint32_t ty, uint64_t val, uint8_t dst_reg)
{
    WfVal result;
    if (wf_disp_fits32(val))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ty, (int32_t)val);
    }
    else if ((val >> 32) == 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, dst_reg, 0u, 0u, 0u, (int32_t)(uint32_t)val));
        result = wf_val_pack(dst_reg, 0u, ty, 0);
        wf_const_val_record_i64_cold(eng, result, ty, val);
    }
    else
    {
        wf_emit_movabs_i64_cold(eng, dst_reg, val);
        result = wf_val_pack(dst_reg, 0u, ty, 0);
        wf_const_val_record_i64_cold(eng, result, ty, val);
    }
    return result;
}

// Aggregate zeroing of 16 bytes or more stores xmm15 with SSE2 movups (#5287): baseline x86-64, caller-saved in the SysV
// ABI, and never used by the engine's floating-point code (xmm0..xmm7), so it holds nothing across these sequences.
#define BUSTER_WF_XMM_SCRATCH 15u
// Largest copy done with 8-byte moves through r11; longer ones keep rep movsb (#5287).
#define BUSTER_WF_GP_COPY_MAX 64u

// mov r11/r11d, [base+disp] or mov [base+disp], r11/r11d (size_log2 3 or 2). An RSP base (stack arguments) is two raw
// mops, REX 89/8B ModRM SIB then the displacement, as wf_call_emit_stack_args_cold's stores avoid the encoder's km_sib
// fallback; the caller leaves room in the mop ring.
static inline __attribute__((always_inline)) void wf_emit_r11_mem(WfEngine* eng, bool is_store, uint32_t size_log2, uint8_t base, int32_t disp)
{
    if (base == WF_REG_RSP)
    {
        const bool d8 = disp >= -128 && disp <= 127;
        const uint32_t w0 = (size_log2 == 3u ? 0x4Cu : 0x44u) | ((is_store ? 0x89u : 0x8Bu) << 8) | ((d8 ? 0x5Cu : 0x9Cu) << 16) | (0x24u << 24);
        const uint32_t mc = eng->mop_count;
        wf_store_mop32(eng, mc, (4u << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), w0);
        wf_store_mop32(eng, mc + 1u, ((d8 ? 1u : 4u) << 16) | (BUSTER_WF_MOP_FLAG_RAW << 20), d8 ? (uint32_t)(uint8_t)disp : (uint32_t)disp);
        eng->mop_count = mc + 2u;
    }
    else
    {
        const uint32_t op = is_store ? WF_MOP_STORE_DISP : WF_MOP_LOAD_DISP;
        wf_emit_mop_fast(eng, wf_mop_pack(op, size_log2, WF_REG_R11, base, 0u, 0u, disp));
    }
}

// Copies of 9..64 bytes that wf_emit_rep_movsb_cold's 12/16/24/32-byte path leaves out (other sizes, an [rsp+disp]
// operand) as 8-byte moves through r11 (#5287): a 4-byte remainder moves alone, any other as an 8-byte move ending at
// nbytes that overlaps the one before it. GP loads of the source's own 8-byte stores forward on Zen 5, where a 16-byte
// movups load spanning two of them does not (radbin --rdi raddbg ran 16% slower with movups copies, 5% faster than
// rep movsb with these). On one base, the destination may not start inside the source (a forward copy would read what
// it wrote) nor, with an overlapping remainder, end inside it. Returns false, emitting nothing, for a copy it leaves to
// rep movsb.
BUSTER_WF_COLD_OZ
static bool wf_emit_copy_gp_cold(WfEngine* eng, uint8_t dst_base, int32_t dst_disp, uint8_t src_base, int32_t src_disp, uint32_t nbytes)
{
    const uint32_t rem = nbytes & 7u;
    const uint64_t gap = (uint64_t)((int64_t)dst_disp - (int64_t)src_disp);
    const bool ahead = gap - 1u < (uint64_t)nbytes - 1u;
    const bool behind = gap + nbytes - 1u < (uint64_t)nbytes - 1u && rem != 0u && rem != 4u;
    const bool ok = nbytes - 9u < BUSTER_WF_GP_COPY_MAX - 8u && dst_base != WF_REG_R11 && src_base != WF_REG_R11 &&
                    (dst_base != src_base || !(ahead || behind));
    if (ok)
    {
        wf_maybe_flush_mops(eng);
        uint32_t off = 0u;
        for (; off + 8u <= nbytes; off += 8u)
        {
            wf_emit_r11_mem(eng, false, 3u, src_base, src_disp + (int32_t)off);
            wf_emit_r11_mem(eng, true, 3u, dst_base, dst_disp + (int32_t)off);
        }
        if (rem != 0u)
        {
            const int32_t tail = rem == 4u ? (int32_t)off : (int32_t)nbytes - 8;
            const uint32_t tail_log2 = rem == 4u ? 2u : 3u;
            wf_emit_r11_mem(eng, false, tail_log2, src_base, src_disp + tail);
            wf_emit_r11_mem(eng, true, tail_log2, dst_base, dst_disp + tail);
        }
    }
    return ok;
}

BUSTER_WF_COLD_OZ
static void wf_emit_rep_movsb_cold(WfEngine* eng, uint8_t dst_base, int32_t dst_disp, uint8_t src_base, int32_t src_disp, uint32_t nbytes)
{
    if (nbytes != 0u)
    {
        // Fast inline copy for <= 8 bytes without touching rdi/rsi/rcx!
        if ((nbytes == 8u || nbytes == 4u || nbytes == 2u || nbytes == 1u) && dst_base != WF_REG_R11 && src_base != WF_REG_R11)
        {
            const uint32_t lop = nbytes == 8u ? WF_MOP_LOAD_DISP : (nbytes == 4u ? WF_MOP_LOAD_DISP : (nbytes == 2u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP8U));
            const uint32_t sop = nbytes == 8u ? WF_MOP_STORE_DISP : (nbytes == 4u ? WF_MOP_STORE_DISP : (nbytes == 2u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP8));
            const uint32_t sz = nbytes == 8u ? 3u : 2u;
            wf_emit_mop_fast(eng, wf_mop_pack(lop, sz, WF_REG_R11, src_base, 0u, 0u, src_disp));
            wf_emit_mop_fast(eng, wf_mop_pack(sop, sz, WF_REG_R11, dst_base, 0u, 0u, dst_disp));
        }
        else
        {
            // Fast inline copy for 12/16/24/32-byte structs (e.g. RAD String8/Rng1U64/Vec4F32): 4..8 mops vs 11 mops + rep movsb!
            if ((nbytes == 16u || nbytes == 24u || nbytes == 32u || nbytes == 12u) &&
                dst_base != WF_REG_R11 && src_base != WF_REG_R11 &&
                dst_base != WF_REG_RSP && src_base != WF_REG_RSP &&
                !(dst_base == src_base && dst_disp > src_disp && dst_disp < src_disp + (int32_t)nbytes))
            {
                uint32_t off = 0u;
                for (; off + 8u <= nbytes; off += 8u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, src_base, 0u, 0u, src_disp + (int32_t)off));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, dst_base, 0u, 0u, dst_disp + (int32_t)off));
                }
                if (off < nbytes)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, src_base, 0u, 0u, src_disp + (int32_t)off));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_R11, dst_base, 0u, 0u, dst_disp + (int32_t)off));
                }
            }
            else if (!wf_emit_copy_gp_cold(eng, dst_base, dst_disp, src_base, src_disp, nbytes))
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
                const bool use_r10 = (dst_base == WF_REG_R11);
                const uint8_t s_tmp = use_r10 ? WF_REG_R10 : WF_REG_R11;
                if (use_r10)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                }
                const int32_t push_adj = use_r10 ? 32 : 24;
                const int32_t adj_src = src_base == WF_REG_RSP ? (src_disp + push_adj) : src_disp;
                const int32_t adj_dst = dst_base == WF_REG_RSP ? (dst_disp + push_adj) : dst_disp;
                if (src_base == WF_REG_RSP)
                {
                    uint8_t leab[8] = { 0x4Cu, 0x8Du, (uint8_t)(0x84u | ((s_tmp & 7u) << 3)), 0x24u, 0, 0, 0, 0 }; // lea r10/r11, [rsp+disp32]
                    memcpy(leab + 4, &adj_src, 4u);
                    wf_emit_raw_cold(eng, leab, 8u);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, s_tmp, src_base, 0u, 0u, adj_src));
                }
                if (dst_base == WF_REG_RSP)
                {
                    uint8_t leab[8] = { 0x48u, 0x8Du, 0xBCu, 0x24u, 0, 0, 0, 0 }; // lea rdi, [rsp+disp32]
                    memcpy(leab + 4, &adj_dst, 4u);
                    wf_emit_raw_cold(eng, leab, 8u);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDI, dst_base, 0u, 0u, adj_dst));
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RSI, s_tmp, 0u, 0u, 0));
                if (use_r10)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, (int32_t)nbytes));
                static const uint8_t rep_movsb[2] = { 0xF3u, 0xA4u };
                wf_emit_raw_cold(eng, rep_movsb, 2u);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
            }
        }
    }
}

// System V AMD64 ABI classification for <=16B aggregates, vectors, __int128, and long double.
// Cached in upper 5 bits of WfStructInfo.complete (bits 3..7; 0 = uncached) so warm, cold,
// callee prologue, and callee return paths share one exact classifier and never disagree.
enum WfSysvAbiClass
{
    WF_SYSV_NONE = 0,
    WF_SYSV_EMPTY = 1,
    WF_SYSV_MEMORY = 2,
    WF_SYSV_X87 = 3,
    WF_SYSV_INT = 4,
    WF_SYSV_INT_INT = 5,
    WF_SYSV_SSE = 6,
    WF_SYSV_SSE_SSE = 7,
    WF_SYSV_INT_SSE = 8,
    WF_SYSV_SSE_INT = 9,
    WF_SYSV_PAD_INT = 10,
    WF_SYSV_PAD_SSE = 11,
    WF_SYSV_VEC16 = 12,
    WF_SYSV_X87_PAIR = 13, // long double _Complex: in memory as an argument, in st(0) and st(1) as a return value
    WF_SYSV_DOUBLE1 = 14,  // a vector of one double: in memory as an argument, in xmm0 as a return value, as clang has it (#6048)
    // One ymm or zmm register, by the type's size, with buster-opt and a target that has it (#5849). A variadic function's
    // unnamed argument is in memory instead.
    WF_SYSV_WIDE = 15,
};

static inline __attribute__((always_inline)) bool wf_sysv_is_wide(uint32_t cls)
{
    return cls == WF_SYSV_WIDE;
}

static const uint8_t wf_sysv_need_gp[16] = {
    0u,
    0u,
    0u,
    0u,
    1u,
    2u,
    0u,
    0u,
    1u,
    1u,
    1u,
    0u,
    0u,
    0u,
    0u,
    0u,
};

static const uint8_t wf_sysv_need_fp[16] = {
    0u,
    0u,
    0u,
    0u,
    0u,
    0u,
    1u,
    2u,
    1u,
    1u,
    0u,
    1u,
    1u,
    0u,
    0u,
    1u, // WF_SYSV_WIDE
};

static inline uint8_t wf_sysv_merge_eb(uint8_t a, uint8_t b)
{
    uint8_t out;
    if (a == b)
    {
        out = a;
    }
    else if (a == 0u)
    {
        out = b;
    }
    else if (b == 0u)
    {
        out = a;
    }
    else if (a == 6u || b == 6u)
    {
        out = 6u;
    }
    else if (a == 3u || b == 3u)
    {
        out = 3u;
    }
    else if (a == 4u || b == 4u || a == 5u || b == 5u)
    {
        out = 6u;
    }
    else
    {
        out = 1u;
    }
    return out;
}

// A vector of one double. System V's MEMORY class for clang and gcc, unlike every other vector of 8 bytes, also as a
// member (#6048).
static inline bool wf_si_is_double1(const WfStructInfo* si)
{
    return si->is_vector && si->size == 8u && wf_ty_is_f64(si->vec_elem_ty);
}

typedef struct WfAbiFrame WfAbiFrame;
struct WfAbiFrame
{
    uint32_t id;
    uint32_t idx;
    uint32_t off;
    bool is_arr;
};

BUSTER_WF_COLD_END
static bool wf_abi_grow_stack_cold(
    WfEngine* eng, WfAbiFrame** stk_io, const WfAbiFrame* inline_buf, uint32_t* cap_io, uint32_t sp, size_t* bytes_io)
{
    const uint32_t new_cap = *cap_io < 128u ? 256u : (*cap_io * 2u);
    const size_t new_bytes = (size_t)new_cap * sizeof(WfAbiFrame);
    void* const m = mmap(NULL, new_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ok = m != MAP_FAILED;
    if (ok)
    {
        memcpy(m, *stk_io, (size_t)sp * sizeof(WfAbiFrame));
        if (*stk_io != inline_buf)
        {
            (void)munmap(*stk_io, *bytes_io);
        }
        *stk_io = (WfAbiFrame*)m;
        *cap_io = new_cap;
        *bytes_io = new_bytes;
    }
    else
    {
        wf_fail_cold(eng, "no memory for SysV ABI classification");
    }
    return ok;
}

BUSTER_WF_COLD_END
static uint32_t* wf_abi_alloc_seen_cold(WfEngine* eng, size_t* bytes_io)
{
    const size_t bytes = ((size_t)eng->struct_count + 1u) * sizeof(uint32_t);
    void* const m = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint32_t* out = NULL;
    if (m != MAP_FAILED)
    {
        *bytes_io = bytes;
        out = (uint32_t*)m;
    }
    else
    {
        wf_fail_cold(eng, "no memory for SysV ABI classification");
    }
    return out;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_sysv_classify_struct_cold(WfEngine* eng, uint32_t sid)
{
    uint32_t result = WF_SYSV_MEMORY;
    if (sid != 0u && sid <= eng->struct_count)
    {
        wf_ensure_struct_parsed(eng, sid);
        const WfStructInfo si0 = eng->structs[sid];
        if ((si0.complete & 1u) != 0u)
        {
            const uint32_t cached = si0.complete >> 3;
            if (cached != 0u)
            {
                result = cached;
            }
            else
            {
                const bool top_atomic = wf_si_is_atomic(&si0) && si0.first_field == 0u;
                const uint32_t eff_sid = top_atomic ? ((si0.vec_elem_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : sid;
                const WfStructInfo si_eff = top_atomic && eff_sid != 0u && eff_sid <= eng->struct_count ? eng->structs[eff_sid] : si0;
                uint8_t cls;
                if (si_eff.is_vector)
                {
                    if (si_eff.size == 16u)
                    {
                        cls = WF_SYSV_VEC16;
                    }
                    else if (si_eff.size == 8u)
                    {
                        cls = wf_si_is_double1(&si_eff) ? WF_SYSV_DOUBLE1 : WF_SYSV_SSE;
                    }
                    else if (si_eff.size == 0u)
                    {
                        cls = WF_SYSV_EMPTY;
                    }
                    else if (si_eff.size > 16u)
                    {
#if BUSTER_WF_OPT
                        bool in_array = false;
                        cls = (uint8_t)wf_opt_wide_class_cold(eng, eff_sid, &in_array);
#else
                        cls = WF_SYSV_MEMORY;
#endif
                    }
                    else
                    {
                        cls = WF_SYSV_INT;
                    }
                }
                else if (wf_si_is_complex(&si_eff))
                {
                    // float _Complex packs into one SSE eightbyte, double _Complex takes two; long double _Complex
                    // is COMPLEX_X87: in memory as an argument, in st(0) and st(1) as a return value (#5562).
                    cls = si_eff.size == 8u ? WF_SYSV_SSE : (si_eff.size == 16u ? WF_SYSV_SSE_SSE : WF_SYSV_X87_PAIR);
                }
                else if (si0.size == 0u)
                {
                    cls = WF_SYSV_EMPTY;
                }
                else if (si0.size > 16u)
                {
#if BUSTER_WF_OPT
                    bool in_array = false;
                    cls = (uint8_t)wf_opt_wide_class_cold(eng, sid, &in_array);
#else
                    cls = WF_SYSV_MEMORY;
#endif
                }
                else
                {
                    // Per-eightbyte SysV class tags: 0=NO_CLASS, 1=SSE, 2=SSEUP, 3=INT, 4=X87, 5=X87UP, 6=MEMORY
                    uint8_t eb[2] = {
                        0u,
                        0u,
                    };
                    WfAbiFrame stk_buf[32];
                    WfAbiFrame* stk = stk_buf;
                    uint32_t stk_cap = 32u;
                    size_t stk_bytes = 0u;
                    uint32_t* seen = NULL;
                    size_t seen_bytes = 0u;
                    uint32_t seen_limit = 0u;
                    uint32_t steps = 0u;
                    uint32_t sp = 0u;
                    if (si0.first_field != 0u)
                    {
                        stk[sp++] = (WfAbiFrame){
                            .id = sid,
                            .idx = si0.first_field,
                            .off = 0u,
                            .is_arr = false,
                        };
                    }
                    while (sp > 0u && eb[0] != 6u)
                    {
                        steps += 1u;
                        if (BUSTER_UNLIKELY(steps == 64u && seen == NULL))
                        {
                            seen_limit = eng->struct_count;
                            seen = wf_abi_alloc_seen_cold(eng, &seen_bytes);
                            if (seen == NULL)
                            {
                                eb[0] = 6u;
                                break;
                            }
                        }
                        WfAbiFrame* const fr = &stk[sp - 1u];
                        bool have_item = false;
                        uint32_t item_ty = 0u;
                        uint32_t item_off = 0u;
                        if (fr->is_arr)
                        {
                            const WfArrayInfo ai = eng->arr_info[fr->id];
                            const uint32_t count = ai.elem_stride == 0u && ai.elem_count > 1u ? 1u : ai.elem_count;
                            if (fr->idx >= count)
                            {
                                sp -= 1u;
                            }
                            else
                            {
                                item_ty = ai.elem_type;
                                item_off = fr->off + fr->idx * ai.elem_stride;
                                fr->idx += 1u;
                                have_item = true;
                            }
                        }
                        else
                        {
                            if (fr->idx == 0u)
                            {
                                sp -= 1u;
                            }
                            else
                            {
                                const WfStructField sf = eng->struct_fields[fr->idx];
                                fr->idx = sf.next_field;
                                const uint32_t foff = fr->off + sf.byte_off;
                                if (wf_ty_is_bitfield(sf.field_type))
                                {
                                    const uint32_t bw = (sf.bf_meta >> 8) & 0xffu;
                                    if (bw > 0u)
                                    {
                                        const uint64_t b0 = (uint64_t)foff * 8u + (uint64_t)wf_field_bit_off(&sf);
                                        const uint64_t b1 = b0 + (uint64_t)bw - 1u;
                                        const uint32_t e0 = (uint32_t)(b0 >> 6);
                                        const uint32_t e1 = (uint32_t)(b1 >> 6);
                                        if (e0 >= 2u || e1 >= 2u)
                                        {
                                            eb[0] = 6u;
                                        }
                                        else
                                        {
                                            eb[e0] = wf_sysv_merge_eb(eb[e0], 3u);
                                            if (e1 != e0)
                                            {
                                                eb[e1] = wf_sysv_merge_eb(eb[e1], 3u);
                                            }
                                        }
                                    }
                                }
                                else
                                {
                                    item_ty = sf.field_type;
                                    item_off = foff;
                                    have_item = true;
                                }
                            }
                        }
                        if (have_item)
                        {
                            if ((item_ty & BUSTER_WF_TY_ARRAY) != 0u)
                            {
                                const uint32_t aid = wf_ty_arr_id(item_ty);
                                if (aid != 0u && aid <= eng->arr_count)
                                {
                                    const WfArrayInfo ai = eng->arr_info[aid];
                                    if (ai.elem_count == 0u)
                                    {
                                        const uint32_t nat_al = wf_type_align(eng, item_ty);
                                        if (nat_al > 1u && (item_off & (nat_al - 1u)) != 0u)
                                        {
                                            eb[0] = 6u;
                                        }
                                    }
                                    // Of an array that is too large, an error, total_bytes is 0.
                                    else if (item_off + (uint64_t)ai.elem_stride * ai.elem_count > 16u)
                                    {
                                        eb[0] = 6u;
                                    }
                                    else if (BUSTER_UNLIKELY(sp >= stk_cap) &&
                                             !wf_abi_grow_stack_cold(eng, &stk, stk_buf, &stk_cap, sp, &stk_bytes))
                                    {
                                        eb[0] = 6u;
                                    }
                                    else
                                    {
                                        stk[sp++] = (WfAbiFrame){
                                            .id = aid,
                                            .idx = 0u,
                                            .off = item_off,
                                            .is_arr = true,
                                        };
                                    }
                                }
                            }
                            else if ((item_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
                            {
                                const uint32_t nsid = (item_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                                if (nsid == 0u || nsid > eng->struct_count)
                                {
                                    eb[0] = 6u;
                                }
                                else
                                {
                                    wf_ensure_struct_parsed(eng, nsid);
                                    WfStructInfo nsi = eng->structs[nsid];
                                    if ((nsi.complete & 1u) == 0u || nsi.size > 16u || item_off + nsi.size > 16u)
                                    {
                                        eb[0] = 6u;
                                    }
                                    else
                                    {
                                        if (wf_si_is_atomic(&nsi) && nsi.first_field == 0u)
                                        {
                                            const uint32_t usid = (nsi.vec_elem_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                                            if (usid != 0u && usid <= eng->struct_count)
                                            {
                                                nsi = eng->structs[usid];
                                            }
                                        }
                                        if (nsi.is_vector)
                                        {
                                            const uint32_t nat_al = nsi.size > 0u ? nsi.size : 1u;
                                            if ((item_off & (nat_al - 1u)) != 0u || wf_si_is_double1(&nsi))
                                            {
                                                eb[0] = 6u;
                                            }
                                            else if (nsi.size == 16u)
                                            {
                                                eb[0] = wf_sysv_merge_eb(eb[0], 1u);
                                                eb[1] = wf_sysv_merge_eb(eb[1], 2u);
                                            }
                                            else if (nsi.size == 8u)
                                            {
                                                eb[item_off >> 3] = wf_sysv_merge_eb(eb[item_off >> 3], 1u);
                                            }
                                            else if (nsi.size > 0u)
                                            {
                                                eb[item_off >> 3] = wf_sysv_merge_eb(eb[item_off >> 3], 3u);
                                            }
                                        }
                                        else if (wf_si_is_complex(&nsi))
                                        {
                                            // Both parts are SSE; an unaligned complex field puts the struct in memory (#6955).
                                            const uint32_t nat_al = nsi.align > 0u ? nsi.align : 1u;
                                            if ((item_off & (nat_al - 1u)) != 0u)
                                            {
                                                eb[0] = 6u;
                                            }
                                            else
                                            {
                                                eb[item_off >> 3] = wf_sysv_merge_eb(eb[item_off >> 3], 1u);
                                                eb[(item_off + nsi.size - 1u) >> 3] = wf_sysv_merge_eb(eb[(item_off + nsi.size - 1u) >> 3], 1u);
                                            }
                                        }
                                        else if (nsi.first_field != 0u)
                                        {
                                            bool visit = true;
                                            if (BUSTER_UNLIKELY(seen != NULL) && nsid <= seen_limit && item_off <= 16u)
                                            {
                                                const uint32_t bit = UINT32_C(1) << item_off;
                                                visit = (seen[nsid] & bit) == 0u;
                                                seen[nsid] |= bit;
                                            }
                                            if (visit)
                                            {
                                                if (BUSTER_UNLIKELY(sp >= stk_cap) &&
                                                    !wf_abi_grow_stack_cold(eng, &stk, stk_buf, &stk_cap, sp, &stk_bytes))
                                                {
                                                    eb[0] = 6u;
                                                }
                                                else
                                                {
                                                    stk[sp++] = (WfAbiFrame){
                                                        .id = nsid,
                                                        .idx = nsi.first_field,
                                                        .off = item_off,
                                                        .is_arr = false,
                                                    };
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            else if (wf_ty_is_ldouble(item_ty))
                            {
                                if ((item_off & 15u) != 0u)
                                {
                                    eb[0] = 6u;
                                }
                                else if (wf_ty_is_float128(item_ty))
                                {
                                    // binary128 is SSE then SSEUP, one XMM register like a 16-byte vector.
                                    eb[0] = wf_sysv_merge_eb(eb[0], 1u);
                                    eb[1] = wf_sysv_merge_eb(eb[1], 2u);
                                }
                                else
                                {
                                    eb[0] = wf_sysv_merge_eb(eb[0], 4u);
                                    eb[1] = wf_sysv_merge_eb(eb[1], 5u);
                                }
                            }
                            else if (wf_ty_is_i128(item_ty))
                            {
                                if ((item_off & 15u) != 0u)
                                {
                                    eb[0] = 6u;
                                }
                                else
                                {
                                    eb[0] = wf_sysv_merge_eb(eb[0], 3u);
                                    eb[1] = wf_sysv_merge_eb(eb[1], 3u);
                                }
                            }
                            else if (wf_ty_is_float(item_ty))
                            {
                                const uint32_t nat_al = wf_ty_is_f64(item_ty) ? 8u : 4u;
                                if ((item_off & (nat_al - 1u)) != 0u || (item_off >> 3) >= 2u)
                                {
                                    eb[0] = 6u;
                                }
                                else
                                {
                                    eb[item_off >> 3] = wf_sysv_merge_eb(eb[item_off >> 3], 1u);
                                }
                            }
                            else
                            {
                                const uint32_t nat_al = UINT32_C(1) << wf_ty_size_log2(item_ty);
                                if ((item_off & (nat_al - 1u)) != 0u || (item_off >> 3) >= 2u)
                                {
                                    eb[0] = 6u;
                                }
                                else
                                {
                                    eb[item_off >> 3] = wf_sysv_merge_eb(eb[item_off >> 3], 3u);
                                }
                            }
                        }
                    }

                    if (BUSTER_UNLIKELY(stk != stk_buf))
                    {
                        (void)munmap(stk, stk_bytes);
                    }
                    if (BUSTER_UNLIKELY(seen != NULL))
                    {
                        (void)munmap(seen, seen_bytes);
                    }

                    if (eb[0] == 6u || eb[1] == 6u)
                    {
                        cls = WF_SYSV_MEMORY;
                    }
                    else if (eb[1] == 5u && eb[0] != 4u)
                    {
                        cls = WF_SYSV_MEMORY;
                    }
                    else if (eb[0] == 4u && eb[1] == 5u)
                    {
                        cls = WF_SYSV_X87;
                    }
                    else if (eb[0] == 4u || eb[1] == 4u || eb[0] == 5u || eb[1] == 5u)
                    {
                        cls = WF_SYSV_MEMORY;
                    }
                    else if (eb[0] == 1u && eb[1] == 2u)
                    {
                        cls = WF_SYSV_VEC16;
                    }
                    else
                    {
                        if (eb[0] == 2u)
                        {
                            eb[0] = 1u;
                        }
                        if (eb[1] == 2u)
                        {
                            eb[1] = 1u;
                        }
                        static const uint8_t map[16] = {
                            WF_SYSV_EMPTY,
                            WF_SYSV_PAD_SSE,
                            WF_SYSV_MEMORY,
                            WF_SYSV_PAD_INT,
                            WF_SYSV_SSE,
                            WF_SYSV_SSE_SSE,
                            WF_SYSV_MEMORY,
                            WF_SYSV_SSE_INT,
                            WF_SYSV_MEMORY,
                            WF_SYSV_MEMORY,
                            WF_SYSV_MEMORY,
                            WF_SYSV_MEMORY,
                            WF_SYSV_INT,
                            WF_SYSV_INT_SSE,
                            WF_SYSV_MEMORY,
                            WF_SYSV_INT_INT,
                        };
                        cls = map[(eb[0] << 2) | eb[1]];
                    }
                }
                if (BUSTER_LIKELY(!eng->failed)) // without memory for the walk it has no class
                {
                    WfStructInfo* const si_out = &eng->structs[sid];
                    si_out->complete = (uint8_t)((si_out->complete & 7u) | (cls << 3));
                }
                result = cls;
            }
        }
        else if (wf_checks_on(eng))
        {
            // A definition's or a call's (C17 6.5.2.2p1 and p4, 6.7.6.3p4, 6.9.1p3). A declaration may name one.
            wf_fail_cold(eng, BUSTER_WF_INCOMPLETE_CALL);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_sysv_struct_class(WfEngine* eng, uint32_t ty)
{
    uint32_t result;
    if (wf_ty_is_float128(ty))
    {
        result = WF_SYSV_VEC16;
    }
    else if (wf_ty_is_ldouble(ty))
    {
        result = WF_SYSV_X87;
    }
    else if (wf_ty_is_i128(ty))
    {
        result = WF_SYSV_INT_INT;
    }
    else
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (BUSTER_LIKELY(sid != 0u && sid <= eng->struct_count))
        {
            const uint32_t c = eng->structs[sid].complete >> 3;
            if (BUSTER_LIKELY(c != 0u))
            {
                result = c;
            }
            else
            {
                result = wf_sysv_classify_struct_cold(eng, sid);
            }
        }
        else
        {
            result = WF_SYSV_MEMORY;
        }
    }
    return result;
}

// System V return class of type ty for a function whose target(...) state is target_bits (#6793).
// Bare 32- and 64-byte non-__int128 vectors return in ymm0 / zmm0 when effective AVX / AVX-512F is active,
// matching clang's target(...) return ABI while leaving baseline (#6058) and struct/argument ABI untouched.
static inline __attribute__((always_inline)) uint32_t wf_sysv_ret_class(WfEngine* eng, uint32_t ty, uint8_t target_bits)
{
    uint32_t cls = wf_sysv_struct_class(eng, ty);
    if (BUSTER_UNLIKELY(target_bits != 0u && wf_ty_is_vector(eng, ty)))
    {
        const uint32_t sz = wf_type_byte_size(eng, ty);
        if (sz == 32u || sz == 64u)
        {
            const uint32_t ety = wf_vec_elem_ty(eng, ty);
            if (!wf_ty_is_i128(ety) && !wf_ty_is_float128(ety))
            {
                const uint8_t mask = wf_fn_vec_ret_mask(eng, target_bits);
                const bool wide = (sz == 32u && (mask & BUSTER_WF_TGT_AVX_ON) != 0u) ||
                                  (sz == 64u && (mask & BUSTER_WF_TGT_AVX512F_ON) != 0u);
                cls = wide ? (uint32_t)WF_SYSV_WIDE : (uint32_t)WF_SYSV_MEMORY;
            }
        }
    }
    return cls;
}

// The alignment of an argument in memory whose type TY has the class SCLS. A vector passes on the stack at its natural
// byte size even when its typedef asks for a different alignment, as clang and gcc place it (#6048, #6624).
static inline uint32_t wf_sysv_stack_align(WfEngine* eng, uint32_t ty, uint32_t scls)
{
    return scls == WF_SYSV_DOUBLE1 ? 8u
         : wf_ty_is_vector(eng, ty) ? wf_type_byte_size(eng, ty)
                                    : wf_type_align(eng, ty);
}

static inline bool wf_sysv_assign_struct_regs(
    uint32_t scls, uint32_t* n_gp, uint32_t* n_fp, uint8_t* out_gp, uint8_t* out_fp)
{
    bool fits = false;
    if (scls == WF_SYSV_EMPTY || (scls >= WF_SYSV_INT && scls <= WF_SYSV_VEC16) || wf_sysv_is_wide(scls))
    {
        const uint32_t ng = wf_sysv_need_gp[scls];
        const uint32_t nf = wf_sysv_need_fp[scls];
        if (*n_gp + ng <= 6u && *n_fp + nf <= 8u)
        {
            *out_gp = (uint8_t)(*n_gp);
            *out_fp = (uint8_t)(*n_fp);
            *n_gp += ng;
            *n_fp += nf;
            fits = true;
        }
    }
    return fits;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_x87_mem_cold(WfEngine* eng, uint8_t opcode, uint8_t reg_ext, uint8_t base, int32_t disp32)
{
    uint8_t b[10];
    uint32_t n = 0u;
    if ((base & 8u) != 0u)
    {
        b[n++] = 0x41u;
    }
    b[n++] = opcode;
    b[n++] = (uint8_t)(0x80u | ((reg_ext & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u)
    {
        b[n++] = 0x24u;
    }
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    wf_emit_raw_cold(eng, b, n);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_ldouble_copy_cold(WfEngine* eng, uint8_t dst_base, int32_t dst_disp, uint8_t src_base, int32_t src_disp)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, src_base, 0u, 0u, src_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, dst_base, 0u, 0u, dst_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, src_base, 0u, 0u, src_disp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, dst_base, 0u, 0u, dst_disp + 8));
}

BUSTER_WF_COLD_OZ
static void wf_emit_xmm_mov_gp_cold(WfEngine* eng, bool is_to_xmm, bool is_f64, uint8_t xmm, uint8_t gp)
{
    const uint8_t rex = (uint8_t)(0x40u | (is_f64 ? 8u : 0u) | (((xmm >> 3) & 1u) << 2) | ((gp >> 3) & 1u));
    const uint32_t opc = is_to_xmm ? 0x6Eu : 0x7Eu;
    const uint32_t modrm = (uint32_t)(0xC0u | ((xmm & 7u) << 3) | (gp & 7u));
    if (rex != 0x40u)
    {
        const uint64_t w = UINT64_C(0x66) | ((uint64_t)rex << 8) | (UINT64_C(0x0F) << 16) |
                           ((uint64_t)opc << 24) | ((uint64_t)modrm << 32);
        wf_emit_raw_u64(eng, w, 5u);
    }
    else
    {
        const uint32_t w = 0x66u | (0x0Fu << 8) | (opc << 16) | (modrm << 24);
        wf_emit_raw_u32(eng, w, 4u);
    }
}

BUSTER_WF_COLD_OZ
static void wf_emit_xmm_mem_cold(WfEngine* eng, bool is_store, bool is_f64, uint8_t xmm, uint8_t base, int32_t disp32)
{
    uint8_t b[12];
    uint32_t n = 0u;
    b[n++] = is_f64 ? 0xF2u : 0xF3u;
    const uint8_t rex = (uint8_t)(0x40u | (((xmm >> 3) & 1u) << 2) | ((base >> 3) & 1u));
    if (rex != 0x40u)
    {
        b[n++] = rex;
    }
    b[n++] = 0x0Fu;
    b[n++] = is_store ? 0x11u : 0x10u;
    b[n++] = (uint8_t)(0x80u | ((xmm & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u)
    {
        b[n++] = 0x24u;
    }
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    wf_emit_raw_cold(eng, b, n);
}

BUSTER_WF_COLD_OZ
static void wf_emit_fp_arith_cold(WfEngine* eng, uint8_t tok_op, bool is_f64, uint8_t dst_gp, uint8_t lhs_gp, uint8_t rhs_gp)
{
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, lhs_gp);
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 1u, rhs_gp);
    uint8_t op = 0x58u; // ADD
    if (tok_op == WF_TOK_MINUS || tok_op == WF_TOK_SUB_ASSIGN)
    {
        op = 0x5Cu;
    }
    else if (tok_op == WF_TOK_STAR || tok_op == WF_TOK_MUL_ASSIGN)
    {
        op = 0x59u;
    }
    else if (tok_op == WF_TOK_SLASH || tok_op == WF_TOK_DIV_ASSIGN)
    {
        op = 0x5Eu;
    }
    const uint32_t insn = (uint32_t)(is_f64 ? 0xF2u : 0xF3u) | (0x0Fu << 8) | ((uint32_t)op << 16) | (0xC1u << 24);
    wf_emit_raw_u32(eng, insn, 4u);
    wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, dst_gp);
}

// 100% IEEE-754 NaN-exact floating-point comparison (sets dst_gp to 0 or 1 without clobbering any live reg!).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_cmp_cold(WfEngine* eng, uint8_t tok_op, bool is_f64, uint8_t dst_gp, uint8_t lhs_gp, uint8_t rhs_gp)
{
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, lhs_gp);
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 1u, rhs_gp);
    const bool swap = (tok_op == WF_TOK_LT || tok_op == WF_TOK_LE);
    const bool sig = eng->pragma_fenv_access != 0u && tok_op >= WF_TOK_LT && tok_op <= WF_TOK_GE;
    uint8_t b[32];
    uint32_t n = 0u;
    if (is_f64)
    {
        b[n++] = 0x66u;
    }
    b[n++] = 0x0Fu;
    b[n++] = sig ? 0x2Fu : 0x2Eu;
    b[n++] = swap ? 0xC8u : 0xC1u; // (u)comisd/ss xmm1,xmm0 or xmm0,xmm1
    const uint8_t rex_d = (uint8_t)(0x40u | ((dst_gp >> 3) & 1u));
    const uint8_t rm_d = (uint8_t)(0xC0u | (dst_gp & 7u));
    if (tok_op == WF_TOK_GT || tok_op == WF_TOK_LT)
    {
        // seta dst_b (CF=0 & ZF=0 -> false on NaN!)
        b[n++] = rex_d;
        b[n++] = 0x0Fu;
        b[n++] = 0x97u;
        b[n++] = rm_d;
    }
    else if (tok_op == WF_TOK_GE || tok_op == WF_TOK_LE)
    {
        // setae dst_b (CF=0 -> false on NaN!)
        b[n++] = rex_d;
        b[n++] = 0x0Fu;
        b[n++] = 0x93u;
        b[n++] = rm_d;
    }
    else if (tok_op == WF_TOK_EQ)
    {
        // sete dst_b; setnp r11b; and dst_b, r11b (false on NaN!)
        b[n++] = rex_d;
        b[n++] = 0x0Fu;
        b[n++] = 0x94u;
        b[n++] = rm_d;
        b[n++] = 0x41u;
        b[n++] = 0x0Fu;
        b[n++] = 0x9Bu;
        b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u));
        b[n++] = 0x20u;
        b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    else
    {
        // WF_TOK_NE: setne dst_b; setp r11b; or dst_b, r11b (true on NaN!)
        b[n++] = rex_d;
        b[n++] = 0x0Fu;
        b[n++] = 0x95u;
        b[n++] = rm_d;
        b[n++] = 0x41u;
        b[n++] = 0x0Fu;
        b[n++] = 0x9Au;
        b[n++] = 0xC3u;
        b[n++] = (uint8_t)(0x44u | ((dst_gp >> 3) & 1u));
        b[n++] = 0x08u;
        b[n++] = (uint8_t)(0xD8u | (dst_gp & 7u));
    }
    wf_emit_raw_cold(eng, b, n);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_neg_cold(WfEngine* eng, bool is_f64, uint8_t dst_gp, uint8_t src_gp)
{
    if (dst_gp != src_gp)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, is_f64 ? 3u : 2u, dst_gp, src_gp, 0u, 0u, 0));
    }
    if (is_f64)
    {
        wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x8000000000000000));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, dst_gp, WF_REG_R11, 0u, 0u, 0));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RI, 2u, dst_gp, 0u, 0u, 0u, (int32_t)UINT32_C(0x80000000)));
    }
}

// x + 1.0 or x - 1.0. The constant is made in xmm1 (all ones, shifted right and left to the bits of the exponent), so
// that no general register but dst_gp is written: the callers' other registers hold the object's address and value (#5751).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_step_cold(WfEngine* eng, bool is_inc, bool is_f64, uint8_t dst_gp, uint8_t src_gp)
{
    const uint8_t shift_op = is_f64 ? 0x73u : 0x72u;
    const uint8_t b[18] = {
        0x66u, 0x0Fu, 0x76u, 0xC9u,                           // pcmpeqd xmm1, xmm1
        0x66u, 0x0Fu, shift_op, 0xD1u, is_f64 ? 54u : 25u,    // psrlq/psrld xmm1, 54/25
        0x66u, 0x0Fu, shift_op, 0xF1u, is_f64 ? 52u : 23u,    // psllq/pslld xmm1, 52/23
        is_f64 ? 0xF2u : 0xF3u, 0x0Fu, is_inc ? 0x58u : 0x5Cu, 0xC1u, // addsd/subsd/addss/subss xmm0, xmm1
    };
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, src_gp);
    wf_emit_raw_cold(eng, b, 18u);
    wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, dst_gp);
}

// (_Bool)x is x != 0.0, true for a NaN, and !x (invert) is x == 0.0, false for a NaN. The compare leaves its mask in
// xmm0, so only dst_gp is written, and dst_gp may be r11 (#5751).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_to_bool_cold(WfEngine* eng, bool is_f64, uint8_t dst_gp, uint8_t src_gp, bool invert)
{
    const uint8_t b[9] = {
        0x66u, 0x0Fu, 0x57u, 0xC9u,                                          // xorpd xmm1, xmm1
        is_f64 ? 0xF2u : 0xF3u, 0x0Fu, 0xC2u, 0xC1u, invert ? 0x00u : 0x04u, // cmpeqsd/cmpneqsd (or ss) xmm0, xmm1
    };
    wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, src_gp);
    wf_emit_raw_cold(eng, b, 9u);
    wf_emit_xmm_mov_gp_cold(eng, false, false, 0u, dst_gp);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_gp, 0u, 0u, 0u, 1));
}

// A conversion from or to float or double writes no general register but dst_gp, which is its scratch register too:
// r11 may hold the value of the assignment that asks for the conversion (#5751).
BUSTER_WF_COLD_OZ
static void wf_emit_fp_conv_cold(WfEngine* eng, uint32_t dst_ty, uint32_t src_ty, uint8_t dst_gp, uint8_t src_gp)
{
    const bool dst_fp = wf_ty_is_float(dst_ty);
    const bool src_fp = wf_ty_is_float(src_ty);
    const bool dst_f64 = wf_ty_is_f64(dst_ty);
    const bool src_f64 = wf_ty_is_f64(src_ty);
    const uint8_t dst_hi = (uint8_t)(dst_gp >> 3);
    const uint8_t dst_lo = (uint8_t)(dst_gp & 7u);
    const uint8_t dst_rex_b = (uint8_t)(0x48u | dst_hi);
    const uint8_t dst_rex_r = (uint8_t)(0x48u | (dst_hi << 2));

    if (dst_fp && src_fp)
    {
        if (dst_f64 == src_f64)
        {
            if (dst_gp != src_gp)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, dst_f64 ? 3u : 2u, dst_gp, src_gp, 0u, 0u, 0));
            }
        }
        else
        {
            wf_emit_xmm_mov_gp_cold(eng, true, src_f64, 0u, src_gp);
            const uint8_t cvt[4] = { src_f64 ? 0xF2u : 0xF3u, 0x0Fu, 0x5Au, 0xC0u };
            wf_emit_raw_cold(eng, cvt, 4u);
            wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
        }
    }
    else
    {
        if (dst_fp && !src_fp)
        {
            const uint32_t ssz = wf_ty_size_log2(src_ty);
            const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
            if (ssz == 3u && suns)
            {
                // uint64_t -> float/double (exact round-to-nearest-even!)
                if (dst_gp != src_gp)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_gp, src_gp, 0u, 0u, 0));
                }
                const uint8_t pfx = dst_f64 ? 0xF2u : 0xF3u;
                const uint8_t cvt_rm = (uint8_t)(0xC0u | dst_lo);
                const uint8_t seq[30] = {
                    (uint8_t)(dst_rex_b | dst_rex_r), 0x85u, (uint8_t)(0xC0u | (dst_lo << 3) | dst_lo), // test dst, dst
                    0x79u, 0x14u,                                   // jns +20
                    dst_rex_b, 0xD1u, (uint8_t)(0xE8u | dst_lo),    // shr dst, 1
                    0x73u, 0x04u,                                   // jnc +4
                    dst_rex_b, 0x83u, (uint8_t)(0xC8u | dst_lo), 0x01u, // or dst, 1
                    pfx, dst_rex_b, 0x0Fu, 0x2Au, cvt_rm,           // cvtsi2sd/ss xmm0, dst
                    pfx, 0x0Fu, 0x58u, 0xC0u,                       // addsd/ss xmm0, xmm0
                    0xEBu, 0x05u,                                   // jmp +5
                    pfx, dst_rex_b, 0x0Fu, 0x2Au, cvt_rm,           // cvtsi2sd/ss xmm0, dst
                };
                wf_emit_raw_cold(eng, seq, 30u);
                wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
            }
            else
            {
                // Normalize integer to full 64-bit signed value in dst_gp:
                if (ssz == 0u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, suns ? 2u : 3u, dst_gp, src_gp, 0u, 0u, 0));
                }
                else if (ssz == 1u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, suns ? 2u : 3u, dst_gp, src_gp, 0u, 0u, 0));
                }
                else if (ssz == 2u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOV_RR : WF_MOP_MOVSXD_RR, suns ? 2u : 3u, dst_gp, src_gp, 0u, 0u, 0));
                }
                else if (dst_gp != src_gp)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_gp, src_gp, 0u, 0u, 0));
                }
                const uint8_t cvt[5] = { dst_f64 ? 0xF2u : 0xF3u, dst_rex_b, 0x0Fu, 0x2Au, (uint8_t)(0xC0u | dst_lo) }; // cvtsi2sd/ss xmm0, dst
                wf_emit_raw_cold(eng, cvt, 5u);
                wf_emit_xmm_mov_gp_cold(eng, false, dst_f64, 0u, dst_gp);
            }
        }
        else
        {
            // FP -> integer / _Bool
            if (wf_ty_is_bool(dst_ty))
            {
                wf_emit_fp_to_bool_cold(eng, src_f64, dst_gp, src_gp, false);
            }
            else
            {
                wf_emit_xmm_mov_gp_cold(eng, true, src_f64, 0u, src_gp);
                const uint32_t dsz = wf_ty_size_log2(dst_ty);
                const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                if (dsz == 3u && duns)
                {
                    // float/double -> uint64_t (handles values in [2^63, 2^64))!
                    if (!src_f64)
                    {
                        static const uint8_t up[4] = { 0xF3u, 0x0Fu, 0x5Au, 0xC0u }; // cvtss2sd xmm0, xmm0
                        wf_emit_raw_cold(eng, up, 4u);
                    }
                    wf_emit_movabs_i64_cold(eng, dst_gp, UINT64_C(0x43e0000000000000)); // 2^63
                    wf_emit_xmm_mov_gp_cold(eng, true, true, 1u, dst_gp);
                    const uint8_t cvt_reg = (uint8_t)(0xC0u | (dst_lo << 3));
                    const uint8_t seq[27] = {
                        0x66u, 0x0Fu, 0x2Eu, 0xC1u,         // ucomisd xmm0, xmm1
                        0x73u, 0x07u,                       // jae +7
                        0xF2u, dst_rex_r, 0x0Fu, 0x2Cu, cvt_reg, // cvttsd2si dst, xmm0
                        0xEBu, 0x0Eu,                       // jmp +14
                        0xF2u, 0x0Fu, 0x5Cu, 0xC1u,         // subsd xmm0, xmm1
                        0xF2u, dst_rex_r, 0x0Fu, 0x2Cu, cvt_reg, // cvttsd2si dst, xmm0
                        dst_rex_b, 0x0Fu, 0xBAu, (uint8_t)(0xE8u | dst_lo), 0x3Fu, // bts dst, 63
                    };
                    wf_emit_raw_cold(eng, seq, 27u);
                }
                else
                {
                    const uint8_t cvt[5] = { src_f64 ? 0xF2u : 0xF3u, (uint8_t)(0x48u | (((dst_gp >> 3) & 1u) << 2)), 0x0Fu, 0x2Cu, (uint8_t)(0xC0u | ((dst_gp & 7u) << 3)) };
                    wf_emit_raw_cold(eng, cvt, 5u);
                    if (dsz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
                    }
                    else if (dsz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
                    }
                    else if (dsz == 2u && duns)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_gp, dst_gp, 0u, 0u, 0));
                    }
                }
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_clz_ctz_bswap_cold(WfEngine* eng, uint8_t kw, uint8_t dst_reg, uint8_t src_reg)
{
    uint8_t b[16];
    uint32_t n = 0u;
    if (kw == WF_TOK_KW_BUILTIN_CLZLL || kw == WF_TOK_KW_BUILTIN_CLZ)
    {
        const bool is64 = (kw == WF_TOK_KW_BUILTIN_CLZLL);
        const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (((dst_reg >> 3) & 1u) << 2) | ((src_reg >> 3) & 1u));
        if (rex != 0x40u)
        {
            b[n++] = rex;
        }
        b[n++] = 0x0Fu;
        b[n++] = 0xBDu;
        b[n++] = (uint8_t)(0xC0u | ((dst_reg & 7u) << 3) | (src_reg & 7u));
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RI, 2u, dst_reg, 0u, 0u, 0u, is64 ? 63 : 31));
    }
    else
    {
        if (kw == WF_TOK_KW_BUILTIN_CTZLL || kw == WF_TOK_KW_BUILTIN_CTZ)
        {
            const bool is64 = (kw == WF_TOK_KW_BUILTIN_CTZLL);
            const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (((dst_reg >> 3) & 1u) << 2) | ((src_reg >> 3) & 1u));
            if (rex != 0x40u)
            {
                b[n++] = rex;
            }
            b[n++] = 0x0Fu;
            b[n++] = 0xBCu;
            b[n++] = (uint8_t)(0xC0u | ((dst_reg & 7u) << 3) | (src_reg & 7u));
            wf_emit_raw_cold(eng, b, n);
        }
        else
        {
            if (dst_reg != src_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, kw == WF_TOK_KW_BUILTIN_BSWAP64 ? 3u : 2u, dst_reg, src_reg, 0u, 0u, 0));
            }
            if (kw == WF_TOK_KW_BUILTIN_BSWAP16)
            {
                b[n++] = 0x66u;
                if (dst_reg >= 8u)
                {
                    b[n++] = 0x41u;
                }
                b[n++] = 0xC1u;
                b[n++] = (uint8_t)(0xC0u | (dst_reg & 7u));
                b[n++] = 0x08u;
                wf_emit_raw_cold(eng, b, n);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX16_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
            }
            else
            {
                const bool is64 = (kw == WF_TOK_KW_BUILTIN_BSWAP64);
                const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | ((dst_reg >> 3) & 1u));
                if (rex != 0x40u)
                {
                    b[n++] = rex;
                }
                b[n++] = 0x0Fu;
                b[n++] = (uint8_t)(0xC8u | (dst_reg & 7u));
                wf_emit_raw_cold(eng, b, n);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Bitfield Load/Store & Full C17 Type Casts
// ---------------------------------------------------------------------------

// In a packed struct a bit-field starts at any bit of its first byte, so a field of a U-byte unit whose bits cross
// the unit's end covers U + 1 bytes (#5558). Such a field is read and written as its first byte and the U bytes after
// it, never past its last byte, so the access stays inside the object. These helpers take the scratch registers they
// need from a fixed pool, push them first and pop them after.
BUSTER_WF_PRESERVE_COLD
static uint8_t wf_bitfield_scratch_cold(uint32_t avoid_mask)
{
    static const uint8_t pool[6] = { WF_REG_RAX, WF_REG_RCX, WF_REG_RDX, WF_REG_R11, WF_REG_RSI, WF_REG_RDI };
    uint8_t result = WF_REG_RAX;
    bool found = false;
    for (uint32_t k = 0u; k < 6u && !found; k += 1u)
    {
        if ((avoid_mask & (1u << pool[k])) == 0u)
        {
            result = pool[k];
            found = true;
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_load_split_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t ssz, uint32_t boff, uint32_t bw, bool is_uns, uint8_t dst_reg)
{
    const uint8_t lo = wf_bitfield_scratch_cold((1u << dst_reg) | (1u << base));
    const uint32_t hop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, lo, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP8U, 2u, lo, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(hop, ssz == 3u ? 3u : 2u, dst_reg, base, 0u, 0u, disp + 1));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)(8u - boff)));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 2u, lo, 0u, 0u, 0u, (int32_t)boff));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, lo, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, lo, 0u, 0u, 0u, 0));
    if (bw < 64u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
        wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_SHR_RI : WF_MOP_SAR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_store_split_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t ssz, uint32_t boff, uint32_t bw, uint8_t val_reg)
{
    uint32_t avoid = (1u << val_reg) | (1u << base);
    const uint8_t tmp = wf_bitfield_scratch_cold(avoid);
    avoid |= 1u << tmp;
    const uint8_t rmw = wf_bitfield_scratch_cold(avoid);
    avoid |= 1u << rmw;
    const uint8_t low = wf_bitfield_scratch_cold(avoid);
    const uint32_t hb = boff + bw - 8u;
    const uint32_t hsz = ssz == 3u ? 3u : 2u;
    const uint32_t hop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
    const uint32_t hsop = ssz == 0u ? WF_MOP_STORE_DISP8 : (ssz == 1u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, rmw, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, low, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, tmp, val_reg, 0u, 0u, 0));
    if (bw < 64u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, low, tmp, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 2u, low, 0u, 0u, 0u, (int32_t)boff));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP8U, 2u, rmw, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw, 0u, 0u, 0u, (int32_t)((1u << boff) - 1u)));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 2u, rmw, low, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP8, 2u, rmw, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(8u - boff)));
    wf_emit_mop_fast(eng, wf_mop_pack(hop, hsz, rmw, base, 0u, 0u, disp + 1));
    if (ssz <= 2u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw, 0u, 0u, 0u, (int32_t)~((1u << hb) - 1u)));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, rmw, 0u, 0u, 0u, (int32_t)hb));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, rmw, 0u, 0u, 0u, (int32_t)hb));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, hsz, rmw, tmp, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(hsop, hsz, rmw, base, 0u, 0u, disp + 1));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, low, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, rmw, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
}

static inline uint32_t wf_bitfield_load_op(uint32_t ssz)
{
    return ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
}

static inline uint32_t wf_bitfield_store_op(uint32_t ssz)
{
    return ssz == 0u ? WF_MOP_STORE_DISP8 : (ssz == 1u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP);
}

// Loads the 3, 5, 6 or 7 bytes of a narrow field into dst_reg, zero-extended, in two loads that end with its last byte.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_load_parts_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t bytes, uint8_t dst_reg)
{
    const uint8_t lo = wf_bitfield_scratch_cold((1u << dst_reg) | (1u << base));
    const uint32_t first = bytes == 3u ? 1u : 2u;
    const uint32_t last = bytes == 7u ? 2u : wf_bitfield_part_log2(bytes - (1u << first));
    const uint32_t at = bytes - (1u << last);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, lo, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(first), 2u, lo, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(last), 2u, dst_reg, base, 0u, 0u, disp + (int32_t)at));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)(at * 8u)));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, lo, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, lo, 0u, 0u, 0u, 0));
}

// Stores val_reg's low bw bits into a narrow field of 3, 5, 6 or 7 bytes, part by part.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_store_parts_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t bytes, uint32_t boff, uint32_t bw, uint8_t val_reg)
{
    const uint32_t avoid = (1u << val_reg) | (1u << base);
    const uint8_t tmp = wf_bitfield_scratch_cold(avoid);
    const uint8_t rmw = wf_bitfield_scratch_cold(avoid | (1u << tmp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, rmw, 0u, 0u, 0u, 0));
    uint32_t at = 0u;
    while (at < bytes)
    {
        const uint32_t ssz = wf_bitfield_part_log2(bytes - at);
        const uint32_t part_bits = 8u << ssz;
        // The field's bits in this part, counted from the field's first byte.
        const uint32_t lo = at == 0u ? boff : at * 8u;
        const uint32_t end = at * 8u + part_bits;
        const uint32_t hi = boff + bw < end ? boff + bw : end;
        const uint32_t shift = lo - at * 8u;
        const int32_t part_disp = disp + (int32_t)at;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, tmp, val_reg, 0u, 0u, 0));
        if (lo > boff)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(lo - boff)));
        }
        if (hi - lo < part_bits)
        {
            const uint32_t mask = (1u << (hi - lo)) - 1u;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, tmp, 0u, 0u, 0u, (int32_t)mask));
            if (shift > 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 2u, tmp, 0u, 0u, 0u, (int32_t)shift));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(ssz), 2u, rmw, base, 0u, 0u, part_disp));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw, 0u, 0u, 0u, (int32_t)~(mask << shift)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 2u, tmp, rmw, 0u, 0u, 0));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_store_op(ssz), 2u, tmp, base, 0u, 0u, part_disp));
        at += 1u << ssz;
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, rmw, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_load_cold(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->memb_bf_load += 1u;
    }
#endif
    const uint32_t ty = wf_val_type(v);
    const uint32_t boff = wf_ty_bf_off(ty);
    const uint32_t bw = wf_ty_bf_width(ty);
    const bool is_uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    const uint32_t bytes = wf_ty_bf_bytes(ty);
    const uint32_t ssz = (uint32_t)__builtin_ctz(bytes);
    const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
    const int32_t disp = wf_val_disp(v);
    if (BUSTER_UNLIKELY(boff + bw > 8u * bytes))
    {
        wf_emit_bitfield_load_split_cold(eng, base, disp, ssz, boff, bw, is_uns, dst_reg);
    }
    else
    {
        if (BUSTER_UNLIKELY((bytes & (bytes - 1u)) != 0u))
        {
            wf_emit_bitfield_load_parts_cold(eng, base, disp, bytes, dst_reg);
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(wf_bitfield_load_op(ssz), ssz == 3u ? 3u : 2u, dst_reg, base, 0u, 0u, disp));
        }
        if (is_uns && bw <= 31u)
        {
            if (boff > 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)boff));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_reg, 0u, 0u, 0u, (int32_t)((1u << bw) - 1u)));
        }
        else
        {
            const uint32_t shl_amt = 64u - boff - bw;
            const uint32_t shr_amt = 64u - bw;
            if (shl_amt > 0u && shl_amt < 64u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)shl_amt));
            }
            if (shr_amt > 0u && shr_amt < 64u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_SHR_RI : WF_MOP_SAR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)shr_amt));
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_bitfield_store_cold(WfEngine* eng, WfVal lhs, uint8_t val_reg)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->memb_bf_store += 1u;
        eng->census->idiom_bf_assign += 1u;
    }
#endif
    const uint32_t ty = wf_val_type(lhs);
    const uint32_t boff = wf_ty_bf_off(ty);
    const uint32_t bw = wf_ty_bf_width(ty);
    const uint32_t bytes = wf_ty_bf_bytes(ty);
    const uint32_t ssz = (uint32_t)__builtin_ctz(bytes);
    const uint8_t base = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t disp = wf_val_disp(lhs);
    const uint64_t mask = bw >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
    const uint64_t shifted_mask = mask << boff;
    if (wf_ty_is_bool(ty))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 3u, val_reg, val_reg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, val_reg, 0u, WF_CC_NE, 0u, 0));
    }

    if (BUSTER_UNLIKELY(boff + bw > 8u * bytes))
    {
        wf_emit_bitfield_store_split_cold(eng, base, disp, ssz, boff, bw, val_reg);
    }
    else if (BUSTER_UNLIKELY((bytes & (bytes - 1u)) != 0u))
    {
        wf_emit_bitfield_store_parts_cold(eng, base, disp, bytes, boff, bw, val_reg);
    }
    else
    {
        static const uint8_t scratch_pool[4] = { WF_REG_RAX, WF_REG_RCX, WF_REG_RDX, WF_REG_R11 };
        uint8_t tmp = WF_REG_RAX;
        uint8_t rmw = WF_REG_RCX;
        uint32_t picked = 0u;
        for (uint32_t k = 0u; k < 4u && picked < 2u; k += 1u)
        {
            const uint8_t cand = scratch_pool[k];
            if (cand == val_reg || cand == base)
            {
                continue;
            }
            if (picked == 0u)
            {
                tmp = cand;
            }
            else
            {
                rmw = cand;
            }
            picked += 1u;
        }

        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, rmw, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, tmp, val_reg, 0u, 0u, 0));
        if (bw < 64u)
        {
            if (bw <= 31u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, tmp, 0u, 0u, 0u, (int32_t)mask));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)(64u - bw)));
            }
        }
        if (boff > 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)boff));
        }

        const uint32_t lop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
        const uint32_t sop = ssz == 0u ? WF_MOP_STORE_DISP8 : (ssz == 1u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP);
        wf_emit_mop_fast(eng, wf_mop_pack(lop, ssz == 3u ? 3u : 2u, rmw, base, 0u, 0u, disp));
        if (ssz <= 2u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw, 0u, 0u, 0u, (int32_t)(uint32_t)(~shifted_mask)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 2u, rmw, tmp, 0u, 0u, 0));
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
            wf_emit_movabs_i64_cold(eng, tmp, ~shifted_mask);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, rmw, tmp, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, rmw, tmp, 0u, 0u, 0));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz == 3u ? 3u : 2u, rmw, base, 0u, 0u, disp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, rmw, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
    }

    if (bw < 64u)
    {
        if ((ty & BUSTER_WF_TY_UNSIGNED) != 0u)
        {
            if (bw <= 31u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, val_reg, 0u, 0u, 0u, (int32_t)mask));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
            }
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SAR_RI, 3u, val_reg, 0u, 0u, 0u, (int32_t)(64u - bw)));
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_bitfield_store_imm_cold(WfEngine* eng, WfVal lhs, WfVal rhs, uint8_t rmw_reg)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->memb_bf_store += 1u;
        eng->census->idiom_bf_assign += 1u;
    }
#endif
    const uint32_t raw_ty = wf_val_type(lhs);
    const uint32_t lty = wf_ty_strip_bitfield(raw_ty);
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
    const uint32_t boff = wf_ty_bf_off(raw_ty);
    const uint32_t bw = wf_ty_bf_width(raw_ty);
    const uint32_t ssz = (uint32_t)__builtin_ctz(wf_ty_bf_bytes(raw_ty));
    const uint8_t base = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t disp = wf_val_disp(lhs);
    const uint64_t mask = bw >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
    const uint64_t shifted_mask = mask << boff;
    uint64_t raw_v = wf_imm_to_u64(rhs, rty);
    if (wf_ty_is_bool(lty))
    {
        raw_v = raw_v != 0u ? 1u : 0u;
    }
    const uint64_t masked = raw_v & mask;
    const uint32_t ins = (uint32_t)(masked << boff);
    const uint32_t lop = ssz == 0u ? WF_MOP_LOAD_DISP8U : (ssz == 1u ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP);
    const uint32_t sop = ssz == 0u ? WF_MOP_STORE_DISP8 : (ssz == 1u ? WF_MOP_STORE_DISP16 : WF_MOP_STORE_DISP);
    wf_emit_mop_fast(eng, wf_mop_pack(lop, 2u, rmw_reg, base, 0u, 0u, disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, rmw_reg, 0u, 0u, 0u, (int32_t)(uint32_t)(~shifted_mask)));
    if (ins != 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RI, 2u, rmw_reg, 0u, 0u, 0u, (int32_t)ins));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(sop, 2u, rmw_reg, base, 0u, 0u, disp));
    uint64_t res_u = masked;
    if ((raw_ty & BUSTER_WF_TY_UNSIGNED) == 0u && bw < 64u)
    {
        const uint64_t sign_bit = UINT64_C(1) << (bw - 1u);
        if ((masked & sign_bit) != 0u)
        {
            res_u = masked | ~mask;
        }
    }
    return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_promote_bitfield(raw_ty), (int32_t)res_u);
}

// ---------------------------------------------------------------------------
// 2b. Native 128-bit Integer (__int128 / unsigned __int128) Cold Codegen
// ---------------------------------------------------------------------------

BUSTER_WF_COLD_OZ static WfVal wf_emit_scalar_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg);
BUSTER_WF_COLD_OZ static WfVal wf_emit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg);
BUSTER_WF_PRESERVE_END_COLD_OZ static WfVal wf_emit_explicit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg);
BUSTER_WF_PRESERVE_COLD static bool wf_cast_invalid_cold(WfEngine* eng, uint32_t src_ty, uint32_t dst_ty);
BUSTER_WF_PRESERVE_COLD static int32_t wf_vec_alloc_slot_cold(WfEngine* eng, uint32_t sz);
BUSTER_WF_COLD_OZ static void wf_emit_zero_slot_cold(WfEngine* eng, int32_t slot_off, uint32_t zsz, uint32_t live_mask);
BUSTER_WF_PRESERVE_COLD static WfVal wf_emit_vec_binop_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs);
BUSTER_WF_PRESERVE_COLD static WfVal wf_emit_ldouble_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg);

BUSTER_WF_COLD_OZ static WfVal wf_spill_vtop_cold(WfEngine* eng, WfVal v);

BUSTER_WF_PRESERVE_COLD
static int32_t wf_i128_alloc_temp_cold(WfEngine* eng)
{
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    return eng->fn_next_slot;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_intern_cstr_undef_sym_cold(WfEngine* eng, const char* name)
{
    const uint32_t len = (uint32_t)strlen(name);
    const uint32_t id = wf_lower_name_cold(eng, (const uint8_t*)name, len);
    uint32_t sym_idx = eng->ident_sym_idx[id];
    if (sym_idx == 0u)
    {
        sym_idx = wf_intern_undef_sym_cold(eng, id);
    }
    return sym_idx;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_i128_copy_cold(WfEngine* eng, uint8_t dbase, int32_t ddisp, uint8_t sbase, int32_t sdisp)
{
    uint8_t tmp = WF_REG_RAX;
    if (tmp == dbase || tmp == sbase)
    {
        tmp = WF_REG_RCX;
    }
    if (tmp == dbase || tmp == sbase)
    {
        tmp = WF_REG_RDX;
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, sbase, 0u, 0u, sdisp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, dbase, 0u, 0u, ddisp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, sbase, 0u, 0u, sdisp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, dbase, 0u, 0u, ddisp + 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
}

// A complex value converted to a real type converts its real part (C17 6.3.1.7, #5562): the conversions take that
// part's lvalue in place of the value, so they never call back into the complex code.
static inline WfVal wf_cx_real_src(const WfEngine* eng, WfVal v, uint32_t dst_ty)
{
    WfVal result = v;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    if (BUSTER_UNLIKELY((vty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT &&
                        (dst_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_STRUCT && wf_ty_is_complex(eng, vty)))
    {
        const uint32_t ety = wf_complex_elem_ty(eng, vty);
        const uint32_t flags = BUSTER_WF_VAL_LVAL | (wf_val_is_stack(v) ? BUSTER_WF_VAL_STACK : 0u);
        result = wf_val_pack(wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), flags, ety, wf_val_disp(v));
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_cast_cold(WfEngine* eng, WfVal src_in, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const WfVal src = wf_cx_real_src(eng, src_in, dst_ty);
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    const bool src_is_128 = wf_ty_is_i128(src_ty);
    const bool dst_is_128 = wf_ty_is_i128(dst_ty);

    if (BUSTER_UNLIKELY((src_ty & BUSTER_WF_TY_PTR_MASK) == 0u && (src_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u &&
                        !wf_ty_is_complex(eng, src_ty) && wf_cast_invalid_cold(eng, src_ty, dst_ty)))
    {
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, wf_i128_alloc_temp_cold(eng));
    }
    else if (BUSTER_UNLIKELY((src_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT && wf_ty_is_bool(dst_ty) &&
                        wf_ty_is_complex(eng, src_ty)))
    {
        (void)wf_cx_truth_cold(eng, src, dst_reg); // a complex value is true when either part is nonzero (#5562)
        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    else if (wf_ty_is_ldouble(src_ty) || wf_ty_is_ldouble(dst_ty))
    {
        result = wf_emit_ldouble_cast_cold(eng, src, dst_ty, dst_reg);
    }
    else if (src_is_128 && dst_is_128)
    {
        result = (src & ~((uint64_t)BUSTER_WF_TY_MASK << 8)) | ((uint64_t)(dst_ty & BUSTER_WF_TY_MASK) << 8);
    }
    else
    {
        if (dst_is_128)
        {
            const int32_t slot = wf_i128_alloc_temp_cold(eng);
            if (wf_ty_is_float(src_ty))
            {
                const bool is_f64 = wf_ty_is_f64(src_ty);
                const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                const char* fn = is_f64 ? (duns ? "__fixunsdfti" : "__fixdfti") : (duns ? "__fixunssfti" : "__fixsfti");
                const uint32_t save_mask = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                                           (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |
                                           (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |
                                           (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10);
                wf_emit_load_lval(eng, src, WF_REG_R11);
                wf_call_save_regs_cold(eng, save_mask);
                wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_R11);
                const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
                wf_call_restore_regs_cold(eng, save_mask);
                result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
            }
            else
            {
                const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (src_ty & BUSTER_WF_TY_PTR_MASK) != 0u || wf_ty_is_bool(src_ty);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                const WfVal s64 = wf_emit_scalar_cast_cold(eng, src, wf_ty_scalar(3u, suns), WF_REG_RAX);
                wf_emit_load_lval(eng, s64, WF_REG_RAX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
                if (suns)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RDX, WF_REG_RDX, 0u, 0u, 0));
                }
                else
                {
                    static const uint8_t cqo_bytes[2] = { 0x48u, 0x99u };
                    wf_emit_raw_cold(eng, cqo_bytes, 2u);
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
            }
        }
        else
        {
            // src is i128, dst is scalar / _Bool / float / pointer:
            const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
            const int32_t sdisp = wf_val_disp(src);
            if (wf_ty_is_bool(dst_ty))
            {
                // dst_reg may be r11 (#5751), so the high half goes to a register that is saved around its use; pop keeps
                // the flags.
                const uint8_t hi = wf_bitfield_scratch_cold((1u << dst_reg) | (1u << sbase));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, hi, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, hi, sbase, 0u, 0u, sdisp + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, hi, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, hi, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
                result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
            }
            else
            {
                if (wf_ty_is_float(dst_ty))
                {
                    const bool is_f64 = wf_ty_is_f64(dst_ty);
                    const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                    const char* fn = is_f64 ? (suns ? "__floatuntidf" : "__floattidf") : (suns ? "__floatuntisf" : "__floattisf");
                    // rsi, rdi and r11 too: they hold operands, the target's address and the assignment's left value (#5751).
                    const uint32_t save_mask = ((UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                                                (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |
                                                (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |
                                                (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) |
                                                (UINT32_C(1) << WF_REG_R11)) &
                                               ~(UINT32_C(1) << dst_reg);
                    wf_call_save_regs_cold(eng, save_mask);
                    const bool hi_first = sbase == WF_REG_RDI;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, hi_first ? WF_REG_RSI : WF_REG_RDI, sbase, 0u, 0u, sdisp + (hi_first ? 8 : 0)));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, hi_first ? WF_REG_RDI : WF_REG_RSI, sbase, 0u, 0u, sdisp + (hi_first ? 0 : 8)));
                    const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
                    wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, dst_reg);
                    wf_call_restore_regs_cold(eng, save_mask);
                    result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
                    const uint32_t dsz = wf_ty_size_log2(dst_ty);
                    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (dst_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
                    if (dsz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
                    }
                    else if (dsz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
                    }
                    else if (dsz == 2u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
                    }
                    result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
                }
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_binop_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));

    if (kind == WF_TOK_LAND || kind == WF_TOK_LOR)
    {
        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        const WfVal bl = wf_emit_cast_cold(eng, lhs, wf_ty_bool(), dst_reg);
        wf_emit_load_lval(eng, bl, dst_reg);
        const WfVal br = wf_emit_cast_cold(eng, rhs, wf_ty_bool(), tmp);
        wf_emit_load_lval(eng, br, tmp);
        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_LAND ? WF_MOP_AND_RR : WF_MOP_OR_RR, 2u, dst_reg, tmp, 0u, 0u, 0));
        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        const bool is_shift = (kind == WF_TOK_SHL || kind == WF_TOK_SHR);
        const uint32_t cty = is_shift ? lty : wf_ty_common(lty, rty);
        const bool is_uns = (cty & BUSTER_WF_TY_UNSIGNED) != 0u;

        if (!wf_ty_is_i128(lty))
        {
            lhs = wf_emit_i128_cast_cold(eng, lhs, cty, WF_REG_RAX);
        }
        if (!is_shift && !wf_ty_is_i128(rty))
        {
            rhs = wf_emit_i128_cast_cold(eng, rhs, cty, WF_REG_RAX);
        }

        // The left operand is read into rsi and rdi first. A right operand there, or whose address is there (#5852), is
        // copied to the frame before that.
        if ((rhs & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_STACK)) == 0u && (wf_val_reg(rhs) == WF_REG_RSI || wf_val_reg(rhs) == WF_REG_RDI))
        {
            rhs = wf_spill_vtop_cold(eng, rhs);
        }
        const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
        const int32_t ldisp = wf_val_disp(lhs);
        const bool is_cmp = ((uint32_t)(kind - WF_TOK_EQ) < 6u);
        const int32_t out_slot = is_cmp ? (eng->fn_next_slot -= 8) : wf_i128_alloc_temp_cold(eng);

        // Save 6 registers (48 bytes = 16-byte stack aligned for libgcc calls if needed!).
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));

        // Load lhs into (RSI=lo, RDI=hi) first, the register of its address last.
        const bool hi_first = lbase == WF_REG_RSI;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, hi_first ? WF_REG_RDI : WF_REG_RSI, lbase, 0u, 0u, ldisp + (hi_first ? 8 : 0)));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, hi_first ? WF_REG_RSI : WF_REG_RDI, lbase, 0u, 0u, ldisp + (hi_first ? 0 : 8)));

        if (is_shift)
        {
            if (wf_ty_is_i128(rty))
            {
                const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, rbase, 0u, 0u, wf_val_disp(rhs)));
            }
            else
            {
                wf_emit_load_lval(eng, rhs, WF_REG_RCX);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, WF_REG_RSI, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RDI, 0u, 0u, 0));
            if (kind == WF_TOK_SHL)
            {
                static const uint8_t shl128[] = {
                    0x48u, 0x0Fu, 0xA5u, 0xC2u,             // shld rdx, rax, cl
                    0x48u, 0xD3u, 0xE0u,                    // shl  rax, cl
                    0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                    0x48u, 0x0Fu, 0x45u, 0xD0u,             // cmovne rdx, rax
                    0x41u, 0xBBu, 0x00u, 0x00u, 0x00u, 0x00u, // mov r11d, 0
                    0x49u, 0x0Fu, 0x45u, 0xC3u,             // cmovne rax, r11
                };
                wf_emit_raw_cold(eng, shl128, (uint32_t)sizeof(shl128));
            }
            else if (is_uns)
            {
                static const uint8_t shr128[] = {
                    0x48u, 0x0Fu, 0xADu, 0xD0u,             // shrd rax, rdx, cl
                    0x48u, 0xD3u, 0xEAu,                    // shr  rdx, cl
                    0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                    0x48u, 0x0Fu, 0x45u, 0xC2u,             // cmovne rax, rdx
                    0x41u, 0xBBu, 0x00u, 0x00u, 0x00u, 0x00u, // mov r11d, 0
                    0x49u, 0x0Fu, 0x45u, 0xD3u,             // cmovne rdx, r11
                };
                wf_emit_raw_cold(eng, shr128, (uint32_t)sizeof(shr128));
            }
            else
            {
                static const uint8_t sar128[] = {
                    0x48u, 0x0Fu, 0xADu, 0xD0u,             // shrd rax, rdx, cl
                    0x48u, 0xD3u, 0xFAu,                    // sar  rdx, cl
                    0x49u, 0x89u, 0xD3u,                    // mov  r11, rdx
                    0x49u, 0xC1u, 0xFBu, 0x3Fu,             // sar  r11, 63
                    0xF6u, 0xC1u, 0x40u,                    // test cl, 64
                    0x48u, 0x0Fu, 0x45u, 0xC2u,             // cmovne rax, rdx
                    0x49u, 0x0Fu, 0x45u, 0xD3u,             // cmovne rdx, r11
                };
                wf_emit_raw_cold(eng, sar128, (uint32_t)sizeof(sar128));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
        }
        else
        {
            // Load rhs into (RCX=lo, R11=hi), guarding rbase == RCX!
            const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
            const int32_t rdisp = wf_val_disp(rhs);
            if (rbase == WF_REG_RCX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, rbase, 0u, 0u, rdisp + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, rbase, 0u, 0u, rdisp));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, rbase, 0u, 0u, rdisp));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, rbase, 0u, 0u, rdisp + 8));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, WF_REG_RSI, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RDI, 0u, 0u, 0));

            if (kind == WF_TOK_PLUS)
            {
                static const uint8_t add128[] = { 0x48u, 0x01u, 0xC8u, 0x4Cu, 0x11u, 0xDAu };
                wf_emit_raw_cold(eng, add128, (uint32_t)sizeof(add128));
            }
            else if (kind == WF_TOK_MINUS)
            {
                static const uint8_t sub128[] = { 0x48u, 0x29u, 0xC8u, 0x4Cu, 0x19u, 0xDAu };
                wf_emit_raw_cold(eng, sub128, (uint32_t)sizeof(sub128));
            }
            else if (kind == WF_TOK_STAR)
            {
                // RSI=lo1, RDI=hi1, RCX=lo2, R11=hi2 -> RDX:RAX = (lo1*lo2) + 2^64*(hi1*lo2 + lo1*hi2)
                static const uint8_t mul128[] = {
                    0x48u, 0x0Fu, 0xAFu, 0xF9u, // imul rdi, rcx
                    0x4Cu, 0x0Fu, 0xAFu, 0xDEu, // imul r11, rsi
                    0x4Cu, 0x01u, 0xDFu,        // add  rdi, r11
                    0x48u, 0x89u, 0xF0u,        // mov  rax, rsi
                    0x48u, 0xF7u, 0xE1u,        // mul  rcx
                    0x48u, 0x01u, 0xFAu,        // add  rdx, rdi
                };
                wf_emit_raw_cold(eng, mul128, (uint32_t)sizeof(mul128));
            }
            else if (kind == WF_TOK_AMP)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
            }
            else if (kind == WF_TOK_BITOR)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
            }
            else if (kind == WF_TOK_BITXOR)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
            }
            else if (kind == WF_TOK_SLASH || kind == WF_TOK_PERCENT)
            {
                // Call __udivti3 / __divti3 / __umodti3 / __modti3 with (RDI=lo1, RSI=hi1, RDX=lo2, RCX=hi2)!
                // Preserve caller-saved expr regs R8, R9, R10 (+ dummy R11 for 16B align).
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDI, WF_REG_RAX, 0u, 0u, 0)); // lo1
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RSI, WF_REG_RDX, 0u, 0u, 0)); // hi1
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RDX, WF_REG_RCX, 0u, 0u, 0)); // lo2
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RCX, WF_REG_R11, 0u, 0u, 0)); // hi2
                const char* fn = (kind == WF_TOK_SLASH) ? (is_uns ? "__udivti3" : "__divti3")
                                                        : (is_uns ? "__umodti3" : "__modti3");
                const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
            }
            else if (is_cmp)
            {
                if (kind == WF_TOK_EQ || kind == WF_TOK_NE)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RDX, WF_REG_R11, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RDX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, kind == WF_TOK_EQ ? WF_CC_E : WF_CC_NE, 0u, 0));
                }
                else if (kind == WF_TOK_LT || kind == WF_TOK_GE)
                {
                    static const uint8_t sub_lr[] = { 0x48u, 0x29u, 0xC8u, 0x4Cu, 0x19u, 0xDAu }; // sub rax,rcx; sbb rdx,r11
                    wf_emit_raw_cold(eng, sub_lr, (uint32_t)sizeof(sub_lr));
                    const uint8_t cc = (kind == WF_TOK_LT) ? (is_uns ? WF_CC_B : WF_CC_L) : (is_uns ? WF_CC_AE : WF_CC_GE);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, cc, 0u, 0));
                }
                else
                {
                    // GT (rhs < lhs) or LE (rhs >= lhs):
                    static const uint8_t sub_rl[] = { 0x48u, 0x29u, 0xC1u, 0x49u, 0x19u, 0xD3u }; // sub rcx,rax; sbb r11,rdx
                    wf_emit_raw_cold(eng, sub_rl, (uint32_t)sizeof(sub_rl));
                    const uint8_t cc = (kind == WF_TOK_GT) ? (is_uns ? WF_CC_B : WF_CC_L) : (is_uns ? WF_CC_AE : WF_CC_GE);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, WF_REG_RAX, 0u, cc, 0u, 0));
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
            }

            if (!is_cmp)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
            }
        }

        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDI, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RSI, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));

        if (is_cmp)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, out_slot));
            result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        else
        {
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, out_slot);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_unary_cold(WfEngine* eng, uint8_t kind, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t rty = wf_val_type(rhs);
    if (kind == WF_TOK_PLUS)
    {
        result = rhs;
    }
    else
    {
        if (kind == WF_TOK_LNOT)
        {
            const uint8_t sbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
            const int32_t sdisp = wf_val_disp(rhs);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, sbase, 0u, 0u, sdisp + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, sbase, 0u, 0u, sdisp));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, dst_reg, WF_REG_R11, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_E, 0u, 0));
            result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        else
        {
            const uint8_t sbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
            const int32_t sdisp = wf_val_disp(rhs);
            const bool is_incdec = (kind == WF_TOK_INC || kind == WF_TOK_DEC);
            const int32_t out_slot = is_incdec ? 0 : wf_i128_alloc_temp_cold(eng);

            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
            if (sbase == WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
            }

            if (kind == WF_TOK_MINUS)
            {
                static const uint8_t neg128[] = { 0x48u, 0xF7u, 0xD8u, 0x48u, 0x83u, 0xD2u, 0x00u, 0x48u, 0xF7u, 0xDAu };
                wf_emit_raw_cold(eng, neg128, (uint32_t)sizeof(neg128));
            }
            else if (kind == WF_TOK_BITNOT)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
            }
            else if (kind == WF_TOK_INC)
            {
                static const uint8_t inc128[] = { 0x48u, 0x83u, 0xC0u, 0x01u, 0x48u, 0x83u, 0xD2u, 0x00u };
                wf_emit_raw_cold(eng, inc128, (uint32_t)sizeof(inc128));
            }
            else if (kind == WF_TOK_DEC)
            {
                static const uint8_t dec128[] = { 0x48u, 0x83u, 0xE8u, 0x01u, 0x48u, 0x83u, 0xDAu, 0x00u };
                wf_emit_raw_cold(eng, dec128, (uint32_t)sizeof(dec128));
            }

            if (is_incdec)
            {
                // Note: if sbase was RAX or RDX, reload sbase? Use R11 to hold sbase before modifying RAX/RDX!
                // Safer: store directly to temp slot, pop RDX/RAX, then copy temp slot -> [sbase+sdisp]!
                const int32_t tslot = wf_i128_alloc_temp_cold(eng);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, tslot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                wf_emit_i128_copy_cold(eng, sbase, sdisp, WF_REG_RBP, tslot);
                result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, tslot);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out_slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, out_slot + 8));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
                result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, out_slot);
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_post_incdec_cold(WfEngine* eng, WfVal lhs, bool is_inc)
{
    const uint32_t lty = wf_val_type(lhs);
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t ldisp = wf_val_disp(lhs);
    const int32_t old_slot = wf_i128_alloc_temp_cold(eng);
    wf_emit_i128_copy_cold(eng, WF_REG_RBP, old_slot, lbase, ldisp);
    (void)wf_emit_i128_unary_cold(eng, is_inc ? WF_TOK_INC : WF_TOK_DEC, lhs, WF_REG_RAX);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, lty, old_slot);
}

// The value of `lhs op rhs` for the compound assignment operator `kind`, computed in __int128 or, when an operand has
// that type, in unsigned __int128. It is in a new frame slot, and no register changes.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_cassign_value_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs)
{
    uint8_t bkind = WF_TOK_PLUS;
    if (kind == WF_TOK_ADD_ASSIGN)
    {
        bkind = WF_TOK_PLUS;
    }
    else if (kind == WF_TOK_SUB_ASSIGN)
    {
        bkind = WF_TOK_MINUS;
    }
    else if (kind == WF_TOK_MUL_ASSIGN)
    {
        bkind = WF_TOK_STAR;
    }
    else if (kind == WF_TOK_DIV_ASSIGN)
    {
        bkind = WF_TOK_SLASH;
    }
    else if (kind == WF_TOK_MOD_ASSIGN)
    {
        bkind = WF_TOK_PERCENT;
    }
    else if (kind == WF_TOK_AND_ASSIGN)
    {
        bkind = WF_TOK_AMP;
    }
    else if (kind == WF_TOK_OR_ASSIGN)
    {
        bkind = WF_TOK_BITOR;
    }
    else if (kind == WF_TOK_XOR_ASSIGN)
    {
        bkind = WF_TOK_BITXOR;
    }
    else if (kind == WF_TOK_SHL_ASSIGN)
    {
        bkind = WF_TOK_SHL;
    }
    else if (kind == WF_TOK_SHR_ASSIGN)
    {
        bkind = WF_TOK_SHR;
    }
    return wf_emit_i128_binop_cold(eng, bkind, lhs, rhs, WF_REG_RAX);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_assign_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs)
{
    const uint32_t lty = wf_val_type(lhs);
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t ldisp = wf_val_disp(lhs);
    WfVal src = rhs;
    if (kind == WF_TOK_ASSIGN)
    {
        if (!wf_ty_is_i128(wf_val_type(rhs)))
        {
            src = wf_emit_i128_cast_cold(eng, rhs, lty, WF_REG_RAX);
        }
    }
    else
    {
        src = wf_emit_i128_cassign_value_cold(eng, kind, lhs, rhs);
    }
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    wf_emit_i128_copy_cold(eng, lbase, ldisp, sbase, wf_val_disp(src));
    return lhs;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_x87_store_ld_cold(WfEngine* eng, int32_t dslot)
{
    // Zero the padding above the 80-bit value, then store st(0) and pop it.
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot); // fstpt
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_from_int_cold(WfEngine* eng, WfVal src, uint32_t src_ty)
{
    WfVal result;
    const bool src_uns = (src_ty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u;
    const bool src_u64 = src_uns && wf_ty_size_log2(src_ty) == 3u;
    const WfVal s64 = wf_emit_scalar_cast_cold(eng, src, wf_ty_scalar(3u, src_uns), WF_REG_R11);
    wf_emit_load_lval(eng, s64, WF_REG_R11);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot));
    wf_emit_x87_mem_cold(eng, 0xDFu, 5u, WF_REG_RBP, dslot); // fild qword
    if (src_u64)
    {
        // A high bit made fild load u - 2^64; add 2^64 from a double constant when bit 63 is set.
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 3u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        static const uint8_t sets_r11b[4] = { 0x41u, 0x0Fu, 0x98u, 0xC3u }; // sets r11b
        wf_emit_raw_cold(eng, sets_r11b, 4u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        wf_emit_movabs_i64_cold(eng, WF_REG_RAX, UINT64_C(0x43F0000000000000)); // 2^64 as double
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_R11, WF_REG_RAX, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot));
        wf_emit_x87_mem_cold(eng, 0xDDu, 0u, WF_REG_RBP, dslot); // fldl 2^64 or 0
        static const uint8_t faddp[2] = { 0xDEu, 0xC1u }; // faddp st(1), st(0)
        wf_emit_raw_cold(eng, faddp, 2u);
    }
    wf_emit_x87_store_ld_cold(eng, dslot);
    result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_from_builtin_float_cold(WfEngine* eng, WfVal src, uint32_t src_ty)
{
    WfVal result;
    const bool is_f64 = wf_ty_is_f64(src_ty);
    const WfVal f = wf_emit_scalar_cast_cold(eng, src, wf_ty_float(is_f64), WF_REG_RAX);
    wf_emit_load_lval(eng, f, WF_REG_RAX);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, is_f64 ? 3u : 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dslot));
    wf_emit_x87_mem_cold(eng, is_f64 ? 0xDDu : 0xD9u, 0u, WF_REG_RBP, dslot); // fldl/flds
    wf_emit_x87_store_ld_cold(eng, dslot);
    result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_builtin_float_from_ldouble_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    eng->fn_next_slot -= 8;
    const int32_t tmp8 = eng->fn_next_slot;
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(src)); // fldt
    if (wf_ty_is_f64(dst_ty))
    {
        wf_emit_x87_mem_cold(eng, 0xDDu, 3u, WF_REG_RBP, tmp8); // fstpl
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, tmp8));
    }
    else
    {
        wf_emit_x87_mem_cold(eng, 0xD9u, 3u, WF_REG_RBP, tmp8); // fstps
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, tmp8));
    }
    result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_x87_fistp_cold(WfEngine* eng, int32_t slot, int32_t cwslot)
{
    // Truncate toward zero regardless of the current x87 rounding mode, as clang's baseline x86-64 sequence does.
    wf_emit_x87_mem_cold(eng, 0xD9u, 7u, WF_REG_RBP, cwslot);     // fnstcw word [cwslot]
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP16U, 2u, WF_REG_R11, WF_REG_RBP, 0u, 0u, cwslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RI, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0xC00)));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP16, 2u, WF_REG_R11, WF_REG_RBP, 0u, 0u, cwslot + 2));
    wf_emit_x87_mem_cold(eng, 0xD9u, 5u, WF_REG_RBP, cwslot + 2);  // fldcw word [cwslot+2]
    wf_emit_x87_mem_cold(eng, 0xDFu, 7u, WF_REG_RBP, slot);       // fistp qword [slot]
    wf_emit_x87_mem_cold(eng, 0xD9u, 5u, WF_REG_RBP, cwslot);     // fldcw word [cwslot]
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_int_from_ldouble_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    const int32_t sdisp = wf_val_disp(src);
    if (wf_ty_is_bool(dst_ty))
    {
        // x != 0, with unordered (NaN) true: compare 0 with x on the x87 stack.
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp); // fldt
        static const uint8_t fldz[2] = { 0xD9u, 0xEEu };
        wf_emit_raw_cold(eng, fldz, 2u);
        static const uint8_t cmp_pop[4] = { 0xDFu, 0xE9u, 0xDDu, 0xD8u }; // fucomip st(0), st(1); fstp st(0)
        wf_emit_raw_cold(eng, cmp_pop, 4u);
        const uint8_t tmp = dst_reg == WF_REG_R11 ? WF_REG_RAX : WF_REG_R11;
        uint8_t b[16];
        uint32_t n = 0u;
        b[n++] = (uint8_t)(0x40u | ((dst_reg >> 3) & 1u));
        b[n++] = 0x0Fu;
        b[n++] = 0x95u; // setne dst_b
        b[n++] = (uint8_t)(0xC0u | (dst_reg & 7u));
        b[n++] = (uint8_t)(0x40u | ((tmp >> 3) & 1u));
        b[n++] = 0x0Fu;
        b[n++] = 0x9Au; // setp tmp_b
        b[n++] = (uint8_t)(0xC0u | (tmp & 7u));
        b[n++] = (uint8_t)(0x40u | (((tmp >> 3) & 1u) << 2) | ((dst_reg >> 3) & 1u));
        b[n++] = 0x08u; // or dst_b, tmp_b
        b[n++] = (uint8_t)(0xC0u | ((tmp & 7u) << 3) | (dst_reg & 7u));
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    else
    {
        const uint32_t dsz = wf_ty_size_log2(dst_ty);
        const bool duns = (dst_ty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u;
        const bool u64 = duns && dsz == 3u;
        eng->fn_next_slot -= 16;
        const int32_t tmp8 = eng->fn_next_slot;
        const int32_t cwslot = tmp8 + 8;
        if (u64)
        {
            // Clamp the signed fistp path by subtracting 2^63 for values at or above it, then set bit 63.
            wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp);      // fldt x before clobbering its base register
            wf_emit_movabs_i64_cold(eng, WF_REG_RAX, UINT64_C(0x43E0000000000000)); // 2^63 as double
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tmp8));
            wf_emit_x87_mem_cold(eng, 0xDDu, 0u, WF_REG_RBP, tmp8);  // fldl 2^63
            static const uint8_t fucomi[2] = { 0xDBu, 0xE9u };       // fucomi st(0), st(1)
            wf_emit_raw_cold(eng, fucomi, 2u);
            static const uint8_t setbe[3] = { 0x0Fu, 0x96u, 0xC0u }; // setbe al
            wf_emit_raw_cold(eng, setbe, 3u);
            static const uint8_t fldz[2] = { 0xD9u, 0xEEu };
            wf_emit_raw_cold(eng, fldz, 2u);
            static const uint8_t fcmovbe[2] = { 0xDAu, 0xD1u };      // fcmovbe st(0), st(1)
            wf_emit_raw_cold(eng, fcmovbe, 2u);
            static const uint8_t fstp1[2] = { 0xDDu, 0xD9u };        // fstp st(1)
            wf_emit_raw_cold(eng, fstp1, 2u);
            static const uint8_t fsubp[2] = { 0xDEu, 0xE9u };        // fsubp st(1), st(0)
            wf_emit_raw_cold(eng, fsubp, 2u);
            wf_emit_x87_fistp_cold(eng, tmp8, cwslot);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, WF_REG_RAX, 0u, 0u, 0u, 63));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, tmp8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_R11, WF_REG_RAX, 0u, 0u, 0));
            if (dst_reg != WF_REG_R11)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_R11, 0u, 0u, 0));
            }
        }
        else
        {
            wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp);      // fldt
            wf_emit_x87_fistp_cold(eng, tmp8, cwslot);
            if (dsz == 3u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, tmp8));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, tmp8));
                if (dsz == 1u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
                }
                else if (dsz == 0u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
                }
            }
        }
        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_from_i128_cold(WfEngine* eng, WfVal src, uint32_t src_ty)
{
    WfVal result;
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    const int32_t sdisp = wf_val_disp(src);
    const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    const char* fn = suns ? "__floatuntixf" : "__floattixf";
    const uint32_t save_mask = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                               (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |
                               (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |
                               (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) |
                               (UINT32_C(1) << WF_REG_R11);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_call_save_regs_cold(eng, save_mask);
    // Saved registers and an odd-count alignment pad move a stack-based source address.
    const uint32_t saved_regs = (uint32_t)__builtin_popcount(save_mask);
    const int32_t saved_bytes = (int32_t)(saved_regs * 8u + ((saved_regs & 1u) != 0u ? 8u : 0u));
    const int32_t load_disp = sdisp + (sbase == WF_REG_RSP ? saved_bytes : 0);
    if (sbase == WF_REG_RDI)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, sbase, 0u, 0u, load_disp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, sbase, 0u, 0u, load_disp));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, sbase, 0u, 0u, load_disp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, sbase, 0u, 0u, load_disp + 8));
    }
    const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
    wf_emit_x87_store_ld_cold(eng, dslot);
    wf_call_restore_regs_cold(eng, save_mask);
    result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_from_ldouble_cold(WfEngine* eng, WfVal src, uint32_t dst_ty)
{
    WfVal result;
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    const int32_t sdisp = wf_val_disp(src);
    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    const char* fn = duns ? "__fixunsxfti" : "__fixxfti";
    const uint32_t save_mask = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                               (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |
                               (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |
                               (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) |
                               (UINT32_C(1) << WF_REG_R11);
    const int32_t slot = wf_i128_alloc_temp_cold(eng);
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp); // fldt before the outgoing stack frame moves
    wf_call_save_regs_cold(eng, save_mask);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 16));
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RSP, 0); // fstpt [rsp] (16-byte stack argument)
    const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 16));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
    wf_call_restore_regs_cold(eng, save_mask);
    result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
    return result;
}

// ---------------------------------------------------------------------------
// IEEE binary128 (__float128, _Float128) through libgcc's soft-float routines (#5600)
// ---------------------------------------------------------------------------
// A binary128 value lives in memory like a long double (an LVAL with a register or rbp base). Each operation loads its
// binary128 operands into xmm0 and xmm1 before it saves the caller-saved general registers, calls the libgcc routine
// (the SysV convention passes and returns binary128 in one XMM register), and leaves its result in a fresh 16-byte
// rbp slot, or an integer or float result in a slot that dst_reg reads after the registers are restored. Floating
// values live in general registers between operations, so no XMM register is live across these calls.

#define BUSTER_WF_F128_SAVE_MASK                                                                                       \
    ((UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) |                        \
     (UINT32_C(1) << WF_REG_RSI) | (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |                         \
     (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11))

// movups xmm, [base + disp32] (a load) or movups [base + disp32], xmm (a store).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_xmm_mem16_cold(WfEngine* eng, bool is_store, uint8_t xmm, uint8_t base, int32_t disp32)
{
    uint8_t b[12];
    uint32_t n = 0u;
    const uint8_t rex = (uint8_t)(0x40u | (((xmm >> 3) & 1u) << 2) | ((base >> 3) & 1u));
    if (rex != 0x40u)
    {
        b[n++] = rex;
    }
    b[n++] = 0x0Fu;
    b[n++] = is_store ? 0x11u : 0x10u;
    b[n++] = (uint8_t)(0x80u | ((xmm & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u)
    {
        b[n++] = 0x24u;
    }
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    wf_emit_raw_cold(eng, b, n);
}

static inline uint8_t wf_f128_base(WfVal v)
{
    return wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_f128_load_xmm_cold(WfEngine* eng, uint8_t xmm, WfVal v)
{
    wf_emit_xmm_mem16_cold(eng, false, xmm, wf_f128_base(v), wf_val_disp(v));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_f128_call_cold(WfEngine* eng, const char* fn)
{
    const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, fn);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
}

// After a call whose binary128 result is in xmm0: store it to a new slot and restore the saved registers.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_f128_result_cold(WfEngine* eng)
{
    const int32_t dslot = wf_i128_alloc_temp_cold(eng);
    wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, dslot);
    wf_call_restore_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_float128(), dslot);
}

// After a call whose 32- or 64-bit result is in rax (size_log2 2 or 3): read it into dst_reg past the restore.
BUSTER_WF_PRESERVE_COLD
static void wf_f128_gp_result_cold(WfEngine* eng, uint32_t size_log2, uint8_t dst_reg)
{
    eng->fn_next_slot -= 8;
    const int32_t tmp = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, size_log2, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tmp));
    wf_call_restore_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, size_log2, dst_reg, WF_REG_RBP, 0u, 0u, tmp));
}

// A binary128 value read through RAX, copied to a stack slot: converting the other operand goes through RAX and R11.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_f128_off_scratch_cold(WfEngine* eng, WfVal v)
{
    WfVal out = v;
    if (!wf_val_is_stack(v) && (wf_val_reg(v) == WF_REG_RAX || wf_val_reg(v) == WF_REG_R11))
    {
        const int32_t dslot = wf_i128_alloc_temp_cold(eng);
        wf_emit_xmm_mem16_cold(eng, false, 0u, wf_val_reg(v), wf_val_disp(v));
        wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, dslot);
        out = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_float128(), dslot);
    }
    return out;
}

// A binary128 comparison helper's int result in eax tested against zero into dst_reg: __eqtf2 and __netf2 return 0
// only for equal ordered operands, __lttf2 and __letf2 return a positive value for unordered ones and __gttf2 and
// __getf2 a negative one, so each relation is one signed test of the result.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_f128_cmp_result_cold(WfEngine* eng, uint8_t setcc, uint8_t dst_reg)
{
    const uint8_t b[8] = { 0x85u, 0xC0u, 0x0Fu, setcc, 0xC0u, 0x0Fu, 0xB6u, 0xC0u }; // test eax,eax; setcc al; movzx eax,al
    wf_emit_raw_cold(eng, b, 8u);
    wf_f128_gp_result_cold(eng, 2u, dst_reg);
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
}

// x != 0 for a binary128 x, with NaN true (C17 6.3.1.2).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_to_bool_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    wf_emit_f128_load_xmm_cold(eng, 0u, src);
    static const uint8_t pxor1[4] = { 0x66u, 0x0Fu, 0xEFu, 0xC9u }; // pxor xmm1, xmm1
    wf_emit_raw_cold(eng, pxor1, 4u);
    wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    wf_emit_f128_call_cold(eng, "__netf2");
    const WfVal r = wf_f128_cmp_result_cold(eng, 0x95u, dst_reg);
    return wf_val_pack(wf_val_reg(r), 0u, dst_ty, 0);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_from_i128_cold(WfEngine* eng, WfVal src, uint32_t src_ty)
{
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    const int32_t sdisp = wf_val_disp(src);
    const uint32_t save_mask = BUSTER_WF_F128_SAVE_MASK;
    wf_call_save_regs_cold(eng, save_mask);
    // Saved registers and an odd-count alignment pad move a stack-based source address.
    const uint32_t saved_regs = (uint32_t)__builtin_popcount(save_mask);
    const int32_t saved_bytes = (int32_t)(saved_regs * 8u + ((saved_regs & 1u) != 0u ? 8u : 0u));
    const int32_t load_disp = sdisp + (sbase == WF_REG_RSP ? saved_bytes : 0);
    if (sbase == WF_REG_RDI)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, sbase, 0u, 0u, load_disp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, sbase, 0u, 0u, load_disp));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDI, sbase, 0u, 0u, load_disp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RSI, sbase, 0u, 0u, load_disp + 8));
    }
    wf_emit_f128_call_cold(eng, (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? "__floatuntitf" : "__floattitf");
    return wf_f128_result_cold(eng);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_i128_from_f128_cold(WfEngine* eng, WfVal src, uint32_t dst_ty)
{
    const int32_t slot = wf_i128_alloc_temp_cold(eng);
    wf_emit_f128_load_xmm_cold(eng, 0u, src);
    wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    wf_emit_f128_call_cold(eng, (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? "__fixunstfti" : "__fixtfti");
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, slot + 8));
    wf_call_restore_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
}

// The 80-bit long double passes to __extendxftf2 in a 16-byte stack argument and returns from __trunctfxf2 in st(0).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_from_x87_cold(WfEngine* eng, WfVal src)
{
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, wf_f128_base(src), wf_val_disp(src)); // fldt before the stack moves
    wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 16));
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RSP, 0); // fstpt [rsp]
    wf_emit_f128_call_cold(eng, "__extendxftf2");
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 16));
    return wf_f128_result_cold(eng);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_x87_from_f128_cold(WfEngine* eng, WfVal src)
{
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_f128_load_xmm_cold(eng, 0u, src);
    wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    wf_emit_f128_call_cold(eng, "__trunctfxf2");
    wf_emit_x87_store_ld_cold(eng, dslot);
    wf_call_restore_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
}

// Every conversion to or from binary128.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    if (wf_ty_is_float128(dst_ty))
    {
        if (wf_ty_is_float128(src_ty))
        {
            result = src;
        }
        else if (wf_ty_is_ldouble(src_ty))
        {
            result = wf_emit_f128_from_x87_cold(eng, src);
        }
        else if (wf_ty_is_i128(src_ty))
        {
            result = wf_emit_f128_from_i128_cold(eng, src, src_ty);
        }
        else if (wf_ty_is_float(src_ty))
        {
            const bool is_f64 = wf_ty_is_f64(src_ty);
            const WfVal f = wf_emit_scalar_cast_cold(eng, src, wf_ty_float(is_f64), WF_REG_R11);
            wf_emit_load_lval(eng, f, WF_REG_R11);
            wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
            wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_R11);
            wf_emit_f128_call_cold(eng, is_f64 ? "__extenddftf2" : "__extendsftf2");
            result = wf_f128_result_cold(eng);
        }
        else
        {
            const bool suns = (src_ty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u || wf_ty_is_bool(src_ty);
            const bool s64 = wf_ty_size_log2(src_ty) == 3u;
            // Narrower integers convert exactly through int; 32- and 64-bit ones keep their signedness.
            const uint32_t wty = s64 ? wf_ty_scalar(3u, suns) : wf_ty_scalar(2u, suns && wf_ty_size_log2(src_ty) == 2u);
            const WfVal w = wf_emit_scalar_cast_cold(eng, src, wty, WF_REG_R11);
            wf_emit_load_lval(eng, w, WF_REG_R11);
            const bool wuns = (wty & BUSTER_WF_TY_UNSIGNED) != 0u;
            wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, s64 ? 3u : 2u, WF_REG_RDI, WF_REG_R11, 0u, 0u, 0));
            wf_emit_f128_call_cold(eng, s64 ? (wuns ? "__floatunditf" : "__floatditf") : (wuns ? "__floatunsitf" : "__floatsitf"));
            result = wf_f128_result_cold(eng);
        }
    }
    else if (wf_ty_is_ldouble(dst_ty))
    {
        result = wf_emit_x87_from_f128_cold(eng, src);
    }
    else if (wf_ty_is_i128(dst_ty))
    {
        result = wf_emit_i128_from_f128_cold(eng, src, dst_ty);
    }
    else if (wf_ty_is_bool(dst_ty))
    {
        result = wf_emit_f128_to_bool_cold(eng, src, dst_ty, dst_reg);
    }
    else if (wf_ty_is_float(dst_ty))
    {
        const bool is_f64 = wf_ty_is_f64(dst_ty);
        wf_emit_f128_load_xmm_cold(eng, 0u, src);
        wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
        wf_emit_f128_call_cold(eng, is_f64 ? "__trunctfdf2" : "__trunctfsf2");
        wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, WF_REG_RAX);
        wf_f128_gp_result_cold(eng, is_f64 ? 3u : 2u, dst_reg);
        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    else
    {
        const uint32_t dsz = wf_ty_size_log2(dst_ty);
        const bool duns = (dst_ty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u;
        // Narrower integers truncate through int, as gcc and clang do; 32- and 64-bit ones keep their signedness.
        const bool wuns = duns && dsz >= 2u;
        const char* fn = dsz == 3u ? (wuns ? "__fixunstfdi" : "__fixtfdi") : (wuns ? "__fixunstfsi" : "__fixtfsi");
        wf_emit_f128_load_xmm_cold(eng, 0u, src);
        wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
        wf_emit_f128_call_cold(eng, fn);
        wf_f128_gp_result_cold(eng, dsz == 3u ? 3u : 2u, dst_reg);
        const WfVal w = wf_val_pack(dst_reg, 0u, dsz == 3u ? wf_ty_scalar(3u, wuns) : wf_ty_scalar(2u, wuns), 0);
        result = dsz >= 2u ? wf_val_pack(dst_reg, 0u, dst_ty, 0) : wf_emit_scalar_cast_cold(eng, w, dst_ty, dst_reg);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_neg_cold(WfEngine* eng, WfVal src)
{
    const int32_t dslot = wf_i128_alloc_temp_cold(eng);
    wf_emit_f128_load_xmm_cold(eng, 0u, src);
    wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, dslot);
    static const uint8_t xor_sign[7] = { 0x80u, 0xB5u, 0x00u, 0x00u, 0x00u, 0x00u, 0x80u }; // xor byte [rbp+disp32], 0x80
    uint8_t b[7];
    memcpy(b, xor_sign, 7u);
    const int32_t sign_disp = dslot + 15;
    memcpy(b + 2, &sign_disp, 4u);
    wf_emit_raw_cold(eng, b, 7u);
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_float128(), dslot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_f128_binop_cold(WfEngine* eng, uint8_t tok_op, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    // The side converted below would clobber the other side's address if RAX or R11 held it.
    if (!wf_ty_is_float128(wf_val_type(rhs)))
    {
        lhs = wf_f128_off_scratch_cold(eng, lhs);
    }
    if (!wf_ty_is_float128(wf_val_type(lhs)))
    {
        rhs = wf_f128_off_scratch_cold(eng, rhs);
        lhs = wf_emit_f128_cast_cold(eng, lhs, wf_ty_float128(), WF_REG_RAX);
    }
    if (!wf_ty_is_float128(wf_val_type(rhs)))
    {
        rhs = wf_emit_f128_cast_cold(eng, rhs, wf_ty_float128(), WF_REG_RCX);
    }
    wf_emit_f128_load_xmm_cold(eng, 0u, lhs);
    wf_emit_f128_load_xmm_cold(eng, 1u, rhs);
    wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
    const char* fn = "__addtf3";
    uint8_t setcc = 0u;
    if (tok_op == WF_TOK_MINUS || tok_op == WF_TOK_SUB_ASSIGN)
    {
        fn = "__subtf3";
    }
    else if (tok_op == WF_TOK_STAR || tok_op == WF_TOK_MUL_ASSIGN)
    {
        fn = "__multf3";
    }
    else if (tok_op == WF_TOK_SLASH || tok_op == WF_TOK_DIV_ASSIGN)
    {
        fn = "__divtf3";
    }
    else if (tok_op == WF_TOK_EQ)
    {
        fn = "__eqtf2";
        setcc = 0x94u; // sete
    }
    else if (tok_op == WF_TOK_NE)
    {
        fn = "__netf2";
        setcc = 0x95u; // setne
    }
    else if (tok_op == WF_TOK_LT)
    {
        fn = "__lttf2";
        setcc = 0x9Cu; // setl
    }
    else if (tok_op == WF_TOK_LE)
    {
        fn = "__letf2";
        setcc = 0x9Eu; // setle
    }
    else if (tok_op == WF_TOK_GT)
    {
        fn = "__gttf2";
        setcc = 0x9Fu; // setg
    }
    else if (tok_op == WF_TOK_GE)
    {
        fn = "__getf2";
        setcc = 0x9Du; // setge
    }
    wf_emit_f128_call_cold(eng, fn);
    if (setcc != 0u)
    {
        result = wf_f128_cmp_result_cold(eng, setcc, dst_reg);
    }
    else
    {
        result = wf_f128_result_cold(eng);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_cast_cold(WfEngine* eng, WfVal src_in, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const WfVal src = wf_cx_real_src(eng, src_in, dst_ty);
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    if (BUSTER_UNLIKELY((src_ty & BUSTER_WF_TY_PTR_MASK) == 0u && (src_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u &&
                        wf_cast_invalid_cold(eng, src_ty, dst_ty)))
    {
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, wf_i128_alloc_temp_cold(eng));
    }
    else if (wf_ty_is_float128(dst_ty) || wf_ty_is_float128(src_ty))
    {
        result = wf_emit_f128_cast_cold(eng, src, dst_ty, dst_reg);
    }
    else if (wf_ty_is_ldouble(dst_ty))
    {
        if (wf_ty_is_ldouble(src_ty))
        {
            result = src;
        }
        else if (wf_ty_is_i128(src_ty))
        {
            result = wf_emit_ldouble_from_i128_cold(eng, src, src_ty);
        }
        else if (wf_ty_is_float(src_ty))
        {
            result = wf_emit_ldouble_from_builtin_float_cold(eng, src, src_ty);
        }
        else
        {
            result = wf_emit_ldouble_from_int_cold(eng, src, src_ty);
        }
    }
    else if (wf_ty_is_ldouble(src_ty))
    {
        if (wf_ty_is_i128(dst_ty))
        {
            result = wf_emit_i128_from_ldouble_cold(eng, src, dst_ty);
        }
        else if (wf_ty_is_float(dst_ty))
        {
            result = wf_emit_builtin_float_from_ldouble_cold(eng, src, dst_ty, dst_reg);
        }
        else
        {
            result = wf_emit_int_from_ldouble_cold(eng, src, dst_ty, dst_reg);
        }
    }
    else
    {
        result = wf_emit_scalar_cast_cold(eng, src, dst_ty, dst_reg);
    }
    return result;
}
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_x87_neg_cold(WfEngine* eng, WfVal src)
{
    const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 16;
    const int32_t dslot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
    wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(src)); // fldt
    static const uint8_t fchs[2] = { 0xD9u, 0xE0u };
    wf_emit_raw_cold(eng, fchs, 2u);
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot);       // fstpt
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
}

// A long double read through RAX, copied to a stack slot: converting a value to long double goes through RAX.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_ldouble_off_rax_cold(WfEngine* eng, WfVal v)
{
    WfVal out = v;
    if (!wf_val_is_stack(v) && wf_val_reg(v) == WF_REG_RAX)
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= 16;
        const int32_t dslot = eng->fn_next_slot;
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_RAX, wf_val_disp(v)); // fldt
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
        wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot);         // fstpt
        out = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    }
    return out;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_x87_binop_cold(WfEngine* eng, uint8_t tok_op, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    // The side converted below would clobber the other side's address if RAX held it (a global's, for one).
    if (!wf_ty_is_ldouble(wf_val_type(rhs)))
    {
        lhs = wf_ldouble_off_rax_cold(eng, lhs);
    }
    if (!wf_ty_is_ldouble(wf_val_type(lhs)))
    {
        rhs = wf_ldouble_off_rax_cold(eng, rhs);
    }
    if (!wf_ty_is_ldouble(wf_val_type(lhs)))
    {
        lhs = wf_emit_ldouble_cast_cold(eng, lhs, wf_ty_ldouble(), WF_REG_RAX);
    }
    if (!wf_ty_is_ldouble(wf_val_type(rhs)))
    {
        rhs = wf_emit_ldouble_cast_cold(eng, rhs, wf_ty_ldouble(), WF_REG_RCX);
    }
    const uint8_t lbase = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
    const uint8_t rbase = wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs);
    if (tok_op == WF_TOK_EQ || tok_op == WF_TOK_NE || tok_op == WF_TOK_LT || tok_op == WF_TOK_LE || tok_op == WF_TOK_GT || tok_op == WF_TOK_GE)
    {
        const bool swap = (tok_op == WF_TOK_LT || tok_op == WF_TOK_LE);
        const bool sig = eng->pragma_fenv_access != 0u && tok_op >= WF_TOK_LT && tok_op <= WF_TOK_GE;
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, swap ? lbase : rbase, swap ? wf_val_disp(lhs) : wf_val_disp(rhs));
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, swap ? rbase : lbase, swap ? wf_val_disp(rhs) : wf_val_disp(lhs));
        const uint8_t cmp_pop[4] = { 0xDFu, sig ? 0xF1u : 0xE9u, 0xDDu, 0xD8u }; // (u)fcomip st(0), st(1); fstp st(0)
        wf_emit_raw_cold(eng, cmp_pop, 4u);
        uint8_t b[16];
        uint32_t n = 0u;
        const uint8_t rex_d = (uint8_t)(0x40u | ((dst_reg >> 3) & 1u));
        const uint8_t rm_d = (uint8_t)(0xC0u | (dst_reg & 7u));
        if (tok_op == WF_TOK_GT || tok_op == WF_TOK_LT)
        {
            b[n++] = rex_d;
            b[n++] = 0x0Fu;
            b[n++] = 0x97u;
            b[n++] = rm_d;
        }
        else if (tok_op == WF_TOK_GE || tok_op == WF_TOK_LE)
        {
            b[n++] = rex_d;
            b[n++] = 0x0Fu;
            b[n++] = 0x93u;
            b[n++] = rm_d;
        }
        else if (tok_op == WF_TOK_EQ)
        {
            b[n++] = rex_d;
            b[n++] = 0x0Fu;
            b[n++] = 0x94u;
            b[n++] = rm_d;
            b[n++] = 0x41u;
            b[n++] = 0x0Fu;
            b[n++] = 0x9Bu;
            b[n++] = 0xC3u;
            b[n++] = (uint8_t)(0x44u | ((dst_reg >> 3) & 1u));
            b[n++] = 0x20u;
            b[n++] = (uint8_t)(0xD8u | (dst_reg & 7u));
        }
        else
        {
            b[n++] = rex_d;
            b[n++] = 0x0Fu;
            b[n++] = 0x95u;
            b[n++] = rm_d;
            b[n++] = 0x41u;
            b[n++] = 0x0Fu;
            b[n++] = 0x9Au;
            b[n++] = 0xC3u;
            b[n++] = (uint8_t)(0x44u | ((dst_reg >> 3) & 1u));
            b[n++] = 0x08u;
            b[n++] = (uint8_t)(0xD8u | (dst_reg & 7u));
        }
        wf_emit_raw_cold(eng, b, n);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= 16;
        const int32_t dslot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, dslot + 8));
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, lbase, wf_val_disp(lhs)); // st(1) = lhs
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, rbase, wf_val_disp(rhs)); // st(0) = rhs
        uint8_t xop[2] = { 0xDEu, 0xC1u }; // faddp st(1), st(0)
        if (tok_op == WF_TOK_MINUS || tok_op == WF_TOK_SUB_ASSIGN)
        {
            xop[1] = 0xE9u; // fsubp st(1), st(0) = st(1)-st(0)
        }
        else if (tok_op == WF_TOK_STAR || tok_op == WF_TOK_MUL_ASSIGN)
        {
            xop[1] = 0xC9u; // fmulp
        }
        else if (tok_op == WF_TOK_SLASH || tok_op == WF_TOK_DIV_ASSIGN)
        {
            xop[1] = 0xF9u; // fdivp st(1), st(0) = st(1)/st(0)
        }
        wf_emit_raw_cold(eng, xop, 2u);
        wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, dslot);
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_ldouble(), dslot);
    }
    return result;
}

// Negation of a long double or binary128 value.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_neg_cold(WfEngine* eng, WfVal src)
{
    return wf_ty_is_float128(wf_val_type(src)) ? wf_emit_f128_neg_cold(eng, src) : wf_emit_x87_neg_cold(eng, src);
}

// Arithmetic or a comparison with a long double or binary128 operand: binary128 when either side is (both convert to
// it, C17 6.3.1.8 as gcc and clang order the formats), else x87.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_binop_cold(WfEngine* eng, uint8_t tok_op, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    if (wf_ty_is_float128(wf_val_type(lhs)) || wf_ty_is_float128(wf_val_type(rhs)))
    {
        result = wf_emit_f128_binop_cold(eng, tok_op, lhs, rhs, dst_reg);
    }
    else
    {
        result = wf_emit_x87_binop_cold(eng, tok_op, lhs, rhs, dst_reg);
    }
    return result;
}

// ++x or --x (is_post false) and x++ or x-- on a long double or binary128 lvalue: x = x + 1 or x - 1, through xmm0 so
// no general register but the helpers' scratch is touched; the result is x, or for a postfix one its old value. A
// target address in a register the conversion of the 1 may clobber waits in a stack slot.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_ldouble_incdec_cold(WfEngine* eng, WfVal lv, bool is_inc, bool is_post)
{
    const uint32_t lty = wf_val_type(lv);
    const bool in_reg = !wf_val_is_stack(lv);
    const uint8_t lbase = in_reg ? wf_val_reg(lv) : WF_REG_RBP;
    const int32_t ldisp = wf_val_disp(lv);
    int32_t aslot = 0;
    if (in_reg)
    {
        eng->fn_next_slot -= 8;
        aslot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, lbase, WF_REG_RBP, 0u, 0u, aslot));
    }
    const int32_t old_slot = wf_i128_alloc_temp_cold(eng);
    wf_emit_xmm_mem16_cold(eng, false, 0u, lbase, ldisp);
    wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, old_slot);
    const WfVal old = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, lty, old_slot);
    const WfVal one = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 1);
    const WfVal r = wf_emit_ldouble_binop_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, old, one, WF_REG_RAX);
    if (in_reg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, lbase, WF_REG_RBP, 0u, 0u, aslot));
    }
    wf_emit_xmm_mem16_cold(eng, false, 0u, wf_val_is_stack(r) ? WF_REG_RBP : wf_val_reg(r), wf_val_disp(r));
    wf_emit_xmm_mem16_cold(eng, true, 0u, lbase, ldisp);
    return is_post ? old : lv;
}

// Whether a cast from FROM to TO, one of them a vector, is valid: from and to a vector or an integer of its size.
BUSTER_WF_COLD
static bool wf_vec_cast_ok_cold(WfEngine* eng, uint32_t from, uint32_t to)
{
    return (wf_ty_is_vector(eng, from) || wf_ty_is_vec_cast_int(from)) && (wf_ty_is_vector(eng, to) || wf_ty_is_vec_cast_int(to)) &&
           wf_type_byte_size(eng, from) == wf_type_byte_size(eng, to);
}

// A cast to or from a vector keeps the bits: between two vectors or a vector and an integer, of one size (GNU C, #6038).
// A vector is an object in memory: an integer in a register or an immediate is stored to a slot of its own, and the other
// way the vector's bytes are read as the integer. Anything else fails the unit, as in gcc and clang.
BUSTER_WF_COLD_OZ
static WfVal wf_emit_vec_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t raw_ty = wf_val_type(src);
    const uint32_t src_ty = wf_ty_strip_bitfield(raw_ty);
    const bool src_vec = wf_ty_is_vector(eng, src_ty);
    const bool dst_vec = wf_ty_is_vector(eng, dst_ty);
    const uint32_t sz = wf_type_byte_size(eng, dst_ty);
    const bool ok = wf_vec_cast_ok_cold(eng, src_ty, dst_ty);
    const bool src_in_memory = src_vec || (wf_val_is_lval(src) && !wf_ty_is_bitfield(raw_ty));
    if (!ok)
    {
        if (wf_checks_on(eng))
        {
            wf_fail_cold(eng, (src_ty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID
                                  ? "a void expression cannot be used as a value"
                                  : BUSTER_WF_VEC_CAST_ERROR);
        }
        result = wf_val_pack(dst_reg, dst_vec ? BUSTER_WF_VAL_LVAL : 0u, dst_ty, 0);
    }
    else if (src_in_memory)
    {
        const bool stack = wf_val_is_stack(src);
        const WfVal bits = wf_val_pack(stack ? WF_REG_RBP : wf_val_reg(src), BUSTER_WF_VAL_LVAL | (stack ? BUSTER_WF_VAL_STACK : 0u), dst_ty,
                                       wf_val_disp(src));
        if (dst_vec || wf_ty_is_i128(dst_ty))
        {
            result = bits;
        }
        else
        {
            wf_emit_load_lval(eng, bits, dst_reg);
            result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
        }
    }
    else
    {
        const int32_t slot = wf_vec_alloc_slot_cold(eng, sz);
        uint32_t store_sz = 2u;
        const uint32_t store_op = wf_store_op_for_type(src_ty, &store_sz);
        wf_emit_load_lval(eng, src, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(store_op, store_sz, dst_reg, WF_REG_RBP, 0u, 0u, slot));
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, dst_ty, slot);
    }
    return result;
}

// The conversion of SRC without a cast, where SRC or DST_TY is a vector: only one vector becomes another, of its size.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfVal wf_emit_vec_convert_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    const uint32_t other = wf_ty_is_vector(eng, src_ty) ? dst_ty : src_ty;
    if (wf_ty_is_vec_cast_int(other) && wf_type_byte_size(eng, src_ty) == wf_type_byte_size(eng, dst_ty) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, BUSTER_WF_VEC_IMPLICIT_ERROR);
    }
    return wf_emit_vec_cast_cold(eng, src, dst_ty, dst_reg);
}

// General C17 value conversion (loads value into dst_reg if needed and applies exact cast semantics).
BUSTER_WF_COLD_OZ
static WfVal wf_emit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    if (BUSTER_UNLIKELY(wf_val_is_ov(src)))
    {
        const WfType ov_target = (dst_ty & BUSTER_WF_TY_VOID) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u
                                     ? (WfType){ 0u, 0u }
                                     : wf_type_make(dst_ty, 0u);
        src = wf_ov_emit_addr_cold(eng, wf_ov_val_id(src), ov_target, dst_reg);
    }
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    WfConst src_c;
    const bool src_known = wf_const_val_may_track(eng, src) && wf_const_val_lookup_cold(eng, src, &src_c);
    if ((dst_ty & BUSTER_WF_TY_VOID) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        result = wf_val_pack(dst_reg, 0u, wf_ty_void(), 0);
    }
    else
    {
        if ((dst_ty & BUSTER_WF_TY_STRUCT) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
        {
            if (wf_ty_is_vector(eng, dst_ty))
            {
                result = wf_emit_vec_convert_cold(eng, src, dst_ty, dst_reg);
            }
            else if (wf_ty_is_complex(eng, dst_ty))
            {
                result = wf_cast_invalid_cold(eng, src_ty, dst_ty) ? src : wf_cx_convert_cold(eng, src, dst_ty);
            }
            else
            {
                result = src;
            }
        }
        else if ((src_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT && wf_ty_is_complex(eng, src_ty))
        {
            result = wf_cast_invalid_cold(eng, src_ty, dst_ty) ? wf_val_pack(dst_reg, 0u, dst_ty, 0) : wf_cx_to_real_cold(eng, src, dst_ty, dst_reg);
        }
        else if (wf_ty_is_vector(eng, src_ty))
        {
            result = wf_emit_vec_convert_cold(eng, src, dst_ty, dst_reg);
        }
        else if (BUSTER_UNLIKELY((((src_ty & BUSTER_WF_TY_PTR_MASK) == 0u && (src_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u) ||
                                  (((src_ty | dst_ty) & BUSTER_WF_TY_FLOAT) != 0u && ((src_ty | dst_ty) & BUSTER_WF_TY_PTR_MASK) != 0u)) &&
                                 wf_cast_invalid_cold(eng, src_ty, dst_ty)))
        {
            result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
        }
        else
        {
            if (wf_ty_is_ldouble(dst_ty) || wf_ty_is_ldouble(src_ty))
            {
                result = wf_emit_ldouble_cast_cold(eng, src, dst_ty, dst_reg);
            }
            else
            {
                if (wf_ty_is_i128(dst_ty) || wf_ty_is_i128(src_ty))
                {
                    result = wf_emit_i128_cast_cold(eng, src, dst_ty, dst_reg);
                }
                else
                {
                    result = wf_emit_scalar_cast_cold(eng, src, dst_ty, dst_reg);
                }
            }
        }
    }
    if (BUSTER_UNLIKELY(!eng->failed && !wf_val_is_imm(result) && (src_known || wf_val_is_imm(src))) &&
        (src_known || wf_const_val_lookup_cold(eng, src, &src_c)))
    {
        wf_const_val_record_cast_cold(eng, result, dst_ty, src_c);
    }
    return result;
}

// `(DST_TY)SRC` as it is written: a vector may become an integer of its size, and the other way round.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfVal wf_emit_explicit_cast_cold(WfEngine* eng, WfVal src, uint32_t dst_ty, uint8_t dst_reg)
{
    const bool to_void = (dst_ty & BUSTER_WF_TY_VOID) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
    const bool vector = !to_void && (wf_ty_is_vector(eng, dst_ty) || wf_ty_is_vector(eng, wf_ty_strip_bitfield(wf_val_type(src))));
    return vector ? wf_emit_vec_cast_cold(eng, src, dst_ty, dst_reg) : wf_emit_cast_cold(eng, src, dst_ty, dst_reg);
}

// Ordinary __builtin_signbit/__builtin_signbitf/__builtin_signbitl (#5565): convert the argument to the builtin's
// floating parameter type as clang does, read its sign bit and return int 0 or 1. Float and double values are in
// general registers or memory, shifted after an ordinary load; 80-bit long doubles keep the sign in bit 15 of the
// exponent word at offset 8. The argument is evaluated by the caller exactly once.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_signbit_cold(WfEngine* eng, uint32_t kw, WfVal arg, uint8_t dst_reg)
{
    const uint32_t want_ty = kw == WF_TOK_KW_BUILTIN_SIGNBITF
                                 ? wf_ty_float(false)
                                 : (kw == WF_TOK_KW_BUILTIN_SIGNBIT ? wf_ty_float(true) : wf_ty_ldouble());
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(arg));
    const bool same_ty = kw == WF_TOK_KW_BUILTIN_SIGNBITL
                             ? wf_ty_is_x87(src_ty)
                             : (wf_ty_is_float(src_ty) && !wf_ty_is_ldouble(src_ty) && wf_ty_is_f64(src_ty) == wf_ty_is_f64(want_ty));
    const WfVal conv = same_ty ? arg : wf_emit_cast_cold(eng, arg, want_ty, dst_reg);
    if (kw == WF_TOK_KW_BUILTIN_SIGNBITL && wf_ty_is_x87(want_ty))
    {
        const uint8_t base = wf_val_is_stack(conv) ? WF_REG_RBP : wf_val_reg(conv);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP16U, 2u, dst_reg, base, 0u, 0u, wf_val_disp(conv) + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, 2u, dst_reg, 0u, 0u, 0u, 15));
    }
    else
    {
        wf_emit_load_lval(eng, conv, dst_reg);
        const uint32_t fsz = wf_ty_is_f64(want_ty) ? 3u : 2u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, fsz, dst_reg, 0u, 0u, 0u, fsz == 3u ? 63 : 31));
    }
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
}

BUSTER_WF_COLD_OZ
static WfVal wf_emit_scalar_cast_cold(WfEngine* eng, WfVal src_in, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const WfVal src = wf_ty_is_bool(dst_ty) ? src_in : wf_cx_real_src(eng, src_in, dst_ty);
    const uint32_t src_ty = wf_ty_strip_bitfield(wf_val_type(src));
    if ((dst_ty & BUSTER_WF_TY_VOID) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        result = wf_val_pack(dst_reg, 0u, wf_ty_void(), 0);
    }
    else
    {
        if ((dst_ty & BUSTER_WF_TY_STRUCT) != 0u && (dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
        {
            result = src;
        }
        else
        {
            // Constant folding for integer -> integer / _Bool casts!
            if (wf_val_is_imm(src) && !wf_ty_is_float(src_ty) && !wf_ty_is_float(dst_ty))
            {
                const bool s_zext = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u && wf_ty_size_log2(src_ty) < 3u;
                uint64_t v = s_zext ? (uint64_t)(uint32_t)wf_val_disp(src) : (uint64_t)(int64_t)wf_val_disp(src);
                const bool dst_is_64 = wf_ty_size_log2(dst_ty) == 3u;
                if (wf_ty_is_bool(dst_ty))
                {
                    v = v != 0u ? 1u : 0u;
                }
                else if ((dst_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                {
                    const uint32_t dsz = dst_ty & 3u;
                    const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                    if (dsz == 0u)
                    {
                        v = duns ? (uint64_t)(uint8_t)v : (uint64_t)(int64_t)(int8_t)v;
                    }
                    else if (dsz == 1u)
                    {
                        v = duns ? (uint64_t)(uint16_t)v : (uint64_t)(int64_t)(int16_t)v;
                    }
                    else if (dsz == 2u)
                    {
                        v = duns ? (uint64_t)(uint32_t)v : (uint64_t)(int64_t)(int32_t)v;
                    }
                }
                if (!dst_is_64)
                {
                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, dst_ty, (int32_t)(uint32_t)v);
                }
                else
                {
                    result = wf_pack_or_emit_i64(eng, dst_ty, v, dst_reg);
                }
            }
            else
            {
                uint8_t sreg = dst_reg;
                if ((src & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
                {
                    sreg = wf_val_reg(src);
                }
                else
                {
                    if (wf_ty_is_bitfield(wf_val_type(src)))
                    {
                        wf_emit_bitfield_load_cold(eng, src, dst_reg);
                    }
                    else
                    {
                        wf_emit_load_lval_slow(eng, src, dst_reg);
                    }
                    sreg = dst_reg;
                }

                if (wf_ty_is_float(dst_ty) || wf_ty_is_float(src_ty))
                {
                    wf_emit_fp_conv_cold(eng, dst_ty, src_ty, dst_reg, sreg);
                    result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
                }
                else
                {
                    if (wf_ty_is_bool(dst_ty))
                    {
                        const uint32_t ssz = wf_ty_size_log2(src_ty);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, ssz < 2u ? 2u : ssz, sreg, sreg, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
                        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
                    }
                    else
                    {
                        const uint32_t dsz = wf_ty_size_log2(dst_ty);
                        const uint32_t ssz = wf_ty_size_log2(src_ty);
                        const bool duns = (dst_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (dst_ty & BUSTER_WF_TY_PTR_MASK) != 0u;
                        const bool suns = (src_ty & BUSTER_WF_TY_UNSIGNED) != 0u || (src_ty & BUSTER_WF_TY_PTR_MASK) != 0u;

                        if (dsz == 0u)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
                        }
                        else if (dsz == 1u)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(duns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
                        }
                        else if (dsz == 2u)
                        {
                            if (sreg != dst_reg || ssz == 3u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
                            }
                        }
                        else
                        {
                            // Target is 64-bit integer or pointer!
                            if (ssz == 0u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, suns ? 2u : 3u, dst_reg, sreg, 0u, 0u, 0));
                            }
                            else if (ssz == 1u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(suns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, suns ? 2u : 3u, dst_reg, sreg, 0u, 0u, 0));
                            }
                            else if (ssz == 2u)
                            {
                                if (suns)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, sreg, 0u, 0u, 0));
                                }
                                else
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, dst_reg, sreg, 0u, 0u, 0));
                                }
                            }
                            else if (sreg != dst_reg)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, sreg, 0u, 0u, 0));
                            }
                        }
                        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
                    }
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// 3. Attributes, __asm__ Symbol Rename, WfArrayInfo, WfFnSig, offsetof, _Generic
// ---------------------------------------------------------------------------

// The value of an alignment request (#5571): a power of two up to 4096 is kept, 0 and a negative value ask for
// nothing, and anything else fails the unit rather than being dropped.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_req_align_check_cold(WfEngine* eng, int64_t av)
{
    uint32_t result = 0u;
    if (av > 4096)
    {
        wf_fail_limit_cold(eng, "requested alignment above 4096 is not supported");
    }
    else if (av != 0)
    {
        if (av < 0 || (av & (av - 1)) != 0)
        {
            wf_fail_cold(eng, "requested alignment is not a power of 2");
        }
        else
        {
            result = (uint32_t)av;
        }
    }
    return result;
}

// The alignment that the expression at p asks for, whose `)` is at or before end (#5571), and the token after it.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_req_align_expr_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t* out_next)
{
    uint32_t next = p;
    const WfConst asked = wf_const_int_cold(eng, p, end, WF_CONTEXT_ALIGNMENT, &next);
    if (wf_const_is_missing(&asked) || (next < end && eng->tile->kind[next] != WF_TOK_RPAREN))
    {
        wf_fail_cold(eng, "requested alignment is not an integer constant");
    }
    *out_next = next;
    return wf_req_align_check_cold(eng, (int64_t)asked.integer);
}

// `aligned` or `aligned(N)` at the attribute name token q, inside an attribute list ending at limit: records the
// request for the declaration and for the caller's member or struct (#5571). A bare `aligned` asks for 16, the
// largest alignment any x86-64 type needs, as gcc and clang read it. Returns the last token it read.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_attr_aligned_cold(WfEngine* eng, uint32_t q, uint32_t limit, uint32_t* out_align)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t want = 16u;
    uint32_t next = q;
    if (q + 2u < limit && kinds[q + 1u] == WF_TOK_LPAREN)
    {
        uint32_t ap = q + 2u;
        want = wf_req_align_expr_cold(eng, ap, limit, &ap);
        next = ap;
        if (want != 0u)
        {
            eng->decl_attr_align = want;
        }
    }
    if (want != 0u)
    {
        if (want > eng->decl_req_align)
        {
            eng->decl_req_align = want;
        }
        if (out_align != NULL && want > *out_align)
        {
            *out_align = want;
        }
    }
    return next;
}

// Fails the compile on an attribute that changes the program in a way the engine does not implement (#5572), naming it.
BUSTER_WF_COLD
static void wf_attr_refuse_cold(WfEngine* eng, const uint8_t* name, uint32_t len, const char* suffix)
{
    char nbuf[64];
    const uint32_t nl = len < (uint32_t)sizeof(nbuf) - 1u ? len : (uint32_t)sizeof(nbuf) - 1u;
    memcpy(nbuf, name, nl);
    nbuf[nl] = '\0';
    wf_fail_named_cold(eng, nbuf, suffix);
}

// The interned identifier of an attribute's string argument ("..." at pos), or 0.
BUSTER_WF_COLD
static uint32_t wf_attr_str_arg_cold(WfEngine* eng, uint32_t pos, uint32_t limit)
{
    uint32_t result = 0u;
    if (pos < limit && eng->tile->kind[pos] == WF_TOK_STR)
    {
        uint32_t sp = pos;
        uint8_t tbuf[256];
        const uint32_t tlen = wf_unescape_adj_str_cold(eng, &sp, limit, tbuf, sizeof(tbuf) - 1u);
        if (tlen > 0u)
        {
            result = wf_lower_name_cold(eng, tbuf, tlen);
        }
    }
    return result;
}

// For the rare string arguments (visibility, mode).
static inline bool wf_attr_is(const uint8_t* name, uint32_t len, const char* want)
{
    const size_t wl = strlen(want);
    return (size_t)len == wl && memcmp(name, want, wl) == 0;
}

typedef struct WfAttrIntMode WfAttrIntMode;
struct WfAttrIntMode
{
    const char* name;
    uint8_t len;
    uint8_t bytes;
};

// Integer modes accepted by `__attribute__((mode(...)))` on x86-64 (#5572, #6788).
// Each entry maps a bare mode name (after stripping optional surrounding `__...__`) to its x86-64 byte width;
// signedness and canonical integer rank come from wf_type_mode_cold using the typedef's underlying integer type.
// On x86-64 Linux (LP64), `DI`, `word`, `pointer` and `unwind_word` are 8 bytes (`long` / `unsigned long`, 8-byte aligned).
static const WfAttrIntMode wf_attr_int_modes[] = {
    {
        .name = "QI",
        .len = 2u,
        .bytes = 1u,
    },
    {
        .name = "byte",
        .len = 4u,
        .bytes = 1u,
    },
    {
        .name = "HI",
        .len = 2u,
        .bytes = 2u,
    },
    {
        .name = "SI",
        .len = 2u,
        .bytes = 4u,
    },
    {
        .name = "DI",
        .len = 2u,
        .bytes = 8u,
    },
    {
        .name = "word",
        .len = 4u,
        .bytes = (uint8_t)BUSTER_WF_TARGET_WORD_BYTES,
    },
    {
        .name = "pointer",
        .len = 7u,
        .bytes = (uint8_t)BUSTER_WF_TARGET_POINTER_BYTES,
    },
    {
        .name = "unwind_word",
        .len = 11u,
        .bytes = (uint8_t)BUSTER_WF_TARGET_UNWIND_WORD_BYTES,
    },
    {
        .name = "TI",
        .len = 2u,
        .bytes = 16u,
    },
};

BUSTER_WF_COLD
static uint8_t wf_attr_int_mode_bytes_cold(const uint8_t* name, uint32_t len)
{
    uint8_t bytes = 0u;
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(wf_attr_int_modes) / sizeof(wf_attr_int_modes[0])) && bytes == 0u; i += 1u)
    {
        if (len == (uint32_t)wf_attr_int_modes[i].len && memcmp(name, wf_attr_int_modes[i].name, wf_attr_int_modes[i].len) == 0)
        {
            bytes = wf_attr_int_modes[i].bytes;
        }
    }
    return bytes;
}

enum WfAttrKind
{
    WF_ATTR_NONE = 0,
    WF_ATTR_ADDRESS_SPACE,
    WF_ATTR_ALIAS,
    WF_ATTR_ALIGNED,
    WF_ATTR_ALWAYS_INLINE,
    WF_ATTR_CLEANUP,
    WF_ATTR_CONSTRUCTOR,
    WF_ATTR_DESTRUCTOR,
    WF_ATTR_EXT_VECTOR_TYPE,
    WF_ATTR_GNU_INLINE,
    WF_ATTR_IFUNC,
    WF_ATTR_INTERRUPT,
    WF_ATTR_MODE,
    WF_ATTR_MS_ABI,
    WF_ATTR_MS_STRUCT,
    WF_ATTR_NAKED,
    WF_ATTR_NO_CALLER_SAVED_REGISTERS,
    WF_ATTR_NORETURN,
    WF_ATTR_OVERLOADABLE,
    WF_ATTR_PACKED,
    WF_ATTR_PRESERVE_ALL,
    WF_ATTR_PRESERVE_MOST,
    WF_ATTR_PRESERVE_NONE,
    WF_ATTR_SECTION,
    WF_ATTR_TARGET,
    WF_ATTR_TARGET_CLONES,
    WF_ATTR_TRANSPARENT_UNION,
    WF_ATTR_UNAVAILABLE,
    WF_ATTR_USED,
    WF_ATTR_VECTOR_SIZE,
    WF_ATTR_VECTORCALL,
    WF_ATTR_VISIBILITY,
    WF_ATTR_WEAK,
    WF_ATTR_WEAKREF,
#if BUSTER_WF_OPT
    WF_ATTR_COLD,
    WF_ATTR_SIDE_EFFECT_FREE,
    WF_ATTR_NOINLINE,
    WF_ATTR_RETURNS_TWICE,
#endif
};

// The attribute an identifier names, spelled `name` or `__name__`, or WF_ATTR_NONE for one that only advises: a switch
// on the length and one byte before any compare, as cheap a test as the parser had before #5572, since glibc's headers
// put several advisory attributes on every declaration. The ones that only the optimizer asks for are `cold`, `returns_twice`, and those that
// keep the calls of a function: `noinline`, `noipa` and `optnone`.
static inline uint32_t wf_attr_kind(const uint8_t* name, uint32_t len)
{
    uint32_t kind = WF_ATTR_NONE;
    switch (len)
    {
        case 4u:
            kind = (name[0] == 'm' && memcmp(name, "mode", 4u) == 0) ? (uint32_t)WF_ATTR_MODE : kind;
            kind = (name[0] == 'u' && memcmp(name, "used", 4u) == 0) ? (uint32_t)WF_ATTR_USED : kind;
            kind = (name[0] == 'w' && memcmp(name, "weak", 4u) == 0) ? (uint32_t)WF_ATTR_WEAK : kind;
#if BUSTER_WF_OPT
            kind = (name[0] == 'c' && memcmp(name, "cold", 4u) == 0) ? (uint32_t)WF_ATTR_COLD : kind;
            kind = (name[0] == 'p' && memcmp(name, "pure", 4u) == 0) ? (uint32_t)WF_ATTR_SIDE_EFFECT_FREE : kind;
#endif
            break;
        case 5u:
            kind = (name[0] == 'a' && memcmp(name, "alias", 5u) == 0) ? (uint32_t)WF_ATTR_ALIAS : kind;
            kind = (name[0] == 'i' && memcmp(name, "ifunc", 5u) == 0) ? (uint32_t)WF_ATTR_IFUNC : kind;
            kind = (name[0] == 'n' && memcmp(name, "naked", 5u) == 0) ? (uint32_t)WF_ATTR_NAKED : kind;
#if BUSTER_WF_OPT
            kind = (name[0] == 'n' && memcmp(name, "noipa", 5u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
#endif
            break;
        case 6u:
            kind = (name[0] == 'm' && memcmp(name, "ms_abi", 6u) == 0) ? (uint32_t)WF_ATTR_MS_ABI : kind;
            kind = (name[0] == 'p' && memcmp(name, "packed", 6u) == 0) ? (uint32_t)WF_ATTR_PACKED : kind;
            kind = (name[0] == 't' && memcmp(name, "target", 6u) == 0) ? (uint32_t)WF_ATTR_TARGET : kind;
            break;
        case 7u:
            kind = (name[0] == 'a' && memcmp(name, "aligned", 7u) == 0) ? (uint32_t)WF_ATTR_ALIGNED : kind;
            kind = (name[0] == 'c' && memcmp(name, "cleanup", 7u) == 0) ? (uint32_t)WF_ATTR_CLEANUP : kind;
            kind = (name[0] == 's' && memcmp(name, "section", 7u) == 0) ? (uint32_t)WF_ATTR_SECTION : kind;
            kind = (name[0] == 'w' && memcmp(name, "weakref", 7u) == 0) ? (uint32_t)WF_ATTR_WEAKREF : kind;
#if BUSTER_WF_OPT
            kind = (name[0] == 'o' && memcmp(name, "optnone", 7u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
#endif
            break;
        case 8u:
            kind = (name[2] == 'm' && memcmp(name, "__mode__", 8u) == 0) ? (uint32_t)WF_ATTR_MODE : kind;
            kind = (name[2] == 'u' && memcmp(name, "__used__", 8u) == 0) ? (uint32_t)WF_ATTR_USED : kind;
            kind = (name[2] == 'w' && memcmp(name, "__weak__", 8u) == 0) ? (uint32_t)WF_ATTR_WEAK : kind;
            kind = (name[0] == 'n' && memcmp(name, "noreturn", 8u) == 0) ? (uint32_t)WF_ATTR_NORETURN : kind;
#if BUSTER_WF_OPT
            kind = (name[0] == 'n' && memcmp(name, "noinline", 8u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
            kind = (name[2] == 'c' && memcmp(name, "__cold__", 8u) == 0) ? (uint32_t)WF_ATTR_COLD : kind;
            kind = (name[2] == 'p' && memcmp(name, "__pure__", 8u) == 0) ? (uint32_t)WF_ATTR_SIDE_EFFECT_FREE : kind;
#endif
            break;
        case 9u:
            kind = (name[2] == 'a' && memcmp(name, "__alias__", 9u) == 0) ? (uint32_t)WF_ATTR_ALIAS : kind;
            kind = (name[2] == 'i' && memcmp(name, "__ifunc__", 9u) == 0) ? (uint32_t)WF_ATTR_IFUNC : kind;
            kind = (name[2] == 'n' && memcmp(name, "__naked__", 9u) == 0) ? (uint32_t)WF_ATTR_NAKED : kind;
            kind = (name[0] == 'i' && memcmp(name, "interrupt", 9u) == 0) ? (uint32_t)WF_ATTR_INTERRUPT : kind;
            kind = (name[0] == 'm' && memcmp(name, "ms_struct", 9u) == 0) ? (uint32_t)WF_ATTR_MS_STRUCT : kind;
#if BUSTER_WF_OPT
            kind = (name[2] == 'n' && memcmp(name, "__noipa__", 9u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
            kind = (name[2] == 'c' && memcmp(name, "__const__", 9u) == 0) ? (uint32_t)WF_ATTR_SIDE_EFFECT_FREE : kind;
#endif
            break;
        case 10u:
            kind = (name[2] == 'm' && memcmp(name, "__ms_abi__", 10u) == 0) ? (uint32_t)WF_ATTR_MS_ABI : kind;
            kind = (name[2] == 'p' && memcmp(name, "__packed__", 10u) == 0) ? (uint32_t)WF_ATTR_PACKED : kind;
            kind = (name[2] == 't' && memcmp(name, "__target__", 10u) == 0) ? (uint32_t)WF_ATTR_TARGET : kind;
            kind = (name[0] == 'd' && memcmp(name, "destructor", 10u) == 0) ? (uint32_t)WF_ATTR_DESTRUCTOR : kind;
            kind = (name[0] == 'g' && memcmp(name, "gnu_inline", 10u) == 0) ? (uint32_t)WF_ATTR_GNU_INLINE : kind;
            kind = (name[0] == 'v' && memcmp(name, "vectorcall", 10u) == 0) ? (uint32_t)WF_ATTR_VECTORCALL : kind;
            kind = (name[0] == 'v' && memcmp(name, "visibility", 10u) == 0) ? (uint32_t)WF_ATTR_VISIBILITY : kind;
            break;
        case 11u:
            kind = (name[2] == 'a' && memcmp(name, "__aligned__", 11u) == 0) ? (uint32_t)WF_ATTR_ALIGNED : kind;
            kind = (name[2] == 'c' && memcmp(name, "__cleanup__", 11u) == 0) ? (uint32_t)WF_ATTR_CLEANUP : kind;
            kind = (name[2] == 's' && memcmp(name, "__section__", 11u) == 0) ? (uint32_t)WF_ATTR_SECTION : kind;
            kind = (name[2] == 'w' && memcmp(name, "__weakref__", 11u) == 0) ? (uint32_t)WF_ATTR_WEAKREF : kind;
            kind = (name[0] == 'c' && memcmp(name, "constructor", 11u) == 0) ? (uint32_t)WF_ATTR_CONSTRUCTOR : kind;
            kind = (name[0] == 'u' && memcmp(name, "unavailable", 11u) == 0) ? (uint32_t)WF_ATTR_UNAVAILABLE : kind;
            kind = (name[0] == 'v' && memcmp(name, "vector_size", 11u) == 0) ? (uint32_t)WF_ATTR_VECTOR_SIZE : kind;
#if BUSTER_WF_OPT
            kind = (name[2] == 'o' && memcmp(name, "__optnone__", 11u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
#endif
            break;
        case 12u:
            kind = (name[2] == 'n' && memcmp(name, "__noreturn__", 12u) == 0) ? (uint32_t)WF_ATTR_NORETURN : kind;
            kind = (name[0] == 'o' && memcmp(name, "overloadable", 12u) == 0) ? (uint32_t)WF_ATTR_OVERLOADABLE : kind;
            kind = (name[0] == 'p' && memcmp(name, "preserve_all", 12u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_ALL : kind;
#if BUSTER_WF_OPT
            kind = (name[2] == 'n' && memcmp(name, "__noinline__", 12u) == 0) ? (uint32_t)WF_ATTR_NOINLINE : kind;
#endif
            break;
        case 13u:
            kind = (name[2] == 'i' && memcmp(name, "__interrupt__", 13u) == 0) ? (uint32_t)WF_ATTR_INTERRUPT : kind;
            kind = (name[2] == 'm' && memcmp(name, "__ms_struct__", 13u) == 0) ? (uint32_t)WF_ATTR_MS_STRUCT : kind;
            kind = (name[0] == 'a' && memcmp(name, "address_space", 13u) == 0) ? (uint32_t)WF_ATTR_ADDRESS_SPACE : kind;
            kind = (name[0] == 'a' && memcmp(name, "always_inline", 13u) == 0) ? (uint32_t)WF_ATTR_ALWAYS_INLINE : kind;
            kind = (name[0] == 'p' && memcmp(name, "preserve_most", 13u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_MOST : kind;
            kind = (name[0] == 'p' && memcmp(name, "preserve_none", 13u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_NONE : kind;
            kind = (name[0] == 't' && memcmp(name, "target_clones", 13u) == 0) ? (uint32_t)WF_ATTR_TARGET_CLONES : kind;
#if BUSTER_WF_OPT
            kind = (name[0] == 'r' && memcmp(name, "returns_twice", 13u) == 0) ? (uint32_t)WF_ATTR_RETURNS_TWICE : kind;
#endif
            break;
        case 14u:
            kind = (name[2] == 'd' && memcmp(name, "__destructor__", 14u) == 0) ? (uint32_t)WF_ATTR_DESTRUCTOR : kind;
            kind = (name[2] == 'g' && memcmp(name, "__gnu_inline__", 14u) == 0) ? (uint32_t)WF_ATTR_GNU_INLINE : kind;
            kind = (name[2] == 'v' && memcmp(name, "__vectorcall__", 14u) == 0) ? (uint32_t)WF_ATTR_VECTORCALL : kind;
            kind = (name[2] == 'v' && memcmp(name, "__visibility__", 14u) == 0) ? (uint32_t)WF_ATTR_VISIBILITY : kind;
            break;
        case 15u:
            kind = (name[2] == 'c' && memcmp(name, "__constructor__", 15u) == 0) ? (uint32_t)WF_ATTR_CONSTRUCTOR : kind;
            kind = (name[2] == 'u' && memcmp(name, "__unavailable__", 15u) == 0) ? (uint32_t)WF_ATTR_UNAVAILABLE : kind;
            kind = (name[2] == 'v' && memcmp(name, "__vector_size__", 15u) == 0) ? (uint32_t)WF_ATTR_VECTOR_SIZE : kind;
            kind = (name[0] == 'e' && memcmp(name, "ext_vector_type", 15u) == 0) ? (uint32_t)WF_ATTR_EXT_VECTOR_TYPE : kind;
            break;
        case 16u:
            kind = (name[2] == 'o' && memcmp(name, "__overloadable__", 16u) == 0) ? (uint32_t)WF_ATTR_OVERLOADABLE : kind;
            kind = (name[2] == 'p' && memcmp(name, "__preserve_all__", 16u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_ALL : kind;
            break;
        case 17u:
            kind = (name[2] == 'a' && memcmp(name, "__address_space__", 17u) == 0) ? (uint32_t)WF_ATTR_ADDRESS_SPACE : kind;
            kind = (name[2] == 'a' && memcmp(name, "__always_inline__", 17u) == 0) ? (uint32_t)WF_ATTR_ALWAYS_INLINE : kind;
            kind = (name[2] == 'p' && memcmp(name, "__preserve_most__", 17u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_MOST : kind;
            kind = (name[2] == 'p' && memcmp(name, "__preserve_none__", 17u) == 0) ? (uint32_t)WF_ATTR_PRESERVE_NONE : kind;
            kind = (name[2] == 't' && memcmp(name, "__target_clones__", 17u) == 0) ? (uint32_t)WF_ATTR_TARGET_CLONES : kind;
            kind = (name[0] == 't' && memcmp(name, "transparent_union", 17u) == 0) ? (uint32_t)WF_ATTR_TRANSPARENT_UNION : kind;
#if BUSTER_WF_OPT
            kind = (name[2] == 'r' && memcmp(name, "__returns_twice__", 17u) == 0) ? (uint32_t)WF_ATTR_RETURNS_TWICE : kind;
#endif
            break;
        case 19u:
            kind = (name[2] == 'e' && memcmp(name, "__ext_vector_type__", 19u) == 0) ? (uint32_t)WF_ATTR_EXT_VECTOR_TYPE : kind;
            break;
        case 21u:
            kind = (name[2] == 't' && memcmp(name, "__transparent_union__", 21u) == 0) ? (uint32_t)WF_ATTR_TRANSPARENT_UNION : kind;
            break;
        case 25u:
            kind = (name[0] == 'n' && memcmp(name, "no_caller_saved_registers", 25u) == 0) ? (uint32_t)WF_ATTR_NO_CALLER_SAVED_REGISTERS : kind;
            break;
        case 29u:
            kind = (name[2] == 'n' && memcmp(name, "__no_caller_saved_registers__", 29u) == 0) ? (uint32_t)WF_ATTR_NO_CALLER_SAVED_REGISTERS : kind;
            break;
        default:
            break;
    }
    return kind;
}

// Whether the identifier `id` is the attribute name `packed` or `__packed__`.
BUSTER_WF_PRESERVE_COLD
static bool wf_attr_is_packed_cold(const WfEngine* eng, uint32_t id)
{
    return wf_attr_kind(wf_ident_ptr(eng, id), eng->ident_str_len[id]) == WF_ATTR_PACKED;
}

#include <buster/compiler/target_x86.h>

static inline WfTargetMask wf_tmask_bit(uint32_t bit)
{
    WfTargetMask m = { 0u, 0u };
    if (bit < 64u)
    {
        m.lo = UINT64_C(1) << bit;
    }
    else if (bit < 128u)
    {
        m.hi = UINT64_C(1) << (bit - 64u);
    }
    return m;
}

static inline bool wf_tmask_has(WfTargetMask m, uint32_t bit)
{
    return bit < 64u ? ((m.lo >> bit) & 1u) != 0u : (bit < 128u && ((m.hi >> (bit - 64u)) & 1u) != 0u);
}

static inline WfTargetMask wf_tmask_or(WfTargetMask a, WfTargetMask b)
{
    return (WfTargetMask){ a.lo | b.lo, a.hi | b.hi };
}

static inline WfTargetMask wf_tmask_and(WfTargetMask a, WfTargetMask b)
{
    return (WfTargetMask){ a.lo & b.lo, a.hi & b.hi };
}

static inline WfTargetMask wf_tmask_andnot(WfTargetMask a, WfTargetMask b)
{
    return (WfTargetMask){ a.lo & ~b.lo, a.hi & ~b.hi };
}

static inline bool wf_tmask_any(WfTargetMask m)
{
    return (m.lo | m.hi) != 0u;
}

static inline bool wf_tmask_eq(WfTargetMask a, WfTargetMask b)
{
    return a.lo == b.lo && a.hi == b.hi;
}

// Binary searches the sorted wf_target_features table for name[0..len) (#6793, #6252).
BUSTER_WF_PRESERVE_COLD
static const WfTargetEntry* wf_target_lookup_feat_cold(const uint8_t* name, uint32_t len)
{
    const uint32_t count = (uint32_t)(sizeof(wf_target_features) / sizeof(wf_target_features[0]));
    uint32_t lo = 0u;
    uint32_t hi = count;
    const WfTargetEntry* found = NULL;
    while (lo < hi && found == NULL)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        const WfTargetEntry* const e = &wf_target_features[mid];
        const uint32_t min_len = len < (uint32_t)e->len ? len : (uint32_t)e->len;
        int cmp = min_len != 0u ? memcmp(name, e->name, min_len) : 0;
        if (cmp == 0)
        {
            cmp = len < (uint32_t)e->len ? -1 : (len > (uint32_t)e->len ? 1 : 0);
        }
        if (cmp == 0)
        {
            found = e;
        }
        else if (cmp < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1u;
        }
    }
    return found;
}

// Binary searches the sorted wf_target_cpus table for name[0..len) (#6793, #6252).
BUSTER_WF_PRESERVE_COLD
static const WfTargetCpuEntry* wf_target_lookup_cpu_cold(const uint8_t* name, uint32_t len)
{
    const uint32_t count = (uint32_t)(sizeof(wf_target_cpus) / sizeof(wf_target_cpus[0]));
    uint32_t lo = 0u;
    uint32_t hi = count;
    const WfTargetCpuEntry* found = NULL;
    while (lo < hi && found == NULL)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        const WfTargetCpuEntry* const e = &wf_target_cpus[mid];
        const uint32_t min_len = len < (uint32_t)e->len ? len : (uint32_t)e->len;
        int cmp = min_len != 0u ? memcmp(name, e->name, min_len) : 0;
        if (cmp == 0)
        {
            cmp = len < (uint32_t)e->len ? -1 : (len > (uint32_t)e->len ? 1 : 0);
        }
        if (cmp == 0)
        {
            found = e;
        }
        else if (cmp < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1u;
        }
    }
    return found;
}

// Applies Clang's post-pass feature implications (avx -> xsave, sse4.2 -> crc32|popcnt) (#6252).
BUSTER_WF_COLD_END
static WfTargetMask wf_target_apply_post_rules_cold(WfTargetMask m)
{
    const uint32_t n = (uint32_t)(sizeof(wf_target_post_rules) / sizeof(wf_target_post_rules[0]));
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        if (wf_tmask_has(m, wf_target_post_rules[i].trigger_bit))
        {
            m = wf_tmask_or(m, wf_target_post_rules[i].add);
        }
    }
    return m;
}

// Applies a single named feature toggle (enable=true for -m<name>, false for -mno-<name>) to mask m (#6252).
BUSTER_WF_COLD_END
static WfTargetMask wf_target_apply_name_cold(WfTargetMask m, const char* name, bool enable)
{
    char buf[64];
    const uint32_t nlen = (uint32_t)strlen(name);
    const WfTargetEntry* e = NULL;
    if (enable)
    {
        e = wf_target_lookup_feat_cold((const uint8_t*)name, nlen);
    }
    else if (nlen + 3u < sizeof(buf))
    {
        memcpy(buf, "no-", 3u);
        memcpy(buf + 3u, name, nlen + 1u);
        e = wf_target_lookup_feat_cold((const uint8_t*)buf, nlen + 3u);
    }
    if (e != NULL)
    {
        if (wf_tmask_any(e->on))
        {
            m = wf_tmask_or(m, e->on);
        }
        if (wf_tmask_any(e->off))
        {
            m = wf_tmask_andnot(m, e->off);
        }
    }
    return m;
}

typedef struct WfHostCpuidFeat WfHostCpuidFeat;
struct WfHostCpuidFeat
{
    uint8_t bit;
    const char* name;
};

BUSTER_WF_COLD_END
static void wf_target_probe_feats_cold(
    WfTargetMask* detected, WfTargetMask* probed, uint32_t reg, bool os_ok, const WfHostCpuidFeat* list, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const WfTargetEntry* const e = wf_target_lookup_feat_cold((const uint8_t*)list[i].name, (uint32_t)strlen(list[i].name));
        if (e != NULL && e->feat_bit < 114u)
        {
            *probed = wf_tmask_or(*probed, wf_tmask_bit(e->feat_bit));
        }
        if (os_ok && (reg & (UINT32_C(1) << list[i].bit)) != 0u)
        {
            *detected = wf_target_apply_name_cold(*detected, list[i].name, true);
        }
    }
}

// Resolves the host CPU's 128-bit target feature mask for -march=native (#6252).
// Any feature bit not probed in CPUID is left enabled so an unmodeled host feature never causes a false refusal.
BUSTER_MAYBE_UNUSED BUSTER_WF_COLD_END // the fuzzer has no command line
static WfTargetMask wf_target_host_mask_cold(void)
{
    static const WfHostCpuidFeat l1_ecx[] = {
        { 0u, "sse3" },
        { 1u, "pclmul" },
        { 9u, "ssse3" },
        { 13u, "cx16" },
        { 19u, "sse4.1" },
        { 20u, "sse4.2" },
        { 20u, "crc32" },
        { 22u, "movbe" },
        { 23u, "popcnt" },
        { 25u, "aes" },
        { 26u, "xsave" },
        { 30u, "rdrnd" },
    };
    static const WfHostCpuidFeat l1_ecx_avx[] = {
        { 12u, "fma" },
        { 28u, "avx" },
        { 29u, "f16c" },
    };
    static const WfHostCpuidFeat l1_edx[] = {
        { 24u, "fxsr" },
    };
    static const WfHostCpuidFeat l7_ebx[] = {
        { 0u, "fsgsbase" },
        { 2u, "sgx" },
        { 3u, "bmi" },
        { 8u, "bmi2" },
        { 10u, "invpcid" },
        { 11u, "rtm" },
        { 18u, "rdseed" },
        { 19u, "adx" },
        { 23u, "clflushopt" },
        { 24u, "clwb" },
        { 25u, "ptwrite" },
        { 29u, "sha" },
    };
    static const WfHostCpuidFeat l7_ebx_avx[] = {
        { 5u, "avx2" },
    };
    static const WfHostCpuidFeat l7_ebx_avx512[] = {
        { 16u, "avx512f" },
        { 17u, "avx512dq" },
        { 21u, "avx512ifma" },
        { 28u, "avx512cd" },
        { 30u, "avx512bw" },
        { 31u, "avx512vl" },
    };
    static const WfHostCpuidFeat l7_ecx[] = {
        { 4u, "pku" },
        { 5u, "waitpkg" },
        { 7u, "shstk" },
        { 8u, "gfni" },
        { 22u, "rdpid" },
        { 25u, "cldemote" },
        { 27u, "movdiri" },
        { 28u, "movdir64b" },
        { 29u, "enqcmd" },
    };
    static const WfHostCpuidFeat l7_ecx_avx[] = {
        { 9u, "vaes" },
        { 10u, "vpclmulqdq" },
    };
    static const WfHostCpuidFeat l7_ecx_avx512[] = {
        { 1u, "avx512vbmi" },
        { 6u, "avx512vbmi2" },
        { 11u, "avx512vnni" },
        { 12u, "avx512bitalg" },
        { 14u, "avx512vpopcntdq" },
    };
    static const WfHostCpuidFeat l7_edx[] = {
        { 5u, "uintr" },
        { 14u, "serialize" },
        { 16u, "tsxldtrk" },
        { 18u, "pconfig" },
    };
    static const WfHostCpuidFeat l7_edx_avx512[] = {
        { 8u, "avx512vp2intersect" },
        { 23u, "avx512fp16" },
    };
    static const WfHostCpuidFeat l7_edx_amx[] = {
        { 22u, "amx-bf16" },
        { 24u, "amx-tile" },
        { 25u, "amx-int8" },
    };
    static const WfHostCpuidFeat l7_1_eax[] = {
        { 3u, "raoint" },
        { 7u, "cmpccxadd" },
        { 22u, "hreset" },
    };
    static const WfHostCpuidFeat l7_1_eax_avx[] = {
        { 0u, "sha512" },
        { 1u, "sm3" },
        { 2u, "sm4" },
        { 4u, "avxvnni" },
        { 23u, "avxifma" },
    };
    static const WfHostCpuidFeat l7_1_eax_avx512[] = {
        { 5u, "avx512bf16" },
    };
    static const WfHostCpuidFeat l7_1_eax_amx[] = {
        { 21u, "amx-fp16" },
    };
    static const WfHostCpuidFeat l7_1_edx[] = {
        { 14u, "prefetchi" },
        { 15u, "usermsr" },
    };
    static const WfHostCpuidFeat l7_1_edx_avx[] = {
        { 4u, "avxvnniint8" },
        { 5u, "avxneconvert" },
        { 10u, "avxvnniint16" },
    };
    static const WfHostCpuidFeat l7_1_edx_amx[] = {
        { 8u, "amx-complex" },
    };
    static const WfHostCpuidFeat ld_1_eax[] = {
        { 0u, "xsaveopt" },
        { 1u, "xsavec" },
        { 3u, "xsaves" },
    };
    static const WfHostCpuidFeat ext1_ecx[] = {
        { 0u, "sahf" },
        { 5u, "lzcnt" },
        { 6u, "sse4a" },
        { 8u, "prfchw" },
        { 15u, "lwp" },
        { 21u, "tbm" },
        { 29u, "mwaitx" },
    };
    static const WfHostCpuidFeat ext1_ecx_avx[] = {
        { 11u, "xop" },
        { 16u, "fma4" },
    };
    static const WfHostCpuidFeat ext8_ebx[] = {
        { 0u, "clzero" },
        { 4u, "rdpru" },
        { 9u, "wbnoinvd" },
    };
    WfTargetMask detected = wf_target_x86_64_base;
    WfTargetMask probed = wf_target_x86_64_base;
    const unsigned int max_leaf = __get_cpuid_max(0u, NULL);
    const unsigned int max_ext = __get_cpuid_max(0x80000000u, NULL);
    unsigned int eax = 0u;
    unsigned int ebx = 0u;
    unsigned int ecx = 0u;
    unsigned int edx = 0u;
    bool osxsave = false;
    bool avx_os = false;
    bool avx512_os = false;
    bool amx_os = false;
    if (max_leaf >= 1u)
    {
        __cpuid(1u, eax, ebx, ecx, edx);
        osxsave = (ecx & (1u << 27)) != 0u;
        if (osxsave)
        {
            unsigned int xlo = 0u;
            unsigned int xhi = 0u;
            __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0u));
            avx_os = (xlo & 0x6u) == 0x6u;
            avx512_os = (xlo & 0xe6u) == 0xe6u;
            amx_os = (xlo & 0x60000u) == 0x60000u;
        }
    }
    const bool has_xsave = osxsave && (ecx & (1u << 26)) != 0u;
    wf_target_probe_feats_cold(&detected, &probed, ecx, true, l1_ecx, (uint32_t)(sizeof(l1_ecx) / sizeof(l1_ecx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ecx, avx_os, l1_ecx_avx, (uint32_t)(sizeof(l1_ecx_avx) / sizeof(l1_ecx_avx[0])));
    wf_target_probe_feats_cold(&detected, &probed, edx, true, l1_edx, (uint32_t)(sizeof(l1_edx) / sizeof(l1_edx[0])));
    eax = 0u;
    ebx = 0u;
    ecx = 0u;
    edx = 0u;
    if (max_leaf >= 7u)
    {
        __cpuid_count(7u, 0u, eax, ebx, ecx, edx);
    }
    wf_target_probe_feats_cold(&detected, &probed, ebx, true, l7_ebx, (uint32_t)(sizeof(l7_ebx) / sizeof(l7_ebx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ebx, avx_os, l7_ebx_avx, (uint32_t)(sizeof(l7_ebx_avx) / sizeof(l7_ebx_avx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ebx, avx512_os, l7_ebx_avx512, (uint32_t)(sizeof(l7_ebx_avx512) / sizeof(l7_ebx_avx512[0])));
    wf_target_probe_feats_cold(&detected, &probed, ecx, true, l7_ecx, (uint32_t)(sizeof(l7_ecx) / sizeof(l7_ecx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ecx, avx_os, l7_ecx_avx, (uint32_t)(sizeof(l7_ecx_avx) / sizeof(l7_ecx_avx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ecx, avx512_os, l7_ecx_avx512, (uint32_t)(sizeof(l7_ecx_avx512) / sizeof(l7_ecx_avx512[0])));
    wf_target_probe_feats_cold(&detected, &probed, edx, true, l7_edx, (uint32_t)(sizeof(l7_edx) / sizeof(l7_edx[0])));
    wf_target_probe_feats_cold(&detected, &probed, edx, avx512_os, l7_edx_avx512, (uint32_t)(sizeof(l7_edx_avx512) / sizeof(l7_edx_avx512[0])));
    wf_target_probe_feats_cold(&detected, &probed, edx, amx_os, l7_edx_amx, (uint32_t)(sizeof(l7_edx_amx) / sizeof(l7_edx_amx[0])));
    unsigned int a1 = 0u;
    unsigned int b1 = 0u;
    unsigned int c1 = 0u;
    unsigned int d1 = 0u;
    if (max_leaf >= 7u && eax >= 1u)
    {
        __cpuid_count(7u, 1u, a1, b1, c1, d1);
    }
    wf_target_probe_feats_cold(&detected, &probed, a1, true, l7_1_eax, (uint32_t)(sizeof(l7_1_eax) / sizeof(l7_1_eax[0])));
    wf_target_probe_feats_cold(&detected, &probed, a1, avx_os, l7_1_eax_avx, (uint32_t)(sizeof(l7_1_eax_avx) / sizeof(l7_1_eax_avx[0])));
    wf_target_probe_feats_cold(&detected, &probed, a1, avx512_os, l7_1_eax_avx512, (uint32_t)(sizeof(l7_1_eax_avx512) / sizeof(l7_1_eax_avx512[0])));
    wf_target_probe_feats_cold(&detected, &probed, a1, amx_os, l7_1_eax_amx, (uint32_t)(sizeof(l7_1_eax_amx) / sizeof(l7_1_eax_amx[0])));
    wf_target_probe_feats_cold(&detected, &probed, d1, true, l7_1_edx, (uint32_t)(sizeof(l7_1_edx) / sizeof(l7_1_edx[0])));
    wf_target_probe_feats_cold(&detected, &probed, d1, avx_os, l7_1_edx_avx, (uint32_t)(sizeof(l7_1_edx_avx) / sizeof(l7_1_edx_avx[0])));
    wf_target_probe_feats_cold(&detected, &probed, d1, amx_os, l7_1_edx_amx, (uint32_t)(sizeof(l7_1_edx_amx) / sizeof(l7_1_edx_amx[0])));
    unsigned int xd_a = 0u;
    unsigned int xd_b = 0u;
    unsigned int xd_c = 0u;
    unsigned int xd_d = 0u;
    if (max_leaf >= 0xdu && has_xsave)
    {
        __cpuid_count(0xdu, 1u, xd_a, xd_b, xd_c, xd_d);
    }
    wf_target_probe_feats_cold(&detected, &probed, xd_a, has_xsave, ld_1_eax, (uint32_t)(sizeof(ld_1_eax) / sizeof(ld_1_eax[0])));
    eax = 0u;
    ebx = 0u;
    ecx = 0u;
    edx = 0u;
    if (max_ext >= 0x80000001u)
    {
        __cpuid(0x80000001u, eax, ebx, ecx, edx);
    }
    wf_target_probe_feats_cold(&detected, &probed, ecx, true, ext1_ecx, (uint32_t)(sizeof(ext1_ecx) / sizeof(ext1_ecx[0])));
    wf_target_probe_feats_cold(&detected, &probed, ecx, avx_os, ext1_ecx_avx, (uint32_t)(sizeof(ext1_ecx_avx) / sizeof(ext1_ecx_avx[0])));
    eax = 0u;
    ebx = 0u;
    ecx = 0u;
    edx = 0u;
    if (max_ext >= 0x80000008u)
    {
        __cpuid(0x80000008u, eax, ebx, ecx, edx);
    }
    wf_target_probe_feats_cold(&detected, &probed, ebx, true, ext8_ebx, (uint32_t)(sizeof(ext8_ebx) / sizeof(ext8_ebx[0])));
    detected = wf_target_apply_post_rules_cold(detected);
    detected.lo |= ~probed.lo;
    detected.hi |= ~probed.hi;
    return detected;
}

// Parses a comma-separated x86-64 __attribute__((target(...))) string matching clang 23 (#6793, #6252):
//   - Any unknown/unsupported token, empty token, whitespace, or duplicate arch=/tune= ignores the whole attribute.
//   - "default" is valid only as the sole token.
//   - arch=<cpu> sets the base ISA regardless of position; features apply left-to-right on top of it.
// Returns true and writes *out_spec when the attribute is valid; returns false when clang ignores it.
BUSTER_WF_PRESERVE_COLD
static bool wf_parse_target_isa_cold(const uint8_t* s, uint32_t len, WfTargetSpec* out_spec)
{
    bool ok = len != 0u;
    if (ok && len == 7u && memcmp(s, "default", 7u) == 0)
    {
        *out_spec = (WfTargetSpec){ 0 };
    }
    else if (ok)
    {
        bool has_arch = false;
        bool has_tune = false;
        uint8_t arch_bits = 0u;
        uint8_t feat_bits = 0u;
        WfTargetMask arch_on = { 0u, 0u };
        WfTargetMask feat_on = { 0u, 0u };
        WfTargetMask feat_off = { 0u, 0u };
        WfTargetMask explicit_on = { 0u, 0u };
        uint32_t i = 0u;
        while (ok && i <= len)
        {
            const uint32_t start = i;
            while (i < len && s[i] != ',')
            {
                i += 1u;
            }
            uint32_t ts = start;
            uint32_t te = i;
            while (ts < te && (s[ts] == ' ' || s[ts] == '\t'))
            {
                ts += 1u;
            }
            while (te > ts && (s[te - 1u] == ' ' || s[te - 1u] == '\t'))
            {
                te -= 1u;
            }
            const uint8_t* const tok = s + ts;
            const uint32_t tlen = te - ts;
            if (tlen == 0u)
            {
                ok = false;
            }
            else if (tlen > 5u && memcmp(tok, "arch=", 5u) == 0)
            {
                uint32_t ao = 5u;
                while (ao < tlen && (tok[ao] == ' ' || tok[ao] == '\t'))
                {
                    ao += 1u;
                }
                const WfTargetCpuEntry* const e = wf_target_lookup_cpu_cold(tok + ao, tlen - ao);
                if (has_arch || e == NULL)
                {
                    ok = false;
                }
                else
                {
                    has_arch = true;
                    arch_bits = e->bits;
                    arch_on = e->on;
                }
            }
            else if (tlen > 5u && memcmp(tok, "tune=", 5u) == 0)
            {
                uint32_t to = 5u;
                while (to < tlen && (tok[to] == ' ' || tok[to] == '\t'))
                {
                    to += 1u;
                }
                const WfTargetCpuEntry* const e = wf_target_lookup_cpu_cold(tok + to, tlen - to);
                if (has_tune || e == NULL)
                {
                    ok = false;
                }
                else
                {
                    has_tune = true;
                }
            }
            else
            {
                const WfTargetEntry* const e = wf_target_lookup_feat_cold(tok, tlen);
                if (e == NULL)
                {
                    ok = false;
                }
                else
                {
                    feat_bits = wf_target_bits_merge(feat_bits, e->bits);
                    if (wf_tmask_any(e->on))
                    {
                        feat_on = wf_tmask_or(feat_on, e->on);
                        feat_off = wf_tmask_andnot(feat_off, e->on);
                        if (e->feat_bit < 128u)
                        {
                            explicit_on = wf_tmask_or(explicit_on, wf_tmask_bit(e->feat_bit));
                        }
                        else
                        {
                            explicit_on = wf_tmask_or(explicit_on, e->on);
                        }
                    }
                    if (wf_tmask_any(e->off))
                    {
                        feat_off = wf_tmask_or(feat_off, e->off);
                        feat_on = wf_tmask_andnot(feat_on, e->off);
                        explicit_on = wf_tmask_andnot(explicit_on, e->off);
                    }
                }
            }
            i += 1u;
        }
        if (ok)
        {
            if (has_arch)
            {
                const WfTargetMask full_on = wf_tmask_or(wf_tmask_andnot(arch_on, feat_off), feat_on);
                *out_spec = (WfTargetSpec){
                    .on = full_on,
                    .off = { ~UINT64_C(0), ~UINT64_C(0) },
                    .explicit_on = wf_tmask_any(explicit_on) ? explicit_on : full_on,
                    .vec_bits = wf_target_bits_merge(arch_bits, feat_bits),
                };
            }
            else
            {
                *out_spec = (WfTargetSpec){
                    .on = feat_on,
                    .off = feat_off,
                    .explicit_on = explicit_on,
                    .vec_bits = feat_bits,
                };
            }
        }
    }
    return ok;
}

// Interns a parsed WfTargetSpec into eng->target_specs[], returning 1-based index (0 for empty/default spec) (#6252).
BUSTER_WF_COLD_END
static uint16_t wf_intern_target_spec_cold(WfEngine* eng, const WfTargetSpec* spec)
{
    uint16_t idx = 0u;
    if (wf_tmask_any(spec->on) || wf_tmask_any(spec->off) || spec->vec_bits != 0u)
    {
        for (uint32_t i = 0u; i < eng->target_spec_count && idx == 0u; i += 1u)
        {
            const WfTargetSpec* const cur = &eng->target_specs[i];
            if (wf_tmask_eq(cur->on, spec->on) && wf_tmask_eq(cur->off, spec->off) &&
                wf_tmask_eq(cur->explicit_on, spec->explicit_on) && cur->vec_bits == spec->vec_bits)
            {
                idx = (uint16_t)(i + 1u);
            }
        }
        if (idx == 0u)
        {
            if (eng->target_spec_count >= eng->target_spec_cap && eng->target_spec_cap < 65535u)
            {
                const uint32_t ncap = eng->target_spec_cap == 0u ? 128u : eng->target_spec_cap * 2u;
                const uint32_t cap = ncap > 65535u ? 65535u : ncap;
                void* const mem = mmap(NULL, (size_t)cap * sizeof(WfTargetSpec), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (mem != MAP_FAILED)
                {
                    if (eng->target_specs != NULL && eng->target_spec_count != 0u)
                    {
                        memcpy(mem, eng->target_specs, (size_t)eng->target_spec_count * sizeof(WfTargetSpec));
                        (void)munmap(eng->target_specs, (size_t)eng->target_spec_cap * sizeof(WfTargetSpec));
                    }
                    eng->target_specs = (WfTargetSpec*)mem;
                    eng->target_spec_cap = cap;
                }
            }
            if (eng->target_specs != NULL && eng->target_spec_count < eng->target_spec_cap)
            {
                eng->target_specs[eng->target_spec_count] = *spec;
                eng->target_spec_count += 1u;
                idx = (uint16_t)eng->target_spec_count;
            }
            else
            {
                wf_fail_cold(eng, "no memory for target attribute specs");
            }
        }
    }
    return idx;
}

// Reads the string literal argument(s) of a target(...) attribute at [args, args_end) (#6793, #6252).
// Returns true and writes *out_bits and *out_idx if valid; false if clang ignores the attribute.
BUSTER_WF_PRESERVE_COLD
static bool wf_attr_target_spec_cold(WfEngine* eng, uint32_t args, uint32_t args_end, uint8_t* out_bits, uint16_t* out_idx)
{
    bool ok = false;
    if (args < args_end && eng->tile->kind[args] == WF_TOK_STR)
    {
        uint32_t sp = args;
        uint8_t tbuf[256];
        const uint32_t tlen = wf_unescape_adj_str_cold(eng, &sp, args_end, tbuf, sizeof(tbuf) - 1u);
        WfTargetSpec spec = { 0 };
        if (sp == args_end && wf_parse_target_isa_cold(tbuf, tlen, &spec))
        {
            *out_bits = spec.vec_bits;
            *out_idx = wf_intern_target_spec_cold(eng, &spec);
            ok = true;
        }
    }
    return ok;
}

// Evaluates the effective 128-bit target feature set of a function with interned spec tidx (#6252).
BUSTER_WF_COLD_END
static WfTargetMask wf_eval_target_mask_cold(const WfEngine* eng, uint16_t tidx)
{
    WfTargetMask eff = eng->tu_target_mask;
    if (tidx != 0u && (uint32_t)(tidx - 1u) < eng->target_spec_count)
    {
        const WfTargetSpec* const spec = &eng->target_specs[tidx - 1u];
        eff = wf_tmask_or(wf_tmask_andnot(eff, spec->off), spec->on);
    }
    return wf_target_apply_post_rules_cold(eff);
}

// Picks the primary missing feature bit from cand (preferring a maximal feature not implied by another in cand) (#6252).
BUSTER_WF_COLD_END
static uint32_t wf_pick_missing_feat_bit_cold(WfTargetMask cand)
{
    const uint32_t nbits = (uint32_t)(sizeof(wf_target_bit_to_feat) / sizeof(wf_target_bit_to_feat[0]));
    uint32_t best = UINT32_MAX;
    uint32_t first = UINT32_MAX;
    for (uint32_t b = 0u; b < nbits; b += 1u)
    {
        if (wf_tmask_has(cand, b))
        {
            if (first == UINT32_MAX)
            {
                first = b;
            }
            bool implied_by_other = false;
            for (uint32_t o = 0u; o < nbits && !implied_by_other; o += 1u)
            {
                if (o != b && wf_tmask_has(cand, o))
                {
                    const WfTargetMask on = wf_target_apply_post_rules_cold(wf_target_features[wf_target_bit_to_feat[o]].on);
                    implied_by_other = wf_tmask_has(on, b);
                }
            }
            if (!implied_by_other && best == UINT32_MAX)
            {
                best = b;
            }
        }
    }
    return best != UINT32_MAX ? best : first;
}

// Checks whether a direct call from caller_id (with target spec caller_idx) to always_inline callee_id requires any
// target feature that the caller lacks, emitting clang's diagnostic on mismatch (#6252).
BUSTER_WF_COLD_END
static void wf_check_ai_target_for_cold(WfEngine* eng, uint32_t caller_id, uint16_t caller_idx, uint32_t callee_id)
{
    if (eng->fn_target_max != 0u && !eng->failed && callee_id != 0u && callee_id < BUSTER_WF_MAX_IDENTS)
    {
        const uint16_t callee_idx = wf_fn_target_idx_of(eng, callee_id);
        if (callee_idx != caller_idx)
        {
            const WfTargetMask caller_mask = wf_eval_target_mask_cold(eng, caller_idx);
            const WfTargetMask callee_mask = wf_eval_target_mask_cold(eng, callee_idx);
            const WfTargetMask missing = wf_tmask_andnot(callee_mask, caller_mask);
            if (wf_tmask_any(missing))
            {
                WfTargetMask cand = missing;
                if (callee_idx != 0u && (uint32_t)(callee_idx - 1u) < eng->target_spec_count)
                {
                    const WfTargetMask exp_miss = wf_tmask_and(missing, eng->target_specs[callee_idx - 1u].explicit_on);
                    if (wf_tmask_any(exp_miss))
                    {
                        cand = exp_miss;
                    }
                }
                const uint32_t bit = wf_pick_missing_feat_bit_cold(cand);
                const char* const feat = bit < (uint32_t)(sizeof(wf_target_bit_to_feat) / sizeof(wf_target_bit_to_feat[0]))
                                             ? wf_target_features[wf_target_bit_to_feat[bit]].name
                                             : "unknown";
                const char* const callee_name = (const char*)wf_ident_ptr(eng, callee_id);
                const int callee_len = (int)eng->ident_str_len[callee_id];
                const char* const caller_name = caller_id != 0u && caller_id < BUSTER_WF_MAX_IDENTS
                                                    ? (const char*)wf_ident_ptr(eng, caller_id)
                                                    : "";
                const int caller_len = caller_id != 0u && caller_id < BUSTER_WF_MAX_IDENTS
                                           ? (int)eng->ident_str_len[caller_id]
                                           : 0;
#if BUSTER_WF_OPT
                const bool may_write = eng->b1_refused == NULL || *eng->b1_refused == 0u;
#else
                const bool may_write = true;
#endif
                if (may_write)
                {
                    snprintf(eng->fail_text, sizeof(eng->fail_text),
                             "always_inline function '%.*s' requires target feature '%s', but would be inlined into function '%.*s' that is compiled without support for '%s'",
                             callee_len, callee_name, feat, caller_len, caller_name, feat);
                    wf_fail_cold(eng, eng->fail_text);
                }
            }
        }
    }
}

// Checks a direct call in -O0 lowering when eng->fn_target_max != 0 and !eng->dead (#6252).
BUSTER_WF_COLD_END
static void wf_check_direct_ai_target_cold(WfEngine* eng, uint32_t id, WfBind bv)
{
    if (wf_bind_sym_kind(bv) == WF_SYM_FUNC &&
        ((bv & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u || (wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_ALWAYS_INLINE) != 0u))
    {
        const uint32_t caller_id = eng->cur_fn_target_name_id != 0u ? eng->cur_fn_target_name_id : eng->cur_fn_name_id;
        wf_check_ai_target_for_cold(eng, caller_id, eng->cur_fn_target_idx, id);
    }
}

// One item of an attribute list that wf_attr_kind knows: NAME (without the __ __ wrapping) and the tokens of its
// parenthesized arguments, [args, args_end), empty when it has none. Attributes that only advise (cold, pure, nonnull,
// format, unused, ...) are ignored; those that change layout, linkage, the calling convention or control flow are
// applied or refuse the compile (#5572).
BUSTER_WF_PRESERVE_COLD
static void wf_apply_attr_item_cold(WfEngine* eng, uint32_t kind, const uint8_t* name, uint32_t len, uint32_t args,
                                    uint32_t args_end, uint32_t* out_align)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const bool has_args = args < args_end;
    if (kind == WF_ATTR_WEAK)
    {
        eng->decl_is_weak = eng->decl_is_weak || eng->local_scope_depth == 0u; // in a body it is still the function's own
        eng->decl_link_attrs |= BUSTER_WF_LINK_WEAK;
    }
    else if (kind == WF_ATTR_USED)
    {
        eng->decl_keep_fn = true;
    }
    else if (kind == WF_ATTR_ALIAS)
    {
        const uint32_t tid = wf_attr_str_arg_cold(eng, args, args_end);
        if (tid != 0u)
        {
            eng->decl_alias_target_id = tid;
        }
    }
    else if (kind == WF_ATTR_PACKED)
    {
        eng->decl_is_packed = true;
    }
    else if (kind == WF_ATTR_ALIGNED)
    {
        // #5571's reading: the name token is before the arguments' '(' (or right before args when there is none).
        const uint32_t name_tok = kinds[args - 1u] == WF_TOK_LPAREN ? args - 2u : args - 1u;
        (void)wf_attr_aligned_cold(eng, name_tok, args_end, out_align);
    }
    else if (kind == WF_ATTR_GNU_INLINE)
    {
        eng->decl_is_gnu_inline = true;
    }
    else if (kind == WF_ATTR_ALWAYS_INLINE)
    {
        eng->decl_link_attrs |= BUSTER_WF_LINK_ALWAYS_INLINE;
#if BUSTER_WF_OPT
        if (eng->opt != NULL)
        {
            eng->opt->store.always_inline = true;
        }
#endif
    }
    else if (kind == WF_ATTR_NORETURN)
    {
        // Inside `__attribute__((`, which stands by itself in a declaration and not in a parameter's or a member's.
        wf_note_noreturn(eng, args - 1u, 2u);
    }
    else if (kind == WF_ATTR_CONSTRUCTOR || kind == WF_ATTR_DESTRUCTOR)
    {
        const bool is_ctor = kind == WF_ATTR_CONSTRUCTOR;
        uint32_t prio = BUSTER_WF_INIT_PRIO_NONE;
        if (has_args)
        {
            uint32_t pp = args;
            const int64_t pv = wf_const_count_cold(eng, args, args_end, WF_CONTEXT_PRIORITY, &pp);
            // 65535 and above is the default priority, as clang has it.
            if (pv < 0)
            {
                wf_fail_cold(eng, "a constructor or destructor attribute's priority is negative");
            }
            else if (pv < 65535)
            {
                prio = (uint32_t)pv + 1u;
            }
        }
        eng->decl_keep_fn = true;
        if (is_ctor)
        {
            eng->decl_ctor_prio = prio;
            eng->decl_link_attrs |= BUSTER_WF_LINK_CTOR;
        }
        else
        {
            eng->decl_dtor_prio = prio;
            eng->decl_link_attrs |= BUSTER_WF_LINK_DTOR;
        }
    }
    else if (kind == WF_ATTR_VISIBILITY)
    {
        const uint32_t vid = wf_attr_str_arg_cold(eng, args, args_end);
        const uint8_t* const vs = vid != 0u ? wf_ident_ptr(eng, vid) : NULL;
        const uint32_t vl = vid != 0u ? eng->ident_str_len[vid] : 0u;
        uint8_t vis = 0u;
        if (vs != NULL && (wf_attr_is(vs, vl, "hidden") || wf_attr_is(vs, vl, "internal")))
        {
            vis = STV_HIDDEN;
        }
        else if (vs != NULL && wf_attr_is(vs, vl, "protected"))
        {
            vis = STV_PROTECTED;
        }
        else if (vs != NULL && wf_attr_is(vs, vl, "default"))
        {
            vis = BUSTER_WF_ATTR_VIS_DEFAULT;
        }
        else
        {
            wf_fail_cold(eng, "visibility attribute takes \"default\", \"hidden\", \"internal\" or \"protected\"");
        }
        eng->decl_attr_vis = vis;
        eng->decl_link_attrs |= BUSTER_WF_LINK_VIS;
    }
    else if (kind == WF_ATTR_SECTION)
    {
        const uint32_t sid = wf_attr_str_arg_cold(eng, args, args_end);
        if (sid == 0u)
        {
            wf_fail_cold(eng, "section attribute takes a section name");
        }
        eng->decl_section_id = sid;
        eng->decl_link_attrs |= BUSTER_WF_LINK_SECTION;
    }
    else if (kind == WF_ATTR_CLEANUP)
    {
        if (args + 1u == args_end && kinds[args] == WF_TOK_IDENT)
        {
            eng->decl_cleanup_fn = datas[args];
        }
        else
        {
            wf_fail_cold(eng, "cleanup attribute takes a function name");
        }
    }
    else if (kind == WF_ATTR_IFUNC)
    {
        const uint32_t rid = wf_attr_str_arg_cold(eng, args, args_end);
        if (rid == 0u)
        {
            wf_fail_cold(eng, "ifunc attribute takes a resolver name");
        }
        eng->decl_ifunc_id = rid;
        eng->decl_link_attrs |= BUSTER_WF_LINK_IFUNC;
    }
    else if (kind == WF_ATTR_MODE)
    {
        uint8_t msz = 0u;
        if (args + 1u == args_end && kinds[args] == WF_TOK_IDENT)
        {
            const uint32_t mid = datas[args];
            const uint8_t* ms = wf_ident_ptr(eng, mid);
            uint32_t ml = eng->ident_str_len[mid];
            if (ml > 4u && ms[0] == '_' && ms[1] == '_' && ms[ml - 1u] == '_' && ms[ml - 2u] == '_')
            {
                ms += 2u;
                ml -= 4u;
            }
            msz = wf_attr_int_mode_bytes_cold(ms, ml);
        }
        if (msz == 0u)
        {
            wf_fail_cold(eng, "mode attribute is supported only for the integer modes QI, HI, SI, DI, TI, byte, word, pointer and unwind_word");
        }
        eng->decl_attr_mode = msz;
    }
    else if (kind == WF_ATTR_TRANSPARENT_UNION)
    {
        eng->decl_is_transparent = true;
    }
    else if (kind == WF_ATTR_TARGET)
    {
        // Clang takes the first valid target(...) attribute on a declaration and ignores any later one.
        if (has_args && (eng->decl_link_attrs & BUSTER_WF_LINK_TARGET) == 0u)
        {
            uint8_t bits = 0u;
            uint16_t tidx = 0u;
            if (wf_attr_target_spec_cold(eng, args, args_end, &bits, &tidx))
            {
                eng->decl_target_bits = bits;
                eng->decl_target_idx = tidx;
                eng->decl_link_attrs |= BUSTER_WF_LINK_TARGET;
            }
        }
    }
    else if (kind == WF_ATTR_OVERLOADABLE)
    {
        if (has_args)
        {
            wf_fail_cold(eng, "'overloadable' attribute takes no arguments");
        }
        else
        {
            eng->decl_link_attrs |= BUSTER_WF_LINK_OVERLOADABLE;
        }
    }
    else if (kind == WF_ATTR_UNAVAILABLE)
    {
        if (has_args && wf_attr_str_arg_cold(eng, args, args_end) == 0u)
        {
            wf_fail_cold(eng, "'unavailable' attribute requires a string");
        }
        else
        {
            eng->decl_link_attrs |= BUSTER_WF_LINK_UNAVAILABLE;
        }
    }
#if BUSTER_WF_OPT
    else if (kind == WF_ATTR_SIDE_EFFECT_FREE)
    {
        eng->decl_link_attrs |= BUSTER_WF_LINK_SIDE_EFFECT_FREE;
    }
    else if (kind == WF_ATTR_COLD)
    {
        eng->decl_link_attrs |= BUSTER_WF_LINK_COLD;
    }
    else if (kind == WF_ATTR_NOINLINE)
    {
        eng->decl_link_attrs |= BUSTER_WF_LINK_NOINLINE;
    }
    else if (kind == WF_ATTR_RETURNS_TWICE)
    {
        eng->decl_link_attrs |= BUSTER_WF_LINK_RETURNS_TWICE;
    }
#endif
    // regparm, stdcall, fastcall and thiscall do nothing on x86-64, as clang has them.
    else if (kind == WF_ATTR_MS_ABI || kind == WF_ATTR_VECTORCALL || kind == WF_ATTR_NAKED ||
             kind == WF_ATTR_WEAKREF ||
             kind == WF_ATTR_INTERRUPT || kind == WF_ATTR_MS_STRUCT ||
             kind == WF_ATTR_TARGET_CLONES || kind == WF_ATTR_NO_CALLER_SAVED_REGISTERS ||
             kind == WF_ATTR_PRESERVE_MOST || kind == WF_ATTR_PRESERVE_ALL ||
             kind == WF_ATTR_PRESERVE_NONE || kind == WF_ATTR_EXT_VECTOR_TYPE ||
             kind == WF_ATTR_ADDRESS_SPACE)
    {
        const bool was_failed = eng->failed;
        wf_attr_refuse_cold(eng, name, len, " attribute is not supported");
        eng->fail_limit = eng->fail_limit || (eng->failed && !was_failed);
    }
}

// The one of the sizes a and b that isn't 0, which two vector_size attributes of one type asked for: a vector's lanes are never vectors.
BUSTER_WF_COLD_END
static uint32_t wf_vector_size_join_cold(WfEngine* eng, uint32_t a, uint32_t b)
{
    if (a != 0u && b != 0u)
    {
        wf_fail_cold(eng, "the vector_size attribute applied to a vector");
    }
    return a != 0u ? a : b;
}

// The bytes that a vector_size attribute with the arguments [args, args_end) asks for, or 0 with the unit failed. BEFORE is what an
// earlier one in the same list asked for.
BUSTER_WF_COLD_END
static uint32_t wf_attr_vector_size_cold(WfEngine* eng, uint32_t args, uint32_t args_end, uint32_t before)
{
    uint32_t next = args;
    const WfConst asked = args < args_end ? wf_const_int_cold(eng, args, args_end, WF_CONTEXT_VECTOR_SIZE, &next) : wf_const_unknown(wf_type_of_word(wf_ty_void()), WF_REASON_NONE);
    const bool constant = wf_const_is_integer(&asked) && next == args_end;
    const char* const wrong = args == args_end     ? "the vector_size attribute takes one argument, the vector's size in bytes"
                              : !constant          ? "the vector_size attribute's argument is not an integer constant"
                              : asked.integer <= 0 ? "the size of a vector is not positive"
                                                   : NULL;
    const bool large = wrong == NULL && asked.integer > (__int128)BUSTER_WF_MAX_VECTOR;
    if (wrong != NULL)
    {
        wf_fail_cold(eng, wrong);
    }
    else if (large)
    {
        wf_fail_limit_cold(eng, "a vector of more than 4096 bytes is not supported");
    }
    return wf_vector_size_join_cold(eng, before, wrong == NULL && !large ? (uint32_t)asked.integer : 0u);
}

// The same for wf_read_attr_cold: OUT gets the size, unless its caller takes none.
BUSTER_WF_COLD_END
static void wf_take_vector_size_cold(WfEngine* eng, uint32_t args, uint32_t args_end, WfAttrOut* out)
{
    if (out == NULL || out->vector == BUSTER_WF_NO_VECTOR)
    {
        wf_fail_limit_cold(eng, "the vector_size attribute is not supported here");
    }
    else
    {
        out->vector = wf_attr_vector_size_cold(eng, args, args_end, out->vector);
    }
}

// The vector of BYTES bytes whose lanes are T, or T with the unit failed (#5573). A lane is an integer other than _Bool or a real floating
// value; an enumerated type is its integer type, as gcc has it. The number of lanes is a power of two, which gcc asks for too. clang
// takes any number of them and rounds the size up.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfType wf_type_vector_cold(WfEngine* eng, WfType t, uint32_t bytes)
{
    const bool lane = (wf_type_is_int(t) || wf_type_is_real(t)) && !wf_ty_is_bool(t.word) && !wf_ty_is_atomic(t.word);
    const uint32_t size = lane ? wf_type_byte_size(eng, t.word) : bytes;
    WfType result = t;
    const char* const no_lane = "the vector_size attribute applies only to an integer type other than _Bool and to a real floating type";
    if (!lane && wf_ty_is_atomic(t.word))
    {
        wf_fail_limit_cold(eng, no_lane); // clang has vectors of _Atomic lanes
    }
    else if (!lane)
    {
        wf_fail_cold(eng, no_lane);
    }
    else if (bytes % size != 0u)
    {
        wf_fail_cold(eng, "the size of a vector is not a multiple of its elements' size");
    }
    else if (((bytes / size) & (bytes / size - 1u)) != 0u)
    {
        wf_fail_limit_cold(eng, "a vector whose number of elements is not a power of 2 is not supported");
    }
    else
    {
        result = wf_type_make(wf_make_vector_type_cold(eng, t.word, bytes, 0u), wf_type_lane_code(eng, t));
    }
    return result;
}

// Reads the attributes and `_Alignas` specifiers at *pos_io. OUT, which may be NULL, gets the largest alignment that they ask for and the bytes
// of a vector_size. That one makes another type of what is declared, so only who reads a type takes it: without OUT, or with
// BUSTER_WF_NO_VECTOR in it, it is refused. The headers' attributes come here, so all that is rare stays behind that one pointer.
BUSTER_WF_COLD_OZ
static void wf_read_attr_ex_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfAttrOut* out, bool allow_alignas)
{
    uint32_t* const out_align = out != NULL ? &out->align : NULL;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io;
#if BUSTER_WF_ENABLE_TRACE
    const uint32_t skip_s = p;
#endif
    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
            continue;
        }
        if (k == WF_TOK_KW_ATTRIBUTE || (allow_alignas && k == WF_TOK_KW_ALIGNAS))
        {
            if (k == WF_TOK_KW_ALIGNAS)
            {
                eng->decl_has_alignas = true;
            }
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint8_t pd = pdepths[p];
                const uint32_t inner_s = p + 1u;
                p = wf_find_rparen_depth(tile->kind, pdepths, inner_s, limit, pd);
                if (k == WF_TOK_KW_ATTRIBUTE && inner_s < p && kinds[inner_s] == WF_TOK_LPAREN)
                {
                    // `__attribute__((item, item(args), ...))`: one pass over the inner list, as cheap a token as
                    // before #5572. An identifier wf_attr_kind knows, at the list's own paren depth, names an item;
                    // only it looks for the end of its arguments.
                    const uint32_t* const datas = tile->data;
                    const uint8_t item_pd = pdepths[inner_s + 1u];
                    for (uint32_t q = inner_s + 1u; q < p; q += 1u)
                    {
                        if (kinds[q] == WF_TOK_IDENT)
                        {
                            const uint32_t aid = datas[q];
                            const uint8_t* name = wf_ident_ptr(eng, aid);
                            uint32_t len = eng->ident_str_len[aid];
                            const uint32_t kind = wf_attr_kind(name, len);
                            if (BUSTER_UNLIKELY(kind != WF_ATTR_NONE && pdepths[q] == item_pd))
                            {
                                if (name[0] == '_')
                                {
                                    name += 2u;
                                    len -= 4u;
                                }
                                uint32_t args = q + 1u;
                                uint32_t args_end = q + 1u;
                                if (kinds[q + 1u] == WF_TOK_LPAREN)
                                {
                                    args = q + 2u;
                                    args_end = wf_find_rparen_depth(tile->kind, pdepths, args, p, pdepths[q + 1u]);
                                }
                                if (kind == WF_ATTR_VECTOR_SIZE)
                                {
                                    wf_take_vector_size_cold(eng, args, args_end, out);
                                }
                                else
                                {
                                    wf_apply_attr_item_cold(eng, kind, name, len, args, args_end, out_align);
                                }
                            }
                        }
#if BUSTER_WF_OPT
                        else if (kinds[q] == WF_TOK_KW_CONST && pdepths[q] == item_pd)
                        {
                            eng->decl_link_attrs |= BUSTER_WF_LINK_SIDE_EFFECT_FREE;
                        }
#endif
                    }
                }
                if (k == WF_TOK_KW_ALIGNAS)
                {
                    if (inner_s >= p)
                    {
                        wf_expect(eng, false, p);
                    }
                    else
                    {
                        // `_Alignas(type)` asks for the type's alignment, an aligned typedef's included; `_Alignas(N)`
                        // for N, where 0 asks for nothing (C17 6.7.5).
                        uint32_t ap = inner_s;
                        WfType named;
                        uint32_t want = 0u;
                        if (wf_read_type_name_cold(eng, &ap, p, wf_walk_type(), &named))
                        {
                            wf_expect(eng, ap == p, ap);
                            if (BUSTER_UNLIKELY(named.word == wf_ty_void() || wf_ty_is_fn_type(named.word) || !wf_type_complete(eng, named)) &&
                                wf_checks_on(eng))
                            {
                                wf_fail_cold(eng, "_Alignas of an incomplete or function type");
                            }
                            want = wf_type_alignment(eng, named);
                        }
                        else
                        {
                            want = wf_req_align_expr_cold(eng, inner_s, p, &ap);
                        }
                        if (want > eng->decl_alignas)
                        {
                            eng->decl_alignas = want;
                        }
                        if (want > eng->decl_req_align)
                        {
                            eng->decl_req_align = want;
                        }
                        if (out_align != NULL && want > *out_align)
                        {
                            *out_align = want;
                        }
                    }
                }
                if (p < limit && kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
            }
            else if (k == WF_TOK_KW_ALIGNAS)
            {
                wf_expect(eng, false, p);
            }
            continue;
        }
        break;
    }
#if BUSTER_WF_ENABLE_TRACE
    wf_census_skip(eng, WF_CSKIP_ATTR_TOK, p - skip_s);
#endif
    *pos_io = p;
}

BUSTER_WF_COLD_OZ
static void wf_read_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfAttrOut* out)
{
    wf_read_attr_ex_cold(eng, pos_io, limit, out, false);
}

BUSTER_WF_COLD_OZ
static void wf_read_spec_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfAttrOut* out)
{
    wf_read_attr_ex_cold(eng, pos_io, limit, out, true);
}

// Reads the attributes at *pos_io, which stand behind the type T or the declarator that made it, and returns what they make of T.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfType wf_read_type_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfType t)
{
    WfAttrOut out = { 0 };
    wf_read_attr_cold(eng, pos_io, limit, &out);
    return BUSTER_UNLIKELY(out.vector != 0u) ? wf_type_vector_cold(eng, t, out.vector) : t;
}

// Where the pool has the LEN bytes at NAME from here on, as the name of a symbol, or 0 with the unit failed.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_pool_label_cold(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    uint32_t result = 0u;
    if (BUSTER_UNLIKELY(eng->pipe_active))
    {
        // With room for the zero before it: the byte below may be the other pool's last one, which the front end's thread writes.
        if (BUSTER_LIKELY(eng->asm_str_top >= eng->str_pool_cap + len + 2u))
        {
            result = eng->asm_str_top - (len + 1u);
            eng->asm_str_top = result;
        }
    }
    else
    {
        if (BUSTER_UNLIKELY(eng->str_pool_used + len + 1u > eng->str_pool_cap))
        {
            (void)wf_grow_str_pool_cold(eng, eng->str_pool_used + len + 1u);
        }
        if (BUSTER_LIKELY(eng->str_pool_used + len + 1u <= eng->str_pool_cap))
        {
            result = eng->str_pool_used;
            eng->str_pool_used = result + len + 1u;
        }
    }
    if (result != 0u)
    {
        // The zero before it ends the string there. Where the pool grows down there is none yet, but maybe a rest of the unit before, which
        // must not make this one a builtin's (wf_sym_is_builtin_use_cold).
        eng->str_pool[result - 1u] = 0;
        memcpy(eng->str_pool + result, name, len);
        eng->str_pool[result + len] = 0;
        eng->has_asm_renames = true;
    }
    else
    {
        wf_fail_cold(eng, "string pool capacity exceeded");
    }
    return result;
}

// Reads an asm label, whose keyword is at *POS_IO, and moves past it. Returns where the pool has its name, 0 for none.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_read_asm_label_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io;
    uint32_t result = 0u;
#if BUSTER_WF_ENABLE_TRACE
    const uint32_t skip_s = p;
#endif
    if (!(p >= limit || kinds[p] != WF_TOK_KW_ASM))
    {
        p += 1u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            const uint8_t pd = pdepths[p];
            p += 1u;
            const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, p, limit, pd);
            if (end_p >= limit || kinds[end_p] != WF_TOK_RPAREN)
            {
                wf_fail_cold(eng, "unclosed '(' in 'asm'");
            }
            else
            {
                uint8_t abuf[1024];
                uint32_t total = 0u;
                bool has_str = false;
                bool bad = false;
                while (p < end_p && !bad)
                {
                    if (kinds[p] == WF_TOK_STR)
                    {
                        has_str = true;
                        const uint32_t d = datas[p];
                        if (BUSTER_UNLIKELY(wf_str_lit_prefix(eng, d) != 0u))
                        {
                            wf_fail_cold(eng, "cannot use wide or unicode string literal in 'asm'");
                            bad = true;
                        }
                        else
                        {
                            const uint32_t rl = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
                            const uint32_t slen = rl >= 2u ? rl - 2u : 0u;
                            if (BUSTER_LIKELY(total + slen + 2u <= sizeof(abuf)))
                            {
                                total += wf_unescape_str_cold(eng, eng->src + d + 1u, slen, abuf + total);
                            }
                            else
                            {
                                wf_fail_cold(eng, "asm rename string capacity exceeded");
                                bad = true;
                            }
                        }
                    }
                    else
                    {
                        wf_fail_cold(eng, "expected string literal in 'asm'");
                        bad = true;
                    }
                    p += 1u;
                }
                if (!bad)
                {
                    if (!has_str)
                    {
                        wf_fail_cold(eng, "expected string literal in 'asm'");
                    }
                    else if (total == 0u || abuf[0] == 0u)
                    {
                        wf_fail_cold(eng, "cannot use an empty string literal in 'asm'");
                    }
                    else if (memchr(abuf, 0, total) != NULL)
                    {
                        wf_fail_cold(eng, "asm label cannot contain a NUL character");
                    }
                    else
                    {
                        result = wf_pool_label_cold(eng, abuf, total);
                    }
                }
            }
            p = end_p < limit ? end_p + 1u : limit;
        }
        else
        {
            wf_fail_cold(eng, "expected '(' after 'asm'");
        }
        *pos_io = p;
    }
#if BUSTER_WF_ENABLE_TRACE
    wf_census_skip(eng, WF_CSKIP_ASM_TOK, p - skip_s);
#endif
    return result;
}

// Whether IDENT_ID already has a completed definition in this unit (as opposed to a tentative object definition,
// which still accepts a later asm label in Clang and GCC) (#6659).
BUSTER_WF_PRESERVE_COLD
static bool wf_ident_has_def_cold(const WfEngine* eng, uint32_t ident_id)
{
    const uint32_t si = eng->ident_sym_idx[ident_id];
    bool defined = false;
    if (si != 0u)
    {
        const uint16_t sh = eng->syms[si].shndx;
        defined = sh == BUSTER_WF_SH_TEXT || sh == BUSTER_WF_SH_DATA || sh == BUSTER_WF_SH_RODATA ||
                  sh == BUSTER_WF_SH_TDATA || (sh != SHN_UNDEF && (eng->syms[si].type & BUSTER_WF_SYM_HAS_VALUE) != 0u);
    }
    for (uint32_t ai = 0u; !defined && ai < eng->sym_alias_count; ai += 1u)
    {
        defined = eng->sym_aliases[ai].alias_id == ident_id;
    }
    defined = defined || wf_find_word(eng->inl_names, eng->inl_def_count, ident_id) != eng->inl_def_count;
#if BUSTER_WF_OPT
    if (!defined && eng->opt != NULL)
    {
        const WfOptUnitStore* const s = &eng->opt->store;
        for (uint32_t fi = 0u; !defined && fi < s->fn_count; fi += 1u)
        {
            defined = s->fns[fi].name_id == ident_id;
        }
    }
#endif
    return defined;
}

// Reads the asm label of the function or object IDENT_ID, which has linkage: every declaration of it has the label's name.
BUSTER_WF_PRESERVE_COLD
static void wf_parse_asm_rename_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t ident_id)
{
    const uint32_t label = wf_read_asm_label_cold(eng, pos_io, limit);
    if (label != 0u && ident_id != 0u && ident_id < BUSTER_WF_MAX_IDENTS)
    {
        const uint32_t prev = eng->ident_asm_off[ident_id];
        if (prev != 0u)
        {
            if (strcmp((const char*)eng->str_pool + prev, (const char*)eng->str_pool + label) != 0)
            {
                wf_fail_ident_cold(eng, ident_id, " has a conflicting asm label");
            }
        }
        else if (!wf_ident_has_def_cold(eng, ident_id))
        {
            wf_set_asm_off(eng, ident_id, label);
            const uint32_t si = eng->ident_sym_idx[ident_id];
            if (si != 0u)
            {
                eng->syms[si].name_off = label;
            }
        }
    }
}

// A register variable's assembler name belongs to its declaration (#5903), so the register is in the undo entry of its
// binding, which leaves scope with it. This notes the register LABEL names in the last entry, that of the local just bound.
BUSTER_WF_PRESERVE_COLD
static void wf_note_local_asm_reg_cold(WfEngine* eng, uint32_t label)
{
    const char* const name = (const char*)(eng->str_pool + label);
    uint32_t reg = BUSTER_WF_ASM_REG_OTHER;
    if (strcmp(name, "r10") == 0)
    {
        reg = WF_REG_R10;
    }
    else if (strcmp(name, "r8") == 0)
    {
        reg = WF_REG_R8;
    }
    else if (strcmp(name, "r9") == 0)
    {
        reg = WF_REG_R9;
    }
    if (!eng->failed)
    {
        eng->undo[eng->undo_count - 1u].prev_next_callee |= (uint16_t)(reg << BUSTER_WF_UNDO_ASM_REG_SHIFT);
    }
}

// The register that the assembler name of the local ID in scope gives it: R8, R9 or R10, BUSTER_WF_ASM_REG_OTHER for any
// other name, 0 for a local without one and for everything that is no local.
BUSTER_WF_PRESERVE_COLD
static uint8_t wf_local_asm_reg_cold(const WfEngine* eng, uint32_t id)
{
    uint32_t u = wf_bind_is_fast(eng->binds[id]) ? eng->undo_count : 0u;
    uint8_t result = 0u;
    bool found = false;
    while (!found && u > 0u)
    {
        u -= 1u;
        found = eng->undo[u].ident_id == id;
        result = found ? (uint8_t)(eng->undo[u].prev_next_callee >> BUSTER_WF_UNDO_ASM_REG_SHIFT) : 0u;
    }
    return result;
}

// Arrays of variable length and the types derived from them (#5560). Such an array type has its size in bytes in a frame
// slot (wf_count_varies), computed where the program reaches the declarator: whoever lowers one reads it with
// wf_walk_sizes. Everything else that reads a declarator, to find a type or a constant, gives a type of unknown size, which
// is refused where its size is needed.

// Whether T is an array type of variable size.
static inline bool wf_ty_is_vla(const WfEngine* eng, uint32_t t)
{
    const uint32_t id = (t & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_arr_id(t) : 0u;
    return id != 0u && id <= eng->arr_count && wf_count_varies(eng->arr_info[id].elem_count);
}

// Whether T is derived from an array type of variable size, a function's result included (C17 6.7.6p3); with UNKNOWN, from one
// whose size no code has computed.
BUSTER_WF_COLD
static bool wf_ty_varies_cold(const WfEngine* eng, uint32_t t, bool unknown)
{
    bool result = false;
    bool more = true;
    while (more && !result)
    {
        // Unwrap arbitrary nesting of deep-pointer (>7 levels) and _Atomic pointer stand-in structs (#7013).
        uint32_t prev_sid = eng->struct_count + 1u;
        bool unwrapping = BUSTER_UNLIKELY(eng->stand_in_count != 0u);
        while (unwrapping)
        {
            const uint32_t last = (t & ~BUSTER_WF_TY_PTR_MASK) | (UINT32_C(1) << BUSTER_WF_TY_PTR_SHIFT);
            const uint32_t probe = (t & BUSTER_WF_TY_PTR_MASK) != 0u && wf_ty_is_atomic_pointer(last) ? last : t;
            const uint32_t sid = (probe & BUSTER_WF_TY_STRUCT) != 0u ? ((probe & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : 0u;
            if (sid != 0u && sid < prev_sid && (eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_IS_POINTER) != 0u)
            {
                prev_sid = sid;
                t = eng->structs[sid].vec_elem_ty;
            }
            else
            {
                unwrapping = false;
            }
        }
        const bool is_array = (t & BUSTER_WF_TY_STRUCT) == 0u && (t & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_COMPLEX_ARR)) != 0u;
        const uint32_t id = is_array || wf_ty_is_fnptr(t) || wf_ty_is_fn_type(t) ? (t & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
        more = id != 0u && id <= eng->arr_count;
        if (more)
        {
            const uint32_t count = eng->arr_info[id].elem_count;
            result = count != BUSTER_WF_FN_TYPE_MARK && (unknown ? count == BUSTER_WF_VLA_UNKNOWN : wf_count_varies(count));
            t = eng->arr_info[id].elem_type;
        }
    }
    return result;
}

// The frame slot with the size of the array type T, or 0 if T's size is a constant. A size that isn't known here fails.
BUSTER_WF_COLD
static int32_t wf_vla_size_slot_cold(WfEngine* eng, uint32_t t)
{
    int32_t result = 0;
    if (wf_ty_is_vla(eng, t))
    {
        result = wf_count_slot(eng->arr_info[wf_ty_arr_id(t)].elem_count);
        if (result == 0)
        {
            wf_fail_cold(eng, "the size of this variably modified type is not supported here");
        }
    }
    return result;
}

// The same for what the pointer or array type T steps over.
BUSTER_WF_COLD
static int32_t wf_vla_step_slot_cold(WfEngine* eng, uint32_t t)
{
    int32_t result = 0;
    if ((t & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        const uint32_t over = wf_ty_deref_ext(eng, t);
        wf_check_complete_cold(eng, over, BUSTER_WF_INCOMPLETE_STEP);
        result = wf_vla_size_slot_cold(eng, over);
    }
    return result;
}

// imul reg, [rbp + slot]
BUSTER_WF_COLD
static void wf_emit_imul_slot_cold(WfEngine* eng, uint8_t reg, int32_t slot)
{
    uint8_t code[8] = { (uint8_t)(0x48u | ((reg >> 3) << 2)), 0x0Fu, 0xAFu, (uint8_t)(0x85u | ((reg & 7u) << 3)) };
    memcpy(code + 4u, &slot, 4u);
    wf_emit_raw_cold(eng, code, 8u);
}

// `++`, `--` on a pointer or an array's element that steps over arrays of variable length.
BUSTER_WF_COLD
static WfVal wf_emit_vla_incdec_cold(WfEngine* eng, WfVal lhs, bool is_inc, bool is_post, uint8_t dst)
{
    const uint32_t ty = wf_val_type(lhs);
    const int32_t slot = wf_vla_step_slot_cold(eng, ty);
    uint8_t reg = dst;
    if (wf_ty_is_atomic(ty))
    {
        wf_fail_cold(eng, "an atomic pointer to an array of variable length is not supported");
    }
    if (wf_val_is_lval(lhs))
    {
        // The object steps in memory, and its address is not read again after its value, which may take its register.
        const uint8_t base = wf_val_is_stack(lhs) ? WF_REG_RBP : wf_val_reg(lhs);
        const int32_t disp = wf_val_disp(lhs);
        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, slot);
        if (!is_inc)
        {
            wf_em_rr(eng, WF_MOP_NEG_R | (3u << 6), WF_REG_R11, 0u);
        }
        const bool sib = (base & 7u) == 4u;
        uint8_t code[8] = { (uint8_t)(0x4Cu | (base >> 3)), 0x01u, (uint8_t)(0x98u | (base & 7u)), 0x24u }; // add [base + disp], r11
        memcpy(code + (sib ? 4u : 3u), &disp, 4u);
        wf_emit_raw_cold(eng, code, sib ? 8u : 7u);
        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), dst, base, disp);
        if (is_post)
        {
            wf_em_rr(eng, WF_MOP_SUB_RR | (3u << 6), dst, WF_REG_R11);
        }
    }
    else
    {
        const uint8_t home = wf_val_reg(lhs);
        reg = is_post ? (dst != home ? dst : (uint8_t)WF_REG_R11) : home;
        if (is_post)
        {
            wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), reg, home);
        }
        wf_em_d(eng, (is_inc ? WF_MOP_ADD_MEM : WF_MOP_SUB_MEM) | (3u << 6), home, WF_REG_RBP, slot);
    }
    return wf_val_pack(reg, 0u, ty, 0);
}

// Whether evaluating [s, e) may change an object: an assignment, a step, a call or a statement expression.
BUSTER_WF_COLD
static bool wf_tokens_have_effect_cold(const uint8_t* kinds, uint32_t s, uint32_t e)
{
    bool result = false;
    for (uint32_t p = s; p < e && !result; p += 1u)
    {
        const uint8_t k = kinds[p];
        const uint8_t before = p > s ? kinds[p - 1u] : (uint8_t)WF_TOK_EOF;
        result = k == WF_TOK_INC || k == WF_TOK_DEC || (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) ||
                 (k == WF_TOK_LPAREN && (before == WF_TOK_IDENT || before == WF_TOK_RPAREN || before == WF_TOK_RBRACKET ||
                                         (before >= WF_TOK_KW_BUILTIN_VA_START && before <= WF_TOK_KW_LAST))) ||
                 (k == WF_TOK_LBRACE && before == WF_TOK_LPAREN);
    }
    return result;
}

// Whether the program has something to compute in the type name or operand [s, e), whose type T was read for the type alone: a
// size without a slot, or an operand of `__typeof__` that changes an object.
BUSTER_WF_COLD
static bool wf_type_runs_cold(const WfEngine* eng, uint32_t s, uint32_t e, uint32_t t)
{
    return wf_ty_varies_cold(eng, t, true) || (wf_ty_varies_cold(eng, t, false) && wf_tokens_have_effect_cold(eng->tile->kind, s, e));
}

// The number of elements that the array size [s, e), which is not a constant, has: as a count, whose slot the code emitted
// here fills if the walk computes sizes.
BUSTER_WF_COLD
static uint32_t wf_vla_count_cold(WfEngine* eng, uint32_t s, uint32_t e, WfWalk walk)
{
    uint32_t result = BUSTER_WF_VLA_UNKNOWN;
    if (walk.mode == WF_WALK_SIZES)
    {
        // The expression may hold declarations of its own, in a statement expression.
        const uint32_t saved_req = eng->decl_req_align;
        const uint32_t saved_alignas = eng->decl_alignas;
        const bool saved_has_alignas = eng->decl_has_alignas;
        const uint32_t saved_cleanup = eng->decl_cleanup_fn;
        const uint16_t saved_link = eng->decl_link_attrs;
        const uint8_t saved_target = eng->decl_target_bits;
        const uint16_t saved_target_idx = eng->decl_target_idx;
        const uint32_t saved_mode = eng->decl_attr_mode;
        const bool saved_tls = eng->decl_is_tls;
        WfVal v = wf_lower_expr_slice_ex(eng, s, e, WF_REG_RAX, walk.live);
        const uint32_t ty = wf_val_type(v);
        if ((ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) != 0u || wf_ty_is_float(ty) ||
            wf_ty_is_ldouble(ty))
        {
            wf_fail_cold(eng, "the size of an array is not an integer");
        }
        else
        {
            v = wf_emit_cast_cold(eng, v, wf_ty_scalar(3u, false), WF_REG_RAX);
            wf_emit_load_lval(eng, v, WF_REG_RAX);
            const int32_t slot = wf_frame_sub(eng, 8u);
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, slot);
            result = wf_count_of_slot(slot);
        }
        eng->decl_req_align = saved_req;
        eng->decl_alignas = saved_alignas;
        eng->decl_has_alignas = saved_has_alignas;
        eng->decl_cleanup_fn = saved_cleanup;
        eng->decl_link_attrs = saved_link;
        eng->decl_target_bits = saved_target;
        eng->decl_target_idx = saved_target_idx;
        eng->decl_attr_mode = saved_mode;
        eng->decl_is_tls = saved_tls;
    }
    return result;
}

// The count of the array type with elements of type elem_ty and elem_count of them, one of the two of variable size: its
// slot has the array's bytes.
BUSTER_WF_COLD
static uint32_t wf_vla_total_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_count, uint32_t elem_size, WfWalk walk)
{
    const bool elem_varies = wf_ty_is_vla(eng, elem_ty);
    const int32_t count_slot = wf_count_varies(elem_count) ? wf_count_slot(elem_count) : 0;
    const int32_t elem_slot = elem_varies ? wf_count_slot(eng->arr_info[wf_ty_arr_id(elem_ty)].elem_count) : 0;
    const bool known = walk.mode == WF_WALK_SIZES && (count_slot != 0 || !wf_count_varies(elem_count)) && (elem_slot != 0 || !elem_varies);
    uint32_t result = BUSTER_WF_VLA_UNKNOWN;
    if (known && !elem_varies && elem_size == 1u)
    {
        result = elem_count;
    }
    else if (known)
    {
        if (count_slot != 0)
        {
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, count_slot);
        }
        else
        {
            wf_em_d(eng, WF_MOP_MOV_RI32 | (3u << 6), WF_REG_R11, 0u, (int32_t)elem_count);
        }
        if (elem_varies)
        {
            wf_emit_imul_slot_cold(eng, WF_REG_R11, elem_slot);
        }
        else
        {
            wf_em_d(eng, WF_MOP_IMUL_RI | (3u << 6), WF_REG_R11, WF_REG_R11, (int32_t)elem_size);
        }
        const int32_t slot = wf_frame_sub(eng, 8u);
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, slot);
        result = wf_count_of_slot(slot);
    }
    return result;
}

// Whether arr_info has room for one more type of an array or a function. Its number has 11 bits.
static inline bool wf_array_has_room(WfEngine* eng)
{
    return BUSTER_LIKELY(eng->arr_count + 1u < 2047u) &&
           (BUSTER_LIKELY(eng->arr_count + 1u < eng->arr_cap) || wf_grow_cold(eng, WF_TABLE_ARRAY, eng->arr_count + 2u));
}

// The word of an array of elem_count elements of elem_sz bytes, `[0]` if NONE says so. An array of variable size has its count
// from wf_vla_total_cold: no code is made here.
BUSTER_WF_COLD_OZ
static uint32_t wf_array_word_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_sz, uint32_t elem_count, bool is_none)
{
    uint32_t result;
    const uint32_t none = is_none ? BUSTER_WF_ARRAY_NONE : 0u;
    const uint32_t total = wf_count_varies(elem_count) ? 0u : wf_checked_size(eng, (uint64_t)elem_sz * elem_count);
    // O(1) open-addressed hash table dedup (4096 slots, <=50% load, zero-touch on empty units).
    const uint32_t h = (elem_ty * 2654435761u) ^ (elem_count * 2246822519u) ^ (elem_sz * 3266489917u);
    uint32_t slot = (h ^ (h >> 12)) & 4095u;
    uint32_t aid = 0u;
    uint16_t* const ht = eng->arr_ht;
    for (;;)
    {
        const uint32_t cur = ht[slot];
        if (cur == 0u)
        {
            break;
        }
        if (eng->arr_info[cur].elem_type == elem_ty && eng->arr_info[cur].elem_count == elem_count &&
            eng->arr_info[cur].elem_stride == elem_sz && (eng->arr_ht_slots[cur] & BUSTER_WF_ARRAY_NONE) == none)
        {
            aid = cur;
            break;
        }
        slot = (slot + 1u) & 4095u;
    }
    if (aid == 0u)
    {
        if (BUSTER_LIKELY(wf_array_has_room(eng)))
        {
            aid = ++eng->arr_count;
            eng->arr_info[aid] = (WfArrayInfo){
                .total_bytes = total,
                .elem_stride = elem_sz,
                .elem_type = elem_ty,
                .elem_count = elem_count,
            };
            const uint32_t hf = BUSTER_UNLIKELY(eng->has_half_float_typedef) ? wf_ty_hf_kind(eng, elem_ty) : 0u;
            ht[slot] = (uint16_t)aid;
            eng->arr_ht_slots[aid] = (uint16_t)(slot | none | (hf << BUSTER_WF_ARRAY_HF_SHIFT));
        }
        else
        {
            wf_fail_cold(eng, "array type table capacity exceeded");
        }
    }
    const bool is_simple_scalar = (elem_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) == 0u;
    if (is_simple_scalar)
    {
        // Encode a one-dimensional array like a pointer to its element. An __int128 element takes FLOAT with size class
        // 0 (wf_ty_ptr_slow_cold's encoding), so dereferencing an element yields __int128, not a 64-bit scalar.
        const bool i128_elem = wf_ty_is_i128(elem_ty);
        const uint32_t plog = i128_elem ? 0u : (elem_ty & 3u);
        const bool bool_elem = wf_ty_is_bool(elem_ty);
        const uint32_t puns = (elem_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_TY_PUNSIGNED : 0u;
        const uint32_t pflt = i128_elem ? BUSTER_WF_TY_FLOAT : (elem_ty & BUSTER_WF_TY_FLOAT);
        result = 3u | (bool_elem ? 0u : BUSTER_WF_TY_UNSIGNED) | pflt | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_ARRAY |
                 ((aid & 0x7ffu) << BUSTER_WF_TY_ID_SHIFT) | (plog << BUSTER_WF_TY_PELEM_SHIFT) | puns;
    }
    else
    {
        // Multi-dim array, array of pointers, or array of structs -> tag BUSTER_WF_TY_COMPLEX_ARR so indexing uses arr_info!
        result = 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_ARRAY |
                 BUSTER_WF_TY_COMPLEX_ARR | ((aid & 0x7ffu) << BUSTER_WF_TY_ID_SHIFT);
    }
    return result;
}

// The word of the array that a declarator says, of elem_count elements: 0 if it doesn't say how many, BUSTER_WF_COUNT_NONE for
// `[0]`. Where its size is variable and the walk computes sizes, this makes the code for it.
BUSTER_WF_COLD_OZ
static uint32_t wf_make_array_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_count, WfWalk walk)
{
    wf_check_object_type_cold(eng, elem_ty, "an array of elements of incomplete type");
    if (BUSTER_UNLIKELY((elem_ty & BUSTER_WF_TY_ARRAY) != 0u) && !wf_type_array_is_counted(eng, wf_type_make(elem_ty, 0u)) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "an array of arrays of unknown size");
    }
    const uint32_t elem_sz = wf_type_byte_size(eng, elem_ty);
    const bool none = elem_count == BUSTER_WF_COUNT_NONE;
    elem_count = none ? 0u : elem_count;
    if (BUSTER_UNLIKELY(wf_count_varies(elem_count) || (elem_sz == 0u && wf_ty_is_vla(eng, elem_ty))))
    {
        // `[]` stays without a size, also with elements of variable size: it has none that code could compute.
        elem_count = elem_count != 0u || none ? wf_vla_total_cold(eng, elem_ty, elem_count, elem_sz, walk) : 0u;
    }
    return wf_array_word_cold(eng, elem_ty, elem_sz, elem_count, none);
}

// The same with the element's whole type.
static WfType wf_type_array_sized(WfEngine* eng, WfType element, uint32_t count, WfWalk walk)
{
    return wf_type_array_with(eng, element, wf_make_array_type_cold(eng, element.word, count, walk));
}

static WfType wf_type_array_of(WfEngine* eng, WfType element, uint32_t count)
{
    return wf_type_array_sized(eng, element, count, wf_walk_type());
}

static inline __attribute__((always_inline)) bool wf_ty_fnptr_desc_get(
    const WfEngine* eng, uint32_t t, uint32_t* out_ret)
{
    bool ok = false;
    const uint32_t id = wf_ty_fnptr_desc_id(t);
    if (id != 0u && id <= eng->arr_count && eng->arr_info[id].elem_count == BUSTER_WF_FN_TYPE_MARK)
    {
        *out_ret = eng->arr_info[id].elem_type;
        ok = true;
    }
    return ok;
}

// The word of what a pointer or array of type T points to, or the result of a function that it points to. A struct number in it may
// stand for another type, which wf_ty_fresh knows.
static inline __attribute__((always_inline)) uint32_t wf_ty_pointee_word(const WfEngine* eng, uint32_t t)
{
    uint32_t result;
    if (BUSTER_UNLIKELY((t & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(t) != 0u && wf_ty_arr_id(t) <= eng->arr_count))
    {
        result = eng->arr_info[wf_ty_arr_id(t)].elem_type;
    }
    else if (BUSTER_UNLIKELY((t & BUSTER_WF_TY_VOID) != 0u))
    {
        const uint32_t aid = wf_ty_arr_id(t);
        if (aid != 0u && (t & BUSTER_WF_TY_COMPLEX_ARR) != 0u && aid <= eng->arr_count)
        {
            if ((t & BUSTER_WF_TY_ARRAY) != 0u)
            {
                result = eng->arr_info[aid].elem_type;
            }
            else
            {
                // Pointer-to-array T (*p)[N]: dereferencing yields array T[N]!
                result = t | BUSTER_WF_TY_ARRAY;
            }
        }
        else if (wf_ty_is_fnptr(t))
        {
            if ((t & 3u) < 3u)
            {
                result = (t & ~3u) | ((t & 3u) + 1u);
            }
            else
            {
                uint32_t ret_ty = 0u;
                result = wf_ty_fnptr_desc_get(eng, t, &ret_ty) ? ret_ty : wf_ty_deref(t);
            }
        }
        else
        {
            result = wf_ty_deref(t);
        }
    }
    else
    {
        result = wf_ty_deref(t);
    }
    return result;
}

BUSTER_WF_WARM_OZ
static uint32_t wf_ty_deref_ext(const WfEngine* eng, uint32_t t)
{
    return wf_ty_fresh(eng, wf_ty_pointee_word(eng, t));
}

static inline uint32_t wf_ty_decay_array(const WfEngine* eng, uint32_t t)
{
    uint32_t result;
    if ((t & BUSTER_WF_TY_ARRAY) == 0u)
    {
        result = t;
    }
    else
    {
        const uint32_t aid = wf_ty_arr_id(t);
        if (aid != 0u && aid <= eng->arr_count)
        {
            const uint32_t et = eng->arr_info[aid].elem_type;
            if ((et & BUSTER_WF_TY_ARRAY) != 0u)
            {
                result = (et & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
            }
            else
            {
                result = wf_ty_pointer_to((WfEngine*)eng, et);
            }
        }
        else
        {
            result = t & ~BUSTER_WF_TY_ARRAY;
        }
    }
    return result;
}

// A parameter's declared type as C17 6.7.6.3p7-8 adjusts it: an array to a pointer to its element and a function type
// (a function typedef, #5598) to a pointer to the function.
static inline uint32_t wf_ty_adjust_param(const WfEngine* eng, uint32_t t)
{
    return wf_ty_is_fn_type(t) ? wf_ty_ptr(t, 0u) : wf_ty_decay_array(eng, t);
}

// The type that a declarator read by wf_parse_decl_item_cold gives a typedef or a type name: a function's for a function
// (#5598).
static WfType wf_decl_item_type(WfEngine* eng, const WfDeclItem* item, uint32_t limit)
{
    uint32_t ignored = item->fn_lparen;
    return item->is_function ? wf_parse_function_type_cold(eng, item->type, item->fn_lparen, limit, &ignored) : item->type;
}

// Reads the type name at *pos_io, up to end (C17 6.7.7): specifiers and an abstract declarator, `int (*(*)(int))[N]`. False if
// no type stands there, and *pos_io stays.
BUSTER_WF_TAIL_COLD
static bool wf_read_type_name_cold(WfEngine* eng, uint32_t* pos_io, uint32_t end, WfWalk walk, WfType* out)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t at = *pos_io;
    uint32_t p = at;
    // Read only for the type, it is a question that can be asked again (wf_type_asked). In a parameter list a size means something else.
    const bool asks = walk.mode == WF_WALK_TYPE && !walk.in_list && !walk.fixed;
    const WfTypeAnswer* const known = asks ? wf_type_asked(eng, at, BUSTER_WF_ASKS_NAME, end) : NULL;
    WfType type;
    bool result = true;
    if (BUSTER_UNLIKELY(known != NULL))
    {
        memcpy(&type, known->record, sizeof(type));
        p = known->next;
    }
    else
    {
        WfTypeQuestion question = { 0 };
        if (asks)
        {
            question = wf_type_question_begin(eng, at, BUSTER_WF_ASKS_NAME, end);
        }
        result = wf_read_specs(eng, &p, end, WF_SPEC_IN_TYPE_NAME, walk, &type) != 0u;
        if (result && p < end && kinds[p] != WF_TOK_RPAREN)
        {
            WfDeclItem item;
            p = wf_parse_decl_item_cold(eng, p, end, type, WF_DECL_MODE_TYPE_NAME, walk, &item);
            wf_expect(eng, item.ok, p);
            type = item.ok ? wf_decl_item_type(eng, &item, end) : type;
        }
        if (asks)
        {
            wf_type_question_end(eng, &question, result, p, &type, sizeof(type));
        }
    }
    if (result)
    {
        *out = type;
        *pos_io = p;
    }
    return result;
}

static inline bool wf_ret_struct_needs_full(WfEngine* eng, uint32_t ret_type)
{
    bool need = false;
    if ((ret_type & BUSTER_WF_TY_STRUCT) != 0u && (ret_type & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        const uint32_t cls = wf_sysv_struct_class(eng, ret_type);
        need = (cls != WF_SYSV_INT && cls != WF_SYSV_INT_INT);
    }
    return need;
}

BUSTER_WF_COLD_OZ
static uint32_t wf_register_fn_sig_cold(WfEngine* eng, const uint32_t* param_types, const uint32_t* param_words, uint32_t nparams, bool is_variadic,
                                        uint32_t ret_type, bool* out_needs_full)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(nparams > BUSTER_WF_MAX_PARAMS))
    {
        wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
        *out_needs_full = true;
        result = 0u;
    }
    else
    {
        bool full = is_variadic || wf_ty_is_float(ret_type) || wf_ty_is_bool(ret_type) ||
                    wf_ty_is_i128(ret_type) || wf_ty_is_ldouble(ret_type) ||
                    wf_ret_struct_needs_full(eng, ret_type) ||
                    (BUSTER_UNLIKELY(eng->has_half_float_typedef) && wf_ty_hf_kind(eng, ret_type) != 0u);
        if (!full)
        {
            for (uint32_t i = 0u; i < nparams; i += 1u)
            {
                const uint32_t pt = param_types[i];
                if (wf_ty_is_float(pt) || wf_ty_is_bool(pt) || wf_ty_is_i128(pt) || wf_ty_is_ldouble(pt) ||
                    ((pt & BUSTER_WF_TY_STRUCT) != 0u && (pt & BUSTER_WF_TY_PTR_MASK) == 0u) ||
                    (BUSTER_UNLIKELY(eng->has_half_float_typedef) && wf_ty_hf_kind(eng, pt) != 0u))
                {
                    full = true;
                    break;
                }
            }
            // The direct call converts a char or short argument in a register (#5557); one on the stack takes the
            // full path.
            for (uint32_t i = 6u; !full && i < nparams; i += 1u)
            {
                full = wf_ty_is_narrow_int(param_types[i]);
            }
        }
        *out_needs_full = full;
        if (!full && nparams == 0u)
        {
            result = 0u;
        }
        else
        {
            if (BUSTER_UNLIKELY(eng->fn_sig_count + 1u >= eng->fn_sig_cap))
            {
                (void)wf_grow_cold(eng, WF_TABLE_FN_SIG, eng->fn_sig_count + 1u);
            }
            if (BUSTER_UNLIKELY(eng->fn_sig_count + 1u >= eng->fn_sig_cap))
            {
                wf_fail_cold(eng, "function signature table capacity exceeded");
                result = 0u;
            }
            else
            {
                const uint32_t idx = ++eng->fn_sig_count;
                WfFnSig* const sig = &eng->fn_sigs[idx];
                wf_fn_sig_set_params_cold(eng, sig, param_words, nparams, is_variadic);
                result = idx;
            }
        }
    }
    return result;
}

// Function pointer type descriptors share the 11-bit array type table (arr_info[]) in cold per-unit state. A
// descriptor has elem_count == BUSTER_WF_FN_TYPE_MARK, elem_type = return type and elem_stride = WfFnSig index.
// Signatures are deduplicated by their parameter list so declarations and function symbols agree on one type word. One that
// is declared without a prototype, `int ()`, has BUSTER_WF_FN_NO_PROTOTYPE as its total_bytes, and no parameters.
static inline __attribute__((always_inline)) uint32_t wf_fnptr_sig_hash_begin(uint32_t ret_ty, uint32_t nparams, bool is_variadic, bool is_open)
{
    return ret_ty * UINT32_C(2654435761) ^ (((nparams & 0xffu) << 1) | (is_variadic ? 1u : 0u) | (is_open ? 0x200u : 0u)) * UINT32_C(2246822519);
}

static inline __attribute__((always_inline)) uint32_t wf_fnptr_sig_hash_add(uint32_t h, uint32_t pty)
{
    return (h ^ pty) * UINT32_C(16777619);
}

static inline __attribute__((always_inline)) uint32_t wf_fnptr_sig_slot(uint32_t h)
{
    h ^= h >> 13;
    return h & 4095u;
}

static bool wf_fn_sig_same(const WfEngine* eng, const WfFnSig* a, const WfFnSig* b)
{
    bool same = (a == b);
    if (!same && a != NULL && b != NULL)
    {
        same = a->nparams == b->nparams && wf_fn_sig_is_variadic(a) == wf_fn_sig_is_variadic(b);
        for (uint32_t i = 0u; same && i < a->nparams; i += 1u)
        {
            same = wf_fn_sig_param_word(eng, a, i) == wf_fn_sig_param_word(eng, b, i);
        }
    }
    return same;
}

static bool wf_fnptr_desc_match_sig(const WfEngine* eng, uint32_t aid, uint32_t ret_ty, const WfFnSig* sig)
{
    const WfArrayInfo* const ai = &eng->arr_info[aid];
    bool match = ai->elem_count == BUSTER_WF_FN_TYPE_MARK && ai->elem_type == ret_ty && ai->total_bytes == 0u;
    if (match)
    {
        const WfFnSig* const stored = ai->elem_stride != 0u && ai->elem_stride <= eng->fn_sig_count
                                          ? &eng->fn_sigs[ai->elem_stride]
                                          : NULL;
        match = wf_fn_sig_same(eng, stored, sig);
    }
    return match;
}

static inline __attribute__((always_inline)) bool wf_fnptr_desc_match_params(
    const WfEngine* eng, uint32_t aid, uint32_t ret_ty, const uint32_t* pwords, uint32_t nparams, bool is_variadic, bool is_open)
{
    const WfArrayInfo* const ai = &eng->arr_info[aid];
    bool match = ai->elem_count == BUSTER_WF_FN_TYPE_MARK && ai->elem_type == ret_ty && ai->total_bytes == (is_open ? BUSTER_WF_FN_NO_PROTOTYPE : 0u);
    if (match)
    {
        const uint32_t sidx = ai->elem_stride;
        if (sidx == 0u)
        {
            match = nparams == 0u && !is_variadic;
        }
        else if (sidx <= eng->fn_sig_count)
        {
            const WfFnSig* const sig = &eng->fn_sigs[sidx];
            match = (uint32_t)sig->nparams == nparams && wf_fn_sig_is_variadic(sig) == is_variadic;
            if (match && BUSTER_LIKELY(nparams <= BUSTER_WF_SIG_INLINE_PARAMS))
            {
                for (uint32_t i = 0u; match && i < nparams; i += 1u)
                {
                    match = sig->param_words[i] == pwords[i];
                }
            }
            else
            {
                for (uint32_t i = 0u; match && i < nparams; i += 1u)
                {
                    match = wf_fn_sig_param_word(eng, sig, i) == pwords[i];
                }
            }
        }
        else
        {
            match = false;
        }
    }
    return match;
}

// The word of a pointer to a function that returns ret_ty and takes the parameters pwords; is_open if it has no prototype.
BUSTER_WF_COLD_OZ
static uint32_t wf_ty_fnptr_from_params_cold(
    WfEngine* eng, uint32_t ret_ty, const uint32_t* pwords, uint32_t nparams, bool is_variadic, bool is_open)
{
    uint32_t result = 0u;
    bool done = false;
    if (!done)
    {
        uint32_t h = wf_fnptr_sig_hash_begin(ret_ty, nparams, is_variadic, is_open);
        for (uint32_t i = 0u; i < nparams; i += 1u)
        {
            h = wf_fnptr_sig_hash_add(h, pwords[i]);
        }
        uint32_t slot = wf_fnptr_sig_slot(h);
        uint16_t* const ht = eng->arr_ht;
        for (;;)
        {
            const uint32_t cur = ht[slot];
            if (cur == 0u)
            {
                break;
            }
            if (cur <= eng->arr_count && wf_fnptr_desc_match_params(eng, cur, ret_ty, pwords, nparams, is_variadic, is_open))
            {
                result = wf_ty_fnptr_word(cur);
                done = true;
                break;
            }
            slot = (slot + 1u) & 4095u;
        }
        if (!done && BUSTER_UNLIKELY(!wf_array_has_room(eng)))
        {
            wf_fail_cold(eng, "function type table capacity exceeded");
            done = true;
        }
        if (!done)
        {
            uint32_t sig_idx = 0u;
            if (nparams != 0u || is_variadic)
            {
                if (BUSTER_UNLIKELY(eng->fn_sig_count + 1u >= eng->fn_sig_cap))
                {
                    (void)wf_grow_cold(eng, WF_TABLE_FN_SIG, eng->fn_sig_count + 1u);
                }
                if (BUSTER_UNLIKELY(eng->fn_sig_count + 1u >= eng->fn_sig_cap))
                {
                    wf_fail_cold(eng, "function signature table capacity exceeded");
                }
                else
                {
                    sig_idx = ++eng->fn_sig_count;
                    wf_fn_sig_set_params_cold(eng, &eng->fn_sigs[sig_idx], pwords, nparams, is_variadic);
                }
            }
            if (BUSTER_LIKELY(!eng->failed))
            {
                const uint32_t aid = ++eng->arr_count;
                uint32_t hf = 0u;
                if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
                {
                    hf = wf_ty_hf_kind(eng, ret_ty);
                    if (hf == 0u && sig_idx != 0u)
                    {
                        hf = wf_fn_sig_hf_kind_cold(eng, &eng->fn_sigs[sig_idx]);
                    }
                }
                eng->arr_info[aid] = (WfArrayInfo){
                    .total_bytes = is_open ? BUSTER_WF_FN_NO_PROTOTYPE : 0u,
                    .elem_stride = sig_idx,
                    .elem_type = ret_ty,
                    .elem_count = BUSTER_WF_FN_TYPE_MARK,
                };
                ht[slot] = (uint16_t)aid;
                eng->arr_ht_slots[aid] = (uint16_t)(slot | (hf << BUSTER_WF_ARRAY_HF_SHIFT));
                result = wf_ty_fnptr_word(aid);
            }
        }
    }
    return result;
}

// For signatures with at most 8 inline parameter types, ext_off is unused by the >8 overflow path and caches the
// descriptor id with bit 15 set, so repeated designators of the same function skip descriptor hashing.
// wf_fn_sig_set_params_cold clears it when a prototype or definition replaces the signature.
BUSTER_WF_COLD_OZ
static uint32_t wf_ty_fnptr_sig_cold(WfEngine* eng, uint32_t ret_ty, uint32_t sig_idx)
{
    uint32_t result = 0u;
    bool done = false;
    if (sig_idx > eng->fn_sig_count)
    {
        sig_idx = 0u;
    }
    if (sig_idx != 0u && eng->fn_sigs[sig_idx].nparams <= BUSTER_WF_SIG_INLINE_PARAMS)
    {
        const uint32_t cached = eng->fn_sigs[sig_idx].ext_off;
        if ((cached & 0x8000u) != 0u)
        {
            const uint32_t aid = cached & 0x7fffu;
            if (aid != 0u && aid <= eng->arr_count && eng->arr_info[aid].elem_count == BUSTER_WF_FN_TYPE_MARK &&
                eng->arr_info[aid].elem_type == ret_ty)
            {
                result = wf_ty_fnptr_word(aid);
                done = true;
            }
        }
    }
    if (!done)
    {
        const WfFnSig* const sig = sig_idx != 0u ? &eng->fn_sigs[sig_idx] : NULL;
        const uint32_t nparams = sig != NULL ? (uint32_t)sig->nparams : 0u;
        const bool is_variadic = sig != NULL && wf_fn_sig_is_variadic(sig);
        uint32_t h = wf_fnptr_sig_hash_begin(ret_ty, nparams, is_variadic, false);
        if (sig != NULL)
        {
            for (uint32_t i = 0u; i < nparams; i += 1u)
            {
                h = wf_fnptr_sig_hash_add(h, wf_fn_sig_param_word(eng, sig, i));
            }
        }
        uint32_t slot = wf_fnptr_sig_slot(h);
        uint16_t* const ht = eng->arr_ht;
        for (;;)
        {
            const uint32_t cur = ht[slot];
            if (cur == 0u)
            {
                break;
            }
            if (cur <= eng->arr_count && wf_fnptr_desc_match_sig(eng, cur, ret_ty, sig))
            {
                result = wf_ty_fnptr_word(cur);
                done = true;
                break;
            }
            slot = (slot + 1u) & 4095u;
        }
        if (!done && BUSTER_UNLIKELY(!wf_array_has_room(eng)))
        {
            wf_fail_cold(eng, "function type table capacity exceeded");
            done = true;
        }
        if (!done)
        {
            const uint32_t aid = ++eng->arr_count;
            uint32_t hf = 0u;
            if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
            {
                hf = wf_ty_hf_kind(eng, ret_ty);
                if (hf == 0u && sig != NULL)
                {
                    hf = wf_fn_sig_hf_kind_cold(eng, sig);
                }
            }
            eng->arr_info[aid] = (WfArrayInfo){
                .total_bytes = 0u,
                .elem_stride = sig_idx,
                .elem_type = ret_ty,
                .elem_count = BUSTER_WF_FN_TYPE_MARK,
            };
            ht[slot] = (uint16_t)aid;
            eng->arr_ht_slots[aid] = (uint16_t)(slot | (hf << BUSTER_WF_ARRAY_HF_SHIFT));
            result = wf_ty_fnptr_word(aid);
        }
        if (sig_idx != 0u && eng->fn_sigs[sig_idx].nparams <= BUSTER_WF_SIG_INLINE_PARAMS)
        {
            eng->fn_sigs[sig_idx].ext_off = (uint16_t)(0x8000u | wf_ty_fnptr_desc_id(result));
        }
    }
    return result;
}

// Whether the function with binding b was declared without a prototype. A declaration `int f();` of file scope has a variadic
// signature with no parameters, which C17's grammar doesn't let a prototype have.
static bool wf_bind_fn_is_open(const WfEngine* eng, WfBind b)
{
    const uint32_t sig = wf_bind_fn_call_sig(b);
    return sig >= BUSTER_WF_FUNC_NO_PARAMS_SIG ||
           (sig != 0u && sig <= eng->fn_sig_count && eng->fn_sigs[sig].nparams == 0u && wf_fn_sig_is_variadic(&eng->fn_sigs[sig]));
}

// Whether the function id has a prototype. The composite type of its declarations has the one that any of them gives (C17
// 6.2.7p3), so `long f();` behind `long f(long);` takes nothing back, and in the other order it is completed.
BUSTER_WF_PRESERVE_COLD_OZ
static bool wf_fn_has_prototype_cold(const WfEngine* eng, uint32_t id)
{
    const WfBind b = eng->binds[id];
    const uint32_t waits = eng->fn_proto_idx[id];
    return wf_bind_sym_kind(b) == WF_SYM_FUNC && (waits != 0u ? eng->lazy_protos[waits].tok_len != 0u : !wf_bind_fn_is_open(eng, b));
}

// The function ID has no prototype so far, and the declaration that is being read gives it one. The functions that call it and are queued
// are lowered first. Those that are held back are read later, with the type that it had where they stand:
// `int h(); static inline int f(void) { return h(1, 2); } int h(int);`.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_note_prototype_cold(WfEngine* eng, uint32_t id)
{
    if (!wf_fn_has_prototype_cold(eng, id))
    {
        if (eng->qfn_count != 0u)
        {
            wf_flush_queued_fns(eng);
        }
        if (eng->inl_def_count != 0u)
        {
            wf_materialize_fn_proto_cold(eng, id);
            WfBind before = eng->binds[id];
            const uint32_t sig = wf_bind_fn_sig(before);
            const bool own = sig != BUSTER_WF_FUNC_OPEN_SIG && sig != BUSTER_WF_FUNC_NO_PARAMS_SIG; // these two have no row in the table
            if (eng->fn_sig_count + 1u >= eng->fn_sig_cap)
            {
                (void)wf_grow_cold(eng, WF_TABLE_FN_SIG, eng->fn_sig_count + 1u);
            }
            if (own && eng->fn_sig_count + 1u < eng->fn_sig_cap)
            {
                // The prototype takes the function's own signature.
                eng->fn_sig_count += 1u;
                eng->fn_sigs[eng->fn_sig_count] = eng->fn_sigs[sig];
                before = wf_bind_fn_with_sig(before, eng->fn_sig_count);
            }
            else if (own)
            {
                wf_fail_cold(eng, "function signature table capacity exceeded");
            }
            const WfType same = wf_type_make(wf_val_type(before), wf_ident_code(eng, id));
            wf_log_redeclared_cold(eng, id, before, same, same, wf_object_align_code(eng, id));
        }
    }
}

// The type of a pointer to the function ID with binding BIND. A caller may have read the function's stored prototype since it read BIND, for a check of its
// types, so the binding that the function has now is the one that counts. A builtin of the library has none.
BUSTER_WF_COLD_OZ
static uint32_t wf_ty_fnptr_fn_bind_cold(WfEngine* eng, uint32_t id, WfBind bind)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(eng->fn_proto_idx[id] != 0u))
    {
        wf_materialize_fn_proto_cold(eng, id);
    }
    const WfBind now = eng->binds[id];
    const WfBind b = wf_bind_sym_kind(now) == WF_SYM_FUNC ? now : bind;
    const uint32_t ret_ty = wf_val_type(b);
    if (BUSTER_UNLIKELY(wf_bind_fn_is_open(eng, b)))
    {
        result = wf_ty_fnptr_from_params_cold(eng, ret_ty, NULL, 0u, false, true);
    }
    else if (BUSTER_UNLIKELY(wf_bind_fn_has_plain_sig(b)))
    {
        const uint32_t np = wf_bind_fn_plain_nparams(b);
        const uint32_t off = wf_bind_fn_plain_off(b);
        result = wf_ty_fnptr_from_params_cold(eng, ret_ty, eng->fn_sig_ext_words + off, np, false, false);
    }
    else
    {
        result = wf_ty_fnptr_sig_cold(eng, ret_ty, wf_bind_fn_sig(b));
    }
    return result;
}

// The type of the function id as a value that goes to the type TO. That is TO itself, without another type being made, for the pointers in
// most tables of functions.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_ty_fnptr_for_cold(WfEngine* eng, uint32_t id, uint32_t to)
{
    if (eng->fn_proto_idx[id] != 0u)
    {
        wf_materialize_fn_proto_cold(eng, id);
    }
    const WfBind b = eng->binds[id];
    const bool plain = wf_ty_is_callable(to) && wf_bind_fn_has_plain_sig(b);
    return plain && wf_fnptr_desc_match_params(eng, (to & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT, wf_val_type(b), eng->fn_sig_ext_words + wf_bind_fn_plain_off(b), wf_bind_fn_plain_nparams(b), false, false)
               ? to
               : wf_ty_fnptr_fn_bind_cold(eng, id, b);
}

// Whether [s, e) is an integer constant expression, and its value. Nothing in it fails the unit.
BUSTER_WF_PRESERVE_COLD
static bool wf_try_const_expr_cold(WfEngine* eng, uint32_t s, uint32_t e, int64_t* out_value)
{
    const WfHiddenRows hidden = wf_hide_names(eng, s);
    const WfFailure was = wf_failure_now(eng);
    const WfNames names = wf_names_now(eng);
    uint32_t next = s;
    bool typed = false;
    const WfConst value = wf_const_by_integers_cold(eng, s, e, &next, &typed);
    const bool result = eng->failed == was.failed && typed && wf_const_is_integer(&value) && next == e;
    if (!result)
    {
        wf_failure_take_back(eng, was);
        wf_names_take_back(eng, names);
    }
    wf_show_names(eng, hidden);
    *out_value = result ? (int64_t)value.integer : 0;
    return result;
}

// The offset that __builtin_offsetof at p names, without the subscripts that are not constant: those go to indexes (#6109),
// or leave *constant without a value where that is NULL.
BUSTER_WF_COLD_OZ
static int64_t wf_offsetof_walk_cold(
    WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next, WfOffsetofIndex* indexes, uint32_t* count, WfConst* constant)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    p += 1u; // skip __builtin_offsetof
    uint64_t total_off = 0u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint8_t pd = pdepths[p];
        const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, p + 1u, limit, pd);
        p += 1u;
        WfType record = { 0 };
        (void)wf_read_type_name_cold(eng, &p, end_p, wf_walk_type(), &record);
        uint32_t cur_ty = record.word;
        if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
        {
            (void)wf_type_byte_size(eng, cur_ty);
            wf_check_half_float(eng, cur_ty);
        }
        if (p < end_p && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        while (p < end_p)
        {
            if (kinds[p] == WF_TOK_DOT)
            {
                p += 1u;
                continue;
            }
            if (kinds[p] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                wf_expect(eng, kinds[p - 1u] == WF_TOK_COMMA || kinds[p - 1u] == WF_TOK_DOT, p);
                const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfVal mf = wf_member_lookup(eng, sid, datas[p++]);
                total_off += (uint64_t)(uint32_t)wf_val_disp(mf);
                cur_ty = wf_val_type(mf);
                continue;
            }
            if (kinds[p] == WF_TOK_LBRACKET)
            {
                const uint32_t s = p + 1u;
                const uint32_t after = wf_group_end(kinds, p, end_p);
                const uint32_t e = after - 1u;
                const uint32_t elem_ty = wf_ty_deref_ext(eng, cur_ty);
                const uint32_t size = wf_type_byte_size(eng, elem_ty);
                int64_t idx = 0;
                if (indexes == NULL)
                {
                    const WfConst c = wf_const_expr_cold(eng, s, e);
                    const uint8_t facts = constant->facts;
                    if (wf_const_is_integer(&c))
                    {
                        idx = (int64_t)c.integer;
                        constant->facts |= c.facts & BUSTER_WF_FACT_OVERFLOWED;
                    }
                    else if (wf_const_known(&c) || wf_const_is_missing(&c) || (c.name != 0u && eng->binds[c.name] == 0u))
                    {
                        // Refused wherever it stands: no integer, or a name that isn't declared.
                        wf_const_refuse_cold(eng, &c);
                    }
                    else if ((facts & BUSTER_WF_FACT_KNOWN) != 0u)
                    {
                        *constant = c;
                    }
                }
                else if (!wf_try_const_expr_cold(eng, s, e, &idx))
                {
                    wf_declare_operand(eng, s, e);
                    if (*count < BUSTER_WF_OFFSETOF_INDEXES)
                    {
                        indexes[*count] = (WfOffsetofIndex){
                            .s = s,
                            .e = e,
                            .size = size,
                        };
                        *count += 1u;
                    }
                    else
                    {
                        wf_fail_cold(eng, "an offsetof with more than eight subscripts that are not constant is not supported");
                    }
                }
                p = after;
                total_off += (uint64_t)idx * (uint64_t)size;
                cur_ty = elem_ty;
                continue;
            }
            wf_expect(eng, false, p);
            p += 1u;
        }
        p = end_p < limit ? end_p + 1u : limit;
    }
    if (out_next != NULL)
    {
        *out_next = p;
    }
    return (int64_t)total_off;
}

BUSTER_WF_PRESERVE_COLD
static WfConst wf_eval_offsetof_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    uint32_t count = 0u;
    WfConst operands = wf_const_truth_value(false);
    const int64_t offset = wf_offsetof_walk_cold(eng, p, limit, out_next, NULL, &count, &operands);
    const WfType type = BUSTER_WF_TARGET_SIZE_T;
    WfConst result = operands;
    result.type = type;
    result.facts = 0u;
    return wf_const_known(&operands) ? wf_const_builtin(offset, type, operands.facts) : result;
}

// __builtin_offsetof in an expression that is evaluated: clang and gcc take a subscript that is not constant there, as the RAD
// Debugger's `offsetof(struct user, u_debugreg[n])` has it.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_lower_offsetof_cold(WfEngine* eng, uint32_t p, uint32_t end, uint8_t dst, uint32_t outer_live, uint32_t* out_next)
{
    WfOffsetofIndex indexes[BUSTER_WF_OFFSETOF_INDEXES];
    uint32_t count = 0u;
    const uint32_t size_ty = wf_ty_scalar(3u, true);
    const int64_t off = wf_offsetof_walk_cold(eng, p, end, out_next, indexes, &count, NULL);
    WfVal result;
    if (count == 0u)
    {
        result = wf_pack_or_emit_i64(eng, size_ty, (uint64_t)off, dst);
    }
    else
    {
        // The sum is in the frame while the next subscript is evaluated.
        eng->fn_next_slot -= 8;
        const int32_t slot = eng->fn_next_slot;
        const uint8_t tmp = dst == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const WfVal index = wf_lower_expr_slice_ex(eng, indexes[i].s, indexes[i].e, dst, outer_live);
            wf_emit_load_lval(eng, wf_emit_cast_cold(eng, index, size_ty, dst), dst);
            wf_em_d(eng, WF_MOP_IMUL_RI | (3u << 6), dst, dst, (int32_t)indexes[i].size);
            if (i != 0u)
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), tmp, WF_REG_RBP, slot);
                wf_em_rr(eng, WF_MOP_ADD_RR | (3u << 6), dst, tmp);
            }
            if (i + 1u < count)
            {
                wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), dst, WF_REG_RBP, slot);
            }
        }
        if (off != 0)
        {
            if (wf_disp_fits32((uint64_t)off))
            {
                wf_em_d(eng, WF_MOP_ADD_RI | (3u << 6), dst, 0u, (int32_t)off);
            }
            else
            {
                wf_emit_movabs_i64_cold(eng, tmp, (uint64_t)off);
                wf_em_rr(eng, WF_MOP_ADD_RR | (3u << 6), dst, tmp);
            }
        }
        result = wf_val_pack(dst, 0u, size_ty, 0);
    }
    return result;
}

// The type of the value of the expression [s, e).
static WfType wf_infer_value_type_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    return wf_type_value(eng, wf_infer_expr_type_cold(eng, s, e, NULL).type);
}

// What a `_Generic` controls with (C17 6.5.1.1p2, DR 481). A value has had its conversions, and one that a cast made `_Atomic`
// stays so.
static WfType wf_infer_generic_type_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    const WfExprInfo x = wf_infer_expr_type_cold(eng, s, e, NULL);
    return x.category == WF_CAT_VALUE && !wf_type_is_array(x.type) ? wf_type_plain(eng, x.type) : wf_type_value(eng, x.type);
}

// So many associations of a `_Generic` are compared with the ones behind them without memory of their own.
#define BUSTER_WF_GENERIC_COMPARED 64u

// The tokens [p, end) are read ahead of what stands in front of them, whose tags and enumerators are in scope there (C17 6.2.1p7):
// `{ sizeof(enum { K = 3 }), [K] = 1 }`, whose elements are counted first. Declares those from token *FROM on, which goes on to p. The caller
// takes them back (wf_names_take_back), and whoever reads the text in its order declares them then. At file scope nothing is taken back, so
// they are declared early only for a name that nothing has declared yet, or a tag without its body. Tags have a namespace of their own.
BUSTER_WF_COLD
static void wf_declare_ahead_cold(WfEngine* eng, uint32_t* from, uint32_t p, uint32_t end)
{
    bool needed = eng->local_scope_depth != 0u;
    for (uint32_t t = p; t < end && !needed; t += 1u)
    {
        const bool tag = wf_tok_is_tag_kw(eng->tile->kind[t - 1u]);
        needed = eng->tile->kind[t] == WF_TOK_IDENT && (tag ? !wf_tag_has_body_cold(eng, eng->tile->data[t]) : eng->binds[eng->tile->data[t]] == 0u);
    }
    if (needed)
    {
        wf_declare_operand(eng, *from, p);
        *from = p;
    }
}

// The association of `_Generic` that the converted controlling type picks from [q, end): the one whose type is compatible with
// it, else `default`. A selection without either is refused. An association names an object type that isn't variably modified, and
// no two name compatible ones (C17 6.5.1.1p2). It has to be a complete one there. gcc and clang take any, as C2y does.
// This reads the types only. One can have a name that an association in front of it declares, as in
// `_Generic(x, char: sizeof(enum { K = 3 }), int (*)[K]: 2)`. The caller declares them all in order, with the one that is picked.
BUSTER_WF_PRESERVE_TAIL_COLD
static bool wf_generic_pick_cold(WfEngine* eng, uint32_t q, uint32_t end, WfType control, uint32_t* out_s, uint32_t* out_e)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t match_s = 0u, match_e = 0u;
    uint32_t def_s = 0u, def_e = 0u;
    WfType few[BUSTER_WF_GENERIC_COMPARED];
    WfType* named = few;
    uint32_t named_cap = BUSTER_WF_GENERIC_COMPARED;
    uint32_t named_count = 0u;
    const uint32_t start = q;
    const WfNames names = wf_names_now(eng);
    uint32_t declared = q;
    wf_check_half_float(eng, control.word);
    while (q < end)
    {
        const uint32_t ts = q;
        const bool is_def = (kinds[q] == WF_TOK_KW_DEFAULT);
        const uint32_t te = wf_find_outside(kinds, q, end, WF_TOK_COLON);
        const uint32_t es = te < end ? te + 1u : end;
        const uint32_t ee = wf_find_comma(kinds, es, end);
        q = ee < end ? ee + 1u : end;
        // Each has a type or `default`, a `:` and an expression (C17 6.5.1.1p1).
        wf_expect(eng, te < end && te > ts && (!is_def || te == ts + 1u) && ee > es, te >= end || te == ts ? te : is_def && te != ts + 1u ? ts + 1u : ee);

        if (is_def)
        {
            if (BUSTER_UNLIKELY(def_e != 0u) && wf_checks_on(eng))
            {
                wf_fail_cold(eng, "two default associations in a _Generic");
            }
            def_s = es;
            def_e = ee;
        }
        else if (te > ts)
        {
            uint32_t tp = ts;
            WfType association;
            if (te > ts + 1u)
            {
                wf_declare_ahead_cold(eng, &declared, ts, te);
            }
            if (wf_read_type_name_cold(eng, &tp, te, wf_walk_type(), &association))
            {
                wf_expect(eng, tp == te, tp);
                wf_check_half_float(eng, association.word);
                bool twice = false;
                for (uint32_t i = 0u; i < named_count && !twice; i += 1u)
                {
                    twice = wf_type_may_match(named[i], association) && wf_type_compatible(eng, named[i], association);
                }
                if (named_count == named_cap)
                {
                    WfType* const more = malloc((size_t)named_cap * 2u * sizeof(*named));
                    if (more == NULL)
                    {
                        wf_fail_cold(eng, "out of memory for the associations of a _Generic");
                        named_count = 0u;
                    }
                    else
                    {
                        memcpy(more, named, (size_t)named_count * sizeof(*named));
                        free(named == few ? NULL : named);
                        named = more;
                        named_cap *= 2u;
                    }
                }
                named[named_count] = association;
                named_count += 1u;
                // An array of unknown size can match two that don't match each other.
                const bool matches = wf_type_compatible(eng, control, association);
                const bool no_object = wf_ty_is_fn_type(association.word) || wf_ty_varies_cold(eng, association.word, false);
                if (BUSTER_UNLIKELY(twice || no_object || (matches && match_e != 0u)) && wf_checks_on(eng))
                {
                    wf_fail_cold(eng, no_object ? "a function type or one of variable size in a _Generic association"
                                                : "two associations of a _Generic have compatible types");
                }
                match_s = matches && match_e == 0u ? es : match_s;
                match_e = matches && match_e == 0u ? ee : match_e;
            }
            else
            {
                wf_expect(eng, false, ts); // no type name
            }
        }
    }
    free(named == few ? NULL : named);
    wf_names_take_back(eng, names);
    wf_check_strs_cold(eng, start, end);
    if (BUSTER_UNLIKELY(eng->diag_pedantic != 0u) && wf_checks_on(eng) && !eng->failed)
    {
        uint32_t aq = start;
        while (aq < end && !eng->failed)
        {
            const uint32_t ts = aq;
            const bool is_def = kinds[aq] == WF_TOK_KW_DEFAULT;
            const uint32_t te = wf_find_outside(kinds, aq, end, WF_TOK_COLON);
            const uint32_t es = te < end ? te + 1u : end;
            const uint32_t ee = wf_find_comma(kinds, es, end);
            if (!is_def && te > ts)
            {
                wf_diag_check_uneval_expr_cold(eng, ts, te);
            }
            if (ee > es)
            {
                wf_diag_check_uneval_expr_cold(eng, es, ee);
            }
            aq = ee < end ? ee + 1u : end;
        }
    }
    const bool matched = match_e > match_s;
    *out_s = matched ? match_s : def_s;
    *out_e = matched ? match_e : def_e;
    if (*out_e <= *out_s)
    {
        wf_fail_cold(eng, start < end ? "no association of a _Generic has the type of its controlling expression, and there is no `default`" : "_Generic has no association");
    }
    return *out_e > *out_s;
}

// The associations in [P, END) of a `_Generic`, or the type of the one that it chose behind them, aren't evaluated. Their types and expressions are read all the same, as the
// operand of a `sizeof` is: C's constraints hold there, and what they declare is in scope behind them (C17 6.5.1.1p2 and p3, 6.2.1p4).
BUSTER_WF_PRESERVE_TAIL_COLD
static void wf_generic_check_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    while (p < end && !eng->failed)
    {
        const uint32_t type = p + (kinds[p] == WF_TOK_COMMA ? 1u : 0u);
        const uint32_t colon = wf_find_outside(kinds, type, end, WF_TOK_COLON);
        const uint32_t from = colon < end ? colon + 1u : end;
        const uint32_t to = wf_find_comma(kinds, from, end);
        // Of `enum { K }: 1` the name is in scope in what is behind it, and of `struct T *: 1` the tag. A type that declares something has two tokens.
        if (colon >= type + 2u)
        {
            wf_declare_unread_cold(eng, type, colon, wf_walk_type());
        }
        if (from < to && wf_checks_on(eng))
        {
            (void)wf_infer_expr_type_cold(eng, from, to, NULL);
        }
        else
        {
            wf_declare_operand(eng, from, to);
        }
        p = to > p ? to : end;
    }
}

// The result expression [*out_s, *out_e) of the generic selection at p in a constant expression, whose type, value and
// kind the selection has (C17 6.5.1.1p4), and in *out_next the token after its `)`. The caller declares what the associations
// behind the result do (wf_declare_operand). False when the selection is
// malformed or no association is chosen. A constant expression can stand in the middle of a declaration, whose
// specifiers' code the types read here must leave alone.
BUSTER_WF_PRESERVE_TAIL_COLD
static bool wf_generic_const_pick_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_s, uint32_t* out_e, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    bool result = false;
    if (p + 1u < limit && kinds[p + 1u] == WF_TOK_LPAREN)
    {
        const uint32_t close = wf_group_end(kinds, p + 1u, limit);
        const uint32_t ctrl_s = p + 2u;
        const uint32_t ctrl_e = wf_find_comma(kinds, ctrl_s, close - 1u);
        if (kinds[close - 1u] == WF_TOK_RPAREN && ctrl_s < ctrl_e && ctrl_e < close - 1u)
        {
            const WfType control = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e);
            if (BUSTER_UNLIKELY(eng->diag_pedantic != 0u) && !eng->failed)
            {
                wf_diag_check_uneval_expr_cold(eng, ctrl_s, ctrl_e);
            }
            result = wf_generic_pick_cold(eng, ctrl_e + 1u, close - 1u, control, out_s, out_e);
            *out_next = close;
            wf_generic_check_cold(eng, ctrl_e + 1u, *out_s);
        }
    }
    return result;
}

// `_Generic` lowering is cold; keep its expanded signature-matching code out of the hot sections.
BUSTER_WF_PRESERVE_TAIL_COLD
static WfVal wf_eval_generic_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint8_t dst_reg, uint32_t outer_live, uint32_t* out_next)
{
    WfVal result;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    p += 1u; // skip _Generic
    if (p >= limit || kinds[p] != WF_TOK_LPAREN)
    {
        if (out_next != NULL)
        {
            *out_next = p;
        }
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    else
    {
        const uint8_t pd = pdepths[p];
        const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, p + 1u, limit, pd);
        const uint32_t ctrl_s = p + 1u;
        const uint32_t ctrl_e = wf_find_comma(kinds, ctrl_s, end_p);
        const uint32_t q = ctrl_e < end_p ? ctrl_e + 1u : end_p;

        const WfType control = wf_infer_generic_type_cold(eng, ctrl_s, ctrl_e);
        if (BUSTER_UNLIKELY(eng->diag_pedantic != 0u) && !eng->failed)
        {
            wf_diag_check_uneval_expr_cold(eng, ctrl_s, ctrl_e);
        }

        if (out_next != NULL)
        {
            *out_next = end_p < limit ? end_p + 1u : limit;
        }
        uint32_t pick_s = 0u;
        uint32_t pick_e = 0u;
        if (wf_generic_pick_cold(eng, q, end_p, control, &pick_s, &pick_e))
        {
            wf_generic_check_cold(eng, q, pick_s);
            result = wf_lower_expr_complex(eng, pick_s, pick_e, dst_reg, outer_live);
            wf_generic_check_cold(eng, pick_e, end_p);
        }
        else
        {
            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// 4. SysV x86-64 Variadic Prologue & __builtin_va_{start,arg,copy}
// ---------------------------------------------------------------------------

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_prologue_cold(WfEngine* eng)
{
    // Align fn_next_slot down to 16B and allocate 176B register save area (6 GP * 8 + 8 XMM * 16).
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 176;
    const int32_t save = eng->fn_next_slot;
    eng->fn_va_save_slot = save;
    static const uint8_t gp_args[6] = { WF_REG_RDI, WF_REG_RSI, WF_REG_RDX, WF_REG_RCX, WF_REG_R8, WF_REG_R9 };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, gp_args[i], WF_REG_RBP, 0u, 0u, save + (int32_t)(i * 8u)));
    }
    // test al, al; jz +64 (8 * 8-byte `movupd [rbp+disp32], xmm0..7`). Each register is saved whole: va_arg reads a
    // binary128 or 16-byte vector argument as all 16 bytes of its slot (#5600).
    static const uint8_t skip_xmm[4] = { 0x84u, 0xC0u, 0x74u, 0x40u };
    wf_emit_raw_cold(eng, skip_xmm, 4u);
    for (uint32_t x = 0u; x < 8u; x += 1u)
    {
        const int32_t disp = save + 48 + (int32_t)(x * 16u);
        uint8_t b[8] = { 0x66u, 0x0Fu, 0x11u, (uint8_t)(0x85u | (x << 3)), 0u, 0u, 0u, 0u };
        memcpy(b + 4, &disp, 4u);
        wf_emit_raw_cold(eng, b, 8u);
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_start_cold(WfEngine* eng, WfVal ap_val)
{
    wf_emit_load_lval(eng, ap_val, WF_REG_R11);
    const uint32_t gp_off = (uint32_t)eng->fn_n_gp_params * 8u;
    const uint32_t fp_off = 48u + (uint32_t)eng->fn_n_fp_params * 16u;
    const int32_t ovf_disp = 16 + (int32_t)eng->fn_n_stack_params * 8;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)gp_off));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)fp_off));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 4));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, ovf_disp));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 8));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eng->fn_va_save_slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 16));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_va_copy_cold(WfEngine* eng, WfVal dst_val, WfVal src_val)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_load_lval(eng, src_val, WF_REG_RAX);
    wf_emit_load_lval(eng, dst_val, WF_REG_R11);
    wf_emit_rep_movsb_cold(eng, WF_REG_R11, 0, WF_REG_RAX, 0, 24u);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD
static void wf_va_save_ptr_cold(WfEngine* eng, uint8_t ap_reg, int32_t off_field, int32_t step)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, off_field));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 2u, WF_REG_R11, 0u, 0u, 0u, step));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, off_field));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 2u, WF_REG_R11, 0u, 0u, 0u, step));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_MEM, 3u, WF_REG_R11, ap_reg, 0u, 0u, 16));
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_va_arg_cold(WfEngine* eng, WfVal ap_val, uint32_t arg_ty, uint8_t dst_reg)
{
    WfVal result;
    const bool is_fp = wf_ty_is_float(arg_ty);
    const bool is_ld = wf_ty_is_ldouble(arg_ty);
    const bool is_st = ((arg_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT) || wf_ty_is_i128(arg_ty) || is_ld;
    const uint32_t sz = wf_type_byte_size(eng, arg_ty);
    const uint32_t scls = is_st ? wf_sysv_struct_class(eng, arg_ty) : 0u;
    const uint32_t al = wf_sysv_stack_align(eng, arg_ty, scls);
    const uint8_t ap_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : dst_reg;

    if (is_st)
    {
        const int32_t st_sz = sz > 0u ? (int32_t)((sz + 7u) & ~7u) : 8;
        if (st_sz >= 16)
        {
            eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        }
        (void)wf_frame_sub(eng, (uint32_t)st_sz);
        const int32_t slot = eng->fn_next_slot;
        if (scls != WF_SYSV_EMPTY)
        {
            const uint32_t lbl_ovf = eng->label_count++;
            const uint32_t lbl_done = eng->label_count++;
            const uint32_t ng = wf_sysv_need_gp[scls & 15u];
            const uint32_t nf = wf_sysv_need_fp[scls & 15u];
            bool stack_only = (scls == WF_SYSV_NONE || scls == WF_SYSV_MEMORY || scls == WF_SYSV_X87 || scls == WF_SYSV_X87_PAIR || scls == WF_SYSV_DOUBLE1);
#if BUSTER_WF_OPT
            stack_only = stack_only || wf_sysv_is_wide(scls);
#endif
            wf_emit_load_lval(eng, ap_val, ap_reg);
            if (!stack_only)
            {
                if (ng > 0u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)(48u - ng * 8u)));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_A, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ovf));
                }
                if (nf > 0u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, 4));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)(176u - nf * 16u)));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_A, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ovf));
                }
                const uint8_t tmp = (ap_reg == WF_REG_RAX) ? WF_REG_RCX : WF_REG_RAX;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
                switch (scls)
                {
                    case WF_SYSV_INT:
                        wf_va_save_ptr_cold(eng, ap_reg, 0, 8);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        break;
                    case WF_SYSV_INT_INT:
                        wf_va_save_ptr_cold(eng, ap_reg, 0, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 8));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_SSE:
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        break;
                    case WF_SYSV_SSE_SSE:
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 32);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 16));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_INT_SSE:
                        wf_va_save_ptr_cold(eng, ap_reg, 0, 8);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_SSE_INT:
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        wf_va_save_ptr_cold(eng, ap_reg, 0, 8);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_PAD_INT:
                        wf_va_save_ptr_cold(eng, ap_reg, 0, 8);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_PAD_SSE:
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_VEC16:
                        wf_va_save_ptr_cold(eng, ap_reg, 4, 16);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, WF_REG_R11, 0u, 0u, 8));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, tmp, WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    default:
                        break;
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ovf));
            const int32_t ovf_step = (int32_t)((sz + 7u) & ~7u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
            if (al >= 16u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, (int32_t)al - 1));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 3u, WF_REG_R11, 0u, 0u, 0u, -(int32_t)al));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, WF_REG_R11, 0, sz);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, arg_ty, slot);
    }
    else
    {
        const uint32_t lbl_ovf = eng->label_count++;
        const uint32_t lbl_done = eng->label_count++;
        wf_emit_load_lval(eng, ap_val, ap_reg);
        const int32_t off_field = is_fp ? 4 : 0;
        const int32_t step = is_fp ? 16 : (int32_t)((sz + 7u) & ~7u);
        const int32_t limit = is_fp ? 176 : 48;
        const int32_t max_ok = limit - step;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, ap_reg, 0u, 0u, off_field));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, 2u, WF_REG_R11, 0u, 0u, 0u, max_ok));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_A, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ovf));
        wf_va_save_ptr_cold(eng, ap_reg, off_field, step);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));

        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ovf));
        const int32_t ovf_step = (int32_t)((sz + 7u) & ~7u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
        if (al >= 16u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, 15));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 3u, WF_REG_R11, 0u, 0u, 0u, -16));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, ap_reg, 0u, 0u, 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_R11, 0u, 0u, 0u, ovf_step));

        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
        uint32_t lsz = 2u;
        const uint32_t lop = wf_load_op_for_type(arg_ty, &lsz);
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, WF_REG_R11, 0u, 0u, 0));
        result = wf_val_pack(dst_reg, 0u, arg_ty, 0);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 5. Full C17 SysV x86-64 Call Emitter (Direct, Indirect, >6 Args, FP, Struct, Variadic)
// ---------------------------------------------------------------------------

BUSTER_WF_COLD_OZ
static void wf_emit_vec_mem_cold(WfEngine* eng, bool is_store, uint32_t width_bytes, uint8_t reg, uint8_t base, int32_t disp32)
{
    uint8_t b[14];
    uint32_t n = 0u;
    if (width_bytes == 4u)
    {
        b[n++] = 0x66u;
        const uint8_t rex = (uint8_t)(0x40u | (((reg >> 3) & 1u) << 2) | ((base >> 3) & 1u));
        if (rex != 0x40u)
        {
            b[n++] = rex;
        }
        b[n++] = 0x0Fu;
        b[n++] = is_store ? 0x7Eu : 0x6Eu;
        b[n++] = (uint8_t)(0x80u | ((reg & 7u) << 3) | (base & 7u));
        if ((base & 7u) == 4u)
        {
            b[n++] = 0x24u;
        }
        memcpy(b + n, &disp32, 4u);
        n += 4u;
        wf_emit_raw_cold(eng, b, n);
    }
    else if (width_bytes == 8u)
    {
        b[n++] = is_store ? 0x66u : 0xF3u;
        const uint8_t rex = (uint8_t)(0x40u | (((reg >> 3) & 1u) << 2) | ((base >> 3) & 1u));
        if (rex != 0x40u)
        {
            b[n++] = rex;
        }
        b[n++] = 0x0Fu;
        b[n++] = is_store ? 0xD6u : 0x7Eu;
        b[n++] = (uint8_t)(0x80u | ((reg & 7u) << 3) | (base & 7u));
        if ((base & 7u) == 4u)
        {
            b[n++] = 0x24u;
        }
        memcpy(b + n, &disp32, 4u);
        n += 4u;
        wf_emit_raw_cold(eng, b, n);
    }
    else
    {
        if (width_bytes == 32u)
        {
            const uint8_t r_bit = (uint8_t)(((reg >> 3) & 1u) ^ 1u);
            const uint8_t b_bit = (uint8_t)(((base >> 3) & 1u) ^ 1u);
            b[n++] = 0xC4u;
            b[n++] = (uint8_t)((r_bit << 7) | 0x40u | (b_bit << 5) | 0x01u);
            b[n++] = 0x7Eu;
            b[n++] = is_store ? 0x7Fu : 0x6Fu;
            b[n++] = (uint8_t)(0x80u | ((reg & 7u) << 3) | (base & 7u));
            if ((base & 7u) == 4u)
            {
                b[n++] = 0x24u;
            }
            memcpy(b + n, &disp32, 4u);
            n += 4u;
            wf_emit_raw_cold(eng, b, n);
        }
        else
        {
            if (width_bytes == 64u)
            {
                const uint8_t r_bit = (uint8_t)(((reg >> 3) & 1u) ^ 1u);
                const uint8_t b_bit = (uint8_t)(((base >> 3) & 1u) ^ 1u);
                b[n++] = 0x62u;
                b[n++] = (uint8_t)((r_bit << 7) | 0x40u | (b_bit << 5) | 0x10u | 0x01u);
                b[n++] = 0xFEu;
                b[n++] = 0x48u;
                b[n++] = is_store ? 0x7Fu : 0x6Fu;
                b[n++] = (uint8_t)(0x80u | ((reg & 7u) << 3) | (base & 7u));
                if ((base & 7u) == 4u)
                {
                    b[n++] = 0x24u;
                }
                memcpy(b + n, &disp32, 4u);
                n += 4u;
                wf_emit_raw_cold(eng, b, n);
            }
            else
            {
                b[n++] = 0xF3u;
                const uint8_t rex = (uint8_t)(0x40u | (((reg >> 3) & 1u) << 2) | ((base >> 3) & 1u));
                if (rex != 0x40u)
                {
                    b[n++] = rex;
                }
                b[n++] = 0x0Fu;
                b[n++] = is_store ? 0x7Fu : 0x6Fu;
                b[n++] = (uint8_t)(0x80u | ((reg & 7u) << 3) | (base & 7u));
                if ((base & 7u) == 4u)
                {
                    b[n++] = 0x24u;
                }
                memcpy(b + n, &disp32, 4u);
                n += 4u;
                wf_emit_raw_cold(eng, b, n);
            }
        }
    }
}

BUSTER_WF_COLD_OZ
static int32_t wf_copy_struct_to_slot_warm(WfEngine* eng, WfVal av, uint32_t ssz)
{
    if (BUSTER_UNLIKELY(wf_struct_is_late(eng, wf_val_struct_id(av))))
    {
        wf_check_complete_cold(eng, wf_val_type(av), BUSTER_WF_INCOMPLETE_CALL);
    }
    const uint32_t alloc_sz = (ssz + 7u) & ~7u;
    if (alloc_sz >= 16u)
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    }
    (void)wf_frame_sub(eng, alloc_sz > 0u ? alloc_sz : 8u);
    const int32_t slot = eng->fn_next_slot;
    const uint8_t sbase = wf_val_is_stack(av) ? WF_REG_RBP : wf_val_reg(av);
    const int32_t sdisp = wf_val_disp(av);
    if (sbase != WF_REG_RSP && (ssz == 8u || ssz == 16u || ssz == 4u || ssz == 12u))
    {
        const uint8_t tmp = (sbase == WF_REG_R11) ? WF_REG_RAX : WF_REG_R11;
        if (ssz == 4u)
        {
            wf_em_d(eng, WF_MOP_LOAD_DISP | (2u << 6), tmp, sbase, sdisp);
            wf_em_d(eng, WF_MOP_STORE_DISP | (2u << 6), tmp, WF_REG_RBP, slot);
        }
        else
        {
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), tmp, sbase, sdisp);
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), tmp, WF_REG_RBP, slot);
            if (ssz == 16u)
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), tmp, sbase, sdisp + 8);
                wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), tmp, WF_REG_RBP, slot + 8);
            }
            else if (ssz == 12u)
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (2u << 6), tmp, sbase, sdisp + 8);
                wf_em_d(eng, WF_MOP_STORE_DISP | (2u << 6), tmp, WF_REG_RBP, slot + 8);
            }
        }
    }
    else if (ssz > 0u)
    {
        wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, sbase, sdisp, ssz);
    }
    else
    {
        wf_check_complete_cold(eng, wf_val_type(av), BUSTER_WF_INCOMPLETE_VALUE);
    }
    return slot;
}

BUSTER_WF_COLD_OZ
static void wf_emit_sysv_struct_arg_load_warm(
    WfEngine* eng, uint32_t scls, uint32_t ssz, uint8_t gp0, uint8_t fp0, int32_t slot)
{
    switch (scls)
    {
        case WF_SYSV_INT:
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, slot);
            break;
        case WF_SYSV_INT_INT:
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, slot);
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0 + 1u], WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_SSE:
            wf_emit_xmm_mem_cold(eng, false, ssz > 4u, fp0, WF_REG_RBP, slot);
            break;
        case WF_SYSV_SSE_SSE:
            wf_emit_xmm_mem_cold(eng, false, true, fp0, WF_REG_RBP, slot);
            wf_emit_xmm_mem_cold(eng, false, ssz > 12u, (uint8_t)(fp0 + 1u), WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_INT_SSE:
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, slot);
            wf_emit_xmm_mem_cold(eng, false, ssz > 12u, fp0, WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_SSE_INT:
            wf_emit_xmm_mem_cold(eng, false, true, fp0, WF_REG_RBP, slot);
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_PAD_INT:
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_PAD_SSE:
            wf_emit_xmm_mem_cold(eng, false, ssz > 12u, fp0, WF_REG_RBP, slot + 8);
            break;
        case WF_SYSV_VEC16:
            wf_emit_vec_mem_cold(eng, false, 16u, fp0, WF_REG_RBP, slot);
            break;
#if BUSTER_WF_OPT
        case WF_SYSV_WIDE:
            wf_emit_vec_mem_cold(eng, false, ssz, fp0, WF_REG_RBP, slot);
            break;
#endif
        default:
            break;
    }
}

BUSTER_WF_COLD_OZ
static void wf_emit_sysv_struct_ret_store_warm(WfEngine* eng, uint32_t ret_cls, uint32_t ret_sz, int32_t ret_slot)
{
    switch (ret_cls)
    {
        case WF_SYSV_INT:
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot);
            break;
        case WF_SYSV_INT_INT:
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot);
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RDX, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_SSE:
        case WF_SYSV_DOUBLE1:
            wf_emit_xmm_mem_cold(eng, true, ret_sz > 4u, 0u, WF_REG_RBP, ret_slot);
            break;
        case WF_SYSV_SSE_SSE:
            wf_emit_xmm_mem_cold(eng, true, true, 0u, WF_REG_RBP, ret_slot);
            wf_emit_xmm_mem_cold(eng, true, ret_sz > 12u, 1u, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_INT_SSE:
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot);
            wf_emit_xmm_mem_cold(eng, true, ret_sz > 12u, 0u, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_SSE_INT:
            wf_emit_xmm_mem_cold(eng, true, true, 0u, WF_REG_RBP, ret_slot);
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_PAD_INT:
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_PAD_SSE:
            wf_emit_xmm_mem_cold(eng, true, ret_sz > 12u, 0u, WF_REG_RBP, ret_slot + 8);
            break;
        case WF_SYSV_VEC16:
            wf_emit_vec_mem_cold(eng, true, 16u, 0u, WF_REG_RBP, ret_slot);
            break;
        case WF_SYSV_WIDE:
            wf_emit_vec_mem_cold(eng, true, ret_sz, 0u, WF_REG_RBP, ret_slot);
            {
                const uint8_t vzeroupper[3] = { 0xC5u, 0xF8u, 0x77u };
                wf_emit_raw_cold(eng, vzeroupper, 3u);
            }
            break;
        default:
            break;
    }
}

BUSTER_WF_PRESERVE_COLD
static int32_t wf_vec_alloc_slot_cold(WfEngine* eng, uint32_t sz)
{
    const uint32_t alloc_sz = ((sz > 0u ? sz : 16u) + 15u) & ~15u;
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    (void)wf_frame_sub(eng, alloc_sz);
    return eng->fn_next_slot;
}

BUSTER_WF_PRESERVE_COLD
static int32_t wf_vec_val_to_slot_cold(WfEngine* eng, WfVal v, uint32_t vec_ty)
{
    int32_t result;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    const uint32_t sz = wf_type_byte_size(eng, vec_ty);
    if (wf_ty_is_vector(eng, vty))
    {
        if (wf_val_is_stack(v))
        {
            result = wf_val_disp(v);
        }
        else
        {
            const int32_t slot = wf_vec_alloc_slot_cold(eng, sz);
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, wf_val_reg(v), wf_val_disp(v), sz);
            result = slot;
        }
    }
    else
    {
        // Scalar broadcast to vector slot (e.g. `v + 1` or `v & 0xff`)
        const uint32_t ety = wf_vec_elem_ty(eng, vec_ty);
        const uint32_t esz = wf_type_byte_size(eng, ety);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, sz);
        const WfVal cv = wf_emit_cast_cold(eng, v, ety, WF_REG_RAX);
        const bool is_wide = esz > 8u;
        uint32_t ssz = 2u;
        const uint32_t sop = wf_store_op_for_type(ety, &ssz);
        if (is_wide)
        {
            wf_emit_xmm_mem16_cold(eng, false, 0u, wf_val_is_stack(cv) ? WF_REG_RBP : wf_val_reg(cv), wf_val_disp(cv));
        }
        else
        {
            wf_emit_load_lval(eng, cv, WF_REG_RAX);
        }
        for (uint32_t off = 0u; off < sz; off += (esz > 0u ? esz : 1u))
        {
            wf_maybe_flush_mops(eng);
            if (is_wide)
            {
                wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, slot + (int32_t)off);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot + (int32_t)off));
            }
        }
        result = slot;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static int32_t wf_vec_eval_arg_slot_cold(WfEngine* eng, uint32_t as, uint32_t ae, uint32_t outer_live, uint32_t* out_ty)
{
    int32_t result;
    const WfVal v = wf_lower_expr_slice_ex(eng, as, ae, WF_REG_RAX, outer_live);
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    if (out_ty != NULL)
    {
        *out_ty = vty;
    }
    if (wf_val_is_stack(v))
    {
        result = wf_val_disp(v);
    }
    else
    {
        const uint32_t sz = wf_type_byte_size(eng, vty);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, sz > 0u ? sz : 16u);
        if (wf_val_is_lval(v))
        {
            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot, wf_val_reg(v), wf_val_disp(v), sz > 0u ? sz : 16u);
        }
        result = slot;
    }
    return result;
}

// + or -, or unary - (is_unary), on vectors of 16-byte lanes (__int128, long double, __float128) in frame slots: no SSE2
// instruction has such lanes, so each is the scalar operation on its own (#6038).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_wide_cold(WfEngine* eng, uint8_t kind, bool is_unary, uint32_t vty, int32_t lslot, int32_t rslot_in)
{
    const uint32_t ety = wf_vec_elem_ty(eng, vty);
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const uint32_t flags = BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK;
    const bool is_int = wf_ty_is_i128(ety);
    const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
    for (uint32_t off = 0u; off < sz; off += 16u)
    {
        wf_maybe_flush_mops(eng);
        const WfVal a = wf_val_pack(WF_REG_RBP, flags, ety, lslot + (int32_t)off);
        const WfVal b = wf_val_pack(WF_REG_RBP, flags, ety, rslot_in + (int32_t)off);
        WfVal lane;
        if (is_unary)
        {
            lane = is_int ? wf_emit_i128_unary_cold(eng, kind, a, WF_REG_RAX) : wf_emit_ldouble_neg_cold(eng, a);
        }
        else
        {
            lane = is_int ? wf_emit_i128_binop_cold(eng, kind, a, b, WF_REG_RAX) : wf_emit_ldouble_binop_cold(eng, kind, a, b, WF_REG_RAX);
        }
        wf_emit_xmm_mem16_cold(eng, false, 0u, WF_REG_RBP, wf_val_disp(lane));
        wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, rslot + (int32_t)off);
    }
    return wf_val_pack(WF_REG_RBP, flags, vty, rslot);
}

// ++v or --v (is_post false) and v++ or v-- on a vector, a GNU C extension that gcc has and clang refuses in C (#6038):
// v = v + 1 or v - 1 in every lane. The result is v, or for a postfix one its old value. A target address in a register
// waits in a stack slot, since the broadcast of the 1 takes RAX.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_incdec_cold(WfEngine* eng, WfVal lv, bool is_inc, bool is_post)
{
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(lv));
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const bool in_reg = !wf_val_is_stack(lv);
    const uint8_t lbase = in_reg ? wf_val_reg(lv) : WF_REG_RBP;
    const int32_t ldisp = wf_val_disp(lv);
    const int32_t old_slot = wf_vec_alloc_slot_cold(eng, sz);
    int32_t addr_slot = 0;
    if (in_reg)
    {
        eng->fn_next_slot -= 8;
        addr_slot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, lbase, WF_REG_RBP, 0u, 0u, addr_slot));
    }
    wf_emit_rep_movsb_cold(eng, WF_REG_RBP, old_slot, lbase, ldisp, sz);
    const WfVal old = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, old_slot);
    const WfVal one = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 1);
    const WfVal r = wf_emit_vec_binop_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, old, one);
    if (in_reg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, lbase, WF_REG_RBP, 0u, 0u, addr_slot));
    }
    wf_emit_rep_movsb_cold(eng, lbase, ldisp, WF_REG_RBP, wf_val_disp(r), sz);
    return is_post ? old : lv;
}

// -v, ~v or +v.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_unary_cold(WfEngine* eng, uint8_t kind, WfVal rhs)
{
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
    const uint32_t sz = wf_type_byte_size(eng, rty);
    const uint32_t ety = wf_vec_elem_ty(eng, rty);
    const uint32_t esz_log2 = wf_ty_size_log2(ety);
    const bool is_flt = wf_ty_is_float(ety);
    const int32_t sslot = wf_vec_val_to_slot_cold(eng, rhs, rty);
    WfVal result;
    if (kind == WF_TOK_MINUS && wf_vec_elem_is_wide(eng, ety))
    {
        result = wf_emit_vec_wide_cold(eng, kind, true, rty, sslot, sslot);
    }
    else
    {
        const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
        const uint32_t step = sz < 16u ? sz : 16u;
        if (kind == WF_TOK_MINUS && is_flt)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
            if (esz_log2 == 3u)
            {
                wf_emit_movabs_i64_cold(eng, WF_REG_RAX, UINT64_C(0x8000000000000000));
                wf_emit_xmm_mov_gp_cold(eng, true, true, 1u, WF_REG_RAX);
                static const uint8_t dup[4] = { 0x66u, 0x0Fu, 0x6Cu, 0xC9u }; // punpcklqdq xmm1, xmm1
                wf_emit_raw_cold(eng, dup, 4u);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)UINT32_C(0x80000000)));
                wf_emit_xmm_mov_gp_cold(eng, true, false, 1u, WF_REG_RAX);
                static const uint8_t bcast[5] = { 0x66u, 0x0Fu, 0x70u, 0xC9u, 0x00u }; // pshufd xmm1, xmm1, 0
                wf_emit_raw_cold(eng, bcast, 5u);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
        }
        for (uint32_t off = 0u; off < sz; off += step)
        {
            wf_emit_vec_mem_cold(eng, false, step, 0u, WF_REG_RBP, sslot + (int32_t)off);
            if (kind == WF_TOK_BITNOT)
            {
                static const uint8_t inv[8] = { 0x66u, 0x0Fu, 0x76u, 0xC9u, 0x66u, 0x0Fu, 0xEFu, 0xC1u };
                wf_emit_raw_cold(eng, inv, 8u);
            }
            else if (kind == WF_TOK_MINUS)
            {
                if (is_flt)
                {
                    static const uint8_t flip[4] = { 0x66u, 0x0Fu, 0xEFu, 0xC1u }; // pxor xmm0, xmm1 (sign mask)
                    wf_emit_raw_cold(eng, flip, 4u);
                }
                else
                {
                    static const uint8_t z1[4] = { 0x66u, 0x0Fu, 0xEFu, 0xC9u }; // pxor xmm1, xmm1
                    static const uint8_t sub_ops[4] = { 0xF8u, 0xF9u, 0xFAu, 0xFBu };
                    const uint8_t sub[8] = { 0x66u, 0x0Fu, sub_ops[esz_log2 & 3u], 0xC8u, 0x66u, 0x0Fu, 0x6Fu, 0xC1u };
                    wf_emit_raw_cold(eng, z1, 4u);
                    wf_emit_raw_cold(eng, sub, 8u);
                }
            }
            wf_emit_vec_mem_cold(eng, true, step, 0u, WF_REG_RBP, rslot + (int32_t)off);
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, rslot);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_vec_load_elem_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t ety, uint8_t dst)
{
    uint32_t sz = 2u;
    const uint32_t op = wf_load_op_for_type(ety, &sz);
    wf_emit_mop_fast(eng, wf_mop_pack(op, sz, dst, base, 0u, 0u, disp));
    const uint32_t s = wf_ty_size_log2(ety);
    const bool uns = (ety & BUSTER_WF_TY_UNSIGNED) != 0u;
    if (!uns)
    {
        if (s == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSX8_RR, 3u, dst, dst, 0u, 0u, 0));
        }
        else if (s == 1u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSX16_RR, 3u, dst, dst, 0u, 0u, 0));
        }
        else if (s == 2u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, dst, dst, 0u, 0u, 0));
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_vec_store_elem_cold(WfEngine* eng, uint8_t base, int32_t disp, uint32_t ety, uint8_t src)
{
    uint32_t sz = 2u;
    const uint32_t op = wf_store_op_for_type(ety, &sz);
    wf_emit_mop_fast(eng, wf_mop_pack(op, sz, src, base, 0u, 0u, disp));
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_int_mul_cold(WfEngine* eng, uint32_t vty, int32_t lslot, int32_t rslot_in, int32_t rslot)
{
    const uint32_t ety = wf_vec_elem_ty(eng, vty);
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const uint32_t esz = UINT32_C(1) << wf_ty_size_log2(ety);
    const uint32_t count = sz / esz;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, lslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R9, WF_REG_RBP, 0u, 0u, rslot_in));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, rslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, (int32_t)count));
    const uint32_t lbl_loop = eng->label_count++;
    const uint32_t lbl_done = eng->label_count++;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_loop));
    wf_vec_load_elem_cold(eng, WF_REG_R8, 0, ety, WF_REG_RAX);
    wf_vec_load_elem_cold(eng, WF_REG_R9, 0, ety, WF_REG_R11);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RR, 3u, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
    wf_vec_store_elem_cold(eng, WF_REG_R10, 0, ety, WF_REG_RAX);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R8, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R9, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R10, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 2u, WF_REG_RCX, 0u, 0u, 0u, 1));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_loop));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, rslot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_int_divmod_cold(WfEngine* eng, uint32_t vty, int32_t lslot, int32_t rslot_in, int32_t rslot, bool is_rem)
{
    const uint32_t ety = wf_vec_elem_ty(eng, vty);
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const uint32_t esz_log2 = wf_ty_size_log2(ety);
    const uint32_t esz = UINT32_C(1) << esz_log2;
    const uint32_t count = sz / esz;
    const uint32_t rsz = esz_log2 == 3u ? 3u : 2u;
    const bool is_uns = (ety & BUSTER_WF_TY_UNSIGNED) != 0u;
    const uint32_t dop = is_uns ? WF_MOP_XOR_DIV : WF_MOP_CDQ_IDIV;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, lslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R9, WF_REG_RBP, 0u, 0u, rslot_in));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, rslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, (int32_t)count));
    const uint32_t lbl_loop = eng->label_count++;
    const uint32_t lbl_done = eng->label_count++;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_loop));
    wf_vec_load_elem_cold(eng, WF_REG_R8, 0, ety, WF_REG_RAX);
    wf_vec_load_elem_cold(eng, WF_REG_R9, 0, ety, WF_REG_R11);
    wf_emit_mop_fast(eng, wf_mop_pack(dop, rsz, 0u, WF_REG_R11, 0u, 0u, 0));
    wf_vec_store_elem_cold(eng, WF_REG_R10, 0, ety, is_rem ? WF_REG_RDX : WF_REG_RAX);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R8, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R9, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R10, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 2u, WF_REG_RCX, 0u, 0u, 0u, 1));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_loop));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RDX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, rslot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_int_shift_cold(WfEngine* eng, uint32_t vty, int32_t lslot, int32_t rslot_in, int32_t rslot, uint8_t kind)
{
    const uint32_t ety = wf_vec_elem_ty(eng, vty);
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const uint32_t esz_log2 = wf_ty_size_log2(ety);
    const uint32_t esz = UINT32_C(1) << esz_log2;
    const uint32_t count = sz / esz;
    const bool is_uns = (ety & BUSTER_WF_TY_UNSIGNED) != 0u;
    const uint32_t sh_op = kind == WF_TOK_SHL ? WF_MOP_SHL_CL : (is_uns ? WF_MOP_SHR_CL : WF_MOP_SAR_CL);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, lslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R9, WF_REG_RBP, 0u, 0u, rslot_in));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, rslot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)count));
    const uint32_t lbl_loop = eng->label_count++;
    const uint32_t lbl_done = eng->label_count++;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_loop));
    wf_vec_load_elem_cold(eng, WF_REG_R8, 0, ety, WF_REG_RAX);
    wf_vec_load_elem_cold(eng, WF_REG_R9, 0, ety, WF_REG_RCX);
    wf_emit_mop_fast(eng, wf_mop_pack(sh_op, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_vec_store_elem_cold(eng, WF_REG_R10, 0, ety, WF_REG_RAX);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R8, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R9, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_R10, 0u, 0u, 0u, (int32_t)esz));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 2u, WF_REG_R11, 0u, 0u, 0u, 1));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_loop));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R11, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RCX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R10, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R9, 0u, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_R8, 0u, 0u, 0u, 0));
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, rslot);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_vec_binop_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs)
{
    WfVal result;
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
    const uint32_t vty = wf_ty_is_vector(eng, lty) ? lty : rty;
    const uint32_t sz = wf_type_byte_size(eng, vty);
    const uint32_t ety = wf_vec_elem_ty(eng, vty);
    const uint32_t esz_log2 = wf_ty_size_log2(ety);
    const bool is_flt = wf_ty_is_float(ety);
    const bool is_uns = (ety & BUSTER_WF_TY_UNSIGNED) != 0u;
    const bool is_cmp = kind >= WF_TOK_EQ && kind <= WF_TOK_GE;
    const bool is_wide = wf_vec_elem_is_wide(eng, ety);
    const uint32_t res_vty = (is_cmp && !is_wide) ? wf_vec_cmp_result_type_cold(eng, vty) : vty;
    const int32_t lslot = wf_vec_val_to_slot_cold(eng, lhs, vty);

    // Unsupported wider lanes are refused before any shift or comparison lowering.
    if (is_wide && (kind == WF_TOK_SHL || kind == WF_TOK_SHR))
    {
        wf_fail_cold(eng, "vector shift of this element type is not supported");
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, lslot);
    }
    else if (is_wide && is_cmp)
    {
        wf_fail_cold(eng, "vector comparison of this element type is not supported");
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, lslot);
    }
    // Shifts with byte lanes, signed 64-bit arithmetic right shifts and per-lane vector counts use a scalar loop.
    else if (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
    {
        const bool r_is_vec = wf_ty_is_vector(eng, rty);
        if (r_is_vec || esz_log2 == 0u || (kind == WF_TOK_SHR && !is_uns && esz_log2 == 3u))
        {
            const int32_t rslot_in = wf_vec_val_to_slot_cold(eng, rhs, vty);
            const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
            result = wf_emit_vec_int_shift_cold(eng, vty, lslot, rslot_in, rslot, kind);
        }
        else
        {
            // Scalar count for 16/32-bit lanes and 64-bit left/unsigned shifts via PSLL/PSRL/PSRA.
            wf_emit_load_lval(eng, rhs, WF_REG_RAX);
            wf_emit_xmm_mov_gp_cold(eng, true, false, 2u, WF_REG_RAX); // xmm2 = count
            const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
            const uint32_t step = sz < 16u ? sz : 16u;
            for (uint32_t off = 0u; off < sz; off += step)
            {
                wf_emit_vec_mem_cold(eng, false, step, 0u, WF_REG_RBP, lslot + (int32_t)off);
                uint8_t op = 0xF2u; // pslld
                if (kind == WF_TOK_SHL)
                {
                    op = esz_log2 == 1u ? 0xF1u : (esz_log2 == 3u ? 0xF3u : 0xF2u);
                }
                else if (is_uns)
                {
                    op = esz_log2 == 1u ? 0xD1u : (esz_log2 == 3u ? 0xD3u : 0xD2u);
                }
                else
                {
                    op = esz_log2 == 1u ? 0xE1u : 0xE2u;
                }
                const uint8_t sh[4] = { 0x66u, 0x0Fu, op, 0xC2u };
                wf_emit_raw_cold(eng, sh, 4u);
                wf_emit_vec_mem_cold(eng, true, step, 0u, WF_REG_RBP, rslot + (int32_t)off);
            }
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, rslot);
        }
    }
    else if ((kind == WF_TOK_STAR || kind == WF_TOK_SLASH || kind == WF_TOK_PERCENT) && !is_flt &&
             (wf_ty_is_i128(ety) || wf_ty_is_ldouble(ety)))
    {
        if (kind == WF_TOK_STAR)
        {
            wf_fail_cold(eng, "vector multiplication of this element type is not supported");
        }
        else if (kind == WF_TOK_SLASH)
        {
            wf_fail_cold(eng, "vector division of this element type is not supported");
        }
        else
        {
            wf_fail_cold(eng, "vector remainder of this element type is not supported");
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, lslot);
    }
    else if (kind == WF_TOK_PERCENT && is_flt)
    {
        wf_fail_cold(eng, "vector remainder of floating-point element type is not supported");
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, lslot);
    }
    else if ((kind == WF_TOK_SLASH || kind == WF_TOK_PERCENT) && !is_flt)
    {
        const int32_t rslot_in = wf_vec_val_to_slot_cold(eng, rhs, vty);
        const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
        result = wf_emit_vec_int_divmod_cold(eng, vty, lslot, rslot_in, rslot, kind == WF_TOK_PERCENT);
    }
    else if (is_wide && (kind == WF_TOK_PLUS || kind == WF_TOK_MINUS))
    {
        result = wf_emit_vec_wide_cold(eng, kind, false, vty, lslot, wf_vec_val_to_slot_cold(eng, rhs, vty));
    }
    else if (kind == WF_TOK_STAR && !is_flt && esz_log2 != 1u && esz_log2 != 2u)
    {
        const int32_t rslot_in = wf_vec_val_to_slot_cold(eng, rhs, vty);
        const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
        result = wf_emit_vec_int_mul_cold(eng, vty, lslot, rslot_in, rslot);
    }
    else
    {
        const int32_t rslot_in = wf_vec_val_to_slot_cold(eng, rhs, vty);
        const int32_t rslot = wf_vec_alloc_slot_cold(eng, sz);
        const uint32_t step = sz < 16u ? sz : 16u;
        for (uint32_t off = 0u; off < sz; off += step)
        {
            wf_maybe_flush_mops(eng);
            const bool swap_cmp = is_flt ? (kind == WF_TOK_GT || kind == WF_TOK_GE) : (kind == WF_TOK_LT || kind == WF_TOK_GE);
            wf_emit_vec_mem_cold(eng, false, step, swap_cmp ? 1u : 0u, WF_REG_RBP, lslot + (int32_t)off);
            wf_emit_vec_mem_cold(eng, false, step, swap_cmp ? 0u : 1u, WF_REG_RBP, rslot_in + (int32_t)off);
            if (kind == WF_TOK_AMP)
            {
                static const uint8_t b[4] = { 0x66u, 0x0Fu, 0xDBu, 0xC1u };
                wf_emit_raw_cold(eng, b, 4u);
            }
            else if (kind == WF_TOK_BITOR)
            {
                static const uint8_t b[4] = { 0x66u, 0x0Fu, 0xEBu, 0xC1u };
                wf_emit_raw_cold(eng, b, 4u);
            }
            else if (kind == WF_TOK_BITXOR)
            {
                static const uint8_t b[4] = { 0x66u, 0x0Fu, 0xEFu, 0xC1u };
                wf_emit_raw_cold(eng, b, 4u);
            }
            else if (kind == WF_TOK_PLUS)
            {
                if (is_flt)
                {
                    if (esz_log2 == 3u)
                    {
                        static const uint8_t b[4] = { 0x66u, 0x0Fu, 0x58u, 0xC1u };
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    else
                    {
                        static const uint8_t b[3] = { 0x0Fu, 0x58u, 0xC1u };
                        wf_emit_raw_cold(eng, b, 3u);
                    }
                }
                else
                {
                    static const uint8_t ops[4] = { 0xFCu, 0xFDu, 0xFEu, 0xD4u };
                    const uint8_t b[4] = { 0x66u, 0x0Fu, ops[esz_log2 & 3u], 0xC1u };
                    wf_emit_raw_cold(eng, b, 4u);
                }
            }
            else if (kind == WF_TOK_MINUS)
            {
                if (is_flt)
                {
                    if (esz_log2 == 3u)
                    {
                        static const uint8_t b[4] = { 0x66u, 0x0Fu, 0x5Cu, 0xC1u };
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    else
                    {
                        static const uint8_t b[3] = { 0x0Fu, 0x5Cu, 0xC1u };
                        wf_emit_raw_cold(eng, b, 3u);
                    }
                }
                else
                {
                    static const uint8_t ops[4] = { 0xF8u, 0xF9u, 0xFAu, 0xFBu };
                    const uint8_t b[4] = { 0x66u, 0x0Fu, ops[esz_log2 & 3u], 0xC1u };
                    wf_emit_raw_cold(eng, b, 4u);
                }
            }
            else if (kind == WF_TOK_STAR)
            {
                if (is_flt)
                {
                    if (esz_log2 == 3u)
                    {
                        static const uint8_t b[4] = { 0x66u, 0x0Fu, 0x59u, 0xC1u };
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    else
                    {
                        static const uint8_t b[3] = { 0x0Fu, 0x59u, 0xC1u };
                        wf_emit_raw_cold(eng, b, 3u);
                    }
                }
                else if (esz_log2 == 1u)
                {
                    static const uint8_t b[4] = { 0x66u, 0x0Fu, 0xD5u, 0xC1u }; // pmullw
                    wf_emit_raw_cold(eng, b, 4u);
                }
                else
                {
                    // pmulld is SSE4.1 (#5981): the even and the odd lanes' 64-bit products, then their low halves.
                    static const uint8_t b[36] = {
                        0x66u, 0x0Fu, 0x6Fu, 0xD0u,        // movdqa xmm2, xmm0
                        0x66u, 0x0Fu, 0xF4u, 0xC1u,        // pmuludq xmm0, xmm1
                        0x66u, 0x0Fu, 0x73u, 0xD2u, 0x20u, // psrlq xmm2, 32
                        0x66u, 0x0Fu, 0x73u, 0xD1u, 0x20u, // psrlq xmm1, 32
                        0x66u, 0x0Fu, 0xF4u, 0xCAu,        // pmuludq xmm1, xmm2
                        0x66u, 0x0Fu, 0x70u, 0xC0u, 0x08u, // pshufd xmm0, xmm0, 0x08
                        0x66u, 0x0Fu, 0x70u, 0xC9u, 0x08u, // pshufd xmm1, xmm1, 0x08
                        0x66u, 0x0Fu, 0x62u, 0xC1u,        // punpckldq xmm0, xmm1
                    };
                    wf_emit_raw_cold(eng, b, 36u);
                }
            }
            else if (kind == WF_TOK_SLASH && is_flt)
            {
                if (esz_log2 == 3u)
                {
                    if (step == 8u)
                    {
                        static const uint8_t b[4] = { 0xF2u, 0x0Fu, 0x5Eu, 0xC1u }; // divsd
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    else
                    {
                        static const uint8_t b[4] = { 0x66u, 0x0Fu, 0x5Eu, 0xC1u }; // divpd
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                }
                else if (step == 4u)
                {
                    static const uint8_t b[4] = { 0xF3u, 0x0Fu, 0x5Eu, 0xC1u }; // divss
                    wf_emit_raw_cold(eng, b, 4u);
                }
                else if (step == 8u)
                {
                    // Two floats in the low 64 bits: duplicate that half so divps sees present lanes, not 0/0.
                    static const uint8_t dup0[4] = { 0x66u, 0x0Fu, 0x14u, 0xC0u }; // unpcklpd xmm0, xmm0
                    static const uint8_t dup1[4] = { 0x66u, 0x0Fu, 0x14u, 0xC9u }; // unpcklpd xmm1, xmm1
                    static const uint8_t b[3] = { 0x0Fu, 0x5Eu, 0xC1u }; // divps
                    wf_emit_raw_cold(eng, dup0, 4u);
                    wf_emit_raw_cold(eng, dup1, 4u);
                    wf_emit_raw_cold(eng, b, 3u);
                }
                else
                {
                    static const uint8_t b[3] = { 0x0Fu, 0x5Eu, 0xC1u }; // divps
                    wf_emit_raw_cold(eng, b, 3u);
                }
            }
            else if (kind == WF_TOK_EQ || kind == WF_TOK_NE)
            {
                if (is_flt)
                {
                    const uint8_t imm = kind == WF_TOK_EQ ? 0u : 4u;
                    if (esz_log2 == 3u)
                    {
                        const uint8_t b[5] = { 0x66u, 0x0Fu, 0xC2u, 0xC1u, imm }; // cmppd
                        wf_emit_raw_cold(eng, b, 5u);
                    }
                    else
                    {
                        const uint8_t b[4] = { 0x0Fu, 0xC2u, 0xC1u, imm }; // cmpps
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                }
                else
                {
                    if (esz_log2 == 3u)
                    {
                        // pcmpeqq is SSE4.1 (#5981): both halves of a lane have to be equal.
                        static const uint8_t b[13] = {
                            0x66u, 0x0Fu, 0x76u, 0xC1u,        // pcmpeqd xmm0, xmm1
                            0x66u, 0x0Fu, 0x70u, 0xC8u, 0xB1u, // pshufd xmm1, xmm0, 0xB1
                            0x66u, 0x0Fu, 0xDBu, 0xC1u,        // pand xmm0, xmm1
                        };
                        wf_emit_raw_cold(eng, b, 13u);
                    }
                    else
                    {
                        static const uint8_t ops[3] = { 0x74u, 0x75u, 0x76u };
                        const uint8_t b[4] = { 0x66u, 0x0Fu, ops[esz_log2], 0xC1u };
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    if (kind == WF_TOK_NE)
                    {
                        static const uint8_t inv[8] = { 0x66u, 0x0Fu, 0x76u, 0xD2u, 0x66u, 0x0Fu, 0xEFu, 0xC2u };
                        wf_emit_raw_cold(eng, inv, 8u);
                    }
                }
            }
            else if (kind == WF_TOK_GT || kind == WF_TOK_LT || kind == WF_TOK_GE || kind == WF_TOK_LE)
            {
                if (is_flt)
                {
                    const uint8_t imm = (kind == WF_TOK_LT || kind == WF_TOK_GT) ? 1u : 2u;
                    if (esz_log2 == 3u)
                    {
                        const uint8_t b[5] = { 0x66u, 0x0Fu, 0xC2u, 0xC1u, imm }; // cmppd
                        wf_emit_raw_cold(eng, b, 5u);
                    }
                    else
                    {
                        const uint8_t b[4] = { 0x0Fu, 0xC2u, 0xC1u, imm }; // cmpps
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                }
                else
                {
                    if (is_uns)
                    {
                        if (esz_log2 == 3u)
                        {
                            wf_emit_movabs_i64_cold(eng, WF_REG_RAX, UINT64_C(0x8000000000000000));
                            wf_emit_xmm_mov_gp_cold(eng, true, true, 2u, WF_REG_RAX);
                            static const uint8_t spl[13] = { 0x66u, 0x0Fu, 0x70u, 0xD2u, 0x44u, 0x66u, 0x0Fu, 0xEFu, 0xC2u, 0x66u, 0x0Fu, 0xEFu, 0xCAu };
                            wf_emit_raw_cold(eng, spl, 13u);
                        }
                        else
                        {
                            const uint32_t sm = esz_log2 == 0u ? 0x80808080u : (esz_log2 == 1u ? 0x80008000u : 0x80000000u);
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)sm));
                            wf_emit_xmm_mov_gp_cold(eng, true, false, 2u, WF_REG_RAX);
                            static const uint8_t spl[13] = { 0x66u, 0x0Fu, 0x70u, 0xD2u, 0x00u, 0x66u, 0x0Fu, 0xEFu, 0xC2u, 0x66u, 0x0Fu, 0xEFu, 0xCAu };
                            wf_emit_raw_cold(eng, spl, 13u);
                        }
                    }
                    if (esz_log2 == 3u)
                    {
                        // pcmpgtq is SSE4.2 (#5981): a lane's high halves decide unless they are equal, and then b - a's
                        // high half is the borrow of its low halves, all ones where a > b.
                        static const uint8_t b[33] = {
                            0x66u, 0x0Fu, 0x6Fu, 0xD1u,        // movdqa xmm2, xmm1
                            0x66u, 0x0Fu, 0xFBu, 0xD0u,        // psubq xmm2, xmm0
                            0x66u, 0x0Fu, 0x6Fu, 0xD8u,        // movdqa xmm3, xmm0
                            0x66u, 0x0Fu, 0x76u, 0xD9u,        // pcmpeqd xmm3, xmm1
                            0x66u, 0x0Fu, 0xDBu, 0xD3u,        // pand xmm2, xmm3
                            0x66u, 0x0Fu, 0x66u, 0xC1u,        // pcmpgtd xmm0, xmm1
                            0x66u, 0x0Fu, 0xEBu, 0xC2u,        // por xmm0, xmm2
                            0x66u, 0x0Fu, 0x70u, 0xC0u, 0xF5u, // pshufd xmm0, xmm0, 0xF5
                        };
                        wf_emit_raw_cold(eng, b, 33u);
                    }
                    else
                    {
                        static const uint8_t ops[3] = { 0x64u, 0x65u, 0x66u };
                        const uint8_t b[4] = { 0x66u, 0x0Fu, ops[esz_log2], 0xC1u };
                        wf_emit_raw_cold(eng, b, 4u);
                    }
                    if (kind == WF_TOK_GE || kind == WF_TOK_LE)
                    {
                        static const uint8_t inv[8] = { 0x66u, 0x0Fu, 0x76u, 0xD2u, 0x66u, 0x0Fu, 0xEFu, 0xC2u };
                        wf_emit_raw_cold(eng, inv, 8u);
                    }
                }
            }
            wf_emit_vec_mem_cold(eng, true, step, 0u, WF_REG_RBP, rslot + (int32_t)off);
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, res_vty, rslot);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Complex arithmetic (#5562)
// ---------------------------------------------------------------------------
// A complex value is an aggregate in memory: the real part at offset 0 and the imaginary part one element later.
// Every operation reads its operands' parts from memory, computes in xmm0-xmm3 or on the x87 stack and writes a
// fresh 16-byte-aligned frame slot, so it clobbers no general register but R11 (and the registers a conversion of a
// real operand or a run-time library call uses, which save and restore them). Element kinds: 0 float, 1 double,
// 2 long double. Multiplication and division of two complex values call libgcc's __mul?c3/__div?c3, as clang -O0 does.

// The element kind of a real floating type or of a complex type's element.
static inline uint32_t wf_cx_kind(uint32_t ety)
{
    const uint32_t s = ety & 3u;
    return s == 1u ? 2u : (s == 3u ? 1u : 0u);
}

static inline uint32_t wf_cx_kind_size(uint32_t kind)
{
    return kind == 2u ? 16u : (kind == 1u ? 8u : 4u);
}

static inline uint32_t wf_cx_kind_ty(uint32_t kind)
{
    return kind == 2u ? wf_ty_ldouble() : wf_ty_float(kind == 1u);
}

// The element kind of a real operand's type in the usual arithmetic conversions with a complex operand. There is no
// complex binary128 type, so a binary128 operand is refused rather than rounded to long double (#5600).
static inline uint32_t wf_cx_real_kind(WfEngine* eng, uint32_t ty)
{
    uint32_t result = 0u;
    if (BUSTER_UNLIKELY(wf_ty_is_float128(ty)))
    {
        wf_fail_cold(eng, "complex arithmetic with a __float128 operand is not supported");
        result = 2u;
    }
    else if (wf_ty_is_ldouble(ty))
    {
        result = 2u;
    }
    else if (wf_ty_is_f64(ty))
    {
        result = 1u;
    }
    return result;
}

// An SSE scalar instruction with a [base + disp32] operand: prefix (0xF2 double, 0xF3 float, 0x66 or 0), 0F op.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_sse_mem_cold(WfEngine* eng, uint8_t prefix, uint8_t op, uint8_t xmm, uint8_t base, int32_t disp32, int32_t imm)
{
    uint8_t b[16];
    uint32_t n = 0u;
    if (prefix != 0u)
    {
        b[n++] = prefix;
    }
    const uint8_t rex = (uint8_t)(0x40u | (((xmm >> 3) & 1u) << 2) | ((base >> 3) & 1u));
    if (rex != 0x40u)
    {
        b[n++] = rex;
    }
    b[n++] = 0x0Fu;
    b[n++] = op;
    b[n++] = (uint8_t)(0x80u | ((xmm & 7u) << 3) | (base & 7u));
    if ((base & 7u) == 4u)
    {
        b[n++] = 0x24u;
    }
    memcpy(b + n, &disp32, 4u);
    n += 4u;
    if (imm >= 0)
    {
        b[n++] = (uint8_t)imm;
    }
    wf_emit_raw_cold(eng, b, n);
}

// An SSE instruction between xmm0-xmm7: prefix, 0F op, modrm dst, src.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_sse_rr_cold(WfEngine* eng, uint8_t prefix, uint8_t op, uint8_t dst, uint8_t src)
{
    uint8_t b[4];
    uint32_t n = 0u;
    if (prefix != 0u)
    {
        b[n++] = prefix;
    }
    b[n++] = 0x0Fu;
    b[n++] = op;
    b[n++] = (uint8_t)(0xC0u | ((dst & 7u) << 3) | (src & 7u));
    wf_emit_raw_cold(eng, b, n);
}

static inline uint8_t wf_cx_sse_prefix(uint32_t kind)
{
    return kind == 1u ? 0xF2u : 0xF3u;
}

// Pushes a part of the given kind onto the x87 stack (fld m32, m64 or m80).
BUSTER_WF_PRESERVE_COLD
static void wf_cx_x87_load_cold(WfEngine* eng, uint32_t kind, uint8_t base, int32_t disp)
{
    if (kind == 2u)
    {
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, base, disp);
    }
    else
    {
        wf_emit_x87_mem_cold(eng, kind == 1u ? 0xDDu : 0xD9u, 0u, base, disp);
    }
}

// Pops the x87 top into a part of the given kind (fstp m32, m64 or m80; a long double's padding is zeroed first).
BUSTER_WF_PRESERVE_COLD
static void wf_cx_x87_store_cold(WfEngine* eng, uint32_t kind, uint8_t base, int32_t disp)
{
    if (kind == 2u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, base, 0u, 0u, disp + 8));
        wf_emit_x87_mem_cold(eng, 0xDBu, 7u, base, disp);
    }
    else
    {
        wf_emit_x87_mem_cold(eng, kind == 1u ? 0xDDu : 0xD9u, 3u, base, disp);
    }
}

// Copies one part, converting between element kinds through the x87 stack (one correctly rounded store).
BUSTER_WF_PRESERVE_COLD
static void wf_cx_part_copy_cold(WfEngine* eng, uint32_t skind, uint8_t sbase, int32_t sdisp, uint32_t dkind, uint8_t dbase, int32_t ddisp)
{
    if (skind != dkind)
    {
        wf_cx_x87_load_cold(eng, skind, sbase, sdisp);
        wf_cx_x87_store_cold(eng, dkind, dbase, ddisp);
    }
    else if (skind == 2u)
    {
        wf_emit_ldouble_copy_cold(eng, dbase, ddisp, sbase, sdisp);
    }
    else
    {
        const uint32_t sz = skind == 1u ? 3u : 2u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, sz, WF_REG_R11, sbase, 0u, 0u, sdisp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, sz, WF_REG_R11, dbase, 0u, 0u, ddisp));
    }
}

// Stores +0 into a part.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_part_zero_cold(WfEngine* eng, uint32_t kind, uint8_t base, int32_t disp)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    if (kind == 2u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, base, 0u, 0u, disp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, base, 0u, 0u, disp + 8));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, kind == 1u ? 3u : 2u, WF_REG_R11, base, 0u, 0u, disp));
    }
}

// Converts a real value to a real type as wf_emit_cast_cold does, without its complex and aggregate cases, so the
// complex code below never calls back into wf_emit_cast_cold (the no-recursion rule).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_cx_real_cast_cold(WfEngine* eng, WfVal v, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    if (wf_ty_is_ldouble(dst_ty) || wf_ty_is_ldouble(vty))
    {
        result = wf_emit_ldouble_cast_cold(eng, v, dst_ty, dst_reg);
    }
    else if (wf_ty_is_i128(dst_ty) || wf_ty_is_i128(vty))
    {
        result = wf_emit_i128_cast_cold(eng, v, dst_ty, dst_reg);
    }
    else
    {
        result = wf_emit_scalar_cast_cold(eng, v, dst_ty, dst_reg);
    }
    return result;
}

// Converts a real value to the element kind and stores it into a part.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_store_real_cold(WfEngine* eng, WfVal v, uint32_t kind, uint8_t base, int32_t disp)
{
    const uint32_t ety = wf_cx_kind_ty(kind);
    const WfVal cv = wf_cx_real_cast_cold(eng, v, ety, WF_REG_R11);
    if (kind == 2u)
    {
        const uint8_t sbase = wf_val_is_stack(cv) ? WF_REG_RBP : wf_val_reg(cv);
        wf_emit_ldouble_copy_cold(eng, base, disp, sbase, wf_val_disp(cv));
    }
    else
    {
        wf_emit_load_lval(eng, cv, WF_REG_R11);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, kind == 1u ? 3u : 2u, WF_REG_R11, base, 0u, 0u, disp));
    }
}

// A complex value or a real value as a frame slot of complex type of the given element kind. A complex value already
// in a frame slot of that kind is used in place.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_cx_to_slot_cold(WfEngine* eng, WfVal v, uint32_t kind)
{
    int32_t result;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    const uint32_t esz = wf_cx_kind_size(kind);
    if (wf_ty_is_complex(eng, vty))
    {
        const uint32_t skind = wf_cx_kind(wf_complex_elem_ty(eng, vty));
        if (wf_val_is_stack(v) && skind == kind)
        {
            result = wf_val_disp(v);
        }
        else
        {
            const uint8_t sbase = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
            const int32_t sdisp = wf_val_disp(v);
            const uint32_t sesz = wf_cx_kind_size(skind);
            result = wf_vec_alloc_slot_cold(eng, esz * 2u);
            wf_cx_part_copy_cold(eng, skind, sbase, sdisp, kind, WF_REG_RBP, result);
            wf_cx_part_copy_cold(eng, skind, sbase, sdisp + (int32_t)sesz, kind, WF_REG_RBP, result + (int32_t)esz);
        }
    }
    else
    {
        result = wf_vec_alloc_slot_cold(eng, esz * 2u);
        wf_cx_store_real_cold(eng, v, kind, WF_REG_RBP, result);
        wf_cx_part_zero_cold(eng, kind, WF_REG_RBP, result + (int32_t)esz);
    }
    return result;
}

// Converts a value to a complex type (C17 6.3.1.6, 6.3.1.7): the parts of a complex value, or a real value and +0.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_cx_convert_cold(WfEngine* eng, WfVal v, uint32_t cty)
{
    const uint32_t kind = wf_cx_kind(wf_complex_elem_ty(eng, cty));
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    WfVal result;
    if (wf_ty_is_complex(eng, vty) && wf_cx_kind(wf_complex_elem_ty(eng, vty)) == kind)
    {
        result = wf_val_pack(wf_val_reg(v), (uint32_t)(v & 0xf0u), cty, wf_val_disp(v));
    }
    else if (BUSTER_UNLIKELY((vty & BUSTER_WF_TY_PTR_MASK) == 0u && (vty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u &&
                             !wf_ty_is_complex(eng, vty) && wf_cast_invalid_cold(eng, vty, wf_cx_kind_ty(kind))))
    {
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, wf_vec_alloc_slot_cold(eng, wf_cx_kind_size(kind) * 2u));
    }
    else
    {
        const int32_t slot = wf_cx_to_slot_cold(eng, v, kind);
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, slot);
    }
    return result;
}

// One part of a complex value as an lvalue of its element type.
static inline WfVal wf_cx_part_val(const WfEngine* eng, WfVal v, bool imag)
{
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    const uint32_t ety = wf_complex_elem_ty(eng, vty);
    const int32_t off = imag ? (int32_t)wf_cx_kind_size(wf_cx_kind(ety)) : 0;
    const uint32_t flags = BUSTER_WF_VAL_LVAL | (wf_val_is_stack(v) ? BUSTER_WF_VAL_STACK : 0u);
    return wf_val_pack(wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), flags, ety, wf_val_disp(v) + off);
}

// GNU's `__real__` and `__imag__` (#5562): of a complex value, the addressed part as an lvalue of its element type;
// of an ordinary arithmetic value, the value itself or a +0 of its type; of a pointer or aggregate, a diagnostic.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_part_cold(WfEngine* eng, bool imag, WfVal v)
{
    WfVal result;
    const uint32_t ty = wf_ty_strip_bitfield(wf_val_type(v));
    if (wf_ty_is_complex(eng, ty))
    {
        result = wf_cx_part_val(eng, v, imag);
    }
    else if ((ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == 0u)
    {
        if (!imag)
        {
            result = v;
        }
        else if (wf_ty_is_ldouble(ty) || wf_ty_is_i128(ty))
        {
            const int32_t slot = wf_val_is_lval(v) ? wf_copy_struct_to_slot_warm(eng, v, 16u) : wf_vec_alloc_slot_cold(eng, 16u);
            wf_cx_part_zero_cold(eng, 2u, WF_REG_RBP, slot);
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
        }
        else
        {
            // Nothing is left of a real operand's value, but an object is read, as it may be volatile (#6230).
            if (wf_val_is_lval(v))
            {
                wf_emit_load_lval(eng, v, WF_REG_R11);
            }
            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ty, 0);
        }
    }
    else
    {
        wf_fail_cold(eng, "invalid operand to __real__ or __imag__");
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    }
    return result;
}

// Whether a complex value is nonzero (either part compares unequal to 0, NaN included), as an int in dst_reg.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_cx_truth_cold(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    const uint32_t kind = wf_cx_kind(wf_complex_elem_ty(eng, vty));
    const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
    const int32_t disp = wf_val_disp(v);
    const int32_t esz = (int32_t)wf_cx_kind_size(kind);
    if (kind == 2u)
    {
        // Per part: fldz; fldt part; fucomip st(0), st(1); fstp st(0); setne and setp into frame bytes (which keep
        // the flags), then the four bytes' union.
        static const uint8_t fldz[2] = { 0xD9u, 0xEEu };
        static const uint8_t cmp_pop[4] = { 0xDFu, 0xE9u, 0xDDu, 0xD8u };
        const int32_t tslot = wf_vec_alloc_slot_cold(eng, 16u);
        for (uint32_t part = 0u; part < 2u; part += 1u)
        {
            const int32_t t = tslot + (int32_t)(part * 2u);
            const int32_t t1 = t + 1;
            uint8_t sets[14] = { 0x0Fu, 0x95u, 0x85u, 0u, 0u, 0u, 0u, 0x0Fu, 0x9Au, 0x85u, 0u, 0u, 0u, 0u };
            memcpy(sets + 3, &t, 4u);
            memcpy(sets + 10, &t1, 4u);
            wf_emit_raw_cold(eng, fldz, 2u);
            wf_emit_x87_mem_cold(eng, 0xDBu, 5u, base, disp + (int32_t)part * esz);
            wf_emit_raw_cold(eng, cmp_pop, 4u);
            wf_emit_raw_cold(eng, sets, 14u);
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, tslot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVZX8_RR, 2u, dst_reg, dst_reg, 0u, 0u, 0));
    }
    else
    {
        const uint8_t pfx = wf_cx_sse_prefix(kind);
        wf_cx_sse_rr_cold(eng, 0u, 0x57u, 2u, 2u);                    // xorps xmm2, xmm2
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 0u, base, disp, -1);       // movs xmm0, re
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 1u, base, disp + esz, -1); // movs xmm1, im
        const uint8_t cmp0[5] = { pfx, 0x0Fu, 0xC2u, 0xC2u, 0x04u };  // cmpneqs xmm0, xmm2
        const uint8_t cmp1[5] = { pfx, 0x0Fu, 0xC2u, 0xCAu, 0x04u };  // cmpneqs xmm1, xmm2
        wf_emit_raw_cold(eng, cmp0, 5u);
        wf_emit_raw_cold(eng, cmp1, 5u);
        wf_cx_sse_rr_cold(eng, 0u, 0x56u, 0u, 1u); // orps xmm0, xmm1
        wf_emit_xmm_mov_gp_cold(eng, false, false, 0u, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_reg, 0u, 0u, 0u, 1));
    }
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
}

// Converts a complex value to a real type: its real part (C17 6.3.1.7), or to _Bool whether it is nonzero.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_cx_to_real_cold(WfEngine* eng, WfVal v, uint32_t dst_ty, uint8_t dst_reg)
{
    WfVal result;
    if (wf_ty_is_bool(dst_ty))
    {
        (void)wf_cx_truth_cold(eng, v, dst_reg);
        result = wf_val_pack(dst_reg, 0u, dst_ty, 0);
    }
    else
    {
        result = wf_cx_real_cast_cold(eng, wf_cx_part_val(eng, v, false), dst_ty, dst_reg);
    }
    return result;
}

// Calls __mul?c3 or __div?c3 on two complex slots and stores the result into a third.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_libcall_cold(WfEngine* eng, bool is_div, uint32_t kind, int32_t lslot, int32_t rslot, int32_t dslot)
{
    static const char* const names[2][3] = {
        { "__mulsc3", "__muldc3", "__mulxc3" },
        { "__divsc3", "__divdc3", "__divxc3" },
    };
    const uint32_t save_mask = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) |
                               (UINT32_C(1) << WF_REG_RDX) | (UINT32_C(1) << WF_REG_RSI) |
                               (UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_R8) |
                               (UINT32_C(1) << WF_REG_R9) | (UINT32_C(1) << WF_REG_R10) |
                               (UINT32_C(1) << WF_REG_R11);
    const int32_t esz = (int32_t)wf_cx_kind_size(kind);
    wf_call_save_regs_cold(eng, save_mask);
    if (kind == 2u)
    {
        // Four long doubles in 16-byte stack slots; the product or quotient returns in st(0) (real) and st(1) (imaginary).
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 64));
        wf_emit_ldouble_copy_cold(eng, WF_REG_RSP, 0, WF_REG_RBP, lslot);
        wf_emit_ldouble_copy_cold(eng, WF_REG_RSP, 16, WF_REG_RBP, lslot + esz);
        wf_emit_ldouble_copy_cold(eng, WF_REG_RSP, 32, WF_REG_RBP, rslot);
        wf_emit_ldouble_copy_cold(eng, WF_REG_RSP, 48, WF_REG_RBP, rslot + esz);
    }
    else
    {
        const uint8_t pfx = wf_cx_sse_prefix(kind);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 0u, WF_REG_RBP, lslot, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 1u, WF_REG_RBP, lslot + esz, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 2u, WF_REG_RBP, rslot, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 3u, WF_REG_RBP, rslot + esz, -1);
    }
    const uint32_t sym_idx = wf_intern_cstr_undef_sym_cold(eng, names[is_div ? 1u : 0u][kind]);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    BUSTER_WF_CENSUS_NOTE_CALL(eng, true);
    if (kind == 2u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 64));
        wf_cx_x87_store_cold(eng, 2u, WF_REG_RBP, dslot);
        wf_cx_x87_store_cold(eng, 2u, WF_REG_RBP, dslot + esz);
    }
    else if (kind == 1u)
    {
        wf_cx_sse_mem_cold(eng, 0xF2u, 0x11u, 0u, WF_REG_RBP, dslot, -1);
        wf_cx_sse_mem_cold(eng, 0xF2u, 0x11u, 1u, WF_REG_RBP, dslot + esz, -1);
    }
    else
    {
        wf_cx_sse_mem_cold(eng, 0xF2u, 0x11u, 0u, WF_REG_RBP, dslot, -1); // movsd stores both packed floats
    }
    wf_call_restore_regs_cold(eng, save_mask);
}

// One part of a result: dst = l op r, l alone (r_skip), or the negation of r (l_skip with op minus) or r alone.
BUSTER_WF_PRESERVE_COLD
static void wf_cx_part_op_cold(WfEngine* eng, uint8_t op, uint32_t kind, int32_t l, bool l_skip, int32_t r, bool r_skip, int32_t d)
{
    if (r_skip)
    {
        wf_cx_part_copy_cold(eng, kind, WF_REG_RBP, l, kind, WF_REG_RBP, d);
    }
    else if (l_skip && op == WF_TOK_PLUS)
    {
        wf_cx_part_copy_cold(eng, kind, WF_REG_RBP, r, kind, WF_REG_RBP, d);
    }
    else if (kind == 2u)
    {
        if (l_skip)
        {
            static const uint8_t fchs[2] = { 0xD9u, 0xE0u };
            wf_cx_x87_load_cold(eng, 2u, WF_REG_RBP, r);
            wf_emit_raw_cold(eng, fchs, 2u);
        }
        else
        {
            uint8_t xop[2] = { 0xDEu, 0xC1u }; // faddp
            if (op == WF_TOK_MINUS)
            {
                xop[1] = 0xE9u; // fsubp: st(1) - st(0)
            }
            else if (op == WF_TOK_STAR)
            {
                xop[1] = 0xC9u;
            }
            else if (op == WF_TOK_SLASH)
            {
                xop[1] = 0xF9u; // fdivp: st(1) / st(0)
            }
            wf_cx_x87_load_cold(eng, 2u, WF_REG_RBP, l);
            wf_cx_x87_load_cold(eng, 2u, WF_REG_RBP, r);
            wf_emit_raw_cold(eng, xop, 2u);
        }
        wf_cx_x87_store_cold(eng, 2u, WF_REG_RBP, d);
    }
    else if (l_skip)
    {
        // The negation flips the sign bit (-x, not 0 - x).
        const uint32_t sz = kind == 1u ? 3u : 2u;
        static const uint8_t btc64[5] = { 0x49u, 0x0Fu, 0xBAu, 0xFBu, 0x3Fu }; // btc r11, 63
        static const uint8_t btc32[5] = { 0x41u, 0x0Fu, 0xBAu, 0xFBu, 0x1Fu }; // btc r11d, 31
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, sz, WF_REG_R11, WF_REG_RBP, 0u, 0u, r));
        wf_emit_raw_cold(eng, kind == 1u ? btc64 : btc32, 5u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, sz, WF_REG_R11, WF_REG_RBP, 0u, 0u, d));
    }
    else
    {
        uint8_t sop = 0x58u;
        if (op == WF_TOK_MINUS)
        {
            sop = 0x5Cu;
        }
        else if (op == WF_TOK_STAR)
        {
            sop = 0x59u;
        }
        else if (op == WF_TOK_SLASH)
        {
            sop = 0x5Eu;
        }
        const uint8_t pfx = wf_cx_sse_prefix(kind);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 0u, WF_REG_RBP, l, -1);
        wf_cx_sse_mem_cold(eng, pfx, sop, 0u, WF_REG_RBP, r, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0x11u, 0u, WF_REG_RBP, d, -1);
    }
}

// Compares two complex slots for == or != (both parts equal), as an int in dst_reg.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_cx_equal_cold(WfEngine* eng, bool is_ne, uint32_t kind, int32_t lslot, int32_t rslot, uint8_t dst_reg)
{
    const int32_t esz = (int32_t)wf_cx_kind_size(kind);
    if (kind == 2u)
    {
        const uint32_t ety = wf_ty_ldouble();
        const uint8_t op = is_ne ? WF_TOK_NE : WF_TOK_EQ;
        const int32_t tslot = wf_vec_alloc_slot_cold(eng, 16u);
        const WfVal lre = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ety, lslot);
        const WfVal rre = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ety, rslot);
        const WfVal lim = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ety, lslot + esz);
        const WfVal rim = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ety, rslot + esz);
        (void)wf_emit_ldouble_binop_cold(eng, op, lre, rre, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, dst_reg, WF_REG_RBP, 0u, 0u, tslot));
        (void)wf_emit_ldouble_binop_cold(eng, op, lim, rim, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(is_ne ? WF_MOP_OR_MEM : WF_MOP_AND_MEM, 2u, dst_reg, WF_REG_RBP, 0u, 0u, tslot));
    }
    else
    {
        const uint8_t pfx = wf_cx_sse_prefix(kind);
        const int32_t pred = is_ne ? 4 : 0;
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 0u, WF_REG_RBP, lslot, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0x10u, 1u, WF_REG_RBP, lslot + esz, -1);
        wf_cx_sse_mem_cold(eng, pfx, 0xC2u, 0u, WF_REG_RBP, rslot, pred);
        wf_cx_sse_mem_cold(eng, pfx, 0xC2u, 1u, WF_REG_RBP, rslot + esz, pred);
        wf_cx_sse_rr_cold(eng, 0u, is_ne ? 0x56u : 0x54u, 0u, 1u); // orps / andps xmm0, xmm1
        wf_emit_xmm_mov_gp_cold(eng, false, false, 0u, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_reg, 0u, 0u, 0u, 1));
    }
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
}

// A binary operator with a complex operand (C17 6.5.5, 6.5.6, 6.5.9; Annex G's real-operand forms, as clang).
#define BUSTER_WF_COMPLEX_OPERATOR_ERROR "invalid operands to a binary operator with a complex operand"

BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_binop_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
    const bool l_cx = wf_ty_is_complex(eng, lty);
    const bool r_cx = wf_ty_is_complex(eng, rty);
    const uint32_t lk = l_cx ? wf_cx_kind(wf_complex_elem_ty(eng, lty)) : wf_cx_real_kind(eng, lty);
    const uint32_t rk = r_cx ? wf_cx_kind(wf_complex_elem_ty(eng, rty)) : wf_cx_real_kind(eng, rty);
    const uint32_t ck = lk > rk ? lk : rk;
    const uint32_t cty = wf_make_complex_type_cold(eng, wf_cx_kind_ty(ck));
    const uint32_t non_arith = BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY;
    const bool arith_ok = (l_cx || (lty & non_arith) == 0u) && (r_cx || (rty & non_arith) == 0u);
    if (!arith_ok || !(kind == WF_TOK_PLUS || kind == WF_TOK_MINUS || kind == WF_TOK_STAR || kind == WF_TOK_SLASH ||
                       kind == WF_TOK_EQ || kind == WF_TOK_NE))
    {
        wf_fail_cold(eng, BUSTER_WF_COMPLEX_OPERATOR_ERROR);
        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        // Complex operands first: copying one reads only through R11, while converting a real operand may use other
        // registers that could hold the complex operand's address.
        int32_t ls = 0;
        int32_t rs = 0;
        if (l_cx)
        {
            ls = wf_cx_to_slot_cold(eng, lhs, ck);
        }
        if (r_cx)
        {
            rs = wf_cx_to_slot_cold(eng, rhs, ck);
        }
        if (!l_cx)
        {
            ls = wf_cx_to_slot_cold(eng, lhs, ck);
        }
        if (!r_cx)
        {
            rs = wf_cx_to_slot_cold(eng, rhs, ck);
        }
        const int32_t esz = (int32_t)wf_cx_kind_size(ck);
        if (kind == WF_TOK_EQ || kind == WF_TOK_NE)
        {
            result = wf_cx_equal_cold(eng, kind == WF_TOK_NE, ck, ls, rs, dst_reg);
        }
        else
        {
            const int32_t ds = wf_vec_alloc_slot_cold(eng, (uint32_t)esz * 2u);
            if (kind == WF_TOK_PLUS || kind == WF_TOK_MINUS)
            {
                wf_cx_part_op_cold(eng, kind, ck, ls, false, rs, false, ds);
                wf_cx_part_op_cold(eng, kind, ck, ls + esz, !l_cx, rs + esz, !r_cx, ds + esz);
            }
            else if (kind == WF_TOK_STAR && l_cx && r_cx)
            {
                wf_cx_libcall_cold(eng, false, ck, ls, rs, ds);
            }
            else if (kind == WF_TOK_STAR)
            {
                // A real factor scales both parts.
                const int32_t real_s = l_cx ? rs : ls;
                const int32_t cx_s = l_cx ? ls : rs;
                wf_cx_part_op_cold(eng, WF_TOK_STAR, ck, cx_s, false, real_s, false, ds);
                wf_cx_part_op_cold(eng, WF_TOK_STAR, ck, cx_s + esz, false, real_s, false, ds + esz);
            }
            else if (!r_cx)
            {
                wf_cx_part_op_cold(eng, WF_TOK_SLASH, ck, ls, false, rs, false, ds);
                wf_cx_part_op_cold(eng, WF_TOK_SLASH, ck, ls + esz, false, rs, false, ds + esz);
            }
            else
            {
                wf_cx_libcall_cold(eng, true, ck, ls, rs, ds);
            }
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, ds);
        }
    }
    return result;
}

// The value a real object takes from an assignment with a complex right operand: the compound operator's complex
// result or the operand itself, converted to the object's real type (into a frame slot, so no register stays live).
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_assign_real_rhs_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty)
{
    WfVal v = rhs;
    if (kind != WF_TOK_ASSIGN)
    {
        uint8_t op = WF_TOK_PERCENT;
        if (kind == WF_TOK_ADD_ASSIGN)
        {
            op = WF_TOK_PLUS;
        }
        else if (kind == WF_TOK_SUB_ASSIGN)
        {
            op = WF_TOK_MINUS;
        }
        else if (kind == WF_TOK_MUL_ASSIGN)
        {
            op = WF_TOK_STAR;
        }
        else if (kind == WF_TOK_DIV_ASSIGN)
        {
            op = WF_TOK_SLASH;
        }
        v = wf_emit_cx_binop_cold(eng, op, lhs, rhs, WF_REG_R11);
    }
    v = wf_emit_cast_cold(eng, v, wf_ty_strip_bitfield(lty), WF_REG_R11);
    if (!wf_ty_is_ldouble(lty) && !wf_ty_is_i128(lty) && (lty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        wf_emit_load_lval(eng, v, WF_REG_R11);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, 16u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot));
        v = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_ty_strip_bitfield(lty), slot);
    }
    return v;
}

// GNU's __builtin_complex(re, im) (glibc's and musl's CMPLX): two real floating operands of one type make the complex
// value of that type, each stored to its part as it is evaluated.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_builtin_complex_cold(WfEngine* eng, uint32_t lparen, uint32_t rparen, uint8_t dst_reg, uint32_t outer_live)
{
    WfVal result;
    const uint32_t comma = wf_find_comma(eng->tile->kind, lparen + 1u, rparen);
    if (comma >= rparen || comma == lparen + 1u || comma + 1u >= rparen)
    {
        wf_fail_cold(eng, "__builtin_complex takes two arguments");
        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        const WfVal re = wf_lower_expr_slice_ex(eng, lparen + 1u, comma, dst_reg, outer_live);
        const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(re));
        const bool real_float = (rty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_FLOAT;
        const uint32_t kind = wf_cx_real_kind(eng, rty);
        const uint32_t esz = wf_cx_kind_size(kind);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, esz * 2u);
        wf_cx_store_real_cold(eng, re, kind, WF_REG_RBP, slot);
        const WfVal im = wf_lower_expr_slice_ex(eng, comma + 1u, rparen, dst_reg, outer_live);
        const uint32_t ity = wf_ty_strip_bitfield(wf_val_type(im));
        if (!real_float || ity != rty)
        {
            wf_fail_cold(eng, BUSTER_WF_COMPLEX_ERROR);
        }
        wf_cx_store_real_cold(eng, im, kind, WF_REG_RBP, slot + (int32_t)esz);
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, wf_make_complex_type_cold(eng, wf_cx_kind_ty(kind)), slot);
    }
    return result;
}

// Captures a real scalar operand's value into a fresh frame slot before the second operand of a relational builtin runs,
// so each argument is evaluated once in order without aliasing or register clobber (#6742). Wide _Atomic operands
// (_Atomic long double, _Atomic __float128, _Atomic __int128) go through wf_emit_atomic_read_cold (__atomic_load)
// before any qualifier removal; <= 8B _Atomic scalars load atomically through wf_emit_load_lval.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_fp_rel_snapshot_cold(WfEngine* eng, WfVal v, uint32_t raw_ty)
{
    WfVal out = v;
    if (BUSTER_UNLIKELY(wf_has_atomic_objects(eng) && wf_val_is_lval(v) && !wf_val_is_imm(v) && wf_ty_is_atomic_wide(raw_ty)))
    {
        out = wf_emit_atomic_read_cold(eng, v);
    }
    else if (!wf_val_is_imm(v))
    {
        const uint32_t plain = wf_ty_strip_atomic(wf_ty_strip_bitfield(raw_ty));
        if (wf_ty_is_ldouble(plain) || wf_ty_is_i128(plain))
        {
            const int32_t slot = wf_i128_alloc_temp_cold(eng);
            const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
            wf_emit_xmm_mem16_cold(eng, false, 0u, base, wf_val_disp(v));
            wf_emit_xmm_mem16_cold(eng, true, 0u, WF_REG_RBP, slot);
            out = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, plain, slot);
        }
        else
        {
            const uint32_t sty = wf_ty_is_bitfield(raw_ty) ? wf_ty_promote_bitfield(raw_ty) : plain;
            wf_emit_load_lval(eng, v, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t slot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot));
            out = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, sty, slot);
        }
    }
    return out;
}

typedef struct WfFpRelDesc WfFpRelDesc;
struct WfFpRelDesc
{
    bool swap;
    uint8_t setcc;
    uint8_t f128_setcc;
    const char* f128_fn;
};

// Common lowering for __builtin_isgreater, isgreaterequal, isless, islessequal, islessgreater and isunordered (#6742):
// evaluates both real operands once, converts to their common real floating type and leaves 0 or 1 in eax without raising
// FE_INVALID on quiet NaNs (ucomis* for float/double, fucomip for x87 long double, __unordtf2-guarded helpers for __float128).
BUSTER_WF_PRESERVE_COLD
static void wf_emit_fp_rel_cold(WfEngine* eng, WfNamedBuiltin which, const uint32_t* as, const uint32_t* ae, uint32_t outer_live)
{
    static const WfFpRelDesc descs[6] = {
        {
            .swap = false,
            .setcc = 0x97u,
            .f128_setcc = 0x9Fu,
            .f128_fn = "__gttf2",
        },
        {
            .swap = false,
            .setcc = 0x93u,
            .f128_setcc = 0x9Du,
            .f128_fn = "__getf2",
        },
        {
            .swap = true,
            .setcc = 0x97u,
            .f128_setcc = 0x9Cu,
            .f128_fn = "__lttf2",
        },
        {
            .swap = true,
            .setcc = 0x93u,
            .f128_setcc = 0x9Eu,
            .f128_fn = "__letf2",
        },
        {
            .swap = false,
            .setcc = 0x95u,
            .f128_setcc = 0x95u,
            .f128_fn = "__eqtf2",
        },
        {
            .swap = false,
            .setcc = 0x9Au,
            .f128_setcc = 0x95u,
            .f128_fn = NULL,
        },
    };
    if (!eng->failed)
    {
        // Keep BUSTER_WF_LIVE_PLACE set so wf_fp_rel_snapshot_cold is the single atomic materialization point for each
        // operand in order (even in discarded calls, where outer_live may carry BUSTER_WF_LIVE_UNUSED).
        const uint32_t arg_live = (outer_live & ~BUSTER_WF_LIVE_UNUSED) | BUSTER_WF_LIVE_PLACE;
        WfVal lhs = wf_lower_expr_slice_ex(eng, as[0], ae[0], WF_REG_RAX, arg_live);
        const uint32_t raw_lty = wf_val_type(lhs);
        if (!eng->failed && wf_ty_is_real_scalar(raw_lty))
        {
            lhs = wf_fp_rel_snapshot_cold(eng, lhs, raw_lty);
        }
        WfVal rhs = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
        if (!eng->failed)
        {
            rhs = wf_lower_expr_slice_ex(eng, as[1], ae[1], WF_REG_RAX, arg_live);
        }
        const uint32_t raw_rty = wf_val_type(rhs);
        if (!eng->failed && !wf_fp_rel_invalid_cold(eng, raw_lty, raw_rty))
        {
            rhs = wf_fp_rel_snapshot_cold(eng, rhs, raw_rty);
            const uint32_t lty = wf_ty_strip_atomic(wf_ty_strip_bitfield(raw_lty));
            const uint32_t rty = wf_ty_strip_atomic(wf_ty_strip_bitfield(raw_rty));
            const uint32_t cty = wf_ty_common(lty, rty);
            const WfFpRelDesc desc = descs[which - WF_BUILTIN_ISGREATER];
            if (wf_ty_is_float128(cty))
            {
                const WfVal cl = wf_ty_is_float128(lty) ? lhs : wf_emit_f128_cast_cold(eng, lhs, cty, WF_REG_RAX);
                const WfVal cr = wf_ty_is_float128(rty) ? rhs : wf_emit_f128_cast_cold(eng, rhs, cty, WF_REG_RCX);
                const int32_t lslot = wf_val_disp(cl);
                const int32_t rslot = wf_val_disp(cr);
                wf_call_save_regs_cold(eng, BUSTER_WF_F128_SAVE_MASK);
                wf_emit_xmm_mem16_cold(eng, false, 0u, WF_REG_RBP, lslot);
                wf_emit_xmm_mem16_cold(eng, false, 1u, WF_REG_RBP, rslot);
                wf_emit_f128_call_cold(eng, "__unordtf2");
                if (desc.f128_fn == NULL)
                {
                    const uint8_t cmp[8] = {
                        0x85u,
                        0xC0u,
                        0x0Fu,
                        desc.f128_setcc,
                        0xC0u,
                        0x0Fu,
                        0xB6u,
                        0xC0u,
                    };
                    wf_emit_raw_cold(eng, cmp, 8u);
                }
                else
                {
                    // Guard the ordered libgcc call so quiet NaNs return 0 without raising FE_INVALID.
                    const uint32_t lbl_done = eng->label_count++;
                    static const uint8_t test_zero[7] = {
                        0x85u,
                        0xC0u,
                        0xB8u,
                        0x00u,
                        0x00u,
                        0x00u,
                        0x00u,
                    };
                    wf_emit_raw_cold(eng, test_zero, 7u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
                    wf_emit_xmm_mem16_cold(eng, false, 0u, WF_REG_RBP, lslot);
                    wf_emit_xmm_mem16_cold(eng, false, 1u, WF_REG_RBP, rslot);
                    wf_emit_f128_call_cold(eng, desc.f128_fn);
                    const uint8_t cmp[8] = {
                        0x85u,
                        0xC0u,
                        0x0Fu,
                        desc.f128_setcc,
                        0xC0u,
                        0x0Fu,
                        0xB6u,
                        0xC0u,
                    };
                    wf_emit_raw_cold(eng, cmp, 8u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
                }
                wf_f128_gp_result_cold(eng, 2u, WF_REG_RAX);
            }
            else if (wf_ty_is_ldouble(cty))
            {
                const WfVal cl = wf_ty_is_x87(lty) ? lhs : wf_emit_ldouble_cast_cold(eng, lhs, cty, WF_REG_RAX);
                const WfVal cr = wf_ty_is_x87(rty) ? rhs : wf_emit_ldouble_cast_cold(eng, rhs, cty, WF_REG_RCX);
                wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_RBP, desc.swap ? wf_val_disp(cl) : wf_val_disp(cr));
                wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_RBP, desc.swap ? wf_val_disp(cr) : wf_val_disp(cl));
                const uint8_t code[10] = {
                    0xDFu,
                    0xE9u,
                    0xDDu,
                    0xD8u,
                    0x0Fu,
                    desc.setcc,
                    0xC0u,
                    0x0Fu,
                    0xB6u,
                    0xC0u,
                };
                wf_emit_raw_cold(eng, code, 10u);
            }
            else
            {
                const bool is_f64 = wf_ty_is_f64(cty);
                const uint32_t fsz = is_f64 ? 3u : 2u;
                const WfVal cl = wf_emit_cast_cold(eng, lhs, cty, WF_REG_RAX);
                wf_emit_load_lval(eng, cl, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                const int32_t cslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, fsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, cslot));
                const WfVal cr = wf_emit_cast_cold(eng, rhs, cty, WF_REG_RCX);
                wf_emit_load_lval(eng, cr, WF_REG_RCX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, fsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, cslot));
                wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_RAX);
                wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 1u, WF_REG_RCX);
                uint8_t b[12];
                uint32_t n = 0u;
                if (is_f64)
                {
                    b[n++] = 0x66u;
                }
                b[n++] = 0x0Fu;
                b[n++] = 0x2Eu;
                b[n++] = desc.swap ? 0xC8u : 0xC1u;
                b[n++] = 0x0Fu;
                b[n++] = desc.setcc;
                b[n++] = 0xC0u;
                b[n++] = 0x0Fu;
                b[n++] = 0xB6u;
                b[n++] = 0xC0u;
                wf_emit_raw_cold(eng, b, n);
            }
        }
    }
}

// ++ and -- on a complex object add or subtract 1 from its real part; the postfix forms give the old value.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_incdec_cold(WfEngine* eng, WfVal v, bool is_inc, bool is_post)
{
    WfVal result = v;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    if (!wf_val_is_lval(v))
    {
        wf_fail_cold(eng, "++ and -- need a modifiable complex lvalue");
    }
    else
    {
        const uint32_t kind = wf_cx_kind(wf_complex_elem_ty(eng, vty));
        const int32_t esz = (int32_t)wf_cx_kind_size(kind);
        const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
        const int32_t disp = wf_val_disp(v);
        if (is_post)
        {
            const int32_t old = wf_vec_alloc_slot_cold(eng, (uint32_t)esz * 2u);
            wf_cx_part_copy_cold(eng, kind, base, disp, kind, WF_REG_RBP, old);
            wf_cx_part_copy_cold(eng, kind, base, disp + esz, kind, WF_REG_RBP, old + esz);
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, old);
        }
        // The sum reads v's parts through R11 alone, so its base register still holds the address for the store.
        const WfVal one = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 1);
        const WfVal sum = wf_emit_cx_binop_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, v, one, WF_REG_R11);
        wf_cx_part_copy_cold(eng, kind, WF_REG_RBP, wf_val_disp(sum), kind, base, disp);
        wf_cx_part_copy_cold(eng, kind, WF_REG_RBP, wf_val_disp(sum) + esz, kind, base, disp + esz);
    }
    return result;
}

// A unary operator on a complex operand: - and + (both parts), ~ (the conjugate, a GNU extension) and !.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_unary_cold(WfEngine* eng, uint8_t kind, WfVal v, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t vty = wf_ty_strip_bitfield(wf_val_type(v));
    const uint32_t ck = wf_cx_kind(wf_complex_elem_ty(eng, vty));
    if (kind == WF_TOK_LNOT)
    {
        result = wf_cx_truth_cold(eng, v, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RI, 2u, dst_reg, 0u, 0u, 0u, 1));
    }
    else if (kind == WF_TOK_INC || kind == WF_TOK_DEC)
    {
        result = wf_emit_cx_incdec_cold(eng, v, kind == WF_TOK_INC, false);
    }
    else if (kind != WF_TOK_MINUS && kind != WF_TOK_PLUS && kind != WF_TOK_BITNOT)
    {
        wf_fail_cold(eng, "this operator is not supported on a complex operand");
        result = v;
    }
    else
    {
        const int32_t esz = (int32_t)wf_cx_kind_size(ck);
        const int32_t s = wf_cx_to_slot_cold(eng, v, ck);
        const int32_t ds = wf_vec_alloc_slot_cold(eng, (uint32_t)esz * 2u);
        const bool neg_re = kind == WF_TOK_MINUS;
        const bool neg_im = kind == WF_TOK_MINUS || kind == WF_TOK_BITNOT;
        wf_cx_part_op_cold(eng, WF_TOK_MINUS, ck, neg_re ? 0 : s, neg_re, s, !neg_re, ds);
        wf_cx_part_op_cold(eng, WF_TOK_MINUS, ck, neg_im ? 0 : s + esz, neg_im, s + esz, !neg_im, ds + esz);
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, vty, ds);
    }
    return result;
}

// Parses an imaginary constant's spelling (1.0i, 2.5iF, 1e3jL, 0x1p-3i, ...): its element kind (0 float with an f
// suffix, 2 long double with l, else 1 double) and its value in that format. An integer imaginary constant (GNU's complex int) is
// refused.
BUSTER_WF_PRESERVE_COLD
static bool wf_cx_parse_imag_cold(WfEngine* eng, uint32_t id, uint32_t* out_kind, WfReal* out_value)
{
    bool ok = false;
    const uint8_t* const sp = wf_ident_ptr(eng, id);
    const uint32_t len = (uint32_t)eng->ident_str_len[id];
    char buf[BUSTER_WF_FLOAT_SPELLING_MAX + 1u];
    uint32_t n = 0u;
    const bool is_hex = len > 1u && sp[0] == '0' && (sp[1] == 'x' || sp[1] == 'X');
    bool is_float = false;
    for (uint32_t i = 0u; i < len && n < BUSTER_WF_FLOAT_SPELLING_MAX; i += 1u)
    {
        const uint8_t c = sp[i];
        if (c == '.' || (is_hex ? (c == 'p' || c == 'P') : (c == 'e' || c == 'E')))
        {
            is_float = true;
        }
        if (c != 'i' && c != 'I' && c != 'j' && c != 'J')
        {
            buf[n++] = (char)c;
        }
    }
    buf[n] = '\0';
    if (len > BUSTER_WF_FLOAT_SPELLING_MAX)
    {
        wf_fail_cold(eng, "imaginary constant is too long");
    }
    else if (!is_float)
    {
        wf_fail_cold(eng, "integer imaginary constants are not supported");
    }
    else
    {
        uint64_t bits = 0u;
        uint8_t lit_kind = WF_FLOAT_LIT_DOUBLE;
        uint16_t hi = 0u;
        uint32_t end_off = 0u;
        wf_parse_float_literal(eng, buf, n, &bits, &lit_kind, &hi, &end_off);
        if (lit_kind == WF_FLOAT_LIT_FLOAT128)
        {
            // The complex types have float, double and long double parts; there is no complex binary128 (#5600).
            wf_fail_cold(eng, "binary128 imaginary constants are not supported");
        }
        else if (lit_kind == WF_FLOAT_LIT_LONG_DOUBLE)
        {
            *out_kind = 2u;
            *out_value = wf_real_from_bits(WF_REAL_F80, (unsigned __int128)hi << 64 | bits);
        }
        else
        {
            *out_kind = lit_kind == WF_FLOAT_LIT_FLOAT ? 0u : 1u;
            *out_value = wf_real_from_bits(WF_REAL_F64, bits);
        }
        ok = true;
    }
    return ok;
}

// The complex type of an imaginary constant, validated through the same parser as its value so an integer or
// binary128 spelling fails in unevaluated contexts (sizeof, _Alignof, _Generic, __typeof__) too.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_cx_imag_const_type_cold(WfEngine* eng, uint32_t id)
{
    uint32_t result;
    uint32_t kind = 1u;
    WfReal value = wf_real_zero();
    if (wf_cx_parse_imag_cold(eng, id, &kind, &value))
    {
        result = wf_make_complex_type_cold(eng, wf_cx_kind_ty(kind));
    }
    else
    {
        result = wf_ty_scalar(2u, false);
    }
    return result;
}

// An imaginary constant (C17 Annex G's _Imaginary_I written as a GNU constant) as a complex value with a +0 real part.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_cx_imag_const_cold(WfEngine* eng, uint32_t id)
{
    WfVal result;
    uint32_t kind = 1u;
    WfReal value = wf_real_zero();
    if (!wf_cx_parse_imag_cold(eng, id, &kind, &value))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        const int32_t esz = (int32_t)wf_cx_kind_size(kind);
        const uint32_t cty = wf_make_complex_type_cold(eng, wf_cx_kind_ty(kind));
        const int32_t slot = wf_vec_alloc_slot_cold(eng, (uint32_t)esz * 2u);
        wf_cx_part_zero_cold(eng, kind, WF_REG_RBP, slot);
        const unsigned __int128 bits = wf_real_bits(kind == 0u ? WF_REAL_F32 : (kind == 1u ? WF_REAL_F64 : BUSTER_WF_TARGET_LONG_DOUBLE), value);
        if (kind == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)(uint32_t)bits));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot + esz));
        }
        else
        {
            wf_emit_movabs_i64_cold(eng, WF_REG_R11, (uint64_t)bits);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot + esz));
        }
        if (kind == 2u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)(uint32_t)(bits >> 64)));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot + esz + 8));
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, slot);
        WfConst c = wf_const_real(wf_real_zero(), wf_type_of_word(cty), false);
        c.real.im = value;
        wf_const_val_record_cold(eng, result, true, c);
    }
    return result;
}

// Whether the target has an instruction set beyond baseline x86-64, which is all that the code of this file may use unasked
// (#5981). Only buster-opt's -march names one, and defines its macros.
#if BUSTER_WF_OPT
#define BUSTER_WF_TARGET_HAS(eng, isa) ((eng)->opt != NULL && ((eng)->opt->cfg.isa_mask & (isa)) != 0u)
#else
#define BUSTER_WF_TARGET_HAS(eng, isa) false
#endif

// floor or ceil of the double whose bits REG holds, in place. roundsd is SSE4.1. Without it a value below 2^52 is
// truncated through a 64-bit integer, and 1 is taken from it or added where that went the wrong way; its sign is put back
// last, for -0.0. The others are integers, infinities and NaNs, which take no part in that: they are x itself. The last
// multiplication by 1 changes none of these but a signaling NaN, which it makes quiet and raises FE_INVALID for, as
// roundsd does.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_floor_ceil_cold(WfEngine* eng, bool is_floor, uint8_t reg)
{
    wf_emit_xmm_mov_gp_cold(eng, true, true, 0u, reg);
    if (BUSTER_WF_TARGET_HAS(eng, BUSTER_WF_ISA_SSE4_1))
    {
        const uint8_t rnd[6] = { 0x66u, 0x0Fu, 0x3Au, 0x0Bu, 0xC0u, is_floor ? 0x01u : 0x02u };
        wf_emit_raw_cold(eng, rnd, 6u);
        wf_emit_xmm_mov_gp_cold(eng, false, true, 0u, reg);
    }
    else
    {
        static const uint8_t split[21] = {
            0x66u, 0x0Fu, 0x76u, 0xC9u,        // pcmpeqd xmm1, xmm1
            0x66u, 0x0Fu, 0x73u, 0xF1u, 0x3Fu, // psllq xmm1, 63
            0x66u, 0x0Fu, 0x6Fu, 0xD1u,        // movdqa xmm2, xmm1
            0x66u, 0x0Fu, 0xDFu, 0xD0u,        // pandn xmm2, xmm0: |x|
            0x66u, 0x0Fu, 0xDBu, 0xC8u,        // pand xmm1, xmm0: x's sign
        };
        static const uint8_t keep[25] = {
            0x66u, 0x0Fu, 0x66u, 0xDAu,        // pcmpgtd xmm3, xmm2
            0x66u, 0x0Fu, 0x70u, 0xDBu, 0xF5u, // pshufd xmm3, xmm3, 0xF5: |x| < 2^52
            0x66u, 0x0Fu, 0x6Fu, 0xD3u,        // movdqa xmm2, xmm3
            0x66u, 0x0Fu, 0xDFu, 0xD0u,        // pandn xmm2, xmm0
            0x66u, 0x0Fu, 0xDBu, 0xC3u,        // pand xmm0, xmm3: x or 0
            0x66u, 0x0Fu, 0xEBu, 0xCAu,        // por xmm1, xmm2: x's sign or x
        };
        static const uint8_t down[9] = {
            0x66u, 0x0Fu, 0x6Fu, 0xD8u,        // movdqa xmm3, xmm0
            0xF2u, 0x0Fu, 0xC2u, 0xDAu, 0x01u, // cmpltsd xmm3, xmm2: x < its truncation
        };
        static const uint8_t up[9] = {
            0x66u, 0x0Fu, 0x6Fu, 0xDAu,        // movdqa xmm3, xmm2
            0xF2u, 0x0Fu, 0xC2u, 0xD8u, 0x01u, // cmpltsd xmm3, xmm0: x's truncation < x
        };
        const uint8_t step[46] = {
            0x66u, 0x0Fu, 0x73u, 0xF3u, 0x36u,          // psllq xmm3, 54
            0x66u, 0x0Fu, 0x73u, 0xD3u, 0x02u,          // psrlq xmm3, 2: 1.0 or 0.0
            0xF2u, 0x0Fu, is_floor ? 0x5Cu : 0x58u, 0xD3u, // subsd or addsd xmm2, xmm3
            0x66u, 0x0Fu, 0x73u, 0xF2u, 0x01u,          // psllq xmm2, 1
            0x66u, 0x0Fu, 0x73u, 0xD2u, 0x01u,          // psrlq xmm2, 1
            0x66u, 0x0Fu, 0xEBu, 0xD1u,                 // por xmm2, xmm1
            0x66u, 0x0Fu, 0x76u, 0xDBu,                 // pcmpeqd xmm3, xmm3
            0x66u, 0x0Fu, 0x73u, 0xF3u, 0x36u,          // psllq xmm3, 54
            0x66u, 0x0Fu, 0x73u, 0xD3u, 0x02u,          // psrlq xmm3, 2: 1.0
            0xF2u, 0x0Fu, 0x59u, 0xD3u,                 // mulsd xmm2, xmm3
        };
        const uint8_t hi = (uint8_t)(reg >> 3);
        const uint8_t to_int[5] = { 0xF2u, (uint8_t)(0x48u | (hi << 2)), 0x0Fu, 0x2Cu, (uint8_t)(0xC0u | ((reg & 7u) << 3)) }; // cvttsd2si REG, xmm0
        const uint8_t to_dbl[5] = { 0xF2u, (uint8_t)(0x48u | hi), 0x0Fu, 0x2Au, (uint8_t)(0xD0u | (reg & 7u)) };              // cvtsi2sd xmm2, REG
        wf_emit_raw_cold(eng, split, 21u);
        wf_emit_movabs_i64_cold(eng, reg, UINT64_C(0x4330000000000000)); // 2^52
        wf_emit_xmm_mov_gp_cold(eng, true, true, 3u, reg);
        wf_emit_raw_cold(eng, keep, 25u);
        wf_emit_raw_cold(eng, to_int, 5u);
        wf_emit_raw_cold(eng, to_dbl, 5u);
        wf_emit_raw_cold(eng, is_floor ? down : up, 9u);
        wf_emit_raw_cold(eng, step, 46u);
        wf_emit_xmm_mov_gp_cold(eng, false, true, 2u, reg);
    }
}

// A mask whose two 32-bit halves are the same, at the width of a population count.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_popcount_const_cold(WfEngine* eng, bool is64, uint8_t reg, uint64_t mask)
{
    if (is64)
    {
        wf_emit_movabs_i64_cold(eng, reg, mask);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, reg, 0u, 0u, 0u, (int32_t)(uint32_t)mask));
    }
}

// REG's population count in place. Without popcnt the counts of 1, 2 and 4 bits are added in pairs and a multiplication
// adds the bytes. Each step masks the upper fields where they are and takes them out of REG before it
// shifts them, so one scratch register holds both the mask and the fields.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_popcount_cold(WfEngine* eng, bool is64, uint8_t reg)
{
    const uint32_t sz = is64 ? 3u : 2u;
    if (BUSTER_WF_TARGET_HAS(eng, BUSTER_WF_ISA_POPCNT))
    {
        const uint8_t hi = (uint8_t)((reg >> 3) & 1u);
        const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (hi << 2) | hi);
        uint8_t b[5];
        uint32_t n = 0u;
        b[n++] = 0xF3u;
        if (rex != 0x40u)
        {
            b[n++] = rex;
        }
        b[n++] = 0x0Fu;
        b[n++] = 0xB8u;
        b[n++] = (uint8_t)(0xC0u | ((reg & 7u) << 3) | (reg & 7u));
        wf_emit_raw_cold(eng, b, n);
    }
    else
    {
        // R11 isn't an expression temporary, but it can hold an enclosing operator's left operand: an assignment's or a
        // shift's value can be there.
        const uint8_t tmp = reg == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, tmp, 0u, 0u, 0u, 0));
        static const uint64_t upper[3] = { UINT64_C(0xAAAAAAAAAAAAAAAA), UINT64_C(0xCCCCCCCCCCCCCCCC), UINT64_C(0xF0F0F0F0F0F0F0F0) };
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            wf_emit_popcount_const_cold(eng, is64, tmp, upper[i]);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, sz, tmp, reg, 0u, 0u, 0));
            if (i != 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, sz, reg, tmp, 0u, 0u, 0));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, sz, tmp, 0u, 0u, 0u, (int32_t)(UINT32_C(1) << i)));
            // Of two bits the upper one counts 1 and weighs 2: taking it out once, shifted, leaves the pair's count.
            wf_emit_mop_fast(eng, wf_mop_pack(i != 0u ? WF_MOP_ADD_RR : WF_MOP_SUB_RR, sz, reg, tmp, 0u, 0u, 0));
        }
        wf_emit_popcount_const_cold(eng, is64, tmp, UINT64_C(0x0101010101010101));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RR, sz, reg, tmp, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, sz, reg, 0u, 0u, 0u, is64 ? 56 : 24));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, tmp, 0u, 0u, 0u, 0));
    }
}

// The type of the argument [as, ae), which isn't evaluated (#6088). A name alone has it from its declaration. Any other argument
// is lowered, since that is what finds the errors in it, and then its code is taken back (compiler/lower_dead_code.c).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unevaluated_arg_type_cold(WfEngine* eng, uint32_t as, uint32_t ae, uint32_t outer_live)
{
    uint32_t ty = 0u;
    if (as + 1u == ae && eng->tile->kind[as] == WF_TOK_IDENT)
    {
        ty = wf_infer_value_type_cold(eng, as, ae).word;
    }
    else
    {
        const bool outermost = wf_dead_begin_cold(eng);
        ty = wf_val_type(wf_lower_expr_slice_ex(eng, as, ae, WF_REG_RAX, outer_live));
        wf_dead_end_cold(eng, outermost, false);
    }
    return wf_ty_strip_bitfield(ty);
}

// __builtin_shufflevector's call, whose first two arguments are [as, ae). LANE_S is where the lanes start, up to rparen; each is a
// constant, and there may be any number of them, so they aren't a call's arguments (#6083).
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_shufflevector_cold(WfEngine* eng, const uint32_t* as, const uint32_t* ae, uint32_t lane_s, uint32_t rparen, uint32_t outer_live)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t tys[2] = { 0u, 0u };
    const int32_t aslot = wf_vec_eval_arg_slot_cold(eng, as[0], ae[0], outer_live, &tys[0]);
    const int32_t bslot = wf_vec_eval_arg_slot_cold(eng, as[1], ae[1], outer_live, &tys[1]);
    const uint32_t lanes = wf_count_args_cold(kinds, lane_s, rparen);
    WfVal result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    if (!wf_shuffle_takes(eng, tys[0], tys[1]))
    {
        wf_fail_cold(eng, BUSTER_WF_SHUFFLE_ERROR);
    }
    else
    {
        const uint32_t ety = wf_vec_elem_ty(eng, tys[0]);
        const uint32_t esz = wf_type_byte_size(eng, ety);
        const uint32_t each = wf_type_byte_size(eng, tys[0]) / esz;
        const uint32_t rty = wf_shuffle_type_cold(eng, tys[0], lanes);
        const int32_t rslot = wf_vec_alloc_slot_cold(eng, lanes * esz);
        uint32_t p = lane_s;
        for (uint32_t k = 0u; k < lanes && !eng->failed; k += 1u)
        {
            wf_maybe_flush_mops(eng);
            const uint32_t end = wf_find_comma(kinds, p, rparen);
            uint32_t next = p;
            const int64_t from = wf_const_count_cold(eng, p, end, WF_CONTEXT_OPERAND, &next);
            wf_expect(eng, next == end, next);
            wf_shuffle_check_lane_cold(eng, from, tys[0]);
            const bool second = from >= (int64_t)each;
            const int32_t at = (second ? bslot : aslot) + (int32_t)((uint32_t)(from - (second ? (int64_t)each : 0)) * esz);
            const int32_t to = rslot + (int32_t)(k * esz);
            // A lane of 16 bytes moves in two halves. Lane -1 may have any value: it gets 0.
            for (uint32_t off = 0u; off < esz; off += 8u)
            {
                uint32_t lsz = 3u;
                uint32_t ssz = 3u;
                const uint32_t lop = esz > 8u ? WF_MOP_LOAD_DISP : wf_load_op_for_type(ety, &lsz);
                const uint32_t sop = esz > 8u ? WF_MOP_STORE_DISP : wf_store_op_for_type(ety, &ssz);
                const uint64_t load = from < 0 ? wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0)
                                               : wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, at + (int32_t)off);
                wf_emit_mop_fast(eng, load);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, to + (int32_t)off));
            }
            p = end + 1u;
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, rslot);
    }
    return result;
}

// The vector argument [as, ae) of a builtin, whose parameter's TYPE is a vector's: the slot it is in.
BUSTER_WF_PRESERVE_COLD_OZ
static int32_t wf_eval_builtin_vec_arg_cold(WfEngine* eng, uint8_t type, uint32_t as, uint32_t ae, uint32_t outer_live)
{
    uint32_t ty = 0u;
    const int32_t slot = wf_vec_eval_arg_slot_cold(eng, as, ae, outer_live, &ty);
    wf_builtin_check_vector_cold(eng, type, ty);
    return slot;
}

// Whether A OP B into an object of type TO, a pointer to which the call has as type P, is none that __builtin_add_overflow and its like
// take, after its error.
BUSTER_WF_PRESERVE_COLD
static bool wf_overflow_invalid_cold(WfEngine* eng, uint32_t a, uint32_t b, uint32_t p, uint32_t to)
{
    const uint32_t other = BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID;
    const bool pointer = (p & BUSTER_WF_TY_PTR_MASK) != 0u && (to & other) == 0u && !wf_ty_is_bool(to);
    const bool invalid = !pointer || ((a | b) & other) != 0u;
    if (invalid)
    {
        wf_fail_cold(eng, !pointer ? "an overflow builtin's third argument must be a pointer to an integer" : "an overflow builtin's operands must be integers");
    }
    return invalid;
}

// Refuses an overflow builtin's third argument of type POINTER where it points to a const or an _Atomic object, as clang and gcc do.
BUSTER_WF_PRESERVE_COLD
static void wf_overflow_check_object_cold(WfEngine* eng, WfType pointer)
{
    const bool points = (pointer.word & BUSTER_WF_TY_PTR_MASK) != 0u;
    const WfType object = points ? wf_type_target(eng, pointer) : pointer;
    if (points && wf_checks_on(eng) && (wf_ty_is_atomic(object.word) || (wf_type_own_quals(eng, object.code) & BUSTER_WF_TYPE_CONST) != 0u))
    {
        wf_fail_cold(eng, "an overflow builtin's third argument points to a const or _Atomic object");
    }
}

// The same for the argument [s, e), whose code the caller has made: the typer reads it again and makes none.
BUSTER_WF_PRESERVE_COLD
static void wf_overflow_check_object_at_cold(WfEngine* eng, uint32_t s, uint32_t e)
{
    if (!eng->failed)
    {
        wf_overflow_check_object_cold(eng, wf_infer_value_type_cold(eng, s, e));
    }
}

// A signed or unsigned 128-bit bit pattern extended to four words. Only the original type determines the
// extension; a conversion of an unsigned __int128 to signed cannot recover that information.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_overflow_extend_cold(WfEngine* eng, WfVal v, uint32_t ty)
{
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 32;
    const int32_t slot = eng->fn_next_slot;
    wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), wf_val_disp(v));
    if ((ty & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(ty))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SAR_RI, 3u, WF_REG_RAX, 0u, 0u, 0u, 63));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot + 16));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot + 24));
    return slot;
}

// Four-word modular arithmetic. A negative product of input values fits in signed 256 bits; a nonnegative product
// is at most (2^128-1)^2, so cannot alias a negative result representable in any destination of at most 128 bits.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_overflow_exact_wide_cold(WfEngine* eng, uint8_t op, int32_t a, int32_t b)
{
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= 32;
    const int32_t result = eng->fn_next_slot;
    if (op == WF_TOK_STAR)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        for (int32_t k = 0; k < 32; k += 8)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, result + k));
        }
        // Each partial product contributes its low word, its high word and then just carry to subsequent words.
        for (int32_t i = 0; i < 32; i += 8)
        {
            for (int32_t j = 0; i + j < 32; j += 8)
            {
                static const uint8_t mul[] = { 0x48u, 0xF7u, 0xE1u }; // mul rcx
                static const uint8_t adc_high[] = { 0x48u, 0x11u, 0xD1u }; // adc rcx, rdx
                static const uint8_t adc_zero[] = { 0x48u, 0x83u, 0xD1u, 0x00u }; // adc rcx, 0
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, a + i));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, b + j));
                wf_emit_raw_cold(eng, mul, sizeof(mul));
                for (int32_t k = i + j; k < 32; k += 8)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, result + k));
                    if (k == i + j)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, WF_REG_RCX, WF_REG_RAX, 0u, 0u, 0));
                    }
                    else if (k == i + j + 8)
                    {
                        wf_emit_raw_cold(eng, adc_high, sizeof(adc_high));
                    }
                    else
                    {
                        wf_emit_raw_cold(eng, adc_zero, sizeof(adc_zero));
                    }
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, result + k));
                }
            }
        }
    }
    else
    {
        static const uint8_t adc[] = { 0x48u, 0x11u, 0xC8u }; // adc rax, rcx
        static const uint8_t sbb[] = { 0x48u, 0x19u, 0xC8u }; // sbb rax, rcx
        for (int32_t k = 0; k < 32; k += 8)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, a + k));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, b + k));
            if (k == 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(op == WF_TOK_PLUS ? WF_MOP_ADD_RR : WF_MOP_SUB_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            }
            else
            {
                wf_emit_raw_cold(eng, op == WF_TOK_PLUS ? adc : sbb, sizeof(adc));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, result + k));
        }
    }
    return result;
}

// Store the low destination-width bits and report whether re-extension recovers the full result.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_overflow_wide_cold(WfEngine* eng, uint8_t op, const WfVal* operands, const uint32_t* tys, uint32_t to, int32_t pslot)
{
    const int32_t a = wf_overflow_extend_cold(eng, operands[0], tys[0]);
    const int32_t b = wf_overflow_extend_cold(eng, operands[1], tys[1]);
    const int32_t exact = wf_overflow_exact_wide_cold(eng, op, a, b);
    const WfVal narrow = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, to, exact);
    const WfVal cut = wf_emit_i128_cast_cold(eng, narrow, wf_ty_i128(false), WF_REG_RAX);
    const int32_t extended = wf_overflow_extend_cold(eng, cut, to);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    for (int32_t k = 0; k < 32; k += 8)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, extended + k));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, exact + k));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RCX, WF_REG_RDX, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, pslot));
    if (wf_ty_is_i128(to))
    {
        wf_emit_i128_copy_cold(eng, WF_REG_RDX, 0, WF_REG_RBP, exact);
    }
    else
    {
        uint32_t size = 0u;
        const uint32_t store = wf_store_op_for_type(to, &size);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, exact));
        wf_emit_mop_fast(eng, wf_mop_pack(store, size, WF_REG_RCX, WF_REG_RDX, 0u, 0u, 0));
    }
    static const uint8_t truth[] = { 0x48u, 0x85u, 0xC0u, 0x0Fu, 0x95u, 0xC0u, 0x0Fu, 0xB6u, 0xC0u };
    wf_emit_raw_cold(eng, truth, sizeof(truth));
}

// __builtin_add_overflow and its like, with the arguments [as, ae): the exact result, which 128 bits hold, is stored as the third one's
// type, and rax is whether that changed it. A product of two unsigned 64-bit numbers can look negative there, but never as if it
// were extended from 64 bits.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_overflow_cold(WfEngine* eng, uint8_t op, const uint32_t* as, const uint32_t* ae, uint32_t outer_live)
{
    const uint32_t wide = wf_ty_i128(false);
    WfVal operands[2];
    uint32_t tys[2];
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        const WfVal v = wf_lower_expr_slice_ex(eng, as[k], ae[k], WF_REG_RAX, outer_live);
        tys[k] = wf_ty_strip_bitfield(wf_val_type(v));
        operands[k] = v;
        if (!eng->failed && wf_ty_is_i128(tys[k]))
        {
            const int32_t slot = wf_i128_alloc_temp_cold(eng);
            wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v), wf_val_disp(v));
            operands[k] = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, tys[k], slot);
        }
        else if (!eng->failed && (tys[k] & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID)) == 0u)
        {
            operands[k] = wf_emit_i128_cast_cold(eng, v, wide, WF_REG_RAX);
        }
    }
    const WfVal pointer = wf_lower_expr_slice_ex(eng, as[2], ae[2], WF_REG_RAX, outer_live);
    const uint32_t pty = wf_val_type(pointer);
    const uint32_t to = (pty & BUSTER_WF_TY_PTR_MASK) != 0u ? wf_ty_strip_bitfield(wf_ty_deref_ext(eng, pty)) : 0u;
    if (!eng->failed && !wf_overflow_invalid_cold(eng, tys[0], tys[1], pty, to))
    {
        wf_overflow_check_object_at_cold(eng, as[2], ae[2]);
        wf_emit_load_lval(eng, pointer, WF_REG_RAX);
        eng->fn_next_slot -= 8;
        const int32_t pslot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
        if (wf_ty_is_i128(tys[0]) || wf_ty_is_i128(tys[1]) || wf_ty_is_i128(to))
        {
            wf_emit_overflow_wide_cold(eng, op, operands, tys, to, pslot);
        }
        else
        {
            const WfVal exact = wf_emit_i128_binop_cold(eng, op, operands[0], operands[1], WF_REG_RAX);
            const int32_t rslot = wf_i128_alloc_temp_cold(eng);
            wf_emit_i128_copy_cold(eng, WF_REG_RBP, rslot, wf_val_reg(exact), wf_val_disp(exact));
            const WfVal cut = wf_emit_i128_cast_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, to, rslot), wide, WF_REG_RAX);
            // rax = (cut.low ^ exact.low) | (cut.high ^ exact.high)
            const uint8_t base = wf_val_reg(cut);
            const int32_t at = wf_val_disp(cut);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, base, 0u, 0u, at));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, base, 0u, 0u, at + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 3u, WF_REG_RDX, WF_REG_RCX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_OR_RR, 3u, WF_REG_RAX, WF_REG_RDX, 0u, 0u, 0));
            uint32_t size = 0u;
            const uint32_t store = wf_store_op_for_type(to, &size);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, pslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(store, size, WF_REG_RCX, WF_REG_RDX, 0u, 0u, 0));
            static const uint8_t truth[9] = { 0x48u, 0x85u, 0xC0u, 0x0Fu, 0x95u, 0xC0u, 0x0Fu, 0xB6u, 0xC0u }; // test rax, rax; setne al; movzx eax, al
            wf_emit_raw_cold(eng, truth, 9u);
        }
    }
}

// What the call of WHICH, __builtin_constant_p or __builtin_types_compatible_p, between LPAREN and RPAREN answers.
BUSTER_WF_PRESERVE_COLD_OZ
static int32_t wf_builtin_answer_cold(WfEngine* eng, WfNamedBuiltin which, uint32_t lparen, uint32_t rparen)
{
    const WfConst c = wf_const_expr_cold(eng, lparen - 1u, rparen + 1u);
    if (which == WF_BUILTIN_CONSTANT_P)
    {
        wf_type_operand(eng, lparen + 1u, rparen);
    }
    else
    {
        wf_declare_operand(eng, lparen + 1u, rparen);
    }
    if (BUSTER_UNLIKELY(which == WF_BUILTIN_TYPES_COMPATIBLE_P && !wf_const_is_integer(&c)) && wf_checks_on(eng))
    {
        wf_fail_cold(eng, "__builtin_types_compatible_p takes two type names");
    }
    return wf_const_is_integer(&c) ? (int32_t)c.integer : 0;
}

// The call of the builtin ROW, which has no keyword, with the arguments [lparen + 1, rparen). Returns false for a builtin that only
// the optimizing path has.
BUSTER_WF_COLD_OZ
static bool wf_eval_named_builtin_cold(
    WfEngine* eng, const WfNamedBuiltinRow* row, uint32_t lparen, uint32_t rparen, uint8_t dst_reg, uint32_t outer_live, WfVal* out_val)
{
    const uint8_t* const kinds = eng->tile->kind;
    const WfNamedBuiltin which = (WfNamedBuiltin)(row - wf_named_builtins);
    const uint8_t* const params = row->sig.params;
    uint32_t as[4] = { rparen, rparen, rparen, rparen };
    uint32_t ae[4] = { rparen, rparen, rparen, rparen };
    uint32_t nargs = 0u;
    for (uint32_t p = lparen + 1u; p < rparen && nargs < 4u; nargs += 1u)
    {
        as[nargs] = p;
        ae[nargs] = wf_find_comma(kinds, p, rparen);
        p = ae[nargs] + 1u;
    }
    wf_builtin_check_count_cold(eng, &row->sig, wf_count_args_cold(kinds, lparen + 1u, rparen));

    // The registers that the instructions below name.
    const uint32_t fixed = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX);
    const uint32_t save_mask = params[1] != WF_BT_NONE || which >= WF_BUILTIN_XGETBV ? outer_live & fixed & ~(UINT32_C(1) << dst_reg) : 0u;
    if (save_mask != 0u)
    {
        wf_call_save_regs_cold(eng, save_mask);
    }

    // Two words, in rax and rcx, or vectors in slots, a constant in imm and a word that goes with them in a slot.
    const bool vectors = wf_builtin_type_is_vector(params[0]) || wf_builtin_type_is_vector(params[1]);
    const bool words = !vectors && params[1] >= WF_BT_UINT && params[1] <= WF_BT_ULLONG && which >= WF_BUILTIN_ROTATELEFT32;
    int32_t slots[4] = { 0, 0, 0, 0 };
    uint8_t imm = 0u;
    for (uint32_t k = 0u; k < 4u && (vectors || words) && !eng->failed; k += 1u)
    {
        if (params[k] == WF_BT_CONSTANT)
        {
            uint32_t next = as[k];
            imm = (uint8_t)wf_const_count_cold(eng, as[k], ae[k], WF_CONTEXT_OPERAND, &next);
            wf_expect(eng, next == ae[k], next);
        }
        else if (wf_builtin_type_is_vector(params[k]))
        {
            slots[k] = wf_eval_builtin_vec_arg_cold(eng, params[k], as[k], ae[k], outer_live);
        }
        else if (params[k] != WF_BT_NONE)
        {
            const uint8_t reg = words && k == 1u ? WF_REG_RCX : WF_REG_RAX;
            wf_eval_builtin_arg_cold(eng, params[k], as[k], ae[k], reg, outer_live);
            if (reg == WF_REG_RAX)
            {
                eng->fn_next_slot -= 8;
                slots[k] = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, reg, WF_REG_RBP, 0u, 0u, slots[k]));
            }
        }
    }
    if (words)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[0]));
    }

    const uint32_t rty = row->sig.result != WF_BT_NONE && row->sig.result < WF_BT_SAME ? wf_builtin_type_cold(eng, row->sig.result).word : 0u;
    const bool vector_result = wf_builtin_type_is_vector(row->sig.result);
    const uint32_t width = vectors ? wf_type_byte_size(eng, wf_builtin_type_cold(eng, wf_builtin_type_is_vector(params[0]) ? params[0] : params[1]).word) : 0u;
    const bool is64 = params[0] == WF_BT_ULONG || params[0] == WF_BT_ULLONG;
    uint8_t code[16];
    uint32_t n = 0u;
    bool in_rax = false; // the result, which goes on to dst_reg
    bool known = true;
    if (vectors)
    {
        // The first two vectors, for most of the instructions.
        const uint32_t first = wf_builtin_type_is_vector(params[0]) ? 0u : 1u;
        wf_emit_vec_mem_cold(eng, false, width, first, WF_REG_RBP, slots[first]);
        if (wf_builtin_type_is_vector(params[first + 1u]))
        {
            const uint32_t second = params[first + 1u] == WF_BT_V2DI ? 16u : width;
            wf_emit_vec_mem_cold(eng, false, second, first + 1u, WF_REG_RBP, slots[first + 1u]);
        }
    }
#define BUSTER_WF_CODE(...)                              \
    do                                                   \
    {                                                    \
        const uint8_t bytes[] = { __VA_ARGS__ };         \
        _Static_assert(sizeof(bytes) <= sizeof(code), ""); \
        memcpy(code, bytes, sizeof(bytes));              \
        n = (uint32_t)sizeof(bytes);                     \
    } while (false)
    switch (which)
    {
        case WF_BUILTIN_POPCOUNT:
        case WF_BUILTIN_POPCOUNTL:
        case WF_BUILTIN_POPCOUNTLL:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            wf_emit_popcount_cold(eng, is64, dst_reg);
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_PARITY:
        case WF_BUILTIN_PARITYL:
        case WF_BUILTIN_PARITYLL:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            wf_emit_popcount_cold(eng, is64, dst_reg);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 2u, dst_reg, 0u, 0u, 0u, 1));
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_CLZL:
        case WF_BUILTIN_CTZL:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            wf_emit_clz_ctz_bswap_cold(eng, which == WF_BUILTIN_CLZL ? WF_TOK_KW_BUILTIN_CLZLL : WF_TOK_KW_BUILTIN_CTZLL, dst_reg, dst_reg);
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_FFS:
        case WF_BUILTIN_FFSL:
        case WF_BUILTIN_FFSLL:
        {
            // mov ecx, -1; bsf rax, rax; cmove eax, ecx; add eax, 1
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], WF_REG_RAX, outer_live);
            BUSTER_WF_CODE(0xB9u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, (uint8_t)(params[0] == WF_BT_INT ? 0x40u : 0x48u), 0x0Fu, 0xBCu, 0xC0u, 0x0Fu, 0x44u, 0xC1u, 0x83u, 0xC0u, 0x01u);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_ADD_OVERFLOW:
        case WF_BUILTIN_SUB_OVERFLOW:
        case WF_BUILTIN_MUL_OVERFLOW:
        {
            wf_emit_overflow_cold(eng, which == WF_BUILTIN_ADD_OVERFLOW ? WF_TOK_PLUS : which == WF_BUILTIN_SUB_OVERFLOW ? WF_TOK_MINUS : WF_TOK_STAR, as, ae, outer_live);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_TZCNT_U32:
        case WF_BUILTIN_TZCNT_U64:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            const uint8_t high = (uint8_t)((dst_reg >> 3) & 1u);
            const uint8_t rex = (uint8_t)(0x40u | (is64 ? 8u : 0u) | (high << 2) | high);
            code[n++] = 0xF3u;
            if (rex != 0x40u)
            {
                code[n++] = rex;
            }
            code[n++] = 0x0Fu;
            code[n++] = 0xBCu;
            code[n++] = (uint8_t)(0xC0u | ((dst_reg & 7u) << 3) | (dst_reg & 7u));
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_KMOVQ:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_UNREACHABLE:
        case WF_BUILTIN_TRAP: BUSTER_WF_CODE(0x0Fu, 0x0Bu); break;
        case WF_BUILTIN_PREFETCH:
        {
            // -O0 makes no prefetch. The first argument is converted to its parameter's type, which reads a volatile pointer.
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            for (uint32_t k = 1u; k < nargs; k += 1u)
            {
                (void)wf_lower_expr_slice_ex(eng, as[k], ae[k], dst_reg, outer_live);
            }
        }
        break;
        case WF_BUILTIN_ASSUME: wf_type_operand(eng, lparen + 1u, rparen); break; // its argument isn't evaluated
        case WF_BUILTIN_CONSTANT_P:
        case WF_BUILTIN_TYPES_COMPATIBLE_P:
            *out_val = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), wf_builtin_answer_cold(eng, which, lparen, rparen));
            break;
        case WF_BUILTIN_CHOOSE_EXPR:
        {
            uint32_t s = 0u;
            uint32_t e = 0u;
            uint32_t other_s = 0u;
            uint32_t other_e = 0u;
            const bool picked = wf_choose_split_cold(eng, lparen, rparen, &s, &e, &other_s, &other_e);
            if (picked && other_s < s)
            {
                wf_type_operand(eng, other_s, other_e);
            }
            *out_val = picked ? wf_lower_expr_complex(eng, s, e, dst_reg, outer_live) : wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
            if (picked && other_s > s)
            {
                wf_type_operand(eng, other_s, other_e);
            }
        }
        break;
        case WF_BUILTIN_ALLOCA: known = false; break;
        case WF_BUILTIN_FABS:
        case WF_BUILTIN_FABSF:
        {
            // Its bits without the sign's.
            const uint32_t size = which == WF_BUILTIN_FABS ? 3u : 2u;
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], dst_reg, outer_live);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, size, dst_reg, 0u, 0u, 0u, 1));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, size, dst_reg, 0u, 0u, 0u, 1));
            *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
        }
        break;
        case WF_BUILTIN_COMPLEX: *out_val = wf_eval_builtin_complex_cold(eng, lparen, rparen, dst_reg, outer_live); break;
        case WF_BUILTIN_ISGREATER:
        case WF_BUILTIN_ISGREATEREQUAL:
        case WF_BUILTIN_ISLESS:
        case WF_BUILTIN_ISLESSEQUAL:
        case WF_BUILTIN_ISLESSGREATER:
        case WF_BUILTIN_ISUNORDERED:
        {
            wf_emit_fp_rel_cold(eng, which, as, ae, outer_live);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_ROTATELEFT32:
        case WF_BUILTIN_ROTATELEFT64:
        case WF_BUILTIN_ROTATERIGHT32:
        case WF_BUILTIN_ROTATERIGHT64:
        {
            const bool right = which == WF_BUILTIN_ROTATERIGHT32 || which == WF_BUILTIN_ROTATERIGHT64;
            BUSTER_WF_CODE((uint8_t)(is64 ? 0x48u : 0x40u), 0xD3u, (uint8_t)(right ? 0xC8u : 0xC0u));
            in_rax = true;
        }
        break;
        case WF_BUILTIN_SHUFFLEVECTOR: *out_val = wf_emit_shufflevector_cold(eng, as, ae, as[2], rparen, outer_live); break;
        case WF_BUILTIN_NONDETERMINISTIC:
        {
            const uint32_t ty = wf_unevaluated_arg_type_cold(eng, as[0], ae[0], outer_live);
            const uint32_t size = wf_type_byte_size(eng, ty);
            // An immediate has no more than 8 bytes: an __int128, long double or __float128 needs a slot too.
            if (wf_ty_is_vector(eng, ty) || size > 8u)
            {
                const int32_t slot = wf_vec_alloc_slot_cold(eng, size);
                wf_emit_zero_slot_cold(eng, slot, size, outer_live);
                *out_val = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
            }
            else
            {
                *out_val = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ty, 0);
            }
        }
        break;
        case WF_BUILTIN_XGETBV:
        {
            wf_eval_builtin_arg_cold(eng, params[0], as[0], ae[0], WF_REG_RCX, outer_live);
            BUSTER_WF_CODE(0x0Fu, 0x01u, 0xD0u, 0x48u, 0xC1u, 0xE2u, 0x20u, 0x48u, 0x09u, 0xD0u); // and shl rdx, 32; or rax, rdx
            in_rax = true;
        }
        break;
        case WF_BUILTIN_BZHI_SI:
        case WF_BUILTIN_BZHI_DI:
        {
            BUSTER_WF_CODE(0xC4u, 0xE2u, (uint8_t)(is64 ? 0xF0u : 0x70u), 0xF5u, 0xC0u);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_KORTESTZDI:
        case WF_BUILTIN_PTESTZ256:
        {
            // `or rax, rcx` and `vptest ymm0, ymm1` both set the zero flag.
            if (which == WF_BUILTIN_KORTESTZDI)
            {
                BUSTER_WF_CODE(0x48u, 0x09u, 0xC8u, 0x0Fu, 0x94u, 0xC0u, 0x0Fu, 0xB6u, 0xC0u); // then sete al; movzx eax, al
            }
            else
            {
                BUSTER_WF_CODE(0xC4u, 0xE2u, 0x7Du, 0x17u, 0xC1u, 0x0Fu, 0x94u, 0xC0u, 0x0Fu, 0xB6u, 0xC0u);
            }
            in_rax = true;
        }
        break;
        case WF_BUILTIN_PMOVMSKB128:
        {
            BUSTER_WF_CODE(0x66u, 0x0Fu, 0xD7u, 0xC0u);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_PMOVMSKB256:
        {
            BUSTER_WF_CODE(0xC5u, 0xFDu, 0xD7u, 0xC0u);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_PSHUFD: BUSTER_WF_CODE(0x66u, 0x0Fu, 0x70u, 0xC0u, imm); break;
        case WF_BUILTIN_PALIGNR128: BUSTER_WF_CODE(0x66u, 0x0Fu, 0x3Au, 0x0Fu, 0xC1u, imm); break;
        case WF_BUILTIN_PSHUFB128: BUSTER_WF_CODE(0x66u, 0x0Fu, 0x38u, 0x00u, 0xC1u); break;
        case WF_BUILTIN_PMULUDQ128: BUSTER_WF_CODE(0x66u, 0x0Fu, 0xF4u, 0xC1u); break;
        case WF_BUILTIN_PSLLQI128:
        case WF_BUILTIN_PSRLQI128:
        {
            // The count's 32 bits are unsigned: one beyond 63 gives 0.
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[1]));
            wf_emit_xmm_mov_gp_cold(eng, true, true, 1u, WF_REG_RAX);
            BUSTER_WF_CODE(0x66u, 0x0Fu, (uint8_t)(which == WF_BUILTIN_PSLLQI128 ? 0xF3u : 0xD3u), 0xC1u);
        }
        break;
        case WF_BUILTIN_SHA1MSG1: BUSTER_WF_CODE(0x0Fu, 0x38u, 0xC9u, 0xC1u); break;
        case WF_BUILTIN_SHA1MSG2: BUSTER_WF_CODE(0x0Fu, 0x38u, 0xCAu, 0xC1u); break;
        case WF_BUILTIN_SHA1NEXTE: BUSTER_WF_CODE(0x0Fu, 0x38u, 0xC8u, 0xC1u); break;
        case WF_BUILTIN_SHA1RNDS4: BUSTER_WF_CODE(0x0Fu, 0x3Au, 0xCCu, 0xC1u, imm); break;
        case WF_BUILTIN_SHA256MSG1: BUSTER_WF_CODE(0x0Fu, 0x38u, 0xCCu, 0xC1u); break;
        case WF_BUILTIN_SHA256MSG2: BUSTER_WF_CODE(0x0Fu, 0x38u, 0xCDu, 0xC1u); break;
        case WF_BUILTIN_SHA256RNDS2:
        {
            // sha256rnds2 xmm1, xmm2 with the words in xmm0
            wf_emit_vec_mem_cold(eng, false, 16u, 0u, WF_REG_RBP, slots[2]);
            wf_emit_vec_mem_cold(eng, false, 16u, 1u, WF_REG_RBP, slots[0]);
            wf_emit_vec_mem_cold(eng, false, 16u, 2u, WF_REG_RBP, slots[1]);
            BUSTER_WF_CODE(0x0Fu, 0x38u, 0xCBu, 0xCAu, 0x0Fu, 0x28u, 0xC1u); // then movaps xmm0, xmm1
        }
        break;
        case WF_BUILTIN_INSERT128I256: BUSTER_WF_CODE(0xC4u, 0xE3u, 0x7Du, 0x38u, 0xC1u, imm); break;
        case WF_BUILTIN_UCMPB512_MASK:
        {
            // kmovq k1, rax; vpcmpub k1 {k1}, zmm0, zmm1, imm; kmovq rax, k1
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[3]));
            static const uint8_t mask_in[5] = { 0xC4u, 0xE1u, 0xFBu, 0x92u, 0xC8u };
            wf_emit_raw_cold(eng, mask_in, 5u);
            BUSTER_WF_CODE(0x62u, 0xF3u, 0x7Du, 0x49u, 0x3Eu, 0xC9u, imm, 0xC4u, 0xE1u, 0xFBu, 0x93u, 0xC1u);
            in_rax = true;
        }
        break;
        case WF_BUILTIN_VPERMI2VARQI512:
        {
            // vpermi2b zmm0, zmm1, zmm2 with the indexes in zmm0
            wf_emit_vec_mem_cold(eng, false, 64u, 0u, WF_REG_RBP, slots[1]);
            wf_emit_vec_mem_cold(eng, false, 64u, 1u, WF_REG_RBP, slots[0]);
            wf_emit_vec_mem_cold(eng, false, 64u, 2u, WF_REG_RBP, slots[2]);
            BUSTER_WF_CODE(0x62u, 0xF2u, 0x75u, 0x48u, 0x75u, 0xC2u);
        }
        break;
        case WF_BUILTIN_SELECTB_512:
        {
            // kmovq k1, rax; vpblendmb zmm0 {k1}, zmm2, zmm1
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[0]));
            BUSTER_WF_CODE(0xC4u, 0xE1u, 0xFBu, 0x92u, 0xC8u, 0x62u, 0xF2u, 0x6Du, 0x49u, 0x66u, 0xC1u);
        }
        break;
        case WF_BUILTIN_LOADDQUQI512_MASK:
        {
            // kmovq k1, rax; vmovdqu8 zmm0 {k1}, [rax]
            wf_emit_vec_mem_cold(eng, false, 64u, 0u, WF_REG_RBP, slots[1]);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[2]));
            static const uint8_t mask_in[5] = { 0xC4u, 0xE1u, 0xFBu, 0x92u, 0xC8u };
            wf_emit_raw_cold(eng, mask_in, 5u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slots[0]));
            BUSTER_WF_CODE(0x62u, 0xF1u, 0x7Fu, 0x49u, 0x6Fu, 0x00u);
        }
        break;
        case WF_BUILTIN_COUNT: known = false; break;
    }
#undef BUSTER_WF_CODE
    if (n != 0u)
    {
        wf_emit_raw_cold(eng, code, n);
    }
    if (which == WF_BUILTIN_UNREACHABLE || which == WF_BUILTIN_TRAP)
    {
        wf_emit_mop_fast(eng, BUSTER_WF_MOP_NO_RETURN);
    }
    if (rty == wf_ty_void())
    {
        *out_val = wf_val_pack(0u, BUSTER_WF_VAL_IMM, rty, 0);
    }
    else if (vector_result)
    {
        const uint32_t size = wf_type_byte_size(eng, rty);
        const int32_t slot = wf_vec_alloc_slot_cold(eng, size);
        wf_emit_vec_mem_cold(eng, true, size, 0u, WF_REG_RBP, slot);
        *out_val = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, slot);
    }
    else if (in_rax)
    {
        if (dst_reg != WF_REG_RAX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        }
        *out_val = wf_val_pack(dst_reg, 0u, rty, 0);
    }
    if (save_mask != 0u)
    {
        wf_call_restore_regs_cold(eng, save_mask);
    }
    return known;
}

// GNU C's transparent_union, on a union's definition or on a typedef of it: an argument for a parameter of the type TY may be one of its
// members, and all go where the first one would (#6261). gcc and clang ignore the attribute if the first member is a floating-point
// number or a vector, or if the members' sizes differ, and on every other type. The members are read here, since that declares the tags in
// them, too, such as sockaddr_in in glibc's __SOCKADDR_ARG. This and what follows for calls are in .text.wf_cold_end, past the hot sections, so
// that the hot code keeps its place (as in #5747).
BUSTER_WF_PRESERVE_END_COLD_OZ
static void wf_mark_transparent_cold(WfEngine* eng, uint32_t ty)
{
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    eng->decl_is_transparent = false;
    if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT && sid != 0u && sid <= eng->struct_count)
    {
        wf_ensure_struct_parsed(eng, sid);
        const uint32_t first = eng->structs[sid].first_field;
        const uint32_t first_ty = eng->struct_fields[first].field_type;
        const uint32_t flags = eng->structs[sid].overlap_flags;
        const bool anonymous = (flags & BUSTER_WF_STRUCT_HAS_ANON) != 0u; // whose own members stand in its place
        bool applies = (flags & BUSTER_WF_STRUCT_IS_UNION) != 0u && first != 0u && !wf_ty_is_float(first_ty) && !wf_ty_is_ldouble(first_ty) &&
                       !wf_ty_is_vector(eng, first_ty) && !wf_ty_is_complex(eng, first_ty);
        for (uint32_t f = first; f != 0u && applies && !anonymous; f = eng->struct_fields[f].next_field)
        {
            applies = wf_type_byte_size(eng, eng->struct_fields[f].field_type) == wf_type_byte_size(eng, first_ty);
        }
        if (applies)
        {
            const bool record = (first_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT;
            if (anonymous || (first_ty & BUSTER_WF_TY_ARRAY) != 0u || (record && wf_sysv_struct_class(eng, first_ty) != wf_sysv_struct_class(eng, ty)))
            {
                wf_fail_cold(eng, "a transparent union with an unnamed member or an array, or whose first member alone goes in other registers, is not supported");
            }
            eng->structs[sid].overlap_flags |= BUSTER_WF_STRUCT_TRANSPARENT;
        }
    }
}

// Whether T is an arithmetic type of a real number, __int128 and long double included. A bit-field isn't one.
static bool wf_ty_is_number(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u && !wf_ty_is_bitfield(t);
}

// The type of the member that an argument of the type ATY is for a parameter of the union PTY, or UINT32_MAX if it is none, as always for a
// type that isn't transparent. By gcc's manual the argument has a member's type. A pointer is also a member of the type `void*`, and a
// `void*` or a null pointer constant is every pointer; IS_ZERO says that the argument is an integer constant of the value 0. Two function
// pointers aren't told apart, nor two pointers to arrays. clang also takes a number of another type and converts it to the first member
// that is one, so that is the last choice here.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_transparent_member_cold(WfEngine* eng, uint32_t pty, uint32_t aty, bool is_zero)
{
    const WfStructInfo* const si = &eng->structs[(pty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT];
    const uint32_t given = wf_type_value(eng, wf_type_make(aty, 0u)).word;
    const bool pointer = (given & BUSTER_WF_TY_PTR_MASK) != 0u;
    uint32_t exact = UINT32_MAX;
    uint32_t number = UINT32_MAX;
    for (uint32_t f = (si->overlap_flags & BUSTER_WF_STRUCT_TRANSPARENT) != 0u ? si->first_field : 0u; f != 0u && exact == UINT32_MAX; f = eng->struct_fields[f].next_field)
    {
        const uint32_t member = wf_ty_unatomic(eng, eng->struct_fields[f].field_type);
        const bool address = (member & BUSTER_WF_TY_PTR_MASK) != 0u && (member & BUSTER_WF_TY_ARRAY) == 0u;
        const bool far = (member & given & BUSTER_WF_TY_VOID) != 0u && ((member ^ given) & (BUSTER_WF_TY_STRUCT | 3u)) == 0u; // to arrays or to functions
        const bool any = pointer ? wf_ty_is_void_pointer(member) || wf_ty_is_void_pointer(given) || far : is_zero;
        const bool numbers = wf_ty_is_number(given) && wf_ty_is_number(member);
        exact = member == given || (address && any) ? member : exact;
        number = number == UINT32_MAX && numbers ? member : number;
    }
    return exact != UINT32_MAX ? exact : number;
}

// Whether an argument of the type ATY for a parameter of the structure or vector type PTY has to be a member of a transparent union
// (#6261). Another structure isn't refused for a parameter that is no such union (#5564), but a vector of another size is.
static inline bool wf_arg_is_member(const WfEngine* eng, uint32_t pty, uint32_t aty)
{
    const bool record = (aty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    return aty != pty && (!record || (eng->structs[(pty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT].overlap_flags & BUSTER_WF_STRUCT_TRANSPARENT) != 0u ||
                          wf_record_value_invalid_cold(eng, aty, pty));
}

// AV, whose type isn't PTY, as the argument for a parameter of the structure or vector type PTY, which must be a transparent union with
// such a member (#6261). Returns the union with AV in it: where AV is if it is a structure, or else in the frame.
BUSTER_WF_PRESERVE_END_COLD_OZ
static WfVal wf_transparent_union_cold(WfEngine* eng, WfVal av, uint32_t pty)
{
    const uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
    const uint32_t member = wf_transparent_member_cold(eng, pty, aty, wf_val_is_imm(av) && wf_val_disp(av) == 0);
    WfVal result = av;
    if (member == UINT32_MAX)
    {
        wf_fail_cold(eng, BUSTER_WF_ARG_TYPE_ERROR);
    }
    else if ((member & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
    {
        const bool stack = wf_val_is_stack(av);
        result = wf_val_pack(stack ? WF_REG_RBP : wf_val_reg(av), BUSTER_WF_VAL_LVAL | (stack ? BUSTER_WF_VAL_STACK : 0u), pty, wf_val_disp(av));
    }
    else
    {
        const bool wide = wf_ty_is_i128(member) || wf_ty_is_ldouble(member);
        const int32_t slot = wf_i128_alloc_temp_cold(eng);
        if (aty != member && wf_ty_is_number(member))
        {
            av = wf_emit_cast_cold(eng, av, member, WF_REG_RAX);
        }
        if (wide)
        {
            wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot, wf_val_is_stack(av) ? WF_REG_RBP : wf_val_reg(av), wf_val_disp(av));
        }
        else
        {
            wf_load_widen_warm(eng, av, WF_REG_RAX, false); // a null pointer constant is 0 in all of the register
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, slot);
        }
        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, pty, slot);
    }
    return result;
}

BUSTER_WF_COLD_OZ
static uint32_t wf_sysv_struct_info_cold(WfEngine* eng, uint32_t ty, uint32_t* out_sz)
{
    *out_sz = wf_type_byte_size_fast(eng, ty);
    return wf_sysv_struct_class(eng, ty);
}

BUSTER_WF_COLD_END
static WfVal wf_call_full_cast_arg_cold(
    WfEngine* eng, WfVal av, uint32_t aty, bool has_param_ty, uint32_t pty, WfType param_full, bool known_nonvar_gp, uint32_t* out_aty)
{
    if (BUSTER_UNLIKELY(wf_val_is_ov(av)))
    {
        av = wf_ov_emit_addr_cold(eng, wf_ov_val_id(av), has_param_ty ? param_full : (WfType){ 0u, 0u }, WF_REG_RAX);
        aty = wf_ty_strip_bitfield(wf_val_type(av));
    }
    if (has_param_ty)
    {
        const bool p_st = (pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
        const bool a_st = (aty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
        if (BUSTER_UNLIKELY(p_st && wf_ty_is_atomic_record(eng, pty)))
        {
            av = wf_emit_atomic_argument_cold(eng, av, pty);
            aty = pty;
        }
        else if (BUSTER_UNLIKELY(p_st && wf_arg_is_member(eng, pty, aty) && !wf_ty_is_complex(eng, pty)))
        {
            av = wf_transparent_union_cold(eng, av, pty);
            aty = pty;
        }
        else if (BUSTER_UNLIKELY((p_st || a_st) && pty != aty && (wf_ty_is_complex(eng, pty) || wf_ty_is_complex(eng, aty))))
        {
            // A real argument for a complex parameter, a complex one for a real parameter, or another complex type.
            av = wf_emit_cast_cold(eng, av, pty, WF_REG_RAX);
            aty = pty;
        }
        else if (BUSTER_UNLIKELY(p_st & a_st))
        {
            if (wf_ty_is_vector(eng, pty) && wf_ty_is_vector(eng, aty))
            {
                aty = pty;
            }
        }
        else if (BUSTER_UNLIKELY(a_st) && wf_checks_on(eng))
        {
            wf_fail_cold(eng, BUSTER_WF_ARG_ERROR);
        }
        else if (!p_st && !a_st)
        {
            const bool need_cast =
                wf_ty_is_float(pty) || wf_ty_is_float(aty) ||
                (((pty | aty) & BUSTER_WF_TY_I128) != 0u) ||
                ((aty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID) ||
                wf_ty_is_ldouble(pty) || wf_ty_is_ldouble(aty) || wf_ty_is_bool(pty) ||
                (wf_ty_size_log2(pty) == 3u && (aty & BUSTER_WF_TY_ARRAY) == 0u && wf_ty_size_log2(aty) < 3u) ||
                wf_ty_size_log2(pty) < 2u;
            if (BUSTER_UNLIKELY(need_cast))
            {
                av = wf_emit_cast_cold(eng, av, pty, WF_REG_RAX);
                aty = pty;
            }
        }
    }
    else if (BUSTER_UNLIKELY((aty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID))
    {
        (void)wf_cast_invalid_cold(eng, aty, wf_ty_scalar(2u, false));
    }
    else if (known_nonvar_gp)
    {
        av = wf_emit_cast_cold(eng, av, wf_ty_scalar(2u, false), WF_REG_RAX);
        aty = wf_ty_scalar(2u, false);
    }
    else if (wf_ty_is_float(aty) && !wf_ty_is_f64(aty))
    {
        av = wf_emit_cast_cold(eng, av, wf_ty_float(true), WF_REG_RAX);
        aty = wf_ty_float(true);
    }
    else
    {
        wf_check_open_arg(eng, aty);
    }
    *out_aty = aty;
    return av;
}

BUSTER_WF_COLD_OZ
static void wf_call_full_struct_arg_cold(
    WfEngine* eng, WfVal av, uint32_t aty, bool reuse_stack, uint32_t a,
    uint32_t* io_n_gp, uint32_t* io_n_fp, uint32_t* io_stack_qwords, uint32_t* io_stack_align,
    int32_t* arg_slots, uint32_t* arg_tys, uint32_t* arg_szs, uint8_t* arg_cls, uint32_t* arg_loc, uint8_t* arg_st_cls)
{
    uint32_t ssz = 0u;
    const uint32_t scls = wf_sysv_struct_info_cold(eng, aty, &ssz);
    arg_tys[a] = aty;
    arg_szs[a] = ssz;
    if (scls == WF_SYSV_EMPTY)
    {
        arg_cls[a] = 7u;
        arg_loc[a] = 0u;
    }
    else
    {
        if (reuse_stack && wf_val_is_stack(av))
        {
            arg_slots[a] = wf_val_disp(av);
        }
        else
        {
            arg_slots[a] = wf_copy_struct_to_slot_warm(eng, av, ssz);
        }
        uint8_t gp0 = 0u;
        uint8_t fp0 = 0u;
        if (BUSTER_UNLIKELY(scls == WF_SYSV_X87))
        {
            *io_stack_qwords = wf_sysv_stack_align(eng, aty, scls) >= 16u ? (*io_stack_qwords + 1u) & ~1u : *io_stack_qwords;
            arg_cls[a] = 3u;
            arg_loc[a] = *io_stack_qwords;
            *io_stack_qwords += 2u;
        }
        else if (wf_sysv_assign_struct_regs(scls, io_n_gp, io_n_fp, &gp0, &fp0))
        {
            arg_cls[a] = 1u;
            arg_st_cls[a] = (uint8_t)scls;
            arg_loc[a] = (gp0 & 7u) | ((uint32_t)(fp0 & 7u) << 4);
        }
        else
        {
            const uint32_t qws = (ssz + 7u) >> 3;
            const uint32_t al = wf_sysv_stack_align(eng, aty, scls);
            if (al >= 16u)
            {
                *io_stack_qwords = (*io_stack_qwords + al / 8u - 1u) & ~(al / 8u - 1u);
                *io_stack_align = al > *io_stack_align ? al : *io_stack_align;
            }
            arg_cls[a] = 3u;
            arg_loc[a] = *io_stack_qwords;
            *io_stack_qwords += (qws > 0u ? qws : 1u);
        }
    }
}

BUSTER_WF_COLD_OZ
static void wf_call_full_ret_x87_cold(WfEngine* eng, int32_t ret_slot)
{
    wf_em_rr(eng, WF_MOP_XOR_RR | (2u << 6), WF_REG_R11, WF_REG_R11);
    wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, ret_slot + 8);
    wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_RBP, ret_slot); // fstpt
}

BUSTER_WF_WARM_OZ
static WfVal wf_emit_str_lit_val_warm(WfEngine* eng, uint32_t tok_p, uint8_t dst);
BUSTER_WF_WARM_OZ
static void wf_emit_load_warm(WfEngine* eng, WfVal v, uint8_t dst_reg);

static inline void wf_emit_str_lit_warm(WfEngine* eng, uint32_t tok_p, uint8_t dst)
{
    (void)wf_emit_str_lit_val_warm(eng, tok_p, dst);
}
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_flush_mops_cold(WfEngine* eng);

// The arguments between ASTART and the `)` of a call, one of which has brackets or a `?`: a comma in them, or in front of its `:`, is an operator.
BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_call_scan_args_brackets_cold(WfEngine* eng, uint32_t astart, uint32_t rparen_pos, uint32_t* arg_e)
{
    uint32_t nargs = 0u;
    while (astart < rparen_pos && !eng->failed)
    {
        const uint32_t end = wf_find_comma(eng->tile->kind, astart, rparen_pos);
        if (BUSTER_UNLIKELY(nargs >= BUSTER_WF_MAX_PARAMS))
        {
            wf_fail_cold(eng, "call argument count exceeds BUSTER_WF_MAX_PARAMS");
        }
        else
        {
            arg_e[nargs] = end;
            nargs += 1u;
            astart = end + 1u;
        }
    }
    return nargs;
}

// One array of delimiters serves both directions of argument traversal.
// A comma ends one argument and starts the next. Do not report overflow
// until the entire range is known to have no comma that is an operator.
BUSTER_WF_COLD_OZ
static uint32_t wf_call_cuts(WfEngine* eng, uint32_t lp, uint32_t rp, uint32_t* cuts)
{
    const WfTile* const tile = eng->tile;
    const uint8_t pd = tile->paren_depth[lp];
    const uint8_t bd = tile->brace_depth[lp];
    const __m512i ramp = _mm512_load_si512((const void*)wf_iota64);
    uint32_t n = 0u;
    bool operators = false;
    for (uint32_t pos = lp + 1u; pos < rp; pos += 64u)
    {
        const uint64_t live = _bzhi_u64(UINT64_MAX, rp - pos < 64u ? rp - pos : 64u);
        const __m512i vk = _mm512_loadu_si512((const void*)(tile->kind + pos));
        // As in wf_may_have_comma_operator.
        if (((_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LBRACKET)) | _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_QUESTION))) & live) != 0u)
        {
            operators = true;
            break;
        }
        uint64_t take = live & wf_comma_lanes(tile, pos, vk, pd, bd);
        while (take != 0u && n < BUSTER_WF_MAX_PARAMS)
        {
            const __m512i loc = _mm512_maskz_compress_epi8((__mmask64)take, ramp);
            const __m512i offsets = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(loc));
            const uint32_t count = (uint32_t)__builtin_popcountll(take);
            const uint32_t store = count < 16u ? count : 16u;
            const uint32_t room = BUSTER_WF_MAX_PARAMS - n;
            const __mmask16 mask = (__mmask16)_bzhi_u32(UINT32_MAX, room < store ? room : store);
            _mm512_mask_storeu_epi32(cuts + n + 1u, mask, _mm512_add_epi32(offsets, _mm512_set1_epi32((int)pos)));
            n += store;
            take = count <= 16u ? 0u : (take & ~_pdep_u64(UINT64_C(0xffff), take));
        }
    }
    if (operators)
    {
        n = wf_call_scan_args_brackets_cold(eng, lp + 1u, rp, cuts + 1u);
    }
    else if (n >= BUSTER_WF_MAX_PARAMS)
    {
        if (n > BUSTER_WF_MAX_PARAMS || cuts[BUSTER_WF_MAX_PARAMS] + 1u < rp)
        {
            wf_fail_cold(eng, "call argument count exceeds BUSTER_WF_MAX_PARAMS");
        }
        n = BUSTER_WF_MAX_PARAMS;
    }
    else if (cuts[n] + 1u < rp)
    {
        n += 1u;
        cuts[n] = rp;
    }
    return n;
}

// Makes room for a call's stack_bytes of stack arguments when one is aligned to more than 16 bytes (#6029), at a multiple
// of stack_align, and returns the slot that keeps the stack pointer for after the call. The frame keeps only 16.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_call_align_stack_cold(WfEngine* eng, uint32_t stack_bytes, uint32_t stack_align)
{
    eng->fn_next_slot -= 8;
    const int32_t slot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RSP, WF_REG_RBP, 0u, 0u, slot));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, (int32_t)stack_bytes));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, -(int32_t)stack_align));
    return slot;
}

// Points rdi, where a callee takes the address of a result in memory, at the first multiple of ret_align in the
// temporary at ret_slot, which has ret_align - 16 bytes to spare. The frame keeps only 16, and realigning it instead
// would refuse the call in a function that can't be (#6043).
BUSTER_WF_PRESERVE_COLD
static void wf_call_align_ret_cold(WfEngine* eng, int32_t ret_slot, uint32_t ret_align)
{
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, ret_slot + (int32_t)ret_align - 16));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RI, 3u, WF_REG_RDI, 0u, 0u, 0u, -(int32_t)ret_align));
}

// Returns the slot of wf_call_align_stack_cold, or 0 when the arguments need no more than the frame's alignment.
BUSTER_WF_COLD_OZ
static int32_t wf_call_emit_stack_args_cold(
    WfEngine* eng, uint32_t nargs, uint32_t stack_bytes, uint32_t stack_align,
    const uint8_t* arg_cls, const uint32_t* arg_loc, const uint32_t* arg_tys,
    const uint32_t* arg_szs, const int32_t* arg_slots)
{
    int32_t rsp_slot = 0;
    wf_maybe_flush_mops(eng);
    if (BUSTER_UNLIKELY(stack_align > 16u))
    {
        rsp_slot = wf_call_align_stack_cold(eng, stack_bytes, stack_align);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, (int32_t)stack_bytes));
    }
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        if (arg_cls[a] != 3u)
        {
            continue;
        }
        const int32_t dst_off = (int32_t)arg_loc[a] * 8;
        const uint32_t aty = arg_tys[a];
        const bool is_st = ((aty & BUSTER_WF_TY_STRUCT) != 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(aty) || wf_ty_is_ldouble(aty);
        if (is_st)
        {
            wf_emit_rep_movsb_cold(eng, WF_REG_RSP, dst_off, WF_REG_RBP, arg_slots[a], arg_szs[a]);
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, arg_slots[a]));
            // Store [rsp + dst_off] via raw SIB encoding (avoids km_sib scalar fallback in wf_encode_flush!).
            uint8_t st[8] = { 0x48u, 0x89u, 0x84u, 0x24u, 0, 0, 0, 0 };
            memcpy(st + 4, &dst_off, 4u);
            wf_emit_raw_cold(eng, st, 8u);
        }
    }
    return rsp_slot;
}

BUSTER_WF_COLD_OZ
static WfVal wf_emit_call_full_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t lparen_pos, uint32_t rparen_pos,
    uint8_t dst_reg, uint32_t outer_live, WfVal indirect_callee, bool is_indirect)
{
    WfVal result = 0u;
    bool done = false;
    const WfTile* const tile = eng->tile;
    uint32_t cuts[BUSTER_WF_MAX_PARAMS + 1u];
    cuts[0] = lparen_pos;
    uint32_t nargs = 0u;
    const uint32_t astart = lparen_pos + 1u;
    WfBind fb = !is_indirect ? eng->binds[fn_id] : 0u;
    if (BUSTER_UNLIKELY(!is_indirect && fn_id != 0u && wf_bind_sym_kind(fb) == WF_SYM_NONE))
    {
        const WfNamedBuiltinRow* const row = wf_named_builtin_find_cold(eng, fn_id);
        done = row != NULL && wf_eval_named_builtin_cold(eng, row, lparen_pos, rparen_pos, dst_reg, outer_live, &result);
        if (!done)
        {
            const WfAtomicBuiltin* const ab = wf_atomic_builtin_of(eng, fn_id);
            done = ab != NULL && wf_eval_named_atomic_cold(eng, ab, lparen_pos, rparen_pos, dst_reg, outer_live, &result);
            if (!done)
            {
                const WfSyncBuiltin* const sb = wf_sync_builtin_of(eng, fn_id);
                if (sb != NULL)
                {
                    result = wf_eval_sync_builtin_cold(eng, sb, lparen_pos, rparen_pos, dst_reg, outer_live);
                    done = true;
                }
            }
            if (!done)
            {
                const WfC11AtomicBuiltin* const cb = wf_c11_atomic_of(eng, fn_id);
                if (cb != NULL)
                {
                    result = wf_eval_c11_atomic_cold(eng, cb, lparen_pos, rparen_pos, dst_reg, outer_live);
                    done = true;
                }
            }
        }
    }
    if (!done && astart < rparen_pos)
    {
        nargs = wf_call_cuts(eng, lparen_pos, rparen_pos, cuts);
    }

    if (!done)
    {
        if (BUSTER_UNLIKELY(!is_indirect && fn_id != 0u && eng->fn_proto_idx[fn_id] != 0u))
        {
            wf_materialize_fn_proto_cold(eng, fn_id);
            fb = eng->binds[fn_id];
        }
        if (!is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC)
        {
            wf_call_count_check_cold(eng, fb, nargs);
        }
        else if (is_indirect)
        {
            wf_call_through_check_cold(eng, wf_val_type(indirect_callee), nargs);
        }
        const uint32_t cal_ty = is_indirect ? wf_val_type(indirect_callee) : 0u;
        if (BUSTER_UNLIKELY(is_indirect && (cal_ty & BUSTER_WF_TY_PTR_MASK) == 0u && !wf_ty_is_fn_type(cal_ty) && wf_checks_on(eng)))
        {
            wf_fail_cold(eng, "called object is not a function or function pointer");
        }
        uint32_t sig_idx = !is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC ? wf_bind_fn_sig(fb) : 0u;
        const bool plain_sig = !is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC && wf_bind_fn_has_plain_sig(fb);
        const uint32_t plain_off = plain_sig ? wf_bind_fn_plain_off(fb) : 0u;
        const uint32_t plain_np = plain_sig ? wf_bind_fn_plain_nparams(fb) : 0u;
        uint32_t fn_ret_ty = 0u;
        const bool fn_ret_ok = is_indirect && wf_ty_fnptr_desc_get(eng, cal_ty, &fn_ret_ty);
        if (fn_ret_ok)
        {
            const uint32_t did = wf_ty_fnptr_desc_id(cal_ty);
            sig_idx = eng->arr_info[did].elem_stride;
        }
        const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
        const uint32_t rty = is_indirect
                                 ? (fn_ret_ok
                                        ? fn_ret_ty
                                        : ((cal_ty & BUSTER_WF_TY_PTR_MASK) != 0u
                                               ? wf_ty_deref(cal_ty & ~BUSTER_WF_TY_VOID)
                                               : wf_ty_scalar(2u, false)))
                                 : (wf_bind_sym_kind(fb) == WF_SYM_FUNC ? wf_val_type(fb) : wf_ty_scalar(2u, false));
        const bool ret_is_ld = wf_ty_is_ldouble(rty);
        const bool ret_is_struct = ((rty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT) || wf_ty_is_i128(rty) || ret_is_ld;
        uint32_t ret_cls = 0u;
        uint32_t ret_st_sz = 0u;
        if (ret_is_struct)
        {
            wf_check_result_type(eng, rty);
            const uint8_t call_target_bits = is_indirect ? eng->cur_fn_target_bits : wf_fn_target_of(eng, fn_id);
            if (call_target_bits == 0u && !is_indirect && sig != NULL && !ret_is_ld && !wf_ty_is_i128(rty) && sig->ret_plan != 0u)
            {
                ret_cls = (uint32_t)(sig->ret_plan & 15u);
                ret_st_sz = (uint32_t)(sig->ret_plan >> 4);
            }
            else
            {
                ret_st_sz = wf_type_byte_size(eng, rty);
                ret_cls = wf_sysv_ret_class(eng, rty, call_target_bits);
            }
        }
        const bool ret_is_x87 = ret_is_struct && (ret_cls == WF_SYSV_X87 || ret_cls == WF_SYSV_X87_PAIR);
        const bool use_sret = ret_is_struct && ret_cls == WF_SYSV_MEMORY;

        // A result in memory that asks for more than 16 bytes has an address known only at the call, in dst_reg after it.
        const uint32_t ret_align = use_sret ? wf_type_align(eng, rty) : 0u;
        const bool ret_in_reg = !ret_is_struct || ret_align > 16u;

        int32_t ret_slot = 0;
        if (ret_is_struct)
        {
            eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
            (void)wf_frame_sub(eng, (ret_st_sz > 0u ? ((ret_st_sz + 15u) & ~15u) : 16u) + (ret_align > 16u ? ret_align - 16u : 0u));
            ret_slot = eng->fn_next_slot;
        }

        const uint32_t save_mask = ret_in_reg ? (outer_live & ~(UINT32_C(1) << dst_reg)) : outer_live;
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }

        // Reuse stack slot or callee-saved reg directly for indirect callee; only spill scratch/memory callees.
        int32_t fn_ptr_slot = 0;
        uint8_t fn_ptr_reg = 0xffu;
        if (is_indirect)
        {
            const uint8_t cr = wf_val_reg(indirect_callee);
            if ((indirect_callee & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u &&
                (cr == WF_REG_RBX || cr >= WF_REG_R12))
            {
                fn_ptr_reg = cr;
            }
            else if (wf_val_is_stack(indirect_callee) && (indirect_callee & BUSTER_WF_VAL_LVAL) != 0u &&
                     (cal_ty & BUSTER_WF_TY_ARRAY) == 0u && wf_ty_size_log2(cal_ty) == 3u)
            {
                fn_ptr_slot = wf_val_disp(indirect_callee);
            }
            else
            {
                eng->fn_next_slot -= 8;
                fn_ptr_slot = eng->fn_next_slot;
                wf_emit_load_warm(eng, indirect_callee, WF_REG_RAX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, fn_ptr_slot));
            }
        }

        static const uint8_t gp_regs[6] = {
            WF_REG_RDI,
            WF_REG_RSI,
            WF_REG_RDX,
            WF_REG_RCX,
            WF_REG_R8,
            WF_REG_R9,
        };
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const bool known_nonvar_gp = (sig == NULL && !is_indirect && wf_bind_sym_kind(fb) == WF_SYM_FUNC);
        uint32_t n_gp = use_sret ? 1u : 0u;
        uint32_t n_fp = 0u;
        uint32_t stack_qwords = 0u;
        uint32_t stack_align = 16u;
        int32_t arg_slots[BUSTER_WF_MAX_PARAMS];
        WfVal arg_leaf[BUSTER_WF_MAX_PARAMS];
        uint32_t arg_tys[BUSTER_WF_MAX_PARAMS];
        uint32_t arg_szs[BUSTER_WF_MAX_PARAMS];
        uint8_t arg_cls[BUSTER_WF_MAX_PARAMS]; // 0=GP1 slot, 1=SysV reg struct, 2=XMM slot, 3=STACK, 4=leaf GP, 5=leaf GP w64, 6=leaf STR, 7=empty
        uint32_t arg_loc[BUSTER_WF_MAX_PARAMS]; // the register, or on the stack the offset in eightbytes
        uint8_t arg_st_cls[BUSTER_WF_MAX_PARAMS];
        for (uint32_t a = 0u; a < nargs; a += 1u)
        {
            if (BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 128u)))
            {
                wf_flush_mops_cold(eng);
            }
            const uint32_t as = cuts[a] + 1u;
            const uint32_t ae = cuts[a + 1u];
            const bool single_tok = (ae == as + 1u);
            const uint8_t k0 = single_tok ? kinds[as] : 0u;
            const bool has_param_ty = (sig != NULL && a < sig->nparams) || (plain_sig && a < plain_np);
            const uint32_t pword = (sig != NULL && a < sig->nparams)
                                       ? wf_fn_sig_param_word(eng, sig, a)
                                       : ((plain_sig && a < plain_np) ? eng->fn_sig_ext_words[plain_off + a] : 0u);
            const uint32_t pty = has_param_ty ? wf_param_word_type(eng, pword) : 0u;
            const bool pty_plain_gp =
                !has_param_ty ||
                (((pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128 | BUSTER_WF_TY_ARRAY)) == 0u) &&
                 !wf_ty_is_ldouble(pty) && !wf_ty_is_bool(pty) && wf_ty_size_log2(pty) >= 2u);

            // Unified single-token leaf check: zero-spill deferred GP/imm/str leaves + single binds[] lookup for struct/FP leaves!
            WfVal av = 0u;
            bool is_leaf_ident = false;
            bool have_av = false;
            if (BUSTER_LIKELY(single_tok))
            {
                if (k0 == WF_TOK_IDENT)
                {
                    const WfVal lv = eng->binds[datas[as]]; // read here: a conversion before can have made a new name, which moves the table
                    if (wf_bind_is_fast(lv))
                    {
                        const uint32_t raw_ty = wf_val_type(lv);
                        const uint32_t rm = (raw_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                        if (n_gp < 6u && pty_plain_gp && (raw_ty & rm) == 0u)
                        {
                            (void)(has_param_ty && wf_convert_arg_invalid(eng, pty, lv));
                            const bool w64 = has_param_ty && wf_ty_size_log2(pty) == 3u && wf_ty_size_log2(raw_ty) < 3u;
                            arg_leaf[a] = lv;
                            arg_cls[a] = w64 ? 5u : 4u;
                            arg_loc[a] = n_gp++;
                            continue;
                        }
                        av = BUSTER_UNLIKELY(wf_has_atomic_objects(eng)) ? wf_emit_atomic_read_cold(eng, lv) : lv;
                        is_leaf_ident = true;
                        have_av = true;
                    }
                }
                else if (k0 == WF_TOK_INT)
                {
                    if (n_gp < 6u && pty_plain_gp)
                    {
                        const bool w64 = has_param_ty && wf_ty_size_log2(pty) == 3u;
                        arg_leaf[a] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[as]);
                        (void)(has_param_ty && wf_convert_arg_invalid(eng, pty, arg_leaf[a]));
                        arg_cls[a] = w64 ? 5u : 4u;
                        arg_loc[a] = n_gp++;
                        continue;
                    }
                    av = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[as]);
                    have_av = true;
                }
                else if (k0 == WF_TOK_STR && n_gp < 6u && pty_plain_gp)
                {
                    if (has_param_ty)
                    {
                        wf_convert_string_arg(eng, pty, as);
                    }
                    arg_cls[a] = 6u;
                    arg_loc[a] = n_gp++;
                    continue;
                }
            }
            if (!have_av)
            {
                av = wf_lower_expr_slice(eng, as, ae, WF_REG_RAX);
            }
            (void)(has_param_ty && wf_convert_arg_invalid(eng, pty, av));
            uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
            // Convert to declared parameter type if known, or apply C17 default variadic promotion (float -> double)!
            // A computed value of the parameter's own narrow type is converted too: the caller owns the extension to
            // 32 bits (#5557), and the register of such a value is not always extended (an assignment's value).
            if ((has_param_ty && (pty != aty || (wf_ty_is_narrow_int(pty) && (av & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u))) ||
                (!has_param_ty && BUSTER_UNLIKELY(wf_ty_is_float(aty) || wf_ty_is_ldouble(aty) ||
                                                  ((aty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID))))
            {
                const WfType param_full = has_param_ty ? wf_param_word_full(eng, pword) : (WfType){ 0u, 0u };
                av = wf_call_full_cast_arg_cold(eng, av, aty, has_param_ty, pty, param_full, known_nonvar_gp, &aty);
            }

            const bool is_ld = wf_ty_is_ldouble(aty);
            const bool is_st = ((aty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT) || wf_ty_is_i128(aty) || is_ld;
            uint32_t* arg_n_fp = &n_fp;
#if BUSTER_WF_OPT
            // A variadic function's unnamed argument never goes in a ymm or zmm register: no vector register is left for it.
            // An old-style function's signature is variadic too, but has no parameters.
            uint32_t no_fp_left = 8u;
            if (is_st && !has_param_ty && sig != NULL && sig->nparams != 0u && wf_fn_sig_is_variadic(sig) && wf_sysv_is_wide(wf_sysv_struct_class(eng, aty)))
            {
                arg_n_fp = &no_fp_left;
            }
#endif
            if (is_st)
            {
                wf_call_full_struct_arg_cold(eng, av, aty, is_leaf_ident || a + 1u == nargs, a,
                                             &n_gp, arg_n_fp, &stack_qwords, &stack_align, arg_slots, arg_tys, arg_szs, arg_cls, arg_loc, arg_st_cls);
            }
            else
            {
                wf_emit_load_warm(eng, av, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                const int32_t slot = eng->fn_next_slot;
                arg_slots[a] = slot;
                wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, slot);
                if (BUSTER_UNLIKELY(wf_ty_is_float(aty)))
                {
                    arg_tys[a] = aty;
                    if (n_fp < 8u)
                    {
                        arg_cls[a] = 2u;
                        arg_loc[a] = n_fp++;
                    }
                    else
                    {
                        arg_cls[a] = 3u;
                        arg_loc[a] = stack_qwords;
                        stack_qwords += 1u;
                    }
                }
                else if (BUSTER_LIKELY(n_gp < 6u))
                {
                    arg_cls[a] = 0u;
                    arg_loc[a] = n_gp++;
                }
                else
                {
                    arg_tys[a] = aty;
                    arg_cls[a] = 3u;
                    arg_loc[a] = stack_qwords;
                    stack_qwords += 1u;
                }
            }
        }

        // Reserve the outgoing stack argument area, aligned to 16 or its most aligned argument, if any stack args exist!
        int32_t rsp_slot = 0;
        const uint32_t stack_bytes = ((stack_qwords * 8u) + 15u) & ~15u;
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->trace_on != 0u))
        {
            const uint8_t cf = (uint8_t)(2u | (nargs > 6u || use_sret || n_fp > 0u ? 1u : 0u) | (is_indirect ? 4u : 0u) | (use_sret ? 8u : 0u));
            wf_rec_event_cold(eng, WF_REV_CALL, WF_TOK_LPAREN, rty, 0u, 0u, cf, lparen_pos, nargs);
            if (eng->census != NULL)
            {
                uint32_t starts[BUSTER_WF_MAX_PARAMS];
                for (uint32_t a = 0u; a < nargs; a += 1u)
                {
                    starts[a] = cuts[a] + 1u;
                }
                wf_census_call_args_cold(eng, starts, cuts + 1u, nargs);
            }
        }
#endif
        if (BUSTER_UNLIKELY(stack_bytes != 0u))
        {
            rsp_slot = wf_call_emit_stack_args_cold(eng, nargs, stack_bytes, stack_align, arg_cls, arg_loc, arg_tys, arg_szs, arg_slots);
        }
        if (BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 256u)))
        {
            wf_flush_mops_cold(eng);
        }

        // Load GP & XMM argument registers (ordered branches eliminate indirect jump table mispredicts):
        if (BUSTER_UNLIKELY(ret_align > 16u))
        {
            wf_call_align_ret_cold(eng, ret_slot, ret_align);
        }
        else if (use_sret)
        {
            wf_em_d(eng, WF_MOP_LEA_DISP | (3u << 6), WF_REG_RDI, WF_REG_RBP, ret_slot);
        }
        for (uint32_t a = 0u; a < nargs; a += 1u)
        {
            const uint8_t cls = arg_cls[a];
            if (cls >= 4u && cls <= 6u)
            {
                const uint8_t areg = gp_regs[arg_loc[a]];
                if (BUSTER_UNLIKELY(cls == 6u))
                {
                    wf_emit_str_lit_warm(eng, cuts[a] + 1u, areg);
                }
                else
                {
                    const WfVal lv = arg_leaf[a];
                    if (cls == 5u && wf_val_is_imm(lv) && (wf_val_type(lv) & BUSTER_WF_TY_UNSIGNED) == 0u)
                    {
                        wf_em_d(eng, WF_MOP_MOV_RI32 | (3u << 6), areg, 0u, wf_val_disp(lv));
                    }
                    else
                    {
                        wf_load_widen_warm(eng, lv, areg, cls == 5u);
                    }
                }
            }
            else if (cls == 0u)
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), gp_regs[arg_loc[a]], WF_REG_RBP, arg_slots[a]);
            }
            else if (cls == 1u)
            {
                wf_emit_sysv_struct_arg_load_warm(eng, arg_st_cls[a], arg_szs[a], arg_loc[a] & 7u, arg_loc[a] >> 4, arg_slots[a]);
            }
            else if (cls == 2u)
            {
                wf_emit_xmm_mem_cold(eng, false, wf_ty_is_f64(arg_tys[a]), (uint8_t)arg_loc[a], WF_REG_RBP, arg_slots[a]);
            }
        }

        // Set al = n_fp for SysV variadic / unknown-sig / indirect / FP calls; omit for known non-variadic GP calls.
        if (is_indirect || sig == NULL || wf_fn_sig_is_variadic(sig) || n_fp != 0u)
        {
            wf_em_d(eng, WF_MOP_MOV_RI32 | (2u << 6), WF_REG_RAX, 0u, (int32_t)n_fp);
        }

        if (is_indirect)
        {
            if (fn_ptr_reg != 0xffu)
            {
                wf_em_rr(eng, WF_MOP_CALL_REG | (3u << 6), fn_ptr_reg, 0u);
            }
            else
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), WF_REG_R11, WF_REG_RBP, fn_ptr_slot);
                wf_em_rr(eng, WF_MOP_CALL_REG | (3u << 6), WF_REG_R11, 0u);
            }
            BUSTER_WF_CENSUS_NOTE_CALL(eng, false);
        }
        else
        {
            uint32_t sym_idx = eng->ident_sym_idx[fn_id];
            if (sym_idx == 0u)
            {
                sym_idx = wf_intern_undef_sym_cold(eng, fn_id);
            }
            wf_em_raw(eng, WF_MOP_CALL_REL32 | (3u << 6) | (BUSTER_WF_MOP_FLAG_RELOC << 20), sym_idx);
            BUSTER_WF_CENSUS_NOTE_CALL(eng, false);
        }

        if (BUSTER_UNLIKELY(stack_bytes != 0u))
        {
            if (BUSTER_UNLIKELY(rsp_slot != 0))
            {
                wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), WF_REG_RSP, WF_REG_RBP, rsp_slot);
            }
            else
            {
                wf_em_d(eng, WF_MOP_ADD_RI | (3u << 6), WF_REG_RSP, 0u, (int32_t)stack_bytes);
            }
        }

        if (!ret_in_reg)
        {
            if (BUSTER_UNLIKELY(ret_is_x87))
            {
                wf_call_full_ret_x87_cold(eng, ret_slot);
                if (ret_cls == WF_SYSV_X87_PAIR)
                {
                    wf_call_full_ret_x87_cold(eng, ret_slot + 16); // st(1), the imaginary part, is now st(0)
                }
            }
            else if (!use_sret)
            {
                wf_emit_sysv_struct_ret_store_warm(eng, ret_cls, ret_st_sz, ret_slot);
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
            result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, ret_slot);
        }
        else
        {
            uint8_t out_r = WF_REG_RAX;
            if (BUSTER_UNLIKELY(wf_ty_is_float(rty)))
            {
                wf_emit_xmm_mov_gp_cold(eng, false, wf_ty_is_f64(rty), 0u, dst_reg);
                out_r = dst_reg;
            }
            else if (wf_ty_is_narrow_int(rty))
            {
                wf_emit_call_ret_narrow_cold(eng, rty, dst_reg);
                out_r = dst_reg;
            }
            else if (dst_reg != WF_REG_RAX)
            {
                wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), dst_reg, WF_REG_RAX);
                out_r = dst_reg;
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
            // A callee returns the address of its result in memory in rax.
            result = wf_val_pack(out_r, ret_is_struct ? BUSTER_WF_VAL_LVAL : 0u, rty, 0);
        }
    }
    return result;
}

// The type that the `__typeof__` at *pos_io names, with its qualifiers. GNU C evaluates an expression whose type has a variable
// size, as sizeof does (#6227): in clang and gcc once for each declarator that follows, but a size in a type name only once.
BUSTER_WF_PRESERVE_COLD
static WfType wf_parse_typeof_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfWalk walk)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io + 1u;
    WfType result = wf_type_int(WF_RANK_INT, false);
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        const uint8_t pd = pdepths[p];
        const uint32_t inner_s = p + 1u;
        const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, inner_s, limit, pd);
        p = end_p < limit ? end_p + 1u : limit;
        if (inner_s < end_p)
        {
            // `__extension__` starts a type name or an expression.
            if (wf_can_start_type(eng, kinds[inner_s], datas[inner_s]) && wf_parse_type_name_cold(eng, inner_s, end_p + 1u, walk, &result) != 0u)
            {
                // A type name, which result has now.
            }
            else
            {
                uint32_t str_bytes = 0u;
                const WfExprInfo operand = wf_infer_expr_type_cold(eng, inner_s, end_p, &str_bytes);
                result = operand.type;
                if (BUSTER_UNLIKELY((operand.flags & BUSTER_WF_EXPR_BIT_FIELD) != 0u) && wf_checks_on(eng))
                {
                    wf_fail_cold(eng, "typeof of a bit-field");
                }
                const bool runs = walk.mode != WF_WALK_TYPE && wf_type_runs_cold(eng, inner_s, end_p, result.word);
                if (BUSTER_UNLIKELY(runs && (walk.mode == WF_WALK_SIZES || !wf_ty_varies_cold(eng, result.word, true))))
                {
                    result.word = wf_val_type(wf_lower_expr_slice_ex(eng, inner_s, end_p, WF_REG_RAX, walk.live));
                }
                if (str_bytes != 0u && wf_type_is_pointer(result))
                {
                    result = wf_str_array_type_cold(eng, result, str_bytes);
                }
            }
        }
    }
    *pos_io = p;
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_atomic_rmw_cold(WfEngine* eng, uint8_t kw, uint32_t arg_s, uint32_t end_p, bool has_lparen, uint8_t dst_reg, uint32_t outer_live)
{
    WfVal result;
    uint32_t args_s[6] = { 0u };
    uint32_t args_e[6] = { 0u };
    uint32_t nargs = 0u;
    if (!has_lparen || !wf_atomic_kw_scan_args_cold(eng, kw, arg_s, end_p, args_s, args_e, &nargs))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    else
    {
        const uint32_t clob = (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RDX) |
                              (UINT32_C(1) << WF_REG_R10) | (UINT32_C(1) << WF_REG_R11);
        const uint32_t save_mask = outer_live & clob & ~(UINT32_C(1) << dst_reg);
        if (save_mask != 0u)
        {
            wf_call_save_regs_cold(eng, save_mask);
        }

        const uint32_t arg_live = outer_live & ~BUSTER_WF_LIVE_PLACE;
        const WfVal pv = wf_lower_expr_slice_ex(eng, args_s[0], args_e[0], WF_REG_RAX, arg_live);
        uint32_t val_ty = 0u;
        bool ok_ty = !eng->failed && wf_atomic_builtin_check_cold(eng, kw, wf_ty_strip_bitfield(wf_val_type(pv)), &val_ty);
        int32_t pslot = 0;
        uint32_t obj_size = 0u;
        uint32_t obj_align = 1u;
        WfType base_plain = wf_type_of_word(0u);
        if (ok_ty)
        {
            const WfAtomicPtrInfo pinfo = wf_atomic_expr_pointee_info_cold(eng, args_s[0], args_e[0], val_ty);
            obj_size = wf_type_byte_size(eng, val_ty);
            obj_align = pinfo.align;
            base_plain = wf_atomic_strip_pointee_cold(eng, pinfo.target);
            if (!wf_atomic_require_ptr_info_cold(eng, pinfo) || wf_atomic_reject_const_cold(eng, pinfo.is_const))
            {
                ok_ty = false;
            }
            else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N && nargs >= 3u)
            {
                ok_ty = wf_atomic_check_aux_ptr_cold(eng, args_s[1], args_e[1], base_plain,
                                                     "atomic compare-exchange expected pointer has incompatible pointee type", NULL) &&
                        wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], base_plain, "incompatible value type for atomic builtin");
                for (uint32_t ai = 3u; ai < nargs && ok_ty; ai += 1u)
                {
                    ok_ty = wf_atomic_expr_assign_compat_cold(eng, args_s[ai], args_e[ai],
                                                              ai == 3u ? wf_type_int(WF_RANK_BOOL, false) : wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
            }
            else if (nargs >= 2u)
            {
                const bool is_ptr_arith = (wf_type_is_pointer(base_plain) || wf_atomic_is_deep_ptr(eng, base_plain.word)) &&
                                          (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH ||
                                           kw == WF_TOK_KW_ATOMIC_FETCH_ADD || kw == WF_TOK_KW_ATOMIC_FETCH_SUB);
                const WfType want_ty = is_ptr_arith ? wf_type_of_word(wf_ty_scalar(3u, false)) : base_plain;
                ok_ty = wf_atomic_expr_assign_compat_cold(eng, args_s[1], args_e[1], want_ty, "incompatible value type for atomic builtin");
                if (ok_ty && nargs >= 3u)
                {
                    ok_ty = wf_atomic_expr_assign_compat_cold(eng, args_s[2], args_e[2], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
            }
            if (ok_ty)
            {
                wf_emit_load_lval(eng, pv, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                pslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
            }
        }

        if (!ok_ty)
        {
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
            result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        else if (obj_align < obj_size)
        {
            WfAtomicValOp op = WF_AV_XCHG;
            switch (kw)
            {
                case WF_TOK_KW_ATOMIC_EXCHANGE_N: op = WF_AV_XCHG; break;
                case WF_TOK_KW_ATOMIC_CMPXCHG_N: op = WF_AV_CMPXCHG; break;
                case WF_TOK_KW_ATOMIC_ADD_FETCH: op = WF_AV_ADD_FETCH; break;
                case WF_TOK_KW_ATOMIC_SUB_FETCH: op = WF_AV_SUB_FETCH; break;
                case WF_TOK_KW_ATOMIC_FETCH_ADD: op = WF_AV_FETCH_ADD; break;
                case WF_TOK_KW_ATOMIC_FETCH_SUB: op = WF_AV_FETCH_SUB; break;
                case WF_TOK_KW_ATOMIC_FETCH_OR: op = WF_AV_FETCH_OR; break;
                case WF_TOK_KW_ATOMIC_FETCH_AND: op = WF_AV_FETCH_AND; break;
                case WF_TOK_KW_ATOMIC_FETCH_XOR: op = WF_AV_FETCH_XOR; break;
                default: break;
            }
            result = wf_eval_atomic_unaligned_cold(eng, op, pslot, val_ty, base_plain, args_s, args_e, nargs, dst_reg, arg_live);
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
        }
        else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N && nargs >= 3u)
        {
            const WfVal ev = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            wf_emit_load_lval(eng, ev, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t eslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eslot));

            WfVal dv = wf_lower_expr_slice_ex(eng, args_s[2], args_e[2], WF_REG_RAX, arg_live);
            const bool is_16b = wf_ty_is_i128(val_ty);
            if (is_16b)
            {
                if (!eng->failed && wf_val_type(dv) != val_ty)
                {
                    dv = wf_emit_cast_cold(eng, dv, val_ty, WF_REG_RAX);
                }
                if (!eng->failed)
                {
                    const int32_t dslot = wf_i128_alloc_temp_cold(eng);
                    const uint8_t dbase = wf_val_is_stack(dv) ? WF_REG_RBP : wf_val_reg(dv);
                    wf_emit_i128_copy_cold(eng, WF_REG_RBP, dslot, dbase, wf_val_disp(dv));
                    for (uint32_t ai = 3u; ai < nargs && !eng->failed; ai += 1u)
                    {
                        if (wf_arg_needs_eval_cold(eng, args_s[ai], args_e[ai]))
                        {
                            wf_eval_atomic_arg_cold(eng, args_s[ai], args_e[ai], ai == 3u ? wf_ty_bool() : wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
                        }
                    }
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
                    const uint32_t eh_s = eng->label_count++;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_s));
                    wf_eh_note_pending_cold(eng, eh_s, WF_EH_EV_REG_AT_RSP, BUSTER_WF_TARGET_DWARF_RBX, 0u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, WF_REG_R10, 0u, 0u, 8));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RBX, WF_REG_RBP, 0u, 0u, dslot));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, dslot + 8));
                    static const uint8_t cx16b[5] = { 0xF0u, 0x49u, 0x0Fu, 0xC7u, 0x0Bu };
                    wf_emit_raw_cold(eng, cx16b, 5u);
                    const uint32_t lbl_ok = eng->label_count++;
                    const uint32_t lbl_done = eng->label_count++;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDX, WF_REG_R10, 0u, 0u, 8));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
                    const uint32_t eh_e = eng->label_count++;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_e));
                    wf_eh_note_pending_cold(eng, eh_e, WF_EH_EV_REG_RESTORE, BUSTER_WF_TARGET_DWARF_RBX, 0u);
                }
            }
            else
            {
                const uint32_t sz = wf_ty_size_log2(val_ty);
                if (wf_val_type(dv) != val_ty)
                {
                    dv = wf_emit_cast_cold(eng, dv, val_ty, WF_REG_RAX);
                }
                bool tail_eval = false;
                for (uint32_t ai = 3u; ai < nargs && !tail_eval; ai += 1u)
                {
                    tail_eval = wf_arg_needs_eval_cold(eng, args_s[ai], args_e[ai]);
                }
                if (tail_eval)
                {
                    wf_emit_load_lval(eng, dv, WF_REG_RAX);
                    eng->fn_next_slot -= 8;
                    const int32_t vslot = eng->fn_next_slot;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                    for (uint32_t ai = 3u; ai < nargs; ai += 1u)
                    {
                        if (wf_arg_needs_eval_cold(eng, args_s[ai], args_e[ai]))
                        {
                            wf_eval_atomic_arg_cold(eng, args_s[ai], args_e[ai], ai == 3u ? wf_ty_bool() : wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
                        }
                    }
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, vslot));
                }
                else
                {
                    wf_emit_load_lval(eng, dv, WF_REG_RCX);
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, eslot));
                uint32_t lsz = 2u;
                const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                static const uint8_t cx0[5] = { 0xF0u, 0x41u, 0x0Fu, 0xB0u, 0x0Bu };
                static const uint8_t cx1[6] = { 0xF0u, 0x66u, 0x41u, 0x0Fu, 0xB1u, 0x0Bu };
                static const uint8_t cx2[5] = { 0xF0u, 0x41u, 0x0Fu, 0xB1u, 0x0Bu };
                static const uint8_t cx3[5] = { 0xF0u, 0x49u, 0x0Fu, 0xB1u, 0x0Bu };
                if (sz == 0u)
                {
                    wf_emit_raw_cold(eng, cx0, 5u);
                }
                else if (sz == 1u)
                {
                    wf_emit_raw_cold(eng, cx1, 6u);
                }
                else if (sz == 2u)
                {
                    wf_emit_raw_cold(eng, cx2, 5u);
                }
                else
                {
                    wf_emit_raw_cold(eng, cx3, 5u);
                }
                const uint32_t lbl_ok = eng->label_count++;
                const uint32_t lbl_done = eng->label_count++;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_ok));
                uint32_t ssz = 2u;
                const uint32_t sop = wf_store_op_for_type(val_ty, &ssz);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_ok));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
            }
            if (dst_reg != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
            result = wf_val_pack(dst_reg, 0u, wf_ty_bool(), 0);
        }
        else if (wf_ty_is_i128(val_ty))
        {
            result = wf_eval_atomic_builtin_16_cold(eng, kw, pslot, val_ty, args_s, args_e, nargs, arg_live);
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
        }
        else
        {
            const bool is_ptr_arith = (wf_type_is_pointer(base_plain) || wf_atomic_is_deep_ptr(eng, base_plain.word)) &&
                                      (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH ||
                                       kw == WF_TOK_KW_ATOMIC_FETCH_ADD || kw == WF_TOK_KW_ATOMIC_FETCH_SUB);
            const uint32_t op_ty = is_ptr_arith ? wf_ty_scalar(3u, false) : val_ty;
            WfVal vv = wf_lower_expr_slice_ex(eng, args_s[1], args_e[1], WF_REG_RAX, arg_live);
            const uint32_t sz = wf_ty_size_log2(val_ty);
            const uint32_t rsz = sz < 2u ? 2u : sz;
            if (wf_val_type(vv) != op_ty)
            {
                vv = wf_emit_cast_cold(eng, vv, op_ty, WF_REG_RAX);
            }
            if (nargs >= 3u && wf_arg_needs_eval_cold(eng, args_s[2], args_e[2]))
            {
                wf_emit_load_lval(eng, vv, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                const int32_t vslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
                wf_eval_atomic_arg_cold(eng, args_s[2], args_e[2], wf_ty_scalar(2u, false), WF_REG_RAX, arg_live);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R10, WF_REG_RBP, 0u, 0u, vslot));
            }
            else
            {
                wf_emit_load_lval(eng, vv, WF_REG_R10);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));

            if (kw == WF_TOK_KW_ATOMIC_EXCHANGE_N)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                static const uint8_t x0[3] = { 0x41u, 0x86u, 0x03u };
                static const uint8_t x1[4] = { 0x66u, 0x41u, 0x87u, 0x03u };
                static const uint8_t x2[3] = { 0x41u, 0x87u, 0x03u };
                static const uint8_t x3[3] = { 0x49u, 0x87u, 0x03u };
                if (sz == 0u)
                {
                    wf_emit_raw_cold(eng, x0, 3u);
                }
                else if (sz == 1u)
                {
                    wf_emit_raw_cold(eng, x1, 4u);
                }
                else if (sz == 2u)
                {
                    wf_emit_raw_cold(eng, x2, 3u);
                }
                else
                {
                    wf_emit_raw_cold(eng, x3, 3u);
                }
            }
            else if ((kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH ||
                      kw == WF_TOK_KW_ATOMIC_FETCH_ADD || kw == WF_TOK_KW_ATOMIC_FETCH_SUB) &&
                     !wf_ty_is_bool(val_ty))
            {
                const bool is_sub = (kw == WF_TOK_KW_ATOMIC_SUB_FETCH || kw == WF_TOK_KW_ATOMIC_FETCH_SUB);
                const bool ret_new = (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH);
                if (is_sub)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, rsz, WF_REG_R10, 0u, 0u, 0u, 0));
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                static const uint8_t xa0[5] = { 0xF0u, 0x41u, 0x0Fu, 0xC0u, 0x03u };
                static const uint8_t xa1[6] = { 0xF0u, 0x66u, 0x41u, 0x0Fu, 0xC1u, 0x03u };
                static const uint8_t xa2[5] = { 0xF0u, 0x41u, 0x0Fu, 0xC1u, 0x03u };
                static const uint8_t xa3[5] = { 0xF0u, 0x49u, 0x0Fu, 0xC1u, 0x03u };
                if (sz == 0u)
                {
                    wf_emit_raw_cold(eng, xa0, 5u);
                }
                else if (sz == 1u)
                {
                    wf_emit_raw_cold(eng, xa1, 6u);
                }
                else if (sz == 2u)
                {
                    wf_emit_raw_cold(eng, xa2, 5u);
                }
                else
                {
                    wf_emit_raw_cold(eng, xa3, 5u);
                }
                if (ret_new)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, rsz, WF_REG_RAX, WF_REG_R10, 0u, 0u, 0));
                }
            }
            else
            {
                // __atomic_fetch_{or,and,xor} and canonical _Bool add/sub (old | v, old ^ v) via LOCK CMPXCHG loop:
                const bool ret_new = kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH;
                uint32_t lsz = 2u;
                const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
                wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, WF_REG_RAX, WF_REG_R11, 0u, 0u, 0));
                const uint32_t lbl_retry = eng->label_count++;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_retry));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RCX, WF_REG_RAX, 0u, 0u, 0));
                const uint32_t alu = (kw == WF_TOK_KW_ATOMIC_FETCH_OR || kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_FETCH_ADD)
                                         ? WF_MOP_OR_RR
                                         : (kw == WF_TOK_KW_ATOMIC_FETCH_AND ? WF_MOP_AND_RR : WF_MOP_XOR_RR);
                wf_emit_mop_fast(eng, wf_mop_pack(alu, rsz, WF_REG_RCX, WF_REG_R10, 0u, 0u, 0));
                static const uint8_t cx0[5] = { 0xF0u, 0x41u, 0x0Fu, 0xB0u, 0x0Bu };
                static const uint8_t cx1[6] = { 0xF0u, 0x66u, 0x41u, 0x0Fu, 0xB1u, 0x0Bu };
                static const uint8_t cx2[5] = { 0xF0u, 0x41u, 0x0Fu, 0xB1u, 0x0Bu };
                static const uint8_t cx3[5] = { 0xF0u, 0x49u, 0x0Fu, 0xB1u, 0x0Bu };
                if (sz == 0u)
                {
                    wf_emit_raw_cold(eng, cx0, 5u);
                }
                else if (sz == 1u)
                {
                    wf_emit_raw_cold(eng, cx1, 6u);
                }
                else if (sz == 2u)
                {
                    wf_emit_raw_cold(eng, cx2, 5u);
                }
                else
                {
                    wf_emit_raw_cold(eng, cx3, 5u);
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_retry));
                if (ret_new)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
                }
            }

            if (sz == 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            }
            else if (sz == 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack((val_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            }
            if (dst_reg != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, WF_REG_RAX, 0u, 0u, 0));
            }
            if (save_mask != 0u)
            {
                wf_call_restore_regs_cold(eng, save_mask);
            }
            result = wf_val_pack(dst_reg, 0u, val_ty, 0);
        }
    }
    return result;
}

typedef struct WfAsmOp WfAsmOp;
struct WfAsmOp
{
    uint32_t expr_s;
    uint32_t expr_e;
    uint32_t name_id; // the identifier of its `[name]`, 0 without one
    char constr[64];  // cut off at 63 bytes, a length the empty template refuses
    bool is_out;
    bool is_rw;
};

BUSTER_WF_PRESERVE_COLD
static void wf_asm_store_op_cold(WfEngine* eng, uint32_t es, uint32_t ee, uint8_t src_reg)
{
    if (es < ee)
    {
        eng->fn_next_slot -= 8;
        const int32_t vslot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, src_reg, WF_REG_RBP, 0u, 0u, vslot));
        const WfVal lv = wf_lower_expr_slice_ex(eng, es, ee, WF_REG_R11, BUSTER_WF_LIVE_PLACE);
        const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lv));
        if (wf_val_is_lval(lv))
        {
            uint32_t ssz = 2u;
            const uint32_t sop = wf_store_op_for_type(lty, &ssz);
            const uint8_t breg = wf_val_is_stack(lv) ? WF_REG_RBP : wf_val_reg(lv);
            const uint8_t vreg = (breg == WF_REG_RAX) ? WF_REG_RCX : WF_REG_RAX;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, vreg, WF_REG_RBP, 0u, 0u, vslot));
            wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, vreg, breg, 0u, 0u, wf_val_disp(lv)));
        }
        else if (!wf_val_is_imm(lv))
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
            const uint32_t sz = wf_ty_size_log2(lty);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, sz < 2u ? 2u : sz, wf_val_reg(lv), WF_REG_RAX, 0u, 0u, 0));
        }
    }
}

// The object that an `m` operand names, whose address is in a register. A variable that is held in REG is in SLOT for the
// instruction, and in memory otherwise, where SLOT is 0.
typedef struct WfAsmObject WfAsmObject;
struct WfAsmObject
{
    uint32_t ty;
    int32_t slot;
    uint8_t reg;
};

BUSTER_WF_PRESERVE_COLD
static WfAsmObject wf_asm_load_mem_addr_cold(WfEngine* eng, uint32_t es, uint32_t ee, uint8_t dst_reg)
{
    WfAsmObject result = {
        .ty = wf_ty_scalar(2u, false),
        .slot = 0,
        .reg = 0u,
    };
    if (es < ee)
    {
        const WfVal lv = wf_lower_expr_slice_ex(eng, es, ee, dst_reg, 0u);
        const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lv));
        if (wf_val_is_lval(lv))
        {
            const uint8_t breg = wf_val_is_stack(lv) ? WF_REG_RBP : wf_val_reg(lv);
            const int32_t disp = wf_val_disp(lv);
            if (disp != 0 || breg != dst_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, breg, 0u, 0u, disp));
            }
        }
        else
        {
            eng->fn_next_slot -= 8;
            result.slot = eng->fn_next_slot;
            result.reg = wf_val_reg(lv);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, result.reg, WF_REG_RBP, 0u, 0u, result.slot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, result.slot));
        }
        result.ty = lty;
    }
    return result;
}

// Behind the instruction: a variable that is held in a register gets its value back.
BUSTER_WF_PRESERVE_COLD
static void wf_asm_reload_object_cold(WfEngine* eng, WfAsmObject object)
{
    if (object.slot != 0)
    {
        uint32_t lsz = 2u;
        const uint32_t lop = wf_load_op_for_type(object.ty, &lsz);
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, object.reg, WF_REG_RBP, 0u, 0u, object.slot));
    }
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_asm_operand_ty_cold(WfEngine* eng, const WfAsmOp* op)
{
    const uint32_t result = wf_infer_expr_word_cold(eng, op->expr_s, op->expr_e);
    return result;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_asm_ldouble_addr_cold(WfEngine* eng, const WfAsmOp* op, uint8_t dst_reg)
{
    bool result = false;
    const WfVal lv = wf_lower_expr_slice_ex(eng, op->expr_s, op->expr_e, dst_reg, BUSTER_WF_LIVE_PLACE);
    const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lv));
    if (wf_ty_is_ldouble(lty) && wf_val_is_lval(lv))
    {
        const uint8_t base = wf_val_is_stack(lv) ? WF_REG_RBP : wf_val_reg(lv);
        const int32_t disp = wf_val_disp(lv);
        if (disp != 0 || base != dst_reg)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, base, 0u, 0u, disp));
        }
        result = true;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_asm_x87_unary_cold(WfEngine* eng, const WfAsmOp* op, const char* tmpl, const uint8_t* insn, uint32_t insn_len)
{
    if (wf_ty_is_ldouble(wf_asm_operand_ty_cold(eng, op)) && wf_asm_ldouble_addr_cold(eng, op, WF_REG_R11))
    {
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_R11, 0u); // fldt [r11]
        wf_emit_raw_cold(eng, insn, insn_len);
        wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_R11, 0u); // fstpt [r11]
    }
    else
    {
        wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
    }
}

// The class of an inline-assembly operand for the templates' type checks (#5574): its size as a log2 byte count
// (0 to 3) for an integer or pointer, BUSTER_WF_ASM_F32 or BUSTER_WF_ASM_F64 for a float or double, and
// BUSTER_WF_ASM_OTHER for anything else.
#define BUSTER_WF_ASM_F32 4u
#define BUSTER_WF_ASM_F64 5u
#define BUSTER_WF_ASM_OTHER 6u

static inline uint32_t wf_asm_type_class(uint32_t t)
{
    const uint32_t non_int = BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128;
    uint32_t result = BUSTER_WF_ASM_OTHER;
    if ((t & BUSTER_WF_TY_ARRAY) != 0u)
    {
        result = BUSTER_WF_ASM_OTHER;
    }
    else if ((t & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        result = 3u;
    }
    else if (wf_ty_is_f64(t))
    {
        result = BUSTER_WF_ASM_F64;
    }
    else if (wf_ty_is_float(t))
    {
        result = BUSTER_WF_ASM_F32;
    }
    else if ((t & non_int) == 0u)
    {
        result = t & 3u;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_asm_op_class_cold(WfEngine* eng, const WfAsmOp* op)
{
    const uint32_t result = wf_asm_type_class(wf_asm_operand_ty_cold(eng, op));
    return result;
}

// True when every operand from FIRST up to N is a 32- or 64-bit integer or pointer of one size, the operands of
// the atomics whose bytes are written for those two sizes alone.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_same_word_cold(WfEngine* eng, const WfAsmOp* ops, uint32_t first, uint32_t n)
{
    const uint32_t c0 = wf_asm_op_class_cold(eng, &ops[first]);
    bool ok = c0 == 2u || c0 == 3u;
    for (uint32_t i = first + 1u; ok && i < n; i += 1u)
    {
        ok = wf_asm_op_class_cold(eng, &ops[i]) == c0;
    }
    return ok;
}

// True when the statement has WANT_OUTS outputs and exactly the operands SPEC lists, constraint strings separated by
// spaces, each with an operand expression (#5574).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_shape_cold(const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, uint32_t want_outs, const char* spec)
{
    bool ok = n_outs == want_outs;
    uint32_t i = 0u;
    const char* s = spec;
    while (ok && *s != 0)
    {
        const char* e = s;
        while (*e != 0 && *e != ' ')
        {
            e += 1;
        }
        const size_t len = (size_t)(e - s);
        ok = i < n_ops && ops[i].expr_s < ops[i].expr_e && strlen(ops[i].constr) == len && memcmp(ops[i].constr, s, len) == 0;
        i += 1u;
        s = *e == ' ' ? e + 1 : e;
    }
    return ok && i == n_ops;
}

// The register a `register long name __asm__("r10")` variable names when OP is just that variable: R8, R9 or R10,
// the registers musl's syscalls pass their fourth to sixth arguments in; 0 otherwise.
BUSTER_WF_PRESERVE_COLD
static uint8_t wf_asm_reg_var_cold(WfEngine* eng, const WfAsmOp* op)
{
    const bool is_name = op->expr_s + 1u == op->expr_e && eng->tile->kind[op->expr_s] == WF_TOK_IDENT;
    const uint8_t reg = is_name ? wf_local_asm_reg_cold(eng, eng->tile->data[op->expr_s]) : 0u;
    return reg != BUSTER_WF_ASM_REG_OTHER ? reg : 0u;
}

// Checks a `syscall` statement against the System V syscall convention musl's syscall_arch.h uses and fills IN_REGS
// with its inputs' registers: at most one "=a" output; inputs "a" (the number), then "D", "S", "d", then "r" register
// variables bound to r10, r8 and r9 in that order; every operand an integer or pointer.
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_syscall_shape_cold(WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, uint8_t* in_regs)
{
    static const char* const constr[7] = { "a", "D", "S", "d", "r", "r", "r" };
    static const uint8_t regs[7] = { WF_REG_RAX, WF_REG_RDI, WF_REG_RSI, WF_REG_RDX, WF_REG_R10, WF_REG_R8, WF_REG_R9 };
    bool ok = n_outs <= 1u && n_ops > n_outs && n_ops - n_outs <= 7u;
    if (ok && n_outs == 1u)
    {
        ok = strcmp(ops[0].constr, "=a") == 0 && ops[0].expr_s < ops[0].expr_e && wf_asm_op_class_cold(eng, &ops[0]) <= 3u;
    }
    for (uint32_t i = n_outs; ok && i < n_ops; i += 1u)
    {
        const uint32_t k = i - n_outs;
        ok = strcmp(ops[i].constr, constr[k]) == 0 && ops[i].expr_s < ops[i].expr_e && wf_asm_op_class_cold(eng, &ops[i]) <= 3u;
        if (ok && k >= 4u)
        {
            ok = wf_asm_reg_var_cold(eng, &ops[i]) == regs[k];
        }
        in_regs[k] = regs[k];
    }
    return ok;
}

// Checks a `cpuid` statement: four outputs for eax ("=a" or "+a"), ebx ("=b", or "=r" for clang's x86-64 <cpuid.h>
// template, which swaps rbx through it: clang 23 spells it with dialect alternatives, `xchg{q|} {%%|}rbx`, older
// clangs `xchgq %%rbx`), ecx ("=c" or "+c") and edx ("=d"); then the leaf as an "a" or "0" input unless eax is
// in-out, and the subleaf as an optional "c" or "2" input unless ecx is in-out. Sets the operands the leaf and the
// subleaf come from (SUB_SRC is n_ops when there is no subleaf, which is then zero).
BUSTER_WF_PRESERVE_COLD
static bool wf_asm_cpuid_shape_cold(WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, const char* ebx_constr, uint32_t* leaf_src, uint32_t* sub_src)
{
    bool ok = n_outs == 4u && strcmp(ops[1].constr, ebx_constr) == 0 && strcmp(ops[3].constr, "=d") == 0;
    ok = ok && (strcmp(ops[0].constr, "=a") == 0 || strcmp(ops[0].constr, "+a") == 0);
    ok = ok && (strcmp(ops[2].constr, "=c") == 0 || strcmp(ops[2].constr, "+c") == 0);
    uint32_t next = 4u;
    *leaf_src = 0u;
    *sub_src = n_ops;
    if (ok && !ops[0].is_rw)
    {
        ok = next < n_ops && (strcmp(ops[next].constr, "a") == 0 || strcmp(ops[next].constr, "0") == 0);
        *leaf_src = next;
        next += 1u;
    }
    if (ok && ops[2].is_rw)
    {
        *sub_src = 2u;
    }
    else if (ok && next < n_ops && (strcmp(ops[next].constr, "c") == 0 || strcmp(ops[next].constr, "2") == 0))
    {
        *sub_src = next;
        next += 1u;
    }
    ok = ok && next == n_ops;
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        const uint32_t c = wf_asm_op_class_cold(eng, &ops[i]);
        ok = ops[i].expr_s < ops[i].expr_e && (i < 4u ? (c == 2u || c == 3u) : c <= 3u);
    }
    return ok;
}

// The empty template (#5856). It has no instruction, so the statement does only what its operands ask for: every
// operand expression is evaluated once, and an output tied to an input takes the input's value.

// What a constraint lets its operand be, over all its letters and alternatives.
#define BUSTER_WF_ASM_SET_GP 1u
#define BUSTER_WF_ASM_SET_SSE 2u
#define BUSTER_WF_ASM_SET_X87 4u
#define BUSTER_WF_ASM_SET_MEM 8u
#define BUSTER_WF_ASM_SET_IMM 16u
#define BUSTER_WF_ASM_NO_TIE UINT32_MAX

typedef struct WfEmptyAsmOp WfEmptyAsmOp;
struct WfEmptyAsmOp
{
    WfVal place;     // an output's object
    uint32_t set;    // BUSTER_WF_ASM_SET_*
    uint32_t tie;    // the other side of a tie: an output's input or an input's output
    uint32_t raw_ty; // its type, an array or function not yet decayed (a bit-field's declared type)
    uint32_t ty;     // its type without an _Atomic mark, a decayed pointer for an input
    uint32_t cls;    // wf_asm_op_class_cold's classes over TY
    uint32_t alts;   // commas in the constraint
    int32_t addr_slot; // where a computed address waits, 0 without one
    int32_t val_slot;  // where the value to store waits, when HAS_VAL
    char fixed;      // the letter of a constraint naming one register, 0 otherwise
    bool early;      // "&"
    bool tied;
    bool quiet;      // a plain variable that can't be volatile, or a constant: nothing to evaluate
    bool has_val;
    bool reg_var;    // a local declared with an assembler name
};

// Reads OP's constraint into OUT; false for one outside the supported letters.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_constraint_cold(const WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, const WfAsmOp* op, WfEmptyAsmOp* out)
{
    const char* c = op->constr;
    bool ok = strlen(c) + 1u < sizeof(op->constr) && op->expr_s < op->expr_e;
    if (op->is_out)
    {
        ok = ok && (*c == '=' || *c == '+');
        c += ok ? 1 : 0;
        out->early = *c == '&';
        c += out->early ? 1 : 0;
    }
    if (ok && !op->is_out && *c >= '0' && *c <= '9')
    {
        uint32_t n = 0u;
        while (*c >= '0' && *c <= '9')
        {
            n = n * 10u + (uint32_t)(*c - '0');
            c += 1;
        }
        ok = *c == 0 && n < n_outs;
        out->tie = n;
        out->tied = true;
    }
    else if (ok && !op->is_out && *c == '[')
    {
        const size_t len = strlen(c + 1);
        ok = len > 1u && c[len] == ']';
        uint32_t n = 0u;
        bool found = false;
        while (ok && !found && n < n_outs)
        {
            const uint8_t* const name = ops[n].name_id != 0u ? wf_ident_ptr(eng, ops[n].name_id) : NULL;
            found = name != NULL && eng->ident_str_len[ops[n].name_id] == len - 1u && memcmp(name, c + 1, len - 1u) == 0;
            n += found ? 0u : 1u;
        }
        ok = found;
        out->tie = n;
        out->tied = true;
    }
    else
    {
        uint32_t letters = 0u;
        ok = ok && *c != 0;
        while (ok && *c != 0)
        {
            switch (*c)
            {
                case 'r':
                case 'q':
                case 'Q':
                case 'R': out->set |= BUSTER_WF_ASM_SET_GP; break;
                case 'a':
                case 'b':
                case 'c':
                case 'd':
                case 'S':
                case 'D':
                    out->set |= BUSTER_WF_ASM_SET_GP;
                    out->fixed = *c;
                    break;
                case 't':
                    out->set |= BUSTER_WF_ASM_SET_X87;
                    out->fixed = *c;
                    break;
                case 'x':
                case 'v': out->set |= BUSTER_WF_ASM_SET_SSE; break;
                case 'm':
                case 'o': out->set |= BUSTER_WF_ASM_SET_MEM; break;
                case 'i':
                case 'n':
                    out->set |= BUSTER_WF_ASM_SET_IMM;
                    ok = !op->is_out;
                    break;
                case 'g': out->set |= BUSTER_WF_ASM_SET_GP | BUSTER_WF_ASM_SET_MEM | BUSTER_WF_ASM_SET_IMM; break;
                case 'X':
                    out->set |= BUSTER_WF_ASM_SET_GP | BUSTER_WF_ASM_SET_SSE | BUSTER_WF_ASM_SET_X87 | BUSTER_WF_ASM_SET_MEM |
                                BUSTER_WF_ASM_SET_IMM;
                    break;
                case ',': out->alts += 1u; break;
                default: ok = false; break;
            }
            letters += 1u;
            c += 1;
        }
        out->fixed = letters == 1u ? out->fixed : 0;
        ok = ok && out->set != 0u;
    }
    return ok;
}

// True when a register or immediate of SET holds a value of OP's type.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_in_reg_cold(WfEngine* eng, const WfEmptyAsmOp* op, uint32_t set)
{
    const uint32_t ty = op->ty;
    const bool gp = (set & BUSTER_WF_ASM_SET_GP) != 0u;
    const bool sse = (set & BUSTER_WF_ASM_SET_SSE) != 0u;
    const bool x87 = (set & BUSTER_WF_ASM_SET_X87) != 0u;
    const bool wide_gp = gp && op->fixed == 0; // a value of two registers or more has none of its own
    bool ok = false;
    if (op->cls <= 3u)
    {
        ok = gp || (set & BUSTER_WF_ASM_SET_IMM) != 0u || (sse && op->cls >= 2u);
    }
    else if (op->cls != BUSTER_WF_ASM_OTHER)
    {
        ok = gp || sse || x87;
    }
    else if (wf_ty_is_x87(ty))
    {
        ok = wide_gp || x87;
    }
    else if (wf_ty_is_i128(ty) || wf_ty_is_float128(ty))
    {
        ok = wide_gp || sse;
    }
    else if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
    {
        // A struct, union or complex value that fills one register, in the sizes gcc and clang both take.
        const uint32_t size = wf_type_byte_size_fast(eng, ty);
        ok = wf_ty_is_vector(eng, ty) ? sse : ((gp && (size == 1u || size == 2u)) || ((gp || (sse && !wf_ty_is_complex(eng, ty))) && (size == 4u || size == 8u)));
    }
    return ok;
}

// OP's expression as one identifier, parentheses aside; 0 for any other expression.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_empty_asm_ident_cold(const WfEngine* eng, const WfAsmOp* op, uint8_t* kind)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t s = op->expr_s;
    uint32_t e = op->expr_e;
    while (e - s > 2u && kinds[s] == WF_TOK_LPAREN && kinds[e - 1u] == WF_TOK_RPAREN)
    {
        s += 1u;
        e -= 1u;
    }
    *kind = e - s == 1u ? kinds[s] : WF_TOK_EOF;
    return *kind == WF_TOK_IDENT ? eng->tile->data[s] : 0u;
}

// Fills OUT's type fields and what the plain-variable tests need; false when OP's type has no place in its constraint.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_type_cold(WfEngine* eng, const WfAsmOp* op, WfEmptyAsmOp* out)
{
    uint8_t kind = 0u;
    const WfExprInfo x = wf_infer_expr_type_cold(eng, op->expr_s, op->expr_e, NULL);
    const bool is_fn = x.category == WF_CAT_FUNCTION;
    out->raw_ty = is_fn ? wf_type_value(eng, x.type).word : x.type.word;
    const uint32_t id = wf_empty_asm_ident_cold(eng, op, &kind);
    const bool is_array = (out->raw_ty & BUSTER_WF_TY_ARRAY) != 0u;
    uint32_t ty = wf_ty_unatomic(eng, out->raw_ty);
    if (is_array && !op->is_out)
    {
        ty = wf_ty_decay_array(eng, ty);
    }
    out->ty = ty;
    if ((ty & BUSTER_WF_TY_ARRAY) != 0u)
    {
        out->cls = BUSTER_WF_ASM_OTHER;
    }
    else if ((ty & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        out->cls = 3u;
    }
    else if (wf_ty_is_float(ty))
    {
        out->cls = wf_ty_is_f64(ty) ? BUSTER_WF_ASM_F64 : BUSTER_WF_ASM_F32;
    }
    else if ((ty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u)
    {
        out->cls = ty & 3u;
    }
    else
    {
        out->cls = BUSTER_WF_ASM_OTHER;
    }
    out->reg_var = id != 0u && wf_local_asm_reg_cold(eng, id) != 0u;
    // A register operand reads its variable, which needs no code in a register of its own or when the variable can't
    // be volatile (#5862's rule: static storage and parameters don't record it) or _Atomic. "m" alone reads nothing.
    const bool read_plain = out->set == BUSTER_WF_ASM_SET_MEM || (id != 0u && wf_bind_is_local_reg(eng->binds[id])) ||
                            (wf_ty_unatomic(eng, out->raw_ty) == out->raw_ty && !wf_arg_needs_eval_cold(eng, op->expr_s, op->expr_e));
    out->quiet = (id != 0u && eng->binds[id] != 0u && read_plain && out->set != BUSTER_WF_ASM_SET_IMM) || kind == WF_TOK_INT || kind == WF_TOK_INT64 ||
                 kind == WF_TOK_CHAR || kind == WF_TOK_FLOAT || kind == WF_TOK_STR;
    const bool is_void = (ty & BUSTER_WF_TY_VOID) != 0u && (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u;
    bool ok = !is_void && !(is_fn && out->set == BUSTER_WF_ASM_SET_MEM);
    if (!out->tied)
    {
        // A constant or a value has no memory of its own: "m" alone takes it only as the string literal's array.
        const bool constant = out->quiet && id == 0u && kind != WF_TOK_STR;
        ok = ok && !(out->set == BUSTER_WF_ASM_SET_MEM && constant);
        ok = ok && ((out->set & BUSTER_WF_ASM_SET_MEM) != 0u || wf_empty_asm_in_reg_cold(eng, out, out->set));
    }
    return ok;
}

// True when A and B are the same tokens.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_same_expr_cold(const WfEngine* eng, const WfAsmOp* a, const WfAsmOp* b)
{
    const uint32_t n = a->expr_e - a->expr_s;
    return n == b->expr_e - b->expr_s && memcmp(eng->tile->kind + a->expr_s, eng->tile->kind + b->expr_s, n) == 0 &&
           memcmp(eng->tile->data + a->expr_s, eng->tile->data + b->expr_s, (size_t)n * sizeof(uint32_t)) == 0;
}

// Checks the tie between input IN and output OUT, whose types and sets are known. gcc and clang agree on an integer
// or pointer of any width (truncated or zero-extended, whatever its sign), and on a value of the output's own type;
// they differ or refuse for the rest (an integer and a floating value, float and double, a __int128 output of a
// narrower input, and a signed bit-field, which wf_empty_asm_eval_in_cold refuses).
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_tie_ok_cold(WfEngine* eng, const WfAsmOp* in_op, const WfAsmOp* out_op, const WfEmptyAsmOp* in, const WfEmptyAsmOp* out)
{
    bool ok;
    if (out->set == BUSTER_WF_ASM_SET_MEM)
    {
        // `"=m"(x) : "0"(x)`: one object, which stays in place.
        ok = wf_empty_asm_same_expr_cold(eng, in_op, out_op);
    }
    else
    {
        ok = !in->reg_var && out->alts == 0u && wf_empty_asm_in_reg_cold(eng, out, out->set) &&
             wf_empty_asm_in_reg_cold(eng, in, out->set);
        if (out->cls <= 3u)
        {
            ok = ok && (in->cls <= 3u || wf_ty_is_i128(in->ty));
        }
        else if (out->cls != BUSTER_WF_ASM_OTHER)
        {
            ok = ok && in->cls == out->cls;
        }
        else if (wf_ty_is_i128(out->ty))
        {
            ok = ok && wf_ty_is_i128(in->ty);
        }
        else
        {
            ok = ok && in->ty == out->ty;
        }
    }
    return ok;
}

// Classifies every operand and pairs the ties; false for a statement outside the supported set.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_check_cold(WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, WfEmptyAsmOp* st)
{
    bool ok = true;
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        st[i] = (WfEmptyAsmOp){ .tie = BUSTER_WF_ASM_NO_TIE };
        ok = wf_empty_asm_constraint_cold(eng, ops, n_outs, &ops[i], &st[i]) && wf_empty_asm_type_cold(eng, &ops[i], &st[i]);
        ok = ok && (st[i].tied || i == 0u || st[0].alts == st[i].alts);
    }
    // No two outputs, and no two inputs, name one register.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        for (uint32_t j = i + 1u; ok && st[i].fixed != 0 && j < n_ops; j += 1u)
        {
            ok = st[j].fixed != st[i].fixed || (i < n_outs) != (j < n_outs);
        }
    }
    for (uint32_t i = n_outs; ok && i < n_ops; i += 1u)
    {
        if (st[i].tied)
        {
            WfEmptyAsmOp* const out = &st[st[i].tie];
            ok = !ops[st[i].tie].is_rw && !out->tied && wf_empty_asm_tie_ok_cold(eng, &ops[i], &ops[st[i].tie], &st[i], out);
            out->tie = i;
            out->tied = true;
        }
    }
    // `"=a"(x) : "a"(y)` ties by the register both name. Without such an input that output reads the register, and so
    // does one that is a register variable; an in-out, tied or early-clobbered output shares its register with none.
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        const bool reads_reg = i < n_outs && !ops[i].is_rw && !st[i].tied && (st[i].fixed != 0 || (st[i].reg_var && st[i].set != BUSTER_WF_ASM_SET_MEM));
        const bool input = i >= n_outs && !st[i].tied && st[i].fixed != 0;
        if (reads_reg)
        {
            uint32_t k = n_outs;
            while (k < n_ops && (st[k].tied || st[k].fixed != st[i].fixed))
            {
                k += 1u;
            }
            ok = st[i].fixed != 0 && !st[i].early && !st[i].reg_var && k < n_ops && wf_empty_asm_tie_ok_cold(eng, &ops[k], &ops[i], &st[k], &st[i]) &&
                 (st[i].cls > 3u || (st[k].cls <= 3u && st[k].cls >= st[i].cls));
            if (ok)
            {
                st[i].tie = k;
                st[i].tied = true;
                st[k].tie = i;
                st[k].tied = true;
            }
        }
        else if (input)
        {
            for (uint32_t k = 0u; ok && k < n_outs; k += 1u)
            {
                ok = st[k].fixed != st[i].fixed;
            }
        }
    }
    return ok;
}

// Copies V, of the wider type TY, to a temporary aligned to 16 and returns its slot.
BUSTER_WF_PRESERVE_COLD
static int32_t wf_empty_asm_temp_cold(WfEngine* eng, WfVal v, uint32_t ty)
{
    const uint32_t size = wf_type_byte_size_fast(eng, ty);
    const int32_t slot = (wf_frame_sub(eng, ((size + 7u) & ~7u) + 8u) + 15) & ~15;
    const WfVal temp = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
    (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, temp, v, WF_REG_RAX);
    return slot;
}

// Evaluates output OP's object, keeping a computed address in a slot, and reads an in-out register operand. A wider
// value that memory may hold stays there.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_eval_out_cold(WfEngine* eng, const WfAsmOp* op, WfEmptyAsmOp* st)
{
    uint8_t kind = 0u;
    const uint32_t id = wf_empty_asm_ident_cold(eng, op, &kind);
    const WfVal lv = wf_lower_expr_slice_ex(eng, op->expr_s, op->expr_e, WF_REG_RAX, BUSTER_WF_LIVE_PLACE);
    const bool field_in_mem = st->set == BUSTER_WF_ASM_SET_MEM && wf_ty_is_bitfield(wf_val_type(lv));
    // An array reached through a pointer lowers to its address, and nothing is stored in an array.
    const bool is_array = (st->raw_ty & BUSTER_WF_TY_ARRAY) != 0u;
    const bool ok = !field_in_mem && (wf_val_is_lval(lv) || is_array || (id != 0u && wf_bind_is_local_reg(eng->binds[id])));
    st->place = lv;
    if (ok && wf_val_is_lval(lv) && !wf_val_is_stack(lv))
    {
        st->addr_slot = wf_frame_sub(eng, 8u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_val_reg(lv), WF_REG_RBP, 0u, 0u, st->addr_slot));
    }
    if (ok && op->is_rw && st->set != BUSTER_WF_ASM_SET_MEM && st->cls != BUSTER_WF_ASM_OTHER)
    {
        wf_emit_load_lval(eng, lv, WF_REG_RAX);
        st->val_slot = wf_frame_sub(eng, 8u);
        st->has_val = true;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, st->val_slot));
    }
    else if (ok && op->is_rw && (st->set & BUSTER_WF_ASM_SET_MEM) == 0u)
    {
        st->val_slot = wf_empty_asm_temp_cold(eng, lv, st->ty);
        st->has_val = true;
    }
    return ok;
}

// Evaluates input OP; a tied one leaves its value, converted to its output's width, in a slot of OUT's.
BUSTER_WF_PRESERVE_COLD
static bool wf_empty_asm_eval_in_cold(WfEngine* eng, const WfAsmOp* op, const WfEmptyAsmOp* st, WfEmptyAsmOp* out)
{
    bool ok = true;
    uint8_t kind = 0u;
    const uint32_t id = wf_empty_asm_ident_cold(eng, op, &kind);
    const bool in_mem = st->set == BUSTER_WF_ASM_SET_MEM || (out != NULL && out->set == BUSTER_WF_ASM_SET_MEM);
    WfVal v = wf_lower_expr_slice_ex(eng, op->expr_s, op->expr_e, WF_REG_RAX, in_mem ? BUSTER_WF_LIVE_PLACE : 0u);
    const uint32_t vty = wf_val_type(v);
    const bool is_field = wf_val_is_lval(v) && wf_ty_is_bitfield(vty);
    if (is_field && (in_mem || (out != NULL && (vty & BUSTER_WF_TY_UNSIGNED) == 0u)))
    {
        ok = false;
    }
    else if (in_mem)
    {
        ok = wf_val_is_lval(v) || (st->raw_ty & BUSTER_WF_TY_ARRAY) != 0u || (id != 0u && wf_bind_is_local_reg(eng->binds[id]));
    }
    else if (out == NULL)
    {
        // An immediate operand is a constant or an address: no object's value.
        const bool object = wf_val_is_lval(v) || (id != 0u && wf_bind_is_local_reg(eng->binds[id]));
        ok = st->set != BUSTER_WF_ASM_SET_IMM || !object || (st->raw_ty & BUSTER_WF_TY_ARRAY) != 0u;
        if (st->cls != BUSTER_WF_ASM_OTHER)
        {
            wf_emit_load_lval(eng, v, WF_REG_RAX);
        }
        else if ((st->set & BUSTER_WF_ASM_SET_MEM) == 0u)
        {
            (void)wf_empty_asm_temp_cold(eng, v, st->ty);
        }
    }
    else if (out->cls != BUSTER_WF_ASM_OTHER)
    {
        uint32_t in_sz = st->cls;
        if (wf_ty_is_i128(st->ty))
        {
            v = wf_emit_cast_cold(eng, v, wf_ty_scalar(3u, true), WF_REG_RAX);
            in_sz = 3u;
        }
        else if (st->cls <= 3u && (st->ty & BUSTER_WF_TY_PTR_MASK) == 0u && wf_ty_size_log2(wf_ty_strip_bitfield(wf_val_type(v))) != in_sz)
        {
            v = wf_emit_cast_cold(eng, v, st->ty, WF_REG_RAX);
        }
        wf_emit_load_lval(eng, v, WF_REG_RAX);
        if (out->cls <= 3u && out->cls > in_sz)
        {
            const uint32_t op_zx = in_sz == 0u ? WF_MOP_MOVZX8_RR : (in_sz == 1u ? WF_MOP_MOVZX16_RR : WF_MOP_MOV_RR);
            wf_emit_mop_fast(eng, wf_mop_pack(op_zx, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        }
        out->val_slot = wf_frame_sub(eng, 8u);
        out->has_val = true;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, out->val_slot));
    }
    else
    {
        out->val_slot = wf_empty_asm_temp_cold(eng, v, out->ty);
        out->has_val = true;
    }
    return ok;
}

// Stores an output's value from its slot. A _Bool takes the low byte as it is, without a conversion. The address goes
// in R8, an assignment's usual place for it: the wide copies use RAX, RCX and R11.
BUSTER_WF_PRESERVE_COLD
static void wf_empty_asm_store_cold(WfEngine* eng, const WfEmptyAsmOp* st)
{
    WfVal place = st->place;
    uint32_t val_ty = st->ty;
    if (st->addr_slot != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R8, WF_REG_RBP, 0u, 0u, st->addr_slot));
        place = (place & ~UINT64_C(15)) | (uint64_t)WF_REG_R8;
    }
    if (wf_ty_is_bool(val_ty))
    {
        val_ty = wf_ty_scalar(0u, true);
        place &= ~((uint64_t)BUSTER_WF_TY_PUNSIGNED << 8);
    }
    const WfVal value = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, val_ty, st->val_slot);
    (void)wf_emit_assign_op(eng, WF_TOK_ASSIGN, place, value, WF_REG_RAX);
}

// Lowers `asm("" : outputs : inputs)`: the outputs' objects, then the inputs, each once and in order, then the stores,
// so that crossed ties (`"=r"(a), "=r"(b) : "0"(b), "1"(a)`) read both variables first. A statement whose operands
// are all quiet, with no tie, emits nothing: every value is in memory or its variable's own register already. An output without a tie keeps its old value, one of those C leaves open.
BUSTER_WF_PRESERVE_COLD
static bool wf_lower_empty_asm_cold(WfEngine* eng, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops)
{
    WfEmptyAsmOp st[16];
    bool ok = wf_empty_asm_check_cold(eng, ops, n_outs, n_ops, st);
    bool all_quiet = true;
    for (uint32_t i = 0u; ok && i < n_ops; i += 1u)
    {
        all_quiet = all_quiet && st[i].quiet && !st[i].tied;
    }
    if (ok && !all_quiet)
    {
        for (uint32_t i = 0u; ok && i < n_outs; i += 1u)
        {
            if (ops[i].is_rw || st[i].tied || !st[i].quiet)
            {
                ok = wf_empty_asm_eval_out_cold(eng, &ops[i], &st[i]);
            }
        }
        for (uint32_t i = n_outs; ok && i < n_ops; i += 1u)
        {
            if (st[i].tied || !st[i].quiet)
            {
                ok = wf_empty_asm_eval_in_cold(eng, &ops[i], &st[i], st[i].tied ? &st[st[i].tie] : NULL);
            }
        }
        for (uint32_t i = 0u; ok && i < n_outs; i += 1u)
        {
            if (st[i].has_val)
            {
                wf_empty_asm_store_cold(eng, &st[i]);
            }
        }
    }
    return ok;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_fail_file_scope_asm_cold(WfEngine* eng, uint32_t p, uint32_t body_end)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint8_t tmpl_raw[512];
    uint32_t tlen = 0u;
    uint32_t q = p + 1u;
    while (q < body_end && (kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_INLINE || kinds[q] == WF_TOK_KW_GOTO))
    {
        q += 1u;
    }
    if (q < body_end && kinds[q] == WF_TOK_LPAREN)
    {
        const uint8_t pd = pdepths[q];
        const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, q + 1u, body_end, pd);
        if (q + 1u < end_p && kinds[q + 1u] == WF_TOK_STR)
        {
            uint32_t sp = q + 1u;
            tlen = wf_unescape_adj_str_cold(eng, &sp, end_p, tmpl_raw, sizeof(tmpl_raw) - 1u);
        }
    }
    tmpl_raw[tlen] = 0;
    wf_fail_named_cold(eng, (const char*)tmpl_raw, " unsupported inline assembly");
    p = wf_next_bit(tile->semi_mask, p, body_end);
    if (p < body_end && kinds[p] == WF_TOK_SEMI)
    {
        p += 1u;
    }
    return p;
}

#include <buster/compiler/lower_asm.c>

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_lower_inline_asm_cold(WfEngine* eng, uint32_t p, uint32_t body_end)
{
    uint32_t result;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    p += 1u; // skip __asm__
    bool bad = false; // an `asm goto`, or a statement its grammar does not allow
    while (p < body_end && (kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_INLINE || kinds[p] == WF_TOK_KW_GOTO))
    {
        bad = bad || kinds[p] == WF_TOK_KW_GOTO;
        p += 1u;
    }
    if (p >= body_end || kinds[p] != WF_TOK_LPAREN)
    {
        wf_fail_named_cold(eng, "", " unsupported inline assembly");
        p = wf_next_bit(tile->semi_mask, p, body_end);
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        result = p;
    }
    else
    {
        const uint8_t pd = pdepths[p];
        const uint32_t end_p = wf_find_rparen_depth(tile->kind, pdepths, p + 1u, body_end, pd);
        uint32_t q = p + 1u;
        uint8_t tmpl_raw[512];
        const uint32_t tlen = (q < end_p && kinds[q] == WF_TOK_STR)
                                  ? wf_unescape_adj_str_cold(eng, &q, end_p, tmpl_raw, sizeof(tmpl_raw) - 1u)
                                  : 0u;
        tmpl_raw[tlen] = 0;
        bad = bad || q == p + 1u || tlen >= sizeof(tmpl_raw) - 1u;

        // Normalize whitespace in template string (collapse spaces/tabs/newlines into single spaces).
        char tmpl[512];
        uint32_t nlen = 0u;
        bool prev_sp = true;
        for (uint32_t i = 0u; i < tlen; i += 1u)
        {
            const uint8_t c = tmpl_raw[i];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            {
                if (!prev_sp && nlen + 1u < sizeof(tmpl))
                {
                    tmpl[nlen++] = ' ';
                    prev_sp = true;
                }
            }
            else if (nlen + 1u < sizeof(tmpl))
            {
                tmpl[nlen++] = (char)c;
                prev_sp = false;
            }
        }
        while (nlen > 0u && tmpl[nlen - 1u] == ' ')
        {
            nlen -= 1u;
        }
        tmpl[nlen] = 0;

        WfAsmOp ops[16];
        uint32_t n_outs = 0u;
        uint32_t n_ops = 0u;
        uint32_t n_total = 0u; // every operand, the ones past ops[]'s 16 too, so that such a statement is refused
        uint8_t in_regs[8];
        uint32_t leaf_src = 0u;
        uint32_t sub_src = 0u;
        uint32_t sec = 0u; // 0=template, 1=outputs, 2=inputs, 3=clobbers
        uint32_t clob_s = end_p;
        while (q < end_p)
        {
            if (kinds[q] == WF_TOK_COLON && pdepths[q] == pd)
            {
                sec += 1u;
                bad = bad || sec > 3u;
                q += 1u;
                if (sec == 3u)
                {
                    clob_s = q;
                }
                continue;
            }
            if (sec == 1u || sec == 2u)
            {
                uint32_t name_id = 0u;
                if (kinds[q] == WF_TOK_LBRACKET)
                {
                    name_id = q + 2u < end_p && kinds[q + 1u] == WF_TOK_IDENT && kinds[q + 2u] == WF_TOK_RBRACKET ? tile->data[q + 1u] : 0u;
                    bad = bad || name_id == 0u;
                    while (q < end_p && kinds[q] != WF_TOK_RBRACKET)
                    {
                        q += 1u;
                    }
                    if (q < end_p)
                    {
                        q += 1u;
                    }
                }
                if (q < end_p && kinds[q] == WF_TOK_STR)
                {
                    uint8_t cbuf[sizeof(ops[0].constr)];
                    const uint32_t clen = wf_unescape_adj_str_cold(eng, &q, end_p, cbuf, sizeof(cbuf) - 1u);
                    cbuf[clen] = 0;
                    uint32_t es = q, ee = q;
                    if (q < end_p && kinds[q] == WF_TOK_LPAREN)
                    {
                        const uint8_t epd = pdepths[q];
                        es = q + 1u;
                        ee = wf_find_rparen_depth(tile->kind, pdepths, es, end_p, epd);
                        q = ee < end_p ? ee + 1u : end_p;
                    }
                    n_total += 1u;
                    if (n_ops < 16u)
                    {
                        WfAsmOp* const op = &ops[n_ops++];
                        op->expr_s = es;
                        op->expr_e = ee;
                        op->name_id = name_id;
                        op->is_out = (sec == 1u);
                        op->is_rw = (sec == 1u && clen > 0u && cbuf[0] == '+');
                        memcpy(op->constr, cbuf, clen + 1u);
                        if (sec == 1u)
                        {
                            n_outs = n_ops;
                        }
                    }
                    if (q < end_p && kinds[q] == WF_TOK_COMMA)
                    {
                        q += 1u;
                        bad = bad || q >= end_p || kinds[q] == WF_TOK_COLON;
                    }
                    else
                    {
                        bad = bad || (q < end_p && kinds[q] != WF_TOK_COLON);
                    }
                    continue;
                }
            }
            bad = bad || sec != 3u || (kinds[q] != WF_TOK_STR && kinds[q] != WF_TOK_COMMA);
            q += 1u;
        }

        if (n_ops != 0u)
        {
            wf_declare_operand(eng, ops[0].expr_s, ops[n_ops - 1u].expr_e); // they are evaluated in an order of their own
        }
        if (bad || n_total > 16u)
        {
            wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
        }
        else if (nlen == 0u)
        {
            if (!wf_lower_empty_asm_cold(eng, ops, n_outs, n_ops))
            {
                wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
            }
        }
        else if (strcmp(tmpl, "pause") == 0 && n_ops == 0u)
        {
            static const uint8_t b[2] = { 0xF3u, 0x90u };
            wf_emit_raw_cold(eng, b, 2u);
        }
        else if (strcmp(tmpl, "hlt") == 0 && n_ops == 0u)
        {
            static const uint8_t b[1] = { 0xF4u };
            wf_emit_raw_cold(eng, b, 1u);
        }
        else if (strcmp(tmpl, "mfence") == 0 && n_ops == 0u)
        {
            static const uint8_t b[3] = { 0x0Fu, 0xAEu, 0xF0u };
            wf_emit_raw_cold(eng, b, 3u);
        }
        else if (strcmp(tmpl, "syscall") == 0 && wf_asm_syscall_shape_cold(eng, ops, n_outs, n_ops, in_regs))
        {
            int32_t in_slots[8];
            const uint32_t nin = n_ops - n_outs;
            for (uint32_t k = 0u; k < nin; k += 1u)
            {
                const WfAsmOp* const op = &ops[n_outs + k];
                const WfVal iv = wf_lower_expr_slice_ex(eng, op->expr_s, op->expr_e, WF_REG_RAX, 0u);
                wf_emit_load_lval(eng, iv, WF_REG_RAX);
                eng->fn_next_slot -= 8;
                in_slots[k] = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, in_slots[k]));
            }
            for (uint32_t k = 0u; k < nin; k += 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, in_regs[k], WF_REG_RBP, 0u, 0u, in_slots[k]));
            }
            static const uint8_t sc[2] = { 0x0Fu, 0x05u };
            wf_emit_raw_cold(eng, sc, 2u);
            if (n_outs > 0u)
            {
                wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
            }
        }
        else if (strcmp(tmpl, "bsf %1,%0") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=r r") && wf_asm_same_word_cold(eng, ops, 0u, 2u))
        {
            const WfVal iv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            const uint32_t sz = wf_ty_size_log2(wf_val_type(iv));
            wf_emit_load_lval(eng, iv, WF_REG_RAX);
            static const uint8_t bsf64[4] = { 0x48u, 0x0Fu, 0xBCu, 0xC0u };
            static const uint8_t bsf32[3] = { 0x0Fu, 0xBCu, 0xC0u };
            if (sz == 3u)
            {
                wf_emit_raw_cold(eng, bsf64, 4u);
            }
            else
            {
                wf_emit_raw_cold(eng, bsf32, 3u);
            }
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "bsr %1,%0") == 0 || strcmp(tmpl, "bsr %1,%0 ; xor $63,%0") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=r r") &&
                 wf_asm_op_class_cold(eng, &ops[0]) == 3u && wf_asm_op_class_cold(eng, &ops[1]) == 3u)
        {
            const WfVal iv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, iv, WF_REG_RAX);
            static const uint8_t bsr64[4] = { 0x48u, 0x0Fu, 0xBDu, 0xC0u };
            wf_emit_raw_cold(eng, bsr64, 4u);
            if (tmpl[9] != 0)
            {
                static const uint8_t x63[4] = { 0x48u, 0x83u, 0xF0u, 0x3Fu };
                wf_emit_raw_cold(eng, x63, 4u);
            }
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if (strcmp(tmpl, "lock ; cmpxchg %3, %1") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 2u, "=a =m a r") && wf_asm_same_word_cold(eng, ops, 0u, 4u))
        {
            const WfVal tv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, tv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t tslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tslot));
            const WfVal sv = wf_lower_expr_slice_ex(eng, ops[n_outs + 1u].expr_s, ops[n_outs + 1u].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, sv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t sslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sslot));
            const WfAsmObject object = wf_asm_load_mem_addr_cold(eng, ops[1].expr_s, ops[1].expr_e, WF_REG_R11);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, tslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, sslot));
            const uint32_t sz = wf_ty_size_log2(object.ty);
            static const uint8_t cx2[5] = { 0xF0u, 0x41u, 0x0Fu, 0xB1u, 0x0Bu };
            static const uint8_t cx3[5] = { 0xF0u, 0x49u, 0x0Fu, 0xB1u, 0x0Bu };
            if (sz == 3u)
            {
                wf_emit_raw_cold(eng, cx3, 5u);
            }
            else
            {
                wf_emit_raw_cold(eng, cx2, 5u);
            }
            wf_asm_reload_object_cold(eng, object);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "xchg %0, %1") == 0 || strcmp(tmpl, "lock ; xadd %0, %1") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 2u, "=r =m 0") &&
                 wf_asm_same_word_cold(eng, ops, 0u, 3u))
        {
            const WfVal vv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, vv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t vslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
            const WfAsmObject object = wf_asm_load_mem_addr_cold(eng, ops[1].expr_s, ops[1].expr_e, WF_REG_R11);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
            const uint32_t sz = wf_ty_size_log2(object.ty);
            if (tmpl[0] == 'x')
            {
                static const uint8_t x2[3] = { 0x41u, 0x87u, 0x03u };
                static const uint8_t x3[3] = { 0x49u, 0x87u, 0x03u };
                if (sz == 3u)
                {
                    wf_emit_raw_cold(eng, x3, 3u);
                }
                else
                {
                    wf_emit_raw_cold(eng, x2, 3u);
                }
            }
            else
            {
                static const uint8_t xa2[5] = { 0xF0u, 0x41u, 0x0Fu, 0xC1u, 0x03u };
                static const uint8_t xa3[5] = { 0xF0u, 0x49u, 0x0Fu, 0xC1u, 0x03u };
                if (sz == 3u)
                {
                    wf_emit_raw_cold(eng, xa3, 5u);
                }
                else
                {
                    wf_emit_raw_cold(eng, xa2, 5u);
                }
            }
            wf_asm_reload_object_cold(eng, object);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "lock ; and %1, %0") == 0 || strcmp(tmpl, "lock ; or %1, %0") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=m r") &&
                 wf_asm_same_word_cold(eng, ops, 0u, 2u))
        {
            const WfVal vv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, vv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t vslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
            const WfAsmObject object = wf_asm_load_mem_addr_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_R11);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, vslot));
            const uint32_t sz = wf_ty_size_log2(object.ty);
            const uint8_t opb = tmpl[7] == 'a' ? 0x21u : 0x09u;
            const uint8_t b[4] = { 0xF0u, sz == 3u ? 0x49u : 0x41u, opb, 0x03u };
            wf_emit_raw_cold(eng, b, 4u);
            wf_asm_reload_object_cold(eng, object);
        }
        else if ((strcmp(tmpl, "lock ; incl %0") == 0 || strcmp(tmpl, "lock ; decl %0") == 0 || strcmp(tmpl, "lock ; incq %0") == 0 ||
                  strcmp(tmpl, "lock ; decq %0") == 0) &&
                 wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=m m") && wf_asm_same_word_cold(eng, ops, 0u, 2u) &&
                 wf_asm_op_class_cold(eng, &ops[0]) == (tmpl[10] == 'q' ? 3u : 2u))
        {
            const WfAsmObject object = wf_asm_load_mem_addr_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_R11);
            const uint8_t b[4] = { 0xF0u, tmpl[10] == 'q' ? 0x49u : 0x41u, 0xFFu, tmpl[7] == 'i' ? 0x03u : 0x0Bu }; // lock inc/dec [r11]
            wf_emit_raw_cold(eng, b, 4u);
            wf_asm_reload_object_cold(eng, object);
        }
        else if (strcmp(tmpl, "mov %%fs:0,%0") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=r") && wf_asm_op_class_cold(eng, &ops[0]) == 3u)
        {
            static const uint8_t fs0[9] = { 0x64u, 0x48u, 0x8Bu, 0x04u, 0x25u, 0x00u, 0x00u, 0x00u, 0x00u };
            wf_emit_raw_cold(eng, fs0, 9u);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "sqrtsd %1, %0") == 0 || strcmp(tmpl, "sqrtss %1, %0") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=x x") &&
                 wf_asm_op_class_cold(eng, &ops[0]) == (tmpl[5] == 'd' ? BUSTER_WF_ASM_F64 : BUSTER_WF_ASM_F32) &&
                 wf_asm_op_class_cold(eng, &ops[1]) == wf_asm_op_class_cold(eng, &ops[0]))
        {
            const bool is_f64 = tmpl[5] == 'd';
            const WfVal iv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, iv, WF_REG_RAX);
            wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_RAX);
            const uint8_t sq[4] = { is_f64 ? 0xF2u : 0xF3u, 0x0Fu, 0x51u, 0xC0u };
            wf_emit_raw_cold(eng, sq, 4u);
            wf_emit_xmm_mov_gp_cold(eng, false, is_f64, 0u, WF_REG_RAX);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "cvtsd2si %1, %0") == 0 || strcmp(tmpl, "cvtss2si %1, %0") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=r x") &&
                 wf_asm_op_class_cold(eng, &ops[0]) == 3u && wf_asm_op_class_cold(eng, &ops[1]) == (tmpl[4] == 'd' ? BUSTER_WF_ASM_F64 : BUSTER_WF_ASM_F32))
        {
            const bool is_f64 = tmpl[4] == 'd';
            const WfVal iv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, iv, WF_REG_RAX);
            wf_emit_xmm_mov_gp_cold(eng, true, is_f64, 0u, WF_REG_RAX);
            const uint8_t cv[5] = { is_f64 ? 0xF2u : 0xF3u, 0x48u, 0x0Fu, 0x2Du, 0xC0u };
            wf_emit_raw_cold(eng, cv, 5u);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if (strcmp(tmpl, "pcmpeqd %0, %0") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=x") &&
                 (wf_asm_op_class_cold(eng, &ops[0]) == BUSTER_WF_ASM_F32 || wf_asm_op_class_cold(eng, &ops[0]) == BUSTER_WF_ASM_F64))
        {
            wf_emit_movabs_i64_cold(eng, WF_REG_RAX, UINT64_MAX);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "psrlq $1, %0") == 0 || strcmp(tmpl, "psrld $1, %0") == 0) && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "+x") &&
                 wf_asm_op_class_cold(eng, &ops[0]) == (tmpl[4] == 'q' ? BUSTER_WF_ASM_F64 : BUSTER_WF_ASM_F32))
        {
            const WfVal iv = wf_lower_expr_slice_ex(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, iv, WF_REG_RAX);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHR_RI, tmpl[4] == 'q' ? 3u : 2u, WF_REG_RAX, 0u, 0u, 0u, 1));
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if (strcmp(tmpl, "andps %1, %0") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "+x x") &&
                 (wf_asm_op_class_cold(eng, &ops[0]) == BUSTER_WF_ASM_F32 || wf_asm_op_class_cold(eng, &ops[0]) == BUSTER_WF_ASM_F64) &&
                 wf_asm_op_class_cold(eng, &ops[1]) == wf_asm_op_class_cold(eng, &ops[0]))
        {
            const WfVal lv = wf_lower_expr_slice_ex(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, lv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t lslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, lslot));
            const WfVal rv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RCX, 0u);
            wf_emit_load_lval(eng, rv, WF_REG_RCX);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, lslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_AND_RR, 3u, WF_REG_RAX, WF_REG_RCX, 0u, 0u, 0));
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
        }
        else if ((strcmp(tmpl, "cpuid") == 0 && wf_asm_cpuid_shape_cold(eng, ops, n_outs, n_ops, "=b", &leaf_src, &sub_src)) ||
                 ((strcmp(tmpl, "xchg{q|} {%%|}rbx,%q1 cpuid xchg{q|} {%%|}rbx,%q1") == 0 || strcmp(tmpl, "xchgq %%rbx,%q1 cpuid xchgq %%rbx,%q1") == 0) &&
                  wf_asm_cpuid_shape_cold(eng, ops, n_outs, n_ops, "=r", &leaf_src, &sub_src)))
        {
            const WfVal lv = wf_lower_expr_slice_ex(eng, ops[leaf_src].expr_s, ops[leaf_src].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, lv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t lslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, lslot));
            int32_t cslot = 0;
            if (sub_src < n_ops)
            {
                const WfVal cv = wf_lower_expr_slice_ex(eng, ops[sub_src].expr_s, ops[sub_src].expr_e, WF_REG_RCX, 0u);
                wf_emit_load_lval(eng, cv, WF_REG_RCX);
                eng->fn_next_slot -= 8;
                cslot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, cslot));
            }
            eng->fn_next_slot -= 32;
            const int32_t rslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_s = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_s));
            wf_eh_note_pending_cold(eng, eh_s, WF_EH_EV_REG_AT_RSP, BUSTER_WF_TARGET_DWARF_RBX, 0u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, lslot));
            if (cslot != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, cslot));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RCX, WF_REG_RCX, 0u, 0u, 0));
            }
            static const uint8_t cp[2] = { 0x0Fu, 0xA2u };
            wf_emit_raw_cold(eng, cp, 2u);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RBX, WF_REG_RBP, 0u, 0u, rslot + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, rslot + 16));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 24));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, WF_REG_RBX, 0u, 0u, 0u, 0));
            const uint32_t eh_e = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eh_e));
            wf_eh_note_pending_cold(eng, eh_e, WF_EH_EV_REG_RESTORE, BUSTER_WF_TARGET_DWARF_RBX, 0u);
            for (uint32_t oi = 0u; oi < 4u; oi += 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot + (int32_t)(oi * 8u)));
                wf_asm_store_op_cold(eng, ops[oi].expr_s, ops[oi].expr_e, WF_REG_RAX);
            }
        }
        else if (strcmp(tmpl, "xgetbv") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 2u, "=a =d c") &&
                 (wf_asm_op_class_cold(eng, &ops[0]) == 2u || wf_asm_op_class_cold(eng, &ops[0]) == 3u) &&
                 (wf_asm_op_class_cold(eng, &ops[1]) == 2u || wf_asm_op_class_cold(eng, &ops[1]) == 3u) && wf_asm_op_class_cold(eng, &ops[2]) <= 3u)
        {
            const WfVal cv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RCX, 0u);
            wf_emit_load_lval(eng, cv, WF_REG_RCX);
            static const uint8_t xg[3] = { 0x0Fu, 0x01u, 0xD0u };
            wf_emit_raw_cold(eng, xg, 3u);
            eng->fn_next_slot -= 16;
            const int32_t rslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RDX, WF_REG_RBP, 0u, 0u, rslot + 8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot + 8));
            wf_asm_store_op_cold(eng, ops[1].expr_s, ops[1].expr_e, WF_REG_RAX);
        }
        else if (strcmp(tmpl, "mov %1, %0 ; lock ; orl $0,(%%rsp)") == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, 1u, "=m r") &&
                 wf_asm_same_word_cold(eng, ops, 0u, 2u))
        {
            const WfVal vv = wf_lower_expr_slice_ex(eng, ops[n_outs].expr_s, ops[n_outs].expr_e, WF_REG_RAX, 0u);
            wf_emit_load_lval(eng, vv, WF_REG_RAX);
            wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
            static const uint8_t fence[5] = { 0xF0u, 0x83u, 0x0Cu, 0x24u, 0x00u };
            wf_emit_raw_cold(eng, fence, 5u);
        }
        else if (strcmp(tmpl, "mov %1,%%rsp ; jmp *%0") == 0 && n_outs == 0u && n_ops == 2u &&
                 strcmp(ops[0].constr, "r") == 0 && strcmp(ops[1].constr, "r") == 0)
        {
            const uint32_t pty = wf_asm_operand_ty_cold(eng, &ops[0]);
            const uint32_t sty = wf_asm_operand_ty_cold(eng, &ops[1]);
            const bool p_ok = (pty & BUSTER_WF_TY_PTR_MASK) != 0u || pty == wf_ty_scalar(3u, false) || pty == wf_ty_scalar(3u, true);
            const bool s_ok = (sty & BUSTER_WF_TY_PTR_MASK) != 0u || sty == wf_ty_scalar(3u, false) || sty == wf_ty_scalar(3u, true);
            if (p_ok && s_ok)
            {
                eng->fn_next_slot -= 16;
                const int32_t pslot = eng->fn_next_slot;
                const int32_t sslot = pslot + 8;
                const WfVal pv = wf_lower_expr_slice_ex(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX, 0u);
                wf_emit_load_lval(eng, pv, WF_REG_RAX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
                const WfVal sv = wf_lower_expr_slice_ex(eng, ops[1].expr_s, ops[1].expr_e, WF_REG_RAX, 0u);
                wf_emit_load_lval(eng, sv, WF_REG_RAX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, pslot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RCX, WF_REG_RBP, 0u, 0u, sslot));
                static const uint8_t crtjmp[5] = { 0x48u, 0x89u, 0xCCu, 0xFFu, 0xE0u }; // mov %rcx,%rsp ; jmp *%rax
                wf_emit_raw_cold(eng, crtjmp, 5u);
            }
            else
            {
                wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
            }
        }
        else if (strcmp(tmpl, "fabs") == 0 && n_outs == 1u && n_ops == 1u && strcmp(ops[0].constr, "+t") == 0)
        {
            static const uint8_t fabs_b[2] = { 0xD9u, 0xE1u };
            wf_asm_x87_unary_cold(eng, &ops[0], tmpl, fabs_b, 2u);
        }
        else if (strcmp(tmpl, "fsqrt") == 0 && n_outs == 1u && n_ops == 1u && strcmp(ops[0].constr, "+t") == 0)
        {
            static const uint8_t fsqrt_b[2] = { 0xD9u, 0xFAu };
            wf_asm_x87_unary_cold(eng, &ops[0], tmpl, fsqrt_b, 2u);
        }
        else if (strcmp(tmpl, "frndint") == 0 && n_outs == 1u && n_ops == 1u && strcmp(ops[0].constr, "+t") == 0)
        {
            static const uint8_t frndint_b[2] = { 0xD9u, 0xFCu };
            wf_asm_x87_unary_cold(eng, &ops[0], tmpl, frndint_b, 2u);
        }
        else if (strcmp(tmpl, "fistpll %0") == 0 && n_outs == 1u && n_ops == 2u &&
                 strcmp(ops[0].constr, "=m") == 0 && strcmp(ops[1].constr, "t") == 0)
        {
            const bool ok = wf_asm_operand_ty_cold(eng, &ops[0]) == wf_ty_scalar(3u, false) &&
                            wf_ty_is_ldouble(wf_asm_operand_ty_cold(eng, &ops[1])) &&
                            wf_asm_ldouble_addr_cold(eng, &ops[1], WF_REG_R11);
            if (ok)
            {
                wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_R11, 0u); // fldt x
                eng->fn_next_slot -= 8;
                const int32_t rslot = eng->fn_next_slot;
                wf_emit_x87_mem_cold(eng, 0xDFu, 7u, WF_REG_RBP, rslot); // fistpll [rbp+rslot]
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, rslot));
                wf_asm_store_op_cold(eng, ops[0].expr_s, ops[0].expr_e, WF_REG_RAX);
            }
            else
            {
                wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
            }
        }
        else if ((strcmp(tmpl, "fprem; fnstsw %%ax") == 0 || strcmp(tmpl, "fprem1; fnstsw %%ax") == 0) &&
                 n_outs == 2u && n_ops == 3u && strcmp(ops[0].constr, "+t") == 0 &&
                 strcmp(ops[1].constr, "=a") == 0 && strcmp(ops[2].constr, "u") == 0)
        {
            const uint32_t fty = wf_asm_operand_ty_cold(eng, &ops[1]);
            bool ok = (fty == wf_ty_scalar(1u, true) || fty == wf_ty_scalar(2u, true)) &&
                      wf_ty_is_ldouble(wf_asm_operand_ty_cold(eng, &ops[0])) &&
                      wf_ty_is_ldouble(wf_asm_operand_ty_cold(eng, &ops[2]));
            int32_t yslot = 0;
            int32_t xslot = 0;
            if (ok)
            {
                eng->fn_next_slot -= 16;
                yslot = eng->fn_next_slot;
                xslot = yslot + 8;
                ok = wf_asm_ldouble_addr_cold(eng, &ops[2], WF_REG_R11);
                if (ok)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, yslot));
                    ok = wf_asm_ldouble_addr_cold(eng, &ops[0], WF_REG_R11);
                }
                if (ok)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, xslot));
                }
            }
            if (ok)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, yslot));
                wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_R11, 0u); // fldt y
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, xslot));
                wf_emit_x87_mem_cold(eng, 0xDBu, 5u, WF_REG_R11, 0u); // fldt x; r11 stays x's address
                static const uint8_t fprem_b[2] = { 0xD9u, 0xF8u };
                static const uint8_t fprem1_b[2] = { 0xD9u, 0xF5u };
                wf_emit_raw_cold(eng, strcmp(tmpl, "fprem1; fnstsw %%ax") == 0 ? fprem1_b : fprem_b, 2u);
                static const uint8_t fnstsw_ax[2] = { 0xDFu, 0xE0u };
                wf_emit_raw_cold(eng, fnstsw_ax, 2u); // status immediately after fprem
                wf_emit_x87_mem_cold(eng, 0xDBu, 7u, WF_REG_R11, 0u); // fstpt x, pops st(0)
                static const uint8_t fstp_st0[2] = { 0xDDu, 0xD8u };
                wf_emit_raw_cold(eng, fstp_st0, 2u); // pop y
                wf_asm_store_op_cold(eng, ops[1].expr_s, ops[1].expr_e, WF_REG_RAX);
            }
            else
            {
                wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
            }
        }
        else if (wf_lower_ext_asm_cold(eng, (const char*)tmpl_raw, tlen, ops, n_outs, n_ops, clob_s, end_p))
        {
            // Handled as extended GNU inline assembly (#6802/#6803).
        }
        else
        {
            wf_fail_named_cold(eng, tmpl, " unsupported inline assembly");
        }

        p = end_p < body_end ? end_p + 1u : body_end;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else
        {
            wf_fail_cold(eng, "expected ';' after an asm statement");
        }
        result = p;
    }
    return result;
}
