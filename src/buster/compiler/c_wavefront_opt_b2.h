// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 bake-off shared formats (#5520, #5523 Opt-2.3):
//   - Virtual Zen 5 machine op (WfOptMop, 32 B AoS & SoA columns) for K-Match.
//   - Physical allocated machine op (WfOptPhysMop, 16 B) + WFMOP1 binary dump for #5525 B4.
//   - Cold allocation certificate side-record (WfOptPhysCert, 16 B) for independent verification.
//   - Native SoA IR container (WfOptSoAModule / WfOptSoAFunc, 64 B padded columns) for Arm B.
//   - Shared K-LiveDCE / K-Match / K-RA output container & loop-depth-weighted quality stats.
// Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-wf-cc).
#pragma once

#include <buster/compiler/c_wavefront_opt_ir.c>

#define BUSTER_WF_MOP_BIN_MAGIC0 UINT32_C(0x4F4D4657) // "WFMO"
#define BUSTER_WF_MOP_BIN_MAGIC1 UINT32_C(0x31504F4D) // "MOP1"
#define BUSTER_WF_MOP_BIN_VERSION 1u

#define BUSTER_WF_B2_REG_NONE UINT8_C(0xFF)
#define BUSTER_WF_B2_SLOT_NONE UINT16_C(0xFFFF)

// Physical register numbering (unified 0..39 space):
//   0..15  : GPR  (rax=0, rcx=1, rdx=2, rbx=3, rsp=4[res], rbp=5[res], rsi=6, rdi=7, r8=8..r15=15)
//   16..31 : XMM/YMM/ZMM (xmm0=16..xmm15=31)
//   32..39 : Opmask (k0=32[res], k1=33..k7=39)
#define BUSTER_WF_B2_GPR_RAX 0u
#define BUSTER_WF_B2_GPR_RCX 1u
#define BUSTER_WF_B2_GPR_RDX 2u
#define BUSTER_WF_B2_GPR_RBX 3u
#define BUSTER_WF_B2_GPR_RSP 4u
#define BUSTER_WF_B2_GPR_RBP 5u
#define BUSTER_WF_B2_GPR_RSI 6u
#define BUSTER_WF_B2_GPR_RDI 7u
#define BUSTER_WF_B2_GPR_R8 8u
#define BUSTER_WF_B2_GPR_R9 9u
#define BUSTER_WF_B2_GPR_R10 10u
#define BUSTER_WF_B2_GPR_R11 11u
#define BUSTER_WF_B2_GPR_R12 12u
#define BUSTER_WF_B2_GPR_R13 13u
#define BUSTER_WF_B2_GPR_R14 14u
#define BUSTER_WF_B2_GPR_R15 15u

#define BUSTER_WF_B2_XMM_BASE 16u
#define BUSTER_WF_B2_KMASK_BASE 32u
#define BUSTER_WF_B2_PHYS_REG_COUNT 40u

// Allocatable masks inside each 16-lane register class (rsp=4 & rbp=5 reserved per #5520/#5525).
#define BUSTER_WF_B2_GPR_ALLOC_MASK UINT16_C(0xFFCF)
#define BUSTER_WF_B2_GPR_CALLER_MASK UINT16_C(0x0FC7) // rax,rcx,rdx,rsi,rdi,r8,r9,r10,r11
#define BUSTER_WF_B2_GPR_CALLEE_MASK UINT16_C(0xF008) // rbx,r12,r13,r14,r15
#define BUSTER_WF_B2_XMM_ALLOC_MASK UINT16_C(0xFFFF)  // xmm0..xmm15 (all caller-saved in SysV ABI)
#define BUSTER_WF_B2_K_ALLOC_MASK UINT16_C(0x00FE)    // k1..k7 (k0 reserved)

enum WfOptRegClass
{
    WF_B2_RC_NONE = 0,
    WF_B2_RC_GPR = 1,
    WF_B2_RC_XMM = 2,
    WF_B2_RC_K = 3,
};

