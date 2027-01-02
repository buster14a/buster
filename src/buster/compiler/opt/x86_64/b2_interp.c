// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Interpreter for the machine operations B2 allocates (#5833, #5524 Opt-3.3b): runs WfOptPhysMop streams so that what a
// selected operation does can be compared with what its IR row does (src/tests/compiler/opt/b2_exec.c).
//
// State: the physical registers but the masks, the flags, each frame's spill slots, and the memory, libc and trace of the
// IR interpreter (compiler/opt/interp.c). Every bit of a register, a flag or a slot is defined or undefined, and an
// address, a divisor, a branch or an external call's argument must be defined.
//
// Meaning: an operation does what its x86-64 instruction does (Intel SDM vol. 2, conditions from vol. 1 appendix B),
// calls follow the System V ABI, and an operation without a meaning here is refused by name. Nothing comes from
// K-Match's tables: this file includes B2's formats (compiler/opt/x86_64/mop.h) and none of its code, which wf_gates'
// build gate checks.
//   - B2 leaves the bits above a value's width undefined, and the encoder drops a copy whose registers are the same, so
//     a copy defines WIDTH bytes and no more. Widths below 4 of MOV, ADD, SUB, AND, OR, XOR, MUL, SHL, NEG, NOT and
//     CMOV compute in 32 bits (compiler/opt/x86_64/enc.h).
//   - A two-address operation reads dst_reg, as its instruction does, whatever src0_reg says.
//   - Some operations are no one instruction: argument and parameter moves, division with its extension, block copies,
//     varargs, atomic read-modify-writes, arithmetic on __int128 and long double, a CMOV of a vector register. They do
//     what compiler/opt/x86_64/mop.h says of them, and one that is a call there changes what a call may.
//   - An aggregate is the address of its bytes, which are in memory or in the machine's stack: copies in a frame, below its
//     allocas and above its spill slots, and arguments that its caller passed in memory.
//   - A vector register's bytes above the low 16 are defined only by an operation on more than 16. Any other that writes the
//     register loses them: the instruction may keep or clear them, and K-Emit may clear all of them around a call.
//   - xmm16 to xmm31 are for operations on more than 16 bytes alone, and so are the wide spill slots.
//
// What the IR still has to say, because the operation doesn't: the types and classes of a call's arguments and of the
// parameters, the type of a conversion's source, a switch's cases, and which accesses are volatile.
// Test-only: no product includes it. Iterative, single return per function.
#pragma once

#include <buster/compiler/opt/x86_64/mop.h>
#include <buster/compiler/opt/interp.c>

#define BUSTER_WF_B2I_TAG_STACK UINT64_C(0x0005000000000000) // an address in the machine's stack
#define BUSTER_WF_B2I_MAX_ARGS BUSTER_WF_IR_MAX_ARGS
#define BUSTER_WF_B2I_OUT_CAP 65536u // bytes of one call's arguments in memory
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
#define BUSTER_WF_B2I_WIDTHS 8u // 0, 1, 2, 4, 8, 16, 32 and 64 bytes
#define BUSTER_WF_B2I_KINDS 256u // the conditions, or the instructions of X86 or VEC

typedef struct WfB2iShapes WfB2iShapes;
struct WfB2iShapes
{
    uint64_t ran[WF_MOP2_OP_COUNT][WF_B2I_FORM_COUNT][BUSTER_WF_B2I_WIDTHS];
    uint64_t cond[WF_MOP2_OP_COUNT][BUSTER_WF_B2I_KINDS];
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
    uint32_t in_base;     // the arguments the caller passed in memory, below the frame's own bytes
    uint32_t spill_base;  // the frame's lowest byte below its allocas: spill slots, then copies of aggregates
    uint32_t spill_bytes;
    uint32_t wide_bytes;  // of its wide spill slots, which lie behind those here
    uint64_t result_to;   // rdi at the entry, where a function returns a value in memory
    uint8_t result_how;   // what the frame's running call says of its result, and the register for one of two halves
    uint8_t result_reg;
    uint64_t written;     // registers written since the entry
    WfB2iVal kept[16];    // the callee-saved registers at the entry
    bool params_open;     // only PARAM_INs so far
    bool results_open;    // only RESULTs since the last call or paired divide
    bool divided;         // before the first divide result, scratch reloads may intervene
};

// Where System V passes one argument (psABI 3.2.3): its one or two eightbytes in registers, or its SIZE bytes in memory,
// STACK bytes from the first argument there.
typedef struct WfB2iSpot WfB2iSpot;
struct WfB2iSpot
{
    uint32_t size;
    uint32_t stack;
    uint8_t cls; // enum WfOptAbiClass
    uint8_t reg[2];
    bool in_regs;
};

// All of a ymm or zmm register. WfB2iVal has its low 16 bytes.
typedef struct WfB2iWide WfB2iWide;
struct WfB2iWide
{
    uint8_t v[64];
    uint8_t undef[64];
};

typedef struct WfB2iMachine WfB2iMachine;
struct WfB2iMachine
{
    WfInterpState st;
    const WfOptB2FuncOut* outs;
    WfB2iFunc* funcs;
    WfB2iAlloca* allocas;

    WfB2iVal reg[BUSTER_WF_B2_PHYS_REG_COUNT];
    WfB2iWide whole[BUSTER_WF_B2_PHYS_REG_COUNT]; // of the vector registers in WHOLE_SET, all 64 bytes; the others' upper ones are undefined
    uint64_t whole_set;
    uint8_t flags;
    uint8_t flags_undef;

    WfB2iVal st0;

    // The call being built: its ARG_MOVs so far, and what it stored for its arguments in memory.
    WfB2iVal arg_reg[BUSTER_WF_B2I_ARG_REGS];
    uint32_t arg_reg_set;
    uint32_t out_used;
    uint8_t* out;
    uint8_t* out_sh;

    // The registers the running function was entered with.
    WfB2iVal in_reg[BUSTER_WF_B2I_ARG_REGS];

    // Snapshot of the return registers of the last call, or rax and rdx of a divide, for parallel RESULT reads.
    WfB2iVal call_res[5];

    // xmm0 to xmm7 whole: of the call being built, of the running function's entry, and the result of the last one to return,
    // which may have none of more than 16 bytes.
    WfB2iWide arg_wide[8];
    WfB2iWide in_wide[8];
    WfB2iWide result_wide;
    bool has_result_wide;

    // Beside each value of the IR interpreter's arg_stack: how the ABI passed it, and where in the stack if in memory.
    uint32_t* arg_at;
    uint8_t* arg_cls;
    WfB2iSpot* spots; // the parameters' places, beside the module's param_tys

    WfB2iFrame* frames;
    uint8_t* spill;
    uint8_t* spill_sh;
    uint32_t spill_used;
    uint64_t* alloca_addr;
    uint32_t alloca_cap;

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
    BUSTER_WF_B2I_NAME(MEMSET),       BUSTER_WF_B2I_NAME(HOME_MOV),     BUSTER_WF_B2I_NAME(MASK_IN),
    BUSTER_WF_B2I_NAME(ATOMIC_LOAD),  BUSTER_WF_B2I_NAME(ATOMIC_STORE), BUSTER_WF_B2I_NAME(ATOMIC_RMW),
    BUSTER_WF_B2I_NAME(ATOMIC_CAS),   BUSTER_WF_B2I_NAME(FENCE),        BUSTER_WF_B2I_NAME(CALL_REL),
    BUSTER_WF_B2I_NAME(CALL_IND),     BUSTER_WF_B2I_NAME(INLINE_ASM),   BUSTER_WF_B2I_NAME(VA_START),
    BUSTER_WF_B2I_NAME(VA_ARG),       BUSTER_WF_B2I_NAME(VA_COPY),      BUSTER_WF_B2I_NAME(VA_END),
    BUSTER_WF_B2I_NAME(JMP),          BUSTER_WF_B2I_NAME(JCC),          BUSTER_WF_B2I_NAME(JMP_TABLE),
    BUSTER_WF_B2I_NAME(JMP_IND),      BUSTER_WF_B2I_NAME(RET),          BUSTER_WF_B2I_NAME(UD2),
    BUSTER_WF_B2I_NAME(LEA_BLOCK),    BUSTER_WF_B2I_NAME(COPY),         BUSTER_WF_B2I_NAME(FILL),
    BUSTER_WF_B2I_NAME(WIDE),         BUSTER_WF_B2I_NAME(RESULT),       BUSTER_WF_B2I_NAME(X86),
    BUSTER_WF_B2I_NAME(X86_SYS),      BUSTER_WF_B2I_NAME(VEC),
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
    return width == 0u ? 0u : 1u + (uint32_t)__builtin_ctz(width | 64u);
}

// The coverage row of an operation: its form, from the operands it has.
static uint32_t wf_b2i_form(const WfOptPhysMop* pm)
{
    const bool src1_is_base = (pm->op >= WF_MOP2_ADD_RR && pm->op <= WF_MOP2_XOR_RM) || pm->op == WF_MOP2_CMP_RM ||
                              pm->op == WF_MOP2_UCOMIS_RM || (pm->op >= WF_MOP2_FADD_RR && pm->op <= WF_MOP2_FDIV_RM);
    const bool no_index = pm->op == WF_MOP2_VEC && wf_ir_vec_shapes[wf_ir_vec_what((uint32_t)pm->imm32)] != WF_VEC_SHAPE_LOAD; // a vector of them is one more operand
    const uint8_t index = src1_is_base ? pm->idx_reg : no_index ? (uint8_t)BUSTER_WF_B2_REG_NONE : pm->src1_reg;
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
    if (wf_b2i_is_cond(pm->op) || pm->op == WF_MOP2_X86 || pm->op == WF_MOP2_X86_SYS || pm->op == WF_MOP2_VEC)
    {
        // Each of X86's, X86_SYS's and VEC's instructions is an operation of its own.
        _Static_assert(WF_X86_COUNT <= BUSTER_WF_B2I_KINDS && WF_VEC_COUNT <= BUSTER_WF_B2I_KINDS, "one count for each");
        const uint32_t kind = pm->op == WF_MOP2_X86 || pm->op == WF_MOP2_X86_SYS || pm->op == WF_MOP2_VEC
                                  ? wf_ir_vec_what((uint32_t)pm->imm32)
                                  : wf_b2_unpack_cc(pm->cc_scale);
        s->cond[pm->op][kind] += 1u;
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

// A long double as an x87 instruction leaves it: 10 bytes, and 6 of padding that nothing defines.
static WfB2iVal wf_b2i_x87(WfB2iVal x)
{
    return (WfB2iVal){ .v = x.v, .undef = x.undef | ~wf_b2i_mask(10u) };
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

// The bytes of register R that REG has: those of a vector register from 16 on are elsewhere, and xmm16 to xmm31 are only read whole.
static uint32_t wf_b2i_reg_bytes_of(uint8_t r)
{
    const uint8_t rc = wf_b2_reg_rclass(r);
    return rc == WF_B2_RC_GPR || rc == WF_B2_RC_K ? 8u : rc == WF_B2_RC_XMM && r < BUSTER_WF_B2_KMASK_BASE ? 16u : 0u;
}

// Registers. A read of more bytes than the register has, or of no register, fails.
static WfB2iVal wf_b2i_reg(WfB2iMachine* m, uint8_t r, uint32_t bytes)
{
    WfB2iVal x = wf_b2i_undef();
    if (bytes > wf_b2i_reg_bytes_of(r))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "reads a missing register or more bytes than the register has");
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
    const uint32_t bytes = wf_b2i_reg_bytes_of(r);
    if (bytes == 0u || r == BUSTER_WF_B2_GPR_RSP || r == BUSTER_WF_B2_GPR_RBP)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "writes a missing register, rsp or rbp");
    }
    else
    {
        m->reg[r] = wf_b2i_low(x, bytes);
        m->whole_set &= ~(UINT64_C(1) << r);
        if (m->st.depth != 0u)
        {
            m->frames[m->st.depth - 1u].written |= UINT64_C(1) << r;
        }
    }
}

// X's low BYTES in 64, and undefined bits above them.
static WfB2iWide wf_b2i_widen(WfB2iVal x, uint32_t bytes)
{
    WfB2iWide w;
    memset(w.v, 0, sizeof(w.v));
    memset(w.undef, 0xFF, sizeof(w.undef));
    memcpy(w.v, &x.v, bytes);
    memcpy(w.undef, &x.undef, bytes);
    return w;
}

static WfB2iVal wf_b2i_narrow(const WfB2iWide* w)
{
    WfB2iVal x;
    memcpy(&x.v, w->v, sizeof(x.v));
    memcpy(&x.undef, w->undef, sizeof(x.undef));
    return x;
}

// The low BYTES, 32 or 64, of vector register R, and undefined bits above them.
static WfB2iWide wf_b2i_whole_reg(WfB2iMachine* m, uint8_t r, uint32_t bytes)
{
    WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
    if (wf_b2_reg_rclass(r) != WF_B2_RC_XMM)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "reads more than 16 bytes of what is no vector register");
    }
    else if (((m->whole_set >> r) & 1u) != 0u)
    {
        w = m->whole[r];
        memset(w.undef + bytes, 0xFF, sizeof(w.undef) - bytes);
    }
    else if (r < BUSTER_WF_B2_KMASK_BASE)
    {
        w = wf_b2i_widen(m->reg[r], 16u);
    }
    return w;
}

