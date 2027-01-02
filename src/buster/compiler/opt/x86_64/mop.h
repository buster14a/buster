// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B2 data layouts (#5520, #5523 Opt-2.3), the only B2 header its producer and its checker share
// (#5834):
//   - Register numbers, classes and widths, and the machine opcodes with their flag and cc_scale encodings.
//   - Virtual Zen 5 machine op (WfOptMop, 32 B AoS & SoA columns) for K-Match.
//   - Physical allocated machine op (WfOptPhysMop, 16 B) + WFMOP1 binary dump.
//   - Cold allocation certificate side-record (WfOptPhysCert, 12 B) for independent verification.
//   - Per-function output container (WfOptB2FuncOut) and the checker's error record.
// Formats only: a rule that says what a right output is (a condition for a predicate, a slot's frame offset, a block
// order) belongs to the producer, and the checker states its own (compiler/opt/b2_verify.c). wf_gates' build gate
// checks the include graph.
// Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-cc).
#pragma once

#include <stdbool.h>
#include <buster/compiler/opt/ir.h>

#define BUSTER_WF_MOP_BIN_MAGIC0 UINT32_C(0x4F4D4657) // "WFMO"
#define BUSTER_WF_MOP_BIN_MAGIC1 UINT32_C(0x31504F4D) // "MOP1"
#define BUSTER_WF_MOP_BIN_VERSION 2u // in version 1 the operations 100 and 101 were an aggregate's load and store

#define BUSTER_WF_B2_REG_NONE UINT8_C(0xFF)
#define BUSTER_WF_B2_SLOT_NONE UINT16_C(0xFFFF)
// The bytes of locals, or of arguments on the stack, from which on a function isn't emitted: rbp reaches them with 32 bits.
#define BUSTER_WF_B2_FRAME_MOST UINT32_C(0x7FFF0000)

// OFF bytes of the frame and SIZE more, rounded up to ALIGN, a power of 2. The sum stops at BUSTER_WF_B2_FRAME_MOST.
static inline uint32_t wf_b2_frame_add(uint32_t off, uint32_t size, uint32_t align)
{
    const uint64_t end = ((uint64_t)off + size + align - 1u) & ~(uint64_t)(align - 1u);
    return end < BUSTER_WF_B2_FRAME_MOST ? (uint32_t)end : BUSTER_WF_B2_FRAME_MOST;
}

// Physical register numbering (unified 0..63 space):
//   0..15  : GPR  (rax=0, rcx=1, rdx=2, rbx=3, rsp=4[res], rbp=5[res], rsi=6, rdi=7, r8=8..r15=15)
//   16..31 : XMM/YMM/ZMM (xmm0=16..xmm15=31)
//   32..39 : Opmask (k0=32[res], k1=33..k7=39)
//   40..47 : no registers
//   48..63 : XMM/YMM/ZMM (xmm16=48..xmm31=63), for wide values, those of 32 and 64 bytes, in functions with AVX-512. Bit 4 is
//            set in every vector register's number.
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
#define BUSTER_WF_B2_KMASK_IN (BUSTER_WF_B2_KMASK_BASE + 7u) // k7: from a MASK_IN to the gather or scatter behind it, which clears it
#define BUSTER_WF_B2_XMM_HIGH_BASE 48u
#define BUSTER_WF_B2_PHYS_REG_COUNT 64u

// Allocatable masks inside each 16-lane register class (rsp=4 & rbp=5 reserved per #5520/#5525).
#define BUSTER_WF_B2_GPR_ALLOC_MASK UINT16_C(0xFFCF)
#define BUSTER_WF_B2_GPR_CALLER_MASK UINT16_C(0x0FC7) // rax,rcx,rdx,rsi,rdi,r8,r9,r10,r11
#define BUSTER_WF_B2_GPR_CALLEE_MASK UINT16_C(0xF008) // rbx,r12,r13,r14,r15
#define BUSTER_WF_B2_XMM_ALLOC_MASK UINT16_C(0xFFFF)  // xmm0..xmm15 and, for wide values, xmm16..xmm31 (all caller-saved in SysV ABI)
#define BUSTER_WF_B2_K_ALLOC_MASK UINT16_C(0x007E)    // k1..k6. k0 can't be an instruction's mask and only carries one on an edge; k7 is for gathers and scatters (#6125)

