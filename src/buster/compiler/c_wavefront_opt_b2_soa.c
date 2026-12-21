// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 Winner — AVX-512 Data-Parallel SoA
// (#5520, #5523 Opt-2.3; 9700X record buster-performance@19d1fc8f04; follow-up #5620):
//   Zen 5 silicon-tuned data-parallel SoA backend:
//   - K-LiveDCE: 64-wide AVX-512 vpermi2b classify (roots/barriers/phis/allocas/u0/u1/u2),
//                direct uint64_t path for <=64-inst functions (63% of SQLite), branchless
//                reverse-RPO DCE, 16-wide AVX-512 branchless cross-BB extraction, and native
//                64b / 512b ZMM vpternlogq(0xF4) bitset dataflow (zero AoS list unpacking!).
//   - K-Match:   Direct backward live scan (zero vpcompressd live_idx), barrier-free block
//                mem_epoch skip (68.5% of SQLite blocks), compact 32 B WfOptMop stream with
//                `ni` branchless sentinel, and outlined cold rare ops for L1I compactness.
//   - K-RA:      Branchless sentinel-indexed interval builder (branchless sorted stream,
//                ARG_MOV pref, and hazard prefix sum), reverse-RPO single-touch bitset live-in
//                extension + 2-pred fast path, in-register 16-lane ZMM interval-expiration RA
//                (zero STL-forwarding stalls!) + branchless free-reg pick + outlined cold
//                evict/XMM/spill, lazy reg_end_pos sync (zero per-block memset on fast blocks),
//                and dedicated fast emitter with 1-op flag projection (`mfl & 0x0Fu`).
// Zero recursion, single return per function, zero goto.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_b2_edge.c>
#include <buster/compiler/c_wavefront_opt_b2_verify.c>
#include <immintrin.h>

#define BUSTER_B2_NOINLINE __attribute__((noinline))
#define BUSTER_B2_COLD __attribute__((noinline, cold))
#define BUSTER_B2_OUTLINE __attribute__((noinline, section(".text.unlikely.")))
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_B2_PMOST __attribute__((noinline, preserve_most))
#define BUSTER_B2_COLD_PMOST __attribute__((noinline, cold, preserve_most))
#define BUSTER_B2_OUTLINE_PMOST __attribute__((noinline, preserve_most, section(".text.unlikely.")))
#else
#define BUSTER_B2_PMOST BUSTER_B2_NOINLINE
#define BUSTER_B2_COLD_PMOST BUSTER_B2_COLD
#define BUSTER_B2_OUTLINE_PMOST BUSTER_B2_OUTLINE
#endif
#if defined(__clang__)
#define BUSTER_B2_NOUNROLL _Pragma("clang loop unroll(disable)")
#define BUSTER_B2_NOVEC _Pragma("clang loop vectorize(disable) unroll(disable)")
#else
#define BUSTER_B2_NOUNROLL
#define BUSTER_B2_NOVEC
#endif

// Outlined 64B-aligned arena allocators: eliminates ~8 KiB of duplicated inline arena stubs from hot L1I!
static BUSTER_B2_NOINLINE void* wf_b2_soa_alloc(WfOptIrArena* arena, size_t size)
{
    return wf_opt_ir_arena_alloc(arena, size, 64u);
}

static BUSTER_B2_NOINLINE void* wf_b2_soa_zalloc(WfOptIrArena* arena, size_t size)
{
    return wf_opt_ir_arena_zalloc(arena, size, 64u);
}

#define BUSTER_SOA_P_ROOT UINT8_C(0x01)
#define BUSTER_SOA_P_VROOT UINT8_C(0x02)
#define BUSTER_SOA_P_MBAR UINT8_C(0x04)
#define BUSTER_SOA_P_PHI UINT8_C(0x08)
#define BUSTER_SOA_P_ALLOCA UINT8_C(0x10)
#define BUSTER_SOA_P_U0 UINT8_C(0x20)
#define BUSTER_SOA_P_U1 UINT8_C(0x40)
#define BUSTER_SOA_P_U2 UINT8_C(0x80)

// Unified 128-entry opcode property LUT for 64-wide AVX-512 vpermi2b classification:
//   bits 0..4: ROOT, VROOT, MBAR, PHI, ALLOCA
//   bits 5..7: U0, U1, U2 (standard fixed SSA operands; 0 for special ops PHI*/CALL*/RET/ALLOCA)
static const uint8_t wf_b2_soa_op_props[128] __attribute__((aligned(64))) = {
    [WF_IR_OP_ALLOCA] = BUSTER_SOA_P_ALLOCA | BUSTER_SOA_P_U0,
    [WF_IR_OP_PHI2] = BUSTER_SOA_P_PHI,
    [WF_IR_OP_PHI] = BUSTER_SOA_P_PHI,
    [WF_IR_OP_ADD] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_SUB] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_MUL] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_SDIV] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_UDIV] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_SREM] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_UREM] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_AND] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_OR] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_XOR] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_SHL] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_LSHR] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_ASHR] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_NEG] = BUSTER_SOA_P_U0,
    [WF_IR_OP_NOT] = BUSTER_SOA_P_U0,
    [WF_IR_OP_I128_MAKE] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_I128_LO] = BUSTER_SOA_P_U0,
    [WF_IR_OP_I128_HI] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FADD] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_FSUB] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_FMUL] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_FDIV] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_FNEG] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FMA] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_ICMP] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_FCMP] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_SELECT] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_TRUNC] = BUSTER_SOA_P_U0,
    [WF_IR_OP_ZEXT] = BUSTER_SOA_P_U0,
    [WF_IR_OP_SEXT] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FPTRUNC] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FPEXT] = BUSTER_SOA_P_U0,
    [WF_IR_OP_SITOFP] = BUSTER_SOA_P_U0,
    [WF_IR_OP_UITOFP] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FPTOSI] = BUSTER_SOA_P_U0,
    [WF_IR_OP_FPTOUI] = BUSTER_SOA_P_U0,
    [WF_IR_OP_PTRTOINT] = BUSTER_SOA_P_U0,
    [WF_IR_OP_INTTOPTR] = BUSTER_SOA_P_U0,
    [WF_IR_OP_BITCAST] = BUSTER_SOA_P_U0,
    [WF_IR_OP_PTRADD] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_LOAD] = BUSTER_SOA_P_VROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_STORE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_MEMCPY] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_MEMMOVE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_MEMSET] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_AGG_LOAD] = BUSTER_SOA_P_VROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_AGG_STORE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_ATOMIC_LOAD] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0,
    [WF_IR_OP_ATOMIC_STORE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_ATOMIC_RMW] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_ATOMIC_CAS] =
        BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_FENCE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR,
    [WF_IR_OP_LOAD_ALIGNED_PAGE] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1 | BUSTER_SOA_P_U2,
    [WF_IR_OP_VBROADCAST] = BUSTER_SOA_P_U0,
    [WF_IR_OP_VEXTRACT_LANE] = BUSTER_SOA_P_U0,
    [WF_IR_OP_VINSERT_LANE] = BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_CALL] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR,
    [WF_IR_OP_CALL_IND] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR,
    [WF_IR_OP_CALL_HELPER] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR,
    [WF_IR_OP_INLINE_ASM] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR,
    [WF_IR_OP_VA_START] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0,
    [WF_IR_OP_VA_ARG] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0,
    [WF_IR_OP_VA_COPY] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0 | BUSTER_SOA_P_U1,
    [WF_IR_OP_VA_END] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_MBAR | BUSTER_SOA_P_U0,
    [WF_IR_OP_BR] = BUSTER_SOA_P_ROOT,
    [WF_IR_OP_COND_BR] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_BR_TABLE] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_INDIRECT_BR] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_RET] = BUSTER_SOA_P_ROOT | BUSTER_SOA_P_U0,
    [WF_IR_OP_UNREACHABLE] = BUSTER_SOA_P_ROOT,
};

_Static_assert(WF_IR_OP_CALL_IND == WF_IR_OP_CALL + 1 && WF_IR_OP_CALL_HELPER == WF_IR_OP_CALL + 2,
               "WF_IR_OP_CALL* opcodes must be contiguous for AVX-512 range classify");

// Operand-presence bitmask per IR opcode for branchless cmov operand extraction:
//   bits 0..2: op0/op1/op2 may hold SSA value IDs; bit 3 (0x08): special (PHI/PHI2/CALL*).
static const uint8_t wf_b2_soa_op_uses[128] __attribute__((aligned(64))) = {
    [WF_IR_OP_ALLOCA] = 0x01u,       [WF_IR_OP_PHI2] = 0x08u,        [WF_IR_OP_PHI] = 0x08u,
    [WF_IR_OP_ADD] = 0x03u,          [WF_IR_OP_SUB] = 0x03u,         [WF_IR_OP_MUL] = 0x03u,
    [WF_IR_OP_SDIV] = 0x03u,         [WF_IR_OP_UDIV] = 0x03u,        [WF_IR_OP_SREM] = 0x03u,
    [WF_IR_OP_UREM] = 0x03u,         [WF_IR_OP_AND] = 0x03u,         [WF_IR_OP_OR] = 0x03u,
    [WF_IR_OP_XOR] = 0x03u,          [WF_IR_OP_SHL] = 0x03u,         [WF_IR_OP_LSHR] = 0x03u,
    [WF_IR_OP_ASHR] = 0x03u,         [WF_IR_OP_NEG] = 0x01u,         [WF_IR_OP_NOT] = 0x01u,
    [WF_IR_OP_I128_MAKE] = 0x03u,    [WF_IR_OP_I128_LO] = 0x01u,     [WF_IR_OP_I128_HI] = 0x01u,
    [WF_IR_OP_FADD] = 0x03u,         [WF_IR_OP_FSUB] = 0x03u,        [WF_IR_OP_FMUL] = 0x03u,
    [WF_IR_OP_FDIV] = 0x03u,         [WF_IR_OP_FNEG] = 0x01u,        [WF_IR_OP_FMA] = 0x07u,
    [WF_IR_OP_ICMP] = 0x03u,         [WF_IR_OP_FCMP] = 0x03u,        [WF_IR_OP_SELECT] = 0x07u,
    [WF_IR_OP_TRUNC] = 0x01u,        [WF_IR_OP_ZEXT] = 0x01u,        [WF_IR_OP_SEXT] = 0x01u,
    [WF_IR_OP_FPTRUNC] = 0x01u,      [WF_IR_OP_FPEXT] = 0x01u,       [WF_IR_OP_SITOFP] = 0x01u,
    [WF_IR_OP_UITOFP] = 0x01u,       [WF_IR_OP_FPTOSI] = 0x01u,      [WF_IR_OP_FPTOUI] = 0x01u,
    [WF_IR_OP_PTRTOINT] = 0x01u,     [WF_IR_OP_INTTOPTR] = 0x01u,    [WF_IR_OP_BITCAST] = 0x01u,
    [WF_IR_OP_PTRADD] = 0x03u,       [WF_IR_OP_LOAD] = 0x01u,        [WF_IR_OP_STORE] = 0x03u,
    [WF_IR_OP_MEMCPY] = 0x07u,       [WF_IR_OP_MEMMOVE] = 0x07u,     [WF_IR_OP_MEMSET] = 0x07u,
    [WF_IR_OP_AGG_LOAD] = 0x01u,     [WF_IR_OP_AGG_STORE] = 0x03u,   [WF_IR_OP_ATOMIC_LOAD] = 0x01u,
    [WF_IR_OP_ATOMIC_STORE] = 0x03u, [WF_IR_OP_ATOMIC_RMW] = 0x03u,  [WF_IR_OP_ATOMIC_CAS] = 0x07u,
    [WF_IR_OP_LOAD_ALIGNED_PAGE] = 0x07u, [WF_IR_OP_VBROADCAST] = 0x01u,
    [WF_IR_OP_VEXTRACT_LANE] = 0x01u, [WF_IR_OP_VINSERT_LANE] = 0x03u,
    [WF_IR_OP_CALL] = 0x08u,         [WF_IR_OP_CALL_IND] = 0x08u,    [WF_IR_OP_CALL_HELPER] = 0x08u,
    [WF_IR_OP_VA_START] = 0x01u,     [WF_IR_OP_VA_ARG] = 0x01u,      [WF_IR_OP_VA_COPY] = 0x03u,
    [WF_IR_OP_VA_END] = 0x01u,       [WF_IR_OP_COND_BR] = 0x01u,     [WF_IR_OP_BR_TABLE] = 0x01u,
    [WF_IR_OP_INDIRECT_BR] = 0x01u,  [WF_IR_OP_RET] = 0x01u,
};

// 1-byte remat tag LUT (1 = always remat, 2 = static alloca iff op0 == VAL_NONE).
static const uint8_t wf_b2_soa_op_remat_lut[128] __attribute__((aligned(64))) = {
    [WF_IR_OP_ICONST] = 1u,    [WF_IR_OP_FCONST] = 1u, [WF_IR_OP_SYMADDR] = 1u,
    [WF_IR_OP_BLOCKADDR] = 1u, [WF_IR_OP_UNDEF] = 1u,  [WF_IR_OP_ALLOCA] = 2u,
};

static uint32_t wf_b2_soa_iota64[64] __attribute__((aligned(64))) = {
    0u,  1u,  2u,  3u,  4u,  5u,  6u,  7u,  8u,  9u,  10u, 11u, 12u, 13u, 14u, 15u,
    16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u,
    32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u,
    48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u,
};

typedef struct WfB2SoaCtx WfB2SoaCtx;
struct WfB2SoaCtx
{
    uint32_t* inst_bb;
    uint32_t* use_cnt;
    uint64_t* root_bits;
    uint64_t* bar_bits;
    uint64_t* phi_bits;
    uint64_t* alloca_bits;
    uint64_t* u0_bits;
    uint64_t* u1_bits;
    uint64_t* u2_bits;
    uint64_t* call_bits;
    uint32_t* alloca_off;
    uint32_t* phi_rpo_blocks;
    uint32_t phi_bb_count;
    uint32_t static_alloca_bytes;
    uint32_t total_phi_count;
    bool has_any_alloca;
    bool has_any_u2;
    bool has_any_call;
};

// ---------------------------------------------------------------------------
// Arm B Kernel 1: K-LiveDCE (Direct <=64 Fast Tier + Fused Branchless XBB + Native Bitset Dataflow)
// ---------------------------------------------------------------------------

typedef struct WfB2SoaXbbAcc WfB2SoaXbbAcc;
struct WfB2SoaXbbAcc
{
    uint64_t* up_pairs; // packed ((uint64_t)use_bb << 32) | val
    uint32_t up_cnt;
    uint32_t up_cap;
};

static inline void wf_b2_soa_add_xbb(WfB2SoaXbbAcc* xacc, uint32_t use_bb, uint32_t v)
{
    xacc->up_pairs[xacc->up_cnt] = ((uint64_t)use_bb << 32) | (uint64_t)v;
    xacc->up_cnt += 1u;
}

static inline void wf_b2_soa_rec_wl(uint64_t* live_bits, uint32_t* wl, uint32_t* wl_top, uint32_t* use_cnt,
                                    const uint32_t* inst_bb, WfB2SoaXbbAcc* xacc, uint32_t use_bb, uint32_t v,
                                    uint32_t ni)
{
    if (v < ni)
    {
        use_cnt[v] += 1u;
        const uint64_t bit = UINT64_C(1) << (v & 63u);
        if ((live_bits[v >> 6] & bit) == 0u)
        {
            live_bits[v >> 6] |= bit;
            wl[*wl_top] = v;
            *wl_top += 1u;
        }
        if (inst_bb[v] != use_bb)
        {
            wf_b2_soa_add_xbb(xacc, use_bb, v);
        }
    }
}

// Fast Tier A: ni <= 64 functions (63.1% of SQLite!). Native uint64_t bitset live_in + clzll bit-skip!
static BUSTER_B2_NOINLINE bool wf_b2_soa_live_le64(WfOptB2Work* work, const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                   WfOptB2FuncOut* out, WfB2SoaCtx* ctx, uint64_t root_m,
                                                   uint64_t has_uses_m)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint8_t* const restrict sf_op = sf->op;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint32_t* const restrict sf_op2 = sf->op2;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    uint32_t* const restrict use_cnt = ctx->use_cnt;

    out->live_in_use_bitset = true;
    out->live_in_xbb_val = wf_b2_soa_iota64;
    out->live_in_xbb_count = ni;

    if (nb == 1u)
    {
        out->rpo_order[0] = 0u;
        out->rpo_num[0] = 0u;
        out->rpo_count = 1u;
        memset(ctx->inst_bb, 0, (size_t)ni * sizeof(uint32_t));
        uint64_t live = root_m;
        uint64_t todo = live & has_uses_m;
        while (todo != 0u)
        {
            const uint32_t i = 63u - (uint32_t)__builtin_clzll(todo);
            todo ^= (UINT64_C(1) << i);
            const uint8_t op = sf_op[i];
            const uint8_t um = wf_b2_soa_op_uses[op];
            if (__builtin_expect((um & 0x08u) == 0u, 1))
            {
                const uint32_t raw0 = sf_op0[i];
                const uint32_t raw1 = sf_op1[i];
                const uint32_t has0 = (uint32_t)(raw0 < ni);
                const uint32_t has1 = (uint32_t)((um >> 1) & 1u);
                const uint32_t v0 = has0 != 0u ? raw0 : ni;
                const uint32_t v1 = has1 != 0u ? raw1 : (ni + 1u);
                use_cnt[v0] += 1u;
                use_cnt[v1] += 1u;
                uint64_t add = ((uint64_t)has0 << (v0 & 63u)) | ((uint64_t)has1 << (v1 & 63u));
                if (__builtin_expect((um & 4u) != 0u, 0))
                {
                    const uint32_t v2 = sf_op2[i];
                    use_cnt[v2] += 1u;
                    add |= (UINT64_C(1) << (v2 & 63u));
                }
                todo |= (add & ~live & has_uses_m);
                live |= add;
            }
            else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
            {
                uint64_t add = 0u;
                if (op == WF_IR_OP_CALL_IND && sf_op0[i] < ni)
                {
                    use_cnt[sf_op0[i]] += 1u;
                    add |= (UINT64_C(1) << sf_op0[i]);
                }
                const uint32_t off = wf_ir_aux_lo(sf_imm[i]);
                const uint32_t cnt = wf_ir_aux_hi(sf_imm[i]);
                BUSTER_B2_NOVEC
                for (uint32_t a = 0u; a < cnt; a += 1u)
                {
                    const uint32_t v = fn->call_args[off + a];
                    use_cnt[v] += 1u;
                    add |= (UINT64_C(1) << v);
                }
                todo |= (add & ~live & has_uses_m);
                live |= add;
            }
        }
        out->live_bits[0] = live;
        out->live_inst_count = (uint32_t)__builtin_popcountll(live);
        out->live_in_bits = NULL;
        out->live_in_stride_u64 = 0u;
        ok = true;
    }
    else if (wf_b2_compute_rpo(&work->arena, fn, out->rpo_order, out->rpo_num, &out->rpo_count))
    {
        uint64_t b_gen_stk[64];
        uint64_t b_kill_stk[64];
        uint64_t* const restrict b_gen =
            nb <= 64u ? b_gen_stk : (uint64_t*)wf_b2_soa_alloc(&work->arena, (size_t)nb_nz * 8u);
        uint64_t* const restrict b_kill =
            nb <= 64u ? b_kill_stk : (uint64_t*)wf_b2_soa_alloc(&work->arena, (size_t)nb_nz * 8u);
        uint64_t* const restrict b_in =
            (uint64_t*)wf_b2_soa_zalloc(&work->arena, (size_t)(nb_nz + 1u) * sizeof(uint64_t));
        uint32_t* const phi_rpo = ctx->total_phi_count > 0u
                                      ? (uint32_t*)wf_b2_soa_alloc(&work->arena, (size_t)nb_nz * sizeof(uint32_t))
                                      : NULL;
        bool depth_ok = true;
        const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
        if (!is_acyc)
        {
            depth_ok = wf_b2_compute_exact_loop_depth(&work->arena, fn, out->rpo_order, out->rpo_num, out->rpo_count,
                                                      out->loop_depth, NULL);
        }
        if (depth_ok && b_gen != NULL && b_kill != NULL && b_in != NULL &&
            (ctx->total_phi_count == 0u || phi_rpo != NULL))
        {
            const uint32_t* const restrict rpo_order = out->rpo_order;
            const uint32_t* const restrict rpo_num = out->rpo_num;
            uint32_t* const restrict inst_bb = ctx->inst_bb;
            uint64_t reach_mask = 0u;
            BUSTER_B2_NOVEC
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                const uint64_t km =
                    (blk->inst_count == 64u ? UINT64_MAX : ((UINT64_C(1) << blk->inst_count) - UINT64_C(1)))
                    << blk->inst_off;
                b_kill[b] = km;
                b_gen[b] = 0u;
                if (rpo_num[b] != UINT32_MAX)
                {
                    reach_mask |= km;
                }
                BUSTER_B2_NOVEC
                for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                {
                    inst_bb[i] = b;
                }
            }
            if (phi_rpo != NULL)
            {
                uint32_t nphi = 0u;
                BUSTER_B2_NOVEC
                for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
                {
                    const uint32_t b = rpo_order[ri];
                    if (fn->blocks[b].phi_count > 0u)
                    {
                        phi_rpo[nphi] = b;
                        nphi += 1u;
                    }
                }
                ctx->phi_rpo_blocks = phi_rpo;
                ctx->phi_bb_count = nphi;
            }
            uint64_t live = root_m & reach_mask;
            uint64_t done_m = 0u;

            for (;;)
            {
                const uint64_t prev_live = live;
                BUSTER_B2_NOVEC
                for (uint32_t ri = out->rpo_count; ri > 0u; ri -= 1u)
                {
                    const uint32_t b = rpo_order[ri - 1u];
                    const WfOptBlock* const blk = &fn->blocks[b];
                    const uint64_t bmask = b_kill[b];
                    const uint64_t bmask_u = bmask & has_uses_m;
                    uint64_t gm = b_gen[b];
                    uint64_t todo = (live & ~done_m) & bmask_u;
                    while (todo != 0u)
                    {
                        const uint32_t i = 63u - (uint32_t)__builtin_clzll(todo);
                        const uint64_t ibit = UINT64_C(1) << i;
                        todo ^= ibit;
                        done_m |= ibit;
                        const uint8_t op = sf_op[i];
                        const uint8_t um = wf_b2_soa_op_uses[op];
                        if (__builtin_expect((um & 0x08u) == 0u, 1))
                        {
                            const uint32_t raw0 = sf_op0[i];
                            const uint32_t raw1 = sf_op1[i];
                            const uint32_t has0 = (uint32_t)(raw0 < ni);
                            const uint32_t has1 = (uint32_t)((um >> 1) & 1u);
                            const uint32_t v0 = has0 != 0u ? raw0 : ni;
                            const uint32_t v1 = has1 != 0u ? raw1 : (ni + 1u);
                            use_cnt[v0] += 1u;
                            use_cnt[v1] += 1u;
                            uint64_t bits = ((uint64_t)has0 << (v0 & 63u)) | ((uint64_t)has1 << (v1 & 63u));
                            if (__builtin_expect((um & 4u) != 0u, 0))
                            {
                                const uint32_t v2 = sf_op2[i];
                                use_cnt[v2] += 1u;
                                bits |= (UINT64_C(1) << (v2 & 63u));
                            }
                            live |= bits;
                            todo |= (bits & bmask_u & ~done_m);
                            gm |= (bits & ~bmask);
                        }
                        else if (op == WF_IR_OP_PHI2)
                        {
                            const uint32_t p0 = fn->preds[blk->pred_off + 0u];
                            const uint32_t p1 = fn->preds[blk->pred_off + 1u];
                            if (p0 < nb && rpo_num[p0] != UINT32_MAX && sf_op0[i] < ni)
                            {
                                const uint32_t v = sf_op0[i];
                                use_cnt[v] += 1u;
                                const uint64_t vb = UINT64_C(1) << v;
                                live |= vb;
                                todo |= (vb & bmask_u & ~done_m);
                                b_gen[p0] |= (vb & ~b_kill[p0]);
                            }
                            if (p1 < nb && rpo_num[p1] != UINT32_MAX && sf_op1[i] < ni)
                            {
                                const uint32_t v = sf_op1[i];
                                use_cnt[v] += 1u;
                                const uint64_t vb = UINT64_C(1) << v;
                                live |= vb;
                                todo |= (vb & bmask_u & ~done_m);
                                b_gen[p1] |= (vb & ~b_kill[p1]);
                            }
                        }
                        else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
                        {
                            uint64_t bits = 0u;
                            if (op == WF_IR_OP_CALL_IND && sf_op0[i] < ni)
                            {
                                const uint32_t v = sf_op0[i];
                                use_cnt[v] += 1u;
                                bits |= (UINT64_C(1) << v);
                            }
                            const uint32_t off = wf_ir_aux_lo(sf_imm[i]);
                            const uint32_t cnt = wf_ir_aux_hi(sf_imm[i]);
                            BUSTER_B2_NOVEC
                            for (uint32_t a = 0u; a < cnt; a += 1u)
                            {
                                const uint32_t v = fn->call_args[off + a];
                                use_cnt[v] += 1u;
                                bits |= (UINT64_C(1) << v);
                            }
                            live |= bits;
                            todo |= (bits & bmask_u & ~done_m);
                            gm |= (bits & ~bmask);
                        }
                        else if (op == WF_IR_OP_PHI)
                        {
                            const uint32_t off = wf_ir_aux_lo(sf_imm[i]);
                            const uint32_t cnt = wf_ir_aux_hi(sf_imm[i]);
                            BUSTER_B2_NOVEC
                            for (uint32_t a = 0u; a < cnt; a += 1u)
                            {
                                const uint32_t pr = fn->preds[blk->pred_off + a];
                                const uint32_t v = fn->phi_args[off + a];
                                if (pr < nb && rpo_num[pr] != UINT32_MAX && v < ni)
                                {
                                    use_cnt[v] += 1u;
                                    const uint64_t vb = UINT64_C(1) << v;
                                    live |= vb;
                                    todo |= (vb & bmask_u & ~done_m);
                                    b_gen[pr] |= (vb & ~b_kill[pr]);
                                }
                            }
                        }
                    }
                    b_gen[b] = gm;
                }
                if (is_acyc || live == prev_live)
                {
                    break;
                }
            }

            out->live_bits[0] = live;
            out->live_inst_count = (uint32_t)__builtin_popcountll(live);

            const bool has_succs = (fn->succ_count > 0u);
            const uint32_t* const restrict succs = fn->succs;
            const WfOptBlock* const restrict blocks = fn->blocks;
            const uint32_t rpo_cnt = out->rpo_count;
            uint64_t diff = 1u;
            while (diff != 0u)
            {
                diff = 0u;
                BUSTER_B2_NOVEC
                for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
                {
                    const uint32_t b = rpo_order[ri - 1u];
                    const WfOptBlock* const blk = &blocks[b];
                    const uint32_t sc = blk->succ_count;
                    const uint32_t so = blk->succ_off;
                    uint64_t bo = 0u;
                    if (has_succs)
                    {
                        const uint32_t s0 = sc >= 1u ? succs[so] : nb;
                        const uint32_t s1 = sc >= 2u ? succs[so + 1u] : nb;
                        bo = b_in[s0] | b_in[s1];
                        if (__builtin_expect(sc > 2u, 0))
                        {
                            BUSTER_B2_NOVEC
                            for (uint32_t s = 2u; s < sc; s += 1u)
                            {
                                bo |= b_in[succs[so + s]];
                            }
                        }
                    }
                    const uint64_t ni_m = b_gen[b] | (bo & ~b_kill[b]);
                    diff |= (ni_m ^ b_in[b]);
                    b_in[b] = ni_m;
                }
                if (is_acyc)
                {
                    break;
                }
            }
            out->live_in_bits = b_in;
            out->live_in_stride_u64 = 1u;
            ok = true;
        }
    }
    return ok;
}

// Outlined 512-bit ZMM strip-mined native bitset dataflow for >64 cross-BB functions (hot on big SQLite fns!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_live_zmm_strips(WfOptIrArena* arena, const WfOptFunc* fn,
                                                         const WfB2SoaCtx* ctx, WfOptB2FuncOut* out,
                                                         const uint32_t* restrict xbb_id, uint32_t* xbb_val,
                                                         uint32_t nx, const uint64_t* restrict up_pairs,
                                                         uint32_t up_cnt)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint32_t nstrips = (nx + 511u) >> 9;
    const uint32_t stride_u64 = nstrips * 8u;
    const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
    const bool has_succs = (fn->succ_count > 0u);

    uint64_t* const s_gen = (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb_nz * 64u, 64u);
    uint64_t* const s_kill = (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb_nz * 64u, 64u);
    // +1 sentinel block of zeros at s_in[nb * 8] for branchless s0/s1 ZMM OR!
    uint64_t* const s_in = (uint64_t*)wf_opt_ir_arena_zalloc(arena, (size_t)(nb_nz + 1u) * 64u, 64u);
    uint64_t* const final_bits =
        nstrips == 1u ? s_in : (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)nb_nz * (size_t)stride_u64 * 8u, 64u);

    if (s_gen != NULL && s_kill != NULL && s_in != NULL && final_bits != NULL)
    {
        for (uint32_t stp = 0u; stp < nstrips; stp += 1u)
        {
            const uint32_t xlo = stp << 9;
            const uint32_t xhi = (xlo + 512u) < nx ? (xlo + 512u) : nx;
            memset(s_gen, 0, (size_t)nb * 64u);
            memset(s_kill, 0, (size_t)nb * 64u);
            if (stp > 0u)
            {
                memset(s_in, 0, (size_t)nb * 64u);
            }

            BUSTER_B2_NOVEC
            for (uint32_t x = xlo; x < xhi; x += 1u)
            {
                const uint32_t local = x - xlo;
                const uint32_t dbb = ctx->inst_bb[xbb_val[x]];
                s_kill[(size_t)dbb * 8u + (local >> 6)] |= (UINT64_C(1) << (local & 63u));
            }
            BUSTER_B2_NOVEC
            for (uint32_t u = 0u; u < up_cnt; u += 1u)
            {
                const uint64_t pair = up_pairs[u];
                const uint32_t x = xbb_id[(uint32_t)pair];
                if (x >= xlo && x < xhi)
                {
                    const uint32_t local = x - xlo;
                    s_gen[(size_t)(uint32_t)(pair >> 32) * 8u + (local >> 6)] |= (UINT64_C(1) << (local & 63u));
                }
            }

            bool changed = true;
            while (changed)
            {
                __m512i vdiff = _mm512_setzero_si512();
                for (uint32_t ri = out->rpo_count; ri > 0u; ri -= 1u)
                {
                    const uint32_t b = out->rpo_order[ri - 1u];
                    const WfOptBlock* const blk = &fn->blocks[b];
                    const uint32_t sc = blk->succ_count;
                    const uint32_t so = blk->succ_off;
                    __m512i vout = _mm512_setzero_si512();
                    if (has_succs)
                    {
                        const uint32_t s0 = sc >= 1u ? fn->succs[so] : nb;
                        const uint32_t s1 = sc >= 2u ? fn->succs[so + 1u] : nb;
                        vout = _mm512_or_si512(_mm512_load_si512((const void*)(s_in + (size_t)s0 * 8u)),
                                               _mm512_load_si512((const void*)(s_in + (size_t)s1 * 8u)));
                        if (__builtin_expect(sc > 2u, 0))
                        {
                            BUSTER_B2_NOVEC
                            for (uint32_t s = 2u; s < sc; s += 1u)
                            {
                                const uint32_t succ = fn->succs[so + s];
                                vout =
                                    _mm512_or_si512(vout, _mm512_load_si512((const void*)(s_in + (size_t)succ * 8u)));
                            }
                        }
                    }
                    const __m512i vgen = _mm512_load_si512((const void*)(s_gen + (size_t)b * 8u));
                    const __m512i vkill = _mm512_load_si512((const void*)(s_kill + (size_t)b * 8u));
                    const __m512i vnew = _mm512_ternarylogic_epi64(vgen, vout, vkill, 0xF4);
                    const __m512i vold = _mm512_load_si512((const void*)(s_in + (size_t)b * 8u));
                    vdiff = _mm512_or_si512(vdiff, _mm512_xor_si512(vnew, vold));
                    _mm512_store_si512((void*)(s_in + (size_t)b * 8u), vnew);
                }
                changed = !is_acyc && (_mm512_test_epi64_mask(vdiff, vdiff) != 0u);
            }

            if (nstrips > 1u)
            {
                const size_t strip_off = (size_t)stp * 8u;
                BUSTER_B2_NOVEC
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    _mm512_store_si512((void*)(final_bits + (size_t)b * (size_t)stride_u64 + strip_off),
                                       _mm512_load_si512((const void*)(s_in + (size_t)b * 8u)));
                }
            }
        }
        out->live_in_use_bitset = true;
        out->live_in_xbb_val = xbb_val;
        out->live_in_xbb_count = nx;
        out->live_in_bits = final_bits;
        out->live_in_stride_u64 = stride_u64;
        ok = true;
    }
    return ok;
}