static inline uint8_t wf_b2_type_rclass(uint8_t ty)
{
    static const uint8_t tbl[32] = {
        [WF_IR_TY_VOID] = WF_B2_RC_NONE, [WF_IR_TY_I1] = WF_B2_RC_GPR,    [WF_IR_TY_I8] = WF_B2_RC_GPR,
        [WF_IR_TY_I16] = WF_B2_RC_GPR,   [WF_IR_TY_I32] = WF_B2_RC_GPR,   [WF_IR_TY_I64] = WF_B2_RC_GPR,
        [WF_IR_TY_I128] = WF_B2_RC_XMM,  [WF_IR_TY_PTR] = WF_B2_RC_GPR,   [WF_IR_TY_F32] = WF_B2_RC_XMM,
        [WF_IR_TY_F64] = WF_B2_RC_XMM,   [WF_IR_TY_F80] = WF_B2_RC_XMM,   [WF_IR_TY_V128] = WF_B2_RC_XMM,
        [WF_IR_TY_V256] = WF_B2_RC_XMM,  [WF_IR_TY_V512] = WF_B2_RC_XMM,  [WF_IR_TY_K8] = WF_B2_RC_K,
        [WF_IR_TY_K16] = WF_B2_RC_K,     [WF_IR_TY_K32] = WF_B2_RC_K,     [WF_IR_TY_K64] = WF_B2_RC_K,
        [WF_IR_TY_AGG] = WF_B2_RC_GPR,
    };
    return tbl[ty & 31u];
}

static inline uint8_t wf_b2_type_width(uint8_t ty)
{
    static const uint8_t tbl[32] = {
        [WF_IR_TY_VOID] = 0u,  [WF_IR_TY_I1] = 1u,    [WF_IR_TY_I8] = 1u,    [WF_IR_TY_I16] = 2u,
        [WF_IR_TY_I32] = 4u,   [WF_IR_TY_I64] = 8u,   [WF_IR_TY_I128] = 16u, [WF_IR_TY_PTR] = 8u,
        [WF_IR_TY_F32] = 4u,   [WF_IR_TY_F64] = 8u,   [WF_IR_TY_F80] = 16u,  [WF_IR_TY_V128] = 16u,
        [WF_IR_TY_V256] = 32u, [WF_IR_TY_V512] = 64u, [WF_IR_TY_K8] = 1u,    [WF_IR_TY_K16] = 2u,
        [WF_IR_TY_K32] = 4u,   [WF_IR_TY_K64] = 8u,   [WF_IR_TY_AGG] = 8u,
    };
    return tbl[ty & 31u];
}

static inline uint8_t wf_b2_reg_rclass(uint8_t preg)
{
    uint8_t rc = WF_B2_RC_NONE;
    if (preg < 16u)
    {
        rc = WF_B2_RC_GPR;
    }
    else if (preg < 32u)
    {
        rc = WF_B2_RC_XMM;
    }
    else if (preg < 40u)
    {
        rc = WF_B2_RC_K;
    }
    return rc;
}

static inline uint8_t wf_b2_reg_lane(uint8_t preg)
{
    uint8_t lane = 0u;
    if (preg < 16u)
    {
        lane = preg;
    }
    else if (preg < 32u)
    {
        lane = (uint8_t)(preg - 16u);
    }
    else if (preg < 40u)
    {
        lane = (uint8_t)(preg - 32u);
    }
    return lane;
}

static inline uint8_t wf_b2_make_reg(uint8_t rc, uint8_t lane)
{
    uint8_t preg = BUSTER_WF_B2_REG_NONE;
    if (rc == WF_B2_RC_GPR)
    {
        preg = lane;
    }
    else if (rc == WF_B2_RC_XMM)
    {
        preg = (uint8_t)(16u + lane);
    }
    else if (rc == WF_B2_RC_K)
    {
        preg = (uint8_t)(32u + lane);
    }
    return preg;
}

// ---------------------------------------------------------------------------
// 1. Machine Opcodes (Shared across K-Match Virtual MOP & K-RA Physical MOP)
// ---------------------------------------------------------------------------

enum WfOptMopOp
{
    WF_MOP2_NOP = 0,