// The whole of vector register R.
static void wf_b2i_set_whole(WfB2iMachine* m, uint8_t r, const WfB2iWide* w)
{
    if (wf_b2_reg_rclass(r) != WF_B2_RC_XMM)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "writes more than 16 bytes to what is no vector register");
    }
    else
    {
        m->reg[r] = wf_b2i_narrow(w);
        m->whole[r] = *w;
        m->whole_set |= UINT64_C(1) << r;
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

// Whether condition CC holds. Its even codes are E and NP, B, E, BE, S, P, L and LE; the odd code after each is its
// negation. The first two are B2's own, for a comparison that a NaN fails. *DEFINED says whether the flags it reads are.
static bool wf_b2i_cond(const WfB2iMachine* m, uint8_t cc, bool* defined)
{
    static const uint8_t reads[8] = {
        WF_B2I_ZF | WF_B2I_PF, WF_B2I_CF, WF_B2I_ZF, WF_B2I_CF | WF_B2I_ZF, WF_B2I_SF, WF_B2I_PF, WF_B2I_SF | WF_B2I_OF, WF_B2I_ZF | WF_B2I_SF | WF_B2I_OF,
    };
    const uint8_t read = reads[cc >> 1];
    const uint8_t f = m->flags;
    const bool less = ((f & WF_B2I_SF) != 0u) != ((f & WF_B2I_OF) != 0u);
    bool holds = (f & read) != 0u;
    if ((cc >> 1) == (BUSTER_WF_B2_CC_OEQ >> 1))
    {
        holds = (f & read) == WF_B2I_ZF;
    }
    else if ((cc >> 1) == 6u)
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

// The place that ADDR, which an operation computed or was given, points to.
static WfB2iMem wf_b2i_where(uint64_t addr)
{
    const bool in_stack = (addr & BUSTER_WF_INTERP_TAG_MASK) == BUSTER_WF_B2I_TAG_STACK;
    return (WfB2iMem){ .addr = in_stack ? 0u : addr, .spill = in_stack ? (uint32_t)addr : 0u, .in_spill = in_stack };
}

// [rbp + DISP]: the static alloca that covers it, or a byte below them all.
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

// [rbp + DISP], the address PTR of the IR. A static alloca, or a constant distance from one, stays that alloca's, also where another
// one lies or none: the place one past its end is where the next one can start.
static WfB2iMem wf_b2i_named_place(WfB2iMachine* m, int32_t disp, uint32_t ptr)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const WfB2iFunc* const f = &m->funcs[fr->func_idx];
    const WfB2iAlloca* const all = m->allocas + f->alloca_first;
    const WfOptInst* const p = ptr < fn->inst_count ? &fn->insts[ptr] : NULL;
    const bool sum = p != NULL && p->op == WF_IR_OP_PTRADD && p->op1 < fn->inst_count && fn->insts[p->op1].op == WF_IR_OP_ICONST;
    const uint32_t object = sum ? p->op0 : ptr;
    const uint64_t by = sum ? fn->aux[p->op1].imm_u64 : 0u;
    uint32_t hit = UINT32_MAX;
    for (uint32_t k = 0u; k < f->alloca_count && hit == UINT32_MAX; k += 1u)
    {
        hit = all[k].row == object && all[k].off != 0u && (uint64_t)(int64_t)disp == by - all[k].off ? k : hit;
    }
    WfB2iMem at = { .addr = 0u, .spill = 0u, .in_spill = false };
    if (hit == UINT32_MAX)
    {
        at = wf_b2i_frame_place(m, disp);
    }
    else
    {
        wf_b2i_make_allocas(m, all[hit].row);
        at.addr = m->alloca_addr[fr->alloca_base + hit] + by;
    }
    return at;
}

static uint64_t wf_b2i_symbol_address(WfB2iMachine* m, uint32_t sym)
{
    uint64_t addr = 0u;
    if (sym >= m->st.mod->sym_count)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "RIP-relative operand without a symbol");
    }
    else
    {
        // A thread-local object's is this thread's, and there is one thread.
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
        at = wf_b2i_where((uint64_t)sum.v);
        if (sum.undef != 0u)
        {
            wf_interp_refuse_undef(&m->st, "memory operand's address");
        }
    }
    return at;
}

// Spill slot access DISP of N bytes: more than 16 have a wide slot, whose displacement is zero or more, and only those.
static WfB2iMem wf_b2i_slot_place(WfB2iMachine* m, int32_t disp, uint32_t n)
{
    const WfB2iFrame* const fr = wf_b2i_top(m);
    WfB2iMem at = { .addr = 0u, .spill = 0u, .in_spill = false };
    if ((n > 16u) != (disp >= 0) || (disp >= 0 && (uint64_t)(uint32_t)disp + n > fr->wide_bytes))
    {
        wf_b2i_fail(m, WF_B2I_ERR_FRAME, "a spill slot of another size, or outside the frame's wide ones");
    }
    else if (disp >= 0)
    {
        at.in_spill = true;
        at.spill = fr->spill_base + fr->spill_bytes + (uint32_t)disp;
    }
    else
    {
        at = wf_b2i_frame_place(m, disp);
    }
    return at;
}

// Where the part of the running frame ends that byte AT of the machine's stack is in: the wide spill slots are one of their own.
static uint64_t wf_b2i_frame_end(WfB2iMachine* m, uint32_t at)
{
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint64_t slots = (uint64_t)fr->spill_base + fr->spill_bytes;
    return at < slots ? slots : slots + fr->wide_bytes;
}

// N bytes at AT with their undefined bits. The stack ends with the running frame.
static bool wf_b2i_read(WfB2iMachine* m, WfB2iMem at, uint8_t* v, uint8_t* undef, uint32_t n)
{
    bool ok = m->st.res->ok;
    if (ok && at.in_spill)
    {
        ok = (uint64_t)at.spill + n <= wf_b2i_frame_end(m, at.spill);
        if (ok)
        {
            memcpy(v, m->spill + at.spill, n);
            memcpy(undef, m->spill_sh + at.spill, n);
        }
        else
        {
            wf_b2i_fail(m, WF_B2I_ERR_FRAME, "operand runs past the frame");
        }
    }
    else if (ok)
    {
        ok = wf_interp_mem_read_sh(&m->st, at.addr, v, undef, n);
    }
    return ok;
}

static void wf_b2i_write(WfB2iMachine* m, WfB2iMem at, const uint8_t* v, const uint8_t* undef, uint32_t n)
{
    if (m->st.res->ok && at.in_spill)
    {
        if ((uint64_t)at.spill + n > wf_b2i_frame_end(m, at.spill))
        {
            wf_b2i_fail(m, WF_B2I_ERR_FRAME, "operand runs past the frame");
        }
        else
        {
            memcpy(m->spill + at.spill, v, n);
            memcpy(m->spill_sh + at.spill, undef, n);
        }
    }
    else if (m->st.res->ok)
    {
        (void)wf_interp_mem_write_sh(&m->st, at.addr, v, undef, n);
    }
}

static WfB2iVal wf_b2i_load(WfB2iMachine* m, WfB2iMem at, uint32_t bytes)
{
    WfB2iVal x = wf_b2i_const(0u);
    (void)wf_b2i_read(m, at, (uint8_t*)&x.v, (uint8_t*)&x.undef, bytes);
    return x;
}

static void wf_b2i_store(WfB2iMachine* m, WfB2iMem at, WfB2iVal x, uint32_t bytes)
{
    wf_b2i_write(m, at, (const uint8_t*)&x.v, (const uint8_t*)&x.undef, bytes);
}

// BYTES bytes, 32 or 64, at AT, and undefined ones above them.
static WfB2iWide wf_b2i_load_wide(WfB2iMachine* m, WfB2iMem at, uint32_t bytes)
{
    WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
    (void)wf_b2i_read(m, at, w.v, w.undef, bytes);
    return w;
}

// An address in X, defined.
static uint64_t wf_b2i_defined_address(WfB2iMachine* m, WfB2iVal x, const char* what)
{
    if ((x.undef & wf_b2i_mask(8u)) != 0u)
    {
        wf_interp_refuse_undef(&m->st, what);
    }
    return (uint64_t)x.v;
}

static uint64_t wf_b2i_pointer(WfB2iMachine* m, uint8_t r, const char* what)
{
    return wf_b2i_defined_address(m, wf_b2i_reg(m, r, 8u), what);
}

// The operand of a switch, a computed goto or a call: src0 or, where K-RA had no register left for it, its slot.
static WfB2iVal wf_b2i_reg_or_slot(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t bytes)
{
    const bool spilled = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    return spilled ? wf_b2i_load(m, wf_b2i_frame_place(m, pm->disp), bytes) : wf_b2i_reg(m, pm->src0_reg, bytes);
}

// The address of a static alloca, or of an aggregate's copy above the spill slots. PTR is the pointer's row, if it has one.
static WfB2iVal wf_b2i_frame_address(WfB2iMachine* m, int32_t disp, uint32_t ptr)
{
    const WfB2iMem at = wf_b2i_named_place(m, disp, ptr);
    if (at.in_spill && -(int64_t)disp > (int64_t)m->outs[wf_b2i_top(m)->func_idx].static_alloca_bytes)
    {
        wf_b2i_fail(m, WF_B2I_ERR_FRAME, "address of a spill slot");
    }
    return wf_b2i_const(at.in_spill ? BUSTER_WF_B2I_TAG_STACK | at.spill : at.addr);
}

// The second operand of a register form in src1 (a folded spill slot, READ bytes of it) or a folded load at src1 and idx.
static WfB2iVal wf_b2i_src1(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t read)
{
    WfB2iVal x = wf_b2i_undef();
    if ((pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
    {
        x = wf_b2i_load(m, wf_b2i_place(m, pm, pm->src1_reg, pm->idx_reg, (uint32_t)pm->imm32), read);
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
        x = wf_b2i_load(m, wf_b2i_place(m, pm, pm->src0_reg, pm->src1_reg, (uint32_t)pm->imm32), read);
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

// Whether TY is one that a function can be passed: no mask is.
static bool wf_b2i_abi_type(uint8_t ty)
{
    return !wf_ir_type_is_mask(ty);
}

// Whether a value of type TY, no aggregate, is passed in one vector register.
static bool wf_b2i_is_sse(uint8_t ty)
{
    return ty == WF_IR_TY_F32 || ty == WF_IR_TY_F64 || wf_ir_type_is_vec(ty);
}

// Counts the arguments placed so far; STACK in bytes.
typedef struct WfB2iAbi WfB2iAbi;
struct WfB2iAbi
{
    uint32_t gprs;
    uint32_t xmms;
    uint32_t stack;
};

// The next argument's place. CLS is an aggregate's class; another type has one of its own: __int128 is two INTEGER
// eightbytes, which go to memory at a multiple of 16 when both don't fit the registers, and long double is in memory.
static WfB2iSpot wf_b2i_next_arg(WfB2iAbi* abi, uint8_t ty, uint8_t cls, uint32_t size)
{
    static const uint8_t integer[6] = {
        BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX, BUSTER_WF_B2_GPR_RCX, BUSTER_WF_B2_GPR_R8, BUSTER_WF_B2_GPR_R9,
    };
    const bool agg = ty == WF_IR_TY_AGG;
    const uint8_t own = ty == WF_IR_TY_I128   ? (uint8_t)WF_IR_ABI_INT_INT
                        : ty == WF_IR_TY_F80  ? (uint8_t)WF_IR_ABI_X87
                        : ty == WF_IR_TY_V128 ? (uint8_t)WF_IR_ABI_VEC16
                        : ty == WF_IR_TY_V256 ? (uint8_t)WF_IR_ABI_VEC32
                        : ty == WF_IR_TY_V512 ? (uint8_t)WF_IR_ABI_VEC64
                        : wf_b2i_is_sse(ty)   ? (uint8_t)WF_IR_ABI_SSE
                                              : (uint8_t)WF_IR_ABI_INT;
    WfB2iSpot s = {
        .size = agg ? size : wf_ir_type_bytes(ty),
        .cls = agg ? cls : own,
        .reg = { BUSTER_WF_B2_REG_NONE, BUSTER_WF_B2_REG_NONE },
    };
    uint32_t gprs = abi->gprs;
    uint32_t xmms = abi->xmms;
    bool fits = false;
    for (uint32_t k = 0u; k < 2u; k += 1u)
    {
        const uint8_t kind = wf_ir_abi_part(s.cls, k);
        if (kind == 1u)
        {
            s.reg[k] = gprs < 6u ? integer[gprs] : BUSTER_WF_B2_REG_NONE;
            gprs += 1u;
            fits = true;
        }
        else if (kind != 0u)
        {
            s.reg[k] = (uint8_t)(BUSTER_WF_B2_XMM_BASE + (xmms & 7u));
            xmms += 1u;
            fits = true;
        }
    }
    s.in_regs = fits && gprs <= 6u && xmms <= 8u;
    if (s.in_regs)
    {
        abi->gprs = gprs;
        abi->xmms = xmms;
    }
    else if (s.cls != WF_IR_ABI_EMPTY)
    {
        const uint32_t align = ty == WF_IR_TY_I128 ? 16u : wf_ir_abi_align(s.cls);
        abi->stack = (abi->stack + align - 1u) & ~(align - 1u);
        s.stack = abi->stack;
        abi->stack += (s.size + 7u) & ~7u;
    }
    return s;
}

// The 16 bytes of an argument that REGS hold; a part without a register is undefined.
static WfB2iVal wf_b2i_from_regs(const WfB2iVal* regs, const WfB2iSpot* s)
{
    WfB2iVal x = wf_b2i_undef();
    if (wf_ir_abi_base(s->cls) == WF_IR_ABI_VEC16)
    {
        x = regs[s->reg[0]];
    }
    else
    {
        const WfB2iVal lo = s->reg[0] != BUSTER_WF_B2_REG_NONE ? wf_b2i_low(regs[s->reg[0]], 8u) : wf_b2i_low(wf_b2i_undef(), 8u);
        const WfB2iVal hi = s->reg[1] != BUSTER_WF_B2_REG_NONE ? wf_b2i_low(regs[s->reg[1]], 8u) : wf_b2i_low(wf_b2i_undef(), 8u);
        x = (WfB2iVal){ .v = lo.v | (hi.v << 64), .undef = lo.undef | (hi.undef << 64) };
    }
    return x;
}

// N bytes as a value of type TY.
static WfInterpVal wf_b2i_typed_bytes(WfB2iMachine* m, const uint8_t* v, const uint8_t* undef, uint8_t ty, uint32_t n)
{
    WfInterpVal out;
    memset(&out, 0, sizeof(out));
    out.ty = ty;
    if (ty == WF_IR_TY_I1 && undef[0] == 0u && v[0] > 1u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_BOOL, "an i1's byte is neither 0 nor 1");
    }
    if (!wf_interp_bytes_to_val(&m->st, ty, v, undef, n, &out))
    {
        wf_b2i_fail(m, WF_INTERP_ERR_OOM, "aggregate buffer exhausted");
    }
    return out;
}

// X as a value of type TY, no aggregate and no vector of more than 16 bytes.
static WfInterpVal wf_b2i_typed(WfB2iMachine* m, WfB2iVal x, uint8_t ty)
{
    const uint32_t bytes = wf_ir_type_bytes(ty);
    const WfB2iVal low = wf_b2i_low(x, bytes);
    WfInterpVal out;
    memset(&out, 0, sizeof(out));
    out.ty = ty;
    return ty == WF_IR_TY_VOID ? out : wf_b2i_typed_bytes(m, (const uint8_t*)&low.v, (const uint8_t*)&low.undef, ty, bytes);
}

// VAL, no aggregate, as a register has it: its bytes, and undefined ones above them.
static WfB2iWide wf_b2i_untyped(WfB2iMachine* m, const WfInterpVal* val)
{
    WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
    uint32_t n = 0u;
    if (val->ty != WF_IR_TY_VOID)
    {
        (void)wf_interp_val_to_bytes(&m->st, val, w.v, w.undef, &n);
    }
    return w;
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
    fr->results_open = false;
    fr->divided = false;
}

// Stores N bytes among the arguments in memory of the call being built, DISP bytes from rsp. What nothing stores is
// undefined.
static void wf_b2i_out_write(WfB2iMachine* m, int32_t disp, const uint8_t* v, const uint8_t* undef, uint32_t n)
{
    if (disp < 0 || (disp & 7) != 0 || (uint64_t)(uint32_t)disp + n > BUSTER_WF_B2I_OUT_CAP - 8u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_FRAME, "stack argument outside the outgoing area");
    }
    else
    {
        const uint32_t end = ((uint32_t)disp + n + 7u) & ~7u;
        if (end > m->out_used)
        {
            memset(m->out_sh + m->out_used, 0xFF, end - m->out_used);
            m->out_used = end;
        }
        memcpy(m->out + disp, v, n);
        memcpy(m->out_sh + disp, undef, n);
    }
}

// Starts function FI, whose arguments are in the registers and in m->out. ARGS has the same as typed values, and SPOTS
// where each is, for the va_arg of a variadic function: K-Emit saves the registers and reads them there.
static void wf_b2i_enter(WfB2iMachine* m, uint32_t fi, const WfInterpVal* args, const WfB2iSpot* spots, uint32_t argc)
{
    if (wf_interp_push_frame_ex(&m->st, fi, args, argc, BUSTER_WF_IR_VAL_NONE, 0u))
    {
        const WfOptB2FuncOut* const out = &m->outs[fi];
        const WfB2iFunc* const f = &m->funcs[fi];
        WfB2iFrame* const fr = wf_b2i_top(m);
        const WfB2iFrame* const caller = m->st.depth > 1u ? fr - 1 : NULL;
        const uint32_t in_bytes = (m->out_used + 15u) & ~15u;
        memset(fr, 0, sizeof(*fr));
        fr->func_idx = fi;
        fr->alloca_base = caller != NULL ? caller->alloca_base + m->funcs[caller->func_idx].alloca_count : 0u;
        // A simulated frame must start on the same 16-byte boundary that hidden result buffers rely on in native code.
        fr->in_base = caller != NULL ? ((caller->spill_base + caller->spill_bytes + caller->wide_bytes + 15) & ~(uint32_t)15) : 0;
        fr->spill_base = fr->in_base + in_bytes;
        fr->spill_bytes = out->frame_bytes > f->spill_top ? out->frame_bytes - f->spill_top : 0u;
        fr->wide_bytes = (uint32_t)out->wide_slot_count * out->wide_bytes;
        fr->result_to = (uint64_t)m->reg[BUSTER_WF_B2_GPR_RDI].v;
        fr->params_open = true;
        memcpy(m->in_reg, m->reg, sizeof(m->in_reg));
        memcpy(m->in_wide, m->arg_wide, sizeof(m->in_wide));
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            if (wf_b2i_callee_saved(r))
            {
                fr->kept[r] = m->reg[r];
            }
            m->reg[r] = wf_b2i_undef();
        }
        m->whole_set = 0u;
        wf_b2i_lose_flags(m);
        if (out->pmops == NULL)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "function without operations");
        }
        else if (f->stray_alloca)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "static alloca outside the entry block");
        }
        else if (fr->spill_base + fr->spill_bytes + fr->wide_bytes > BUSTER_WF_B2I_SPILL_CAP || fr->alloca_base + f->alloca_count > m->alloca_cap)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_OOM, "machine stack exhausted");
        }
        else
        {
            memset(m->spill_sh + fr->in_base, 0xFF, in_bytes + fr->spill_bytes + fr->wide_bytes);
            memset(m->spill + fr->in_base, 0, in_bytes + fr->spill_bytes + fr->wide_bytes);
            memcpy(m->spill + fr->in_base, m->out, m->out_used);
            memcpy(m->spill_sh + fr->in_base, m->out_sh, m->out_used);
            for (uint32_t k = 0u; k < argc && spots != NULL; k += 1u)
            {
                const uint32_t at = m->st.frames[m->st.depth - 1u].arg_base + k;
                m->arg_cls[at] = spots[k].cls;
                m->arg_at[at] = spots[k].in_regs ? UINT32_MAX : fr->in_base + spots[k].stack;
            }
            wf_b2i_enter_block(m, 0u);
        }
        m->out_used = 0u;
    }
}