// Upfront reachable CALL* operand marker (branchless (v-b0)>=bc -> ZERO random inst_bb[v] loads!).
static BUSTER_B2_NOINLINE void wf_b2_soa_dce_mark_calls(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                        const WfB2SoaCtx* ctx, uint64_t* restrict live_bits,
                                                        WfB2SoaXbbAcc* xacc)
{
    const uint32_t ni = sf->inst_count;
    const uint32_t pwords = sf->inst_pad >> 6;
    const uint64_t* const restrict call_bits = ctx->call_bits;
    const uint32_t* const restrict inst_bb = ctx->inst_bb;
    const WfOptBlock* const restrict blocks = fn->blocks;
    const uint8_t* const restrict sf_op = sf->op;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    const uint32_t* const restrict call_args = fn->call_args;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    uint64_t* const restrict up_pairs = xacc != NULL ? xacc->up_pairs : NULL;
    uint32_t up_cnt = xacc != NULL ? xacc->up_cnt : 0u;

    for (uint32_t w = 0u; w < pwords; w += 1u)
    {
        uint64_t cm = call_bits[w] & live_bits[w];
        BUSTER_B2_NOVEC
        while (cm != 0u)
        {
            const uint32_t bit = (uint32_t)__builtin_ctzll(cm);
            cm &= cm - 1u;
            const uint32_t i = (w << 6) + bit;
            const uint32_t b = inst_bb[i];
            const uint32_t b0 = blocks[b].inst_off;
            const uint32_t bc = blocks[b].inst_count;
            const uint64_t b_hi = (uint64_t)b << 32;
            if (__builtin_expect(sf_op[i] == WF_IR_OP_CALL_IND && sf_op0[i] < ni, 0))
            {
                const uint32_t v = sf_op0[i];
                use_cnt[v] += 1u;
                live_bits[v >> 6] |= (UINT64_C(1) << (v & 63u));
                if (up_pairs != NULL)
                {
                    up_pairs[up_cnt] = b_hi | (uint64_t)v;
                    up_cnt += (uint32_t)((v - b0) >= bc);
                }
            }
            const uint32_t off = wf_ir_aux_lo(sf_imm[i]);
            const uint32_t cnt = wf_ir_aux_hi(sf_imm[i]);
            const uint32_t* const restrict args = call_args + off;
            if (__builtin_expect(up_pairs != NULL, 1))
            {
                BUSTER_B2_NOVEC
                for (uint32_t a = 0u; a < cnt; a += 1u)
                {
                    const uint32_t v = args[a];
                    use_cnt[v] += 1u;
                    live_bits[v >> 6] |= (UINT64_C(1) << (v & 63u));
                    up_pairs[up_cnt] = b_hi | (uint64_t)v;
                    up_cnt += (uint32_t)((v - b0) >= bc);
                }
            }
            else
            {
                BUSTER_B2_NOVEC
                for (uint32_t a = 0u; a < cnt; a += 1u)
                {
                    const uint32_t v = args[a];
                    use_cnt[v] += 1u;
                    live_bits[v >> 6] |= (UINT64_C(1) << (v & 63u));
                }
            }
        }
    }
    if (xacc != NULL)
    {
        xacc->up_cnt = up_cnt;
    }
}

// Outlined PHI block DCE handler (23% of blocks; returns updated wl_top so caller keeps wl_top in reg!).
static BUSTER_B2_NOINLINE uint32_t wf_b2_soa_dce_block_phis(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                            const WfOptBlock* blk, uint64_t* restrict live_bits,
                                                            uint32_t* restrict use_cnt, const uint32_t* restrict inst_bb,
                                                            const uint32_t* restrict rpo_num, WfB2SoaXbbAcc* xacc,
                                                            uint32_t* restrict wl, uint32_t wl_top, uint32_t rbi,
                                                            bool is_acyc)
{
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t b0 = blk->inst_off;
    const uint32_t b_body0 = b0 + blk->phi_count;
    for (uint32_t i = b_body0; i > b0;)
    {
        i -= 1u;
        if (((live_bits[i >> 6] >> (i & 63u)) & UINT64_C(1)) == 0u)
        {
            continue;
        }
        if (__builtin_expect(sf->op[i] == WF_IR_OP_PHI2, 1))
        {
            const uint32_t p0 = fn->preds[blk->pred_off + 0u];
            const uint32_t p1 = fn->preds[blk->pred_off + 1u];
            if (p0 < nb && rpo_num[p0] != UINT32_MAX && sf->op0[i] < ni)
            {
                const uint32_t v = sf->op0[i];
                use_cnt[v] += 1u;
                const uint64_t bit = UINT64_C(1) << (v & 63u);
                if ((live_bits[v >> 6] & bit) == 0u)
                {
                    live_bits[v >> 6] |= bit;
                    if (!is_acyc && rpo_num[inst_bb[v]] >= rbi)
                    {
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
                if (inst_bb[v] != p0)
                {
                    wf_b2_soa_add_xbb(xacc, p0, v);
                }
            }
            if (p1 < nb && rpo_num[p1] != UINT32_MAX && sf->op1[i] < ni)
            {
                const uint32_t v = sf->op1[i];
                use_cnt[v] += 1u;
                const uint64_t bit = UINT64_C(1) << (v & 63u);
                if ((live_bits[v >> 6] & bit) == 0u)
                {
                    live_bits[v >> 6] |= bit;
                    if (!is_acyc && rpo_num[inst_bb[v]] >= rbi)
                    {
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
                if (inst_bb[v] != p1)
                {
                    wf_b2_soa_add_xbb(xacc, p1, v);
                }
            }
        }
        else
        {
            const uint32_t off = wf_ir_aux_lo(sf->imm_u64[i]);
            const uint32_t cnt = wf_ir_aux_hi(sf->imm_u64[i]);
            for (uint32_t a = 0u; a < cnt; a += 1u)
            {
                const uint32_t pr = fn->preds[blk->pred_off + a];
                const uint32_t v = fn->phi_args[off + a];
                if (pr < nb && rpo_num[pr] != UINT32_MAX && v < ni)
                {
                    use_cnt[v] += 1u;
                    const uint64_t bit = UINT64_C(1) << (v & 63u);
                    if ((live_bits[v >> 6] & bit) == 0u)
                    {
                        live_bits[v >> 6] |= bit;
                        if (!is_acyc && rpo_num[inst_bb[v]] >= rbi)
                        {
                            wl[wl_top] = v;
                            wl_top += 1u;
                        }
                    }
                    if (inst_bb[v] != pr)
                    {
                        wf_b2_soa_add_xbb(xacc, pr, v);
                    }
                }
            }
        }
    }
    return wl_top;
}

// Cold cyclic back-edge PHI worklist drain (ZERO calls on acyclic functions!).
static BUSTER_B2_COLD void wf_b2_soa_dce_drain_wl(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                  uint64_t* restrict live_bits, uint32_t* restrict use_cnt,
                                                  const uint32_t* restrict inst_bb, const uint32_t* restrict rpo_num,
                                                  WfB2SoaXbbAcc* xacc, uint32_t* restrict wl, uint32_t wl_top)
{
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    while (wl_top > 0u)
    {
        wl_top -= 1u;
        const uint32_t i = wl[wl_top];
        const uint32_t b = inst_bb[i];
        const uint8_t op = sf->op[i];
        const uint8_t um = wf_b2_soa_op_uses[op];
        if (__builtin_expect((um & 0x08u) == 0u, 1))
        {
            if ((um & 1u) != 0u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op0[i], ni);
            }
            if ((um & 2u) != 0u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op1[i], ni);
            }
            if ((um & 4u) != 0u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op2[i], ni);
            }
        }
        else if (op == WF_IR_OP_PHI2)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t p0 = fn->preds[blk->pred_off + 0u];
            const uint32_t p1 = fn->preds[blk->pred_off + 1u];
            if (p0 < nb && rpo_num[p0] != UINT32_MAX)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, p0, sf->op0[i], ni);
            }
            if (p1 < nb && rpo_num[p1] != UINT32_MAX)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, p1, sf->op1[i], ni);
            }
        }
        else if (op == WF_IR_OP_PHI)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t off = wf_ir_aux_lo(sf->imm_u64[i]);
            const uint32_t cnt = wf_ir_aux_hi(sf->imm_u64[i]);
            for (uint32_t a = 0u; a < cnt; a += 1u)
            {
                const uint32_t pr = fn->preds[blk->pred_off + a];
                if (pr < nb && rpo_num[pr] != UINT32_MAX)
                {
                    wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, pr, fn->phi_args[off + a], ni);
                }
            }
        }
        else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_CALL_HELPER)
        {
            if (op == WF_IR_OP_CALL_IND)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op0[i], ni);
            }
            const uint32_t off = wf_ir_aux_lo(sf->imm_u64[i]);
            const uint32_t cnt = wf_ir_aux_hi(sf->imm_u64[i]);
            for (uint32_t a = 0u; a < cnt; a += 1u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, fn->call_args[off + a], ni);
            }
        }
    }
}

// Fused Reverse-RPO DCE + Flat 64b Branchless Cross-BB Capture (no ni in inner loop!).
static BUSTER_B2_NOINLINE uint32_t wf_b2_soa_dce_multi(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                       const WfOptB2FuncOut* out, WfB2SoaCtx* ctx, WfB2SoaXbbAcc* xacc,
                                                       uint32_t* restrict wl, uint32_t* restrict phi_rpo_buf,
                                                       bool is_acyc)
{
    const uint32_t nb = fn->block_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t pwords = np >> 6;
    const uint32_t rpo_cnt = out->rpo_count;
    const bool has_u2 = ctx->has_any_u2;

    uint64_t* const restrict live_bits = out->live_bits;
    if (ctx->has_any_call)
    {
        wf_b2_soa_dce_mark_calls(sf, fn, ctx, live_bits, xacc);
    }

    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint32_t* const restrict sf_op2 = sf->op2;
    const uint64_t* const restrict u0_bits = ctx->u0_bits;
    const uint64_t* const restrict u1_bits = ctx->u1_bits;
    const uint64_t* const restrict u2_bits = ctx->u2_bits;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    uint64_t* const restrict up_pairs = xacc->up_pairs;
    uint32_t up_cnt = xacc->up_cnt;
    const uint32_t sent_base = np + 64u;
    uint32_t wl_top = 0u;
    uint32_t phi_pos = nb;

    for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
    {
        const uint32_t b = rpo_order[ri - 1u];
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t b0 = blk->inst_off;
        const uint32_t bc = blk->inst_count;
        const uint32_t pcnt = blk->phi_count;
        const uint32_t b_body0 = b0 + pcnt;
        const uint32_t b1 = b0 + bc;
        const uint64_t b_hi = (uint64_t)b << 32;

        if (__builtin_expect(b_body0 < b1, 1))
        {
            const uint32_t w_lo = b_body0 >> 6;
            const uint32_t w_hi = (b1 - 1u) >> 6;
            for (uint32_t w = w_hi;; w -= 1u)
            {
                const uint32_t lo_bit = (w == w_lo) ? (b_body0 & 63u) : 0u;
                const uint32_t hi_bit = (w == w_hi) ? ((b1 - 1u) & 63u) : 63u;
                uint64_t mask = (UINT64_MAX >> (63u - hi_bit)) & (UINT64_MAX << lo_bit);
                mask &= u0_bits[w];
                const uint64_t u1w = u1_bits[w];
                const uint64_t u2w = has_u2 ? u2_bits[w] : UINT64_C(0);
                uint64_t lw = live_bits[w];
                uint64_t todo = lw & mask;
                while (todo != 0u)
                {
                    const uint32_t bit = 63u - (uint32_t)__builtin_clzll(todo);
                    const uint32_t i = (w << 6) + bit;
                    mask &= (UINT64_C(1) << bit) - UINT64_C(1);
                    const uint32_t sent = sent_base + ((i & 7u) << 6);
                    const uint32_t raw0 = sf_op0[i];
                    const uint32_t raw1 = sf_op1[i];
                    const uint32_t h0 = (uint32_t)((int32_t)raw0 >= 0);
                    const uint32_t h1 = (uint32_t)((u1w >> bit) & UINT64_C(1));
                    const uint32_t v0 = h0 != 0u ? raw0 : sent;
                    const uint32_t v1 = h1 != 0u ? raw1 : (sent + 64u);
                    use_cnt[v0] += 1u;
                    use_cnt[v1] += 1u;
                    const uint32_t w0 = v0 >> 6;
                    const uint32_t w1 = v1 >> 6;
                    const uint64_t b0m = UINT64_C(1) << (v0 & 63u);
                    const uint64_t b1m = UINT64_C(1) << (v1 & 63u);
                    live_bits[w0] |= b0m;
                    live_bits[w1] |= b1m;
                    lw |= (w0 == w ? b0m : UINT64_C(0)) | (w1 == w ? b1m : UINT64_C(0));
                    up_pairs[up_cnt] = b_hi | (uint64_t)raw0;
                    up_cnt += h0 & (uint32_t)((raw0 - b0) >= bc);
                    up_pairs[up_cnt] = b_hi | (uint64_t)raw1;
                    up_cnt += h1 & (uint32_t)((raw1 - b0) >= bc);
                    if (__builtin_expect(((u2w >> bit) & UINT64_C(1)) != 0u, 0))
                    {
                        const uint32_t v2 = sf_op2[i];
                        use_cnt[v2] += 1u;
                        const uint32_t w2 = v2 >> 6;
                        const uint64_t b2m = UINT64_C(1) << (v2 & 63u);
                        live_bits[w2] |= b2m;
                        lw |= (w2 == w ? b2m : UINT64_C(0));
                        if ((int32_t)v2 >= 0 && (v2 - b0) >= bc)
                        {
                            up_pairs[up_cnt] = b_hi | (uint64_t)v2;
                            up_cnt += 1u;
                        }
                    }
                    todo = lw & mask;
                }
                if (w == w_lo)
                {
                    break;
                }
            }
        }

        if (__builtin_expect(pcnt > 0u, 0))
        {
            if (phi_rpo_buf != NULL)
            {
                phi_pos -= 1u;
                phi_rpo_buf[phi_pos] = b;
            }
            xacc->up_cnt = up_cnt;
            wl_top = wf_b2_soa_dce_block_phis(sf, fn, blk, live_bits, use_cnt, ctx->inst_bb, out->rpo_num, xacc, wl,
                                              wl_top, ri - 1u, is_acyc);
            up_cnt = xacc->up_cnt;
        }
    }

    xacc->up_cnt = up_cnt;
    if (phi_rpo_buf != NULL)
    {
        ctx->phi_rpo_blocks = phi_rpo_buf + phi_pos;
        ctx->phi_bb_count = nb - phi_pos;
    }
    if (__builtin_expect(wl_top > 0u, 0))
    {
        wf_b2_soa_dce_drain_wl(sf, fn, live_bits, use_cnt, ctx->inst_bb, out->rpo_num, xacc, wl, wl_top);
    }

    uint32_t live_cnt = 0u;
    BUSTER_B2_NOVEC
    for (uint32_t w = 0u; w < pwords; w += 1u)
    {
        live_cnt += (uint32_t)__builtin_popcountll(live_bits[w]);
    }
    return live_cnt;
}

// Outlined single-BB (>64 insts) DCE via word-by-word lzcnt (zero sf_op/CALL in hot loop!).
static BUSTER_B2_NOINLINE uint32_t wf_b2_soa_dce_single_bb(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                           const WfOptB2FuncOut* out, const WfB2SoaCtx* ctx)
{
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t pwords = np >> 6;
    const bool has_u2 = ctx->has_any_u2;
    uint64_t* const restrict live_bits = out->live_bits;
    if (ctx->has_any_call)
    {
        wf_b2_soa_dce_mark_calls(sf, fn, ctx, live_bits, NULL);
    }
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint32_t* const restrict sf_op2 = sf->op2;
    const uint64_t* const restrict u0_bits = ctx->u0_bits;
    const uint64_t* const restrict u1_bits = ctx->u1_bits;
    const uint64_t* const restrict u2_bits = ctx->u2_bits;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t sent_base = np + 64u;
    const uint32_t w_hi = (ni - 1u) >> 6;

    for (uint32_t w = w_hi;; w -= 1u)
    {
        const uint32_t hi_bit = (w == w_hi) ? ((ni - 1u) & 63u) : 63u;
        uint64_t mask = (UINT64_MAX >> (63u - hi_bit)) & u0_bits[w];
        const uint64_t u1w = u1_bits[w];
        const uint64_t u2w = has_u2 ? u2_bits[w] : UINT64_C(0);
        uint64_t lw = live_bits[w];
        uint64_t todo = lw & mask;
        while (todo != 0u)
        {
            const uint32_t bit = 63u - (uint32_t)__builtin_clzll(todo);
            const uint32_t i = (w << 6) + bit;
            mask &= (UINT64_C(1) << bit) - UINT64_C(1);
            const uint32_t sent = sent_base + ((i & 7u) << 6);
            const uint32_t raw0 = sf_op0[i];
            const uint32_t raw1 = sf_op1[i];
            const uint32_t v0 = raw0 < ni ? raw0 : sent;
            const uint32_t v1 = ((u1w >> bit) & UINT64_C(1)) != 0u ? raw1 : (sent + 64u);
            use_cnt[v0] += 1u;
            use_cnt[v1] += 1u;
            const uint32_t w0 = v0 >> 6;
            const uint32_t w1 = v1 >> 6;
            const uint64_t b0m = UINT64_C(1) << (v0 & 63u);
            const uint64_t b1m = UINT64_C(1) << (v1 & 63u);
            live_bits[w0] |= b0m;
            live_bits[w1] |= b1m;
            lw |= (w0 == w ? b0m : UINT64_C(0)) | (w1 == w ? b1m : UINT64_C(0));
            if (__builtin_expect(((u2w >> bit) & UINT64_C(1)) != 0u, 0))
            {
                const uint32_t v2 = sf_op2[i];
                use_cnt[v2] += 1u;
                const uint32_t w2 = v2 >> 6;
                const uint64_t b2m = UINT64_C(1) << (v2 & 63u);
                live_bits[w2] |= b2m;
                lw |= (w2 == w ? b2m : UINT64_C(0));
            }
            todo = lw & mask;
        }
        if (w == 0u)
        {
            break;
        }
    }
    uint32_t live_cnt = 0u;
    BUSTER_B2_NOVEC
    for (uint32_t w = 0u; w < pwords; w += 1u)
    {
        live_cnt += (uint32_t)__builtin_popcountll(live_bits[w]);
    }
    return live_cnt;
}

static inline size_t wf_b2_soa_align64(size_t n)
{
    return (n + 63u) & ~(size_t)63u;
}

// Single-pass xbb_id assignment + 64-bit native dataflow (falls back to ZMM strips ONLY if nx > 64!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_live_dataflow(WfOptIrArena* arena, const WfOptFunc* fn, const WfB2SoaCtx* ctx,
                                                       WfOptB2FuncOut* out, const WfB2SoaXbbAcc* xacc, uint32_t ni,
                                                       uint32_t np, bool is_acyc)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const size_t sz_x1 = wf_b2_soa_align64((size_t)(np + 1u) * sizeof(uint32_t));
    const size_t sz_row = wf_b2_soa_align64((size_t)(nb_nz + 1u) * 8u);
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(arena, sz_x1 * 2u + sz_row * 3u);
    if (slab != NULL)
    {
        uint32_t* const restrict xbb_id = (uint32_t*)(slab + 0u);
        uint32_t* const restrict xbb_val = (uint32_t*)(slab + sz_x1);
        uint64_t* const restrict b_gen = (uint64_t*)(slab + sz_x1 * 2u);
        uint64_t* const restrict b_kill = (uint64_t*)(slab + sz_x1 * 2u + sz_row);
        uint64_t* const restrict b_in = (uint64_t*)(slab + sz_x1 * 2u + sz_row * 2u);
        memset(xbb_id, 0xFF, (size_t)ni * sizeof(uint32_t));
        memset(b_gen, 0, sz_row * 3u);

        const uint32_t* const restrict inst_bb = ctx->inst_bb;
        const uint64_t* const restrict up_pairs = xacc->up_pairs;
        const uint32_t up_cnt = xacc->up_cnt;
        uint32_t nx = 0u;
        BUSTER_B2_NOVEC
        for (uint32_t u = 0u; u < up_cnt; u += 1u)
        {
            const uint64_t pair = up_pairs[u];
            const uint32_t v = (uint32_t)pair;
            const uint32_t b = (uint32_t)(pair >> 32);
            uint32_t xid = xbb_id[v];
            if (xid == UINT32_MAX)
            {
                xid = nx;
                xbb_id[v] = xid;
                xbb_val[xid] = v;
                nx += 1u;
                if (__builtin_expect(xid < 64u, 1))
                {
                    b_kill[inst_bb[v]] |= (UINT64_C(1) << xid);
                }
            }
            if (__builtin_expect(xid < 64u, 1))
            {
                b_gen[b] |= (UINT64_C(1) << xid);
            }
        }

        if (__builtin_expect(nx <= 64u, 1))
        {
            const uint32_t* const restrict rpo_order = out->rpo_order;
            const uint32_t rpo_cnt = out->rpo_count;
            const uint32_t* const restrict succs = fn->succs;
            const WfOptBlock* const restrict blocks = fn->blocks;
            const bool has_succs = (fn->succ_count > 0u);
            uint64_t diff = 1u;
            while (diff != 0u)
            {
                diff = 0u;
                BUSTER_B2_NOVEC
                for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
                {
                    const uint32_t b = rpo_order[ri - 1u];
                    const WfOptBlock* const blk = &blocks[b];
                    const uint32_t sc = blk->succ_count;
                    const uint32_t so = blk->succ_off;
                    uint64_t bo = 0u;
                    if (has_succs)
                    {
                        const uint32_t s0 = sc >= 1u ? succs[so] : nb;
                        const uint32_t s1 = sc >= 2u ? succs[so + 1u] : nb;
                        bo = b_in[s0] | b_in[s1];
                        if (__builtin_expect(sc > 2u, 0))
                        {
                            BUSTER_B2_NOVEC
                            for (uint32_t s = 2u; s < sc; s += 1u)
                            {
                                bo |= b_in[succs[so + s]];
                            }
                        }
                    }
                    const uint64_t ni_m = b_gen[b] | (bo & ~b_kill[b]);
                    diff |= (ni_m ^ b_in[b]);
                    b_in[b] = ni_m;
                }
                if (is_acyc)
                {
                    break;
                }
            }
            out->live_in_xbb_val = xbb_val;
            out->live_in_xbb_count = nx;
            out->live_in_bits = b_in;
            out->live_in_stride_u64 = 1u;
            ok = true;
        }
        else
        {
            ok = wf_b2_soa_live_zmm_strips(arena, fn, ctx, out, xbb_id, xbb_val, nx, up_pairs, up_cnt);
        }
    }
    return ok;
}