    // Materialization & moves
    WF_MOP2_MOV_RR = 1,      // dst = src0
    WF_MOP2_MOV_RI32 = 2,    // dst = sext/zext(imm32)
    WF_MOP2_MOV_RI64 = 3,    // dst = imm64 (disp=lo32, imm32=hi32 in PhysMop; aux_id in VirtMop)
    WF_MOP2_MOV_FCONST = 4,  // xmm dst = fp const
    WF_MOP2_LEA_RIP = 5,     // dst = [rip + sym + disp]
    WF_MOP2_LEA_FRAME = 6,   // dst = [rbp - disp] (static alloca)
    WF_MOP2_LEA_SIB = 7,     // dst = [src0 + src1*scale + disp] (3-op non-destructive LEA)
    WF_MOP2_MOV_UNDEF = 8,   // undef placeholder (0 bytes emitted; defines value for cert)
    WF_MOP2_XCHG_RR = 9,     // swap(dst, src0) for parallel-copy cycle breaking

    // Spill / reload / frame / ABI moves (emitted by K-RA or K-Match ABI lowering)
    WF_MOP2_SPILL_STORE = 10, // [rbp - disp] = src0
    WF_MOP2_RELOAD_LOAD = 11, // dst = [rbp - disp]
    WF_MOP2_ARG_MOV = 12,     // move arg into ABI reg (cc = abi_reg)
    WF_MOP2_STK_ARG = 13,     // store stack arg [rsp + disp] = src0
    WF_MOP2_PARAM_IN = 14,    // define entry param from ABI reg or [rbp + disp]
    WF_MOP2_ALL_DYN = 15,     // dynamic alloca: sub rsp, src0; dst = rsp

    // Integer ALU (RR, RI, RM folded-load, RMW memory)
    WF_MOP2_ADD_RR = 16,
    WF_MOP2_ADD_RI = 17,
    WF_MOP2_ADD_RM = 18,
    WF_MOP2_SUB_RR = 19,
    WF_MOP2_SUB_RI = 20,
    WF_MOP2_SUB_RM = 21,
    WF_MOP2_MUL_RR = 22,
    WF_MOP2_MUL_RI = 23,
    WF_MOP2_MUL_RM = 24,
    WF_MOP2_AND_RR = 25,
    WF_MOP2_AND_RI = 26,
    WF_MOP2_AND_RM = 27,
    WF_MOP2_OR_RR = 28,
    WF_MOP2_OR_RI = 29,
    WF_MOP2_OR_RM = 30,
    WF_MOP2_XOR_RR = 31,
    WF_MOP2_XOR_RI = 32,
    WF_MOP2_XOR_RM = 33,

    // Zen 5 BMI1 / BMI2 / unary / shifts / div-rem
    WF_MOP2_SHLX = 34,   // 3-op BMI2: dst = src0 << src1 (no rcx!)
    WF_MOP2_SHRX = 35,   // 3-op BMI2: dst = src0 >>u src1
    WF_MOP2_SARX = 36,   // 3-op BMI2: dst = src0 >>s src1
    WF_MOP2_SHL_RI = 37, // dst = src0 << imm
    WF_MOP2_SHR_RI = 38, // dst = src0 >>u imm
    WF_MOP2_SAR_RI = 39, // dst = src0 >>s imm
    WF_MOP2_ANDN = 40,   // BMI1: dst = ~src0 & src1
    WF_MOP2_BLSR = 41,   // BMI1: dst = src0 & (src0 - 1)
    WF_MOP2_BLSI = 42,   // BMI1: dst = src0 & -src0
    WF_MOP2_NEG = 43,
    WF_MOP2_NOT = 44,
    WF_MOP2_IDIV = 45, // fixed rax/rdx: quo in rax
    WF_MOP2_UDIV = 46, // fixed rax/rdx: quo in rax
    WF_MOP2_IREM = 47, // fixed rax/rdx: rem in rdx
    WF_MOP2_UREM = 48, // fixed rax/rdx: rem in rdx
    WF_MOP2_RMW_ADD = 49,
    WF_MOP2_RMW_SUB = 50,
    WF_MOP2_RMW_AND = 51,
    WF_MOP2_RMW_OR = 52,
    WF_MOP2_RMW_XOR = 53,

