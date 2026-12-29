// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 Arm 2 (#4966 dual-compiled compiler/lower.c reduction sink) header.
// Included ONLY inside compiler/lower.c when BUSTER_WF_IR_SINK == 1 (+0 B in -O0 buster-cc).
#pragma once

#include <buster/compiler/engine.h>
#include <buster/compiler/opt/ir.h>

_Static_assert(BUSTER_WF_IR_MAX_ARGS == BUSTER_WF_MAX_PARAMS, "the IR takes every call and function that the engine does");

#ifndef BUSTER_WF_B1_LOC_HAS_MFL
#define BUSTER_WF_B1_LOC_VLA 1u
#define BUSTER_WF_B1_LOC_STATIC 2u
#define BUSTER_WF_B1_LOC_DIRTY 4u
#define BUSTER_WF_B1_LOC_TYPEDEF 8u
#define BUSTER_WF_B1_LOC_HAS_MFL 16u
#define BUSTER_WF_B1_LOC_HAS_VAR 32u
#define BUSTER_WF_B1_LOC_HAS_SYM 64u
#define BUSTER_WF_B1_LOC_BIND_MASK (BUSTER_WF_B1_LOC_HAS_VAR | BUSTER_WF_B1_LOC_HAS_SYM)
#define BUSTER_WF_B1_LOC_ANY_MASK (BUSTER_WF_B1_LOC_HAS_VAR | BUSTER_WF_B1_LOC_HAS_SYM | BUSTER_WF_B1_LOC_TYPEDEF)
#endif

#ifndef BUSTER_WF_B1_VAL_DEFINED
#define BUSTER_WF_B1_VAL_DEFINED
enum WfB1ValKind
{
    WF_B1_V_NONE = 0,
    WF_B1_V_SSA = 1,
    WF_B1_V_IMM_I = 2,
    WF_B1_V_IMM_F = 3,
    WF_B1_V_VAR = 4,
    WF_B1_V_ADDR = 5,
    WF_B1_V_SYM = 6,
    WF_B1_V_BF_ADDR = 7,
    WF_B1_V_BF_SYM = 8,
    WF_B1_V_BF_VAR = 9,
    WF_B1_V_FN_SYM = 10,
    WF_B1_V_SSA_I1 = 11,
    WF_B1_V_IMM_F80 = 12,
};

typedef struct WfB1Val WfB1Val;
struct WfB1Val
{
    uint64_t u;
    uint32_t wf_ty;
    uint32_t meta;
};
_Static_assert(sizeof(WfB1Val) == 16u, "WfB1Val must be 16 bytes for SysV 2-register return/pass");
#endif

// Whether an arm of a `?:` is a null pointer constant of type `void *` (wf_sink_null_constant).
typedef enum WfB1Null
{
    WF_B1_NULL_NO,
    WF_B1_NULL_YES,
    WF_B1_NULL_UNSURE, // it is 0 and calls a builtin, which can be a constant: `(void *)__builtin_constant_p(x)`
} WfB1Null;

typedef struct WfB1SinkScEntry WfB1SinkScEntry;
struct WfB1SinkScEntry
{
    uint8_t kind;      // 1 = LAND, 2 = LOR, 3 = TERN_Q, 4 = TERN_C
    uint8_t true_term;
    uint8_t is_gnu_elvis;
    uint8_t dead;      // the arm of a `?:` that a constant condition leaves out: 1 = the first, 2 = the second
    uint8_t known;     // enum WfB1Known, of the left operand of `&&` and `||`
    uint8_t true_null; // enum WfB1Null, of the first arm of a `?:`
    union
    {
        uint32_t bb_lhs_exit; // of `&&` and `||`
        uint32_t arm;         // of `?:`: the first token of the arm that is being read
    };
    uint32_t bb_rhs;
    uint32_t bb_end;
    uint32_t short_head; // the open edges of `&&` or `||` that decide it (wf_sink_edge)
    uint32_t cond_row;   // the branch of a `?:` between its arms, if it is the only one that leads there, or else UINT32_MAX
    uint32_t true_val_id;
    uint32_t true_wty;
    uint32_t true_oty;
    uint32_t true_exit_bb;
    WfB1Val true_val;    // the first arm's value for a reader that only branches on it (wf_sink_side)
};
_Static_assert(sizeof(WfB1SinkScEntry) == 64u, "an entry of the operators that wait is one cache line");

