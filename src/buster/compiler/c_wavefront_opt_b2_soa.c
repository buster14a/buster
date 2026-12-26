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
#include <buster/compiler/c_wavefront_opt_b2_order.c>
#include <buster/compiler/host_isa.h>

#define BUSTER_B2_NOINLINE __attribute__((noinline))
#define BUSTER_B2_COLD __attribute__((noinline, cold))
#define BUSTER_B2_OUTLINE __attribute__((noinline, section(".text.unlikely.")))
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_B2_PMOST __attribute__((noinline, preserve_most))
#define BUSTER_B2_COLD_PMOST __attribute__((noinline, cold, preserve_most))
#define BUSTER_B2_OUTLINE_PMOST __attribute__((noinline, preserve_most, section(".text.unlikely.")))
#if defined(__ELF__)
#define BUSTER_B2_PROMO_COLD __attribute__((noinline, cold, aligned(16), section(".wf_opt_agg")))
#define BUSTER_B2_PROMO_COLD_PMOST __attribute__((noinline, cold, preserve_most, aligned(16), section(".wf_opt_agg")))
#define BUSTER_B2_PARAM_AGG_COLD __attribute__((noinline, cold, preserve_most, aligned(16), section(".wf_opt_agg")))
#else
#define BUSTER_B2_PROMO_COLD __attribute__((noinline, cold))
#define BUSTER_B2_PROMO_COLD_PMOST __attribute__((noinline, cold, preserve_most))
#define BUSTER_B2_PARAM_AGG_COLD __attribute__((noinline, cold, preserve_most))
#endif
#else
#define BUSTER_B2_PMOST BUSTER_B2_NOINLINE
#define BUSTER_B2_COLD_PMOST BUSTER_B2_COLD
#define BUSTER_B2_OUTLINE_PMOST BUSTER_B2_OUTLINE
#define BUSTER_B2_PROMO_COLD BUSTER_B2_COLD
#define BUSTER_B2_PROMO_COLD_PMOST BUSTER_B2_COLD
#define BUSTER_B2_PARAM_AGG_COLD BUSTER_B2_COLD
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
//   bits 5..7: U0, U1, U2 (operands whose op0/op1/op2 fields hold SSA value IDs)
// Generated from the one-row-per-opcode list in c_wavefront_opt_ir.h (#5679).
#define BUSTER_B2_IR_USES(nops, traits)                                                                    \
    ((((uint32_t)(traits) & WF_IR_TR_B2_SPECIAL_USES) != 0u)                                               \
         ? 0x08u                                                                                           \
         : ((((uint32_t)(traits) & WF_IR_TR_B2_USE0_EXTRA) != 0u)                                          \
                ? 0x01u                                                                                    \
                : (uint8_t)((((nops) >= 1u) ? 0x01u : 0u) | (((nops) >= 2u) ? 0x02u : 0u) |                \
                            (((nops) >= 3u) ? 0x04u : 0u))))
#define BUSTER_B2_IR_PROPS(nops, traits)                                                                   \
    ((uint8_t)((((uint32_t)(traits) & WF_IR_TR_B2_ROOT) != 0u ? BUSTER_SOA_P_ROOT : 0u) |                 \
               (((uint32_t)(traits) & WF_IR_TR_B2_VROOT) != 0u ? BUSTER_SOA_P_VROOT : 0u) |               \
               (((uint32_t)(traits) & WF_IR_TR_BARRIER) != 0u ? BUSTER_SOA_P_MBAR : 0u) |                 \
               (((uint32_t)(traits) & WF_IR_TR_PHI) != 0u ? BUSTER_SOA_P_PHI : 0u) |                      \
               (((uint32_t)(traits) & WF_IR_TR_B2_ALLOCA) != 0u ? BUSTER_SOA_P_ALLOCA : 0u) |             \
               (uint8_t)((BUSTER_B2_IR_USES((nops), (traits)) & 0x07u) << 5)))
#define BUSTER_B2_IR_REMAT(traits)                                                                         \
    ((((uint32_t)(traits) & WF_IR_TR_REMAT_ALWAYS) != 0u)                                                  \
         ? 1u                                                                                              \
         : ((((uint32_t)(traits) & WF_IR_TR_REMAT_ALLOCA) != 0u) ? 2u : 0u))

static const uint8_t wf_b2_soa_op_props[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = BUSTER_B2_IR_PROPS((nops), (traits)),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

_Static_assert(WF_IR_OP_CALL_IND == WF_IR_OP_CALL + 1 && WF_IR_OP_SYSCALL == WF_IR_OP_CALL + 2,
               "WF_IR_OP_CALL* opcodes must be contiguous for AVX-512 range classify");

// Operand-presence bitmask per IR opcode for branchless cmov operand extraction:
//   bits 0..2: op0/op1/op2 may hold SSA value IDs; bit 3 (0x08): special (PHI/PHI2/CALL*).
static const uint8_t wf_b2_soa_op_uses[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = BUSTER_B2_IR_USES((nops), (traits)),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

// 1-byte remat tag LUT (1 = always remat, 2 = static alloca iff op0 == VAL_NONE).
static const uint8_t wf_b2_soa_op_remat_lut[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) [WF_IR_OP_##name] = BUSTER_B2_IR_REMAT((traits)),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};

#undef BUSTER_B2_IR_REMAT
#undef BUSTER_B2_IR_PROPS
#undef BUSTER_B2_IR_USES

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
    const uint32_t* loop_depth; // WfOptB2FuncOut's
    WfB2LiveLoops loops;
    const uint64_t* home_in; // fixed point from DCE, indexed by block and original home number
    const uint64_t* live_bits;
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
    uint8_t* hw_live;
    uint32_t* hw_at;    // K-Match: for each live home write the operation that makes it, counted from its block's first
    uint32_t* tmp_at;   // and for each terminator's copy of a home its block and operation
    uint32_t* xbb_id; // for a value that crosses blocks its bit in live_in_bits' rows, else UINT32_MAX; with wf_b2_soa_iota64 every value has one
    uint32_t phi_bb_count;
    uint32_t static_alloca_bytes;
    uint32_t total_phi_count;
    bool has_any_alloca;
    bool has_any_u2;
    bool has_any_call;
    bool has_bmi1;
    bool unshared_slots;
    const WfOptSymbol* syms; // as WfOptB2Work has them
    bool has_wide; // a value has 16 bytes or more, whose calls and arithmetic K-Match's common paths don't know
    bool has_masks; // a value is a mask
    uint8_t wide_bytes; // the size of the widest value, 32 or 64, or 0 when none has more than 16 bytes
    uint32_t frame_off;
    bool has_unpacked_param;
    bool unpacked_param_checked;
    bool agg_pref_overflow;
    uint8_t agg_pref_cnt;
    uint64_t unpacked_param_mask;
    uint8_t agg_pref_reg[32];
    uint32_t agg_pref_val[32];
};

static inline __attribute__((always_inline)) void wf_b2_soa_record_agg_pref(WfB2SoaCtx* ctx, uint32_t val, uint8_t reg)
{
    if (reg < BUSTER_WF_B2_PHYS_REG_COUNT)
    {
        if (ctx->agg_pref_cnt < 32u)
        {
            const uint32_t idx = ctx->agg_pref_cnt++;
            ctx->agg_pref_val[idx] = val;
            ctx->agg_pref_reg[idx] = reg;
        }
        else
        {
            ctx->agg_pref_overflow = true;
        }
    }
}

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
                                    uint32_t ni, uint32_t nval)
{
    if (v < nval)
    {
        use_cnt[v] += 1u;
        const uint64_t bit = UINT64_C(1) << (v & 63u);
        if ((live_bits[v >> 6] & bit) == 0u)
        {
            live_bits[v >> 6] |= bit;
            if (v < ni)
            {
                wl[*wl_top] = v;
                *wl_top += 1u;
            }
        }
        if (v >= ni || inst_bb[v] != use_bb)
        {
            wf_b2_soa_add_xbb(xacc, use_bb, v);
        }
    }
}

// A home may be overwritten anywhere in a loop. DCE already solved its fixed point. Give each backward edge
// the exact home bits of its target before the first sweep, translating only the live homes at headers.
static BUSTER_B2_NOINLINE void wf_b2_soa_seed_homes(const WfOptFunc* fn, const WfB2SoaCtx* ctx, uint32_t xlo, uint32_t stride, uint64_t* restrict in)
{
    const uint32_t words = (fn->home_count + 63u) >> 6;
    for (uint32_t i = 0u; i < ctx->loops.count; i += 1u)
    {
        const uint32_t h = ctx->loops.headers[i];
        const uint64_t* const row = ctx->home_in + (size_t)h * words;
        for (uint32_t w = 0u; w < words; w += 1u)
        {
            for (uint64_t live = row[w]; live != 0u; live &= live - 1u)
            {
                const uint32_t home = w * 64u + (uint32_t)__builtin_ctzll(live);
                const uint32_t bit = ctx->xbb_id[fn->inst_count + home] - xlo;
                if ((bit >> 6) < stride)
                {
                    in[(size_t)h * stride + (bit >> 6)] |= UINT64_C(1) << (bit & 63u);
                }
            }
        }
    }
}

// A strict SSA value live into a header is defined outside its loop. Every member can reach that header.
// In layout order each nested header inherits its parent's bits before its members read it. A block outside
// all loops reads itself. Phi results are separate from these incoming bits, and homes keep their fixed point.
static BUSTER_B2_NOINLINE void wf_b2_soa_live_u64(const WfOptFunc* fn, const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                  const uint64_t* restrict b_gen, const uint64_t* restrict b_kill, uint64_t* restrict b_in,
                                                  uint64_t homes, bool is_acyc)
{
    const bool two_pass = ctx->loops.from != NULL && (fn->home_count == 0u || ctx->home_in != NULL);
    if (ctx->home_in != NULL)
    {
        wf_b2_soa_seed_homes(fn, ctx, 0u, 1u, b_in);
    }
    const uint32_t nb = fn->block_count;
    const uint32_t* const restrict rpo_order = out->rpo_order;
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
        if (is_acyc || two_pass)
        {
            break;
        }
    }
    if (two_pass)
    {
        for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
        {
            b_in[out->layout[ri]] |= b_in[ctx->loops.from[ri]] & ~homes;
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
    ctx->xbb_id = wf_b2_soa_iota64;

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
            else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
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
                                                      out->loop_depth, out->layout, &ctx->loops);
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
                        else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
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

            wf_b2_soa_live_u64(fn, ctx, out, b_gen, b_kill, b_in, 0u, is_acyc);
            out->live_in_bits = b_in;
            out->live_in_stride_u64 = 1u;
            ok = true;
        }
    }
    return ok;
}

// The same outer-to-inner pass as wf_b2_soa_live_u64, on 512 cross-block values at a time.
static BUSTER_B2_NOINLINE void wf_b2_soa_fill_loops(const WfB2LiveLoops* loops, const WfOptB2FuncOut* out, uint64_t* restrict in, __m512i homes)
{
    for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
    {
        uint64_t* const row = in + (size_t)out->layout[ri] * 8u;
        const __m512i header = _mm512_load_si512(in + (size_t)loops->from[ri] * 8u);
        _mm512_store_si512(row, _mm512_ternarylogic_epi64(_mm512_load_si512(row), header, homes, 0xF4));
    }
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
    const uint32_t ni = fn->inst_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const uint32_t nstrips = (nx + 511u) >> 9;
    const uint32_t stride_u64 = nstrips * 8u;
    const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
    const bool two_pass = ctx->loops.from != NULL && (fn->home_count == 0u || ctx->home_in != NULL);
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

            uint64_t homes[8] = { 0u };
            BUSTER_B2_NOVEC
            for (uint32_t x = xlo; x < xhi; x += 1u)
            {
                const uint32_t v = xbb_val[x];
                const uint32_t local = x - xlo;
                if (v < ni)
                {
                    const uint32_t dbb = ctx->inst_bb[v];
                    s_kill[(size_t)dbb * 8u + (local >> 6)] |= (UINT64_C(1) << (local & 63u));
                }
                else
                {
                    homes[local >> 6] |= UINT64_C(1) << (local & 63u);
                }
            }
            if (fn->home_count > 0u && ctx->hw_live != NULL)
            {
                BUSTER_B2_NOVEC
                for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
                {
                    const uint32_t b = out->rpo_order[ri];
                    const WfOptBlock* const blk = &fn->blocks[b];
                    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                    {
                        const uint32_t hwi = blk->hw_off + k;
                        if (ctx->hw_live[hwi] != 0u)
                        {
                            const uint32_t x = xbb_id[ni + fn->home_writes[hwi].home];
                            if (x >= xlo && x < xhi)
                            {
                                const uint32_t local = x - xlo;
                                s_kill[(size_t)b * 8u + (local >> 6)] |= (UINT64_C(1) << (local & 63u));
                            }
                        }
                    }
                }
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

            if (ctx->home_in != NULL)
            {
                wf_b2_soa_seed_homes(fn, ctx, xlo, 8u, s_in);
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
                changed = !is_acyc && !two_pass && (_mm512_test_epi64_mask(vdiff, vdiff) != 0u);
            }
            if (two_pass)
            {
                wf_b2_soa_fill_loops(&ctx->loops, out, s_in, _mm512_loadu_si512(homes));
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
    const uint32_t nval = sf->val_count;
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
            if (__builtin_expect(sf_op[i] == WF_IR_OP_CALL_IND && sf_op0[i] < nval, 0))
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
    const uint32_t nval = sf->val_count;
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
            if (p0 < nb && rpo_num[p0] != UINT32_MAX && sf->op0[i] < nval)
            {
                const uint32_t v = sf->op0[i];
                use_cnt[v] += 1u;
                const uint64_t bit = UINT64_C(1) << (v & 63u);
                if ((live_bits[v >> 6] & bit) == 0u)
                {
                    live_bits[v >> 6] |= bit;
                    if (v < ni && !is_acyc && rpo_num[inst_bb[v]] >= rbi)
                    {
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
                if (v >= ni || inst_bb[v] != p0)
                {
                    wf_b2_soa_add_xbb(xacc, p0, v);
                }
            }
            if (p1 < nb && rpo_num[p1] != UINT32_MAX && sf->op1[i] < nval)
            {
                const uint32_t v = sf->op1[i];
                use_cnt[v] += 1u;
                const uint64_t bit = UINT64_C(1) << (v & 63u);
                if ((live_bits[v >> 6] & bit) == 0u)
                {
                    live_bits[v >> 6] |= bit;
                    if (v < ni && !is_acyc && rpo_num[inst_bb[v]] >= rbi)
                    {
                        wl[wl_top] = v;
                        wl_top += 1u;
                    }
                }
                if (v >= ni || inst_bb[v] != p1)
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
                if (pr < nb && rpo_num[pr] != UINT32_MAX && v < nval)
                {
                    use_cnt[v] += 1u;
                    const uint64_t bit = UINT64_C(1) << (v & 63u);
                    if ((live_bits[v >> 6] & bit) == 0u)
                    {
                        live_bits[v >> 6] |= bit;
                        if (v < ni && !is_acyc && rpo_num[inst_bb[v]] >= rbi)
                        {
                            wl[wl_top] = v;
                            wl_top += 1u;
                        }
                    }
                    if (v >= ni || inst_bb[v] != pr)
                    {
                        wf_b2_soa_add_xbb(xacc, pr, v);
                    }
                }
            }
        }
    }
    return wl_top;
}

// Cold cyclic back-edge PHI / home-write worklist drain (ZERO calls on acyclic SSA functions!).
static BUSTER_B2_COLD void wf_b2_soa_dce_drain_wl(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                  uint64_t* restrict live_bits, uint32_t* restrict use_cnt,
                                                  const uint32_t* restrict inst_bb, const uint32_t* restrict rpo_num,
                                                  WfB2SoaXbbAcc* xacc, uint32_t* restrict wl, uint32_t wl_top)
{
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t nval = sf->val_count;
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
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op0[i], ni, nval);
            }
            if ((um & 2u) != 0u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op1[i], ni, nval);
            }
            if ((um & 4u) != 0u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op2[i], ni, nval);
            }
        }
        else if (op == WF_IR_OP_PHI2)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t p0 = fn->preds[blk->pred_off + 0u];
            const uint32_t p1 = fn->preds[blk->pred_off + 1u];
            if (p0 < nb && rpo_num[p0] != UINT32_MAX)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, p0, sf->op0[i], ni, nval);
            }
            if (p1 < nb && rpo_num[p1] != UINT32_MAX)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, p1, sf->op1[i], ni, nval);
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
                    wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, pr, fn->phi_args[off + a], ni, nval);
                }
            }
        }
        else if (op == WF_IR_OP_CALL || op == WF_IR_OP_CALL_IND || op == WF_IR_OP_SYSCALL)
        {
            if (op == WF_IR_OP_CALL_IND)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, sf->op0[i], ni, nval);
            }
            const uint32_t off = wf_ir_aux_lo(sf->imm_u64[i]);
            const uint32_t cnt = wf_ir_aux_hi(sf->imm_u64[i]);
            for (uint32_t a = 0u; a < cnt; a += 1u)
            {
                wf_b2_soa_rec_wl(live_bits, wl, &wl_top, use_cnt, inst_bb, xacc, b, fn->call_args[off + a], ni, nval);
            }
        }
    }
}

static inline uint32_t wf_b2_soa_count_live_insts(const uint64_t* live_bits, uint32_t ni)
{
    uint32_t live_cnt = 0u;
    const uint32_t full = ni >> 6;
    BUSTER_B2_NOVEC
    for (uint32_t w = 0u; w < full; w += 1u)
    {
        live_cnt += (uint32_t)__builtin_popcountll(live_bits[w]);
    }
    if ((ni & 63u) != 0u)
    {
        live_cnt += (uint32_t)__builtin_popcountll(live_bits[full] & ((UINT64_C(1) << (ni & 63u)) - UINT64_C(1)));
    }
    return live_cnt;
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

// Whether a phi takes a home. B1's never do: it copies the home first.
static BUSTER_B2_COLD bool wf_b2_soa_phis_take_homes(const WfOptSoAFunc* sf, const WfOptFunc* fn, const WfB2SoaCtx* ctx)
{
    bool takes = false;
    for (uint32_t k = 0u; k < ctx->phi_bb_count; k += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[ctx->phi_rpo_blocks[k]];
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
        {
            for (uint32_t a = 0u; a < blk->pred_count; a += 1u)
            {
                const uint32_t v = wf_b2_soa_phi_arg(sf, fn, i, a);
                takes = takes || (v >= sf->inst_count && v < sf->val_count);
            }
        }
    }
    return takes;
}

// Marks in BEHIND, for each block, the homes that live phis take from it. They read them behind its writes, so those are live.
static BUSTER_B2_COLD void wf_b2_soa_homes_behind(const WfOptSoAFunc* sf, const WfOptFunc* fn, const WfOptB2FuncOut* out, const WfB2SoaCtx* ctx,
                                                  uint64_t* restrict behind, uint32_t hwords)
{
    for (uint32_t k = 0u; k < ctx->phi_bb_count; k += 1u)
    {
        const WfOptBlock* const blk = &fn->blocks[ctx->phi_rpo_blocks[k]];
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count; i += 1u)
        {
            for (uint32_t a = 0u; a < blk->pred_count && wf_b2_bit_get(out->live_bits, i); a += 1u)
            {
                const uint32_t v = wf_b2_soa_phi_arg(sf, fn, i, a);
                if (v >= sf->inst_count && v < sf->val_count)
                {
                    const uint32_t h = v - sf->inst_count;
                    behind[(size_t)fn->preds[blk->pred_off + a] * (size_t)hwords + (h >> 6)] |= UINT64_C(1) << (h & 63u);
                }
            }
        }
    }
}

// Which homes each block has live in, and which writes are live: those of a home that is alive behind the block, whose values
// then need more rows and homes (#5601, only called when fn->home_count > 0). The blocks that are still to do are a set by their
// place in the order, and the last of them is next. What changes at a loop's head brings the loop's blocks back into the set, so
// a loop is settled before what stands in front of it is looked at.
static BUSTER_B2_NOINLINE bool wf_b2_soa_dce_homes_fixpoint(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                            const WfOptFunc* fn, const WfOptB2FuncOut* out,
                                                            WfB2SoaCtx* ctx, WfB2SoaXbbAcc* xacc, uint32_t* restrict wl)
{
    bool ok = false;
    const size_t saved = arena->used;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t nval = sf->val_count;
    const uint32_t hwords = (sf->home_count + 63u) >> 6;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    const uint32_t* const restrict rpo_num = out->rpo_num;
    const WfOptBlock* const restrict blocks = fn->blocks;
    const uint32_t* const restrict succs = fn->succs;
    uint8_t* const restrict hw_live = ctx->hw_live;

    // A row for each block: the homes that it reads, those that it writes, those that are alive into it, and those that phis
    // take from it. Then a row of whole vectors for the block at hand, and the set.
    const bool phis = wf_b2_soa_phis_take_homes(sf, fn, ctx);
    const size_t rows = (size_t)nb * (size_t)hwords;
    const uint32_t hwords_up = (hwords + 7u) & ~7u;
    const uint32_t todo_words = (out->rpo_count + 63u) >> 6;
    const __mmask8 rest = (__mmask8)(0xFFu >> (hwords_up - hwords)); // of a row's last vector the words in the row
    uint64_t* const slab = (uint64_t*)wf_opt_ir_arena_zalloc(arena, (rows * (phis ? 4u : 3u) + hwords_up + todo_words) * sizeof(uint64_t), 64u);
    if (slab != NULL)
    {
        uint64_t* const restrict in = slab;
        uint64_t* const restrict reads = slab + rows;
        uint64_t* const restrict writes = slab + rows * 2u;
        uint64_t* const taken = phis ? slab + rows * 3u : NULL;
        uint64_t* const restrict on = slab + rows * (phis ? 4u : 3u);
        uint64_t* const restrict todo = on + hwords_up;
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = rpo_order[ri];
            for (uint32_t k = blocks[b].hw_off; k < blocks[b].hw_off + blocks[b].hw_count; k += 1u)
            {
                const uint32_t h = fn->home_writes[k].home;
                writes[(size_t)b * hwords + (h >> 6)] |= UINT64_C(1) << (h & 63u);
            }
        }
        uint32_t seen = 0u;
        bool again = true;
        while (again)
        {
            again = false;
            if (BUSTER_UNLIKELY(phis))
            {
                wf_b2_soa_homes_behind(sf, fn, out, ctx, taken, hwords);
            }
            memset(todo, 0xFF, (size_t)todo_words * sizeof(uint64_t));
            todo[todo_words - 1u] >>= (0u - out->rpo_count) & 63u;
            for (uint32_t top_word = todo_words; top_word > 0u;)
            {
                const uint64_t left = todo[top_word - 1u];
                if (left == 0u)
                {
                    top_word -= 1u;
                    continue;
                }
                const uint32_t bit = 63u - (uint32_t)__builtin_clzll(left);
                todo[top_word - 1u] = left ^ UINT64_C(1) << bit;
                const uint32_t b = rpo_order[((top_word - 1u) << 6) + bit];
                const WfOptBlock* const blk = &blocks[b];
                const size_t row = (size_t)b * hwords;
                for (uint32_t w = 0u; w < hwords; w += 8u)
                {
                    const __mmask8 words = w + 8u < hwords ? 0xFFu : rest;
                    __m512i homes = phis ? _mm512_maskz_loadu_epi64(words, taken + row + w) : _mm512_setzero_si512();
                    for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                    {
                        homes = _mm512_or_si512(homes, _mm512_maskz_loadu_epi64(words, in + (size_t)succs[blk->succ_off + s] * hwords + w));
                    }
                    _mm512_storeu_si512(on + w, homes);
                }
                uint32_t top = 0u;
                for (uint32_t k = blk->hw_off; k < blk->hw_off + blk->hw_count; k += 1u)
                {
                    const WfOptHomeWrite hw = fn->home_writes[k];
                    if (hw_live[k] == 0u && (on[hw.home >> 6] >> (hw.home & 63u) & 1u) != 0u)
                    {
                        hw_live[k] = 1u;
                        again = phis;
                        wf_b2_soa_rec_wl(out->live_bits, wl, &top, ctx->use_cnt, ctx->inst_bb, xacc, b, hw.val, ni, nval);
                    }
                }
                if (top != 0u)
                {
                    wf_b2_soa_dce_drain_wl(sf, fn, out->live_bits, ctx->use_cnt, ctx->inst_bb, rpo_num, xacc, wl, top);
                }
                // The reads that the rows before and the new ones have. A block that is done already may get one.
                for (; seen < xacc->up_cnt; seen += 1u)
                {
                    const uint32_t v = (uint32_t)xacc->up_pairs[seen];
                    if (v >= ni && v < nval)
                    {
                        const uint32_t at = (uint32_t)(xacc->up_pairs[seen] >> 32);
                        const uint32_t place = rpo_num[at];
                        reads[(size_t)at * hwords + ((v - ni) >> 6)] |= UINT64_C(1) << ((v - ni) & 63u);
                        todo[place >> 6] |= at != b ? UINT64_C(1) << (place & 63u) : 0u;
                        top_word = (place >> 6) + 1u > top_word ? (place >> 6) + 1u : top_word;
                    }
                }
                uint32_t changed = 0u;
                for (uint32_t w = 0u; w < hwords; w += 8u)
                {
                    const __mmask8 words = w + 8u < hwords ? 0xFFu : rest;
                    const __m512i read = _mm512_maskz_loadu_epi64(words, reads + row + w);
                    const __m512i written = _mm512_maskz_loadu_epi64(words, writes + row + w);
                    // read | (on & ~written)
                    const __m512i homes = _mm512_ternarylogic_epi64(read, _mm512_loadu_si512(on + w), written, 0xF4);
                    changed |= _mm512_cmpneq_epu64_mask(homes, _mm512_maskz_loadu_epi64(words, in + row + w));
                    _mm512_mask_storeu_epi64(in + row + w, words, homes);
                }
                for (uint32_t k = 0u; changed != 0u && k < blk->pred_count; k += 1u)
                {
                    const uint32_t place = rpo_num[fn->preds[blk->pred_off + k]];
                    if (place != UINT32_MAX)
                    {
                        todo[place >> 6] |= UINT64_C(1) << (place & 63u);
                        top_word = (place >> 6) + 1u > top_word ? (place >> 6) + 1u : top_word;
                    }
                }
            }
        }
        // A dead write has no live output to kill, so the final IN also solves the transfer with only live
        // writes. Keep it for reducible functions. The general phi/home case keeps its own solve.
        if (ctx->loops.from != NULL && xacc->up_cnt != 0u && !phis)
        {
            ctx->home_in = in;
        }
        ok = true;
    }
    arena->used = ctx->home_in != NULL ? (size_t)((const uint8_t*)(ctx->home_in + rows) - arena->base) : saved;
    return ok;
}

