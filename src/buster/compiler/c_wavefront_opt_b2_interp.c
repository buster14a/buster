// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Interpreter for the machine operations B2 allocates (#5833, #5524 Opt-3.3b): runs WfOptPhysMop streams so that what a
// selected operation does can be compared with what its IR row does (tools/wavefront/wf_opt_b2_exec.c).
//
// State: the 40 physical registers, the flags, each frame's spill slots, and the memory, libc and trace of the IR
// interpreter (c_wavefront_opt_interp.c). Every bit of a register, a flag or a slot is defined or undefined, and an
// address, a divisor, a branch or an external call's argument must be defined.
//
// Meaning: an operation does what its x86-64 instruction does (Intel SDM vol. 2, conditions from vol. 1 appendix B),
// calls follow the System V ABI, and an operation without a meaning here is refused by name. Nothing comes from
// K-Match's tables: this file includes B2's formats (c_wavefront_opt_b2_layout.h) and none of its code, which wf_gates'
// build gate checks.
//   - B2 leaves the bits above a value's width undefined, and the encoder drops a copy whose registers are the same, so
//     a copy defines WIDTH bytes and no more. Widths below 4 of MOV, ADD, SUB, AND, OR, XOR, MUL, SHL, NEG, NOT and
//     CMOV compute in 32 bits (c_wavefront_opt_enc.h).
//   - A two-address operation reads dst_reg, as its instruction does, whatever src0_reg says.
//   - Some operations are no one instruction: argument and parameter moves, division with its extension, block copies,
//     varargs, atomic read-modify-writes, __int128 arithmetic in a vector register, a CMOV of a vector register. They do
//     what c_wavefront_opt_b2_verify.c's header says the encoder makes of them.
//   - An aggregate is one INTEGER value, as B2 passes it: here a token for its bytes.
//
// What the IR still has to say, because the operation doesn't: the types of a call's arguments and of a conversion's
// source, a switch's cases, the symbol of a folded load, a parameter's number, and which accesses are volatile.
// Test-only: no product includes it. Iterative, single return per function.
#pragma once

#include <buster/compiler/c_wavefront_opt_b2_layout.h>
#include <buster/compiler/c_wavefront_opt_interp.c>

#define BUSTER_WF_B2I_TAG_AGG UINT64_C(0x0005000000000000)
#define BUSTER_WF_B2I_MAX_ARGS 64u
#define BUSTER_WF_B2I_SPILL_CAP (UINT32_C(4) << 20)
#define BUSTER_WF_B2I_ARG_REGS 32u // the general and vector registers

// Errors past the IR interpreter's (WfOptInterpErr).
enum WfB2iErr
{
    WF_B2I_ERR_REFUSED = 64,      // an operation or a type without a meaning here
    WF_B2I_ERR_OPERAND = 65,      // a register is missing or of the wrong class
    WF_B2I_ERR_FRAME = 66,        // a frame access outside every alloca and spill slot
    WF_B2I_ERR_FLAGS = 67,        // a branch on undefined flags
    WF_B2I_ERR_DIVIDE = 68,       // #DE
    WF_B2I_ERR_CALLEE_SAVED = 69, // a return with a callee-saved register changed
    WF_B2I_ERR_CONTROL = 70,      // a block without a terminator, or a branch to no successor
    WF_B2I_ERR_BOOL = 71,         // an i1 whose byte is neither 0 nor 1
};

// The low BYTES of a register or of memory, and which of their bits are undefined.
typedef struct WfB2iVal WfB2iVal;
struct WfB2iVal
{
    __uint128_t v;
    __uint128_t undef;
};

enum WfB2iFlag
{
    WF_B2I_CF = 1,
    WF_B2I_PF = 2,
    WF_B2I_ZF = 4,
    WF_B2I_SF = 8,
    WF_B2I_OF = 16,
    WF_B2I_ALL_FLAGS = 31,
};

// Where an operation's memory operand is, and whether it has an immediate as well: a shape, for the coverage tables.
enum WfB2iForm
{
    WF_B2I_FORM_REG = 0,
    WF_B2I_FORM_BASE = 1,   // [base + disp]
    WF_B2I_FORM_INDEX = 2,  // [base + index * scale + disp]
    WF_B2I_FORM_RIP = 3,    // [rip + symbol + disp]
    WF_B2I_FORM_FRAME = 4,  // an alloca, or a spill or reload
    WF_B2I_FORM_FOLDED = 5, // a folded spill slot
    WF_B2I_FORM_IMM = 6,    // added to one of the above
    WF_B2I_FORM_COUNT = 12,
};
#define BUSTER_WF_B2I_WIDTHS 6u // 0, 1, 2, 4, 8 and 16 bytes

typedef struct WfB2iShapes WfB2iShapes;
struct WfB2iShapes
{
    uint64_t ran[WF_MOP2_OP_COUNT][WF_B2I_FORM_COUNT][BUSTER_WF_B2I_WIDTHS];
    uint64_t cond[WF_MOP2_OP_COUNT][16];
};

// A static alloca: its row, its distance below rbp (0 for a dead one, which has no place) and its size.
typedef struct WfB2iAlloca WfB2iAlloca;
struct WfB2iAlloca
{
    uint32_t row;
    uint32_t off;
    uint32_t size;
};

typedef struct WfB2iFunc WfB2iFunc;
struct WfB2iFunc
{
    uint32_t alloca_first;
    uint32_t alloca_count;
    uint32_t spill_top; // the spill slots start this far below rbp
    bool stray_alloca;  // a static alloca outside the entry block
};

typedef struct WfB2iFrame WfB2iFrame;
struct WfB2iFrame
{
    const WfOptPhysMop* ops; // the block's operations or the edge's moves
    const WfOptPhysCert* certs;
    uint32_t at;
    uint32_t count;
    uint32_t func_idx;
    uint32_t block;
    uint32_t edge_to;     // the block the moves lead to; BB_NONE inside a block
    uint32_t alloca_base; // the frame's objects in alloca_addr
    uint32_t alloca_done; // how many of its allocas have one
    uint32_t spill_base;  // the frame's lowest spill byte
    uint32_t spill_bytes;
    uint64_t written;     // registers written since the entry
    WfB2iVal kept[16];    // the callee-saved registers at the entry
    bool params_open;     // only PARAM_INs so far
};

typedef struct WfB2iMachine WfB2iMachine;
struct WfB2iMachine
{
    WfInterpState st;
    const WfOptB2FuncOut* outs;
    WfB2iFunc* funcs;
    WfB2iAlloca* allocas;

    WfB2iVal reg[BUSTER_WF_B2_PHYS_REG_COUNT];
    uint8_t flags;
    uint8_t flags_undef;

    // The call being built: its ARG_MOVs and STK_ARGs so far.
    WfB2iVal arg_reg[BUSTER_WF_B2I_ARG_REGS];
    WfB2iVal arg_stack[BUSTER_WF_B2I_MAX_ARGS];
    uint32_t arg_reg_set;
    uint64_t arg_stack_set;

    // The registers and stack arguments the running function was entered with.
    WfB2iVal in_reg[BUSTER_WF_B2I_ARG_REGS];
    WfB2iVal in_stack[BUSTER_WF_B2I_MAX_ARGS];
    uint64_t in_stack_set;

    WfB2iFrame* frames;
    uint8_t* spill;
    uint8_t* spill_sh;
    uint32_t spill_used;
    uint64_t* alloca_addr;
    uint32_t alloca_cap;

    WfInterpVal* aggs;
    uint32_t agg_count;
    uint32_t agg_cap;

    WfB2iShapes* shapes; // counts what runs, unless NULL
};

#define BUSTER_WF_B2I_NAME(op) [WF_MOP2_##op] = #op
static const char* const wf_b2i_op_names[WF_MOP2_OP_COUNT] = {
    BUSTER_WF_B2I_NAME(NOP),          BUSTER_WF_B2I_NAME(MOV_RR),       BUSTER_WF_B2I_NAME(MOV_RI32),
    BUSTER_WF_B2I_NAME(MOV_RI64),     BUSTER_WF_B2I_NAME(MOV_FCONST),   BUSTER_WF_B2I_NAME(LEA_RIP),
    BUSTER_WF_B2I_NAME(LEA_FRAME),    BUSTER_WF_B2I_NAME(LEA_SIB),      BUSTER_WF_B2I_NAME(MOV_UNDEF),
    BUSTER_WF_B2I_NAME(XCHG_RR),      BUSTER_WF_B2I_NAME(SPILL_STORE),  BUSTER_WF_B2I_NAME(RELOAD_LOAD),
    BUSTER_WF_B2I_NAME(ARG_MOV),      BUSTER_WF_B2I_NAME(STK_ARG),      BUSTER_WF_B2I_NAME(PARAM_IN),
    BUSTER_WF_B2I_NAME(ALL_DYN),      BUSTER_WF_B2I_NAME(ADD_RR),       BUSTER_WF_B2I_NAME(ADD_RI),
    BUSTER_WF_B2I_NAME(ADD_RM),       BUSTER_WF_B2I_NAME(SUB_RR),       BUSTER_WF_B2I_NAME(SUB_RI),
    BUSTER_WF_B2I_NAME(SUB_RM),       BUSTER_WF_B2I_NAME(MUL_RR),       BUSTER_WF_B2I_NAME(MUL_RI),
    BUSTER_WF_B2I_NAME(MUL_RM),       BUSTER_WF_B2I_NAME(AND_RR),       BUSTER_WF_B2I_NAME(AND_RI),
    BUSTER_WF_B2I_NAME(AND_RM),       BUSTER_WF_B2I_NAME(OR_RR),        BUSTER_WF_B2I_NAME(OR_RI),
    BUSTER_WF_B2I_NAME(OR_RM),        BUSTER_WF_B2I_NAME(XOR_RR),       BUSTER_WF_B2I_NAME(XOR_RI),
    BUSTER_WF_B2I_NAME(XOR_RM),       BUSTER_WF_B2I_NAME(SHLX),         BUSTER_WF_B2I_NAME(SHRX),
    BUSTER_WF_B2I_NAME(SARX),         BUSTER_WF_B2I_NAME(SHL_RI),       BUSTER_WF_B2I_NAME(SHR_RI),
    BUSTER_WF_B2I_NAME(SAR_RI),       BUSTER_WF_B2I_NAME(ANDN),         BUSTER_WF_B2I_NAME(BLSR),
    BUSTER_WF_B2I_NAME(BLSI),         BUSTER_WF_B2I_NAME(NEG),          BUSTER_WF_B2I_NAME(NOT),
    BUSTER_WF_B2I_NAME(IDIV),         BUSTER_WF_B2I_NAME(UDIV),         BUSTER_WF_B2I_NAME(IREM),
    BUSTER_WF_B2I_NAME(UREM),         BUSTER_WF_B2I_NAME(RMW_ADD),      BUSTER_WF_B2I_NAME(RMW_SUB),
    BUSTER_WF_B2I_NAME(RMW_AND),      BUSTER_WF_B2I_NAME(RMW_OR),       BUSTER_WF_B2I_NAME(RMW_XOR),
    BUSTER_WF_B2I_NAME(CMP_RR),       BUSTER_WF_B2I_NAME(CMP_RI),       BUSTER_WF_B2I_NAME(CMP_RM),
    BUSTER_WF_B2I_NAME(TEST_RR),      BUSTER_WF_B2I_NAME(TEST_RI),      BUSTER_WF_B2I_NAME(UCOMIS_RR),
    BUSTER_WF_B2I_NAME(UCOMIS_RM),    BUSTER_WF_B2I_NAME(SETCC),        BUSTER_WF_B2I_NAME(CMOVCC),
    BUSTER_WF_B2I_NAME(TRUNC),        BUSTER_WF_B2I_NAME(ZEXT_RR),      BUSTER_WF_B2I_NAME(ZEXT_RM),
    BUSTER_WF_B2I_NAME(SEXT_RR),      BUSTER_WF_B2I_NAME(SEXT_RM),      BUSTER_WF_B2I_NAME(FPTRUNC),
    BUSTER_WF_B2I_NAME(FPEXT_RR),     BUSTER_WF_B2I_NAME(FPEXT_RM),     BUSTER_WF_B2I_NAME(SITOFP_RR),
    BUSTER_WF_B2I_NAME(SITOFP_RM),    BUSTER_WF_B2I_NAME(UITOFP),       BUSTER_WF_B2I_NAME(FPTOSI),
    BUSTER_WF_B2I_NAME(FPTOUI),       BUSTER_WF_B2I_NAME(BITCAST),      BUSTER_WF_B2I_NAME(I128_MAKE),
    BUSTER_WF_B2I_NAME(I128_LO),      BUSTER_WF_B2I_NAME(I128_HI),      BUSTER_WF_B2I_NAME(FADD_RR),
    BUSTER_WF_B2I_NAME(FADD_RM),      BUSTER_WF_B2I_NAME(FSUB_RR),      BUSTER_WF_B2I_NAME(FSUB_RM),
    BUSTER_WF_B2I_NAME(FMUL_RR),      BUSTER_WF_B2I_NAME(FMUL_RM),      BUSTER_WF_B2I_NAME(FDIV_RR),
    BUSTER_WF_B2I_NAME(FDIV_RM),      BUSTER_WF_B2I_NAME(FNEG),         BUSTER_WF_B2I_NAME(FMA),
    BUSTER_WF_B2I_NAME(VLOAD_PAGE),   BUSTER_WF_B2I_NAME(VBROADCAST),   BUSTER_WF_B2I_NAME(VEXTRACT),
    BUSTER_WF_B2I_NAME(VINSERT),      BUSTER_WF_B2I_NAME(LOAD),         BUSTER_WF_B2I_NAME(STORE),
    BUSTER_WF_B2I_NAME(STORE_MI),     BUSTER_WF_B2I_NAME(MEMCPY),       BUSTER_WF_B2I_NAME(MEMMOVE),
    BUSTER_WF_B2I_NAME(MEMSET),       BUSTER_WF_B2I_NAME(AGG_LOAD),     BUSTER_WF_B2I_NAME(AGG_STORE),
    BUSTER_WF_B2I_NAME(ATOMIC_LOAD),  BUSTER_WF_B2I_NAME(ATOMIC_STORE), BUSTER_WF_B2I_NAME(ATOMIC_RMW),
    BUSTER_WF_B2I_NAME(ATOMIC_CAS),   BUSTER_WF_B2I_NAME(FENCE),        BUSTER_WF_B2I_NAME(CALL_REL),
    BUSTER_WF_B2I_NAME(CALL_IND),     BUSTER_WF_B2I_NAME(INLINE_ASM),   BUSTER_WF_B2I_NAME(VA_START),
    BUSTER_WF_B2I_NAME(VA_ARG),       BUSTER_WF_B2I_NAME(VA_COPY),      BUSTER_WF_B2I_NAME(VA_END),
    BUSTER_WF_B2I_NAME(JMP),          BUSTER_WF_B2I_NAME(JCC),          BUSTER_WF_B2I_NAME(JMP_TABLE),
    BUSTER_WF_B2I_NAME(JMP_IND),      BUSTER_WF_B2I_NAME(RET),          BUSTER_WF_B2I_NAME(UD2),
};