// The join of two sides that `&&`, `||` or `?:` made of its value, for a reader that turns out to branch on it (wf_sink_decide). Either
// the first side is EDGE_COUNT edges that all mean TRUTH, or it ends with the jump LEFT_ROW and has the value LEFT there.
#define BUSTER_WF_SINK_JOINS 8u
#define BUSTER_WF_SINK_JOIN_EDGES 8u
typedef struct WfB1SinkJoin WfB1SinkJoin;
struct WfB1SinkJoin
{
    uint32_t seen;      // the value that its reader has, the phi or what `!` made of it, or UINT32_MAX for no join
    uint32_t phi;
    uint32_t bb;
    uint32_t from;      // the block where the second side ends
    uint32_t end;       // its rows without those that only made a value of RIGHT
    uint32_t right_row; // its jump
    uint32_t left_row;
    uint32_t left_arm;  // the edge that leads to a side that is only a constant, or 0
    uint32_t right_arm;
    uint8_t blocks;     // how many blocks are behind the second side: the join, and before it one that only has the first side's constant
    uint8_t edge_count;
    bool truth;
    bool flip;          // SEEN is the opposite of the phi
    WfB1Val left;
    WfB1Val right;
    uint32_t edges[BUSTER_WF_SINK_JOIN_EDGES];
};

// A side of a join that still has to branch by itself.
typedef struct WfB1SinkSide WfB1SinkSide;
struct WfB1SinkSide
{
    WfB1Val v;
    uint32_t row; // its jump
    uint32_t arm; // as LEFT_ARM and RIGHT_ARM
    bool flip;    // its reader wants the opposite
};

typedef struct WfB1SinkCtrl WfB1SinkCtrl;
struct WfB1SinkCtrl
{
    uint32_t bb_head;
    uint32_t bb_step;
    uint32_t bb_end;
    uint32_t others;   // the open edges of an `if` for a condition that doesn't hold. If KNOWN says anything, that is one branch's
    uint32_t test_row; // the rows of its condition start here,
    uint32_t body_row; // and end here
    uint32_t step_start;
    uint32_t step_end;
    uint32_t sw_idx;
    uint32_t loc_mark;
    uint8_t has_else;
    uint8_t then_term;
    uint8_t known; // enum WfB1Known, of an `if`'s condition
    uint8_t pad0;
};

#define BUSTER_WF_SINK_MAX_SC 128u
#define BUSTER_WF_SINK_MAX_CAST 64u
#define BUSTER_WF_SINK_MAX_SW 32u
#define BUSTER_WF_SINK_MAX_CASES 2048u

typedef struct WfB1SinkSwitchRec WfB1SinkSwitchRec;
struct WfB1SinkSwitchRec
{
    uint32_t cond_id;
    uint32_t cond_bb; // dispatch_bb when is_i128
    uint32_t default_bb;
    uint32_t case_head;
    uint32_t case_count;
    uint32_t bb_end;
    uint32_t cond_ty; // the controlling expression's, promoted
    int64_t value;    // and its value, if it is known
    bool known;
    bool is_i128;
};

typedef struct WfB1SinkCaseNode WfB1SinkCaseNode;
struct WfB1SinkCaseNode
{
    int64_t val;
    uint32_t target_bb;
    uint32_t next;
};

typedef struct WfB1SinkI128Case WfB1SinkI128Case;
struct WfB1SinkI128Case
{
    __int128 lo;
    __int128 hi;
    uint32_t target_bb;
    uint32_t next;
};

