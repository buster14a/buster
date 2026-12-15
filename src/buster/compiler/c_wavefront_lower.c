// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stages 3 & 4 V6: 64-Wide Structuring (with exact unary_amp_mask), Single-Register 64-bit WfVal,
// Inlined Hot 32-bit ALU Emission, Jump-Table-Free Dispatch, and pdepth-Keyed 1-Pass Operator Stack.
// (9700X A/B proof vs 32-lane RMQ-NSV: -18.2% cycles, 4.63 vs 3.95 IPC, -12.8% branch misses.)
#ifndef BUSTER_C_WAVEFRONT_LOWER_C
#define BUSTER_C_WAVEFRONT_LOWER_C

#include "buster/compiler/c_wavefront_base.h"
#include "buster/compiler/c_wavefront_encode.c"

static const uint8_t wf_arg_regs[6] = {
    WF_REG_RDI,
    WF_REG_RSI,
    WF_REG_RDX,
    WF_REG_RCX,
    WF_REG_R8,
    WF_REG_R9,
};

// Callee-saved hot-local register pool (r12 restricted to non-pointer scalars so [base+disp32] never needs SIB).
#ifdef WF_4CALLEE
#define BUSTER_WF_MAX_CALLEE 4u
static const uint8_t wf_callee_regs[4] = {
    WF_REG_RBX,
    WF_REG_R13,
    WF_REG_R14,
    WF_REG_R15,
};
#else
#define BUSTER_WF_MAX_CALLEE 5u
static const uint8_t wf_callee_regs[5] = {
    WF_REG_RBX,
    WF_REG_R13,
    WF_REG_R14,
    WF_REG_R15,
    WF_REG_R12,
};
#endif

// Disjoint expression temp pool bitmask (R8,R9,R10,RDI,RSI,RAX,RDX = 0x07C5; never R11/RCX/callee-saved).
#define BUSTER_WF_TREE_REG_MASK 0x07C5u

static inline __attribute__((always_inline)) uint8_t wf_alloc_tree_reg(uint32_t* live_mask)
{
    const uint32_t free_hi = (BUSTER_WF_TREE_REG_MASK & 0x07C0u) & ~(*live_mask);
    const uint32_t free_all = BUSTER_WF_TREE_REG_MASK & ~(*live_mask);
    const uint32_t pick = free_hi != 0u ? free_hi : free_all;
    const uint8_t r = pick != 0u ? (uint8_t)__builtin_ctz(pick) : WF_REG_RAX;
    *live_mask |= UINT32_C(1) << r;
    return r;
}

static inline __attribute__((always_inline)) void wf_free_tree_reg(uint32_t* live_mask, uint8_t r)
{
    *live_mask &= ~(UINT32_C(1) << r);
}

static const uint8_t wf_prec_lut_lo[64] __attribute__((aligned(64))) = {
    [WF_TOK_EOF] = 0,          [WF_TOK_IDENT] = 15,      [WF_TOK_INT] = 15,        [WF_TOK_STR] = 15,
    [WF_TOK_CHAR] = 15,        [WF_TOK_DOT] = 14,        [WF_TOK_ARROW] = 14,      [WF_TOK_ASSIGN] = 2,
    [WF_TOK_ADD_ASSIGN] = 2,   [WF_TOK_SUB_ASSIGN] = 2,  [WF_TOK_MUL_ASSIGN] = 2,  [WF_TOK_DIV_ASSIGN] = 2,
    [WF_TOK_MOD_ASSIGN] = 2,   [WF_TOK_AND_ASSIGN] = 2,  [WF_TOK_OR_ASSIGN] = 2,   [WF_TOK_XOR_ASSIGN] = 2,
    [WF_TOK_SHL_ASSIGN] = 2,   [WF_TOK_SHR_ASSIGN] = 2,  [WF_TOK_LOR] = 3,         [WF_TOK_LAND] = 4,
    [WF_TOK_BITOR] = 5,        [WF_TOK_BITXOR] = 6,      [WF_TOK_AMP] = 7,         [WF_TOK_EQ] = 8,
    [WF_TOK_NE] = 8,           [WF_TOK_LT] = 9,          [WF_TOK_LE] = 9,          [WF_TOK_GT] = 9,
    [WF_TOK_GE] = 9,           [WF_TOK_SHL] = 10,        [WF_TOK_SHR] = 10,        [WF_TOK_PLUS] = 11,
    [WF_TOK_MINUS] = 11,       [WF_TOK_STAR] = 12,       [WF_TOK_SLASH] = 12,      [WF_TOK_PERCENT] = 12,
    [WF_TOK_LNOT] = 13,        [WF_TOK_BITNOT] = 13,     [WF_TOK_DEC] = 13,        [WF_TOK_INC] = 13,
};

static const uint8_t wf_unary_cand_lut[64] __attribute__((aligned(64))) = {
    [WF_TOK_PLUS]   = 1u,
    [WF_TOK_MINUS]  = 1u,
    [WF_TOK_STAR]   = 1u,
    [WF_TOK_AMP]    = 1u,
    [WF_TOK_LNOT]   = 1u,
    [WF_TOK_BITNOT] = 1u,
    [WF_TOK_INC]    = 1u,
    [WF_TOK_DEC]    = 1u,
};

static const uint8_t wf_cassign_ri_lut[64] = {
    [WF_TOK_ADD_ASSIGN] = WF_MOP_ADD_RI,
    [WF_TOK_SUB_ASSIGN] = WF_MOP_SUB_RI,
    [WF_TOK_AND_ASSIGN] = WF_MOP_AND_RI,
    [WF_TOK_OR_ASSIGN]  = WF_MOP_OR_RI,
    [WF_TOK_XOR_ASSIGN] = WF_MOP_XOR_RI,
};

static const uint8_t wf_cassign_rr_lut[64] = {
    [WF_TOK_ADD_ASSIGN] = WF_MOP_ADD_RR,
    [WF_TOK_SUB_ASSIGN] = WF_MOP_SUB_RR,
    [WF_TOK_MUL_ASSIGN] = WF_MOP_IMUL_RR,
    [WF_TOK_AND_ASSIGN] = WF_MOP_AND_RR,
    [WF_TOK_OR_ASSIGN]  = WF_MOP_OR_RR,
    [WF_TOK_XOR_ASSIGN] = WF_MOP_XOR_RR,
};

static const uint8_t wf_op_ri_lut[64] = {
    [WF_TOK_PLUS]   = WF_MOP_ADD_RI,
    [WF_TOK_MINUS]  = WF_MOP_SUB_RI,
    [WF_TOK_AMP]    = WF_MOP_AND_RI,
    [WF_TOK_BITOR]  = WF_MOP_OR_RI,
    [WF_TOK_BITXOR] = WF_MOP_XOR_RI,
};

static const uint8_t wf_op_mem_lut[64] = {
    [WF_TOK_PLUS]   = WF_MOP_ADD_MEM,
    [WF_TOK_MINUS]  = WF_MOP_SUB_MEM,
    [WF_TOK_AMP]    = WF_MOP_AND_MEM,
    [WF_TOK_BITOR]  = WF_MOP_OR_MEM,
    [WF_TOK_BITXOR] = WF_MOP_XOR_MEM,
    [WF_TOK_EQ]     = WF_MOP_CMP_MEM,
    [WF_TOK_NE]     = WF_MOP_CMP_MEM,
    [WF_TOK_LT]     = WF_MOP_CMP_MEM,
    [WF_TOK_LE]     = WF_MOP_CMP_MEM,
    [WF_TOK_GT]     = WF_MOP_CMP_MEM,
    [WF_TOK_GE]     = WF_MOP_CMP_MEM,
};

static const uint8_t wf_op_rr_lut[64] = {
    [WF_TOK_PLUS]   = WF_MOP_ADD_RR,
    [WF_TOK_MINUS]  = WF_MOP_SUB_RR,
    [WF_TOK_STAR]   = WF_MOP_IMUL_RR,
    [WF_TOK_AMP]    = WF_MOP_AND_RR,
    [WF_TOK_BITOR]  = WF_MOP_OR_RR,
    [WF_TOK_BITXOR] = WF_MOP_XOR_RR,
};

// 128-byte pre-baked 32-bit binary op table indexed by ((tok - WF_TOK_BITOR) | (rv & 0x30u)):
//   tok - 45: 0=BITOR, 1=BITXOR, 2=AMP, 3..8=EQ..GE(slow), 9=SHL, 10=SHR, 11=PLUS, 12=MINUS, 13=STAR, 14..15=slow.
//   0x00=REG (RR), 0x10=LVAL/STACK (MEM), 0x20=IMM (RI), 0x30=unused.
#define BUSTER_WF_BOP32(op) ((uint16_t)((op) | (2u << 6)))
#define BUSTER_WF_BSLOW UINT16_C(0x100)
static const uint16_t wf_binop_op64[64] __attribute__((aligned(64))) = {
    // 0x00..0x0f: REG (RR)
    BUSTER_WF_BOP32(WF_MOP_OR_RR), BUSTER_WF_BOP32(WF_MOP_XOR_RR), BUSTER_WF_BOP32(WF_MOP_AND_RR),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BOP32(WF_MOP_ADD_RR), BUSTER_WF_BOP32(WF_MOP_SUB_RR), BUSTER_WF_BOP32(WF_MOP_IMUL_RR),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x10..0x1f: LVAL/STACK (MEM)
    BUSTER_WF_BOP32(WF_MOP_OR_MEM), BUSTER_WF_BOP32(WF_MOP_XOR_MEM), BUSTER_WF_BOP32(WF_MOP_AND_MEM),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BOP32(WF_MOP_ADD_MEM), BUSTER_WF_BOP32(WF_MOP_SUB_MEM), BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x20..0x2f: IMM (RI)
    BUSTER_WF_BOP32(WF_MOP_OR_RI), BUSTER_WF_BOP32(WF_MOP_XOR_RI), BUSTER_WF_BOP32(WF_MOP_AND_RI),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BOP32(WF_MOP_SHL_RI), BUSTER_WF_BOP32(WF_MOP_SAR_RI),
    BUSTER_WF_BOP32(WF_MOP_ADD_RI), BUSTER_WF_BOP32(WF_MOP_SUB_RI), BUSTER_WF_BOP32(WF_MOP_IMUL_RI),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x30..0x3f: unused
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
};
#undef BUSTER_WF_BSLOW

// Pre-baked 32-bit LHS load MicroOp low word indexed by (lv & 63): (op | (2<<6) | (reg<<12)).
#define BUSTER_WF_LV16(op) \
    ((op) | (2u << 6) | (0u << 12)),  ((op) | (2u << 6) | (1u << 12)),  ((op) | (2u << 6) | (2u << 12)),  ((op) | (2u << 6) | (3u << 12)),  \
    ((op) | (2u << 6) | (4u << 12)),  ((op) | (2u << 6) | (5u << 12)),  ((op) | (2u << 6) | (6u << 12)),  ((op) | (2u << 6) | (7u << 12)),  \
    ((op) | (2u << 6) | (8u << 12)),  ((op) | (2u << 6) | (9u << 12)),  ((op) | (2u << 6) | (10u << 12)), ((op) | (2u << 6) | (11u << 12)), \
    ((op) | (2u << 6) | (12u << 12)), ((op) | (2u << 6) | (13u << 12)), ((op) | (2u << 6) | (14u << 12)), ((op) | (2u << 6) | (15u << 12))

static const uint32_t wf_lv_base_mop[64] __attribute__((aligned(64))) = {
    BUSTER_WF_LV16(WF_MOP_MOV_RR),
    BUSTER_WF_LV16(WF_MOP_LOAD_DISP),
    BUSTER_WF_LV16(WF_MOP_MOV_RI32),
    BUSTER_WF_LV16(WF_MOP_LOAD_DISP),
};
#undef BUSTER_WF_LV16

// Pre-baked 32-bit operator table for shunting-yard (4 cache lines vs 8):
//   bits [19:16] = prec, bit [15] = right_assoc, bits [14:9] = tok, bits [3:0] = fast_idx.
//   Since pushed otop clears bit 15 and always has bits [14:0] != 0, thresh = push_op & 0xffff8000u!
#define BUSTER_WF_OP_FIDX(tok) \
    (((tok) >= WF_TOK_BITOR && (tok) <= WF_TOK_STAR) ? (uint32_t)((tok) - WF_TOK_BITOR) : UINT32_C(15))
#define BUSTER_WF_OPL(tok, prec) \
    (((uint32_t)(prec) << 16) | ((uint32_t)(tok) << 9) | BUSTER_WF_OP_FIDX(tok))
#define BUSTER_WF_OPR(tok, prec) \
    (((uint32_t)(prec) << 16) | UINT32_C(0x8000) | ((uint32_t)(tok) << 9) | BUSTER_WF_OP_FIDX(tok))

static const uint32_t wf_op_lut32[64] __attribute__((aligned(64))) = {
    [WF_TOK_ASSIGN]     = BUSTER_WF_OPR(WF_TOK_ASSIGN, 2u),
    [WF_TOK_ADD_ASSIGN] = BUSTER_WF_OPR(WF_TOK_ADD_ASSIGN, 2u),
    [WF_TOK_SUB_ASSIGN] = BUSTER_WF_OPR(WF_TOK_SUB_ASSIGN, 2u),
    [WF_TOK_MUL_ASSIGN] = BUSTER_WF_OPR(WF_TOK_MUL_ASSIGN, 2u),
    [WF_TOK_DIV_ASSIGN] = BUSTER_WF_OPR(WF_TOK_DIV_ASSIGN, 2u),
    [WF_TOK_MOD_ASSIGN] = BUSTER_WF_OPR(WF_TOK_MOD_ASSIGN, 2u),
    [WF_TOK_AND_ASSIGN] = BUSTER_WF_OPR(WF_TOK_AND_ASSIGN, 2u),
    [WF_TOK_OR_ASSIGN]  = BUSTER_WF_OPR(WF_TOK_OR_ASSIGN, 2u),
    [WF_TOK_XOR_ASSIGN] = BUSTER_WF_OPR(WF_TOK_XOR_ASSIGN, 2u),
    [WF_TOK_SHL_ASSIGN] = BUSTER_WF_OPR(WF_TOK_SHL_ASSIGN, 2u),
    [WF_TOK_SHR_ASSIGN] = BUSTER_WF_OPR(WF_TOK_SHR_ASSIGN, 2u),
    [WF_TOK_LOR]        = BUSTER_WF_OPL(WF_TOK_LOR, 4u),
    [WF_TOK_LAND]       = BUSTER_WF_OPL(WF_TOK_LAND, 5u),
    [WF_TOK_BITOR]      = BUSTER_WF_OPL(WF_TOK_BITOR, 6u),
    [WF_TOK_BITXOR]     = BUSTER_WF_OPL(WF_TOK_BITXOR, 7u),
    [WF_TOK_AMP]        = BUSTER_WF_OPL(WF_TOK_AMP, 8u),
    [WF_TOK_EQ]         = BUSTER_WF_OPL(WF_TOK_EQ, 9u),
    [WF_TOK_NE]         = BUSTER_WF_OPL(WF_TOK_NE, 9u),
    [WF_TOK_LT]         = BUSTER_WF_OPL(WF_TOK_LT, 10u),
    [WF_TOK_LE]         = BUSTER_WF_OPL(WF_TOK_LE, 10u),
    [WF_TOK_GT]         = BUSTER_WF_OPL(WF_TOK_GT, 10u),
    [WF_TOK_GE]         = BUSTER_WF_OPL(WF_TOK_GE, 10u),
    [WF_TOK_SHL]        = BUSTER_WF_OPL(WF_TOK_SHL, 11u),
    [WF_TOK_SHR]        = BUSTER_WF_OPL(WF_TOK_SHR, 11u),
    [WF_TOK_PLUS]       = BUSTER_WF_OPL(WF_TOK_PLUS, 12u),
    [WF_TOK_MINUS]      = BUSTER_WF_OPL(WF_TOK_MINUS, 12u),
    [WF_TOK_STAR]       = BUSTER_WF_OPL(WF_TOK_STAR, 13u),
    [WF_TOK_SLASH]      = BUSTER_WF_OPL(WF_TOK_SLASH, 13u),
    [WF_TOK_PERCENT]    = BUSTER_WF_OPL(WF_TOK_PERCENT, 13u),
};
#undef BUSTER_WF_OP_FIDX
#undef BUSTER_WF_OPL
#undef BUSTER_WF_OPR

// Compact 12-byte x86-64 condition code LUTs indexed by (tok - WF_TOK_EQ) for tok in [WF_TOK_EQ..WF_TOK_GE].
static const uint8_t wf_cc_lut[2][6] = {
    { WF_CC_E, WF_CC_NE, WF_CC_L, WF_CC_LE, WF_CC_G, WF_CC_GE },
    { WF_CC_E, WF_CC_NE, WF_CC_B, WF_CC_BE, WF_CC_A, WF_CC_AE },
};

static const uint8_t wf_inv_cc_lut[2][6] = {
    { WF_CC_NE, WF_CC_E, WF_CC_GE, WF_CC_G, WF_CC_LE, WF_CC_L },
    { WF_CC_NE, WF_CC_E, WF_CC_AE, WF_CC_A, WF_CC_BE, WF_CC_B },
};

BUSTER_WF_COLD
static uint64_t wf_structure_tail_cold(WfEngine* eng, uint32_t i, uint32_t count, uint8_t cb, uint8_t cp, uint64_t prev_val)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    uint8_t* const bdepth = tile->brace_depth;
    uint8_t* const pdepth = tile->paren_depth;
    const uint32_t w = i >> 6;
    const uint64_t vmask = (UINT64_C(1) << (count - i)) - 1u;
    const __m512i v_one = _mm512_set1_epi8(1);
    const __m512i v_ends4 = _mm512_setr_epi32(0x3f2f1f0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i v_cperm = _mm512_setr_epi32(
        0x00000000, 0x00000000, 0x00000000, 0x00000000,
        0x01010101, 0x01010101, 0x01010101, 0x01010101,
        0x02020202, 0x02020202, 0x02020202, 0x02020202,
        0x03030303, 0x03030303, 0x03030303, 0x03030303);

    const __m512i vk = _mm512_load_si512((const void*)(kinds + i));
    const __mmask64 mb_l = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LBRACE));
    const __mmask64 mb_r = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RBRACE));
    const __mmask64 mp_l = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_LPAREN));
    const __mmask64 mp_r = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RPAREN));
    const __mmask64 m_semi = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_SEMI));
    const __mmask64 m_amp = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_AMP));
    const __mmask64 m_comma = _mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_COMMA));
    const uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_IDENT));
    const uint64_t m_val = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(vk, v_one), _mm512_set1_epi8(3)) |
                           (uint64_t)_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_RBRACKET));

    __m512i db = _mm512_mask_mov_epi8(_mm512_movm_epi8(mb_r), mb_l, v_one);
    __m512i dp = _mm512_mask_mov_epi8(_mm512_movm_epi8(mp_r), mp_l, v_one);
    db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 1));
    dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 1));
    db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 2));
    dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 2));
    db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 4));
    dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 4));
    db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 8));
    dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 8));

    __m128i eb_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, db));
    __m128i ep_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, dp));
    eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 1));
    ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 1));
    eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 2));
    ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 2));

    const __m128i bc4 = _mm_add_epi8(_mm_set1_epi8((char)cb), _mm_bslli_si128(eb_v, 1));
    const __m128i pc4 = _mm_add_epi8(_mm_set1_epi8((char)cp), _mm_bslli_si128(ep_v, 1));
    const __m512i fb = _mm512_add_epi8(db, _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(bc4)));
    const __m512i fp = _mm512_add_epi8(dp, _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(pc4)));
    _mm512_store_si512((void*)(bdepth + i), fb);
    _mm512_store_si512((void*)(pdepth + i), fp);

    const uint64_t m_b0 = (uint64_t)_mm512_testn_epi8_mask(fb, fb);
    const uint64_t m_p0 = (uint64_t)_mm512_testn_epi8_mask(fp, fp);
    const uint64_t m_p1 = (uint64_t)_mm512_cmpeq_epi8_mask(fp, v_one);
    const uint64_t m_rb0 = (uint64_t)mb_r & m_b0 & vmask;
    tile->semi_mask[w] = (uint64_t)m_semi & vmask;
    tile->rbrace_b0_mask[w] = m_rb0;
    tile->top_end_mask[w] = (m_rb0 | ((uint64_t)m_semi & m_b0 & m_p0)) & vmask;
    const uint64_t amp_w = (uint64_t)m_amp & ~((m_val << 1) | prev_val) & (((m_id | (uint64_t)mp_l) >> 1) | (UINT64_C(1) << 63)) & vmask;
    tile->amp_mask[w] = amp_w;
    tile->comma_mask[w] = (uint64_t)m_comma & vmask;
    tile->comma_p0_mask[w] = (uint64_t)m_comma & m_p0 & vmask;
    tile->comma_p1_mask[w] = (uint64_t)m_comma & m_p1 & vmask;
    tile->rparen_mask[w] = (uint64_t)mp_r & vmask;
    tile->rparen_p0_mask[w] = (uint64_t)mp_r & m_p0 & vmask;
    eng->carry_brace = bdepth[count - 1u];
    eng->carry_paren = pdepth[count - 1u];
    return amp_w;
}

// Stage 3A: 64-wide AVX-512 structural depth scan + exact unary_amp_mask (zero stack spills, cold tail!).
BUSTER_WF_HOT_FE
static void wf_structure_tile(WfEngine* eng)
{
    WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint8_t* const kinds = tile->kind;
    uint8_t* const bdepth = tile->brace_depth;
    uint8_t* const pdepth = tile->paren_depth;

    const __m512i v_lb = _mm512_set1_epi8(WF_TOK_LBRACE);
    const __m512i v_rb = _mm512_set1_epi8(WF_TOK_RBRACE);
    const __m512i v_lp = _mm512_set1_epi8(WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8(WF_TOK_RPAREN);
    const __m512i v_rbr = _mm512_set1_epi8(WF_TOK_RBRACKET);
    const __m512i v_semi = _mm512_set1_epi8(WF_TOK_SEMI);
    const __m512i v_amp = _mm512_set1_epi8(WF_TOK_AMP);
    const __m512i v_comma = _mm512_set1_epi8(WF_TOK_COMMA);
    const __m512i v_id = _mm512_set1_epi8(WF_TOK_IDENT);
    const __m512i v_one = _mm512_set1_epi8(1);
    const __m512i v_three = _mm512_set1_epi8(3);
    const __m512i v_ends4 = _mm512_setr_epi32(0x3f2f1f0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i v_cperm = _mm512_setr_epi32(
        0x00000000, 0x00000000, 0x00000000, 0x00000000,
        0x01010101, 0x01010101, 0x01010101, 0x01010101,
        0x02020202, 0x02020202, 0x02020202, 0x02020202,
        0x03030303, 0x03030303, 0x03030303, 0x03030303);

    uint8_t cb = eng->carry_brace;
    uint8_t cp = eng->carry_paren;
    uint64_t prev_val = 0u;
    uint64_t amp_any = 0u;

    const uint32_t full_end = count & ~63u;
    uint32_t i = 0u;
    for (; i < full_end; i += 64u)
    {
        const uint32_t w = i >> 6;
        const __m512i vk = _mm512_load_si512((const void*)(kinds + i));
        const __mmask64 mb_l = _mm512_cmpeq_epi8_mask(vk, v_lb);
        const __mmask64 mb_r = _mm512_cmpeq_epi8_mask(vk, v_rb);
        const __mmask64 mp_l = _mm512_cmpeq_epi8_mask(vk, v_lp);
        const __mmask64 mp_r = _mm512_cmpeq_epi8_mask(vk, v_rp);
        const __mmask64 m_semi = _mm512_cmpeq_epi8_mask(vk, v_semi);
        const __mmask64 m_amp = _mm512_cmpeq_epi8_mask(vk, v_amp);
        const __mmask64 m_comma = _mm512_cmpeq_epi8_mask(vk, v_comma);
        const uint64_t m_id = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_id);
        const uint64_t m_val = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(vk, v_one), v_three) |
                               (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_rbr);

        const uint8_t cb_cur = cb;
        const uint8_t cp_cur = cp;
        cb = (uint8_t)(cb_cur + (uint8_t)__builtin_popcountll((uint64_t)mb_l) - (uint8_t)__builtin_popcountll((uint64_t)mb_r));
        cp = (uint8_t)(cp_cur + (uint8_t)__builtin_popcountll((uint64_t)mp_l) - (uint8_t)__builtin_popcountll((uint64_t)mp_r));

        __m512i db = _mm512_mask_mov_epi8(_mm512_movm_epi8(mb_r), mb_l, v_one);
        __m512i dp = _mm512_mask_mov_epi8(_mm512_movm_epi8(mp_r), mp_l, v_one);

        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 1));
        dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 1));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 2));
        dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 2));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 4));
        dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 4));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 8));
        dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 8));

        __m128i eb_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, db));
        __m128i ep_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, dp));
        eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 1));
        ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 1));
        eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 2));
        ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 2));

        const __m128i bc4 = _mm_add_epi8(_mm_set1_epi8((char)cb_cur), _mm_bslli_si128(eb_v, 1));
        const __m128i pc4 = _mm_add_epi8(_mm_set1_epi8((char)cp_cur), _mm_bslli_si128(ep_v, 1));

        const __m512i b_carry = _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(bc4));
        const __m512i p_carry = _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(pc4));

        const __m512i fb = _mm512_add_epi8(db, b_carry);
        const __m512i fp = _mm512_add_epi8(dp, p_carry);
        _mm512_store_si512((void*)(bdepth + i), fb);
        _mm512_store_si512((void*)(pdepth + i), fp);

        const uint64_t m_b0 = (uint64_t)_mm512_testn_epi8_mask(fb, fb);
        const uint64_t m_p0 = (uint64_t)_mm512_testn_epi8_mask(fp, fp);
        const uint64_t m_p1 = (uint64_t)_mm512_cmpeq_epi8_mask(fp, v_one);
        const uint64_t m_rb0 = (uint64_t)mb_r & m_b0;
        tile->semi_mask[w] = (uint64_t)m_semi;
        tile->rbrace_b0_mask[w] = m_rb0;
        tile->top_end_mask[w] = m_rb0 | ((uint64_t)m_semi & m_b0 & m_p0);
        // Exact unary `&ident` / `&(ident)` mask: keeps casts like `(void*)&x`!
        const uint64_t amp_w = (uint64_t)m_amp & ~((m_val << 1) | prev_val) & (((m_id | (uint64_t)mp_l) >> 1) | (UINT64_C(1) << 63));
        tile->amp_mask[w] = amp_w;
        amp_any |= amp_w;
        tile->comma_mask[w] = (uint64_t)m_comma;
        tile->comma_p0_mask[w] = (uint64_t)m_comma & m_p0;
        tile->comma_p1_mask[w] = (uint64_t)m_comma & m_p1;
        tile->rparen_mask[w] = (uint64_t)mp_r;
        tile->rparen_p0_mask[w] = (uint64_t)mp_r & m_p0;
        prev_val = m_val >> 63;
    }
    eng->carry_brace = cb;
    eng->carry_paren = cp;
    if (i < count)
    {
        amp_any |= wf_structure_tail_cold(eng, i, count, cb, cp, prev_val);
    }
    const uint32_t w_end = (count + 63u) >> 6;
    tile->semi_mask[w_end] = ~UINT64_C(0);
    tile->rbrace_b0_mask[w_end] = ~UINT64_C(0);
    tile->top_end_mask[w_end] = ~UINT64_C(0);
    tile->amp_mask[w_end] = ~UINT64_C(0);
    tile->comma_mask[w_end] = ~UINT64_C(0);
    tile->comma_p0_mask[w_end] = ~UINT64_C(0);
    tile->comma_p1_mask[w_end] = ~UINT64_C(0);
    tile->rparen_mask[w_end] = ~UINT64_C(0);
    tile->rparen_p0_mask[w_end] = ~UINT64_C(0);
    tile->has_amp = (amp_any != 0u);
}

BUSTER_WF_PRESERVE_WARM
static uint32_t wf_next_bit_slow(const uint64_t* mask, uint32_t w, uint32_t end)
{
    const uint32_t end_w = (end + 63u) >> 6;
    while (true)
    {
        w += 1u;
        if (w >= end_w) return end;
        const uint64_t bits = mask[w];
        if (bits != 0u)
        {
            const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
            return idx < end ? idx : end;
        }
    }
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit(const uint64_t* mask, uint32_t from, uint32_t end)
{
    if (__builtin_expect(from >= end, 0)) return end;
    uint64_t bits;
    memcpy(&bits, ((const uint8_t*)mask) + (from >> 3), 8u);
    bits >>= (from & 7u);
    if (__builtin_expect(bits == 0u, 0))
    {
        return wf_next_bit_slow(mask, from >> 6, end);
    }
    const uint32_t idx = from + (uint32_t)__builtin_ctzll(bits);
    return idx < end ? idx : end;
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit_inbounds(const uint64_t* mask, uint32_t from, uint32_t end)
{
    uint64_t bits;
    memcpy(&bits, ((const uint8_t*)mask) + (from >> 3), 8u);
    bits >>= (from & 7u);
    if (__builtin_expect(bits == 0u, 0))
    {
        return wf_next_bit_slow(mask, from >> 6, end);
    }
    const uint32_t idx = from + (uint32_t)__builtin_ctzll(bits);
    return idx < end ? idx : end;
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit_long(const uint64_t* mask, uint32_t from, uint32_t end)
{
    if (__builtin_expect(from >= end, 0)) return end;
    uint32_t w = from >> 6;
    uint64_t bits = mask[w] & (~UINT64_C(0) << (from & 63u));
    while (bits == 0u)
    {
        w += 1u;
        bits = mask[w];
    }
    const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
    return idx < end ? idx : end;
}

BUSTER_WF_PRESERVE_WARM
static uint32_t wf_find_rparen_depth_slow(
    const uint64_t* rparen_mask, const uint8_t* pdepths, uint32_t w, uint32_t end, uint8_t pd)
{
    for (;;)
    {
        uint64_t bits = rparen_mask[w];
        while (bits != 0u)
        {
            const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
            if (idx >= end) return end;
            if (pdepths[idx] < pd) return idx;
            bits &= bits - 1u;
        }
        w += 1u;
    }
}

static inline __attribute__((always_inline)) uint32_t wf_find_rparen_depth(
    const uint64_t* rparen_mask, const uint8_t* pdepths, uint32_t from, uint32_t end, uint8_t pd)
{
    if (__builtin_expect(from >= end, 0)) return end;
    uint64_t bits;
    memcpy(&bits, ((const uint8_t*)rparen_mask) + (from >> 3), 8u);
    bits >>= (from & 7u);
    // A whole word of nested closes can be filtered in one comparison.
    const __m512i depth = _mm512_loadu_si512(pdepths + from);
    const uint64_t match = _mm512_mask_cmplt_epu8_mask(bits, depth, _mm512_set1_epi8((char)pd));
    if (__builtin_expect(match != 0u, 1))
    {
        const uint32_t idx = from + (uint32_t)__builtin_ctzll(match);
        return idx < end ? idx : end;
    }
    if (end - from <= 57u) return end;
    return wf_find_rparen_depth_slow(rparen_mask, pdepths, (from >> 6) + 1u, end, pd);
}

static inline __attribute__((always_inline)) uint32_t wf_find_rparen_p0(
    const WfTile* tile, uint32_t from, uint32_t end, uint8_t pd)
{
    if (__builtin_expect(pd == 1u, 1))
    {
        return wf_next_bit(tile->rparen_p0_mask, from, end);
    }
    return wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, from, end, pd);
}

static inline __attribute__((always_inline)) bool wf_can_start_type(const WfEngine* eng, uint8_t k, uint32_t data)
{
    return (k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_RESTRICT) ||
           (k >= WF_TOK_KW_BOOL && k <= WF_TOK_KW_REGISTER) ||
           (k >= WF_TOK_KW_ATTRIBUTE && k <= WF_TOK_KW_TYPEOF && k != WF_TOK_KW_ASM) ||
           (k == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[data]) == WF_SYM_TYPEDEF);
}

static inline __attribute__((always_inline)) void wf_member_l1_put(
    WfEngine* eng, uint32_t h, uint32_t fkey, WfVal pv, uint32_t fi)
{
    const uint32_t l1_idx = h >> (32u - BUSTER_WF_MEMB_L1_SHIFT);
    WfMemberCache* const l1 = eng->member_l1 + l1_idx;
    l1->full_key = fkey;
    l1->field_idx = fi;
    l1->packed_val = pv;
    eng->member_l1_dirty[l1_idx >> 6] |= UINT64_C(1) << (l1_idx & 63u);
}

static void wf_member_insert(WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t byte_off, uint32_t field_type)
{
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, field_type, (int32_t)byte_off);

    uint32_t fi = 0u;
    if (__builtin_expect(struct_id < BUSTER_WF_MAX_STRUCTS && eng->struct_field_count + 1u < eng->struct_field_cap, 1))
    {
        fi = ++eng->struct_field_count;
        eng->struct_fields[fi] = (WfStructField){
            .field_id = field_id,
            .byte_off = byte_off,
            .field_type = field_type,
            .next_field = 0u,
            .bf_meta = wf_ty_is_bitfield(field_type) ? (wf_ty_bf_off(field_type) | (wf_ty_bf_width(field_type) << 8)) : 0u,
        };
        WfStructInfo* const si = &eng->structs[struct_id];
        if (si->first_field == 0u)
        {
            si->first_field = fi;
            si->last_field = fi;
        }
        else
        {
            if (byte_off <= eng->struct_fields[si->last_field].byte_off) si->has_overlap = true;
            eng->struct_fields[si->last_field].next_field = fi;
            si->last_field = fi;
        }
    }
    else
    {
        wf_fail_cold(eng, "struct field table capacity exceeded");
    }

    wf_member_l1_put(eng, h, fkey, pv, fi);

    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);
    for (uint32_t p = 0u; p < BUSTER_WF_MEMB_SETS; p += 1u)
    {
        WfMemberSet* const set = eng->members + idx;
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            if (set->full_key[w] == 0u || set->full_key[w] == fkey)
            {
                if (w == 0u && set->full_key[0] == 0u)
                {
                    if (eng->memb_dirty_count < 2048u) eng->memb_dirty_sets[eng->memb_dirty_count++] = (uint16_t)idx;
                    else eng->memb_dirty_count = 2049u;
                }
                set->full_key[w] = fkey;
                set->byte_off[w] = byte_off;
                set->field_type[w] = field_type;
                set->field_idx[w] = fi;
                return;
            }
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_member_update_cold(WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t byte_off, uint32_t field_type)
{
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, field_type, (int32_t)byte_off);
    uint32_t fi = 0u;
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);
    for (uint32_t p = 0u; p < BUSTER_WF_MEMB_SETS; p += 1u)
    {
        WfMemberSet* const set = eng->members + idx;
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            if (set->full_key[w] == fkey)
            {
                set->byte_off[w] = byte_off;
                set->field_type[w] = field_type;
                fi = set->field_idx[w];
                wf_member_l1_put(eng, h, fkey, pv, fi);
                return;
            }
            if (set->full_key[w] == 0u)
            {
                wf_member_l1_put(eng, h, fkey, pv, 0u);
                return;
            }
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
    wf_member_l1_put(eng, h, fkey, pv, fi);
}

BUSTER_WF_PRESERVE_COLD static void wf_materialize_struct_cold(WfEngine* eng, uint32_t sid);
BUSTER_WF_PRESERVE_COLD static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id);

static inline __attribute__((always_inline)) void wf_ensure_struct_parsed(WfEngine* eng, uint32_t sid)
{
    if (__builtin_expect(sid != 0u && sid <= eng->struct_count && eng->structs[sid].has_lazy, 0))
    {
        wf_materialize_struct_cold(eng, sid);
    }
}

static inline __attribute__((always_inline)) bool wf_is_attr_tok(uint8_t k)
{
    return k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS || k == WF_TOK_KW_EXTENSION ||
           k == WF_TOK_KW_COMPLEX || k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL;
}

// Returns pre-baked WfVal (reg=0, flags=LVAL, type=field_type, disp=byte_off) in RAX -> caller does `mf | base_reg`!
BUSTER_WF_PRESERVE_WARM
static WfVal wf_member_lookup_l2(WfEngine* eng, uint32_t fkey)
{
    wf_ensure_struct_parsed(eng, fkey >> 19);
    const __m128i vfk = _mm_set1_epi32((int)fkey);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);

    for (uint32_t p = 0u; p < 128u; p += 1u)
    {
        const WfMemberSet* const set = eng->members + idx;
        const __m128i keys = _mm_load_si128((const __m128i*)set->full_key);
        const uint32_t eq = (uint32_t)_mm_cmpeq_epi32_mask(keys, vfk);
        if (__builtin_expect(eq != 0u, 1))
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, set->field_type[w], (int32_t)set->byte_off[w]);
            wf_member_l1_put(eng, h, fkey, pv, set->field_idx[w]);
            return pv;
        }
        if (_mm_cmpeq_epi32_mask(keys, _mm_setzero_si128()) != 0)
        {
            break;
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
    return wf_val_pack(0u, BUSTER_WF_VAL_LVAL, wf_ty_scalar(2u, false), 0);
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_member_lookup_l2_fi(WfEngine* eng, uint32_t fkey, uint32_t* out_fi)
{
    wf_ensure_struct_parsed(eng, fkey >> 19);
    const __m128i vfk = _mm_set1_epi32((int)fkey);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);

    for (uint32_t p = 0u; p < 128u; p += 1u)
    {
        const WfMemberSet* const set = eng->members + idx;
        const __m128i keys = _mm_load_si128((const __m128i*)set->full_key);
        const uint32_t eq = (uint32_t)_mm_cmpeq_epi32_mask(keys, vfk);
        if (__builtin_expect(eq != 0u, 1))
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, set->field_type[w], (int32_t)set->byte_off[w]);
            const uint32_t fi = set->field_idx[w];
            wf_member_l1_put(eng, h, fkey, pv, fi);
            *out_fi = fi;
            return pv;
        }
        if (_mm_cmpeq_epi32_mask(keys, _mm_setzero_si128()) != 0)
        {
            break;
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
    *out_fi = 0u;
    return wf_val_pack(0u, BUSTER_WF_VAL_LVAL, wf_ty_scalar(2u, false), 0);
}

static inline __attribute__((always_inline)) WfVal wf_member_lookup(WfEngine* eng, uint32_t struct_id, uint32_t field_id)
{
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const WfMemberCache* const c = eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> (32u - BUSTER_WF_MEMB_L1_SHIFT));
    if (__builtin_expect(c->full_key == fkey, 1))
    {
        return c->packed_val;
    }
    return wf_member_lookup_l2(eng, fkey);
}

static inline __attribute__((always_inline)) WfVal wf_member_lookup_fi(
    WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t* out_fi)
{
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const WfMemberCache* const c = eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> (32u - BUSTER_WF_MEMB_L1_SHIFT));
    if (__builtin_expect(c->full_key == fkey, 1))
    {
        *out_fi = c->field_idx;
        return c->packed_val;
    }
    return wf_member_lookup_l2_fi(eng, fkey, out_fi);
}

static inline uint32_t wf_val_arrow_struct_id(const WfEngine* eng, WfVal v)
{
    const uint32_t ty = wf_val_type(v);
    if (__builtin_expect((ty & BUSTER_WF_TY_ARRAY) != 0u, 0))
    {
        const uint32_t aid = wf_ty_arr_id(ty);
        if (aid != 0u && aid <= eng->arr_count)
        {
            const uint32_t et = eng->arr_info[aid].elem_type;
            return (et & BUSTER_WF_TY_STRUCT) != 0u ? ((et & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : 0u;
        }
    }
    return wf_val_struct_id(v);
}

static inline uint32_t wf_type_byte_size(WfEngine* eng, uint32_t t)
{
    if ((t & BUSTER_WF_TY_ARRAY) != 0u)
    {
        const uint32_t aid = wf_ty_arr_id(t);
        if (aid != 0u && aid <= eng->arr_count) return eng->arr_info[aid].total_bytes;
    }
    if ((t & BUSTER_WF_TY_PTR_MASK) != 0u) return 8u;
    if ((t & BUSTER_WF_TY_STRUCT) != 0u)
    {
        const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        wf_ensure_struct_parsed(eng, sid);
        return sid <= eng->struct_count ? eng->structs[sid].size : 8u;
    }
    if ((t & BUSTER_WF_TY_VOID) != 0u) return 1u;
    if (wf_ty_is_i128(t) || wf_ty_is_ldouble(t)) return 16u;
    return 1u << (t & 3u);
}

static inline uint32_t wf_type_align(WfEngine* eng, uint32_t t)
{
    if ((t & BUSTER_WF_TY_ARRAY) != 0u)
    {
        const uint32_t aid = wf_ty_arr_id(t);
        if (aid != 0u && aid <= eng->arr_count)
        {
            uint32_t et = eng->arr_info[aid].elem_type;
            uint32_t guard = 0u;
            while ((et & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(et) != 0u && guard++ < 8u)
            {
                et = eng->arr_info[wf_ty_arr_id(et)].elem_type;
            }
            t = et;
        }
    }
    if ((t & BUSTER_WF_TY_PTR_MASK) != 0u) return 8u;
    if ((t & BUSTER_WF_TY_STRUCT) != 0u)
    {
        const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        wf_ensure_struct_parsed(eng, sid);
        return sid <= eng->struct_count && eng->structs[sid].align != 0u ? eng->structs[sid].align : 1u;
    }
    if ((t & BUSTER_WF_TY_VOID) != 0u) return 1u;
    if (wf_ty_is_i128(t) || wf_ty_is_ldouble(t)) return 16u;
    return 1u << (t & 3u);
}

static inline uint32_t wf_type_pointee_size(WfEngine* eng, uint32_t t)
{
    const uint32_t aid = wf_ty_arr_id(t);
    if (aid != 0u && aid <= eng->arr_count)
    {
        return (t & BUSTER_WF_TY_ARRAY) != 0u ? eng->arr_info[aid].elem_stride : eng->arr_info[aid].total_bytes;
    }
    if (wf_ty_is_fnptr(t) && (t & 3u) < 3u) return 8u;
    const uint32_t depth = (t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
    if (depth > 1u) return 8u;
    if (depth == 1u)
    {
        if ((t & BUSTER_WF_TY_STRUCT) != 0u)
        {
            const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            wf_ensure_struct_parsed(eng, sid);
            return sid <= eng->struct_count ? eng->structs[sid].size : 8u;
        }
        if (wf_ty_is_ptr_i128(t) || wf_ty_is_ptr_ldouble(t)) return 16u;
        return 1u << ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
    }
    return 1u;
}

static bool wf_parse_type_flat(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type);
static bool wf_parse_type_flat_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type);
BUSTER_WF_PRESERVE_COLD static void wf_skip_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_align);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_parse_typeof_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* out_ex);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_make_array_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_count);
BUSTER_WF_PRESERVE_COLD static int64_t wf_eval_offsetof_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_infer_expr_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t* out_str_bytes);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_eval_sizeof_size_cold(WfEngine* eng, uint32_t p, uint32_t end, bool is_align, uint32_t* out_next);
BUSTER_WF_PRESERVE_COLD static void wf_emit_bitfield_load_cold(WfEngine* eng, WfVal v, uint8_t dst_reg);

// Iterative constant integer expression evaluator (enums, case labels, array sizes, global initializers).
BUSTER_WF_COLD
static int64_t wf_eval_const_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    int64_t vstack[32];
    uint32_t ostack[32];
    uint32_t vsp = 0u;
    uint32_t osp = 0u;
    uint32_t depth = 0u;
    int64_t vtop = 0;

    for (;;)
    {
        bool got_atom = false;
        while (p < limit)
        {
            const uint8_t k = kinds[p];
            if (k == WF_TOK_KW_EXTENSION) { p += 1u; continue; }
            if (k == WF_TOK_INT || k == WF_TOK_CHAR)
            {
                vtop = (int64_t)(int32_t)datas[p++];
                got_atom = true;
                break;
            }
            if (k == WF_TOK_INT64)
            {
                const uint32_t iid = datas[p++];
                vtop = iid < eng->i64_count ? (int64_t)eng->i64_pool[iid] : 0;
                got_atom = true;
                break;
            }
            if (k == WF_TOK_FLOAT)
            {
                const uint32_t fid = datas[p++];
                if (fid < eng->f64_count)
                {
                    if (eng->f64_is_f32[fid])
                    {
                        float fv = 0.0f;
                        const uint32_t fb = (uint32_t)eng->f64_pool[fid];
                        memcpy(&fv, &fb, 4u);
                        vtop = (int64_t)fv;
                    }
                    else
                    {
                        double dv = 0.0;
                        memcpy(&dv, &eng->f64_pool[fid], 8u);
                        vtop = (int64_t)dv;
                    }
                }
                else vtop = 0;
                got_atom = true;
                break;
            }
            if (k == WF_TOK_IDENT)
            {
                const WfBind b = eng->binds[datas[p++]];
                vtop = wf_val_is_imm(b) ? (int64_t)wf_val_disp(b) : 0;
                got_atom = true;
                break;
            }
            if (k == WF_TOK_KW_BUILTIN_OFFSETOF)
            {
                vtop = wf_eval_offsetof_cold(eng, p, limit, &p);
                got_atom = true;
                break;
            }
            if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
            {
                vtop = (int64_t)wf_eval_sizeof_size_cold(eng, p, limit, k == WF_TOK_KW_ALIGNOF, &p);
                got_atom = true;
                break;
            }
            if (k == WF_TOK_LPAREN)
            {
                uint32_t tp = p + 1u;
                uint32_t cty = 0u;
                if (tp < limit && wf_can_start_type(eng, kinds[tp], datas[tp]) &&
                    wf_parse_type_flat(eng, &tp, limit, &cty) && tp < limit && kinds[tp] == WF_TOK_RPAREN)
                {
                    p = tp + 1u;
                    continue;
                }
                depth += 1u;
                p += 1u;
                continue;
            }
            if (k == WF_TOK_PLUS || k == WF_TOK_MINUS || k == WF_TOK_BITNOT || k == WF_TOK_LNOT)
            {
                if (osp < 32u) ostack[osp++] = (depth << 20) | 0xd0100u | (uint32_t)k;
                p += 1u;
                continue;
            }
            break;
        }
        if (!got_atom) break;

        while (p < limit && kinds[p] == WF_TOK_RPAREN && depth > 0u)
        {
            depth -= 1u;
            p += 1u;
        }

        uint32_t push_op = 0u;
        bool is_tern_colon = false;
        if (p < limit)
        {
            const uint8_t nk = kinds[p];
            if (nk >= WF_TOK_LOR && nk <= WF_TOK_PERCENT)
            {
                push_op = (depth << 20) | wf_op_lut32[nk];
                p += 1u;
            }
            else if (nk == WF_TOK_QUESTION)
            {
                push_op = (depth << 20) | (3u << 16) | UINT32_C(0x8000) | ((uint32_t)WF_TOK_QUESTION << 9);
                p += 1u;
            }
            else if (nk == WF_TOK_COLON)
            {
                // Only treat ':' as ternary if a matching '?' is open at this paren depth (never swallow case/bitfield ':').
                const uint32_t q_entry = (depth << 20) | (3u << 16) | ((uint32_t)WF_TOK_QUESTION << 9);
                for (int si = (int)osp - 1; si >= 0; si -= 1)
                {
                    if ((ostack[si] >> 20) < depth) break;
                    if (ostack[si] == q_entry)
                    {
                        is_tern_colon = true;
                        push_op = (depth << 20) | (3u << 16) | ((uint32_t)WF_TOK_COLON << 9);
                        p += 1u;
                        break;
                    }
                }
            }
        }

        const uint32_t thresh = is_tern_colon
                                    ? ((depth << 20) | (3u << 16) | ((uint32_t)WF_TOK_QUESTION << 9))
                                    : (push_op & UINT32_C(0xffff8000));
        while (osp > 0u && (is_tern_colon ? (ostack[osp - 1u] != thresh && (ostack[osp - 1u] >> 20) >= depth) : (ostack[osp - 1u] > thresh)))
        {
            const uint32_t op = ostack[--osp];
            if ((op & 0x100u) != 0u)
            {
                const uint8_t uk = (uint8_t)(op & 0xffu);
                if (uk == WF_TOK_MINUS) vtop = (int64_t)(UINT64_C(0) - (uint64_t)vtop);
                else if (uk == WF_TOK_BITNOT) vtop = ~vtop;
                else if (uk == WF_TOK_LNOT) vtop = (vtop == 0) ? 1 : 0;
            }
            else if (((op >> 9) & 0x3fu) == WF_TOK_COLON)
            {
                if (vsp >= 2u)
                {
                    const int64_t tval = vstack[--vsp];
                    const int64_t cval = vstack[--vsp];
                    vtop = cval != 0 ? tval : vtop;
                }
            }
            else if (vsp > 0u)
            {
                const int64_t lv = vstack[--vsp];
                const uint8_t bk = (uint8_t)((op >> 9) & 0x3fu);
                if (bk == WF_TOK_PLUS) vtop = (int64_t)((uint64_t)lv + (uint64_t)vtop);
                else if (bk == WF_TOK_MINUS) vtop = (int64_t)((uint64_t)lv - (uint64_t)vtop);
                else if (bk == WF_TOK_STAR) vtop = (int64_t)((uint64_t)lv * (uint64_t)vtop);
                else if (bk == WF_TOK_SLASH) vtop = (vtop != 0 && !(lv == INT64_MIN && vtop == -1)) ? (lv / vtop) : 0;
                else if (bk == WF_TOK_PERCENT) vtop = (vtop != 0 && !(lv == INT64_MIN && vtop == -1)) ? (lv % vtop) : 0;
                else if (bk == WF_TOK_SHL) vtop = (int64_t)((uint64_t)lv << ((uint32_t)vtop & 63u));
                else if (bk == WF_TOK_SHR) vtop = lv >> ((uint32_t)vtop & 63u);
                else if (bk == WF_TOK_AMP) vtop = lv & vtop;
                else if (bk == WF_TOK_BITOR) vtop = lv | vtop;
                else if (bk == WF_TOK_BITXOR) vtop = lv ^ vtop;
                else if (bk == WF_TOK_EQ) vtop = (lv == vtop) ? 1 : 0;
                else if (bk == WF_TOK_NE) vtop = (lv != vtop) ? 1 : 0;
                else if (bk == WF_TOK_LT) vtop = (lv < vtop) ? 1 : 0;
                else if (bk == WF_TOK_LE) vtop = (lv <= vtop) ? 1 : 0;
                else if (bk == WF_TOK_GT) vtop = (lv > vtop) ? 1 : 0;
                else if (bk == WF_TOK_GE) vtop = (lv >= vtop) ? 1 : 0;
                else if (bk == WF_TOK_LAND) vtop = (lv != 0 && vtop != 0) ? 1 : 0;
                else if (bk == WF_TOK_LOR) vtop = (lv != 0 || vtop != 0) ? 1 : 0;
            }
        }
        if (push_op == 0u) break;
        if (is_tern_colon)
        {
            if (vsp < 32u) vstack[vsp++] = vtop;
            if (osp > 0u) ostack[osp - 1u] = push_op;
            continue;
        }
        if (vsp < 32u) vstack[vsp++] = vtop;
        if (osp < 32u) ostack[osp++] = push_op & ~UINT32_C(0x8000);
    }

    if (out_next != NULL) *out_next = p;
    return vtop;
}

BUSTER_WF_COLD
static bool wf_parse_enum_body_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;
    uint32_t tag_id = 0u;
    if (p < limit && kinds[p] == WF_TOK_IDENT) tag_id = datas[p++];
    bool is_unsigned = (tag_id != 0u && (eng->tag_struct_id[tag_id] & UINT32_C(0x80000000)) != 0u);
    if (p < limit && kinds[p] == WF_TOK_LBRACE)
    {
        p += 1u;
        int64_t next_val = 0;
        bool has_neg = false;
        while (p < limit && kinds[p] != WF_TOK_RBRACE)
        {
            const uint32_t old_p = p;
            if (kinds[p] == WF_TOK_IDENT)
            {
                const uint32_t eid = datas[p++];
                if (p < limit && kinds[p] == WF_TOK_ASSIGN)
                {
                    p += 1u;
                    next_val = wf_eval_const_expr_cold(eng, p, limit, &p);
                }
                if (next_val < 0) has_neg = true;
                wf_set_bind(eng, eid, wf_val_pack(0u, BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)next_val));
                next_val += 1;
            }
            if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
            if (p == old_p) p += 1u;
        }
        if (p < limit && kinds[p] == WF_TOK_RBRACE) p += 1u;
        is_unsigned = !has_neg;
        if (tag_id != 0u)
        {
            wf_set_tag_struct_id(eng, tag_id, has_neg ? UINT32_C(0x40000000) : UINT32_C(0x80000000));
        }
    }
    *pos_io = p;
    return is_unsigned;
}

static void wf_flatten_anon_members_cold(WfEngine* eng, uint32_t parent_sid, uint32_t child_sid, uint32_t base_off)
{
    wf_ensure_struct_parsed(eng, child_sid);
    uint32_t fi = child_sid <= eng->struct_count ? eng->structs[child_sid].first_field : 0u;
    while (fi != 0u)
    {
        const WfStructField f = eng->struct_fields[fi];
        wf_member_insert(eng, parent_sid, f.field_id, base_off + f.byte_off, f.field_type);
        fi = f.next_field;
    }
}

static inline void wf_apply_pragma_pack(WfEngine* eng, uint32_t code)
{
    const uint32_t op = code >> 16;
    const uint32_t val = code & 0xffffu;
    if (op == 1u)
    {
        if (__builtin_expect(eng->pragma_pack_sp < 16u, 1)) eng->pragma_pack_stk[eng->pragma_pack_sp++] = eng->pragma_pack;
        else wf_fail_cold(eng, "pragma pack stack overflow");
        if (val != 0xffffu) eng->pragma_pack = (uint8_t)val;
    }
    else if (op == 2u)
    {
        if (eng->pragma_pack_sp > 0u) eng->pragma_pack = eng->pragma_pack_stk[--eng->pragma_pack_sp];
        else eng->pragma_pack = 0u;
        if (val != 0xffffu && val != 0u) eng->pragma_pack = (uint8_t)val;
    }
    else
    {
        eng->pragma_pack = (uint8_t)val;
    }
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_lazy_prepare_tile_slice_cold(WfEngine* eng, uint32_t tok_off, uint32_t tok_len)
{
    WfTile* const lt = eng->lazy_tile;
    const uint32_t base = (eng->lazy_tile_used + 63u) & ~63u;
    if (__builtin_expect(base + tok_len + 64u > BUSTER_WF_TILE_MAX, 0))
    {
        wf_fail_cold(eng, "lazy tile slice overflow");
        return base;
    }
    eng->lazy_tile_used = base + tok_len + 64u;
    uint8_t* const dk = lt->kind + base;
    uint32_t* const dd = lt->data + base;
    if (tok_len > 0u)
    {
        memcpy(dk, eng->lazy_tok_k + tok_off, tok_len);
        memcpy(dd, eng->lazy_tok_d + tok_off, (size_t)tok_len * sizeof(uint32_t));
    }
    memset(dk + tok_len, 0, 64u);
    const uint32_t w0 = base >> 6;
    const uint32_t w1 = (base + tok_len + 63u) >> 6;
    const __m512i v_lp = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i v_rp = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    const __m512i v_lb = _mm512_set1_epi8((char)WF_TOK_LBRACE);
    const __m512i v_rb = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i v_semi = _mm512_set1_epi8((char)WF_TOK_SEMI);
    const __m512i v_comma = _mm512_set1_epi8((char)WF_TOK_COMMA);
    const __m512i v_zero = _mm512_setzero_si512();
    uint8_t cp = 0u;
    uint8_t cb = 0u;
    for (uint32_t w = w0; w < w1; w += 1u)
    {
        const uint32_t i0 = w << 6;
        const __m512i vk = _mm512_load_si512((const void*)(lt->kind + i0));
        const __mmask64 mp_l = _mm512_cmpeq_epi8_mask(vk, v_lp);
        const __mmask64 mp_r = _mm512_cmpeq_epi8_mask(vk, v_rp);
        const __mmask64 mb_l = _mm512_cmpeq_epi8_mask(vk, v_lb);
        const __mmask64 mb_r = _mm512_cmpeq_epi8_mask(vk, v_rb);
        const __mmask64 m_semi = _mm512_cmpeq_epi8_mask(vk, v_semi);
        const __mmask64 m_comma = _mm512_cmpeq_epi8_mask(vk, v_comma);
        lt->semi_mask[w] = (uint64_t)m_semi;
        lt->comma_mask[w] = (uint64_t)m_comma;
        lt->rparen_mask[w] = (uint64_t)mp_r;
        if (__builtin_expect(((uint64_t)(mp_l | mp_r | mb_l | mb_r) | cp | cb) == 0u, 1))
        {
            _mm512_store_si512((void*)(lt->paren_depth + i0), v_zero);
            _mm512_store_si512((void*)(lt->brace_depth + i0), v_zero);
            lt->rbrace_b0_mask[w] = 0u;
            lt->comma_p0_mask[w] = (uint64_t)m_comma;
            lt->comma_p1_mask[w] = 0u;
            lt->rparen_p0_mask[w] = 0u;
        }
        else
        {
            const __m512i v_one = _mm512_set1_epi8(1);
            const __m512i v_ends4 = _mm512_setr_epi32(0x3f2f1f0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            const __m512i v_cperm = _mm512_setr_epi32(
                0x00000000, 0x00000000, 0x00000000, 0x00000000,
                0x01010101, 0x01010101, 0x01010101, 0x01010101,
                0x02020202, 0x02020202, 0x02020202, 0x02020202,
                0x03030303, 0x03030303, 0x03030303, 0x03030303);
            const uint8_t cb_cur = cb;
            const uint8_t cp_cur = cp;
            cb = (uint8_t)(cb_cur + (uint8_t)__builtin_popcountll((uint64_t)mb_l) - (uint8_t)__builtin_popcountll((uint64_t)mb_r));
            cp = (uint8_t)(cp_cur + (uint8_t)__builtin_popcountll((uint64_t)mp_l) - (uint8_t)__builtin_popcountll((uint64_t)mp_r));
            __m512i db = _mm512_mask_mov_epi8(_mm512_movm_epi8(mb_r), mb_l, v_one);
            __m512i dp = _mm512_mask_mov_epi8(_mm512_movm_epi8(mp_r), mp_l, v_one);
            db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 1));
            dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 1));
            db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 2));
            dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 2));
            db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 4));
            dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 4));
            db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 8));
            dp = _mm512_add_epi8(dp, _mm512_bslli_epi128(dp, 8));
            __m128i eb_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, db));
            __m128i ep_v = _mm512_castsi512_si128(_mm512_permutexvar_epi8(v_ends4, dp));
            eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 1));
            ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 1));
            eb_v = _mm_add_epi8(eb_v, _mm_bslli_si128(eb_v, 2));
            ep_v = _mm_add_epi8(ep_v, _mm_bslli_si128(ep_v, 2));
            const __m128i bc4 = _mm_add_epi8(_mm_set1_epi8((char)cb_cur), _mm_bslli_si128(eb_v, 1));
            const __m128i pc4 = _mm_add_epi8(_mm_set1_epi8((char)cp_cur), _mm_bslli_si128(ep_v, 1));
            const __m512i fb = _mm512_add_epi8(db, _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(bc4)));
            const __m512i fp = _mm512_add_epi8(dp, _mm512_permutexvar_epi8(v_cperm, _mm512_zextsi128_si512(pc4)));
            _mm512_store_si512((void*)(lt->brace_depth + i0), fb);
            _mm512_store_si512((void*)(lt->paren_depth + i0), fp);
            const uint64_t mp0 = (uint64_t)_mm512_testn_epi8_mask(fp, fp);
            const uint64_t mp1 = (uint64_t)_mm512_cmpeq_epi8_mask(fp, v_one);
            lt->rbrace_b0_mask[w] = (uint64_t)mb_r & (uint64_t)_mm512_testn_epi8_mask(fb, fb);
            lt->comma_p0_mask[w] = (uint64_t)m_comma & mp0;
            lt->comma_p1_mask[w] = (uint64_t)m_comma & mp1;
            lt->rparen_p0_mask[w] = (uint64_t)mp_r & mp0;
        }
    }
    lt->rparen_mask[w1] = ~UINT64_C(0);
    lt->rparen_p0_mask[w1] = ~UINT64_C(0);
    lt->semi_mask[w1] = ~UINT64_C(0);
    lt->comma_mask[w1] = ~UINT64_C(0);
    lt->comma_p0_mask[w1] = ~UINT64_C(0);
    lt->comma_p1_mask[w1] = ~UINT64_C(0);
    lt->rbrace_b0_mask[w1] = ~UINT64_C(0);
    return base;
}

BUSTER_WF_COLD
static void wf_parse_struct_body_cold(
    WfEngine* eng, uint32_t sid, uint32_t* pos_io, uint32_t limit,
    bool top_is_union, bool top_packed, uint32_t attr_align, uint32_t init_post_align)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    typedef struct WfStructFrame WfStructFrame;
    struct WfStructFrame
    {
        uint32_t sid;
        uint32_t bit_off;
        uint32_t max_align;
        bool is_union;
        bool is_packed;
    };
    WfStructFrame stk[16];
    uint32_t sp = 0u;

    stk[sp++] = (WfStructFrame){
        .sid = sid,
        .bit_off = 0u,
        .max_align = attr_align > 1u ? attr_align : 1u,
        .is_union = top_is_union,
        .is_packed = top_packed,
    };

    while (sp > 0u && p < limit)
    {
        WfStructFrame* const fr = &stk[sp - 1u];
        if (__builtin_expect(wf_is_attr_tok(kinds[p]), 0))
        {
            wf_skip_attr_cold(eng, &p, limit, &fr->max_align);
            if (p >= limit) break;
        }
        if (kinds[p] == WF_TOK_PRAGMA_PACK)
        {
            wf_apply_pragma_pack(eng, datas[p++]);
            continue;
        }
        if (kinds[p] == WF_TOK_RBRACE)
        {
            p += 1u;
            uint32_t post_align = (sp == 1u) ? init_post_align : 0u;
            eng->decl_is_packed = false;
            if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0))
            {
                wf_skip_attr_cold(eng, &p, limit, &post_align);
            }
            if (eng->decl_is_packed)
            {
                if (!fr->is_packed && !fr->is_union)
                {
                    uint32_t cur_bit = 0u;
                    uint32_t prev_orig = UINT32_MAX;
                    uint32_t prev_new = 0u;
                    for (uint32_t fi = eng->structs[fr->sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                    {
                        WfStructField* const sf = &eng->struct_fields[fi];
                        if (wf_ty_is_bitfield(sf->field_type))
                        {
                            const uint32_t bo = cur_bit >> 3;
                            const uint32_t bp = cur_bit & 7u;
                            const uint32_t bw = wf_ty_bf_width(sf->field_type);
                            const uint32_t bty = wf_ty_make_bitfield(sf->field_type, bp, bw);
                            sf->byte_off = bo;
                            sf->field_type = bty;
                            sf->bf_meta = bp | (bw << 8);
                            wf_member_update_cold(eng, fr->sid, sf->field_id, bo, bty);
                            cur_bit += bw;
                            prev_orig = UINT32_MAX;
                        }
                        else
                        {
                            const uint32_t orig_off = sf->byte_off;
                            const uint32_t fsz = wf_type_byte_size(eng, sf->field_type);
                            const uint32_t new_off = (orig_off == prev_orig) ? prev_new : ((cur_bit + 7u) >> 3);
                            prev_orig = orig_off;
                            prev_new = new_off;
                            sf->byte_off = new_off;
                            wf_member_update_cold(eng, fr->sid, sf->field_id, new_off, sf->field_type);
                            const uint32_t end_b = (new_off + fsz) * 8u;
                            if (end_b > cur_bit) cur_bit = end_b;
                        }
                    }
                    fr->bit_off = cur_bit;
                }
                fr->max_align = post_align > 1u ? post_align : 1u;
            }
            if (eng->pragma_pack != 0u && eng->pragma_pack < fr->max_align) fr->max_align = eng->pragma_pack;
            if (post_align > fr->max_align) fr->max_align = post_align;
            const uint32_t byte_end = (fr->bit_off + 7u) >> 3;
            const uint32_t total = (byte_end + fr->max_align - 1u) & ~(fr->max_align - 1u);
            eng->structs[fr->sid].size = total;
            eng->structs[fr->sid].align = fr->max_align;
            uint8_t cbits = 1u;
            if (__builtin_expect(total == 16u && eng->structs[fr->sid].first_field != 0u, 0))
            {
                const uint32_t fty = eng->struct_fields[eng->structs[fr->sid].first_field].field_type;
                if (wf_ty_is_ldouble(fty))
                {
                    cbits = 3u;
                }
                else if ((fty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT)
                {
                    const uint32_t sid2 = (fty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    if (sid2 != 0u && sid2 <= eng->struct_count)
                    {
                        wf_ensure_struct_parsed(eng, sid2);
                        if (eng->structs[sid2].first_field != 0u &&
                            wf_ty_is_ldouble(eng->struct_fields[eng->structs[sid2].first_field].field_type))
                        {
                            cbits = 3u;
                        }
                    }
                }
            }
            eng->structs[fr->sid].complete = cbits;
            const uint32_t finished_sid = fr->sid;
            sp -= 1u;
            if (sp == 0u) break;

            // Attach finished nested struct/union as a field (named or anonymous!) in parent frame!
            WfStructFrame* const par = &stk[sp - 1u];
            const uint32_t nested_ty = BUSTER_WF_TY_STRUCT | ((finished_sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            if (p < limit && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
                uint32_t falign = eng->structs[finished_sid].align;
                if (eng->pragma_pack != 0u && eng->pragma_pack < falign) falign = eng->pragma_pack;
                if (falign > par->max_align) par->max_align = falign;
                const uint32_t par_bytes = (par->bit_off + 7u) >> 3;
                const uint32_t foff = par->is_union ? 0u : ((par_bytes + falign - 1u) & ~(falign - 1u));
                wf_flatten_anon_members_cold(eng, par->sid, finished_sid, foff);
                const uint32_t fsz = eng->structs[finished_sid].size;
                const uint32_t end_bits = (par->is_union ? fsz : (foff + fsz)) * 8u;
                if (!par->is_union || end_bits > par->bit_off) par->bit_off = end_bits;
            }
            else
            {
                while (p < limit && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_RBRACE)
                {
                    const uint32_t old_d = p;
                    uint32_t dty = nested_ty;
                    while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
                    {
                        if (kinds[p] == WF_TOK_STAR) dty = wf_ty_ptr(dty, 0u);
                        p += 1u;
                    }
                    if (p < limit && kinds[p] == WF_TOK_IDENT)
                    {
                        const uint32_t fid = datas[p++];
                        uint32_t dims[8];
                        uint32_t ndims = 0u;
                        while (p < limit && kinds[p] == WF_TOK_LBRACKET)
                        {
                            p += 1u;
                            uint32_t dval = 0u;
                            if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                            {
                                const int64_t dim = wf_eval_const_expr_cold(eng, p, limit, &p);
                                if (dim > 0) dval = (uint32_t)dim;
                            }
                            if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                            if (ndims < 8u) dims[ndims++] = dval;
                        }
                        uint32_t stored_ty = dty;
                        for (int di = (int)ndims - 1; di >= 0; di -= 1)
                        {
                            stored_ty = wf_make_array_type_cold(eng, stored_ty, dims[di]);
                        }
                        uint32_t falign = wf_type_align(eng, stored_ty);
                        if (eng->pragma_pack != 0u && eng->pragma_pack < falign) falign = eng->pragma_pack;
                        if (falign > par->max_align) par->max_align = falign;
                        const uint32_t par_bytes = (par->bit_off + 7u) >> 3;
                        const uint32_t foff = par->is_union ? 0u : ((par_bytes + falign - 1u) & ~(falign - 1u));
                        wf_member_insert(eng, par->sid, fid, foff, stored_ty);
                        const uint32_t total_f = wf_type_byte_size(eng, stored_ty);
                        const uint32_t end_bits = (par->is_union ? total_f : (foff + total_f)) * 8u;
                        if (!par->is_union || end_bits > par->bit_off) par->bit_off = end_bits;
                    }
                    if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0)) wf_skip_attr_cold(eng, &p, limit, NULL);
                    if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                    if (p == old_d) p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_SEMI) p += 1u;
            }
            continue;
        }

        if (kinds[p] == WF_TOK_SEMI) { p += 1u; continue; }

        // Check for nested inline `struct [tag] { ... }` or `union [tag] { ... }`!
        uint32_t scan = p;
        while (scan < limit && (kinds[scan] == WF_TOK_KW_CONST || kinds[scan] == WF_TOK_KW_VOLATILE || kinds[scan] == WF_TOK_KW_EXTENSION)) scan += 1u;
        if (scan < limit && (kinds[scan] == WF_TOK_KW_STRUCT || kinds[scan] == WF_TOK_KW_UNION))
        {
            const bool nested_union = (kinds[scan] == WF_TOK_KW_UNION);
            uint32_t after_kw = scan + 1u;
            uint32_t nsid = 0u;
            uint32_t tag_tok = UINT32_MAX;
            if (after_kw < limit && kinds[after_kw] == WF_TOK_IDENT)
            {
                tag_tok = datas[after_kw++];
            }
            if (after_kw < limit && kinds[after_kw] == WF_TOK_LBRACE)
            {
                if (__builtin_expect(sp >= 16u, 0))
                {
                    wf_fail_cold(eng, "struct nesting depth exceeded");
                    break;
                }
                if (tag_tok != UINT32_MAX)
                {
                    nsid = eng->tag_struct_id[tag_tok];
                    if (nsid == 0u)
                    {
                        if (__builtin_expect(eng->struct_count + 1u < BUSTER_WF_MAX_STRUCTS, 1))
                        {
                            nsid = ++eng->struct_count;
                            wf_set_tag_struct_id(eng, tag_tok, nsid);
                            eng->structs[nsid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
                        }
                        else
                        {
                            wf_fail_cold(eng, "struct table capacity exceeded");
                        }
                    }
                }
                else if (__builtin_expect(eng->struct_count + 1u < BUSTER_WF_MAX_STRUCTS, 1))
                {
                    nsid = ++eng->struct_count;
                    eng->structs[nsid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
                }
                else
                {
                    wf_fail_cold(eng, "struct table capacity exceeded");
                }
                p = after_kw + 1u;
                stk[sp++] = (WfStructFrame){ .sid = nsid, .bit_off = 0u, .max_align = 1u, .is_union = nested_union };
                continue;
            }
        }

        const uint32_t old_p = p;
        uint32_t ftype = 0u;
        if (!wf_parse_type_flat_spec(eng, &p, limit, &ftype))
        {
            p = old_p + 1u;
            continue;
        }
        while (p < limit && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_RBRACE)
        {
            const uint32_t old_d = p;
            uint32_t dty = ftype;
            while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
            {
                if (kinds[p] == WF_TOK_STAR) dty = wf_ty_ptr(dty, 0u);
                p += 1u;
            }
            bool is_fp = false;
            bool is_ptr_arr = false;
            uint32_t fid = 0u;
            if (p + 2u < limit && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_STAR)
            {
                const uint8_t outer_pd = eng->tile->paren_depth[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                     kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_IDENT) fid = datas[p++];
                uint32_t inner_dims[8];
                uint32_t inner_nd = 0u;
                while (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t d = 0u;
                    if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, p, limit, &p);
                        if (dv > 0) d = (uint32_t)dv;
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    if (inner_nd < 8u) inner_dims[inner_nd++] = d;
                }
                p = wf_find_rparen_depth(eng->tile->rparen_mask, eng->tile->paren_depth, p, limit, outer_pd);
                if (p < limit && kinds[p] == WF_TOK_RPAREN) p += 1u;
                if (p < limit && kinds[p] == WF_TOK_LPAREN)
                {
                    is_fp = true;
                    while (p < limit && kinds[p] == WF_TOK_LPAREN)
                    {
                        const uint8_t pd2 = eng->tile->paren_depth[p];
                        p = wf_find_rparen_depth(eng->tile->rparen_mask, eng->tile->paren_depth, p + 1u, limit, pd2);
                        if (p < limit && kinds[p] == WF_TOK_RPAREN) p += 1u;
                    }
                    dty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(dty)) : wf_ty_fnptr(dty);
                    for (uint32_t es = 0u; es < extra_stars; es += 1u) dty = wf_ty_ptr(dty, 0u);
                    for (int di = (int)inner_nd - 1; di >= 0; di -= 1) dty = wf_make_array_type_cold(eng, dty, inner_dims[di]);
                }
                else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    is_ptr_arr = true;
                }
                else
                {
                    is_fp = true;
                    dty = wf_ty_ptr(dty, 0u);
                    for (int di = (int)inner_nd - 1; di >= 0; di -= 1) dty = wf_make_array_type_cold(eng, dty, inner_dims[di]);
                }
            }
            else if (p < limit && kinds[p] == WF_TOK_IDENT)
            {
                fid = datas[p++];
            }

            if (p < limit && kinds[p] == WF_TOK_COLON)
            {
                // SysV x86-64 ABI bitfield packing!
                p += 1u;
                const int64_t bw_s = wf_eval_const_expr_cold(eng, p, limit, &p);
                const uint32_t bw = bw_s > 0 ? (uint32_t)bw_s : 0u;
                const uint32_t usz = wf_type_byte_size(eng, dty);
                const uint32_t ubits = (usz > 0u ? usz : 4u) * 8u;
                uint32_t falign = fr->is_packed ? 1u : wf_type_align(eng, dty);
                if (eng->pragma_pack != 0u && eng->pragma_pack < falign) falign = eng->pragma_pack;
                if (bw == 0u)
                {
                    if (!fr->is_union && fr->bit_off > 0u)
                    {
                        fr->bit_off = ((fr->bit_off + ubits - 1u) / ubits) * ubits;
                    }
                }
                else
                {
                    if (fid != 0u && falign > fr->max_align) fr->max_align = falign;
                    uint32_t foff = 0u;
                    uint32_t bpos = 0u;
                    if (fr->is_union)
                    {
                        if (ubits > fr->bit_off) fr->bit_off = ubits;
                    }
                    else if (fr->is_packed || eng->pragma_pack == 1u)
                    {
                        foff = fr->bit_off >> 3;
                        bpos = fr->bit_off & 7u;
                        fr->bit_off += bw;
                    }
                    else
                    {
                        if ((fr->bit_off / ubits) != ((fr->bit_off + bw - 1u) / ubits))
                        {
                            fr->bit_off = ((fr->bit_off + ubits - 1u) / ubits) * ubits;
                        }
                        foff = (fr->bit_off / ubits) * usz;
                        bpos = fr->bit_off - foff * 8u;
                        fr->bit_off += bw;
                    }
                    if (fid != 0u)
                    {
                        wf_member_insert(eng, fr->sid, fid, foff, wf_ty_make_bitfield(dty, bpos, bw));
                    }
                }
            }
            else if (fid != 0u || is_fp || is_ptr_arr)
            {
                uint32_t dims[8];
                uint32_t ndims = 0u;
                while (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t dval = 0u;
                    if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                    {
                        const int64_t dim = wf_eval_const_expr_cold(eng, p, limit, &p);
                        if (dim > 0) dval = (uint32_t)dim;
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    if (ndims < 8u) dims[ndims++] = dval;
                }
                uint32_t stored_ty = dty;
                for (int di = (int)ndims - 1; di >= 0; di -= 1)
                {
                    stored_ty = wf_make_array_type_cold(eng, stored_ty, dims[di]);
                }
                if (is_ptr_arr)
                {
                    stored_ty = (stored_ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                }
                uint32_t falign = fr->is_packed ? 1u : wf_type_align(eng, stored_ty);
                if (eng->pragma_pack != 0u && eng->pragma_pack < falign) falign = eng->pragma_pack;
                uint32_t attr_fa = 0u;
                eng->decl_is_packed = false;
                if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0)) wf_skip_attr_cold(eng, &p, limit, &attr_fa);
                if (eng->decl_is_packed) falign = 1u;
                if (attr_fa > falign) falign = attr_fa;
                if (falign > fr->max_align) fr->max_align = falign;
                const uint32_t cur_bytes = (fr->bit_off + 7u) >> 3;
                const uint32_t foff = fr->is_union ? 0u : ((cur_bytes + falign - 1u) & ~(falign - 1u));
                if (fid != 0u) wf_member_insert(eng, fr->sid, fid, foff, stored_ty);
                const uint32_t total_f = wf_type_byte_size(eng, stored_ty);
                const uint32_t end_bits = (fr->is_union ? total_f : (foff + total_f)) * 8u;
                if (!fr->is_union || end_bits > fr->bit_off) fr->bit_off = end_bits;
            }
            if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0)) wf_skip_attr_cold(eng, &p, limit, NULL);
            if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
            if (p == old_d) p += 1u;
        }
        if (p < limit && kinds[p] == WF_TOK_SEMI) p += 1u;
    }

    *pos_io = p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_materialize_struct_cold(WfEngine* eng, uint32_t sid)
{
    if (sid == 0u || sid > eng->struct_count || !eng->structs[sid].has_lazy) return;
    eng->structs[sid].has_lazy = false;
    const WfLazyStruct ls = eng->lazy_structs[sid];

    // If materialized from inside a function body, temporarily expose file-scope typedefs.
    const uint32_t saved_undo = eng->undo_count;
    WfBind* const saved_locals = eng->lazy_saved_locals;
    if (__builtin_expect(saved_undo > 0u, 0))
    {
        for (int u = (int)saved_undo - 1; u >= 0; u -= 1)
        {
            const uint32_t uid = eng->undo[u].ident_id;
            saved_locals[u] = eng->binds[uid];
            eng->binds[uid] = eng->undo[u].prev;
        }
        eng->undo_count = 0u;
    }

    WfTile* const prev_tile = eng->tile;
    const uint8_t prev_pack = eng->pragma_pack;
    const uint32_t prev_lused = eng->lazy_tile_used;
    const uint8_t prev_last_ex = eng->last_ty_extra;
    const bool prev_decl_packed = eng->decl_is_packed;
    const uint32_t base = wf_lazy_prepare_tile_slice_cold(eng, ls.tok_off, ls.tok_len);
    if (!eng->failed)
    {
        eng->tile = eng->lazy_tile;
        eng->pragma_pack = ls.pragma_pack;
        uint32_t p = base;
        wf_parse_struct_body_cold(eng, sid, &p, base + ls.tok_len, ls.is_union, ls.is_packed, ls.attr_align, ls.post_align);
    }
    eng->decl_is_packed = prev_decl_packed;
    eng->last_ty_extra = prev_last_ex;
    eng->pragma_pack = prev_pack;
    eng->tile = prev_tile;
    eng->lazy_tile_used = prev_lused;

    if (__builtin_expect(saved_undo > 0u, 0))
    {
        for (uint32_t u = 0u; u < saved_undo; u += 1u)
        {
            eng->binds[eng->undo[u].ident_id] = saved_locals[u];
        }
        eng->undo_count = saved_undo;
    }
}

// Iterative nested/anonymous struct/union body parser (zero recursion, defers eligible file-scope bodies lazily!).
BUSTER_WF_COLD
static uint32_t wf_parse_struct_spec_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, bool top_is_union)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;

    uint32_t attr_align = 0u;
    eng->decl_is_packed = false;
    if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0))
    {
        wf_skip_attr_cold(eng, &p, limit, &attr_align);
    }
    uint32_t sid = 0u;
    if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        const uint32_t tid = datas[p++];
        sid = eng->tag_struct_id[tid];
        if (sid == 0u)
        {
            if (__builtin_expect(eng->struct_count + 1u < BUSTER_WF_MAX_STRUCTS, 1))
            {
                sid = ++eng->struct_count;
                wf_set_tag_struct_id(eng, tid, sid);
                eng->structs[sid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
            }
            else
            {
                wf_fail_cold(eng, "struct table capacity exceeded");
            }
        }
    }
    else if (__builtin_expect(eng->struct_count + 1u < BUSTER_WF_MAX_STRUCTS, 1))
    {
        sid = ++eng->struct_count;
        eng->structs[sid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
    }
    else
    {
        wf_fail_cold(eng, "struct table capacity exceeded");
    }
    if (__builtin_expect(p < limit && wf_is_attr_tok(kinds[p]), 0))
    {
        wf_skip_attr_cold(eng, &p, limit, &attr_align);
    }
    const bool top_packed = eng->decl_is_packed;

    if (p >= limit || kinds[p] != WF_TOK_LBRACE)
    {
        *pos_io = p;
        return sid;
    }

    // M2.5b: Defer file-scope struct/union body parsing until first field/size/align use!
    if (__builtin_expect(eng->undo_count == 0u && tile != eng->lazy_tile && tile->brace_depth[p] == 1u &&
                         sid != 0u && !eng->structs[sid].complete && !eng->structs[sid].has_lazy, 1))
    {
        const uint32_t body_end = wf_next_bit_long(tile->rbrace_b0_mask, p + 1u, limit);
        if (body_end > p && body_end < limit && kinds[body_end] == WF_TOK_RBRACE)
        {
            const uint32_t blen = body_end - p; // includes closing `}` at body_end
            if (eng->lazy_tok_used + blen <= eng->lazy_tok_cap)
            {
                bool defer_ok = true;
                const __m512i v_enum = _mm512_set1_epi8((char)WF_TOK_KW_ENUM);
                const __m512i v_ppack = _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK);
                const __m512i v_str = _mm512_set1_epi8((char)WF_TOK_STR);
                const __m512i v_lb = _mm512_set1_epi8((char)WF_TOK_LBRACE);
                uint32_t si = p + 1u;
                while (si < body_end)
                {
                    const uint32_t rem = body_end - si;
                    const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                    const __m512i vk = _mm512_maskz_loadu_epi8(rm, kinds + si);
                    const uint64_t bad = (uint64_t)(_mm512_mask_cmpeq_epi8_mask(rm, vk, v_enum) |
                                                    _mm512_mask_cmpeq_epi8_mask(rm, vk, v_ppack) |
                                                    _mm512_mask_cmpeq_epi8_mask(rm, vk, v_str));
                    if (bad != 0u) { defer_ok = false; break; }
                    uint64_t lbm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, v_lb);
                    while (lbm != 0u)
                    {
                        const uint32_t lp = si + (uint32_t)__builtin_ctzll(lbm);
                        lbm &= lbm - 1u;
                        const uint8_t pk = kinds[lp - 1u];
                        if (pk != WF_TOK_KW_STRUCT && pk != WF_TOK_KW_UNION) { defer_ok = false; break; }
                    }
                    if (!defer_ok) break;
                    si += 64u;
                }
                if (defer_ok)
                {
                    uint32_t q = body_end + 1u;
                    uint32_t post_align = 0u;
                    bool post_packed = false;
                    if (__builtin_expect(q < limit && wf_is_attr_tok(kinds[q]), 0))
                    {
                        eng->decl_is_packed = false;
                        wf_skip_attr_cold(eng, &q, limit, &post_align);
                        post_packed = eng->decl_is_packed;
                    }
                    if (!post_packed)
                    {
                        const uint32_t off = eng->lazy_tok_used;
                        eng->lazy_tok_used = off + blen;
                        memcpy(eng->lazy_tok_k + off, kinds + p + 1u, blen);
                        memcpy(eng->lazy_tok_d + off, datas + p + 1u, (size_t)blen * sizeof(uint32_t));
                        eng->lazy_structs[sid] = (WfLazyStruct){
                            .tok_off = off,
                            .tok_len = blen,
                            .attr_align = (uint16_t)attr_align,
                            .post_align = (uint16_t)post_align,
                            .pragma_pack = eng->pragma_pack,
                            .is_union = top_is_union,
                            .is_packed = top_packed,
                        };
                        eng->structs[sid].has_lazy = true;
                        *pos_io = q;
                        return sid;
                    }
                }
            }
        }
    }

    p += 1u;
    wf_parse_struct_body_cold(eng, sid, &p, limit, top_is_union, top_packed, attr_align, 0u);
    *pos_io = p;
    return sid;
}

static bool wf_parse_type_flat_impl(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool consume_stars)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    bool seen = false, is_unsigned = false, is_void = false, is_bool = false, is_float = false, is_double = false, is_i128 = false, have_base = false;
    uint32_t size_log2 = 2u;
    uint32_t ty = wf_ty_scalar(2u, false);

    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else if (k == WF_TOK_KW_CONST || k == WF_TOK_KW_VOLATILE || k == WF_TOK_KW_RESTRICT ||
                 k == WF_TOK_KW_AUTO || k == WF_TOK_KW_REGISTER ||
                 k == WF_TOK_KW_COMPLEX || k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL)
        {
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            seen = true;
            wf_skip_attr_cold(eng, &p, limit, NULL);
        }
        else if (k == WF_TOK_KW_UNSIGNED) { is_unsigned = true; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_SIGNED) { is_unsigned = false; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_VOID) { is_void = true; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_BOOL) { is_bool = true; size_log2 = 0u; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_CHAR) { size_log2 = 0u; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_SHORT) { size_log2 = 1u; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_INT) { seen = true; p += 1u; }
        else if (k == WF_TOK_KW_LONG) { size_log2 = 3u; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_INT128) { is_i128 = true; size_log2 = 3u; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_FLOAT) { is_float = true; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_DOUBLE) { is_double = true; seen = true; p += 1u; }
        else if (k == WF_TOK_KW_ENUM)
        {
            seen = true;
            p += 1u;
            const bool enum_uns = wf_parse_enum_body_cold(eng, &p, limit);
            ty = wf_ty_scalar(2u, enum_uns);
            have_base = true;
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION)
        {
            seen = true;
            p += 1u;
            const uint32_t sid = wf_parse_struct_spec_cold(eng, &p, limit, k == WF_TOK_KW_UNION);
            ty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            have_base = true;
        }
        else if (k == WF_TOK_KW_TYPEOF)
        {
            seen = true;
            ty = wf_parse_typeof_cold(eng, &p, limit, NULL);
            have_base = true;
        }
        else if (k == WF_TOK_IDENT && !have_base && !is_void && !is_float && !is_double && !is_bool && !is_i128 && size_log2 == 2u)
        {
            const WfBind b = eng->binds[datas[p]];
            if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF) { ty = wf_val_type(b); have_base = true; seen = true; p += 1u; }
            else break;
        }
        else break;
    }

    if (seen)
    {
        if (!have_base)
        {
            if (is_void) ty = wf_ty_void();
            else if (is_double) ty = (size_log2 == 3u) ? wf_ty_ldouble() : wf_ty_float(true);
            else if (is_float) ty = wf_ty_float(false);
            else if (is_bool) ty = wf_ty_bool();
            else if (is_i128) ty = wf_ty_i128(is_unsigned);
            else ty = wf_ty_scalar(size_log2, is_unsigned);
        }
        if (consume_stars)
        {
            while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                 kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE) { wf_skip_attr_cold(eng, &p, limit, NULL); continue; }
                if (kinds[p] == WF_TOK_STAR) ty = wf_ty_ptr(ty, 0u);
                p += 1u;
            }
        }
    }
    *pos_io = p;
    *out_type = ty;
    return seen;
}

static bool wf_parse_type_flat(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type)
{
    return wf_parse_type_flat_impl(eng, pos_io, limit, out_type, true);
}

static bool wf_parse_type_flat_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type)
{
    return wf_parse_type_flat_impl(eng, pos_io, limit, out_type, false);
}

__attribute__((noinline))
static bool wf_parse_type_impl(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef, bool consume_stars)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    if (__builtin_expect(p + 1u < limit, 1))
    {
        const uint8_t k0 = kinds[p];
        const uint8_t k1 = kinds[p + 1u];
        if ((uint32_t)(k0 - WF_TOK_KW_VOID) <= 4u || k0 == WF_TOK_KW_DOUBLE || k0 == WF_TOK_KW_FLOAT)
        {
            static const uint32_t wf_prim_ty5[5] = {
                BUSTER_WF_TY_VOID, // void
                0u,                // char
                1u,                // short
                2u,                // int
                3u,                // long
            };
            const uint32_t pty = (k0 <= WF_TOK_KW_LONG) ? wf_prim_ty5[k0 - WF_TOK_KW_VOID]
                                                        : (k0 == WF_TOK_KW_DOUBLE ? wf_ty_float(true) : wf_ty_float(false));
            if (k1 == WF_TOK_IDENT || k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN || (!consume_stars && k1 == WF_TOK_STAR))
            {
                *pos_io = p + 1u;
                *out_type = pty;
                eng->last_ty_extra = 0u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
            if (consume_stars && k1 == WF_TOK_STAR && p + 2u < limit &&
                (kinds[p + 2u] == WF_TOK_IDENT || kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))
            {
                *pos_io = p + 2u;
                *out_type = wf_ty_ptr(pty, 0u);
                eng->last_ty_extra = 0u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
        }
        if (k0 == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[p]];
            if (__builtin_expect(wf_bind_sym_kind(b) == WF_SYM_TYPEDEF, 1))
            {
                if (k1 == WF_TOK_IDENT || k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN || (!consume_stars && k1 == WF_TOK_STAR))
                {
                    *pos_io = p + 1u;
                    *out_type = wf_val_type(b);
                    eng->last_ty_extra = eng->ident_ty_extra[datas[p]];
                    if (out_static != NULL) *out_static = false;
                    if (out_extern != NULL) *out_extern = false;
                    if (out_typedef != NULL) *out_typedef = false;
                    return true;
                }
                if (consume_stars && k1 == WF_TOK_STAR && p + 2u < limit &&
                    (kinds[p + 2u] == WF_TOK_IDENT || kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))
                {
                    const uint8_t ex = eng->ident_ty_extra[datas[p]];
                    *pos_io = p + 2u;
                    *out_type = wf_ty_ptr(wf_val_type(b), 0u);
                    eng->last_ty_extra = (uint8_t)((ex & 6u) | ((ex & 8u) != 0u ? 1u : 0u));
                    if (out_static != NULL) *out_static = false;
                    if (out_extern != NULL) *out_extern = false;
                    if (out_typedef != NULL) *out_typedef = false;
                    return true;
                }
            }
            else
            {
                *out_type = wf_ty_scalar(2u, false);
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return false;
            }
        }
        if (k0 == WF_TOK_KW_UNSIGNED && (uint32_t)(k1 - WF_TOK_KW_CHAR) <= 3u && p + 2u < limit)
        {
            const uint8_t k2 = kinds[p + 2u];
            const uint32_t uty = wf_ty_scalar((uint32_t)(k1 - WF_TOK_KW_CHAR), true);
            if (k2 == WF_TOK_IDENT || k2 == WF_TOK_COMMA || k2 == WF_TOK_RPAREN || (!consume_stars && k2 == WF_TOK_STAR))
            {
                *pos_io = p + 2u;
                *out_type = uty;
                eng->last_ty_extra = 0u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
            if (consume_stars && k2 == WF_TOK_STAR && p + 3u < limit &&
                (kinds[p + 3u] == WF_TOK_IDENT || kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
            {
                *pos_io = p + 3u;
                *out_type = wf_ty_ptr(uty, 0u);
                eng->last_ty_extra = 0u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
        }
        if (k0 == WF_TOK_KW_STATIC && p + 2u < limit)
        {
            const uint8_t k2 = kinds[p + 2u];
            if ((k1 == WF_TOK_KW_INT || k1 == WF_TOK_KW_VOID) &&
                (k2 == WF_TOK_IDENT || (!consume_stars && k2 == WF_TOK_STAR)))
            {
                *pos_io = p + 2u;
                *out_type = k1 == WF_TOK_KW_INT ? wf_ty_scalar(2u, false) : wf_ty_void();
                eng->last_ty_extra = 0u;
                if (out_static != NULL) *out_static = true;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
            if (k1 == WF_TOK_IDENT && (k2 == WF_TOK_IDENT || (!consume_stars && k2 == WF_TOK_STAR)))
            {
                const WfBind b = eng->binds[datas[p + 1u]];
                if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
                {
                    *pos_io = p + 2u;
                    *out_type = wf_val_type(b);
                    eng->last_ty_extra = eng->ident_ty_extra[datas[p + 1u]];
                    if (out_static != NULL) *out_static = true;
                    if (out_extern != NULL) *out_extern = false;
                    if (out_typedef != NULL) *out_typedef = false;
                    return true;
                }
            }
        }
        if (k0 == WF_TOK_KW_CONST && (k1 == WF_TOK_KW_CHAR || k1 == WF_TOK_KW_VOID) && p + 2u < limit && kinds[p + 2u] == WF_TOK_STAR)
        {
            const uint32_t bty = k1 == WF_TOK_KW_CHAR ? wf_ty_scalar(0u, false) : wf_ty_void();
            if (!consume_stars)
            {
                *pos_io = p + 2u;
                *out_type = bty;
                eng->last_ty_extra = 8u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
            if (p + 3u < limit && (kinds[p + 3u] == WF_TOK_IDENT || kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
            {
                *pos_io = p + 3u;
                *out_type = wf_ty_ptr(bty, 0u);
                eng->last_ty_extra = 1u;
                if (out_static != NULL) *out_static = false;
                if (out_extern != NULL) *out_extern = false;
                if (out_typedef != NULL) *out_typedef = false;
                return true;
            }
        }
    }

    bool seen = false, is_unsigned = false, is_explicit_signed = false, is_static = false, is_extern = false, is_typedef = false;
    bool is_void = false, is_bool = false, is_float = false, is_double = false, is_i128 = false, have_base = false;
    bool base_const = false, ptr_const = false, top_const = false;
    uint32_t long_count = 0u, size_log2 = 2u, ty = wf_ty_scalar(2u, false);
    uint8_t td_ex = 0u;

    while (p < limit)
    {
        const uint8_t k = kinds[p];
        switch (k)
        {
            case WF_TOK_KW_STATIC: is_static = true; seen = true; p += 1u; break;
            case WF_TOK_KW_EXTERN: is_extern = true; seen = true; p += 1u; break;
            case WF_TOK_KW_TYPEDEF: is_typedef = true; seen = true; p += 1u; break;
            case WF_TOK_KW_CONST: base_const = true; seen = true; p += 1u; break;
            case WF_TOK_KW_INLINE: eng->decl_is_inline = true; seen = true; p += 1u; break;
            case WF_TOK_KW_THREAD_LOCAL: eng->decl_is_tls = true; seen = true; p += 1u; break;
            case WF_TOK_KW_EXTENSION: p += 1u; break;
            case WF_TOK_KW_VOLATILE:
            case WF_TOK_KW_RESTRICT:
            case WF_TOK_KW_AUTO:
            case WF_TOK_KW_REGISTER:
            case WF_TOK_KW_COMPLEX:
            case WF_TOK_KW_NORETURN:
                seen = true;
                p += 1u;
                break;
            case WF_TOK_KW_ATTRIBUTE:
            case WF_TOK_KW_ALIGNAS:
                seen = true;
                wf_skip_attr_cold(eng, &p, limit, NULL);
                break;
            case WF_TOK_KW_UNSIGNED: is_unsigned = true; seen = true; p += 1u; break;
            case WF_TOK_KW_SIGNED: is_unsigned = false; is_explicit_signed = true; seen = true; p += 1u; break;
            case WF_TOK_KW_VOID: is_void = true; seen = true; p += 1u; break;
            case WF_TOK_KW_BOOL: is_bool = true; size_log2 = 0u; seen = true; p += 1u; break;
            case WF_TOK_KW_CHAR: size_log2 = 0u; seen = true; p += 1u; break;
            case WF_TOK_KW_SHORT: size_log2 = 1u; seen = true; p += 1u; break;
            case WF_TOK_KW_INT: seen = true; p += 1u; break;
            case WF_TOK_KW_LONG: long_count += 1u; size_log2 = 3u; seen = true; p += 1u; break;
            case WF_TOK_KW_INT128: is_i128 = true; size_log2 = 3u; seen = true; p += 1u; break;
            case WF_TOK_KW_FLOAT: is_float = true; seen = true; p += 1u; break;
            case WF_TOK_KW_DOUBLE: is_double = true; seen = true; p += 1u; break;
            case WF_TOK_KW_ENUM:
                seen = true;
                p += 1u;
                ty = wf_ty_scalar(2u, wf_parse_enum_body_cold(eng, &p, limit));
                have_base = true;
                break;
            case WF_TOK_KW_STRUCT:
            case WF_TOK_KW_UNION:
            {
                seen = true;
                p += 1u;
                const uint32_t sid = wf_parse_struct_spec_cold(eng, &p, limit, k == WF_TOK_KW_UNION);
                ty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                have_base = true;
                break;
            }
            case WF_TOK_KW_TYPEOF:
                seen = true;
                ty = wf_parse_typeof_cold(eng, &p, limit, &td_ex);
                have_base = true;
                break;
            case WF_TOK_IDENT:
                if (!have_base && !is_void && !is_float && !is_double && !is_bool && !is_i128 && long_count == 0u && size_log2 == 2u)
                {
                    const WfBind b = eng->binds[datas[p]];
                    if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
                    {
                        ty = wf_val_type(b);
                        td_ex = eng->ident_ty_extra[datas[p]];
                        have_base = true;
                        seen = true;
                        p += 1u;
                        break;
                    }
                }
                goto wf_pt_done;
            default:
                goto wf_pt_done;
        }
    }
wf_pt_done:;

    if (seen)
    {
        if (!have_base)
        {
            if (is_void) ty = wf_ty_void();
            else if (is_double) ty = (long_count > 0u) ? wf_ty_ldouble() : wf_ty_float(true);
            else if (is_float) ty = wf_ty_float(false);
            else if (is_bool) ty = wf_ty_bool();
            else if (is_i128) ty = wf_ty_i128(is_unsigned);
            else ty = wf_ty_scalar(size_log2, is_unsigned);
        }
        top_const = base_const || ((td_ex & 8u) != 0u);
        ptr_const = (td_ex & 1u) != 0u;
        if (consume_stars)
        {
            while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                 kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE) { wf_skip_attr_cold(eng, &p, limit, NULL); continue; }
                if (kinds[p] == WF_TOK_STAR) { ptr_const = top_const; top_const = false; ty = wf_ty_ptr(ty, 0u); }
                else if (kinds[p] == WF_TOK_KW_CONST) { top_const = true; }
                p += 1u;
            }
        }
        eng->last_ty_extra = (uint8_t)((ptr_const ? 1u : 0u) |
                                       ((is_explicit_signed || (td_ex & 2u) != 0u) ? 2u : 0u) |
                                       ((long_count >= 2u || (td_ex & 4u) != 0u) ? 4u : 0u) |
                                       (top_const ? 8u : 0u));
    }

    *pos_io = p;
    *out_type = ty;
    if (out_static != NULL) *out_static = is_static;
    if (out_extern != NULL) *out_extern = is_extern;
    if (out_typedef != NULL) *out_typedef = is_typedef;
    return seen;
}

static inline bool wf_parse_type(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef)
{
    return wf_parse_type_impl(eng, pos_io, limit, out_type, out_static, out_extern, out_typedef, true);
}

static inline bool wf_parse_type_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef)
{
    return wf_parse_type_impl(eng, pos_io, limit, out_type, out_static, out_extern, out_typedef, false);
}

static inline __attribute__((always_inline)) uint32_t wf_load_op_for_type(uint32_t ty, uint32_t* out_sz_log2)
{
    if ((ty & BUSTER_WF_TY_PTR_MASK) != 0u) { *out_sz_log2 = 3u; return WF_MOP_LOAD_DISP; }
    const uint32_t s = ty & 3u;
    if (__builtin_expect(s >= 2u, 1)) { *out_sz_log2 = s; return WF_MOP_LOAD_DISP; }
    *out_sz_log2 = 2u;
    const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    return s == 0u ? (uns ? WF_MOP_LOAD_DISP8U : WF_MOP_LOAD_DISP8S)
                   : (uns ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP16S);
}

static inline __attribute__((always_inline)) uint32_t wf_store_op_for_type(uint32_t ty, uint32_t* out_sz_log2)
{
    if ((ty & BUSTER_WF_TY_PTR_MASK) != 0u) { *out_sz_log2 = 3u; return WF_MOP_STORE_DISP; }
    const uint32_t s = ty & 3u;
    if (__builtin_expect(s >= 2u, 1)) { *out_sz_log2 = s; return WF_MOP_STORE_DISP; }
    *out_sz_log2 = 2u;
    return s == 0u ? WF_MOP_STORE_DISP8 : WF_MOP_STORE_DISP16;
}

static inline __attribute__((always_inline)) bool wf_kind_is_val_end(uint8_t k)
{
    return k == WF_TOK_IDENT || k == WF_TOK_INT || k == WF_TOK_INT64 || k == WF_TOK_FLOAT ||
           k == WF_TOK_STR || k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET;
}

// Compact single-copy mem/imm load helper (~150 B total).
BUSTER_WF_PRESERVE_WARM
static void wf_emit_load_lval_slow(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t ty = wf_val_type(v);
    if (wf_val_is_imm(v))
    {
        const uint32_t sz = wf_ty_size_log2(ty);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, sz < 2u ? 2u : sz, dst_reg, 0u, 0u, 0u, wf_val_disp(v)));
        return;
    }
    if (__builtin_expect(wf_ty_is_bitfield(ty), 0))
    {
        wf_emit_bitfield_load_cold(eng, v, dst_reg);
        return;
    }
    const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
    const int32_t disp = wf_val_disp(v);
    if (__builtin_expect((ty & BUSTER_WF_TY_ARRAY) != 0u, 0))
    {
        if (disp != 0 || base != dst_reg)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, base, 0u, 0u, disp));
        }
        return;
    }
    uint32_t sz = 2u;
    const uint32_t op = wf_load_op_for_type(ty, &sz);
    wf_emit_mop_fast(eng, wf_mop_pack(op, sz, dst_reg, base, 0u, 0u, disp));
}

// Branch-free 24-entry load/mov LUT indexed by ((form << 3) | tcls): covers ALL scalar (i8/u8/i16/u16/i32/u32/i64/u64/f32/f64/bool) & pointer types!
static const uint32_t wf_load_mop_lut[24] __attribute__((aligned(64))) = {
    WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (3u << 6),
    WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (2u << 6), WF_MOP_MOV_RR | (3u << 6),
    WF_MOP_LOAD_DISP8S | (2u << 6), WF_MOP_LOAD_DISP16S | (2u << 6), WF_MOP_LOAD_DISP | (2u << 6), WF_MOP_LOAD_DISP | (3u << 6),
    WF_MOP_LOAD_DISP8U | (2u << 6), WF_MOP_LOAD_DISP16U | (2u << 6), WF_MOP_LOAD_DISP | (2u << 6), WF_MOP_LOAD_DISP | (3u << 6),
    WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (3u << 6),
    WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (2u << 6), WF_MOP_MOV_RI32 | (3u << 6),
};

// Branch-free universal inline loader: 0 mops when already in dst_reg; 1 LUT + 1 8B store for ALL scalar/pointer REG/LVAL/STACK/IMM!
static inline __attribute__((always_inline)) void wf_emit_load_lval(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t vlo = (uint32_t)v;
    const uint32_t v6 = vlo & 63u;
    if (__builtin_expect(v6 == (uint32_t)dst_reg, 1))
    {
        return;
    }
    const uint32_t ty = vlo >> 8;
    const bool is_ptr = (ty & BUSTER_WF_TY_PTR_MASK) != 0u;
    if (__builtin_expect((vlo & (uint32_t)BUSTER_WF_VAL_LVAL) != 0u &&
                         ((ty & BUSTER_WF_TY_ARRAY) != 0u ||
                          (!is_ptr && (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_BITFIELD)),
                         0))
    {
        wf_emit_load_lval_slow(eng, v, dst_reg);
        return;
    }
    const uint32_t tcls = is_ptr ? 3u : (ty & 7u);
    const uint32_t form = (vlo >> 4) & 3u;
    const uint32_t mop_lo = wf_load_mop_lut[(form << 3) | tcls] | ((uint32_t)dst_reg << 8) | ((vlo & 15u) << 12);
    const uint32_t mc = eng->mop_count;
    eng->mops[mc] = (uint64_t)mop_lo | (v & UINT64_C(0xffffffff00000000));
    eng->mop_count = mc + 1u;
}

// A conditional expression's arm of this type is passed by address: an aggregate, an __int128 or a long double.
static inline bool wf_ty_tern_in_memory(uint32_t ty)
{
    return (ty & BUSTER_WF_TY_PTR_MASK) == 0u &&
           ((ty & BUSTER_WF_TY_STRUCT) != 0u || (ty & (BUSTER_WF_TY_FLOAT | 3u)) == (BUSTER_WF_TY_FLOAT | 1u) ||
            (ty & (BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_I128);
}

// The address of a value in memory, into dst_reg.
static inline void wf_emit_tern_addr(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint8_t b = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
    const int32_t d = wf_val_disp(v);
    if (d != 0) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, b, 0u, 0u, d));
    else if (b != dst_reg) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, b, 0u, 0u, 0));
}

static inline bool wf_ty_is_vector(const WfEngine* eng, uint32_t ty)
{
    if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_STRUCT) return false;
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return sid > 0u && sid <= eng->struct_count && eng->structs[sid].is_vector;
}

static inline uint32_t wf_vec_elem_ty(const WfEngine* eng, uint32_t ty)
{
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return (sid > 0u && sid <= eng->struct_count) ? eng->structs[sid].vec_elem_ty : wf_ty_scalar(0u, false);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_make_vector_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t vec_bytes, uint32_t vec_align)
{
    const uint32_t al = vec_align != 0u ? vec_align : vec_bytes;
    for (uint32_t i = 0u; i < eng->vec_type_count; i += 1u)
    {
        const uint32_t sid = eng->vec_type_cache[i];
        if (eng->structs[sid].size == vec_bytes && eng->structs[sid].align == al && eng->structs[sid].vec_elem_ty == elem_ty)
        {
            return BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
        }
    }
    if (__builtin_expect(eng->struct_count + 1u >= BUSTER_WF_MAX_STRUCTS, 0))
    {
        wf_fail_cold(eng, "struct table capacity exceeded");
        return elem_ty;
    }
    const uint32_t sid = ++eng->struct_count;
    eng->structs[sid] = (WfStructInfo){
        .size = vec_bytes,
        .align = al,
        .first_field = 0u,
        .last_field = 0u,
        .vec_elem_ty = elem_ty,
        .complete = true,
        .is_vector = true,
    };
    if (eng->vec_type_count < 128u) eng->vec_type_cache[eng->vec_type_count++] = sid;
    return BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
}

#include "buster/compiler/c_wavefront_c17_cold.c"

// Reduces `c ? t : f` when an arm is passed by address (wf_ty_tern_in_memory). saved holds the end label, the true
// arm's type and its register, which holds its address or, for a scalar arm, its value. The result's address ends in
// that register on both paths; a true arm not in the result's form is converted in a stub the false arm jumps over.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_tern_reduce_mem_cold(WfEngine* eng, uint64_t saved, WfVal fv)
{
    const uint32_t lbl_end = (uint32_t)(saved >> 32);
    const uint8_t treg = (uint8_t)(saved & 15u);
    const uint32_t tty = (uint32_t)((saved >> 8) & BUSTER_WF_TY_MASK);
    const uint32_t fty = wf_val_type(fv);
    const bool t_agg = wf_ty_tern_in_memory(tty);
    const uint32_t rty = (wf_ty_is_ldouble(tty) || wf_ty_is_ldouble(fty)) ? wf_ty_ldouble() : (t_agg ? tty : fty);
    WfVal v = fv;
    if (wf_ty_is_ldouble(rty) && !wf_ty_is_ldouble(fty)) v = wf_emit_cast_cold(eng, v, rty, WF_REG_RAX);
    else if (wf_ty_is_i128(rty) && !wf_ty_is_i128(fty)) v = wf_emit_i128_cast_cold(eng, v, rty, WF_REG_RAX);
    wf_emit_tern_addr(eng, v, treg);
    if (!t_agg || (wf_ty_is_ldouble(rty) && !wf_ty_is_ldouble(tty)))
    {
        const uint32_t lbl_join = eng->label_count++;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_join));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_end));
        const WfVal tv = wf_emit_cast_cold(eng, wf_val_pack(treg, t_agg ? BUSTER_WF_VAL_LVAL : 0u, tty, 0), rty, WF_REG_RAX);
        wf_emit_tern_addr(eng, tv, treg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_join));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_end));
    }
    return wf_val_pack(treg, BUSTER_WF_VAL_LVAL, rty, 0);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_str_cold(const uint8_t* sp, uint32_t slen, uint8_t* dp)
{
    if (slen == 0u) return 0u;
    const __m512i vbs = _mm512_set1_epi8('\\');
    uint32_t out = 0u;
    uint32_t i = 0u;
    // Fast 64-byte AVX-512 no-backslash scan & copy (handles ~98% of string literals in 1-2 vector ops, zero-write when dp==NULL!).
    if (__builtin_expect(slen <= 64u, 1))
    {
        const __mmask64 km = slen == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << slen) - 1u));
        const __m512i v = _mm512_maskz_loadu_epi8(km, sp);
        const uint64_t bm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(km, v, vbs);
        if (__builtin_expect(bm == 0u, 1))
        {
            if (dp != NULL) _mm512_mask_storeu_epi8(dp, km, v);
            return slen;
        }
        const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
        if (first_bs > 0u)
        {
            if (dp != NULL) _mm512_mask_storeu_epi8(dp, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
            i = first_bs;
            out = first_bs;
        }
    }
    else
    {
        while (i + 64u <= slen)
        {
            const __m512i v = _mm512_loadu_si512((const void*)(sp + i));
            const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
            if (__builtin_expect(bm == 0u, 1))
            {
                if (dp != NULL) _mm512_storeu_si512((void*)(dp + out), v);
                i += 64u;
                out += 64u;
                continue;
            }
            const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
            if (first_bs > 0u)
            {
                if (dp != NULL) _mm512_mask_storeu_epi8(dp + out, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
                i += first_bs;
                out += first_bs;
            }
            break;
        }
        if (i < slen && sp[i] != '\\')
        {
            const uint32_t rem = slen - i;
            const __mmask64 km = (__mmask64)((UINT64_C(1) << rem) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi8(km, sp + i);
            const uint64_t bm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(km, v, vbs);
            if (__builtin_expect(bm == 0u, 1))
            {
                if (dp != NULL) _mm512_mask_storeu_epi8(dp + out, km, v);
                return out + rem;
            }
            const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
            if (first_bs > 0u)
            {
                if (dp != NULL) _mm512_mask_storeu_epi8(dp + out, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
                i += first_bs;
                out += first_bs;
            }
        }
    }
    while (i < slen)
    {
        uint8_t c = sp[i++];
        if (c == '\\' && i < slen)
        {
            const uint8_t e = sp[i++];
            if (e == '\n') continue;
            if (e == '\r' && i < slen && sp[i] == '\n') { i += 1u; continue; }
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'a') c = '\a';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'v') c = '\v';
            else if (e == '\\') c = '\\';
            else if (e == '\'') c = '\'';
            else if (e == '"') c = '"';
            else if (e == '?') c = '?';
            else if (e == 'x')
            {
                uint32_t v = 0u;
                while (i < slen)
                {
                    const uint32_t h = wf_hex_lut[sp[i]];
                    if (h == 0u) break;
                    v = (v << 4) | (h - 1u);
                    i += 1u;
                }
                c = (uint8_t)v;
            }
            else if (e >= '0' && e <= '7')
            {
                uint32_t v = (uint32_t)(e - '0');
                for (uint32_t k = 0u; k < 2u && i < slen && sp[i] >= '0' && sp[i] <= '7'; k += 1u)
                {
                    v = (v << 3) | (uint32_t)(sp[i++] - '0');
                }
                c = (uint8_t)v;
            }
            else
            {
                c = e;
            }
        }
        if (dp != NULL) dp[out] = c;
        out += 1u;
    }
    return out;
}

BUSTER_WF_PRESERVE_WARM_OZ
static WfVal wf_leaf_slow(WfEngine* eng, uint32_t tok_i, uint8_t scratch_reg)
{
    const uint8_t k = eng->tile->kind[tok_i];
    const uint32_t d = eng->tile->data[tok_i];
    if (k == WF_TOK_INT || k == WF_TOK_CHAR)
    {
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)d);
    }
    if (k == WF_TOK_INT64)
    {
        if (d < eng->i64_count)
        {
            const uint64_t val = eng->i64_pool[d];
            const uint32_t ty = eng->i64_type[d];
            if (wf_ty_size_log2(ty) == 2u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, scratch_reg, 0u, 0u, 0u, (int32_t)(uint32_t)val));
            }
            else
            {
                wf_emit_movabs_i64_cold(eng, scratch_reg, val);
            }
            return wf_val_pack(scratch_reg, 0u, ty, 0);
        }
    }
    else if (k == WF_TOK_FLOAT)
    {
        if (d < eng->f64_count)
        {
            const uint64_t bits = eng->f64_pool[d];
            const bool is_f32 = eng->f64_is_f32[d] != 0u;
            if (is_f32)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, scratch_reg, 0u, 0u, 0u, (int32_t)(uint32_t)bits));
            }
            else
            {
                wf_emit_movabs_i64_cold(eng, scratch_reg, bits);
            }
            return wf_val_pack(scratch_reg, 0u, wf_ty_float(!is_f32), 0);
        }
    }
    else if (k == WF_TOK_IDENT)
    {
        const WfBind b = eng->binds[d];
        if (wf_bind_is_fast(b))
        {
            return b;
        }
        const uint32_t bk = wf_bind_sym_kind(b);
        if (bk == WF_SYM_GLOBAL_DATA || bk == WF_SYM_GLOBAL_RODATA || bk == WF_SYM_GLOBAL_BSS)
        {
            const uint32_t bty = wf_val_type(b);
            const uint32_t bsym = (uint32_t)(b >> 32);
            const uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[d];
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, scratch_reg, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
            const uint32_t fl = (bty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
            return wf_val_pack(scratch_reg, fl, bty, 0);
        }
        if (bk == WF_SYM_TLS)
        {
            const uint32_t bty = wf_val_type(b);
            const uint32_t bsym = (uint32_t)(b >> 32);
            const uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[d];
            const uint8_t hi = scratch_reg >> 3;
            const uint8_t lo = scratch_reg & 7u;
            uint8_t mov_fs[9] = {
                0x64u, (uint8_t)(0x48u | (hi << 2)), 0x8Bu,
                (uint8_t)(0x04u | (lo << 3)), 0x25u, 0u, 0u, 0u, 0u
            };
            wf_emit_raw_cold(eng, mov_fs, 9u);
            if (sym_idx < eng->sym_count && eng->syms[sym_idx].bind == STB_LOCAL)
            {
                if (lo == 4u)
                {
                    uint8_t lea_sib[8] = { (uint8_t)(0x48u | (hi << 2) | hi), 0x8Du, (uint8_t)(0x80u | (lo << 3) | lo), 0x24u, 0u, 0u, 0u, 0u };
                    wf_emit_raw_reloc_cold(eng, lea_sib, 8u, 4u, sym_idx, 0, R_X86_64_TPOFF32);
                }
                else
                {
                    uint8_t lea_r[7] = { (uint8_t)(0x48u | (hi << 2) | hi), 0x8Du, (uint8_t)(0x80u | (lo << 3) | lo), 0u, 0u, 0u, 0u };
                    wf_emit_raw_reloc_cold(eng, lea_r, 7u, 3u, sym_idx, 0, R_X86_64_TPOFF32);
                }
            }
            else
            {
                uint8_t add_got[7] = {
                    (uint8_t)(0x48u | (hi << 2)), 0x03u,
                    (uint8_t)(0x05u | (lo << 3)), 0u, 0u, 0u, 0u
                };
                wf_emit_raw_reloc_cold(eng, add_got, 7u, 3u, sym_idx, -4, R_X86_64_GOTTPOFF);
            }
            const uint32_t fl = (bty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
            return wf_val_pack(scratch_reg, fl, bty, 0);
        }
        if (bk == WF_SYM_FUNC || eng->ident_sym_idx[d] != 0u)
        {
            uint32_t sym_idx = eng->ident_sym_idx[d];
            if (sym_idx == 0u)
            {
                sym_idx = wf_add_sym_id(eng, d, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
                wf_set_ident_sym_idx(eng, d, sym_idx);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, scratch_reg, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
            return wf_val_pack(scratch_reg, 0u, wf_ty_fnptr(wf_val_type(b)), 0);
        }
    }
    else if (k == WF_TOK_STR)
    {
        const uint32_t soff = d + 1u;
        const uint32_t roff = eng->rodata_used;
        const uint8_t* const sp = eng->src + soff;
        uint8_t* const dp = eng->rodata + roff;
        bool fast_done = false;
        if (__builtin_expect((uint64_t)soff + 64u <= (uint64_t)eng->src_arena_cap && roff + 64u <= eng->rodata_cap, 1))
        {
            const __m512i v = _mm512_loadu_si512((const void*)sp);
            const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
            const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            if (__builtin_expect(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm))), 1))
            {
                const uint32_t slen = (uint32_t)__builtin_ctzll(qm);
                _mm512_storeu_si512((void*)dp, v);
                dp[slen] = 0;
                eng->rodata_used = roff + slen + 1u;
                fast_done = true;
            }
        }
        if (__builtin_expect(!fast_done, 0))
        {
            const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
            const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
            if (roff + slen + 1u <= eng->rodata_cap)
            {
                const uint32_t ulen = wf_unescape_str_cold(sp, slen, dp);
                dp[ulen] = 0;
                eng->rodata_used = roff + ulen + 1u;
            }
            else
            {
                wf_fail_cold(eng, "rodata buffer capacity exceeded");
            }
        }
        // Direct .rodata section-symbol PC32 relocation (aux=1, addend=roff-4): zero .symtab/.strtab overhead!
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, scratch_reg, 0u, 1u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)roff));
        return wf_val_pack(scratch_reg, 0u, wf_ty_ptr(wf_ty_scalar(0u, false), 0u), 0);
    }
    return wf_val_pack(scratch_reg, 0u, wf_ty_scalar(2u, false), 0);
}

static inline __attribute__((always_inline)) WfVal wf_leaf_val(WfEngine* eng, uint32_t tok_i, uint8_t scratch_reg)
{
    const uint8_t k = eng->tile->kind[tok_i];
    const uint32_t d = eng->tile->data[tok_i];
    if (k == WF_TOK_INT)
    {
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)d);
    }
    if (__builtin_expect(k == WF_TOK_IDENT, 1))
    {
        const WfBind b = eng->binds[d];
        if (__builtin_expect(wf_bind_is_fast(b), 1))
        {
            return b;
        }
    }
    return wf_leaf_slow(eng, tok_i, scratch_reg);
}

BUSTER_WF_PRESERVE_WARM
static WfVal wf_emit_post_incdec_cold(WfEngine* eng, WfVal lhs, bool is_inc, uint8_t dst_reg)
{
    const uint32_t lty = wf_val_type(lhs);
    const uint32_t clean_ty = wf_ty_strip_bitfield(lty);
    if (wf_ty_is_i128(clean_ty))
    {
        return wf_emit_i128_post_incdec_cold(eng, lhs, is_inc);
    }
    const uint32_t lsz = wf_ty_size_log2(clean_ty);
    const uint32_t rsz = lsz < 2u ? 2u : lsz;
    const int32_t step = (clean_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? (int32_t)wf_type_pointee_size(eng, clean_ty) : 1;
    const uint32_t aop = is_inc ? WF_MOP_ADD_RI : WF_MOP_SUB_RI;

    if (!wf_val_is_lval(lhs))
    {
        const uint8_t lreg = wf_val_reg(lhs);
        const uint8_t old_r = (dst_reg != lreg) ? dst_reg : WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, old_r, lreg, 0u, 0u, 0));
        if (wf_ty_is_float(clean_ty))
        {
            const bool is_f64 = wf_ty_is_f64(clean_ty);
            if (is_f64) wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
            else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
            wf_emit_fp_arith_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, lreg, lreg, WF_REG_R11);
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, lreg, 0u, 0u, 0u, step));
        }
        return wf_val_pack(old_r, 0u, clean_ty, 0);
    }
    const bool is_stk = wf_val_is_stack(lhs);
    const uint8_t breg = is_stk ? WF_REG_RBP : wf_val_reg(lhs);
    const int32_t disp = wf_val_disp(lhs);
    uint8_t old_r = dst_reg;
    if (!is_stk && old_r == breg) old_r = (breg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    uint8_t tmp_r = WF_REG_R11;
    if (tmp_r == old_r || (!is_stk && tmp_r == breg))
    {
        tmp_r = WF_REG_RCX;
        if (tmp_r == old_r || (!is_stk && tmp_r == breg)) tmp_r = WF_REG_RDX;
    }
    wf_emit_load_lval(eng, lhs, old_r);
    if (wf_ty_is_float(clean_ty))
    {
        const bool is_f64 = wf_ty_is_f64(clean_ty);
        if (is_f64) wf_emit_movabs_i64_cold(eng, tmp_r, UINT64_C(0x3ff0000000000000));
        else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, tmp_r, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
        wf_emit_fp_arith_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, tmp_r, old_r, tmp_r);
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, tmp_r, old_r, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, tmp_r, 0u, 0u, 0u, step));
    }
    if (wf_ty_is_bitfield(lty))
    {
        wf_emit_bitfield_store_cold(eng, lhs, tmp_r);
    }
    else
    {
        uint32_t st_sz = 2u;
        const uint32_t st_op = wf_store_op_for_type(clean_ty, &st_sz);
        wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, tmp_r, breg, 0u, 0u, disp));
    }
    return wf_val_pack(old_r, 0u, clean_ty, 0);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_eval_sizeof_size_cold(WfEngine* eng, uint32_t p, uint32_t end, bool is_align, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    p += 1u; // skip sizeof / _Alignof
    while (p < end && kinds[p] == WF_TOK_KW_EXTENSION) p += 1u;
    uint32_t sz = 4u;
    // Ultra-fast 1-ZMM lane for `sizeof("...")` (e.g. str8_lit / str8_lit_comp / ZYDIS_MAKE_SHORTSTRING — ~10K hits on raddbg!):
    if (__builtin_expect(!is_align && p + 2u < end && kinds[p] == WF_TOK_LPAREN &&
                         kinds[p + 1u] == WF_TOK_STR && kinds[p + 2u] == WF_TOK_RPAREN &&
                         !(p + 3u < end && kinds[p + 3u] == WF_TOK_LBRACKET), 0))
    {
        const uint32_t sd = datas[p + 1u];
        const uint8_t pc = sd > 0u ? eng->src[sd - 1u] : 0u;
        if (__builtin_expect(pc != 'L' && pc != 'U' && pc != 'u', 1))
        {
            const __m512i v = _mm512_loadu_si512((const void*)(eng->src + sd + 1u));
            const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
            const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            if (__builtin_expect(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm))), 1))
            {
                if (out_next != NULL) *out_next = p + 3u;
                return (uint32_t)__builtin_ctzll(qm) + 1u;
            }
            const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, sd, eng->src_arena_cap) - sd);
            const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
            if (out_next != NULL) *out_next = p + 3u;
            return wf_unescape_str_cold(eng->src + sd + 1u, slen, NULL) + 1u;
        }
    }
    if (p < end && kinds[p] == WF_TOK_LPAREN)
    {
        uint32_t q = p + 1u;
        uint32_t d = 1u;
        while (q < end && d > 0u)
        {
            if (kinds[q] == WF_TOK_LPAREN) d += 1u;
            else if (kinds[q] == WF_TOK_RPAREN) d -= 1u;
            q += 1u;
        }
        const uint32_t rp = q > 0u ? q - 1u : q;
        uint32_t ty = 0u;
        uint32_t cn = 0u;
        if (p + 1u < rp && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]))
        {
            cn = wf_parse_type_name_cold(eng, p + 1u, q, &ty);
        }
        if (cn == q && !(q < end && kinds[q] == WF_TOK_LBRACE))
        {
            sz = is_align ? wf_type_align(eng, ty) : wf_type_byte_size(eng, ty);
            p = q;
        }
        else if (cn == q && q < end && kinds[q] == WF_TOK_LBRACE)
        {
            // Compound literal `sizeof (T){...}` (plus any postfix `.f` / `[i]`)
            uint32_t uend = q + 1u;
            uint32_t bd = 1u;
            while (uend < end && bd > 0u)
            {
                if (kinds[uend] == WF_TOK_LBRACE) bd += 1u;
                else if (kinds[uend] == WF_TOK_RBRACE) bd -= 1u;
                uend += 1u;
            }
            while (uend < end)
            {
                if ((kinds[uend] == WF_TOK_DOT || kinds[uend] == WF_TOK_ARROW) && uend + 1u < end && kinds[uend + 1u] == WF_TOK_IDENT)
                {
                    uend += 2u;
                }
                else if (kinds[uend] == WF_TOK_LBRACKET)
                {
                    uend += 1u;
                    uint32_t b2 = 1u;
                    while (uend < end && b2 > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LBRACKET) b2 += 1u;
                        else if (kinds[uend] == WF_TOK_RBRACKET) b2 -= 1u;
                        uend += 1u;
                    }
                }
                else break;
            }
            uint32_t str_sz = 0u;
            const uint32_t ety = wf_infer_expr_type_cold(eng, p, uend, &str_sz);
            sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size(eng, ety));
            p = uend;
        }
        else
        {
            // Parenthesized expression `sizeof(expr)` — check if followed by postfix ops?
            // Wait: in C grammar `sizeof (expr)` has `(`...`)` as a primary-expression, so `sizeof(a)[0]`
            // is parsed as `sizeof((a)[0])`! Scan any postfix ops after `)` only if inside `sizeof`?
            // No, in C17 `sizeof ( expr )` IS `sizeof unary-expression` where `unary-expression` is
            // `postfix-expression` = `( expr ) [0]` or `( expr ) -> f`!
            uint32_t uend = q;
            while (uend < end)
            {
                if ((kinds[uend] == WF_TOK_DOT || kinds[uend] == WF_TOK_ARROW) && uend + 1u < end && kinds[uend + 1u] == WF_TOK_IDENT)
                {
                    uend += 2u;
                }
                else if (kinds[uend] == WF_TOK_LBRACKET)
                {
                    uend += 1u;
                    uint32_t b2 = 1u;
                    while (uend < end && b2 > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LBRACKET) b2 += 1u;
                        else if (kinds[uend] == WF_TOK_RBRACKET) b2 -= 1u;
                        uend += 1u;
                    }
                }
                else if (kinds[uend] == WF_TOK_LPAREN)
                {
                    uend += 1u;
                    uint32_t p2 = 1u;
                    while (uend < end && p2 > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LPAREN) p2 += 1u;
                        else if (kinds[uend] == WF_TOK_RPAREN) p2 -= 1u;
                        uend += 1u;
                    }
                }
                else if (kinds[uend] == WF_TOK_INC || kinds[uend] == WF_TOK_DEC)
                {
                    uend += 1u;
                }
                else break;
            }
            uint32_t str_sz = 0u;
            const uint32_t ety = wf_infer_expr_type_cold(eng, uend == q ? p + 1u : p, uend == q ? rp : uend, &str_sz);
            sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size(eng, ety));
            p = uend;
        }
    }
    else
    {
        // Unparenthesized `sizeof unary-expression`: `sizeof x`, `sizeof *p`, `sizeof *(p)`, `sizeof a[0]`, `sizeof "abc"`, etc.
        const uint32_t u0 = p;
        uint32_t uend = p;
        while (uend < end && (kinds[uend] == WF_TOK_STAR || kinds[uend] == WF_TOK_AMP ||
                              kinds[uend] == WF_TOK_PLUS || kinds[uend] == WF_TOK_MINUS ||
                              kinds[uend] == WF_TOK_BITNOT || kinds[uend] == WF_TOK_LNOT ||
                              kinds[uend] == WF_TOK_INC || kinds[uend] == WF_TOK_DEC ||
                              kinds[uend] == WF_TOK_KW_EXTENSION ||
                              kinds[uend] == WF_TOK_KW_SIZEOF || kinds[uend] == WF_TOK_KW_ALIGNOF))
        {
            uend += 1u;
        }
        if (uend < end)
        {
            if (kinds[uend] == WF_TOK_LPAREN)
            {
                uend += 1u;
                uint32_t d = 1u;
                while (uend < end && d > 0u)
                {
                    if (kinds[uend] == WF_TOK_LPAREN) d += 1u;
                    else if (kinds[uend] == WF_TOK_RPAREN) d -= 1u;
                    uend += 1u;
                }
                if (uend < end && kinds[uend] == WF_TOK_LBRACE)
                {
                    uend += 1u;
                    uint32_t bd = 1u;
                    while (uend < end && bd > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LBRACE) bd += 1u;
                        else if (kinds[uend] == WF_TOK_RBRACE) bd -= 1u;
                        uend += 1u;
                    }
                }
            }
            else if (kinds[uend] == WF_TOK_STR)
            {
                while (uend < end && kinds[uend] == WF_TOK_STR) uend += 1u;
            }
            else
            {
                uend += 1u;
            }
            while (uend < end)
            {
                if ((kinds[uend] == WF_TOK_DOT || kinds[uend] == WF_TOK_ARROW) && uend + 1u < end && kinds[uend + 1u] == WF_TOK_IDENT)
                {
                    uend += 2u;
                }
                else if (kinds[uend] == WF_TOK_LBRACKET)
                {
                    uend += 1u;
                    uint32_t bd = 1u;
                    while (uend < end && bd > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LBRACKET) bd += 1u;
                        else if (kinds[uend] == WF_TOK_RBRACKET) bd -= 1u;
                        uend += 1u;
                    }
                }
                else if (kinds[uend] == WF_TOK_LPAREN)
                {
                    uend += 1u;
                    uint32_t pd = 1u;
                    while (uend < end && pd > 0u)
                    {
                        if (kinds[uend] == WF_TOK_LPAREN) pd += 1u;
                        else if (kinds[uend] == WF_TOK_RPAREN) pd -= 1u;
                        uend += 1u;
                    }
                }
                else if (kinds[uend] == WF_TOK_INC || kinds[uend] == WF_TOK_DEC)
                {
                    uend += 1u;
                }
                else break;
            }
        }
        uint32_t str_sz = 0u;
        const uint32_t ety = wf_infer_expr_type_cold(eng, u0, uend, &str_sz);
        sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size(eng, ety));
        p = uend;
    }
    if (out_next != NULL) *out_next = p;
    return sz;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_sizeof_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t* out_next)
{
    const bool is_align = (eng->tile->kind[p] == WF_TOK_KW_ALIGNOF);
    const uint32_t sz = wf_eval_sizeof_size_cold(eng, p, end, is_align, out_next);
    return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)sz);
}

BUSTER_WF_PRESERVE_WARM_OZ
static WfVal wf_emit_unary_op(WfEngine* eng, uint8_t kind, WfVal rhs, uint8_t dst_reg)
{
    const uint32_t raw_rty = wf_val_type(rhs);
    const uint32_t rty = wf_ty_strip_bitfield(raw_rty);
    const uint8_t u_cold = (wf_ty_is_float(rty) || wf_ty_is_i128(rty) || wf_ty_is_ldouble(rty) || wf_ty_is_vector(eng, rty) || wf_ty_is_bitfield(raw_rty)) ? 1u : 0u;
    wf_trace_ev(eng, WF_REV_UNARY, kind, rty, rhs, 0u, u_cold, eng->cur_fn_body_start, 0u);
    if (kind == WF_TOK_AMP)
    {
        if (wf_val_is_stack(rhs))
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, wf_val_disp(rhs)));
        }
        else if (wf_val_is_lval(rhs))
        {
            const int32_t d = wf_val_disp(rhs);
            const uint8_t r = wf_val_reg(rhs);
            if (d != 0) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, r, 0u, 0u, d));
            else if (r != dst_reg) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, r, 0u, 0u, 0));
        }
        else
        {
            const uint8_t r = wf_val_reg(rhs);
            if (r != dst_reg) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, r, 0u, 0u, 0));
            return wf_val_pack(dst_reg, 0u, (rty & BUSTER_WF_TY_ARRAY) != 0u ? ((rty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR) : rty, 0);
        }
        if ((rty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(rty) != 0u)
        {
            return wf_val_pack(dst_reg, 0u, (rty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR, 0);
        }
        return wf_val_pack(dst_reg, 0u, wf_ty_ptr(rty, 0u), 0);
    }
    if (kind == WF_TOK_STAR)
    {
        wf_emit_load_lval(eng, rhs, dst_reg);
        if (wf_ty_is_fnptr(rty) && (rty & 3u) == 3u)
        {
            // Dereferencing a direct function pointer produces a function designator (decays back to the fn address, NEVER loads code bytes!).
            return wf_val_pack(dst_reg, 0u, rty, 0);
        }
        const uint32_t dty = wf_ty_deref_ext(eng, rty);
        const uint32_t fl = (dty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
        return wf_val_pack(dst_reg, fl, dty, 0);
    }
    if (wf_ty_is_i128(rty))
    {
        return wf_emit_i128_unary_cold(eng, kind, rhs, dst_reg);
    }
    if (wf_ty_is_vector(eng, rty))
    {
        return wf_emit_vec_unary_cold(eng, kind, rhs);
    }
    if (kind == WF_TOK_INC || kind == WF_TOK_DEC)
    {
        const uint32_t sz = wf_ty_size_log2(rty);
        const uint32_t rsz = sz < 2u ? 2u : sz;
        const int32_t step = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? (int32_t)wf_type_pointee_size(eng, rty) : 1;
        const uint32_t aop = kind == WF_TOK_INC ? WF_MOP_ADD_RI : WF_MOP_SUB_RI;
        if (!wf_val_is_lval(rhs))
        {
            const uint8_t r = wf_val_reg(rhs);
            if (wf_ty_is_float(rty))
            {
                const bool is_f64 = wf_ty_is_f64(rty);
                if (is_f64) wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
                else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
                wf_emit_fp_arith_cold(eng, kind == WF_TOK_INC ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, r, r, WF_REG_R11);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, r, 0u, 0u, 0u, step));
                if (sz == 0u) wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, r, r, 0u, 0u, 0));
                else if (sz == 1u) wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, r, r, 0u, 0u, 0));
            }
            return wf_val_pack(r, 0u, rty, 0);
        }
        const bool is_stk = wf_val_is_stack(rhs);
        const uint8_t breg = is_stk ? WF_REG_RBP : wf_val_reg(rhs);
        uint8_t vreg = dst_reg;
        if (!is_stk && vreg == breg) vreg = (breg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        wf_emit_load_lval(eng, rhs, vreg);
        if (wf_ty_is_float(rty))
        {
            const bool is_f64 = wf_ty_is_f64(rty);
            if (is_f64) wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
            else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
            wf_emit_fp_arith_cold(eng, kind == WF_TOK_INC ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, vreg, vreg, WF_REG_R11);
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, vreg, 0u, 0u, 0u, step));
            if (sz == 0u) wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, vreg, vreg, 0u, 0u, 0));
            else if (sz == 1u) wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, vreg, vreg, 0u, 0u, 0));
        }
        if (wf_ty_is_bitfield(raw_rty))
        {
            wf_emit_bitfield_store_cold(eng, rhs, vreg);
        }
        else
        {
            uint32_t st_sz = 2u;
            const uint32_t st_op = wf_store_op_for_type(rty, &st_sz);
            wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, vreg, breg, 0u, 0u, wf_val_disp(rhs)));
        }
        if (vreg != dst_reg)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, vreg, 0u, 0u, 0));
        }
        return wf_val_pack(dst_reg, 0u, rty, 0);
    }
    if (wf_ty_is_ldouble(rty))
    {
        if (kind == WF_TOK_MINUS) return wf_emit_ldouble_neg_cold(eng, rhs);
        if (kind == WF_TOK_LNOT)
        {
            const WfVal d = wf_emit_ldouble_cast_cold(eng, rhs, wf_ty_float(true), dst_reg);
            wf_emit_fp_to_bool_cold(eng, true, dst_reg, wf_val_reg(d), true);
            return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        return rhs;
    }
    if (wf_val_is_imm(rhs) && !wf_ty_is_float(rty))
    {
        const int32_t v = wf_val_disp(rhs);
        if (kind == WF_TOK_LNOT) return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), v == 0 ? 1 : 0);
        if (kind == WF_TOK_PLUS) return rhs;
        if (kind == WF_TOK_MINUS || kind == WF_TOK_BITNOT)
        {
            const uint32_t sz = wf_ty_size_log2(rty);
            if (sz < 3u)
            {
                const uint32_t pty = sz < 2u ? wf_ty_scalar(2u, false) : rty;
                const int32_t res = (kind == WF_TOK_MINUS) ? (int32_t)(0u - (uint32_t)v) : ~v;
                return wf_val_pack(0u, BUSTER_WF_VAL_IMM, pty, res);
            }
            const bool is_uns = (rty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u;
            const uint64_t v64 = is_uns ? (uint64_t)(uint32_t)v : (uint64_t)(int64_t)v;
            const uint64_t r64 = (kind == WF_TOK_MINUS) ? (0u - v64) : ~v64;
            if (is_uns ? (r64 <= UINT32_MAX) : ((int64_t)r64 >= INT32_MIN && (int64_t)r64 <= INT32_MAX))
            {
                return wf_val_pack(0u, BUSTER_WF_VAL_IMM, rty, (int32_t)(uint32_t)r64);
            }
            wf_emit_movabs_i64_cold(eng, dst_reg, r64);
            return wf_val_pack(dst_reg, 0u, rty, 0);
        }
    }
    wf_emit_load_lval(eng, rhs, dst_reg);
    if (wf_ty_is_float(rty))
    {
        const bool is_f64 = wf_ty_is_f64(rty);
        if (kind == WF_TOK_MINUS)
        {
            wf_emit_fp_neg_cold(eng, is_f64, dst_reg, dst_reg);
            return wf_val_pack(dst_reg, 0u, rty, 0);
        }
        if (kind == WF_TOK_LNOT)
        {
            wf_emit_fp_to_bool_cold(eng, is_f64, dst_reg, dst_reg, true);
            return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        return wf_val_pack(dst_reg, 0u, rty, 0);
    }
    const uint32_t sz = wf_ty_size_log2(rty);
    const uint32_t rsz = sz < 2u ? 2u : sz;
    if (kind == WF_TOK_MINUS)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, rsz, dst_reg, 0u, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, rty, 0);
    }
    if (kind == WF_TOK_BITNOT)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, dst_reg, 0u, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, rty, 0);
    }
    if (kind == WF_TOK_LNOT)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, dst_reg, dst_reg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_E, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    return wf_val_pack(dst_reg, 0u, rty, 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_assign_agg_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty)
{
    const bool lhs_stack = wf_val_is_stack(lhs);
    const uint8_t lhs_reg = wf_val_reg(lhs);
    if ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        WfVal src = rhs;
        if (kind != WF_TOK_ASSIGN && wf_ty_is_vector(eng, lty))
        {
            uint8_t base_op = WF_TOK_PLUS;
            if (kind == WF_TOK_SUB_ASSIGN) base_op = WF_TOK_MINUS;
            else if (kind == WF_TOK_MUL_ASSIGN) base_op = WF_TOK_STAR;
            else if (kind == WF_TOK_AND_ASSIGN) base_op = WF_TOK_AMP;
            else if (kind == WF_TOK_OR_ASSIGN) base_op = WF_TOK_BITOR;
            else if (kind == WF_TOK_XOR_ASSIGN) base_op = WF_TOK_BITXOR;
            else if (kind == WF_TOK_SHL_ASSIGN) base_op = WF_TOK_SHL;
            else if (kind == WF_TOK_SHR_ASSIGN) base_op = WF_TOK_SHR;
            src = wf_emit_vec_binop_cold(eng, base_op, lhs, rhs);
        }
        const uint32_t ssz = wf_type_byte_size(eng, lty);
        const uint8_t dbase = lhs_stack ? WF_REG_RBP : lhs_reg;
        const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
        wf_emit_rep_movsb_cold(eng, dbase, wf_val_disp(lhs), sbase, wf_val_disp(src), ssz);
        return lhs;
    }
    if (wf_ty_is_ldouble(lty))
    {
        // Converting the right side goes through RAX: a target address there waits in a stack slot.
        const bool keep_rax = !lhs_stack && lhs_reg == WF_REG_RAX && !wf_ty_is_ldouble(wf_val_type(rhs));
        int32_t aslot = 0;
        if (keep_rax)
        {
            eng->fn_next_slot -= 8;
            aslot = eng->fn_next_slot;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, aslot));
        }
        WfVal src = (kind == WF_TOK_ASSIGN) ? rhs : wf_emit_ldouble_binop_cold(eng, kind, lhs, rhs, WF_REG_RAX);
        if (!wf_ty_is_ldouble(wf_val_type(src))) src = wf_emit_ldouble_cast_cold(eng, src, wf_ty_ldouble(), WF_REG_RAX);
        if (keep_rax)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, aslot));
        }
        const uint8_t dbase = lhs_stack ? WF_REG_RBP : lhs_reg;
        const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
        wf_emit_ldouble_copy_cold(eng, dbase, wf_val_disp(lhs), sbase, wf_val_disp(src));
        return lhs;
    }
    return wf_emit_i128_assign_cold(eng, kind, lhs, rhs);
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_assign_fp_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty, uint32_t rty, uint8_t cur_reg, bool lhs_lval, bool lhs_stack, uint8_t lhs_reg)
{
    const uint32_t cty = wf_ty_common(lty, rty);
    const bool is_f64 = wf_ty_is_f64(cty);
    uint8_t r_safe = WF_REG_R11;
    if (r_safe == cur_reg || (lhs_lval && !lhs_stack && r_safe == lhs_reg))
    {
        r_safe = (cur_reg == WF_REG_RCX || lhs_reg == WF_REG_RCX) ? WF_REG_RDX : WF_REG_RCX;
    }
    const WfVal lv = wf_emit_cast_cold(eng, lhs, cty, cur_reg);
    wf_emit_load_lval(eng, lv, cur_reg);
    const WfVal rv = wf_emit_cast_cold(eng, rhs, cty, r_safe);
    wf_emit_load_lval(eng, rv, r_safe);
    wf_emit_fp_arith_cold(eng, kind, is_f64, cur_reg, cur_reg, r_safe);
    if (cty != lty)
    {
        const WfVal back = wf_emit_cast_cold(eng, wf_val_pack(cur_reg, 0u, cty, 0), lty, cur_reg);
        wf_emit_load_lval(eng, back, cur_reg);
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_assign_divmod_cold(WfEngine* eng, uint8_t kind, uint32_t lty, uint32_t rsz, uint8_t cur_reg, uint8_t r_safe)
{
    const uint32_t is_uns = (lty & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;
    uint8_t dreg = r_safe;
    if (dreg == WF_REG_RAX || dreg == WF_REG_RDX)
    {
        dreg = WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dreg, r_safe, 0u, 0u, 0));
    }
    if (cur_reg != WF_REG_RAX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, cur_reg, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_XOR_DIV : WF_MOP_CDQ_IDIV, rsz, 0u, dreg, 0u, 0u, 0));
    const uint8_t qreg = kind == WF_TOK_DIV_ASSIGN ? WF_REG_RAX : WF_REG_RDX;
    if (cur_reg != qreg) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, cur_reg, qreg, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_WARM_OZ
static WfVal wf_emit_assign_op(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    const uint32_t raw_lty = wf_val_type(lhs);
    const uint32_t lty = wf_ty_strip_bitfield(raw_lty);
    const bool lhs_lval = wf_val_is_lval(lhs);
    const bool lhs_stack = wf_val_is_stack(lhs);
    const uint8_t lhs_reg = wf_val_reg(lhs);
#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->trace_on != 0u, 0))
    {
        const bool a_cold = wf_ty_is_bitfield(raw_lty) || wf_ty_is_float(lty) || wf_ty_is_ldouble(lty) || wf_ty_is_i128(lty) ||
                            ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u);
        wf_rec_event_cold(eng, WF_REV_ASSIGN, kind, raw_lty, lhs, rhs, a_cold ? 1u : 0u, eng->cur_fn_body_start, 0u);
    }
#endif

    if (__builtin_expect(((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u) ||
                         wf_ty_is_ldouble(lty) || wf_ty_is_i128(lty), 0))
    {
        return wf_emit_assign_agg_cold(eng, kind, lhs, rhs, lty);
    }

    const uint32_t lsz = wf_ty_size_log2(lty);
    const uint32_t rsz = lsz < 2u ? 2u : lsz;
    const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
    uint8_t val_reg = dst_reg;
    if (lhs_lval && !lhs_stack && lhs_reg == val_reg)
    {
        val_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    }

    if (kind == WF_TOK_ASSIGN)
    {
        const uint8_t target_reg = !lhs_lval ? lhs_reg : val_reg;
        if (wf_ty_is_float(lty) || wf_ty_is_float(rty) || wf_ty_is_ldouble(rty) || wf_ty_is_bool(lty) || wf_ty_is_i128(rty) ||
            (lsz == 3u && wf_ty_size_log2(rty) < 3u))
        {
            const WfVal cv = wf_emit_cast_cold(eng, rhs, lty, target_reg);
            wf_emit_load_lval(eng, cv, target_reg);
        }
        else
        {
            wf_emit_load_lval(eng, rhs, target_reg);
        }
        if (!lhs_lval)
        {
            if (lsz == 0u) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
            else if (lsz == 1u) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
            return wf_val_pack(lhs_reg, 0u, lty, 0);
        }
    }
    else if (__builtin_expect(wf_ty_is_float(lty) || wf_ty_is_float(rty), 0))
    {
        const uint8_t cur_reg = !lhs_lval ? lhs_reg : val_reg;
        wf_emit_assign_fp_cold(eng, kind, lhs, rhs, lty, rty, cur_reg, lhs_lval, lhs_stack, lhs_reg);
        if (!lhs_lval) return wf_val_pack(lhs_reg, 0u, lty, 0);
    }
    else
    {
        const uint8_t cur_reg = !lhs_lval ? lhs_reg : val_reg;
        uint8_t r_safe = (cur_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        if (lhs_lval && !lhs_stack && r_safe == lhs_reg)
        {
            r_safe = (cur_reg == WF_REG_RCX || lhs_reg == WF_REG_RCX) ? WF_REG_RDX : WF_REG_RCX;
        }
        if (lhs_lval) wf_emit_load_lval(eng, lhs, cur_reg);
        const uint8_t iop = wf_cassign_ri_lut[kind & 63u];
        if (wf_val_is_imm(rhs) && iop != 0u)
        {
            int32_t imm = wf_val_disp(rhs);
            if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (kind == WF_TOK_ADD_ASSIGN || kind == WF_TOK_SUB_ASSIGN))
            {
                imm *= (int32_t)wf_type_pointee_size(eng, lty);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(iop, rsz, cur_reg, 0u, 0u, 0u, imm));
        }
        else if (wf_val_is_imm(rhs) && (kind == WF_TOK_SHL_ASSIGN || kind == WF_TOK_SHR_ASSIGN))
        {
            const uint32_t sop = kind == WF_TOK_SHL_ASSIGN ? WF_MOP_SHL_RI : ((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_SHR_RI : WF_MOP_SAR_RI);
            wf_emit_mop_fast(eng, wf_mop_pack(sop, rsz, cur_reg, 0u, 0u, 0u, wf_val_disp(rhs) & 63));
        }
        else
        {
            const uint8_t rop = wf_cassign_rr_lut[kind & 63u];
            if (wf_ty_is_i128(rty))
            {
                (void)wf_emit_i128_cast_cold(eng, rhs, wf_ty_scalar(3u, (rty & BUSTER_WF_TY_UNSIGNED) != 0u), r_safe);
            }
            else
            {
                wf_emit_load_lval(eng, rhs, r_safe);
                if (rsz == 3u && wf_ty_size_log2(rty) < 3u)
                {
                    const WfVal cv = wf_emit_cast_cold(eng, wf_val_pack(r_safe, 0u, rty, 0), wf_ty_scalar(3u, (rty & BUSTER_WF_TY_UNSIGNED) != 0u), r_safe);
                    (void)cv;
                }
            }
            if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (kind == WF_TOK_ADD_ASSIGN || kind == WF_TOK_SUB_ASSIGN))
            {
                const uint32_t scale = wf_type_pointee_size(eng, lty);
                if (scale > 1u)
                {
                    if ((scale & (scale - 1u)) == 0u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, r_safe, 0u, 0u, 0u, (int32_t)__builtin_ctz(scale)));
                    else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, r_safe, 0u, 0u, 0u, (int32_t)scale));
                }
            }
            if (rop != 0u) wf_emit_mop_fast(eng, wf_mop_pack(rop, rsz, cur_reg, r_safe, 0u, 0u, 0));
            else if (kind == WF_TOK_SHL_ASSIGN || kind == WF_TOK_SHR_ASSIGN)
            {
                if (r_safe != WF_REG_RCX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_RCX, r_safe, 0u, 0u, 0));
                const uint32_t sop = kind == WF_TOK_SHL_ASSIGN ? WF_MOP_SHL_CL : ((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_SHR_CL : WF_MOP_SAR_CL);
                wf_emit_mop_fast(eng, wf_mop_pack(sop, rsz, cur_reg, 0u, 0u, 0u, 0));
            }
            else if (kind == WF_TOK_DIV_ASSIGN || kind == WF_TOK_MOD_ASSIGN)
            {
                wf_emit_assign_divmod_cold(eng, kind, lty, rsz, cur_reg, r_safe);
            }
        }
        if (wf_ty_is_bool(lty))
        {
            (void)wf_emit_cast_cold(eng, wf_val_pack(cur_reg, 0u, wf_ty_scalar(2u, false), 0), lty, cur_reg);
        }
        if (!lhs_lval)
        {
            if (lsz == 0u && !wf_ty_is_bool(lty)) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
            else if (lsz == 1u) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
            return wf_val_pack(lhs_reg, 0u, lty, 0);
        }
    }

    if (wf_ty_is_bitfield(raw_lty))
    {
        wf_emit_bitfield_store_cold(eng, lhs, val_reg);
    }
    else
    {
        uint32_t st_sz = 2u;
        const uint32_t st_op = wf_store_op_for_type(lty, &st_sz);
        wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, val_reg, lhs_stack ? WF_REG_RBP : lhs_reg, 0u, 0u, wf_val_disp(lhs)));
        if (lsz == 0u && !wf_ty_is_bool(lty)) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, val_reg, val_reg, 0u, 0u, 0));
        else if (lsz == 1u) wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, val_reg, val_reg, 0u, 0u, 0));
    }
    if (val_reg != dst_reg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, val_reg, 0u, 0u, 0));
    }
    return wf_val_pack(dst_reg, 0u, lty, 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_fp_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty, uint32_t rty, uint8_t dst_reg)
{
    const uint32_t cty = wf_ty_common(lty, rty);
    const bool is_f64 = wf_ty_is_f64(cty);
    const uint8_t r_tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    if ((rhs & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_STACK)) == 0u && wf_val_reg(rhs) == dst_reg &&
        (((lhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u) || wf_val_reg(lhs) != dst_reg))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, r_tmp, wf_val_reg(rhs), 0u, 0u, 0));
        rhs = (rhs & ~UINT64_C(15)) | (uint64_t)r_tmp;
    }
    const WfVal cl = wf_emit_cast_cold(eng, lhs, cty, dst_reg);
    wf_emit_load_lval(eng, cl, dst_reg);
    const WfVal cr = wf_emit_cast_cold(eng, rhs, cty, r_tmp);
    wf_emit_load_lval(eng, cr, r_tmp);
    if ((uint32_t)(kind - WF_TOK_EQ) < 6u)
    {
        wf_emit_fp_cmp_cold(eng, kind, is_f64, dst_reg, dst_reg, r_tmp);
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    wf_emit_fp_arith_cold(eng, kind, is_f64, dst_reg, dst_reg, r_tmp);
    return wf_val_pack(dst_reg, 0u, cty, 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static bool wf_fold_const_binop_cold(uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty, uint32_t rty, WfVal* out_v)
{
    const uint32_t out_ty = (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
                                ? (wf_ty_size_log2(lty) < 2u ? wf_ty_scalar(2u, false) : lty)
                                : wf_ty_common(lty, rty);
    if (wf_ty_size_log2(out_ty) > 2u) return false;
    const bool is_u = (out_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    const int32_t a = wf_val_disp(lhs);
    const int32_t b = wf_val_disp(rhs);
    const uint32_t ua = (uint32_t)a;
    const uint32_t ub = (uint32_t)b;
    int32_t r = 0;
    uint32_t res_ty = out_ty;
    if (kind == WF_TOK_PLUS) r = (int32_t)(ua + ub);
    else if (kind == WF_TOK_MINUS) r = (int32_t)(ua - ub);
    else if (kind == WF_TOK_STAR) r = (int32_t)(ua * ub);
    else if (kind == WF_TOK_BITOR) r = (int32_t)(ua | ub);
    else if (kind == WF_TOK_BITXOR) r = (int32_t)(ua ^ ub);
    else if (kind == WF_TOK_AMP) r = (int32_t)(ua & ub);
    else if (kind == WF_TOK_SHL) r = (int32_t)(ua << (ub & 31u));
    else if (kind == WF_TOK_SHR) r = is_u ? (int32_t)(ua >> (ub & 31u)) : (a >> (b & 31));
    else if (kind == WF_TOK_SLASH && b != 0 && !(a == INT32_MIN && b == -1 && !is_u)) r = is_u ? (int32_t)(ua / ub) : (a / b);
    else if (kind == WF_TOK_PERCENT && b != 0 && !(a == INT32_MIN && b == -1 && !is_u)) r = is_u ? (int32_t)(ua % ub) : (a % b);
    else if (kind == WF_TOK_EQ) { r = (a == b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_NE) { r = (a != b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_LT) { r = is_u ? (ua < ub) : (a < b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_LE) { r = is_u ? (ua <= ub) : (a <= b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_GT) { r = is_u ? (ua > ub) : (a > b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_GE) { r = is_u ? (ua >= ub) : (a >= b); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_LAND) { r = (a != 0 && b != 0); res_ty = wf_ty_scalar(2u, false); }
    else if (kind == WF_TOK_LOR) { r = (a != 0 || b != 0); res_ty = wf_ty_scalar(2u, false); }
    else return false;
    *out_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, res_ty, r);
    return true;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_ptrdiff_cold(WfEngine* eng, uint32_t lty, WfVal rhs, uint8_t dst_reg)
{
    uint8_t src_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    if ((rhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u) src_reg = wf_val_reg(rhs);
    else wf_emit_load_lval(eng, rhs, src_reg);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RR, 3u, dst_reg, src_reg, 0u, 0u, 0));
    const uint32_t scale = wf_type_pointee_size(eng, lty);
    if (scale > 1u)
    {
        if ((scale & (scale - 1u)) == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SAR_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)__builtin_ctz(scale)));
        }
        else
        {
            const uint8_t dreg = WF_REG_R11;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 3u, dreg, 0u, 0u, 0u, (int32_t)scale));
            if (dst_reg != WF_REG_RAX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, dst_reg, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CDQ_IDIV, 3u, 0u, dreg, 0u, 0u, 0));
            if (dst_reg != WF_REG_RAX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        }
    }
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(3u, false), 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_rare_tail_cold(WfEngine* eng, uint8_t kind, uint32_t lty, uint32_t common, uint32_t rsz, uint32_t is_uns, uint8_t dst_reg, uint8_t src_reg)
{
    if (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
    {
        const uint32_t sh_sz = wf_ty_size_log2(lty) < 2u ? 2u : wf_ty_size_log2(lty);
        const bool sh_uns = (lty & BUSTER_WF_TY_UNSIGNED) != 0u;
        if (dst_reg == WF_REG_RCX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, sh_sz, WF_REG_R11, dst_reg, 0u, 0u, 0));
            dst_reg = WF_REG_R11;
        }
        if (src_reg != WF_REG_RCX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_RCX, src_reg, 0u, 0u, 0));
        const uint32_t sop = kind == WF_TOK_SHL ? WF_MOP_SHL_CL : (sh_uns ? WF_MOP_SHR_CL : WF_MOP_SAR_CL);
        wf_emit_mop_fast(eng, wf_mop_pack(sop, sh_sz, dst_reg, 0u, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_size_log2(lty) < 2u ? wf_ty_scalar(2u, false) : lty, 0);
    }
    uint8_t div_reg = src_reg;
    if (div_reg == WF_REG_RAX || div_reg == WF_REG_RDX)
    {
        div_reg = WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, div_reg, src_reg, 0u, 0u, 0));
    }
    if (dst_reg != WF_REG_RAX) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, dst_reg, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_XOR_DIV : WF_MOP_CDQ_IDIV, rsz, 0u, div_reg, 0u, 0u, 0));
    const uint8_t qreg = kind == WF_TOK_SLASH ? WF_REG_RAX : WF_REG_RDX;
    if (dst_reg != qreg) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, qreg, 0u, 0u, 0));
    return wf_val_pack(dst_reg, 0u, common, 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_widen_i64_cold(WfEngine* eng, uint32_t ty, uint8_t dst_reg, uint8_t src_reg);

static inline __attribute__((always_inline)) uint32_t wf_ty_common_int(uint32_t a, uint32_t b)
{
    if (__builtin_expect((a & BUSTER_WF_TY_PTR_MASK) != 0u, 0)) return a;
    if (__builtin_expect((b & BUSTER_WF_TY_PTR_MASK) != 0u, 0)) return b;
    const uint32_t sa = a & 3u;
    const uint32_t sb = b & 3u;
    const uint32_t s = sa > sb ? sa : sb;
    const uint32_t promo = s < 2u ? 2u : s;
    const bool uns = (promo == sa && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                     (promo == sb && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
    return wf_ty_scalar(promo, uns);
}

BUSTER_WF_PRESERVE_COLD
static bool wf_emit_binop_special_cold(
    WfEngine* eng, uint8_t kind, WfVal* lhs_io, WfVal* rhs_io, uint32_t* lty_io, uint32_t* rty_io, uint8_t dst_reg, WfVal* out_v)
{
    WfVal lhs = *lhs_io;
    WfVal rhs = *rhs_io;
    uint32_t lty = *lty_io;
    uint32_t rty = *rty_io;
    if (wf_ty_is_vector(eng, lty) || wf_ty_is_vector(eng, rty))
    {
        *out_v = wf_emit_vec_binop_cold(eng, kind, lhs, rhs);
        return true;
    }
    if (wf_ty_is_ldouble(lty) || wf_ty_is_ldouble(rty))
    {
        *out_v = wf_emit_ldouble_binop_cold(eng, kind, lhs, rhs, dst_reg);
        return true;
    }
    if (wf_ty_is_float(lty) || wf_ty_is_float(rty))
    {
        *out_v = wf_emit_binop_fp_cold(eng, kind, lhs, rhs, lty, rty, dst_reg);
        return true;
    }
    if (wf_ty_is_i128(lty) || wf_ty_is_i128(rty))
    {
        if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && wf_ty_is_i128(rty))
        {
            const uint8_t r_tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
            *rhs_io = wf_emit_i128_cast_cold(eng, rhs, wf_ty_scalar(3u, false), r_tmp);
            *rty_io = wf_ty_scalar(3u, false);
            return false;
        }
        if (wf_ty_is_i128(lty) && (rty & BUSTER_WF_TY_PTR_MASK) != 0u)
        {
            *lhs_io = wf_emit_i128_cast_cold(eng, lhs, wf_ty_scalar(3u, false), dst_reg);
            *lty_io = wf_ty_scalar(3u, false);
            return false;
        }
        if ((kind == WF_TOK_SHL || kind == WF_TOK_SHR) && !wf_ty_is_i128(lty) && wf_ty_is_i128(rty))
        {
            const uint8_t r_tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
            *rhs_io = wf_emit_i128_cast_cold(eng, rhs, wf_ty_scalar(2u, false), r_tmp);
            *rty_io = wf_ty_scalar(2u, false);
            return false;
        }
        *out_v = wf_emit_i128_binop_cold(eng, kind, lhs, rhs, dst_reg);
        return true;
    }
    if ((lhs & rhs & BUSTER_WF_VAL_IMM) != 0u)
    {
        if (wf_fold_const_binop_cold(kind, lhs, rhs, lty, rty, out_v)) return true;
    }
    return false;
}

BUSTER_WF_PRESERVE_WARM
static WfVal wf_emit_binop_slow(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    if (kind >= WF_TOK_ASSIGN && kind <= WF_TOK_SHR_ASSIGN)
    {
        return wf_emit_assign_op(eng, kind, lhs, rhs, dst_reg);
    }

    uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
    uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->trace_on != 0u, 0))
    {
        const bool b_cold = wf_ty_is_vector(eng, lty) || wf_ty_is_vector(eng, rty) ||
                            wf_ty_is_float(lty) || wf_ty_is_float(rty) ||
                            wf_ty_is_ldouble(lty) || wf_ty_is_ldouble(rty) ||
                            wf_ty_is_i128(lty) || wf_ty_is_i128(rty);
        wf_rec_event_cold(eng, WF_REV_BINOP, kind, wf_ty_common(lty, rty), lhs, rhs, b_cold ? 1u : 0u, eng->cur_fn_body_start, 0u);
    }
#endif

    // Single combined rare-type / const-fold guard (replaces 10 sequential checks -> shrinks hot code & L1I!).
    const uint32_t l_sp = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? 0u : (lty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_I128));
    const uint32_t r_sp = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? 0u : (rty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_I128));
    if (__builtin_expect((l_sp | r_sp) != 0u || ((lhs & rhs) & BUSTER_WF_VAL_IMM) != 0u, 0))
    {
        WfVal sp_v = 0u;
        if (wf_emit_binop_special_cold(eng, kind, &lhs, &rhs, &lty, &rty, dst_reg, &sp_v)) return sp_v;
    }

    // Commuted `int + ptr` -> swap in place to `ptr + int`!
    if (__builtin_expect(kind == WF_TOK_PLUS && (lty & BUSTER_WF_TY_PTR_MASK) == 0u && (rty & BUSTER_WF_TY_PTR_MASK) != 0u, 0))
    {
        const WfVal tv = lhs;
        lhs = rhs;
        rhs = tv;
        const uint32_t tt = lty;
        lty = rty;
        rty = tt;
    }

    const uint32_t common = wf_ty_common_int(lty, rty);
    const uint32_t csz = wf_ty_size_log2(common);
    const uint32_t rsz = csz < 2u ? 2u : csz;
    const uint32_t is_uns = (common & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;

    if ((rhs & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_STACK)) == 0u && wf_val_reg(rhs) == dst_reg &&
        (((lhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u) || wf_val_reg(lhs) != dst_reg))
    {
        const uint8_t r_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, r_reg, wf_val_reg(rhs), 0u, 0u, 0));
        rhs = (rhs & ~UINT64_C(15)) | (uint64_t)r_reg;
    }

    wf_emit_load_lval(eng, lhs, dst_reg);
    if (__builtin_expect(rsz == 3u && wf_ty_size_log2(lty) < 3u, 0))
    {
        wf_emit_widen_i64_cold(eng, lty, dst_reg, dst_reg);
    }

    if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u &&
        (kind == WF_TOK_PLUS || kind == WF_TOK_MINUS))
    {
        const uint32_t scale = wf_type_pointee_size(eng, lty);
        if (wf_val_is_imm(rhs))
        {
            const int32_t scaled = wf_val_disp(rhs) * (int32_t)scale;
            wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_PLUS ? WF_MOP_ADD_RI : WF_MOP_SUB_RI, 3u, dst_reg, 0u, 0u, 0u, scaled));
        }
        else
        {
            const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
            wf_emit_load_lval(eng, rhs, tmp);
            if (wf_ty_size_log2(rty) < 3u)
            {
                const bool runs = (rty & BUSTER_WF_TY_UNSIGNED) != 0u;
                if (runs) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, tmp, tmp, 0u, 0u, 0));
                else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, tmp, tmp, 0u, 0u, 0));
            }
            if ((scale & (scale - 1u)) == 0u && scale > 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)__builtin_ctz(scale)));
            }
            else if (scale > 1u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, tmp, 0u, 0u, 0u, (int32_t)scale));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_PLUS ? WF_MOP_ADD_RR : WF_MOP_SUB_RR, 3u, dst_reg, tmp, 0u, 0u, 0));
        }
        const uint32_t res_pty = wf_ty_decay_array(eng, lty);
        return wf_val_pack(dst_reg, 0u, res_pty, 0);
    }

    if (__builtin_expect((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) != 0u && kind == WF_TOK_MINUS, 0))
    {
        return wf_emit_binop_ptrdiff_cold(eng, lty, rhs, dst_reg);
    }

    if (__builtin_expect(kind == WF_TOK_LAND || kind == WF_TOK_LOR, 0))
    {
        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, dst_reg, dst_reg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
        wf_emit_load_lval(eng, rhs, tmp);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, tmp, tmp, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, tmp, 0u, WF_CC_NE, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_LAND ? WF_MOP_AND_RR : WF_MOP_OR_RR, 2u, dst_reg, tmp, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }

    if (wf_val_is_imm(rhs))
    {
        const int32_t imm = wf_val_disp(rhs);
        const uint8_t ri_op = wf_op_ri_lut[kind & 63u];
        if (ri_op != 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(ri_op, rsz, dst_reg, 0u, 0u, 0u, imm));
            return wf_val_pack(dst_reg, 0u, common, 0);
        }
        if (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
        {
            const uint32_t sh_sz = wf_ty_size_log2(lty) < 2u ? 2u : wf_ty_size_log2(lty);
            const bool sh_uns = (lty & BUSTER_WF_TY_UNSIGNED) != 0u;
            const uint32_t sop = kind == WF_TOK_SHL ? WF_MOP_SHL_RI : (sh_uns ? WF_MOP_SHR_RI : WF_MOP_SAR_RI);
            wf_emit_mop_fast(eng, wf_mop_pack(sop, sh_sz, dst_reg, 0u, 0u, 0u, imm & (sh_sz == 3u ? 63 : 31)));
            return wf_val_pack(dst_reg, 0u, wf_ty_size_log2(lty) < 2u ? wf_ty_scalar(2u, false) : lty, 0);
        }
        if (kind == WF_TOK_STAR && imm > 0 && (((uint32_t)imm & ((uint32_t)imm - 1u)) == 0u))
        {
            if (imm > 1) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, rsz, dst_reg, 0u, 0u, 0u, (int32_t)__builtin_ctz((uint32_t)imm)));
            return wf_val_pack(dst_reg, 0u, common, 0);
        }
        if ((uint32_t)(kind - WF_TOK_EQ) < 6u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, rsz, dst_reg, 0u, 0u, 0u, imm));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
            return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, rsz, tmp, 0u, 0u, 0u, imm));
        if (kind == WF_TOK_STAR)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RR, rsz, dst_reg, tmp, 0u, 0u, 0));
            return wf_val_pack(dst_reg, 0u, common, 0);
        }
        return wf_emit_binop_rare_tail_cold(eng, kind, lty, common, rsz, is_uns, dst_reg, tmp);
    }

    const uint8_t mem_op = wf_op_mem_lut[kind & 63u];
    if (wf_val_is_lval(rhs) && mem_op != 0u && wf_ty_size_log2(rty) == rsz &&
        !wf_ty_is_bitfield(wf_val_type(rhs)) && (rty & BUSTER_WF_TY_ARRAY) == 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(mem_op, rsz, dst_reg, wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs), 0u, 0u, wf_val_disp(rhs)));
        if (mem_op == WF_MOP_CMP_MEM)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
            return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
        return wf_val_pack(dst_reg, 0u, common, 0);
    }

    uint8_t src_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    const bool need_r_ext = (rsz == 3u && wf_ty_size_log2(rty) < 3u);
    if (!need_r_ext && (rhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
    {
        src_reg = wf_val_reg(rhs);
    }
    else
    {
        wf_emit_load_lval(eng, rhs, src_reg);
        if (__builtin_expect(need_r_ext, 0))
        {
            wf_emit_widen_i64_cold(eng, rty, src_reg, src_reg);
        }
    }

    const uint8_t rr_op = wf_op_rr_lut[kind & 63u];
    if (rr_op != 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(rr_op, rsz, dst_reg, src_reg, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, common, 0);
    }
    if ((uint32_t)(kind - WF_TOK_EQ) < 6u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RR, rsz, dst_reg, src_reg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    return wf_emit_binop_rare_tail_cold(eng, kind, lty, common, rsz, is_uns, dst_reg, src_reg);
}

static inline __attribute__((always_inline)) void wf_strip_outer_parens(const uint8_t* kinds, const uint8_t* pdepths, uint32_t* start_io, uint32_t* end_io)
{
    uint32_t s = *start_io;
    uint32_t e = *end_io;
    while (s + 2u <= e && kinds[s] == WF_TOK_LPAREN && kinds[e - 1u] == WF_TOK_RPAREN)
    {
        if (kinds[s + 1u] == WF_TOK_LBRACE) break;
        const uint8_t d0 = pdepths[s];
        bool wraps = true;
        for (uint32_t q = s + 1u; q + 1u < e; q += 1u)
        {
            if (pdepths[q] < d0) { wraps = false; break; }
        }
        if (!wraps) break;
        s += 1u;
        e -= 1u;
    }
    *start_io = s;
    *end_io = e;
}

BUSTER_WF_HOT_BE_PM
static WfVal wf_lower_expr_complex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);

BUSTER_WF_HOT_BE_PM
static WfVal wf_lower_expr_short(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);

BUSTER_WF_HOT_BE_PM
static WfVal wf_emit_call_expr(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live);

// Ultra-lean (~1.25 KB) zero-jump-table slen<=3 expression lowerer; tail-calls call or complex!
BUSTER_WF_HOT_BE_PM
static WfVal wf_lower_expr_short(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t slen = end - start;
    if (slen == 3u && kinds[start] <= WF_TOK_FLOAT && kinds[start + 2u] <= WF_TOK_FLOAT)
    {
        const uint8_t op = kinds[start + 1u];
        if (op == WF_TOK_ARROW || op == WF_TOK_DOT)
        {
            const WfVal lv = wf_leaf_val(eng, start, dst_reg);
            const bool is_arr_arrow = (op == WF_TOK_ARROW) && ((wf_val_type(lv) & BUSTER_WF_TY_ARRAY) != 0u);
            const WfVal mf = wf_member_lookup(eng, is_arr_arrow ? wf_val_arrow_struct_id(eng, lv) : wf_val_struct_id(lv), eng->tile->data[start + 2u]);
            wf_trace_ev(eng, WF_REV_MEMBER, op, wf_val_type(mf), lv, mf, wf_ty_is_bitfield(wf_val_type(mf)) ? 1u : 0u, start + 1u, (uint32_t)wf_val_disp(mf));
            if (__builtin_expect(op == WF_TOK_ARROW && !is_arr_arrow, 1))
            {
                uint8_t base_reg = dst_reg;
                if (__builtin_expect((lv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u, 1)) base_reg = wf_val_reg(lv);
                else wf_emit_load_lval_slow(eng, lv, dst_reg);
                return mf | (uint64_t)base_reg;
            }
            if (is_arr_arrow && !wf_val_is_lval(lv))
            {
                return mf | (uint64_t)wf_val_reg(lv);
            }
            const uint8_t base_reg = wf_val_is_stack(lv) ? WF_REG_RBP : wf_val_reg(lv);
            const uint64_t fl = wf_val_is_stack(lv) ? (uint64_t)BUSTER_WF_VAL_STACK : 0u;
            return (mf | (uint64_t)base_reg | fl) + (lv & UINT64_C(0xffffffff00000000));
        }
        if ((uint32_t)(op - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST))
        {
            if (__builtin_expect(op == WF_TOK_LAND || op == WF_TOK_LOR, 0))
            {
                return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
            }
            const WfVal lv = wf_leaf_val(eng, start, dst_reg);
            uint32_t lm = outer_live | (UINT32_C(1) << dst_reg);
            const WfVal rv = wf_leaf_val(eng, start + 2u, wf_alloc_tree_reg(&lm));
            if (op <= WF_TOK_SHR_ASSIGN) return wf_emit_assign_op(eng, op, lv, rv, dst_reg);
            if (__builtin_expect((uint32_t)(op - WF_TOK_BITOR) <= (uint32_t)(WF_TOK_STAR - WF_TOK_BITOR), 1))
            {
                const uint32_t lv_lo = (uint32_t)lv;
                const uint32_t rv_lo = (uint32_t)rv;
                const uint32_t op_idx = (uint32_t)op - WF_TOK_BITOR;
                const uint32_t rv_op_sz = wf_binop_op64[op_idx | (rv_lo & 0x30u)];
                const uint32_t lv_ty = lv_lo >> 8;
                const uint32_t rv_ty = rv_lo >> 8;
                const bool sz_ok = (((lv_ty ^ rv_ty) & 1u) == 0u) ||
                                   ((lv_ty & 1u) != 0u && rv_ty == 2u && (rv_lo & BUSTER_WF_VAL_IMM) != 0u);
                if (__builtin_expect((((lv_ty & ~5u) ^ 2u) | ((rv_ty & ~5u) ^ 2u) | (rv_op_sz >> 8)) == 0u &&
                                     sz_ok &&
                                     ((lv_lo & rv_lo) & BUSTER_WF_VAL_IMM) == 0u &&
                                     ((rv_lo & 0x6fu) != (uint32_t)dst_reg), 1))
                {
                    uint32_t mc = eng->mop_count;
                    const uint32_t sz_bit = (lv_ty & 1u) << 6;
                    const uint32_t is_uns_shr = (op_idx == 10u && (lv_ty & 4u) != 0u) ? 1u : 0u;
                    const uint32_t dst_sh8 = (uint32_t)dst_reg << 8;
                    const uint64_t lv6 = (uint64_t)(lv_lo & 63u);
                    wf_store_mop32(eng, mc, wf_lv_base_mop[lv6] | sz_bit | dst_sh8, (uint32_t)(lv >> 32));
                    mc += (uint32_t)(lv6 != (uint64_t)dst_reg);
                    wf_store_mop32(eng, mc++, (rv_op_sz - is_uns_shr) | sz_bit | dst_sh8 | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                    eng->mop_count = mc;
                    const uint32_t res_ty = (op_idx == 9u || op_idx == 10u) ? lv_ty : (lv_ty | rv_ty);
                    wf_trace_ev(eng, WF_REV_BINOP, op, res_ty, lv, rv, 0u, start + 1u, 0u);
                    return (uint64_t)dst_reg | ((uint64_t)res_ty << 8);
                }
            }
            return wf_emit_binop_slow(eng, op, lv, rv, dst_reg);
        }
    }
    if (slen == 3u && kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_LPAREN && kinds[start + 2u] == WF_TOK_RPAREN)
    {
        return wf_emit_call_expr(eng, start, end, dst_reg, outer_live);
    }
    if (slen == 2u)
    {
        if (kinds[start + 1u] <= WF_TOK_FLOAT)
        {
            const uint8_t op = kinds[start];
            if (op < 64u && wf_unary_cand_lut[op] != 0u)
            {
                return wf_emit_unary_op(eng, op, wf_leaf_val(eng, start + 1u, dst_reg), dst_reg);
            }
        }
        if (kinds[start] <= WF_TOK_STR && (kinds[start + 1u] == WF_TOK_INC || kinds[start + 1u] == WF_TOK_DEC))
        {
            return wf_emit_post_incdec_cold(eng, wf_leaf_val(eng, start, dst_reg), kinds[start + 1u] == WF_TOK_INC, dst_reg);
        }
    }
    if (slen == 1u)
    {
        return wf_leaf_val(eng, start, dst_reg);
    }
    if (kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
    {
        return wf_emit_call_expr(eng, start, end, dst_reg, outer_live);
    }
    return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
}

// Expanded macros often repeat long arithmetic expressions. Reuse emitted
// micro-ops only while both the token tile and the encoding ring are live.
// The hash selects a candidate. Compare every kind and operand, including
// the current register, stack slot, type or enum value of each identifier.
BUSTER_WF_WARM
static WfVal wf_lower_long_expr(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg)
{
    const WfTile* const tile = eng->tile;
    const uint32_t len = end - start;
    const uint32_t mc = eng->mop_count;
    if (len > 256u || mc >= BUSTER_WF_MOP_FLUSH_AT || tile == eng->lazy_tile ||
        eng->expr_depth >= BUSTER_WF_MAX_EXPR_DEPTH) goto fallback;
#if BUSTER_WF_ENABLE_TRACE
    if (eng->trace_on) goto fallback;
#endif

    // A tile with frequent replacements and no hits pays for two scans
    // of every distinct expression. Stop probing until the next tile.
    if (eng->int_expr_misses >= 8u) goto fallback;

    // Accept only binary arithmetic on identifiers and INTs, with optional parentheses.
    // After '(' or an operator require an operand or '('. This excludes
    // calls, unary address/dereference, casts, assignments and control flow.
    uint64_t id_mask[4];
    uint64_t operand_mask[4];
    uint64_t need_atom = 1u;
    __m512i sum = _mm512_setzero_si512();
    for (uint32_t i = 0u; i < len; i += 64u)
    {
        const uint64_t live = len - i >= 64u ? UINT64_MAX : (UINT64_C(1) << (len - i)) - 1u;
        const __m512i v = _mm512_loadu_si512((const void*)(tile->kind + start + i));
        const uint64_t ids = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(WF_TOK_IDENT));
        const uint64_t ints = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(WF_TOK_INT));
        const uint64_t lp = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(WF_TOK_LPAREN));
        const uint64_t rp = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(WF_TOK_RPAREN));
        const uint64_t op = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8(WF_TOK_BITOR)),
                                                    _mm512_set1_epi8(WF_TOK_AMP - WF_TOK_BITOR)) |
                            _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8(WF_TOK_SHL)),
                                                    _mm512_set1_epi8(WF_TOK_STAR - WF_TOK_SHL));
        const uint64_t after = lp | op;
        if (((ids | ints | lp | rp | op) & live) != live ||
            ((((after << 1) | need_atom) ^ (ids | ints | lp)) & live) != 0u) goto fallback;
        need_atom = (after >> (len - i >= 64u ? 63u : len - i - 1u)) & 1u;
        id_mask[i >> 6] = ids & live;
        const uint64_t operands = (ids | ints) & live;
        operand_mask[i >> 6] = operands;
        for (uint32_t j = 0u; j < 64u; j += 16u)
        {
            sum = _mm512_add_epi32(sum, _mm512_maskz_loadu_epi32((__mmask16)(operands >> j), tile->data + start + i + j));
        }
    }

    if (need_atom != 0u) goto fallback;
    const uint32_t hash = (uint32_t)_mm512_reduce_add_epi32(sum) + len;
    const uint32_t slot = (hash * 0x9e3779b9u) >> 27;
    WfIntExpr* const entry = &eng->int_expr[slot];
    const uint32_t gen = eng->flush_gen;
    const bool occupied = (eng->int_expr_valid & (1u << slot)) != 0u && entry->gen == gen;
    if (occupied &&
        entry->len == len && entry->dst == dst_reg && entry->first + entry->count <= mc &&
        memcmp(tile->kind + start, tile->kind + entry->start, len) == 0)
    {
        for (uint32_t i = 0u; i < entry->nids; i += 1u)
        {
            if (eng->binds[entry->ids[i]] != entry->bindings[i]) goto miss;
        }
        for (uint32_t i = 0u; i < len; i += 16u)
        {
            const __mmask16 m = (__mmask16)(operand_mask[i >> 6] >> (i & 63u));
            const __m512i a = _mm512_loadu_si512((const void*)(tile->data + entry->start + i));
            const __m512i b = _mm512_loadu_si512((const void*)(tile->data + start + i));
            if (_mm512_mask_cmpneq_epi32_mask(m, a, b)) goto miss;
        }
        memcpy(eng->mops + mc, eng->mops + entry->first, entry->count * sizeof(uint64_t));
        eng->mop_count = mc + entry->count;
        eng->int_expr_misses = 0u;
        return entry->result;
    }

miss:
    eng->int_expr_valid &= ~(1u << slot);
    uint32_t nids = 0u;
    for (uint32_t i = 0u; i < len; i += 64u)
    {
        uint64_t ids = id_mask[i >> 6];
        while (ids != 0u)
        {
            const uint32_t id = tile->data[start + i + (uint32_t)__builtin_ctzll(ids)];
            ids &= ids - 1u;
            uint32_t j = 0u;
            while (j < nids && id != entry->ids[j]) j += 1u;
            if (j == nids)
            {
                const WfBind b = eng->binds[id];
                if (nids == 4u || !wf_bind_is_fast(b) || (wf_val_type(b) & ~5u) != 2u) goto fallback;
                entry->ids[nids] = id;
                entry->bindings[nids++] = b;
            }
        }
    }

    // A spill allocates frame storage and a flush recycles the ring. Neither
    // can be replayed by copying the arithmetic micro-ops alone.
    const int32_t frame = eng->fn_next_slot;
    const WfVal val = wf_lower_expr_complex(eng, start, end, dst_reg, 0u);
    if (eng->fn_next_slot == frame && eng->flush_gen == gen && eng->mop_count >= mc && !eng->failed)
    {
        eng->int_expr_misses += (uint32_t)occupied;
        entry->nids = (uint8_t)nids;
        entry->len = (uint16_t)len;
        entry->start = start;
        entry->dst = dst_reg;
        entry->result = val;
        entry->first = (uint16_t)mc;
        entry->count = (uint16_t)(eng->mop_count - mc);
        entry->gen = gen;
        eng->int_expr_valid |= 1u << slot;
    }
    return val;
fallback:
    return wf_lower_expr_complex(eng, start, end, dst_reg, 0u);
}

// Direct inline dispatch: slen==1 leaf inline, slen<=3 short, else call/complex!
static inline __attribute__((always_inline)) WfVal wf_lower_expr_slice_ex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    const uint32_t slen = end - start;
    if (slen == 1u)
    {
        return wf_leaf_val(eng, start, dst_reg);
    }
    if (slen <= 3u)
    {
        return wf_lower_expr_short(eng, start, end, dst_reg, outer_live);
    }
    const uint8_t* const kinds = eng->tile->kind;
    if (kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
    {
        return wf_emit_call_expr(eng, start, end, dst_reg, outer_live);
    }
    if (__builtin_expect(slen >= 48u && outer_live == 0u, 0)) return wf_lower_long_expr(eng, start, end, dst_reg);
    return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
}

static inline __attribute__((always_inline)) WfVal wf_lower_expr_slice(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg)
{
    return wf_lower_expr_slice_ex(eng, start, end, dst_reg, 0u);
}

// Compact dispatch without inlined wf_leaf_val/wf_leaf_slow for sites where slen==1 INT is already handled or rare.
static inline __attribute__((always_inline)) WfVal wf_lower_expr_noleaf(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg)
{
    const uint32_t slen = end - start;
    if (slen <= 3u)
    {
        return wf_lower_expr_short(eng, start, end, dst_reg, 0u);
    }
    const uint8_t* const kinds = eng->tile->kind;
    if (kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
    {
        return wf_emit_call_expr(eng, start, end, dst_reg, 0u);
    }
    if (__builtin_expect(slen >= 48u, 0)) return wf_lower_long_expr(eng, start, end, dst_reg);
    return wf_lower_expr_complex(eng, start, end, dst_reg, 0u);
}

static inline __attribute__((always_inline)) WfVal wf_lower_expr_noleaf_store(WfEngine* eng, uint32_t start, uint32_t end)
{
    const uint32_t slen = end - start;
    if (slen <= 3u)
    {
        return wf_lower_expr_short(eng, start, end, WF_REG_RAX, 0u);
    }
    const uint8_t* const kinds = eng->tile->kind;
    if (kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
    {
        return wf_emit_call_expr(eng, start, end, WF_REG_RAX, 0u);
    }
    if (__builtin_expect(slen >= 48u, 0)) return wf_lower_long_expr(eng, start, end, WF_REG_R8);
    return wf_lower_expr_complex(eng, start, end, WF_REG_R8, 0u);
}

BUSTER_WF_PRESERVE_WARM
static uint32_t wf_intern_undef_sym_cold(WfEngine* eng, uint32_t fid)
{
    const uint32_t sym_idx = wf_add_sym_id(eng, fid, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
    wf_set_ident_sym_idx(eng, fid, sym_idx);
    return sym_idx;
}

BUSTER_WF_WARM
static void wf_emit_call_args_push_cold(WfEngine* eng, const uint32_t* arg_s, const uint32_t* arg_e, uint32_t nargs, uint32_t sig_idx, uint32_t p64_mask)
{
    const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
    for (uint32_t a = 0u; a < nargs; a += 1u)
    {
        WfVal av = wf_lower_expr_short(eng, arg_s[a], arg_e[a], WF_REG_RAX, 0u);
        const uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
        const bool need_widen = ((p64_mask >> a) & 1u) != 0u && wf_ty_size_log2(aty) < 3u;
        if (__builtin_expect(need_widen || wf_ty_is_float(aty) || wf_ty_is_ldouble(aty) || wf_ty_is_i128(aty), 0))
        {
            const uint32_t pty = (sig != NULL && a < sig->nparams)
                                     ? sig->param_types[a]
                                     : wf_ty_scalar(need_widen ? 3u : 2u, false);
            av = wf_emit_cast_cold(eng, av, pty, WF_REG_RAX);
        }
        wf_emit_load_lval(eng, av, WF_REG_RAX);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, WF_REG_RAX, 0u, 0u, 0u, 0));
    }
    for (int a = (int)nargs - 1; a >= 0; a -= 1)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, wf_arg_regs[a], 0u, 0u, 0u, 0));
    }
}

BUSTER_WF_PRESERVE_WARM
static void wf_call_save_regs_cold(WfEngine* eng, uint32_t save_mask)
{
    uint32_t sb = save_mask;
    uint32_t nsaved = 0u;
    while (sb != 0u)
    {
        const uint8_t sr = (uint8_t)__builtin_ctz(sb);
        sb &= sb - 1u;
        nsaved += 1u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_PUSH_R, 3u, sr, 0u, 0u, 0u, 0));
    }
    if ((nsaved & 1u) != 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 8));
    }
}

BUSTER_WF_PRESERVE_WARM
static void wf_call_restore_regs_cold(WfEngine* eng, uint32_t save_mask)
{
    if ((__builtin_popcount(save_mask) & 1) != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RI, 3u, WF_REG_RSP, 0u, 0u, 0u, 8));
    }
    uint32_t rb = save_mask;
    while (rb != 0u)
    {
        const uint8_t sr = (uint8_t)(31u - (uint32_t)__builtin_clz(rb));
        rb &= ~(UINT32_C(1) << sr);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_POP_R, 3u, sr, 0u, 0u, 0u, 0));
    }
}

BUSTER_WF_PRESERVE_WARM
static WfVal wf_emit_call_dispatch_cold(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live, WfBind fb0)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const pdepths = tile->paren_depth;
    if (end - start > 3u)
    {
        const uint8_t base_pd = pdepths[start];
        const uint32_t q = wf_find_rparen_p0(tile, start + 2u, end, (uint8_t)(base_pd + 1u));
        if (q < end - 1u)
        {
            return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
        }
    }
    const uint32_t bk = wf_bind_sym_kind(fb0);
    const bool is_indirect = (bk != WF_SYM_FUNC && bk != WF_SYM_NONE);
    if (is_indirect)
    {
        const WfVal cv = wf_bind_is_fast(fb0) ? fb0 : wf_leaf_slow(eng, start, WF_REG_RAX);
        return wf_emit_call_full_cold(eng, 0u, start + 1u, end - 1u, dst_reg, outer_live, cv, true);
    }
    const uint32_t fid = tile->data[start];
    if (__builtin_expect(bk == WF_SYM_FUNC && eng->fn_proto_idx[fid] != 0u, 1))
    {
        wf_materialize_fn_proto_cold(eng, fid);
        const WfBind fb1 = eng->binds[fid];
        if (wf_bind_sym_kind(fb1) == WF_SYM_FUNC && ((fb1 >> 32) & 1u) == 0u)
        {
            return wf_emit_call_expr(eng, start, end, dst_reg, outer_live);
        }
    }
    return wf_emit_call_full_cold(eng, fid, start + 1u, end - 1u, dst_reg, outer_live, 0u, false);
}

// Single-pass comma_mask SysV x86-64 call emitter (zero token-by-token scan, zero canary, OpCache-compact)!
BUSTER_WF_PRESERVE_COLD
static void wf_emit_call_arg_coerce_cold(WfEngine* eng, WfVal av, uint32_t arg_idx, uint32_t sig_idx, uint32_t p64_mask, uint8_t areg)
{
    const uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
    const bool need_widen = ((p64_mask >> arg_idx) & 1u) != 0u && wf_ty_size_log2(aty) < 3u;
    if (__builtin_expect(need_widen || wf_ty_is_float(aty) || wf_ty_is_ldouble(aty) || wf_ty_is_i128(aty), 0))
    {
        const uint32_t pty = (sig_idx != 0u && sig_idx <= eng->fn_sig_count && arg_idx < eng->fn_sigs[sig_idx].nparams)
                                 ? eng->fn_sigs[sig_idx].param_types[arg_idx]
                                 : wf_ty_scalar(need_widen ? 3u : 2u, false);
        av = wf_emit_cast_cold(eng, av, pty, areg);
    }
    wf_emit_load_lval(eng, av, areg);
}

BUSTER_WF_HOT_BE_PM
static WfVal wf_emit_call_expr(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t fid = datas[start];
    const WfBind fb = eng->binds[fid];

    if (__builtin_expect(wf_bind_sym_kind(fb) != WF_SYM_FUNC || ((fb >> 32) & 1u) != 0u, 0))
    {
        return wf_emit_call_dispatch_cold(eng, start, end, dst_reg, outer_live, fb);
    }

    // One window covers most calls, even when they straddle a mask word.
    // The depths include the current token. A ')' below the argument depth
    // terminates this call, so f(a) + g(b) belongs to the expression parser.
    const uint32_t arg_end = end - 1u;
    uint32_t astart = start + 2u;
    const uint32_t span = arg_end - astart;
    uint32_t arg_s[8] __attribute__((aligned(32)));
    uint32_t arg_e[8] __attribute__((aligned(32)));
    uint32_t nargs = 0u;
    uint32_t nnl = 0u;
    uint32_t nl_a = 0u;
    if (__builtin_expect(span < 64u, 1))
    {
        const uint64_t stop = UINT64_C(1) << span;
        const __mmask64 interior = stop - 1u;
        const __m512i k = _mm512_loadu_si512(tile->kind + astart);
        const __m512i pd = _mm512_loadu_si512(pdepths + astart);
        const __m512i arg_pd = _mm512_set1_epi8((char)(pdepths[start] + 1u));
        const __mmask64 close = _mm512_mask_cmpeq_epi8_mask(interior, k, _mm512_set1_epi8(WF_TOK_RPAREN));
        if (__builtin_expect(_mm512_mask_cmplt_epu8_mask(close, pd, arg_pd) != 0u, 0))
        {
            return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
        }
        const __m512i bd = _mm512_loadu_si512(tile->brace_depth + astart);
        const __m512i arg_bd = _mm512_set1_epi8((char)tile->brace_depth[start]);
        const __mmask64 comma = _mm512_mask_cmpeq_epi8_mask(interior, k, _mm512_set1_epi8(WF_TOK_COMMA));
        const uint64_t cuts = _mm512_mask_cmpeq_epi8_mask(_mm512_mask_cmpeq_epi8_mask(comma, pd, arg_pd), bd, arg_bd);
        const uint64_t ends = cuts | (span != 0u ? stop : 0u);
        nargs = (uint32_t)__builtin_popcountll(ends);
        if (__builtin_expect(nargs > 6u, 0))
        {
            return wf_emit_call_full_cold(eng, fid, start + 1u, arg_end, dst_reg, outer_live, 0u, false);
        }
        // Compress positions, then shift the ends by one lane to get starts.
        const __m512i positions = _mm512_load_si512(wf_iota64);
        const __m128i e = _mm512_castsi512_si128(_mm512_maskz_compress_epi8(ends, positions));
        const __m128i s = _mm_slli_si128(_mm_add_epi8(e, _mm_set1_epi8(1)), 1);
        const __m256i base = _mm256_set1_epi32((int)astart);
        _mm256_store_si256((__m256i*)arg_s, _mm256_add_epi32(base, _mm256_cvtepu8_epi32(s)));
        _mm256_store_si256((__m256i*)arg_e, _mm256_add_epi32(base, _mm256_cvtepu8_epi32(e)));
        const uint32_t multi = _mm_cmpgt_epi8_mask(e, _mm_add_epi8(s, _mm_set1_epi8(1)));
        nnl = (uint32_t)__builtin_popcount(multi);
        nl_a = (uint32_t)_tzcnt_u32(multi);
    }
    else
    {
        // Authoritative whole-call check (e.g., rejects `f(a) + g(b)` back to shunting-yard).
        if (__builtin_expect(end - start > 3u, 1))
        {
            const uint8_t base_pd = pdepths[start];
            const uint32_t q = wf_find_rparen_p0(tile, start + 2u, end, (uint8_t)(base_pd + 1u));
            if (__builtin_expect(q != end - 1u, 0))
            {
                return wf_lower_expr_complex(eng, start, end, dst_reg, outer_live);
            }
        }
        if (astart < arg_end)
        {
            const uint8_t* const bdepths = tile->brace_depth;
            const uint8_t arg_pd = (uint8_t)(pdepths[start] + 1u);
            const uint8_t arg_bd = bdepths[start];
            const uint64_t* const cmask = arg_pd == 1u ? tile->comma_p1_mask : tile->comma_mask;
            const uint32_t end_w = (arg_end + 63u) >> 6;
            uint32_t w = astart >> 6;
            uint64_t bits = cmask[w] & (~UINT64_C(0) << (astart & 63u));
            for (;;)
            {
                while (bits != 0u)
                {
                    const uint32_t cm = (w << 6) + (uint32_t)__builtin_ctzll(bits);
                    if (cm >= arg_end || nargs >= 6u) goto wf_call_args_done;
                    if (__builtin_expect((arg_pd == 1u || pdepths[cm] == arg_pd) && bdepths[cm] == arg_bd, 1))
                    {
                        arg_s[nargs] = astart;
                        arg_e[nargs] = cm;
                        if (cm - astart > 1u)
                        {
                            nl_a = nargs;
                            nnl += 1u;
                        }
                        nargs += 1u;
                        astart = cm + 1u;
                    }
                    bits &= bits - 1u;
                }
                w += 1u;
                if (w >= end_w) break;
                bits = cmask[w];
            }
        wf_call_args_done:
            if (__builtin_expect(astart < arg_end && nargs >= 6u, 0))
            {
                return wf_emit_call_full_cold(eng, fid, start + 1u, arg_end, dst_reg, outer_live, 0u, false);
            }
            if (astart < arg_end)
            {
                arg_s[nargs] = astart;
                arg_e[nargs] = arg_end;
                if (arg_end - astart > 1u)
                {
                    nl_a = nargs;
                    nnl += 1u;
                }
                nargs += 1u;
            }
        }
    }

    const uint32_t save_mask = outer_live & ~(UINT32_C(1) << dst_reg);
    if (__builtin_expect(save_mask != 0u, 0))
    {
        wf_call_save_regs_cold(eng, save_mask);
    }

    const uint32_t sig_idx = wf_bind_fn_sig(fb);
    const uint32_t p64_mask = wf_bind_fn_p64_mask(fb);
    if (nargs != 0u)
    {
        if (__builtin_expect(nnl <= 1u, 1))
        {
            if (nnl == 1u)
            {
                const uint8_t areg = wf_arg_regs[nl_a];
                const WfVal av = wf_lower_expr_noleaf(eng, arg_s[nl_a], arg_e[nl_a], areg);
                const uint32_t aty = wf_val_type(av);
                const bool slow_a = (((p64_mask >> nl_a) & 1u) != 0u && wf_ty_size_log2(aty) < 3u) ||
                                    wf_ty_is_bitfield(aty) || wf_ty_is_float(aty) || wf_ty_is_ldouble(aty) || wf_ty_is_i128(aty);
                if (__builtin_expect(slow_a, 0))
                {
                    wf_emit_call_arg_coerce_cold(eng, av, nl_a, sig_idx, p64_mask, areg);
                }
                else
                {
                    wf_emit_load_lval(eng, av, areg);
                }
            }
            const uint8_t* const kinds = tile->kind;
            const WfBind* const binds = eng->binds;
            uint32_t mc = eng->mop_count;
#pragma clang loop vectorize(disable) unroll(disable)
            for (uint32_t a = 0u; a < nargs; a += 1u)
            {
                const uint32_t as = arg_s[a];
                if (arg_e[a] - as == 1u)
                {
                    const uint8_t areg = wf_arg_regs[a];
                    const uint8_t ak = kinds[as];
                    const uint32_t ad = datas[as];
                    if (ak == WF_TOK_INT)
                    {
                        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RI32, 2u, areg, 0u, 0u, 0u, (int32_t)ad));
                    }
                    else if (__builtin_expect(ak == WF_TOK_IDENT, 1))
                    {
                        const WfBind ab = binds[ad];
                        if (__builtin_expect(wf_bind_is_fast(ab), 1))
                        {
                            const uint32_t ab_lo = (uint32_t)ab;
                            const uint32_t aty = ab_lo >> 8;
                            const bool is_ptr = (aty & BUSTER_WF_TY_PTR_MASK) != 0u && (aty & BUSTER_WF_TY_ARRAY) == 0u;
                            const bool is_i64 = (aty & ~BUSTER_WF_TY_UNSIGNED) == 3u;
                            const bool is_i32 = (aty & ~BUSTER_WF_TY_UNSIGNED) == 2u && ((p64_mask >> a) & 1u) == 0u;
                            const uint32_t is64 = (uint32_t)(is_ptr || is_i64);
                            if (__builtin_expect((is64 != 0u && (ab_lo & BUSTER_WF_VAL_IMM) == 0u) || is_i32, 1))
                            {
                                wf_store_mop32(eng, mc, wf_lv_base_mop[ab_lo & 63u] | (is64 << 6) | ((uint32_t)areg << 8), (uint32_t)(ab >> 32));
                                mc += (uint32_t)((ab_lo & 0x3fu) != (uint32_t)areg);
                            }
                            else
                            {
                                eng->mop_count = mc;
                                wf_emit_call_arg_coerce_cold(eng, ab, a, sig_idx, p64_mask, areg);
                                mc = eng->mop_count;
                            }
                        }
                        else
                        {
                            eng->mop_count = mc;
                            wf_emit_call_arg_coerce_cold(eng, wf_leaf_slow(eng, as, areg), a, sig_idx, p64_mask, areg);
                            mc = eng->mop_count;
                        }
                    }
                    else
                    {
                        eng->mop_count = mc;
                        wf_emit_call_arg_coerce_cold(eng, wf_leaf_slow(eng, as, areg), a, sig_idx, p64_mask, areg);
                        mc = eng->mop_count;
                    }
                }
            }
            eng->mop_count = mc;
        }
        else
        {
            wf_emit_call_args_push_cold(eng, arg_s, arg_e, nargs, sig_idx, p64_mask);
        }
    }

    uint32_t sym_idx = eng->ident_sym_idx[fid];
    if (__builtin_expect(sym_idx == 0u, 0))
    {
        sym_idx = wf_intern_undef_sym_cold(eng, fid);
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
    const uint32_t rty = wf_val_type(fb);
#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->trace_on != 0u, 0))
    {
        wf_rec_event_cold(eng, WF_REV_CALL, WF_TOK_LPAREN, rty, 0u, 0u, 2u, start + 1u, nargs);
        if (eng->census != NULL) wf_census_call_args_cold(eng, arg_s, arg_e, nargs);
    }
#endif
    uint8_t out_r = WF_REG_RAX;
    if (dst_reg != WF_REG_RAX)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
        out_r = dst_reg;
    }
    if (__builtin_expect(save_mask != 0u, 0))
    {
        wf_call_restore_regs_cold(eng, save_mask);
    }
    return wf_val_pack(out_r, 0u, rty, 0);
}

// Depth-indexed scratch register stack padded to 32 entries with WF_REG_RAX (0) -> zero bounds branch!
static const uint8_t wf_sreg[32] __attribute__((aligned(32))) = {
    WF_REG_R8, WF_REG_R9, WF_REG_R10, WF_REG_RSI, WF_REG_RDI, WF_REG_RDX, WF_REG_RCX, WF_REG_RAX,
};

// Cold spill helper when expression stack depth >= 5: spills volatile scratch-reg operands to an rbp slot so
// deeper subexpressions (divisions clobbering RDX, shifts clobbering RCX, or depth >= 7 reusing RAX) never clobber LHS!
BUSTER_WF_PRESERVE_COLD
static WfVal wf_spill_vtop_cold(WfEngine* eng, WfVal v, uint32_t push_op)
{
    if (wf_val_is_imm(v) || wf_val_is_stack(v)) return v;
    const uint8_t reg = wf_val_reg(v);
    if (((UINT32_C(0x0fc7) >> reg) & 1u) == 0u) return v;
    const uint8_t op = (uint8_t)((push_op >> 9) & 0x3fu);
    const bool is_assign = (push_op != 0u) && ((push_op & 0x100u) == 0u) && (op >= WF_TOK_ASSIGN && op <= WF_TOK_SHR_ASSIGN);
    if (is_assign && wf_val_is_lval(v)) return v;

    const uint32_t ty = wf_val_type(v);
    if (wf_ty_is_i128(ty) || wf_ty_is_ldouble(ty))
    {
        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
        eng->fn_next_slot -= 16;
        const int32_t slot = eng->fn_next_slot;
        const int32_t disp = wf_val_disp(v);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, reg, 0u, 0u, disp));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, reg, 0u, 0u, disp + 8));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, slot + 8));
        return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
    }
    if ((ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        return v;
    }

    eng->fn_next_slot -= 8;
    const int32_t slot = eng->fn_next_slot;
    uint32_t sty = ty;
    if (wf_ty_is_bitfield(ty))
    {
        sty = wf_ty_strip_bitfield(ty);
    }
    else if ((ty & BUSTER_WF_TY_ARRAY) != 0u)
    {
        sty = wf_ty_decay_array(eng, ty);
    }

    uint8_t src_r = reg;
    if (wf_val_is_lval(v))
    {
        wf_emit_load_lval(eng, v, WF_REG_R11);
        src_r = WF_REG_R11;
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, src_r, WF_REG_RBP, 0u, 0u, slot));
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, sty, slot);
}

typedef struct WfExprRes WfExprRes;
struct WfExprRes
{
    WfVal v;
    uint32_t next_p; // bit 31 set => ret_now in wf_expr_call_cold
};

BUSTER_WF_PRESERVE_WARM
static void wf_flush_mops_cold(WfEngine* eng)
{
    wf_maybe_flush_mops(eng);
}

BUSTER_WF_PRESERVE_COLD
static void wf_init_local_mem_cold(WfEngine* eng, int32_t base_slot, uint32_t ty, uint32_t* pos_io, uint32_t limit);

// Parses C17 abstract type-name `(Type)` (including `T (*)[N]`, `T (*)(...)`, `T[N][M]`) and returns cp+1 after `)`, else 0.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_parse_type_name_cold(WfEngine* eng, uint32_t cp, uint32_t end, uint32_t* out_ty)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t cty = 0u;
    if (!wf_parse_type(eng, &cp, end, &cty, NULL, NULL, NULL)) return 0u;
    if (cp < end && kinds[cp] == WF_TOK_LPAREN)
    {
        if (cp + 1u < end && kinds[cp + 1u] == WF_TOK_LBRACE) return 0u;
        const uint8_t pd = pdepths[cp];
        uint32_t q = cp + 1u;
        uint32_t nstars = 0u;
        while (q < end && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                           kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE ||
                           kinds[q] == WF_TOK_KW_ATTRIBUTE))
        {
            if (kinds[q] == WF_TOK_KW_ATTRIBUTE) { wf_skip_attr_cold(eng, &q, end, NULL); continue; }
            if (kinds[q] == WF_TOK_STAR) nstars += 1u;
            q += 1u;
        }
        if (nstars != 0u && q < end && kinds[q] == WF_TOK_RPAREN)
        {
            cp = q + 1u;
            if (cp < end && kinds[cp] == WF_TOK_LBRACKET)
            {
                uint32_t dims[8];
                uint32_t nd = 0u;
                while (cp < end && kinds[cp] == WF_TOK_LBRACKET)
                {
                    cp += 1u;
                    uint32_t d = 0u;
                    if (cp < end && kinds[cp] != WF_TOK_RBRACKET)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, cp, end, &cp);
                        if (dv > 0) d = (uint32_t)dv;
                    }
                    if (cp < end && kinds[cp] == WF_TOK_RBRACKET) cp += 1u;
                    if (nd < 8u) dims[nd++] = d;
                }
                for (int i = (int)nd - 1; i >= 0; i -= 1)
                {
                    cty = wf_make_array_type_cold(eng, cty, dims[i]);
                }
                cty = (cty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
            }
            else if (cp < end && kinds[cp] == WF_TOK_LPAREN)
            {
                const uint8_t pd2 = pdepths[cp];
                cp = wf_find_rparen_depth(tile->rparen_mask, pdepths, cp + 1u, end, pd2);
                if (cp < end && kinds[cp] == WF_TOK_RPAREN) cp += 1u;
                wf_skip_attr_cold(eng, &cp, end, NULL);
                cty = wf_ty_fnptr(cty);
                for (uint32_t s = 1u; s < nstars; s += 1u) cty = wf_ty_ptr(cty, 0u);
            }
            else
            {
                for (uint32_t s = 0u; s < nstars; s += 1u) cty = wf_ty_ptr(cty, 0u);
            }
        }
        else
        {
            cp = wf_find_rparen_depth(tile->rparen_mask, pdepths, cp + 1u, end, pd);
            if (cp < end && kinds[cp] == WF_TOK_RPAREN) cp += 1u;
        }
    }
    else if (cp < end && kinds[cp] == WF_TOK_LBRACKET)
    {
        uint32_t dims[8];
        uint32_t nd = 0u;
        while (cp < end && kinds[cp] == WF_TOK_LBRACKET)
        {
            cp += 1u;
            uint32_t d = 0u;
            if (cp < end && kinds[cp] != WF_TOK_RBRACKET)
            {
                const int64_t dv = wf_eval_const_expr_cold(eng, cp, end, &cp);
                if (dv > 0) d = (uint32_t)dv;
            }
            if (cp < end && kinds[cp] == WF_TOK_RBRACKET) cp += 1u;
            if (nd < 8u) dims[nd++] = d;
        }
        for (int i = (int)nd - 1; i >= 0; i -= 1)
        {
            cty = wf_make_array_type_cold(eng, cty, dims[i]);
        }
    }
    if (cp < end && kinds[cp] == WF_TOK_RPAREN)
    {
        if (out_ty != NULL) *out_ty = cty;
        return cp + 1u;
    }
    return 0u;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_builtin_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint8_t dst_reg, uint32_t outer_live, uint32_t* out_next)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint8_t kw = kinds[p++];
    uint32_t end_p = p;
    uint32_t arg_s = p;
    uint8_t pd = 0u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        pd = pdepths[p];
        arg_s = p + 1u;
        end_p = wf_find_rparen_depth(tile->rparen_mask, pdepths, arg_s, limit, pd);
        *out_next = end_p < limit ? end_p + 1u : limit;
    }
    else
    {
        *out_next = p;
    }

    if (kw == WF_TOK_KW_BUILTIN_INFF || kw == WF_TOK_KW_BUILTIN_NANF)
    {
        const int32_t bits = (kw == WF_TOK_KW_BUILTIN_INFF) ? (int32_t)UINT32_C(0x7f800000) : (int32_t)UINT32_C(0x7fc00000);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, dst_reg, 0u, 0u, 0u, bits));
        return wf_val_pack(dst_reg, 0u, wf_ty_float(false), 0);
    }
    if (kw == WF_TOK_KW_BUILTIN_INF)
    {
        wf_emit_movabs_i64_cold(eng, dst_reg, UINT64_C(0x7ff0000000000000));
        return wf_val_pack(dst_reg, 0u, wf_ty_float(true), 0);
    }
    if (kw == WF_TOK_KW_BUILTIN_VA_END)
    {
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    if (kw == WF_TOK_KW_SYNC_SYNCHRONIZE)
    {
        const uint8_t mfence[3] = { 0x0fu, 0xaeu, 0xf0u };
        wf_emit_raw_cold(eng, mfence, 3u);
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }

    // Find first top-level comma inside (...) if present:
    uint32_t comma = arg_s;
    while (comma < end_p && !(kinds[comma] == WF_TOK_COMMA && pdepths[comma] == pd)) comma += 1u;

    if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
    {
        eng->expr_depth += 1u;
        const WfVal pv = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        const uint32_t val_ty = wf_ty_deref_ext(eng, wf_ty_strip_bitfield(wf_val_type(pv)));
        wf_emit_load_lval(eng, pv, dst_reg);
        uint32_t lsz = 2u;
        const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, dst_reg, 0u, 0u, 0));
        return wf_val_pack(dst_reg, 0u, val_ty, 0);
    }
    if (kw == WF_TOK_KW_ATOMIC_STORE_N)
    {
        uint32_t comma2 = comma < end_p ? comma + 1u : end_p;
        while (comma2 < end_p && !(kinds[comma2] == WF_TOK_COMMA && pdepths[comma2] == pd)) comma2 += 1u;
        eng->expr_depth += 1u;
        const WfVal pv = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
        const uint32_t val_ty = wf_ty_deref_ext(eng, wf_ty_strip_bitfield(wf_val_type(pv)));
        wf_emit_load_lval(eng, pv, dst_reg);
        eng->fn_next_slot -= 8;
        const int32_t pslot = eng->fn_next_slot;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, pslot));
        WfVal vv = wf_lower_expr_slice_ex(eng, comma < end_p ? comma + 1u : end_p, comma2, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        if (wf_ty_is_float(val_ty) || wf_ty_is_float(wf_val_type(vv)) || wf_ty_is_bool(val_ty) ||
            (wf_ty_size_log2(val_ty) == 3u && wf_ty_size_log2(wf_val_type(vv)) < 3u))
        {
            vv = wf_emit_cast_cold(eng, vv, val_ty, dst_reg);
        }
        wf_emit_load_lval(eng, vv, dst_reg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, pslot));
        uint32_t ssz = 2u;
        const uint32_t sop = wf_store_op_for_type(val_ty, &ssz);
        wf_emit_mop_fast(eng, wf_mop_pack(sop, ssz, dst_reg, WF_REG_R11, 0u, 0u, 0));
        const uint8_t mfence[3] = { 0x0fu, 0xaeu, 0xf0u };
        wf_emit_raw_cold(eng, mfence, 3u);
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    if (kw >= WF_TOK_KW_ATOMIC_EXCHANGE_N && kw <= WF_TOK_KW_ATOMIC_FETCH_XOR)
    {
        return wf_eval_atomic_rmw_cold(eng, kw, arg_s, end_p, pd, dst_reg, outer_live);
    }
    if (kw == WF_TOK_KW_BUILTIN_FLOOR || kw == WF_TOK_KW_BUILTIN_CEIL)
    {
        eng->expr_depth += 1u;
        WfVal fv = wf_lower_expr_slice_ex(eng, arg_s, end_p, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        if (!wf_ty_is_f64(wf_val_type(fv))) fv = wf_emit_cast_cold(eng, fv, wf_ty_float(true), dst_reg);
        wf_emit_load_lval(eng, fv, dst_reg);
        wf_emit_xmm_mov_gp_cold(eng, true, true, 0u, dst_reg);
        // SSE4.1 `roundsd xmm0, xmm0, imm8` (1=floor, 2=ceil):
        const uint8_t rnd[6] = { 0x66u, 0x0fu, 0x3au, 0x0bu, 0xc0u, kw == WF_TOK_KW_BUILTIN_FLOOR ? 0x01u : 0x02u };
        wf_emit_raw_cold(eng, rnd, 6u);
        wf_emit_xmm_mov_gp_cold(eng, false, true, 0u, dst_reg);
        return wf_val_pack(dst_reg, 0u, wf_ty_float(true), 0);
    }

    if (kw == WF_TOK_KW_BUILTIN_EXPECT)
    {
        eng->expr_depth += 1u;
        const WfVal v = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        return v;
    }
    if (kw == WF_TOK_KW_BUILTIN_VA_START)
    {
        eng->expr_depth += 1u;
        const WfVal ap = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        wf_emit_va_start_cold(eng, ap);
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    if (kw == WF_TOK_KW_BUILTIN_VA_COPY)
    {
        eng->expr_depth += 1u;
        const WfVal dst_v = wf_lower_expr_slice_ex(eng, arg_s, comma, WF_REG_R8, outer_live);
        const WfVal src_v = wf_lower_expr_slice_ex(eng, comma < end_p ? comma + 1u : end_p, end_p, WF_REG_R9, outer_live | (UINT32_C(1) << WF_REG_R8));
        eng->expr_depth -= 1u;
        wf_emit_va_copy_cold(eng, dst_v, src_v);
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
    }
    if (kw == WF_TOK_KW_BUILTIN_VA_ARG)
    {
        eng->expr_depth += 1u;
        const WfVal ap = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
        eng->expr_depth -= 1u;
        uint32_t arg_ty = wf_ty_scalar(2u, false);
        if (comma < end_p) (void)wf_parse_type_name_cold(eng, comma + 1u, end_p + 1u, &arg_ty);
        return wf_emit_va_arg_cold(eng, ap, arg_ty, dst_reg);
    }

    // Bit-manipulation builtins (__builtin_clz/clzll/ctz/ctzll/bswap16/32/64):
    eng->expr_depth += 1u;
    const WfVal v = wf_lower_expr_slice_ex(eng, arg_s, end_p, dst_reg, outer_live);
    eng->expr_depth -= 1u;
    wf_emit_load_lval(eng, v, dst_reg);
    wf_emit_clz_ctz_bswap_cold(eng, kw, dst_reg, dst_reg);
    uint32_t rty = wf_ty_scalar(2u, false);
    if (kw == WF_TOK_KW_BUILTIN_BSWAP16) rty = wf_ty_scalar(1u, true);
    else if (kw == WF_TOK_KW_BUILTIN_BSWAP32) rty = wf_ty_scalar(2u, true);
    else if (kw == WF_TOK_KW_BUILTIN_BSWAP64) rty = wf_ty_scalar(3u, true);
    return wf_val_pack(dst_reg, 0u, rty, 0);
}

// Compact out-of-line complex `[expr]` array indexing helper (preserve_all -> zero caller spills!).
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_index_complex(WfEngine* eng, WfVal base_v, uint32_t idx_s, uint32_t idx_e, uint8_t breg, uint8_t ireg, uint32_t outer_live)
{
    if (__builtin_expect(ireg == breg, 0))
    {
        base_v = wf_spill_vtop_cold(eng, base_v, 0u);
        ireg = (breg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    }
    uint32_t bty = wf_val_type(base_v);
    WfVal idx_v = wf_lower_expr_slice_ex(eng, idx_s, idx_e, ireg, outer_live | (UINT32_C(1) << breg));
    if ((bty & BUSTER_WF_TY_PTR_MASK) == 0u && (wf_val_type(idx_v) & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        const WfVal tmp = base_v;
        base_v = idx_v;
        idx_v = tmp;
        bty = wf_val_type(base_v);
    }
    uint32_t mc = eng->mop_count;
    if (wf_ty_is_vector(eng, bty))
    {
        const uint8_t sbase = wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v);
        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_DISP, 3u, breg, sbase, 0u, 0u, wf_val_disp(base_v)));
        const uint32_t ety = wf_vec_elem_ty(eng, bty);
        const uint32_t elog2 = wf_ty_size_log2(ety);
        if (wf_val_is_imm(idx_v))
        {
            eng->mop_count = mc;
            return wf_val_pack(breg, BUSTER_WF_VAL_LVAL, ety, (int32_t)((uint32_t)wf_val_disp(idx_v) << elog2));
        }
        eng->mop_count = mc;
        wf_emit_load_lval(eng, idx_v, ireg);
        const uint32_t ity = wf_ty_strip_bitfield(wf_val_type(idx_v));
        if (wf_ty_size_log2(ity) < 3u && (ity & BUSTER_WF_TY_UNSIGNED) == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, ireg, 0u, 0));
        return wf_val_pack(breg, BUSTER_WF_VAL_LVAL, ety, 0);
    }
    // 16-byte elements take the scaled addition below: an index's SIB scale stops at 8.
    if (__builtin_expect((bty & BUSTER_WF_TY_PTR_MASK) != 0u && (bty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_COMPLEX_ARR)) == 0u &&
                         !wf_ty_is_ptr_wide(bty), 1))
    {
        if ((base_v & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
        {
            const uint8_t br = wf_val_reg(base_v);
            if (br != breg) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, breg, br, 0u, 0u, 0));
        }
        else if ((bty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_DISP, 3u, breg, wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v), 0u, 0u, wf_val_disp(base_v)));
        }
        else
        {
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, breg, wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v), 0u, 0u, wf_val_disp(base_v)));
        }
        const uint32_t pdepth = (bty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
        const uint32_t elog2 = (pdepth > 1u || (wf_ty_is_fnptr(bty) && (bty & 3u) < 3u))
                                   ? 3u
                                   : ((bty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
        if (wf_val_is_imm(idx_v))
        {
            eng->mop_count = mc;
            return wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), (int32_t)((uint32_t)wf_val_disp(idx_v) << elog2));
        }
        const uint32_t raw_ity = wf_val_type(idx_v);
        const uint32_t ity = wf_ty_strip_bitfield(raw_ity);
        const uint32_t isz = wf_ty_size_log2(ity);
        const bool is_uns = (ity & BUSTER_WF_TY_UNSIGNED) != 0u;
        const bool is_signed_sub64 = (isz < 3u && !is_uns);
        uint8_t idx_r = ireg;
        if ((idx_v & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
        {
            const uint8_t ir = wf_val_reg(idx_v);
            if (isz == 0u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, ireg, ir, 0u, 0u, 0));
                if (!is_uns) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
            }
            else if (isz == 1u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, ireg, ir, 0u, 0u, 0));
                if (!is_uns) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
            }
            else if (isz == 2u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOV_RR : WF_MOP_MOVSXD_RR, is_uns ? 2u : 3u, ireg, ir, 0u, 0u, 0));
            }
            else
            {
                idx_r = ir;
            }
        }
        else if (isz == 2u && !is_uns && !wf_ty_is_bitfield(raw_ity))
        {
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP32S, 3u, ireg, wf_val_reg(idx_v), 0u, 0u, wf_val_disp(idx_v)));
        }
        else
        {
            eng->mop_count = mc;
            wf_emit_load_lval_slow(eng, idx_v, ireg);
            mc = eng->mop_count;
            if (is_signed_sub64) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
        }
        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, idx_r, 0u, 0));
        eng->mop_count = mc;
        return wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), 0);
    }
    const WfVal addr = wf_emit_binop_slow(eng, WF_TOK_PLUS, base_v, idx_v, breg);
    return wf_val_pack(wf_val_reg(addr), BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), 0);
}

// 5-arg register-only cold call helper: dst_live = (outer_live<<4)|dst_reg, state = (reg_base<<16)|(vsp<<8)|osp.
BUSTER_WF_PRESERVE_WARM
static WfExprRes wf_expr_call_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t dst_live, uint32_t state)
{
    const uint8_t* const pdepths = eng->tile->paren_depth;
    const uint8_t cpd = pdepths[p];
    uint32_t q = p + 2u;
    while (q < end && pdepths[q] > cpd) q += 1u;
    const uint32_t cend = q < end ? q + 1u : end;
    const uint8_t dst_reg = (uint8_t)(dst_live & 15u);
    const uint32_t outer_live = dst_live >> 4;
    const uint32_t osp = state & 0xffu;
    const uint32_t vsp = (state >> 8) & 0xffu;
    const uint32_t reg_base = state >> 16;
    if (vsp == 0u && osp == 0u && cend == end)
    {
        return (WfExprRes){
            .v = wf_emit_call_expr(eng, p, cend, dst_reg, outer_live),
            .next_p = cend | UINT32_C(0x80000000),
        };
    }
    if (__builtin_expect(eng->expr_depth + 1u >= BUSTER_WF_MAX_EXPR_DEPTH, 0))
    {
        eng->failed = true;
        eng->fail_reason = "expression nesting depth exceeded";
        return (WfExprRes){ .v = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0), .next_p = end | UINT32_C(0x80000000) };
    }
    uint32_t call_live = outer_live;
    const WfVal* const vstack = eng->expr_frames[eng->expr_depth].vstack;
    for (uint32_t i = 0u; i < vsp; i += 1u)
    {
        if (!wf_val_is_imm(vstack[i]) && !wf_val_is_stack(vstack[i]))
        {
            const uint8_t vr = wf_val_reg(vstack[i]);
            if (vr != WF_REG_RBX && vr < WF_REG_R12) call_live |= UINT32_C(1) << vr;
        }
    }
    eng->expr_depth += 1u;
    const WfVal cv = wf_emit_call_expr(eng, p, cend, wf_sreg[(reg_base + vsp) & 31u], call_live);
    eng->expr_depth -= 1u;
    return (WfExprRes){ .v = cv, .next_p = cend };
}

// 6-arg register-only index helper: handles `[i]`, `[C]`, AND `[i & C]` directly without nested calls!
BUSTER_WF_PRESERVE_WARM
static WfExprRes wf_expr_index_cold(WfEngine* eng, WfVal vtop, uint32_t p, uint32_t end, uint32_t slot_info, uint32_t outer_live)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const WfBind* const binds = eng->binds;
    uint32_t mc = eng->mop_count;

    const uint32_t bty = wf_val_type(vtop);
    const uint32_t slot = (slot_info >> 8) + (slot_info & 0xffu);
    const uint8_t breg = wf_sreg[slot & 31u];
    const bool simple_idx = (p + 2u < end && kinds[p + 2u] == WF_TOK_RBRACKET && kinds[p + 1u] <= WF_TOK_INT);
    const bool masked_idx = (!simple_idx && p + 4u < end && kinds[p + 4u] == WF_TOK_RBRACKET &&
                             kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_AMP &&
                             kinds[p + 3u] == WF_TOK_INT && (datas[p + 3u] & UINT32_C(0x80000000)) == 0u);
    if (__builtin_expect((simple_idx || masked_idx) && !wf_ty_is_ptr_wide(bty) &&
                         (bty & BUSTER_WF_TY_PTR_MASK) != 0u && (bty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_COMPLEX_ARR)) == 0u, 1))
    {
        if ((vtop & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
        {
            const uint8_t br = wf_val_reg(vtop);
            if (br != breg) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, breg, br, 0u, 0u, 0));
        }
        else if ((bty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_DISP, 3u, breg, wf_val_reg(vtop), 0u, 0u, wf_val_disp(vtop)));
        }
        else
        {
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, breg, wf_val_reg(vtop), 0u, 0u, wf_val_disp(vtop)));
        }
        const uint32_t pdepth = (bty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
        const uint32_t elog2 = (pdepth > 1u || (wf_ty_is_fnptr(bty) && (bty & 3u) < 3u))
                                   ? 3u
                                   : ((bty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
        if (masked_idx)
        {
            const WfBind ib = binds[datas[p + 1u]];
            if (wf_bind_is_local_reg(ib) && wf_ty_size_log2(wf_val_type(ib)) >= 2u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_R11, wf_val_reg(ib), 0u, 0u, 0));
            }
            else if (wf_bind_is_local_stack(ib) && wf_ty_size_log2(wf_val_type(ib)) >= 2u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_R11, WF_REG_RBP, 0u, 0u, wf_val_disp(ib)));
            }
            else
            {
                eng->mop_count = mc;
                const WfVal iv = wf_leaf_val(eng, p + 1u, WF_REG_R11);
                wf_emit_load_lval(eng, iv, WF_REG_R11);
                mc = eng->mop_count;
            }
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_AND_RI, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)datas[p + 3u]));
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, WF_REG_R11, 0u, 0));
            eng->mop_count = mc;
            return (WfExprRes){ .v = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref(bty), 0), .next_p = p + 5u };
        }
        if (kinds[p + 1u] == WF_TOK_INT || kinds[p + 1u] == WF_TOK_CHAR)
        {
            vtop = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref(bty), (int32_t)(datas[p + 1u] << elog2));
        }
        else if (wf_val_is_imm(binds[datas[p + 1u]]))
        {
            vtop = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref(bty), (int32_t)((uint32_t)wf_val_disp(binds[datas[p + 1u]]) << elog2));
        }
        else
        {
            const WfBind ib = binds[datas[p + 1u]];
            const uint32_t ity = wf_val_type(ib);
            const uint32_t isz = wf_ty_size_log2(ity);
            const bool is_uns = (ity & BUSTER_WF_TY_UNSIGNED) != 0u;
            const bool is_signed_sub64 = (isz < 3u && !is_uns);
            uint8_t idx_r = WF_REG_R11;
            if (wf_bind_is_local_reg(ib))
            {
                const uint8_t ir = wf_val_reg(ib);
                if (isz == 0u)
                {
                    wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, WF_REG_R11, ir, 0u, 0u, 0));
                    if (!is_uns) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
                }
                else if (isz == 1u)
                {
                    wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, WF_REG_R11, ir, 0u, 0u, 0));
                    if (!is_uns) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
                }
                else if (isz == 2u)
                {
                    wf_mop_put(eng, mc++, wf_mop_pack(is_uns ? WF_MOP_MOV_RR : WF_MOP_MOVSXD_RR, is_uns ? 2u : 3u, WF_REG_R11, ir, 0u, 0u, 0));
                }
                else
                {
                    idx_r = ir;
                }
            }
            else if (wf_bind_is_local_stack(ib))
            {
                if (isz == 2u && !is_uns)
                {
                    wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP32S, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, wf_val_disp(ib)));
                }
                else
                {
                    uint32_t lsz = 2u;
                    const uint32_t lop = wf_load_op_for_type(ity, &lsz);
                    wf_mop_put(eng, mc++, wf_mop_pack(lop, lsz, WF_REG_R11, WF_REG_RBP, 0u, 0u, wf_val_disp(ib)));
                    if (is_signed_sub64) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
                }
            }
            else
            {
                eng->mop_count = mc;
                const WfVal iv = wf_leaf_slow(eng, p + 1u, WF_REG_R11);
                wf_emit_load_lval(eng, iv, WF_REG_R11);
                mc = eng->mop_count;
                if (is_signed_sub64) wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
            }
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, idx_r, 0u, 0));
            vtop = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref(bty), 0);
        }
        eng->mop_count = mc;
        return (WfExprRes){ .v = vtop, .next_p = p + 3u };
    }
    uint32_t bd = 1u;
    uint32_t q = p + 1u;
    while (q < end && bd > 0u)
    {
        if (kinds[q] == WF_TOK_LBRACKET) bd += 1u;
        else if (kinds[q] == WF_TOK_RBRACKET) bd -= 1u;
        q += 1u;
    }
    eng->mop_count = mc;
    eng->expr_depth += 1u;
    vtop = wf_emit_index_complex(eng, vtop, p + 1u, q - 1u, breg, wf_sreg[(slot + 1u) & 31u], outer_live);
    eng->expr_depth -= 1u;
    return (WfExprRes){ .v = vtop, .next_p = q };
}

// Shared iterative cold expression evaluator supporting casts, compound literals, indirect calls, builtins, _Generic, short-circuit &&/||/?:/comma, sizeof, and ++/--!
BUSTER_WF_HOT_BE
static void wf_lower_function_body_fast(WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end);

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_eval_stmt_expr_cold(WfEngine* eng, uint32_t p, uint32_t end, uint8_t dst_reg, uint32_t live_mask, uint32_t* out_next)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;

    // p points to `(`, p + 1 points to `{`
    const uint32_t lbrace = p + 1u;
    const uint8_t blk_bd = bdepths[lbrace];
    const uint8_t blk_pd = pdepths[lbrace];
    uint32_t blk_end = lbrace + 1u;
    while (blk_end < end && !(kinds[blk_end] == WF_TOK_RBRACE && bdepths[blk_end] < blk_bd))
    {
        blk_end += 1u;
    }
    const uint32_t blk_s = lbrace + 1u;

    // Save active control stack and outer volatile regs so `({ ... })` is 100% reentrant inside loops/ifs/expressions!
    WfCtrlFrame saved_ctrl[BUSTER_WF_MAX_CONTROL];
    uint32_t saved_cont[BUSTER_WF_MAX_CONTROL];
    memcpy(saved_ctrl, eng->ctrl, sizeof(saved_ctrl));
    memcpy(saved_cont, eng->ctrl_cont_lbl, sizeof(saved_cont));
    const uint32_t saved_body_end = eng->fn_body_end;
    const uint32_t saved_undo = eng->undo_count;

    const uint32_t save_mask = live_mask & ~(UINT32_C(1) << dst_reg);
    if (save_mask != 0u) wf_call_save_regs_cold(eng, save_mask);

    // Check if the final statement before `}` is a value-producing expression statement.
    uint32_t last_semi = blk_end;
    if (blk_end > blk_s && kinds[blk_end - 1u] == WF_TOK_SEMI)
    {
        last_semi = blk_end - 1u;
    }
    uint32_t last_s = last_semi;
    if (last_semi < blk_end)
    {
        while (last_s > blk_s)
        {
            const uint32_t prev = last_s - 1u;
            if (bdepths[prev] == blk_bd && pdepths[prev] == blk_pd &&
                (kinds[prev] == WF_TOK_SEMI || kinds[prev] == WF_TOK_RBRACE))
            {
                break;
            }
            last_s = prev;
        }
    }

    bool has_val_expr = false;
    if (last_semi < blk_end && last_s < last_semi)
    {
        // Skip any leading label `lbl:` on the final expression statement (emit it in prefix!).
        while (last_s + 1u < last_semi && kinds[last_s] == WF_TOK_IDENT && kinds[last_s + 1u] == WF_TOK_COLON)
        {
            last_s += 2u;
        }
        if (last_s < last_semi)
        {
            const uint8_t lk = kinds[last_s];
            const bool is_ctrl = (lk == WF_TOK_KW_IF || lk == WF_TOK_KW_ELSE || lk == WF_TOK_KW_WHILE ||
                                  lk == WF_TOK_KW_FOR || lk == WF_TOK_KW_DO || lk == WF_TOK_KW_SWITCH ||
                                  lk == WF_TOK_KW_CASE || lk == WF_TOK_KW_DEFAULT || lk == WF_TOK_KW_GOTO ||
                                  lk == WF_TOK_KW_RETURN || lk == WF_TOK_KW_BREAK || lk == WF_TOK_KW_CONTINUE ||
                                  lk == WF_TOK_LBRACE);
            if (!is_ctrl && !wf_can_start_type(eng, lk, datas[last_s]))
            {
                has_val_expr = true;
            }
        }
    }

    WfVal res = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    eng->expr_depth += 1u;
    if (has_val_expr)
    {
        if (last_s > blk_s)
        {
            eng->fn_body_end = last_s;
            wf_lower_function_body_fast(eng, tile, blk_s, last_s);
        }
        eng->fn_body_end = blk_end;
        res = wf_lower_expr_slice(eng, last_s, last_semi, dst_reg);
        if ((res & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK)) != 0u)
        {
            const uint32_t rty = wf_val_type(res);
            const bool is_st = ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(rty);
            if (!is_st && (rty & BUSTER_WF_TY_ARRAY) == 0u)
            {
                wf_emit_load_lval(eng, res, dst_reg);
                res = wf_val_pack(dst_reg, 0u, wf_ty_strip_bitfield(rty), 0);
            }
        }
    }
    else if (blk_end > blk_s)
    {
        eng->fn_body_end = blk_end;
        wf_lower_function_body_fast(eng, tile, blk_s, blk_end);
    }
    eng->expr_depth -= 1u;

    if (save_mask != 0u) wf_call_restore_regs_cold(eng, save_mask);
    while (eng->undo_count > saved_undo)
    {
        const WfUndo u = eng->undo[--eng->undo_count];
        eng->binds[u.ident_id] = u.prev;
    }
    eng->fn_body_end = saved_body_end;
    memcpy(eng->ctrl, saved_ctrl, sizeof(saved_ctrl));
    memcpy(eng->ctrl_cont_lbl, saved_cont, sizeof(saved_cont));

    uint32_t np = blk_end < end ? blk_end + 1u : end;
    if (np < end && kinds[np] == WF_TOK_RPAREN) np += 1u;
    *out_next = np;
    return res;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_get_goto_label_cold(WfEngine* eng, uint32_t ident_id);

// An operand of the usual arithmetic conversions: an integer or floating scalar (long double arms are in memory).
static inline bool wf_ty_is_arith(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u && !wf_ty_is_i128(t);
}

// Whether converting an arithmetic value of type `src` to `dst`, the common type of a conditional's arms, changes
// its register bits. Integers narrower than 64 bits are already extended to 32 bits in their register.
static inline bool wf_cond_arm_converts(uint32_t src, uint32_t dst)
{
    const uint32_t s = wf_ty_strip_bitfield(src);
    bool converts = false;
    if (wf_ty_is_float(dst))
    {
        converts = (s & (BUSTER_WF_TY_FLOAT | 3u)) != (dst & (BUSTER_WF_TY_FLOAT | 3u));
    }
    else
    {
        converts = (dst & 3u) == 3u && (s & 3u) < 3u;
    }
    return converts;
}

// The join of `c ? a : b` (C17 6.5.15p5) when neither arm is passed by address (wf_tern_reduce_mem_cold takes
// those). `saved` holds the join label, the true arm's type, whether it is a non-negative constant (bit 4) and the
// result register the true arm reached the label with. Arithmetic arms take their common type: the false arm
// converts here, and the true arm converts in a stub placed at its label, which the false arm jumps over.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_lower_cond_join_cold(WfEngine* eng, uint64_t saved, WfVal fv)
{
    const uint32_t lbl_end = (uint32_t)(saved >> 32);
    const uint8_t treg = (uint8_t)(saved & 15u);
    const uint32_t tty = wf_ty_strip_bitfield((uint32_t)((saved >> 8) & BUSTER_WF_TY_MASK));
    const uint32_t fty = wf_ty_strip_bitfield(wf_val_type(fv));
    const uint32_t rty = wf_ty_common(tty, fty);
    bool t_converts = false;
    if (wf_ty_is_arith(tty) && wf_ty_is_arith(fty))
    {
        const WfVal cv = wf_cond_arm_converts(fty, rty) ? wf_emit_cast_cold(eng, fv, rty, treg) : fv;
        wf_emit_load_lval(eng, cv, treg);
        const bool t_nonneg_imm = (saved & 0x10u) != 0u;
        t_converts = wf_cond_arm_converts(tty, rty) && !(t_nonneg_imm && !wf_ty_is_float(rty));
    }
    else
    {
        wf_emit_load_lval(eng, fv, treg);
    }
    if (t_converts)
    {
        const uint32_t lbl_join = eng->label_count++;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_join));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_end));
        wf_emit_load_lval(eng, wf_emit_cast_cold(eng, wf_val_pack(treg, 0u, tty, 0), rty, treg), treg);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_join));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_end));
    }
    return wf_val_pack(treg, 0u, rty, 0);
}

// GNU `a ?: b` is `a ? a : b` with `a` evaluated once: `a` stays in `rreg` as the result, and a nonzero `a` jumps to
// the join. Returns the join state the colon of `a ? a : b` would have saved.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_lower_cond_gnu_cold(WfEngine* eng, WfVal cond, uint8_t rreg)
{
    const uint32_t lbl_end = eng->label_count++;
    const uint32_t cty = wf_ty_strip_bitfield(wf_val_type(cond));
    if (wf_ty_is_ldouble(cty) || (!wf_ty_is_arith(cty) && (cty & BUSTER_WF_TY_PTR_MASK) == 0u))
    {
        wf_fail_cold(eng, "GNU ?: with an omitted operand needs an integer, floating or pointer condition");
    }
    wf_emit_load_lval(eng, cond, rreg);
    if (wf_ty_is_float(cty))
    {
        // Nonzero unless +0.0 or -0.0: the bits shifted left by one (NaN stays nonzero, as a condition must).
        const uint32_t fsz = wf_ty_is_f64(cty) ? 3u : 2u;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, fsz, WF_REG_R11, rreg, 0u, 0u, 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, fsz, WF_REG_R11, WF_REG_R11, 0u, 0u, 0));
    }
    else
    {
        const uint32_t csz = wf_ty_size_log2(cty) < 2u ? 2u : wf_ty_size_log2(cty);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, csz, rreg, rreg, 0u, 0u, 0));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_end));
    return ((uint64_t)lbl_end << 32) | ((uint64_t)(cty & BUSTER_WF_TY_MASK) << 8) | (uint64_t)rreg;
}

// Compact cold helpers for rare atoms, compound literals, indirect calls, and short-circuit/ternary/comma operators
// (replaces the 7.5 KB duplicated wf_lower_expr_nested_run engine, keeping the entire hot expression loop in one L1I/OpCache copy!).
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_compound_lit_cold(WfEngine* eng, uint32_t cty, uint32_t cnext, uint32_t end, uint32_t* out_p)
{
    const WfTile* const tile = eng->tile;
    if ((cty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cty) != 0u &&
        eng->arr_info[wf_ty_arr_id(cty)].elem_count == 0u)
    {
        uint32_t cnt = 1u;
        uint32_t q = cnext + 1u;
        uint32_t bd = 1u;
        while (q < end && bd > 0u)
        {
            if (tile->kind[q] == WF_TOK_LBRACE) bd += 1u;
            else if (tile->kind[q] == WF_TOK_RBRACE) bd -= 1u;
            else if (tile->kind[q] == WF_TOK_COMMA && bd == 1u && q + 1u < end && tile->kind[q + 1u] != WF_TOK_RBRACE) cnt += 1u;
            q += 1u;
        }
        cty = wf_make_array_type_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cnt);
    }
    const uint32_t sz = wf_type_byte_size(eng, cty);
    const uint32_t alloc_sz = (sz + 15u) & ~15u;
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    eng->fn_next_slot -= (int32_t)(alloc_sz > 0u ? alloc_sz : 16u);
    const int32_t slot = eng->fn_next_slot;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    for (uint32_t zo = 0u; zo < (alloc_sz > 0u ? alloc_sz : 8u); zo += 8u)
    {
        wf_maybe_flush_mops(eng);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot + (int32_t)zo));
    }
    uint32_t p = cnext;
    wf_init_local_mem_cold(eng, slot, cty, &p, end);
    *out_p = p;
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, slot);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_stmt_expr_wrap_cold(WfEngine* eng, uint32_t p, uint32_t end, uint8_t sreg_v, uint32_t outer_live, uint32_t vsp, uint32_t* out_p)
{
    const WfExprFrame* const ef = &eng->expr_frames[eng->expr_depth];
    uint32_t se_live = outer_live;
    for (uint32_t i = 0u; i < vsp; i += 1u)
    {
        if (!wf_val_is_imm(ef->vstack[i]) && !wf_val_is_stack(ef->vstack[i]))
        {
            const uint8_t vr = wf_val_reg(ef->vstack[i]);
            if (vr != WF_REG_RBX && vr < WF_REG_R12) se_live |= UINT32_C(1) << vr;
        }
    }
    return wf_eval_stmt_expr_cold(eng, p, end, sreg_v, se_live, out_p);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_rare_atom_cold(WfEngine* eng, uint32_t p, uint32_t end, uint8_t sreg_v, uint32_t outer_live, uint32_t* out_p)
{
    const WfTile* const tile = eng->tile;
    const uint8_t k = tile->kind[p];
    if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
    {
        return wf_eval_sizeof_cold(eng, p, end, out_p);
    }
    if (k == WF_TOK_KW_BUILTIN_OFFSETOF)
    {
        const int64_t off = wf_eval_offsetof_cold(eng, p, end, out_p);
        return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)off);
    }
    if (k == WF_TOK_KW_GENERIC)
    {
        return wf_eval_generic_cold(eng, p, end, sreg_v, outer_live, out_p);
    }
    if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST)
    {
        return wf_eval_builtin_expr_cold(eng, p, end, sreg_v, outer_live, out_p);
    }
    if (k == WF_TOK_STR && p + 1u < end && tile->kind[p + 1u] == WF_TOK_STR)
    {
        const uint32_t roff = eng->rodata_used;
        uint32_t cur = roff;
        while (p < end && tile->kind[p] == WF_TOK_STR)
        {
            const uint32_t d = tile->data[p];
            const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
            const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
            if (cur + slen + 1u <= eng->rodata_cap)
            {
                cur += wf_unescape_str_cold(eng->src + d + 1u, slen, eng->rodata + cur);
            }
            else
            {
                wf_fail_cold(eng, "rodata buffer capacity exceeded");
                break;
            }
            p += 1u;
        }
        if (cur < eng->rodata_cap) eng->rodata[cur++] = 0;
        else wf_fail_cold(eng, "rodata buffer capacity exceeded");
        eng->rodata_used = cur;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, sreg_v, 0u, 1u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)roff));
        *out_p = p;
        return wf_val_pack(sreg_v, 0u, wf_ty_ptr(wf_ty_scalar(0u, false), 0u), 0);
    }
    if (k == WF_TOK_LAND && p + 1u < end && tile->kind[p + 1u] == WF_TOK_IDENT)
    {
        const uint32_t lbl = wf_get_goto_label_cold(eng, tile->data[p + 1u]);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, sreg_v, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl));
        *out_p = p + 2u;
        return wf_val_pack(sreg_v, 0u, wf_ty_ptr(0u, 0u), 0);
    }
    const WfVal lv = wf_leaf_slow(eng, p, sreg_v);
    *out_p = p + 1u;
    return lv;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_indirect_call_cold(
    WfEngine* eng, WfVal callee_v, uint32_t p, uint32_t end, uint8_t sreg_v, uint32_t outer_live, uint32_t vsp, uint32_t* out_p)
{
    const WfTile* const tile = eng->tile;
    const WfExprFrame* const ef = &eng->expr_frames[eng->expr_depth];
    const uint8_t cpd = tile->paren_depth[p];
    const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, end, cpd);
    uint32_t call_live = outer_live;
    for (uint32_t i = 0u; i < vsp; i += 1u)
    {
        if (!wf_val_is_imm(ef->vstack[i]) && !wf_val_is_stack(ef->vstack[i]))
        {
            const uint8_t vr = wf_val_reg(ef->vstack[i]);
            if (vr != WF_REG_RBX && vr < WF_REG_R12) call_live |= UINT32_C(1) << vr;
        }
    }
    eng->expr_depth += 1u;
    const WfVal rv = wf_emit_call_full_cold(eng, 0u, p, rp, sreg_v, call_live, callee_v, true);
    eng->expr_depth -= 1u;
    *out_p = rp < end ? rp + 1u : end;
    return rv;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_sc_reduce_cold(WfEngine* eng, uint32_t op_packed, WfVal vtop, uint32_t* io_vsp, uint8_t target_reg, uint32_t p)
{
    (void)p;
    const uint32_t sc = op_packed & 7u;
    uint64_t* const sc_meta = eng->expr_sc_meta[eng->expr_depth];
    const uint64_t saved = *io_vsp > 0u ? sc_meta[--(*io_vsp)] : 0u;
    if (sc == 1u || sc == 2u)
    {
        wf_trace_ev(eng, sc == 1u ? WF_REV_SC_AND : WF_REV_SC_OR, sc == 1u ? WF_TOK_LAND : WF_TOK_LOR, wf_ty_scalar(2u, false), vtop, 0u, 2u, p, 0u);
        const uint32_t lbl_sc = (uint32_t)saved;
        const uint32_t lbl_done = eng->label_count++;
        const uint32_t vty = wf_val_type(vtop);
        wf_emit_load_lval(eng, vtop, target_reg);
        if (wf_ty_is_float(vty))
        {
            wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), target_reg, target_reg, false);
        }
        else
        {
            const uint32_t rsz = wf_ty_size_log2(vty) < 2u ? 2u : wf_ty_size_log2(vty);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, target_reg, target_reg, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, target_reg, 0u, WF_CC_NE, 0u, 0));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_done));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_sc));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, target_reg, 0u, 0u, 0u, sc == 2u ? 1 : 0));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_done));
        return wf_val_pack(target_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    if (sc == 4u)
    {
        const uint32_t tty = (uint32_t)((saved >> 8) & BUSTER_WF_TY_MASK);
        if (__builtin_expect(wf_ty_tern_in_memory(tty) || wf_ty_tern_in_memory(wf_val_type(vtop)), 0))
        {
            return wf_tern_reduce_mem_cold(eng, saved, vtop);
        }
        return wf_lower_cond_join_cold(eng, saved, vtop);
    }
    return vtop;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_expr_sc_push_cold(
    WfEngine* eng, uint32_t push_op, WfVal vtop, uint32_t* io_p, uint32_t end,
    uint32_t* io_vsp, uint32_t* io_d_osp, uint32_t* io_otop, const uint8_t* sreg)
{
    const WfTile* const tile = eng->tile;
    WfExprFrame* const ef = &eng->expr_frames[eng->expr_depth];
    uint64_t* const sc_meta = eng->expr_sc_meta[eng->expr_depth];
    const uint32_t sc_kind = push_op & 7u;
    uint32_t vsp = *io_vsp;
    uint32_t d_osp = *io_d_osp;
    uint32_t otop = *io_otop;
    const uint8_t dst_reg = (uint8_t)((d_osp >> 8) & 15u);

    if (sc_kind == 1u || sc_kind == 2u)
    {
        const uint32_t lbl_sc = eng->label_count++;
        const uint32_t vty = wf_val_type(vtop);
        const uint8_t treg = sreg[vsp];
        if (wf_ty_is_i128(vty))
        {
            (void)wf_emit_i128_cast_cold(eng, vtop, wf_ty_bool(), treg);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, treg, treg, 0u, 0u, 0));
        }
        else
        {
            wf_emit_load_lval(eng, vtop, treg);
            if (wf_ty_is_float(vty))
            {
                wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), treg, treg, false);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, treg, treg, 0u, 0u, 0));
            }
            else
            {
                const uint32_t rsz = wf_ty_size_log2(vty) < 2u ? 2u : wf_ty_size_log2(vty);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, treg, treg, 0u, 0u, 0));
            }
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, sc_kind == 1u ? WF_CC_E : WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_sc));
        sc_meta[vsp] = (uint64_t)lbl_sc;
        ef->vstack[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
        if (otop != 0u)
        {
            ef->ostack[d_osp & 0x3fu] = otop;
            d_osp += 1u;
        }
        *io_vsp = vsp;
        *io_d_osp = d_osp;
        *io_otop = push_op & ~UINT32_C(0x8000);
        return;
    }
    if (sc_kind == 3u)
    {
        if (*io_p < end && tile->kind[*io_p] == WF_TOK_COLON)
        {
            // GNU `a ?: b`: set up the join as the colon of `a ? a : b` would (same result register choice).
            const uint8_t rreg = (otop == 0u && (d_osp & 0xfff00000u) == 0u) ? dst_reg : sreg[vsp];
            sc_meta[vsp] = wf_lower_cond_gnu_cold(eng, vtop, rreg);
            ef->vstack[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
            if (otop != 0u)
            {
                ef->ostack[d_osp & 0x3fu] = otop;
                d_osp += 1u;
            }
            *io_vsp = vsp;
            *io_d_osp = d_osp;
            *io_otop = (d_osp & 0xfff00000u) | (3u << 16) | 0x84u;
            *io_p += 1u;
            return;
        }
        const uint32_t lbl_false = eng->label_count++;
        const uint32_t lbl_end = eng->label_count++;
        const uint32_t vty = wf_val_type(vtop);
        const uint8_t treg = sreg[vsp];
        if (wf_ty_is_i128(vty))
        {
            (void)wf_emit_i128_cast_cold(eng, vtop, wf_ty_bool(), treg);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, treg, treg, 0u, 0u, 0));
        }
        else
        {
            wf_emit_load_lval(eng, vtop, treg);
            if (wf_ty_is_float(vty))
            {
                wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), treg, treg, false);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, treg, treg, 0u, 0u, 0));
            }
            else
            {
                const uint32_t rsz = wf_ty_size_log2(vty) < 2u ? 2u : wf_ty_size_log2(vty);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, treg, treg, 0u, 0u, 0));
            }
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_false));
        sc_meta[vsp] = ((uint64_t)lbl_end << 32) | (uint64_t)lbl_false;
        ef->vstack[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
        if (otop != 0u)
        {
            ef->ostack[d_osp & 0x3fu] = otop;
            d_osp += 1u;
        }
        d_osp += 0x100000u;
        *io_vsp = vsp;
        *io_d_osp = d_osp;
        *io_otop = push_op & ~UINT32_C(0x8000);
        return;
    }
    if (sc_kind == 4u)
    {
        if (d_osp >= 0x100000u) d_osp -= 0x100000u;
        if ((otop & 0x87u) == 0x83u && vsp > 0u)
        {
            const uint64_t qv = sc_meta[vsp - 1u];
            const uint32_t lbl_false = (uint32_t)qv;
            const uint32_t lbl_end = (uint32_t)(qv >> 32);
            const uint8_t treg = ((d_osp & 0x3fu) == 0u && (d_osp & 0xfff00000u) == 0u) ? dst_reg : sreg[vsp - 1u];
            const uint32_t tty_val = wf_val_type(vtop);
            if (wf_ty_tern_in_memory(tty_val))
            {
                wf_emit_tern_addr(eng, vtop, treg);
            }
            else
            {
                wf_emit_load_lval(eng, vtop, treg);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_end));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_false));
            const uint64_t t_nonneg_imm = (wf_val_is_imm(vtop) && wf_val_disp(vtop) >= 0) ? 0x10u : 0u;
            sc_meta[vsp - 1u] = ((uint64_t)lbl_end << 32) | ((uint64_t)(wf_val_type(vtop) & BUSTER_WF_TY_MASK) << 8) | t_nonneg_imm | (uint64_t)treg;
            ef->vstack[vsp - 1u] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
            *io_otop = (d_osp & 0xfff00000u) | (3u << 16) | 0x84u;
        }
        *io_d_osp = d_osp;
        return;
    }
    // sc_kind == 5u (comma): LHS already reduced & discarded, continue directly to RHS!
}

// Unified L1I-locked expression lowerer (handles all expressions — scalar, nested, short-circuit, ternary, comma, casts, compound literals — in ONE compact hot kernel!).
BUSTER_WF_HOT_BE_PM
static WfVal wf_lower_expr_complex(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const restrict kinds = tile->kind;
    const uint32_t* const restrict datas = tile->data;
    const WfBind* const restrict binds = eng->binds;

    if (__builtin_expect(eng->expr_depth >= BUSTER_WF_MAX_EXPR_DEPTH, 0))
    {
        eng->failed = true;
        eng->fail_reason = "expression nesting depth exceeded";
        return wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }

    if (__builtin_expect(end - start > 128u, 0)) wf_flush_mops_cold(eng);

    uint32_t reg_base = 0u;
    if (__builtin_expect(outer_live != 0u, 0))
    {
        const uint32_t m = ((outer_live >> 8) & 7u) | (((outer_live >> 6) & 3u) << 3) |
                           (((outer_live >> 2) & 1u) << 5) | (((outer_live >> 1) & 1u) << 6);
        reg_base = m != 0u ? (32u - (uint32_t)__builtin_clz(m)) : 0u;
    }
    WfExprFrame* const ef = &eng->expr_frames[eng->expr_depth];
    const uint8_t* const sreg = wf_sreg + reg_base;

    uint32_t vsp = 0u;
    // bits [20:31] = rel_d_hi (depth << 20), bits [12:15] = cast_sp, bits [8:11] = dst_reg (0..15), bits [0:5] = osp (ostack depth < 64)
    uint32_t d_osp = (uint32_t)dst_reg << 8;
    uint32_t otop = 0u;
    uint32_t p = start;
    uint32_t mc = eng->mop_count;
    WfVal vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);

    for (;;)
    {
        uint32_t push_op;
        uint8_t nk;
        while (p < end)
        {
            const uint8_t k = kinds[p];
            if (__builtin_expect(k == WF_TOK_IDENT, 1))
            {
                const uint8_t k1 = kinds[p + 1u];
                const uint32_t id = datas[p];
                const WfBind bv = binds[id];
                if (__builtin_expect(wf_bind_is_fast(bv), 1))
                {
                    vtop = bv;
                    if (__builtin_expect((uint32_t)(k1 - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST) && p + 1u < end, 1))
                    {
                        p += 1u;
                        nk = k1;
                        goto wf_push_binop;
                    }
                    if (p + 1u == end)
                    {
                        p = end;
                        push_op = 0u;
                        goto wf_reduce;
                    }
                    if (k1 == WF_TOK_ARROW && p + 2u < end)
                    {
                        p += 1u;
                    wf_resolve_arrow:;
                        if (__builtin_expect((vtop & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u &&
                                             (wf_val_type(vtop) & BUSTER_WF_TY_ARRAY) == 0u, 1))
                        {
                            vtop = wf_member_lookup(eng, wf_val_struct_id(vtop), datas[p + 1u]) | (uint64_t)wf_val_reg(vtop);
                            p += 2u;
                            if (p == end)
                            {
                                push_op = 0u;
                                goto wf_reduce;
                            }
                            nk = kinds[p];
                            if (__builtin_expect((uint32_t)(nk - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST), 1))
                            {
                                goto wf_push_binop;
                            }
                        }
                        break;
                    }
                    if (__builtin_expect(k1 == WF_TOK_LPAREN, 0)) goto wf_ident_call;
                }
                else
                {
                    if (__builtin_expect(k1 == WF_TOK_LPAREN && p + 1u < end, 0))
                    {
                    wf_ident_call:;
                        eng->mop_count = mc;
                        const WfExprRes cr = wf_expr_call_cold(eng, p, end, (outer_live << 4) | ((d_osp >> 8) & 15u), (reg_base << 16) | (vsp << 8) | (otop != 0u ? 1u : 0u));
                        if ((cr.next_p & UINT32_C(0x80000000)) != 0u) return cr.v;
                        vtop = cr.v;
                        p = cr.next_p;
                        mc = eng->mop_count;
                        break;
                    }
                    const uint32_t bk = wf_bind_sym_kind(bv);
                    if (__builtin_expect((uint32_t)(bk - WF_SYM_GLOBAL_DATA) <= 2u, 1))
                    {
                        const uint32_t bty = wf_val_type(bv);
                        const uint32_t bsym = (uint32_t)(bv >> 32);
                        const uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[id];
                        const uint8_t sreg_v = sreg[vsp];
                        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_RIP, 3u, sreg_v, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                        const uint32_t fl = (bty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
                        vtop = wf_val_pack(sreg_v, fl, bty, 0);
                    }
                    else
                    {
                        eng->mop_count = mc;
                        vtop = wf_leaf_slow(eng, p, sreg[vsp]);
                        mc = eng->mop_count;
                    }
                }
                if (__builtin_expect(k1 == WF_TOK_LBRACKET && p + 1u < end, 0))
                {
                    eng->mop_count = mc;
                    const WfExprRes ir = wf_expr_index_cold(eng, vtop, p + 1u, end, (reg_base << 8) | vsp, outer_live);
                    vtop = ir.v;
                    p = ir.next_p;
                    mc = eng->mop_count;
                    break;
                }
                p += 1u;
                break;
            }
            if (k == WF_TOK_INT)
            {
                vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)datas[p]);
                p += 1u;
                if (p < end)
                {
                    nk = kinds[p];
                    if (__builtin_expect((uint32_t)(nk - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST), 1))
                    {
                        goto wf_push_binop;
                    }
                    break;
                }
                push_op = 0u;
                goto wf_reduce;
            }
            if (__builtin_expect(k == WF_TOK_KW_EXTENSION, 0))
            {
                p += 1u;
                continue;
            }
            if (k == WF_TOK_LPAREN)
            {
                const uint8_t k1 = kinds[p + 1u];
                if (__builtin_expect(k1 == WF_TOK_IDENT, 1))
                {
                    const WfBind bv = binds[datas[p + 1u]];
                    if (__builtin_expect(wf_bind_is_fast(bv), 1))
                    {
                        const uint8_t k2 = kinds[p + 2u];
                        if (__builtin_expect((uint32_t)(k2 - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST) && p + 2u < end, 1))
                        {
                            d_osp += 0x100000u;
                            vtop = bv;
                            p += 2u;
                            nk = k2;
                            goto wf_push_binop;
                        }
                        if (__builtin_expect(k2 != WF_TOK_LPAREN, 1))
                        {
                            d_osp += 0x100000u;
                            vtop = bv;
                            if (k2 == WF_TOK_ARROW && p + 3u < end)
                            {
                                p += 2u;
                                goto wf_resolve_arrow;
                            }
                            p += 2u;
                            break;
                        }
                    }
                    else if (wf_bind_sym_kind(bv) == WF_SYM_TYPEDEF)
                    {
                        uint32_t cty = wf_val_type(bv);
                        uint32_t cp = p + 2u;
                        const bool plain_td = (cty & BUSTER_WF_TY_ARRAY) == 0u && !wf_ty_is_fnptr(cty);
                        if (plain_td && cp < end && kinds[cp] == WF_TOK_STAR) { cty = wf_ty_ptr(cty, 0u); cp += 1u; }
                        if (plain_td && cp < end && kinds[cp] == WF_TOK_RPAREN &&
                            !(cp + 1u < end && kinds[cp + 1u] == WF_TOK_LBRACE) &&
                            ((d_osp >> 12) & 15u) < 15u)
                        {
                            ef->cast_tys[(d_osp >> 12) & 15u] = cty;
                            d_osp += 0x1000u;
                            if (otop != 0u)
                            {
                                ef->ostack[d_osp & 0x3fu] = otop;
                                d_osp += 1u;
                            }
                            otop = (d_osp & 0xfff00000u) | 0xe0100u | 0xfeu;
                            p = cp + 1u;
                            continue;
                        }
                        goto wf_parse_cast_general;
                    }
                }
                else if (__builtin_expect(k1 == WF_TOK_LBRACE || wf_can_start_type(eng, k1, datas[p + 1u]), 0))
                {
                    if (__builtin_expect(k1 == WF_TOK_LBRACE, 0))
                    {
                        uint32_t tp = p;
                        eng->mop_count = mc;
                        vtop = wf_expr_stmt_expr_wrap_cold(eng, tp, end, sreg[vsp], outer_live, vsp, &tp);
                        p = tp;
                        mc = eng->mop_count;
                        break;
                    }
                wf_parse_cast_general:;
                    uint32_t cty = 0u;
                    eng->mop_count = mc;
                    const uint32_t cnext = wf_parse_type_name_cold(eng, p + 1u, end, &cty);
                    mc = eng->mop_count;
                    if (cnext != 0u)
                    {
                        if (__builtin_expect(cnext < end && kinds[cnext] == WF_TOK_LBRACE, 0))
                        {
                            uint32_t tp = p;
                            eng->mop_count = mc;
                            vtop = wf_expr_compound_lit_cold(eng, cty, cnext, end, &tp);
                            p = tp;
                            mc = eng->mop_count;
                            break;
                        }
                        if (__builtin_expect(((d_osp >> 12) & 15u) < 15u, 1))
                        {
                            ef->cast_tys[(d_osp >> 12) & 15u] = cty;
                            d_osp += 0x1000u;
                            if (otop != 0u)
                            {
                                ef->ostack[d_osp & 0x3fu] = otop;
                                d_osp += 1u;
                            }
                            otop = (d_osp & 0xfff00000u) | 0xe0100u | 0xfeu;
                        }
                        p = cnext;
                        continue;
                    }
                }
                d_osp += 0x100000u;
                p += 1u;
                continue;
            }
            if (k < 64u && wf_unary_cand_lut[k] != 0u)
            {
                if (otop != 0u)
                {
                    ef->ostack[d_osp & 0x3fu] = otop;
                    d_osp += 1u;
                }
                otop = (d_osp & 0xfff00000u) | 0xe0100u | (uint32_t)k;
                p += 1u;
                continue;
            }
            if (__builtin_expect(k >= WF_TOK_KW_SIZEOF || k == WF_TOK_LAND || (k == WF_TOK_STR && p + 1u < end && kinds[p + 1u] == WF_TOK_STR), 0))
            {
                uint32_t tp = p;
                eng->mop_count = mc;
                vtop = wf_expr_rare_atom_cold(eng, tp, end, sreg[vsp], outer_live, &tp);
                p = tp;
                mc = eng->mop_count;
                break;
            }
            eng->mop_count = mc;
            vtop = wf_leaf_slow(eng, p, sreg[vsp]);
            mc = eng->mop_count;
            p += 1u;
            break;
        }

    wf_after_atom:
        push_op = 0u;
        if (p < end)
        {
            nk = kinds[p];
            if (__builtin_expect((uint32_t)(nk - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST), 1))
            {
            wf_push_binop:
                p += 1u;
                if (__builtin_expect((uint32_t)(nk - WF_TOK_LOR) <= 1u, 0))
                {
                    push_op = (d_osp & 0xfff00000u) | (nk == WF_TOK_LAND ? ((5u << 16) | 0x81u) : ((4u << 16) | 0x82u));
                }
                else
                {
                    push_op = (d_osp & 0xfff00000u) | wf_op_lut32[nk];
                }
            }
            else
            {
                if (nk != WF_TOK_RPAREN)
                {
                    while (p < end)
                    {
                        const uint8_t pk = kinds[p];
                        if (pk == WF_TOK_LBRACKET)
                        {
                            eng->mop_count = mc;
                            const WfExprRes ir = wf_expr_index_cold(eng, vtop, p, end, (reg_base << 8) | vsp, outer_live);
                            vtop = ir.v;
                            p = ir.next_p;
                            mc = eng->mop_count;
                            continue;
                        }
                        if (pk == WF_TOK_ARROW || pk == WF_TOK_DOT)
                        {
                            if (__builtin_expect(p + 1u < end, 1))
                            {
                                uint8_t base_reg = wf_val_reg(vtop);
                                const bool is_arr_arrow = (pk == WF_TOK_ARROW) && ((wf_val_type(vtop) & BUSTER_WF_TY_ARRAY) != 0u);
                                const WfVal mf = wf_member_lookup(eng, is_arr_arrow ? wf_val_arrow_struct_id(eng, vtop) : wf_val_struct_id(vtop), datas[p + 1u]);
                                if (pk == WF_TOK_ARROW && !is_arr_arrow)
                                {
                                    if (__builtin_expect((vtop & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u, 0))
                                    {
                                        const uint8_t tmp = sreg[vsp];
                                        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, tmp, base_reg, 0u, 0u, wf_val_disp(vtop)));
                                        base_reg = tmp;
                                    }
                                    vtop = mf | (uint64_t)base_reg;
                                }
                                else if (is_arr_arrow && !wf_val_is_lval(vtop))
                                {
                                    vtop = mf | (uint64_t)base_reg;
                                }
                                else
                                {
                                    const uint64_t fl = wf_val_is_stack(vtop) ? (uint64_t)BUSTER_WF_VAL_STACK : 0u;
                                    vtop = (mf | (uint64_t)base_reg | fl) + (vtop & UINT64_C(0xffffffff00000000));
                                }
                                p += 2u;
                                continue;
                            }
                            p += 1u;
                            continue;
                        }
                        if (__builtin_expect(pk == WF_TOK_LPAREN, 0))
                        {
                            uint32_t tp = p;
                            eng->mop_count = mc;
                            vtop = wf_expr_indirect_call_cold(eng, vtop, tp, end, sreg[vsp], outer_live, vsp, &tp);
                            p = tp;
                            mc = eng->mop_count;
                            continue;
                        }
                        if (__builtin_expect(pk == WF_TOK_INC || pk == WF_TOK_DEC, 0))
                        {
                            eng->mop_count = mc;
                            vtop = wf_emit_post_incdec_cold(eng, vtop, pk == WF_TOK_INC, sreg[vsp]);
                            mc = eng->mop_count;
                            p += 1u;
                            continue;
                        }
                        break;
                    }
                }
                while (p < end && kinds[p] == WF_TOK_RPAREN)
                {
                    if (d_osp >= 0x100000u) d_osp -= 0x100000u;
                    p += 1u;
                }
                if (p < end)
                {
                    nk = kinds[p];
                    if (__builtin_expect((uint32_t)(nk - WF_TOK_BINOP_FIRST) <= (uint32_t)(WF_TOK_BINOP_LAST - WF_TOK_BINOP_FIRST), 1))
                    {
                        goto wf_push_binop;
                    }
                    if (__builtin_expect(nk == WF_TOK_QUESTION || nk == WF_TOK_COLON || nk == WF_TOK_COMMA, 0))
                    {
                        p += 1u;
                        if (nk == WF_TOK_QUESTION) push_op = (d_osp & 0xfff00000u) | (3u << 16) | 0x8000u | 0x83u;
                        else if (nk == WF_TOK_COLON) push_op = (d_osp & 0xfff00000u) | 0x84u;
                        else push_op = (d_osp & 0xfff00000u) | (1u << 16) | 0x85u;
                    }
                    else if (nk == WF_TOK_ARROW || nk == WF_TOK_DOT || nk == WF_TOK_LBRACKET || nk == WF_TOK_LPAREN || nk == WF_TOK_INC || nk == WF_TOK_DEC)
                    {
                        push_op = (d_osp & 0xfff00000u) | 0xf0000u;
                    }
                    else
                    {
                        p += 1u;
                    }
                }
            }
        }

    wf_reduce:
        while (otop > (push_op & UINT32_C(0xffff8000)))
        {
            const uint32_t op_packed = otop;
            if ((d_osp & 0x3fu) != 0u)
            {
                d_osp -= 1u;
                otop = ef->ostack[d_osp & 0x3fu];
            }
            else
            {
                otop = 0u;
            }
            if (__builtin_expect((op_packed & 0x180u) == 0u, 1))
            {
                if (__builtin_expect(vsp == 0u, 0)) break;
                vsp -= 1u;
                const WfVal lv = ef->vstack[vsp];
                const WfVal rv = vtop;
                const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : sreg[vsp];
                const uint32_t lv_lo = (uint32_t)lv;
                const uint32_t rv_lo = (uint32_t)rv;
                const uint32_t op_idx = op_packed & 15u;
                const uint32_t rv_op_sz = wf_binop_op64[op_idx | (rv_lo & 0x30u)];
                const uint32_t lv_ty = lv_lo >> 8;
                const uint32_t rv_ty = rv_lo >> 8;
                const bool sz_ok = (((lv_ty ^ rv_ty) & 1u) == 0u) ||
                                   ((lv_ty & 1u) != 0u && rv_ty == 2u && (rv_lo & BUSTER_WF_VAL_IMM) != 0u);
                if (__builtin_expect((((lv_ty & ~5u) ^ 2u) | ((rv_ty & ~5u) ^ 2u) | (rv_op_sz >> 8)) == 0u &&
                                     sz_ok &&
                                     ((lv_lo & rv_lo) & BUSTER_WF_VAL_IMM) == 0u &&
                                     (rv_lo & 0x6fu) != (uint32_t)target_reg, 1))
                {
                    const uint32_t sz_bit = (lv_ty & 1u) << 6;
                    const uint32_t is_uns_shr = (op_idx == 10u && (lv_ty & 4u) != 0u) ? 1u : 0u;
                    const uint32_t dst_sh8 = (uint32_t)target_reg << 8;
                    const uint64_t lv6 = (uint64_t)(lv_lo & 63u);
                    wf_store_mop32(eng, mc, wf_lv_base_mop[lv6] | sz_bit | dst_sh8, (uint32_t)(lv >> 32));
                    mc += (uint32_t)(lv6 != (uint64_t)target_reg);
                    wf_store_mop32(eng, mc++, (rv_op_sz - is_uns_shr) | sz_bit | dst_sh8 | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                    const uint32_t res_ty = (op_idx == 9u || op_idx == 10u) ? lv_ty : (lv_ty | rv_ty);
                    vtop = (uint64_t)target_reg | ((uint64_t)res_ty << 8);
                }
                else
                {
                    eng->mop_count = mc;
                    vtop = wf_emit_binop_slow(eng, (uint8_t)((op_packed >> 9) & 0x3fu), lv, rv, target_reg);
                    mc = eng->mop_count;
                }
            }
            else if (__builtin_expect((op_packed & 0x100u) != 0u, 1))
            {
                const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : sreg[vsp];
                const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                eng->mop_count = mc;
                if (__builtin_expect(uop == 0xfeu, 0))
                {
                    d_osp -= 0x1000u;
                    const uint32_t cty = ef->cast_tys[(d_osp >> 12) & 15u];
                    vtop = wf_emit_cast_cold(eng, vtop, cty, target_reg);
                }
                else
                {
                    vtop = wf_emit_unary_op(eng, uop, vtop, target_reg);
                }
                mc = eng->mop_count;
            }
            else
            {
                const uint32_t next_vsp = vsp > 0u ? (vsp - 1u) : 0u;
                const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : sreg[next_vsp];
                uint32_t tvsp = vsp;
                eng->mop_count = mc;
                vtop = wf_expr_sc_reduce_cold(eng, op_packed, vtop, &tvsp, target_reg, p);
                vsp = tvsp;
                mc = eng->mop_count;
            }
        }

        if (__builtin_expect((push_op & 0x80u) != 0u, 0))
        {
            uint32_t tp = p, tvsp = vsp, td_osp = d_osp, totop = otop;
            eng->mop_count = mc;
            wf_expr_sc_push_cold(eng, push_op, vtop, &tp, end, &tvsp, &td_osp, &totop, sreg);
            p = tp;
            vsp = tvsp;
            d_osp = td_osp;
            otop = totop;
            mc = eng->mop_count;
            continue;
        }
        if (__builtin_expect((push_op & 0xffffu) == 0u, 0))
        {
            if (push_op == 0u) break;
            goto wf_after_atom;
        }
        if (__builtin_expect(reg_base + vsp >= 5u, 0))
        {
            eng->mop_count = mc;
            vtop = wf_spill_vtop_cold(eng, vtop, push_op);
            mc = eng->mop_count;
        }
        ef->vstack[vsp] = vtop;
        vsp += 1u;
        if (otop != 0u)
        {
            ef->ostack[d_osp & 0x3fu] = otop;
            d_osp += 1u;
        }
        otop = push_op & ~UINT32_C(0x8000);
    }

    eng->mop_count = mc;
    return vtop;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_widen_i64_cold(WfEngine* eng, uint32_t ty, uint8_t dst_reg, uint8_t src_reg)
{
    const uint32_t sz = wf_ty_size_log2(ty);
    const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    if (sz == 0u) wf_emit_mop_fast(eng, wf_mop_pack(uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, uns ? 2u : 3u, dst_reg, src_reg, 0u, 0u, 0));
    else if (sz == 1u) wf_emit_mop_fast(eng, wf_mop_pack(uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, uns ? 2u : 3u, dst_reg, src_reg, 0u, 0u, 0));
    else if (uns) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, src_reg, 0u, 0u, 0));
    else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, dst_reg, src_reg, 0u, 0u, 0));
}

BUSTER_WF_WARM
static void wf_emit_branch_clause(WfEngine* eng, uint32_t start, uint32_t end, uint32_t target_label, bool jump_on_false, uint32_t known_cmp)
{
    if (start >= end) return;
    const uint8_t* const kinds = eng->tile->kind;
    const uint8_t* const pdepths = eng->tile->paren_depth;
    const uint32_t* const datas = eng->tile->data;
    uint32_t cmp_pos = known_cmp;

    if (cmp_pos == UINT32_MAX)
    {
        if (start + 2u <= end && kinds[start] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
        {
            wf_strip_outer_parens(kinds, pdepths, &start, &end);
        }
        // Unwrap leading `!x` or `!(...)` cleanly by flipping jump_on_false!
        while (start + 1u < end && kinds[start] == WF_TOK_LNOT)
        {
            if (start + 2u == end)
            {
                start += 1u;
                jump_on_false = !jump_on_false;
                break;
            }
            if (kinds[start + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
            {
                uint32_t ns = start + 1u;
                uint32_t ne = end;
                wf_strip_outer_parens(kinds, pdepths, &ns, &ne);
                if (ns > start + 1u)
                {
                    start = ns;
                    end = ne;
                    jump_on_false = !jump_on_false;
                    continue;
                }
            }
            break;
        }
        const uint32_t slen = end - start;
        if (slen == 1u && kinds[start] == WF_TOK_IDENT)
        {
            const WfBind lb = eng->binds[datas[start]];
            if (wf_bind_is_fast(lb) && !wf_val_is_imm(lb))
            {
                const uint32_t lty = wf_val_type(lb);
                if (!wf_ty_is_float(lty) && !wf_ty_is_i128(lty) && !wf_ty_is_ldouble(lty) && (lty & BUSTER_WF_TY_ARRAY) == 0u)
                {
                    const uint32_t sz = wf_ty_size_log2(lty);
                    const uint32_t rsz = sz < 2u ? 2u : sz;
                    uint8_t reg = WF_REG_RAX;
                    if ((lb & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u) reg = wf_val_reg(lb);
                    else wf_emit_load_lval(eng, lb, WF_REG_RAX);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, reg, reg, 0u, 0u, 0));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, jump_on_false ? WF_CC_E : WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)target_label));
                    return;
                }
            }
        }
        cmp_pos = end;
        if (slen == 3u && kinds[start] <= WF_TOK_INT && kinds[start + 2u] <= WF_TOK_INT &&
            (uint32_t)(kinds[start + 1u] - WF_TOK_EQ) < 6u)
        {
            cmp_pos = start + 1u;
        }
        else if (slen >= 3u)
        {
            const uint8_t base_pd = pdepths[start] - (kinds[start] == WF_TOK_LPAREN ? 1u : 0u);
            const __m512i v_bpd = _mm512_set1_epi8((char)base_pd);
            const __m512i v_eq = _mm512_set1_epi8((char)WF_TOK_EQ);
            const __m512i v_6 = _mm512_set1_epi8(6);
            const __m512i v_asgn = _mm512_set1_epi8((char)WF_TOK_ASSIGN);
            const __m512i v_asgn_rng = _mm512_set1_epi8((char)(WF_TOK_LAND - WF_TOK_ASSIGN));
            const __m512i v_qmark = _mm512_set1_epi8((char)WF_TOK_QUESTION);
            const __m512i v_comma = _mm512_set1_epi8((char)WF_TOK_COMMA);
            bool fusable = true;
            for (uint32_t q = start; q < end; q += 64u)
            {
                const uint32_t rem = end - q;
                const __mmask64 valid = rem >= 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << rem) - 1u));
                const __mmask64 at_pd = _mm512_mask_cmpeq_epi8_mask(valid, _mm512_loadu_si512((const void*)(pdepths + q)), v_bpd);
                if (at_pd != 0)
                {
                    const __m512i vk = _mm512_loadu_si512((const void*)(kinds + q));
                    const uint64_t bad = (uint64_t)_mm512_mask_cmple_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_asgn), v_asgn_rng) |
                                         (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_qmark) |
                                         (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_comma);
                    if (bad != 0u) { fusable = false; break; }
                    const uint64_t cmps = (uint64_t)_mm512_mask_cmplt_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_eq), v_6);
                    if (cmps != 0u)
                    {
                        if (cmp_pos != end || (cmps & (cmps - 1u)) != 0u) { fusable = false; break; }
                        cmp_pos = q + (uint32_t)__builtin_ctzll(cmps);
                    }
                }
            }
            if (!fusable) cmp_pos = end;
        }
    }

    if (cmp_pos > start && cmp_pos + 1u < end)
    {
        const uint8_t ck = kinds[cmp_pos];
        uint32_t ls = start, le = cmp_pos;
        if (ls + 2u <= le && kinds[ls] == WF_TOK_LPAREN && kinds[le - 1u] == WF_TOK_RPAREN)
        {
            wf_strip_outer_parens(kinds, pdepths, &ls, &le);
        }
        const WfVal lv = wf_lower_expr_slice_ex(eng, ls, le, WF_REG_R8, 0u);
        const uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lv));
        WfVal lv_kept = lv;
        uint8_t lreg = WF_REG_R8;
        if (__builtin_expect(wf_ty_is_i128(lty) || wf_ty_is_ldouble(lty), 0))
        {
            if (!wf_val_is_stack(lv) && wf_val_reg(lv) != WF_REG_R8)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_R8, wf_val_reg(lv), 0u, 0u, 0));
                lv_kept = (lv & ~UINT64_C(15)) | (uint64_t)WF_REG_R8;
            }
        }
        else
        {
            lreg = (lv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u ? wf_val_reg(lv) : WF_REG_R8;
            if ((lv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u) wf_emit_load_lval(eng, lv, WF_REG_R8);
        }
        const uint32_t rv_live = (lreg != WF_REG_RBX && lreg < WF_REG_R12) ? (UINT32_C(1) << lreg) : 0u;
        const WfVal rv = wf_lower_expr_slice_ex(eng, cmp_pos + 1u, end, WF_REG_R9, rv_live);
        const uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rv));
        if (__builtin_expect(wf_ty_is_float(lty) || wf_ty_is_float(rty) || wf_ty_is_i128(lty) || wf_ty_is_i128(rty) ||
                             wf_ty_is_ldouble(lty) || wf_ty_is_ldouble(rty), 0))
        {
            const WfVal lhs_arg = (wf_ty_is_i128(lty) || wf_ty_is_ldouble(lty)) ? lv_kept : wf_val_pack(lreg, 0u, lty, 0);
            (void)wf_emit_binop_slow(eng, ck, lhs_arg, rv, WF_REG_RAX);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, jump_on_false ? WF_CC_E : WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)target_label));
            return;
        }
        const uint32_t common = wf_ty_common(lty, rty);
        const uint32_t csz = wf_ty_size_log2(common);
        const uint32_t rsz = csz < 2u ? 2u : csz;
        const uint32_t is_uns = (common & BUSTER_WF_TY_UNSIGNED) != 0u ? 1u : 0u;
        if (__builtin_expect(rsz == 3u && wf_ty_size_log2(lty) < 3u, 0))
        {
            wf_emit_widen_i64_cold(eng, lty, WF_REG_R8, lreg);
            lreg = WF_REG_R8;
        }
        if (wf_val_is_imm(rv))
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, rsz, lreg, 0u, 0u, 0u, wf_val_disp(rv)));
        }
        else if (wf_val_is_lval(rv) && wf_ty_size_log2(rty) == rsz &&
                 !wf_ty_is_bitfield(wf_val_type(rv)) && (rty & BUSTER_WF_TY_ARRAY) == 0u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_MEM, rsz, lreg, wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv), 0u, 0u, wf_val_disp(rv)));
        }
        else
        {
            uint8_t rreg = (rv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u ? wf_val_reg(rv) : WF_REG_R9;
            if ((rv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u) wf_emit_load_lval(eng, rv, WF_REG_R9);
            if (__builtin_expect(rsz == 3u && wf_ty_size_log2(rty) < 3u, 0))
            {
                wf_emit_widen_i64_cold(eng, rty, WF_REG_R9, rreg);
                rreg = WF_REG_R9;
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RR, rsz, lreg, rreg, 0u, 0u, 0));
        }
        const uint8_t jcc = wf_inv_cc_lut[is_uns][ck - WF_TOK_EQ] ^ (uint8_t)(jump_on_false ? 0u : 1u);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, jcc, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)target_label));
        return;
    }

    const WfVal v = wf_lower_expr_slice(eng, start, end, WF_REG_RAX);
    const uint32_t vty = wf_val_type(v);
    if (__builtin_expect(wf_ty_is_i128(vty), 0))
    {
        (void)wf_emit_i128_cast_cold(eng, v, wf_ty_bool(), WF_REG_RAX);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    }
    else
    {
        wf_emit_load_lval(eng, v, WF_REG_RAX);
        if (__builtin_expect(wf_ty_is_float(vty), 0))
        {
            wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), WF_REG_RAX, WF_REG_RAX, false);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        }
        else
        {
            const uint32_t sz = wf_ty_size_log2(vty);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, sz < 2u ? 2u : sz, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        }
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, jump_on_false ? WF_CC_E : WF_CC_NE, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)target_label));
}

static inline __attribute__((always_inline)) uint32_t wf_branch_known_cmp_from_mask(
    const uint8_t* kinds, uint32_t base, uint32_t cs, uint32_t ce, uint64_t cmp_m)
{
    if (ce - cs < 3u || kinds[cs] == WF_TOK_LNOT) return UINT32_MAX;
    const uint32_t r0 = cs - base;
    const uint32_t r1 = ce - base;
    const uint64_t span = ((r1 == 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << r1) - 1u)) & (~UINT64_C(0) << r0);
    const uint64_t cm = cmp_m & span;
    if (cm == 0u)
    {
        return (kinds[cs] == WF_TOK_LPAREN && kinds[ce - 1u] == WF_TOK_RPAREN) ? UINT32_MAX : ce;
    }
    if ((cm & (cm - 1u)) == 0u) return base + (uint32_t)__builtin_ctzll(cm);
    return ce;
}

BUSTER_WF_WARM
static void wf_emit_branch_if_false_slow(WfEngine* eng, uint32_t start, uint32_t end, uint32_t false_label)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint8_t* const pdepths = eng->tile->paren_depth;
    if (start + 2u <= end && kinds[start] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
    {
        wf_strip_outer_parens(kinds, pdepths, &start, &end);
    }

    const uint32_t slen = end - start;
    if (slen >= 3u)
    {
        const uint8_t base_pd = pdepths[start] - (kinds[start] == WF_TOK_LPAREN ? 1u : 0u);
        const __m512i v_bpd = _mm512_set1_epi8((char)base_pd);
        const __m512i v_eq = _mm512_set1_epi8((char)WF_TOK_EQ);
        const __m512i v_6 = _mm512_set1_epi8(6);
        const __m512i v_asgn = _mm512_set1_epi8((char)WF_TOK_ASSIGN);
        const __m512i v_asgn_rng = _mm512_set1_epi8((char)(WF_TOK_SHR_ASSIGN - WF_TOK_ASSIGN));
        const __m512i v_lor = _mm512_set1_epi8((char)WF_TOK_LOR);
        const __m512i v_land = _mm512_set1_epi8((char)WF_TOK_LAND);
        const __m512i v_qmark = _mm512_set1_epi8((char)WF_TOK_QUESTION);
        const __m512i v_comma = _mm512_set1_epi8((char)WF_TOK_COMMA);

        // Single-pass 64-token AVX-512 fast path (~99.5% of conditions): computes &&/|| AND all per-clause cmp positions at once!
        if (__builtin_expect(slen <= 64u, 1))
        {
            const __mmask64 valid = slen == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << slen) - 1u));
            const __mmask64 at_pd = _mm512_mask_cmpeq_epi8_mask(valid, _mm512_loadu_si512((const void*)(pdepths + start)), v_bpd);
            if (at_pd != 0)
            {
                const __m512i vk = _mm512_loadu_si512((const void*)(kinds + start));
                const uint64_t bad = (uint64_t)_mm512_mask_cmple_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_asgn), v_asgn_rng) |
                                     (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_qmark) |
                                     (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_comma);
                if (__builtin_expect(bad == 0u, 1))
                {
                    uint64_t lor_m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_lor);
                    uint64_t land_m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_land);
                    const uint64_t cmp_m = (uint64_t)_mm512_mask_cmplt_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_eq), v_6);
                    if (lor_m == 0u && land_m != 0u)
                    {
                        if (__builtin_expect(__builtin_popcountll(land_m) <= 16, 1))
                        {
                            uint32_t cs = start;
                            while (land_m != 0u)
                            {
                                const uint32_t ce = start + (uint32_t)__builtin_ctzll(land_m);
                                land_m &= land_m - 1u;
                                wf_emit_branch_clause(eng, cs, ce, false_label, true,
                                                      wf_branch_known_cmp_from_mask(kinds, start, cs, ce, cmp_m));
                                cs = ce + 1u;
                            }
                            wf_emit_branch_clause(eng, cs, end, false_label, true,
                                                  wf_branch_known_cmp_from_mask(kinds, start, cs, end, cmp_m));
                            return;
                        }
                    }
                    else if (land_m == 0u && lor_m != 0u)
                    {
                        if (__builtin_expect(__builtin_popcountll(lor_m) <= 16 && eng->label_count < BUSTER_WF_MAX_LABELS, 1))
                        {
                            const uint32_t true_label = eng->label_count++;
                            uint32_t cs = start;
                            while (lor_m != 0u)
                            {
                                const uint32_t ce = start + (uint32_t)__builtin_ctzll(lor_m);
                                lor_m &= lor_m - 1u;
                                wf_emit_branch_clause(eng, cs, ce, true_label, false,
                                                      wf_branch_known_cmp_from_mask(kinds, start, cs, ce, cmp_m));
                                cs = ce + 1u;
                            }
                            wf_emit_branch_clause(eng, cs, end, false_label, true,
                                                  wf_branch_known_cmp_from_mask(kinds, start, cs, end, cmp_m));
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)true_label));
                            return;
                        }
                    }
                    else if (land_m == 0u && lor_m == 0u && cmp_m != 0u && (cmp_m & (cmp_m - 1u)) == 0u)
                    {
                        wf_emit_branch_clause(eng, start, end, false_label, true, start + (uint32_t)__builtin_ctzll(cmp_m));
                        return;
                    }
                }
            }
            wf_emit_branch_clause(eng, start, end, false_label, true, end);
            return;
        }

        uint32_t cmp_pos = end;
        uint32_t cmp_count = 0u;
        uint32_t land_pos[16];
        uint32_t n_land = 0u;
        uint32_t lor_pos[16];
        uint32_t n_lor = 0u;
        bool has_bad = false;
        for (uint32_t q = start; q < end; q += 64u)
        {
            const uint32_t rem = end - q;
            const __mmask64 valid = rem >= 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << rem) - 1u));
            const __mmask64 at_pd = _mm512_mask_cmpeq_epi8_mask(valid, _mm512_loadu_si512((const void*)(pdepths + q)), v_bpd);
            if (at_pd != 0)
            {
                const __m512i vk = _mm512_loadu_si512((const void*)(kinds + q));
                const uint64_t bad = (uint64_t)_mm512_mask_cmple_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_asgn), v_asgn_rng) |
                                     (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_qmark) |
                                     (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_comma);
                if (bad != 0u) { has_bad = true; break; }
                uint64_t lor_m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_lor);
                while (lor_m != 0u)
                {
                    if (n_lor < 16u) lor_pos[n_lor] = q + (uint32_t)__builtin_ctzll(lor_m);
                    n_lor += 1u;
                    lor_m &= lor_m - 1u;
                }
                uint64_t land_m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(at_pd, vk, v_land);
                while (land_m != 0u)
                {
                    if (n_land < 16u) land_pos[n_land] = q + (uint32_t)__builtin_ctzll(land_m);
                    n_land += 1u;
                    land_m &= land_m - 1u;
                }
                if ((n_land | n_lor) == 0u)
                {
                    const uint64_t cmps = (uint64_t)_mm512_mask_cmplt_epu8_mask(at_pd, _mm512_sub_epi8(vk, v_eq), v_6);
                    if (cmps != 0u)
                    {
                        cmp_count += (uint32_t)__builtin_popcountll(cmps);
                        cmp_pos = q + (uint32_t)__builtin_ctzll(cmps);
                    }
                }
            }
        }
        if (!has_bad)
        {
            if (n_lor == 0u && n_land > 0u && n_land <= 16u)
            {
                for (uint32_t ci = 0u; ci <= n_land; ci += 1u)
                {
                    const uint32_t cs = ci == 0u ? start : (land_pos[ci - 1u] + 1u);
                    const uint32_t ce = ci < n_land ? land_pos[ci] : end;
                    wf_emit_branch_clause(eng, cs, ce, false_label, true, UINT32_MAX);
                }
                return;
            }
            if (n_land == 0u && n_lor > 0u && n_lor <= 16u && eng->label_count < BUSTER_WF_MAX_LABELS)
            {
                const uint32_t true_label = eng->label_count++;
                for (uint32_t di = 0u; di < n_lor; di += 1u)
                {
                    const uint32_t cs = di == 0u ? start : (lor_pos[di - 1u] + 1u);
                    const uint32_t ce = lor_pos[di];
                    wf_emit_branch_clause(eng, cs, ce, true_label, false, UINT32_MAX);
                }
                wf_emit_branch_clause(eng, lor_pos[n_lor - 1u] + 1u, end, false_label, true, UINT32_MAX);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)true_label));
                return;
            }
            if (n_land == 0u && n_lor == 0u && cmp_count == 1u)
            {
                wf_emit_branch_clause(eng, start, end, false_label, true, cmp_pos);
                return;
            }
        }
    }
    wf_emit_branch_clause(eng, start, end, false_label, true, end);
}

static inline __attribute__((always_inline)) bool wf_ty_is_fast_branch_scalar(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_ARRAY)) == 0u &&
           ((t & BUSTER_WF_TY_PTR_MASK) != 0u || (t & BUSTER_WF_TY_STRUCT) == 0u);
}

// Ultra-compact L1I hot branch emitter: shared CMP+JCC & TEST+JCC tails, SWAR64 7-tok `(x & imm) cmp imm`!
BUSTER_WF_HOT_BE_PM
static void wf_emit_branch_if_false(WfEngine* eng, uint32_t start, uint32_t end, uint32_t false_label)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    const uint32_t slen = end - start;

    WfVal cmp_lv = 0u;
    WfVal cmp_rv = 0u;
    uint32_t cmp_sz = 2u;
    uint32_t cmp_uns = 0u;
    uint8_t cmp_ck = 0u;

    WfVal tst_v = 0u;
    uint32_t tst_sz = 2u;
    bool tst_inv = false;

    // Ultra-fast branch-free 3-token condition (`i < lim`, `p == 0`, `u32 == 0`, `i64 < 0`, `p == q`):
    if (slen == 3u && kinds[start] <= WF_TOK_INT && kinds[start + 2u] <= WF_TOK_INT &&
        (uint32_t)(kinds[start + 1u] - WF_TOK_EQ) < 6u)
    {
        const uint8_t ck_off = (uint8_t)(kinds[start + 1u] - WF_TOK_EQ);
        const uint8_t kl = kinds[start];
        const uint8_t kr = kinds[start + 2u];
        const WfVal lv = (kl == WF_TOK_INT) ? wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[start]) : eng->binds[datas[start]];
        const WfVal rv = (kr == WF_TOK_INT) ? wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[start + 2u]) : eng->binds[datas[start + 2u]];
        if ((kl == WF_TOK_INT || wf_bind_is_fast(lv)) && (kr == WF_TOK_INT || wf_bind_is_fast(rv)))
        {
            if (__builtin_expect(((((uint32_t)lv ^ 0x200u) | ((uint32_t)rv ^ 0x200u)) & 0xffffff00u) == 0u, 1))
            {
                cmp_lv = lv;
                cmp_rv = rv;
                cmp_sz = 2u;
                cmp_uns = 0u;
                cmp_ck = ck_off;
                goto wf_emit_cmp_jcc;
            }
            const uint32_t lty = wf_val_type(lv);
            const uint32_t rty = wf_val_type(rv);
            if (wf_ty_is_fast_branch_scalar(lty) && wf_ty_is_fast_branch_scalar(rty))
            {
                const uint32_t lsz = wf_ty_size_log2(lty);
                const uint32_t rsz = wf_ty_size_log2(rty);
                if ((lsz == rsz && lsz >= 2u) || (lsz == 3u && wf_val_is_imm(rv)))
                {
                    cmp_lv = lv;
                    cmp_rv = rv;
                    cmp_sz = lsz;
                    cmp_uns = ((lty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u ||
                               (!wf_val_is_imm(rv) && (rty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u))
                                  ? 1u
                                  : 0u;
                    cmp_ck = ck_off;
                    goto wf_emit_cmp_jcc;
                }
            }
        }
    }
    // Ultra-fast `if (x)` / `if (!x)` for local/param integer or pointer:
    else if ((slen == 1u && kinds[start] == WF_TOK_IDENT) ||
             (slen == 2u && kinds[start] == WF_TOK_LNOT && kinds[start + 1u] == WF_TOK_IDENT))
    {
        const bool inv = (slen == 2u);
        const WfBind lb = eng->binds[datas[start + (uint32_t)inv]];
        const uint32_t lty = wf_val_type(lb);
        if (wf_bind_is_fast(lb) && wf_ty_is_fast_branch_scalar(lty))
        {
            const uint32_t sz = wf_ty_size_log2(lty);
            if (sz >= 2u || wf_val_is_lval(lb))
            {
                tst_v = lb;
                tst_sz = sz < 2u ? 2u : sz;
                tst_inv = inv;
                goto wf_emit_test_jcc;
            }
        }
    }
    else if (slen == 7u && (uint32_t)(kinds[start + 5u] - WF_TOK_EQ) < 6u)
    {
        uint64_t sig8 = 0u;
        memcpy(&sig8, kinds + start, 8u);
        const uint64_t pat7 = (uint64_t)WF_TOK_LPAREN | ((uint64_t)WF_TOK_IDENT << 8) | ((uint64_t)WF_TOK_AMP << 16) |
                              ((uint64_t)WF_TOK_INT << 24) | ((uint64_t)WF_TOK_RPAREN << 32) | ((uint64_t)WF_TOK_INT << 48);
        if ((sig8 & UINT64_C(0x00ff00ffffffffff)) == pat7)
        {
            const uint8_t ck = kinds[start + 5u];
            const WfBind lb = eng->binds[datas[start + 1u]];
            if (__builtin_expect(wf_val_type(lb) == 2u && wf_bind_is_fast(lb) && !wf_val_is_imm(lb), 1))
            {
                uint32_t mc = eng->mop_count;
                wf_store_mop32(eng, mc++, wf_lv_base_mop[(uint32_t)lb & 63u] | ((uint32_t)WF_REG_R8 << 8), (uint32_t)(lb >> 32));
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_AND_RI, 2u, WF_REG_R8, 0u, 0u, 0u, (int32_t)datas[start + 3u]));
                const int32_t rhs_imm = (int32_t)datas[start + 6u];
                wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_CMP_RI, 2u, WF_REG_R8, 0u, 0u, 0u, rhs_imm));
                mc += (uint32_t)(rhs_imm != 0 || (ck != WF_TOK_EQ && ck != WF_TOK_NE));
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, wf_inv_cc_lut[0][ck - WF_TOK_EQ], BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
                eng->mop_count = mc;
                return;
            }
        }
    }
    else if ((slen == 3u || slen == 4u || slen == 5u) &&
             ((kinds[start] == WF_TOK_IDENT && kinds[start + 1u] == WF_TOK_ARROW && kinds[start + 2u] == WF_TOK_IDENT) ||
              (slen == 4u && kinds[start] == WF_TOK_LNOT && kinds[start + 1u] == WF_TOK_IDENT &&
               kinds[start + 2u] == WF_TOK_ARROW && kinds[start + 3u] == WF_TOK_IDENT)))
    {
        const bool inv = (kinds[start] == WF_TOK_LNOT);
        const uint32_t bs = inv ? (start + 1u) : start;
        const WfBind pb = eng->binds[datas[bs]];
        if (__builtin_expect(wf_bind_is_local_reg(pb) && (wf_val_type(pb) & BUSTER_WF_TY_PTR_MASK) != 0u &&
                             (wf_val_type(pb) & BUSTER_WF_TY_ARRAY) == 0u, 1))
        {
            const WfVal mf = wf_member_lookup(eng, wf_val_struct_id(pb), datas[bs + 2u]);
            const uint32_t mty = wf_val_type(mf);
            if (__builtin_expect(wf_ty_is_fast_branch_scalar(mty), 1))
            {
                const WfVal lv = mf | (uint64_t)wf_val_reg(pb);
                const uint32_t lsz = wf_ty_size_log2(mty);
                if (slen == 3u || inv)
                {
                    tst_v = lv;
                    tst_sz = lsz < 2u ? 2u : lsz;
                    tst_inv = inv;
                    goto wf_emit_test_jcc;
                }
                if (slen == 5u && (uint32_t)(kinds[start + 3u] - WF_TOK_EQ) < 6u && kinds[start + 4u] <= WF_TOK_INT)
                {
                    const uint8_t kr = kinds[start + 4u];
                    const WfVal rv = (kr == WF_TOK_INT) ? wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[start + 4u]) : eng->binds[datas[start + 4u]];
                    if (kr == WF_TOK_INT || wf_bind_is_fast(rv))
                    {
                        const uint32_t rty = wf_val_type(rv);
                        const uint32_t rsz = wf_ty_size_log2(rty);
                        if (wf_ty_is_fast_branch_scalar(rty) &&
                            ((lsz == 3u && (rsz == 3u || kr == WF_TOK_INT)) || (lsz <= 2u && rsz == 2u)))
                        {
                            cmp_lv = lv;
                            cmp_rv = rv;
                            cmp_sz = lsz == 3u ? 3u : 2u;
                            cmp_uns = (cmp_sz == 3u)
                                          ? (((mty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u ||
                                              (kr != WF_TOK_INT && (rty & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PTR_MASK)) != 0u)) ? 1u : 0u)
                                          : (((lsz == 2u && (mty & BUSTER_WF_TY_UNSIGNED) != 0u) || (rty & BUSTER_WF_TY_UNSIGNED) != 0u) ? 1u : 0u);
                            cmp_ck = (uint8_t)(kinds[start + 3u] - WF_TOK_EQ);
                            goto wf_emit_cmp_jcc;
                        }
                    }
                }
            }
        }
    }

    wf_emit_branch_if_false_slow(eng, start, end, false_label);
    return;

wf_emit_cmp_jcc:;
    {
        uint8_t lreg = WF_REG_R8;
        if ((cmp_lv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u) lreg = wf_val_reg(cmp_lv);
        else wf_emit_load_lval(eng, cmp_lv, WF_REG_R8);
        static const uint32_t cmp_op_lut[4] = {
            WF_MOP_CMP_RR,
            WF_MOP_CMP_MEM,
            WF_MOP_CMP_RI,
            WF_MOP_CMP_MEM,
        };
        uint32_t mc = eng->mop_count;
        wf_store_mop32(eng, mc++, cmp_op_lut[(cmp_rv >> 4) & 3u] | (cmp_sz << 6) | ((uint32_t)lreg << 8) | ((uint32_t)(cmp_rv & 15u) << 12), (uint32_t)(cmp_rv >> 32));
        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, wf_inv_cc_lut[cmp_uns][cmp_ck], BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
        eng->mop_count = mc;
        return;
    }

wf_emit_test_jcc:;
    {
        uint8_t reg = WF_REG_RAX;
        if ((tst_v & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u) reg = wf_val_reg(tst_v);
        else wf_emit_load_lval(eng, tst_v, WF_REG_RAX);
        uint32_t mc = eng->mop_count;
        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_TEST_RR, tst_sz, reg, reg, 0u, 0u, 0));
        wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, tst_inv ? WF_CC_NE : WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
        eng->mop_count = mc;
        return;
    }
}

static inline __attribute__((always_inline)) void wf_bind_push(WfEngine* eng, uint32_t ident_id, WfBind nb)
{
    const uint32_t uc = eng->undo_count;
    if (__builtin_expect(uc < BUSTER_WF_MAX_UNDO, 1))
    {
        const WfBind prev = eng->binds[ident_id];
        eng->undo[uc].ident_id = ident_id;
        eng->undo[uc].prev = prev;
        eng->undo_count = uc + 1u;
#if BUSTER_WF_ENABLE_TRACE
        if (__builtin_expect(eng->trace_on != 0u, 0))
        {
            wf_census_bind_local_cold(eng, prev, nb);
        }
#endif
    }
    else
    {
        wf_fail_cold(eng, "local binding undo log capacity exceeded");
    }
    eng->binds[ident_id] = nb;
}

static inline __attribute__((always_inline)) void wf_bind_pop_to(WfEngine* eng, uint32_t mark)
{
    uint32_t uc = eng->undo_count;
    WfBind* const binds = eng->binds;
    const WfUndo* const undo = eng->undo;
#pragma clang loop unroll(disable) vectorize(disable)
    while (uc > mark)
    {
        uc -= 1u;
        binds[undo[uc].ident_id] = undo[uc].prev;
    }
    eng->undo_count = uc;
}

static inline __attribute__((always_inline)) void wf_ctrl_push(WfCtrlFrame* fr, uint8_t kind, uint8_t bd,
                                                               uint32_t lbl_head, uint32_t lbl_end,
                                                               uint32_t step_start, uint32_t step_end, uint32_t undo_mark)
{
    fr->step_start = step_start;
    fr->step_end = step_end;
    fr->lbl_head = (uint16_t)lbl_head;
    fr->lbl_end = (uint16_t)lbl_end;
    fr->undo_mark = (uint16_t)undo_mark;
    fr->kind = kind;
    fr->target_bdepth = bd;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_is_addr_taken_slow_cold(const uint32_t* at_ids, uint32_t nat, uint32_t id)
{
    if (__builtin_expect(nat > 64u, 0)) return true;
#pragma clang loop vectorize(disable) unroll(disable)
    for (uint32_t i = 0u; i < nat; i += 1u)
    {
        if (at_ids[i] == id) return true;
    }
    return false;
}

static inline __attribute__((always_inline)) bool wf_is_addr_taken(const uint32_t* at_ids, uint32_t nat, uint32_t id)
{
    if (__builtin_expect(nat == 0u, 1)) return false;
    return wf_is_addr_taken_slow_cold(at_ids, nat, id);
}

static inline __attribute__((always_inline)) bool wf_is_addr_taken_fast(const WfEngine* eng, uint32_t id)
{
    if (__builtin_expect(((eng->fn_at_bloom >> (id & 63u)) & 1u) == 0u, 1)) return false;
    return wf_is_addr_taken_slow_cold(eng->addr_taken_ids, eng->fn_nat, id);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_get_goto_label_cold(WfEngine* eng, uint32_t ident_id)
{
    for (uint32_t i = 0u; i < eng->goto_label_count; i += 1u)
    {
        if (eng->goto_labels[i].ident_id == ident_id) return eng->goto_labels[i].label_id;
    }
    eng->fn_pad0 = 1u;
    const uint32_t lbl = eng->label_count++;
    if (eng->goto_label_count < BUSTER_WF_MAX_GOTO_LABELS)
    {
        eng->goto_labels[eng->goto_label_count++] = (WfGotoLabel){ .ident_id = ident_id, .label_id = lbl };
    }
    else
    {
        wf_fail_cold(eng, "goto label table capacity exceeded");
    }
    return lbl;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_goto_label_cold(WfEngine* eng, uint32_t ident_id)
{
    const uint32_t lbl = wf_get_goto_label_cold(eng, ident_id);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl));
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_switch_dispatch_cold(WfEngine* eng)
{
    if (eng->switch_depth == 0u) return;
    const WfSwitchFrame sf = eng->switch_stack[--eng->switch_depth];
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)sf.end_lbl));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)sf.dispatch_lbl));
    const uint32_t csz = wf_ty_size_log2(sf.cond_ty);
    const uint32_t rsz = csz < 2u ? 2u : csz;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, rsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sf.sw_slot));
    for (uint32_t i = sf.case_start; i < eng->switch_case_count; i += 1u)
    {
        wf_maybe_flush_mops(eng);
        const WfSwitchCase sc = eng->switch_cases[i];
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, rsz, WF_REG_RAX, 0u, 0u, 0u, (int32_t)sc.val));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)sc.label_id));
    }
    const uint32_t def_lbl = sf.default_lbl != UINT32_MAX ? sf.default_lbl : sf.end_lbl;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)def_lbl));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)sf.end_lbl));
    eng->switch_case_count = sf.case_start;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_brace_elems_cold(WfEngine* eng, uint32_t lbrace_pos, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t q = lbrace_pos + 1u;
    uint32_t cur_idx = 0u;
    uint32_t max_cnt = 0u;
    uint32_t bd = 1u;
    const uint8_t base_pd = pdepths[lbrace_pos];
    bool at_elem_start = true;
    while (q < limit && bd > 0u)
    {
        const uint8_t k = kinds[q];
        if (k == WF_TOK_RBRACE)
        {
            bd -= 1u;
            if (bd == 0u) break;
            q += 1u;
            continue;
        }
        if (bd == 1u && at_elem_start)
        {
            if (k == WF_TOK_RAW_BYTES)
            {
                // A compact run includes the comma after its last element.
                cur_idx += eng->raw_bytes[tile->data[q]].length;
                if (cur_idx > max_cnt) max_cnt = cur_idx;
                q += 1u;
                continue;
            }
            at_elem_start = false;
            if (k == WF_TOK_LBRACKET)
            {
                uint32_t np = q + 1u;
                int64_t di = wf_eval_const_expr_cold(eng, np, limit, &np);
                if (np + 2u < limit && kinds[np] == WF_TOK_DOT && kinds[np + 1u] == WF_TOK_DOT && kinds[np + 2u] == WF_TOK_DOT)
                {
                    np += 3u;
                    di = wf_eval_const_expr_cold(eng, np, limit, &np);
                }
                if (di >= 0) cur_idx = (uint32_t)di;
                if (np < limit && kinds[np] == WF_TOK_RBRACKET) np += 1u;
                if (np < limit && kinds[np] == WF_TOK_ASSIGN) np += 1u;
                q = np;
                if (cur_idx + 1u > max_cnt) max_cnt = cur_idx + 1u;
                continue;
            }
            if (cur_idx + 1u > max_cnt) max_cnt = cur_idx + 1u;
        }
        if (k == WF_TOK_LBRACE)
        {
            bd += 1u;
            q += 1u;
            continue;
        }
        if (k == WF_TOK_COMMA && bd == 1u && pdepths[q] == base_pd)
        {
            cur_idx += 1u;
            at_elem_start = true;
            q += 1u;
            continue;
        }
        q += 1u;
    }
    return max_cnt > 0u ? max_cnt : 1u;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_adj_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* dst, uint32_t dst_cap)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;
    uint32_t cur = 0u;
    while (p < limit && kinds[p] == WF_TOK_STR)
    {
        const uint32_t d = datas[p];
        const uint8_t* const sp = eng->src + d + 1u;
        const __m512i v = _mm512_loadu_si512((const void*)sp);
        const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
        const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
        if (__builtin_expect(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm))), 1))
        {
            const uint32_t slen = (uint32_t)__builtin_ctzll(qm);
            const uint32_t cp = (cur + slen <= dst_cap) ? slen : (cur < dst_cap ? (dst_cap - cur) : 0u);
            if (cp > 0u)
            {
                const __mmask64 km = (__mmask64)((UINT64_C(1) << cp) - 1u);
                _mm512_mask_storeu_epi8(dst + cur, km, v);
                cur += cp;
            }
            p += 1u;
            continue;
        }
        const uint32_t rl = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
        const uint32_t slen = rl >= 2u ? rl - 2u : 0u;
        if (cur + slen <= dst_cap)
        {
            cur += wf_unescape_str_cold(sp, slen, dst + cur);
        }
        else if (cur < dst_cap)
        {
            uint8_t tmp[512];
            const uint32_t chunk = slen < sizeof(tmp) ? wf_unescape_str_cold(sp, slen, tmp) : 0u;
            const uint32_t cp = (cur + chunk <= dst_cap) ? chunk : (dst_cap - cur);
            memcpy(dst + cur, tmp, cp);
            cur += cp;
        }
        p += 1u;
    }
    *pos_io = p;
    return cur;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_utf8_to_utf32_cold(const uint8_t* src, uint32_t nbytes, uint32_t* out, uint32_t out_cap)
{
    uint32_t n = 0u;
    uint32_t i = 0u;
    while (i < nbytes)
    {
        uint32_t cp = src[i];
        if ((cp & 0x80u) == 0u)
        {
            i += 1u;
        }
        else if ((cp & 0xe0u) == 0xc0u && i + 1u < nbytes)
        {
            cp = ((cp & 0x1fu) << 6) | (uint32_t)(src[i + 1u] & 0x3fu);
            i += 2u;
        }
        else if ((cp & 0xf0u) == 0xe0u && i + 2u < nbytes)
        {
            cp = ((cp & 0x0fu) << 12) | ((uint32_t)(src[i + 1u] & 0x3fu) << 6) | (uint32_t)(src[i + 2u] & 0x3fu);
            i += 3u;
        }
        else if ((cp & 0xf8u) == 0xf0u && i + 3u < nbytes)
        {
            cp = ((cp & 0x07u) << 18) | ((uint32_t)(src[i + 1u] & 0x3fu) << 12) |
                 ((uint32_t)(src[i + 2u] & 0x3fu) << 6) | (uint32_t)(src[i + 3u] & 0x3fu);
            i += 4u;
        }
        else
        {
            i += 1u;
        }
        if (out != NULL && n < out_cap) out[n] = cp;
        n += 1u;
    }
    return n;
}

BUSTER_WF_PRESERVE_COLD
static WfInitFrame wf_make_init_frame_cold(WfEngine* eng, int32_t base_off, uint32_t ty, bool has_brace)
{
    WfInitFrame fr;
    memset(&fr, 0, sizeof(fr));
    fr.ty = ty;
    fr.base_off = base_off;
    fr.has_brace = has_brace;
    if ((ty & BUSTER_WF_TY_ARRAY) != 0u)
    {
        fr.is_array = true;
        const uint32_t aid = wf_ty_arr_id(ty);
        if (aid != 0u && aid <= eng->arr_count)
        {
            fr.count = eng->arr_info[aid].elem_count;
            fr.stride = eng->arr_info[aid].elem_stride;
            fr.elem_ty = eng->arr_info[aid].elem_type;
        }
        else
        {
            fr.elem_ty = wf_ty_deref(ty);
            fr.stride = wf_type_byte_size(eng, fr.elem_ty);
            fr.count = 0u;
        }
    }
    else if ((ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        wf_ensure_struct_parsed(eng, sid);
        if (sid > 0u && sid <= eng->struct_count && eng->structs[sid].is_vector)
        {
            fr.is_array = true;
            fr.elem_ty = eng->structs[sid].vec_elem_ty;
            fr.stride = wf_type_byte_size(eng, fr.elem_ty);
            fr.count = fr.stride != 0u ? (eng->structs[sid].size / fr.stride) : 0u;
        }
        else
        {
            fr.is_struct = true;
            fr.cur_fi = sid <= eng->struct_count ? eng->structs[sid].first_field : 0u;
        }
    }
    return fr;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_match_compound_lit_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_lbrace, uint8_t* out_outer_p, uint32_t* out_cty)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint8_t outer_p = 0u;
    while (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        if (p + 1u < limit && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]))
        {
            uint32_t cty = 0u;
            const uint32_t cn = wf_parse_type_name_cold(eng, p + 1u, limit, &cty);
            if (cn != 0u && cn < limit && kinds[cn] == WF_TOK_LBRACE)
            {
                uint32_t q = cn + 1u;
                uint32_t bd = 1u;
                while (q < limit && bd > 0u)
                {
                    if (kinds[q] == WF_TOK_LBRACE) bd += 1u;
                    else if (kinds[q] == WF_TOK_RBRACE) bd -= 1u;
                    q += 1u;
                }
                uint8_t rp = 0u;
                while (rp < outer_p && q < limit && kinds[q] == WF_TOK_RPAREN) { rp += 1u; q += 1u; }
                if (rp == outer_p && (q >= limit || (kinds[q] != WF_TOK_DOT && kinds[q] != WF_TOK_ARROW && kinds[q] != WF_TOK_LBRACKET)))
                {
                    *out_lbrace = cn;
                    *out_outer_p = outer_p;
                    if (out_cty != NULL) *out_cty = cty;
                    return true;
                }
            }
        }
        outer_p += 1u;
        p += 1u;
    }
    return false;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_infer_expr_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t* out_str_bytes)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    if (out_str_bytes != NULL) *out_str_bytes = 0u;

    struct
    {
        uint32_t post_s;
        uint32_t post_e;
        uint8_t pfx_ops[8];
        uint32_t pfx_ty[8];
        uint8_t pfx_cnt;
        uint8_t bin_op;
        uint8_t lhs_done;
        uint32_t rhs_s;
        uint32_t rhs_e;
        uint32_t lhs_ty;
    } fstk[16];
    uint32_t fsp = 0u;
    uint32_t cur_s = s;
    uint32_t cur_e = e;
    uint32_t ty = wf_ty_scalar(2u, false);
    uint32_t str_bytes = 0u;

    for (uint32_t guard = 0u; guard < 128u; guard += 1u)
    {
        // Phase A: descend into [cur_s, cur_e)
        str_bytes = 0u;
        while (cur_s < cur_e)
        {
            if (kinds[cur_s] == WF_TOK_KW_EXTENSION) { cur_s += 1u; continue; }
            if (cur_s + 1u < cur_e && kinds[cur_s] == WF_TOK_LPAREN && kinds[cur_e - 1u] == WF_TOK_RPAREN &&
                kinds[cur_s + 1u] != WF_TOK_LBRACE)
            {
                uint32_t d = 1u;
                uint32_t q = cur_s + 1u;
                while (q < cur_e - 1u && d > 0u)
                {
                    if (kinds[q] == WF_TOK_LPAREN) d += 1u;
                    else if (kinds[q] == WF_TOK_RPAREN) d -= 1u;
                    q += 1u;
                }
                if (d > 0u) { cur_s += 1u; cur_e -= 1u; continue; }
            }
            break;
        }

        // Scan top-level (depth 0) lowest-precedence binary / ternary / assign / comma operator.
        uint32_t best_pos = 0u;
        uint32_t best_prec = 99u;
        uint32_t best_colon = 0u;
        uint32_t pd = 0u;
        uint32_t bd = 0u;
        uint32_t cd = 0u;
        for (uint32_t q = cur_s; q < cur_e; q += 1u)
        {
            const uint8_t k = kinds[q];
            if (k == WF_TOK_LPAREN) { pd += 1u; continue; }
            if (k == WF_TOK_RPAREN) { if (pd > 0u) pd -= 1u; continue; }
            if (k == WF_TOK_LBRACKET) { bd += 1u; continue; }
            if (k == WF_TOK_RBRACKET) { if (bd > 0u) bd -= 1u; continue; }
            if (k == WF_TOK_LBRACE) { cd += 1u; continue; }
            if (k == WF_TOK_RBRACE) { if (cd > 0u) cd -= 1u; continue; }
            if (pd != 0u || bd != 0u || cd != 0u) continue;
            if (q == cur_s) continue;
            const uint8_t pk = kinds[q - 1u];
            const bool prev_is_val = (pk <= WF_TOK_FLOAT || pk == WF_TOK_RPAREN || pk == WF_TOK_RBRACKET ||
                                      pk == WF_TOK_RBRACE || pk == WF_TOK_INC || pk == WF_TOK_DEC);
            if (!prev_is_val) continue;
            uint32_t prec = 99u;
            bool right_assoc = false;
            if (k == WF_TOK_COMMA) prec = 1u;
            else if (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) { prec = 2u; right_assoc = true; }
            else if (k == WF_TOK_QUESTION) { prec = 3u; right_assoc = true; }
            else if (k == WF_TOK_LOR) prec = 4u;
            else if (k == WF_TOK_LAND) prec = 5u;
            else if (k == WF_TOK_BITOR) prec = 6u;
            else if (k == WF_TOK_BITXOR) prec = 7u;
            else if (k == WF_TOK_AMP) prec = 8u;
            else if (k == WF_TOK_EQ || k == WF_TOK_NE) prec = 9u;
            else if (k >= WF_TOK_LT && k <= WF_TOK_GE) prec = 10u;
            else if (k == WF_TOK_SHL || k == WF_TOK_SHR) prec = 11u;
            else if (k == WF_TOK_PLUS || k == WF_TOK_MINUS) prec = 12u;
            else if (k == WF_TOK_STAR || k == WF_TOK_SLASH || k == WF_TOK_PERCENT) prec = 13u;
            if (prec < best_prec || (prec == best_prec && !right_assoc))
            {
                best_prec = prec;
                best_pos = q;
            }
        }

        if (best_prec < 99u)
        {
            const uint8_t bk = kinds[best_pos];
            if (bk == WF_TOK_COMMA)
            {
                cur_s = best_pos + 1u;
                continue;
            }
            if (bk >= WF_TOK_ASSIGN && bk <= WF_TOK_SHR_ASSIGN)
            {
                cur_e = best_pos;
                continue;
            }
            if (bk == WF_TOK_LOR || bk == WF_TOK_LAND || (bk >= WF_TOK_EQ && bk <= WF_TOK_GE))
            {
                ty = wf_ty_scalar(2u, false);
                goto unwind;
            }
            if (bk == WF_TOK_SHL || bk == WF_TOK_SHR)
            {
                if (fsp < 16u)
                {
                    fstk[fsp].post_s = cur_e;
                    fstk[fsp].post_e = cur_e;
                    fstk[fsp].pfx_ops[0] = 4u;
                    fstk[fsp].pfx_cnt = 1u;
                    fstk[fsp].bin_op = 0u;
                    fsp += 1u;
                }
                cur_e = best_pos;
                continue;
            }
            if (bk == WF_TOK_QUESTION)
            {
                uint32_t qd = 1u;
                uint32_t p2 = 0u;
                uint32_t b2 = 0u;
                uint32_t c2 = 0u;
                for (uint32_t q = best_pos + 1u; q < cur_e; q += 1u)
                {
                    const uint8_t k = kinds[q];
                    if (k == WF_TOK_LPAREN) p2 += 1u;
                    else if (k == WF_TOK_RPAREN && p2 > 0u) p2 -= 1u;
                    else if (k == WF_TOK_LBRACKET) b2 += 1u;
                    else if (k == WF_TOK_RBRACKET && b2 > 0u) b2 -= 1u;
                    else if (k == WF_TOK_LBRACE) c2 += 1u;
                    else if (k == WF_TOK_RBRACE && c2 > 0u) c2 -= 1u;
                    else if (p2 == 0u && b2 == 0u && c2 == 0u)
                    {
                        if (k == WF_TOK_QUESTION) qd += 1u;
                        else if (k == WF_TOK_COLON)
                        {
                            qd -= 1u;
                            if (qd == 0u) { best_colon = q; break; }
                        }
                    }
                }
                if (best_colon != 0u && fsp < 16u)
                {
                    fstk[fsp].bin_op = WF_TOK_QUESTION;
                    fstk[fsp].lhs_done = 0u;
                    fstk[fsp].rhs_s = best_colon + 1u;
                    fstk[fsp].rhs_e = cur_e;
                    fstk[fsp].lhs_ty = 0u;
                    fsp += 1u;
                    if (best_pos + 1u == best_colon)
                    {
                        // GNU `a ?: b`
                        cur_e = best_pos;
                    }
                    else
                    {
                        cur_s = best_pos + 1u;
                        cur_e = best_colon;
                    }
                    continue;
                }
            }
            else if (fsp < 16u)
            {
                fstk[fsp].bin_op = bk;
                fstk[fsp].lhs_done = 0u;
                fstk[fsp].rhs_s = best_pos + 1u;
                fstk[fsp].rhs_e = cur_e;
                fstk[fsp].lhs_ty = 0u;
                fsp += 1u;
                cur_e = best_pos;
                continue;
            }
        }

        // Collect prefix unary operators and casts.
        uint8_t pfx_ops[8];
        uint32_t pfx_ty[8];
        uint8_t pfx_cnt = 0u;
        bool resolved_direct = false;
        while (cur_s < cur_e)
        {
            const uint8_t k = kinds[cur_s];
            if (k == WF_TOK_KW_EXTENSION) { cur_s += 1u; continue; }
            if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
            {
                ty = wf_ty_scalar(3u, true);
                resolved_direct = true;
                break;
            }
            if (k == WF_TOK_STAR) { if (pfx_cnt < 8u) pfx_ops[pfx_cnt++] = 1u; cur_s += 1u; continue; }
            if (k == WF_TOK_AMP) { if (pfx_cnt < 8u) pfx_ops[pfx_cnt++] = 2u; cur_s += 1u; continue; }
            if (k == WF_TOK_PLUS || k == WF_TOK_MINUS || k == WF_TOK_BITNOT)
            {
                if (pfx_cnt < 8u) pfx_ops[pfx_cnt++] = 4u;
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_LNOT) { if (pfx_cnt < 8u) pfx_ops[pfx_cnt++] = 5u; cur_s += 1u; continue; }
            if (k == WF_TOK_INC || k == WF_TOK_DEC) { cur_s += 1u; continue; }
            if (k == WF_TOK_LPAREN && cur_s + 1u < cur_e && wf_can_start_type(eng, kinds[cur_s + 1u], datas[cur_s + 1u]))
            {
                uint32_t cty = 0u;
                const uint32_t cn = wf_parse_type_name_cold(eng, cur_s + 1u, cur_e, &cty);
                if (cn != 0u)
                {
                    if (cn < cur_e && kinds[cn] == WF_TOK_LBRACE)
                    {
                        // Compound literal `(T){...}` — handle as primary below so postfix ops work!
                        break;
                    }
                    if (cn < cur_e)
                    {
                        // Cast `(T) expr`: push cast op and continue parsing operand (or resolve directly if no postfix needed).
                        if (pfx_cnt < 8u) { pfx_ops[pfx_cnt] = 3u; pfx_ty[pfx_cnt] = cty; pfx_cnt += 1u; }
                        cur_s = cn;
                        continue;
                    }
                    ty = cty;
                    resolved_direct = true;
                    break;
                }
            }
            break;
        }

        if (resolved_direct)
        {
            if (pfx_cnt > 0u && fsp < 16u)
            {
                fstk[fsp].post_s = cur_e;
                fstk[fsp].post_e = cur_e;
                fstk[fsp].pfx_cnt = pfx_cnt;
                for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u) { fstk[fsp].pfx_ops[pi] = pfx_ops[pi]; fstk[fsp].pfx_ty[pi] = pfx_ty[pi]; }
                fstk[fsp].bin_op = 0u;
                fsp += 1u;
            }
            goto unwind;
        }

        if (cur_s >= cur_e)
        {
            ty = wf_ty_scalar(2u, false);
            goto unwind;
        }

        // Primary expression at cur_s.
        uint32_t post_start = cur_e;
        if (kinds[cur_s] == WF_TOK_LPAREN)
        {
            // Check compound literal `(T){...}` first.
            uint32_t cty = 0u;
            uint32_t cn = 0u;
            if (cur_s + 1u < cur_e && wf_can_start_type(eng, kinds[cur_s + 1u], datas[cur_s + 1u]))
            {
                cn = wf_parse_type_name_cold(eng, cur_s + 1u, cur_e, &cty);
            }
            if (cn != 0u && cn < cur_e && kinds[cn] == WF_TOK_LBRACE)
            {
                uint32_t q = cn + 1u;
                uint32_t b2 = 1u;
                uint32_t top_elems = 0u;
                bool has_tok = false;
                while (q < cur_e && b2 > 0u)
                {
                    const uint8_t k2 = kinds[q];
                    if (k2 == WF_TOK_LBRACE) { b2 += 1u; has_tok = true; }
                    else if (k2 == WF_TOK_RBRACE) { b2 -= 1u; }
                    else if (b2 == 1u && k2 == WF_TOK_COMMA) { top_elems += 1u; has_tok = false; }
                    else if (b2 == 1u) { has_tok = true; }
                    q += 1u;
                }
                if (has_tok) top_elems += 1u;
                ty = cty;
                if ((cty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    const uint32_t aid = wf_ty_arr_id(cty);
                    if (aid != 0u && aid <= eng->arr_count && eng->arr_info[aid].elem_count == 0u && top_elems > 0u)
                    {
                        const uint32_t esz = wf_type_byte_size(eng, eng->arr_info[aid].elem_type);
                        str_bytes = esz * top_elems;
                    }
                }
                post_start = q;
            }
            else
            {
                // Parenthesized sub-expression `( inner ) postfix`
                uint32_t d = 1u;
                uint32_t q = cur_s + 1u;
                while (q < cur_e && d > 0u)
                {
                    if (kinds[q] == WF_TOK_LPAREN) d += 1u;
                    else if (kinds[q] == WF_TOK_RPAREN) d -= 1u;
                    if (d > 0u) q += 1u;
                }
                if (q < cur_e && fsp < 16u)
                {
                    fstk[fsp].post_s = q + 1u;
                    fstk[fsp].post_e = cur_e;
                    fstk[fsp].pfx_cnt = pfx_cnt;
                    for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u) { fstk[fsp].pfx_ops[pi] = pfx_ops[pi]; fstk[fsp].pfx_ty[pi] = pfx_ty[pi]; }
                    fstk[fsp].bin_op = 0u;
                    fsp += 1u;
                    cur_s = cur_s + 1u;
                    cur_e = q;
                    continue;
                }
                ty = wf_ty_scalar(2u, false);
                goto unwind;
            }
        }
        else if (kinds[cur_s] == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[cur_s]];
            const uint32_t sk = wf_bind_sym_kind(b);
            post_start = cur_s + 1u;
            if (sk == WF_SYM_FUNC)
            {
                if (post_start < cur_e && kinds[post_start] == WF_TOK_LPAREN)
                {
                    ty = wf_val_type(b);
                    uint32_t d = 1u;
                    post_start += 1u;
                    while (post_start < cur_e && d > 0u)
                    {
                        if (kinds[post_start] == WF_TOK_LPAREN) d += 1u;
                        else if (kinds[post_start] == WF_TOK_RPAREN) d -= 1u;
                        post_start += 1u;
                    }
                }
                else
                {
                    ty = wf_ty_fnptr(wf_val_type(b));
                }
            }
            else
            {
                ty = wf_val_type(b);
            }
        }
        else if (kinds[cur_s] == WF_TOK_STR)
        {
            uint32_t total_len = 0u;
            uint32_t sp = cur_s;
            uint32_t char_w = 1u;
            const uint32_t d0 = datas[sp];
            if (d0 > 0u)
            {
                const uint8_t prev_c = eng->src[d0 - 1u];
                const bool prev_ok = (d0 < 2u) || !((eng->src[d0 - 2u] >= 'a' && eng->src[d0 - 2u] <= 'z') ||
                                                    (eng->src[d0 - 2u] >= 'A' && eng->src[d0 - 2u] <= 'Z') ||
                                                    (eng->src[d0 - 2u] >= '0' && eng->src[d0 - 2u] <= '9') ||
                                                    eng->src[d0 - 2u] == '_');
                if (prev_ok && (prev_c == 'L' || prev_c == 'U')) char_w = 4u;
                else if (prev_ok && prev_c == 'u') char_w = 2u;
            }
            while (sp < cur_e && kinds[sp] == WF_TOK_STR)
            {
                const uint32_t sd = datas[sp];
                const __m512i v = _mm512_loadu_si512((const void*)(eng->src + sd + 1u));
                const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
                const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                if (__builtin_expect(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm))), 1))
                {
                    total_len += (uint32_t)__builtin_ctzll(qm);
                }
                else
                {
                    const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, sd, eng->src_arena_cap) - sd);
                    const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
                    total_len += wf_unescape_str_cold(eng->src + sd + 1u, slen, NULL);
                }
                sp += 1u;
            }
            const uint32_t c_ty = char_w == 4u ? wf_ty_scalar(2u, false) : (char_w == 2u ? wf_ty_scalar(1u, true) : wf_ty_scalar(0u, false));
            ty = wf_ty_ptr(c_ty, 0u);
            str_bytes = (total_len + 1u) * char_w;
            post_start = sp;
        }
        else if (kinds[cur_s] == WF_TOK_INT64)
        {
            const uint32_t iid = datas[cur_s];
            ty = iid < eng->i64_count ? eng->i64_type[iid] : wf_ty_scalar(3u, false);
            post_start = cur_s + 1u;
        }
        else if (kinds[cur_s] == WF_TOK_FLOAT)
        {
            const uint32_t fid = datas[cur_s];
            ty = (fid < eng->f64_count && eng->f64_is_f32[fid] != 0u) ? wf_ty_float(0u) : wf_ty_float(1u);
            post_start = cur_s + 1u;
        }
        else
        {
            ty = wf_ty_scalar(2u, false);
            post_start = cur_s + 1u;
        }

        if ((post_start < cur_e || pfx_cnt > 0u) && fsp < 16u)
        {
            fstk[fsp].post_s = post_start;
            fstk[fsp].post_e = cur_e;
            fstk[fsp].pfx_cnt = pfx_cnt;
            for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u) { fstk[fsp].pfx_ops[pi] = pfx_ops[pi]; fstk[fsp].pfx_ty[pi] = pfx_ty[pi]; }
            fstk[fsp].bin_op = 0u;
            fsp += 1u;
        }

    unwind:
        while (fsp > 0u)
        {
            const uint32_t top = fsp - 1u;
            if (fstk[top].bin_op != 0u)
            {
                if (fstk[top].lhs_done == 0u)
                {
                    fstk[top].lhs_ty = ty;
                    fstk[top].lhs_done = 1u;
                    cur_s = fstk[top].rhs_s;
                    cur_e = fstk[top].rhs_e;
                    goto next_iter;
                }
                const uint8_t bop = fstk[top].bin_op;
                uint32_t lty = wf_ty_decay_array(eng, fstk[top].lhs_ty);
                uint32_t rty = wf_ty_decay_array(eng, ty);
                fsp = top;
                str_bytes = 0u;
                if (bop == WF_TOK_MINUS && (lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) != 0u)
                {
                    ty = wf_ty_scalar(3u, false);
                }
                else if ((bop == WF_TOK_PLUS || bop == WF_TOK_MINUS) &&
                         ((lty & BUSTER_WF_TY_PTR_MASK) != 0u || (rty & BUSTER_WF_TY_PTR_MASK) != 0u))
                {
                    ty = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? lty : rty;
                }
                else if (bop == WF_TOK_QUESTION)
                {
                    if ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u) ty = lty;
                    else if ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u) ty = rty;
                    else if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u) ty = lty;
                    else if ((rty & BUSTER_WF_TY_PTR_MASK) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u) ty = rty;
                    else
                    {
                        if (!wf_ty_is_float(lty) && !wf_ty_is_i128(lty) && !wf_ty_is_ldouble(lty) &&
                            (lty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (lty & 3u) < 2u)
                            lty = wf_ty_scalar(2u, false);
                        if (!wf_ty_is_float(rty) && !wf_ty_is_i128(rty) && !wf_ty_is_ldouble(rty) &&
                            (rty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (rty & 3u) < 2u)
                            rty = wf_ty_scalar(2u, false);
                        ty = wf_ty_common(lty, rty);
                    }
                }
                else if (wf_ty_is_vector(eng, lty)) ty = lty;
                else if (wf_ty_is_vector(eng, rty)) ty = rty;
                else
                {
                    if (!wf_ty_is_float(lty) && !wf_ty_is_i128(lty) && !wf_ty_is_ldouble(lty) &&
                        (lty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (lty & 3u) < 2u)
                        lty = wf_ty_scalar(2u, false);
                    if (!wf_ty_is_float(rty) && !wf_ty_is_i128(rty) && !wf_ty_is_ldouble(rty) &&
                        (rty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (rty & 3u) < 2u)
                        rty = wf_ty_scalar(2u, false);
                    ty = wf_ty_common(lty, rty);
                }
                continue;
            }

            fsp = top;
            uint32_t q = fstk[top].post_s;
            const uint32_t pe = fstk[top].post_e;
            while (q < pe)
            {
                const uint8_t k = kinds[q];
                if ((k == WF_TOK_DOT || k == WF_TOK_ARROW) && q + 1u < pe && kinds[q + 1u] == WF_TOK_IDENT)
                {
                    str_bytes = 0u;
                    const uint32_t st_ty = k == WF_TOK_ARROW ? wf_ty_deref_ext(eng, ty) : ty;
                    if ((st_ty & BUSTER_WF_TY_STRUCT) != 0u)
                    {
                        const uint32_t sid = (st_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                        ty = wf_ty_strip_bitfield(wf_val_type(wf_member_lookup(eng, sid, datas[q + 1u])));
                    }
                    q += 2u;
                }
                else if (k == WF_TOK_LBRACKET)
                {
                    str_bytes = 0u;
                    uint32_t b2 = 1u;
                    q += 1u;
                    while (q < pe && b2 > 0u)
                    {
                        if (kinds[q] == WF_TOK_LBRACKET) b2 += 1u;
                        else if (kinds[q] == WF_TOK_RBRACKET) b2 -= 1u;
                        q += 1u;
                    }
                    if (wf_ty_is_vector(eng, ty)) ty = wf_vec_elem_ty(eng, ty);
                    else ty = wf_ty_deref_ext(eng, ty);
                }
                else if (k == WF_TOK_LPAREN)
                {
                    str_bytes = 0u;
                    uint32_t p2 = 1u;
                    q += 1u;
                    while (q < pe && p2 > 0u)
                    {
                        if (kinds[q] == WF_TOK_LPAREN) p2 += 1u;
                        else if (kinds[q] == WF_TOK_RPAREN) p2 -= 1u;
                        q += 1u;
                    }
                    if (wf_ty_is_fnptr(ty))
                    {
                        const uint32_t dp = (ty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
                        ty = wf_ty_deref(ty);
                        if (dp > 1u) ty &= ~BUSTER_WF_TY_VOID;
                    }
                }
                else if (k == WF_TOK_INC || k == WF_TOK_DEC)
                {
                    str_bytes = 0u;
                    q += 1u;
                }
                else break;
            }

            for (int pi = (int)fstk[top].pfx_cnt - 1; pi >= 0; pi -= 1)
            {
                const uint8_t op = fstk[top].pfx_ops[pi];
                if (op == 1u) // *
                {
                    str_bytes = 0u;
                    ty = wf_ty_deref_ext(eng, ty);
                }
                else if (op == 2u) // &
                {
                    str_bytes = 0u;
                    if ((ty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(ty) != 0u)
                    {
                        ty = (ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                    }
                    else
                    {
                        ty = wf_ty_ptr(ty, 0u);
                    }
                }
                else if (op == 3u) // cast
                {
                    str_bytes = 0u;
                    ty = fstk[top].pfx_ty[pi];
                }
                else if (op == 4u) // + / - / ~ / shift promote
                {
                    str_bytes = 0u;
                    if (!wf_ty_is_float(ty) && !wf_ty_is_i128(ty) && !wf_ty_is_ldouble(ty) &&
                        (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (ty & 3u) < 2u)
                    {
                        ty = wf_ty_scalar(2u, false);
                    }
                }
                else if (op == 5u) // !
                {
                    str_bytes = 0u;
                    ty = wf_ty_scalar(2u, false);
                }
            }
        }
        break;
    next_iter:;
    }

    if (out_str_bytes != NULL) *out_str_bytes = str_bytes;
    return ty;
}

// Unified iterative C17 local initializer (nested braces, brace elision, chained designators, strings, bitfields, FP, _Bool, struct copy).
BUSTER_WF_PRESERVE_COLD
static void wf_init_local_mem_cold(WfEngine* eng, int32_t base_slot, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;

    if (p >= limit) return;
    if (kinds[p] != WF_TOK_LBRACE)
    {
        // Direct non-brace char/wchar_t array string init `char s[N] = "hello";` or `wchar_t s[] = L"...";`
        if ((ty & BUSTER_WF_TY_ARRAY) != 0u && kinds[p] == WF_TOK_STR)
        {
            const uint32_t esz = wf_type_byte_size(eng, wf_ty_deref_ext(eng, ty));
            if (esz == 1u)
            {
                const uint32_t total = wf_type_byte_size(eng, ty);
                uint8_t tmp[4096];
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, total < sizeof(tmp) ? total : (uint32_t)sizeof(tmp));
                const uint32_t ncpy = ulen < total ? ulen : total;
                for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)tmp[ci]));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP8, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, base_slot + (int32_t)ci));
                }
                *pos_io = p;
                return;
            }
            if (esz == 4u)
            {
                const uint32_t max_el = wf_type_byte_size(eng, ty) >> 2;
                uint8_t tmp[4096];
                uint32_t wbuf[1024];
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, (uint32_t)sizeof(tmp));
                const uint32_t wn = wf_utf8_to_utf32_cold(tmp, ulen, wbuf, 1024u);
                const uint32_t ncpy = wn < max_el ? wn : max_el;
                for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)wbuf[ci]));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, base_slot + (int32_t)(ci * 4u)));
                }
                *pos_io = p;
                return;
            }
        }
        *pos_io = p;
        return;
    }

    p += 1u; // consume outer `{`
    WfInitFrame st[16];
    uint32_t sp = 1u;
    st[0] = wf_make_init_frame_cold(eng, base_slot, ty, true);

    while (sp > 0u && p < limit)
    {
        WfInitFrame* const fr = &st[sp - 1u];
        if (kinds[p] == WF_TOK_RBRACE)
        {
            if (fr->has_brace)
            {
                p += 1u;
                for (uint8_t rp = 0u; rp < fr->trailing_rparen && p < limit && kinds[p] == WF_TOK_RPAREN; rp += 1u) p += 1u;
            }
            sp -= 1u;
            if (sp > 0u && p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
            continue;
        }
        if (!fr->has_brace)
        {
            if ((fr->is_array && fr->count != 0u && fr->idx >= fr->count) ||
                (fr->is_struct && fr->cur_fi == 0u))
            {
                sp -= 1u;
                continue;
            }
        }
        if (__builtin_expect(kinds[p] == WF_TOK_RAW_BYTES, 0))
        {
            const WfRawBytes rb = eng->raw_bytes[datas[p++]];
            const uint8_t* const rsrc = eng->raw_byte_buf + rb.offset;
            uint32_t bi = 0u;
            while (bi < rb.length && sp > 0u)
            {
                WfInitFrame* const cfr = &st[sp - 1u];
                if (!cfr->has_brace &&
                    ((cfr->is_array && cfr->count != 0u && cfr->idx >= cfr->count) ||
                     (cfr->is_struct && cfr->cur_fi == 0u)))
                {
                    sp -= 1u;
                    continue;
                }
                int32_t toff = cfr->base_off;
                uint32_t tty = cfr->ty;
                if (cfr->is_array)
                {
                    if (cfr->count != 0u && cfr->idx >= cfr->count) { bi = rb.length; break; }
                    toff = cfr->base_off + (int32_t)(cfr->idx * cfr->stride);
                    tty = cfr->elem_ty;
                    cfr->idx += 1u;
                }
                else if (cfr->is_struct)
                {
                    if (cfr->cur_fi == 0u) { bi = rb.length; break; }
                    const WfStructField f = eng->struct_fields[cfr->cur_fi];
                    toff = cfr->base_off + (int32_t)f.byte_off;
                    tty = f.field_type;
                    uint32_t nxt = f.next_field;
                    if (!wf_ty_is_bitfield(f.field_type) && wf_type_byte_size(eng, f.field_type) > 0u)
                    {
                        while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off &&
                               !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                        {
                            nxt = eng->struct_fields[nxt].next_field;
                        }
                    }
                    cfr->cur_fi = nxt;
                }
                const bool sub_arr = (tty & BUSTER_WF_TY_ARRAY) != 0u;
                const bool sub_st = !sub_arr && (tty & BUSTER_WF_TY_STRUCT) != 0u && (tty & BUSTER_WF_TY_PTR_MASK) == 0u;
                if ((sub_arr || sub_st) && sp < 16u)
                {
                    st[sp++] = wf_make_init_frame_cold(eng, toff, tty, false);
                    continue;
                }
                const uint32_t bv = (uint32_t)rsrc[bi++];
                wf_maybe_flush_mops(eng);
                if (wf_ty_is_bitfield(tty))
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)bv));
                    wf_emit_bitfield_store_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, tty, toff), WF_REG_RAX);
                }
                else
                {
                    WfVal iv = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)bv);
                    if (wf_ty_is_float(tty) || wf_ty_is_ldouble(tty) || wf_ty_is_bool(tty) || wf_ty_is_i128(tty))
                    {
                        iv = wf_emit_cast_cold(eng, iv, tty, WF_REG_RAX);
                    }
                    if (wf_ty_is_ldouble(tty))
                    {
                        const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                        wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, toff, sbase, wf_val_disp(iv));
                    }
                    else if (wf_ty_is_i128(tty))
                    {
                        const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                        wf_emit_i128_copy_cold(eng, WF_REG_RBP, toff, sbase, wf_val_disp(iv));
                    }
                    else
                    {
                        wf_emit_load_lval(eng, iv, WF_REG_RAX);
                        uint32_t st_sz = 2u;
                        const uint32_t st_op = wf_store_op_for_type(tty, &st_sz);
                        wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, toff));
                    }
                }
            }
            continue;
        }

        const uint32_t op = p;
        int32_t target_off = fr->base_off;
        uint32_t target_ty = fr->ty;
        uint32_t range_cnt = 1u;
        uint32_t range_stride = 0u;

        // Designator chain (`.a.b[2].c =` or `[1 ... 5] =`):
        if (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET)
        {
            bool first_des = true;
            while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
            {
                if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                    (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                {
                    const uint32_t sid = (target_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    const uint32_t fid = datas[p + 1u];
                    uint32_t fi = 0u;
                    const WfVal mf = wf_member_lookup_fi(eng, sid, fid, &fi);
                    target_off += wf_val_disp(mf);
                    target_ty = wf_val_type(mf);
                    if (first_des && fr->is_struct && sid <= eng->struct_count)
                    {
                        uint32_t nxt = fi != 0u ? eng->struct_fields[fi].next_field : 0u;
                        if (__builtin_expect(fi != 0u && eng->structs[sid].has_overlap &&
                                             !wf_ty_is_bitfield(eng->struct_fields[fi].field_type) &&
                                             wf_type_byte_size(eng, eng->struct_fields[fi].field_type) > 0u, 0))
                        {
                            const uint32_t cur_bo = eng->struct_fields[fi].byte_off;
                            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= cur_bo &&
                                   !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                            {
                                nxt = eng->struct_fields[nxt].next_field;
                            }
                        }
                        fr->cur_fi = nxt;
                    }
                    p += 2u;
                }
                else if (kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    const int64_t di = wf_eval_const_expr_cold(eng, p, limit, &p);
                    int64_t di_hi = di;
                    if (p + 2u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
                    {
                        p += 3u;
                        di_hi = wf_eval_const_expr_cold(eng, p, limit, &p);
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    const uint32_t idx_v = di >= 0 ? (uint32_t)di : 0u;
                    const uint32_t idx_hi = di_hi >= di ? (uint32_t)di_hi : idx_v;
                    const uint32_t ety = wf_ty_deref_ext(eng, target_ty);
                    const uint32_t estr = wf_type_byte_size(eng, ety);
                    target_off += (int32_t)(idx_v * estr);
                    target_ty = ety;
                    range_cnt = (idx_hi - idx_v) + 1u;
                    range_stride = estr;
                    if (first_des && fr->is_array) fr->idx = idx_hi + 1u;
                }
                else
                {
                    break;
                }
                first_des = false;
            }
            if (p < limit && kinds[p] == WF_TOK_ASSIGN) p += 1u;
        }
        else if (fr->is_array)
        {
            target_off = fr->base_off + (int32_t)(fr->idx * fr->stride);
            target_ty = fr->elem_ty;
            fr->idx += 1u;
        }
        else if (fr->is_struct)
        {
            if (fr->cur_fi != 0u)
            {
                const WfStructField f = eng->struct_fields[fr->cur_fi];
                target_off = fr->base_off + (int32_t)f.byte_off;
                target_ty = f.field_type;
                uint32_t nxt = f.next_field;
                // Skip all sibling fields of a union (top-level or anonymous union at any byte_off)!
                if (!wf_ty_is_bitfield(f.field_type) && wf_type_byte_size(eng, f.field_type) > 0u)
                {
                    while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off &&
                           !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                    {
                        nxt = eng->struct_fields[nxt].next_field;
                    }
                }
                fr->cur_fi = nxt;
            }
            else
            {
                // Excess initializer element inside braced struct: skip expression.
                const uint8_t cur_pd = (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u));
                uint32_t bd = 0u;
                while (p < limit)
                {
                    if (kinds[p] == WF_TOK_LBRACE) bd += 1u;
                    else if (kinds[p] == WF_TOK_RBRACE) { if (bd == 0u) break; bd -= 1u; }
                    else if (kinds[p] == WF_TOK_COMMA && bd == 0u && pdepths[p] == cur_pd) break;
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                if (p == op) p += 1u;
                continue;
            }
        }

        const bool t_is_arr = (target_ty & BUSTER_WF_TY_ARRAY) != 0u;
        const bool t_is_st = !t_is_arr && (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u;

        // String literal initializing char/wchar_t array (bare `"abc"` or `{"abc"}`):
        const uint32_t str_esz = t_is_arr ? wf_type_byte_size(eng, wf_ty_deref_ext(eng, target_ty)) : 0u;
        if (t_is_arr && (str_esz == 1u || str_esz == 4u) &&
            (kinds[p] == WF_TOK_STR || (kinds[p] == WF_TOK_LBRACE && p + 1u < limit && kinds[p + 1u] == WF_TOK_STR)))
        {
            const bool wrapped = (kinds[p] == WF_TOK_LBRACE);
            if (wrapped) p += 1u;
            const uint32_t total = wf_type_byte_size(eng, target_ty);
            uint8_t tmp[4096];
            if (str_esz == 1u)
            {
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, total < sizeof(tmp) ? total : (uint32_t)sizeof(tmp));
                const uint32_t ncpy = ulen < total ? ulen : total;
                for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)tmp[ci]));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP8, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, target_off + (int32_t)ci));
                }
            }
            else
            {
                const uint32_t max_el = total >> 2;
                uint32_t wbuf[1024];
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, (uint32_t)sizeof(tmp));
                const uint32_t wn = wf_utf8_to_utf32_cold(tmp, ulen, wbuf, 1024u);
                const uint32_t ncpy = wn < max_el ? wn : max_el;
                for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)wbuf[ci]));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, target_off + (int32_t)(ci * 4u)));
                }
            }
            if (wrapped && p < limit && kinds[p] == WF_TOK_RBRACE) p += 1u;
            if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
            continue;
        }

        // Nested aggregate/array with `{`, compound literal `((Type){...})`, struct-expr, or brace elision:
        if ((t_is_arr || t_is_st) && sp < 16u)
        {
            if (kinds[p] == WF_TOK_LBRACE)
            {
                st[sp++] = wf_make_init_frame_cold(eng, target_off, target_ty, true);
                p += 1u;
                continue;
            }
            uint32_t cl_lbrace = 0u, cl_ty = 0u;
            uint8_t cl_outer_p = 0u;
            if (kinds[p] == WF_TOK_LPAREN && wf_match_compound_lit_cold(eng, p, limit, &cl_lbrace, &cl_outer_p, &cl_ty))
            {
                if (t_is_arr || ((cl_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK)) ==
                                 (target_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK))))
                {
                    WfInitFrame cfr = wf_make_init_frame_cold(eng, target_off, target_ty, true);
                    cfr.trailing_rparen = cl_outer_p;
                    st[sp++] = cfr;
                    p = cl_lbrace + 1u;
                    continue;
                }
            }
            // Check if initializing a local struct field from ANY struct-typed expression (`ls`, `(ls)`, `*pls`, `p->f`, `(struct S)x`, `fn()`):
            bool is_struct_expr = false;
            if (t_is_st)
            {
                uint32_t pe = p;
                const uint8_t cpd = (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u));
                uint32_t bd = 0u;
                while (pe < limit)
                {
                    if (kinds[pe] == WF_TOK_LBRACE) bd += 1u;
                    else if (kinds[pe] == WF_TOK_RBRACE) { if (bd == 0u) break; bd -= 1u; }
                    else if (kinds[pe] == WF_TOK_COMMA && bd == 0u && pdepths[pe] == cpd) break;
                    pe += 1u;
                }
                const uint32_t ety = wf_infer_expr_type_cold(eng, p, pe, NULL);
                if ((ety & BUSTER_WF_TY_STRUCT) != 0u && (ety & BUSTER_WF_TY_PTR_MASK) == 0u &&
                    (ety & BUSTER_WF_TY_ARRAY) == 0u &&
                    (ety & BUSTER_WF_TY_SID_MASK) == (target_ty & BUSTER_WF_TY_SID_MASK))
                {
                    is_struct_expr = true;
                }
            }
            if (!is_struct_expr)
            {
                st[sp++] = wf_make_init_frame_cold(eng, target_off, target_ty, false);
                continue;
            }
        }

        // Scalar (or struct-expr) element: possibly wrapped in redundant `{ expr }`!
        const bool scalar_braced = (kinds[p] == WF_TOK_LBRACE);
        if (scalar_braced) p += 1u;
        const uint32_t es = p;
        const uint8_t cur_pd = (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u));
        uint32_t bd = 0u;
        while (p < limit)
        {
            if (kinds[p] == WF_TOK_LBRACE) bd += 1u;
            else if (kinds[p] == WF_TOK_RBRACE) { if (bd == 0u) break; bd -= 1u; }
            else if (kinds[p] == WF_TOK_COMMA && bd == 0u && pdepths[p] == cur_pd) break;
            p += 1u;
        }
        if (p > es)
        {
            wf_maybe_flush_mops(eng);
            eng->expr_depth += 1u;
            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
            eng->expr_depth -= 1u;
            if (t_is_st)
            {
                const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                const uint32_t st_bsz = wf_type_byte_size(eng, target_ty);
                for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_rep_movsb_cold(eng, WF_REG_RBP, target_off + (int32_t)(ri * range_stride), sbase, wf_val_disp(iv), st_bsz);
                }
            }
            else if (wf_ty_is_ldouble(target_ty))
            {
                if (!wf_ty_is_ldouble(wf_val_type(iv))) iv = wf_emit_ldouble_cast_cold(eng, iv, wf_ty_ldouble(), WF_REG_RAX);
                const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, target_off + (int32_t)(ri * range_stride), sbase, wf_val_disp(iv));
                }
            }
            else if (wf_ty_is_i128(target_ty))
            {
                if (!wf_ty_is_i128(wf_val_type(iv))) iv = wf_emit_i128_cast_cold(eng, iv, target_ty, WF_REG_RAX);
                const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_i128_copy_cold(eng, WF_REG_RBP, target_off + (int32_t)(ri * range_stride), sbase, wf_val_disp(iv));
                }
            }
            else if (wf_ty_is_bitfield(target_ty))
            {
                wf_emit_load_lval(eng, iv, WF_REG_RAX);
                wf_emit_bitfield_store_cold(eng, wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, target_ty, target_off), WF_REG_RAX);
            }
            else
            {
                if (wf_ty_is_float(target_ty) || wf_ty_is_float(wf_val_type(iv)) || wf_ty_is_ldouble(wf_val_type(iv)) || wf_ty_is_bool(target_ty) || wf_ty_is_i128(wf_val_type(iv)) ||
                    (wf_ty_size_log2(target_ty) == 3u && wf_ty_size_log2(wf_val_type(iv)) < 3u))
                {
                    iv = wf_emit_cast_cold(eng, iv, target_ty, WF_REG_RAX);
                }
                wf_emit_load_lval(eng, iv, WF_REG_RAX);
                uint32_t st_sz = 2u;
                const uint32_t st_op = wf_store_op_for_type(target_ty, &st_sz);
                for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
                {
                    wf_maybe_flush_mops(eng);
                    wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, target_off + (int32_t)(ri * range_stride)));
                }
            }
        }
        if (scalar_braced && p < limit && kinds[p] == WF_TOK_RBRACE) p += 1u;
        if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
        if (p == op) p += 1u;
    }

    *pos_io = p;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_global_mem_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, uint32_t* pos_io, uint32_t limit);

static inline __attribute__((always_inline)) void wf_store_global_int_inline(
    WfEngine* eng, uint32_t data_off, uint32_t target_ty, int64_t val)
{
    if (wf_ty_is_bitfield(target_ty))
    {
        const uint32_t sl = target_ty & 3u;
        const uint32_t ubytes = 1u << sl;
        const uint32_t boff = wf_ty_bf_off(target_ty);
        const uint32_t bw = wf_ty_bf_width(target_ty);
        const uint64_t mask = (bw >= 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
        if (__builtin_expect(data_off + 8u <= eng->data_cap, 1))
        {
            uint8_t* const dp = eng->data_sec + data_off;
            uint64_t cur64;
            memcpy(&cur64, dp, 8u);
            const uint64_t m64 = mask << boff;
            cur64 = (cur64 & ~m64) | (((uint64_t)val << boff) & m64);
            memcpy(dp, &cur64, 8u);
        }
        else if (data_off + ubytes <= eng->data_cap)
        {
            uint8_t* const dp = eng->data_sec + data_off;
            if (sl == 0u)
            {
                const uint8_t m8 = (uint8_t)(mask << boff);
                dp[0] = (uint8_t)((dp[0] & (uint8_t)~m8) | ((uint8_t)((uint64_t)val << boff) & m8));
            }
            else if (sl == 1u)
            {
                uint16_t cur16;
                memcpy(&cur16, dp, 2u);
                const uint16_t m16 = (uint16_t)(mask << boff);
                cur16 = (uint16_t)((cur16 & (uint16_t)~m16) | ((uint16_t)((uint64_t)val << boff) & m16));
                memcpy(dp, &cur16, 2u);
            }
            else
            {
                uint32_t cur32;
                memcpy(&cur32, dp, 4u);
                const uint32_t m32 = (uint32_t)(mask << boff);
                cur32 = (cur32 & ~m32) | ((uint32_t)((uint64_t)val << boff) & m32);
                memcpy(dp, &cur32, 4u);
            }
        }
        else
        {
            wf_fail_cold(eng, "data section capacity exceeded");
        }
        return;
    }
    if (wf_ty_is_bool(target_ty)) val = (val != 0) ? 1 : 0;
    const bool plain_sc = (target_ty & BUSTER_WF_TY_ARRAY) == 0u &&
                          ((target_ty & BUSTER_WF_TY_PTR_MASK) != 0u || (target_ty & BUSTER_WF_TY_STRUCT) == 0u);
    const uint32_t bsz = plain_sc ? (1u << wf_ty_size_log2(target_ty)) : wf_type_byte_size(eng, target_ty);
    const uint32_t csz = bsz > 8u ? 8u : bsz;
    if (csz == 8u && __builtin_expect(eng->data_reloc_count != 0u && data_off <= eng->data_reloc_max_off, 0))
    {
        wf_clear_data_reloc_cold(eng, data_off);
    }
    if (__builtin_expect(data_off + csz <= eng->data_cap, 1))
    {
        uint8_t* const dp = eng->data_sec + data_off;
        if (csz == 1u)
        {
            dp[0] = (uint8_t)val;
        }
        else if (csz == 2u)
        {
            const uint16_t v16 = (uint16_t)val;
            memcpy(dp, &v16, 2u);
        }
        else if (csz == 4u)
        {
            const uint32_t v32 = (uint32_t)val;
            memcpy(dp, &v32, 4u);
        }
        else if (csz == 8u)
        {
            const uint64_t v64 = (uint64_t)val;
            memcpy(dp, &v64, 8u);
        }
        else if (csz > 0u)
        {
            memcpy(dp, &val, csz);
        }
    }
    else
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
    if (__builtin_expect(wf_ty_is_i128(target_ty), 0))
    {
        if (data_off + 16u <= eng->data_cap)
        {
            const uint64_t hi = (val < 0) ? ~UINT64_C(0) : UINT64_C(0);
            memcpy(eng->data_sec + data_off + 8u, &hi, 8u);
        }
        else
        {
            wf_fail_cold(eng, "data section capacity exceeded");
        }
    }
}

// Evaluates one global/static constant scalar initializer (int, float/double, bitfield, &sym+off, func, "str", (Type){...}) into eng->data_sec + data_off.
BUSTER_WF_PRESERVE_MOST
static void wf_eval_global_scalar_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t* pos_io, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t p = *pos_io;

    // Peel outer parentheses, casts `(Type)`, and handle global compound literals `(Type){...}` / `&(Type){...}`!
    const uint32_t saved_p = p;
    uint32_t open_parens = 0u;
    while (p < limit)
    {
        if (kinds[p] == WF_TOK_KW_EXTENSION) { p += 1u; continue; }
        if (kinds[p] == WF_TOK_AMP && p + 1u < limit && kinds[p + 1u] == WF_TOK_LPAREN &&
            p + 2u < limit && wf_can_start_type(eng, kinds[p + 2u], datas[p + 2u]))
        {
            uint32_t cty = 0u;
            const uint32_t cn = wf_parse_type_name_cold(eng, p + 2u, limit, &cty);
            if (cn != 0u && cn < limit && kinds[cn] == WF_TOK_LBRACE)
            {
                if ((cty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cty) != 0u &&
                    eng->arr_info[wf_ty_arr_id(cty)].elem_count == 0u)
                {
                    const uint32_t cnt = wf_count_brace_elems_cold(eng, cn, limit);
                    cty = wf_make_array_type_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cnt);
                }
                const uint32_t asz = wf_type_byte_size(eng, cty);
                const uint32_t aoff = (eng->data_used + 15u) & ~15u;
                if (aoff + asz <= eng->data_cap)
                {
                    if (asz > 0u) memset(eng->data_sec + aoff, 0, asz);
                }
                else
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
                eng->data_used = aoff + asz;
                p = cn;
                const uint32_t wr = wf_init_global_mem_cold(eng, aoff, cty, &p, limit);
                if (aoff + wr > eng->data_used) eng->data_used = aoff + wr;
                int64_t addend = (int64_t)aoff;
                uint32_t cur_ty = cty;
                while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
                {
                    if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
                    {
                        const WfVal mf = wf_member_lookup(eng, (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT, datas[p + 1u]);
                        addend += (int64_t)wf_val_disp(mf);
                        cur_ty = wf_val_type(mf);
                        p += 2u;
                    }
                    else if (kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        const int64_t idx = wf_eval_const_expr_cold(eng, p, limit, &p);
                        if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        const uint32_t ety = wf_ty_deref_ext(eng, cur_ty);
                        addend += idx * (int64_t)wf_type_byte_size(eng, ety);
                        cur_ty = ety;
                    }
                    else break;
                }
                wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000003), (int32_t)addend, R_X86_64_64);
                while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
                *pos_io = p;
                return;
            }
        }
        if (kinds[p] == WF_TOK_LPAREN)
        {
            if (p + 1u < limit && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]))
            {
                uint32_t cty = 0u;
                const uint32_t cn = wf_parse_type_name_cold(eng, p + 1u, limit, &cty);
                if (cn != 0u)
                {
                    if (cn < limit && kinds[cn] == WF_TOK_LBRACE && (target_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
                    {
                        // Global compound literal `(T[]){...}` / `(struct S){...}`: materialize in .data and relocate!
                        if ((cty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cty) != 0u &&
                            eng->arr_info[wf_ty_arr_id(cty)].elem_count == 0u)
                        {
                            const uint32_t cnt = wf_count_brace_elems_cold(eng, cn, limit);
                            cty = wf_make_array_type_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cnt);
                        }
                        const uint32_t asz = wf_type_byte_size(eng, cty);
                        const uint32_t aoff = (eng->data_used + 15u) & ~15u;
                        if (aoff + asz <= eng->data_cap)
                        {
                            if (asz > 0u) memset(eng->data_sec + aoff, 0, asz);
                        }
                        else
                        {
                            wf_fail_cold(eng, "data section capacity exceeded");
                        }
                        eng->data_used = aoff + asz;
                        p = cn;
                        const uint32_t wr = wf_init_global_mem_cold(eng, aoff, cty, &p, limit);
                        if (aoff + wr > eng->data_used) eng->data_used = aoff + wr;
                        wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000003), (int32_t)aoff, R_X86_64_64);
                        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
                        *pos_io = p;
                        return;
                    }
                    p = cn;
                    continue;
                }
            }
            open_parens += 1u;
            p += 1u;
            continue;
        }
        break;
    }

    // 1. String literal -> .rodata + R_X86_64_64 reloc (with optional `+ const_off`!).
    if (p < limit && kinds[p] == WF_TOK_STR && (target_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        const uint32_t roff = eng->rodata_used;
        const uint32_t avail = eng->rodata_cap > roff + 1u ? eng->rodata_cap - roff - 1u : 0u;
        const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->rodata + roff, avail);
        if (roff + ulen < eng->rodata_cap) eng->rodata[roff + ulen] = 0;
        else wf_fail_cold(eng, "rodata buffer capacity exceeded");
        eng->rodata_used = roff + ulen + 1u;
        int64_t addend = (int64_t)roff;
        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
        if (p < limit && (kinds[p] == WF_TOK_PLUS || kinds[p] == WF_TOK_MINUS))
        {
            const bool is_sub = (kinds[p++] == WF_TOK_MINUS);
            const int64_t off = wf_eval_const_expr_cold(eng, p, limit, &p);
            addend += is_sub ? -off : off;
        }
        wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000002), (int32_t)addend, R_X86_64_64);
        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
        *pos_io = p;
        return;
    }

    // 1b. GNU label-as-value (`&&label` inside static local initializer) -> R_X86_64_64 to .text + label_off!
    if (p + 1u < limit && kinds[p] == WF_TOK_LAND && kinds[p + 1u] == WF_TOK_IDENT)
    {
        const uint32_t lbl = wf_get_goto_label_cold(eng, datas[p + 1u]);
        p += 2u;
        const uint32_t ridx = wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000001), 0, R_X86_64_64);
        if (ridx < BUSTER_WF_MAX_DATA_RELOCS && eng->label_data_fixup_count < BUSTER_WF_MAX_LABEL_DATA_FIXUPS)
        {
            eng->label_data_fixups[eng->label_data_fixup_count++] = (WfLabelDataFixup){
                .data_reloc_idx = ridx,
                .label_id = lbl,
            };
        }
        else if (ridx < BUSTER_WF_MAX_DATA_RELOCS)
        {
            wf_fail_cold(eng, "label data fixup table capacity exceeded");
        }
        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
        *pos_io = p;
        return;
    }

    // 2. Symbol address (`&sym`, `&sym.f[i]`, `func`, `global_arr + n`) -> R_X86_64_64 reloc!
    bool is_addr = false;
    if (p < limit && kinds[p] == WF_TOK_AMP && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT)
    {
        is_addr = true;
        p += 1u;
    }
    if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        const uint32_t id = datas[p];
        const WfBind b = eng->binds[id];
        const uint32_t bk = wf_bind_sym_kind(b);
        const bool is_sym_ref = is_addr || bk == WF_SYM_FUNC ||
                                (bk >= WF_SYM_GLOBAL_DATA && bk <= WF_SYM_GLOBAL_BSS) ||
                                (bk == WF_SYM_NONE && (target_ty & BUSTER_WF_TY_PTR_MASK) != 0u);
        if (is_sym_ref)
        {
            p += 1u;
            const uint32_t bsym = (bk >= WF_SYM_GLOBAL_DATA && bk <= WF_SYM_GLOBAL_BSS) ? (uint32_t)(b >> 32) : 0u;
            uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[id];
            if (sym_idx == 0u) sym_idx = wf_intern_undef_sym_cold(eng, id);
            uint32_t cur_ty = (bk == WF_SYM_NONE) ? wf_ty_scalar(0u, true) : wf_val_type(b);
            int64_t addend = 0;
            while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
            {
                if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT && (cur_ty & BUSTER_WF_TY_STRUCT) != 0u)
                {
                    const WfVal mf = wf_member_lookup(eng, (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT, datas[p + 1u]);
                    addend += (int64_t)wf_val_disp(mf);
                    cur_ty = wf_val_type(mf);
                    p += 2u;
                }
                else if (kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    const int64_t idx = wf_eval_const_expr_cold(eng, p, limit, &p);
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    const uint32_t ety = wf_ty_deref_ext(eng, cur_ty);
                    addend += idx * (int64_t)wf_type_byte_size(eng, ety);
                    cur_ty = ety;
                }
                else
                {
                    break;
                }
            }
            while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
            if (p < limit && (kinds[p] == WF_TOK_PLUS || kinds[p] == WF_TOK_MINUS))
            {
                const bool is_sub = (kinds[p++] == WF_TOK_MINUS);
                const int64_t delta = wf_eval_const_expr_cold(eng, p, limit, &p);
                const uint32_t scale = is_addr ? wf_type_byte_size(eng, cur_ty) : wf_type_pointee_size(eng, cur_ty);
                const int64_t scaled = delta * (int64_t)(scale > 0u ? scale : 1u);
                addend += is_sub ? -scaled : scaled;
            }
            wf_add_data_reloc_cold(eng, data_off, sym_idx, (int32_t)addend, R_X86_64_64);
            while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
            *pos_io = p;
            return;
        }
    }

    // 3. Floating-point constant initializer (including unary +/-, int->double, binary +/-/*/div, long double):
    if (wf_ty_is_float(target_ty) || wf_ty_is_ldouble(target_ty))
    {
        double acc = 0.0;
        bool has_val = false;
        uint8_t pend_op = 0u;
        const uint8_t stop_pd = p < limit ? (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u)) : 0u;
        while (p < limit)
        {
            if (kinds[p] == WF_TOK_COMMA || kinds[p] == WF_TOK_RBRACE || kinds[p] == WF_TOK_SEMI) break;
            if (kinds[p] == WF_TOK_RPAREN)
            {
                if (open_parens > 0u) { open_parens -= 1u; p += 1u; continue; }
                if (pdepths[p] < stop_pd) break;
                p += 1u;
                continue;
            }
            bool neg = false;
            while (p < limit && (kinds[p] == WF_TOK_MINUS || kinds[p] == WF_TOK_PLUS))
            {
                if (kinds[p] == WF_TOK_MINUS) neg = !neg;
                p += 1u;
            }
            double term = 0.0;
            if (p < limit && kinds[p] == WF_TOK_FLOAT)
            {
                const uint32_t fi = datas[p++];
                if (fi < eng->f64_count)
                {
                    if (eng->f64_is_f32[fi]) { float fv; uint32_t u = (uint32_t)eng->f64_pool[fi]; memcpy(&fv, &u, 4u); term = (double)fv; }
                    else { memcpy(&term, &eng->f64_pool[fi], 8u); }
                }
            }
            else if (p < limit && (kinds[p] == WF_TOK_KW_BUILTIN_INFF || kinds[p] == WF_TOK_KW_BUILTIN_INF))
            {
                p += 1u;
                if (p + 1u < limit && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_RPAREN) p += 2u;
                const uint64_t inf_bits = UINT64_C(0x7ff0000000000000);
                memcpy(&term, &inf_bits, 8u);
            }
            else if (p < limit && kinds[p] == WF_TOK_INT)
            {
                term = (double)(int32_t)datas[p++];
            }
            else if (p < limit && kinds[p] == WF_TOK_INT64)
            {
                const uint32_t ii = datas[p++];
                if (ii < eng->i64_count)
                {
                    term = (eng->i64_type[ii] & BUSTER_WF_TY_UNSIGNED) != 0u ? (double)eng->i64_pool[ii] : (double)(int64_t)eng->i64_pool[ii];
                }
            }
            else
            {
                term = (double)wf_eval_const_expr_cold(eng, p, limit, &p);
            }
            if (neg) term = -term;
            if (!has_val) { acc = term; has_val = true; }
            else if (pend_op == WF_TOK_PLUS) acc += term;
            else if (pend_op == WF_TOK_MINUS) acc -= term;
            else if (pend_op == WF_TOK_STAR) acc *= term;
            else if (pend_op == WF_TOK_SLASH) acc /= term;
            if (p < limit && (kinds[p] == WF_TOK_PLUS || kinds[p] == WF_TOK_MINUS || kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_SLASH))
            {
                pend_op = kinds[p++];
                continue;
            }
            break;
        }
        if (wf_ty_is_ldouble(target_ty))
        {
            const long double ld = (long double)acc;
            if (data_off + 16u <= eng->data_cap)
            {
                memset(eng->data_sec + data_off, 0, 16u);
                memcpy(eng->data_sec + data_off, &ld, sizeof(ld) <= 16u ? sizeof(ld) : 16u);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        else if (wf_ty_is_f64(target_ty))
        {
            if (data_off + 8u <= eng->data_cap) memcpy(eng->data_sec + data_off, &acc, 8u);
            else wf_fail_cold(eng, "data section capacity exceeded");
        }
        else
        {
            const float fv = (float)acc;
            if (data_off + 4u <= eng->data_cap) memcpy(eng->data_sec + data_off, &fv, 4u);
            else wf_fail_cold(eng, "data section capacity exceeded");
        }
        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
        *pos_io = p;
        return;
    }

    // 4. Integer / bitfield / _Bool / NULL constant expression:
    p = saved_p;
    open_parens = 0u;
    int64_t val = wf_eval_const_expr_cold(eng, p, limit, &p);
    while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN) { open_parens -= 1u; p += 1u; }
    wf_store_global_int_inline(eng, data_off, target_ty, val);
    *pos_io = p;
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_init_global_step_cold(
    WfEngine* eng, WfInitFrame st[16], uint32_t* sp_io,
    uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit);

// Unified iterative C17 global/static initializer returning bytes written (relative to data_off).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_global_mem_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    uint32_t p = *pos_io;
    uint32_t written = 0u;
    uint8_t root_trailing_rparen = 0u;

    if (p >= limit) return 0u;
    if (kinds[p] != WF_TOK_LBRACE)
    {
        uint32_t cl_lbrace = 0u;
        uint8_t cl_outer_p = 0u;
        if (kinds[p] == WF_TOK_LPAREN &&
            ((ty & BUSTER_WF_TY_ARRAY) != 0u || ((ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u)) &&
            wf_match_compound_lit_cold(eng, p, limit, &cl_lbrace, &cl_outer_p, NULL))
        {
            p = cl_lbrace;
            root_trailing_rparen = cl_outer_p;
        }
        else if ((ty & BUSTER_WF_TY_ARRAY) != 0u && kinds[p] == WF_TOK_STR)
        {
            const uint32_t esz = wf_type_byte_size(eng, wf_ty_deref_ext(eng, ty));
            if (esz == 1u)
            {
                const uint32_t cap = eng->data_cap > data_off ? eng->data_cap - data_off : 0u;
                const uint32_t total = wf_type_byte_size(eng, ty);
                const uint32_t lim = (total > 0u && total < cap) ? total : cap;
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->data_sec + data_off, lim);
                if (data_off + ulen > eng->data_cap || (total == 0u && data_off + ulen >= eng->data_cap))
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
                else if (ulen < lim)
                {
                    eng->data_sec[data_off + ulen] = 0;
                }
                written = ulen + (ulen < lim ? 1u : 0u);
                *pos_io = p;
                return written;
            }
            if (esz == 4u)
            {
                uint8_t tmp[4096];
                uint32_t wbuf[1024];
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, (uint32_t)sizeof(tmp));
                const uint32_t wn = wf_utf8_to_utf32_cold(tmp, ulen, wbuf, 1024u);
                const uint32_t total = wf_type_byte_size(eng, ty);
                const uint32_t max_el = total > 0u ? (total >> 2) : (wn + 1u);
                const uint32_t ncpy = wn < max_el ? wn : max_el;
                for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                {
                    if (data_off + (ci + 1u) * 4u <= eng->data_cap)
                    {
                        memcpy(eng->data_sec + data_off + ci * 4u, &wbuf[ci], 4u);
                    }
                    else
                    {
                        wf_fail_cold(eng, "data section capacity exceeded");
                        break;
                    }
                }
                if (ncpy < max_el)
                {
                    if (data_off + (ncpy + 1u) * 4u <= eng->data_cap)
                    {
                        const uint32_t z = 0u;
                        memcpy(eng->data_sec + data_off + ncpy * 4u, &z, 4u);
                    }
                    else
                    {
                        wf_fail_cold(eng, "data section capacity exceeded");
                    }
                }
                written = (ncpy + (ncpy < max_el ? 1u : 0u)) * 4u;
                *pos_io = p;
                return written;
            }
        }
        else
        {
            wf_eval_global_scalar_cold(eng, data_off, ty, &p, limit);
            *pos_io = p;
            return wf_type_byte_size(eng, ty);
        }
    }

    p += 1u; // consume outer `{`
    WfInitFrame st[16];
    uint32_t sp = 1u;
    st[0] = wf_make_init_frame_cold(eng, (int32_t)data_off, ty, true);
    st[0].trailing_rparen = root_trailing_rparen;
    const bool root_unbounded = st[0].is_array && st[0].count == 0u;
    p = wf_init_global_step_cold(eng, st, &sp, data_off, root_unbounded, &written, p, limit, limit);
    *pos_io = p;
    return written;
}

static inline __attribute__((always_inline)) uint32_t wf_push_init_frame_inline(
    WfEngine* eng, WfInitFrame* dst, int32_t base_off, uint32_t ty, bool has_brace)
{
    dst->ty = ty;
    dst->base_off = base_off;
    dst->cur_fi = 0u;
    dst->idx = 0u;
    dst->count = 0u;
    dst->stride = 0u;
    dst->elem_ty = 0u;
    dst->trailing_rparen = 0u;
    dst->is_struct = false;
    dst->is_array = false;
    dst->has_brace = has_brace;
    if ((ty & BUSTER_WF_TY_ARRAY) != 0u)
    {
        dst->is_array = true;
        const uint32_t aid = wf_ty_arr_id(ty);
        if (__builtin_expect(aid != 0u && aid <= eng->arr_count, 1))
        {
            const WfArrayInfo ai = eng->arr_info[aid];
            dst->count = ai.elem_count;
            dst->stride = ai.elem_stride;
            dst->elem_ty = ai.elem_type;
            return ai.total_bytes;
        }
        dst->elem_ty = wf_ty_deref(ty);
        dst->stride = wf_type_byte_size(eng, dst->elem_ty);
        return 0u;
    }
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if (__builtin_expect(sid > 0u && sid <= eng->struct_count, 1))
    {
        wf_ensure_struct_parsed(eng, sid);
        const WfStructInfo* const si = &eng->structs[sid];
        if (__builtin_expect(!si->is_vector, 1))
        {
            dst->is_struct = true;
            dst->cur_fi = si->first_field;
            return si->size;
        }
        dst->is_array = true;
        dst->elem_ty = si->vec_elem_ty;
        dst->stride = wf_type_byte_size(eng, dst->elem_ty);
        dst->count = dst->stride != 0u ? (si->size / dst->stride) : 0u;
        return si->size;
    }
    dst->is_struct = true;
    return 0u;
}

static inline __attribute__((always_inline)) bool wf_try_parse_init_int_or_chain(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit,
    int64_t* out_val, uint32_t* out_next);

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_init_flat_struct_array_avx512(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t ety = fr->elem_ty;
    const uint32_t sid = (ety & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if (__builtin_expect(sid == 0u || sid > eng->struct_count, 0)) return p;
    wf_ensure_struct_parsed(eng, sid);
    WfStructInfo* const si = &eng->structs[sid];
    const uint32_t stride = fr->stride;
    if (si->is_vector || si->first_field == 0u || stride == 0u || stride > 32u || stride != si->size)
    {
        if (si->complete != 0u) si->complete |= 4u;
        return p;
    }
    if (p + 3u > limit) return p;
    const uint8_t k1 = kinds[p + 1u];
    if (k1 != WF_TOK_IDENT && k1 != WF_TOK_INT && k1 != WF_TOK_INT64 && k1 != WF_TOK_CHAR && k1 != WF_TOK_MINUS)
    {
        return p;
    }
    const uint32_t base_off = (uint32_t)fr->base_off;
    uint32_t idx = fr->idx;
    if (base_off >= eng->data_cap) return p;
    const uint32_t start_byte = base_off + idx * stride;
    if (eng->data_reloc_count != 0u && start_byte <= eng->data_reloc_max_off) return p;
    const uint32_t max_cap_el = (eng->data_cap - base_off) / stride;
    const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
    if (idx + 3u >= max_lim) return p;

    // Validate fields FIRST with zero stack memset (instant bailout on pointer/nested/string structs!):
    uint64_t f_mask[48];
    uint8_t f_w[48];
    uint8_t f_sh[48];
    uint8_t f_hi_sh[48];
    uint32_t nf = 0u;
    uint32_t prev_end_bit = 0u;
    for (uint32_t fi = si->first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
    {
        if (nf >= 48u) { if (si->complete != 0u) si->complete |= 4u; return p; }
        const WfStructField f = eng->struct_fields[fi];
        const uint32_t fty = f.field_type;
        if ((fty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK |
                    BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) != 0u ||
            wf_ty_is_ldouble(fty) || wf_ty_is_bool(fty))
        {
            if (si->complete != 0u) si->complete |= 4u;
            return p;
        }
        uint32_t bit_pos;
        uint32_t bw;
        if (wf_ty_is_bitfield(fty))
        {
            bit_pos = f.byte_off * 8u + wf_ty_bf_off(fty);
            bw = wf_ty_bf_width(fty);
        }
        else
        {
            bit_pos = f.byte_off * 8u;
            bw = 8u << (fty & 3u);
        }
        if (bw == 0u || bit_pos < prev_end_bit || bit_pos + bw > stride * 8u)
        {
            if (si->complete != 0u) si->complete |= 4u;
            return p;
        }
        prev_end_bit = bit_pos + bw;
        const uint32_t w = bit_pos >> 6;
        const uint32_t sh = bit_pos & 63u;
        f_mask[nf] = (bw >= 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
        f_w[nf] = (uint8_t)w;
        f_sh[nf] = (uint8_t)sh;
        f_hi_sh[nf] = (sh + bw > 64u) ? (uint8_t)(64u - sh) : 0u;
        nf += 1u;
    }
    if (nf == 0u) { if (si->complete != 0u) si->complete |= 4u; return p; }
    const uint32_t ng = (nf + 7u) >> 3;
    const uint32_t row_toks = 2u * nf + 1u;

    // Build compact AVX-512 vertical bit-packing plan ONLY for the `ng` active groups:
    uint64_t raw_mask[6][8] __attribute__((aligned(64)));
    uint64_t lo_sh[6][8] __attribute__((aligned(64)));
    uint64_t hi_sh[6][8] __attribute__((aligned(64)));
    uint8_t lo_wmask[6][4];
    uint8_t hi_wmask[6][4];
    bool has_hi[6];
    memset(raw_mask, 0, (size_t)ng * sizeof(raw_mask[0]));
    memset(lo_sh, 0, (size_t)ng * sizeof(lo_sh[0]));
    memset(lo_wmask, 0, (size_t)ng * sizeof(lo_wmask[0]));
    memset(hi_wmask, 0, (size_t)ng * sizeof(hi_wmask[0]));
    memset(has_hi, 0, (size_t)ng * sizeof(has_hi[0]));
    for (uint32_t f = 0u; f < nf; f += 1u)
    {
        const uint32_t g = f >> 3;
        const uint32_t l = f & 7u;
        raw_mask[g][l] = f_mask[f];
        lo_sh[g][l] = (uint64_t)f_sh[f];
        lo_wmask[g][f_w[f]] |= (uint8_t)(1u << l);
        if (__builtin_expect(f_hi_sh[f] != 0u, 0))
        {
            if (!has_hi[g])
            {
                memset(hi_sh[g], 0, sizeof(hi_sh[0]));
                has_hi[g] = true;
            }
            hi_sh[g][l] = (uint64_t)f_hi_sh[f];
            hi_wmask[g][f_w[f] + 1u] |= (uint8_t)(1u << l);
        }
    }

    uint8_t sep_pat[128] __attribute__((aligned(64)));
    memset(sep_pat, 0, sizeof(sep_pat));
    sep_pat[0] = WF_TOK_LBRACE;
    for (uint32_t k = 0u; k + 1u < nf; k += 1u) sep_pat[2u * k + 2u] = WF_TOK_COMMA;
    sep_pat[2u * nf] = WF_TOK_RBRACE;

    const uint32_t n0 = row_toks < 64u ? row_toks : 64u;
    const uint64_t m0 = (n0 == 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << n0) - 1u);
    const __mmask64 km_sep0 = (__mmask64)(UINT64_C(0x5555555555555555) & m0);
    const __mmask64 km_val0 = (__mmask64)(UINT64_C(0xaaaaaaaaaaaaaaaa) & m0);
    const __m512i v_sep0 = _mm512_load_si512((const void*)sep_pat);

    const bool tail_rbrace_only = (row_toks == 65u);
    const bool two_chunks = (row_toks > 65u);
    const uint32_t n1 = two_chunks ? (row_toks - 64u) : 0u;
    const uint64_t m1 = two_chunks ? ((UINT64_C(1) << n1) - 1u) : 0u;
    const __mmask64 km_sep1 = (__mmask64)(UINT64_C(0x5555555555555555) & m1);
    const __mmask64 km_val1 = (__mmask64)(UINT64_C(0xaaaaaaaaaaaaaaaa) & m1);
    const __m512i v_sep1 = _mm512_load_si512((const void*)(sep_pat + 64u));

    const uint32_t nwords = (stride + 7u) >> 3;
    const __m512i v_ident8 = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i v_int8 = _mm512_set1_epi8((char)WF_TOK_INT);
    const __m512i v_i648 = _mm512_set1_epi8((char)WF_TOK_INT64);
    const __m512i v_odd8 = _mm512_setr_epi32(1, 3, 5, 7, 9, 11, 13, 15, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i v_zero64 = _mm512_setzero_si512();
    const __m512i v_enum_mask = _mm512_set1_epi64((long long)(BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM));
    const WfBind* const binds = eng->binds;
    const uint64_t* const i64_pool = eng->i64_pool;

    uint32_t written = *written_io;
    if (root_unbounded && (base_off - data_off) + idx * stride > written)
    {
        const uint32_t gap_end = (base_off - data_off) + idx * stride;
        memset(eng->data_sec + data_off + written, 0, gap_end - written);
        written = gap_end;
    }

    uint8_t* const dst_base = eng->data_sec + base_off;
    const uint32_t start_idx = idx;
    uint32_t fixed_miss = 0u;

    // Up to eight integer fields fit in one group. For a one-word row
    // there is no cross-word routing. The dwords at odd token positions
    // are already the high halves of qwords, including their sign bits.
    if (ng == 1u && stride <= 8u)
    {
        const __mmask64 trailing = UINT64_C(1) << row_toks;
        const __m512i values = _mm512_mask_mov_epi8(v_sep0, km_val0, v_int8);
        const __m512i pattern = _mm512_mask_mov_epi8(values, trailing, _mm512_set1_epi8(WF_TOK_COMMA));
        const __m512i mask = _mm512_load_si512(raw_mask[0]);
        const __m512i shift = _mm512_load_si512(lo_sh[0]);
        const __mmask16 bytes = (__mmask16)((1u << stride) - 1u);
        while (p + row_toks < stop_at && idx < max_lim)
        {
            const __m512i row_kinds = _mm512_loadu_si512(kinds + p);
            if (_mm512_mask_cmpneq_epi8_mask(m0 | trailing, row_kinds, pattern) != 0u)
            {
                break;
            }
            const __m512i fields = _mm512_srai_epi64(_mm512_loadu_si512(datas + p), 32);
            const __m512i bits = _mm512_sllv_epi64(_mm512_and_si512(fields, mask), shift);
            const __m128i word = _mm_cvtsi64_si128(_mm512_reduce_or_epi64(bits));
            _mm_mask_storeu_epi8(dst_base + idx * stride, bytes, word);
            p += row_toks + 1u;
            idx += 1u;
        }
    }

    while (p < stop_at && idx < max_lim && kinds[p] == WF_TOK_LBRACE)
    {
        uint64_t row[4] __attribute__((aligned(32))) = { 0u, 0u, 0u, 0u };
        bool packed = false;

        if (__builtin_expect(fixed_miss < 2u && p + row_toks <= stop_at, 1))
        {
            const __m512i vk0 = _mm512_loadu_si512((const void*)(kinds + p));
            if (_mm512_mask_cmpneq_epi8_mask(km_sep0, vk0, v_sep0) == 0 &&
                (!tail_rbrace_only || kinds[p + 64u] == WF_TOK_RBRACE))
            {
                const __mmask64 id0 = _mm512_mask_cmpeq_epi8_mask(km_val0, vk0, v_ident8);
                const __mmask64 i320 = _mm512_mask_cmpeq_epi8_mask(km_val0, vk0, v_int8);
                const __mmask64 i640 = _mm512_mask_cmpeq_epi8_mask(km_val0, vk0, v_i648);
                if ((id0 | i320 | i640) == km_val0)
                {
                    bool chunk1_ok = true;
                    uint32_t id_m1 = 0u;
                    uint32_t i64_m1 = 0u;
                    if (__builtin_expect(two_chunks, 0))
                    {
                        const __m512i vk1 = _mm512_loadu_si512((const void*)(kinds + p + 64u));
                        const __mmask64 id1 = _mm512_mask_cmpeq_epi8_mask(km_val1, vk1, v_ident8);
                        const __mmask64 i321 = _mm512_mask_cmpeq_epi8_mask(km_val1, vk1, v_int8);
                        const __mmask64 i641 = _mm512_mask_cmpeq_epi8_mask(km_val1, vk1, v_i648);
                        if (_mm512_mask_cmpneq_epi8_mask(km_sep1, vk1, v_sep1) != 0 || (id1 | i321 | i641) != km_val1)
                        {
                            chunk1_ok = false;
                        }
                        else
                        {
                            id_m1 = (uint32_t)_pext_u64((uint64_t)id1, UINT64_C(0xaaaaaaaaaaaaaaaa));
                            i64_m1 = (uint32_t)_pext_u64((uint64_t)i641, UINT64_C(0xaaaaaaaaaaaaaaaa));
                        }
                    }
                    if (__builtin_expect(chunk1_ok, 1))
                    {
                        const uint32_t id_m0 = (uint32_t)_pext_u64((uint64_t)id0, UINT64_C(0xaaaaaaaaaaaaaaaa));
                        const uint32_t i64_m0 = (uint32_t)_pext_u64((uint64_t)i640, UINT64_C(0xaaaaaaaaaaaaaaaa));
                        __m512i v_acc[4] = { v_zero64, v_zero64, v_zero64, v_zero64 };
                        bool row_ok = true;
                        for (uint32_t g = 0u; g < ng; g += 1u)
                        {
                            const __m512i v_pair = _mm512_loadu_si512((const void*)(datas + p + (g << 4)));
                            const __m256i v_d8 = _mm512_castsi512_si256(_mm512_permutexvar_epi32(v_odd8, v_pair));
                            __m512i v64 = _mm512_srai_epi64(v_pair, 32);
                            const __mmask8 km_id = (__mmask8)((g < 4u ? (id_m0 >> (g << 3)) : (id_m1 >> ((g - 4u) << 3))) & 0xffu);
                            if (km_id != 0u)
                            {
                                const __m512i vb = _mm512_mask_i32gather_epi64(v_zero64, km_id, v_d8, binds, 8);
                                if (__builtin_expect(_mm512_mask_cmpneq_epi64_mask(km_id, _mm512_and_si512(vb, v_enum_mask), v_enum_mask) != 0, 0))
                                {
                                    row_ok = false;
                                    break;
                                }
                                v64 = _mm512_mask_srai_epi64(v64, km_id, vb, 32);
                            }
                            const __mmask8 km_i64 = (__mmask8)((g < 4u ? (i64_m0 >> (g << 3)) : (i64_m1 >> ((g - 4u) << 3))) & 0xffu);
                            if (km_i64 != 0u)
                            {
                                v64 = _mm512_mask_i32gather_epi64(v64, km_i64, v_d8, i64_pool, 8);
                            }
                            v64 = _mm512_and_si512(v64, _mm512_load_si512((const void*)raw_mask[g]));
                            const __m512i v_lo = _mm512_sllv_epi64(v64, _mm512_load_si512((const void*)lo_sh[g]));
                            for (uint32_t w = 0u; w < nwords; w += 1u)
                            {
                                if (lo_wmask[g][w] != 0u)
                                {
                                    v_acc[w] = _mm512_mask_or_epi64(v_acc[w], (__mmask8)lo_wmask[g][w], v_acc[w], v_lo);
                                }
                            }
                            if (__builtin_expect(has_hi[g], 0))
                            {
                                const __m512i v_hi = _mm512_srlv_epi64(v64, _mm512_load_si512((const void*)hi_sh[g]));
                                for (uint32_t w = 1u; w < nwords; w += 1u)
                                {
                                    if (hi_wmask[g][w] != 0u)
                                    {
                                        v_acc[w] = _mm512_mask_or_epi64(v_acc[w], (__mmask8)hi_wmask[g][w], v_acc[w], v_hi);
                                    }
                                }
                            }
                        }
                        if (__builtin_expect(row_ok, 1))
                        {
                            for (uint32_t w = 0u; w < nwords; w += 1u)
                            {
                                row[w] = (uint64_t)_mm512_reduce_or_epi64(v_acc[w]);
                            }
                            p += row_toks;
                            if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                            packed = true;
                        }
                    }
                }
            }
        }

        if (!packed)
        {
            // Register-accumulated flat row fallback (handles `|` bitmask chains like zydis encoder_instructions[], negative ints, partial rows) — ZERO STLF stalls!
            uint32_t q = p + 1u;
            uint32_t f = 0u;
            bool ok = true;
            while (q < limit && kinds[q] != WF_TOK_RBRACE)
            {
                if (f >= nf)
                {
                    ok = false;
                    break;
                }
                int64_t iv = 0;
                if (!wf_try_parse_init_int_or_chain(eng, kinds, datas, q, limit, &iv, &q))
                {
                    ok = false;
                    break;
                }
                const uint64_t uv = (uint64_t)iv & f_mask[f];
                const uint32_t w = f_w[f];
                row[w] |= uv << f_sh[f];
                if (__builtin_expect(f_hi_sh[f] != 0u, 0))
                {
                    row[w + 1u] |= uv >> f_hi_sh[f];
                }
                f += 1u;
                if (q < limit && kinds[q] == WF_TOK_COMMA)
                {
                    q += 1u;
                }
                else if (q < limit && kinds[q] == WF_TOK_RBRACE)
                {
                    break;
                }
                else
                {
                    ok = false;
                    break;
                }
            }
            if (!ok || q >= limit || kinds[q] != WF_TOK_RBRACE) break;
            if (fixed_miss < 2u) fixed_miss += 1u;
            p = q + 1u;
            if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
        }

        uint8_t* const dp = dst_base + idx * stride;
        const uint8_t* const rp = (const uint8_t*)row;
        if (stride >= 16u)
        {
            _mm_storeu_si128((__m128i*)dp, _mm_loadu_si128((const __m128i*)rp));
            _mm_storeu_si128((__m128i*)(dp + stride - 16u), _mm_loadu_si128((const __m128i*)(rp + stride - 16u)));
        }
        else if (stride >= 8u)
        {
            memcpy(dp, rp, 8u);
            memcpy(dp + stride - 8u, rp + stride - 8u, 8u);
        }
        else if (stride >= 4u)
        {
            memcpy(dp, rp, 4u);
            memcpy(dp + stride - 4u, rp + stride - 4u, 4u);
        }
        else
        {
            memcpy(dp, rp, stride);
        }
        idx += 1u;
    }

    if (idx != start_idx)
    {
        fr->idx = idx;
        const uint32_t end_w = (base_off - data_off) + idx * stride;
        if (end_w > written) written = end_w;
        *written_io = written;
    }
    return p;
}

static inline uint32_t wf_init_flat_int_array_avx512(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io, uint32_t p, uint32_t stop_at)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    if (p + 2u > stop_at || kinds[p] != WF_TOK_INT || kinds[p + 1u] != WF_TOK_COMMA) return p;

    const uint32_t ety = fr->elem_ty;
    const bool plain_int = (ety & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_FLOAT |
                                   BUSTER_WF_TY_VOID | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == 0u &&
                           !wf_ty_is_bool(ety);
    const uint32_t stride = fr->stride;
    if (!plain_int || (stride != 1u && stride != 2u && stride != 4u && stride != 8u)) return p;

    const uint32_t base_off = (uint32_t)fr->base_off;
    const uint32_t cap = eng->data_cap > base_off ? eng->data_cap - base_off : 0u;
    const uint32_t max_cap_el = cap / stride;
    const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
    uint32_t idx = fr->idx;
    if (idx >= max_lim) return p;

    uint32_t written = *written_io;
    if (root_unbounded)
    {
        const uint32_t start_rel = (base_off - data_off) + idx * stride;
        if (start_rel > written && data_off + start_rel <= eng->data_cap)
        {
            memset(eng->data_sec + data_off + written, 0, start_rel - written);
            written = start_rel;
        }
    }

    const uint32_t* const datas = tile->data;
    uint8_t* const dst = eng->data_sec + base_off;

    if (p + 32u <= stop_at && idx + 16u <= max_lim)
    {
        const __m256i vpat = _mm256_setr_epi8(
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA,
            (char)WF_TOK_INT, (char)WF_TOK_COMMA, (char)WF_TOK_INT, (char)WF_TOK_COMMA);
        const __m512i v_even = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
        while (p + 32u <= stop_at && idx + 16u <= max_lim)
        {
            if (_mm256_cmpeq_epi8_mask(_mm256_loadu_si256((const __m256i*)(kinds + p)), vpat) != UINT32_C(0xffffffff)) break;
            const __m512i v0 = _mm512_loadu_si512((const void*)(datas + p));
            const __m512i v1 = _mm512_loadu_si512((const void*)(datas + p + 16u));
            const __m512i vals = _mm512_permutex2var_epi32(v0, v_even, v1);
            if (stride == 1u)
            {
                _mm_storeu_si128((__m128i*)(dst + idx), _mm512_cvtepi32_epi8(vals));
            }
            else if (stride == 2u)
            {
                _mm256_storeu_si256((__m256i*)(dst + idx * 2u), _mm512_cvtepi32_epi16(vals));
            }
            else if (stride == 4u)
            {
                _mm512_storeu_si512((void*)(dst + idx * 4u), vals);
            }
            else
            {
                _mm512_storeu_si512((void*)(dst + idx * 8u), _mm512_cvtepu32_epi64(_mm512_castsi512_si256(vals)));
                _mm512_storeu_si512((void*)(dst + (idx + 8u) * 8u), _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(vals, 1)));
            }
            idx += 16u;
            p += 32u;
        }
    }

    while (p + 2u <= stop_at && idx < max_lim && kinds[p] == WF_TOK_INT && kinds[p + 1u] == WF_TOK_COMMA)
    {
        const uint32_t boff = idx * stride;
        const uint32_t v = datas[p];
        if (stride == 1u) dst[boff] = (uint8_t)v;
        else if (stride == 2u) { const uint16_t v16 = (uint16_t)v; memcpy(dst + boff, &v16, 2u); }
        else if (stride == 4u) memcpy(dst + boff, &v, 4u);
        else { const uint64_t v64 = (uint64_t)v; memcpy(dst + boff, &v64, 8u); }
        idx += 1u;
        p += 2u;
    }

    fr->idx = idx;
    const uint32_t end_w = (base_off - data_off) + idx * stride;
    if (end_w > written) written = end_w;
    *written_io = written;
    return p;
}

static inline __attribute__((always_inline)) bool wf_try_parse_init_int_or_chain(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit,
    int64_t* out_val, uint32_t* out_next)
{
    const uint8_t k0 = kinds[p];
    if (p + 1u < limit)
    {
        const uint8_t k1 = kinds[p + 1u];
        if (__builtin_expect(k1 == WF_TOK_COMMA || k1 == WF_TOK_RBRACE, 1))
        {
            if (k0 == WF_TOK_INT || k0 == WF_TOK_CHAR)
            {
                *out_val = (int64_t)(int32_t)datas[p];
                *out_next = p + 1u;
                return true;
            }
            if (k0 == WF_TOK_INT64)
            {
                *out_val = (int64_t)eng->i64_pool[datas[p]];
                *out_next = p + 1u;
                return true;
            }
            if (k0 == WF_TOK_IDENT)
            {
                const WfBind eb = eng->binds[datas[p]];
                if (wf_bind_is_fast(eb) && wf_val_is_imm(eb))
                {
                    *out_val = (int64_t)wf_val_disp(eb);
                    *out_next = p + 1u;
                    return true;
                }
            }
            return false;
        }
        if (k0 == WF_TOK_MINUS && p + 2u < limit &&
            (kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RBRACE))
        {
            if (k1 == WF_TOK_INT)
            {
                *out_val = -(int64_t)(int32_t)datas[p + 1u];
                *out_next = p + 2u;
                return true;
            }
            if (k1 == WF_TOK_INT64)
            {
                *out_val = -(int64_t)eng->i64_pool[datas[p + 1u]];
                *out_next = p + 2u;
                return true;
            }
        }
        if (k1 == WF_TOK_BITOR)
        {
            uint64_t acc = 0u;
            if (k0 == WF_TOK_INT || k0 == WF_TOK_CHAR)
            {
                acc = (uint64_t)(int64_t)(int32_t)datas[p];
            }
            else if (k0 == WF_TOK_INT64)
            {
                acc = eng->i64_pool[datas[p]];
            }
            else if (k0 == WF_TOK_IDENT)
            {
                const WfBind eb = eng->binds[datas[p]];
                if (!wf_bind_is_fast(eb) || !wf_val_is_imm(eb)) return false;
                acc = (uint64_t)(int64_t)wf_val_disp(eb);
            }
            else
            {
                return false;
            }
            uint32_t q = p + 1u;
            while (q + 1u < limit && kinds[q] == WF_TOK_BITOR)
            {
                const uint8_t nk = kinds[q + 1u];
                if (nk == WF_TOK_INT || nk == WF_TOK_CHAR)
                {
                    acc |= (uint64_t)(int64_t)(int32_t)datas[q + 1u];
                }
                else if (nk == WF_TOK_INT64)
                {
                    acc |= eng->i64_pool[datas[q + 1u]];
                }
                else if (nk == WF_TOK_IDENT)
                {
                    const WfBind eb = eng->binds[datas[q + 1u]];
                    if (!wf_bind_is_fast(eb) || !wf_val_is_imm(eb)) return false;
                    acc |= (uint64_t)(int64_t)wf_val_disp(eb);
                }
                else
                {
                    return false;
                }
                q += 2u;
            }
            if (q < limit && (kinds[q] == WF_TOK_COMMA || kinds[q] == WF_TOK_RBRACE))
            {
                *out_val = (int64_t)acc;
                *out_next = q;
                return true;
            }
        }
    }
    return false;
}

static inline void wf_store_raw_bytes_scalar_array(uint8_t* dst, uint32_t stride, const uint8_t* src, uint32_t n)
{
    if (stride == 1u)
    {
        memcpy(dst, src, n);
        return;
    }
    uint32_t i = 0u;
    if (stride == 2u)
    {
        for (; i + 16u <= n; i += 16u)
        {
            _mm256_storeu_si256((__m256i*)(dst + (size_t)i * 2u), _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(src + i))));
        }
        for (; i < n; i += 1u)
        {
            const uint16_t v16 = (uint16_t)src[i];
            memcpy(dst + (size_t)i * 2u, &v16, 2u);
        }
    }
    else if (stride == 4u)
    {
        for (; i + 16u <= n; i += 16u)
        {
            _mm512_storeu_si512((void*)(dst + (size_t)i * 4u), _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(src + i))));
        }
        for (; i < n; i += 1u)
        {
            const uint32_t v32 = (uint32_t)src[i];
            memcpy(dst + (size_t)i * 4u, &v32, 4u);
        }
    }
    else
    {
        for (; i + 8u <= n; i += 8u)
        {
            _mm512_storeu_si512((void*)(dst + (size_t)i * 8u), _mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)(src + i))));
        }
        for (; i < n; i += 1u)
        {
            const uint64_t v64 = (uint64_t)src[i];
            memcpy(dst + (size_t)i * 8u, &v64, 8u);
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_init_global_raw_bytes_cold(
    WfEngine* eng, WfInitFrame st[16], uint32_t* sp_io,
    uint32_t data_off, bool root_unbounded, uint32_t* written_io, uint32_t rb_idx)
{
    const WfRawBytes rb = eng->raw_bytes[rb_idx];
    const uint8_t* const rsrc = eng->raw_byte_buf + rb.offset;
    uint32_t sp = *sp_io;
    uint32_t written = *written_io;
    uint32_t bi = 0u;
    while (bi < rb.length && sp > 0u)
    {
        WfInitFrame* const fr = &st[sp - 1u];
        if (!fr->has_brace &&
            ((fr->is_array && fr->count != 0u && fr->idx >= fr->count) ||
             (fr->is_struct && fr->cur_fi == 0u)))
        {
            sp -= 1u;
            continue;
        }
        if (fr->is_array)
        {
            const uint32_t ety = fr->elem_ty;
            const bool plain_int = (ety & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK |
                                           BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == 0u &&
                                   !wf_ty_is_bool(ety);
            const uint32_t stride = fr->stride;
            if (plain_int && (stride == 1u || stride == 2u || stride == 4u || stride == 8u))
            {
                const uint32_t base_off = (uint32_t)fr->base_off;
                const uint32_t cap = eng->data_cap > base_off ? eng->data_cap - base_off : 0u;
                const uint32_t max_cap_el = cap / stride;
                const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
                if (fr->idx >= max_lim)
                {
                    if (!fr->has_brace) { sp -= 1u; continue; }
                    break;
                }
                uint32_t chunk = rb.length - bi;
                if (chunk > max_lim - fr->idx) chunk = max_lim - fr->idx;
                if (root_unbounded)
                {
                    const uint32_t start_rel = (base_off - data_off) + fr->idx * stride;
                    if (start_rel > written && data_off + start_rel <= eng->data_cap)
                    {
                        memset(eng->data_sec + data_off + written, 0, start_rel - written);
                        written = start_rel;
                    }
                }
                wf_store_raw_bytes_scalar_array(eng->data_sec + base_off + fr->idx * stride, stride, rsrc + bi, chunk);
                fr->idx += chunk;
                bi += chunk;
                const uint32_t end_w = (base_off - data_off) + fr->idx * stride;
                if (end_w > written) written = end_w;
                continue;
            }
        }
        uint32_t toff = (uint32_t)fr->base_off;
        uint32_t tty = fr->ty;
        if (fr->is_array)
        {
            if (fr->count != 0u && fr->idx >= fr->count) break;
            toff = (uint32_t)fr->base_off + fr->idx * fr->stride;
            tty = fr->elem_ty;
            fr->idx += 1u;
        }
        else if (fr->is_struct)
        {
            if (fr->cur_fi == 0u) break;
            const WfStructField f = eng->struct_fields[fr->cur_fi];
            toff = (uint32_t)fr->base_off + f.byte_off;
            tty = f.field_type;
            uint32_t nxt = f.next_field;
            if (!wf_ty_is_bitfield(f.field_type) && wf_type_byte_size(eng, f.field_type) > 0u)
            {
                while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off &&
                       !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                {
                    nxt = eng->struct_fields[nxt].next_field;
                }
            }
            fr->cur_fi = nxt;
        }
        const bool sub_arr = (tty & BUSTER_WF_TY_ARRAY) != 0u;
        const bool sub_st = !sub_arr && (tty & BUSTER_WF_TY_STRUCT) != 0u && (tty & BUSTER_WF_TY_PTR_MASK) == 0u;
        if ((sub_arr || sub_st) && sp < 16u)
        {
            st[sp++] = wf_make_init_frame_cold(eng, (int32_t)toff, tty, false);
            continue;
        }
        const uint32_t bv = (uint32_t)rsrc[bi++];
        if (root_unbounded)
        {
            const uint32_t tsz = wf_type_byte_size(eng, tty);
            const uint32_t need_end = (toff - data_off) + tsz;
            if (need_end > written && data_off + need_end <= eng->data_cap)
            {
                memset(eng->data_sec + data_off + written, 0, need_end - written);
                written = need_end;
            }
        }
        if (wf_ty_is_float(tty))
        {
            if (wf_ty_size_log2(tty) == 3u)
            {
                const double dv = (double)bv;
                if (toff + 8u <= eng->data_cap) memcpy(eng->data_sec + toff, &dv, 8u);
            }
            else
            {
                const float fv = (float)bv;
                if (toff + 4u <= eng->data_cap) memcpy(eng->data_sec + toff, &fv, 4u);
            }
        }
        else if (wf_ty_is_ldouble(tty))
        {
            const long double ldv = (long double)bv;
            if (toff + 16u <= eng->data_cap) memcpy(eng->data_sec + toff, &ldv, 16u);
        }
        else
        {
            wf_store_global_int_inline(eng, toff, tty, (int64_t)bv);
        }
        const uint32_t end_w = (toff - data_off) + wf_type_byte_size(eng, tty);
        if (end_w > written) written = end_w;
    }
    *sp_io = sp;
    *written_io = written;
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_init_global_step_cold(
    WfEngine* eng, WfInitFrame st[16], uint32_t* sp_io,
    uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t sp = *sp_io;
    uint32_t written = *written_io;

    while (sp > 0u && p < stop_at)
    {
        WfInitFrame* const fr = &st[sp - 1u];
        if (kinds[p] == WF_TOK_RBRACE)
        {
            if (fr->has_brace)
            {
                p += 1u;
                for (uint8_t rp = 0u; rp < fr->trailing_rparen && p < limit && kinds[p] == WF_TOK_RPAREN; rp += 1u) p += 1u;
            }
            sp -= 1u;
            if (sp > 0u && p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
            continue;
        }
        if (!fr->has_brace)
        {
            if ((fr->is_array && fr->count != 0u && fr->idx >= fr->count) ||
                (fr->is_struct && fr->cur_fi == 0u))
            {
                sp -= 1u;
                continue;
            }
        }
        if (__builtin_expect(kinds[p] == WF_TOK_RAW_BYTES, 0))
        {
            wf_init_global_raw_bytes_cold(eng, st, &sp, data_off, root_unbounded, &written, datas[p++]);
            continue;
        }

        const uint32_t op = p;
        uint32_t target_off = (uint32_t)fr->base_off;
        uint32_t target_ty = fr->ty;
        uint32_t range_cnt = 1u;
        uint32_t range_stride = 0u;

        if (__builtin_expect(kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET, 0))
        {
            bool first_des = true;
            while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
            {
                if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                    (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                {
                    const uint32_t sid = (target_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    const uint32_t fid = datas[p + 1u];
                    uint32_t fi = 0u;
                    const WfVal mf = wf_member_lookup_fi(eng, sid, fid, &fi);
                    target_off += (uint32_t)wf_val_disp(mf);
                    target_ty = wf_val_type(mf);
                    if (first_des && fr->is_struct && sid <= eng->struct_count)
                    {
                        uint32_t nxt = fi != 0u ? eng->struct_fields[fi].next_field : 0u;
                        if (__builtin_expect(fi != 0u && eng->structs[sid].has_overlap &&
                                             !wf_ty_is_bitfield(eng->struct_fields[fi].field_type) &&
                                             wf_type_byte_size(eng, eng->struct_fields[fi].field_type) > 0u, 0))
                        {
                            const uint32_t cur_bo = eng->struct_fields[fi].byte_off;
                            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= cur_bo &&
                                   !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                            {
                                nxt = eng->struct_fields[nxt].next_field;
                            }
                        }
                        fr->cur_fi = nxt;
                    }
                    p += 2u;
                }
                else if (kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    const int64_t di = wf_eval_const_expr_cold(eng, p, limit, &p);
                    int64_t di_hi = di;
                    if (p + 2u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
                    {
                        p += 3u;
                        di_hi = wf_eval_const_expr_cold(eng, p, limit, &p);
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    const uint32_t idx_v = di >= 0 ? (uint32_t)di : 0u;
                    const uint32_t idx_hi = di_hi >= di ? (uint32_t)di_hi : idx_v;
                    const uint32_t ety = wf_ty_deref_ext(eng, target_ty);
                    const uint32_t estr = wf_type_byte_size(eng, ety);
                    target_off += idx_v * estr;
                    target_ty = ety;
                    range_cnt = (idx_hi - idx_v) + 1u;
                    range_stride = estr;
                    if (first_des && fr->is_array) fr->idx = idx_hi + 1u;
                }
                else
                {
                    break;
                }
                first_des = false;
            }
            if (p < limit && kinds[p] == WF_TOK_ASSIGN) p += 1u;
        }
        else if (fr->is_array)
        {
            if (kinds[p] == WF_TOK_INT && p + 1u < stop_at && kinds[p + 1u] == WF_TOK_COMMA)
            {
                const uint32_t np = wf_init_flat_int_array_avx512(eng, fr, data_off, root_unbounded, &written, p, stop_at);
                if (np != p)
                {
                    p = np;
                    continue;
                }
            }
            if (kinds[p] == WF_TOK_LBRACE &&
                (fr->elem_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT &&
                (fr->count == 0u || fr->idx + 3u < fr->count) && p + 3u <= limit)
            {
                const uint32_t esid = (fr->elem_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const uint8_t k1 = kinds[p + 1u];
                if (esid != 0u && esid <= eng->struct_count && (eng->structs[esid].complete & 4u) == 0u &&
                    (k1 == WF_TOK_IDENT || k1 == WF_TOK_INT || k1 == WF_TOK_INT64 || k1 == WF_TOK_CHAR || k1 == WF_TOK_MINUS))
                {
                    const uint32_t np = wf_init_flat_struct_array_avx512(eng, fr, data_off, root_unbounded, &written, p, stop_at, limit);
                    if (np != p)
                    {
                        p = np;
                        continue;
                    }
                }
            }
            target_off = (uint32_t)fr->base_off + fr->idx * fr->stride;
            target_ty = fr->elem_ty;
            fr->idx += 1u;
        }
        else if (fr->is_struct)
        {
            if (fr->cur_fi != 0u)
            {
                // Tight inner scalar-field burst for flat struct initializers (e.g. generated instruction/descriptor tables):
                const uint32_t st_base = (uint32_t)fr->base_off;
                const bool st_zeroed = !root_unbounded || (sp > 1u && (st_base - data_off) + wf_type_byte_size(eng, fr->ty) <= written);
                if (__builtin_expect(st_zeroed, 1))
                {
                    const uint32_t st_sid = (fr->ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    const bool st_has_overlap = st_sid <= eng->struct_count && eng->structs[st_sid].has_overlap;
                    uint32_t fi = fr->cur_fi;
                    uint32_t max_end = 0u;
                    while (fi != 0u && p < stop_at)
                    {
                        const uint8_t pk = kinds[p];
                        if (pk == WF_TOK_RBRACE || pk == WF_TOK_DOT || pk == WF_TOK_LBRACKET) break;
                        const WfStructField f = eng->struct_fields[fi];
                        const uint32_t fty = f.field_type;
                        if ((fty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK |
                                    BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) != 0u ||
                            wf_ty_is_ldouble(fty))
                        {
                            break;
                        }
                        int64_t iv = 0;
                        uint32_t next_p = p;
                        if (!wf_try_parse_init_int_or_chain(eng, kinds, datas, p, limit, &iv, &next_p)) break;
                        const uint32_t foff = st_base + f.byte_off;
                        wf_store_global_int_inline(eng, foff, fty, iv);
                        const uint32_t eoff = (foff - data_off) + (1u << wf_ty_size_log2(fty));
                        if (eoff > max_end) max_end = eoff;
                        uint32_t nxt = f.next_field;
                        if (__builtin_expect(st_has_overlap && nxt != 0u && !wf_ty_is_bitfield(fty) &&
                                             eng->struct_fields[nxt].byte_off <= f.byte_off, 0))
                        {
                            if (wf_type_byte_size(eng, fty) > 0u)
                            {
                                while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off &&
                                       !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                                {
                                    nxt = eng->struct_fields[nxt].next_field;
                                }
                            }
                        }
                        fi = nxt;
                        p = next_p;
                        if (p < limit && kinds[p] == WF_TOK_COMMA)
                        {
                            p += 1u;
                            continue;
                        }
                        break;
                    }
                    fr->cur_fi = fi;
                    if (max_end > written) written = max_end;
                    if (p != op) continue;
                }
                const WfStructField f = eng->struct_fields[fr->cur_fi];
                target_off = (uint32_t)fr->base_off + f.byte_off;
                target_ty = f.field_type;
                uint32_t nxt = f.next_field;
                const uint32_t need_union_skip =
                    (uint32_t)(nxt != 0u) &
                    (uint32_t)(eng->struct_fields[nxt].byte_off <= f.byte_off) &
                    (uint32_t)(!wf_ty_is_bitfield(f.field_type));
                if (__builtin_expect(need_union_skip != 0u, 0))
                {
                    if (wf_type_byte_size(eng, f.field_type) > 0u)
                    {
                        while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off &&
                               !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                        {
                            nxt = eng->struct_fields[nxt].next_field;
                        }
                    }
                }
                fr->cur_fi = nxt;
            }
            else
            {
                uint32_t bd = 0u;
                while (p < limit)
                {
                    if (kinds[p] == WF_TOK_LBRACE) bd += 1u;
                    else if (kinds[p] == WF_TOK_RBRACE) { if (bd == 0u) break; bd -= 1u; }
                    else if (kinds[p] == WF_TOK_COMMA && bd == 0u) break;
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                if (p == op) p += 1u;
                continue;
            }
        }

        if (__builtin_expect(root_unbounded, 0))
        {
            const uint32_t tsz_z = wf_type_byte_size(eng, target_ty);
            const uint32_t span = range_cnt > 1u ? ((range_cnt - 1u) * range_stride + tsz_z) : tsz_z;
            const uint32_t need_end = (target_off - data_off) + span;
            if (need_end > written)
            {
                if (data_off + need_end <= eng->data_cap)
                {
                    memset(eng->data_sec + data_off + written, 0, need_end - written);
                    written = need_end;
                }
                else
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
            }
        }

        const bool t_is_arr = (target_ty & BUSTER_WF_TY_ARRAY) != 0u;
        const bool t_is_st = !t_is_arr && (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u;

        if (__builtin_expect(!t_is_arr && !t_is_st && range_cnt == 1u &&
                             !wf_ty_is_float(target_ty) && !wf_ty_is_ldouble(target_ty) && !wf_ty_is_i128(target_ty), 1))
        {
            int64_t iv = 0;
            uint32_t next_p = p;
            if (wf_try_parse_init_int_or_chain(eng, kinds, datas, p, limit, &iv, &next_p))
            {
                wf_store_global_int_inline(eng, target_off, target_ty, iv);
                p = next_p;
                const uint32_t end_w = (target_off - data_off) + (1u << wf_ty_size_log2(target_ty));
                if (end_w > written) written = end_w;
                if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                continue;
            }
        }

        if (__builtin_expect(t_is_arr && (kinds[p] == WF_TOK_STR || (kinds[p] == WF_TOK_LBRACE && p + 1u < limit && kinds[p + 1u] == WF_TOK_STR)), 0))
        {
            const uint32_t gstr_esz = wf_type_byte_size(eng, wf_ty_deref_ext(eng, target_ty));
            if (gstr_esz == 1u || gstr_esz == 4u)
            {
                const bool wrapped = (kinds[p] == WF_TOK_LBRACE);
                if (wrapped) p += 1u;
                const uint32_t total = wf_type_byte_size(eng, target_ty);
                if (gstr_esz == 1u)
                {
                    const uint32_t cap = eng->data_cap > target_off ? eng->data_cap - target_off : 0u;
                    const uint32_t lim = (total > 0u && total < cap) ? total : cap;
                    const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->data_sec + target_off, lim);
                    if (target_off + ulen > eng->data_cap || (total == 0u && target_off + ulen >= eng->data_cap))
                    {
                        wf_fail_cold(eng, "data section capacity exceeded");
                    }
                    else if (ulen < lim)
                    {
                        eng->data_sec[target_off + ulen] = 0;
                    }
                    const uint32_t end_off = (target_off - data_off) + (total > 0u ? total : ulen + 1u);
                    if (end_off > written) written = end_off;
                }
                else
                {
                    uint8_t tmp[4096];
                    uint32_t wbuf[1024];
                    const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, (uint32_t)sizeof(tmp));
                    const uint32_t wn = wf_utf8_to_utf32_cold(tmp, ulen, wbuf, 1024u);
                    const uint32_t max_el = total > 0u ? (total >> 2) : (wn + 1u);
                    const uint32_t ncpy = wn < max_el ? wn : max_el;
                    for (uint32_t ci = 0u; ci < ncpy; ci += 1u)
                    {
                        if (target_off + (ci + 1u) * 4u <= eng->data_cap)
                        {
                            memcpy(eng->data_sec + target_off + ci * 4u, &wbuf[ci], 4u);
                        }
                        else
                        {
                            wf_fail_cold(eng, "data section capacity exceeded");
                            break;
                        }
                    }
                    const uint32_t end_off = (target_off - data_off) + (total > 0u ? total : (ncpy + 1u) * 4u);
                    if (end_off > written) written = end_off;
                }
                if (wrapped && p < limit && kinds[p] == WF_TOK_RBRACE) p += 1u;
                if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
                continue;
            }
        }

        if ((t_is_arr || t_is_st) && sp < 16u)
        {
            uint32_t cl_lbrace = 0u;
            uint8_t cl_outer_p = 0u;
            if (__builtin_expect(kinds[p] == WF_TOK_LPAREN, 0) && wf_match_compound_lit_cold(eng, p, limit, &cl_lbrace, &cl_outer_p, NULL))
            {
                const uint32_t tsz = wf_push_init_frame_inline(eng, &st[sp], (int32_t)target_off, target_ty, true);
                st[sp++].trailing_rparen = cl_outer_p;
                p = cl_lbrace + 1u;
                if ((target_off - data_off) + tsz > written) written = (target_off - data_off) + tsz;
                continue;
            }
            const bool braced = (kinds[p] == WF_TOK_LBRACE);
            const uint32_t tsz = wf_push_init_frame_inline(eng, &st[sp++], (int32_t)target_off, target_ty, braced);
            if (braced) p += 1u;
            if ((target_off - data_off) + tsz > written) written = (target_off - data_off) + tsz;
            continue;
        }

        const bool scalar_braced = (kinds[p] == WF_TOK_LBRACE);
        if (scalar_braced) p += 1u;
        const uint32_t val_p = p;
        for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
        {
            p = val_p;
            wf_eval_global_scalar_cold(eng, target_off + ri * range_stride, target_ty, &p, limit);
        }
        const uint32_t tsz = wf_type_byte_size(eng, target_ty);
        const uint32_t end_w = (target_off - data_off) + (range_cnt > 1u ? (range_cnt - 1u) * range_stride + tsz : tsz);
        if (end_w > written) written = end_w;
        if (scalar_braced && p < limit && kinds[p] == WF_TOK_RBRACE) p += 1u;
        if (p < limit && kinds[p] == WF_TOK_COMMA) p += 1u;
        if (p == op) p += 1u;
    }

    *sp_io = sp;
    *written_io = written;
    return p;
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_lower_local_decl_cold(WfEngine* eng, uint32_t p)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t body_end = eng->fn_body_end;
    const uint32_t used_callee = eng->fn_used_callee;
    uint32_t next_callee = eng->fn_next_callee;
    uint32_t dp = p;
    uint32_t base_ty = 0u;
    bool is_static = false, is_extern = false, is_typedef = false;
    eng->decl_is_tls = false;
    if (wf_parse_type_spec(eng, &dp, body_end, &base_ty, &is_static, &is_extern, &is_typedef))
    {
        const bool is_tls = eng->decl_is_tls;
        const uint8_t base_ex = eng->last_ty_extra;
        const uint8_t decl_bd = bdepths[p];
        p = dp;
        uint32_t stmt_semi = wf_next_bit(tile->semi_mask, p, body_end);
        while (stmt_semi < body_end && bdepths[stmt_semi] != decl_bd)
        {
            stmt_semi = wf_next_bit(tile->semi_mask, stmt_semi + 1u, body_end);
        }
        if (is_typedef)
        {
            while (p < stmt_semi)
            {
                const uint32_t old_p = p;
                uint32_t ty = base_ty;
                bool top_c = (base_ex & 8u) != 0u;
                bool ptr_c = (base_ex & 1u) != 0u;
                while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
                {
                    if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; ty = wf_ty_ptr(ty, 0u); }
                    else if (kinds[p] == WF_TOK_KW_CONST) top_c = true;
                    p += 1u;
                }
                const uint8_t tex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
                if (p < stmt_semi && kinds[p] == WF_TOK_IDENT)
                {
                    const uint32_t tid = datas[p++];
                    uint32_t dims[8];
                    uint32_t nd = 0u;
                    while (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t d = 0u;
                        if (p < stmt_semi && kinds[p] != WF_TOK_RBRACKET)
                        {
                            const int64_t dv = wf_eval_const_expr_cold(eng, p, stmt_semi, &p);
                            if (dv > 0) d = (uint32_t)dv;
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        if (nd < 8u) dims[nd++] = d;
                    }
                    for (int di = (int)nd - 1; di >= 0; di -= 1) ty = wf_make_array_type_cold(eng, ty, dims[di]);
                    wf_bind_push(eng, tid, wf_bind_sym(WF_SYM_TYPEDEF, ty));
                    wf_set_ty_extra(eng, tid, tex);
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_COMMA) { p += 1u; continue; }
                if (p == old_p) p += 1u;
            }
            return stmt_semi < body_end ? stmt_semi + 1u : body_end;
        }
        while (p < stmt_semi)
        {
            const uint32_t old_p = p;
            uint32_t dty = base_ty;
            bool top_c = (base_ex & 8u) != 0u;
            bool ptr_c = (base_ex & 1u) != 0u;
            while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
            {
                if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; dty = wf_ty_ptr(dty, 0u); }
                else if (kinds[p] == WF_TOK_KW_CONST) top_c = true;
                p += 1u;
            }
            const uint8_t dex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
            uint32_t vid = 0u;
            bool is_fp = false;
            bool is_ptr_to_arr = false;
            if (p + 2u < stmt_semi && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_STAR)
            {
                is_fp = true;
                const uint8_t outer_pd = pdepths[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                         kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                    p += 1u;
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_IDENT) vid = datas[p++];
                uint32_t fp_dims[8];
                uint32_t fp_nd = 0u;
                bool fp_unsized = false;
                while (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t d = 0u;
                    if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET) fp_unsized = true;
                    else if (p < stmt_semi)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, p, stmt_semi, &p);
                        if (dv > 0) d = (uint32_t)dv;
                    }
                    if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    if (fp_nd < 8u) fp_dims[fp_nd++] = d;
                }
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, stmt_semi, outer_pd);
                if (p < stmt_semi && kinds[p] == WF_TOK_RPAREN) p += 1u;
                if (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                {
                    is_ptr_to_arr = true;
                    uint32_t dims[8];
                    uint32_t nd = 0u;
                    while (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t d = 1u;
                        if (p < stmt_semi && kinds[p] != WF_TOK_RBRACKET)
                        {
                            const int64_t dv = wf_eval_const_expr_cold(eng, p, stmt_semi, &p);
                            if (dv > 0) d = (uint32_t)dv;
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        if (nd < 8u) dims[nd++] = d;
                    }
                    for (int di = (int)nd - 1; di >= 0; di -= 1) dty = wf_make_array_type_cold(eng, dty, dims[di]);
                    dty = (dty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                }
                else
                {
                    while (p < stmt_semi && kinds[p] == WF_TOK_LPAREN)
                    {
                        const uint8_t pd2 = pdepths[p];
                        p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, stmt_semi, pd2);
                        if (p < stmt_semi && kinds[p] == WF_TOK_RPAREN) p += 1u;
                    }
                    dty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(dty)) : wf_ty_fnptr(dty);
                    for (uint32_t es = 0u; es < extra_stars; es += 1u) dty = wf_ty_ptr(dty, 0u);
                    for (int di = (int)fp_nd - 1; di >= 0; di -= 1) dty = wf_make_array_type_cold(eng, dty, fp_dims[di]);
                }
                (void)fp_unsized;
            }
            else if (p < stmt_semi && kinds[p] == WF_TOK_IDENT)
            {
                vid = datas[p++];
            }
            while (p < stmt_semi && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                else wf_parse_asm_rename_cold(eng, &p, stmt_semi, vid);
            }
            if (vid != 0u)
            {
                // Local function prototype `int f(char *);` -> bind as WF_SYM_FUNC and skip parameter list!
                if (!is_fp && p < stmt_semi && kinds[p] == WF_TOK_LPAREN)
                {
                    wf_set_bind(eng, vid, wf_bind_sym(WF_SYM_FUNC, dty));
                    uint32_t pd = 1u;
                    p += 1u;
                    while (p < stmt_semi && pd > 0u)
                    {
                        if (kinds[p] == WF_TOK_LPAREN) pd += 1u;
                        else if (kinds[p] == WF_TOK_RPAREN) pd -= 1u;
                        p += 1u;
                    }
                    if (p < stmt_semi && kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA) p += 1u;
                    continue;
                }
                uint32_t dims[8];
                uint32_t nd = 0u;
                bool unsized_arr = false;
                if (!is_ptr_to_arr)
                {
                    while (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t d = 0u;
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                        {
                            unsized_arr = true;
                        }
                        else if (p < stmt_semi)
                        {
                            const int64_t dv = wf_eval_const_expr_cold(eng, p, stmt_semi, &p);
                            if (dv > 0) d = (uint32_t)dv;
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        if (nd < 8u) dims[nd++] = d;
                    }
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                const bool pre_unsized = (nd == 0u) && (dty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(dty) != 0u &&
                                         eng->arr_info[wf_ty_arr_id(dty)].elem_count == 0u;
                const bool unsized_static_brace = is_static && ((unsized_arr && nd > 0u && dims[0] == 0u) || pre_unsized) &&
                                                  p + 1u < stmt_semi && kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_LBRACE;
                if (unsized_arr && nd > 0u && dims[0] == 0u && p + 1u < stmt_semi && kinds[p] == WF_TOK_ASSIGN)
                {
                    if (kinds[p + 1u] == WF_TOK_STR)
                    {
                        uint32_t sp_tmp = p + 1u;
                        uint8_t tmp[4096];
                        const uint32_t blen = wf_unescape_adj_str_cold(eng, &sp_tmp, stmt_semi, tmp, sizeof(tmp));
                        if (nd == 1u && wf_type_byte_size(eng, dty) == 4u)
                        {
                            uint32_t wtmp[4096];
                            dims[0] = wf_utf8_to_utf32_cold(tmp, blen, wtmp, 4096u) + 1u;
                        }
                        else
                        {
                            dims[0] = blen + 1u;
                        }
                    }
                    else if (!is_static && kinds[p + 1u] == WF_TOK_LBRACE)
                    {
                        dims[0] = wf_count_brace_elems_cold(eng, p + 1u, stmt_semi);
                    }
                }
                wf_set_ty_extra(eng, vid, dex);
                uint32_t elem_ty = pre_unsized ? eng->arr_info[wf_ty_arr_id(dty)].elem_type : dty;
                for (int di = (int)nd - 1; di >= 1; di -= 1)
                {
                    elem_ty = wf_make_array_type_cold(eng, elem_ty, dims[di]);
                }
                uint32_t var_ty = nd > 0u ? wf_make_array_type_cold(eng, elem_ty, dims[0]) : dty;
                if (pre_unsized && !is_static && p + 1u < stmt_semi && kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_LBRACE)
                {
                    var_ty = wf_make_array_type_cold(eng, elem_ty, wf_count_brace_elems_cold(eng, p + 1u, stmt_semi));
                }
                const bool is_arr = (var_ty & BUSTER_WF_TY_ARRAY) != 0u;
                const bool is_st = !is_arr && (var_ty & BUSTER_WF_TY_STRUCT) != 0u && (var_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
                if (is_extern)
                {
                    uint32_t sym_idx = eng->ident_sym_idx[vid];
                    if (sym_idx == 0u)
                    {
                        sym_idx = wf_add_sym_id(eng, vid, SHN_UNDEF, 0u, 0u, STB_GLOBAL, is_tls ? STT_TLS : STT_OBJECT);
                        wf_set_ident_sym_idx(eng, vid, sym_idx);
                    }
                    wf_bind_push(eng, vid, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, var_ty));
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA) p += 1u;
                    continue;
                }
                uint32_t bsz = wf_type_byte_size(eng, var_ty);
                if (is_static || is_tls)
                {
                    uint32_t sym_idx = 0u;
                    if (p < stmt_semi && kinds[p] == WF_TOK_ASSIGN)
                    {
                        p += 1u;
                        if (is_tls)
                        {
                            uint8_t* const saved_ds = eng->data_sec;
                            const uint32_t saved_dc = eng->data_cap;
                            const uint32_t saved_du = eng->data_used;
                            const uint32_t toff = (eng->tdata_used + 15u) & ~15u;
                            eng->data_sec = eng->tdata;
                            eng->data_cap = eng->tdata_cap;
                            if (toff + bsz <= eng->tdata_cap)
                            {
                                if (bsz > 0u) memset(eng->tdata + toff, 0, bsz);
                            }
                            else
                            {
                                wf_fail_cold(eng, "tdata section capacity exceeded");
                            }
                            eng->data_used = toff + bsz;
                            const uint32_t wr = wf_init_global_mem_cold(eng, toff, var_ty, &p, stmt_semi);
                            eng->data_sec = saved_ds;
                            eng->data_cap = saved_dc;
                            eng->data_used = saved_du;
                            if (unsized_static_brace)
                            {
                                const uint32_t esz = wf_type_byte_size(eng, elem_ty);
                                const uint32_t final_cnt = esz > 0u ? ((wr + esz - 1u) / esz) : 0u;
                                var_ty = wf_make_array_type_cold(eng, elem_ty, final_cnt);
                                bsz = wf_type_byte_size(eng, var_ty);
                                if (bsz > wr)
                                {
                                    if (toff + bsz <= eng->tdata_cap) memset(eng->tdata + toff + wr, 0, bsz - wr);
                                    else wf_fail_cold(eng, "tdata section capacity exceeded");
                                }
                            }
                            const uint32_t fsz = wr > bsz ? wr : bsz;
                            bool all_zero = true;
                            for (uint32_t zi = 0u; zi < fsz && toff + zi < eng->tdata_cap; zi += 1u)
                            {
                                if (eng->tdata[toff + zi] != 0u) { all_zero = false; break; }
                            }
                            if (all_zero)
                            {
                                const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                                const uint32_t zsz = fsz > 0u ? fsz : 1u;
                                eng->tbss_used = boff + zsz;
                                sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TBSS, boff, zsz, STB_LOCAL, STT_TLS);
                            }
                            else
                            {
                                if (toff + fsz > eng->tdata_used) eng->tdata_used = toff + fsz;
                                sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TDATA, toff, fsz, STB_LOCAL, STT_TLS);
                            }
                        }
                        else
                        {
                            const uint32_t doff = (eng->data_used + 15u) & ~15u;
                            if (doff + bsz <= eng->data_cap)
                            {
                                if (bsz > 0u) memset(eng->data_sec + doff, 0, bsz);
                            }
                            else
                            {
                                wf_fail_cold(eng, "data section capacity exceeded");
                            }
                            eng->data_used = doff + bsz;
                            const uint32_t wr = wf_init_global_mem_cold(eng, doff, var_ty, &p, stmt_semi);
                            if (unsized_static_brace)
                            {
                                const uint32_t esz = wf_type_byte_size(eng, elem_ty);
                                const uint32_t final_cnt = esz > 0u ? ((wr + esz - 1u) / esz) : 0u;
                                var_ty = wf_make_array_type_cold(eng, elem_ty, final_cnt);
                                bsz = wf_type_byte_size(eng, var_ty);
                                if (bsz > wr)
                                {
                                    if (doff + bsz <= eng->data_cap) memset(eng->data_sec + doff + wr, 0, bsz - wr);
                                    else wf_fail_cold(eng, "data section capacity exceeded");
                                }
                            }
                            const uint32_t fsz = wr > bsz ? wr : bsz;
                            if (doff + fsz > eng->data_used) eng->data_used = doff + fsz;
                            sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_DATA, doff, fsz, STB_LOCAL, STT_OBJECT);
                        }
                    }
                    else if (is_tls)
                    {
                        const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                        const uint32_t fsz = bsz > 0u ? bsz : 1u;
                        eng->tbss_used = boff + fsz;
                        sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TBSS, boff, fsz, STB_LOCAL, STT_TLS);
                    }
                    else
                    {
                        const uint32_t boff = (eng->bss_used + 15u) & ~15u;
                        const uint32_t fsz = bsz > 0u ? bsz : 1u;
                        eng->bss_used = boff + fsz;
                        sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_BSS, boff, fsz, STB_LOCAL, STT_OBJECT);
                    }
                    // Store local static sym_idx in WfBind[32:63] so we NEVER clobber a file-scope global of the same name!
                    wf_bind_push(eng, vid, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, var_ty) | ((uint64_t)sym_idx << 32));
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA) p += 1u;
                    continue;
                }
                const bool is_i128 = wf_ty_is_i128(var_ty);
                const bool is_ld = wf_ty_is_ldouble(var_ty);
                const bool promote_reg = !is_arr && !is_st && !is_i128 && !is_ld && decl_bd == 1u && pdepths[dp] == 0u && next_callee < used_callee &&
                                         (next_callee < 4u || (var_ty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
                                         !wf_is_addr_taken_fast(eng, vid);
                uint8_t preg = 0xffu;
                int32_t slot_off = 0;
                const uint32_t total_sz = (bsz + 7u) & ~7u;
                if (promote_reg)
                {
                    preg = wf_callee_regs[next_callee++];
                    wf_bind_push(eng, vid, wf_bind_local_reg(preg, var_ty));
                }
                else
                {
                    if (total_sz >= 16u) eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                    eng->fn_next_slot -= (int32_t)(total_sz < 8u ? 8u : total_sz);
                    slot_off = eng->fn_next_slot;
                    wf_bind_push(eng, vid, wf_bind_local_stack(slot_off, var_ty));
                }
                eng->fn_next_callee = (uint8_t)next_callee;
                if (p < stmt_semi && kinds[p] == WF_TOK_ASSIGN)
                {
                    p += 1u;
                    const uint32_t arr_esz = is_arr ? wf_type_byte_size(eng, wf_ty_deref_ext(eng, var_ty)) : 0u;
                    if (p < stmt_semi && (kinds[p] == WF_TOK_LBRACE ||
                                          (is_arr && (arr_esz == 1u || arr_esz == 4u) && kinds[p] == WF_TOK_STR)))
                    {
                        const uint32_t zsz = total_sz < 8u ? 8u : total_sz;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        for (uint32_t zo = 0u; zo < zsz; zo += 8u)
                        {
                            wf_maybe_flush_mops(eng);
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot_off + (int32_t)zo));
                        }
                        wf_init_local_mem_cold(eng, slot_off, var_ty, &p, stmt_semi);
                    }
                    else
                    {
                        const uint32_t es = p;
                        uint32_t cm = wf_next_bit(tile->comma_mask, p, stmt_semi);
                        const uint8_t cur_pd = (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u));
                        while (cm < stmt_semi && (pdepths[cm] != cur_pd || bdepths[cm] != decl_bd))
                        {
                            cm = wf_next_bit(tile->comma_mask, cm + 1u, stmt_semi);
                        }
                        p = cm;
                        if (is_st)
                        {
                            const WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
                            const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                            wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot_off, sbase, wf_val_disp(iv), bsz);
                        }
                        else if (is_ld)
                        {
                            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
                            if (!wf_ty_is_ldouble(wf_val_type(iv))) iv = wf_emit_ldouble_cast_cold(eng, iv, var_ty, WF_REG_RAX);
                            const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                            wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, slot_off, sbase, wf_val_disp(iv));
                        }
                        else if (is_i128)
                        {
                            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
                            if (!wf_ty_is_i128(wf_val_type(iv))) iv = wf_emit_i128_cast_cold(eng, iv, var_ty, WF_REG_RAX);
                            const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                            wf_emit_i128_copy_cold(eng, WF_REG_RBP, slot_off, sbase, wf_val_disp(iv));
                        }
                        else if (preg != 0xffu)
                        {
                            WfVal iv = wf_lower_expr_slice(eng, es, p, preg);
                            const uint32_t ity = wf_val_type(iv);
                            if (wf_ty_is_float(var_ty) || wf_ty_is_float(ity) || wf_ty_is_ldouble(ity) || wf_ty_is_bool(var_ty) || wf_ty_is_i128(ity) ||
                                (wf_ty_size_log2(var_ty) == 3u && wf_ty_size_log2(ity) < 3u))
                            {
                                iv = wf_emit_cast_cold(eng, iv, var_ty, preg);
                            }
                            wf_emit_load_lval(eng, iv, preg);
                        }
                        else
                        {
                            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
                            const uint32_t ity = wf_val_type(iv);
                            if (wf_ty_is_float(var_ty) || wf_ty_is_float(ity) || wf_ty_is_ldouble(ity) || wf_ty_is_bool(var_ty) || wf_ty_is_i128(ity) ||
                                (wf_ty_size_log2(var_ty) == 3u && wf_ty_size_log2(ity) < 3u))
                            {
                                iv = wf_emit_cast_cold(eng, iv, var_ty, WF_REG_RAX);
                            }
                            wf_emit_load_lval(eng, iv, WF_REG_RAX);
                            uint32_t st_sz = 2u;
                            const uint32_t st_op = wf_store_op_for_type(var_ty, &st_sz);
                            wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot_off));
                        }
                    }
                }
            }
            if (p < stmt_semi && kinds[p] == WF_TOK_COMMA) p += 1u;
            if (p == old_p) p += 1u;
        }
        eng->fn_next_callee = (uint8_t)next_callee;
        return stmt_semi < body_end ? stmt_semi + 1u : body_end;
    }
    return p + 1u;
}

// Compact ~1 KB fast path for single scalar/pointer local declarations:
//   [const] (int|char|short|long|unsigned|float|double|void|TypedefName) [*...] ident [; | = expr ;]
// Skips wf_parse_type_impl and keeps giant wf_lower_local_decl_cold (-Oz) completely out of L1I!
BUSTER_WF_WARM
static uint32_t wf_lower_local_decl_fast(WfEngine* eng, uint32_t p)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t body_end = eng->fn_body_end;
    uint32_t q = p;
    bool top_c = false;
    bool ptr_c = false;
    uint8_t base_ex = 0u;
    if (kinds[q] == WF_TOK_KW_CONST)
    {
        top_c = true;
        q += 1u;
    }
    uint32_t ty = 0u;
    const uint8_t tk = kinds[q];
    if (tk == WF_TOK_IDENT)
    {
        const uint32_t tid = datas[q];
        const WfBind tb = eng->binds[tid];
        if (wf_bind_sym_kind(tb) != WF_SYM_TYPEDEF) return wf_lower_local_decl_cold(eng, p);
        ty = wf_val_type(tb);
        if ((ty & BUSTER_WF_TY_ARRAY) != 0u || wf_ty_is_i128(ty) || wf_ty_is_ldouble(ty))
        {
            return wf_lower_local_decl_cold(eng, p);
        }
        base_ex = eng->ident_ty_extra[tid];
        ptr_c = (base_ex & 1u) != 0u;
        if ((base_ex & 8u) != 0u) top_c = true;
        q += 1u;
    }
    else if (tk == WF_TOK_KW_INT) { ty = wf_ty_scalar(2u, false); q += 1u; }
    else if (tk == WF_TOK_KW_CHAR) { ty = wf_ty_scalar(0u, false); q += 1u; }
    else if (tk == WF_TOK_KW_SHORT) { ty = wf_ty_scalar(1u, false); q += 1u; }
    else if (tk == WF_TOK_KW_LONG) { ty = wf_ty_scalar(3u, false); q += 1u; }
    else if (tk == WF_TOK_KW_UNSIGNED)
    {
        q += 1u;
        const uint8_t tk2 = kinds[q];
        if (tk2 == WF_TOK_KW_INT) { ty = wf_ty_scalar(2u, true); q += 1u; }
        else if (tk2 == WF_TOK_KW_CHAR) { ty = wf_ty_scalar(0u, true); q += 1u; }
        else if (tk2 == WF_TOK_KW_SHORT) { ty = wf_ty_scalar(1u, true); q += 1u; }
        else if (tk2 == WF_TOK_KW_LONG) { ty = wf_ty_scalar(3u, true); q += 1u; }
        else { ty = wf_ty_scalar(2u, true); }
    }
    else if (tk == WF_TOK_KW_DOUBLE) { ty = wf_ty_float(true); q += 1u; }
    else if (tk == WF_TOK_KW_FLOAT) { ty = wf_ty_float(false); q += 1u; }
    else if (tk == WF_TOK_KW_VOID) { ty = wf_ty_void(); q += 1u; }
    else
    {
        return wf_lower_local_decl_cold(eng, p);
    }

    while (q < body_end)
    {
        const uint8_t pk = kinds[q];
        if (pk == WF_TOK_STAR) { ptr_c = top_c; top_c = false; ty = wf_ty_ptr(ty, 0u); q += 1u; }
        else if (pk == WF_TOK_KW_CONST) { top_c = true; q += 1u; }
        else if (pk == WF_TOK_KW_RESTRICT || pk == WF_TOK_KW_VOLATILE) { q += 1u; }
        else break;
    }

    if (q + 1u >= body_end || kinds[q] != WF_TOK_IDENT ||
        (tk == WF_TOK_KW_VOID && (ty & BUSTER_WF_TY_PTR_MASK) == 0u) ||
        ((ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u))
    {
        return wf_lower_local_decl_cold(eng, p);
    }

    const uint32_t vid = datas[q];
    const uint8_t after = kinds[q + 1u];
    if (after != WF_TOK_SEMI && after != WF_TOK_ASSIGN)
    {
        return wf_lower_local_decl_cold(eng, p);
    }
    const uint8_t decl_bd = tile->brace_depth[p];
    const uint8_t dex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));

    if (after == WF_TOK_SEMI)
    {
        wf_set_ty_extra(eng, vid, dex);
        uint32_t next_callee = eng->fn_next_callee;
        if (decl_bd == 1u && next_callee < eng->fn_used_callee &&
            (next_callee < 4u || (ty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
            !wf_is_addr_taken_fast(eng, vid))
        {
            const uint8_t preg = wf_callee_regs[next_callee++];
            eng->fn_next_callee = (uint8_t)next_callee;
            wf_bind_push(eng, vid, wf_bind_local_reg(preg, ty));
        }
        else
        {
            eng->fn_next_slot -= 8;
            wf_bind_push(eng, vid, wf_bind_local_stack(eng->fn_next_slot, ty));
        }
        return q + 2u;
    }

    const uint32_t es = q + 2u;
    if (es >= body_end || kinds[es] == WF_TOK_LBRACE)
    {
        return wf_lower_local_decl_cold(eng, p);
    }
    uint32_t semi = wf_next_bit_inbounds(tile->semi_mask, es, body_end);
    while (semi < body_end && tile->brace_depth[semi] != decl_bd)
    {
        semi = wf_next_bit(tile->semi_mask, semi + 1u, body_end);
    }
    uint32_t cm = wf_next_bit_inbounds(tile->comma_mask, es, semi);
    if (__builtin_expect(cm < semi, 0))
    {
        const uint8_t decl_pd = tile->paren_depth[p];
        while (cm < semi && (tile->paren_depth[cm] != decl_pd || tile->brace_depth[cm] != decl_bd))
        {
            cm = wf_next_bit_inbounds(tile->comma_mask, cm + 1u, semi);
        }
        if (cm < semi) return wf_lower_local_decl_cold(eng, p);
    }

    wf_set_ty_extra(eng, vid, dex);
    uint32_t next_callee = eng->fn_next_callee;
    const bool promote_reg = decl_bd == 1u && next_callee < eng->fn_used_callee &&
                             (next_callee < 4u || (ty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
                             !wf_is_addr_taken_fast(eng, vid);
    uint8_t preg = 0xffu;
    int32_t slot_off = 0;
    if (promote_reg)
    {
        preg = wf_callee_regs[next_callee++];
        eng->fn_next_callee = (uint8_t)next_callee;
        wf_bind_push(eng, vid, wf_bind_local_reg(preg, ty));
    }
    else
    {
        eng->fn_next_slot -= 8;
        slot_off = eng->fn_next_slot;
        wf_bind_push(eng, vid, wf_bind_local_stack(slot_off, ty));
    }
    const uint8_t dst_reg = preg != 0xffu ? preg : WF_REG_RAX;
    WfVal iv = wf_lower_expr_short(eng, es, semi, dst_reg, 0u);
    const uint32_t ity = wf_val_type(iv);
    if (__builtin_expect(wf_ty_is_float(ty) || wf_ty_is_float(ity) || wf_ty_is_ldouble(ity) ||
                         wf_ty_is_bool(ty) || wf_ty_is_i128(ity) ||
                         (wf_ty_size_log2(ty) == 3u && wf_ty_size_log2(ity) < 3u), 0))
    {
        iv = wf_emit_cast_cold(eng, iv, ty, dst_reg);
    }
    wf_emit_load_lval(eng, iv, dst_reg);
    if (preg == 0xffu)
    {
        uint32_t st_sz = 2u;
        const uint32_t st_op = wf_store_op_for_type(ty, &st_sz);
        wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot_off));
    }
    return semi < body_end ? semi + 1u : body_end;
}

BUSTER_WF_WARM
static uint32_t wf_scan_addr_taken_cold(const WfTile* tile, uint32_t body_start, uint32_t body_end, uint32_t* addr_taken_ids, uint64_t* out_bloom)
{
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t nat = 0u;
    uint64_t bloom = 0u;
    const uint32_t s = body_start + 1u;
    if (s + 1u >= body_end) { *out_bloom = 0u; return 0u; }
    const uint32_t end_w = (body_end + 63u) >> 6;
    uint32_t w = s >> 6;
    uint64_t bits = tile->amp_mask[w] & (~UINT64_C(0) << (s & 63u));
    for (;;)
    {
        while (bits != 0u)
        {
            const uint32_t ai = (w << 6) + (uint32_t)__builtin_ctzll(bits);
            if (ai + 1u >= body_end) { *out_bloom = bloom; return nat; }
            const uint8_t pk = kinds[ai - 1u];
            // Never exclude WF_TOK_RPAREN so casts like `(void*)&x` ALWAYS mark `x` address-taken!
            const bool is_bin_amp = (pk == WF_TOK_IDENT || pk == WF_TOK_INT || pk == WF_TOK_INT64 ||
                                     pk == WF_TOK_RBRACKET || pk == WF_TOK_INC || pk == WF_TOK_DEC);
            if (!is_bin_amp)
            {
                // `&x...` and `&(x...` mark x as before. Behind two or more `(` (`&((x))`, a macro-wrapped
                // `&(M(x))`), x is marked when the `)`s right after it close every `(` and no `->` or `[`
                // follows them: the operand is then x itself. `&((base + i))->f`, `&((t)->a[i])` and a
                // binary `(s) & ((n) - 1)` name no local. Missing a mark leaves x in a register and is wrong
                // code; an extra one costs a frame slot.
                uint32_t aid = 0u;
                uint32_t q = ai + 1u;
                while (q < body_end && kinds[q] == WF_TOK_LPAREN) q += 1u;
                if (q < body_end && kinds[q] == WF_TOK_IDENT)
                {
                    if (q - (ai + 1u) <= 1u)
                    {
                        aid = datas[q];
                    }
                    else
                    {
                        uint32_t r = q + 1u;
                        while (r < body_end && kinds[r] == WF_TOK_RPAREN) r += 1u;
                        const bool closes = (r - (q + 1u)) >= (q - (ai + 1u));
                        const bool pointee = r < body_end && (kinds[r] == WF_TOK_ARROW || kinds[r] == WF_TOK_LBRACKET);
                        if (closes && !pointee) aid = datas[q];
                    }
                }
                if (aid != 0u)
                {
                    const uint64_t bbit = UINT64_C(1) << (aid & 63u);
                    if ((bloom & bbit) == 0u || !wf_is_addr_taken(addr_taken_ids, nat, aid))
                    {
                        if (nat < 64u)
                        {
                            addr_taken_ids[nat++] = aid;
                            bloom |= bbit;
                        }
                        else
                        {
                            *out_bloom = ~UINT64_C(0);
                            return 255u;
                        }
                    }
                }
            }
            bits &= bits - 1u;
        }
        w += 1u;
        if (w >= end_w) break;
        bits = tile->amp_mask[w];
    }
    *out_bloom = bloom;
    return nat;
}

BUSTER_WF_PRESERVE_COLD
static int32_t wf_lower_for_init_cold(WfEngine* eng, uint32_t init_s, uint32_t init_e, int32_t next_slot)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    eng->fn_next_slot = next_slot;
    if (wf_can_start_type(eng, kinds[init_s], datas[init_s]))
    {
        (void)wf_lower_local_decl_cold(eng, init_s);
    }
    else
    {
        (void)wf_lower_expr_short(eng, init_s, init_e, WF_REG_RAX, 0u);
    }
    return eng->fn_next_slot;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_finish_do_while_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t lbl_head, uint32_t lbl_cont, uint32_t lbl_end)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_cont));
    if (p < body_end && kinds[p] == WF_TOK_KW_WHILE)
    {
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            const uint8_t pd = pdepths[p];
            const uint32_t cs = p + 1u;
            p = wf_find_rparen_depth(tile->rparen_mask, pdepths, cs, body_end, pd);
            const uint32_t ce = p;
            if (p < body_end && kinds[p] == WF_TOK_RPAREN) p += 1u;
            if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
            if (cs < ce)
            {
                wf_emit_branch_if_false(eng, cs, ce, lbl_end);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_head));
            }
        }
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_end));
    return p;
}

// Returns packed ((uint64_t)ctrl_sp << 32) | p (zero stack pointer escape in wf_lower_function!).
BUSTER_WF_WARM
static uint64_t wf_close_single_stmt_ctrl_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    WfCtrlFrame* const ctrl = eng->ctrl;
    uint8_t top_ctrl_bd = ctrl_sp > 0u ? ctrl[ctrl_sp - 1u].target_bdepth : 0u;

    while (top_ctrl_bd == 255u)
    {
        const uint32_t idx = --ctrl_sp;
        const WfCtrlFrame fr = ctrl[idx];
        top_ctrl_bd = ctrl_sp > 0u ? ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        if (fr.kind != 4u && fr.undo_mark < eng->undo_count) wf_bind_pop_to(eng, fr.undo_mark);
        if (fr.kind == 1u && p < body_end && kinds[p] == WF_TOK_KW_ELSE)
        {
            const uint32_t lbl_after = eng->label_count++;
            uint32_t smc = eng->mop_count;
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_after));
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
            eng->mop_count = smc;
            p += 1u;
            if (p < body_end && kinds[p] == WF_TOK_LBRACE)
            {
                top_ctrl_bd = bdepths[p];
                wf_ctrl_push(&ctrl[ctrl_sp++], 2u, top_ctrl_bd, 0u, lbl_after, 0u, 0u, eng->undo_count);
                p += 1u;
            }
            else
            {
                top_ctrl_bd = 255u;
                wf_ctrl_push(&ctrl[ctrl_sp++], 2u, 255u, 0u, lbl_after, 0u, 0u, eng->undo_count);
            }
            break;
        }
        else if (fr.kind == 3u)
        {
            uint32_t smc = eng->mop_count;
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
            eng->mop_count = smc;
        }
        else if (fr.kind == 4u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eng->ctrl_cont_lbl[idx]));
            if (fr.step_start < fr.step_end) (void)wf_lower_expr_short(eng, fr.step_start, fr.step_end, WF_REG_RAX, 0u);
            if (fr.undo_mark < eng->undo_count) wf_bind_pop_to(eng, fr.undo_mark);
            uint32_t smc = eng->mop_count;
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
            eng->mop_count = smc;
        }
        else if (fr.kind == 6u)
        {
            p = wf_finish_do_while_cold(eng, p, body_end, fr.lbl_head, eng->ctrl_cont_lbl[idx], fr.lbl_end);
        }
        else if (fr.kind == 7u)
        {
            wf_emit_switch_dispatch_cold(eng);
        }
        else
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
        }
    }
    return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_ctrl_bd) << 32) | (uint64_t)p;
}

BUSTER_WF_PRESERVE_MOST
static void wf_finish_func_sym_cold(WfEngine* eng, uint32_t fn_id, uint32_t ret_type, bool is_static,
                                    uint32_t fn_start_lbl, uint32_t fn_end_lbl)
{
    const uint8_t bind = is_static ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
    uint32_t sym_idx = eng->ident_sym_idx[fn_id];
    if (sym_idx != 0u)
    {
        const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
        const bool is_local = (bind == STB_LOCAL);
        if (was_local != is_local)
        {
            if (is_local) eng->local_sym_count += 1u;
            else eng->local_sym_count -= 1u;
        }
        eng->syms[sym_idx].shndx = BUSTER_WF_SH_TEXT;
        eng->syms[sym_idx].bind = bind;
        eng->syms[sym_idx].type = STT_FUNC;
    }
    else
    {
        sym_idx = wf_add_sym_id(eng, fn_id, BUSTER_WF_SH_TEXT, 0u, 0u, bind, STT_FUNC);
        wf_set_ident_sym_idx(eng, fn_id, sym_idx);
    }
    eng->fn_fixups[eng->fn_fixup_count++] = (WfFnSymFixup){ .sym_idx = sym_idx, .start_lbl = fn_start_lbl, .end_lbl = fn_end_lbl };
    const WfBind prev_fb = eng->binds[fn_id];
    const uint64_t sig_hi = wf_bind_sym_kind(prev_fb) == WF_SYM_FUNC ? (prev_fb & UINT64_C(0xffffffff00000000)) : 0u;
    wf_set_bind(eng, fn_id, wf_bind_sym(WF_SYM_FUNC, ret_type) | sig_hi);
    eng->stats.total_funcs += 1u;
}

// Outlined `}` handler when encountering `else`, `for`-step, `do-while`, or `switch` (full -O3 in .text.wf_warm!).
BUSTER_WF_WARM
static uint64_t wf_close_brace_slow_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp, uint8_t closed_d)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint32_t* const datas = tile->data;
    WfCtrlFrame* const ctrl = eng->ctrl;
    uint8_t top_ctrl_bd = ctrl_sp > 0u ? ctrl[ctrl_sp - 1u].target_bdepth : 0u;

    while (top_ctrl_bd >= closed_d)
    {
        const uint32_t idx = --ctrl_sp;
        const WfCtrlFrame fr = ctrl[idx];
        top_ctrl_bd = ctrl_sp > 0u ? ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        if (fr.kind != 4u && fr.undo_mark < eng->undo_count) wf_bind_pop_to(eng, fr.undo_mark);
        if (fr.kind == 1u)
        {
            if (p < body_end && kinds[p] == WF_TOK_KW_ELSE)
            {
                const uint32_t lbl_after = eng->label_count++;
                uint32_t smc = eng->mop_count;
                wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_after));
                wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
                eng->mop_count = smc;
                p += 1u;
                if (p < body_end && kinds[p] == WF_TOK_LBRACE)
                {
                    top_ctrl_bd = bdepths[p];
                    wf_ctrl_push(&ctrl[ctrl_sp++], 2u, top_ctrl_bd, 0u, lbl_after, 0u, 0u, eng->undo_count);
                    p += 1u;
                }
                else
                {
                    top_ctrl_bd = 255u;
                    wf_ctrl_push(&ctrl[ctrl_sp++], 2u, 255u, 0u, lbl_after, 0u, 0u, eng->undo_count);
                }
                break;
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
        }
        else if (fr.kind == 2u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
        }
        else if (fr.kind == 3u)
        {
            uint32_t smc = eng->mop_count;
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
            eng->mop_count = smc;
        }
        else if (fr.kind == 4u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eng->ctrl_cont_lbl[idx]));
            if (fr.step_start < fr.step_end)
            {
                const uint32_t ss = fr.step_start;
                const uint32_t se = fr.step_end;
                if (se == ss + 3u && kinds[ss] == WF_TOK_IDENT && kinds[ss + 2u] == WF_TOK_INT &&
                    (kinds[ss + 1u] == WF_TOK_ADD_ASSIGN || kinds[ss + 1u] == WF_TOK_SUB_ASSIGN))
                {
                    const WfBind sb = eng->binds[datas[ss]];
                    const uint32_t op_i = kinds[ss + 1u] == WF_TOK_ADD_ASSIGN ? WF_MOP_ADD_RI : WF_MOP_SUB_RI;
                    const int32_t iv = (int32_t)datas[ss + 2u];
                    if (wf_val_type(sb) == 2u && wf_bind_is_local_stack(sb))
                    {
                        const int32_t sl = wf_val_disp(sb);
                        const int32_t delta = kinds[ss + 1u] == WF_TOK_ADD_ASSIGN ? iv : -iv;
                        if (delta >= -8 && delta <= 7)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_MI8, 2u, 0u, WF_REG_RBP, (uint32_t)delta & 15u, 0u, sl));
                        }
                        else
                        {
                            uint32_t smc = eng->mop_count;
                            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                            wf_mop_put(eng, smc++, wf_mop_pack(op_i, 2u, WF_REG_RAX, 0u, 0u, 0u, iv));
                            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                            eng->mop_count = smc;
                        }
                    }
                    else (void)wf_lower_expr_short(eng, ss, se, WF_REG_RAX, 0u);
                }
                else (void)wf_lower_expr_short(eng, ss, se, WF_REG_RAX, 0u);
            }
            if (fr.undo_mark < eng->undo_count) wf_bind_pop_to(eng, fr.undo_mark);
            uint32_t smc = eng->mop_count;
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
            eng->mop_count = smc;
        }
        else if (fr.kind == 6u)
        {
            p = wf_finish_do_while_cold(eng, p, body_end, fr.lbl_head, eng->ctrl_cont_lbl[idx], fr.lbl_end);
        }
        else if (fr.kind == 7u)
        {
            wf_emit_switch_dispatch_cold(eng);
        }
    }
    return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_ctrl_bd) << 32) | (uint64_t)p;
}

BUSTER_WF_PRESERVE_WARM
static uint32_t wf_lower_break_cont_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp, bool is_break)
{
    p += 1u;
    if (p < body_end && eng->tile->kind[p] == WF_TOK_SEMI) p += 1u;
    const WfCtrlFrame* const ctrl = eng->ctrl;
    for (int c = (int)ctrl_sp - 1; c >= 0; c -= 1)
    {
        const uint8_t ck = ctrl[c].kind;
        if (is_break ? (ck == 3u || ck == 4u || ck == 6u || ck == 7u) : (ck == 3u || ck == 4u || ck == 6u))
        {
            const uint32_t target = is_break ? ctrl[c].lbl_end : (ck == 3u ? ctrl[c].lbl_head : eng->ctrl_cont_lbl[c]);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)target));
            break;
        }
    }
    return p;
}

// Outlined rare statement dispatcher (FOR/DO/SWITCH/CASE/DEFAULT/GOTO/BREAK/CONTINUE/SEMI/LBRACE/general-decl/expr-stmt).
BUSTER_WF_WARM_OZ
static uint64_t wf_lower_stmt_other_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    WfCtrlFrame* const ctrl = eng->ctrl;
    const uint32_t body_end = eng->fn_body_end;
    const uint8_t k = kinds[p];

    // Fast skip for rare side-effect-free `((void)(local));` (literal `((void)(0));`, `((void)0);`, `(void)x;`, `(void)(x);` are handled inline):
    if (__builtin_expect(k == WF_TOK_LPAREN, 0))
    {
        if (p + 8u < body_end && kinds[p + 1u] == WF_TOK_LPAREN && kinds[p + 2u] == WF_TOK_KW_VOID &&
            kinds[p + 3u] == WF_TOK_RPAREN && kinds[p + 4u] == WF_TOK_LPAREN &&
            kinds[p + 5u] == WF_TOK_IDENT && kinds[p + 6u] == WF_TOK_RPAREN &&
            kinds[p + 7u] == WF_TOK_RPAREN && kinds[p + 8u] == WF_TOK_SEMI &&
            wf_bind_is_fast(eng->binds[datas[p + 5u]]))
        {
            p += 9u;
            const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
            if (__builtin_expect(top_bd == 255u, 0))
            {
                return wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
            }
            return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
        }
    }

    if (k == WF_TOK_KW_FOR)
    {
        int32_t next_slot = eng->fn_next_slot;
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            const uint8_t pd = pdepths[p];
            const uint8_t for_bd = bdepths[p];
            const uint32_t for_undo = eng->undo_count;
            p += 1u;
            const uint32_t init_s = p;
            p = wf_next_bit(tile->semi_mask, p, body_end);
            while (p < body_end && bdepths[p] != for_bd) p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
            const uint32_t init_e = p;
            if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
            if (init_s < init_e)
            {
                if (init_e == init_s + 4u && kinds[init_s] == WF_TOK_KW_INT &&
                    kinds[init_s + 1u] == WF_TOK_IDENT && kinds[init_s + 2u] == WF_TOK_ASSIGN &&
                    kinds[init_s + 3u] == WF_TOK_INT)
                {
                    next_slot -= 8;
                    wf_bind_push(eng, datas[init_s + 1u], wf_bind_local_stack(next_slot, wf_ty_scalar(2u, false)));
                    uint32_t smc = eng->mop_count;
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)datas[init_s + 3u]));
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, next_slot));
                    eng->mop_count = smc;
                }
                else
                {
                    next_slot = wf_lower_for_init_cold(eng, init_s, init_e, next_slot);
                }
                eng->fn_next_slot = next_slot;
            }
            const uint32_t cond_s = p;
            p = wf_next_bit(tile->semi_mask, p, body_end);
            while (p < body_end && bdepths[p] != for_bd) p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
            const uint32_t cond_e = p;
            if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
            const uint32_t step_s = p;
            if (step_s + 3u < body_end && kinds[step_s + 3u] == WF_TOK_RPAREN && pdepths[step_s + 3u] < pd) p = step_s + 3u;
            else while (p < body_end && pdepths[p] >= pd) p += 1u;
            const uint32_t step_e = p;
            if (p < body_end && kinds[p] == WF_TOK_RPAREN) p += 1u;

            const uint32_t lbl_head = eng->label_count++;
            const uint32_t lbl_cont = eng->label_count++;
            const uint32_t lbl_end = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_head));
            if (cond_s < cond_e) wf_emit_branch_if_false(eng, cond_s, cond_e, lbl_end);
            uint8_t top_bd = 255u;
            if (__builtin_expect(ctrl_sp >= BUSTER_WF_MAX_CONTROL, 0))
            {
                wf_fail_cold(eng, "control stack capacity exceeded");
                return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
            eng->ctrl_cont_lbl[ctrl_sp] = lbl_cont;
            if (p < body_end && kinds[p] == WF_TOK_LBRACE)
            {
                top_bd = bdepths[p];
                wf_ctrl_push(&ctrl[ctrl_sp++], 4u, top_bd, lbl_head, lbl_end, step_s, step_e, for_undo);
                p += 1u;
            }
            else
            {
                wf_ctrl_push(&ctrl[ctrl_sp++], 4u, 255u, lbl_head, lbl_end, step_s, step_e, for_undo);
            }
            return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
        }
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_DO)
    {
        p += 1u;
        const uint32_t lbl_head = eng->label_count++;
        const uint32_t lbl_cont = eng->label_count++;
        const uint32_t lbl_end = eng->label_count++;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_head));
        uint8_t top_bd = 255u;
        if (__builtin_expect(ctrl_sp >= BUSTER_WF_MAX_CONTROL, 0))
        {
            wf_fail_cold(eng, "control stack capacity exceeded");
            return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
        }
        eng->ctrl_cont_lbl[ctrl_sp] = lbl_cont;
        if (p < body_end && kinds[p] == WF_TOK_LBRACE)
        {
            top_bd = bdepths[p];
            wf_ctrl_push(&ctrl[ctrl_sp++], 6u, top_bd, lbl_head, lbl_end, 0u, 0u, eng->undo_count);
            p += 1u;
        }
        else
        {
            wf_ctrl_push(&ctrl[ctrl_sp++], 6u, 255u, lbl_head, lbl_end, 0u, 0u, eng->undo_count);
        }
        return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_SWITCH)
    {
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            const uint8_t pd = pdepths[p];
            const uint32_t cs = p + 1u;
            p = wf_find_rparen_depth(tile->rparen_mask, pdepths, cs, body_end, pd);
            const uint32_t ce = p;
            if (p < body_end && kinds[p] == WF_TOK_RPAREN) p += 1u;
            const WfVal sv = wf_lower_expr_slice(eng, cs, ce, WF_REG_RAX);
            wf_emit_load_lval(eng, sv, WF_REG_RAX);
            eng->fn_next_slot -= 8;
            const int32_t sw_slot = eng->fn_next_slot;
            const uint32_t cty = wf_val_type(sv);
            const uint32_t rsz = wf_ty_size_log2(cty) < 2u ? 2u : wf_ty_size_log2(cty);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, rsz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sw_slot));
            const uint32_t dispatch_lbl = eng->label_count++;
            const uint32_t end_lbl = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)dispatch_lbl));
            if (eng->switch_depth < 16u)
            {
                eng->fn_pad0 = 1u;
                eng->switch_stack[eng->switch_depth++] = (WfSwitchFrame){
                    .case_start = eng->switch_case_count,
                    .dispatch_lbl = dispatch_lbl,
                    .default_lbl = UINT32_MAX,
                    .end_lbl = end_lbl,
                    .sw_slot = sw_slot,
                    .cond_ty = cty,
                };
            }
            else
            {
                wf_fail_cold(eng, "switch nesting depth exceeded");
            }
            uint8_t top_bd = 255u;
            if (__builtin_expect(ctrl_sp >= BUSTER_WF_MAX_CONTROL, 0))
            {
                wf_fail_cold(eng, "control stack capacity exceeded");
                return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
            if (p < body_end && kinds[p] == WF_TOK_LBRACE)
            {
                top_bd = bdepths[p];
                wf_ctrl_push(&ctrl[ctrl_sp++], 7u, top_bd, dispatch_lbl, end_lbl, 0u, 0u, eng->undo_count);
                p += 1u;
            }
            else
            {
                wf_ctrl_push(&ctrl[ctrl_sp++], 7u, 255u, dispatch_lbl, end_lbl, 0u, 0u, eng->undo_count);
            }
            return ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
        }
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT)
    {
        const uint32_t lbl = eng->label_count++;
        if (k == WF_TOK_KW_CASE)
        {
            p += 1u;
            const int64_t val = wf_eval_const_expr_cold(eng, p, body_end, &p);
            if (p < body_end && kinds[p] == WF_TOK_COLON) p += 1u;
            if (eng->switch_case_count < 2048u)
            {
                eng->switch_cases[eng->switch_case_count++] = (WfSwitchCase){ .val = val, .label_id = lbl };
            }
            else
            {
                wf_fail_cold(eng, "switch case table capacity exceeded");
            }
        }
        else
        {
            p += 1u;
            if (p < body_end && kinds[p] == WF_TOK_COLON) p += 1u;
            if (eng->switch_depth > 0u) eng->switch_stack[eng->switch_depth - 1u].default_lbl = lbl;
        }
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl));
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_STATIC_ASSERT)
    {
        p = wf_next_bit(tile->semi_mask, p, body_end);
        if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_PRAGMA_PACK)
    {
        wf_apply_pragma_pack(eng, datas[p]);
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
    }
    if (k == WF_TOK_KW_EXTENSION)
    {
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
    }
    if (k == WF_TOK_KW_ATTRIBUTE)
    {
        wf_skip_attr_cold(eng, &p, body_end, NULL);
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_ASM)
    {
        p = wf_lower_inline_asm_cold(eng, p, body_end);
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        if (__builtin_expect(top_bd == 255u, 0))
        {
            return wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
        }
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
    }
    if (k == WF_TOK_KW_GOTO)
    {
        const uint8_t stmt_bd = bdepths[p];
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_STAR)
        {
            const uint32_t es = p + 1u;
            uint32_t semi = wf_next_bit(tile->semi_mask, es, body_end);
            while (semi < body_end && bdepths[semi] != stmt_bd) semi = wf_next_bit(tile->semi_mask, semi + 1u, body_end);
            if (semi > es)
            {
                const WfVal tv = wf_lower_expr_short(eng, es, semi, WF_REG_RAX, 0u);
                wf_emit_load_lval(eng, tv, WF_REG_RAX);
                static const uint8_t jmp_rax[2] = { 0xFFu, 0xE0u };
                wf_emit_raw_cold(eng, jmp_rax, 2u);
            }
            p = semi;
        }
        else if (p < body_end && kinds[p] == WF_TOK_IDENT)
        {
            const uint32_t lbl = wf_get_goto_label_cold(eng, datas[p++]);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl));
        }
        if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
    }
    else if (k == WF_TOK_SEMI)
    {
        p += 1u;
    }
    else if (k == WF_TOK_LBRACE)
    {
        if (ctrl_sp < BUSTER_WF_MAX_CONTROL)
        {
            wf_ctrl_push(&ctrl[ctrl_sp++], 5u, bdepths[p], 0u, 0u, 0u, 0u, eng->undo_count);
        }
        else
        {
            wf_fail_cold(eng, "control stack capacity exceeded");
        }
        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
    }
    else if (k == WF_TOK_KW_BREAK || k == WF_TOK_KW_CONTINUE)
    {
        p = wf_lower_break_cont_cold(eng, p, body_end, ctrl_sp, k == WF_TOK_KW_BREAK);
    }
    else if (wf_can_start_type(eng, k, datas[p]))
    {
        p = wf_lower_local_decl_fast(eng, p);
    }
    else
    {
        const uint32_t es = p;
        const uint8_t stmt_bd = bdepths[es];
        p = wf_next_bit(tile->semi_mask, p, body_end);
        while (p < body_end && bdepths[p] != stmt_bd) p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
        if (p > es) (void)wf_lower_expr_short(eng, es, p, WF_REG_RAX, 0u);
        if (p < body_end && kinds[p] == WF_TOK_SEMI) p += 1u;
    }

    const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
    if (__builtin_expect(top_bd == 255u, 0))
    {
        return wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
    }
    return ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
}

// OpCache-compact, zero-canary, single-pass-param function lowerer with direct `p->field = rhs` fast path!
#define BUSTER_WF_MLO(op, sz, dst, src, aux, fl) \
    (((uint32_t)(op) & 0x3fu) | (((uint32_t)(sz) & 3u) << 6) | (((uint32_t)(dst) & 0xfu) << 8) | \
     (((uint32_t)(src) & 0xfu) << 12) | (((uint32_t)(aux) & 0xfu) << 16) | (((uint32_t)(fl) & 0xfu) << 20))
#define BUSTER_WF_M_LBL BUSTER_WF_MLO(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL)
#define BUSTER_WF_M_PUSH(r) BUSTER_WF_MLO(WF_MOP_PUSH_R, 3u, (r), 0u, 0u, 0u)
#define BUSTER_WF_M_LD(r) BUSTER_WF_MLO(WF_MOP_LOAD_DISP, 3u, (r), WF_REG_RBP, 0u, 0u)
#define BUSTER_WF_M_FP BUSTER_WF_MLO(WF_MOP_MOV_RR, 3u, WF_REG_RBP, WF_REG_RSP, 0u, 0u)
#define BUSTER_WF_M_SUB BUSTER_WF_MLO(WF_MOP_SUB_RI, 3u, WF_REG_RSP, 0u, 0u, 0u)
#define BUSTER_WF_M_RET BUSTER_WF_MLO(WF_MOP_LEAVE_RET, 0u, 0u, 0u, 0u, 0u)
#define BUSTER_WF_M_LD64(r, disp) ((uint64_t)BUSTER_WF_M_LD(r) | ((uint64_t)(uint32_t)(int32_t)(disp) << 32))

static const uint64_t wf_prolog_mops[6][10] __attribute__((aligned(64))) = {
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_SUB },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_PUSH(WF_REG_RBX), BUSTER_WF_M_SUB },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_PUSH(WF_REG_RBX), BUSTER_WF_M_PUSH(WF_REG_R13), BUSTER_WF_M_SUB },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_PUSH(WF_REG_RBX), BUSTER_WF_M_PUSH(WF_REG_R13), BUSTER_WF_M_PUSH(WF_REG_R14), BUSTER_WF_M_SUB },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_PUSH(WF_REG_RBX), BUSTER_WF_M_PUSH(WF_REG_R13), BUSTER_WF_M_PUSH(WF_REG_R14), BUSTER_WF_M_PUSH(WF_REG_R15), BUSTER_WF_M_SUB },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_PUSH(WF_REG_RBP), BUSTER_WF_M_FP, BUSTER_WF_M_PUSH(WF_REG_RBX), BUSTER_WF_M_PUSH(WF_REG_R13), BUSTER_WF_M_PUSH(WF_REG_R14), BUSTER_WF_M_PUSH(WF_REG_R15), BUSTER_WF_M_PUSH(WF_REG_R12), BUSTER_WF_M_SUB },
};

static const uint64_t wf_epilog_mops[6][8] __attribute__((aligned(64))) = {
    { BUSTER_WF_M_LBL, BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_LD64(WF_REG_RBX, -8), BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_LD64(WF_REG_RBX, -8), BUSTER_WF_M_LD64(WF_REG_R13, -16), BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_LD64(WF_REG_RBX, -8), BUSTER_WF_M_LD64(WF_REG_R13, -16), BUSTER_WF_M_LD64(WF_REG_R14, -24), BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_LD64(WF_REG_RBX, -8), BUSTER_WF_M_LD64(WF_REG_R13, -16), BUSTER_WF_M_LD64(WF_REG_R14, -24), BUSTER_WF_M_LD64(WF_REG_R15, -32), BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
    { BUSTER_WF_M_LBL, BUSTER_WF_M_LD64(WF_REG_RBX, -8), BUSTER_WF_M_LD64(WF_REG_R13, -16), BUSTER_WF_M_LD64(WF_REG_R14, -24), BUSTER_WF_M_LD64(WF_REG_R15, -32), BUSTER_WF_M_LD64(WF_REG_R12, -40), BUSTER_WF_M_RET, BUSTER_WF_M_LBL },
};
#undef BUSTER_WF_M_LD64
#undef BUSTER_WF_M_RET
#undef BUSTER_WF_M_SUB
#undef BUSTER_WF_M_FP
#undef BUSTER_WF_M_LD
#undef BUSTER_WF_M_PUSH
#undef BUSTER_WF_M_LBL
#undef BUSTER_WF_MLO

BUSTER_WF_PRESERVE_COLD
static void wf_emit_return_special_cold(WfEngine* eng, WfVal rv, uint32_t fty)
{
    if (wf_ty_is_ldouble(fty))
    {
        if (!wf_ty_is_ldouble(wf_val_type(rv))) rv = wf_emit_ldouble_cast_cold(eng, rv, fty, WF_REG_RAX);
        const uint8_t sbase = wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv);
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(rv)); // fldt -> st(0)
        return;
    }
    if (wf_ty_is_i128(fty))
    {
        if (!wf_ty_is_i128(wf_val_type(rv))) rv = wf_emit_i128_cast_cold(eng, rv, fty, WF_REG_RAX);
        const uint8_t sbase = wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv);
        const int32_t sdisp = wf_val_disp(rv);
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
        return;
    }
    const bool ret_is_st = (fty & BUSTER_WF_TY_STRUCT) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) == 0u;
    if (ret_is_st)
    {
        const uint32_t sz = wf_type_byte_size(eng, fty);
        const uint8_t sbase = wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv);
        const int32_t sdisp = wf_val_disp(rv);
        if (wf_ty_is_x87_struct(eng, fty))
        {
            wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp); // fldt -> st(0)
        }
        else if (sz > 16u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
            wf_emit_rep_movsb_cold(eng, WF_REG_R11, 0, sbase, sdisp, sz);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
        }
        else
        {
            if (sz > 8u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
            }
            if (sz > 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
            }
        }
        return;
    }
    if (wf_ty_is_float(fty))
    {
        const WfVal cv = wf_emit_cast_cold(eng, rv, fty, WF_REG_RAX);
        wf_emit_load_lval(eng, cv, WF_REG_RAX);
        wf_emit_xmm_mov_gp_cold(eng, true, wf_ty_is_f64(fty), 0u, WF_REG_RAX);
        return;
    }
    const WfVal cv = wf_emit_cast_cold(eng, rv, fty, WF_REG_RAX);
    wf_emit_load_lval(eng, cv, WF_REG_RAX);
}

// Zero-spill statement loop: all 6 live values (eng, tile, body_end, ctrl_st, p, eval_reg/store_v) fit in the 6 callee-saved GPRs!
BUSTER_WF_PRESERVE_COLD
static bool wf_stmt_has_top_comma_cold(const WfTile* tile, uint32_t cm, uint32_t end, uint8_t pd, uint8_t bd)
{
    while (cm < end)
    {
        if (tile->paren_depth[cm] == pd && tile->brace_depth[cm] == bd) return true;
        cm = wf_next_bit_inbounds(tile->comma_mask, cm + 1u, end);
    }
    return false;
}

static inline __attribute__((always_inline)) bool wf_stmt_has_top_comma(
    const WfTile* tile, uint32_t start, uint32_t end, uint8_t pd, uint8_t bd)
{
    const uint64_t* const cmask = pd == 0u ? tile->comma_p0_mask : tile->comma_mask;
    // An unaligned load covers at least 57 tokens from the start. Only
    // search the next word if this slice can actually extend into it.
    uint64_t bits;
    memcpy(&bits, ((const uint8_t*)cmask) + (start >> 3), 8u);
    bits >>= (start & 7u);
    uint32_t cm = start + (uint32_t)_tzcnt_u64(bits);
    if (__builtin_expect(bits == 0u && end - start > 57u, 0))
    {
        cm = wf_next_bit_slow(cmask, start >> 6, end);
    }
    if (__builtin_expect(cm >= end, 1)) return false;
    return wf_stmt_has_top_comma_cold(tile, cm, end, pd, bd);
}

static inline __attribute__((always_inline)) void wf_lower_function_body_impl(
    WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end, bool check_flush, bool trace_on)
{
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    uint32_t ctrl_st = 0u; // (ctrl_sp << 8) | top_ctrl_bd -> packs both into 1 callee-saved GPR!

    while (p < body_end)
    {
        if (check_flush && __builtin_expect(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 256u), 0))
        {
            wf_flush_mops_cold(eng);
        }

        const uint8_t k = kinds[p];

        // #1 hottest statement starter: `ident = expr;`, `ident += imm;`, `p->field = expr;`, `call(...);`
        uint32_t eval_s = 0u, eval_e = 0u;
        WfVal store_v = wf_val_pack(WF_REG_RBP, 0u, 2u, 0);
        uint8_t eval_reg = WF_REG_RAX;
        if (__builtin_expect(k == WF_TOK_IDENT, 1))
        {
            if (__builtin_expect(kinds[p + 1u] == WF_TOK_COLON, 0))
            {
                wf_emit_goto_label_cold(eng, datas[p]);
                p += 2u;
                continue;
            }
            const WfBind lb = eng->binds[datas[p]];
            if (__builtin_expect(wf_bind_sym_kind(lb) != WF_SYM_TYPEDEF, 1))
            {
                const uint32_t es = p;
                const uint8_t stmt_bd = bdepths[es];
                uint32_t semi = wf_next_bit_inbounds(tile->semi_mask, es, body_end);
                if (__builtin_expect(semi < body_end && bdepths[semi] != stmt_bd, 0))
                {
                    while (semi < body_end && bdepths[semi] != stmt_bd)
                    {
                        semi = wf_next_bit(tile->semi_mask, semi + 1u, body_end);
                    }
                }
                p = semi < body_end ? semi + 1u : body_end;
                const uint32_t lty = wf_val_type(lb);
                const bool lty_ptr = (lty & BUSTER_WF_TY_PTR_MASK) != 0u && (lty & BUSTER_WF_TY_ARRAY) == 0u;
                const bool lty_plain = (lty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                               BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128 | BUSTER_WF_TY_PUNSIGNED)) == 0u || lty_ptr;
                if (semi > es + 2u && kinds[es + 1u] == WF_TOK_ASSIGN && lty_plain &&
                    !wf_stmt_has_top_comma(tile, es + 2u, semi, pdepths[es], stmt_bd))
                {
                    if (wf_bind_is_local_reg(lb) && (lty_ptr || (lty & 3u) >= 2u))
                    {
                        eval_s = es + 2u;
                        eval_e = semi;
                        eval_reg = wf_val_reg(lb);
                        store_v = lb;
                        goto wf_eval_reg;
                    }
                    if (wf_bind_is_local_stack(lb))
                    {
                        eval_s = es + 2u;
                        eval_e = semi;
                        store_v = lb;
                        goto wf_eval_store;
                    }
                    (void)wf_lower_expr_short(eng, es, semi, WF_REG_RAX, 0u);
                }
                else if (semi == es + 3u && kinds[es + 2u] == WF_TOK_INT && ((lty & ~4u) == 2u) &&
                         (kinds[es + 1u] == WF_TOK_ADD_ASSIGN || kinds[es + 1u] == WF_TOK_SUB_ASSIGN))
                {
                    const uint32_t op_i = kinds[es + 1u] == WF_TOK_ADD_ASSIGN ? WF_MOP_ADD_RI : WF_MOP_SUB_RI;
                    const int32_t iv = (int32_t)datas[es + 2u];
                    if (trace_on) wf_trace_ev(eng, WF_REV_ASSIGN, kinds[es + 1u], lty, lb, wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), iv), 0u, es + 1u, 0u);
                    if (wf_bind_is_local_reg(lb))
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(op_i, 2u, wf_val_reg(lb), 0u, 0u, 0u, iv));
                    }
                    else if (wf_bind_is_local_stack(lb))
                    {
                        const int32_t sl = wf_val_disp(lb);
                        const int32_t delta = kinds[es + 1u] == WF_TOK_ADD_ASSIGN ? iv : -iv;
                        if (delta >= -8 && delta <= 7)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_MI8, 2u, 0u, WF_REG_RBP, (uint32_t)delta & 15u, 0u, sl));
                        }
                        else
                        {
                            uint32_t smc = eng->mop_count;
                            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                            wf_mop_put(eng, smc++, wf_mop_pack(op_i, 2u, WF_REG_RAX, 0u, 0u, 0u, iv));
                            wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                            eng->mop_count = smc;
                        }
                    }
                    else
                    {
                        (void)wf_lower_expr_short(eng, es, semi, WF_REG_RAX, 0u);
                    }
                }
                else if (semi > es + 4u && kinds[es + 1u] == WF_TOK_ARROW && kinds[es + 2u] == WF_TOK_IDENT &&
                         kinds[es + 3u] == WF_TOK_ASSIGN && wf_bind_is_local_reg(lb) && lty_ptr &&
                         !wf_stmt_has_top_comma(tile, es + 4u, semi, pdepths[es], stmt_bd))
                {
                    const WfVal mf = wf_member_lookup(eng, wf_val_struct_id(lb), datas[es + 2u]);
                    const uint32_t mty = wf_val_type(mf);
                    const bool m_plain = (mty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY |
                                                 BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128 | BUSTER_WF_TY_PUNSIGNED)) == 0u ||
                                         ((mty & BUSTER_WF_TY_PTR_MASK) != 0u && (mty & BUSTER_WF_TY_ARRAY) == 0u);
                    if (__builtin_expect(m_plain, 1))
                    {
                        if (trace_on) wf_trace_ev(eng, WF_REV_MEMBER, WF_TOK_ARROW, mty, lb, mf, 0u, es + 1u, (uint32_t)wf_val_disp(mf));
                        eval_s = es + 4u;
                        eval_e = semi;
                        store_v = mf | (uint64_t)wf_val_reg(lb);
                        goto wf_eval_store;
                    }
                    (void)wf_lower_expr_noleaf(eng, es, semi, WF_REG_RAX);
                }
                else if (semi >= es + 3u && kinds[es + 1u] == WF_TOK_LPAREN && kinds[semi - 1u] == WF_TOK_RPAREN)
                {
                    (void)wf_emit_call_expr(eng, es, semi, WF_REG_RAX, 0u);
                }
                else
                {
                    (void)wf_lower_expr_noleaf(eng, es, semi, WF_REG_RAX);
                }
            }
            else
            {
                p = wf_lower_local_decl_fast(eng, p);
            }
        }
        // #2 hottest: closing brace `}` (inline fast close for if/else/while/{}; outlined else, for-step, do-while, switch!)
        else if (k == WF_TOK_RBRACE)
        {
            const uint8_t closed_d = (uint8_t)(bdepths[p] + 1u);
            p += 1u;
            while ((uint8_t)ctrl_st >= closed_d)
            {
                uint32_t csp = ctrl_st >> 8;
                const WfCtrlFrame* const top = &eng->ctrl[csp - 1u];
                if (__builtin_expect(top->kind == 4u || top->kind >= 6u || (top->kind == 1u && p < body_end && kinds[p] == WF_TOK_KW_ELSE), 0))
                {
                    const uint64_t cr = wf_close_brace_slow_cold(eng, p, body_end, csp, closed_d);
                    p = (uint32_t)cr;
                    ctrl_st = (uint32_t)(cr >> 32);
                    break;
                }
                const WfCtrlFrame fr = eng->ctrl[--csp];
                const uint32_t nbd = csp > 0u ? (uint32_t)eng->ctrl[csp - 1u].target_bdepth : 0u;
                ctrl_st = (csp << 8) | nbd;
                if (fr.undo_mark < eng->undo_count) wf_bind_pop_to(eng, fr.undo_mark);
                uint32_t smc = eng->mop_count;
                if (fr.kind == 3u)
                {
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
                }
                if (fr.kind != 5u)
                {
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
                }
                eng->mop_count = smc;
            }
            continue;
        }
        // #3 hottest: `if` / `while`
        else if (k == WF_TOK_KW_IF || k == WF_TOK_KW_WHILE)
        {
            const bool is_while = (k == WF_TOK_KW_WHILE);
            p += 1u;
            if (p < body_end && kinds[p] == WF_TOK_LPAREN)
            {
                const uint8_t pd = pdepths[p];
                const uint32_t cs = p + 1u;
                p = wf_find_rparen_p0(tile, cs, body_end, pd);
                const uint32_t ce = p;
                p += (uint32_t)(kinds[p] == WF_TOK_RPAREN);
                const uint32_t w_u = (uint32_t)is_while;
                const uint32_t lbl0 = eng->label_count;
                const uint32_t mc0 = eng->mop_count;
                wf_store_mop32(eng, mc0, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl0);
                eng->mop_count = mc0 + w_u;
                const uint32_t lbl_end = lbl0 + w_u;
                eng->label_count = lbl_end + 1u;
                const uint8_t ckind = (uint8_t)(1u + (w_u << 1));
                uint32_t csp = ctrl_st >> 8;
                const uint8_t bd_p = bdepths[p];
                const uint8_t is_lb = (uint8_t)(kinds[p] == WF_TOK_LBRACE);
                const uint8_t nbd = is_lb ? bd_p : 255u;
                p += is_lb;
                const uint64_t fr_w[2] = {
                    UINT64_C(0),
                    (uint64_t)(uint16_t)lbl0 | ((uint64_t)(uint16_t)lbl_end << 16) |
                        ((uint64_t)(uint16_t)eng->undo_count << 32) | ((uint64_t)ckind << 48) | ((uint64_t)nbd << 56),
                };
                if (__builtin_expect(csp < BUSTER_WF_MAX_CONTROL, 1))
                {
                    memcpy(&eng->ctrl[csp++], fr_w, sizeof(fr_w));
                    ctrl_st = (csp << 8) | (uint32_t)nbd;
                }
                else
                {
                    wf_fail_cold(eng, "control stack capacity exceeded");
                }
                wf_emit_branch_if_false(eng, cs, ce, lbl_end);
            }
            continue;
        }
        // #4 hottest: `return`
        else if (k == WF_TOK_KW_RETURN)
        {
            const uint8_t ret_bd = bdepths[p];
            p += 1u;
            const uint32_t es = p;
            uint32_t semi = wf_next_bit(tile->semi_mask, p, body_end);
            if (__builtin_expect(semi < body_end && bdepths[semi] != ret_bd, 0))
            {
                while (semi < body_end && bdepths[semi] != ret_bd)
                {
                    semi = wf_next_bit(tile->semi_mask, semi + 1u, body_end);
                }
            }
            p = semi < body_end ? semi + 1u : body_end;
            if (semi > es)
            {
                const WfVal rv = wf_lower_expr_slice(eng, es, semi, WF_REG_RAX);
                const uint32_t fty = eng->fn_ret_type;
                const uint32_t rty = wf_val_type(rv);
                if (__builtin_expect(wf_ty_is_float(fty) || wf_ty_is_bool(fty) || wf_ty_is_float(rty) ||
                                     wf_ty_is_i128(fty) || wf_ty_is_i128(rty) || wf_ty_is_ldouble(fty) || wf_ty_is_ldouble(rty) ||
                                     ((fty & BUSTER_WF_TY_STRUCT) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) == 0u), 0))
                {
                    wf_emit_return_special_cold(eng, rv, fty);
                }
                else
                {
                    wf_emit_load_lval(eng, rv, WF_REG_RAX);
                    if (__builtin_expect(wf_ty_size_log2(fty) == 3u && wf_ty_size_log2(rty) < 3u, 0))
                    {
                        if ((rty & BUSTER_WF_TY_UNSIGNED) != 0u) wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                        else wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
                    }
                }
            }
            if (p < body_end || eng->fn_is_main)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)eng->fn_epilogue_label));
            }
        }
        // #5: `int x = expr;` -> routes directly to wf_eval_reg or wf_eval_store!
        else if (k == WF_TOK_KW_INT && p + 3u < body_end && kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_ASSIGN)
        {
            const uint8_t decl_bd = bdepths[p];
            const uint8_t decl_pd = pdepths[p];
            const uint32_t vid = datas[p + 1u];
            eval_s = p + 3u;
            eval_e = wf_next_bit_inbounds(tile->semi_mask, eval_s, body_end);
            if (__builtin_expect(eval_e < body_end && bdepths[eval_e] != decl_bd, 0))
            {
                while (eval_e < body_end && bdepths[eval_e] != decl_bd)
                {
                    eval_e = wf_next_bit(tile->semi_mask, eval_e + 1u, body_end);
                }
            }
            const uint64_t* const dcmask = decl_pd == 0u ? tile->comma_p0_mask : tile->comma_mask;
            uint32_t cm = wf_next_bit_inbounds(dcmask, eval_s, eval_e);
            if (__builtin_expect(cm < eval_e || kinds[eval_s] == WF_TOK_LBRACE, 0))
            {
                while (cm < eval_e && (pdepths[cm] != decl_pd || bdepths[cm] != decl_bd))
                {
                    cm = wf_next_bit_inbounds(dcmask, cm + 1u, eval_e);
                }
                if (cm < eval_e || kinds[eval_s] == WF_TOK_LBRACE)
                {
                    p = wf_lower_local_decl_cold(eng, p);
                    goto wf_stmt_after;
                }
            }
            p = eval_e < body_end ? eval_e + 1u : body_end;
            const uint32_t dty = wf_ty_scalar(2u, false);
            if (decl_bd == 1u && eng->fn_next_callee < eng->fn_used_callee &&
                !wf_is_addr_taken_fast(eng, vid))
            {
                eval_reg = wf_callee_regs[eng->fn_next_callee++];
                store_v = wf_bind_local_reg(eval_reg, dty);
                wf_bind_push(eng, vid, store_v);
            wf_eval_reg:
                if (eval_e == eval_s + 1u && kinds[eval_s] == WF_TOK_INT)
                {
                    if (trace_on) wf_trace_ev(eng, WF_REV_ASSIGN, WF_TOK_ASSIGN, wf_val_type(store_v), store_v,
                                              wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)datas[eval_s]), 0u, eval_s - 1u, 0u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, eval_reg, 0u, 0u, 0u, (int32_t)datas[eval_s]));
                }
                else
                {
                    WfVal rv = (eval_e == eval_s + 1u)
                                   ? wf_leaf_val(eng, eval_s, eval_reg)
                                   : wf_lower_expr_noleaf(eng, eval_s, eval_e, eval_reg);
                    if (trace_on) wf_trace_ev(eng, WF_REV_ASSIGN, WF_TOK_ASSIGN, wf_val_type(store_v), store_v, rv, 0u, eval_s - 1u, 0u);
                    const uint32_t rty = wf_val_type(rv);
                    const uint32_t ety = wf_val_type(store_v);
                    if (__builtin_expect(wf_ty_is_float(rty) || wf_ty_is_i128(rty) || wf_ty_is_ldouble(rty) ||
                                         (wf_ty_size_log2(ety) == 3u && wf_ty_size_log2(rty) < 3u), 0))
                    {
                        rv = wf_emit_cast_cold(eng, rv, ety, eval_reg);
                    }
                    wf_emit_load_lval(eng, rv, eval_reg);
                }
            }
            else
            {
                const int32_t ns = eng->fn_next_slot - 8;
                eng->fn_next_slot = ns;
                store_v = wf_bind_local_stack(ns, dty);
                wf_bind_push(eng, vid, store_v);
            wf_eval_store:;
                uint8_t src_reg = WF_REG_RAX;
                const uint32_t sty = wf_val_type(store_v);
                if (eval_e == eval_s + 1u && kinds[eval_s] == WF_TOK_INT)
                {
                    if (trace_on) wf_trace_ev(eng, WF_REV_ASSIGN, WF_TOK_ASSIGN, sty, store_v,
                                              wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)datas[eval_s]), 0u, eval_s - 1u, 0u);
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)datas[eval_s]));
                }
                else
                {
                    WfVal rv = (eval_e == eval_s + 1u)
                                   ? wf_leaf_val(eng, eval_s, WF_REG_RAX)
                                   : wf_lower_expr_noleaf_store(eng, eval_s, eval_e);
                    if (trace_on) wf_trace_ev(eng, WF_REV_ASSIGN, WF_TOK_ASSIGN, sty, store_v, rv, 0u, eval_s - 1u, 0u);
                    const uint32_t rty = wf_val_type(rv);
                    if (__builtin_expect(wf_ty_is_float(rty) || wf_ty_is_i128(rty) || wf_ty_is_ldouble(rty) ||
                                         (wf_ty_size_log2(sty) == 3u && wf_ty_size_log2(rty) < 3u), 0))
                    {
                        rv = wf_emit_cast_cold(eng, rv, sty, WF_REG_RAX);
                    }
                    if ((rv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u) src_reg = wf_val_reg(rv);
                    else wf_emit_load_lval(eng, rv, WF_REG_RAX);
                }
                // Branch-free 4-entry packed store (op | (sz<<6)) LUT indexed by size_log2 (all ptrs have low 2 bits == 3):
                //   0=DISP8(0xA5), 1=DISP16(0xA6), 2=DISP32(0xA4), 3=DISP64(0xE4).
                const uint32_t st_op_sz = (UINT32_C(0xE4A4A6A5) >> ((sty & 3u) << 3)) & 0xffu;
                wf_emit_mop_fast(eng,
                    (uint64_t)(st_op_sz | ((uint32_t)src_reg << 8) | ((uint32_t)wf_val_reg(store_v) << 12)) |
                    ((uint64_t)(uint32_t)wf_val_disp(store_v) << 32));
            }
        }
        else if (k == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else if (k == WF_TOK_LPAREN)
        {
            // Load tokens [p+1..p+8] (always within tile->kind's 64-byte tail pad) so 9-token `((void)(0));` is one 64-bit compare:
            uint64_t sig8 = 0u;
            memcpy(&sig8, kinds + p + 1u, 8u);
            const uint64_t pat_vv0_9 = (uint64_t)WF_TOK_LPAREN | ((uint64_t)WF_TOK_KW_VOID << 8) |
                                       ((uint64_t)WF_TOK_RPAREN << 16) | ((uint64_t)WF_TOK_LPAREN << 24) |
                                       ((uint64_t)WF_TOK_INT << 32) | ((uint64_t)WF_TOK_RPAREN << 40) |
                                       ((uint64_t)WF_TOK_RPAREN << 48) | ((uint64_t)WF_TOK_SEMI << 56);
            const uint64_t pat_vv0 = (uint64_t)WF_TOK_LPAREN | ((uint64_t)WF_TOK_KW_VOID << 8) |
                                     ((uint64_t)WF_TOK_RPAREN << 16) | ((uint64_t)WF_TOK_INT << 24) |
                                     ((uint64_t)WF_TOK_RPAREN << 32) | ((uint64_t)WF_TOK_SEMI << 40);
            const uint32_t pat_v5 = (uint32_t)WF_TOK_KW_VOID | ((uint32_t)WF_TOK_RPAREN << 8) | ((uint32_t)WF_TOK_SEMI << 24);
            const uint64_t pat_vp7 = (uint64_t)WF_TOK_KW_VOID | ((uint64_t)WF_TOK_RPAREN << 8) |
                                     ((uint64_t)WF_TOK_LPAREN << 16) | ((uint64_t)WF_TOK_RPAREN << 32) |
                                     ((uint64_t)WF_TOK_SEMI << 40);
            if (__builtin_expect(sig8 == pat_vv0_9 && p + 8u < body_end, 1))
            {
                p += 9u;
            }
            else if (p + 6u < body_end && (sig8 & UINT64_C(0x0000ffffffffffff)) == pat_vv0)
            {
                p += 7u;
            }
            else if (p + 4u < body_end && ((uint32_t)sig8 & UINT32_C(0xff00ffff)) == pat_v5 &&
                     ((uint8_t)(sig8 >> 16) == WF_TOK_INT ||
                      ((uint8_t)(sig8 >> 16) == WF_TOK_IDENT && wf_bind_is_fast(eng->binds[datas[p + 3u]]))))
            {
                p += 5u;
            }
            else if (p + 6u < body_end && (sig8 & UINT64_C(0x0000ffff00ffffff)) == pat_vp7 &&
                     ((uint8_t)(sig8 >> 24) == WF_TOK_INT ||
                      ((uint8_t)(sig8 >> 24) == WF_TOK_IDENT && wf_bind_is_fast(eng->binds[datas[p + 4u]]))))
            {
                p += 7u;
            }
            else
            {
                const uint64_t cr = wf_lower_stmt_other_cold(eng, p, ctrl_st >> 8);
                p = (uint32_t)cr;
                ctrl_st = (uint32_t)(cr >> 32);
                continue;
            }
        }
        else
        {
            const uint64_t cr = wf_lower_stmt_other_cold(eng, p, ctrl_st >> 8);
            p = (uint32_t)cr;
            ctrl_st = (uint32_t)(cr >> 32);
            continue;
        }

    wf_stmt_after:;
        if (__builtin_expect((uint8_t)ctrl_st == 255u, 0))
        {
            const uint64_t cr = wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_st >> 8);
            p = (uint32_t)cr;
            ctrl_st = (uint32_t)(cr >> 32);
        }
    }
}

BUSTER_WF_HOT_BE
static void wf_lower_function_body_fast(WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end)
{
    wf_lower_function_body_impl(eng, tile, p, body_end, true, false);
}

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_COLD
static void wf_lower_function_body_trace_cold(WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end)
{
    wf_lower_function_body_impl(eng, tile, p, body_end, true, true);
}
#endif

static const uint64_t wf_param_mov_diag_mops[4] __attribute__((aligned(32))) = {
    (uint64_t)WF_MOP_MOV_RR | (3u << 6) | ((uint64_t)WF_REG_RBX << 8) | ((uint64_t)WF_REG_RDI << 12),
    (uint64_t)WF_MOP_MOV_RR | (3u << 6) | ((uint64_t)WF_REG_R13 << 8) | ((uint64_t)WF_REG_RSI << 12),
    (uint64_t)WF_MOP_MOV_RR | (3u << 6) | ((uint64_t)WF_REG_R14 << 8) | ((uint64_t)WF_REG_RDX << 12),
    (uint64_t)WF_MOP_MOV_RR | (3u << 6) | ((uint64_t)WF_REG_R15 << 8) | ((uint64_t)WF_REG_RCX << 12),
};

BUSTER_WF_PRESERVE_COLD
static uint64_t wf_bind_params_slow_cold(WfEngine* eng, uint32_t mc, uint32_t nparams, uint32_t used_callee, int32_t next_slot, uint32_t ret_type)
{
    const uint32_t* const param_ids = eng->param_ids_ext;
    const uint32_t* const param_types = eng->param_types_ext;
    WfBind* const restrict binds = eng->binds;
    WfUndo* const restrict undo = eng->undo;

    eng->mop_count = mc;
    eng->fn_next_slot = next_slot;
    eng->fn_sret_slot = 0;
    eng->fn_sret_size = 0u;

    // Emit 176B SysV register save area FIRST for variadic functions before any GP/XMM arg regs are overwritten!
    if (eng->fn_is_variadic)
    {
        wf_emit_va_prologue_cold(eng);
    }

    uint32_t n_gp = 0u;
    uint32_t n_fp = 0u;
    uint32_t n_stack = 0u;
    const bool ret_is_st = (ret_type & BUSTER_WF_TY_STRUCT) != 0u && (ret_type & BUSTER_WF_TY_PTR_MASK) == 0u;
    if (ret_is_st)
    {
        const uint32_t rsz = wf_type_byte_size(eng, ret_type);
        if (rsz > 16u)
        {
            eng->fn_next_slot -= 8;
            eng->fn_sret_slot = eng->fn_next_slot;
            eng->fn_sret_size = rsz;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
            n_gp = 1u;
        }
    }

    uint32_t next_callee = 0u;
    uint32_t uc = 0u;
    for (uint32_t a = 0u; a < nparams; a += 1u)
    {
        const uint32_t pid = param_ids[a];
        const uint32_t pty = param_types[a];
        if (pid != 0u)
        {
            if (uc < BUSTER_WF_MAX_UNDO)
            {
                undo[uc].ident_id = pid;
                undo[uc].prev = binds[pid];
                uc += 1u;
            }
            else
            {
                wf_fail_cold(eng, "local binding undo log capacity exceeded");
            }
        }
        const bool is_ld = wf_ty_is_ldouble(pty);
        const bool is_st = ((pty & BUSTER_WF_TY_STRUCT) != 0u && (pty & BUSTER_WF_TY_PTR_MASK) == 0u) || wf_ty_is_i128(pty) || is_ld;
        if (wf_ty_is_float(pty))
        {
            if (n_fp < 8u)
            {
                eng->fn_next_slot -= 8;
                const int32_t slot = eng->fn_next_slot;
                wf_emit_xmm_mem_cold(eng, true, wf_ty_is_f64(pty), (uint8_t)n_fp, WF_REG_RBP, slot);
                n_fp += 1u;
                if (pid != 0u) binds[pid] = wf_bind_local_stack(slot, pty);
            }
            else
            {
                const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
                n_stack += 1u;
                if (pid != 0u) binds[pid] = wf_bind_local_stack(in_disp, pty);
            }
        }
        else if (is_ld || (is_st && wf_ty_is_x87_struct(eng, pty)))
        {
            n_stack = (n_stack + 1u) & ~1u;
            const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
            n_stack += 2u;
            if (pid != 0u) binds[pid] = wf_bind_local_stack(in_disp, pty);
        }
        else if (is_st)
        {
            const uint32_t ssz = wf_type_byte_size(eng, pty);
            const uint32_t qws = (ssz + 7u) >> 3;
            if (ssz <= 8u && n_gp < 6u)
            {
                eng->fn_next_slot -= 8;
                const int32_t slot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[n_gp++], WF_REG_RBP, 0u, 0u, slot));
                if (pid != 0u) binds[pid] = wf_bind_local_stack(slot, pty);
            }
            else if (ssz <= 16u && n_gp + 2u <= 6u)
            {
                eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                eng->fn_next_slot -= 16;
                const int32_t slot = eng->fn_next_slot;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[n_gp], WF_REG_RBP, 0u, 0u, slot));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[n_gp + 1u], WF_REG_RBP, 0u, 0u, slot + 8));
                n_gp += 2u;
                if (pid != 0u) binds[pid] = wf_bind_local_stack(slot, pty);
            }
            else
            {
                if (wf_type_align(eng, pty) >= 16u) n_stack = (n_stack + 1u) & ~1u;
                const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
                n_stack += (qws > 0u ? qws : 1u);
                if (pid != 0u) binds[pid] = wf_bind_local_stack(in_disp, pty);
            }
        }
        else if (n_gp < 6u)
        {
            const uint8_t in_reg = wf_arg_regs[n_gp++];
            if (pid != 0u)
            {
                if (next_callee < used_callee &&
                    (next_callee < 4u || (pty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
                    !wf_is_addr_taken_fast(eng, pid))
                {
                    const uint8_t preg = wf_callee_regs[next_callee++];
                    uint32_t mop = WF_MOP_MOV_RR;
                    uint32_t msz = 3u;
                    if ((pty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && !wf_ty_is_i128(pty) && !wf_ty_is_ldouble(pty))
                    {
                        const uint32_t psl = pty & 3u;
                        const bool puns = (pty & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(pty);
                        if (psl == 0u) { mop = puns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR; msz = 2u; }
                        else if (psl == 1u) { mop = puns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR; msz = 2u; }
                    }
                    wf_emit_mop_fast(eng, wf_mop_pack(mop, msz, preg, in_reg, 0u, 0u, 0));
                    binds[pid] = wf_bind_local_reg(preg, pty);
                }
                else
                {
                    eng->fn_next_slot -= 8;
                    const int32_t slot = eng->fn_next_slot;
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, in_reg, WF_REG_RBP, 0u, 0u, slot));
                    binds[pid] = wf_bind_local_stack(slot, pty);
                }
            }
        }
        else
        {
            const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
            n_stack += 1u;
            if (pid != 0u) binds[pid] = wf_bind_local_stack(in_disp, pty);
        }
    }
    eng->fn_n_gp_params = (uint8_t)n_gp;
    eng->fn_n_fp_params = (uint8_t)n_fp;
    eng->fn_n_stack_params = (uint8_t)n_stack;
    eng->undo_count = uc;
    eng->fn_next_callee = (uint8_t)next_callee;
    return (uint64_t)eng->mop_count;
}

BUSTER_WF_HOT_BE_HEAD
static void wf_lower_function(WfEngine* eng, uint32_t fn_id, uint32_t ret_type,
                              uint32_t flags_nparams, uint32_t body_start, uint32_t body_end)
{
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_FUNC_BODY);
    const bool is_static = (flags_nparams & 1u) != 0u;
    const bool has_special_params = (flags_nparams & 2u) != 0u;
    const uint32_t nparams = flags_nparams >> 2;
    const WfTile* const tile = eng->tile;
    const uint32_t* const param_ids = eng->param_ids;
    const uint32_t* const param_types = eng->param_types;
    const uint32_t body_len = body_end - body_start;

    if (__builtin_expect(body_len > 4096u ||
                         eng->label_count + 256u >= BUSTER_WF_MAX_LABELS ||
                         eng->patch_count + 512u >= BUSTER_WF_MAX_PATCHES ||
                         eng->fn_fixup_count >= BUSTER_WF_MAX_FN_FIXUPS, 0))
    {
        wf_flush_and_patch_tile(eng);
    }
    else if (__builtin_expect(eng->mop_count >= BUSTER_WF_MOP_FLUSH_AT, 0))
    {
        wf_flush_mops_cold(eng);
    }
    const uint64_t mops_before = eng->stats.total_mops + (uint64_t)eng->mop_count;
    const uint32_t fn_start_lbl = eng->label_count++;
    eng->undo_count = 0u;
    if (__builtin_expect(eng->fn_pad0 != 0u, 0))
    {
        eng->goto_label_count = 0u;
        eng->switch_case_count = 0u;
        eng->switch_depth = 0u;
        eng->fn_pad0 = 0u;
    }

    uint32_t* const addr_taken_ids = eng->addr_taken_ids;
    uint64_t at_bloom = 0u;
    const uint32_t nat = __builtin_expect(tile->has_amp, 0)
                             ? wf_scan_addr_taken_cold(tile, body_start, body_end, addr_taken_ids, &at_bloom)
                             : 0u;
    eng->fn_at_bloom = at_bloom;
    eng->fn_nat = (uint8_t)nat;

    uint32_t used_callee = body_len > 32u ? BUSTER_WF_MAX_CALLEE : 4u;
    if (__builtin_expect(body_len <= 16u && !has_special_params, 0))
    {
        used_callee = 0u;
#pragma clang loop unroll(disable) vectorize(disable)
        for (uint32_t a = 0u; a < nparams && used_callee < 4u; a += 1u)
        {
            if (!wf_is_addr_taken_fast(eng, param_ids[a])) used_callee += 1u;
        }
    }

    const uint32_t fn_gen = eng->flush_gen;
    uint32_t mc = eng->mop_count;
    const int32_t align_pad = (used_callee & 1u) != 0u ? 8 : 0;
    const int32_t initial_stack = 256 + align_pad;
    const uint64_t* const pmops = wf_prolog_mops[used_callee];
    _mm_storeu_si128((__m128i*)(eng->mops + mc), _mm_load_si128((const __m128i*)pmops));
    _mm_storeu_si128((__m128i*)(eng->mops + mc + 2u), _mm_load_si128((const __m128i*)(pmops + 2u)));
    _mm_storeu_si128((__m128i*)(eng->mops + mc + 4u), _mm_load_si128((const __m128i*)(pmops + 4u)));
    _mm_storeu_si128((__m128i*)(eng->mops + mc + 6u), _mm_load_si128((const __m128i*)(pmops + 6u)));
    eng->mops[mc + 8u] = pmops[8];
    const uint32_t sub_rsp_idx = mc + 3u + used_callee;
    eng->mops[mc] |= ((uint64_t)fn_start_lbl << 32);
    eng->mops[sub_rsp_idx] |= ((uint64_t)(uint32_t)initial_stack << 32);
    mc += 4u + used_callee;
    const int32_t next_slot = -(int32_t)(used_callee * 8u);

    if (__builtin_expect(nat == 0u && used_callee >= 4u && nparams <= 4u && !has_special_params, 1))
    {
        const uint32_t pm_base = mc;
        _mm_storeu_si128((__m128i*)(eng->mops + mc), _mm_load_si128((const __m128i*)wf_param_mov_diag_mops));
        _mm_storeu_si128((__m128i*)(eng->mops + mc + 2u), _mm_load_si128((const __m128i*)(wf_param_mov_diag_mops + 2u)));
        mc += nparams;
        WfBind* const restrict binds = eng->binds;
        WfUndo* const restrict undo = eng->undo;
#pragma clang loop unroll(disable) vectorize(disable)
        for (uint32_t a = 0u; a < nparams; a += 1u)
        {
            const uint32_t pid = param_ids[a];
            const uint32_t pty = param_types[a];
            if (__builtin_expect((pty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (pty & 3u) < 2u, 0))
            {
                const bool puns = (pty & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(pty);
                const uint32_t mop = (pty & 3u) == 0u
                                         ? (puns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR)
                                         : (puns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR);
                eng->mops[pm_base + a] = (uint64_t)(mop | (2u << 6) | ((uint32_t)wf_callee_regs[a] << 8) | ((uint32_t)wf_arg_regs[a] << 12));
            }
            undo[a].ident_id = pid;
            undo[a].prev = binds[pid];
            binds[pid] = wf_bind_local_reg(wf_callee_regs[a], pty);
        }
        eng->undo_count = nparams;
        eng->fn_next_callee = (uint8_t)nparams;
        eng->fn_next_slot = next_slot;
        eng->fn_sret_size = 0u;
    }
    else
    {
        mc = (uint32_t)wf_bind_params_slow_cold(eng, mc, nparams, used_callee, next_slot, ret_type);
    }
    const uint32_t epilogue_label = eng->label_count++;
    eng->mop_count = mc;
    eng->fn_body_end = body_end;
    eng->fn_ret_type = ret_type;
    eng->fn_epilogue_label = epilogue_label;
    eng->fn_is_main = (fn_id == eng->main_ident_id);
    eng->fn_nat = (uint8_t)nat;
    eng->fn_used_callee = (uint8_t)used_callee;
#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->trace_on != 0u, 0))
    {
        eng->cur_fn_body_start = body_start + 1u;
        if (eng->rec != NULL)
        {
            wf_rec_func_begin_cold(eng, fn_id, ret_type, body_start + 1u, body_end, nparams,
                                   eng->param_ids_ext, eng->param_types_ext, eng->fn_is_variadic, eng->fn_sret_size != 0u);
        }
        wf_lower_function_body_trace_cold(eng, tile, body_start + 1u, body_end);
    }
    else
#endif
    {
        wf_lower_function_body_fast(eng, tile, body_start + 1u, body_end);
    }

    const uint32_t ep_used_callee = eng->fn_used_callee;
    const int32_t total_below_rbp = (((-eng->fn_next_slot) + 15) & ~15);
    const int32_t needed = total_below_rbp - (int32_t)(ep_used_callee * 8u);
    if (__builtin_expect(needed > initial_stack, 0))
    {
        if (eng->flush_gen == fn_gen && sub_rsp_idx < eng->mop_count)
        {
            eng->mops[sub_rsp_idx] = (eng->mops[sub_rsp_idx] & UINT64_C(0xffffffff)) | ((uint64_t)(uint32_t)needed << 32);
        }
        else
        {
            const uint32_t patch_off = eng->label_off[fn_start_lbl] + 8u + 2u * ep_used_callee;
            if (patch_off + 4u <= eng->text_used)
            {
                const uint32_t n32 = (uint32_t)needed;
                memcpy(eng->text + patch_off, &n32, 4u);
            }
        }
    }

    if (__builtin_expect(fn_id == eng->main_ident_id, 0))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    }

    const uint32_t fn_end_lbl = eng->label_count++;
    const uint32_t emc = eng->mop_count;
    const uint64_t* const emops = wf_epilog_mops[ep_used_callee];
    _mm_storeu_si128((__m128i*)(eng->mops + emc), _mm_load_si128((const __m128i*)emops));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 2u), _mm_load_si128((const __m128i*)(emops + 2u)));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 4u), _mm_load_si128((const __m128i*)(emops + 4u)));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 6u), _mm_load_si128((const __m128i*)(emops + 6u)));
    eng->mops[emc] |= ((uint64_t)epilogue_label << 32);
    eng->mops[emc + 2u + ep_used_callee] |= ((uint64_t)fn_end_lbl << 32);
    eng->mop_count = emc + 3u + ep_used_callee;

#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->trace_on != 0u, 0))
    {
        const uint32_t nloc = eng->undo_count > nparams ? (eng->undo_count - nparams) : 0u;
        const uint32_t mop_delta = (uint32_t)((eng->stats.total_mops + (uint64_t)eng->mop_count) - mops_before);
        if (eng->rec != NULL)
        {
            wf_rec_func_end_cold(eng, nloc, (uint32_t)total_below_rbp, mop_delta);
        }
        if (eng->census != NULL)
        {
            wf_census_func_scan_cold(eng, body_start + 1u, body_end, nloc, nparams);
        }
    }
#else
    (void)mops_before;
#endif

    wf_bind_pop_to(eng, 0u);
    wf_finish_func_sym_cold(eng, fn_id, ret_type, is_static, fn_start_lbl, fn_end_lbl);
    wf_perf_pop(eng, prev_stg);
}

// Cold global variable path (tentative defs, multi-dim/unsized arrays, .rela.data, struct/designated/string/float inits, .bss, extern, multi-decl) -> out of OpCache!
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_lower_global_decl_slow(WfEngine* eng, uint32_t p, uint32_t count, uint32_t name_id, uint32_t first_ty, uint32_t spec_ty, uint32_t flags)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    const bool is_static = (flags & 1u) != 0u;
    const bool is_extern = (flags & 2u) != 0u;
    const bool is_tls = (flags & 16u) != 0u;
    const uint8_t spec_ex = eng->last_ty_extra;

    uint32_t cur_name = name_id;
    uint32_t cur_ty = first_ty;
    for (;;)
    {
        uint32_t dims[8];
        uint32_t nd = 0u;
        bool unsized_arr = false;
        while (p < count && kinds[p] == WF_TOK_LBRACKET)
        {
            p += 1u;
            uint32_t d = 0u;
            if (p < count && kinds[p] == WF_TOK_RBRACKET)
            {
                unsized_arr = true;
            }
            else if (p < count)
            {
                const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                if (dv > 0) d = (uint32_t)dv;
            }
            if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
            if (nd < 8u) dims[nd++] = d;
        }
        while (p < count && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
        {
            if (kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
            else wf_parse_asm_rename_cold(eng, &p, count, cur_name);
        }

        const uint8_t sbind = is_static ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
        if (eng->decl_alias_target_id != 0u)
        {
            if (eng->sym_alias_count < BUSTER_WF_MAX_SYM_ALIASES)
            {
                eng->sym_aliases[eng->sym_alias_count++] = (WfSymAlias){
                    .alias_id = cur_name,
                    .target_id = eng->decl_alias_target_id,
                    .bind = sbind,
                };
            }
            else
            {
                wf_fail_cold(eng, "symbol alias table capacity exceeded");
            }
            if (eng->binds[eng->decl_alias_target_id] != 0u)
            {
                wf_set_bind(eng, cur_name, eng->binds[eng->decl_alias_target_id]);
            }
            eng->decl_alias_target_id = 0u;
            if (p < count && kinds[p] == WF_TOK_COMMA) { p += 1u; continue; }
            break;
        }

        const bool pre_unsized = (nd == 0u) && (cur_ty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cur_ty) != 0u &&
                                 eng->arr_info[wf_ty_arr_id(cur_ty)].elem_count == 0u;
        const bool unsized_brace = ((unsized_arr && nd > 0u && dims[0] == 0u) || pre_unsized) && p + 1u < count &&
                                   kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_LBRACE;
        if (unsized_arr && nd > 0u && dims[0] == 0u && p + 1u < count && kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_STR)
        {
            uint32_t sp_tmp = p + 1u;
            uint8_t tmp[4096];
            const uint32_t blen = wf_unescape_adj_str_cold(eng, &sp_tmp, count, tmp, sizeof(tmp));
            if (nd == 1u && wf_type_byte_size(eng, cur_ty) == 4u)
            {
                uint32_t wtmp[4096];
                dims[0] = wf_utf8_to_utf32_cold(tmp, blen, wtmp, 4096u) + 1u;
            }
            else
            {
                dims[0] = blen + 1u;
            }
        }

        uint32_t elem_ty = pre_unsized ? eng->arr_info[wf_ty_arr_id(cur_ty)].elem_type : cur_ty;
        for (int di = (int)nd - 1; di >= 1; di -= 1)
        {
            elem_ty = wf_make_array_type_cold(eng, elem_ty, dims[di]);
        }
        uint32_t gty = nd > 0u ? wf_make_array_type_cold(eng, elem_ty, dims[0]) : cur_ty;
        uint32_t min_sz = wf_type_byte_size(eng, gty);

        if (p < count && kinds[p] == WF_TOK_ASSIGN)
        {
            p += 1u;
            uint32_t sym_sh = BUSTER_WF_SH_DATA;
            uint32_t sym_off = 0u;
            uint32_t written = 0u;
            const uint8_t stype = is_tls ? STT_TLS : STT_OBJECT;
            if (is_tls)
            {
                uint8_t* const saved_ds = eng->data_sec;
                const uint32_t saved_dc = eng->data_cap;
                const uint32_t saved_du = eng->data_used;
                const uint32_t toff = (eng->tdata_used + 15u) & ~15u;
                eng->data_sec = eng->tdata;
                eng->data_cap = eng->tdata_cap;
                if (toff + min_sz <= eng->tdata_cap)
                {
                    if (min_sz > 0u) memset(eng->tdata + toff, 0, min_sz);
                }
                else
                {
                    wf_fail_cold(eng, "tdata section capacity exceeded");
                }
                eng->data_used = toff + min_sz;
                written = wf_init_global_mem_cold(eng, toff, gty, &p, count);
                eng->data_sec = saved_ds;
                eng->data_cap = saved_dc;
                eng->data_used = saved_du;
                if (unsized_brace)
                {
                    const uint32_t esz = wf_type_byte_size(eng, elem_ty);
                    const uint32_t final_cnt = esz > 0u ? ((written + esz - 1u) / esz) : 0u;
                    gty = wf_make_array_type_cold(eng, elem_ty, final_cnt);
                    min_sz = wf_type_byte_size(eng, gty);
                    if (min_sz > written)
                    {
                        if (toff + min_sz <= eng->tdata_cap) memset(eng->tdata + toff + written, 0, min_sz - written);
                        else wf_fail_cold(eng, "tdata section capacity exceeded");
                    }
                }
                if (written < min_sz) written = min_sz;
                bool all_zero = true;
                for (uint32_t zi = 0u; zi < written && toff + zi < eng->tdata_cap; zi += 1u)
                {
                    if (eng->tdata[toff + zi] != 0u) { all_zero = false; break; }
                }
                if (all_zero)
                {
                    const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                    const uint32_t zsz = written > 0u ? written : 1u;
                    eng->tbss_used = boff + zsz;
                    sym_sh = BUSTER_WF_SH_TBSS;
                    sym_off = boff;
                    written = zsz;
                }
                else
                {
                    if (toff + written > eng->tdata_used) eng->tdata_used = toff + written;
                    sym_sh = BUSTER_WF_SH_TDATA;
                    sym_off = toff;
                }
            }
            else
            {
                const uint32_t doff = (eng->data_used + 15u) & ~15u;
                if (doff + min_sz <= eng->data_cap)
                {
                    if (min_sz > 0u) memset(eng->data_sec + doff, 0, min_sz);
                }
                else
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
                eng->data_used = doff + min_sz;
                written = wf_init_global_mem_cold(eng, doff, gty, &p, count);
                if (unsized_brace)
                {
                    const uint32_t esz = wf_type_byte_size(eng, elem_ty);
                    const uint32_t final_cnt = esz > 0u ? ((written + esz - 1u) / esz) : 0u;
                    gty = wf_make_array_type_cold(eng, elem_ty, final_cnt);
                    min_sz = wf_type_byte_size(eng, gty);
                    if (min_sz > written)
                    {
                        if (doff + min_sz <= eng->data_cap)
                        {
                            memset(eng->data_sec + doff + written, 0, min_sz - written);
                        }
                        else
                        {
                            wf_fail_cold(eng, "data section capacity exceeded");
                        }
                    }
                }
                if (written < min_sz) written = min_sz;
                if (doff + written > eng->data_used) eng->data_used = doff + written;
                sym_off = doff;
            }

            uint32_t sym_idx = eng->ident_sym_idx[cur_name];
            if (sym_idx != 0u)
            {
                const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
                const bool is_local = (sbind == STB_LOCAL);
                if (was_local != is_local)
                {
                    if (is_local) eng->local_sym_count += 1u;
                    else eng->local_sym_count -= 1u;
                }
                eng->syms[sym_idx].shndx = (uint16_t)sym_sh;
                eng->syms[sym_idx].value = sym_off;
                eng->syms[sym_idx].size = written;
                eng->syms[sym_idx].bind = sbind;
                eng->syms[sym_idx].type = stype;
                if (eng->ident_asm_off[cur_name] != 0u) eng->syms[sym_idx].name_off = eng->ident_asm_off[cur_name];
            }
            else
            {
                sym_idx = wf_add_sym_id(eng, cur_name, (uint16_t)sym_sh, sym_off, written, sbind, stype);
                wf_set_ident_sym_idx(eng, cur_name, sym_idx);
            }
            wf_set_bind(eng, cur_name, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, gty));
        }
        else if (!is_extern)
        {
            const uint16_t bsh = is_tls ? (uint16_t)BUSTER_WF_SH_TBSS : (uint16_t)BUSTER_WF_SH_BSS;
            const uint8_t stype = is_tls ? STT_TLS : STT_OBJECT;
            const uint8_t skind = is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_BSS;
            uint32_t sym_idx = eng->ident_sym_idx[cur_name];
            if (sym_idx == 0u || eng->syms[sym_idx].shndx == SHN_UNDEF)
            {
                const uint32_t boff = ((is_tls ? eng->tbss_used : eng->bss_used) + 15u) & ~15u;
                const uint32_t bsz = min_sz > 0u ? min_sz : 1u;
                if (is_tls) eng->tbss_used = boff + bsz;
                else eng->bss_used = boff + bsz;
                if (sym_idx != 0u)
                {
                    const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
                    const bool is_local = (sbind == STB_LOCAL);
                    if (was_local != is_local)
                    {
                        if (is_local) eng->local_sym_count += 1u;
                        else eng->local_sym_count -= 1u;
                    }
                    eng->syms[sym_idx].shndx = bsh;
                    eng->syms[sym_idx].value = boff;
                    eng->syms[sym_idx].size = bsz;
                    eng->syms[sym_idx].bind = sbind;
                    eng->syms[sym_idx].type = stype;
                    if (eng->ident_asm_off[cur_name] != 0u) eng->syms[sym_idx].name_off = eng->ident_asm_off[cur_name];
                }
                else
                {
                    sym_idx = wf_add_sym_id(eng, cur_name, bsh, boff, bsz, sbind, stype);
                    wf_set_ident_sym_idx(eng, cur_name, sym_idx);
                }
                wf_set_bind(eng, cur_name, wf_bind_sym(skind, gty));
            }
            else if (eng->syms[sym_idx].shndx == bsh && min_sz > eng->syms[sym_idx].size)
            {
                // Upgrade tentative unsized array `int a[]; int a[10];`!
                const uint32_t boff = ((is_tls ? eng->tbss_used : eng->bss_used) + 15u) & ~15u;
                if (is_tls) eng->tbss_used = boff + min_sz;
                else eng->bss_used = boff + min_sz;
                eng->syms[sym_idx].value = boff;
                eng->syms[sym_idx].size = min_sz;
                wf_set_bind(eng, cur_name, wf_bind_sym(skind, gty));
            }
        }
        else
        {
            uint32_t sym_idx = eng->ident_sym_idx[cur_name];
            if (sym_idx == 0u)
            {
                sym_idx = wf_add_sym_id(eng, cur_name, SHN_UNDEF, 0u, 0u, STB_GLOBAL, is_tls ? STT_TLS : STT_OBJECT);
                wf_set_ident_sym_idx(eng, cur_name, sym_idx);
                wf_set_bind(eng, cur_name, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, gty));
            }
            else if (eng->ident_asm_off[cur_name] != 0u)
            {
                eng->syms[sym_idx].name_off = eng->ident_asm_off[cur_name];
            }
        }

        if (p < count && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
            cur_ty = spec_ty;
            bool top_c = (spec_ex & 8u) != 0u;
            bool ptr_c = (spec_ex & 1u) != 0u;
            while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
            {
                if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; cur_ty = wf_ty_ptr(cur_ty, 0u); }
                else if (kinds[p] == WF_TOK_KW_CONST) top_c = true;
                p += 1u;
            }
            const uint8_t cex = (uint8_t)((spec_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
            if (p + 2u < count && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_STAR)
            {
                const uint8_t pd = pdepths[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                     kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                    p += 1u;
                }
                if (p < count && kinds[p] == WF_TOK_IDENT) cur_name = datas[p++];
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, count, pd);
                if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = pdepths[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                }
                cur_ty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(cur_ty)) : wf_ty_fnptr(cur_ty);
                for (uint32_t es = 0u; es < extra_stars; es += 1u) cur_ty = wf_ty_ptr(cur_ty, 0u);
                wf_set_ty_extra(eng, cur_name, cex);
                continue;
            }
            if (p < count && kinds[p] == WF_TOK_IDENT)
            {
                cur_name = datas[p++];
                wf_set_ty_extra(eng, cur_name, cex);
                continue;
            }
        }
        break;
    }
    if (p < count && kinds[p] == WF_TOK_SEMI) p += 1u;
    return p;
}

// AVX-512 16-wide static/global 1/2/4-byte integer array initializer (`T arr[N]/arr[] = { ... }`); rare decls tail-call wf_lower_global_decl_slow!
BUSTER_WF_PRESERVE_MOST
static uint32_t wf_lower_global_decl(WfEngine* eng, uint32_t p, uint32_t count, uint32_t name_id, uint32_t base_ty, uint32_t flags)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;

    if (__builtin_expect((flags & 16u) == 0u && (base_ty & ~7u) == 0u && (base_ty & 3u) <= 2u &&
                         eng->ident_sym_idx[name_id] == 0u && eng->decl_alias_target_id == 0u &&
                         eng->ident_asm_off[name_id] == 0u && p + 4u < count && kinds[p] == WF_TOK_LBRACKET, 1))
    {
        const uint32_t start_p = p;
        uint32_t arr_n = 0u;
        bool matched_hdr = false;
        if (kinds[p + 1u] == WF_TOK_RBRACKET && kinds[p + 2u] == WF_TOK_ASSIGN && kinds[p + 3u] == WF_TOK_LBRACE)
        {
            p += 4u;
            matched_hdr = true;
        }
        else if (p + 5u < count && kinds[p + 1u] == WF_TOK_INT && kinds[p + 2u] == WF_TOK_RBRACKET &&
                 kinds[p + 3u] == WF_TOK_ASSIGN && kinds[p + 4u] == WF_TOK_LBRACE)
        {
            arr_n = datas[p + 1u];
            p += 5u;
            matched_hdr = (arr_n != 0u);
        }
        if (matched_hdr)
        {
            const uint32_t sl = base_ty & 3u;
            const uint32_t doff = (eng->data_used + 15u) & ~15u;
            uint8_t* const dst = eng->data_sec + doff;
            const uint32_t max_e = (eng->data_cap > doff) ? ((eng->data_cap - doff) >> sl) : 0u;

            static const uint8_t pat_ic32[32] __attribute__((aligned(32))) = {
                WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA,
                WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA,
                WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA,
                WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA, WF_TOK_INT, WF_TOK_COMMA,
            };
            const __m256i v_pat = _mm256_load_si256((const __m256i*)pat_ic32);
            const __m512i v_even = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
            uint32_t ne = 0u;
            for (;;)
            {
                while (p < count && kinds[p] == WF_TOK_RAW_BYTES)
                {
                    const WfRawBytes rb = eng->raw_bytes[datas[p]];
                    if (ne + rb.length > max_e) break;
                    wf_store_raw_bytes_scalar_array(dst + (ne << sl), 1u << sl, eng->raw_byte_buf + rb.offset, rb.length);
                    ne += rb.length;
                    p += 1u;
                }
                while (p + 32u <= count && ne + 16u <= max_e)
                {
                    const uint32_t m = (uint32_t)_mm256_cmpeq_epi8_mask(_mm256_loadu_si256((const __m256i*)(kinds + p)), v_pat);
                    if ((m & 0x7fffffffu) != 0x7fffffffu) break;
                    if ((m >> 31) == 0u && kinds[p + 31u] != WF_TOK_RBRACE) break;
                    const __m512i d0 = _mm512_loadu_si512((const void*)(datas + p));
                    const __m512i d1 = _mm512_loadu_si512((const void*)(datas + p + 16u));
                    const __m512i vals = _mm512_permutex2var_epi32(d0, v_even, d1);
                    if (sl == 0u)
                    {
                        _mm_storeu_si128((__m128i*)(dst + ne), _mm512_cvtepi32_epi8(vals));
                    }
                    else if (sl == 1u)
                    {
                        _mm256_storeu_si256((__m256i*)(dst + (ne << 1)), _mm512_cvtepi32_epi16(vals));
                    }
                    else
                    {
                        _mm512_storeu_si512((void*)(dst + (ne << 2)), vals);
                    }
                    ne += 16u;
                    p += 31u;
                    if ((m >> 31) != 0u) p += 1u;
                    else break;
                }
                bool was_neg = false;
                while (p + 1u < count && ne < max_e)
                {
                    uint32_t v = 0u;
                    if (kinds[p] == WF_TOK_INT || kinds[p] == WF_TOK_CHAR)
                    {
                        v = datas[p++];
                    }
                    else if (kinds[p] == WF_TOK_MINUS && p + 2u < count && kinds[p + 1u] == WF_TOK_INT)
                    {
                        v = (uint32_t)(-(int32_t)datas[p + 1u]);
                        p += 2u;
                        was_neg = true;
                    }
                    else
                    {
                        break;
                    }
                    if (sl == 0u)
                    {
                        dst[ne] = (uint8_t)v;
                    }
                    else if (sl == 1u)
                    {
                        const uint16_t v16 = (uint16_t)v;
                        memcpy(dst + (ne << 1), &v16, 2u);
                    }
                    else
                    {
                        memcpy(dst + (ne << 2), &v, 4u);
                    }
                    ne += 1u;
                    if (kinds[p] == WF_TOK_COMMA)
                    {
                        p += 1u;
                        if (was_neg && p + 32u <= count && kinds[p] == WF_TOK_INT) break;
                    }
                    else
                    {
                        break;
                    }
                }
                if (p < count && kinds[p] == WF_TOK_RAW_BYTES && ne + eng->raw_bytes[datas[p]].length <= max_e) continue;
                if (!was_neg || p + 32u > count || kinds[p] != WF_TOK_INT) break;
            }
            if (__builtin_expect(ne > 0u && p < count && kinds[p] == WF_TOK_RBRACE &&
                                 (p + 1u >= count || kinds[p + 1u] == WF_TOK_SEMI) &&
                                 (arr_n == 0u || ne <= arr_n), 1))
            {
                p += 1u;
                const uint32_t final_n = arr_n != 0u ? arr_n : ne;
                uint32_t written = ne << sl;
                const uint32_t min_sz = final_n << sl;
                if (written < min_sz)
                {
                    if (doff + min_sz <= eng->data_cap)
                    {
                        memset(dst + written, 0, min_sz - written);
                        written = min_sz;
                    }
                    else
                    {
                        wf_fail_cold(eng, "data section capacity exceeded");
                    }
                }
                eng->data_used = doff + written;
                const uint8_t sbind = (flags & 1u) != 0u ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
                const uint32_t sym_idx = wf_add_sym_id(eng, name_id, BUSTER_WF_SH_DATA, doff, written, sbind, STT_OBJECT);
                wf_set_ident_sym_idx(eng, name_id, sym_idx);
                const uint32_t aty = wf_make_array_type_cold(eng, base_ty, final_n);
                wf_set_bind(eng, name_id, wf_bind_sym(WF_SYM_GLOBAL_DATA, aty));
                if (p < count && kinds[p] == WF_TOK_SEMI) p += 1u;
                return p;
            }
        }
        return wf_lower_global_decl_slow(eng, start_p, count, name_id, base_ty, base_ty, flags);
    }

    return wf_lower_global_decl_slow(eng, p, count, name_id, base_ty, base_ty, flags);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_lower_typedef_cold(WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint8_t base_ex = eng->last_ty_extra;
    const uint32_t base_vec_sz = eng->decl_vec_size;
    const uint32_t base_vec_al = eng->decl_attr_align;
    while (p < count && kinds[p] != WF_TOK_SEMI)
    {
        const uint32_t old_p = p;
        uint32_t ty = base_ty;
        eng->decl_vec_size = base_vec_sz;
        eng->decl_attr_align = base_vec_al;
        bool top_c = (base_ex & 8u) != 0u;
        bool ptr_c = (base_ex & 1u) != 0u;
        while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                             kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
        {
            if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; ty = wf_ty_ptr(ty, 0u); p += 1u; }
            else if (kinds[p] == WF_TOK_KW_CONST) { top_c = true; p += 1u; }
            else if (kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
            else p += 1u;
        }
        const uint8_t tex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
        uint32_t tid = 0u;
        if (p < count && kinds[p] == WF_TOK_LPAREN && p + 1u < count && kinds[p + 1u] == WF_TOK_STAR)
        {
            const uint8_t pd = pdepths[p];
            p += 2u;
            bool nested_fp = false;
            uint32_t extra_stars = 0u;
            while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                 kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
            {
                if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                p += 1u;
            }
            if (p < count && kinds[p] == WF_TOK_IDENT) tid = datas[p++];
            p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, count, pd);
            if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
            if (p < count && kinds[p] == WF_TOK_LBRACKET)
            {
                uint32_t dims[8];
                uint32_t nd = 0u;
                while (p < count && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t d = 1u;
                    if (p < count && kinds[p] != WF_TOK_RBRACKET)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                        if (dv > 0) d = (uint32_t)dv;
                    }
                    if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                    if (nd < 8u) dims[nd++] = d;
                }
                for (int di = (int)nd - 1; di >= 0; di -= 1) ty = wf_make_array_type_cold(eng, ty, dims[di]);
                ty = (ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
            }
            else
            {
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = pdepths[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                }
                ty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(ty)) : wf_ty_fnptr(ty);
                for (uint32_t es = 0u; es < extra_stars; es += 1u) ty = wf_ty_ptr(ty, 0u);
            }
        }
        else if (p < count && kinds[p] == WF_TOK_IDENT)
        {
            tid = datas[p++];
            uint32_t dims[8];
            uint32_t nd = 0u;
            while (p < count && kinds[p] == WF_TOK_LBRACKET)
            {
                p += 1u;
                uint32_t d = 0u;
                if (p < count && kinds[p] != WF_TOK_RBRACKET)
                {
                    const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                    if (dv > 0) d = (uint32_t)dv;
                }
                if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                if (nd < 8u) dims[nd++] = d;
            }
            for (int di = (int)nd - 1; di >= 0; di -= 1) ty = wf_make_array_type_cold(eng, ty, dims[di]);
            if (p < count && kinds[p] == WF_TOK_LPAREN)
            {
                // Function type typedef `typedef int Fn(int);` -> treat as function/ptr type
                const uint8_t pd2 = pdepths[p];
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
            }
        }
        if (p < count && kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
        if (eng->decl_vec_size != 0u && (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u)
        {
            ty = wf_make_vector_type_cold(eng, ty, eng->decl_vec_size, eng->decl_attr_align);
        }
        if (tid != 0u)
        {
            wf_set_bind(eng, tid, wf_bind_sym(WF_SYM_TYPEDEF, ty));
            wf_set_ty_extra(eng, tid, tex);
#if BUSTER_WF_ENABLE_TRACE
            if (__builtin_expect(eng->census != NULL, 0)) eng->census->fs_typedef_decl += 1u;
#endif
        }
        if (p < count && kinds[p] == WF_TOK_COMMA) { p += 1u; continue; }
        if (p < count && kinds[p] == WF_TOK_SEMI) break;
        if (p == old_p) p += 1u;
    }
    eng->decl_vec_size = 0u;
    eng->decl_attr_align = 0u;
    if (p < count && kinds[p] == WF_TOK_SEMI) p += 1u;
    return p;
}

BUSTER_WF_PRESERVE_MOST
static void wf_bind_func_sig_cold(WfEngine* eng, uint32_t name_id, uint32_t ret_type, uint32_t nparams, bool is_variadic)
{
    bool needs_full = false;
    const WfBind prev = eng->binds[name_id];
    const uint32_t prev_sig = wf_bind_sym_kind(prev) == WF_SYM_FUNC ? wf_bind_fn_sig(prev) : 0u;
    uint32_t sig_idx = 0u;
    if (prev_sig != 0u && prev_sig <= eng->fn_sig_count)
    {
        // Reuse existing fn_sig slot when definition follows prototype!
        WfFnSig* const sig = &eng->fn_sigs[prev_sig];
        wf_fn_sig_set_params_cold(eng, sig, eng->param_types_ext, nparams, is_variadic);
        needs_full = is_variadic || nparams > 6u || wf_ty_is_float(ret_type) || wf_ty_is_bool(ret_type) ||
                     wf_ty_is_i128(ret_type) || wf_ty_is_ldouble(ret_type) ||
                     ((ret_type & BUSTER_WF_TY_STRUCT) != 0u && (ret_type & BUSTER_WF_TY_PTR_MASK) == 0u);
        if (!needs_full)
        {
            for (uint32_t i = 0u; i < sig->nparams; i += 1u)
            {
                const uint32_t pt = wf_fn_sig_param_type(eng, sig, i);
                if (wf_ty_is_float(pt) || wf_ty_is_bool(pt) || wf_ty_is_i128(pt) || wf_ty_is_ldouble(pt) ||
                    ((pt & BUSTER_WF_TY_STRUCT) != 0u && (pt & BUSTER_WF_TY_PTR_MASK) == 0u))
                {
                    needs_full = true;
                    break;
                }
            }
        }
        sig_idx = prev_sig;
    }
    else
    {
        sig_idx = wf_register_fn_sig_cold(eng, eng->param_types_ext, nparams, is_variadic, ret_type, &needs_full);
    }
    uint32_t p64_mask = 0u;
    const uint32_t lim = nparams < 6u ? nparams : 6u;
    for (uint32_t i = 0u; i < lim; i += 1u)
    {
        if (wf_ty_size_log2(eng->param_types_ext[i]) == 3u) p64_mask |= UINT32_C(1) << i;
    }
    wf_set_bind(eng, name_id, wf_bind_func(ret_type, sig_idx, needs_full, p64_mask));
}

BUSTER_WF_PRESERVE_COLD
static bool wf_defer_static_inline_cold(
    WfEngine* eng, uint32_t name_id, uint32_t ret_ty, uint32_t fn_flags,
    uint32_t nparams, bool is_variadic, uint32_t body_start, uint32_t body_end)
{
    if (body_end <= body_start) return false;
    const uint32_t tok_count = (body_end - body_start) + 1u;
    if (eng->inl_defs == NULL)
    {
        const uint32_t dcap = 65536u;
        const uint32_t pcap = 262144u;
        const uint32_t tcap = 4194304u;
        void* const dm = mmap(NULL, (size_t)dcap * sizeof(WfDeferredInline), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        void* const pm = mmap(NULL, (size_t)pcap * 2u * sizeof(uint32_t), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        void* const tm = mmap(NULL, (size_t)tcap * 5u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (dm == MAP_FAILED || pm == MAP_FAILED || tm == MAP_FAILED)
        {
            if (dm != MAP_FAILED) (void)munmap(dm, (size_t)dcap * sizeof(WfDeferredInline));
            if (pm != MAP_FAILED) (void)munmap(pm, (size_t)pcap * 2u * sizeof(uint32_t));
            if (tm != MAP_FAILED) (void)munmap(tm, (size_t)tcap * 5u);
            return false;
        }
        (void)madvise(dm, (size_t)dcap * sizeof(WfDeferredInline), MADV_NOHUGEPAGE);
        (void)madvise(pm, (size_t)pcap * 2u * sizeof(uint32_t), MADV_NOHUGEPAGE);
        (void)madvise(tm, (size_t)tcap * 5u, MADV_NOHUGEPAGE);
        eng->inl_defs = dm;
        eng->inl_def_cap = dcap;
        eng->inl_param_ids = (uint32_t*)pm;
        eng->inl_param_types = eng->inl_param_ids + pcap;
        eng->inl_param_cap = pcap;
        eng->inl_data = (uint32_t*)tm;
        eng->inl_kind = (uint8_t*)tm + (size_t)tcap * 4u;
        eng->inl_tok_cap = tcap;
    }
    if (eng->inl_def_count >= eng->inl_def_cap ||
        eng->inl_param_used + nparams > eng->inl_param_cap ||
        eng->inl_tok_used + tok_count > eng->inl_tok_cap)
    {
        return false;
    }
    const WfTile* const tile = eng->tile;
    const uint32_t poff = eng->inl_param_used;
    const uint32_t toff = eng->inl_tok_used;
    for (uint32_t a = 0u; a < nparams && a < BUSTER_WF_MAX_PARAMS; a += 1u)
    {
        eng->inl_param_ids[poff + a] = eng->param_ids_ext[a];
        eng->inl_param_types[poff + a] = eng->param_types_ext[a];
    }
    eng->inl_param_used += nparams;
    memcpy(eng->inl_kind + toff, tile->kind + body_start, tok_count);
    memcpy(eng->inl_data + toff, tile->data + body_start, (size_t)tok_count * sizeof(uint32_t));
    eng->inl_tok_used += tok_count;
    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
    defs[eng->inl_def_count++] = (WfDeferredInline){
        .name_id = name_id,
        .ret_ty = ret_ty,
        .fn_flags = fn_flags,
        .nparams = nparams,
        .param_off = poff,
        .tok_off = toff,
        .tok_count = tok_count,
        .is_variadic = is_variadic,
        .emitted = false,
    };
    return true;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_stream_init_continue_cold(WfEngine* eng, uint32_t p, bool is_eof)
{
    WfStreamInit* const si = &eng->stream_init;
    const WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint8_t* const kinds = tile->kind;
    const uint32_t stop_at = is_eof ? count : (count > 1024u ? count - 1024u : 0u);

    // 16-wide AVX-512 flat integer array fast lane (e.g. multi-megabyte embedded font/icon/LUT U8/U16/U32/U64 arrays).
    if (si->sp == 1u && si->st[0].is_array)
    {
        p = wf_init_flat_int_array_avx512(eng, &si->st[0], si->data_off, si->root_unbounded, &si->written, p, stop_at);
    }

    p = wf_init_global_step_cold(eng, si->st, &si->sp, si->data_off, si->root_unbounded, &si->written, p, stop_at, count);

    if (si->sp == 0u)
    {
        if (p < count && kinds[p] == WF_TOK_SEMI) p += 1u;
        uint32_t written = si->written;
        uint32_t gty = si->gty;
        uint32_t min_sz = si->min_sz;
        if (si->unsized_brace)
        {
            const uint32_t esz = wf_type_byte_size(eng, si->elem_ty);
            const uint32_t final_cnt = esz > 0u ? ((written + esz - 1u) / esz) : 0u;
            gty = wf_make_array_type_cold(eng, si->elem_ty, final_cnt);
            min_sz = wf_type_byte_size(eng, gty);
        }
        if (min_sz > written)
        {
            if (si->data_off + min_sz <= eng->data_cap)
            {
                memset(eng->data_sec + si->data_off + written, 0, min_sz - written);
                written = min_sz;
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        if (si->data_off + written > eng->data_used) eng->data_used = si->data_off + written;
        uint32_t sym_idx = eng->ident_sym_idx[si->cur_name];
        if (sym_idx != 0u)
        {
            const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
            const bool is_local = (si->sbind == STB_LOCAL);
            if (was_local != is_local)
            {
                if (is_local) eng->local_sym_count += 1u;
                else eng->local_sym_count -= 1u;
            }
            eng->syms[sym_idx].shndx = BUSTER_WF_SH_DATA;
            eng->syms[sym_idx].value = si->data_off;
            eng->syms[sym_idx].size = written;
            eng->syms[sym_idx].bind = si->sbind;
            eng->syms[sym_idx].type = STT_OBJECT;
            if (eng->ident_asm_off[si->cur_name] != 0u) eng->syms[sym_idx].name_off = eng->ident_asm_off[si->cur_name];
        }
        else
        {
            sym_idx = wf_add_sym_id(eng, si->cur_name, BUSTER_WF_SH_DATA, si->data_off, written, si->sbind, STT_OBJECT);
            wf_set_ident_sym_idx(eng, si->cur_name, sym_idx);
        }
        wf_set_bind(eng, si->cur_name, wf_bind_sym(WF_SYM_GLOBAL_DATA, gty));
        si->active = false;
    }
    return p;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_try_begin_stream_init_cold(WfEngine* eng, uint32_t count)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;

    // Read-only pre-scan: confirm this top-level item has `= {` within 512 tokens before mutating any state!
    const uint32_t scan_lim = count < 512u ? count : 512u;
    uint32_t pd = 0u, bd = 0u, cd = 0u;
    bool found_assign_brace = false;
    for (uint32_t q = 0u; q < scan_lim; q += 1u)
    {
        const uint8_t k = kinds[q];
        if (k == WF_TOK_LPAREN) pd += 1u;
        else if (k == WF_TOK_RPAREN && pd > 0u) pd -= 1u;
        else if (k == WF_TOK_LBRACKET) bd += 1u;
        else if (k == WF_TOK_RBRACKET && bd > 0u) bd -= 1u;
        else if (k == WF_TOK_LBRACE)
        {
            if (pd == 0u && bd == 0u && cd == 0u && q > 0u && kinds[q - 1u] == WF_TOK_RPAREN) return 0u;
            cd += 1u;
        }
        else if (k == WF_TOK_RBRACE && cd > 0u) cd -= 1u;
        else if (pd == 0u && bd == 0u && cd == 0u)
        {
            if (k == WF_TOK_SEMI) return 0u;
            if (k == WF_TOK_ASSIGN && q + 1u < count && kinds[q + 1u] == WF_TOK_LBRACE)
            {
                found_assign_brace = true;
                break;
            }
        }
    }
    if (!found_assign_brace) return 0u;

    uint32_t p = 0u;
    while (p < scan_lim && (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION)) p += 1u;
    eng->decl_is_weak = false;
    eng->decl_is_inline = false;
    eng->decl_is_gnu_inline = false;
    eng->decl_is_tls = false;
    eng->decl_vec_size = 0u;
    eng->decl_attr_align = 0u;
    eng->decl_alias_target_id = 0u;
    uint32_t pt_spec = 0u;
    bool pt_st = false, pt_ex = false, pt_td = false;
    if (!wf_parse_type_spec(eng, &p, count, &pt_spec, &pt_st, &pt_ex, &pt_td) || pt_td || pt_ex || eng->decl_is_tls)
    {
        return 0u;
    }
    const uint8_t pt_base_ex = eng->last_ty_extra;
    uint32_t cur_ty = pt_spec;
    bool top_c = (pt_base_ex & 8u) != 0u;
    bool ptr_c = (pt_base_ex & 1u) != 0u;
    while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                         kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
    {
        if (kinds[p] == WF_TOK_KW_ATTRIBUTE) { wf_skip_attr_cold(eng, &p, count, NULL); continue; }
        if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; cur_ty = wf_ty_ptr(cur_ty, 0u); }
        else if (kinds[p] == WF_TOK_KW_CONST) top_c = true;
        p += 1u;
    }
    if (p >= count || kinds[p] != WF_TOK_IDENT) return 0u;
    const uint32_t cur_name = datas[p++];
    const uint8_t pt_decl_ex = (uint8_t)((pt_base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));

    uint32_t dims[8];
    uint32_t nd = 0u;
    bool unsized_arr = false;
    while (p < count && kinds[p] == WF_TOK_LBRACKET)
    {
        p += 1u;
        uint32_t d = 0u;
        if (p < count && kinds[p] == WF_TOK_RBRACKET) unsized_arr = true;
        else if (p < count)
        {
            const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
            if (dv > 0) d = (uint32_t)dv;
        }
        if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
        if (nd < 8u) dims[nd++] = d;
    }
    while (p < count && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
    {
        if (kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
        else wf_parse_asm_rename_cold(eng, &p, count, cur_name);
    }
    if (p + 1u >= count || kinds[p] != WF_TOK_ASSIGN || kinds[p + 1u] != WF_TOK_LBRACE) return 0u;
    p += 2u; // consume `=` and `{`

    eng->last_ty_extra = pt_base_ex;
    wf_set_ty_extra(eng, cur_name, pt_decl_ex);

    const bool pre_unsized = (nd == 0u) && (cur_ty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cur_ty) != 0u &&
                             eng->arr_info[wf_ty_arr_id(cur_ty)].elem_count == 0u;
    const bool unsized_brace = (unsized_arr && nd > 0u && dims[0] == 0u) || pre_unsized;
    uint32_t elem_ty = pre_unsized ? eng->arr_info[wf_ty_arr_id(cur_ty)].elem_type : cur_ty;
    for (int di = (int)nd - 1; di >= 1; di -= 1)
    {
        elem_ty = wf_make_array_type_cold(eng, elem_ty, dims[di]);
    }
    const uint32_t gty = nd > 0u ? wf_make_array_type_cold(eng, elem_ty, dims[0]) : cur_ty;
    const uint32_t min_sz = wf_type_byte_size(eng, gty);
    const uint32_t doff = (eng->data_used + 15u) & ~15u;
    if (doff + min_sz <= eng->data_cap)
    {
        if (min_sz > 0u) memset(eng->data_sec + doff, 0, min_sz);
    }
    else
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
    if (doff + min_sz > eng->data_used) eng->data_used = doff + min_sz;

    WfStreamInit* const si = &eng->stream_init;
    si->active = true;
    si->unsized_brace = unsized_brace;
    si->sbind = pt_st ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
    si->cur_name = cur_name;
    si->gty = gty;
    si->elem_ty = elem_ty;
    si->data_off = doff;
    si->written = 0u;
    si->min_sz = min_sz;
    si->sp = 1u;
    si->st[0] = wf_make_init_frame_cold(eng, (int32_t)doff, gty, true);
    si->root_unbounded = si->st[0].is_array && si->st[0].count == 0u;
    return wf_stream_init_continue_cold(eng, p, false);
}

// A pointer parameter with a plain base, `[const] (T | void | char | int | unsigned char) *... [name]` before `,` or `)`,
// with const, restrict or volatile among the stars, gets the type and last_ty_extra wf_parse_type gives it, without the
// general specifier loop. On sqlite3.c these are most of the parameters the shorter forms below miss (#4961).
static inline __attribute__((always_inline)) bool wf_try_ptr_param(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p,
                                                                   uint32_t* out_next, uint32_t* out_ty, uint32_t* out_id)
{
    uint32_t q = p;
    const bool base_const = kinds[q] == WF_TOK_KW_CONST;
    if (base_const) q += 1u;
    const uint8_t k = kinds[q];
    uint32_t ty = 0u;
    uint8_t td_ex = 0u;
    bool ok = true;
    if (k == WF_TOK_KW_VOID)
    {
        ty = wf_ty_void();
        q += 1u;
    }
    else if (k == WF_TOK_KW_CHAR)
    {
        ty = wf_ty_scalar(0u, false);
        q += 1u;
    }
    else if (k == WF_TOK_KW_INT)
    {
        ty = wf_ty_scalar(2u, false);
        q += 1u;
    }
    else if (k == WF_TOK_KW_UNSIGNED && kinds[q + 1u] == WF_TOK_KW_CHAR)
    {
        ty = wf_ty_scalar(0u, true);
        q += 2u;
    }
    else if (k == WF_TOK_IDENT && wf_bind_sym_kind(eng->binds[datas[q]]) == WF_SYM_TYPEDEF)
    {
        ty = wf_val_type(eng->binds[datas[q]]);
        td_ex = eng->ident_ty_extra[datas[q]];
        q += 1u;
    }
    else
    {
        ok = false;
    }
    bool top_const = base_const || (td_ex & 8u) != 0u;
    bool ptr_const = (td_ex & 1u) != 0u;
    uint32_t stars = 0u;
    while (ok && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_RESTRICT ||
                  kinds[q] == WF_TOK_KW_VOLATILE))
    {
        if (kinds[q] == WF_TOK_STAR)
        {
            ptr_const = top_const;
            top_const = false;
            ty = wf_ty_ptr(ty, 0u);
            stars += 1u;
        }
        else if (kinds[q] == WF_TOK_KW_CONST)
        {
            top_const = true;
        }
        q += 1u;
    }
    // A prototype may leave the parameter unnamed: its id is then 0, as in the general path.
    const bool named = kinds[q] == WF_TOK_IDENT;
    const uint32_t end = named ? q + 1u : q;
    ok = ok && stars != 0u && (kinds[end] == WF_TOK_COMMA || kinds[end] == WF_TOK_RPAREN);
    if (ok)
    {
        eng->last_ty_extra = (uint8_t)((ptr_const ? 1u : 0u) | (td_ex & 6u) | (top_const ? 8u : 0u));
        *out_ty = (ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(eng, ty) : ty;
        *out_id = named ? datas[q] : 0u;
        *out_next = end;
    }
    return ok;
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_parse_fn_params_cold(
    WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty,
    uint32_t* out_nparams, bool* out_variadic, bool* out_special, bool* out_record_sig, uint32_t* out_p64_mask)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const WfBind* const binds = eng->binds;
    uint32_t* const param_ids = eng->param_ids;
    uint32_t* const param_types = eng->param_types;
    uint32_t* const param_ids_ext = eng->param_ids_ext;
    uint32_t* const param_types_ext = eng->param_types_ext;

    uint32_t nparams = 0u;
    uint32_t p64_mask = 0u;
    bool is_variadic = false;
    bool has_special_param = wf_ty_is_float(base_ty) || wf_ty_is_bool(base_ty) || wf_ty_is_i128(base_ty) || wf_ty_is_ldouble(base_ty) ||
                             ((base_ty & BUSTER_WF_TY_STRUCT) != 0u && (base_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
    bool record_sig = has_special_param;
    for (;;)
    {
        const uint32_t old_pp = p;
        const uint8_t pk0 = kinds[p];
        uint32_t fp_next = 0u;
        uint32_t fp_ty = 0u;
        uint32_t fp_id = 0u;
        if (pk0 == WF_TOK_RPAREN)
        {
            if (nparams == 0u && p + 1u < count && kinds[p + 1u] == WF_TOK_SEMI)
            {
                is_variadic = true;
                record_sig = true;
            }
            p += 1u;
            break;
        }
        const uint8_t pk1 = kinds[p + 1u];
        if (pk0 == WF_TOK_KW_INT && pk1 == WF_TOK_IDENT &&
            (kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))
        {
            if (nparams < BUSTER_WF_MAX_PARAMS)
            {
                const uint32_t pid = datas[p + 1u];
                param_ids_ext[nparams] = pid;
                param_types_ext[nparams] = wf_ty_scalar(2u, false);
                if (nparams < 6u) { param_ids[nparams] = pid; param_types[nparams] = wf_ty_scalar(2u, false); }
                nparams += 1u;
            }
            else
            {
                wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
            }
            p += 2u;
        }
        else if (pk0 == WF_TOK_IDENT && wf_bind_sym_kind(binds[datas[p]]) == WF_SYM_TYPEDEF &&
                 ((pk1 == WF_TOK_STAR && kinds[p + 2u] == WF_TOK_IDENT && (kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN)) ||
                  (pk1 == WF_TOK_IDENT && (kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))))
        {
            uint32_t pty;
            uint32_t pid;
            if (pk1 == WF_TOK_STAR)
            {
                pty = wf_ty_ptr(wf_val_type(binds[datas[p]]), 0u);
                pid = datas[p + 2u];
                p += 3u;
            }
            else
            {
                pty = wf_ty_decay_array(eng, wf_val_type(binds[datas[p]]));
                pid = datas[p + 1u];
                p += 2u;
                const bool is_ptr = (pty & BUSTER_WF_TY_PTR_MASK) != 0u;
                if (!is_ptr && pty != wf_ty_scalar(2u, false))
                {
                    record_sig = true;
                    if (wf_ty_is_float(pty) || wf_ty_is_bool(pty) || wf_ty_is_i128(pty) || wf_ty_is_ldouble(pty) ||
                        (pty & BUSTER_WF_TY_STRUCT) != 0u || wf_ty_size_log2(pty) == 3u)
                    {
                        has_special_param = true;
                    }
                }
            }
            if (nparams < BUSTER_WF_MAX_PARAMS)
            {
                param_ids_ext[nparams] = pid;
                param_types_ext[nparams] = pty;
                if (nparams < 6u)
                {
                    param_ids[nparams] = pid;
                    param_types[nparams] = pty;
                    if (wf_ty_size_log2(pty) == 3u) p64_mask |= UINT32_C(1) << nparams;
                }
                nparams += 1u;
            }
            else
            {
                wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
            }
        }
        else if (pk0 == WF_TOK_KW_VOID && pk1 == WF_TOK_RPAREN) { p += 2u; break; }
        else if (wf_try_ptr_param(eng, kinds, datas, p, &fp_next, &fp_ty, &fp_id))
        {
            // A pointer: never special, no signature record, and 64 bits wide.
            if (nparams < BUSTER_WF_MAX_PARAMS)
            {
                param_ids_ext[nparams] = fp_id;
                param_types_ext[nparams] = fp_ty;
                if (nparams < 6u)
                {
                    param_ids[nparams] = fp_id;
                    param_types[nparams] = fp_ty;
                    if (wf_ty_size_log2(fp_ty) == 3u) p64_mask |= UINT32_C(1) << nparams;
                }
                nparams += 1u;
            }
            else
            {
                wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
            }
            p = fp_next;
        }
        else if (pk0 == WF_TOK_DOT && p + 2u < count && pk1 == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
        {
            is_variadic = true;
            has_special_param = true;
            record_sig = true;
            p += 3u;
            if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
            break;
        }
        else if (p >= count) { break; }
        else
        {
            uint32_t tp = p;
            uint32_t pty = 0u;
            if (wf_parse_type(eng, &tp, count, &pty, NULL, NULL, NULL))
            {
                p = tp;
                uint32_t pid = 0u;
                bool is_ptr_arr = false;
                if (kinds[p] == WF_TOK_LPAREN && p + 1u < count && kinds[p + 1u] == WF_TOK_STAR)
                {
                    const uint8_t pd = tile->paren_depth[p];
                    p += 2u;
                    bool nested_fp = false;
                    uint32_t extra_stars = 0u;
                    while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                         kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                    {
                        if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                        else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                        p += 1u;
                    }
                    if (p < count && kinds[p] == WF_TOK_IDENT) pid = datas[p++];
                    p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p, count, pd);
                    if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                    if (p < count && kinds[p] == WF_TOK_LBRACKET)
                    {
                        is_ptr_arr = true;
                        uint32_t dims[8];
                        uint32_t nd = 0u;
                        while (p < count && kinds[p] == WF_TOK_LBRACKET)
                        {
                            p += 1u;
                            uint32_t d = 1u;
                            if (p < count && kinds[p] != WF_TOK_RBRACKET)
                            {
                                const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                                if (dv > 0) d = (uint32_t)dv;
                            }
                            if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                            if (nd < 8u) dims[nd++] = d;
                        }
                        for (int di = (int)nd - 1; di >= 0; di -= 1) pty = wf_make_array_type_cold(eng, pty, dims[di]);
                        pty = (pty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                    }
                    else
                    {
                        while (p < count && kinds[p] == WF_TOK_LPAREN)
                        {
                            const uint8_t pd2 = tile->paren_depth[p];
                            p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                            if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                        }
                        pty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(pty)) : wf_ty_fnptr(pty);
                        for (uint32_t es = 0u; es < extra_stars; es += 1u) pty = wf_ty_ptr(pty, 0u);
                    }
                }
                else if (kinds[p] == WF_TOK_IDENT)
                {
                    pid = datas[p++];
                }
                if (!is_ptr_arr && kinds[p] == WF_TOK_LBRACKET)
                {
                    uint32_t dims[8];
                    uint32_t nd = 0u;
                    while (p < count && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t d = 0u;
                        if (p < count && kinds[p] != WF_TOK_RBRACKET && kinds[p] != WF_TOK_RPAREN)
                        {
                            const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                            if (dv > 0) d = (uint32_t)dv;
                        }
                        if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        if (nd < 8u) dims[nd++] = d;
                    }
                    for (int di = (int)nd - 1; di >= 0; di -= 1) pty = wf_make_array_type_cold(eng, pty, dims[di]);
                }
                // C17 parameter array-to-pointer decay (covers `int a[N]`, `int a[][4]`, AND `va_list ap`!):
                if ((pty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    pty = wf_ty_decay_array(eng, pty);
                }
                if (p < count && kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
                const bool is_ptr = (pty & BUSTER_WF_TY_PTR_MASK) != 0u;
                if (!is_ptr && pty != wf_ty_scalar(2u, false))
                {
                    record_sig = true;
                }
                if (wf_ty_is_float(pty) || wf_ty_is_bool(pty) || wf_ty_is_i128(pty) || wf_ty_is_ldouble(pty) ||
                    ((pty & BUSTER_WF_TY_STRUCT) != 0u && !is_ptr) ||
                    (!is_ptr && wf_ty_size_log2(pty) == 3u))
                {
                    has_special_param = true;
                }
                if (nparams < BUSTER_WF_MAX_PARAMS)
                {
                    param_ids_ext[nparams] = pid;
                    param_types_ext[nparams] = pty;
                    if (nparams < 6u)
                    {
                        param_ids[nparams] = pid;
                        param_types[nparams] = pty;
                        if (wf_ty_size_log2(pty) == 3u) p64_mask |= UINT32_C(1) << nparams;
                    }
                    nparams += 1u;
                }
                else
                {
                    wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
                }
            }
            else if (pk0 == WF_TOK_IDENT && (pk1 == WF_TOK_COMMA || pk1 == WF_TOK_RPAREN))
            {
                // K&R old-style untyped parameter name `int f(a, b) int a; int b; { ... }`
                if (nparams < BUSTER_WF_MAX_PARAMS)
                {
                    const uint32_t pid = datas[p];
                    param_ids_ext[nparams] = pid;
                    param_types_ext[nparams] = wf_ty_scalar(2u, false);
                    if (nparams < 6u) { param_ids[nparams] = pid; param_types[nparams] = wf_ty_scalar(2u, false); }
                    nparams += 1u;
                }
                else
                {
                    wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
                }
                p += 1u;
            }
            else
            {
                p = tp + 1u;
                continue;
            }
        }
        const uint8_t sep = kinds[p];
        if (sep == WF_TOK_COMMA) { p += 1u; continue; }
        if (sep == WF_TOK_RPAREN) { p += 1u; break; }
        if (p == old_pp && p < count) p += 1u;
    }
    if (nparams > 6u) has_special_param = true;
    *out_nparams = nparams;
    *out_variadic = is_variadic;
    *out_special = has_special_param;
    *out_record_sig = record_sig;
    *out_p64_mask = p64_mask;
    return p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id)
{
    const uint16_t pidx = eng->fn_proto_idx[name_id];
    if (pidx == 0u) return;
    eng->fn_proto_idx[name_id] = 0u;
    const WfLazyProto lp = eng->lazy_protos[pidx];

    const uint32_t saved_undo = eng->undo_count;
    WfBind* const saved_locals = eng->lazy_saved_locals;
    if (__builtin_expect(saved_undo > 0u, 0))
    {
        for (int u = (int)saved_undo - 1; u >= 0; u -= 1)
        {
            const uint32_t uid = eng->undo[u].ident_id;
            saved_locals[u] = eng->binds[uid];
            eng->binds[uid] = eng->undo[u].prev;
        }
        eng->undo_count = 0u;
    }

    uint32_t nparams = 0u;
    uint32_t p64_mask = 0u;
    bool is_variadic = false;
    bool has_special_param = false;
    bool record_sig = false;
    if (lp.tok_len == 0u)
    {
        is_variadic = true;
        has_special_param = true;
        record_sig = true;
    }
    else
    {
        WfTile* const prev_tile = eng->tile;
        const uint32_t prev_lused = eng->lazy_tile_used;
        const uint8_t prev_last_ex = eng->last_ty_extra;
        const uint32_t base = wf_lazy_prepare_tile_slice_cold(eng, lp.tok_off, lp.tok_len);
        if (!eng->failed)
        {
            WfTile* const lt = eng->lazy_tile;
            const uint32_t rp_pos = base + lp.tok_len;
            lt->kind[rp_pos] = WF_TOK_RPAREN;
            lt->paren_depth[rp_pos] = 0u;
            lt->rparen_mask[rp_pos >> 6] |= UINT64_C(1) << (rp_pos & 63u);
            lt->kind[rp_pos + 1u] = WF_TOK_SEMI;
            eng->tile = lt;
            (void)wf_parse_fn_params_cold(eng, base, rp_pos + 2u, lp.ret_type, &nparams, &is_variadic, &has_special_param, &record_sig, &p64_mask);
        }
        eng->last_ty_extra = prev_last_ex;
        eng->tile = prev_tile;
        eng->lazy_tile_used = prev_lused;
    }

    if (__builtin_expect(saved_undo > 0u, 0))
    {
        for (uint32_t u = 0u; u < saved_undo; u += 1u)
        {
            eng->binds[eng->undo[u].ident_id] = saved_locals[u];
        }
        eng->undo_count = saved_undo;
    }

    if (has_special_param || record_sig ||
        (wf_bind_sym_kind(eng->binds[name_id]) == WF_SYM_FUNC && wf_bind_fn_sig(eng->binds[name_id]) != 0u))
    {
        wf_bind_func_sig_cold(eng, name_id, lp.ret_type, nparams, is_variadic);
    }
    else
    {
        wf_set_bind(eng, name_id, wf_bind_func(lp.ret_type, 0u, false, p64_mask));
    }
}

__attribute__((noinline))
static uint32_t wf_lower_tile(WfEngine* eng, bool is_eof)
{
    eng->int_expr_valid = 0u; // Token offsets are valid only until the tile moves.
    eng->int_expr_misses = 0u;
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_FILE_SCOPE);
    if (__builtin_expect(eng->stream_init.active, 0))
    {
        const uint32_t r = wf_stream_init_continue_cold(eng, 0u, is_eof);
        wf_perf_pop(eng, prev_stg);
        return r;
    }

    const WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;

    uint32_t safe_limit = count;
    if (!is_eof && count > 0u)
    {
        safe_limit = 0u;
        for (int w = (int)((count - 1u) >> 6); w >= 0; w -= 1)
        {
            uint64_t bits = tile->top_end_mask[w];
            while (bits != 0u)
            {
                const uint32_t b = 63u - (uint32_t)__builtin_clzll(bits);
                const uint32_t idx = ((uint32_t)w << 6) + b;
                if (kinds[idx] == WF_TOK_SEMI)
                {
                    safe_limit = idx + 1u;
                    w = -1;
                    break;
                }
                if (idx + 1u < count && tile->paren_depth[idx] == 0u)
                {
                    uint32_t mb = idx;
                    while (mb > 0u)
                    {
                        mb -= 1u;
                        if (kinds[mb] == WF_TOK_LBRACE && tile->brace_depth[mb] == 1u) break;
                    }
                    if (kinds[mb] == WF_TOK_LBRACE && tile->brace_depth[mb] == 1u && mb > 0u)
                    {
                        const uint8_t pk = kinds[mb - 1u];
                        bool is_fn_body = (pk == WF_TOK_SEMI);
                        if (pk == WF_TOK_RPAREN)
                        {
                            uint32_t mp = mb - 1u;
                            uint32_t pd = 1u;
                            while (mp > 0u && pd > 0u)
                            {
                                mp -= 1u;
                                if (kinds[mp] == WF_TOK_RPAREN) pd += 1u;
                                else if (kinds[mp] == WF_TOK_LPAREN) pd -= 1u;
                            }
                            is_fn_body = (pd == 0u && mp > 0u &&
                                          (kinds[mp - 1u] == WF_TOK_IDENT || kinds[mp - 1u] == WF_TOK_RPAREN));
                        }
                        if (is_fn_body)
                        {
                            safe_limit = idx + 1u;
                            w = -1;
                            break;
                        }
                    }
                }
                bits &= ~(UINT64_C(1) << b);
            }
        }
        if (safe_limit == 0u)
        {
            uint32_t sp_pos = 0u;
            if (count >= 16384u)
            {
                sp_pos = wf_try_begin_stream_init_cold(eng, count);
            }
            wf_perf_pop(eng, prev_stg);
            return sp_pos;
        }
    }

    uint32_t* const param_types = eng->param_types;
    uint32_t* const param_ids_ext = eng->param_ids_ext;
    uint32_t* const param_types_ext = eng->param_types_ext;
    const WfBind* const binds = eng->binds;
    uint32_t p = 0u;
    while (p < safe_limit)
    {
        const uint8_t k0 = kinds[p];
        if (k0 == WF_TOK_SEMI) { p += 1u; continue; }
        if (__builtin_expect(k0 == WF_TOK_KW_STATIC_ASSERT, 0))
        {
            p = wf_next_bit(tile->semi_mask, p, count);
            if (p < count) p += 1u;
            continue;
        }
        if (__builtin_expect(k0 == WF_TOK_PRAGMA_PACK, 0))
        {
            wf_apply_pragma_pack(eng, datas[p++]);
            continue;
        }
        if (__builtin_expect(k0 == WF_TOK_KW_EXTENSION, 0))
        {
            p += 1u;
            continue;
        }

        uint32_t base_ty = wf_ty_scalar(2u, false);
        uint32_t spec_ty = base_ty;
        uint32_t decl_flags = 0u;
        bool ret_fnptr = false;
        uint32_t name_id = 0u;
        eng->decl_is_weak = false;
        eng->decl_is_inline = false;
        eng->decl_is_gnu_inline = false;
        eng->decl_is_tls = false;
        eng->decl_vec_size = 0u;
        eng->decl_attr_align = 0u;
        eng->decl_alias_target_id = 0u;
        // tile->kind has BUSTER_WF_TILE_PAD (64) zero bytes after count -> lookahead is always in-bounds!
        const uint8_t k1 = kinds[p + 1u];
        if (((uint32_t)(k0 - WF_TOK_KW_VOID) <= 4u || k0 == WF_TOK_KW_DOUBLE || k0 == WF_TOK_KW_FLOAT) &&
            (k1 == WF_TOK_IDENT || (k1 == WF_TOK_STAR && kinds[p + 2u] == WF_TOK_IDENT)))
        {
            static const uint32_t wf_lt_prim5[5] = {
                BUSTER_WF_TY_VOID, 0u, 1u, 2u, 3u,
            };
            spec_ty = (k0 <= WF_TOK_KW_LONG) ? wf_lt_prim5[k0 - WF_TOK_KW_VOID]
                                             : (k0 == WF_TOK_KW_DOUBLE ? wf_ty_float(true) : wf_ty_float(false));
            if (k1 == WF_TOK_STAR)
            {
                base_ty = wf_ty_ptr(spec_ty, 0u);
                name_id = datas[p + 2u];
                p += 3u;
            }
            else
            {
                base_ty = spec_ty;
                name_id = datas[p + 1u];
                p += 2u;
            }
            eng->last_ty_extra = 0u;
            eng->ident_ty_extra[name_id] = 0u;
        }
        else if (__builtin_expect(k0 == WF_TOK_KW_STATIC && k1 == WF_TOK_KW_INT && kinds[p + 2u] == WF_TOK_IDENT, 0))
        {
            decl_flags = 1u;
            p += 2u;
            name_id = datas[p++];
            eng->last_ty_extra = 0u;
            eng->ident_ty_extra[name_id] = 0u;
        }
        else if (__builtin_expect(k0 == WF_TOK_KW_STATIC && k1 == WF_TOK_KW_VOID && kinds[p + 2u] == WF_TOK_IDENT, 0))
        {
            decl_flags = 1u;
            base_ty = wf_ty_void();
            spec_ty = base_ty;
            p += 2u;
            name_id = datas[p++];
            eng->last_ty_extra = 0u;
            eng->ident_ty_extra[name_id] = 0u;
        }
        else if (k0 == WF_TOK_KW_STATIC && k1 == WF_TOK_IDENT &&
                 (kinds[p + 2u] == WF_TOK_IDENT || (kinds[p + 2u] == WF_TOK_STAR && kinds[p + 3u] == WF_TOK_IDENT)) &&
                 wf_bind_sym_kind(binds[datas[p + 1u]]) == WF_SYM_TYPEDEF)
        {
            const uint32_t tdid = datas[p + 1u];
            const uint8_t tdex = eng->ident_ty_extra[tdid];
            decl_flags = 1u;
            spec_ty = wf_val_type(binds[tdid]);
            if (kinds[p + 2u] == WF_TOK_STAR)
            {
                base_ty = wf_ty_ptr(spec_ty, 0u);
                name_id = datas[p + 3u];
                p += 4u;
                wf_set_ty_extra(eng, name_id, (uint8_t)((tdex & 6u) | ((tdex & 8u) != 0u ? 1u : 0u)));
            }
            else
            {
                base_ty = spec_ty;
                name_id = datas[p + 2u];
                p += 3u;
                wf_set_ty_extra(eng, name_id, tdex);
            }
            eng->last_ty_extra = tdex;
        }
        else if (k0 == WF_TOK_IDENT &&
                 (k1 == WF_TOK_IDENT || (k1 == WF_TOK_STAR && kinds[p + 2u] == WF_TOK_IDENT)) &&
                 wf_bind_sym_kind(binds[datas[p]]) == WF_SYM_TYPEDEF)
        {
            const uint32_t tdid = datas[p];
            const uint8_t tdex = eng->ident_ty_extra[tdid];
            spec_ty = wf_val_type(binds[tdid]);
            if (k1 == WF_TOK_STAR)
            {
                base_ty = wf_ty_ptr(spec_ty, 0u);
                name_id = datas[p + 2u];
                p += 3u;
                wf_set_ty_extra(eng, name_id, (uint8_t)((tdex & 6u) | ((tdex & 8u) != 0u ? 1u : 0u)));
            }
            else
            {
                base_ty = spec_ty;
                name_id = datas[p + 1u];
                p += 2u;
                wf_set_ty_extra(eng, name_id, tdex);
            }
            eng->last_ty_extra = tdex;
        }
        else if (k0 == WF_TOK_KW_TYPEDEF && (k1 == WF_TOK_KW_STRUCT || k1 == WF_TOK_KW_UNION) &&
                 kinds[p + 2u] == WF_TOK_IDENT && kinds[p + 3u] == WF_TOK_IDENT && kinds[p + 4u] == WF_TOK_SEMI)
        {
            const uint32_t tid = datas[p + 2u];
            const uint32_t nid = datas[p + 3u];
            uint32_t sid = eng->tag_struct_id[tid];
            if (sid == 0u)
            {
                if (__builtin_expect(eng->struct_count + 1u < BUSTER_WF_MAX_STRUCTS, 1))
                {
                    sid = ++eng->struct_count;
                    wf_set_tag_struct_id(eng, tid, sid);
                    eng->structs[sid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false, .has_lazy = false };
                }
                else
                {
                    wf_fail_cold(eng, "struct table capacity exceeded");
                }
            }
            const uint32_t sty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            wf_set_bind(eng, nid, wf_bind_sym(WF_SYM_TYPEDEF, sty));
            eng->ident_ty_extra[nid] = 0u;
#if BUSTER_WF_ENABLE_TRACE
            if (__builtin_expect(eng->census != NULL, 0)) eng->census->fs_typedef_decl += 1u;
#endif
            p += 5u;
            continue;
        }
        else if (k0 == WF_TOK_KW_STATIC && k1 == WF_TOK_KW_CONST && kinds[p + 2u] == WF_TOK_KW_CHAR &&
                 kinds[p + 3u] == WF_TOK_STAR && kinds[p + 4u] == WF_TOK_IDENT)
        {
            decl_flags = 1u;
            spec_ty = wf_ty_scalar(0u, false);
            base_ty = wf_ty_ptr(spec_ty, 0u);
            name_id = datas[p + 4u];
            p += 5u;
            eng->last_ty_extra = 8u;
            wf_set_ty_extra(eng, name_id, 1u);
        }
        else if (k0 == WF_TOK_KW_CONST && (k1 == WF_TOK_KW_CHAR || k1 == WF_TOK_KW_VOID) &&
                 kinds[p + 2u] == WF_TOK_STAR && kinds[p + 3u] == WF_TOK_IDENT)
        {
            spec_ty = (k1 == WF_TOK_KW_CHAR) ? wf_ty_scalar(0u, false) : wf_ty_void();
            base_ty = wf_ty_ptr(spec_ty, 0u);
            name_id = datas[p + 3u];
            p += 4u;
            eng->last_ty_extra = 8u;
            wf_set_ty_extra(eng, name_id, 1u);
        }
        else if (k0 == WF_TOK_KW_STATIC && k1 == WF_TOK_KW_VOID &&
                 kinds[p + 2u] == WF_TOK_STAR && kinds[p + 3u] == WF_TOK_IDENT)
        {
            decl_flags = 1u;
            spec_ty = wf_ty_void();
            base_ty = wf_ty_ptr(spec_ty, 0u);
            name_id = datas[p + 3u];
            p += 4u;
            eng->last_ty_extra = 0u;
            eng->ident_ty_extra[name_id] = 0u;
        }
        else if (k0 == WF_TOK_KW_EXTERN && (k1 == WF_TOK_KW_INT || k1 == WF_TOK_KW_VOID) && kinds[p + 2u] == WF_TOK_IDENT)
        {
            decl_flags = 2u;
            base_ty = (k1 == WF_TOK_KW_VOID) ? wf_ty_void() : wf_ty_scalar(2u, false);
            spec_ty = base_ty;
            name_id = datas[p + 2u];
            p += 3u;
            eng->last_ty_extra = 0u;
            eng->ident_ty_extra[name_id] = 0u;
        }
        else
        {
            uint32_t tp = p;
            uint32_t pt_spec = 0u;
            bool pt_st = false, pt_ex = false, pt_td = false;
            if (!wf_parse_type_spec(eng, &tp, count, &pt_spec, &pt_st, &pt_ex, &pt_td))
            {
                p = tp + 1u;
                continue;
            }
            const bool pt_inl = eng->decl_is_inline;
            const bool pt_gnu_inl = eng->decl_is_gnu_inline;
            const bool pt_tls = eng->decl_is_tls;
            const uint8_t pt_base_ex = eng->last_ty_extra;
            p = tp;
            if (kinds[p] == WF_TOK_SEMI) { p += 1u; continue; }
            if (__builtin_expect(pt_td, 0))
            {
                p = wf_lower_typedef_cold(eng, p, count, pt_spec);
                continue;
            }
            uint32_t pt_ty = pt_spec;
            bool top_c = (pt_base_ex & 8u) != 0u;
            bool ptr_c = (pt_base_ex & 1u) != 0u;
            while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                 kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE) { wf_skip_attr_cold(eng, &p, count, NULL); continue; }
                if (kinds[p] == WF_TOK_STAR) { ptr_c = top_c; top_c = false; pt_ty = wf_ty_ptr(pt_ty, 0u); }
                else if (kinds[p] == WF_TOK_KW_CONST) top_c = true;
                p += 1u;
            }
            const uint8_t pt_decl_ex = (uint8_t)((pt_base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
            if (kinds[p] == WF_TOK_LPAREN && p + 1u < count && kinds[p + 1u] == WF_TOK_STAR)
            {
                const uint8_t outer_pd = tile->paren_depth[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                     kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[p] == WF_TOK_LPAREN) nested_fp = true;
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp) extra_stars += 1u;
                    p += 1u;
                }
                if (p < count && kinds[p] == WF_TOK_IDENT)
                {
                    const uint32_t fp_id = datas[p++];
                    if (!nested_fp && extra_stars == 0u && p < count && kinds[p] == WF_TOK_LPAREN)
                    {
                        // Function returning function pointer: `T (*fn(params))(ret_params) { ... }`!
                        name_id = fp_id;
                        base_ty = wf_ty_fnptr(pt_ty);
                        spec_ty = pt_spec;
                        decl_flags = (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_inl ? 4u : 0u) | ((pt_gnu_inl || eng->decl_is_gnu_inline) ? 8u : 0u);
                        ret_fnptr = true;
                        goto wf_parse_fn_decl;
                    }
                    uint32_t inner_dims[8];
                    uint32_t inner_nd = 0u;
                    while (p < count && kinds[p] == WF_TOK_LBRACKET)
                    {
                        p += 1u;
                        uint32_t d = 0u;
                        if (p < count && kinds[p] != WF_TOK_RBRACKET)
                        {
                            const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                            if (dv > 0) d = (uint32_t)dv;
                        }
                        if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                        if (inner_nd < 8u) inner_dims[inner_nd++] = d;
                    }
                    p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p, count, outer_pd);
                    if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                    uint32_t fp_ty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(pt_ty)) : wf_ty_fnptr(pt_ty);
                    if (p < count && kinds[p] == WF_TOK_LBRACKET)
                    {
                        uint32_t dims[8];
                        uint32_t nd = 0u;
                        while (p < count && kinds[p] == WF_TOK_LBRACKET)
                        {
                            p += 1u;
                            uint32_t d = 1u;
                            if (p < count && kinds[p] != WF_TOK_RBRACKET)
                            {
                                const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                                if (dv > 0) d = (uint32_t)dv;
                            }
                            if (p < count && kinds[p] == WF_TOK_RBRACKET) p += 1u;
                            if (nd < 8u) dims[nd++] = d;
                        }
                        fp_ty = pt_ty;
                        for (int di = (int)nd - 1; di >= 0; di -= 1) fp_ty = wf_make_array_type_cold(eng, fp_ty, dims[di]);
                        fp_ty = (fp_ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                    }
                    else
                    {
                        while (p < count && kinds[p] == WF_TOK_LPAREN)
                        {
                            const uint8_t pd2 = tile->paren_depth[p];
                            p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                            if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                        }
                        for (uint32_t es = 0u; es < extra_stars; es += 1u) fp_ty = wf_ty_ptr(fp_ty, 0u);
                    }
                    for (int di = (int)inner_nd - 1; di >= 0; di -= 1)
                    {
                        fp_ty = wf_make_array_type_cold(eng, fp_ty, inner_dims[di]);
                    }
                    eng->last_ty_extra = pt_base_ex;
                    wf_set_ty_extra(eng, fp_id, pt_decl_ex);
                    p = wf_lower_global_decl_slow(eng, p, count, fp_id, fp_ty, pt_spec, (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_tls ? 16u : 0u));
                    continue;
                }
            }
            uint32_t decl_parens = 0u;
            if (__builtin_expect(kinds[p] == WF_TOK_LPAREN, 0))
            {
                uint32_t dp = p;
                while (dp < count && kinds[dp] == WF_TOK_LPAREN) { dp += 1u; decl_parens += 1u; }
                if (dp < count && kinds[dp] == WF_TOK_IDENT)
                {
                    uint32_t rp = dp + 1u;
                    uint32_t rem = decl_parens;
                    while (rem > 0u && rp < count && kinds[rp] == WF_TOK_RPAREN) { rp += 1u; rem -= 1u; }
                    if (rem == 0u) p = dp;
                    else decl_parens = 0u;
                }
                else
                {
                    decl_parens = 0u;
                }
            }
            if (kinds[p] != WF_TOK_IDENT)
            {
                p = wf_next_bit(tile->semi_mask, p, count);
                if (p < count) p += 1u;
                continue;
            }
            base_ty = pt_ty;
            spec_ty = pt_spec;
            decl_flags = (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_inl ? 4u : 0u) | ((pt_gnu_inl || eng->decl_is_gnu_inline) ? 8u : 0u) | (pt_tls ? 16u : 0u);
            name_id = datas[p++];
            p += decl_parens;
            eng->last_ty_extra = pt_base_ex;
            wf_set_ty_extra(eng, name_id, pt_decl_ex);
        }

    wf_parse_fn_decl:
        if (__builtin_expect(kinds[p] == WF_TOK_LPAREN, 1))
        {
            // M2.5b: Keep file-scope function prototypes as compact token slices until first call!
            if (__builtin_expect(!ret_fnptr && eng->undo_count == 0u && tile != eng->lazy_tile, 1))
            {
                const uint32_t rp = wf_find_rparen_p0(tile, p + 1u, count, tile->paren_depth[p]);
                if (__builtin_expect(rp < count && kinds[rp] == WF_TOK_RPAREN, 1))
                {
                    uint32_t peek = rp + 1u;
                    bool has_trailing_meta = false;
                    while (peek < count && (kinds[peek] == WF_TOK_KW_ATTRIBUTE || kinds[peek] == WF_TOK_KW_ASM || kinds[peek] == WF_TOK_KW_EXTENSION))
                    {
                        has_trailing_meta = true;
                        peek += 1u;
                        if (peek < count && kinds[peek] == WF_TOK_LPAREN)
                        {
                            peek = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, peek + 1u, count, tile->paren_depth[peek]);
                            if (peek < count && kinds[peek] == WF_TOK_RPAREN) peek += 1u;
                        }
                    }
                    if (peek < count && kinds[peek] == WF_TOK_SEMI)
                    {
                        const uint32_t ps = p + 1u;
                        const uint32_t plen = rp - ps;
                        bool has_brace_or_str = false;
                        __m512i vk_first = _mm512_setzero_si512();
                        if (plen > 0u)
                        {
                            const __m512i v_lb = _mm512_set1_epi8((char)WF_TOK_LBRACE);
                            const __m512i v_str = _mm512_set1_epi8((char)WF_TOK_STR);
                            if (__builtin_expect(plen <= 64u, 1))
                            {
                                const __mmask64 rm = plen == 64u ? ~(__mmask64)0 : ((UINT64_C(1) << plen) - 1u);
                                vk_first = _mm512_loadu_si512((const void*)(kinds + ps));
                                has_brace_or_str = ((uint64_t)(_mm512_mask_cmpeq_epi8_mask(rm, vk_first, v_lb) |
                                                               _mm512_mask_cmpeq_epi8_mask(rm, vk_first, v_str)) != 0u);
                            }
                            else
                            {
                                for (uint32_t si = 0u; si < plen; si += 64u)
                                {
                                    const uint32_t rem = plen - si;
                                    const __mmask64 rm = rem >= 64u ? ~(__mmask64)0 : ((UINT64_C(1) << rem) - 1u);
                                    const __m512i vk = _mm512_loadu_si512((const void*)(kinds + ps + si));
                                    if ((uint64_t)(_mm512_mask_cmpeq_epi8_mask(rm, vk, v_lb) |
                                                   _mm512_mask_cmpeq_epi8_mask(rm, vk, v_str)) != 0u)
                                    {
                                        has_brace_or_str = true;
                                        break;
                                    }
                                }
                            }
                        }
                        if (__builtin_expect(!has_brace_or_str, 1))
                        {
                            if (__builtin_expect(has_trailing_meta, 0))
                            {
                                uint32_t mp = rp + 1u;
                                while (mp < peek)
                                {
                                    if (kinds[mp] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &mp, peek, NULL);
                                    else if (kinds[mp] == WF_TOK_KW_ASM) wf_parse_asm_rename_cold(eng, &mp, peek, name_id);
                                    else mp += 1u;
                                }
                            }
                            const WfBind prev_b = eng->binds[name_id];
                            const bool already_final =
                                (wf_bind_sym_kind(prev_b) == WF_SYM_FUNC && eng->fn_proto_idx[name_id] == 0u &&
                                 (eng->ident_sym_idx[name_id] != 0u || wf_bind_fn_sig(prev_b) != 0u || (prev_b >> 49) != 0u));
                            bool deferred_ok = already_final;
                            if (!already_final)
                            {
                                const bool ret_special = wf_ty_is_float(base_ty) || wf_ty_is_bool(base_ty) ||
                                                         wf_ty_is_i128(base_ty) || wf_ty_is_ldouble(base_ty) ||
                                                         ((base_ty & BUSTER_WF_TY_STRUCT) != 0u && (base_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
                                if (plen == 1u && kinds[ps] == WF_TOK_KW_VOID && !ret_special)
                                {
                                    eng->fn_proto_idx[name_id] = 0u;
                                    if (wf_bind_sym_kind(prev_b) != WF_SYM_FUNC || ((prev_b >> 32) & 1u) != 0u)
                                    {
                                        wf_set_bind(eng, name_id, wf_bind_sym(WF_SYM_FUNC, base_ty));
                                    }
                                    deferred_ok = true;
                                }
                                else if (eng->lazy_proto_count + 1u < BUSTER_WF_MAX_FN_SIGS &&
                                         eng->lazy_tok_used + plen <= eng->lazy_tok_cap)
                                {
                                    const uint32_t off = eng->lazy_tok_used;
                                    eng->lazy_tok_used = off + plen;
                                    if (plen > 0u)
                                    {
                                        if (__builtin_expect(plen <= 16u && off + 16u <= eng->lazy_tok_cap, 1))
                                        {
                                            _mm_storeu_si128((__m128i*)(eng->lazy_tok_k + off), _mm512_castsi512_si128(vk_first));
                                            _mm512_storeu_si512((void*)(eng->lazy_tok_d + off), _mm512_loadu_si512((const void*)(datas + ps)));
                                        }
                                        else if (__builtin_expect(plen <= 64u && off + 64u <= eng->lazy_tok_cap, 1))
                                        {
                                            _mm512_storeu_si512((void*)(eng->lazy_tok_k + off), vk_first);
                                            uint32_t ci = 0u;
                                            do
                                            {
                                                _mm512_storeu_si512((void*)(eng->lazy_tok_d + off + ci),
                                                                    _mm512_loadu_si512((const void*)(datas + ps + ci)));
                                                ci += 16u;
                                            }
                                            while (ci < plen);
                                        }
                                        else
                                        {
                                            memcpy(eng->lazy_tok_k + off, kinds + ps, plen);
                                            memcpy(eng->lazy_tok_d + off, datas + ps, (size_t)plen * sizeof(uint32_t));
                                        }
                                    }
                                    const uint32_t pidx = ++eng->lazy_proto_count;
                                    eng->lazy_protos[pidx] = (WfLazyProto){ .tok_off = off, .tok_len = plen, .ret_type = base_ty, .name_id = name_id };
                                    eng->fn_proto_idx[name_id] = (uint16_t)pidx;
                                    wf_set_bind(eng, name_id, wf_bind_func(base_ty, 0u, true, 0u));
                                    deferred_ok = true;
                                }
                            }
                            if (__builtin_expect(deferred_ok, 1))
                            {
#if BUSTER_WF_ENABLE_TRACE
                                if (__builtin_expect(eng->census != NULL, 0)) eng->census->fs_fn_decl += 1u;
#endif
                                if (__builtin_expect(eng->decl_alias_target_id != 0u, 0))
                                {
                                    if (eng->sym_alias_count < BUSTER_WF_MAX_SYM_ALIASES)
                                    {
                                        const uint8_t abind = (decl_flags & 1u) != 0u ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
                                        eng->sym_aliases[eng->sym_alias_count++] = (WfSymAlias){
                                            .alias_id = name_id,
                                            .target_id = eng->decl_alias_target_id,
                                            .bind = abind,
                                        };
                                    }
                                    else
                                    {
                                        wf_fail_cold(eng, "symbol alias table capacity exceeded");
                                    }
                                    eng->decl_alias_target_id = 0u;
                                }
                                if (__builtin_expect(eng->ident_asm_off[name_id] != 0u && eng->ident_sym_idx[name_id] != 0u, 0))
                                {
                                    eng->syms[eng->ident_sym_idx[name_id]].name_off = eng->ident_asm_off[name_id];
                                }
                                p = peek + 1u;
                                continue;
                            }
                        }
                    }
                }
            }

            uint32_t nparams = 0u;
            uint32_t p64_mask = 0u;
            bool is_variadic = false;
            bool has_special_param = false;
            bool record_sig = false;
            p = wf_parse_fn_params_cold(eng, p + 1u, count, base_ty, &nparams, &is_variadic, &has_special_param, &record_sig, &p64_mask);
            if (ret_fnptr)
            {
                if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = tile->paren_depth[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN) p += 1u;
                }
            }

            // Trailing function attributes, asm symbol renames (`extern FILE *fopen(...) __asm__("fopen64");`), or K&R param decls:
            while (p < count && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM || kinds[p] == WF_TOK_KW_EXTENSION))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE) wf_skip_attr_cold(eng, &p, count, NULL);
                else if (kinds[p] == WF_TOK_KW_ASM) wf_parse_asm_rename_cold(eng, &p, count, name_id);
                else p += 1u;
            }
            if (__builtin_expect(kinds[p] != WF_TOK_LBRACE && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_COMMA &&
                                 wf_can_start_type(eng, kinds[p], datas[p]), 0))
            {
                // K&R parameter declarations before `{`
                while (p < count && kinds[p] != WF_TOK_LBRACE && kinds[p] != WF_TOK_SEMI)
                {
                    const uint32_t old_kp = p;
                    uint32_t kty = 0u;
                    if (wf_parse_type_spec(eng, &p, count, &kty, NULL, NULL, NULL))
                    {
                        const uint32_t ksemi = wf_next_bit(tile->semi_mask, p, count);
                        while (p < ksemi)
                        {
                            uint32_t dty = kty;
                            while (p < ksemi && kinds[p] == WF_TOK_STAR) { dty = wf_ty_ptr(dty, 0u); p += 1u; }
                            if (p < ksemi && kinds[p] == WF_TOK_IDENT)
                            {
                                const uint32_t kid = datas[p++];
                                for (uint32_t a = 0u; a < nparams; a += 1u)
                                {
                                    if (param_ids_ext[a] == kid)
                                    {
                                        param_types_ext[a] = dty;
                                        if (a < 6u) param_types[a] = dty;
                                        has_special_param = true;
                                        record_sig = true;
                                    }
                                }
                            }
                            if (p < ksemi && kinds[p] == WF_TOK_COMMA) p += 1u;
                            else break;
                        }
                        p = ksemi < count ? ksemi + 1u : count;
                    }
                    if (p == old_kp) p += 1u;
                }
            }

            const WfBind prev_fb = eng->binds[name_id];
            eng->fn_proto_idx[name_id] = 0u;
            if (__builtin_expect(has_special_param || record_sig ||
                                 (wf_bind_sym_kind(prev_fb) == WF_SYM_FUNC && wf_bind_fn_sig(prev_fb) != 0u), 0))
            {
                wf_bind_func_sig_cold(eng, name_id, base_ty, nparams, is_variadic);
            }
            else
            {
                wf_set_bind(eng, name_id, wf_bind_func(base_ty, 0u, false, p64_mask));
            }

            if (__builtin_expect(kinds[p] == WF_TOK_LBRACE, 1))
            {
#if BUSTER_WF_ENABLE_TRACE
                if (__builtin_expect(eng->census != NULL, 0)) eng->census->fs_fn_def += 1u;
#endif
                const uint32_t body_start = p;
                const uint32_t body_end = wf_next_bit_long(tile->rbrace_b0_mask, p + 1u, count);
                p = body_end < count ? body_end + 1u : count;
                const uint32_t fn_flags = (nparams << 2) | (has_special_param ? 2u : 0u) | (decl_flags & 1u);
                const bool defer_inline = !eng->emitting_deferred && (decl_flags & 4u) != 0u &&
                                          ((decl_flags & 1u) != 0u || (decl_flags & 8u) != 0u || eng->decl_is_gnu_inline);
                if (__builtin_expect(defer_inline && wf_defer_static_inline_cold(eng, name_id, base_ty, fn_flags | 1u, nparams, is_variadic, body_start, body_end), 0))
                {
                    continue;
                }
                eng->fn_is_variadic = is_variadic;
                wf_lower_function(eng, name_id, base_ty, fn_flags, body_start, body_end);
                eng->fn_is_variadic = false;
            }
            else
            {
#if BUSTER_WF_ENABLE_TRACE
                if (__builtin_expect(eng->census != NULL, 0)) eng->census->fs_fn_decl += 1u;
#endif
                if (eng->decl_alias_target_id != 0u)
                {
                    if (eng->sym_alias_count < BUSTER_WF_MAX_SYM_ALIASES)
                    {
                        const uint8_t abind = (decl_flags & 1u) != 0u ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
                        eng->sym_aliases[eng->sym_alias_count++] = (WfSymAlias){
                            .alias_id = name_id,
                            .target_id = eng->decl_alias_target_id,
                            .bind = abind,
                        };
                    }
                    else
                    {
                        wf_fail_cold(eng, "symbol alias table capacity exceeded");
                    }
                    eng->decl_alias_target_id = 0u;
                }
                if (eng->ident_asm_off[name_id] != 0u && eng->ident_sym_idx[name_id] != 0u)
                {
                    eng->syms[eng->ident_sym_idx[name_id]].name_off = eng->ident_asm_off[name_id];
                }
                if (kinds[p] == WF_TOK_SEMI) p += 1u;
                else if (kinds[p] == WF_TOK_COMMA)
                {
                    p = wf_next_bit(tile->semi_mask, p, count);
                    if (p < count) p += 1u;
                }
            }
            continue;
        }

#if BUSTER_WF_ENABLE_TRACE
        if (__builtin_expect(eng->census != NULL, 0))
        {
            if ((decl_flags & 2u) != 0u) eng->census->fs_var_decl += 1u;
            else eng->census->fs_var_def += 1u;
        }
#endif
        if (__builtin_expect(base_ty != spec_ty, 0))
        {
            p = wf_lower_global_decl_slow(eng, p, count, name_id, base_ty, spec_ty, decl_flags);
        }
        else
        {
            p = wf_lower_global_decl(eng, p, count, name_id, base_ty, decl_flags);
        }
    }

    if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
    {
        wf_flush_and_patch_tile(eng);
    }

    wf_perf_pop(eng, prev_stg);
    return p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_referenced_inlines_cold(WfEngine* eng)
{
    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
    if (defs == NULL || eng->inl_def_count == 0u) return;

    // Ensure alias targets of deferred static inline functions are treated as referenced.
    for (uint32_t ai = 0u; ai < eng->sym_alias_count; ai += 1u)
    {
        const uint32_t tid = eng->sym_aliases[ai].target_id;
        if (tid != 0u && eng->ident_sym_idx[tid] == 0u)
        {
            for (uint32_t di = 0u; di < eng->inl_def_count; di += 1u)
            {
                if (defs[di].name_id == tid)
                {
                    if (eng->sym_count < BUSTER_WF_MAX_SYMS)
                    {
                        const uint32_t sym_idx = eng->sym_count++;
                        eng->syms[sym_idx] = (WfObjSym){
                            .name_off = eng->ident_asm_off[tid] != 0u ? eng->ident_asm_off[tid] : eng->ident_str_off[tid],
                            .value = 0u,
                            .size = 0u,
                            .shndx = 0u,
                            .bind = STB_LOCAL,
                            .type = STT_FUNC,
                        };
                        eng->local_sym_count += 1u;
                        wf_set_ident_sym_idx(eng, tid, sym_idx);
                    }
                    else
                    {
                        wf_fail_cold(eng, "symbol table capacity exceeded");
                    }
                    break;
                }
            }
        }
    }

    WfTile* const tile = eng->tile;
    eng->emitting_deferred = true;
    bool progress = true;
    while (progress && !eng->failed)
    {
        progress = false;
        for (uint32_t di = 0u; di < eng->inl_def_count && !eng->failed; di += 1u)
        {
            WfDeferredInline* const d = &defs[di];
            if (d->emitted) continue;
            const uint32_t sid = eng->ident_sym_idx[d->name_id];
            if (sid == 0u || eng->syms[sid].shndx != 0u) continue;
            d->emitted = true;
            progress = true;
            if (d->tok_count > BUSTER_WF_TILE_MAX - 64u)
            {
                wf_fail_cold(eng, "deferred inline function exceeds tile capacity");
                break;
            }
            memcpy(tile->kind, eng->inl_kind + d->tok_off, d->tok_count);
            memcpy(tile->data, eng->inl_data + d->tok_off, (size_t)d->tok_count * sizeof(uint32_t));
            memset(tile->kind + d->tok_count, 0, BUSTER_WF_TILE_PAD);
            tile->count = d->tok_count;
            eng->carry_brace = 0u;
            eng->carry_paren = 0u;
            wf_structure_tile(eng);
            for (uint32_t a = 0u; a < d->nparams && a < BUSTER_WF_MAX_PARAMS; a += 1u)
            {
                const uint32_t pid = eng->inl_param_ids[d->param_off + a];
                const uint32_t pty = eng->inl_param_types[d->param_off + a];
                eng->param_ids_ext[a] = pid;
                eng->param_types_ext[a] = pty;
                if (a < 6u) { eng->param_ids[a] = pid; eng->param_types[a] = pty; }
            }
            eng->fn_is_variadic = d->is_variadic;
            wf_lower_function(eng, d->name_id, d->ret_ty, d->fn_flags, 0u, d->tok_count - 1u);
            eng->fn_is_variadic = false;
            if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
            {
                wf_flush_and_patch_tile(eng);
            }
        }
    }
    eng->emitting_deferred = false;
}

#endif