// What a call may change: every register but the callee-saved ones, and the flags.
static void wf_b2i_clobber(WfB2iMachine* m)
{
    for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
    {
        if (!wf_b2i_callee_saved(r))
        {
            m->reg[r] = wf_b2i_undef();
        }
    }
    m->whole_set = 0u;
    m->st0 = wf_b2i_undef();
    wf_b2i_lose_flags(m);
}

// A returned value in its registers: rax and rdx, xmm0 and xmm1, and st(0).
enum WfB2iResult
{
    WF_B2I_RAX,
    WF_B2I_RDX,
    WF_B2I_XMM0,
    WF_B2I_XMM1,
    WF_B2I_ST0,
    WF_B2I_RESULTS,
};

// What the caller finds after its call, which then moves a result of two halves or on the x87 stack to the vector register
// that the operation names.
static void wf_b2i_after_call(WfB2iMachine* m, const WfB2iVal* result)
{
    WfB2iFrame* const fr = wf_b2i_top(m);
    wf_b2i_clobber(m);
    m->reg[BUSTER_WF_B2_GPR_RAX] = result[WF_B2I_RAX];
    m->reg[BUSTER_WF_B2_GPR_RDX] = result[WF_B2I_RDX];
    m->reg[BUSTER_WF_B2_XMM_BASE] = result[WF_B2I_XMM0];
    m->reg[BUSTER_WF_B2_XMM_BASE + 1u] = result[WF_B2I_XMM1];
    m->st0 = result[WF_B2I_ST0];
    memcpy(m->call_res, result, sizeof(m->call_res));
    fr->results_open = true;
    if (m->has_result_wide)
    {
        wf_b2i_set_whole(m, BUSTER_WF_B2_XMM_BASE, &m->result_wide);
    }
    m->has_result_wide = false;
    if (fr->result_how != 0u && fr->result_reg != BUSTER_WF_B2_REG_NONE)
    {
        const WfB2iVal lo = wf_b2i_low(result[WF_B2I_RAX], 8u);
        const WfB2iVal hi = wf_b2i_low(result[WF_B2I_RDX], 8u);
        const WfB2iVal pair = { .v = lo.v | (hi.v << 64), .undef = lo.undef | (hi.undef << 64) };
        wf_b2i_set(m, fr->result_reg, fr->result_how == BUSTER_WF_B2_RESULT_PAIR ? pair : result[WF_B2I_ST0]);
    }
}

// The registers for a value X of type TY, no aggregate.
static void wf_b2i_scalar_result(WfB2iVal* result, WfB2iVal x, uint8_t ty)
{
    if (ty == WF_IR_TY_F80)
    {
        result[WF_B2I_ST0] = wf_b2i_x87(x);
    }
    else if (ty == WF_IR_TY_I128)
    {
        result[WF_B2I_RAX] = (WfB2iVal){ .v = (uint64_t)x.v, .undef = (uint64_t)x.undef };
        result[WF_B2I_RDX] = (WfB2iVal){ .v = x.v >> 64, .undef = x.undef >> 64 };
    }
    else if (ty != WF_IR_TY_VOID)
    {
        const uint32_t bytes = wf_ir_type_bytes(ty);
        result[wf_b2i_is_sse(ty) ? WF_B2I_XMM0 : WF_B2I_RAX] = (WfB2iVal){ .v = x.v, .undef = x.undef | ~wf_b2i_mask(bytes) };
    }
}

static inline uint8_t wf_b2i_val_ty(const WfOptFunc* fn, uint32_t vid)
{
    return vid < fn->inst_count ? fn->insts[vid].ty
                                : (vid < fn->inst_count + fn->home_count ? fn->home_tys[vid - fn->inst_count]
                                                                         : (uint8_t)WF_IR_TY_VOID);
}

// The classes and sizes of the aggregates that call row ROW passes, from the descriptors that B1 made; false without any.
// *FIRST is the first argument's, after the result's own.
static bool wf_b2i_descriptors(const WfOptFunc* fn, uint32_t row, const WfOptConst128** first, uint8_t* result)
{
    const uint32_t at = fn->aux[row].meta >> BUSTER_WF_IR_CALL_ABI_SHIFT;
    const bool agg = fn->insts[row].ty == WF_IR_TY_AGG;
    *first = at != 0u ? &fn->const_pool[at - 1u] + (agg ? 1 : 0) : NULL;
    *result = agg && at != 0u ? (uint8_t)fn->const_pool[at - 1u].hi : (uint8_t)WF_IR_ABI_NONE;
    return at != 0u;
}

// The arguments that the operations before a call have, in their registers together.
static void wf_b2i_land_args(WfB2iMachine* m)
{
    for (uint32_t r = 0u; r < BUSTER_WF_B2I_ARG_REGS; r += 1u)
    {
        if (((m->arg_reg_set >> r) & 1u) != 0u && r >= BUSTER_WF_B2_XMM_BASE && r < BUSTER_WF_B2_XMM_BASE + 8u)
        {
            wf_b2i_set_whole(m, (uint8_t)r, &m->arg_wide[r - BUSTER_WF_B2_XMM_BASE]);
        }
        else if (((m->arg_reg_set >> r) & 1u) != 0u)
        {
            wf_b2i_set(m, (uint8_t)r, m->arg_reg[r]);
        }
    }
    m->arg_reg_set = 0u;
}

// The instruction syscall (syscall(2)): the number in rax, arguments in rdi, rsi, rdx, r10, r8 and r9, the result in rax. Only rcx and r11
// change, but nothing may rely on that yet. How many arguments the call has is the IR's to say.
static void wf_b2i_syscall_op(WfB2iMachine* m, uint32_t row)
{
    static const uint8_t regs[BUSTER_WF_IR_SYSCALL_ARGS] = { BUSTER_WF_B2_GPR_RAX, BUSTER_WF_B2_GPR_RDI, BUSTER_WF_B2_GPR_RSI, BUSTER_WF_B2_GPR_RDX,
                                                             BUSTER_WF_B2_GPR_R10, BUSTER_WF_B2_GPR_R8,  BUSTER_WF_B2_GPR_R9 };
    const uint32_t count = wf_ir_aux_hi(wf_b2i_fn(m)->aux[row].imm_u64);
    uint64_t words[BUSTER_WF_IR_SYSCALL_ARGS] = { 0u };
    wf_b2i_land_args(m);
    for (uint32_t k = 0u; k < count && k < BUSTER_WF_IR_SYSCALL_ARGS && m->st.res->ok; k += 1u)
    {
        const WfB2iVal x = wf_b2i_reg(m, regs[k], 8u);
        words[k] = (uint64_t)x.v;
        if (x.undef != 0u)
        {
            wf_interp_refuse_undef(&m->st, "a system call's argument");
        }
    }
    const uint64_t result = m->st.res->ok ? wf_interp_syscall(&m->st, words, count) : 0u;
    wf_b2i_clobber(m);
    m->reg[BUSTER_WF_B2_GPR_RAX] = wf_b2i_const(result);
}

static void wf_b2i_call_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptModule* const mod = m->st.mod;
    const WfOptFunc* const fn = wf_b2i_fn(m);
    WfB2iFrame* const fr = wf_b2i_top(m);
    const uint32_t off = wf_ir_aux_lo(fn->aux[row].imm_u64);
    const uint32_t count = wf_ir_aux_hi(fn->aux[row].imm_u64);
    const uint8_t ret_ty = fn->insts[row].ty;
    const WfOptConst128* next = NULL;
    uint8_t ret_cls = WF_IR_ABI_NONE;
    const bool described = wf_b2i_descriptors(fn, row, &next, &ret_cls);
    bool abi = count <= BUSTER_WF_B2I_MAX_ARGS && wf_b2i_abi_type(ret_ty) && (ret_ty != WF_IR_TY_AGG || described);
    // The target is read where the call stands; the arguments then land in their registers together.
    const WfB2iVal target = pm->op == WF_MOP2_CALL_IND ? wf_b2i_reg_or_slot(m, pm, 8u)
                                                       : wf_b2i_const(wf_b2i_symbol_address(m, (uint32_t)pm->imm32));
    wf_b2i_land_args(m);
    fr->result_how = pm->cc_scale & (BUSTER_WF_B2_RESULT_X87 | BUSTER_WF_B2_RESULT_PAIR);
    fr->result_reg = pm->dst_reg;
    const uint64_t tag = (uint64_t)target.v & BUSTER_WF_INTERP_TAG_MASK;
    const uint32_t callee = (uint32_t)target.v;
    const bool inside = target.undef == 0u && tag == BUSTER_WF_INTERP_TAG_FN && callee < mod->func_count;
    const bool outside = target.undef == 0u && tag == BUSTER_WF_INTERP_TAG_EXTFN && callee < mod->sym_count;
    const bool variadic = (inside && (mod->funcs[callee].flags & BUSTER_WF_IR_FN_VARIADIC) != 0u) || (outside && mod->syms[callee].is_variadic != 0u);
    // Only a function outside, or one that reads its arguments by va_arg, asks for typed values.
    WfInterpVal args[BUSTER_WF_B2I_MAX_ARGS];
    WfB2iSpot spots[BUSTER_WF_B2I_MAX_ARGS];
    WfB2iAbi at = { .gprs = wf_ir_abi_in_memory(ret_cls) ? 1u : 0u };
    for (uint32_t k = 0u; k < count && abi && m->st.res->ok; k += 1u)
    {
        const uint8_t ty = wf_b2i_val_ty(fn, fn->call_args[off + k]);
        const bool agg = ty == WF_IR_TY_AGG;
        abi = wf_b2i_abi_type(ty) && (!agg || described);
        spots[k] = wf_b2i_next_arg(&at, ty, agg && abi ? (uint8_t)next->hi : 0u, agg && abi ? (uint32_t)next->lo : 0u);
        next += agg && abi ? 1 : 0;
        if (abi && (variadic || outside))
        {
            const WfB2iSpot* const s = &spots[k];
            const WfB2iVal x = s->in_regs ? wf_b2i_from_regs(m->reg, s) : wf_b2i_undef();
            const bool stored = !s->in_regs && s->stack + s->size <= m->out_used;
            const WfB2iWide* const wide = s->in_regs && wf_ir_abi_part_bytes(s->cls) > 16u ? &m->arg_wide[s->reg[0] & 7u] : NULL;
            const uint8_t* const v = stored ? m->out + s->stack : wide != NULL ? wide->v : (const uint8_t*)&x.v;
            const uint8_t* const undef = stored ? m->out_sh + s->stack : wide != NULL ? wide->undef : (const uint8_t*)&x.undef;
            args[k] = wf_b2i_typed_bytes(m, v, undef, ty, stored || wide != NULL || s->size <= 16u ? s->size : 16u);
        }
    }
    const uint32_t vectors = pm->cc_scale & 15u;
    if (!abi)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "call passes or returns a type, or an aggregate without a class, that has no place");
    }
    else if (target.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "indirect call target");
    }
    else if (!inside && !outside)
    {
        wf_b2i_fail(m, WF_INTERP_ERR_BAD_FN_PTR, "call through no function's address");
    }
    else if (vectors != (variadic || vectors != 0u ? at.xmms + 1u : 0u))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "al is not the number of vector registers with arguments");
    }
    else if (m->st.res->ok && inside)
    {
        wf_b2i_enter(m, callee, args, spots, variadic ? count : 0u);
    }
    else if (m->st.res->ok)
    {
        WfInterpVal ret;
        if (ret_ty == WF_IR_TY_AGG)
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "library function that returns an aggregate");
        }
        else if (wf_interp_call_extern(&m->st, callee, ret_ty, args, count, &ret))
        {
            WfB2iVal result[WF_B2I_RESULTS] = { wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef() };
            const WfB2iWide bytes = wf_b2i_untyped(m, &ret);
            wf_b2i_scalar_result(result, wf_b2i_narrow(&bytes), ret_ty);
            wf_b2i_after_call(m, result);
        }
        m->out_used = 0u;
    }
}

