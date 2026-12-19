// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stages 3 & 4 V6: 64-Wide Structuring (with exact unary_amp_mask), Single-Register 64-bit WfVal,
// Inlined Hot 32-bit ALU Emission, Jump-Table-Free Dispatch, and pdepth-Keyed 1-Pass Operator Stack.
// (9700X A/B proof vs 32-lane RMQ-NSV: -18.2% cycles, 4.63 vs 3.95 IPC, -12.8% branch misses.)
#pragma once

#include <buster/compiler/c_wavefront_base.h>
#include <buster/compiler/c_wavefront_encode.c>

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
static const uint8_t wf_callee_regs[8] = {
    WF_REG_RBX,
    WF_REG_R13,
    WF_REG_R14,
    WF_REG_R15,
};
#else
#define BUSTER_WF_MAX_CALLEE 5u
static const uint8_t wf_callee_regs[8] = {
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

// 256-byte single-lookup token role table for branch-minimal Pratt lowering:
//   bit 0 (0x01): POSTFIX (-> . [ ( ++ --)
//   bit 1 (0x02): BINOP (ASSIGN..PERCENT)
//   bit 2 (0x04): UNARY (+ - * & ! ~ ++ --)
//   bit 3 (0x08): FAST_DECL_KW (void char short int long unsigned float double const)
#define BUSTER_WF_ROLE_POSTFIX    0x01u
#define BUSTER_WF_ROLE_BINOP      0x02u
#define BUSTER_WF_ROLE_UNARY      0x04u
#define BUSTER_WF_ROLE_DECL_KW    0x08u
#define BUSTER_WF_ROLE_TYPE_START 0x10u
#define BUSTER_WF_ROLE_AFTER_TDEF 0x20u
#define BUSTER_WF_ROLE_DECL_AFTER 0x40u

static const uint8_t wf_role_lut[256] __attribute__((aligned(64))) = {
    [WF_TOK_LPAREN]      = BUSTER_WF_ROLE_POSTFIX | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_RPAREN]      = BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_LBRACKET]    = BUSTER_WF_ROLE_POSTFIX | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_SEMI]        = BUSTER_WF_ROLE_DECL_AFTER,
    [WF_TOK_COMMA]       = BUSTER_WF_ROLE_DECL_AFTER,
    [WF_TOK_DOT]         = BUSTER_WF_ROLE_POSTFIX,
    [WF_TOK_ARROW]       = BUSTER_WF_ROLE_POSTFIX,
    [WF_TOK_BITNOT]      = BUSTER_WF_ROLE_UNARY,
    [WF_TOK_ASSIGN]      = BUSTER_WF_ROLE_BINOP | BUSTER_WF_ROLE_DECL_AFTER,
    [WF_TOK_ADD_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_SUB_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_MUL_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_DIV_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_MOD_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_AND_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_OR_ASSIGN]   = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_XOR_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_SHL_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_SHR_ASSIGN]  = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_LOR]         = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_LAND]        = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_BITOR]       = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_BITXOR]      = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_AMP]         = BUSTER_WF_ROLE_BINOP | BUSTER_WF_ROLE_UNARY,
    [WF_TOK_EQ]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_NE]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_LT]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_LE]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_GT]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_GE]          = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_SHL]         = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_SHR]         = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_PLUS]        = BUSTER_WF_ROLE_BINOP | BUSTER_WF_ROLE_UNARY,
    [WF_TOK_MINUS]       = BUSTER_WF_ROLE_BINOP | BUSTER_WF_ROLE_UNARY,
    [WF_TOK_STAR]        = BUSTER_WF_ROLE_BINOP | BUSTER_WF_ROLE_UNARY | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_SLASH]       = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_PERCENT]     = BUSTER_WF_ROLE_BINOP,
    [WF_TOK_LNOT]        = BUSTER_WF_ROLE_UNARY,
    [WF_TOK_DEC]         = BUSTER_WF_ROLE_POSTFIX | BUSTER_WF_ROLE_UNARY,
    [WF_TOK_INC]         = BUSTER_WF_ROLE_POSTFIX | BUSTER_WF_ROLE_UNARY,
    [WF_TOK_KW_VOID]     = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_CHAR]     = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_SHORT]    = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_INT]      = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_LONG]     = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_UNSIGNED] = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_SIGNED]   = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_STRUCT]   = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_UNION]    = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_ENUM]     = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_TYPEDEF]  = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_STATIC]   = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_EXTERN]   = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_CONST]    = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_VOLATILE] = BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_INLINE]   = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_RESTRICT] = BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_BOOL]     = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_FLOAT]    = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_DOUBLE]   = BUSTER_WF_ROLE_DECL_KW | BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_AUTO]     = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_REGISTER] = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_ATTRIBUTE]    = BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_EXTENSION]    = BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_INT128]       = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_COMPLEX]      = BUSTER_WF_ROLE_TYPE_START | BUSTER_WF_ROLE_AFTER_TDEF,
    [WF_TOK_KW_NORETURN]     = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_THREAD_LOCAL] = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_ALIGNAS]      = BUSTER_WF_ROLE_TYPE_START,
    [WF_TOK_KW_TYPEOF]       = BUSTER_WF_ROLE_TYPE_START,
};

// Direct keyword-to-(WfType+1) LUT indexed by (tok - WF_TOK_KW_VOID) for fast inline local decls (0 = slow).
static const uint32_t wf_decl_kw_ty[36] __attribute__((aligned(64))) = {
    [WF_TOK_KW_VOID - WF_TOK_KW_VOID]   = BUSTER_WF_TY_VOID + 1u,
    [WF_TOK_KW_CHAR - WF_TOK_KW_VOID]   = 0u + 1u,
    [WF_TOK_KW_SHORT - WF_TOK_KW_VOID]  = 1u + 1u,
    [WF_TOK_KW_INT - WF_TOK_KW_VOID]    = 2u + 1u,
    [WF_TOK_KW_LONG - WF_TOK_KW_VOID]   = 3u + 1u,
    [WF_TOK_KW_FLOAT - WF_TOK_KW_VOID]  = (2u | BUSTER_WF_TY_FLOAT) + 1u,
    [WF_TOK_KW_DOUBLE - WF_TOK_KW_VOID] = (3u | BUSTER_WF_TY_FLOAT) + 1u,
};

// 128-byte pre-baked 32/64-bit binary op + comparison table indexed by ((tok - WF_TOK_BITOR) | (rv & 0x30u)):
//   tok - 45: 0=BITOR, 1=BITXOR, 2=AMP, 3..8=EQ..GE(BCMP), 9=SHL, 10=SHR, 11=PLUS, 12=MINUS, 13=STAR, 14..15=slow.
//   0x00=REG (RR), 0x10=LVAL/STACK (MEM), 0x20=IMM (RI), 0x30=unused.
#define BUSTER_WF_BOP32(op) ((uint16_t)((op) | (2u << 6)))
#define BUSTER_WF_BSLOW UINT16_C(0x100)
#define BUSTER_WF_BCMP  UINT16_C(0x200)
#define BUSTER_WF_BCMP32(op) ((uint16_t)((op) | (2u << 6) | BUSTER_WF_BCMP))
static const uint16_t wf_binop_op64[64] __attribute__((aligned(64))) = {
    // 0x00..0x0f: REG (RR)
    BUSTER_WF_BOP32(WF_MOP_OR_RR), BUSTER_WF_BOP32(WF_MOP_XOR_RR), BUSTER_WF_BOP32(WF_MOP_AND_RR),
    BUSTER_WF_BCMP32(WF_MOP_CMP_RR), BUSTER_WF_BCMP32(WF_MOP_CMP_RR), BUSTER_WF_BCMP32(WF_MOP_CMP_RR),
    BUSTER_WF_BCMP32(WF_MOP_CMP_RR), BUSTER_WF_BCMP32(WF_MOP_CMP_RR), BUSTER_WF_BCMP32(WF_MOP_CMP_RR),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BOP32(WF_MOP_ADD_RR), BUSTER_WF_BOP32(WF_MOP_SUB_RR), BUSTER_WF_BOP32(WF_MOP_IMUL_RR),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x10..0x1f: LVAL/STACK (MEM)
    BUSTER_WF_BOP32(WF_MOP_OR_MEM), BUSTER_WF_BOP32(WF_MOP_XOR_MEM), BUSTER_WF_BOP32(WF_MOP_AND_MEM),
    BUSTER_WF_BCMP32(WF_MOP_CMP_MEM), BUSTER_WF_BCMP32(WF_MOP_CMP_MEM), BUSTER_WF_BCMP32(WF_MOP_CMP_MEM),
    BUSTER_WF_BCMP32(WF_MOP_CMP_MEM), BUSTER_WF_BCMP32(WF_MOP_CMP_MEM), BUSTER_WF_BCMP32(WF_MOP_CMP_MEM),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BOP32(WF_MOP_ADD_MEM), BUSTER_WF_BOP32(WF_MOP_SUB_MEM), BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x20..0x2f: IMM (RI)
    BUSTER_WF_BOP32(WF_MOP_OR_RI), BUSTER_WF_BOP32(WF_MOP_XOR_RI), BUSTER_WF_BOP32(WF_MOP_AND_RI),
    BUSTER_WF_BCMP32(WF_MOP_CMP_RI), BUSTER_WF_BCMP32(WF_MOP_CMP_RI), BUSTER_WF_BCMP32(WF_MOP_CMP_RI),
    BUSTER_WF_BCMP32(WF_MOP_CMP_RI), BUSTER_WF_BCMP32(WF_MOP_CMP_RI), BUSTER_WF_BCMP32(WF_MOP_CMP_RI),
    BUSTER_WF_BOP32(WF_MOP_SHL_RI), BUSTER_WF_BOP32(WF_MOP_SAR_RI),
    BUSTER_WF_BOP32(WF_MOP_ADD_RI), BUSTER_WF_BOP32(WF_MOP_SUB_RI), BUSTER_WF_BOP32(WF_MOP_IMUL_RI),
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    // 0x30..0x3f: unused
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
    BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW, BUSTER_WF_BSLOW,
};
#undef BUSTER_WF_BCMP32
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

static const uint32_t wf_op_lut32[256] __attribute__((aligned(64))) = {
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
    [WF_TOK_LOR]        = (4u << 16) | UINT32_C(0x8000) | ((uint32_t)WF_TOK_LOR << 9) | 0x82u,
    [WF_TOK_LAND]       = (5u << 16) | UINT32_C(0x8000) | ((uint32_t)WF_TOK_LAND << 9) | 0x81u,
    [WF_TOK_QUESTION]   = (3u << 16) | 0x8083u,
    [WF_TOK_COLON]      = 0x100084u,
    [WF_TOK_COMMA]      = 0x110085u,
    [WF_TOK_DOT]        = 0x1f0000u,
    [WF_TOK_ARROW]      = 0x1f0000u,
    [WF_TOK_LBRACKET]   = 0x1f0000u,
    [WF_TOK_LPAREN]     = 0x1f0000u,
    [WF_TOK_INC]        = 0x1f0000u,
    [WF_TOK_DEC]        = 0x1f0000u,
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
static const uint8_t wf_cc_lut[2][8] = {
    { WF_CC_E, WF_CC_NE, WF_CC_L, WF_CC_LE, WF_CC_G, WF_CC_GE, WF_CC_E, WF_CC_E },
    { WF_CC_E, WF_CC_NE, WF_CC_B, WF_CC_BE, WF_CC_A, WF_CC_AE, WF_CC_E, WF_CC_E },
};

static const uint8_t wf_inv_cc_lut[2][6] = {
    { WF_CC_NE, WF_CC_E, WF_CC_GE, WF_CC_G, WF_CC_LE, WF_CC_L },
    { WF_CC_NE, WF_CC_E, WF_CC_AE, WF_CC_A, WF_CC_BE, WF_CC_B },
};

// Paren depth limit (#5373): `paren_depth` holds each token's depth in a byte, so a compile whose nesting reaches 256
// stops instead of wrapping. A `(` counts itself, so its depth is at least 1, and the depth rises only at `(`: nesting
// reaches 256 exactly when some `(` holds the byte 0. wf_structure_tile and its tail fold their `(` bytes into a running
// unsigned minimum (one masked vpminub per word, no branch) and test it once at the end. The lazy slices
// (wf_lazy_prepare_tile_slice_cold) copy token ranges these scans already checked and start at depth 0, so a slice
// cannot wrap where the tile did not.
BUSTER_WF_COLD
static void wf_paren_depth_fail_cold(WfEngine* eng)
{
    wf_fail_cold(eng, "parentheses nested 256 or more levels deep");
}

static inline __attribute__((always_inline)) void wf_paren_depth_check(WfEngine* eng, __m512i lp_min)
{
    if (__builtin_expect(_mm512_testn_epi8_mask(lp_min, lp_min) != 0u, 0))
    {
        wf_paren_depth_fail_cold(eng);
    }
}

// Brace depth limit (#5418): `brace_depth` holds each token's depth in a byte, and the control stack keeps 255 as the
// target depth of a brace-less `if`/`while` body (`target_bdepth`), so a `{` at depth 255 would read as that sentinel
// and depth 256 would wrap to 0. A `{` counts itself and the depth rises only at `{`, so nesting reaches 255 exactly
// when some `{` holds the byte 255 (254 compound statements inside a function body). wf_structure_tile and its tail
// fold their `{` bytes into a running unsigned maximum (one masked vpmaxub per word, no branch) and test it once at
// the end, as the paren check does. The lowerer would misread the tile's wrapped depths (a hang or a crash), so the
// failure also empties the tile: the stage that called the scan lowers nothing and stops at its next failure test.
BUSTER_WF_COLD
static void wf_brace_depth_fail_cold(WfEngine* eng)
{
    wf_fail_cold(eng, "braces nested 255 or more levels deep");
    eng->tile->count = 0u;
}

static inline __attribute__((always_inline)) void wf_brace_depth_check(WfEngine* eng, __m512i lb_max)
{
    if (__builtin_expect(_mm512_cmpeq_epi8_mask(lb_max, _mm512_set1_epi8(-1)) != 0u, 0))
    {
        wf_brace_depth_fail_cold(eng);
    }
}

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
    wf_paren_depth_check(eng, _mm512_mask_min_epu8(_mm512_set1_epi8(-1), (__mmask64)((uint64_t)mp_l & vmask), _mm512_set1_epi8(-1), fp));
    wf_brace_depth_check(eng, _mm512_maskz_mov_epi8((__mmask64)((uint64_t)mb_l & vmask), fb));

    const uint64_t m_b0 = (uint64_t)_mm512_testn_epi8_mask(fb, fb);
    const uint64_t m_p0 = (uint64_t)_mm512_testn_epi8_mask(fp, fp);
    const uint64_t m_rb0 = (uint64_t)mb_r & m_b0 & vmask;
    tile->semi_mask[w] = (uint64_t)m_semi & vmask;
    tile->rbrace_b0_mask[w] = m_rb0;
    tile->top_end_mask[w] = (m_rb0 | ((uint64_t)m_semi & m_b0 & m_p0)) & vmask;
    const uint64_t amp_w = (uint64_t)m_amp & ~((m_val << 1) | prev_val) & (((m_id | (uint64_t)mp_l) >> 1) | (UINT64_C(1) << 63)) & vmask;
    tile->amp_mask[w] = amp_w;
    tile->comma_mask[w] = (uint64_t)m_comma & vmask;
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
    const __m512i v_ends_bp = _mm512_setr_epi32(0x3f2f1f0f, 0, 0x7f6f5f4f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i v_cperm_b = _mm512_setr_epi32(
        0x00000000, 0x00000000, 0x00000000, 0x00000000,
        0x01010101, 0x01010101, 0x01010101, 0x01010101,
        0x02020202, 0x02020202, 0x02020202, 0x02020202,
        0x03030303, 0x03030303, 0x03030303, 0x03030303);
    const __m512i v_cperm_p = _mm512_setr_epi32(
        0x08080808, 0x08080808, 0x08080808, 0x08080808,
        0x09090909, 0x09090909, 0x09090909, 0x09090909,
        0x0a0a0a0a, 0x0a0a0a0a, 0x0a0a0a0a, 0x0a0a0a0a,
        0x0b0b0b0b, 0x0b0b0b0b, 0x0b0b0b0b, 0x0b0b0b0b);

    uint8_t cb = eng->carry_brace;
    uint8_t cp = eng->carry_paren;
    uint64_t prev_val = 0u;
    uint64_t amp_any = 0u;
    __m512i lp_min = _mm512_set1_epi8(-1);
    __m512i lb_max = _mm512_setzero_si512();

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

        // Fused brace+paren 128-bit lane-end gather & dual-lane carry scan (lanes 0..3 = brace, 8..11 = paren; lane 7 stays 0).
        __m128i e_bp = _mm512_castsi512_si128(_mm512_maskz_permutex2var_epi8((__mmask64)0x0f0fu, db, v_ends_bp, dp));
        e_bp = _mm_add_epi8(e_bp, _mm_bslli_si128(e_bp, 1));
        e_bp = _mm_add_epi8(e_bp, _mm_bslli_si128(e_bp, 2));
        const __m128i cur_bp = _mm_mask_mov_epi8(_mm_set1_epi8((char)cb_cur), (__mmask16)0xff00u, _mm_set1_epi8((char)cp_cur));
        const __m512i c_bp = _mm512_zextsi128_si512(_mm_add_epi8(cur_bp, _mm_bslli_si128(e_bp, 1)));

        const __m512i b_carry = _mm512_permutexvar_epi8(v_cperm_b, c_bp);
        const __m512i p_carry = _mm512_permutexvar_epi8(v_cperm_p, c_bp);

        const __m512i fb = _mm512_add_epi8(db, b_carry);
        const __m512i fp = _mm512_add_epi8(dp, p_carry);
        _mm512_store_si512((void*)(bdepth + i), fb);
        _mm512_store_si512((void*)(pdepth + i), fp);
        lp_min = _mm512_mask_min_epu8(lp_min, mp_l, lp_min, fp);
        lb_max = _mm512_mask_max_epu8(lb_max, mb_l, lb_max, fb);

        const uint64_t m_b0 = (uint64_t)_mm512_testn_epi8_mask(fb, fb);
        const uint64_t m_p0 = (uint64_t)_mm512_testn_epi8_mask(fp, fp);
        const uint64_t m_rb0 = (uint64_t)mb_r & m_b0;
        tile->semi_mask[w] = (uint64_t)m_semi;
        tile->rbrace_b0_mask[w] = m_rb0;
        tile->top_end_mask[w] = m_rb0 | ((uint64_t)m_semi & m_b0 & m_p0);
        // Exact unary `&ident` / `&(ident)` mask: keeps casts like `(void*)&x`!
        const uint64_t amp_w = (uint64_t)m_amp & ~((m_val << 1) | prev_val) & (((m_id | (uint64_t)mp_l) >> 1) | (UINT64_C(1) << 63));
        tile->amp_mask[w] = amp_w;
        amp_any |= amp_w;
        tile->comma_mask[w] = (uint64_t)m_comma;
        tile->rparen_mask[w] = (uint64_t)mp_r;
        tile->rparen_p0_mask[w] = (uint64_t)mp_r & m_p0;
        prev_val = m_val >> 63;
    }
    eng->carry_brace = cb;
    eng->carry_paren = cp;
    wf_paren_depth_check(eng, lp_min);
    wf_brace_depth_check(eng, lb_max);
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
    tile->rparen_mask[w_end] = ~UINT64_C(0);
    tile->rparen_p0_mask[w_end] = ~UINT64_C(0);
    tile->has_amp = (amp_any != 0u);
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_next_bit_slow(const uint64_t* mask, uint32_t w, uint32_t end)
{
    const uint32_t end_w = (end + 63u) >> 6;
    uint32_t result = end;
    bool searching = true;
    while (searching)
    {
        w += 1u;
        if (w >= end_w)
        {
            searching = false;
        }
        else
        {
            const uint64_t bits = mask[w];
            if (bits != 0u)
            {
                const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
                result = idx < end ? idx : end;
                searching = false;
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit(const uint64_t* mask, uint32_t from, uint32_t end)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(from >= end))
    {
        result = end;
    }
    else
    {
        uint64_t bits;
        memcpy(&bits, ((const uint8_t*)mask) + (from >> 3), 8u);
        bits >>= (from & 7u);
        if (BUSTER_UNLIKELY(bits == 0u))
        {
            result = wf_next_bit_slow(mask, from >> 6, end);
        }
        else
        {
            const uint32_t idx = from + (uint32_t)__builtin_ctzll(bits);
            result = idx < end ? idx : end;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit_inbounds(const uint64_t* mask, uint32_t from, uint32_t end)
{
    uint32_t result;
    uint64_t bits;
    memcpy(&bits, ((const uint8_t*)mask) + (from >> 3), 8u);
    bits >>= (from & 7u);
    if (BUSTER_UNLIKELY(bits == 0u))
    {
        result = wf_next_bit_slow(mask, from >> 6, end);
    }
    else
    {
        const uint32_t idx = from + (uint32_t)__builtin_ctzll(bits);
        result = idx < end ? idx : end;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_next_bit_long(const uint64_t* mask, uint32_t from, uint32_t end)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(from >= end))
    {
        result = end;
    }
    else
    {
        uint32_t w = from >> 6;
        uint64_t bits = mask[w] & (~UINT64_C(0) << (from & 63u));
        if (BUSTER_LIKELY(bits == 0u))
        {
            w += 1u;
            for (;;)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(mask + w));
                const uint32_t nz = (uint32_t)_mm512_test_epi64_mask(v, v);
                if (BUSTER_LIKELY(nz != 0u))
                {
                    w += (uint32_t)__builtin_ctz(nz);
                    bits = mask[w];
                    break;
                }
                w += 8u;
            }
        }
        const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
        result = idx < end ? idx : end;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_find_rparen_depth_slow(
    const uint64_t* rparen_mask, const uint8_t* pdepths, uint32_t w, uint32_t end, uint8_t pd)
{
    uint32_t result = end;
    bool searching = true;
    while (searching)
    {
        uint64_t bits = rparen_mask[w];
        while (searching && bits != 0u)
        {
            const uint32_t idx = (w << 6) + (uint32_t)__builtin_ctzll(bits);
            if (idx >= end)
            {
                searching = false;
            }
            else if (pdepths[idx] < pd)
            {
                result = idx;
                searching = false;
            }
            else
            {
                bits &= bits - 1u;
            }
        }
        w += 1u;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_find_rparen_depth(
    const uint64_t* rparen_mask, const uint8_t* pdepths, uint32_t from, uint32_t end, uint8_t pd)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(from >= end))
    {
        result = end;
    }
    else
    {
        uint64_t bits;
        memcpy(&bits, ((const uint8_t*)rparen_mask) + (from >> 3), 8u);
        bits >>= (from & 7u);
        // A whole word of nested closes can be filtered in one comparison.
        const __m512i depth = _mm512_loadu_si512(pdepths + from);
        const uint64_t match = _mm512_mask_cmplt_epu8_mask(bits, depth, _mm512_set1_epi8((char)pd));
        if (BUSTER_LIKELY(match != 0u))
        {
            const uint32_t idx = from + (uint32_t)__builtin_ctzll(match);
            result = idx < end ? idx : end;
        }
        else
        {
            if (end - from <= 57u)
            {
                result = end;
            }
            else
            {
                result = wf_find_rparen_depth_slow(rparen_mask, pdepths, (from >> 6) + 1u, end, pd);
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_find_rparen_p0(
    const WfTile* tile, uint32_t from, uint32_t end, uint8_t pd)
{
    uint32_t result;
    if (BUSTER_LIKELY(pd == 1u))
    {
        result = wf_next_bit(tile->rparen_p0_mask, from, end);
    }
    else
    {
        result = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, from, end, pd);
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_can_start_type(const WfEngine* eng, uint8_t k, uint32_t data)
{
    return (wf_role_lut[k] & BUSTER_WF_ROLE_TYPE_START) != 0u ||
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

BUSTER_WF_COLD_OZ
static void wf_member_insert(WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t byte_off, uint32_t field_type)
{
    bool done = false;
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, field_type, (int32_t)byte_off);

    uint32_t fi = 0u;
    if (BUSTER_UNLIKELY(eng->struct_field_count + 1u >= eng->struct_field_cap))
    {
        (void)wf_grow_struct_fields_cold(eng);
    }
    if (BUSTER_LIKELY(struct_id < eng->struct_cap && eng->struct_field_count + 1u < eng->struct_field_cap))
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
        if (struct_id <= eng->pre_hwm_struct)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
        }
        if (si->first_field == 0u)
        {
            si->first_field = fi;
            si->last_field = fi;
        }
        else
        {
            if (si->last_field <= eng->pre_hwm_sf)
            {
                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCT_FIELDS;
            }
            if (byte_off <= eng->struct_fields[si->last_field].byte_off)
            {
                si->has_overlap = true;
            }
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
    for (uint32_t p = 0u; !done && p < BUSTER_WF_MEMB_SETS; p += 1u)
    {
        WfMemberSet* const set = eng->members + idx;
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            if (set->full_key[w] == 0u || set->full_key[w] == fkey)
            {
                if (w == 0u && set->full_key[0] == 0u)
                {
                    if (eng->memb_dirty_count < 2048u)
                    {
                        eng->memb_dirty_sets[eng->memb_dirty_count++] = (uint16_t)idx;
                    }
                    else
                    {
                        eng->memb_dirty_count = 2049u;
                    }
                }
                set->full_key[w] = fkey;
                set->byte_off[w] = byte_off;
                set->field_type[w] = field_type;
                set->field_idx[w] = fi;
                done = true;
                break;
            }
        }
        if (!done)
        {
            idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_member_update_cold(WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t byte_off, uint32_t field_type)
{
    bool done = false;
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, field_type, (int32_t)byte_off);
    uint32_t fi = 0u;
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);
    for (uint32_t p = 0u; !done && p < BUSTER_WF_MEMB_SETS; p += 1u)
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
                done = true;
                break;
            }
            if (set->full_key[w] == 0u)
            {
                wf_member_l1_put(eng, h, fkey, pv, 0u);
                done = true;
                break;
            }
        }
        if (!done)
        {
            idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
        }
    }
    if (!done)
    {
        wf_member_l1_put(eng, h, fkey, pv, fi);
    }
}

BUSTER_WF_PRESERVE_COLD static void wf_materialize_struct_cold(WfEngine* eng, uint32_t sid);
BUSTER_WF_PRESERVE_COLD static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id);

static inline __attribute__((always_inline)) void wf_ensure_struct_parsed(WfEngine* eng, uint32_t sid)
{
    if (BUSTER_UNLIKELY(sid != 0u && sid <= eng->struct_count && eng->structs[sid].has_lazy))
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
BUSTER_WF_PRESERVE_WARM_PM
static WfVal wf_member_lookup_l2(WfEngine* eng, uint32_t fkey)
{
    WfVal result;
    bool done = false;
    wf_ensure_struct_parsed(eng, fkey >> 19);
    const __m128i vfk = _mm_set1_epi32((int)fkey);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);

    for (uint32_t p = 0u; p < 128u; p += 1u)
    {
        const WfMemberSet* const set = eng->members + idx;
        const __m128i keys = _mm_load_si128((const __m128i*)set->full_key);
        const uint32_t eq = (uint32_t)_mm_cmpeq_epi32_mask(keys, vfk);
        if (BUSTER_LIKELY(eq != 0u))
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, set->field_type[w], (int32_t)set->byte_off[w]);
            wf_member_l1_put(eng, h, fkey, pv, set->field_idx[w]);
            result = pv;
            done = true;
            break;
        }
        if (_mm_cmpeq_epi32_mask(keys, _mm_setzero_si128()) != 0)
        {
            break;
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
    if (!done)
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, wf_ty_scalar(2u, false), 0);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_member_lookup_l2_fi(WfEngine* eng, uint32_t fkey, uint32_t* out_fi)
{
    WfVal result;
    bool done = false;
    wf_ensure_struct_parsed(eng, fkey >> 19);
    const __m128i vfk = _mm_set1_epi32((int)fkey);
    const uint32_t h = fkey * UINT32_C(0x9e3779b1);
    uint32_t idx = h >> (32u - BUSTER_WF_MEMB_SHIFT);

    for (uint32_t p = 0u; p < 128u; p += 1u)
    {
        const WfMemberSet* const set = eng->members + idx;
        const __m128i keys = _mm_load_si128((const __m128i*)set->full_key);
        const uint32_t eq = (uint32_t)_mm_cmpeq_epi32_mask(keys, vfk);
        if (BUSTER_LIKELY(eq != 0u))
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            const WfVal pv = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, set->field_type[w], (int32_t)set->byte_off[w]);
            const uint32_t fi = set->field_idx[w];
            wf_member_l1_put(eng, h, fkey, pv, fi);
            *out_fi = fi;
            result = pv;
            done = true;
            break;
        }
        if (_mm_cmpeq_epi32_mask(keys, _mm_setzero_si128()) != 0)
        {
            break;
        }
        idx = (idx + 1u) & BUSTER_WF_MEMB_MASK;
    }
    if (!done)
    {
        *out_fi = 0u;
        result = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, wf_ty_scalar(2u, false), 0);
    }
    return result;
}

static inline __attribute__((always_inline)) WfVal wf_member_lookup(WfEngine* eng, uint32_t struct_id, uint32_t field_id)
{
    WfVal result;
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const WfMemberCache* const c = eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> (32u - BUSTER_WF_MEMB_L1_SHIFT));
    if (BUSTER_LIKELY(c->full_key == fkey))
    {
        result = c->packed_val;
    }
    else
    {
        result = wf_member_lookup_l2(eng, fkey);
    }
    return result;
}

static inline __attribute__((always_inline)) WfVal wf_member_lookup_fi(
    WfEngine* eng, uint32_t struct_id, uint32_t field_id, uint32_t* out_fi)
{
    WfVal result;
    const uint32_t fkey = ((struct_id & 0x1fffu) << 19) | (field_id & 0x7ffffu);
    const WfMemberCache* const c = eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> (32u - BUSTER_WF_MEMB_L1_SHIFT));
    if (BUSTER_LIKELY(c->full_key == fkey))
    {
        *out_fi = c->field_idx;
        result = c->packed_val;
    }
    else
    {
        result = wf_member_lookup_l2_fi(eng, fkey, out_fi);
    }
    return result;
}

static inline uint32_t wf_val_arrow_struct_id(const WfEngine* eng, WfVal v)
{
    uint32_t result;
    bool done = false;
    const uint32_t ty = wf_val_type(v);
    if (BUSTER_UNLIKELY((ty & BUSTER_WF_TY_ARRAY) != 0u))
    {
        const uint32_t aid = wf_ty_arr_id(ty);
        if (aid != 0u && aid <= eng->arr_count)
        {
            const uint32_t et = eng->arr_info[aid].elem_type;
            result = (et & BUSTER_WF_TY_STRUCT) != 0u ? ((et & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : 0u;
            done = true;
        }
    }
    if (!done)
    {
        result = wf_val_struct_id(v);
    }
    return result;
}

BUSTER_WF_WARM_OZ
static uint32_t wf_type_byte_size(WfEngine* eng, uint32_t t)
{
    uint32_t result;
    bool done = false;
    if ((t & BUSTER_WF_TY_ARRAY) != 0u)
    {
        const uint32_t aid = wf_ty_arr_id(t);
        if (aid != 0u && aid <= eng->arr_count)
        {
            result = eng->arr_info[aid].total_bytes;
            done = true;
        }
    }
    if (!done)
    {
        if ((t & BUSTER_WF_TY_PTR_MASK) != 0u)
        {
            result = 8u;
        }
        else
        {
            if ((t & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                wf_ensure_struct_parsed(eng, sid);
                result = sid <= eng->struct_count ? eng->structs[sid].size : 8u;
            }
            else
            {
                if ((t & BUSTER_WF_TY_VOID) != 0u)
                {
                    result = 1u;
                }
                else
                {
                    if (wf_ty_is_i128(t) || wf_ty_is_ldouble(t))
                    {
                        result = 16u;
                    }
                    else
                    {
                        result = 1u << (t & 3u);
                    }
                }
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_type_byte_size_fast(WfEngine* eng, uint32_t t)
{
    uint32_t result;
    if (BUSTER_LIKELY((t & ~7u) == 0u))
    {
        result = 1u << (t & 3u);
    }
    else if ((t & BUSTER_WF_TY_ARRAY) == 0u && (t & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        result = 8u;
    }
    else if ((t & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == BUSTER_WF_TY_STRUCT)
    {
        const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (BUSTER_LIKELY(sid != 0u && sid <= eng->struct_count && !eng->structs[sid].has_lazy))
        {
            result = eng->structs[sid].size;
        }
        else
        {
            result = wf_type_byte_size(eng, t);
        }
    }
    else
    {
        result = wf_type_byte_size(eng, t);
    }
    return result;
}

static inline uint32_t wf_type_align(WfEngine* eng, uint32_t t)
{
    uint32_t result;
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
    if ((t & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        result = 8u;
    }
    else
    {
        if ((t & BUSTER_WF_TY_STRUCT) != 0u)
        {
            const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            wf_ensure_struct_parsed(eng, sid);
            result = sid <= eng->struct_count && eng->structs[sid].align != 0u ? eng->structs[sid].align : 1u;
        }
        else
        {
            if ((t & BUSTER_WF_TY_VOID) != 0u)
            {
                result = 1u;
            }
            else
            {
                if (wf_ty_is_i128(t) || wf_ty_is_ldouble(t))
                {
                    result = 16u;
                }
                else
                {
                    result = 1u << (t & 3u);
                }
            }
        }
    }
    return result;
}

static inline uint32_t wf_type_pointee_size(WfEngine* eng, uint32_t t)
{
    uint32_t result;
    const uint32_t aid = wf_ty_arr_id(t);
    if (aid != 0u && aid <= eng->arr_count)
    {
        result = (t & BUSTER_WF_TY_ARRAY) != 0u ? eng->arr_info[aid].elem_stride : eng->arr_info[aid].total_bytes;
    }
    else
    {
        if (wf_ty_is_fnptr(t) && (t & 3u) < 3u)
        {
            result = 8u;
        }
        else
        {
            const uint32_t depth = (t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
            if (depth > 1u)
            {
                result = 8u;
            }
            else
            {
                if (depth == 1u)
                {
                    if ((t & BUSTER_WF_TY_STRUCT) != 0u)
                    {
                        const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                        wf_ensure_struct_parsed(eng, sid);
                        result = sid <= eng->struct_count ? eng->structs[sid].size : 8u;
                    }
                    else
                    {
                        if (wf_ty_is_ptr_i128(t) || wf_ty_is_ptr_ldouble(t))
                        {
                            result = 16u;
                        }
                        else
                        {
                            result = 1u << ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
                        }
                    }
                }
                else
                {
                    result = 1u;
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD_OZ static bool wf_parse_type_flat_impl(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool consume_stars);
static inline __attribute__((always_inline)) bool wf_parse_type_flat(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type)
{
    return wf_parse_type_flat_impl(eng, pos_io, limit, out_type, true);
}
static inline __attribute__((always_inline)) bool wf_parse_type_flat_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type)
{
    return wf_parse_type_flat_impl(eng, pos_io, limit, out_type, false);
}
BUSTER_WF_PRESERVE_COLD static void wf_skip_attr_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_align);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_parse_typeof_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* out_ex);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_make_array_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t elem_count);
BUSTER_WF_PRESERVE_COLD static int64_t wf_eval_offsetof_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_infer_expr_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t* out_str_bytes);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_eval_sizeof_size_cold(WfEngine* eng, uint32_t p, uint32_t end, bool is_align, uint32_t* out_next);
BUSTER_WF_PRESERVE_COLD static void wf_emit_bitfield_load_cold(WfEngine* eng, WfVal v, uint8_t dst_reg);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_unescape_adj_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* dst, uint32_t dst_cap);
BUSTER_WF_PRESERVE_COLD static WfVal wf_emit_wide_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t dst);
static int64_t wf_eval_const_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_count_init_elems_cold(WfEngine* eng, uint32_t elem_ty, uint32_t lbrace_pos, uint32_t limit);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_count_scalar_lit_elems_cold(WfEngine* eng, uint32_t lbrace_pos, uint32_t limit, uint32_t top_elems);

// An unsized array of this element type is counted by wf_count_init_elems_cold: brace elision gives an array or
// struct element as many values as it has scalar members (#5376, #5421).
static inline bool wf_ty_is_elided_aggregate(uint32_t elem_ty)
{
    return (elem_ty & BUSTER_WF_TY_ARRAY) != 0u || ((elem_ty & BUSTER_WF_TY_STRUCT) != 0u && (elem_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
}

// Whether pc, the byte before a string literal's opening quote, is L, u or U, which may end a wide prefix: one table
// test on the paths every literal takes, before the exact test (wf_str_lit_char_width). A literal token in an
// expression never starts its source, so the byte exists.
static const uint8_t wf_str_wide_prefix_lut[256] = {
    ['L'] = 1u,
    ['U'] = 1u,
    ['u'] = 1u,
};

static inline bool wf_str_maybe_wide(uint8_t pc)
{
    return wf_str_wide_prefix_lut[pc] != 0u;
}

// Element width in bytes of the string literal whose opening quote is at eng->src[d0]: L and U give 4, u gives 2,
// none and u8 give 1. The lexer drops the prefix token, so it is read back from the source byte before the quote.
static inline uint32_t wf_str_lit_char_width(const WfEngine* eng, uint32_t d0)
{
    uint32_t result = 1u;
    if (d0 > 0u)
    {
        const uint8_t prev_c = eng->src[d0 - 1u];
        bool prev_ok = true;
        if (d0 >= 2u)
        {
            const uint8_t c2 = eng->src[d0 - 2u];
            prev_ok = !((c2 >= 'a' && c2 <= 'z') || (c2 >= 'A' && c2 <= 'Z') || (c2 >= '0' && c2 <= '9') || c2 == '_');
        }
        if (prev_ok && (prev_c == 'L' || prev_c == 'U'))
        {
            result = 4u;
        }
        else if (prev_ok && prev_c == 'u')
        {
            result = 2u;
        }
    }
    return result;
}

// Element width in bytes of the string literal whose adjacent pieces start at token p: the widest piece's, since a
// prefixed piece makes the whole literal take its prefix (C17 6.4.5p5).
static uint32_t wf_str_adj_width(const WfEngine* eng, uint32_t p, uint32_t limit)
{
    uint32_t width = 1u;
    for (uint32_t q = p; q < limit && eng->tile->kind[q] == WF_TOK_STR; q += 1u)
    {
        const uint32_t d = eng->tile->data[q];
        const uint32_t w = wf_str_maybe_wide(eng->src[d - 1u]) ? wf_str_lit_char_width(eng, d) : 1u;
        width = w > width ? w : width;
    }
    return width;
}

// The encoding prefix of the string literal piece whose opening quote is at eng->src[d0]: 0 for none, else the
// prefix's last byte ('8' for u8, 'u', 'U' or 'L').
static uint8_t wf_str_lit_prefix(const WfEngine* eng, uint32_t d0)
{
    uint8_t result = 0u;
    const uint32_t w = wf_str_lit_char_width(eng, d0);
    if (w > 1u)
    {
        result = eng->src[d0 - 1u];
    }
    else if (d0 >= 2u && eng->src[d0 - 1u] == '8' && eng->src[d0 - 2u] == 'u')
    {
        const uint8_t c3 = d0 >= 3u ? eng->src[d0 - 3u] : 0u;
        const bool ident = (c3 >= 'a' && c3 <= 'z') || (c3 >= 'A' && c3 <= 'Z') || (c3 >= '0' && c3 <= '9') || c3 == '_';
        result = ident ? 0u : (uint8_t)'8';
    }
    return result;
}

// Adjacent string literal pieces with two different encoding prefixes (`u"a" U"b"`, `u8"a" L"b"`) are not one
// literal (C17 6.4.5p2); fails the unit, as clang refuses them (#5345). Unprefixed pieces join any prefix.
BUSTER_WF_PRESERVE_COLD
static void wf_str_adj_check_cold(WfEngine* eng, uint32_t p, uint32_t limit)
{
    uint8_t seen = 0u;
    bool mixed = false;
    for (uint32_t q = p; q < limit && eng->tile->kind[q] == WF_TOK_STR; q += 1u)
    {
        const uint8_t pre = wf_str_lit_prefix(eng, eng->tile->data[q]);
        mixed = mixed || (pre != 0u && seen != 0u && pre != seen);
        seen = pre != 0u ? pre : seen;
    }
    if (mixed)
    {
        wf_fail_cold(eng, "adjacent string literals with different encoding prefixes cannot be concatenated");
    }
}

// A subscript of a string literal by an integer constant, `"7"[0]` or `L"ab"[1]` (#5343): C17 6.6 does not make it an
// arithmetic constant expression, but clang and gcc fold it, so it folds to the element's value, the terminating
// NUL included. p is the first of the literal's adjacent pieces, which must be followed by `[`. An index outside the
// array, an index that is not an integer constant, a subscript inside the index and a literal of 4 KiB or more fail
// the unit instead of storing 0. Returns the value and sets *out_next past the `]`.
BUSTER_WF_COLD
static int64_t wf_eval_str_subscript_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_next)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    int64_t result = 0;
    uint32_t q = p;
    while (q < limit && kinds[q] == WF_TOK_STR)
    {
        q += 1u;
    }
    const uint32_t width = wf_str_adj_width(eng, p, q);
    // char32_t is unsigned and wchar_t is int: a U piece makes the elements unsigned.
    bool u32 = false;
    for (uint32_t r = p; r < q; r += 1u)
    {
        const uint32_t d = datas[r];
        u32 = u32 || (wf_str_lit_char_width(eng, d) == 4u && eng->src[d - 1u] == 'U');
    }
    // q is the `[`; find its `]` and refuse a string literal inside the index, which would nest this evaluation.
    uint32_t close = q + 1u;
    uint32_t depth = 1u;
    bool nested = false;
    while (close < limit && depth > 0u)
    {
        const uint8_t k = kinds[close];
        depth += k == WF_TOK_LBRACKET ? 1u : 0u;
        depth -= k == WF_TOK_RBRACKET ? 1u : 0u;
        nested = nested || k == WF_TOK_STR;
        close += depth > 0u ? 1u : 0u;
    }
    uint32_t next = close < limit ? close + 1u : limit;
    if (close >= limit)
    {
        wf_fail_cold(eng, "a subscript of a string literal has no closing ']'");
    }
    else if (nested)
    {
        wf_fail_cold(eng, "a string literal inside the subscript of a string literal in a constant expression is not supported");
    }
    else
    {
        uint8_t bytes[4096];
        uint32_t sp = p;
        const uint32_t ulen = wf_unescape_adj_str_cold(eng, &sp, q, bytes, (uint32_t)sizeof(bytes));
        uint32_t idx_end = q + 1u;
        const int64_t idx = close > q + 1u ? wf_eval_const_expr_cold(eng, q + 1u, close, &idx_end) : 0;
        if (ulen >= (uint32_t)sizeof(bytes))
        {
            wf_fail_cold(eng, "a string literal of 4 KiB or more subscripted in a constant expression is not supported");
        }
        else if (close == q + 1u || idx_end != close)
        {
            wf_fail_cold(eng, "the subscript of a string literal in a constant expression is not an integer constant");
        }
        else
        {
            // units[] holds the array's elements as their int values (char is signed, char16_t is unsigned short,
            // wchar_t and char32_t are 32 bits), without the terminating NUL, which is element `count`. A wide
            // literal's bytes are its code units (#5345).
            uint32_t units[4096];
            const uint32_t count = ulen / width;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                uint32_t u4 = 0u;
                uint16_t u2 = 0u;
                memcpy(&u4, bytes + i * width, width == 4u ? 4u : 0u);
                memcpy(&u2, bytes + i * width, width == 2u ? 2u : 0u);
                units[i] = width == 1u ? (uint32_t)(int32_t)(int8_t)bytes[i] : (width == 2u ? (uint32_t)u2 : u4);
            }
            if (idx < 0 || idx > (int64_t)count)
            {
                wf_fail_cold(eng, "a subscript of a string literal in a constant expression is outside the array");
            }
            else
            {
                const uint32_t unit = idx == (int64_t)count ? 0u : units[idx];
                result = u32 ? (int64_t)unit : (int64_t)(int32_t)unit;
            }
        }
    }
    *out_next = next;
    return result;
}

// A cast to an integer type narrower than 64 bits converts its operand as C17 6.3.1.3 says (#5449): an unsigned type
// keeps the operand's low bits, a signed type keeps them as two's complement and sign-extends, and _Bool tests the
// operand against 0. wf_eval_const_expr_cold carries the conversion as binary operators with constant left operands,
// pushed at unary precedence so that they apply to the cast's operand alone: `mask & v` (unsigned), `0 != v` (_Bool),
// or `mask & v`, then `sign ^ v`, then `-sign + v` (signed). Returns how many entries it pushed onto each stack, or 0
// after failing the compile when they have no room.
BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_const_cast_push_cold(
    WfEngine* eng, uint32_t cty, uint32_t depth, uint32_t vsp, uint32_t osp, int64_t vstack[32], uint32_t ostack[32])
{
    const uint32_t bits = UINT32_C(8) << (cty & BUSTER_WF_TY_SIZE_MASK);
    const uint64_t mask = (UINT64_C(1) << bits) - 1u;
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    const bool is_bool = wf_ty_is_bool(cty);
    const bool is_signed = (cty & BUSTER_WF_TY_UNSIGNED) == 0u;
    const uint32_t prec = (depth << 20) | (UINT32_C(13) << 16);
    const uint32_t count = is_signed ? 3u : 1u;
    uint32_t pushed = 0u;
    if (vsp + count <= 32u && osp + count <= 32u)
    {
        if (is_signed)
        {
            vstack[vsp] = (int64_t)(UINT64_C(0) - sign);
            vstack[vsp + 1u] = (int64_t)sign;
            ostack[osp] = prec | ((uint32_t)WF_TOK_PLUS << 9);
            ostack[osp + 1u] = prec | ((uint32_t)WF_TOK_BITXOR << 9);
        }
        vstack[vsp + count - 1u] = is_bool ? 0 : (int64_t)mask;
        ostack[osp + count - 1u] = prec | ((uint32_t)(is_bool ? WF_TOK_NE : WF_TOK_AMP) << 9);
        pushed = count;
    }
    else
    {
        wf_fail_cold(eng, "constant expression nested too deeply to convert a cast");
    }
    return pushed;
}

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
            if (k == WF_TOK_KW_EXTENSION)
            {
                p += 1u;
                continue;
            }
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
                else
                {
                    vtop = 0;
                }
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
            if (k == WF_TOK_STR)
            {
                // Only `"..."[i]` is an atom; a bare literal ends the expression where it stands, as before.
                uint32_t q = p;
                while (q < limit && kinds[q] == WF_TOK_STR)
                {
                    q += 1u;
                }
                if (q < limit && kinds[q] == WF_TOK_LBRACKET)
                {
                    vtop = wf_eval_str_subscript_cold(eng, p, limit, &p);
                    got_atom = true;
                }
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
                    if (BUSTER_UNLIKELY((cty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID |
                                                BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD | 3u)) < 3u))
                    {
                        const uint32_t pushed = wf_const_cast_push_cold(eng, cty, depth, vsp, osp, vstack, ostack);
                        vsp += pushed;
                        osp += pushed;
                    }
                    continue;
                }
                depth += 1u;
                p += 1u;
                continue;
            }
            if (k == WF_TOK_PLUS || k == WF_TOK_MINUS || k == WF_TOK_BITNOT || k == WF_TOK_LNOT)
            {
                if (osp < 32u)
                {
                    ostack[osp++] = (depth << 20) | 0xd0100u | (uint32_t)k;
                }
                p += 1u;
                continue;
            }
            break;
        }
        if (!got_atom)
        {
            break;
        }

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
                    if ((ostack[si] >> 20) < depth)
                    {
                        break;
                    }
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
                if (uk == WF_TOK_MINUS)
                {
                    vtop = (int64_t)(UINT64_C(0) - (uint64_t)vtop);
                }
                else if (uk == WF_TOK_BITNOT)
                {
                    vtop = ~vtop;
                }
                else if (uk == WF_TOK_LNOT)
                {
                    vtop = (vtop == 0) ? 1 : 0;
                }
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
                if (bk == WF_TOK_PLUS)
                {
                    vtop = (int64_t)((uint64_t)lv + (uint64_t)vtop);
                }
                else if (bk == WF_TOK_MINUS)
                {
                    vtop = (int64_t)((uint64_t)lv - (uint64_t)vtop);
                }
                else if (bk == WF_TOK_STAR)
                {
                    vtop = (int64_t)((uint64_t)lv * (uint64_t)vtop);
                }
                else if (bk == WF_TOK_SLASH)
                {
                    vtop = (vtop != 0 && !(lv == INT64_MIN && vtop == -1)) ? (lv / vtop) : 0;
                }
                else if (bk == WF_TOK_PERCENT)
                {
                    vtop = (vtop != 0 && !(lv == INT64_MIN && vtop == -1)) ? (lv % vtop) : 0;
                }
                else if (bk == WF_TOK_SHL)
                {
                    vtop = (int64_t)((uint64_t)lv << ((uint32_t)vtop & 63u));
                }
                else if (bk == WF_TOK_SHR)
                {
                    vtop = lv >> ((uint32_t)vtop & 63u);
                }
                else if (bk == WF_TOK_AMP)
                {
                    vtop = lv & vtop;
                }
                else if (bk == WF_TOK_BITOR)
                {
                    vtop = lv | vtop;
                }
                else if (bk == WF_TOK_BITXOR)
                {
                    vtop = lv ^ vtop;
                }
                else if (bk == WF_TOK_EQ)
                {
                    vtop = (lv == vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_NE)
                {
                    vtop = (lv != vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_LT)
                {
                    vtop = (lv < vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_LE)
                {
                    vtop = (lv <= vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_GT)
                {
                    vtop = (lv > vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_GE)
                {
                    vtop = (lv >= vtop) ? 1 : 0;
                }
                else if (bk == WF_TOK_LAND)
                {
                    vtop = (lv != 0 && vtop != 0) ? 1 : 0;
                }
                else if (bk == WF_TOK_LOR)
                {
                    vtop = (lv != 0 || vtop != 0) ? 1 : 0;
                }
            }
        }
        if (push_op == 0u)
        {
            break;
        }
        if (is_tern_colon)
        {
            if (vsp < 32u)
            {
                vstack[vsp++] = vtop;
            }
            if (osp > 0u)
            {
                ostack[osp - 1u] = push_op;
            }
            continue;
        }
        if (vsp < 32u)
        {
            vstack[vsp++] = vtop;
        }
        if (osp < 32u)
        {
            ostack[osp++] = push_op & ~UINT32_C(0x8000);
        }
    }

    if (out_next != NULL)
    {
        *out_next = p;
    }
    return vtop;
}

static void wf_flush_queued_fns(WfEngine* eng);

BUSTER_WF_COLD
static bool wf_parse_enum_body_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;
    uint32_t tag_id = 0u;
    if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        tag_id = datas[p++];
    }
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
                if (next_val < 0)
                {
                    has_neg = true;
                }
                if (BUSTER_UNLIKELY(eng->undo_count == 0u && eng->qfn_count != 0u && eng->binds[eid] != 0u))
                {
                    wf_flush_queued_fns(eng);
                }
                wf_set_bind(eng, eid, wf_val_pack(0u, BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)next_val));
                next_val += 1;
            }
            if (p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            if (p == old_p)
            {
                p += 1u;
            }
        }
        if (p < limit && kinds[p] == WF_TOK_RBRACE)
        {
            p += 1u;
        }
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

// `#pragma weak NAME`, in token order (#5303): a WF_TOK_PRAGMA_PACK coded BUSTER_WF_PRAGMA_WEAK_BIT | id, wherever
// lowering takes a pack. Clang's result for a NAME already declared depends on
// what it had emitted of it (a declaration not yet used becomes weak; a definition or a use stays global), so NAME must
// have no declaration, symbol or asm label yet; it then joins pragma_weak_ids, whose global symbols wf_build_elf
// binds STB_WEAK.
BUSTER_WF_COLD
static void wf_lower_pragma_weak_cold(WfEngine* eng, uint32_t id)
{
    if (id == 0u || id >= BUSTER_WF_MAX_IDENTS || eng->binds[id] != 0u || eng->ident_sym_idx[id] != 0u || eng->ident_asm_off[id] != 0u)
    {
        wf_fail_cold(eng, "#pragma weak after a declaration of its name is not supported");
    }
    else
    {
        bool known = false;
        for (uint32_t i = 0u; i < eng->pragma_weak_count; i += 1u)
        {
            known = known || eng->pragma_weak_ids[i] == id;
        }
        if (!known && eng->pragma_weak_count >= BUSTER_WF_MAX_PRAGMA_WEAK)
        {
            wf_fail_cold(eng, "more than 64 names made weak by #pragma weak");
        }
        else if (!known)
        {
            eng->pragma_weak_ids[eng->pragma_weak_count] = id;
            eng->pragma_weak_count += 1u;
        }
    }
}

static inline void wf_apply_pragma_pack(WfEngine* eng, uint32_t code)
{
    const uint32_t op = code >> 16;
    const uint32_t val = code & 0xffffu;
    if (BUSTER_UNLIKELY((code & BUSTER_WF_PRAGMA_WEAK_BIT) != 0u))
    {
        wf_lower_pragma_weak_cold(eng, code & ~BUSTER_WF_PRAGMA_WEAK_BIT);
    }
    else if (op == 1u)
    {
        if (BUSTER_LIKELY(eng->pragma_pack_sp < 16u))
        {
            eng->pragma_pack_stk[eng->pragma_pack_sp++] = eng->pragma_pack;
        }
        else
        {
            wf_fail_cold(eng, "pragma pack stack overflow");
        }
        if (val != 0xffffu)
        {
            eng->pragma_pack = (uint8_t)val;
        }
    }
    else if (op == 2u)
    {
        if (eng->pragma_pack_sp > 0u)
        {
            eng->pragma_pack = eng->pragma_pack_stk[--eng->pragma_pack_sp];
        }
        else
        {
            eng->pragma_pack = 0u;
        }
        if (val != 0xffffu && val != 0u)
        {
            eng->pragma_pack = (uint8_t)val;
        }
    }
    else
    {
        eng->pragma_pack = (uint8_t)val;
    }
}

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_lazy_prepare_tile_slice_cold(WfEngine* eng, uint32_t tok_off, uint32_t tok_len)
{
    uint32_t result;
    WfTile* const lt = eng->lazy_tile;
    const uint32_t base = (eng->lazy_tile_used + 63u) & ~63u;
    if (BUSTER_UNLIKELY(base + tok_len + 64u > BUSTER_WF_TILE_MAX))
    {
        wf_fail_cold(eng, "lazy tile slice overflow");
        result = base;
    }
    else
    {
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
            if (BUSTER_LIKELY(((uint64_t)(mp_l | mp_r | mb_l | mb_r) | cp | cb) == 0u))
            {
                _mm512_store_si512((void*)(lt->paren_depth + i0), v_zero);
                _mm512_store_si512((void*)(lt->brace_depth + i0), v_zero);
                lt->rbrace_b0_mask[w] = 0u;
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
                lt->rbrace_b0_mask[w] = (uint64_t)mb_r & (uint64_t)_mm512_testn_epi8_mask(fb, fb);
                lt->rparen_p0_mask[w] = (uint64_t)mp_r & mp0;
            }
        }
        lt->rparen_mask[w1] = ~UINT64_C(0);
        lt->rparen_p0_mask[w1] = ~UINT64_C(0);
        lt->semi_mask[w1] = ~UINT64_C(0);
        lt->comma_mask[w1] = ~UINT64_C(0);
        lt->rbrace_b0_mask[w1] = ~UINT64_C(0);
        result = base;
    }
    return result;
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
        uint32_t max_align;
        uint64_t bit_off;
        bool is_union;
        bool is_packed;
        uint8_t pack;
    };
    WfStructFrame stk[16];
    uint32_t sp = 0u;

    stk[sp++] = (WfStructFrame){
        .sid = sid,
        .bit_off = 0u,
        .max_align = attr_align > 1u ? attr_align : 1u,
        .is_union = top_is_union,
        .is_packed = top_packed,
        .pack = eng->pragma_pack,
    };

    while (sp > 0u && p < limit)
    {
        WfStructFrame* const fr = &stk[sp - 1u];
        if (BUSTER_UNLIKELY(wf_is_attr_tok(kinds[p])))
        {
            wf_skip_attr_cold(eng, &p, limit, &fr->max_align);
            if (p >= limit)
            {
                break;
            }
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
            if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
            {
                wf_skip_attr_cold(eng, &p, limit, &post_align);
            }
            if (eng->decl_is_packed)
            {
                if (!fr->is_packed && !fr->is_union)
                {
                    uint64_t cur_bit = 0u;
                    uint32_t prev_orig = UINT32_MAX;
                    uint32_t prev_new = 0u;
                    for (uint32_t fi = eng->structs[fr->sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                    {
                        WfStructField* const sf = &eng->struct_fields[fi];
                        if (wf_ty_is_bitfield(sf->field_type))
                        {
                            const uint32_t bo = (uint32_t)(cur_bit >> 3);
                            const uint32_t bp = (uint32_t)(cur_bit & 7u);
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
                            const uint32_t fsz = wf_type_byte_size_fast(eng, sf->field_type);
                            const uint32_t new_off = (orig_off == prev_orig) ? prev_new : (uint32_t)((cur_bit + 7u) >> 3);
                            prev_orig = orig_off;
                            prev_new = new_off;
                            sf->byte_off = new_off;
                            wf_member_update_cold(eng, fr->sid, sf->field_id, new_off, sf->field_type);
                            const uint64_t end_b = ((uint64_t)new_off + fsz) * 8u;
                            if (end_b > cur_bit)
                            {
                                cur_bit = end_b;
                            }
                        }
                    }
                    fr->bit_off = cur_bit;
                }
                fr->max_align = post_align > 1u ? post_align : 1u;
            }
            if (fr->pack != 0u && fr->pack < fr->max_align)
            {
                fr->max_align = fr->pack;
            }
            if (post_align > fr->max_align)
            {
                fr->max_align = post_align;
            }
            const uint64_t byte_end = (fr->bit_off + 7u) >> 3;
            const uint32_t total = wf_checked_size(eng, (byte_end + fr->max_align - 1u) & ~(uint64_t)(fr->max_align - 1u));
            if (fr->sid <= eng->pre_hwm_struct)
            {
                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
            }
            eng->structs[fr->sid].size = total;
            eng->structs[fr->sid].align = fr->max_align;
            uint8_t cbits = 1u;
            if (BUSTER_UNLIKELY(total == 16u && eng->structs[fr->sid].first_field != 0u))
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
            if (sp == 0u)
            {
                break;
            }

            // Attach finished nested struct/union as a field (named or anonymous!) in parent frame!
            WfStructFrame* const par = &stk[sp - 1u];
            const uint32_t nested_ty = BUSTER_WF_TY_STRUCT | ((finished_sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            if (p < limit && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
                uint32_t falign = eng->structs[finished_sid].align;
                if (par->pack != 0u && par->pack < falign)
                {
                    falign = par->pack;
                }
                if (falign > par->max_align)
                {
                    par->max_align = falign;
                }
                const uint64_t par_bytes = (par->bit_off + 7u) >> 3;
                const uint32_t foff = par->is_union ? 0u : wf_checked_size(eng, (par_bytes + falign - 1u) & ~(uint64_t)(falign - 1u));
                wf_flatten_anon_members_cold(eng, par->sid, finished_sid, foff);
                const uint32_t fsz = eng->structs[finished_sid].size;
                const uint64_t end_bits = (par->is_union ? fsz : ((uint64_t)foff + fsz)) * 8u;
                if (!par->is_union || end_bits > par->bit_off)
                {
                    par->bit_off = end_bits;
                }
            }
            else
            {
                while (p < limit && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_RBRACE)
                {
                    const uint32_t old_d = p;
                    uint32_t dty = nested_ty;
                    while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
                    {
                        if (kinds[p] == WF_TOK_STAR)
                        {
                            dty = wf_ty_ptr(dty, 0u);
                        }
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
                                if (dim > 0)
                                {
                                    dval = wf_array_dim(eng, dim);
                                }
                            }
                            if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                            {
                                p += 1u;
                            }
                            if (ndims < 8u)
                            {
                                dims[ndims++] = dval;
                            }
                        }
                        uint32_t stored_ty = dty;
                        for (int di = (int)ndims - 1; di >= 0; di -= 1)
                        {
                            stored_ty = wf_make_array_type_cold(eng, stored_ty, dims[di]);
                        }
                        uint32_t falign = wf_type_align(eng, stored_ty);
                        if (par->pack != 0u && par->pack < falign)
                        {
                            falign = par->pack;
                        }
                        if (falign > par->max_align)
                        {
                            par->max_align = falign;
                        }
                        const uint64_t par_bytes = (par->bit_off + 7u) >> 3;
                        const uint32_t foff = par->is_union ? 0u : wf_checked_size(eng, (par_bytes + falign - 1u) & ~(uint64_t)(falign - 1u));
                        wf_member_insert(eng, par->sid, fid, foff, stored_ty);
                        const uint32_t total_f = wf_type_byte_size_fast(eng, stored_ty);
                        const uint64_t end_bits = (par->is_union ? total_f : ((uint64_t)foff + total_f)) * 8u;
                        if (!par->is_union || end_bits > par->bit_off)
                        {
                            par->bit_off = end_bits;
                        }
                    }
                    if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
                    {
                        wf_skip_attr_cold(eng, &p, limit, NULL);
                    }
                    if (p < limit && kinds[p] == WF_TOK_COMMA)
                    {
                        p += 1u;
                    }
                    if (p == old_d)
                    {
                        p += 1u;
                    }
                }
                if (p < limit && kinds[p] == WF_TOK_SEMI)
                {
                    p += 1u;
                }
            }
            continue;
        }

        if (kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
            continue;
        }

        // Check for nested inline `struct [tag] { ... }` or `union [tag] { ... }`!
        uint32_t scan = p;
        while (scan < limit && (kinds[scan] == WF_TOK_KW_CONST || kinds[scan] == WF_TOK_KW_VOLATILE || kinds[scan] == WF_TOK_KW_EXTENSION))
        {
            scan += 1u;
        }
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
                if (BUSTER_UNLIKELY(sp >= 16u))
                {
                    wf_fail_cold(eng, "struct nesting depth exceeded");
                    break;
                }
                if (tag_tok != UINT32_MAX)
                {
                    nsid = eng->tag_struct_id[tag_tok];
                    if (nsid == 0u)
                    {
                        if (wf_ensure_struct_cap(eng))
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
                else if (wf_ensure_struct_cap(eng))
                {
                    nsid = ++eng->struct_count;
                    eng->structs[nsid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
                }
                else
                {
                    wf_fail_cold(eng, "struct table capacity exceeded");
                }
                p = after_kw + 1u;
                stk[sp++] = (WfStructFrame){ .sid = nsid, .bit_off = 0u, .max_align = 1u, .is_union = nested_union, .pack = eng->pragma_pack };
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
                if (kinds[p] == WF_TOK_STAR)
                {
                    dty = wf_ty_ptr(dty, 0u);
                }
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
                    if (kinds[p] == WF_TOK_LPAREN)
                    {
                        nested_fp = true;
                    }
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                    {
                        extra_stars += 1u;
                    }
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_IDENT)
                {
                    fid = datas[p++];
                }
                uint32_t inner_dims[8];
                uint32_t inner_nd = 0u;
                while (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t d = 0u;
                    if (p < limit && kinds[p] != WF_TOK_RBRACKET)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, p, limit, &p);
                        if (dv > 0)
                        {
                            d = wf_array_dim(eng, dv);
                        }
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    if (inner_nd < 8u)
                    {
                        inner_dims[inner_nd++] = d;
                    }
                }
                p = wf_find_rparen_depth(eng->tile->rparen_mask, eng->tile->paren_depth, p, limit, outer_pd);
                if (p < limit && kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_LPAREN)
                {
                    is_fp = true;
                    while (p < limit && kinds[p] == WF_TOK_LPAREN)
                    {
                        const uint8_t pd2 = eng->tile->paren_depth[p];
                        p = wf_find_rparen_depth(eng->tile->rparen_mask, eng->tile->paren_depth, p + 1u, limit, pd2);
                        if (p < limit && kinds[p] == WF_TOK_RPAREN)
                        {
                            p += 1u;
                        }
                    }
                    dty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(dty)) : wf_ty_fnptr(dty);
                    for (uint32_t es = 0u; es < extra_stars; es += 1u)
                    {
                        dty = wf_ty_ptr(dty, 0u);
                    }
                    for (int di = (int)inner_nd - 1; di >= 0; di -= 1)
                    {
                        dty = wf_make_array_type_cold(eng, dty, inner_dims[di]);
                    }
                }
                else if (p < limit && kinds[p] == WF_TOK_LBRACKET)
                {
                    is_ptr_arr = true;
                }
                else
                {
                    is_fp = true;
                    dty = wf_ty_ptr(dty, 0u);
                    for (int di = (int)inner_nd - 1; di >= 0; di -= 1)
                    {
                        dty = wf_make_array_type_cold(eng, dty, inner_dims[di]);
                    }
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
                const uint32_t usz = wf_type_byte_size_fast(eng, dty);
                const uint32_t ubits = (usz > 0u ? usz : 4u) * 8u;
                uint32_t falign = fr->is_packed ? 1u : wf_type_align(eng, dty);
                if (fr->pack != 0u && fr->pack < falign)
                {
                    falign = fr->pack;
                }
                if (bw == 0u)
                {
                    if (!fr->is_union && fr->bit_off > 0u)
                    {
                        fr->bit_off = ((fr->bit_off + ubits - 1u) / ubits) * ubits;
                    }
                }
                else
                {
                    if (fid != 0u && falign > fr->max_align)
                    {
                        fr->max_align = falign;
                    }
                    uint32_t foff = 0u;
                    uint32_t bpos = 0u;
                    if (fr->is_union)
                    {
                        if (ubits > fr->bit_off)
                        {
                            fr->bit_off = ubits;
                        }
                    }
                    else if (fr->is_packed || fr->pack == 1u)
                    {
                        foff = wf_checked_size(eng, fr->bit_off >> 3);
                        bpos = (uint32_t)(fr->bit_off & 7u);
                        fr->bit_off += bw;
                    }
                    else
                    {
                        if ((fr->bit_off / ubits) != ((fr->bit_off + bw - 1u) / ubits))
                        {
                            fr->bit_off = ((fr->bit_off + ubits - 1u) / ubits) * ubits;
                        }
                        const uint64_t foff64 = (fr->bit_off / ubits) * usz;
                        foff = wf_checked_size(eng, foff64);
                        bpos = (uint32_t)(fr->bit_off - foff64 * 8u);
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
                        if (dim > 0)
                        {
                            dval = wf_array_dim(eng, dim);
                        }
                    }
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    if (ndims < 8u)
                    {
                        dims[ndims++] = dval;
                    }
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
                if (fr->pack != 0u && fr->pack < falign)
                {
                    falign = fr->pack;
                }
                uint32_t attr_fa = 0u;
                eng->decl_is_packed = false;
                if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
                {
                    wf_skip_attr_cold(eng, &p, limit, &attr_fa);
                }
                if (eng->decl_is_packed)
                {
                    falign = 1u;
                }
                if (attr_fa > falign)
                {
                    falign = attr_fa;
                }
                if (falign > fr->max_align)
                {
                    fr->max_align = falign;
                }
                const uint64_t cur_bytes = (fr->bit_off + 7u) >> 3;
                const uint32_t foff = fr->is_union ? 0u : wf_checked_size(eng, (cur_bytes + falign - 1u) & ~(uint64_t)(falign - 1u));
                if (fid != 0u)
                {
                    wf_member_insert(eng, fr->sid, fid, foff, stored_ty);
                }
                const uint32_t total_f = wf_type_byte_size_fast(eng, stored_ty);
                const uint64_t end_bits = (fr->is_union ? total_f : ((uint64_t)foff + total_f)) * 8u;
                if (!fr->is_union || end_bits > fr->bit_off)
                {
                    fr->bit_off = end_bits;
                }
            }
            if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
            {
                wf_skip_attr_cold(eng, &p, limit, NULL);
            }
            if (p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            if (p == old_d)
            {
                p += 1u;
            }
        }
        if (p < limit && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
    }

    *pos_io = p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_materialize_struct_cold(WfEngine* eng, uint32_t sid)
{
    if (!(sid == 0u || sid > eng->struct_count || !eng->structs[sid].has_lazy))
    {
        if (sid <= eng->pre_hwm_struct)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
        }
        eng->structs[sid].has_lazy = false;
        const WfLazyStruct ls = eng->lazy_structs[sid];

        // If materialized from inside a function body, temporarily expose file-scope typedefs.
        const uint32_t saved_undo = eng->undo_count;
        WfBind* const saved_locals = eng->lazy_saved_locals;
        if (BUSTER_UNLIKELY(saved_undo > 0u))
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

        if (BUSTER_UNLIKELY(saved_undo > 0u))
        {
            for (uint32_t u = 0u; u < saved_undo; u += 1u)
            {
                eng->binds[eng->undo[u].ident_id] = saved_locals[u];
            }
            eng->undo_count = saved_undo;
        }
    }
}

// Iterative nested/anonymous struct/union body parser (zero recursion, defers eligible file-scope bodies lazily!).
BUSTER_WF_COLD
static uint32_t wf_parse_struct_spec_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, bool top_is_union)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;

    uint32_t attr_align = 0u;
    eng->decl_is_packed = false;
    if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
    {
        wf_skip_attr_cold(eng, &p, limit, &attr_align);
    }
    uint32_t sid = 0u;
    bool tag_existed = false;
    if (p < limit && kinds[p] == WF_TOK_IDENT)
    {
        const uint32_t tid = datas[p++];
        sid = eng->tag_struct_id[tid];
        tag_existed = (sid != 0u);
        if (sid == 0u)
        {
            if (wf_ensure_struct_cap(eng))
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
    else if (wf_ensure_struct_cap(eng))
    {
        sid = ++eng->struct_count;
        eng->structs[sid] = (WfStructInfo){ .size = 0u, .align = 1u, .first_field = 0u, .last_field = 0u, .complete = false };
    }
    else
    {
        wf_fail_cold(eng, "struct table capacity exceeded");
    }
    if (BUSTER_UNLIKELY(p < limit && wf_is_attr_tok(kinds[p])))
    {
        wf_skip_attr_cold(eng, &p, limit, &attr_align);
    }
    const bool top_packed = eng->decl_is_packed;

    if (p >= limit || kinds[p] != WF_TOK_LBRACE)
    {
        *pos_io = p;
        result = sid;
    }
    else
    {
        if (BUSTER_UNLIKELY(eng->undo_count == 0u && eng->qfn_count != 0u && tag_existed &&
                             (eng->structs[sid].complete || eng->structs[sid].has_lazy)))
        {
            wf_flush_queued_fns(eng);
        }
        // M2.5b: Defer file-scope struct/union body parsing until first field/size/align use!
        if (BUSTER_LIKELY(eng->undo_count == 0u && tile != eng->lazy_tile && tile->brace_depth[p] == 1u &&
                             sid != 0u && !eng->structs[sid].complete && !eng->structs[sid].has_lazy))
        {
            const uint32_t body_end = wf_next_bit_long(tile->rbrace_b0_mask, p + 1u, limit);
            if (body_end > p && body_end < limit && kinds[body_end] == WF_TOK_RBRACE)
            {
                const uint32_t blen = body_end - p; // includes closing `}` at body_end
                if (BUSTER_UNLIKELY(eng->lazy_tok_used + blen > eng->lazy_tok_cap))
                {
                    (void)wf_grow_lazy_toks_cold(eng, eng->lazy_tok_used + blen);
                }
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
                        if (bad != 0u)
                        {
                            defer_ok = false;
                            break;
                        }
                        uint64_t lbm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(rm, vk, v_lb);
                        while (lbm != 0u)
                        {
                            const uint32_t lp = si + (uint32_t)__builtin_ctzll(lbm);
                            lbm &= lbm - 1u;
                            const uint8_t pk = kinds[lp - 1u];
                            if (pk != WF_TOK_KW_STRUCT && pk != WF_TOK_KW_UNION)
                            {
                                defer_ok = false;
                                break;
                            }
                        }
                        if (!defer_ok)
                        {
                            break;
                        }
                        si += 64u;
                    }
                    if (defer_ok)
                    {
                        uint32_t q = body_end + 1u;
                        uint32_t post_align = 0u;
                        bool post_packed = false;
                        if (BUSTER_UNLIKELY(q < limit && wf_is_attr_tok(kinds[q])))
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
                            if (sid <= eng->pre_hwm_struct)
                            {
                                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS | BUSTER_WF_PMUT_LAZY_STRUCTS;
                            }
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
                            result = sid;
                            done = true;
                        }
                    }
                }
            }
        }
        if (!done)
        {
            p += 1u;
            wf_parse_struct_body_cold(eng, sid, &p, limit, top_is_union, top_packed, attr_align, 0u);
            *pos_io = p;
            result = sid;
        }
    }
    return result;
}

BUSTER_WF_COLD_OZ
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
        else if (k == WF_TOK_KW_UNSIGNED)
        {
            is_unsigned = true;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SIGNED)
        {
            is_unsigned = false;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_VOID)
        {
            is_void = true;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_BOOL)
        {
            is_bool = true;
            size_log2 = 0u;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_CHAR)
        {
            size_log2 = 0u;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_SHORT)
        {
            size_log2 = 1u;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT)
        {
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_LONG)
        {
            size_log2 = 3u;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_INT128)
        {
            is_i128 = true;
            size_log2 = 3u;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_FLOAT)
        {
            is_float = true;
            seen = true;
            p += 1u;
        }
        else if (k == WF_TOK_KW_DOUBLE)
        {
            is_double = true;
            seen = true;
            p += 1u;
        }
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
            if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
            {
                ty = wf_val_type(b);
                have_base = true;
                seen = true;
                p += 1u;
            }
            else
            {
                break;
            }
        }
        else
        {
            break;
        }
    }

    if (seen)
    {
        if (!have_base)
        {
            if (is_void)
            {
                ty = wf_ty_void();
            }
            else if (is_double)
            {
                ty = (size_log2 == 3u) ? wf_ty_ldouble() : wf_ty_float(true);
            }
            else if (is_float)
            {
                ty = wf_ty_float(false);
            }
            else if (is_bool)
            {
                ty = wf_ty_bool();
            }
            else if (is_i128)
            {
                ty = wf_ty_i128(is_unsigned);
            }
            else
            {
                ty = wf_ty_scalar(size_log2, is_unsigned);
            }
        }
        if (consume_stars)
        {
            while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                 kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                {
                    wf_skip_attr_cold(eng, &p, limit, NULL);
                    continue;
                }
                if (kinds[p] == WF_TOK_STAR)
                {
                    ty = wf_ty_ptr(ty, 0u);
                }
                p += 1u;
            }
        }
    }
    *pos_io = p;
    *out_type = ty;
    return seen;
}

__attribute__((noinline, minsize))
BUSTER_WF_COLD_OZ
static bool wf_parse_type_impl(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef, bool consume_stars)
{
    bool result;
    bool done = false;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    if (BUSTER_LIKELY(p + 1u < limit))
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
                if (out_static != NULL)
                {
                    *out_static = false;
                }
                if (out_extern != NULL)
                {
                    *out_extern = false;
                }
                if (out_typedef != NULL)
                {
                    *out_typedef = false;
                }
                result = true;
                done = true;
            }
            else
            {
                if (consume_stars && k1 == WF_TOK_STAR && p + 2u < limit &&
                    (kinds[p + 2u] == WF_TOK_IDENT || kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))
                {
                    *pos_io = p + 2u;
                    *out_type = wf_ty_ptr(pty, 0u);
                    eng->last_ty_extra = 0u;
                    if (out_static != NULL)
                    {
                        *out_static = false;
                    }
                    if (out_extern != NULL)
                    {
                        *out_extern = false;
                    }
                    if (out_typedef != NULL)
                    {
                        *out_typedef = false;
                    }
                    result = true;
                    done = true;
                }
            }
        }
        if (!done)
        {
            if (k0 == WF_TOK_IDENT)
            {
                const WfBind b = eng->binds[datas[p]];
                if (BUSTER_LIKELY(wf_bind_sym_kind(b) == WF_SYM_TYPEDEF))
                {
                    if (k1 == WF_TOK_IDENT || k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN || (!consume_stars && k1 == WF_TOK_STAR))
                    {
                        *pos_io = p + 1u;
                        *out_type = wf_val_type(b);
                        eng->last_ty_extra = eng->ident_ty_extra[datas[p]];
                        if (out_static != NULL)
                        {
                            *out_static = false;
                        }
                        if (out_extern != NULL)
                        {
                            *out_extern = false;
                        }
                        if (out_typedef != NULL)
                        {
                            *out_typedef = false;
                        }
                        result = true;
                        done = true;
                    }
                    else
                    {
                        if (consume_stars && k1 == WF_TOK_STAR && p + 2u < limit &&
                            (kinds[p + 2u] == WF_TOK_IDENT || kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RPAREN))
                        {
                            const uint8_t ex = eng->ident_ty_extra[datas[p]];
                            *pos_io = p + 2u;
                            *out_type = wf_ty_ptr(wf_val_type(b), 0u);
                            eng->last_ty_extra = (uint8_t)((ex & 6u) | ((ex & 8u) != 0u ? 1u : 0u));
                            if (out_static != NULL)
                            {
                                *out_static = false;
                            }
                            if (out_extern != NULL)
                            {
                                *out_extern = false;
                            }
                            if (out_typedef != NULL)
                            {
                                *out_typedef = false;
                            }
                            result = true;
                            done = true;
                        }
                    }
                }
                else
                {
                    *out_type = wf_ty_scalar(2u, false);
                    if (out_static != NULL)
                    {
                        *out_static = false;
                    }
                    if (out_extern != NULL)
                    {
                        *out_extern = false;
                    }
                    if (out_typedef != NULL)
                    {
                        *out_typedef = false;
                    }
                    result = false;
                    done = true;
                }
            }
            if (!done)
            {
                if (k0 == WF_TOK_KW_UNSIGNED && (uint32_t)(k1 - WF_TOK_KW_CHAR) <= 3u && p + 2u < limit)
                {
                    const uint8_t k2 = kinds[p + 2u];
                    const uint32_t uty = wf_ty_scalar((uint32_t)(k1 - WF_TOK_KW_CHAR), true);
                    if (k2 == WF_TOK_IDENT || k2 == WF_TOK_COMMA || k2 == WF_TOK_RPAREN || (!consume_stars && k2 == WF_TOK_STAR))
                    {
                        *pos_io = p + 2u;
                        *out_type = uty;
                        eng->last_ty_extra = 0u;
                        if (out_static != NULL)
                        {
                            *out_static = false;
                        }
                        if (out_extern != NULL)
                        {
                            *out_extern = false;
                        }
                        if (out_typedef != NULL)
                        {
                            *out_typedef = false;
                        }
                        result = true;
                        done = true;
                    }
                    else
                    {
                        if (consume_stars && k2 == WF_TOK_STAR && p + 3u < limit &&
                            (kinds[p + 3u] == WF_TOK_IDENT || kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
                        {
                            *pos_io = p + 3u;
                            *out_type = wf_ty_ptr(uty, 0u);
                            eng->last_ty_extra = 0u;
                            if (out_static != NULL)
                            {
                                *out_static = false;
                            }
                            if (out_extern != NULL)
                            {
                                *out_extern = false;
                            }
                            if (out_typedef != NULL)
                            {
                                *out_typedef = false;
                            }
                            result = true;
                            done = true;
                        }
                    }
                }
                if (!done)
                {
                    if (k0 == WF_TOK_KW_STATIC && p + 2u < limit)
                    {
                        const uint8_t k2 = kinds[p + 2u];
                        if ((k1 == WF_TOK_KW_INT || k1 == WF_TOK_KW_VOID) &&
                            (k2 == WF_TOK_IDENT || (!consume_stars && k2 == WF_TOK_STAR)))
                        {
                            *pos_io = p + 2u;
                            *out_type = k1 == WF_TOK_KW_INT ? wf_ty_scalar(2u, false) : wf_ty_void();
                            eng->last_ty_extra = 0u;
                            if (out_static != NULL)
                            {
                                *out_static = true;
                            }
                            if (out_extern != NULL)
                            {
                                *out_extern = false;
                            }
                            if (out_typedef != NULL)
                            {
                                *out_typedef = false;
                            }
                            result = true;
                            done = true;
                        }
                        else
                        {
                            if (k1 == WF_TOK_IDENT && (k2 == WF_TOK_IDENT || (!consume_stars && k2 == WF_TOK_STAR)))
                            {
                                const WfBind b = eng->binds[datas[p + 1u]];
                                if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
                                {
                                    *pos_io = p + 2u;
                                    *out_type = wf_val_type(b);
                                    eng->last_ty_extra = eng->ident_ty_extra[datas[p + 1u]];
                                    if (out_static != NULL)
                                    {
                                        *out_static = true;
                                    }
                                    if (out_extern != NULL)
                                    {
                                        *out_extern = false;
                                    }
                                    if (out_typedef != NULL)
                                    {
                                        *out_typedef = false;
                                    }
                                    result = true;
                                    done = true;
                                }
                            }
                        }
                    }
                    if (!done)
                    {
                        if (k0 == WF_TOK_KW_CONST && (k1 == WF_TOK_KW_CHAR || k1 == WF_TOK_KW_VOID) && p + 2u < limit && kinds[p + 2u] == WF_TOK_STAR)
                        {
                            const uint32_t bty = k1 == WF_TOK_KW_CHAR ? wf_ty_scalar(0u, false) : wf_ty_void();
                            if (!consume_stars)
                            {
                                *pos_io = p + 2u;
                                *out_type = bty;
                                eng->last_ty_extra = 8u;
                                if (out_static != NULL)
                                {
                                    *out_static = false;
                                }
                                if (out_extern != NULL)
                                {
                                    *out_extern = false;
                                }
                                if (out_typedef != NULL)
                                {
                                    *out_typedef = false;
                                }
                                result = true;
                                done = true;
                            }
                            else
                            {
                                if (p + 3u < limit && (kinds[p + 3u] == WF_TOK_IDENT || kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
                                {
                                    *pos_io = p + 3u;
                                    *out_type = wf_ty_ptr(bty, 0u);
                                    eng->last_ty_extra = 1u;
                                    if (out_static != NULL)
                                    {
                                        *out_static = false;
                                    }
                                    if (out_extern != NULL)
                                    {
                                        *out_extern = false;
                                    }
                                    if (out_typedef != NULL)
                                    {
                                        *out_typedef = false;
                                    }
                                    result = true;
                                    done = true;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (!done)
    {
        bool seen = false, is_unsigned = false, is_explicit_signed = false, is_static = false, is_extern = false, is_typedef = false;
        bool is_void = false, is_bool = false, is_float = false, is_double = false, is_i128 = false, have_base = false;
        bool base_const = false, ptr_const = false, top_const = false;
        bool base_vol = false, top_vol = false;
        uint32_t long_count = 0u, size_log2 = 2u, ty = wf_ty_scalar(2u, false);
        uint8_t td_ex = 0u;

        while (p < limit)
        {
            const uint8_t k = kinds[p];
            switch (k)
            {
                case WF_TOK_KW_STATIC:
                    is_static = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_EXTERN:
                    is_extern = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_TYPEDEF:
                    is_typedef = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_CONST:
                    base_const = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_VOLATILE:
                    base_vol = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_INLINE:
                    eng->decl_is_inline = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_THREAD_LOCAL:
                    eng->decl_is_tls = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_EXTENSION: p += 1u; break;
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
                case WF_TOK_KW_UNSIGNED:
                    is_unsigned = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_SIGNED:
                    is_unsigned = false;
                    is_explicit_signed = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_VOID:
                    is_void = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_BOOL:
                    is_bool = true;
                    size_log2 = 0u;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_CHAR:
                    size_log2 = 0u;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_SHORT:
                    size_log2 = 1u;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_INT:
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_LONG:
                    long_count += 1u;
                    size_log2 = 3u;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_INT128:
                    is_i128 = true;
                    size_log2 = 3u;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_FLOAT:
                    is_float = true;
                    seen = true;
                    p += 1u;
                    break;
                case WF_TOK_KW_DOUBLE:
                    is_double = true;
                    seen = true;
                    p += 1u;
                    break;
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
                if (is_void)
                {
                    ty = wf_ty_void();
                }
                else if (is_double)
                {
                    ty = (long_count > 0u) ? wf_ty_ldouble() : wf_ty_float(true);
                }
                else if (is_float)
                {
                    ty = wf_ty_float(false);
                }
                else if (is_bool)
                {
                    ty = wf_ty_bool();
                }
                else if (is_i128)
                {
                    ty = wf_ty_i128(is_unsigned);
                }
                else
                {
                    ty = wf_ty_scalar(size_log2, is_unsigned);
                }
            }
            top_const = base_const || ((td_ex & 8u) != 0u);
            top_vol = base_vol || ((td_ex & 16u) != 0u);
            ptr_const = (td_ex & 1u) != 0u;
            if (consume_stars)
            {
                while (p < limit && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                     kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
                {
                    if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                    {
                        wf_skip_attr_cold(eng, &p, limit, NULL);
                        continue;
                    }
                    if (kinds[p] == WF_TOK_STAR)
                    {
                        ptr_const = top_const;
                        top_const = false;
                        top_vol = false;
                        ty = wf_ty_ptr(ty, 0u);
                    }
                    else if (kinds[p] == WF_TOK_KW_CONST)
                    {
                        top_const = true;
                    }
                    else if (kinds[p] == WF_TOK_KW_VOLATILE)
                    {
                        top_vol = true;
                    }
                    p += 1u;
                }
            }
            eng->last_ty_extra = (uint8_t)((ptr_const ? 1u : 0u) |
                                           ((is_explicit_signed || (td_ex & 2u) != 0u) ? 2u : 0u) |
                                           ((long_count >= 2u || (td_ex & 4u) != 0u) ? 4u : 0u) |
                                           (top_const ? 8u : 0u) |
                                           (top_vol ? 16u : 0u));
        }

        *pos_io = p;
        *out_type = ty;
        if (out_static != NULL)
        {
            *out_static = is_static;
        }
        if (out_extern != NULL)
        {
            *out_extern = is_extern;
        }
        if (out_typedef != NULL)
        {
            *out_typedef = is_typedef;
        }
        result = seen;
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_parse_type(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef)
{
    return wf_parse_type_impl(eng, pos_io, limit, out_type, out_static, out_extern, out_typedef, true);
}

static inline __attribute__((always_inline)) bool wf_parse_type_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint32_t* out_type, bool* out_static, bool* out_extern, bool* out_typedef)
{
    return wf_parse_type_impl(eng, pos_io, limit, out_type, out_static, out_extern, out_typedef, false);
}

static inline __attribute__((always_inline)) uint32_t wf_load_op_for_type(uint32_t ty, uint32_t* out_sz_log2)
{
    uint32_t result;
    if ((ty & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        *out_sz_log2 = 3u;
        result = WF_MOP_LOAD_DISP;
    }
    else
    {
        const uint32_t s = ty & 3u;
        if (BUSTER_LIKELY(s >= 2u))
        {
            *out_sz_log2 = s;
            result = WF_MOP_LOAD_DISP;
        }
        else
        {
            *out_sz_log2 = 2u;
            const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
            result = s == 0u ? (uns ? WF_MOP_LOAD_DISP8U : WF_MOP_LOAD_DISP8S)
                             : (uns ? WF_MOP_LOAD_DISP16U : WF_MOP_LOAD_DISP16S);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_store_op_for_type(uint32_t ty, uint32_t* out_sz_log2)
{
    uint32_t result;
    if ((ty & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        *out_sz_log2 = 3u;
        result = WF_MOP_STORE_DISP;
    }
    else
    {
        const uint32_t s = ty & 3u;
        if (BUSTER_LIKELY(s >= 2u))
        {
            *out_sz_log2 = s;
            result = WF_MOP_STORE_DISP;
        }
        else
        {
            *out_sz_log2 = 2u;
            result = s == 0u ? WF_MOP_STORE_DISP8 : WF_MOP_STORE_DISP16;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_kind_is_val_end(uint8_t k)
{
    return k == WF_TOK_IDENT || k == WF_TOK_INT || k == WF_TOK_INT64 || k == WF_TOK_FLOAT ||
           k == WF_TOK_STR || k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET;
}

// Compact single-copy mem/imm load helper (~150 B total).
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_load_lval_slow(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t ty = wf_val_type(v);
    if (wf_val_is_imm(v))
    {
        const uint32_t sz = wf_ty_size_log2(ty);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, sz < 2u ? 2u : sz, dst_reg, 0u, 0u, 0u, wf_val_disp(v)));
    }
    else
    {
        if (BUSTER_UNLIKELY(wf_ty_is_bitfield(ty)))
        {
            wf_emit_bitfield_load_cold(eng, v, dst_reg);
        }
        else
        {
            const uint8_t base = wf_val_is_stack(v) ? WF_REG_RBP : wf_val_reg(v);
            const int32_t disp = wf_val_disp(v);
            if (BUSTER_UNLIKELY((ty & BUSTER_WF_TY_ARRAY) != 0u))
            {
                if (disp != 0 || base != dst_reg)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, base, 0u, 0u, disp));
                }
            }
            else
            {
                uint32_t sz = 2u;
                const uint32_t op = wf_load_op_for_type(ty, &sz);
                wf_emit_mop_fast(eng, wf_mop_pack(op, sz, dst_reg, base, 0u, 0u, disp));
            }
        }
    }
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

// Branch-free universal inline loader: 0 mops/bytes when already in dst_reg; 1 LUT + 1 8B store for ALL scalar/pointer/array REG/LVAL/STACK/IMM!
static inline __attribute__((always_inline)) void wf_emit_load_lval(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    const uint32_t vlo = (uint32_t)v;
    if (!BUSTER_LIKELY((vlo & 63u) == (uint32_t)dst_reg))
    {
        const uint32_t ty = vlo >> 8;
        const bool is_lval = (vlo & (uint32_t)BUSTER_WF_VAL_LVAL) != 0u;
        const bool is_ptr = (ty & BUSTER_WF_TY_PTR_MASK) != 0u;
        if (BUSTER_UNLIKELY(is_lval && !is_ptr && (ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_BITFIELD))
        {
            wf_emit_load_lval_slow(eng, v, dst_reg);
        }
        else
        {
            const bool is_arr = is_lval && (ty & BUSTER_WF_TY_ARRAY) != 0u;
            const uint32_t disp = (uint32_t)(v >> 32);
            const uint32_t tcls = is_ptr ? 3u : (ty & 7u);
            const uint32_t base_op = is_arr ? (WF_MOP_LEA_DISP | (3u << 6)) : wf_load_mop_lut[(((vlo >> 4) & 3u) << 3) | tcls];
            const uint32_t mc = eng->mop_count;
            wf_store_mop32(eng, mc, base_op | ((uint32_t)dst_reg << 8) | ((vlo & 15u) << 12), disp);
            eng->mop_count = mc + (uint32_t)(!is_arr || disp != 0u || (vlo & 15u) != (uint32_t)dst_reg);
        }
    }
}

// Shared inline compact mop helpers for .text.wf_warm_be (zero call overhead!)
static inline __attribute__((always_inline)) void wf_em_raw(WfEngine* eng, uint32_t lo, uint32_t hi)
{
    const uint32_t c = eng->mop_count;
    eng->mops[c] = (uint64_t)lo | ((uint64_t)hi << 32);
    eng->mop_count = c + 1u;
}

static inline __attribute__((always_inline)) void wf_em_rr(WfEngine* eng, uint32_t op_sz, uint32_t dst, uint32_t src)
{
    wf_em_raw(eng, op_sz | ((dst & 15u) << 8) | ((src & 15u) << 12), 0u);
}

static inline __attribute__((always_inline)) void wf_em_d(WfEngine* eng, uint32_t op_sz, uint32_t dst, uint32_t src, int32_t disp)
{
    wf_em_raw(eng, op_sz | ((dst & 15u) << 8) | ((src & 15u) << 12), (uint32_t)disp);
}

static inline __attribute__((always_inline)) void wf_em_store(WfEngine* eng, uint32_t lsz, uint32_t src, uint32_t base, int32_t disp)
{
    const uint32_t op_sz = (UINT32_C(0xE4A4A6A5) >> ((lsz & 3u) << 3)) & 0xffu;
    wf_em_d(eng, op_sz, src, base, disp);
}

BUSTER_WF_WARM_OZ
static void wf_emit_load_warm(WfEngine* eng, WfVal v, uint8_t dst_reg)
{
    wf_emit_load_lval(eng, v, dst_reg);
}

BUSTER_WF_WARM_OZ
static void wf_emit_widen32_warm(WfEngine* eng, uint32_t ty, uint8_t reg)
{
    if ((ty & 3u) < 3u)
    {
        const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
        wf_em_rr(eng, uns ? (WF_MOP_MOV_RR | (2u << 6)) : (WF_MOP_MOVSXD_RR | (3u << 6)), reg, reg);
    }
}

BUSTER_WF_WARM_OZ
static uint32_t wf_ty_ptr_warm(uint32_t base)
{
    return wf_ty_ptr(base, 0u);
}

// Unified load + optional i32->i64 widen helper for .text.wf_warm_be (zero load_lval duplication!).
BUSTER_WF_WARM_OZ
static void wf_load_widen_warm(WfEngine* eng, WfVal v, uint8_t reg, bool widen64)
{
    wf_emit_load_warm(eng, v, reg);
    const uint32_t ty = wf_val_type(v);
    if (widen64 && (ty & BUSTER_WF_TY_PTR_MASK) == 0u &&
        ((ty & BUSTER_WF_TY_UNSIGNED) == 0u || ((uint32_t)v & 0x3fu) == (uint32_t)reg))
    {
        wf_emit_widen32_warm(eng, ty, reg);
    }
}

BUSTER_WF_WARM_OZ
static void wf_emit_narrow_warm(WfEngine* eng, uint32_t ty, uint8_t reg)
{
    const uint32_t sz = ty & 3u;
    if (sz < 2u)
    {
        const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
        const uint32_t xm = sz == 0u ? (uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR)
                                     : (uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR);
        wf_em_rr(eng, xm | (2u << 6), reg, reg);
    }
}

BUSTER_WF_WARM_OZ
static uint32_t wf_ptr_stride_warm(WfEngine* eng, uint32_t ty)
{
    uint32_t result;
    const uint32_t aid = wf_ty_arr_id(ty);
    if (aid != 0u && aid <= eng->arr_count)
    {
        result = (ty & BUSTER_WF_TY_ARRAY) != 0u ? eng->arr_info[aid].elem_stride : eng->arr_info[aid].total_bytes;
    }
    else
    {
        const uint32_t depth = (ty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
        if (depth > 1u)
        {
            result = 8u;
        }
        else
        {
            if ((ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                wf_ensure_struct_parsed(eng, sid);
                result = sid <= eng->struct_count ? eng->structs[sid].size : 8u;
            }
            else
            {
                result = UINT32_C(1) << ((ty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
            }
        }
    }
    return result;
}

// Unified prefix & postfix ++/-- warm helper (covers ALL scalar ints i8..u64 AND pointers -> kills wf_emit_post_incdec_cold!).
BUSTER_WF_WARM_OZ
static WfVal wf_emit_incdec_warm(WfEngine* eng, WfVal vtop, uint32_t flags, uint8_t dst)
{
    WfVal result;
    const uint32_t vty = wf_val_type(vtop);
    const bool is_ptr = (vty & BUSTER_WF_TY_PTR_MASK) != 0u;
    const bool ok = is_ptr ? ((vty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == 0u && !wf_ty_is_ptr_wide(vty) && wf_ty_arr_id(vty) == 0u)
                           : ((vty & ~7u) == 0u);
    if (!ok || (wf_val_is_lval(vtop) && wf_val_reg(vtop) == dst))
    {
        result = UINT64_MAX;
    }
    else
    {
        const int32_t step = is_ptr ? (int32_t)wf_ptr_stride_warm(eng, vty) : 1;
        const uint32_t lsz = is_ptr ? 3u : (vty & 3u);
        const uint32_t sz = lsz < 2u ? 2u : lsz;
        const uint32_t op_sz = ((flags & 1u) != 0u ? WF_MOP_ADD_RI : WF_MOP_SUB_RI) | (sz << 6);
        const bool is_post = (flags & 2u) != 0u;
        const bool is_lv = wf_val_is_lval(vtop);
        uint8_t wr = is_lv ? (is_post ? WF_REG_R11 : dst) : wf_val_reg(vtop);
        if (is_lv)
        {
            wf_emit_load_warm(eng, vtop, dst);
        }
        if (is_post)
        {
            wf_em_rr(eng, WF_MOP_MOV_RR | (sz << 6), is_lv ? WF_REG_R11 : dst, is_lv ? dst : wr);
        }
        wf_em_d(eng, op_sz, wr, 0u, step);
        if (lsz < 2u)
        {
            wf_emit_narrow_warm(eng, vty, wr);
        }
        if (is_lv)
        {
            wf_em_store(eng, lsz, wr, wf_val_reg(vtop), wf_val_disp(vtop));
        }
        result = wf_val_pack((is_post || is_lv) ? dst : wr, 0u, vty, 0);
    }
    return result;
}

// Unified fast type-specifier parser (zero &q/&ex escape -> zero stack canary in callers!):
// Returns ((uint64_t)next_q << 32) | ((uint64_t)ex << 24) | ty, or UINT64_MAX on failure.
BUSTER_WF_WARM_OZ
static uint64_t wf_parse_fast_type_warm(WfEngine* eng, uint32_t q, uint32_t end)
{
    uint64_t result;
    bool done = false;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    bool top_c = false;
    bool top_v = false;
    bool ptr_c = false;
    uint8_t ex = 0u;
    while (q < end && (kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT))
    {
        if (kinds[q] == WF_TOK_KW_CONST)
        {
            top_c = true;
        }
        else if (kinds[q] == WF_TOK_KW_VOLATILE)
        {
            top_v = true;
        }
        q += 1u;
    }
    if (q >= end)
    {
        result = UINT64_MAX;
    }
    else
    {
        uint32_t ty = UINT32_MAX;
        const uint8_t tk = kinds[q];
        if (tk == WF_TOK_IDENT)
        {
            const uint32_t tid = datas[q];
            const WfBind tb = eng->binds[tid];
            const uint32_t tty = wf_val_type(tb);
            if (wf_bind_sym_kind(tb) == WF_SYM_TYPEDEF && (tty & BUSTER_WF_TY_ARRAY) == 0u &&
                !wf_ty_is_i128(tty) && !wf_ty_is_ldouble(tty) && !wf_ty_is_fnptr(tty))
            {
                ty = tty;
                ex = eng->ident_ty_extra[tid];
                ptr_c = (ex & 1u) != 0u;
                if ((ex & 8u) != 0u)
                {
                    top_c = true;
                }
                if ((ex & 16u) != 0u)
                {
                    top_v = true;
                }
                q += 1u;
            }
        }
        else if (tk == WF_TOK_KW_UNSIGNED || tk == WF_TOK_KW_SIGNED)
        {
            const uint32_t uf = (tk == WF_TOK_KW_UNSIGNED) ? BUSTER_WF_TY_UNSIGNED : 0u;
            q += 1u;
            const uint32_t k2 = (q < end) ? (uint32_t)(kinds[q] - WF_TOK_KW_CHAR) : 99u;
            ty = (k2 < 4u) ? (k2 | uf) : (2u | uf);
            q += (uint32_t)(k2 < 4u);
            if (k2 == 3u && q < end && kinds[q] == WF_TOK_KW_LONG)
            {
                q += 1u;
            }
            if (q < end && kinds[q] == WF_TOK_KW_INT)
            {
                q += 1u;
            }
        }
        else if (tk == WF_TOK_KW_LONG)
        {
            q += 1u;
            ty = 3u;
            if (q < end && kinds[q] == WF_TOK_KW_LONG)
            {
                q += 1u;
            }
            if (q < end && kinds[q] == WF_TOK_KW_INT)
            {
                q += 1u;
            }
            else if (q < end && kinds[q] == WF_TOK_KW_UNSIGNED)
            {
                ty |= BUSTER_WF_TY_UNSIGNED;
                q += 1u;
            }
            else if (q < end && kinds[q] == WF_TOK_KW_DOUBLE)
            {
                result = UINT64_MAX;
                done = true;
            }
        }
        else if (tk == WF_TOK_KW_STRUCT && q + 1u < end && kinds[q + 1u] == WF_TOK_IDENT)
        {
            const uint32_t sid = eng->tag_struct_id[datas[q + 1u]];
            if (sid > 0u && sid <= eng->struct_count)
            {
                ty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                q += 2u;
            }
        }
        else if ((uint32_t)(tk - WF_TOK_KW_VOID) < 36u)
        {
            const uint32_t e = wf_decl_kw_ty[tk - WF_TOK_KW_VOID];
            if (e != 0u)
            {
                ty = e - 1u;
                q += 1u;
            }
        }
        if (!done)
        {
            if (ty == UINT32_MAX)
            {
                result = UINT64_MAX;
            }
            else
            {
                while (q < end && (kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[q] == WF_TOK_KW_CONST)
                    {
                        top_c = true;
                    }
                    else if (kinds[q] == WF_TOK_KW_VOLATILE)
                    {
                        top_v = true;
                    }
                    q += 1u;
                }
                const uint32_t out_ex = (uint32_t)((ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u) | (top_v ? 16u : 0u));
                result = ((uint64_t)q << 32) | ((uint64_t)out_ex << 24) | (uint64_t)(ty & BUSTER_WF_TY_MASK);
            }
        }
    }
    return result;
}

// A conditional expression's arm of this type is passed by address: an aggregate, an __int128 or a long double.
static inline __attribute__((always_inline)) bool wf_ty_tern_in_memory(uint32_t ty)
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
    if (d != 0)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, b, 0u, 0u, d));
    }
    else if (b != dst_reg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, b, 0u, 0u, 0));
    }
}

static inline bool wf_ty_is_vector(const WfEngine* eng, uint32_t ty)
{
    bool result;
    if ((ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_STRUCT)
    {
        result = false;
    }
    else
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        result = sid > 0u && sid <= eng->struct_count && eng->structs[sid].is_vector;
    }
    return result;
}

static inline uint32_t wf_vec_elem_ty(const WfEngine* eng, uint32_t ty)
{
    const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return (sid > 0u && sid <= eng->struct_count) ? eng->structs[sid].vec_elem_ty : wf_ty_scalar(0u, false);
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_make_vector_type_cold(WfEngine* eng, uint32_t elem_ty, uint32_t vec_bytes, uint32_t vec_align)
{
    uint32_t result;
    bool done = false;
    const uint32_t al = vec_align != 0u ? vec_align : vec_bytes;
    for (uint32_t i = 0u; i < eng->vec_type_count; i += 1u)
    {
        const uint32_t sid = eng->vec_type_cache[i];
        if (eng->structs[sid].size == vec_bytes && eng->structs[sid].align == al && eng->structs[sid].vec_elem_ty == elem_ty)
        {
            result = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
            done = true;
            break;
        }
    }
    if (!done)
    {
        if (!wf_ensure_struct_cap(eng))
        {
            wf_fail_cold(eng, "struct table capacity exceeded");
            result = elem_ty;
        }
        else
        {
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
            if (eng->vec_type_count < 128u)
            {
                eng->vec_type_cache[eng->vec_type_count++] = sid;
            }
            result = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
        }
    }
    return result;
}

#include <buster/compiler/c_wavefront_c17_cold.c>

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
    if (wf_ty_is_ldouble(rty) && !wf_ty_is_ldouble(fty))
    {
        v = wf_emit_cast_cold(eng, v, rty, WF_REG_RAX);
    }
    else if (wf_ty_is_i128(rty) && !wf_ty_is_i128(fty))
    {
        v = wf_emit_i128_cast_cold(eng, v, rty, WF_REG_RAX);
    }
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

// The value of the hex digits of a \u or \U escape at sp[*i_io], at most max_digits of them; advances *i_io past them.
static inline uint32_t wf_ucn_hex(const uint8_t* sp, uint32_t* i_io, uint32_t slen, uint32_t max_digits)
{
    uint32_t i = *i_io;
    uint32_t v = 0u;
    for (uint32_t k = 0u; k < max_digits && i < slen && wf_hex_lut[sp[i]] != 0u; k += 1u)
    {
        v = (v << 4) | (uint32_t)(wf_hex_lut[sp[i]] - 1u);
        i += 1u;
    }
    *i_io = i;
    return v;
}

// Writes code point cp as UTF-8 to dp when dp is not NULL; returns its length in bytes.
static inline uint32_t wf_utf8_put(uint8_t* dp, uint32_t cp)
{
    uint8_t b[4];
    uint32_t n;
    if (cp < 0x80u)
    {
        b[0] = (uint8_t)cp;
        n = 1u;
    }
    else if (cp < 0x800u)
    {
        b[0] = (uint8_t)(0xc0u | (cp >> 6));
        b[1] = (uint8_t)(0x80u | (cp & 0x3fu));
        n = 2u;
    }
    else if (cp < 0x10000u)
    {
        b[0] = (uint8_t)(0xe0u | (cp >> 12));
        b[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        b[2] = (uint8_t)(0x80u | (cp & 0x3fu));
        n = 3u;
    }
    else
    {
        b[0] = (uint8_t)(0xf0u | ((cp >> 18) & 0x07u));
        b[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3fu));
        b[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3fu));
        b[3] = (uint8_t)(0x80u | (cp & 0x3fu));
        n = 4u;
    }
    if (dp != NULL)
    {
        memcpy(dp, b, n);
    }
    return n;
}

BUSTER_WF_PRESERVE_COLD static uint32_t wf_unescape_wide_cold(const uint8_t* sp, uint32_t slen, uint32_t width, uint8_t* dp, uint32_t dp_cap, uint32_t* out_range);

// wf_unescape_wide_cold's *out_range bits: a \x escape, or an octal escape, whose value does not fit a code unit.
#define BUSTER_WF_ESC_RANGE_HEX 1u
#define BUSTER_WF_ESC_RANGE_OCT 2u

// A narrow or u8 string literal's \x or octal escape whose value does not fit a byte fails the unit with clang's
// diagnostic (#5429).
BUSTER_WF_PRESERVE_COLD
static void wf_esc_hex_range_fail_cold(WfEngine* eng)
{
    wf_fail_cold(eng, "hex escape sequence out of range in a string literal");
}

BUSTER_WF_PRESERVE_COLD
static void wf_esc_oct_range_fail_cold(WfEngine* eng)
{
    wf_fail_cold(eng, "octal escape sequence out of range in a string literal");
}

// A narrow or u8 string literal piece with a universal character name, decoded by wf_unescape_wide_cold as width 1
// (#5345): returns its byte count, writing the bytes to dp when it is not NULL, and fails the unit for a \x or octal
// escape past a byte (#5429).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_ucn_narrow_cold(WfEngine* eng, const uint8_t* sp, uint32_t slen, uint8_t* dp)
{
    uint32_t range = 0u;
    const uint32_t result = wf_unescape_wide_cold(sp, slen, 1u, dp, dp != NULL ? UINT32_MAX : 0u, &range);
    if ((range & BUSTER_WF_ESC_RANGE_HEX) != 0u)
    {
        wf_esc_hex_range_fail_cold(eng);
    }
    if ((range & BUSTER_WF_ESC_RANGE_OCT) != 0u)
    {
        wf_esc_oct_range_fail_cold(eng);
    }
    return result;
}

// The bytes of a narrow or u8 string literal piece's body, sp[0, slen), without the terminating NUL, written to dp
// when it is not NULL; returns their count. A \x or octal escape whose value does not fit a byte fails the unit, as
// clang refuses it (#5429).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_str_cold(WfEngine* eng, const uint8_t* sp, uint32_t slen, uint8_t* dp)
{
    uint32_t result;
    bool done = false;
    if (slen == 0u)
    {
        result = 0u;
    }
    else
    {
        const __m512i vbs = _mm512_set1_epi8('\\');
        uint32_t out = 0u;
        uint32_t i = 0u;
        // Fast 64-byte AVX-512 no-backslash scan & copy (handles ~98% of string literals in 1-2 vector ops, zero-write when dp==NULL!).
        if (BUSTER_LIKELY(slen <= 64u))
        {
            const __mmask64 km = slen == 64u ? ~(__mmask64)0 : ((__mmask64)((UINT64_C(1) << slen) - 1u));
            const __m512i v = _mm512_maskz_loadu_epi8(km, sp);
            const uint64_t bm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(km, v, vbs);
            if (BUSTER_LIKELY(bm == 0u))
            {
                if (dp != NULL)
                {
                    _mm512_mask_storeu_epi8(dp, km, v);
                }
                result = slen;
                done = true;
            }
            else
            {
                const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
                if (first_bs > 0u)
                {
                    if (dp != NULL)
                    {
                        _mm512_mask_storeu_epi8(dp, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
                    }
                    i = first_bs;
                    out = first_bs;
                }
            }
        }
        else
        {
            while (i + 64u <= slen)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(sp + i));
                const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
                if (BUSTER_LIKELY(bm == 0u))
                {
                    if (dp != NULL)
                    {
                        _mm512_storeu_si512((void*)(dp + out), v);
                    }
                    i += 64u;
                    out += 64u;
                    continue;
                }
                const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
                if (first_bs > 0u)
                {
                    if (dp != NULL)
                    {
                        _mm512_mask_storeu_epi8(dp + out, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
                    }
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
                if (BUSTER_LIKELY(bm == 0u))
                {
                    if (dp != NULL)
                    {
                        _mm512_mask_storeu_epi8(dp + out, km, v);
                    }
                    result = out + rem;
                    done = true;
                }
                else
                {
                    const uint32_t first_bs = (uint32_t)__builtin_ctzll(bm);
                    if (first_bs > 0u)
                    {
                        if (dp != NULL)
                        {
                            _mm512_mask_storeu_epi8(dp + out, (__mmask64)((UINT64_C(1) << first_bs) - 1u), v);
                        }
                        i += first_bs;
                        out += first_bs;
                    }
                }
            }
        }
        if (!done)
        {
            while (i < slen)
            {
                uint8_t c = sp[i++];
                if (c == '\\' && i < slen)
                {
                    const uint8_t e = sp[i++];
                    if (e == '\n')
                    {
                        continue;
                    }
                    if (e == '\r' && i < slen && sp[i] == '\n')
                    {
                        i += 1u;
                        continue;
                    }
                    if (e == 'n')
                    {
                        c = '\n';
                    }
                    else if (e == 'r')
                    {
                        c = '\r';
                    }
                    else if (e == 't')
                    {
                        c = '\t';
                    }
                    else if (e == 'a')
                    {
                        c = '\a';
                    }
                    else if (e == 'b')
                    {
                        c = '\b';
                    }
                    else if (e == 'f')
                    {
                        c = '\f';
                    }
                    else if (e == 'v')
                    {
                        c = '\v';
                    }
                    else if (e == '\\')
                    {
                        c = '\\';
                    }
                    else if (e == '\'')
                    {
                        c = '\'';
                    }
                    else if (e == '"')
                    {
                        c = '"';
                    }
                    else if (e == '?')
                    {
                        c = '?';
                    }
                    else if (e == 'x')
                    {
                        uint32_t v = 0u;
                        // A value past a byte stops the scan before v can wrap, and fails the unit.
                        while (i < slen && v <= 0xffu)
                        {
                            const uint32_t h = wf_hex_lut[sp[i]];
                            if (h == 0u)
                            {
                                break;
                            }
                            v = (v << 4) | (h - 1u);
                            i += 1u;
                        }
                        if (BUSTER_UNLIKELY(v > 0xffu))
                        {
                            wf_esc_hex_range_fail_cold(eng);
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
                        if (BUSTER_UNLIKELY(v > 0xffu))
                        {
                            wf_esc_oct_range_fail_cold(eng);
                        }
                        c = (uint8_t)v;
                    }
                    else if (e == 'u' || e == 'U')
                    {
                        // A universal character name is its code point's UTF-8 sequence (#5345): the literal is decoded
                        // again, from its start, by the shared decoder, which this loop needs no registers for.
                        out = wf_unescape_ucn_narrow_cold(eng, sp, slen, dp);
                        break;
                    }
                    else
                    {
                        c = e;
                    }
                }
                if (dp != NULL)
                {
                    dp[out] = c;
                }
                out += 1u;
            }
            result = out;
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_leaf_slow(WfEngine* eng, uint32_t tok_i, uint8_t scratch_reg)
{
    WfVal result;
    bool done = false;
    const uint8_t k = eng->tile->kind[tok_i];
    const uint32_t d = eng->tile->data[tok_i];
    if (k == WF_TOK_INT || k == WF_TOK_CHAR)
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)d);
    }
    else
    {
        if (k == WF_TOK_INT64)
        {
            if (d < eng->i64_count)
            {
                const uint64_t val = eng->i64_pool[d];
                const uint32_t ty = eng->i64_type[d];
                if (wf_ty_size_log2(ty) == 2u)
                {
                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ty, (int32_t)(uint32_t)val);
                }
                else
                {
                    result = wf_pack_or_emit_i64(eng, ty, val, scratch_reg);
                }
                done = true;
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
                result = wf_val_pack(scratch_reg, 0u, wf_ty_float(!is_f32), 0);
                done = true;
            }
        }
        else if (k == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[d];
            if (wf_bind_is_fast(b))
            {
                result = b;
                done = true;
            }
            else
            {
                const uint32_t bk = wf_bind_sym_kind(b);
                if (bk == WF_SYM_GLOBAL_DATA || bk == WF_SYM_GLOBAL_RODATA || bk == WF_SYM_GLOBAL_BSS)
                {
                    const uint32_t bty = wf_val_type(b);
                    const uint32_t bsym = (uint32_t)(b >> 32);
                    const uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[d];
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, scratch_reg, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                    const uint32_t fl = (bty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
                    result = wf_val_pack(scratch_reg, fl, bty, 0);
                    done = true;
                }
                else
                {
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
                        result = wf_val_pack(scratch_reg, fl, bty, 0);
                        done = true;
                    }
                    else
                    {
                        if (bk == WF_SYM_FUNC || eng->ident_sym_idx[d] != 0u)
                        {
                            uint32_t sym_idx = eng->ident_sym_idx[d];
                            if (sym_idx == 0u)
                            {
                                sym_idx = wf_add_sym_id(eng, d, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
                                wf_set_ident_sym_idx(eng, d, sym_idx);
                            }
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, scratch_reg, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
                            result = wf_val_pack(scratch_reg, 0u, wf_ty_fnptr(wf_val_type(b)), 0);
                            done = true;
                        }
                    }
                }
            }
        }
        else if (k == WF_TOK_STR && wf_str_maybe_wide(eng->src[d - 1u]) && wf_str_lit_char_width(eng, d) > 1u)
        {
            uint32_t sp = tok_i;
            result = wf_emit_wide_str_cold(eng, &sp, tok_i + 1u, scratch_reg);
            done = true;
        }
        else if (k == WF_TOK_STR)
        {
            const uint32_t soff = d + 1u;
            const uint32_t roff = eng->rodata_used;
            const uint8_t* const sp = eng->src + soff;
            uint8_t* const dp = eng->rodata + roff;
            bool fast_done = false;
            if (BUSTER_LIKELY((uint64_t)soff + 64u <= (uint64_t)eng->src_arena_cap && roff + 64u <= eng->rodata_cap))
            {
                const __m512i v = _mm512_loadu_si512((const void*)sp);
                const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
                const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                if (BUSTER_LIKELY(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm)))))
                {
                    const uint32_t slen = (uint32_t)__builtin_ctzll(qm);
                    _mm512_storeu_si512((void*)dp, v);
                    dp[slen] = 0;
                    eng->rodata_used = roff + slen + 1u;
                    fast_done = true;
                }
            }
            if (BUSTER_UNLIKELY(!fast_done))
            {
                const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
                const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
                if (roff + slen + 1u <= eng->rodata_cap)
                {
                    const uint32_t ulen = wf_unescape_str_cold(eng, sp, slen, dp);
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
            result = wf_val_pack(scratch_reg, 0u, wf_ty_ptr(wf_ty_scalar(0u, false), 0u), 0);
            done = true;
        }
        if (!done)
        {
            result = wf_val_pack(scratch_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) WfVal wf_leaf_val(WfEngine* eng, uint32_t tok_i, uint8_t scratch_reg)
{
    WfVal result;
    bool done = false;
    const uint8_t k = eng->tile->kind[tok_i];
    const uint32_t d = eng->tile->data[tok_i];
    if (k == WF_TOK_INT)
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)d);
    }
    else
    {
        if (BUSTER_LIKELY(k == WF_TOK_IDENT))
        {
            const WfBind b = eng->binds[d];
            if (BUSTER_LIKELY(wf_bind_is_fast(b)))
            {
                result = b;
                done = true;
            }
        }
        if (!done)
        {
            result = wf_leaf_slow(eng, tok_i, scratch_reg);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_post_incdec_cold(WfEngine* eng, WfVal lhs, bool is_inc, uint8_t dst_reg)
{
    WfVal result;
    const uint32_t lty = wf_val_type(lhs);
    const uint32_t clean_ty = wf_ty_strip_bitfield(lty);
    if (wf_ty_is_i128(clean_ty))
    {
        result = wf_emit_i128_post_incdec_cold(eng, lhs, is_inc);
    }
    else
    {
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
                if (is_f64)
                {
                    wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
                }
                wf_emit_fp_arith_cold(eng, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, lreg, lreg, WF_REG_R11);
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, lreg, 0u, 0u, 0u, step));
            }
            result = wf_val_pack(old_r, 0u, clean_ty, 0);
        }
        else
        {
            const bool is_stk = wf_val_is_stack(lhs);
            const uint8_t breg = is_stk ? WF_REG_RBP : wf_val_reg(lhs);
            const int32_t disp = wf_val_disp(lhs);
            uint8_t old_r = dst_reg;
            if (!is_stk && old_r == breg)
            {
                old_r = (breg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
            }
            uint8_t tmp_r = WF_REG_R11;
            if (tmp_r == old_r || (!is_stk && tmp_r == breg))
            {
                tmp_r = WF_REG_RCX;
                if (tmp_r == old_r || (!is_stk && tmp_r == breg))
                {
                    tmp_r = WF_REG_RDX;
                }
            }
            wf_emit_load_lval(eng, lhs, old_r);
            if (wf_ty_is_float(clean_ty))
            {
                const bool is_f64 = wf_ty_is_f64(clean_ty);
                if (is_f64)
                {
                    wf_emit_movabs_i64_cold(eng, tmp_r, UINT64_C(0x3ff0000000000000));
                }
                else
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, tmp_r, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
                }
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
            result = wf_val_pack(old_r, 0u, clean_ty, 0);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_eval_sizeof_size_cold(WfEngine* eng, uint32_t p, uint32_t end, bool is_align, uint32_t* out_next)
{
    uint32_t result;
    bool done = false;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    p += 1u; // skip sizeof / _Alignof
    while (p < end && kinds[p] == WF_TOK_KW_EXTENSION)
    {
        p += 1u;
    }
    uint32_t sz = 4u;
    // Ultra-fast 1-ZMM lane for `sizeof("...")` (e.g. str8_lit / str8_lit_comp / ZYDIS_MAKE_SHORTSTRING — ~10K hits on raddbg!):
    if (BUSTER_UNLIKELY(!is_align && p + 2u < end && kinds[p] == WF_TOK_LPAREN &&
                         kinds[p + 1u] == WF_TOK_STR && kinds[p + 2u] == WF_TOK_RPAREN &&
                         !(p + 3u < end && kinds[p + 3u] == WF_TOK_LBRACKET)))
    {
        const uint32_t sd = datas[p + 1u];
        const uint8_t pc = sd > 0u ? eng->src[sd - 1u] : 0u;
        if (BUSTER_LIKELY(pc != 'L' && pc != 'U' && pc != 'u'))
        {
            const __m512i v = _mm512_loadu_si512((const void*)(eng->src + sd + 1u));
            const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
            const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
            if (BUSTER_LIKELY(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm)))))
            {
                if (out_next != NULL)
                {
                    *out_next = p + 3u;
                }
                result = (uint32_t)__builtin_ctzll(qm) + 1u;
                done = true;
            }
            else
            {
                const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, sd, eng->src_arena_cap) - sd);
                const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
                if (out_next != NULL)
                {
                    *out_next = p + 3u;
                }
                result = wf_unescape_str_cold(eng, eng->src + sd + 1u, slen, NULL) + 1u;
                done = true;
            }
        }
    }
    if (!done)
    {
        if (p < end && kinds[p] == WF_TOK_LPAREN)
        {
            uint32_t q = p + 1u;
            uint32_t d = 1u;
            while (q < end && d > 0u)
            {
                if (kinds[q] == WF_TOK_LPAREN)
                {
                    d += 1u;
                }
                else if (kinds[q] == WF_TOK_RPAREN)
                {
                    d -= 1u;
                }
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
                sz = is_align ? wf_type_align(eng, ty) : wf_type_byte_size_fast(eng, ty);
                p = q;
            }
            else if (cn == q && q < end && kinds[q] == WF_TOK_LBRACE)
            {
                // Compound literal `sizeof (T){...}` (plus any postfix `.f` / `[i]`)
                uint32_t uend = q + 1u;
                uint32_t bd = 1u;
                while (uend < end && bd > 0u)
                {
                    if (kinds[uend] == WF_TOK_LBRACE)
                    {
                        bd += 1u;
                    }
                    else if (kinds[uend] == WF_TOK_RBRACE)
                    {
                        bd -= 1u;
                    }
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
                            if (kinds[uend] == WF_TOK_LBRACKET)
                            {
                                b2 += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RBRACKET)
                            {
                                b2 -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                    else
                    {
                        break;
                    }
                }
                uint32_t str_sz = 0u;
                const uint32_t ety = wf_infer_expr_type_cold(eng, p, uend, &str_sz);
                sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size_fast(eng, ety));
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
                            if (kinds[uend] == WF_TOK_LBRACKET)
                            {
                                b2 += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RBRACKET)
                            {
                                b2 -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                    else if (kinds[uend] == WF_TOK_LPAREN)
                    {
                        uend += 1u;
                        uint32_t p2 = 1u;
                        while (uend < end && p2 > 0u)
                        {
                            if (kinds[uend] == WF_TOK_LPAREN)
                            {
                                p2 += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RPAREN)
                            {
                                p2 -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                    else if (kinds[uend] == WF_TOK_INC || kinds[uend] == WF_TOK_DEC)
                    {
                        uend += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
                uint32_t str_sz = 0u;
                const uint32_t ety = wf_infer_expr_type_cold(eng, uend == q ? p + 1u : p, uend == q ? rp : uend, &str_sz);
                sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size_fast(eng, ety));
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
                        if (kinds[uend] == WF_TOK_LPAREN)
                        {
                            d += 1u;
                        }
                        else if (kinds[uend] == WF_TOK_RPAREN)
                        {
                            d -= 1u;
                        }
                        uend += 1u;
                    }
                    if (uend < end && kinds[uend] == WF_TOK_LBRACE)
                    {
                        uend += 1u;
                        uint32_t bd = 1u;
                        while (uend < end && bd > 0u)
                        {
                            if (kinds[uend] == WF_TOK_LBRACE)
                            {
                                bd += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RBRACE)
                            {
                                bd -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                }
                else if (kinds[uend] == WF_TOK_STR)
                {
                    while (uend < end && kinds[uend] == WF_TOK_STR)
                    {
                        uend += 1u;
                    }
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
                            if (kinds[uend] == WF_TOK_LBRACKET)
                            {
                                bd += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RBRACKET)
                            {
                                bd -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                    else if (kinds[uend] == WF_TOK_LPAREN)
                    {
                        uend += 1u;
                        uint32_t pd = 1u;
                        while (uend < end && pd > 0u)
                        {
                            if (kinds[uend] == WF_TOK_LPAREN)
                            {
                                pd += 1u;
                            }
                            else if (kinds[uend] == WF_TOK_RPAREN)
                            {
                                pd -= 1u;
                            }
                            uend += 1u;
                        }
                    }
                    else if (kinds[uend] == WF_TOK_INC || kinds[uend] == WF_TOK_DEC)
                    {
                        uend += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            uint32_t str_sz = 0u;
            const uint32_t ety = wf_infer_expr_type_cold(eng, u0, uend, &str_sz);
            sz = is_align ? (str_sz != 0u ? 1u : wf_type_align(eng, ety)) : (str_sz != 0u ? str_sz : wf_type_byte_size_fast(eng, ety));
            p = uend;
        }
        if (out_next != NULL)
        {
            *out_next = p;
        }
        result = sz;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_sizeof_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t* out_next)
{
    const bool is_align = (eng->tile->kind[p] == WF_TOK_KW_ALIGNOF);
    const uint32_t sz = wf_eval_sizeof_size_cold(eng, p, end, is_align, out_next);
    return wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)sz);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_unary_op(WfEngine* eng, uint8_t kind, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    bool done = false;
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
            if (d != 0)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, dst_reg, r, 0u, 0u, d));
            }
            else if (r != dst_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, r, 0u, 0u, 0));
            }
        }
        else
        {
            const uint8_t r = wf_val_reg(rhs);
            if (r != dst_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, r, 0u, 0u, 0));
            }
            result = wf_val_pack(dst_reg, 0u, (rty & BUSTER_WF_TY_ARRAY) != 0u ? ((rty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR) : rty, 0);
            done = true;
        }
        if (!done)
        {
            if ((rty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(rty) != 0u)
            {
                result = wf_val_pack(dst_reg, 0u, (rty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR, 0);
            }
            else
            {
                result = wf_val_pack(dst_reg, 0u, wf_ty_ptr(rty, 0u), 0);
            }
        }
    }
    else
    {
        if (kind == WF_TOK_STAR)
        {
            wf_emit_load_lval(eng, rhs, dst_reg);
            if (wf_ty_is_fnptr(rty) && (rty & 3u) == 3u)
            {
                // Dereferencing a direct function pointer produces a function designator (decays back to the fn address, NEVER loads code bytes!).
                result = wf_val_pack(dst_reg, 0u, rty, 0);
            }
            else
            {
                const uint32_t dty = wf_ty_deref_ext(eng, rty);
                const uint32_t fl = (dty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL;
                result = wf_val_pack(dst_reg, fl, dty, 0);
            }
        }
        else
        {
            if (wf_ty_is_i128(rty))
            {
                result = wf_emit_i128_unary_cold(eng, kind, rhs, dst_reg);
            }
            else
            {
                if (wf_ty_is_vector(eng, rty))
                {
                    result = wf_emit_vec_unary_cold(eng, kind, rhs);
                }
                else
                {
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
                                if (is_f64)
                                {
                                    wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
                                }
                                else
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
                                }
                                wf_emit_fp_arith_cold(eng, kind == WF_TOK_INC ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, r, r, WF_REG_R11);
                            }
                            else
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, r, 0u, 0u, 0u, step));
                                if (sz == 0u)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, r, r, 0u, 0u, 0));
                                }
                                else if (sz == 1u)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, r, r, 0u, 0u, 0));
                                }
                            }
                            result = wf_val_pack(r, 0u, rty, 0);
                        }
                        else
                        {
                            const bool is_stk = wf_val_is_stack(rhs);
                            const uint8_t breg = is_stk ? WF_REG_RBP : wf_val_reg(rhs);
                            uint8_t vreg = dst_reg;
                            if (!is_stk && vreg == breg)
                            {
                                vreg = (breg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                            }
                            wf_emit_load_lval(eng, rhs, vreg);
                            if (wf_ty_is_float(rty))
                            {
                                const bool is_f64 = wf_ty_is_f64(rty);
                                if (is_f64)
                                {
                                    wf_emit_movabs_i64_cold(eng, WF_REG_R11, UINT64_C(0x3ff0000000000000));
                                }
                                else
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_R11, 0u, 0u, 0u, (int32_t)UINT32_C(0x3f800000)));
                                }
                                wf_emit_fp_arith_cold(eng, kind == WF_TOK_INC ? WF_TOK_PLUS : WF_TOK_MINUS, is_f64, vreg, vreg, WF_REG_R11);
                            }
                            else
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(aop, rsz, vreg, 0u, 0u, 0u, step));
                                if (sz == 0u)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, vreg, vreg, 0u, 0u, 0));
                                }
                                else if (sz == 1u)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack((rty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, vreg, vreg, 0u, 0u, 0));
                                }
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
                            result = wf_val_pack(dst_reg, 0u, rty, 0);
                        }
                    }
                    else
                    {
                        if (wf_ty_is_ldouble(rty))
                        {
                            if (kind == WF_TOK_MINUS)
                            {
                                result = wf_emit_ldouble_neg_cold(eng, rhs);
                            }
                            else
                            {
                                if (kind == WF_TOK_LNOT)
                                {
                                    const WfVal d = wf_emit_ldouble_cast_cold(eng, rhs, wf_ty_float(true), dst_reg);
                                    wf_emit_fp_to_bool_cold(eng, true, dst_reg, wf_val_reg(d), true);
                                    result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                }
                                else
                                {
                                    result = rhs;
                                }
                            }
                        }
                        else
                        {
                            if (wf_val_is_imm(rhs) && !wf_ty_is_float(rty))
                            {
                                const int32_t v = wf_val_disp(rhs);
                                if (kind == WF_TOK_LNOT)
                                {
                                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), v == 0 ? 1 : 0);
                                    done = true;
                                }
                                else
                                {
                                    if (kind == WF_TOK_PLUS)
                                    {
                                        result = rhs;
                                        done = true;
                                    }
                                    else
                                    {
                                        if (kind == WF_TOK_MINUS || kind == WF_TOK_BITNOT)
                                        {
                                            const uint32_t sz = wf_ty_size_log2(rty);
                                            if (sz < 3u)
                                            {
                                                const uint32_t pty = sz < 2u ? wf_ty_scalar(2u, false) : rty;
                                                const int32_t res = (kind == WF_TOK_MINUS) ? (int32_t)(0u - (uint32_t)v) : ~v;
                                                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, pty, res);
                                                done = true;
                                            }
                                            else
                                            {
                                                const uint64_t v64 = (uint64_t)(int64_t)v;
                                                const uint64_t r64 = (kind == WF_TOK_MINUS) ? (0u - v64) : ~v64;
                                                result = wf_pack_or_emit_i64(eng, rty, r64, dst_reg);
                                                done = true;
                                            }
                                        }
                                    }
                                }
                            }
                            if (!done)
                            {
                                wf_emit_load_lval(eng, rhs, dst_reg);
                                if (wf_ty_is_float(rty))
                                {
                                    const bool is_f64 = wf_ty_is_f64(rty);
                                    if (kind == WF_TOK_MINUS)
                                    {
                                        wf_emit_fp_neg_cold(eng, is_f64, dst_reg, dst_reg);
                                        result = wf_val_pack(dst_reg, 0u, rty, 0);
                                    }
                                    else
                                    {
                                        if (kind == WF_TOK_LNOT)
                                        {
                                            wf_emit_fp_to_bool_cold(eng, is_f64, dst_reg, dst_reg, true);
                                            result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                        }
                                        else
                                        {
                                            result = wf_val_pack(dst_reg, 0u, rty, 0);
                                        }
                                    }
                                }
                                else
                                {
                                    const uint32_t sz = wf_ty_size_log2(rty);
                                    const uint32_t rsz = sz < 2u ? 2u : sz;
                                    if (kind == WF_TOK_MINUS)
                                    {
                                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NEG_R, rsz, dst_reg, 0u, 0u, 0u, 0));
                                        result = wf_val_pack(dst_reg, 0u, rty, 0);
                                    }
                                    else
                                    {
                                        if (kind == WF_TOK_BITNOT)
                                        {
                                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_NOT_R, rsz, dst_reg, 0u, 0u, 0u, 0));
                                            result = wf_val_pack(dst_reg, 0u, rty, 0);
                                        }
                                        else
                                        {
                                            if (kind == WF_TOK_LNOT)
                                            {
                                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, dst_reg, dst_reg, 0u, 0u, 0));
                                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_E, 0u, 0));
                                                result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                            }
                                            else
                                            {
                                                result = wf_val_pack(dst_reg, 0u, rty, 0);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_assign_agg_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty)
{
    WfVal result;
    const bool lhs_stack = wf_val_is_stack(lhs);
    const uint8_t lhs_reg = wf_val_reg(lhs);
    if ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        WfVal src = rhs;
        if (kind != WF_TOK_ASSIGN && wf_ty_is_vector(eng, lty))
        {
            uint8_t base_op = WF_TOK_PLUS;
            if (kind == WF_TOK_SUB_ASSIGN)
            {
                base_op = WF_TOK_MINUS;
            }
            else if (kind == WF_TOK_MUL_ASSIGN)
            {
                base_op = WF_TOK_STAR;
            }
            else if (kind == WF_TOK_AND_ASSIGN)
            {
                base_op = WF_TOK_AMP;
            }
            else if (kind == WF_TOK_OR_ASSIGN)
            {
                base_op = WF_TOK_BITOR;
            }
            else if (kind == WF_TOK_XOR_ASSIGN)
            {
                base_op = WF_TOK_BITXOR;
            }
            else if (kind == WF_TOK_SHL_ASSIGN)
            {
                base_op = WF_TOK_SHL;
            }
            else if (kind == WF_TOK_SHR_ASSIGN)
            {
                base_op = WF_TOK_SHR;
            }
            src = wf_emit_vec_binop_cold(eng, base_op, lhs, rhs);
        }
        const uint32_t ssz = wf_type_byte_size_fast(eng, lty);
        const uint8_t dbase = lhs_stack ? WF_REG_RBP : lhs_reg;
        const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
        if ((ssz == 8u || ssz == 16u) && dbase != WF_REG_RSP && sbase != WF_REG_RSP)
        {
            if (BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 16u)))
            {
                wf_flush_mops_cold(eng);
            }
            const uint32_t used = (UINT32_C(1) << dbase) | (UINT32_C(1) << sbase);
            const uint32_t pool = (UINT32_C(1) << WF_REG_R11) | (UINT32_C(1) << WF_REG_RCX) |
                                  (UINT32_C(1) << WF_REG_RAX) | (UINT32_C(1) << WF_REG_RDX);
            const uint32_t free_m = pool & ~used;
            const uint8_t t0 = (uint8_t)__builtin_ctz(free_m);
            const uint8_t t1 = (uint8_t)__builtin_ctz(free_m & (free_m - 1u));
            const int32_t ddisp = wf_val_disp(lhs);
            const int32_t sdisp = wf_val_disp(src);
            uint32_t mc = eng->mop_count;
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, t0, sbase, 0u, 0u, sdisp));
            if (ssz == 16u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, t1, sbase, 0u, 0u, sdisp + 8));
            }
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_STORE_DISP, 3u, t0, dbase, 0u, 0u, ddisp));
            if (ssz == 16u)
            {
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_STORE_DISP, 3u, t1, dbase, 0u, 0u, ddisp + 8));
            }
            eng->mop_count = mc;
        }
        else
        {
            wf_emit_rep_movsb_cold(eng, dbase, wf_val_disp(lhs), sbase, wf_val_disp(src), ssz);
        }
        result = lhs;
    }
    else
    {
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
            if (!wf_ty_is_ldouble(wf_val_type(src)))
            {
                src = wf_emit_ldouble_cast_cold(eng, src, wf_ty_ldouble(), WF_REG_RAX);
            }
            if (keep_rax)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, aslot));
            }
            const uint8_t dbase = lhs_stack ? WF_REG_RBP : lhs_reg;
            const uint8_t sbase = wf_val_is_stack(src) ? WF_REG_RBP : wf_val_reg(src);
            wf_emit_ldouble_copy_cold(eng, dbase, wf_val_disp(lhs), sbase, wf_val_disp(src));
            result = lhs;
        }
        else
        {
            result = wf_emit_i128_assign_cold(eng, kind, lhs, rhs);
        }
    }
    return result;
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
    if (cur_reg != WF_REG_RAX)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, cur_reg, 0u, 0u, 0));
    }
    wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_XOR_DIV : WF_MOP_CDQ_IDIV, rsz, 0u, dreg, 0u, 0u, 0));
    const uint8_t qreg = kind == WF_TOK_DIV_ASSIGN ? WF_REG_RAX : WF_REG_RDX;
    if (cur_reg != qreg)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, cur_reg, qreg, 0u, 0u, 0));
    }
}

// dst = base + disp for a constant byte offset that does not fit a sign-extended 32-bit field (#5310): movabs, add.
BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_wide_addr_cold(WfEngine* eng, uint8_t dst, uint8_t base, uint64_t disp)
{
    const uint8_t tmp = base != dst ? dst : (dst == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11);
    wf_emit_movabs_i64_cold(eng, tmp, disp);
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_ADD_RR, 3u, dst, base != dst ? base : tmp, 0u, 0u, 0));
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_assign_op(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    bool done = false;
    const uint32_t raw_lty = wf_val_type(lhs);
    const uint32_t lty = wf_ty_strip_bitfield(raw_lty);
    const bool lhs_lval = wf_val_is_lval(lhs);
    const bool lhs_stack = wf_val_is_stack(lhs);
    const uint8_t lhs_reg = wf_val_reg(lhs);
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->trace_on != 0u))
    {
        const bool a_cold = wf_ty_is_bitfield(raw_lty) || wf_ty_is_float(lty) || wf_ty_is_ldouble(lty) || wf_ty_is_i128(lty) ||
                            ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u);
        wf_rec_event_cold(eng, WF_REV_ASSIGN, kind, raw_lty, lhs, rhs, a_cold ? 1u : 0u, eng->cur_fn_body_start, 0u);
    }
#endif

    if (BUSTER_UNLIKELY(((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u) ||
                         wf_ty_is_ldouble(lty) || wf_ty_is_i128(lty)))
    {
        result = wf_emit_assign_agg_cold(eng, kind, lhs, rhs, lty);
    }
    else
    {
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
            if (lhs_lval && wf_ty_is_bitfield(raw_lty) && wf_val_is_imm(rhs) && !wf_ty_is_float(rty) &&
                (raw_lty & 3u) <= 2u && wf_ty_bf_off(raw_lty) + wf_ty_bf_width(raw_lty) <= 32u)
            {
                result = wf_emit_bitfield_store_imm_cold(eng, lhs, rhs, val_reg);
                done = true;
            }
            else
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
                    if (lsz == 0u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
                    }
                    else if (lsz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
                    }
                    result = wf_val_pack(lhs_reg, 0u, lty, 0);
                    done = true;
                }
            }
        }
        else if (BUSTER_UNLIKELY(wf_ty_is_float(lty) || wf_ty_is_float(rty)))
        {
            const uint8_t cur_reg = !lhs_lval ? lhs_reg : val_reg;
            wf_emit_assign_fp_cold(eng, kind, lhs, rhs, lty, rty, cur_reg, lhs_lval, lhs_stack, lhs_reg);
            if (!lhs_lval)
            {
                result = wf_val_pack(lhs_reg, 0u, lty, 0);
                done = true;
            }
        }
        else
        {
            const uint8_t cur_reg = !lhs_lval ? lhs_reg : val_reg;
            uint8_t r_safe = (cur_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
            if (lhs_lval && !lhs_stack && r_safe == lhs_reg)
            {
                r_safe = (cur_reg == WF_REG_RCX || lhs_reg == WF_REG_RCX) ? WF_REG_RDX : WF_REG_RCX;
            }
            if (lhs_lval && (rhs & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_STACK)) == 0u && wf_val_reg(rhs) == cur_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, r_safe, cur_reg, 0u, 0u, 0));
                rhs = (rhs & ~UINT64_C(15)) | (uint64_t)r_safe;
            }
            if (lhs_lval)
            {
                wf_emit_load_lval(eng, lhs, cur_reg);
            }
            const uint8_t iop = wf_cassign_ri_lut[kind & 63u];
            const bool ptr_step = (lty & BUSTER_WF_TY_PTR_MASK) != 0u && (kind == WF_TOK_ADD_ASSIGN || kind == WF_TOK_SUB_ASSIGN);
            if (wf_val_is_imm(rhs) && iop != 0u &&
                (rsz < 3u || ptr_step || wf_ty_size_log2(rty) == 3u || (rty & BUSTER_WF_TY_UNSIGNED) == 0u || wf_val_disp(rhs) >= 0))
            {
                uint64_t imm = (uint64_t)(int64_t)wf_val_disp(rhs);
                if (ptr_step)
                {
                    const bool zext = (rty & BUSTER_WF_TY_UNSIGNED) != 0u && wf_ty_size_log2(rty) < 3u;
                    imm = (zext ? (uint64_t)(uint32_t)wf_val_disp(rhs) : imm) * (uint64_t)wf_type_pointee_size(eng, lty);
                }
                if (!ptr_step || wf_disp_fits32(imm))
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(iop, rsz, cur_reg, 0u, 0u, 0u, (int32_t)imm));
                }
                else
                {
                    // A pointer step past signed 32 bits (#5310): movabs it, then add or subtract it whole.
                    wf_emit_movabs_i64_cold(eng, r_safe, imm);
                    wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_ADD_ASSIGN ? WF_MOP_ADD_RR : WF_MOP_SUB_RR, 3u, cur_reg, r_safe, 0u, 0u, 0));
                }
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
                        BUSTER_UNUSED(cv);
                    }
                }
                if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (kind == WF_TOK_ADD_ASSIGN || kind == WF_TOK_SUB_ASSIGN))
                {
                    const uint32_t scale = wf_type_pointee_size(eng, lty);
                    if (scale > 1u)
                    {
                        if ((scale & (scale - 1u)) == 0u)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, 3u, r_safe, 0u, 0u, 0u, (int32_t)__builtin_ctz(scale)));
                        }
                        else
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RI, 3u, r_safe, 0u, 0u, 0u, (int32_t)scale));
                        }
                    }
                }
                if (rop != 0u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(rop, rsz, cur_reg, r_safe, 0u, 0u, 0));
                }
                else if (kind == WF_TOK_SHL_ASSIGN || kind == WF_TOK_SHR_ASSIGN)
                {
                    if (r_safe != WF_REG_RCX)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_RCX, r_safe, 0u, 0u, 0));
                    }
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
                if (lsz == 0u && !wf_ty_is_bool(lty))
                {
                    wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
                }
                else if (lsz == 1u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, lhs_reg, lhs_reg, 0u, 0u, 0));
                }
                result = wf_val_pack(lhs_reg, 0u, lty, 0);
                done = true;
            }
        }
        if (!done)
        {
            if (wf_ty_is_bitfield(raw_lty))
            {
                wf_emit_bitfield_store_cold(eng, lhs, val_reg);
            }
            else
            {
                uint32_t st_sz = 2u;
                const uint32_t st_op = wf_store_op_for_type(lty, &st_sz);
                wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, val_reg, lhs_stack ? WF_REG_RBP : lhs_reg, 0u, 0u, wf_val_disp(lhs)));
                if (lsz == 0u && !wf_ty_is_bool(lty))
                {
                    wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, val_reg, val_reg, 0u, 0u, 0));
                }
                else if (lsz == 1u)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack((lty & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, val_reg, val_reg, 0u, 0u, 0));
                }
            }
            if (val_reg != dst_reg)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, val_reg, 0u, 0u, 0));
            }
            result = wf_val_pack(dst_reg, 0u, lty, 0);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_fp_cold(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty, uint32_t rty, uint8_t dst_reg)
{
    WfVal result;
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
        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        wf_emit_fp_arith_cold(eng, kind, is_f64, dst_reg, dst_reg, r_tmp);
        result = wf_val_pack(dst_reg, 0u, cty, 0);
    }
    return result;
}

static inline bool wf_fold_int_binop_impl(
    WfEngine* eng, uint8_t tok, WfVal lv, WfVal rv, uint32_t lty, uint32_t rty, uint8_t dst, WfVal* out_v)
{
    bool ok = true;
    const uint32_t l_eff = (lty & 3u) < 2u ? 2u : (lty & 7u);
    const uint32_t r_eff = (rty & 3u) < 2u ? 2u : (rty & 7u);
    const bool is_shift = tok == WF_TOK_SHL || tok == WF_TOK_SHR;
    const uint32_t c_sz = is_shift ? (l_eff & 3u) : (((l_eff | r_eff) & 1u) != 0u ? 3u : 2u);
    const bool is64 = c_sz == 3u;
    const bool is_uns = is_shift
                            ? ((l_eff & BUSTER_WF_TY_UNSIGNED) != 0u)
                            : (is64 ? (l_eff == 7u || r_eff == 7u) : (((l_eff | r_eff) & BUSTER_WF_TY_UNSIGNED) != 0u));
    const uint64_t la = wf_imm_to_u64(lv, lty);
    const uint64_t rb = wf_imm_to_u64(rv, rty);
    const uint64_t a64 = is64 ? la : (is_uns ? (uint64_t)(uint32_t)la : (uint64_t)(int64_t)(int32_t)la);
    const uint64_t b64 = is64 ? rb : (is_uns ? (uint64_t)(uint32_t)rb : (uint64_t)(int64_t)(int32_t)rb);
    const bool is_cmp = (tok >= WF_TOK_EQ && tok <= WF_TOK_GE) || tok == WF_TOK_LAND || tok == WF_TOK_LOR;
    const uint32_t res_ty = is_cmp ? 2u : wf_ty_scalar(c_sz, is_uns);
    const uint64_t sh_lim = is64 ? 64u : 32u;
    const int64_t smin = is64 ? INT64_MIN : (int64_t)INT32_MIN;
    uint64_t r64 = 0u;
    switch (tok)
    {
        case WF_TOK_PLUS: r64 = a64 + b64; break;
        case WF_TOK_MINUS: r64 = a64 - b64; break;
        case WF_TOK_STAR: r64 = a64 * b64; break;
        case WF_TOK_BITOR: r64 = a64 | b64; break;
        case WF_TOK_AMP: r64 = a64 & b64; break;
        case WF_TOK_BITXOR: r64 = a64 ^ b64; break;
        case WF_TOK_SHL:
            if (rb < sh_lim)
            {
                r64 = a64 << (uint32_t)rb;
            }
            else
            {
                ok = false;
            }
            break;
        case WF_TOK_SHR:
            if (rb < sh_lim)
            {
                const uint32_t sh = (uint32_t)rb;
                r64 = (is_uns || sh == 0u) ? (a64 >> sh) : ((a64 >> sh) | ((int64_t)a64 < 0 ? (~UINT64_C(0) << (64u - sh)) : 0u));
            }
            else
            {
                ok = false;
            }
            break;
        case WF_TOK_SLASH:
            if (b64 != 0u && (is_uns || !((int64_t)a64 == smin && (int64_t)b64 == -1)))
            {
                r64 = is_uns ? (a64 / b64) : (uint64_t)((int64_t)a64 / (int64_t)b64);
            }
            else
            {
                ok = false;
            }
            break;
        case WF_TOK_PERCENT:
            if (b64 != 0u && (is_uns || !((int64_t)a64 == smin && (int64_t)b64 == -1)))
            {
                r64 = is_uns ? (a64 % b64) : (uint64_t)((int64_t)a64 % (int64_t)b64);
            }
            else
            {
                ok = false;
            }
            break;
        case WF_TOK_EQ: r64 = a64 == b64 ? 1u : 0u; break;
        case WF_TOK_NE: r64 = a64 != b64 ? 1u : 0u; break;
        case WF_TOK_LT: r64 = (is_uns ? (a64 < b64) : ((int64_t)a64 < (int64_t)b64)) ? 1u : 0u; break;
        case WF_TOK_LE: r64 = (is_uns ? (a64 <= b64) : ((int64_t)a64 <= (int64_t)b64)) ? 1u : 0u; break;
        case WF_TOK_GT: r64 = (is_uns ? (a64 > b64) : ((int64_t)a64 > (int64_t)b64)) ? 1u : 0u; break;
        case WF_TOK_GE: r64 = (is_uns ? (a64 >= b64) : ((int64_t)a64 >= (int64_t)b64)) ? 1u : 0u; break;
        case WF_TOK_LAND: r64 = (a64 != 0u && b64 != 0u) ? 1u : 0u; break;
        case WF_TOK_LOR: r64 = (a64 != 0u || b64 != 0u) ? 1u : 0u; break;
        default: ok = false; break;
    }
    if (ok)
    {
        if (is_cmp || !is64)
        {
            *out_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, res_ty, (int32_t)(uint32_t)r64);
        }
        else
        {
            *out_v = wf_pack_or_emit_i64(eng, res_ty, r64, dst);
        }
    }
    return ok;
}

BUSTER_WF_PRESERVE_COLD_OZ
static bool wf_fold_const_binop_cold(
    WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint32_t lty, uint32_t rty, uint8_t dst_reg, WfVal* out_v)
{
    bool result = false;
    const bool l_int = (lty & ~7u) == 0u || wf_ty_is_bool(lty);
    const bool r_int = (rty & ~7u) == 0u || wf_ty_is_bool(rty);
    if (l_int && r_int)
    {
        result = wf_fold_int_binop_impl(eng, kind, lhs, rhs, lty, rty, dst_reg, out_v);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_ptrdiff_cold(WfEngine* eng, uint32_t lty, WfVal rhs, uint8_t dst_reg)
{
    uint8_t src_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
    if ((rhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
    {
        src_reg = wf_val_reg(rhs);
    }
    else
    {
        wf_emit_load_lval(eng, rhs, src_reg);
    }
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
            if (dst_reg != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, WF_REG_RAX, dst_reg, 0u, 0u, 0));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CDQ_IDIV, 3u, 0u, dreg, 0u, 0u, 0));
            if (dst_reg != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, dst_reg, WF_REG_RAX, 0u, 0u, 0));
            }
        }
    }
    return wf_val_pack(dst_reg, 0u, wf_ty_scalar(3u, false), 0);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_rare_tail_cold(WfEngine* eng, uint8_t kind, uint32_t lty, uint32_t common, uint32_t rsz, uint32_t is_uns, uint8_t dst_reg, uint8_t src_reg)
{
    WfVal result;
    if (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
    {
        const uint32_t sh_sz = wf_ty_size_log2(lty) < 2u ? 2u : wf_ty_size_log2(lty);
        const bool sh_uns = (lty & BUSTER_WF_TY_UNSIGNED) != 0u;
        if (dst_reg == WF_REG_RCX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, sh_sz, WF_REG_R11, dst_reg, 0u, 0u, 0));
            dst_reg = WF_REG_R11;
        }
        if (src_reg != WF_REG_RCX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, WF_REG_RCX, src_reg, 0u, 0u, 0));
        }
        const uint32_t sop = kind == WF_TOK_SHL ? WF_MOP_SHL_CL : (sh_uns ? WF_MOP_SHR_CL : WF_MOP_SAR_CL);
        wf_emit_mop_fast(eng, wf_mop_pack(sop, sh_sz, dst_reg, 0u, 0u, 0u, 0));
        result = wf_val_pack(dst_reg, 0u, wf_ty_size_log2(lty) < 2u ? wf_ty_scalar(2u, false) : lty, 0);
    }
    else
    {
        uint8_t div_reg = src_reg;
        if (div_reg == WF_REG_RAX || div_reg == WF_REG_RDX)
        {
            div_reg = WF_REG_R11;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, div_reg, src_reg, 0u, 0u, 0));
        }
        if (dst_reg != WF_REG_RAX)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, WF_REG_RAX, dst_reg, 0u, 0u, 0));
        }
        wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_XOR_DIV : WF_MOP_CDQ_IDIV, rsz, 0u, div_reg, 0u, 0u, 0));
        const uint8_t qreg = kind == WF_TOK_SLASH ? WF_REG_RAX : WF_REG_RDX;
        if (dst_reg != qreg)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, rsz, dst_reg, qreg, 0u, 0u, 0));
        }
        result = wf_val_pack(dst_reg, 0u, common, 0);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_widen_i64_cold(WfEngine* eng, uint32_t ty, uint8_t dst_reg, uint8_t src_reg);

static inline __attribute__((always_inline)) uint32_t wf_ty_common_int(uint32_t a, uint32_t b)
{
    uint32_t result;
    if (BUSTER_UNLIKELY((a & BUSTER_WF_TY_PTR_MASK) != 0u))
    {
        result = a;
    }
    else
    {
        if (BUSTER_UNLIKELY((b & BUSTER_WF_TY_PTR_MASK) != 0u))
        {
            result = b;
        }
        else
        {
            const uint32_t sa = a & 3u;
            const uint32_t sb = b & 3u;
            const uint32_t s = sa > sb ? sa : sb;
            const uint32_t promo = s < 2u ? 2u : s;
            const bool uns = (promo == sa && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                             (promo == sb && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
            result = wf_ty_scalar(promo, uns);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_emit_binop_special_cold(
    WfEngine* eng, uint8_t kind, WfVal* lhs_io, WfVal* rhs_io, uint32_t* lty_io, uint32_t* rty_io, uint8_t dst_reg, WfVal* out_v)
{
    bool result;
    bool done = false;
    WfVal lhs = *lhs_io;
    WfVal rhs = *rhs_io;
    uint32_t lty = *lty_io;
    uint32_t rty = *rty_io;
    if (wf_ty_is_vector(eng, lty) || wf_ty_is_vector(eng, rty))
    {
        *out_v = wf_emit_vec_binop_cold(eng, kind, lhs, rhs);
        result = true;
    }
    else
    {
        if (wf_ty_is_ldouble(lty) || wf_ty_is_ldouble(rty))
        {
            *out_v = wf_emit_ldouble_binop_cold(eng, kind, lhs, rhs, dst_reg);
            result = true;
        }
        else
        {
            if (wf_ty_is_float(lty) || wf_ty_is_float(rty))
            {
                *out_v = wf_emit_binop_fp_cold(eng, kind, lhs, rhs, lty, rty, dst_reg);
                result = true;
            }
            else
            {
                if (wf_ty_is_i128(lty) || wf_ty_is_i128(rty))
                {
                    if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && wf_ty_is_i128(rty))
                    {
                        const uint8_t r_tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                        *rhs_io = wf_emit_i128_cast_cold(eng, rhs, wf_ty_scalar(3u, false), r_tmp);
                        *rty_io = wf_ty_scalar(3u, false);
                        result = false;
                    }
                    else
                    {
                        if (wf_ty_is_i128(lty) && (rty & BUSTER_WF_TY_PTR_MASK) != 0u)
                        {
                            *lhs_io = wf_emit_i128_cast_cold(eng, lhs, wf_ty_scalar(3u, false), dst_reg);
                            *lty_io = wf_ty_scalar(3u, false);
                            result = false;
                        }
                        else
                        {
                            if ((kind == WF_TOK_SHL || kind == WF_TOK_SHR) && !wf_ty_is_i128(lty) && wf_ty_is_i128(rty))
                            {
                                const uint8_t r_tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                                *rhs_io = wf_emit_i128_cast_cold(eng, rhs, wf_ty_scalar(2u, false), r_tmp);
                                *rty_io = wf_ty_scalar(2u, false);
                                result = false;
                            }
                            else
                            {
                                *out_v = wf_emit_i128_binop_cold(eng, kind, lhs, rhs, dst_reg);
                                result = true;
                            }
                        }
                    }
                }
                else
                {
                    if ((lhs & rhs & BUSTER_WF_VAL_IMM) != 0u)
                    {
                        if (wf_fold_const_binop_cold(eng, kind, lhs, rhs, lty, rty, dst_reg, out_v))
                        {
                            result = true;
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        result = false;
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_binop_slow(WfEngine* eng, uint8_t kind, WfVal lhs, WfVal rhs, uint8_t dst_reg)
{
    WfVal result;
    bool done = false;
    if (kind >= WF_TOK_ASSIGN && kind <= WF_TOK_SHR_ASSIGN)
    {
        result = wf_emit_assign_op(eng, kind, lhs, rhs, dst_reg);
    }
    else
    {
        uint32_t lty = wf_ty_strip_bitfield(wf_val_type(lhs));
        uint32_t rty = wf_ty_strip_bitfield(wf_val_type(rhs));
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->trace_on != 0u))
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
        if (BUSTER_UNLIKELY((l_sp | r_sp) != 0u || ((lhs & rhs) & BUSTER_WF_VAL_IMM) != 0u))
        {
            WfVal sp_v = 0u;
            if (wf_emit_binop_special_cold(eng, kind, &lhs, &rhs, &lty, &rty, dst_reg, &sp_v))
            {
                result = sp_v;
                done = true;
            }
        }
        if (!done)
        {
            // Commuted `int + ptr` -> swap in place to `ptr + int`!
            if (BUSTER_UNLIKELY(kind == WF_TOK_PLUS && (lty & BUSTER_WF_TY_PTR_MASK) == 0u && (rty & BUSTER_WF_TY_PTR_MASK) != 0u))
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
            if (BUSTER_UNLIKELY(rsz == 3u && wf_ty_size_log2(lty) < 3u))
            {
                wf_emit_widen_i64_cold(eng, lty, dst_reg, dst_reg);
            }

            if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u &&
                (kind == WF_TOK_PLUS || kind == WF_TOK_MINUS))
            {
                const uint32_t scale = wf_type_pointee_size(eng, lty);
                if (wf_val_is_imm(rhs))
                {
                    const bool zext = (rty & BUSTER_WF_TY_UNSIGNED) != 0u && wf_ty_size_log2(rty) < 3u;
                    const uint64_t ival = zext ? (uint64_t)(uint32_t)wf_val_disp(rhs) : (uint64_t)(int64_t)wf_val_disp(rhs);
                    const uint64_t scaled = ival * (uint64_t)scale;
                    if (wf_disp_fits32(scaled))
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_PLUS ? WF_MOP_ADD_RI : WF_MOP_SUB_RI, 3u, dst_reg, 0u, 0u, 0u, (int32_t)scaled));
                    }
                    else
                    {
                        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                        wf_emit_movabs_i64_cold(eng, tmp, scaled);
                        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_PLUS ? WF_MOP_ADD_RR : WF_MOP_SUB_RR, 3u, dst_reg, tmp, 0u, 0u, 0));
                    }
                }
                else
                {
                    const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                    wf_emit_load_lval(eng, rhs, tmp);
                    if (wf_ty_size_log2(rty) < 3u)
                    {
                        const bool runs = (rty & BUSTER_WF_TY_UNSIGNED) != 0u;
                        if (runs)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, tmp, tmp, 0u, 0u, 0));
                        }
                        else
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, tmp, tmp, 0u, 0u, 0));
                        }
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
                result = wf_val_pack(dst_reg, 0u, res_pty, 0);
            }
            else
            {
                if (BUSTER_UNLIKELY((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) != 0u && kind == WF_TOK_MINUS))
                {
                    result = wf_emit_binop_ptrdiff_cold(eng, lty, rhs, dst_reg);
                }
                else
                {
                    if (BUSTER_UNLIKELY(kind == WF_TOK_LAND || kind == WF_TOK_LOR))
                    {
                        const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, dst_reg, dst_reg, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, WF_CC_NE, 0u, 0));
                        wf_emit_load_lval(eng, rhs, tmp);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, rsz, tmp, tmp, 0u, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, tmp, 0u, WF_CC_NE, 0u, 0));
                        wf_emit_mop_fast(eng, wf_mop_pack(kind == WF_TOK_LAND ? WF_MOP_AND_RR : WF_MOP_OR_RR, 2u, dst_reg, tmp, 0u, 0u, 0));
                        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                    }
                    else
                    {
                        if (wf_val_is_imm(rhs) &&
                            (rsz < 3u || wf_ty_size_log2(rty) == 3u || (rty & BUSTER_WF_TY_UNSIGNED) == 0u || wf_val_disp(rhs) >= 0))
                        {
                            const int32_t imm = wf_val_disp(rhs);
                            const uint8_t ri_op = wf_op_ri_lut[kind & 63u];
                            if (ri_op != 0u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(ri_op, rsz, dst_reg, 0u, 0u, 0u, imm));
                                result = wf_val_pack(dst_reg, 0u, common, 0);
                            }
                            else
                            {
                                if (kind == WF_TOK_SHL || kind == WF_TOK_SHR)
                                {
                                    const uint32_t sh_sz = wf_ty_size_log2(lty) < 2u ? 2u : wf_ty_size_log2(lty);
                                    const bool sh_uns = (lty & BUSTER_WF_TY_UNSIGNED) != 0u;
                                    const uint32_t sop = kind == WF_TOK_SHL ? WF_MOP_SHL_RI : (sh_uns ? WF_MOP_SHR_RI : WF_MOP_SAR_RI);
                                    wf_emit_mop_fast(eng, wf_mop_pack(sop, sh_sz, dst_reg, 0u, 0u, 0u, imm & (sh_sz == 3u ? 63 : 31)));
                                    result = wf_val_pack(dst_reg, 0u, wf_ty_size_log2(lty) < 2u ? wf_ty_scalar(2u, false) : lty, 0);
                                }
                                else
                                {
                                    if (kind == WF_TOK_STAR && imm > 0 && (((uint32_t)imm & ((uint32_t)imm - 1u)) == 0u))
                                    {
                                        if (imm > 1)
                                        {
                                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SHL_RI, rsz, dst_reg, 0u, 0u, 0u, (int32_t)__builtin_ctz((uint32_t)imm)));
                                        }
                                        result = wf_val_pack(dst_reg, 0u, common, 0);
                                    }
                                    else
                                    {
                                        if ((uint32_t)(kind - WF_TOK_EQ) < 6u)
                                        {
                                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RI, rsz, dst_reg, 0u, 0u, 0u, imm));
                                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
                                            result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                        }
                                        else
                                        {
                                            const uint8_t tmp = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, rsz, tmp, 0u, 0u, 0u, imm));
                                            if (kind == WF_TOK_STAR)
                                            {
                                                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_IMUL_RR, rsz, dst_reg, tmp, 0u, 0u, 0));
                                                result = wf_val_pack(dst_reg, 0u, common, 0);
                                            }
                                            else
                                            {
                                                result = wf_emit_binop_rare_tail_cold(eng, kind, lty, common, rsz, is_uns, dst_reg, tmp);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        else
                        {
                            const uint8_t mem_op = wf_op_mem_lut[kind & 63u];
                            if (wf_val_is_lval(rhs) && mem_op != 0u && wf_ty_size_log2(rty) == rsz &&
                                !wf_ty_is_bitfield(wf_val_type(rhs)) && (rty & BUSTER_WF_TY_ARRAY) == 0u)
                            {
                                wf_emit_mop_fast(eng, wf_mop_pack(mem_op, rsz, dst_reg, wf_val_is_stack(rhs) ? WF_REG_RBP : wf_val_reg(rhs), 0u, 0u, wf_val_disp(rhs)));
                                if (mem_op == WF_MOP_CMP_MEM)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
                                    result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                }
                                else
                                {
                                    result = wf_val_pack(dst_reg, 0u, common, 0);
                                }
                            }
                            else
                            {
                                uint8_t src_reg = (dst_reg == WF_REG_R11) ? WF_REG_RCX : WF_REG_R11;
                                const bool need_r_ext = (rsz == 3u && wf_ty_size_log2(rty) < 3u);
                                if (!need_r_ext && (rhs & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
                                {
                                    src_reg = wf_val_reg(rhs);
                                }
                                else
                                {
                                    wf_emit_load_lval(eng, rhs, src_reg);
                                    if (BUSTER_UNLIKELY(need_r_ext))
                                    {
                                        wf_emit_widen_i64_cold(eng, rty, src_reg, src_reg);
                                    }
                                }

                                const uint8_t rr_op = wf_op_rr_lut[kind & 63u];
                                if (rr_op != 0u)
                                {
                                    wf_emit_mop_fast(eng, wf_mop_pack(rr_op, rsz, dst_reg, src_reg, 0u, 0u, 0));
                                    result = wf_val_pack(dst_reg, 0u, common, 0);
                                }
                                else
                                {
                                    if ((uint32_t)(kind - WF_TOK_EQ) < 6u)
                                    {
                                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_CMP_RR, rsz, dst_reg, src_reg, 0u, 0u, 0));
                                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_SETCC, 2u, dst_reg, 0u, wf_cc_lut[is_uns][kind - WF_TOK_EQ], 0u, 0));
                                        result = wf_val_pack(dst_reg, 0u, wf_ty_scalar(2u, false), 0);
                                    }
                                    else
                                    {
                                        result = wf_emit_binop_rare_tail_cold(eng, kind, lty, common, rsz, is_uns, dst_reg, src_reg);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// 16-byte register-only return value (RAX = v, RDX = next_p | (cc << 32)) -> ZERO &p / &cc pointer escapes!
typedef struct WfExprOut WfExprOut;
struct WfExprOut
{
    WfVal v;
    uint32_t next_p;
    uint32_t cc;
};

// Single-pass op-cache-locked Pratt expression evaluator (#5098):
//   dst_live_flags = (outer_live << 8) | (allow_comma << 4) | dst_reg.
BUSTER_WF_HOT_BE_PM
static WfExprOut wf_eval_expr(WfEngine* eng, uint32_t p, uint32_t d_osp);

BUSTER_WF_WARM_OZ
static WfVal wf_lower_expr_slice_ex(
    WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    WfVal result;
    if (BUSTER_UNLIKELY(start >= end))
    {
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
    }
    else
    {
        WfTile* const tile = eng->tile;
        eng->tok_kind = tile->kind;
        eng->tok_data = tile->data;
        const uint8_t saved_k = tile->kind[end];
        const uint32_t saved_end = eng->expr_end;
        tile->kind[end] = WF_TOK_EOF;
        eng->expr_end = end;
        uint32_t d_osp = ((uint32_t)dst_reg << 8) | 0x40u;
        const uint32_t saved_ol = eng->expr_outer_live;
        if (outer_live != 0u)
        {
            eng->expr_outer_live = outer_live;
            const uint32_t m = ((outer_live >> 8) & 7u) | (((outer_live >> 6) & 3u) << 3) | (((outer_live >> 2) & 1u) << 5) | (((outer_live >> 1) & 1u) << 6);
            d_osp |= 0x80u | ((m != 0u ? (32u - (uint32_t)__builtin_clz(m)) : 0u) << 16);
        }
        const WfVal v = wf_eval_expr(eng, start, d_osp).v;
        eng->expr_outer_live = saved_ol;
        tile->kind[end] = saved_k;
        eng->expr_end = saved_end;
        result = v;
    }
    return result;
}

static inline __attribute__((always_inline)) WfVal wf_lower_expr_slice(WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg)
{
    return wf_lower_expr_slice_ex(eng, start, end, dst_reg, 0u);
}

static inline __attribute__((always_inline)) WfVal wf_lower_expr_complex(
    WfEngine* eng, uint32_t start, uint32_t end, uint8_t dst_reg, uint32_t outer_live)
{
    return wf_lower_expr_slice_ex(eng, start, end, dst_reg, outer_live);
}

BUSTER_WF_WARM_OZ
static uint32_t wf_intern_undef_sym_cold(WfEngine* eng, uint32_t fid)
{
    const uint32_t sym_idx = wf_add_sym_id(eng, fid, SHN_UNDEF, 0u, 0u, STB_GLOBAL, STT_NOTYPE);
    wf_set_ident_sym_idx(eng, fid, sym_idx);
    return sym_idx;
}

BUSTER_WF_WARM_OZ
static void wf_call_save_regs_cold(WfEngine* eng, uint32_t save_mask)
{
    uint32_t sb = save_mask;
    uint32_t nsaved = 0u;
    while (sb != 0u)
    {
        const uint8_t sr = (uint8_t)__builtin_ctz(sb);
        sb &= sb - 1u;
        nsaved += 1u;
        wf_em_rr(eng, WF_MOP_PUSH_R | (3u << 6), sr, 0u);
    }
    if ((nsaved & 1u) != 0u)
    {
        wf_em_d(eng, WF_MOP_SUB_RI | (3u << 6), WF_REG_RSP, 0u, 8);
    }
}

BUSTER_WF_WARM_OZ
static void wf_call_restore_regs_cold(WfEngine* eng, uint32_t save_mask)
{
    if ((__builtin_popcount(save_mask) & 1) != 0)
    {
        wf_em_d(eng, WF_MOP_ADD_RI | (3u << 6), WF_REG_RSP, 0u, 8);
    }
    uint32_t rb = save_mask;
    while (rb != 0u)
    {
        const uint8_t sr = (uint8_t)(31u - (uint32_t)__builtin_clz(rb));
        rb &= ~(UINT32_C(1) << sr);
        wf_em_rr(eng, WF_MOP_POP_R | (3u << 6), sr, 0u);
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_call_arg_coerce_cold(WfEngine* eng, WfVal av, uint32_t arg_idx, uint32_t sig_idx, uint32_t p64_mask, uint8_t areg)
{
    const uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
    const bool has_sig_p = (sig_idx != 0u && sig_idx <= eng->fn_sig_count && arg_idx < eng->fn_sigs[sig_idx].nparams);
    const uint32_t pty_sig = has_sig_p ? wf_fn_sig_param_type(eng, &eng->fn_sigs[sig_idx], arg_idx) : 0u;
    const bool p_is_64 = (arg_idx < 6u) ? (((p64_mask >> arg_idx) & 1u) != 0u) : (has_sig_p && wf_ty_size_log2(pty_sig) == 3u);
    const bool need_widen = p_is_64 && wf_ty_size_log2(aty) < 3u;
    if (BUSTER_UNLIKELY(need_widen || wf_ty_is_float(aty) || wf_ty_is_ldouble(aty) || wf_ty_is_i128(aty)))
    {
        const uint32_t pty = has_sig_p ? pty_sig : wf_ty_scalar(need_widen ? 3u : 2u, false);
        av = wf_emit_cast_cold(eng, av, pty, areg);
    }
    wf_emit_load_lval(eng, av, areg);
}

BUSTER_WF_WARM_OZ
static void wf_emit_str_lit_warm(WfEngine* eng, uint32_t tok_p, uint8_t dst);

// Warm (-O3, .text.wf_warm_be) direct call lowerer for non-variadic calls with:
//   - <= 6 GP registers (including <= 16 B SysV GP/SSE/mixed value structs)
//   - <= 8 XMM registers (scalar float/double and SysV SSE/mixed structs)
//   - arbitrary leaf and non-leaf argument expressions (streaming wf_eval_expr; zero pre-scan)
// Excludes _Bool, indirect, variadic, stack-spilled args (>6 GP / >8 XMM), MEMORY/sret, x87, and __int128.
BUSTER_WF_WARM
static WfExprOut wf_eval_call_reg_warm(
    WfEngine* eng, uint32_t lparen, uint32_t end, uint32_t fid, WfBind fb0, uint32_t dst_live)
{
    WfExprOut res = { .v = 0u, .next_p = 0u, .cc = 1u };
    const uint32_t sig_idx = wf_bind_fn_sig(fb0);
    const WfFnSig* const sig = (sig_idx != 0u && sig_idx <= eng->fn_sig_count) ? &eng->fn_sigs[sig_idx] : NULL;
    const uint32_t rty = wf_val_type(fb0);
    const bool ret_is_struct = (rty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    if (sig != NULL && !sig->is_variadic && sig->nparams <= 14u &&
        !wf_ty_is_bool(rty) && !wf_ty_is_ldouble(rty) && !wf_ty_is_i128(rty))
    {
        const uint32_t ret_cls = ret_is_struct ? wf_sysv_struct_class(eng, rty) : 0u;
        const uint32_t ret_st_sz = ret_is_struct ? wf_type_byte_size_fast(eng, rty) : 0u;
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t np = sig->nparams;
        bool sig_ok = (!ret_is_struct || (ret_cls != WF_SYSV_NONE && ret_cls != WF_SYSV_MEMORY && ret_cls != WF_SYSV_X87)) &&
                      (np != 0u || (lparen + 1u < end && kinds[lparen + 1u] == WF_TOK_RPAREN));
        uint32_t p_pty[14];
        uint8_t p_kind[14]; // 1..12 = WfSysvAbiClass (struct), 13 = GP scalar, 14 = f32, 15 = f64
        uint8_t p_gp[14];
        uint8_t p_fp[14];
        uint8_t p_ssz[14];
        uint32_t n_gp = 0u;
        uint32_t n_fp = 0u;
        if (sig_ok)
        {
            for (uint32_t i = 0u; i < np; i += 1u)
            {
                const uint32_t pty = wf_fn_sig_param_type(eng, sig, i);
                p_pty[i] = pty;
                if (wf_ty_is_bool(pty) || wf_ty_is_ldouble(pty) || wf_ty_is_i128(pty) || (pty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    sig_ok = false;
                    break;
                }
                if ((pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
                {
                    const uint32_t scls = wf_sysv_struct_class(eng, pty);
                    uint8_t gp0 = 0u;
                    uint8_t fp0 = 0u;
                    if (scls == WF_SYSV_NONE || scls == WF_SYSV_MEMORY || scls == WF_SYSV_X87 ||
                        !wf_sysv_assign_struct_regs(scls, &n_gp, &n_fp, &gp0, &fp0))
                    {
                        sig_ok = false;
                        break;
                    }
                    p_kind[i] = (uint8_t)scls;
                    p_gp[i] = gp0;
                    p_fp[i] = fp0;
                    p_ssz[i] = (uint8_t)wf_type_byte_size_fast(eng, pty);
                }
                else if (wf_ty_is_float(pty))
                {
                    if (n_fp >= 8u)
                    {
                        sig_ok = false;
                        break;
                    }
                    p_kind[i] = wf_ty_is_f64(pty) ? 15u : 14u;
                    p_gp[i] = 0u;
                    p_fp[i] = (uint8_t)n_fp++;
                    p_ssz[i] = 0u;
                }
                else
                {
                    if (n_gp >= 6u)
                    {
                        sig_ok = false;
                        break;
                    }
                    p_kind[i] = 13u;
                    p_gp[i] = (uint8_t)n_gp++;
                    p_fp[i] = 0u;
                    p_ssz[i] = 0u;
                }
            }
        }
        if (sig_ok)
        {
            const uint32_t* const datas = tile->data;
            const WfBind* const binds = eng->binds;
            const uint8_t call_dst = (uint8_t)(dst_live & 15u);
            const uint32_t call_live = dst_live >> 8;
            const uint32_t save_mask = ret_is_struct ? call_live : (call_live & ~(UINT32_C(1) << call_dst));
            bool saved_live = false;

            WfVal a_val[14];
            int32_t a_slot[14];
            uint8_t a_mode[14]; // 0=IN_REG/EMPTY, 1=GP_LEAF, 2=GP_LEAF_W64, 3=STR_LEAF, 4=GP_SLOT, 5=FP_SLOT, 6=FP_IMM, 7=ST_SLOT
            uint32_t na = 0u;
            uint32_t nl_idx = 0xffu;
            bool multi_nl = false;
            uint32_t q = lparen + 1u;
            while (q < end && kinds[q] != WF_TOK_RPAREN)
            {
                if (BUSTER_UNLIKELY(na >= np))
                {
                    const uint32_t before = q;
                    const WfExprOut extra = wf_eval_expr(eng, q, 0u);
                    q = extra.next_p;
                    if (q < end && kinds[q] == WF_TOK_COMMA)
                    {
                        q += 1u;
                    }
                    else if (q == before)
                    {
                        q += 1u;
                    }
                    continue;
                }

                const uint8_t pk = p_kind[na];
                const uint32_t pty = p_pty[na];
                const uint8_t ak = kinds[q];
                const uint8_t ak1 = kinds[q + 1u];
                if (BUSTER_LIKELY(ak1 == WF_TOK_COMMA || ak1 == WF_TOK_RPAREN))
                {
                    bool leaf_ok = false;
                    if (ak == WF_TOK_IDENT)
                    {
                        const WfVal lv = binds[datas[q]];
                        if (wf_bind_is_fast(lv))
                        {
                            const uint32_t raw_ty = wf_val_type(lv);
                            if (pk == 13u)
                            {
                                const uint32_t rm = (raw_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                                if ((raw_ty & rm) == 0u && (wf_ty_size_log2(pty) >= 2u || pty == raw_ty))
                                {
                                    const bool w64 = wf_ty_size_log2(pty) == 3u && wf_ty_size_log2(raw_ty) < 3u;
                                    a_val[na] = lv;
                                    a_mode[na] = w64 ? 2u : 1u;
                                    leaf_ok = true;
                                }
                            }
                            else if (pk <= 12u)
                            {
                                if (raw_ty == pty && wf_val_is_stack(lv))
                                {
                                    a_slot[na] = wf_val_disp(lv);
                                    a_mode[na] = (pk == WF_SYSV_EMPTY) ? 0u : 7u;
                                    leaf_ok = true;
                                }
                            }
                            else if (raw_ty == pty && wf_val_is_stack(lv))
                            {
                                a_slot[na] = wf_val_disp(lv);
                                a_mode[na] = 5u;
                                leaf_ok = true;
                            }
                        }
                    }
                    else if (ak == WF_TOK_INT || ak == WF_TOK_CHAR)
                    {
                        if (pk == 13u && wf_ty_size_log2(pty) >= 2u)
                        {
                            a_val[na] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[q]);
                            a_mode[na] = (wf_ty_size_log2(pty) == 3u) ? 2u : 1u;
                            leaf_ok = true;
                        }
                    }
                    else if (ak == WF_TOK_STR)
                    {
                        if (pk == 13u && wf_ty_size_log2(pty) >= 2u)
                        {
                            a_val[na] = (uint64_t)q;
                            a_mode[na] = 3u;
                            leaf_ok = true;
                        }
                    }
                    else if (ak == WF_TOK_FLOAT)
                    {
                        if (pk >= 14u)
                        {
                            const uint32_t fi = datas[q];
                            if (fi < eng->f64_count && (eng->f64_is_f32[fi] == 0u) == (pk == 15u))
                            {
                                a_val[na] = eng->f64_pool[fi];
                                a_mode[na] = 6u;
                                leaf_ok = true;
                            }
                        }
                    }
                    if (leaf_ok)
                    {
                        na += 1u;
                        q += 1u + (uint32_t)(ak1 == WF_TOK_COMMA);
                        continue;
                    }
                }

                if (BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 128u)))
                {
                    wf_flush_mops_cold(eng);
                }
                if (!saved_live && save_mask != 0u)
                {
                    wf_call_save_regs_cold(eng, save_mask);
                    saved_live = true;
                }
                if (nl_idx != 0xffu)
                {
                    const uint8_t prev_pk = p_kind[nl_idx];
                    if (prev_pk == 13u)
                    {
                        (void)wf_frame_sub(eng, 8u);
                        a_slot[nl_idx] = eng->fn_next_slot;
                        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), wf_arg_regs[p_gp[nl_idx]], WF_REG_RBP, a_slot[nl_idx]);
                        a_mode[nl_idx] = 4u;
                    }
                    else if (prev_pk >= 14u)
                    {
                        (void)wf_frame_sub(eng, 8u);
                        a_slot[nl_idx] = eng->fn_next_slot;
                        wf_emit_xmm_mem_cold(eng, true, prev_pk == 15u, p_fp[nl_idx], WF_REG_RBP, a_slot[nl_idx]);
                        a_mode[nl_idx] = 5u;
                    }
                    else
                    {
                        const WfVal prev_v = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, p_pty[nl_idx], a_slot[nl_idx]);
                        a_slot[nl_idx] = wf_copy_struct_to_slot_warm(eng, prev_v, p_ssz[nl_idx]);
                        a_mode[nl_idx] = 7u;
                    }
                    nl_idx = 0xffu;
                    multi_nl = true;
                }

                const uint32_t before = q;
                const uint8_t eval_dst = (!multi_nl && pk == 13u) ? wf_arg_regs[p_gp[na]] : WF_REG_RAX;
                const WfExprOut ar = wf_eval_expr(eng, q, (uint32_t)eval_dst << 8);
                q = ar.next_p;
                const bool at_rparen = (q < end && kinds[q] == WF_TOK_RPAREN);
                if (q < end && kinds[q] == WF_TOK_COMMA)
                {
                    q += 1u;
                }
                else if (q == before)
                {
                    q += 1u;
                }

                WfVal av = ar.v;
                const uint32_t aty = wf_ty_strip_bitfield(wf_val_type(av));
                if (pk == 13u)
                {
                    const bool a_is_st = (aty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
                    if (!a_is_st)
                    {
                        const bool a_rare = ((aty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128)) != 0u) || wf_ty_is_ldouble(aty);
                        if (BUSTER_UNLIKELY(a_rare))
                        {
                            av = wf_emit_cast_cold(eng, av, pty, eval_dst);
                            wf_emit_load_lval(eng, av, eval_dst);
                        }
                        else
                        {
                            const uint32_t plog = wf_ty_size_log2(pty);
                            if (plog < 2u && pty != aty)
                            {
                                wf_emit_load_warm(eng, av, eval_dst);
                                wf_emit_narrow_warm(eng, pty, eval_dst);
                            }
                            else
                            {
                                const bool w64 = (plog == 3u && (aty & BUSTER_WF_TY_ARRAY) == 0u && wf_ty_size_log2(aty) < 3u);
                                if (w64 && wf_val_is_imm(av) && (aty & BUSTER_WF_TY_UNSIGNED) == 0u)
                                {
                                    wf_em_d(eng, WF_MOP_MOV_RI32 | (3u << 6), eval_dst, 0u, wf_val_disp(av));
                                }
                                else
                                {
                                    wf_load_widen_warm(eng, av, eval_dst, w64);
                                }
                            }
                        }
                    }
                    else
                    {
                        wf_emit_load_lval(eng, av, eval_dst);
                    }
                    if (!multi_nl)
                    {
                        a_mode[na] = 0u;
                        nl_idx = na;
                    }
                    else if (at_rparen)
                    {
                        const uint8_t areg = wf_arg_regs[p_gp[na]];
                        if (eval_dst != areg)
                        {
                            wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), areg, eval_dst);
                        }
                        a_mode[na] = 0u;
                    }
                    else
                    {
                        (void)wf_frame_sub(eng, 8u);
                        a_slot[na] = eng->fn_next_slot;
                        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), eval_dst, WF_REG_RBP, a_slot[na]);
                        a_mode[na] = 4u;
                    }
                }
                else if (pk >= 14u)
                {
                    if (pty != aty)
                    {
                        av = wf_emit_cast_cold(eng, av, pty, WF_REG_RAX);
                    }
                    wf_emit_load_lval(eng, av, WF_REG_RAX);
                    if (!multi_nl || at_rparen)
                    {
                        wf_emit_xmm_mov_gp_cold(eng, true, pk == 15u, p_fp[na], WF_REG_RAX);
                        a_mode[na] = 0u;
                        if (!multi_nl)
                        {
                            nl_idx = na;
                        }
                    }
                    else
                    {
                        (void)wf_frame_sub(eng, 8u);
                        a_slot[na] = eng->fn_next_slot;
                        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, a_slot[na]);
                        a_mode[na] = 5u;
                    }
                }
                else
                {
                    if (pk == WF_SYSV_EMPTY)
                    {
                        a_mode[na] = 0u;
                    }
                    else if (wf_val_is_stack(av))
                    {
                        if (at_rparen)
                        {
                            a_slot[na] = wf_val_disp(av);
                            a_mode[na] = 7u;
                        }
                        else if (!multi_nl)
                        {
                            a_slot[na] = wf_val_disp(av);
                            a_mode[na] = 7u;
                            nl_idx = na;
                        }
                        else
                        {
                            a_slot[na] = wf_copy_struct_to_slot_warm(eng, av, p_ssz[na]);
                            a_mode[na] = 7u;
                        }
                    }
                    else
                    {
                        a_slot[na] = wf_copy_struct_to_slot_warm(eng, av, p_ssz[na]);
                        a_mode[na] = 7u;
                    }
                }
                na += 1u;
            }
            if (q < end && kinds[q] == WF_TOK_RPAREN)
            {
                q += 1u;
            }

            if (BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 256u)))
            {
                wf_flush_mops_cold(eng);
            }
            if (!saved_live && save_mask != 0u)
            {
                wf_call_save_regs_cold(eng, save_mask);
                saved_live = true;
            }
            for (uint32_t a = 0u; a < na; a += 1u)
            {
                const uint8_t mode = a_mode[a];
                if (mode == 0u)
                {
                    continue;
                }
                if (mode <= 2u)
                {
                    const uint8_t areg = wf_arg_regs[p_gp[a]];
                    const WfVal lv = a_val[a];
                    if (mode == 2u && wf_val_is_imm(lv) && (wf_val_type(lv) & BUSTER_WF_TY_UNSIGNED) == 0u)
                    {
                        wf_em_d(eng, WF_MOP_MOV_RI32 | (3u << 6), areg, 0u, wf_val_disp(lv));
                    }
                    else
                    {
                        wf_load_widen_warm(eng, lv, areg, mode == 2u);
                    }
                }
                else if (mode == 7u)
                {
                    const uint8_t scls = p_kind[a];
                    if (BUSTER_LIKELY(scls == WF_SYSV_INT || scls == WF_SYSV_INT_INT))
                    {
                        const uint8_t gp0 = p_gp[a];
                        const int32_t disp = a_slot[a];
                        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0], WF_REG_RBP, disp);
                        if (scls == WF_SYSV_INT_INT)
                        {
                            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[gp0 + 1u], WF_REG_RBP, disp + 8);
                        }
                    }
                    else
                    {
                        wf_emit_sysv_struct_arg_load_warm(eng, scls, p_ssz[a], p_gp[a], p_fp[a], a_slot[a]);
                    }
                }
                else if (mode == 4u)
                {
                    wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), wf_arg_regs[p_gp[a]], WF_REG_RBP, a_slot[a]);
                }
                else if (mode == 5u)
                {
                    wf_emit_xmm_mem_cold(eng, false, p_kind[a] == 15u, p_fp[a], WF_REG_RBP, a_slot[a]);
                }
                else if (mode == 3u)
                {
                    wf_emit_str_lit_warm(eng, (uint32_t)a_val[a], wf_arg_regs[p_gp[a]]);
                }
                else if (mode == 6u)
                {
                    if (p_kind[a] == 14u)
                    {
                        wf_em_d(eng, WF_MOP_MOV_RI32 | (2u << 6), WF_REG_RAX, 0u, (int32_t)(uint32_t)a_val[a]);
                        wf_emit_xmm_mov_gp_cold(eng, true, false, p_fp[a], WF_REG_RAX);
                    }
                    else
                    {
                        wf_emit_movabs_i64_cold(eng, WF_REG_RAX, a_val[a]);
                        wf_emit_xmm_mov_gp_cold(eng, true, true, p_fp[a], WF_REG_RAX);
                    }
                }
            }
            if (n_fp != 0u)
            {
                wf_em_d(eng, WF_MOP_MOV_RI32 | (2u << 6), WF_REG_RAX, 0u, (int32_t)n_fp);
            }
            uint32_t sym_idx = eng->ident_sym_idx[fid];
            if (BUSTER_UNLIKELY(sym_idx == 0u))
            {
                sym_idx = wf_intern_undef_sym_cold(eng, fid);
            }
            wf_em_raw(eng, WF_MOP_CALL_REL32 | (3u << 6) | (BUSTER_WF_MOP_FLAG_RELOC << 20), sym_idx);
            if (ret_is_struct)
            {
                eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                (void)wf_frame_sub(eng, ret_st_sz > 0u ? ((ret_st_sz + 15u) & ~15u) : 16u);
                const int32_t ret_slot = eng->fn_next_slot;
                if (BUSTER_LIKELY(ret_cls == WF_SYSV_INT || ret_cls == WF_SYSV_INT_INT))
                {
                    wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot);
                    if (ret_cls == WF_SYSV_INT_INT)
                    {
                        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RDX, WF_REG_RBP, ret_slot + 8);
                    }
                }
                else
                {
                    wf_emit_sysv_struct_ret_store_warm(eng, ret_cls, ret_st_sz, ret_slot);
                }
                if (saved_live)
                {
                    wf_call_restore_regs_cold(eng, save_mask);
                }
                res = (WfExprOut){
                    .v = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, ret_slot),
                    .next_p = q,
                    .cc = 0u,
                };
            }
            else if (wf_ty_is_float(rty))
            {
                wf_emit_xmm_mov_gp_cold(eng, false, wf_ty_is_f64(rty), 0u, call_dst);
                if (saved_live)
                {
                    wf_call_restore_regs_cold(eng, save_mask);
                }
                res = (WfExprOut){
                    .v = wf_val_pack(call_dst, 0u, rty, 0),
                    .next_p = q,
                    .cc = 0u,
                };
            }
            else
            {
                if (call_dst != WF_REG_RAX)
                {
                    wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), call_dst, WF_REG_RAX);
                }
                if (saved_live)
                {
                    wf_call_restore_regs_cold(eng, save_mask);
                }
                res = (WfExprOut){
                    .v = wf_val_pack(call_dst, 0u, rty, 0),
                    .next_p = q,
                    .cc = 0u,
                };
            }
        }
    }
    return res;
}

// Warm escape for direct <=6 GP / <=16B struct / <=8 SSE calls, variadic GP leaf calls, and cold fallback.
// Keep `cold` on the entry so callers in .text.wf_hot_be keep identical branch layout, while omitting `minsize`
// and placing the body in .text.wf_warm_be (-O3) alongside wf_eval_call_reg_warm.
#if defined(__clang__)
__attribute__((noinline, cold, preserve_most, section(".text.wf_warm_be")))
#else
__attribute__((noinline, cold, section(".text.wf_warm_be")))
#endif
static WfExprOut wf_expr_call_slow_cold(
    WfEngine* eng, uint32_t lparen, uint32_t end, uint32_t fid, WfBind fb0, uint32_t dst_live)
{
    WfExprOut result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t call_dst = (uint8_t)(dst_live & 15u);
    const uint32_t call_live = dst_live >> 8;
    const uint32_t bk = wf_bind_sym_kind(fb0);

    // Direct warm paths in .text.wf_warm_be (-O3, zero HOT_BE changes, no -Oz wf_emit_call_full_cold):
    //   1) Variadic GP all-leaf calls (0..6 GP/ptr/imm/str leaves)
    //   2) Non-variadic direct calls with <=6 GP (incl. <=16B SysV structs) + <=8 XMM args/returns (leaf & non-leaf!)
    if (bk == WF_SYM_FUNC && eng->fn_proto_idx[fid] == 0u
#if BUSTER_WF_ENABLE_TRACE
        && eng->trace_on == 0u
#endif
    )
    {
        if (((fb0 >> 55) & 1u) != 0u)
        {
            const uint8_t* const kinds = tile->kind;
            const uint32_t* const datas = tile->data;
            const WfBind* const binds = eng->binds;
            WfVal lvals[6];
            uint32_t na = 0u;
            uint32_t q = lparen + 1u;
            bool ok = true;
            while (q < end && kinds[q] != WF_TOK_RPAREN)
            {
                if (na >= 6u)
                {
                    ok = false;
                    break;
                }
                const uint8_t ak = kinds[q];
                const uint8_t ak1 = kinds[q + 1u];
                if (ak1 != WF_TOK_COMMA && ak1 != WF_TOK_RPAREN)
                {
                    ok = false;
                    break;
                }
                WfVal lv = 0u;
                bool is_lf = false;
                if (ak == WF_TOK_IDENT)
                {
                    lv = binds[datas[q]];
                    const uint32_t aty = wf_val_type(lv);
                    const uint32_t rm = (aty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                    is_lf = wf_bind_is_fast(lv) && (aty & rm) == 0u;
                }
                else if ((uint32_t)(ak - WF_TOK_INT) <= 2u)
                {
                    const WfVal imm_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[q]);
                    const WfVal str_v = ((uint64_t)q << 32) | (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM);
                    lv = (ak == WF_TOK_STR) ? str_v : imm_v;
                    is_lf = true;
                }
                if (!is_lf)
                {
                    ok = false;
                    break;
                }
                lvals[na++] = lv;
                q += 1u + (uint32_t)(ak1 == WF_TOK_COMMA);
            }
            if (ok && q < end && kinds[q] == WF_TOK_RPAREN)
            {
                const uint32_t p64_mask = wf_bind_fn_p64_mask(fb0);
                if (call_live != 0u)
                {
                    wf_call_save_regs_cold(eng, call_live);
                }
                for (uint32_t a = 0u; a < na; a += 1u)
                {
                    const uint8_t areg = wf_arg_regs[a];
                    const WfVal av = lvals[a];
                    if (((uint32_t)av & 0x30u) == 0x30u)
                    {
                        wf_emit_str_lit_warm(eng, (uint32_t)(av >> 32), areg);
                    }
                    else
                    {
                        wf_load_widen_warm(eng, av, areg, ((p64_mask >> a) & 1u) != 0u);
                    }
                }
                wf_em_d(eng, WF_MOP_MOV_RI32 | (2u << 6), WF_REG_RAX, 0u, 0);
                uint32_t sym_idx = eng->ident_sym_idx[fid];
                if (sym_idx == 0u)
                {
                    sym_idx = wf_intern_undef_sym_cold(eng, fid);
                }
                wf_em_raw(eng, WF_MOP_CALL_REL32 | (3u << 6) | (BUSTER_WF_MOP_FLAG_RELOC << 20), sym_idx);
                if (call_dst != WF_REG_RAX)
                {
                    wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), call_dst, WF_REG_RAX);
                }
                if (call_live != 0u)
                {
                    wf_call_restore_regs_cold(eng, call_live);
                }
                result = (WfExprOut){
                    .v = wf_val_pack(call_dst, 0u, wf_val_type(fb0), 0),
                    .next_p = q + 1u,
                    .cc = 0u,
                };
                done = true;
            }
        }
        else
        {
            const WfExprOut wr = wf_eval_call_reg_warm(eng, lparen, end, fid, fb0, dst_live);
            if (wr.cc == 0u)
            {
                result = (WfExprOut){
                    .v = wr.v,
                    .next_p = wr.next_p,
                    .cc = 0u,
                };
                done = true;
            }
        }
    }
    if (!done)
    {
        const uint8_t cpd = tile->paren_depth[lparen];
        const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, lparen + 1u, end, cpd);
        const uint32_t next_p = rp < end ? rp + 1u : end;
        WfVal rv;
        if (bk != WF_SYM_FUNC && bk != WF_SYM_NONE)
        {
            const WfVal cv = wf_bind_is_fast(fb0) ? fb0 : wf_leaf_slow(eng, lparen - 1u, WF_REG_RAX);
            rv = wf_emit_call_full_cold(eng, 0u, lparen, rp, call_dst, call_live, cv, true);
        }
        else
        {
            if (bk == WF_SYM_FUNC && eng->fn_proto_idx[fid] != 0u)
            {
                wf_materialize_fn_proto_cold(eng, fid);
            }
            rv = wf_emit_call_full_cold(eng, fid, lparen, rp, call_dst, call_live, 0u, false);
        }
        result = (WfExprOut){
            .v = rv,
            .next_p = next_p,
            .cc = 0u,
        };
    }
    return result;
}

// The fast path of a narrow string literal at tok_p without escapes: copies it to .rodata and loads its address into
// dst. Returns false, emitting nothing, when it does not apply.
static inline __attribute__((always_inline)) bool wf_emit_str_lit_fast(WfEngine* eng, uint32_t tok_p, uint8_t dst)
{
    bool done = false;
    const uint32_t d = eng->tile->data[tok_p];
    const uint32_t soff = d + 1u;
    const uint32_t roff = eng->rodata_used;
    if (BUSTER_LIKELY((uint64_t)soff + 64u <= (uint64_t)eng->src_arena_cap && roff + 64u <= eng->rodata_cap))
    {
        const __m512i v = _mm512_loadu_si512((const void*)(eng->src + soff));
        const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
        const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
        if (BUSTER_LIKELY(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm)))))
        {
            const uint32_t slen = (uint32_t)__builtin_ctzll(qm);
            _mm512_storeu_si512((void*)(eng->rodata + roff), v);
            eng->rodata[roff + slen] = 0;
            eng->rodata_used = roff + slen + 1u;
            wf_em_raw(eng, WF_MOP_LEA_RIP | (3u << 6) | ((uint32_t)dst << 8) | (1u << 16) | (BUSTER_WF_MOP_FLAG_RELOC << 20), roff);
            done = true;
        }
    }
    return done;
}

// Loads the address of the string literal at tok_p into dst. A wide literal (#5345), whose byte before the quote is
// L, u or U, and a literal with an escape go through wf_leaf_slow.
BUSTER_WF_WARM_OZ
static void wf_emit_str_lit_warm(WfEngine* eng, uint32_t tok_p, uint8_t dst)
{
    if (BUSTER_UNLIKELY(wf_str_maybe_wide(eng->src[eng->tile->data[tok_p] - 1u])) || !wf_emit_str_lit_fast(eng, tok_p, dst))
    {
        (void)wf_leaf_slow(eng, tok_p, dst);
    }
}

// wf_emit_str_lit_warm that also returns the loaded value: a pointer to char, or for a wide literal a pointer to its
// code units (wf_expr_rare_atom_warm, which needs the type).
BUSTER_WF_WARM_OZ
static WfVal wf_emit_str_lit_val_warm(WfEngine* eng, uint32_t tok_p, uint8_t dst)
{
    WfVal result = wf_val_pack(dst, 0u, wf_ty_ptr(wf_ty_scalar(0u, false), 0u), 0);
    if (BUSTER_UNLIKELY(wf_str_maybe_wide(eng->src[eng->tile->data[tok_p] - 1u])) || !wf_emit_str_lit_fast(eng, tok_p, dst))
    {
        result = wf_leaf_slow(eng, tok_p, dst);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_emit_call_stack_args_cold(WfEngine* eng, const int32_t* slots, uint32_t na)
{
    const uint32_t stack_bytes = (((na - 6u) + 1u) & ~1u) * 8u;
    wf_em_d(eng, WF_MOP_SUB_RI | (3u << 6), WF_REG_RSP, 0u, (int32_t)stack_bytes);
    for (uint32_t a = 6u; a < na; a += 1u)
    {
        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, slots[a]);
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RSP, (int32_t)((a - 6u) * 8u));
    }
    return stack_bytes;
}

// Warm handler when a fast direct call hits a 2nd non-leaf arg or >6 args (right in .text.wf_warm_be!).
BUSTER_WF_WARM_OZ
static uint32_t wf_eval_call_multi_cold(
    WfEngine* eng, uint32_t p, uint32_t end, uint32_t fid, uint32_t sig_p64, uint32_t na_nl_lmask, uint32_t lbase)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t sig_idx = sig_p64 >> 8;
    const uint32_t p64_mask = sig_p64 & 0xffu;
    uint32_t na = na_nl_lmask & 0xffu;
    const uint32_t nl_idx = (na_nl_lmask >> 8) & 0xffu;
    const uint32_t leaf_mask = (na_nl_lmask >> 16) & 0x3fu;
    const WfVal* const lvals = eng->call_leaf_vals + lbase;

    int32_t slots[BUSTER_WF_MAX_PARAMS];
    uint64_t slot_mask = 0u;
    if (nl_idx != 0xffu)
    {
        eng->fn_next_slot -= 8;
        slots[nl_idx] = eng->fn_next_slot;
        slot_mask |= UINT64_C(1) << nl_idx;
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), wf_arg_regs[nl_idx], WF_REG_RBP, slots[nl_idx]);
    }

    while (p < end && kinds[p] != WF_TOK_RPAREN)
    {
        const uint32_t before = p;
        const WfExprOut ar = wf_eval_expr(eng, p, 0u);
        p = ar.next_p;
        const uint32_t aty = wf_val_type(ar.v);
        const bool need_w6 = (na < 6u) ? (((p64_mask >> na) & 1u) != 0u)
                                       : (sig_idx != 0u && sig_idx <= eng->fn_sig_count && na < eng->fn_sigs[sig_idx].nparams &&
                                          wf_ty_size_log2(wf_fn_sig_param_type(eng, &eng->fn_sigs[sig_idx], na)) == 3u);
        const bool rare_t = (aty & ~7u) != 0u && ((aty & BUSTER_WF_TY_PTR_MASK) == 0u || (aty & BUSTER_WF_TY_ARRAY) != 0u);
        if (BUSTER_UNLIKELY(rare_t))
        {
            wf_emit_call_arg_coerce_cold(eng, ar.v, na, sig_idx, p64_mask, WF_REG_RAX);
        }
        else
        {
            wf_load_widen_warm(eng, ar.v, WF_REG_RAX, need_w6);
        }
        if (na < BUSTER_WF_MAX_PARAMS)
        {
            eng->fn_next_slot -= 8;
            slots[na] = eng->fn_next_slot;
            slot_mask |= UINT64_C(1) << na;
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, slots[na]);
            na += 1u;
        }
        else
        {
            wf_fail_cold(eng, "call argument count exceeds BUSTER_WF_MAX_PARAMS");
        }
        if (p < end && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        else if (p == before)
        {
            p += 1u;
        }
    }
    if (p < end && kinds[p] == WF_TOK_RPAREN)
    {
        p += 1u;
    }

    const uint32_t stack_bytes = BUSTER_UNLIKELY(na > 6u) ? wf_emit_call_stack_args_cold(eng, slots, na) : 0u;
    const uint32_t nreg = na < 6u ? na : 6u;
    for (uint32_t a = 0u; a < nreg; a += 1u)
    {
        const uint8_t areg = wf_arg_regs[a];
        if (((slot_mask >> a) & 1u) != 0u)
        {
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), areg, WF_REG_RBP, slots[a]);
        }
        else if (((leaf_mask >> a) & 1u) != 0u)
        {
            const WfVal av = lvals[a];
            if ((av & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM))
            {
                wf_emit_str_lit_warm(eng, (uint32_t)(av >> 32), areg);
            }
            else if (wf_val_is_imm(av) && ((p64_mask >> a) & 1u) != 0u)
            {
                wf_em_d(eng, WF_MOP_MOV_RI32 | (3u << 6), areg, 0u, wf_val_disp(av));
            }
            else
            {
                wf_load_widen_warm(eng, av, areg, ((p64_mask >> a) & 1u) != 0u);
            }
        }
    }
    uint32_t sym_idx = eng->ident_sym_idx[fid];
    if (BUSTER_UNLIKELY(sym_idx == 0u))
    {
        sym_idx = wf_intern_undef_sym_cold(eng, fid);
    }
    wf_em_raw(eng, WF_MOP_CALL_REL32 | (3u << 6) | (BUSTER_WF_MOP_FLAG_RELOC << 20), sym_idx);
    if (stack_bytes != 0u)
    {
        wf_em_d(eng, WF_MOP_ADD_RI | (3u << 6), WF_REG_RSP, 0u, (int32_t)stack_bytes);
    }
    return p;
}

// Depth-indexed scratch register stack padded to 32 entries with WF_REG_RAX (0) -> zero bounds branch!
static const uint8_t wf_sreg[32] __attribute__((aligned(32))) = {
    WF_REG_R8, WF_REG_R9, WF_REG_R10, WF_REG_RSI, WF_REG_RDI, WF_REG_RDX, WF_REG_RCX, WF_REG_RAX,
};

// Warm bridge for the single non-leaf arg inside wf_eval_direct_call_hot:
// lives in .text.wf_warm_be right next to .text.wf_hot_be!
BUSTER_WF_WARM_OZ
static uint32_t wf_eval_call_1nl_pm(WfEngine* eng, uint32_t p, uint32_t end, uint32_t sig_p64, uint32_t na)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t areg = wf_arg_regs[na];
    const uint32_t p64_mask = sig_p64 & 0xffu;
    // Ultra-fast `p->field` call arg without calling wf_eval_expr (~3,500 hits on sqlite3.c)!
    if (p + 3u < end && kinds[p] == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_ARROW && kinds[p + 2u] == WF_TOK_IDENT &&
        ((uint32_t)(kinds[p + 3u] - WF_TOK_RPAREN) * (uint32_t)(kinds[p + 3u] - WF_TOK_COMMA)) == 0u)
    {
        const WfBind pb = eng->binds[datas[p]];
        const uint32_t pty = wf_val_type(pb);
        if (wf_bind_is_fast(pb) && (pty & BUSTER_WF_TY_STRUCT) != 0u && (pty & BUSTER_WF_TY_ARRAY) == 0u &&
            (pty & BUSTER_WF_TY_PTR_MASK) == (1u << BUSTER_WF_TY_PTR_SHIFT))
        {
            const WfVal mf = wf_member_lookup(eng, (pty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT, datas[p + 2u]);
            const uint32_t mty = wf_val_type(mf);
            const uint32_t rm = (mty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
            if ((mty & rm) == 0u)
            {
                uint8_t br = wf_val_reg(pb);
                if ((pb & BUSTER_WF_VAL_LVAL) != 0u)
                {
                    wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), areg, br, wf_val_disp(pb));
                    br = areg;
                }
                wf_load_widen_warm(eng, mf | (uint64_t)br, areg, ((p64_mask >> na) & 1u) != 0u);
                result = p + 3u + (uint32_t)(kinds[p + 3u] == WF_TOK_COMMA);
                done = true;
            }
        }
    }
    if (!done)
    {
        const uint32_t before = p;
        const WfExprOut ar = wf_eval_expr(eng, p, (uint32_t)areg << 8);
        p = ar.next_p;
        const uint32_t aty = wf_val_type(ar.v);
        const bool rare_t = (aty & ~7u) != 0u && ((aty & BUSTER_WF_TY_PTR_MASK) == 0u || (aty & BUSTER_WF_TY_ARRAY) != 0u);
        if (BUSTER_UNLIKELY(rare_t))
        {
            wf_emit_call_arg_coerce_cold(eng, ar.v, na, sig_p64 >> 8, p64_mask, areg);
        }
        else
        {
            wf_load_widen_warm(eng, ar.v, areg, ((p64_mask >> na) & 1u) != 0u);
        }
        if (p < end && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        else if (p == before)
        {
            p += 1u;
        }
        result = p;
    }
    return result;
}

BUSTER_WF_WARM_OZ
static uint32_t wf_vstk_live_mask_warm(const WfEngine* eng, uint32_t d_osp, uint32_t vsp)
{
    uint32_t live = (d_osp & 0x80u) != 0u ? eng->expr_outer_live : 0u;
    const WfVal* const vstk = eng->expr_vstk + eng->expr_stk_top;
    for (uint32_t i = 0u; i < vsp; i += 1u)
    {
        const WfVal sv = vstk[i];
        if ((sv & (BUSTER_WF_VAL_IMM | BUSTER_WF_VAL_STACK)) == 0u)
        {
            const uint8_t vr = wf_val_reg(sv);
            if (vr != WF_REG_RBX && vr < WF_REG_R12)
            {
                live |= UINT32_C(1) << vr;
            }
        }
    }
    return live;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_call_ret_struct_warm(WfEngine* eng, uint32_t rty)
{
    const uint32_t ret_sz = wf_type_byte_size_fast(eng, rty);
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    (void)wf_frame_sub(eng, (ret_sz + 15u) & ~15u);
    const int32_t ret_slot = eng->fn_next_slot;
    wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RAX, WF_REG_RBP, ret_slot);
    if (wf_sysv_struct_class(eng, rty) == WF_SYSV_INT_INT)
    {
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), WF_REG_RDX, WF_REG_RBP, ret_slot + 8);
    }
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, rty, ret_slot);
}

// Unified hot direct call lowerer (inside .text.wf_hot_be, ~1.2 KB, ZERO stack canary!):
// Single leaf-scan loop handles ALL all-leaf (0..6 args), 1-nonleaf + leaf args, AND GP variadic all-leaf calls!
BUSTER_WF_HOT_BE_PM_CC
static WfVal wf_eval_direct_call_hot(WfEngine* eng, uint32_t id)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const restrict kinds = tile->kind;
    const uint32_t* const restrict datas = tile->data;
    const WfBind* const restrict binds = eng->binds;
    uint32_t p = (uint32_t)eng->expr_io[0];
    const uint32_t end = eng->expr_end;
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t vsp = (uint32_t)eng->expr_io[3];

    const uint32_t sb = eng->expr_stk_top;
    const uint32_t cb = eng->expr_cast_top;
    uint32_t save_mask = (d_osp & 0x80u) != 0u ? eng->expr_outer_live : 0u;
    if (BUSTER_UNLIKELY(vsp != 0u))
    {
        save_mask = wf_vstk_live_mask_warm(eng, d_osp, vsp);
    }
    const uint32_t rb = (d_osp >> 16) & 7u;
    const uint8_t call_dst = (vsp == 0u && save_mask == 0u) ? WF_REG_RAX : ((rb + vsp < 7u) ? wf_sreg[rb + vsp] : WF_REG_R11);
    const uint32_t osp = d_osp & 0x3fu;
    eng->expr_stk_top = (uint16_t)(sb + (vsp > osp ? vsp : osp) + 1u);
    eng->expr_cast_top = (uint16_t)(cb + ((d_osp >> 20) & 15u));

    WfBind bv = binds[id];
    if (BUSTER_UNLIKELY(wf_bind_sym_kind(bv) == WF_SYM_FUNC && ((bv >> 32) & 1u) != 0u && eng->fn_proto_idx[id] != 0u))
    {
        wf_materialize_fn_proto_cold(eng, id);
        bv = binds[id];
    }
    WfVal ret_v;
    const uint32_t lbase = eng->call_leaf_top;
    if (BUSTER_LIKELY(wf_bind_sym_kind(bv) == WF_SYM_FUNC && ((bv >> 32) & 1u) == 0u && lbase + 6u <= 128u))
    {
        const uint32_t p64_mask = wf_bind_fn_p64_mask(bv);
        const uint32_t sig_p64 = (wf_bind_fn_sig(bv) << 8) | p64_mask;
        if (BUSTER_UNLIKELY(save_mask != 0u))
        {
            wf_call_save_regs_cold(eng, save_mask);
        }
        eng->call_leaf_top = lbase + 6u;
        WfVal* const lvals = eng->call_leaf_vals + lbase;
        uint32_t na = 0u;
        uint32_t leaf_mask = 0u;
        uint32_t nl_idx = 0xffu;
        bool multi = false;
        p += 2u;
#pragma clang loop vectorize(disable) unroll(disable)
        while (p < end && kinds[p] != WF_TOK_RPAREN)
        {
            if (BUSTER_LIKELY(na < 6u))
            {
                const uint8_t ak = kinds[p];
                const uint8_t ak1 = kinds[p + 1u];
                if (BUSTER_LIKELY(((uint32_t)(ak1 - WF_TOK_RPAREN) * (uint32_t)(ak1 - WF_TOK_COMMA)) == 0u))
                {
                    WfVal lv = 0u;
                    bool is_lf = false;
                    if (BUSTER_LIKELY(ak == WF_TOK_IDENT))
                    {
                        lv = binds[datas[p]];
                        const uint32_t aty = wf_val_type(lv);
                        const uint32_t rm = (aty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                        is_lf = wf_bind_is_fast(lv) && (aty & rm) == 0u;
                    }
                    else if ((uint32_t)(ak - WF_TOK_INT) <= 2u)
                    {
                        const WfVal imm_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[p]);
                        const WfVal str_v = ((uint64_t)p << 32) | (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM);
                        lv = (ak == WF_TOK_STR) ? str_v : imm_v;
                        is_lf = true;
                    }
                    if (BUSTER_LIKELY(is_lf))
                    {
                        lvals[na] = lv;
                        leaf_mask |= UINT32_C(1) << na;
                        na += 1u;
                        p += 2u;
                        if (ak1 == WF_TOK_RPAREN)
                        {
                            goto wf_call_emit;
                        }
                        continue;
                    }
                }
                if (nl_idx == 0xffu)
                {
                    nl_idx = na;
                    p = wf_eval_call_1nl_pm(eng, p, end, sig_p64, na);
                    na += 1u;
                    continue;
                }
            }
            multi = true;
            p = wf_eval_call_multi_cold(eng, p, end, id, sig_p64, (leaf_mask << 16) | (nl_idx << 8) | na, lbase);
            break;
        }
        if (BUSTER_LIKELY(!multi))
        {
            if (p < end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
        wf_call_emit:;
            uint32_t mc = eng->mop_count;
#pragma clang loop vectorize(disable) unroll(disable)
            for (uint32_t lm = leaf_mask; lm != 0u; lm &= lm - 1u)
            {
                const uint32_t a = (uint32_t)__builtin_ctz(lm);
                const uint8_t areg = wf_arg_regs[a];
                const WfVal av = lvals[a];
                const uint32_t ab_lo = (uint32_t)av;
                if (BUSTER_UNLIKELY((ab_lo & 0x30u) == 0x30u))
                {
                    eng->mop_count = mc;
                    wf_emit_str_lit_warm(eng, (uint32_t)(av >> 32), areg);
                    mc = eng->mop_count;
                    continue;
                }
                const uint32_t aty = ab_lo >> 8;
                const uint32_t tcls = (aty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (aty & 7u);
                const uint32_t p64 = (p64_mask >> a) & 1u;
                const uint32_t lut_op = wf_load_mop_lut[(((ab_lo >> 4) & 3u) << 3) | tcls];
                const uint32_t ld_op = (p64 != 0u && (ab_lo & BUSTER_WF_VAL_IMM) != 0u)
                                           ? (WF_MOP_MOV_RI32 | (3u << 6))
                                           : lut_op;
                wf_store_mop32(eng, mc, ld_op | ((uint32_t)areg << 8) | ((ab_lo & 15u) << 12), (uint32_t)(av >> 32));
                mc += (uint32_t)((ab_lo & 0x3fu) != (uint32_t)areg);
                if (BUSTER_UNLIKELY(p64 != 0u && (ab_lo & BUSTER_WF_VAL_IMM) == 0u && (aty & BUSTER_WF_TY_PTR_MASK) == 0u && (aty & 3u) < 3u))
                {
                    eng->mop_count = mc;
                    wf_emit_widen32_warm(eng, aty, areg);
                    mc = eng->mop_count;
                }
            }
            uint32_t sym_idx = eng->ident_sym_idx[id];
            if (BUSTER_UNLIKELY(sym_idx == 0u))
            {
                eng->mop_count = mc;
                sym_idx = wf_intern_undef_sym_cold(eng, id);
                mc = eng->mop_count;
            }
            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_CALL_REL32, 3u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)sym_idx));
            eng->mop_count = mc;
        }
        eng->call_leaf_top = lbase;
        const uint32_t rty = wf_val_type(bv);
        if (BUSTER_UNLIKELY((rty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT))
        {
            ret_v = wf_call_ret_struct_warm(eng, rty);
        }
        else
        {
            if (call_dst != WF_REG_RAX)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, call_dst, WF_REG_RAX, 0u, 0u, 0));
            }
            ret_v = wf_val_pack(call_dst, 0u, rty, 0);
        }
        if (BUSTER_UNLIKELY(save_mask != 0u))
        {
            wf_call_restore_regs_cold(eng, save_mask);
        }
    }
    else
    {
        const WfExprOut cr = wf_expr_call_slow_cold(eng, p + 1u, end, id, bv, (save_mask << 8) | call_dst);
        ret_v = cr.v;
        p = cr.next_p;
    }
    eng->expr_stk_top = (uint16_t)sb;
    eng->expr_cast_top = (uint16_t)cb;
    eng->expr_io[0] = (uint64_t)p;
    return ret_v;
}

// Cold spill helper when expression stack depth >= 5: spills volatile scratch-reg operands to an rbp slot so
// deeper subexpressions (divisions clobbering RDX, shifts clobbering RCX, or depth >= 7 reusing RAX) never clobber LHS!
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_spill_vtop_cold(WfEngine* eng, WfVal v, uint32_t push_op)
{
    WfVal result;
    if (wf_val_is_imm(v) || wf_val_is_stack(v))
    {
        result = v;
    }
    else
    {
        const uint8_t reg = wf_val_reg(v);
        if (((UINT32_C(0x0fc7) >> reg) & 1u) == 0u)
        {
            result = v;
        }
        else
        {
            const uint8_t op = (uint8_t)((push_op >> 9) & 0x3fu);
            const bool is_assign = (push_op != 0u) && ((push_op & 0x100u) == 0u) && (op >= WF_TOK_ASSIGN && op <= WF_TOK_SHR_ASSIGN);
            if (is_assign && wf_val_is_lval(v))
            {
                result = v;
            }
            else
            {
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
                    result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, ty, slot);
                }
                else
                {
                    if ((ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                    {
                        result = v;
                    }
                    else
                    {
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
                        result = wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, sty, slot);
                    }
                }
            }
        }
    }
    return result;
}

typedef struct WfExprRes WfExprRes;
struct WfExprRes
{
    WfVal v;
    uint32_t next_p;
};

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_flush_mops_cold(WfEngine* eng)
{
    wf_encode_flush(eng);
}

BUSTER_WF_PRESERVE_COLD
static void wf_init_local_mem_cold(WfEngine* eng, int32_t base_slot, uint32_t ty, uint32_t* pos_io, uint32_t limit);

// Parses C17 abstract type-name `(Type)` (including `T (*)[N]`, `T (*)(...)`, `T[N][M]`) and returns cp+1 after `)`, else 0.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_parse_type_name_cold(WfEngine* eng, uint32_t cp, uint32_t end, uint32_t* out_ty)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const pdepths = tile->paren_depth;
    uint32_t cty = 0u;
    if (!wf_parse_type(eng, &cp, end, &cty, NULL, NULL, NULL))
    {
        result = 0u;
    }
    else
    {
        if (cp < end && kinds[cp] == WF_TOK_LPAREN)
        {
            if (cp + 1u < end && kinds[cp + 1u] == WF_TOK_LBRACE)
            {
                result = 0u;
                done = true;
            }
            else
            {
                const uint8_t pd = pdepths[cp];
                uint32_t q = cp + 1u;
                uint32_t nstars = 0u;
                while (q < end && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                                   kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE ||
                                   kinds[q] == WF_TOK_KW_ATTRIBUTE))
                {
                    if (kinds[q] == WF_TOK_KW_ATTRIBUTE)
                    {
                        wf_skip_attr_cold(eng, &q, end, NULL);
                        continue;
                    }
                    if (kinds[q] == WF_TOK_STAR)
                    {
                        nstars += 1u;
                    }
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
                                if (dv > 0)
                                {
                                    d = wf_array_dim(eng, dv);
                                }
                            }
                            if (cp < end && kinds[cp] == WF_TOK_RBRACKET)
                            {
                                cp += 1u;
                            }
                            if (nd < 8u)
                            {
                                dims[nd++] = d;
                            }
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
                        if (cp < end && kinds[cp] == WF_TOK_RPAREN)
                        {
                            cp += 1u;
                        }
                        wf_skip_attr_cold(eng, &cp, end, NULL);
                        cty = wf_ty_fnptr(cty);
                        for (uint32_t s = 1u; s < nstars; s += 1u)
                        {
                            cty = wf_ty_ptr(cty, 0u);
                        }
                    }
                    else
                    {
                        for (uint32_t s = 0u; s < nstars; s += 1u)
                        {
                            cty = wf_ty_ptr(cty, 0u);
                        }
                    }
                }
                else
                {
                    cp = wf_find_rparen_depth(tile->rparen_mask, pdepths, cp + 1u, end, pd);
                    if (cp < end && kinds[cp] == WF_TOK_RPAREN)
                    {
                        cp += 1u;
                    }
                }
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
                    if (dv > 0)
                    {
                        d = wf_array_dim(eng, dv);
                    }
                }
                if (cp < end && kinds[cp] == WF_TOK_RBRACKET)
                {
                    cp += 1u;
                }
                if (nd < 8u)
                {
                    dims[nd++] = d;
                }
            }
            for (int i = (int)nd - 1; i >= 0; i -= 1)
            {
                cty = wf_make_array_type_cold(eng, cty, dims[i]);
            }
        }
        if (!done)
        {
            if (cp < end && kinds[cp] == WF_TOK_RPAREN)
            {
                if (out_ty != NULL)
                {
                    *out_ty = cty;
                }
                result = cp + 1u;
            }
            else
            {
                result = 0u;
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static WfVal wf_eval_builtin_expr_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint8_t dst_reg, uint32_t outer_live, uint32_t* out_next)
{
    WfVal result;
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
        result = wf_val_pack(dst_reg, 0u, wf_ty_float(false), 0);
    }
    else
    {
        if (kw == WF_TOK_KW_BUILTIN_INF)
        {
            wf_emit_movabs_i64_cold(eng, dst_reg, UINT64_C(0x7ff0000000000000));
            result = wf_val_pack(dst_reg, 0u, wf_ty_float(true), 0);
        }
        else
        {
            if (kw == WF_TOK_KW_BUILTIN_VA_END)
            {
                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
            }
            else
            {
                if (kw == WF_TOK_KW_SYNC_SYNCHRONIZE)
                {
                    const uint8_t mfence[3] = { 0x0fu, 0xaeu, 0xf0u };
                    wf_emit_raw_cold(eng, mfence, 3u);
                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
                }
                else
                {
                    // Find first top-level comma inside (...) if present:
                    uint32_t comma = arg_s;
                    while (comma < end_p && !(kinds[comma] == WF_TOK_COMMA && pdepths[comma] == pd))
                    {
                        comma += 1u;
                    }

                    if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
                    {
                        const WfVal pv = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
                        const uint32_t val_ty = wf_ty_deref_ext(eng, wf_ty_strip_bitfield(wf_val_type(pv)));
                        wf_emit_load_lval(eng, pv, dst_reg);
                        uint32_t lsz = 2u;
                        const uint32_t lop = wf_load_op_for_type(val_ty, &lsz);
                        wf_emit_mop_fast(eng, wf_mop_pack(lop, lsz, dst_reg, dst_reg, 0u, 0u, 0));
                        result = wf_val_pack(dst_reg, 0u, val_ty, 0);
                    }
                    else
                    {
                        if (kw == WF_TOK_KW_ATOMIC_STORE_N)
                        {
                            uint32_t comma2 = comma < end_p ? comma + 1u : end_p;
                            while (comma2 < end_p && !(kinds[comma2] == WF_TOK_COMMA && pdepths[comma2] == pd))
                            {
                                comma2 += 1u;
                            }
                            const WfVal pv = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
                            const uint32_t val_ty = wf_ty_deref_ext(eng, wf_ty_strip_bitfield(wf_val_type(pv)));
                            wf_emit_load_lval(eng, pv, dst_reg);
                            eng->fn_next_slot -= 8;
                            const int32_t pslot = eng->fn_next_slot;
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, dst_reg, WF_REG_RBP, 0u, 0u, pslot));
                            WfVal vv = wf_lower_expr_slice_ex(eng, comma < end_p ? comma + 1u : end_p, comma2, dst_reg, outer_live);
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
                            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
                        }
                        else
                        {
                            if (kw >= WF_TOK_KW_ATOMIC_EXCHANGE_N && kw <= WF_TOK_KW_ATOMIC_FETCH_XOR)
                            {
                                result = wf_eval_atomic_rmw_cold(eng, kw, arg_s, end_p, pd, dst_reg, outer_live);
                            }
                            else
                            {
                                if (kw == WF_TOK_KW_BUILTIN_FLOOR || kw == WF_TOK_KW_BUILTIN_CEIL)
                                {
                                    WfVal fv = wf_lower_expr_slice_ex(eng, arg_s, end_p, dst_reg, outer_live);
                                    if (!wf_ty_is_f64(wf_val_type(fv)))
                                    {
                                        fv = wf_emit_cast_cold(eng, fv, wf_ty_float(true), dst_reg);
                                    }
                                    wf_emit_load_lval(eng, fv, dst_reg);
                                    wf_emit_xmm_mov_gp_cold(eng, true, true, 0u, dst_reg);
                                    // SSE4.1 `roundsd xmm0, xmm0, imm8` (1=floor, 2=ceil):
                                    const uint8_t rnd[6] = { 0x66u, 0x0fu, 0x3au, 0x0bu, 0xc0u, kw == WF_TOK_KW_BUILTIN_FLOOR ? 0x01u : 0x02u };
                                    wf_emit_raw_cold(eng, rnd, 6u);
                                    wf_emit_xmm_mov_gp_cold(eng, false, true, 0u, dst_reg);
                                    result = wf_val_pack(dst_reg, 0u, wf_ty_float(true), 0);
                                }
                                else
                                {
                                    if (kw == WF_TOK_KW_BUILTIN_EXPECT)
                                    {
                                        result = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
                                    }
                                    else
                                    {
                                        if (kw == WF_TOK_KW_BUILTIN_VA_START)
                                        {
                                            const WfVal ap = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
                                            wf_emit_va_start_cold(eng, ap);
                                            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
                                        }
                                        else
                                        {
                                            if (kw == WF_TOK_KW_BUILTIN_VA_COPY)
                                            {
                                                const WfVal dst_v = wf_lower_expr_slice_ex(eng, arg_s, comma, WF_REG_R8, outer_live);
                                                const WfVal src_v = wf_lower_expr_slice_ex(eng, comma < end_p ? comma + 1u : end_p, end_p, WF_REG_R9, outer_live | (UINT32_C(1) << WF_REG_R8));
                                                wf_emit_va_copy_cold(eng, dst_v, src_v);
                                                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
                                            }
                                            else
                                            {
                                                if (kw == WF_TOK_KW_BUILTIN_VA_ARG)
                                                {
                                                    const WfVal ap = wf_lower_expr_slice_ex(eng, arg_s, comma, dst_reg, outer_live);
                                                    uint32_t arg_ty = wf_ty_scalar(2u, false);
                                                    if (comma < end_p)
                                                    {
                                                        (void)wf_parse_type_name_cold(eng, comma + 1u, end_p + 1u, &arg_ty);
                                                    }
                                                    result = wf_emit_va_arg_cold(eng, ap, arg_ty, dst_reg);
                                                }
                                                else
                                                {
                                                    // Bit-manipulation builtins (__builtin_clz/clzll/ctz/ctzll/bswap16/32/64):
                                                    const WfVal v = wf_lower_expr_slice_ex(eng, arg_s, end_p, dst_reg, outer_live);
                                                    wf_emit_load_lval(eng, v, dst_reg);
                                                    wf_emit_clz_ctz_bswap_cold(eng, kw, dst_reg, dst_reg);
                                                    uint32_t rty = wf_ty_scalar(2u, false);
                                                    if (kw == WF_TOK_KW_BUILTIN_BSWAP16)
                                                    {
                                                        rty = wf_ty_scalar(1u, true);
                                                    }
                                                    else if (kw == WF_TOK_KW_BUILTIN_BSWAP32)
                                                    {
                                                        rty = wf_ty_scalar(2u, true);
                                                    }
                                                    else if (kw == WF_TOK_KW_BUILTIN_BSWAP64)
                                                    {
                                                        rty = wf_ty_scalar(3u, true);
                                                    }
                                                    result = wf_val_pack(dst_reg, 0u, rty, 0);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Compact out-of-line complex `[expr]` array indexing helper (preserve_all -> zero caller spills!).
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_emit_index_complex(WfEngine* eng, WfVal base_v, uint32_t idx_s, uint32_t idx_e, uint8_t breg, uint8_t ireg, uint32_t outer_live)
{
    WfVal result;
    if (BUSTER_UNLIKELY(ireg == breg))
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
    if (wf_ty_is_vector(eng, bty))
    {
        const uint8_t sbase = wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, breg, sbase, 0u, 0u, wf_val_disp(base_v)));
        const uint32_t ety = wf_vec_elem_ty(eng, bty);
        const uint32_t elog2 = wf_ty_size_log2(ety);
        if (wf_val_is_imm(idx_v))
        {
            const uint32_t ity = wf_ty_strip_bitfield(wf_val_type(idx_v));
            const uint64_t disp = wf_imm_to_u64(idx_v, ity) << elog2;
            if (wf_disp_fits32(disp) && wf_disp_fits32(disp + (UINT64_C(1) << elog2)))
            {
                result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, ety, (int32_t)disp);
            }
            else
            {
                wf_emit_wide_addr_cold(eng, breg, breg, disp);
                result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, ety, 0);
            }
        }
        else
        {
            wf_emit_load_lval(eng, idx_v, ireg);
            const uint32_t ity = wf_ty_strip_bitfield(wf_val_type(idx_v));
            if (wf_ty_size_log2(ity) < 3u && (ity & BUSTER_WF_TY_UNSIGNED) == 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, ireg, 0u, 0));
            result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, ety, 0);
        }
    }
    else
    {
        // 16-byte elements take the scaled addition below: an index's SIB scale stops at 8.
        if (BUSTER_LIKELY((bty & BUSTER_WF_TY_PTR_MASK) != 0u && (bty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_COMPLEX_ARR)) == 0u &&
                             !wf_ty_is_ptr_wide(bty)))
        {
            if ((base_v & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
            {
                const uint8_t br = wf_val_reg(base_v);
                if (br != breg)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 3u, breg, br, 0u, 0u, 0));
                }
            }
            else if ((bty & BUSTER_WF_TY_ARRAY) != 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, breg, wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v), 0u, 0u, wf_val_disp(base_v)));
            }
            else
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, breg, wf_val_is_stack(base_v) ? WF_REG_RBP : wf_val_reg(base_v), 0u, 0u, wf_val_disp(base_v)));
            }
            const uint32_t pdepth = (bty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
            const uint32_t elog2 = (pdepth > 1u || (wf_ty_is_fnptr(bty) && (bty & 3u) < 3u))
                                       ? 3u
                                       : ((bty >> BUSTER_WF_TY_PELEM_SHIFT) & 3u);
            if (wf_val_is_imm(idx_v))
            {
                const uint32_t ity = wf_ty_strip_bitfield(wf_val_type(idx_v));
                const uint64_t disp = wf_imm_to_u64(idx_v, ity) << elog2;
                if (wf_disp_fits32(disp) && wf_disp_fits32(disp + (UINT64_C(1) << elog2)))
                {
                    result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), (int32_t)disp);
                }
                else
                {
                    wf_emit_wide_addr_cold(eng, breg, breg, disp);
                    result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), 0);
                }
            }
            else
            {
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
                        wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, 2u, ireg, ir, 0u, 0u, 0));
                        if (!is_uns)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
                        }
                    }
                    else if (isz == 1u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, 2u, ireg, ir, 0u, 0u, 0));
                        if (!is_uns)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
                        }
                    }
                    else if (isz == 2u)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(is_uns ? WF_MOP_MOV_RR : WF_MOP_MOVSXD_RR, is_uns ? 2u : 3u, ireg, ir, 0u, 0u, 0));
                    }
                    else
                    {
                        idx_r = ir;
                    }
                }
                else if (isz == 2u && !is_uns && !wf_ty_is_bitfield(raw_ity))
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP32S, 3u, ireg, wf_val_reg(idx_v), 0u, 0u, wf_val_disp(idx_v)));
                }
                else
                {
                    wf_emit_load_lval_slow(eng, idx_v, ireg);
                    if (is_signed_sub64)
                    {
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, ireg, ireg, 0u, 0u, 0));
                    }
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_SIB, elog2, breg, breg, idx_r, 0u, 0));
                result = wf_val_pack(breg, BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), 0);
            }
        }
        else
        {
            const WfVal addr = wf_emit_binop_slow(eng, WF_TOK_PLUS, base_v, idx_v, breg);
            result = wf_val_pack(wf_val_reg(addr), BUSTER_WF_VAL_LVAL, wf_ty_deref_ext(eng, bty), 0);
        }
    }
    return result;
}

// Cold index helper for non-leaf subscripts, struct/16B arrays, or inverted `i[a]` indexing.
BUSTER_WF_PRESERVE_COLD_OZ
static WfExprRes wf_expr_index_cold(WfEngine* eng, WfVal vtop, uint32_t p, uint32_t end, uint32_t slot_info, uint32_t outer_live)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t slot = (slot_info >> 8) + (slot_info & 0xffu);
    const uint8_t breg = wf_sreg[slot & 31u];
    uint32_t bd = 1u;
    uint32_t q = p + 1u;
    while (q < end && bd > 0u)
    {
        if (kinds[q] == WF_TOK_LBRACKET)
        {
            bd += 1u;
        }
        else if (kinds[q] == WF_TOK_RBRACKET)
        {
            bd -= 1u;
        }
        q += 1u;
    }
    vtop = wf_emit_index_complex(eng, vtop, p + 1u, q - 1u, breg, wf_sreg[(slot + 1u) & 31u], outer_live);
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
    if (save_mask != 0u)
    {
        wf_call_save_regs_cold(eng, save_mask);
    }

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

    if (save_mask != 0u)
    {
        wf_call_restore_regs_cold(eng, save_mask);
    }
    while (eng->undo_count > saved_undo)
    {
        const WfUndo u = eng->undo[--eng->undo_count];
        eng->binds[u.ident_id] = u.prev;
    }
    eng->fn_body_end = saved_body_end;
    memcpy(eng->ctrl, saved_ctrl, sizeof(saved_ctrl));
    memcpy(eng->ctrl_cont_lbl, saved_cont, sizeof(saved_cont));

    uint32_t np = blk_end < end ? blk_end + 1u : end;
    if (np < end && kinds[np] == WF_TOK_RPAREN)
    {
        np += 1u;
    }
    *out_next = np;
    return res;
}

BUSTER_WF_PRESERVE_WARM_PM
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
// Threshold for replacing unrolled 8-byte zero stores with `rep stosq` (#5315).
// Measured on Ryzen 7 9700X (Zen 5): ERMS startup jumps at 128 B (~8.5 ns vs 1.2 ns unrolled),
// crossing over near ~850 B (1024 B: 9.7 ns vs 11.0 ns; 4096 B: 14.6 ns vs 45.6 ns). At 512 B
// (64 qwords), sqlite3.o (max 192 B), shell.o (144 B), Lua (0) and musl (max 336 B) stay byte-identical
// while raddbg.o (-190 KB, 328 sites), resources.o (-64.5%), campaign.o (-19.2%), and 64 MiB locals emit 20 B.
#define BUSTER_WF_ZERO_REP_THRESHOLD 512u

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_zero_slot_cold(WfEngine* eng, int32_t slot_off, uint32_t zsz, uint32_t live_mask)
{
    const uint64_t nbytes64 = ((uint64_t)zsz + 7u) & ~UINT64_C(7);
    if (nbytes64 >= BUSTER_WF_OBJ_LIMIT)
    {
        wf_fail_cold(eng, "local frame reaches 2^31 bytes");
    }
    else if (nbytes64 < (uint64_t)BUSTER_WF_ZERO_REP_THRESHOLD)
    {
        const uint32_t nbytes = (uint32_t)nbytes64;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        for (uint32_t zo = 0u; zo < nbytes; zo += 8u)
        {
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, slot_off + (int32_t)zo));
        }
    }
    else if (slot_off >= 0 || (int64_t)slot_off + (int64_t)nbytes64 > 0)
    {
        wf_fail_cold(eng, "local frame reaches 2^31 bytes");
    }
    else
    {
        const uint32_t clobber = live_mask & ((UINT32_C(1) << WF_REG_RDI) | (UINT32_C(1) << WF_REG_RCX) | (UINT32_C(1) << WF_REG_RAX));
        if (clobber != 0u)
        {
            wf_call_save_regs_cold(eng, clobber);
        }
        wf_maybe_flush_mops(eng);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, slot_off));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RCX, 0u, 0u, 0u, (int32_t)(nbytes64 >> 3)));
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
        wf_emit_raw_u32(eng, UINT32_C(0x00AB48F3), 3u); // rep stosq (SysV AMD64 ABI guarantees DF=0)
        if (clobber != 0u)
        {
            wf_call_restore_regs_cold(eng, clobber);
        }
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_compound_lit_cold(WfEngine* eng, uint32_t cty, uint32_t cnext, uint32_t end, uint32_t* out_p)
{
    const WfTile* const tile = eng->tile;
    if ((cty & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(cty) != 0u &&
        eng->arr_info[wf_ty_arr_id(cty)].elem_count == 0u)
    {
        const uint32_t ety = eng->arr_info[wf_ty_arr_id(cty)].elem_type;
        uint32_t cnt = 1u;
        uint32_t q = cnext + 1u;
        uint32_t bd = 1u;
        while (q < end && bd > 0u)
        {
            if (tile->kind[q] == WF_TOK_LBRACE)
            {
                bd += 1u;
            }
            else if (tile->kind[q] == WF_TOK_RBRACE)
            {
                bd -= 1u;
            }
            else if (tile->kind[q] == WF_TOK_COMMA && bd == 1u && q + 1u < end && tile->kind[q + 1u] != WF_TOK_RBRACE)
            {
                cnt += 1u;
            }
            q += 1u;
        }
        if (wf_ty_is_elided_aggregate(ety))
        {
            cnt = wf_count_init_elems_cold(eng, ety, cnext, end);
        }
        else
        {
            cnt = wf_count_scalar_lit_elems_cold(eng, cnext, end, cnt);
        }
        cty = wf_make_array_type_cold(eng, ety, cnt);
    }
    const uint32_t sz = wf_type_byte_size(eng, cty);
    const uint32_t alloc_sz = (sz + 15u) & ~15u;
    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
    const int32_t slot = wf_frame_sub(eng, alloc_sz > 0u ? alloc_sz : 16u);
    uint32_t p = cnext;
    if (!eng->failed)
    {
        // Caller wf_expr_lparen_rare_cold already saved save_mask (outer_live | vstk volatile regs, including rdi/rcx/rax).
        wf_emit_zero_slot_cold(eng, slot, alloc_sz > 0u ? alloc_sz : 8u, 0u);
        wf_init_local_mem_cold(eng, slot, cty, &p, end);
    }
    *out_p = p;
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, cty, slot);
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_stmt_expr_wrap_cold(WfEngine* eng, uint32_t p, uint32_t end, uint8_t sreg_v, uint32_t outer_live, uint32_t stk_base, uint32_t vsp, uint32_t* out_p)
{
    const WfVal* const vstk = eng->expr_vstk + stk_base;
    uint32_t se_live = outer_live;
    for (uint32_t i = 0u; i < vsp; i += 1u)
    {
        if (!wf_val_is_imm(vstk[i]) && !wf_val_is_stack(vstk[i]))
        {
            const uint8_t vr = wf_val_reg(vstk[i]);
            if (vr != WF_REG_RBX && vr < WF_REG_R12)
            {
                se_live |= UINT32_C(1) << vr;
            }
        }
    }
    return wf_eval_stmt_expr_cold(eng, p, end, sreg_v, se_live, out_p);
}

// 1-arg preserve_most cold wrappers for wf_eval_expr (via eng->expr_io[0..5]):
// Keep rdx/rcx/r8/r9/r10 100% untouched across every cold call -> zero hot-loop spills in wf_eval_expr!
BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_rare_atom_io_cold(WfEngine* eng)
{
    const WfTile* const tile = eng->tile;
    uint32_t p = (uint32_t)eng->expr_io[0];
    const uint32_t end = eng->expr_end;
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t vsp = (uint32_t)eng->expr_io[3];
    const uint32_t sb = eng->expr_stk_top;
    const uint32_t cb = eng->expr_cast_top;
    const uint32_t osp = d_osp & 0x3fu;
    const uint8_t sreg_v = wf_sreg[((d_osp >> 16) & 7u) + vsp];
    uint32_t outer_live = (d_osp & 0x80u) != 0u ? eng->expr_outer_live : 0u;
    if (vsp != 0u)
    {
        const WfVal* const vstk = eng->expr_vstk + sb;
        for (uint32_t i = 0u; i < vsp; i += 1u)
        {
            if (!wf_val_is_imm(vstk[i]) && !wf_val_is_stack(vstk[i]))
            {
                const uint8_t vr = wf_val_reg(vstk[i]);
                if (vr != WF_REG_RBX && vr < WF_REG_R12)
                {
                    outer_live |= UINT32_C(1) << vr;
                }
            }
        }
    }
    eng->expr_stk_top = (uint16_t)(sb + (vsp > osp ? vsp : osp) + 1u);
    eng->expr_cast_top = (uint16_t)(cb + ((d_osp >> 20) & 15u));

    const uint8_t k = tile->kind[p];
    uint32_t np = p + 1u;
    WfVal res;
    if (k == WF_TOK_CHAR)
    {
        res = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)tile->data[p]);
    }
    else if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
    {
        res = wf_eval_sizeof_cold(eng, p, end, &np);
    }
    else if (k == WF_TOK_KW_BUILTIN_OFFSETOF)
    {
        const int64_t off = wf_eval_offsetof_cold(eng, p, end, &np);
        res = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)off);
    }
    else if (k == WF_TOK_KW_GENERIC)
    {
        res = wf_eval_generic_cold(eng, p, end, sreg_v, outer_live, &np);
    }
    else if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_LAST)
    {
        res = wf_eval_builtin_expr_cold(eng, p, end, sreg_v, outer_live, &np);
    }
    else if (k == WF_TOK_STR && p + 1u < end && tile->kind[p + 1u] == WF_TOK_STR && wf_str_adj_width(eng, p, end) > 1u)
    {
        res = wf_emit_wide_str_cold(eng, &p, end, sreg_v);
        np = p;
    }
    else if (k == WF_TOK_STR && p + 1u < end && tile->kind[p + 1u] == WF_TOK_STR)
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
                cur += wf_unescape_str_cold(eng, eng->src + d + 1u, slen, eng->rodata + cur);
            }
            else
            {
                wf_fail_cold(eng, "rodata buffer capacity exceeded");
                break;
            }
            p += 1u;
        }
        if (cur < eng->rodata_cap)
        {
            eng->rodata[cur++] = 0;
        }
        else
        {
            wf_fail_cold(eng, "rodata buffer capacity exceeded");
        }
        eng->rodata_used = cur;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, sreg_v, 0u, 1u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)roff));
        np = p;
        res = wf_val_pack(sreg_v, 0u, wf_ty_ptr(wf_ty_scalar(0u, false), 0u), 0);
    }
    else if (k == WF_TOK_LAND && p + 1u < end && tile->kind[p + 1u] == WF_TOK_IDENT)
    {
        const uint32_t lbl = wf_get_goto_label_cold(eng, tile->data[p + 1u]);
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, sreg_v, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl));
        np = p + 2u;
        res = wf_val_pack(sreg_v, 0u, wf_ty_ptr(0u, 0u), 0);
    }
    else
    {
        res = wf_leaf_slow(eng, p, sreg_v);
    }
    eng->expr_stk_top = (uint16_t)sb;
    eng->expr_cast_top = (uint16_t)cb;
    eng->expr_io[0] = (uint64_t)np;
    return res;
}

// Compact warm handler for CHAR, single STR (AVX-512), and INT64 -> kills .text.unlikely escapes!
BUSTER_WF_WARM_OZ
static WfVal wf_expr_rare_atom_warm(WfEngine* eng)
{
    WfVal result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t p = (uint32_t)eng->expr_io[0];
    const uint32_t end = eng->expr_end;
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t vsp = (uint32_t)eng->expr_io[3];
    const uint8_t sv = wf_sreg[((d_osp >> 16) & 7u) + vsp];
    const uint8_t k = kinds[p];

    if (k == WF_TOK_CHAR)
    {
        eng->expr_io[0] = (uint64_t)(p + 1u);
        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[p]);
    }
    else
    {
        if (k == WF_TOK_STR && (p + 1u >= end || kinds[p + 1u] != WF_TOK_STR))
        {
            result = wf_emit_str_lit_val_warm(eng, p, sv);
            eng->expr_io[0] = (uint64_t)(p + 1u);
        }
        else
        {
            if (k == WF_TOK_INT64)
            {
                const uint32_t d = datas[p];
                if (BUSTER_LIKELY(d < eng->i64_count))
                {
                    const uint64_t val = eng->i64_pool[d];
                    const uint32_t ty = eng->i64_type[d];
                    if (wf_ty_size_log2(ty) == 2u)
                    {
                        result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, ty, (int32_t)(uint32_t)val);
                    }
                    else
                    {
                        result = wf_pack_or_emit_i64(eng, ty, val, sv);
                    }
                    eng->expr_io[0] = (uint64_t)(p + 1u);
                    done = true;
                }
            }
            if (!done)
            {
                if (k == WF_TOK_KW_SIZEOF && p + 3u < end && kinds[p + 1u] == WF_TOK_LPAREN)
                {
                    const uint64_t tr = wf_parse_fast_type_warm(eng, p + 2u, end);
                    if (tr != UINT64_MAX)
                    {
                        uint32_t q = (uint32_t)(tr >> 32);
                        uint32_t ty = (uint32_t)tr & BUSTER_WF_TY_MASK;
                        while (q < end && kinds[q] == WF_TOK_STAR)
                        {
                            ty = wf_ty_ptr_warm(ty);
                            q += 1u;
                        }
                        if (q < end && kinds[q] == WF_TOK_RPAREN)
                        {
                            eng->expr_io[0] = (uint64_t)(q + 1u);
                            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)wf_type_byte_size(eng, ty));
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        if (kinds[p + 2u] == WF_TOK_IDENT && kinds[p + 3u] == WF_TOK_RPAREN)
                        {
                            const WfBind bv = eng->binds[datas[p + 2u]];
                            const uint32_t bk = wf_bind_sym_kind(bv);
                            if (wf_bind_is_fast(bv) || (uint32_t)(bk - WF_SYM_GLOBAL_DATA) <= 2u)
                            {
                                eng->expr_io[0] = (uint64_t)(p + 4u);
                                result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(3u, true), (int32_t)wf_type_byte_size(eng, wf_val_type(bv)));
                                done = true;
                            }
                        }
                    }
                }
                if (!done)
                {
                    result = wf_expr_rare_atom_io_cold(eng);
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_OZ
static WfVal wf_leaf_warm(WfEngine* eng, uint32_t p, uint8_t sv)
{
    WfVal result;
    const uint32_t id = eng->tile->data[p];
    const WfBind bv = eng->binds[id];
    const uint32_t bk = wf_bind_sym_kind(bv);
    if (BUSTER_LIKELY((uint32_t)(bk - WF_SYM_GLOBAL_DATA) <= 3u))
    {
        const uint32_t bty = wf_val_type(bv);
        const uint32_t bsym = bk == WF_SYM_FUNC ? 0u : (uint32_t)(bv >> 32);
        uint32_t sym_idx = bsym != 0u ? bsym : eng->ident_sym_idx[id];
        if (bk == WF_SYM_FUNC && sym_idx == 0u)
        {
            sym_idx = wf_intern_undef_sym_cold(eng, id);
        }
        wf_em_raw(eng, WF_MOP_LEA_RIP | (3u << 6) | ((uint32_t)sv << 8) | (BUSTER_WF_MOP_FLAG_RELOC << 20), sym_idx);
        if (bk == WF_SYM_FUNC)
        {
            result = wf_val_pack(sv, 0u, wf_ty_fnptr(bty), 0);
        }
        else
        {
            result = wf_val_pack(sv, (bty & BUSTER_WF_TY_ARRAY) != 0u ? 0u : BUSTER_WF_VAL_LVAL, bty, 0);
        }
    }
    else
    {
        result = wf_leaf_slow(eng, p, sv);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_postfix_rare_cold(WfEngine* eng, WfVal vtop, uint32_t p, uint32_t end, uint32_t d_osp, uint32_t vsp)
{
    WfVal result;
    const WfTile* const tile = eng->tile;
    const uint32_t sb = eng->expr_stk_top;
    const uint32_t cb = eng->expr_cast_top;
    const uint32_t osp = d_osp & 0x3fu;
    const uint32_t rb = (d_osp >> 16) & 7u;
    const uint8_t sreg_v = wf_sreg[rb + vsp];
    const uint8_t pk = tile->kind[p];

    if (pk == WF_TOK_ARROW)
    {
        if (p + 1u < end)
        {
            const uint8_t base_reg = wf_val_reg(vtop);
            const WfVal mf = wf_member_lookup(eng, wf_val_arrow_struct_id(eng, vtop), tile->data[p + 1u]);
            eng->expr_io[1] = (uint64_t)(p + 2u);
            if (!wf_val_is_lval(vtop))
            {
                result = mf | (uint64_t)base_reg;
            }
            else
            {
                const uint64_t disp = (uint64_t)(int64_t)wf_val_disp(mf) + (uint64_t)(int64_t)wf_val_disp(vtop);
                if (wf_disp_fits32(disp))
                {
                    const uint32_t fl = wf_val_is_stack(vtop) ? BUSTER_WF_VAL_STACK : 0u;
                    result = (uint64_t)((uint32_t)mf | (uint32_t)base_reg | fl) | ((uint64_t)(uint32_t)disp << 32);
                }
                else
                {
                    wf_emit_wide_addr_cold(eng, sreg_v, base_reg, disp);
                    result = (uint64_t)((uint32_t)mf | (uint32_t)sreg_v);
                }
            }
        }
        else
        {
            eng->expr_io[1] = (uint64_t)(p + 1u);
            result = vtop;
        }
    }
    else
    {
        const uint32_t outer_live = (d_osp & 0x80u) != 0u ? eng->expr_outer_live : 0u;
        eng->expr_stk_top = (uint16_t)(sb + (vsp > osp ? vsp : osp) + 1u);
        eng->expr_cast_top = (uint16_t)(cb + ((d_osp >> 20) & 15u));
        WfVal res;
        uint32_t np;
        if (pk == WF_TOK_LBRACKET)
        {
            const WfExprRes ir = wf_expr_index_cold(eng, vtop, p, end, (rb << 8) | vsp, outer_live);
            res = ir.v;
            np = ir.next_p;
        }
        else
        {
            const WfVal* const vstk = eng->expr_vstk + sb;
            const uint8_t cpd = tile->paren_depth[p];
            const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, end, cpd);
            uint32_t call_live = outer_live;
            for (uint32_t i = 0u; i < vsp; i += 1u)
            {
                if (!wf_val_is_imm(vstk[i]) && !wf_val_is_stack(vstk[i]))
                {
                    const uint8_t vr = wf_val_reg(vstk[i]);
                    if (vr != WF_REG_RBX && vr < WF_REG_R12)
                    {
                        call_live |= UINT32_C(1) << vr;
                    }
                }
            }
            res = wf_emit_call_full_cold(eng, 0u, p, rp, sreg_v, call_live, vtop, true);
            np = rp < end ? rp + 1u : end;
        }
        eng->expr_stk_top = (uint16_t)sb;
        eng->expr_cast_top = (uint16_t)cb;
        eng->expr_io[1] = (uint64_t)np;
        result = res;
    }
    return result;
}

// Unified warm postfix handler: handles [C], [i], [expr] (incl. complex arrays!), and post ++/-- in ~900 B!
BUSTER_WF_WARM_OZ
static WfVal wf_expr_postfix_slow_io_cold(WfEngine* eng)
{
    WfVal result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const WfVal vtop = eng->expr_io[0];
    const uint32_t p = (uint32_t)eng->expr_io[1];
    const uint32_t end = eng->expr_end;
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t vsp = (uint32_t)eng->expr_io[3];
    const uint8_t sreg_v = wf_sreg[((d_osp >> 16) & 7u) + vsp];
    const uint8_t pk = kinds[p];

    if (pk == WF_TOK_LBRACKET && p + 2u < end && !wf_val_is_imm(vtop))
    {
        const uint32_t bty = wf_val_type(vtop);
        const bool ok_ptr = (bty & BUSTER_WF_TY_PTR_MASK) != 0u && !wf_ty_is_ptr_wide(bty) &&
                            ((bty & BUSTER_WF_TY_VOID) == 0u || wf_ty_arr_id(bty) != 0u);
        if (BUSTER_LIKELY(ok_ptr))
        {
            const uint32_t stride = wf_ptr_stride_warm(eng, bty);
            const uint32_t elem_ty = wf_ty_deref_ext(eng, bty);
            const uint32_t base_op = ((bty & BUSTER_WF_TY_ARRAY) != 0u ? WF_MOP_LEA_DISP : WF_MOP_LOAD_DISP) | (3u << 6);
            if (kinds[p + 2u] == WF_TOK_RBRACKET && (kinds[p + 1u] == WF_TOK_INT || kinds[p + 1u] == WF_TOK_CHAR))
            {
                uint8_t br = wf_val_reg(vtop);
                uint32_t fl = BUSTER_WF_VAL_LVAL;
                uint64_t disp = (uint64_t)(int64_t)(int32_t)datas[p + 1u] * (uint64_t)stride;
                if ((vtop & BUSTER_WF_VAL_LVAL) != 0u)
                {
                    if ((bty & BUSTER_WF_TY_ARRAY) != 0u)
                    {
                        fl |= wf_val_is_stack(vtop) ? BUSTER_WF_VAL_STACK : 0u;
                        disp += (uint64_t)(int64_t)wf_val_disp(vtop);
                    }
                    else
                    {
                        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), sreg_v, br, wf_val_disp(vtop));
                        br = sreg_v;
                    }
                }
                // A member offset is below the element's stride, and only a subscript makes a displacement this
                // large, so `disp + stride` fitting keeps the postfix loop's 32-bit `.` add from overflowing.
                if (!wf_disp_fits32(disp) || !wf_disp_fits32(disp + (uint64_t)stride))
                {
                    wf_emit_wide_addr_cold(eng, sreg_v, br, disp);
                    br = sreg_v;
                    fl = BUSTER_WF_VAL_LVAL;
                    disp = 0u;
                }
                eng->expr_io[1] = (uint64_t)(p + 3u);
                result = wf_val_pack(br, fl, elem_ty, (int32_t)disp);
                done = true;
            }
            else
            {
                int32_t spill_slot = 0;
                uint32_t next_p = p + 3u;
                bool idx_done = false;
                bool idx_imm = false;
                uint64_t imm_val = 0u;
                if (kinds[p + 2u] == WF_TOK_RBRACKET && kinds[p + 1u] == WF_TOK_IDENT)
                {
                    const WfBind ib = eng->binds[datas[p + 1u]];
                    const uint32_t ity = wf_val_type(ib);
                    if (wf_bind_is_fast(ib) && (ity & ~7u) == 0u)
                    {
                        if (wf_val_is_imm(ib))
                        {
                            imm_val = wf_imm_to_u64(ib, ity);
                            idx_imm = true;
                            idx_done = true;
                        }
                        else if ((ity & 3u) >= 2u)
                        {
                            wf_load_widen_warm(eng, ib, WF_REG_R11, true);
                            idx_done = true;
                        }
                    }
                }
                if (!idx_done)
                {
                    const uint32_t sb = eng->expr_stk_top;
                    const uint32_t cb = eng->expr_cast_top;
                    const uint32_t osp = d_osp & 0x3fu;
                    uint32_t live = wf_vstk_live_mask_warm(eng, d_osp, vsp);
                    uint8_t br0 = wf_val_reg(vtop);
                    if (!wf_val_is_stack(vtop) && br0 != WF_REG_RBX && br0 < WF_REG_R12)
                    {
                        if ((vtop & BUSTER_WF_VAL_LVAL) == 0u && br0 >= WF_REG_R8 && br0 <= WF_REG_R10)
                        {
                            live |= UINT32_C(1) << br0;
                        }
                        else
                        {
                            eng->fn_next_slot -= 8;
                            spill_slot = eng->fn_next_slot;
                            if ((vtop & BUSTER_WF_VAL_LVAL) != 0u)
                            {
                                wf_em_d(eng, base_op, WF_REG_R11, br0, wf_val_disp(vtop));
                                br0 = WF_REG_R11;
                            }
                            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), br0, WF_REG_RBP, spill_slot);
                        }
                    }
                    eng->expr_stk_top = (uint16_t)(sb + (vsp > osp ? vsp : osp) + 1u);
                    eng->expr_cast_top = (uint16_t)(cb + ((d_osp >> 20) & 15u));
                    uint32_t id_osp = 0x40u;
                    const uint32_t saved_ol = eng->expr_outer_live;
                    if (live != 0u)
                    {
                        eng->expr_outer_live = live;
                        const uint32_t m = ((live >> 8) & 7u) | (((live >> 6) & 3u) << 3) | (((live >> 2) & 1u) << 5) | (((live >> 1) & 1u) << 6);
                        id_osp |= 0x80u | ((m != 0u ? (32u - (uint32_t)__builtin_clz(m)) : 0u) << 16);
                    }
                    const WfExprOut ie = wf_eval_expr(eng, p + 1u, id_osp);
                    eng->expr_outer_live = saved_ol;
                    eng->expr_stk_top = (uint16_t)sb;
                    eng->expr_cast_top = (uint16_t)cb;
                    const uint32_t ity = wf_val_type(ie.v);
                    if (wf_val_is_imm(ie.v) && ((ity & ~7u) == 0u || wf_ty_is_bool(ity)))
                    {
                        imm_val = wf_imm_to_u64(ie.v, ity);
                        idx_imm = true;
                    }
                    else
                    {
                        wf_load_widen_warm(eng, ie.v, WF_REG_R11, true);
                    }
                    next_p = (ie.next_p < end && kinds[ie.next_p] == WF_TOK_RBRACKET) ? (ie.next_p + 1u) : ie.next_p;
                }
                if (idx_imm)
                {
                    uint8_t br = wf_val_reg(vtop);
                    uint32_t fl = BUSTER_WF_VAL_LVAL;
                    uint64_t disp = imm_val * (uint64_t)stride;
                    if (spill_slot != 0)
                    {
                        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), sreg_v, WF_REG_RBP, spill_slot);
                        br = sreg_v;
                    }
                    else if ((vtop & BUSTER_WF_VAL_LVAL) != 0u)
                    {
                        if ((bty & BUSTER_WF_TY_ARRAY) != 0u)
                        {
                            fl |= wf_val_is_stack(vtop) ? BUSTER_WF_VAL_STACK : 0u;
                            disp += (uint64_t)(int64_t)wf_val_disp(vtop);
                        }
                        else
                        {
                            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), sreg_v, br, wf_val_disp(vtop));
                            br = sreg_v;
                        }
                    }
                    if (!wf_disp_fits32(disp) || !wf_disp_fits32(disp + (uint64_t)stride))
                    {
                        wf_emit_wide_addr_cold(eng, sreg_v, br, disp);
                        br = sreg_v;
                        fl = BUSTER_WF_VAL_LVAL;
                        disp = 0u;
                    }
                    eng->expr_io[1] = (uint64_t)next_p;
                    result = wf_val_pack(br, fl, elem_ty, (int32_t)disp);
                    done = true;
                }
                else
                {
                    uint8_t br = wf_val_reg(vtop);
                    if (spill_slot != 0)
                    {
                        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), sreg_v, WF_REG_RBP, spill_slot);
                        br = sreg_v;
                    }
                    else if ((vtop & BUSTER_WF_VAL_LVAL) != 0u)
                    {
                        wf_em_d(eng, base_op, sreg_v, br, wf_val_disp(vtop));
                        br = sreg_v;
                    }
                    if ((stride - 1u) < 8u && (stride & (stride - 1u)) == 0u)
                    {
                        wf_em_raw(eng, WF_MOP_LEA_SIB | ((uint32_t)__builtin_ctz(stride) << 6) | ((uint32_t)sreg_v << 8) | ((uint32_t)br << 12) | ((uint32_t)WF_REG_R11 << 16), 0u);
                    }
                    else
                    {
                        if (stride > 1u && (stride & (stride - 1u)) == 0u)
                        {
                            wf_em_d(eng, WF_MOP_SHL_RI | (3u << 6), WF_REG_R11, 0u, (int32_t)__builtin_ctz(stride));
                        }
                        else
                        {
                            wf_em_d(eng, WF_MOP_IMUL_RI | (3u << 6), WF_REG_R11, WF_REG_R11, (int32_t)stride);
                        }
                        if (br != sreg_v)
                        {
                            wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), sreg_v, br);
                        }
                        wf_em_rr(eng, WF_MOP_ADD_RR | (3u << 6), sreg_v, WF_REG_R11);
                    }
                    eng->expr_io[1] = (uint64_t)next_p;
                    result = wf_val_pack(sreg_v, BUSTER_WF_VAL_LVAL, elem_ty, 0);
                    done = true;
                }
            }
        }
    }
    if (!done)
    {
        if (pk == WF_TOK_INC || pk == WF_TOK_DEC)
        {
            eng->expr_io[1] = (uint64_t)(p + 1u);
            const WfVal r = wf_emit_incdec_warm(eng, vtop, 2u | (uint32_t)(pk == WF_TOK_INC), sreg_v);
            result = r != UINT64_MAX ? r : wf_emit_post_incdec_cold(eng, vtop, pk == WF_TOK_INC, sreg_v);
        }
        else
        {
            result = wf_expr_postfix_rare_cold(eng, vtop, p, end, d_osp, vsp);
        }
    }
    return result;
}

static const uint8_t wf_cassign_mop_lut[2][10] = {
    { WF_MOP_ADD_RI, WF_MOP_SUB_RI, 0, 0, 0, WF_MOP_AND_RI, WF_MOP_OR_RI, WF_MOP_XOR_RI, 0, 0 },
    { WF_MOP_ADD_RR, WF_MOP_SUB_RR, 0, 0, 0, WF_MOP_AND_RR, WF_MOP_OR_RR, WF_MOP_XOR_RR, 0, 0 },
};

BUSTER_WF_WARM_OZ
static WfVal wf_expr_binop_io_cold(WfEngine* eng)
{
    WfVal result;
    bool done = false;
    const WfVal lv = eng->expr_io[0];
    const uint32_t info = (uint32_t)eng->expr_io[1];
    const WfVal rv = eng->expr_io[2];
    eng->expr_io[3] = 0u;
    const uint8_t tok = (uint8_t)(info & 0xffu);
    const uint8_t dst = (uint8_t)(info >> 8);
    const uint32_t lv_ty = wf_val_type(lv);
    const uint32_t rv_ty = wf_val_type(rv);
    const bool l_plain_int = (lv_ty & ~7u) == 0u;
    const bool r_plain_int = (rv_ty & ~7u) == 0u;
    const bool l_any_ptr = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u && (lv_ty & BUSTER_WF_TY_ARRAY) == 0u;
    const bool r_any_ptr = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u && (rv_ty & BUSTER_WF_TY_ARRAY) == 0u;
    const bool lv_not_r11 = wf_val_is_imm(lv) || wf_val_is_stack(lv) || wf_val_reg(lv) != WF_REG_R11;

    // 1. Plain integer (i8..u64) IMM op IMM constant fold (ALU + SHIFT + DIV/MOD + CMP, #5309)
    if (wf_val_is_imm(lv) && wf_val_is_imm(rv) && l_plain_int && r_plain_int)
    {
        if (wf_fold_int_binop_impl(eng, tok, lv, rv, lv_ty, rv_ty, dst, &result))
        {
            done = true;
        }
    }
    if (!done)
    {
        // 2. Plain `=` (widen i32->i64, narrow i8/i16, or any non-array pointer including fnptr)
        if (tok == WF_TOK_ASSIGN)
        {
            if ((l_plain_int || l_any_ptr) && (r_plain_int || r_any_ptr))
            {
                const uint32_t lsz = l_any_ptr ? 3u : (lv_ty & 3u);
                const bool l_lval = wf_val_is_lval(lv);
                const uint8_t sreg_v = !l_lval ? wf_val_reg(lv)
                                               : ((!wf_val_is_stack(lv) && wf_val_reg(lv) == dst)
                                                      ? (dst == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11)
                                                      : dst);
                wf_load_widen_warm(eng, rv, sreg_v, lsz == 3u);
                if (lsz < 2u)
                {
                    wf_emit_narrow_warm(eng, lv_ty, sreg_v);
                }
                if (l_lval)
                {
                    wf_em_store(eng, lsz, sreg_v, wf_val_reg(lv), wf_val_disp(lv));
                }
                result = wf_val_pack(sreg_v, 0u, lv_ty, 0);
            }
            else
            {
                result = wf_emit_assign_op(eng, WF_TOK_ASSIGN, lv, rv, dst);
            }
        }
        else
        {
            // 3. Plain compound assignment (+=, -=, |=, &=, ^=) on plain scalar int (i8..u64)
            if ((uint32_t)(tok - WF_TOK_ADD_ASSIGN) < 10u && wf_cassign_mop_lut[0][tok - WF_TOK_ADD_ASSIGN] != 0u &&
                l_plain_int && r_plain_int && (!wf_val_is_lval(lv) || (wf_val_reg(lv) != WF_REG_R11 && wf_val_reg(lv) != dst)))
            {
                const uint32_t ci = (uint32_t)(tok - WF_TOK_ADD_ASSIGN);
                const uint32_t lsz = lv_ty & 3u;
                const uint32_t op_sz = (lsz < 2u ? 2u : lsz) << 6;
                const bool is_lval = wf_val_is_lval(lv);
                const uint8_t cur = is_lval ? dst : wf_val_reg(lv);
                if (wf_val_is_imm(rv) && (lsz < 3u || wf_val_disp(rv) >= 0))
                {
                    if (is_lval)
                    {
                        wf_emit_load_warm(eng, lv, cur);
                    }
                    wf_em_d(eng, wf_cassign_mop_lut[0][ci] | op_sz, cur, 0u, wf_val_disp(rv));
                }
                else
                {
                    wf_load_widen_warm(eng, rv, WF_REG_R11, lsz == 3u);
                    if (is_lval)
                    {
                        wf_emit_load_warm(eng, lv, cur);
                    }
                    wf_em_rr(eng, wf_cassign_mop_lut[1][ci] | op_sz, cur, WF_REG_R11);
                }
                if (lsz < 2u)
                {
                    wf_emit_narrow_warm(eng, lv_ty, cur);
                }
                if (is_lval)
                {
                    wf_em_store(eng, lsz, cur, wf_val_reg(lv), wf_val_disp(lv));
                }
                result = wf_val_pack(cur, 0u, lv_ty, 0);
            }
            else
            {
                // 4. Unified pointer cmp / plain integer ALU/CMP
                if (lv_not_r11 && (l_plain_int || l_any_ptr) && (r_plain_int || r_any_ptr) &&
                    ((tok >= WF_TOK_EQ && tok <= WF_TOK_GE) ||
                     (l_plain_int && r_plain_int && tok >= WF_TOK_BITOR && tok <= WF_TOK_STAR && tok != WF_TOK_SHL && tok != WF_TOK_SHR)))
                {
                    const uint32_t l_eff = l_any_ptr ? 7u : ((lv_ty & 3u) < 2u ? 2u : (lv_ty & 7u));
                    const uint32_t r_eff = r_any_ptr ? 7u : ((rv_ty & 3u) < 2u ? 2u : (rv_ty & 7u));
                    const uint32_t c_sz = ((l_eff | r_eff) & 1u) != 0u ? 3u : 2u;
                    const bool c_uns = ((c_sz == 3u) ? (((l_eff & 1u) != 0u && (l_eff & 4u) != 0u) || ((r_eff & 1u) != 0u && (r_eff & 4u) != 0u))
                                                     : (((l_eff | r_eff) & 4u) != 0u));
                    wf_load_widen_warm(eng, rv, WF_REG_R11, c_sz == 3u);
                    wf_load_widen_warm(eng, lv, dst, c_sz == 3u);
                    const uint32_t op_idx = (uint32_t)(tok - WF_TOK_BITOR);
                    wf_em_rr(eng, (wf_binop_op64[op_idx] & 0x3fu) | (c_sz << 6), dst, WF_REG_R11);
                    if ((wf_binop_op64[op_idx] & BUSTER_WF_BCMP) != 0u)
                    {
                        const uint32_t cc = wf_cc_lut[c_uns ? 1u : 0u][op_idx - 3u];
                        wf_em_raw(eng, WF_MOP_SETCC | (2u << 6) | ((uint32_t)dst << 8) | (cc << 16), 0u);
                        eng->expr_io[3] = cc;
                        result = wf_val_pack(dst, 0u, 2u, 0);
                    }
                    else
                    {
                        result = wf_val_pack(dst, 0u, wf_ty_scalar(c_sz, c_uns), 0);
                    }
                }
                else
                {
                    result = wf_emit_binop_slow(eng, tok, lv, rv, dst);
                }
            }
        }
    }
    return result;
}

BUSTER_WF_WARM_OZ
static WfVal wf_expr_unary_io_cold(WfEngine* eng)
{
    WfVal result;
    bool done = false;
    const WfVal vtop = eng->expr_io[0];
    const uint64_t info = eng->expr_io[1];
    eng->expr_io[3] = 0u;
    const uint8_t uop = (uint8_t)(info & 0xffu);
    const uint8_t dst = (uint8_t)((info >> 8) & 15u);
    const uint32_t rty = wf_val_type(vtop);
    const bool r_int = (rty & ~7u) == 0u;
    const bool r_ptr = (rty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_ARRAY) == 0u;

    if (uop == 0xfeu)
    {
        const uint32_t cty = (uint32_t)(info >> 16);
        if (cty == BUSTER_WF_TY_VOID)
        {
            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, BUSTER_WF_TY_VOID, 0);
        }
        else
        {
            const bool c_int = (cty & ~7u) == 0u;
            const bool c_ptr = (cty & BUSTER_WF_TY_PTR_MASK) != 0u && (cty & BUSTER_WF_TY_ARRAY) == 0u;
            if ((c_ptr && r_ptr) || (c_int && r_int && (cty & 3u) == (rty & 3u) && (cty & 3u) >= 2u))
            {
                result = wf_val_pack(wf_val_reg(vtop), (uint32_t)vtop & 0xf0u, cty, wf_val_disp(vtop));
            }
            else
            {
                if ((c_int || c_ptr) && (r_int || r_ptr))
                {
                    const uint32_t dsz = c_ptr ? 3u : (cty & 3u);
                    if (r_int && wf_val_is_imm(vtop))
                    {
                        int32_t v = wf_val_disp(vtop);
                        if (dsz < 3u || v >= 0 || (rty & BUSTER_WF_TY_UNSIGNED) == 0u)
                        {
                            if (dsz == 0u)
                            {
                                v = (cty & BUSTER_WF_TY_UNSIGNED) != 0u ? (int32_t)(uint8_t)v : (int32_t)(int8_t)v;
                            }
                            else if (dsz == 1u)
                            {
                                v = (cty & BUSTER_WF_TY_UNSIGNED) != 0u ? (int32_t)(uint16_t)v : (int32_t)(int16_t)v;
                            }
                            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, cty, v);
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        wf_load_widen_warm(eng, vtop, dst, dsz == 3u);
                        if (dsz < 2u)
                        {
                            wf_emit_narrow_warm(eng, cty, dst);
                        }
                        result = wf_val_pack(dst, 0u, cty, 0);
                    }
                }
                else
                {
                    result = wf_emit_cast_cold(eng, vtop, cty, dst);
                }
            }
        }
    }
    else
    {
        if (uop == WF_TOK_STAR && r_ptr && (rty & BUSTER_WF_TY_VOID) == 0u && wf_ty_arr_id(rty) == 0u)
        {
            uint8_t pr = wf_val_reg(vtop);
            if ((vtop & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u)
            {
                wf_emit_load_warm(eng, vtop, dst);
                pr = dst;
            }
            result = wf_val_pack(pr, BUSTER_WF_VAL_LVAL, wf_ty_deref(rty), 0);
        }
        else
        {
            if (uop == WF_TOK_LNOT && (r_int || r_ptr))
            {
                if (wf_val_is_imm(vtop))
                {
                    result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, wf_val_disp(vtop) == 0 ? 1 : 0);
                }
                else
                {
                    uint8_t tr = wf_val_reg(vtop);
                    if (wf_val_is_lval(vtop))
                    {
                        wf_emit_load_warm(eng, vtop, dst);
                        tr = dst;
                    }
                    wf_em_rr(eng, WF_MOP_TEST_RR | (((r_ptr || (rty & 3u) == 3u) ? 3u : 2u) << 6), tr, tr);
                    wf_em_raw(eng, WF_MOP_SETCC | (2u << 6) | ((uint32_t)dst << 8) | ((uint32_t)WF_CC_E << 16), 0u);
                    eng->expr_io[3] = WF_CC_E;
                    result = wf_val_pack(dst, 0u, 2u, 0);
                }
            }
            else
            {
                if ((uop == WF_TOK_MINUS || uop == WF_TOK_BITNOT) && r_int)
                {
                    if (wf_val_is_imm(vtop))
                    {
                        if ((rty & 3u) <= 2u)
                        {
                            const uint32_t iv = (uint32_t)wf_val_disp(vtop);
                            result = wf_val_pack(0u, BUSTER_WF_VAL_IMM, (rty & 3u) < 2u ? 2u : rty, (int32_t)(uop == WF_TOK_MINUS ? (0u - iv) : ~iv));
                        }
                        else
                        {
                            const uint64_t v64 = (uint64_t)(int64_t)wf_val_disp(vtop);
                            const uint64_t r64 = uop == WF_TOK_MINUS ? (0u - v64) : ~v64;
                            result = wf_pack_or_emit_i64(eng, rty, r64, dst);
                        }
                    }
                    else
                    {
                        const uint32_t rsz = (rty & 3u) < 2u ? 2u : (rty & 3u);
                        wf_emit_load_warm(eng, vtop, dst);
                        wf_em_rr(eng, (uop == WF_TOK_MINUS ? WF_MOP_NEG_R : WF_MOP_NOT_R) | (rsz << 6), dst, 0u);
                        result = wf_val_pack(dst, 0u, (rty & 3u) < 2u ? 2u : rty, 0);
                    }
                }
                else
                {
                    if (uop == WF_TOK_INC || uop == WF_TOK_DEC)
                    {
                        const WfVal r = wf_emit_incdec_warm(eng, vtop, (uint32_t)(uop == WF_TOK_INC), dst);
                        if (r != UINT64_MAX)
                        {
                            result = r;
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        result = wf_emit_unary_op(eng, uop, vtop, dst);
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_spill_vtop_io_cold(WfEngine* eng)
{
    return wf_spill_vtop_cold(eng, eng->expr_io[0], (uint32_t)eng->expr_io[1]);
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_expr_sc_test_rare_cold(WfEngine* eng, WfVal vtop, uint8_t treg);

// Shared warm short-circuit test+branch emitter (used by BOTH sc_push and sc_reduce -> eliminates duplicate branch code!)
BUSTER_WF_WARM_OZ
static void wf_emit_sc_branch_warm(WfEngine* eng, WfVal vtop, uint32_t vtop_cc, uint8_t treg, bool jump_true, uint32_t lbl)
{
    if (vtop_cc != 0u && eng->mop_count > 0u)
    {
        const uint32_t jcc = jump_true ? vtop_cc : (vtop_cc ^ 1u);
        eng->mops[eng->mop_count - 1u] = wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, jcc, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl);
    }
    else
    {
        const uint32_t vty = wf_val_type(vtop);
        if (BUSTER_UNLIKELY(wf_ty_is_float(vty) || wf_ty_is_ldouble(vty) || wf_ty_is_i128(vty)))
        {
            wf_expr_sc_test_rare_cold(eng, vtop, treg);
        }
        else
        {
            uint8_t tr = treg;
            if ((vtop & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
            {
                tr = wf_val_reg(vtop);
            }
            else
            {
                wf_emit_load_warm(eng, vtop, treg);
            }
            const uint32_t rsz = wf_ty_size_log2(vty) < 2u ? 2u : wf_ty_size_log2(vty);
            wf_em_rr(eng, WF_MOP_TEST_RR | (rsz << 6), tr, tr);
        }
        wf_em_raw(eng, WF_MOP_JCC_REL32 | (2u << 6) | ((uint32_t)(jump_true ? WF_CC_NE : WF_CC_E) << 16) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), lbl);
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static WfVal wf_expr_tern_reduce_cold(WfEngine* eng, uint64_t saved, WfVal vtop)
{
    WfVal result;
    const uint32_t tty = (uint32_t)((saved >> 8) & BUSTER_WF_TY_MASK);
    const uint32_t fty = wf_val_type(vtop);
    if (BUSTER_UNLIKELY(wf_ty_tern_in_memory(tty) || wf_ty_tern_in_memory(fty)))
    {
        result = wf_tern_reduce_mem_cold(eng, saved, vtop);
    }
    else
    {
        if (BUSTER_LIKELY(((tty | fty) & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_FLOAT)) == 0u &&
                             (tty == fty || ((tty & BUSTER_WF_TY_PTR_MASK) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) != 0u))))
        {
            const uint8_t treg = (uint8_t)(saved & 15u);
            wf_emit_load_warm(eng, vtop, treg);
            wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), (uint32_t)(saved >> 32));
            const uint32_t rty = ((tty & BUSTER_WF_TY_PTR_MASK) != 0u && (tty & BUSTER_WF_TY_VOID) != 0u) ? fty : tty;
            result = wf_val_pack(treg, 0u, rty, 0);
        }
        else
        {
            result = wf_lower_cond_join_cold(eng, saved, vtop);
        }
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_expr_tern_push_cold(WfEngine* eng)
{
    const WfTile* const tile = eng->tile;
    const uint32_t stk_base = eng->expr_stk_top;
    WfVal* const vstk = eng->expr_vstk + stk_base;
    uint32_t* const ostk = eng->expr_ostk + stk_base;
    uint64_t* const sc_meta = eng->expr_sc_meta + stk_base;
    const uint32_t p = (uint32_t)eng->expr_io[0];
    uint32_t vsp = (uint32_t)eng->expr_io[1];
    uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t otop = (uint32_t)eng->expr_io[3];
    const uint32_t end = eng->expr_end;
    const WfVal vtop = eng->expr_io[4];
    const uint32_t push_op = (uint32_t)eng->expr_io[5];
    const uint8_t* const sreg = wf_sreg + ((d_osp >> 16) & 7u);
    const uint8_t dst_reg = (uint8_t)((d_osp >> 8) & 15u);
    const uint32_t sc_kind = push_op & 7u;
    if (sc_kind == 3u)
    {
        if (p < end && tile->kind[p] == WF_TOK_COLON)
        {
            const uint8_t rreg = (otop == 0u && (d_osp & 0xff000000u) == 0u) ? dst_reg : sreg[vsp];
            sc_meta[vsp] = wf_lower_cond_gnu_cold(eng, vtop, rreg);
            vstk[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
            if (otop != 0u)
            {
                ostk[d_osp & 0x3fu] = otop;
                d_osp += 1u;
            }
            eng->expr_io[0] = p + 1u;
            eng->expr_io[1] = vsp;
            eng->expr_io[2] = d_osp;
            eng->expr_io[3] = (d_osp & 0xff000000u) | (3u << 16) | 0x84u;
        }
        else
        {
            const uint32_t lbl_sc = eng->label_count++;
            const uint32_t lbl_end = eng->label_count++;
            wf_emit_sc_branch_warm(eng, vtop, (d_osp >> 12) & 15u, sreg[vsp], false, lbl_sc);
            sc_meta[vsp] = ((uint64_t)lbl_end << 32) | (uint64_t)lbl_sc;
            vstk[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
            if (otop != 0u)
            {
                ostk[d_osp & 0x3fu] = otop;
                d_osp += 1u;
            }
            d_osp += 0x01000000u;
            eng->expr_io[1] = vsp;
            eng->expr_io[2] = d_osp;
            eng->expr_io[3] = push_op & ~UINT32_C(0x8000);
        }
    }
    else
    {
        if (sc_kind == 4u)
        {
            if (d_osp >= 0x01000000u)
            {
                d_osp -= 0x01000000u;
            }
            if ((otop & 0x87u) == 0x83u && vsp > 0u)
            {
                const uint64_t qv = sc_meta[vsp - 1u];
                const uint32_t lbl_false = (uint32_t)qv;
                const uint32_t lbl_end = (uint32_t)(qv >> 32);
                const uint8_t treg = ((d_osp & 0x3fu) == 0u && (d_osp & 0xff000000u) == 0u) ? dst_reg : sreg[vsp - 1u];
                const uint32_t tty_val = wf_val_type(vtop);
                if (wf_ty_tern_in_memory(tty_val))
                {
                    wf_emit_tern_addr(eng, vtop, treg);
                }
                else
                {
                    wf_emit_load_warm(eng, vtop, treg);
                }
                wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), lbl_end);
                wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl_false);
                const uint64_t t_nonneg_imm = (wf_val_is_imm(vtop) && wf_val_disp(vtop) >= 0) ? 0x10u : 0u;
                sc_meta[vsp - 1u] = ((uint64_t)lbl_end << 32) | ((uint64_t)(tty_val & BUSTER_WF_TY_MASK) << 8) | t_nonneg_imm | (uint64_t)treg;
                vstk[vsp - 1u] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
                eng->expr_io[3] = (d_osp & 0xff000000u) | (3u << 16) | 0x84u;
            }
            eng->expr_io[2] = d_osp;
        }
    }
}

BUSTER_WF_WARM_OZ
static WfVal wf_expr_sc_reduce_io_cold(WfEngine* eng)
{
    WfVal result;
    bool done = false;
    const uint32_t op_packed = (uint32_t)eng->expr_io[0];
    const WfVal vtop = eng->expr_io[1];
    uint32_t vsp = (uint32_t)eng->expr_io[2];
    const uint32_t info3 = (uint32_t)eng->expr_io[3];
    const uint8_t target_reg = (uint8_t)(info3 & 15u);
    const uint32_t vtop_cc = (info3 >> 8) & 15u;
    const bool is_cond = (info3 & 0x1000u) != 0u;
    eng->expr_io[3] = 0u;
    const uint32_t sc = op_packed & 7u;
    uint64_t* const sc_meta = eng->expr_sc_meta + eng->expr_stk_top;
    const uint64_t saved = vsp > 0u ? sc_meta[--vsp] : 0u;
    WfVal res = vtop;
    if (sc == 1u || sc == 2u)
    {
        const uint32_t lbl_sc = (uint32_t)saved;
        if (is_cond && (sc == 2u || ((eng->flush_gen & 0xffffu) == (uint32_t)(saved >> 48) &&
                                     ((uint32_t)(saved >> 32) & 0xffffu) < eng->mop_count)))
        {
            const uint32_t flbl = eng->expr_cond_false_lbl;
            if (sc == 1u)
            {
                const uint32_t mc = eng->mop_count;
                for (uint32_t k = (uint32_t)(saved >> 32) & 0xffffu; k < mc; k += 1u)
                {
                    if ((eng->mops[k] & 0x3fu) == WF_MOP_JCC_REL32 && (uint32_t)(eng->mops[k] >> 32) == lbl_sc)
                    {
                        eng->mops[k] = (eng->mops[k] & UINT64_C(0xffffffff)) | ((uint64_t)flbl << 32);
                    }
                }
            }
            if (vtop_cc == 0u && wf_val_is_imm(vtop))
            {
                if (wf_val_disp(vtop) == 0)
                {
                    wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), flbl);
                }
            }
            else
            {
                wf_emit_sc_branch_warm(eng, vtop, vtop_cc, target_reg, false, flbl);
            }
            if (sc == 2u)
            {
                wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl_sc);
            }
            eng->expr_io[2] = (uint64_t)vsp;
            eng->expr_io[3] = 1u;
            result = wf_val_pack(target_reg, 0u, 2u, 0);
            done = true;
        }
        else
        {
            const uint32_t lbl_done = eng->label_count++;
            const uint32_t vty = wf_val_type(vtop);
            wf_emit_load_warm(eng, vtop, target_reg);
            if (wf_ty_is_float(vty))
            {
                wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), target_reg, target_reg, false);
            }
            else
            {
                const uint32_t rsz = wf_ty_size_log2(vty) < 2u ? 2u : wf_ty_size_log2(vty);
                wf_em_rr(eng, WF_MOP_TEST_RR | (rsz << 6), target_reg, target_reg);
                wf_em_raw(eng, WF_MOP_SETCC | (2u << 6) | ((uint32_t)target_reg << 8) | ((uint32_t)WF_CC_NE << 16), 0u);
            }
            wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), lbl_done);
            wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl_sc);
            wf_em_d(eng, WF_MOP_MOV_RI32 | (2u << 6), target_reg, 0u, sc == 2u ? 1 : 0);
            wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl_done);
            res = wf_val_pack(target_reg, 0u, wf_ty_scalar(2u, false), 0);
        }
    }
    else if (sc == 4u)
    {
        res = wf_expr_tern_reduce_cold(eng, saved, vtop);
    }
    if (!done)
    {
        eng->expr_io[2] = (uint64_t)vsp;
        result = res;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_expr_sc_test_rare_cold(WfEngine* eng, WfVal vtop, uint8_t treg)
{
    const uint32_t vty = wf_val_type(vtop);
    if (wf_ty_is_i128(vty))
    {
        (void)wf_emit_i128_cast_cold(eng, vtop, wf_ty_bool(), treg);
    }
    else if (wf_ty_is_ldouble(vty))
    {
        const WfVal d = wf_emit_ldouble_cast_cold(eng, vtop, wf_ty_float(true), treg);
        wf_emit_fp_to_bool_cold(eng, true, treg, wf_val_reg(d), false);
    }
    else
    {
        wf_emit_load_lval(eng, vtop, treg);
        wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), treg, treg, false);
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, treg, treg, 0u, 0u, 0));
}

BUSTER_WF_WARM_OZ
static void wf_expr_sc_push_io_cold(WfEngine* eng)
{
    const uint32_t push_op = (uint32_t)eng->expr_io[5];
    const uint32_t sc_kind = push_op & 7u;
    if (BUSTER_UNLIKELY(sc_kind > 2u))
    {
        wf_expr_tern_push_cold(eng);
    }
    else
    {
        const uint32_t stk_base = eng->expr_stk_top;
        WfVal* const vstk = eng->expr_vstk + stk_base;
        uint32_t* const ostk = eng->expr_ostk + stk_base;
        uint64_t* const sc_meta = eng->expr_sc_meta + stk_base;
        uint32_t vsp = (uint32_t)eng->expr_io[1];
        uint32_t d_osp = (uint32_t)eng->expr_io[2];
        const uint32_t otop = (uint32_t)eng->expr_io[3];
        const WfVal vtop = eng->expr_io[4];
        const uint8_t treg = wf_sreg[((d_osp >> 16) & 7u) + vsp];
        const bool chain = vsp > 0u && otop == (push_op & ~UINT32_C(0x8000));
        const uint32_t lbl_sc = chain ? (uint32_t)sc_meta[vsp - 1u] : eng->label_count++;
        wf_emit_sc_branch_warm(eng, vtop, (d_osp >> 12) & 15u, treg, sc_kind == 2u, lbl_sc);
        if (!chain)
        {
            const uint32_t jcc_idx = eng->mop_count - 1u;
            sc_meta[vsp] = ((uint64_t)(eng->flush_gen & 0xffffu) << 48) | ((uint64_t)(jcc_idx & 0xffffu) << 32) | (uint64_t)lbl_sc;
            vstk[vsp++] = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, 0);
            if (otop != 0u)
            {
                ostk[d_osp & 0x3fu] = otop;
                d_osp += 1u;
            }
            eng->expr_io[1] = vsp;
            eng->expr_io[2] = d_osp;
            eng->expr_io[3] = push_op & ~UINT32_C(0x8000);
        }
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_expr_lparen_rare_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t d_osp, uint32_t vsp)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t sb = eng->expr_stk_top;
    const uint32_t cb = eng->expr_cast_top;
    const uint32_t osp = d_osp & 0x3fu;
    const uint8_t sreg_v = wf_sreg[((d_osp >> 16) & 7u) + vsp];
    const uint32_t outer_live = (d_osp & 0x80u) != 0u ? eng->expr_outer_live : 0u;

    eng->expr_stk_top = (uint16_t)(sb + (vsp > osp ? vsp : osp) + 1u);
    eng->expr_cast_top = (uint16_t)(cb + ((d_osp >> 20) & 15u));
    uint32_t rc = 0u;
    if (kinds[p + 1u] == WF_TOK_LBRACE)
    {
        uint32_t tp = p;
        const WfVal v = wf_expr_stmt_expr_wrap_cold(eng, tp, end, sreg_v, outer_live, sb, vsp, &tp);
        eng->expr_io[0] = (uint64_t)tp;
        eng->expr_io[1] = v;
        rc = 2u;
    }
    else
    {
        uint32_t cty = 0u;
        const uint32_t cnext = wf_parse_type_name_cold(eng, p + 1u, end, &cty);
        if (cnext != 0u)
        {
            if (cnext < end && kinds[cnext] == WF_TOK_LBRACE)
            {
                const WfVal* const vstk = eng->expr_vstk + sb;
                uint32_t save_mask = outer_live;
                for (uint32_t i = 0u; i < vsp; i += 1u)
                {
                    if (!wf_val_is_imm(vstk[i]) && !wf_val_is_stack(vstk[i]))
                    {
                        const uint8_t vr = wf_val_reg(vstk[i]);
                        if (vr != WF_REG_RBX && vr < WF_REG_R12)
                        {
                            save_mask |= UINT32_C(1) << vr;
                        }
                    }
                }
                if (save_mask != 0u)
                {
                    wf_call_save_regs_cold(eng, save_mask);
                }
                uint32_t tp = p;
                const WfVal v = wf_expr_compound_lit_cold(eng, cty, cnext, end, &tp);
                if (save_mask != 0u)
                {
                    wf_call_restore_regs_cold(eng, save_mask);
                }
                eng->expr_io[0] = (uint64_t)tp;
                eng->expr_io[1] = v;
                rc = 2u;
            }
            else
            {
                eng->expr_io[0] = (uint64_t)cnext;
                eng->expr_io[1] = (uint64_t)cty;
                rc = 1u;
            }
        }
    }
    eng->expr_stk_top = (uint16_t)sb;
    eng->expr_cast_top = (uint16_t)cb;
    return rc;
}

// 1-arg warm helper for `(` followed by type starter (uses zero-canary wf_parse_fast_type_warm; pushes cast directly!).
BUSTER_WF_WARM_OZ
static uint32_t wf_expr_lparen_type_io_cold(WfEngine* eng)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t p = (uint32_t)eng->expr_io[0];
    const uint32_t end = eng->expr_end;
    const uint32_t d_osp = (uint32_t)eng->expr_io[2];
    const uint32_t vsp = (uint32_t)eng->expr_io[3];

    uint32_t rc = 0u;
    const uint64_t tr = wf_parse_fast_type_warm(eng, p + 1u, end);
    if (tr != UINT64_MAX)
    {
        uint32_t cp = (uint32_t)(tr >> 32);
        uint32_t fty = (uint32_t)tr & BUSTER_WF_TY_MASK;
        while (cp < end && (kinds[cp] == WF_TOK_STAR || kinds[cp] == WF_TOK_KW_CONST || kinds[cp] == WF_TOK_KW_RESTRICT || kinds[cp] == WF_TOK_KW_VOLATILE))
        {
            if (kinds[cp] == WF_TOK_STAR)
            {
                fty = wf_ty_ptr_warm(fty);
            }
            cp += 1u;
        }
        if (cp < end && kinds[cp] == WF_TOK_RPAREN && !(cp + 1u < end && kinds[cp + 1u] == WF_TOK_LBRACE))
        {
            eng->expr_io[0] = (uint64_t)(cp + 1u);
            eng->expr_io[1] = (uint64_t)fty;
            rc = 1u;
        }
    }
    if (rc == 0u)
    {
        rc = wf_expr_lparen_rare_cold(eng, p, end, d_osp, vsp);
    }
    if (rc == 1u)
    {
        const uint32_t cidx = (d_osp >> 20) & 15u;
        if (BUSTER_LIKELY(cidx < 15u && eng->expr_cast_top + cidx < BUSTER_WF_CAST_STACK_CAP))
        {
            eng->expr_cast_tys[eng->expr_cast_top + cidx] = (uint32_t)eng->expr_io[1];
            uint32_t nd = d_osp + 0x100000u;
            const uint32_t cur_otop = (uint32_t)eng->expr_io[4];
            if (cur_otop != 0u)
            {
                eng->expr_ostk[eng->expr_stk_top + (nd & 0x3fu)] = cur_otop;
                nd += 1u;
            }
            eng->expr_io[2] = (uint64_t)nd;
            eng->expr_io[4] = (uint64_t)((nd & 0xff000000u) | 0xe0100u | 0xfeu);
        }
    }
    return rc;
}

// Op-cache-locked, sentinel-terminated, zero-end-param single-pass Pratt expression evaluator (#5098).
// d_osp packs: osp[5:0] | comma_ok[6] | has_ol[7] | dst_reg[11:8] | vtop_cc[15:12] | reg_base[19:16] | cast_sp[23:20] | rel_p[31:24].
// tile->kind[expr_end] is guaranteed WF_TOK_RBRACE or WF_TOK_EOF -> ZERO `end` param, ZERO bounds branches!
BUSTER_WF_HOT_BE_PM
static WfExprOut wf_eval_expr(WfEngine* eng, uint32_t p, uint32_t d_osp)
{
    const uint8_t* const restrict kinds = eng->tok_kind;
    WfExprOut result;

    if (BUSTER_UNLIKELY(eng->expr_stk_top >= (BUSTER_WF_EXPR_STACK_CAP - 32u)))
    {
        wf_fail_cold(eng, "expression stack capacity exceeded");
        result = (WfExprOut){ .v = wf_val_pack((uint8_t)((d_osp >> 8) & 15u), 0u, wf_ty_scalar(2u, false), 0), .next_p = p, .cc = 0u };
    }
    else
    {
        uint32_t vsp = 0u;
        uint32_t otop = 0u;
        const uint32_t sb = eng->expr_stk_top;
        uint32_t mc = eng->mop_count;
        WfVal vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);

        for (;;)
        {
            if (BUSTER_UNLIKELY(mc >= (BUSTER_WF_MOP_RING_CAP - 128u)))
            {
                eng->mop_count = mc;
                wf_flush_mops_cold(eng);
                mc = eng->mop_count;
            }

            // 1. Atom (sentinel-terminated: WF_TOK_RBRACE / WF_TOK_EOF exits cleanly!)
            for (;;)
            {
                const uint8_t k = kinds[p];
                if (BUSTER_LIKELY(k == WF_TOK_IDENT))
                {
                    const uint32_t id = eng->tok_data[p];
                    const uint8_t k1 = kinds[p + 1u];
                    d_osp &= ~UINT32_C(0xf000);
                    if (BUSTER_UNLIKELY(k1 == WF_TOK_LPAREN))
                    {
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)vsp;
                        eng->mop_count = mc;
                        vtop = wf_eval_direct_call_hot(eng, id);
                        p = (uint32_t)eng->expr_io[0];
                        mc = eng->mop_count;
                        break;
                    }
                    const WfBind bv = eng->binds[id];
                    if (BUSTER_LIKELY(wf_bind_is_fast(bv)))
                    {
                        vtop = bv;
                    }
                    else
                    {
                        eng->mop_count = mc;
                        vtop = wf_leaf_warm(eng, p, wf_sreg[((d_osp >> 16) & 7u) + vsp]);
                        mc = eng->mop_count;
                    }
                    p += 1u;
                    if (BUSTER_LIKELY((wf_role_lut[k1] & BUSTER_WF_ROLE_POSTFIX) == 0u))
                    {
                        goto wf_infix;
                    }
                    break;
                }
                if (BUSTER_LIKELY(k == WF_TOK_INT))
                {
                    vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)eng->tok_data[p++]);
                    d_osp &= ~UINT32_C(0xf000);
                    goto wf_infix;
                }
                if ((wf_role_lut[k] & BUSTER_WF_ROLE_UNARY) != 0u)
                {
                    if (otop != 0u)
                    {
                        eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                        d_osp += 1u;
                    }
                    otop = (d_osp & 0xff000000u) | 0xe0100u | (uint32_t)k;
                    p += 1u;
                    continue;
                }
                if (k == WF_TOK_LPAREN)
                {
                    const uint8_t k1 = kinds[p + 1u];
                    const bool is_lp_ty = (wf_role_lut[k1] & BUSTER_WF_ROLE_TYPE_START) != 0u || k1 == WF_TOK_LBRACE ||
                                          (k1 == WF_TOK_IDENT && (wf_role_lut[kinds[p + 2u]] & BUSTER_WF_ROLE_AFTER_TDEF) != 0u &&
                                           wf_bind_sym_kind(eng->binds[eng->tok_data[p + 1u]]) == WF_SYM_TYPEDEF);
                    if (BUSTER_UNLIKELY(is_lp_ty))
                    {
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)vsp;
                        eng->expr_io[4] = (uint64_t)otop;
                        eng->mop_count = mc;
                        const uint32_t lrc = wf_expr_lparen_type_io_cold(eng);
                        mc = eng->mop_count;
                        if (lrc != 0u)
                        {
                            p = (uint32_t)eng->expr_io[0];
                            if (lrc == 1u)
                            {
                                d_osp = (uint32_t)eng->expr_io[2];
                                otop = (uint32_t)eng->expr_io[4];
                                continue;
                            }
                            vtop = eng->expr_io[1];
                            d_osp &= ~UINT32_C(0xf000);
                            break;
                        }
                    }
                    d_osp += 0x01000000u;
                    p += 1u;
                    continue;
                }
                if (k == WF_TOK_KW_EXTENSION)
                {
                    p += 1u;
                    continue;
                }
                if ((uint32_t)(k - 3u) <= 3u || k >= WF_TOK_KW_SIZEOF || k == WF_TOK_LAND)
                {
                    eng->expr_io[0] = (uint64_t)p;
                    eng->expr_io[2] = (uint64_t)d_osp;
                    eng->expr_io[3] = (uint64_t)vsp;
                    eng->mop_count = mc;
                    vtop = wf_expr_rare_atom_warm(eng);
                    p = (uint32_t)eng->expr_io[0];
                    mc = eng->mop_count;
                    d_osp &= ~UINT32_C(0xf000);
                    break;
                }
                break;
            }

            // 2. Postfix loop (`->`, `.`; warm escape for `[C]`/`[i]`/`++`/`--`/indirect call)
        wf_postfix:
#pragma clang loop vectorize(disable) unroll(disable)
            while ((wf_role_lut[kinds[p]] & BUSTER_WF_ROLE_POSTFIX) != 0u)
            {
                const uint8_t pk = kinds[p];
                const uint8_t sv = wf_sreg[((d_osp >> 16) & 7u) + vsp];
                d_osp &= ~UINT32_C(0xf000);
                if (BUSTER_LIKELY(pk == WF_TOK_ARROW || pk == WF_TOK_DOT))
                {
                    const bool is_arr = (pk == WF_TOK_ARROW);
                    if (BUSTER_UNLIKELY(is_arr && ((uint32_t)vtop & (BUSTER_WF_VAL_IMM | (BUSTER_WF_TY_ARRAY << 8))) != 0u))
                    {
                        goto wf_postfix_cold;
                    }
                    uint8_t base_reg = wf_val_reg(vtop);
                    const WfVal mf = wf_member_lookup(eng, wf_val_struct_id(vtop), eng->tok_data[p + 1u]);
                    const uint32_t need_ld = (uint32_t)(is_arr && (vtop & BUSTER_WF_VAL_LVAL) != 0u);
                    wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, sv, base_reg, 0u, 0u, wf_val_disp(vtop)));
                    mc += need_ld;
                    base_reg = need_ld ? sv : base_reg;
                    const uint32_t add_disp = is_arr ? 0u : (uint32_t)wf_val_disp(vtop);
                    const uint32_t add_fl = is_arr ? 0u : ((uint32_t)vtop & BUSTER_WF_VAL_STACK);
                    vtop = (uint64_t)((uint32_t)mf | (uint32_t)base_reg | add_fl) | ((uint64_t)((uint32_t)wf_val_disp(mf) + add_disp) << 32);
                    p += 2u;
                    continue;
                }
            wf_postfix_cold:
                eng->expr_io[0] = vtop;
                eng->expr_io[1] = (uint64_t)p;
                eng->expr_io[2] = (uint64_t)d_osp;
                eng->expr_io[3] = (uint64_t)vsp;
                eng->mop_count = mc;
                vtop = wf_expr_postfix_slow_io_cold(eng);
                p = (uint32_t)eng->expr_io[1];
                mc = eng->mop_count;
            }

            // 3. Infix / closing parens / stop (single-LUT dispatch via wf_op_lut32[256] -> kills 5 branches/token!)
        wf_infix:;
            uint8_t ik = kinds[p];
            if (BUSTER_UNLIKELY(((uint32_t)(ik == WF_TOK_RPAREN) & (uint32_t)(d_osp >= 0x01000000u)) != 0u))
            {
#pragma clang loop vectorize(disable) unroll(disable)
                do
                {
                    d_osp -= 0x01000000u;
                    p += 1u;
                    ik = kinds[p];
                    if ((wf_role_lut[ik] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                    {
                        break;
                    }
                }
                while (ik == WF_TOK_RPAREN && d_osp >= 0x01000000u);
            }

            uint32_t push_op = wf_op_lut32[ik];
            if (BUSTER_UNLIKELY((push_op | otop) == 0u))
            {
                break;
            }
            p += 1u;
            if (BUSTER_LIKELY(push_op < 0x100000u))
            {
                push_op |= (d_osp & 0xff000000u) & (0u - (uint32_t)(push_op != 0u));
            }
            else if (push_op == 0x1f0000u)
            {
                push_op = (d_osp & 0xff000000u) | 0xf0000u;
                p -= 1u;
            }
            else if (d_osp >= 0x01000000u || ((push_op & 1u) != 0u && (d_osp & 0x40u) != 0u))
            {
                push_op = (d_osp & 0xff000000u) | (push_op & 0xfffffu);
            }
            else
            {
                push_op = 0u;
            }

            // 4. Precedence-climb reduction (unified branchless assign + ALU + CMP + ptr1 + constfold + inline unary!)
            const uint32_t thresh = push_op & UINT32_C(0xffff8000);
#pragma clang loop vectorize(disable) unroll(disable)
            while (otop > thresh)
            {
                const uint32_t op_packed = otop;
                if ((d_osp & 0x3fu) != 0u)
                {
                    d_osp -= 1u;
                    otop = eng->expr_ostk[sb + (d_osp & 0x3fu)];
                }
                else
                {
                    otop = 0u;
                }
                if (BUSTER_LIKELY((op_packed & 0x180u) == 0u))
                {
                    if (BUSTER_UNLIKELY(vsp == 0u))
                    {
                        break;
                    }
                    vsp -= 1u;
                    const WfVal lv = eng->expr_vstk[sb + vsp];
                    const WfVal rv = vtop;
                    const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
                    const uint32_t lv_lo = (uint32_t)lv;
                    const uint32_t rv_lo = (uint32_t)rv;
                    const uint32_t lv_ty = lv_lo >> 8;
                    const uint32_t rv_ty = rv_lo >> 8;
                    const uint8_t tok = (uint8_t)((op_packed >> 9) & 0x3fu);
                    if (tok == WF_TOK_ASSIGN)
                    {
                        const uint32_t lm = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                        const uint32_t rm = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                        const uint32_t lsz = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (lv_ty & 3u);
                        const uint32_t rsz = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rv_ty & 3u);
                        const uint32_t r_imm_i32 = (uint32_t)(rv_ty == 2u) & (uint32_t)((rv_lo & BUSTER_WF_VAL_IMM) != 0u);
                        const bool l_is_reg = (lv_lo & BUSTER_WF_VAL_LVAL) == 0u;
                        const uint32_t w_bad = (uint32_t)(lsz == 3u) & (uint32_t)(rsz != 3u) & (1u - r_imm_i32);
                        const uint32_t n_bad = (uint32_t)(lsz < 2u) & ((uint32_t)l_is_reg | (uint32_t)((push_op | otop) != 0u));
                        if (BUSTER_LIKELY(((lv_ty & lm) | (rv_ty & rm) | w_bad | n_bad) == 0u))
                        {
                            uint8_t sreg_v = l_is_reg ? (uint8_t)(lv_lo & 15u)
                                                      : ((rv_lo & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u
                                                             ? (uint8_t)(rv_lo & 15u)
                                                             : (((lv_lo & BUSTER_WF_VAL_STACK) != 0u || (lv_lo & 15u) != target_reg)
                                                                    ? target_reg
                                                                    : (target_reg == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11)));
                            if (l_is_reg || (rv_lo & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u)
                            {
                                const uint32_t tcls = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rv_ty & 7u);
                                const uint32_t load_lo = (r_imm_i32 != 0u && lsz == 3u)
                                                             ? (WF_MOP_MOV_RI32 | (3u << 6))
                                                             : wf_load_mop_lut[(((rv_lo >> 4) & 3u) << 3) | tcls];
                                wf_store_mop32(eng, mc, load_lo | ((uint32_t)sreg_v << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                                mc += (uint32_t)((rv_lo & 0x3fu) != (uint32_t)sreg_v);
                            }
                            if (!l_is_reg)
                            {
                                const uint32_t st_op_sz = (UINT32_C(0xE4A4A6A5) >> (lsz << 3)) & 0xffu;
                                wf_store_mop32(eng, mc++, st_op_sz | ((uint32_t)sreg_v << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lv >> 32));
                            }
                            vtop = wf_val_pack(sreg_v, 0u, lv_ty, 0);
                            d_osp &= ~UINT32_C(0xf000);
                            continue;
                        }
                        goto wf_binop_cold;
                    }
                    const uint32_t op_idx = op_packed & 15u;
                    const uint32_t rv_op_sz = wf_binop_op64[op_idx | (rv_lo & 0x30u)];
                    const bool is_cmp = (rv_op_sz & BUSTER_WF_BCMP) != 0u;
                    const uint32_t l_eff = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 7u : ((lv_ty & 3u) < 2u ? 2u : (lv_ty & 7u));
                    const uint32_t r_eff = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 7u : ((rv_ty & 3u) < 2u ? 2u : (rv_ty & 7u));
                    const uint32_t pmask = is_cmp ? BUSTER_WF_TY_ARRAY : ~7u;
                    const uint32_t bad_l = lv_ty & ((lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? pmask : ~7u);
                    const uint32_t bad_r = rv_ty & ((rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? pmask : ~7u);
                    const uint32_t r_imm32 = (uint32_t)(rv_ty == 2u) & (uint32_t)((rv_lo & BUSTER_WF_VAL_IMM) != 0u);
                    const uint32_t sz_bad = ((l_eff ^ r_eff) & 1u) & (1u - ((l_eff & 1u) & r_imm32));
                    if (BUSTER_LIKELY(((rv_op_sz & 0x100u) | bad_l | bad_r | sz_bad) == 0u &&
                                         (rv_lo & 0x210u) != 0x10u &&
                                         ((lv_lo & rv_lo) & BUSTER_WF_VAL_IMM) == 0u &&
                                         (rv_lo & 0x6fu) != (uint32_t)target_reg))
                    {
                        const bool cmp_reg_lv = is_cmp && ((lv_lo & 0x30u) == 0u);
                        const uint8_t op_dst = cmp_reg_lv ? (uint8_t)(lv_lo & 15u) : target_reg;
                        const uint32_t l_tcls = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (lv_ty & 7u);
                        wf_store_mop32(eng, mc, wf_load_mop_lut[(((lv_lo >> 4) & 3u) << 3) | l_tcls] | ((uint32_t)target_reg << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lv >> 32));
                        mc += (uint32_t)(!cmp_reg_lv && ((lv_lo & 0x3fu) != (uint32_t)target_reg));
                        const uint8_t cc = wf_cc_lut[((l_eff | r_eff) >> 2) & 1u][(op_idx - 3u) & 7u];
                        const uint32_t sz_bit = (l_eff & 1u) << 6;
                        const uint32_t is_uns_shr = (op_idx == 10u && (l_eff & 4u) != 0u) ? 1u : 0u;
                        wf_store_mop32(eng, mc++, ((rv_op_sz & 0xffu) - is_uns_shr) | sz_bit | ((uint32_t)op_dst << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                        wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_SETCC, 2u, target_reg, 0u, cc, 0u, 0));
                        mc += (uint32_t)is_cmp;
                        const uint32_t res_ty = is_cmp ? 2u : ((op_idx == 9u || op_idx == 10u) ? l_eff : (l_eff | r_eff));
                        vtop = (uint64_t)target_reg | ((uint64_t)res_ty << 8);
                        d_osp = (d_osp & ~UINT32_C(0xf000)) | (is_cmp ? ((uint32_t)cc << 12) : 0u);
                        continue;
                    }
                wf_binop_cold:
                    eng->expr_io[0] = lv;
                    eng->expr_io[1] = (uint64_t)tok | ((uint64_t)target_reg << 8);
                    eng->expr_io[2] = rv;
                    eng->mop_count = mc;
                    vtop = wf_expr_binop_io_cold(eng);
                    mc = eng->mop_count;
                    d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
                }
                else if (BUSTER_LIKELY((op_packed & 0x100u) != 0u))
                {
                    const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
                    const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                    const uint32_t rty = wf_val_type(vtop);
                    if (uop == WF_TOK_AMP && (vtop & BUSTER_WF_VAL_LVAL) != 0u &&
                        ((rty & ~7u) == 0u || ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u)))
                    {
                        const int32_t d = wf_val_disp(vtop);
                        const uint8_t r = wf_val_reg(vtop);
                        if (d != 0)
                        {
                            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_DISP, 3u, target_reg, r, 0u, 0u, d));
                        }
                        else if (r != target_reg)
                        {
                            wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, target_reg, r, 0u, 0u, 0));
                        }
                        const uint32_t pty = 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) |
                                             ((rty & BUSTER_WF_TY_STRUCT) != 0u
                                                  ? (rty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK))
                                                  : (((rty & 3u) << BUSTER_WF_TY_PELEM_SHIFT) | ((rty & 4u) << 21)));
                        vtop = wf_val_pack(target_reg, 0u, pty, 0);
                        d_osp &= ~UINT32_C(0xf000);
                        continue;
                    }
                    uint32_t cty = 0u;
                    if (uop == 0xfeu)
                    {
                        d_osp -= 0x100000u;
                        cty = eng->expr_cast_tys[eng->expr_cast_top + ((d_osp >> 20) & 15u)];
                    }
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = (uint64_t)uop | ((uint64_t)target_reg << 8) | ((uint64_t)cty << 16);
                    eng->mop_count = mc;
                    vtop = wf_expr_unary_io_cold(eng);
                    mc = eng->mop_count;
                    d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
                }
                else
                {
                    const uint32_t next_vsp = vsp > 0u ? (vsp - 1u) : 0u;
                    const uint32_t treg = ((push_op | otop) == 0u) ? ((d_osp >> 8) & 15u) : (uint32_t)wf_sreg[((d_osp >> 16) & 7u) + next_vsp];
                    const uint32_t sc_cond = ((d_osp & 0x80000u) != 0u && (push_op | otop) == 0u) ? 0x1000u : 0u;
                    eng->expr_io[0] = (uint64_t)op_packed;
                    eng->expr_io[1] = vtop;
                    eng->expr_io[2] = (uint64_t)vsp;
                    eng->expr_io[3] = (uint64_t)(treg | (((d_osp >> 12) & 15u) << 8) | sc_cond);
                    eng->mop_count = mc;
                    vtop = wf_expr_sc_reduce_io_cold(eng);
                    vsp = (uint32_t)eng->expr_io[2];
                    mc = eng->mop_count;
                    d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
                }
            }

            if (BUSTER_UNLIKELY((push_op & 0x80u) != 0u))
            {
                eng->expr_io[0] = (uint64_t)p;
                eng->expr_io[1] = (uint64_t)vsp;
                eng->expr_io[2] = (uint64_t)d_osp;
                eng->expr_io[3] = (uint64_t)otop;
                eng->expr_io[4] = vtop;
                eng->expr_io[5] = (uint64_t)push_op;
                eng->mop_count = mc;
                wf_expr_sc_push_io_cold(eng);
                p = (uint32_t)eng->expr_io[0];
                vsp = (uint32_t)eng->expr_io[1];
                d_osp = (uint32_t)eng->expr_io[2] & ~UINT32_C(0xf000);
                otop = (uint32_t)eng->expr_io[3];
                mc = eng->mop_count;
                continue;
            }
            if (BUSTER_UNLIKELY((push_op & 0xffffu) == 0u))
            {
                if (push_op == 0u)
                {
                    p -= 1u;
                    break;
                }
                goto wf_postfix;
            }
            const uint32_t rslot = ((d_osp >> 16) & 7u) + vsp;
            if (BUSTER_UNLIKELY(((uint32_t)vtop & 0x6fu) <= WF_REG_RDX && rslot < 5u))
            {
                const uint8_t nr = wf_sreg[rslot];
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, nr, wf_val_reg(vtop), 0u, 0u, 0));
                vtop = (vtop & ~UINT64_C(15)) | (uint64_t)nr;
            }
            if (BUSTER_UNLIKELY(rslot >= 5u))
            {
                eng->expr_io[0] = vtop;
                eng->expr_io[1] = (uint64_t)push_op;
                eng->mop_count = mc;
                vtop = wf_expr_spill_vtop_io_cold(eng);
                mc = eng->mop_count;
            }
            if (BUSTER_UNLIKELY(sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP || (d_osp & 0x3fu) >= 62u))
            {
                wf_fail_cold(eng, "expression stack capacity exceeded");
                break;
            }
            eng->expr_vstk[sb + vsp++] = vtop;
            if (otop != 0u)
            {
                eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                d_osp += 1u;
            }
            otop = push_op & ~UINT32_C(0x8000);
            d_osp &= ~UINT32_C(0xf000);
        }

        eng->mop_count = mc;
        result = (WfExprOut){ .v = vtop, .next_p = p, .cc = (d_osp >> 12) & 15u };
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_widen_i64_cold(WfEngine* eng, uint32_t ty, uint8_t dst_reg, uint8_t src_reg)
{
    const uint32_t sz = wf_ty_size_log2(ty);
    const bool uns = (ty & BUSTER_WF_TY_UNSIGNED) != 0u;
    if (sz == 0u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(uns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR, uns ? 2u : 3u, dst_reg, src_reg, 0u, 0u, 0));
    }
    else if (sz == 1u)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(uns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR, uns ? 2u : 3u, dst_reg, src_reg, 0u, 0u, 0));
    }
    else if (uns)
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RR, 2u, dst_reg, src_reg, 0u, 0u, 0));
    }
    else
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOVSXD_RR, 3u, dst_reg, src_reg, 0u, 0u, 0));
    }
}

BUSTER_WF_PRESERVE_COLD_OZ
static void wf_emit_cond_slow_cold(WfEngine* eng, WfVal cv, uint32_t false_label)
{
    const uint32_t vty = wf_val_type(cv);
    if (wf_ty_is_i128(vty))
    {
        (void)wf_emit_i128_cast_cold(eng, cv, wf_ty_bool(), WF_REG_RAX);
    }
    else if (wf_ty_is_ldouble(vty))
    {
        const WfVal d = wf_emit_ldouble_cast_cold(eng, cv, wf_ty_float(true), WF_REG_RAX);
        wf_emit_fp_to_bool_cold(eng, true, WF_REG_RAX, wf_val_reg(d), false);
    }
    else if (wf_ty_is_float(vty))
    {
        wf_emit_load_lval(eng, cv, WF_REG_RAX);
        wf_emit_fp_to_bool_cold(eng, wf_ty_is_f64(vty), WF_REG_RAX, WF_REG_RAX, false);
    }
    else
    {
        wf_emit_load_lval(eng, cv, WF_REG_RAX);
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_TEST_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
}

// Single shared warm branch-on-false helper (used by if/while/for -> zero HOT_BE duplication!).
BUSTER_WF_WARM_OZ
static uint32_t wf_emit_cond(
    WfEngine* eng, uint32_t p, uint32_t false_label)
{
    uint32_t result;
    const uint32_t prev_cfl = eng->expr_cond_false_lbl;
    eng->expr_cond_false_lbl = false_label;
    const WfExprOut r = wf_eval_expr(eng, p, 0x80040u);
    eng->expr_cond_false_lbl = prev_cfl;
    if (BUSTER_LIKELY(r.cc != 0u && eng->mop_count > 0u))
    {
        if (BUSTER_LIKELY(r.cc != 1u))
        {
            eng->mops[eng->mop_count - 1u] = wf_mop_pack(
                WF_MOP_JCC_REL32, 2u, 0u, 0u, (uint32_t)(r.cc ^ 1u), BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label);
        }
        result = r.next_p;
    }
    else
    {
        const WfVal cv = r.v;
        const uint32_t vty = wf_val_type(cv);
        if (BUSTER_LIKELY((vty & BUSTER_WF_TY_PTR_MASK) != 0u ||
                             (vty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128 | BUSTER_WF_TY_STRUCT)) == 0u))
        {
            if (BUSTER_UNLIKELY(wf_val_is_imm(cv)))
            {
                if (wf_val_disp(cv) == 0)
                {
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
                }
                result = r.next_p;
            }
            else
            {
                uint8_t reg = WF_REG_RAX;
                if ((cv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u)
                {
                    reg = wf_val_reg(cv);
                }
                else
                {
                    wf_emit_load_warm(eng, cv, WF_REG_RAX);
                }
                const uint32_t sz = wf_ty_size_log2(vty);
                uint32_t mc = eng->mop_count;
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_TEST_RR, sz < 2u ? 2u : sz, reg, reg, 0u, 0u, 0));
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_JCC_REL32, 2u, 0u, 0u, WF_CC_E, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)false_label));
                eng->mop_count = mc;
                result = r.next_p;
            }
        }
        else
        {
            wf_emit_cond_slow_cold(eng, cv, false_label);
            result = r.next_p;
        }
    }
    return result;
}

BUSTER_WF_WARM_OZ
static void wf_emit_branch_if_false(
    WfEngine* eng, uint32_t start, uint32_t end, uint32_t false_label)
{
    if (!BUSTER_UNLIKELY(start >= end))
    {
        WfTile* const tile = eng->tile;
        eng->tok_kind = tile->kind;
        eng->tok_data = tile->data;
        const uint8_t saved_k = tile->kind[end];
        const uint32_t saved_end = eng->expr_end;
        tile->kind[end] = WF_TOK_EOF;
        eng->expr_end = end;
        (void)wf_emit_cond(eng, start, false_label);
        tile->kind[end] = saved_k;
        eng->expr_end = saved_end;
    }
}

static inline __attribute__((always_inline)) void wf_bind_push(WfEngine* eng, uint32_t ident_id, WfBind nb)
{
    const uint32_t uc = eng->undo_count;
    if (BUSTER_LIKELY(uc < BUSTER_WF_MAX_UNDO))
    {
        const WfBind prev = eng->binds[ident_id];
        eng->undo[uc].ident_id = ident_id;
        eng->undo[uc].prev_next_callee = eng->fn_next_callee;
        eng->undo[uc].prev = prev;
        eng->undo_count = uc + 1u;
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->trace_on != 0u))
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
    if (uc > mark)
    {
        WfBind* const binds = eng->binds;
        const WfUndo* const undo = eng->undo;
#pragma clang loop unroll(disable) vectorize(disable)
        while (uc > mark)
        {
            uc -= 1u;
            binds[undo[uc].ident_id] = undo[uc].prev;
        }
        eng->undo_count = uc;
        // Reuse block-local callee-saved registers on scope exit once no goto/label has been seen (#5300).
        // Any label inside this block or goto targeting/leaving it sets fn_pad0 bit 1 before block close.
        eng->fn_next_callee = (eng->fn_pad0 & 2u) == 0u ? undo[mark].prev_next_callee : eng->fn_next_callee;
    }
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

BUSTER_WF_WARM_OZ
static bool wf_is_addr_taken_slow_cold(const uint32_t* at_ids, uint32_t nat, uint32_t id)
{
    bool result;
    bool done = false;
    if (BUSTER_UNLIKELY(nat > 64u))
    {
        result = true;
    }
    else
    {
#pragma clang loop vectorize(disable) unroll(disable)
        for (uint32_t i = 0u; i < nat; i += 1u)
        {
            if (at_ids[i] == id)
            {
                result = true;
                done = true;
                break;
            }
        }
        if (!done)
        {
            result = false;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_is_addr_taken(const uint32_t* at_ids, uint32_t nat, uint32_t id)
{
    bool result;
    if (BUSTER_LIKELY(nat == 0u))
    {
        result = false;
    }
    else
    {
        result = wf_is_addr_taken_slow_cold(at_ids, nat, id);
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_is_addr_taken_fast(const WfEngine* eng, uint32_t id)
{
    bool result;
    if (BUSTER_LIKELY(((eng->fn_at_bloom >> (id & 63u)) & 1u) == 0u))
    {
        result = false;
    }
    else
    {
        result = wf_is_addr_taken_slow_cold(eng->addr_taken_ids, eng->fn_nat, id);
    }
    return result;
}

BUSTER_WF_PRESERVE_WARM_PM
static uint32_t wf_get_goto_label_cold(WfEngine* eng, uint32_t ident_id)
{
    uint32_t result;
    bool done = false;
    for (uint32_t i = 0u; i < eng->goto_label_count; i += 1u)
    {
        if (eng->goto_labels[i].ident_id == ident_id)
        {
            result = eng->goto_labels[i].label_id;
            done = true;
            break;
        }
    }
    if (!done)
    {
        eng->fn_pad0 |= 2u;
        const uint32_t lbl = eng->label_count++;
        if (eng->goto_label_count < BUSTER_WF_MAX_GOTO_LABELS)
        {
            eng->goto_labels[eng->goto_label_count++] = (WfGotoLabel){ .ident_id = ident_id, .label_id = lbl };
        }
        else
        {
            wf_fail_cold(eng, "goto label table capacity exceeded");
        }
        result = lbl;
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_switch_dispatch_cold(WfEngine* eng)
{
    if (eng->switch_depth != 0u)
    {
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
            if (bd == 0u)
            {
                break;
            }
            q += 1u;
            continue;
        }
        if (bd == 1u && at_elem_start)
        {
            if (k == WF_TOK_RAW_BYTES)
            {
                // A compact run includes the comma after its last element.
                cur_idx += eng->raw_bytes[tile->data[q]].length;
                if (cur_idx > max_cnt)
                {
                    max_cnt = cur_idx;
                }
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
                if (di >= 0)
                {
                    cur_idx = (uint32_t)di;
                }
                if (np < limit && kinds[np] == WF_TOK_RBRACKET)
                {
                    np += 1u;
                }
                if (np < limit && kinds[np] == WF_TOK_ASSIGN)
                {
                    np += 1u;
                }
                q = np;
                if (cur_idx + 1u > max_cnt)
                {
                    max_cnt = cur_idx + 1u;
                }
                continue;
            }
            if (cur_idx + 1u > max_cnt)
            {
                max_cnt = cur_idx + 1u;
            }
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

// Element count of an unsized array compound literal of scalars whose initializer starts at `lbrace_pos` and holds
// `top_elems` values at its top level (#5421). Without a `[` at the top level that is the count; a designator
// (`[3] = 1`, `[1 ... 4] = 2`) can move the index back and forward, so then the initializer is counted as a declared
// array's (wf_count_brace_elems_cold). A `[` inside a value (`a[1]`) takes the same path and gets the same count.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_scalar_lit_elems_cold(WfEngine* eng, uint32_t lbrace_pos, uint32_t limit, uint32_t top_elems)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t q = lbrace_pos + 1u;
    uint32_t bd = 1u;
    bool designated = false;
    while (q < limit && bd > 0u && !designated)
    {
        if (kinds[q] == WF_TOK_LBRACE)
        {
            bd += 1u;
        }
        else if (kinds[q] == WF_TOK_RBRACE)
        {
            bd -= 1u;
        }
        else if (kinds[q] == WF_TOK_LBRACKET && bd == 1u)
        {
            designated = true;
        }
        q += 1u;
    }
    return designated ? wf_count_brace_elems_cold(eng, lbrace_pos, limit) : top_elems;
}

// The body of a string literal piece, sp[0, slen), as code units of width bytes, 2 (UTF-16, a code point above U+FFFF
// as a surrogate pair) or 4 (UTF-32), little-endian, without the terminating NUL (#5345). A source character (UTF-8)
// and a \u or \U escape give their code point; a \x or octal escape gives one code unit, its value truncated to the
// width. Width 1 is a narrow literal with a universal character name (wf_unescape_str_cold): source bytes are copied
// and a \u or \U escape is its code point's UTF-8 sequence. Writes the units that fit in dp[0, dp_cap) when dp is not NULL; returns the byte length of them all.
// A \x or octal escape whose value does not fit a code unit sets its BUSTER_WF_ESC_RANGE_* bit in *out_range, as
// clang refuses it; only a byte (width 1) is narrower than an octal escape's 0777.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_wide_cold(const uint8_t* sp, uint32_t slen, uint32_t width, uint8_t* dp, uint32_t dp_cap, uint32_t* out_range)
{
    uint32_t range = 0u;
    uint32_t out = 0u;
    uint32_t i = 0u;
    while (i < slen)
    {
        uint32_t v = sp[i];
        bool unit = false;
        bool skip = false;
        i += 1u;
        if (v == '\\' && i < slen)
        {
            const uint8_t e = sp[i];
            i += 1u;
            if (e == '\n')
            {
                skip = true;
            }
            else if (e == '\r' && i < slen && sp[i] == '\n')
            {
                i += 1u;
                skip = true;
            }
            else if (e == 'u' || e == 'U')
            {
                v = wf_ucn_hex(sp, &i, slen, e == 'u' ? 4u : 8u);
            }
            else if (e == 'x')
            {
                uint64_t x = 0u;
                while (i < slen && wf_hex_lut[sp[i]] != 0u)
                {
                    x = ((x << 4) | (uint64_t)(wf_hex_lut[sp[i]] - 1u)) & UINT64_C(0x1fffffffff);
                    range |= x > (width == 1u ? UINT64_C(0xff) : (width == 2u ? UINT64_C(0xffff) : UINT64_C(0xffffffff))) ? BUSTER_WF_ESC_RANGE_HEX : 0u;
                    i += 1u;
                }
                v = (uint32_t)x;
                unit = true;
            }
            else if (e >= '0' && e <= '7')
            {
                v = (uint32_t)(e - '0');
                for (uint32_t k = 0u; k < 2u && i < slen && sp[i] >= '0' && sp[i] <= '7'; k += 1u)
                {
                    v = (v << 3) | (uint32_t)(sp[i++] - '0');
                }
                range |= width == 1u && v > 0xffu ? BUSTER_WF_ESC_RANGE_OCT : 0u;
                unit = true;
            }
            else
            {
                static const uint8_t simple[128] = {
                    ['n'] = '\n', ['r'] = '\r', ['t'] = '\t', ['a'] = '\a', ['b'] = '\b', ['f'] = '\f', ['v'] = '\v',
                };
                v = (e < 128u && simple[e] != 0u) ? simple[e] : e;
                unit = true;
            }
        }
        else if (width == 1u)
        {
            unit = true;
        }
        else if ((v & 0xe0u) == 0xc0u && i < slen)
        {
            v = ((v & 0x1fu) << 6) | (uint32_t)(sp[i] & 0x3fu);
            i += 1u;
        }
        else if ((v & 0xf0u) == 0xe0u && i + 1u < slen)
        {
            v = ((v & 0x0fu) << 12) | ((uint32_t)(sp[i] & 0x3fu) << 6) | (uint32_t)(sp[i + 1u] & 0x3fu);
            i += 2u;
        }
        else if ((v & 0xf8u) == 0xf0u && i + 2u < slen)
        {
            v = ((v & 0x07u) << 18) | ((uint32_t)(sp[i] & 0x3fu) << 12) | ((uint32_t)(sp[i + 1u] & 0x3fu) << 6) |
                (uint32_t)(sp[i + 2u] & 0x3fu);
            i += 3u;
        }
        if (!skip && width == 1u && !unit)
        {
            const uint32_t n = wf_utf8_put(NULL, v);
            if (dp != NULL && out + n <= dp_cap)
            {
                (void)wf_utf8_put(dp + out, v);
            }
            out += n;
        }
        else if (!skip)
        {
            uint32_t units[2];
            uint32_t n = 1u;
            units[0] = v;
            if (width == 2u && !unit && v > 0xffffu)
            {
                units[0] = 0xd800u | (((v - 0x10000u) >> 10) & 0x3ffu);
                units[1] = 0xdc00u | ((v - 0x10000u) & 0x3ffu);
                n = 2u;
            }
            for (uint32_t k = 0u; k < n; k += 1u)
            {
                if (dp != NULL && out + width <= dp_cap)
                {
                    memcpy(dp + out, &units[k], width);
                }
                out += width;
            }
        }
    }
    if (out_range != NULL)
    {
        *out_range |= range;
    }
    return out;
}

// Writes the string literal whose adjacent pieces start at token *pos_io as its array's elements, without the
// terminating NUL: bytes for a narrow or u8 literal, and for a wide one its code units (wf_unescape_wide_cold), of
// wf_str_adj_width bytes each. Writes at most dst_cap bytes, returns how many it wrote and moves *pos_io past the
// pieces.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_unescape_adj_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t* dst, uint32_t dst_cap)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;
    uint32_t cur = 0u;
    const uint32_t width = wf_str_adj_width(eng, p, limit);
    uint32_t range = 0u;
    if (width > 1u)
    {
        wf_str_adj_check_cold(eng, p, limit);
    }
    while (width > 1u && p < limit && kinds[p] == WF_TOK_STR)
    {
        const uint32_t d = datas[p];
        const uint32_t rl = (uint32_t)(wf_scan_string(eng->src, d, eng->src_arena_cap) - d);
        const uint32_t slen = rl >= 2u ? rl - 2u : 0u;
        const uint32_t room = dst_cap - cur;
        const uint32_t need = wf_unescape_wide_cold(eng->src + d + 1u, slen, width, dst + cur, room, &range);
        cur += need < room ? need : room - room % width;
        p += 1u;
    }
    if (range != 0u)
    {
        wf_fail_cold(eng, "hex escape sequence out of range in a wide string literal");
    }
    while (p < limit && kinds[p] == WF_TOK_STR)
    {
        const uint32_t d = datas[p];
        const uint8_t* const sp = eng->src + d + 1u;
        const __m512i v = _mm512_loadu_si512((const void*)sp);
        const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
        const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
        if (BUSTER_LIKELY(qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm)))))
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
            cur += wf_unescape_str_cold(eng, sp, slen, dst + cur);
        }
        else if (cur < dst_cap)
        {
            uint8_t tmp[512];
            const uint32_t chunk = slen < sizeof(tmp) ? wf_unescape_str_cold(eng, sp, slen, tmp) : 0u;
            const uint32_t cp = (cur + chunk <= dst_cap) ? chunk : (dst_cap - cur);
            memcpy(dst + cur, tmp, cp);
            cur += cp;
        }
        p += 1u;
    }
    *pos_io = p;
    return cur;
}

// A wide string literal in an expression (#5345): its adjacent pieces from token *pos_io go to .rodata as code units,
// aligned to their width and ending in a NUL unit; loads the address into dst and moves *pos_io past the pieces.
// Its type is a pointer to the element type wf_infer_expr_type_cold gives it.
BUSTER_WF_PRESERVE_COLD
static WfVal wf_emit_wide_str_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit, uint8_t dst)
{
    const uint32_t width = wf_str_adj_width(eng, *pos_io, limit);
    const uint32_t roff = (eng->rodata_used + width - 1u) & ~(width - 1u);
    const uint32_t avail = eng->rodata_cap > roff + width ? eng->rodata_cap - roff - width : 0u;
    const uint32_t ulen = wf_unescape_adj_str_cold(eng, pos_io, limit, eng->rodata + roff, avail);
    if (roff + ulen + width <= eng->rodata_cap)
    {
        memset(eng->rodata + roff + ulen, 0, width);
        eng->rodata_used = roff + ulen + width;
    }
    else
    {
        wf_fail_cold(eng, "rodata buffer capacity exceeded");
    }
    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LEA_RIP, 3u, dst, 0u, 1u, BUSTER_WF_MOP_FLAG_RELOC, (int32_t)roff));
    const uint32_t c_ty = width == 4u ? wf_ty_scalar(2u, false) : wf_ty_scalar(1u, true);
    return wf_val_pack(dst, 0u, wf_ty_ptr(c_ty, 0u), 0);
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
    else if (has_brace && !wf_ty_is_bitfield(ty))
    {
        // A braced scalar (`int y = { { 5, 6 }, 7 };`) holds one element; the values after it are excess (#5494).
        fr.is_array = true;
        fr.elem_ty = ty;
        fr.stride = wf_type_byte_size(eng, ty);
        fr.count = 1u;
    }
    return fr;
}

// Brace elision gives a member's values to the frame of the aggregate that holds it. A struct with no named member
// has nothing to take them: its frame would end at once without taking a token, and the frame that opened it would
// open it again, without end (#5375). clang refuses the initializer, and so does this.
BUSTER_WF_PRESERVE_COLD
static bool wf_elided_frame_ok_cold(WfEngine* eng, const WfInitFrame* fr)
{
    const bool ok = !fr->is_struct || fr->cur_fi != 0u;
    if (!ok)
    {
        wf_fail_cold(eng, "initializer for aggregate with no elements requires explicit braces");
    }
    return ok;
}

BUSTER_WF_PRESERVE_COLD
static bool wf_match_compound_lit_cold(WfEngine* eng, uint32_t p, uint32_t limit, uint32_t* out_lbrace, uint8_t* out_outer_p, uint32_t* out_cty)
{
    bool result;
    bool done = false;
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
                    if (kinds[q] == WF_TOK_LBRACE)
                    {
                        bd += 1u;
                    }
                    else if (kinds[q] == WF_TOK_RBRACE)
                    {
                        bd -= 1u;
                    }
                    q += 1u;
                }
                uint8_t rp = 0u;
                while (rp < outer_p && q < limit && kinds[q] == WF_TOK_RPAREN)
                {
                    rp += 1u;
                    q += 1u;
                }
                if (rp == outer_p && (q >= limit || (kinds[q] != WF_TOK_DOT && kinds[q] != WF_TOK_ARROW && kinds[q] != WF_TOK_LBRACKET)))
                {
                    *out_lbrace = cn;
                    *out_outer_p = outer_p;
                    if (out_cty != NULL)
                    {
                        *out_cty = cty;
                    }
                    result = true;
                    done = true;
                    break;
                }
            }
        }
        outer_p += 1u;
        p += 1u;
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

// Bytes of the unsized array compound literal `(T[]){...}` whose `(` is at `lparen` and whose initializer holds
// `top_elems` values at its top level (#5421). The element count is the one the literal's storage gets: an aggregate
// element type is counted from the initializer, as a declared unsized array is (#5376), and a scalar one by
// wf_count_scalar_lit_elems_cold. The type name is parsed again here, so that wf_infer_expr_type_cold keeps nothing more
// live for this rare case.
BUSTER_WF_COLD_OZ
static uint32_t wf_unsized_lit_bytes_cold(WfEngine* eng, uint32_t lparen, uint32_t limit, uint32_t top_elems)
{
    uint32_t cty = 0u;
    const uint32_t lbrace = wf_parse_type_name_cold(eng, lparen + 1u, limit, &cty);
    const uint32_t elem_ty = eng->arr_info[wf_ty_arr_id(cty)].elem_type;
    const uint32_t cnt = wf_ty_is_elided_aggregate(elem_ty) ? wf_count_init_elems_cold(eng, elem_ty, lbrace, limit) : wf_count_scalar_lit_elems_cold(eng, lbrace, limit, top_elems);
    return wf_type_byte_size(eng, elem_ty) * cnt;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_infer_expr_type_cold(WfEngine* eng, uint32_t s, uint32_t e, uint32_t* out_str_bytes)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    if (out_str_bytes != NULL)
    {
        *out_str_bytes = 0u;
    }

    // Fast path for the ~90% of sizeof/struct-init queries: `(x)`, `x`, `*(p)`, `a[0]`, `p->f`, `s.f`, `0`, `"str"`!
    uint32_t fs = s;
    uint32_t fe = e;
    while (fs + 2u < fe && kinds[fs] == WF_TOK_LPAREN && kinds[fe - 1u] == WF_TOK_RPAREN &&
           kinds[fs + 1u] != WF_TOK_LBRACE && tile->paren_depth[fe - 1u] < tile->paren_depth[fs])
    {
        // Only strip outer parens if the opening '(' matches the final ')' (no earlier close at depth < pd).
        const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, fs + 1u, fe, tile->paren_depth[fs]);
        if (rp != fe - 1u)
        {
            break;
        }
        fs += 1u;
        fe -= 1u;
    }
    bool fast_done = false;
    uint32_t ty = wf_ty_scalar(2u, false);
    if (fs < fe)
    {
        const uint8_t fk0 = kinds[fs];
        if (fs + 1u == fe)
        {
            if (fk0 == WF_TOK_IDENT)
            {
                const WfBind b = eng->binds[datas[fs]];
                ty = (wf_bind_sym_kind(b) == WF_SYM_FUNC) ? wf_ty_fnptr(wf_val_type(b)) : wf_val_type(b);
                fast_done = true;
            }
            else if (fk0 == WF_TOK_INT || fk0 == WF_TOK_CHAR)
            {
                fast_done = true;
            }
            else if (fk0 == WF_TOK_INT64)
            {
                const uint32_t iid = datas[fs];
                ty = iid < eng->i64_count ? eng->i64_type[iid] : wf_ty_scalar(3u, false);
                fast_done = true;
            }
            else if (fk0 == WF_TOK_FLOAT)
            {
                const uint32_t fid = datas[fs];
                ty = (fid < eng->f64_count && eng->f64_is_f32[fid] != 0u) ? wf_ty_float(0u) : wf_ty_float(1u);
                fast_done = true;
            }
        }
        else if (fk0 == WF_TOK_STAR)
        {
            // `sizeof(*p)` or `sizeof(*(p))` (MemoryZeroStruct / PushArray in raddbg!)
            uint32_t is = fs + 1u;
            uint32_t ie = fe;
            while (is + 2u < ie && kinds[is] == WF_TOK_LPAREN && kinds[ie - 1u] == WF_TOK_RPAREN &&
                   kinds[is + 1u] != WF_TOK_LBRACE &&
                   wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, is + 1u, ie, tile->paren_depth[is]) == ie - 1u)
            {
                is += 1u;
                ie -= 1u;
            }
            if (is + 1u == ie && kinds[is] == WF_TOK_IDENT)
            {
                const WfBind b = eng->binds[datas[is]];
                const uint32_t bty = (wf_bind_sym_kind(b) == WF_SYM_FUNC) ? wf_ty_fnptr(wf_val_type(b)) : wf_val_type(b);
                ty = wf_ty_deref_ext(eng, bty);
                fast_done = true;
            }
        }
        else if (fk0 == WF_TOK_IDENT && fs + 3u == fe &&
                 (kinds[fs + 1u] == WF_TOK_ARROW || kinds[fs + 1u] == WF_TOK_DOT) &&
                 kinds[fs + 2u] == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[fs]];
            const uint32_t bty = wf_val_type(b);
            const uint32_t st_ty = (kinds[fs + 1u] == WF_TOK_ARROW) ? wf_ty_deref_ext(eng, bty) : bty;
            if ((st_ty & BUSTER_WF_TY_STRUCT) != 0u)
            {
                const uint32_t sid = (st_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                ty = wf_ty_strip_bitfield(wf_val_type(wf_member_lookup(eng, sid, datas[fs + 2u])));
                fast_done = true;
            }
        }
        else if (fk0 == WF_TOK_IDENT && kinds[fs + 1u] == WF_TOK_LBRACKET && kinds[fe - 1u] == WF_TOK_RBRACKET &&
                 fs + 4u == fe && (kinds[fs + 2u] == WF_TOK_INT || kinds[fs + 2u] == WF_TOK_IDENT))
        {
            const uint32_t bty = wf_val_type(eng->binds[datas[fs]]);
            ty = wf_ty_is_vector(eng, bty) ? wf_vec_elem_ty(eng, bty) : wf_ty_deref_ext(eng, bty);
            fast_done = true;
        }
    }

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
    uint32_t cur_s = fs;
    uint32_t cur_e = fe;
    uint32_t str_bytes = 0u;

    for (uint32_t guard = 0u; !fast_done && guard < 128u; guard += 1u)
    {
        // Phase A: descend into [cur_s, cur_e)
        str_bytes = 0u;
        while (cur_s < cur_e)
        {
            if (kinds[cur_s] == WF_TOK_KW_EXTENSION)
            {
                cur_s += 1u;
                continue;
            }
            if (cur_s + 1u < cur_e && kinds[cur_s] == WF_TOK_LPAREN && kinds[cur_e - 1u] == WF_TOK_RPAREN &&
                kinds[cur_s + 1u] != WF_TOK_LBRACE)
            {
                uint32_t d = 1u;
                uint32_t q = cur_s + 1u;
                while (q < cur_e - 1u && d > 0u)
                {
                    if (kinds[q] == WF_TOK_LPAREN)
                    {
                        d += 1u;
                    }
                    else if (kinds[q] == WF_TOK_RPAREN)
                    {
                        d -= 1u;
                    }
                    q += 1u;
                }
                if (d > 0u)
                {
                    cur_s += 1u;
                    cur_e -= 1u;
                    continue;
                }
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
            if (k == WF_TOK_LPAREN)
            {
                pd += 1u;
                continue;
            }
            if (k == WF_TOK_RPAREN)
            {
                if (pd > 0u)
                {
                    pd -= 1u;
                }
                continue;
            }
            if (k == WF_TOK_LBRACKET)
            {
                bd += 1u;
                continue;
            }
            if (k == WF_TOK_RBRACKET)
            {
                if (bd > 0u)
                {
                    bd -= 1u;
                }
                continue;
            }
            if (k == WF_TOK_LBRACE)
            {
                cd += 1u;
                continue;
            }
            if (k == WF_TOK_RBRACE)
            {
                if (cd > 0u)
                {
                    cd -= 1u;
                }
                continue;
            }
            if (pd != 0u || bd != 0u || cd != 0u)
            {
                continue;
            }
            if (q == cur_s)
            {
                continue;
            }
            const uint8_t pk = kinds[q - 1u];
            const bool prev_is_val = (pk <= WF_TOK_FLOAT || pk == WF_TOK_RPAREN || pk == WF_TOK_RBRACKET ||
                                      pk == WF_TOK_RBRACE || pk == WF_TOK_INC || pk == WF_TOK_DEC);
            if (!prev_is_val)
            {
                continue;
            }
            uint32_t prec = 99u;
            bool right_assoc = false;
            if (k == WF_TOK_COMMA)
            {
                prec = 1u;
            }
            else if (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN)
            {
                prec = 2u;
                right_assoc = true;
            }
            else if (k == WF_TOK_QUESTION)
            {
                prec = 3u;
                right_assoc = true;
            }
            else if (k == WF_TOK_LOR)
            {
                prec = 4u;
            }
            else if (k == WF_TOK_LAND)
            {
                prec = 5u;
            }
            else if (k == WF_TOK_BITOR)
            {
                prec = 6u;
            }
            else if (k == WF_TOK_BITXOR)
            {
                prec = 7u;
            }
            else if (k == WF_TOK_AMP)
            {
                prec = 8u;
            }
            else if (k == WF_TOK_EQ || k == WF_TOK_NE)
            {
                prec = 9u;
            }
            else if (k >= WF_TOK_LT && k <= WF_TOK_GE)
            {
                prec = 10u;
            }
            else if (k == WF_TOK_SHL || k == WF_TOK_SHR)
            {
                prec = 11u;
            }
            else if (k == WF_TOK_PLUS || k == WF_TOK_MINUS)
            {
                prec = 12u;
            }
            else if (k == WF_TOK_STAR || k == WF_TOK_SLASH || k == WF_TOK_PERCENT)
            {
                prec = 13u;
            }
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
                    if (k == WF_TOK_LPAREN)
                    {
                        p2 += 1u;
                    }
                    else if (k == WF_TOK_RPAREN && p2 > 0u)
                    {
                        p2 -= 1u;
                    }
                    else if (k == WF_TOK_LBRACKET)
                    {
                        b2 += 1u;
                    }
                    else if (k == WF_TOK_RBRACKET && b2 > 0u)
                    {
                        b2 -= 1u;
                    }
                    else if (k == WF_TOK_LBRACE)
                    {
                        c2 += 1u;
                    }
                    else if (k == WF_TOK_RBRACE && c2 > 0u)
                    {
                        c2 -= 1u;
                    }
                    else if (p2 == 0u && b2 == 0u && c2 == 0u)
                    {
                        if (k == WF_TOK_QUESTION)
                        {
                            qd += 1u;
                        }
                        else if (k == WF_TOK_COLON)
                        {
                            qd -= 1u;
                            if (qd == 0u)
                            {
                                best_colon = q;
                                break;
                            }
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
            if (k == WF_TOK_KW_EXTENSION)
            {
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
            {
                ty = wf_ty_scalar(3u, true);
                resolved_direct = true;
                break;
            }
            if (k == WF_TOK_STAR)
            {
                if (pfx_cnt < 8u)
                {
                    pfx_ops[pfx_cnt++] = 1u;
                }
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_AMP)
            {
                if (pfx_cnt < 8u)
                {
                    pfx_ops[pfx_cnt++] = 2u;
                }
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_PLUS || k == WF_TOK_MINUS || k == WF_TOK_BITNOT)
            {
                if (pfx_cnt < 8u)
                {
                    pfx_ops[pfx_cnt++] = 4u;
                }
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_LNOT)
            {
                if (pfx_cnt < 8u)
                {
                    pfx_ops[pfx_cnt++] = 5u;
                }
                cur_s += 1u;
                continue;
            }
            if (k == WF_TOK_INC || k == WF_TOK_DEC)
            {
                cur_s += 1u;
                continue;
            }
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
                        if (pfx_cnt < 8u)
                        {
                            pfx_ops[pfx_cnt] = 3u;
                            pfx_ty[pfx_cnt] = cty;
                            pfx_cnt += 1u;
                        }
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
                for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u)
                {
                    fstk[fsp].pfx_ops[pi] = pfx_ops[pi];
                    fstk[fsp].pfx_ty[pi] = pfx_ty[pi];
                }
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
        uint32_t post_start;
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
                    if (k2 == WF_TOK_LBRACE)
                    {
                        b2 += 1u;
                        has_tok = true;
                    }
                    else if (k2 == WF_TOK_RBRACE)
                    {
                        b2 -= 1u;
                    }
                    else if (b2 == 1u && k2 == WF_TOK_COMMA)
                    {
                        top_elems += 1u;
                        has_tok = false;
                    }
                    else if (b2 == 1u)
                    {
                        has_tok = true;
                    }
                    q += 1u;
                }
                if (has_tok)
                {
                    top_elems += 1u;
                }
                ty = cty;
                if ((cty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    const uint32_t aid = wf_ty_arr_id(cty);
                    if (aid != 0u && aid <= eng->arr_count && eng->arr_info[aid].elem_count == 0u && top_elems > 0u)
                    {
                        str_bytes = wf_unsized_lit_bytes_cold(eng, cur_s, cur_e, top_elems);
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
                    if (kinds[q] == WF_TOK_LPAREN)
                    {
                        d += 1u;
                    }
                    else if (kinds[q] == WF_TOK_RPAREN)
                    {
                        d -= 1u;
                    }
                    if (d > 0u)
                    {
                        q += 1u;
                    }
                }
                if (q < cur_e && fsp < 16u)
                {
                    fstk[fsp].post_s = q + 1u;
                    fstk[fsp].post_e = cur_e;
                    fstk[fsp].pfx_cnt = pfx_cnt;
                    for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u)
                    {
                        fstk[fsp].pfx_ops[pi] = pfx_ops[pi];
                        fstk[fsp].pfx_ty[pi] = pfx_ty[pi];
                    }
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
                        if (kinds[post_start] == WF_TOK_LPAREN)
                        {
                            d += 1u;
                        }
                        else if (kinds[post_start] == WF_TOK_RPAREN)
                        {
                            d -= 1u;
                        }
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
            const uint32_t char_w = wf_str_adj_width(eng, sp, cur_e);
            uint32_t range = 0u;
            if (char_w > 1u)
            {
                wf_str_adj_check_cold(eng, sp, cur_e);
            }
            while (sp < cur_e && kinds[sp] == WF_TOK_STR)
            {
                const uint32_t sd = datas[sp];
                const __m512i v = _mm512_loadu_si512((const void*)(eng->src + sd + 1u));
                const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"'));
                const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                // A wide literal counts code units, not source bytes (#5345).
                if (BUSTER_LIKELY(char_w == 1u && qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm)))))
                {
                    total_len += (uint32_t)__builtin_ctzll(qm);
                }
                else
                {
                    const uint32_t raw_len = (uint32_t)(wf_scan_string(eng->src, sd, eng->src_arena_cap) - sd);
                    const uint32_t slen = raw_len >= 2u ? raw_len - 2u : 0u;
                    total_len += char_w > 1u ? wf_unescape_wide_cold(eng->src + sd + 1u, slen, char_w, NULL, 0u, &range) / char_w
                                             : wf_unescape_str_cold(eng, eng->src + sd + 1u, slen, NULL);
                }
                sp += 1u;
            }
            if (range != 0u)
            {
                wf_fail_cold(eng, "hex escape sequence out of range in a wide string literal");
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
            for (uint8_t pi = 0u; pi < pfx_cnt; pi += 1u)
            {
                fstk[fsp].pfx_ops[pi] = pfx_ops[pi];
                fstk[fsp].pfx_ty[pi] = pfx_ty[pi];
            }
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
                    if ((lty & BUSTER_WF_TY_STRUCT) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u)
                    {
                        ty = lty;
                    }
                    else if ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u)
                    {
                        ty = rty;
                    }
                    else if ((lty & BUSTER_WF_TY_PTR_MASK) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u)
                    {
                        ty = lty;
                    }
                    else if ((rty & BUSTER_WF_TY_PTR_MASK) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u)
                    {
                        ty = rty;
                    }
                    else
                    {
                        if (!wf_ty_is_float(lty) && !wf_ty_is_i128(lty) && !wf_ty_is_ldouble(lty) &&
                            (lty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (lty & 3u) < 2u)
                        {
                            lty = wf_ty_scalar(2u, false);
                        }
                        if (!wf_ty_is_float(rty) && !wf_ty_is_i128(rty) && !wf_ty_is_ldouble(rty) &&
                            (rty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (rty & 3u) < 2u)
                        {
                            rty = wf_ty_scalar(2u, false);
                        }
                        ty = wf_ty_common(lty, rty);
                    }
                }
                else if (wf_ty_is_vector(eng, lty))
                {
                    ty = lty;
                }
                else if (wf_ty_is_vector(eng, rty))
                {
                    ty = rty;
                }
                else
                {
                    if (!wf_ty_is_float(lty) && !wf_ty_is_i128(lty) && !wf_ty_is_ldouble(lty) &&
                        (lty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (lty & 3u) < 2u)
                    {
                        lty = wf_ty_scalar(2u, false);
                    }
                    if (!wf_ty_is_float(rty) && !wf_ty_is_i128(rty) && !wf_ty_is_ldouble(rty) &&
                        (rty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (rty & 3u) < 2u)
                    {
                        rty = wf_ty_scalar(2u, false);
                    }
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
                        if (kinds[q] == WF_TOK_LBRACKET)
                        {
                            b2 += 1u;
                        }
                        else if (kinds[q] == WF_TOK_RBRACKET)
                        {
                            b2 -= 1u;
                        }
                        q += 1u;
                    }
                    if (wf_ty_is_vector(eng, ty))
                    {
                        ty = wf_vec_elem_ty(eng, ty);
                    }
                    else
                    {
                        ty = wf_ty_deref_ext(eng, ty);
                    }
                }
                else if (k == WF_TOK_LPAREN)
                {
                    str_bytes = 0u;
                    uint32_t p2 = 1u;
                    q += 1u;
                    while (q < pe && p2 > 0u)
                    {
                        if (kinds[q] == WF_TOK_LPAREN)
                        {
                            p2 += 1u;
                        }
                        else if (kinds[q] == WF_TOK_RPAREN)
                        {
                            p2 -= 1u;
                        }
                        q += 1u;
                    }
                    if (wf_ty_is_fnptr(ty))
                    {
                        const uint32_t dp = (ty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
                        ty = wf_ty_deref(ty);
                        if (dp > 1u)
                        {
                            ty &= ~BUSTER_WF_TY_VOID;
                        }
                    }
                }
                else if (k == WF_TOK_INC || k == WF_TOK_DEC)
                {
                    str_bytes = 0u;
                    q += 1u;
                }
                else
                {
                    break;
                }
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

    if (out_str_bytes != NULL)
    {
        *out_str_bytes = str_bytes;
    }
    return ty;
}

// AVX-512 element-end scanner for local initializers: stops at the first `,` at (base_bd, base_pd) or enclosing `}` at base_bd - 1.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_find_elem_end_cold(
    const uint8_t* kinds, const uint8_t* bdepths, const uint8_t* pdepths, uint32_t start, uint32_t limit)
{
    uint32_t result = limit;
    if (start < limit)
    {
        if (kinds[start] == WF_TOK_RBRACE)
        {
            result = start;
        }
        else
        {
            const uint8_t base_bd = (uint8_t)(bdepths[start] - (kinds[start] == WF_TOK_LBRACE ? 1u : 0u));
            const uint8_t base_pd = (uint8_t)(pdepths[start] - (kinds[start] == WF_TOK_LPAREN ? 1u : 0u));
            const __m512i v_rb = _mm512_set1_epi8((char)WF_TOK_RBRACE);
            const __m512i v_cm = _mm512_set1_epi8((char)WF_TOK_COMMA);
            const __m512i v_bd = _mm512_set1_epi8((char)base_bd);
            const __m512i v_bd_m1 = _mm512_set1_epi8((char)(uint8_t)(base_bd - 1u));
            const __m512i v_pd = _mm512_set1_epi8((char)base_pd);
            for (uint32_t q = start; q < limit; q += 64u)
            {
                const uint32_t rem = limit - q;
                const __mmask64 lm = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                const __m512i vk = _mm512_maskz_loadu_epi8(lm, kinds + q);
                const __m512i vb = _mm512_maskz_loadu_epi8(lm, bdepths + q);
                const __m512i vp = _mm512_maskz_loadu_epi8(lm, pdepths + q);
                const uint64_t m_rb = (uint64_t)_mm512_mask_cmpeq_epi8_mask(lm, vk, v_rb) &
                                      (uint64_t)_mm512_cmpeq_epi8_mask(vb, v_bd_m1);
                const uint64_t m_cm = (uint64_t)_mm512_mask_cmpeq_epi8_mask(lm, vk, v_cm) &
                                      (uint64_t)_mm512_cmpeq_epi8_mask(vb, v_bd) &
                                      (uint64_t)_mm512_cmpeq_epi8_mask(vp, v_pd);
                const uint64_t m = m_rb | m_cm;
                if (m != 0u)
                {
                    result = q + (uint32_t)__builtin_ctzll(m);
                    break;
                }
            }
        }
    }
    return result;
}

// Find matching `}` at target_bd starting at `start` (used to verify end of non-matching compound literals).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_find_rbrace_cold(
    const uint8_t* kinds, const uint8_t* bdepths, uint32_t start, uint32_t limit, uint8_t target_bd)
{
    uint32_t result = limit;
    const __m512i v_rb = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i v_bd = _mm512_set1_epi8((char)target_bd);
    for (uint32_t q = start; q < limit; q += 64u)
    {
        const uint32_t rem = limit - q;
        const __mmask64 lm = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
        const __m512i vk = _mm512_maskz_loadu_epi8(lm, kinds + q);
        const __m512i vb = _mm512_maskz_loadu_epi8(lm, bdepths + q);
        const uint64_t m = (uint64_t)_mm512_mask_cmpeq_epi8_mask(lm, vk, v_rb) &
                           (uint64_t)_mm512_cmpeq_epi8_mask(vb, v_bd);
        if (m != 0u)
        {
            result = q + (uint32_t)__builtin_ctzll(m);
            break;
        }
    }
    return result;
}

// A brace-enclosed scalar initializer that holds more than one value (`{2, 3}` for an `int`) breaks C17 6.7.9p2's
// constraint. clang keeps the first value and discards the rest, so the walk goes on after the scalar's closing brace,
// whose next position this returns, and the following values take the next subobject (#5422). `p` is the token after
// the first value, inside the scalar's braces, where the tile's brace depth counts the scalar's `{`.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_scalar_excess_end_cold(WfEngine* eng, uint32_t p, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t inner_bd = (uint8_t)(tile->brace_depth[p] - (tile->kind[p] == WF_TOK_LBRACE ? 1u : 0u));
    const uint32_t rb = wf_init_find_rbrace_cold(tile->kind, tile->brace_depth, p, limit, (uint8_t)(inner_bd - 1u));
    return rb < limit ? rb + 1u : limit;
}

// The field after `fi` in a positional initializer walk, past `fi`'s union siblings, as both walkers step.
static uint32_t wf_init_field_after_cold(WfEngine* eng, uint32_t fi)
{
    const WfStructField f = eng->struct_fields[fi];
    uint32_t nxt = f.next_field;
    if (!wf_ty_is_bitfield(f.field_type) && wf_type_byte_size_fast(eng, f.field_type) > 0u)
    {
        while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off && !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
        {
            nxt = eng->struct_fields[nxt].next_field;
        }
    }
    return nxt;
}

// The anonymous struct or union member whose fields `wf_flatten_anon_members_cold` copied into the struct `parent_sid`
// from `taken` on, or 0. The member's struct was made inside the parent's body, after it, and the copies were appended
// right after the member's own fields, so its last field is `taken - 1` and the run from `taken` repeats its fields.
static uint32_t wf_init_anon_member_sid_cold(WfEngine* eng, uint32_t parent_sid, uint32_t taken)
{
    uint32_t asid = 0u;
    // The member's last field ends its struct's list, and the parent's run from `taken` repeats it.
    const WfStructField prev = eng->struct_fields[taken - 1u];
    uint32_t rf = prev.next_field == 0u ? taken : 0u;
    while (rf != 0u && (eng->struct_fields[rf].field_id != prev.field_id || eng->struct_fields[rf].field_type != prev.field_type))
    {
        rf = eng->struct_fields[rf].next_field;
    }
    const uint32_t first_c = rf != 0u ? parent_sid + 1u : eng->struct_count + 1u;
    for (uint32_t c = first_c; c <= eng->struct_count && asid == 0u; c += 1u)
    {
        const WfStructInfo* const ci = &eng->structs[c];
        if (ci->first_field != 0u && ci->last_field + 1u == taken)
        {
            const uint32_t abase = eng->struct_fields[taken].byte_off - eng->struct_fields[ci->first_field].byte_off;
            uint32_t pf = taken;
            uint32_t cf = ci->first_field;
            while (cf != 0u && pf != 0u && eng->struct_fields[pf].field_id == eng->struct_fields[cf].field_id &&
                   eng->struct_fields[pf].field_type == eng->struct_fields[cf].field_type &&
                   eng->struct_fields[pf].byte_off == abase + eng->struct_fields[cf].byte_off)
            {
                pf = eng->struct_fields[pf].next_field;
                cf = eng->struct_fields[cf].next_field;
            }
            asid = cf == 0u ? c : 0u;
        }
    }
    return asid;
}

// A brace-enclosed initializer at the position of an anonymous struct or union member initializes the whole member
// (C17 6.7.2.1p13, 6.7.9p17), but the member's fields are flattened into its parent's (wf_flatten_anon_members_cold),
// so the walk's positional target is the member's first field. When the struct frame `fr`'s field just taken for
// `*target_off` and `target_ty` starts such a member, this returns the member's type, moves `*target_off` to the
// member and `fr` past its fields; otherwise it returns 0 and the braces hold a scalar (#5474).
static inline __attribute__((always_inline)) uint32_t wf_init_anon_member_cold(
    WfEngine* eng, WfInitFrame* fr, int32_t* target_off, uint32_t target_ty)
{
    uint32_t result = 0u;
    const uint32_t sid = (fr->ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if (fr->is_struct && sid != 0u && sid <= eng->struct_count)
    {
        // The field taken is the first at this offset and type from which the walk stepped to `fr->cur_fi`; without
        // overlapping fields that is the one linking to `fr->cur_fi`, most often the field just before it.
        const uint32_t rel = (uint32_t)(*target_off - fr->base_off);
        const uint32_t guess = fr->cur_fi != 0u ? fr->cur_fi - 1u : eng->structs[sid].last_field;
        const bool guessed = !eng->structs[sid].has_overlap && eng->struct_fields[guess].next_field == fr->cur_fi &&
                             eng->struct_fields[guess].byte_off == rel && eng->struct_fields[guess].field_type == target_ty;
        uint32_t taken = guessed ? guess : 0u;
        for (uint32_t fi = guessed ? 0u : eng->structs[sid].first_field; fi != 0u && taken == 0u; fi = eng->struct_fields[fi].next_field)
        {
            if (eng->struct_fields[fi].byte_off == rel && eng->struct_fields[fi].field_type == target_ty &&
                wf_init_field_after_cold(eng, fi) == fr->cur_fi)
            {
                taken = fi;
            }
        }
        const uint32_t asid = taken != 0u ? wf_init_anon_member_sid_cold(eng, sid, taken) : 0u;
        if (asid != 0u)
        {
            const uint32_t abase = rel - eng->struct_fields[eng->structs[asid].first_field].byte_off;
            uint32_t nxt = taken;
            for (uint32_t ci = eng->structs[asid].first_field; ci != 0u && nxt != 0u; ci = eng->struct_fields[ci].next_field)
            {
                nxt = eng->struct_fields[nxt].next_field;
            }
            // In a union the member's siblings follow it at the same offset.
            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= abase && !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
            {
                nxt = eng->struct_fields[nxt].next_field;
            }
            fr->cur_fi = nxt;
            *target_off = fr->base_off + (int32_t)abase;
            result = BUSTER_WF_TY_STRUCT | ((asid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
        }
    }
    return result;
}

// A braced scalar whose first value is braced again (`{ { 5, 6 }, 7 }` for an `int`): the outer braces become a
// one-element array of the scalar, so that the walk takes the inner braces as its element, discards the excess values
// at each level, and the outer `}` closes it; clang keeps the innermost first value (C17 6.7.9p11, #5494). This
// returns that array's type, or 0. Bit-fields keep the plain braced-scalar path.
static inline __attribute__((always_inline)) uint32_t wf_init_nested_scalar_ty_cold(WfEngine* eng, uint32_t p, uint32_t target_ty)
{
    const bool aggregate = (target_ty & BUSTER_WF_TY_ARRAY) != 0u ||
                           ((target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
    const bool nested = !aggregate && !wf_ty_is_bitfield(target_ty) && eng->tile->kind[p] == WF_TOK_LBRACE;
    return nested ? wf_make_array_type_cold(eng, target_ty, 1u) : 0u;
}

// wf_init_local_mem_cold's braced element, whose `{` is at `p - 1`, for `st[sp - 1]`'s target: when the braces open
// an anonymous member, this puts its braced frame at `st[sp]` and returns true (#5474).
BUSTER_WF_PRESERVE_COLD
static bool wf_init_anon_frame_local_cold(WfEngine* eng, WfInitFrame* st, uint32_t sp, uint32_t p, int32_t target_off, uint32_t target_ty)
{
    bool pushed = false;
    // A designated element ends its designator with `=` before the `{`, a positional one follows `,` or `{`.
    const uint8_t before = p >= 2u ? eng->tile->kind[p - 2u] : (uint8_t)WF_TOK_COMMA;
    if (sp < 16u && (before == WF_TOK_COMMA || before == WF_TOK_LBRACE))
    {
        int32_t aoff = target_off;
        const uint32_t aty = wf_init_anon_member_cold(eng, &st[sp - 1u], &aoff, target_ty);
        if (aty != 0u)
        {
            st[sp] = wf_make_init_frame_cold(eng, aoff, aty, true);
            pushed = true;
        }
    }
    // A scalar's braces that open no anonymous member may hold a braced first value (#5494).
    const uint32_t nty = !pushed && sp < 16u ? wf_init_nested_scalar_ty_cold(eng, p, target_ty) : 0u;
    if (nty != 0u)
    {
        st[sp] = wf_make_init_frame_cold(eng, target_off, nty, true);
        pushed = true;
    }
    return pushed;
}

// Qword/dword/word/byte-packed local string-array initializer emission (#5275).
// Writes strictly [dst_off, dst_off + ncpy); skips all-zero chunks only when the caller guarantees the slot is still zeroed.
BUSTER_WF_PRESERVE_COLD
static void wf_emit_packed_str_bytes_cold(
    WfEngine* eng, int32_t dst_off, const uint8_t* src, uint32_t ncpy, bool slot_known_zero)
{
    uint32_t ci = 0u;
    while (ci + 8u <= ncpy)
    {
        uint64_t v64 = 0u;
        memcpy(&v64, src + ci, 8u);
        if (v64 != 0u || !slot_known_zero)
        {
            wf_maybe_flush_mops(eng);
            if ((v64 >> 32) == 0u)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)(uint32_t)v64));
            }
            else
            {
                wf_emit_movabs_i64_cold(eng, WF_REG_RAX, v64);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dst_off + (int32_t)ci));
        }
        ci += 8u;
    }
    if (ci + 4u <= ncpy)
    {
        uint32_t v32 = 0u;
        memcpy(&v32, src + ci, 4u);
        if (v32 != 0u || !slot_known_zero)
        {
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)v32));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dst_off + (int32_t)ci));
        }
        ci += 4u;
    }
    if (ci + 2u <= ncpy)
    {
        uint16_t v16 = 0u;
        memcpy(&v16, src + ci, 2u);
        if (v16 != 0u || !slot_known_zero)
        {
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)(uint32_t)v16));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP16, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dst_off + (int32_t)ci));
        }
        ci += 2u;
    }
    if (ci < ncpy)
    {
        const uint8_t v8 = src[ci];
        if (v8 != 0u || !slot_known_zero)
        {
            wf_maybe_flush_mops(eng);
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)(uint32_t)v8));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP8, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, dst_off + (int32_t)ci));
        }
    }
}

// Check that `cur_ty`'s first scalar leaf is reachable without brace-eliding into an empty/unnamed-only struct (#5375).
static inline bool wf_init_zero_safe(WfEngine* eng, uint32_t cur_ty)
{
    bool ok = false;
    for (uint32_t depth = 0u; depth < 16u; depth += 1u)
    {
        if ((cur_ty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            const uint32_t aid = wf_ty_arr_id(cur_ty);
            cur_ty = (aid != 0u && aid <= eng->arr_count) ? eng->arr_info[aid].elem_type : wf_ty_deref(cur_ty);
        }
        else if ((cur_ty & BUSTER_WF_TY_STRUCT) != 0u && (cur_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
        {
            const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (sid == 0u || sid > eng->struct_count)
            {
                break;
            }
            wf_ensure_struct_parsed(eng, sid);
            if (eng->structs[sid].is_vector)
            {
                ok = true;
                break;
            }
            const uint32_t fi = eng->structs[sid].first_field;
            if (fi == 0u)
            {
                break;
            }
            cur_ty = eng->struct_fields[fi].field_type;
        }
        else
        {
            ok = true;
            break;
        }
    }
    return ok;
}

// Recognize `{ 0 }`, `{ 0, }`, `{ 0L }`, `{ 0u }`, `{ '\0' }`, `{ 0.0 }`, `{ (void *)0 }`, `{ ((void *)0) }` after `{`.
static inline bool wf_init_match_simple_zero(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p0, uint32_t limit, uint32_t* out_end)
{
    bool matched = false;
    uint32_t q = 0u;
    if (p0 < limit)
    {
        const uint8_t k0 = kinds[p0];
        if ((k0 == WF_TOK_INT || k0 == WF_TOK_CHAR) && datas[p0] == 0u)
        {
            q = p0 + 1u;
        }
        else if (k0 == WF_TOK_INT64)
        {
            const uint32_t iid = datas[p0];
            if (iid < eng->i64_count && eng->i64_pool[iid] == 0u)
            {
                q = p0 + 1u;
            }
        }
        else if (k0 == WF_TOK_FLOAT)
        {
            const uint32_t fid = datas[p0];
            if (fid < eng->f64_count &&
                (eng->f64_is_f32[fid] != 0u ? ((uint32_t)eng->f64_pool[fid] == 0u) : (eng->f64_pool[fid] == 0u)))
            {
                q = p0 + 1u;
            }
        }
        else if (k0 == WF_TOK_LPAREN)
        {
            if (p0 + 5u <= limit && kinds[p0 + 1u] == WF_TOK_KW_VOID && kinds[p0 + 2u] == WF_TOK_STAR &&
                kinds[p0 + 3u] == WF_TOK_RPAREN && kinds[p0 + 4u] == WF_TOK_INT && datas[p0 + 4u] == 0u)
            {
                q = p0 + 5u;
            }
            else if (p0 + 7u <= limit && kinds[p0 + 1u] == WF_TOK_LPAREN && kinds[p0 + 2u] == WF_TOK_KW_VOID &&
                     kinds[p0 + 3u] == WF_TOK_STAR && kinds[p0 + 4u] == WF_TOK_RPAREN &&
                     kinds[p0 + 5u] == WF_TOK_INT && datas[p0 + 5u] == 0u && kinds[p0 + 6u] == WF_TOK_RPAREN)
            {
                q = p0 + 7u;
            }
        }
        if (q != 0u)
        {
            if (q < limit && kinds[q] == WF_TOK_COMMA)
            {
                q += 1u;
            }
            if (q < limit && kinds[q] == WF_TOK_RBRACE)
            {
                *out_end = q + 1u;
                matched = true;
            }
        }
    }
    return matched;
}

// Walk zero or more postfix `.field`, `->field`, or `[index]` steps on `*cur_ty_io` within [cur, end).
// Returns false on any unresolvable member/subscript; stops cleanly on any non-postfix token for caller end-check.
BUSTER_WF_PRESERVE_COLD
static bool wf_init_walk_postfix(
    WfEngine* eng, const uint8_t* kinds, const uint8_t* bdepths, const uint32_t* datas,
    uint32_t cur, uint32_t end, uint32_t* cur_ty_io, bool* pending_addr_io, uint32_t* cur_out)
{
    bool ok = true;
    uint32_t cur_ty = *cur_ty_io;
    bool pending_addr = *pending_addr_io;
    while (ok && cur < end)
    {
        const uint8_t ck = kinds[cur];
        if ((ck == WF_TOK_DOT || ck == WF_TOK_ARROW) && cur + 1u < end && kinds[cur + 1u] == WF_TOK_IDENT)
        {
            if (ck == WF_TOK_ARROW)
            {
                if (pending_addr)
                {
                    pending_addr = false;
                }
                else
                {
                    cur_ty = wf_ty_deref_ext(eng, cur_ty);
                }
            }
            else if (pending_addr)
            {
                ok = false;
                break;
            }
            if ((cur_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != BUSTER_WF_TY_STRUCT)
            {
                ok = false;
                break;
            }
            const uint32_t sid = (cur_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            WfVal mv = wf_member_lookup(eng, sid, datas[cur + 1u]);
            if (BUSTER_UNLIKELY(wf_val_type(mv) == 0u))
            {
                wf_ensure_struct_parsed(eng, sid);
                mv = wf_member_lookup(eng, sid, datas[cur + 1u]);
            }
            if (wf_val_type(mv) == 0u)
            {
                ok = false;
                break;
            }
            cur_ty = wf_ty_strip_bitfield(wf_val_type(mv));
            cur += 2u;
        }
        else if (ck == WF_TOK_LBRACKET)
        {
            uint32_t bd = 1u;
            uint32_t q = cur + 1u;
            while (q < end && bd > 0u)
            {
                const uint8_t qk = kinds[q];
                if (qk == WF_TOK_LBRACKET)
                {
                    bd += 1u;
                }
                else if (qk == WF_TOK_RBRACKET)
                {
                    bd -= 1u;
                }
                q += 1u;
            }
            if (bd != 0u || bdepths[q - 1u] != bdepths[cur])
            {
                ok = false;
                break;
            }
            if (pending_addr)
            {
                pending_addr = false;
            }
            else if ((cur_ty & BUSTER_WF_TY_ARRAY) != 0u || (cur_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
            {
                cur_ty = wf_ty_deref_ext(eng, cur_ty);
            }
            else
            {
                ok = false;
                break;
            }
            cur = q;
        }
        else
        {
            break;
        }
    }
    *cur_ty_io = cur_ty;
    *pending_addr_io = pending_addr;
    *cur_out = cur;
    return ok;
}

// Fast exact pre-check before wf_infer_expr_type_cold for brace-elision struct-type probing (#5275):
// resolves literals, identifiers, direct calls `fn(...)`, parenthesized/address-of/deref primaries
// `(expr)` / `(&x->a->b)` / `(*p)` and arbitrary `.field` / `->field` / `[idx]` postfix chains in O(chain)
// without token-span scanning, falling back to wf_infer_expr_type_cold for any remaining expression.
// When returning true, `*out_pe` is set to the exact end token index of the element expression (> p).
BUSTER_WF_PRESERVE_COLD
static bool wf_init_is_matching_struct_expr_cold(
    WfEngine* eng, uint32_t p, uint32_t limit, uint32_t target_ty, uint32_t* out_pe)
{
    bool is_struct_expr = false;
    uint32_t pe_known = 0u;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t target_sid = target_ty & BUSTER_WF_TY_SID_MASK;

    const uint8_t kp = kinds[p];
    const uint8_t kp1 = (p + 1u < limit) ? kinds[p + 1u] : WF_TOK_EOF;
    const bool end1 = (kp1 == WF_TOK_COMMA || kp1 == WF_TOK_RBRACE || kp1 == WF_TOK_EOF);

    bool resolved = false;
    if (end1)
    {
        if (kp == WF_TOK_INT || kp == WF_TOK_CHAR || kp == WF_TOK_INT64 || kp == WF_TOK_FLOAT || kp == WF_TOK_STR)
        {
            resolved = true;
        }
        else if (kp == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[p]];
            const uint8_t sk = wf_bind_sym_kind(b);
            if (sk != WF_SYM_NONE && sk != WF_SYM_FUNC && sk != WF_SYM_TYPEDEF)
            {
                const uint32_t ety = wf_val_type(b);
                if ((ety & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                    (ety & BUSTER_WF_TY_SID_MASK) == target_sid)
                {
                    is_struct_expr = true;
                    pe_known = p + 1u;
                }
                resolved = true;
            }
        }
    }
    else if ((kp == WF_TOK_MINUS || kp == WF_TOK_PLUS || kp == WF_TOK_BITNOT || kp == WF_TOK_LNOT) &&
             (kp1 == WF_TOK_INT || kp1 == WF_TOK_INT64 || kp1 == WF_TOK_FLOAT || kp1 == WF_TOK_CHAR) &&
             (p + 2u >= limit || kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RBRACE))
    {
        resolved = true;
    }
    else
    {
        uint32_t cur = p;
        uint32_t cur_ty = 0u;
        bool pending_addr = false;
        bool outer_deref = false;
        bool chain_ok = false;

        if (kp == WF_TOK_STAR && p + 1u < limit)
        {
            outer_deref = true;
            cur = p + 1u;
        }

        const uint8_t bk = kinds[cur];
        if (bk == WF_TOK_IDENT)
        {
            const WfBind b = eng->binds[datas[cur]];
            const uint8_t sk = wf_bind_sym_kind(b);
            if (cur + 1u < limit && kinds[cur + 1u] == WF_TOK_LPAREN)
            {
                if (sk == WF_SYM_FUNC && pdepths[cur + 1u] > pdepths[cur])
                {
                    const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, pdepths, cur + 2u, limit, pdepths[cur + 1u]);
                    if (rp < limit && bdepths[rp] == bdepths[cur])
                    {
                        cur_ty = wf_val_type(b);
                        cur = rp + 1u;
                        chain_ok = true;
                    }
                }
            }
            else if (sk != WF_SYM_NONE && sk != WF_SYM_FUNC && sk != WF_SYM_TYPEDEF)
            {
                cur_ty = wf_val_type(b);
                cur += 1u;
                chain_ok = true;
            }
        }
        else if (bk == WF_TOK_LPAREN && cur + 1u < limit && kinds[cur + 1u] != WF_TOK_LBRACE && pdepths[cur] > 0u)
        {
            const uint32_t outer_rp = wf_find_rparen_depth(tile->rparen_mask, pdepths, cur + 1u, limit, pdepths[cur]);
            if (outer_rp < limit && bdepths[outer_rp] == bdepths[cur])
            {
                uint32_t fs = cur + 1u;
                uint32_t fe = outer_rp;
                while (fs + 2u < fe && kinds[fs] == WF_TOK_LPAREN && kinds[fe - 1u] == WF_TOK_RPAREN &&
                       kinds[fs + 1u] != WF_TOK_LBRACE && pdepths[fs] > 0u &&
                       wf_find_rparen_depth(tile->rparen_mask, pdepths, fs + 1u, fe, pdepths[fs]) == fe - 1u)
                {
                    fs += 1u;
                    fe -= 1u;
                }
                if (fs < fe)
                {
                    bool in_addr = false;
                    bool in_deref = false;
                    if (kinds[fs] == WF_TOK_AMP)
                    {
                        in_addr = true;
                        fs += 1u;
                    }
                    else if (kinds[fs] == WF_TOK_STAR)
                    {
                        in_deref = true;
                        fs += 1u;
                    }
                    if (fs < fe)
                    {
                        const uint8_t fk = kinds[fs];
                        if (!in_addr && !in_deref && !outer_deref && fs + 1u == fe &&
                            (fk == WF_TOK_INT || fk == WF_TOK_CHAR || fk == WF_TOK_INT64 || fk == WF_TOK_FLOAT || fk == WF_TOK_STR) &&
                            (outer_rp + 1u >= limit || kinds[outer_rp + 1u] == WF_TOK_COMMA || kinds[outer_rp + 1u] == WF_TOK_RBRACE))
                        {
                            resolved = true;
                        }
                        else if (fk == WF_TOK_IDENT)
                        {
                            uint32_t ic = fs;
                            bool in_ok = false;
                            const WfBind b = eng->binds[datas[fs]];
                            const uint8_t sk = wf_bind_sym_kind(b);
                            if (fs + 1u < fe && kinds[fs + 1u] == WF_TOK_LPAREN)
                            {
                                if (sk == WF_SYM_FUNC && pdepths[fs + 1u] > pdepths[fs])
                                {
                                    const uint32_t rp = wf_find_rparen_depth(tile->rparen_mask, pdepths, fs + 2u, fe, pdepths[fs + 1u]);
                                    if (rp < fe && bdepths[rp] == bdepths[fs])
                                    {
                                        cur_ty = wf_val_type(b);
                                        ic = rp + 1u;
                                        in_ok = true;
                                    }
                                }
                            }
                            else if (sk != WF_SYM_NONE && sk != WF_SYM_FUNC && sk != WF_SYM_TYPEDEF)
                            {
                                cur_ty = wf_val_type(b);
                                ic = fs + 1u;
                                in_ok = true;
                            }
                            if (in_ok && cur_ty != 0u)
                            {
                                bool in_pa = false;
                                if (wf_init_walk_postfix(eng, kinds, bdepths, datas, ic, fe, &cur_ty, &in_pa, &ic) &&
                                    ic == fe && cur_ty != 0u)
                                {
                                    if (in_addr)
                                    {
                                        pending_addr = true;
                                        chain_ok = true;
                                    }
                                    else if (in_deref)
                                    {
                                        if ((cur_ty & BUSTER_WF_TY_ARRAY) != 0u || (cur_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
                                        {
                                            cur_ty = wf_ty_deref_ext(eng, cur_ty);
                                            chain_ok = (cur_ty != 0u);
                                        }
                                    }
                                    else
                                    {
                                        chain_ok = true;
                                    }
                                    if (chain_ok)
                                    {
                                        cur = outer_rp + 1u;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (chain_ok && cur_ty != 0u &&
            wf_init_walk_postfix(eng, kinds, bdepths, datas, cur, limit, &cur_ty, &pending_addr, &cur) &&
            (cur >= limit || kinds[cur] == WF_TOK_COMMA || kinds[cur] == WF_TOK_RBRACE))
        {
            if (outer_deref)
            {
                if (pending_addr)
                {
                    pending_addr = false;
                }
                else if ((cur_ty & BUSTER_WF_TY_ARRAY) != 0u || (cur_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
                {
                    cur_ty = wf_ty_deref_ext(eng, cur_ty);
                }
                else
                {
                    cur_ty = 0u;
                }
            }
            if (cur_ty != 0u)
            {
                pe_known = cur;
                if (!pending_addr &&
                    (cur_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                    (cur_ty & BUSTER_WF_TY_SID_MASK) == target_sid)
                {
                    is_struct_expr = true;
                }
                resolved = true;
            }
        }
    }

    if (!resolved)
    {
        const uint32_t pe = (pe_known != 0u) ? pe_known : wf_init_find_elem_end_cold(kinds, bdepths, pdepths, p, limit);
        const uint32_t ety = wf_infer_expr_type_cold(eng, p, pe, NULL);
        if ((ety & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
            (ety & BUSTER_WF_TY_SID_MASK) == target_sid)
        {
            is_struct_expr = true;
            pe_known = pe;
        }
    }

    *out_pe = pe_known;
    return is_struct_expr;
}

// The field brace elision moves to after `fi`: the next one, past the other members of a union that share its offset.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_next_field_cold(WfEngine* eng, uint32_t fi)
{
    const WfStructField f = eng->struct_fields[fi];
    uint32_t nxt = f.next_field;
    if (!wf_ty_is_bitfield(f.field_type) && wf_type_byte_size(eng, f.field_type) > 0u)
    {
        while (nxt != 0u && eng->struct_fields[nxt].byte_off <= f.byte_off && !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
        {
            nxt = eng->struct_fields[nxt].next_field;
        }
    }
    return nxt;
}

// The end of the initializer item at `p`: the comma or `}` that ends it at its own nesting level.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_skip_item_cold(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t depth = 0u;
    while (p < limit && (depth != 0u || (kinds[p] != WF_TOK_COMMA && kinds[p] != WF_TOK_RBRACE)))
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_LBRACE || k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET)
        {
            depth += 1u;
        }
        else if ((k == WF_TOK_RBRACE || k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET) && depth != 0u)
        {
            depth -= 1u;
        }
        p += 1u;
    }
    return p;
}

// Element count of an unsized array whose elements are aggregates, from the brace-enclosed initializer at
// `lbrace_pos` (#5376). Brace elision gives an element as many values as it has scalar members, so the count follows
// the element type as the initializer walk does (C17 6.7.9p20): a dry run of the walk's frames that emits nothing.
// A designator applies to the object of the innermost brace, after any frames that brace elision opened; a
// brace-enclosed list, a string for a character array or an expression of the member's struct type takes one member
// whole; each value of a packed byte run is one scalar.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_init_elems_cold(WfEngine* eng, uint32_t elem_ty, uint32_t lbrace_pos, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    WfInitFrame st[16];
    uint32_t sp = 1u;
    memset(&st[0], 0, sizeof(st[0]));
    st[0].ty = elem_ty;
    st[0].is_array = true;
    st[0].elem_ty = elem_ty;
    st[0].has_brace = true;
    uint32_t max_cnt = 0u;
    uint32_t raw_left = 0u;
    uint32_t p = lbrace_pos + 1u;
    while (sp > 0u && p < limit && !eng->failed)
    {
        WfInitFrame* fr = &st[sp - 1u];
        const uint8_t k = kinds[p];
        const bool full = (fr->is_array && fr->count != 0u && fr->idx >= fr->count) || (fr->is_struct && fr->cur_fi == 0u);
        if (raw_left == 0u && k == WF_TOK_RBRACE)
        {
            if (fr->has_brace)
            {
                p += 1u;
            }
            sp -= 1u;
            if (sp > 0u && p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
        }
        else if (!fr->has_brace && full)
        {
            sp -= 1u;
        }
        else if (raw_left == 0u && k == WF_TOK_RAW_BYTES)
        {
            // A compact run includes the comma after its last element.
            raw_left = eng->raw_bytes[datas[p]].length;
            p += 1u;
        }
        else
        {
            uint32_t target_ty = 0u;
            bool have_target = true;
            if (raw_left == 0u && (k == WF_TOK_DOT || k == WF_TOK_LBRACKET))
            {
                while (sp > 1u && !st[sp - 1u].has_brace)
                {
                    sp -= 1u;
                }
                fr = &st[sp - 1u];
                bool first_des = true;
                while (have_target && p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
                {
                    if (!first_des)
                    {
                        // A later designator selects inside the member the previous one chose; brace elision opens it.
                        if (sp < 16u && ((target_ty & BUSTER_WF_TY_ARRAY) != 0u ||
                                         ((target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u)))
                        {
                            st[sp] = wf_make_init_frame_cold(eng, 0, target_ty, false);
                            sp += 1u;
                            fr = &st[sp - 1u];
                        }
                        else
                        {
                            have_target = false;
                        }
                    }
                    if (have_target && kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT && fr->is_struct)
                    {
                        const uint32_t sid = (fr->ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                        uint32_t fi = 0u;
                        const WfVal mf = wf_member_lookup_fi(eng, sid, datas[p + 1u], &fi);
                        target_ty = wf_val_type(mf);
                        fr->cur_fi = fi != 0u ? wf_count_next_field_cold(eng, fi) : 0u;
                        p += 2u;
                    }
                    else if (have_target && kinds[p] == WF_TOK_LBRACKET && fr->is_array)
                    {
                        p += 1u;
                        const int64_t di = wf_eval_const_expr_cold(eng, p, limit, &p);
                        int64_t di_hi = di;
                        if (p + 2u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
                        {
                            p += 3u;
                            di_hi = wf_eval_const_expr_cold(eng, p, limit, &p);
                        }
                        if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        const uint32_t idx_v = di >= 0 ? (uint32_t)di : 0u;
                        fr->idx = (di_hi >= di ? (uint32_t)di_hi : idx_v) + 1u;
                        target_ty = fr->elem_ty;
                    }
                    else
                    {
                        have_target = false;
                    }
                    first_des = false;
                }
                if (p < limit && kinds[p] == WF_TOK_ASSIGN)
                {
                    p += 1u;
                }
            }
            else if (full)
            {
                // Excess values in a brace-enclosed list take no member.
                have_target = false;
            }
            else if (fr->is_array)
            {
                target_ty = fr->elem_ty;
                fr->idx += 1u;
            }
            else
            {
                target_ty = eng->struct_fields[fr->cur_fi].field_type;
                fr->cur_fi = wf_count_next_field_cold(eng, fr->cur_fi);
            }
            const bool sub_arr = have_target && (target_ty & BUSTER_WF_TY_ARRAY) != 0u;
            const bool sub_st = have_target && !sub_arr && (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
            const bool sub_agg = (sub_arr || sub_st) && sp < 16u;
            uint32_t pe = 0u;
            if (raw_left != 0u)
            {
                if (sub_agg)
                {
                    st[sp] = wf_make_init_frame_cold(eng, 0, target_ty, false);
                    sp = wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
                }
                else
                {
                    raw_left -= 1u;
                }
            }
            else if (kinds[p] == WF_TOK_LBRACE && sub_agg)
            {
                st[sp] = wf_make_init_frame_cold(eng, 0, target_ty, true);
                sp += 1u;
                p += 1u;
            }
            else if (sub_agg && kinds[p] != WF_TOK_LBRACE &&
                     !(sub_arr && kinds[p] == WF_TOK_STR && wf_type_byte_size(eng, wf_ty_deref_ext(eng, target_ty)) <= 4u) &&
                     !(sub_st && wf_init_is_matching_struct_expr_cold(eng, p, limit, target_ty, &pe)))
            {
                // Brace elision: the member's own members take this value and the ones after it.
                st[sp] = wf_make_init_frame_cold(eng, 0, target_ty, false);
                sp = wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
            }
            else
            {
                p = wf_count_skip_item_cold(kinds, p, limit);
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
            }
        }
        if (st[0].idx > max_cnt)
        {
            max_cnt = st[0].idx;
        }
    }
    return max_cnt > 0u ? max_cnt : 1u;
}

// Element count of an unsized array of `elem_ty` from its brace-enclosed initializer at `lbrace_pos`.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_count_unsized_elems_cold(WfEngine* eng, uint32_t elem_ty, uint32_t lbrace_pos, uint32_t limit)
{
    return wf_ty_is_elided_aggregate(elem_ty) ? wf_count_init_elems_cold(eng, elem_ty, lbrace_pos, limit) : wf_count_brace_elems_cold(eng, lbrace_pos, limit);
}

// Unified iterative C17 local initializer (nested braces, brace elision, chained designators, strings, bitfields, FP, _Bool, struct copy).
// Both callers (wf_expr_compound_lit_cold and local decl lowering) pre-zero the entire stack slot via wf_emit_zero_slot_cold.
BUSTER_WF_PRESERVE_COLD
static void wf_init_local_mem_cold(WfEngine* eng, int32_t base_slot, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;

    if (p < limit)
    {
        if (kinds[p] != WF_TOK_LBRACE)
        {
            // Direct non-brace char/wchar_t array string init `char s[N] = "hello";` or `wchar_t s[] = L"...";`
            if ((ty & BUSTER_WF_TY_ARRAY) != 0u && kinds[p] == WF_TOK_STR)
            {
                const uint32_t esz = wf_type_byte_size(eng, wf_ty_deref_ext(eng, ty));
                // A wide literal's elements come as their code units' bytes (#5345), stored as a narrow one's.
                if (esz == 1u || esz == 2u || esz == 4u)
                {
                    const uint32_t total = wf_type_byte_size(eng, ty);
                    uint8_t tmp[4096];
                    const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, total < sizeof(tmp) ? total : (uint32_t)sizeof(tmp));
                    const uint32_t ncpy = ulen < total ? ulen : total;
                    wf_emit_packed_str_bytes_cold(eng, base_slot, tmp, ncpy, true);
                    *pos_io = p;
                    done = true;
                }
            }
            if (!done)
            {
                *pos_io = p;
            }
        }
        else
        {
            // Fast path 1 (#5275): `{}` or `{ 0 }` / `{ 0L }` / `{ 0u }` / `{ '\0' }` / `{ 0.0 }` / `{ NULL }`
            // on a freshly zeroed stack slot skips WfInitFrame setup, descent, and redundant zero store completely.
            const uint32_t p0 = p + 1u;
            uint32_t zero_end = 0u;
            if (p0 < limit && kinds[p0] == WF_TOK_RBRACE)
            {
                *pos_io = p0 + 1u;
                done = true;
            }
            else if (wf_init_match_simple_zero(eng, kinds, datas, p0, limit, &zero_end) && wf_init_zero_safe(eng, ty))
            {
                *pos_io = zero_end;
                done = true;
            }
            else if ((ty & BUSTER_WF_TY_ARRAY) != 0u && p0 < limit && kinds[p0] == WF_TOK_STR)
            {
                // C17 6.7.9p14: top-level braced string literal initializing char/wchar_t array `char s[N] = { "abc" };`.
                uint32_t sp_end = p0;
                while (sp_end < limit && kinds[sp_end] == WF_TOK_STR)
                {
                    sp_end += 1u;
                }
                uint32_t rb_pos = sp_end;
                if (rb_pos < limit && kinds[rb_pos] == WF_TOK_COMMA)
                {
                    rb_pos += 1u;
                }
                if (rb_pos < limit && kinds[rb_pos] == WF_TOK_RBRACE)
                {
                    const uint32_t esz = wf_type_byte_size(eng, wf_ty_deref_ext(eng, ty));
                    if (esz == 1u || esz == 2u || esz == 4u)
                    {
                        const uint32_t total = wf_type_byte_size(eng, ty);
                        uint8_t tmp[4096];
                        uint32_t sp_cur = p0;
                        const uint32_t ulen = wf_unescape_adj_str_cold(eng, &sp_cur, sp_end, tmp, total < sizeof(tmp) ? total : (uint32_t)sizeof(tmp));
                        const uint32_t ncpy = ulen < total ? ulen : total;
                        wf_emit_packed_str_bytes_cold(eng, base_slot, tmp, ncpy, true);
                        *pos_io = rb_pos + 1u;
                        done = true;
                    }
                }
            }

            if (!done)
            {
                p += 1u; // consume outer `{`
                bool flat_done = false;
                bool has_last_fi = false;
                uint32_t last_fi = 0u;
                uint32_t flat_sid = 0u;

                // Fast path 2 (#5275): flat single-level designated struct initializer `{ .a = v1, .b = v2 }`.
                // Bails cleanly into the general WfInitFrame loop on nested designators, arrays, bitfields,
                // compound literals, braced sub-initializers, or positional items without re-evaluating prior fields.
                if ((ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == BUSTER_WF_TY_STRUCT &&
                    p + 2u < limit && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_IDENT && kinds[p + 2u] == WF_TOK_ASSIGN)
                {
                    flat_sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    wf_ensure_struct_parsed(eng, flat_sid);
                    if (flat_sid > 0u && flat_sid <= eng->struct_count && !eng->structs[flat_sid].is_vector)
                    {
                        while (p < limit)
                        {
                            if (kinds[p] == WF_TOK_RBRACE)
                            {
                                p += 1u;
                                flat_done = true;
                                break;
                            }
                            if (p + 3u >= limit || kinds[p] != WF_TOK_DOT || kinds[p + 1u] != WF_TOK_IDENT || kinds[p + 2u] != WF_TOK_ASSIGN)
                            {
                                break;
                            }
                            uint32_t fi = 0u;
                            const WfVal mf = wf_member_lookup_fi(eng, flat_sid, datas[p + 1u], &fi);
                            if (fi == 0u)
                            {
                                break;
                            }
                            const int32_t target_off = base_slot + wf_val_disp(mf);
                            const uint32_t target_ty = wf_val_type(mf);
                            const uint32_t val_p = p + 3u;
                            const uint8_t vk = kinds[val_p];
                            if (vk == WF_TOK_LBRACE || vk == WF_TOK_RBRACE || vk == WF_TOK_RAW_BYTES)
                            {
                                break;
                            }
                            const bool t_is_arr = (target_ty & BUSTER_WF_TY_ARRAY) != 0u;
                            const bool t_is_st = !t_is_arr && (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
                            if (t_is_arr || wf_ty_is_bitfield(target_ty) || wf_ty_is_ldouble(target_ty) || wf_ty_is_i128(target_ty))
                            {
                                break;
                            }
                            if (t_is_st)
                            {
                                // Defer potential compound literals `(T){...}` / `((T){...})` to the general loop for in-place init.
                                if (vk == WF_TOK_LPAREN && val_p + 1u < limit &&
                                    (kinds[val_p + 1u] == WF_TOK_LPAREN || wf_can_start_type(eng, kinds[val_p + 1u], datas[val_p + 1u])))
                                {
                                    break;
                                }
                                uint32_t val_e = 0u;
                                if (!wf_init_is_matching_struct_expr_cold(eng, val_p, limit, target_ty, &val_e) || val_e <= val_p)
                                {
                                    break;
                                }
                                wf_maybe_flush_mops(eng);
                                const WfVal iv = wf_lower_expr_slice(eng, val_p, val_e, WF_REG_RAX);
                                const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                                const uint32_t st_bsz = wf_type_byte_size(eng, target_ty);
                                wf_maybe_flush_mops(eng);
                                wf_emit_rep_movsb_cold(eng, WF_REG_RBP, target_off, sbase, wf_val_disp(iv), st_bsz);
                                p = val_e;
                            }
                            else
                            {
                                uint32_t val_e;
                                if ((uint8_t)(vk - 1u) < 6u && val_p + 1u < limit &&
                                    (kinds[val_p + 1u] == WF_TOK_COMMA || kinds[val_p + 1u] == WF_TOK_RBRACE))
                                {
                                    val_e = val_p + 1u;
                                }
                                else
                                {
                                    val_e = wf_init_find_elem_end_cold(kinds, bdepths, pdepths, val_p, limit);
                                }
                                if (val_e <= val_p)
                                {
                                    break;
                                }
                                wf_maybe_flush_mops(eng);
                                WfVal iv = wf_lower_expr_slice(eng, val_p, val_e, WF_REG_RAX);
                                if (wf_ty_is_float(target_ty) || wf_ty_is_float(wf_val_type(iv)) ||
                                    wf_ty_is_ldouble(wf_val_type(iv)) || wf_ty_is_bool(target_ty) ||
                                    wf_ty_is_i128(wf_val_type(iv)) ||
                                    (wf_ty_size_log2(target_ty) == 3u && wf_ty_size_log2(wf_val_type(iv)) < 3u))
                                {
                                    iv = wf_emit_cast_cold(eng, iv, target_ty, WF_REG_RAX);
                                }
                                wf_emit_load_lval(eng, iv, WF_REG_RAX);
                                uint32_t st_sz = 2u;
                                const uint32_t st_op = wf_store_op_for_type(target_ty, &st_sz);
                                wf_maybe_flush_mops(eng);
                                wf_emit_mop_fast(eng, wf_mop_pack(st_op, st_sz, WF_REG_RAX, WF_REG_RBP, 0u, 0u, target_off));
                                p = val_e;
                            }
                            if (p < limit && kinds[p] == WF_TOK_COMMA)
                            {
                                p += 1u;
                            }
                            last_fi = fi;
                            has_last_fi = true;
                        }
                    }
                }

                if (!flat_done)
                {
                    WfInitFrame st[16];
                    uint32_t sp = 1u;
                    st[0] = wf_make_init_frame_cold(eng, base_slot, ty, true);
                    if (has_last_fi && st[0].is_struct && flat_sid <= eng->struct_count)
                    {
                        uint32_t nxt = eng->struct_fields[last_fi].next_field;
                        if (BUSTER_UNLIKELY(eng->structs[flat_sid].has_overlap &&
                                             !wf_ty_is_bitfield(eng->struct_fields[last_fi].field_type) &&
                                             wf_type_byte_size(eng, eng->struct_fields[last_fi].field_type) > 0u))
                        {
                            const uint32_t cur_bo = eng->struct_fields[last_fi].byte_off;
                            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= cur_bo &&
                                   !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                            {
                                nxt = eng->struct_fields[nxt].next_field;
                            }
                        }
                        st[0].cur_fi = nxt;
                    }

                    while (sp > 0u && p < limit)
                    {
                        WfInitFrame* const fr = &st[sp - 1u];
                        if (kinds[p] == WF_TOK_RBRACE)
                        {
                            if (fr->has_brace)
                            {
                                p += 1u;
                                for (uint8_t rp = 0u; rp < fr->trailing_rparen && p < limit && kinds[p] == WF_TOK_RPAREN; rp += 1u)
                                {
                                    p += 1u;
                                }
                            }
                            sp -= 1u;
                            if (sp > 0u && p < limit && kinds[p] == WF_TOK_COMMA)
                            {
                                p += 1u;
                            }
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
                        if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_RAW_BYTES))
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
                                    if (cfr->count != 0u && cfr->idx >= cfr->count)
                                    {
                                        break;
                                    }
                                    toff = cfr->base_off + (int32_t)(cfr->idx * cfr->stride);
                                    tty = cfr->elem_ty;
                                    cfr->idx += 1u;
                                }
                                else if (cfr->is_struct)
                                {
                                    if (cfr->cur_fi == 0u)
                                    {
                                        break;
                                    }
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
                                    st[sp] = wf_make_init_frame_cold(eng, toff, tty, false);
                                    sp = wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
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
                            if (!fr->has_brace)
                            {
                                // A designator names a member of the innermost brace-enclosed object, so the frames
                                // brace elision opened inside it end here (C17 6.7.9p17).
                                sp -= 1u;
                                continue;
                            }
                            bool first_des = true;
                            bool des_frame = true;
                            WfInitFrame* dfr = fr;
                            while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
                            {
                                if (!first_des)
                                {
                                    // A later designator selects inside the member the one before it chose. Brace elision opens that member, so
                                    // the values after this one go on inside it (C17 6.7.9p17).
                                    des_frame = sp < 16u && ((target_ty & BUSTER_WF_TY_ARRAY) != 0u ||
                                                             ((target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u));
                                    if (des_frame)
                                    {
                                        st[sp] = wf_make_init_frame_cold(eng, target_off, target_ty, false);
                                        dfr = &st[sp];
                                        sp += 1u;
                                    }
                                }
                                if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                                    (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                                {
                                    const uint32_t sid = (target_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                                    const uint32_t fid = datas[p + 1u];
                                    uint32_t fi = 0u;
                                    const WfVal mf = wf_member_lookup_fi(eng, sid, fid, &fi);
                                    target_off += wf_val_disp(mf);
                                    target_ty = wf_val_type(mf);
                                    if (des_frame && dfr->is_struct && sid <= eng->struct_count)
                                    {
                                        uint32_t nxt = fi != 0u ? eng->struct_fields[fi].next_field : 0u;
                                        if (BUSTER_UNLIKELY(fi != 0u && eng->structs[sid].has_overlap &&
                                                             !wf_ty_is_bitfield(eng->struct_fields[fi].field_type) &&
                                                             wf_type_byte_size(eng, eng->struct_fields[fi].field_type) > 0u))
                                        {
                                            const uint32_t cur_bo = eng->struct_fields[fi].byte_off;
                                            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= cur_bo &&
                                                   !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                                            {
                                                nxt = eng->struct_fields[nxt].next_field;
                                            }
                                        }
                                        dfr->cur_fi = nxt;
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
                                    if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                                    {
                                        p += 1u;
                                    }
                                    const uint32_t idx_v = di >= 0 ? (uint32_t)di : 0u;
                                    const uint32_t idx_hi = di_hi >= di ? (uint32_t)di_hi : idx_v;
                                    const uint32_t ety = wf_ty_deref_ext(eng, target_ty);
                                    const uint32_t estr = wf_type_byte_size(eng, ety);
                                    target_off += (int32_t)(idx_v * estr);
                                    target_ty = ety;
                                    range_cnt = (idx_hi - idx_v) + 1u;
                                    range_stride = estr;
                                    if (des_frame && dfr->is_array)
                                    {
                                        dfr->idx = idx_hi + 1u;
                                    }
                                }
                                else
                                {
                                    break;
                                }
                                first_des = false;
                            }
                            if (p < limit && kinds[p] == WF_TOK_ASSIGN)
                            {
                                p += 1u;
                            }
                        }
                        else if (fr->is_array)
                        {
                            if (BUSTER_UNLIKELY(fr->count != 0u && fr->idx >= fr->count))
                            {
                                // Excess initializer element inside a braced array: skip it, as clang does, instead of
                                // storing it past the array's end (#5494).
                                p = wf_init_find_elem_end_cold(kinds, bdepths, pdepths, p, limit);
                                if (p < limit && kinds[p] == WF_TOK_COMMA)
                                {
                                    p += 1u;
                                }
                                if (p == op)
                                {
                                    p += 1u;
                                }
                                continue;
                            }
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
                                p = wf_init_find_elem_end_cold(kinds, bdepths, pdepths, p, limit);
                                if (p < limit && kinds[p] == WF_TOK_COMMA)
                                {
                                    p += 1u;
                                }
                                if (p == op)
                                {
                                    p += 1u;
                                }
                                continue;
                            }
                        }

                        const bool t_is_arr = (target_ty & BUSTER_WF_TY_ARRAY) != 0u;
                        const bool t_is_st = !t_is_arr && (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u;

                        // String literal initializing char/wchar_t array (bare `"abc"` or `{"abc"}`):
                        const uint32_t str_esz = t_is_arr ? wf_type_byte_size(eng, wf_ty_deref_ext(eng, target_ty)) : 0u;
                        if (t_is_arr && (str_esz == 1u || str_esz == 2u || str_esz == 4u) &&
                            (kinds[p] == WF_TOK_STR || (kinds[p] == WF_TOK_LBRACE && p + 1u < limit && kinds[p + 1u] == WF_TOK_STR)))
                        {
                            const bool wrapped = (kinds[p] == WF_TOK_LBRACE);
                            if (wrapped)
                            {
                                p += 1u;
                            }
                            const uint32_t total = wf_type_byte_size(eng, target_ty);
                            uint8_t tmp[4096];
                            // A wide literal's elements come as their code units' bytes (#5345).
                            const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, tmp, total < sizeof(tmp) ? total : (uint32_t)sizeof(tmp));
                            const uint32_t ncpy = ulen < total ? ulen : total;
                            wf_emit_packed_str_bytes_cold(eng, target_off, tmp, ncpy, false);
                            if (wrapped && p < limit && kinds[p] == WF_TOK_RBRACE)
                            {
                                p += 1u;
                            }
                            if (p < limit && kinds[p] == WF_TOK_COMMA)
                            {
                                p += 1u;
                            }
                            continue;
                        }

                        uint32_t pe_known = 0u;
                        // Nested aggregate/array with `{`, compound literal `((Type){...})`, struct-expr, or brace elision:
                        if ((t_is_arr || t_is_st) && sp < 16u)
                        {
                            if (kinds[p] == WF_TOK_LBRACE)
                            {
                                // Unless the braces open an anonymous member whose first field is this aggregate (#5480).
                                if (BUSTER_UNLIKELY(fr->is_struct) && wf_init_anon_frame_local_cold(eng, st, sp, p + 1u, target_off, target_ty))
                                {
                                    sp += 1u;
                                    p += 1u;
                                    continue;
                                }
                                st[sp++] = wf_make_init_frame_cold(eng, target_off, target_ty, true);
                                p += 1u;
                                continue;
                            }
                            uint32_t cl_lbrace = 0u;
                            uint32_t cl_ty = 0u;
                            uint8_t cl_outer_p = 0u;
                            bool cl_nonmatch_end = false;
                            if (kinds[p] == WF_TOK_LPAREN && wf_match_compound_lit_cold(eng, p, limit, &cl_lbrace, &cl_outer_p, &cl_ty))
                            {
                                if (t_is_arr || ((cl_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                                                 (cl_ty & BUSTER_WF_TY_SID_MASK) == (target_ty & BUSTER_WF_TY_SID_MASK)))
                                {
                                    WfInitFrame cfr = wf_make_init_frame_cold(eng, target_off, target_ty, true);
                                    cfr.trailing_rparen = cl_outer_p;
                                    st[sp++] = cfr;
                                    p = cl_lbrace + 1u;
                                    continue;
                                }
                                const uint32_t cl_rb = wf_init_find_rbrace_cold(
                                    kinds, bdepths, cl_lbrace + 1u, limit, (uint8_t)(bdepths[cl_lbrace] - 1u));
                                if (cl_rb < limit)
                                {
                                    uint32_t cl_end = cl_rb + 1u;
                                    for (uint8_t rp = 0u; rp < cl_outer_p && cl_end < limit && kinds[cl_end] == WF_TOK_RPAREN; rp += 1u)
                                    {
                                        cl_end += 1u;
                                    }
                                    if (cl_end >= limit || kinds[cl_end] == WF_TOK_COMMA || kinds[cl_end] == WF_TOK_RBRACE)
                                    {
                                        cl_nonmatch_end = true;
                                    }
                                }
                            }
                            // Check if initializing a local struct field from ANY struct-typed expression (`ls`, `(ls)`, `*pls`, `p->f`, `(struct S)x`, `fn()`):
                            bool is_struct_expr = false;
                            if (t_is_st && !cl_nonmatch_end)
                            {
                                is_struct_expr = wf_init_is_matching_struct_expr_cold(eng, p, limit, target_ty, &pe_known);
                            }
                            if (!is_struct_expr)
                            {
                                st[sp] = wf_make_init_frame_cold(eng, target_off, target_ty, false);
                                sp = wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
                                continue;
                            }
                        }

                        // Scalar (or struct-expr) element: possibly wrapped in redundant `{ expr }`!
                        const bool scalar_braced = (kinds[p] == WF_TOK_LBRACE);
                        if (scalar_braced)
                        {
                            p += 1u;
                            // Unless the braces open an anonymous struct or union member (#5474).
                            if (BUSTER_UNLIKELY(wf_init_anon_frame_local_cold(eng, st, sp, p, target_off, target_ty)))
                            {
                                sp += 1u;
                                continue;
                            }
                        }
                        const uint32_t es = p;
                        if (pe_known > es && !scalar_braced)
                        {
                            p = pe_known;
                        }
                        else if (es + 1u < limit && (uint8_t)(kinds[es] - 1u) < 6u &&
                                 (kinds[es + 1u] == WF_TOK_COMMA || kinds[es + 1u] == WF_TOK_RBRACE))
                        {
                            p = es + 1u;
                        }
                        else
                        {
                            p = wf_init_find_elem_end_cold(kinds, bdepths, pdepths, es, limit);
                        }
                        if (p > es)
                        {
                            wf_maybe_flush_mops(eng);
                            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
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
                                if (!wf_ty_is_ldouble(wf_val_type(iv)))
                                {
                                    iv = wf_emit_ldouble_cast_cold(eng, iv, wf_ty_ldouble(), WF_REG_RAX);
                                }
                                const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                                for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
                                {
                                    wf_maybe_flush_mops(eng);
                                    wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, target_off + (int32_t)(ri * range_stride), sbase, wf_val_disp(iv));
                                }
                            }
                            else if (wf_ty_is_i128(target_ty))
                            {
                                if (!wf_ty_is_i128(wf_val_type(iv)))
                                {
                                    iv = wf_emit_i128_cast_cold(eng, iv, target_ty, WF_REG_RAX);
                                }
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
                        if (scalar_braced && p < limit)
                        {
                            p = BUSTER_UNLIKELY(kinds[p] != WF_TOK_RBRACE) ? wf_init_scalar_excess_end_cold(eng, p, limit) : p + 1u;
                        }
                        if (p < limit && kinds[p] == WF_TOK_COMMA)
                        {
                            p += 1u;
                        }
                        if (p == op)
                        {
                            p += 1u;
                        }
                    }
                }

                *pos_io = p;
            }
        }
    }
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_global_mem_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, uint32_t* pos_io, uint32_t limit);

static inline __attribute__((always_inline)) void wf_store_global_int_inline(
    WfEngine* eng, uint32_t data_off, uint32_t target_ty, int64_t val)
{
    if (wf_ty_is_bitfield(target_ty))
    {
        const uint32_t boff = wf_ty_bf_off(target_ty);
        const uint32_t bw = wf_ty_bf_width(target_ty);
        const uint32_t end_bit = boff + bw;
        const uint64_t mask = (bw >= 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
        if (end_bit <= 8u)
        {
            if (BUSTER_LIKELY(data_off + 1u <= eng->data_cap))
            {
                uint8_t* const dp = eng->data_sec + data_off;
                const uint8_t m8 = (uint8_t)(mask << boff);
                dp[0] = (uint8_t)((dp[0] & (uint8_t)~m8) | ((uint8_t)((uint64_t)val << boff) & m8));
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        else if (end_bit <= 16u)
        {
            if (BUSTER_LIKELY(data_off + 2u <= eng->data_cap))
            {
                uint8_t* const dp = eng->data_sec + data_off;
                uint16_t cur16;
                memcpy(&cur16, dp, 2u);
                const uint16_t m16 = (uint16_t)(mask << boff);
                cur16 = (uint16_t)((cur16 & (uint16_t)~m16) | ((uint16_t)((uint64_t)val << boff) & m16));
                memcpy(dp, &cur16, 2u);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        else if (end_bit <= 32u)
        {
            if (BUSTER_LIKELY(data_off + 4u <= eng->data_cap))
            {
                uint8_t* const dp = eng->data_sec + data_off;
                uint32_t cur32;
                memcpy(&cur32, dp, 4u);
                const uint32_t m32 = (uint32_t)(mask << boff);
                cur32 = (cur32 & ~m32) | ((uint32_t)((uint64_t)val << boff) & m32);
                memcpy(dp, &cur32, 4u);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        else if (BUSTER_LIKELY(data_off + 8u <= eng->data_cap))
        {
            uint8_t* const dp = eng->data_sec + data_off;
            uint64_t cur64;
            memcpy(&cur64, dp, 8u);
            const uint64_t m64 = mask << boff;
            cur64 = (cur64 & ~m64) | (((uint64_t)val << boff) & m64);
            memcpy(dp, &cur64, 8u);
        }
        else
        {
            wf_fail_cold(eng, "data section capacity exceeded");
        }
    }
    else
    {
        if (wf_ty_is_bool(target_ty))
        {
            val = (val != 0) ? 1 : 0;
        }
        const bool plain_sc = (target_ty & BUSTER_WF_TY_ARRAY) == 0u &&
                              ((target_ty & BUSTER_WF_TY_PTR_MASK) != 0u || (target_ty & BUSTER_WF_TY_STRUCT) == 0u);
        const uint32_t bsz = plain_sc ? (1u << wf_ty_size_log2(target_ty)) : wf_type_byte_size(eng, target_ty);
        const uint32_t csz = bsz > 8u ? 8u : bsz;
        if (csz == 8u && BUSTER_UNLIKELY(eng->data_reloc_count != 0u && data_off <= eng->data_reloc_max_off))
        {
            wf_clear_data_reloc_cold(eng, data_off);
        }
        if (BUSTER_LIKELY(data_off + csz <= eng->data_cap))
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
        if (BUSTER_UNLIKELY(wf_ty_is_i128(target_ty)))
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
}

static double wf_float_init_group_cold(WfEngine* eng, uint32_t p, uint32_t end);
static void wf_float_init_store_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t p, uint32_t end);

// A term of a floating initializer that starts with casts, `(T)...(U)operand` (#5449). The casts apply innermost
// first: one to an integer type converts the value to it as C does, truncating a floating value toward zero and then
// keeping the type's bits (C17 6.3.1.4, 6.3.1.3), `_Bool` tests against zero, and one to `float` rounds to it. The
// operand, after any signs, is a literal, a parenthesized expression (an integer constant expression, as other
// non-literal terms are, or wf_float_init_group_cold's terms when it holds a floating literal), or another token
// wf_eval_const_expr_cold evaluates.
BUSTER_WF_COLD
static double wf_float_init_cast_term_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;
    uint32_t casts[16];
    uint32_t cast_count = 0u;
    while (p + 1u < limit && kinds[p] == WF_TOK_LPAREN && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]))
    {
        uint32_t cty = 0u;
        const uint32_t cn = wf_parse_type_name_cold(eng, p + 1u, limit, &cty);
        if (cn == 0u || cn >= limit || kinds[cn] == WF_TOK_LBRACE)
        {
            break;
        }
        if (cast_count < 16u)
        {
            casts[cast_count] = cty;
            cast_count += 1u;
        }
        p = cn;
    }
    bool neg = false;
    while (p < limit && (kinds[p] == WF_TOK_MINUS || kinds[p] == WF_TOK_PLUS))
    {
        neg = kinds[p] == WF_TOK_MINUS ? !neg : neg;
        p += 1u;
    }
    bool is_int = true;
    bool is_unsigned = false;
    int64_t iv = 0;
    double dv = 0.0;
    if (p + 1u < limit && kinds[p] == WF_TOK_LPAREN && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u]))
    {
        dv = wf_float_init_cast_term_cold(eng, &p, limit);
        is_int = false;
    }
    else if (p < limit && kinds[p] == WF_TOK_FLOAT)
    {
        const uint32_t fi = datas[p];
        p += 1u;
        is_int = false;
        if (fi < eng->f64_count && eng->f64_is_f32[fi])
        {
            float fv = 0.0f;
            const uint32_t u = (uint32_t)eng->f64_pool[fi];
            memcpy(&fv, &u, 4u);
            dv = (double)fv;
        }
        else if (fi < eng->f64_count)
        {
            memcpy(&dv, &eng->f64_pool[fi], 8u);
        }
    }
    else if (p < limit && (kinds[p] == WF_TOK_KW_BUILTIN_INFF || kinds[p] == WF_TOK_KW_BUILTIN_INF))
    {
        p += 1u;
        if (p + 1u < limit && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_RPAREN)
        {
            p += 2u;
        }
        const uint64_t inf_bits = UINT64_C(0x7ff0000000000000);
        memcpy(&dv, &inf_bits, 8u);
        is_int = false;
    }
    else if (p < limit && kinds[p] == WF_TOK_INT64)
    {
        const uint32_t ii = datas[p];
        p += 1u;
        iv = ii < eng->i64_count ? (int64_t)eng->i64_pool[ii] : 0;
        is_unsigned = ii < eng->i64_count && (eng->i64_type[ii] & BUSTER_WF_TY_UNSIGNED) != 0u;
    }
    else if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        uint32_t depth = 0u;
        uint32_t q = p;
        while (q < limit)
        {
            depth += kinds[q] == WF_TOK_LPAREN ? 1u : 0u;
            depth -= kinds[q] == WF_TOK_RPAREN ? 1u : 0u;
            q += 1u;
            if (depth == 0u)
            {
                break;
            }
        }
        bool has_float = false;
        for (uint32_t k = p; k < q; k += 1u)
        {
            has_float = has_float || kinds[k] == WF_TOK_FLOAT;
        }
        if (has_float)
        {
            dv = wf_float_init_group_cold(eng, p + 1u, q - 1u);
            is_int = false;
            p = q;
        }
        else
        {
            iv = wf_eval_const_expr_cold(eng, p, q, &p);
        }
    }
    else if (p < limit && (kinds[p] == WF_TOK_INT || kinds[p] == WF_TOK_CHAR || kinds[p] == WF_TOK_IDENT))
    {
        iv = wf_eval_const_expr_cold(eng, p, p + 1u, &p);
    }
    else
    {
        iv = wf_eval_const_expr_cold(eng, p, limit, &p);
    }
    if (neg)
    {
        iv = (int64_t)(UINT64_C(0) - (uint64_t)iv);
        dv = -dv;
    }
    for (uint32_t ci = cast_count; ci > 0u; ci -= 1u)
    {
        const uint32_t cty = casts[ci - 1u];
        const bool scalar = (cty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY |
                                    BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == 0u;
        if (scalar && (cty & BUSTER_WF_TY_FLOAT) != 0u)
        {
            dv = is_int ? (is_unsigned ? (double)(uint64_t)iv : (double)iv) : dv;
            dv = wf_ty_is_float(cty) && !wf_ty_is_f64(cty) ? (double)(float)dv : dv;
            is_int = false;
        }
        else if (scalar && wf_ty_is_bool(cty))
        {
            iv = (is_int ? iv != 0 : dv != 0.0) ? 1 : 0;
            is_int = true;
            is_unsigned = true;
        }
        else if (scalar)
        {
            if (!is_int)
            {
                const bool in_signed = dv > -9223372036854775808.0 && dv < 9223372036854775808.0;
                const bool in_unsigned = dv >= 0.0 && dv < 18446744073709551616.0;
                iv = in_signed ? (int64_t)dv : (in_unsigned ? (int64_t)(uint64_t)dv : 0);
            }
            const uint32_t shift = 64u - (UINT32_C(8) << (cty & BUSTER_WF_TY_SIZE_MASK));
            const uint64_t low = ((uint64_t)iv << shift) >> shift;
            is_unsigned = (cty & BUSTER_WF_TY_UNSIGNED) != 0u;
            iv = is_unsigned ? (int64_t)low : (int64_t)(low << shift) >> shift;
            is_int = true;
        }
    }
    const double result = is_int ? (is_unsigned ? (double)(uint64_t)iv : (double)iv) : dv;
    *pos_io = p;
    return result;
}

// The parenthesized operand of a cast in a floating initializer, when it holds a floating literal (#5449): its terms,
// combined left to right with +, -, * and / as the floating initializer path combines its own.
BUSTER_WF_COLD
static double wf_float_init_group_cold(WfEngine* eng, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    double acc = 0.0;
    uint8_t op = 0u;
    bool more = p < end;
    while (more)
    {
        uint32_t q = p;
        const double term = wf_float_init_cast_term_cold(eng, &q, end);
        acc = op == WF_TOK_PLUS ? acc + term : acc;
        acc = op == WF_TOK_MINUS ? acc - term : acc;
        acc = op == WF_TOK_STAR ? acc * term : acc;
        acc = op == WF_TOK_SLASH ? acc / term : acc;
        acc = op == 0u ? term : acc;
        more = q > p && q < end &&
               (kinds[q] == WF_TOK_PLUS || kinds[q] == WF_TOK_MINUS || kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_SLASH);
        op = more ? kinds[q] : 0u;
        p = q + 1u;
    }
    return acc;
}


// The end of a floating initializer that converts through a cast to an integer type (#5449), or 0 when it has none:
// the first `,`, `}` or `;` outside its parentheses, or the `)` that closes one opened before it.
BUSTER_WF_COLD
static uint32_t wf_float_init_int_cast_end_cold(WfEngine* eng, uint32_t p, uint32_t limit)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t depth = 0u;
    bool int_cast = false;
    uint32_t q = p;
    bool open = true;
    while (open && q < limit)
    {
        const uint8_t k = kinds[q];
        open = !((k == WF_TOK_COMMA || k == WF_TOK_RBRACE || k == WF_TOK_SEMI || k == WF_TOK_RPAREN) && depth == 0u);
        if (open && k == WF_TOK_LPAREN && q + 1u < limit && wf_can_start_type(eng, kinds[q + 1u], datas[q + 1u]) &&
            (q == p || (kinds[q - 1u] != WF_TOK_KW_SIZEOF && kinds[q - 1u] != WF_TOK_KW_ALIGNOF)))
        {
            uint32_t cty = 0u;
            const uint32_t cn = wf_parse_type_name_cold(eng, q + 1u, limit, &cty);
            int_cast = int_cast || (cn != 0u && cn < limit && kinds[cn] != WF_TOK_LBRACE &&
                                    (cty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY |
                                            BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == 0u);
        }
        depth += open && k == WF_TOK_LPAREN ? 1u : 0u;
        depth -= open && k == WF_TOK_RPAREN ? 1u : 0u;
        q += open ? 1u : 0u;
    }
    return int_cast ? q : 0u;
}

// Stores a floating initializer that converts through a cast to an integer type (#5449): its terms combined left to
// right as the floating initializer path combines them, each converted through its casts. Returns the position after
// it, or 0 when it has no such cast and the floating initializer path stores it.
BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_float_init_cast_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t p, uint32_t limit)
{
    const uint32_t end = wf_float_init_int_cast_end_cold(eng, p, limit);
    if (end != 0u)
    {
        wf_float_init_store_cold(eng, data_off, target_ty, p, end);
    }
    return end;
}

// Stores the value of a floating initializer's terms from p to end (#5449).
BUSTER_WF_COLD
static void wf_float_init_store_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t p, uint32_t end)
{
    const double acc = wf_float_init_group_cold(eng, p, end);
    const uint32_t size = wf_ty_is_ldouble(target_ty) ? 16u : (wf_ty_is_f64(target_ty) ? 8u : 4u);
    if (data_off + size <= eng->data_cap)
    {
        const long double ld = (long double)acc;
        const float fv = (float)acc;
        memset(eng->data_sec + data_off, 0, size);
        if (size == 16u)
        {
            memcpy(eng->data_sec + data_off, &ld, sizeof(ld) <= 16u ? sizeof(ld) : 16u);
        }
        else if (size == 8u)
        {
            memcpy(eng->data_sec + data_off, &acc, 8u);
        }
        else
        {
            memcpy(eng->data_sec + data_off, &fv, 4u);
        }
    }
    else
    {
        wf_fail_cold(eng, "data section capacity exceeded");
    }
}

// The floating initializer path (#5449): a floating constant initializer at saved_p, including unary +/-,
// int->double, binary +/-/*/div and long double, stored at data_off. One that converts through a cast to an integer
// type goes to wf_float_init_cast_cold. Otherwise the parentheses, casts and __extension__ in front of it are taken
// as wf_eval_global_scalar_cold takes them, and its terms are combined left to right. Returns the position after it.
BUSTER_WF_COLD_OZ
static uint32_t wf_eval_global_float_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t saved_p, uint32_t limit)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t cast_end = wf_float_init_cast_cold(eng, data_off, target_ty, saved_p, limit);
    uint32_t result = cast_end;
    if (cast_end == 0u)
    {
        uint32_t p = saved_p;
        uint32_t open_parens = 0u;
        bool prefix = true;
        while (prefix && p < limit)
        {
            uint32_t cty = 0u;
            const uint32_t cn = kinds[p] == WF_TOK_LPAREN && p + 1u < limit && wf_can_start_type(eng, kinds[p + 1u], datas[p + 1u])
                                    ? wf_parse_type_name_cold(eng, p + 1u, limit, &cty)
                                    : 0u;
            if (kinds[p] == WF_TOK_KW_EXTENSION)
            {
                p += 1u;
            }
            else if (cn != 0u)
            {
                p = cn;
            }
            else if (kinds[p] == WF_TOK_LPAREN)
            {
                open_parens += 1u;
                p += 1u;
            }
            else
            {
                prefix = false;
            }
        }
        double acc = 0.0;
        bool has_val = false;
        uint8_t pend_op = 0u;
        const uint8_t stop_pd = p < limit ? (uint8_t)(pdepths[p] - (kinds[p] == WF_TOK_LPAREN ? 1u : 0u)) : 0u;
        while (p < limit)
        {
            if (kinds[p] == WF_TOK_COMMA || kinds[p] == WF_TOK_RBRACE || kinds[p] == WF_TOK_SEMI)
            {
                break;
            }
            if (kinds[p] == WF_TOK_RPAREN)
            {
                if (open_parens > 0u)
                {
                    open_parens -= 1u;
                    p += 1u;
                    continue;
                }
                if (pdepths[p] < stop_pd)
                {
                    break;
                }
                p += 1u;
                continue;
            }
            bool neg = false;
            while (p < limit && (kinds[p] == WF_TOK_MINUS || kinds[p] == WF_TOK_PLUS))
            {
                if (kinds[p] == WF_TOK_MINUS)
                {
                    neg = !neg;
                }
                p += 1u;
            }
            double term = 0.0;
            if (p < limit && kinds[p] == WF_TOK_FLOAT)
            {
                const uint32_t fi = datas[p++];
                if (fi < eng->f64_count)
                {
                    if (eng->f64_is_f32[fi])
                    {
                        float fv;
                        uint32_t u = (uint32_t)eng->f64_pool[fi];
                        memcpy(&fv, &u, 4u);
                        term = (double)fv;
                    }
                    else
                    {
                        memcpy(&term, &eng->f64_pool[fi], 8u);
                    }
                }
            }
            else if (p < limit && (kinds[p] == WF_TOK_KW_BUILTIN_INFF || kinds[p] == WF_TOK_KW_BUILTIN_INF))
            {
                p += 1u;
                if (p + 1u < limit && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_RPAREN)
                {
                    p += 2u;
                }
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
            if (neg)
            {
                term = -term;
            }
            if (!has_val)
            {
                acc = term;
                has_val = true;
            }
            else if (pend_op == WF_TOK_PLUS)
            {
                acc += term;
            }
            else if (pend_op == WF_TOK_MINUS)
            {
                acc -= term;
            }
            else if (pend_op == WF_TOK_STAR)
            {
                acc *= term;
            }
            else if (pend_op == WF_TOK_SLASH)
            {
                acc /= term;
            }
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
            if (data_off + 8u <= eng->data_cap)
            {
                memcpy(eng->data_sec + data_off, &acc, 8u);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        else
        {
            const float fv = (float)acc;
            if (data_off + 4u <= eng->data_cap)
            {
                memcpy(eng->data_sec + data_off, &fv, 4u);
            }
            else
            {
                wf_fail_cold(eng, "data section capacity exceeded");
            }
        }
        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
        {
            open_parens -= 1u;
            p += 1u;
        }
        result = p;
    }
    return result;
}

// Evaluates one global/static constant scalar initializer (int, float/double, bitfield, &sym+off, func, "str", (Type){...}) into eng->data_sec + data_off.
BUSTER_WF_PRESERVE_MOST
BUSTER_WF_COLD_OZ
static void wf_eval_global_scalar_cold(WfEngine* eng, uint32_t data_off, uint32_t target_ty, uint32_t* pos_io, uint32_t limit)
{
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = *pos_io;

    // Peel outer parentheses, casts `(Type)`, and handle global compound literals `(Type){...}` / `&(Type){...}`!
    const uint32_t saved_p = p;
    uint32_t open_parens = 0u;
    while (p < limit)
    {
        if (kinds[p] == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
            continue;
        }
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
                    const uint32_t cnt = wf_count_unsized_elems_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cn, limit);
                    cty = wf_make_array_type_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cnt);
                }
                const uint32_t asz = wf_type_byte_size(eng, cty);
                const uint32_t aoff = (eng->data_used + 15u) & ~15u;
                if (aoff + asz <= eng->data_cap)
                {
                    if (asz > 0u)
                    {
                        memset(eng->data_sec + aoff, 0, asz);
                    }
                }
                else
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
                eng->data_used = aoff + asz;
                p = cn;
                const uint32_t wr = wf_init_global_mem_cold(eng, aoff, cty, &p, limit);
                if (aoff + wr > eng->data_used)
                {
                    eng->data_used = aoff + wr;
                }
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
                        if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        const uint32_t ety = wf_ty_deref_ext(eng, cur_ty);
                        addend += idx * (int64_t)wf_type_byte_size(eng, ety);
                        cur_ty = ety;
                    }
                    else
                    {
                        break;
                    }
                }
                wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000003), (int32_t)addend, R_X86_64_64);
                while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                {
                    open_parens -= 1u;
                    p += 1u;
                }
                *pos_io = p;
                done = true;
                break;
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
                            const uint32_t cnt = wf_count_unsized_elems_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cn, limit);
                            cty = wf_make_array_type_cold(eng, eng->arr_info[wf_ty_arr_id(cty)].elem_type, cnt);
                        }
                        const uint32_t asz = wf_type_byte_size(eng, cty);
                        const uint32_t aoff = (eng->data_used + 15u) & ~15u;
                        if (aoff + asz <= eng->data_cap)
                        {
                            if (asz > 0u)
                            {
                                memset(eng->data_sec + aoff, 0, asz);
                            }
                        }
                        else
                        {
                            wf_fail_cold(eng, "data section capacity exceeded");
                        }
                        eng->data_used = aoff + asz;
                        p = cn;
                        const uint32_t wr = wf_init_global_mem_cold(eng, aoff, cty, &p, limit);
                        if (aoff + wr > eng->data_used)
                        {
                            eng->data_used = aoff + wr;
                        }
                        wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000003), (int32_t)aoff, R_X86_64_64);
                        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                        {
                            open_parens -= 1u;
                            p += 1u;
                        }
                        *pos_io = p;
                        done = true;
                        break;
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
    if (!done)
    {
        // 1. String literal -> .rodata + R_X86_64_64 reloc (with optional `+ const_off`!).
        if (p < limit && kinds[p] == WF_TOK_STR && (target_ty & BUSTER_WF_TY_PTR_MASK) != 0u)
        {
            // A wide literal is an array of its code units, aligned to their width (#5345).
            const uint32_t width = wf_str_adj_width(eng, p, limit);
            const uint32_t roff = (eng->rodata_used + width - 1u) & ~(width - 1u);
            const uint32_t avail = eng->rodata_cap > roff + width ? eng->rodata_cap - roff - width : 0u;
            const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->rodata + roff, avail);
            if (roff + ulen + width <= eng->rodata_cap)
            {
                memset(eng->rodata + roff + ulen, 0, width);
            }
            else
            {
                wf_fail_cold(eng, "rodata buffer capacity exceeded");
            }
            eng->rodata_used = roff + ulen + width;
            int64_t addend = (int64_t)roff;
            while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                open_parens -= 1u;
                p += 1u;
            }
            if (p < limit && (kinds[p] == WF_TOK_PLUS || kinds[p] == WF_TOK_MINUS))
            {
                const bool is_sub = (kinds[p++] == WF_TOK_MINUS);
                const int64_t off = wf_eval_const_expr_cold(eng, p, limit, &p);
                addend += is_sub ? -off : off;
            }
            wf_add_data_reloc_cold(eng, data_off, UINT32_C(0x80000002), (int32_t)addend, R_X86_64_64);
            while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                open_parens -= 1u;
                p += 1u;
            }
            *pos_io = p;
        }
        else
        {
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
                while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                {
                    open_parens -= 1u;
                    p += 1u;
                }
                *pos_io = p;
            }
            else
            {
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
                        if (sym_idx == 0u)
                        {
                            sym_idx = wf_intern_undef_sym_cold(eng, id);
                        }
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
                                if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                                {
                                    p += 1u;
                                }
                                const uint32_t ety = wf_ty_deref_ext(eng, cur_ty);
                                addend += idx * (int64_t)wf_type_byte_size(eng, ety);
                                cur_ty = ety;
                            }
                            else
                            {
                                break;
                            }
                        }
                        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                        {
                            open_parens -= 1u;
                            p += 1u;
                        }
                        if (p < limit && (kinds[p] == WF_TOK_PLUS || kinds[p] == WF_TOK_MINUS))
                        {
                            const bool is_sub = (kinds[p++] == WF_TOK_MINUS);
                            const int64_t delta = wf_eval_const_expr_cold(eng, p, limit, &p);
                            const uint32_t scale = is_addr ? wf_type_byte_size(eng, cur_ty) : wf_type_pointee_size(eng, cur_ty);
                            const int64_t scaled = delta * (int64_t)(scale > 0u ? scale : 1u);
                            addend += is_sub ? -scaled : scaled;
                        }
                        wf_add_data_reloc_cold(eng, data_off, sym_idx, (int32_t)addend, R_X86_64_64);
                        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                        {
                            open_parens -= 1u;
                            p += 1u;
                        }
                        *pos_io = p;
                        done = true;
                    }
                }
                if (!done)
                {
                    // 3. Floating-point constant initializer (including unary +/-, int->double, binary +/-/*/div, long double):
                    if (wf_ty_is_float(target_ty) || wf_ty_is_ldouble(target_ty))
                    {
                        *pos_io = wf_eval_global_float_cold(eng, data_off, target_ty, saved_p, limit);
                    }
                    else
                    {
                        // 4. Integer / bitfield / _Bool / NULL constant expression:
                        p = saved_p;
                        open_parens = 0u;
                        int64_t val = wf_eval_const_expr_cold(eng, p, limit, &p);
                        while (open_parens > 0u && p < limit && kinds[p] == WF_TOK_RPAREN)
                        {
                            open_parens -= 1u;
                            p += 1u;
                        }
                        wf_store_global_int_inline(eng, data_off, target_ty, val);
                        *pos_io = p;
                    }
                }
            }
        }
    }
}

BUSTER_WF_PRESERVE_MOST
BUSTER_WF_COLD_OZ
static uint32_t wf_init_global_step_cold(
    WfEngine* eng, WfInitFrame st[16], uint32_t* sp_io,
    uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit);

// Unified iterative C17 global/static initializer returning bytes written (relative to data_off).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_init_global_mem_cold(WfEngine* eng, uint32_t data_off, uint32_t ty, uint32_t* pos_io, uint32_t limit)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    uint32_t p = *pos_io;
    uint32_t written = 0u;
    uint8_t root_trailing_rparen = 0u;

    if (p >= limit)
    {
        result = 0u;
    }
    else
    {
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
                // A wide literal's elements come as their code units' bytes (#5345); the NUL is one element.
                if (esz == 1u || esz == 2u || esz == 4u)
                {
                    const uint32_t cap = eng->data_cap > data_off ? eng->data_cap - data_off : 0u;
                    const uint32_t total = wf_type_byte_size(eng, ty);
                    const uint32_t lim = (total > 0u && total < cap) ? total : cap;
                    const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->data_sec + data_off, lim);
                    const bool nul = ulen + esz <= lim;
                    if (data_off + ulen > eng->data_cap || (total == 0u && data_off + ulen + esz > eng->data_cap))
                    {
                        wf_fail_cold(eng, "data section capacity exceeded");
                    }
                    else if (nul)
                    {
                        memset(eng->data_sec + data_off + ulen, 0, esz);
                    }
                    written = ulen + (nul ? esz : 0u);
                    *pos_io = p;
                    result = written;
                    done = true;
                }
            }
            else
            {
                wf_eval_global_scalar_cold(eng, data_off, ty, &p, limit);
                *pos_io = p;
                result = wf_type_byte_size(eng, ty);
                done = true;
            }
        }
        if (!done)
        {
            p += 1u; // consume outer `{`
            WfInitFrame st[16];
            uint32_t sp = 1u;
            st[0] = wf_make_init_frame_cold(eng, (int32_t)data_off, ty, true);
            st[0].trailing_rparen = root_trailing_rparen;
            const bool root_unbounded = st[0].is_array && st[0].count == 0u;
            p = wf_init_global_step_cold(eng, st, &sp, data_off, root_unbounded, &written, p, limit, limit);
            *pos_io = p;
            result = written;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_push_init_frame_inline(
    WfEngine* eng, WfInitFrame* dst, int32_t base_off, uint32_t ty, bool has_brace)
{
    uint32_t result;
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
        if (BUSTER_LIKELY(aid != 0u && aid <= eng->arr_count))
        {
            const WfArrayInfo ai = eng->arr_info[aid];
            dst->count = ai.elem_count;
            dst->stride = ai.elem_stride;
            dst->elem_ty = ai.elem_type;
            result = ai.total_bytes;
        }
        else
        {
            dst->elem_ty = wf_ty_deref(ty);
            dst->stride = wf_type_byte_size(eng, dst->elem_ty);
            result = 0u;
        }
    }
    else
    {
        const uint32_t sid = (ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (BUSTER_LIKELY(sid > 0u && sid <= eng->struct_count))
        {
            wf_ensure_struct_parsed(eng, sid);
            const WfStructInfo* const si = &eng->structs[sid];
            if (BUSTER_LIKELY(!si->is_vector))
            {
                dst->is_struct = true;
                dst->cur_fi = si->first_field;
                result = si->size;
            }
            else
            {
                dst->is_array = true;
                dst->elem_ty = si->vec_elem_ty;
                dst->stride = wf_type_byte_size(eng, dst->elem_ty);
                dst->count = dst->stride != 0u ? (si->size / dst->stride) : 0u;
                result = si->size;
            }
        }
        else
        {
            dst->is_struct = true;
            result = 0u;
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_try_parse_init_int_or_chain(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit,
    int64_t* out_val, uint32_t* out_next);

BUSTER_WF_PRESERVE_MOST
static uint32_t wf_init_flat_struct_array_avx512(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t ety = fr->elem_ty;
    const uint32_t sid = (ety & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if (BUSTER_UNLIKELY(sid == 0u || sid > eng->struct_count))
    {
        result = p;
    }
    else
    {
        wf_ensure_struct_parsed(eng, sid);
        WfStructInfo* const si = &eng->structs[sid];
        const uint32_t stride = fr->stride;
        if (si->is_vector || si->first_field == 0u || stride == 0u || stride > 32u || stride != si->size)
        {
            if (si->complete != 0u)
            {
                if (sid <= eng->pre_hwm_struct)
                {
                    eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
                }
                si->complete |= 4u;
            }
            result = p;
        }
        else
        {
            if (p + 3u > limit)
            {
                result = p;
            }
            else
            {
                const uint8_t k1 = kinds[p + 1u];
                if (k1 != WF_TOK_IDENT && k1 != WF_TOK_INT && k1 != WF_TOK_INT64 && k1 != WF_TOK_CHAR && k1 != WF_TOK_MINUS)
                {
                    result = p;
                }
                else
                {
                    const uint32_t base_off = (uint32_t)fr->base_off;
                    uint32_t idx = fr->idx;
                    if (base_off >= eng->data_cap)
                    {
                        result = p;
                    }
                    else
                    {
                        const uint32_t start_byte = base_off + idx * stride;
                        if (eng->data_reloc_count != 0u && start_byte <= eng->data_reloc_max_off)
                        {
                            result = p;
                        }
                        else
                        {
                            const uint32_t max_cap_el = (eng->data_cap - base_off) / stride;
                            const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
                            if (idx + 3u >= max_lim)
                            {
                                result = p;
                            }
                            else
                            {
                                // Validate fields FIRST with zero stack memset (instant bailout on pointer/nested/string structs!):
                                uint64_t f_mask[48];
                                uint8_t f_w[48];
                                uint8_t f_sh[48];
                                uint8_t f_hi_sh[48];
                                uint32_t nf = 0u;
                                uint32_t prev_end_bit = 0u;
                                for (uint32_t fi = si->first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                                {
                                    if (nf >= 48u)
                                    {
                                        if (si->complete != 0u)
                                        {
                                            if (sid <= eng->pre_hwm_struct)
                                            {
                                                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
                                            }
                                            si->complete |= 4u;
                                        }
                                        result = p;
                                        done = true;
                                        break;
                                    }
                                    const WfStructField f = eng->struct_fields[fi];
                                    const uint32_t fty = f.field_type;
                                    if ((fty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK |
                                                BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) != 0u ||
                                        wf_ty_is_ldouble(fty) || wf_ty_is_bool(fty))
                                    {
                                        if (si->complete != 0u)
                                        {
                                            if (sid <= eng->pre_hwm_struct)
                                            {
                                                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
                                            }
                                            si->complete |= 4u;
                                        }
                                        result = p;
                                        done = true;
                                        break;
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
                                        if (si->complete != 0u)
                                        {
                                            if (sid <= eng->pre_hwm_struct)
                                            {
                                                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
                                            }
                                            si->complete |= 4u;
                                        }
                                        result = p;
                                        done = true;
                                        break;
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
                                if (!done)
                                {
                                    if (nf == 0u)
                                    {
                                        if (si->complete != 0u)
                                        {
                                            if (sid <= eng->pre_hwm_struct)
                                            {
                                                eng->pre_mut_mask |= BUSTER_WF_PMUT_STRUCTS;
                                            }
                                            si->complete |= 4u;
                                        }
                                        result = p;
                                    }
                                    else
                                    {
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
                                            if (BUSTER_UNLIKELY(f_hi_sh[f] != 0u))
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
                                        for (uint32_t k = 0u; k + 1u < nf; k += 1u)
                                        {
                                            sep_pat[2u * k + 2u] = WF_TOK_COMMA;
                                        }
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
                                        const __m512i v_zero64 = _mm512_setzero_si512();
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

                                        const uint32_t st_sh = (stride & 7u) * 8u;
                                        while (p < stop_at && idx < max_lim && kinds[p] == WF_TOK_LBRACE)
                                        {
                                            uint64_t r0 = 0u;
                                            uint64_t r1 = 0u;
                                            uint64_t r2 = 0u;
                                            uint64_t r3 = 0u;
                                            bool packed = false;

                                            if (BUSTER_LIKELY(fixed_miss < 2u && p + row_toks <= stop_at))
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
                                                        if (BUSTER_UNLIKELY(two_chunks))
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
                                                        if (BUSTER_LIKELY(chunk1_ok))
                                                        {
                                                            const uint32_t id_m0 = (uint32_t)_pext_u64((uint64_t)id0, UINT64_C(0xaaaaaaaaaaaaaaaa));
                                                            const uint32_t i64_m0 = (uint32_t)_pext_u64((uint64_t)i640, UINT64_C(0xaaaaaaaaaaaaaaaa));
                                                            const __m512i v_imm_mask = _mm512_set1_epi64((long long)(BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM));
                                                            uint64_t srow[4] = { 0u, 0u, 0u, 0u };
                                                            __m512i v_acc[4] = { v_zero64, v_zero64, v_zero64, v_zero64 };
                                                            bool has_srow = false;
                                                            bool row_ok = true;
                                                            for (uint32_t g = 0u; g < ng; g += 1u)
                                                            {
                                                                const uint32_t km_id = (g < 4u ? (id_m0 >> (g << 3)) : (id_m1 >> ((g - 4u) << 3))) & 0xffu;
                                                                const uint32_t km_i64 = (g < 4u ? (i64_m0 >> (g << 3)) : (i64_m1 >> ((g - 4u) << 3))) & 0xffu;
                                                                const uint32_t g_valid = (g + 1u < ng || (nf & 7u) == 0u) ? 0xffu : ((1u << (nf & 7u)) - 1u);
                                                                const uint32_t d_base = p + (g << 4) + 1u;
                                                                if (BUSTER_UNLIKELY(km_i64 != 0u))
                                                                {
                                                                    const uint32_t f_base = g << 3;
                                                                    uint32_t m = km_i64;
                                                                    while (m != 0u)
                                                                    {
                                                                        const uint32_t l = (uint32_t)__builtin_ctz(m);
                                                                        m &= m - 1u;
                                                                        const uint32_t fi = f_base + l;
                                                                        const uint64_t uv = i64_pool[datas[d_base + (l << 1)]] & f_mask[fi];
                                                                        const uint32_t w = f_w[fi];
                                                                        srow[w] |= uv << f_sh[fi];
                                                                        if (BUSTER_UNLIKELY(f_hi_sh[fi] != 0u))
                                                                        {
                                                                            srow[w + 1u] |= uv >> f_hi_sh[fi];
                                                                        }
                                                                    }
                                                                    has_srow = true;
                                                                }
                                                                const uint32_t vec_m = g_valid & ~km_i64;
                                                                if (BUSTER_LIKELY(vec_m != 0u))
                                                                {
                                                                    __m512i v_src = _mm512_loadu_si512((const void*)(datas + p + (g << 4)));
                                                                    if (km_id != 0u)
                                                                    {
                                                                        const uint32_t* const dp = datas + d_base;
                                                                        const WfBind b0 = binds[(km_id & 0x01u) ? dp[0] : 0u];
                                                                        const WfBind b1 = binds[(km_id & 0x02u) ? dp[2] : 0u];
                                                                        const WfBind b2 = binds[(km_id & 0x04u) ? dp[4] : 0u];
                                                                        const WfBind b3 = binds[(km_id & 0x08u) ? dp[6] : 0u];
                                                                        const WfBind b4 = binds[(km_id & 0x10u) ? dp[8] : 0u];
                                                                        const WfBind b5 = binds[(km_id & 0x20u) ? dp[10] : 0u];
                                                                        const WfBind b6 = binds[(km_id & 0x40u) ? dp[12] : 0u];
                                                                        const WfBind b7 = binds[(km_id & 0x80u) ? dp[14] : 0u];
                                                                        const __m512i vb = _mm512_setr_epi64(
                                                                            (long long)b0, (long long)b1, (long long)b2, (long long)b3,
                                                                            (long long)b4, (long long)b5, (long long)b6, (long long)b7);
                                                                        if (BUSTER_UNLIKELY(_mm512_mask_cmpneq_epi64_mask(
                                                                                (__mmask8)km_id, _mm512_and_si512(vb, v_imm_mask), v_imm_mask) != 0u))
                                                                        {
                                                                            row_ok = false;
                                                                            break;
                                                                        }
                                                                        v_src = _mm512_mask_mov_epi64(v_src, (__mmask8)km_id, vb);
                                                                    }
                                                                    __m512i v64 = _mm512_maskz_srai_epi64((__mmask8)vec_m, v_src, 32);
                                                                    v64 = _mm512_and_si512(v64, _mm512_load_si512((const void*)raw_mask[g]));
                                                                    const __m512i v_lo = _mm512_sllv_epi64(v64, _mm512_load_si512((const void*)lo_sh[g]));
                                                                    for (uint32_t w = 0u; w < nwords; w += 1u)
                                                                    {
                                                                        if (lo_wmask[g][w] != 0u)
                                                                        {
                                                                            v_acc[w] = _mm512_mask_or_epi64(v_acc[w], (__mmask8)lo_wmask[g][w], v_acc[w], v_lo);
                                                                        }
                                                                    }
                                                                    if (BUSTER_UNLIKELY(has_hi[g]))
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
                                                            }
                                                            if (BUSTER_LIKELY(row_ok))
                                                            {
                                                                r0 = (uint64_t)_mm512_reduce_or_epi64(v_acc[0]);
                                                                if (has_srow)
                                                                {
                                                                    r0 |= srow[0];
                                                                }
                                                                if (nwords > 1u)
                                                                {
                                                                    r1 = (uint64_t)_mm512_reduce_or_epi64(v_acc[1]);
                                                                    if (has_srow)
                                                                    {
                                                                        r1 |= srow[1];
                                                                    }
                                                                }
                                                                if (BUSTER_UNLIKELY(nwords > 2u))
                                                                {
                                                                    r2 = (uint64_t)_mm512_reduce_or_epi64(v_acc[2]);
                                                                    if (has_srow)
                                                                    {
                                                                        r2 |= srow[2];
                                                                    }
                                                                    if (nwords > 3u)
                                                                    {
                                                                        r3 = (uint64_t)_mm512_reduce_or_epi64(v_acc[3]);
                                                                        if (has_srow)
                                                                        {
                                                                            r3 |= srow[3];
                                                                        }
                                                                    }
                                                                }
                                                                p += row_toks;
                                                                if (p < limit && kinds[p] == WF_TOK_COMMA)
                                                                {
                                                                    p += 1u;
                                                                }
                                                                packed = true;
                                                            }
                                                        }
                                                    }
                                                }
                                            }

                                            if (!packed)
                                            {
                                                // Register-accumulated flat row fallback (handles `|` bitmask chains like zydis encoder_instructions[], negative ints, partial rows) — ZERO stack STLF stalls!
                                                uint32_t q = p + 1u;
                                                uint32_t f = 0u;
                                                bool ok = true;
                                                while (q < limit)
                                                {
                                                    const uint8_t k0 = kinds[q];
                                                    if (k0 == WF_TOK_RBRACE)
                                                    {
                                                        break;
                                                    }
                                                    if (BUSTER_UNLIKELY(f >= nf))
                                                    {
                                                        ok = false;
                                                        break;
                                                    }
                                                    int64_t iv = 0;
                                                    const uint32_t nq = q + 1u;
                                                    const uint8_t k1 = nq < limit ? kinds[nq] : WF_TOK_EOF;
                                                    if (BUSTER_LIKELY((k0 == WF_TOK_INT || k0 == WF_TOK_IDENT) &&
                                                                         (k1 == WF_TOK_COMMA || k1 == WF_TOK_RBRACE)))
                                                    {
                                                        if (k0 == WF_TOK_INT)
                                                        {
                                                            iv = (int64_t)(int32_t)datas[q];
                                                        }
                                                        else
                                                        {
                                                            const WfBind eb = binds[datas[q]];
                                                            if (BUSTER_UNLIKELY((eb & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM)) !=
                                                                                     (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM)))
                                                            {
                                                                ok = false;
                                                                break;
                                                            }
                                                            iv = (int64_t)eb >> 32;
                                                        }
                                                        q = nq;
                                                    }
                                                    else if (!wf_try_parse_init_int_or_chain(eng, kinds, datas, q, limit, &iv, &q))
                                                    {
                                                        ok = false;
                                                        break;
                                                    }
                                                    const uint64_t uv = (uint64_t)iv & f_mask[f];
                                                    const uint32_t w = f_w[f];
                                                    const uint64_t lo = uv << f_sh[f];
                                                    if (BUSTER_LIKELY(nwords <= 2u))
                                                    {
                                                        r0 |= (w == 0u) ? lo : 0u;
                                                        r1 |= (w != 0u) ? lo : 0u;
                                                        if (BUSTER_UNLIKELY(f_hi_sh[f] != 0u))
                                                        {
                                                            r1 |= uv >> f_hi_sh[f];
                                                        }
                                                    }
                                                    else
                                                    {
                                                        if (w == 0u)
                                                        {
                                                            r0 |= lo;
                                                        }
                                                        else if (w == 1u)
                                                        {
                                                            r1 |= lo;
                                                        }
                                                        else if (w == 2u)
                                                        {
                                                            r2 |= lo;
                                                        }
                                                        else
                                                        {
                                                            r3 |= lo;
                                                        }
                                                        if (BUSTER_UNLIKELY(f_hi_sh[f] != 0u))
                                                        {
                                                            const uint64_t hi = uv >> f_hi_sh[f];
                                                            if (w == 0u)
                                                            {
                                                                r1 |= hi;
                                                            }
                                                            else if (w == 1u)
                                                            {
                                                                r2 |= hi;
                                                            }
                                                            else
                                                            {
                                                                r3 |= hi;
                                                            }
                                                        }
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
                                                if (!ok || q >= limit || kinds[q] != WF_TOK_RBRACE)
                                                {
                                                    break;
                                                }
                                                if (fixed_miss < 2u)
                                                {
                                                    fixed_miss += 1u;
                                                }
                                                p = q + 1u;
                                                if (p < limit && kinds[p] == WF_TOK_COMMA)
                                                {
                                                    p += 1u;
                                                }
                                            }

                                            uint8_t* const dp = dst_base + idx * stride;
                                            if (stride >= 16u)
                                            {
                                                _mm_storeu_si128((__m128i*)dp, _mm_set_epi64x((long long)r1, (long long)r0));
                                                if (stride == 32u)
                                                {
                                                    _mm_storeu_si128((__m128i*)(dp + 16u), _mm_set_epi64x((long long)r3, (long long)r2));
                                                }
                                                else if (stride == 24u)
                                                {
                                                    memcpy(dp + 16u, &r2, 8u);
                                                }
                                                else if (stride > 16u)
                                                {
                                                    const uint32_t off = stride - 16u;
                                                    const uint64_t t0 = off < 8u ? ((r0 >> st_sh) | (r1 << (64u - st_sh))) : ((r1 >> st_sh) | (r2 << (64u - st_sh)));
                                                    const uint64_t t1 = off < 8u ? ((r1 >> st_sh) | (r2 << (64u - st_sh))) : ((r2 >> st_sh) | (r3 << (64u - st_sh)));
                                                    _mm_storeu_si128((__m128i*)(dp + off), _mm_set_epi64x((long long)t1, (long long)t0));
                                                }
                                            }
                                            else if (stride >= 8u)
                                            {
                                                memcpy(dp, &r0, 8u);
                                                if (stride > 8u)
                                                {
                                                    const uint64_t tail = (r0 >> st_sh) | (r1 << (64u - st_sh));
                                                    memcpy(dp + stride - 8u, &tail, 8u);
                                                }
                                            }
                                            else if (stride >= 4u)
                                            {
                                                const uint32_t lo32 = (uint32_t)r0;
                                                memcpy(dp, &lo32, 4u);
                                                if (stride > 4u)
                                                {
                                                    const uint32_t hi32 = (uint32_t)(r0 >> ((stride - 4u) * 8u));
                                                    memcpy(dp + stride - 4u, &hi32, 4u);
                                                }
                                            }
                                            else
                                            {
                                                memcpy(dp, &r0, stride);
                                            }
                                            idx += 1u;
                                        }

                                        if (idx != start_idx)
                                        {
                                            fr->idx = idx;
                                            const uint32_t end_w = (base_off - data_off) + idx * stride;
                                            if (end_w > written)
                                            {
                                                written = end_w;
                                            }
                                            *written_io = written;
                                        }
                                        result = p;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

static inline uint32_t wf_init_flat_int_array_avx512(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io, uint32_t p, uint32_t stop_at)
{
    uint32_t result;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    if (p + 2u > stop_at || kinds[p] != WF_TOK_INT || kinds[p + 1u] != WF_TOK_COMMA)
    {
        result = p;
    }
    else
    {
        const uint32_t ety = fr->elem_ty;
        const bool plain_int = (ety & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_FLOAT |
                                       BUSTER_WF_TY_VOID | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == 0u &&
                               !wf_ty_is_bool(ety);
        const uint32_t stride = fr->stride;
        if (!plain_int || (stride != 1u && stride != 2u && stride != 4u && stride != 8u))
        {
            result = p;
        }
        else
        {
            const uint32_t base_off = (uint32_t)fr->base_off;
            const uint32_t cap = eng->data_cap > base_off ? eng->data_cap - base_off : 0u;
            const uint32_t max_cap_el = cap / stride;
            const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
            uint32_t idx = fr->idx;
            if (idx >= max_lim)
            {
                result = p;
            }
            else
            {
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
                        if (_mm256_cmpeq_epi8_mask(_mm256_loadu_si256((const __m256i*)(kinds + p)), vpat) != UINT32_C(0xffffffff))
                        {
                            break;
                        }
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
                            // Each value and its comma's data make a qword, whose low half, an int sign-extended, is
                            // the element (#5451).
                            _mm512_storeu_si512((void*)(dst + idx * 8u), _mm512_srai_epi64(_mm512_slli_epi64(v0, 32), 32));
                            _mm512_storeu_si512((void*)(dst + (idx + 8u) * 8u), _mm512_srai_epi64(_mm512_slli_epi64(v1, 32), 32));
                        }
                        idx += 16u;
                        p += 32u;
                    }
                }

                while (p + 2u <= stop_at && idx < max_lim && kinds[p] == WF_TOK_INT && kinds[p + 1u] == WF_TOK_COMMA)
                {
                    const uint32_t boff = idx * stride;
                    const uint32_t v = datas[p];
                    if (stride == 1u)
                    {
                        dst[boff] = (uint8_t)v;
                    }
                    else if (stride == 2u)
                    {
                        const uint16_t v16 = (uint16_t)v;
                        memcpy(dst + boff, &v16, 2u);
                    }
                    else if (stride == 4u)
                    {
                        memcpy(dst + boff, &v, 4u);
                    }
                    else
                    {
                        // An INT token's value is an int: a negative character constant of a macro body (#5451).
                        const uint64_t v64 = (uint64_t)(int64_t)(int32_t)v;
                        memcpy(dst + boff, &v64, 8u);
                    }
                    idx += 1u;
                    p += 2u;
                }

                fr->idx = idx;
                const uint32_t end_w = (base_off - data_off) + idx * stride;
                if (end_w > written)
                {
                    written = end_w;
                }
                *written_io = written;
                result = p;
            }
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_try_parse_init_int_or_chain(
    const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p, uint32_t limit,
    int64_t* out_val, uint32_t* out_next)
{
    bool result;
    bool done = false;
    const uint8_t k0 = kinds[p];
    if (p + 1u < limit)
    {
        const uint8_t k1 = kinds[p + 1u];
        if (BUSTER_LIKELY(k1 == WF_TOK_COMMA || k1 == WF_TOK_RBRACE))
        {
            if (k0 == WF_TOK_INT || k0 == WF_TOK_CHAR)
            {
                *out_val = (int64_t)(int32_t)datas[p];
                *out_next = p + 1u;
                result = true;
                done = true;
            }
            else
            {
                if (k0 == WF_TOK_INT64)
                {
                    *out_val = (int64_t)eng->i64_pool[datas[p]];
                    *out_next = p + 1u;
                    result = true;
                    done = true;
                }
                else
                {
                    if (k0 == WF_TOK_IDENT)
                    {
                        const WfBind eb = eng->binds[datas[p]];
                        if (wf_bind_is_fast(eb) && wf_val_is_imm(eb))
                        {
                            *out_val = (int64_t)wf_val_disp(eb);
                            *out_next = p + 1u;
                            result = true;
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        result = false;
                        done = true;
                    }
                }
            }
        }
        else
        {
            if (k0 == WF_TOK_MINUS && p + 2u < limit &&
                (kinds[p + 2u] == WF_TOK_COMMA || kinds[p + 2u] == WF_TOK_RBRACE))
            {
                if (k1 == WF_TOK_INT)
                {
                    *out_val = -(int64_t)(int32_t)datas[p + 1u];
                    *out_next = p + 2u;
                    result = true;
                    done = true;
                }
                else
                {
                    if (k1 == WF_TOK_INT64)
                    {
                        *out_val = -(int64_t)eng->i64_pool[datas[p + 1u]];
                        *out_next = p + 2u;
                        result = true;
                        done = true;
                    }
                }
            }
            if (!done)
            {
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
                        if (!wf_bind_is_fast(eb) || !wf_val_is_imm(eb))
                        {
                            result = false;
                            done = true;
                        }
                        else
                        {
                            acc = (uint64_t)(int64_t)wf_val_disp(eb);
                        }
                    }
                    else
                    {
                        result = false;
                        done = true;
                    }
                    if (!done)
                    {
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
                                if (!wf_bind_is_fast(eb) || !wf_val_is_imm(eb))
                                {
                                    result = false;
                                    done = true;
                                    break;
                                }
                                acc |= (uint64_t)(int64_t)wf_val_disp(eb);
                            }
                            else
                            {
                                result = false;
                                done = true;
                                break;
                            }
                            q += 2u;
                        }
                        if (!done)
                        {
                            if (q < limit && (kinds[q] == WF_TOK_COMMA || kinds[q] == WF_TOK_RBRACE))
                            {
                                *out_val = (int64_t)acc;
                                *out_next = q;
                                result = true;
                                done = true;
                            }
                        }
                    }
                }
            }
        }
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

static inline void wf_store_raw_bytes_scalar_array(uint8_t* dst, uint32_t stride, const uint8_t* src, uint32_t n)
{
    if (stride == 1u)
    {
        memcpy(dst, src, n);
    }
    else
    {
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
                    if (!fr->has_brace)
                    {
                        sp -= 1u;
                        continue;
                    }
                    break;
                }
                uint32_t chunk = rb.length - bi;
                if (chunk > max_lim - fr->idx)
                {
                    chunk = max_lim - fr->idx;
                }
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
                if (end_w > written)
                {
                    written = end_w;
                }
                continue;
            }
        }
        uint32_t toff = (uint32_t)fr->base_off;
        uint32_t tty = fr->ty;
        if (fr->is_array)
        {
            if (fr->count != 0u && fr->idx >= fr->count)
            {
                break;
            }
            toff = (uint32_t)fr->base_off + fr->idx * fr->stride;
            tty = fr->elem_ty;
            fr->idx += 1u;
        }
        else if (fr->is_struct)
        {
            if (fr->cur_fi == 0u)
            {
                break;
            }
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
            st[sp] = wf_make_init_frame_cold(eng, (int32_t)toff, tty, false);
            sp = wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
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
                if (toff + 8u <= eng->data_cap)
                {
                    memcpy(eng->data_sec + toff, &dv, 8u);
                }
            }
            else
            {
                const float fv = (float)bv;
                if (toff + 4u <= eng->data_cap)
                {
                    memcpy(eng->data_sec + toff, &fv, 4u);
                }
            }
        }
        else if (wf_ty_is_ldouble(tty))
        {
            const long double ldv = (long double)bv;
            if (toff + 16u <= eng->data_cap)
            {
                memcpy(eng->data_sec + toff, &ldv, 16u);
            }
        }
        else
        {
            wf_store_global_int_inline(eng, toff, tty, (int64_t)bv);
        }
        const uint32_t end_w = (toff - data_off) + wf_type_byte_size(eng, tty);
        if (end_w > written)
        {
            written = end_w;
        }
    }
    *sp_io = sp;
    *written_io = written;
}

BUSTER_WF_COLD
static uint32_t wf_init_flat_2d_struct_array_cold(
    WfEngine* eng, WfInitFrame* fr, uint32_t data_off, bool root_unbounded, uint32_t* written_io,
    uint32_t p, uint32_t stop_at, uint32_t limit)
{
    uint32_t result = p;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t arr_id = wf_ty_arr_id(fr->elem_ty);
    if (arr_id != 0u && arr_id <= eng->arr_count)
    {
        const WfArrayInfo ai = eng->arr_info[arr_id];
        const uint32_t inner_k = ai.elem_count;
        const uint32_t sty = ai.elem_type;
        if (inner_k >= 2u && inner_k <= 16u &&
            (sty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
        {
            const uint32_t sid = (sty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (sid != 0u && sid <= eng->struct_count && (eng->structs[sid].complete & 4u) == 0u)
            {
                wf_ensure_struct_parsed(eng, sid);
                WfStructInfo* const si = &eng->structs[sid];
                const uint32_t elem_stride = si->size;
                const uint32_t outer_stride = fr->stride;
                if (!si->is_vector && si->first_field != 0u && elem_stride > 0u && elem_stride <= 8u &&
                    outer_stride == inner_k * elem_stride && outer_stride <= 128u)
                {
                    const uint32_t base_off = (uint32_t)fr->base_off;
                    uint32_t idx = fr->idx;
                    const uint32_t start_byte = base_off + idx * outer_stride;
                    if (base_off < eng->data_cap &&
                        (eng->data_reloc_count == 0u || start_byte > eng->data_reloc_max_off))
                    {
                        const uint32_t max_cap_el = (eng->data_cap - base_off) / outer_stride;
                        const uint32_t max_lim = (fr->count != 0u && fr->count < max_cap_el) ? fr->count : max_cap_el;
                        if (idx + 3u < max_lim)
                        {
                            uint64_t f_mask[8];
                            uint8_t f_sh[8];
                            uint32_t nf = 0u;
                            uint32_t prev_end_bit = 0u;
                            bool schema_ok = true;
                            for (uint32_t fi = si->first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                            {
                                if (nf >= 8u)
                                {
                                    schema_ok = false;
                                    break;
                                }
                                const WfStructField f = eng->struct_fields[fi];
                                const uint32_t fty = f.field_type;
                                if ((fty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK |
                                            BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) != 0u ||
                                    wf_ty_is_ldouble(fty) || wf_ty_is_bool(fty))
                                {
                                    schema_ok = false;
                                    break;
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
                                if (bw == 0u || bit_pos < prev_end_bit || bit_pos + bw > elem_stride * 8u)
                                {
                                    schema_ok = false;
                                    break;
                                }
                                prev_end_bit = bit_pos + bw;
                                f_mask[nf] = (bw >= 64u) ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
                                f_sh[nf] = (uint8_t)bit_pos;
                                nf += 1u;
                            }
                            if (schema_ok && nf > 0u)
                            {
                                uint32_t written = *written_io;
                                if (root_unbounded && (base_off - data_off) + idx * outer_stride > written)
                                {
                                    const uint32_t gap_end = (base_off - data_off) + idx * outer_stride;
                                    memset(eng->data_sec + data_off + written, 0, gap_end - written);
                                    written = gap_end;
                                }
                                uint8_t* const dst_base = eng->data_sec + base_off;
                                const uint32_t start_idx = idx;
                                uint8_t row_buf[136];
                                while (p < stop_at && idx < max_lim && kinds[p] == WF_TOK_LBRACE)
                                {
                                    uint32_t q = p + 1u;
                                    bool ok = true;
                                    memset(row_buf, 0, outer_stride);
                                    for (uint32_t e = 0u; e < inner_k; e += 1u)
                                    {
                                        if (q < limit && kinds[q] == WF_TOK_RBRACE)
                                        {
                                            break;
                                        }
                                        if (q >= limit || kinds[q] != WF_TOK_LBRACE)
                                        {
                                            ok = false;
                                            break;
                                        }
                                        q += 1u;
                                        uint64_t word = 0u;
                                        for (uint32_t f = 0u; f < nf; f += 1u)
                                        {
                                            if (q < limit && kinds[q] == WF_TOK_RBRACE)
                                            {
                                                break;
                                            }
                                            int64_t iv = 0;
                                            if (!wf_try_parse_init_int_or_chain(eng, kinds, datas, q, limit, &iv, &q))
                                            {
                                                ok = false;
                                                break;
                                            }
                                            word |= ((uint64_t)iv & f_mask[f]) << f_sh[f];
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
                                        if (!ok || q >= limit || kinds[q] != WF_TOK_RBRACE)
                                        {
                                            ok = false;
                                            break;
                                        }
                                        q += 1u;
                                        memcpy(row_buf + e * elem_stride, &word, elem_stride);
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
                                    if (!ok || q >= limit || kinds[q] != WF_TOK_RBRACE)
                                    {
                                        break;
                                    }
                                    q += 1u;
                                    if (q < limit && kinds[q] == WF_TOK_COMMA)
                                    {
                                        q += 1u;
                                    }
                                    memcpy(dst_base + idx * outer_stride, row_buf, outer_stride);
                                    p = q;
                                    idx += 1u;
                                }
                                if (idx != start_idx)
                                {
                                    fr->idx = idx;
                                    const uint32_t end_w = (base_off - data_off) + idx * outer_stride;
                                    if (end_w > written)
                                    {
                                        written = end_w;
                                    }
                                    *written_io = written;
                                }
                                result = p;
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// wf_init_global_step_cold's braced element, whose `{` is at `p - 1`, for `st[*sp_io - 1]`'s target: when the braces
// open an anonymous member, this pushes its braced frame, counts the bytes it covers past `data_off` in `*written_io`
// and returns true. The walker passes `sp` and `written` by address, which keeps its own code as it was (#5474).
BUSTER_WF_PRESERVE_COLD
static bool wf_init_anon_frame_global_cold(
    WfEngine* eng, WfInitFrame* st, uint32_t* sp_io, uint32_t p, uint32_t target_off, uint32_t target_ty,
    uint32_t data_off, uint32_t* written_io)
{
    bool pushed = false;
    const uint32_t sp = *sp_io;
    // A designated element ends its designator with `=` before the `{`, a positional one follows `,` or `{`.
    const uint8_t before = p >= 2u ? eng->tile->kind[p - 2u] : (uint8_t)WF_TOK_COMMA;
    if (sp < 16u && (before == WF_TOK_COMMA || before == WF_TOK_LBRACE))
    {
        int32_t aoff = (int32_t)target_off;
        const uint32_t aty = wf_init_anon_member_cold(eng, &st[sp - 1u], &aoff, target_ty);
        if (aty != 0u)
        {
            const uint32_t end = ((uint32_t)aoff - data_off) + wf_push_init_frame_inline(eng, &st[sp], aoff, aty, true);
            *written_io = end > *written_io ? end : *written_io;
            *sp_io = sp + 1u;
            pushed = true;
        }
    }
    // A scalar's braces that open no anonymous member may hold a braced first value (#5494).
    const uint32_t nty = !pushed && sp < 16u ? wf_init_nested_scalar_ty_cold(eng, p, target_ty) : 0u;
    if (nty != 0u)
    {
        const uint32_t end = (target_off - data_off) + wf_push_init_frame_inline(eng, &st[sp], (int32_t)target_off, nty, true);
        *written_io = end > *written_io ? end : *written_io;
        *sp_io = sp + 1u;
        pushed = true;
    }
    return pushed;
}

BUSTER_WF_COLD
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
                for (uint8_t rp = 0u; rp < fr->trailing_rparen && p < limit && kinds[p] == WF_TOK_RPAREN; rp += 1u)
                {
                    p += 1u;
                }
            }
            sp -= 1u;
            if (sp > 0u && p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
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
        if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_RAW_BYTES))
        {
            wf_init_global_raw_bytes_cold(eng, st, &sp, data_off, root_unbounded, &written, datas[p++]);
            continue;
        }

        const uint32_t op = p;
        uint32_t target_off = (uint32_t)fr->base_off;
        uint32_t target_ty = fr->ty;
        uint32_t range_cnt = 1u;
        uint32_t range_stride = 0u;

        if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
        {
            if (!fr->has_brace)
            {
                // A designator names a member of the innermost brace-enclosed object, so the frames brace elision
                // opened inside it end here (C17 6.7.9p17).
                sp -= 1u;
                continue;
            }
            bool first_des = true;
            bool des_frame = true;
            WfInitFrame* dfr = fr;
            while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET))
            {
                if (!first_des)
                {
                    // A later designator selects inside the member the one before it chose. Brace elision opens that member, so
                    // the values after this one go on inside it (C17 6.7.9p17).
                    des_frame = sp < 16u && ((target_ty & BUSTER_WF_TY_ARRAY) != 0u ||
                                             ((target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u));
                    if (des_frame)
                    {
                        st[sp] = wf_make_init_frame_cold(eng, (int32_t)target_off, target_ty, false);
                        dfr = &st[sp];
                        sp += 1u;
                    }
                }
                if (kinds[p] == WF_TOK_DOT && p + 1u < limit && kinds[p + 1u] == WF_TOK_IDENT &&
                    (target_ty & BUSTER_WF_TY_STRUCT) != 0u && (target_ty & BUSTER_WF_TY_PTR_MASK) == 0u)
                {
                    const uint32_t sid = (target_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    const uint32_t fid = datas[p + 1u];
                    uint32_t fi = 0u;
                    const WfVal mf = wf_member_lookup_fi(eng, sid, fid, &fi);
                    target_off += (uint32_t)wf_val_disp(mf);
                    target_ty = wf_val_type(mf);
                    if (des_frame && dfr->is_struct && sid <= eng->struct_count)
                    {
                        uint32_t nxt = fi != 0u ? eng->struct_fields[fi].next_field : 0u;
                        if (BUSTER_UNLIKELY(fi != 0u && eng->structs[sid].has_overlap &&
                                             !wf_ty_is_bitfield(eng->struct_fields[fi].field_type) &&
                                             wf_type_byte_size_fast(eng, eng->struct_fields[fi].field_type) > 0u))
                        {
                            const uint32_t cur_bo = eng->struct_fields[fi].byte_off;
                            while (nxt != 0u && eng->struct_fields[nxt].byte_off <= cur_bo &&
                                   !wf_ty_is_bitfield(eng->struct_fields[nxt].field_type))
                            {
                                nxt = eng->struct_fields[nxt].next_field;
                            }
                        }
                        dfr->cur_fi = nxt;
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
                    if (p < limit && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    const uint32_t idx_v = di >= 0 ? (uint32_t)di : 0u;
                    const uint32_t idx_hi = di_hi >= di ? (uint32_t)di_hi : idx_v;
                    const uint32_t ety = wf_ty_deref_ext(eng, target_ty);
                    const uint32_t estr = wf_type_byte_size_fast(eng, ety);
                    target_off += idx_v * estr;
                    target_ty = ety;
                    range_cnt = (idx_hi - idx_v) + 1u;
                    range_stride = estr;
                    if (des_frame && dfr->is_array)
                    {
                        dfr->idx = idx_hi + 1u;
                    }
                }
                else
                {
                    break;
                }
                first_des = false;
            }
            if (p < limit && kinds[p] == WF_TOK_ASSIGN)
            {
                p += 1u;
            }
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
            if (kinds[p] == WF_TOK_LBRACE && p + 4u <= limit && kinds[p + 1u] == WF_TOK_LBRACE &&
                (fr->elem_ty & BUSTER_WF_TY_ARRAY) != 0u &&
                (fr->count == 0u || fr->idx + 3u < fr->count))
            {
                const uint32_t np = wf_init_flat_2d_struct_array_cold(eng, fr, data_off, root_unbounded, &written, p, stop_at, limit);
                if (np != p)
                {
                    p = np;
                    continue;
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
                const bool st_zeroed = !root_unbounded || (sp > 1u && (st_base - data_off) + wf_type_byte_size_fast(eng, fr->ty) <= written);
                if (BUSTER_LIKELY(st_zeroed))
                {
                    const uint32_t st_sid = (fr->ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    const bool st_has_overlap = st_sid <= eng->struct_count && eng->structs[st_sid].has_overlap;
                    uint32_t fi = fr->cur_fi;
                    uint32_t max_end = 0u;
                    uint32_t bf_off = UINT32_MAX;
                    uint8_t bf_acc = 0u;
                    uint8_t bf_msk = 0u;
                    while (fi != 0u && p < stop_at)
                    {
                        const uint8_t pk = kinds[p];
                        if (pk == WF_TOK_RBRACE || pk == WF_TOK_DOT || pk == WF_TOK_LBRACKET)
                        {
                            break;
                        }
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
                        if (!wf_try_parse_init_int_or_chain(eng, kinds, datas, p, limit, &iv, &next_p))
                        {
                            break;
                        }
                        const uint32_t foff = st_base + f.byte_off;
                        if (wf_ty_is_bitfield(fty))
                        {
                            const uint32_t boff = wf_ty_bf_off(fty);
                            const uint32_t bw = wf_ty_bf_width(fty);
                            if (BUSTER_LIKELY(boff + bw <= 8u && foff + 1u <= eng->data_cap))
                            {
                                if (foff != bf_off)
                                {
                                    if (bf_off != UINT32_MAX)
                                    {
                                        eng->data_sec[bf_off] = (uint8_t)((eng->data_sec[bf_off] & (uint8_t)~bf_msk) | bf_acc);
                                    }
                                    bf_off = foff;
                                    bf_acc = 0u;
                                    bf_msk = 0u;
                                }
                                const uint8_t m8 = (uint8_t)(((1u << bw) - 1u) << boff);
                                bf_acc = (uint8_t)((bf_acc & (uint8_t)~m8) | ((uint8_t)((uint64_t)iv << boff) & m8));
                                bf_msk |= m8;
                            }
                            else
                            {
                                if (bf_off != UINT32_MAX)
                                {
                                    eng->data_sec[bf_off] = (uint8_t)((eng->data_sec[bf_off] & (uint8_t)~bf_msk) | bf_acc);
                                    bf_off = UINT32_MAX;
                                }
                                wf_store_global_int_inline(eng, foff, fty, iv);
                            }
                        }
                        else
                        {
                            if (bf_off != UINT32_MAX)
                            {
                                eng->data_sec[bf_off] = (uint8_t)((eng->data_sec[bf_off] & (uint8_t)~bf_msk) | bf_acc);
                                bf_off = UINT32_MAX;
                            }
                            wf_store_global_int_inline(eng, foff, fty, iv);
                        }
                        const uint32_t eoff = (foff - data_off) + (1u << wf_ty_size_log2(fty));
                        if (eoff > max_end)
                        {
                            max_end = eoff;
                        }
                        uint32_t nxt = f.next_field;
                        if (BUSTER_UNLIKELY(st_has_overlap && nxt != 0u && !wf_ty_is_bitfield(fty) &&
                                             eng->struct_fields[nxt].byte_off <= f.byte_off))
                        {
                            if (wf_type_byte_size_fast(eng, fty) > 0u)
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
                    if (bf_off != UINT32_MAX)
                    {
                        eng->data_sec[bf_off] = (uint8_t)((eng->data_sec[bf_off] & (uint8_t)~bf_msk) | bf_acc);
                    }
                    fr->cur_fi = fi;
                    if (max_end > written)
                    {
                        written = max_end;
                    }
                    if (p != op)
                    {
                        continue;
                    }
                }
                const WfStructField f = eng->struct_fields[fr->cur_fi];
                target_off = (uint32_t)fr->base_off + f.byte_off;
                target_ty = f.field_type;
                uint32_t nxt = f.next_field;
                const uint32_t need_union_skip =
                    (uint32_t)(nxt != 0u) &
                    (uint32_t)(eng->struct_fields[nxt].byte_off <= f.byte_off) &
                    (uint32_t)(!wf_ty_is_bitfield(f.field_type));
                if (BUSTER_UNLIKELY(need_union_skip != 0u))
                {
                    if (wf_type_byte_size_fast(eng, f.field_type) > 0u)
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
                    if (kinds[p] == WF_TOK_LBRACE)
                    {
                        bd += 1u;
                    }
                    else if (kinds[p] == WF_TOK_RBRACE)
                    {
                        if (bd == 0u)
                        {
                            break;
                        }
                        bd -= 1u;
                    }
                    else if (kinds[p] == WF_TOK_COMMA && bd == 0u)
                    {
                        break;
                    }
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                if (p == op)
                {
                    p += 1u;
                }
                continue;
            }
        }

        if (BUSTER_UNLIKELY(root_unbounded))
        {
            const uint32_t tsz_z = wf_type_byte_size_fast(eng, target_ty);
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

        if (BUSTER_LIKELY(!t_is_arr && !t_is_st && range_cnt == 1u &&
                             !wf_ty_is_float(target_ty) && !wf_ty_is_ldouble(target_ty) && !wf_ty_is_i128(target_ty)))
        {
            int64_t iv = 0;
            uint32_t next_p = p;
            if (wf_try_parse_init_int_or_chain(eng, kinds, datas, p, limit, &iv, &next_p))
            {
                wf_store_global_int_inline(eng, target_off, target_ty, iv);
                p = next_p;
                const uint32_t end_w = (target_off - data_off) + (1u << wf_ty_size_log2(target_ty));
                if (end_w > written)
                {
                    written = end_w;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                continue;
            }
        }

        if (BUSTER_UNLIKELY(t_is_arr && (kinds[p] == WF_TOK_STR || (kinds[p] == WF_TOK_LBRACE && p + 1u < limit && kinds[p + 1u] == WF_TOK_STR))))
        {
            const uint32_t gstr_esz = wf_type_byte_size_fast(eng, wf_ty_deref_ext(eng, target_ty));
            if (gstr_esz == 1u || gstr_esz == 2u || gstr_esz == 4u)
            {
                const bool wrapped = (kinds[p] == WF_TOK_LBRACE);
                if (wrapped)
                {
                    p += 1u;
                }
                const uint32_t total = wf_type_byte_size_fast(eng, target_ty);
                // A wide literal's elements come as their code units' bytes (#5345); the NUL is one element.
                const uint32_t cap = eng->data_cap > target_off ? eng->data_cap - target_off : 0u;
                const uint32_t lim = (total > 0u && total < cap) ? total : cap;
                const uint32_t ulen = wf_unescape_adj_str_cold(eng, &p, limit, eng->data_sec + target_off, lim);
                if (target_off + ulen > eng->data_cap || (total == 0u && target_off + ulen + gstr_esz > eng->data_cap))
                {
                    wf_fail_cold(eng, "data section capacity exceeded");
                }
                else if (ulen + gstr_esz <= lim)
                {
                    memset(eng->data_sec + target_off + ulen, 0, gstr_esz);
                }
                const uint32_t end_off = (target_off - data_off) + (total > 0u ? total : ulen + gstr_esz);
                if (end_off > written)
                {
                    written = end_off;
                }
                if (wrapped && p < limit && kinds[p] == WF_TOK_RBRACE)
                {
                    p += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                continue;
            }
        }

        if ((t_is_arr || t_is_st) && sp < 16u)
        {
            uint32_t cl_lbrace = 0u;
            uint8_t cl_outer_p = 0u;
            if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_LPAREN) && wf_match_compound_lit_cold(eng, p, limit, &cl_lbrace, &cl_outer_p, NULL))
            {
                const uint32_t tsz = wf_push_init_frame_inline(eng, &st[sp], (int32_t)target_off, target_ty, true);
                st[sp++].trailing_rparen = cl_outer_p;
                p = cl_lbrace + 1u;
                if ((target_off - data_off) + tsz > written)
                {
                    written = (target_off - data_off) + tsz;
                }
                continue;
            }
            // Unless the braces open an anonymous member whose first field is this aggregate (#5480).
            const bool braced = (kinds[p] == WF_TOK_LBRACE);
            if (BUSTER_UNLIKELY(braced && fr->is_struct) &&
                wf_init_anon_frame_global_cold(eng, st, &sp, p + 1u, target_off, target_ty, data_off, &written))
            {
                p += 1u;
                continue;
            }
            const uint32_t tsz = wf_push_init_frame_inline(eng, &st[sp], (int32_t)target_off, target_ty, braced);
            sp = braced || wf_elided_frame_ok_cold(eng, &st[sp]) ? sp + 1u : 0u;
            if (braced)
            {
                p += 1u;
            }
            if ((target_off - data_off) + tsz > written)
            {
                written = (target_off - data_off) + tsz;
            }
            continue;
        }

        const bool scalar_braced = (kinds[p] == WF_TOK_LBRACE);
        if (scalar_braced)
        {
            p += 1u;
            // Unless the braces open an anonymous struct or union member (#5474).
            if (BUSTER_UNLIKELY(wf_init_anon_frame_global_cold(eng, st, &sp, p, target_off, target_ty, data_off, &written)))
            {
                continue;
            }
        }
        const uint32_t val_p = p;
        for (uint32_t ri = 0u; ri < range_cnt; ri += 1u)
        {
            p = val_p;
            wf_eval_global_scalar_cold(eng, target_off + ri * range_stride, target_ty, &p, limit);
        }
        const uint32_t tsz = wf_type_byte_size_fast(eng, target_ty);
        const uint32_t end_w = (target_off - data_off) + (range_cnt > 1u ? (range_cnt - 1u) * range_stride + tsz : tsz);
        if (end_w > written)
        {
            written = end_w;
        }
        if (scalar_braced && p < limit)
        {
            p = BUSTER_UNLIKELY(kinds[p] != WF_TOK_RBRACE) ? wf_init_scalar_excess_end_cold(eng, p, limit) : p + 1u;
        }
        if (p < limit && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        if (p == op)
        {
            p += 1u;
        }
    }

    *sp_io = sp;
    *written_io = written;
    return p;
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_lower_local_decl_loop_cold(
    WfEngine* eng, uint32_t p, uint8_t decl_bd, uint32_t base_ty, uint8_t base_ex, bool is_static, bool is_extern, bool is_tls)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t body_end = eng->fn_body_end;
    const uint32_t used_callee = eng->fn_used_callee;
    uint32_t stmt_semi = wf_next_bit(tile->semi_mask, p, body_end);
    while (stmt_semi < body_end && bdepths[stmt_semi] != decl_bd)
    {
        stmt_semi = wf_next_bit(tile->semi_mask, stmt_semi + 1u, body_end);
    }
    while (p < stmt_semi)
    {
        const uint32_t old_p = p;
        uint32_t dty = base_ty;
        bool top_c = (base_ex & 8u) != 0u;
        bool top_v = (base_ex & 16u) != 0u;
        bool ptr_c = (base_ex & 1u) != 0u;
        while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
        {
            if (kinds[p] == WF_TOK_STAR)
            {
                ptr_c = top_c;
                top_c = false;
                top_v = false;
                dty = wf_ty_ptr(dty, 0u);
            }
            else if (kinds[p] == WF_TOK_KW_CONST)
            {
                top_c = true;
            }
            else if (kinds[p] == WF_TOK_KW_VOLATILE)
            {
                top_v = true;
            }
            p += 1u;
        }
        uint32_t vid = 0u;
        bool is_fp = false;
        bool is_ptr_to_arr = false;
        if (p + 2u < stmt_semi && kinds[p] == WF_TOK_LPAREN && kinds[p + 1u] == WF_TOK_STAR)
            {
                is_fp = true;
                top_v = false;
                const uint8_t outer_pd = pdepths[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                         kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                         kinds[p] == WF_TOK_KW_VOLATILE))
                {
                    if (kinds[p] == WF_TOK_LPAREN)
                    {
                        nested_fp = true;
                        top_v = false;
                    }
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                    {
                        extra_stars += 1u;
                        top_v = false;
                    }
                    else if (kinds[p] == WF_TOK_KW_VOLATILE)
                    {
                        top_v = true;
                    }
                    p += 1u;
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_IDENT)
                {
                    vid = datas[p++];
                }
                uint32_t fp_dims[8];
                uint32_t fp_nd = 0u;
                bool fp_unsized = false;
                while (p < stmt_semi && kinds[p] == WF_TOK_LBRACKET)
                {
                    p += 1u;
                    uint32_t d = 0u;
                    if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                    {
                        fp_unsized = true;
                    }
                    else if (p < stmt_semi)
                    {
                        const int64_t dv = wf_eval_const_expr_cold(eng, p, stmt_semi, &p);
                        if (dv > 0)
                        {
                            d = wf_array_dim(eng, dv);
                        }
                    }
                    if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    if (fp_nd < 8u)
                    {
                        fp_dims[fp_nd++] = d;
                    }
                }
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, stmt_semi, outer_pd);
                if (p < stmt_semi && kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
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
                            if (dv > 0)
                            {
                                d = wf_array_dim(eng, dv);
                            }
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        if (nd < 8u)
                        {
                            dims[nd++] = d;
                        }
                    }
                    for (int di = (int)nd - 1; di >= 0; di -= 1)
                    {
                        dty = wf_make_array_type_cold(eng, dty, dims[di]);
                    }
                    dty = (dty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                }
                else
                {
                    while (p < stmt_semi && kinds[p] == WF_TOK_LPAREN)
                    {
                        const uint8_t pd2 = pdepths[p];
                        p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, stmt_semi, pd2);
                        if (p < stmt_semi && kinds[p] == WF_TOK_RPAREN)
                        {
                            p += 1u;
                        }
                    }
                    dty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(dty)) : wf_ty_fnptr(dty);
                    for (uint32_t es = 0u; es < extra_stars; es += 1u)
                    {
                        dty = wf_ty_ptr(dty, 0u);
                    }
                    for (int di = (int)fp_nd - 1; di >= 0; di -= 1)
                    {
                        dty = wf_make_array_type_cold(eng, dty, fp_dims[di]);
                    }
                }
                BUSTER_UNUSED(fp_unsized);
            }
            else if (p < stmt_semi && kinds[p] == WF_TOK_IDENT)
            {
                vid = datas[p++];
            }
            while (p < stmt_semi && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                {
                    wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                }
                else
                {
                    wf_parse_asm_rename_cold(eng, &p, stmt_semi, vid);
                }
            }
            if (vid != 0u)
            {
                // Local function prototype `int f(char *);` -> preserve an existing WF_SYM_FUNC binding (linkage/sig)
                // and shadow any non-function binding for the block; skip parameter list.
                if (!is_fp && p < stmt_semi && kinds[p] == WF_TOK_LPAREN)
                {
                    const WfBind prev_fb = eng->binds[vid];
                    if (wf_bind_sym_kind(prev_fb) != WF_SYM_FUNC)
                    {
                        if (prev_fb != 0u)
                        {
                            wf_bind_push(eng, vid, wf_bind_sym(WF_SYM_FUNC, dty));
                        }
                        else
                        {
                            wf_set_bind(eng, vid, wf_bind_sym(WF_SYM_FUNC, dty));
                        }
                    }
                    uint32_t pd = 1u;
                    p += 1u;
                    while (p < stmt_semi && pd > 0u)
                    {
                        if (kinds[p] == WF_TOK_LPAREN)
                        {
                            pd += 1u;
                        }
                        else if (kinds[p] == WF_TOK_RPAREN)
                        {
                            pd -= 1u;
                        }
                        p += 1u;
                    }
                    if (p < stmt_semi && kinds[p] == WF_TOK_KW_ATTRIBUTE)
                    {
                        wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                    }
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA)
                    {
                        p += 1u;
                    }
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
                            if (dv > 0)
                            {
                                d = wf_array_dim(eng, dv);
                            }
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        if (nd < 8u)
                        {
                            dims[nd++] = d;
                        }
                    }
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_KW_ATTRIBUTE)
                {
                    wf_skip_attr_cold(eng, &p, stmt_semi, NULL);
                }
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
                        // A wide literal's elements are code units of its width (#5345).
                        const uint32_t esz = nd == 1u ? wf_str_adj_width(eng, p + 1u, stmt_semi) : 1u;
                        dims[0] = blen / esz + 1u;
                    }
                    else if (!is_static && kinds[p + 1u] == WF_TOK_LBRACE)
                    {
                        uint32_t count_ty = dty;
                        for (int di = (int)nd - 1; di >= 1; di -= 1)
                        {
                            count_ty = wf_make_array_type_cold(eng, count_ty, dims[di]);
                        }
                        dims[0] = wf_count_unsized_elems_cold(eng, count_ty, p + 1u, stmt_semi);
                    }
                }
                const uint8_t dex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u) | (top_v ? 16u : 0u));
                wf_set_ty_extra(eng, vid, dex);
                uint32_t elem_ty = pre_unsized ? eng->arr_info[wf_ty_arr_id(dty)].elem_type : dty;
                for (int di = (int)nd - 1; di >= 1; di -= 1)
                {
                    elem_ty = wf_make_array_type_cold(eng, elem_ty, dims[di]);
                }
                uint32_t var_ty = nd > 0u ? wf_make_array_type_cold(eng, elem_ty, dims[0]) : dty;
                if (pre_unsized && !is_static && p + 1u < stmt_semi && kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_LBRACE)
                {
                    var_ty = wf_make_array_type_cold(eng, elem_ty, wf_count_unsized_elems_cold(eng, elem_ty, p + 1u, stmt_semi));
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
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA)
                    {
                        p += 1u;
                    }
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
                                if (bsz > 0u)
                                {
                                    memset(eng->tdata + toff, 0, bsz);
                                }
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
                                    if (toff + bsz <= eng->tdata_cap)
                                    {
                                        memset(eng->tdata + toff + wr, 0, bsz - wr);
                                    }
                                    else
                                    {
                                        wf_fail_cold(eng, "tdata section capacity exceeded");
                                    }
                                }
                            }
                            const uint32_t fsz = wr > bsz ? wr : bsz;
                            bool all_zero = true;
                            for (uint32_t zi = 0u; zi < fsz && toff + zi < eng->tdata_cap; zi += 1u)
                            {
                                if (eng->tdata[toff + zi] != 0u)
                                {
                                    all_zero = false;
                                    break;
                                }
                            }
                            if (all_zero)
                            {
                                const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                                const uint32_t zsz = fsz > 0u ? fsz : 1u;
                                eng->tbss_used = wf_section_end(eng, boff, zsz);
                                sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TBSS, boff, zsz, STB_LOCAL, STT_TLS);
                            }
                            else
                            {
                                if (toff + fsz > eng->tdata_used)
                                {
                                    eng->tdata_used = toff + fsz;
                                }
                                sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TDATA, toff, fsz, STB_LOCAL, STT_TLS);
                            }
                        }
                        else
                        {
                            const uint32_t doff = (eng->data_used + 15u) & ~15u;
                            if (doff + bsz <= eng->data_cap)
                            {
                                if (bsz > 0u)
                                {
                                    memset(eng->data_sec + doff, 0, bsz);
                                }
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
                                    if (doff + bsz <= eng->data_cap)
                                    {
                                        memset(eng->data_sec + doff + wr, 0, bsz - wr);
                                    }
                                    else
                                    {
                                        wf_fail_cold(eng, "data section capacity exceeded");
                                    }
                                }
                            }
                            const uint32_t fsz = wr > bsz ? wr : bsz;
                            if (doff + fsz > eng->data_used)
                            {
                                eng->data_used = doff + fsz;
                            }
                            sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_DATA, doff, fsz, STB_LOCAL, STT_OBJECT);
                        }
                    }
                    else if (is_tls)
                    {
                        const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                        const uint32_t fsz = bsz > 0u ? bsz : 1u;
                        eng->tbss_used = wf_section_end(eng, boff, fsz);
                        sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_TBSS, boff, fsz, STB_LOCAL, STT_TLS);
                    }
                    else
                    {
                        const uint32_t boff = (eng->bss_used + 15u) & ~15u;
                        const uint32_t fsz = bsz > 0u ? bsz : 1u;
                        eng->bss_used = wf_section_end(eng, boff, fsz);
                        sym_idx = wf_add_sym_id(eng, vid, BUSTER_WF_SH_BSS, boff, fsz, STB_LOCAL, STT_OBJECT);
                    }
                    // Store local static sym_idx in WfBind[32:63] so we NEVER clobber a file-scope global of the same name!
                    wf_bind_push(eng, vid, wf_bind_sym(is_tls ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, var_ty) | ((uint64_t)sym_idx << 32));
                    if (p < stmt_semi && kinds[p] == WF_TOK_COMMA)
                    {
                        p += 1u;
                    }
                    continue;
                }
                const bool is_i128 = wf_ty_is_i128(var_ty);
                const bool is_ld = wf_ty_is_ldouble(var_ty);
                const bool has_brace_init = p + 1u < stmt_semi && kinds[p] == WF_TOK_ASSIGN && kinds[p + 1u] == WF_TOK_LBRACE;
                const uint32_t nc = eng->fn_next_callee;
                const bool promote_reg = !is_arr && !is_st && !is_i128 && !is_ld && !top_v && !has_brace_init && nc < used_callee &&
                                         (nc < 4u || (var_ty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
                                         !wf_is_addr_taken_fast(eng, vid);
                uint8_t preg = 0xffu;
                int32_t slot_off = 0;
                const uint32_t total_sz = (bsz + 7u) & ~7u;
                const uint32_t slot_sz = total_sz < 8u ? 8u : total_sz;
                if (promote_reg)
                {
                    preg = wf_callee_regs[nc];
                    wf_bind_push(eng, vid, wf_bind_local_reg(preg, var_ty));
                    const uint32_t nnc = nc + 1u;
                    eng->fn_next_callee = (uint8_t)nnc;
                    if (nnc > eng->fn_peak_callee)
                    {
                        eng->fn_peak_callee = (uint8_t)nnc;
                    }
                }
                else
                {
                    if (total_sz >= 16u)
                    {
                        eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                    }
                    slot_off = wf_frame_sub(eng, slot_sz);
                    wf_bind_push(eng, vid, wf_bind_local_stack(slot_off, var_ty));
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_ASSIGN)
                {
                    p += 1u;
                    const uint32_t arr_esz = is_arr ? wf_type_byte_size(eng, wf_ty_deref_ext(eng, var_ty)) : 0u;
                    if (p < stmt_semi && (kinds[p] == WF_TOK_LBRACE ||
                                          (is_arr && (arr_esz == 1u || arr_esz == 2u || arr_esz == 4u) && kinds[p] == WF_TOK_STR)))
                    {
                        if (!eng->failed)
                        {
                            // Statement boundaries (and wf_eval_stmt_expr_cold's save_mask) guarantee rdi/rcx/rax are dead here.
                            wf_emit_zero_slot_cold(eng, slot_off, slot_sz, 0u);
                            wf_init_local_mem_cold(eng, slot_off, var_ty, &p, stmt_semi);
                        }
                        else
                        {
                            p = stmt_semi;
                        }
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
                            if (!wf_ty_is_ldouble(wf_val_type(iv)))
                            {
                                iv = wf_emit_ldouble_cast_cold(eng, iv, var_ty, WF_REG_RAX);
                            }
                            const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
                            wf_emit_ldouble_copy_cold(eng, WF_REG_RBP, slot_off, sbase, wf_val_disp(iv));
                        }
                        else if (is_i128)
                        {
                            WfVal iv = wf_lower_expr_slice(eng, es, p, WF_REG_RAX);
                            if (!wf_ty_is_i128(wf_val_type(iv)))
                            {
                                iv = wf_emit_i128_cast_cold(eng, iv, var_ty, WF_REG_RAX);
                            }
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
                            if ((var_ty & ~7u) == 0u && (var_ty & 3u) < 2u)
                            {
                                wf_emit_narrow_warm(eng, var_ty, preg);
                            }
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
            if (p < stmt_semi && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            if (p == old_p)
            {
                p += 1u;
            }
    }
    return stmt_semi < body_end ? stmt_semi + 1u : body_end;
}

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_lower_local_decl_cold(WfEngine* eng, uint32_t p)
{
    uint32_t result;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t body_end = eng->fn_body_end;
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
        if (is_typedef)
        {
            uint32_t stmt_semi = wf_next_bit(tile->semi_mask, p, body_end);
            while (stmt_semi < body_end && bdepths[stmt_semi] != decl_bd)
            {
                stmt_semi = wf_next_bit(tile->semi_mask, stmt_semi + 1u, body_end);
            }
            while (p < stmt_semi)
            {
                const uint32_t old_p = p;
                uint32_t ty = base_ty;
                bool top_c = (base_ex & 8u) != 0u;
                bool top_v = (base_ex & 16u) != 0u;
                bool ptr_c = (base_ex & 1u) != 0u;
                while (p < stmt_semi && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT || kinds[p] == WF_TOK_KW_VOLATILE))
                {
                    if (kinds[p] == WF_TOK_STAR)
                    {
                        ptr_c = top_c;
                        top_c = false;
                        top_v = false;
                        ty = wf_ty_ptr(ty, 0u);
                    }
                    else if (kinds[p] == WF_TOK_KW_CONST)
                    {
                        top_c = true;
                    }
                    else if (kinds[p] == WF_TOK_KW_VOLATILE)
                    {
                        top_v = true;
                    }
                    p += 1u;
                }
                const uint8_t tex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u) | (top_v ? 16u : 0u));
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
                            if (dv > 0)
                            {
                                d = wf_array_dim(eng, dv);
                            }
                        }
                        if (p < stmt_semi && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        if (nd < 8u)
                        {
                            dims[nd++] = d;
                        }
                    }
                    for (int di = (int)nd - 1; di >= 0; di -= 1)
                    {
                        ty = wf_make_array_type_cold(eng, ty, dims[di]);
                    }
                    wf_bind_push(eng, tid, wf_bind_sym(WF_SYM_TYPEDEF, ty));
                    wf_set_ty_extra(eng, tid, tex);
                }
                if (p < stmt_semi && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                    continue;
                }
                if (p == old_p)
                {
                    p += 1u;
                }
            }
            result = stmt_semi < body_end ? stmt_semi + 1u : body_end;
        }
        else
        {
            result = wf_lower_local_decl_loop_cold(eng, p, decl_bd, base_ty, base_ex, is_static, is_extern, is_tls);
        }
    }
    else
    {
        result = p + 1u;
    }
    return result;
}

BUSTER_WF_WARM_OZ
static void wf_scan_addr_taken_cold(WfEngine* eng, uint32_t body_start, uint32_t body_end)
{
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t* const addr_taken_ids = eng->addr_taken_ids;
    uint32_t nat = 0u;
    uint64_t bloom = 0u;
    const uint32_t s = body_start + 1u;
    if (s + 1u >= body_end)
    {
        eng->fn_at_bloom = 0u;
        eng->fn_nat = 0u;
    }
    else
    {
        const uint32_t end_w = (body_end + 63u) >> 6;
        uint32_t w = s >> 6;
        uint64_t bits = tile->amp_mask[w] & (~UINT64_C(0) << (s & 63u));
        for (; !done;)
        {
            while (bits != 0u)
            {
                const uint32_t ai = (w << 6) + (uint32_t)__builtin_ctzll(bits);
                if (ai + 1u >= body_end)
                {
                    eng->fn_at_bloom = bloom;
                    eng->fn_nat = (uint8_t)nat;
                    done = true;
                    break;
                }
                const uint8_t pk = kinds[ai - 1u];
                // Never exclude WF_TOK_RPAREN so casts like `(void*)&x` ALWAYS mark `x` address-taken!
                const bool is_bin_amp = (pk == WF_TOK_IDENT || pk == WF_TOK_INT || pk == WF_TOK_INT64 ||
                                         pk == WF_TOK_RBRACKET || pk == WF_TOK_INC || pk == WF_TOK_DEC);
                if (!is_bin_amp)
                {
                    // Direct-pointee address-taken precision (#5278):
                    // After `&` and `lp` opening `(`, an identifier `q` followed by at most `lp` closing `)` and then
                    // `->` or `[` (`&p->f`, `&p->a.b`, `&p[i]`, `&(p->f)`, `&((p)[i])`, `&((p))->f`) addresses the
                    // pointee/element rather than `q` itself and only reads `q` (pointer or integer index).
                    // Invariant: all 4 register-allocation sites (`wf_lower_function`, `wf_bind_params_slow_cold`,
                    // `wf_stmt_local_decl_warm`, `wf_lower_local_decl_loop_cold`) unconditionally stack-allocate local
                    // arrays (`BUSTER_WF_TY_ARRAY`), structs/unions, and GCC vectors (`BUSTER_WF_TY_STRUCT` without
                    // pointer bits) regardless of `addr_taken`, while array parameters decay to pointers
                    // (`wf_ty_decay_array`) and pointer-to-array (`BUSTER_WF_TY_COMPLEX_ARR`) keeps
                    // `BUSTER_WF_TY_PTR_MASK` and lives safely in a non-r12 register.
                    // Closing `)` skips are capped at `lp` so `(&p)[0]`, `(&(p))[0]`, and `(&((p)))[0]` stop at the
                    // outer `)` and still mark `p`. Struct member `.` (`&s.f`, `&(s.f)`, `&((s.f))`) and bare/parens
                    // `&p`, `&(p)`, `&((p))` stay marked; an inner `&p` (e.g. `&p[foo(&p)]`, `&(&p)[0]`) has its own
                    // bit in `amp_mask` and marks `p` independently. Missing a mark leaves a variable in a register
                    // and is wrong code; an extra one costs a frame slot.
                    uint32_t aid = 0u;
                    uint32_t q = ai + 1u;
                    while (q < body_end && kinds[q] == WF_TOK_LPAREN)
                    {
                        q += 1u;
                    }
                    if (q < body_end && kinds[q] == WF_TOK_IDENT)
                    {
                        const uint32_t lp = q - (ai + 1u);
                        uint32_t r = q + 1u;
                        uint32_t closed = 0u;
                        while (closed < lp && r < body_end && kinds[r] == WF_TOK_RPAREN)
                        {
                            r += 1u;
                            closed += 1u;
                        }
                        const uint8_t rk = r < body_end ? kinds[r] : WF_TOK_EOF;
                        const bool pointee = (rk == WF_TOK_ARROW || rk == WF_TOK_LBRACKET);
                        if (!pointee && (lp <= 1u || closed == lp || rk == WF_TOK_DOT))
                        {
                            aid = datas[q];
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
                                eng->fn_at_bloom = ~UINT64_C(0);
                                eng->fn_nat = 255u;
                                done = true;
                                break;
                            }
                        }
                    }
                }
                bits &= bits - 1u;
            }
            if (!done)
            {
                w += 1u;
                if (w >= end_w)
                {
                    break;
                }
                bits = tile->amp_mask[w];
            }
        }
        if (!done)
        {
            eng->fn_at_bloom = bloom;
            eng->fn_nat = (uint8_t)nat;
        }
    }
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
        (void)wf_lower_expr_slice(eng, init_s, init_e, WF_REG_RAX);
    }
    return eng->fn_next_slot;
}

BUSTER_WF_PRESERVE_COLD_OZ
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
            if (p < body_end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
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
BUSTER_WF_PRESERVE_COLD_OZ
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
        if (fr.kind != 4u && fr.undo_mark < eng->undo_count)
        {
            wf_bind_pop_to(eng, fr.undo_mark);
        }
        if (fr.kind == 1u && p < body_end && kinds[p] == WF_TOK_KW_ELSE)
        {
            const uint32_t lbl_after = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_after));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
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
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
        }
        else if (fr.kind == 4u)
        {
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)eng->ctrl_cont_lbl[idx]));
            if (fr.step_start < fr.step_end)
            {
                (void)wf_lower_expr_slice(eng, fr.step_start, fr.step_end, WF_REG_RAX);
            }
            if (fr.undo_mark < eng->undo_count)
            {
                wf_bind_pop_to(eng, fr.undo_mark);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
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

BUSTER_WF_WARM_OZ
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
            if (is_local)
            {
                eng->local_sym_count += 1u;
            }
            else
            {
                eng->local_sym_count -= 1u;
            }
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
    const uint64_t static_bit = (is_static && !eng->emitting_deferred) ? BUSTER_WF_FUNC_STATIC_BIT : 0u;
    wf_set_bind(eng, fn_id, wf_bind_sym(WF_SYM_FUNC, ret_type) | sig_hi | static_bit);
    eng->stats.total_funcs += 1u;
}

// Outlined `}` handler for `for`-step, `do-while`, or `switch` (cold -Oz, out of L1I!).
BUSTER_WF_PRESERVE_COLD_OZ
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
        if (fr.kind != 4u && fr.undo_mark < eng->undo_count)
        {
            wf_bind_pop_to(eng, fr.undo_mark);
        }
        if (fr.kind == 1u)
        {
            if (p < body_end && kinds[p] == WF_TOK_KW_ELSE)
            {
                const uint32_t lbl_after = eng->label_count++;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_after));
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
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
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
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
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                            wf_emit_mop_fast(eng, wf_mop_pack(op_i, 2u, WF_REG_RAX, 0u, 0u, 0u, iv));
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, sl));
                        }
                    }
                    else
                    {
                        (void)wf_lower_expr_slice(eng, ss, se, WF_REG_RAX);
                    }
                }
                else
                {
                    (void)wf_lower_expr_slice(eng, ss, se, WF_REG_RAX);
                }
            }
            if (fr.undo_mark < eng->undo_count)
            {
                wf_bind_pop_to(eng, fr.undo_mark);
            }
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)fr.lbl_head));
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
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

BUSTER_WF_PRESERVE_COLD_OZ
static uint32_t wf_lower_break_cont_cold(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp, bool is_break)
{
    p += 1u;
    if (p < body_end && eng->tile->kind[p] == WF_TOK_SEMI)
    {
        p += 1u;
    }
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

// Outlined rare statement dispatcher (FOR/DO/SWITCH/CASE/DEFAULT/GOTO/BREAK/CONTINUE/general-decl/rare-expr-stmt).
BUSTER_WF_PRESERVE_COLD_OZ
static uint64_t wf_lower_stmt_other_cold(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    uint64_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    WfCtrlFrame* const ctrl = eng->ctrl;
    const uint32_t body_end = eng->fn_body_end;
    const uint8_t k = kinds[p];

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
            while (p < body_end && bdepths[p] != for_bd)
            {
                p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
            }
            const uint32_t init_e = p;
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (init_s < init_e)
            {
                if (init_e == init_s + 4u && kinds[init_s] == WF_TOK_KW_INT &&
                    kinds[init_s + 1u] == WF_TOK_IDENT && kinds[init_s + 2u] == WF_TOK_ASSIGN &&
                    kinds[init_s + 3u] == WF_TOK_INT)
                {
                    next_slot -= 8;
                    wf_bind_push(eng, datas[init_s + 1u], wf_bind_local_stack(next_slot, wf_ty_scalar(2u, false)));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_MOV_RI32, 2u, WF_REG_RAX, 0u, 0u, 0u, (int32_t)datas[init_s + 3u]));
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 2u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, next_slot));
                }
                else
                {
                    next_slot = wf_lower_for_init_cold(eng, init_s, init_e, next_slot);
                }
                eng->fn_next_slot = next_slot;
            }
            const uint32_t cond_s = p;
            p = wf_next_bit(tile->semi_mask, p, body_end);
            while (p < body_end && bdepths[p] != for_bd)
            {
                p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
            }
            const uint32_t cond_e = p;
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            const uint32_t step_s = p;
            if (step_s + 3u < body_end && kinds[step_s + 3u] == WF_TOK_RPAREN && pdepths[step_s + 3u] < pd)
            {
                p = step_s + 3u;
            }
            else
            {
                while (p < body_end && pdepths[p] >= pd)
                {
                    p += 1u;
                }
            }
            const uint32_t step_e = p;
            if (p < body_end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }

            const uint32_t lbl_head = eng->label_count++;
            const uint32_t lbl_cont = eng->label_count++;
            const uint32_t lbl_end = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_head));
            if (cond_s < cond_e)
            {
                wf_emit_branch_if_false(eng, cond_s, cond_e, lbl_end);
            }
            uint8_t top_bd = 255u;
            if (BUSTER_UNLIKELY(ctrl_sp >= BUSTER_WF_MAX_CONTROL))
            {
                wf_fail_cold(eng, "control stack capacity exceeded");
                result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
            else
            {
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
                result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
        }
        else
        {
            const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
        }
    }
    else
    {
        if (k == WF_TOK_KW_DO)
        {
            p += 1u;
            const uint32_t lbl_head = eng->label_count++;
            const uint32_t lbl_cont = eng->label_count++;
            const uint32_t lbl_end = eng->label_count++;
            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl_head));
            uint8_t top_bd = 255u;
            if (BUSTER_UNLIKELY(ctrl_sp >= BUSTER_WF_MAX_CONTROL))
            {
                wf_fail_cold(eng, "control stack capacity exceeded");
                result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
            else
            {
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
                result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            }
        }
        else
        {
            if (k == WF_TOK_KW_SWITCH)
            {
                p += 1u;
                if (p < body_end && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd = pdepths[p];
                    const uint32_t cs = p + 1u;
                    p = wf_find_rparen_depth(tile->rparen_mask, pdepths, cs, body_end, pd);
                    const uint32_t ce = p;
                    if (p < body_end && kinds[p] == WF_TOK_RPAREN)
                    {
                        p += 1u;
                    }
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
                        eng->fn_pad0 |= 1u;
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
                    if (BUSTER_UNLIKELY(ctrl_sp >= BUSTER_WF_MAX_CONTROL))
                    {
                        wf_fail_cold(eng, "control stack capacity exceeded");
                        result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
                    }
                    else
                    {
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
                        result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
                    }
                }
                else
                {
                    const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                    result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                }
            }
            else
            {
                if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT)
                {
                    const uint32_t lbl = eng->label_count++;
                    if (k == WF_TOK_KW_CASE)
                    {
                        p += 1u;
                        const int64_t val = wf_eval_const_expr_cold(eng, p, body_end, &p);
                        if (p < body_end && kinds[p] == WF_TOK_COLON)
                        {
                            p += 1u;
                        }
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
                        if (p < body_end && kinds[p] == WF_TOK_COLON)
                        {
                            p += 1u;
                        }
                        if (eng->switch_depth > 0u)
                        {
                            eng->switch_stack[eng->switch_depth - 1u].default_lbl = lbl;
                        }
                    }
                    wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)lbl));
                    const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                    result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                }
                else
                {
                    if (k == WF_TOK_KW_STATIC_ASSERT)
                    {
                        p = wf_next_bit(tile->semi_mask, p, body_end);
                        if (p < body_end && kinds[p] == WF_TOK_SEMI)
                        {
                            p += 1u;
                        }
                        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                        result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                    }
                    else
                    {
                        if (k == WF_TOK_PRAGMA_PACK)
                        {
                            wf_apply_pragma_pack(eng, datas[p]);
                            const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
                        }
                        else
                        {
                            if (k == WF_TOK_KW_EXTENSION)
                            {
                                const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                                result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
                            }
                            else
                            {
                                if (k == WF_TOK_KW_ATTRIBUTE)
                                {
                                    wf_skip_attr_cold(eng, &p, body_end, NULL);
                                    const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                                    result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                                }
                                else
                                {
                                    if (k == WF_TOK_KW_ASM)
                                    {
                                        p = wf_lower_inline_asm_cold(eng, p, body_end);
                                        const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                                        if (BUSTER_UNLIKELY(top_bd == 255u))
                                        {
                                            result = wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
                                        }
                                        else
                                        {
                                            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                                        }
                                    }
                                    else
                                    {
                                        if (k == WF_TOK_KW_GOTO)
                                        {
                                            const uint8_t stmt_bd = bdepths[p];
                                            p += 1u;
                                            if (p < body_end && kinds[p] == WF_TOK_STAR)
                                            {
                                                eng->fn_pad0 |= 2u;
                                                const uint32_t es = p + 1u;
                                                uint32_t semi = wf_next_bit(tile->semi_mask, es, body_end);
                                                while (semi < body_end && bdepths[semi] != stmt_bd)
                                                {
                                                    semi = wf_next_bit(tile->semi_mask, semi + 1u, body_end);
                                                }
                                                if (semi > es)
                                                {
                                                    const WfVal tv = wf_lower_expr_slice(eng, es, semi, WF_REG_RAX);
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
                                            if (p < body_end && kinds[p] == WF_TOK_SEMI)
                                            {
                                                p += 1u;
                                            }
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
                                            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)(p + 1u);
                                            done = true;
                                        }
                                        else if (k == WF_TOK_KW_BREAK || k == WF_TOK_KW_CONTINUE)
                                        {
                                            p = wf_lower_break_cont_cold(eng, p, body_end, ctrl_sp, k == WF_TOK_KW_BREAK);
                                        }
                                        else if (wf_can_start_type(eng, k, datas[p]))
                                        {
                                            p = wf_lower_local_decl_cold(eng, p);
                                        }
                                        else
                                        {
                                            const uint32_t before = p;
                                            p = wf_eval_expr(eng, p, 0x40u).next_p;
                                            if (p < body_end && kinds[p] == WF_TOK_SEMI)
                                            {
                                                p += 1u;
                                            }
                                            else if (p == before)
                                            {
                                                p += 1u;
                                            }
                                        }
                                        if (!done)
                                        {
                                            const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
                                            if (BUSTER_UNLIKELY(top_bd == 255u))
                                            {
                                                result = wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
                                            }
                                            else
                                            {
                                                result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Compact warm statement handler (.text.wf_warm_be): catches ~90% of non-core statements (break/continue/goto/case/for)
// without touching 4.7 KB wf_lower_stmt_other_cold or 1.7 KB wf_eval_const_expr_cold!
BUSTER_WF_WARM_OZ
static uint64_t wf_stmt_ctrl_warm(WfEngine* eng, uint32_t p, uint32_t ctrl_sp)
{
    uint64_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint8_t* const pdepths = tile->paren_depth;
    const uint32_t* const datas = tile->data;
    WfCtrlFrame* const ctrl = eng->ctrl;
    const uint32_t body_end = eng->fn_body_end;
    const uint8_t k = kinds[p];

    if (k == WF_TOK_KW_BREAK || k == WF_TOK_KW_CONTINUE)
    {
        const bool is_brk = (k == WF_TOK_KW_BREAK);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        for (int c = (int)ctrl_sp - 1; c >= 0; c -= 1)
        {
            const uint8_t ck = ctrl[c].kind;
            if (is_brk ? (ck == 3u || ck == 4u || ck == 6u || ck == 7u) : (ck == 3u || ck == 4u || ck == 6u))
            {
                const uint32_t target = is_brk ? ctrl[c].lbl_end : (ck == 3u ? ctrl[c].lbl_head : eng->ctrl_cont_lbl[c]);
                wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), target);
                break;
            }
        }
    }
    else if (k == WF_TOK_KW_GOTO && p + 1u < body_end && kinds[p + 1u] == WF_TOK_IDENT)
    {
        const uint32_t lbl = wf_get_goto_label_cold(eng, datas[p + 1u]);
        wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), lbl);
        p += 2u;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
    }
    else if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT)
    {
        int64_t val = 0;
        uint32_t np = p + 1u;
        bool fast = (k == WF_TOK_KW_DEFAULT);
        if (!fast && np + 1u < body_end)
        {
            if ((kinds[np] == WF_TOK_INT || kinds[np] == WF_TOK_CHAR) && kinds[np + 1u] == WF_TOK_COLON)
            {
                val = (int64_t)(int32_t)datas[np];
                np += 1u;
                fast = true;
            }
            else if (kinds[np] == WF_TOK_MINUS && np + 2u < body_end && kinds[np + 1u] == WF_TOK_INT && kinds[np + 2u] == WF_TOK_COLON)
            {
                val = -(int64_t)(int32_t)datas[np + 1u];
                np += 2u;
                fast = true;
            }
            else if (kinds[np] == WF_TOK_IDENT && kinds[np + 1u] == WF_TOK_COLON)
            {
                const WfBind cb = eng->binds[datas[np]];
                if (wf_bind_is_fast(cb) && wf_val_is_imm(cb))
                {
                    val = (int64_t)wf_val_disp(cb);
                    np += 1u;
                    fast = true;
                }
            }
        }
        if (!fast)
        {
            result = wf_lower_stmt_other_cold(eng, p, ctrl_sp);
            done = true;
        }
        else
        {
            if (np < body_end && kinds[np] == WF_TOK_COLON)
            {
                np += 1u;
            }
            const uint32_t lbl = eng->label_count++;
            if (k == WF_TOK_KW_CASE)
            {
                if (eng->switch_case_count < 2048u)
                {
                    eng->switch_cases[eng->switch_case_count++] = (WfSwitchCase){ .val = val, .label_id = lbl };
                }
                else
                {
                    wf_fail_cold(eng, "switch case table capacity exceeded");
                }
            }
            else if (eng->switch_depth > 0u)
            {
                eng->switch_stack[eng->switch_depth - 1u].default_lbl = lbl;
            }
            wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl);
            const uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)np;
            done = true;
        }
    }
    else if (k == WF_TOK_KW_FOR && p + 1u < body_end && kinds[p + 1u] == WF_TOK_LPAREN)
    {
        p += 1u;
        const uint8_t pd = pdepths[p];
        const uint8_t for_bd = bdepths[p];
        const uint32_t for_undo = eng->undo_count;
        p += 1u;
        const uint32_t init_s = p;
        p = wf_next_bit(tile->semi_mask, p, body_end);
        while (p < body_end && bdepths[p] != for_bd)
        {
            p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
        }
        const uint32_t init_e = p;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        if (init_s < init_e)
        {
            if (wf_can_start_type(eng, kinds[init_s], datas[init_s]))
            {
                eng->fn_next_slot = wf_lower_for_init_cold(eng, init_s, init_e, eng->fn_next_slot);
            }
            else
            {
                (void)wf_lower_expr_slice(eng, init_s, init_e, WF_REG_RAX);
            }
        }
        const uint32_t cond_s = p;
        p = wf_next_bit(tile->semi_mask, p, body_end);
        while (p < body_end && bdepths[p] != for_bd)
        {
            p = wf_next_bit(tile->semi_mask, p + 1u, body_end);
        }
        const uint32_t cond_e = p;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        const uint32_t step_s = p;
        while (p < body_end && pdepths[p] >= pd)
        {
            p += 1u;
        }
        const uint32_t step_e = p;
        if (p < body_end && kinds[p] == WF_TOK_RPAREN)
        {
            p += 1u;
        }

        const uint32_t lbl_head = eng->label_count++;
        const uint32_t lbl_cont = eng->label_count++;
        const uint32_t lbl_end = eng->label_count++;
        wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl_head);
        if (cond_s < cond_e)
        {
            wf_emit_branch_if_false(eng, cond_s, cond_e, lbl_end);
        }
        uint8_t top_bd = 255u;
        if (BUSTER_UNLIKELY(ctrl_sp >= BUSTER_WF_MAX_CONTROL))
        {
            wf_fail_cold(eng, "control stack capacity exceeded");
            result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            done = true;
        }
        else
        {
            eng->ctrl_cont_lbl[ctrl_sp] = lbl_cont;
            if (p < body_end && kinds[p] == WF_TOK_LBRACE)
            {
                top_bd = bdepths[p++];
            }
            wf_ctrl_push(&ctrl[ctrl_sp++], 4u, top_bd, lbl_head, lbl_end, step_s, step_e, for_undo);
            result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
            done = true;
        }
    }
    else
    {
        result = wf_lower_stmt_other_cold(eng, p, ctrl_sp);
        done = true;
    }
    if (!done)
    {
        uint32_t top_bd = ctrl_sp > 0u ? (uint32_t)ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        if (BUSTER_UNLIKELY(top_bd == 255u))
        {
            result = wf_close_single_stmt_ctrl_cold(eng, p, body_end, ctrl_sp);
        }
        else
        {
            result = ((uint64_t)((ctrl_sp << 8) | top_bd) << 32) | (uint64_t)p;
        }
    }
    return result;
}

// Compact warm `for`-step `}` handler (.text.wf_warm_be); `do-while`/`switch` fall to .text.unlikely.
BUSTER_WF_WARM_OZ
static uint64_t wf_close_brace_for_warm(WfEngine* eng, uint32_t p, uint32_t body_end, uint32_t ctrl_sp, uint8_t closed_d)
{
    uint64_t result;
    WfCtrlFrame* const ctrl = eng->ctrl;
    if (BUSTER_UNLIKELY(ctrl[ctrl_sp - 1u].kind != 4u))
    {
        result = wf_close_brace_slow_cold(eng, p, body_end, ctrl_sp, closed_d);
    }
    else
    {
        const uint32_t idx = --ctrl_sp;
        const WfCtrlFrame fr = ctrl[idx];
        wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), eng->ctrl_cont_lbl[idx]);
        if (fr.step_start < fr.step_end)
        {
            (void)wf_lower_expr_slice(eng, fr.step_start, fr.step_end, WF_REG_RAX);
        }
        if (fr.undo_mark < eng->undo_count)
        {
            wf_bind_pop_to(eng, fr.undo_mark);
        }
        wf_em_raw(eng, WF_MOP_JMP_REL32 | (2u << 6) | (BUSTER_WF_MOP_FLAG_BRANCH << 20), fr.lbl_head);
        wf_em_raw(eng, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), fr.lbl_end);
        const uint8_t top_bd = ctrl_sp > 0u ? ctrl[ctrl_sp - 1u].target_bdepth : 0u;
        if (top_bd >= closed_d)
        {
            result = wf_close_brace_slow_cold(eng, p, body_end, ctrl_sp, closed_d);
        }
        else
        {
            result = ((uint64_t)((ctrl_sp << 8) | (uint32_t)top_bd) << 32) | (uint64_t)p;
        }
    }
    return result;
}

// Comprehensive warm local declaration handler (.text.wf_warm_be, ~900 B):
// Uses shared wf_parse_fast_type_warm; handles scalars, pointers, uninit structs, and multi-declarators!
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_stmt_local_struct_init_cold(WfEngine* eng, uint32_t q, uint32_t ty, uint32_t st_bsz, int32_t slot_off)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    WfVal iv;
    if (kinds[q] == WF_TOK_IDENT && (kinds[q + 1u] == WF_TOK_SEMI || kinds[q + 1u] == WF_TOK_COMMA) &&
        wf_bind_is_fast(eng->binds[datas[q]]) && wf_val_is_lval(eng->binds[datas[q]]) &&
        wf_val_type(eng->binds[datas[q]]) == ty)
    {
        iv = eng->binds[datas[q++]];
    }
    else
    {
        const WfExprOut er = wf_eval_expr(eng, q, 0u);
        iv = er.v;
        q = er.next_p;
    }
    const uint8_t sbase = wf_val_is_stack(iv) ? WF_REG_RBP : wf_val_reg(iv);
    const int32_t sdisp = wf_val_disp(iv);
    if ((st_bsz == 8u || st_bsz == 16u) && sbase != WF_REG_RSP)
    {
        const uint8_t tmp = (sbase == WF_REG_R11) ? WF_REG_RAX : WF_REG_R11;
        wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), tmp, sbase, sdisp);
        wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), tmp, WF_REG_RBP, slot_off);
        if (st_bsz == 16u)
        {
            wf_em_d(eng, WF_MOP_LOAD_DISP | (3u << 6), tmp, sbase, sdisp + 8);
            wf_em_d(eng, WF_MOP_STORE_DISP | (3u << 6), tmp, WF_REG_RBP, slot_off + 8);
        }
    }
    else
    {
        wf_emit_rep_movsb_cold(eng, WF_REG_RBP, slot_off, sbase, sdisp, st_bsz);
    }
    return q;
}

BUSTER_WF_WARM_OZ
static uint32_t wf_stmt_local_decl_warm(WfEngine* eng, uint32_t p)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint8_t* const bdepths = tile->brace_depth;
    const uint32_t* const datas = tile->data;
    const uint32_t body_end = eng->fn_body_end;
    const uint32_t decl_start = p;
    const uint8_t decl_bd = bdepths[decl_start];
    uint32_t q = p;
    uint8_t saved_base_ex = 0u;
    uint32_t base_ty = UINT32_MAX;
    if (kinds[q] == WF_TOK_KW_INT && q + 1u < body_end && kinds[q + 1u] != WF_TOK_KW_CONST && kinds[q + 1u] != WF_TOK_KW_VOLATILE)
    {
        base_ty = 2u;
        q += 1u;
    }
    else
    {
        const uint64_t tr = wf_parse_fast_type_warm(eng, q, body_end);
        if (BUSTER_UNLIKELY(tr == UINT64_MAX))
        {
            result = wf_lower_local_decl_cold(eng, decl_start);
            done = true;
        }
        else
        {
            q = (uint32_t)(tr >> 32);
            saved_base_ex = (uint8_t)(tr >> 24);
            base_ty = (uint32_t)tr & BUSTER_WF_TY_MASK;
        }
    }
    if (!done)
    {
        const bool top_c = (saved_base_ex & 8u) != 0u;
        const bool top_v = (saved_base_ex & 16u) != 0u;
        const bool ptr_c = (saved_base_ex & 1u) != 0u;

        for (;;)
        {
            uint32_t ty = base_ty;
            bool lc = top_c;
            bool lv = top_v;
            bool lpc = ptr_c;
            while (q < body_end)
            {
                const uint8_t pk = kinds[q];
                if (pk == WF_TOK_STAR)
                {
                    lpc = lc;
                    lc = false;
                    lv = false;
                    ty = wf_ty_ptr_warm(ty);
                    q += 1u;
                }
                else if (pk == WF_TOK_KW_CONST)
                {
                    lc = true;
                    q += 1u;
                }
                else if (pk == WF_TOK_KW_VOLATILE)
                {
                    lv = true;
                    q += 1u;
                }
                else if (pk == WF_TOK_KW_RESTRICT)
                {
                    q += 1u;
                }
                else
                {
                    break;
                }
            }
            const uint8_t after = (q + 1u < body_end) ? kinds[q + 1u] : WF_TOK_EOF;
            const bool is_st = (ty & BUSTER_WF_TY_STRUCT) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u;
            const bool is_void0 = (ty & BUSTER_WF_TY_VOID) != 0u && (ty & BUSTER_WF_TY_PTR_MASK) == 0u;
            const uint32_t bad_asg = ((uint32_t)(q + 2u >= body_end) |
                                      (uint32_t)(kinds[q + 2u] == WF_TOK_LBRACE)) & (uint32_t)(after == WF_TOK_ASSIGN);
            if (BUSTER_UNLIKELY(q + 1u >= body_end || kinds[q] != WF_TOK_IDENT || is_void0 ||
                                 (wf_role_lut[after] & BUSTER_WF_ROLE_DECL_AFTER) == 0u || bad_asg != 0u))
            {
                result = (q == decl_start || p == decl_start)
                             ? wf_lower_local_decl_cold(eng, decl_start)
                             : wf_lower_local_decl_loop_cold(eng, p, decl_bd, base_ty, saved_base_ex, false, false, false);
                break;
            }
            const uint32_t vid = datas[q];
            const uint8_t dex = (uint8_t)((saved_base_ex & 6u) | (lpc ? 1u : 0u) | (lc ? 8u : 0u) | (lv ? 16u : 0u));
            if (BUSTER_UNLIKELY((dex | eng->ident_ty_extra[vid]) != 0u))
            {
                wf_set_ty_extra(eng, vid, dex);
            }
            uint8_t preg = 0xffu;
            int32_t slot_off = 0;
            uint32_t st_bsz = 0u;
            uint32_t nnc = eng->fn_next_callee;
            WfBind nb;
            if (BUSTER_UNLIKELY(is_st))
            {
                st_bsz = wf_type_byte_size(eng, ty);
                const uint32_t total_sz = (st_bsz + 7u) & ~7u;
                if (total_sz >= 16u)
                {
                    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                }
                (void)wf_frame_sub(eng, total_sz < 8u ? 8u : total_sz);
                slot_off = eng->fn_next_slot;
                nb = wf_bind_local_stack(slot_off, ty);
            }
            else
            {
                const uint32_t nc = nnc;
                const uint32_t ur = (uint32_t)(!lv) & (uint32_t)(nc < eng->fn_used_callee) &
                                    ((uint32_t)(nc < 4u) | (uint32_t)((ty & BUSTER_WF_TY_PTR_MASK) == 0u)) &
                                    (uint32_t)(!wf_is_addr_taken_fast(eng, vid));
                const uint8_t creg = wf_callee_regs[nc & 7u];
                nnc = nc + ur;
                const int32_t nslot = eng->fn_next_slot - (int32_t)((1u - ur) << 3);
                eng->fn_next_slot = nslot;
                slot_off = nslot;
                preg = ur != 0u ? creg : 0xffu;
                nb = ur != 0u ? wf_bind_local_reg(creg, ty) : wf_bind_local_stack(nslot, ty);
            }
            wf_bind_push(eng, vid, nb);
            eng->fn_next_callee = (uint8_t)nnc;
            const uint32_t pk = eng->fn_peak_callee;
            eng->fn_peak_callee = (uint8_t)(nnc > pk ? nnc : pk);
            if (after == WF_TOK_ASSIGN)
            {
                q += 2u;
                if (BUSTER_UNLIKELY(is_st))
                {
                    q = wf_stmt_local_struct_init_cold(eng, q, ty, st_bsz, slot_off);
                }
                else
                {
                    const uint8_t dst_r = preg != 0xffu ? preg : WF_REG_RAX;
                    WfVal iv;
                    if (kinds[q] == WF_TOK_INT && (kinds[q + 1u] == WF_TOK_SEMI || kinds[q + 1u] == WF_TOK_COMMA))
                    {
                        iv = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[q++]);
                    }
                    else
                    {
                        const WfExprOut er = wf_eval_expr(eng, q, (uint32_t)dst_r << 8);
                        iv = er.v;
                        q = er.next_p;
                    }
                    const uint32_t ity = wf_val_type(iv);
                    if (BUSTER_UNLIKELY(wf_ty_is_float(ty) || wf_ty_is_float(ity) || wf_ty_is_ldouble(ity) ||
                                         wf_ty_is_bool(ty) || wf_ty_is_i128(ity)))
                    {
                        iv = wf_emit_cast_cold(eng, iv, ty, dst_r);
                    }
                    const bool need_widen = wf_ty_size_log2(ty) == 3u && wf_ty_size_log2(ity) < 3u;
                    const bool is_reg_src = (iv & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u;
                    const uint8_t sr = preg != 0xffu ? preg : ((!need_widen && is_reg_src) ? wf_val_reg(iv) : WF_REG_RAX);
                    if (preg != 0xffu || need_widen || !is_reg_src)
                    {
                        wf_load_widen_warm(eng, iv, sr, need_widen);
                    }
                    if (preg == 0xffu)
                    {
                        wf_em_store(eng, ty & 3u, sr, WF_REG_RBP, slot_off);
                    }
                    else if (BUSTER_UNLIKELY((ty & ~7u) == 0u && (ty & 3u) < 2u))
                    {
                        wf_emit_narrow_warm(eng, ty, preg);
                    }
                }
                if (q < body_end && kinds[q] == WF_TOK_COMMA)
                {
                    q += 1u;
                    p = q;
                    continue;
                }
                result = (q < body_end && kinds[q] == WF_TOK_SEMI) ? (q + 1u) : q;
                break;
            }
            if (after == WF_TOK_COMMA)
            {
                q += 2u;
                p = q;
                continue;
            }
            result = q + 2u;
            break;
        }
    }
    return result;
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
        if (!wf_ty_is_ldouble(wf_val_type(rv)))
        {
            rv = wf_emit_ldouble_cast_cold(eng, rv, fty, WF_REG_RAX);
        }
        const uint8_t sbase = wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv);
        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, wf_val_disp(rv)); // fldt -> st(0)
    }
    else
    {
        if (wf_ty_is_i128(fty))
        {
            if (!wf_ty_is_i128(wf_val_type(rv)))
            {
                rv = wf_emit_i128_cast_cold(eng, rv, fty, WF_REG_RAX);
            }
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
        }
        else
        {
            const bool ret_is_st = (fty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
            if (ret_is_st)
            {
                const uint32_t sz = wf_type_byte_size(eng, fty);
                const uint32_t cls = wf_sysv_struct_class(eng, fty);
                const uint8_t sbase = wf_val_is_stack(rv) ? WF_REG_RBP : wf_val_reg(rv);
                const int32_t sdisp = wf_val_disp(rv);
                switch (cls)
                {
                    case WF_SYSV_X87:
                        wf_emit_x87_mem_cold(eng, 0xDBu, 5u, sbase, sdisp); // fldt -> st(0)
                        break;
                    case WF_SYSV_MEMORY:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_R11, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
                        wf_emit_rep_movsb_cold(eng, WF_REG_R11, 0, sbase, sdisp, sz);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
                        break;
                    case WF_SYSV_INT:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
                        break;
                    case WF_SYSV_INT_INT:
                        if (sbase == WF_REG_RDX)
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
                        }
                        else
                        {
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RDX, sbase, 0u, 0u, sdisp + 8));
                            wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
                        }
                        break;
                    case WF_SYSV_SSE:
                        wf_emit_xmm_mem_cold(eng, false, sz > 4u, 0u, sbase, sdisp);
                        break;
                    case WF_SYSV_SSE_SSE:
                        wf_emit_xmm_mem_cold(eng, false, true, 0u, sbase, sdisp);
                        wf_emit_xmm_mem_cold(eng, false, sz > 12u, 1u, sbase, sdisp + 8);
                        break;
                    case WF_SYSV_INT_SSE:
                        wf_emit_xmm_mem_cold(eng, false, sz > 12u, 0u, sbase, sdisp + 8);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp));
                        break;
                    case WF_SYSV_SSE_INT:
                        wf_emit_xmm_mem_cold(eng, false, true, 0u, sbase, sdisp);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp + 8));
                        break;
                    case WF_SYSV_PAD_INT:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, WF_REG_RAX, sbase, 0u, 0u, sdisp + 8));
                        break;
                    case WF_SYSV_PAD_SSE:
                        wf_emit_xmm_mem_cold(eng, false, sz > 12u, 0u, sbase, sdisp + 8);
                        break;
                    case WF_SYSV_VEC16:
                        wf_emit_vec_mem_cold(eng, false, 16u, 0u, sbase, sdisp);
                        break;
                    default:
                        break;
                }
            }
            else
            {
                if (wf_ty_is_float(fty))
                {
                    const WfVal cv = wf_emit_cast_cold(eng, rv, fty, WF_REG_RAX);
                    wf_emit_load_lval(eng, cv, WF_REG_RAX);
                    wf_emit_xmm_mov_gp_cold(eng, true, wf_ty_is_f64(fty), 0u, WF_REG_RAX);
                }
                else
                {
                    const WfVal cv = wf_emit_cast_cold(eng, rv, fty, WF_REG_RAX);
                    wf_emit_load_lval(eng, cv, WF_REG_RAX);
                }
            }
        }
    }
}

// Op-cache-locked (<= 4.2 KB) zero-canary, zero-&p-escape single-pass statement loop (#5098).
static inline __attribute__((always_inline)) void wf_lower_function_body_impl(
    WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end, bool check_flush, bool trace_on)
{
    BUSTER_UNUSED(trace_on);
    const uint8_t* const restrict kinds = tile->kind;
    const uint8_t* const restrict bdepths = tile->brace_depth;
    const uint32_t* const restrict datas = tile->data;
    eng->ctrl[0].target_bdepth = 0u;
    eng->ctrl[0].kind = 0u;
    uint32_t ctrl_st = UINT32_C(1) << 8; // (ctrl_sp << 8) | top_ctrl_bd; sentinel ctrl[0] eliminates csp>0 branches!

    while (p < body_end)
    {
        if (check_flush && BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 256u)))
        {
            wf_flush_mops_cold(eng);
        }

        const uint8_t k = kinds[p];

        // #1 hottest: IDENT (label, typedef local decl, ultra-tiny `x = imm;` / `x = y;`, or general expr stmt)
        if (BUSTER_LIKELY(k == WF_TOK_IDENT))
        {
            const uint8_t k1 = kinds[p + 1u];
            if (BUSTER_UNLIKELY(k1 == WF_TOK_COLON))
            {
                const uint32_t glbl = wf_get_goto_label_cold(eng, datas[p]);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)glbl));
                p += 2u;
                continue;
            }
            const WfBind lb = eng->binds[datas[p]];
            if (BUSTER_UNLIKELY(wf_bind_sym_kind(lb) == WF_SYM_TYPEDEF))
            {
                goto wf_stmt_local_decl;
            }
            if (k1 == WF_TOK_ASSIGN && kinds[p + 3u] == WF_TOK_SEMI)
            {
                const uint8_t k2 = kinds[p + 2u];
                const uint32_t lv_lo = (uint32_t)lb;
                const uint32_t lty = lv_lo >> 8;
                const uint32_t lsz = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (lty & 3u);
                const uint32_t lrm = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                const bool l_is_reg = (lv_lo & BUSTER_WF_VAL_LVAL) == 0u;
                if (BUSTER_LIKELY(wf_bind_is_fast(lb) && (lty & lrm) == 0u && (!l_is_reg || lsz >= 2u) &&
                                     (k2 == WF_TOK_INT || k2 == WF_TOK_IDENT)))
                {
                    const WfVal rb = (k2 == WF_TOK_INT) ? wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[p + 2u]) : eng->binds[datas[p + 2u]];
                    const uint32_t rv_lo = (uint32_t)rb;
                    const uint32_t rty = rv_lo >> 8;
                    const uint32_t rsz = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rty & 3u);
                    const uint32_t rrm = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                    if (BUSTER_LIKELY((k2 == WF_TOK_INT || wf_bind_is_fast(rb)) && (rty & rrm) == 0u &&
                                         (lsz < 3u || rsz == 3u || k2 == WF_TOK_INT)))
                    {
                        const uint8_t dst_r = l_is_reg ? (uint8_t)(lv_lo & 15u)
                                                       : ((rv_lo & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == 0u ? (uint8_t)(rv_lo & 15u) : WF_REG_RAX);
                        uint32_t mc = eng->mop_count;
                        if (l_is_reg || (rv_lo & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u)
                        {
                            const uint32_t tcls = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rty & 7u);
                            const uint32_t ld_op = (k2 == WF_TOK_INT && lsz == 3u)
                                                       ? (WF_MOP_MOV_RI32 | (3u << 6))
                                                       : wf_load_mop_lut[(((rv_lo >> 4) & 3u) << 3) | tcls];
                            wf_store_mop32(eng, mc, ld_op | ((uint32_t)dst_r << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rb >> 32));
                            mc += (uint32_t)((rv_lo & 0x3fu) != (uint32_t)dst_r);
                        }
                        if (!l_is_reg)
                        {
                            const uint32_t st_op_sz = (UINT32_C(0xE4A4A6A5) >> (lsz << 3)) & 0xffu;
                            wf_store_mop32(eng, mc++, st_op_sz | ((uint32_t)dst_r << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lb >> 32));
                        }
                        eng->mop_count = mc;
                        p += 4u;
                        goto wf_stmt_after;
                    }
                }
            }
        wf_stmt_expr:;
            const uint32_t before = p;
            p = wf_eval_expr(eng, p, 0x40u).next_p;
            if (kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            else if (p == before)
            {
                p += 1u;
            }
        }
        // #2 hottest: closing brace `}` (inline fast close for if/else/while/{}, including `} else`!)
        else if (BUSTER_LIKELY(k == WF_TOK_RBRACE))
        {
            const uint8_t closed_d = (uint8_t)(bdepths[p] + 1u);
            p += 1u;
            while ((uint8_t)ctrl_st >= closed_d)
            {
                uint32_t csp = ctrl_st >> 8;
                const WfCtrlFrame* const top = &eng->ctrl[csp - 1u];
                if (BUSTER_UNLIKELY(top->kind == 4u || top->kind >= 6u))
                {
                    const uint64_t cr = wf_close_brace_for_warm(eng, p, body_end, csp, closed_d);
                    p = (uint32_t)cr;
                    ctrl_st = (uint32_t)(cr >> 32);
                    break;
                }
                const WfCtrlFrame fr = eng->ctrl[--csp];
                if (fr.undo_mark < eng->undo_count)
                {
                    wf_bind_pop_to(eng, fr.undo_mark);
                }
                if (BUSTER_UNLIKELY(((uint32_t)(fr.kind ^ 1u) | (uint32_t)(kinds[p] ^ WF_TOK_KW_ELSE)) == 0u))
                {
                    const uint32_t lbl_after = eng->label_count++;
                    uint32_t smc = eng->mop_count;
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)lbl_after));
                    wf_mop_put(eng, smc++, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)fr.lbl_end));
                    eng->mop_count = smc;
                    p += 1u;
                    const uint32_t is_lb = (uint32_t)(kinds[p] == WF_TOK_LBRACE);
                    const uint32_t lm = 0u - is_lb;
                    const uint8_t nbd = (uint8_t)((bdepths[p] & lm) | (255u & ~lm));
                    p += is_lb;
                    wf_ctrl_push(&eng->ctrl[csp++], 2u, nbd, 0u, lbl_after, 0u, 0u, eng->undo_count);
                    ctrl_st = (csp << 8) | (uint32_t)nbd;
                    break;
                }
                const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
                ctrl_st = (csp << 8) | nbd;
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
        // #3 hottest: `if` / `while` (single merged branch tested before LPAREN/RETURN; avoids 3-cycle imul!)
        else if (BUSTER_LIKELY(((uint32_t)(k - WF_TOK_KW_IF) & ~UINT32_C(2)) == 0u))
        {
            _Static_assert(WF_TOK_KW_WHILE - WF_TOK_KW_IF == 2u, "IF/WHILE bit-hack requires spacing 2");
            const bool is_while = (k == WF_TOK_KW_WHILE);
            p += 1u;
            if (BUSTER_LIKELY(kinds[p] == WF_TOK_LPAREN))
            {
                p += 1u;
                const uint32_t w_u = (uint32_t)is_while;
                const uint32_t lbl0 = eng->label_count;
                const uint32_t mc0 = eng->mop_count;
                wf_store_mop32(eng, mc0, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl0);
                eng->mop_count = mc0 + w_u;
                const uint32_t lbl_end = lbl0 + w_u;
                eng->label_count = lbl_end + 1u;
                if (p < body_end && kinds[p] != WF_TOK_RPAREN)
                {
                    p = wf_emit_cond(eng, p, lbl_end);
                }
                if (kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
                const uint8_t ckind = (uint8_t)(1u + (w_u << 1));
                uint32_t csp = ctrl_st >> 8;
                const uint32_t is_lb = (uint32_t)(kinds[p] == WF_TOK_LBRACE);
                const uint32_t lm = 0u - is_lb;
                const uint8_t nbd = (uint8_t)((bdepths[p] & lm) | (255u & ~lm));
                p += is_lb;
                if (BUSTER_LIKELY(csp < BUSTER_WF_MAX_CONTROL))
                {
                    wf_ctrl_push(&eng->ctrl[csp++], ckind, nbd, lbl0, lbl_end, 0u, 0u, eng->undo_count);
                    ctrl_st = (csp << 8) | (uint32_t)nbd;
                }
                else
                {
                    wf_fail_cold(eng, "control stack capacity exceeded");
                }
            }
            continue;
        }
        // #4 hottest: `(` (`((void)(0));` / `(void)x;` assert skip + parenthesized expr stmt)
        else if (k == WF_TOK_LPAREN)
        {
            uint64_t sig8 = 0u;
            memcpy(&sig8, kinds + p + 1u, 8u);
            const uint64_t pat_vv0_9 = (uint64_t)WF_TOK_LPAREN | ((uint64_t)WF_TOK_KW_VOID << 8) |
                                       ((uint64_t)WF_TOK_RPAREN << 16) | ((uint64_t)WF_TOK_LPAREN << 24) |
                                       ((uint64_t)WF_TOK_INT << 32) | ((uint64_t)WF_TOK_RPAREN << 40) |
                                       ((uint64_t)WF_TOK_RPAREN << 48) | ((uint64_t)WF_TOK_SEMI << 56);
            if (BUSTER_LIKELY(sig8 == pat_vv0_9))
            {
                p += 9u;
            }
            else
            {
                goto wf_stmt_expr;
            }
        }
        // #5 hottest: `return`
        else if (k == WF_TOK_KW_RETURN)
        {
            p += 1u;
            if (p < body_end && kinds[p] != WF_TOK_SEMI)
            {
                WfVal rv;
                if ((kinds[p] == WF_TOK_INT || kinds[p] == WF_TOK_CHAR) && kinds[p + 1u] == WF_TOK_SEMI)
                {
                    rv = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), (int32_t)datas[p++]);
                }
                else if (kinds[p] == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_SEMI && wf_bind_is_fast(eng->binds[datas[p]]))
                {
                    rv = eng->binds[datas[p++]];
                }
                else
                {
                    const WfExprOut er = wf_eval_expr(eng, p, 0x40u);
                    rv = er.v;
                    p = er.next_p;
                }
                const uint32_t fty = eng->fn_ret_type;
                const uint32_t rty = wf_val_type(rv);
                if (BUSTER_UNLIKELY(wf_ty_is_float(fty) || wf_ty_is_bool(fty) || wf_ty_is_float(rty) ||
                                     wf_ty_is_i128(fty) || wf_ty_is_i128(rty) || wf_ty_is_ldouble(fty) || wf_ty_is_ldouble(rty) ||
                                     ((fty & BUSTER_WF_TY_STRUCT) != 0u && (fty & BUSTER_WF_TY_PTR_MASK) == 0u)))
                {
                    wf_emit_return_special_cold(eng, rv, fty);
                }
                else
                {
                    if (((uint32_t)rv & 63u) != WF_REG_RAX)
                    {
                        wf_emit_load_warm(eng, rv, WF_REG_RAX);
                    }
                    if (BUSTER_UNLIKELY(wf_ty_size_log2(fty) == 3u && wf_ty_size_log2(rty) < 3u))
                    {
                        wf_emit_widen32_warm(eng, rty, WF_REG_RAX);
                    }
                }
            }
            if (kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (p < body_end || eng->fn_is_main)
            {
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)eng->fn_epilogue_label));
            }
        }
        // #6: warm local declaration
        else if ((wf_role_lut[k] & BUSTER_WF_ROLE_DECL_KW) != 0u)
        {
        wf_stmt_local_decl:;
            p = wf_stmt_local_decl_warm(eng, p);
        }
        else if (k == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else if (k == WF_TOK_LBRACE)
        {
            uint32_t csp = ctrl_st >> 8;
            if (BUSTER_LIKELY(csp < BUSTER_WF_MAX_CONTROL))
            {
                const uint8_t nbd = bdepths[p];
                wf_ctrl_push(&eng->ctrl[csp++], 5u, nbd, 0u, 0u, 0u, 0u, eng->undo_count);
                ctrl_st = (csp << 8) | (uint32_t)nbd;
            }
            else
            {
                wf_fail_cold(eng, "control stack capacity exceeded");
            }
            p += 1u;
            continue;
        }
        else if ((wf_role_lut[k] & BUSTER_WF_ROLE_UNARY) != 0u)
        {
            goto wf_stmt_expr;
        }
        else
        {
            const uint64_t cr = wf_stmt_ctrl_warm(eng, p, ctrl_st >> 8);
            p = (uint32_t)cr;
            ctrl_st = (uint32_t)(cr >> 32);
            continue;
        }

    wf_stmt_after:;
        if (BUSTER_UNLIKELY((uint8_t)ctrl_st == 255u))
        {
            uint32_t csp = ctrl_st >> 8;
            const WfCtrlFrame* const top = &eng->ctrl[csp - 1u];
            if (BUSTER_LIKELY((top->kind == 1u || top->kind == 2u) &&
                                 (top->kind == 2u || kinds[p] != WF_TOK_KW_ELSE) &&
                                 top->undo_mark == eng->undo_count))
            {
                const uint32_t le = top->lbl_end;
                csp -= 1u;
                const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
                ctrl_st = (csp << 8) | nbd;
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)le));
                if (BUSTER_UNLIKELY(nbd == 255u))
                {
                    const uint64_t cr = wf_close_single_stmt_ctrl_cold(eng, p, body_end, csp);
                    p = (uint32_t)cr;
                    ctrl_st = (uint32_t)(cr >> 32);
                }
            }
            else
            {
                const uint64_t cr = wf_close_single_stmt_ctrl_cold(eng, p, body_end, csp);
                p = (uint32_t)cr;
                ctrl_st = (uint32_t)(cr >> 32);
            }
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

BUSTER_WF_PRESERVE_COLD_OZ
static uint64_t wf_bind_params_slow_cold(WfEngine* eng, uint32_t mc, uint32_t nparams, uint32_t used_callee, int32_t next_slot, uint32_t ret_type)
{
    const uint32_t* const param_ids = eng->cur_param_ids;
    const uint32_t* const param_types = eng->cur_param_types;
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
    const bool ret_is_st = (ret_type & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT;
    if (ret_is_st && wf_sysv_struct_class(eng, ret_type) == WF_SYSV_MEMORY)
    {
        const uint32_t rsz = wf_type_byte_size(eng, ret_type);
        eng->fn_next_slot -= 8;
        eng->fn_sret_slot = eng->fn_next_slot;
        eng->fn_sret_size = rsz;
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, WF_REG_RDI, WF_REG_RBP, 0u, 0u, eng->fn_sret_slot));
        n_gp = 1u;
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
                undo[uc].prev_next_callee = (uint8_t)next_callee;
                undo[uc].prev = binds[pid];
                uc += 1u;
            }
            else
            {
                wf_fail_cold(eng, "local binding undo log capacity exceeded");
            }
        }
        const bool is_ld = wf_ty_is_ldouble(pty);
        const bool is_st = ((pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT) || wf_ty_is_i128(pty) || is_ld;
        if (wf_ty_is_float(pty))
        {
            if (n_fp < 8u)
            {
                eng->fn_next_slot -= 8;
                const int32_t slot = eng->fn_next_slot;
                wf_emit_xmm_mem_cold(eng, true, wf_ty_is_f64(pty), (uint8_t)n_fp, WF_REG_RBP, slot);
                n_fp += 1u;
                if (pid != 0u)
                {
                    binds[pid] = wf_bind_local_stack(slot, pty);
                }
            }
            else
            {
                const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
                n_stack += 1u;
                if (pid != 0u)
                {
                    binds[pid] = wf_bind_local_stack(in_disp, pty);
                }
            }
        }
        else if (is_st)
        {
            const uint32_t ssz = wf_type_byte_size(eng, pty);
            const uint32_t scls = wf_sysv_struct_class(eng, pty);
            uint8_t gp0 = 0u;
            uint8_t fp0 = 0u;
            if (scls == WF_SYSV_EMPTY)
            {
                if (pid != 0u)
                {
                    eng->fn_next_slot -= 8;
                    binds[pid] = wf_bind_local_stack(eng->fn_next_slot, pty);
                }
            }
            else if (scls == WF_SYSV_X87)
            {
                n_stack = (n_stack + 1u) & ~1u;
                const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
                n_stack += 2u;
                if (pid != 0u)
                {
                    binds[pid] = wf_bind_local_stack(in_disp, pty);
                }
            }
            else if (wf_sysv_assign_struct_regs(scls, &n_gp, &n_fp, &gp0, &fp0))
            {
                const uint32_t alloc_sz = ssz > 8u ? 16u : 8u;
                if (alloc_sz >= 16u)
                {
                    eng->fn_next_slot = (eng->fn_next_slot - 15) & ~15;
                }
                eng->fn_next_slot -= (int32_t)alloc_sz;
                const int32_t slot = eng->fn_next_slot;
                switch (scls)
                {
                    case WF_SYSV_INT:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0], WF_REG_RBP, 0u, 0u, slot));
                        break;
                    case WF_SYSV_INT_INT:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0], WF_REG_RBP, 0u, 0u, slot));
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0 + 1u], WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_SSE:
                        wf_emit_xmm_mem_cold(eng, true, ssz > 4u, fp0, WF_REG_RBP, slot);
                        break;
                    case WF_SYSV_SSE_SSE:
                        wf_emit_xmm_mem_cold(eng, true, true, fp0, WF_REG_RBP, slot);
                        wf_emit_xmm_mem_cold(eng, true, ssz > 12u, (uint8_t)(fp0 + 1u), WF_REG_RBP, slot + 8);
                        break;
                    case WF_SYSV_INT_SSE:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0], WF_REG_RBP, 0u, 0u, slot));
                        wf_emit_xmm_mem_cold(eng, true, ssz > 12u, fp0, WF_REG_RBP, slot + 8);
                        break;
                    case WF_SYSV_SSE_INT:
                        wf_emit_xmm_mem_cold(eng, true, true, fp0, WF_REG_RBP, slot);
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0], WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_PAD_INT:
                        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_STORE_DISP, 3u, wf_arg_regs[gp0], WF_REG_RBP, 0u, 0u, slot + 8));
                        break;
                    case WF_SYSV_PAD_SSE:
                        wf_emit_xmm_mem_cold(eng, true, ssz > 12u, fp0, WF_REG_RBP, slot + 8);
                        break;
                    case WF_SYSV_VEC16:
                        wf_emit_vec_mem_cold(eng, true, 16u, fp0, WF_REG_RBP, slot);
                        break;
                    default:
                        break;
                }
                if (pid != 0u)
                {
                    binds[pid] = wf_bind_local_stack(slot, pty);
                }
            }
            else
            {
                const uint32_t qws = (ssz + 7u) >> 3;
                if (wf_type_align(eng, pty) >= 16u)
                {
                    n_stack = (n_stack + 1u) & ~1u;
                }
                const int32_t in_disp = 16 + (int32_t)(n_stack * 8u);
                n_stack += (qws > 0u ? qws : 1u);
                if (pid != 0u)
                {
                    binds[pid] = wf_bind_local_stack(in_disp, pty);
                }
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
                        if (psl == 0u)
                        {
                            mop = puns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR;
                            msz = 2u;
                        }
                        else if (psl == 1u)
                        {
                            mop = puns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR;
                            msz = 2u;
                        }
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
            if (pid != 0u)
            {
                binds[pid] = wf_bind_local_stack(in_disp, pty);
            }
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
    eng->tok_kind = tile->kind;
    eng->tok_data = tile->data;
    const uint32_t body_len = body_end - body_start;

    if (BUSTER_UNLIKELY(body_len > 4096u ||
                         eng->label_count + 256u >= BUSTER_WF_MAX_LABELS ||
                         eng->patch_count + 512u >= BUSTER_WF_MAX_PATCHES ||
                         eng->fn_fixup_count >= BUSTER_WF_MAX_FN_FIXUPS))
    {
        wf_flush_and_patch_tile(eng);
    }
    else if (BUSTER_UNLIKELY(eng->mop_count >= BUSTER_WF_MOP_FLUSH_AT))
    {
        wf_flush_mops_cold(eng);
    }
    const uint64_t mops_before = eng->stats.total_mops + (uint64_t)eng->mop_count;
    const uint32_t fn_start_lbl = eng->label_count++;
    eng->undo_count = 0u;
    if (BUSTER_UNLIKELY(eng->fn_pad0 != 0u))
    {
        eng->goto_label_count = 0u;
        eng->switch_case_count = 0u;
        eng->switch_depth = 0u;
        eng->fn_pad0 = 0u;
    }

    eng->fn_at_bloom = 0u;
    eng->fn_nat = 0u;
    if (BUSTER_LIKELY(tile->has_amp && body_start + 2u < body_end))
    {
        const uint32_t s = body_start + 1u;
        const uint32_t e1 = body_end - 1u;
        const uint32_t w0 = s >> 6;
        const uint32_t w1 = e1 >> 6;
        const uint64_t m0 = ~UINT64_C(0) << (s & 63u);
        const uint64_t m1 = ~UINT64_C(0) >> (63u - (e1 & 63u));
        uint64_t any;
        if (w0 == w1)
        {
            any = tile->amp_mask[w0] & m0 & m1;
        }
        else
        {
            any = (tile->amp_mask[w0] & m0) | (tile->amp_mask[w1] & m1);
            for (uint32_t w = w0 + 1u; w < w1; w += 1u)
            {
                any |= tile->amp_mask[w];
            }
        }
        if (any != 0u)
        {
            wf_scan_addr_taken_cold(eng, body_start, body_end);
        }
    }

    uint32_t used_callee = body_len > 32u ? BUSTER_WF_MAX_CALLEE : 4u;
    if (BUSTER_UNLIKELY(body_len <= 16u && !has_special_params))
    {
        used_callee = nparams < 4u ? nparams : 4u;
    }

    const int32_t align_pad = (used_callee & 1u) != 0u ? 8 : 0;
    const int32_t initial_stack = 256 + align_pad;
    const uint32_t fn_gen = eng->flush_gen;
    uint32_t mc = eng->mop_count;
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
    int32_t next_slot = -(int32_t)(used_callee * 8u);

    if (BUSTER_LIKELY(nparams <= 6u && !has_special_params))
    {
        const uint32_t* const param_ids = eng->cur_param_ids;
        const uint32_t* const param_types = eng->cur_param_types;
        WfBind* const restrict binds = eng->binds;
        WfUndo* const restrict undo = eng->undo;
        uint32_t next_callee = 0u;
        uint32_t uc = 0u;
#pragma clang loop unroll(disable) vectorize(disable)
        for (uint32_t a = 0u; a < nparams; a += 1u)
        {
            const uint32_t pid = param_ids[a];
            if (BUSTER_UNLIKELY(pid == 0u))
            {
                continue;
            }
            const uint32_t pty = param_types[a];
            const uint8_t in_r = wf_arg_regs[a];
            undo[uc].ident_id = pid;
            undo[uc].prev_next_callee = (uint8_t)next_callee;
            undo[uc].prev = binds[pid];
            uc += 1u;
            if (BUSTER_LIKELY(next_callee < used_callee && (next_callee < 4u || (pty & BUSTER_WF_TY_PTR_MASK) == 0u) &&
                                 !wf_is_addr_taken_fast(eng, pid)))
            {
                const uint8_t preg = wf_callee_regs[next_callee++];
                uint32_t mop = WF_MOP_MOV_RR | (3u << 6);
                if (BUSTER_UNLIKELY((pty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u && (pty & 3u) < 2u))
                {
                    const bool puns = (pty & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(pty);
                    mop = ((pty & 3u) == 0u ? (puns ? WF_MOP_MOVZX8_RR : WF_MOP_MOVSX8_RR)
                                            : (puns ? WF_MOP_MOVZX16_RR : WF_MOP_MOVSX16_RR)) |
                          (2u << 6);
                }
                wf_store_mop32(eng, mc++, mop | ((uint32_t)preg << 8) | ((uint32_t)in_r << 12), 0u);
                binds[pid] = wf_bind_local_reg(preg, pty);
            }
            else
            {
                next_slot -= 8;
                wf_store_mop32(eng, mc++, WF_MOP_STORE_DISP | (3u << 6) | ((uint32_t)in_r << 8) | ((uint32_t)WF_REG_RBP << 12), (uint32_t)next_slot);
                binds[pid] = wf_bind_local_stack(next_slot, pty);
            }
        }
        eng->undo_count = uc;
        eng->fn_next_callee = (uint8_t)next_callee;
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
    eng->expr_end = body_end;
    eng->fn_ret_type = ret_type;
    eng->fn_epilogue_label = epilogue_label;
    eng->fn_is_main = (fn_id == eng->main_ident_id);
    eng->fn_used_callee = (uint8_t)used_callee;
    eng->fn_peak_callee = eng->fn_next_callee;
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->trace_on != 0u))
    {
        eng->cur_fn_body_start = body_start + 1u;
        if (eng->rec != NULL)
        {
            wf_rec_func_begin_cold(eng, fn_id, ret_type, body_start + 1u, body_end, nparams,
                                   eng->cur_param_ids, eng->cur_param_types, eng->fn_is_variadic, eng->fn_sret_size != 0u);
        }
        wf_lower_function_body_trace_cold(eng, tile, body_start + 1u, body_end);
    }
    else
#endif
    {
        wf_lower_function_body_fast(eng, tile, body_start + 1u, body_end);
    }

    const uint32_t ep_used_callee = eng->fn_used_callee;
    if (BUSTER_UNLIKELY(eng->fn_next_slot > 0 || eng->fn_next_slot <= -(int32_t)(BUSTER_WF_OBJ_LIMIT - 16u)))
    {
        wf_fail_cold(eng, "local frame reaches 2^31 bytes");
        eng->fn_next_slot = 0;
    }
    const int32_t total_below_rbp = (((-eng->fn_next_slot) + 15) & ~15);
    uint32_t ep_callee = ep_used_callee;
    if (BUSTER_LIKELY(eng->flush_gen == fn_gen && sub_rsp_idx < eng->mop_count))
    {
        // Trim unused tail callee-saved pushes to WF_MOP_NOP (0 B) and grow sub rsp by 8 * dropped
        // so the 16-byte-aligned frame floor stays unchanged regardless of odd/even omitted count (#5302).
        // Use fn_peak_callee (high-water mark across block-exit register reuse, #5300) so every register
        // ever assigned in the body is saved/restored, and gate trimming on fn_mops < BUSTER_WF_PROLOG_TRIM_MAX_MOPS
        // so the decision depends only on this function across --tile-target boundaries.
        const uint32_t fn_mops = eng->mop_count - (sub_rsp_idx - 3u - ep_used_callee);
        const uint32_t raw_assigned = eng->fn_peak_callee <= ep_used_callee ? (uint32_t)eng->fn_peak_callee : ep_used_callee;
        const uint32_t assigned = fn_mops < BUSTER_WF_PROLOG_TRIM_MAX_MOPS ? raw_assigned : ep_used_callee;
        const int32_t init_frame_end = initial_stack + (int32_t)(ep_used_callee * 8u);
        const int32_t frame_end = total_below_rbp > init_frame_end ? total_below_rbp : init_frame_end;
        const int32_t patched_sub = frame_end - (int32_t)(assigned * 8u);
        const __mmask8 drop_mask = (__mmask8)((1u << ep_used_callee) - (1u << assigned));
        eng->mops[sub_rsp_idx] = wf_prolog_mops[0][3] | ((uint64_t)(uint32_t)patched_sub << 32);
        _mm512_mask_storeu_epi64((void*)(eng->mops + (sub_rsp_idx - ep_used_callee)), drop_mask, _mm512_setzero_si512());
        ep_callee = assigned;
    }
    else
    {
        const int32_t needed = total_below_rbp - (int32_t)(ep_used_callee * 8u);
        if (needed > initial_stack)
        {
            const uint32_t patch_off = eng->label_off[fn_start_lbl] + 8u + 2u * ep_used_callee;
            if (patch_off + 4u <= eng->text_used)
            {
                const uint32_t n32 = (uint32_t)needed;
                memcpy(eng->text + patch_off, &n32, 4u);
            }
        }
    }

    if (BUSTER_UNLIKELY(fn_id == eng->main_ident_id))
    {
        wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_XOR_RR, 2u, WF_REG_RAX, WF_REG_RAX, 0u, 0u, 0));
    }

    const uint32_t fn_end_lbl = eng->label_count++;
    const uint32_t emc = eng->mop_count;
    const uint64_t* const emops = wf_epilog_mops[ep_callee];
    _mm_storeu_si128((__m128i*)(eng->mops + emc), _mm_load_si128((const __m128i*)emops));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 2u), _mm_load_si128((const __m128i*)(emops + 2u)));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 4u), _mm_load_si128((const __m128i*)(emops + 4u)));
    _mm_storeu_si128((__m128i*)(eng->mops + emc + 6u), _mm_load_si128((const __m128i*)(emops + 6u)));
    eng->mops[emc] |= ((uint64_t)epilogue_label << 32);
    eng->mops[emc + 2u + ep_callee] |= ((uint64_t)fn_end_lbl << 32);
    eng->mop_count = emc + 3u + ep_callee;

#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->trace_on != 0u))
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
    BUSTER_UNUSED(mops_before);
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
                if (dv > 0)
                {
                    d = wf_array_dim(eng, dv);
                }
            }
            if (p < count && kinds[p] == WF_TOK_RBRACKET)
            {
                p += 1u;
            }
            if (nd < 8u)
            {
                dims[nd++] = d;
            }
        }
        while (p < count && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
        {
            if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
            {
                wf_skip_attr_cold(eng, &p, count, NULL);
            }
            else
            {
                wf_parse_asm_rename_cold(eng, &p, count, cur_name);
            }
        }

        const uint32_t prior_sym = eng->ident_sym_idx[cur_name];
        const bool prior_local = is_extern && prior_sym != 0u && eng->syms[prior_sym].bind == STB_LOCAL;
        const uint8_t sbind = (is_static || prior_local) ? STB_LOCAL : (eng->decl_is_weak ? STB_WEAK : STB_GLOBAL);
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
            if (p < count && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
                continue;
            }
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
            // A wide literal's elements are code units of its width (#5345).
            const uint32_t esz = nd == 1u ? wf_str_adj_width(eng, p + 1u, count) : 1u;
            dims[0] = blen / esz + 1u;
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
                    if (min_sz > 0u)
                    {
                        memset(eng->tdata + toff, 0, min_sz);
                    }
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
                        if (toff + min_sz <= eng->tdata_cap)
                        {
                            memset(eng->tdata + toff + written, 0, min_sz - written);
                        }
                        else
                        {
                            wf_fail_cold(eng, "tdata section capacity exceeded");
                        }
                    }
                }
                if (written < min_sz)
                {
                    written = min_sz;
                }
                bool all_zero = true;
                for (uint32_t zi = 0u; zi < written && toff + zi < eng->tdata_cap; zi += 1u)
                {
                    if (eng->tdata[toff + zi] != 0u)
                    {
                        all_zero = false;
                        break;
                    }
                }
                if (all_zero)
                {
                    const uint32_t boff = (eng->tbss_used + 15u) & ~15u;
                    const uint32_t zsz = written > 0u ? written : 1u;
                    eng->tbss_used = wf_section_end(eng, boff, zsz);
                    sym_sh = BUSTER_WF_SH_TBSS;
                    sym_off = boff;
                    written = zsz;
                }
                else
                {
                    if (toff + written > eng->tdata_used)
                    {
                        eng->tdata_used = toff + written;
                    }
                    sym_sh = BUSTER_WF_SH_TDATA;
                    sym_off = toff;
                }
            }
            else
            {
                const uint32_t doff = (eng->data_used + 15u) & ~15u;
                if (doff + min_sz <= eng->data_cap)
                {
                    if (min_sz > 0u)
                    {
                        memset(eng->data_sec + doff, 0, min_sz);
                    }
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
                if (written < min_sz)
                {
                    written = min_sz;
                }
                if (doff + written > eng->data_used)
                {
                    eng->data_used = doff + written;
                }
                sym_off = doff;
            }

            uint32_t sym_idx = eng->ident_sym_idx[cur_name];
            if (sym_idx != 0u)
            {
                const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
                const bool is_local = (sbind == STB_LOCAL);
                if (was_local != is_local)
                {
                    if (is_local)
                    {
                        eng->local_sym_count += 1u;
                    }
                    else
                    {
                        eng->local_sym_count -= 1u;
                    }
                }
                eng->syms[sym_idx].shndx = (uint16_t)sym_sh;
                eng->syms[sym_idx].value = sym_off;
                eng->syms[sym_idx].size = written;
                eng->syms[sym_idx].bind = sbind;
                eng->syms[sym_idx].type = stype;
                if (eng->ident_asm_off[cur_name] != 0u)
                {
                    eng->syms[sym_idx].name_off = eng->ident_asm_off[cur_name];
                }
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
                if (is_tls)
                {
                    eng->tbss_used = wf_section_end(eng, boff, bsz);
                }
                else
                {
                    eng->bss_used = wf_section_end(eng, boff, bsz);
                }
                if (sym_idx != 0u)
                {
                    const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
                    const bool is_local = (sbind == STB_LOCAL);
                    if (was_local != is_local)
                    {
                        if (is_local)
                        {
                            eng->local_sym_count += 1u;
                        }
                        else
                        {
                            eng->local_sym_count -= 1u;
                        }
                    }
                    eng->syms[sym_idx].shndx = bsh;
                    eng->syms[sym_idx].value = boff;
                    eng->syms[sym_idx].size = bsz;
                    eng->syms[sym_idx].bind = sbind;
                    eng->syms[sym_idx].type = stype;
                    if (eng->ident_asm_off[cur_name] != 0u)
                    {
                        eng->syms[sym_idx].name_off = eng->ident_asm_off[cur_name];
                    }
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
                if (is_tls)
                {
                    eng->tbss_used = wf_section_end(eng, boff, min_sz);
                }
                else
                {
                    eng->bss_used = wf_section_end(eng, boff, min_sz);
                }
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
                if (kinds[p] == WF_TOK_STAR)
                {
                    ptr_c = top_c;
                    top_c = false;
                    cur_ty = wf_ty_ptr(cur_ty, 0u);
                }
                else if (kinds[p] == WF_TOK_KW_CONST)
                {
                    top_c = true;
                }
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
                    if (kinds[p] == WF_TOK_LPAREN)
                    {
                        nested_fp = true;
                    }
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                    {
                        extra_stars += 1u;
                    }
                    p += 1u;
                }
                if (p < count && kinds[p] == WF_TOK_IDENT)
                {
                    cur_name = datas[p++];
                }
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, count, pd);
                if (p < count && kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = pdepths[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN)
                    {
                        p += 1u;
                    }
                }
                cur_ty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(cur_ty)) : wf_ty_fnptr(cur_ty);
                for (uint32_t es = 0u; es < extra_stars; es += 1u)
                {
                    cur_ty = wf_ty_ptr(cur_ty, 0u);
                }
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
    if (p < count && kinds[p] == WF_TOK_SEMI)
    {
        p += 1u;
    }
    return p;
}

// AVX-512 16-wide static/global 1/2/4-byte integer array initializer (`T arr[N]/arr[] = { ... }`); rare decls tail-call wf_lower_global_decl_slow!
BUSTER_WF_PRESERVE_MOST
static uint32_t wf_lower_global_decl(WfEngine* eng, uint32_t p, uint32_t count, uint32_t name_id, uint32_t base_ty, uint32_t flags)
{
    uint32_t result;
    bool done = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;

    if (BUSTER_LIKELY((flags & 16u) == 0u && (base_ty & ~7u) == 0u && (base_ty & 3u) <= 2u &&
                         eng->ident_sym_idx[name_id] == 0u && eng->decl_alias_target_id == 0u &&
                         eng->ident_asm_off[name_id] == 0u && p + 4u < count && kinds[p] == WF_TOK_LBRACKET))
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
                    if (ne + rb.length > max_e)
                    {
                        break;
                    }
                    wf_store_raw_bytes_scalar_array(dst + (ne << sl), 1u << sl, eng->raw_byte_buf + rb.offset, rb.length);
                    ne += rb.length;
                    p += 1u;
                }
                while (p + 32u <= count && ne + 16u <= max_e)
                {
                    const uint32_t m = (uint32_t)_mm256_cmpeq_epi8_mask(_mm256_loadu_si256((const __m256i*)(kinds + p)), v_pat);
                    if ((m & 0x7fffffffu) != 0x7fffffffu)
                    {
                        break;
                    }
                    if ((m >> 31) == 0u && kinds[p + 31u] != WF_TOK_RBRACE)
                    {
                        break;
                    }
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
                    if ((m >> 31) != 0u)
                    {
                        p += 1u;
                    }
                    else
                    {
                        break;
                    }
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
                        if (was_neg && p + 32u <= count && kinds[p] == WF_TOK_INT)
                        {
                            break;
                        }
                    }
                    else
                    {
                        break;
                    }
                }
                if (p < count && kinds[p] == WF_TOK_RAW_BYTES && ne + eng->raw_bytes[datas[p]].length <= max_e)
                {
                    continue;
                }
                if (!was_neg || p + 32u > count || kinds[p] != WF_TOK_INT)
                {
                    break;
                }
            }
            if (BUSTER_LIKELY(ne > 0u && p < count && kinds[p] == WF_TOK_RBRACE &&
                                 (p + 1u >= count || kinds[p + 1u] == WF_TOK_SEMI) &&
                                 (arr_n == 0u || ne <= arr_n)))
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
                if (p < count && kinds[p] == WF_TOK_SEMI)
                {
                    p += 1u;
                }
                result = p;
                done = true;
            }
        }
        if (!done)
        {
            result = wf_lower_global_decl_slow(eng, start_p, count, name_id, base_ty, base_ty, flags);
        }
    }
    else
    {
        result = wf_lower_global_decl_slow(eng, p, count, name_id, base_ty, base_ty, flags);
    }
    return result;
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
        bool top_v = (base_ex & 16u) != 0u;
        bool ptr_c = (base_ex & 1u) != 0u;
        while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                             kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
        {
            if (kinds[p] == WF_TOK_STAR)
            {
                ptr_c = top_c;
                top_c = false;
                top_v = false;
                ty = wf_ty_ptr(ty, 0u);
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_CONST)
            {
                top_c = true;
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_VOLATILE)
            {
                top_v = true;
                p += 1u;
            }
            else if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
            {
                wf_skip_attr_cold(eng, &p, count, NULL);
            }
            else
            {
                p += 1u;
            }
        }
        const uint8_t tex = (uint8_t)((base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u) | (top_v ? 16u : 0u));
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
                if (kinds[p] == WF_TOK_LPAREN)
                {
                    nested_fp = true;
                }
                else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                {
                    extra_stars += 1u;
                }
                p += 1u;
            }
            if (p < count && kinds[p] == WF_TOK_IDENT)
            {
                tid = datas[p++];
            }
            p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p, count, pd);
            if (p < count && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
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
                        if (dv > 0)
                        {
                            d = wf_array_dim(eng, dv);
                        }
                    }
                    if (p < count && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    if (nd < 8u)
                    {
                        dims[nd++] = d;
                    }
                }
                for (int di = (int)nd - 1; di >= 0; di -= 1)
                {
                    ty = wf_make_array_type_cold(eng, ty, dims[di]);
                }
                ty = (ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
            }
            else
            {
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = pdepths[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN)
                    {
                        p += 1u;
                    }
                }
                ty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(ty)) : wf_ty_fnptr(ty);
                for (uint32_t es = 0u; es < extra_stars; es += 1u)
                {
                    ty = wf_ty_ptr(ty, 0u);
                }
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
                    if (dv > 0)
                    {
                        d = wf_array_dim(eng, dv);
                    }
                }
                if (p < count && kinds[p] == WF_TOK_RBRACKET)
                {
                    p += 1u;
                }
                if (nd < 8u)
                {
                    dims[nd++] = d;
                }
            }
            for (int di = (int)nd - 1; di >= 0; di -= 1)
            {
                ty = wf_make_array_type_cold(eng, ty, dims[di]);
            }
            if (p < count && kinds[p] == WF_TOK_LPAREN)
            {
                // Function type typedef `typedef int Fn(int);` -> treat as function/ptr type
                const uint8_t pd2 = pdepths[p];
                p = wf_find_rparen_depth(tile->rparen_mask, pdepths, p + 1u, count, pd2);
                if (p < count && kinds[p] == WF_TOK_RPAREN)
                {
                    p += 1u;
                }
            }
        }
        if (p < count && kinds[p] == WF_TOK_KW_ATTRIBUTE)
        {
            wf_skip_attr_cold(eng, &p, count, NULL);
        }
        if (eng->decl_vec_size != 0u && (ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u)
        {
            ty = wf_make_vector_type_cold(eng, ty, eng->decl_vec_size, eng->decl_attr_align);
        }
        if (tid != 0u)
        {
            if (BUSTER_UNLIKELY(eng->undo_count == 0u && eng->qfn_count != 0u && eng->binds[tid] != 0u))
            {
                wf_flush_queued_fns(eng);
            }
            wf_set_bind(eng, tid, wf_bind_sym(WF_SYM_TYPEDEF, ty));
            wf_set_ty_extra(eng, tid, tex);
#if BUSTER_WF_ENABLE_TRACE
            if (BUSTER_UNLIKELY(eng->census != NULL))
            {
                eng->census->fs_typedef_decl += 1u;
            }
#endif
        }
        if (p < count && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
            continue;
        }
        if (p < count && kinds[p] == WF_TOK_SEMI)
        {
            break;
        }
        if (p == old_p)
        {
            p += 1u;
        }
    }
    eng->decl_vec_size = 0u;
    eng->decl_attr_align = 0u;
    if (p < count && kinds[p] == WF_TOK_SEMI)
    {
        p += 1u;
    }
    return p;
}

BUSTER_WF_COLD
static void wf_bind_func_sig_cold(
    WfEngine* eng, uint32_t name_id, uint32_t ret_type, const uint32_t* param_types, uint32_t nparams, bool is_variadic,
    uint64_t linkage_bits)
{
    bool needs_full = false;
    const WfBind prev = eng->binds[name_id];
    const bool prev_is_fn = (wf_bind_sym_kind(prev) == WF_SYM_FUNC);
    const uint32_t prev_sig = prev_is_fn ? wf_bind_fn_sig(prev) : 0u;
    const uint64_t kept_linkage = (prev_is_fn ? (prev & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u) | (linkage_bits & BUSTER_WF_FUNC_LINKAGE_MASK);
    uint32_t sig_idx = 0u;
    if (prev_sig != 0u && prev_sig <= eng->fn_sig_count)
    {
        // Reuse existing fn_sig slot when definition follows prototype!
        if (prev_sig <= eng->pre_hwm_fn_sig)
        {
            eng->pre_mut_mask |= BUSTER_WF_PMUT_FN_SIGS;
        }
        WfFnSig* const sig = &eng->fn_sigs[prev_sig];
        wf_fn_sig_set_params_cold(eng, sig, param_types, nparams, is_variadic);
        needs_full = is_variadic || wf_ty_is_float(ret_type) || wf_ty_is_bool(ret_type) ||
                     wf_ty_is_i128(ret_type) || wf_ty_is_ldouble(ret_type) ||
                     wf_ret_struct_needs_full(eng, ret_type);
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
        sig_idx = wf_register_fn_sig_cold(eng, param_types, nparams, is_variadic, ret_type, &needs_full);
    }
    bool gp_var = is_variadic && !wf_ty_is_float(ret_type) && !wf_ty_is_bool(ret_type) &&
                  !wf_ty_is_i128(ret_type) && !wf_ty_is_ldouble(ret_type) &&
                  !((ret_type & BUSTER_WF_TY_STRUCT) != 0u && (ret_type & BUSTER_WF_TY_PTR_MASK) == 0u);
    if (gp_var)
    {
        for (uint32_t i = 0u; i < nparams; i += 1u)
        {
            const uint32_t pt = param_types[i];
            if (wf_ty_is_float(pt) || wf_ty_is_bool(pt) || wf_ty_is_i128(pt) || wf_ty_is_ldouble(pt) ||
                ((pt & BUSTER_WF_TY_STRUCT) != 0u && (pt & BUSTER_WF_TY_PTR_MASK) == 0u))
            {
                gp_var = false;
                break;
            }
        }
    }
    uint32_t p64_mask = 0u;
    const uint32_t lim = nparams < 6u ? nparams : 6u;
    for (uint32_t i = 0u; i < lim; i += 1u)
    {
        if (wf_ty_size_log2(param_types[i]) == 3u)
        {
            p64_mask |= UINT32_C(1) << i;
        }
    }
    wf_set_bind(eng, name_id,
                wf_bind_func(ret_type, sig_idx, needs_full, p64_mask) |
                (gp_var ? BUSTER_WF_FUNC_GP_VAR_BIT : 0u) | kept_linkage);
}

static inline void wf_keep_fn_note(WfEngine* eng, uint32_t name_id)
{
    if (eng->keep_fn_count < 32u)
    {
        eng->keep_fn_ids[eng->keep_fn_count] = name_id;
    }
    eng->keep_fn_count += eng->keep_fn_count <= 32u ? 1u : 0u;
}

// A unity unit keeps megabytes of bodies and lowers each where it lies: `inl_kind` starts 64-byte aligned with a
// 4-byte zero sentinel (keeping BUSTER_WF_TILE_PAD pool-end headroom for wf_structure_tail_cold's 64-byte load), and
// `inl_data` packs independently on a 16-dword (64-byte) boundary with a 4-slot zero tail guard. Other units keep a
// few small bodies, which batches copy with each preamble record: those stay packed, and
// wf_emit_referenced_inlines_cold copies each into the tile.
static inline uint64_t wf_inl_need_toks(const WfEngine* eng, uint32_t tok_count)
{
    uint64_t need;
    if (BUSTER_UNLIKELY(eng->lazy_static_fns))
    {
        const uint64_t need_kind = (uint64_t)((eng->inl_tok_used + 63u) & ~63u) + tok_count + BUSTER_WF_TILE_PAD;
        const uint64_t need_data = (uint64_t)((eng->inl_data_used + 15u) & ~15u) + tok_count + BUSTER_WF_TILE_PAD;
        need = need_kind > need_data ? need_kind : need_data;
    }
    else
    {
        const uint32_t used = eng->inl_tok_used > eng->inl_data_used ? eng->inl_tok_used : eng->inl_data_used;
        need = (uint64_t)used + tok_count;
    }
    return need;
}

static inline bool wf_inl_store_fits(const WfEngine* eng, uint32_t tok_count)
{
    return wf_inl_need_toks(eng, tok_count) <= eng->inl_tok_cap;
}

static inline uint32_t wf_inl_store_body(WfEngine* eng, const WfTile* tile, uint32_t body_start, uint32_t tok_count, uint32_t* out_doff)
{
    uint32_t toff = eng->inl_tok_used;
    uint32_t doff = eng->inl_data_used;
    if (BUSTER_UNLIKELY(eng->lazy_static_fns))
    {
        toff = (toff + 63u) & ~63u;
        memset(eng->inl_kind + toff + tok_count, 0, 4u);
        eng->inl_tok_used = toff + tok_count + 4u;
        doff = (doff + 15u) & ~15u;
        memset(eng->inl_data + doff + tok_count, 0, 16u);
        eng->inl_data_used = doff + tok_count + 4u;
    }
    else
    {
        eng->inl_tok_used = toff + tok_count;
        eng->inl_data_used = doff + tok_count;
    }
    memcpy(eng->inl_kind + toff, tile->kind + body_start, tok_count);
    memcpy(eng->inl_data + doff, tile->data + body_start, (size_t)tok_count * sizeof(uint32_t));
    *out_doff = doff;
    return toff;
}

// The first lines of a kept body and of its parameter list, asked for one body ahead of its lowering.
static inline void wf_inl_prefetch_body(const WfEngine* eng, const WfDeferredInline* d)
{
    const uint8_t* const k = eng->inl_kind + d->tok_off;
    const uint8_t* const dd = (const uint8_t*)(eng->inl_data + d->data_off);
    const uint32_t klines = (d->tok_count + 63u) >> 6;
    const uint32_t dlines = (d->tok_count + 15u) >> 4;
    for (uint32_t i = 0u; i < klines && i < 4u; i += 1u)
    {
        _mm_prefetch((const char*)(k + (i << 6)), _MM_HINT_T0);
    }
    for (uint32_t i = 0u; i < dlines && i < 16u; i += 1u)
    {
        _mm_prefetch((const char*)(dd + (i << 6)), _MM_HINT_T0);
    }
    if (d->params_lazy)
    {
        _mm_prefetch((const char*)(eng->lazy_tok_k + d->param_off), _MM_HINT_T0);
        _mm_prefetch((const char*)(eng->lazy_tok_d + d->param_off), _MM_HINT_T0);
        _mm_prefetch((const char*)(eng->lazy_tok_d + d->param_off) + 64, _MM_HINT_T0);
    }
}

BUSTER_WF_PRESERVE_COLD
static bool wf_defer_static_inline_cold(
    WfEngine* eng, uint32_t name_id, uint32_t ret_ty, uint32_t fn_flags,
    const uint32_t* pids, const uint32_t* ptys,
    uint32_t nparams, bool is_variadic, uint32_t body_start, uint32_t body_end)
{
    bool result;
    bool done = false;
    // In a unity unit wf_flush_queued_fns keeps functions back as well. The ones it still holds were defined
    // before this one: they go first, so that the kept functions stand in the order of their definitions
    // whatever the tile target.
    if (BUSTER_UNLIKELY(eng->lazy_static_fns && eng->qfn_count != 0u))
    {
        wf_flush_queued_fns(eng);
    }
    if (body_end <= body_start)
    {
        result = false;
    }
    else
    {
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
                if (dm != MAP_FAILED)
                {
                    (void)munmap(dm, (size_t)dcap * sizeof(WfDeferredInline));
                }
                if (pm != MAP_FAILED)
                {
                    (void)munmap(pm, (size_t)pcap * 2u * sizeof(uint32_t));
                }
                if (tm != MAP_FAILED)
                {
                    (void)munmap(tm, (size_t)tcap * 5u);
                }
                result = false;
                done = true;
            }
            else
            {
                (void)madvise(dm, (size_t)dcap * sizeof(WfDeferredInline), MADV_NOHUGEPAGE);
                (void)madvise(pm, (size_t)pcap * 2u * sizeof(uint32_t), MADV_NOHUGEPAGE);
                (void)madvise(tm, (size_t)tcap * 5u, eng->lazy_static_fns ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
                eng->inl_defs = dm;
                eng->inl_def_cap = dcap;
                eng->inl_param_ids = (uint32_t*)pm;
                eng->inl_param_types = eng->inl_param_ids + pcap;
                eng->inl_param_cap = pcap;
                eng->inl_data = (uint32_t*)tm;
                eng->inl_kind = (uint8_t*)tm + (size_t)tcap * 4u;
                eng->inl_tok_cap = tcap;
            }
        }
        if (!done)
        {
            if (BUSTER_UNLIKELY(eng->inl_def_count >= eng->inl_def_cap || !wf_inl_store_fits(eng, tok_count)))
            {
                const uint64_t need_toks = wf_inl_need_toks(eng, tok_count);
                const uint32_t grow_toks = need_toks <= 4194304u ? (uint32_t)need_toks : 4194305u;
                (void)wf_grow_inl_cold(eng, eng->inl_def_count + 1u, grow_toks);
            }
            if (eng->inl_def_count >= eng->inl_def_cap ||
                eng->inl_param_used + nparams > eng->inl_param_cap ||
                !wf_inl_store_fits(eng, tok_count))
            {
                result = false;
            }
            else
            {
                const uint32_t poff = eng->inl_param_used;
                for (uint32_t a = 0u; a < nparams && a < BUSTER_WF_MAX_PARAMS; a += 1u)
                {
                    eng->inl_param_ids[poff + a] = pids[a];
                    eng->inl_param_types[poff + a] = ptys[a];
                }
                eng->inl_param_used += nparams;
                uint32_t doff = 0u;
                const uint32_t toff = wf_inl_store_body(eng, eng->tile, body_start, tok_count, &doff);
                WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
                defs[eng->inl_def_count++] = (WfDeferredInline){
                    .name_id = name_id,
                    .ret_ty = ret_ty,
                    .fn_flags = fn_flags,
                    .nparams = nparams,
                    .param_off = poff,
                    .tok_off = toff,
                    .data_off = doff,
                    .tok_count = tok_count,
                    .is_variadic = is_variadic,
                    .emitted = false,
                    .params_lazy = false,
                    .pack = eng->pragma_pack,
                };
                if (BUSTER_UNLIKELY(eng->decl_keep_fn))
                {
                    wf_keep_fn_note(eng, name_id);
                }
                result = true;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD
static uint32_t wf_try_defer_inline_lazy_cold(
    WfEngine* eng, uint32_t name_id, uint32_t base_ty,
    uint32_t ps, uint32_t plen, uint32_t meta_start, uint32_t body_start, bool has_trailing_meta,
    uint64_t linkage_bits)
{
    uint32_t next_p = 0u;
    const WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    // As in wf_defer_static_inline_cold: a unity unit's queued functions were defined before this one.
    if (BUSTER_UNLIKELY(eng->lazy_static_fns && eng->qfn_count != 0u))
    {
        wf_flush_queued_fns(eng);
    }
    if (BUSTER_UNLIKELY(has_trailing_meta))
    {
        uint32_t mp = meta_start;
        while (mp < body_start)
        {
            if (kinds[mp] == WF_TOK_KW_ATTRIBUTE)
            {
                wf_skip_attr_cold(eng, &mp, body_start, NULL);
            }
            else
            {
                mp += 1u;
            }
        }
    }
    const uint32_t body_end = wf_next_bit_long(tile->rbrace_b0_mask, body_start + 1u, count);
    if (BUSTER_LIKELY(!eng->decl_is_weak && eng->decl_alias_target_id == 0u &&
                         body_end > body_start && body_end < count &&
                         (body_end - body_start) + 1u + plen + 2u <= BUSTER_WF_TILE_MAX - 64u))
    {
        bool deferred = false;
        const WfBind prev_b = eng->binds[name_id];
        const bool prev_is_fn = (wf_bind_sym_kind(prev_b) == WF_SYM_FUNC);
        const uint16_t prev_pidx = eng->fn_proto_idx[name_id];
        const uint32_t prev_sig = prev_is_fn ? wf_bind_fn_sig(prev_b) : 0u;
        const bool prev_is_var = (prev_sig != 0u && prev_sig <= eng->fn_sig_count && eng->fn_sigs[prev_sig].is_variadic != 0u);
        const uint64_t kept_linkage = (prev_is_fn ? (prev_b & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u) | (linkage_bits & BUSTER_WF_FUNC_LINKAGE_MASK);
        if (BUSTER_UNLIKELY(eng->qfn_count != 0u && prev_is_fn))
        {
            if ((prev_pidx != 0u && eng->lazy_protos[prev_pidx].tok_len == 0u) ||
                (prev_pidx == 0u && (prev_is_var || wf_val_type(prev_b) != base_ty)))
            {
                wf_flush_queued_fns(eng);
            }
        }
        const bool already_final =
            (prev_is_fn && prev_pidx == 0u && !prev_is_var &&
             wf_val_type(prev_b) == base_ty &&
             (eng->ident_sym_idx[name_id] != 0u || prev_sig != 0u || wf_bind_fn_p64_mask(prev_b) != 0u));
        const bool ret_special = wf_ty_is_float(base_ty) || wf_ty_is_bool(base_ty) ||
                                 wf_ty_is_i128(base_ty) || wf_ty_is_ldouble(base_ty) ||
                                 ((base_ty & BUSTER_WF_TY_STRUCT) != 0u && (base_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
        const bool no_params = (plen == 0u) || (plen == 1u && kinds[ps] == WF_TOK_KW_VOID);
        if (no_params)
        {
            if (wf_defer_static_inline_cold(eng, name_id, base_ty, (ret_special ? 2u : 0u) | 1u, NULL, NULL, 0u, false, body_start, body_end))
            {
                if (BUSTER_UNLIKELY(prev_pidx != 0u))
                {
                    eng->fn_proto_idx[name_id] = 0u;
                }
                if (ret_special || prev_sig != 0u)
                {
                    wf_bind_func_sig_cold(eng, name_id, base_ty, NULL, 0u, false, kept_linkage);
                }
                else
                {
                    wf_set_bind(eng, name_id, wf_bind_func(base_ty, 0u, false, 0u) | kept_linkage);
                }
                deferred = true;
            }
        }
        else
        {
            if (BUSTER_UNLIKELY(eng->lazy_tok_used + plen > eng->lazy_tok_cap))
            {
                (void)wf_grow_lazy_toks_cold(eng, eng->lazy_tok_used + plen);
            }
            if (BUSTER_UNLIKELY(!already_final && eng->lazy_proto_count + 1u >= eng->lazy_proto_cap))
            {
                (void)wf_grow_lazy_protos_cold(eng);
            }
            if (eng->lazy_tok_used + plen <= eng->lazy_tok_cap &&
                (already_final || eng->lazy_proto_count + 1u < eng->lazy_proto_cap))
            {
                const uint32_t tok_count = (body_end - body_start) + 1u;
                if (BUSTER_UNLIKELY(eng->inl_defs != NULL &&
                                     (eng->inl_def_count >= eng->inl_def_cap || !wf_inl_store_fits(eng, tok_count))))
                {
                    const uint64_t need_toks = wf_inl_need_toks(eng, tok_count);
                    const uint32_t grow_toks = need_toks <= 4194304u ? (uint32_t)need_toks : 4194305u;
                    (void)wf_grow_inl_cold(eng, eng->inl_def_count + 1u, grow_toks);
                }
                if (BUSTER_LIKELY(eng->inl_defs != NULL &&
                                     eng->inl_def_count < eng->inl_def_cap &&
                                     wf_inl_store_fits(eng, tok_count)))
                {
                    const uint32_t off = eng->lazy_tok_used;
                    eng->lazy_tok_used = off + plen;
                    memcpy(eng->lazy_tok_k + off, kinds + ps, plen);
                    memcpy(eng->lazy_tok_d + off, datas + ps, (size_t)plen * sizeof(uint32_t));
                    uint32_t doff = 0u;
                    const uint32_t toff = wf_inl_store_body(eng, tile, body_start, tok_count, &doff);
                    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
                    defs[eng->inl_def_count++] = (WfDeferredInline){
                        .name_id = name_id,
                        .ret_ty = base_ty,
                        .fn_flags = 1u,
                        .nparams = plen,
                        .param_off = off,
                        .tok_off = toff,
                        .data_off = doff,
                        .tok_count = tok_count,
                        .is_variadic = false,
                        .emitted = false,
                        .params_lazy = true,
                        .pack = eng->pragma_pack,
                    };
                    if (!already_final)
                    {
                        const uint32_t pidx = ++eng->lazy_proto_count;
                        eng->lazy_protos[pidx] = (WfLazyProto){ .tok_off = off, .tok_len = plen, .ret_type = base_ty, .name_id = name_id };
                        eng->fn_proto_idx[name_id] = (uint16_t)pidx;
                        wf_set_bind(eng, name_id, wf_bind_func(base_ty, 0u, true, 0u) | kept_linkage);
                    }
                    else if ((prev_b & BUSTER_WF_FUNC_LINKAGE_MASK) != kept_linkage)
                    {
                        wf_set_bind(eng, name_id, prev_b | kept_linkage);
                    }
                    deferred = true;
                }
            }
        }
        if (deferred)
        {
#if BUSTER_WF_ENABLE_TRACE
            if (BUSTER_UNLIKELY(eng->census != NULL))
            {
                eng->census->fs_fn_def += 1u;
            }
#endif
            // `used` and the like: wf_emit_referenced_inlines_cold names it at the unit's end.
            if (BUSTER_UNLIKELY(eng->decl_keep_fn))
            {
                wf_keep_fn_note(eng, name_id);
            }
            next_p = body_end + 1u;
        }
    }
    return next_p;
}

// A top-level initializer longer than a tile is lowered across tiles. Where a tile's part stops, braces (and in
// principle parentheses) are still open, and the driver scans the rest of the tile again from depth 0
// (wf_structure_tile at carry 0), so that tile's depths would be too low by the open count: they wrap below zero when
// the initializer closes, and the `{` after it reads as 254 or more levels deep (#5453). The function therefore hands
// back that many of its consumed tokens, rewritten as the open `{` and `(`: the next tile starts with them, its scan
// starts at the true depths, and its part of the initializer starts after them (`stream_init_lead`). The open counts
// are the tile's own depths at the stop, exact because each tile's scan starts at the true depth; the root `{` stays
// open while the stream is active, and every open token lies before the stop, so the lead fits in the consumed part.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_stream_init_continue_cold(WfEngine* eng, uint32_t p, bool is_eof)
{
    WfStreamInit* const si = &eng->stream_init;
    const WfTile* const tile = eng->tile;
    const uint32_t count = tile->count;
    const uint8_t* const kinds = tile->kind;
    const uint32_t stop_at = is_eof ? count : (count > 1024u ? count - 1024u : 0u);
    p += eng->stream_init_lead;

    // 16-wide AVX-512 flat integer array fast lane (e.g. multi-megabyte embedded font/icon/LUT U8/U16/U32/U64 arrays).
    if (si->sp == 1u && si->st[0].is_array)
    {
        p = wf_init_flat_int_array_avx512(eng, &si->st[0], si->data_off, si->root_unbounded, &si->written, p, stop_at);
    }

    p = wf_init_global_step_cold(eng, si->st, &si->sp, si->data_off, si->root_unbounded, &si->written, p, stop_at, count);

    if (si->sp == 0u)
    {
        if (p < count && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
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
        if (si->data_off + written > eng->data_used)
        {
            eng->data_used = si->data_off + written;
        }
        uint32_t sym_idx = eng->ident_sym_idx[si->cur_name];
        if (sym_idx != 0u)
        {
            const bool was_local = (eng->syms[sym_idx].bind == STB_LOCAL);
            const bool is_local = (si->sbind == STB_LOCAL);
            if (was_local != is_local)
            {
                if (is_local)
                {
                    eng->local_sym_count += 1u;
                }
                else
                {
                    eng->local_sym_count -= 1u;
                }
            }
            eng->syms[sym_idx].shndx = BUSTER_WF_SH_DATA;
            eng->syms[sym_idx].value = si->data_off;
            eng->syms[sym_idx].size = written;
            eng->syms[sym_idx].bind = si->sbind;
            eng->syms[sym_idx].type = STT_OBJECT;
            if (eng->ident_asm_off[si->cur_name] != 0u)
            {
                eng->syms[sym_idx].name_off = eng->ident_asm_off[si->cur_name];
            }
        }
        else
        {
            sym_idx = wf_add_sym_id(eng, si->cur_name, BUSTER_WF_SH_DATA, si->data_off, written, si->sbind, STT_OBJECT);
            wf_set_ident_sym_idx(eng, si->cur_name, sym_idx);
        }
        wf_set_bind(eng, si->cur_name, wf_bind_sym(WF_SYM_GLOBAL_DATA, gty));
        si->active = false;
    }
    uint32_t lead = 0u;
    if (si->active && p > 0u)
    {
        const uint32_t open_b = tile->brace_depth[p - 1u];
        const uint32_t open_p = tile->paren_depth[p - 1u];
        if (open_b + open_p <= p)
        {
            lead = open_b + open_p;
            memset(tile->kind + p - lead, WF_TOK_LBRACE, open_b);
            memset(tile->kind + p - open_p, WF_TOK_LPAREN, open_p);
        }
    }
    eng->stream_init_lead = (uint16_t)lead;
    return p - lead;
}

BUSTER_WF_PRESERVE_COLD
static uint32_t wf_try_begin_stream_init_cold(WfEngine* eng, uint32_t count)
{
    uint32_t result;
    bool done = false;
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
        if (k == WF_TOK_LPAREN)
        {
            pd += 1u;
        }
        else if (k == WF_TOK_RPAREN && pd > 0u)
        {
            pd -= 1u;
        }
        else if (k == WF_TOK_LBRACKET)
        {
            bd += 1u;
        }
        else if (k == WF_TOK_RBRACKET && bd > 0u)
        {
            bd -= 1u;
        }
        else if (k == WF_TOK_LBRACE)
        {
            if (pd == 0u && bd == 0u && cd == 0u && q > 0u && kinds[q - 1u] == WF_TOK_RPAREN)
            {
                result = 0u;
                done = true;
                break;
            }
            cd += 1u;
        }
        else if (k == WF_TOK_RBRACE && cd > 0u)
        {
            cd -= 1u;
        }
        else if (pd == 0u && bd == 0u && cd == 0u)
        {
            if (k == WF_TOK_SEMI)
            {
                result = 0u;
                done = true;
                break;
            }
            if (k == WF_TOK_ASSIGN && q + 1u < count && kinds[q + 1u] == WF_TOK_LBRACE)
            {
                found_assign_brace = true;
                break;
            }
        }
    }
    if (!done)
    {
        if (!found_assign_brace)
        {
            result = 0u;
        }
        else
        {
            uint32_t p = 0u;
            while (p < scan_lim && (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION))
            {
                p += 1u;
            }
            eng->decl_is_weak = false;
            eng->decl_is_inline = false;
            eng->decl_is_gnu_inline = false;
            eng->decl_keep_fn = false;
            eng->decl_is_tls = false;
            eng->decl_vec_size = 0u;
            eng->decl_attr_align = 0u;
            eng->decl_alias_target_id = 0u;
            uint32_t pt_spec = 0u;
            bool pt_st = false, pt_ex = false, pt_td = false;
            if (!wf_parse_type_spec(eng, &p, count, &pt_spec, &pt_st, &pt_ex, &pt_td) || pt_td || pt_ex || eng->decl_is_tls)
            {
                result = 0u;
            }
            else
            {
                const uint8_t pt_base_ex = eng->last_ty_extra;
                uint32_t cur_ty = pt_spec;
                bool top_c = (pt_base_ex & 8u) != 0u;
                bool ptr_c = (pt_base_ex & 1u) != 0u;
                while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                     kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
                {
                    if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                    {
                        wf_skip_attr_cold(eng, &p, count, NULL);
                        continue;
                    }
                    if (kinds[p] == WF_TOK_STAR)
                    {
                        ptr_c = top_c;
                        top_c = false;
                        cur_ty = wf_ty_ptr(cur_ty, 0u);
                    }
                    else if (kinds[p] == WF_TOK_KW_CONST)
                    {
                        top_c = true;
                    }
                    p += 1u;
                }
                if (p >= count || kinds[p] != WF_TOK_IDENT)
                {
                    result = 0u;
                }
                else
                {
                    const uint32_t cur_name = datas[p++];
                    const uint8_t pt_decl_ex = (uint8_t)((pt_base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));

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
                            if (dv > 0)
                            {
                                d = wf_array_dim(eng, dv);
                            }
                        }
                        if (p < count && kinds[p] == WF_TOK_RBRACKET)
                        {
                            p += 1u;
                        }
                        if (nd < 8u)
                        {
                            dims[nd++] = d;
                        }
                    }
                    while (p < count && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM))
                    {
                        if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                        {
                            wf_skip_attr_cold(eng, &p, count, NULL);
                        }
                        else
                        {
                            wf_parse_asm_rename_cold(eng, &p, count, cur_name);
                        }
                    }
                    if (p + 1u >= count || kinds[p] != WF_TOK_ASSIGN || kinds[p + 1u] != WF_TOK_LBRACE)
                    {
                        result = 0u;
                    }
                    else
                    {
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
                            if (min_sz > 0u)
                            {
                                memset(eng->data_sec + doff, 0, min_sz);
                            }
                        }
                        else
                        {
                            wf_fail_cold(eng, "data section capacity exceeded");
                        }
                        if (doff + min_sz > eng->data_used)
                        {
                            eng->data_used = doff + min_sz;
                        }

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
                        eng->stream_init_lead = 0u;
                        result = wf_stream_init_continue_cold(eng, p, false);
                    }
                }
            }
        }
    }
    return result;
}

BUSTER_WF_COLD_OZ
static uint32_t wf_parse_fn_param_slow_cold(
    WfEngine* eng, uint32_t p, uint32_t count,
    uint32_t* dst_pids, uint32_t* dst_ptys, uint32_t* nparams_io, uint32_t* p64_mask_io,
    bool* has_special_io, bool* record_sig_io)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint8_t pk0 = kinds[p];
    const uint8_t pk1 = kinds[p + 1u];
    uint32_t nparams = *nparams_io;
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
                if (kinds[p] == WF_TOK_LPAREN)
                {
                    nested_fp = true;
                }
                else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                {
                    extra_stars += 1u;
                }
                p += 1u;
            }
            if (p < count && kinds[p] == WF_TOK_IDENT)
            {
                pid = datas[p++];
            }
            p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p, count, pd);
            if (p < count && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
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
                        if (dv > 0)
                        {
                            d = wf_array_dim(eng, dv);
                        }
                    }
                    if (p < count && kinds[p] == WF_TOK_RBRACKET)
                    {
                        p += 1u;
                    }
                    if (nd < 8u)
                    {
                        dims[nd++] = d;
                    }
                }
                for (int di = (int)nd - 1; di >= 0; di -= 1)
                {
                    pty = wf_make_array_type_cold(eng, pty, dims[di]);
                }
                pty = (pty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
            }
            else
            {
                while (p < count && kinds[p] == WF_TOK_LPAREN)
                {
                    const uint8_t pd2 = tile->paren_depth[p];
                    p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                    if (p < count && kinds[p] == WF_TOK_RPAREN)
                    {
                        p += 1u;
                    }
                }
                pty = nested_fp ? wf_ty_fnptr(wf_ty_fnptr(pty)) : wf_ty_fnptr(pty);
                for (uint32_t es = 0u; es < extra_stars; es += 1u)
                {
                    pty = wf_ty_ptr(pty, 0u);
                }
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
                    if (dv > 0)
                    {
                        d = wf_array_dim(eng, dv);
                    }
                }
                if (p < count && kinds[p] == WF_TOK_RBRACKET)
                {
                    p += 1u;
                }
                if (nd < 8u)
                {
                    dims[nd++] = d;
                }
            }
            for (int di = (int)nd - 1; di >= 0; di -= 1)
            {
                pty = wf_make_array_type_cold(eng, pty, dims[di]);
            }
        }
        if ((pty & BUSTER_WF_TY_ARRAY) != 0u)
        {
            pty = wf_ty_decay_array(eng, pty);
        }
        if (p < count && kinds[p] == WF_TOK_KW_ATTRIBUTE)
        {
            wf_skip_attr_cold(eng, &p, count, NULL);
        }
        const bool is_ptr = (pty & BUSTER_WF_TY_PTR_MASK) != 0u;
        if (!is_ptr && pty != wf_ty_scalar(2u, false))
        {
            *record_sig_io = true;
        }
        if (wf_ty_is_float(pty) || wf_ty_is_bool(pty) || wf_ty_is_i128(pty) || wf_ty_is_ldouble(pty) ||
            ((pty & BUSTER_WF_TY_STRUCT) != 0u && !is_ptr) ||
            (!is_ptr && wf_ty_size_log2(pty) == 3u))
        {
            *has_special_io = true;
        }
        if (nparams < BUSTER_WF_MAX_PARAMS)
        {
            dst_pids[nparams] = pid;
            dst_ptys[nparams] = pty;
            if (nparams < 6u && wf_ty_size_log2(pty) == 3u)
            {
                *p64_mask_io |= UINT32_C(1) << nparams;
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
        if (nparams < BUSTER_WF_MAX_PARAMS)
        {
            dst_pids[nparams] = datas[p];
            dst_ptys[nparams] = wf_ty_scalar(2u, false);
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
    }
    *nparams_io = nparams;
    return p;
}

typedef struct WfFnParamRes WfFnParamRes;
struct WfFnParamRes
{
    uint32_t* dst_pids;
    uint32_t* dst_ptys;
    uint32_t nparams;
    uint32_t p64_mask;
    bool is_variadic;
    bool has_special;
    bool record_sig;
};

BUSTER_WF_WARM_FE
static uint32_t wf_parse_fn_params_cold(
    WfEngine* eng, uint32_t p, uint32_t count, uint32_t base_ty, WfFnParamRes* io)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const WfBind* const binds = eng->binds;
    uint32_t* const dst_pids = io->dst_pids;
    uint32_t* const dst_ptys = io->dst_ptys;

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
        if (pk0 == WF_TOK_KW_VOID && pk1 == WF_TOK_RPAREN)
        {
            p += 2u;
            break;
        }
        if (BUSTER_UNLIKELY(pk0 == WF_TOK_DOT && p + 2u < count && pk1 == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT))
        {
            is_variadic = true;
            has_special_param = true;
            record_sig = true;
            p += 3u;
            if (p < count && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            break;
        }
        if (BUSTER_UNLIKELY(p >= count))
        {
            break;
        }

        // Unified fast path: `[const] (prim | unsigned prim | typedef | known struct/union) [const] [*|const|restrict|volatile]* [name] (, | ))`
        uint32_t q = (pk0 == WF_TOK_KW_CONST) ? (p + 1u) : p;
        const uint8_t bk = kinds[q];
        uint32_t pty = 0u;
        bool f_ok = false;
        if (bk == WF_TOK_IDENT)
        {
            const WfBind tb = binds[datas[q]];
            if (BUSTER_LIKELY(wf_bind_sym_kind(tb) == WF_SYM_TYPEDEF))
            {
                pty = wf_val_type(tb);
                q += 1u;
                f_ok = true;
            }
        }
        else if ((uint32_t)(bk - WF_TOK_KW_VOID) <= 4u || bk == WF_TOK_KW_DOUBLE || bk == WF_TOK_KW_FLOAT || bk == WF_TOK_KW_BOOL)
        {
            static const uint32_t wf_fp_prim5[5] = {
                BUSTER_WF_TY_VOID, 0u, 1u, 2u, 3u,
            };
            if (bk <= WF_TOK_KW_LONG)
            {
                pty = wf_fp_prim5[bk - WF_TOK_KW_VOID];
            }
            else if (bk == WF_TOK_KW_DOUBLE)
            {
                pty = wf_ty_float(true);
            }
            else if (bk == WF_TOK_KW_FLOAT)
            {
                pty = wf_ty_float(false);
            }
            else
            {
                pty = wf_ty_bool();
            }
            q += 1u;
            f_ok = true;
        }
        else if (bk == WF_TOK_KW_UNSIGNED && (uint32_t)(kinds[q + 1u] - WF_TOK_KW_CHAR) <= 3u)
        {
            pty = wf_ty_scalar((uint32_t)(kinds[q + 1u] - WF_TOK_KW_CHAR), true);
            q += 2u;
            f_ok = true;
        }
        else if ((bk == WF_TOK_KW_STRUCT || bk == WF_TOK_KW_UNION) && kinds[q + 1u] == WF_TOK_IDENT)
        {
            const uint32_t sid = eng->tag_struct_id[datas[q + 1u]];
            if (sid != 0u)
            {
                pty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                q += 2u;
                f_ok = true;
            }
        }

        if (BUSTER_LIKELY(f_ok))
        {
            uint32_t stars = 0u;
            while (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                   kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE)
            {
                if (kinds[q] == WF_TOK_STAR)
                {
                    pty = wf_ty_ptr(pty, 0u);
                    stars += 1u;
                }
                q += 1u;
            }
            const bool named = (kinds[q] == WF_TOK_IDENT);
            const uint32_t end = named ? (q + 1u) : q;
            const uint8_t sep = kinds[end];
            if (BUSTER_LIKELY((sep == WF_TOK_COMMA || sep == WF_TOK_RPAREN) && (bk != WF_TOK_KW_VOID || stars != 0u)))
            {
                if (BUSTER_UNLIKELY((pty & BUSTER_WF_TY_ARRAY) != 0u))
                {
                    pty = wf_ty_decay_array(eng, pty);
                }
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
                if (BUSTER_LIKELY(nparams < BUSTER_WF_MAX_PARAMS))
                {
                    dst_pids[nparams] = named ? datas[q] : 0u;
                    dst_ptys[nparams] = pty;
                    if (nparams < 6u && wf_ty_size_log2(pty) == 3u)
                    {
                        p64_mask |= UINT32_C(1) << nparams;
                    }
                    nparams += 1u;
                }
                else
                {
                    wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
                }
                p = end + 1u;
                if (sep == WF_TOK_COMMA)
                {
                    continue;
                }
                break;
            }
        }

        p = wf_parse_fn_param_slow_cold(eng, p, count, dst_pids, dst_ptys, &nparams, &p64_mask, &has_special_param, &record_sig);
        const uint8_t sep = kinds[p];
        if (sep == WF_TOK_COMMA)
        {
            p += 1u;
            continue;
        }
        if (sep == WF_TOK_RPAREN)
        {
            p += 1u;
            break;
        }
        if (p == old_pp && p < count)
        {
            p += 1u;
        }
    }
    if (nparams > 6u)
    {
        has_special_param = true;
    }
    io->nparams = nparams;
    io->p64_mask = p64_mask;
    io->is_variadic = is_variadic;
    io->has_special = has_special_param;
    io->record_sig = record_sig;
    return p;
}

BUSTER_WF_PRESERVE_COLD
static void wf_materialize_fn_proto_cold(WfEngine* eng, uint32_t name_id)
{
    const uint16_t pidx = eng->fn_proto_idx[name_id];
    if (pidx != 0u)
    {
        eng->fn_proto_idx[name_id] = 0u;
        const WfLazyProto lp = eng->lazy_protos[pidx];

        const uint32_t saved_undo = eng->undo_count;
        WfBind* const saved_locals = eng->lazy_saved_locals;
        if (BUSTER_UNLIKELY(saved_undo > 0u))
        {
            for (int u = (int)saved_undo - 1; u >= 0; u -= 1)
            {
                const uint32_t uid = eng->undo[u].ident_id;
                saved_locals[u] = eng->binds[uid];
                eng->binds[uid] = eng->undo[u].prev;
            }
            eng->undo_count = 0u;
        }

        WfFnParamRes pr = {
            .dst_pids = eng->param_ids_ext,
            .dst_ptys = eng->param_types_ext,
        };
        if (lp.tok_len == 0u)
        {
            pr.is_variadic = true;
            pr.has_special = true;
            pr.record_sig = true;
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
                (void)wf_parse_fn_params_cold(eng, base, rp_pos + 2u, lp.ret_type, &pr);
            }
            eng->last_ty_extra = prev_last_ex;
            eng->tile = prev_tile;
            eng->lazy_tile_used = prev_lused;
        }

        if (BUSTER_UNLIKELY(saved_undo > 0u))
        {
            for (uint32_t u = 0u; u < saved_undo; u += 1u)
            {
                eng->binds[eng->undo[u].ident_id] = saved_locals[u];
            }
            eng->undo_count = saved_undo;
        }

        const WfBind cur_b = eng->binds[name_id];
        const bool cur_is_fn = (wf_bind_sym_kind(cur_b) == WF_SYM_FUNC);
        const uint64_t kept_linkage = cur_is_fn ? (cur_b & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u;
        if (pr.has_special || pr.record_sig || (cur_is_fn && wf_bind_fn_sig(cur_b) != 0u))
        {
            wf_bind_func_sig_cold(eng, name_id, lp.ret_type, eng->param_types_ext, pr.nparams, pr.is_variadic, kept_linkage);
        }
        else
        {
            wf_set_bind(eng, name_id, wf_bind_func(lp.ret_type, 0u, false, pr.p64_mask) | kept_linkage);
        }
    }
}

BUSTER_WF_WARM_OZ
static void wf_flush_queued_fns(WfEngine* eng)
{
    const uint32_t n = eng->qfn_count;
    if (n != 0u)
    {
        eng->qfn_count = 0u;
        eng->qfn_pused = 0u;
        const bool saved_weak = eng->decl_is_weak;
        const bool saved_inl = eng->decl_is_inline;
        const bool saved_gnu_inl = eng->decl_is_gnu_inline;
        const bool saved_keep = eng->decl_keep_fn;
        const bool saved_tls = eng->decl_is_tls;
        const bool saved_packed = eng->decl_is_packed;
        const bool saved_var = eng->fn_is_variadic;
        const uint32_t saved_alias = eng->decl_alias_target_id;
        const uint32_t saved_vec = eng->decl_vec_size;
        const uint32_t saved_align = eng->decl_attr_align;
        const uint8_t saved_extra = eng->last_ty_extra;
        const uint32_t prev_stg = wf_perf_push(eng, WF_STG_FUNC_BODY);
        const WfFnJob* const qfn = eng->qfn;
        const uint32_t* const qpids = eng->qfn_pids;
        const uint32_t* const qptys = eng->qfn_ptys;
        // A unity unit keeps a plain static function back until something names it, as every unit does a static
        // inline one. One that earlier code already named is lowered here, and so is one that `used` and the like
        // keep in the object.
        const bool lazy = eng->lazy_static_fns;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const WfFnJob job = qfn[i];
            if (BUSTER_UNLIKELY(lazy))
            {
                eng->decl_keep_fn = false;
                if ((job.fn_flags & 1u) != 0u && job.keep == 0u && eng->ident_sym_idx[job.name_id] == 0u &&
                    wf_defer_static_inline_cold(eng, job.name_id, job.ret_ty, job.fn_flags, qpids + job.p_off, qptys + job.p_off,
                                                job.nparams, job.is_variadic != 0u, job.body_start, job.body_end))
                {
                    continue;
                }
            }
            eng->cur_param_ids = qpids + job.p_off;
            eng->cur_param_types = qptys + job.p_off;
            eng->fn_is_variadic = (job.is_variadic != 0u);
            eng->decl_is_weak = (job.is_weak != 0u);
            wf_lower_function(eng, job.name_id, job.ret_ty, job.fn_flags, job.body_start, job.body_end);
        }
        wf_perf_pop(eng, prev_stg);
        eng->decl_is_weak = saved_weak;
        eng->decl_is_inline = saved_inl;
        eng->decl_is_gnu_inline = saved_gnu_inl;
        eng->decl_keep_fn = saved_keep;
        eng->decl_is_tls = saved_tls;
        eng->decl_is_packed = saved_packed;
        eng->fn_is_variadic = saved_var;
        eng->decl_alias_target_id = saved_alias;
        eng->decl_vec_size = saved_vec;
        eng->decl_attr_align = saved_align;
        eng->last_ty_extra = saved_extra;
    }
}

BUSTER_WF_COLD_OZ
static uint32_t wf_find_tile_safe_limit_cold(const WfEngine* eng, const WfTile* tile, uint32_t count)
{
    uint32_t safe_limit = 0u;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    for (int w = (int)((count - 1u) >> 6); w >= 0; w -= 1)
    {
        uint64_t bits = tile->top_end_mask[w];
        while (bits != 0u)
        {
            const uint32_t b = 63u - (uint32_t)__builtin_clzll(bits);
            const uint32_t idx = ((uint32_t)w << 6) + b;
            if (kinds[idx] == WF_TOK_SEMI)
            {
                bool in_kr = (idx + 1u < count && kinds[idx + 1u] == WF_TOK_LBRACE);
                if (!in_kr)
                {
                    const uint32_t floor = idx > 256u ? idx - 256u : 0u;
                    for (uint32_t q = idx; q > floor; q -= 1u)
                    {
                        const uint32_t p = q - 1u;
                        if (tile->brace_depth[p] != 0u || kinds[p] == WF_TOK_RBRACE)
                        {
                            break;
                        }
                        if (kinds[p] == WF_TOK_RPAREN && tile->paren_depth[p] == 0u)
                        {
                            uint32_t lp = p;
                            uint32_t pd = 1u;
                            while (lp > 0u && pd > 0u)
                            {
                                lp -= 1u;
                                if (kinds[lp] == WF_TOK_RPAREN)
                                {
                                    pd += 1u;
                                }
                                else if (kinds[lp] == WF_TOK_LPAREN)
                                {
                                    pd -= 1u;
                                }
                            }
                            const uint32_t nt = p + 1u;
                            if (pd == 0u && lp > 0u && kinds[lp - 1u] == WF_TOK_IDENT && nt < idx &&
                                (wf_can_start_type(eng, kinds[nt], datas[nt]) ||
                                 (kinds[nt] == WF_TOK_IDENT && nt + 1u < idx &&
                                  (kinds[nt + 1u] == WF_TOK_IDENT || kinds[nt + 1u] == WF_TOK_STAR))))
                            {
                                in_kr = true;
                            }
                            break;
                        }
                    }
                }
                if (!in_kr)
                {
                    safe_limit = idx + 1u;
                    w = -1;
                    break;
                }
                bits &= ~(UINT64_C(1) << b);
                continue;
            }
            if (idx + 1u < count && tile->paren_depth[idx] == 0u)
            {
                uint32_t mb = idx;
                while (mb > 0u)
                {
                    mb -= 1u;
                    if (kinds[mb] == WF_TOK_LBRACE && tile->brace_depth[mb] == 1u)
                    {
                        break;
                    }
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
                            if (kinds[mp] == WF_TOK_RPAREN)
                            {
                                pd += 1u;
                            }
                            else if (kinds[mp] == WF_TOK_LPAREN)
                            {
                                pd -= 1u;
                            }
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
    return safe_limit;
}

BUSTER_WF_COLD_OZ
static void wf_register_sym_alias_cold(WfEngine* eng, uint32_t name_id, uint32_t decl_flags)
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

BUSTER_WF_COLD_OZ
static uint32_t wf_apply_trailing_meta_cold(WfEngine* eng, uint32_t p, uint32_t end, uint32_t name_id)
{
    const uint8_t* const kinds = eng->tile->kind;
    while (p < end && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM || kinds[p] == WF_TOK_KW_EXTENSION))
    {
        if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
        {
            wf_skip_attr_cold(eng, &p, end, NULL);
        }
        else if (kinds[p] == WF_TOK_KW_ASM)
        {
            if (BUSTER_UNLIKELY(eng->qfn_count != 0u))
            {
                wf_flush_queued_fns(eng);
            }
            wf_parse_asm_rename_cold(eng, &p, end, name_id);
        }
        else
        {
            p += 1u;
        }
    }
    return p;
}

BUSTER_WF_COLD_OZ
static uint32_t wf_parse_kr_params_cold(
    WfEngine* eng, uint32_t p, uint32_t count, uint32_t nparams,
    const uint32_t* pids, uint32_t* ptys, bool* has_special_io, bool* record_sig_io)
{
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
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
                while (p < ksemi && kinds[p] == WF_TOK_STAR)
                {
                    dty = wf_ty_ptr(dty, 0u);
                    p += 1u;
                }
                if (p < ksemi && kinds[p] == WF_TOK_IDENT)
                {
                    const uint32_t kid = datas[p++];
                    for (uint32_t a = 0u; a < nparams; a += 1u)
                    {
                        if (pids[a] == kid)
                        {
                            ptys[a] = dty;
                            *has_special_io = true;
                            *record_sig_io = true;
                        }
                    }
                }
                if (p < ksemi && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                else
                {
                    break;
                }
            }
            p = ksemi < count ? ksemi + 1u : count;
        }
        if (p == old_kp)
        {
            p += 1u;
        }
    }
    return p;
}

typedef struct WfSlowDecl WfSlowDecl;
struct WfSlowDecl
{
    uint32_t p;
    uint32_t base_ty;
    uint32_t spec_ty;
    uint32_t decl_flags;
    uint32_t name_id;
    bool ret_fnptr;
};

BUSTER_WF_COLD
static bool wf_lower_tile_slow_decl_cold(WfEngine* eng, uint32_t count, WfSlowDecl* io)
{
    bool proceed = false;
    const WfTile* const tile = eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    uint32_t p = io->p;
    uint32_t tp = p;
    uint32_t pt_spec = 0u;
    bool pt_st = false;
    bool pt_ex = false;
    bool pt_td = false;
    if (!wf_parse_type_spec(eng, &tp, count, &pt_spec, &pt_st, &pt_ex, &pt_td))
    {
        p = tp + 1u;
    }
    else
    {
        const bool pt_inl = eng->decl_is_inline;
        const bool pt_gnu_inl = eng->decl_is_gnu_inline;
        const bool pt_tls = eng->decl_is_tls;
        const uint8_t pt_base_ex = eng->last_ty_extra;
        p = tp;
        if (kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else if (BUSTER_UNLIKELY(pt_td))
        {
            p = wf_lower_typedef_cold(eng, p, count, pt_spec);
        }
        else
        {
            uint32_t pt_ty = pt_spec;
            bool top_c = (pt_base_ex & 8u) != 0u;
            bool ptr_c = (pt_base_ex & 1u) != 0u;
            while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT ||
                                 kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_ATTRIBUTE))
            {
                if (kinds[p] == WF_TOK_KW_ATTRIBUTE)
                {
                    wf_skip_attr_cold(eng, &p, count, NULL);
                    continue;
                }
                if (kinds[p] == WF_TOK_STAR)
                {
                    ptr_c = top_c;
                    top_c = false;
                    pt_ty = wf_ty_ptr(pt_ty, 0u);
                }
                else if (kinds[p] == WF_TOK_KW_CONST)
                {
                    top_c = true;
                }
                p += 1u;
            }
            const uint8_t pt_decl_ex = (uint8_t)((pt_base_ex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
            bool handled_fp = false;
            if (kinds[p] == WF_TOK_LPAREN && p + 1u < count && kinds[p + 1u] == WF_TOK_STAR)
            {
                const uint8_t outer_pd = tile->paren_depth[p];
                p += 2u;
                bool nested_fp = false;
                uint32_t extra_stars = 0u;
                while (p < count && (kinds[p] == WF_TOK_STAR || kinds[p] == WF_TOK_LPAREN ||
                                     kinds[p] == WF_TOK_KW_CONST || kinds[p] == WF_TOK_KW_RESTRICT))
                {
                    if (kinds[p] == WF_TOK_LPAREN)
                    {
                        nested_fp = true;
                    }
                    else if (kinds[p] == WF_TOK_STAR && !nested_fp)
                    {
                        extra_stars += 1u;
                    }
                    p += 1u;
                }
                if (p < count && kinds[p] == WF_TOK_IDENT)
                {
                    const uint32_t fp_id = datas[p++];
                    if (!nested_fp && extra_stars == 0u && p < count && kinds[p] == WF_TOK_LPAREN)
                    {
                        io->name_id = fp_id;
                        io->base_ty = wf_ty_fnptr(pt_ty);
                        io->spec_ty = pt_spec;
                        io->decl_flags = (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_inl ? 4u : 0u) | ((pt_gnu_inl || eng->decl_is_gnu_inline) ? 8u : 0u);
                        io->ret_fnptr = true;
                        proceed = true;
                        handled_fp = true;
                    }
                    else
                    {
                        uint32_t inner_dims[8];
                        uint32_t inner_nd = 0u;
                        while (p < count && kinds[p] == WF_TOK_LBRACKET)
                        {
                            p += 1u;
                            uint32_t d = 0u;
                            if (p < count && kinds[p] != WF_TOK_RBRACKET)
                            {
                                const int64_t dv = wf_eval_const_expr_cold(eng, p, count, &p);
                                if (dv > 0)
                                {
                                    d = wf_array_dim(eng, dv);
                                }
                            }
                            if (p < count && kinds[p] == WF_TOK_RBRACKET)
                            {
                                p += 1u;
                            }
                            if (inner_nd < 8u)
                            {
                                inner_dims[inner_nd++] = d;
                            }
                        }
                        p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p, count, outer_pd);
                        if (p < count && kinds[p] == WF_TOK_RPAREN)
                        {
                            p += 1u;
                        }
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
                                    if (dv > 0)
                                    {
                                        d = wf_array_dim(eng, dv);
                                    }
                                }
                                if (p < count && kinds[p] == WF_TOK_RBRACKET)
                                {
                                    p += 1u;
                                }
                                if (nd < 8u)
                                {
                                    dims[nd++] = d;
                                }
                            }
                            fp_ty = pt_ty;
                            for (int di = (int)nd - 1; di >= 0; di -= 1)
                            {
                                fp_ty = wf_make_array_type_cold(eng, fp_ty, dims[di]);
                            }
                            fp_ty = (fp_ty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
                        }
                        else
                        {
                            while (p < count && kinds[p] == WF_TOK_LPAREN)
                            {
                                const uint8_t pd2 = tile->paren_depth[p];
                                p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                                if (p < count && kinds[p] == WF_TOK_RPAREN)
                                {
                                    p += 1u;
                                }
                            }
                            for (uint32_t es = 0u; es < extra_stars; es += 1u)
                            {
                                fp_ty = wf_ty_ptr(fp_ty, 0u);
                            }
                        }
                        for (int di = (int)inner_nd - 1; di >= 0; di -= 1)
                        {
                            fp_ty = wf_make_array_type_cold(eng, fp_ty, inner_dims[di]);
                        }
                        eng->last_ty_extra = pt_base_ex;
                        wf_set_ty_extra(eng, fp_id, pt_decl_ex);
                        if (eng->qfn_count != 0u)
                        {
                            wf_flush_queued_fns(eng);
                        }
                        p = wf_lower_global_decl_slow(eng, p, count, fp_id, fp_ty, pt_spec, (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_tls ? 16u : 0u));
                        handled_fp = true;
                    }
                }
            }
            if (!handled_fp)
            {
                uint32_t decl_parens = 0u;
                if (BUSTER_UNLIKELY(kinds[p] == WF_TOK_LPAREN))
                {
                    uint32_t dp = p;
                    while (dp < count && kinds[dp] == WF_TOK_LPAREN)
                    {
                        dp += 1u;
                        decl_parens += 1u;
                    }
                    if (dp < count && kinds[dp] == WF_TOK_IDENT)
                    {
                        uint32_t rp = dp + 1u;
                        uint32_t rem = decl_parens;
                        while (rem > 0u && rp < count && kinds[rp] == WF_TOK_RPAREN)
                        {
                            rp += 1u;
                            rem -= 1u;
                        }
                        if (rem == 0u)
                        {
                            p = dp;
                        }
                        else
                        {
                            decl_parens = 0u;
                        }
                    }
                    else
                    {
                        decl_parens = 0u;
                    }
                }
                if (kinds[p] != WF_TOK_IDENT)
                {
                    p = wf_next_bit(tile->semi_mask, p, count);
                    if (p < count)
                    {
                        p += 1u;
                    }
                }
                else
                {
                    const uint32_t nid = datas[p++];
                    p += decl_parens;
                    eng->last_ty_extra = pt_base_ex;
                    wf_set_ty_extra(eng, nid, pt_decl_ex);
                    io->base_ty = pt_ty;
                    io->spec_ty = pt_spec;
                    io->decl_flags = (pt_st ? 1u : 0u) | (pt_ex ? 2u : 0u) | (pt_inl ? 4u : 0u) |
                                     ((pt_gnu_inl || eng->decl_is_gnu_inline) ? 8u : 0u) | (pt_tls ? 16u : 0u);
                    io->name_id = nid;
                    io->ret_fnptr = false;
                    proceed = true;
                }
            }
        }
    }
    io->p = p;
    return proceed;
}

// A unity unit: three `#include "x.c"` lines. Each step looks at 63 starts, so that `c"` never straddles two.
static bool wf_unit_is_unity(const uint8_t* text, uint64_t size)
{
    const __m512i vc = _mm512_set1_epi8('c');
    const __m512i vq = _mm512_set1_epi8('"');
    uint32_t c_incs = 0u;
    for (uint64_t at = 0u; c_incs < 3u && at < size; at += 63u)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(text + at));
        uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(v, vc) & ((uint64_t)_mm512_cmpeq_epi8_mask(v, vq) >> 1);
        while (m != 0u && c_incs < 3u)
        {
            const uint64_t pos = at + (uint32_t)__builtin_ctzll(m);
            m &= m - 1u;
            if (pos != 0u && pos < size && text[pos - 1u] == '.')
            {
                // `#include` starts the line that holds this `.c"`.
                uint64_t ls = pos;
                while (ls > 0u && text[ls - 1u] != '\n' && pos - ls < 96u)
                {
                    ls -= 1u;
                }
                while (ls < pos && (text[ls] == ' ' || text[ls] == '\t'))
                {
                    ls += 1u;
                }
                if (ls < pos && (text[ls] == '#' || (text[ls] == '%' && ls + 1u < pos && text[ls + 1u] == ':')))
                {
                    ls += text[ls] == '#' ? 1u : 2u; // '%:' (#5303)
                    while (ls < pos && (text[ls] == ' ' || text[ls] == '\t'))
                    {
                        ls += 1u;
                    }
                    if (ls + 7u < pos && memcmp(text + ls, "include", 7u) == 0)
                    {
                        c_incs += 1u;
                    }
                }
            }
        }
    }
    return c_incs >= 3u;
}

// Whether the unit is a unity unit, decided once from the unit's own text alone, so that every driver, tile target
// and batch decides alike. It runs at the unit's first lowered tile: lexing has just read that text, where a scan
// before it cost musl's 1,336-unit batch 0.6% (#4961, 9700X).
BUSTER_WF_PRESERVE_COLD
static void wf_unit_resolve_unity_cold(WfEngine* eng)
{
    eng->unity_checked = true;
    eng->lazy_static_fns = wf_unit_is_unity(eng->src + eng->unit_text_start, eng->unit_text_len);
    if (eng->lazy_static_fns && eng->inl_data != NULL)
    {
        // The kept bodies of a unity unit fill megabytes: back the store's whole huge pages with huge pages, and
        // start payload storage at the first of them, past any 4 KiB head pages. `inl_kind` begins past `inl_data`
        // (already inside [lo, hi)), so `inl_tok_used` stays independent and un-bumped.
        const uintptr_t lo = ((uintptr_t)eng->inl_data + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
        const uintptr_t hi = ((uintptr_t)eng->inl_data + (uintptr_t)eng->inl_tok_cap * 5u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u);
        if (hi > lo)
        {
            if (!eng->inl_store_huge)
            {
                (void)madvise((void*)lo, (size_t)(hi - lo), MADV_HUGEPAGE);
                eng->inl_store_huge = true;
            }
            const uint32_t first_tok = (uint32_t)((lo - (uintptr_t)eng->inl_data + 3u) >> 2);
            if (eng->inl_data_used < first_tok)
            {
                eng->inl_data_used = first_tok;
            }
        }
    }
}

static uint32_t wf_lower_tile(WfEngine* eng, bool is_eof)
{
    uint32_t result;
    bool done = false;
    if (BUSTER_UNLIKELY(!eng->unity_checked))
    {
        wf_unit_resolve_unity_cold(eng);
    }
    const uint32_t prev_stg = wf_perf_push(eng, WF_STG_FILE_SCOPE);
    if (BUSTER_UNLIKELY(eng->stream_init.active))
    {
        const uint32_t r = wf_stream_init_continue_cold(eng, 0u, is_eof);
        wf_perf_pop(eng, prev_stg);
        result = r;
    }
    else
    {
        const WfTile* const tile = eng->tile;
        const uint32_t count = tile->count;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;

        uint32_t safe_limit = count;
        if (!is_eof && count > 0u)
        {
            safe_limit = wf_find_tile_safe_limit_cold(eng, tile, count);
            if (safe_limit == 0u)
            {
                uint32_t sp_pos = 0u;
                if (count >= 16384u)
                {
                    sp_pos = wf_try_begin_stream_init_cold(eng, count);
                }
                wf_perf_pop(eng, prev_stg);
                result = sp_pos;
                done = true;
            }
        }
        if (!done)
        {
            const WfBind* const binds = eng->binds;
            uint32_t p = 0u;
            while (p < safe_limit)
            {
                const uint8_t k0 = kinds[p];
                if (k0 == WF_TOK_SEMI)
                {
                    p += 1u;
                    continue;
                }
                if (BUSTER_UNLIKELY(k0 == WF_TOK_KW_STATIC_ASSERT))
                {
                    p = wf_next_bit(tile->semi_mask, p, count);
                    if (p < count)
                    {
                        p += 1u;
                    }
                    continue;
                }
                if (BUSTER_UNLIKELY(k0 == WF_TOK_PRAGMA_PACK))
                {
                    if (BUSTER_UNLIKELY(eng->qfn_count != 0u))
                    {
                        wf_flush_queued_fns(eng);
                    }
                    wf_apply_pragma_pack(eng, datas[p++]);
                    continue;
                }
                if (BUSTER_UNLIKELY(k0 == WF_TOK_KW_EXTENSION))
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
                eng->decl_keep_fn = false;
                eng->decl_is_tls = false;
                eng->decl_vec_size = 0u;
                eng->decl_attr_align = 0u;
                eng->decl_alias_target_id = 0u;
                // tile->kind has BUSTER_WF_TILE_PAD (64) zero bytes after count -> lookahead is always in-bounds!
                const uint8_t k1 = kinds[p + 1u];
                if (BUSTER_UNLIKELY(k0 == WF_TOK_KW_TYPEDEF && (k1 == WF_TOK_KW_STRUCT || k1 == WF_TOK_KW_UNION) &&
                                     kinds[p + 2u] == WF_TOK_IDENT && kinds[p + 3u] == WF_TOK_IDENT && kinds[p + 4u] == WF_TOK_SEMI))
                {
                    const uint32_t tid = datas[p + 2u];
                    const uint32_t nid = datas[p + 3u];
                    uint32_t sid = eng->tag_struct_id[tid];
                    if (sid == 0u)
                    {
                        if (wf_ensure_struct_cap(eng))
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
                    if (BUSTER_UNLIKELY(eng->qfn_count != 0u && eng->binds[nid] != 0u))
                    {
                        wf_flush_queued_fns(eng);
                    }
                    wf_set_bind_inline(eng, nid, wf_bind_sym(WF_SYM_TYPEDEF, sty));
                    if (BUSTER_UNLIKELY(eng->ident_ty_extra[nid] != 0u))
                    {
                        eng->ident_ty_extra[nid] = 0u;
                    }
#if BUSTER_WF_ENABLE_TRACE
                    if (BUSTER_UNLIKELY(eng->census != NULL))
                    {
                        eng->census->fs_typedef_decl += 1u;
                    }
#endif
                    p += 5u;
                    continue;
                }

                uint32_t q = p;
                uint32_t df = 0u;
                bool base_const = false;
                for (;;)
                {
                    const uint8_t qk = kinds[q];
                    if (qk == WF_TOK_KW_STATIC)
                    {
                        df |= 1u;
                        q += 1u;
                    }
                    else if (qk == WF_TOK_KW_EXTERN)
                    {
                        df |= 2u;
                        q += 1u;
                    }
                    else if (qk == WF_TOK_KW_INLINE)
                    {
                        df |= 4u;
                        q += 1u;
                    }
                    else if (qk == WF_TOK_KW_CONST)
                    {
                        base_const = true;
                        q += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
                const uint8_t bk = kinds[q];
                uint32_t f_spec = 0u;
                uint8_t f_tdex = 0u;
                bool f_ok = false;
                if ((uint32_t)(bk - WF_TOK_KW_VOID) <= 4u || bk == WF_TOK_KW_DOUBLE || bk == WF_TOK_KW_FLOAT || bk == WF_TOK_KW_BOOL)
                {
                    static const uint32_t wf_lt_prim5[5] = {
                        BUSTER_WF_TY_VOID, 0u, 1u, 2u, 3u,
                    };
                    if (bk <= WF_TOK_KW_LONG)
                    {
                        f_spec = wf_lt_prim5[bk - WF_TOK_KW_VOID];
                    }
                    else if (bk == WF_TOK_KW_DOUBLE)
                    {
                        f_spec = wf_ty_float(true);
                    }
                    else if (bk == WF_TOK_KW_FLOAT)
                    {
                        f_spec = wf_ty_float(false);
                    }
                    else
                    {
                        f_spec = wf_ty_bool();
                    }
                    q += 1u;
                    f_ok = true;
                }
                else if (bk == WF_TOK_IDENT)
                {
                    const uint32_t tdid = datas[q];
                    const WfBind tb = binds[tdid];
                    if (BUSTER_LIKELY(wf_bind_sym_kind(tb) == WF_SYM_TYPEDEF))
                    {
                        f_spec = wf_val_type(tb);
                        f_tdex = eng->ident_ty_extra[tdid];
                        q += 1u;
                        f_ok = true;
                    }
                }
                else if (bk == WF_TOK_KW_UNSIGNED && (uint32_t)(kinds[q + 1u] - WF_TOK_KW_CHAR) <= 3u)
                {
                    f_spec = wf_ty_scalar((uint32_t)(kinds[q + 1u] - WF_TOK_KW_CHAR), true);
                    q += 2u;
                    f_ok = true;
                }
                else if ((bk == WF_TOK_KW_STRUCT || bk == WF_TOK_KW_UNION) && kinds[q + 1u] == WF_TOK_IDENT)
                {
                    const uint32_t sid = eng->tag_struct_id[datas[q + 1u]];
                    if (sid != 0u)
                    {
                        f_spec = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                        q += 2u;
                        f_ok = true;
                    }
                }
                if (f_ok)
                {
                    if (BUSTER_UNLIKELY(kinds[q] == WF_TOK_KW_CONST))
                    {
                        base_const = true;
                        q += 1u;
                    }
                    uint32_t f_ty = f_spec;
                    bool top_c = base_const || ((f_tdex & 8u) != 0u);
                    bool ptr_c = (f_tdex & 1u) != 0u;
                    while (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                           kinds[q] == WF_TOK_KW_RESTRICT || kinds[q] == WF_TOK_KW_VOLATILE)
                    {
                        if (kinds[q] == WF_TOK_STAR)
                        {
                            ptr_c = top_c;
                            top_c = false;
                            f_ty = wf_ty_ptr(f_ty, 0u);
                        }
                        else if (kinds[q] == WF_TOK_KW_CONST)
                        {
                            top_c = true;
                        }
                        q += 1u;
                    }
                    if (BUSTER_LIKELY(kinds[q] == WF_TOK_IDENT))
                    {
                        spec_ty = f_spec;
                        base_ty = f_ty;
                        decl_flags = df;
                        eng->decl_is_inline = ((df & 4u) != 0u);
                        name_id = datas[q];
                        p = q + 1u;
                        const uint8_t base_ex = (uint8_t)((f_tdex & 7u) | ((base_const || (f_tdex & 8u) != 0u) ? 8u : 0u));
                        const uint8_t decl_ex = (uint8_t)((f_tdex & 6u) | (ptr_c ? 1u : 0u) | (top_c ? 8u : 0u));
                        eng->last_ty_extra = base_ex;
                        if (BUSTER_UNLIKELY((decl_ex | eng->ident_ty_extra[name_id]) != 0u))
                        {
                            wf_set_ty_extra(eng, name_id, decl_ex);
                        }
                    }
                    else
                    {
                        f_ok = false;
                    }
                }
                if (!f_ok)
                {
                    WfSlowDecl sd = { .p = p };
                    if (!wf_lower_tile_slow_decl_cold(eng, count, &sd))
                    {
                        p = sd.p;
                        continue;
                    }
                    p = sd.p;
                    base_ty = sd.base_ty;
                    spec_ty = sd.spec_ty;
                    decl_flags = sd.decl_flags;
                    name_id = sd.name_id;
                    ret_fnptr = sd.ret_fnptr;
                }

                if (BUSTER_LIKELY(kinds[p] == WF_TOK_LPAREN))
                {
                    const WfBind fn_prev_b = eng->binds[name_id];
                    const bool fn_prev_is_fn = (wf_bind_sym_kind(fn_prev_b) == WF_SYM_FUNC);
                    if (BUSTER_UNLIKELY(fn_prev_is_fn && wf_bind_fn_is_static(fn_prev_b)))
                    {
                        decl_flags |= 1u;
                        if (wf_bind_fn_is_static_inline(fn_prev_b))
                        {
                            decl_flags |= 4u;
                        }
                    }
                    const uint64_t fn_linkage_bits =
                        ((decl_flags & 1u) != 0u)
                            ? (BUSTER_WF_FUNC_STATIC_BIT | (((decl_flags & 4u) != 0u) ? BUSTER_WF_FUNC_INLINE_BIT : 0u))
                            : 0u;
                    uint32_t rp = count;
                    uint8_t pk_after = 0u;
                    // M2.5b: Keep file-scope prototypes and static inline defs as compact token slices!
                    if (BUSTER_LIKELY(!ret_fnptr && eng->undo_count == 0u && tile != eng->lazy_tile))
                    {
                        rp = wf_find_rparen_p0(tile, p + 1u, count, tile->paren_depth[p]);
                        if (BUSTER_LIKELY(rp < count && kinds[rp] == WF_TOK_RPAREN))
                        {
                            uint32_t peek = rp + 1u;
                            bool has_trailing_meta = false;
                            bool has_trailing_asm = false;
                            while (peek < count && (kinds[peek] == WF_TOK_KW_ATTRIBUTE || kinds[peek] == WF_TOK_KW_ASM || kinds[peek] == WF_TOK_KW_EXTENSION))
                            {
                                has_trailing_meta = true;
                                if (kinds[peek] == WF_TOK_KW_ASM)
                                {
                                    has_trailing_asm = true;
                                }
                                peek += 1u;
                                if (peek < count && kinds[peek] == WF_TOK_LPAREN)
                                {
                                    peek = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, peek + 1u, count, tile->paren_depth[peek]);
                                    if (peek < count && kinds[peek] == WF_TOK_RPAREN)
                                    {
                                        peek += 1u;
                                    }
                                }
                            }
                            pk_after = peek < count ? kinds[peek] : 0u;
                            const bool is_proto_semi = (pk_after == WF_TOK_SEMI);
                            const bool is_lazy_inline =
                                (pk_after == WF_TOK_LBRACE && !eng->emitting_deferred && !has_trailing_asm &&
                                 (decl_flags & 4u) != 0u && ((decl_flags & 1u) != 0u || (decl_flags & 8u) != 0u || eng->decl_is_gnu_inline) &&
                                 !eng->decl_is_weak && eng->decl_alias_target_id == 0u);
                            if (is_proto_semi || is_lazy_inline)
                            {
                                const uint32_t ps = p + 1u;
                                const uint32_t plen = rp - ps;
                                bool has_brace_or_str = false;
                                __m512i vk_first = _mm512_setzero_si512();
                                if (plen > 0u)
                                {
                                    const __m512i v_lb = _mm512_set1_epi8((char)WF_TOK_LBRACE);
                                    const __m512i v_str = _mm512_set1_epi8((char)WF_TOK_STR);
                                    if (BUSTER_LIKELY(plen <= 64u))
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
                                if (BUSTER_LIKELY(!has_brace_or_str))
                                {
                                    if (!is_proto_semi)
                                    {
                                        const uint32_t np = wf_try_defer_inline_lazy_cold(eng, name_id, base_ty, ps, plen, rp + 1u, peek, has_trailing_meta, fn_linkage_bits);
                                        if (np != 0u)
                                        {
                                            p = np;
                                            continue;
                                        }
                                    }
                                    else
                                    {
                                        if (BUSTER_UNLIKELY(has_trailing_meta))
                                        {
                                            if (BUSTER_UNLIKELY(eng->qfn_count != 0u))
                                            {
                                                wf_flush_queued_fns(eng);
                                            }
                                            (void)wf_apply_trailing_meta_cold(eng, rp + 1u, peek, name_id);
                                        }
                                        const WfBind prev_b = eng->binds[name_id];
                                        const bool prev_is_fn = (wf_bind_sym_kind(prev_b) == WF_SYM_FUNC);
                                        const uint64_t keep_hi = (prev_is_fn ? (prev_b & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u) | fn_linkage_bits;
                                        if (BUSTER_UNLIKELY(eng->qfn_count != 0u && eng->decl_alias_target_id != 0u))
                                        {
                                            wf_flush_queued_fns(eng);
                                        }
                                        const uint16_t prev_pidx = eng->fn_proto_idx[name_id];
                                        const bool already_final =
                                            (prev_is_fn && prev_pidx == 0u &&
                                             (eng->ident_sym_idx[name_id] != 0u || wf_bind_fn_sig(prev_b) != 0u || wf_bind_fn_p64_mask(prev_b) != 0u));
                                        bool deferred_ok = already_final;
                                        if (already_final)
                                        {
                                            if (BUSTER_UNLIKELY((prev_b & BUSTER_WF_FUNC_LINKAGE_MASK) != keep_hi))
                                            {
                                                wf_set_bind_inline(eng, name_id, prev_b | keep_hi);
                                            }
                                        }
                                        else
                                        {
                                            const bool ret_special = wf_ty_is_float(base_ty) || wf_ty_is_bool(base_ty) ||
                                                                     wf_ty_is_i128(base_ty) || wf_ty_is_ldouble(base_ty) ||
                                                                     ((base_ty & BUSTER_WF_TY_STRUCT) != 0u && (base_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
                                            if (plen == 1u && kinds[ps] == WF_TOK_KW_VOID && !ret_special)
                                            {
                                                if (BUSTER_UNLIKELY(prev_pidx != 0u))
                                                {
                                                    eng->fn_proto_idx[name_id] = 0u;
                                                }
                                                if (!prev_is_fn || ((prev_b >> 32) & 1u) != 0u || (prev_b & BUSTER_WF_FUNC_LINKAGE_MASK) != keep_hi)
                                                {
                                                    wf_set_bind_inline(eng, name_id, wf_bind_sym(WF_SYM_FUNC, base_ty) | keep_hi);
                                                }
                                                deferred_ok = true;
                                            }
                                            else
                                            {
                                                if (BUSTER_UNLIKELY(eng->lazy_proto_count + 1u >= eng->lazy_proto_cap))
                                                {
                                                    (void)wf_grow_lazy_protos_cold(eng);
                                                }
                                                if (BUSTER_UNLIKELY(eng->lazy_tok_used + plen > eng->lazy_tok_cap))
                                                {
                                                    (void)wf_grow_lazy_toks_cold(eng, eng->lazy_tok_used + plen);
                                                }
                                                if (eng->lazy_proto_count + 1u < eng->lazy_proto_cap &&
                                                    eng->lazy_tok_used + plen <= eng->lazy_tok_cap)
                                                {
                                                    const uint32_t off = eng->lazy_tok_used;
                                                    eng->lazy_tok_used = off + plen;
                                                    if (plen > 0u)
                                                    {
                                                        if (BUSTER_LIKELY(plen <= 16u && off + 16u <= eng->lazy_tok_cap))
                                                        {
                                                            _mm_storeu_si128((__m128i*)(eng->lazy_tok_k + off), _mm512_castsi512_si128(vk_first));
                                                            _mm512_storeu_si512((void*)(eng->lazy_tok_d + off), _mm512_loadu_si512((const void*)(datas + ps)));
                                                        }
                                                        else if (BUSTER_LIKELY(plen <= 64u && off + 64u <= eng->lazy_tok_cap))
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
                                                    wf_set_bind_inline(eng, name_id, wf_bind_func(base_ty, 0u, true, 0u) | keep_hi);
                                                    deferred_ok = true;
                                                }
                                            }
                                        }
                                        if (BUSTER_LIKELY(deferred_ok))
                                        {
#if BUSTER_WF_ENABLE_TRACE
                                            if (BUSTER_UNLIKELY(eng->census != NULL))
                                            {
                                                eng->census->fs_fn_decl += 1u;
                                            }
#endif
                                            if (BUSTER_UNLIKELY(eng->decl_alias_target_id != 0u))
                                            {
                                                wf_register_sym_alias_cold(eng, name_id, decl_flags);
                                            }
                                            if (BUSTER_UNLIKELY(eng->decl_keep_fn))
                                            {
                                                wf_keep_fn_note(eng, name_id);
                                            }
                                            if (BUSTER_UNLIKELY(eng->ident_asm_off[name_id] != 0u && eng->ident_sym_idx[name_id] != 0u))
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
                    }

                    uint32_t nparams = 0u;
                    uint32_t p64_mask = 0u;
                    bool is_variadic = false;
                    bool has_special_param = false;
                    bool record_sig = false;
                    uint32_t po = eng->qfn_pused;
                    uint32_t* dst_pids = eng->param_ids_ext;
                    uint32_t* dst_ptys = eng->param_types_ext;
                    if (BUSTER_LIKELY(pk_after == WF_TOK_LBRACE && !ret_fnptr))
                    {
                        if (BUSTER_UNLIKELY(eng->qfn_count >= BUSTER_WF_MAX_QFN || po + BUSTER_WF_MAX_PARAMS > BUSTER_WF_MAX_QFN_PARAMS))
                        {
                            wf_flush_queued_fns(eng);
                            po = 0u;
                        }
                        dst_pids = eng->qfn_pids + po;
                        dst_ptys = eng->qfn_ptys + po;
                    }
                    const uint32_t plen_def = rp < count ? (rp - (p + 1u)) : 2u;
                    if (BUSTER_UNLIKELY(pk_after == WF_TOK_LBRACE && !ret_fnptr &&
                                         (plen_def == 0u || (plen_def == 1u && kinds[p + 1u] == WF_TOK_KW_VOID))))
                    {
                        has_special_param = wf_ty_is_float(base_ty) || wf_ty_is_bool(base_ty) || wf_ty_is_i128(base_ty) || wf_ty_is_ldouble(base_ty) ||
                                            ((base_ty & BUSTER_WF_TY_STRUCT) != 0u && (base_ty & BUSTER_WF_TY_PTR_MASK) == 0u);
                        record_sig = has_special_param;
                        p = rp + 1u;
                    }
                    else
                    {
                        WfFnParamRes pr = {
                            .dst_pids = dst_pids,
                            .dst_ptys = dst_ptys,
                        };
                        p = wf_parse_fn_params_cold(eng, p + 1u, count, base_ty, &pr);
                        nparams = pr.nparams;
                        p64_mask = pr.p64_mask;
                        is_variadic = pr.is_variadic;
                        has_special_param = pr.has_special;
                        record_sig = pr.record_sig;
                    }
                    if (BUSTER_UNLIKELY(ret_fnptr))
                    {
                        if (p < count && kinds[p] == WF_TOK_RPAREN)
                        {
                            p += 1u;
                        }
                        while (p < count && kinds[p] == WF_TOK_LPAREN)
                        {
                            const uint8_t pd2 = tile->paren_depth[p];
                            p = wf_find_rparen_depth(tile->rparen_mask, tile->paren_depth, p + 1u, count, pd2);
                            if (p < count && kinds[p] == WF_TOK_RPAREN)
                            {
                                p += 1u;
                            }
                        }
                    }

                    if (BUSTER_UNLIKELY(kinds[p] != WF_TOK_LBRACE && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_COMMA))
                    {
                        if (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ASM || kinds[p] == WF_TOK_KW_EXTENSION)
                        {
                            p = wf_apply_trailing_meta_cold(eng, p, count, name_id);
                        }
                        if (kinds[p] != WF_TOK_LBRACE && kinds[p] != WF_TOK_SEMI && kinds[p] != WF_TOK_COMMA &&
                            wf_can_start_type(eng, kinds[p], datas[p]))
                        {
                            bool kr_sp = has_special_param;
                            bool kr_rs = record_sig;
                            p = wf_parse_kr_params_cold(eng, p, count, nparams, dst_pids, dst_ptys, &kr_sp, &kr_rs);
                            has_special_param = kr_sp;
                            record_sig = kr_rs;
                        }
                    }

                    const WfBind prev_fb = eng->binds[name_id];
                    const bool prev_fb_is_fn = (wf_bind_sym_kind(prev_fb) == WF_SYM_FUNC);
                    const uint64_t keep_hi = (prev_fb_is_fn ? (prev_fb & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u) | fn_linkage_bits;
                    const uint16_t prev_pidx = eng->fn_proto_idx[name_id];
                    if (BUSTER_UNLIKELY(eng->qfn_count != 0u &&
                                         (eng->decl_alias_target_id != 0u || prev_fb_is_fn)))
                    {
                        if (eng->decl_alias_target_id != 0u ||
                            (prev_pidx != 0u && eng->lazy_protos[prev_pidx].tok_len == 0u))
                        {
                            wf_flush_queued_fns(eng);
                        }
                        else if (prev_pidx == 0u)
                        {
                            const uint32_t prev_sig = wf_bind_fn_sig(prev_fb);
                            const bool prev_var = (prev_sig != 0u && prev_sig <= eng->fn_sig_count &&
                                                   eng->fn_sigs[prev_sig].is_variadic != 0u);
                            if (prev_var != is_variadic || wf_val_type(prev_fb) != base_ty)
                            {
                                wf_flush_queued_fns(eng);
                            }
                        }
                    }
                    if (BUSTER_UNLIKELY(prev_pidx != 0u))
                    {
                        eng->fn_proto_idx[name_id] = 0u;
                    }
                    if (BUSTER_UNLIKELY(has_special_param || record_sig ||
                                         (prev_fb_is_fn && wf_bind_fn_sig(prev_fb) != 0u)))
                    {
                        wf_bind_func_sig_cold(eng, name_id, base_ty, dst_ptys, nparams, is_variadic, keep_hi);
                    }
                    else
                    {
                        wf_set_bind_inline(eng, name_id, wf_bind_func(base_ty, 0u, false, p64_mask) | keep_hi);
                    }

                    if (BUSTER_LIKELY(kinds[p] == WF_TOK_LBRACE))
                    {
#if BUSTER_WF_ENABLE_TRACE
                        if (BUSTER_UNLIKELY(eng->census != NULL))
                        {
                            eng->census->fs_fn_def += 1u;
                        }
#endif
                        const uint32_t body_start = p;
                        const uint32_t body_end = wf_next_bit_long(tile->rbrace_b0_mask, p + 1u, count);
                        p = body_end < count ? body_end + 1u : count;
                        const uint32_t fn_flags = (nparams << 2) | (has_special_param ? 2u : 0u) | (decl_flags & 1u);
                        const bool defer_inline = !eng->emitting_deferred && (decl_flags & 4u) != 0u &&
                                                  ((decl_flags & 1u) != 0u || (decl_flags & 8u) != 0u || eng->decl_is_gnu_inline);
                        if (BUSTER_UNLIKELY(defer_inline && wf_defer_static_inline_cold(eng, name_id, base_ty, fn_flags | 1u, dst_pids, dst_ptys, nparams, is_variadic, body_start, body_end)))
                        {
                            continue;
                        }
                        if (BUSTER_UNLIKELY(eng->qfn_count >= BUSTER_WF_MAX_QFN || eng->qfn_pused + nparams > BUSTER_WF_MAX_QFN_PARAMS))
                        {
                            wf_flush_queued_fns(eng);
                        }
                        uint32_t job_po = po;
                        if (BUSTER_UNLIKELY(dst_pids != eng->qfn_pids + eng->qfn_pused))
                        {
                            job_po = eng->qfn_pused;
                            if (nparams > 0u)
                            {
                                memmove(eng->qfn_pids + job_po, dst_pids, (size_t)nparams * sizeof(uint32_t));
                                memmove(eng->qfn_ptys + job_po, dst_ptys, (size_t)nparams * sizeof(uint32_t));
                            }
                        }
                        eng->qfn_pused = job_po + nparams;
                        const uint32_t qi = eng->qfn_count++;
                        eng->qfn[qi] = (WfFnJob){
                            .name_id = name_id,
                            .ret_ty = base_ty,
                            .fn_flags = fn_flags,
                            .body_start = body_start,
                            .body_end = body_end,
                            .p_off = job_po,
                            .nparams = (uint16_t)nparams,
                            .is_variadic = is_variadic ? 1u : 0u,
                            .is_weak = eng->decl_is_weak ? 1u : 0u,
                            .keep = eng->decl_keep_fn,
                        };
                    }
                    else
                    {
#if BUSTER_WF_ENABLE_TRACE
                        if (BUSTER_UNLIKELY(eng->census != NULL))
                        {
                            eng->census->fs_fn_decl += 1u;
                        }
#endif
                        if (BUSTER_UNLIKELY(eng->decl_alias_target_id != 0u))
                        {
                            wf_register_sym_alias_cold(eng, name_id, decl_flags);
                        }
                        if (BUSTER_UNLIKELY(eng->decl_keep_fn))
                        {
                            wf_keep_fn_note(eng, name_id);
                        }
                        if (BUSTER_UNLIKELY(eng->ident_asm_off[name_id] != 0u && eng->ident_sym_idx[name_id] != 0u))
                        {
                            eng->syms[eng->ident_sym_idx[name_id]].name_off = eng->ident_asm_off[name_id];
                        }
                        if (kinds[p] == WF_TOK_SEMI)
                        {
                            p += 1u;
                        }
                        else if (kinds[p] == WF_TOK_COMMA)
                        {
                            p = wf_next_bit(tile->semi_mask, p, count);
                            if (p < count)
                            {
                                p += 1u;
                            }
                        }
                    }
                    continue;
                }

#if BUSTER_WF_ENABLE_TRACE
                if (BUSTER_UNLIKELY(eng->census != NULL))
                {
                    if ((decl_flags & 2u) != 0u)
                    {
                        eng->census->fs_var_decl += 1u;
                    }
                    else
                    {
                        eng->census->fs_var_def += 1u;
                    }
                }
#endif
                if (eng->qfn_count != 0u)
                {
                    wf_flush_queued_fns(eng);
                }
                if (BUSTER_UNLIKELY(base_ty != spec_ty))
                {
                    p = wf_lower_global_decl_slow(eng, p, count, name_id, base_ty, spec_ty, decl_flags);
                }
                else
                {
                    p = wf_lower_global_decl(eng, p, count, name_id, base_ty, decl_flags);
                }
            }

            if (eng->qfn_count != 0u)
            {
                wf_flush_queued_fns(eng);
            }
            if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
            {
                wf_flush_and_patch_tile(eng);
            }
            eng->decl_keep_fn = false;

            wf_perf_pop(eng, prev_stg);
            result = p;
        }
    }
    return result;
}

static inline bool wf_inl_has_def(const WfEngine* eng, uint32_t name_id)
{
    const WfDeferredInline* const defs = (const WfDeferredInline*)eng->inl_defs;
    bool found = false;
    for (uint32_t di = 0u; !found && di < eng->inl_def_count; di += 1u)
    {
        found = defs[di].name_id == name_id;
    }
    return found;
}

// Gives a kept-back function its symbol, as a use would: wf_emit_referenced_inlines_cold then emits it.
BUSTER_WF_PRESERVE_COLD
static void wf_name_deferred_fn_cold(WfEngine* eng, uint32_t tid)
{
    if (tid != 0u && eng->ident_sym_idx[tid] == 0u)
    {
        if (BUSTER_UNLIKELY(eng->sym_count >= eng->sym_cap))
        {
            (void)wf_grow_syms_cold(eng);
        }
        if (eng->sym_count < eng->sym_cap)
        {
            const uint32_t sym_idx = eng->sym_count++;
            eng->syms[sym_idx] = (WfObjSym){
                .name_off = eng->ident_asm_off[tid] != 0u ? eng->ident_asm_off[tid] : (BUSTER_WF_IDENT_SRC_BIT | tid),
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
    }
}

BUSTER_WF_PRESERVE_COLD
static void wf_emit_referenced_inlines_cold(WfEngine* eng)
{
    WfDeferredInline* const defs = (WfDeferredInline*)eng->inl_defs;
    if (!(defs == NULL || eng->inl_def_count == 0u))
    {
        // The targets of aliases and the functions a separate declaration marks `used` are emitted though nothing
        // else names them. Most alias targets are defined by now and have their symbol.
        for (uint32_t ai = 0u; ai < eng->sym_alias_count; ai += 1u)
        {
            const uint32_t tid = eng->sym_aliases[ai].target_id;
            if (tid != 0u && eng->ident_sym_idx[tid] == 0u && wf_inl_has_def(eng, tid))
            {
                wf_name_deferred_fn_cold(eng, tid);
            }
        }
        if (BUSTER_UNLIKELY(eng->keep_fn_count != 0u))
        {
            const bool keep_all = eng->keep_fn_count > 32u;
            const uint32_t nkeep = keep_all ? eng->inl_def_count : eng->keep_fn_count;
            for (uint32_t ki = 0u; ki < nkeep; ki += 1u)
            {
                const uint32_t tid = keep_all ? defs[ki].name_id : eng->keep_fn_ids[ki];
                if (eng->ident_sym_idx[tid] == 0u && (keep_all || wf_inl_has_def(eng, tid)))
                {
                    wf_name_deferred_fn_cold(eng, tid);
                }
            }
        }

        WfTile* const tile = eng->tile;
        uint8_t* const own_kind = tile->kind;
        uint32_t* const own_data = tile->data;
        eng->emitting_deferred = true;
        // A unity unit's callers follow their callees, so its definitions are walked from the last one down: the
        // upward walk takes a pass a call level (ten on raddbg_main.c, six this way).
        const bool far_store = eng->lazy_static_fns;
        const uint32_t ndefs = eng->inl_def_count;
        bool progress = true;
        while (progress && !eng->failed)
        {
            progress = false;
            uint32_t ahead = 0u;
            for (uint32_t it = 0u; it < ndefs && !eng->failed; it += 1u)
            {
                const uint32_t di = far_store ? ndefs - 1u - it : it;
                WfDeferredInline* const d = &defs[di];
                if (d->emitted)
                {
                    continue;
                }
                const uint32_t sid = eng->ident_sym_idx[d->name_id];
                if (sid == 0u || eng->syms[sid].shndx != 0u)
                {
                    continue;
                }
                if (di < eng->pre_hwm_inl)
                {
                    eng->pre_mut_mask |= BUSTER_WF_PMUT_INL_DEFS;
                }
                d->emitted = true;
                progress = true;
                if (far_store)
                {
                    // Its bodies come back from memory: ask for the next named one's first lines now.
                    if (ahead <= it)
                    {
                        ahead = it + 1u;
                    }
                    while (ahead < ndefs)
                    {
                        const WfDeferredInline* const c = &defs[ndefs - 1u - ahead];
                        const uint32_t csid = eng->ident_sym_idx[c->name_id];
                        if (!c->emitted && csid != 0u && eng->syms[csid].shndx == 0u)
                        {
                            break;
                        }
                        ahead += 1u;
                    }
                    if (ahead < ndefs)
                    {
                        wf_inl_prefetch_body(eng, &defs[ndefs - 1u - ahead]);
                    }
                }
                // The tile's own buffers hold `( parameters )` when the list waits to be parsed, then the body. A
                // unity unit's body stays in the store instead: its list is parsed first, then the tile points at it.
                const uint32_t plen = d->params_lazy ? d->nparams : 0u;
                uint32_t bpos = d->params_lazy ? 2u + plen : 0u;
                if ((far_store ? (d->tok_count > bpos ? d->tok_count : bpos) : bpos + d->tok_count) > BUSTER_WF_TILE_MAX - 64u)
                {
                    wf_fail_cold(eng, "deferred inline function exceeds tile capacity");
                    break;
                }
                uint32_t fn_flags = d->fn_flags;
                tile->kind = own_kind;
                tile->data = own_data;
                if (d->params_lazy)
                {
                    own_kind[0] = WF_TOK_LPAREN;
                    own_data[0] = 0u;
                    memcpy(own_kind + 1u, eng->lazy_tok_k + d->param_off, plen);
                    memcpy(own_data + 1u, eng->lazy_tok_d + d->param_off, (size_t)plen * sizeof(uint32_t));
                    own_kind[1u + plen] = WF_TOK_RPAREN;
                    own_data[1u + plen] = 0u;
                }
                if (!far_store)
                {
                    memcpy(own_kind + bpos, eng->inl_kind + d->tok_off, d->tok_count);
                    memcpy(own_data + bpos, eng->inl_data + d->data_off, (size_t)d->tok_count * sizeof(uint32_t));
                }
                if (!far_store || d->params_lazy)
                {
                    const uint32_t own_count = far_store ? bpos : bpos + d->tok_count;
                    memset(own_kind + own_count, 0, BUSTER_WF_TILE_PAD);
                    tile->count = own_count;
                    eng->carry_brace = 0u;
                    eng->carry_paren = 0u;
                    wf_structure_tile(eng);
                }
                if (d->params_lazy)
                {
                    WfFnParamRes pr = {
                        .dst_pids = eng->param_ids_ext,
                        .dst_ptys = eng->param_types_ext,
                    };
                    (void)wf_parse_fn_params_cold(eng, 1u, bpos, d->ret_ty, &pr);
                    if (eng->fn_proto_idx[d->name_id] != 0u)
                    {
                        const WfBind pb = eng->binds[d->name_id];
                        const bool pb_is_fn = (wf_bind_sym_kind(pb) == WF_SYM_FUNC);
                        const uint64_t pb_linkage = pb_is_fn ? (pb & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u;
                        eng->fn_proto_idx[d->name_id] = 0u;
                        if (pr.has_special || pr.record_sig || (pb_is_fn && wf_bind_fn_sig(pb) != 0u))
                        {
                            wf_bind_func_sig_cold(eng, d->name_id, d->ret_ty, eng->param_types_ext, pr.nparams, pr.is_variadic, pb_linkage);
                        }
                        else
                        {
                            wf_set_bind(eng, d->name_id, wf_bind_func(d->ret_ty, 0u, false, pr.p64_mask) | pb_linkage);
                        }
                    }
                    fn_flags = (pr.nparams << 2) | (pr.has_special ? 2u : 0u) | 1u;
                    eng->cur_param_ids = eng->param_ids_ext;
                    eng->cur_param_types = eng->param_types_ext;
                    eng->fn_is_variadic = pr.is_variadic;
                }
                else
                {
                    eng->cur_param_ids = eng->inl_param_ids + d->param_off;
                    eng->cur_param_types = eng->inl_param_types + d->param_off;
                    eng->fn_is_variadic = d->is_variadic;
                }
                if (far_store)
                {
                    // wf_inl_store_body left `kind` 64B-aligned with a 4B zero sentinel (and BUSTER_WF_TILE_PAD
                    // pool-end headroom) and `data` 16-dword-aligned with a 4-slot zero guard: lower in place.
                    tile->kind = eng->inl_kind + d->tok_off;
                    tile->data = eng->inl_data + d->data_off;
                    tile->count = d->tok_count;
                    bpos = 0u;
                    eng->carry_brace = 0u;
                    eng->carry_paren = 0u;
                    wf_structure_tile(eng);
                }
                eng->decl_is_weak = false;
                const uint8_t unit_pack = eng->pragma_pack;
                eng->pragma_pack = d->pack;
                wf_lower_function(eng, d->name_id, d->ret_ty, fn_flags, bpos, bpos + d->tok_count - 1u);
                eng->pragma_pack = unit_pack;
                eng->fn_is_variadic = false;
            }
        }
        // wf_lower_function flushes when its tables fill: what the last functions left goes out here.
        if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
        {
            wf_flush_and_patch_tile(eng);
        }
        tile->kind = own_kind;
        tile->data = own_data;
        eng->emitting_deferred = false;
    }
}