    // Integer / FP comparisons, setcc & cmov
    WF_MOP2_CMP_RR = 54,
    WF_MOP2_CMP_RI = 55,
    WF_MOP2_CMP_RM = 56,
    WF_MOP2_TEST_RR = 57,
    WF_MOP2_TEST_RI = 58,
    WF_MOP2_UCOMIS_RR = 59,
    WF_MOP2_UCOMIS_RM = 60,
    WF_MOP2_SETCC = 61,
    WF_MOP2_CMOVCC = 62,

    // Conversions & casts
    WF_MOP2_TRUNC = 63,
    WF_MOP2_ZEXT_RR = 64,
    WF_MOP2_ZEXT_RM = 65,
    WF_MOP2_SEXT_RR = 66,
    WF_MOP2_SEXT_RM = 67,
    WF_MOP2_FPTRUNC = 68,
    WF_MOP2_FPEXT_RR = 69,
    WF_MOP2_FPEXT_RM = 70,
    WF_MOP2_SITOFP_RR = 71,
    WF_MOP2_SITOFP_RM = 72,
    WF_MOP2_UITOFP = 73,
    WF_MOP2_FPTOSI = 74,
    WF_MOP2_FPTOUI = 75,
    WF_MOP2_BITCAST = 76,
    WF_MOP2_I128_MAKE = 77,
    WF_MOP2_I128_LO = 78,
    WF_MOP2_I128_HI = 79,

    // Floating-point & vector ops
    WF_MOP2_FADD_RR = 80,
    WF_MOP2_FADD_RM = 81,
    WF_MOP2_FSUB_RR = 82,
    WF_MOP2_FSUB_RM = 83,
    WF_MOP2_FMUL_RR = 84,
    WF_MOP2_FMUL_RM = 85,
    WF_MOP2_FDIV_RR = 86,
    WF_MOP2_FDIV_RM = 87,
    WF_MOP2_FNEG = 88,
    WF_MOP2_FMA = 89,
    WF_MOP2_VLOAD_PAGE = 90,
    WF_MOP2_VBROADCAST = 91,
    WF_MOP2_VEXTRACT = 92,
    WF_MOP2_VINSERT = 93,

    // Memory, aggregates, atomics & sync
    WF_MOP2_LOAD = 94,      // dst = [src0 + src1*scale + disp] (or [rip+sym] / [rbp-off])
    WF_MOP2_STORE = 95,     // [src0 + src1*scale + disp] = src2 (or imm)
    WF_MOP2_STORE_MI = 96,  // [src0 + src1*scale + disp] = imm32
    WF_MOP2_MEMCPY = 97,
    WF_MOP2_MEMMOVE = 98,
    WF_MOP2_MEMSET = 99,
    WF_MOP2_AGG_LOAD = 100,
    WF_MOP2_AGG_STORE = 101,
    WF_MOP2_ATOMIC_LOAD = 102,
    WF_MOP2_ATOMIC_STORE = 103,
    WF_MOP2_ATOMIC_RMW = 104,
    WF_MOP2_ATOMIC_CAS = 105, // fixed rax expected/result
    WF_MOP2_FENCE = 106,

    // Calls, inline asm, variadics
    WF_MOP2_CALL_REL = 107,
    WF_MOP2_CALL_IND = 108,
    WF_MOP2_INLINE_ASM = 109,
    WF_MOP2_VA_START = 110,
    WF_MOP2_VA_ARG = 111,
    WF_MOP2_VA_COPY = 112,
    WF_MOP2_VA_END = 113,

    // Control flow
    WF_MOP2_JMP = 114,
    WF_MOP2_JCC = 115,
    WF_MOP2_JMP_TABLE = 116,
    WF_MOP2_JMP_IND = 117,
    WF_MOP2_RET = 118,
    WF_MOP2_UD2 = 119,

    WF_MOP2_OP_COUNT = 120,
};