// Register results of a call or divide, to an aggregate's copy or directly into a register/spill slot.
static void wf_b2i_result_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const bool copy = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u;
    if (!copy)
    {
        if (!wf_b2i_top(m)->results_open)
        {
            wf_b2i_fail(m, WF_B2I_ERR_CONTROL, "result read after another operation");
        }
        else if (pm->width > 16u)
        {
            if (pm->cc_scale != BUSTER_WF_B2_XMM_BASE)
            {
                wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "wide result from a register other than xmm0");
            }
            else if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_whole(m, pm->dst_reg, &m->result_wide);
            }
            else
            {
                wf_b2i_write(m, wf_b2i_slot_place(m, pm->disp, pm->width), m->result_wide.v, m->result_wide.undef, pm->width);
            }
        }
        else
        {
            const uint8_t src = pm->cc_scale;
            const bool valid = src == BUSTER_WF_B2_GPR_RAX || src == BUSTER_WF_B2_GPR_RDX ||
                               src == BUSTER_WF_B2_XMM_BASE || src == BUSTER_WF_B2_XMM_BASE + 1u;
            if (!valid)
            {
                wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "result from a register that no call returns in");
            }
            else
            {
                const WfB2iVal x = src == BUSTER_WF_B2_GPR_RAX    ? m->call_res[WF_B2I_RAX]
                                   : src == BUSTER_WF_B2_GPR_RDX  ? m->call_res[WF_B2I_RDX]
                                   : src == BUSTER_WF_B2_XMM_BASE ? m->call_res[WF_B2I_XMM0]
                                                                  : m->call_res[WF_B2I_XMM1];
                if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
                {
                    wf_b2i_set_low(m, pm->dst_reg, x, pm->width);
                }
                else
                {
                    wf_b2i_store(m, wf_b2i_slot_place(m, pm->disp, pm->width), x, pm->width);
                }
            }
        }
    }
    else
    {
        const uint8_t cls = pm->cc_scale;
        if (cls == WF_IR_ABI_X87)
        {
            wf_b2i_store(m, wf_b2i_frame_place(m, pm->disp), m->st0, 16u);
        }
        else
        {
            const uint8_t a = wf_ir_abi_part(cls, 0u);
            const uint8_t b = wf_ir_abi_part(cls, 1u);
            const bool second = a != 0u && (a == 1u) == (b == 1u);
            const WfB2iSpot s = {
                .cls = cls,
                .reg = {
                    a == 0u ? (uint8_t)BUSTER_WF_B2_REG_NONE : a == 1u ? (uint8_t)BUSTER_WF_B2_GPR_RAX : (uint8_t)BUSTER_WF_B2_XMM_BASE,
                    b == 0u ? (uint8_t)BUSTER_WF_B2_REG_NONE
                            : b == 1u ? (uint8_t)(second ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX) : (uint8_t)(BUSTER_WF_B2_XMM_BASE + (second ? 1u : 0u)),
                },
            };
            if (a == 0u && b == 0u)
            {
                wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "result of a class that no register returns");
            }
            // A part past the first eightbyte is stored only when the class has it.
            if (wf_ir_abi_part_bytes(cls) > 16u)
            {
                wf_b2i_write(m, wf_b2i_frame_place(m, pm->disp), m->result_wide.v, m->result_wide.undef, wf_ir_abi_part_bytes(cls));
            }
            else
            {
                wf_b2i_store(m, wf_b2i_frame_place(m, pm->disp), wf_b2i_from_regs(m->reg, &s), b != 0u || cls == WF_IR_ABI_VEC16 ? 16u : 8u);
            }
        }
    }
}

// Independent System V return register for part PART of aggregate ABI class CLS, or REG_NONE.
static uint8_t wf_b2i_abi_result_reg(uint8_t cls, uint32_t part)
{
    const uint8_t kind = wf_ir_abi_part(cls, part);
    const uint8_t first = wf_ir_abi_part(cls, 0u);
    const bool second = part != 0u && (first == kind || (first > 1u && kind > 1u));
    return kind == 0u   ? (uint8_t)BUSTER_WF_B2_REG_NONE
           : kind == 1u ? (uint8_t)(second ? BUSTER_WF_B2_GPR_RDX : BUSTER_WF_B2_GPR_RAX)
                        : (uint8_t)(BUSTER_WF_B2_XMM_BASE + (second ? 1u : 0u));
}

// An aggregate of SIZE bytes at address FROM (or directly from 1-2 registers when HAS_IMM is set) as a function returns it.
static void wf_b2i_return_aggregate(WfB2iMachine* m, const WfOptPhysMop* pm, WfB2iVal* result)
{
    const uint8_t cls = (uint8_t)pm->disp;
    const uint32_t size = (uint32_t)pm->imm32;
    const uint64_t to = wf_b2i_top(m)->result_to;
    const bool has_value = pm->src0_reg != BUSTER_WF_B2_REG_NONE;
    const bool direct = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    if (direct && has_value)
    {
        if (wf_ir_abi_in_memory(cls) || cls == WF_IR_ABI_X87)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "direct register return of an aggregate class that needs memory or x87");
        }
        else if (wf_ir_abi_part_bytes(cls) > 16u)
        {
            const uint32_t pb = wf_ir_abi_part_bytes(cls);
            m->result_wide = wf_b2i_whole_reg(m, pm->src0_reg, pb);
            m->has_result_wide = true;
            result[WF_B2I_XMM0] = wf_b2i_narrow(&m->result_wide);
        }
        else
        {
            const uint8_t srcs[2] = { pm->src0_reg, pm->src1_reg };
            const uint32_t pb = wf_ir_abi_part_bytes(cls);
            uint32_t si = 0u;
            for (uint32_t part = 0u; part < 2u; part += 1u)
            {
                const uint8_t reg = wf_b2i_abi_result_reg(cls, part);
                if (reg != BUSTER_WF_B2_REG_NONE)
                {
                    if (si >= 2u || srcs[si] == BUSTER_WF_B2_REG_NONE)
                    {
                        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "direct aggregate return missing a part register");
                    }
                    else
                    {
                        const WfB2iVal v = wf_b2i_reg(m, srcs[si], pb);
                        if (reg == BUSTER_WF_B2_GPR_RAX)
                        {
                            result[WF_B2I_RAX] = v;
                        }
                        else if (reg == BUSTER_WF_B2_GPR_RDX)
                        {
                            result[WF_B2I_RDX] = v;
                        }
                        else if (reg == BUSTER_WF_B2_XMM_BASE)
                        {
                            result[WF_B2I_XMM0] = v;
                        }
                        else if (reg == BUSTER_WF_B2_XMM_BASE + 1u)
                        {
                            result[WF_B2I_XMM1] = v;
                        }
                        si += 1u;
                    }
                }
            }
        }
    }
    else
    {
        const uint64_t from = has_value ? wf_b2i_pointer(m, pm->src0_reg, "returned aggregate's address") : 0u;
        uint8_t* const tmp = (uint8_t*)malloc((size_t)size * 2u + 32u);
        if (tmp == NULL)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_OOM, "aggregate buffer allocation failed");
        }
        else if (wf_ir_abi_in_memory(cls))
        {
            if (has_value && wf_b2i_read(m, wf_b2i_where(from), tmp, tmp + size, size))
            {
                wf_b2i_write(m, wf_b2i_where(to), tmp, tmp + size, size);
            }
            result[WF_B2I_RAX] = wf_b2i_const(to);
        }
        else if (has_value && size == wf_ir_abi_part_bytes(cls) && size > 16u)
        {
            m->result_wide = wf_b2i_load_wide(m, wf_b2i_where(from), size);
            m->has_result_wide = true;
            result[WF_B2I_XMM0] = wf_b2i_narrow(&m->result_wide);
        }
        else if (has_value && size <= 16u && wf_b2i_read(m, wf_b2i_where(from), tmp, tmp + size, size))
        {
            WfB2iVal x = wf_b2i_undef();
            memcpy(&x.v, tmp, size);
            memcpy(&x.undef, tmp + size, size);
            uint32_t gprs = 0u;
            uint32_t xmms = 0u;
            for (uint32_t k = 0u; k < 2u && cls != WF_IR_ABI_VEC16; k += 1u)
            {
                const uint8_t kind = wf_ir_abi_part(cls, k);
                const WfB2iVal half = { .v = (uint64_t)(x.v >> (64u * k)), .undef = (x.undef >> (64u * k)) | ~wf_b2i_mask(8u) };
                if (kind == 1u)
                {
                    result[WF_B2I_RAX + gprs] = half;
                    gprs += 1u;
                }
                else if (kind != 0u)
                {
                    result[WF_B2I_XMM0 + xmms] = half;
                    xmms += 1u;
                }
            }
            result[WF_B2I_XMM0] = cls == WF_IR_ABI_VEC16 ? x : result[WF_B2I_XMM0];
            result[WF_B2I_ST0] = cls == WF_IR_ABI_X87 ? wf_b2i_x87(x) : result[WF_B2I_ST0];
        }
        else if (has_value && size > 16u)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "registers for an aggregate above 16 bytes");
        }
        free(tmp);
    }
}

// RET's value goes to the registers its type is returned in, which K-Emit does (compiler/opt/b2_verify.c).
static void wf_b2i_ret_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint16_t saved = m->outs[fr->func_idx].callee_saved_mask;
    const bool has_value = pm->src0_reg != BUSTER_WF_B2_REG_NONE;
    const bool agg = pm->disp != 0;
    const uint8_t ty = has_value && !agg ? fn->ret_ty : (uint8_t)WF_IR_TY_VOID;
    WfB2iVal result[WF_B2I_RESULTS] = { wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef(), wf_b2i_undef() };
    WfB2iVal value = wf_b2i_const(0u);
    if (!wf_b2i_abi_type(ty))
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "return of a mask");
    }
    else if (agg)
    {
        wf_b2i_return_aggregate(m, pm, result);
    }
    else if (has_value && ty == WF_IR_TY_AGG)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "return of an aggregate without a class");
    }
    else if (has_value && (pm->src0_reg < BUSTER_WF_B2_XMM_BASE) == (wf_b2i_is_sse(ty) || ty == WF_IR_TY_F80 || ty == WF_IR_TY_I128))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "returned value in a register of the other class");
    }
    else if (has_value && wf_ir_type_is_wide_vec(ty))
    {
        m->result_wide = wf_b2i_whole_reg(m, pm->src0_reg, wf_ir_type_bytes(ty));
        m->has_result_wide = true;
        value = wf_b2i_narrow(&m->result_wide);
        result[WF_B2I_XMM0] = value;
        if (pm->width != wf_ir_type_bytes(ty) || pm->cc_scale != 0u)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "returned value in registers of another type");
        }
    }
    else if (has_value)
    {
        value = wf_b2i_reg(m, pm->src0_reg, wf_ir_type_bytes(ty));
        // A narrow one arrives extended to 32 bits.
        const bool narrow = ty == WF_IR_TY_I1 || ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16;
        const bool is_signed = (pm->cc_scale & BUSTER_WF_B2_ARG_SIGNED) != 0u;
        const uint8_t how = pm->cc_scale & (BUSTER_WF_B2_RESULT_X87 | BUSTER_WF_B2_RESULT_PAIR);
        if (how != (ty == WF_IR_TY_F80 ? BUSTER_WF_B2_RESULT_X87 : ty == WF_IR_TY_I128 ? BUSTER_WF_B2_RESULT_PAIR : 0u))
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "returned value in registers of another type");
        }
        wf_b2i_scalar_result(result, value, ty);
        if (narrow)
        {
            result[WF_B2I_RAX] = is_signed ? wf_b2i_sext(value, wf_ir_type_bytes(ty), 4u) : value;
            result[WF_B2I_RAX].undef |= ~wf_b2i_mask(4u);
        }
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
    const bool ends = m->st.depth == 1u && m->st.res->ok;
    const WfInterpVal typed = !ends                         ? (WfInterpVal){ .ty = WF_IR_TY_VOID }
                              : wf_ir_type_is_wide_vec(ty) ? wf_b2i_typed_bytes(m, m->result_wide.v, m->result_wide.undef, ty, wf_ir_type_bytes(ty))
                                                            : wf_b2i_typed(m, value, ty);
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
            wf_b2i_after_call(m, result);
        }
    }
}