static BUSTER_B2_NOINLINE bool wf_b2_soa_live_dce(WfOptB2Work* work, const WfOptSoAFunc* sf, uint32_t fi,
                                                  WfOptB2FuncOut* out, WfB2SoaCtx* ctx)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t nwords = (ni + 63u) >> 6;
    const uint32_t pwords = np >> 6;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;

    memset(out, 0, sizeof(*out));
    memset(ctx, 0, sizeof(*ctx));
    out->func_idx = fi;
    out->block_count = nb;
    out->inst_count = ni;
    out->live_words = nwords;
    out->live_in_use_bitset = true;

    // Single bulk arena slab (replaces 14 separate alloc/zalloc calls -> shrinks live_dce L1I & cuts call overhead!).
    const size_t sz_live = wf_b2_soa_align64((size_t)(pwords + 16u) * sizeof(uint64_t));
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_ibb = wf_b2_soa_align64((size_t)(np + 16u) * sizeof(uint32_t));
    const size_t sz_use = wf_b2_soa_align64((size_t)(np + 640u) * sizeof(uint32_t));
    const size_t sz_pw = wf_b2_soa_align64((size_t)(pwords + 2u) * sizeof(uint64_t));
    const size_t n_pw = ni > 64u ? 8u : 4u;
    const size_t total_slab = sz_live + sz_nb4 * 3u + sz_ibb + sz_use + sz_pw * n_pw;
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(&work->arena, total_slab);

    if (slab != NULL)
    {
        size_t off = 0u;
        out->live_bits = (uint64_t*)(slab + off);
        off += sz_live;
        out->rpo_order = (uint32_t*)(slab + off);
        off += sz_nb4;
        out->rpo_num = (uint32_t*)(slab + off);
        off += sz_nb4;
        out->loop_depth = (uint32_t*)(slab + off);
        off += sz_nb4;
        ctx->inst_bb = (uint32_t*)(slab + off);
        off += sz_ibb;
        ctx->use_cnt = (uint32_t*)(slab + off);
        off += sz_use;
        ctx->root_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        ctx->bar_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        ctx->phi_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        ctx->alloca_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        if (ni > 64u)
        {
            ctx->u0_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->u1_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->u2_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->call_bits = (uint64_t*)(slab + off);
        }
        memset(out->loop_depth, 0, (size_t)nb_nz * sizeof(uint32_t));
        memset(ctx->use_cnt, 0, (size_t)(ni + 1u) * sizeof(uint32_t));
        // Zero live_bits[pwords..pwords+15] sentinels only (0..pwords-1 written unconditionally below!).
        memset(out->live_bits + pwords, 0, 16u * sizeof(uint64_t));
        // 1. 64-wide AVX-512 vpermi2b classification: roots, barriers, phis, allocas, u0/u1/u2, calls in ONE pass!
        const __m512i v_lut0 = _mm512_load_si512((const void*)(wf_b2_soa_op_props + 0));
        const __m512i v_lut1 = _mm512_load_si512((const void*)(wf_b2_soa_op_props + 64));
        const __m512i v_m_root = _mm512_set1_epi8((char)BUSTER_SOA_P_ROOT);
        const __m512i v_m_vroot = _mm512_set1_epi8((char)BUSTER_SOA_P_VROOT);
        const __m512i v_m_mbar = _mm512_set1_epi8((char)BUSTER_SOA_P_MBAR);
        const __m512i v_m_phi = _mm512_set1_epi8((char)BUSTER_SOA_P_PHI);
        const __m512i v_m_alloca = _mm512_set1_epi8((char)BUSTER_SOA_P_ALLOCA);
        const __m512i v_m_u0 = _mm512_set1_epi8((char)BUSTER_SOA_P_U0);
        const __m512i v_m_u1 = _mm512_set1_epi8((char)BUSTER_SOA_P_U1);
        const __m512i v_m_u2 = _mm512_set1_epi8((char)BUSTER_SOA_P_U2);
        const __m512i v_call_lo = _mm512_set1_epi8((char)WF_IR_OP_CALL);
        const __m512i v_two8 = _mm512_set1_epi8(2);
        const __m512i v_m_vol16 = _mm512_set1_epi16((short)BUSTER_WF_IR_F_VOLATILE);
        const __m512i v_none32 = _mm512_set1_epi32((int)BUSTER_WF_IR_VAL_NONE);

        uint64_t any_alloca_m = 0u;
        uint64_t any_u2_m = 0u;
        uint64_t any_call_m = 0u;
        uint64_t has_uses_w0 = 0u;
        uint32_t total_phi_cnt = 0u;
        for (uint32_t w = 0u; w < pwords; w += 1u)
        {
            const uint32_t base = w << 6;
            const __m512i vop = _mm512_load_si512((const void*)(sf->op + base));
            const __m512i vp = _mm512_permutex2var_epi8(v_lut0, vop, v_lut1);
            uint64_t rm = (uint64_t)_mm512_test_epi8_mask(vp, v_m_root);
            const uint64_t vm = (uint64_t)_mm512_test_epi8_mask(vp, v_m_vroot);
            const uint64_t bm = (uint64_t)_mm512_test_epi8_mask(vp, v_m_mbar);
            const uint64_t pm = (uint64_t)_mm512_test_epi8_mask(vp, v_m_phi);
            const uint64_t am = (uint64_t)_mm512_test_epi8_mask(vp, v_m_alloca);
            const uint64_t u0m = (uint64_t)_mm512_test_epi8_mask(vp, v_m_u0);
            const uint64_t call_m = (uint64_t)_mm512_cmple_epu8_mask(_mm512_sub_epi8(vop, v_call_lo), v_two8);

            uint64_t vol_m = 0u;
            if (vm != 0u)
            {
                const uint32_t v0 =
                    (uint32_t)_mm512_test_epi16_mask(_mm512_load_si512((const void*)(sf->flags + base)), v_m_vol16);
                const uint32_t v1 = (uint32_t)_mm512_test_epi16_mask(
                    _mm512_load_si512((const void*)(sf->flags + base + 32u)), v_m_vol16);
                vol_m = ((uint64_t)v0 | ((uint64_t)v1 << 32)) & vm;
                rm |= vol_m;
            }
            if (am != 0u)
            {
                any_alloca_m |= am;
                uint64_t dyn_m = 0u;
                BUSTER_B2_NOUNROLL
                for (uint32_t q = 0u; q < 4u; q += 1u)
                {
                    if (((am >> (q * 16u)) & 0xFFFFu) != 0u)
                    {
                        const __m512i o0 = _mm512_load_si512((const void*)(sf->op0 + base + q * 16u));
                        dyn_m |= ((uint64_t)_mm512_cmpneq_epi32_mask(o0, v_none32) << (q * 16u));
                    }
                }
                rm |= (am & dyn_m);
            }
            if (base + 64u > ni)
            {
                const uint32_t rem = ni > base ? (ni - base) : 0u;
                const uint64_t valid = rem == 0u ? 0u : (rem >= 64u ? UINT64_MAX : ((UINT64_C(1) << rem) - 1u));
                rm &= valid;
            }
            ctx->root_bits[w] = rm;
            out->live_bits[w] = rm;
            ctx->bar_bits[w] = bm | vol_m;
            ctx->phi_bits[w] = pm;
            ctx->alloca_bits[w] = am;
            total_phi_cnt += (uint32_t)__builtin_popcountll(pm);
            if (ni > 64u)
            {
                ctx->u0_bits[w] = u0m;
                ctx->u1_bits[w] = (uint64_t)_mm512_test_epi8_mask(vp, v_m_u1);
                const uint64_t u2m = (uint64_t)_mm512_test_epi8_mask(vp, v_m_u2);
                ctx->u2_bits[w] = u2m;
                ctx->call_bits[w] = call_m;
                any_u2_m |= u2m;
                any_call_m |= call_m;
            }
            else
            {
                has_uses_w0 = u0m | call_m | pm;
            }
        }
        ctx->has_any_alloca = (any_alloca_m != 0u);
        ctx->has_any_u2 = (any_u2_m != 0u);
        ctx->has_any_call = (any_call_m != 0u);
        ctx->total_phi_count = total_phi_cnt;
        if (ni > 64u)
        {
            ctx->u0_bits[pwords] = 0u;
            ctx->u1_bits[pwords] = 0u;
            ctx->u2_bits[pwords] = 0u;
            ctx->call_bits[pwords] = 0u;
            out->live_bits[pwords] = 0u;
        }

        if (ni == 0u || nb == 0u)
        {
            out->rpo_count = nb > 0u ? 1u : 0u;
            if (nb > 0u)
            {
                out->rpo_order[0] = 0u;
                out->rpo_num[0] = 0u;
            }
            out->live_in_stride_u64 = 0u;
            ok = true;
        }
        else if (ni <= 64u)
        {
            ok = wf_b2_soa_live_le64(work, sf, fn, out, ctx, ctx->root_bits[0], has_uses_w0);
        }
        else if (nb == 1u)
        {
            out->rpo_order[0] = 0u;
            out->rpo_num[0] = 0u;
            out->rpo_count = 1u;
            memset(ctx->inst_bb, 0, (size_t)ni * sizeof(uint32_t));
            out->live_inst_count = wf_b2_soa_dce_single_bb(sf, fn, out, ctx);
            out->live_in_stride_u64 = 0u;
            ok = true;
        }
        else if (wf_b2_compute_rpo(&work->arena, fn, out->rpo_order, out->rpo_num, &out->rpo_count))
        {
            for (uint32_t b = 0u; b < nb; b += 1u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                const uint32_t bc = blk->inst_count;
                const __m512i vbb = _mm512_set1_epi32((int)b);
                if (__builtin_expect(bc <= 16u, 1))
                {
                    const __mmask16 m16 = (__mmask16)((UINT32_C(1) << bc) - UINT32_C(1));
                    _mm512_mask_storeu_epi32((void*)(ctx->inst_bb + blk->inst_off), m16, vbb);
                }
                else
                {
                    uint32_t k = 0u;
                    BUSTER_B2_NOUNROLL
                    while (k + 16u <= bc)
                    {
                        _mm512_storeu_si512((void*)(ctx->inst_bb + blk->inst_off + k), vbb);
                        k += 16u;
                    }
                    if (k < bc)
                    {
                        const __mmask16 m16 = (__mmask16)((UINT32_C(1) << (bc - k)) - UINT32_C(1));
                        _mm512_mask_storeu_epi32((void*)(ctx->inst_bb + blk->inst_off + k), m16, vbb);
                    }
                }
            }
            if (__builtin_expect(out->rpo_count < nb, 0))
            {
                BUSTER_B2_NOVEC
                for (uint32_t b = 0u; b < nb; b += 1u)
                {
                    if (out->rpo_num[b] == UINT32_MAX)
                    {
                        const WfOptBlock* const blk = &fn->blocks[b];
                        BUSTER_B2_NOVEC
                        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->inst_count; i += 1u)
                        {
                            out->live_bits[i >> 6] &= ~(UINT64_C(1) << (i & 63u));
                        }
                    }
                }
            }
            ctx->inst_bb[ni] = UINT32_MAX;

            bool depth_ok = true;
            const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
            if (!is_acyc)
            {
                depth_ok = wf_b2_compute_exact_loop_depth(&work->arena, fn, out->rpo_order, out->rpo_num,
                                                          out->rpo_count, out->loop_depth, NULL);
            }

            // 2. Fused Branchless Reverse-RPO DCE + Flat 64b Cross-BB Capture (NO second xbb pass!).
            WfB2SoaXbbAcc xacc;
            memset(&xacc, 0, sizeof(xacc));
            xacc.up_cap = ni * 3u + fn->phi_arg_count + fn->call_arg_count + 64u;
            const size_t sz_up = wf_b2_soa_align64((size_t)xacc.up_cap * sizeof(uint64_t));
            const size_t sz_wl = is_acyc ? 0u : wf_b2_soa_align64((size_t)(np + 16u) * sizeof(uint32_t));
            const size_t sz_pbb = total_phi_cnt > 0u ? sz_nb4 : 0u;
            uint8_t* const xslab = (uint8_t*)wf_b2_soa_alloc(&work->arena, sz_up + sz_wl + sz_pbb);

            if (depth_ok && xslab != NULL)
            {
                xacc.up_pairs = (uint64_t*)(xslab + 0u);
                uint32_t* const wl = is_acyc ? NULL : (uint32_t*)(xslab + sz_up);
                uint32_t* const phi_rpo_buf = total_phi_cnt > 0u ? (uint32_t*)(xslab + sz_up + sz_wl) : NULL;
                out->live_inst_count = wf_b2_soa_dce_multi(sf, fn, out, ctx, &xacc, wl, phi_rpo_buf, is_acyc);

                // 3. Single-pass xbb_id + Native Bitset Dataflow over captured up_pairs!
                if (xacc.up_cnt == 0u)
                {
                    out->live_in_xbb_val = NULL;
                    out->live_in_xbb_count = 0u;
                    out->live_in_bits = NULL;
                    out->live_in_stride_u64 = 0u;
                    ok = true;
                }
                else
                {
                    ok = wf_b2_soa_live_dataflow(&work->arena, fn, ctx, out, &xacc, ni, np, is_acyc);
                }
            }
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Arm B Kernel 2: K-Match (Direct Backward Live Scan + Barrier Skip + 32 B Sentinel WfOptMop)
// ---------------------------------------------------------------------------

typedef struct WfB2SoaAddr WfB2SoaAddr;
struct WfB2SoaAddr
{
    uint32_t base_v;
    uint32_t idx_v;
    uint8_t scale_shift;
    uint8_t mem_flags;
    int32_t disp;
    uint32_t sym_id;
};

static BUSTER_B2_COLD bool wf_b2_soa_no_bar_between_wide(const uint64_t* restrict live_bar_bits, uint32_t lo,
                                                         uint32_t last, uint32_t wl, uint32_t wh)
{
    uint64_t acc = (live_bar_bits[wl] & (UINT64_MAX << (lo & 63u))) |
                   (live_bar_bits[wh] & (UINT64_MAX >> (63u - (last & 63u))));
    BUSTER_B2_NOVEC
    for (uint32_t w = wl + 1u; w < wh; w += 1u)
    {
        acc |= live_bar_bits[w];
    }
    return acc == 0u;
}

// Exact O(1) bitset barrier check over half-open range [lo, hi): replaces mem_epoch[] + per-block barrier scan!
static inline bool wf_b2_soa_no_bar_between(const uint64_t* restrict live_bar_bits, uint32_t lo, uint32_t hi)
{
    bool clear = true;
    const uint32_t last = hi - 1u;
    const uint32_t wl = lo >> 6;
    const uint32_t wh = last >> 6;
    if (__builtin_expect(wl == wh, 1))
    {
        const uint64_t m = (UINT64_MAX >> (63u - (last & 63u))) & (UINT64_MAX << (lo & 63u));
        clear = (live_bar_bits[wl] & m) == 0u;
    }
    else
    {
        clear = wf_b2_soa_no_bar_between_wide(live_bar_bits, lo, last, wl, wh);
    }
    return clear;
}

static inline bool wf_b2_soa_can_fold_load(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                           const uint64_t* restrict live_bar_bits, uint32_t b, uint32_t use_i,
                                           uint32_t v, bool allow_subword)
{
    bool ok = false;
    if (sf->op[v] == WF_IR_OP_LOAD && (sf->flags[v] & BUSTER_WF_IR_F_VOLATILE) == 0u && ctx->use_cnt[v] == 1u &&
        ctx->inst_bb[v] == b && v < use_i && wf_b2_soa_no_bar_between(live_bar_bits, v, use_i))
    {
        const uint8_t w = wf_b2_type_width(sf->ty[v]);
        ok = allow_subword || w == 4u || w == 8u;
    }
    return ok;
}

static inline void wf_b2_soa_fold(uint8_t* restrict folded, uint64_t* restrict match_bits, uint32_t x)
{
    folded[x] = 1u;
    match_bits[x >> 6] &= ~(UINT64_C(1) << (x & 63u));
}

// Branchless register-forwarding fold: updates match_bits directly (no flushes needed!) & updates *cur_mw (ZERO STL!).
static inline void wf_b2_soa_fold_mw(uint8_t* restrict folded, uint64_t* restrict match_bits, uint32_t w_idx,
                                     uint64_t* cur_mw, uint32_t x)
{
    folded[x] = 1u;
    const uint32_t xw = x >> 6;
    const uint64_t xbm = ~(UINT64_C(1) << (x & 63u));
    match_bits[xw] &= xbm;
    *cur_mw &= (xw == w_idx ? xbm : UINT64_MAX);
}

static BUSTER_B2_NOINLINE WfB2SoaAddr wf_b2_soa_match_addr_slow(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                const uint32_t* restrict alloca_off,
                                                                uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                                uint32_t cur_bb, uint32_t ptr_v)
{
    const uint32_t ni = sf->inst_count;
    const uint8_t* const restrict sf_op = sf->op;
    const uint8_t* const restrict sf_ty = sf->ty;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t* const restrict inst_bb = ctx->inst_bb;

    WfB2SoaAddr am;
    am.base_v = ptr_v;
    am.idx_v = ni;
    am.scale_shift = 0u;
    am.mem_flags = 0u;
    am.disp = 0;
    am.sym_id = 0u;

    const uint8_t pop = sf_op[ptr_v];
    if (pop == WF_IR_OP_PTRADD && use_cnt[ptr_v] == 1u && inst_bb[ptr_v] == cur_bb)
    {
        const uint32_t p0 = sf_op0[ptr_v];
        const uint32_t p1 = sf_op1[ptr_v];
        if (sf_op[p1] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf_imm[p1]))
        {
            const int32_t d = (int32_t)(int64_t)sf_imm[p1];
            wf_b2_soa_fold(folded, match_bits, ptr_v);
            use_cnt[ptr_v] = 0u;
            if (use_cnt[p1] > 0u && --use_cnt[p1] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, p1);
            }
            const uint8_t op0 = sf_op[p0];
            if (op0 == WF_IR_OP_ALLOCA && sf_op0[p0] == BUSTER_WF_IR_VAL_NONE)
            {
                am.base_v = ni;
                am.mem_flags = BUSTER_WF_VMOP_F_MEM_FRAME;
                am.disp = -(int32_t)alloca_off[p0] + d;
                if (use_cnt[p0] > 0u && --use_cnt[p0] == 0u)
                {
                    wf_b2_soa_fold(folded, match_bits, p0);
                }
            }
            else if (op0 == WF_IR_OP_SYMADDR)
            {
                am.base_v = ni;
                am.mem_flags = BUSTER_WF_VMOP_F_MEM_RIP;
                am.sym_id = wf_ir_aux_lo(sf_imm[p0]);
                am.disp = d;
                if (use_cnt[p0] > 0u && --use_cnt[p0] == 0u)
                {
                    wf_b2_soa_fold(folded, match_bits, p0);
                }
            }
            else if (op0 == WF_IR_OP_PTRADD && use_cnt[p0] == 1u && inst_bb[p0] == cur_bb &&
                     sf_ty[sf_op1[p0]] == WF_IR_TY_I64)
            {
                const uint32_t q1 = sf_op1[p0];
                wf_b2_soa_fold(folded, match_bits, p0);
                use_cnt[p0] = 0u;
                am.base_v = sf_op0[p0];
                am.disp = d;
                if (sf_op[q1] == WF_IR_OP_SHL && use_cnt[q1] == 1u && inst_bb[q1] == cur_bb &&
                    sf_op[sf_op1[q1]] == WF_IR_OP_ICONST && sf_imm[sf_op1[q1]] <= 3u)
                {
                    const uint32_t sc_id = sf_op1[q1];
                    am.idx_v = sf_op0[q1];
                    am.scale_shift = (uint8_t)sf_imm[sc_id];
                    wf_b2_soa_fold(folded, match_bits, q1);
                    use_cnt[q1] = 0u;
                    if (use_cnt[sc_id] > 0u && --use_cnt[sc_id] == 0u)
                    {
                        wf_b2_soa_fold(folded, match_bits, sc_id);
                    }
                }
                else
                {
                    am.idx_v = q1;
                }
            }
            else
            {
                am.base_v = p0;
                am.disp = d;
            }
        }
        else if (sf_ty[p1] == WF_IR_TY_I64)
        {
            wf_b2_soa_fold(folded, match_bits, ptr_v);
            use_cnt[ptr_v] = 0u;
            am.base_v = p0;
            if (sf_op[p1] == WF_IR_OP_SHL && use_cnt[p1] == 1u && inst_bb[p1] == cur_bb &&
                sf_op[sf_op1[p1]] == WF_IR_OP_ICONST && sf_imm[sf_op1[p1]] <= 3u)
            {
                const uint32_t sc_id = sf_op1[p1];
                am.idx_v = sf_op0[p1];
                am.scale_shift = (uint8_t)sf_imm[sc_id];
                wf_b2_soa_fold(folded, match_bits, p1);
                use_cnt[p1] = 0u;
                if (use_cnt[sc_id] > 0u && --use_cnt[sc_id] == 0u)
                {
                    wf_b2_soa_fold(folded, match_bits, sc_id);
                }
            }
            else
            {
                am.idx_v = p1;
            }
        }
    }
    else if (pop == WF_IR_OP_ALLOCA && sf_op0[ptr_v] == BUSTER_WF_IR_VAL_NONE)
    {
        am.base_v = ni;
        am.mem_flags = BUSTER_WF_VMOP_F_MEM_FRAME;
        am.disp = -(int32_t)alloca_off[ptr_v];
        if (use_cnt[ptr_v] > 0u && --use_cnt[ptr_v] == 0u)
        {
            wf_b2_soa_fold(folded, match_bits, ptr_v);
        }
    }
    else if (pop == WF_IR_OP_SYMADDR)
    {
        am.base_v = ni;
        am.mem_flags = BUSTER_WF_VMOP_F_MEM_RIP;
        am.sym_id = wf_ir_aux_lo(sf_imm[ptr_v]);
        if (use_cnt[ptr_v] > 0u && --use_cnt[ptr_v] == 0u)
        {
            wf_b2_soa_fold(folded, match_bits, ptr_v);
        }
    }
    return am;
}

// Inline fast-path address matcher: handles plain pointers & simple PTRADD(base, imm32) with ZERO call/STL stall!
static inline WfB2SoaAddr wf_b2_soa_match_addr(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                               const uint32_t* restrict alloca_off, uint8_t* restrict folded,
                                               uint64_t* restrict match_bits, uint32_t w_idx, uint64_t* cur_mw,
                                               uint32_t cur_bb, uint32_t ptr_v)
{
    const uint32_t ni = sf->inst_count;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    WfB2SoaAddr am;
    am.base_v = ptr_v;
    am.idx_v = ni;
    am.scale_shift = 0u;
    am.mem_flags = 0u;
    am.disp = 0;
    am.sym_id = 0u;

    const uint8_t pop = sf->op[ptr_v];
    if (__builtin_expect(((pop == WF_IR_OP_PTRADD) & (use_cnt[ptr_v] == 1u) & (ctx->inst_bb[ptr_v] == cur_bb)) != 0, 1))
    {
        const uint32_t p0 = sf->op0[ptr_v];
        const uint32_t p1 = sf->op1[ptr_v];
        const uint8_t op0 = sf->op[p0];
        if (__builtin_expect(((sf->op[p1] == WF_IR_OP_ICONST) & wf_b2_fits_i32(sf->imm_u64[p1]) &
                              (op0 != WF_IR_OP_ALLOCA) & (op0 != WF_IR_OP_SYMADDR) & (op0 != WF_IR_OP_PTRADD)) != 0,
                             1))
        {
            wf_b2_soa_fold_mw(folded, match_bits, w_idx, cur_mw, ptr_v);
            use_cnt[ptr_v] = 0u;
            if (use_cnt[p1] > 0u && --use_cnt[p1] == 0u)
            {
                wf_b2_soa_fold_mw(folded, match_bits, w_idx, cur_mw, p1);
            }
            am.base_v = p0;
            am.disp = (int32_t)(int64_t)sf->imm_u64[p1];
        }
        else
        {
            am = wf_b2_soa_match_addr_slow(sf, ctx, alloca_off, folded, match_bits, cur_bb, ptr_v);
            *cur_mw = match_bits[w_idx];
        }
    }
    else if (__builtin_expect(pop == WF_IR_OP_ALLOCA || pop == WF_IR_OP_SYMADDR, 0))
    {
        am = wf_b2_soa_match_addr_slow(sf, ctx, alloca_off, folded, match_bits, cur_bb, ptr_v);
        *cur_mw = match_bits[w_idx];
    }
    return am;
}

// 4 x 64-bit packed WfOptMop store (replaces 10 scalar stores & shrinks K-Match L1I 2.5x!).
static inline WfOptMop* wf_b2_soa_push_m(WfOptMop* cur_m, uint8_t op, uint8_t w, uint8_t cs, uint8_t fl, uint32_t ir_id,
                                         uint32_t vd, uint32_t s0, uint32_t s1, uint32_t s2, int32_t disp, uint32_t aux)
{
    WfOptMop* const m = cur_m - 1;
    const uint64_t q0 = (uint64_t)op | ((uint64_t)w << 8) | ((uint64_t)cs << 16) | ((uint64_t)fl << 24) |
                        ((uint64_t)ir_id << 32);
    const uint64_t q1 = (uint64_t)vd | ((uint64_t)s0 << 32);
    const uint64_t q2 = (uint64_t)s1 | ((uint64_t)s2 << 32);
    const uint64_t q3 = (uint64_t)(uint32_t)disp | ((uint64_t)aux << 32);
    memcpy((uint8_t*)m + 0u, &q0, 8u);
    memcpy((uint8_t*)m + 8u, &q1, 8u);
    memcpy((uint8_t*)m + 16u, &q2, 8u);
    memcpy((uint8_t*)m + 24u, &q3, 8u);
    return m;
}

// Outlined CALL lowering: SINGLE forward loop with upfront cur_m -= acnt (ZERO 320 B stack buffers, half bmiss!).
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_call(const WfOptSoAFunc* sf, const WfOptFunc* fn, WfOptMop* cur_m,
                                                         uint32_t i, uint8_t op, uint8_t w, uint32_t vd)
{
    const uint32_t ni = sf->inst_count;
    cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_CALL_IND ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL, w, 0u,
                             BUSTER_WF_VMOP_F_SIDE_EFFECT, i, vd, op == WF_IR_OP_CALL_IND ? sf->op0[i] : ni, ni, ni, 0,
                             sf->alias_id[i]);
    const uint32_t aoff = wf_ir_aux_lo(sf->imm_u64[i]);
    const uint32_t acnt = wf_ir_aux_hi(sf->imm_u64[i]);
    if (acnt > 0u)
    {
        cur_m -= acnt;
        uint32_t gpr_i = 0u;
        uint32_t xmm_i = 0u;
        int32_t stk_off = 0;
        const uint32_t* const restrict call_args = fn->call_args + aoff;
        const uint8_t* const restrict sf_ty = sf->ty;
        BUSTER_B2_NOVEC
        for (uint32_t q = 0u; q < acnt; q += 1u)
        {
            const uint32_t av = call_args[q];
            const uint8_t ty = sf_ty[av];
            const uint8_t aw = wf_b2_type_width(ty);
            const uint8_t qrc = wf_b2_type_rclass(ty);
            uint8_t mop = WF_MOP2_ARG_MOV;
            int32_t disp = 0;
            uint32_t aux = 0u;
            if (__builtin_expect(qrc != WF_B2_RC_XMM, 1))
            {
                if (__builtin_expect(gpr_i < 6u, 1))
                {
                    aux = wf_b2_sysv_gpr_args[gpr_i];
                    gpr_i += 1u;
                }
                else
                {
                    mop = WF_MOP2_STK_ARG;
                    disp = stk_off;
                    stk_off += 8;
                }
            }
            else if (xmm_i < 8u)
            {
                aux = BUSTER_WF_B2_XMM_BASE + xmm_i;
                xmm_i += 1u;
            }
            else
            {
                mop = WF_MOP2_STK_ARG;
                disp = stk_off;
                stk_off += 8;
            }
            (void)wf_b2_soa_push_m(cur_m + q + 1u, mop, aw, 0u, 0u, i, ni, av, ni, ni, disp, aux);
        }
    }
    return cur_m;
}

static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_rare(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                     const uint64_t* restrict live_bar_bits, uint8_t* folded,
                                                     uint64_t* match_bits, WfOptMop* cur_m, uint32_t b, uint32_t i,
                                                     uint8_t op, uint8_t w, uint32_t vd)
{
    const uint32_t ni = sf->inst_count;
    uint32_t* const use_cnt = ctx->use_cnt;
    const uint8_t se_fl = wf_b2_bit_get(ctx->root_bits, i) ? BUSTER_WF_VMOP_F_SIDE_EFFECT : 0u;
    if (op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP)
    {
        const uint32_t pred = wf_ir_aux_lo(sf->imm_u64[i]);
        cur_m = wf_b2_soa_push_m(
            cur_m, WF_MOP2_SETCC, 1u,
            wf_b2_pack_cc_scale(op == WF_IR_OP_ICMP ? wf_b2_icmp_to_x86_cc(pred) : wf_b2_fcmp_to_x86_cc(pred), 0u, false),
            0u, i, vd, ni, ni, ni, 0, 0u);
        const uint8_t cw = wf_b2_type_width(sf->ty[sf->op0[i]]);
        if (op == WF_IR_OP_ICMP && sf->op[sf->op1[i]] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[sf->op1[i]]))
        {
            const uint32_t cb = sf->op1[i];
            if (use_cnt[cb] > 0u && --use_cnt[cb] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, cb);
            }
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RI, cw, 0u, BUSTER_WF_VMOP_F_HAS_IMM, i, ni, sf->op0[i], ni, ni,
                                     (int32_t)(int64_t)sf->imm_u64[cb], 0u);
        }
        else
        {
            cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_ICMP ? WF_MOP2_CMP_RR : WF_MOP2_UCOMIS_RR, cw, 0u,
                                     BUSTER_WF_VMOP_F_SPILL_FOLD, i, ni, sf->op0[i], sf->op1[i], ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_SHL || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR)
    {
        const uint32_t s = sf->op1[i];
        if (sf->op[s] == WF_IR_OP_ICONST)
        {
            if (use_cnt[s] > 0u && --use_cnt[s] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, s);
            }
            const uint8_t mop =
                op == WF_IR_OP_SHL ? WF_MOP2_SHL_RI : (op == WF_IR_OP_LSHR ? WF_MOP2_SHR_RI : WF_MOP2_SAR_RI);
            cur_m = wf_b2_soa_push_m(cur_m, mop, w, wf_b2_pack_cc_scale(0u, 0u, true),
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_HAS_IMM), i, vd,
                                     sf->op0[i], ni, ni, (int32_t)(sf->imm_u64[s] & 63u), 0u);
        }
        else
        {
            const uint8_t mop =
                op == WF_IR_OP_SHL ? WF_MOP2_SHLX : (op == WF_IR_OP_LSHR ? WF_MOP2_SHRX : WF_MOP2_SARX);
            cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u, se_fl, i, vd, sf->op0[i], s, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_NEG || op == WF_IR_OP_NOT)
    {
        cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_NEG ? WF_MOP2_NEG : WF_MOP2_NOT, w, 0u,
                                 (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR), i, vd, sf->op0[i], ni, ni, 0, 0u);
    }
    else if (op == WF_IR_OP_SYMADDR || op == WF_IR_OP_BLOCKADDR)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_RIP, w, 0u,
                                 (uint8_t)(se_fl | BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_RIP), i, vd, ni, ni,
                                 ni, 0, wf_ir_aux_lo(sf->imm_u64[i]));
    }
    else if (op == WF_IR_OP_ALLOCA)
    {
        if (sf->op0[i] == BUSTER_WF_IR_VAL_NONE)
        {
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_FRAME, w, 0u,
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME), i, vd,
                                     ni, ni, ni, -(int32_t)ctx->alloca_off[i], 0u);
        }
        else
        {
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_ALL_DYN, w, 0u, se_fl, i, vd, sf->op0[i], ni, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_UNDEF)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_MOV_UNDEF, w, 0u, se_fl, i, vd, ni, ni, ni, 0, 0u);
    }
    else if (op == WF_IR_OP_FADD || op == WF_IR_OP_FSUB || op == WF_IR_OP_FMUL || op == WF_IR_OP_FDIV)
    {
        const uint32_t a = sf->op0[i];
        const uint32_t rhs = sf->op1[i];
        const bool commut = (op == WF_IR_OP_FADD || op == WF_IR_OP_FMUL);
        uint32_t fl = ni;
        uint32_t reg_op = a;
        if (wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, rhs, false))
        {
            fl = rhs;
            reg_op = a;
        }
        else if (commut && wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, a, false))
        {
            fl = a;
            reg_op = rhs;
        }
        if (fl < ni)
        {
            wf_b2_soa_fold(folded, match_bits, fl);
            use_cnt[fl] = 0u;
            const WfB2SoaAddr am =
                wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, sf->op0[fl]);
            const uint8_t mop =
                op == WF_IR_OP_FADD ? WF_MOP2_FADD_RM
                                    : (op == WF_IR_OP_FSUB ? WF_MOP2_FSUB_RM
                                                           : (op == WF_IR_OP_FMUL ? WF_MOP2_FMUL_RM : WF_MOP2_FDIV_RM));
            cur_m = wf_b2_soa_push_m(cur_m, mop, w, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i, vd, reg_op,
                                     am.base_v, am.idx_v, am.disp, fl);
        }
        else
        {
            const uint8_t mop =
                op == WF_IR_OP_FADD ? WF_MOP2_FADD_RR
                                    : (op == WF_IR_OP_FSUB ? WF_MOP2_FSUB_RR
                                                           : (op == WF_IR_OP_FMUL ? WF_MOP2_FMUL_RR : WF_MOP2_FDIV_RR));
            cur_m = wf_b2_soa_push_m(
                cur_m, mop, w, 0u, (uint8_t)(se_fl | BUSTER_WF_VMOP_F_SPILL_FOLD | (commut ? BUSTER_WF_VMOP_F_COMMUT : 0u)),
                i, vd, a, rhs, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_FNEG || op == WF_IR_OP_FMA)
    {
        cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_FNEG ? WF_MOP2_FNEG : WF_MOP2_FMA, w, 0u, se_fl, i, vd,
                                 sf->op0[i], op == WF_IR_OP_FMA ? sf->op1[i] : ni, op == WF_IR_OP_FMA ? sf->op2[i] : ni,
                                 0, 0u);
    }
    else if (op == WF_IR_OP_SELECT)
    {
        const uint32_t cond = sf->op0[i];
        if (sf->op[cond] == WF_IR_OP_ICMP && use_cnt[cond] == 1u && ctx->inst_bb[cond] == b)
        {
            wf_b2_soa_fold(folded, match_bits, cond);
            use_cnt[cond] = 0u;
            const uint32_t pred = wf_ir_aux_lo(sf->imm_u64[cond]);
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMOVCC, w,
                                     wf_b2_pack_cc_scale(wf_b2_icmp_to_x86_cc(pred), 0u, false),
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD), i, vd,
                                     sf->op2[i], sf->op1[i], ni, 0, 0u);
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RR, wf_b2_type_width(sf->ty[sf->op0[cond]]), 0u, 0u, i, ni,
                                     sf->op0[cond], sf->op1[cond], ni, 0, 0u);
        }
        else
        {
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMOVCC, w, wf_b2_pack_cc_scale(5u, 0u, false),
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD), i, vd,
                                     sf->op2[i], sf->op1[i], ni, 0, 0u);
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, 1u, 0u, 0u, i, ni, cond, cond, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_SDIV || op == WF_IR_OP_UDIV || op == WF_IR_OP_SREM || op == WF_IR_OP_UREM)
    {
        const uint8_t mop = op == WF_IR_OP_SDIV
                                ? WF_MOP2_IDIV
                                : (op == WF_IR_OP_UDIV ? WF_MOP2_UDIV : (op == WF_IR_OP_SREM ? WF_MOP2_IREM : WF_MOP2_UREM));
        cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u, se_fl, i, vd, sf->op0[i], sf->op1[i], ni, 0, 0u);
    }
    else if (op == WF_IR_OP_I128_MAKE)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_I128_MAKE, w, 0u, se_fl, i, vd, sf->op0[i], sf->op1[i], ni, 0, 0u);
    }
    else if (op == WF_IR_OP_BR_TABLE)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JMP_TABLE, w, 0u, se_fl, i, ni, sf->op0[i], ni, ni, (int32_t)sf->op1[i],
                                 0u);
    }
    else if (op == WF_IR_OP_INDIRECT_BR)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JMP_IND, 8u, 0u, se_fl, i, ni, sf->op0[i], ni, ni, 0, 0u);
    }
    else if (op == WF_IR_OP_UNREACHABLE)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_UD2, 0u, 0u, se_fl, i, ni, ni, ni, ni, 0, 0u);
    }
    else if (op == WF_IR_OP_FCONST)
    {
        const uint64_t uv = sf->imm_u64[i];
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_MOV_FCONST, w, 0u, (uint8_t)(se_fl | BUSTER_WF_VMOP_F_HAS_IMM), i, vd,
                                 ni, ni, ni, (int32_t)(uint32_t)(uv & UINT64_C(0xFFFFFFFF)), (uint32_t)(uv >> 32));
    }
    else if (op == WF_IR_OP_FPTRUNC || op == WF_IR_OP_UITOFP || op == WF_IR_OP_FPTOSI || op == WF_IR_OP_FPTOUI ||
             op == WF_IR_OP_I128_LO || op == WF_IR_OP_I128_HI)
    {
        const uint8_t mop =
            op == WF_IR_OP_FPTRUNC
                ? WF_MOP2_FPTRUNC
                : (op == WF_IR_OP_UITOFP
                       ? WF_MOP2_UITOFP
                       : (op == WF_IR_OP_FPTOSI
                              ? WF_MOP2_FPTOSI
                              : (op == WF_IR_OP_FPTOUI ? WF_MOP2_FPTOUI
                                                       : (op == WF_IR_OP_I128_LO ? WF_MOP2_I128_LO : WF_MOP2_I128_HI))));
        cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u, se_fl, i, vd, sf->op0[i], ni, ni, 0, 0u);
    }
    else
    {
        uint8_t mop = WF_MOP2_FENCE;
        uint32_t s0 = ni;
        uint32_t s1 = ni;
        uint32_t s2 = ni;
        uint32_t ma = 0u;
        if (op == WF_IR_OP_MEMCPY || op == WF_IR_OP_MEMMOVE || op == WF_IR_OP_MEMSET)
        {
            mop = op == WF_IR_OP_MEMCPY ? WF_MOP2_MEMCPY : (op == WF_IR_OP_MEMMOVE ? WF_MOP2_MEMMOVE : WF_MOP2_MEMSET);
            s0 = sf->op0[i];
            s1 = sf->op1[i];
            s2 = sf->op2[i];
        }
        else if (op == WF_IR_OP_AGG_LOAD || op == WF_IR_OP_AGG_STORE)
        {
            mop = op == WF_IR_OP_AGG_LOAD ? WF_MOP2_AGG_LOAD : WF_MOP2_AGG_STORE;
            s0 = sf->op0[i];
            s1 = op == WF_IR_OP_AGG_STORE ? sf->op1[i] : ni;
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
        }
        else if (op == WF_IR_OP_ATOMIC_LOAD || op == WF_IR_OP_ATOMIC_STORE || op == WF_IR_OP_ATOMIC_RMW ||
                 op == WF_IR_OP_ATOMIC_CAS)
        {
            mop = op == WF_IR_OP_ATOMIC_LOAD
                      ? WF_MOP2_ATOMIC_LOAD
                      : (op == WF_IR_OP_ATOMIC_STORE ? WF_MOP2_ATOMIC_STORE
                                                     : (op == WF_IR_OP_ATOMIC_RMW ? WF_MOP2_ATOMIC_RMW : WF_MOP2_ATOMIC_CAS));
            s0 = sf->op0[i];
            s1 = op != WF_IR_OP_ATOMIC_LOAD ? sf->op1[i] : ni;
            s2 = op == WF_IR_OP_ATOMIC_CAS ? sf->op2[i] : ni;
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
        }
        else if (op == WF_IR_OP_LOAD_ALIGNED_PAGE)
        {
            mop = WF_MOP2_VLOAD_PAGE;
            s0 = sf->op0[i];
            s1 = sf->op1[i];
            s2 = sf->op2[i];
        }
        else if (op == WF_IR_OP_VBROADCAST || op == WF_IR_OP_VEXTRACT_LANE || op == WF_IR_OP_VINSERT_LANE)
        {
            mop = op == WF_IR_OP_VBROADCAST ? WF_MOP2_VBROADCAST
                                            : (op == WF_IR_OP_VEXTRACT_LANE ? WF_MOP2_VEXTRACT : WF_MOP2_VINSERT);
            s0 = sf->op0[i];
            s1 = op == WF_IR_OP_VINSERT_LANE ? sf->op1[i] : ni;
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
        }
        else if (op == WF_IR_OP_INLINE_ASM)
        {
            mop = WF_MOP2_INLINE_ASM;
        }
        else if (op >= WF_IR_OP_VA_START && op <= WF_IR_OP_VA_END)
        {
            mop = op == WF_IR_OP_VA_START ? WF_MOP2_VA_START
                                          : (op == WF_IR_OP_VA_ARG ? WF_MOP2_VA_ARG
                                                                   : (op == WF_IR_OP_VA_COPY ? WF_MOP2_VA_COPY : WF_MOP2_VA_END));
            s0 = sf->op0[i];
            s1 = op == WF_IR_OP_VA_COPY ? sf->op1[i] : ni;
        }
        cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u, se_fl, i, vd, s0, s1, s2, 0, ma);
    }
    return cur_m;
}