static const char* wf_b2i_op_name(uint8_t op)
{
    const char* const name = op < WF_MOP2_OP_COUNT ? wf_b2i_op_names[op] : NULL;
    return name != NULL ? name : "unknown";
}

static bool wf_b2i_is_cond(uint8_t op)
{
    return op == WF_MOP2_SETCC || op == WF_MOP2_CMOVCC || op == WF_MOP2_JCC;
}

static uint32_t wf_b2i_width_index(uint8_t width)
{
    return width == 0u ? 0u : 1u + (uint32_t)__builtin_ctz(width | 16u);
}

// The coverage row of an operation: its form, from the operands it has.
static uint32_t wf_b2i_form(const WfOptPhysMop* pm)
{
    const bool src1_is_base = (pm->op >= WF_MOP2_ADD_RR && pm->op <= WF_MOP2_XOR_RM) || pm->op == WF_MOP2_CMP_RM ||
                              pm->op == WF_MOP2_UCOMIS_RM || (pm->op >= WF_MOP2_FADD_RR && pm->op <= WF_MOP2_FDIV_RM);
    const uint8_t index = src1_is_base ? pm->idx_reg : pm->src1_reg;
    uint32_t form = WF_B2I_FORM_REG;
    if ((pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u)
    {
        form = WF_B2I_FORM_FOLDED;
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        form = WF_B2I_FORM_RIP;
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        form = WF_B2I_FORM_FRAME;
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u || pm->op == WF_MOP2_LEA_SIB)
    {
        form = index != BUSTER_WF_B2_REG_NONE ? WF_B2I_FORM_INDEX : WF_B2I_FORM_BASE;
    }
    return form + ((pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u ? (uint32_t)WF_B2I_FORM_IMM : 0u);
}

static void wf_b2i_count(WfB2iShapes* s, const WfOptPhysMop* pm)
{
    s->ran[pm->op][wf_b2i_form(pm)][wf_b2i_width_index(pm->width)] += 1u;
    if (wf_b2i_is_cond(pm->op))
    {
        s->cond[pm->op][wf_b2_unpack_cc(pm->cc_scale)] += 1u;
    }
}

// ---------------------------------------------------------------------------
// 1. Values
// ---------------------------------------------------------------------------

static void wf_b2i_fail(WfB2iMachine* m, uint8_t err, const char* what)
{
    wf_interp_fail(&m->st, err, what);
}

#define BUSTER_WF_B2I_MASK(bytes) (((__uint128_t)1u << (8u * (bytes))) - 1u)
static __uint128_t wf_b2i_mask(uint32_t bytes)
{
    static const __uint128_t masks[17] = {
        [1] = BUSTER_WF_B2I_MASK(1u),   [2] = BUSTER_WF_B2I_MASK(2u),   [3] = BUSTER_WF_B2I_MASK(3u),   [4] = BUSTER_WF_B2I_MASK(4u),
        [5] = BUSTER_WF_B2I_MASK(5u),   [6] = BUSTER_WF_B2I_MASK(6u),   [7] = BUSTER_WF_B2I_MASK(7u),   [8] = BUSTER_WF_B2I_MASK(8u),
        [9] = BUSTER_WF_B2I_MASK(9u),   [10] = BUSTER_WF_B2I_MASK(10u), [11] = BUSTER_WF_B2I_MASK(11u), [12] = BUSTER_WF_B2I_MASK(12u),
        [13] = BUSTER_WF_B2I_MASK(13u), [14] = BUSTER_WF_B2I_MASK(14u), [15] = BUSTER_WF_B2I_MASK(15u), [16] = ~(__uint128_t)0u,
    };
    return masks[bytes < 16u ? bytes : 16u];
}

static WfB2iVal wf_b2i_undef(void)
{
    return (WfB2iVal){ .v = 0u, .undef = ~(__uint128_t)0u };
}

static WfB2iVal wf_b2i_const(__uint128_t v)
{
    return (WfB2iVal){ .v = v, .undef = 0u };
}

static WfB2iVal wf_b2i_low(WfB2iVal x, uint32_t bytes)
{
    const __uint128_t mask = wf_b2i_mask(bytes);
    return (WfB2iVal){ .v = x.v & mask, .undef = x.undef & mask };
}

static WfB2iVal wf_b2i_sext(WfB2iVal x, uint32_t from, uint32_t to)
{
    const uint32_t sh = 128u - 8u * from;
    const WfB2iVal wide = {
        .v = (__uint128_t)((__int128_t)(x.v << sh) >> sh),
        .undef = (__uint128_t)((__int128_t)(x.undef << sh) >> sh),
    };
    return wf_b2i_low(wide, to);
}

// An immediate as an instruction of BYTES bytes reads it: sign-extended.
static WfB2iVal wf_b2i_imm(int32_t imm, uint32_t bytes)
{
    return wf_b2i_const((__uint128_t)(__int128_t)imm & wf_b2i_mask(bytes));
}

static uint32_t wf_b2i_alu_bytes(uint32_t width)
{
    return width < 4u ? 4u : width;
}

// Registers. A read of more bytes than the register has, or of no register, fails.
static WfB2iVal wf_b2i_reg(WfB2iMachine* m, uint8_t r, uint32_t bytes)
{
    WfB2iVal x = wf_b2i_undef();
    if (r >= BUSTER_WF_B2_KMASK_BASE || bytes > (r < BUSTER_WF_B2_XMM_BASE ? 8u : 16u))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "reads a missing register, a mask register or more bytes than the register has");
    }
    else
    {
        x = wf_b2i_low(m->reg[r], bytes);
    }
    return x;
}

// The whole register, X's upper part included.
static void wf_b2i_set(WfB2iMachine* m, uint8_t r, WfB2iVal x)
{
    if (r >= BUSTER_WF_B2_KMASK_BASE || r == BUSTER_WF_B2_GPR_RSP || r == BUSTER_WF_B2_GPR_RBP)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "writes a missing register, a mask register, rsp or rbp");
    }
    else
    {
        m->reg[r] = wf_b2i_low(x, r < BUSTER_WF_B2_XMM_BASE ? 8u : 16u);
        if (m->st.depth != 0u)
        {
            m->frames[m->st.depth - 1u].written |= UINT64_C(1) << r;
        }
    }
}

// X's low BYTES, and undefined bits above them.
static void wf_b2i_set_low(WfB2iMachine* m, uint8_t r, WfB2iVal x, uint32_t bytes)
{
    const __uint128_t mask = wf_b2i_mask(bytes);
    wf_b2i_set(m, r, (WfB2iVal){ .v = x.v & mask, .undef = (x.undef & mask) | ~mask });
}

// X's low BYTES, and the register's old bits above them, as an 8- or 16-bit instruction leaves it. A 32-bit one clears
// them.
static void wf_b2i_set_part(WfB2iMachine* m, uint8_t r, WfB2iVal x, uint32_t bytes)
{
    const __uint128_t mask = wf_b2i_mask(bytes);
    WfB2iVal old = wf_b2i_const(0u);
    if (bytes < 4u && r < BUSTER_WF_B2_XMM_BASE)
    {
        old = m->reg[r];
    }
    wf_b2i_set(m, r, (WfB2iVal){ .v = (x.v & mask) | (old.v & ~mask), .undef = (x.undef & mask) | (old.undef & ~mask) });
}

static WfB2iVal wf_b2i_add(WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    return wf_b2i_low((WfB2iVal){ .v = a.v + b.v, .undef = wf_interp_smear_up128(a.undef | b.undef) }, bytes);
}

static WfB2iVal wf_b2i_sub(WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    return wf_b2i_low((WfB2iVal){ .v = a.v - b.v, .undef = wf_interp_smear_up128(a.undef | b.undef) }, bytes);
}

static WfB2iVal wf_b2i_mul(WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    return wf_b2i_low((WfB2iVal){ .v = a.v * b.v, .undef = wf_interp_smear_up128(a.undef | b.undef) }, bytes);
}

static WfB2iVal wf_b2i_and(WfB2iVal a, WfB2iVal b)
{
    return (WfB2iVal){ .v = a.v & b.v, .undef = (a.undef & b.undef) | (a.v & b.undef) | (a.undef & b.v) };
}

static WfB2iVal wf_b2i_or(WfB2iVal a, WfB2iVal b)
{
    return (WfB2iVal){ .v = a.v | b.v, .undef = (a.undef & b.undef) | (~a.v & b.undef) | (a.undef & ~b.v) };
}

static WfB2iVal wf_b2i_xor(WfB2iVal a, WfB2iVal b)
{
    return (WfB2iVal){ .v = a.v ^ b.v, .undef = a.undef | b.undef };
}

static WfB2iVal wf_b2i_not(WfB2iVal a, uint32_t bytes)
{
    return wf_b2i_low((WfB2iVal){ .v = ~a.v, .undef = a.undef }, bytes);
}

enum WfB2iShift
{
    WF_B2I_SHL = 0,
    WF_B2I_SHR = 1,
    WF_B2I_SAR = 2,
};

static WfB2iVal wf_b2i_shift(uint32_t kind, WfB2iVal a, uint32_t by, uint32_t bytes)
{
    WfB2iVal r = kind == WF_B2I_SAR ? wf_b2i_sext(a, bytes, 16u) : wf_b2i_low(a, bytes);
    if (kind == WF_B2I_SHL)
    {
        r = (WfB2iVal){ .v = r.v << by, .undef = r.undef << by };
    }
    else if (kind == WF_B2I_SHR)
    {
        r = (WfB2iVal){ .v = r.v >> by, .undef = r.undef >> by };
    }
    else
    {
        r = (WfB2iVal){ .v = (__uint128_t)((__int128_t)r.v >> by), .undef = (__uint128_t)((__int128_t)r.undef >> by) };
    }
    return wf_b2i_low(r, bytes);
}

// The count of a shift of BYTES bytes: the hardware reads its low 5 or 6 bits (7 for __int128, which has no
// instruction). An undefined one makes the whole result undefined.
static WfB2iVal wf_b2i_shift_by(uint32_t kind, WfB2iVal a, WfB2iVal count, uint32_t bytes)
{
    const uint32_t mask = bytes == 16u ? 127u : (bytes == 8u ? 63u : 31u);
    return (count.undef & mask) != 0u ? wf_b2i_undef() : wf_b2i_shift(kind, a, (uint32_t)(count.v & mask), bytes);
}

// ---------------------------------------------------------------------------
// 2. Flags
// ---------------------------------------------------------------------------

static void wf_b2i_lose_flags(WfB2iMachine* m)
{
    m->flags = 0u;
    m->flags_undef = WF_B2I_ALL_FLAGS;
}

static bool wf_b2i_sign(__uint128_t v, uint32_t bytes)
{
    return ((v >> (8u * bytes - 1u)) & 1u) != 0u;
}

// ZF, SF and PF of result R, with CF and OF as given.
static void wf_b2i_result_flags(WfB2iMachine* m, __uint128_t r, uint32_t bytes, bool cf, bool of, bool undef)
{
    m->flags = (uint8_t)((cf ? WF_B2I_CF : 0) | (of ? WF_B2I_OF : 0) | (r == 0u ? WF_B2I_ZF : 0) |
                         (wf_b2i_sign(r, bytes) ? WF_B2I_SF : 0) |
                         ((__builtin_popcount((unsigned)(r & 0xFFu)) & 1) == 0 ? WF_B2I_PF : 0));
    m->flags_undef = undef ? WF_B2I_ALL_FLAGS : 0u;
}

// The flags of A - B, which CMP sets as well.
static void wf_b2i_sub_flags(WfB2iMachine* m, WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    const __uint128_t r = (a.v - b.v) & wf_b2i_mask(bytes);
    const bool of = wf_b2i_sign((a.v ^ b.v) & (a.v ^ r), bytes);
    wf_b2i_result_flags(m, r, bytes, a.v < b.v, of, (a.undef | b.undef) != 0u);
}

static void wf_b2i_add_flags(WfB2iMachine* m, WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    const __uint128_t r = (a.v + b.v) & wf_b2i_mask(bytes);
    const bool of = wf_b2i_sign((a.v ^ r) & (b.v ^ r), bytes);
    wf_b2i_result_flags(m, r, bytes, r < a.v, of, (a.undef | b.undef) != 0u);
}

// AND, OR, XOR and TEST clear CF and OF.
static void wf_b2i_logic_flags(WfB2iMachine* m, WfB2iVal r, uint32_t bytes)
{
    wf_b2i_result_flags(m, r.v, bytes, false, false, r.undef != 0u);
}