// Fused Reverse-RPO DCE + Flat 64b Branchless Cross-BB Capture (no ni in inner loop!).
static BUSTER_B2_NOINLINE uint32_t wf_b2_soa_dce_multi(const WfOptSoAFunc* sf, const WfOptFunc* fn,
                                                       const WfOptB2FuncOut* out, WfB2SoaCtx* ctx, WfB2SoaXbbAcc* xacc,
                                                       uint32_t* restrict wl, uint32_t* restrict phi_rpo_buf,
                                                       bool is_acyc)
{
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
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
    const uint32_t sent_base = sf->val_pad + 64u;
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
    return wf_b2_soa_count_live_insts(live_bits, ni);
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
    const uint32_t sent_base = sf->val_pad + 64u;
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
static BUSTER_B2_NOINLINE bool wf_b2_soa_live_dataflow(WfOptIrArena* arena, const WfOptFunc* fn, WfB2SoaCtx* ctx,
                                                       WfOptB2FuncOut* out, const WfB2SoaXbbAcc* xacc, uint32_t ni,
                                                       uint32_t nval, uint32_t vp, bool is_acyc)
{
    bool ok = false;
    const uint32_t nb = fn->block_count;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const size_t sz_x1 = wf_b2_soa_align64((size_t)(vp + 1u) * sizeof(uint32_t));
    const size_t sz_row = wf_b2_soa_align64((size_t)(nb_nz + 1u) * 8u);
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(arena, sz_x1 * 2u + sz_row * 3u);
    if (slab != NULL)
    {
        uint32_t* const restrict xbb_id = (uint32_t*)(slab + 0u);
        uint32_t* const restrict xbb_val = (uint32_t*)(slab + sz_x1);
        uint64_t* const restrict b_gen = (uint64_t*)(slab + sz_x1 * 2u);
        uint64_t* const restrict b_kill = (uint64_t*)(slab + sz_x1 * 2u + sz_row);
        uint64_t* const restrict b_in = (uint64_t*)(slab + sz_x1 * 2u + sz_row * 2u);
        memset(xbb_id, 0xFF, (size_t)nval * sizeof(uint32_t));
        memset(b_gen, 0, sz_row * 3u);
        ctx->xbb_id = xbb_id;

        const uint32_t* const restrict inst_bb = ctx->inst_bb;
        const uint64_t* const restrict up_pairs = xacc->up_pairs;
        const uint32_t up_cnt = xacc->up_cnt;
        uint32_t nx = 0u;
        uint64_t homes = 0u;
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
                    if (v < ni)
                    {
                        b_kill[inst_bb[v]] |= UINT64_C(1) << xid;
                    }
                    else
                    {
                        homes |= UINT64_C(1) << xid;
                    }
                }
            }
            if (__builtin_expect(xid < 64u, 1))
            {
                b_gen[b] |= (UINT64_C(1) << xid);
            }
        }

        if (__builtin_expect(nx <= 64u, 1))
        {
            if (fn->home_count > 0u && ctx->hw_live != NULL)
            {
                BUSTER_B2_NOVEC
                for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
                {
                    const uint32_t b = out->rpo_order[ri];
                    const WfOptBlock* const blk = &fn->blocks[b];
                    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                    {
                        const uint32_t hwi = blk->hw_off + k;
                        if (ctx->hw_live[hwi] != 0u)
                        {
                            const uint32_t xid = xbb_id[ni + fn->home_writes[hwi].home];
                            if (xid < 64u)
                            {
                                b_kill[b] |= (UINT64_C(1) << xid);
                            }
                        }
                    }
                }
            }
            wf_b2_soa_live_u64(fn, ctx, out, b_gen, b_kill, b_in, homes, is_acyc);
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
    const uint32_t nh = sf->home_count;
    const uint32_t nval = sf->val_count;
    const uint32_t vp = sf->val_pad;
    const uint32_t nwords = (ni + 63u) >> 6;
    const uint32_t pwords = np >> 6;
    const uint32_t vwords = vp >> 6;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    const bool use_multi_bits = (ni > 64u || nh > 0u);

    memset(out, 0, sizeof(*out));
    memset(ctx, 0, offsetof(WfB2SoaCtx, agg_pref_reg));
    out->func_idx = fi;
    out->block_count = nb;
    out->inst_count = ni;
    out->val_count = nval;
    out->live_words = nwords;
    out->live_in_use_bitset = true;

    // Single bulk arena slab (replaces 14 separate alloc/zalloc calls -> shrinks live_dce L1I & cuts call overhead!).
    const size_t sz_live = wf_b2_soa_align64((size_t)(vwords + 16u) * sizeof(uint64_t));
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_ibb = wf_b2_soa_align64((size_t)(vp + 16u) * sizeof(uint32_t));
    const size_t sz_use = wf_b2_soa_align64((size_t)(vp + 640u) * sizeof(uint32_t));
    const size_t sz_pw = wf_b2_soa_align64((size_t)(pwords + 2u) * sizeof(uint64_t));
    const size_t sz_hwl = nh > 0u ? wf_b2_soa_align64((size_t)fn->home_write_count + 1u) : 0u;
    const size_t sz_hwa = nh > 0u ? wf_b2_soa_align64(((size_t)fn->home_write_count + 2u * (size_t)(nval - ni - nh)) * sizeof(uint32_t)) : 0u;
    const size_t n_pw = use_multi_bits ? 8u : 4u;
    const size_t total_slab = sz_live + sz_nb4 * 4u + sz_ibb + sz_use + sz_pw * n_pw + sz_hwl + sz_hwa;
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
        uint32_t* const layout = (uint32_t*)(slab + off);
        layout[0] = 0u;
        off += sz_nb4;
        out->layout = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) == 0u && nb > 1u ? layout : out->rpo_order;
        ctx->loop_depth = out->loop_depth;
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
        if (use_multi_bits)
        {
            ctx->u0_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->u1_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->u2_bits = (uint64_t*)(slab + off);
            off += sz_pw;
            ctx->call_bits = (uint64_t*)(slab + off);
            off += sz_pw;
        }
        if (nh > 0u)
        {
            ctx->hw_live = slab + off;
            memset(ctx->hw_live, 0, sz_hwl);
            ctx->hw_at = (uint32_t*)(slab + off + sz_hwl);
            ctx->tmp_at = ctx->hw_at + fn->home_write_count;
        }
        memset(out->loop_depth, 0, (size_t)nb_nz * sizeof(uint32_t));
        memset(ctx->use_cnt, 0, (size_t)(nval + 1u) * sizeof(uint32_t));
        // Zero live_bits[pwords..vwords+15] (covers homes & sentinels; 0..pwords-1 written unconditionally below!).
        memset(out->live_bits + pwords, 0, (size_t)(vwords - pwords + 16u) * sizeof(uint64_t));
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
            const __m512i vp_v = _mm512_permutex2var_epi8(v_lut0, vop, v_lut1);
            uint64_t rm = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_root);
            const uint64_t vm = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_vroot);
            const uint64_t bm = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_mbar);
            const uint64_t pm = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_phi);
            const uint64_t am = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_alloca);
            const uint64_t u0m = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_u0);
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
            if (use_multi_bits)
            {
                ctx->u0_bits[w] = u0m;
                ctx->u1_bits[w] = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_u1);
                const uint64_t u2m = (uint64_t)_mm512_test_epi8_mask(vp_v, v_m_u2);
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
        if (use_multi_bits)
        {
            ctx->u0_bits[pwords] = 0u;
            ctx->u1_bits[pwords] = 0u;
            ctx->u2_bits[pwords] = 0u;
            ctx->call_bits[pwords] = 0u;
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
        else if (ni <= 64u && nh == 0u)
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
            memset(ctx->inst_bb + ni, 0xFF, (size_t)(nh + 1u) * sizeof(uint32_t));

            bool depth_ok = true;
            const bool is_acyc = (fn->flags & BUSTER_WF_IR_FN_ACYCLIC) != 0u;
            if (!is_acyc)
            {
                depth_ok = wf_b2_compute_exact_loop_depth(&work->arena, fn, out->rpo_order, out->rpo_num,
                                                          out->rpo_count, out->loop_depth, out->layout, &ctx->loops);
            }

            // 2. Fused Branchless Reverse-RPO DCE + Flat 64b Cross-BB Capture (NO second xbb pass!).
            WfB2SoaXbbAcc xacc;
            memset(&xacc, 0, sizeof(xacc));
            xacc.up_cap = ni * 3u + fn->phi_arg_count + fn->call_arg_count + fn->home_write_count * 2u + 64u;
            const size_t sz_up = wf_b2_soa_align64((size_t)xacc.up_cap * sizeof(uint64_t));
            const bool need_wl = (!is_acyc || nh > 0u);
            const size_t sz_wl = need_wl ? wf_b2_soa_align64((size_t)(np + 16u) * sizeof(uint32_t)) : 0u;
            const size_t sz_pbb = total_phi_cnt > 0u ? sz_nb4 : 0u;
            uint8_t* const xslab = (uint8_t*)wf_b2_soa_alloc(&work->arena, sz_up + sz_wl + sz_pbb);

            if (depth_ok && xslab != NULL)
            {
                xacc.up_pairs = (uint64_t*)(xslab + 0u);
                uint32_t* const wl = need_wl ? (uint32_t*)(xslab + sz_up) : NULL;
                uint32_t* const phi_rpo_buf = total_phi_cnt > 0u ? (uint32_t*)(xslab + sz_up + sz_wl) : NULL;
                out->live_inst_count = wf_b2_soa_dce_multi(sf, fn, out, ctx, &xacc, wl, phi_rpo_buf, is_acyc);

                bool homes_ok = true;
                if (nh > 0u)
                {
                    homes_ok = wf_b2_soa_dce_homes_fixpoint(&work->arena, sf, fn, out, ctx, &xacc, wl);
                    out->live_inst_count = wf_b2_soa_count_live_insts(out->live_bits, ni);
                }

                // 3. Single-pass xbb_id + Native Bitset Dataflow over captured up_pairs!
                if (!homes_ok)
                {
                    ok = false;
                }
                else if (xacc.up_cnt == 0u)
                {
                    out->live_in_xbb_val = NULL;
                    out->live_in_xbb_count = 0u;
                    out->live_in_bits = NULL;
                    out->live_in_stride_u64 = 0u;
                    ok = true;
                }
                else
                {
                    ok = wf_b2_soa_live_dataflow(&work->arena, fn, ctx, out, &xacc, ni, nval, vp, is_acyc);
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

// Whether a memory operand may name symbol SYM. Else the address goes into a register first: `lea sym(%rip)`, which the object
// writer can turn into a load from the global offset table (wf_outside_addresses_cold, #6106).
static inline bool wf_b2_soa_may_name(const WfB2SoaCtx* ctx, uint32_t sym)
{
    return ctx->syms == NULL || (ctx->syms[sym].flags & BUSTER_WF_IR_SYM_ADDRESS_FIRST) == 0u;
}

static BUSTER_B2_NOINLINE WfB2SoaAddr wf_b2_soa_match_addr_slow(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                const uint32_t* restrict alloca_off,
                                                                uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                                uint32_t cur_bb, uint32_t ptr_v)
{
    const uint32_t ni = sf->val_count;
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
            else if (op0 == WF_IR_OP_SYMADDR && wf_b2_soa_may_name(ctx, wf_ir_aux_lo(sf_imm[p0])))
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
    else if (pop == WF_IR_OP_SYMADDR && wf_b2_soa_may_name(ctx, wf_ir_aux_lo(sf_imm[ptr_v])))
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
    const uint32_t ni = sf->val_count;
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

// An operation with a folded load names that load's row in aux, or, where its operand is RIP-relative, the symbol: the
// encoder has no other place to find it.
static inline uint32_t wf_b2_soa_folded_aux(const WfB2SoaAddr* am, uint32_t load)
{
    return am->mem_flags == BUSTER_WF_VMOP_F_MEM_RIP ? am->sym_id : load;
}

// 4 x 64-bit packed WfOptMop store (replaces 10 scalar stores & shrinks K-Match L1I 2.5x!).
static inline __attribute__((always_inline)) WfOptMop* wf_b2_soa_push_m(WfOptMop* cur_m, uint8_t op, uint8_t w,
                                                                        uint8_t cs, uint8_t fl, uint32_t ir_id,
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

// A call: its stack arguments in order, then its register arguments, one parallel copy that only the call follows. A
// stack argument's scratch register could otherwise be one that a later register argument still needs.
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_call(const WfOptSoAFunc* sf, const WfOptFunc* fn, WfOptMop* cur_m,
                                                         uint32_t i, uint8_t op, uint8_t w, uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    WfOptMop* const call = cur_m - 1;
    const uint32_t aoff = wf_ir_aux_lo(sf->imm_u64[i]);
    const uint32_t acnt = wf_ir_aux_hi(sf->imm_u64[i]);
    const uint32_t* const restrict call_args = fn->call_args + aoff;
    const uint8_t* const restrict sf_ty = sf->ty;
    uint32_t gprs = 0u;
    uint32_t xmms = 0u;
    BUSTER_B2_NOVEC
    for (uint32_t q = 0u; q < acnt; q += 1u)
    {
        const bool xmm = wf_b2_type_rclass(sf_ty[call_args[q]]) == WF_B2_RC_XMM;
        gprs += xmm ? 0u : 1u;
        xmms += xmm ? 1u : 0u;
    }
    const uint32_t in_regs = (gprs < 6u ? gprs : 6u) + (xmms < 8u ? xmms : 8u);
    // The slots of the stack arguments and of the register arguments, both ascending; each push writes one before its own.
    WfOptMop* reg_m = call - in_regs + 1;
    WfOptMop* stk_m = call - acnt + 1;
    cur_m = call - acnt;
    uint32_t gpr_i = 0u;
    uint32_t xmm_i = 0u;
    uint32_t signs = sf->meta[i] >> BUSTER_WF_IR_CALL_SIGNED_SHIFT; // the next narrow argument's first
    int32_t stk_off = 0;
    BUSTER_B2_NOVEC
    for (uint32_t q = 0u; q < acnt; q += 1u)
    {
        const uint32_t av = call_args[q];
        const uint8_t ty = sf_ty[av];
        const uint8_t aw = wf_b2_type_width(ty);
        const bool xmm = wf_b2_type_rclass(ty) == WF_B2_RC_XMM;
        const uint32_t nth = xmm ? xmm_i : gpr_i;
        xmm_i += xmm ? 1u : 0u;
        gpr_i += xmm ? 0u : 1u;
        const bool is_signed = wf_ir_type_is_narrow(ty) && (signs & 1u) != 0u;
        signs >>= wf_ir_type_is_narrow(ty) ? 1u : 0u;
        if (__builtin_expect(nth < (xmm ? 8u : 6u), 1))
        {
            const uint8_t reg = xmm ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + nth) : wf_b2_sysv_gpr_args[nth];
            (void)wf_b2_soa_push_m(reg_m, WF_MOP2_ARG_MOV, aw, (uint8_t)(reg | (is_signed ? BUSTER_WF_B2_ARG_SIGNED : 0u)), 0u,
                                   i, ni, av, ni, ni, 0, 0u);
            reg_m += 1;
        }
        else
        {
            (void)wf_b2_soa_push_m(stk_m, WF_MOP2_STK_ARG, aw, 0u, 0u, i, ni, av, ni, ni, stk_off, 0u);
            stk_m += 1;
            stk_off += 8;
        }
    }
    // al holds the number of vector registers a variadic callee may have to save.
    const bool maybe_variadic = (sf->meta[i] & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u;
    (void)wf_b2_soa_push_m(call + 1, op == WF_IR_OP_CALL_IND ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL, w,
                           maybe_variadic ? (uint8_t)(1u + (xmms < 8u ? xmms : 8u)) : 0u, BUSTER_WF_VMOP_F_SIDE_EFFECT, i,
                           vd, op == WF_IR_OP_CALL_IND ? sf->op0[i] : ni, ni, ni, 0, sf->alias_id[i]);
    return cur_m;
}

// A system call: its number and arguments in the kernel's registers, one parallel copy, then the instruction.
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_syscall(const WfOptSoAFunc* sf, const WfOptFunc* fn, WfOptMop* cur_m, uint32_t i, uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    const uint32_t* const args = fn->call_args + wf_ir_aux_lo(sf->imm_u64[i]);
    const uint32_t count = wf_ir_aux_hi(sf->imm_u64[i]);
    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CALL_REL, 8u, BUSTER_WF_B2_CALL_KERNEL, BUSTER_WF_VMOP_F_SIDE_EFFECT, i, vd, ni, ni, ni, 0, 0u);
    for (uint32_t k = count; k > 0u; k -= 1u)
    {
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_ARG_MOV, 8u, wf_b2_kernel_gpr_args[k - 1u], 0u, i, ni, args[k - 1u], ni, ni, 0, 0u);
    }
    return cur_m;
}

// Whether value V is a constant with a bit for each of the lowest LANES lanes: an active mask that leaves none out.
static inline bool wf_b2_soa_is_every_lane(const WfOptSoAFunc* sf, uint32_t v, uint32_t lanes)
{
    return v < sf->inst_count && sf->op[v] == WF_IR_OP_ICONST && (~sf->imm_u64[v] & (UINT64_MAX >> (64u - lanes))) == 0u;
}

// One use of constant C less, since an instruction doesn't need it.
static BUSTER_B2_COLD void wf_b2_soa_leave_out(const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, uint32_t c)
{
    if (ctx->use_cnt[c] > 0u && --ctx->use_cnt[c] == 0u)
    {
        wf_b2_soa_fold(folded, match_bits, c);
    }
}

// Whether row I is mask.any or mask.all, whose answer is in the flags.
static inline bool wf_b2_soa_is_mask_test(const WfOptSoAFunc* sf, uint32_t i)
{
    return sf->op[i] == WF_IR_OP_VEC_BIN && wf_ir_vec_shapes[wf_ir_vec_what(wf_ir_aux_lo(sf->imm_u64[i]))] == WF_VEC_SHAPE_KTEST;
}

// The test of row T, mask.any or mask.all, on behalf of row I.
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_push_mask_test(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, WfOptMop* cur_m,
                                                         uint32_t i, uint32_t t)
{
    const uint32_t ni = sf->val_count;
    const uint32_t active = sf->op1[t];
    const uint8_t w = wf_b2_type_width(sf->ty[active]);
    const bool every = wf_b2_soa_is_every_lane(sf, active, 8u * w);
    if (every)
    {
        wf_b2_soa_leave_out(ctx, folded, match_bits, active);
    }
    return wf_b2_soa_push_m(cur_m, WF_MOP2_VEC, w, w, 0u, i, ni, sf->op0[t], every ? ni : active, ni, 0, wf_ir_aux_lo(sf->imm_u64[t]));
}

// Address PTR as a vector access in block B has it: a base and a displacement, a place in the frame or, if INDEX says that there is room
// for it, a scaled index too. The operation is where a symbol would be, so a global's address stays a value, as every sum does that doesn't fit.
static BUSTER_B2_COLD WfB2SoaAddr wf_b2_soa_match_vec_addr(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, uint32_t b, uint32_t ptr, bool index)
{
    const uint32_t ni = sf->val_count;
    const bool sum = sf->op[ptr] == WF_IR_OP_PTRADD && ctx->use_cnt[ptr] == 1u && ctx->inst_bb[ptr] == b;
    const uint32_t from = sum ? sf->op0[ptr] : ptr;
    const uint32_t by = sum ? sf->op1[ptr] : ni;
    const bool constant = sum && sf->op[by] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[by]);
    const bool symbol = sf->op[constant ? from : ptr] == WF_IR_OP_SYMADDR;
    const bool indexed = constant ? sf->op[from] == WF_IR_OP_PTRADD && ctx->use_cnt[from] == 1u && ctx->inst_bb[from] == b : sum;
    WfB2SoaAddr am = { .base_v = ptr, .idx_v = ni };
    if (!symbol && (index || !indexed))
    {
        am = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, ptr);
    }
    else if (constant)
    {
        wf_b2_soa_fold(folded, match_bits, ptr);
        ctx->use_cnt[ptr] = 0u;
        wf_b2_soa_leave_out(ctx, folded, match_bits, by);
        am.base_v = from;
        am.disp = (int32_t)(int64_t)sf->imm_u64[by];
    }
    return am;
}

// On behalf of row I, MASK to k7, where the gather or scatter behind it has its mask.
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_push_mask_in(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, WfOptMop* cur_m, uint32_t i, uint32_t mask)
{
    const uint32_t ni = sf->val_count;
    const bool constant = sf->op[mask] == WF_IR_OP_ICONST;
    const uint64_t bits = constant ? sf->imm_u64[mask] : 0u;
    if (constant)
    {
        wf_b2_soa_leave_out(ctx, folded, match_bits, mask);
    }
    return wf_b2_soa_push_m(cur_m, WF_MOP2_MASK_IN, wf_b2_type_width(sf->ty[mask]), 0u, (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | (constant ? BUSTER_WF_VMOP_F_HAS_IMM : BUSTER_WF_VMOP_F_SPILL_FOLD)),
                            i, ni, ni, constant ? ni : mask, ni, (int32_t)wf_ir_aux_lo(bits), wf_ir_aux_hi(bits));
}

// Row I of block B, a load, store, gather or scatter. A load's or store's mask is left out if it has every lane.
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_vec_access(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op,
                                                           uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    const uint32_t word = wf_ir_aux_lo(sf->imm_u64[i]);
    const bool loads = op == WF_IR_OP_VEC_LOAD;
    const bool indexed = op == WF_IR_OP_VEC_GATHER || op == WF_IR_OP_VEC_SCATTER;
    const uint32_t data = vd != ni ? i : op == WF_IR_OP_VEC_STORE ? sf->op1[i] : sf->op2[i];
    const uint8_t w = wf_b2_type_width(sf->ty[data]);
    const WfB2SoaAddr am = wf_b2_soa_match_vec_addr(sf, ctx, folded, match_bits, b, sf->op0[i], loads);
    uint32_t third = loads ? sf->op1[i] : op != WF_IR_OP_VEC_GATHER ? sf->op2[i] : ni;
    if (!indexed && wf_b2_soa_is_every_lane(sf, third, w / wf_ir_vec_lanes[wf_ir_vec_what(word)]))
    {
        wf_b2_soa_leave_out(ctx, folded, match_bits, third);
        third = ni;
    }
    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_VEC, w, indexed ? wf_b2_type_width(sf->ty[sf->op1[i]]) : wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                             (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags | (vd == ni ? BUSTER_WF_VMOP_F_SIDE_EFFECT : 0u)), i, vd, am.base_v, loads ? am.idx_v : sf->op1[i], third, am.disp, word);
    return op == WF_IR_OP_VEC_GATHER ? wf_b2_soa_push_mask_in(sf, ctx, folded, match_bits, cur_m, i, sf->op2[i]) : cur_m;
}

// Which operand of row I of block B, a fused operation or a permute of two tables, its result is written over. The best one ends here, so that nothing
// is copied: c before a and b, since a sum goes on from turn to turn, and the index before the first table. One from in front of a loop around B,
// or with a home, may be needed on the next turn, so it comes behind those. Next is a constant that nothing else needs, which is loaded for this row
// anyway. Otherwise the first in that order is copied. No instruction writes over the second table.
static BUSTER_B2_COLD uint32_t wf_b2_soa_written_over(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint32_t b, uint32_t i, uint32_t what)
{
    static const uint8_t orders[2][3] = { { 2u, 0u, 1u }, { 1u, 0u, 0u } };
    const bool fused = wf_ir_vec_shapes[what] == WF_VEC_SHAPE_FUSED;
    const uint32_t operands[3] = { sf->op0[i], sf->op1[i], sf->op2[i] };
    uint32_t best = 0u;
    uint32_t least = UINT32_MAX;
    for (uint32_t k = 0u; k < (fused ? 3u : 2u); k += 1u)
    {
        const uint32_t at = orders[fused ? 0 : 1][k];
        const uint32_t v = operands[at];
        const uint32_t here = (operands[0] == v ? 1u : 0u) + (operands[1] == v ? 1u : 0u) + (operands[2] == v ? 1u : 0u);
        const bool row = v < sf->inst_count;
        const bool constant = row && (sf->op[v] == WF_IR_OP_FCONST || sf->op[v] == WF_IR_OP_UNDEF);
        const bool ends = row && ctx->loop_depth[ctx->inst_bb[v]] >= ctx->loop_depth[b];
        const uint32_t cost = ctx->use_cnt[v] != here ? 3u : constant ? 2u : ends ? 0u : 1u;
        best = cost < least ? at : best;
        least = cost < least ? cost : least;
    }
    return best;
}

// Has machine operation M write over value V, which it reads, if one of its instructions can: turns a fused operation or a permute of two tables so
// that V comes first.
static BUSTER_B2_COLD bool wf_b2_soa_write_over(WfOptMop* m, uint32_t v)
{
    const uint32_t what = wf_ir_vec_what(m->aux);
    const bool vector = m->op == WF_MOP2_VEC && wf_ir_vec_overwrites(what);
    const uint32_t count = !vector ? 0u : wf_ir_vec_shapes[what] == WF_VEC_SHAPE_FUSED ? 3u : 2u;
    const uint32_t first = wf_ir_vec_imm(m->aux);
    const uint32_t sources[3] = { m->v_src0, m->v_src1, m->v_src2 };
    uint32_t k = 0u;
    while (k < count && sources[wf_ir_vec_place(first, k)] != v)
    {
        k += 1u;
    }
    if (k < count)
    {
        uint32_t* const places[3] = { &m->v_src0, &m->v_src1, &m->v_src2 };
        for (uint32_t o = 0u; o < 3u; o += 1u)
        {
            *places[wf_ir_vec_place(k, o)] = sources[wf_ir_vec_place(first, o)];
        }
        m->aux = wf_ir_vec_pack(what, k);
    }
    return k < count;
}

static BUSTER_B2_PROMO_COLD_PMOST WfOptMop* wf_b2_soa_match_agg_op_cold(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                                  WfOptMop* cur_m, uint32_t b, uint32_t i);

static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_rare(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                     const uint64_t* restrict live_bar_bits, uint8_t* folded,
                                                     uint64_t* match_bits, WfOptMop* cur_m, uint32_t b, uint32_t i,
                                                     uint8_t op, uint8_t w, uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    uint32_t* const use_cnt = ctx->use_cnt;
    const uint8_t se_fl = wf_b2_bit_get(ctx->root_bits, i) ? BUSTER_WF_VMOP_F_SIDE_EFFECT : 0u;
    if (op >= WF_IR_OP_AGG_GET)
    {
        cur_m = wf_b2_soa_match_agg_op_cold(sf, ctx, cur_m, b, i);
    }
    else if (op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP)
    {
        const uint32_t pred = wf_ir_aux_lo(sf->imm_u64[i]);
        bool swap = false;
        const uint8_t cc = op == WF_IR_OP_ICMP ? wf_b2_icmp_to_x86_cc(pred) : wf_b2_fcmp_to_x86_cc(pred, &swap);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_SETCC, 1u, wf_b2_pack_cc_scale(cc, 0u, false), 0u, i, vd, ni, ni, ni, 0, 0u);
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
                                     BUSTER_WF_VMOP_F_SPILL_FOLD, i, ni, swap ? sf->op1[i] : sf->op0[i],
                                     swap ? sf->op0[i] : sf->op1[i], ni, 0, 0u);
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
        cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_SYMADDR ? WF_MOP2_LEA_RIP : WF_MOP2_LEA_BLOCK, w, 0u,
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
                                     (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags),
                                     i, vd, reg_op, am.base_v, am.idx_v, am.disp, wf_b2_soa_folded_aux(&am, fl));
        }
        else
        {
            const uint8_t mop =
                op == WF_IR_OP_FADD ? WF_MOP2_FADD_RR
                                    : (op == WF_IR_OP_FSUB ? WF_MOP2_FSUB_RR
                                                           : (op == WF_IR_OP_FMUL ? WF_MOP2_FMUL_RR : WF_MOP2_FDIV_RR));
            cur_m = wf_b2_soa_push_m(
                cur_m, mop, w, 0u,
                (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR | BUSTER_WF_VMOP_F_SPILL_FOLD | (commut ? BUSTER_WF_VMOP_F_COMMUT : 0u)),
                i, vd, a, rhs, ni, 0, 0u);
        }
    }
    else if (op == WF_IR_OP_FNEG || op == WF_IR_OP_FMA)
    {
        cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_FNEG ? WF_MOP2_FNEG : WF_MOP2_FMA, w, 0u,
                                 (uint8_t)(se_fl | BUSTER_WF_VMOP_F_TWO_ADDR), i, vd,
                                 sf->op0[i], op == WF_IR_OP_FMA ? sf->op1[i] : ni, op == WF_IR_OP_FMA ? sf->op2[i] : ni,
                                 0, 0u);
    }
    else if (op == WF_IR_OP_SELECT)
    {
        const uint32_t cond = sf->op0[i];
        if (sf->op[cond] == WF_IR_OP_ICMP && use_cnt[cond] == 1u && ctx->inst_bb[cond] == b &&
            !wf_b2_type_is_wide(sf->ty[sf->op0[cond]]))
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
        const bool cast = op != WF_IR_OP_I128_LO && op != WF_IR_OP_I128_HI;
        const uint8_t from = cast ? wf_b2_type_width(sf->ty[sf->op0[i]]) : 0u;
        cur_m = wf_b2_soa_push_m(cur_m, mop, w, wf_b2_pack_cc_scale(from & 15u, 0u, false), se_fl, i, vd, sf->op0[i], ni, ni, 0, 0u);
    }
    else if (wf_b2_soa_is_mask_test(sf, i))
    {
        const uint8_t cc = wf_b2_mask_cc(wf_ir_vec_what(wf_ir_aux_lo(sf->imm_u64[i])));
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_SETCC, 1u, wf_b2_pack_cc_scale(cc, 0u, false), 0u, i, vd, ni, ni, ni, 0, 0u);
        cur_m = wf_b2_soa_push_mask_test(sf, ctx, folded, match_bits, cur_m, i, i);
    }
    else if (op == WF_IR_OP_VEC_MASK)
    {
        cur_m = wf_b2_soa_push_mask_in(sf, ctx, folded, match_bits, cur_m, i, sf->op0[i]);
    }
    else if (op >= WF_IR_OP_VEC_LOAD && op <= WF_IR_OP_VEC_SCATTER)
    {
        cur_m = wf_b2_soa_match_vec_access(sf, ctx, folded, match_bits, cur_m, b, i, op, vd);
    }
    else
    {
        uint8_t mop = WF_MOP2_FENCE;
        uint8_t fl = se_fl;
        uint8_t from = 0u;
        uint32_t s0 = ni;
        uint32_t s1 = ni;
        uint32_t s2 = ni;
        uint32_t ma = 0u;
        if (op == WF_IR_OP_ATOMIC_LOAD || op == WF_IR_OP_ATOMIC_STORE || op == WF_IR_OP_ATOMIC_RMW ||
                 op == WF_IR_OP_ATOMIC_CAS)
        {
            const bool exchanges = wf_ir_store_exchanges(op, sf->flags[i]);
            mop = op == WF_IR_OP_ATOMIC_LOAD
                      ? WF_MOP2_ATOMIC_LOAD
                      : (op == WF_IR_OP_ATOMIC_STORE && !exchanges ? WF_MOP2_ATOMIC_STORE
                                                                   : (op != WF_IR_OP_ATOMIC_CAS ? WF_MOP2_ATOMIC_RMW : WF_MOP2_ATOMIC_CAS));
            s0 = sf->op0[i];
            s1 = op != WF_IR_OP_ATOMIC_LOAD ? sf->op1[i] : ni;
            s2 = op == WF_IR_OP_ATOMIC_CAS ? sf->op2[i] : ni;
            ma = exchanges ? (uint32_t)WF_IR_RMW_XCHG : wf_ir_aux_lo(sf->imm_u64[i]);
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
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
        }
        else if ((op >= WF_IR_OP_X86_UN && op <= WF_IR_OP_X86_SYS) || op == WF_IR_OP_X86_NUL)
        {
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
            mop = wf_ir_vec_what(ma) > WF_X86_LAST_BIN && wf_ir_vec_what(ma) <= WF_X86_LAST_FIXED ? WF_MOP2_X86_SYS : WF_MOP2_X86;
            s0 = op != WF_IR_OP_X86_NUL ? sf->op0[i] : ni;
            s1 = op == WF_IR_OP_X86_BIN ? sf->op1[i] : ni;
        }
        else if (op >= WF_IR_OP_VEC_UN && op <= WF_IR_OP_VEC_TER)
        {
            ma = wf_ir_aux_lo(sf->imm_u64[i]);
            const uint32_t what = wf_ir_vec_what(ma);
            mop = WF_MOP2_VEC;
            s0 = sf->op0[i];
            s1 = op != WF_IR_OP_VEC_UN ? sf->op1[i] : ni;
            s2 = op == WF_IR_OP_VEC_CMP || op == WF_IR_OP_VEC_TER ? sf->op2[i] : ni;
            const uint8_t width = wf_b2_type_width(sf->ty[s0]);
            from = wf_ir_vec_says_size(what) ? width : 0u;
            fl |= wf_ir_vec_ties(what, w) ? BUSTER_WF_VMOP_F_TWO_ADDR : 0u;
            if (wf_ir_vec_overwrites(what))
            {
                const uint32_t operands[3] = { s0, s1, s2 };
                const uint32_t first = wf_b2_soa_written_over(sf, ctx, b, i, what);
                s0 = operands[first];
                s1 = operands[first == 0u ? 1u : 0u];
                s2 = operands[first == 2u ? 1u : 2u];
                ma = wf_ir_vec_pack(what, first);
            }
            if (op == WF_IR_OP_VEC_CMP && wf_b2_soa_is_every_lane(sf, s2, width / wf_ir_vec_lanes[what]))
            {
                wf_b2_soa_leave_out(ctx, folded, match_bits, s2);
                s2 = ni;
            }
        }
        else if (op >= WF_IR_OP_VA_START && op <= WF_IR_OP_VA_END)
        {
            mop = op == WF_IR_OP_VA_START ? WF_MOP2_VA_START
                                          : (op == WF_IR_OP_VA_ARG ? WF_MOP2_VA_ARG
                                                                   : (op == WF_IR_OP_VA_COPY ? WF_MOP2_VA_COPY : WF_MOP2_VA_END));
            s0 = sf->op0[i];
            s1 = op == WF_IR_OP_VA_COPY ? sf->op1[i] : ni;
        }
        const uint8_t mw = op == WF_IR_OP_ATOMIC_STORE ? wf_b2_type_width(sf->ty[s1]) : w; // its row has no result
        // An update whose old value nobody reads has no result either, so that K-Emit can make one instruction of it.
        const uint32_t to = op == WF_IR_OP_ATOMIC_RMW && ctx->use_cnt[i] == 0u ? ni : vd;
        cur_m = wf_b2_soa_push_m(cur_m, mop, mw, from, fl, i, to, s0, s1, s2, 0, ma);
    }
    return cur_m;
}