// Virtual WfOptMop flags (uint8_t) — low 4 bits match BUSTER_WF_PMOP_F_* 1:1 so pm.flags = (mfl & 0x0Fu)!
#define BUSTER_WF_VMOP_F_HAS_IMM UINT8_C(0x01)       // has folded imm32/imm64
#define BUSTER_WF_VMOP_F_HAS_MEM UINT8_C(0x02)       // has memory operand (base/index/disp/rip/frame)
#define BUSTER_WF_VMOP_F_MEM_RIP UINT8_C(0x04)       // memory operand is RIP-relative (sym_id in aux)
#define BUSTER_WF_VMOP_F_MEM_FRAME UINT8_C(0x08)     // memory operand is [rbp - disp]
#define BUSTER_WF_VMOP_F_TWO_ADDR UINT8_C(0x10)      // x86-64 2-address destructive dst==src0
#define BUSTER_WF_VMOP_F_COMMUT UINT8_C(0x20)        // src0/src1 swappable for 2-addr reuse
#define BUSTER_WF_VMOP_F_SPILL_FOLD UINT8_C(0x40)    // K-RA may fold spilled src into [rbp - slot]
#define BUSTER_WF_VMOP_F_SIDE_EFFECT UINT8_C(0x80)   // volatile / atomic / call / store / term / trap

// Physical WfOptPhysMop flags (uint8_t)
#define BUSTER_WF_PMOP_F_HAS_IMM UINT8_C(0x01)
#define BUSTER_WF_PMOP_F_HAS_MEM UINT8_C(0x02)
#define BUSTER_WF_PMOP_F_MEM_RIP UINT8_C(0x04)
#define BUSTER_WF_PMOP_F_MEM_FRAME UINT8_C(0x08)
#define BUSTER_WF_PMOP_F_SPILL_STORE UINT8_C(0x10)
#define BUSTER_WF_PMOP_F_RELOAD_LOAD UINT8_C(0x20)
#define BUSTER_WF_PMOP_F_FOLDED_SPILL UINT8_C(0x40)
#define BUSTER_WF_PMOP_F_EDGE_MOVE UINT8_C(0x80)
#define BUSTER_WF_PMOP_F_COPY_MASK UINT8_C(0x0F)

// Packed cc_scale byte: low 4 bits = x86 cc (0..15), bits 4..5 = SIB scale (0..3 -> 1,2,4,8), bit 6 = imm8 short form
static inline uint8_t wf_b2_pack_cc_scale(uint8_t cc, uint8_t scale_shift, bool imm8_short)
{
    return (uint8_t)((cc & 0x0Fu) | ((scale_shift & 3u) << 4) | (imm8_short ? 0x40u : 0u));
}

static inline uint8_t wf_b2_unpack_cc(uint8_t cs)
{
    return (uint8_t)(cs & 0x0Fu);
}

static inline uint8_t wf_b2_unpack_scale(uint8_t cs)
{
    return (uint8_t)((cs >> 4) & 3u);
}

// ---------------------------------------------------------------------------
// 2. Virtual MOP (32 B AoS) & Physical MOP (16 B) + Certificate (16 B)
// ---------------------------------------------------------------------------

typedef struct WfOptMop WfOptMop;
struct WfOptMop
{
    uint8_t op;
    uint8_t width;
    uint8_t cc_scale;
    uint8_t flags;
    uint32_t ir_id;
    uint32_t v_dst;
    uint32_t v_src0;
    uint32_t v_src1;
    uint32_t v_src2;
    int32_t disp;
    uint32_t aux; // imm32/sym_id/folded_ir_id/hi32/bb_target
};
_Static_assert(sizeof(WfOptMop) == 32u, "WfOptMop must be 32 bytes");

typedef struct WfOptPhysMop WfOptPhysMop;
struct WfOptPhysMop
{
    uint8_t op;
    uint8_t width;
    uint8_t cc_scale;
    uint8_t flags;
    uint8_t dst_reg;
    uint8_t src0_reg;
    uint8_t src1_reg;
    uint8_t idx_reg;
    int32_t disp;
    int32_t imm32;
};
_Static_assert(sizeof(WfOptPhysMop) == 16u, "WfOptPhysMop must be 16 bytes");

// Certificate metadata (populated only during --verify; PhysMop stream is bit-identical with or without it).
enum WfOptCertKind
{
    WF_CERT_NORMAL = 0,
    WF_CERT_SPILL_STORE = 1,
    WF_CERT_RELOAD_LOAD = 2,
    WF_CERT_COPY_RR = 3,
    WF_CERT_XCHG_RR = 4,
    WF_CERT_REMAT = 5,
    WF_CERT_TWO_ADDR = 6,
    WF_CERT_CALL = 7,
    WF_CERT_IDIV = 8,
    WF_CERT_CAS = 9,
    WF_CERT_PARAM = 10,
    WF_CERT_FOLDED_SPILL_SRC0 = 11,
    WF_CERT_FOLDED_SPILL_SRC1 = 12,
    WF_CERT_SCRATCH_SAVE = 13,
    WF_CERT_SCRATCH_RESTORE = 14,
};