// UCOMISS and UCOMISD: ZF, PF and CF are all set when the operands are unordered; OF and SF are cleared.
static void wf_b2i_ucomis_flags(WfB2iMachine* m, double a, double b, bool undef)
{
    const bool unordered = a != a || b != b;
    m->flags = (uint8_t)((unordered || a == b ? WF_B2I_ZF : 0) | (unordered ? WF_B2I_PF : 0) |
                         (unordered || a < b ? WF_B2I_CF : 0));
    m->flags_undef = undef ? WF_B2I_ALL_FLAGS : 0u;
}

// Whether condition CC holds. Its even codes are O, B, E, BE, S, P, L and LE; the odd code after each is its negation.
// *DEFINED says whether the flags it reads are.
static bool wf_b2i_cond(const WfB2iMachine* m, uint8_t cc, bool* defined)
{
    static const uint8_t reads[8] = {
        WF_B2I_OF, WF_B2I_CF, WF_B2I_ZF, WF_B2I_CF | WF_B2I_ZF, WF_B2I_SF, WF_B2I_PF, WF_B2I_SF | WF_B2I_OF, WF_B2I_ZF | WF_B2I_SF | WF_B2I_OF,
    };
    const uint8_t read = reads[cc >> 1];
    const uint8_t f = m->flags;
    const bool less = ((f & WF_B2I_SF) != 0u) != ((f & WF_B2I_OF) != 0u);
    bool holds = (f & read) != 0u;
    if ((cc >> 1) == 6u)
    {
        holds = less;
    }
    else if ((cc >> 1) == 7u)
    {
        holds = less || (f & WF_B2I_ZF) != 0u;
    }
    *defined = (m->flags_undef & read) == 0u;
    return holds != ((cc & 1u) != 0u);
}

// ---------------------------------------------------------------------------
// 3. The frame and memory operands
// ---------------------------------------------------------------------------

static WfB2iFrame* wf_b2i_top(WfB2iMachine* m)
{
    return &m->frames[m->st.depth - 1u];
}

static const WfOptFunc* wf_b2i_fn(const WfB2iMachine* m)
{
    return &m->st.mod->funcs[m->frames[m->st.depth - 1u].func_idx];
}

// Gives the frame's next static allocas, up to and including row LAST, their objects. The IR interpreter makes one when
// it reaches the row, so an object made here has the same address there.
static void wf_b2i_make_allocas(WfB2iMachine* m, uint32_t last)
{
    WfB2iFrame* const fr = wf_b2i_top(m);
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFunc* const f = &m->funcs[fr->func_idx];
    const WfB2iAlloca* const all = m->allocas + f->alloca_first;
    while (fr->alloca_done < f->alloca_count && all[fr->alloca_done].row <= last && m->st.res->ok)
    {
        const WfB2iAlloca* const a = &all[fr->alloca_done];
        const bool page_end = wf_ir_meta_hi(fn->aux[a->row].meta) != 0u;
        m->alloca_addr[fr->alloca_base + fr->alloca_done] =
            wf_interp_alloc_obj(&m->st, a->size, WF_IOBJ_STACK, false, page_end, true);
        fr->alloca_done += 1u;
    }
}

// An operand's place: an address, or a byte of the frame's spill slots.
typedef struct WfB2iMem WfB2iMem;
struct WfB2iMem
{
    uint64_t addr;
    uint32_t spill;
    bool in_spill;
};

// [rbp + DISP]: the static alloca that covers it, or a spill slot below them all.
static WfB2iMem wf_b2i_frame_place(WfB2iMachine* m, int32_t disp)
{
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const WfB2iFunc* const f = &m->funcs[fr->func_idx];
    const WfB2iAlloca* const all = m->allocas + f->alloca_first;
    const int64_t below = -(int64_t)disp;
    WfB2iMem at = { .addr = 0u, .spill = 0u, .in_spill = false };
    if (below > (int64_t)f->spill_top && below <= (int64_t)f->spill_top + (int64_t)fr->spill_bytes)
    {
        at.in_spill = true;
        at.spill = fr->spill_base + (uint32_t)((int64_t)f->spill_top + (int64_t)fr->spill_bytes - below);
    }
    else
    {
        uint32_t hit = UINT32_MAX;
        for (uint32_t k = 0u; k < f->alloca_count && hit == UINT32_MAX; k += 1u)
        {
            const int64_t start = (int64_t)all[k].off;
            hit = start != 0 && below <= start && below > start - (int64_t)(all[k].size == 0u ? 1u : all[k].size) ? k : hit;
        }
        if (hit == UINT32_MAX)
        {
            wf_b2i_fail(m, WF_B2I_ERR_FRAME, "frame operand outside every alloca and spill slot");
        }
        else
        {
            wf_b2i_make_allocas(m, all[hit].row);
            at.addr = m->alloca_addr[fr->alloca_base + hit] + (uint64_t)((int64_t)all[hit].off - below);
        }
    }
    return at;
}

// The symbol of the load folded into PM: the operation names the load's row where LOAD names its symbol.
static uint32_t wf_b2i_folded_symbol(const WfOptFunc* fn, const WfOptPhysMop* pm)
{
    const uint32_t load = (uint32_t)pm->imm32;
    uint32_t sym = BUSTER_WF_IR_SYM_NONE;
    if (load < fn->inst_count && fn->insts[load].op == WF_IR_OP_LOAD)
    {
        uint32_t ptr = fn->insts[load].op0;
        ptr = fn->insts[ptr].op == WF_IR_OP_PTRADD ? fn->insts[ptr].op0 : ptr;
        sym = fn->insts[ptr].op == WF_IR_OP_SYMADDR ? wf_ir_aux_lo(fn->aux[ptr].imm_u64) : sym;
    }
    return sym;
}

static uint64_t wf_b2i_symbol_address(WfB2iMachine* m, uint32_t sym)
{
    uint64_t addr = 0u;
    if (sym >= m->st.mod->sym_count)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "RIP-relative operand without a symbol");
    }
    else if ((m->st.mod->syms[sym].flags & BUSTER_WF_IR_SYM_TLS) != 0u)
    {
        // What it finds there is the initial bytes that each thread copies.
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "RIP-relative address of a thread-local object");
    }
    else
    {
        addr = m->st.sym_addr[sym];
    }
    return addr;
}

// base + (index << scale) + disp, in BYTES bytes.
static WfB2iVal wf_b2i_sum(WfB2iMachine* m, const WfOptPhysMop* pm, uint8_t base, uint8_t index, uint32_t bytes)
{
    WfB2iVal sum = wf_b2i_imm(pm->disp, bytes);
    if (base == BUSTER_WF_B2_REG_NONE && index == BUSTER_WF_B2_REG_NONE)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "address without a register, a symbol or a frame");
    }
    if (base != BUSTER_WF_B2_REG_NONE)
    {
        sum = wf_b2i_add(sum, wf_b2i_reg(m, base, bytes), bytes);
    }
    if (index != BUSTER_WF_B2_REG_NONE)
    {
        const uint32_t scale = wf_b2_unpack_scale(pm->cc_scale);
        sum = wf_b2i_add(sum, wf_b2i_shift(WF_B2I_SHL, wf_b2i_reg(m, index, bytes), scale, bytes), bytes);
    }
    return sum;
}

// PM's memory operand with BASE and INDEX as its registers and SYM as its symbol, if it is RIP-relative.
static WfB2iMem wf_b2i_place(WfB2iMachine* m, const WfOptPhysMop* pm, uint8_t base, uint8_t index, uint32_t sym)
{
    WfB2iMem at = { .addr = 0u, .spill = 0u, .in_spill = false };
    if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        at = wf_b2i_frame_place(m, pm->disp);
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        at.addr = wf_b2i_symbol_address(m, sym) + (uint64_t)(int64_t)pm->disp;
    }
    else
    {
        const WfB2iVal sum = wf_b2i_sum(m, pm, base, index, 8u);
        at.addr = (uint64_t)sum.v;
        if (sum.undef != 0u)
        {
            wf_interp_refuse_undef(&m->st, "memory operand's address");
        }
    }
    return at;
}

// The memory operand of an operation that folds a load.
static WfB2iMem wf_b2i_folded_place(WfB2iMachine* m, const WfOptPhysMop* pm, uint8_t base, uint8_t index)
{
    return wf_b2i_place(m, pm, base, index, wf_b2i_folded_symbol(wf_b2i_fn(m), pm));
}

static WfB2iVal wf_b2i_load(WfB2iMachine* m, WfB2iMem at, uint32_t bytes)
{
    WfB2iVal x = wf_b2i_const(0u);
    if (m->st.res->ok && at.in_spill)
    {
        const WfB2iFrame* const fr = wf_b2i_top(m);
        if (at.spill + bytes > fr->spill_base + fr->spill_bytes)
        {
            wf_b2i_fail(m, WF_B2I_ERR_FRAME, "frame operand runs past the spill slots");
        }
        else
        {
            memcpy(&x.v, m->spill + at.spill, bytes);
            memcpy(&x.undef, m->spill_sh + at.spill, bytes);
        }
    }
    else if (m->st.res->ok)
    {
        (void)wf_interp_mem_read_sh(&m->st, at.addr, (uint8_t*)&x.v, (uint8_t*)&x.undef, bytes);
    }
    return x;
}

static void wf_b2i_store(WfB2iMachine* m, WfB2iMem at, WfB2iVal x, uint32_t bytes)
{
    if (m->st.res->ok && at.in_spill)
    {
        const WfB2iFrame* const fr = wf_b2i_top(m);
        if (at.spill + bytes > fr->spill_base + fr->spill_bytes)
        {
            wf_b2i_fail(m, WF_B2I_ERR_FRAME, "frame operand runs past the spill slots");
        }
        else
        {
            memcpy(m->spill + at.spill, &x.v, bytes);
            memcpy(m->spill_sh + at.spill, &x.undef, bytes);
        }
    }
    else if (m->st.res->ok)
    {
        (void)wf_interp_mem_write_sh(&m->st, at.addr, (const uint8_t*)&x.v, (const uint8_t*)&x.undef, bytes);
    }
}

// The second operand of a register form in src1 (a folded spill slot, READ bytes of it) or a folded load at src1 and idx.
static WfB2iVal wf_b2i_src1(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t read)
{
    WfB2iVal x = wf_b2i_undef();
    if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
    {
        x = wf_b2i_load(m, wf_b2i_folded_place(m, pm, pm->src1_reg, pm->idx_reg), read);
    }
    else
    {
        x = wf_b2i_reg(m, pm->src1_reg, read);
    }
    return x;
}

// The one operand of a conversion or an extension: src0, or a folded load at src0 and src1.
static WfB2iVal wf_b2i_src0(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t read)
{
    WfB2iVal x = wf_b2i_undef();
    if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
    {
        x = wf_b2i_load(m, wf_b2i_folded_place(m, pm, pm->src0_reg, pm->src1_reg), read);
    }
    else
    {
        x = wf_b2i_reg(m, pm->src0_reg, read);
    }
    return x;
}

// ---------------------------------------------------------------------------
// 4. Typed values: calls, returns and what the C library reads
// ---------------------------------------------------------------------------

// Whether B2 passes TY as the System V ABI does (psABI 3.2.3): __int128 goes in two INTEGER registers there, long double
// in memory and a mask in an INTEGER register. An aggregate is B2's own: one INTEGER value.
static bool wf_b2i_abi_type(uint8_t ty)
{
    return ty != WF_IR_TY_I128 && ty != WF_IR_TY_F80 && !wf_ir_type_is_mask(ty) && !wf_ir_type_is_vec(ty);
}

static bool wf_b2i_is_sse(uint8_t ty)
{
    return ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64;
}

// Counts the arguments placed so far.
typedef struct WfB2iAbi WfB2iAbi;
struct WfB2iAbi
{
    uint32_t gprs;
    uint32_t xmms;
    uint32_t stack;
};

// The next argument's register, or REG_NONE and its eightbyte on the stack in *SLOT.
static uint8_t wf_b2i_next_arg(WfB2iAbi* abi, uint8_t ty, uint32_t* slot)
{
    static const uint8_t integer[6] = {
        BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_R8, BUSTER_WF_B2_GPR_R9,
    };
    uint8_t reg = BUSTER_WF_B2_REG_NONE;
    if (wf_b2i_is_sse(ty) && abi->xmms < 8u)
    {
        reg = (uint8_t)(BUSTER_WF_B2_XMM_BASE + abi->xmms);
        abi->xmms += 1u;
    }
    else if (!wf_b2i_is_sse(ty) && abi->gprs < 6u)
    {
        reg = integer[abi->gprs];
        abi->gprs += 1u;
    }
    else
    {
        *slot = abi->stack;
        abi->stack += 1u;
    }
    return reg;
}

static uint32_t wf_b2i_type_bytes(uint8_t ty)
{
    return ty == WF_IR_TY_AGG ? 8u : wf_ir_type_bytes(ty);
}

// X as a value of type TY.
static WfInterpVal wf_b2i_typed(WfB2iMachine* m, WfB2iVal x, uint8_t ty)
{
    WfInterpVal out;
    memset(&out, 0, sizeof(out));
    out.ty = ty;
    if (ty == WF_IR_TY_AGG)
    {
        const uint64_t token = (uint64_t)x.v;
        const uint32_t at = (uint32_t)token;
        if ((x.undef & wf_b2i_mask(8u)) != 0u || (token & BUSTER_WF_INTERP_TAG_MASK) != BUSTER_WF_B2I_TAG_AGG || at >= m->agg_count)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "register holds no aggregate");
        }
        else
        {
            out = m->aggs[at];
        }
    }
    else if (ty != WF_IR_TY_VOID)
    {
        const uint32_t bytes = wf_b2i_type_bytes(ty);
        const WfB2iVal low = wf_b2i_low(x, bytes);
        if (ty == WF_IR_TY_I1 && low.undef == 0u && low.v > 1u)
        {
            wf_b2i_fail(m, WF_B2I_ERR_BOOL, "an i1's byte is neither 0 nor 1");
        }
        (void)wf_interp_bytes_to_val(&m->st, ty, (const uint8_t*)&low.v, (const uint8_t*)&low.undef, bytes, &out);
    }
    return out;
}