static const uint8_t wf_b2_soa_alu_ri_lut[32] = {
    [WF_IR_OP_ADD] = WF_MOP2_ADD_RI, [WF_IR_OP_SUB] = WF_MOP2_SUB_RI, [WF_IR_OP_MUL] = WF_MOP2_MUL_RI,
    [WF_IR_OP_AND] = WF_MOP2_AND_RI, [WF_IR_OP_OR] = WF_MOP2_OR_RI,   [WF_IR_OP_XOR] = WF_MOP2_XOR_RI,
};
static const uint8_t wf_b2_soa_alu_rm_lut[32] = {
    [WF_IR_OP_ADD] = WF_MOP2_ADD_RM, [WF_IR_OP_SUB] = WF_MOP2_SUB_RM, [WF_IR_OP_MUL] = WF_MOP2_MUL_RM,
    [WF_IR_OP_AND] = WF_MOP2_AND_RM, [WF_IR_OP_OR] = WF_MOP2_OR_RM,   [WF_IR_OP_XOR] = WF_MOP2_XOR_RM,
};
static const uint8_t wf_b2_soa_alu_rr_lut[32] = {
    [WF_IR_OP_ADD] = WF_MOP2_ADD_RR, [WF_IR_OP_SUB] = WF_MOP2_SUB_RR, [WF_IR_OP_MUL] = WF_MOP2_MUL_RR,
    [WF_IR_OP_AND] = WF_MOP2_AND_RR, [WF_IR_OP_OR] = WF_MOP2_OR_RR,   [WF_IR_OP_XOR] = WF_MOP2_XOR_RR,
};
static const uint8_t wf_b2_soa_rmw_lut[32] = {
    [WF_IR_OP_ADD] = WF_MOP2_RMW_ADD, [WF_IR_OP_SUB] = WF_MOP2_RMW_SUB, [WF_IR_OP_AND] = WF_MOP2_RMW_AND,
    [WF_IR_OP_OR] = WF_MOP2_RMW_OR,   [WF_IR_OP_XOR] = WF_MOP2_RMW_XOR,
};

// Outlined RMW store-load-ALU matcher (<0.5% of insts -> COLD, out of hot L1I!).
static BUSTER_B2_COLD_PMOST WfOptMop* wf_b2_soa_try_match_rmw(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                        const uint64_t* restrict live_bar_bits,
                                                        uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                        WfOptMop* cur_m, uint32_t b, uint32_t i, uint32_t ptr_v,
                                                        uint32_t val_v, uint8_t vop, uint8_t sw)
{
    const uint32_t ni = sf->inst_count;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t va = sf->op0[val_v];
    const uint32_t vb = sf->op1[val_v];
    uint32_t lid = ni;
    uint32_t rhs = ni;
    if (wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, va, false) && sf->op0[va] == ptr_v)
    {
        lid = va;
        rhs = vb;
    }
    else if (vop != WF_IR_OP_SUB && wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, vb, false) &&
             sf->op0[vb] == ptr_v)
    {
        lid = vb;
        rhs = va;
    }
    if (lid < ni)
    {
        wf_b2_soa_fold(folded, match_bits, val_v);
        use_cnt[val_v] = 0u;
        wf_b2_soa_fold(folded, match_bits, lid);
        use_cnt[lid] = 0u;
        const WfB2SoaAddr am = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, ptr_v);
        const uint8_t rop = wf_b2_soa_rmw_lut[vop & 31u];
        uint8_t rfl = (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags);
        uint32_t raux = am.sym_id;
        uint32_t rs2 = ni;
        if (sf->op[rhs] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[rhs]))
        {
            rfl |= BUSTER_WF_VMOP_F_HAS_IMM;
            raux = (uint32_t)(int32_t)(int64_t)sf->imm_u64[rhs];
            if (use_cnt[rhs] > 0u && --use_cnt[rhs] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, rhs);
            }
        }
        else
        {
            rs2 = rhs;
        }
        cur_m = wf_b2_soa_push_m(cur_m, rop, sw, wf_b2_pack_cc_scale(0u, am.scale_shift, false), rfl, i, ni, am.base_v,
                                 am.idx_v, rs2, am.disp, raux);
    }
    return cur_m;
}

static const uint8_t wf_b2_soa_ext_rm_lut[64] = {
    [WF_IR_OP_ZEXT] = WF_MOP2_ZEXT_RM,
    [WF_IR_OP_SEXT] = WF_MOP2_SEXT_RM,
    [WF_IR_OP_FPEXT] = WF_MOP2_FPEXT_RM,
    [WF_IR_OP_SITOFP] = WF_MOP2_SITOFP_RM,
};
static const uint8_t wf_b2_soa_ext_rr_lut[64] = {
    [WF_IR_OP_ZEXT] = WF_MOP2_ZEXT_RR,
    [WF_IR_OP_SEXT] = WF_MOP2_SEXT_RR,
    [WF_IR_OP_FPEXT] = WF_MOP2_FPEXT_RR,
    [WF_IR_OP_SITOFP] = WF_MOP2_SITOFP_RR,
};

// Cold BMI1 / ADD+SHL special ALU patterns (<0.3% of ALU ops; shrinks match_alu ~1.8 KiB for L1I!).
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_alu_bmi(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                        uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                        WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op, uint8_t w,
                                                        uint32_t vd, uint32_t a, uint32_t rhs)
{
    const uint32_t ni = sf->inst_count;
    const uint8_t* const restrict sf_op = sf->op;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t* const restrict inst_bb = ctx->inst_bb;

    if (op == WF_IR_OP_AND)
    {
        if (sf_op[rhs] == WF_IR_OP_NOT && use_cnt[rhs] == 1u && inst_bb[rhs] == b)
        {
            wf_b2_soa_fold(folded, match_bits, rhs);
            use_cnt[rhs] = 0u;
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_ANDN, w, 0u, 0u, i, vd, sf_op0[rhs], a, ni, 0, 0u);
        }
        else if (sf_op[a] == WF_IR_OP_NOT && use_cnt[a] == 1u && inst_bb[a] == b)
        {
            wf_b2_soa_fold(folded, match_bits, a);
            use_cnt[a] = 0u;
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_ANDN, w, 0u, 0u, i, vd, sf_op0[a], rhs, ni, 0, 0u);
        }
        else if (sf_op[rhs] == WF_IR_OP_NEG && use_cnt[rhs] == 1u && inst_bb[rhs] == b && sf_op0[rhs] == a)
        {
            wf_b2_soa_fold(folded, match_bits, rhs);
            use_cnt[rhs] = 0u;
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_BLSI, w, 0u, 0u, i, vd, a, ni, ni, 0, 0u);
        }
        else if (sf_op[rhs] == WF_IR_OP_SUB && use_cnt[rhs] == 1u && inst_bb[rhs] == b && sf_op0[rhs] == a &&
                 sf_op[sf_op1[rhs]] == WF_IR_OP_ICONST && sf_imm[sf_op1[rhs]] == 1u)
        {
            const uint32_t c1 = sf_op1[rhs];
            wf_b2_soa_fold(folded, match_bits, rhs);
            use_cnt[rhs] = 0u;
            if (use_cnt[c1] > 0u && --use_cnt[c1] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, c1);
            }
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_BLSR, w, 0u, 0u, i, vd, a, ni, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_ADD && sf_op[rhs] == WF_IR_OP_SHL && use_cnt[rhs] == 1u && inst_bb[rhs] == b &&
             sf_op[sf_op1[rhs]] == WF_IR_OP_ICONST && sf_imm[sf_op1[rhs]] >= 1u && sf_imm[sf_op1[rhs]] <= 3u)
    {
        const uint32_t sc_id = sf_op1[rhs];
        wf_b2_soa_fold(folded, match_bits, rhs);
        use_cnt[rhs] = 0u;
        if (use_cnt[sc_id] > 0u && --use_cnt[sc_id] == 0u)
        {
            wf_b2_soa_fold(folded, match_bits, sc_id);
        }
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, wf_b2_pack_cc_scale(0u, (uint8_t)sf_imm[sc_id], false), 0u,
                                 i, vd, a, sf_op0[rhs], ni, 0, 0u);
    }
    return cur_m;
}

// Outlined ALU memory-operand fold (keeps match_alu hot RI/RR body tiny for L1I!).
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_alu_rm(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                           uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                           WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op,
                                                           uint8_t w, uint32_t vd, uint32_t reg_op, uint32_t fl)
{
    wf_b2_soa_fold(folded, match_bits, fl);
    ctx->use_cnt[fl] = 0u;
    const WfB2SoaAddr am = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, sf->op0[fl]);
    const uint8_t mop = wf_b2_soa_alu_rm_lut[op & 31u];
    return wf_b2_soa_push_m(cur_m, mop, w, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                            (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i, vd,
                            reg_op, am.base_v, am.idx_v, am.disp, fl);
}

// Outlined integer ALU matcher (ADD/SUB/MUL/AND/OR/XOR; compact hot RI/RR path!).
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_alu(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                        const uint64_t* restrict live_bar_bits,
                                                        uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                        WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op, uint8_t w,
                                                        uint32_t vd)
{
    const uint32_t ni = sf->inst_count;
    const uint8_t* const restrict sf_op = sf->op;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    uint32_t* const restrict use_cnt = ctx->use_cnt;

    uint32_t a = sf->op0[i];
    uint32_t rhs = sf->op1[i];
    const bool commut = (op != WF_IR_OP_SUB);
    WfOptMop* const prev_m = cur_m;
    if (__builtin_expect((w == 4u || w == 8u) &&
                             ((op == WF_IR_OP_AND && (sf_op[rhs] == WF_IR_OP_NOT || sf_op[a] == WF_IR_OP_NOT ||
                                                      sf_op[rhs] == WF_IR_OP_NEG || sf_op[rhs] == WF_IR_OP_SUB)) ||
                              (op == WF_IR_OP_ADD && sf_op[rhs] == WF_IR_OP_SHL)),
                         0))
    {
        cur_m = wf_b2_soa_match_alu_bmi(sf, ctx, folded, match_bits, cur_m, b, i, op, w, vd, a, rhs);
    }
    if (__builtin_expect(cur_m == prev_m, 1))
    {
        if (commut && sf_op[a] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf_imm[a]) &&
            !(sf_op[rhs] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf_imm[rhs])))
        {
            const uint32_t t = a;
            a = rhs;
            rhs = t;
        }
        if (sf_op[rhs] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf_imm[rhs]))
        {
            const int32_t imm = (int32_t)(int64_t)sf_imm[rhs];
            if (use_cnt[rhs] > 0u && --use_cnt[rhs] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, rhs);
            }
            if (op == WF_IR_OP_ADD && (w == 4u || w == 8u) && use_cnt[a] > 1u)
            {
                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm)), 0u,
                                         i, vd, a, ni, ni, imm, 0u);
            }
            else
            {
                const uint8_t mop = wf_b2_soa_alu_ri_lut[op & 31u];
                cur_m = wf_b2_soa_push_m(cur_m, mop, w, wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm)),
                                         (uint8_t)(BUSTER_WF_VMOP_F_HAS_IMM |
                                                   (op != WF_IR_OP_MUL ? BUSTER_WF_VMOP_F_TWO_ADDR : 0u)),
                                         i, vd, a, ni, ni, imm, 0u);
            }
        }
        else
        {
            uint32_t fl = ni;
            uint32_t reg_op = a;
            if (wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, rhs, false))
            {
                fl = rhs;
                reg_op = a;
            }
            else if (commut && wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, a, false))
            {
                fl = a;
                reg_op = rhs;
            }
            if (fl < ni)
            {
                cur_m = wf_b2_soa_match_alu_rm(sf, ctx, folded, match_bits, cur_m, b, i, op, w, vd, reg_op, fl);
            }
            else if (op == WF_IR_OP_ADD && (w == 4u || w == 8u) && use_cnt[a] > 1u && use_cnt[rhs] > 1u)
            {
                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, 0u, 0u, i, vd, a, rhs, ni, 0, 0u);
            }
            else
            {
                const uint8_t mop = wf_b2_soa_alu_rr_lut[op & 31u];
                cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u,
                                         (uint8_t)(BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD |
                                                   (commut ? BUSTER_WF_VMOP_F_COMMUT : 0u)),
                                         i, vd, a, rhs, ni, 0, 0u);
            }
        }
    }
    return cur_m;
}

// Cold CMP_RM, COND_BR non-ICMP, and EXT_RM handlers (preserve_most -> zero spills in wf_b2_soa_match!).
static BUSTER_B2_COLD_PMOST WfOptMop* wf_b2_soa_match_cmp_rm(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                       uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                       WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t cw, uint32_t ca,
                                                       uint32_t cb)
{
    wf_b2_soa_fold(folded, match_bits, cb);
    ctx->use_cnt[cb] = 0u;
    const WfB2SoaAddr am = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, sf->op0[cb]);
    return wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RM, cw, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                            (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i, sf->inst_count, ca, am.base_v,
                            am.idx_v, am.disp, cb);
}

static BUSTER_B2_COLD_PMOST WfOptMop* wf_b2_soa_match_cond_br_other(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                              uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                              WfOptMop* cur_m, uint32_t b, uint32_t i, uint32_t cond,
                                                              uint8_t cop)
{
    const uint32_t ni = sf->inst_count;
    if (cop == WF_IR_OP_FCMP && ctx->use_cnt[cond] == 1u && ctx->inst_bb[cond] == b)
    {
        wf_b2_soa_fold(folded, match_bits, cond);
        ctx->use_cnt[cond] = 0u;
        const uint32_t pred = wf_ir_aux_lo(sf->imm_u64[cond]);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JCC, 0u, wf_b2_pack_cc_scale(wf_b2_fcmp_to_x86_cc(pred), 0u, false),
                                 BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni, ni, ni, ni, (int32_t)sf->op1[i], sf->op2[i]);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_UCOMIS_RR, wf_b2_type_width(sf->ty[sf->op0[cond]]), 0u,
                                 BUSTER_WF_VMOP_F_SPILL_FOLD, i, ni, sf->op0[cond], sf->op1[cond], ni, 0, 0u);
    }
    else
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JCC, 0u, wf_b2_pack_cc_scale(5u, 0u, false),
                                 BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni, ni, ni, ni, (int32_t)sf->op1[i], sf->op2[i]);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, 1u, 0u, 0u, i, ni, cond, cond, ni, 0, 0u);
    }
    return cur_m;
}

static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_ext_rm(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                           uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                           WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op,
                                                           uint8_t w, uint32_t vd, uint32_t s)
{
    wf_b2_soa_fold(folded, match_bits, s);
    ctx->use_cnt[s] = 0u;
    const WfB2SoaAddr am = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, sf->op0[s]);
    return wf_b2_soa_push_m(cur_m, wf_b2_soa_ext_rm_lut[op & 63u], w,
                            wf_b2_pack_cc_scale(wf_b2_type_width(sf->ty[s]), am.scale_shift, false),
                            (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i, vd, am.base_v, am.idx_v,
                            sf->inst_count, am.disp, s);
}

static BUSTER_B2_NOINLINE bool wf_b2_soa_match(WfOptB2Work* work, const WfOptSoAFunc* sf, WfOptB2FuncOut* out,
                                               WfB2SoaCtx* ctx)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t pwords = np >> 6;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;

    // Single bulk arena slab (ZERO rem_uses copy — ctx->use_cnt updated in place for folded/remats!).
    const uint32_t vmop_cap = (ni * 2u + fn->call_arg_count + nb * 2u + 64u + 15u) & ~15u;
    const size_t sz_fold = wf_b2_soa_align64((size_t)ni + 1u);
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_zero = sz_fold + sz_nb4 * 2u;
    const size_t sz_pw = wf_b2_soa_align64((size_t)(pwords + 2u) * sizeof(uint64_t));
    const size_t sz_alloca = ctx->has_any_alloca ? wf_b2_soa_align64((size_t)np * sizeof(uint32_t)) : 0u;
    const size_t sz_rev = wf_b2_soa_align64((size_t)vmop_cap * sizeof(WfOptMop));
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(&work->arena, sz_zero + sz_pw * 2u + sz_alloca + sz_rev);

    if (slab != NULL)
    {
        memset(slab, 0, sz_zero);
        size_t off = 0u;
        uint8_t* const restrict folded = slab + off;
        off += sz_fold;
        uint32_t* const restrict bb_vmop_off = (uint32_t*)(slab + off);
        off += sz_nb4;
        uint32_t* const restrict bb_vmop_cnt = (uint32_t*)(slab + off);
        off += sz_nb4;
        uint64_t* const restrict match_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        uint64_t* const restrict live_bar_bits = (uint64_t*)(slab + off);
        off += sz_pw;
        uint32_t* const restrict alloca_off = ctx->has_any_alloca ? (uint32_t*)(slab + off) : NULL;
        off += sz_alloca;
        WfOptMop* const restrict rev = (WfOptMop*)(slab + off);

        out->folded_away = folded;
        out->bb_vmop_off = bb_vmop_off;
        out->bb_vmop_cnt = bb_vmop_cnt;
        ctx->alloca_off = alloca_off;

        const uint8_t* const restrict sf_op = sf->op;
        const uint64_t* const restrict live_bits = out->live_bits;
        const uint64_t* const restrict bar_bits = ctx->bar_bits;
        uint32_t* const restrict use_cnt = ctx->use_cnt;
        const uint32_t* const restrict rpo_order = out->rpo_order;
        const uint32_t rpo_cnt = out->rpo_count;

        BUSTER_B2_NOVEC
        for (uint32_t w = 0u; w < pwords; w += 1u)
        {
            const uint64_t lb = live_bits[w];
            match_bits[w] = lb;
            live_bar_bits[w] = lb & bar_bits[w];
        }
        uint32_t frame_off = 0u;
        if (__builtin_expect(ctx->has_any_alloca, 0))
        {
            const uint64_t* const restrict alloca_bits = ctx->alloca_bits;
            BUSTER_B2_NOVEC
            for (uint32_t w = 0u; w < pwords; w += 1u)
            {
                uint64_t am = alloca_bits[w] & live_bits[w];
                BUSTER_B2_NOVEC
                while (am != 0u)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(am);
                    am &= am - 1u;
                    const uint32_t ai = (w << 6) + bit;
                    if (sf->op0[ai] == BUSTER_WF_IR_VAL_NONE)
                    {
                        uint32_t sz = wf_ir_aux_lo(sf->imm_u64[ai]);
                        uint32_t al = wf_ir_aux_hi(sf->imm_u64[ai]);
                        sz = sz == 0u ? 8u : sz;
                        al = al < 8u ? 8u : al;
                        frame_off = (frame_off + sz + al - 1u) & ~(al - 1u);
                        alloca_off[ai] = frame_off;
                    }
                }
            }
        }

        WfOptMop* cur_m = rev + vmop_cap;
        for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
        {
            const uint32_t b = rpo_order[ri - 1u];
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t b_start = blk->inst_off + blk->phi_count;
            const uint32_t b1 = blk->inst_off + blk->inst_count;

            WfOptMop* const end_m = cur_m;
            if (__builtin_expect(b_start < b1, 1))
            {
                const uint32_t w_lo = b_start >> 6;
                const uint32_t w_hi = (b1 - 1u) >> 6;
                for (uint32_t w_idx = w_hi;; w_idx -= 1u)
                {
                    const uint32_t lo_bit = (w_idx == w_lo) ? (b_start & 63u) : 0u;
                    const uint32_t hi_bit = (w_idx == w_hi) ? ((b1 - 1u) & 63u) : 63u;
                    uint64_t mask = (UINT64_MAX >> (63u - hi_bit)) & (UINT64_MAX << lo_bit);
                    uint64_t mw = match_bits[w_idx];
                    uint64_t todo = mw & mask;
                    while (todo != 0u)
                    {
                        const uint32_t bit = 63u - (uint32_t)__builtin_clzll(todo);
                        const uint32_t i = (w_idx << 6) + bit;
                        mask &= (UINT64_C(1) << bit) - UINT64_C(1);
                        const uint8_t op = sf_op[i];
                        const uint8_t ty = sf->ty[i];
                        const uint8_t w = wf_b2_type_width(ty);
                        const uint32_t vd = ty != WF_IR_TY_VOID ? i : ni;

                        switch (op)
                        {
                            case WF_IR_OP_NOP:
                                break;
                            case WF_IR_OP_ICONST:
                            {
                                const uint64_t uv = sf->imm_u64[i];
                                if (wf_b2_fits_i32(uv))
                                {
                                    const int32_t iv = (int32_t)(int64_t)uv;
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_MOV_RI32, w,
                                                             wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(iv)),
                                                             BUSTER_WF_VMOP_F_HAS_IMM, i, vd, ni, ni, ni, iv, 0u);
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_MOV_RI64, w, 0u, BUSTER_WF_VMOP_F_HAS_IMM,
                                                             i, vd, ni, ni, ni,
                                                             (int32_t)(uint32_t)(uv & UINT64_C(0xFFFFFFFF)),
                                                             (uint32_t)(uv >> 32));
                                }
                                break;
                            }
                            case WF_IR_OP_PTRADD:
                            {
                                const uint32_t p0 = sf->op0[i];
                                const uint32_t p1 = sf->op1[i];
                                if (sf_op[p1] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[p1]))
                                {
                                    if (use_cnt[p1] > 0u && --use_cnt[p1] == 0u)
                                    {
                                        wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, p1);
                                    }
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, 0u, 0u, i, vd, p0, ni, ni,
                                                             (int32_t)(int64_t)sf->imm_u64[p1], 0u);
                                }
                                else if (sf_op[p1] == WF_IR_OP_SHL && use_cnt[p1] == 1u && ctx->inst_bb[p1] == b &&
                                         sf_op[sf->op1[p1]] == WF_IR_OP_ICONST && sf->imm_u64[sf->op1[p1]] <= 3u)
                                {
                                    const uint32_t sc_id = sf->op1[p1];
                                    wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, p1);
                                    use_cnt[p1] = 0u;
                                    if (use_cnt[sc_id] > 0u && --use_cnt[sc_id] == 0u)
                                    {
                                        wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, sc_id);
                                    }
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w,
                                                             wf_b2_pack_cc_scale(0u, (uint8_t)sf->imm_u64[sc_id], false),
                                                             0u, i, vd, p0, sf->op0[p1], ni, 0, 0u);
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, 0u, 0u, i, vd, p0, p1, ni, 0,
                                                             0u);
                                }
                                break;
                            }
                            case WF_IR_OP_LOAD:
                            {
                                const uint8_t se_fl = (sf->flags[i] & BUSTER_WF_IR_F_VOLATILE) != 0u
                                                          ? BUSTER_WF_VMOP_F_SIDE_EFFECT
                                                          : 0u;
                                const WfB2SoaAddr am = wf_b2_soa_match_addr(sf, ctx, alloca_off, folded, match_bits,
                                                                            w_idx, &mw, b, sf->op0[i]);
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LOAD, w,
                                                         wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                                                         (uint8_t)(se_fl | BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i,
                                                         vd, am.base_v, am.idx_v, ni, am.disp, am.sym_id);
                                break;
                            }
                            case WF_IR_OP_STORE:
                            {
                                const uint32_t ptr_v = sf->op0[i];
                                const uint32_t val_v = sf->op1[i];
                                const uint8_t sw = wf_b2_type_width(sf->ty[val_v]);
                                const uint8_t vop = sf_op[val_v];
                                WfOptMop* const prev_m = cur_m;
                                if (__builtin_expect((sf->flags[i] & BUSTER_WF_IR_F_VOLATILE) == 0u &&
                                                         use_cnt[val_v] == 1u && ctx->inst_bb[val_v] == b &&
                                                         vop < 32u && wf_b2_soa_rmw_lut[vop] != 0u,
                                                     0))
                                {
                                    cur_m = wf_b2_soa_try_match_rmw(sf, ctx, live_bar_bits, folded, match_bits, cur_m,
                                                                    b, i, ptr_v, val_v, vop, sw);
                                    mw = match_bits[w_idx];
                                }
                                if (__builtin_expect(cur_m == prev_m, 1))
                                {
                                    const WfB2SoaAddr am = wf_b2_soa_match_addr(sf, ctx, alloca_off, folded, match_bits,
                                                                                w_idx, &mw, b, ptr_v);
                                    if (sf_op[val_v] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[val_v]) &&
                                        am.mem_flags != BUSTER_WF_VMOP_F_MEM_RIP)
                                    {
                                        if (use_cnt[val_v] > 0u && --use_cnt[val_v] == 0u)
                                        {
                                            wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, val_v);
                                        }
                                        cur_m = wf_b2_soa_push_m(
                                            cur_m, WF_MOP2_STORE_MI, sw, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                                            (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_MEM |
                                                      BUSTER_WF_VMOP_F_HAS_IMM | am.mem_flags),
                                            i, ni, am.base_v, am.idx_v, ni, am.disp,
                                            (uint32_t)(int32_t)(int64_t)sf->imm_u64[val_v]);
                                    }
                                    else
                                    {
                                        cur_m = wf_b2_soa_push_m(
                                            cur_m, WF_MOP2_STORE, sw, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                                            (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_MEM |
                                                      am.mem_flags),
                                            i, ni, am.base_v, am.idx_v, val_v, am.disp, am.sym_id);
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_BR:
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JMP, 0u, 0u, BUSTER_WF_VMOP_F_SIDE_EFFECT, i,
                                                         ni, ni, ni, ni, (int32_t)sf->op0[i], 0u);
                                break;
                            case WF_IR_OP_COND_BR:
                            {
                                const uint32_t cond = sf->op0[i];
                                const uint8_t cop = sf_op[cond];
                                if (__builtin_expect(cop == WF_IR_OP_ICMP && use_cnt[cond] == 1u &&
                                                         ctx->inst_bb[cond] == b,
                                                     1))
                                {
                                    wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, cond);
                                    use_cnt[cond] = 0u;
                                    uint32_t pred = wf_ir_aux_lo(sf->imm_u64[cond]);
                                    uint32_t ca = sf->op0[cond];
                                    uint32_t cb = sf->op1[cond];
                                    if (sf_op[ca] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[ca]) &&
                                        !(sf_op[cb] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[cb])))
                                    {
                                        const uint32_t t = ca;
                                        ca = cb;
                                        cb = t;
                                        pred = wf_b2_icmp_swap(pred);
                                    }
                                    cur_m = wf_b2_soa_push_m(
                                        cur_m, WF_MOP2_JCC, 0u,
                                        wf_b2_pack_cc_scale(wf_b2_icmp_to_x86_cc(pred), 0u, false),
                                        BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni, ni, ni, ni, (int32_t)sf->op1[i],
                                        sf->op2[i]);
                                    const uint8_t cw = wf_b2_type_width(sf->ty[ca]);
                                    if (sf_op[cb] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[cb]))
                                    {
                                        const int32_t imm = (int32_t)(int64_t)sf->imm_u64[cb];
                                        if (use_cnt[cb] > 0u && --use_cnt[cb] == 0u)
                                        {
                                            wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, cb);
                                        }
                                        if (imm == 0 && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE) &&
                                            sf_op[ca] == WF_IR_OP_AND && use_cnt[ca] == 1u && ctx->inst_bb[ca] == b)
                                        {
                                            wf_b2_soa_fold_mw(folded, match_bits, w_idx, &mw, ca);
                                            use_cnt[ca] = 0u;
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, cw, 0u, 0u, i, ni,
                                                                     sf->op0[ca], sf->op1[ca], ni, 0, 0u);
                                        }
                                        else if (imm == 0 && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE))
                                        {
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, cw, 0u, 0u, i, ni, ca, ca,
                                                                     ni, 0, 0u);
                                        }
                                        else
                                        {
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RI, cw,
                                                                     wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm)),
                                                                     BUSTER_WF_VMOP_F_HAS_IMM, i, ni, ca, ni, ni, imm,
                                                                     0u);
                                        }
                                    }
                                    else if (__builtin_expect(
                                                 wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, cb, false), 0))
                                    {
                                        cur_m = wf_b2_soa_match_cmp_rm(sf, ctx, folded, match_bits, cur_m, b, i, cw, ca,
                                                                       cb);
                                        mw = match_bits[w_idx];
                                    }
                                    else
                                    {
                                        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RR, cw, 0u,
                                                                 BUSTER_WF_VMOP_F_SPILL_FOLD, i, ni, ca, cb, ni, 0, 0u);
                                    }
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_match_cond_br_other(sf, ctx, folded, match_bits, cur_m, b, i,
                                                                          cond, cop);
                                    mw = match_bits[w_idx];
                                }
                                break;
                            }
                            case WF_IR_OP_ADD:
                            case WF_IR_OP_SUB:
                            case WF_IR_OP_MUL:
                            case WF_IR_OP_AND:
                            case WF_IR_OP_OR:
                            case WF_IR_OP_XOR:
                                cur_m = wf_b2_soa_match_alu(sf, ctx, live_bar_bits, folded, match_bits, cur_m, b, i, op,
                                                            w, vd);
                                mw = match_bits[w_idx];
                                break;
                            case WF_IR_OP_CALL:
                            case WF_IR_OP_CALL_IND:
                            case WF_IR_OP_CALL_HELPER:
                                cur_m = wf_b2_soa_match_call(sf, fn, cur_m, i, op, w, vd);
                                break;
                            case WF_IR_OP_ZEXT:
                            case WF_IR_OP_SEXT:
                            case WF_IR_OP_FPEXT:
                            case WF_IR_OP_SITOFP:
                            {
                                const uint32_t s = sf->op0[i];
                                if (wf_b2_soa_can_fold_load(sf, ctx, live_bar_bits, b, i, s, true))
                                {
                                    cur_m = wf_b2_soa_match_ext_rm(sf, ctx, folded, match_bits, cur_m, b, i, op, w, vd,
                                                                   s);
                                    mw = match_bits[w_idx];
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, wf_b2_soa_ext_rr_lut[op & 63u], w,
                                                             wf_b2_pack_cc_scale(wf_b2_type_width(sf->ty[s]), 0u, false),
                                                             BUSTER_WF_VMOP_F_SPILL_FOLD, i, vd, s, ni, ni, 0, 0u);
                                }
                                break;
                            }
                            case WF_IR_OP_PARAM:
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_PARAM_IN, w, 0u, 0u, i, vd, ni, ni, ni, 0,
                                                         wf_ir_aux_lo(sf->imm_u64[i]));
                                break;
                            case WF_IR_OP_RET:
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RET, w, 0u, BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni,
                                                         sf->op0[i] < ni ? sf->op0[i] : ni, ni, ni, 0, 0u);
                                break;
                            case WF_IR_OP_TRUNC:
                            case WF_IR_OP_PTRTOINT:
                            case WF_IR_OP_INTTOPTR:
                            case WF_IR_OP_BITCAST:
                                cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_TRUNC ? WF_MOP2_TRUNC : WF_MOP2_BITCAST,
                                                         w, 0u, 0u, i, vd, sf->op0[i], ni, ni, 0, 0u);
                                break;
                            default:
                                cur_m = wf_b2_soa_match_rare(sf, ctx, live_bar_bits, folded, match_bits, cur_m, b, i,
                                                             op, w, vd);
                                mw = match_bits[w_idx];
                                break;
                        }
                        todo = mw & mask;
                    }
                    if (w_idx == w_lo)
                    {
                        break;
                    }
                }
            }

            bb_vmop_off[b] = (uint32_t)(cur_m - rev);
            bb_vmop_cnt[b] = (uint32_t)(end_m - cur_m);
        }
        const uint32_t base_off = (uint32_t)(cur_m - rev);
        BUSTER_B2_NOVEC
        for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
        {
            bb_vmop_off[rpo_order[ri]] -= base_off;
        }
        ctx->static_alloca_bytes = frame_off;
        out->static_alloca_bytes = frame_off;
        out->vmops = cur_m;
        out->vmop_count = vmop_cap - base_off;
        ok = true;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Arm B Kernel 3: K-RA (In-Register 16-Lane ZMM RA + Lazy Sync + Fast Emitter)
// ---------------------------------------------------------------------------

static const uint16_t wf_b2_soa_gpr_allowed_lut[8] = {
    BUSTER_WF_B2_GPR_ALLOC_MASK,
    BUSTER_WF_B2_GPR_CALLEE_MASK,
    (uint16_t)(BUSTER_WF_B2_GPR_ALLOC_MASK & ~((1u << 0u) | (1u << 2u))),
    BUSTER_WF_B2_GPR_CALLEE_MASK,
    (uint16_t)(BUSTER_WF_B2_GPR_ALLOC_MASK & ~(1u << 0u)),
    BUSTER_WF_B2_GPR_CALLEE_MASK,
    (uint16_t)(BUSTER_WF_B2_GPR_ALLOC_MASK & ~((1u << 0u) | (1u << 2u))),
    BUSTER_WF_B2_GPR_CALLEE_MASK,
};

// Unified 8 B per-MOP metadata table (1 `lea` for BOTH sp flags and hazard delta!):
//   sp bit 0..1: emit class (0=fast, 1=special CALL/IDIV/CAS, 2=undef-skip, 3=param-in)
//   sp bit 2 (0x04): interval builder rare/pref handler (for cold irred builder)
//   sp bit 3 (0x08): flat scanner rare handler (WF_MOP2_RET or WF_MOP2_MOV_UNDEF)
//   sp bit 8..15: def preferred reg OR-mask (BUSTER_WF_B2_GPR_RDX=2 for IREM/UREM, 0 otherwise)
//   sp bit 31 (0x80000000): non-zero emit class (enables 1-`or` + 1-`js` fast-path check in emit_fast!)
//   haz: bits 0..15=CALL, bits 16..23=IDIV, bits 24..31=CAS
typedef struct WfB2SoaMopInfo WfB2SoaMopInfo;
struct WfB2SoaMopInfo
{
    uint32_t sp;
    uint32_t haz;
};