// The registers of CALLEE_MASK in the order that a prologue pushes them. .eh_frame describes a function by how many of them it pushes
// (wf_eh_frame_measure), so the prologue is -O0's byte for byte and pushes every one up to the last it needs.
static const uint8_t wf_b2_saved_gprs[5] = { BUSTER_WF_B2_GPR_RBX, BUSTER_WF_B2_GPR_R13, BUSTER_WF_B2_GPR_R14, BUSTER_WF_B2_GPR_R15, BUSTER_WF_B2_GPR_R12 };

// The most bytes between rbp and B2's frame: those five, to a multiple of 16. K-Emit takes them from every place in the frame.
#define BUSTER_WF_B2_PUSHED_MOST 48
_Static_assert(((sizeof(wf_b2_saved_gprs) * 8u + 15u) & ~(size_t)15u) == BUSTER_WF_B2_PUSHED_MOST, "the saved registers' bytes");

static inline uint32_t wf_b2_pushes(uint32_t callee_mask)
{
    uint32_t count = 0u;
    for (uint32_t k = 0u; k < 5u; k += 1u)
    {
        count = ((callee_mask >> wf_b2_saved_gprs[k]) & 1u) != 0u ? k + 1u : count;
    }
    return count;
}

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
    else if (preg < BUSTER_WF_B2_PHYS_REG_COUNT && (preg & 16u) != 0u)
    {
        rc = WF_B2_RC_XMM;
    }
    else if (preg >= 32u && preg < 40u)
    {
        rc = WF_B2_RC_K;
    }
    return rc;
}