static WfB2iVal wf_b2i_agg_token(WfB2iMachine* m, const WfInterpVal* val)
{
    WfB2iVal token = wf_b2i_undef();
    if (m->agg_count == m->agg_cap)
    {
        const uint32_t cap = m->agg_cap == 0u ? 256u : m->agg_cap * 2u;
        WfInterpVal* const grown = (WfInterpVal*)realloc(m->aggs, (size_t)cap * sizeof(WfInterpVal));
        if (grown != NULL)
        {
            m->aggs = grown;
            m->agg_cap = cap;
        }
    }
    if (m->agg_count < m->agg_cap)
    {
        m->aggs[m->agg_count] = *val;
        token = wf_b2i_const(BUSTER_WF_B2I_TAG_AGG | m->agg_count);
        m->agg_count += 1u;
    }
    else
    {
        wf_b2i_fail(m, WF_INTERP_ERR_OOM, "aggregate table allocation failed");
    }
    return token;
}

static WfB2iVal wf_b2i_untyped(WfB2iMachine* m, const WfInterpVal* val)
{
    WfB2iVal x = wf_b2i_const(0u);
    uint32_t n = 0u;
    if (val->ty == WF_IR_TY_AGG)
    {
        x = wf_b2i_agg_token(m, val);
    }
    else if (val->ty != WF_IR_TY_VOID)
    {
        (void)wf_interp_val_to_bytes(&m->st, val, (uint8_t*)&x.v, (uint8_t*)&x.undef, &n);
    }
    return x;
}

// ---------------------------------------------------------------------------
// 5. Calls and returns
// ---------------------------------------------------------------------------

// System V x86-64 psABI 3.2.1: a function returns with rbx, rbp, rsp and r12 to r15 as it found them.
static bool wf_b2i_callee_saved(uint32_t r)
{
    return r == BUSTER_WF_B2_GPR_RBX || (r >= BUSTER_WF_B2_GPR_R12 && r <= BUSTER_WF_B2_GPR_R15);
}

static void wf_b2i_enter_block(WfB2iMachine* m, uint32_t b)
{
    WfB2iFrame* const fr = wf_b2i_top(m);
    const WfOptB2FuncOut* const out = &m->outs[fr->func_idx];
    fr->block = b;
    fr->edge_to = BUSTER_WF_IR_BB_NONE;
    fr->ops = out->pmops + out->bb_pmop_off[b];
    fr->certs = out->pcerts + out->bb_pmop_off[b];
    fr->count = out->bb_pmop_cnt[b];
    fr->at = 0u;
}

// Starts function FI, whose arguments are in the registers and in m->arg_stack. ARGS has the same as typed values, which
// va_arg reads: B2 has no register save area yet.
static void wf_b2i_enter(WfB2iMachine* m, uint32_t fi, const WfInterpVal* args, uint32_t argc)
{
    if (wf_interp_push_frame_ex(&m->st, fi, args, argc, BUSTER_WF_IR_VAL_NONE, 0u))
    {
        const WfOptB2FuncOut* const out = &m->outs[fi];
        const WfB2iFunc* const f = &m->funcs[fi];
        WfB2iFrame* const fr = wf_b2i_top(m);
        const WfB2iFrame* const caller = m->st.depth > 1u ? fr - 1 : NULL;
        memset(fr, 0, sizeof(*fr));
        fr->func_idx = fi;
        fr->alloca_base = caller != NULL ? caller->alloca_base + m->funcs[caller->func_idx].alloca_count : 0u;
        fr->spill_base = caller != NULL ? caller->spill_base + caller->spill_bytes : 0u;
        fr->spill_bytes = out->frame_bytes > f->spill_top ? out->frame_bytes - f->spill_top : 0u;
        fr->params_open = true;
        memcpy(m->in_reg, m->reg, sizeof(m->in_reg));
        for (uint64_t set = m->arg_stack_set; set != 0u; set &= set - 1u)
        {
            m->in_stack[__builtin_ctzll(set)] = m->arg_stack[__builtin_ctzll(set)];
        }
        m->in_stack_set = m->arg_stack_set;
        m->arg_stack_set = 0u;
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            if (wf_b2i_callee_saved(r))
            {
                fr->kept[r] = m->reg[r];
            }
            m->reg[r] = wf_b2i_undef();
        }
        wf_b2i_lose_flags(m);
        if (out->pmops == NULL)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "function without operations");
        }
        else if (f->stray_alloca)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "static alloca outside the entry block");
        }
        else if (fr->spill_base + fr->spill_bytes > BUSTER_WF_B2I_SPILL_CAP || fr->alloca_base + f->alloca_count > m->alloca_cap)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_OOM, "machine stack exhausted");
        }
        else
        {
            memset(m->spill + fr->spill_base, 0, fr->spill_bytes);
            memset(m->spill_sh + fr->spill_base, 0xFF, fr->spill_bytes);
            wf_b2i_enter_block(m, 0u);
        }
    }
}

// What a call leaves: the callee-saved registers, and its result in rax or xmm0.
static void wf_b2i_after_call(WfB2iMachine* m, uint8_t ret_ty, WfB2iVal result)
{
    for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
    {
        if (!wf_b2i_callee_saved(r))
        {
            m->reg[r] = wf_b2i_undef();
        }
    }
    wf_b2i_lose_flags(m);
    if (ret_ty != WF_IR_TY_VOID)
    {
        const uint8_t r = wf_b2i_is_sse(ret_ty) ? (uint8_t)BUSTER_WF_B2_XMM_BASE : (uint8_t)BUSTER_WF_B2_GPR_RAX;
        wf_b2i_set_low(m, r, result, wf_b2i_type_bytes(ret_ty));
    }
}

static void wf_b2i_call_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptModule* const mod = m->st.mod;
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint32_t off = wf_ir_aux_lo(fn->aux[row].imm_u64);
    const uint32_t count = wf_ir_aux_hi(fn->aux[row].imm_u64);
    const uint8_t ret_ty = fn->insts[row].ty;
    bool abi = count <= BUSTER_WF_B2I_MAX_ARGS && wf_b2i_abi_type(ret_ty);
    for (uint32_t k = 0u; k < count && abi; k += 1u)
    {
        abi = wf_b2i_abi_type(fn->insts[fn->call_args[off + k]].ty);
    }
    // The target is read where the call stands; the arguments then land in their registers together.
    const WfB2iVal target = pm->op == WF_MOP2_CALL_IND ? wf_b2i_reg(m, pm->src0_reg, 8u)
                                                       : wf_b2i_const(wf_b2i_symbol_address(m, (uint32_t)pm->imm32));
    for (uint32_t r = 0u; r < BUSTER_WF_B2I_ARG_REGS; r += 1u)
    {
        if (((m->arg_reg_set >> r) & 1u) != 0u)
        {
            wf_b2i_set(m, (uint8_t)r, m->arg_reg[r]);
        }
    }
    m->arg_reg_set = 0u;
    WfInterpVal args[BUSTER_WF_B2I_MAX_ARGS];
    WfB2iAbi at = { 0u, 0u, 0u };
    for (uint32_t k = 0u; k < count && abi && m->st.res->ok; k += 1u)
    {
        const uint8_t ty = fn->insts[fn->call_args[off + k]].ty;
        uint32_t slot = 0u;
        const uint8_t reg = wf_b2i_next_arg(&at, ty, &slot);
        const bool given = reg != BUSTER_WF_B2_REG_NONE || (slot < BUSTER_WF_B2I_MAX_ARGS && ((m->arg_stack_set >> slot) & 1u) != 0u);
        const WfB2iVal x = reg != BUSTER_WF_B2_REG_NONE ? m->reg[reg] : (given ? m->arg_stack[slot] : wf_b2i_undef());
        args[k] = wf_b2i_typed(m, x, ty);
    }
    const uint64_t tag = (uint64_t)target.v & BUSTER_WF_INTERP_TAG_MASK;
    const uint32_t callee = (uint32_t)target.v;
    if (!abi)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "call passes or returns a type that B2 does not pass as the ABI does");
    }
    else if (target.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "indirect call target");
    }
    else if (m->st.res->ok && tag == BUSTER_WF_INTERP_TAG_FN && callee < mod->func_count)
    {
        wf_b2i_enter(m, callee, args, count);
    }
    else if (m->st.res->ok && tag == BUSTER_WF_INTERP_TAG_EXTFN && callee < mod->sym_count)
    {
        WfInterpVal ret;
        if (wf_interp_call_extern(&m->st, callee, ret_ty, args, count, &ret))
        {
            wf_b2i_after_call(m, ret_ty, wf_b2i_untyped(m, &ret));
        }
        m->arg_stack_set = 0u;
    }
    else
    {
        wf_b2i_fail(m, WF_INTERP_ERR_BAD_FN_PTR, "call through no function's address");
    }
}

// RET's value goes to rax or xmm0, which the encoder does (c_wavefront_opt_b2_verify.c).
static void wf_b2i_ret_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint16_t saved = m->outs[fr->func_idx].callee_saved_mask;
    const bool has_value = pm->src0_reg != BUSTER_WF_B2_REG_NONE;
    const uint8_t ty = has_value ? fn->ret_ty : (uint8_t)WF_IR_TY_VOID;
    const WfB2iVal value = has_value && wf_b2i_abi_type(ty) ? wf_b2i_reg(m, pm->src0_reg, wf_b2i_type_bytes(ty)) : wf_b2i_const(0u);
    if (!wf_b2i_abi_type(ty))
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "return of a type that B2 does not return as the ABI does");
    }
    if (has_value && (pm->src0_reg < BUSTER_WF_B2_XMM_BASE) == wf_b2i_is_sse(ty))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "returned value in a register of the other class");
    }
    for (uint32_t r = 0u; r < 16u && m->st.res->ok; r += 1u)
    {
        if (wf_b2i_callee_saved(r))
        {
            if (((fr->written >> r) & 1u) != 0u && ((saved >> r) & 1u) == 0u)
            {
                wf_b2i_fail(m, WF_B2I_ERR_CALLEE_SAVED, "returns with a callee-saved register changed and not saved");
            }
            m->reg[r] = fr->kept[r];
        }
    }
    const WfInterpVal typed = m->st.depth == 1u && m->st.res->ok ? wf_b2i_typed(m, value, ty) : (WfInterpVal){ .ty = WF_IR_TY_VOID };
    if (m->st.depth == 1u && m->st.res->ok && ty != WF_IR_TY_VOID && wf_interp_val_undef(&m->st, &typed))
    {
        wf_interp_refuse_undef(&m->st, "entry function return value");
    }
    if (m->st.res->ok)
    {
        wf_interp_pop_frame(&m->st);
        if (m->st.depth == 0u)
        {
            wf_interp_set_result(m->st.res, &typed);
        }
        else
        {
            wf_b2i_after_call(m, ty, value);
        }
    }
}

// The entry's PARAM_INs read the registers and the stack as the call left them. The operation has no field for the
// parameter's number, nor for the slot of a spilled one: the selected operation and the certificate have them.
static void wf_b2i_param_op(WfB2iMachine* m, const WfOptPhysMop* pm, const WfOptPhysCert* pc, uint32_t number)
{
    const WfOptModule* const mod = m->st.mod;
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    WfB2iAbi at = { 0u, 0u, 0u };
    uint8_t reg = BUSTER_WF_B2_REG_NONE;
    uint32_t slot = 0u;
    bool abi = number < fn->param_count;
    for (uint32_t k = 0u; k <= number && abi; k += 1u)
    {
        const uint8_t ty = mod->param_tys[fn->param_off + k];
        abi = wf_b2i_abi_type(ty);
        reg = wf_b2i_next_arg(&at, ty, &slot);
    }
    if (!abi)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "parameter of a type that B2 does not pass as the ABI does");
    }
    else if (!fr->params_open)
    {
        wf_b2i_fail(m, WF_B2I_ERR_CONTROL, "parameter read after another operation");
    }
    else
    {
        const bool given = slot < BUSTER_WF_B2I_MAX_ARGS && ((m->in_stack_set >> slot) & 1u) != 0u;
        const WfB2iVal x = reg != BUSTER_WF_B2_REG_NONE ? m->in_reg[reg] : (given ? m->in_stack[slot] : wf_b2i_undef());
        if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
        {
            wf_b2i_set_low(m, pm->dst_reg, x, pm->width);
        }
        else
        {
            const int32_t disp = -(int32_t)(m->funcs[fr->func_idx].spill_top + ((uint32_t)pc->slot + 1u) * 16u);
            wf_b2i_store(m, wf_b2i_frame_place(m, disp), x, pm->width);
        }
    }
}

// ---------------------------------------------------------------------------
// 6. Integer operations
// ---------------------------------------------------------------------------

enum WfB2iAlu
{
    WF_B2I_ADD = 0,
    WF_B2I_SUB = 1,
    WF_B2I_MUL = 2,
    WF_B2I_AND = 3,
    WF_B2I_OR = 4,
    WF_B2I_XOR = 5,
};

static WfB2iVal wf_b2i_alu(WfB2iMachine* m, uint32_t kind, WfB2iVal a, WfB2iVal b, uint32_t bytes)
{
    WfB2iVal r = wf_b2i_undef();
    switch (kind)
    {
        case WF_B2I_ADD:
            r = wf_b2i_add(a, b, bytes);
            wf_b2i_add_flags(m, a, b, bytes);
            break;
        case WF_B2I_SUB:
            r = wf_b2i_sub(a, b, bytes);
            wf_b2i_sub_flags(m, a, b, bytes);
            break;
        case WF_B2I_MUL:
            r = wf_b2i_mul(a, b, bytes);
            wf_b2i_lose_flags(m);
            break;
        default:
            r = kind == WF_B2I_AND ? wf_b2i_and(a, b) : (kind == WF_B2I_OR ? wf_b2i_or(a, b) : wf_b2i_xor(a, b));
            wf_b2i_logic_flags(m, r, bytes);
            break;
    }
    return r;
}

