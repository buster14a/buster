// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 Arm 2 (#4966 dual-compiled c_wavefront_lower.c reduction sink) header.
// Included ONLY inside c_wavefront_lower.c when BUSTER_WF_IR_SINK == 1 (+0 B in -O0 buster-wf-cc).
#pragma once

#include <buster/compiler/c_wavefront_base.h>
#include <buster/compiler/c_wavefront_opt_ir.h>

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

typedef struct WfB1SinkScEntry WfB1SinkScEntry;
struct WfB1SinkScEntry
{
    uint8_t kind;      // 1 = LAND, 2 = LOR, 3 = TERN_Q, 4 = TERN_C
    uint8_t true_term;
    uint8_t is_gnu_elvis;
    uint8_t pad0;
    uint32_t bb_lhs_exit;
    uint32_t bb_rhs;
    uint32_t bb_end;
    uint32_t cond_br_id;
    uint32_t true_val_id;
    uint32_t true_wty;
    uint32_t true_oty;
    uint32_t true_exit_bb;
    WfB1Val true_val;
};

typedef struct WfB1SinkCtrl WfB1SinkCtrl;
struct WfB1SinkCtrl
{
    uint32_t bb_head;
    uint32_t bb_step;
    uint32_t bb_end;
    uint32_t cond_br_id;
    uint32_t step_start;
    uint32_t step_end;
    uint32_t sw_idx;
    uint32_t loc_mark;
    uint8_t has_else;
    uint8_t then_term;
    uint8_t pad0[2];
};

#define BUSTER_WF_SINK_MAX_SC 128u
#define BUSTER_WF_SINK_MAX_CAST 64u
#define BUSTER_WF_SINK_MAX_SW 32u
#define BUSTER_WF_SINK_MAX_CASES 2048u

typedef struct WfB1SinkSwitchRec WfB1SinkSwitchRec;
struct WfB1SinkSwitchRec
{
    uint32_t cond_id;
    uint32_t cond_bb;
    uint32_t default_bb;
    uint32_t case_head;
    uint32_t case_count;
    uint32_t bb_end;
    uint8_t cond_ir_ty;
    uint8_t pad0[3];
};

typedef struct WfB1SinkCaseNode WfB1SinkCaseNode;
struct WfB1SinkCaseNode
{
    int64_t val;
    uint32_t target_bb;
    uint32_t next;
};

typedef struct WfB1SinkCtx WfB1SinkCtx;
struct WfB1SinkCtx
{
    void* fc_ptr;
    void* mc_ptr;
    WfOptSsaBuilder* ssa;
    const uint8_t* refused_ptr;
    const bool* cur_term_ptr;
    const uint32_t* loc_var;
    const uint32_t* loc_wf_ty;
    const uint32_t* loc_opt_ty;
    const uint32_t* loc_sym;
    const uint8_t* loc_flags;
    uint32_t ident_cap;
    uint32_t body_limit;
    uint32_t stmt_ctrl_base;
    uint32_t expr_depth;
    uint32_t stmt_depth;
    uint32_t sw_count;
    uint32_t case_used;
    bool structured;
    bool failed;

    WfB1Val expr_ret;
    WfB1Val stmt_last_val;
    WfB1Val vstk[BUSTER_WF_EXPR_STACK_CAP];
    uint32_t cast_wty[BUSTER_WF_SINK_MAX_CAST];
    uint32_t cast_oty[BUSTER_WF_SINK_MAX_CAST];
    uint32_t cast_top;
    WfB1SinkScEntry sc_stk[BUSTER_WF_SINK_MAX_SC];
    uint32_t sc_top;
    WfB1SinkCtrl sctrl[BUSTER_WF_MAX_CONTROL];
    WfB1SinkSwitchRec sws[BUSTER_WF_SINK_MAX_SW];
    WfB1SinkCaseNode cases[BUSTER_WF_SINK_MAX_CASES];
};

// Forward declarations of Arm 2 sink callbacks (defined in c_wavefront_opt_b1_sink.c).
static void wf_sink_ensure_open_bb(WfB1SinkCtx* sink);
static void wf_sink_refuse_cap(WfB1SinkCtx* sink, const char* msg);
static void wf_sink_handle_label(WfB1SinkCtx* sink, uint32_t id);
static bool wf_sink_is_decl_ident(WfB1SinkCtx* sink, uint32_t id);
static bool wf_sink_try_fast_assign(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end);
static uint32_t wf_sink_local_decl(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool for_init);
static uint32_t wf_sink_start_if_while(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool is_while, uint32_t ctrl_st, uint32_t* out_ctrl_st);
static uint64_t wf_sink_close_brace(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st, uint8_t closed_d);
static uint64_t wf_sink_close_single(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st);
static uint32_t wf_sink_handle_return(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end);
static uint64_t wf_sink_stmt_other(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st);
static void wf_sink_push_block_ctrl(WfB1SinkCtx* sink, uint32_t csp);

static WfB1Val wf_sink_eval_ident(WfB1SinkCtx* sink, uint32_t id, uint32_t p);
static WfB1Val wf_sink_eval_direct_call(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io);
static WfB1Val wf_sink_eval_rare_atom(WfB1SinkCtx* sink, uint32_t* p_io);
static uint32_t wf_sink_eval_lparen_type(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* d_osp_io, uint32_t* otop_io,
                                         uint32_t sb, WfB1Val* out_val);
static WfB1Val wf_sink_eval_member(WfB1SinkCtx* sink, WfB1Val base, uint32_t field_id, bool is_arrow);
static WfB1Val wf_sink_eval_postfix_slow(WfB1SinkCtx* sink, WfB1Val base, uint32_t* p_io);
static WfB1Val wf_sink_eval_binop_or_assign(WfB1SinkCtx* sink, uint8_t tok, WfB1Val lv, WfB1Val rv);
static WfB1Val wf_sink_eval_unary_or_cast(WfB1SinkCtx* sink, uint8_t uop, WfB1Val v, uint32_t cty, uint32_t coty);
static bool wf_sink_sc_push(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* vsp_io, uint32_t* d_osp_io, uint32_t* otop_io,
                            uint32_t sb, WfB1Val vtop, uint32_t push_op);
static WfB1Val wf_sink_sc_reduce(WfB1SinkCtx* sink, uint32_t op_packed, WfB1Val vtop, uint32_t* vsp_io, uint32_t sb);