static const WfB2SoaMopInfo wf_b2_soa_mop_info[WF_MOP2_OP_COUNT] __attribute__((aligned(64))) = {
    [WF_MOP2_MOV_UNDEF] = { UINT32_C(0x8000000E), 0u },
    [WF_MOP2_PARAM_IN] = { UINT32_C(0x80000003), 0u },
    [WF_MOP2_RET] = { UINT32_C(0x00000008), 0u },
    [WF_MOP2_CALL_REL] = { UINT32_C(0x80000005), UINT32_C(1) },
    [WF_MOP2_CALL_IND] = { UINT32_C(0x80000005), UINT32_C(1) },
    [WF_MOP2_IDIV] = { UINT32_C(0x80000005), UINT32_C(1) << 16 },
    [WF_MOP2_UDIV] = { UINT32_C(0x80000005), UINT32_C(1) << 16 },
    [WF_MOP2_IREM] = { UINT32_C(0x80000005) | ((uint32_t)BUSTER_WF_B2_GPR_RDX << 8), UINT32_C(1) << 16 },
    [WF_MOP2_UREM] = { UINT32_C(0x80000005) | ((uint32_t)BUSTER_WF_B2_GPR_RDX << 8), UINT32_C(1) << 16 },
    [WF_MOP2_ATOMIC_CAS] = { UINT32_C(0x80000005), UINT32_C(1) << 24 },
};

// Compact 1-byte emit-class LUT (128 B = 2 cache lines vs 960 B; sign-bit 0x80 = non-fast -> 1 movsbl in emit_fast!).
static const int8_t wf_b2_soa_mop_emit_sp[WF_MOP2_OP_COUNT] __attribute__((aligned(64))) = {
    [WF_MOP2_MOV_UNDEF] = (int8_t)0x82u,
    [WF_MOP2_PARAM_IN] = (int8_t)0x83u,
    [WF_MOP2_CALL_REL] = (int8_t)0x81u,
    [WF_MOP2_CALL_IND] = (int8_t)0x81u,
    [WF_MOP2_IDIV] = (int8_t)0x81u,
    [WF_MOP2_UDIV] = (int8_t)0x81u,
    [WF_MOP2_IREM] = (int8_t)0x81u,
    [WF_MOP2_UREM] = (int8_t)0x81u,
    [WF_MOP2_ATOMIC_CAS] = (int8_t)0x81u,
};

// Compact 1-byte scan_mops tag LUT (128 B = 2 cache lines; 0 on 83% of VMOPs -> skips val_pref + mop_info!).
//   1=ARG_MOV, 2=CALL/IDIV/CAS (haz+pref), 3=RET, 4=MOV_UNDEF
static const uint8_t wf_b2_soa_mop_scan_tag[WF_MOP2_OP_COUNT] __attribute__((aligned(64))) = {
    [WF_MOP2_ARG_MOV] = 1u,
    [WF_MOP2_CALL_REL] = 2u,
    [WF_MOP2_CALL_IND] = 2u,
    [WF_MOP2_IDIV] = 2u,
    [WF_MOP2_UDIV] = 2u,
    [WF_MOP2_IREM] = 2u,
    [WF_MOP2_UREM] = 2u,
    [WF_MOP2_ATOMIC_CAS] = 2u,
    [WF_MOP2_RET] = 3u,
    [WF_MOP2_MOV_UNDEF] = 4u,
};

typedef struct WfB2SoaRaState WfB2SoaRaState;
struct WfB2SoaRaState
{
    uint32_t* val_start;
    uint32_t* val_end;
    uint32_t* val_weight;
    uint8_t* val_pref;
    uint8_t* val_reg;
    uint16_t* val_slot;
    uint32_t* haz_psum;
    uint32_t* sorted_v;
    uint32_t* sorted_s;
    uint32_t* sorted_e;
    uint8_t* haz_flags;
    uint32_t lpos;
    uint32_t haz_acc;
    uint32_t nv;
    uint32_t total_phi_in;
    bool is_reducible;
    bool weights_ready;
};

static BUSTER_B2_OUTLINE_PMOST void wf_b2_soa_ra_ensure_weights(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                const WfOptB2FuncOut* out, WfB2SoaRaState* rs);

static const uint8_t wf_b2_soa_zero4k[4096] __attribute__((aligned(64)));

// Direct 32 B ABI return-register LUT by IR type (XMM0 for XMM rclass, RAX=0 otherwise!).
static const uint8_t wf_b2_soa_ret_reg_lut[32] = {
    [WF_IR_TY_I128] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_F32] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_F64] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_F80] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_V128] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_V256] = BUSTER_WF_B2_XMM_BASE,
    [WF_IR_TY_V512] = BUSTER_WF_B2_XMM_BASE,
};

// Native SoA remat check via 1-byte LUT (zero 6-way branch chain!).
static inline bool wf_b2_soa_is_remat(const WfOptSoAFunc* sf, uint32_t v)
{
    const uint8_t tag = wf_b2_soa_op_remat_lut[sf->op[v]];
    return tag == 1u || (__builtin_expect(tag == 2u, 0) && sf->op0[v] == BUSTER_WF_IR_VAL_NONE);
}

static inline uint32_t wf_b2_soa_phi_arg(const WfOptSoAFunc* sf, const WfOptFunc* fn, uint32_t pi, uint32_t ord)
{
    uint32_t v = BUSTER_WF_IR_VAL_NONE;
    if (__builtin_expect(sf->op[pi] == WF_IR_OP_PHI2, 1))
    {
        v = ord == 0u ? sf->op0[pi] : sf->op1[pi];
    }
    else
    {
        const uint32_t off = wf_ir_aux_lo(sf->imm_u64[pi]);
        const uint32_t cnt = wf_ir_aux_hi(sf->imm_u64[pi]);
        if (ord < cnt)
        {
            v = fn->phi_args[off + ord];
        }
    }
    return v;
}

// Lazily build bitset of xbb values allocated to physical registers (<= 40 bits set out of hundreds!).
static BUSTER_B2_OUTLINE uint64_t* wf_b2_soa_build_in_reg_xbb(WfOptIrArena* arena, const WfOptB2FuncOut* out,
                                                              const uint8_t* restrict val_reg)
{
    uint64_t* bits = NULL;
    if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u && out->live_in_xbb_count > 16u)
    {
        const uint32_t st = out->live_in_stride_u64;
        bits = (uint64_t*)wf_b2_soa_zalloc(arena, (size_t)st * sizeof(uint64_t));
        if (bits != NULL)
        {
            const uint32_t nx = out->live_in_xbb_count;
            const uint32_t* const restrict xbb_val = out->live_in_xbb_val;
            BUSTER_B2_NOVEC
            for (uint32_t x = 0u; x < nx; x += 1u)
            {
                bits[x >> 6] |= ((uint64_t)(val_reg[xbb_val[x]] < BUSTER_WF_B2_PHYS_REG_COUNT) << (x & 63u));
            }
        }
    }
    return bits;
}

// Compute live physical register mask at block b entry on demand (only for blocks needing emit_slow or phi edge!).
static BUSTER_B2_OUTLINE uint64_t wf_b2_soa_compute_bb_rmask(const WfOptFunc* fn, const WfOptB2FuncOut* out,
                                                             const uint8_t* restrict val_reg,
                                                             const uint32_t* restrict val_end,
                                                             const uint64_t* restrict in_reg_xbb_bits,
                                                             uint32_t* restrict reg_end_pos, uint32_t b)
{
    uint64_t rmask = 0u;
    if (reg_end_pos != NULL)
    {
        memset(reg_end_pos, 0, (size_t)BUSTER_WF_B2_PHYS_REG_COUNT * sizeof(uint32_t));
    }
    if (b != 0u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        if (blk->phi_count > 0u)
        {
            const uint32_t p0 = blk->inst_off;
            const uint32_t p1 = p0 + blk->phi_count;
            const uint32_t w_lo = p0 >> 6;
            const uint32_t w_hi = (p1 - 1u) >> 6;
            BUSTER_B2_NOVEC
            for (uint32_t w = w_lo; w <= w_hi; w += 1u)
            {
                const uint32_t lo_b = (w == w_lo) ? (p0 & 63u) : 0u;
                const uint32_t hi_b = (w == w_hi) ? ((p1 - 1u) & 63u) : 63u;
                uint64_t m = out->live_bits[w] & ((UINT64_MAX >> (63u - hi_b)) & (UINT64_MAX << lo_b));
                BUSTER_B2_NOVEC
                while (m != 0u)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                    m &= m - 1u;
                    const uint32_t i = (w << 6) + bit;
                    const uint8_t lr = val_reg[i];
                    if (lr < BUSTER_WF_B2_PHYS_REG_COUNT)
                    {
                        rmask |= (UINT64_C(1) << lr);
                        if (reg_end_pos != NULL)
                        {
                            reg_end_pos[lr] = val_end[i];
                        }
                    }
                }
            }
        }
        if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
        {
            const uint32_t st = out->live_in_stride_u64;
            const uint64_t* const restrict row = out->live_in_bits + (size_t)b * (size_t)st;
            const uint32_t* const restrict xbb_val = out->live_in_xbb_val;
            BUSTER_B2_NOVEC
            for (uint32_t q = 0u; q < st; q += 1u)
            {
                uint64_t m = in_reg_xbb_bits != NULL ? (row[q] & in_reg_xbb_bits[q]) : row[q];
                BUSTER_B2_NOVEC
                while (m != 0u)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                    m &= m - 1u;
                    const uint32_t lv = xbb_val[(q << 6) + bit];
                    const uint8_t lr = val_reg[lv];
                    if (lr < BUSTER_WF_B2_PHYS_REG_COUNT)
                    {
                        rmask |= (UINT64_C(1) << lr);
                        if (reg_end_pos != NULL)
                        {
                            reg_end_pos[lr] = val_end[lv];
                        }
                    }
                }
            }
        }
    }
    return rmask;
}

// Outlined GPR eviction helper (.text.unlikely. + preserve_most -> full -O3 + lean 10-arg frame, out of hot .text!).
static BUSTER_B2_OUTLINE_PMOST uint8_t wf_b2_soa_evict_gpr(const WfOptSoAFunc* sf, __m512i v_ge,
                                                           const uint32_t* gpr_val, const uint32_t* val_weight,
                                                           uint16_t allowed, uint32_t e, uint32_t wv, uint8_t* val_reg,
                                                           uint32_t* spilled_v, uint32_t* spilled_cnt)
{
    uint8_t lane = 0xFFu;
    if (allowed != 0u)
    {
        uint32_t wt_arr[16] __attribute__((aligned(64)));
        _mm512_store_si512((void*)wt_arr, _mm512_set1_epi32((int)UINT32_MAX));
        uint32_t am = (uint32_t)allowed;
        BUSTER_B2_NOVEC
        while (am != 0u)
        {
            const uint32_t l = (uint32_t)__builtin_ctz(am);
            am &= am - 1u;
            const uint32_t ov = gpr_val[l];
            wt_arr[l] = wf_b2_soa_is_remat(sf, ov) ? 0u : (val_weight[ov] + 1u);
        }
        const __m512i v_mwt = _mm512_load_si512((const void*)wt_arr);
        const uint32_t min_w = _mm512_reduce_min_epu32(v_mwt);
        const __mmask16 min_m =
            _mm512_mask_cmpeq_epi32_mask((__mmask16)allowed, v_mwt, _mm512_set1_epi32((int)min_w));
        const __m512i v_me = _mm512_maskz_mov_epi32(min_m, v_ge);
        const uint32_t max_e = _mm512_reduce_max_epu32(v_me);
        const __mmask16 vic_m = _mm512_mask_cmpeq_epi32_mask(min_m, v_me, _mm512_set1_epi32((int)max_e));
        const uint8_t vl = (uint8_t)__builtin_ctz((uint32_t)vic_m);
        if (wv > min_w || (wv == min_w && e < max_e))
        {
            const uint32_t ov = gpr_val[vl];
            val_reg[ov] = BUSTER_WF_B2_REG_NONE;
            if (!wf_b2_soa_is_remat(sf, ov))
            {
                spilled_v[*spilled_cnt] = ov;
                *spilled_cnt += 1u;
            }
            lane = vl;
        }
    }
    return lane;
}

typedef struct WfB2SoaNonGprState WfB2SoaNonGprState;
struct WfB2SoaNonGprState
{
    __m512i v_xmm_end;
    uint32_t xmm_val[16];
    uint32_t k_end[8];
    uint32_t k_val[8];
    uint16_t xmm_busy;
    uint16_t k_busy;
    uint16_t ever_xmm;
    uint16_t ever_k;
    bool inited;
};

// Outlined XMM/K allocator (cold + preserve_most -> 0.34% of SQLite intervals; moves 1.28 KiB to .text.unlikely!).
static BUSTER_B2_COLD_PMOST void wf_b2_soa_alloc_non_gpr(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                         const WfOptB2FuncOut* out, WfB2SoaRaState* rs,
                                                         WfB2SoaNonGprState* st, uint8_t rc, uint32_t v, uint32_t s,
                                                         uint32_t e, uint8_t hz, uint8_t pref, bool is_rm,
                                                         uint8_t* val_reg, uint32_t* spilled_v,
                                                         uint32_t* spilled_cnt)
{
    if (!st->inited)
    {
        st->v_xmm_end = _mm512_setzero_si512();
        for (uint32_t l = 0u; l < 16u; l += 1u)
        {
            st->xmm_val[l] = BUSTER_WF_IR_VAL_NONE;
        }
        memset(st->k_end, 0, sizeof(st->k_end));
        for (uint32_t l = 0u; l < 8u; l += 1u)
        {
            st->k_val[l] = BUSTER_WF_IR_VAL_NONE;
        }
        st->xmm_busy = 0u;
        st->k_busy = 0u;
        st->ever_xmm = 0u;
        st->ever_k = 0u;
        st->inited = true;
    }
    if (rc == WF_B2_RC_XMM)
    {
        if ((hz & 1u) != 0u)
        {
            if (!is_rm)
            {
                spilled_v[*spilled_cnt] = v;
                *spilled_cnt += 1u;
            }
        }
        else
        {
            const __mmask16 exp_m = _mm512_cmplt_epu32_mask(st->v_xmm_end, _mm512_set1_epi32((int)s));
            st->xmm_busy = (uint16_t)(st->xmm_busy & (uint16_t)(~exp_m));
            const uint16_t free_m = (uint16_t)(BUSTER_WF_B2_XMM_ALLOC_MASK & (uint16_t)(~st->xmm_busy));
            uint8_t lane = 0xFFu;
            if (free_m != 0u)
            {
                const uint32_t pbit =
                    (pref >= BUSTER_WF_B2_XMM_BASE && pref < BUSTER_WF_B2_XMM_BASE + 16u)
                        ? (UINT32_C(1) << (pref - BUSTER_WF_B2_XMM_BASE))
                        : 0u;
                const uint32_t pick = (free_m & pbit) != 0u ? pbit : (uint32_t)free_m;
                lane = (uint8_t)__builtin_ctz(pick);
            }
            else
            {
                if (__builtin_expect(!rs->weights_ready, 0))
                {
                    wf_b2_soa_ra_ensure_weights(sf, ctx, out, rs);
                }
                const uint32_t* const val_weight = rs->val_weight;
                const uint32_t wv = is_rm ? 0u : (val_weight[v] + 1u);
                uint32_t wt_arr[16] __attribute__((aligned(64)));
                BUSTER_B2_NOVEC
                for (uint32_t l = 0u; l < 16u; l += 1u)
                {
                    const uint32_t ov = st->xmm_val[l];
                    wt_arr[l] = wf_b2_soa_is_remat(sf, ov) ? 0u : (val_weight[ov] + 1u);
                }
                const __m512i v_mwt = _mm512_load_si512((const void*)wt_arr);
                const uint32_t min_w = _mm512_reduce_min_epu32(v_mwt);
                const __mmask16 min_m = _mm512_cmpeq_epi32_mask(v_mwt, _mm512_set1_epi32((int)min_w));
                const __m512i v_me = _mm512_maskz_mov_epi32(min_m, st->v_xmm_end);
                const uint32_t max_e = _mm512_reduce_max_epu32(v_me);
                const __mmask16 vic_m = _mm512_mask_cmpeq_epi32_mask(min_m, v_me, _mm512_set1_epi32((int)max_e));
                const uint8_t vl = (uint8_t)__builtin_ctz((uint32_t)vic_m);
                if (wv > min_w || (wv == min_w && e < max_e))
                {
                    const uint32_t ov = st->xmm_val[vl];
                    val_reg[ov] = BUSTER_WF_B2_REG_NONE;
                    if (!wf_b2_soa_is_remat(sf, ov))
                    {
                        spilled_v[*spilled_cnt] = ov;
                        *spilled_cnt += 1u;
                    }
                    lane = vl;
                }
            }
            if (lane < 16u)
            {
                const __mmask16 lm = (__mmask16)(1u << lane);
                st->xmm_busy |= (uint16_t)lm;
                st->ever_xmm |= (uint16_t)lm;
                st->v_xmm_end = _mm512_mask_set1_epi32(st->v_xmm_end, lm, (int)e);
                st->xmm_val[lane] = v;
                val_reg[v] = (uint8_t)(BUSTER_WF_B2_XMM_BASE + lane);
            }
            else if (!is_rm)
            {
                spilled_v[*spilled_cnt] = v;
                *spilled_cnt += 1u;
            }
        }
    }
    else if (rc == WF_B2_RC_K)
    {
        if ((hz & 1u) != 0u)
        {
            if (!is_rm)
            {
                spilled_v[*spilled_cnt] = v;
                *spilled_cnt += 1u;
            }
        }
        else
        {
            for (uint32_t l = 1u; l < 8u; l += 1u)
            {
                if (st->k_end[l] < s)
                {
                    st->k_busy = (uint16_t)(st->k_busy & (uint16_t)(~(1u << l)));
                }
            }
            const uint16_t free_m = (uint16_t)(BUSTER_WF_B2_K_ALLOC_MASK & (uint16_t)(~st->k_busy));
            if (free_m != 0u)
            {
                const uint8_t lane = (uint8_t)__builtin_ctz((uint32_t)free_m);
                st->k_busy |= (uint16_t)(1u << lane);
                st->ever_k |= (uint16_t)(1u << lane);
                st->k_end[lane] = e;
                st->k_val[lane] = v;
                val_reg[v] = (uint8_t)(BUSTER_WF_B2_KMASK_BASE + lane);
            }
            else if (!is_rm)
            {
                spilled_v[*spilled_cnt] = v;
                *spilled_cnt += 1u;
            }
        }
    }
}

// Outlined 16-lane in-register ZMM spill-slot coloring (skipped completely on 78.1% of SQLite functions!).
static BUSTER_B2_COLD uint16_t wf_b2_soa_color_spills(WfOptIrArena* arena, uint32_t lpos, uint32_t np,
                                                          const uint32_t* spilled_v, uint32_t spilled_cnt,
                                                          const uint32_t* val_start, const uint32_t* val_end,
                                                          const uint32_t* val_weight, uint16_t* val_slot)
{
    uint16_t spill_slots = 0u;
    uint32_t* const s_head = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)(lpos + 2u) * sizeof(uint32_t), 64u);
    uint32_t* const s_next = (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)np * sizeof(uint32_t), 64u);
    uint32_t* const extra_slot_end =
        (uint32_t*)wf_opt_ir_arena_alloc(arena, (size_t)(spilled_cnt + 16u) * sizeof(uint32_t), 64u);
    uint32_t* const slot_weight =
        (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)(spilled_cnt + 16u) * sizeof(uint32_t), 64u);
    if (s_head != NULL && s_next != NULL && extra_slot_end != NULL && slot_weight != NULL)
    {
        memset(s_head, 0xFF, (size_t)(lpos + 2u) * sizeof(uint32_t));
        for (uint32_t k = 0u; k < spilled_cnt; k += 1u)
        {
            const uint32_t v = spilled_v[k];
            const uint32_t stp = val_start[v];
            s_next[v] = s_head[stp];
            s_head[stp] = v;
        }
        __m512i v_fast_end = _mm512_set1_epi32(-1);
        for (uint32_t p = 0u; p < lpos; p += 1u)
        {
            for (uint32_t v = s_head[p]; v != UINT32_MAX; v = s_next[v])
            {
                const uint32_t s = val_start[v];
                const uint32_t e = val_end[v];
                uint16_t picked = BUSTER_WF_B2_SLOT_NONE;
                const uint32_t nfast = spill_slots < 16u ? spill_slots : 16u;
                if (nfast > 0u)
                {
                    const __mmask16 fmask = (nfast == 16u) ? (__mmask16)0xFFFFu : (__mmask16)((1u << nfast) - 1u);
                    const __mmask16 avail = _mm512_mask_cmplt_epu32_mask(fmask, v_fast_end, _mm512_set1_epi32((int)s));
                    if (avail != 0u)
                    {
                        picked = (uint16_t)__builtin_ctz((uint32_t)avail);
                        v_fast_end = _mm512_mask_set1_epi32(v_fast_end, (__mmask16)(1u << picked), (int)e);
                    }
                }
                if (picked == BUSTER_WF_B2_SLOT_NONE && spill_slots > 16u)
                {
                    for (uint32_t sl = 16u; sl < spill_slots; sl += 1u)
                    {
                        if (extra_slot_end[sl] < s)
                        {
                            picked = (uint16_t)sl;
                            extra_slot_end[sl] = e;
                            break;
                        }
                    }
                }
                if (picked == BUSTER_WF_B2_SLOT_NONE)
                {
                    picked = spill_slots;
                    if (picked < 16u)
                    {
                        v_fast_end = _mm512_mask_set1_epi32(v_fast_end, (__mmask16)(1u << picked), (int)e);
                    }
                    else
                    {
                        extra_slot_end[picked] = e;
                    }
                    spill_slots += 1u;
                }
                val_slot[v] = picked;
                slot_weight[picked] += val_weight[v];
            }
        }
        if (spill_slots > 8u)
        {
            uint16_t* const order = (uint16_t*)wf_opt_ir_arena_alloc(arena, (size_t)spill_slots * sizeof(uint16_t), 64u);
            uint16_t* const remap = (uint16_t*)wf_opt_ir_arena_alloc(arena, (size_t)spill_slots * sizeof(uint16_t), 64u);
            if (order != NULL && remap != NULL)
            {
                for (uint16_t sl = 0u; sl < spill_slots; sl += 1u)
                {
                    order[sl] = sl;
                }
                for (uint16_t i = 0u; i < 8u; i += 1u)
                {
                    uint16_t best = i;
                    for (uint16_t j = (uint16_t)(i + 1u); j < spill_slots; j += 1u)
                    {
                        if (slot_weight[order[j]] > slot_weight[order[best]])
                        {
                            best = j;
                        }
                    }
                    const uint16_t tmp = order[i];
                    order[i] = order[best];
                    order[best] = tmp;
                }
                for (uint16_t i = 0u; i < spill_slots; i += 1u)
                {
                    remap[order[i]] = i;
                }
                for (uint32_t k = 0u; k < spilled_cnt; k += 1u)
                {
                    val_slot[spilled_v[k]] = remap[val_slot[spilled_v[k]]];
                }
            }
        }
    }
    return spill_slots;
}

typedef struct WfB2SoaEmitCtx WfB2SoaEmitCtx;
struct WfB2SoaEmitCtx
{
    WfOptIrArena* arena;
    const WfOptSoAFunc* sf;
    const WfOptFunc* fn;
    const WfB2SoaCtx* ctx;
    const WfOptB2FuncOut* out;
    const uint8_t* val_reg;
    const uint32_t* val_end;
    const uint32_t* val_loc_u32;
    uint64_t* in_reg_xbb_bits;
    WfB2MopBuf* mbuf;
    uint32_t* reg_end_pos;
    uint64_t live_rmask;
    uint64_t ever_used_rmask;
    uint32_t cur_bb;
    uint32_t cur_moff;
    uint32_t synced_j; // UINT32_MAX until first scratch-needing slow mop in current block!
    uint16_t save_slot0;
    uint16_t save_slot1;
    bool in_reg_xbb_ready;
};

typedef struct WfB2SoaScratchState WfB2SoaScratchState;
struct WfB2SoaScratchState
{
    uint8_t saved_reg[3];
    uint8_t pad0;
    uint16_t saved_slot[3];
    uint16_t pad1;
    uint32_t saved_cnt;
    bool synced_now;
    bool expired_now;
};

static BUSTER_B2_OUTLINE void wf_b2_soa_emit_sync_rmask(WfB2SoaEmitCtx* ec, uint32_t j)
{
    const uint32_t ni = ec->sf->inst_count;
    if (ec->synced_j == UINT32_MAX)
    {
        if (!ec->in_reg_xbb_ready)
        {
            ec->in_reg_xbb_bits = wf_b2_soa_build_in_reg_xbb(ec->arena, ec->out, ec->val_reg);
            ec->in_reg_xbb_ready = true;
        }
        ec->live_rmask = wf_b2_soa_compute_bb_rmask(ec->fn, ec->out, ec->val_reg, ec->val_end, ec->in_reg_xbb_bits,
                                                    ec->reg_end_pos, ec->cur_bb);
        ec->synced_j = 0u;
    }
    const WfOptMop* const restrict vmops = ec->out->vmops + ec->cur_moff;
    const uint8_t* const restrict val_reg = ec->val_reg;
    const uint32_t* const restrict val_end = ec->val_end;
    uint32_t* const restrict reg_end_pos = ec->reg_end_pos;
    uint64_t rmask = ec->live_rmask;
    for (uint32_t k = ec->synced_j; k < j; k += 1u)
    {
        const WfOptMop* const km = &vmops[k];
        if (__builtin_expect(km->op == WF_MOP2_CALL_REL || km->op == WF_MOP2_CALL_IND, 0))
        {
            rmask &= (uint64_t)BUSTER_WF_B2_GPR_CALLEE_MASK;
        }
        const uint32_t kvd = km->v_dst;
        if (kvd < ni)
        {
            const uint8_t kr = val_reg[kvd];
            if (kr < BUSTER_WF_B2_PHYS_REG_COUNT)
            {
                rmask |= (UINT64_C(1) << kr);
                reg_end_pos[kr] = val_end[kvd];
            }
        }
    }
    ec->live_rmask = rmask;
    ec->synced_j = j;
}

// Cold shared SPILL_STORE helper (removes 3 duplicated SPILL_STORE blocks from emit_slow/emit_div/emit_call_slow!).
static BUSTER_B2_COLD void wf_b2_soa_emit_spill_store(WfB2SoaEmitCtx* ec, uint8_t mw, uint8_t src_r, uint32_t val,
                                                      uint16_t slot)
{
    WfOptPhysMop sp = { WF_MOP2_SPILL_STORE,
                        mw,
                        0u,
                        (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                  BUSTER_WF_PMOP_F_SPILL_STORE),
                        BUSTER_WF_B2_REG_NONE,
                        src_r,
                        BUSTER_WF_B2_REG_NONE,
                        BUSTER_WF_B2_REG_NONE,
                        wf_b2_slot_disp(slot, ec->ctx->static_alloca_bytes),
                        0 };
    WfOptPhysCert sc = { BUSTER_WF_IR_VAL_NONE, val, BUSTER_WF_IR_VAL_NONE, slot, WF_CERT_SPILL_STORE, 0u };
    wf_b2_emit_pmop(ec->mbuf, sp, sc);
}

// Cold scratch-register spill fallback (only when ALL 14 allocatable regs are live simultaneously!).
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_save_scratch(WfB2SoaEmitCtx* ec, uint32_t br, uint16_t am, uint64_t pinned,
                                                          WfB2SoaScratchState* ss)
{
    const uint16_t pb = (uint16_t)((pinned >> br) & 0xFFFFu);
    const uint16_t bm = (uint16_t)(am & (uint16_t)(~pb));
    const uint8_t tr = (uint8_t)(br + (uint32_t)__builtin_ctz((uint32_t)bm));
    if (ss->saved_cnt < 2u)
    {
        const uint16_t sslot = ss->saved_cnt == 0u ? ec->save_slot0 : ec->save_slot1;
        ss->saved_reg[ss->saved_cnt] = tr;
        ss->saved_slot[ss->saved_cnt] = sslot;
        ss->saved_cnt += 1u;
        WfOptPhysMop sp = { WF_MOP2_SPILL_STORE,
                            8u,
                            0u,
                            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                      BUSTER_WF_PMOP_F_SPILL_STORE),
                            BUSTER_WF_B2_REG_NONE,
                            tr,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            wf_b2_slot_disp(sslot, ec->ctx->static_alloca_bytes),
                            0 };
        WfOptPhysCert sc = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, sslot,
                             WF_CERT_SCRATCH_SAVE, 0u };
        wf_b2_emit_pmop(ec->mbuf, sp, sc);
    }
    return tr;
}

// Cold scratch-register restore loop (0% on SQLite/Lua; keeps saved_tmp cleanup out of hot emit_slow!).
static BUSTER_B2_COLD void wf_b2_soa_emit_restore_scratch(WfB2SoaEmitCtx* ec, const WfB2SoaScratchState* ss)
{
    BUSTER_B2_NOVEC
    for (uint32_t k = ss->saved_cnt; k > 0u; k -= 1u)
    {
        WfOptPhysMop rp = { WF_MOP2_RELOAD_LOAD,
                            8u,
                            0u,
                            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                      BUSTER_WF_PMOP_F_RELOAD_LOAD),
                            ss->saved_reg[k - 1u],
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            wf_b2_slot_disp(ss->saved_slot[k - 1u], ec->ctx->static_alloca_bytes),
                            0 };
        WfOptPhysCert rc2 = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                              ss->saved_slot[k - 1u], WF_CERT_SCRATCH_RESTORE, 0u };
        wf_b2_emit_pmop(ec->mbuf, rp, rc2);
    }
}

// Cold ZMM expire + save-scratch fallback when fm == 0 (0% on SQLite/Lua; zero ZMM/vzeroupper in emit_slow!).
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_pick_scratch_slow(WfB2SoaEmitCtx* ec, uint32_t pos, uint32_t br,
                                                               uint16_t am, uint64_t pinned, WfB2SoaScratchState* ss)
{
    uint16_t fm = 0u;
    if (!ss->expired_now)
    {
        const __m512i vpos = _mm512_set1_epi32((int)pos);
        const uint64_t gpr_live =
            (uint64_t)_mm512_cmpge_epu32_mask(_mm512_loadu_si512((const void*)(ec->reg_end_pos + 0)), vpos);
        uint64_t xmm_live = 0u;
        if ((ec->live_rmask & UINT64_C(0xFFFF0000)) != 0u)
        {
            xmm_live =
                (uint64_t)_mm512_cmpge_epu32_mask(_mm512_loadu_si512((const void*)(ec->reg_end_pos + 16)), vpos) << 16;
        }
        ec->live_rmask &= (gpr_live | xmm_live | UINT64_C(0xFF00000000));
        ss->expired_now = true;
        fm = (uint16_t)(am & (uint16_t)(~(((ec->live_rmask | pinned) >> br) & 0xFFFFu)));
    }
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(fm != 0u))
    {
        tr = (uint8_t)(br + (uint32_t)__builtin_ctz((uint32_t)fm));
    }
    else
    {
        tr = wf_b2_soa_emit_save_scratch(ec, br, am, pinned, ss);
    }
    return tr;
}

// Cold scratch fallback when every unused caller-saved register is taken (0.81% of vmops; shrinks emit_slow!).
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_pick_scratch_cold(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t rc,
                                                               uint32_t br, uint64_t pinned, WfB2SoaScratchState* ss)
{
    if (!ss->synced_now)
    {
        wf_b2_soa_emit_sync_rmask(ec, j);
        ss->synced_now = true;
    }
    const uint16_t am = rc == WF_B2_RC_XMM
                            ? BUSTER_WF_B2_XMM_ALLOC_MASK
                            : (rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK : BUSTER_WF_B2_GPR_ALLOC_MASK);
    const uint16_t fm = (uint16_t)(am & (uint16_t)(~(((ec->live_rmask | pinned) >> br) & 0xFFFFu)));
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(fm != 0u))
    {
        tr = (uint8_t)(br + (uint32_t)__builtin_ctz((uint32_t)fm));
    }
    else
    {
        tr = wf_b2_soa_emit_pick_scratch_slow(ec, pos, br, am, pinned, ss);
    }
    return tr;
}

// Unified lazy scratch-register picker: checks guaranteed-free unused caller-saved regs FIRST (skips sync_rmask!).
static inline uint8_t wf_b2_soa_emit_pick_scratch(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t rc,
                                                  uint64_t pinned, WfB2SoaScratchState* ss)
{
    const uint32_t br =
        rc == WF_B2_RC_XMM ? BUSTER_WF_B2_XMM_BASE : (rc == WF_B2_RC_K ? BUSTER_WF_B2_KMASK_BASE : 0u);
    const uint16_t free_am = rc == WF_B2_RC_XMM
                                 ? BUSTER_WF_B2_XMM_ALLOC_MASK
                                 : (rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK : BUSTER_WF_B2_GPR_CALLER_MASK);
    const uint16_t free_ever = (uint16_t)(free_am & (uint16_t)(~(((ec->ever_used_rmask | pinned) >> br) & 0xFFFFu)));
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(free_ever != 0u))
    {
        tr = (uint8_t)(br + (uint32_t)__builtin_ctz((uint32_t)free_ever));
    }
    else
    {
        tr = wf_b2_soa_emit_pick_scratch_cold(ec, j, pos, rc, br, pinned, ss);
    }
    return tr;
}