// ADD to XOR, each with a register, an immediate or a memory operand. IMUL alone takes a third operand, with an
// immediate.
_Static_assert(WF_MOP2_ADD_RR == 16 && WF_MOP2_SUB_RR == 19 && WF_MOP2_MUL_RR == 22 && WF_MOP2_AND_RR == 25 &&
                   WF_MOP2_OR_RR == 28 && WF_MOP2_XOR_RR == 31 && WF_MOP2_XOR_RM == 33,
               "ADD, SUB, MUL, AND, OR and XOR have three forms each, in this order");
static void wf_b2i_alu_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t kind = (uint32_t)(pm->op - WF_MOP2_ADD_RR) / 3u;
    const uint32_t form = (uint32_t)(pm->op - WF_MOP2_ADD_RR) % 3u;
    const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
    WfB2iVal b = wf_b2i_imm(pm->disp, bytes);
    if (form == 2u && pm->width < 4u)
    {
        // An 8- or 16-bit instruction reads no more memory than its width.
        b = wf_b2i_src1(m, pm, pm->width);
        b.undef |= ~wf_b2i_mask(pm->width);
    }
    else if (form != 1u)
    {
        b = wf_b2i_src1(m, pm, bytes);
    }
    const WfB2iVal a = wf_b2i_reg(m, pm->op == WF_MOP2_MUL_RI ? pm->src0_reg : pm->dst_reg, bytes);
    wf_b2i_set(m, pm->dst_reg, wf_b2i_alu(m, kind, a, b, bytes));
}

// Memory op= register or immediate, WIDTH bytes of it.
static void wf_b2i_rmw_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    static const uint8_t kinds[5] = { WF_B2I_ADD, WF_B2I_SUB, WF_B2I_AND, WF_B2I_OR, WF_B2I_XOR };
    const bool has_imm = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    if (has_imm && (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "one field for an immediate and a symbol");
    }
    const WfB2iMem at = wf_b2i_place(m, pm, pm->src0_reg, pm->src1_reg, (uint32_t)pm->imm32);
    const WfB2iVal b = has_imm ? wf_b2i_imm(pm->imm32, pm->width) : wf_b2i_reg(m, pm->idx_reg, pm->width);
    const WfB2iVal a = wf_b2i_load(m, at, pm->width);
    wf_b2i_store(m, at, wf_b2i_alu(m, kinds[pm->op - WF_MOP2_RMW_ADD], a, b, pm->width), pm->width);
}

static void wf_b2i_shift_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const bool by_imm = pm->op >= WF_MOP2_SHL_RI;
    const uint32_t kind = by_imm ? (uint32_t)(pm->op - WF_MOP2_SHL_RI) : (uint32_t)(pm->op - WF_MOP2_SHLX);
    const uint32_t bytes = kind == WF_B2I_SHL ? wf_b2i_alu_bytes(pm->width) : pm->width;
    if (by_imm)
    {
        const WfB2iVal a = wf_b2i_reg(m, pm->dst_reg, bytes);
        wf_b2i_set_part(m, pm->dst_reg, wf_b2i_shift_by(kind, a, wf_b2i_const((uint32_t)pm->disp), bytes), bytes);
        wf_b2i_lose_flags(m);
    }
    else if (bytes < 4u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "no 8- or 16-bit SHRX or SARX");
    }
    else
    {
        const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
        const WfB2iVal count = wf_b2i_reg(m, pm->src1_reg, bytes);
        wf_b2i_set(m, pm->dst_reg, wf_b2i_low(wf_b2i_shift_by(kind, a, count, bytes), bytes));
    }
}

// ANDN, BLSR and BLSI. Their flags are of no use to B2, so a reader fails.
static void wf_b2i_bmi_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
    const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
    WfB2iVal r = wf_b2i_undef();
    if (pm->op == WF_MOP2_ANDN)
    {
        r = wf_b2i_and(wf_b2i_not(a, bytes), wf_b2i_reg(m, pm->src1_reg, bytes));
    }
    else if (pm->op == WF_MOP2_BLSR)
    {
        r = wf_b2i_and(a, wf_b2i_sub(a, wf_b2i_const(1u), bytes));
    }
    else
    {
        r = wf_b2i_and(a, wf_b2i_sub(wf_b2i_const(0u), a, bytes));
    }
    wf_b2i_set(m, pm->dst_reg, r);
    wf_b2i_lose_flags(m);
}

// CDQ or CQO (or a cleared edx), then IDIV or DIV: the dividend in rax, the quotient there, the remainder in rdx. The
// divisor is read after rdx is written.
static void wf_b2i_div_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const bool is_signed = pm->op == WF_MOP2_IDIV || pm->op == WF_MOP2_IREM;
    const uint32_t bytes = pm->width;
    if (bytes != 4u && bytes != 8u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "division of a width other than 4 and 8 bytes");
    }
    else
    {
        const WfB2iVal a = wf_b2i_reg(m, BUSTER_WF_B2_GPR_RAX, bytes);
        const bool negative = is_signed && wf_b2i_sign(a.v, bytes);
        WfB2iVal high = wf_b2i_const(negative ? wf_b2i_mask(bytes) : 0u);
        high.undef = is_signed && a.undef != 0u ? wf_b2i_mask(bytes) : 0u;
        wf_b2i_set(m, BUSTER_WF_B2_GPR_RDX, high);
        const WfB2iVal b = wf_b2i_reg(m, pm->src1_reg, bytes);
        const __int128_t sa = (__int128_t)wf_b2i_sext(a, bytes, 16u).v;
        const __int128_t sb = (__int128_t)wf_b2i_sext(b, bytes, 16u).v;
        const bool overflow = is_signed && sb == -1 && a.v == (wf_b2i_mask(bytes) >> 1) + 1u;
        if (b.undef != 0u)
        {
            wf_interp_refuse_undef(&m->st, "divisor");
        }
        else if (b.v == 0u || (overflow && a.undef == 0u))
        {
            wf_b2i_fail(m, WF_B2I_ERR_DIVIDE, "divide error");
        }
        else
        {
            const WfB2iVal quotient = {
                .v = (is_signed ? (__uint128_t)(overflow ? sa : sa / sb) : a.v / b.v) & wf_b2i_mask(bytes),
                .undef = a.undef != 0u ? wf_b2i_mask(bytes) : 0u,
            };
            const WfB2iVal rest = {
                .v = (is_signed ? (__uint128_t)(overflow ? 0 : sa % sb) : a.v % b.v) & wf_b2i_mask(bytes),
                .undef = quotient.undef,
            };
            wf_b2i_set(m, BUSTER_WF_B2_GPR_RAX, quotient);
            wf_b2i_set(m, BUSTER_WF_B2_GPR_RDX, rest);
            wf_b2i_lose_flags(m);
        }
    }
}

static void wf_b2i_compare_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = pm->width;
    const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
    const bool by_imm = pm->op == WF_MOP2_CMP_RI || pm->op == WF_MOP2_TEST_RI;
    const WfB2iVal b = by_imm ? wf_b2i_imm(pm->disp, bytes) : wf_b2i_src1(m, pm, bytes);
    if (bytes == 0u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "comparison without a width");
    }
    else if (pm->op == WF_MOP2_TEST_RR || pm->op == WF_MOP2_TEST_RI)
    {
        wf_b2i_logic_flags(m, wf_b2i_and(a, b), bytes);
    }
    else
    {
        wf_b2i_sub_flags(m, a, b, bytes);
    }
}

// The destination keeps its value when the condition does not hold; a 32-bit CMOV clears its upper half either way. A
// vector register has no CMOV: the encoder needs a branch there.
static void wf_b2i_cmov_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
    const WfB2iVal b = wf_b2i_src1(m, pm, bytes);
    const WfB2iVal a = wf_b2i_reg(m, pm->dst_reg, bytes);
    bool defined = false;
    const bool holds = wf_b2i_cond(m, wf_b2_unpack_cc(pm->cc_scale), &defined);
    wf_b2i_set(m, pm->dst_reg, defined ? (holds ? b : a) : wf_b2i_undef());
}

// ---------------------------------------------------------------------------
// 7. Extensions, conversions and floating point
// ---------------------------------------------------------------------------

static float wf_b2i_f32(WfB2iVal x)
{
    const uint32_t bits = (uint32_t)x.v;
    float f = 0.0f;
    memcpy(&f, &bits, 4u);
    return f;
}

static double wf_b2i_f64(WfB2iVal x)
{
    const uint64_t bits = (uint64_t)x.v;
    double d = 0.0;
    memcpy(&d, &bits, 8u);
    return d;
}

static WfB2iVal wf_b2i_from_f32(float f, bool undef)
{
    uint32_t bits = 0u;
    memcpy(&bits, &f, 4u);
    return undef ? wf_b2i_undef() : wf_b2i_const(bits);
}

static WfB2iVal wf_b2i_from_f64(double d, bool undef)
{
    uint64_t bits = 0u;
    memcpy(&bits, &d, 8u);
    return undef ? wf_b2i_undef() : wf_b2i_const(bits);
}

static bool wf_b2i_real_width(WfB2iMachine* m, uint32_t bytes)
{
    const bool ok = bytes == 4u || bytes == 8u;
    if (!ok)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "long double arithmetic, which SSE does not have");
    }
    return ok;
}

// The scalar instructions leave the upper part of the register to their first operand or to the destination, by their
// encoding, so nothing may read it.
static void wf_b2i_float_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = pm->width;
    if (wf_b2i_real_width(m, bytes))
    {
        const uint32_t kind = (uint32_t)(pm->op - WF_MOP2_FADD_RR) / 2u;
        const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
        const WfB2iVal b = wf_b2i_src1(m, pm, bytes);
        const bool undef = (a.undef | b.undef) != 0u;
        WfB2iVal r = wf_b2i_undef();
        if (bytes == 4u)
        {
            const float x = wf_b2i_f32(a);
            const float y = wf_b2i_f32(b);
            r = wf_b2i_from_f32(kind == 0u ? x + y : (kind == 1u ? x - y : (kind == 2u ? x * y : x / y)), undef);
        }
        else
        {
            const double x = wf_b2i_f64(a);
            const double y = wf_b2i_f64(b);
            r = wf_b2i_from_f64(kind == 0u ? x + y : (kind == 1u ? x - y : (kind == 2u ? x * y : x / y)), undef);
        }
        wf_b2i_set_low(m, pm->dst_reg, r, bytes);
    }
}

static void wf_b2i_float_unary_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = pm->width;
    if (wf_b2i_real_width(m, bytes))
    {
        const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
        WfB2iVal r = wf_b2i_undef();
        if (pm->op == WF_MOP2_FNEG)
        {
            r = wf_b2i_xor(a, wf_b2i_const((__uint128_t)1u << (8u * bytes - 1u)));
        }
        else
        {
            const WfB2iVal b = wf_b2i_reg(m, pm->src1_reg, bytes);
            const WfB2iVal c = wf_b2i_reg(m, pm->idx_reg, bytes);
            const bool undef = (a.undef | b.undef | c.undef) != 0u;
            r = bytes == 4u ? wf_b2i_from_f32(fmaf(wf_b2i_f32(a), wf_b2i_f32(b), wf_b2i_f32(c)), undef)
                            : wf_b2i_from_f64(fma(wf_b2i_f64(a), wf_b2i_f64(b), wf_b2i_f64(c)), undef);
        }
        wf_b2i_set_low(m, pm->dst_reg, r, bytes);
    }
}

static void wf_b2i_ucomis_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t bytes = pm->width;
    if (wf_b2i_real_width(m, bytes))
    {
        const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
        const WfB2iVal b = wf_b2i_src1(m, pm, bytes);
        const bool narrow = bytes == 4u;
        wf_b2i_ucomis_flags(m, narrow ? (double)wf_b2i_f32(a) : wf_b2i_f64(a), narrow ? (double)wf_b2i_f32(b) : wf_b2i_f64(b),
                            (a.undef | b.undef) != 0u);
    }
}

static void wf_b2i_extend_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t from = wf_b2_unpack_cc(pm->cc_scale);
    const bool is_signed = pm->op == WF_MOP2_SEXT_RR || pm->op == WF_MOP2_SEXT_RM;
    if (from != 1u && from != 2u && from != 4u && from != 8u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "extension without its source's width");
    }
    else
    {
        const WfB2iVal a = wf_b2i_src0(m, pm, from);
        wf_b2i_set(m, pm->dst_reg, is_signed ? wf_b2i_sext(a, from, wf_b2i_alu_bytes(pm->width)) : a);
    }
}

// The width of a conversion's source: the operation's own field, or the IR's type where B2 leaves it empty.
static uint32_t wf_b2i_source_bytes(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint32_t named = wf_b2_unpack_cc(pm->cc_scale);
    return named != 0u ? named : wf_ir_type_bytes(fn->insts[fn->insts[row].op0].ty);
}

// Between float and double.
static void wf_b2i_resize_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const uint32_t from = wf_b2i_source_bytes(m, pm, row);
    if (wf_b2i_real_width(m, from) && wf_b2i_real_width(m, pm->width))
    {
        const WfB2iVal a = wf_b2i_src0(m, pm, from);
        const double x = from == 4u ? (double)wf_b2i_f32(a) : wf_b2i_f64(a);
        const WfB2iVal r = pm->width == 4u ? wf_b2i_from_f32((float)x, a.undef != 0u) : wf_b2i_from_f64(x, a.undef != 0u);
        wf_b2i_set_low(m, pm->dst_reg, r, pm->width);
    }
}