// A register's number in its class: 0 to 15, 0 to 31 for a vector register, 0 to 7 for a mask; 0 for what is no register.
static inline uint8_t wf_b2_reg_lane(uint8_t preg)
{
    uint8_t lane = 0u;
    if (preg < 16u)
    {
        lane = preg;
    }
    else if (preg < BUSTER_WF_B2_PHYS_REG_COUNT && (preg & 16u) != 0u)
    {
        lane = (uint8_t)((preg & 15u) + (preg >= BUSTER_WF_B2_XMM_HIGH_BASE ? 16u : 0u));
    }
    else if (preg >= 32u && preg < 40u)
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
        preg = (uint8_t)(lane + (lane < 16u ? BUSTER_WF_B2_XMM_BASE : BUSTER_WF_B2_XMM_HIGH_BASE - 16u));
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
    WF_MOP2_MOV_RI32 = 2,    // dst = disp, extended with its sign to 64 bits; an __int128's upper 64 are 0, as RI64's are
    WF_MOP2_MOV_RI64 = 3,    // dst = imm64 (disp=lo32, imm32=hi32 in PhysMop; aux_id in VirtMop)
    WF_MOP2_MOV_FCONST = 4,  // xmm dst = fp const
    WF_MOP2_LEA_RIP = 5,     // dst = [rip + sym + disp], the symbol in imm32
    WF_MOP2_LEA_FRAME = 6,   // dst = [rbp - disp] (static alloca)
    WF_MOP2_LEA_SIB = 7,     // dst = [src0 + src1*scale + disp] (3-op non-destructive LEA)
    WF_MOP2_MOV_UNDEF = 8,   // undef placeholder (0 bytes emitted; defines value for cert)
    WF_MOP2_XCHG_RR = 9,     // swap(dst, src0) for parallel-copy cycle breaking

    // Spill / reload / frame / ABI moves (emitted by K-RA or K-Match ABI lowering)
    WF_MOP2_SPILL_STORE = 10, // [rbp - disp] = src0
    WF_MOP2_RELOAD_LOAD = 11, // dst = [rbp - disp]
    // A call's register argument: the register in cc_scale's low 5 bits takes the value in src0, a 1- or 2-byte one
    // extended to 32 bits, with its sign where cc_scale has BUSTER_WF_B2_ARG_SIGNED. With MEM_FRAME it takes the spill slot
    // [rbp + disp] or, without HAS_MEM, that address (rounded up to imm32 bytes when imm32 > 16, within imm32 - 16 slack
    // bytes); with HAS_IMM the constant disp (low half) : imm32; with MEM_RIP
    // the address of symbol imm32 or, without HAS_MEM, of block imm32; and nothing (undef) when there is none of these.
    // With imm32 BUSTER_WF_B2_ARG_AT, src0 is an aggregate's address, or the slot of one, whose width bytes at disp (or,
    // for a slot, at imm32 >> 8) it takes; with BUSTER_WF_B2_ARG_HALF, src0 is an __int128 in a vector register or slot.
    // The ones before a call are one parallel copy, and only the call follows them.
    WF_MOP2_ARG_MOV = 12,
    WF_MOP2_STK_ARG = 13,     // store stack arg [rsp + disp] = src0; COPY and MEMCPY with OUTGOING store an aggregate's
    WF_MOP2_PARAM_IN = 14,    // parameter imm32 into dst or, with MEM_FRAME, the slot, or an aggregate's copy, [rbp + disp];
                              // dst takes the address of an aggregate that was passed in memory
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
    WF_MOP2_SHLX = 34,   // 3-op BMI2: dst = src0 << src1 (no rcx!); cc_scale BUSTER_WF_B2_ROT_TW = rol (2-addr, imm or reg)
    WF_MOP2_SHRX = 35,   // 3-op BMI2: dst = src0 >>u src1; cc_scale BUSTER_WF_B2_ROT_TW = ror, _RORX = BMI2 rorx imm
    WF_MOP2_SARX = 36,   // 3-op BMI2: dst = src0 >>s src1
    WF_MOP2_SHL_RI = 37, // dst = src0 << imm
    WF_MOP2_SHR_RI = 38, // dst = src0 >>u imm
    WF_MOP2_SAR_RI = 39, // dst = src0 >>s imm
    WF_MOP2_ANDN = 40,   // BMI1: dst = ~src0 & src1
    WF_MOP2_BLSR = 41,   // BMI1: dst = src0 & (src0 - 1)
    WF_MOP2_BLSI = 42,   // BMI1: dst = src0 & -src0
    WF_MOP2_NEG = 43,
    WF_MOP2_NOT = 44,
    // With no destination, two RESULTs collect both outputs of the divide in parallel.
    WF_MOP2_IDIV = 45, // fixed rax/rdx: quo in rax
    WF_MOP2_UDIV = 46, // fixed rax/rdx: quo in rax
    // With BUSTER_WF_B2_HIGH_PRODUCT in cc_scale the last two are the upper half of a 64-bit product, which is in rdx as well.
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
    WF_MOP2_MEMCPY = 97,  // [src0] or, with MEM_FRAME, [rbp + disp] = [src1], idx bytes or, with HAS_IMM, imm32; clobbers
    WF_MOP2_MEMMOVE = 98, // what a call does, as the next two, ATOMIC_RMW, VA_START, VA_ARG, VA_COPY and WIDE do
    WF_MOP2_MEMSET = 99,
    WF_MOP2_HOME_MOV = 100, // virtual block-exit parallel home assignment (v_dst = home, v_src0 = value); lowered by K-RA
    WF_MOP2_MASK_IN = 101, // k7 = the mask src1, one in its spill slot, or with HAS_IMM the constant in disp and imm32, for the next gather or
                           // scatter. Reloads may stand between the two
    WF_MOP2_ATOMIC_LOAD = 102,
    WF_MOP2_ATOMIC_STORE = 103,
    WF_MOP2_ATOMIC_RMW = 104,
    WF_MOP2_ATOMIC_CAS = 105, // fixed rax expected/result
    WF_MOP2_FENCE = 106,

    // Calls, inline asm, variadics
    WF_MOP2_CALL_REL = 107, // cc_scale: 0, or 1 + the vector registers used when the callee may be variadic (al); and
                            // BUSTER_WF_B2_RESULT_* where the result comes in st(0) or two general registers; or
                            // BUSTER_WF_B2_CALL_KERNEL for the instruction syscall, which has no symbol
    WF_MOP2_CALL_IND = 108, // the same; the callee is in src0 or, with MEM_FRAME, in the spill slot [rbp + disp]
    WF_MOP2_INLINE_ASM = 109, // the instruction imm32 (enum WfOptX86) without operands, or none for 0
    WF_MOP2_VA_START = 110,
    WF_MOP2_VA_ARG = 111, // dst from the va_list at src0: a value, or with a class in cc_scale an aggregate's address, which
                          // may be that of the copy at [rbp + disp]
    WF_MOP2_VA_COPY = 112,
    WF_MOP2_VA_END = 113,

    // Control flow
    WF_MOP2_JMP = 114,
    WF_MOP2_JCC = 115,
    WF_MOP2_JMP_TABLE = 116, // a switch on src0, width bytes wide; dst and src1 are scratch registers, or none is free
    WF_MOP2_JMP_IND = 117,
    WF_MOP2_RET = 118, // src0, width bytes and extended like an ARG_MOV's, BUSTER_WF_B2_RESULT_* as for a call; or, with a
                       // class in disp, the aggregate of imm32 bytes at src0
    WF_MOP2_UD2 = 119,
    WF_MOP2_LEA_BLOCK = 120, // dst = the address of block imm32

    WF_MOP2_COPY = 121,     // imm32 bytes, at most BUSTER_WF_B2_SMALL_COPY, from [src1] to [src0] or, with MEM_FRAME, to
                            // [rbp + disp], through the scratch register dst: a vector one for 4 bytes or more
                            // A nonzero count in cc_scale[7:1] takes the source from [rbp + imm32]. Bit 0 is OUTGOING.
    WF_MOP2_FILL = 122,     // imm32 bytes at [src0] with byte disp, or with MEM_FRAME at [rbp + disp] with byte cc_scale
    WF_MOP2_WIDE = 123,     // an __int128 or long double operation: dst = src0 op src1 (and idx, for FMA), what in imm32
                            // (wf_b2_wide_pack)

    WF_MOP2_RESULT = 124,   // register cc_scale after a call or divide, or a call's aggregate of class cc_scale to [rbp + disp]

    WF_MOP2_X86 = 125,      // dst = the instruction imm32 (enum WfOptX86) of src0 and, for one of two operands, src1; no dst
                            // for a prefetch or pause, and no src0 for one of x86.nul's
    WF_MOP2_X86_SYS = 126,  // an instruction with fixed registers, in imm32, with its operands at [src0]; clobbers what a call does
    WF_MOP2_VEC = 127,      // dst = the vector operation imm32 (wf_ir_vec_pack) of src0 and, by its opcode, src1 and the third,
                            // a mask or a vector; cc_scale is src0's width where wf_ir_vec_says_size says so, else 0. A fused
                            // operation or a permute of two tables writes over one operand, which comes first. The immediate is
                            // that one's number in the row, and the others keep their order (wf_ir_vec_place). A comparison
                            // without its mask is one of all lanes. mask.any and mask.all have no dst: they set the flags for
                            // the operation behind them (wf_b2_mask_cc). Without src1 their active mask has every bit of its type.
                            // Loads, stores, gathers and scatters have their memory at [src0 + disp] or, with MEM_FRAME, [rbp + disp]. A
                            // load has a scaled index in src1 beside it and its mask in the third, a store the value in src1 and its
                            // mask in the third, or none for all lanes. The other two have their index's vector in src1, scaled by
                            // the immediate, and its width in cc_scale; a scatter's value is the third, and their mask is in k7

    WF_MOP2_OP_COUNT = 128,
};