// The entry's PARAM_INs read the registers and the stack as the call left them. One gives a value, in a register or a
// slot, or fills the copy of an aggregate that came in registers; an aggregate that came in memory is its address there.
static void wf_b2i_param_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfOptModule* const mod = m->st.mod;
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint32_t number = (uint32_t)pm->imm32;
    const uint8_t ty = number < fn->param_count ? mod->param_tys[fn->param_off + number] : (uint8_t)WF_IR_TY_VOID;
    const bool part_mode = pm->cc_scale != 0u;
    const uint32_t part = part_mode ? (uint32_t)(pm->cc_scale - 1u) : 0u;
    const bool copy = !part_mode && (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) == 0u; // or its variable
    if (!wf_b2i_abi_type(ty) || ty == WF_IR_TY_VOID || (ty == WF_IR_TY_AGG && m->spots[fn->param_off + number].cls == WF_IR_ABI_NONE))
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "parameter of a type, or an aggregate without a class, that has no place");
    }
    else if (!fr->params_open)
    {
        wf_b2i_fail(m, WF_B2I_ERR_CONTROL, "parameter read after another operation");
    }
    else if (part_mode)
    {
        const WfB2iSpot* const s = &m->spots[fn->param_off + number];
        if (ty != WF_IR_TY_AGG || part >= 2u || (s->in_regs && s->reg[part] == BUSTER_WF_B2_REG_NONE))
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "part parameter of a non-aggregate or missing part");
        }
        else if (pm->width > 16u)
        {
            const WfB2iMem part_place = { .spill = fr->in_base + s->stack + 8u * part, .in_spill = true };
            const WfB2iWide wide = s->in_regs ? m->in_wide[s->reg[0] & 7u] : wf_b2i_load_wide(m, part_place, pm->width);
            if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_whole(m, pm->dst_reg, &wide);
            }
            else
            {
                wf_b2i_write(m, wf_b2i_slot_place(m, pm->disp, pm->width), wide.v, wide.undef, pm->width);
            }
        }
        else
        {
            const WfB2iMem part_place = { .spill = fr->in_base + s->stack + 8u * part, .in_spill = true };
            WfB2iVal x = s->in_regs ? m->in_reg[s->reg[part]] : wf_b2i_load(m, part_place, pm->width);
            const uint32_t rem = 8u * part < s->size ? s->size - 8u * part : 0u;
            if (rem < pm->width)
            {
                x.undef |= ~wf_b2i_mask(rem);
            }
            if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_low(m, pm->dst_reg, x, pm->width);
            }
            else
            {
                wf_b2i_store(m, wf_b2i_slot_place(m, pm->disp, pm->width), x, pm->width);
            }
        }
    }
    else
    {
        const WfB2iSpot* const s = &m->spots[fn->param_off + number];
        const WfB2iMem place = { .spill = fr->in_base + s->stack, .in_spill = true };
        const bool by_address = ty == WF_IR_TY_AGG && !copy;
        // K-Emit stores the eightbytes that the aggregate's registers hold, or that it has on the stack.
        const uint32_t held = s->in_regs ? wf_ir_abi_reg_bytes(s->cls) : s->size > 8u ? 16u : 8u;
        const uint32_t bytes = by_address ? 8u : copy ? held : pm->width;
        WfB2iVal x = wf_b2i_const(BUSTER_WF_B2I_TAG_STACK | place.spill);
        const bool vector = wf_ir_type_is_wide_vec(ty);
        if (by_address && s->in_regs)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "address of an aggregate that came in registers");
        }
        else if (vector && pm->width != s->size)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "parameter of another width than its type's");
        }
        else if (vector)
        {
            const WfB2iWide wide = s->in_regs ? m->in_wide[s->reg[0] & 7u] : wf_b2i_load_wide(m, place, s->size);
            if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set_whole(m, pm->dst_reg, &wide);
            }
            else
            {
                wf_b2i_write(m, wf_b2i_slot_place(m, pm->disp, s->size), wide.v, wide.undef, s->size);
            }
        }
        else if (copy && wf_ir_abi_part_bytes(s->cls) > 16u)
        {
            // It needs more than X, from its register or from the stack.
            WfB2iWide wide = m->in_wide[s->reg[0] & 7u];
            if (s->in_regs || wf_b2i_read(m, place, wide.v, wide.undef, s->size))
            {
                wf_b2i_write(m, wf_b2i_frame_place(m, pm->disp), wide.v, wide.undef, s->size);
            }
        }
        else if (!by_address && s->in_regs)
        {
            x = wf_b2i_from_regs(m->in_reg, s);
        }
        else if (!by_address)
        {
            const uint32_t n = copy ? s->size : bytes;
            x = wf_b2i_undef();
            const WfB2iVal low = wf_b2i_load(m, place, n < 16u ? n : 16u);
            x.v = low.v;
            x.undef = low.undef | ~wf_b2i_mask(n);
        }
        if (vector)
        {
            // Done above.
        }
        else if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
        {
            wf_b2i_set_low(m, pm->dst_reg, x, bytes);
        }
        else if (!copy || wf_ir_abi_part_bytes(s->cls) <= 16u)
        {
            wf_b2i_store(m, wf_b2i_frame_place(m, pm->disp), x, bytes);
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
    const uint8_t rot = pm->cc_scale & 0x3Fu;
    if (rot != 0u)
    {
        const bool by_imm = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
        const bool left = pm->op == WF_MOP2_SHLX;
        const uint32_t bytes = pm->width;
        const bool form_ok = (pm->op == WF_MOP2_SHLX || pm->op == WF_MOP2_SHRX) &&
                             (bytes == 1u || bytes == 2u || bytes == 4u || bytes == 8u) &&
                             (rot == BUSTER_WF_B2_ROT_TW ||
                              (rot == BUSTER_WF_B2_ROT_RORX && !left && by_imm && (bytes == 4u || bytes == 8u)));
        if (!form_ok || (rot == BUSTER_WF_B2_ROT_TW && pm->dst_reg != pm->src0_reg))
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "malformed rotate operation");
        }
        else
        {
            const uint32_t bits = 8u * bytes;
            const __uint128_t vmask = wf_b2i_mask(bytes);
            const WfB2iVal a = wf_b2i_reg(m, pm->src0_reg, bytes);
            const WfB2iVal count = by_imm ? wf_b2i_const((uint32_t)pm->disp) : wf_b2i_reg(m, pm->src1_reg, 1u);
            const uint32_t cmask = bits - 1u;
            WfB2iVal r = wf_b2i_undef();
            if ((count.undef & cmask) == 0u)
            {
                const uint32_t c = (uint32_t)(count.v & cmask);
                if (c == 0u)
                {
                    r = a;
                }
                else if (left)
                {
                    r.v = ((a.v << c) | (a.v >> (bits - c))) & vmask;
                    r.undef = ((a.undef << c) | (a.undef >> (bits - c))) & vmask;
                }
                else
                {
                    r.v = ((a.v >> c) | (a.v << (bits - c))) & vmask;
                    r.undef = ((a.undef >> c) | (a.undef << (bits - c))) & vmask;
                }
            }
            if (rot == BUSTER_WF_B2_ROT_RORX)
            {
                wf_b2i_set(m, pm->dst_reg, wf_b2i_low(r, bytes));
            }
            else
            {
                wf_b2i_set_part(m, pm->dst_reg, r, bytes);
                wf_b2i_lose_flags(m);
            }
        }
    }
    else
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

// The upper half of rax's product with the other operand in rdx, and the lower half in rax.
static void wf_b2i_product_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfB2iVal a = wf_b2i_reg(m, BUSTER_WF_B2_GPR_RAX, 8);
    const WfB2iVal b = wf_b2i_reg(m, pm->src1_reg, 8);
    const __uint128_t product = pm->op == WF_MOP2_IREM ? (__uint128_t)((__int128_t)(int64_t)(uint64_t)a.v * (int64_t)(uint64_t)b.v) : a.v * b.v;
    const __uint128_t undef = a.undef != 0 || b.undef != 0 ? wf_b2i_mask(8) : 0;
    if (pm->width != 8)
    {
        wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "the upper half of a product of a width other than 8 bytes");
    }
    wf_b2i_set(m, BUSTER_WF_B2_GPR_RAX, (WfB2iVal){ .v = product & wf_b2i_mask(8), .undef = undef });
    wf_b2i_set(m, BUSTER_WF_B2_GPR_RDX, (WfB2iVal){ .v = product >> 64, .undef = undef });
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
            if (pm->dst_reg == BUSTER_WF_B2_REG_NONE)
            {
                m->call_res[WF_B2I_RAX] = quotient;
                m->call_res[WF_B2I_RDX] = rest;
            }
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
    bool defined = false;
    const bool holds = wf_b2i_cond(m, wf_b2_unpack_cc(pm->cc_scale), &defined);
    if (pm->width > 16u)
    {
        const bool slot = (pm->flags & BUSTER_WF_PMOP_F_FOLDED_SPILL) != 0u;
        const WfB2iWide b = slot ? wf_b2i_load_wide(m, wf_b2i_slot_place(m, pm->disp, bytes), bytes) : wf_b2i_whole_reg(m, pm->src1_reg, bytes);
        const WfB2iWide a = wf_b2i_whole_reg(m, pm->dst_reg, bytes);
        const WfB2iWide none = wf_b2i_widen(wf_b2i_undef(), 0u);
        wf_b2i_set_whole(m, pm->dst_reg, defined ? (holds ? &b : &a) : &none);
    }
    else
    {
        const WfB2iVal b = wf_b2i_src1(m, pm, bytes);
        const WfB2iVal a = wf_b2i_reg(m, pm->dst_reg, bytes);
        wf_b2i_set(m, pm->dst_reg, defined ? (holds ? b : a) : wf_b2i_undef());
    }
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
    return named != 0u ? named : wf_ir_type_bytes(wf_b2i_val_ty(fn, fn->insts[row].op0));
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

// The IR's operations on __int128 and long double, which B2 leaves whole: one name, its predicate and its types in imm32.
// K-Emit makes a few instructions or a library call of each, so every register that a call may change is gone after it.
static WfF80 wf_b2i_f80(WfB2iVal x)
{
    return wf_ldouble_join((uint64_t)x.v, (uint16_t)(x.v >> 64));
}

static WfB2iVal wf_b2i_from_f80(WfF80 f, bool undef)
{
    WfB2iVal x = wf_b2i_const(0u);
    memcpy(&x.v, &f, 10u);
    return undef ? wf_b2i_undef() : wf_b2i_x87(x);
}

static WfReal wf_b2i_real(WfB2iVal x)
{
    WfReal value;
    memcpy(&value, &x.v, sizeof(value));
    return value;
}

static WfB2iVal wf_b2i_from_real(WfReal value, uint8_t ty)
{
    return ty == WF_IR_TY_F80 ? wf_b2i_from_f80(value.f80, false)
                              : (ty == WF_IR_TY_F64 ? wf_b2i_from_f64(value.f64, false) : wf_b2i_from_f32(value.f32, false));
}

static bool wf_b2i_wide_compare(uint8_t op, uint8_t pred, WfB2iVal a, WfB2iVal b, uint8_t from)
{
    bool holds = false;
    if (op == WF_IR_OP_ICMP)
    {
        const __int128_t sa = (__int128_t)a.v;
        const __int128_t sb = (__int128_t)b.v;
        switch (pred)
        {
            case WF_IR_ICMP_EQ: holds = a.v == b.v; break;
            case WF_IR_ICMP_NE: holds = a.v != b.v; break;
            case WF_IR_ICMP_SLT: holds = sa < sb; break;
            case WF_IR_ICMP_SLE: holds = sa <= sb; break;
            case WF_IR_ICMP_SGT: holds = sa > sb; break;
            case WF_IR_ICMP_SGE: holds = sa >= sb; break;
            case WF_IR_ICMP_ULT: holds = a.v < b.v; break;
            case WF_IR_ICMP_ULE: holds = a.v <= b.v; break;
            case WF_IR_ICMP_UGT: holds = a.v > b.v; break;
            default: holds = a.v >= b.v; break;
        }
    }
    else
    {
        holds = wf_interp_fcmp(pred, wf_interp_real_format(from), wf_b2i_real(a), wf_b2i_real(b));
    }
    return holds;
}

// Between an integer of type FROM or TO and floating point; out of the integer's range the result is undefined.
static WfB2iVal wf_b2i_wide_convert(uint8_t op, WfB2iVal a, uint8_t from, uint8_t to)
{
    WfB2iVal r = wf_b2i_undef();
    if (op == WF_IR_OP_SITOFP || op == WF_IR_OP_UITOFP)
    {
        const bool is_signed = op == WF_IR_OP_SITOFP;
        const __int128_t value = (__int128_t)(is_signed ? wf_b2i_sext(a, wf_ir_type_bytes(from), 16u).v : a.v);
        r = wf_b2i_from_real(wf_real_from_int(wf_interp_real_format(to), value, !is_signed), to);
    }
    else if (op == WF_IR_OP_FPTOSI || op == WF_IR_OP_FPTOUI)
    {
        __int128_t value = 0;
        if (wf_real_to_int(wf_interp_real_format(from), wf_b2i_real(a), wf_ir_type_bits(to), op == WF_IR_OP_FPTOUI, &value))
        {
            r = wf_b2i_low(wf_b2i_const((__uint128_t)value), wf_ir_type_bytes(to));
        }
    }
    else
    {
        r = wf_b2i_from_real(wf_real_convert(wf_interp_real_format(from), wf_interp_real_format(to), wf_b2i_real(a)), to);
    }
    return r;
}