// Cold IDIV/UDIV/IREM/UREM emitter (shrinks wf_b2_soa_emit_slow ~1.8 KiB for L1I!).
static BUSTER_B2_COLD void wf_b2_soa_emit_div(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t mop, uint8_t mw,
                                              uint8_t ld, uint16_t sd_slot, uint8_t lr0, uint8_t lr1, uint32_t c_vd,
                                              uint32_t c_s0, uint32_t c_s1, uint64_t pinned, WfB2SoaScratchState* ss)
{
    if (lr1 == BUSTER_WF_B2_GPR_RAX || lr1 == BUSTER_WF_B2_GPR_RDX)
    {
        const uint8_t nr = wf_b2_soa_emit_pick_scratch(ec, j, pos, WF_B2_RC_GPR, pinned, ss);
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, nr, lr1, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
        WfOptPhysCert cc = { c_s1, c_s1, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR, 0u };
        wf_b2_emit_pmop(ec->mbuf, cp, cc);
        lr1 = nr;
    }
    if (lr0 != BUSTER_WF_B2_GPR_RAX)
    {
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, BUSTER_WF_B2_GPR_RAX, lr0, BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE, 0, 0 };
        WfOptPhysCert cc = { c_s0, c_s0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR, 0u };
        wf_b2_emit_pmop(ec->mbuf, cp, cc);
    }
    const uint8_t res_r =
        (mop == WF_MOP2_IREM || mop == WF_MOP2_UREM) ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX;
    WfOptPhysMop pm = { mop, mw, 0u, 0u, res_r, BUSTER_WF_B2_GPR_RAX, lr1, BUSTER_WF_B2_REG_NONE, 0, 0 };
    WfOptPhysCert pc = { c_vd, c_s0, c_s1, BUSTER_WF_B2_SLOT_NONE, WF_CERT_IDIV, 0u };
    wf_b2_emit_pmop(ec->mbuf, pm, pc);
    if (ld != BUSTER_WF_B2_REG_NONE && ld != res_r)
    {
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, ld, res_r, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
        WfOptPhysCert cc = { c_vd, c_vd, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR, 0u };
        wf_b2_emit_pmop(ec->mbuf, cp, cc);
    }
    else if (ld == BUSTER_WF_B2_REG_NONE && sd_slot != BUSTER_WF_B2_SLOT_NONE)
    {
        wf_b2_soa_emit_spill_store(ec, mw, res_r, c_vd, sd_slot);
    }
}

// Cold CALL_IND / spilled-ret CALL_REL emitter (shrinks wf_b2_soa_emit_slow L1I!).
static BUSTER_B2_COLD void wf_b2_soa_emit_call_slow(WfB2SoaEmitCtx* ec, uint8_t mop, uint8_t mw, uint32_t m_aux,
                                                    uint8_t ld, uint16_t sd_slot, uint8_t lr0, uint32_t c_vd,
                                                    uint32_t c_s0)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t ni = sf->inst_count;
    uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
    if (c_vd < ni)
    {
        const uint8_t drc = wf_b2_type_rclass(sf->ty[c_vd]);
        ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE
                                    : (drc == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 1u)
                                                         : (uint8_t)BUSTER_WF_B2_GPR_RAX);
    }
    WfOptPhysMop pm = { mop, mw, 0u, 0u, ret_r, lr0, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, (int32_t)m_aux };
    WfOptPhysCert pc = { c_vd, c_s0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_CALL, 0u };
    wf_b2_emit_pmop(ec->mbuf, pm, pc);
    if (c_vd < ni)
    {
        if (ld != BUSTER_WF_B2_REG_NONE && ld != ret_r)
        {
            WfOptPhysMop cp = { WF_MOP2_MOV_RR,        mw, 0u, 0u, ld, ret_r, BUSTER_WF_B2_REG_NONE,
                                BUSTER_WF_B2_REG_NONE, 0,  0 };
            WfOptPhysCert cc = { c_vd, c_vd, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR, 0u };
            wf_b2_emit_pmop(ec->mbuf, cp, cc);
        }
        else if (ld == BUSTER_WF_B2_REG_NONE && sd_slot != BUSTER_WF_B2_SLOT_NONE)
        {
            wf_b2_soa_emit_spill_store(ec, mw, ret_r, c_vd, sd_slot);
        }
    }
}

typedef struct WfB2SoaSpillFold WfB2SoaSpillFold;
struct WfB2SoaSpillFold
{
    uint32_t c_s0;
    uint32_t c_s1;
    int32_t pdisp;
    uint16_t s0_slot;
    uint16_t s1_slot;
    uint16_t folded_slot;
    uint8_t lr0;
    uint8_t lr1;
    uint8_t pflags;
    uint8_t ckind;
};

// Cold spilled-operand memory-folding probe (0.30% of vmops; shrinks wf_b2_soa_emit_slow L1I!).
static BUSTER_B2_COLD bool wf_b2_soa_emit_try_spill_fold(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t mfl,
                                                         WfB2SoaSpillFold* f)
{
    bool folded = false;
    const uint32_t ni = sf->inst_count;
    if (f->c_s1 < ni && f->lr1 == BUSTER_WF_B2_REG_NONE && f->s1_slot != BUSTER_WF_B2_SLOT_NONE &&
        !wf_b2_soa_is_remat(sf, f->c_s1))
    {
        folded = true;
        f->folded_slot = f->s1_slot;
        f->pflags |=
            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_FOLDED_SPILL);
        f->pdisp = wf_b2_slot_disp(f->folded_slot, ctx->static_alloca_bytes);
        f->ckind = WF_CERT_FOLDED_SPILL_SRC1;
    }
    else if ((mfl & BUSTER_WF_VMOP_F_COMMUT) != 0u && f->c_s0 < ni && f->lr0 == BUSTER_WF_B2_REG_NONE &&
             f->s0_slot != BUSTER_WF_B2_SLOT_NONE && !wf_b2_soa_is_remat(sf, f->c_s0))
    {
        const uint32_t tv = f->c_s0;
        f->c_s0 = f->c_s1;
        f->c_s1 = tv;
        const uint8_t tr = f->lr0;
        f->lr0 = f->lr1;
        f->lr1 = tr;
        const uint16_t ts = f->s0_slot;
        f->s0_slot = f->s1_slot;
        f->s1_slot = ts;
        folded = true;
        f->folded_slot = f->s1_slot;
        f->pflags |=
            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_FOLDED_SPILL);
        f->pdisp = wf_b2_slot_disp(f->folded_slot, ctx->static_alloca_bytes);
        f->ckind = WF_CERT_FOLDED_SPILL_SRC1;
    }
    return folded;
}

static BUSTER_B2_NOINLINE void wf_b2_soa_emit_slow(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, const WfOptMop* m,
                                                   uint32_t rd_loc, uint32_t r0_loc, uint32_t r1_loc, uint32_t r2_loc)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const WfOptFunc* const fn = ec->fn;
    const WfB2SoaCtx* const ctx = ec->ctx;
    const uint32_t ni = sf->inst_count;

    // Evicted or call-crossing remat def: skip dead def immediately (ZERO sync, ZERO rmask)!
    if (!(m->v_dst < ni && (rd_loc & UINT32_C(0x80000000)) != 0u && wf_b2_soa_is_remat(sf, m->v_dst)))
    {
        const uint8_t mop = m->op;
        const uint8_t mw = m->width;
        const uint8_t mcs = m->cc_scale;
        const uint8_t mfl = m->flags;

        const uint8_t ld = (uint8_t)(rd_loc & 0xFFu);
        const uint16_t sd_slot = (uint16_t)((rd_loc >> 8) & 0xFFFFu);
        uint8_t lr0 = (uint8_t)(r0_loc & 0xFFu);
        uint16_t s0_slot = (uint16_t)((r0_loc >> 8) & 0xFFFFu);
        uint8_t lr1 = (uint8_t)(r1_loc & 0xFFu);
        uint16_t s1_slot = (uint16_t)((r1_loc >> 8) & 0xFFFFu);
        uint8_t lr2 = (uint8_t)(r2_loc & 0xFFu);
        const uint16_t s2_slot = (uint16_t)((r2_loc >> 8) & 0xFFFFu);

        const uint32_t c_vd = m->v_dst < ni ? m->v_dst : BUSTER_WF_IR_VAL_NONE;
        uint32_t c_s0 = m->v_src0 < ni ? m->v_src0 : BUSTER_WF_IR_VAL_NONE;
        uint32_t c_s1 = m->v_src1 < ni ? m->v_src1 : BUSTER_WF_IR_VAL_NONE;
        const uint32_t c_s2 = m->v_src2 < ni ? m->v_src2 : BUSTER_WF_IR_VAL_NONE;

        WfB2SoaScratchState ss;
        ss.saved_cnt = 0u;
        ss.synced_now = false;
        ss.expired_now = false;
        uint64_t pinned = 0u;
        if (lr0 < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            pinned |= (UINT64_C(1) << lr0);
        }
        if (lr1 < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            pinned |= (UINT64_C(1) << lr1);
        }
        if (lr2 < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            pinned |= (UINT64_C(1) << lr2);
        }
        if (ld < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            pinned |= (UINT64_C(1) << ld);
        }
        const bool is_div = (mop == WF_MOP2_IDIV || mop == WF_MOP2_UDIV || mop == WF_MOP2_IREM || mop == WF_MOP2_UREM);
        const bool is_call = (mop == WF_MOP2_CALL_REL || mop == WF_MOP2_CALL_IND);
        if (is_div)
        {
            pinned |= (UINT64_C(1) << BUSTER_WF_B2_GPR_RAX) | (UINT64_C(1) << BUSTER_WF_B2_GPR_RDX);
        }
        else if (mop == WF_MOP2_ATOMIC_CAS)
        {
            pinned |= (UINT64_C(1) << BUSTER_WF_B2_GPR_RAX);
        }

        bool s1_folded_spill = false;
        uint16_t folded_slot = BUSTER_WF_B2_SLOT_NONE;
        uint8_t ckind = WF_CERT_NORMAL;
        uint8_t pflags = (uint8_t)(mfl & BUSTER_WF_PMOP_F_COPY_MASK);
        int32_t pdisp = m->disp;

        if (BUSTER_UNLIKELY((mfl & (BUSTER_WF_VMOP_F_SPILL_FOLD | BUSTER_WF_VMOP_F_HAS_MEM)) ==
                                BUSTER_WF_VMOP_F_SPILL_FOLD &&
                            !is_call && !is_div && mop != WF_MOP2_ATOMIC_CAS))
        {
            WfB2SoaSpillFold f;
            f.c_s0 = c_s0;
            f.c_s1 = c_s1;
            f.pdisp = pdisp;
            f.s0_slot = s0_slot;
            f.s1_slot = s1_slot;
            f.folded_slot = folded_slot;
            f.lr0 = lr0;
            f.lr1 = lr1;
            f.pflags = pflags;
            f.ckind = ckind;
            if (wf_b2_soa_emit_try_spill_fold(sf, ctx, mfl, &f))
            {
                s1_folded_spill = true;
                c_s0 = f.c_s0;
                c_s1 = f.c_s1;
                pdisp = f.pdisp;
                s0_slot = f.s0_slot;
                s1_slot = f.s1_slot;
                folded_slot = f.folded_slot;
                lr0 = f.lr0;
                lr1 = f.lr1;
                pflags = f.pflags;
                ckind = f.ckind;
            }
        }

        uint32_t sv_arr[3] = { c_s0, s1_folded_spill ? BUSTER_WF_IR_VAL_NONE : c_s1, c_s2 };
        uint8_t sr_arr[3] = { lr0, s1_folded_spill ? BUSTER_WF_B2_REG_NONE : lr1, lr2 };
        uint16_t ss_arr[3] = { s0_slot, s1_slot, s2_slot };
        BUSTER_B2_NOVEC
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            const uint32_t sv = sv_arr[k];
            if (sv < ni && sr_arr[k] == BUSTER_WF_B2_REG_NONE)
            {
                bool reused = false;
                BUSTER_B2_NOVEC
                for (uint32_t q = 0u; q < k; q += 1u)
                {
                    if (sv_arr[q] == sv && sr_arr[q] != BUSTER_WF_B2_REG_NONE)
                    {
                        sr_arr[k] = sr_arr[q];
                        reused = true;
                        break;
                    }
                }
                if (!reused)
                {
                    const uint8_t tr =
                        wf_b2_soa_emit_pick_scratch(ec, j, pos, wf_b2_type_rclass(sf->ty[sv]), pinned, &ss);
                    pinned |= (UINT64_C(1) << tr);
                    if (wf_b2_soa_is_remat(sf, sv))
                    {
                        wf_b2_emit_remat_to_reg(ec->mbuf, fn, ctx->alloca_off, sv, tr, false);
                    }
                    else
                    {
                        WfOptPhysMop rp = { WF_MOP2_RELOAD_LOAD,
                                            wf_b2_type_width(sf->ty[sv]),
                                            0u,
                                            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                                      BUSTER_WF_PMOP_F_RELOAD_LOAD),
                                            tr,
                                            BUSTER_WF_B2_REG_NONE,
                                            BUSTER_WF_B2_REG_NONE,
                                            BUSTER_WF_B2_REG_NONE,
                                            wf_b2_slot_disp(ss_arr[k], ctx->static_alloca_bytes),
                                            0 };
                        WfOptPhysCert rc2 = { sv, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, ss_arr[k],
                                              WF_CERT_RELOAD_LOAD, 0u };
                        wf_b2_emit_pmop(ec->mbuf, rp, rc2);
                    }
                    sr_arr[k] = tr;
                }
            }
        }
        lr0 = sr_arr[0];
        lr1 = sr_arr[1];
        lr2 = sr_arr[2];

        if (is_call)
        {
            wf_b2_soa_emit_call_slow(ec, mop, mw, m->aux, ld, sd_slot, lr0, c_vd, c_s0);
        }
        else if (is_div)
        {
            wf_b2_soa_emit_div(ec, j, pos, mop, mw, ld, sd_slot, lr0, lr1, c_vd, c_s0, c_s1, pinned, &ss);
        }
        else
        {
            uint8_t out_r = ld;
            bool need_dst_spill = false;
            if (c_vd < ni && ld == BUSTER_WF_B2_REG_NONE)
            {
                need_dst_spill = true;
                out_r = wf_b2_soa_emit_pick_scratch(ec, j, pos, wf_b2_type_rclass(sf->ty[c_vd]), pinned, &ss);
            }
            if ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u && c_vd < ni && c_s0 < ni)
            {
                if (out_r != lr0)
                {
                    WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, out_r, lr0, BUSTER_WF_B2_REG_NONE,
                                        BUSTER_WF_B2_REG_NONE, 0, 0 };
                    WfOptPhysCert cc = { c_s0, c_s0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR,
                                         0u };
                    wf_b2_emit_pmop(ec->mbuf, cp, cc);
                    lr0 = out_r;
                }
                if (ckind == WF_CERT_NORMAL)
                {
                    ckind = WF_CERT_TWO_ADDR;
                }
            }
            WfOptPhysMop pm = { mop, mw, mcs, pflags, out_r, lr0, lr1, lr2, pdisp, (int32_t)m->aux };
            WfOptPhysCert pc = { c_vd, c_s0, c_s1, folded_slot, ckind, 0u };
            wf_b2_emit_pmop(ec->mbuf, pm, pc);

            if (BUSTER_UNLIKELY(need_dst_spill && sd_slot != BUSTER_WF_B2_SLOT_NONE))
            {
                wf_b2_soa_emit_spill_store(ec, mw, out_r, c_vd, sd_slot);
            }
        }

        if (BUSTER_UNLIKELY(ss.saved_cnt > 0u))
        {
            wf_b2_soa_emit_restore_scratch(ec, &ss);
        }
    }
}

// Outlined certificate entry table builder (ONLY invoked when record_certs == true during --verify!).
static BUSTER_B2_COLD bool wf_b2_soa_record_bb_entries(WfOptIrArena* arena, const WfOptFunc* fn, WfOptB2FuncOut* out,
                                                       const uint8_t* val_reg, const uint16_t* val_slot)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    out->bb_entry_off = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    out->bb_entry_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(arena, (size_t)nb_nz * sizeof(uint32_t), 64u);
    uint32_t cap = nb * 2u + 64u;
    for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        if (b != 0u)
        {
            cap += fn->blocks[b].phi_count;
            if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
            {
                const uint64_t* const row = out->live_in_bits + (size_t)b * (size_t)out->live_in_stride_u64;
                for (uint32_t q = 0u; q < out->live_in_stride_u64; q += 1u)
                {
                    cap += (uint32_t)__builtin_popcountll(row[q]);
                }
            }
        }
    }
    out->bb_entries = (WfOptB2EntryLoc*)wf_opt_ir_arena_alloc(arena, (size_t)cap * sizeof(WfOptB2EntryLoc), 64u);
    if (out->bb_entry_off != NULL && out->bb_entry_cnt != NULL && out->bb_entries != NULL)
    {
        uint32_t cur = 0u;
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            out->bb_entry_off[b] = cur;
            if (b != 0u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
                {
                    if (wf_b2_bit_get(out->live_bits, i) && !wf_b2_ir_is_remat(fn, i) && cur < cap)
                    {
                        WfOptB2EntryLoc el;
                        el.val = i;
                        el.reg = val_reg[i];
                        el.pad0 = 0u;
                        el.slot = val_reg[i] == BUSTER_WF_B2_REG_NONE ? val_slot[i] : BUSTER_WF_B2_SLOT_NONE;
                        out->bb_entries[cur] = el;
                        cur += 1u;
                    }
                }
                if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
                {
                    const uint64_t* const row = out->live_in_bits + (size_t)b * (size_t)out->live_in_stride_u64;
                    for (uint32_t q = 0u; q < out->live_in_stride_u64; q += 1u)
                    {
                        uint64_t m = row[q];
                        while (m != 0u && cur < cap)
                        {
                            const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                            m &= m - 1u;
                            const uint32_t v = out->live_in_xbb_val[(q << 6) + bit];
                            if (val_reg[v] != BUSTER_WF_B2_REG_NONE || !wf_b2_ir_is_remat(fn, v))
                            {
                                WfOptB2EntryLoc el;
                                el.val = v;
                                el.reg = val_reg[v];
                                el.pad0 = 0u;
                                el.slot = val_reg[v] == BUSTER_WF_B2_REG_NONE ? val_slot[v] : BUSTER_WF_B2_SLOT_NONE;
                                out->bb_entries[cur] = el;
                                cur += 1u;
                            }
                        }
                    }
                }
            }
            out->bb_entry_cnt[b] = cur - out->bb_entry_off[b];
        }
        out->bb_entry_total = cur;
        ok = true;
    }
    return ok;
}

// Outlined multi-move / mem-to-mem parallel edge resolver (full -O3 in .text.unlikely., out of hot .text!).
static BUSTER_B2_OUTLINE void wf_b2_soa_resolve_edge_complex(WfOptIrArena* arena, WfB2MopBuf* ebuf, const WfOptFunc* fn,
                                                             const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                             const uint8_t* val_reg, WfB2ParCopy* copies, uint32_t nc,
                                                             WfB2ParCopy* remats, uint32_t nr, uint16_t spill_slots,
                                                             uint32_t succ, uint64_t** in_reg_xbb_bits,
                                                             bool* in_reg_xbb_ready, bool* have_rmask,
                                                             uint64_t* succ_rmask)
{
    bool need_rmask = (nc > 1u);
    for (uint32_t k = 0u; !need_rmask && k < nc; k += 1u)
    {
        if (copies[k].src_loc >= BUSTER_WF_B2_PHYS_REG_COUNT && copies[k].dst_loc >= BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            need_rmask = true;
        }
    }
    for (uint32_t k = 0u; !need_rmask && k < nr; k += 1u)
    {
        if (remats[k].dst_loc >= BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            need_rmask = true;
        }
    }
    if (need_rmask && !*have_rmask)
    {
        if (!*in_reg_xbb_ready)
        {
            *in_reg_xbb_bits = wf_b2_soa_build_in_reg_xbb(arena, out, val_reg);
            *in_reg_xbb_ready = true;
        }
        *succ_rmask = wf_b2_soa_compute_bb_rmask(fn, out, val_reg, NULL, *in_reg_xbb_bits, NULL, succ);
        *have_rmask = true;
    }
    wf_b2_resolve_parallel_edge(arena, ebuf, fn, ctx->alloca_off, copies, nc, remats, nr,
                                (uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + (uint32_t)spill_slots + 2u,
                                ctx->static_alloca_bytes, out->scratch_slot, *succ_rmask);
}

// Cold wide-predecessor (>2 succs, e.g. switch) and equal-target 2-succ (t0 == t1) edge index lookup.
static BUSTER_B2_COLD uint32_t wf_b2_soa_find_pred_edge_wide(const WfOptFunc* fn, uint32_t pred_bb, uint32_t succ,
                                                             uint32_t ord)
{
    const WfOptBlock* const pblk = &fn->blocks[pred_bb];
    uint32_t e = pblk->succ_off;
    for (uint32_t s = 0u; s < pblk->succ_count; s += 1u)
    {
        if (fn->succs[pblk->succ_off + s] == succ)
        {
            uint32_t s_ord = UINT32_MAX;
            (void)wf_opt_term_succ_at(fn, pred_bb, s, &s_ord);
            if (s_ord == ord)
            {
                e = pblk->succ_off + s;
                break;
            }
        }
    }
    return e;
}

typedef struct WfB2SoaEdgeHeap WfB2SoaEdgeHeap;
struct WfB2SoaEdgeHeap
{
    WfB2ParCopy* copies;
    WfB2ParCopy* remats;
    uint32_t* lphi;
    uint32_t* lphi_dloc;
    uint32_t cap;
};

// Cold >64-PHI scratch-buffer growth (0.13% of PHI blocks; removes 4 inlined arena alloc stubs from resolve_all_edges!).
static BUSTER_B2_COLD bool wf_b2_soa_edge_grow_bufs(WfOptIrArena* arena, WfB2SoaEdgeHeap* h, uint32_t pcnt)
{
    bool ok = true;
    if (pcnt > h->cap)
    {
        const uint32_t ncap = pcnt + 32u;
        h->copies = (WfB2ParCopy*)wf_b2_soa_alloc(arena, (size_t)ncap * sizeof(WfB2ParCopy));
        h->remats = (WfB2ParCopy*)wf_b2_soa_alloc(arena, (size_t)ncap * sizeof(WfB2ParCopy));
        h->lphi = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)ncap * sizeof(uint32_t));
        h->lphi_dloc = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)ncap * sizeof(uint32_t));
        if (h->copies == NULL || h->remats == NULL || h->lphi == NULL || h->lphi_dloc == NULL)
        {
            ok = false;
        }
        else
        {
            h->cap = ncap;
        }
    }
    return ok;
}