// COUNT bytes from the address in FROM to the address in TO or, when TO is no value, to the frame at DISP. PIECE is their row's.
static WfOptMop* wf_b2_soa_push_copy(WfOptMop* cur_m, uint32_t i, uint32_t ni, uint32_t to, int32_t disp, uint32_t from,
                                     uint32_t count, uint32_t piece)
{
    const uint8_t frame = to == ni ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u;
    const uint8_t mop = count <= BUSTER_WF_B2_SMALL_COPY ? WF_MOP2_COPY : WF_MOP2_MEMCPY;
    const uint8_t width = mop == WF_MOP2_COPY ? wf_b2_copy_piece(count, piece) : 0u;
    return wf_b2_soa_push_m(cur_m, mop, width, 0u, (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_IMM | frame), i,
                            ni, to, from, ni, disp, count);
}

typedef struct WfB2SoaPlace WfB2SoaPlace;
struct WfB2SoaPlace
{
    uint32_t base; // the address, or no value for the frame
    int32_t disp;  // in the frame
    bool frame;
};

// Address PTR as an operation of block B may have it: a place in the frame, or the value.
static BUSTER_B2_COLD WfB2SoaPlace wf_b2_soa_place(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits,
                                                   uint32_t b, uint32_t ptr)
{
    const bool offset = sf->op[ptr] == WF_IR_OP_PTRADD && ctx->use_cnt[ptr] == 1u && ctx->inst_bb[ptr] == b &&
                        sf->op[sf->op1[ptr]] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[sf->op1[ptr]]);
    const uint32_t object = offset ? sf->op0[ptr] : ptr;
    WfB2SoaPlace p = { .base = ptr, .frame = sf->op[object] == WF_IR_OP_ALLOCA && sf->op0[object] == BUSTER_WF_IR_VAL_NONE };
    if (p.frame)
    {
        p.base = sf->val_count;
        p.disp = wf_b2_soa_match_addr_slow(sf, ctx, ctx->alloca_off, folded, match_bits, b, ptr).disp;
    }
    return p;
}

// Whether row I of block B can read aggregate V where V was loaded from: I is the load's only reader, and nothing writes memory
// between the two. A volatile load counts as a write itself.
static BUSTER_B2_COLD bool wf_b2_soa_reads_source(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, const uint64_t* live_bar_bits, uint32_t b,
                                                  uint32_t i, uint32_t v)
{
    return sf->op[v] == WF_IR_OP_AGG_LOAD && ctx->use_cnt[v] == 1u && ctx->inst_bb[v] == b && v < i && wf_b2_soa_no_bar_between(live_bar_bits, v, i);
}

// Whether the registers of class CLS hold whole eightbytes of an aggregate of SIZE bytes. They are loaded and stored whole, and behind
// the end of a smaller one there may be another variable, or a page that isn't there.
static inline __attribute__((always_inline)) bool wf_b2_soa_regs_fit(uint8_t cls, uint32_t size)
{
    return wf_ir_abi_reg_bytes(cls) != 0u && wf_ir_abi_reg_bytes(cls) <= size;
}

// Whether a call can load the registers of class CLS for its argument V, SIZE bytes, from where V was loaded. ARG_MOV has no register to
// load through for a constant address, and a ymm or zmm register's operand in the frame is a spill slot, which lies elsewhere.
static BUSTER_B2_COLD bool wf_b2_soa_loads_source(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, const uint64_t* live_bar_bits, uint32_t b,
                                                  uint32_t i, uint32_t v, uint8_t cls, uint32_t size)
{
    bool ok = wf_b2_soa_regs_fit(cls, size) && wf_ir_abi_part_bytes(cls) <= 16u && wf_b2_soa_reads_source(sf, ctx, live_bar_bits, b, i, v);
    if (ok)
    {
        const uint8_t op = sf->op[sf->op0[v]];
        ok = op == WF_IR_OP_ALLOCA || wf_b2_soa_op_remat_lut[op] != 1u;
    }
    return ok;
}

// Whether row I, which stores COUNT bytes of aggregate V at address TO, is the first to use that memory since V came in registers, as a
// parameter or a call's result. Then these can be stored there at once.
static BUSTER_B2_PROMO_COLD_PMOST bool wf_b2_soa_lands_make_cold(const WfOptSoAFunc* sf, uint32_t v, uint32_t count)
{
    const uint32_t size = wf_ir_aux_lo(sf->imm_u64[v]);
    const uint8_t op = sf->op[v];
    const uint32_t off0 = op == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(sf->imm_u64[v]) : 0u;
    const uint8_t w0 = wf_b2_type_width(sf->ty[sf->op0[v]]);
    const uint8_t w1 = op == WF_IR_OP_AGG_MAKE2 ? wf_b2_type_width(sf->ty[sf->op1[v]]) : 0u;
    const bool fits = op == WF_IR_OP_AGG_MAKE ? (off0 == 0u && w0 == size) : (w0 == 8u && 8u + w1 == size);
    return fits && size == count;
}

static BUSTER_B2_PROMO_COLD_PMOST bool wf_b2_soa_copy_peel_cold(const WfOptSoAFunc* sf, uint32_t a, uint32_t s,
                                                                uint32_t count)
{
    const uint32_t ni = sf->val_count;
    uint32_t dbase = a;
    uint64_t doff = 0u;
    bool dconst = true;
    for (uint32_t hop = 0u; hop < 4u && dbase < ni && sf->op[dbase] == WF_IR_OP_PTRADD; hop += 1u)
    {
        const uint32_t o1 = sf->op1[dbase];
        if (o1 < ni && sf->op[o1] == WF_IR_OP_ICONST)
        {
            doff += sf->imm_u64[o1];
        }
        else
        {
            dconst = false;
        }
        dbase = sf->op0[dbase];
    }
    uint32_t sbase = s;
    uint64_t soff = 0u;
    bool sconst = true;
    for (uint32_t hop = 0u; hop < 4u && sbase < ni && sf->op[sbase] == WF_IR_OP_PTRADD; hop += 1u)
    {
        const uint32_t o1 = sf->op1[sbase];
        if (o1 < ni && sf->op[o1] == WF_IR_OP_ICONST)
        {
            soff += sf->imm_u64[o1];
        }
        else
        {
            sconst = false;
        }
        sbase = sf->op0[sbase];
    }
    const int64_t diff_i = (int64_t)(doff - soff);
    const uint64_t sep = diff_i >= 0 ? (uint64_t)diff_i : (uint64_t)0u - (uint64_t)diff_i;
    const bool same_disjoint =
        dbase == sbase && dconst && sconst &&
        (sep == 0u || (sep >= (uint64_t)count && sep <= (UINT64_C(1) << 47)));
    const uint8_t dop = dbase < ni ? sf->op[dbase] : (uint8_t)WF_IR_OP_INVALID;
    const uint8_t sop = sbase < ni ? sf->op[sbase] : (uint8_t)WF_IR_OP_INVALID;
    const bool d_alloca = dop == WF_IR_OP_ALLOCA;
    const bool s_alloca = sop == WF_IR_OP_ALLOCA;
    const bool d_ext = dop == WF_IR_OP_PARAM || dop == WF_IR_OP_SYMADDR;
    const bool s_ext = sop == WF_IR_OP_PARAM || sop == WF_IR_OP_SYMADDR;
    const bool diff_disjoint = dbase != sbase && ((d_alloca && (s_alloca || s_ext)) || (s_alloca && d_ext));
    return same_disjoint || diff_disjoint;
}

static BUSTER_B2_COLD bool wf_b2_soa_lands(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint32_t b, uint32_t i, uint32_t v, uint32_t to,
                                           uint32_t count)
{
    static const uint8_t uses_memory[128] __attribute__((aligned(64))) = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) \
    [WF_IR_OP_##name] = ((traits) & (WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_SPECIAL)) != 0u,
        BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
    };
    const bool param = sf->op[v] == WF_IR_OP_PARAM;
    const bool called = sf->op[v] == WF_IR_OP_CALL || sf->op[v] == WF_IR_OP_CALL_IND;
    const uint32_t described = called ? sf->meta[v] >> BUSTER_WF_IR_CALL_ABI_SHIFT : 0u;
    const WfOptConst128 result = described != 0u ? sf->base_fn->const_pool[described - 1u] : (WfOptConst128){ 0 };
    const uint8_t cls = param ? (uint8_t)(sf->meta[v] >> BUSTER_WF_IR_ABI_SHIFT) : (uint8_t)result.hi;
    const uint32_t size = param ? wf_ir_aux_hi(sf->imm_u64[v]) : (uint32_t)result.lo;
    const bool fits = (param || called)
                          ? (wf_b2_soa_regs_fit(cls, size) && size == count)
                          : ((sf->op[v] == WF_IR_OP_AGG_MAKE || sf->op[v] == WF_IR_OP_AGG_MAKE2) &&
                             wf_b2_soa_lands_make_cold(sf, v, count));
    bool ok = fits && (sf->flags[i] & BUSTER_WF_IR_F_VOLATILE) == 0u && ctx->use_cnt[v] == 1u && ctx->inst_bb[v] == b &&
              v < i;
    // A parameter comes before all rows, so none may have had its variable's address: that is the row before I, as B1 has it, or there
    // are few between. What a call returns or agg.make builds comes right before, so no row in between may read or write any memory.
    for (uint32_t j = param ? to + 1u : v + 1u; j < i && ok; j += 1u)
    {
        ok = param ? sf->op0[j] != to && sf->op1[j] != to && sf->op2[j] != to && (wf_b2_soa_op_uses[sf->op[j]] & 8u) == 0u
                   : uses_memory[sf->op[j]] == 0u;
    }
    return ok && (!param || sf->op[to] == WF_IR_OP_ALLOCA);
}

// Copies of memory. An aggregate's value is the address of a copy in the frame, which nothing else writes; a load whose
// only reader stores it, with no write to memory between the two, copies straight to where the store does.
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_memory(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                       const uint64_t* restrict live_bar_bits, uint8_t* folded,
                                                       uint64_t* match_bits, WfOptMop* cur_m, uint32_t* frame_off,
                                                       uint32_t b, uint32_t i, uint8_t op, uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    uint32_t* const use_cnt = ctx->use_cnt;
    const uint32_t a = sf->op0[i];
    if (op == WF_IR_OP_AGG_LOAD)
    {
        const uint32_t count = wf_ir_aux_lo(sf->imm_u64[i]);
        *frame_off = wf_b2_frame_add(*frame_off, count, 16u);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_FRAME, 8u, 0u, BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME, i, vd,
                                 ni, ni, ni, -(int32_t)*frame_off, 0u);
        cur_m = count != 0u ? wf_b2_soa_push_copy(cur_m, i, ni, ni, -(int32_t)*frame_off, a, count, wf_ir_aux_hi(sf->imm_u64[i])) : cur_m;
    }
    else if (op == WF_IR_OP_AGG_STORE)
    {
        const uint32_t count = wf_ir_aux_lo(sf->imm_u64[i]);
        uint32_t from = sf->op1[i];
        const bool lands = wf_b2_soa_lands(sf, ctx, b, i, from, a, count);
        const WfB2SoaPlace to = count != 0u ? wf_b2_soa_place(sf, ctx, folded, match_bits, b, a) : (WfB2SoaPlace){ .base = a };
        if (to.frame && lands)
        {
            // Row FROM's place, which it stores its registers to when it is matched. Nothing else reads its value.
            ctx->alloca_off[from] = (uint32_t)-to.disp;
            use_cnt[from] = 0u;
            wf_b2_soa_fold(folded, match_bits, i);
        }
        else
        {
            uint32_t piece = wf_ir_aux_hi(sf->imm_u64[i]);
            if (wf_b2_soa_reads_source(sf, ctx, live_bar_bits, b, i, from))
            {
                const uint32_t comb_piece = piece | wf_ir_aux_hi(sf->imm_u64[from]);
                const uint32_t src_p = sf->op0[from];
                if (count == 1u || count == 2u || count == 4u || count == 8u ||
                    (count == 16u && comb_piece >= 16u) ||
                    wf_b2_soa_copy_peel_cold(sf, a, src_p, count))
                {
                    piece = comb_piece;
                    wf_b2_soa_fold(folded, match_bits, from);
                    use_cnt[from] = 0u;
                    from = src_p;
                }
            }
            cur_m = count != 0u ? wf_b2_soa_push_copy(cur_m, i, ni, to.base, to.disp, from, count, piece) : cur_m;
        }
    }
    else
    {
        const uint32_t s = sf->op1[i];
        const uint32_t n = sf->op2[i];
        const bool sized = sf->op[n] == WF_IR_OP_ICONST && sf->imm_u64[n] <= (uint64_t)INT32_MAX;
        const uint32_t count = sized ? (uint32_t)sf->imm_u64[n] : 0u;
        const bool filled = op == WF_IR_OP_MEMSET && sf->op[s] == WF_IR_OP_ICONST;
        const int32_t byte = filled ? (int32_t)(sf->imm_u64[s] & 0xFFu) : 0;
        const uint8_t fl = (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | (sized ? BUSTER_WF_VMOP_F_HAS_IMM : 0u));
        const bool small = sized && count <= BUSTER_WF_B2_SMALL_COPY;
        if (sized && use_cnt[n] > 0u && --use_cnt[n] == 0u)
        {
            wf_b2_soa_fold(folded, match_bits, n);
        }
        if (sized && count == 0u)
        {
            // Nothing to copy; the operands were read for nothing.
        }
        else if (op == WF_IR_OP_MEMCPY && small)
        {
            cur_m = wf_b2_soa_push_copy(cur_m, i, ni, a, 0, s, count, wf_ir_aux_hi(sf->imm_u64[i]));
        }
        else if (filled && small)
        {
            if (use_cnt[s] > 0u && --use_cnt[s] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, s);
            }
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_FILL, 0u, 0u, fl, i, ni, a, ni, ni, byte, count);
        }
        else
        {
            const uint8_t mop = op == WF_IR_OP_MEMCPY ? WF_MOP2_MEMCPY : (op == WF_IR_OP_MEMMOVE ? WF_MOP2_MEMMOVE : WF_MOP2_MEMSET);
            cur_m = wf_b2_soa_push_m(cur_m, mop, 0u, 0u, fl, i, ni, a, s, sized ? ni : n, 0, count);
        }
    }
    return cur_m;
}

// A place for COUNT bytes in the frame, at a multiple of 16; its displacement.
static int32_t wf_b2_soa_frame_object(uint32_t* frame_off, uint32_t count)
{
    *frame_off = wf_b2_frame_add(*frame_off, count, 16u);
    return -(int32_t)*frame_off;
}

// Whether aggregate value A (PARAM in bb0, or CALL/CALL_IND in block B) has all live uses satisfied by adjacent
// register-ABI agg.get rows in block B, so A needs no frame copy. Writes A's ABI class to *OUT_CLS when true.
static BUSTER_B2_PROMO_COLD_PMOST bool wf_b2_soa_agg_unpack_info(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx, uint32_t b,
                                                                 uint32_t a, uint8_t* out_cls)
{
    const uint64_t* const live_bits = ctx->live_bits;
    bool ok = false;
    uint8_t cls = WF_IR_ABI_NONE;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    if (a < ni && sf->ty[a] == WF_IR_TY_AGG && ctx->inst_bb[a] == b && ctx->use_cnt[a] >= 1u && ctx->use_cnt[a] <= 2u)
    {
        const uint8_t aop = sf->op[a];
        const bool is_param = aop == WF_IR_OP_PARAM && b == 0u;
        const bool is_call = aop == WF_IR_OP_CALL || aop == WF_IR_OP_CALL_IND;
        if (is_param)
        {
            cls = (uint8_t)(sf->meta[a] >> BUSTER_WF_IR_ABI_SHIFT);
        }
        else if (is_call)
        {
            const uint32_t desc = sf->meta[a] >> BUSTER_WF_IR_CALL_ABI_SHIFT;
            cls = desc != 0u ? (uint8_t)fn->const_pool[desc - 1u].hi : (uint8_t)WF_IR_ABI_NONE;
        }
        if (wf_ir_abi_part(cls, 0u) + wf_ir_abi_part(cls, 1u) != 0u)
        {
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t b1 = blk->inst_off + blk->inst_count;
            if (is_call)
            {
                uint32_t found = 0u;
                uint32_t seen = 0u;
                bool valid = true;
                for (uint32_t j = a + 1u; j < b1 && found < ctx->use_cnt[a] && valid; j += 1u)
                {
                    if (!wf_b2_bit_get(live_bits, j))
                    {
                        continue;
                    }
                    const uint32_t off = wf_ir_aux_lo(sf->imm_u64[j]);
                    const uint32_t part = off >> 3;
                    if (sf->op[j] == WF_IR_OP_AGG_GET && sf->op0[j] == a && (off == 0u || off == 8u) &&
                        ((seen >> part) & 1u) == 0u && wf_b2_abi_part_matches_ty(cls, part, sf->ty[j]))
                    {
                        seen |= UINT32_C(1) << part;
                        found += 1u;
                    }
                    else
                    {
                        valid = false;
                    }
                }
                ok = valid && found == ctx->use_cnt[a];
            }
            else if (is_param && fn->param_count <= 64u && a < fn->param_count)
            {
                if (!ctx->unpacked_param_checked)
                {
                    ctx->unpacked_param_checked = true;
                    uint64_t seen_p0 = 0u;
                    uint64_t seen_p1 = 0u;
                    uint64_t touched_mask = 0u;
                    uint64_t matched_mask = 0u;
                    uint64_t ok_mask = 0u;
                    for (uint32_t j = blk->inst_off; j < b1; j += 1u)
                    {
                        if (!wf_b2_bit_get(live_bits, j) || sf->op[j] == WF_IR_OP_PARAM)
                        {
                            continue;
                        }
                        if (sf->op[j] != WF_IR_OP_AGG_GET || sf->op0[j] >= fn->param_count ||
                            sf->op[sf->op0[j]] != WF_IR_OP_PARAM)
                        {
                            break;
                        }
                        const uint32_t p = sf->op0[j];
                        const uint8_t pcls = (uint8_t)(sf->meta[p] >> BUSTER_WF_IR_ABI_SHIFT);
                        const uint32_t off = wf_ir_aux_lo(sf->imm_u64[j]);
                        const uint32_t part = off >> 3;
                        const uint64_t pbit = UINT64_C(1) << p;
                        const bool dup = part == 0u ? (seen_p0 & pbit) != 0u : (seen_p1 & pbit) != 0u;
                        if (ctx->use_cnt[p] >= 1u && ctx->use_cnt[p] <= 2u &&
                            wf_ir_abi_part(pcls, 0u) + wf_ir_abi_part(pcls, 1u) != 0u && (off == 0u || off == 8u) &&
                            !dup && wf_b2_abi_part_matches_ty(pcls, part, sf->ty[j]))
                        {
                            touched_mask |= pbit;
                            if (part == 0u)
                            {
                                seen_p0 |= pbit;
                            }
                            else
                            {
                                seen_p1 |= pbit;
                            }
                            const uint32_t pcnt =
                                (uint32_t)((seen_p0 >> p) & UINT64_C(1)) + (uint32_t)((seen_p1 >> p) & UINT64_C(1));
                            if (pcnt == ctx->use_cnt[p])
                            {
                                matched_mask |= pbit;
                            }
                            if (matched_mask == touched_mask)
                            {
                                ok_mask = matched_mask;
                            }
                        }
                        else
                        {
                            break;
                        }
                    }
                    ctx->unpacked_param_mask = ok_mask;
                }
                ok = ((ctx->unpacked_param_mask >> a) & UINT64_C(1)) != 0u;
            }
        }
    }
    if (ok && out_cls != NULL)
    {
        *out_cls = cls;
    }
    return ok;
}

// Whether AGG_MAKE/AGG_MAKE2 row AV supplies the exact register-class parts of register ABI class CLS.
// Writes the first active part's value to *OUT_V0 and the second (or sf->val_count) to *OUT_V1.
static BUSTER_B2_PROMO_COLD bool wf_b2_soa_agg_make_matches_cls(const WfOptSoAFunc* sf, uint32_t av, uint8_t cls,
                                                          uint32_t* out_v0, uint32_t* out_v1)
{
    const uint32_t nval = sf->val_count;
    const uint8_t op = sf->op[av];
    const uint8_t p0 = wf_ir_abi_part(cls, 0u);
    const uint8_t p1 = wf_ir_abi_part(cls, 1u);
    uint32_t v0 = nval;
    uint32_t v1 = nval;
    bool ok = false;
    if (op == WF_IR_OP_AGG_MAKE)
    {
        const uint32_t off0 = wf_ir_aux_hi(sf->imm_u64[av]);
        const uint32_t a0 = sf->op0[av];
        if (off0 == 0u && p0 != 0u && p1 == 0u && wf_b2_abi_part_matches_ty(cls, 0u, sf->ty[a0]))
        {
            v0 = a0;
            ok = true;
        }
        else if (off0 == 8u && p0 == 0u && p1 != 0u && wf_b2_abi_part_matches_ty(cls, 1u, sf->ty[a0]))
        {
            v0 = a0;
            ok = true;
        }
    }
    else if (op == WF_IR_OP_AGG_MAKE2)
    {
        const uint32_t a0 = sf->op0[av];
        const uint32_t a1 = sf->op1[av];
        if (p0 != 0u && p1 != 0u && wf_b2_abi_part_matches_ty(cls, 0u, sf->ty[a0]) &&
            wf_b2_abi_part_matches_ty(cls, 1u, sf->ty[a1]))
        {
            v0 = a0;
            v1 = a1;
            ok = true;
        }
        else if (p0 == 0u && p1 != 0u && wf_b2_abi_part_matches_ty(cls, 1u, sf->ty[a1]))
        {
            v0 = a1;
            ok = true;
        }
    }
    if (ok)
    {
        *out_v0 = v0;
        *out_v1 = v1;
    }
    return ok;
}

// Fallback lowering for an unfolded AGG_GET, AGG_MAKE, or AGG_MAKE2: unpack regs or materialize in a 16-byte frame slot.
static BUSTER_B2_PROMO_COLD_PMOST WfOptMop* wf_b2_soa_match_agg_op_cold(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                                  WfOptMop* cur_m, uint32_t b, uint32_t i)
{
    const uint32_t nval = sf->val_count;
    const uint8_t op = sf->op[i];
    const uint8_t ty = sf->ty[i];
    const uint8_t w = wf_b2_type_width(ty);
    const uint32_t vd = ty != WF_IR_TY_VOID ? i : nval;
    if (op == WF_IR_OP_AGG_GET)
    {
        const uint32_t a = sf->op0[i];
        const uint32_t off = wf_ir_aux_lo(sf->imm_u64[i]);
        uint8_t ucls = WF_IR_ABI_NONE;
        if (wf_b2_soa_agg_unpack_info(sf, ctx, b, a, &ucls))
        {
            const uint32_t part = off >> 3;
            if (sf->op[a] == WF_IR_OP_PARAM)
            {
                ctx->has_unpacked_param = true;
                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_PARAM_IN, w, (uint8_t)(1u + part), 0u, i, vd, nval, nval, nval,
                                         0, wf_ir_aux_lo(sf->imm_u64[a]));
            }
            else
            {
                const uint8_t reg = wf_b2_abi_result_reg(ucls, part);
                wf_b2_soa_record_agg_pref(ctx, vd, reg);
                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RESULT, w, reg, 0u, i, vd, nval, nval, nval, 0, 0u);
            }
        }
        else
        {
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LOAD, w, 0u, BUSTER_WF_VMOP_F_HAS_MEM, i, vd, a, nval, nval,
                                     (int32_t)off, 0u);
        }
    }
    else
    {
        const uint32_t sz = wf_ir_aux_lo(sf->imm_u64[i]);
        const uint32_t off0 = op == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(sf->imm_u64[i]) : 0u;
        const uint32_t a0 = sf->op0[i];
        const uint8_t w0 = wf_b2_type_width(sf->ty[a0]);
        const uint32_t need = off0 + w0 > sz ? off0 + w0 : sz;
        const bool lands = ctx->has_any_alloca && ctx->alloca_off[i] != 0u;
        const int32_t at = lands ? -(int32_t)ctx->alloca_off[i]
                                 : wf_b2_soa_frame_object(&ctx->frame_off, need > 16u ? need : 16u);
        const uint8_t mfl =
            (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME);
        cur_m = lands ? cur_m
                      : wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_FRAME, 8u, 0u,
                                         BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME, i, vd, nval, nval, nval,
                                         at, 0u);
        if (op == WF_IR_OP_AGG_MAKE2)
        {
            const uint32_t a1 = sf->op1[i];
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_STORE, wf_b2_type_width(sf->ty[a1]), 0u, mfl, i, nval, nval, nval,
                                     a1, at + 8, 0u);
        }
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_STORE, w0, 0u, mfl, i, nval, nval, nval, a0, at + (int32_t)off0, 0u);
    }
    return cur_m;
}

static BUSTER_B2_PARAM_AGG_COLD WfOptMop* wf_b2_soa_match_param_agg_cold(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                                           uint8_t* folded, uint64_t* match_bits,
                                                                           WfOptMop* cur_m, uint32_t b, uint32_t i,
                                                                           uint8_t w, uint32_t vd)
{
    const uint32_t nval = sf->val_count;
    const uint8_t cls = (uint8_t)(sf->meta[i] >> BUSTER_WF_IR_ABI_SHIFT);
    const uint32_t nth = wf_ir_aux_lo(sf->imm_u64[i]);
    if (BUSTER_UNLIKELY(sf->has_agg_ops) && wf_b2_soa_agg_unpack_info(sf, ctx, b, i, NULL))
    {
        wf_b2_soa_fold(folded, match_bits, i);
    }
    else
    {
        const bool lands = ctx->has_any_alloca && ctx->alloca_off[i] != 0u;
        const int32_t at = lands ? -(int32_t)ctx->alloca_off[i]
                                 : wf_b2_soa_frame_object(&ctx->frame_off, wf_ir_abi_copy_bytes(cls));
        cur_m = lands ? cur_m
                      : wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_FRAME, 8u, 0u,
                                         BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME, i, vd, nval, nval, nval,
                                         at, 0u);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_PARAM_IN, w, 0u, BUSTER_WF_VMOP_F_MEM_FRAME, i, nval, nval, nval, nval,
                                 at, nth);
    }
    return cur_m;
}

static BUSTER_B2_PROMO_COLD_PMOST WfOptMop* wf_b2_soa_match_ret_agg_cold(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                                   const uint64_t* live_bar_bits, uint8_t* folded,
                                                                   uint64_t* match_bits, WfOptMop* cur_m, uint32_t b,
                                                                   uint32_t i, uint32_t rv, uint8_t rw)
{
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t nval = sf->val_count;
    const bool agg = sf->ty[rv] == WF_IR_TY_AGG;
    const bool none = sf->op[rv] == WF_IR_OP_UNDEF;
    const uint8_t rcls = agg ? (uint8_t)(sf->meta[i] >> BUSTER_WF_IR_ABI_SHIFT) : 0u;
    bool did_make = false;
    if (BUSTER_UNLIKELY(sf->has_agg_ops && agg && rv < ni &&
                        (sf->op[rv] == WF_IR_OP_AGG_MAKE || sf->op[rv] == WF_IR_OP_AGG_MAKE2)))
    {
        uint32_t mv0 = nval;
        uint32_t mv1 = nval;
        if (!wf_ir_abi_in_memory(rcls) && rcls != WF_IR_ABI_EMPTY && rcls != WF_IR_ABI_X87 && ctx->inst_bb[rv] == b &&
            wf_b2_soa_agg_make_matches_cls(sf, rv, rcls, &mv0, &mv1))
        {
            if (ctx->use_cnt[rv] > 0u && --ctx->use_cnt[rv] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, rv);
            }
            const uint8_t r0 = wf_b2_abi_result_reg(rcls, 0u);
            const uint8_t r1 = wf_b2_abi_result_reg(rcls, 1u);
            const uint8_t p0_reg = r0 != BUSTER_WF_B2_REG_NONE ? r0 : r1;
            if (mv0 < nval)
            {
                wf_b2_soa_record_agg_pref(ctx, mv0, p0_reg);
            }
            if (mv1 < nval)
            {
                wf_b2_soa_record_agg_pref(ctx, mv1, r1);
            }
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RET, wf_b2_type_width(sf->ty[mv0]), 0u,
                                     (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_IMM), i, nval, mv0,
                                     mv1, nval, (int32_t)rcls, fn->ret_agg_size);
            did_make = true;
        }
    }
    if (!did_make)
    {
        const bool direct = agg && (wf_ir_abi_in_memory(rcls) || wf_b2_soa_regs_fit(rcls, fn->ret_agg_size)) &&
                            wf_b2_soa_reads_source(sf, ctx, live_bar_bits, b, i, rv);
        const uint8_t how = agg                           ? 0u
                            : sf->ty[rv] == WF_IR_TY_F80  ? BUSTER_WF_B2_RESULT_X87
                            : sf->ty[rv] == WF_IR_TY_I128 ? BUSTER_WF_B2_RESULT_PAIR
                                                          : 0u;
        if (direct)
        {
            wf_b2_soa_fold(folded, match_bits, rv);
            ctx->use_cnt[rv] = 0u;
        }
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RET, rw, how, BUSTER_WF_VMOP_F_SIDE_EFFECT, i, nval,
                                 none ? nval : direct ? sf->op0[rv] : rv, nval, nval, agg ? (int32_t)rcls : 0,
                                 agg ? fn->ret_agg_size : 0u);
    }
    return cur_m;
}