typedef struct WfOptPhysCert WfOptPhysCert;
struct WfOptPhysCert
{
    uint32_t dst_val;
    uint32_t src0_val;
    uint32_t src1_val;
    uint16_t slot;
    uint8_t kind;
    uint8_t extra_reg; // for src2 or scratch reg
};
_Static_assert(sizeof(WfOptPhysCert) == 16u, "WfOptPhysCert must be 16 bytes");

// ---------------------------------------------------------------------------
// 3. Native Columnar SoA IR Representation for Arm B (64-element padded)
// ---------------------------------------------------------------------------

typedef struct WfOptSoAFunc WfOptSoAFunc;
struct WfOptSoAFunc
{
    // Metadata mirrored from WfOptFunc (read-only CFG & aux tables)
    const WfOptFunc* base_fn;
    uint32_t inst_count;
    uint32_t inst_pad; // rounded up to multiple of 64 for tail-free AVX-512 loads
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
// 4. Per-Function B2 Output State (Shared Verification & Quality Interface)
// ---------------------------------------------------------------------------

typedef struct WfOptB2EntryLoc WfOptB2EntryLoc;
struct WfOptB2EntryLoc
{
    uint32_t val;
    uint8_t reg;  // 0..39 or REG_NONE
    uint8_t pad0;
    uint16_t slot; // 0..S-1 or SLOT_NONE
};

typedef struct WfOptB2FuncOut WfOptB2FuncOut;
struct WfOptB2FuncOut
{
    uint32_t func_idx;
    uint32_t block_count;
    uint32_t inst_count;
    uint32_t rpo_count;

    // K-LiveDCE outputs
    uint64_t* live_bits;       // ceil(inst_count / 64) words (bit i == 1 iff IR inst i is live)
    uint32_t live_words;
    uint32_t live_inst_count;
    uint32_t* rpo_order;       // rpo_order[0..rpo_count)
    uint32_t* rpo_num;         // rpo_num[b] = RPO index or UINT32_MAX if unreachable
    uint32_t* loop_depth;      // exact natural-loop nesting depth per block b
    uint32_t* live_in_off;     // block b's live-in slice in live_in_vals[] (AoS Arm A)
    uint32_t* live_in_cnt;
    uint32_t* live_in_vals;
    uint32_t live_in_total;
    // Native bitset live-in representation (SoA Arm B): when live_in_use_bitset == true,
    // block b's live-in set is { live PHIs of b } U { live_in_xbb_val[x] : bit x set in live_in_bits[b*stride..] }.
    uint32_t* live_in_xbb_val;
    uint64_t* live_in_bits;
    uint32_t live_in_xbb_count;
    uint32_t live_in_stride_u64;
    bool live_in_use_bitset;

    // K-Match outputs (AoS view for uniform verification; Arm B also populates SoA columns internally)
    uint8_t* folded_away;      // 1 iff live IR inst i was legally folded into a consumer MOP
    uint32_t* bb_vmop_off;     // block b's virtual MOP slice
    uint32_t* bb_vmop_cnt;
    WfOptMop* vmops;
    uint32_t vmop_count;

    // K-RA outputs (16 B WfOptPhysMop per block + per CFG edge)
    uint32_t* bb_pmop_off;     // block b's allocated physical MOP slice
    uint32_t* bb_pmop_cnt;
    WfOptPhysMop* pmops;
    WfOptPhysCert* pcerts;     // NULL when !record_certs
    uint32_t pmop_count;

    uint32_t* edge_mop_off;    // edge e = blk->succ_off + s (0..fn->succ_count)
    uint32_t* edge_mop_cnt;
    WfOptPhysMop* edge_mops;
    WfOptPhysCert* edge_certs; // NULL when !record_certs
    uint32_t edge_mop_count;

