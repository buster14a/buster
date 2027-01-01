// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path provisional compact SSA IR (#5520, #5523 Opt-2.1, #5524 Opt-3):
//   - PROVISIONAL in-memory 16 B + 16 B AoS row layout (until #5523 B2 settles AoS vs SoA).
//   - Positional / inline 2-predecessor phis (PHI2) and compact CFG edge ordinals (#4409).
//   - Persistent generation-stamped mmap arena workspace (O(1) reset, no per-fn memset/THP churn).
//   - Neutral canonical binary dump/load (with a version and a hardware CRC32C) and lossless canonical textual IR.
//   - Sound 2-tier SSA builder (#4337 dominance-frontier fix across arbitrary/irreducible CFGs).
//   - Sound iterative Tarjan SCC acyclic detector + independent leaf detector (zero recursion).
//   - Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-cc).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <buster/compiler/opt/x86_64/isa.h>

#define BUSTER_WF_IR_VAL_NONE UINT32_MAX
#define BUSTER_WF_IR_BB_NONE UINT32_MAX
#define BUSTER_WF_IR_SYM_NONE UINT32_MAX
#define BUSTER_WF_IR_SSA_READ_TAG UINT32_C(0x40000000)

#define BUSTER_WF_IR_BIN_MAGIC0 UINT32_C(0x52494657) // "WFIR"
#define BUSTER_WF_IR_BIN_MAGIC1 UINT32_C(0x314E4942) // "BIN1"
// Version 2 has homes (#5601), version 3 each function's features (#6125), version 4 system calls under call.helper's number and
// x86.nul (#6094). Version 5 gives SYM_NONE in a global relocation the meaning of a function and block in its addend (#6065).
// An older reader would silently leave that pointer null. wf_opt_load_bin reads only its own version.
// Version 6 records FENV_ACCESS on the function. Earlier readers would allow an unmarked widening there.
#define BUSTER_WF_IR_BIN_VERSION 6u

// ---------------------------------------------------------------------------
// 1. IR Value Types, Opcodes, Predicates & Effect Flags
// ---------------------------------------------------------------------------

enum WfOptIrType
{
    WF_IR_TY_VOID = 0,
    WF_IR_TY_I1 = 1,
    WF_IR_TY_I8 = 2,
    WF_IR_TY_I16 = 3,
    WF_IR_TY_I32 = 4,
    WF_IR_TY_I64 = 5,
    WF_IR_TY_I128 = 6,
    WF_IR_TY_PTR = 7,
    WF_IR_TY_F32 = 8,
    WF_IR_TY_F64 = 9,
    WF_IR_TY_F80 = 10,
    WF_IR_TY_V128 = 11,
    WF_IR_TY_V256 = 12,
    WF_IR_TY_V512 = 13,
    WF_IR_TY_K8 = 14,
    WF_IR_TY_K16 = 15,
    WF_IR_TY_K32 = 16,
    WF_IR_TY_K64 = 17,
    WF_IR_TY_AGG = 18,
    WF_IR_TY_COUNT = 19,
};

// Whether an fconst of type TY has its 16 bytes in the function's constant pool, at the index in its low aux word.
static inline bool wf_ir_fconst_is_pooled(uint8_t ty)
{
    return ty == WF_IR_TY_F80 || ty == WF_IR_TY_V128 || ty == WF_IR_TY_V256 || ty == WF_IR_TY_V512;
}

// How many entries of its function's pool, from the low aux word on, a pooled constant of type TY with the aux IMM has. A v256's or
// v512's are repeated until it is full: 1, 2 or 4 of them, in the high word.
static inline uint32_t wf_ir_fconst_pieces(uint8_t ty, uint64_t imm)
{
    return ty == WF_IR_TY_V256 || ty == WF_IR_TY_V512 ? (uint32_t)(imm >> 32) : 1u;
}

// One definition per opcode (#5679): name, text spelling, fixed SSA operand count (op0..op2; 0 for
// special ops), result-type rule, packed operand-type rules (op0/op1/op2 bytes), and trait bits.
// Every table below is expanded from BUSTER_WF_IR_OP_LIST so the enum, name/remap/special/operand
// tables, the SoA 128-entry classification bytes, the verifier and the text codec share one source.
enum WfOptIrResultRule
{
    WF_IR_RT_NONE = 0,
    WF_IR_RT_VOID = 1,
    WF_IR_RT_NONVOID = 2,
    WF_IR_RT_INT = 3,
    WF_IR_RT_MASK = 4,
    WF_IR_RT_ICONST = 5,
    WF_IR_RT_FP = 6,
    WF_IR_RT_PTR = 7,
    WF_IR_RT_I1 = 8,
    WF_IR_RT_I64 = 9,
    WF_IR_RT_I128 = 10,
    WF_IR_RT_AGG = 11,
    WF_IR_RT_VEC = 12,
    WF_IR_RT_LOAD = 13,
    WF_IR_RT_ATOMIC = 14,
    WF_IR_RT_BITS = 15,
    WF_IR_RT_FCONST = 16,
};

enum WfOptIrOperandRule
{
    WF_IR_OT_NONE = 0,
    WF_IR_OT_SAME_RESULT = 1,
    WF_IR_OT_SAME_OP0 = 2,
    WF_IR_OT_INT = 3,
    WF_IR_OT_FP = 4,
    WF_IR_OT_PTR = 5,
    WF_IR_OT_I1 = 6,
    WF_IR_OT_I64 = 7,
    WF_IR_OT_I128 = 8,
    WF_IR_OT_AGG = 9,
    WF_IR_OT_MASK = 10,
    WF_IR_OT_INT_OR_PTR = 11,
    WF_IR_OT_MASK_OR_I64 = 12,
    WF_IR_OT_STORED_VALUE = 13,
    WF_IR_OT_ATOMIC_VALUE = 14,
    WF_IR_OT_NONZERO_BYTES = 15,
    WF_IR_OT_INT_WIDER_RESULT = 16,
    WF_IR_OT_INT_NARROWER_RESULT = 17,
    WF_IR_OT_FP_WIDER_RESULT = 18,
    WF_IR_OT_FP_NARROWER_RESULT = 19,
    WF_IR_OT_SAME_BITS_RESULT = 20,
    WF_IR_OT_VEC = 21,
};

#define BUSTER_WF_IR_OT_PACK(a, b, c) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16))
#define BUSTER_WF_IR_OT0 UINT32_C(0)
#define BUSTER_WF_IR_OT1(a) BUSTER_WF_IR_OT_PACK((a), WF_IR_OT_NONE, WF_IR_OT_NONE)
#define BUSTER_WF_IR_OT2(a, b) BUSTER_WF_IR_OT_PACK((a), (b), WF_IR_OT_NONE)
#define BUSTER_WF_IR_OT3(a, b, c) BUSTER_WF_IR_OT_PACK((a), (b), (c))

enum WfOptIrOpTrait
{
    WF_IR_TR_NONE = 0,
    WF_IR_TR_TERMINATOR = 1u << 0,
    WF_IR_TR_PHI = 1u << 1,
    WF_IR_TR_SPECIAL = 1u << 2,
    WF_IR_TR_REMAP_OP0 = 1u << 3,
    WF_IR_TR_REMAP_OP12 = 1u << 4,
    WF_IR_TR_NONLEAF_CALL = 1u << 5,
    WF_IR_TR_BLOCKADDR = 1u << 6,
    WF_IR_TR_INDIRECT_BR = 1u << 7,
    WF_IR_TR_INT_WRAP = 1u << 8,
    WF_IR_TR_EXACT = 1u << 9,
    WF_IR_TR_VOLATILE = 1u << 10,
    WF_IR_TR_FP_FLAGS = 1u << 11,
    WF_IR_TR_ATOMIC = 1u << 12,
    WF_IR_TR_ATOMIC_WEAK = 1u << 13,
    WF_IR_TR_DIVREM = 1u << 14,
    WF_IR_TR_PURE = 1u << 15,
    WF_IR_TR_COMMUTATIVE = 1u << 16,
    WF_IR_TR_MAY_TRAP = 1u << 17,
    WF_IR_TR_READS_MEMORY = 1u << 18,
    WF_IR_TR_WRITES_MEMORY = 1u << 19,
    WF_IR_TR_BARRIER = 1u << 20,
    WF_IR_TR_B2_ROOT = 1u << 21,
    WF_IR_TR_B2_VROOT = 1u << 22,
    WF_IR_TR_B2_ALLOCA = 1u << 23,
    WF_IR_TR_B2_USE0_EXTRA = 1u << 24,
    WF_IR_TR_B2_SPECIAL_USES = 1u << 25,
    WF_IR_TR_REMAT_ALWAYS = 1u << 26,
    WF_IR_TR_REMAT_ALLOCA = 1u << 27,
    WF_IR_TR_PLAIN_TEXT = 1u << 28,
    WF_IR_TR_I128_HELPER = 1u << 29,
};