static void wf_b2i_wide_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t what = (uint32_t)pm->imm32;
    const uint8_t op = (uint8_t)what;
    const uint8_t from = (uint8_t)(what >> 16);
    const uint8_t to = (uint8_t)(what >> 24);
    const uint32_t bytes = wf_ir_type_bytes(from);
    const uint32_t read = from == WF_IR_TY_F80 ? 10u : bytes; // what an x87 instruction reads
    const WfB2iVal a = wf_b2i_low(wf_b2i_reg(m, pm->src0_reg, bytes), read);
    const WfB2iVal b = pm->src1_reg != BUSTER_WF_B2_REG_NONE ? wf_b2i_low(wf_b2i_reg(m, pm->src1_reg, bytes), read) : wf_b2i_const(0u);
    const __int128_t sa = (__int128_t)a.v;
    const __int128_t sb = (__int128_t)b.v;
    const bool undef = (a.undef | b.undef) != 0u;
    const WfF80 x = wf_b2i_f80(a); // of a long double
    const WfF80 y = wf_b2i_f80(b);
    WfB2iVal r = wf_b2i_undef();
    switch (op)
    {
        case WF_IR_OP_ADD: r = wf_b2i_add(a, b, 16u); break;
        case WF_IR_OP_SUB: r = wf_b2i_sub(a, b, 16u); break;
        case WF_IR_OP_MUL: r = wf_b2i_mul(a, b, 16u); break;
        case WF_IR_OP_AND: r = wf_b2i_and(a, b); break;
        case WF_IR_OP_OR: r = wf_b2i_or(a, b); break;
        case WF_IR_OP_XOR: r = wf_b2i_xor(a, b); break;
        case WF_IR_OP_NOT: r = wf_b2i_not(a, 16u); break;
        case WF_IR_OP_NEG: r = wf_b2i_sub(wf_b2i_const(0u), a, 16u); break;
        case WF_IR_OP_SHL: r = wf_b2i_shift_by(WF_B2I_SHL, a, b, 16u); break;
        case WF_IR_OP_LSHR: r = wf_b2i_shift_by(WF_B2I_SHR, a, b, 16u); break;
        case WF_IR_OP_ASHR: r = wf_b2i_shift_by(WF_B2I_SAR, a, b, 16u); break;
        case WF_IR_OP_SDIV:
        case WF_IR_OP_UDIV:
        case WF_IR_OP_SREM:
        case WF_IR_OP_UREM:
            if (b.undef != 0u)
            {
                wf_interp_refuse_undef(&m->st, "divisor");
            }
            else if (b.v == 0u)
            {
                wf_b2i_fail(m, WF_B2I_ERR_DIVIDE, "divide error");
            }
            else if (a.undef == 0u)
            {
                const bool lowest = sb == -1 && a.v == (__uint128_t)1u << 127;
                r = wf_b2i_const(op == WF_IR_OP_UDIV   ? a.v / b.v
                                 : op == WF_IR_OP_UREM ? a.v % b.v
                                 : op == WF_IR_OP_SDIV ? (__uint128_t)(lowest ? sa : sa / sb)
                                                       : (__uint128_t)(lowest ? 0 : sa % sb));
            }
            break;
        case WF_IR_OP_ICMP:
        case WF_IR_OP_FCMP:
            r = undef ? wf_b2i_undef() : wf_b2i_const(wf_b2i_wide_compare(op, (uint8_t)(what >> 8), a, b, from) ? 1u : 0u);
            break;
        case WF_IR_OP_FADD: r = wf_b2i_from_f80(wf_interp_x87(WF_REAL_ADD, x, y), undef); break;
        case WF_IR_OP_FSUB: r = wf_b2i_from_f80(wf_interp_x87(WF_REAL_SUB, x, y), undef); break;
        case WF_IR_OP_FMUL: r = wf_b2i_from_f80(wf_interp_x87(WF_REAL_MUL, x, y), undef); break;
        case WF_IR_OP_FDIV: r = wf_b2i_from_f80(wf_interp_x87(WF_REAL_DIV, x, y), undef); break;
        case WF_IR_OP_FNEG: r = wf_b2i_from_f80(wf_f80_neg(x), undef); break;
        case WF_IR_OP_FMA:
        {
            const WfB2iVal c = wf_b2i_low(wf_b2i_reg(m, pm->idx_reg, bytes), read);
            r = wf_b2i_from_f80(wf_interp_fmal(x, y, wf_b2i_f80(c)), undef || c.undef != 0u);
            break;
        }
        case WF_IR_OP_TRUNC:
        case WF_IR_OP_ZEXT:
        case WF_IR_OP_PTRTOINT:
        case WF_IR_OP_INTTOPTR:
        case WF_IR_OP_BITCAST: r = a; break;
        case WF_IR_OP_SEXT: r = wf_b2i_sext(a, bytes, 16u); break;
        case WF_IR_OP_SITOFP:
        case WF_IR_OP_UITOFP:
        case WF_IR_OP_FPTOSI:
        case WF_IR_OP_FPTOUI:
        case WF_IR_OP_FPEXT:
        case WF_IR_OP_FPTRUNC: r = undef ? wf_b2i_undef() : wf_b2i_wide_convert(op, a, from, to); break;
        default: wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "operation on __int128 or long double without a meaning here"); break;
    }
    if (from == WF_IR_TY_F80 && op < WF_IR_OP_FADD)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "integer operation on long double");
    }
    wf_b2i_clobber(m);
    if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
    {
        wf_b2i_set_low(m, pm->dst_reg, r, wf_ir_type_bytes(to));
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

// Block copies and fills: MEMCPY, MEMMOVE and MEMSET, which are calls, and COPY and FILL, which are a few moves. The
// destination is an address, the frame, or the outgoing arguments; the length is in the operation or in idx.
static void wf_b2i_block_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const bool few = pm->op == WF_MOP2_COPY || pm->op == WF_MOP2_FILL;
    const bool fill = pm->op == WF_MOP2_MEMSET || pm->op == WF_MOP2_FILL;
    const bool sized = few || (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    const bool outgoing = !fill && (pm->cc_scale & BUSTER_WF_B2_OUTGOING) != 0u;
    const bool frame = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const bool source = pm->op == WF_MOP2_COPY && wf_b2_copy_frame_bytes(pm->cc_scale) != 0u;
    const uint32_t count = source ? wf_b2_copy_frame_bytes(pm->cc_scale) : (uint32_t)pm->imm32;
    const WfB2iVal len = sized ? wf_b2i_const(count) : wf_b2i_reg(m, pm->idx_reg, wf_ir_type_bytes(wf_b2i_val_ty(fn, fn->insts[row].op2)));
    const WfB2iMem src = source ? wf_b2i_frame_place(m, pm->imm32) : wf_b2i_where(fill ? 0u : wf_b2i_pointer(m, pm->src1_reg, "block source"));
    const uint8_t pattern = frame ? pm->cc_scale : (uint8_t)pm->disp;
    const WfB2iVal byte = pm->op == WF_MOP2_MEMSET ? wf_b2i_reg(m, pm->src1_reg, 1u) : wf_b2i_const(fill ? pattern : 0u);
    const WfB2iMem dst = outgoing ? (WfB2iMem){ 0 }
                         : frame  ? wf_b2i_frame_place(m, pm->disp)
                                  : wf_b2i_where(wf_b2i_pointer(m, pm->src0_reg, "block destination"));
    const uint32_t n = (uint32_t)len.v;
    const bool vector = pm->dst_reg >= BUSTER_WF_B2_XMM_BASE && pm->dst_reg < BUSTER_WF_B2_KMASK_BASE;
    if (len.undef != 0u)
    {
        wf_interp_refuse_undef(&m->st, "block length");
    }
    else if (few && n > BUSTER_WF_B2_SMALL_COPY)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "more bytes than a few moves take");
    }
    else if (pm->op == WF_MOP2_COPY && (pm->dst_reg == BUSTER_WF_B2_REG_NONE || vector != (pm->width == 16u)))
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "copy without the scratch register that its length needs");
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
            if (fill || wf_b2i_read(m, src, tmp, tmp + n, n))
            {
                if (outgoing)
                {
                    wf_b2i_out_write(m, pm->disp, tmp, tmp + n, n);
                }
                else
                {
                    wf_b2i_write(m, dst, tmp, tmp + n, n);
                }
            }
            free(tmp);
        }
    }
    if (pm->op == WF_MOP2_COPY)
    {
        wf_b2i_set(m, pm->dst_reg, wf_b2i_undef());
    }
    else if (!few)
    {
        wf_b2i_clobber(m);
    }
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
        const uint32_t bytes = pm->width;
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
            if (pm->op == WF_MOP2_ATOMIC_RMW && wf_b2i_fn(m)->insts[row].op == WF_IR_OP_ATOMIC_STORE)
            {
                // A seq_cst store, whose exchange nobody reads (wf_ir_store_exchanges).
                const WfB2iVal x = wf_b2i_reg(m, pm->src1_reg, bytes);
                wf_b2i_store(m, at, x, bytes);
                wf_b2i_clobber(m);
                wf_b2i_trace(m, WF_TRACE_ATOMIC_STORE, row, bytes, at.addr, (uint64_t)x.v, 0u);
            }
            else if (pm->op == WF_MOP2_ATOMIC_RMW)
            {
                const uint32_t sub = (uint32_t)pm->imm32;
                const WfB2iVal value = wf_b2i_atomic_new(sub, old, wf_b2i_reg(m, pm->src1_reg, bytes), bytes);
                wf_b2i_store(m, at, value, bytes);
                wf_b2i_clobber(m); // a loop around CMPXCHG for some of them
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
    WfB2iVal value = wf_b2i_undef();
    WfInterpVaState vs = {
        .magic = BUSTER_WF_INTERP_VA_MAGIC,
        .frame_idx = m->st.depth - 1u,
        .next_arg = fn->param_count,
        .active = 1u,
    };
    const bool ok = m->st.res->ok && (pm->op == WF_MOP2_VA_START || wf_interp_mem_read(&m->st, from, (uint8_t*)&vs, (uint32_t)sizeof(vs)));
    const uint8_t ty = fn->insts[row].ty;
    if (ok && pm->op == WF_MOP2_VA_ARG)
    {
        const WfInterpFrame* const fr = vs.frame_idx < m->st.depth ? &m->st.frames[vs.frame_idx] : NULL;
        if (vs.magic != BUSTER_WF_INTERP_VA_MAGIC || vs.active == 0u || fr == NULL || vs.next_arg >= fr->arg_count)
        {
            wf_b2i_fail(m, WF_INTERP_ERR_BAD_VA, "va_arg on an inactive or exhausted va_list");
        }
        else if (!wf_b2i_abi_type(ty))
        {
            wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "va_arg of a vector or a mask");
        }
        else if (ty == WF_IR_TY_AGG)
        {
            // Where the caller stored it, or, from the registers, where the operation has room for it.
            const uint32_t at = fr->arg_base + vs.next_arg;
            const WfInterpVal* const val = &m->st.arg_stack[at];
            const uint32_t size = (uint32_t)pm->imm32;
            uint8_t bytes[2][64] = { { 0u } };
            uint32_t n = 0u;
            if (pm->cc_scale != m->arg_cls[at] || val->ty != ty || val->agg_size != size)
            {
                wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "va_arg of an aggregate of another class or size");
            }
            else if (m->arg_at[at] != UINT32_MAX)
            {
                value = wf_b2i_const(BUSTER_WF_B2I_TAG_STACK | m->arg_at[at]);
            }
            else if (size <= 16u && wf_interp_val_to_bytes(&m->st, val, bytes[0], bytes[1], &n))
            {
                wf_b2i_write(m, wf_b2i_frame_place(m, pm->disp), bytes[0], bytes[1], size);
                value = wf_b2i_frame_address(m, pm->disp, BUSTER_WF_IR_VAL_NONE);
            }
            vs.next_arg += 1u;
        }
        else
        {
            WfInterpVal val = m->st.arg_stack[fr->arg_base + vs.next_arg];
            val.ty = ty;
            const WfB2iWide bytes = wf_b2i_untyped(m, &val);
            value = wf_b2i_narrow(&bytes);
            vs.next_arg += 1u;
        }
    }
    if (ok && m->st.res->ok)
    {
        vs.active = pm->op == WF_MOP2_VA_END ? 0u : vs.active;
        (void)wf_interp_mem_write(&m->st, list, (const uint8_t*)&vs, (uint32_t)sizeof(vs));
    }
    if (pm->op != WF_MOP2_VA_END)
    {
        wf_b2i_clobber(m);
    }
    if (pm->op == WF_MOP2_VA_ARG && pm->dst_reg != BUSTER_WF_B2_REG_NONE)
    {
        wf_b2i_set_low(m, pm->dst_reg, value, ty == WF_IR_TY_AGG ? 8u : wf_ir_type_bytes(ty));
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
    const uint32_t bytes = wf_ir_type_bytes(wf_b2i_val_ty(fn, fn->insts[row].op0));
    const WfB2iVal index = wf_b2i_reg_or_slot(m, pm, bytes);
    const uint32_t first = wf_ir_aux_lo(fn->aux[row].imm_u64);
    const uint32_t cases = wf_ir_aux_hi(fn->aux[row].imm_u64);
    uint32_t slot = 0u;
    // The default block, unless disp is the index's slot.
    uint32_t target = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u ? fn->succs[fn->blocks[wf_b2i_top(m)->block].succ_off] : (uint32_t)pm->disp;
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
        // A table's address and its entry need registers of their own.
        const uint8_t scratch[2] = { pm->dst_reg, pm->src1_reg };
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            if (scratch[k] != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_set(m, scratch[k], wf_b2i_undef());
            }
        }
        wf_b2i_take_edge(m, slot, target);
    }
}

static void wf_b2i_computed_goto_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const WfB2iFrame* const fr = wf_b2i_top(m);
    const uint64_t addr = wf_b2i_defined_address(m, wf_b2i_reg_or_slot(m, pm, 8u), "computed goto's target");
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

// The address of block BLOCK of the running function.
static WfB2iVal wf_b2i_block_address(WfB2iMachine* m, uint32_t block)
{
    return wf_b2i_const(BUSTER_WF_INTERP_TAG_BLOCK | ((uint64_t)wf_b2i_top(m)->func_idx << 24) | block);
}

static uint64_t wf_b2i_both(const WfOptPhysMop* pm)
{
    return (uint64_t)(uint32_t)pm->disp | ((uint64_t)(uint32_t)pm->imm32 << 32);
}

// PM's constant of 16 bytes, a long double or a vector, in FN's pool.
static WfB2iVal wf_b2i_pooled(const WfOptFunc* fn, const WfOptPhysMop* pm)
{
    const bool there = (uint32_t)pm->disp < fn->const_pool_count;
    const WfOptConst128 c = there ? fn->const_pool[(uint32_t)pm->disp] : (WfOptConst128){ 0 };
    return there ? wf_b2i_const(c.lo | ((__uint128_t)c.hi << 64)) : wf_b2i_undef();
}

// PM's constant of 32 or 64 bytes there.
static WfB2iWide wf_b2i_pooled_wide(const WfOptFunc* fn, const WfOptPhysMop* pm)
{
    WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
    const uint32_t first = (uint32_t)pm->disp;
    const uint32_t pieces = (uint32_t)pm->imm32;
    if (pieces != 0u && 16u * (uint64_t)pieces <= pm->width && (uint64_t)first + pieces <= fn->const_pool_count)
    {
        wf_interp_constant(&fn->const_pool[first], pieces, pm->width, w.v);
        memset(w.undef, 0, pm->width);
    }
    return w;
}