    // Entry physical state for each reachable block b (populated when record_certs == true)
    uint32_t* bb_entry_off;
    uint32_t* bb_entry_cnt;
    WfOptB2EntryLoc* bb_entries;
    uint32_t bb_entry_total;

    uint32_t spill_slot_count;
    uint32_t frame_bytes;
    uint32_t static_alloca_bytes;
    uint16_t callee_saved_mask;
    uint16_t scratch_slot; // dedicated emergency swap slot when needed
};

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

typedef struct WfOptB2VerifyErr WfOptB2VerifyErr;
struct WfOptB2VerifyErr
{
    bool ok;
    uint32_t func_idx;
    uint32_t bb_idx;
    uint32_t item_idx;
    char stage[24];
    char msg[256];
};

// ---------------------------------------------------------------------------
// 5. Persistent Generation-Stamped Workspace (Zero Per-Function Malloc/Memset)
// ---------------------------------------------------------------------------

typedef struct WfOptB2Work WfOptB2Work;
struct WfOptB2Work
{
    WfOptIrArena arena;
    size_t persist_end; // arena offset after persistent generation-stamped arrays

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
// 6. Shared Pure Helpers (Bitset, Loop Weight, Opcode Properties, Remat)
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
             (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END) ||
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
        (op >= WF_IR_OP_CALL && op <= WF_IR_OP_VA_END))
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

static inline uint8_t wf_b2_fcmp_to_x86_cc(uint32_t pred)
{
    static const uint8_t tbl[WF_IR_FCMP_COUNT] = {
        [WF_IR_FCMP_OEQ] = 4u,  [WF_IR_FCMP_ONE] = 5u,  [WF_IR_FCMP_OLT] = 2u,  [WF_IR_FCMP_OLE] = 6u,
        [WF_IR_FCMP_OGT] = 7u,  [WF_IR_FCMP_OGE] = 3u,  [WF_IR_FCMP_ORD] = 11u, [WF_IR_FCMP_UNO] = 10u,
        [WF_IR_FCMP_UEQ] = 4u,  [WF_IR_FCMP_UNE] = 5u,  [WF_IR_FCMP_ULT] = 2u,  [WF_IR_FCMP_ULE] = 6u,
        [WF_IR_FCMP_UGT] = 7u,  [WF_IR_FCMP_UGE] = 3u,
    };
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
    static const uint8_t tbl[WF_IR_OP_COUNT] = {
        [WF_IR_OP_ADD] = 2u,        [WF_IR_OP_SUB] = 2u,       [WF_IR_OP_MUL] = 2u,
        [WF_IR_OP_SDIV] = 2u,       [WF_IR_OP_UDIV] = 2u,      [WF_IR_OP_SREM] = 2u,
        [WF_IR_OP_UREM] = 2u,       [WF_IR_OP_AND] = 2u,       [WF_IR_OP_OR] = 2u,
        [WF_IR_OP_XOR] = 2u,        [WF_IR_OP_SHL] = 2u,       [WF_IR_OP_LSHR] = 2u,
        [WF_IR_OP_ASHR] = 2u,       [WF_IR_OP_NEG] = 1u,       [WF_IR_OP_NOT] = 1u,
        [WF_IR_OP_I128_MAKE] = 2u,  [WF_IR_OP_I128_LO] = 1u,   [WF_IR_OP_I128_HI] = 1u,
        [WF_IR_OP_FADD] = 2u,       [WF_IR_OP_FSUB] = 2u,      [WF_IR_OP_FMUL] = 2u,
        [WF_IR_OP_FDIV] = 2u,       [WF_IR_OP_FNEG] = 1u,      [WF_IR_OP_FMA] = 3u,
        [WF_IR_OP_ICMP] = 2u,       [WF_IR_OP_FCMP] = 2u,      [WF_IR_OP_SELECT] = 3u,
        [WF_IR_OP_TRUNC] = 1u,      [WF_IR_OP_ZEXT] = 1u,      [WF_IR_OP_SEXT] = 1u,
        [WF_IR_OP_FPTRUNC] = 1u,    [WF_IR_OP_FPEXT] = 1u,     [WF_IR_OP_SITOFP] = 1u,
        [WF_IR_OP_UITOFP] = 1u,     [WF_IR_OP_FPTOSI] = 1u,    [WF_IR_OP_FPTOUI] = 1u,
        [WF_IR_OP_PTRTOINT] = 1u,   [WF_IR_OP_INTTOPTR] = 1u,  [WF_IR_OP_BITCAST] = 1u,
        [WF_IR_OP_PTRADD] = 2u,     [WF_IR_OP_LOAD] = 1u,      [WF_IR_OP_STORE] = 2u,
        [WF_IR_OP_MEMCPY] = 3u,     [WF_IR_OP_MEMMOVE] = 3u,   [WF_IR_OP_MEMSET] = 3u,
        [WF_IR_OP_AGG_LOAD] = 1u,   [WF_IR_OP_AGG_STORE] = 2u, [WF_IR_OP_ATOMIC_LOAD] = 1u,
        [WF_IR_OP_ATOMIC_STORE] = 2u, [WF_IR_OP_ATOMIC_RMW] = 2u, [WF_IR_OP_ATOMIC_CAS] = 3u,
        [WF_IR_OP_LOAD_ALIGNED_PAGE] = 3u, [WF_IR_OP_VBROADCAST] = 1u,
        [WF_IR_OP_VEXTRACT_LANE] = 1u, [WF_IR_OP_VINSERT_LANE] = 2u,
        [WF_IR_OP_VA_START] = 1u,   [WF_IR_OP_VA_ARG] = 1u,    [WF_IR_OP_VA_COPY] = 2u,
        [WF_IR_OP_VA_END] = 1u,     [WF_IR_OP_COND_BR] = 1u,   [WF_IR_OP_BR_TABLE] = 1u,
        [WF_IR_OP_INDIRECT_BR] = 1u,
    };
    return op < WF_IR_OP_COUNT ? tbl[op] : 0u;
}

// ---------------------------------------------------------------------------
// 7. WFMOP1 Binary Dump Header for #5525 (Opt-10 / B4 Machine Encoder Bake-Off)
// ---------------------------------------------------------------------------

typedef struct WfOptMopBinHdr WfOptMopBinHdr;
struct WfOptMopBinHdr
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t version;
    uint32_t crc32c;
    uint32_t func_count;
    uint32_t sym_count;
    uint32_t str_used;
    uint32_t total_blocks;
    uint32_t total_pmops;
    uint32_t total_edge_mops;
};