// Outlined minimal PHI-only parallel edge resolver (visits ONLY phi blocks, stack buffers for <=64 phis!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_resolve_all_edges(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                           const WfB2SoaCtx* ctx, WfOptB2FuncOut* out,
                                                           const uint8_t* restrict val_reg,
                                                           const uint16_t* restrict val_slot, uint16_t spill_slots,
                                                           uint32_t edge_cap)
{
    bool ok = true;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t phi_bb_cnt = ctx->phi_bb_count;
    const uint32_t* const restrict phi_rpo_blocks = ctx->phi_rpo_blocks;
    const uint32_t* const restrict rpo_num = out->rpo_num;
    const uint64_t* const restrict live_bits = out->live_bits;
    const uint8_t* const restrict sf_op = sf->op;
    const uint8_t* const restrict sf_ty = sf->ty;
    uint32_t* const restrict edge_mop_off = out->edge_mop_off;
    uint32_t* const restrict edge_mop_cnt = out->edge_mop_cnt;

    WfB2MopBuf ebuf;
    ebuf.mops = out->edge_mops;
    ebuf.certs = out->edge_certs;
    ebuf.count = 0u;
    ebuf.cap = edge_cap;
    ebuf.oom = false;

    WfB2ParCopy copies_stk[64];
    WfB2ParCopy remats_stk[64];
    uint32_t lphi_stk[64];
    uint32_t lphi_dloc_stk[64];
    WfB2SoaEdgeHeap heap;
    heap.cap = 0u;
    uint64_t* in_reg_xbb_bits = NULL;
    bool in_reg_xbb_ready = false;

    for (uint32_t pi_idx = 0u; pi_idx < phi_bb_cnt && !ebuf.oom && ok; pi_idx += 1u)
    {
        const uint32_t succ = phi_rpo_blocks[pi_idx];
        const WfOptBlock* const sblk = &fn->blocks[succ];
        const uint32_t pcnt = sblk->phi_count;
        WfB2ParCopy* copies = copies_stk;
        WfB2ParCopy* remats = remats_stk;
        uint32_t* lphi = lphi_stk;
        uint32_t* lphi_dloc = lphi_dloc_stk;
        if (BUSTER_UNLIKELY(pcnt > 64u))
        {
            if (!wf_b2_soa_edge_grow_bufs(arena, &heap, pcnt))
            {
                ok = false;
                break;
            }
            copies = heap.copies;
            remats = heap.remats;
            lphi = heap.lphi;
            lphi_dloc = heap.lphi_dloc;
        }

        // Pre-extract live PHIs + dst_loc ONCE per block (skips dead-PHI blocks & repeated bt across predecessors!).
        const uint32_t p0_inst = sblk->inst_off;
        const uint32_t p1_inst = p0_inst + pcnt;
        uint32_t nlphi = 0u;
        {
            const uint32_t w_lo = p0_inst >> 6;
            const uint32_t w_hi = (p1_inst - 1u) >> 6;
            BUSTER_B2_NOVEC
            for (uint32_t w = w_lo; w <= w_hi; w += 1u)
            {
                const uint32_t lo_b = (w == w_lo) ? (p0_inst & 63u) : 0u;
                const uint32_t hi_b = (w == w_hi) ? ((p1_inst - 1u) & 63u) : 63u;
                uint64_t m = live_bits[w] & ((UINT64_MAX >> (63u - hi_b)) & (UINT64_MAX << lo_b));
                BUSTER_B2_NOVEC
                while (m != 0u)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                    m &= m - 1u;
                    const uint32_t pi = (w << 6) + bit;
                    const uint8_t dreg = val_reg[pi];
                    lphi[nlphi] = pi;
                    lphi_dloc[nlphi] = dreg != BUSTER_WF_B2_REG_NONE
                                           ? (uint32_t)dreg
                                           : ((uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + val_slot[pi]);
                    nlphi += 1u;
                }
            }
        }
        if (nlphi == 0u)
        {
            continue;
        }

        bool have_rmask = false;
        uint64_t succ_rmask = 0u;
        const uint32_t poff = sblk->pred_off;
        const uint32_t npr = sblk->pred_count;

        for (uint32_t ord = 0u; ord < npr && !ebuf.oom; ord += 1u)
        {
            const uint32_t pred_bb = fn->preds[poff + ord];
            if (__builtin_expect(rpo_num[pred_bb] == UINT32_MAX, 0))
            {
                continue;
            }
            const WfOptBlock* const pblk = &fn->blocks[pred_bb];
            uint32_t e = pblk->succ_off;
            if (pblk->succ_count == 2u)
            {
                const uint32_t t0 = fn->succs[e];
                const uint32_t t1 = fn->succs[e + 1u];
                if (BUSTER_LIKELY(t0 != t1))
                {
                    e += (t1 == succ) ? 1u : 0u;
                }
                else
                {
                    e = wf_b2_soa_find_pred_edge_wide(fn, pred_bb, succ, ord);
                }
            }
            else if (__builtin_expect(pblk->succ_count > 2u, 0))
            {
                e = wf_b2_soa_find_pred_edge_wide(fn, pred_bb, succ, ord);
            }

            uint32_t nc = 0u;
            uint32_t nr = 0u;
            BUSTER_B2_NOVEC
            for (uint32_t li = 0u; li < nlphi; li += 1u)
            {
                const uint32_t pi = lphi[li];
                const uint32_t av = wf_b2_soa_phi_arg(sf, fn, pi, ord);
                if (av >= ni || sf_op[av] == WF_IR_OP_UNDEF)
                {
                    continue;
                }
                const uint32_t dst_loc = lphi_dloc[li];
                const uint8_t areg = val_reg[av];
                if (areg == BUSTER_WF_B2_REG_NONE && wf_b2_soa_is_remat(sf, av))
                {
                    remats[nr].dst_loc = dst_loc;
                    remats[nr].src_loc = UINT32_MAX;
                    remats[nr].dst_val = pi;
                    remats[nr].src_val = av;
                    remats[nr].width = wf_b2_type_width(sf_ty[pi]);
                    remats[nr].rclass = wf_b2_type_rclass(sf_ty[pi]);
                    remats[nr].done = 0u;
                    nr += 1u;
                }
                else
                {
                    const uint32_t src_loc = areg != BUSTER_WF_B2_REG_NONE
                                                 ? (uint32_t)areg
                                                 : ((uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + val_slot[av]);
                    if (src_loc != dst_loc)
                    {
                        copies[nc].dst_loc = dst_loc;
                        copies[nc].src_loc = src_loc;
                        copies[nc].dst_val = pi;
                        copies[nc].src_val = av;
                        copies[nc].width = wf_b2_type_width(sf_ty[pi]);
                        copies[nc].rclass = wf_b2_type_rclass(sf_ty[pi]);
                        copies[nc].done = 0u;
                        nc += 1u;
                    }
                }
            }
            if (nc > 0u || nr > 0u)
            {
                edge_mop_off[e] = ebuf.count;
                if (nc == 1u && nr == 0u &&
                    (copies[0].src_loc < BUSTER_WF_B2_PHYS_REG_COUNT ||
                     copies[0].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT))
                {
                    wf_b2_emit_edge_move_single(&ebuf, copies[0].dst_loc, copies[0].src_loc, copies[0].dst_val,
                                                copies[0].src_val, copies[0].width, copies[0].rclass,
                                                ctx->static_alloca_bytes, out->scratch_slot, 0u);
                }
                else if (nc == 0u && nr == 1u && remats[0].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    wf_b2_emit_remat_to_reg(&ebuf, fn, ctx->alloca_off, remats[0].src_val, (uint8_t)remats[0].dst_loc,
                                            true);
                }
                else
                {
                    wf_b2_soa_resolve_edge_complex(arena, &ebuf, fn, ctx, out, val_reg, copies, nc, remats, nr,
                                                   spill_slots, succ, &in_reg_xbb_bits, &in_reg_xbb_ready, &have_rmask,
                                                   &succ_rmask);
                }
                edge_mop_cnt[e] = ebuf.count - edge_mop_off[e];
            }
        }
    }
    out->edge_mop_count = ebuf.count;
    return ok && !ebuf.oom;
}

// Lazy loop-weighted use-count initializer (.text.unlikely. + preserve_most -> full -O3, out of hot .text!).
static BUSTER_B2_OUTLINE_PMOST void wf_b2_soa_ra_ensure_weights(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                const WfOptB2FuncOut* out, WfB2SoaRaState* rs)
{
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    uint32_t* const restrict val_weight = rs->val_weight;
    memcpy(val_weight, ctx->use_cnt, (size_t)ni * sizeof(uint32_t));
    const uint32_t rpo_cnt = out->rpo_count;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    const uint32_t* const restrict loop_depth = out->loop_depth;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    const WfOptMop* const restrict vmops = out->vmops;
    BUSTER_B2_NOVEC
    for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
    {
        const uint32_t b = rpo_order[ri];
        const uint32_t d = loop_depth[b];
        if (__builtin_expect(d > 0u, 0))
        {
            const uint32_t bw = (uint32_t)wf_b2_loop_weight(d);
            const WfOptMop* const m_begin = vmops + bb_vmop_off[b];
            const WfOptMop* const m_end = m_begin + bb_vmop_cnt[b];
            BUSTER_B2_NOVEC
            for (const WfOptMop* m = m_begin; m < m_end; m += 1)
            {
                val_weight[m->v_src0] += bw;
                val_weight[m->v_src1] += bw;
                val_weight[m->v_src2] += bw;
                val_weight[m->v_dst] += bw;
            }
        }
    }
    const uint32_t phi_bb_cnt = ctx->phi_bb_count;
    const uint32_t* const restrict phi_rpo_blocks = ctx->phi_rpo_blocks;
    const uint64_t* const restrict live_bits = out->live_bits;
    BUSTER_B2_NOVEC
    for (uint32_t pi_idx = 0u; pi_idx < phi_bb_cnt; pi_idx += 1u)
    {
        const uint32_t b = phi_rpo_blocks[pi_idx];
        const uint32_t d = loop_depth[b];
        if (d > 0u)
        {
            const uint32_t bw = (uint32_t)wf_b2_loop_weight(d);
            const WfOptBlock* const blk = &fn->blocks[b];
            BUSTER_B2_NOVEC
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
            {
                if (((live_bits[i >> 6] >> (i & 63u)) & UINT64_C(1)) != 0u)
                {
                    val_weight[i] += bw;
                }
            }
        }
    }
    rs->weights_ready = true;
}

// Outlined entry-block PARAM_IN preference helper (runs once/func; keeps scan_mops GPR frame zero-spill!).
static BUSTER_B2_NOINLINE void wf_b2_soa_ra_scan_params(const WfOptMop* m_begin, const WfOptMop* m_end,
                                                        const uint8_t* restrict sf_ty, uint8_t* restrict val_pref,
                                                        uint32_t ni)
{
    uint32_t gpr_param_i = 0u;
    uint32_t xmm_param_i = 0u;
    BUSTER_B2_NOVEC
    for (const WfOptMop* m = m_begin; m < m_end; m += 1)
    {
        if (m->op == WF_MOP2_PARAM_IN && m->v_dst < ni)
        {
            if (wf_b2_type_rclass(sf_ty[m->v_dst]) == WF_B2_RC_XMM)
            {
                if (xmm_param_i < 8u)
                {
                    val_pref[m->v_dst] = (uint8_t)(BUSTER_WF_B2_XMM_BASE + xmm_param_i);
                }
                xmm_param_i += 1u;
            }
            else
            {
                if (gpr_param_i < 6u)
                {
                    val_pref[m->v_dst] = wf_b2_sysv_gpr_args[gpr_param_i];
                }
                gpr_param_i += 1u;
            }
        }
    }
}

// Irreducible-CFG interval builder: rare by fn count (0.04% of SQLite fns) yet hot in cycles (sqlite3VdbeExec);
// section .text.unlikely. keeps it out of hot L1I while preserving full -O3 optimization & loop alignment!
static BUSTER_B2_OUTLINE bool wf_b2_soa_ra_build_irred(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                       const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                       WfB2SoaRaState* rs)
{
    bool sort_ok = true;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t M = out->vmop_count;
    const uint32_t lpos = (M << 1) + 2u;

    uint32_t* const restrict val_start = rs->val_start;
    uint32_t* const restrict val_end = rs->val_end;
    uint8_t* const restrict val_pref = rs->val_pref;
    uint32_t* const restrict haz_psum = rs->haz_psum;
    uint32_t* const restrict sorted_v = rs->sorted_v;
    uint32_t* const restrict sorted_s = rs->sorted_s;
    uint32_t* const restrict sorted_e = rs->sorted_e;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    const WfOptMop* const restrict vmops = out->vmops;
    const uint8_t* const restrict sf_ty = sf->ty;

    memset(val_start, 0xFF, (size_t)ni * sizeof(uint32_t));
    memset(val_end, 0, (size_t)(ni + 1u) * sizeof(uint32_t));

    // Flat VMOP scan in unified 2*k+2 coordinates (ZERO per-block loop overhead!).
    uint32_t haz_acc = 0u;
    for (uint32_t k = 0u; k < M; k += 1u)
    {
        const uint32_t p = (k << 1) + 2u;
        const WfOptMop* const m = &vmops[k];
        const uint8_t mop = m->op;
        const WfB2SoaMopInfo info = wf_b2_soa_mop_info[mop];
        haz_psum[k] = haz_acc;
        const uint32_t s0 = m->v_src0;
        const uint32_t vd = m->v_dst;
        val_end[s0] = p;
        val_end[m->v_src1] = p;
        val_end[m->v_src2] = p;
        val_start[vd] = p;
        val_end[vd] = p;
        val_pref[mop == WF_MOP2_ARG_MOV ? s0 : ni] = (uint8_t)m->aux;
        val_pref[(info.haz != 0u && vd < ni) ? vd : ni] = (uint8_t)(info.sp >> 8);
        haz_acc += info.haz;
        if (__builtin_expect(mop == WF_MOP2_RET && s0 < ni, 0))
        {
            val_pref[s0] = wf_b2_soa_ret_reg_lut[sf_ty[s0] & 31u];
        }
    }
    haz_psum[M] = haz_acc;
    if (out->rpo_count > 0u)
    {
        wf_b2_soa_ra_scan_params(vmops + bb_vmop_off[0], vmops + bb_vmop_off[0] + bb_vmop_cnt[0], sf_ty, val_pref, ni);
    }

    const uint32_t phi_bb_cnt = ctx->phi_bb_count;
    const uint32_t* const restrict phi_rpo_blocks = ctx->phi_rpo_blocks;
    BUSTER_B2_NOVEC
    for (uint32_t pi_idx = 0u; pi_idx < phi_bb_cnt; pi_idx += 1u)
    {
        const uint32_t b = phi_rpo_blocks[pi_idx];
        const WfOptBlock* const blk = &fn->blocks[b];
        const uint32_t p_lpos = (bb_vmop_off[b] << 1) + 1u;
        BUSTER_B2_NOVEC
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
        {
            if (wf_b2_bit_get(out->live_bits, i))
            {
                val_start[i] = p_lpos;
                val_end[i] = p_lpos > val_end[i] ? p_lpos : val_end[i];
            }
        }
    }

    if (nb > 1u)
    {
        if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
        {
            const uint32_t st = out->live_in_stride_u64;
            const uint32_t rpo_cnt = out->rpo_count;
            const uint32_t* const restrict rpo_order = out->rpo_order;
            const uint64_t* const restrict li_bits = out->live_in_bits;
            const uint32_t* const restrict xbb_val = out->live_in_xbb_val;
            uint64_t* const restrict rem_s = (uint64_t*)wf_b2_soa_alloc(arena, (size_t)st * sizeof(uint64_t));
            uint64_t* const restrict rem_e = (uint64_t*)wf_b2_soa_alloc(arena, (size_t)st * sizeof(uint64_t));
            if (rem_s != NULL && rem_e != NULL)
            {
                memset(rem_s, 0xFF, (size_t)st * sizeof(uint64_t));
                memset(rem_e, 0xFF, (size_t)st * sizeof(uint64_t));
                BUSTER_B2_NOVEC
                for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
                {
                    const uint32_t b = rpo_order[ri];
                    const uint32_t bs = (bb_vmop_off[b] << 1) + 1u;
                    const uint64_t* const row = li_bits + (size_t)b * (size_t)st;
                    BUSTER_B2_NOVEC
                    for (uint32_t q = 0u; q < st; q += 1u)
                    {
                        uint64_t hit = row[q] & rem_s[q];
                        if (hit != 0u)
                        {
                            rem_s[q] &= ~hit;
                            BUSTER_B2_NOVEC
                            while (hit != 0u)
                            {
                                const uint32_t bit = (uint32_t)__builtin_ctzll(hit);
                                hit &= hit - 1u;
                                const uint32_t v = xbb_val[(q << 6) + bit];
                                val_start[v] = bs < val_start[v] ? bs : val_start[v];
                            }
                        }
                    }
                }
                BUSTER_B2_NOVEC
                for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
                {
                    const uint32_t b = rpo_order[ri - 1u];
                    const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                    const uint64_t* const row = li_bits + (size_t)b * (size_t)st;
                    BUSTER_B2_NOVEC
                    for (uint32_t q = 0u; q < st; q += 1u)
                    {
                        uint64_t hit = row[q] & rem_e[q];
                        if (hit != 0u)
                        {
                            rem_e[q] &= ~hit;
                            BUSTER_B2_NOVEC
                            while (hit != 0u)
                            {
                                const uint32_t bit = (uint32_t)__builtin_ctzll(hit);
                                hit &= hit - 1u;
                                const uint32_t v = xbb_val[(q << 6) + bit];
                                val_end[v] = be > val_end[v] ? be : val_end[v];
                            }
                        }
                    }
                }
            }
            else
            {
                sort_ok = false;
            }
        }
        BUSTER_B2_NOVEC
        for (uint32_t pi_idx = 0u; pi_idx < phi_bb_cnt; pi_idx += 1u)
        {
            const uint32_t succ = phi_rpo_blocks[pi_idx];
            const WfOptBlock* const sblk = &fn->blocks[succ];
            BUSTER_B2_NOVEC
            for (uint32_t ord = 0u; ord < sblk->pred_count; ord += 1u)
            {
                const uint32_t pr = fn->preds[sblk->pred_off + ord];
                if (out->rpo_num[pr] == UINT32_MAX)
                {
                    continue;
                }
                const uint32_t bs = (bb_vmop_off[pr] << 1) + 1u;
                const uint32_t be = (bb_vmop_off[pr] + bb_vmop_cnt[pr]) << 1;
                BUSTER_B2_NOVEC
                for (uint32_t pi = sblk->inst_off; pi < sblk->inst_off + sblk->phi_count; pi += 1u)
                {
                    if (wf_b2_bit_get(out->live_bits, pi))
                    {
                        const uint32_t rv = wf_b2_soa_phi_arg(sf, fn, pi, ord);
                        if (rv < ni)
                        {
                            val_start[rv] = bs < val_start[rv] ? bs : val_start[rv];
                            val_end[rv] = be > val_end[rv] ? be : val_end[rv];
                        }
                    }
                }
            }
        }
    }

    uint32_t nv = 0u;
    uint32_t* const bucket_head = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)(lpos + 2u) * sizeof(uint32_t));
    uint32_t* const bucket_next = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)np * sizeof(uint32_t));
    if (bucket_head != NULL && bucket_next != NULL)
    {
        memset(bucket_head, 0xFF, (size_t)(lpos + 2u) * sizeof(uint32_t));
        BUSTER_B2_NOVEC
        for (uint32_t v = ni; v > 0u; v -= 1u)
        {
            const uint32_t id = v - 1u;
            if (val_start[id] < lpos && sf_ty[id] != WF_IR_TY_VOID && sf->op[id] != WF_IR_OP_UNDEF)
            {
                const uint32_t stp = val_start[id];
                bucket_next[id] = bucket_head[stp];
                bucket_head[stp] = id;
                nv += 1u;
            }
        }
        uint32_t si = 0u;
        BUSTER_B2_NOVEC
        for (uint32_t p = 0u; p < lpos; p += 1u)
        {
            for (uint32_t v = bucket_head[p]; v != UINT32_MAX; v = bucket_next[v])
            {
                sorted_v[si] = v;
                sorted_s[si] = p;
                sorted_e[si] = val_end[v];
                si += 1u;
            }
        }
    }
    else
    {
        sort_ok = false;
    }

    const uint32_t nv_pad = (nv + 15u) & ~15u;
    BUSTER_B2_NOVEC
    for (uint32_t k = nv; k < nv_pad; k += 1u)
    {
        sorted_v[k] = 0u;
        sorted_s[k] = 1u;
        sorted_e[k] = 1u;
    }
    rs->lpos = lpos;
    rs->haz_acc = haz_acc;
    rs->nv = nv;
    return sort_ok;
}

// Phase 1a: Unified Flat Chunked MOP Scanner for 100% of reducible functions!
// Runs uninterrupted across non-PHI blocks; folds CALL/IDIV/CAS/RET/UNDEF (7.5%) under ONE (sp & 0x0C) branch!
static BUSTER_B2_NOINLINE void wf_b2_soa_ra_scan_mops(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                      const WfOptB2FuncOut* out, WfB2SoaRaState* rs)
{
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t M = out->vmop_count;
    const uint32_t phi_bb_cnt = ctx->phi_bb_count;
    const uint8_t* const restrict sf_ty = sf->ty;
    const uint32_t* const restrict phi_rpo_blocks = ctx->phi_rpo_blocks;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    const uint64_t* const restrict live_bits = out->live_bits;
    const WfOptMop* const restrict vmops = out->vmops;

    uint32_t* const restrict val_end = rs->val_end;
    uint8_t* const restrict val_pref = rs->val_pref;
    uint32_t* const restrict haz_psum = rs->haz_psum;
    uint32_t* const restrict sorted_v = rs->sorted_v;
    uint32_t* const restrict sorted_s = rs->sorted_s;

    uint32_t haz_acc = 0u;
    uint32_t nv = 0u;
    uint32_t prev_k = 0u;
    uint32_t lpos = 0u;
    uint32_t* hp = haz_psum;

    for (uint32_t pi_idx = 0u; pi_idx <= phi_bb_cnt; pi_idx += 1u)
    {
        const uint32_t b_phi = pi_idx < phi_bb_cnt ? phi_rpo_blocks[pi_idx] : UINT32_MAX;
        const uint32_t end_k = pi_idx < phi_bb_cnt ? bb_vmop_off[b_phi] : M;
        const WfOptMop* const m_end = vmops + end_k;
        for (const WfOptMop* m = vmops + prev_k; m < m_end; m += 1)
        {
            lpos += 2u;
            *hp = haz_acc;
            hp += 1;

            const uint32_t s0 = m->v_src0;
            const uint32_t vd = m->v_dst;
            val_end[s0] = lpos;
            val_end[m->v_src1] = lpos;
            val_end[m->v_src2] = lpos;
            val_end[vd] = lpos;

            sorted_v[nv] = vd;
            sorted_s[nv] = lpos;
            nv += (uint32_t)(vd < ni);

            const uint8_t tag = wf_b2_soa_mop_scan_tag[m->op];
            if (__builtin_expect(tag != 0u, 0))
            {
                if (tag == 1u)
                {
                    val_pref[s0] = (uint8_t)m->aux;
                }
                else if (tag == 2u)
                {
                    const WfB2SoaMopInfo info = wf_b2_soa_mop_info[m->op];
                    if (vd < ni)
                    {
                        val_pref[vd] = (uint8_t)(info.sp >> 8);
                    }
                    haz_acc += info.haz;
                }
                else if (tag == 3u)
                {
                    if (s0 < ni)
                    {
                        val_pref[s0] = wf_b2_soa_ret_reg_lut[sf_ty[s0] & 31u];
                    }
                }
                else
                {
                    nv -= (uint32_t)(vd < ni);
                }
            }
        }
        prev_k = end_k;
        if (pi_idx < phi_bb_cnt)
        {
            const WfOptBlock* const blk = &fn->blocks[b_phi];
            const uint32_t p_lpos = lpos + 1u;
            BUSTER_B2_NOVEC
            for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
            {
                if (((live_bits[i >> 6] >> (i & 63u)) & UINT64_C(1)) != 0u)
                {
                    val_end[i] = p_lpos;
                    sorted_v[nv] = i;
                    sorted_s[nv] = p_lpos;
                    nv += 1u;
                }
            }
        }
    }
    *hp = haz_acc;
    if (out->rpo_count > 0u)
    {
        wf_b2_soa_ra_scan_params(vmops + bb_vmop_off[0], vmops + bb_vmop_off[0] + bb_vmop_cnt[0], sf_ty, val_pref, ni);
    }
    rs->lpos = (M << 1) + 2u;
    rs->haz_acc = haz_acc;
    rs->nv = nv;
}

// Cold wide (>64 xbb) live-in interval extension (<5% of functions; shrinks ra_build_intervals ~1.6 KiB!).
static BUSTER_B2_COLD void wf_b2_soa_ra_ext_livein_wide(WfOptIrArena* arena, const WfOptB2FuncOut* out,
                                                        uint32_t* restrict val_end)
{
    const uint32_t rpo_cnt = out->rpo_count;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    const uint64_t* const restrict li_bits = out->live_in_bits;
    const uint32_t* const restrict xbb_val = out->live_in_xbb_val;
    const uint32_t st = out->live_in_stride_u64;
    if (st == 8u)
    {
        __m512i v_rem = _mm512_set1_epi64(-1);
        for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
        {
            const uint32_t b = rpo_order[ri - 1u];
            const __m512i v_in = _mm512_load_si512((const void*)(li_bits + (size_t)b * 8u));
            const __m512i v_hit = _mm512_and_si512(v_in, v_rem);
            const __mmask8 hm = _mm512_test_epi64_mask(v_hit, v_hit);
            if (hm != 0u)
            {
                v_rem = _mm512_andnot_si512(v_hit, v_rem);
                uint64_t hwords[8] __attribute__((aligned(64)));
                _mm512_store_si512((void*)hwords, v_hit);
                const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                uint32_t qm = (uint32_t)hm;
                while (qm != 0u)
                {
                    const uint32_t q = (uint32_t)__builtin_ctz(qm);
                    qm &= qm - 1u;
                    uint64_t m = hwords[q];
                    while (m != 0u)
                    {
                        const uint32_t bit = (uint32_t)__builtin_ctzll(m);
                        m &= m - 1u;
                        const uint32_t v = xbb_val[(q << 6) + bit];
                        val_end[v] = be > val_end[v] ? be : val_end[v];
                    }
                }
            }
        }
    }
    else
    {
        uint64_t* const rem = (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)st * sizeof(uint64_t), 64u);
        if (rem != NULL)
        {
            memset(rem, 0xFF, (size_t)st * sizeof(uint64_t));
            for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
            {
                const uint32_t b = rpo_order[ri - 1u];
                const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                const uint64_t* const row = li_bits + (size_t)b * (size_t)st;
                for (uint32_t q = 0u; q < st; q += 1u)
                {
                    uint64_t hit = row[q] & rem[q];
                    if (hit != 0u)
                    {
                        rem[q] &= ~hit;
                        while (hit != 0u)
                        {
                            const uint32_t bit = (uint32_t)__builtin_ctzll(hit);
                            hit &= hit - 1u;
                            const uint32_t v = xbb_val[(q << 6) + bit];
                            val_end[v] = be > val_end[v] ? be : val_end[v];
                        }
                    }
                }
            }
        }
    }
}

// Cold multi-predecessor (!= 2 preds) PHI interval extension.
static BUSTER_B2_COLD void wf_b2_soa_ra_ext_phi_multi(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                      const WfOptBlock* sblk, const uint64_t* restrict live_bits,
                                                      const uint32_t* restrict rpo_num,
                                                      const uint32_t* restrict bb_vmop_off,
                                                      const uint32_t* restrict bb_vmop_cnt, uint32_t* restrict val_end)
{
    const uint32_t ni = sf->inst_count;
    const uint32_t p0_inst = sblk->inst_off;
    const uint32_t p1_inst = p0_inst + sblk->phi_count;
    const uint32_t* const restrict preds = fn->preds;
    for (uint32_t ord = 0u; ord < sblk->pred_count; ord += 1u)
    {
        const uint32_t pr = preds[sblk->pred_off + ord];
        if (rpo_num[pr] == UINT32_MAX)
        {
            continue;
        }
        const uint32_t be = (bb_vmop_off[pr] + bb_vmop_cnt[pr]) << 1;
        for (uint32_t pi = p0_inst; pi < p1_inst; pi += 1u)
        {
            if (((live_bits[pi >> 6] >> (pi & 63u)) & UINT64_C(1)) != 0u)
            {
                const uint32_t rv = wf_b2_soa_phi_arg(sf, fn, pi, ord);
                if (rv < ni && be > val_end[rv])
                {
                    val_end[rv] = be;
                }
            }
        }
    }
}

// Phase 1+1b+2: Reducible interval builder + reverse-RPO live-in & direct PHI-block-list extension!
static BUSTER_B2_NOINLINE bool wf_b2_soa_ra_build_intervals(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                            const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                            WfB2SoaRaState* rs)
{
    bool sort_ok = true;
    if (__builtin_expect(!rs->is_reducible, 0))
    {
        sort_ok = wf_b2_soa_ra_build_irred(arena, sf, ctx, out, rs);
    }
    else
    {
        wf_b2_soa_ra_scan_mops(sf, ctx, out, rs);

        const WfOptFunc* const fn = sf->base_fn;
        const uint32_t nb = fn->block_count;
        const uint32_t ni = sf->inst_count;
        const uint32_t nv = rs->nv;
        const uint32_t rpo_cnt = out->rpo_count;
        const uint32_t* const restrict rpo_order = out->rpo_order;
        const uint32_t* const restrict rpo_num = out->rpo_num;
        const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
        const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
        uint32_t* const restrict val_end = rs->val_end;
        uint32_t* const restrict sorted_v = rs->sorted_v;
        uint32_t* const restrict sorted_s = rs->sorted_s;
        uint32_t* const restrict sorted_e = rs->sorted_e;

        // 1b. Reverse-RPO Single-Touch Bitset Live-In Extension + Direct phi_rpo_blocks PHI Extension!
        if (nb > 1u)
        {
            if (out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
            {
                if (__builtin_expect(out->live_in_stride_u64 == 1u, 1))
                {
                    const uint64_t* const restrict li_bits = out->live_in_bits;
                    const uint32_t* const restrict xbb_val = out->live_in_xbb_val;
                    uint64_t rem = ~UINT64_C(0);
                    for (uint32_t ri = rpo_cnt; ri > 0u && rem != 0u; ri -= 1u)
                    {
                        const uint32_t b = rpo_order[ri - 1u];
                        uint64_t hit = li_bits[b] & rem;
                        if (hit != 0u)
                        {
                            rem &= ~hit;
                            const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                            BUSTER_B2_NOUNROLL
                            while (hit != 0u)
                            {
                                const uint32_t bit = (uint32_t)__builtin_ctzll(hit);
                                hit &= hit - 1u;
                                const uint32_t v = xbb_val[bit];
                                val_end[v] = be > val_end[v] ? be : val_end[v];
                            }
                        }
                    }
                }
                else
                {
                    wf_b2_soa_ra_ext_livein_wide(arena, out, val_end);
                }
            }

            const uint32_t phi_bb_cnt = ctx->phi_bb_count;
            if (phi_bb_cnt > 0u)
            {
                const uint32_t* const restrict phi_rpo_blocks = ctx->phi_rpo_blocks;
                const uint64_t* const restrict live_bits = out->live_bits;
                const uint8_t* const restrict sf_op = sf->op;
                const uint32_t* const restrict sf_op0 = sf->op0;
                const uint32_t* const restrict sf_op1 = sf->op1;
                const uint64_t* const restrict sf_imm = sf->imm_u64;
                const uint32_t* const restrict preds = fn->preds;
                const uint32_t* const restrict phi_args = fn->phi_args;
                BUSTER_B2_NOVEC
                for (uint32_t pi_idx = 0u; pi_idx < phi_bb_cnt; pi_idx += 1u)
                {
                    const uint32_t succ = phi_rpo_blocks[pi_idx];
                    const WfOptBlock* const sblk = &fn->blocks[succ];
                    if (__builtin_expect(sblk->pred_count == 2u, 1))
                    {
                        const uint32_t p0_inst = sblk->inst_off;
                        const uint32_t p1_inst = p0_inst + sblk->phi_count;
                        const uint32_t pr0 = preds[sblk->pred_off + 0u];
                        const uint32_t pr1 = preds[sblk->pred_off + 1u];
                        const uint32_t e0 = rpo_num[pr0] != UINT32_MAX ? ((bb_vmop_off[pr0] + bb_vmop_cnt[pr0]) << 1) : 0u;
                        const uint32_t e1 = rpo_num[pr1] != UINT32_MAX ? ((bb_vmop_off[pr1] + bb_vmop_cnt[pr1]) << 1) : 0u;
                        BUSTER_B2_NOVEC
                        for (uint32_t pi = p0_inst; pi < p1_inst; pi += 1u)
                        {
                            if (((live_bits[pi >> 6] >> (pi & 63u)) & UINT64_C(1)) != 0u)
                            {
                                uint32_t v0 = ni;
                                uint32_t v1 = ni;
                                if (__builtin_expect(sf_op[pi] == WF_IR_OP_PHI2, 1))
                                {
                                    v0 = sf_op0[pi];
                                    v1 = sf_op1[pi];
                                }
                                else
                                {
                                    const uint32_t off = wf_ir_aux_lo(sf_imm[pi]);
                                    const uint32_t cnt = wf_ir_aux_hi(sf_imm[pi]);
                                    v0 = cnt > 0u ? phi_args[off + 0u] : ni;
                                    v1 = cnt > 1u ? phi_args[off + 1u] : ni;
                                }
                                const uint32_t v0_i = v0 < ni ? v0 : ni;
                                const uint32_t v1_i = v1 < ni ? v1 : ni;
                                val_end[v0_i] = e0 > val_end[v0_i] ? e0 : val_end[v0_i];
                                val_end[v1_i] = e1 > val_end[v1_i] ? e1 : val_end[v1_i];
                            }
                        }
                    }
                    else
                    {
                        wf_b2_soa_ra_ext_phi_multi(sf, fn, sblk, live_bits, rpo_num, bb_vmop_off, bb_vmop_cnt, val_end);
                    }
                }
            }
        }

        const uint32_t nv_pad = (nv + 15u) & ~15u;
        BUSTER_B2_NOVEC
        for (uint32_t k = nv; k < nv_pad; k += 1u)
        {
            sorted_v[k] = 0u;
            sorted_s[k] = 1u;
        }
        for (uint32_t k = 0u; k < nv_pad; k += 16u)
        {
            const __m512i vv = _mm512_load_si512((const void*)(sorted_v + k));
            _mm512_store_si512((void*)(sorted_e + k), _mm512_i32gather_epi32(vv, (const void*)val_end, 4));
        }
        BUSTER_B2_NOVEC
        for (uint32_t k = nv; k < nv_pad; k += 1u)
        {
            sorted_e[k] = 1u;
        }
    }
    return sort_ok;
}

// Phase 2b: 100% branchless 16-wide AVX-512 hazard interval gather over 2*k+2 coords (haz_psum[vs>>1], haz_psum[(ve-1)>>1]!).
static BUSTER_B2_NOINLINE void wf_b2_soa_ra_scan_hazards(const uint32_t* restrict sorted_s,
                                                         const uint32_t* restrict sorted_e,
                                                         const uint32_t* restrict haz_psum, uint8_t* restrict haz_flags,
                                                         uint32_t nv)
{
    const uint32_t nv_pad = (nv + 15u) & ~15u;
    const __m512i v_one = _mm512_set1_epi32(1);
    const __m512i v_mcall = _mm512_set1_epi32(0x0000FFFF);
    const __m512i v_mdiv = _mm512_set1_epi32(0x00FF0000);
    const __m512i v_mcas = _mm512_set1_epi32((int)0xFF000000u);
    const __m128i v_b1 = _mm_set1_epi8(1);
    const __m128i v_b2 = _mm_set1_epi8(2);
    const __m128i v_b4 = _mm_set1_epi8(4);
    BUSTER_B2_NOUNROLL
    for (uint32_t k = 0u; k < nv_pad; k += 16u)
    {
        const __m512i vs = _mm512_load_si512((const void*)(sorted_s + k));
        const __m512i ve = _mm512_load_si512((const void*)(sorted_e + k));
        const __mmask16 gt = _mm512_cmpgt_epu32_mask(ve, vs);
        const __m512i s_idx = _mm512_srli_epi32(vs, 1);
        const __m512i e_idx = _mm512_srli_epi32(_mm512_sub_epi32(_mm512_max_epu32(ve, v_one), v_one), 1);
        const __m512i hs = _mm512_i32gather_epi32(s_idx, (const void*)haz_psum, 4);
        const __m512i he = _mm512_i32gather_epi32(e_idx, (const void*)haz_psum, 4);
        const __m512i hd = _mm512_sub_epi32(he, hs);
        const __mmask16 mc = gt & _mm512_test_epi32_mask(hd, v_mcall);
        const __mmask16 md = gt & _mm512_test_epi32_mask(hd, v_mdiv);
        const __mmask16 ma = gt & _mm512_test_epi32_mask(hd, v_mcas);
        const __m128i vb = _mm_or_si128(_mm_or_si128(_mm_maskz_mov_epi8(mc, v_b1), _mm_maskz_mov_epi8(md, v_b2)),
                                        _mm_maskz_mov_epi8(ma, v_b4));
        _mm_storeu_si128((__m128i*)(haz_flags + k), vb);
    }
}

// Cold >4096-interval zero-hazard fallback (0% on SQLite/Lua; keeps memset stub out of ra_alloc!).
static BUSTER_B2_COLD void wf_b2_soa_ra_zero_haz_flags(uint8_t* haz_flags, uint32_t nv)
{
    memset(haz_flags, 0, (size_t)nv);
}

// Outlined spill-slot coloring & reducible start-map rebuild (skipped on 78.9% of SQLite fns; full -O3 in .text.unlikely.!).
static BUSTER_B2_OUTLINE bool wf_b2_soa_ra_finish_spills(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                         const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                         WfB2SoaRaState* rs, const uint32_t* spilled_v,
                                                         uint32_t spilled_cnt, uint16_t* out_spill_slots)
{
    bool ok = false;
    if (BUSTER_UNLIKELY(!rs->weights_ready))
    {
        wf_b2_soa_ra_ensure_weights(sf, ctx, out, rs);
    }
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t nv = rs->nv;
    uint32_t* val_start = rs->val_start;
    if (rs->is_reducible)
    {
        val_start = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)(np + 1u) * sizeof(uint32_t));
        if (val_start != NULL)
        {
            const uint32_t* const restrict sorted_v = rs->sorted_v;
            const uint32_t* const restrict sorted_s = rs->sorted_s;
            uint32_t k = 0u;
            for (; k + 4u <= nv; k += 4u)
            {
                val_start[sorted_v[k + 0u]] = sorted_s[k + 0u];
                val_start[sorted_v[k + 1u]] = sorted_s[k + 1u];
                val_start[sorted_v[k + 2u]] = sorted_s[k + 2u];
                val_start[sorted_v[k + 3u]] = sorted_s[k + 3u];
            }
            for (; k < nv; k += 1u)
            {
                val_start[sorted_v[k]] = sorted_s[k];
            }
        }
    }
    if (val_start != NULL)
    {
        const uint32_t ni_pad16 = (ni + 15u) & ~15u;
        memset(rs->val_slot, 0xFF, (size_t)(ni_pad16 + 1u) * sizeof(uint16_t));
        *out_spill_slots = wf_b2_soa_color_spills(arena, rs->lpos, np, spilled_v, spilled_cnt, val_start, rs->val_end,
                                                  rs->val_weight, rs->val_slot);
        ok = true;
    }
    return ok;
}