// What a register argument reads: src0, a slot or the memory that one of them points to, or a constant or an address.
static WfB2iVal wf_b2i_argument(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const bool memory = (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    WfB2iVal x = wf_b2i_undef();
    if (pm->src0_reg != BUSTER_WF_B2_REG_NONE && pm->imm32 == BUSTER_WF_B2_ARG_AT)
    {
        x = wf_b2i_load(m, wf_b2i_where(wf_b2i_pointer(m, pm->src0_reg, "aggregate argument's address") + (uint64_t)(int64_t)pm->disp), pm->width);
    }
    else if (pm->src0_reg != BUSTER_WF_B2_REG_NONE && pm->imm32 == BUSTER_WF_B2_ARG_HALF)
    {
        const WfB2iVal both = wf_b2i_reg(m, pm->src0_reg, 16u);
        x = (WfB2iVal){ .v = both.v >> (8u * (uint32_t)pm->disp), .undef = both.undef >> (8u * (uint32_t)pm->disp) };
    }
    else if (pm->src0_reg != BUSTER_WF_B2_REG_NONE)
    {
        x = wf_b2i_reg(m, pm->src0_reg, pm->width);
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u && memory && (pm->imm32 & 0xFF) == BUSTER_WF_B2_ARG_AT)
    {
        const uint64_t at = wf_b2i_defined_address(m, wf_b2i_load(m, wf_b2i_frame_place(m, pm->disp), 8u), "aggregate argument's address");
        x = wf_b2i_load(m, wf_b2i_where(at + (uint64_t)(pm->imm32 >> 8)), pm->width);
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
    {
        x = memory ? wf_b2i_load(m, wf_b2i_frame_place(m, pm->disp), pm->width) : wf_b2i_frame_address(m, pm->disp, BUSTER_WF_IR_VAL_NONE);
        if (!memory && pm->imm32 > 16)
        {
            const uint64_t align = (uint64_t)(uint32_t)pm->imm32;
            if ((align & (align - 1)) != 0)
            {
                wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "frame argument alignment is not a power of two");
            }
            else
            {
                x.v = (x.v + (align - 16)) & ~(align - 1);
            }
        }
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_MEM_RIP) != 0u)
    {
        x = memory ? wf_b2i_const(wf_b2i_symbol_address(m, (uint32_t)pm->imm32)) : wf_b2i_block_address(m, (uint32_t)pm->imm32);
    }
    else if ((pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
    {
        x = pm->width == 16u ? wf_b2i_pooled(wf_b2i_fn(m), pm) : wf_b2i_const(wf_b2i_both(pm));
    }
    return wf_b2i_low(x, pm->width);
}

// ARG_MOV and STK_ARG read their operand where they stand; the argument lands at the call. A narrow one in a general
// register is extended to 32 bits.
static void wf_b2i_argument_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    if (pm->op == WF_MOP2_ARG_MOV)
    {
        const uint32_t r = pm->cc_scale & (BUSTER_WF_B2I_ARG_REGS - 1u);
        const bool narrow = r < BUSTER_WF_B2_XMM_BASE && pm->width < 4u;
        const bool is_signed = narrow && (pm->cc_scale & BUSTER_WF_B2_ARG_SIGNED) != 0u;
        WfB2iVal x = wf_b2i_undef();
        const bool in_reg = pm->src0_reg != BUSTER_WF_B2_REG_NONE;
        // An aggregate, whose address the register or the slot has. A constant's number of pieces is no mark.
        const bool through = (pm->imm32 & 0xFF) == BUSTER_WF_B2_ARG_AT && (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) == 0u;
        WfB2iWide wide = wf_b2i_widen(wf_b2i_undef(), 0u);
        if (pm->width > 16u && r < BUSTER_WF_B2_XMM_BASE)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "an argument of more than 16 bytes in a general register");
        }
        else if (pm->width > 16u && through)
        {
            const uint64_t at = in_reg ? wf_b2i_pointer(m, pm->src0_reg, "aggregate argument's address")
                                       : wf_b2i_defined_address(m, wf_b2i_load(m, wf_b2i_frame_place(m, pm->disp), 8u), "aggregate argument's address");
            const uint64_t part = in_reg ? (uint64_t)(int64_t)pm->disp : (uint64_t)(pm->imm32 >> 8);
            wide = wf_b2i_load_wide(m, wf_b2i_where(at + part), pm->width);
        }
        else if (pm->width > 16u && in_reg)
        {
            wide = wf_b2i_whole_reg(m, pm->src0_reg, pm->width);
        }
        else if (pm->width > 16u && (pm->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u)
        {
            wide = wf_b2i_load_wide(m, wf_b2i_slot_place(m, pm->disp, pm->width), pm->width);
        }
        else if (pm->width > 16u && (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u)
        {
            wide = wf_b2i_pooled_wide(wf_b2i_fn(m), pm);
        }
        else if (pm->width <= 16u)
        {
            x = wf_b2i_argument(m, pm);
            x = is_signed ? wf_b2i_sext(x, pm->width, 4u) : x;
            x.undef |= ~wf_b2i_mask(narrow ? 4u : pm->width);
            wide = wf_b2i_widen(x, 16u);
        }
        if (r >= BUSTER_WF_B2_XMM_BASE)
        {
            m->arg_wide[r & 7u] = wide;
        }
        x = pm->width > 16u ? wf_b2i_narrow(&wide) : x;
        if (((m->arg_reg_set >> r) & 1u) != 0u)
        {
            wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "two arguments in one register");
        }
        m->arg_reg[r] = x;
        m->arg_reg_set |= UINT32_C(1) << r;
    }
    else if (pm->width > 16u)
    {
        const WfB2iWide wide = wf_b2i_whole_reg(m, pm->src0_reg, pm->width);
        wf_b2i_out_write(m, pm->disp, wide.v, wide.undef, pm->width);
    }
    else
    {
        const WfB2iVal low = wf_b2i_reg(m, pm->src0_reg, pm->width);
        const WfB2iVal x = { .v = low.v, .undef = low.undef | ~wf_b2i_mask(pm->width) };
        wf_b2i_out_write(m, pm->disp, (const uint8_t*)&x.v, (const uint8_t*)&x.undef, pm->width < 8u ? 8u : pm->width);
    }
}

// Constants and addresses. An __int128 one is its low 64 bits, extended with zeros.
static void wf_b2i_materialize_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const WfOptFunc* const fn = wf_b2i_fn(m);
    const uint32_t bytes = wf_b2i_alu_bytes(pm->width);
    WfB2iVal x = wf_b2i_undef();
    switch (pm->op)
    {
        case WF_MOP2_MOV_RI32:
            x = wf_b2i_imm(pm->disp, bytes < 8u ? bytes : 8u);
            break;
        case WF_MOP2_MOV_RI64:
            x = wf_b2i_low(wf_b2i_const(wf_b2i_both(pm)), bytes);
            break;
        case WF_MOP2_MOV_FCONST:
            if (pm->width == 16u)
            {
                x = wf_b2i_pooled(fn, pm);
            }
            else if (pm->width < 16u && wf_b2i_real_width(m, pm->width))
            {
                x = wf_b2i_const(wf_b2i_both(pm));
                x.undef = ~wf_b2i_mask(pm->width);
            }
            break;
        case WF_MOP2_LEA_RIP:
            x = wf_b2i_const(wf_b2i_symbol_address(m, (uint32_t)pm->imm32) + (uint64_t)(int64_t)pm->disp);
            break;
        case WF_MOP2_LEA_BLOCK:
            x = wf_b2i_block_address(m, (uint32_t)pm->imm32);
            break;
        case WF_MOP2_LEA_FRAME:
            x = wf_b2i_frame_address(m, pm->disp, row);
            break;
        default:
            break;
    }
    if ((pm->op == WF_MOP2_MOV_UNDEF || pm->op == WF_MOP2_MOV_FCONST) && pm->width > 16u)
    {
        const WfB2iWide wide = pm->op == WF_MOP2_MOV_FCONST ? wf_b2i_pooled_wide(fn, pm) : wf_b2i_widen(wf_b2i_undef(), 0u);
        wf_b2i_set_whole(m, pm->dst_reg, &wide);
    }
    else
    {
        wf_b2i_set(m, pm->dst_reg, x);
    }
}

// Copies, spills, reloads, loads and stores of more than 16 bytes.
static void wf_b2i_wide_move_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const uint32_t bytes = pm->width;
    const bool memory = pm->op == WF_MOP2_LOAD || pm->op == WF_MOP2_STORE;
    const bool writes = pm->op == WF_MOP2_STORE || pm->op == WF_MOP2_SPILL_STORE;
    const uint8_t from = pm->op == WF_MOP2_STORE ? pm->idx_reg : pm->src0_reg;
    const WfB2iMem nowhere = { .addr = 0u, .spill = 0u, .in_spill = false };
    const WfB2iMem at = memory                       ? wf_b2i_place(m, pm, pm->src0_reg, pm->src1_reg, (uint32_t)pm->imm32)
                        : pm->op == WF_MOP2_MOV_RR ? nowhere
                                                     : wf_b2i_slot_place(m, pm->disp, bytes);
    const WfB2iWide w = writes || pm->op == WF_MOP2_MOV_RR ? wf_b2i_whole_reg(m, from, bytes) : wf_b2i_load_wide(m, at, bytes);
    if (writes)
    {
        wf_b2i_write(m, at, w.v, w.undef, bytes);
    }
    else if (m->st.res->ok)
    {
        wf_b2i_set_whole(m, pm->dst_reg, &w);
    }
    if (memory && m->st.res->ok && wf_b2i_is_volatile(wf_b2i_fn(m), row))
    {
        const WfB2iVal low = wf_b2i_narrow(&w);
        wf_b2i_trace(m, writes ? WF_TRACE_VOLATILE_STORE : WF_TRACE_VOLATILE_LOAD, row, bytes, at.addr, (uint64_t)low.v, 0u);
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
            wf_b2i_store(m, wf_b2i_slot_place(m, pm->disp, pm->width), wf_b2i_reg(m, pm->src0_reg, pm->width), pm->width);
            break;
        case WF_MOP2_RELOAD_LOAD:
        {
            const WfB2iVal x = wf_b2i_load(m, wf_b2i_slot_place(m, pm->disp, pm->width), pm->width);
            wf_b2i_set(m, pm->dst_reg, x);
            break;
        }
        default:
            wf_b2i_set_low(m, pm->dst_reg, wf_b2i_reg(m, pm->src0_reg, pm->width), pm->width);
            break;
    }
}

static void wf_b2i_x86_op(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const uint32_t from = pm->imm32 == WF_X86_CVTSS2SI ? 4u : pm->dst_reg == BUSTER_WF_B2_REG_NONE ? 8u : pm->width;
    const WfB2iVal a = pm->src0_reg != BUSTER_WF_B2_REG_NONE ? wf_b2i_reg(m, pm->src0_reg, from) : wf_b2i_const(0u);
    const WfB2iVal b = pm->src1_reg != BUSTER_WF_B2_REG_NONE ? wf_b2i_reg(m, pm->src1_reg, pm->width) : wf_b2i_const(0u);
    if (pm->dst_reg != BUSTER_WF_B2_REG_NONE)
    {
        bool defined = false;
        const uint64_t r = wf_interp_x86((uint32_t)pm->imm32, 8u * pm->width, (uint64_t)a.v, (uint64_t)b.v, &defined);
        wf_b2i_set(m, pm->dst_reg, defined && a.undef == 0u && b.undef == 0u ? wf_b2i_const(r) : wf_b2i_undef());
    }
}

// The low BYTES of register R and their undefined bits.
static void wf_b2i_reg_bytes(WfB2iMachine* m, uint8_t r, uint32_t bytes, uint8_t* v, uint8_t* undef)
{
    const WfB2iWide w = bytes > 16u ? wf_b2i_whole_reg(m, r, bytes) : wf_b2i_widen(wf_b2i_reg(m, r, bytes), 16u);
    memcpy(v, w.v, bytes);
    memcpy(undef, w.undef, bytes);
}

// Register R = W's low BYTES, and what an instruction with a result of that size leaves above them.
static void wf_b2i_set_vector(WfB2iMachine* m, uint8_t r, const WfB2iWide* w, uint32_t bytes)
{
    if (bytes > 16u)
    {
        wf_b2i_set_whole(m, r, w);
    }
    else
    {
        wf_b2i_set_low(m, r, wf_b2i_narrow(w), bytes);
    }
}

// The flags of the test of masks A and B, for mask.any and mask.all: ZF says that they have no bit in common, CF that A has all of B's.
static void wf_b2i_mask_flags(WfB2iMachine* m, WfB2iVal a, WfB2iVal b)
{
    m->flags = (uint8_t)(((a.v & b.v) == 0u ? WF_B2I_ZF : 0) | ((~a.v & b.v) == 0u ? WF_B2I_CF : 0));
    m->flags_undef = b.undef != 0u || (a.undef & b.v) != 0u ? WF_B2I_ALL_FLAGS : 0u;
}

// k7 = a mask: the constant in disp and imm32, one in its spill slot, or the register src1. The bits above its size become 0.
static void wf_b2i_mask_in(WfB2iMachine* m, const WfOptPhysMop* pm)
{
    const bool constant = (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
    const bool slot = (pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u;
    const WfB2iVal bits = constant ? wf_b2i_low(wf_b2i_const(wf_ir_aux_pack((uint32_t)pm->disp, (uint32_t)pm->imm32)), pm->width)
                          : slot   ? wf_b2i_load(m, wf_b2i_slot_place(m, pm->disp, pm->width), pm->width)
                                   : wf_b2i_reg(m, pm->src1_reg, pm->width);
    wf_b2i_set(m, BUSTER_WF_B2_KMASK_IN, bits);
}

// Row ROW, a load, store, gather or scatter. The last two have their mask in k7, and leave none there. The address may be outside
// its object as long as the lanes that the mask has are inside.
static void wf_b2i_vec_access(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row, uint8_t shape)
{
    const uint32_t word = (uint32_t)pm->imm32;
    const bool loads = shape == WF_VEC_SHAPE_LOAD || shape == WF_VEC_SHAPE_GATHER;
    const bool indexed = shape == WF_VEC_SHAPE_GATHER || shape == WF_VEC_SHAPE_SCATTER;
    const uint8_t mask = indexed ? (uint8_t)BUSTER_WF_B2_KMASK_IN : pm->idx_reg;
    WfInterpVecAccess x;
    memset(&x, 0, sizeof(x));
    x.mask[0] = UINT64_MAX;
    x.index_bytes = indexed ? pm->cc_scale : 0u;
    x.data_bytes = pm->width;
    if (x.index_bytes > 64u || x.data_bytes > 64u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "a vector of more than 64 bytes");
    }
    else if (shape == WF_VEC_SHAPE_GATHER && pm->dst_reg == pm->src1_reg)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "a gather into its index's register, which it clears first");
    }
    else
    {
        if ((pm->flags & BUSTER_WF_PMOP_F_MEM_FRAME) != 0u)
        {
            const WfB2iMem at = wf_b2i_named_place(m, pm->disp, wf_b2i_fn(m)->insts[row].op0);
            x.at[0] = at.addr;
            x.at[1] = at.in_spill ? UINT64_MAX : 0u;
        }
        else
        {
            const WfB2iVal sum = wf_b2i_sum(m, pm, pm->src0_reg, shape == WF_VEC_SHAPE_LOAD ? pm->src1_reg : (uint8_t)BUSTER_WF_B2_REG_NONE, 8u);
            x.at[0] = (uint64_t)sum.v;
            x.at[1] = (uint64_t)sum.undef;
        }
        if (mask != BUSTER_WF_B2_REG_NONE)
        {
            const WfB2iVal lanes = wf_b2i_reg(m, mask, 8u);
            x.mask[0] = (uint64_t)lanes.v;
            x.mask[1] = (uint64_t)lanes.undef;
        }
        if (indexed)
        {
            wf_b2i_reg_bytes(m, pm->src1_reg, x.index_bytes, x.index[0], x.index[1]);
        }
        if (!loads)
        {
            wf_b2i_reg_bytes(m, indexed ? pm->idx_reg : pm->src1_reg, x.data_bytes, x.data[0], x.data[1]);
        }
        if (m->st.res->ok)
        {
            wf_interp_vec_access(&m->st, word, &x);
        }
        if (loads)
        {
            WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
            memcpy(w.v, x.data[0], pm->width);
            memcpy(w.undef, x.data[1], pm->width);
            wf_b2i_set_vector(m, pm->dst_reg, &w, pm->width);
        }
        if (indexed)
        {
            wf_b2i_set(m, BUSTER_WF_B2_KMASK_IN, wf_b2i_const(0u));
        }
    }
}