// CVTSI2SS and CVTSI2SD convert 4 or 8 bytes; from an unsigned integer or an __int128 takes several instructions.
static void wf_b2i_int_to_float_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const uint32_t from = wf_b2i_source_bytes(m, pm, row);
    const bool is_signed = pm->op != WF_MOP2_UITOFP;
    if (from < 4u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "no conversion from an 8- or 16-bit integer to floating point");
    }
    else if (wf_b2i_real_width(m, pm->width))
    {
        const WfB2iVal a = wf_b2i_src0(m, pm, from);
        const __int128_t s = (__int128_t)wf_b2i_sext(a, from, 16u).v;
        const bool undef = a.undef != 0u;
        const WfB2iVal r = pm->width == 4u ? wf_b2i_from_f32(is_signed ? (float)s : (float)a.v, undef)
                                           : wf_b2i_from_f64(is_signed ? (double)s : (double)a.v, undef);
        wf_b2i_set_low(m, pm->dst_reg, r, pm->width);
    }
}

// CVTTSS2SI and CVTTSD2SI give the most negative integer for a value out of range. A conversion to an unsigned integer
// or an __int128 takes several instructions, which agree in range alone.
static void wf_b2i_float_to_int_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const uint32_t from = wf_b2i_source_bytes(m, pm, row);
    if (wf_b2i_real_width(m, from))
    {
        const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
        const WfB2iVal a = wf_b2i_src0(m, pm, from);
        const double x = from == 4u ? (double)wf_b2i_f32(a) : wf_b2i_f64(a);
        const double limit = ldexp(1.0, (int)(8u * bytes) - 1);
        const bool is_signed = pm->op == WF_MOP2_FPTOSI;
        const bool in_range = is_signed ? x > -limit - (bytes == 4u ? 1.0 : 0.0) && x < limit : x > -1.0 && x < 2.0 * limit;
        const bool lowest = is_signed && x == -limit;
        WfB2iVal r = wf_b2i_const((__uint128_t)1u << (8u * bytes - 1u));
        if (a.undef != 0u || (!in_range && !lowest && (!is_signed || bytes == 16u)))
        {
            r = wf_b2i_undef();
        }
        else if (in_range)
        {
            r = wf_b2i_const((is_signed ? (__uint128_t)(__int128_t)x : (__uint128_t)(x < 0.0 ? 0.0 : x)) & wf_b2i_mask(bytes));
        }
        wf_b2i_set(m, pm->dst_reg, r);
    }
}

// ---------------------------------------------------------------------------
// 8. Memory, aggregates, atomics and varargs
// ---------------------------------------------------------------------------

static bool wf_b2i_is_volatile(const WfOptFunc* fn, uint32_t row)
{
    return (fn->insts[row].flags & BUSTER_WF_IR_F_VOLATILE) != 0u;
}

static void wf_b2i_trace(WfB2iMachine* m, uint8_t kind, uint32_t row, uint32_t size, uint64_t addr, uint64_t v0, uint64_t v1)
{
    if (m->st.res->ok)
    {
        const uint16_t flags = wf_b2i_fn(m)->insts[row].flags;
        const bool atomic = kind != WF_TRACE_VOLATILE_LOAD && kind != WF_TRACE_VOLATILE_STORE;
        wf_interp_trace_push(&m->st, kind, atomic ? wf_ir_get_mo(flags) : 0u, (uint16_t)size, 0u, addr, v0, v1);
    }
}

// MOVZX for 1 and 2 bytes, MOV, MOVSS or MOVSD for 4 and 8: all clear the rest of the register.
static void wf_b2i_load_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfB2iMem at = wf_b2i_place(m, pm, pm->src0_reg, pm->src1_reg, (uint32_t)pm->imm32);
    const WfB2iVal x = wf_b2i_load(m, at, pm->width);
    if (m->st.res->ok)
    {
        wf_b2i_set(m, pm->dst_reg, x);
        if (wf_b2i_is_volatile(wf_b2i_fn(m), row))
        {
            wf_b2i_trace(m, WF_TRACE_VOLATILE_LOAD, row, pm->width, at.addr, (uint64_t)x.v, 0u);
        }
    }
}

static void wf_b2i_store_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const bool has_imm = pm->op == WF_MOP2_STORE_MI;
    if (has_imm && (pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "one field for an immediate and a symbol");
    }
    const WfB2iMem at = wf_b2i_place(m, pm, pm->src0_reg, pm->src1_reg, (uint32_t)pm->imm32);
    const WfB2iVal x = has_imm ? wf_b2i_imm(pm->imm32, pm->width) : wf_b2i_reg(m, pm->idx_reg, pm->width);
    wf_b2i_store(m, at, x, pm->width);
    if (wf_b2i_is_volatile(wf_b2i_fn(m), row))
    {
        wf_b2i_trace(m, WF_TRACE_VOLATILE_STORE, row, pm->width, at.addr, (uint64_t)x.v, 0u);
    }
}

// An address in a register, defined.
static uint64_t wf_b2i_pointer(WfB2iMachine* m, uint8_t r, const char* what)
{
    const WfB2iVal p = wf_b2i_reg(m, r, 8u);
    if (p.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, what);
    }
    return (uint64_t)p.v;
}

static void wf_b2i_block_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const bool fill = pm->op == WF_MOP2_MEMSET;
    const uint64_t dst = wf_b2i_pointer(m, pm->src0_reg, "block destination");
    const WfB2iVal len = wf_b2i_reg(m, pm->idx_reg, wf_ir_type_bytes(fn->insts[fn->insts[row].op2].ty));
    const uint64_t src = fill ? 0u : wf_b2i_pointer(m, pm->src1_reg, "block source");
    const WfB2iVal byte = fill ? wf_b2i_reg(m, pm->src1_reg, 1u) : wf_b2i_const(0u);
    const uint32_t n = (uint32_t)len.v;
    if (len.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "block length");
    }
    if (m->st.res->ok && n != 0u)
    {
        uint8_t* const tmp = (uint8_t*)malloc((size_t)n * 2u);
        if (tmp == NULL)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_OOM, "block copy buffer allocation failed");
        }
        else
        {
            if (fill)
            {
                memset(tmp, (int)(uint8_t)byte.v, n);
                memset(tmp + n, (int)(uint8_t)byte.undef, n);
            }
            if (fill || wf_interp_mem_read_sh(&m->st, src, tmp, tmp + n, n))
            {
                (void)wf_interp_mem_write_sh(&m->st, dst, tmp, tmp + n, n);
            }
            free(tmp);
        }
    }
}

static void wf_b2i_aggregate_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t size = (uint32_t)pm->imm32;
    const uint64_t addr = wf_b2i_pointer(m, pm->src0_reg, "aggregate's address");
    WfInterpVal val;
    memset(&val, 0, sizeof(val));
    const bool store = pm->op == WF_MOP2_AGG_STORE;
    if (store)
    {
        val = wf_b2i_typed(m, wf_b2i_reg(m, pm->src1_reg, 8u), WF_IR_TY_AGG);
    }
    uint8_t* const tmp = (uint8_t*)malloc((size_t)size * 2u + 1u);
    uint32_t have = 0u;
    if (tmp == NULL)
    {
        wf_b2i_fail(m, WF_INTERP_ERR_OOM, "aggregate buffer allocation failed");
    }
    else if (m->st.res->ok && !store)
    {
        if (wf_interp_mem_read_sh(&m->st, addr, tmp, tmp + size, size))
        {
            if (wf_interp_bytes_to_val(&m->st, WF_IR_TY_AGG, tmp, tmp + size, size, &val))
            {
                wf_b2i_set(m, pm->dst_reg, wf_b2i_agg_token(m, &val));
            }
            else
            {
                wf_b2i_fail(m, WF_INTERP_ERR_OOM, "aggregate buffer exhausted");
            }
        }
    }
    else if (m->st.res->ok && val.agg_size != size)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "store of an aggregate of another size");
    }
    else if (m->st.res->ok && wf_interp_val_to_bytes(&m->st, &val, tmp, tmp + size, &have))
    {
        (void)wf_interp_mem_write_sh(&m->st, addr, tmp, tmp + size, size);
    }
    free(tmp);
}

static WfB2iVal wf_b2i_atomic_new(uint32_t sub, WfB2iVal old, WfB2iVal arg, uint32_t bytes)
{
    WfB2iVal r = arg;
    switch (sub)
    {
        case WF_IR_RMW_ADD: r = wf_b2i_add(old, arg, bytes); break;
        case WF_IR_RMW_SUB: r = wf_b2i_sub(old, arg, bytes); break;
        case WF_IR_RMW_AND: r = wf_b2i_and(old, arg); break;
        case WF_IR_RMW_OR: r = wf_b2i_or(old, arg); break;
        case WF_IR_RMW_XOR: r = wf_b2i_xor(old, arg); break;
        case WF_IR_RMW_NAND: r = wf_b2i_not(wf_b2i_and(old, arg), bytes); break;
        default: break;
    }
    return r;
}

// One thread runs, so an atomic access is an access and an event. The memory order comes from the IR: the operation has
// none, and x86-64's locked instructions satisfy every one.
static void wf_b2i_atomic_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    if (pm->op == WF_MOP2_ATOMIC_CAS)
    {
        // CMPXCHG compares with rax and leaves the old value there. The expected value lands in rax first.
        const uint32_t bytes = pm->width;
        const WfB2iVal expected = wf_b2i_reg(m, pm->src1_reg, bytes);
        wf_b2i_set_low(m, BUSTER_WF_B2_GPR_RAX, expected, bytes);
        const WfB2iMem at = { .addr = wf_b2i_pointer(m, pm->src0_reg, "cmpxchg address"), .spill = 0u, .in_spill = false };
        const WfB2iVal desired = wf_b2i_reg(m, pm->idx_reg, bytes);
        const WfB2iVal old = wf_b2i_load(m, at, bytes);
        if (expected.undef != 0u || old.undef != 0u)
        {
            wf_interp_refuse_undef(&m->st, "cmpxchg comparison");
        }
        const bool equal = old.v == expected.v;
        if (equal)
        {
            wf_b2i_store(m, at, desired, bytes);
        }
        if (m->st.res->ok)
        {
            wf_b2i_set_low(m, BUSTER_WF_B2_GPR_RAX, old, bytes);
            wf_b2i_lose_flags(m);
            if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_low(m, pm->dst_reg, old, bytes);
            }
            wf_b2i_trace(m, WF_TRACE_ATOMIC_CAS, row, equal ? 1u : 0u, at.addr, (uint64_t)old.v, (uint64_t)desired.v);
        }
    }
    else if (pm->op == WF_MOP2_FENCE)
    {
        wf_b2i_trace(m, WF_TRACE_FENCE, row, 0u, 0u, 0u, 0u);
    }
    else
    {
        // ATOMIC_STORE has no result, and so no width: the IR's value has it.
        const uint32_t bytes = pm->op == WF_MOP2_ATOMIC_STORE ? wf_ir_type_bytes(fn->insts[fn->insts[row].op1].ty) : pm->width;
        const WfB2iMem at = { .addr = wf_b2i_pointer(m, pm->src0_reg, "atomic access's address"), .spill = 0u, .in_spill = false };
        if (pm->op == WF_MOP2_ATOMIC_STORE)
        {
            const WfB2iVal x = wf_b2i_reg(m, pm->src1_reg, bytes);
            wf_b2i_store(m, at, x, bytes);
            wf_b2i_trace(m, WF_TRACE_ATOMIC_STORE, row, bytes, at.addr, (uint64_t)x.v, 0u);
        }
        else
        {
            const WfB2iVal old = wf_b2i_load(m, at, bytes);
            if (pm->op == WF_MOP2_ATOMIC_RMW)
            {
                const uint32_t sub = (uint32_t)pm->imm32;
                const WfB2iVal value = wf_b2i_atomic_new(sub, old, wf_b2i_reg(m, pm->src1_reg, bytes), bytes);
                wf_b2i_store(m, at, value, bytes);
                wf_b2i_lose_flags(m);
                wf_b2i_trace(m, WF_TRACE_ATOMIC_RMW, row, sub, at.addr, (uint64_t)old.v, (uint64_t)value.v);
            }
            else
            {
                wf_b2i_trace(m, WF_TRACE_ATOMIC_LOAD, row, bytes, at.addr, (uint64_t)old.v, 0u);
            }
            if (m->st.res->ok && pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_low(m, pm->dst_reg, old, bytes);
            }
        }
    }
}

// va_list holds what the IR interpreter's does: the frame and the next argument's number. B2's operations say no more.
static void wf_b2i_va_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint64_t list = wf_b2i_pointer(m, pm->src0_reg, "va_list address");
    const uint64_t from = pm->op == WF_MOP2_VA_COPY ? wf_b2i_pointer(m, pm->src1_reg, "va_list source") : list;
    WfInterpVaState vs = {
        .magic = BUSTER_WF_INTERP_VA_MAGIC,
        .frame_idx = m->st.depth - 1u,
        .next_arg = fn->param_count,
        .active = 1u,
    };
    const bool ok = m->st.res->ok && (pm->op == WF_MOP2_VA_START || wf_interp_mem_read(&m->st, from, (uint8_t*)&vs, (uint32_t)sizeof(vs)));
    if (ok && pm->op == WF_MOP2_VA_ARG)
    {
        const WfInterpFrame* const fr = vs.frame_idx < m->st.depth ? &m->st.frames[vs.frame_idx] : NULL;
        if (vs.magic != BUSTER_WF_INTERP_VA_MAGIC || vs.active == 0u || fr == NULL || vs.next_arg >= fr->arg_count)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_BAD_VA, "va_arg on an inactive or exhausted va_list");
        }
        else
        {
            WfInterpVal val = m->st.arg_stack[fr->arg_base + vs.next_arg];
            val.ty = fn->insts[row].ty;
            vs.next_arg += 1u;
            if (!wf_b2i_abi_type(val.ty))
            {
                wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "va_arg of a type that B2 does not pass as the ABI does");
            }
            else
            {
                wf_b2i_set_low(m, pm->dst_reg, wf_b2i_untyped(m, &val), wf_b2i_type_bytes(val.ty));
            }
        }
    }
    if (ok && m->st.res->ok)
    {
        vs.active = pm->op == WF_MOP2_VA_END ? 0u : vs.active;
        (void)wf_interp_mem_write(&m->st, list, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
    }
}