typedef struct WfB1LiveFrame WfB1LiveFrame;
struct WfB1LiveFrame
{
    WfB1LiveFrame* prev;
    WfB1Val* vals;
    const uint32_t* count_ptr;
    uint32_t fixed_count;
    uint32_t* raw_ids;
};

typedef struct WfB1LocFast WfB1LocFast;
struct WfB1LocFast
{
    uint32_t var_id;     // local var_id (if HAS_VAR) or local sym_id (if HAS_SYM)
    uint32_t wf_ty;
    uint32_t meta_fast;  // (opt_ty << 8) | WF_B1_V_VAR when HAS_VAR && !HAS_MFL, else 0
    uint32_t aux;        // bits [0:7] = BUSTER_WF_B1_LOC_* flags, bits [8:31] = opt_ty
};
_Static_assert(sizeof(WfB1LocFast) == 16u, "WfB1LocFast must be 16 bytes for single-cache-line local lookup");

typedef struct WfB1SinkCtx WfB1SinkCtx;
struct WfB1SinkCtx
{
    void* fc_ptr;
    void* mc_ptr;
    WfOptSsaBuilder* ssa;
    const uint8_t* refused_ptr;
    const bool* cur_term_ptr;
    const WfB1LocFast* loc_fast;
    uint32_t ident_cap;
    uint32_t body_limit;
    uint32_t stmt_ctrl_base;
    uint32_t expr_depth;
    uint32_t live_depth;
    uint32_t stmt_depth;
    uint32_t sw_count;
    uint32_t case_used;
    uint32_t i128_case_used;
    uint32_t expr_next_p;
    uint32_t loops; // those around the statement that is being lowered
    bool failed;
    WfB1LiveFrame* live_head;

    WfB1Val pre_vtop;
    WfB1Val stmt_last_val;
    WfB1Val vstk[BUSTER_WF_EXPR_STACK_CAP];
    uint16_t vstk_sb[128];
    uint16_t vstk_vsp[128];
    uint32_t cast_wty[BUSTER_WF_SINK_MAX_CAST];
    uint32_t cast_oty[BUSTER_WF_SINK_MAX_CAST];
    uint32_t cast_top;
    WfB1SinkScEntry sc_stk[BUSTER_WF_SINK_MAX_SC];
    uint32_t sc_top;
    WfB1SinkCtrl sctrl[BUSTER_WF_MAX_CONTROL];
    WfB1SinkSwitchRec sws[BUSTER_WF_SINK_MAX_SW];
    WfB1SinkCaseNode cases[BUSTER_WF_SINK_MAX_CASES];
    uint32_t join_seen; // the value of the newest join, or UINT32_MAX
    uint32_t join_next;
    uint32_t ways[2]; // of a condition that wf_sink_sc_reduce decided: its open edges for false and for true
    WfB1SinkJoin joins[BUSTER_WF_SINK_JOINS]; // the last ones, by turns
};

// Forward declarations of Arm 2 sink callbacks (defined in compiler/opt/b1_sink.c).
static void wf_sink_ensure_open_bb(WfB1SinkCtx* sink);
static void wf_sink_end_no_return(WfB1SinkCtx* sink);
static void wf_sink_refuse_cap(WfB1SinkCtx* sink, const char* msg);
static void wf_sink_handle_label(WfB1SinkCtx* sink, uint32_t id, uint32_t ctrl_st);
static bool wf_sink_is_decl_ident(WfB1SinkCtx* sink, uint32_t id);
static uint32_t wf_sink_try_fast_assign(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end);
static uint32_t wf_sink_local_decl(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool for_init);
static uint32_t wf_sink_start_if_while(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool is_while, uint32_t ctrl_st, uint32_t* out_ctrl_st);
static uint64_t wf_sink_close_brace(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st, uint8_t closed_d);
static uint64_t wf_sink_close_single(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st);
static uint32_t wf_sink_handle_return(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end);
static uint64_t wf_sink_stmt_other(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st);
static void wf_sink_push_block_ctrl(WfB1SinkCtx* sink, uint32_t csp, uint8_t nbd);