static void wf_b2i_vec_op(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
    const uint32_t word = (uint32_t)pm->imm32;
    const uint32_t what = wf_ir_vec_what(word);
    const uint8_t shape = what < WF_VEC_COUNT ? wf_ir_vec_shapes[what] : 0u;
    const bool two = !wf_ir_vec_is_unary(what);
    const uint32_t from = wf_ir_vec_says_size(what) ? pm->cc_scale : pm->width;
    uint8_t in[6][64] = { 0 };
    uint8_t out[2][64];
    if (from > 64u || pm->width > 64u)
    {
        wf_b2i_fail(m, WF_B2I_ERR_OPERAND, "a vector of more than 64 bytes");
    }
    else if (wf_ir_vec_is_memory(what))
    {
        wf_b2i_vec_access(m, pm, row, shape);
    }
    else if (shape == WF_VEC_SHAPE_KTEST)
    {
        const WfB2iVal every = wf_b2i_const((__uint128_t)wf_b2i_mask(from));
        wf_b2i_mask_flags(m, wf_b2i_reg(m, pm->src0_reg, from), pm->src1_reg != BUSTER_WF_B2_REG_NONE ? wf_b2i_reg(m, pm->src1_reg, from) : every);
    }
    else
    {
        // An operation that writes over an operand has that one first. IN has them in the row's order.
        const bool shift_imm = shape == WF_VEC_SHAPE_SHIFT && (pm->flags & BUSTER_WF_PMOP_F_HAS_IMM) != 0u;
        const bool over = wf_ir_vec_overwrites(what);
        const uint32_t first = over && wf_ir_vec_imm(word) < 3u ? wf_ir_vec_imm(word) : 0u;
        const uint8_t sources[3] = { pm->src0_reg, pm->src1_reg, pm->idx_reg };
        wf_b2i_reg_bytes(m, sources[wf_ir_vec_place(first, 0u)], from, in[0], in[1]);
        if (shift_imm)
        {
            const uint64_t cnt = wf_ir_vec_imm(word);
            memcpy(in[2], &cnt, sizeof(cnt));
        }
        else if (two)
        {
            const uint32_t lanes = shape == WF_VEC_SHAPE_PACK ? from / wf_ir_vec_lanes[what] : 0u;
            wf_b2i_reg_bytes(m, sources[wf_ir_vec_place(first, 1u)], shape != WF_VEC_SHAPE_PACK ? from : lanes < 8u ? 1u : lanes / 8u, in[2], in[3]);
        }
        if (over)
        {
            wf_b2i_reg_bytes(m, sources[wf_ir_vec_place(first, 2u)], from, in[4], in[5]);
        }
        if (shape == WF_VEC_SHAPE_CMP || shape == WF_VEC_SHAPE_BLEND)
        {
            // Without a mask a comparison is one of all lanes.
            const uint32_t lanes = from / wf_ir_vec_lanes[what];
            const uint64_t every = UINT64_MAX >> (64u - lanes);
            memcpy(in[4], &every, sizeof(every));
            if (pm->idx_reg != BUSTER_WF_B2_REG_NONE)
            {
                wf_b2i_reg_bytes(m, pm->idx_reg, lanes < 8u ? 1u : lanes / 8u, in[4], in[5]);
            }
        }
        wf_interp_vec_bytes(word, from, pm->width, in, out);
        WfB2iWide w = wf_b2i_widen(wf_b2i_undef(), 0u);
        memcpy(w.v, out[0], pm->width);
        memcpy(w.undef, out[1], pm->width);
        wf_b2i_set_vector(m, pm->dst_reg, &w, pm->width);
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

// Whether PM only moves more than 16 bytes from one place to another.
static bool wf_b2i_is_wide_move(const WfOptPhysMop* pm)
{
    return pm->width > 16u && (pm->op == WF_MOP2_MOV_RR || pm->op == WF_MOP2_SPILL_STORE || pm->op == WF_MOP2_RELOAD_LOAD || pm->op == WF_MOP2_LOAD ||
                               pm->op == WF_MOP2_STORE);
}

// Runs PM, which the certificate says was selected for IR row ROW, or inserted to make ROW's value or to move one.
static void wf_b2i_step(WfB2iMachine* m, const WfOptPhysMop* pm, uint32_t row)
{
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
        case WF_MOP2_LEA_BLOCK:
        case WF_MOP2_LEA_FRAME:
        case WF_MOP2_MOV_UNDEF: wf_b2i_materialize_op(m, pm, row); break;
        case WF_MOP2_LEA_SIB:
            wf_b2i_set(m, pm->dst_reg, wf_b2i_sum(m, pm, pm->src0_reg, pm->src1_reg, wf_b2i_alu_bytes(pm->width)));
            break;
        case WF_MOP2_ARG_MOV:
        case WF_MOP2_STK_ARG: wf_b2i_argument_op(m, pm); break;
        case WF_MOP2_PARAM_IN: wf_b2i_param_op(m, pm); break;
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
        case WF_MOP2_UREM:
            if (pm->cc_scale == BUSTER_WF_B2_HIGH_PRODUCT)
            {
                wf_b2i_product_op(m, pm);
            }
            else
            {
                wf_b2i_div_op(m, pm);
            }
            break;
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
        case WF_MOP2_X86:
            wf_b2i_x86_op(m, pm);
            break;
        case WF_MOP2_X86_SYS:
        {
            const uint64_t at = wf_b2i_pointer(m, pm->src0_reg, "an instruction's operands' address");
            if (m->st.res->ok)
            {
                wf_interp_x86_sys(&m->st, (uint32_t)pm->imm32, at);
            }
            wf_b2i_clobber(m);
            break;
        }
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
        case WF_MOP2_MEMSET:
        case WF_MOP2_COPY:
        case WF_MOP2_FILL: wf_b2i_block_op(m, pm, row); break;
        case WF_MOP2_WIDE: wf_b2i_wide_op(m, pm); break;
        case WF_MOP2_RESULT: wf_b2i_result_op(m, pm); break;
        case WF_MOP2_ATOMIC_LOAD:
        case WF_MOP2_ATOMIC_STORE:
        case WF_MOP2_ATOMIC_RMW:
        case WF_MOP2_ATOMIC_CAS:
        case WF_MOP2_FENCE: wf_b2i_atomic_op(m, pm, row); break;
        case WF_MOP2_CALL_REL:
        case WF_MOP2_CALL_IND:
            if ((pm->cc_scale & BUSTER_WF_B2_CALL_KERNEL) != 0u)
            {
                wf_b2i_syscall_op(m, row);
            }
            else
            {
                wf_b2i_call_op(m, pm, row);
            }
            break;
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
        case WF_MOP2_INLINE_ASM:
            if (pm->imm32 == WF_X86_HLT)
            {
                wf_b2i_fail(m, WF_INTERP_ERR_ABORT, "executed hlt");
            }
            break;
        case WF_MOP2_VEC: wf_b2i_vec_op(m, pm, row); break;
        case WF_MOP2_MASK_IN: wf_b2i_mask_in(m, pm); break;
        // K-RA turns the first into moves. No B1 unit makes the others.
        case WF_MOP2_HOME_MOV:
        case WF_MOP2_VLOAD_PAGE:
        case WF_MOP2_VBROADCAST:
        case WF_MOP2_VEXTRACT:
        case WF_MOP2_VINSERT:
        case WF_MOP2_OP_COUNT: wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "operation without a meaning here"); break;
    }
}

// ---------------------------------------------------------------------------
// 11. Runs
// ---------------------------------------------------------------------------

// The frame layout B2 publishes (compiler/opt/b2_verify.c): each live static alloca at its given depth below rbp,
// logical allocations kept in row order to match the IR interpreter, then the copies of aggregates and spill slots
// below them all. And where each function's parameters are, from the classes that its PARAM rows have.
static void wf_b2i_layout(WfB2iMachine* m)
{
    const WfOptModule* const mod = m->st.mod;
    uint32_t used = 0u;
    for (uint32_t fi = 0u; fi < mod->func_count; fi += 1u)
    {
        const WfOptFunc* const fn = &mod->funcs[fi];
        WfB2iFunc* const f = &m->funcs[fi];
        uint32_t max_off = 0u;
        f->alloca_first = used;
        for (uint32_t i = 0u; i < fn->inst_count && m->outs[fi].pmops != NULL; i += 1u)
        {
            if (fn->insts[i].op == WF_IR_OP_ALLOCA && fn->insts[i].op0 == BUSTER_WF_IR_VAL_NONE)
            {
                const uint32_t size = wf_ir_aux_lo(fn->aux[i].imm_u64);
                const bool live = ((m->outs[fi].live_bits[i >> 6] >> (i & 63u)) & 1u) != 0u;
                const uint32_t off = live && m->outs[fi].alloca_off != NULL ? m->outs[fi].alloca_off[i] : 0u;
                max_off = off > max_off ? off : max_off;
                f->stray_alloca = f->stray_alloca || i >= fn->blocks[0].inst_off + fn->blocks[0].inst_count;
                m->allocas[used].row = i;
                m->allocas[used].off = off;
                m->allocas[used].size = size;
                used += 1u;
            }
        }
        f->alloca_count = used - f->alloca_first;
        f->spill_top = max_off;
        WfB2iAbi at = { .gprs = (fn->flags & BUSTER_WF_IR_FN_RETURNS_IN_MEMORY) != 0u ? 1u : 0u };
        for (uint32_t k = 0u; k < fn->param_count; k += 1u)
        {
            uint8_t cls = WF_IR_ABI_NONE;
            uint32_t size = 0u;
            for (uint32_t i = fn->blocks[0].inst_off; i < fn->blocks[0].inst_off + fn->blocks[0].inst_count && cls == WF_IR_ABI_NONE; i += 1u)
            {
                const bool its = fn->insts[i].op == WF_IR_OP_PARAM && wf_ir_aux_lo(fn->aux[i].imm_u64) == k;
                cls = its ? (uint8_t)(fn->aux[i].meta >> BUSTER_WF_IR_ABI_SHIFT) : cls;
                size = its ? wf_ir_aux_hi(fn->aux[i].imm_u64) : size;
            }
            m->spots[fn->param_off + k] = wf_b2i_next_arg(&at, mod->param_tys[fn->param_off + k], cls, size);
        }
    }
}

// A machine for MOD, whose function K's output is OUTS[K] with its certificates; one without operations is refused when
// it is called.
static void wf_b2i_open(WfB2iMachine* m, const WfOptModule* mod, const WfOptB2FuncOut* outs, uint64_t first, uint64_t max_steps,
                        WfOptInterpResult* out_res)
{
    memset(m, 0, sizeof(*m));
    wf_interp_open(&m->st, mod, first, max_steps, out_res);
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
    m->out = (uint8_t*)calloc(1u, BUSTER_WF_B2I_OUT_CAP);
    m->out_sh = (uint8_t*)calloc(1u, BUSTER_WF_B2I_OUT_CAP);
    m->arg_at = (uint32_t*)calloc(BUSTER_WF_INTERP_ARG_STACK_CAP, sizeof(uint32_t));
    m->arg_cls = (uint8_t*)calloc(BUSTER_WF_INTERP_ARG_STACK_CAP, 1u);
    m->spots = (WfB2iSpot*)calloc((size_t)mod->param_used + 1u, sizeof(WfB2iSpot));
    if (m->funcs == NULL || m->allocas == NULL || m->frames == NULL || m->spill == NULL || m->spill_sh == NULL || m->alloca_addr == NULL ||
        m->out == NULL || m->out_sh == NULL || m->arg_at == NULL || m->arg_cls == NULL || m->spots == NULL)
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
        const WfB2iVal none = wf_b2i_undef();
        m->out_used = 0u;
        for (uint32_t r = 0u; r < BUSTER_WF_B2_PHYS_REG_COUNT; r += 1u)
        {
            m->reg[r] = none;
        }
        m->whole_set = 0u;
        m->has_result_wide = false;
        m->arg_reg_set = 0u;
        for (uint32_t k = 0u; k < argc && res->ok; k += 1u)
        {
            const bool passed = wf_b2i_abi_type(args[k].ty) && args[k].ty != WF_IR_TY_AGG;
            const WfB2iSpot s = wf_b2i_next_arg(&at, args[k].ty, WF_IR_ABI_NONE, 0u);
            const uint32_t bytes = wf_ir_type_bytes(args[k].ty);
            const WfB2iWide w = passed ? wf_b2i_untyped(m, &args[k]) : wf_b2i_widen(wf_b2i_undef(), 0u);
            const WfB2iVal x = wf_b2i_narrow(&w);
            if (!passed)
            {
                wf_b2i_fail(m, WF_B2I_ERR_REFUSED, "entry argument of a type that this run can't pass");
            }
            else if (!s.in_regs)
            {
                wf_b2i_out_write(m, (int32_t)s.stack, w.v, w.undef, bytes < 8u ? 8u : bytes);
            }
            else if (s.reg[1] != BUSTER_WF_B2_REG_NONE)
            {
                m->reg[s.reg[0]] = (WfB2iVal){ .v = (uint64_t)x.v, .undef = (uint64_t)x.undef };
                m->reg[s.reg[1]] = (WfB2iVal){ .v = x.v >> 64, .undef = x.undef >> 64 };
            }
            else
            {
                m->reg[s.reg[0]] = x;
            }
            if (passed && s.in_regs && s.reg[0] >= BUSTER_WF_B2_XMM_BASE && s.reg[0] != BUSTER_WF_B2_REG_NONE)
            {
                m->arg_wide[s.reg[0] & 7u] = w;
            }
        }
    }
    if (res->ok)
    {
        wf_b2i_enter(m, mod->syms[sym].func_idx, args, NULL, argc);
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
            if (wf_b2i_is_wide_move(pm))
            {
                wf_b2i_wide_move_op(m, pm, row);
            }
            else
            {
                wf_b2i_step(m, pm, row);
            }
            fr->params_open = fr->params_open && (pm->op == WF_MOP2_PARAM_IN || pm->op == WF_MOP2_LEA_FRAME || pm->op == WF_MOP2_SPILL_STORE);
            const bool reload = fr->divided && pm->op == WF_MOP2_RELOAD_LOAD && pm->dst_reg != BUSTER_WF_B2_GPR_RAX && pm->dst_reg != BUSTER_WF_B2_GPR_RDX;
            fr->divided = reload || (pm->op >= WF_MOP2_IDIV && pm->op <= WF_MOP2_UREM && pm->dst_reg == BUSTER_WF_B2_REG_NONE);
            fr->results_open = fr->divided || (fr->results_open && (pm->op == WF_MOP2_CALL_REL || pm->op == WF_MOP2_CALL_IND || pm->op == WF_MOP2_RESULT));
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
    free(m->out);
    free(m->out_sh);
    free(m->arg_at);
    free(m->arg_cls);
    free(m->spots);
    memset(m, 0, sizeof(*m));
}