// Virtual WfOptMop flags (uint8_t) — low 4 bits match BUSTER_WF_PMOP_F_* 1:1 so pm.flags = (mfl & 0x0Fu)!
#define BUSTER_WF_VMOP_F_HAS_IMM UINT8_C(0x01)       // has folded imm32/imm64
#define BUSTER_WF_VMOP_F_HAS_MEM UINT8_C(0x02)       // has memory operand (base/index/disp/rip/frame)
#define BUSTER_WF_VMOP_F_MEM_RIP UINT8_C(0x04)       // memory operand is a symbol's (sym_id in aux): RIP-relative, or this
                                                     // thread's object of that name, as the symbol's TLS flag says
#define BUSTER_WF_VMOP_F_MEM_FRAME UINT8_C(0x08)     // memory operand is [rbp - disp]
#define BUSTER_WF_VMOP_F_TWO_ADDR UINT8_C(0x10)      // x86-64 2-address destructive dst==src0
#define BUSTER_WF_VMOP_F_COMMUT UINT8_C(0x20)        // src0/src1 swappable for 2-addr reuse
#define BUSTER_WF_VMOP_F_SPILL_FOLD UINT8_C(0x40)    // K-RA may fold spilled src into [rbp - slot]
#define BUSTER_WF_VMOP_F_SIDE_EFFECT UINT8_C(0x80)   // volatile / atomic / call / store / term / trap

// Physical WfOptPhysMop flags (uint8_t). In a vector instruction (compiler/opt/x86_64/mop_vec.h) HAS_IMM says something
// else, that a memory operand is one repeated element.
#define BUSTER_WF_PMOP_F_HAS_IMM UINT8_C(0x01)
#define BUSTER_WF_PMOP_F_HAS_MEM UINT8_C(0x02)
#define BUSTER_WF_PMOP_F_MEM_RIP UINT8_C(0x04)
#define BUSTER_WF_PMOP_F_MEM_FRAME UINT8_C(0x08)
#define BUSTER_WF_PMOP_F_FOLDED_SPILL UINT8_C(0x40)
#define BUSTER_WF_PMOP_F_EDGE_MOVE UINT8_C(0x80)
#define BUSTER_WF_PMOP_F_COPY_MASK UINT8_C(0x0F)