// ---------------------------------------------------------------------------
// 9. Control flow
// ---------------------------------------------------------------------------

// Leaves the block on its edge SLOT, which must lead to TARGET: first the edge's moves, one after another.
static void wf_b2i_take_edge(WfB2iMachine* m, uint32_t slot, uint32_t target)
{
    WfB2iFrame* const fr = wf_b2i_top(m);
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfOptB2FuncOut* const out = &m->outs[fr->func_idx];
    const WfOptBlock* const blk = &fn->blocks[fr->block];
    if (slot >= blk->succ_count || fn->succs[blk->succ_off + slot] != target)
    {
        wf_b2i_fail(m, WF_B2I_ERR_CONTROL, "branch to a block that is not its successor");
    }
    else if (out->edge_mop_count != 0u && out->edge_mop_cnt[blk->succ_off + slot] != 0u)
    {
        const uint32_t edge = blk->succ_off + slot;
        fr->ops = out->edge_mops + out->edge_mop_off[edge];
        fr->certs = out->edge_certs + out->edge_mop_off[edge];
        fr->count = out->edge_mop_cnt[edge];
        fr->at = 0u;
        fr->edge_to = target;
    }
    else
    {
        wf_b2i_enter_block(m, target);
    }
}

// JMP_TABLE has the default block; the cases are the IR's.
static void wf_b2i_switch_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint32_t bytes = wf_ir_type_bytes(fn->insts[fn->insts[row].op0].ty);
    const WfB2iVal index = wf_b2i_reg(m, pm->src0_reg, bytes);
    const uint32_t first = wf_ir_aux_lo(fn->aux[row].imm_u64);
    const uint32_t cases = wf_ir_aux_hi(fn->aux[row].imm_u64);
    uint32_t slot = 0u;
    uint32_t target = (uint32_t)pm->disp;
    for (uint32_t k = 0u; k < cases && slot == 0u; k += 1u)
    {
        const WfOptSwitchCase* const c = &fn->switch_cases[first + k];
        if (((__uint128_t)(__int128_t)c->value & wf_b2i_mask(bytes)) == index.v)
        {
            slot = k + 1u;
            target = c->target_bb;
        }
    }
    if (index.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "switch index");
    }
    else
    {
        wf_b2i_take_edge(m, slot, target);
    }
}

static void wf_b2i_computed_goto_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint64_t addr = wf_b2i_pointer(m, pm->src0_reg, "computed goto's target");
    const uint64_t here = BUSTER_WF_INTERP_TAG_BLOCK | ((uint64_t)fr->func_idx << 24);
    const WfOptBlock* const blk = &fn->blocks[fr->block];
    uint32_t slot = blk->succ_count;
    for (uint32_t s = 0u; s < blk->succ_count && slot == blk->succ_count; s += 1u)
    {
        slot = addr == (here | fn->succs[blk->succ_off + s]) ? s : slot;
    }
    if (m->st.res->ok)
    {
        wf_b2i_take_edge(m, slot, (uint32_t)(addr & 0xFFFFFFu));
    }
}

static void wf_b2i_branch_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    bool defined = false;
    const bool holds = wf_b2i_cond(m, wf_b2_unpack_cc(pm->cc_scale), &defined);
    if (!defined)
    {
        wf_b2i_fail(m, WF_B2I_ERR_FLAGS, "branch on undefined flags");
    }
    else
    {
        wf_b2i_take_edge(m, holds ? 0u : 1u, (uint32_t)(holds ? pm->disp : pm->imm32));
    }
}

// ---------------------------------------------------------------------------
// 10. One operation
// ---------------------------------------------------------------------------

// ARG_MOV and STK_ARG read their register where they stand; the argument lands at the call.
static void wf_b2i_argument_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfB2iVal low = wf_b2i_reg(m, pm->src0_reg, pm->width);
    const WfB2iVal x = { .v = low.v, .undef = low.undef | ~wf_b2i_mask(pm->width) };
    if (pm->op == WF_MOP2_ARG_MOV)
    {
        const uint32_t r = (uint32_t)pm->imm32;
        if (r >= BUSTER_WF_B2I_ARG_REGS)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "argument moved to no register");
        }
        else
        {
            m->arg_reg[r] = x;
            m->arg_reg_set |= UINT32_C(1) << r;
        }
    }
    else if (pm->disp < 0 || (pm->disp & 7) != 0 || (uint32_t)pm->disp / 8u >= BUSTER_WF_B2I_MAX_ARGS)
    {
        wf_b2i_fail(m, WF_B2I_ERR_FRAME, "stack argument outside the outgoing area");
    }
    else
    {
        m->arg_stack[pm->disp / 8] = x;
        m->arg_stack_set |= UINT64_C(1) << (pm->disp / 8);
    }
}

// Constants and addresses. K-Match leaves a 32-bit constant in disp, and rematerializing one leaves it in imm32.
static void wf_b2i_materialize_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row, bool inserted)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
    const uint64_t both = (uint64_t)(uint32_t)pm->disp | ((uint64_t)(uint32_t)pm->imm32 << 32);
    switch (pm->op)
    {
        case WF_MOP2_MOV_RI32:
            wf_b2i_set(m, pm->dst_reg, wf_b2i_imm(inserted ? pm->imm32 : pm->disp, bytes));
            break;
        case WF_MOP2_MOV_RI64:
            wf_b2i_set(m, pm->dst_reg, wf_b2i_low(wf_b2i_const(both), bytes));
            break;
        case WF_MOP2_MOV_FCONST:
            if (wf_b2i_real_width(m, pm->width))
            {
                wf_b2i_set_low(m, pm->dst_reg, wf_b2i_const(both), pm->width);
            }
            break;
        case WF_MOP2_LEA_RIP:
            // The operation doesn't say whether imm32 is a symbol or a block.
            if (fn->insts[row].op == WF_IR_OP_BLOCKADDR)
            {
                const uint64_t here = BUSTER_WF_INTERP_TAG_BLOCK | ((uint64_t)wf_b2i_top(m)->func_idx << 24);
                wf_b2i_set(m, pm->dst_reg, wf_b2i_const(here | (uint32_t)pm->imm32));
            }
            else
            {
                const uint64_t addr = wf_b2i_symbol_address(m, (uint32_t)pm->imm32) + (uint64_t)(int64_t)pm->disp;
                wf_b2i_set(m, pm->dst_reg, wf_b2i_const(addr));
            }
            break;
        case WF_MOP2_LEA_FRAME:
        {
            const WfB2iMem at = wf_b2i_frame_place(m, pm->disp);
            if (at.in_spill)
            {
                wf_b2i_fail(m, WF_B2I_ERR_FRAME, "address of a spill slot");
            }
            wf_b2i_set(m, pm->dst_reg, wf_b2i_const(at.addr));
            break;
        }
        default:
            wf_b2i_set(m, pm->dst_reg, wf_b2i_undef());
            break;
    }
}

// Copies, exchanges, spills and reloads.
static void wf_b2i_move_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    switch (pm->op)
    {
        case WF_MOP2_XCHG_RR:
        {
            const uint32_t bytes = pm->dst_reg < BUSTER_WF_B2_XMM_BASE ? 8u : 16u;
            const WfB2iVal a = wf_b2i_reg(m, pm->dst_reg, bytes);
            const WfB2iVal b = wf_b2i_reg(m, pm->src0_reg, bytes);
            wf_b2i_set(m, pm->dst_reg, b);
            wf_b2i_set(m, pm->src0_reg, a);
            break;
        }
        case WF_MOP2_SPILL_STORE:
            wf_b2i_store(m, wf_b2i_frame_place(m, pm->disp), wf_b2i_reg(m, pm->src0_reg, pm->width), pm->width);
            break;
        case WF_MOP2_RELOAD_LOAD:
        {
            const WfB2iVal x = wf_b2i_load(m, wf_b2i_frame_place(m, pm->disp), pm->width);
            wf_b2i_set(m, pm->dst_reg, x);
            break;
        }
        default:
            wf_b2i_set_low(m, pm->dst_reg, wf_b2i_reg(m, pm->src0_reg, pm->width), pm->width);
            break;
    }
}

static void wf_b2i_alloca_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfB2iVal size = wf_b2i_reg(m, pm->src0_reg, 8u);
    if (size.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "dynamic alloca size");
    }
    else if (size.v > BUSTER_WF_INTERP_MAX_DYN_ALLOCA)
    {
        wf_b2i_fail(m, WF_INTERP_ERR_OOM, "dynamic alloca above the interpreter's limit");
    }
    else
    {
        const bool page_end = wf_ir_meta_hi(wf_b2i_fn(m)->aux[row].meta) != 0u;
        wf_b2i_set(m, pm->dst_reg, wf_b2i_const(wf_interp_alloc_obj(&m->st, (uint32_t)size.v, WF_IOBJ_STACK, false, page_end, true)));
    }
}