// Phase 3: Zero-spill in-register 16-lane ZMM linear-scan allocator (LAZY loop weights, returns ever_used_rmask!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_ra_alloc(WfOptIrArena* arena, const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                  const WfOptB2FuncOut* out, WfB2SoaRaState* rs,
                                                  uint32_t* out_spilled_cnt, uint16_t* out_spill_slots,
                                                  uint16_t* out_callee_mask, uint64_t* out_ever_rmask)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t nv = rs->nv;
    const bool has_phis = (ctx->total_phi_count > 0u);

    const uint32_t* const restrict sorted_v = rs->sorted_v;
    const uint32_t* const restrict sorted_s = rs->sorted_s;
    const uint32_t* const restrict sorted_e = rs->sorted_e;
    const uint8_t* const restrict val_pref = rs->val_pref;
    const uint32_t* const restrict val_end = rs->val_end;
    const WfOptMop* const restrict vmops = out->vmops;
    const uint8_t* const restrict sf_op = sf->op;
    const uint8_t* const restrict sf_ty = sf->ty;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint64_t* const restrict phi_bits = ctx->phi_bits;
    uint8_t* const restrict val_reg = rs->val_reg;

    const uint8_t* restrict haz_flags = wf_b2_soa_zero4k;
    if (rs->haz_acc != 0u)
    {
        wf_b2_soa_ra_scan_hazards(sorted_s, sorted_e, rs->haz_psum, rs->haz_flags, nv);
        haz_flags = rs->haz_flags;
    }
    else if (BUSTER_UNLIKELY(nv > 4096u))
    {
        wf_b2_soa_ra_zero_haz_flags(rs->haz_flags, nv);
        haz_flags = rs->haz_flags;
    }

    uint32_t* const restrict spilled_v = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)(nv + 16u) * sizeof(uint32_t));
    if (spilled_v != NULL)
    {
        __m512i v_gpr_end = _mm512_setzero_si512();
        uint32_t gpr_val[16];
        uint32_t gpr_busy = 0u;
        uint32_t ever_gpr = 0u;
        WfB2SoaNonGprState non_gpr;
        non_gpr.inited = false;
        uint32_t spilled_cnt = 0u;

        for (uint32_t idx = 0u; idx < nv; idx += 1u)
        {
            const uint32_t v = sorted_v[idx];
            const uint32_t s = sorted_s[idx];
            const uint32_t e = sorted_e[idx];
            const uint8_t hz = haz_flags[idx];
            const uint8_t rtag = wf_b2_soa_op_remat_lut[sf_op[v]];
            const uint32_t is_rm =
                __builtin_expect(rtag < 2u, 1) ? (uint32_t)rtag : (uint32_t)(sf_op0[v] == BUSTER_WF_IR_VAL_NONE);
            if (__builtin_expect((is_rm & (uint32_t)hz) != 0u, 0))
            {
                continue;
            }
            const uint8_t rc = wf_b2_type_rclass(sf_ty[v]);
            uint8_t pref = val_pref[v];
            // A two-address op's result takes its first operand's register where that operand dies at the op (#5680),
            // which reads it before the write: the copy into a fresh register goes. A use and a def at one op share a
            // position, and a register frees only past its value's end, so without the tie every such result paid a
            // copy (22.7% of luaV_execute's ops). A value starting at an even s = 2k + 2 is vmops[k]'s result (phis
            // and live-in starts are odd); an operand whose interval ends at s holds its lane unless evicted, which
            // clears its val_reg. A live-out or phi-argument extension ends an interval at its block's end, the
            // position of the block's last op, so there the operand may still be live: no tie at a block's last op.
            uint32_t tie_m = 0u;
            const uint32_t k = (s >> 1) - 1u;
            if (__builtin_expect((s & 1u) == 0u && (vmops[k].flags & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u, 0))
            {
                const uint32_t tv = vmops[k].v_src0;
                if (vmops[k].v_dst == v && tv < ni && val_end[tv] == s)
                {
                    const uint32_t b = ctx->inst_bb[v];
                    const bool inside = k >= out->bb_vmop_off[b] && k + 1u < out->bb_vmop_off[b] + out->bb_vmop_cnt[b];
                    const uint8_t tl = val_reg[tv];
                    tie_m = (inside && tl < 16u) ? (UINT32_C(1) << tl) : 0u;
                }
            }
            if (__builtin_expect(has_phis && (((phi_bits[v >> 6] >> (v & 63u)) & UINT64_C(1)) != 0u), 0))
            {
                if (pref == BUSTER_WF_B2_REG_NONE)
                {
                    const uint32_t a0 =
                        sf_op[v] == WF_IR_OP_PHI2 ? sf_op0[v] : fn->phi_args[wf_ir_aux_lo(sf->imm_u64[v])];
                    if (a0 < ni && val_reg[a0] != BUSTER_WF_B2_REG_NONE)
                    {
                        pref = val_reg[a0];
                    }
                }
            }

            if (__builtin_expect(rc == WF_B2_RC_GPR, 1))
            {
                const __mmask16 exp_m = _mm512_cmplt_epu32_mask(v_gpr_end, _mm512_set1_epi32((int)s));
                gpr_busy &= ~(uint32_t)exp_m;

                const uint32_t allowed = (uint32_t)wf_b2_soa_gpr_allowed_lut[hz & 7u];
                const uint32_t free_m = allowed & ~gpr_busy;
                uint8_t lane = 0xFFu;
                if (__builtin_expect((tie_m & allowed) != 0u, 0))
                {
                    lane = (uint8_t)__builtin_ctz(tie_m);
                }
                else if (__builtin_expect(free_m != 0u, 1))
                {
                    const uint32_t pbit = pref < 16u ? (UINT32_C(1) << (pref & 15u)) : 0u;
                    const uint32_t pok = free_m & pbit;
                    // CALLEE_MASK and CALLER_MASK are disjoint, so when (hz & 1) != 0, cm == 0 automatically!
                    const uint32_t cm = free_m & BUSTER_WF_B2_GPR_CALLER_MASK;
                    const uint32_t pick = pok != 0u ? pok : (cm != 0u ? cm : free_m);
                    lane = (uint8_t)__builtin_ctz(pick);
                }
                else
                {
                    if (BUSTER_UNLIKELY(!rs->weights_ready))
                    {
                        wf_b2_soa_ra_ensure_weights(sf, ctx, out, rs);
                    }
                    const uint32_t wv = is_rm != 0u ? 0u : (rs->val_weight[v] + 1u);
                    lane = wf_b2_soa_evict_gpr(sf, v_gpr_end, gpr_val, rs->val_weight, (uint16_t)allowed, e, wv,
                                               val_reg, spilled_v, &spilled_cnt);
                }
                if (__builtin_expect(lane < 16u, 1))
                {
                    const uint32_t lm = UINT32_C(1) << lane;
                    gpr_busy |= lm;
                    ever_gpr |= lm;
                    v_gpr_end = _mm512_mask_set1_epi32(v_gpr_end, (__mmask16)lm, (int)e);
                    gpr_val[lane] = v;
                    val_reg[v] = lane;
                }
                else if (is_rm == 0u)
                {
                    spilled_v[spilled_cnt] = v;
                    spilled_cnt += 1u;
                }
            }
            else
            {
                wf_b2_soa_alloc_non_gpr(sf, ctx, out, rs, &non_gpr, rc, v, s, e, hz, pref, is_rm != 0u, val_reg,
                                        spilled_v, &spilled_cnt);
            }
        }

        uint16_t spill_slots = 0u;
        ok = true;
        if (BUSTER_UNLIKELY(spilled_cnt > 0u))
        {
            ok = wf_b2_soa_ra_finish_spills(arena, sf, ctx, out, rs, spilled_v, spilled_cnt, &spill_slots);
        }
        *out_spilled_cnt = spilled_cnt;
        *out_spill_slots = spill_slots;
        *out_callee_mask = (uint16_t)(ever_gpr & BUSTER_WF_B2_GPR_CALLEE_MASK);
        *out_ever_rmask = (uint64_t)ever_gpr |
                          (non_gpr.inited ? (((uint64_t)non_gpr.ever_xmm << 16) | ((uint64_t)non_gpr.ever_k << 32))
                                          : UINT64_C(0));
    }
    return ok;
}

// Outlined non-fast emitter for CALL_REL, PARAM_IN, MOV_UNDEF, spilled ops, and TWO_ADDR conflicts.
static BUSTER_B2_NOINLINE WfOptPhysMop* wf_b2_soa_emit_nonfast(WfB2SoaEmitCtx* ec, const WfOptMop* m, uint32_t j,
                                                            uint32_t head, uint32_t sp_raw, WfOptPhysMop* pm_p)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t ni = sf->inst_count;
    const uint32_t* const restrict val_loc_u32 = ec->val_loc_u32;
    const uint32_t vd = m->v_dst;
    const uint32_t rd_loc = val_loc_u32[vd];
    const uint32_t mop = head & 0xFFu;
    const uint32_t sp = sp_raw & 3u;

    if (sp == 2u)
    {
        // MOV_UNDEF: emit nothing.
    }
    else if (mop == WF_MOP2_CALL_REL && (vd >= ni || rd_loc < BUSTER_WF_B2_PHYS_REG_COUNT))
    {
        uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
        if (vd < ni)
        {
            const uint8_t drc = wf_b2_type_rclass(sf->ty[vd]);
            ret_r = drc == WF_B2_RC_XMM
                        ? (uint8_t)BUSTER_WF_B2_XMM_BASE
                        : (drc == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 1u) : (uint8_t)BUSTER_WF_B2_GPR_RAX);
        }
        const uint64_t lo = (uint64_t)WF_MOP2_CALL_REL | (uint64_t)(head & 0xFF00u) | ((uint64_t)ret_r << 32) |
                            UINT64_C(0xFFFFFF0000000000);
        const uint64_t hi = (uint64_t)m->aux << 32;
        memcpy(pm_p, &lo, 8u);
        memcpy((uint8_t*)pm_p + 8u, &hi, 8u);
        pm_p += 1;
        if (vd < ni && (uint8_t)rd_loc != ret_r)
        {
            const uint64_t clo = (uint64_t)WF_MOP2_MOV_RR | (uint64_t)(head & 0xFF00u) |
                                 ((uint64_t)(uint8_t)rd_loc << 32) | ((uint64_t)ret_r << 40) |
                                 UINT64_C(0xFFFF000000000000);
            const uint64_t chi = 0u;
            memcpy(pm_p, &clo, 8u);
            memcpy((uint8_t*)pm_p + 8u, &chi, 8u);
            pm_p += 1;
        }
    }
    else if (sp == 3u)
    {
        const uint64_t lo = (uint64_t)WF_MOP2_PARAM_IN | (uint64_t)(head & 0xFF00u) |
                            ((uint64_t)(uint8_t)rd_loc << 32) | UINT64_C(0xFFFFFF0000000000);
        const uint64_t hi = 0u;
        memcpy(pm_p, &lo, 8u);
        memcpy((uint8_t*)pm_p + 8u, &hi, 8u);
        pm_p += 1;
    }
    else
    {
        WfOptPhysMop* const pm_arr = ec->mbuf->mops;
        const uint32_t pos = ((ec->cur_moff + j) << 1) + 2u;
        ec->mbuf->count = (uint32_t)(pm_p - pm_arr);
        wf_b2_soa_emit_slow(ec, j, pos, m, rd_loc, val_loc_u32[m->v_src0], val_loc_u32[m->v_src1],
                            val_loc_u32[m->v_src2]);
        pm_p = pm_arr + ec->mbuf->count;
    }
    return pm_p;
}

// Phase 6a: Tiny, ZERO-SPILL pointer-loop !record_certs Fast Emitter (128 B 1-byte LUT + ever_used_rmask!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_ra_emit_fast(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                      const WfB2SoaCtx* ctx, WfOptB2FuncOut* out,
                                                      const WfB2SoaRaState* rs, const uint32_t* restrict val_loc_u32,
                                                      uint16_t spill_slots, uint32_t pmop_cap,
                                                      uint64_t ever_used_rmask)
{
    const uint32_t rpo_cnt = out->rpo_count;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    const WfOptMop* const restrict vmops = out->vmops;
    WfOptPhysMop* const restrict pm_arr = out->pmops;
    uint32_t* const restrict bb_pmop_off = out->bb_pmop_off;
    uint32_t* const restrict bb_pmop_cnt = out->bb_pmop_cnt;

    WfB2MopBuf mbuf;
    mbuf.mops = pm_arr;
    mbuf.certs = NULL;
    mbuf.count = 0u;
    mbuf.cap = pmop_cap;
    mbuf.oom = false;

    uint32_t reg_end_pos[BUSTER_WF_B2_PHYS_REG_COUNT] __attribute__((aligned(64)));
    WfB2SoaEmitCtx ec;
    ec.arena = arena;
    ec.sf = sf;
    ec.fn = sf->base_fn;
    ec.ctx = ctx;
    ec.out = out;
    ec.val_reg = rs->val_reg;
    ec.val_end = rs->val_end;
    ec.val_loc_u32 = val_loc_u32;
    ec.in_reg_xbb_bits = NULL;
    ec.in_reg_xbb_ready = false;
    ec.mbuf = &mbuf;
    ec.reg_end_pos = reg_end_pos;
    ec.live_rmask = 0u;
    ec.ever_used_rmask = ever_used_rmask;
    ec.save_slot0 = spill_slots;
    ec.save_slot1 = (uint16_t)(spill_slots + 1u);

    WfOptPhysMop* pm_p = pm_arr;
    for (uint32_t ri = 0u; ri < rpo_cnt && !mbuf.oom; ri += 1u)
    {
        const uint32_t b = rpo_order[ri];
        const uint32_t moff = bb_vmop_off[b];
        const uint32_t mcnt = bb_vmop_cnt[b];
        const uint32_t start_c = (uint32_t)(pm_p - pm_arr);
        bb_pmop_off[b] = start_c;
        ec.cur_bb = b;
        ec.cur_moff = moff;
        ec.synced_j = UINT32_MAX;

        if (__builtin_expect(start_c + mcnt * 3u + 8u <= pmop_cap, 1))
        {
            const WfOptMop* const m_base = vmops + moff;
            const WfOptMop* const m_end = m_base + mcnt;
            for (const WfOptMop* m = m_base; m < m_end; m += 1)
            {
                uint32_t head = 0u;
                memcpy(&head, m, 4u);
                const uint32_t sp_raw = (uint32_t)(int32_t)wf_b2_soa_mop_emit_sp[head & 0xFFu];
                const uint32_t rd_loc = val_loc_u32[m->v_dst];
                uint32_t r0_loc = val_loc_u32[m->v_src0];
                const uint32_t r1_loc = val_loc_u32[m->v_src1];
                const uint32_t r2_loc = val_loc_u32[m->v_src2];

                // Single sign-bit check tests ALL 5 fast-path predicates at once (sp==0 && rd,r0,r1,r2 in-reg)!
                if (__builtin_expect((int32_t)(sp_raw | rd_loc | r0_loc | r1_loc | r2_loc) >= 0, 1))
                {
                    if (__builtin_expect((head & ((uint32_t)BUSTER_WF_VMOP_F_TWO_ADDR << 24)) != 0u, 0))
                    {
                        if (rd_loc != r0_loc)
                        {
                            if (__builtin_expect(rd_loc == r1_loc || rd_loc == r2_loc, 0))
                            {
                                pm_p = wf_b2_soa_emit_nonfast(&ec, m, (uint32_t)(m - m_base), head, sp_raw, pm_p);
                                if (__builtin_expect(mbuf.oom, 0))
                                {
                                    break;
                                }
                                continue;
                            }
                            const uint64_t clo = (uint64_t)WF_MOP2_MOV_RR | (uint64_t)(head & 0xFF00u) |
                                                 ((uint64_t)rd_loc << 32) | ((uint64_t)r0_loc << 40) |
                                                 UINT64_C(0xFFFF000000000000);
                            const uint64_t chi = 0u;
                            memcpy(pm_p, &clo, 8u);
                            memcpy((uint8_t*)pm_p + 8u, &chi, 8u);
                            pm_p += 1;
                            r0_loc = rd_loc;
                        }
                    }
                    const uint32_t regs = rd_loc | (r0_loc << 8) | (r1_loc << 16) | (r2_loc << 24);
                    const uint64_t lo = (uint64_t)(head & UINT32_C(0x0FFFFFFF)) | ((uint64_t)regs << 32);
                    uint64_t hi = 0u;
                    memcpy(&hi, &m->disp, 8u);
                    memcpy(pm_p, &lo, 8u);
                    memcpy((uint8_t*)pm_p + 8u, &hi, 8u);
                    pm_p += 1;
                }
                else
                {
                    if (sp_raw == 0u && (rd_loc & UINT32_C(0x40000000)) != 0u)
                    {
                        continue;
                    }
                    pm_p = wf_b2_soa_emit_nonfast(&ec, m, (uint32_t)(m - m_base), head, sp_raw, pm_p);
                    if (__builtin_expect(mbuf.oom, 0))
                    {
                        break;
                    }
                }
            }
            mbuf.count = (uint32_t)(pm_p - pm_arr);
        }
        else
        {
            mbuf.oom = true;
        }
        bb_pmop_cnt[b] = mbuf.count - start_c;
    }
    out->pmop_count = mbuf.count;
    return !mbuf.oom;
}

// Phase 6b: Cold certificate-recording emitter (--verify only; bit-identical PhysMop stream!).
static BUSTER_B2_COLD bool wf_b2_soa_ra_emit_certs(WfOptIrArena* arena, const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                   WfOptB2FuncOut* out, const WfB2SoaRaState* rs,
                                                   const uint32_t* val_loc_u32, uint16_t spill_slots, uint32_t pmop_cap,
                                                   uint64_t ever_used_rmask)
{
    const uint32_t ni = sf->inst_count;
    const WfOptMop* const vmops = out->vmops;

    WfB2MopBuf mbuf;
    mbuf.mops = out->pmops;
    mbuf.certs = out->pcerts;
    mbuf.count = 0u;
    mbuf.cap = pmop_cap;
    mbuf.oom = false;

    uint32_t reg_end_pos[BUSTER_WF_B2_PHYS_REG_COUNT] __attribute__((aligned(64)));
    WfB2SoaEmitCtx ec;
    ec.arena = arena;
    ec.sf = sf;
    ec.fn = sf->base_fn;
    ec.ctx = ctx;
    ec.out = out;
    ec.val_reg = rs->val_reg;
    ec.val_end = rs->val_end;
    ec.val_loc_u32 = val_loc_u32;
    ec.in_reg_xbb_bits = NULL;
    ec.in_reg_xbb_ready = false;
    ec.mbuf = &mbuf;
    ec.reg_end_pos = reg_end_pos;
    ec.live_rmask = 0u;
    ec.ever_used_rmask = ever_used_rmask;
    ec.save_slot0 = spill_slots;
    ec.save_slot1 = (uint16_t)(spill_slots + 1u);

    for (uint32_t ri = 0u; ri < out->rpo_count && !mbuf.oom; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        const uint32_t moff = out->bb_vmop_off[b];
        const uint32_t mcnt = out->bb_vmop_cnt[b];
        out->bb_pmop_off[b] = mbuf.count;
        ec.cur_bb = b;
        ec.cur_moff = moff;
        ec.synced_j = UINT32_MAX;

        for (uint32_t j = 0u; j < mcnt && !mbuf.oom; j += 1u)
        {
            const WfOptMop* const m = &vmops[moff + j];
            const uint8_t mop = m->op;
            const uint8_t sp = (uint8_t)(wf_b2_soa_mop_info[mop].sp & 3u);
            const uint32_t vd = m->v_dst;
            const uint32_t rd_loc = val_loc_u32[vd];
            const uint32_t r0_loc = val_loc_u32[m->v_src0];
            const uint32_t r1_loc = val_loc_u32[m->v_src1];
            const uint32_t r2_loc = val_loc_u32[m->v_src2];
            const uint8_t mfl = m->flags;
            const uint8_t ld = (uint8_t)(rd_loc & 0xFFu);
            uint8_t lr0 = (uint8_t)(r0_loc & 0xFFu);
            const uint8_t lr1 = (uint8_t)(r1_loc & 0xFFu);
            const uint8_t lr2 = (uint8_t)(r2_loc & 0xFFu);

            if (sp == 0u && (((rd_loc | r0_loc | r1_loc | r2_loc) & UINT32_C(0x80000000)) == 0u) &&
                ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) == 0u || vd >= ni || ld == lr0 || (ld != lr1 && ld != lr2)))
            {
                uint8_t ckind = WF_CERT_NORMAL;
                if ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u && vd < ni && m->v_src0 < ni)
                {
                    if (ld != lr0)
                    {
                        WfOptPhysMop cp = { WF_MOP2_MOV_RR, m->width, 0u, 0u, ld, lr0, BUSTER_WF_B2_REG_NONE,
                                            BUSTER_WF_B2_REG_NONE, 0, 0 };
                        WfOptPhysCert cc = { m->v_src0, m->v_src0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE,
                                             WF_CERT_COPY_RR, 0u };
                        wf_b2_emit_pmop(&mbuf, cp, cc);
                        lr0 = ld;
                    }
                    ckind = WF_CERT_TWO_ADDR;
                }
                WfOptPhysMop pm = { mop, m->width, m->cc_scale, (uint8_t)(mfl & BUSTER_WF_PMOP_F_COPY_MASK), ld, lr0,
                                    lr1, lr2, m->disp, (int32_t)m->aux };
                WfOptPhysCert pc = { vd < ni ? vd : BUSTER_WF_IR_VAL_NONE,
                                     m->v_src0 < ni ? m->v_src0 : BUSTER_WF_IR_VAL_NONE,
                                     m->v_src1 < ni ? m->v_src1 : BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, ckind,
                                     0u };
                wf_b2_emit_pmop(&mbuf, pm, pc);
            }
            else if (sp == 2u || (sp == 0u && (rd_loc & UINT32_C(0x40000000)) != 0u))
            {
                continue;
            }
            else if (mop == WF_MOP2_CALL_REL && (vd >= ni || ld < BUSTER_WF_B2_PHYS_REG_COUNT))
            {
                uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
                if (vd < ni)
                {
                    const uint8_t drc = wf_b2_type_rclass(sf->ty[vd]);
                    ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE
                                                : (drc == WF_B2_RC_K ? (uint8_t)(BUSTER_WF_B2_KMASK_BASE + 1u)
                                                                     : (uint8_t)BUSTER_WF_B2_GPR_RAX);
                }
                WfOptPhysMop pm = { WF_MOP2_CALL_REL, m->width, 0u, 0u, ret_r, BUSTER_WF_B2_REG_NONE,
                                    BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, (int32_t)m->aux };
                WfOptPhysCert pc = { vd < ni ? vd : BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                     BUSTER_WF_B2_SLOT_NONE, WF_CERT_CALL, 0u };
                wf_b2_emit_pmop(&mbuf, pm, pc);
                if (vd < ni && ld != ret_r)
                {
                    WfOptPhysMop cp = { WF_MOP2_MOV_RR, m->width, 0u, 0u, ld, ret_r, BUSTER_WF_B2_REG_NONE,
                                        BUSTER_WF_B2_REG_NONE, 0, 0 };
                    WfOptPhysCert cc = { vd, vd, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_B2_SLOT_NONE, WF_CERT_COPY_RR, 0u };
                    wf_b2_emit_pmop(&mbuf, cp, cc);
                }
            }
            else if (sp == 3u)
            {
                const uint16_t sd_slot = (uint16_t)((rd_loc >> 8) & 0xFFFFu);
                WfOptPhysMop pm = { WF_MOP2_PARAM_IN, m->width, 0u, 0u, ld, BUSTER_WF_B2_REG_NONE,
                                    BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
                WfOptPhysCert pc = { vd, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                     ld == BUSTER_WF_B2_REG_NONE ? sd_slot : BUSTER_WF_B2_SLOT_NONE, WF_CERT_PARAM,
                                     0u };
                wf_b2_emit_pmop(&mbuf, pm, pc);
            }
            else
            {
                wf_b2_soa_emit_slow(&ec, j, ((moff + j) << 1) + 2u, m, rd_loc, r0_loc, r1_loc, r2_loc);
            }
        }
        out->bb_pmop_cnt[b] = mbuf.count - out->bb_pmop_off[b];
    }
    out->pmop_count = mbuf.count;
    return !mbuf.oom;
}

// Outlined 16-wide AVX-512 val_loc_u32 packer for functions with spills (21.1% of SQLite fns; full -O3 in .text.unlikely.!).
static BUSTER_B2_OUTLINE void wf_b2_soa_ra_pack_spilled_locs(const uint8_t* restrict val_reg,
                                                             const uint16_t* restrict val_slot,
                                                             uint32_t* restrict val_loc_u32, uint32_t ni)
{
    const __m512i v_255 = _mm512_set1_epi32(255);
    const __m512i v_remat = _mm512_set1_epi32((int)UINT32_C(0xC0FFFFFF));
    const __m512i v_sp_base = _mm512_set1_epi32((int)UINT32_C(0x800000FF));
    const __m512i v_slot_none = _mm512_set1_epi32(0xFFFF);
    BUSTER_B2_NOUNROLL
    for (uint32_t v = 0u; v < ni; v += 16u)
    {
        const __m512i vr = _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(val_reg + v)));
        const __mmask16 is_none = _mm512_cmpeq_epi32_mask(vr, v_255);
        const __m512i vslot = _mm512_cvtepu16_epi32(_mm256_loadu_si256((const __m256i*)(val_slot + v)));
        const __mmask16 is_remat = _mm512_mask_cmpeq_epi32_mask(is_none, vslot, v_slot_none);
        const __m512i v_sp = _mm512_or_si512(_mm512_slli_epi32(vslot, 8), v_sp_base);
        const __m512i v_loc = _mm512_mask_blend_epi32(is_none, vr, v_sp);
        _mm512_store_si512((void*)(val_loc_u32 + v), _mm512_mask_mov_epi32(v_loc, is_remat, v_remat));
    }
}

static BUSTER_B2_NOINLINE bool wf_b2_soa_ra(WfOptB2Work* work, const WfOptSoAFunc* sf, WfOptB2FuncOut* out,
                                            const WfB2SoaCtx* ctx, bool record_certs)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t M = out->vmop_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint32_t ne_nz = fn->succ_count == 0u ? 1u : fn->succ_count;

    WfB2SoaRaState rs;
    memset(&rs, 0, sizeof(rs));
    rs.is_reducible = (fn->flags & BUSTER_WF_IR_FN_HAS_IRREDUCIBLE) == 0u;
    const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
    const uint32_t total_phi_in = fn->phi_arg_count + ctx->total_phi_count * 2u;
    rs.total_phi_in = total_phi_in;
    const uint32_t pmop_cap = M * 4u + nb * 4u + 128u;
    const uint32_t edge_cap = total_phi_in * 4u + fn->succ_count * 4u + 256u;

    // Single bulk arena slab (ZERO bb_start_pos/bb_end_pos arrays, half-size haz_psum[M+4]!).
    const size_t sz_ve = wf_b2_soa_align64((size_t)(np + 1u) * sizeof(uint32_t));
    const size_t sz_hf = wf_b2_soa_align64((size_t)(np + 16u));
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_ne4 = wf_b2_soa_align64((size_t)ne_nz * sizeof(uint32_t));
    const bool zero_ve = (nb > 1u);
    const bool zero_bb = (out->rpo_count < nb);
    const size_t sz_zero = sz_ne4 * 2u + (zero_bb ? sz_nb4 * 2u : 0u) + (zero_ve ? sz_ve : 0u);

    const size_t sz_vs = rs.is_reducible ? 0u : sz_ve;
    const size_t sz_vw = is_acyc ? 0u : wf_b2_soa_align64((size_t)(np + 32u) * sizeof(uint32_t));
    const size_t sz_np1 = wf_b2_soa_align64((size_t)(np + 1u));
    const size_t sz_np2 = wf_b2_soa_align64((size_t)(np + 1u) * sizeof(uint16_t));
    const size_t sz_hp = wf_b2_soa_align64((size_t)(M + 4u) * sizeof(uint32_t));
    const size_t sz_sv = wf_b2_soa_align64((size_t)(np + 16u) * sizeof(uint32_t));
    const size_t sz_pm = wf_b2_soa_align64((size_t)pmop_cap * sizeof(WfOptPhysMop));
    const size_t sz_pc = record_certs ? wf_b2_soa_align64((size_t)pmop_cap * sizeof(WfOptPhysCert)) : 0u;
    const size_t sz_em = wf_b2_soa_align64((size_t)edge_cap * sizeof(WfOptPhysMop));
    const size_t sz_ec = record_certs ? wf_b2_soa_align64((size_t)edge_cap * sizeof(WfOptPhysCert)) : 0u;

    const size_t total_slab = sz_ne4 * 2u + sz_nb4 * 2u + sz_ve * 2u + sz_hf + sz_vs + sz_vw + sz_np1 * 2u + sz_np2 +
                              sz_hp + sz_sv * 3u + sz_pm + sz_pc + sz_em + sz_ec;
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(&work->arena, total_slab);

    if (slab != NULL)
    {
        size_t off = 0u;
        out->edge_mop_off = (uint32_t*)(slab + off);
        off += sz_ne4;
        out->edge_mop_cnt = (uint32_t*)(slab + off);
        off += sz_ne4;
        if (zero_bb)
        {
            out->bb_pmop_off = (uint32_t*)(slab + off);
            off += sz_nb4;
            out->bb_pmop_cnt = (uint32_t*)(slab + off);
            off += sz_nb4;
        }
        if (zero_ve)
        {
            rs.val_end = (uint32_t*)(slab + off);
            off += sz_ve;
        }
        memset(slab, 0, sz_zero);

        if (!zero_bb)
        {
            out->bb_pmop_off = (uint32_t*)(slab + off);
            off += sz_nb4;
            out->bb_pmop_cnt = (uint32_t*)(slab + off);
            off += sz_nb4;
        }
        if (!zero_ve)
        {
            rs.val_end = (uint32_t*)(slab + off);
            off += sz_ve;
        }
        rs.haz_flags = slab + off;
        off += sz_hf;

        rs.val_start = rs.is_reducible ? NULL : (uint32_t*)(slab + off);
        off += sz_vs;
        if (is_acyc)
        {
            rs.val_weight = ctx->use_cnt;
            rs.weights_ready = true;
        }
        else
        {
            rs.val_weight = (uint32_t*)(slab + off);
            off += sz_vw;
            rs.weights_ready = false;
        }
        rs.val_pref = slab + off;
        off += sz_np1;
        rs.val_reg = slab + off;
        off += sz_np1;
        rs.val_slot = (uint16_t*)(slab + off);
        off += sz_np2;
        rs.haz_psum = (uint32_t*)(slab + off);
        off += sz_hp;
        rs.sorted_v = (uint32_t*)(slab + off);
        off += sz_sv;
        rs.sorted_s = (uint32_t*)(slab + off);
        off += sz_sv;
        rs.sorted_e = (uint32_t*)(slab + off);
        off += sz_sv;
        uint32_t* const restrict val_loc_u32 = (uint32_t*)(slab + off);
        off += sz_ve;
        out->pmops = (WfOptPhysMop*)(slab + off);
        off += sz_pm;
        out->pcerts = record_certs ? (WfOptPhysCert*)(slab + off) : NULL;
        off += sz_pc;
        out->edge_mops = (WfOptPhysMop*)(slab + off);
        off += sz_em;
        out->edge_certs = record_certs ? (WfOptPhysCert*)(slab + off) : NULL;

        // Single contiguous 0xFF memset initializes BOTH val_pref and val_reg!
        memset(rs.val_pref, 0xFF, sz_np1 * 2u);
        uint32_t spilled_cnt = 0u;
        uint16_t spill_slots = 0u;
        uint16_t callee_mask = 0u;
        uint64_t ever_rmask = 0u;
        if (wf_b2_soa_ra_build_intervals(&work->arena, sf, ctx, out, &rs) &&
            wf_b2_soa_ra_alloc(&work->arena, sf, ctx, out, &rs, &spilled_cnt, &spill_slots, &callee_mask, &ever_rmask))
        {
            out->spill_slot_count = spill_slots;
            out->scratch_slot = spill_slots;
            out->callee_saved_mask = callee_mask;
            out->frame_bytes = ((ctx->static_alloca_bytes + 15u) & ~15u) + ((uint32_t)spill_slots + 2u) * 16u;

            bool entries_ok = true;
            if (__builtin_expect(record_certs, 0))
            {
                entries_ok = wf_b2_soa_record_bb_entries(&work->arena, fn, out, rs.val_reg, rs.val_slot);
            }

            if (entries_ok)
            {
                // 16-wide AVX-512 val_loc_u32 pack (no unroll + cold spilled packer -> keeps wf_b2_soa_ra compact for L1I!):
                //   reg r: 0x00000000|r | spill s: 0x800000FF|(s<<8) | unalloc remat: 0xC0FFFFFF (bit 30 = skip def!)
                if (BUSTER_LIKELY(spilled_cnt == 0u))
                {
                    const __m512i v_255 = _mm512_set1_epi32(255);
                    const __m512i v_remat = _mm512_set1_epi32((int)UINT32_C(0xC0FFFFFF));
                    BUSTER_B2_NOUNROLL
                    for (uint32_t v = 0u; v < ni; v += 16u)
                    {
                        const __m512i vr = _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(rs.val_reg + v)));
                        const __mmask16 is_none = _mm512_cmpeq_epi32_mask(vr, v_255);
                        _mm512_store_si512((void*)(val_loc_u32 + v), _mm512_mask_mov_epi32(vr, is_none, v_remat));
                    }
                }
                else
                {
                    wf_b2_soa_ra_pack_spilled_locs(rs.val_reg, rs.val_slot, val_loc_u32, ni);
                }
                val_loc_u32[ni] = 0x000000FFu;

                const bool emit_ok =
                    __builtin_expect(!record_certs, 1)
                        ? wf_b2_soa_ra_emit_fast(&work->arena, sf, ctx, out, &rs, val_loc_u32, spill_slots, pmop_cap,
                                                 ever_rmask)
                        : wf_b2_soa_ra_emit_certs(&work->arena, sf, ctx, out, &rs, val_loc_u32, spill_slots, pmop_cap,
                                                  ever_rmask);

                bool edges_ok = true;
                if (emit_ok && total_phi_in > 0u)
                {
                    edges_ok = wf_b2_soa_resolve_all_edges(&work->arena, sf, ctx, out, rs.val_reg, rs.val_slot,
                                                           spill_slots, edge_cap);
                }
                else
                {
                    out->edge_mop_count = 0u;
                }
                ok = emit_ok && edges_ok;
            }
        }
    }
    return ok;
}

static bool wf_b2_soa_run_func(WfOptB2Work* work, const WfOptSoAFunc* sf, uint32_t fi, uint32_t kernel_mask,
                               bool record_certs, WfOptB2FuncOut* out)
{
    wf_b2_work_reset_fn(work);
    WfB2SoaCtx ctx;
    bool ok = wf_b2_soa_live_dce(work, sf, fi, out, &ctx);
    if (ok && (kernel_mask & WF_B2_K_MATCH) != 0u)
    {
        ok = wf_b2_soa_match(work, sf, out, &ctx);
    }
    if (ok && (kernel_mask & WF_B2_K_RA) != 0u)
    {
        ok = wf_b2_soa_ra(work, sf, out, &ctx, record_certs);
    }
    return ok;
}
