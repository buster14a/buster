// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path provisional compact SSA IR (#5520, #5523 Opt-2.1, #5524 Opt-3):
//   - PROVISIONAL in-memory 16 B + 16 B AoS row layout (until #5523 B2 settles AoS vs SoA).
//   - Positional / inline 2-predecessor phis (PHI2) and compact CFG edge ordinals (#4409).
//   - Persistent generation-stamped mmap arena workspace (O(1) reset, no per-fn memset/THP churn).
//   - Neutral canonical binary dump/load (WFIRBIN1 + hardware CRC32C) and lossless canonical textual IR.
//   - Sound 2-tier SSA builder (#4337 dominance-frontier fix across arbitrary/irreducible CFGs).
//   - Sound iterative Tarjan SCC acyclic detector + independent leaf detector (zero recursion).
//   - Standalone: zero dependency on -O0 engine structs (+0 B impact in buster-wf-cc).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BUSTER_WF_IR_VAL_NONE UINT32_MAX
#define BUSTER_WF_IR_BB_NONE UINT32_MAX
#define BUSTER_WF_IR_SYM_NONE UINT32_MAX
#define BUSTER_WF_IR_SSA_READ_TAG UINT32_C(0x40000000)

#define BUSTER_WF_IR_BIN_MAGIC0 UINT32_C(0x52494657) // "WFIR"
#define BUSTER_WF_IR_BIN_MAGIC1 UINT32_C(0x314E4942) // "BIN1"
#define BUSTER_WF_IR_BIN_VERSION 1u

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

enum WfOptIrOp
{
    WF_IR_OP_INVALID = 0,
    WF_IR_OP_NOP = 1,
    WF_IR_OP_PARAM = 2,
    WF_IR_OP_ICONST = 3,
    WF_IR_OP_FCONST = 4,
    WF_IR_OP_SYMADDR = 5,
    WF_IR_OP_BLOCKADDR = 6,
    WF_IR_OP_ALLOCA = 7,
    WF_IR_OP_UNDEF = 8,

    // Positional SSA phis (#4409): PHI2 inline in op0/op1; PHI via fn->phi_args[].
    WF_IR_OP_PHI2 = 9,
    WF_IR_OP_PHI = 10,

    // Integer arithmetic & bitwise
    WF_IR_OP_ADD = 11,
    WF_IR_OP_SUB = 12,
    WF_IR_OP_MUL = 13,
    WF_IR_OP_SDIV = 14,
    WF_IR_OP_UDIV = 15,
    WF_IR_OP_SREM = 16,
    WF_IR_OP_UREM = 17,
    WF_IR_OP_AND = 18,
    WF_IR_OP_OR = 19,
    WF_IR_OP_XOR = 20,
    WF_IR_OP_SHL = 21,
    WF_IR_OP_LSHR = 22,
    WF_IR_OP_ASHR = 23,
    WF_IR_OP_NEG = 24,
    WF_IR_OP_NOT = 25,
    WF_IR_OP_I128_MAKE = 26,
    WF_IR_OP_I128_LO = 27,
    WF_IR_OP_I128_HI = 28,

    // Floating-point arithmetic (f32 / f64 / f80)
    WF_IR_OP_FADD = 29,
    WF_IR_OP_FSUB = 30,
    WF_IR_OP_FMUL = 31,
    WF_IR_OP_FDIV = 32,
    WF_IR_OP_FNEG = 33,
    WF_IR_OP_FMA = 34,

    // Comparisons & select
    WF_IR_OP_ICMP = 35,
    WF_IR_OP_FCMP = 36,
    WF_IR_OP_SELECT = 37,

    // Casts / conversions
    WF_IR_OP_TRUNC = 38,
    WF_IR_OP_ZEXT = 39,
    WF_IR_OP_SEXT = 40,
    WF_IR_OP_FPTRUNC = 41,
    WF_IR_OP_FPEXT = 42,
    WF_IR_OP_SITOFP = 43,
    WF_IR_OP_UITOFP = 44,
    WF_IR_OP_FPTOSI = 45,
    WF_IR_OP_FPTOUI = 46,
    WF_IR_OP_PTRTOINT = 47,
    WF_IR_OP_INTTOPTR = 48,
    WF_IR_OP_BITCAST = 49,

    // Pointer arithmetic & memory / aggregates
    WF_IR_OP_PTRADD = 50,
    WF_IR_OP_LOAD = 51,
    WF_IR_OP_STORE = 52,
    WF_IR_OP_MEMCPY = 53,
    WF_IR_OP_MEMMOVE = 54,
    WF_IR_OP_MEMSET = 55,
    WF_IR_OP_AGG_LOAD = 56,
    WF_IR_OP_AGG_STORE = 57,

    // Atomics & synchronization
    WF_IR_OP_ATOMIC_LOAD = 58,
    WF_IR_OP_ATOMIC_STORE = 59,
    WF_IR_OP_ATOMIC_RMW = 60,
    WF_IR_OP_ATOMIC_CAS = 61,
    WF_IR_OP_FENCE = 62,

    // Target-specific T3 aligned page-safe block load (#4969/#5524) + minimal lane bridge
    WF_IR_OP_LOAD_ALIGNED_PAGE = 63,
    WF_IR_OP_VBROADCAST = 64,
    WF_IR_OP_VEXTRACT_LANE = 65,
    WF_IR_OP_VINSERT_LANE = 66,