#define BUSTER_WF_B2_ARG_SIGNED UINT8_C(0x20)
#define BUSTER_WF_B2_ARG_AT 1
#define BUSTER_WF_B2_ARG_HALF 2
#define BUSTER_WF_B2_OUTGOING UINT8_C(1)      // bit 0 of cc_scale of COPY and MEMCPY: to [rsp + disp]
#define BUSTER_WF_B2_CALL_KERNEL UINT8_C(0x20) // cc_scale of CALL_REL: its ARG_MOVs go to the kernel's registers, and it clobbers what a call does
#define BUSTER_WF_B2_RESULT_X87 UINT8_C(0x40)  // cc_scale of a call and RET: long double
#define BUSTER_WF_B2_RESULT_PAIR UINT8_C(0x80) // __int128
#define BUSTER_WF_B2_HIGH_PRODUCT UINT8_C(1)   // cc_scale of IREM and UREM: rdx = the upper half of rax * src1
#define BUSTER_WF_B2_ROT_TW UINT8_C(1)         // cc_scale of SHLX/SHRX: two-address rol/ror (imm with HAS_IMM, else reg)
#define BUSTER_WF_B2_ROT_RORX UINT8_C(2)       // cc_scale of SHRX with HAS_IMM (width 4 or 8): BMI2 non-destructive rorx

// Conditions no single x86 condition has: after ucomis, equal and ordered, or not equal or unordered (e and np, ne or p).
// They take the numbers of o and no, which nothing here tests.
#define BUSTER_WF_B2_CC_OEQ 0u
#define BUSTER_WF_B2_CC_UNE 1u

#define BUSTER_WF_B2_SMALL_COPY 64u
_Static_assert(BUSTER_WF_B2_SMALL_COPY <= (UINT8_MAX >> 1), "the byte count fits beside OUTGOING");

// Zero-byte copies have no operation, so zero here always means a register source.
static inline uint32_t wf_b2_copy_frame_bytes(uint8_t cc_scale)
{
    return cc_scale >> 1;
}

// The most bytes that a COPY of COUNT bytes moves at a time, which is its width: 8 through a general register or 16 through a vector
// one. A load takes its bytes from a single store at once, but waits until all stores that it needs bytes of have left the store
// queue. So handing 16 bytes on in one piece that were stored in two takes 24 cycles on Zen 5, and 2 in halves (#6086). Most
// structures are written in pieces of 8. A vector, for which PIECE is 16 (BUSTER_WF_IR_PIECE), is written whole and read whole
// again, and a copy beyond 32 bytes costs less in half the pieces.
static inline uint8_t wf_b2_copy_piece(uint32_t count, uint32_t piece)
{
    return count > 32u || (count >= 16u && piece >= 16u) ? 16u : 8u;
}

// WIDE's imm32: the IR row's opcode, its predicate, and its operands' and result's types.
static inline uint32_t wf_b2_wide_pack(uint8_t op, uint8_t pred, uint8_t from, uint8_t to)
{
    return (uint32_t)op | ((uint32_t)pred << 8) | ((uint32_t)from << 16) | ((uint32_t)to << 24);
}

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

// What the checker is told about an allocated operation (populated only during --verify; the PhysMop stream is
// bit-identical with or without it). It names the selected operation and nothing about it: the checker reads the
// opcode, the operands and the other fields from vmops[vmop] itself (#5834).
#define BUSTER_WF_B2_VMOP_NONE UINT32_MAX

typedef struct WfOptPhysCert WfOptPhysCert;
struct WfOptPhysCert
{
    uint32_t vmop; // index into WfOptB2FuncOut.vmops, or VMOP_NONE for a move K-RA inserted
    uint32_t val;  // the constant or address an inserted operation rematerializes, else BUSTER_WF_IR_VAL_NONE
    uint16_t slot; // the spill slot the operation reads or writes, or SLOT_NONE
    uint16_t kept; // of a value that stays in a register that calls destroy (#6460): 1 for its store or its load back, 2 for a last read's load. The tests count those; the checker reads none of it
};
_Static_assert(sizeof(WfOptPhysCert) == 12u, "WfOptPhysCert must be 12 bytes");