static BUSTER_B2_PROMO_COLD_PMOST bool wf_b2_soa_call_agg_make_cold(
    const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint8_t* folded, uint64_t* match_bits, WfOptMop* regs,
    uint32_t* nregs, WfOptMop* stack, uint32_t* nstack, uint32_t i, uint32_t av, uint8_t cls, uint32_t size,
    bool in_regs, uint32_t g0, uint32_t x0, int32_t* stk)
{
    const uint32_t ni = sf->val_count;
    bool handled = false;
    if (in_regs)
    {
        uint32_t mv0 = ni;
        uint32_t mv1 = ni;
        if (wf_b2_soa_agg_make_matches_cls(sf, av, cls, &mv0, &mv1))
        {
            if (ctx->use_cnt[av] > 0u && --ctx->use_cnt[av] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, av);
            }
            uint32_t g = g0;
            uint32_t x = x0;
            uint32_t mi_p = 0u;
            const uint32_t mvals[2] = { mv0, mv1 };
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint8_t kind = wf_ir_abi_part(cls, part);
                const uint8_t reg =
                    kind == 1u ? wf_b2_sysv_gpr_args[g < 6u ? g : 5u] : (uint8_t)(BUSTER_WF_B2_XMM_BASE + x);
                g += kind == 1u ? 1u : 0u;
                x += kind > 1u ? 1u : 0u;
                if (kind != 0u)
                {
                    const uint32_t pv = mvals[mi_p];
                    mi_p += 1u;
                    (void)wf_b2_soa_push_m(&regs[*nregs + 1u], WF_MOP2_ARG_MOV, wf_b2_type_width(sf->ty[pv]), reg, 0u,
                                           i, ni, pv, ni, ni, 0, 0u);
                    *nregs += 1u;
                }
            }
            handled = true;
        }
    }
    else if (cls != WF_IR_ABI_EMPTY && cls != WF_IR_ABI_X87 && *nstack + 2u <= 72u)
    {
        const uint32_t slot_bytes = (size + 7u) & ~7u;
        const uint32_t m_off0 = sf->op[av] == WF_IR_OP_AGG_MAKE ? wf_ir_aux_hi(sf->imm_u64[av]) : 0u;
        const uint32_t m_w0 = wf_b2_type_width(sf->ty[sf->op0[av]]);
        const uint32_t m_w1 = sf->op[av] == WF_IR_OP_AGG_MAKE2 ? wf_b2_type_width(sf->ty[sf->op1[av]]) : 0u;
        const bool direct_stk = sf->op[av] == WF_IR_OP_AGG_MAKE ? (m_off0 + m_w0 <= slot_bytes)
                                                                : (m_w0 <= 8u && 8u + m_w1 <= slot_bytes);
        if (direct_stk)
        {
            if (ctx->use_cnt[av] > 0u && --ctx->use_cnt[av] == 0u)
            {
                wf_b2_soa_fold(folded, match_bits, av);
            }
            const uint32_t align = wf_ir_abi_align(cls);
            int32_t cur_stk = (int32_t)wf_b2_frame_add((uint32_t)*stk, 0u, align);
            (void)wf_b2_soa_push_m(&stack[*nstack + 1u], WF_MOP2_STK_ARG, (uint8_t)m_w0, 0u, 0u, i, ni, sf->op0[av], ni,
                                   ni, cur_stk + (int32_t)m_off0, 0u);
            *nstack += 1u;
            if (sf->op[av] == WF_IR_OP_AGG_MAKE2)
            {
                (void)wf_b2_soa_push_m(&stack[*nstack + 1u], WF_MOP2_STK_ARG, (uint8_t)m_w1, 0u, 0u, i, ni, sf->op1[av],
                                       ni, ni, cur_stk + 8, 0u);
                *nstack += 1u;
            }
            *stk = (int32_t)wf_b2_frame_add((uint32_t)cur_stk, size, 8u);
            handled = true;
        }
    }
    return handled;
}

// The general call: aggregates by their classes, long double and __int128 as well (System V x86-64 psABI 3.2.3). Stack
// arguments first, then the register arguments, then the call, as wf_b2_soa_match_call has them, and what the callee
// returned an aggregate in, stored to a copy whose address is the call's value (or read straight from registers by agg.get).
static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_call_abi(const WfOptSoAFunc* sf, WfB2SoaCtx* ctx,
                                                         const uint64_t* live_bar_bits, uint8_t* folded,
                                                         uint64_t* match_bits, WfOptMop* cur_m, uint32_t* frame_off,
                                                         uint32_t b, uint32_t i, uint8_t op, uint8_t w, uint32_t vd)
{
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->val_count;
    const uint32_t aoff = wf_ir_aux_lo(sf->imm_u64[i]);
    const uint32_t acnt = wf_ir_aux_hi(sf->imm_u64[i]);
    const uint32_t meta = sf->meta[i];
    const uint32_t first = meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    const WfOptConst128* next = first != 0u ? &fn->const_pool[first - 1u] : NULL;
    const bool returns_agg = sf->ty[i] == WF_IR_TY_AGG && next != NULL;
    const uint32_t ret_size = returns_agg ? (uint32_t)next->lo : 0u;
    const uint8_t ret_cls = returns_agg ? (uint8_t)next->hi : (uint8_t)WF_IR_ABI_NONE;
    const bool hidden = wf_ir_abi_in_memory(ret_cls);
    const bool unpacked =
        BUSTER_UNLIKELY(sf->has_agg_ops) && returns_agg && !hidden && wf_b2_soa_agg_unpack_info(sf, ctx, b, i, NULL);
    const bool lands = returns_agg && !unpacked && ctx->has_any_alloca && ctx->alloca_off[i] != 0u; // in the variable that takes it
    const int32_t result = unpacked ? 0 : lands ? -(int32_t)ctx->alloca_off[i] : returns_agg ? wf_b2_soa_frame_object(frame_off, ret_size) : 0;
    next += returns_agg ? 1 : 0;
    WfOptMop regs[80];
    WfOptMop stack[72];
    uint32_t nregs = 0u;
    uint32_t nstack = 0u;
    uint32_t gprs = 0u;
    uint32_t xmms = 0u;
    uint32_t signs = (meta >> BUSTER_WF_IR_CALL_SIGNED_SHIFT) & BUSTER_WF_IR_CALL_SIGNED_MASK; // the next narrow argument's first
    int32_t stk = 0;
    if (hidden)
    {
        (void)wf_b2_soa_push_m(&regs[nregs + 1u], WF_MOP2_ARG_MOV, 8u, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_VMOP_F_MEM_FRAME, i, ni, ni,
                               ni, ni, result, 0u);
        nregs += 1u;
        gprs += 1u;
    }
    for (uint32_t q = 0u; q < acnt; q += 1u)
    {
        const uint32_t av = fn->call_args[aoff + q];
        const uint8_t ty = sf->ty[av];
        const bool agg = ty == WF_IR_TY_AGG && next != NULL;
        const uint32_t size = agg ? (uint32_t)next->lo : wf_b2_type_width(ty);
        const uint8_t cls = agg                        ? (uint8_t)next->hi
                            : ty == WF_IR_TY_I128      ? (uint8_t)WF_IR_ABI_INT_INT
                            : ty == WF_IR_TY_F80       ? (uint8_t)WF_IR_ABI_X87
                            : ty == WF_IR_TY_V128      ? (uint8_t)WF_IR_ABI_VEC16
                            : ty == WF_IR_TY_V256      ? (uint8_t)WF_IR_ABI_VEC32
                            : ty == WF_IR_TY_V512      ? (uint8_t)WF_IR_ABI_VEC64
                            : wf_b2_type_rclass(ty) == WF_B2_RC_XMM ? (uint8_t)WF_IR_ABI_SSE
                                                                      : (uint8_t)WF_IR_ABI_INT;
        const uint32_t g0 = gprs;
        const uint32_t x0 = xmms;
        next += agg ? 1 : 0;
        const bool is_signed = wf_ir_type_is_narrow(ty) && (signs & 1u) != 0u;
        signs >>= wf_ir_type_is_narrow(ty) ? 1u : 0u;
        const bool in_regs = cls != WF_IR_ABI_EMPTY && wf_ir_abi_takes_regs(cls, &gprs, &xmms);
        const bool handled_make = BUSTER_UNLIKELY(sf->has_agg_ops) && agg && av < sf->inst_count &&
                                  ctx->inst_bb[av] == b &&
                                  (sf->op[av] == WF_IR_OP_AGG_MAKE || sf->op[av] == WF_IR_OP_AGG_MAKE2) &&
                                  wf_b2_soa_call_agg_make_cold(sf, ctx, folded, match_bits, regs, &nregs, stack,
                                                               &nstack, i, av, cls, size, in_regs, g0, x0, &stk);
        if (!handled_make)
        {
            WfB2SoaPlace from = { .base = av };
            if (agg && (in_regs ? wf_b2_soa_loads_source(sf, ctx, live_bar_bits, b, i, av, cls, size)
                                : wf_b2_soa_reads_source(sf, ctx, live_bar_bits, b, i, av)))
            {
                // COPY has a register for its source, ARG_MOV also a place in the frame.
                from = in_regs ? wf_b2_soa_place(sf, ctx, folded, match_bits, b, sf->op0[av]) : (WfB2SoaPlace){ .base = sf->op0[av] };
                wf_b2_soa_fold(folded, match_bits, av);
                ctx->use_cnt[av] = 0u;
            }
            if (cls == WF_IR_ABI_EMPTY)
            {
                // GNU C's empty struct takes no room.
            }
            else if (in_regs)
            {
                uint32_t g = g0;
                uint32_t x = x0;
                for (uint32_t part = 0u; part < 2u; part += 1u)
                {
                    const uint8_t kind = wf_ir_abi_part(cls, part);
                    const uint8_t reg = kind == 1u ? wf_b2_sysv_gpr_args[g < 6u ? g : 5u] : (uint8_t)(BUSTER_WF_B2_XMM_BASE + x);
                    g += kind == 1u ? 1u : 0u;
                    x += kind > 1u ? 1u : 0u;
                    if (kind != 0u)
                    {
                        const bool half = ty == WF_IR_TY_I128;
                        const uint8_t aw = agg ? wf_ir_abi_part_bytes(cls) : half ? 8u : wf_b2_type_width(ty);
                        const uint32_t how = from.frame ? 0u : agg ? BUSTER_WF_B2_ARG_AT : half ? BUSTER_WF_B2_ARG_HALF : 0u;
                        (void)wf_b2_soa_push_m(&regs[nregs + 1u], WF_MOP2_ARG_MOV, aw,
                                               (uint8_t)(reg | (is_signed ? BUSTER_WF_B2_ARG_SIGNED : 0u)),
                                               (uint8_t)((agg ? BUSTER_WF_VMOP_F_HAS_MEM : 0u) | (from.frame ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u)), i, ni,
                                               from.base, ni, ni, from.disp + (agg || half ? (int32_t)(8u * part) : 0), how);
                        nregs += 1u;
                    }
                }
            }
            else
            {
                const uint32_t align = ty == WF_IR_TY_I128 ? 16u : wf_ir_abi_align(cls);
                stk = (int32_t)wf_b2_frame_add((uint32_t)stk, 0u, align);
                if (agg && size != 0u)
                {
                    const uint8_t mop = size <= BUSTER_WF_B2_SMALL_COPY ? WF_MOP2_COPY : WF_MOP2_MEMCPY;
                    const uint8_t width = mop == WF_MOP2_COPY ? wf_b2_copy_piece(size, wf_ir_abi_align(wf_ir_abi_base(cls))) : 0u; // one with a vector is aligned to it
                    (void)wf_b2_soa_push_m(&stack[nstack + 1u], mop, width, BUSTER_WF_B2_OUTGOING,
                                           BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_IMM, i, ni, ni, from.base, ni, stk, size);
                    nstack += 1u;
                }
                else if (!agg)
                {
                    (void)wf_b2_soa_push_m(&stack[nstack + 1u], WF_MOP2_STK_ARG, wf_b2_type_width(ty), 0u, 0u, i, ni, av, ni, ni, stk, 0u);
                    nstack += 1u;
                }
                stk = (int32_t)wf_b2_frame_add((uint32_t)stk, size, 8u);
            }
        }
    }
    if (returns_agg && !unpacked)
    {
        cur_m = lands ? cur_m
                      : wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_FRAME, 8u, 0u, BUSTER_WF_VMOP_F_HAS_MEM | BUSTER_WF_VMOP_F_MEM_FRAME, i, vd, ni, ni, ni,
                                         result, 0u);
        if (!hidden && ret_cls != WF_IR_ABI_EMPTY)
        {
            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RESULT, 0u, ret_cls, BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_MEM_FRAME, i,
                                     ni, ni, ni, ni, result, ret_size);
        }
    }
    const uint8_t al = (meta & BUSTER_WF_IR_CALL_MAYBE_VARIADIC) != 0u ? (uint8_t)(1u + xmms) : 0u;
    const uint8_t how = sf->ty[i] == WF_IR_TY_F80 ? BUSTER_WF_B2_RESULT_X87 : sf->ty[i] == WF_IR_TY_I128 ? BUSTER_WF_B2_RESULT_PAIR : 0u;
    cur_m = wf_b2_soa_push_m(cur_m, op == WF_IR_OP_CALL_IND ? WF_MOP2_CALL_IND : WF_MOP2_CALL_REL, returns_agg ? 0u : w,
                             (uint8_t)(al | how), BUSTER_WF_VMOP_F_SIDE_EFFECT, i, returns_agg ? ni : vd,
                             op == WF_IR_OP_CALL_IND ? sf->op0[i] : ni, ni, ni, 0, sf->alias_id[i]);
    cur_m -= nregs;
    memcpy(cur_m, regs, (size_t)nregs * sizeof(WfOptMop));
    cur_m -= nstack;
    memcpy(cur_m, stack, (size_t)nstack * sizeof(WfOptMop));
    return cur_m;
}

// Whether call row I passes or returns anything but plain integers, pointers, float and double.
static inline bool wf_b2_soa_call_is_plain(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, uint32_t i)
{
    return (sf->meta[i] >> BUSTER_WF_IR_CALL_ABI_SHIFT) == 0u && !ctx->has_wide;
}

// Whether row I computes on __int128 or long double: only moves, same-type bitcasts, bitcasts with a vector, loads,
// stores and constants are plain.
static inline bool wf_b2_soa_is_wide(const WfOptSoAFunc* sf, uint32_t i, uint8_t op)
{
    const bool halves = op >= WF_IR_OP_I128_MAKE && op <= WF_IR_OP_I128_HI;
    const bool same_cast = op == WF_IR_OP_BITCAST && sf->ty[i] == sf->ty[sf->op0[i]];
    const bool computes =
        ((op >= WF_IR_OP_ADD && op <= WF_IR_OP_FCMP && !halves) || (op >= WF_IR_OP_TRUNC && op <= WF_IR_OP_BITCAST)) &&
        !same_cast;
    return computes && (wf_b2_type_is_wide(sf->ty[i]) || wf_b2_type_is_wide(sf->ty[sf->op0[i]])) &&
           sf->ty[i] != WF_IR_TY_V128 && sf->ty[sf->op0[i]] != WF_IR_TY_V128;
}

static BUSTER_B2_COLD WfOptMop* wf_b2_soa_match_wide(const WfOptSoAFunc* sf, WfOptMop* cur_m, uint32_t i, uint8_t op,
                                                     uint8_t w, uint32_t vd)
{
    const uint32_t ni = sf->val_count;
    const uint32_t nops = wf_b2_ir_std_op_count(op);
    const bool compares = op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP;
    const uint8_t pred = compares ? (uint8_t)wf_ir_aux_lo(sf->imm_u64[i]) : 0u;
    const uint8_t traps = op >= WF_IR_OP_SDIV && op <= WF_IR_OP_UREM ? BUSTER_WF_VMOP_F_SIDE_EFFECT : 0u;
    return wf_b2_soa_push_m(cur_m, WF_MOP2_WIDE, w, 0u, traps, i, vd, sf->op0[i], nops > 1u ? sf->op1[i] : ni,
                            nops > 2u ? sf->op2[i] : ni, 0, wf_b2_wide_pack(op, pred, sf->ty[sf->op0[i]], sf->ty[i]));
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
    const uint32_t ni = sf->val_count;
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
        // One field holds the immediate or a RIP-relative operand's symbol, not both (as STORE_MI below).
        if (sf->op[rhs] == WF_IR_OP_ICONST && wf_b2_fits_i32(sf->imm_u64[rhs]) && am.mem_flags != BUSTER_WF_VMOP_F_MEM_RIP)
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
    const uint32_t ni = sf->val_count;
    const uint8_t* const restrict sf_op = sf->op;
    const uint32_t* const restrict sf_op0 = sf->op0;
    const uint32_t* const restrict sf_op1 = sf->op1;
    const uint64_t* const restrict sf_imm = sf->imm_u64;
    uint32_t* const restrict use_cnt = ctx->use_cnt;
    const uint32_t* const restrict inst_bb = ctx->inst_bb;

    if (op == WF_IR_OP_AND && !ctx->has_bmi1)
    {
        // Baseline x86-64: the plain forms.
    }
    else if (op == WF_IR_OP_AND)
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
                            reg_op, am.base_v, am.idx_v, am.disp, wf_b2_soa_folded_aux(&am, fl));
}

// Outlined integer ALU matcher (ADD/SUB/MUL/AND/OR/XOR; compact hot RI/RR path!).
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_alu(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                        const uint64_t* restrict live_bar_bits,
                                                        uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                        WfOptMop* cur_m, uint32_t b, uint32_t i, uint8_t op, uint8_t w,
                                                        uint32_t vd)
{
    const uint32_t ni = sf->val_count;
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
                            (uint8_t)(BUSTER_WF_VMOP_F_HAS_MEM | am.mem_flags), i, sf->val_count, ca, am.base_v,
                            am.idx_v, am.disp, wf_b2_soa_folded_aux(&am, cb));
}

static BUSTER_B2_COLD_PMOST WfOptMop* wf_b2_soa_match_cond_br_other(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                              uint8_t* restrict folded, uint64_t* restrict match_bits,
                                                              WfOptMop* cur_m, uint32_t b, uint32_t i, uint32_t cond,
                                                              uint8_t cop, bool block_fold)
{
    const uint32_t ni = sf->val_count;
    if (!block_fold && cop == WF_IR_OP_FCMP && ctx->use_cnt[cond] == 1u && ctx->inst_bb[cond] == b &&
        !wf_b2_type_is_wide(sf->ty[sf->op0[cond]]))
    {
        wf_b2_soa_fold(folded, match_bits, cond);
        ctx->use_cnt[cond] = 0u;
        bool swap = false;
        const uint8_t cc = wf_b2_fcmp_to_x86_cc(wf_ir_aux_lo(sf->imm_u64[cond]), &swap);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JCC, 0u, wf_b2_pack_cc_scale(cc, 0u, false),
                                 BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni, ni, ni, ni, (int32_t)sf->op1[i], sf->op2[i]);
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_UCOMIS_RR, wf_b2_type_width(sf->ty[sf->op0[cond]]), 0u,
                                 BUSTER_WF_VMOP_F_SPILL_FOLD, i, ni, swap ? sf->op1[cond] : sf->op0[cond],
                                 swap ? sf->op0[cond] : sf->op1[cond], ni, 0, 0u);
    }
    else if (!block_fold && cop == WF_IR_OP_VEC_BIN && ctx->use_cnt[cond] == 1u && ctx->inst_bb[cond] == b)
    {
        // mask.any or mask.all: no other such row gives a condition.
        wf_b2_soa_fold(folded, match_bits, cond);
        ctx->use_cnt[cond] = 0u;
        const uint8_t cc = wf_b2_mask_cc(wf_ir_vec_what(wf_ir_aux_lo(sf->imm_u64[cond])));
        cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JCC, 0u, wf_b2_pack_cc_scale(cc, 0u, false), BUSTER_WF_VMOP_F_SIDE_EFFECT, i, ni, ni, ni, ni, (int32_t)sf->op1[i], sf->op2[i]);
        cur_m = wf_b2_soa_push_mask_test(sf, ctx, folded, match_bits, cur_m, i, cond);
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
                            sf->val_count, am.disp, wf_b2_soa_folded_aux(&am, s));
}

// The largest size of a row's or a home's value, if that is 16, 32 or 64 bytes, else 0. *MASKS says whether one is a mask.
static uint8_t wf_b2_soa_widest(const WfOptSoAFunc* sf, bool* masks)
{
    // Of the low 6 bits of a type, a bit for each of the three sizes and one for masks.
    static const uint8_t sizes[64] __attribute__((aligned(64))) = {
        [WF_IR_TY_I128] = 1u, [WF_IR_TY_F80] = 1u, [WF_IR_TY_V128] = 1u, [WF_IR_TY_V256] = 2u, [WF_IR_TY_V512] = 4u,
        [WF_IR_TY_K8] = 8u,   [WF_IR_TY_K16] = 8u, [WF_IR_TY_K32] = 8u,  [WF_IR_TY_K64] = 8u,
    };
    const __m512i v_sizes = _mm512_load_si512((const void*)sizes);
    __m512i v_any = _mm512_setzero_si512();
    for (uint32_t i = 0u; i < sf->val_pad; i += 64u)
    {
        v_any = _mm512_or_si512(v_any, _mm512_permutexvar_epi8(_mm512_load_si512((const void*)(sf->ty + i)), v_sizes));
    }
    const bool any64 = _mm512_test_epi8_mask(v_any, _mm512_set1_epi8(4)) != 0u;
    const bool any32 = _mm512_test_epi8_mask(v_any, _mm512_set1_epi8(2)) != 0u;
    const bool any16 = _mm512_test_epi8_mask(v_any, _mm512_set1_epi8(1)) != 0u;
    *masks = _mm512_test_epi8_mask(v_any, _mm512_set1_epi8(8)) != 0u;
    return any64 ? 64u : any32 ? 32u : any16 ? 16u : 0u;
}

static inline bool wf_b2_soa_is_written_home(uint32_t v, uint32_t ni, uint32_t home_end, const uint8_t* hw_written_bb)
{
    return v >= ni && v < home_end && hw_written_bb[v - ni] != 0u;
}

static bool wf_b2_soa_ptr_reads_written_home(const WfOptSoAFunc* sf, uint32_t ni, uint32_t home_end, uint32_t ptr_v,
                                             const uint8_t* hw_written_bb)
{
    bool reads = wf_b2_soa_is_written_home(ptr_v, ni, home_end, hw_written_bb);
    uint32_t cur = ptr_v;
    for (uint32_t depth = 0u; !reads && depth < 3u && cur < ni && sf->op[cur] == WF_IR_OP_PTRADD; depth += 1u)
    {
        const uint32_t p0 = sf->op0[cur];
        const uint32_t p1 = sf->op1[cur];
        reads = wf_b2_soa_is_written_home(p0, ni, home_end, hw_written_bb) ||
                wf_b2_soa_is_written_home(p1, ni, home_end, hw_written_bb);
        if (!reads && p1 < ni && sf->op[p1] == WF_IR_OP_SHL)
        {
            reads = wf_b2_soa_is_written_home(sf->op0[p1], ni, home_end, hw_written_bb);
        }
        cur = p0;
    }
    return reads;
}

// Guard COND_BR folding when block b has live home_writes (WF_MOP2_HOME_MOV runs right before COND_BR's vmops).
static BUSTER_B2_NOINLINE bool wf_b2_soa_cond_reads_written_home(const WfOptSoAFunc* sf, uint32_t cond,
                                                                 const uint8_t* hw_written_bb)
{
    const uint32_t ni = sf->inst_count;
    const uint32_t home_end = ni + sf->home_count;
    bool reads = wf_b2_soa_is_written_home(cond, ni, home_end, hw_written_bb);
    if (!reads && cond < ni && (sf->op[cond] == WF_IR_OP_ICMP || sf->op[cond] == WF_IR_OP_FCMP || sf->op[cond] == WF_IR_OP_VEC_BIN))
    {
        const uint32_t ca = sf->op0[cond];
        const uint32_t cb = sf->op1[cond];
        reads = wf_b2_soa_is_written_home(ca, ni, home_end, hw_written_bb) ||
                wf_b2_soa_is_written_home(cb, ni, home_end, hw_written_bb);
        if (!reads && sf->op[cond] == WF_IR_OP_ICMP)
        {
            // What else the branch can take in: an AND that is compared with 0, and a load on the right.
            const bool a_zero = ca < ni && sf->op[ca] == WF_IR_OP_ICONST && sf->imm_u64[ca] == 0u;
            const bool b_zero = cb < ni && sf->op[cb] == WF_IR_OP_ICONST && sf->imm_u64[cb] == 0u;
            const uint32_t bits = b_zero ? ca : a_zero ? cb : BUSTER_WF_IR_VAL_NONE;
            if (bits < ni && sf->op[bits] == WF_IR_OP_AND)
            {
                reads = wf_b2_soa_is_written_home(sf->op0[bits], ni, home_end, hw_written_bb) ||
                        wf_b2_soa_is_written_home(sf->op1[bits], ni, home_end, hw_written_bb);
            }
            else if (cb < ni && sf->op[cb] == WF_IR_OP_LOAD)
            {
                reads = wf_b2_soa_ptr_reads_written_home(sf, ni, home_end, sf->op0[cb], hw_written_bb);
            }
        }
    }
    return reads;
}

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
    // These become several instructions or a library call, and may use every register a call may.
    [WF_MOP2_MEMCPY] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_MEMMOVE] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_MEMSET] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_ATOMIC_RMW] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_VA_START] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_VA_ARG] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_VA_COPY] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_WIDE] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_X86_SYS] = { UINT32_C(0x00000004), UINT32_C(1) },
    [WF_MOP2_RESULT] = { 0u, 0u }, // right after its call, which has the hazard
    // K-RA gives these scratch registers.
    [WF_MOP2_COPY] = { UINT32_C(0x80000001), 0u },
    [WF_MOP2_JMP_TABLE] = { UINT32_C(0x80000001), 0u },
    [WF_MOP2_HOME_MOV] = { UINT32_C(0x80000001), 0u },
};