// Runs PM, which the certificate says was selected for IR row ROW, or inserted to make ROW's value or to move one.
static void wf_b2i_step(WfB2iMachine* m, const WfOptPhysMop* pm, const WfOptPhysCert* pc, uint32_t row, uint32_t number)
{
    const bool inserted = pc->vmop == BUSTER_WF_B2_VMOP_NONE;
    switch ((enum WfOptMopOp)pm->op)
    {
        case WF_MOP2_NOP:
            break;
        case WF_MOP2_MOV_RR:
        case WF_MOP2_TRUNC:
        case WF_MOP2_BITCAST:
        case WF_MOP2_XCHG_RR:
        case WF_MOP2_SPILL_STORE:
        case WF_MOP2_RELOAD_LOAD: wf_b2i_move_op(m, pm); break;
        case WF_MOP2_MOV_RI32:
        case WF_MOP2_MOV_RI64:
        case WF_MOP2_MOV_FCONST:
        case WF_MOP2_LEA_RIP:
        case WF_MOP2_LEA_FRAME:
        case WF_MOP2_MOV_UNDEF: wf_b2i_materialize_op(m, pm, row, inserted); break;
        case WF_MOP2_LEA_SIB:
            wf_b2i_set(m, pm->dst_reg, wf_b2i_sum(m, pm, pm->src0_reg, pm->src1_reg, wf_b2i_alu_bytes(pm->width)));
            break;
        case WF_MOP2_ARG_MOV:
        case WF_MOP2_STK_ARG: wf_b2i_argument_op(m, pm); break;
        case WF_MOP2_PARAM_IN: wf_b2i_param_op(m, pm, pc, number); break;
        case WF_MOP2_ALL_DYN: wf_b2i_alloca_op(m, pm, row); break;
        case WF_MOP2_ADD_RR:
        case WF_MOP2_ADD_RI:
        case WF_MOP2_ADD_RM:
        case WF_MOP2_SUB_RR:
        case WF_MOP2_SUB_RI:
        case WF_MOP2_SUB_RM:
        case WF_MOP2_MUL_RR:
        case WF_MOP2_MUL_RI:
        case WF_MOP2_MUL_RM:
        case WF_MOP2_AND_RR:
        case WF_MOP2_AND_RI:
        case WF_MOP2_AND_RM:
        case WF_MOP2_OR_RR:
        case WF_MOP2_OR_RI:
        case WF_MOP2_OR_RM:
        case WF_MOP2_XOR_RR:
        case WF_MOP2_XOR_RI:
        case WF_MOP2_XOR_RM: wf_b2i_alu_op(m, pm); break;
        case WF_MOP2_SHLX:
        case WF_MOP2_SHRX:
        case WF_MOP2_SARX:
        case WF_MOP2_SHL_RI:
        case WF_MOP2_SHR_RI:
        case WF_MOP2_SAR_RI: wf_b2i_shift_op(m, pm); break;
        case WF_MOP2_ANDN:
        case WF_MOP2_BLSR:
        case WF_MOP2_BLSI: wf_b2i_bmi_op(m, pm); break;
        case WF_MOP2_NEG:
        {
            const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
            const WfB2iVal a = wf_b2i_reg(m, pm->dst_reg, bytes);
            wf_b2i_set(m, pm->dst_reg, wf_b2i_alu(m, WF_B2I_SUB, wf_b2i_const(0u), a, bytes));
            break;
        }
        case WF_MOP2_NOT:
        {
            const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
            wf_b2i_set(m, pm->dst_reg, wf_b2i_not(wf_b2i_reg(m, pm->dst_reg, bytes), bytes));
            break;
        }
        case WF_MOP2_IDIV:
        case WF_MOP2_UDIV:
        case WF_MOP2_IREM:
        case WF_MOP2_UREM: wf_b2i_div_op(m, pm); break;
        case WF_MOP2_RMW_ADD:
        case WF_MOP2_RMW_SUB:
        case WF_MOP2_RMW_AND:
        case WF_MOP2_RMW_OR:
        case WF_MOP2_RMW_XOR: wf_b2i_rmw_op(m, pm); break;
        case WF_MOP2_CMP_RR:
        case WF_MOP2_CMP_RI:
        case WF_MOP2_CMP_RM:
        case WF_MOP2_TEST_RR:
        case WF_MOP2_TEST_RI: wf_b2i_compare_op(m, pm); break;
        case WF_MOP2_UCOMIS_RR:
        case WF_MOP2_UCOMIS_RM: wf_b2i_ucomis_op(m, pm); break;
        case WF_MOP2_SETCC:
        {
            bool defined = false;
            const bool holds = wf_b2i_cond(m, wf_b2_unpack_cc(pm->cc_scale), &defined);
            wf_b2i_set_part(m, pm->dst_reg, defined ? wf_b2i_const(holds ? 1u : 0u) : wf_b2i_undef(), 1u);
            break;
        }
        case WF_MOP2_CMOVCC: wf_b2i_cmov_op(m, pm); break;
        case WF_MOP2_ZEXT_RR:
        case WF_MOP2_ZEXT_RM:
        case WF_MOP2_SEXT_RR:
        case WF_MOP2_SEXT_RM: wf_b2i_extend_op(m, pm); break;
        case WF_MOP2_FPTRUNC:
        case WF_MOP2_FPEXT_RR:
        case WF_MOP2_FPEXT_RM: wf_b2i_resize_op(m, pm, row); break;
        case WF_MOP2_SITOFP_RR:
        case WF_MOP2_SITOFP_RM:
        case WF_MOP2_UITOFP: wf_b2i_int_to_float_op(m, pm, row); break;
        case WF_MOP2_FPTOSI:
        case WF_MOP2_FPTOUI: wf_b2i_float_to_int_op(m, pm, row); break;
        case WF_MOP2_I128_MAKE:
        {
            const WfB2iVal lo = wf_b2i_reg(m, pm->src0_reg, 8u);
            const WfB2iVal hi = wf_b2i_reg(m, pm->src1_reg, 8u);
            wf_b2i_set(m, pm->dst_reg, (WfB2iVal){ .v = lo.v | (hi.v << 64), .undef = lo.undef | (hi.undef << 64) });
            break;
        }
        case WF_MOP2_I128_LO:
        case WF_MOP2_I128_HI:
        {
            const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, 16u);
            const uint32_t by = pm->op == WF_MOP2_I128_HI ? 64u : 0u;
            wf_b2i_set(m, pm->dst_reg, (WfB2iVal){ .v = a.v >> by, .undef = a.undef >> by });
            break;
        }
        case WF_MOP2_FADD_RR:
        case WF_MOP2_FADD_RM:
        case WF_MOP2_FSUB_RR:
        case WF_MOP2_FSUB_RM:
        case WF_MOP2_FMUL_RR:
        case WF_MOP2_FMUL_RM:
        case WF_MOP2_FDIV_RR:
        case WF_MOP2_FDIV_RM: wf_b2i_float_op(m, pm); break;
        case WF_MOP2_FNEG:
        case WF_MOP2_FMA: wf_b2i_float_unary_op(m, pm); break;
        case WF_MOP2_LOAD: wf_b2i_load_op(m, pm, row); break;
        case WF_MOP2_STORE:
        case WF_MOP2_STORE_MI: wf_b2i_store_op(m, pm, row); break;
        case WF_MOP2_MEMCPY:
        case WF_MOP2_MEMMOVE:
        case WF_MOP2_MEMSET: wf_b2i_block_op(m, pm, row); break;
        case WF_MOP2_AGG_LOAD:
        case WF_MOP2_AGG_STORE: wf_b2i_aggregate_op(m, pm); break;
        case WF_MOP2_ATOMIC_LOAD:
        case WF_MOP2_ATOMIC_STORE:
        case WF_MOP2_ATOMIC_RMW:
        case WF_MOP2_ATOMIC_CAS:
        case WF_MOP2_FENCE: wf_b2i_atomic_op(m, pm, row); break;
        case WF_MOP2_CALL_REL:
        case WF_MOP2_CALL_IND: wf_b2i_call_op(m, pm, row); break;
        case WF_MOP2_VA_START:
        case WF_MOP2_VA_ARG:
        case WF_MOP2_VA_COPY:
        case WF_MOP2_VA_END: wf_b2i_va_op(m, pm, row); break;
        case WF_MOP2_JMP: wf_b2i_take_edge(m, 0u, (uint32_t)pm->disp); break;
        case WF_MOP2_JCC: wf_b2i_branch_op(m, pm); break;
        case WF_MOP2_JMP_TABLE: wf_b2i_switch_op(m, pm, row); break;
        case WF_MOP2_JMP_IND: wf_b2i_computed_goto_op(m, pm); break;
        case WF_MOP2_RET: wf_b2i_ret_op(m, pm); break;
        case WF_MOP2_UD2: wf_b2i_fail(m, WF_INTERP_ERR_UNREACHABLE, "undefined instruction"); break;
        // No B1 unit makes a vector or a mask, and the IR keeps no text for inline asm.
        case WF_MOP2_VLOAD_PAGE:
        case WF_MOP2_VBROADCAST:
        case WF_MOP2_VEXTRACT:
        case WF_MOP2_VINSERT:
        case WF_MOP2_INLINE_ASM:
        case WF_MOP2_OP_COUNT: wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "operation without a meaning here"); break;
    }
}

// ---------------------------------------------------------------------------
// 11. Runs
// ---------------------------------------------------------------------------

// The frame layout B2 documents (c_wavefront_opt_b2_verify.c): each live static alloca in row order, at least 8 bytes and
// 8-byte aligned, below the ones before it, and the spill slots below them all, 16-byte aligned.
static void wf_b2i_layout(WfB2iMachine* m)
{
    const WfOptModule* const mod = m->st.mod;
    uint32_t used = 0u;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        WfB2iFunc* const f = &m->funcs[fi];
        uint64_t frame = 0u;
        f->alloca_first = used;
        for (uint32_t i = 0u; i < fn->inst_count && m->outs[fi].pmops != NULL; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_ALLOCA && fn->insts[i].op0 == BUSTER_WF_IR_VAL_NONE)
            {
                const uint32_t size = wf_ir_aux_lo(fn->aux[i].imm_u64);
                const uint32_t align = wf_ir_aux_hi(fn->aux[i].imm_u64);
                const uint64_t a = align < 8u ? 8u : align;
                const bool live = ((m->outs[fi].live_bits[i >> 6] >> (i & 63u)) & 1u) != 0u;
                frame = live ? (frame + (size == 0u ? 8u : size) + a - 1u) & ~(a - 1u) : frame;
                f->stray_alloca = f->stray_alloca || i >= fn->blocks[0].inst_off + fn->blocks[0].inst_count;
                m->allocas[used] = (WfB2iAlloca){ .row = i, .off = live ? (uint32_t)frame : 0u, .size = size };
                used += 1u;
            }
        }
        f->alloca_count = used - f->alloca_first;
        f->spill_top = ((uint32_t)frame + 15u) & ~15u;
    }
}

// A machine for MOD, whose function K's output is OUTS[K] with its certificates; one without operations is refused when
// it is called.
static void wf_b2i_open(WfB2iMachine* m, const WfOptModule* mod, const WfOptB2FuncOut* outs, uint64_t max_steps,
                        WfOptInterpResult* out_res)
{
    memset(m, 0, sizeof(*m));
    wf_interp_open(&m->st, mod, max_steps, out_res);
    m->outs = outs;
    uint32_t allocas = 1u;
    uint32_t most = 1u;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < mod->funcs[fi].inst_count; i += 1u)
        {
            n += mod->funcs[fi].insts[i].op == WF_IR_OP_ALLOCA ? 1u : 0u;
        }
        allocas += n;
        most = n > most ? n : most;
    }
    m->alloca_cap = most * 64u + 65536u;
    m->funcs = (WfB2iFunc*)calloc((size_t)mod->func_count + 1u, sizeof(WfB2iFunc));
    m->allocas = (WfB2iAlloca*)calloc(allocas, sizeof(WfB2iAlloca));
    m->frames = (WfB2iFrame*)calloc(BUSTER_WF_INTERP_MAX_DEPTH, sizeof(WfB2iFrame));
    m->spill = (uint8_t*)calloc(1u, BUSTER_WF_B2I_SPILL_CAP);
    m->spill_sh = (uint8_t*)calloc(1u, BUSTER_WF_B2I_SPILL_CAP);
    m->alloca_addr = (uint64_t*)calloc(m->alloca_cap, sizeof(uint64_t));
    if (m->funcs == NULL || m->allocas == NULL || m->frames == NULL || m->spill == NULL || m->spill_sh == NULL || m->alloca_addr == NULL)
    {
        wf_b2i_fail(m, WF_INTERP_ERR_OOM, "failed to allocate the machine");
    }
    else
    {
        wf_b2i_layout(m);
    }
}

// Adds to an error where it happened: the operation the machine stopped at.
static void wf_b2i_locate(WfB2iMachine* m)
{
    const WfB2iFrame* const fr = m->st.depth != 0u ? wf_b2i_top(m) : NULL;
    if (!m->st.res->ok && fr != NULL && fr->ops != NULL && fr->at < fr->count)
    {
        char what[sizeof(m->st.res->msg)];
        const WfOptPhysMop* const pm = &fr->ops[fr->at];
        const WfOptSymbol* const sym = &m->st.mod->syms[m->st.mod->funcs[fr->func_idx].sym_id];
        snprintf(what, sizeof(what), "%s", m->st.res->msg);
        snprintf(m->st.res->msg, sizeof(m->st.res->msg), "%.*s bb%u%s #%u %s width %u: %.150s", (int)(sym->name_len > 60u ? 60u : sym->name_len),
                 m->st.mod->str_pool + sym->name_off, fr->block, fr->edge_to != BUSTER_WF_IR_BB_NONE ? " edge" : "", fr->at,
                 wf_b2i_op_name(pm->op), pm->width, what);
    }
}

// Runs function symbol SYM with ARGS in the registers and on the stack where the ABI puts them, to its return, its exit() or an
// error. Like wf_interp_call, it can be called again.
static void wf_b2i_call(WfB2iMachine* m, uint32_t sym, const WfInterpVal* args, uint32_t argc)
{
    const WfOptModule* const mod = m->st.mod;
    WfOptInterpResult* const res = m->st.res;
    m->st.steps = 0u;
    if (res->ok && (sym >= mod->sym_count || mod->syms[sym].kind != WF_IR_SYM_FUNC_DEF))
    {
        wf_b2i_fail(m, WF_INTERP_ERR_NO_ENTRY, "entry function not found in module");
    }
    if (res->ok)
    {
        WfB2iAbi at = { 0u, 0u, 0u };
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            m->reg[r] = wf_b2i_undef();
        }
        m->arg_stack_set = 0u;
        m->arg_reg_set = 0u;
        for (uint32_t k = 0u; k < argc && res->ok; k += 1u)
        {
            uint32_t slot = 0u;
            const uint8_t reg = wf_b2i_next_arg(&at, args[k].ty, &slot);
            const uint32_t bytes = wf_b2i_type_bytes(args[k].ty);
            WfB2iVal x = wf_b2i_untyped(m, &args[k]);
            x.undef |= ~wf_b2i_mask(bytes);
            if (!wf_b2i_abi_type(args[k].ty) || slot >= BUSTER_WF_B2I_MAX_ARGS)
            {
                wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "entry argument of a type that B2 does not pass as the ABI does");
            }
            else if (reg != BUSTER_WF_B2_REG_NONE)
            {
                m->reg[reg] = x;
            }
            else
            {
                m->arg_stack[slot] = x;
                m->arg_stack_set |= UINT64_C(1) << slot;
            }
        }
    }
    if (res->ok)
    {
        wf_b2i_enter(m, mod->syms[sym].func_idx, args, argc);
    }
    while (res->ok && !res->exited && m->st.depth != 0u)
    {
        WfB2iFrame* const fr = wf_b2i_top(m);
        if (fr->at >= fr->count && fr->edge_to != BUSTER_WF_IR_BB_NONE)
        {
            wf_b2i_enter_block(m, fr->edge_to);
        }
        else if (fr->at >= fr->count)
        {
            wf_b2i_fail(m, WF_B2I_ERR_CONTROL, "block without a terminator");
        }
        else if (fr->ops[fr->at].op >= WF_MOP2_OP_COUNT)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "unknown operation");
        }
        else if (m->st.steps >= m->st.max_steps)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_STEP_LIMIT, "machine step limit exceeded");
        }
        else
        {
            const uint32_t at_op = fr->at;
            const WfOptPhysMop* const ops = fr->ops;
            const WfOptPhysMop* const pm = &ops[at_op];
            const WfOptPhysCert* const pc = &fr->certs[at_op];
            const WfOptMop* const chosen = pc->vmop != BUSTER_WF_B2_VMOP_NONE ? &m->outs[fr->func_idx].vmops[pc->vmop] : NULL;
            const uint32_t row = chosen != NULL ? chosen->ir_id : pc->val;
            const uint32_t depth = m->st.depth;
            if (fr->block == 0u && chosen != NULL)
            {
                wf_b2i_make_allocas(m, row);
            }
            if (m->shapes != NULL)
            {
                wf_b2i_count(m->shapes, pm);
            }
            wf_b2i_step(m, pm, pc, row, chosen != NULL ? chosen->aux : 0u);
            fr->params_open = fr->params_open && pm->op == WF_MOP2_PARAM_IN;
            m->st.steps += 1u;
            // A branch has set its own next operation; a call returns behind itself, and a return leaves its frame.
            const bool moved_on = m->st.depth < depth || fr->ops != ops || (pm->op >= WF_MOP2_JMP && pm->op <= WF_MOP2_UD2);
            fr->at += res->ok && !moved_on ? 1u : 0u;
        }
    }
    wf_b2i_locate(m);
    res->steps = m->st.steps;
}

// Frees the machine, not its result.
static void wf_b2i_close(WfB2iMachine* m)
{
    wf_interp_close(&m->st);
    free(m->funcs);
    free(m->allocas);
    free(m->frames);
    free(m->spill);
    free(m->spill_sh);
    free(m->alloca_addr);
    free(m->aggs);
    memset(m, 0, sizeof(*m));
}