// ---------------------------------------------------------------------------
// 3. Per-Function B2 Output State (Shared Verification & Quality Interface)
// ---------------------------------------------------------------------------

typedef struct WfOptB2EntryLoc WfOptB2EntryLoc;
struct WfOptB2EntryLoc
{
    uint32_t val;
    uint8_t reg;  // a physical register or REG_NONE
    uint8_t pad0;
    uint16_t slot; // 0..S-1 or SLOT_NONE
};

// What K-RA expects an integer or pointer over calls to cost, in quarters of an instruction times the weights of its blocks: in a slot, or
// in a register that calls destroy (#6460). Only with certificates, for the tests: the checker reads none of it.
typedef struct WfOptB2Price WfOptB2Price;
struct WfOptB2Price
{
    uint32_t in_slot; // its writes, and the reads that need it in a register
    uint32_t stores;  // or the stores to its slot,
    uint32_t back;    // the loads back into its register,
    uint32_t last;    // and the loads of a last read between two calls, which don't go there
    uint32_t keep;    // what K-RA worked out for the three together, in another way
    uint16_t slot;    // the slot that it got, or SLOT_NONE
    uint8_t reg;      // and the register, or REG_NONE
    uint8_t known; // whether the allocator says anything about it: of a value that isn't over a call only the slot's price
};

typedef struct WfOptB2FuncOut WfOptB2FuncOut;
struct WfOptB2FuncOut
{
    uint32_t func_idx;
    uint32_t block_count;
    uint32_t inst_count;
    uint32_t val_count; // inst_count + home_count + terminator snapshot temps (vmops sentinel)
    uint32_t rpo_count;

    // K-LiveDCE outputs
    uint64_t* live_bits;       // ceil(inst_count / 64) words (bit i == 1 iff IR inst i is live)
    uint32_t live_words;
    uint32_t live_inst_count;
    uint32_t* rpo_order;       // rpo_order[0..rpo_count), which K-RA numbers places in
    uint32_t* layout;          // the same blocks in the order that K-Emit lays them out (#6298)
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
    bool has_unpacked_param;

    // K-Match outputs (AoS view for uniform verification; Arm B also populates SoA columns internally)
    uint8_t* folded_away;      // 1 iff live IR inst i was legally folded into a consumer MOP
    uint32_t* alloca_off;      // depth below rbp for each live static alloca row i, or NULL when no alloca exists
    uint32_t* bb_vmop_off;     // block b's virtual MOP slice
    uint32_t* bb_vmop_cnt;
    WfOptMop* vmops;
    uint32_t vmop_count;
    bool has_overaligned_local; // a fixed alloca aligned to more than 16 bytes, even if dead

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

    WfOptB2Price* prices; // for each value, or NULL when none has a price or nothing recorded certificates

    uint32_t spill_slot_count;
    uint32_t frame_bytes;
    uint32_t static_alloca_bytes;
    uint16_t callee_saved_mask;
    uint16_t scratch_slot; // dedicated emergency swap slot when needed

    // Spill slots have 16 bytes and lie in the frame, below rbp, so an access to one has a negative displacement. A function
    // with wide values (32 or 64 bytes) has a second group, for these alone: slot wide_slot_first + J is wide_bytes bytes at
    // displacement J * wide_bytes, which is zero or more, from a place that K-Emit chooses. Only an access to a spill slot
    // says that: SPILL_STORE, RELOAD_LOAD, a folded spill (FOLDED_SPILL), and an ARG_MOV or PARAM_IN with HAS_MEM | MEM_FRAME.
    uint16_t wide_slot_first;
    uint16_t wide_slot_count; // with the emergency slots that the moves use
    uint8_t wide_bytes;       // the size of the function's widest value, 32 or 64, or 0 when it has no wide one
    bool has_masks;           // a value is a mask, so moves, slots and constants may be a mask register's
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
// 4. WFMOP1 Binary Dump Header (the allocator's output; src/tests/compiler/opt/finalize.c makes #5525's encoder input)
// ---------------------------------------------------------------------------

// A dump has the operations by their numbers.
_Static_assert(BUSTER_WF_MOP_BIN_VERSION == 2u && WF_MOP2_HOME_MOV == 100 && WF_MOP2_MASK_IN == 101, "a number of a machine operation means something else: raise BUSTER_WF_MOP_BIN_VERSION");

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