// Coalesce eligible in-block home writes directly into defining vmops and emit remaining writes as WF_MOP2_HOME_MOV.
static BUSTER_B2_NOINLINE WfOptMop* wf_b2_soa_match_block_homes(
    const WfOptSoAFunc* sf, const WfOptFunc* fn, WfB2SoaCtx* ctx, uint32_t b, WfOptMop* cur_m, WfOptMop* term_m,
    WfOptMop* end_m, const uint64_t* restrict no_coal_bits, const uint8_t* restrict hw_written_bb,
    uint32_t* restrict home_last_read, uint32_t* restrict def_vmop, uint32_t* restrict coal_alias,
    uint32_t* restrict coal_list, uint32_t* term_tmp_used)
{
    const WfOptBlock* const blk = &fn->blocks[b];
    const uint32_t ni = sf->inst_count;
    const uint32_t home_end = ni + sf->home_count;
    const uint32_t nval = sf->val_count;
    const uint32_t body_cnt = (uint32_t)(term_m - cur_m);
    const uint32_t total_cnt = (uint32_t)(end_m - cur_m);

    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
    {
        const uint32_t hwi = blk->hw_off + k;
        if (ctx->hw_live[hwi] != 0u)
        {
            const WfOptHomeWrite hw = fn->home_writes[hwi];
            home_last_read[hw.home] = 0u;
            if (hw.val < ni)
            {
                def_vmop[hw.val] = UINT32_MAX;
            }
        }
    }
    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
    {
        const uint32_t hwi = blk->hw_off + k;
        if (ctx->hw_live[hwi] != 0u)
        {
            const uint32_t sv = fn->home_writes[hwi].val;
            if (sv >= ni && sv < home_end && hw_written_bb[sv - ni] != 0u)
            {
                home_last_read[sv - ni] = UINT32_MAX;
            }
        }
    }

    uint32_t last_call_idx = 0u;
    uint32_t term_hv = UINT32_MAX;
    for (uint32_t idx = 0u; idx < total_cnt; idx += 1u)
    {
        const WfOptMop* const m = cur_m + idx;
        if (idx < body_cnt)
        {
            if (m->v_dst < ni)
            {
                def_vmop[m->v_dst] = idx;
            }
            // wf_b2_soa_over_calls relies on this: no home is written in front of a call in its block.
            if ((wf_b2_soa_mop_info[m->op].haz & 0xFFFFu) != 0u)
            {
                last_call_idx = idx;
            }
        }
        const uint32_t s0 = m->v_src0;
        const uint32_t s1 = m->v_src1;
        const uint32_t s2 = m->v_src2;
        if (s0 >= ni && s0 < home_end && hw_written_bb[s0 - ni] != 0u)
        {
            if (home_last_read[s0 - ni] < idx + 1u)
            {
                home_last_read[s0 - ni] = idx + 1u;
            }
            if (idx >= body_cnt)
            {
                term_hv = s0;
            }
        }
        if (s1 >= ni && s1 < home_end && hw_written_bb[s1 - ni] != 0u)
        {
            if (home_last_read[s1 - ni] < idx + 1u)
            {
                home_last_read[s1 - ni] = idx + 1u;
            }
            if (idx >= body_cnt)
            {
                term_hv = s1;
            }
        }
        if (s2 >= ni && s2 < home_end && hw_written_bb[s2 - ni] != 0u)
        {
            if (home_last_read[s2 - ni] < idx + 1u)
            {
                home_last_read[s2 - ni] = idx + 1u;
            }
            if (idx >= body_cnt)
            {
                term_hv = s2;
            }
        }
    }

    uint32_t ncoal = 0u;
    uint32_t n_mov = 0u;
    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
    {
        const uint32_t hwi = blk->hw_off + k;
        if (ctx->hw_live[hwi] == 0u)
        {
            continue;
        }
        const WfOptHomeWrite hw = fn->home_writes[hwi];
        const uint32_t h = hw.home;
        const uint32_t hv = ni + h;
        const uint32_t val = hw.val;
        bool coalesced = false;
        if (val < ni && ctx->inst_bb[val] == b && !wf_b2_bit_get(no_coal_bits, val) && coal_alias[val] == UINT32_MAX)
        {
            const uint8_t vop = sf->op[val];
            const uint8_t rtag = wf_b2_soa_op_remat_lut[vop];
            const bool is_rm = (rtag == 1u) || (rtag == 2u && sf->op0[val] == BUSTER_WF_IR_VAL_NONE);
            const bool ok_op = vop != WF_IR_OP_PHI && vop != WF_IR_OP_PHI2 && vop != WF_IR_OP_UNDEF &&
                               (vop != WF_IR_OP_PARAM || (b == 0u && fn->blocks[0].pred_count == 0u)) &&
                               (!is_rm || ctx->use_cnt[val] <= 1u);
            if (ok_op)
            {
                const uint32_t didx = def_vmop[val];
                if (didx < body_cnt && cur_m[didx].v_dst == val && didx >= last_call_idx &&
                    home_last_read[h] <= didx + 1u)
                {
                    WfOptMop* const dm = cur_m + didx;
                    bool conflict = false;
                    if (home_last_read[h] == didx + 1u && (dm->flags & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u &&
                        dm->v_src0 != hv && (dm->v_src1 == hv || dm->v_src2 == hv))
                    {
                        if ((dm->flags & BUSTER_WF_VMOP_F_COMMUT) != 0u && dm->v_src1 == hv && dm->v_src2 != hv)
                        {
                            const uint32_t tmp = dm->v_src0;
                            dm->v_src0 = dm->v_src1;
                            dm->v_src1 = tmp;
                        }
                        else
                        {
                            conflict = !wf_b2_soa_write_over(dm, hv);
                        }
                    }
                    if (!conflict)
                    {
                        dm->v_dst = hv;
                        coal_alias[val] = hv;
                        coal_list[ncoal] = val;
                        ncoal += 1u;
                        ctx->use_cnt[hv] += ctx->use_cnt[val];
                        ctx->hw_at[hwi] = didx;
                        coalesced = true;
                    }
                }
            }
        }
        if (!coalesced)
        {
            n_mov += 1u;
        }
    }

    if (ncoal > 0u)
    {
        for (uint32_t idx = 0u; idx < total_cnt; idx += 1u)
        {
            WfOptMop* const m = cur_m + idx;
            if (m->v_src0 < ni && coal_alias[m->v_src0] != UINT32_MAX)
            {
                m->v_src0 = coal_alias[m->v_src0];
            }
            if (m->v_src1 < ni && coal_alias[m->v_src1] != UINT32_MAX)
            {
                m->v_src1 = coal_alias[m->v_src1];
            }
            if (m->v_src2 < ni && coal_alias[m->v_src2] != UINT32_MAX)
            {
                m->v_src2 = coal_alias[m->v_src2];
            }
        }
        if (BUSTER_UNLIKELY(ctx->agg_pref_cnt > 0u))
        {
            BUSTER_B2_NOVEC
            for (uint32_t ap = 0u; ap < ctx->agg_pref_cnt; ap += 1u)
            {
                const uint32_t av = ctx->agg_pref_val[ap];
                if (av < ni && coal_alias[av] != UINT32_MAX)
                {
                    ctx->agg_pref_val[ap] = coal_alias[av];
                }
            }
        }
    }

    if (n_mov > 0u)
    {
        // wf_b2_soa_build_func numbers a copy for every terminator that may need one. If it had none left, wf_b2_soa_match
        // gives up on the function, whose terminator would read the home's new value.
        const bool need_snap = (term_hv != UINT32_MAX) && (home_end + *term_tmp_used < nval);
        *term_tmp_used += term_hv != UINT32_MAX && !need_snap ? 1u : 0u;
        const uint32_t n_ins = n_mov + (need_snap ? 1u : 0u);
        WfOptMop* const new_cur = cur_m - n_ins;
        if (body_cnt > 0u)
        {
            memmove(new_cur, cur_m, (size_t)body_cnt * sizeof(WfOptMop));
        }
        WfOptMop* dst_m = term_m - n_ins;
        if (need_snap)
        {
            const uint32_t tv = home_end + *term_tmp_used;
            ctx->tmp_at[2u * *term_tmp_used] = b;
            ctx->tmp_at[2u * *term_tmp_used + 1u] = (uint32_t)(dst_m - new_cur);
            *term_tmp_used += 1u;
            for (WfOptMop* tm = term_m; tm < end_m; tm += 1)
            {
                if (tm->v_src0 == term_hv)
                {
                    tm->v_src0 = tv;
                }
                if (tm->v_src1 == term_hv)
                {
                    tm->v_src1 = tv;
                }
                if (tm->v_src2 == term_hv)
                {
                    tm->v_src2 = tv;
                }
            }
            // All 8 bytes, whatever the home's type: a spill slot has as many, and the terminator reads only its own.
            (void)wf_b2_soa_push_m(dst_m + 1, WF_MOP2_MOV_RR, 8u, 0u, 0u, BUSTER_WF_IR_VAL_NONE, tv, term_hv, nval,
                                   nval, 0, 0u);
            dst_m += 1;
        }
        for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
        {
            const uint32_t hwi = blk->hw_off + k;
            if (ctx->hw_live[hwi] == 0u)
            {
                continue;
            }
            const WfOptHomeWrite hw = fn->home_writes[hwi];
            const uint32_t hv = ni + hw.home;
            uint32_t sv = hw.val;
            if (sv < ni && coal_alias[sv] == hv)
            {
                continue;
            }
            if (sv < ni && coal_alias[sv] != UINT32_MAX)
            {
                sv = coal_alias[sv];
            }
            ctx->hw_at[hwi] = (uint32_t)(dst_m - new_cur);
            (void)wf_b2_soa_push_m(dst_m + 1, WF_MOP2_HOME_MOV, wf_b2_type_width(sf->ty[hv]), 0u, 0u,
                                   BUSTER_WF_IR_VAL_NONE, hv, sv, nval, nval, 0, 0u);
            dst_m += 1;
        }
        cur_m = new_cur;
    }

    for (uint32_t c = 0u; c < ncoal; c += 1u)
    {
        coal_alias[coal_list[c]] = UINT32_MAX;
    }
    return cur_m;
}

static BUSTER_B2_PROMO_COLD_PMOST uint32_t wf_b2_soa_count_agg_make2_cold(const WfOptSoAFunc* sf)
{
    const uint32_t ni = sf->inst_count;
    const __m512i v_m2 = _mm512_set1_epi8((char)WF_IR_OP_AGG_MAKE2);
    uint32_t extra = 0u;
    for (uint32_t k = 0u; k < ni; k += 64u)
    {
        const uint32_t rem = ni - k;
        const __mmask64 km = rem >= 64u ? UINT64_MAX : ((UINT64_C(1) << rem) - UINT64_C(1));
        const __m512i vop = _mm512_maskz_loadu_epi8(km, (const void*)(sf->op + k));
        extra += (uint32_t)__builtin_popcountll((uint64_t)_mm512_mask_cmpeq_epi8_mask(km, vop, v_m2));
    }
    return extra;
}

static BUSTER_B2_NOINLINE bool wf_b2_soa_match(WfOptB2Work* work, const WfOptSoAFunc* sf, WfOptB2FuncOut* out,
                                               WfB2SoaCtx* ctx)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nb = fn->block_count;
    const uint32_t ni = sf->inst_count;
    const uint32_t np = sf->inst_pad;
    const uint32_t nh = sf->home_count;
    const uint32_t nval = sf->val_count;
    const uint32_t pwords = np >> 6;
    const uint32_t nb_nz = nb == 0u ? 1u : nb;
    ctx->live_bits = out->live_bits;

    // Single bulk arena slab (ZERO rem_uses copy — ctx->use_cnt updated in place for folded/remats!).
    const uint32_t agg_extra = BUSTER_UNLIKELY(sf->has_agg_ops) ? wf_b2_soa_count_agg_make2_cold(sf) : 0u;
    const uint32_t vmop_cap =
        (ni * 2u + agg_extra + fn->call_arg_count * 2u + fn->home_write_count + nb * 3u + 64u + 15u) & ~15u;
    const size_t sz_fold = wf_b2_soa_align64((size_t)ni + 1u);
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_zero = sz_fold + sz_nb4 * 2u;
    const size_t sz_pw = wf_b2_soa_align64((size_t)(pwords + 2u) * sizeof(uint64_t));
    const size_t sz_alloca = ctx->has_any_alloca ? wf_b2_soa_align64((size_t)np * sizeof(uint32_t)) : 0u;
    const size_t sz_rev = wf_b2_soa_align64((size_t)vmop_cap * sizeof(WfOptMop));
    const size_t sz_h_nocoal = nh > 0u ? sz_pw : 0u;
    const size_t sz_h_wr = nh > 0u ? wf_b2_soa_align64((size_t)nh + 1u) : 0u;
    const size_t sz_h_lr = nh > 0u ? wf_b2_soa_align64((size_t)nh * sizeof(uint32_t)) : 0u;
    const size_t sz_h_ni = nh > 0u ? wf_b2_soa_align64((size_t)(ni + 1u) * sizeof(uint32_t)) : 0u;
    const size_t total_sz =
        sz_zero + sz_pw * 2u + sz_alloca + sz_rev + sz_h_nocoal + sz_h_wr + sz_h_lr * 2u + sz_h_ni * 2u;
    uint8_t* const slab = (uint8_t*)wf_b2_soa_alloc(&work->arena, total_sz);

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
        off += sz_rev;
        uint64_t* const restrict no_coal_bits = nh > 0u ? (uint64_t*)(slab + off) : NULL;
        off += sz_h_nocoal;
        uint8_t* const restrict hw_written_bb = nh > 0u ? (slab + off) : NULL;
        off += sz_h_wr;
        uint32_t* const restrict home_last_read = nh > 0u ? (uint32_t*)(slab + off) : NULL;
        off += sz_h_lr;
        uint32_t* const restrict coal_list = nh > 0u ? (uint32_t*)(slab + off) : NULL;
        off += sz_h_lr;
        uint32_t* const restrict def_vmop = nh > 0u ? (uint32_t*)(slab + off) : NULL;
        off += sz_h_ni;
        uint32_t* const restrict coal_alias = nh > 0u ? (uint32_t*)(slab + off) : NULL;

        if (nh > 0u)
        {
            memset(no_coal_bits, 0, sz_h_nocoal);
            memset(hw_written_bb, 0, sz_h_wr);
            memset(coal_alias, 0xFF, (size_t)ni * sizeof(uint32_t));
            if (out->live_in_xbb_val != NULL)
            {
                for (uint32_t x = 0u; x < out->live_in_xbb_count; x += 1u)
                {
                    const uint32_t v = out->live_in_xbb_val[x];
                    if (v < ni)
                    {
                        wf_b2_bit_set(no_coal_bits, v);
                    }
                }
            }
            for (uint32_t pi_idx = 0u; pi_idx < ctx->phi_bb_count; pi_idx += 1u)
            {
                const uint32_t pb = ctx->phi_rpo_blocks[pi_idx];
                const WfOptBlock* const pblk = &fn->blocks[pb];
                for (uint32_t pi = pblk->inst_off; pi < pblk->inst_off + pblk->phi_count; pi += 1u)
                {
                    if (!wf_b2_bit_get(out->live_bits, pi))
                    {
                        continue;
                    }
                    if (sf->op[pi] == WF_IR_OP_PHI2)
                    {
                        if (sf->op0[pi] < ni)
                        {
                            wf_b2_bit_set(no_coal_bits, sf->op0[pi]);
                        }
                        if (sf->op1[pi] < ni)
                        {
                            wf_b2_bit_set(no_coal_bits, sf->op1[pi]);
                        }
                    }
                    else
                    {
                        const uint32_t poff = wf_ir_aux_lo(sf->imm_u64[pi]);
                        const uint32_t pcnt = wf_ir_aux_hi(sf->imm_u64[pi]);
                        for (uint32_t a = 0u; a < pcnt; a += 1u)
                        {
                            const uint32_t av = fn->phi_args[poff + a];
                            if (av < ni)
                            {
                                wf_b2_bit_set(no_coal_bits, av);
                            }
                        }
                    }
                }
            }
        }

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
        const uint8_t widest = wf_b2_soa_widest(sf, &ctx->has_masks);
        ctx->has_wide = widest != 0u;
        ctx->wide_bytes = widest > 16u ? widest : 0u;
        uint32_t frame_off = 0u;
        if (__builtin_expect(ctx->has_any_alloca, 0))
        {
            const uint64_t* const restrict alloca_bits = ctx->alloca_bits;
            memset(alloca_off, 0, sz_alloca); // a parameter or a result that goes straight to a variable notes its place there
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
                        frame_off = wf_b2_frame_add(frame_off, sz, al);
                        alloca_off[ai] = frame_off;
                    }
                }
            }
        }
        ctx->frame_off = frame_off;
        ctx->has_unpacked_param = false;
        ctx->agg_pref_overflow = false;
        ctx->agg_pref_cnt = 0u;

        WfOptMop* cur_m = rev + vmop_cap;
        uint32_t term_tmp_used = 0u;
        for (uint32_t ri = rpo_cnt; ri > 0u; ri -= 1u)
        {
            const uint32_t b = rpo_order[ri - 1u];
            const WfOptBlock* const blk = &fn->blocks[b];
            const uint32_t b_start = blk->inst_off + blk->phi_count;
            const uint32_t b1 = blk->inst_off + blk->inst_count;

            bool has_live_hw = false;
            if (nh > 0u && blk->hw_count > 0u)
            {
                for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                {
                    const uint32_t hwi = blk->hw_off + k;
                    if (ctx->hw_live[hwi] != 0u)
                    {
                        has_live_hw = true;
                        hw_written_bb[fn->home_writes[hwi].home] = 1u;
                    }
                }
            }

            WfOptMop* const end_m = cur_m;
            WfOptMop* term_m = cur_m;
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
                        const uint32_t vd = ty != WF_IR_TY_VOID ? i : nval;

                        switch (__builtin_expect(ctx->has_wide, 0) && wf_b2_soa_is_wide(sf, i, op) ? WF_IR_OP_COUNT : op)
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
                                                             BUSTER_WF_VMOP_F_HAS_IMM, i, vd, nval, nval, nval, iv, 0u);
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_MOV_RI64, w, 0u, BUSTER_WF_VMOP_F_HAS_IMM,
                                                             i, vd, nval, nval, nval,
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
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, 0u, 0u, i, vd, p0, nval, nval,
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
                                                             0u, i, vd, p0, sf->op0[p1], nval, 0, 0u);
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_LEA_SIB, w, 0u, 0u, i, vd, p0, p1, nval, 0,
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
                                                         vd, am.base_v, am.idx_v, nval, am.disp, am.sym_id);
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
                                            i, nval, am.base_v, am.idx_v, nval, am.disp,
                                            (uint32_t)(int32_t)(int64_t)sf->imm_u64[val_v]);
                                    }
                                    else
                                    {
                                        cur_m = wf_b2_soa_push_m(
                                            cur_m, WF_MOP2_STORE, sw, wf_b2_pack_cc_scale(0u, am.scale_shift, false),
                                            (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | BUSTER_WF_VMOP_F_HAS_MEM |
                                                      am.mem_flags),
                                            i, nval, am.base_v, am.idx_v, val_v, am.disp, am.sym_id);
                                    }
                                }
                                break;
                            }
                            case WF_IR_OP_BR:
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_JMP, 0u, 0u, BUSTER_WF_VMOP_F_SIDE_EFFECT, i,
                                                         nval, nval, nval, nval, (int32_t)wf_ir_aux_lo(sf->imm_u64[i]),
                                                         0u);
                                break;
                            case WF_IR_OP_COND_BR:
                            {
                                const uint32_t cond = sf->op0[i];
                                const uint8_t cop = sf_op[cond];
                                const bool block_fold =
                                    has_live_hw && wf_b2_soa_cond_reads_written_home(sf, cond, hw_written_bb);
                                if (__builtin_expect(!block_fold && cop == WF_IR_OP_ICMP && use_cnt[cond] == 1u &&
                                                         ctx->inst_bb[cond] == b &&
                                                         !(ctx->has_wide && wf_b2_type_is_wide(sf->ty[sf->op0[cond]])),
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
                                        BUSTER_WF_VMOP_F_SIDE_EFFECT, i, nval, nval, nval, nval, (int32_t)sf->op1[i],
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
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, cw, 0u, 0u, i, nval,
                                                                     sf->op0[ca], sf->op1[ca], nval, 0, 0u);
                                        }
                                        else if (imm == 0 && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE))
                                        {
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_TEST_RR, cw, 0u, 0u, i, nval, ca, ca,
                                                                     nval, 0, 0u);
                                        }
                                        else
                                        {
                                            cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_CMP_RI, cw,
                                                                     wf_b2_pack_cc_scale(0u, 0u, wf_b2_fits_i8(imm)),
                                                                     BUSTER_WF_VMOP_F_HAS_IMM, i, nval, ca, nval, nval,
                                                                     imm, 0u);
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
                                                                 BUSTER_WF_VMOP_F_SPILL_FOLD, i, nval, ca, cb, nval, 0,
                                                                 0u);
                                    }
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_match_cond_br_other(sf, ctx, folded, match_bits, cur_m, b, i,
                                                                          cond, cop, block_fold);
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
                            case WF_IR_OP_SYSCALL:
                                cur_m = wf_b2_soa_match_syscall(sf, fn, cur_m, i, vd);
                                break;
                            case WF_IR_OP_CALL:
                            case WF_IR_OP_CALL_IND:
                                cur_m = __builtin_expect(wf_b2_soa_call_is_plain(sf, ctx, i), 1)
                                            ? wf_b2_soa_match_call(sf, fn, cur_m, i, op, w, vd)
                                            : wf_b2_soa_match_call_abi(sf, ctx, live_bar_bits, folded, match_bits, cur_m, &ctx->frame_off, b, i, op, w, vd);
                                mw = match_bits[w_idx];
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
                                                             BUSTER_WF_VMOP_F_SPILL_FOLD, i, vd, s, nval, nval, 0, 0u);
                                }
                                break;
                            }
                            case WF_IR_OP_PARAM:
                            {
                                const uint8_t cls = (uint8_t)(sf->meta[i] >> BUSTER_WF_IR_ABI_SHIFT);
                                if (__builtin_expect(ty == WF_IR_TY_AGG && wf_ir_abi_part(cls, 0u) + wf_ir_abi_part(cls, 1u) != 0u, 0))
                                {
                                    cur_m = wf_b2_soa_match_param_agg_cold(sf, ctx, folded, match_bits, cur_m, b, i, w, vd);
                                    mw = match_bits[w_idx];
                                }
                                else
                                {
                                    cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_PARAM_IN, w, 0u, 0u, i, vd, nval, nval, nval,
                                                             0, wf_ir_aux_lo(sf->imm_u64[i]));
                                }
                                break;
                            }
                            case WF_IR_OP_RET:
                            {
                                const uint32_t rv = sf->op0[i] < nval ? sf->op0[i] : nval;
                                const uint8_t rw = rv < nval ? wf_b2_type_width(sf->ty[rv]) : 0u;
                                if (__builtin_expect(rv < nval && (rw == 16u || sf->ty[rv] == WF_IR_TY_AGG), 0))
                                {
                                    cur_m = wf_b2_soa_match_ret_agg_cold(sf, ctx, live_bar_bits, folded, match_bits,
                                                                         cur_m, b, i, rv, rw);
                                    mw = match_bits[w_idx];
                                    break;
                                }
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_RET, rw,
                                                         (sf->meta[i] & BUSTER_WF_IR_RET_SIGNED) != 0u ? BUSTER_WF_B2_ARG_SIGNED : 0u,
                                                         BUSTER_WF_VMOP_F_SIDE_EFFECT, i, nval, rv, nval, nval, 0, 0u);
                                break;
                            }
                            case WF_IR_OP_TRUNC:
                            case WF_IR_OP_PTRTOINT:
                            case WF_IR_OP_INTTOPTR:
                            case WF_IR_OP_BITCAST:
                            {
                                const uint8_t mop =
                                    op == WF_IR_OP_TRUNC
                                        ? (uint8_t)WF_MOP2_TRUNC
                                        : (op == WF_IR_OP_BITCAST && sf->ty[i] == sf->ty[sf->op0[i]]
                                               ? (uint8_t)WF_MOP2_MOV_RR
                                               : (uint8_t)WF_MOP2_BITCAST);
                                cur_m = wf_b2_soa_push_m(cur_m, mop, w, 0u, 0u, i, vd, sf->op0[i], nval, nval, 0, 0u);
                                break;
                            }
                            case WF_IR_OP_MEMCPY:
                            case WF_IR_OP_MEMMOVE:
                            case WF_IR_OP_MEMSET:
                            case WF_IR_OP_AGG_LOAD:
                            case WF_IR_OP_AGG_STORE:
                                cur_m = wf_b2_soa_match_memory(sf, ctx, live_bar_bits, folded, match_bits, cur_m, &ctx->frame_off,
                                                               b, i, op, vd);
                                mw = match_bits[w_idx];
                                break;
                            case WF_IR_OP_COUNT:
                                cur_m = wf_b2_soa_match_wide(sf, cur_m, i, op, w, vd);
                                break;
                            case WF_IR_OP_VA_ARG:
                            {
                                const bool agg = ty == WF_IR_TY_AGG;
                                const int32_t at = agg ? wf_b2_soa_frame_object(&ctx->frame_off, 16u) : 0;
                                const uint8_t cls = agg ? (uint8_t)(sf->meta[i] >> BUSTER_WF_IR_ABI_SHIFT)
                                                    : ty == WF_IR_TY_F80  ? (uint8_t)WF_IR_ABI_X87
                                                    : ty == WF_IR_TY_I128 ? (uint8_t)WF_IR_ABI_INT_INT
                                                    : ty == WF_IR_TY_V128 ? (uint8_t)WF_IR_ABI_VEC16
                                                                          : 0u;
                                cur_m = wf_b2_soa_push_m(cur_m, WF_MOP2_VA_ARG, w, cls,
                                                         (uint8_t)(BUSTER_WF_VMOP_F_SIDE_EFFECT | (agg ? BUSTER_WF_VMOP_F_MEM_FRAME : 0u)),
                                                         i, vd, sf->op0[i], nval, nval, at, wf_ir_aux_lo(sf->imm_u64[i]));
                                break;
                            }
                            default:
                                cur_m = wf_b2_soa_match_rare(sf, ctx, live_bar_bits, folded, match_bits, cur_m, b, i,
                                                             op, w, vd);
                                mw = match_bits[w_idx];
                                break;
                        }
                        if (__builtin_expect(i + 1u == b1, 0))
                        {
                            term_m = cur_m;
                        }
                        todo = mw & mask;
                    }
                    if (w_idx == w_lo)
                    {
                        break;
                    }
                }
            }

            if (has_live_hw)
            {
                cur_m = wf_b2_soa_match_block_homes(sf, fn, ctx, b, cur_m, term_m, end_m, no_coal_bits, hw_written_bb,
                                                    home_last_read, def_vmop, coal_alias, coal_list, &term_tmp_used);
                for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                {
                    hw_written_bb[fn->home_writes[blk->hw_off + k].home] = 0u;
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
        ctx->static_alloca_bytes = ctx->frame_off;
        out->static_alloca_bytes = ctx->frame_off;
        out->has_unpacked_param = ctx->has_unpacked_param;
        out->vmops = cur_m;
        out->vmop_count = vmop_cap - base_off;
        ok = ni + nh + term_tmp_used <= nval;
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
    [WF_MOP2_COPY] = (int8_t)0x81u,
    [WF_MOP2_JMP_TABLE] = (int8_t)0x81u,
    [WF_MOP2_HOME_MOV] = (int8_t)0x81u,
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
    [WF_MOP2_MEMCPY] = 2u,
    [WF_MOP2_MEMMOVE] = 2u,
    [WF_MOP2_MEMSET] = 2u,
    [WF_MOP2_ATOMIC_RMW] = 2u,
    [WF_MOP2_VA_START] = 2u,
    [WF_MOP2_VA_ARG] = 2u,
    [WF_MOP2_VA_COPY] = 2u,
    [WF_MOP2_WIDE] = 2u,
    [WF_MOP2_X86_SYS] = 2u,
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
    bool haz_overflow; // more hazards of a kind than haz_psum's field for it counts
    uint32_t nv;
    uint32_t total_phi_in;
    bool is_reducible;
    bool weights_ready;
};

// A hazard word's three counts in 21 bits each, and whether their totals pass what the word's own 16, 8 and 8 bits hold:
// an interval over exactly 256 divisions would look like one over none.
static inline uint64_t wf_b2_soa_haz_wide(uint32_t haz)
{
    return (uint64_t)(haz & 0xFFFFu) | ((uint64_t)((haz >> 16) & 0xFFu) << 21) | ((uint64_t)(haz >> 24) << 42);
}

static inline bool wf_b2_soa_haz_overflows(uint64_t total)
{
    return (total & 0x1FFFFFu) > 0xFFFFu || ((total >> 21) & 0x1FFFFFu) > 0xFFu || (total >> 42) > 0xFFu;
}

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

// What it costs to take the register of V, a vector or a mask, whose uses weigh WEIGHT: nothing for one that can be made again, but for a
// constant mask or one of more than 16 bytes, which each use then loads, only the store that it doesn't need.
static inline uint32_t wf_b2_soa_vector_cost(const WfOptSoAFunc* sf, uint32_t v, uint32_t weight)
{
    const bool loads = (sf->op[v] == WF_IR_OP_FCONST && wf_ir_type_is_wide_vec(sf->ty[v])) || (sf->op[v] == WF_IR_OP_ICONST && wf_ir_type_is_mask(sf->ty[v]));
    return !wf_b2_soa_is_remat(sf, v) ? weight + 1u : loads ? weight : 0u;
}

// The lane of an operand of class RC that dies where value V is made, a vector or a mask, at position S, if an operation makes it that writes
// to a register of its own: it has read its operands by then. 0xFF if there is none, or none of ALLOWED. One that writes over its first operand, which
// is copied for it, must not get another's register. An operand may outlive its block's last operation although its interval ends
// there. Operations with a baseline instruction on 16 bytes are left as they were, and a gather clears its result before it reads its index.
static BUSTER_B2_COLD uint8_t wf_b2_soa_dying_lane(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out, const WfB2SoaRaState* rs, uint8_t rc, uint32_t allowed, uint32_t v,
                                                   uint32_t s, const uint8_t* val_reg)
{
    uint8_t lane = 0xFFu;
    if (v < sf->inst_count && (s & 1u) == 0u)
    {
        const uint32_t k = (s >> 1) - 1u;
        const uint32_t b = ctx->inst_bb[v];
        const WfOptMop* const m = &out->vmops[k];
        const bool inside = k >= out->bb_vmop_off[b] && k + 1u < out->bb_vmop_off[b] + out->bb_vmop_cnt[b];
        const uint32_t what = wf_ir_vec_what(m->aux);
        const bool own = inside && m->v_dst == v && m->op == WF_MOP2_VEC && (m->flags & BUSTER_WF_VMOP_F_TWO_ADDR) == 0u && (m->width > 16u || wf_ir_vec_sse[what] == 0u) &&
                         wf_ir_vec_shapes[what] != WF_VEC_SHAPE_GATHER;
        const uint32_t operands[3] = { m->v_src0, m->v_src1, m->v_src2 };
        for (uint32_t o = 0u; o < 3u && own; o += 1u)
        {
            const uint32_t ov = operands[o];
            const uint8_t reg = ov < sf->val_count && rs->val_end[ov] == s ? val_reg[ov] : (uint8_t)BUSTER_WF_B2_REG_NONE;
            const bool there = wf_b2_reg_rclass(reg) == rc && ((allowed >> wf_b2_reg_lane(reg)) & 1u) != 0u;
            lane = there ? wf_b2_reg_lane(reg) : lane;
        }
    }
    return lane;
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
    if (b != 0u || fn->home_count > 0u)
    {
        const WfOptBlock* const blk = &fn->blocks[b];
        if (b != 0u && blk->phi_count > 0u)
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
                    if ((b != 0u || lv >= fn->inst_count) && lr < BUSTER_WF_B2_PHYS_REG_COUNT)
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

// One bank of registers while values get theirs: the 32 vector registers, or the masks in the first 8 lanes.
typedef struct WfB2SoaBank WfB2SoaBank;
struct WfB2SoaBank
{
    __m512i v_end[2]; // where the values in lanes 0 to 15 and 16 to 31 end
    uint32_t val[32];
    uint32_t busy;
    uint32_t ever;
    bool inited;
};

typedef struct WfB2SoaNonGprState WfB2SoaNonGprState;
struct WfB2SoaNonGprState
{
    WfB2SoaBank banks[2]; // of vectors, and of masks
};

// The lanes of 32, a bit for each in LANES, that hold the least of W0 and W1.
static inline uint32_t wf_b2_soa_least(__m512i w0, __m512i w1, uint32_t lanes, uint32_t* least)
{
    const __m512i v_none = _mm512_set1_epi32(-1);
    const __m512i v0 = _mm512_mask_mov_epi32(v_none, (__mmask16)lanes, w0);
    const __m512i v1 = _mm512_mask_mov_epi32(v_none, (__mmask16)(lanes >> 16), w1);
    *least = _mm512_reduce_min_epu32(_mm512_min_epu32(v0, v1));
    const __m512i v_least = _mm512_set1_epi32((int)*least);
    return lanes & ((uint32_t)_mm512_cmpeq_epi32_mask(w0, v_least) | ((uint32_t)_mm512_cmpeq_epi32_mask(w1, v_least) << 16));
}

// Outlined XMM/K allocator (cold + preserve_most -> 0.34% of SQLite intervals; moves 1.28 KiB to .text.unlikely!).
static BUSTER_B2_COLD_PMOST void wf_b2_soa_alloc_non_gpr(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                         const WfOptB2FuncOut* out, WfB2SoaRaState* rs,
                                                         WfB2SoaNonGprState* st, uint8_t rc, uint32_t v, uint32_t s,
                                                         uint32_t e, uint8_t hz, uint8_t pref, uint8_t tied,
                                                         bool is_rm, uint8_t* val_reg, uint32_t* spilled_v,
                                                         uint32_t* spilled_cnt)
{
    WfB2SoaBank* const bank = &st->banks[rc == WF_B2_RC_K ? 1u : 0u];
    if (!bank->inited)
    {
        bank->v_end[0] = _mm512_setzero_si512();
        bank->v_end[1] = _mm512_setzero_si512();
        for (uint32_t l = 0u; l < 32u; l += 1u)
        {
            bank->val[l] = BUSTER_WF_IR_VAL_NONE;
        }
        bank->busy = 0u;
        bank->ever = 0u;
        bank->inited = true;
    }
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
        // A wide value takes one of xmm16 to xmm31 first, where the function has them: they need no vzeroupper.
        const bool upper = wf_ir_type_is_wide_vec(sf->ty[v]) && (wf_ir_type_isa(WF_IR_TY_V512) & ~sf->base_fn->isa) == 0u;
        const uint32_t allowed = rc == WF_B2_RC_K ? BUSTER_WF_B2_K_ALLOC_MASK : BUSTER_WF_B2_XMM_ALLOC_MASK | (upper ? (uint32_t)BUSTER_WF_B2_XMM_ALLOC_MASK << 16 : 0u);
        const __m512i v_s = _mm512_set1_epi32((int)s);
        bank->busy &= ~((uint32_t)_mm512_cmplt_epu32_mask(bank->v_end[0], v_s) | ((uint32_t)_mm512_cmplt_epu32_mask(bank->v_end[1], v_s) << 16));
        const uint32_t free_m = allowed & ~bank->busy;
        uint8_t lane = 0xFFu;
        if (tied != BUSTER_WF_B2_REG_NONE)
        {
            lane = wf_b2_reg_lane(tied);
        }
        else if (free_m != 0u)
        {
            const uint32_t pbit = wf_b2_reg_rclass(pref) == rc ? UINT32_C(1) << wf_b2_reg_lane(pref) : 0u;
            const uint32_t high = free_m & UINT32_C(0xFFFF0000);
            lane = (uint8_t)__builtin_ctz((free_m & pbit) != 0u ? pbit : high != 0u ? high : free_m);
        }
        else
        {
            lane = wf_b2_soa_dying_lane(sf, ctx, out, rs, rc, allowed, v, s, val_reg);
        }
        if (lane == 0xFFu)
        {
            if (__builtin_expect(!rs->weights_ready, 0))
            {
                wf_b2_soa_ra_ensure_weights(sf, ctx, out, rs);
            }
            const uint32_t* const val_weight = rs->val_weight;
            const uint32_t wv = wf_b2_soa_vector_cost(sf, v, val_weight[v]);
            uint32_t wt_arr[32] __attribute__((aligned(64)));
            memset(wt_arr, 0xFF, sizeof(wt_arr));
            BUSTER_B2_NOVEC
            for (uint32_t todo = allowed; todo != 0u; todo &= todo - 1u)
            {
                const uint32_t l = (uint32_t)__builtin_ctz(todo);
                const uint32_t ov = bank->val[l];
                wt_arr[l] = wf_b2_soa_vector_cost(sf, ov, val_weight[ov]);
            }
            // Of the values with the least weight the one that ends last, as the least of ~end.
            const __m512i v_ones = _mm512_set1_epi32(-1);
            uint32_t min_w = 0u;
            uint32_t not_max_e = 0u;
            const uint32_t min_m = wf_b2_soa_least(_mm512_load_si512((const void*)wt_arr), _mm512_load_si512((const void*)(wt_arr + 16)), allowed, &min_w);
            const uint32_t vic_m = wf_b2_soa_least(_mm512_xor_si512(bank->v_end[0], v_ones), _mm512_xor_si512(bank->v_end[1], v_ones), min_m, &not_max_e);
            const uint8_t vl = (uint8_t)__builtin_ctz(vic_m);
            if (wv > min_w || (wv == min_w && e < ~not_max_e))
            {
                const uint32_t ov = bank->val[vl];
                val_reg[ov] = BUSTER_WF_B2_REG_NONE;
                if (!wf_b2_soa_is_remat(sf, ov))
                {
                    spilled_v[*spilled_cnt] = ov;
                    *spilled_cnt += 1u;
                }
                lane = vl;
            }
        }
        if (lane < 32u)
        {
            const uint32_t lm = UINT32_C(1) << lane;
            bank->busy |= lm;
            bank->ever |= lm;
            bank->v_end[lane >> 4] = _mm512_mask_set1_epi32(bank->v_end[lane >> 4], (__mmask16)(1u << (lane & 15u)), (int)e);
            bank->val[lane] = v;
            val_reg[v] = wf_b2_make_reg(rc, lane);
        }
        else if (!is_rm)
        {
            spilled_v[*spilled_cnt] = v;
            *spilled_cnt += 1u;
        }
    }
}

static BUSTER_B2_COLD uint16_t wf_b2_soa_color_spills(WfOptIrArena* arena, uint32_t lpos, uint32_t np,
                                                          const uint32_t* spilled_v, uint32_t spilled_cnt,
                                                          const uint32_t* val_start, const uint32_t* val_end,
                                                          const uint32_t* val_weight, uint16_t* val_slot,
                                                          bool unshared)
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
                const uint32_t e = unshared ? UINT32_MAX : val_end[v];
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
    const WfB2Slots* slots; // borrowed registers are saved in the emergency slots
    bool in_reg_xbb_ready;
};

// The registers that one operation may borrow when every one of a class is live: for three operands and a result, or for
// a compare-exchange's three operands, with two more for the ones that move out of rax.
#define BUSTER_WF_B2_BORROWED 6u

typedef struct WfB2SoaScratchState WfB2SoaScratchState;
struct WfB2SoaScratchState
{
    uint8_t saved_reg[BUSTER_WF_B2_BORROWED];
    uint32_t saved_cnt;
    bool synced_now;
    bool expired_now;
};

static BUSTER_B2_OUTLINE void wf_b2_soa_emit_sync_rmask(WfB2SoaEmitCtx* ec, uint32_t j)
{
    const uint32_t nval = ec->sf->val_count;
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
        if (kvd < nval)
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
static BUSTER_B2_COLD void wf_b2_soa_emit_spill_store(WfB2SoaEmitCtx* ec, uint8_t mw, uint8_t src_r, uint16_t slot)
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
                        wf_b2_slot_disp(ec->slots, slot),
                        0 };
    wf_b2_emit_pmop(ec->mbuf, sp, wf_b2_cert_move(slot));
}