static WfB1Val wf_sink_eval_ident(WfB1SinkCtx* sink, uint32_t id, uint32_t p);
static WfB1Val wf_sink_eval_direct_call(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io);
static WfB1Val wf_sink_eval_rare_atom(WfB1SinkCtx* sink, uint32_t* p_io);
static uint32_t wf_sink_eval_lparen_type(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* d_osp_io, uint32_t* otop_io,
                                         uint32_t sb, WfB1Val* out_val);
typedef struct WfB1FnCtx WfB1FnCtx;
static WfB1Val wf_b1_emit_member(WfB1FnCtx* fc, WfB1Val base, bool is_arrow, uint32_t field_id);
static WfB1Val wf_b1_store_to_lval(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs);
static WfB1Val wf_sink_eval_postfix_slow(WfB1SinkCtx* sink, WfB1Val base, uint32_t* p_io);
static WfB1Val wf_b1_emit_assign(WfB1FnCtx* fc, uint8_t tok_op, WfB1Val lhs, WfB1Val rhs);
static WfB1Val wf_b1_emit_binop(WfB1FnCtx* fc, uint8_t tok, WfB1Val lhs, WfB1Val rhs);
static WfB1Val wf_sink_eval_unary_or_cast(WfB1SinkCtx* sink, uint8_t uop, WfB1Val v, uint32_t cty, uint32_t coty);
static void wf_sink_discard_cold(WfB1SinkCtx* sink, WfB1Val v, uint32_t s, uint32_t e);
static void wf_sink_c23_discard_cold(WfB1SinkCtx* sink, WfB1Val v, uint32_t s, uint32_t e);
static bool wf_sink_sc_push(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* vsp_io, uint32_t* d_osp_io, uint32_t* otop_io,
                            uint32_t sb, WfB1Val vtop, uint32_t push_op);
static WfB1Val wf_sink_sc_reduce(WfB1SinkCtx* sink, uint32_t op_packed, WfB1Val vtop, uint32_t* vsp_io, bool test);

// The value V of the expression [s, e) that nobody uses: an object's place is read if it has to be (wf_discard_access_cold).
static inline __attribute__((always_inline)) void wf_sink_discard(WfB1SinkCtx* sink, WfB1Val v, uint32_t s, uint32_t e)
{
    _Static_assert(WF_B1_V_BF_VAR - WF_B1_V_VAR == 5u, "the kinds of places are together");
    if (BUSTER_UNLIKELY((v.meta & 0x0Fu) - WF_B1_V_VAR <= WF_B1_V_BF_VAR - WF_B1_V_VAR))
    {
        wf_sink_discard_cold(sink, v, s, e);
    }
}

// The value V of the expression statement [s, semi) in a body that ends at BODY_END. The last one of a statement expression's block has that one's
// value, unless it is the body of an `if` or a loop.
static inline __attribute__((always_inline)) void wf_sink_stmt_value(WfEngine* eng, WfB1SinkCtx* sink, const uint8_t* kinds, WfB1Val v, uint32_t s, uint32_t semi, uint32_t body_end)
{
    bool last = false;
    if (BUSTER_UNLIKELY(sink->stmt_depth != 0u))
    {
        const uint8_t before = kinds[s - 1u];
        sink->stmt_last_val = v;
        last = semi + 1u == body_end && before != WF_TOK_RPAREN && before != WF_TOK_KW_ELSE && before != WF_TOK_KW_DO;
    }
    if (!last)
    {
        if (BUSTER_UNLIKELY(eng->c23_nodiscard != NULL))
        {
            wf_sink_c23_discard_cold(sink, v, s, semi);
        }
        wf_sink_discard(sink, v, s, semi);
    }
}