#define BUSTER_WF_IR_OP_LIST \
    BUSTER_WF_IR_OP(INVALID, "invalid", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_NONE) \
    BUSTER_WF_IR_OP(NOP, "nop", 0u, WF_IR_RT_VOID, BUSTER_WF_IR_OT0, WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(PARAM, "param", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_SPECIAL) \
    BUSTER_WF_IR_OP(ICONST, "iconst", 0u, WF_IR_RT_ICONST, BUSTER_WF_IR_OT0, WF_IR_TR_PURE | WF_IR_TR_REMAT_ALWAYS) \
    BUSTER_WF_IR_OP(FCONST, "fconst", 0u, WF_IR_RT_FCONST, BUSTER_WF_IR_OT0, WF_IR_TR_PURE | WF_IR_TR_REMAT_ALWAYS) \
    BUSTER_WF_IR_OP(SYMADDR, "symaddr", 0u, WF_IR_RT_PTR, BUSTER_WF_IR_OT0, WF_IR_TR_PURE | WF_IR_TR_REMAT_ALWAYS) \
    BUSTER_WF_IR_OP(BLOCKADDR, "blockaddr", 0u, WF_IR_RT_PTR, BUSTER_WF_IR_OT0, WF_IR_TR_SPECIAL | WF_IR_TR_BLOCKADDR | WF_IR_TR_PURE | WF_IR_TR_REMAT_ALWAYS) \
    BUSTER_WF_IR_OP(ALLOCA, "alloca", 0u, WF_IR_RT_PTR, BUSTER_WF_IR_OT0, WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_B2_ALLOCA | WF_IR_TR_B2_USE0_EXTRA | WF_IR_TR_REMAT_ALLOCA) \
    BUSTER_WF_IR_OP(UNDEF, "undef", 0u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT0, WF_IR_TR_PURE | WF_IR_TR_REMAT_ALWAYS | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(PHI2, "phi2", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_PHI | WF_IR_TR_PURE | WF_IR_TR_B2_SPECIAL_USES) \
    BUSTER_WF_IR_OP(PHI, "phi", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_PHI | WF_IR_TR_PURE | WF_IR_TR_B2_SPECIAL_USES) \
    BUSTER_WF_IR_OP(ADD, "add", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INT_WRAP | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SUB, "sub", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INT_WRAP | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(MUL, "mul", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INT_WRAP | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SDIV, "sdiv", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_EXACT | WF_IR_TR_DIVREM | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_B2_ROOT | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(UDIV, "udiv", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_EXACT | WF_IR_TR_DIVREM | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_B2_ROOT | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SREM, "srem", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_DIVREM | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_B2_ROOT | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(UREM, "urem", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_DIVREM | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_B2_ROOT | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(AND, "and", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(OR, "or", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(XOR, "xor", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SHL, "shl", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INT_WRAP | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(LSHR, "lshr", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_EXACT | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(ASHR, "ashr", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_EXACT | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(NEG, "neg", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INT_WRAP | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(NOT, "not", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(I128_MAKE, "i128.make", 2u, WF_IR_RT_I128, BUSTER_WF_IR_OT2(WF_IR_OT_I64, WF_IR_OT_I64), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(I128_LO, "i128.lo", 1u, WF_IR_RT_I64, BUSTER_WF_IR_OT1(WF_IR_OT_I128), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(I128_HI, "i128.hi", 1u, WF_IR_RT_I64, BUSTER_WF_IR_OT1(WF_IR_OT_I128), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FADD, "fadd", 2u, WF_IR_RT_FP, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FSUB, "fsub", 2u, WF_IR_RT_FP, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FMUL, "fmul", 2u, WF_IR_RT_FP, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FDIV, "fdiv", 2u, WF_IR_RT_FP, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FNEG, "fneg", 1u, WF_IR_RT_FP, BUSTER_WF_IR_OT1(WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FMA, "fma", 3u, WF_IR_RT_FP, BUSTER_WF_IR_OT3(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(ICMP, "icmp", 2u, WF_IR_RT_I1, BUSTER_WF_IR_OT2(WF_IR_OT_INT_OR_PTR, WF_IR_OT_SAME_OP0), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(FCMP, "fcmp", 2u, WF_IR_RT_I1, BUSTER_WF_IR_OT2(WF_IR_OT_FP, WF_IR_OT_SAME_OP0), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_B2_VROOT) \
    BUSTER_WF_IR_OP(SELECT, "select", 3u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT3(WF_IR_OT_I1, WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(TRUNC, "trunc", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_INT_WIDER_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(ZEXT, "zext", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_INT_NARROWER_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SEXT, "sext", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_INT_NARROWER_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FPTRUNC, "fptrunc", 1u, WF_IR_RT_FP, BUSTER_WF_IR_OT1(WF_IR_OT_FP_WIDER_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FPEXT, "fpext", 1u, WF_IR_RT_FP, BUSTER_WF_IR_OT1(WF_IR_OT_FP_NARROWER_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SITOFP, "sitofp", 1u, WF_IR_RT_FP, BUSTER_WF_IR_OT1(WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(UITOFP, "uitofp", 1u, WF_IR_RT_FP, BUSTER_WF_IR_OT1(WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FPTOSI, "fptosi", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_FP), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(FPTOUI, "fptoui", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_FP), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_FP_FLAGS | WF_IR_TR_PURE | WF_IR_TR_MAY_TRAP | WF_IR_TR_I128_HELPER | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(PTRTOINT, "ptrtoint", 1u, WF_IR_RT_INT, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(INTTOPTR, "inttoptr", 1u, WF_IR_RT_PTR, BUSTER_WF_IR_OT1(WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(BITCAST, "bitcast", 1u, WF_IR_RT_BITS, BUSTER_WF_IR_OT1(WF_IR_OT_SAME_BITS_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(PTRADD, "ptradd", 2u, WF_IR_RT_PTR, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_I64), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(LOAD, "load", 1u, WF_IR_RT_LOAD, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_READS_MEMORY | WF_IR_TR_B2_VROOT) \
    BUSTER_WF_IR_OP(STORE, "store", 2u, WF_IR_RT_VOID, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_STORED_VALUE), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(MEMCPY, "memcpy", 3u, WF_IR_RT_VOID, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_PTR, WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(MEMMOVE, "memmove", 3u, WF_IR_RT_VOID, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_PTR, WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(MEMSET, "memset", 3u, WF_IR_RT_VOID, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_INT, WF_IR_OT_INT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(AGG_LOAD, "agg.load", 1u, WF_IR_RT_AGG, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_READS_MEMORY | WF_IR_TR_B2_VROOT) \
    BUSTER_WF_IR_OP(AGG_STORE, "agg.store", 2u, WF_IR_RT_VOID, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_AGG), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(ATOMIC_LOAD, "atomic.load", 1u, WF_IR_RT_ATOMIC, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_ATOMIC | WF_IR_TR_READS_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(ATOMIC_STORE, "atomic.store", 2u, WF_IR_RT_VOID, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_ATOMIC_VALUE), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_ATOMIC | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(ATOMIC_RMW, "atomic.rmw", 2u, WF_IR_RT_ATOMIC, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_ATOMIC | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(ATOMIC_CAS, "atomic.cas", 3u, WF_IR_RT_ATOMIC, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_VOLATILE | WF_IR_TR_ATOMIC | WF_IR_TR_ATOMIC_WEAK | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(FENCE, "fence", 0u, WF_IR_RT_VOID, BUSTER_WF_IR_OT0, WF_IR_TR_ATOMIC | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(LOAD_ALIGNED_PAGE, "load.aligned_page", 3u, WF_IR_RT_VEC, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_MASK_OR_I64, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY) \
    BUSTER_WF_IR_OP(VBROADCAST, "vbroadcast", 1u, WF_IR_RT_VEC, BUSTER_WF_IR_OT1(WF_IR_OT_NONZERO_BYTES), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(VEXTRACT_LANE, "vextract", 1u, WF_IR_RT_NONE, BUSTER_WF_IR_OT1(WF_IR_OT_VEC), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(VINSERT_LANE, "vinsert", 2u, WF_IR_RT_VEC, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_NONE), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(CALL, "call", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_SPECIAL | WF_IR_TR_NONLEAF_CALL | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_B2_SPECIAL_USES) \
    BUSTER_WF_IR_OP(CALL_IND, "call.ind", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_SPECIAL | WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_NONLEAF_CALL | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_B2_SPECIAL_USES) \
    BUSTER_WF_IR_OP(SYSCALL, "syscall", 0u, WF_IR_RT_I64, BUSTER_WF_IR_OT0, WF_IR_TR_SPECIAL | WF_IR_TR_NONLEAF_CALL | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_B2_SPECIAL_USES) \
    BUSTER_WF_IR_OP(INLINE_ASM, "inline_asm", 0u, WF_IR_RT_VOID, BUSTER_WF_IR_OT0, WF_IR_TR_VOLATILE | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(VA_START, "va_start", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(VA_ARG, "va_arg", 1u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(VA_COPY, "va_copy", 2u, WF_IR_RT_VOID, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(VA_END, "va_end", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(BR, "br", 0u, WF_IR_RT_VOID, BUSTER_WF_IR_OT0, WF_IR_TR_TERMINATOR | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(COND_BR, "cond_br", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_I1), WF_IR_TR_TERMINATOR | WF_IR_TR_REMAP_OP0 | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(BR_TABLE, "br_table", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_INT), WF_IR_TR_TERMINATOR | WF_IR_TR_REMAP_OP0 | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(INDIRECT_BR, "indirect_br", 1u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_TERMINATOR | WF_IR_TR_SPECIAL | WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_INDIRECT_BR | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(RET, "ret", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_TERMINATOR | WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_B2_ROOT | WF_IR_TR_B2_USE0_EXTRA) \
    BUSTER_WF_IR_OP(UNREACHABLE, "unreachable", 0u, WF_IR_RT_VOID, BUSTER_WF_IR_OT0, WF_IR_TR_TERMINATOR | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(SSA_READ, "ssa.read", 0u, WF_IR_RT_NONE, BUSTER_WF_IR_OT0, WF_IR_TR_NONE) \
    BUSTER_WF_IR_OP(X86_UN, "x86.un", 1u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT1(WF_IR_OT_NONZERO_BYTES), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(X86_BIN, "x86.bin", 2u, WF_IR_RT_INT, BUSTER_WF_IR_OT2(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(X86_SYS, "x86.sys", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_PTR), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(VEC_UN, "vec.un", 1u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT1(WF_IR_OT_NONZERO_BYTES), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(VEC_BIN, "vec.bin", 2u, WF_IR_RT_NONVOID, BUSTER_WF_IR_OT2(WF_IR_OT_NONZERO_BYTES, WF_IR_OT_NONZERO_BYTES), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(VEC_CMP, "vec.cmp", 3u, WF_IR_RT_MASK, BUSTER_WF_IR_OT3(WF_IR_OT_VEC, WF_IR_OT_SAME_OP0, WF_IR_OT_SAME_RESULT), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(VEC_TER, "vec.ter", 3u, WF_IR_RT_VEC, BUSTER_WF_IR_OT3(WF_IR_OT_SAME_RESULT, WF_IR_OT_SAME_RESULT, WF_IR_OT_NONZERO_BYTES), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(VEC_LOAD, "vec.load", 2u, WF_IR_RT_VEC, BUSTER_WF_IR_OT2(WF_IR_OT_PTR, WF_IR_OT_MASK), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY) \
    BUSTER_WF_IR_OP(VEC_STORE, "vec.store", 3u, WF_IR_RT_VOID, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_VEC, WF_IR_OT_MASK), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(VEC_GATHER, "vec.gather", 3u, WF_IR_RT_VEC, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_VEC, WF_IR_OT_MASK), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_READS_MEMORY) \
    BUSTER_WF_IR_OP(VEC_MASK, "vec.mask", 1u, WF_IR_RT_VOID, BUSTER_WF_IR_OT1(WF_IR_OT_MASK), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_B2_ROOT | WF_IR_TR_PLAIN_TEXT) \
    BUSTER_WF_IR_OP(VEC_SCATTER, "vec.scatter", 3u, WF_IR_RT_VOID, BUSTER_WF_IR_OT3(WF_IR_OT_PTR, WF_IR_OT_VEC, WF_IR_OT_VEC), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_WRITES_MEMORY | WF_IR_TR_BARRIER | WF_IR_TR_B2_ROOT) \
    BUSTER_WF_IR_OP(X86_NUL, "x86.nul", 0u, WF_IR_RT_I64, BUSTER_WF_IR_OT0, WF_IR_TR_VOLATILE | WF_IR_TR_PURE | WF_IR_TR_B2_VROOT) \
    BUSTER_WF_IR_OP(AGG_GET, "agg.get", 1u, WF_IR_RT_LOAD, BUSTER_WF_IR_OT1(WF_IR_OT_AGG), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(AGG_MAKE, "agg.make", 1u, WF_IR_RT_AGG, BUSTER_WF_IR_OT1(WF_IR_OT_STORED_VALUE), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(AGG_MAKE2, "agg.make2", 2u, WF_IR_RT_AGG, BUSTER_WF_IR_OT2(WF_IR_OT_STORED_VALUE, WF_IR_OT_STORED_VALUE), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE) \
    BUSTER_WF_IR_OP(SMULH, "smulh", 2u, WF_IR_RT_I64, BUSTER_WF_IR_OT2(WF_IR_OT_I64, WF_IR_OT_I64), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) /* the upper half of the product, signed */ \
    BUSTER_WF_IR_OP(UMULH, "umulh", 2u, WF_IR_RT_I64, BUSTER_WF_IR_OT2(WF_IR_OT_I64, WF_IR_OT_I64), WF_IR_TR_REMAP_OP0 | WF_IR_TR_REMAP_OP12 | WF_IR_TR_PURE | WF_IR_TR_COMMUTATIVE | WF_IR_TR_PLAIN_TEXT) /* and unsigned */

// Opcodes are generated from BUSTER_WF_IR_OP_LIST; the explicit values stay 0..99 (#5679, #6315, #7019).
enum WfOptIrOp
{
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits) WF_IR_OP_##name,
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
    WF_IR_OP_COUNT,
};
_Static_assert(WF_IR_OP_INVALID == 0 && WF_IR_OP_SSA_READ == 81 && WF_IR_OP_X86_SYS == 84 && WF_IR_OP_VEC_BIN == 86 &&
                   WF_IR_OP_VEC_TER == 88 && WF_IR_OP_VEC_SCATTER == 93 && WF_IR_OP_X86_NUL == 94 &&
                   WF_IR_OP_AGG_GET == 95 && WF_IR_OP_AGG_MAKE == 96 && WF_IR_OP_AGG_MAKE2 == 97 && WF_IR_OP_SMULH == 98 && WF_IR_OP_UMULH == 99 && WF_IR_OP_COUNT == 100,
               "the binary IR's opcode numbering is append-only; keep the prior row values (#5679)");

// The x86-64 instructions that a program asks for by a builtin or a statement, which no C operator is: the low aux word of
// x86.un and x86.bin, on integers of 32 or 64 bits, and of x86.sys, whose second byte is vpcmpub's immediate. An instruction outside baseline x86-64 is there only when
// the source names it or the target has it. bsf and bsr leave a zero's result undefined.
#define BUSTER_WF_X86_LIST(X) \
    X(BSF, "bsf") \
    X(BSR, "bsr") \
    X(TZCNT, "tzcnt") \
    X(LZCNT, "lzcnt") \
    X(POPCNT, "popcnt") \
    X(BSWAP, "bswap") \
    X(BZHI, "bzhi") /* op0's bits below op1's low byte */ \
    X(CPUID, "cpuid") /* eax and ecx from the first and third of the four words at op0; then all four registers to them */ \
    X(XGETBV, "xgetbv") /* ecx from the word at op0; then eax and edx to the two words there */ \
    X(CMPXCHG16B, "cmpxchg16b") /* on the object that the word at op0 + 32 points to: it gets the 16 bytes at op0 + 16 if it has \
                                   those at op0, which get what it had */ \
    X(SHA256RNDS2, "sha256rnds2") /* the 16 bytes at op0 get the instruction's result from them, those at op0 + 16 and, for xmm0, \
                                     those at op0 + 32 */ \
    X(VPCMPUB, "vpcmpub") /* the word at op0 gets a bit for each of the 64 bytes that it points to, as unsigned numbers: whether \
                             the immediate's comparison with those that the next word points to holds */ \
    X(VPERMI2B, "vpermi2b") /* four words at op0 point to 64 bytes each: the last ones get, for each byte of the first, the one \
                               that its low seven bits name in the second and the third together */ \
    X(VMOVDQU8, "vmovdqu8") /* the 64 bytes that the last of four words at op0 points to get those that the second one points to \
                               where the first has a bit, and elsewhere the third's. The others of the second aren't read */ \
    X(PREFETCHNTA, "prefetchnta") /* the line of op0, as the next three */ \
    X(PREFETCHT2, "prefetcht2") \
    X(PREFETCHT1, "prefetcht1") \
    X(PREFETCHT0, "prefetcht0") \
    X(KEEP, "keep") /* no instruction: a statement whose template is empty has op0, and may use the memory it leads to */ \
    X(FS0, "fs0") /* the 8 bytes at %fs:0, where a thread has its own pointer */ \
    X(PAUSE, "pause") /* these two have no operand and no value, and are inline_asm's */ \
    X(HLT, "hlt") /* ends a program */ \
    X(SQRT, "sqrt") /* sqrtss or sqrtsd, of a float or a double, whose type the result has */ \
    X(CVTSS2SI, "cvtss2si") /* a float as an i64, and the next one a double, rounded as the processor's mode says */ \
    X(CVTSD2SI, "cvtsd2si")

enum WfOptX86
{
#define BUSTER_WF_X86(name, text) WF_X86_##name,
    BUSTER_WF_X86_LIST(BUSTER_WF_X86)
#undef BUSTER_WF_X86
    WF_X86_COUNT,
    WF_X86_LAST_UN = WF_X86_BSWAP,
    WF_X86_LAST_BIN = WF_X86_BZHI,
    WF_X86_LAST_FIXED = WF_X86_VMOVDQU8, // the ones from LAST_BIN to this have fixed registers, and their operands in memory
    WF_X86_LAST_SYS = WF_X86_KEEP,       // and to this x86.sys has them
    WF_X86_LAST_NUL = WF_X86_FS0,        // x86.nul's
    WF_X86_LAST_ASM = WF_X86_HLT,        // inline_asm's, whose low aux word is 0 for the empty template. The rest are x86.un's
};

// The operations of the rows on vectors and masks, vec.un and so on (#5994, #6125): the low byte of the low aux word, whose second byte is the instruction's
// immediate. A row is its name, its text, its shape, the bytes of a lane, which is what an undefined bit of an operand spreads to, or for
// CONVERT an operand's and then the result's in two digits, and two instructions:
//   - For v128, a baseline one that writes over its first operand: the prefix, the byte between 0F and the opcode, and the
//     opcode, two digits each, or 0 for none. pshufb, palignr and the sha ones aren't baseline, and are there only when the source
//     names them. The first four are moves.
//   - For v256 and v512, and for v128 in a row without the other, the encoder's (compiler/opt/x86_64/mop_vec.h), or NONE. It
//     writes to a
//     register of its own. The target must have it (wf_vi_has).
// The shapes:
//   FROM     v128 from the integer or floating point value op0 in the low lane
//   TO       the low lane, of the result's type
//   SHUFFLE  op0's 32-bit lanes that the immediate names, two bits each
//   MASK     an i32 with the highest bit of each byte
//   BITS     bit by bit
//   LANES    lane by lane; a comparison gives all ones or zeros. pmuludq multiplies the low halves of the 64-bit lanes. Of two
//            NaNs, a sum or product of more than 16 bytes gives either
//   PICK     lanes of both as they are. punpckl and punpckh take the low and the high halves' in turn, op0's first; shufps two of
//            op0's 32-bit lanes and two of op1's, which the immediate names; palignr 16 bytes of op1 and then op0, from the
//            immediate's
//   TABLE    op0's byte that the low four bits of op1's name, or zero for one with its highest bit
//   WHOLE    every bit from all of both
//   SHIFT    each lane by the count in op1's low 64 bits; one that is too large leaves zeros or, for psra, signs
//   SHIFT_BY the same by the immediate
//   SPLAT    op0, an integer or floating point value of a lane's size, in every lane
//   HALF     op0's lower half, or its upper one if the immediate is 1. op0 has twice the result's bytes. quarter: the 16 bytes of op0's 64 that
//            the immediate names
//   CONVERT  each lane of op0 as one of another size or kind: zext and sext an integer with zeros or with its sign, trunc its low bits, cvt a
//            signed or unsigned integer or a floating point number as another one, to nearest, or towards 0 if that is an integer. One that it can't
//            hold gives 0x80..., or all ones for an unsigned one. sqrt and round keep the kind. Lanes are counted in the vector with the larger
//            ones (wf_ir_vec_two_sizes). The other one has as many in its lower part, reads none above them, and has zeros there in a result
//   PERM     op1's lanes that the lanes of op0 number, by as many of their low bits as that takes
//   PERM2    vec.ter: the lanes of op0 and then op2 that the lanes of op1 number, by one bit more
//   FUSED    vec.ter: op0 * op1 + op2, rounded once. msub takes op2 off, nmadd and nmsub negate the product. Of several NaNs it gives any
//   JOIN     op0, and op1 above it, each half as large as the result
// A minimum is op0 < op1 ? op0 : op1, so for NaNs and two zeros it is op1, and a maximum the same with >. PERM2 and FUSED write over an operand:
// a machine operation has that one first and its number as the immediate, which they don't have here (wf_ir_vec_ties).
// Those with a mask, which has a bit for each lane, the lowest for the first. Its type is the smallest with as many bits, k8 for 2 and 4
// lanes too. An active mask is one whose bits above the last lane are 0, as every comparison's are:
//   CMP      vec.cmp: a mask with a bit for each lane where the active mask op2 has one and op0's and op1's lanes compare as the
//            immediate says. These are the instructions' own numbers: 0 ==, 1 <, 2 <=, 4 !=, 5 >=, 6 >, and for floating point all 32
//   BLEND    vec.ter: op1's lanes where the mask op2 has a bit, and op0's where it has none
//   KLANES   a vector with all ones in the lanes where the mask has a bit, and zeros elsewhere
//   KBITS    two masks bit by bit. mask.andn is op1 without op0's bits
//   KNOT     every bit of a mask, those above the last lane too
//   KSHIFT   a mask shifted by the immediate, over zeros
//   KJOIN    op0 above op1, each half as large as the result
//   KFROM    a mask from the integer of its size, and KTO the other way
//   KSIZE    a mask of another size: zeros above a smaller one, the low bits of a larger one
//   KTEST    an i1 from a mask op0 and an active one op1: whether op0 has one of op1's bits, or all of them
//   PACK     compress: op0's lanes where the mask op1 has a bit, side by side from the lowest on. expand: op0's lowest lanes, in turn to where
//            it has one. Zeros elsewhere. The two for 8 and 16 bits need VBMI2, which x86-64-v4 doesn't have
// Those on memory. A lane where the mask has no bit isn't read or written, whatever its address is, and bits above the last lane don't count:
//   LOAD     vec.load: the vector at op0 in the lanes where the mask op1 has a bit, and zeros elsewhere
//   STORE    vec.store: op1's lanes where the mask op2 has a bit, to op0
//   GATHER   vec.gather: where the mask op2 has a bit, the element at op0 plus op1's lane, an index with a sign, times two to the power of
//            the immediate. Zeros elsewhere. Of the name's two letters the first is the index's size and the second the element's, d for
//            32 bits and q for 64. wf_ir_vec_gather_lanes says how many lanes there are
//   SCATTER  vec.scatter: the same the other way, op2's lanes from the lowest on, so that of two for one place the higher one stays. Its
//            mask is the operand of the vec.mask above it (wf_ir_scatter_mask)
#define BUSTER_WF_VEC_LIST(X) \
    X(FROM_INT, "from.int", FROM, 0u, 0x66006Eu, NONE) /* an i32 or i64, with zeros above it */ \
    X(FROM_FP, "from.fp", FROM, 0u, 0x000028u, NONE) /* an f32 or f64; what is above it is undefined */ \
    X(TO_INT, "to.int", TO, 0u, 0x66007Eu, NONE) \
    X(TO_FP, "to.fp", TO, 0u, 0x000028u, NONE) \
    X(PSHUFD, "pshufd", SHUFFLE, 4u, 0x660070u, NONE) \
    X(PMOVMSKB, "pmovmskb", MASK, 1u, 0x6600D7u, NONE) \
    X(PAND, "pand", BITS, 1u, 0x6600DBu, AND_D) \
    X(POR, "por", BITS, 1u, 0x6600EBu, OR_D) \
    X(PXOR, "pxor", BITS, 1u, 0x6600EFu, XOR_D) \
    X(PADDB, "paddb", LANES, 1u, 0x6600FCu, ADD_B) \
    X(PADDW, "paddw", LANES, 2u, 0x6600FDu, ADD_W) \
    X(PADDD, "paddd", LANES, 4u, 0x6600FEu, ADD_D) \
    X(PADDQ, "paddq", LANES, 8u, 0x6600D4u, ADD_Q) \
    X(PSUBB, "psubb", LANES, 1u, 0x6600F8u, SUB_B) \
    X(PSUBW, "psubw", LANES, 2u, 0x6600F9u, SUB_W) \
    X(PSUBD, "psubd", LANES, 4u, 0x6600FAu, SUB_D) \
    X(PSUBQ, "psubq", LANES, 8u, 0x6600FBu, SUB_Q) \
    X(PMULLW, "pmullw", LANES, 2u, 0x6600D5u, MUL_W) \
    X(PMULUDQ, "pmuludq", LANES, 8u, 0x6600F4u, NONE) \
    X(PCMPEQB, "pcmpeqb", LANES, 1u, 0x660074u, NONE) \
    X(PCMPEQW, "pcmpeqw", LANES, 2u, 0x660075u, NONE) \
    X(PCMPEQD, "pcmpeqd", LANES, 4u, 0x660076u, NONE) \
    X(PCMPGTB, "pcmpgtb", LANES, 1u, 0x660064u, NONE) /* signed, as the next two */ \
    X(PCMPGTW, "pcmpgtw", LANES, 2u, 0x660065u, NONE) \
    X(PCMPGTD, "pcmpgtd", LANES, 4u, 0x660066u, NONE) \
    X(ADDPS, "addps", LANES, 4u, 0x000058u, ADD_PS) \
    X(ADDPD, "addpd", LANES, 8u, 0x660058u, ADD_PD) \
    X(SUBPS, "subps", LANES, 4u, 0x00005Cu, SUB_PS) \
    X(SUBPD, "subpd", LANES, 8u, 0x66005Cu, SUB_PD) \
    X(MULPS, "mulps", LANES, 4u, 0x000059u, MUL_PS) \
    X(MULPD, "mulpd", LANES, 8u, 0x660059u, MUL_PD) \
    X(DIVPS, "divps", LANES, 4u, 0x00005Eu, DIV_PS) \
    X(DIVPD, "divpd", LANES, 8u, 0x66005Eu, DIV_PD) \
    X(CMPPS, "cmpps", LANES, 4u, 0x0000C2u, NONE) /* the immediate's predicate: 0 ==, 1 <, 2 <=, 4 != */ \
    X(CMPPD, "cmppd", LANES, 8u, 0x6600C2u, NONE) \
    X(PUNPCKLDQ, "punpckldq", PICK, 4u, 0x660062u, NONE) \
    X(PUNPCKLQDQ, "punpcklqdq", PICK, 8u, 0x66006Cu, NONE) \
    X(PSLLW, "psllw", SHIFT, 2u, 0x6600F1u, NONE) \
    X(PSLLD, "pslld", SHIFT, 4u, 0x6600F2u, NONE) \
    X(PSLLQ, "psllq", SHIFT, 8u, 0x6600F3u, NONE) \
    X(PSRLW, "psrlw", SHIFT, 2u, 0x6600D1u, NONE) \
    X(PSRLD, "psrld", SHIFT, 4u, 0x6600D2u, NONE) \
    X(PSRLQ, "psrlq", SHIFT, 8u, 0x6600D3u, NONE) \
    X(PSRAW, "psraw", SHIFT, 2u, 0x6600E1u, NONE) \
    X(PSRAD, "psrad", SHIFT, 4u, 0x6600E2u, NONE) \
    X(PUNPCKLBW, "punpcklbw", PICK, 1u, 0x660060u, NONE) \
    X(PUNPCKLWD, "punpcklwd", PICK, 2u, 0x660061u, NONE) \
    X(PUNPCKHBW, "punpckhbw", PICK, 1u, 0x660068u, NONE) \
    X(PUNPCKHWD, "punpckhwd", PICK, 2u, 0x660069u, NONE) \
    X(PUNPCKHDQ, "punpckhdq", PICK, 4u, 0x66006Au, NONE) \
    X(PUNPCKHQDQ, "punpckhqdq", PICK, 8u, 0x66006Du, NONE) \
    X(SHUFPS, "shufps", PICK, 4u, 0x0000C6u, NONE) \
    X(PALIGNR, "palignr", PICK, 1u, 0x663A0Fu, NONE) \
    X(PSHUFB, "pshufb", TABLE, 1u, 0x663800u, NONE) \
    X(SHA1NEXTE, "sha1nexte", WHOLE, 0u, 0x0038C8u, NONE) \
    X(SHA1MSG1, "sha1msg1", WHOLE, 0u, 0x0038C9u, NONE) \
    X(SHA1MSG2, "sha1msg2", WHOLE, 0u, 0x0038CAu, NONE) \
    X(SHA1RNDS4, "sha1rnds4", WHOLE, 0u, 0x003ACCu, NONE) \
    X(SHA256MSG1, "sha256msg1", WHOLE, 0u, 0x0038CCu, NONE) \
    X(SHA256MSG2, "sha256msg2", WHOLE, 0u, 0x0038CDu, NONE) \
    X(PMULLD, "pmulld", LANES, 4u, 0u, MUL_D) \
    X(PMULLQ, "pmullq", LANES, 8u, 0u, MUL_Q) \
    X(PSLLWI, "psllwi", SHIFT_BY, 2u, 0u, SHLI_W) \
    X(PSLLDI, "pslldi", SHIFT_BY, 4u, 0u, SHLI_D) \
    X(PSLLQI, "psllqi", SHIFT_BY, 8u, 0u, SHLI_Q) \
    X(PSRLWI, "psrlwi", SHIFT_BY, 2u, 0u, SHRI_W) \
    X(PSRLDI, "psrldi", SHIFT_BY, 4u, 0u, SHRI_D) \
    X(PSRLQI, "psrlqi", SHIFT_BY, 8u, 0u, SHRI_Q) \
    X(PSRAWI, "psrawi", SHIFT_BY, 2u, 0u, SARI_W) \
    X(PSRADI, "psradi", SHIFT_BY, 4u, 0u, SARI_D) \
    X(PSRAQI, "psraqi", SHIFT_BY, 8u, 0u, SARI_Q) \
    X(SPLATB, "splat.b", SPLAT, 1u, 0u, REPEAT_GB) \
    X(SPLATW, "splat.w", SPLAT, 2u, 0u, REPEAT_GW) \
    X(SPLATD, "splat.d", SPLAT, 4u, 0u, REPEAT_GD) \
    X(SPLATQ, "splat.q", SPLAT, 8u, 0u, REPEAT_GQ) \
    X(SPLATSS, "splat.ss", SPLAT, 4u, 0u, REPEAT_D) \
    X(SPLATSD, "splat.sd", SPLAT, 8u, 0u, REPEAT_Q) \
    X(HALF, "half", HALF, 0u, 0u, GET_32) /* GET_16 for a half of 16 bytes */ \
    X(CMPI8, "cmp.i8", CMP, 1u, 0u, CMP_SB) \
    X(CMPI16, "cmp.i16", CMP, 2u, 0u, CMP_SW) \
    X(CMPI32, "cmp.i32", CMP, 4u, 0u, CMP_SD) \
    X(CMPI64, "cmp.i64", CMP, 8u, 0u, CMP_SQ) \
    X(CMPU8, "cmp.u8", CMP, 1u, 0u, CMP_UB) \
    X(CMPU16, "cmp.u16", CMP, 2u, 0u, CMP_UW) \
    X(CMPU32, "cmp.u32", CMP, 4u, 0u, CMP_UD) \
    X(CMPU64, "cmp.u64", CMP, 8u, 0u, CMP_UQ) \
    X(CMPF32, "cmp.f32", CMP, 4u, 0u, CMP_PS) \
    X(CMPF64, "cmp.f64", CMP, 8u, 0u, CMP_PD) \
    X(BLENDB, "blend.b", BLEND, 1u, 0u, BLEND_B) \
    X(BLENDW, "blend.w", BLEND, 2u, 0u, BLEND_W) \
    X(BLENDD, "blend.d", BLEND, 4u, 0u, BLEND_D) \
    X(BLENDQ, "blend.q", BLEND, 8u, 0u, BLEND_Q) \
    X(LANESB, "mask.lanes.b", KLANES, 1u, 0u, FROM_K_B) \
    X(LANESW, "mask.lanes.w", KLANES, 2u, 0u, FROM_K_W) \
    X(LANESD, "mask.lanes.d", KLANES, 4u, 0u, FROM_K_D) \
    X(LANESQ, "mask.lanes.q", KLANES, 8u, 0u, FROM_K_Q) \
    X(KAND, "mask.and", KBITS, 0u, 0u, K_AND) \
    X(KANDN, "mask.andn", KBITS, 0u, 0u, K_ANDN) \
    X(KOR, "mask.or", KBITS, 0u, 0u, K_OR) \
    X(KXOR, "mask.xor", KBITS, 0u, 0u, K_XOR) \
    X(KNOT, "mask.not", KNOT, 0u, 0u, K_NOT) \
    X(KSHL, "mask.shl", KSHIFT, 0u, 0u, K_SHL) \
    X(KSHR, "mask.shr", KSHIFT, 0u, 0u, K_SHR) \
    X(KJOIN, "mask.join", KJOIN, 0u, 0u, K_UNPACK) \
    X(KFROM, "mask.from.int", KFROM, 0u, 0u, K_FROM_G) \
    X(KTO, "mask.to.int", KTO, 0u, 0u, K_TO_G) \
    X(KSIZE, "mask.size", KSIZE, 0u, 0u, K_MOV) \
    X(KANY, "mask.any", KTEST, 0u, 0u, K_TEST) \
    X(KALL, "mask.all", KTEST, 0u, 0u, K_TEST) \
    X(COMPRESSB, "compress.b", PACK, 1u, 0u, COMPRESS_B) \
    X(COMPRESSW, "compress.w", PACK, 2u, 0u, COMPRESS_W) \
    X(COMPRESSD, "compress.d", PACK, 4u, 0u, COMPRESS_D) \
    X(COMPRESSQ, "compress.q", PACK, 8u, 0u, COMPRESS_Q) \
    X(EXPANDB, "expand.b", PACK, 1u, 0u, EXPAND_B) \
    X(EXPANDW, "expand.w", PACK, 2u, 0u, EXPAND_W) \
    X(EXPANDD, "expand.d", PACK, 4u, 0u, EXPAND_D) \
    X(EXPANDQ, "expand.q", PACK, 8u, 0u, EXPAND_Q) \
    X(LOADB, "load.b", LOAD, 1u, 0u, LOAD_B) \
    X(LOADW, "load.w", LOAD, 2u, 0u, LOAD_W) \
    X(LOADD, "load.d", LOAD, 4u, 0u, LOAD_D) \
    X(LOADQ, "load.q", LOAD, 8u, 0u, LOAD_Q) \
    X(STOREB, "store.b", STORE, 1u, 0u, STORE_B) \
    X(STOREW, "store.w", STORE, 2u, 0u, STORE_W) \
    X(STORED, "store.d", STORE, 4u, 0u, STORE_D) \
    X(STOREQ, "store.q", STORE, 8u, 0u, STORE_Q) \
    X(GATHERDD, "gather.dd", GATHER, 4u, 0u, GATHER_DD) \
    X(GATHERDQ, "gather.dq", GATHER, 8u, 0u, GATHER_DQ) \
    X(GATHERQD, "gather.qd", GATHER, 4u, 0u, GATHER_QD) \
    X(GATHERQQ, "gather.qq", GATHER, 8u, 0u, GATHER_QQ) \
    X(SCATTERDD, "scatter.dd", SCATTER, 4u, 0u, SCATTER_DD) \
    X(SCATTERDQ, "scatter.dq", SCATTER, 8u, 0u, SCATTER_DQ) \
    X(SCATTERQD, "scatter.qd", SCATTER, 4u, 0u, SCATTER_QD) \
    X(SCATTERQQ, "scatter.qq", SCATTER, 8u, 0u, SCATTER_QQ) \
    X(SHLW, "shl.w", LANES, 2u, 0u, SHLV_W) \
    X(SHLD, "shl.d", LANES, 4u, 0u, SHLV_D) \
    X(SHLQ, "shl.q", LANES, 8u, 0u, SHLV_Q) \
    X(SHRW, "shr.w", LANES, 2u, 0u, SHRV_W) \
    X(SHRD, "shr.d", LANES, 4u, 0u, SHRV_D) \
    X(SHRQ, "shr.q", LANES, 8u, 0u, SHRV_Q) \
    X(SARW, "sar.w", LANES, 2u, 0u, SARV_W) \
    X(SARD, "sar.d", LANES, 4u, 0u, SARV_D) \
    X(SARQ, "sar.q", LANES, 8u, 0u, SARV_Q) \
    X(ZEXTBW, "zext.bw", CONVERT, 0x12u, 0u, ZEXT_BW) \
    X(ZEXTBD, "zext.bd", CONVERT, 0x14u, 0u, ZEXT_BD) \
    X(ZEXTBQ, "zext.bq", CONVERT, 0x18u, 0u, ZEXT_BQ) \
    X(ZEXTWD, "zext.wd", CONVERT, 0x24u, 0u, ZEXT_WD) \
    X(ZEXTWQ, "zext.wq", CONVERT, 0x28u, 0u, ZEXT_WQ) \
    X(ZEXTDQ, "zext.dq", CONVERT, 0x48u, 0u, ZEXT_DQ) \
    X(SEXTBW, "sext.bw", CONVERT, 0x12u, 0u, SEXT_BW) \
    X(SEXTBD, "sext.bd", CONVERT, 0x14u, 0u, SEXT_BD) \
    X(SEXTBQ, "sext.bq", CONVERT, 0x18u, 0u, SEXT_BQ) \
    X(SEXTWD, "sext.wd", CONVERT, 0x24u, 0u, SEXT_WD) \
    X(SEXTWQ, "sext.wq", CONVERT, 0x28u, 0u, SEXT_WQ) \
    X(SEXTDQ, "sext.dq", CONVERT, 0x48u, 0u, SEXT_DQ) \
    X(TRUNCWB, "trunc.wb", CONVERT, 0x21u, 0u, TRUNC_WB) \
    X(TRUNCDB, "trunc.db", CONVERT, 0x41u, 0u, TRUNC_DB) \
    X(TRUNCQB, "trunc.qb", CONVERT, 0x81u, 0u, TRUNC_QB) \
    X(TRUNCDW, "trunc.dw", CONVERT, 0x42u, 0u, TRUNC_DW) \
    X(TRUNCQW, "trunc.qw", CONVERT, 0x82u, 0u, TRUNC_QW) \
    X(TRUNCQD, "trunc.qd", CONVERT, 0x84u, 0u, TRUNC_QD) \
    X(CVTI32F32, "cvt.i32.f32", CONVERT, 0x44u, 0u, SD_TO_PS) \
    X(CVTU32F32, "cvt.u32.f32", CONVERT, 0x44u, 0u, UD_TO_PS) \
    X(CVTI64F32, "cvt.i64.f32", CONVERT, 0x84u, 0u, SQ_TO_PS) \
    X(CVTU64F32, "cvt.u64.f32", CONVERT, 0x84u, 0u, UQ_TO_PS) \
    X(CVTI32F64, "cvt.i32.f64", CONVERT, 0x48u, 0u, SD_TO_PD) \
    X(CVTU32F64, "cvt.u32.f64", CONVERT, 0x48u, 0u, UD_TO_PD) \
    X(CVTI64F64, "cvt.i64.f64", CONVERT, 0x88u, 0u, SQ_TO_PD) \
    X(CVTU64F64, "cvt.u64.f64", CONVERT, 0x88u, 0u, UQ_TO_PD) \
    X(CVTF32I32, "cvt.f32.i32", CONVERT, 0x44u, 0u, PS_TO_SD) \
    X(CVTF32U32, "cvt.f32.u32", CONVERT, 0x44u, 0u, PS_TO_UD) \
    X(CVTF32I64, "cvt.f32.i64", CONVERT, 0x48u, 0u, PS_TO_SQ) \
    X(CVTF32U64, "cvt.f32.u64", CONVERT, 0x48u, 0u, PS_TO_UQ) \
    X(CVTF64I32, "cvt.f64.i32", CONVERT, 0x84u, 0u, PD_TO_SD) \
    X(CVTF64U32, "cvt.f64.u32", CONVERT, 0x84u, 0u, PD_TO_UD) \
    X(CVTF64I64, "cvt.f64.i64", CONVERT, 0x88u, 0u, PD_TO_SQ) \
    X(CVTF64U64, "cvt.f64.u64", CONVERT, 0x88u, 0u, PD_TO_UQ) \
    X(CVTF32F64, "cvt.f32.f64", CONVERT, 0x48u, 0u, PS_TO_PD) \
    X(CVTF64F32, "cvt.f64.f32", CONVERT, 0x84u, 0u, PD_TO_PS) \
    X(MINI8, "min.i8", LANES, 1u, 0u, MIN_SB) \
    X(MINI16, "min.i16", LANES, 2u, 0u, MIN_SW) \
    X(MINI32, "min.i32", LANES, 4u, 0u, MIN_SD) \
    X(MINI64, "min.i64", LANES, 8u, 0u, MIN_SQ) \
    X(MINU8, "min.u8", LANES, 1u, 0u, MIN_UB) \
    X(MINU16, "min.u16", LANES, 2u, 0u, MIN_UW) \
    X(MINU32, "min.u32", LANES, 4u, 0u, MIN_UD) \
    X(MINU64, "min.u64", LANES, 8u, 0u, MIN_UQ) \
    X(MINF32, "min.f32", LANES, 4u, 0u, MIN_PS) \
    X(MINF64, "min.f64", LANES, 8u, 0u, MIN_PD) \
    X(MAXI8, "max.i8", LANES, 1u, 0u, MAX_SB) \
    X(MAXI16, "max.i16", LANES, 2u, 0u, MAX_SW) \
    X(MAXI32, "max.i32", LANES, 4u, 0u, MAX_SD) \
    X(MAXI64, "max.i64", LANES, 8u, 0u, MAX_SQ) \
    X(MAXU8, "max.u8", LANES, 1u, 0u, MAX_UB) \
    X(MAXU16, "max.u16", LANES, 2u, 0u, MAX_UW) \
    X(MAXU32, "max.u32", LANES, 4u, 0u, MAX_UD) \
    X(MAXU64, "max.u64", LANES, 8u, 0u, MAX_UQ) \
    X(MAXF32, "max.f32", LANES, 4u, 0u, MAX_PS) \
    X(MAXF64, "max.f64", LANES, 8u, 0u, MAX_PD) \
    X(MADDF32, "madd.f32", FUSED, 4u, 0u, MADD213_PS) /* or its 231 */ \
    X(MADDF64, "madd.f64", FUSED, 8u, 0u, MADD213_PD) \
    X(MSUBF32, "msub.f32", FUSED, 4u, 0u, MSUB213_PS) \
    X(MSUBF64, "msub.f64", FUSED, 8u, 0u, MSUB213_PD) \
    X(NMADDF32, "nmadd.f32", FUSED, 4u, 0u, NMADD213_PS) \
    X(NMADDF64, "nmadd.f64", FUSED, 8u, 0u, NMADD213_PD) \
    X(NMSUBF32, "nmsub.f32", FUSED, 4u, 0u, NMSUB213_PS) \
    X(NMSUBF64, "nmsub.f64", FUSED, 8u, 0u, NMSUB213_PD) \
    X(SQRTF32, "sqrt.f32", CONVERT, 0x44u, 0u, SQRT_PS) \
    X(SQRTF64, "sqrt.f64", CONVERT, 0x88u, 0u, SQRT_PD) \
    X(ROUNDF32, "round.f32", CONVERT, 0x44u, 0u, ROUND_PS) /* the immediate: 8 to nearest, ties to even, 9 down, 10 up, 11 towards 0 */ \
    X(ROUNDF64, "round.f64", CONVERT, 0x88u, 0u, ROUND_PD) \
    X(PERMB, "perm.b", PERM, 1u, 0u, PERM_B) \
    X(PERMW, "perm.w", PERM, 2u, 0u, PERM_W) \
    X(PERMD, "perm.d", PERM, 4u, 0u, PERM_D) \
    X(PERMQ, "perm.q", PERM, 8u, 0u, PERM_Q) \
    X(PERM2B, "perm2.b", PERM2, 1u, 0u, PERM2T_B) /* or PERM2I */ \
    X(PERM2W, "perm2.w", PERM2, 2u, 0u, PERM2T_W) \
    X(PERM2D, "perm2.d", PERM2, 4u, 0u, PERM2T_D) \
    X(PERM2Q, "perm2.q", PERM2, 8u, 0u, PERM2T_Q) \
    X(JOIN, "join", JOIN, 0u, 0u, PUT_32) /* PUT_16 for halves of 16 bytes */ \
    X(QUARTER, "quarter", HALF, 0u, 0u, GET_16)

enum WfOptVec
{
#define BUSTER_WF_VEC(name, text, shape, lane, sse, wide) WF_VEC_##name,
    BUSTER_WF_VEC_LIST(BUSTER_WF_VEC)
#undef BUSTER_WF_VEC
    WF_VEC_COUNT,
};
_Static_assert(WF_VEC_COUNT <= 256, "an operation is named by one byte");

enum WfOptVecShape
{
    WF_VEC_SHAPE_FROM = 0,
    WF_VEC_SHAPE_TO = 1,
    WF_VEC_SHAPE_SHUFFLE = 2,
    WF_VEC_SHAPE_BITS = 3,
    WF_VEC_SHAPE_LANES = 4,
    WF_VEC_SHAPE_PICK = 5,
    WF_VEC_SHAPE_SHIFT = 6,
    WF_VEC_SHAPE_MASK = 7,
    WF_VEC_SHAPE_TABLE = 8,
    WF_VEC_SHAPE_WHOLE = 9,
    WF_VEC_SHAPE_SHIFT_BY = 10,
    WF_VEC_SHAPE_SPLAT = 11,
    WF_VEC_SHAPE_HALF = 12,
    WF_VEC_SHAPE_CONVERT = 13,
    WF_VEC_SHAPE_PERM = 14,
    WF_VEC_SHAPE_JOIN = 15,
    WF_VEC_SHAPE_PERM2 = 16,
    WF_VEC_SHAPE_FUSED = 17,
    WF_VEC_SHAPE_CMP = 18, // from here on a mask is an operand or the result
    WF_VEC_SHAPE_BLEND = 19,
    WF_VEC_SHAPE_KLANES = 20,
    WF_VEC_SHAPE_KBITS = 21,
    WF_VEC_SHAPE_KNOT = 22,
    WF_VEC_SHAPE_KSHIFT = 23,
    WF_VEC_SHAPE_KJOIN = 24,
    WF_VEC_SHAPE_KFROM = 25,
    WF_VEC_SHAPE_KTO = 26,
    WF_VEC_SHAPE_KSIZE = 27,
    WF_VEC_SHAPE_KTEST = 28,
    WF_VEC_SHAPE_PACK = 29,
    WF_VEC_SHAPE_LOAD = 30,
    WF_VEC_SHAPE_STORE = 31,
    WF_VEC_SHAPE_GATHER = 32,
    WF_VEC_SHAPE_SCATTER = 33,
    WF_VEC_SHAPE_COUNT,
};
_Static_assert(WF_VEC_SHAPE_COUNT <= 64, "sets of shapes are words of 64 bits");

// The low aux word of operation WHAT, or of the instruction WHAT of x86.sys, with the immediate IMM, and its two parts.
static inline uint32_t wf_ir_vec_pack(uint32_t what, uint32_t imm)
{
    return what | (imm << 8);
}

static inline uint32_t wf_ir_vec_what(uint32_t word)
{
    return word & 0xFFu;
}

static inline uint32_t wf_ir_vec_imm(uint32_t word)
{
    return word >> 8;
}

enum WfOptIcmpPred
{
    WF_IR_ICMP_EQ = 0,
    WF_IR_ICMP_NE = 1,
    WF_IR_ICMP_SLT = 2,
    WF_IR_ICMP_SLE = 3,
    WF_IR_ICMP_SGT = 4,
    WF_IR_ICMP_SGE = 5,
    WF_IR_ICMP_ULT = 6,
    WF_IR_ICMP_ULE = 7,
    WF_IR_ICMP_UGT = 8,
    WF_IR_ICMP_UGE = 9,
    WF_IR_ICMP_COUNT = 10,
};

enum WfOptFcmpPred
{
    WF_IR_FCMP_OEQ = 0,
    WF_IR_FCMP_ONE = 1,
    WF_IR_FCMP_OLT = 2,
    WF_IR_FCMP_OLE = 3,
    WF_IR_FCMP_OGT = 4,
    WF_IR_FCMP_OGE = 5,
    WF_IR_FCMP_ORD = 6,
    WF_IR_FCMP_UNO = 7,
    WF_IR_FCMP_UEQ = 8,
    WF_IR_FCMP_UNE = 9,
    WF_IR_FCMP_ULT = 10,
    WF_IR_FCMP_ULE = 11,
    WF_IR_FCMP_UGT = 12,
    WF_IR_FCMP_UGE = 13,
    WF_IR_FCMP_COUNT = 14,
};

// Low nibble of FCMP aux imm_u64 is the WfOptFcmpPred (0..13, quiet); bit 4 signals FE_INVALID on NaN (#6796).
#define BUSTER_WF_IR_FCMP_PRED_MASK UINT32_C(0x0F)
#define BUSTER_WF_IR_FCMP_SIGNAL UINT32_C(0x10)

enum WfOptAtomicRmwOp
{
    WF_IR_RMW_XCHG = 0,
    WF_IR_RMW_ADD = 1,
    WF_IR_RMW_SUB = 2,
    WF_IR_RMW_AND = 3,
    WF_IR_RMW_OR = 4,
    WF_IR_RMW_XOR = 5,
    WF_IR_RMW_NAND = 6,
    WF_IR_RMW_COUNT = 7,
};

enum WfOptMemOrder
{
    WF_IR_MO_NONE = 0,
    WF_IR_MO_RELAXED = 1,
    WF_IR_MO_CONSUME = 2,
    WF_IR_MO_ACQUIRE = 3,
    WF_IR_MO_RELEASE = 4,
    WF_IR_MO_ACQ_REL = 5,
    WF_IR_MO_SEQ_CST = 6,
    WF_IR_MO_COUNT = 7,
};

// Instruction flag bits (uint16_t WfOptInst.flags)
#define BUSTER_WF_IR_F_NSW UINT16_C(0x0001)
#define BUSTER_WF_IR_F_NUW UINT16_C(0x0002)
#define BUSTER_WF_IR_F_WRAP UINT16_C(0x0004)
#define BUSTER_WF_IR_F_EXACT UINT16_C(0x0008)
#define BUSTER_WF_IR_F_VOLATILE UINT16_C(0x0010)
#define BUSTER_WF_IR_F_MO_SHIFT 5u
#define BUSTER_WF_IR_F_MO_MASK UINT16_C(0x00E0)
#define BUSTER_WF_IR_F_FP_CONTRACT_SHIFT 8u
#define BUSTER_WF_IR_F_FP_CONTRACT_MASK UINT16_C(0x0300)
#define BUSTER_WF_IR_F_FP_CONTRACT_ON UINT16_C(0x0000)
#define BUSTER_WF_IR_F_FP_CONTRACT_OFF UINT16_C(0x0100)
#define BUSTER_WF_IR_F_FP_CONTRACT_FAST UINT16_C(0x0200)
#define BUSTER_WF_IR_F_FP_FAST UINT16_C(0x0400)
#define BUSTER_WF_IR_F_FP_FENV UINT16_C(0x0800)
#define BUSTER_WF_IR_F_RANGE_PROVED UINT16_C(0x1000)
#define BUSTER_WF_IR_F_ATOMIC_WEAK UINT16_C(0x2000)
#define BUSTER_WF_IR_F_STATIC_EXTENT UINT16_C(0x4000)
#define BUSTER_WF_IR_F_IMPLICIT_HELPER UINT16_C(0x8000)

static inline uint16_t wf_ir_pack_mo(uint8_t mo)
{
    return (uint16_t)(((uint16_t)mo & 7u) << BUSTER_WF_IR_F_MO_SHIFT);
}

static inline uint8_t wf_ir_get_mo(uint16_t flags)
{
    return (uint8_t)((flags & BUSTER_WF_IR_F_MO_MASK) >> BUSTER_WF_IR_F_MO_SHIFT);
}

// Whether an atomic store is an exchange whose result nobody reads, as clang and gcc write it: a seq_cst store, which no later load
// may pass. x86 needs nothing for the other orders (#6301).
static inline bool wf_ir_store_exchanges(uint8_t op, uint16_t flags)
{
    return op == WF_IR_OP_ATOMIC_STORE && wf_ir_get_mo(flags) == WF_IR_MO_SEQ_CST;
}

static inline uint8_t wf_ir_get_fp_contract(uint16_t flags)
{
    return (uint8_t)((flags & BUSTER_WF_IR_F_FP_CONTRACT_MASK) >> BUSTER_WF_IR_F_FP_CONTRACT_SHIFT);
}

// ---------------------------------------------------------------------------
// 2. Provisional 16 B + 16 B AoS Instruction Rows (#5523)
// ---------------------------------------------------------------------------

typedef struct WfOptInst WfOptInst;
struct WfOptInst
{
    uint8_t op;
    uint8_t ty;
    uint16_t flags;
    uint32_t op0;
    uint32_t op1;
    uint32_t op2;
};
_Static_assert(sizeof(WfOptInst) == 16u, "WfOptInst hot row must be 16 bytes");

typedef struct WfOptInstAux WfOptInstAux;
struct WfOptInstAux
{
    uint64_t imm_u64;
    uint32_t alias_id;
    uint32_t meta;
};
_Static_assert(sizeof(WfOptInstAux) == 16u, "WfOptInstAux cold row must be 16 bytes");

// The high half of imm_u64 of AGG_LOAD and AGG_STORE, whose low half is the size, and of MEMCPY: this if the bytes are written and
// read 16 at a time, as a vector's are and those of what holds one, else 0. It is about speed alone (wf_b2_copy_piece).
#define BUSTER_WF_IR_PIECE 16u

// SYSCALL is the instruction of that name. Its call_args are the call's number and then up to six arguments, all i64, and its value is what
// the kernel leaves in rax. The kernel may read and write any memory.
#define BUSTER_WF_IR_SYSCALL_ARGS 7u
#define BUSTER_WF_IR_MAX_ARGS 128u // of a call, and parameters of a function: the engine's BUSTER_WF_MAX_PARAMS (b1.h)

// WfOptInstAux.meta of CALL and CALL_IND: the callee is variadic, or has no prototype that says it is not, so System V
// x86-64 wants the number of vector registers used in al.
#define BUSTER_WF_IR_CALL_MAYBE_VARIADIC UINT32_C(1)
// WfOptInstAux.meta of CALL: emitted directly for a known side-effect-free compiler math builtin
// (__builtin_floor, __builtin_ceil), independently of whether its library symbol is declared in C scope.
#define BUSTER_WF_IR_CALL_KNOWN_PURE UINT32_C(2)

// System V leaves the upper bits of an argument narrower than 32 bits open, but clang's callees and callers read 32 bits of
// it, extended as its C type is. Bit 8 + k of a call's meta says that the k-th narrow argument extends with its sign (at
// most the first six are in registers), and bit 0 of a RET's that its value does; without the bit they extend with zeros,
// and a wider one has no bit.
#define BUSTER_WF_IR_CALL_SIGNED_SHIFT 8u
#define BUSTER_WF_IR_CALL_SIGNED_MASK UINT32_C(0x3F)
#define BUSTER_WF_IR_RET_SIGNED UINT32_C(1)

// How System V x86-64 passes and returns an aggregate (psABI 3.2.3): the classes of its one or two eightbytes, or as a
// whole. PAD is a first eightbyte that holds nothing but padding, which takes no register. The meta of a PARAM, a RET or
// a VA_ARG of an aggregate has the class from bit 8 on. A call's meta has, from bit 14 on, 1 + the const_pool index of
// its descriptors, or 0 without any: the return value's when that is an aggregate, then one for each aggregate argument
// in order, with the size in lo and the class in hi.
enum WfOptAbiClass
{
    WF_IR_ABI_NONE = 0,
    WF_IR_ABI_EMPTY = 1,
    WF_IR_ABI_MEMORY = 2,
    WF_IR_ABI_X87 = 3, // memory as an argument, st(0) as a return value
    WF_IR_ABI_INT = 4,
    WF_IR_ABI_INT_INT = 5,
    WF_IR_ABI_SSE = 6,
    WF_IR_ABI_SSE_SSE = 7,
    WF_IR_ABI_INT_SSE = 8,
    WF_IR_ABI_SSE_INT = 9,
    WF_IR_ABI_PAD_INT = 10,
    WF_IR_ABI_PAD_SSE = 11,
    WF_IR_ABI_VEC16 = 12, // one vector register
    WF_IR_ABI_MEMORY16 = 13, // memory, at a multiple of 16
    WF_IR_ABI_MEMORY32 = 14,
    WF_IR_ABI_MEMORY64 = 15,
    WF_IR_ABI_VEC32 = 16, // one ymm register, with an AVX target (#5849)
    WF_IR_ABI_VEC64 = 17, // one zmm register, with an AVX-512 target
    WF_IR_ABI_COUNT = 18,
};
// A class that takes registers also says where its argument goes on the stack once they have run out (#6284): at a multiple of 16 for
// a structure that has that alignment, and at the next eightbyte for a packed vector. Without either it is the class's own.
#define BUSTER_WF_IR_ABI_BASE 31u
#define BUSTER_WF_IR_ABI_AT8 32u
#define BUSTER_WF_IR_ABI_AT16 64u
#define BUSTER_WF_IR_ABI_SHIFT 8u
#define BUSTER_WF_IR_CALL_ABI_SHIFT 14u

static inline uint32_t wf_ir_abi_base(uint32_t cls)
{
    return cls & BUSTER_WF_IR_ABI_BASE;
}

// The class of each eightbyte of a class that takes registers: 0 none, 1 a general register, 2 a vector register, and 3 the
// whole 16, 32 or 64 bytes in one vector register.
static inline uint8_t wf_ir_abi_part(uint8_t cls, uint32_t part)
{
    static const uint8_t parts[WF_IR_ABI_COUNT][2] = {
        [WF_IR_ABI_INT] = { 1u, 0u },     [WF_IR_ABI_INT_INT] = { 1u, 1u }, [WF_IR_ABI_SSE] = { 2u, 0u },
        [WF_IR_ABI_SSE_SSE] = { 2u, 2u }, [WF_IR_ABI_INT_SSE] = { 1u, 2u }, [WF_IR_ABI_SSE_INT] = { 2u, 1u },
        [WF_IR_ABI_PAD_INT] = { 0u, 1u }, [WF_IR_ABI_PAD_SSE] = { 0u, 2u }, [WF_IR_ABI_VEC16] = { 3u, 0u },
        [WF_IR_ABI_VEC32] = { 3u, 0u },   [WF_IR_ABI_VEC64] = { 3u, 0u },
    };
    const uint32_t base = wf_ir_abi_base(cls);
    return base < WF_IR_ABI_COUNT && part < 2u ? parts[base][part] : 0u;
}

// The bytes that each register of an aggregate of class CLS holds.
static inline __attribute__((always_inline)) uint8_t wf_ir_abi_part_bytes(uint8_t cls)
{
    const uint32_t base = wf_ir_abi_base(cls);
    return base == WF_IR_ABI_VEC64 ? 64u : base == WF_IR_ABI_VEC32 ? 32u : base == WF_IR_ABI_VEC16 ? 16u : 8u;
}

// The bytes of the copy that an aggregate of class CLS is put together in from its registers.
static inline uint32_t wf_ir_abi_copy_bytes(uint8_t cls)
{
    const uint32_t part = wf_ir_abi_part_bytes(cls);
    return part > 16u ? part : 16u;
}

// The bytes from the aggregate's start that the registers of class CLS hold, 0 for a class without registers.
static inline __attribute__((always_inline)) uint32_t wf_ir_abi_reg_bytes(uint8_t cls)
{
    return wf_ir_abi_part(cls, 1u) != 0u ? 16u : wf_ir_abi_part(cls, 0u) != 0u ? wf_ir_abi_part_bytes(cls) : 0u;
}

// Whether an aggregate of class CLS is returned in the object whose address the caller passes.
static inline bool wf_ir_abi_in_memory(uint32_t cls)
{
    return cls == WF_IR_ABI_MEMORY || (cls >= WF_IR_ABI_MEMORY16 && cls <= WF_IR_ABI_MEMORY64);
}

// Whether CLS is a class that an aggregate of SIZE bytes can have: one ymm or zmm register holds just its own size.
static inline bool wf_ir_abi_can_be(uint64_t cls, uint64_t size)
{
    const uint64_t base = cls & BUSTER_WF_IR_ABI_BASE;
    const uint64_t at = cls & ~(uint64_t)BUSTER_WF_IR_ABI_BASE;
    const bool wide = base == WF_IR_ABI_VEC16 || base == WF_IR_ABI_VEC32 || base == WF_IR_ABI_VEC64;
    const bool placed = at == 0u || (at == BUSTER_WF_IR_ABI_AT8 && wide) || (at == BUSTER_WF_IR_ABI_AT16 && base >= WF_IR_ABI_INT && base != WF_IR_ABI_VEC16 && !wf_ir_abi_in_memory((uint32_t)base));
    return placed && base != WF_IR_ABI_NONE && base < WF_IR_ABI_COUNT && (base != WF_IR_ABI_VEC32 || size == 32u) && (base != WF_IR_ABI_VEC64 || size == 64u);
}

// What the offset of an argument of class CLS among those on the stack is a multiple of.
static inline __attribute__((always_inline)) uint32_t wf_ir_abi_align(uint32_t cls)
{
    return (cls & BUSTER_WF_IR_ABI_AT8) != 0u                     ? 8u
           : (cls & BUSTER_WF_IR_ABI_AT16) != 0u                    ? 16u
           : cls == WF_IR_ABI_MEMORY64 || cls == WF_IR_ABI_VEC64   ? 64u
           : cls == WF_IR_ABI_MEMORY32 || cls == WF_IR_ABI_VEC32 ? 32u
           : cls == WF_IR_ABI_MEMORY16 || cls == WF_IR_ABI_X87 || cls == WF_IR_ABI_VEC16 ? 16u
                                                                                           : 8u;
}

// Whether an argument of class CLS fits the registers left after GPRS and XMMS are taken, in part or not at all; then
// *GPRS and *XMMS count its own as well.
static inline __attribute__((always_inline)) bool wf_ir_abi_takes_regs(uint8_t cls, uint32_t* gprs, uint32_t* xmms)
{
    const uint8_t a = wf_ir_abi_part(cls, 0u);
    const uint8_t b = wf_ir_abi_part(cls, 1u);
    const uint32_t g = (a == 1u ? 1u : 0u) + (b == 1u ? 1u : 0u);
    const uint32_t x = (a > 1u ? 1u : 0u) + (b > 1u ? 1u : 0u);
    const bool fits = g + x != 0u && *gprs + g <= 6u && *xmms + x <= 8u;
    *gprs += fits ? g : 0u;
    *xmms += fits ? x : 0u;
    return fits;
}

static inline __attribute__((always_inline)) uint8_t wf_promo_int_ty_for_bytes(uint32_t nb)
{
    return nb <= 1u ? (uint8_t)WF_IR_TY_I8
           : nb <= 2u ? (uint8_t)WF_IR_TY_I16
           : nb <= 4u ? (uint8_t)WF_IR_TY_I32
                      : (uint8_t)WF_IR_TY_I64;
}

static inline __attribute__((always_inline)) uint8_t wf_promo_abi_part_ty(uint8_t cls, uint32_t part, uint32_t agg_sz)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint32_t rem = 8u * part < agg_sz ? agg_sz - 8u * part : 0u;
    const uint32_t pb = wf_ir_abi_part_bytes(cls);
    uint8_t ty = WF_IR_TY_VOID;
    if (kind == 1u)
    {
        ty = wf_promo_int_ty_for_bytes(rem);
    }
    else if (kind == 2u)
    {
        ty = rem <= 4u ? (uint8_t)WF_IR_TY_F32 : (uint8_t)WF_IR_TY_F64;
    }
    else if (kind == 3u)
    {
        ty = pb == 16u ? (uint8_t)WF_IR_TY_V128 : pb == 32u ? (uint8_t)WF_IR_TY_V256 : (uint8_t)WF_IR_TY_V512;
    }
    return ty;
}

static inline __attribute__((always_inline)) bool wf_promo_abi_ty_matches(uint8_t cls, uint32_t part, uint8_t ty)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    bool ok = false;
    if (kind == 1u)
    {
        ok = ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64 || ty == WF_IR_TY_PTR;
    }
    else if (kind == 2u)
    {
        ok = ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
    }
    else if (kind == 3u)
    {
        const uint32_t pb = wf_ir_abi_part_bytes(cls);
        ok = (ty == WF_IR_TY_V128 && pb == 16u) || (ty == WF_IR_TY_V256 && pb == 32u) ||
             (ty == WF_IR_TY_V512 && pb == 64u);
    }
    return ok;
}

// The types whose register has undefined bits above them.
static inline bool wf_ir_type_is_narrow(uint8_t ty)
{
    return ty >= WF_IR_TY_I1 && ty <= WF_IR_TY_I16;
}

static inline uint64_t wf_ir_aux_pack(uint32_t lo, uint32_t hi)
{
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

static inline uint32_t wf_ir_aux_lo(uint64_t v)
{
    return (uint32_t)(v & UINT64_C(0xFFFFFFFF));
}

static inline uint32_t wf_ir_aux_hi(uint64_t v)
{
    return (uint32_t)(v >> 32);
}

static inline uint32_t wf_ir_meta_pack(uint16_t align_or_w, uint16_t line_or_extra)
{
    return (uint32_t)align_or_w | ((uint32_t)line_or_extra << 16);
}

static inline uint16_t wf_ir_meta_lo(uint32_t meta)
{
    return (uint16_t)(meta & 0xFFFFu);
}

static inline uint16_t wf_ir_meta_hi(uint32_t meta)
{
    return (uint16_t)(meta >> 16);
}

// ---------------------------------------------------------------------------
// 3. Basic Blocks, CFG Edge Tables, Symbols, Functions & Module
// ---------------------------------------------------------------------------

#define BUSTER_WF_BB_ADDR_TAKEN (UINT32_C(1) << 0)
#define BUSTER_WF_BB_IN_CYCLE (UINT32_C(1) << 1)
#define BUSTER_WF_BB_IRREDUCIBLE (UINT32_C(1) << 2)
#define BUSTER_WF_BB_PAGE_END_GUARD (UINT32_C(1) << 3)

typedef struct WfOptBlock WfOptBlock;
struct WfOptBlock
{
    uint32_t inst_off;
    uint32_t inst_count;
    uint32_t phi_count;
    uint32_t pred_off;
    uint32_t pred_count;
    uint32_t succ_off;
    uint32_t succ_count;
    uint32_t dom_parent;
    uint32_t loop_depth;
    uint32_t flags;
    uint32_t hw_off;
    uint32_t hw_count;
};

typedef struct WfOptHomeWrite WfOptHomeWrite;
struct WfOptHomeWrite
{
    uint32_t home;
    uint32_t val;
};

typedef struct WfOptSwitchCase WfOptSwitchCase;
struct WfOptSwitchCase
{
    int64_t value;
    uint32_t target_bb;
    uint32_t edge_ord;
};

typedef struct WfOptIndTarget WfOptIndTarget;
struct WfOptIndTarget
{
    uint32_t target_bb;
    uint32_t edge_ord;
};

typedef struct WfOptConst128 WfOptConst128;
struct WfOptConst128
{
    uint64_t lo;
    uint64_t hi;
};

enum WfOptSymKind
{
    WF_IR_SYM_FUNC_DEF = 0,
    WF_IR_SYM_FUNC_EXTERN = 1,
    WF_IR_SYM_GLOBAL_DATA = 2,
    WF_IR_SYM_GLOBAL_RODATA = 3,
    WF_IR_SYM_GLOBAL_BSS = 4,
    WF_IR_SYM_GLOBAL_EXTERN = 5,
    WF_IR_SYM_COUNT = 6,
};

typedef struct WfOptGlobalReloc WfOptGlobalReloc;
struct WfOptGlobalReloc
{
    uint32_t byte_off;
    uint32_t target_sym; // SYM_NONE for &&label, with (function symbol, block) in the two halves of addend
    int64_t addend;
};

typedef struct WfOptSymbol WfOptSymbol;
struct WfOptSymbol
{
    uint32_t name_off;
    uint32_t name_len;
    uint8_t kind;
    uint8_t ret_ty;
    uint8_t is_variadic;
    uint8_t flags;
    uint32_t func_idx;
    uint32_t data_off; // offset in data_pool, or UINT32_MAX when the module owns no bytes for this symbol
    uint32_t data_size;
    uint32_t align;
    uint32_t reloc_off;
    uint32_t reloc_count;
    uint32_t param_off;
    uint32_t param_count;
};

#define BUSTER_WF_IR_SYM_STATIC UINT8_C(0x01)
#define BUSTER_WF_IR_SYM_PAGE_END_GUARD UINT8_C(0x02)
#define BUSTER_WF_IR_SYM_SIGNATURE_KNOWN UINT8_C(0x04) // ret_ty/param_* form a complete call signature (#5568).
#define BUSTER_WF_IR_SYM_TLS UINT8_C(0x08) // thread storage duration; the initial bytes are each thread's (#5829)
#define BUSTER_WF_IR_SYM_RETURNS_TWICE UINT8_C(0x10) // calls of the function can return twice, like setjmp's; not in the IR's text
#define BUSTER_WF_IR_SYM_ADDRESS_FIRST UINT8_C(0x20) // no memory operand names it, since its address may come from the global offset table (#6106); not in the text
#define BUSTER_WF_IR_SYM_WEAK UINT8_C(0x40) // it may be weak, and then its address may be null; not in the text
#define BUSTER_WF_IR_SYM_LIBRARY UINT8_C(0x80) // engine-generated runtime or libatomic call (#6679); not in the text

#define BUSTER_WF_IR_FN_FENV (UINT32_C(1) << 10) // bit 9 belongs to aggregate promotion (#6525)
#define BUSTER_WF_IR_FN_VARIADIC (UINT32_C(1) << 0)
#define BUSTER_WF_IR_FN_STATIC (UINT32_C(1) << 1)
#define BUSTER_WF_IR_FN_ACYCLIC (UINT32_C(1) << 2)
#define BUSTER_WF_IR_FN_LEAF (UINT32_C(1) << 3)
#define BUSTER_WF_IR_FN_HAS_IRREDUCIBLE (UINT32_C(1) << 4)
#define BUSTER_WF_IR_FN_HAS_INDIRECT_BR (UINT32_C(1) << 5)
#define BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB (UINT32_C(1) << 6)
#define BUSTER_WF_IR_FN_RETURNS_AGG (UINT32_C(1) << 7)
#define BUSTER_WF_IR_FN_RETURNS_IN_MEMORY (UINT32_C(1) << 8) // through an address the caller passes first
#define BUSTER_WF_IR_FN_HAS_AGG_OPS (UINT32_C(1) << 9)       // function contains agg.get / agg.make / agg.make2

typedef struct WfOptFunc WfOptFunc;
struct WfOptFunc
{
    uint32_t sym_id;
    uint8_t ret_ty;
    uint8_t pad0;
    uint16_t promo_cost_adj;
    uint32_t ret_agg_size;
    uint32_t flags;
    uint32_t param_off;
    uint32_t param_count;
    uint32_t loop_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;
    uint64_t isa; // BUSTER_WF_ISA_*: what the function's target has on every path

    WfOptBlock* blocks;
    uint32_t block_count;
    uint32_t block_cap;

    WfOptInst* insts;
    WfOptInstAux* aux;
    uint32_t inst_count;
    uint32_t inst_cap;

    uint32_t* preds;
    uint32_t pred_count;
    uint32_t pred_cap;

    uint32_t* succs;
    uint32_t succ_count;
    uint32_t succ_cap;

    uint32_t* phi_args;
    uint32_t phi_arg_count;
    uint32_t phi_arg_cap;

    uint32_t* call_args;
    uint32_t call_arg_count;
    uint32_t call_arg_cap;

    WfOptSwitchCase* switch_cases;
    uint32_t switch_case_count;
    uint32_t switch_case_cap;

    WfOptIndTarget* ind_targets;
    uint32_t ind_target_count;
    uint32_t ind_target_cap;

    WfOptConst128* const_pool;
    uint32_t const_pool_count;
    uint32_t const_pool_cap;

    uint8_t* home_tys;
    uint32_t home_count;
    uint32_t home_cap;

    WfOptHomeWrite* home_writes;
    uint32_t home_write_count;
    uint32_t home_write_cap;
};

// How many aggregates a call returns and passes.
static inline uint32_t wf_ir_call_agg_count(const WfOptFunc* fn, const WfOptInst* inst, const WfOptInstAux* aux)
{
    const uint32_t off = (uint32_t)aux->imm_u64;
    const uint32_t cnt = (uint32_t)(aux->imm_u64 >> 32);
    uint32_t count = inst->ty == WF_IR_TY_AGG ? 1u : 0u;
    for (uint32_t k = 0u; k < cnt && off + k < fn->call_arg_count; k += 1u)
    {
        count += fn->call_args[off + k] < fn->inst_count && fn->insts[fn->call_args[off + k]].ty == WF_IR_TY_AGG ? 1u : 0u;
    }
    return count;
}

// ---------------------------------------------------------------------------
// 4. Persistent Generation-Stamped IR Arena & Module Container
// ---------------------------------------------------------------------------

typedef struct WfOptIrArena WfOptIrArena;
struct WfOptIrArena
{
    uint8_t* raw_base;
    size_t raw_cap;
    uint8_t* base;
    size_t used;
    size_t high_water;
    size_t dirty_top; // lowest offset ever carved from the top of this arena (cap when none)
    size_t cap;
    uint32_t generation;
    bool owned;
};

typedef struct WfOptModule WfOptModule;
struct WfOptModule
{
    WfOptIrArena arena;
    size_t arena_orig_cap;

    WfOptInst* insts_buf;
    WfOptInstAux* aux_buf;
    uint32_t insts_used;
    uint32_t insts_cap;

    WfOptSymbol* syms;
    uint32_t sym_count;
    uint32_t sym_cap;

    uint8_t* param_tys;
    uint32_t* param_agg_sizes;
    uint32_t param_used;
    uint32_t param_cap;

    char* str_pool;
    uint32_t str_used;
    uint32_t str_cap;

    uint8_t* data_pool;
    uint32_t data_used;
    uint32_t data_cap;

    WfOptGlobalReloc* relocs;
    uint32_t reloc_count;
    uint32_t reloc_cap;

    WfOptFunc* funcs;
    uint32_t func_count;
    uint32_t func_cap;

    uint64_t isa;           // of the functions that wf_opt_ssa_finalize adds
    bool globals_in_object; // only function additions use the pools. The module needs WfEngine's object (#6596).
};

// ---------------------------------------------------------------------------
// 5. Sound 2-Tier Iterative Homes / SSA Builder (#5601)
// ---------------------------------------------------------------------------

// The variable's own declaration defined it before anything read it, and no label stands in its scope behind that. So the
// definition dominates every read, and if it is the only one, the variable is that value in every block.
#define BUSTER_WF_SSA_VAR_DECLARED 4u

typedef struct WfOptSsaVar WfOptSsaVar;
struct WfOptSsaVar
{
    uint8_t ir_ty;
    uint8_t is_stack_homed;
    uint8_t read_flags; // bit 0 = has_cross_bb_read, bit 1 = read_before_def_bb0, bit 2 = BUSTER_WF_SSA_VAR_DECLARED
    uint8_t def_count;  // saturated at 2 (0 = undef, 1 = single-def, 2 = multi-def)
    union
    {
        uint32_t alloca_inst; // is_stack_homed != 0
        uint32_t last_def_bb; // is_stack_homed == 0
    };
    union
    {
        uint32_t alloca_off;  // is_stack_homed != 0
        uint32_t shared_ridx; // is_stack_homed == 0
    };
    union
    {
        uint32_t align;        // is_stack_homed != 0
        uint32_t last_def_val; // is_stack_homed == 0
    };
    uint32_t cur_bb_gen;
    uint32_t cur_bb_val;
    uint32_t last_write_epoch;
    uint32_t last_write_ev;
};
_Static_assert(sizeof(WfOptSsaVar) == 32u, "WfOptSsaVar must be 32 bytes");

typedef struct WfOptSsaWriteRec WfOptSsaWriteRec;
struct WfOptSsaWriteRec
{
    uint32_t bb;
    uint32_t var_id;
    uint32_t val_inst;
    uint32_t next_in_bb;
};

// Clients that need a variable after finalization ask for its home
// number here. The result remains UINT32_MAX for a plain SSA value.
typedef struct WfOptHomeRequest WfOptHomeRequest;
struct WfOptHomeRequest
{
    WfOptHomeRequest* next;
    uint32_t* result;
    uint32_t var;
};

typedef struct WfOptSsaBuilder WfOptSsaBuilder;
struct WfOptSsaBuilder
{
    WfOptIrArena scratch;
    WfOptIrArena fallback_scratch;
    WfOptModule* direct_mod;
    WfOptInst* slab_draft_inst;
    WfOptInstAux* slab_draft_aux;

    WfOptSsaVar* vars;
    uint32_t var_count;
    uint32_t var_cap;
    WfOptHomeRequest* home_requests;

    // SoA draft instructions (direct-emitted into mod->insts_buf/aux_buf when bound!).
    WfOptInst* draft_inst;
    WfOptInstAux* draft_aux;
    uint32_t* draft_next;
    uint32_t draft_count;
    uint32_t draft_cap;

    uint32_t* bb_head;
    uint32_t* bb_tail;
    uint32_t* bb_count;
    uint32_t* bb_flags;
    uint8_t* bb_contig;
    uint8_t* bb_direct_phi_cnt;
    uint32_t* bb_write_head;
    uint32_t* emit_order;
    uint32_t emit_order_cnt;
    uint32_t block_count;
    uint32_t block_cap;

    uint8_t* ssa_read_ty;
    uint8_t* ssa_read_escaped;
    uint32_t* ssa_read_var;
    uint32_t* ssa_read_bb;
    uint32_t ssa_read_count;
    uint32_t ssa_read_cap;
    uint32_t first_ssa_read_inst;

    WfOptSsaWriteRec* writes;
    uint32_t write_count;
    uint32_t write_cap;

    uint32_t* call_args;
    uint32_t call_arg_count;
    uint32_t call_arg_cap;

    WfOptSwitchCase* switch_cases;
    uint32_t switch_case_count;
    uint32_t switch_case_cap;

    WfOptIndTarget* ind_targets;
    uint32_t ind_target_count;
    uint32_t ind_target_cap;

    WfOptConst128* const_pool;
    uint32_t const_pool_count;
    uint32_t const_pool_cap;

    uint32_t cur_bb;
    uint32_t cur_bb_head;
    uint32_t cur_bb_epoch;
    uint32_t last_emit_bb;
    uint32_t bb0_param_count;
    uint32_t call_site_count;
    uint32_t total_direct_phis;
    uint32_t direct_phi_bb_cnt;
    uint32_t direct_phi_bbs[64];
    uint32_t late_alloca_id;
    uint32_t late_objects; // how many rows behind that one are left for objects of their own
    uint32_t late_frame_size;
    uint16_t late_frame_align;
    bool direct_active;
    bool all_bb_contig;
    bool all_contig_in_order;
    bool cur_bb_contig;
    bool writes_monotonic;
    bool has_ind_br;
    bool has_addr_bb;
    bool has_goto;
    bool has_expr_bb_switch;
    bool any_ssa_read_escaped;
    bool dedup_reads;
    bool dedup_default;

    // Reusable L1/L2-hot draft slab inside scratch (avoids 20 arena allocs + cold pages per function!).
    size_t slab_end_used;
    uint32_t slab_block_cap;
    uint32_t slab_draft_cap;
    uint32_t slab_var_cap;

    uint32_t spare_bbs[8]; // blocks that wf_opt_ssa_go_back emptied, for the next ones that are needed
    uint32_t spare_bb_cnt;
    uint32_t first_label_reloc; // first relocation to one of this function's blocks, or UINT32_MAX

    uint8_t promo_flags;
    uint8_t late_sub_count;
    uint8_t small_scal_count;
    uint8_t addr_scal_count;
    uint16_t promo_cost_adj;
    uint16_t unaddressed_small_scalars;
    uint16_t addr_taken_small_scalars;
    // Lazily allocated 192-u32 scratch buffer ([0..63] offsets, [64..127] sizes, [128..191] var_ids) when >= 2 late allocas exist.
    uint32_t* late_sub;
    uint32_t late_sub0_vid;
    // Standalone (non-late) live unaddressed <=16B scalar locals (swap-removed on clear; 129u = overflow).
    uint16_t small_scal_vids[128];
    // Standalone (non-late) live addr-taken <=16B scalar locals for tok_count <= 512 (swap-removed on re-arm; 65u = overflow).
    uint16_t addr_scal_vids[64];
};

#define BUSTER_WF_SSA_PF_SMALL_ALLOCA      1u
#define BUSTER_WF_SSA_PF_HAS_AGG_OPS       8u
#define BUSTER_WF_SSA_PF_LATE_SUB_OVERFLOW 32u
#define BUSTER_WF_SSA_PF_SMALL_UNION       64u
#define BUSTER_WF_SSA_PF_HAS_COST_ADJ      128u
#define BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL 8u
#define BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL  16u
#define BUSTER_WF_SSA_VAR_REARMED_SMALL     32u

// ---------------------------------------------------------------------------
// 6. Verifier & Interpreter Result Structures (#5524 Opt-3.1 & Opt-3.2)
// ---------------------------------------------------------------------------

enum WfOptVerifyErr
{
    WF_VERIFY_OK = 0,
    WF_VERIFY_ERR_EMPTY_FUNC = 1,
    WF_VERIFY_ERR_ENTRY_HAS_PREDS = 2,
    WF_VERIFY_ERR_BLOCK_RANGE = 3,
    WF_VERIFY_ERR_PHI_PLACEMENT = 4,
    WF_VERIFY_ERR_TERMINATOR = 5,
    WF_VERIFY_ERR_PARAM_PLACEMENT = 6,
    WF_VERIFY_ERR_CFG_EDGE = 7,
    WF_VERIFY_ERR_EDGE_ORDINAL = 8,
    WF_VERIFY_ERR_PHI_ARITY = 9,
    WF_VERIFY_ERR_OPERAND_RANGE = 10,
    WF_VERIFY_ERR_DOMINANCE = 11,
    WF_VERIFY_ERR_PHI_DOMINANCE = 12,
    WF_VERIFY_ERR_TYPE_MISMATCH = 13,
    WF_VERIFY_ERR_FLAGS = 14,
    WF_VERIFY_ERR_ATOMIC_ORDER = 15,
    WF_VERIFY_ERR_FAKE_ACYCLIC = 16,
    WF_VERIFY_ERR_LOOP_COUNT = 17,
    WF_VERIFY_ERR_FAKE_LEAF = 18,
    WF_VERIFY_ERR_INVALID_OP = 19,
    WF_VERIFY_ERR_SYMBOL = 20,
    WF_VERIFY_ERR_OOM = 21,
    WF_VERIFY_ERR_CALL_SIGNATURE = 22,
    WF_VERIFY_ERR_FEATURES = 23, // the function's target lacks what it takes
    WF_VERIFY_ERR_SCATTER_PAIR = 24, // a vec.mask or a vec.scatter without the other
};

typedef struct WfOptVerifyResult WfOptVerifyResult;
struct WfOptVerifyResult
{
    bool ok;
    uint8_t err;
    uint16_t pad0;
    uint32_t func_idx;
    uint32_t bb_idx;
    uint32_t inst_idx;
    char msg[256];
};

enum WfOptInterpErr
{
    WF_INTERP_OK = 0,
    WF_INTERP_ERR_NO_ENTRY = 1,
    WF_INTERP_ERR_STEP_LIMIT = 2,
    WF_INTERP_ERR_CALL_DEPTH = 3,
    WF_INTERP_ERR_DIV_ZERO = 4,
    WF_INTERP_ERR_SIGNED_OVERFLOW = 5,
    WF_INTERP_ERR_NULL_DEREF = 6,
    WF_INTERP_ERR_OOB = 7,
    WF_INTERP_ERR_GUARD_PAGE = 8,
    WF_INTERP_ERR_UNALIGNED = 9,
    WF_INTERP_ERR_UAF = 10,
    WF_INTERP_ERR_RO_WRITE = 11,
    WF_INTERP_ERR_UNALLOWED_EXTERN = 12,
    WF_INTERP_ERR_BAD_FN_PTR = 13,
    WF_INTERP_ERR_BAD_BLOCKADDR = 14,
    WF_INTERP_ERR_UNREACHABLE = 15,
    WF_INTERP_ERR_ABORT = 16,
    WF_INTERP_ERR_BAD_VA = 17,
    WF_INTERP_ERR_BAD_FILE = 18,
    WF_INTERP_ERR_UNDEF_USE = 19,
    WF_INTERP_ERR_OOM = 20,
    WF_INTERP_ERR_INVALID_IR = 21,
    WF_INTERP_ERR_NSW_OVERFLOW = 22,
    WF_INTERP_ERR_NUW_OVERFLOW = 23,
    WF_INTERP_ERR_EXACT_LOSS = 24,
    WF_INTERP_ERR_CALL_SIGNATURE = 25,
    WF_INTERP_ERR_SHIFT_COUNT = 26,
};

enum WfOptTraceKind
{
    WF_TRACE_VOLATILE_LOAD = 1,
    WF_TRACE_VOLATILE_STORE = 2,
    WF_TRACE_ATOMIC_LOAD = 3,
    WF_TRACE_ATOMIC_STORE = 4,
    WF_TRACE_ATOMIC_RMW = 5,
    WF_TRACE_ATOMIC_CAS = 6,
    WF_TRACE_FENCE = 7,
    WF_TRACE_EXTERN_CALL = 8,
    WF_TRACE_SYSCALL = 9,
};

typedef struct WfOptTraceEvent WfOptTraceEvent;
struct WfOptTraceEvent
{
    uint8_t kind;
    uint8_t mem_order;
    uint16_t size_or_subop;
    uint32_t sym_id;
    uint64_t addr;
    uint64_t val0;
    uint64_t val1;
};

typedef struct WfOptInterpResult WfOptInterpResult;
struct WfOptInterpResult
{
    bool ok;
    bool exited;
    uint8_t err;
    uint8_t pad0;
    int32_t exit_code;
    uint64_t ret_u64;
    uint64_t ret_hi64;
    double ret_f64;
    uint8_t ret_vec[64]; // a vector of more than 16 bytes, or zeros
    uint64_t steps;
    uint32_t stdout_len;
    uint32_t stderr_len;
    uint32_t trace_count;
    char* stdout_buf;
    char* stderr_buf;
    WfOptTraceEvent* trace;
    char msg[256];
};