// The registers whose values end at position POS or later, of those that hold one.
static inline uint64_t wf_b2_soa_used_from(const WfB2SoaEmitCtx* ec, uint32_t pos)
{
    const __m512i v_pos = _mm512_set1_epi32((int)pos);
    uint64_t used = 0u;
    for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 16u)
    {
        used |= (uint64_t)_mm512_cmpge_epu32_mask(_mm512_loadu_si512((const void*)(ec->reg_end_pos + r)), v_pos) << r;
    }
    return used;
}

// Where the value of REG is while an operation borrows it as its NTH register: in the NTH emergency slot of the size that it is
// saved in.
static BUSTER_B2_COLD uint16_t wf_b2_soa_save_slot(const WfB2SoaEmitCtx* ec, uint8_t reg, uint32_t nth)
{
    const bool wide = ec->slots->wide_bytes != 0u && wf_b2_reg_rclass(reg) == WF_B2_RC_XMM;
    WfB2MopBuf* const buf = ec->mbuf;
    buf->borrowed = !wide && nth + 1u > buf->borrowed ? nth + 1u : buf->borrowed;
    return wide ? wf_b2_wide_emergency(buf, ec->slots, nth) : (uint16_t)(ec->slots->scratch + nth);
}

// Cold scratch-register spill fallback (only when ALL 14 allocatable regs are live simultaneously!): one of CAN that isn't PINNED.
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_save_scratch(WfB2SoaEmitCtx* ec, uint64_t can, uint64_t pinned, WfB2SoaScratchState* ss)
{
    const uint8_t tr = wf_b2_first_reg(can & ~pinned);
    if (ss->saved_cnt < BUSTER_WF_B2_BORROWED)
    {
        const uint16_t slot = wf_b2_soa_save_slot(ec, tr, ss->saved_cnt);
        ss->saved_reg[ss->saved_cnt] = tr;
        ss->saved_cnt += 1u;
        wf_b2_soa_emit_spill_store(ec, wf_b2_borrowed_width(ec->slots, wf_b2_reg_rclass(tr)), tr, slot);
    }
    else
    {
        ec->mbuf->oom = true;
    }
    return tr;
}

// Cold scratch-register restore loop (0% on SQLite/Lua; keeps saved_tmp cleanup out of hot emit_slow!).
static BUSTER_B2_COLD void wf_b2_soa_emit_restore_scratch(WfB2SoaEmitCtx* ec, const WfB2SoaScratchState* ss)
{
    BUSTER_B2_NOVEC
    for (uint32_t k = ss->saved_cnt; k > 0u; k -= 1u)
    {
        const uint8_t reg = ss->saved_reg[k - 1u];
        const uint16_t slot = wf_b2_soa_save_slot(ec, reg, k - 1u);
        WfOptPhysMop rp = { WF_MOP2_RELOAD_LOAD,
                            wf_b2_borrowed_width(ec->slots, wf_b2_reg_rclass(reg)),
                            0u,
                            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME |
                                      BUSTER_WF_PMOP_F_RELOAD_LOAD),
                            reg,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            wf_b2_slot_disp(ec->slots, slot),
                            0 };
        wf_b2_emit_pmop(ec->mbuf, rp, wf_b2_cert_move(slot));
    }
}

// Cold ZMM expire + save-scratch fallback when no register is free (0% on SQLite/Lua; zero ZMM/vzeroupper in emit_slow!).
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_pick_scratch_slow(WfB2SoaEmitCtx* ec, uint32_t pos, uint64_t can, uint64_t pinned,
                                                               WfB2SoaScratchState* ss)
{
    uint64_t free_m = 0u;
    if (!ss->expired_now)
    {
        ec->live_rmask &= wf_b2_soa_used_from(ec, pos);
        ss->expired_now = true;
        free_m = can & ~(ec->live_rmask | pinned);
    }
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(free_m != 0u))
    {
        tr = wf_b2_first_reg(free_m);
    }
    else
    {
        tr = wf_b2_soa_emit_save_scratch(ec, can, pinned, ss);
    }
    return tr;
}

// Cold scratch fallback when every unused caller-saved register is taken (0.81% of vmops; shrinks emit_slow!).
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_pick_scratch_cold(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint64_t can, uint64_t pinned,
                                                               WfB2SoaScratchState* ss)
{
    if (!ss->synced_now)
    {
        wf_b2_soa_emit_sync_rmask(ec, j);
        ss->synced_now = true;
    }
    const uint64_t free_m = can & ~(ec->live_rmask | pinned);
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(free_m != 0u))
    {
        tr = wf_b2_first_reg(free_m);
    }
    else
    {
        tr = wf_b2_soa_emit_pick_scratch_slow(ec, pos, can, pinned, ss);
    }
    // This one may be a callee-saved register that no value was allocated to (#5834).
    ec->mbuf->scratch_rmask |= UINT64_C(1) << tr;
    return tr;
}

// Unified lazy scratch-register picker, for a value of type TY: checks guaranteed-free unused caller-saved regs FIRST (skips
// sync_rmask!).
static inline uint8_t wf_b2_soa_emit_pick_scratch(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t ty,
                                                  uint64_t pinned, WfB2SoaScratchState* ss)
{
    const uint8_t rc = wf_b2_type_rclass(ty);
    const uint64_t can = wf_b2_class_regs(ec->slots, rc, wf_ir_type_is_wide_vec(ty));
    const uint64_t unsaved = rc == WF_B2_RC_GPR ? (uint64_t)BUSTER_WF_B2_GPR_CALLER_MASK : can;
    const uint64_t free_ever = unsaved & ~(ec->ever_used_rmask | pinned);
    uint8_t tr = BUSTER_WF_B2_REG_NONE;
    if (BUSTER_LIKELY(free_ever != 0u))
    {
        tr = wf_b2_first_reg(free_ever);
    }
    else
    {
        tr = wf_b2_soa_emit_pick_scratch_cold(ec, j, pos, can, pinned, ss);
    }
    return tr;
}

// Cold IDIV/UDIV/IREM/UREM emitter (shrinks wf_b2_soa_emit_slow ~1.8 KiB for L1I!).
static BUSTER_B2_COLD void wf_b2_soa_emit_div(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t mop, uint8_t mw,
                                              uint8_t ld, uint16_t sd_slot, uint8_t lr0, uint8_t lr1, uint64_t pinned,
                                              WfB2SoaScratchState* ss)
{
    if (lr1 == BUSTER_WF_B2_GPR_RAX || lr1 == BUSTER_WF_B2_GPR_RDX)
    {
        const uint8_t nr = wf_b2_soa_emit_pick_scratch(ec, j, pos, WF_IR_TY_I64, pinned, ss);
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, nr, lr1, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
        wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
        lr1 = nr;
    }
    if (lr0 != BUSTER_WF_B2_GPR_RAX)
    {
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, BUSTER_WF_B2_GPR_RAX, lr0, BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE, 0, 0 };
        wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
    }
    const uint8_t res_r =
        (mop == WF_MOP2_IREM || mop == WF_MOP2_UREM) ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX;
    WfOptPhysMop pm = { mop, mw, 0u, 0u, res_r, BUSTER_WF_B2_GPR_RAX, lr1, BUSTER_WF_B2_REG_NONE, 0, 0 };
    wf_b2_emit_pmop(ec->mbuf, pm, wf_b2_cert_selected(ec->cur_moff + j, BUSTER_WF_B2_SLOT_NONE));
    if (ld != BUSTER_WF_B2_REG_NONE && ld != res_r)
    {
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, ld, res_r, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
        wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
    }
    else if (ld == BUSTER_WF_B2_REG_NONE && sd_slot != BUSTER_WF_B2_SLOT_NONE)
    {
        wf_b2_soa_emit_spill_store(ec, mw, res_r, sd_slot);
    }
}

// cmpxchg compares with rax, so the encoder overwrites it with the expected value: an address or a new value that lives
// there moves to a scratch register first (#5834). Returns REG, or the register it moved to.
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_cas_out_of_rax(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint8_t reg,
                                                            uint32_t val, uint64_t* pinned, WfB2SoaScratchState* ss)
{
    uint8_t out = reg;
    if (reg == BUSTER_WF_B2_GPR_RAX)
    {
        out = wf_b2_soa_emit_pick_scratch(ec, j, pos, WF_IR_TY_I64, *pinned, ss);
        *pinned |= UINT64_C(1) << out;
        const uint8_t w = wf_b2_type_width(ec->sf->ty[val]);
        WfOptPhysMop cp = { WF_MOP2_MOV_RR, w, 0u, 0u, out, reg, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
        wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
    }
    return out;
}

// Cold CALL_IND / spilled-ret CALL_REL emitter (shrinks wf_b2_soa_emit_slow L1I!).
static BUSTER_B2_COLD void wf_b2_soa_emit_call_slow(WfB2SoaEmitCtx* ec, uint32_t j, const WfOptMop* m, uint8_t ld,
                                                    uint16_t sd_slot, uint8_t lr0, uint16_t s0_slot, uint32_t c_vd)
{
    const uint8_t mop = m->op;
    const uint8_t mw = m->width;
    const uint32_t c_s0 = m->v_src0;
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t nval = sf->val_count;
    uint8_t flags = 0u;
    int32_t disp = 0;
    if (c_s0 < nval && lr0 == BUSTER_WF_B2_REG_NONE)
    {
        // The arguments are in their registers by now, so the only free one that no argument uses holds a constant callee,
        // and a spilled one is called through its slot.
        if (wf_b2_soa_is_remat(sf, c_s0))
        {
            lr0 = BUSTER_WF_B2_GPR_R11;
            wf_b2_emit_remat_to_reg(ec->mbuf, ec->fn, ec->ctx->alloca_off, c_s0, lr0, false);
        }
        else
        {
            flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
            disp = wf_b2_slot_disp(ec->slots, s0_slot);
        }
    }
    uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
    if (c_vd < nval)
    {
        const uint8_t drc = wf_b2_type_rclass(sf->ty[c_vd]);
        ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE : (uint8_t)BUSTER_WF_B2_GPR_RAX;
    }
    WfOptPhysMop pm = { mop, mw, m->cc_scale, flags, ret_r, lr0, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, disp, (int32_t)m->aux };
    wf_b2_emit_pmop(ec->mbuf, pm, wf_b2_cert_selected(ec->cur_moff + j, flags != 0u ? s0_slot : BUSTER_WF_B2_SLOT_NONE));
    if (c_vd < nval)
    {
        if (ld != BUSTER_WF_B2_REG_NONE && ld != ret_r)
        {
            WfOptPhysMop cp = { WF_MOP2_MOV_RR,        mw, 0u, 0u, ld, ret_r, BUSTER_WF_B2_REG_NONE,
                                BUSTER_WF_B2_REG_NONE, 0,  0 };
            wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
        }
        else if (ld == BUSTER_WF_B2_REG_NONE && sd_slot != BUSTER_WF_B2_SLOT_NONE)
        {
            wf_b2_soa_emit_spill_store(ec, mw, ret_r, sd_slot);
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
};

// Cold spilled-operand memory-folding probe (0.30% of vmops; shrinks wf_b2_soa_emit_slow L1I!).
static BUSTER_B2_COLD bool wf_b2_soa_emit_try_spill_fold(const WfOptSoAFunc* sf, const WfB2Slots* slots, uint8_t mfl,
                                                         WfB2SoaSpillFold* f)
{
    bool folded = false;
    const uint32_t nval = sf->val_count;
    if (f->c_s1 < nval && f->lr1 == BUSTER_WF_B2_REG_NONE && f->s1_slot != BUSTER_WF_B2_SLOT_NONE &&
        !wf_b2_soa_is_remat(sf, f->c_s1))
    {
        folded = true;
        f->folded_slot = f->s1_slot;
        f->pflags |=
            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_FOLDED_SPILL);
        f->pdisp = wf_b2_slot_disp(slots, f->folded_slot);
    }
    else if ((mfl & BUSTER_WF_VMOP_F_COMMUT) != 0u && f->c_s0 < nval && f->lr0 == BUSTER_WF_B2_REG_NONE &&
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
        f->pdisp = wf_b2_slot_disp(slots, f->folded_slot);
    }
    return folded;
}

// A general register that holds nothing at operation J or after it, or REG_NONE: a block's last operation has no place
// after it to restore one.
static BUSTER_B2_COLD uint8_t wf_b2_soa_emit_free_gpr(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, uint64_t pinned)
{
    wf_b2_soa_emit_sync_rmask(ec, j);
    const uint32_t ends = _mm512_cmpge_epu32_mask(_mm512_loadu_si512((const void*)ec->reg_end_pos), _mm512_set1_epi32((int)pos));
    const uint32_t busy = ((uint32_t)ec->live_rmask & ends) | (uint32_t)pinned;
    const uint32_t free_m = BUSTER_WF_B2_GPR_ALLOC_MASK & ~busy;
    const uint32_t caller = free_m & BUSTER_WF_B2_GPR_CALLER_MASK;
    const uint32_t pick = caller != 0u ? caller : free_m;
    const uint8_t reg = pick != 0u ? (uint8_t)__builtin_ctz(pick) : BUSTER_WF_B2_REG_NONE;
    ec->mbuf->scratch_rmask |= pick != 0u ? UINT64_C(1) << reg : 0u;
    return reg;
}

// A register argument whose value is spilled or a constant: it names the slot or the constant, and needs no register on
// the way, where another argument might already be.
static BUSTER_B2_COLD void wf_b2_soa_emit_arg(WfB2SoaEmitCtx* ec, uint32_t j, const WfOptMop* m, uint32_t loc)
{
    const uint32_t v = m->v_src0;
    const uint8_t op = ec->sf->op[v];
    const uint64_t imm = ec->sf->imm_u64[v];
    const uint16_t slot = (uint16_t)((loc >> 8) & 0xFFFFu);
    WfOptPhysMop pm = { WF_MOP2_ARG_MOV, m->width, m->cc_scale, 0u, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE,
                        BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, 0 };
    if (!wf_b2_soa_is_remat(ec->sf, v))
    {
        pm.flags = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
        pm.disp = wf_b2_slot_disp(ec->slots, slot);
        if (m->aux == BUSTER_WF_B2_ARG_AT)
        {
            pm.imm32 = BUSTER_WF_B2_ARG_AT | (m->disp << 8);
        }
        else if (m->aux == BUSTER_WF_B2_ARG_HALF)
        {
            pm.disp += m->disp; // the half is plain memory there
        }
    }
    else if (op == WF_IR_OP_ICONST || op == WF_IR_OP_FCONST)
    {
        pm.flags = BUSTER_WF_PMOP_F_HAS_IMM;
        // An __int128 constant has 64 bits, extended with zeros.
        const bool high = m->aux == BUSTER_WF_B2_ARG_HALF && m->disp != 0;
        pm.disp = high ? 0 : (int32_t)wf_ir_aux_lo(imm);
        pm.imm32 = high ? 0 : (int32_t)wf_ir_aux_hi(imm);
    }
    else if (op == WF_IR_OP_SYMADDR || op == WF_IR_OP_BLOCKADDR)
    {
        pm.flags = (uint8_t)(BUSTER_WF_PMOP_F_MEM_RIP | (op == WF_IR_OP_SYMADDR ? BUSTER_WF_PMOP_F_HAS_MEM : 0u));
        pm.imm32 = (int32_t)wf_ir_aux_lo(imm);
    }
    else if (op == WF_IR_OP_ALLOCA)
    {
        pm.flags = BUSTER_WF_PMOP_F_MEM_FRAME;
        pm.disp = -(int32_t)ec->ctx->alloca_off[v];
    }
    wf_b2_emit_pmop(ec->mbuf, pm, wf_b2_cert_selected(ec->cur_moff + j, slot));
}

// Value V, which K-RA left in SLOT or makes again, into register REG.
static BUSTER_B2_COLD void wf_b2_soa_emit_reload(WfB2SoaEmitCtx* ec, uint32_t v, uint8_t reg, uint16_t slot)
{
    if (wf_b2_soa_is_remat(ec->sf, v))
    {
        wf_b2_emit_remat_to_reg(ec->mbuf, ec->fn, ec->ctx->alloca_off, v, reg, false);
    }
    else
    {
        WfOptPhysMop rp = { WF_MOP2_RELOAD_LOAD,
                            wf_b2_type_width(ec->sf->ty[v]),
                            0u,
                            (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME | BUSTER_WF_PMOP_F_RELOAD_LOAD),
                            reg,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            BUSTER_WF_B2_REG_NONE,
                            wf_b2_slot_disp(ec->slots, slot),
                            0 };
        wf_b2_emit_pmop(ec->mbuf, rp, wf_b2_cert_move(slot));
    }
}

static BUSTER_B2_PROMO_COLD_PMOST void wf_b2_soa_emit_result_cold(WfB2SoaEmitCtx* ec, uint32_t j, const WfOptMop* m,
                                                                  uint32_t rd_loc)
{
    const uint32_t ni = ec->sf->val_count;
    const bool copied = (m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u;
    const uint8_t ld = (uint8_t)(rd_loc & 0xFFu);
    const uint16_t sd_slot = (uint16_t)((rd_loc >> 8) & 0xFFFFu);
    const bool spilled = !copied && m->v_dst < ni && ld == BUSTER_WF_B2_REG_NONE;
    const uint8_t flags = copied    ? BUSTER_WF_PMOP_F_MEM_FRAME
                          : spilled ? (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME)
                                    : 0u;
    const int32_t disp = spilled ? wf_b2_slot_disp(ec->slots, sd_slot) : m->disp;
    WfOptPhysMop pm = { WF_MOP2_RESULT, m->width, m->cc_scale, flags, copied ? BUSTER_WF_B2_REG_NONE : ld,
                        BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, disp, (int32_t)m->aux };
    wf_b2_emit_pmop(ec->mbuf, pm, wf_b2_cert_selected(ec->cur_moff + j, spilled ? sd_slot : BUSTER_WF_B2_SLOT_NONE));
}

static BUSTER_B2_PROMO_COLD_PMOST uint8_t wf_b2_soa_emit_ret_s1_cold(WfB2SoaEmitCtx* ec, uint32_t c_s0, uint8_t lr0,
                                                               uint32_t c_s1, uint16_t s1_slot, uint64_t pinned)
{
    uint8_t lr1 = BUSTER_WF_B2_REG_NONE;
    if (c_s1 == c_s0 && lr0 != BUSTER_WF_B2_REG_NONE)
    {
        lr1 = lr0;
    }
    else
    {
        if (wf_b2_type_rclass(ec->sf->ty[c_s1]) == WF_B2_RC_XMM)
        {
            const uint8_t pref = (uint8_t)(BUSTER_WF_B2_XMM_BASE + 1u);
            lr1 = ((pinned >> pref) & 1u) == 0u ? pref : (uint8_t)BUSTER_WF_B2_XMM_BASE;
        }
        else
        {
            const uint8_t pref = (uint8_t)BUSTER_WF_B2_GPR_RDX;
            lr1 = ((pinned >> pref) & 1u) == 0u ? pref : (uint8_t)BUSTER_WF_B2_GPR_RAX;
        }
        wf_b2_soa_emit_reload(ec, c_s1, lr1, s1_slot);
    }
    return lr1;
}

static BUSTER_B2_NOINLINE void wf_b2_soa_emit_slow(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t pos, const WfOptMop* m,
                                                   uint32_t rd_loc, uint32_t r0_loc, uint32_t r1_loc, uint32_t r2_loc)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t ni = sf->val_count;

    if (m->op == WF_MOP2_ARG_MOV)
    {
        wf_b2_soa_emit_arg(ec, j, m, r0_loc);
    }
    else if (BUSTER_UNLIKELY(m->op == WF_MOP2_RESULT))
    {
        wf_b2_soa_emit_result_cold(ec, j, m, rd_loc);
    }
    // Evicted or call-crossing remat def: skip dead def immediately (ZERO sync, ZERO rmask)!
    else if (!(m->v_dst < ni && (rd_loc & UINT32_C(0x80000000)) != 0u && wf_b2_soa_is_remat(sf, m->v_dst)))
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
            if (wf_b2_soa_emit_try_spill_fold(sf, ec->slots, mfl, &f))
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
            }
        }

        const bool leaves = mop == WF_MOP2_RET || mop == WF_MOP2_JMP_TABLE || mop == WF_MOP2_JMP_IND;
        if (BUSTER_UNLIKELY(leaves && c_s0 < ni && lr0 == BUSTER_WF_B2_REG_NONE))
        {
            // Nothing runs after it to give a borrowed register back. A return needs none kept; a jump takes a free one, and
            // without any it reads the slot. A constant has none, so it goes into the second scratch slot.
            if (mop != WF_MOP2_RET)
            {
                lr0 = wf_b2_soa_emit_free_gpr(ec, j, pos, pinned);
            }
            else if (wf_b2_type_rclass(sf->ty[c_s0]) == WF_B2_RC_XMM)
            {
                const uint8_t pref = (uint8_t)BUSTER_WF_B2_XMM_BASE;
                lr0 = ((pinned >> pref) & 1u) == 0u ? pref : (uint8_t)(BUSTER_WF_B2_XMM_BASE + 1u);
            }
            else
            {
                const uint8_t pref = (uint8_t)BUSTER_WF_B2_GPR_RAX;
                lr0 = ((pinned >> pref) & 1u) == 0u ? pref : (uint8_t)BUSTER_WF_B2_GPR_RDX;
            }
            if (lr0 != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2_soa_emit_reload(ec, c_s0, lr0, s0_slot);
                pinned |= UINT64_C(1) << lr0;
            }
            else
            {
                if (wf_b2_soa_is_remat(sf, c_s0))
                {
                    const uint8_t borrowed = wf_b2_soa_emit_save_scratch(ec, BUSTER_WF_B2_GPR_ALLOC_MASK, pinned, &ss);
                    s0_slot = (uint16_t)(ec->slots->scratch + 1u);
                    wf_b2_soa_emit_reload(ec, c_s0, borrowed, s0_slot);
                    wf_b2_soa_emit_spill_store(ec, 8u, borrowed, s0_slot);
                    wf_b2_soa_emit_restore_scratch(ec, &ss);
                    ss.saved_cnt = 0u;
                }
                pflags |= BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME;
                pdisp = wf_b2_slot_disp(ec->slots, s0_slot);
                folded_slot = s0_slot;
                c_s0 = BUSTER_WF_IR_VAL_NONE;
            }
        }
        if (BUSTER_UNLIKELY(mop == WF_MOP2_RET && c_s1 < ni && lr1 == BUSTER_WF_B2_REG_NONE))
        {
            lr1 = wf_b2_soa_emit_ret_s1_cold(ec, c_s0, lr0, c_s1, s1_slot, pinned);
            pinned |= UINT64_C(1) << lr1;
        }

        uint32_t sv_arr[3] = { c_s0, s1_folded_spill ? BUSTER_WF_IR_VAL_NONE : c_s1, c_s2 };
        uint8_t sr_arr[3] = { lr0, s1_folded_spill ? BUSTER_WF_B2_REG_NONE : lr1, lr2 };
        uint16_t ss_arr[3] = { s0_slot, s1_slot, s2_slot };
        BUSTER_B2_NOVEC
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            const uint32_t sv = sv_arr[k];
            if (sv < ni && sr_arr[k] == BUSTER_WF_B2_REG_NONE && !is_call)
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
                    const uint8_t tr = wf_b2_soa_emit_pick_scratch(ec, j, pos, sf->ty[sv], pinned, &ss);
                    pinned |= (UINT64_C(1) << tr);
                    wf_b2_soa_emit_reload(ec, sv, tr, ss_arr[k]);
                    sr_arr[k] = tr;
                }
            }
        }
        lr0 = sr_arr[0];
        lr1 = sr_arr[1];
        lr2 = sr_arr[2];
        if (mop == WF_MOP2_ATOMIC_CAS)
        {
            lr0 = wf_b2_soa_emit_cas_out_of_rax(ec, j, pos, lr0, c_s0, &pinned, &ss);
            lr2 = wf_b2_soa_emit_cas_out_of_rax(ec, j, pos, lr2, c_s2, &pinned, &ss);
        }

        if (is_call)
        {
            wf_b2_soa_emit_call_slow(ec, j, m, ld, sd_slot, lr0, s0_slot, c_vd);
        }
        else if (is_div)
        {
            wf_b2_soa_emit_div(ec, j, pos, mop, mw, ld, sd_slot, lr0, lr1, pinned, &ss);
        }
        else
        {
            uint8_t out_r = ld;
            bool need_dst_spill = false;
            if (mop == WF_MOP2_COPY)
            {
                out_r = wf_b2_soa_emit_pick_scratch(ec, j, pos, m->width == 16u ? WF_IR_TY_V128 : WF_IR_TY_I64, pinned, &ss);
            }
            else if (mop == WF_MOP2_JMP_TABLE)
            {
                out_r = wf_b2_soa_emit_free_gpr(ec, j, pos, pinned);
                lr1 = out_r < 16u ? wf_b2_soa_emit_free_gpr(ec, j, pos, pinned | (UINT64_C(1) << out_r)) : out_r;
                out_r = lr1 < 16u ? out_r : BUSTER_WF_B2_REG_NONE;
            }
            if (c_vd < ni && ld == BUSTER_WF_B2_REG_NONE)
            {
                need_dst_spill = true;
                out_r = wf_b2_soa_emit_pick_scratch(ec, j, pos, sf->ty[c_vd], pinned, &ss);
            }
            if ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u && c_vd < ni && c_s0 < ni)
            {
                if (out_r != lr0)
                {
                    WfOptPhysMop cp = { WF_MOP2_MOV_RR, mw, 0u, 0u, out_r, lr0, BUSTER_WF_B2_REG_NONE,
                                        BUSTER_WF_B2_REG_NONE, 0, 0 };
                    wf_b2_emit_pmop(ec->mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
                    lr0 = out_r;
                }
            }
            WfOptPhysMop pm = { mop, mw, mcs, pflags, out_r, lr0, lr1, lr2, pdisp, (int32_t)m->aux };
            wf_b2_emit_pmop(ec->mbuf, pm, wf_b2_cert_selected(ec->cur_moff + j, folded_slot));

            if (BUSTER_UNLIKELY(need_dst_spill && sd_slot != BUSTER_WF_B2_SLOT_NONE))
            {
                wf_b2_soa_emit_spill_store(ec, mw, out_r, sd_slot);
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
        if (b != 0u || fn->home_count > 0u)
        {
            if (b != 0u)
            {
                cap += fn->blocks[b].phi_count;
            }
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
            }
            if ((b != 0u || fn->home_count > 0u) && out->live_in_bits != NULL && out->live_in_stride_u64 > 0u)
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
                        if ((b != 0u || v >= fn->inst_count) &&
                            (val_reg[v] != BUSTER_WF_B2_REG_NONE || v >= fn->inst_count || !wf_b2_ir_is_remat(fn, v)))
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
            out->bb_entry_cnt[b] = cur - out->bb_entry_off[b];
        }
        out->bb_entry_total = cur;
        ok = true;
    }
    return ok;
}