typedef struct WfOptMopBinFuncHdr WfOptMopBinFuncHdr;
struct WfOptMopBinFuncHdr
{
    uint32_t sym_id;
    uint32_t block_count;
    uint32_t succ_count;
    uint32_t pmop_count;
    uint32_t edge_mop_count;
    uint32_t spill_slot_count;
    uint32_t frame_bytes;
    uint32_t flags;
};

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
            const WfOptFunc* const fn = &mod->funcs[fi];
            WfOptSoAFunc* const sf = &out->funcs[fi];
            const uint32_t ni = fn->inst_count;
            const uint32_t np = (ni + 63u) & ~63u;
            const uint32_t alloc_n = np == 0u ? 64u : np;
            sf->base_fn = fn;
            sf->inst_count = ni;
            sf->inst_pad = alloc_n;
            sf->block_count = fn->block_count;
            sf->op = (uint8_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint8_t), 64u);
            sf->ty = (uint8_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint8_t), 64u);
            sf->flags = (uint16_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint16_t), 64u);
            sf->op0 = (uint32_t*)wf_opt_ir_arena_alloc(&out->arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
            sf->op1 = (uint32_t*)wf_opt_ir_arena_alloc(&out->arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
            sf->op2 = (uint32_t*)wf_opt_ir_arena_alloc(&out->arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
            sf->imm_u64 = (uint64_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint64_t), 64u);
            sf->alias_id = (uint32_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
            sf->meta = (uint32_t*)wf_opt_ir_arena_zalloc(&out->arena, (size_t)alloc_n * sizeof(uint32_t), 64u);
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
                for (uint32_t i = ni; i < alloc_n; i += 1u)
                {
                    sf->op0[i] = BUSTER_WF_IR_VAL_NONE;
                    sf->op1[i] = BUSTER_WF_IR_VAL_NONE;
                    sf->op2[i] = BUSTER_WF_IR_VAL_NONE;
                }
            }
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