    // Calls, inline asm, runtime helpers & C17 variadics
    WF_IR_OP_CALL = 67,
    WF_IR_OP_CALL_IND = 68,
    WF_IR_OP_CALL_HELPER = 69,
    WF_IR_OP_INLINE_ASM = 70,
    WF_IR_OP_VA_START = 71,
    WF_IR_OP_VA_ARG = 72,
    WF_IR_OP_VA_COPY = 73,
    WF_IR_OP_VA_END = 74,

    // CFG terminators (must be the final instruction of each basic block)
    WF_IR_OP_BR = 75,
    WF_IR_OP_COND_BR = 76,
    WF_IR_OP_BR_TABLE = 77,
    WF_IR_OP_INDIRECT_BR = 78,
    WF_IR_OP_RET = 79,
    WF_IR_OP_UNREACHABLE = 80,

    // Internal SSA construction placeholder (never valid in finalized IR)
    WF_IR_OP_SSA_READ = 81,

    WF_IR_OP_COUNT = 82,
};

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
    uint32_t target_sym;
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
    uint32_t data_off;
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

#define BUSTER_WF_IR_FN_VARIADIC (UINT32_C(1) << 0)
#define BUSTER_WF_IR_FN_STATIC (UINT32_C(1) << 1)
#define BUSTER_WF_IR_FN_ACYCLIC (UINT32_C(1) << 2)
#define BUSTER_WF_IR_FN_LEAF (UINT32_C(1) << 3)
#define BUSTER_WF_IR_FN_HAS_IRREDUCIBLE (UINT32_C(1) << 4)
#define BUSTER_WF_IR_FN_HAS_INDIRECT_BR (UINT32_C(1) << 5)
#define BUSTER_WF_IR_FN_HAS_ADDR_TAKEN_BB (UINT32_C(1) << 6)
#define BUSTER_WF_IR_FN_RETURNS_AGG (UINT32_C(1) << 7)

typedef struct WfOptFunc WfOptFunc;
struct WfOptFunc
{
    uint32_t sym_id;
    uint8_t ret_ty;
    uint8_t pad0[3];
    uint32_t ret_agg_size;
    uint32_t flags;
    uint32_t param_off;
    uint32_t param_count;
    uint32_t loop_count;
    uint32_t irreducible_scc_count;
    uint32_t call_site_count;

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
};

// ---------------------------------------------------------------------------
// 4. Persistent Generation-Stamped IR Arena & Module Container
// ---------------------------------------------------------------------------

typedef struct WfOptIrArena WfOptIrArena;
struct WfOptIrArena
{
    uint8_t* base;
    size_t used;
    size_t cap;
    uint32_t generation;
    bool owned;
};

typedef struct WfOptModule WfOptModule;
struct WfOptModule
{
    WfOptIrArena arena;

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
};

// ---------------------------------------------------------------------------
// 5. Sound 2-Tier Iterative SSA Builder (#4337 dominance-frontier fix)
// ---------------------------------------------------------------------------

typedef struct WfOptSsaVar WfOptSsaVar;
struct WfOptSsaVar
{
    uint8_t ir_ty;
    uint8_t is_stack_homed;
    uint8_t has_cross_bb_read;
    uint8_t read_before_def_bb0;
    uint16_t align;
    uint16_t pad_v2;
    uint32_t size_bytes;
    uint32_t alloca_inst;
    uint32_t max_read_bb;
    uint32_t def_count;
    uint32_t last_def_bb;
    uint32_t last_def_val;
    uint32_t cur_bb_gen;
    uint32_t cur_bb_val;
    uint32_t last_write_epoch;
    uint32_t last_write_ev;
};

typedef struct WfOptSsaWriteRec WfOptSsaWriteRec;
struct WfOptSsaWriteRec
{
    uint32_t bb;
    uint32_t var_id;
    uint32_t val_inst;
    uint32_t next_in_bb;
};

typedef struct WfOptSsaBuilder WfOptSsaBuilder;
struct WfOptSsaBuilder
{
    WfOptIrArena scratch;
    WfOptSsaVar* vars;
    uint32_t var_count;
    uint32_t var_cap;

    // SoA draft instructions (100% real instructions: zero NOP write anchors, zero SSA_READ nodes!).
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
    uint32_t* bb_read_head;
    uint32_t* bb_write_head;
    uint32_t block_count;
    uint32_t block_cap;

    uint8_t* ssa_read_ty;
    uint32_t* ssa_read_var;
    uint32_t* ssa_read_next;
    uint32_t ssa_read_count;
    uint32_t ssa_read_cap;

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
    uint32_t cur_bb_epoch;
    uint32_t last_emit_bb;
    uint32_t bb0_param_count;
    uint32_t call_site_count;
    bool all_contig_in_order;
    bool cur_bb_contig;
    bool has_ind_br;
    bool has_addr_bb;

    // Persistent OS-zeroed generation tables across functions (zero per-fn memset/zalloc for DF/IDF!).
    uint32_t* pers_gen_buf;
    uint32_t pers_bb_cap;
    uint32_t pers_gen;

    // Reusable L1/L2-hot draft slab inside scratch (avoids 20 arena allocs + cold pages per function!).
    size_t slab_end_used;
    uint32_t slab_block_cap;
    uint32_t slab_draft_cap;
    uint32_t slab_var_cap;
};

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
    uint64_t steps;
    uint32_t stdout_len;
    uint32_t stderr_len;
    uint32_t trace_count;
    char* stdout_buf;
    char* stderr_buf;
    WfOptTraceEvent* trace;
    char msg[256];
};