// The wide slots that OUT needs with the emergency ones that BUF's moves use.
static inline void wf_b2_soa_count_wide_slots(WfOptB2FuncOut* out, const WfB2Slots* slots, const WfB2MopBuf* buf)
{
    if (BUSTER_UNLIKELY(slots->wide_bytes != 0u))
    {
        const uint32_t count = (uint32_t)(slots->wide_scratch - slots->wide_first) + buf->wide_borrowed;
        out->wide_slot_count = count > out->wide_slot_count ? (uint16_t)count : out->wide_slot_count;
    }
}

// Outlined multi-move / mem-to-mem parallel edge resolver (full -O3 in .text.unlikely., out of hot .text!).
static BUSTER_B2_OUTLINE void wf_b2_soa_resolve_edge_complex(WfOptIrArena* arena, WfB2MopBuf* ebuf, const WfOptFunc* fn,
                                                             const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                             const uint8_t* val_reg, WfB2ParCopy* copies, uint32_t nc,
                                                             WfB2ParCopy* remats, uint32_t nr, const WfB2Slots* slots,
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
    wf_b2_resolve_parallel_edge(arena, ebuf, fn, ctx->alloca_off, copies, nc, remats, nr, slots, *succ_rmask);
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
                                                           const uint16_t* restrict val_slot, const WfB2Slots* slots,
                                                           uint32_t edge_cap)
{
    bool ok = true;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->val_count;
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
    ebuf.scratch_rmask = 0u;
    ebuf.wide_borrowed = 0u;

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
                    wf_b2_emit_edge_move_single(&ebuf, slots, NULL, copies[0].dst_loc, copies[0].src_loc, copies[0].width,
                                                copies[0].rclass);
                }
                else if (nc == 0u && nr == 1u && remats[0].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
                {
                    wf_b2_emit_remat_to_reg(&ebuf, fn, ctx->alloca_off, remats[0].src_val, (uint8_t)remats[0].dst_loc,
                                            true);
                }
                else
                {
                    wf_b2_soa_resolve_edge_complex(arena, &ebuf, fn, ctx, out, val_reg, copies, nc, remats, nr,
                                                   slots, succ, &in_reg_xbb_bits, &in_reg_xbb_ready, &have_rmask,
                                                   &succ_rmask);
                }
                edge_mop_cnt[e] = ebuf.count - edge_mop_off[e];
            }
        }
    }
    out->edge_mop_count = ebuf.count;
    out->callee_saved_mask |= (uint16_t)(ebuf.scratch_rmask & BUSTER_WF_B2_GPR_CALLEE_MASK);
    wf_b2_soa_count_wide_slots(out, slots, &ebuf);
    return ok && !ebuf.oom;
}

// Lazy loop-weighted use-count initializer (.text.unlikely. + preserve_most -> full -O3, out of hot .text!).
static BUSTER_B2_OUTLINE_PMOST void wf_b2_soa_ra_ensure_weights(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                const WfOptB2FuncOut* out, WfB2SoaRaState* rs)
{
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t nval = sf->val_count;
    uint32_t* const restrict val_weight = rs->val_weight;
    memcpy(val_weight, ctx->use_cnt, (size_t)nval * sizeof(uint32_t));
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

// Cold ABI-aware entry-block PARAM_IN preference helper when unpacked aggregate parameters exist.
static BUSTER_B2_PROMO_COLD_PMOST void wf_b2_soa_ra_scan_params_abi(const WfOptSoAFunc* sf, const WfOptMop* m_begin,
                                                                    const WfOptMop* m_end, uint8_t* restrict val_pref,
                                                                    uint32_t nval)
{
    const WfOptFunc* const fn = sf->base_fn;
    uint8_t preg[64][2];
    const uint32_t np = fn->param_count <= 64u ? fn->param_count : 64u;
    uint32_t gprs = fn->ret_ty == WF_IR_TY_AGG && fn->ret_agg_size > 16u ? 1u : 0u;
    uint32_t xmms = 0u;
    for (uint32_t k = 0u; k < np; k += 1u)
    {
        preg[k][0] = BUSTER_WF_B2_REG_NONE;
        preg[k][1] = BUSTER_WF_B2_REG_NONE;
        if (k < sf->inst_count && sf->op[k] == WF_IR_OP_PARAM)
        {
            const uint8_t ty = sf->ty[k];
            const uint8_t cls = ty == WF_IR_TY_AGG       ? (uint8_t)(sf->meta[k] >> BUSTER_WF_IR_ABI_SHIFT)
                                : ty == WF_IR_TY_I128    ? (uint8_t)WF_IR_ABI_INT_INT
                                : ty == WF_IR_TY_F80     ? (uint8_t)WF_IR_ABI_X87
                                : ty == WF_IR_TY_V128    ? (uint8_t)WF_IR_ABI_VEC16
                                : ty == WF_IR_TY_V256    ? (uint8_t)WF_IR_ABI_VEC32
                                : ty == WF_IR_TY_V512    ? (uint8_t)WF_IR_ABI_VEC64
                                : wf_b2_type_rclass(ty) == WF_B2_RC_XMM ? (uint8_t)WF_IR_ABI_SSE
                                                                        : (uint8_t)WF_IR_ABI_INT;
            const uint32_t g0 = gprs;
            const uint32_t x0 = xmms;
            if (cls != WF_IR_ABI_EMPTY && wf_ir_abi_takes_regs(cls, &gprs, &xmms))
            {
                uint32_t g = g0;
                uint32_t x = x0;
                for (uint32_t part = 0u; part < 2u; part += 1u)
                {
                    const uint8_t kind = wf_ir_abi_part(cls, part);
                    preg[k][part] = kind == 1u  ? wf_b2_sysv_gpr_args[g < 6u ? g : 5u]
                                    : kind > 1u ? (uint8_t)(BUSTER_WF_B2_XMM_BASE + x)
                                                : (uint8_t)BUSTER_WF_B2_REG_NONE;
                    g += kind == 1u ? 1u : 0u;
                    x += kind > 1u ? 1u : 0u;
                }
            }
        }
    }
    for (const WfOptMop* m = m_begin; m < m_end && (m->op == WF_MOP2_PARAM_IN || m->op == WF_MOP2_LEA_FRAME); m += 1)
    {
        if (m->op == WF_MOP2_PARAM_IN && m->v_dst < nval && m->aux < np)
        {
            const uint32_t part = m->cc_scale != 0u ? (uint32_t)(m->cc_scale - 1u) : 0u;
            if (part < 2u && preg[m->aux][part] < BUSTER_WF_B2_PHYS_REG_COUNT)
            {
                val_pref[m->v_dst] = preg[m->aux][part];
            }
        }
    }
}

// Cold aggregate register-preference replay (unpacked PARAM_IN parts, register-mode RESULTs, multi-reg RETs).
// Replays the small list recorded during matching in O(1), falling back to a full scan only on >32 prefs.
static BUSTER_B2_PROMO_COLD_PMOST void wf_b2_soa_ra_scan_agg_prefs_cold(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                                  const WfOptB2FuncOut* out, uint8_t* restrict val_pref)
{
    const uint32_t nval = sf->val_count;
    const WfOptMop* const vmops = out->vmops;
    const uint32_t* const bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const bb_vmop_cnt = out->bb_vmop_cnt;
    if (ctx->has_unpacked_param && out->rpo_count > 0u)
    {
        const WfOptMop* const m_begin = vmops + bb_vmop_off[0];
        wf_b2_soa_ra_scan_params_abi(sf, m_begin, m_begin + bb_vmop_cnt[0], val_pref, nval);
    }
    if (BUSTER_LIKELY(!ctx->agg_pref_overflow))
    {
        for (uint32_t k = ctx->agg_pref_cnt; k > 0u; k -= 1u)
        {
            const uint32_t v = ctx->agg_pref_val[k - 1u];
            if (v < nval)
            {
                val_pref[v] = ctx->agg_pref_reg[k - 1u];
            }
        }
    }
    else
    {
        if (ctx->has_any_call)
        {
            const uint32_t M = out->vmop_count;
            for (uint32_t k = 0u; k < M; k += 1u)
            {
                const WfOptMop* const m = &vmops[k];
                if (m->op == WF_MOP2_RESULT && m->v_dst < nval && (m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) == 0u)
                {
                    val_pref[m->v_dst] = m->cc_scale;
                }
            }
        }
        for (uint32_t ri = 0u; ri < out->rpo_count; ri += 1u)
        {
            const uint32_t b = out->rpo_order[ri];
            const uint32_t cnt = bb_vmop_cnt[b];
            if (cnt > 0u)
            {
                const WfOptMop* const m = &vmops[bb_vmop_off[b] + cnt - 1u];
                if (m->op == WF_MOP2_RET && (m->flags & BUSTER_WF_VMOP_F_HAS_IMM) != 0u && m->disp != 0)
                {
                    const uint8_t cls = (uint8_t)m->disp;
                    const uint32_t s0 = m->v_src0;
                    const uint32_t s1 = m->v_src1;
                    const uint8_t r0 = wf_b2_abi_result_reg(cls, 0u);
                    const uint8_t r1 = wf_b2_abi_result_reg(cls, 1u);
                    const uint8_t p0_reg = r0 != BUSTER_WF_B2_REG_NONE ? r0 : r1;
                    if (s0 < nval && p0_reg < BUSTER_WF_B2_PHYS_REG_COUNT)
                    {
                        val_pref[s0] = p0_reg;
                    }
                    if (s1 < nval && r1 < BUSTER_WF_B2_PHYS_REG_COUNT)
                    {
                        val_pref[s1] = r1;
                    }
                }
            }
        }
    }
}

// Outlined entry-block PARAM_IN preference helper (runs once/func; keeps scan_mops GPR frame zero-spill!).
static BUSTER_B2_NOINLINE void wf_b2_soa_ra_scan_params(const WfOptMop* m_begin, const WfOptMop* m_end,
                                                        const uint8_t* restrict sf_ty, uint8_t* restrict val_pref,
                                                        uint32_t nval)
{
    uint32_t gpr_param_i = 0u;
    uint32_t xmm_param_i = 0u;
    BUSTER_B2_NOVEC
    for (const WfOptMop* m = m_begin; m < m_end; m += 1)
    {
        if (m->op == WF_MOP2_PARAM_IN && m->v_dst < nval)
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
    const uint32_t nh = sf->home_count;
    const uint32_t nval = sf->val_count;
    const uint32_t vp = sf->val_pad;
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

    memset(val_start, 0xFF, (size_t)(nval + 1u) * sizeof(uint32_t));
    memset(val_end, 0, (size_t)(nval + 1u) * sizeof(uint32_t));

    // Flat VMOP scan in unified 2*k+2 coordinates (ZERO per-block loop overhead!).
    uint32_t haz_acc = 0u;
    uint64_t haz_total = 0u;
    for (uint32_t k = 0u; k < M; k += 1u)
    {
        const uint32_t p = (k << 1) + 2u;
        const WfOptMop* const m = &vmops[k];
        const uint8_t mop = m->op;
        const WfB2SoaMopInfo info = wf_b2_soa_mop_info[mop];
        haz_psum[k] = haz_acc;
        const uint32_t s0 = m->v_src0;
        const uint32_t s1 = m->v_src1;
        const uint32_t s2 = m->v_src2;
        const uint32_t vd = m->v_dst;
        val_end[s0] = p;
        val_end[s1] = p;
        val_end[s2] = p;
        val_start[vd] = p < val_start[vd] ? p : val_start[vd];
        val_end[vd] = p;
        if (s0 >= ni && s0 < nval && p < val_start[s0])
        {
            val_start[s0] = p;
        }
        if (s1 >= ni && s1 < nval && p < val_start[s1])
        {
            val_start[s1] = p;
        }
        if (s2 >= ni && s2 < nval && p < val_start[s2])
        {
            val_start[s2] = p;
        }
        val_pref[mop == WF_MOP2_ARG_MOV ? s0 : nval] = (uint8_t)(m->cc_scale & 31u);
        val_pref[(info.haz != 0u && vd < nval) ? vd : nval] = (uint8_t)(info.sp >> 8);
        haz_acc += info.haz;
        haz_total += wf_b2_soa_haz_wide(info.haz);
        if (__builtin_expect(mop == WF_MOP2_RET && s0 < nval, 0))
        {
            val_pref[s0] = wf_b2_soa_ret_reg_lut[sf_ty[s0] & 31u];
        }
    }
    haz_psum[M] = haz_acc;
    if (out->rpo_count > 0u)
    {
        wf_b2_soa_ra_scan_params(vmops + bb_vmop_off[0], vmops + bb_vmop_off[0] + bb_vmop_cnt[0], sf_ty, val_pref, nval);
    }
    if (BUSTER_UNLIKELY(ctx->has_unpacked_param || ctx->agg_pref_cnt != 0u))
    {
        wf_b2_soa_ra_scan_agg_prefs_cold(sf, ctx, out, val_pref);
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

    // A live value that no operation defines, an address or a constant that selection folded into its uses, has no start here.
    // It must not get one below either: it would hold a register that nothing loads (#5524).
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
                                val_start[v] = bs < val_start[v] && (val_start[v] != UINT32_MAX || v >= ni)
                                                   ? bs
                                                   : val_start[v];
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
        if (nh > 0u && ctx->hw_live != NULL)
        {
            const uint32_t rpo_cnt = out->rpo_count;
            const uint32_t* const restrict rpo_order = out->rpo_order;
            for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
            {
                const uint32_t b = rpo_order[ri];
                const WfOptBlock* const blk = &fn->blocks[b];
                if (blk->hw_count > 0u)
                {
                    const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
                    {
                        const uint32_t hwi = blk->hw_off + k;
                        if (ctx->hw_live[hwi] != 0u)
                        {
                            const uint32_t hv = ni + fn->home_writes[hwi].home;
                            val_end[hv] = be > val_end[hv] ? be : val_end[hv];
                        }
                    }
                }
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
                        if (rv < nval)
                        {
                            val_start[rv] = bs < val_start[rv] && (val_start[rv] != UINT32_MAX || rv >= ni)
                                                ? bs
                                                : val_start[rv];
                            val_end[rv] = be > val_end[rv] ? be : val_end[rv];
                        }
                    }
                }
            }
        }
    }

    uint32_t nv = 0u;
    uint32_t* const bucket_head = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)(lpos + 2u) * sizeof(uint32_t));
    uint32_t* const bucket_next = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)vp * sizeof(uint32_t));
    if (bucket_head != NULL && bucket_next != NULL)
    {
        memset(bucket_head, 0xFF, (size_t)(lpos + 2u) * sizeof(uint32_t));
        BUSTER_B2_NOVEC
        for (uint32_t v = nval; v > 0u; v -= 1u)
        {
            const uint32_t id = v - 1u;
            if (val_start[id] < lpos && sf_ty[id] != WF_IR_TY_VOID && sf->op[id] != WF_IR_OP_UNDEF)
            {
                const uint32_t stp = val_start[id];
                if (val_end[id] < stp)
                {
                    val_end[id] = stp;
                }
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
    rs->haz_overflow = wf_b2_soa_haz_overflows(haz_total);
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
    const uint32_t nval = sf->val_count;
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
    uint64_t haz_total = 0u;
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
                    val_pref[s0] = (uint8_t)(m->cc_scale & 31u);
                }
                else if (tag == 2u)
                {
                    const WfB2SoaMopInfo info = wf_b2_soa_mop_info[m->op];
                    if (vd < nval)
                    {
                        val_pref[vd] = (uint8_t)(info.sp >> 8);
                    }
                    haz_acc += info.haz;
                    haz_total += wf_b2_soa_haz_wide(info.haz);
                }
                else if (tag == 3u)
                {
                    if (s0 < nval)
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
        wf_b2_soa_ra_scan_params(vmops + bb_vmop_off[0], vmops + bb_vmop_off[0] + bb_vmop_cnt[0], sf_ty, val_pref, nval);
    }
    if (BUSTER_UNLIKELY(ctx->has_unpacked_param || ctx->agg_pref_cnt != 0u))
    {
        wf_b2_soa_ra_scan_agg_prefs_cold(sf, ctx, out, val_pref);
    }
    rs->lpos = (M << 1) + 2u;
    rs->haz_acc = haz_acc;
    rs->haz_overflow = wf_b2_soa_haz_overflows(haz_total);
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
    const uint32_t nval = sf->val_count;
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
                if (rv < nval && be > val_end[rv])
                {
                    val_end[rv] = be;
                }
            }
        }
    }
}

// Compute start/end intervals for homes and terminator snapshots [ni..nval) and merge into sorted_v/sorted_s.
static BUSTER_B2_OUTLINE bool wf_b2_soa_ra_merge_homes(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                       const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                       WfB2SoaRaState* rs)
{
    bool ok = true;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t nh = sf->home_count;
    const uint32_t nval = sf->val_count;
    const uint32_t nh_all = nval - ni;
    const uint32_t lpos = rs->lpos;
    const uint32_t rpo_cnt = out->rpo_count;
    const uint32_t* const restrict rpo_order = out->rpo_order;
    const uint32_t* const restrict bb_vmop_off = out->bb_vmop_off;
    const uint32_t* const restrict bb_vmop_cnt = out->bb_vmop_cnt;
    uint32_t* const restrict val_end = rs->val_end;

    uint32_t h_start_stk[64];
    uint32_t home_v_stk[64];
    uint32_t home_s_stk[64];
    uint32_t* h_start = h_start_stk;
    uint32_t* home_v = home_v_stk;
    uint32_t* home_s = home_s_stk;
    if (nh_all > 64u)
    {
        h_start = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)nh_all * sizeof(uint32_t));
        home_v = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)nh_all * sizeof(uint32_t));
        home_s = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)nh_all * sizeof(uint32_t));
        if (h_start == NULL || home_v == NULL || home_s == NULL)
        {
            ok = false;
        }
    }

    if (ok)
    {
        memset(h_start, 0xFF, (size_t)nh_all * sizeof(uint32_t));

        // A home starts at its first write, and a write keeps it to its block's end (for loops' latches).
        for (uint32_t ri = 0u; ri < rpo_cnt; ri += 1u)
        {
            const uint32_t b = rpo_order[ri];
            const WfOptBlock* const blk = &fn->blocks[b];
            for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
            {
                const uint32_t hwi = blk->hw_off + k;
                if (ctx->hw_live[hwi] != 0u)
                {
                    const uint32_t h = fn->home_writes[hwi].home;
                    const uint32_t be = (bb_vmop_off[b] + bb_vmop_cnt[b]) << 1;
                    const uint32_t at = ((bb_vmop_off[b] + ctx->hw_at[hwi]) << 1) + 2u;
                    val_end[ni + h] = be > val_end[ni + h] ? be : val_end[ni + h];
                    h_start[h] = at < h_start[h] ? at : h_start[h];
                }
            }
        }
        for (uint32_t t = 0u; t < nh_all - nh; t += 1u)
        {
            // Each terminator that reads a home has a number for a copy, but not each needs one.
            const bool copied = val_end[ni + nh + t] != 0u;
            h_start[nh + t] = copied ? ((bb_vmop_off[ctx->tmp_at[2u * t]] + ctx->tmp_at[2u * t + 1u]) << 1) + 2u : UINT32_MAX;
        }

        // A home that is alive into the function, since some path reads it without a write, starts there. Any other has a live write
        // in front of each block that it is alive into: every block has a predecessor in front of it, and so back to one that writes.
        for (uint32_t q = 0u; out->live_in_bits != NULL && q < out->live_in_stride_u64; q += 1u)
        {
            for (uint64_t hit = out->live_in_bits[(size_t)rpo_order[0] * out->live_in_stride_u64 + q]; hit != 0u; hit &= hit - 1u)
            {
                const uint32_t v = out->live_in_xbb_val[(q << 6) + (uint32_t)__builtin_ctzll(hit)];
                if (v >= ni)
                {
                    h_start[v - ni] = (bb_vmop_off[rpo_order[0]] << 1) + 1u;
                }
            }
        }

        uint32_t nh_live = 0u;
        for (uint32_t h = 0u; h < nh_all; h += 1u)
        {
            const uint32_t hs = h_start[h];
            const uint32_t hv = ni + h;
            if (hs < lpos && sf->ty[hv] != WF_IR_TY_VOID)
            {
                if (val_end[hv] < hs)
                {
                    val_end[hv] = hs;
                }
                home_v[nh_live] = hv;
                home_s[nh_live] = hs;
                nh_live += 1u;
            }
        }

        if (nh_live > 1u)
        {
            static const uint32_t gaps[8] = { 701u, 301u, 132u, 57u, 23u, 10u, 4u, 1u };
            for (uint32_t gi = 0u; gi < 8u; gi += 1u)
            {
                const uint32_t gap = gaps[gi];
                for (uint32_t i = gap; i < nh_live; i += 1u)
                {
                    const uint32_t ks = home_s[i];
                    const uint32_t kv = home_v[i];
                    uint32_t j = i;
                    while (j >= gap && home_s[j - gap] > ks)
                    {
                        home_s[j] = home_s[j - gap];
                        home_v[j] = home_v[j - gap];
                        j -= gap;
                    }
                    home_s[j] = ks;
                    home_v[j] = kv;
                }
            }
        }

        if (nh_live > 0u)
        {
            uint32_t* const restrict sorted_v = rs->sorted_v;
            uint32_t* const restrict sorted_s = rs->sorted_s;
            uint32_t ai = rs->nv;
            uint32_t bi = nh_live;
            uint32_t dst = ai + bi;
            rs->nv = dst;
            while (bi > 0u)
            {
                dst -= 1u;
                if (ai > 0u && sorted_s[ai - 1u] > home_s[bi - 1u])
                {
                    ai -= 1u;
                    sorted_v[dst] = sorted_v[ai];
                    sorted_s[dst] = sorted_s[ai];
                }
                else
                {
                    bi -= 1u;
                    sorted_v[dst] = home_v[bi];
                    sorted_s[dst] = home_s[bi];
                }
            }
        }
    }
    return ok;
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
        const uint32_t nval = sf->val_count;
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
                                uint32_t v0 = nval;
                                uint32_t v1 = nval;
                                if (__builtin_expect(sf_op[pi] == WF_IR_OP_PHI2, 1))
                                {
                                    v0 = sf_op0[pi];
                                    v1 = sf_op1[pi];
                                }
                                else
                                {
                                    const uint32_t off = wf_ir_aux_lo(sf_imm[pi]);
                                    const uint32_t cnt = wf_ir_aux_hi(sf_imm[pi]);
                                    v0 = cnt > 0u ? phi_args[off + 0u] : nval;
                                    v1 = cnt > 1u ? phi_args[off + 1u] : nval;
                                }
                                const uint32_t v0_i = v0 < nval ? v0 : nval;
                                const uint32_t v1_i = v1 < nval ? v1 : nval;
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

        if (nval > ni)
        {
            sort_ok = wf_b2_soa_ra_merge_homes(arena, sf, ctx, out, rs);
        }

        const uint32_t nv = rs->nv;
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

// Whether an operation in [FROM, TO) names value V in one of FIELDS, a bit for each of its eight words.
static inline bool wf_b2_soa_names(const WfOptMop* vmops, uint32_t from, uint32_t to, uint32_t v, uint32_t fields)
{
    const __m512i want = _mm512_set1_epi32((int)v);
    uint32_t hit = 0u;
    for (uint32_t k = from; k < to && hit == 0u; k += 2u)
    {
        const __mmask16 in = (__mmask16)(to - k == 1u ? fields : fields * 0x101u);
        hit = _mm512_mask_cmpeq_epi32_mask(in, _mm512_maskz_loadu_epi32(in, (const void*)(vmops + k)), want);
    }
    return hit != 0u;
}

// The values of word Q of a row that live phis of block TO take from block B.
static BUSTER_B2_OUTLINE uint64_t wf_b2_soa_phis_take(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out, uint32_t to, uint32_t b, uint32_t q)
{
    const WfOptFunc* const fn = sf->base_fn;
    const WfOptBlock* const blk = &fn->blocks[to];
    uint64_t word = 0u;
    for (uint32_t a = 0u; a < blk->pred_count; a += 1u)
    {
        for (uint32_t i = blk->inst_off; i < blk->inst_off + blk->phi_count && fn->preds[blk->pred_off + a] == b; i += 1u)
        {
            const uint32_t v = wf_b2_soa_phi_arg(sf, fn, i, a);
            const uint32_t x = v < sf->val_count && wf_b2_bit_get(out->live_bits, i) ? ctx->xbb_id[v] : UINT32_MAX;
            word |= x != UINT32_MAX && x >> 6 == q ? UINT64_C(1) << (x & 63u) : 0u;
        }
    }
    return word;
}

// What of TODO, values of word Q that are alive in block B, is alive over a call in it. ON is what goes on alive behind B.
static BUSTER_B2_OUTLINE uint64_t wf_b2_soa_over_calls(const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out, const uint32_t* restrict psum,
                                                       uint32_t b, uint32_t q, uint64_t todo, uint64_t in, uint64_t on)
{
    const WfOptFunc* const fn = sf->base_fn;
    const WfOptBlock* const blk = &fn->blocks[b];
    const uint32_t m0 = out->bb_vmop_off[b];
    const uint32_t m1 = m0 + out->bb_vmop_cnt[b];
    // A home that the block writes isn't one value on both sides of it. It is written behind every call.
    uint64_t written = 0u;
    for (uint32_t k = 0u; k < blk->hw_count; k += 1u)
    {
        const uint32_t x = ctx->hw_live[blk->hw_off + k] != 0u ? ctx->xbb_id[sf->inst_count + fn->home_writes[blk->hw_off + k].home] : UINT32_MAX;
        written |= x != UINT32_MAX && x >> 6 == q ? UINT64_C(1) << (x & 63u) : 0u;
    }
    uint64_t over = todo & in & on & ~written;
    uint64_t rest = todo & ~over & (in | ~written);
    if (rest != 0u)
    {
        // One that dies here is used behind the first call, one that starts here defined before the last.
        uint32_t first = m0;
        uint32_t last = m1 - 1u;
        while (((psum[first + 1u] ^ psum[m0]) & 0xFFFFu) == 0u)
        {
            first += 1u;
        }
        while (((psum[last] ^ psum[m1]) & 0xFFFFu) == 0u)
        {
            last -= 1u;
        }
        for (; rest != 0u; rest &= rest - 1u)
        {
            const uint64_t bit = rest & (0u - rest);
            const uint32_t v = out->live_in_xbb_val[(q << 6) + (uint32_t)__builtin_ctzll(rest)];
            const bool phi = v >= blk->inst_off && v < blk->inst_off + blk->phi_count;
            const bool hit = (in & bit) != 0u ? wf_b2_soa_names(out->vmops, first + 1u, m1, v, 0x38u) : phi || wf_b2_soa_names(out->vmops, m0, last, v, 0x04u);
            over |= hit ? bit : 0u;
        }
    }
    return over;
}

// Clears from HAZ_FLAGS the hazards that a value isn't alive at, for the values that several blocks use. Those flags count every
// call, division and compare-exchange between a value's first and last position, also on paths where it isn't alive, so a rare
// path with a call would cost it its register on all others. A division or an exchange counts for its whole block.
static BUSTER_B2_NOINLINE void wf_b2_soa_ra_exact_hazards(WfOptIrArena* arena, const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                          const WfOptB2FuncOut* out, const WfB2SoaRaState* rs, uint8_t* restrict haz_flags)
{
    const size_t saved = arena->used;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t stride = out->live_in_stride_u64;
    const uint32_t nx = out->live_in_xbb_count;
    const uint32_t* const restrict xbb_id = ctx->xbb_id;
    const uint32_t* const restrict psum = rs->haz_psum;
    const uint64_t* const restrict rows = out->live_in_bits;
    // For each value a bit: whether it has a call's flag that no block has confirmed yet, and the same for the other flags.
    uint64_t* const slab = rows != NULL && nx != 0u ? (uint64_t*)wf_opt_ir_arena_alloc(arena, (size_t)stride * 2u * sizeof(uint64_t) + (size_t)nx * sizeof(uint32_t), 64u) : NULL;
    uint32_t count = 0u;
    uint32_t left = 0u;
    if (slab != NULL)
    {
        uint32_t* const restrict at = (uint32_t*)(slab + (size_t)stride * 2u);
        memset(slab, 0, (size_t)stride * 2u * sizeof(uint64_t));
        // In a function of few rows every value has a bit, but only those in a block's row cross blocks.
        uint64_t few = xbb_id == wf_b2_soa_iota64 ? 0u : ~UINT64_C(0);
        for (uint32_t ri = 0u; ri < out->rpo_count && xbb_id == wf_b2_soa_iota64; ri += 1u)
        {
            few |= rows[out->rpo_order[ri]];
        }
        for (uint32_t k = 0u; k < rs->nv; k += 64u)
        {
            const uint32_t n = rs->nv - k;
            const __m512i flags = _mm512_maskz_loadu_epi8(n >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << n) - 1u, (const void*)(haz_flags + k));
            for (uint64_t set = _mm512_test_epi8_mask(flags, flags); set != 0u; set &= set - 1u)
            {
                const uint32_t idx = k + (uint32_t)__builtin_ctzll(set);
                const uint32_t x = xbb_id[rs->sorted_v[idx]];
                if (x != UINT32_MAX && (few >> (x & 63u) & 1u) != 0u)
                {
                    const uint64_t call = haz_flags[idx] & 1u;
                    const uint64_t other = (haz_flags[idx] & 6u) != 0u ? 1u : 0u;
                    slab[x >> 6] |= call << (x & 63u);
                    slab[stride + (x >> 6)] |= other << (x & 63u);
                    left += (uint32_t)(call + other);
                    at[count] = idx;
                    count += 1u;
                }
            }
        }
    }
    for (uint32_t ri = 0u; ri < out->rpo_count && left != 0u; ri += 1u)
    {
        const uint32_t b = out->rpo_order[ri];
        const uint32_t m0 = out->bb_vmop_off[b];
        const uint32_t kinds = psum[m0 + out->bb_vmop_cnt[b]] - psum[m0];
        for (uint32_t q = 0u; kinds != 0u && q < stride; q += 1u)
        {
            const uint64_t calls = (kinds & 0xFFFFu) != 0u ? slab[q] : 0u;
            const uint64_t others = kinds >> 16 != 0u ? slab[stride + q] : 0u;
            if ((calls | others) != 0u)
            {
                const WfOptBlock* const blk = &fn->blocks[b];
                const uint64_t in = rows[(size_t)b * stride + q];
                uint64_t on = 0u;
                for (uint32_t s = 0u; s < blk->succ_count; s += 1u)
                {
                    const uint32_t to = fn->succs[blk->succ_off + s];
                    on |= rows[(size_t)to * stride + q] | (BUSTER_UNLIKELY(fn->blocks[to].phi_count != 0u) ? wf_b2_soa_phis_take(sf, ctx, out, to, b, q) : 0u);
                }
                const uint64_t todo = calls & (in | on);
                const uint64_t over = todo != 0u ? wf_b2_soa_over_calls(sf, ctx, out, psum, b, q, todo, in, on) : 0u;
                const uint64_t met = others & (in | on);
                slab[q] &= ~over;
                slab[stride + q] &= ~met;
                left -= (uint32_t)(__builtin_popcountll(over) + __builtin_popcountll(met));
            }
        }
    }
    // What no block has confirmed goes.
    for (uint32_t k = 0u; k < count && left != 0u; k += 1u)
    {
        const uint32_t idx = ((const uint32_t*)(slab + (size_t)stride * 2u))[k];
        const uint32_t x = xbb_id[rs->sorted_v[idx]];
        const uint32_t call = (uint32_t)(slab[x >> 6] >> (x & 63u)) & 1u;
        const uint32_t other = (uint32_t)(slab[stride + (x >> 6)] >> (x & 63u)) & 1u;
        haz_flags[idx] &= (uint8_t)~(call | other * 6u);
    }
    arena->used = saved;
}

// Cold >4096-interval zero-hazard fallback (0% on SQLite/Lua; keeps memset stub out of ra_alloc!).
static BUSTER_B2_COLD void wf_b2_soa_ra_zero_haz_flags(uint8_t* haz_flags, uint32_t nv)
{
    memset(haz_flags, 0, (size_t)nv);
}

// Puts the wide ones of the CNT values at SPILLED_V behind the others. Returns how many others there are.
static BUSTER_B2_COLD uint32_t wf_b2_soa_wide_spills_last(const WfOptSoAFunc* sf, uint32_t* spilled_v, uint32_t cnt)
{
    uint32_t narrow = 0u;
    for (uint32_t k = 0u; k < cnt; k += 1u)
    {
        const uint32_t v = spilled_v[k];
        if (!wf_ir_type_is_wide_vec(sf->ty[v]))
        {
            spilled_v[k] = spilled_v[narrow];
            spilled_v[narrow] = v;
            narrow += 1u;
        }
    }
    return narrow;
}

// Outlined spill-slot coloring & reducible start-map rebuild (skipped on 78.9% of SQLite fns; full -O3 in .text.unlikely.!).
static BUSTER_B2_OUTLINE bool wf_b2_soa_ra_finish_spills(WfOptIrArena* arena, const WfOptSoAFunc* sf,
                                                         const WfB2SoaCtx* ctx, const WfOptB2FuncOut* out,
                                                         WfB2SoaRaState* rs, uint32_t* spilled_v,
                                                         uint32_t spilled_cnt, WfB2Slots* slots)
{
    bool ok = false;
    if (BUSTER_UNLIKELY(!rs->weights_ready))
    {
        wf_b2_soa_ra_ensure_weights(sf, ctx, out, rs);
    }
    const uint32_t nval = sf->val_count;
    const uint32_t vp = sf->val_pad;
    const uint32_t nv = rs->nv;
    uint32_t* val_start = rs->val_start;
    if (rs->is_reducible)
    {
        val_start = (uint32_t*)wf_b2_soa_alloc(arena, (size_t)(vp + 1u) * sizeof(uint32_t));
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
        const uint32_t nval_pad16 = (nval + 15u) & ~15u;
        memset(rs->val_slot, 0xFF, (size_t)(nval_pad16 + 1u) * sizeof(uint16_t));
        const uint32_t narrow_cnt = BUSTER_UNLIKELY(slots->wide_bytes != 0u) ? wf_b2_soa_wide_spills_last(sf, spilled_v, spilled_cnt) : spilled_cnt;
        slots->scratch = wf_b2_soa_color_spills(arena, rs->lpos, vp, spilled_v, narrow_cnt, val_start, rs->val_end,
                                                rs->val_weight, rs->val_slot, ctx->unshared_slots);
        if (BUSTER_UNLIKELY(slots->wide_bytes != 0u))
        {
            slots->wide_first = (uint16_t)(slots->scratch + BUSTER_WF_B2_BORROWED);
            slots->wide_scratch = (uint16_t)(slots->wide_first + wf_b2_soa_color_spills(arena, rs->lpos, vp, spilled_v + narrow_cnt, spilled_cnt - narrow_cnt,
                                                                                        val_start, rs->val_end, rs->val_weight, rs->val_slot, ctx->unshared_slots));
            for (uint32_t k = narrow_cnt; k < spilled_cnt; k += 1u)
            {
                rs->val_slot[spilled_v[k]] = (uint16_t)(rs->val_slot[spilled_v[k]] + slots->wide_first);
            }
        }
        ok = true;
    }
    return ok;
}

// Phase 3: Zero-spill in-register 16-lane ZMM linear-scan allocator (LAZY loop weights, returns ever_used_rmask!).
static BUSTER_B2_NOINLINE bool wf_b2_soa_ra_alloc(WfOptIrArena* arena, const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                  const WfOptB2FuncOut* out, WfB2SoaRaState* rs,
                                                  uint32_t* out_spilled_cnt, WfB2Slots* slots,
                                                  uint16_t* out_callee_mask, uint64_t* out_ever_rmask)
{
    bool ok = false;
    const WfOptFunc* const fn = sf->base_fn;
    const uint32_t ni = sf->inst_count;
    const uint32_t nval = sf->val_count;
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
        if (BUSTER_UNLIKELY(rs->haz_overflow))
        {
            // Then every value is kept as if over a call: more spills, never a clobbered value.
            memset(rs->haz_flags, 1, nv);
        }
        else
        {
            wf_b2_soa_ra_exact_hazards(arena, sf, ctx, out, rs, rs->haz_flags);
        }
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
        non_gpr.banks[0].inited = false;
        non_gpr.banks[1].inited = false;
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
            uint8_t tied = BUSTER_WF_B2_REG_NONE; // of a vector or a mask
            const uint32_t k = (s >> 1) - 1u;
            if (__builtin_expect(v < ni && (s & 1u) == 0u && (vmops[k].flags & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u, 0))
            {
                const uint32_t tv = vmops[k].v_src0;
                if (vmops[k].v_dst == v && tv < nval && val_end[tv] == s)
                {
                    const uint32_t b = ctx->inst_bb[v];
                    const bool inside = k >= out->bb_vmop_off[b] && k + 1u < out->bb_vmop_off[b] + out->bb_vmop_cnt[b];
                    const uint8_t tl = val_reg[tv];
                    tie_m = (inside && tl < 16u) ? (UINT32_C(1) << tl) : 0u;
                    tied = inside && tl >= BUSTER_WF_B2_XMM_BASE ? tl : tied;
                }
            }
            if (__builtin_expect(has_phis && v < ni && (((phi_bits[v >> 6] >> (v & 63u)) & UINT64_C(1)) != 0u), 0))
            {
                if (pref == BUSTER_WF_B2_REG_NONE)
                {
                    const uint32_t a0 =
                        sf_op[v] == WF_IR_OP_PHI2 ? sf_op0[v] : fn->phi_args[wf_ir_aux_lo(sf->imm_u64[v])];
                    if (a0 < nval && val_reg[a0] != BUSTER_WF_B2_REG_NONE)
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
                    // r12 is the last callee-saved register a prologue can push: taking it first costs all five pushes.
                    const uint32_t early = free_m & ~(UINT32_C(1) << BUSTER_WF_B2_GPR_R12);
                    const uint32_t pick = pok != 0u ? pok : (cm != 0u ? cm : (early != 0u ? early : free_m));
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
                wf_b2_soa_alloc_non_gpr(sf, ctx, out, rs, &non_gpr, rc, v, s, e, hz, pref, tied, is_rm != 0u, val_reg,
                                        spilled_v, &spilled_cnt);
            }
        }

        ok = true;
        if (BUSTER_UNLIKELY(spilled_cnt > 0u))
        {
            ok = wf_b2_soa_ra_finish_spills(arena, sf, ctx, out, rs, spilled_v, spilled_cnt, slots);
        }
        *out_spilled_cnt = spilled_cnt;
        *out_callee_mask = (uint16_t)(ever_gpr & BUSTER_WF_B2_GPR_CALLEE_MASK);
        *out_ever_rmask = (uint64_t)ever_gpr |
                          (non_gpr.banks[0].inited ? ((uint64_t)(non_gpr.banks[0].ever & 0xFFFFu) << BUSTER_WF_B2_XMM_BASE) | ((uint64_t)(non_gpr.banks[0].ever >> 16) << BUSTER_WF_B2_XMM_HIGH_BASE)
                                                   : UINT64_C(0)) |
                          (non_gpr.banks[1].inited ? (uint64_t)non_gpr.banks[1].ever << BUSTER_WF_B2_KMASK_BASE : UINT64_C(0));
    }
    return ok;
}

// Parallel emitter for contiguous WF_MOP2_HOME_MOV batch [j..j_end) at the end of a block body.
static BUSTER_B2_OUTLINE void wf_b2_soa_emit_home_movs(WfB2SoaEmitCtx* ec, uint32_t j, uint32_t j_end)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t nval = sf->val_count;
    const uint32_t* const restrict val_loc_u32 = ec->val_loc_u32;
    const WfOptMop* const vmops = ec->out->vmops + ec->cur_moff;
    const uint32_t batch = j_end - j;

    WfB2ParCopy copies_stk[64];
    WfB2ParCopy remats_stk[64];
    WfB2ParCopy* copies = copies_stk;
    WfB2ParCopy* remats = remats_stk;
    bool buf_ok = true;
    if (BUSTER_UNLIKELY(batch > 64u))
    {
        copies = (WfB2ParCopy*)wf_b2_soa_alloc(ec->arena, (size_t)batch * sizeof(WfB2ParCopy));
        remats = (WfB2ParCopy*)wf_b2_soa_alloc(ec->arena, (size_t)batch * sizeof(WfB2ParCopy));
        if (copies == NULL || remats == NULL)
        {
            ec->mbuf->oom = true;
            buf_ok = false;
        }
    }

    if (buf_ok)
    {
        uint32_t nc = 0u;
        uint32_t nr = 0u;
        for (uint32_t k = j; k < j_end; k += 1u)
        {
            const WfOptMop* const m = &vmops[k];
            const uint32_t hv = m->v_dst;
            const uint32_t sv = m->v_src0;
            if (sv < nval && sf->op[sv] == WF_IR_OP_UNDEF)
            {
                continue;
            }
            // K-Match moves only what is alive, so both have a place, or the value is a constant.
            if (BUSTER_UNLIKELY(hv >= nval || sv >= nval || (val_loc_u32[hv] & UINT32_C(0x40000000)) != 0u ||
                                ((val_loc_u32[sv] & UINT32_C(0x40000000)) != 0u && !wf_b2_soa_is_remat(sf, sv))))
            {
                ec->mbuf->oom = true;
                break;
            }
            const uint32_t dloc = val_loc_u32[hv];
            const uint32_t dst_loc = (dloc & UINT32_C(0x80000000)) == 0u
                                         ? (dloc & 0xFFu)
                                         : ((uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + ((dloc >> 8) & 0xFFFFu));
            const uint32_t sloc = val_loc_u32[sv];
            const uint8_t hrc = wf_b2_type_rclass(sf->ty[hv]);
            if ((sloc & UINT32_C(0x40000000)) != 0u)
            {
                remats[nr].dst_loc = dst_loc;
                remats[nr].src_loc = UINT32_MAX;
                remats[nr].src_val = sv;
                remats[nr].width = m->width;
                remats[nr].rclass = hrc;
                remats[nr].done = 0u;
                nr += 1u;
            }
            else
            {
                const uint32_t src_loc = (sloc & UINT32_C(0x80000000)) == 0u
                                             ? (sloc & 0xFFu)
                                             : ((uint32_t)BUSTER_WF_B2_PHYS_REG_COUNT + ((sloc >> 8) & 0xFFFFu));
                if (src_loc != dst_loc)
                {
                    copies[nc].dst_loc = dst_loc;
                    copies[nc].src_loc = src_loc;
                    copies[nc].src_val = sv;
                    copies[nc].width = m->width;
                    copies[nc].rclass = hrc;
                    copies[nc].done = 0u;
                    nc += 1u;
                }
            }
        }

        if (nc == 1u && nr == 0u &&
            (copies[0].src_loc < BUSTER_WF_B2_PHYS_REG_COUNT || copies[0].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT))
        {
            wf_b2_emit_edge_move_single(ec->mbuf, ec->slots, NULL, copies[0].dst_loc, copies[0].src_loc, copies[0].width,
                                        copies[0].rclass);
        }
        else if (nc == 0u && nr == 1u && remats[0].dst_loc < BUSTER_WF_B2_PHYS_REG_COUNT)
        {
            wf_b2_emit_remat_to_reg(ec->mbuf, ec->fn, ec->ctx->alloca_off, remats[0].src_val,
                                    (uint8_t)remats[0].dst_loc, true);
        }
        else if (nc > 0u || nr > 0u)
        {
            wf_b2_soa_emit_sync_rmask(ec, j);
            const uint32_t pos = ((ec->cur_moff + j) << 1) + 2u;
            const uint64_t lmask = ec->live_rmask & wf_b2_soa_used_from(ec, pos);
            wf_b2_resolve_parallel_edge(ec->arena, ec->mbuf, ec->fn, ec->ctx->alloca_off, copies, nc, remats, nr, ec->slots, lmask);
        }
    }
}

// Outlined non-fast emitter for CALL_REL, PARAM_IN, MOV_UNDEF, spilled ops, and TWO_ADDR conflicts.
static BUSTER_B2_NOINLINE WfOptPhysMop* wf_b2_soa_emit_nonfast(WfB2SoaEmitCtx* ec, const WfOptMop* m, uint32_t j,
                                                            uint32_t head, uint32_t sp_raw, WfOptPhysMop* pm_p)
{
    const WfOptSoAFunc* const sf = ec->sf;
    const uint32_t nval = sf->val_count;
    const uint32_t* const restrict val_loc_u32 = ec->val_loc_u32;
    const uint32_t vd = m->v_dst;
    const uint32_t rd_loc = val_loc_u32[vd];
    const uint32_t mop = head & 0xFFu;
    const uint32_t sp = sp_raw & 3u;

    if (sp == 2u)
    {
        // MOV_UNDEF: emit nothing.
    }
    else if (mop == WF_MOP2_CALL_REL && (vd >= nval || rd_loc < BUSTER_WF_B2_PHYS_REG_COUNT))
    {
        uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
        if (vd < nval)
        {
            const uint8_t drc = wf_b2_type_rclass(sf->ty[vd]);
            ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE : (uint8_t)BUSTER_WF_B2_GPR_RAX;
        }
        const uint64_t lo = (uint64_t)WF_MOP2_CALL_REL | (uint64_t)(head & 0xFFFF00u) | ((uint64_t)ret_r << 32) |
                            UINT64_C(0xFFFFFF0000000000);
        const uint64_t hi = (uint64_t)m->aux << 32;
        memcpy(pm_p, &lo, 8u);
        memcpy((uint8_t*)pm_p + 8u, &hi, 8u);
        pm_p += 1;
        if (vd < nval && (uint8_t)rd_loc != ret_r)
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
        const bool copied = (head & ((uint32_t)BUSTER_WF_VMOP_F_MEM_FRAME << 24)) != 0u; // an aggregate, to its copy
        const bool spilled = !copied && rd_loc >= BUSTER_WF_B2_PHYS_REG_COUNT;
        const uint32_t flags = copied ? BUSTER_WF_PMOP_F_MEM_FRAME : spilled ? BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME : 0u;
        const int32_t disp = spilled ? wf_b2_slot_disp(ec->slots, (uint16_t)((rd_loc >> 8) & 0xFFFFu)) : m->disp;
        const uint64_t lo = (uint64_t)WF_MOP2_PARAM_IN | (uint64_t)(head & 0xFFFF00u) | ((uint64_t)flags << 24) |
                            ((uint64_t)(uint8_t)rd_loc << 32) | UINT64_C(0xFFFFFF0000000000);
        const uint64_t hi = (uint64_t)(uint32_t)disp | ((uint64_t)m->aux << 32);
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
                                                      const WfB2Slots* slots, uint32_t pmop_cap,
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
    mbuf.scratch_rmask = 0u;
    mbuf.borrowed = 0u;
    mbuf.wide_borrowed = 0u;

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
    ec.slots = slots;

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
                    if (__builtin_expect((head & 0xFFu) == WF_MOP2_HOME_MOV, 0))
                    {
                        const uint32_t j0 = (uint32_t)(m - m_base);
                        const WfOptMop* me = m + 1;
                        while (me < m_end && me->op == WF_MOP2_HOME_MOV)
                        {
                            me += 1;
                        }
                        const uint32_t j1 = (uint32_t)(me - m_base);
                        mbuf.count = (uint32_t)(pm_p - pm_arr);
                        wf_b2_soa_emit_home_movs(&ec, j0, j1);
                        pm_p = pm_arr + mbuf.count;
                        if (__builtin_expect(mbuf.oom || mbuf.count + (mcnt - j1) * 3u + 8u > pmop_cap, 0))
                        {
                            mbuf.oom = true;
                            break;
                        }
                        m = me - 1;
                        continue;
                    }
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
    out->callee_saved_mask |= (uint16_t)(mbuf.scratch_rmask & BUSTER_WF_B2_GPR_CALLEE_MASK);
    out->frame_bytes += !mbuf.oom && mbuf.borrowed > 2u ? (mbuf.borrowed - 2u) * 16u : 0u; // two are there already, for the edges
    wf_b2_soa_count_wide_slots(out, slots, &mbuf);
    return !mbuf.oom;
}

// Phase 6b: Cold certificate-recording emitter (--verify only; bit-identical PhysMop stream!).
static BUSTER_B2_COLD bool wf_b2_soa_ra_emit_certs(WfOptIrArena* arena, const WfOptSoAFunc* sf, const WfB2SoaCtx* ctx,
                                                   WfOptB2FuncOut* out, const WfB2SoaRaState* rs,
                                                   const uint32_t* val_loc_u32, const WfB2Slots* slots, uint32_t pmop_cap,
                                                   uint64_t ever_used_rmask)
{
    const uint32_t nval = sf->val_count;
    const WfOptMop* const vmops = out->vmops;

    WfB2MopBuf mbuf;
    mbuf.mops = out->pmops;
    mbuf.certs = out->pcerts;
    mbuf.count = 0u;
    mbuf.cap = pmop_cap;
    mbuf.oom = false;
    mbuf.scratch_rmask = 0u;
    mbuf.borrowed = 0u;
    mbuf.wide_borrowed = 0u;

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
    ec.slots = slots;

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
                ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) == 0u || vd >= nval || ld == lr0 || (ld != lr1 && ld != lr2)))
            {
                if ((mfl & BUSTER_WF_VMOP_F_TWO_ADDR) != 0u && vd < nval && m->v_src0 < nval)
                {
                    if (ld != lr0)
                    {
                        WfOptPhysMop cp = { WF_MOP2_MOV_RR, m->width, 0u, 0u, ld, lr0, BUSTER_WF_B2_REG_NONE,
                                            BUSTER_WF_B2_REG_NONE, 0, 0 };
                        wf_b2_emit_pmop(&mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
                        lr0 = ld;
                    }
                }
                WfOptPhysMop pm = { mop, m->width, m->cc_scale, (uint8_t)(mfl & BUSTER_WF_PMOP_F_COPY_MASK), ld, lr0,
                                    lr1, lr2, m->disp, (int32_t)m->aux };
                wf_b2_emit_pmop(&mbuf, pm, wf_b2_cert_selected(moff + j, BUSTER_WF_B2_SLOT_NONE));
            }
            else if (mop == WF_MOP2_HOME_MOV)
            {
                uint32_t j1 = j + 1u;
                while (j1 < mcnt && vmops[moff + j1].op == WF_MOP2_HOME_MOV)
                {
                    j1 += 1u;
                }
                wf_b2_soa_emit_home_movs(&ec, j, j1);
                j = j1 - 1u;
            }
            else if (sp == 2u || (sp == 0u && (rd_loc & UINT32_C(0x40000000)) != 0u))
            {
                continue;
            }
            else if (mop == WF_MOP2_CALL_REL && (vd >= nval || ld < BUSTER_WF_B2_PHYS_REG_COUNT))
            {
                uint8_t ret_r = BUSTER_WF_B2_REG_NONE;
                if (vd < nval)
                {
                    const uint8_t drc = wf_b2_type_rclass(sf->ty[vd]);
                    ret_r = drc == WF_B2_RC_XMM ? (uint8_t)BUSTER_WF_B2_XMM_BASE : (uint8_t)BUSTER_WF_B2_GPR_RAX;
                }
                WfOptPhysMop pm = { WF_MOP2_CALL_REL, m->width, m->cc_scale, 0u, ret_r, BUSTER_WF_B2_REG_NONE,
                                    BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, 0, (int32_t)m->aux };
                wf_b2_emit_pmop(&mbuf, pm, wf_b2_cert_selected(moff + j, BUSTER_WF_B2_SLOT_NONE));
                if (vd < nval && ld != ret_r)
                {
                    WfOptPhysMop cp = { WF_MOP2_MOV_RR, m->width, 0u, 0u, ld, ret_r, BUSTER_WF_B2_REG_NONE,
                                        BUSTER_WF_B2_REG_NONE, 0, 0 };
                    wf_b2_emit_pmop(&mbuf, cp, wf_b2_cert_move(BUSTER_WF_B2_SLOT_NONE));
                }
            }
            else if (sp == 3u)
            {
                const uint16_t sd_slot = (uint16_t)((rd_loc >> 8) & 0xFFFFu);
                const bool copied = (m->flags & BUSTER_WF_VMOP_F_MEM_FRAME) != 0u; // an aggregate, to its copy
                const bool spilled = !copied && ld == BUSTER_WF_B2_REG_NONE;
                WfOptPhysMop pm = { WF_MOP2_PARAM_IN, m->width, m->cc_scale,
                                    copied    ? BUSTER_WF_PMOP_F_MEM_FRAME
                                    : spilled ? (uint8_t)(BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_FRAME)
                                              : 0u,
                                    ld, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE,
                                    spilled ? wf_b2_slot_disp(slots, sd_slot) : m->disp, (int32_t)m->aux };
                const uint16_t p_slot = spilled ? sd_slot : BUSTER_WF_B2_SLOT_NONE;
                wf_b2_emit_pmop(&mbuf, pm, wf_b2_cert_selected(moff + j, p_slot));
            }
            else
            {
                wf_b2_soa_emit_slow(&ec, j, ((moff + j) << 1) + 2u, m, rd_loc, r0_loc, r1_loc, r2_loc);
            }
        }
        out->bb_pmop_cnt[b] = mbuf.count - out->bb_pmop_off[b];
    }
    out->pmop_count = mbuf.count;
    out->callee_saved_mask |= (uint16_t)(mbuf.scratch_rmask & BUSTER_WF_B2_GPR_CALLEE_MASK);
    out->frame_bytes += !mbuf.oom && mbuf.borrowed > 2u ? (mbuf.borrowed - 2u) * 16u : 0u; // two are there already, for the edges
    wf_b2_soa_count_wide_slots(out, slots, &mbuf);
    return !mbuf.oom;
}

// Outlined 16-wide AVX-512 val_loc_u32 packer for functions with spills (21.1% of SQLite fns; full -O3 in .text.unlikely.!).
static BUSTER_B2_OUTLINE void wf_b2_soa_ra_pack_spilled_locs(const uint8_t* restrict val_reg,
                                                             const uint16_t* restrict val_slot,
                                                             uint32_t* restrict val_loc_u32, uint32_t nval)
{
    const __m512i v_255 = _mm512_set1_epi32(255);
    const __m512i v_remat = _mm512_set1_epi32((int)UINT32_C(0xC0FFFFFF));
    const __m512i v_sp_base = _mm512_set1_epi32((int)UINT32_C(0x800000FF));
    const __m512i v_slot_none = _mm512_set1_epi32(0xFFFF);
    BUSTER_B2_NOUNROLL
    for (uint32_t v = 0u; v < nval; v += 16u)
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
    const uint32_t nval = sf->val_count;
    const uint32_t vp = sf->val_pad;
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
    const size_t sz_ve = wf_b2_soa_align64((size_t)(vp + 1u) * sizeof(uint32_t));
    const size_t sz_hf = wf_b2_soa_align64((size_t)(vp + 16u));
    const size_t sz_nb4 = wf_b2_soa_align64((size_t)nb_nz * sizeof(uint32_t));
    const size_t sz_ne4 = wf_b2_soa_align64((size_t)ne_nz * sizeof(uint32_t));
    const bool zero_ve = (nb > 1u || nval > ni);
    const bool zero_bb = (out->rpo_count < nb);
    const size_t sz_zero = sz_ne4 * 2u + (zero_bb ? sz_nb4 * 2u : 0u) + (zero_ve ? sz_ve : 0u);

    const size_t sz_vs = rs.is_reducible ? 0u : sz_ve;
    const size_t sz_vw = is_acyc ? 0u : wf_b2_soa_align64((size_t)(vp + 32u) * sizeof(uint32_t));
    const size_t sz_np1 = wf_b2_soa_align64((size_t)(vp + 1u));
    const size_t sz_np2 = wf_b2_soa_align64((size_t)(vp + 1u) * sizeof(uint16_t));
    const size_t sz_hp = wf_b2_soa_align64((size_t)(M + 4u) * sizeof(uint32_t));
    const size_t sz_sv = wf_b2_soa_align64((size_t)(vp + 16u) * sizeof(uint32_t));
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
        uint16_t callee_mask = 0u;
        uint64_t ever_rmask = 0u;
        const uint16_t wide_first = ctx->wide_bytes != 0u ? (uint16_t)BUSTER_WF_B2_BORROWED : UINT16_MAX; // behind no spill slot, but the emergency ones
        WfB2Slots slots = {
            .static_alloca_bytes = ctx->static_alloca_bytes,
            .wide_first = wide_first,
            .wide_scratch = wide_first,
            .wide_bytes = ctx->wide_bytes,
            .upper = (wf_ir_type_isa(WF_IR_TY_V512) & ~fn->isa) == 0u,
        };
        if (wf_b2_soa_ra_build_intervals(&work->arena, sf, ctx, out, &rs) &&
            wf_b2_soa_ra_alloc(&work->arena, sf, ctx, out, &rs, &spilled_cnt, &slots, &callee_mask, &ever_rmask))
        {
            out->spill_slot_count = slots.scratch;
            out->scratch_slot = slots.scratch;
            out->callee_saved_mask = callee_mask;
            out->frame_bytes = ((ctx->static_alloca_bytes + 15u) & ~15u) + ((uint32_t)slots.scratch + 2u) * 16u;
            out->wide_bytes = slots.wide_bytes;
            out->has_masks = ctx->has_masks;
            out->wide_slot_first = slots.wide_bytes != 0u ? slots.wide_first : 0u;
            out->wide_slot_count = 0u;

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
                    for (uint32_t v = 0u; v < nval; v += 16u)
                    {
                        const __m512i vr = _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(rs.val_reg + v)));
                        const __mmask16 is_none = _mm512_cmpeq_epi32_mask(vr, v_255);
                        _mm512_store_si512((void*)(val_loc_u32 + v), _mm512_mask_mov_epi32(vr, is_none, v_remat));
                    }
                }
                else
                {
                    wf_b2_soa_ra_pack_spilled_locs(rs.val_reg, rs.val_slot, val_loc_u32, nval);
                }
                val_loc_u32[nval] = 0x000000FFu;

                bool emit_ok =
                    __builtin_expect(!record_certs, 1)
                        ? wf_b2_soa_ra_emit_fast(&work->arena, sf, ctx, out, &rs, val_loc_u32, &slots, pmop_cap,
                                                 ever_rmask)
                        : wf_b2_soa_ra_emit_certs(&work->arena, sf, ctx, out, &rs, val_loc_u32, &slots, pmop_cap,
                                                  ever_rmask);

                if (BUSTER_UNLIKELY(!emit_ok))
                {
                    // Operations that borrow registers take more than the four places the buffer has for one: once more,
                    // with room for the most that any can take.
                    const uint32_t most = M * (3u * BUSTER_WF_B2_BORROWED + 4u) + nb * 4u + 128u;
                    out->pmops = (WfOptPhysMop*)wf_opt_ir_arena_alloc(&work->arena, (size_t)most * sizeof(WfOptPhysMop), 64u);
                    out->pcerts = record_certs ? (WfOptPhysCert*)wf_opt_ir_arena_alloc(&work->arena, (size_t)most * sizeof(WfOptPhysCert), 64u)
                                               : NULL;
                    emit_ok = out->pmops != NULL && (!record_certs || out->pcerts != NULL) &&
                              (record_certs ? wf_b2_soa_ra_emit_certs(&work->arena, sf, ctx, out, &rs, val_loc_u32, &slots, most, ever_rmask)
                                            : wf_b2_soa_ra_emit_fast(&work->arena, sf, ctx, out, &rs, val_loc_u32, &slots, most, ever_rmask));
                }

                bool edges_ok = true;
                if (emit_ok && total_phi_in > 0u)
                {
                    edges_ok = wf_b2_soa_resolve_all_edges(&work->arena, sf, ctx, out, rs.val_reg, rs.val_slot,
                                                           &slots, edge_cap);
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
        ctx.has_bmi1 = (work->isa & BUSTER_WF_B2_ISA_BMI1) != 0u;
        ctx.syms = work->syms;
        ok = wf_b2_soa_match(work, sf, out, &ctx);
    }
    if (ok && (kernel_mask & WF_B2_K_RA) != 0u)
    {
        ctx.unshared_slots = work->unshared_slots;
        ok = wf_b2_soa_ra(work, sf, out, &ctx, record_certs);
    }
    return ok;
}
