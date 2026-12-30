// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 Arm 2 (#4966 dual-compiled compiler/lower.c reduction sink, #5523 Opt-2.2):
//   - Drives compiler/lower.c's dual-compiled wf_lower_function_body_impl & wf_eval_expr
//     directly into WfOptSsaBuilder with zero WF_MOP emission and zero x86 register allocation.
//   - Shares compiler/opt/b1.c + compiler/opt/b1_c17.c + WfOptSsaBuilder verbatim with Arm 1.
//   - Compiled ONLY when BUSTER_WF_IR_SINK == 1 (+0 B in -O0 buster-cc).
// Single return per function, zero extra glibc symbols.
#pragma once

#include <buster/compiler/opt/b1.c>

// ---------------------------------------------------------------------------
// 1. Size B1's tables in the shared structural scan of the captured function
// ---------------------------------------------------------------------------

typedef struct WfB1SinkPrescan WfB1SinkPrescan;
struct WfB1SinkPrescan
{
    uint32_t est_blocks;
    uint32_t est_insts;
    uint32_t est_vars;
};

BUSTER_WF_OPT_B1_WARM
static WfB1SinkPrescan wf_b1_sink_prescan(WfEngine* eng, uint32_t tok_count)
{
    WfBodyCounts body = { 0 };
    wf_structure_core(eng, &body);
    const WfB1SinkPrescan ps = {
        .est_blocks = body.braces * 2u + (body.semis >> 1) + body.colons + (tok_count >> 4) + 64u,
        .est_insts = tok_count + (tok_count >> 1) + 256u,
        .est_vars = (body.semis >> 1) + (tok_count >> 4) + 128u,
    };
    return ps;
}

// ---------------------------------------------------------------------------
// 2. Core Sink Context & Statement Helpers
// ---------------------------------------------------------------------------

static inline WfB1FnCtx* wf_sink_fc(WfB1SinkCtx* sink)
{
    return (WfB1FnCtx*)sink->fc_ptr;
}
static inline WfB1ModuleCtx* wf_sink_mc(WfB1SinkCtx* sink)
{
    return (WfB1ModuleCtx*)sink->mc_ptr;
}

static inline __attribute__((always_inline)) WfB1Val wf_sink_eval_expr_val(WfB1SinkCtx* sink, uint32_t p, uint32_t d_osp, uint32_t* out_next_p)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfB1Val v = wf_sink_walk_expr(fc->eng, p, d_osp);
    if (out_next_p != NULL)
    {
        *out_next_p = sink->expr_next_p;
    }
    return v;
}

static void wf_sink_ensure_open_bb(WfB1SinkCtx* sink)
{
    wf_b1_ensure_open_bb(wf_sink_fc(sink));
}

// The end of an expression statement. The expression around a statement expression goes on, where nothing leads.
static void wf_sink_end_no_return(WfB1SinkCtx* sink)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    wf_b1_end_no_return(fc);
    if (BUSTER_UNLIKELY(sink->stmt_depth != 0u))
    {
        wf_b1_ensure_open_bb(fc);
    }
}

static void wf_sink_refuse_cap(WfB1SinkCtx* sink, const char* msg)
{
    sink->failed = true;
    wf_b1_refuse(wf_sink_fc(sink), WF_B1_REFUSE_CAP_EXCEEDED, msg);
}

// The `;` that a statement has to have at P, where its expression ended.
static inline uint32_t wf_sink_semi(WfB1SinkCtx* sink, uint32_t p)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    const bool there = eng->tok_kind[p] == WF_TOK_SEMI;
    if (BUSTER_UNLIKELY(!there))
    {
        wf_fail_expected_semi_cold(eng);
    }
    return p + (there ? 1u : 0u);
}

// The token KIND that has to stand at P, such as the `)` behind a condition.
static inline uint32_t wf_sink_token(WfB1SinkCtx* sink, uint32_t p, uint8_t kind)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    const bool there = eng->tok_kind[p] == kind;
    wf_expect(eng, there, p);
    return p + (there ? 1u : 0u);
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_handle_label(WfB1SinkCtx* sink, uint32_t id, uint32_t ctrl_st)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint32_t csp = ctrl_st >> 8;
    const uint32_t cbase = sink->stmt_ctrl_base != 0u ? sink->stmt_ctrl_base : 1u;
    for (uint32_t i = csp; i > cbase; i -= 1u)
    {
        const uint8_t ck = eng->ctrl[i - 1u].kind;
        if (ck == 3u || ck == 4u || ck == 6u)
        {
            fc->ssa->has_goto = true;
            break;
        }
    }
    wf_b1_label_enters(fc, 0u);
    WfJumpName* const name = wf_jump_name_cold(eng, id);
    const uint32_t lbb = wf_b1_label_bb(fc, id, name, false);
    if (wf_b1_ok(fc))
    {
        const uint32_t li = name->b1_slot;
        if (fc->lbl_defined[li] != 0u)
        {
            wf_fail_undeclared_cold(eng, id, "redefinition of label");
        }
        fc->lbl_defined[li] = 1u;
        wf_jump_place(eng, name);
        wf_b1_switch_bb(fc, lbb);
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_is_decl_ident(WfB1SinkCtx* sink, uint32_t id)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    bool is_d = false;
    if (!wf_b1d_is_local_ident(fc->mc, id))
    {
        is_d = wf_b1d_is_typedef_name(fc, id) || (fc->opt != NULL && id == fc->opt->id_atomic && id != 0u);
    }
    return is_d;
}

// A block declares the enumerator id. If B1 reads the block, a variable of this name in an outer one would still be found first
// (loc_fast), so the function takes -O0's code.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_declare_enumerator_cold(WfEngine* eng, uint32_t id)
{
    WfB1SinkCtx* const sink = eng->opt != NULL ? (WfB1SinkCtx*)eng->opt->b1_sink : NULL;
    if (sink != NULL && wf_b1d_is_local_ident(wf_sink_fc(sink)->mc, id))
    {
        wf_b1_refuse(wf_sink_fc(sink), WF_B1_REFUSE_UNSUPPORTED_STMT, "an enumerator that hides a variable");
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_push_block_ctrl(WfB1SinkCtx* sink, uint32_t csp, uint8_t nbd)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    wf_ctrl_push(&fc->eng->ctrl[csp], 5u, nbd, 0u, 0u, 0u, 0u, fc->eng->undo_count);
    memset(&sink->sctrl[csp], 0, sizeof(sink->sctrl[csp]));
    sink->sctrl[csp].loc_mark = fc->loc_undo_count;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_sink_try_fast_assign(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end)
{
    uint32_t next_p = 0u;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1ModuleCtx* const mc = fc->mc;
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t id = datas[p];
    const WfB1LocFast lf = mc->loc_fast[id];
    if (BUSTER_LIKELY(lf.meta_fast != 0u))
    {
        const uint8_t k1 = kinds[p + 1u];
        const uint32_t lvar = lf.var_id;
        const uint32_t lwty = lf.wf_ty;
        if (k1 == WF_TOK_ASSIGN)
        {
            if (BUSTER_LIKELY((lf.aux & 3u) == 0u && !wf_ty_is_bool(lwty)))
            {
                const uint8_t lir = ssa->vars[lvar].ir_ty;
                const uint8_t k2 = (p + 2u < body_end) ? kinds[p + 2u] : WF_TOK_EOF;
                const uint8_t k3 = (p + 3u < body_end) ? kinds[p + 3u] : WF_TOK_EOF;
                bool handled = false;
                if (k3 == WF_TOK_SEMI)
                {
                    uint32_t rval_id = BUSTER_WF_IR_VAL_NONE;
                    if (k2 == WF_TOK_INT)
                    {
                        const int64_t imm = (int64_t)(int32_t)datas[p + 2u];
                        if (lir >= WF_IR_TY_I8 && lir <= WF_IR_TY_I64)
                        {
                            rval_id = wf_b1_emit_iconst(fc, lir, (uint64_t)imm);
                        }
                        else if (lir == WF_IR_TY_PTR && imm == 0)
                        {
                            const uint32_t z = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
                            rval_id = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, z);
                        }
                    }
                    else if (k2 == WF_TOK_IDENT)
                    {
                        const WfB1LocFast rf = mc->loc_fast[datas[p + 2u]];
                        if (rf.meta_fast != 0u && wf_b1_same_ir_wty(rf.wf_ty, lwty) && (rf.aux & 3u) == 0u && !wf_convert_differs(lwty, rf.wf_ty))
                        {
                            rval_id = wf_opt_ssa_read_var(ssa, rf.var_id, 0u, 0u);
                        }
                    }
                    if (rval_id != BUSTER_WF_IR_VAL_NONE && wf_opt_ssa_write_var(ssa, lvar, rval_id, 0u, 0u))
                    {
                        next_p = p + 4u;
                        handled = true;
                    }
                }
                if (!handled)
                {
                    uint32_t q = p + 2u;
                    WfB1Val cv;
                    if (k2 == WF_TOK_IDENT && k3 == WF_TOK_LPAREN &&
                        (mc->loc_fast[datas[p + 2u]].aux & BUSTER_WF_B1_LOC_ANY_MASK) == 0u &&
                        wf_bind_sym_kind(eng->binds[datas[p + 2u]]) == WF_SYM_FUNC)
                    {
                        cv = wf_sink_eval_direct_call(sink, datas[p + 2u], &q);
                        if (BUSTER_LIKELY(wf_b1_ok(fc)) && BUSTER_UNLIKELY(q >= body_end || kinds[q] != WF_TOK_SEMI))
                        {
                            sink->pre_vtop = cv;
                            cv = wf_sink_eval_expr_val(sink, q, 0u, &q);
                        }
                    }
                    else
                    {
                        cv = wf_sink_eval_expr_val(sink, q, 0u, &q);
                    }
                    if (BUSTER_LIKELY(wf_b1_ok(fc)))
                    {
                        cv = wf_b1_promote_field(fc, cv);
                        if (BUSTER_UNLIKELY(wf_b1_v_kind(cv) == WF_B1_V_FN_SYM))
                        {
                            cv.wf_ty = wf_b1_fn_ptr_type(fc, cv);
                        }
                        (void)wf_b1_refuse_type(fc, wf_ty_strip_bitfield(cv.wf_ty));
                        const uint32_t rval_id = wf_b1_convert_to(fc, cv, lwty);
                        if (BUSTER_LIKELY(wf_b1_ok(fc) && rval_id != BUSTER_WF_IR_VAL_NONE))
                        {
                            (void)wf_opt_ssa_write_var(ssa, lvar, rval_id, 0u, 0u);
                        }
                        if (BUSTER_UNLIKELY(q < body_end && kinds[q] == WF_TOK_COMMA && wf_b1_ok(fc)))
                        {
                            const WfB1Val v = wf_sink_eval_expr_val(sink, q + 1u, 0x40u, &q);
                            wf_sink_discard(sink, v, p, q);
                        }
                    }
                    next_p = wf_sink_semi(sink, q);
                }
            }
        }
        else if (k1 == WF_TOK_ARROW)
        {
            if (p + 4u < body_end)
            {
                const uint8_t k4 = kinds[p + 4u];
                const uint8_t k5 = (p + 5u < body_end) ? kinds[p + 5u] : WF_TOK_EOF;
                uint32_t q = p + 4u;
                WfB1Val rv = wf_b1_v_none();
                bool have_rv = false;
                if (k5 == WF_TOK_SEMI)
                {
                    if (k4 == WF_TOK_INT)
                    {
                        rv = wf_b1_make_imm_i((int64_t)(int32_t)datas[p + 4u], wf_ty_scalar(2u, false));
                        q = p + 5u;
                        have_rv = true;
                    }
                    else if (k4 == WF_TOK_IDENT)
                    {
                        const WfB1LocFast rf = mc->loc_fast[datas[p + 4u]];
                        if (rf.meta_fast != 0u)
                        {
                            rv = (WfB1Val){ (uint64_t)rf.var_id, rf.wf_ty, rf.meta_fast };
                            q = p + 5u;
                            have_rv = true;
                        }
                    }
                }
                if (!have_rv)
                {
                    rv = wf_sink_eval_expr_val(sink, q, 0u, &q);
                }
                if (BUSTER_LIKELY(wf_b1_ok(fc)))
                {
                    const WfB1Val mv =
                        wf_b1_emit_member(fc, (WfB1Val){ (uint64_t)lvar, lwty, lf.meta_fast }, true, datas[p + 2u]);
                    (void)wf_b1_store_to_lval(fc, mv, rv);
                    if (BUSTER_UNLIKELY(q < body_end && kinds[q] == WF_TOK_COMMA && wf_b1_ok(fc)))
                    {
                        const WfB1Val v = wf_sink_eval_expr_val(sink, q + 1u, 0x40u, &q);
                        wf_sink_discard(sink, v, p, q);
                    }
                }
                next_p = wf_sink_semi(sink, q);
            }
        }
        else if ((lf.aux & 3u) == 0u && (lwty & ~UINT32_C(7)) == 0u && (lwty & 3u) >= 2u)
        {
            const uint8_t lir = ssa->vars[lvar].ir_ty;
            const uint32_t cur = wf_opt_ssa_read_var(ssa, lvar, 0u, 0u);
            const uint32_t one = wf_b1_emit_iconst(fc, lir, 1u);
            const uint8_t iop = k1 == WF_TOK_INC ? WF_IR_OP_ADD : WF_IR_OP_SUB;
            const uint32_t nxt = BUSTER_LIKELY(fc->int_flags == 0u)
                                     ? wf_b1_emit_op2(fc, iop, lir, cur, one)
                                     : wf_b1_emit_int(fc, iop, lir, fc->int_flags, cur, one);
            if (BUSTER_LIKELY(wf_b1_ok(fc) && nxt != BUSTER_WF_IR_VAL_NONE))
            {
                (void)wf_opt_ssa_write_var(ssa, lvar, nxt, 0u, 0u);
            }
            next_p = p + 3u;
        }
    }
    return next_p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_handle_return(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1ModuleCtx* const mc = fc->mc;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t* const datas = fc->eng->tok_data;
    p += 1u;
    if (p < body_end && kinds[p] != WF_TOK_SEMI)
    {
        bool fast_done = false;
        if (p + 1u < body_end && kinds[p + 1u] == WF_TOK_SEMI && !wf_ty_is_bool(fc->ret_wf_ty))
        {
            const uint8_t rk = kinds[p];
            uint32_t ret_id = BUSTER_WF_IR_VAL_NONE;
            if (rk == WF_TOK_INT && fc->ret_ir_ty >= WF_IR_TY_I8 && fc->ret_ir_ty <= WF_IR_TY_I64)
            {
                ret_id = wf_b1_emit_iconst(fc, fc->ret_ir_ty, (uint64_t)(int64_t)(int32_t)datas[p]);
            }
            else if (rk == WF_TOK_IDENT)
            {
                const uint32_t rid = datas[p];
                const WfB1LocFast rf = (rid != 0u && rid < mc->ident_cap) ? mc->loc_fast[rid]
                                                                          : (WfB1LocFast){ 0u, 0u, 0u, 0u };
                if (rf.meta_fast != 0u && wf_b1_same_ir_wty(rf.wf_ty, fc->ret_wf_ty) && (rf.aux & 3u) == 0u && !wf_convert_differs(fc->ret_wf_ty, rf.wf_ty))
                {
                    ret_id = wf_opt_ssa_read_var(ssa, rf.var_id, 0u, 0u);
                }
            }
            if (ret_id != BUSTER_WF_IR_VAL_NONE)
            {
                (void)wf_b1_emit_op1(fc, WF_IR_OP_RET, WF_IR_TY_VOID, ret_id);
                fc->cur_terminated = true;
                p += 2u;
                fast_done = true;
            }
        }
        if (!fast_done)
        {
            const WfB1Val rv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            // The type of a function's name is the one that it returns.
            if (BUSTER_UNLIKELY(wf_b1_is_void(fc->ret_wf_ty) && (!wf_b1_is_void(rv.wf_ty) || wf_b1_v_kind(rv) == WF_B1_V_FN_SYM)))
            {
                wf_fail_return_cold(fc->eng, true);
            }
            p = wf_sink_semi(sink, p);
            if (wf_b1_ok(fc))
            {
                wf_b1_emit_return_val(fc, true, rv);
            }
        }
    }
    else
    {
        if (BUSTER_UNLIKELY(!wf_b1_is_void(fc->ret_wf_ty)))
        {
            wf_fail_return_cold(fc->eng, false);
        }
        p = wf_sink_semi(sink, p);
        wf_b1_emit_return_val(fc, false, wf_b1_v_none());
    }
    return p;
}

// ---------------------------------------------------------------------------
// 3. Expression Sink Callbacks (called by compiler/lower.c's wf_eval_expr)
// ---------------------------------------------------------------------------

// The end of the argument that starts at P: the comma or the parenthesis after it.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_arg_end(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    return wf_list_value_end_cold(kinds, p, limit);
}

// The type of the expression from S to E as a value, which nothing evaluates.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_unevaluated_type(WfB1SinkCtx* sink, uint32_t s, uint32_t e)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    const uint32_t ty = wf_infer_value_type_cold(eng, s, e).word;
    wf_bind_pop_to(eng, binds);
    if (tags < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tags);
    }
    return ty;
}

// The call of the builtin ROW, which has no keyword, with its parenthesis at *P_IO, which goes behind it, and OUT gets its value. The
// ones that name an instruction ask for it, whatever the target has.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_named_builtin(WfB1SinkCtx* sink, const WfNamedBuiltinRow* row, uint32_t* p_io, WfB1Val* out)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    const WfNamedBuiltin which = (WfNamedBuiltin)(row - wf_named_builtins);
    const uint8_t* const params = row->sig.params;
    WfB1Val args[4] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
    int32_t picks[64];
    const uint32_t cap = (uint32_t)(sizeof(picks) / sizeof(picks[0]));
    uint32_t typed = 0u; // the type of an argument that isn't evaluated
    uint32_t last = 0u;  // where the last argument that is evaluated starts
    int64_t imm = 0;
    uint32_t n = 0u;
    uint32_t n_stored = 0u;
    const uint32_t lparen = *p_io;
    uint32_t p = lparen;
    bool more = true;
    WfB1LiveFrame* const saved_head = sink->live_head;
    WfB1LiveFrame lf_args = { saved_head, args, &n_stored, 0u, NULL };
    sink->live_head = &lf_args;
    sink->live_depth += 1u;
    while (more && p + 1u < limit && (n != 0u || kinds[p + 1u] != WF_TOK_RPAREN) && wf_b1_ok(fc))
    {
        const uint8_t param = params[n < 4u ? n : 3u];
        if (param == WF_BT_TYPED)
        {
            const uint32_t end = wf_sink_arg_end(kinds, p + 1u, limit);
            typed = which == WF_BUILTIN_NONDETERMINISTIC ? wf_sink_unevaluated_type(sink, p + 1u, end) : typed;
            // -O0's copy of the reader finds the errors in it, but for a name's, which the typer finds.
            fc->unread = fc->unread || p + 2u != end || which != WF_BUILTIN_NONDETERMINISTIC;
            p = end;
        }
        else if (param == WF_BT_CONSTANT)
        {
            const uint32_t end = wf_sink_arg_end(kinds, p + 1u, limit);
            uint32_t next = p + 1u;
            imm = wf_const_count_cold(eng, p + 1u, end, WF_CONTEXT_OPERAND, &next);
            fc->unread = fc->unread || next != end;
            if (which == WF_BUILTIN_SHUFFLEVECTOR && n - 2u < cap)
            {
                picks[n - 2u] = imm < -1 || imm > INT32_MAX ? INT32_MAX : (int32_t)imm; // one that neither vector has
            }
            p = end;
        }
        else
        {
            last = p + 1u;
            const WfB1Val v = wf_sink_eval_expr_val(sink, p + 1u, 0u, &p);
            if (n < 4u)
            {
                args[n] = v;
                n_stored = n + 1u;
            }
        }
        n += 1u;
        more = p < limit && kinds[p] == WF_TOK_COMMA;
    }
    sink->live_depth -= 1u;
    sink->live_head = saved_head;
    if (which >= WF_BUILTIN_ADD_OVERFLOW && which <= WF_BUILTIN_MUL_OVERFLOW && n == 3u && wf_b1_ok(fc))
    {
        wf_overflow_check_object_at_cold(eng, last, p);
    }
    const uint32_t behind = wf_b1d_skip_balanced(kinds, *p_io, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    fc->unread = fc->unread || (n == 0u ? p + 2u : p + 1u) != behind;
    *p_io = behind;
    wf_builtin_check_count_cold(eng, &row->sig, n);

    // The words among the arguments, as their parameters' types. wf_b1_vec_builtin converts one that goes with vectors.
    uint32_t words[4] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
    const bool vectors = wf_builtin_type_is_vector(params[0]) || wf_builtin_type_is_vector(params[1]);
    for (uint32_t k = 0u; k < n_stored && wf_b1_ok(fc); k += 1u)
    {
        const uint32_t arg_ty = wf_ty_strip_bitfield(args[k].wf_ty);
        if (wf_builtin_type_is_vector(params[k]))
        {
            if (!wf_builtin_is_vector_cold(eng, params[k], arg_ty))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a builtin's argument that is no vector of its size");
            }
        }
        else if (!vectors && params[k] >= WF_BT_BOOL && params[k] <= WF_BT_POINTER)
        {
            words[k] = wf_b1_materialize_as(fc, args[k], wf_builtin_type_cold(eng, params[k]).word);
        }
    }
    const bool is64 = params[0] == WF_BT_ULONG || params[0] == WF_BT_ULLONG;
    const uint8_t ty = is64 ? WF_IR_TY_I64 : WF_IR_TY_I32;
    const uint32_t rty = row->sig.result != WF_BT_NONE && row->sig.result < WF_BT_SAME ? wf_builtin_type_cold(eng, row->sig.result).word : 0u;
    uint32_t what = 0u; // for wf_b1_vec_builtin
    uint32_t insn = 0u;
    *out = wf_b1_make_imm_i(0, wf_ty_void());
    if (wf_b1_ok(fc) && !eng->failed)
    {
        // A switch over every builtin of the table, so that a new one needs a decision here, too (#6341).
        switch (which)
        {
            case WF_BUILTIN_POPCOUNT:
            case WF_BUILTIN_POPCOUNTL:
            case WF_BUILTIN_POPCOUNTLL: *out = wf_b1_emit_popcount(fc, words[0], is64); break;
            case WF_BUILTIN_PARITY:
            case WF_BUILTIN_PARITYL:
            case WF_BUILTIN_PARITYLL: *out = wf_b1_emit_binop(fc, WF_TOK_AMP, wf_b1_emit_popcount(fc, words[0], is64), wf_b1_make_imm_i(1, rty)); break;
            case WF_BUILTIN_CLZL: *out = wf_b1_emit_bitscan(fc, WF_TOK_KW_BUILTIN_CLZLL, args[0]); break;
            case WF_BUILTIN_CTZL: *out = wf_b1_emit_bitscan(fc, WF_TOK_KW_BUILTIN_CTZLL, args[0]); break;
            case WF_BUILTIN_FFS:
            case WF_BUILTIN_FFSL:
            case WF_BUILTIN_FFSLL: *out = wf_b1_emit_ffs(fc, words[0], params[0] != WF_BT_INT); break;
            case WF_BUILTIN_ADD_OVERFLOW: *out = wf_b1_emit_overflow(fc, WF_TOK_PLUS, args[0], args[1], args[2]); break;
            case WF_BUILTIN_SUB_OVERFLOW: *out = wf_b1_emit_overflow(fc, WF_TOK_MINUS, args[0], args[1], args[2]); break;
            case WF_BUILTIN_MUL_OVERFLOW: *out = wf_b1_emit_overflow(fc, WF_TOK_STAR, args[0], args[1], args[2]); break;
            case WF_BUILTIN_UNREACHABLE: fc->no_return_at = fc->ssa->draft_count; break;
            case WF_BUILTIN_TRAP:
            {
                (void)wf_b1_emit_imm(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u);
                fc->cur_terminated = true;
                const uint8_t before = kinds[behind - 4u];
                fc->unread = fc->unread || before == WF_TOK_KW_RETURN || before == WF_TOK_ASSIGN; // nothing asks for its value from here on
            }
            break;
            case WF_BUILTIN_PREFETCH:
            {
                // The second argument says whether a write follows. No baseline instruction does, so a read's hint stands for both.
                const int64_t locality = n > 2u && wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : 3;
                wf_b1_emit_x86_sys(fc, WF_X86_PREFETCHNTA + (uint32_t)(locality & 3), words[0]);
            }
            break;
            case WF_BUILTIN_ASSUME: wf_declare_operand(eng, lparen + 1u, behind); break;
            case WF_BUILTIN_CONSTANT_P:
            {
                const WfConst c = wf_const_expr_cold(eng, lparen - 1u, behind);
                wf_declare_operand(eng, lparen + 1u, behind);
                *out = wf_b1_make_imm_i(wf_const_is_integer(&c) ? (int64_t)c.integer : 0, wf_ty_scalar(2u, false));
            }
            break;
            case WF_BUILTIN_TYPES_COMPATIBLE_P:
            case WF_BUILTIN_CHOOSE_EXPR: break; // B1 leaves them to -O0's code
            case WF_BUILTIN_FABS:
            case WF_BUILTIN_FABSF:
            {
                // Its bits without the sign's.
                const bool wide = which == WF_BUILTIN_FABS;
                const uint8_t bits = wide ? WF_IR_TY_I64 : WF_IR_TY_I32;
                const uint32_t mask = wf_b1_emit_iconst(fc, bits, wide ? INT64_MAX : INT32_MAX);
                const uint32_t v = wf_b1_emit_op2(fc, WF_IR_OP_AND, bits, wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, bits, words[0]), mask);
                *out = wf_b1_make_rval(wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, wide ? WF_IR_TY_F64 : WF_IR_TY_F32, v), rty, 0u);
            }
            break;
            case WF_BUILTIN_ALLOCA:
            {
                const uint32_t none = BUSTER_WF_IR_VAL_NONE;
                const uint32_t at = wf_b1_emit_checked(fc, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, words[0], none, none, wf_ir_aux_pack(0u, 16u), 0u, wf_ir_meta_pack(16u, 0u));
                *out = wf_b1_make_rval(at, rty, 0u);
            }
            break;
            case WF_BUILTIN_COMPLEX: wf_b1_refuse(fc, WF_B1_REFUSE_COMPLEX_TYPE, "a complex value"); break;
            case WF_BUILTIN_ROTATELEFT32:
            case WF_BUILTIN_ROTATELEFT64:
            case WF_BUILTIN_ROTATERIGHT32:
            case WF_BUILTIN_ROTATERIGHT64:
            {
                const bool left = which == WF_BUILTIN_ROTATELEFT32 || which == WF_BUILTIN_ROTATELEFT64;
                const uint32_t mask = wf_b1_emit_iconst(fc, ty, is64 ? 63u : 31u);
                const uint32_t by = wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, words[1], mask);
                const uint32_t rest = wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, wf_b1_emit_op1(fc, WF_IR_OP_NEG, ty, words[1]), mask);
                const uint32_t up = wf_b1_emit_op2(fc, WF_IR_OP_SHL, ty, words[0], left ? by : rest);
                const uint32_t dn = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, words[0], left ? rest : by);
                *out = wf_b1_make_rval(up == dn ? up : wf_b1_emit_op2(fc, WF_IR_OP_OR, ty, up, dn), rty, 0u);
            }
            break;
            case WF_BUILTIN_SHUFFLEVECTOR:
            {
                if (n - 2u > cap)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a shuffle to more than 64 lanes");
                }
                else
                {
                    *out = wf_b1_vec_shufflevector(fc, args[0], args[1], picks, n - 2u);
                }
            }
            break;
            case WF_BUILTIN_NONDETERMINISTIC: *out = wf_b1_refuse_type(fc, typed) ? *out : wf_b1_vec_any(fc, typed); break;
            case WF_BUILTIN_XGETBV:
            {
                const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 8u, 8u);
                (void)wf_b1_emit_store(fc, 0u, block, words[0], 0u, wf_ir_meta_pack(4u, 0u));
                wf_b1_emit_x86_sys(fc, WF_X86_XGETBV, block);
                *out = wf_b1_make_rval(wf_b1_word_at(fc, block, 0u), rty, 0u);
            }
            break;
            case WF_BUILTIN_BZHI_SI:
            case WF_BUILTIN_BZHI_DI: *out = wf_b1_make_rval(wf_b1_emit_x86(fc, WF_X86_BZHI, words[0], words[1]), rty, 0u); break;
            case WF_BUILTIN_TZCNT_U32:
            case WF_BUILTIN_TZCNT_U64: *out = wf_b1_make_rval(wf_b1_emit_x86(fc, WF_X86_TZCNT, words[0], BUSTER_WF_IR_VAL_NONE), rty, 0u); break;
            case WF_BUILTIN_KMOVQ: *out = wf_b1_make_rval(words[0], rty, 0u); break;
            case WF_BUILTIN_KORTESTZDI:
            {
                const uint32_t both = wf_b1_emit_op2(fc, WF_IR_OP_OR, ty, words[0], words[1]);
                *out = wf_b1_make_cmp_i1(wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, both, wf_b1_emit_iconst(fc, ty, 0u)));
            }
            break;
            case WF_BUILTIN_PMOVMSKB128:
            case WF_BUILTIN_PMOVMSKB256: what = WF_B1_VB_MASK; break;
            case WF_BUILTIN_PTESTZ256: what = WF_B1_VB_NONE_SET; break;
            case WF_BUILTIN_PSHUFD: what = WF_B1_VB_SHUFFLE; break;
            case WF_BUILTIN_PALIGNR128: insn = WF_VEC_PALIGNR; break;
            case WF_BUILTIN_PSHUFB128: insn = WF_VEC_PSHUFB; break;
            case WF_BUILTIN_PMULUDQ128: insn = WF_VEC_PMULUDQ; break;
            case WF_BUILTIN_PSLLQI128:
            case WF_BUILTIN_PSRLQI128:
            {
                what = WF_B1_VB_SHIFT;
                insn = which == WF_BUILTIN_PSLLQI128 ? WF_VEC_PSLLQ : WF_VEC_PSRLQ;
            }
            break;
            case WF_BUILTIN_SHA1MSG1: insn = WF_VEC_SHA1MSG1; break;
            case WF_BUILTIN_SHA1MSG2: insn = WF_VEC_SHA1MSG2; break;
            case WF_BUILTIN_SHA1NEXTE: insn = WF_VEC_SHA1NEXTE; break;
            case WF_BUILTIN_SHA1RNDS4: insn = WF_VEC_SHA1RNDS4; break;
            case WF_BUILTIN_SHA256MSG1: insn = WF_VEC_SHA256MSG1; break;
            case WF_BUILTIN_SHA256MSG2: insn = WF_VEC_SHA256MSG2; break;
            case WF_BUILTIN_SHA256RNDS2: what = WF_B1_VB_ROUNDS; break;
            case WF_BUILTIN_INSERT128I256: what = WF_B1_VB_INSERT; break;
            case WF_BUILTIN_UCMPB512_MASK: what = WF_B1_VB_COMPARE; break;
            case WF_BUILTIN_VPERMI2VARQI512: what = WF_B1_VB_PERMUTE; break;
            case WF_BUILTIN_SELECTB_512: what = WF_B1_VB_BLEND; break;
            case WF_BUILTIN_LOADDQUQI512_MASK: what = WF_B1_VB_LOAD; break;
            case WF_BUILTIN_COUNT: break;
        }
    }
    if (vectors && wf_b1_ok(fc) && !eng->failed)
    {
        // A vector of other lanes is the same bytes, and the result has the type that the table says.
        *out = wf_b1_vec_builtin(fc, what, insn, args, (uint32_t)imm);
        out->wf_ty = wf_builtin_type_is_vector(row->sig.result) ? rty : out->wf_ty;
    }
}

static void wf_sink_freeze_all_live(WfB1SinkCtx* sink, WfOptSsaBuilder* ssa, uint32_t sb, uint32_t vsp);

// Parses and lowers a named GNU __atomic_* builtin call at *p_io ('(') in B1 (#5565).
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_named_atomic_cold(WfB1SinkCtx* sink, const WfAtomicBuiltin* ab, uint32_t* p_io, WfB1Val* out)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    const uint32_t lparen = *p_io;
    const uint32_t behind = wf_b1d_skip_balanced(kinds, lparen, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    const uint32_t rparen = behind > lparen ? behind - 1u : lparen;
    const WfAtomicBuiltinKind kind = (WfAtomicBuiltinKind)ab->kind;

    *out = wf_b1_make_imm_i(0, ab->ret == WF_AB_RET_VOID ? wf_ty_void() : wf_ty_bool());
    const bool failed_before = eng->failed;
    if (kind == WF_AB_ALWAYS_LOCK_FREE)
    {
        const uint32_t binds = eng->undo_count;
        const uint32_t tags = eng->tag_undo_count;
        const WfConst c = wf_eval_always_lock_free_const_cold(eng, lparen + 1u, rparen);
        wf_bind_pop_to(eng, binds);
        if (tags < eng->tag_undo_count)
        {
            wf_tag_pop_to(eng, tags);
        }
        wf_b1_error_holds(eng, failed_before);
        *out = eng->failed ? wf_b1_v_none() : wf_b1_make_imm_i(wf_const_is_integer(&c) && c.integer != 0 ? 1 : 0, wf_ty_bool());
    }
    else
    {
        uint32_t scan_s[2] = { 0u, 0u };
        uint32_t scan_e[2] = { 0u, 0u };
        uint32_t scan_n = 0u;
        bool scan_empty = false;
        wf_atomic_scan_args_cold(kinds, lparen + 1u, rparen, scan_s, scan_e, 2u, &scan_n, &scan_empty);
        bool folded_ilf = false;
        if (scan_empty)
        {
            wf_b1_error(eng, "expected an expression in atomic builtin argument list");
        }
        else if (kind == WF_AB_IS_LOCK_FREE && scan_n == 2u)
        {
            int64_t sz_val = 0;
            const bool sz_ok = wf_atomic_expr_assign_compat_cold(eng, scan_s[0], scan_e[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                                                 "incompatible argument type for atomic builtin");
            if (sz_ok && wf_named_atomic_const_int_cold(eng, scan_s[0], scan_e[0], &sz_val))
            {
                const uint32_t binds = eng->undo_count;
                const uint32_t tags = eng->tag_undo_count;
                folded_ilf = wf_atomic_always_lock_free_ptr_cold(eng, sz_val, scan_s[1], scan_e[1], true);
                wf_bind_pop_to(eng, binds);
                if (tags < eng->tag_undo_count)
                {
                    wf_tag_pop_to(eng, tags);
                }
            }
            wf_b1_error_holds(eng, failed_before);
        }
        if (eng->failed)
        {
            *out = wf_b1_v_none();
        }
        else if (folded_ilf)
        {
            *out = wf_b1_make_imm_i(1, wf_ty_bool());
        }
        else
        {
            WfB1Val args[8];
            uint32_t as[8] = { 0u };
            uint32_t ae[8] = { 0u };
            uint32_t n = 0u;
            uint32_t n_stored = 0u;
            uint32_t p = lparen;
            bool more = true;
            WfB1LiveFrame* const saved_head = sink->live_head;
            WfB1LiveFrame lf_args = { saved_head, args, &n_stored, 0u, NULL };
            sink->live_head = &lf_args;
            sink->live_depth += 1u;
            while (more && p + 1u < limit && (n != 0u || kinds[p + 1u] != WF_TOK_RPAREN) && wf_b1_ok(fc))
            {
                const uint32_t s = p + 1u;
                const WfB1Val v = wf_sink_eval_expr_val(sink, s, 0u, &p);
                if (n < 8u)
                {
                    as[n] = s;
                    ae[n] = p;
                    args[n] = v;
                    n_stored = n + 1u;
                }
                n += 1u;
                more = p < limit && kinds[p] == WF_TOK_COMMA;
            }
            sink->live_depth -= 1u;
            sink->live_head = saved_head;
            fc->unread = fc->unread || (n == 0u ? p + 2u : p + 1u) != behind;
            if (wf_b1_ok(fc) && !eng->failed)
            {
                if (n < ab->least || n > ab->most)
                {
                    wf_b1_error(eng, n < ab->least ? "too few arguments to function call" : "too many arguments to function call");
                }
                else if (kind == WF_AB_IS_LOCK_FREE)
                {
                    if (wf_atomic_expr_assign_compat_cold(eng, as[0], ae[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                                          "incompatible argument type for atomic builtin") &&
                        wf_atomic_is_lock_free_ptr_valid_cold(eng, as[1], ae[1]))
                    {
                        const uint32_t size_ty = wf_ty_scalar(3u, true);
                        const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
                        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_is_lock_free", WF_IR_TY_I8);
                        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_bool(), 0u);
                        const uint32_t sz_id = wf_b1_materialize_as(fc, args[0], size_ty);
                        const uint32_t p_id = wf_b1_materialize_as(fc, args[1], void_ptr_ty);
                        const WfB1Val cargs[2] = {
                            wf_b1_make_rval(sz_id, size_ty, 0u),
                            wf_b1_make_rval(p_id, void_ptr_ty, 0u),
                        };
                        *out = wf_b1_emit_call(fc, cal, cargs, 2u);
                    }
                    else
                    {
                        wf_b1_error_holds(eng, failed_before);
                        *out = wf_b1_v_none();
                    }
                }
                else
                {
                    if (kind == WF_AB_COMPARE_EXCHANGE || kind <= WF_AB_FETCH_NAND)
                    {
                        // Inline compare_exchange and under-aligned RMW retry loops split basic blocks.
                        const uint32_t level = sink->expr_depth;
                        wf_sink_freeze_all_live(sink, fc->ssa, level != 0u ? sink->vstk_sb[level - 1u] : 0u, level != 0u ? sink->vstk_vsp[level - 1u] : 0u);
                    }
                    *out = wf_b1_emit_named_atomic_cold(fc, ab, args, as, ae, n);
                }
            }
        }
    }
    *p_io = behind;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_sync_builtin_cold(WfB1SinkCtx* sink, const WfSyncBuiltin* sb, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    const uint32_t lparen = *p_io;
    const uint32_t behind = wf_b1d_skip_balanced(kinds, lparen, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    const uint32_t rparen = behind > lparen ? behind - 1u : lparen;
    const bool failed_before = eng->failed;
    uint32_t scan_n = 0u;
    bool scan_empty = false;
    wf_atomic_scan_args_cold(kinds, lparen + 1u, rparen, NULL, NULL, 0u, &scan_n, &scan_empty);
    WfB1Val out = wf_b1_v_none();
    if (scan_empty)
    {
        wf_b1_error(eng, "expected an expression in atomic builtin argument list");
        *p_io = behind;
    }
    else
    {
        WfB1Val args[3] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
        uint32_t as[3] = { 0u, 0u, 0u };
        uint32_t ae[3] = { 0u, 0u, 0u };
        uint32_t n = 0u;
        uint32_t n_stored = 0u;
        uint32_t p = lparen;
        bool more = true;
        WfB1LiveFrame* const saved_head = sink->live_head;
        WfB1LiveFrame lf_args = { saved_head, args, &n_stored, 0u, NULL };
        sink->live_head = &lf_args;
        sink->live_depth += 1u;
        while (more && p + 1u < limit && (n != 0u || kinds[p + 1u] != WF_TOK_RPAREN) && wf_b1_ok(fc))
        {
            const uint32_t s = p + 1u;
            if (n < (uint32_t)sb->least)
            {
                const WfB1Val v = wf_sink_eval_expr_val(sink, s, 0u, &p);
                if (n < 3u)
                {
                    args[n] = v;
                    as[n] = s;
                    ae[n] = p;
                    n_stored = n + 1u;
                }
            }
            else
            {
                const uint32_t end = wf_sink_arg_end(kinds, s, limit);
                (void)wf_sink_unevaluated_type(sink, s, end);
                fc->unread = true;
                p = end;
            }
            n += 1u;
            more = p < limit && kinds[p] == WF_TOK_COMMA;
        }
        sink->live_depth -= 1u;
        sink->live_head = saved_head;
        wf_b1_error_holds(eng, failed_before);
        fc->unread = fc->unread || (n == 0u ? p + 2u : p + 1u) != behind;
        *p_io = behind;
        if (n < (uint32_t)sb->least)
        {
            wf_b1_error(eng, "too few arguments to function call");
        }
        else if (wf_b1_ok(fc) && !eng->failed)
        {
            const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
            if (kind != WF_SYNC_BOOL_CAS && kind != WF_SYNC_VAL_CAS)
            {
                const uint32_t pty = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u
                                         ? wf_ty_decay_array(eng, args[0].wf_ty)
                                         : args[0].wf_ty;
                const uint32_t plain_p = wf_ty_unatomic(eng, pty);
                const uint32_t dty = ((plain_p & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u && !wf_ty_is_fn_type(plain_p))
                                         ? wf_ty_unatomic(eng, wf_ty_deref_ext(eng, plain_p))
                                         : 0u;
                if (wf_ty_is_i128(dty))
                {
                    // 16-byte __sync RMW / lock_test_and_set / lock_release splits blocks for a cmpxchg16b loop.
                    const uint32_t level = sink->expr_depth;
                    wf_sink_freeze_all_live(sink, fc->ssa, level != 0u ? sink->vstk_sb[level - 1u] : 0u, level != 0u ? sink->vstk_vsp[level - 1u] : 0u);
                }
            }
            out = wf_b1_emit_sync_builtin_cold(fc, sb, args, as, ae, n_stored);
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_c11_atomic_cold(WfB1SinkCtx* sink, const WfC11AtomicBuiltin* cb, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    const uint32_t lparen = *p_io;
    const uint32_t behind = wf_b1d_skip_balanced(kinds, lparen, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    const uint32_t rparen = behind > lparen ? behind - 1u : lparen;
    uint32_t scan_n = 0u;
    bool scan_empty = false;
    wf_atomic_scan_args_cold(kinds, lparen + 1u, rparen, NULL, NULL, 0u, &scan_n, &scan_empty);
    WfB1Val out = wf_b1_v_none();
    if (scan_empty)
    {
        wf_b1_error(eng, "expected an expression in atomic builtin argument list");
        *p_io = behind;
    }
    else
    {
        WfB1Val args[5] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
        uint32_t arg_s[5] = { 0u };
        uint32_t arg_e[5] = { 0u };
        uint32_t n = 0u;
        uint32_t n_stored = 0u;
        uint32_t p = lparen;
        bool more = true;
        WfB1LiveFrame* const saved_head = sink->live_head;
        WfB1LiveFrame lf_args = { saved_head, args, &n_stored, 0u, NULL };
        sink->live_head = &lf_args;
        sink->live_depth += 1u;
        while (more && p + 1u < limit && (n != 0u || kinds[p + 1u] != WF_TOK_RPAREN) && wf_b1_ok(fc))
        {
            const uint32_t as_i = p + 1u;
            const WfB1Val v = wf_sink_eval_expr_val(sink, as_i, 0u, &p);
            if (n < 5u)
            {
                args[n] = v;
                arg_s[n] = as_i;
                arg_e[n] = p;
                n_stored = n + 1u;
            }
            n += 1u;
            more = p < limit && kinds[p] == WF_TOK_COMMA;
        }
        sink->live_depth -= 1u;
        sink->live_head = saved_head;
        fc->unread = fc->unread || (n == 0u ? p + 2u : p + 1u) != behind;
        *p_io = behind;
        if (n != (uint32_t)cb->nargs)
        {
            wf_b1_error(eng, n < (uint32_t)cb->nargs ? "too few arguments to function call" : "too many arguments to function call");
        }
        else if (wf_b1_ok(fc) && !eng->failed)
        {
            const uint32_t level = sink->expr_depth;
            wf_sink_freeze_all_live(sink, fc->ssa, level != 0u ? sink->vstk_sb[level - 1u] : 0u, level != 0u ? sink->vstk_vsp[level - 1u] : 0u);
            out = wf_b1_emit_c11_atomic_cold(fc, cb, args, arg_s, arg_e, n_stored);
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_undeclared_ident_cold(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io, bool is_call_site)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    WfB1Val iv = wf_b1_v_none();
    const char* const nm = (const char*)wf_ident_ptr(eng, id);
    const uint32_t nl = (uint32_t)eng->ident_str_len[id];
    uint32_t p = p_io != NULL ? *p_io : 0u;

    if (eng->binds[id] == 0u && wf_library_builtin_bind_cold(eng, id) != 0u)
    {
        fc->mc->ident_fn_cache[id < fc->mc->ident_cap ? id : 0u] = 0u; // from when the name had no meaning
        iv = wf_b1d_eval_ident_fast(fc, id);
    }
    else if (is_call_site && p < limit && kinds[p] == WF_TOK_LPAREN && wf_atomic_builtin_find_cold(nm, nl) != NULL)
    {
        wf_sink_named_atomic_cold(sink, wf_atomic_builtin_find_cold(nm, nl), &p, &iv);
    }
    else if (is_call_site && p < limit && kinds[p] == WF_TOK_LPAREN && wf_sync_builtin_find_cold(nm, nl) != NULL)
    {
        iv = wf_sink_sync_builtin_cold(sink, wf_sync_builtin_find_cold(nm, nl), &p);
    }
    else if (is_call_site && p < limit && kinds[p] == WF_TOK_LPAREN && wf_c11_atomic_find_cold(nm, nl) != NULL)
    {
        iv = wf_sink_c11_atomic_cold(sink, wf_c11_atomic_find_cold(nm, nl), &p);
    }
    else if (nl >= 10u && memcmp(nm, "__builtin_", 10u) == 0)
    {
        const WfNamedBuiltinRow* const row = is_call_site && p < limit && kinds[p] == WF_TOK_LPAREN ? wf_named_builtin_find_cold(eng, id) : NULL;
        const bool left = row == &wf_named_builtins[WF_BUILTIN_TYPES_COMPATIBLE_P] || row == &wf_named_builtins[WF_BUILTIN_CHOOSE_EXPR];
        if (row != NULL && !left)
        {
            wf_sink_named_builtin(sink, row, &p, &iv);
        }
        else
        {
            wf_b1_refuse_named(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "a builtin B1 doesn't know,", id);
            eng->opt->b1_lacks = id;
        }
    }
    else if (wf_func_name_is_ident(eng, id))
    {
        const WfBind fb = wf_func_name_lookup_cold(eng, id);
        const uint32_t sym = wf_b1d_func_name_mod_sym(fc);
        if (fb != 0u && sym != BUSTER_WF_IR_SYM_NONE)
        {
            iv = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, wf_val_type(fb), 0u, 0u);
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "function name symbol import failed in B1");
        }
    }
    else if (is_call_site)
    {
        wf_fail_undeclared_cold(eng, id, "call of undeclared function");
        const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, id, true, WF_IR_TY_I32);
        iv = wf_b1_v_make_fn_sym(sym, id, wf_ty_scalar(2u, false), 0u);
    }
    else
    {
        wf_fail_undeclared_cold(eng, id, "use of undeclared identifier");
        const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, id, false, WF_IR_TY_PTR);
        iv = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, wf_ty_scalar(2u, false), 0u, 0u);
    }
    if (p_io != NULL)
    {
        *p_io = p;
    }
    return iv;
}

BUSTER_WF_OPT_B1_OS
static WfB1Val wf_sink_eval_ident(WfB1SinkCtx* sink, uint32_t id, uint32_t p)
{
    BUSTER_UNUSED(p);
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val out = wf_b1d_eval_ident_fast(fc, id);
    if (BUSTER_UNLIKELY(wf_b1_v_kind(out) == WF_B1_V_NONE))
    {
        out = wf_sink_eval_undeclared_ident_cold(sink, id, NULL, false);
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_call_args_and_emit(WfB1SinkCtx* sink, WfB1Val callee, uint32_t* p_io)
{
    callee = wf_b1_plain_pointer(wf_sink_fc(sink)->eng, callee);
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t* const datas = fc->eng->tok_data;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;
    WfB1Val args[BUSTER_WF_MAX_PARAMS];
    uint32_t nargs_mem = 0u;
    uint32_t n = 0u;
    if (BUSTER_LIKELY(p < limit && kinds[p] == WF_TOK_LPAREN))
    {
        p += 1u;
        if (p < limit && kinds[p] != WF_TOK_RPAREN)
        {
            const uint32_t icap = sink->ident_cap;
            const WfB1LocFast* const lfast = sink->loc_fast;
            WfB1LiveFrame* const saved_head = sink->live_head;
            WfB1LiveFrame lf_callee = { saved_head, &callee, NULL, 1u, NULL };
            WfB1LiveFrame lf_args = { wf_b1_v_kind(callee) != WF_B1_V_FN_SYM ? &lf_callee : saved_head, args, &nargs_mem, 0u, NULL };
            bool linked = false;
            while (p < limit && kinds[p] != WF_TOK_RPAREN && BUSTER_LIKELY(wf_b1_ok(fc)))
            {
                WfB1Val av;
                const uint8_t k0 = kinds[p];
                const uint8_t k1 = (p + 1u < limit) ? kinds[p + 1u] : WF_TOK_EOF;
                if (k0 == WF_TOK_IDENT && (k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN))
                {
                    const uint32_t id = datas[p];
                    const WfB1LocFast lf = id < icap ? lfast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
                    if (BUSTER_LIKELY(lf.meta_fast != 0u))
                    {
                        av = (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast };
                        p += 1u;
                    }
                    else
                    {
                        av = wf_b1d_eval_ident_fast(fc, id);
                        if (BUSTER_LIKELY(wf_b1_v_kind(av) != WF_B1_V_NONE))
                        {
                            p += 1u;
                        }
                        else
                        {
                            if (!linked)
                            {
                                sink->live_head = &lf_args;
                                sink->live_depth += 1u;
                                linked = true;
                            }
                            nargs_mem = n;
                            av = wf_sink_eval_expr_val(sink, p, 0u, &p);
                        }
                    }
                }
                else if (k0 == WF_TOK_INT && (k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN))
                {
                    av = wf_b1_make_imm_i((int64_t)(int32_t)datas[p], wf_ty_scalar(2u, false));
                    p += 1u;
                }
                else if (k0 == WF_TOK_IDENT && k1 == WF_TOK_ARROW && p + 3u < limit && kinds[p + 2u] == WF_TOK_IDENT &&
                         (kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
                {
                    const uint32_t id = datas[p];
                    const WfB1LocFast lf = id < icap ? lfast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
                    WfB1Val base;
                    if (BUSTER_LIKELY(lf.meta_fast != 0u))
                    {
                        base = (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast };
                    }
                    else
                    {
                        base = wf_b1d_eval_ident_fast(fc, id);
                    }
                    if (BUSTER_LIKELY(wf_b1_v_kind(base) != WF_B1_V_NONE))
                    {
                        av = wf_b1_emit_member(fc, base, true, datas[p + 2u]);
                        p += 3u;
                    }
                    else
                    {
                        if (!linked)
                        {
                            sink->live_head = &lf_args;
                            sink->live_depth += 1u;
                            linked = true;
                        }
                        nargs_mem = n;
                        av = wf_sink_eval_expr_val(sink, p, 0u, &p);
                    }
                }
                else
                {
                    if (!linked)
                    {
                        sink->live_head = &lf_args;
                        sink->live_depth += 1u;
                        linked = true;
                    }
                    nargs_mem = n;
                    av = wf_sink_eval_expr_val(sink, p, 0u, &p);
                }
                if (BUSTER_LIKELY(n < BUSTER_WF_MAX_PARAMS))
                {
                    args[n] = av;
                    n += 1u;
                }
                else
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "call argument count exceeds BUSTER_WF_MAX_PARAMS");
                    break;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                else
                {
                    break;
                }
            }
            if (linked)
            {
                sink->live_depth -= 1u;
                sink->live_head = saved_head;
            }
        }
        p = wf_sink_token(sink, p, WF_TOK_RPAREN);
        // wf_b1_emit_call counts the arguments of a function that has a name.
        if (wf_b1_v_kind(callee) != WF_B1_V_FN_SYM && (callee.wf_ty & BUSTER_WF_TY_PTR_MASK) == 0u && !wf_ty_is_fn_type(callee.wf_ty) &&
            wf_checks_on(fc->eng))
        {
            wf_fail_cold(fc->eng, "called object is not a function or function pointer");
        }
        else if (wf_b1_v_kind(callee) != WF_B1_V_FN_SYM && !wf_ty_is_fnptr(callee.wf_ty) && !wf_ty_is_fn_type(callee.wf_ty))
        {
            wf_b1_invalid(fc->eng, "called object is a pointer to something else than a function");
        }
    }
    *p_io = p;
    return wf_b1_ok(fc) ? wf_b1_emit_call(fc, callee, args, n) : wf_b1_v_none();
}

static bool wf_inl_may_take(WfB1ModuleCtx* mc, uint32_t id);

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_sink_populate_fn_cache_cold(WfB1FnCtx* fc, uint32_t id)
{
    uint32_t out_ci = UINT16_MAX;
    WfB1ModuleCtx* const mc = fc->mc;
    WfEngine* const eng = fc->eng;
    if (id != 0u && id < mc->ident_cap)
    {
        // Once the cache has an answer for ID, wf_b1d_eval_ident_fast doesn't do these two again.
        wf_b1_materialize_proto(eng, id);
        const bool is_function = id <= eng->ident_count && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC;
        if (is_function)
        {
            wf_b1_refer(mc, id);
            wf_check_half_float_fn(eng, id);
        }
        // An always_inline function may have to be expanded, which is asked at each call.
        // Overloaded and unavailable functions always go through wf_sink_eval_direct_call_slow_cold (#6927).
        if (is_function && mc->fn_cache_count < mc->fn_cache_cap &&
            !(eng->has_overloads && (wf_bind_fn_is_overload(eng->binds[id]) || wf_ov_is_unavailable_cold(eng, id))) &&
            (eng->binds[id] & (BUSTER_WF_FUNC_ALWAYS_INLINE_BIT | BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_EXTDEF_BIT)) != BUSTER_WF_FUNC_ALWAYS_INLINE_BIT)
        {
            const WfBind fb = eng->binds[id];
            const uint32_t sym = wf_b1_get_or_add_ident_sym(mc, id, true, WF_IR_TY_I32);
            if (sym != BUSTER_WF_IR_SYM_NONE)
            {
                uint32_t ret_wty = wf_val_type(fb);
                const WfFnSig* wf_sig = NULL;
                uint32_t plain = 0u; // as in wf_b1_emit_call
                const WfOptFnSig* opt_sig = NULL;
                uint32_t fixed_params = 0u;
                bool is_variadic = false;
                uint32_t ret_opt_ty = 0u;
                const uint32_t sidx = wf_bind_fn_sig(fb);
                if (sidx != 0u && sidx <= eng->fn_sig_count)
                {
                    wf_sig = &eng->fn_sigs[sidx];
                    fixed_params = wf_sig->nparams;
                    is_variadic = wf_fn_sig_is_variadic(wf_sig);
                }
                else if (wf_bind_fn_has_plain_sig(fb))
                {
                    plain = wf_bind_fn_plain_off(fb) + 1u;
                    fixed_params = wf_bind_fn_plain_nparams(fb);
                }
                if (fc->opt != NULL && id < fc->opt->ident_meta_cap)
                {
                    if (BUSTER_UNLIKELY(fc->opt->pending_decl_active != 0u))
                    {
                        wf_opt_materialize_ident_cold(eng, id);
                    }
                    const uint32_t f_oty = fc->opt->ident_meta[id].opt_ty;
                    if (f_oty != 0u && f_oty < fc->opt->type_count && fc->opt->types[f_oty].kind == WF_OPT_TY_FUNC)
                    {
                        const uint32_t osidx = fc->opt->types[f_oty].target;
                        if (osidx != 0u && osidx < fc->opt->fn_sig_count)
                        {
                            opt_sig = &fc->opt->fn_sigs[osidx];
                            ret_opt_ty = opt_sig->ret_ty;
                        }
                    }
                }
                if (fc->opt != NULL && (ret_wty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u &&
                    opt_sig != NULL && ret_opt_ty != 0u && ret_opt_ty < fc->opt->type_count &&
                    fc->opt->types[ret_opt_ty].kind == WF_OPT_TY_VOID)
                {
                    ret_wty = wf_ty_void();
                }
                const uint8_t ret_ir_ty = wf_b1_ir_ty_from_wfty(eng, ret_wty);
                const bool ret_ok = !wf_ty_is_float128(ret_wty) && !wf_ty_is_complex(eng, ret_wty) &&
                                    ret_ir_ty != WF_IR_TY_AGG && !wf_ir_type_is_vec(ret_ir_ty);
                const bool sig_ok = (wf_sig != NULL || plain != 0u) && !is_variadic && fixed_params <= 8u &&
                                    !(opt_sig != NULL && opt_sig->is_kr != 0u);
                if (ret_ok && sig_ok)
                {
                    const uint32_t idx = mc->fn_cache_count;
                    WfB1DirectFn* const df = &mc->fn_cache[idx];
                    bool params_ok = true;
                    uint32_t signed_args = 0u;
                    uint32_t narrow = 0u;
                    for (uint32_t i = 0u; i < fixed_params; i += 1u)
                    {
                        const uint32_t pty = wf_sig != NULL ? wf_fn_sig_param_type(eng, wf_sig, i)
                                                            : wf_param_word_type(eng, eng->fn_sig_ext_words[plain - 1u + i]);
                        const uint32_t pb = wf_ty_strip_bitfield(pty);
                        if ((pb & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT ||
                            (pb & BUSTER_WF_TY_ARRAY) != 0u || wf_ty_is_float128(pb) || wf_ty_is_complex(eng, pb) ||
                            wf_ir_type_is_vec(wf_b1_ir_ty_from_wfty(eng, pb)))
                        {
                            params_ok = false;
                            break;
                        }
                        df->ptys[i] = pty;
                        if (narrow < 6u && (((pb & ~UINT32_C(7)) == 0u && (pb & 3u) < 2u) || wf_ty_is_bool(pb)))
                        {
                            signed_args |= wf_b1_narrow_signed(fc, pty) ? (UINT32_C(1) << narrow) : 0u;
                            narrow += 1u;
                        }
                    }
                    if (params_ok)
                    {
                        df->callee_sym = sym;
                        df->ret_wty = ret_wty;
                        df->ret_opt_ty = ret_opt_ty;
                        df->call_meta_base = signed_args << BUSTER_WF_IR_CALL_SIGNED_SHIFT;
                        df->fixed_params = (uint16_t)fixed_params;
                        df->ret_ir_ty = ret_ir_ty;
                        df->fast_ok = 1u;
                        df->may_take = wf_inl_may_take(mc, id);
                        df->no_return = (fb & BUSTER_WF_FUNC_NORETURN_BIT) != 0u;
                        mc->fn_cache_count = idx + 1u;
                        out_ci = idx;
                    }
                }
            }
        }
        // What a block declares ends with it (C17 6.2.1p4).
        mc->ident_fn_cache[id] = wf_undo_of(eng, id) == UINT32_MAX ? (uint16_t)out_ci : 0u;
    }
    return out_ci;
}

BUSTER_WF_OPT_B1_HOT static WfB1Val wf_sink_eval_direct_call(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io);

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_direct_call_slow_cold(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    uint32_t p = *p_io + 1u; // points at '('
    WfB1Val res = wf_b1_v_none();
    const bool is_ov_call = BUSTER_UNLIKELY(eng->has_overloads && id <= eng->ident_count &&
                                            wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC &&
                                            (wf_bind_fn_is_overload(eng->binds[id]) || wf_ov_is_unavailable_cold(eng, id)));
    if (BUSTER_UNLIKELY(is_ov_call))
    {
        const uint32_t cand_id = wf_ov_resolve_direct_call_cold(eng, id, p, sink->body_limit);
        if (cand_id != 0u && !eng->failed)
        {
            res = wf_sink_eval_direct_call(sink, cand_id, p_io);
        }
        else
        {
            *p_io = p;
        }
    }
    else
    {
        WfB1Val callee = wf_b1d_eval_ident_fast(fc, id);
        if (BUSTER_LIKELY(wf_b1_v_kind(callee) != WF_B1_V_NONE))
        {
            res = wf_sink_eval_call_args_and_emit(sink, callee, &p);
        }
        else
        {
            const uint32_t p_before = p;
            callee = wf_sink_eval_undeclared_ident_cold(sink, id, &p, true);
            if (p != p_before || !wf_b1_ok(fc))
            {
                res = callee;
            }
            else
            {
                res = wf_sink_eval_call_args_and_emit(sink, callee, &p);
            }
        }
        const WfBind b = eng->binds[id];
        if (wf_bind_sym_kind(b) == WF_SYM_FUNC && (b & BUSTER_WF_FUNC_NORETURN_BIT) != 0u)
        {
            fc->no_return_at = fc->ssa->draft_count;
        }
        *p_io = p;
    }
    return res;
}

// The value of a call of the function that DF describes, with the COUNT arguments ARGS, which takes its body, function FI's rows.
BUSTER_WF_OPT_B1_WARM
static WfB1Val wf_sink_take_body(WfB1FnCtx* fc, const WfB1DirectFn* df, uint32_t fi, const uint32_t* args, uint32_t count)
{
    uint32_t mine[8]; // the body's own calls go where the arguments may be
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        mine[i] = args[i];
    }
    return wf_inl_take(fc, fi, mine, count, df->ret_wty, df->ret_opt_ty);
}

// Fused 1-cache-line direct call evaluator: avoids 2 KiB of WfB1Val args[], double binds/opt_sig chases, and vk dispatch!
BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_direct_call(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1ModuleCtx* const mc = wf_sink_mc(sink);
    const WfB1LocFast* const lfast = sink->loc_fast;
    uint32_t p = *p_io + 1u; // points at '('
    const uint32_t limit = sink->body_limit;
    const uint8_t* const kinds = fc->eng->tok_kind;
    WfB1Val res = wf_b1_v_none();

    uint32_t ci = UINT16_MAX;
    if (BUSTER_LIKELY((lfast[id].aux & BUSTER_WF_B1_LOC_ANY_MASK) == 0u && p < limit && kinds[p] == WF_TOK_LPAREN))
    {
        ci = mc->ident_fn_cache[id];
        if (BUSTER_UNLIKELY(ci == 0u))
        {
            ci = wf_sink_populate_fn_cache_cold(fc, id);
        }
    }
    if (BUSTER_LIKELY(ci < UINT16_MAX))
    {
        const WfB1DirectFn* const df = &mc->fn_cache[ci];
        const uint32_t fparams = df->fixed_params;
        const uint32_t* const datas = fc->eng->tok_data;
        WfOptSsaBuilder* const ssa = fc->ssa;
        const uint32_t fast_off = ssa->call_arg_count;
        const bool direct_args = (fast_off + fparams <= ssa->call_arg_cap);
        uint32_t arg_ids[8];
        uint32_t* cur_dst = direct_args ? (ssa->call_args + fast_off) : arg_ids;
        uint32_t nargs_mem = 0u;
        uint32_t n = 0u;
        bool linked = false;
        p += 1u; // past '('
        if (p < limit && kinds[p] != WF_TOK_RPAREN)
        {
            WfB1LiveFrame* const saved_head = sink->live_head;
            WfB1LiveFrame lf_args = { saved_head, NULL, &nargs_mem, 0u, arg_ids };
            while (p < limit && kinds[p] != WF_TOK_RPAREN && BUSTER_LIKELY(wf_b1_ok(fc)))
            {
                if (BUSTER_LIKELY(n < fparams))
                {
                    const uint32_t pty = df->ptys[n];
                    const uint8_t k0 = kinds[p];
                    const uint8_t k1 = kinds[p + 1u];
                    uint32_t aid = BUSTER_WF_IR_VAL_NONE;
                    WfB1Val av = wf_b1_v_none();
                    bool fast_done = false;
                    bool need_expr = false;
                    if (k0 == WF_TOK_IDENT)
                    {
                        if (k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN)
                        {
                            const uint32_t tid = datas[p];
                            const WfB1LocFast lf = lfast[tid];
                            if (BUSTER_LIKELY(lf.meta_fast != 0u && wf_b1_same_ir_wty(lf.wf_ty, pty)))
                            {
                                WfOptSsaVar* const sv = &ssa->vars[lf.var_id];
                                const uint32_t epoch = ssa->cur_bb_epoch;
                                const uint32_t ridx = sv->shared_ridx;
                                const bool same_bb = (sv->cur_bb_gen == epoch);
                                if (BUSTER_LIKELY(((uint32_t)same_bb | (uint32_t)(ridx != UINT32_MAX)) != 0u))
                                {
                                    uint32_t m = 0u - (uint32_t)same_bb;
                                    __asm__("" : "+r"(m));
                                    const uint32_t cur_v = sv->cur_bb_val;
                                    const uint32_t tag_v = BUSTER_WF_IR_SSA_READ_TAG | ridx;
                                    aid = (cur_v & m) | (tag_v & ~m);
                                    const intptr_t bb_idx = (intptr_t)(ridx & ~m) - (intptr_t)(m & 1u);
                                    ssa->ssa_read_bb[bb_idx] = ssa->cur_bb;
                                    sv->cur_bb_gen = epoch;
                                    sv->cur_bb_val = aid;
                                }
                                else
                                {
                                    aid = wf_b1_materialize_rval_var(
                                        fc, (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast });
                                }
                                fast_done = true;
                                p += 1u;
                            }
                            else if (lf.meta_fast != 0u)
                            {
                                av = (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast };
                                p += 1u;
                            }
                            else
                            {
                                av = wf_b1d_eval_ident_fast(fc, tid);
                                if (BUSTER_LIKELY(wf_b1_v_kind(av) != WF_B1_V_NONE))
                                {
                                    p += 1u;
                                }
                                else
                                {
                                    need_expr = true;
                                }
                            }
                        }
                        else if (k1 == WF_TOK_ARROW && p + 3u < limit && kinds[p + 2u] == WF_TOK_IDENT &&
                                 (kinds[p + 3u] == WF_TOK_COMMA || kinds[p + 3u] == WF_TOK_RPAREN))
                        {
                            const uint32_t tid = datas[p];
                            const WfB1LocFast lf = lfast[tid];
                            const WfB1Val base = lf.meta_fast != 0u
                                                     ? (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast }
                                                     : wf_b1d_eval_ident_fast(fc, tid);
                            if (BUSTER_LIKELY(wf_b1_v_kind(base) != WF_B1_V_NONE))
                            {
                                av = wf_b1_emit_member(fc, base, true, datas[p + 2u]);
                                p += 3u;
                            }
                            else
                            {
                                need_expr = true;
                            }
                        }
                        else
                        {
                            need_expr = true;
                        }
                    }
                    else if (k0 == WF_TOK_INT && (k1 == WF_TOK_COMMA || k1 == WF_TOK_RPAREN))
                    {
                        const int64_t imm = (int64_t)(int32_t)datas[p];
                        const uint32_t dc = ssa->draft_count;
                        if (BUSTER_LIKELY((pty & ~UINT32_C(7)) == 0u && ssa->cur_bb_contig && dc < ssa->draft_cap))
                        {
                            const uint32_t dbits = UINT32_C(8) << (pty & 3u);
                            const uint64_t dval = (pty & BUSTER_WF_TY_UNSIGNED) != 0u
                                                      ? _bzhi_u64((uint64_t)imm, dbits)
                                                      : (uint64_t)wf_b1_sext((uint64_t)imm, dbits);
                            ssa->draft_count = dc + 1u;
                            ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, (uint8_t)(WF_IR_TY_I8 + (pty & 3u)), 0u,
                                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                               BUSTER_WF_IR_VAL_NONE };
                            ssa->draft_aux[dc] = (WfOptInstAux){ dval, 0u, 0u };
                            aid = dc;
                            fast_done = true;
                            p += 1u;
                        }
                        else if ((pty & BUSTER_WF_TY_PTR_MASK) != 0u && ssa->cur_bb_contig && dc + 2u <= ssa->draft_cap)
                        {
                            ssa->draft_count = dc + 2u;
                            ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                            ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)imm, 0u, 0u };
                            ssa->draft_inst[dc + 1u] = (WfOptInst){ WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, dc,
                                                                    BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                            ssa->draft_aux[dc + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
                            aid = dc + 1u;
                            fast_done = true;
                            p += 1u;
                        }
                        else
                        {
                            av = wf_b1_make_imm_i(imm, wf_ty_scalar(2u, false));
                            p += 1u;
                        }
                    }
                    else
                    {
                        need_expr = true;
                    }
                    if (!fast_done)
                    {
                        if (need_expr)
                        {
                            if (!linked)
                            {
                                if (cur_dst != arg_ids)
                                {
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                                    for (uint32_t i = 0u; i < n; i += 1u)
                                    {
                                        arg_ids[i] = cur_dst[i];
                                    }
                                    cur_dst = arg_ids;
                                }
                                sink->live_head = &lf_args;
                                sink->live_depth += 1u;
                                linked = true;
                            }
                            nargs_mem = n;
                            av = wf_sink_eval_expr_val(sink, p, 0u, &p);
                        }
                        av = wf_b1_promote_field(fc, av);
                        if (BUSTER_UNLIKELY(wf_b1_v_kind(av) == WF_B1_V_FN_SYM))
                        {
                            av.wf_ty = wf_b1_fn_ptr_type(fc, av);
                        }
                        (void)wf_b1_refuse_type(fc, wf_ty_strip_bitfield(av.wf_ty));
                        aid = wf_b1_materialize_as(fc, av, pty);
                    }
                    cur_dst[n++] = aid;
                }
                else
                {
                    // Too many: they are read before that is said.
                    (void)wf_sink_eval_expr_val(sink, p, 0u, &p);
                    n += 1u;
                }
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    p += 1u;
                }
                else
                {
                    break;
                }
            }
            if (linked)
            {
                sink->live_depth -= 1u;
                sink->live_head = saved_head;
            }
        }
        p = wf_sink_token(sink, p, WF_TOK_RPAREN);
        if (BUSTER_UNLIKELY(n != fparams))
        {
            wf_call_count_check_cold(fc->eng, fc->eng->binds[id], n);
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a call with another number of arguments");
        }
        *p_io = p;
        const uint32_t body = BUSTER_UNLIKELY(df->may_take) && wf_b1_ok(fc) ? wf_inl_body(fc, id, cur_dst, NULL, n, df->ret_ir_ty) : UINT32_MAX;
        if (BUSTER_UNLIKELY(body != UINT32_MAX))
        {
            res = wf_sink_take_body(fc, df, body, cur_dst, n);
        }
        else if (BUSTER_LIKELY(wf_b1_ok(fc)))
        {
            uint32_t arg_off = fast_off;
            bool cap_ok = true;
            if (BUSTER_LIKELY(!linked && direct_args))
            {
                ssa->call_arg_count = fast_off + n;
            }
            else
            {
                arg_off = ssa->call_arg_count;
                if (BUSTER_UNLIKELY(arg_off + n > ssa->call_arg_cap))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA call_args capacity exceeded");
                    cap_ok = false;
                }
                else
                {
                    uint32_t* const dst_args = ssa->call_args + arg_off;
#if defined(__clang__)
#pragma clang loop vectorize(disable) unroll(disable)
#endif
                    for (uint32_t i = 0u; i < n; i += 1u)
                    {
                        dst_args[i] = arg_ids[i];
                    }
                    ssa->call_arg_count = arg_off + n;
                }
            }
            if (BUSTER_LIKELY(cap_ok))
            {
                fc->calls_self |= id == fc->fn_desc->name_id;
                ssa->call_site_count += 1u;
                const uint32_t dc = ssa->draft_count;
                uint32_t cid;
                if (BUSTER_LIKELY(ssa->cur_bb_contig && dc < ssa->draft_cap))
                {
                    cid = dc;
                    ssa->draft_count = dc + 1u;
                    ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_CALL, df->ret_ir_ty, 0u, BUSTER_WF_IR_VAL_NONE,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc] = (WfOptInstAux){ wf_ir_aux_pack(arg_off, n), df->callee_sym, df->call_meta_base };
                }
                else
                {
                    cid = wf_b1_emit_slow_cold(fc, WF_IR_OP_CALL, df->ret_ir_ty, 0u, BUSTER_WF_IR_VAL_NONE,
                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                               wf_ir_aux_pack(arg_off, n), df->callee_sym, df->call_meta_base);
                }
                if (BUSTER_LIKELY(cid != BUSTER_WF_IR_VAL_NONE))
                {
                    res = df->ret_ir_ty == WF_IR_TY_VOID ? wf_b1_make_imm_i(0, wf_ty_void())
                                                         : wf_b1_make_rval(cid, df->ret_wty, df->ret_opt_ty);
                }
            }
        }
        fc->no_return_at = BUSTER_UNLIKELY(df->no_return) ? ssa->draft_count : fc->no_return_at;
    }
    else
    {
        res = wf_sink_eval_direct_call_slow_cold(sink, id, p_io);
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_generic_cold(WfB1SinkCtx* sink, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    uint32_t sel_s = 0u;
    uint32_t sel_e = 0u;
    uint32_t end_p = *p_io + 1u;
    WfB1Val out = wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));

    fc->unread = true; // the other associations, and where the chosen one's expression ends
    wf_b1d_select_generic_branch_cold(fc, kinds, *p_io, sink->body_limit, &sel_s, &sel_e, &end_p);
    if (sel_s != 0u)
    {
        const uint32_t saved_lim = sink->body_limit;
        sink->body_limit = sel_e;
        uint32_t dummy_np = sel_s;
        sink->live_depth += 1u;
        out = wf_sink_eval_expr_val(sink, sel_s, 0u, &dummy_np);
        sink->live_depth -= 1u;
        sink->body_limit = saved_lim;
        wf_declare_operand(fc->eng, sel_e, end_p);
    }
    *p_io = end_p;
    return out;
}

// __builtin_offsetof, whose subscripts may vary (wf_lower_offsetof_cold).
BUSTER_WF_COLD
static WfB1Val wf_sink_offsetof_cold(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t limit)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOffsetofIndex indexes[BUSTER_WF_OFFSETOF_INDEXES];
    uint32_t count = 0u;
    const uint32_t size_ty = wf_ty_scalar(3u, true);
    const int64_t off = wf_b1d_eval_offsetof(
        fc, fc->eng->tok_kind, fc->eng->tok_data, p_io, limit, indexes, &count);
    WfB1Val result = wf_b1_make_imm_i(off, size_ty);
    const uint32_t body_limit = sink->body_limit;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        uint32_t next = indexes[i].s;
        sink->body_limit = indexes[i].e;
        const WfHiddenRows hidden = wf_hide_names(fc->eng, next);
        const WfB1Val index = wf_b1_emit_cast(fc, wf_sink_eval_expr_val(sink, indexes[i].s, 0u, &next), size_ty, 0u);
        wf_show_names(fc->eng, hidden);
        wf_expect(fc->eng, next == indexes[i].e, next);
        const WfB1Val scaled = wf_b1_emit_binop(fc, WF_TOK_STAR, index, wf_b1_make_imm_i((int64_t)indexes[i].size, size_ty));
        result = wf_b1_emit_binop(fc, WF_TOK_PLUS, scaled, result);
    }
    sink->body_limit = body_limit;
    return result;
}

// Forward declare the live-value freezer.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_rare_atom(WfB1SinkCtx* sink, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;
    const uint8_t k = kinds[p];
    WfB1Val out = wf_b1_v_none();

    if (k == WF_TOK_PP_NUMBER)
    {
        wf_fail_pp_number_cold(eng, datas[p++]);
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "invalid preprocessing number");
        out = wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));
    }
    else if (k == WF_TOK_CHAR)
    {
        out = wf_b1_make_imm_i((int64_t)(int32_t)datas[p++], wf_ty_scalar(2u, false));
    }
    else if (k == WF_TOK_INT64)
    {
        const uint32_t idx = datas[p++];
        const uint64_t val = idx < eng->i64_count ? eng->i64_pool[idx] : 0u;
        const uint32_t ity = idx < eng->i64_count ? eng->i64_type[idx] : wf_ty_scalar(3u, false);
        out = wf_b1_make_imm_i((int64_t)val, ity);
    }
    else if (k == WF_TOK_FLOAT)
    {
        const uint32_t idx = datas[p++];
        const uint8_t kind = idx < eng->f64_count ? eng->f64_kind[idx] : WF_FLOAT_LIT_DOUBLE;
        if (BUSTER_UNLIKELY(kind == WF_FLOAT_LIT_FLOAT128))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "binary128 literal refused in B1");
        }
        else if (kind == WF_FLOAT_LIT_LONG_DOUBLE)
        {
            out = wf_b1_make_imm_f80(idx, wf_ty_ldouble());
        }
        else if (kind == WF_FLOAT_LIT_FLOAT)
        {
            // The pool holds a float literal's own 32 bits.
            out = wf_b1_make_imm_f((uint64_t)(uint32_t)eng->f64_pool[idx], wf_ty_float(false));
        }
        else
        {
            uint64_t db = 0u;
            memcpy(&db, &eng->f64_pool[idx], 8u);
            out = wf_b1_make_imm_f(db, wf_ty_float(true));
        }
    }
    else if (k == WF_TOK_STR)
    {
        const uint32_t at = p;
        uint32_t slen = 0u;
        uint32_t width = 1u;
        const uint32_t sym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &p, limit, &slen, &width);
        // char16_t is unsigned short; wchar_t is int, and char32_t, which only U gives, unsigned.
        const uint32_t elem_wty = width == 4u ? wf_ty_scalar(2u, wf_str_adj_is_char32(eng, at, p))
                                              : wf_ty_scalar(width == 2u ? 1u : 0u, width == 2u);
        // Only the literal's address needs the number of its elements: `&"abc"` is a `char (*)[4]`.
        uint32_t before = at;
        while (before > 0u && kinds[before - 1u] == WF_TOK_LPAREN)
        {
            before -= 1u;
        }
        const bool address = before > 0u && kinds[before - 1u] == WF_TOK_AMP;
        const uint32_t str_wty = BUSTER_UNLIKELY(address) ? wf_make_array_type_cold(eng, elem_wty, slen / width, wf_walk_type()) : wf_ty_ptr(elem_wty, 0u) | BUSTER_WF_TY_ARRAY;
        out = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, str_wty, 0u, 0u);
    }
    else if (k == WF_TOK_KW_SIZEOF || k == WF_TOK_KW_ALIGNOF)
    {
        const bool is_al = (k == WF_TOK_KW_ALIGNOF);
        p += 1u;
        uint32_t sz = 0u;
        bool is_type = false;
        if (!is_al && p < limit && kinds[p] == WF_TOK_LPAREN && wf_b1d_is_type_start_tok(fc, kinds, datas, p + 1u, limit))
        {
            const WfNames names = wf_names_now(eng);
            uint32_t q = p + 1u;
            uint32_t tw = 0u;
            uint32_t to = 0u;
            is_type = wf_b1d_parse_type_name(fc, kinds, datas, &q, limit, &tw, &to, NULL) && q < limit &&
                      kinds[q] == WF_TOK_RPAREN && !(q + 1u < limit && kinds[q + 1u] == WF_TOK_LBRACE);
            if (!is_type)
            {
                wf_names_take_back(eng, names); // of a compound literal's type
            }
            wf_expect(eng, is_type || kinds[q] == WF_TOK_RPAREN, q);
            if (is_type)
            {
                sz = wf_type_byte_size(eng, tw);
                if (wf_ty_may_be_incomplete(tw, sz))
                {
                    sz = wf_sizeof_type_cold(eng, wf_type_make(tw, 0u), sz, false);
                }
                p = q + 1u;
            }
        }
        if (!is_type)
        {
            // The whole unary expression, `(a)[i]` as much as `(a)` (#5989). An object or a typedef may be aligned to more
            // than its type: _Alignof takes the engine's evaluator, with the locals bound.
            const uint32_t after = wf_unary_expr_end_cold(eng, p, limit);
            wf_b1d_check_nesting(fc, kinds, p, after);
            sz = wf_b1d_expr_type_sizeof(fc, kinds, datas, p, after, is_al);
            p = after;
        }
        out = wf_b1_make_imm_i((int64_t)sz, wf_ty_scalar(3u, true));
    }
    else if (k == WF_TOK_KW_GENERIC)
    {
        out = wf_sink_eval_generic_cold(sink, &p);
    }
    else if (k == WF_TOK_LAND)
    {
        p += 1u;
        if (kinds[p] != WF_TOK_IDENT)
        {
            wf_b1_error(eng, BUSTER_WF_NO_LABEL_NAME);
        }
        if (p < limit && kinds[p] == WF_TOK_IDENT)
        {
            const uint32_t lbb = wf_b1_get_label_bb(fc, datas[p++], true);
            const uint32_t ba = wf_b1_emit_imm(fc, WF_IR_OP_BLOCKADDR, WF_IR_TY_PTR, wf_ir_aux_pack(lbb, 0u));
            out = wf_b1_make_rval(ba, wf_ty_ptr(wf_ty_void(), 0u), 0u);
        }
    }
    else if (k == WF_TOK_KW_BUILTIN_OFFSETOF)
    {
        out = wf_sink_offsetof_cold(sink, &p, limit);
    }
    else if (k == WF_TOK_KW_BUILTIN_INFF || k == WF_TOK_KW_BUILTIN_INF || k == WF_TOK_KW_BUILTIN_NANF)
    {
        p += 1u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            fc->unread = fc->unread || kinds[p + 1u] != WF_TOK_RPAREN;
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        }
        if (k == WF_TOK_KW_BUILTIN_INF)
        {
            out = wf_b1_make_imm_f(UINT64_C(0x7FF0000000000000), wf_ty_float(true));
        }
        else if (k == WF_TOK_KW_BUILTIN_INFF)
        {
            out = wf_b1_make_imm_f(UINT64_C(0x7F800000), wf_ty_float(false));
        }
        else
        {
            out = wf_b1_make_imm_f(UINT64_C(0x7FC00000), wf_ty_float(false));
        }
    }
    else if (k == WF_TOK_KW_SYNC_SYNCHRONIZE)
    {
        p += 1u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            if (kinds[p + 1u] != WF_TOK_RPAREN)
            {
                const bool failed_before = eng->failed;
                wf_b1_error(eng, "too many arguments to function call");
                wf_b1_error_holds(eng, failed_before);
            }
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        }
        if (wf_b1_ok(fc) && !eng->failed)
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST),
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            out = wf_b1_make_imm_i(0, wf_ty_void());
        }
    }
    else if (k == WF_TOK_KW_BUILTIN_VA_ARG)
    {
        p += 1u;
        if (kinds[p] != WF_TOK_LPAREN)
        {
            wf_b1_error(eng, "a builtin without its arguments");
        }
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
            sink->live_depth += 1u;
            const WfB1Val apv = wf_sink_eval_expr_val(sink, p, 0u, &p);
            sink->live_depth -= 1u;
            wf_expect(eng, kinds[p] == WF_TOK_COMMA, p);
            if (p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            uint32_t vw = wf_ty_scalar(2u, false);
            uint32_t vo = 0u;
            const bool named = wf_b1d_parse_type_name(fc, kinds, datas, &p, limit, &vw, &vo, NULL);
            if (!named || p >= limit || kinds[p] != WF_TOK_RPAREN)
            {
                wf_b1_error(eng, BUSTER_WF_VA_ARG_TYPE_ERROR);
            }
            if (p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            const bool atomic = wf_ty_is_atomic(vw) || (fc->opt != NULL && vo != 0u && (fc->opt->types[vo].quals & BUSTER_WF_OPT_Q_ATOMIC) != 0u);
            if (BUSTER_UNLIKELY(wf_ty_is_fn_type(vw) || atomic))
            {
                wf_b1_error(eng, BUSTER_WF_VA_ARG_NO_VALUE);
            }
            wf_check_va_list_cold(eng, apv.wf_ty);
            wf_check_object_type(eng, vw, BUSTER_WF_INCOMPLETE_ARGUMENT);
            const uint32_t ap_ptr = wf_b1_materialize_rval(fc, apv);
            const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, vw);
            uint32_t sz = 0u;
            (void)wf_b1_refuse_type(fc, vw);
            const uint32_t cls = ir_ty == WF_IR_TY_AGG ? wf_b1_abi_class(fc, vw, WF_B1_ABI_UNNAMED, 0u, &sz) : 0u;
            const uint32_t va = wf_b1_emit_checked(fc, WF_IR_OP_VA_ARG, ir_ty, 0u, ap_ptr,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                   wf_ir_aux_pack(sz, 0u), 0u, cls << BUSTER_WF_IR_ABI_SHIFT);
            out = wf_b1_make_rval(va, vw, vo);
        }
    }
    else if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
    {
        p += 1u;
        if (kinds[p] != WF_TOK_LPAREN || kinds[p + 1u] == WF_TOK_RPAREN)
        {
            wf_b1_error(eng, "a builtin without its arguments");
        }
        WfB1Val args[8];
        uint32_t as[8] = { 0u };
        uint32_t ae[8] = { 0u };
        uint32_t nargs = 0u;
        uint32_t total_args = 0u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
            WfB1LiveFrame* const saved_head = sink->live_head;
            WfB1LiveFrame lf_bargs = { saved_head, args, &nargs, 0u, NULL };
            sink->live_head = &lf_bargs;
            sink->live_depth += 1u;
            bool trailing_comma = false;
            while (p < limit && kinds[p] != WF_TOK_RPAREN && wf_b1_ok(fc))
            {
                trailing_comma = false;
                const uint32_t s = p;
                const WfB1Val av = wf_sink_eval_expr_val(sink, s, 0u, &p);
                if (nargs < 8u)
                {
                    as[nargs] = s;
                    ae[nargs] = p;
                    args[nargs++] = av;
                }
                total_args += 1u;
                if (p < limit && kinds[p] == WF_TOK_COMMA)
                {
                    trailing_comma = true;
                    p += 1u;
                }
                else
                {
                    break;
                }
            }
            if (trailing_comma)
            {
                wf_b1_error(eng, "expected an expression in builtin argument list");
            }
            sink->live_depth -= 1u;
            sink->live_head = saved_head;
            p = wf_sink_token(sink, p, WF_TOK_RPAREN);
        }
        if (total_args != 0u)
        {
            wf_builtin_check_count_cold(eng, wf_keyword_builtin(k), total_args);
        }
        if (wf_b1_ok(fc) && !eng->failed)
        {
            if (k == WF_TOK_KW_BUILTIN_EXPECT)
            {
                // Both arguments are converted to long. The expected value is one like any other: a volatile object in it is read.
                const uint32_t long_ty = wf_ty_scalar(3u, false);
                out = args[0];
                if (wf_b1_v_kind(out) == WF_B1_V_SSA_I1)
                {
                    out.wf_ty = long_ty; // a comparison, which a branch tests without making a value of it
                }
                else
                {
                    out = wf_b1_make_rval(wf_b1_materialize_as(fc, out, long_ty), long_ty, 0u);
                }
                (void)wf_b1_materialize_as(fc, args[1], long_ty);
            }
            else if (k == WF_TOK_KW_BUILTIN_VA_START || k == WF_TOK_KW_BUILTIN_VA_END || k == WF_TOK_KW_BUILTIN_VA_COPY)
            {
                if (k == WF_TOK_KW_BUILTIN_VA_COPY && nargs < 2u)
                {
                    wf_b1_invalid(eng, "va_copy without its second argument");
                }
                // `va_start` names the last parameter behind it, which can have any type.
                const uint32_t lists = k == WF_TOK_KW_BUILTIN_VA_COPY ? 2u : 1u;
                for (uint32_t i = 0u; i < nargs && i < lists; i += 1u)
                {
                    wf_check_va_list_cold(eng, args[i].wf_ty);
                }
                const uint32_t a0 = nargs > 0u ? wf_b1_materialize_rval(fc, args[0]) : BUSTER_WF_IR_VAL_NONE;
                const uint32_t a1 = (k == WF_TOK_KW_BUILTIN_VA_COPY && nargs > 1u)
                                        ? wf_b1_materialize_rval(fc, args[1])
                                        : BUSTER_WF_IR_VAL_NONE;
                const uint8_t vop = k == WF_TOK_KW_BUILTIN_VA_START ? WF_IR_OP_VA_START
                                                                    : (k == WF_TOK_KW_BUILTIN_VA_END ? WF_IR_OP_VA_END : WF_IR_OP_VA_COPY);
                (void)wf_b1_emit_checked(fc, vop, WF_IR_TY_VOID, 0u, a0, a1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                out = wf_b1_make_imm_i(0, wf_ty_void());
            }
            else if (k == WF_TOK_KW_BUILTIN_BSWAP16 || k == WF_TOK_KW_BUILTIN_BSWAP32 || k == WF_TOK_KW_BUILTIN_BSWAP64)
            {
                out = nargs > 0u ? wf_b1_emit_bswap(fc, k, args[0]) : wf_b1_v_none();
            }
            else if (k == WF_TOK_KW_BUILTIN_CLZ || k == WF_TOK_KW_BUILTIN_CLZLL ||
                     k == WF_TOK_KW_BUILTIN_CTZ || k == WF_TOK_KW_BUILTIN_CTZLL)
            {
                out = nargs > 0u ? wf_b1_emit_bitscan(fc, k, args[0]) : wf_b1_v_none();
            }
            else if (k == WF_TOK_KW_BUILTIN_FLOOR || k == WF_TOK_KW_BUILTIN_CEIL)
            {
                const char* const fnm = k == WF_TOK_KW_BUILTIN_FLOOR ? "floor" : "ceil";
                const uint32_t sym = wf_b1_library_sym(fc->mc, fnm, WF_IR_TY_F64);
                const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_float(true), 0u);
                if (nargs != 1u)
                {
                    wf_b1_invalid(eng, "a rounding builtin with more than one argument");
                }
                const WfB1Val arg = wf_b1_make_rval(wf_b1_materialize_as(fc, args[0], wf_ty_float(true)), wf_ty_float(true), 0u);
                out = wf_b1_emit_call(fc, cal, &arg, 1u);
            }
            else if (k >= WF_TOK_KW_ATOMIC_LOAD_N && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
            {
                if (k == WF_TOK_KW_ATOMIC_CMPXCHG_N || (k >= WF_TOK_KW_ATOMIC_ADD_FETCH && k <= WF_TOK_KW_ATOMIC_FETCH_XOR))
                {
                    // Compare-exchange and under-aligned RMW retry loops split basic blocks.
                    const uint32_t level = sink->expr_depth;
                    wf_sink_freeze_all_live(sink, fc->ssa, level != 0u ? sink->vstk_sb[level - 1u] : 0u, level != 0u ? sink->vstk_vsp[level - 1u] : 0u);
                }
                out = wf_b1_emit_atomic_builtin(fc, k, args, as, ae, total_args);
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "unsupported builtin atom in B1 sink");
            }
        }
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported atom token in B1 sink");
    }

    *p_io = p;
    return out;
}

// Forward declare initializer list lowerer and vector initializer list lowerer.
static uint32_t wf_sink_lower_list(WfB1SinkCtx* sink, uint32_t ptr, uint32_t wty, uint32_t oty, uint32_t p, uint32_t limit);
static WfB1Val wf_sink_vector_list(WfB1SinkCtx* sink, uint32_t wty, uint16_t align, uint32_t* p_io, uint32_t limit);

// A value of the statement around token P that no constant expression has was folded. Notes where the statement ends: at the next `;` that isn't in braces of its own, but behind
// what has been read, since the step of a `for` stands in front of the loop's body, which is read first. The end that is noted already is good for a P in front of it, in as many
// braces or more, and for one in fewer the search goes on there: so a statement's tokens are looked at once, however many such values it has.
BUSTER_WF_COLD_END
static void wf_sink_no_constant_cold(WfB1SinkCtx* sink, uint32_t p)
{
    const WfTile* const tile = wf_sink_fc(sink)->eng->tile;
    const uint32_t from = p > sink->expr_next_p ? p : sink->expr_next_p;
    const uint8_t braces = tile->brace_depth[p];
    if (from > sink->no_constant_to || braces < sink->no_constant_braces)
    {
        const __m512i depth = _mm512_set1_epi8((char)braces);
        const uint32_t limit = sink->body_end; // not body_limit, which is an operand's end while that is read
        uint32_t at = from > sink->no_constant_to ? from : sink->no_constant_to;
        uint64_t ends = 0u;
        while (ends == 0u && at < limit)
        {
            const __mmask64 semis = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(tile->kind + at), _mm512_set1_epi8(WF_TOK_SEMI));
            ends = _mm512_mask_cmple_epu8_mask(semis, _mm512_loadu_si512(tile->brace_depth + at), depth);
            at += 64u;
            BUSTER_WF_OPT_METRIC_ADD(statement_looks, 1u);
        }
        const uint32_t end = ends != 0u ? at - 64u + (uint32_t)_tzcnt_u64(ends) : limit;
        sink->no_constant_to = end < limit ? end : limit;
        sink->no_constant_braces = braces;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_eval_lparen_type(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* d_osp_io, uint32_t* otop_io,
                                         uint32_t sb, WfB1Val* out_val)
{
    uint32_t lrc = 0u;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;

    if (p + 1u < limit && kinds[p + 1u] == WF_TOK_LBRACE)
    {
        // GNU statement expression `({ ... })`
        if (sink->stmt_depth >= 60u)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "statement expression nesting depth exceeded");
        }
        else
        {
            const uint32_t close_rb = wf_b1d_skip_balanced(kinds, p + 1u, limit, WF_TOK_LBRACE, WF_TOK_RBRACE);
            const uint32_t inner_end = close_rb > 0u ? close_rb - 1u : limit;
            const uint32_t saved_base = sink->stmt_ctrl_base;
            const uint32_t outer_csp = sink->ctrl_sp;
            const uint32_t saved_loc = fc->loc_undo_count;
            const uint32_t saved_bind = eng->undo_count;
            const uint32_t saved_tag = eng->tag_undo_count;
            sink->stmt_depth += 1u;
            if (outer_csp + 1u >= BUSTER_WF_MAX_CONTROL)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "statement expression ctrl stack cap");
            }
            else
            {
                eng->ctrl[outer_csp] = (WfCtrlFrame){ 0 };
                sink->stmt_ctrl_base = outer_csp + 1u;
                sink->ctrl_sp = outer_csp + 1u;
                const uint32_t cur_vsp = sink->expr_depth != 0u ? sink->vstk_vsp[sink->expr_depth - 1u] : 0u;
                wf_sink_freeze_all_live(sink, fc->ssa, sb, cur_vsp);
                const uint32_t saved_ld = sink->live_depth;
                sink->live_depth = sink->expr_depth;
                const uint32_t saved_ct = sink->cast_top;
                sink->cast_top = saved_ct + ((*d_osp_io >> 20) & 15u);
                const WfJumpExpr saved_jumps = eng->jumps.expr;
                eng->jumps.expr = (WfJumpExpr){ .end = inner_end };
                WfB1Val res = wf_b1_make_imm_i(0, wf_ty_void());
                const uint32_t blk_s = p + 2u;
                const uint8_t blk_bd = eng->tile->brace_depth[p + 1u];
                const uint8_t blk_pd = eng->tile->paren_depth[p + 1u];
                uint32_t last_semi = inner_end;
                const uint32_t last_s = wf_stmt_expr_last_stmt_cold(eng->tile, blk_s, inner_end, blk_bd, blk_pd, &last_semi);
                if (last_s < last_semi)
                {
                    if (last_s > blk_s)
                    {
                        wf_lower_function_body_fast(eng, eng->tile, blk_s, last_s);
                    }
                    if (wf_b1_ok(fc))
                    {
                        if (wf_stmt_kind_cold(eng, last_s, last_semi) == WF_STMT_EXPRESSION)
                        {
                            wf_b1_ensure_open_bb(fc);
                            uint32_t ep = last_s;
                            while (ep < last_semi && kinds[ep] == WF_TOK_KW_EXTENSION)
                            {
                                ep += 1u;
                            }
                            res = wf_sink_eval_expr_val(sink, ep, 0x40u, &ep);
                            if (wf_b1_v_kind(res) == WF_B1_V_IMM_I)
                            {
                                wf_sink_no_constant_cold(sink, inner_end + 1u);
                            }
                            wf_sink_end_no_return(sink);
                            (void)wf_sink_token(sink, ep, WF_TOK_SEMI);
                            for (uint32_t tp = last_semi + 1u; tp < inner_end; tp += 1u)
                            {
                                if (kinds[tp] == WF_TOK_PRAGMA_PACK)
                                {
                                    eng->pragma_pack = (uint8_t)(datas[tp] & 0xffu);
                                }
                            }
                        }
                        else
                        {
                            wf_lower_function_body_fast(eng, eng->tile, last_s, inner_end);
                        }
                    }
                }
                else if (inner_end > blk_s)
                {
                    wf_lower_function_body_fast(eng, eng->tile, blk_s, inner_end);
                }
                eng->jumps.expr = saved_jumps;
                sink->cast_top = saved_ct;
                sink->live_depth = saved_ld;
                *out_val = res;
            }
            wf_b1_loc_pop_to(fc, saved_loc);
            // Only the top binding can be finishing its initializer and setting DECLARED
            // again. No surviving skip link crosses it. An outer expression does the same
            // on its own return, so labels inside either can still skip the whole prefix.
            if (saved_loc != 0u)
            {
                fc->loc_undo[saved_loc - 1u].entered = 0u;
            }
            wf_bind_pop_to(eng, saved_bind);
            if (BUSTER_UNLIKELY(saved_tag < eng->tag_undo_count))
            {
                wf_tag_pop_to(eng, saved_tag);
            }
            sink->stmt_ctrl_base = saved_base;
            sink->ctrl_sp = outer_csp;
            sink->stmt_depth -= 1u;
            p = close_rb;
            if (p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            *p_io = p;
            lrc = 2u;
        }
    }
    else
    {
        uint32_t q = p + 1u;
        uint32_t tw = 0u;
        uint32_t to = 0u;
        WfTypeCode tc = 0u;
        if (wf_b1d_parse_type_name(fc, kinds, datas, &q, limit, &tw, &to, &tc) &&
            q < limit && kinds[q] == WF_TOK_RPAREN)
        {
            q += 1u;
            if (q < limit && kinds[q] == WF_TOK_LBRACE)
            {
                // C99 compound literal `(T){ ... }` -> stack-homed ALLOCA lvalue!
                if ((tw & BUSTER_WF_TY_ARRAY) != 0u && !wf_type_array_is_counted(eng, wf_type_make(tw, 0u)))
                {
                    const uint32_t ety = wf_ty_deref_ext(eng, tw);
                    const uint32_t cnt = wf_b1d_unsized_count(fc, kinds, ety, q, limit);
                    tw = wf_make_array_type_cold(eng, ety, cnt, wf_walk_type());
                }
                if (BUSTER_UNLIKELY(wf_ty_is_fn_type(tw)))
                {
                    wf_b1_error(eng, BUSTER_WF_FN_LITERAL);
                }
                wf_check_object_type(eng, tw, BUSTER_WF_INCOMPLETE_OBJECT);
                const uint32_t sz = wf_type_byte_size(eng, tw);
                const uint16_t al = (uint16_t)wf_b1_pow2_align(wf_type_alignment(eng, wf_type_make(tw, tc)));
                const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, tw);
                // A 16-byte vector literal is a value; wider ones live in a stack slot aligned to `al` (#6056).
                const bool vector = wf_ty_is_vector(eng, tw);
                const uint32_t vid = vector ? 0u : wf_opt_ssa_decl_local(fc->ssa, ir_ty, true, true, sz == 0u ? 1u : sz, al);
                if (vector)
                {
                    const uint32_t saved_ct = sink->cast_top;
                    sink->cast_top = saved_ct + ((*d_osp_io >> 20) & 15u);
                    *out_val = wf_sink_vector_list(sink, tw, al, &q, limit);
                    sink->cast_top = saved_ct;
                }
                else if (vid == UINT32_MAX)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "compound literal alloca cap");
                }
                else
                {
                    const uint32_t saved_ct = sink->cast_top;
                    sink->cast_top = saved_ct + ((*d_osp_io >> 20) & 15u);
                    const uint32_t aptr = wf_opt_ssa_var_addr(fc->ssa, vid);
                    sink->live_depth += 1u;
                    q = wf_sink_lower_list(sink, aptr, tw, to, q, limit);
                    sink->live_depth -= 1u;
                    sink->cast_top = saved_ct;
                    *out_val = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, tw, to, wf_b1_opt_mfl_fast(fc->opt, to));
                }
                *p_io = q;
                lrc = 2u;
            }
            else
            {
                // C cast `(T)expr`
                if (BUSTER_UNLIKELY((tw & BUSTER_WF_TY_ARRAY) != 0u || wf_ty_is_fn_type(tw)))
                {
                    wf_b1_error(eng, BUSTER_WF_CAST_NO_VALUE);
                }
                uint32_t d_osp = *d_osp_io;
                uint32_t otop = *otop_io;
                const uint32_t cslot = sink->cast_top + ((d_osp >> 20) & 15u);
                if (((d_osp >> 20) & 15u) >= 15u || cslot >= BUSTER_WF_SINK_MAX_CAST ||
                    (otop != 0u && (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "cast stack capacity exceeded");
                }
                else
                {
                    sink->cast_wty[cslot] = tw;
                    sink->cast_oty[cslot] = wf_b1_is_void(tw) ? q : to; // a cast to void needs no type, but the operand's first token
                    if (otop != 0u)
                    {
                        eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                        d_osp += 1u;
                    }
                    d_osp += 0x100000u;
                    *otop_io = (d_osp & 0xff000000u) | 0xe01feu;
                    *d_osp_io = d_osp;
                    *p_io = q;
                    lrc = 1u;
                }
            }
        }
    }
    return lrc;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_postfix_slow(WfB1SinkCtx* sink, WfB1Val base, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    uint32_t p = *p_io;
    const uint8_t pk = kinds[p];
    WfB1Val out = base;

    if (pk == WF_TOK_LBRACKET)
    {
        p += 1u;
        WfB1LiveFrame lf_base = { sink->live_head, &base, NULL, 1u, NULL };
        sink->live_head = &lf_base;
        sink->live_depth += 1u;
        const WfB1Val idx = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
        sink->live_depth -= 1u;
        sink->live_head = lf_base.prev;
        p = wf_sink_token(sink, p, WF_TOK_RBRACKET);
        out = wf_b1_emit_index(fc, base, idx);
    }
    else if (pk == WF_TOK_INC || pk == WF_TOK_DEC)
    {
        p += 1u;
        out = wf_b1_emit_incdec(fc, base, pk == WF_TOK_INC, true);
    }
    else if (pk == WF_TOK_LPAREN)
    {
        out = wf_sink_eval_call_args_and_emit(sink, base, &p);
    }
    else
    {
        p += 1u;
    }
    *p_io = p;
    return out;
}

// Reads the object at the place V if the expression [s, e), which names it and whose value nobody uses, has to. The operand of a cast to void
// has UINT32_MAX for its end. The place's own flags don't answer this: an assignment has the ones of what it wrote.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_discard_cold(WfB1SinkCtx* sink, WfB1Val v, uint32_t s, uint32_t e)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    if (wf_b1_ok(fc) && (v.wf_ty & BUSTER_WF_TY_ARRAY) == 0u && (e == UINT32_MAX || !wf_leaves_no_read(eng->tile, s, e)))
    {
        const uint32_t end = e == UINT32_MAX ? wf_cast_operand_end_cold(eng, s, sink->body_limit) : e;
        const uint32_t access = wf_discard_access_cold(eng, s, end);
        if (access != 0u)
        {
            v.meta |= (access & BUSTER_WF_DISCARD_VOLATILE) != 0u ? BUSTER_WF_IR_F_VOLATILE : 0u;
            (void)wf_b1_materialize_rval(fc, v);
        }
    }
}

// An edge whose target isn't known yet: the way out of the jump or branch in ROW, of a branch the one for true or false. 0 is none. Until
// the target is known, its place in the row has the next edge that goes to the same one. So lists need no storage, and no search.
static inline uint32_t wf_sink_edge(uint32_t row, bool when_true)
{
    return row == BUSTER_WF_IR_VAL_NONE ? 0u : row * 2u + (when_true ? 1u : 2u);
}

// Leads EDGE to TARGET, a block or the next edge of a list. Returns where it led before.
static inline __attribute__((always_inline)) uint32_t wf_sink_lead_inline(WfOptSsaBuilder* ssa, uint32_t edge, uint32_t target)
{
    const uint32_t row = (edge - 1u) >> 1;
    WfOptInst* const branch = &ssa->draft_inst[row];
    uint32_t before = 0u;
    if (BUSTER_UNLIKELY(branch->op == WF_IR_OP_BR))
    {
        before = wf_ir_aux_lo(ssa->draft_aux[row].imm_u64);
        ssa->draft_aux[row].imm_u64 = wf_ir_aux_pack(target, 0u);
    }
    else
    {
        uint32_t* const way = ((edge - 1u) & 1u) == 0u ? &branch->op1 : &branch->op2;
        before = *way;
        *way = target;
    }
    return before;
}

BUSTER_WF_OPT_SSA_COLD_OZ
static uint32_t wf_sink_lead(WfOptSsaBuilder* ssa, uint32_t edge, uint32_t target)
{
    return wf_sink_lead_inline(ssa, edge, target);
}

// Gives all edges of the list EDGE their target, before B1 builds the CFG.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_target(WfOptSsaBuilder* ssa, uint32_t edge, uint32_t target)
{
    while (edge != 0u)
    {
        edge = wf_sink_lead_inline(ssa, edge, target);
    }
}

// A block that a join left behind, or else a new one.
static inline uint32_t wf_sink_new_block(WfOptSsaBuilder* ssa)
{
    uint32_t bb = BUSTER_WF_IR_BB_NONE;
    if (BUSTER_UNLIKELY(ssa->spare_bb_cnt != 0u))
    {
        ssa->spare_bb_cnt -= 1u;
        bb = ssa->spare_bbs[ssa->spare_bb_cnt];
    }
    else
    {
        bb = wf_opt_ssa_new_block(ssa);
    }
    return bb;
}

// The list FIRST with the edges of MORE behind its own.
BUSTER_WF_OPT_SSA_COLD_OZ
static uint32_t wf_sink_append(WfOptSsaBuilder* ssa, uint32_t first, uint32_t more)
{
    uint32_t edge = more != 0u ? first : 0u;
    while (edge != 0u)
    {
        const uint32_t next = wf_sink_lead(ssa, edge, more);
        if (next != 0u)
        {
            (void)wf_sink_lead(ssa, edge, next);
        }
        edge = next;
    }
    return first != 0u ? first : more;
}

// The join whose value V is, or NULL.
BUSTER_WF_OPT_SSA_COLD_OZ
static WfB1SinkJoin* wf_sink_join_of(WfB1SinkCtx* sink, WfB1Val v)
{
    const uint8_t kind = wf_b1_v_kind(v);
    WfB1SinkJoin* join = NULL;
    const uint32_t count = sink->join_next < BUSTER_WF_SINK_JOINS ? sink->join_next : BUSTER_WF_SINK_JOINS;
    for (uint32_t i = 0u; i < count && (kind == WF_B1_V_SSA || kind == WF_B1_V_SSA_I1); i += 1u)
    {
        join = sink->joins[i].seen == wf_b1_v_id(v) ? &sink->joins[i] : join;
    }
    return join;
}

// Whether V is the value of the newest join, with nothing behind it in its block. One with open edges in its high half (wf_sink_edges) is a
// condition already.
static inline __attribute__((always_inline)) bool wf_sink_is_join(const WfB1SinkCtx* sink, WfB1Val v)
{
    const uint8_t kind = wf_b1_v_kind(v);
    return BUSTER_UNLIKELY(v.u == sink->join_seen) && sink->join_seen + 1u == sink->ssa->draft_count &&
           (kind == WF_B1_V_SSA || kind == WF_B1_V_SSA_I1);
}

// The value V of a side of a join, which is the row ID there, for a reader that only branches on it: a constant 0 or 1, the bit itself if
// ID is that bit as a number, or ID.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_side(const WfB1FnCtx* fc, WfB1Val v, uint32_t id)
{
    uint64_t holds = 0u;
    return wf_b1_const_int(fc->ssa, id, &holds) ? wf_b1_make_imm_i(holds != 0u ? 1 : 0, wf_ty_scalar(2u, false))
           : wf_b1_v_kind(v) == WF_B1_V_SSA_I1  ? wf_b1_make_cmp_i1(wf_b1_v_id(v))
                                                : wf_b1_make_rval(id, v.wf_ty, 0u);
}

// Where the next join goes. It is known once wf_sink_note names its phi, which was just made in the current block.
static inline WfB1SinkJoin* wf_sink_next_join(WfB1SinkCtx* sink)
{
    WfB1SinkJoin* const join = &sink->joins[sink->join_next % BUSTER_WF_SINK_JOINS];
    join->seen = UINT32_MAX;
    return join;
}

static inline void wf_sink_note(WfB1SinkCtx* sink, WfB1SinkJoin* join, uint32_t phi)
{
    join->seen = phi;
    join->phi = phi;
    join->flip = false;
    join->bb = sink->ssa->cur_bb;
    sink->join_next += 1u;
    sink->join_seen = phi;
}

// Whether block BB is only a constant and a jump, or was only that and END is where its jump was.
BUSTER_WF_OPT_SSA_COLD_OZ
static bool wf_sink_only_constant(const WfOptSsaBuilder* ssa, uint32_t bb, uint32_t end)
{
    const uint32_t head = ssa->bb_head[bb];
    return ssa->bb_write_head[bb] == UINT32_MAX && (end == head || (end == head + 1u && ssa->draft_inst[head].op == WF_IR_OP_ICONST));
}

// Remembers the join PHI of the `?:` E, whose second arm has the value RIGHT and ends in block FROM with the jump ROW. MADE says that the row
// before that was only made for the join, and CONVERTED that the first arm's value got its type in a block of its own, behind the second arm.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_note_ternary(WfB1SinkCtx* sink, const WfB1SinkScEntry* e, uint32_t phi, uint32_t from, uint32_t row, WfB1Val right,
                                 bool made, bool converted)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfOptSsaBuilder* const ssa = fc->ssa;
    const bool elvis = e->is_gnu_elvis != 0u;
    const uint32_t left_row = ssa->bb_tail[e->true_exit_bb];
    WfB1SinkJoin* const join = wf_sink_next_join(sink);
    join->from = from;
    join->end = row - (made ? 1u : 0u);
    join->right_row = row;
    join->left_row = left_row;
    join->left_arm = 0u;
    join->right_arm = 0u;
    join->blocks = converted ? 2u : 1u;
    join->left = e->true_val;
    join->right = right;
    // Without a middle, a value that isn't zero is what leads there.
    join->edge_count = elvis ? 1u : 0u;
    join->edges[0] = wf_sink_edge(left_row, true);
    join->truth = true;
    const bool left_known = !elvis && wf_b1_v_kind(join->left) == WF_B1_V_IMM_I;
    const bool right_known = wf_b1_v_kind(right) == WF_B1_V_IMM_I;
    if (e->cond_row != UINT32_MAX && ssa->draft_inst[e->cond_row].op == WF_IR_OP_COND_BR)
    {
        const bool left_only = left_known && ssa->draft_inst[e->cond_row].op1 == e->true_exit_bb && wf_sink_only_constant(ssa, e->true_exit_bb, left_row);
        const bool right_only = right_known && ssa->draft_inst[e->cond_row].op2 == from && wf_sink_only_constant(ssa, from, row);
        join->left_arm = left_only ? wf_sink_edge(e->cond_row, true) : 0u;
        join->right_arm = right_only ? wf_sink_edge(e->cond_row, false) : 0u;
    }
    const bool ends = left_row != UINT32_MAX && ssa->draft_inst[left_row].op == (elvis ? WF_IR_OP_COND_BR : WF_IR_OP_BR);
    const bool same = left_known && right_known && wf_b1_v_imm(join->left) == wf_b1_v_imm(right);
    if (wf_b1_ok(fc) && ends && !same && (!converted || left_known))
    {
        wf_sink_note(sink, join, phi);
    }
}

// Whether the jump ROW, before which V is known, can branch on it instead. For a join both of its sides have to. A join belongs to one jump,
// so the walk sees each at most once.
BUSTER_WF_OPT_SSA_COLD_OZ
static bool wf_sink_can_close(WfB1SinkCtx* sink, WfB1Val v, uint32_t row)
{
    const WfOptSsaBuilder* const ssa = wf_sink_fc(sink)->ssa;
    WfB1SinkSide sides[BUSTER_WF_SINK_JOINS + 1u];
    uint32_t side_count = 1u;
    uint32_t join_count = 0u;
    bool ok = true;
    sides[0] = (WfB1SinkSide){ .v = v, .row = row };
    while (ok && side_count != 0u)
    {
        side_count -= 1u;
        const WfB1SinkSide side = sides[side_count];
        const uint8_t kind = wf_b1_v_kind(side.v);
        const WfB1SinkJoin* const join = wf_sink_join_of(sink, side.v);
        ok = kind == WF_B1_V_IMM_I || kind == WF_B1_V_SSA_I1;
        if (!ok && join != NULL && join_count < BUSTER_WF_SINK_JOINS)
        {
            const uint8_t ty = ssa->draft_inst[join->phi].ty;
            ok = ssa->bb_tail[join->bb] == side.row && ssa->bb_head[join->bb] == join->phi && ssa->bb_write_head[join->bb] == UINT32_MAX &&
                 (wf_ir_type_is_int(ty) || ty == WF_IR_TY_PTR) && ty != WF_IR_TY_I128 && ssa->all_bb_contig;
            for (uint32_t i = join->phi + 1u; i < side.row && ok; i += 1u)
            {
                // Only what makes a number or the opposite of it, not what stores it.
                const uint8_t op = ssa->draft_inst[i].op;
                ok = op == WF_IR_OP_ICONST || op == WF_IR_OP_ZEXT || op == WF_IR_OP_ICMP || op == WF_IR_OP_XOR;
            }
            join_count += 1u;
            sides[side_count] = (WfB1SinkSide){ .v = join->right, .row = join->right_row };
            sides[side_count + 1u] = (WfB1SinkSide){ .v = join->left, .row = join->left_row };
            side_count += join->edge_count == 0u ? 2u : 1u;
        }
    }
    return ok;
}

// Nothing leads to the block that ends in ROW any more.
static inline void wf_sink_kill(WfOptSsaBuilder* ssa, uint32_t row)
{
    ssa->draft_inst[row] = (WfOptInst){ WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
    ssa->draft_aux[row] = (WfOptInstAux){ 0u, 0u, 0u };
}

// Adds EDGE to the open ones of WAYS that mean TRUTH.
static inline void wf_sink_open(WfOptSsaBuilder* ssa, uint32_t ways[2], uint32_t edge, bool truth)
{
    (void)wf_sink_lead(ssa, edge, ways[truth]);
    ways[truth] = edge;
}

// Opens the edges that are the first side of JOIN, if they are. FLIP says that its reader wants the opposite.
static inline void wf_sink_open_first(WfOptSsaBuilder* ssa, const WfB1SinkJoin* join, bool flip, uint32_t ways[2])
{
    for (uint32_t i = 0u; i < join->edge_count; i += 1u)
    {
        wf_sink_open(ssa, ways, join->edges[i], join->truth != flip);
    }
}

// Makes the jump of SIDE a branch on its value, which wf_sink_can_close allowed, and opens its edges. If the value is a join, both of its
// sides follow, the first one first. Each join is taken back once, so the sides that wait are at most one more than there are joins.
BUSTER_WF_OPT_SSA_COLD_OZ
static void wf_sink_close(WfB1SinkCtx* sink, WfB1SinkSide first, uint32_t ways[2])
{
    WfOptSsaBuilder* const ssa = wf_sink_fc(sink)->ssa;
    WfB1SinkSide sides[BUSTER_WF_SINK_JOINS + 1u];
    uint32_t side_count = 1u;
    sides[0] = first;
    while (side_count != 0u)
    {
        side_count -= 1u;
        const WfB1SinkSide side = sides[side_count];
        WfB1SinkJoin* const found = wf_sink_join_of(sink, side.v);
        if (wf_b1_v_kind(side.v) == WF_B1_V_IMM_I)
        {
            wf_sink_open(ssa, ways, side.arm != 0u ? side.arm : wf_sink_edge(side.row, true), (wf_b1_v_imm(side.v) != 0) != side.flip);
            if (side.arm != 0u)
            {
                wf_sink_kill(ssa, side.row);
            }
        }
        else if (found != NULL && wf_sink_can_close(sink, wf_b1_make_rval(wf_b1_v_id(side.v), side.v.wf_ty, 0u), side.row))
        {
            const WfB1SinkJoin join = *found;
            const bool flip = side.flip != join.flip;
            found->seen = UINT32_MAX;
            // Its phi has no ways in any more.
            ssa->draft_inst[join.phi] = (WfOptInst){ WF_IR_OP_ICONST, ssa->draft_inst[join.phi].ty, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
            ssa->total_direct_phis -= 1u;
            ssa->bb_direct_phi_cnt[join.bb] = 0u;
            wf_sink_kill(ssa, side.row);
            if (join.blocks == 2u)
            {
                wf_sink_kill(ssa, join.phi - 1u);
            }
            wf_sink_open_first(ssa, &join, flip, ways);
            sides[side_count] = (WfB1SinkSide){ .v = join.right, .row = join.right_row, .arm = join.right_arm, .flip = flip };
            sides[side_count + 1u] = (WfB1SinkSide){ .v = join.left, .row = join.left_row, .arm = join.left_arm, .flip = flip };
            side_count += join.edge_count == 0u ? 2u : 1u;
        }
        else
        {
            ssa->draft_inst[side.row] = (WfOptInst){ WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, wf_b1_v_id(side.v), 0u, 0u };
            ssa->draft_aux[side.row] = (WfOptInstAux){ 0u, 0u, 0u };
            wf_sink_open(ssa, ways, wf_sink_edge(side.row, true), !side.flip);
            wf_sink_open(ssa, ways, wf_sink_edge(side.row, false), side.flip);
        }
    }
}

// Whether B1 value V has a known truth value *HOLDS without emitting new IR rows (#6454).
BUSTER_WF_OPT_SSA_COLD_OZ
static bool wf_b1_val_known_truth(const WfB1FnCtx* fc, WfB1Val v, bool* holds)
{
    bool known = false;
    const uint8_t vk = wf_b1_v_kind(v);
    if (vk == WF_B1_V_IMM_I)
    {
        *holds = wf_b1_v_imm(v) != 0;
        known = true;
    }
    else if (vk == WF_B1_V_IMM_F || vk == WF_B1_V_IMM_F80)
    {
        known = wf_b1_fp_imm_truth(fc, v, holds);
    }
    else if (vk == WF_B1_V_SSA || vk == WF_B1_V_SSA_I1)
    {
        const uint32_t id = wf_b1_v_id(v);
        uint64_t u0 = 0u;
        uint64_t u1 = 0u;
        WfReal rv;
        WfRealFormat fmt = WF_REAL_F64;
        if (wf_b1_const_int(fc->ssa, id, &u0))
        {
            *holds = u0 != 0u;
            known = true;
        }
        else if (wf_b1_const_ptr(fc->ssa, id, &u0))
        {
            *holds = u0 != 0u;
            known = true;
        }
        else if (wf_b1_const_i128_pair(fc->ssa, id, &u0, &u1))
        {
            *holds = (u0 | u1) != 0u;
            known = true;
        }
        else if (wf_b1_const_fp(fc->ssa, id, &rv, &fmt))
        {
            const bool fenv = (fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) != 0u;
            const bool snan = fenv && wf_real_compare(fmt, rv, rv) == WF_REAL_UNORDERED && wf_b1_fp_is_snan(fmt, rv);
            if (!snan)
            {
                const WfReal zero = { 0 };
                *holds = wf_real_compare(fmt, rv, zero) != WF_REAL_EQUAL;
                known = true;
            }
        }
    }
    return known;
}

// Branches on V, the value of the current block, and opens the edges in WAYS. For a join that was just made it takes the join back: each side
// branches where it is, so no number is made and tested, and no way seems to lead from one side's value to what only the other allows.
BUSTER_WF_OPT_SSA_COLD_OZ
static void wf_sink_decide(WfB1SinkCtx* sink, WfB1Val v, uint32_t ways[2])
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    bool flip = false;
    bool more = wf_b1_ok(fc) && !fc->cur_terminated;
    while (more)
    {
        WfB1SinkJoin* const found = wf_sink_join_of(sink, v);
        const WfB1SinkJoin join = found != NULL ? *found : (WfB1SinkJoin){ 0 };
        const bool open = found != NULL && join.bb == ssa->cur_bb && join.seen + 1u == ssa->draft_count && wf_opt_ssa_can_go_back(ssa, join.from, join.blocks);
        const bool left = open && (join.edge_count != 0u || wf_sink_can_close(sink, join.left, join.left_row));
        bool rhs_holds = false;
        const bool known = open && wf_b1_val_known_truth(fc, join.right, &rhs_holds);
        more = left || known;
        if (more)
        {
            flip = flip != join.flip;
            if (left)
            {
                wf_sink_open_first(ssa, &join, flip, ways);
                if (join.edge_count == 0u)
                {
                    wf_sink_close(sink, (WfB1SinkSide){ .v = join.left, .row = join.left_row, .arm = join.left_arm, .flip = flip }, ways);
                }
            }
            // The way to a second side that is only a constant leads on from the condition: its block has no rows any more, not even that of `(int)1`.
            const uint32_t end = known && join.right_arm != 0u ? ssa->bb_head[join.from] : join.end;
            wf_opt_ssa_go_back(ssa, join.from, end, join.blocks);
            sink->join_seen = UINT32_MAX;
            for (uint32_t i = 0u; i < BUSTER_WF_SINK_JOINS && i < sink->join_next; i += 1u)
            {
                sink->joins[i].seen = sink->joins[i].seen >= end ? UINT32_MAX : sink->joins[i].seen;
            }
            v = join.right;
            if (known)
            {
                const uint32_t edge = join.right_arm != 0u ? join.right_arm : wf_sink_edge(wf_b1_emit_br_id(fc, 0u), true);
                wf_sink_open(ssa, ways, edge, rhs_holds != flip);
                fc->cur_terminated = true;
                more = false;
            }
            if (!left)
            {
                // The first side's value is tested in the join's block, to which only that side leads now.
                const uint32_t spare = ssa->spare_bb_cnt;
                ssa->spare_bb_cnt -= spare != 0u && ssa->spare_bbs[spare - 1u] == join.bb ? 1u : 0u;
                ssa->block_count += ssa->block_count == join.bb ? 1u : 0u;
                wf_opt_ssa_set_block(ssa, join.bb);
                fc->cur_terminated = false;
                v = join.left;
            }
            if (known && join.right_arm != 0u && ssa->spare_bb_cnt < sizeof(ssa->spare_bbs) / sizeof(ssa->spare_bbs[0]))
            {
                // Nothing leads to the second side any more, and it is empty.
                ssa->spare_bbs[ssa->spare_bb_cnt] = join.from;
                ssa->spare_bb_cnt += 1u;
            }
        }
    }
    if (wf_b1_ok(fc) && !fc->cur_terminated)
    {
        const uint32_t c_i1 = wf_b1_to_cond_i1(fc, v);
        const WfB1Known known = wf_b1_known_cond(fc, c_i1);
        if (known != WF_B1_UNKNOWN)
        {
            const uint32_t row = wf_b1_emit_br_id(fc, 0u);
            if (row != BUSTER_WF_IR_VAL_NONE)
            {
                wf_sink_open(ssa, ways, wf_sink_edge(row, true), (known == WF_B1_ALWAYS) != flip);
            }
        }
        else
        {
            const uint32_t row = wf_b1_emit_cond_br_id(fc, c_i1, 0u, 0u);
            if (row != BUSTER_WF_IR_VAL_NONE)
            {
                wf_sink_open(ssa, ways, wf_sink_edge(row, true), !flip);
                wf_sink_open(ssa, ways, wf_sink_edge(row, false), flip);
            }
        }
    }
}

static inline uint32_t wf_sink_edges(WfB1Val cv)
{
    return wf_b1_v_kind(cv) == WF_B1_V_SSA_I1 ? (uint32_t)(cv.u >> 32) : 0u;
}

// The condition CV as a bit, or none if it's decided, by wf_sink_sc_reduce or here because it's a join. Its open edges are in the sink's
// WAYS then, for wf_sink_take_ways_cold.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_test_bit(WfB1SinkCtx* sink, WfB1Val cv)
{
    uint32_t bit = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_UNLIKELY(wf_sink_is_join(sink, cv)))
    {
        wf_sink_decide(sink, cv, sink->ways);
    }
    else if (BUSTER_LIKELY((sink->ways[0] | sink->ways[1]) == 0u))
    {
        bit = wf_b1_to_cond_i1(wf_sink_fc(sink), cv);
    }
    return bit;
}

// Leads the open edges of a decided condition to BODY if it holds and else to END. Without END_KNOWN it returns those instead.
BUSTER_WF_OPT_SSA_COLD_OZ
static uint32_t wf_sink_take_ways_cold(WfB1SinkCtx* sink, uint32_t body, uint32_t end, bool end_known)
{
    const uint32_t others = sink->ways[0];
    wf_sink_target(sink->ssa, sink->ways[1], body);
    wf_sink_target(sink->ssa, end_known ? others : 0u, end);
    sink->ways[0] = 0u;
    sink->ways[1] = 0u;
    return others;
}

// The opposite of V, the value of the newest join. Its reader sees the same join, turned around. V has to be right behind the join: an
// assignment of its value may stand between.
BUSTER_WF_OPT_SSA_COLD_OZ
static WfB1Val wf_sink_not_join_cold(WfB1SinkCtx* sink, WfB1Val v)
{
    WfB1SinkJoin* const join = wf_sink_join_of(sink, v);
    const WfB1Val out = wf_b1_emit_unary(wf_sink_fc(sink), WF_TOK_LNOT, v);
    if (join != NULL && (wf_b1_v_kind(out) == WF_B1_V_SSA || wf_b1_v_kind(out) == WF_B1_V_SSA_I1))
    {
        join->seen = wf_b1_v_id(out);
        join->flip = !join->flip;
        sink->join_seen = join->seen;
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_eval_unary_or_cast(WfB1SinkCtx* sink, uint8_t uop, WfB1Val v, uint32_t cty, uint32_t coty)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val out;
    if (uop == 0xfeu && wf_b1_is_void(cty))
    {
        wf_sink_discard(sink, v, coty, UINT32_MAX);
        out = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (uop == 0xfeu)
    {
        out = wf_b1_emit_cast(fc, v, cty, coty);
    }
    else if (uop == WF_TOK_INC || uop == WF_TOK_DEC)
    {
        out = wf_b1_emit_incdec(fc, v, uop == WF_TOK_INC, false);
    }
    else if (uop == WF_TOK_LNOT && wf_sink_is_join(sink, v))
    {
        out = wf_sink_not_join_cold(sink, v);
    }
    else
    {
        out = wf_b1_emit_unary(fc, uop, v);
    }
    return out;
}

// Ends an arm that can't run: it doesn't come to the end of its `?:`. Only its type counts.
static void wf_sink_end_dead_arm(WfB1FnCtx* fc, bool dead)
{
    if (dead && !fc->cur_terminated && wf_b1_ok(fc))
    {
        (void)wf_b1_emit_imm(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u);
        fc->cur_terminated = true;
    }
}

BUSTER_WF_OPT_B1_RARE_OZ
static bool wf_sink_sc_reduce_ternary_split_cold(WfB1FnCtx* fc, WfB1SinkScEntry e, WfB1Val fv, uint32_t res_wty,
                                                 bool t_term, bool f_term, WfB1Val* out)
{
    bool handled = false;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const bool vol_fv = (wf_b1_v_access(fv) & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u;
    const WfB1StructSplit* const sp =
        (e.is_gnu_elvis == 0u && !vol_fv) ? wf_b1_get_struct_split(fc, res_wty) : NULL;
    if (sp != NULL)
    {
        const uint32_t res_sid = (res_wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        const uint32_t tvar = wf_b1_decl_split_agg_cold(fc, res_sid, sp);
        if (tvar != UINT32_MAX)
        {
            if (!f_term)
            {
                const WfB1Val tlval = wf_b1_v_make_addr(WF_B1_V_VAR, tvar, 0, res_wty, 0u, 0u);
                (void)wf_b1_store_agg_split_cold(fc, tlval, fv, res_wty, 0u, 0u);
                wf_b1_emit_br(fc, e.bb_end);
            }
            if (!t_term)
            {
                const uint32_t t_store_bb = wf_opt_ssa_new_block(ssa);
                if (t_store_bb == BUSTER_WF_IR_BB_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary agg store bb cap");
                }
                else
                {
                    wf_opt_ssa_flush_cur_bb(ssa);
                    const uint32_t tail = ssa->bb_tail[e.true_exit_bb];
                    if (tail != UINT32_MAX && ssa->draft_inst[tail].op == WF_IR_OP_BR)
                    {
                        ssa->draft_aux[tail].imm_u64 = wf_ir_aux_pack(t_store_bb, 0u);
                    }
                    wf_opt_ssa_set_block(ssa, t_store_bb);
                    fc->cur_terminated = false;
                    wf_b1_unpack_agg_to_split_cold(fc, tvar, 0u, res_wty, e.true_val_id);
                    wf_b1_emit_br(fc, e.bb_end);
                }
            }
            wf_opt_ssa_set_block(ssa, e.bb_end);
            fc->cur_terminated = t_term && f_term;
            *out = wf_b1_v_make_addr(WF_B1_V_VAR, tvar, 0, res_wty, fc->mc->split_opt_ty, 0u);
            handled = true;
        }
    }
    return handled;
}

// The first token of the condition that the `?` at token END is behind.
BUSTER_WF_COLD
static uint32_t wf_sink_condition_start(const uint8_t* kinds, uint32_t end)
{
    uint32_t p = end;
    bool more = true;
    while (more && p > 0u)
    {
        const uint8_t k = kinds[p - 1u];
        const bool opens = k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE;
        const bool separates = k == WF_TOK_SEMI || k == WF_TOK_COMMA || k == WF_TOK_COLON || k == WF_TOK_QUESTION || k == WF_TOK_RBRACE || k == WF_TOK_PRAGMA_PACK;
        const bool word = k == WF_TOK_KW_RETURN || k == WF_TOK_KW_ELSE || k == WF_TOK_KW_DO;
        more = !opens && !separates && !word && (k < WF_TOK_ASSIGN || k > WF_TOK_SHR_ASSIGN);
        if (more)
        {
            p = k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET ? wf_group_start(kinds, p - 1u) : p - 1u;
        }
    }
    return p;
}

// The token behind the last operand of a `?:`, which starts at token P. In one that is a `?:` itself, its `:` may be that.
BUSTER_WF_COLD
static uint32_t wf_sink_last_arm_end(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    bool more = true;
    while (more && p < limit)
    {
        const uint8_t k = kinds[p];
        const bool opens = k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE;
        const bool closes = k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE;
        more = !closes && k != WF_TOK_SEMI && k != WF_TOK_COMMA && k != WF_TOK_COLON;
        if (more)
        {
            p = opens ? wf_group_end(kinds, p, limit) : p + 1u;
        }
    }
    return p;
}

// Whether V, the operand [p, end) of a `?:`, is a null pointer constant of type `void *`: an integer constant expression with the value 0
// that is cast to that (C17 6.3.2.3p3). C says it of the tokens and not of the value: `(void *)(0 && x)` is none.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Null wf_sink_null_constant(WfB1SinkCtx* sink, WfB1Val v, uint32_t p, uint32_t end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    WfB1Null null = WF_B1_NULL_NO;
    if (wf_ty_is_void_pointer(v.wf_ty) && wf_b1_v_kind(v) == WF_B1_V_SSA)
    {
        const bool zero = wf_b1_is_null(fc->ssa, wf_b1_v_id(v));
        // `(void *)0` in any number of parentheses, as most are.
        const uint32_t q = wf_kind_run_end(kinds, p, end, WF_TOK_LPAREN);
        const bool plain = zero && q + 4u <= end && kinds[q] == WF_TOK_KW_VOID && kinds[q + 1u] == WF_TOK_STAR && kinds[q + 2u] == WF_TOK_RPAREN &&
                           kinds[q + 3u] == WF_TOK_INT && eng->tok_data[q + 3u] == 0u && wf_kind_run_end(kinds, q + 4u, end, WF_TOK_RPAREN) == end;
        if (plain)
        {
            null = WF_B1_NULL_YES;
        }
        else if (zero || wf_has_kind(kinds, p, end, WF_TOK_FLOAT)) // `(int)0.0` is a constant, too, but code here
        {
            if (wf_calls_builtin_cold(eng, p, end))
            {
                null = zero ? WF_B1_NULL_UNSURE : WF_B1_NULL_NO;
            }
            else
            {
                const WfHiddenRows hidden = wf_hide_names(eng, p); // it has been evaluated
                const WfNames names = wf_names_now(eng);
                uint32_t next = p;
                const WfConst c = wf_eval_const_expr_named_cold(eng, p, end, &next);
                null = next == end && wf_const_known(&c) && c.kind == WF_CONST_ADDRESS && c.address.null ? WF_B1_NULL_YES : WF_B1_NULL_NO;
                wf_names_take_back(eng, names);
                wf_show_names(eng, hidden);
            }
        }
    }
    return null;
}

// The type of a `?:` whose arms have the types TW and FW, without the arms' qualifiers. FV is the second one's value.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_ternary_type(WfB1SinkCtx* sink, const WfB1SinkScEntry* e, WfB1Val fv, uint32_t tw, uint32_t fw)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    uint32_t type = tw;
    if (wf_b1_wfty_is_agg_val(eng, tw) || wf_ty_is_vector(eng, tw))
    {
        // Both have it.
    }
    else if ((tw & BUSTER_WF_TY_PTR_MASK) != 0u && (fw & BUSTER_WF_TY_PTR_MASK) != 0u && tw != fw)
    {
        const WfB1Null f_null = wf_sink_null_constant(sink, fv, e->arm, wf_sink_last_arm_end(eng->tok_kind, e->arm, sink->body_limit));
        if (e->true_null == WF_B1_NULL_UNSURE || f_null == WF_B1_NULL_UNSURE)
        {
            // -O0's lowering refuses it by name.
            wf_b1_refuse(wf_sink_fc(sink), WF_B1_REFUSE_UNSUPPORTED_EXPR, "a builtin that decides whether an operand is a null pointer constant");
        }
        type = wf_tern_pointer_type_cold(eng, tw, e->true_null == WF_B1_NULL_YES, fw, f_null == WF_B1_NULL_YES);
    }
    else
    {
        type = wf_ty_common(tw, fw);
    }
    return type;
}

// The optimizer's type of the operand V of a `?:`, a function's name as a pointer to it.
static uint32_t wf_sink_arm_opt_type(WfB1FnCtx* fc, WfB1Val v)
{
    return BUSTER_UNLIKELY(wf_b1_v_kind(v) == WF_B1_V_FN_SYM) ? wf_b1_address_opt_type(fc, v) : wf_b1_v_opt_ty(v);
}

// The optimizer's type of the pointer that a `?:` gives, whose arms have T_OTY and F_OTY: a pointer to what both point to, with the
// qualifiers of both (C17 6.5.15p6). It matters only for what is volatile or atomic there, and is 0 otherwise.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_ternary_opt_type(WfB1FnCtx* fc, uint32_t t_oty, uint32_t f_oty)
{
    WfOptCtx* const opt = fc->opt;
    const uint32_t t_to = wf_b1_opt_deref_ty(opt, t_oty);
    const uint32_t f_to = wf_b1_opt_deref_ty(opt, f_oty);
    uint32_t type = 0u;
    if (opt != NULL && t_to < opt->type_count && f_to < opt->type_count &&
        (((opt->types[t_to].meta_flags | opt->types[f_to].meta_flags) & 1u) != 0u))
    {
        const uint32_t to = (opt->types[t_to].meta_flags & 1u) != 0u ? t_to : f_to;
        if (opt->types[to].kind == WF_OPT_TY_FUNC)
        {
            type = wf_b1_fn_ptr_opt_type(opt, to);
        }
        else
        {
            // One of the arms may point to a variant that is allowed to alias anything.
            const uint8_t quals = (uint8_t)((opt->types[t_to].quals | opt->types[f_to].quals) & (BUSTER_WF_OPT_Q_CONST | BUSTER_WF_OPT_Q_VOLATILE));
            type = wf_opt_make_ptr(opt, t_to == f_to ? to : wf_opt_add_quals(opt, to, quals, BUSTER_WF_OPT_TF_MAY_ALIAS, 0u), 0u, 0u, 0u);
        }
    }
    return type;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_sc_reduce_ternary_cold(WfB1SinkCtx* sink, WfB1SinkScEntry e, WfB1Val vtop)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfEngine* const eng = fc->eng;
    WfB1Val out = vtop;
    WfB1Val fv = vtop;
    if (wf_b1_v_kind(fv) == WF_B1_V_FN_SYM)
    {
        fv.wf_ty = wf_b1_fn_ptr_type(fc, fv);
    }
    fv = wf_b1_promote_field(fc, fv);
    uint32_t tw = wf_ty_strip_bitfield(e.true_wty);
    uint32_t fw = wf_ty_strip_bitfield(fv.wf_ty);
    if ((tw & BUSTER_WF_TY_ARRAY) != 0u)
    {
        tw = wf_ty_decay_array(eng, tw);
    }
    if ((fw & BUSTER_WF_TY_ARRAY) != 0u)
    {
        fw = wf_ty_decay_array(eng, fw);
    }
    const bool t_void = (tw & BUSTER_WF_TY_VOID) != 0u && (tw & BUSTER_WF_TY_PTR_MASK) == 0u;
    const bool f_void = (fw & BUSTER_WF_TY_VOID) != 0u && (fw & BUSTER_WF_TY_PTR_MASK) == 0u;
    wf_b1_end_no_return(fc);
    wf_sink_end_dead_arm(fc, e.dead == 2u);
    const bool f_term = fc->cur_terminated;
    const bool t_term = e.true_term != 0u;
    const uint32_t false_exit = ssa->cur_bb;
    const WfB1Val side = fv;
    if (BUSTER_UNLIKELY(wf_b1_is_atomic_memory(eng, tw) || wf_b1_is_atomic_memory(eng, fw)))
    {
        (void)(wf_b1_refuse_type(fc, tw) || wf_b1_refuse_type(fc, fw));
    }
    else if (BUSTER_UNLIKELY(t_void != f_void))
    {
        // GNU C has one of type void beside any other, and no value.
    }
    else if (BUSTER_UNLIKELY(wf_arms_are_odd(tw, fw)))
    {
        (void)wf_arms_invalid_cold(eng, tw, fw);
    }

    if (t_void || f_void)
    {
        if (!f_term)
        {
            wf_b1_emit_br(fc, e.bb_end);
        }
        wf_opt_ssa_set_block(ssa, e.bb_end);
        fc->cur_terminated = t_term && f_term;
        out = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else
    {
        const uint32_t res_wty = wf_sink_ternary_type(sink, &e, fv, tw, fw);
        const uint8_t res_ir = wf_b1_ir_ty_from_wfty(eng, res_wty);
        if (res_ir == WF_IR_TY_AGG)
        {
            if (!wf_sink_sc_reduce_ternary_split_cold(fc, e, fv, res_wty, t_term, f_term, &out))
            {
                const uint32_t res_sz = wf_type_byte_size(eng, res_wty);
                const uint32_t tvar = wf_opt_ssa_decl_local(ssa, WF_IR_TY_AGG, true, false,
                                                            res_sz == 0u ? 1u : res_sz, 8u);
                if (tvar == UINT32_MAX)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary agg var cap");
                }
                else
                {
                    if (!f_term)
                    {
                        const uint32_t fid = wf_b1_materialize_rval(fc, fv);
                        (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                                 wf_opt_ssa_var_addr(ssa, tvar), fid, BUSTER_WF_IR_VAL_NONE,
                                                 wf_b1_copy_size(fc, res_wty), 0u, wf_ir_meta_pack(8u, 0u));
                        wf_b1_emit_br(fc, e.bb_end);
                    }
                    if (!t_term && e.is_gnu_elvis == 0u)
                    {
                        const uint32_t t_store_bb = wf_opt_ssa_new_block(ssa);
                        if (t_store_bb == BUSTER_WF_IR_BB_NONE)
                        {
                            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary agg store bb cap");
                        }
                        else
                        {
                            wf_opt_ssa_flush_cur_bb(ssa);
                            const uint32_t tail = ssa->bb_tail[e.true_exit_bb];
                            if (tail != UINT32_MAX && ssa->draft_inst[tail].op == WF_IR_OP_BR)
                            {
                                ssa->draft_aux[tail].imm_u64 = wf_ir_aux_pack(t_store_bb, 0u);
                            }
                            wf_opt_ssa_set_block(ssa, t_store_bb);
                            fc->cur_terminated = false;
                            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                                     wf_opt_ssa_var_addr(ssa, tvar), e.true_val_id,
                                                     BUSTER_WF_IR_VAL_NONE, wf_b1_copy_size(fc, res_wty), 0u,
                                                     wf_ir_meta_pack(8u, 0u));
                            wf_b1_emit_br(fc, e.bb_end);
                        }
                    }
                    wf_opt_ssa_set_block(ssa, e.bb_end);
                    fc->cur_terminated = t_term && f_term;
                    out = wf_b1_v_make_addr(WF_B1_V_VAR, tvar, 0, res_wty, 0u, 0u);
                }
            }
        }
        else
        {
            uint32_t f_id = BUSTER_WF_IR_VAL_NONE;
            if (!f_term)
            {
                f_id = wf_b1_materialize_rval(fc, fv);
                f_id = wf_b1_convert_id(fc, f_id, fw, res_wty);
                f_id = wf_opt_ssa_freeze_read(ssa, f_id);
                wf_b1_emit_br(fc, e.bb_end);
            }
            const uint32_t f_row = ssa->draft_count - 1u;
            uint32_t t_id = e.true_val_id;
            uint32_t t_exit_bb = e.true_exit_bb;
            if (!t_term && wf_b1_ok(fc) && t_id != BUSTER_WF_IR_VAL_NONE)
            {
                // A pointer is any other's bits.
                const bool pointer = (tw & BUSTER_WF_TY_PTR_MASK) != 0u && (res_wty & BUSTER_WF_TY_PTR_MASK) != 0u;
                const bool need_conv = ((tw != res_wty && !pointer) || wf_opt_ssa_val_ty(ssa, t_id) != res_ir || wf_ty_is_bool(res_wty));
                if (need_conv)
                {
                    const uint32_t conv_bb = wf_opt_ssa_new_block(ssa);
                    if (conv_bb == BUSTER_WF_IR_BB_NONE)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary conv bb cap");
                    }
                    else
                    {
                        wf_opt_ssa_flush_cur_bb(ssa);
                        const uint32_t tail = ssa->bb_tail[e.true_exit_bb];
                        if (tail != UINT32_MAX)
                        {
                            if (e.is_gnu_elvis != 0u && ssa->draft_inst[tail].op == WF_IR_OP_COND_BR)
                            {
                                ssa->draft_inst[tail].op1 = conv_bb;
                            }
                            else if (ssa->draft_inst[tail].op == WF_IR_OP_BR)
                            {
                                ssa->draft_aux[tail].imm_u64 = wf_ir_aux_pack(conv_bb, 0u);
                            }
                        }
                        wf_opt_ssa_set_block(ssa, conv_bb);
                        fc->cur_terminated = false;
                        t_id = wf_b1_convert_id(fc, t_id, tw, res_wty);
                        wf_b1_emit_br(fc, e.bb_end);
                        t_exit_bb = conv_bb;
                    }
                }
            }
            wf_opt_ssa_set_block(ssa, e.bb_end);
            fc->cur_terminated = t_term && f_term;
            const uint32_t res_oty = (res_wty & BUSTER_WF_TY_PTR_MASK) != 0u ? wf_sink_ternary_opt_type(fc, e.true_oty, wf_sink_arm_opt_type(fc, side)) : 0u;
            if (t_term && f_term)
            {
                out = wf_b1_make_imm_i(0, res_wty);
            }
            else if (!t_term && !f_term && t_exit_bb != false_exit)
            {
                const uint32_t phi = wf_opt_ssa_emit_direct_phi2(ssa, res_ir, t_exit_bb, t_id, false_exit, f_id);
                out = wf_b1_make_rval(phi, res_wty, res_oty);
                const uint8_t kind = wf_b1_v_kind(side);
                const uint8_t made = ssa->draft_inst[f_row - 1u].op;
                wf_sink_note_ternary(sink, &e, phi, false_exit, f_row, wf_sink_side(fc, side, f_id),
                                     f_id + 1u == f_row && ((kind == WF_B1_V_IMM_I && made == WF_IR_OP_ICONST) || (kind == WF_B1_V_SSA_I1 && made == WF_IR_OP_ZEXT)),
                                     t_exit_bb != e.true_exit_bb);
            }
            else if (!f_term)
            {
                out = wf_b1_make_rval(f_id, res_wty, res_oty);
            }
            else
            {
                out = wf_b1_make_rval(t_id, res_wty, res_oty);
            }
        }
    }
    return out;
}

static inline void wf_sink_freeze_vstk(WfOptSsaBuilder* ssa, WfB1Val* vstk, uint32_t cnt)
{
    for (uint32_t i = 0u; i < cnt; i += 1u)
    {
        const uint8_t vk = wf_b1_v_kind(vstk[i]);
        if (vk == WF_B1_V_SSA || vk == WF_B1_V_SSA_I1 || vk == WF_B1_V_ADDR || vk == WF_B1_V_BF_ADDR)
        {
            const uint32_t id = wf_b1_v_id(vstk[i]);
            if (BUSTER_UNLIKELY((id & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
            {
                const uint32_t nid = wf_opt_ssa_freeze_read(ssa, id);
                vstk[i].u = (vstk[i].u & UINT64_C(0xFFFFFFFF00000000)) | (uint64_t)nid;
            }
        }
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_freeze_all_live(WfB1SinkCtx* sink, WfOptSsaBuilder* ssa, uint32_t sb, uint32_t vsp)
{
    if (vsp != 0u)
    {
        wf_sink_freeze_vstk(ssa, sink->vstk + sb, vsp);
    }
    if (sink->expr_depth > 1u)
    {
        for (uint32_t d = 0u; d + 1u < sink->expr_depth; d += 1u)
        {
            const uint32_t ovsp = sink->vstk_vsp[d];
            if (ovsp != 0u)
            {
                wf_sink_freeze_vstk(ssa, sink->vstk + sink->vstk_sb[d], ovsp);
            }
        }
        if (sink->expr_depth > 1u + sink->live_depth)
        {
            ssa->has_expr_bb_switch = true;
        }
    }
    for (WfB1LiveFrame* lf = sink->live_head; lf != NULL; lf = lf->prev)
    {
        const uint32_t n = lf->count_ptr != NULL ? *lf->count_ptr : lf->fixed_count;
        if (n != 0u)
        {
            if (lf->raw_ids != NULL)
            {
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    lf->raw_ids[i] = wf_opt_ssa_freeze_read(ssa, lf->raw_ids[i]);
                }
            }
            else
            {
                wf_sink_freeze_vstk(ssa, lf->vals, n);
            }
        }
    }
}

// For a value keep one two-predecessor join even for a long chain. A single short edge can
// supply its constant at its source. Several edges meet in a block that supplies it once.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_logical_value(WfB1SinkCtx* sink, WfB1SinkScEntry e, uint32_t right)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const bool any = e.kind == 2u;
    const bool decided = e.known != WF_B1_UNKNOWN && any == (e.known == WF_B1_ALWAYS);
    wf_sink_end_dead_arm(fc, decided);
    const uint32_t rhs_exit = ssa->cur_bb;
    const bool rhs_term = fc->cur_terminated;
    const WfB1Known known = wf_b1_known_cond(fc, right);
    const bool decides = rhs_term || (known != WF_B1_UNKNOWN && any == (known == WF_B1_ALWAYS));
    const bool phi = !decides && e.known == WF_B1_UNKNOWN;
    const bool split = phi && e.true_val_id == BUSTER_WF_IR_VAL_NONE;
    const uint32_t join = e.known == WF_B1_UNKNOWN ? wf_opt_ssa_new_block(ssa) : e.bb_end;
    const uint32_t shortcut = split ? wf_opt_ssa_new_block(ssa) : join;
    WfB1Val out = wf_b1_v_none();
    if (join == BUSTER_WF_IR_BB_NONE || shortcut == BUSTER_WF_IR_BB_NONE)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "short-circuit join cap");
    }
    else
    {
        uint32_t row = BUSTER_WF_IR_VAL_NONE;
        if (!rhs_term)
        {
            right = wf_opt_ssa_freeze_read(ssa, right);
            row = wf_b1_emit_br_id(fc, join);
        }
        WfB1SinkJoin* const note = wf_sink_next_join(sink);
        uint32_t edges = 0u;
        for (uint32_t edge = e.short_head; edge != 0u; edges += 1u)
        {
            note->edges[edges % BUSTER_WF_SINK_JOIN_EDGES] = edge;
            edge = wf_sink_lead_inline(ssa, edge, shortcut);
        }
        if (split)
        {
            wf_opt_ssa_set_block(ssa, shortcut);
            fc->cur_terminated = false;
            e.bb_lhs_exit = shortcut;
            e.true_val_id = wf_b1_emit_iconst(fc, WF_IR_TY_I1, any);
            wf_b1_emit_br(fc, join);
        }
        wf_opt_ssa_set_block(ssa, join);
        fc->cur_terminated = false;
        if (phi)
        {
            const uint32_t id = wf_opt_ssa_emit_direct_phi2(ssa, WF_IR_TY_I1, e.bb_lhs_exit, e.true_val_id, rhs_exit, right);
            if (id == BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "direct phi2 cap");
            }
            out = wf_b1_make_cmp_i1(id);
            if (edges != 0u && edges <= BUSTER_WF_SINK_JOIN_EDGES && wf_b1_ok(fc))
            {
                note->from = rhs_exit;
                note->end = row;
                note->right_row = row;
                note->right_arm = 0u;
                note->blocks = split ? 2u : 1u;
                note->edge_count = (uint8_t)edges;
                note->truth = any;
                note->right = wf_b1_make_cmp_i1(right);
                wf_sink_note(sink, note, id);
            }
        }
        else if (decides || known != WF_B1_UNKNOWN)
        {
            wf_sink_no_constant_cold(sink, e.behind); // unless all operands are constants
            out = wf_b1_make_imm_i(decides == any ? 1 : 0, wf_ty_scalar(2u, false));
        }
        else
        {
            out = wf_b1_make_cmp_i1(right);
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_sc_reduce(WfB1SinkCtx* sink, uint32_t op_packed, WfB1Val vtop, uint32_t* vsp_io, bool test)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t sc = op_packed & 7u;
    WfB1Val out = vtop;
    if (*vsp_io > 0u)
    {
        *vsp_io -= 1u;
    }
    if (BUSTER_UNLIKELY(sc == 3u) && wf_checks_on(fc->eng))
    {
        wf_fail_cold(fc->eng, "expected ':' after the second operand of '?'");
    }
    else if (sink->sc_top == 0u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "short-circuit stack underflow");
    }
    else
    {
        const WfB1SinkScEntry e = sink->sc_stk[--sink->sc_top];
        if ((sc == 1u || sc == 2u) && test && e.known == WF_B1_UNKNOWN && !fc->cur_terminated && wf_sink_is_join(sink, vtop))
        {
            const bool any = sc == 2u;
            wf_sink_decide(sink, vtop, sink->ways);
            sink->ways[any] = wf_sink_append(fc->ssa, sink->ways[any], e.short_head);
            out = wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));
        }
        else if (sc == 1u || sc == 2u)
        {
            const uint32_t right = wf_b1_to_cond_i1(fc, vtop);
            if (test && e.known == WF_B1_UNKNOWN && !fc->cur_terminated)
            {
                // Only the final reduction of a condition can return pending edges. Its last operand
                // stays in its own block, where B2 can branch on its flags.
                out = wf_b1_make_cmp_i1(right);
                out.u |= ((uint64_t)e.short_head << 33) | ((uint64_t)(sc == 2u) << 32);
            }
            else
            {
                out = wf_sink_logical_value(sink, e, right);
            }
        }
        else if (sc == 4u)
        {
            out = wf_sink_sc_reduce_ternary_cold(sink, e, vtop);
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_sc_push(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t* vsp_io, uint32_t* d_osp_io, uint32_t* otop_io,
                            uint32_t sb, WfB1Val vtop, uint32_t push_op)
{
    bool ok = true;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t sc_kind = push_op & 7u;
    uint32_t vsp = *vsp_io;
    uint32_t d_osp = *d_osp_io;
    uint32_t otop = *otop_io;

    if (sc_kind == 5u)
    {
        // Comma `,`: discard already-evaluated LHS vtop and parse RHS!
        if (BUSTER_UNLIKELY(wf_b1_v_kind(vtop) >= WF_B1_V_VAR && wf_b1_v_kind(vtop) <= WF_B1_V_BF_VAR))
        {
            const uint32_t comma = *p_io - 1u;
            wf_sink_discard_cold(sink, vtop, wf_comma_left_cold(eng->tok_kind, comma), comma);
        }
        if (wf_may_start_constant(eng, *p_io))
        {
            wf_sink_no_constant_cold(sink, *p_io);
        }
        ok = wf_b1_ok(fc);
        wf_b1_end_no_return(fc);
        wf_b1_ensure_open_bb(fc);
    }
    else if (sc_kind == 1u || sc_kind == 2u)
    {
        wf_sink_freeze_all_live(sink, ssa, sb, vsp);
        // Adjacent operators at the same precedence and depth can send their short paths to the same block.
        const uint32_t pushed_op = push_op & ~UINT32_C(0x8000);
        const bool pair = vsp > 0u && otop == pushed_op;
        WfB1SinkScEntry* const prev = pair && sink->sc_top != 0u ? &sink->sc_stk[sink->sc_top - 1u] : NULL;
        bool append = prev != NULL && prev->known == WF_B1_UNKNOWN && !fc->cur_terminated;
        if (append && !wf_sink_is_join(sink, vtop))
        {
            vtop = wf_b1_make_cmp_i1(wf_b1_to_cond_i1(fc, vtop));
            append = wf_b1_known_cond(fc, wf_b1_v_id(vtop)) == WF_B1_UNKNOWN;
        }
        if (pair && !append)
        {
            vtop = wf_sink_sc_reduce(sink, otop, vtop, &vsp, false);
            if ((d_osp & 0x3fu) != 0u)
            {
                d_osp -= 1u;
                otop = eng->expr_ostk[sb + (d_osp & 0x3fu)];
            }
            else
            {
                otop = 0u;
            }
        }
        if (!append && (sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP || (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
                        sink->sc_top >= BUSTER_WF_SINK_MAX_SC))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "short-circuit stack cap");
            ok = false;
        }
        else if (wf_b1_ok(fc))
        {
            uint32_t ways[2] = { 0u, 0u };
            const bool join = wf_sink_is_join(sink, vtop);
            if (join)
            {
                wf_sink_decide(sink, vtop, ways);
            }
            const uint32_t c_i1 = join ? BUSTER_WF_IR_VAL_NONE : wf_b1_to_cond_i1(fc, vtop);
            const WfB1Known known = join ? WF_B1_UNKNOWN : wf_b1_known_cond(fc, c_i1);
            const uint32_t rhs = wf_sink_new_block(ssa);
            const uint32_t end = known == WF_B1_UNKNOWN ? 0u : wf_opt_ssa_new_block(ssa);
            if (rhs == BUSTER_WF_IR_BB_NONE || end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "short-circuit bb cap");
                ok = false;
            }
            else
            {
                WfB1SinkScEntry* const e = append ? prev : &sink->sc_stk[sink->sc_top++];
                const bool any = sc_kind == 2u;
                const bool value = !append && !join && known == WF_B1_UNKNOWN && (d_osp & 0x80000u) == 0u;
                const uint32_t sc_const = value ? wf_b1_emit_iconst(fc, WF_IR_TY_I1, any) : BUSTER_WF_IR_VAL_NONE;
                uint32_t head = 0u;
                const uint32_t other = append ? e->short_head : 0u;
                if (join)
                {
                    wf_sink_target(ssa, ways[!any], rhs);
                    head = wf_sink_append(ssa, ways[any], other);
                }
                else if (known == WF_B1_UNKNOWN)
                {
                    head = wf_sink_edge(wf_b1_emit_cond_br_id(fc, c_i1, any ? other : rhs, any ? rhs : other), any);
                }
                else
                {
                    wf_b1_emit_br(fc, any == (known == WF_B1_ALWAYS) ? end : rhs);
                }
                *e = (WfB1SinkScEntry){
                    .kind = (uint8_t)sc_kind,
                    .known = (uint8_t)known,
                    .behind = append ? e->behind : *p_io,
                    .bb_lhs_exit = ssa->cur_bb,
                    .bb_end = end,
                    .short_head = head,
                    .true_val_id = sc_const,
                };
                wf_opt_ssa_set_block(ssa, rhs);
                fc->cur_terminated = false;
                if (!append)
                {
                    sink->vstk[sb + vsp++] = wf_b1_v_none();
                    if (otop != 0u)
                    {
                        eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                        d_osp += 1u;
                    }
                    otop = pushed_op;
                }
            }
        }
    }
    else if (sc_kind == 3u)
    {
        wf_sink_freeze_all_live(sink, ssa, sb, vsp);
        // `?` (standard `c ? t : f` or GNU elvis `c ?: f`)
        if (sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP || (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
            sink->sc_top >= BUSTER_WF_SINK_MAX_SC)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary stack cap");
            ok = false;
        }
        else if (*p_io < sink->body_limit && eng->tok_kind[*p_io] == WF_TOK_COLON)
        {
            // GNU elvis `c ?: f`
            const uint32_t question = *p_io - 1u;
            WfB1Val ev_top = vtop;
            if (wf_b1_v_kind(ev_top) == WF_B1_V_FN_SYM)
            {
                ev_top.wf_ty = wf_b1_fn_ptr_type(fc, ev_top);
            }
            if (BUSTER_UNLIKELY(wf_b1_is_void(ev_top.wf_ty)))
            {
                wf_b1_invalid(eng, "a void expression as the condition of `?:`");
            }
            ev_top = wf_b1_promote_field(fc, ev_top);
            uint32_t cv_id = wf_b1_materialize_rval(fc, ev_top);
            cv_id = wf_opt_ssa_freeze_read(ssa, cv_id);
            const WfB1Val cv_mat = wf_b1_make_rval(cv_id, ev_top.wf_ty, wf_b1_v_opt_ty(ev_top));
            const uint32_t c_i1 = wf_b1_to_cond_i1(fc, cv_mat);
            const uint32_t cond_exit = ssa->cur_bb;
            const uint32_t bb_false = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_false == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "elvis bb cap");
                ok = false;
            }
            else
            {
                const WfB1Known known = wf_b1_known_cond(fc, c_i1);
                wf_b1_emit_known_br(fc, c_i1, bb_end, bb_false);
                wf_opt_ssa_set_block(ssa, bb_false);
                fc->cur_terminated = false;
                WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top++];
                memset(e, 0, sizeof(*e));
                e->kind = 4u;
                e->is_gnu_elvis = 1u;
                e->dead = known == WF_B1_ALWAYS ? 2u : 0u;
                e->bb_rhs = bb_false;
                e->bb_end = bb_end;
                e->true_val_id = cv_id;
                e->true_wty = ev_top.wf_ty;
                e->true_oty = wf_sink_arm_opt_type(fc, ev_top);
                e->true_exit_bb = cond_exit;
                e->true_term = known == WF_B1_NEVER ? 1u : 0u;
                e->true_null = (uint8_t)(wf_ty_is_void_pointer(ev_top.wf_ty)
                                             ? wf_sink_null_constant(sink, ev_top, wf_sink_condition_start(eng->tok_kind, question), question)
                                             : WF_B1_NULL_NO);
                e->arm = *p_io + 1u;
                e->cond_row = ssa->bb_tail[cond_exit];
                sink->vstk[sb + vsp++] = wf_b1_v_none();
                if (otop != 0u)
                {
                    eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                    d_osp += 1u;
                }
                *p_io += 1u;
                otop = (d_osp & 0xff000000u) | (3u << 16) | 0x84u;
            }
        }
        else
        {
            uint32_t ways[2] = { 0u, 0u };
            const bool join = wf_sink_is_join(sink, vtop);
            if (join)
            {
                wf_sink_decide(sink, vtop, ways);
            }
            const uint32_t c_i1 = join ? BUSTER_WF_IR_VAL_NONE : wf_b1_to_cond_i1(fc, vtop);
            const uint32_t bb_true = wf_sink_new_block(ssa);
            const uint32_t bb_false = wf_sink_new_block(ssa);
            const uint32_t bb_end = wf_sink_new_block(ssa);
            if (bb_true == BUSTER_WF_IR_BB_NONE || bb_false == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary bb cap");
                ok = false;
            }
            else
            {
                // With a constant condition nothing leads to one of the arms.
                uint64_t holds = 0u;
                const bool constant = wf_b1_const_int(ssa, c_i1, &holds);
                uint32_t cond_row = UINT32_MAX;
                if (join)
                {
                    wf_sink_target(ssa, ways[1], bb_true);
                    wf_sink_target(ssa, ways[0], bb_false);
                }
                else if (constant)
                {
                    wf_b1_emit_br(fc, holds != 0u ? bb_true : bb_false);
                }
                else
                {
                    cond_row = wf_b1_emit_cond_br_id(fc, c_i1, bb_true, bb_false);
                }
                wf_opt_ssa_set_block(ssa, bb_true);
                fc->cur_terminated = false;
                WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top++];
                memset(e, 0, sizeof(*e));
                e->kind = 3u;
                e->cond_row = cond_row;
                e->dead = !constant ? 0u : holds != 0u ? 2u : 1u;
                e->arm = *p_io;
                e->bb_rhs = bb_false;
                e->bb_end = bb_end;
                sink->vstk[sb + vsp++] = wf_b1_v_none();
                if (otop != 0u)
                {
                    eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                    d_osp += 1u;
                }
                d_osp += 0x01000000u;
                otop = push_op & ~UINT32_C(0x8000);
            }
        }
    }
    else if (sc_kind == 4u)
    {
        // `:` transitioning from true branch to false branch
        if (d_osp >= 0x01000000u)
        {
            d_osp -= 0x01000000u;
        }
        if ((otop & 0x87u) == 0x83u && vsp > 0u && sink->sc_top > 0u)
        {
            WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top - 1u];
            WfB1Val tv = vtop;
            if (wf_b1_v_kind(tv) == WF_B1_V_FN_SYM)
            {
                tv.wf_ty = wf_b1_fn_ptr_type(fc, tv);
            }
            tv = fc->cur_terminated ? tv : wf_b1_promote_field(fc, tv);
            e->kind = 4u;
            e->true_wty = tv.wf_ty;
            e->true_oty = wf_sink_arm_opt_type(fc, tv);
            e->true_null = (uint8_t)wf_sink_null_constant(sink, tv, e->arm, *p_io - 1u);
            e->arm = *p_io;
            wf_b1_end_no_return(fc);
            wf_sink_end_dead_arm(fc, e->dead == 1u);
            e->true_term = fc->cur_terminated ? 1u : 0u;
            e->true_exit_bb = ssa->cur_bb;
            const bool t_void = (tv.wf_ty & BUSTER_WF_TY_VOID) != 0u && (tv.wf_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
            if (!fc->cur_terminated)
            {
                uint32_t tid = t_void ? BUSTER_WF_IR_VAL_NONE : wf_b1_materialize_rval(fc, tv);
                tid = wf_opt_ssa_freeze_read(ssa, tid);
                e->true_val_id = tid;
                e->true_val = wf_sink_side(fc, tv, tid);
                wf_b1_emit_br(fc, e->bb_end);
            }
            wf_opt_ssa_set_block(ssa, e->bb_rhs);
            fc->cur_terminated = false;
            otop = (d_osp & 0xff000000u) | (3u << 16) | 0x84u;
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "mismatched ':' in ternary");
            ok = false;
        }
    }

    *vsp_io = vsp;
    *d_osp_io = d_osp;
    *otop_io = otop;
    return ok && wf_b1_ok(fc);
}

// ---------------------------------------------------------------------------
// 4. Control Flow (`if`/`while`/`for`/`do`/`switch`/`break`/`continue`/`goto`)
// ---------------------------------------------------------------------------

BUSTER_WF_OPT_B1_OS
static uint32_t wf_sink_eval_cond_fast(WfB1SinkCtx* sink, uint32_t* p_io, uint32_t body_end)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1ModuleCtx* const mc = fc->mc;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t* const datas = fc->eng->tok_data;
    const uint32_t p = *p_io;
    if (BUSTER_LIKELY(p + 1u < body_end))
    {
        uint32_t lv = UINT32_MAX;
        uint32_t rv = UINT32_MAX;
        uint64_t imm_val = 0u;
        uint8_t pred = WF_IR_ICMP_NE;
        uint8_t lir = 0u;
        uint32_t adv = 0u;
        const uint8_t k0 = kinds[p];
        const uint8_t k1 = kinds[p + 1u];
        if (k0 == WF_TOK_IDENT)
        {
            const uint32_t id = datas[p];
            const WfB1LocFast lf = (id != 0u && id < mc->ident_cap) ? mc->loc_fast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
            if (lf.meta_fast != 0u && (lf.aux & 3u) == 0u)
            {
                const uint32_t v0 = lf.var_id;
                const uint8_t ir0 = ssa->vars[v0].ir_ty;
                if ((ir0 >= WF_IR_TY_I8 && ir0 <= WF_IR_TY_I64) || ir0 == WF_IR_TY_PTR)
                {
                    if (k1 == WF_TOK_RPAREN)
                    {
                        lv = v0;
                        lir = ir0;
                        adv = 2u;
                    }
                    else if (k1 >= WF_TOK_EQ && k1 <= WF_TOK_GE && p + 3u < body_end && kinds[p + 3u] == WF_TOK_RPAREN)
                    {
                        const uint32_t lwty = lf.wf_ty;
                        const uint8_t k2 = kinds[p + 2u];
                        uint8_t pr = (uint8_t)(k1 - WF_TOK_EQ);
                        if (k2 == WF_TOK_INT)
                        {
                            const int32_t imm = (int32_t)datas[p + 2u];
                            const bool uns = (lwty & BUSTER_WF_TY_UNSIGNED) != 0u;
                            if ((ir0 == WF_IR_TY_I32 || ir0 == WF_IR_TY_I64) && (!uns || imm >= 0))
                            {
                                pred = (uns && pr >= WF_IR_ICMP_SLT) ? (uint8_t)(pr + 4u) : pr;
                                lv = v0;
                                lir = ir0;
                                imm_val = (uint64_t)(int64_t)imm;
                                adv = 4u;
                            }
                            else if (pr <= WF_IR_ICMP_NE && imm == 0)
                            {
                                pred = pr;
                                lv = v0;
                                lir = ir0;
                                adv = 4u;
                            }
                        }
                        else if (k2 == WF_TOK_IDENT && (ir0 == WF_IR_TY_I32 || ir0 == WF_IR_TY_I64 || ir0 == WF_IR_TY_PTR))
                        {
                            const uint32_t rid = datas[p + 2u];
                            const WfB1LocFast rf = (rid != 0u && rid < mc->ident_cap) ? mc->loc_fast[rid]
                                                                                      : (WfB1LocFast){ 0u, 0u, 0u, 0u };
                            if (rf.meta_fast != 0u && rf.wf_ty == lwty && (rf.aux & 3u) == 0u)
                            {
                                const bool uns = (lwty & BUSTER_WF_TY_UNSIGNED) != 0u || ir0 == WF_IR_TY_PTR;
                                pred = (uns && pr >= WF_IR_ICMP_SLT) ? (uint8_t)(pr + 4u) : pr;
                                lv = v0;
                                rv = rf.var_id;
                                lir = ir0;
                                adv = 4u;
                            }
                        }
                    }
                }
            }
        }
        else if (k0 == WF_TOK_LNOT && k1 == WF_TOK_IDENT && p + 2u < body_end && kinds[p + 2u] == WF_TOK_RPAREN)
        {
            const uint32_t id = datas[p + 1u];
            const WfB1LocFast lf = (id != 0u && id < mc->ident_cap) ? mc->loc_fast[id] : (WfB1LocFast){ 0u, 0u, 0u, 0u };
            if (lf.meta_fast != 0u && (lf.aux & 3u) == 0u)
            {
                const uint32_t v0 = lf.var_id;
                const uint8_t ir0 = ssa->vars[v0].ir_ty;
                if ((ir0 >= WF_IR_TY_I8 && ir0 <= WF_IR_TY_I64) || ir0 == WF_IR_TY_PTR)
                {
                    lv = v0;
                    lir = ir0;
                    pred = WF_IR_ICMP_EQ;
                    adv = 3u;
                }
            }
        }
        if (adv != 0u)
        {
            const uint32_t lhs_id = wf_opt_ssa_read_var(ssa, lv, 0u, 0u);
            const uint32_t rhs_id = rv != UINT32_MAX ? wf_opt_ssa_read_var(ssa, rv, 0u, 0u)
                                                     : wf_b1_emit_iconst(fc, lir, imm_val);
            out = wf_b1_emit_icmp(fc, pred, lhs_id, rhs_id);
            *p_io = p + adv;
        }
    }
    return out;
}

// The high half of the last i1 returned to a statement gives the first open edge (wf_sink_edge)
// and whether the short paths take the true edge. An if's false destination may still be unknown.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_test_edges(WfOptSsaBuilder* ssa, uint32_t edges, uint32_t body, uint32_t end)
{
    wf_sink_target(ssa, edges >> 1, (edges & 1u) != 0u ? body : end);
}

// Branches on a loop's condition CV.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_test(WfB1SinkCtx* sink, WfB1Val cv, uint32_t body, uint32_t end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t c_i1 = wf_sink_test_bit(sink, cv);
    if (c_i1 == BUSTER_WF_IR_VAL_NONE)
    {
        (void)wf_sink_take_ways_cold(sink, body, end, true);
    }
    else
    {
        wf_sink_test_edges(fc->ssa, wf_sink_edges(cv), body, end);
        wf_b1_emit_known_br(fc, c_i1, body, end);
    }
}

// The condition of an `if` or a `while`, which starts at P, and the start of the statement that it controls.
BUSTER_WF_OPT_B1_HOT
static uint32_t wf_sink_start_if_while(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool is_while,
                                       uint32_t ctrl_st, uint32_t* out_ctrl_st)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const uint8_t* const bdepths = eng->tile->brace_depth;
    uint32_t csp = ctrl_st >> 8;

    if (BUSTER_UNLIKELY(csp >= BUSTER_WF_MAX_CONTROL))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "control stack capacity exceeded");
    }
    else
    {
        uint32_t bb_head = 0u;
        uint32_t bb_body = 0u;
        uint32_t bb_end = 0u;
        if (is_while)
        {
            bb_head = wf_opt_ssa_new_block(ssa);
            bb_body = wf_opt_ssa_new_block(ssa);
            bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_head == BUSTER_WF_IR_BB_NONE || bb_body == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "while bb cap");
            }
            else
            {
                wf_b1_switch_bb(fc, bb_head);
            }
            sink->loops += 1u;
        }
        if (BUSTER_LIKELY(wf_b1_ok(fc)))
        {
            const uint32_t test_row = ssa->draft_count;
            uint32_t edges = 0u;
            uint32_t c_i1 = wf_sink_eval_cond_fast(sink, &p, body_end);
            if (c_i1 == BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
            {
                const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x80040u, &p);
                edges = wf_sink_edges(cv);
                p = wf_sink_token(sink, p, WF_TOK_RPAREN);
                if (wf_b1_ok(fc))
                {
                    c_i1 = wf_sink_test_bit(sink, cv);
                }
            }
            if (BUSTER_LIKELY(wf_b1_ok(fc)))
            {
                if (!is_while)
                {
                    bb_body = wf_opt_ssa_new_block(ssa);
                    if (bb_body == BUSTER_WF_IR_BB_NONE)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "if bb cap");
                    }
                }
                if (BUSTER_LIKELY(wf_b1_ok(fc)))
                {
                    const WfB1Known known = wf_b1_known_cond(fc, c_i1);
                    // For an if without a false target yet, link its last test to the earlier false edges.
                    uint32_t other = bb_end;
                    if (edges != 0u)
                    {
                        if (is_while || (edges & 1u) != 0u)
                        {
                            wf_sink_test_edges(ssa, edges, bb_body, bb_end);
                        }
                        else
                        {
                            other = edges >> 1;
                        }
                    }
                    uint32_t others = 0u;
                    if (BUSTER_UNLIKELY(c_i1 == BUSTER_WF_IR_VAL_NONE))
                    {
                        others = wf_sink_take_ways_cold(sink, bb_body, bb_end, is_while);
                    }
                    else
                    {
                        const uint32_t cbr = wf_b1_emit_cond_br_id(fc, c_i1, bb_body, other);
                        others = wf_sink_edge(cbr, false);
                        if (BUSTER_UNLIKELY(is_while && known != WF_B1_UNKNOWN))
                        {
                            wf_b1_decide_br_cold(fc, cbr, known);
                        }
                    }
                    wf_opt_ssa_set_block(ssa, bb_body);
                    fc->cur_terminated = false;
                    const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                    const uint8_t nbd = braced ? bdepths[p] : 255u;
                    if (braced)
                    {
                        p += 1u;
                    }
                    wf_ctrl_push(&eng->ctrl[csp], is_while ? 3u : 1u, nbd, bb_head, bb_end, 0u, 0u, eng->undo_count);
                    sink->sctrl[csp] = (WfB1SinkCtrl){
                        .bb_head = bb_head,
                        .bb_step = bb_head,
                        .bb_end = bb_end,
                        .others = others,
                        .test_row = test_row,
                        .body_row = ssa->draft_count,
                        .loc_mark = fc->loc_undo_count,
                        .known = (uint8_t)known,
                    };
                    csp += 1u;
                    sink->ctrl_sp = csp;
                    ctrl_st = (csp << 8) | (uint32_t)nbd;
                }
            }
        }
    }
    *out_ctrl_st = ctrl_st;
    return p;
}

static bool wf_b1_const_i128(const WfOptSsaBuilder* ssa, uint32_t id, unsigned __int128* out)
{
    bool ok = false;
    if (id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_I128_MAKE)
    {
        uint64_t lo = 0u;
        uint64_t hi = 0u;
        if (wf_b1_const_int(ssa, ssa->draft_inst[id].op0, &lo) && wf_b1_const_int(ssa, ssa->draft_inst[id].op1, &hi))
        {
            *out = ((unsigned __int128)hi << 64) | (unsigned __int128)lo;
            ok = true;
        }
    }
    return ok;
}

// Closes a 128-bit switch (#6239): validates duplicates over all 128 bits and lowers dispatch from sw->cond_bb
// (dispatch_bb) as 128-bit ICMP/SUB/COND_BR blocks so buster-opt handles arbitrary 128-bit values and ranges.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_close_switch_i128_cold(WfB1SinkCtx* sink, uint32_t sw_idx)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfB1SinkI128Case* const pool = (const WfB1SinkI128Case*)fc->eng->b1_switch_i128_cases;
    const WfB1SinkSwitchRec* const sw = &sink->sws[sw_idx];
    const uint32_t def_bb = sw->default_bb != BUSTER_WF_IR_BB_NONE ? sw->default_bb : sw->bb_end;
    const uint32_t cnt = sw->case_count;
    if (!fc->cur_terminated)
    {
        wf_b1_emit_br(fc, sw->bb_end);
    }
    unsigned __int128 lo[BUSTER_WF_SINK_MAX_CASES];
    unsigned __int128 hi[BUSTER_WF_SINK_MAX_CASES];
    uint32_t order[BUSTER_WF_SINK_MAX_CASES];
    const unsigned __int128 flip = (sw->cond_ty & BUSTER_WF_TY_UNSIGNED) != 0u ? 0u : ((unsigned __int128)1u << 127);
    uint32_t k = 0u;
    for (uint32_t ci = sw->case_head; ci != UINT32_MAX && k < BUSTER_WF_SINK_MAX_CASES; ci = pool[ci].next)
    {
        lo[k] = (unsigned __int128)pool[ci].lo ^ flip;
        hi[k] = (unsigned __int128)pool[ci].hi ^ flip;
        order[k] = ci;
        k += 1u;
    }
    const bool dup = k >= 2u && wf_switch_i128_sort_and_dup(lo, hi, order, k);
    if (dup && wf_checks_on(fc->eng))
    {
        wf_fail_cold(fc->eng, "duplicate case value");
    }
    wf_opt_ssa_set_block(ssa, sw->cond_bb);
    fc->cur_terminated = false;
    unsigned __int128 known_val = 0u;
    if (fc->eng->failed || k == 0u || cnt == 0u)
    {
        wf_b1_emit_br(fc, def_bb);
    }
    else if (wf_b1_const_i128(ssa, sw->cond_id, &known_val))
    {
        const unsigned __int128 key = known_val ^ flip;
        uint32_t target = def_bb;
        for (uint32_t i = 0u; i < k; i += 1u)
        {
            if (lo[i] <= key && key <= hi[i])
            {
                target = pool[order[i]].target_bb;
                break;
            }
        }
        wf_b1_emit_br(fc, target);
    }
    else
    {
        for (uint32_t i = 0u; i < k && wf_b1_ok(fc); i += 1u)
        {
            const WfB1SinkI128Case c = pool[order[i]];
            const unsigned __int128 u_lo = (unsigned __int128)c.lo;
            const unsigned __int128 u_hi = (unsigned __int128)c.hi;
            const unsigned __int128 span = u_hi - u_lo;
            if (span == ~(unsigned __int128)0u)
            {
                wf_b1_emit_br(fc, c.target_bb);
                break;
            }
            const uint32_t next_bb = (i + 1u < k) ? wf_opt_ssa_new_block(ssa) : def_bb;
            if (next_bb == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
                break;
            }
            uint32_t cmp = BUSTER_WF_IR_VAL_NONE;
            if (u_lo == u_hi)
            {
                const uint32_t kv = wf_b1_emit_iconst128_pair_cold(fc, (uint64_t)u_lo, (uint64_t)(u_lo >> 64));
                cmp = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, sw->cond_id, kv);
            }
            else
            {
                uint32_t val_to_cmp = sw->cond_id;
                if (u_lo != 0u)
                {
                    const uint32_t lov = wf_b1_emit_iconst128_pair_cold(fc, (uint64_t)u_lo, (uint64_t)(u_lo >> 64));
                    val_to_cmp = wf_b1_emit_op2(fc, WF_IR_OP_SUB, WF_IR_TY_I128, sw->cond_id, lov);
                }
                const uint32_t spv = wf_b1_emit_iconst128_pair_cold(fc, (uint64_t)span, (uint64_t)(span >> 64));
                cmp = wf_b1_emit_icmp(fc, WF_IR_ICMP_ULE, val_to_cmp, spv);
            }
            wf_b1_emit_cond_br(fc, cmp, c.target_bb, next_bb);
            if (i + 1u < k)
            {
                wf_opt_ssa_set_block(ssa, next_bb);
                fc->cur_terminated = false;
            }
        }
    }
    wf_opt_ssa_set_block(ssa, sw->bb_end);
    fc->cur_terminated = false;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_close_switch_cold(WfB1SinkCtx* sink, uint32_t sw_idx)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfB1SinkSwitchRec* const sw = &sink->sws[sw_idx];
    if (BUSTER_UNLIKELY(sw->is_i128))
    {
        wf_sink_close_switch_i128_cold(sink, sw_idx);
    }
    else
    {
        const uint32_t def_bb = sw->default_bb != BUSTER_WF_IR_BB_NONE ? sw->default_bb : sw->bb_end;
        const uint32_t cnt = sw->case_count;
        if (ssa->switch_case_count + cnt > ssa->switch_case_cap)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case table cap");
        }
        else
        {
            const uint32_t off = ssa->switch_case_count;
            uint32_t k = 0u;
            for (uint32_t ci = sw->case_head; ci != UINT32_MAX; ci = sink->cases[ci].next)
            {
                ssa->switch_cases[off + k].value = sink->cases[ci].val;
                ssa->switch_cases[off + k].target_bb = sink->cases[ci].target_bb;
                ssa->switch_cases[off + k].edge_ord = 0u;
                k += 1u;
            }
            // Sort cases ascending by value (matches Arm 1 canonical IR!).
            for (uint32_t a = 1u; a < k; a += 1u)
            {
                const WfOptSwitchCase key = ssa->switch_cases[off + a];
                uint32_t b = a;
                while (b > 0u && ssa->switch_cases[off + b - 1u].value > key.value)
                {
                    ssa->switch_cases[off + b] = ssa->switch_cases[off + b - 1u];
                    b -= 1u;
                }
                ssa->switch_cases[off + b] = key;
            }
            // Deduplicate identical case values.
            uint32_t uniq = 0u;
            for (uint32_t a = 0u; a < k; a += 1u)
            {
                if (uniq == 0u || ssa->switch_cases[off + a].value != ssa->switch_cases[off + uniq - 1u].value)
                {
                    ssa->switch_cases[off + uniq++] = ssa->switch_cases[off + a];
                }
            }
            if (BUSTER_UNLIKELY(uniq != k) && wf_checks_on(fc->eng))
            {
                wf_fail_cold(fc->eng, "duplicate case value");
            }
            ssa->switch_case_count = off + uniq;
            if (sw->known && sw->cond_id < ssa->draft_count)
            {
                uint32_t target = def_bb;
                for (uint32_t a = 0u; a < uniq; a += 1u)
                {
                    target = ssa->switch_cases[off + a].value == sw->value ? ssa->switch_cases[off + a].target_bb : target;
                }
                ssa->switch_case_count = off;
                ssa->draft_inst[sw->cond_id] =
                    (WfOptInst){ WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[sw->cond_id] = (WfOptInstAux){ wf_ir_aux_pack(target, 0u), 0u, 0u };
            }
            else if (sw->cond_id < ssa->draft_count)
            {
                ssa->draft_inst[sw->cond_id].op1 = def_bb;
                ssa->draft_aux[sw->cond_id].imm_u64 = wf_ir_aux_pack(off, uniq);
            }
            wf_b1_switch_bb(fc, sw->bb_end);
        }
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_close_loop_or_switch_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t csp)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const WfCtrlFrame fr = eng->ctrl[csp];
    const WfB1SinkCtrl sc = sink->sctrl[csp];
    if (fr.kind == 4u)
    {
        if (sc.step_start < sc.step_end)
        {
            wf_b1_switch_bb(fc, sc.bb_step);
            uint32_t sp = sc.step_start;
            wf_forget_step(eng, sp, sc.step_end);
            const WfB1Val v = wf_sink_eval_expr_val(sink, sp, 0x40u, &sp);
            wf_sink_discard(sink, v, sc.step_start, sp);
            wf_expect(eng, sp == sc.step_end, sp);
            if (!fc->cur_terminated)
            {
                wf_b1_emit_br(fc, sc.bb_head);
            }
        }
        else if (!fc->cur_terminated)
        {
            wf_b1_emit_br(fc, sc.bb_head);
        }
        sink->loops -= 1u;
        wf_opt_ssa_set_block(ssa, sc.bb_end);
        fc->cur_terminated = false;
        wf_b1_loc_pop_to(fc, sc.loc_mark);
        wf_bind_pop_to(eng, fr.undo_mark);
        if (BUSTER_UNLIKELY(eng->tag_undo_count != 0u))
        {
            wf_end_for_names_cold(eng, wf_ctrl_tag_mark(&fr), p);
        }
    }
    else if (fr.kind == 6u)
    {
        wf_b1_switch_bb(fc, sc.bb_step);
        p = wf_sink_token(sink, p, WF_TOK_KW_WHILE);
        p = wf_sink_token(sink, p, WF_TOK_LPAREN);
        const uint32_t close = wf_find_rparen_depth(eng->tile->kind, eng->tile->paren_depth, p, body_end, eng->tile->paren_depth[p - 1u]);
        wf_expect(eng, close + 1u < body_end && kinds[close + 1u] == WF_TOK_SEMI, close + 1u);
        wf_expect(eng, p < close, p);
        const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x80040u, &p);
        p = wf_sink_token(sink, p, WF_TOK_RPAREN);
        p += kinds[p] == WF_TOK_SEMI ? 1u : 0u;
        sink->loops -= 1u;
        if (wf_b1_ok(fc))
        {
            wf_sink_test(sink, cv, sc.bb_head, sc.bb_end);
            wf_opt_ssa_set_block(ssa, sc.bb_end);
            fc->cur_terminated = false;
        }
        wf_b1_loc_pop_to(fc, sc.loc_mark);
        wf_bind_pop_to(eng, fr.undo_mark);
    }
    else if (fr.kind == 7u)
    {
        wf_sink_close_switch_cold(sink, sc.sw_idx);
    }
    return p;
}

// Behind the first statement of the `if` whose frame is csp, and with both targets of its branch in place: makes that a jump if the
// condition is known. It is too if the statement is no more than a __builtin_unreachable, since the condition doesn't hold then.
BUSTER_WF_COLD
static void wf_sink_decide_if_cold(WfB1SinkCtx* sink, uint32_t csp)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfOptSsaBuilder* const ssa = fc->ssa;
    const WfB1SinkCtrl at = sink->sctrl[csp];
    const uint32_t body = at.body_row;
    const bool nothing = fc->cur_terminated && fc->no_return_at == body && ssa->draft_count == body + 1u &&
                         ssa->draft_inst[body].op == WF_IR_OP_UNREACHABLE;
    // No branch of the condition leads to the current block, the statement, then.
    for (uint32_t row = at.test_row; row < body && nothing; row += 1u)
    {
        const WfOptInst in = ssa->draft_inst[row];
        if (in.op == WF_IR_OP_COND_BR && (in.op1 == ssa->cur_bb || in.op2 == ssa->cur_bb))
        {
            wf_b1_decide_br_cold(fc, row, in.op1 == ssa->cur_bb ? WF_B1_NEVER : WF_B1_ALWAYS);
        }
    }
    if (!nothing && at.known != WF_B1_UNKNOWN)
    {
        wf_b1_decide_br_cold(fc, (at.others - 1u) >> 1, (WfB1Known)at.known);
    }
}

static inline void wf_sink_decide_if(WfB1SinkCtx* sink, uint32_t csp)
{
    if (BUSTER_UNLIKELY(sink->sctrl[csp].known != WF_B1_UNKNOWN || wf_sink_fc(sink)->no_return_at == sink->sctrl[csp].body_row))
    {
        wf_sink_decide_if_cold(sink, csp);
    }
}

BUSTER_WF_OPT_B1_HOT
static uint64_t wf_sink_close_brace(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st, uint8_t closed_d)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const uint8_t* const bdepths = eng->tile->brace_depth;
    uint32_t csp = ctrl_st >> 8;
    const uint32_t cbase = sink->stmt_ctrl_base != 0u ? sink->stmt_ctrl_base : 1u;
    if (BUSTER_UNLIKELY(eng->tag_undo_count != 0u))
    {
        wf_end_statements_cold(eng, p);
    }

    while (csp > cbase && eng->ctrl[csp - 1u].target_bdepth >= closed_d && wf_b1_ok(fc))
    {
        csp -= 1u;
        sink->ctrl_sp = csp;
        const uint8_t fkind = eng->ctrl[csp].kind;
        if (closed_d != 255u && closed_d != 0u && !(fkind == 1u && kinds[p] == WF_TOK_KW_ELSE))
        {
            wf_expect_block_end(eng, &eng->ctrl[csp], &eng->ctrl[csp - 1u], closed_d, p);
        }
        const uint32_t undo_mark = eng->ctrl[csp].undo_mark;
        const uint32_t loc_mark = sink->sctrl[csp].loc_mark;
        // The body of a `do` has ended, too, so its condition doesn't see what that declares. Only the header of a `for` still counts for its step.
        if (fkind != 4u)
        {
            wf_b1_loc_pop_to(fc, loc_mark);
            wf_bind_pop_to(eng, undo_mark);
        }

        if (fkind == 1u)
        {
            const uint32_t others = sink->sctrl[csp].others;
            if (p < body_end && kinds[p] == WF_TOK_KW_ELSE)
            {
                p += 1u;
                const uint32_t bb_else = wf_opt_ssa_new_block(ssa);
                if (bb_else == BUSTER_WF_IR_BB_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "else bb cap");
                    break;
                }
                wf_sink_target(ssa, others, bb_else);
                wf_sink_decide_if(sink, csp);
                uint32_t bb_end = BUSTER_WF_IR_BB_NONE;
                const bool then_term = fc->cur_terminated;
                if (!then_term)
                {
                    bb_end = wf_opt_ssa_new_block(ssa);
                    if (bb_end == BUSTER_WF_IR_BB_NONE)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "else end bb cap");
                        break;
                    }
                    wf_b1_emit_br(fc, bb_end);
                }
                wf_opt_ssa_set_block(ssa, bb_else);
                fc->cur_terminated = false;
                const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                const uint8_t nbd = braced ? bdepths[p] : 255u;
                if (braced)
                {
                    p += 1u;
                }
                eng->ctrl[csp].kind = 2u;
                eng->ctrl[csp].target_bdepth = nbd;
                eng->ctrl[csp].undo_mark = eng->undo_count;
                sink->sctrl[csp].bb_end = bb_end;
                sink->sctrl[csp].loc_mark = fc->loc_undo_count;
                sink->sctrl[csp].has_else = 1u;
                sink->sctrl[csp].then_term = then_term ? 1u : 0u;
                csp += 1u;
                sink->ctrl_sp = csp;
                break;
            }
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "if end bb cap");
                break;
            }
            wf_sink_target(ssa, others, bb_end);
            wf_sink_decide_if(sink, csp);
            wf_b1_switch_bb(fc, bb_end);
        }
        else if (fkind == 2u)
        {
            if (sink->sctrl[csp].then_term != 0u && fc->cur_terminated)
            {
                fc->cur_terminated = true;
            }
            else
            {
                uint32_t bb_end = sink->sctrl[csp].bb_end;
                if (bb_end == BUSTER_WF_IR_BB_NONE)
                {
                    bb_end = wf_opt_ssa_new_block(ssa);
                }
                if (bb_end != BUSTER_WF_IR_BB_NONE)
                {
                    wf_b1_switch_bb(fc, bb_end);
                }
            }
        }
        else if (fkind == 3u)
        {
            const uint32_t bb_head = sink->sctrl[csp].bb_head;
            const uint32_t bb_end = sink->sctrl[csp].bb_end;
            sink->loops -= 1u;
            if (!fc->cur_terminated)
            {
                wf_b1_emit_br(fc, bb_head);
            }
            wf_opt_ssa_set_block(ssa, bb_end);
            fc->cur_terminated = false;
        }
        else if (fkind == 4u || fkind == 6u || fkind == 7u)
        {
            p = wf_sink_close_loop_or_switch_cold(sink, p, body_end, csp);
            if (BUSTER_UNLIKELY(eng->tag_undo_count != 0u))
            {
                wf_end_statements_cold(eng, p); // the names of the condition behind a `do`
            }
        }
    }
    const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
    const uint32_t new_ctrl_st = (csp << 8) | nbd;
    return ((uint64_t)new_ctrl_st << 32) | (uint64_t)p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint64_t wf_sink_close_single(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st)
{
    return wf_sink_close_brace(sink, p, body_end, ctrl_st, 255u);
}

// ---------------------------------------------------------------------------
// Inline assembly: the empty template, system calls, and the instructions that musl's headers and <cpuid.h> have
// ---------------------------------------------------------------------------

// Reads the `asm` statement in the parentheses from P to END: its template into TMPL, with one space for any white space, and
// its operands into OPS, 16 at most, of which the first *N_OUTS are outputs. Returns how many. *WHOLE says that this is all there is to the
// statement, and that nothing in it is wrong but maybe an operand's expression. What isn't whole is for -O0's lowering to read and refuse.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_asm_read_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t end, char tmpl[512], WfAsmOp* ops, uint32_t* n_outs, bool* whole)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    const uint8_t* const kinds = eng->tok_kind;
    uint8_t raw[512];
    uint32_t q = p + 1u;
    const uint32_t len = wf_unescape_adj_str_cold(eng, &q, end, raw, sizeof(raw) - 1u);
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        const bool space = raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\n' || raw[i] == '\r';
        if (!space || (n != 0u && tmpl[n - 1u] != ' '))
        {
            tmpl[n] = space ? ' ' : (char)raw[i];
            n += 1u;
        }
    }
    n -= n != 0u && tmpl[n - 1u] == ' ' ? 1u : 0u;
    tmpl[n] = 0;
    uint32_t section = 0u;
    uint32_t count = 0u;
    bool open = true; // an operand or a clobber may stand here, and not a comma
    bool clean = kinds[p + 1u] == WF_TOK_STR && len < sizeof(raw) - 1u;
    *n_outs = 0u;
    while (q + 1u < end)
    {
        const bool named = kinds[q] == WF_TOK_LBRACKET;
        if ((section == 1u || section == 2u) && count < 16u && (named || kinds[q] == WF_TOK_STR))
        {
            WfAsmOp* const op = &ops[count];
            clean = clean && open && (!named || (q + 3u < end && kinds[q + 1u] == WF_TOK_IDENT && kinds[q + 2u] == WF_TOK_RBRACKET && kinds[q + 3u] == WF_TOK_STR));
            memset(op, 0, sizeof(*op));
            op->name_id = named ? eng->tok_data[q + 1u] : 0u;
            q += named ? 3u : 0u;
            op->constr[wf_unescape_adj_str_cold(eng, &q, end, (uint8_t*)op->constr, sizeof(op->constr) - 1u)] = 0;
            op->is_out = section == 1u;
            op->is_rw = op->is_out && op->constr[0] == '+';
            clean = clean && kinds[q] == WF_TOK_LPAREN;
            op->expr_s = q + 1u;
            q = wf_b1d_skip_balanced(kinds, q, end, WF_TOK_LPAREN, WF_TOK_RPAREN);
            op->expr_e = q - 1u;
            clean = clean && op->expr_s < op->expr_e;
            count += 1u;
            *n_outs += section == 1u ? 1u : 0u;
            open = false;
        }
        else
        {
            const bool colon = kinds[q] == WF_TOK_COLON;
            const bool comma = kinds[q] == WF_TOK_COMMA && !open && section != 0u;
            const bool clobber = kinds[q] == WF_TOK_STR && open && section == 3u;
            const bool more = q + 2u < end && kinds[q + 1u] != WF_TOK_COLON; // after a comma
            clean = clean && ((colon && section < 3u) || (comma && more) || clobber);
            section += colon ? 1u : 0u;
            open = colon || comma;
            q += 1u;
        }
    }
    if (count != 0u)
    {
        wf_declare_operand(eng, ops[0].expr_s, ops[count - 1u].expr_e); // they are evaluated in an order of their own
    }
    *whole = clean;
    return count;
}

// The registers that a system call has its fourth to sixth argument in. No constraint names them, so a program binds a variable to one.
#define BUSTER_WF_SINK_BOUND_FIRST 4u

// Reads the assembler name of a local's declarator, whose keyword is at *P_IO. Returns which argument of a system call is in the register of
// that name, and moves *P_IO past it, or 0 for any other name. The variable is like any other for all but an operand of a statement.
BUSTER_WF_OPT_B1_COLD_OZ
static uint8_t wf_sink_read_register_cold(WfB1FnCtx* fc, uint32_t* p_io, uint32_t end)
{
    static const char names[3][4] = { "r10", "r8", "r9" };
    const uint8_t* const kinds = fc->eng->tok_kind;
    uint32_t p = *p_io;
    uint8_t name[8] = { 0u };
    uint32_t arg = 0u;
    if (p + 3u < end && kinds[p + 1u] == WF_TOK_LPAREN && kinds[p + 2u] == WF_TOK_STR)
    {
        p += 2u;
        name[wf_unescape_adj_str_cold(fc->eng, &p, end, name, sizeof(name) - 1u)] = 0u;
        for (uint32_t k = 0u; k < 3u; k += 1u)
        {
            arg = strcmp((const char*)name, names[k]) == 0 ? BUSTER_WF_SINK_BOUND_FIRST + k : arg;
        }
    }
    const bool ends = p + 1u < end && kinds[p] == WF_TOK_RPAREN && kinds[p + 1u] != WF_TOK_KW_ATTRIBUTE && kinds[p + 1u] != WF_TOK_KW_ASM;
    *p_io = arg != 0u && ends ? p + 1u : *p_io;
    return ends ? (uint8_t)arg : 0u;
}

// OP's expression, unread when it is an object.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_asm_expr_cold(WfB1SinkCtx* sink, const WfAsmOp* op)
{
    const uint32_t limit = sink->body_limit;
    sink->body_limit = op->expr_e;
    uint32_t end_p = op->expr_s;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfHiddenRows hidden = wf_hide_names(fc->eng, end_p);
    const WfB1Val v = wf_sink_eval_expr_val(sink, op->expr_s, 0x40u, &end_p);
    wf_show_names(fc->eng, hidden);
    sink->body_limit = limit;
    if (end_p != op->expr_e && wf_b1_ok(fc) && !fc->eng->failed)
    {
        wf_expect(fc->eng, false, end_p);
    }
    return v;
}

// Whether a register holds a value of V's type for an empty template, and that type without a bit-field's or _Atomic's mark.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_scalar_cold(const WfB1FnCtx* fc, WfB1Val v, uint32_t* ty)
{
    *ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v.wf_ty));
    return (*ty & BUSTER_WF_TY_ARRAY) == 0u && !wf_b1_wfty_is_agg_val(fc->eng, *ty);
}

// V as a register gives it to an object of type TY: an integer or pointer is truncated or zero-extended, whatever its sign.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_asm_moved_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t ty)
{
    uint32_t id = wf_b1_materialize_rval(fc, v);
    if (wf_b1_ok(fc))
    {
        const uint8_t to = wf_b1_ir_ty_from_wfty(fc->eng, ty);
        uint8_t from = wf_opt_ssa_val_ty(fc->ssa, id);
        if (from != to && (from == WF_IR_TY_I128 || from == WF_IR_TY_PTR))
        {
            id = wf_b1_emit_op1(fc, from == WF_IR_TY_PTR ? WF_IR_OP_PTRTOINT : WF_IR_OP_TRUNC, WF_IR_TY_I64, id);
            from = WF_IR_TY_I64;
        }
        if (from != to)
        {
            const uint8_t wide = to == WF_IR_TY_PTR ? WF_IR_TY_I64 : to;
            const uint32_t bits = wf_ir_type_bits(wide);
            id = wf_ir_type_bits(from) != bits ? wf_b1_emit_op1(fc, wf_ir_type_bits(from) < bits ? WF_IR_OP_ZEXT : WF_IR_OP_TRUNC, wide, id) : id;
            id = to == WF_IR_TY_PTR ? wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, to, id) : id;
        }
    }
    return wf_b1_make_rval(id, ty, 0u);
}

// The address that says what the statement has of V: the object's, or the value itself.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_asm_keep_cold(WfB1FnCtx* fc, WfB1Val v, bool in_memory)
{
    const uint8_t kind = wf_b1_v_kind(v);
    const bool in_ssa = kind == WF_B1_V_VAR && fc->ssa->vars[wf_b1_v_id(v)].is_stack_homed == 0u;
    const bool object = !in_ssa && (kind == WF_B1_V_VAR || kind == WF_B1_V_ADDR || kind == WF_B1_V_SYM || kind == WF_B1_V_FN_SYM);
    uint32_t ty = 0u;
    uint32_t at = BUSTER_WF_IR_VAL_NONE;
    if (object && (in_memory || !wf_sink_asm_scalar_cold(fc, v, &ty)))
    {
        at = wf_b1_addr_of(fc, v);
    }
    else if (wf_sink_asm_scalar_cold(fc, v, &ty))
    {
        at = wf_b1_materialize_rval(fc, v);
        uint8_t ir_ty = wf_b1_ok(fc) ? wf_opt_ssa_val_ty(fc->ssa, at) : WF_IR_TY_VOID;
        if (wf_ir_type_is_vec(ir_ty))
        {
            const WfB1VecTy t = wf_b1_vec_ty(fc, wf_ty_strip_bitfield(v.wf_ty));
            at = wf_b1_vec_address(fc, &t, wf_b1_make_rval(at, v.wf_ty, 0u));
            ir_ty = WF_IR_TY_PTR;
        }
        if (ir_ty == WF_IR_TY_F32 || ir_ty == WF_IR_TY_F64)
        {
            at = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, ir_ty == WF_IR_TY_F32 ? WF_IR_TY_I32 : WF_IR_TY_I64, at);
        }
        at = ir_ty == WF_IR_TY_F80 ? BUSTER_WF_IR_VAL_NONE : at;
        if (at != BUSTER_WF_IR_VAL_NONE && ir_ty != WF_IR_TY_PTR)
        {
            at = wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, wf_b1_make_rval(at, 0u, 0u), wf_ty_ptr(wf_ty_void(), 0u)));
        }
    }
    if (at != BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
    {
        wf_b1_emit_x86_sys(fc, WF_X86_KEEP, at);
    }
}

// The empty template (#5856), as -O0's lowering takes it: the outputs' objects, then the inputs, each once and in order, then
// the stores, so that crossed ties read both objects first. An output without a tie keeps its value, one of those that C leaves
// open. The optimizer may not look through the statement: it has every input, and everything that memory holds.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_empty_asm_cold(WfB1SinkCtx* sink, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEmptyAsmOp c[16];
    WfB1Val v[16];
    WfB1Val stored[16];
    uint32_t ty[16] = { 0u };
    bool has[16] = { false };
    bool read = true;
    for (uint32_t i = 0u; i < n_ops; i += 1u)
    {
        c[i] = (WfEmptyAsmOp){ .tie = BUSTER_WF_ASM_NO_TIE };
        read = read && wf_empty_asm_constraint_cold(fc->eng, ops, n_outs, &ops[i], &c[i]);
    }
    for (uint32_t i = n_outs; i < n_ops && read; i += 1u)
    {
        // `"=a"(x) : "a"(y)` ties by the register that both name.
        for (uint32_t k = 0u; k < n_outs && c[i].tie == BUSTER_WF_ASM_NO_TIE; k += 1u)
        {
            c[i].tie = c[i].fixed != 0 && c[k].fixed == c[i].fixed ? k : BUSTER_WF_ASM_NO_TIE;
        }
    }
    if (!read)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an operand of an empty template");
    }
    for (uint32_t i = 0u; i < n_outs && wf_b1_ok(fc); i += 1u)
    {
        v[i] = wf_sink_asm_expr_cold(sink, &ops[i]);
        const bool scalar = wf_sink_asm_scalar_cold(fc, v[i], &ty[i]);
        if (ops[i].is_rw && scalar && c[i].set != BUSTER_WF_ASM_SET_MEM)
        {
            stored[i] = wf_sink_asm_moved_cold(fc, v[i], ty[i]);
            has[i] = true;
        }
    }
    for (uint32_t i = n_outs; i < n_ops && wf_b1_ok(fc); i += 1u)
    {
        const uint32_t k = c[i].tie;
        const bool constant = k == BUSTER_WF_ASM_NO_TIE && c[i].set == BUSTER_WF_ASM_SET_IMM;
        v[i] = constant ? wf_b1_v_none() : wf_sink_asm_expr_cold(sink, &ops[i]);
        if (k != BUSTER_WF_ASM_NO_TIE && c[k].set != BUSTER_WF_ASM_SET_MEM && wf_b1_ok(fc))
        {
            uint32_t from = 0u;
            const bool scalar = wf_sink_asm_scalar_cold(fc, v[k], &ty[k]);
            if (scalar)
            {
                stored[k] = wf_sink_asm_moved_cold(fc, v[i], ty[k]);
            }
            else if (!wf_sink_asm_scalar_cold(fc, v[i], &from))
            {
                const uint32_t size = wf_type_byte_size(fc->eng, ty[k]);
                const uint32_t copy = wf_opt_ssa_emit_stack(fc->ssa, size, 16u);
                stored[k] = wf_b1_v_make_addr(WF_B1_V_ADDR, copy, 0, ty[k], 0u, 0u);
                (void)wf_b1_store_to_lval(fc, stored[k], v[i]);
            }
            v[i] = stored[k];
            has[k] = true;
        }
        else if (!constant && wf_b1_ok(fc) && c[i].set != BUSTER_WF_ASM_SET_MEM && wf_sink_asm_scalar_cold(fc, v[i], &ty[i]))
        {
            v[i] = wf_sink_asm_moved_cold(fc, v[i], ty[i]); // read here, in the operands' order
        }
    }
    (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                             BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    for (uint32_t i = 0u; i < n_ops && wf_b1_ok(fc); i += 1u)
    {
        // What the statement has: an output's value going in, an output that may be in memory, and every input.
        const bool in_memory = i < n_outs ? !has[i] && (c[i].set & BUSTER_WF_ASM_SET_MEM) != 0u
                                          : c[i].tie == BUSTER_WF_ASM_NO_TIE && c[i].set == BUSTER_WF_ASM_SET_MEM;
        if (in_memory || (i < n_outs ? has[i] : wf_b1_v_kind(v[i]) != WF_B1_V_NONE))
        {
            wf_sink_asm_keep_cold(fc, i < n_outs && has[i] ? stored[i] : v[i], in_memory);
        }
    }
    for (uint32_t i = 0u; i < n_outs && wf_b1_ok(fc); i += 1u)
    {
        if (has[i])
        {
            (void)wf_b1_store_to_lval(fc, v[i], stored[i]);
        }
    }
}

// cpuid, whose outputs are eax to edx in order, or xgetbv, with eax and edx. -O0's lowering has checked their operands.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_asked_asm_cold(WfB1SinkCtx* sink, uint32_t insn, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val v[8];
    const uint32_t word = wf_ty_scalar(2u, true);
    const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0u);
    uint32_t in[2] = { zero, zero }; // cpuid's leaf, in eax, and subleaf, in ecx; or xgetbv's register, in ecx
    uint32_t given = 0u;
    for (uint32_t i = 0u; i < n_ops && wf_b1_ok(fc); i += 1u)
    {
        v[i] = wf_sink_asm_expr_cold(sink, &ops[i]);
        if (i >= n_outs || ops[i].is_rw)
        {
            // A subleaf that is an in-out comes before the leaf's input in the operands.
            const bool second = given != 0u || (i < n_outs && i == 2u);
            in[second ? 1u : 0u] = wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, v[i], word));
            given += second ? 0u : 1u;
        }
    }
    const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 16u, 16u);
    (void)wf_b1_emit_store(fc, 0u, block, in[0], 0u, wf_ir_meta_pack(4u, 0u));
    if (insn == WF_X86_CPUID)
    {
        (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 8), in[1], 0u, wf_ir_meta_pack(4u, 0u));
    }
    wf_b1_emit_x86_sys(fc, insn, block);
    for (uint32_t i = 0u; i < n_outs && wf_b1_ok(fc); i += 1u)
    {
        const uint32_t r = wf_b1_emit_load(fc, WF_IR_TY_I32, 0u, wf_b1_emit_ptradd_const(fc, block, 4 * (int64_t)i), 0u, wf_ir_meta_pack(4u, 0u));
        (void)wf_b1_store_to_lval(fc, v[i], wf_b1_make_rval(r, word, 0u));
    }
}

// Whether V, an operand in a general register, is an integer or pointer of up to 8 bytes, as -O0's lowering wants them.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_word_cold(WfB1Val v)
{
    return wf_asm_type_class(wf_ty_strip_bitfield(v.wf_ty)) <= 3u;
}

// `syscall`, in the one form that -O0's lowering takes too (wf_asm_syscall_shape_cold): the output "=a" or none, then the number and up to six
// arguments, each in the register that the kernel reads it from. The output's object is evaluated first, then each input once and in order.
// What a call writes is unknown, so SYSCALL counts as a write to all memory, with "memory" among the clobbers or not. False if the operands are others.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_syscall_cold(WfB1SinkCtx* sink, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops)
{
    static const char constraints[BUSTER_WF_IR_SYSCALL_ARGS] = { 'a', 'D', 'S', 'd', 'r', 'r', 'r' };
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t count = n_ops - n_outs;
    uint32_t words[BUSTER_WF_IR_SYSCALL_ARGS];
    WfB1Val to = wf_b1_v_none();
    bool fits = count != 0u && count <= BUSTER_WF_IR_SYSCALL_ARGS && (n_outs == 0u || (n_outs == 1u && strcmp(ops[0].constr, "=a") == 0));
    if (fits && n_outs != 0u)
    {
        to = wf_sink_asm_expr_cold(sink, &ops[0]);
        fits = wf_sink_asm_word_cold(to);
    }
    for (uint32_t i = 0u; i < count && fits && wf_b1_ok(fc); i += 1u)
    {
        const WfAsmOp* const op = &ops[n_outs + i];
        const WfB1Val v = wf_sink_asm_expr_cold(sink, op);
        fits = op->constr[0] == constraints[i] && op->constr[1] == 0 && wf_sink_asm_word_cold(v);
        if (fits && i >= BUSTER_WF_SINK_BOUND_FIRST)
        {
            bool bound = false;
            for (uint32_t k = 0u; k < fc->bound_count; k += 1u)
            {
                bound = bound || (fc->bound_arg[k] == i && fc->bound_var[k] == wf_b1_v_id(v));
            }
            fits = bound && op->expr_s + 1u == op->expr_e && wf_b1_v_kind(v) == WF_B1_V_VAR;
        }
        words[i] = fits ? wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, v, wf_ty_scalar(3u, true))) : BUSTER_WF_IR_VAL_NONE;
    }
    if (fits && wf_b1_ok(fc))
    {
        const uint32_t result = wf_b1_emit_syscall(fc, words, count);
        if (n_outs != 0u && wf_b1_ok(fc))
        {
            const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(to.wf_ty));
            (void)wf_b1_store_to_lval(fc, to, wf_sink_asm_moved_cold(fc, wf_b1_make_rval(result, wf_ty_scalar(3u, true), 0u), ty));
        }
    }
    return fits;
}

// `mov %%fs:0, OUT`: the thread's pointer. A `volatile` one is read even if nobody wants the value, and nothing moves across it.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_thread_pointer_cold(WfB1SinkCtx* sink, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, bool is_volatile)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    bool fits = n_outs == 1u && n_ops == 1u && strcmp(ops[0].constr, "=r") == 0;
    if (fits)
    {
        const WfB1Val to = wf_sink_asm_expr_cold(sink, &ops[0]);
        fits = wf_asm_type_class(wf_ty_strip_bitfield(to.wf_ty)) == 3u;
        const uint16_t flags = is_volatile ? BUSTER_WF_IR_F_VOLATILE : 0u;
        const uint32_t v = fits ? wf_b1_emit_checked(fc, WF_IR_OP_X86_NUL, WF_IR_TY_I64, flags, none, none, none, WF_X86_FS0, 0u, 0u) : none;
        if (fits && wf_b1_ok(fc))
        {
            const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(to.wf_ty));
            (void)wf_b1_store_to_lval(fc, to, wf_sink_asm_moved_cold(fc, wf_b1_make_rval(v, wf_ty_scalar(3u, true), 0u), ty));
        }
    }
    return fits;
}

// The other templates of musl's (arch/x86_64 and src/math/x86_64), by the operands that -O0's lowering takes them with: constraints with a
// space between, and the class of each operand's type (wf_asm_type_class), or WORDS for one of 2 and 3 that all have.
enum WfSinkAsm
{
    WF_SINK_ASM_CAS,
    WF_SINK_ASM_UPDATE,  // WHAT is an enum WfOptRmw. Its result goes to the first of two outputs, or nowhere
    WF_SINK_ASM_STEP,    // the same by 1
    WF_SINK_ASM_STORE,
    WF_SINK_ASM_BARE,    // WHAT is an enum WfOptX86, as in the next ones
    WF_SINK_ASM_VALUE,   // of an input, for the output
    WF_SINK_ASM_FIRST,   // the leading zeros of 64 bits
    WF_SINK_ASM_ONES,    // every bit of a floating output
    WF_SINK_ASM_HALVE,   // one, as a number, shifted by one
    WF_SINK_ASM_AND,     // two of them
};

typedef struct WfSinkAsmForm WfSinkAsmForm;
struct WfSinkAsmForm
{
    const char* tmpl;
    const char* operands;
    uint8_t outs;
    uint8_t how; // enum WfSinkAsm
    uint8_t what;
    uint8_t cls[2]; // the first operand's and the others'
};

#define BUSTER_WF_SINK_WORDS 7u

static const WfSinkAsmForm wf_sink_asm_forms[] = {
    { "lock ; cmpxchg %3, %1", "=a =m a r", 2u, WF_SINK_ASM_CAS, 0u, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "xchg %0, %1", "=r =m 0", 2u, WF_SINK_ASM_UPDATE, WF_IR_RMW_XCHG, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "lock ; xadd %0, %1", "=r =m 0", 2u, WF_SINK_ASM_UPDATE, WF_IR_RMW_ADD, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "lock ; and %1, %0", "=m r", 1u, WF_SINK_ASM_UPDATE, WF_IR_RMW_AND, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "lock ; or %1, %0", "=m r", 1u, WF_SINK_ASM_UPDATE, WF_IR_RMW_OR, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "lock ; incl %0", "=m m", 1u, WF_SINK_ASM_STEP, WF_IR_RMW_ADD, { 2u, 2u } },
    { "lock ; decl %0", "=m m", 1u, WF_SINK_ASM_STEP, WF_IR_RMW_SUB, { 2u, 2u } },
    { "lock ; incq %0", "=m m", 1u, WF_SINK_ASM_STEP, WF_IR_RMW_ADD, { 3u, 3u } },
    { "lock ; decq %0", "=m m", 1u, WF_SINK_ASM_STEP, WF_IR_RMW_SUB, { 3u, 3u } },
    { "mov %1, %0 ; lock ; orl $0,(%%rsp)", "=m r", 1u, WF_SINK_ASM_STORE, 0u, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "pause", "", 0u, WF_SINK_ASM_BARE, WF_X86_PAUSE, { 0u, 0u } },
    { "hlt", "", 0u, WF_SINK_ASM_BARE, WF_X86_HLT, { 0u, 0u } },
    { "bsf %1,%0", "=r r", 1u, WF_SINK_ASM_VALUE, WF_X86_BSF, { BUSTER_WF_SINK_WORDS, BUSTER_WF_SINK_WORDS } },
    { "bsr %1,%0", "=r r", 1u, WF_SINK_ASM_VALUE, WF_X86_BSR, { 3u, 3u } },
    { "bsr %1,%0 ; xor $63,%0", "=r r", 1u, WF_SINK_ASM_FIRST, WF_X86_BSR, { 3u, 3u } },
    { "sqrtsd %1, %0", "=x x", 1u, WF_SINK_ASM_VALUE, WF_X86_SQRT, { BUSTER_WF_ASM_F64, BUSTER_WF_ASM_F64 } },
    { "sqrtss %1, %0", "=x x", 1u, WF_SINK_ASM_VALUE, WF_X86_SQRT, { BUSTER_WF_ASM_F32, BUSTER_WF_ASM_F32 } },
    { "cvtsd2si %1, %0", "=r x", 1u, WF_SINK_ASM_VALUE, WF_X86_CVTSD2SI, { 3u, BUSTER_WF_ASM_F64 } },
    { "cvtss2si %1, %0", "=r x", 1u, WF_SINK_ASM_VALUE, WF_X86_CVTSS2SI, { 3u, BUSTER_WF_ASM_F32 } },
    { "pcmpeqd %0, %0", "=x", 1u, WF_SINK_ASM_ONES, 0u, { BUSTER_WF_ASM_F64, BUSTER_WF_ASM_F64 } },
    { "pcmpeqd %0, %0", "=x", 1u, WF_SINK_ASM_ONES, 0u, { BUSTER_WF_ASM_F32, BUSTER_WF_ASM_F32 } },
    { "psrlq $1, %0", "+x", 1u, WF_SINK_ASM_HALVE, WF_VEC_PSRLQ, { BUSTER_WF_ASM_F64, BUSTER_WF_ASM_F64 } },
    { "psrld $1, %0", "+x", 1u, WF_SINK_ASM_HALVE, WF_VEC_PSRLD, { BUSTER_WF_ASM_F32, BUSTER_WF_ASM_F32 } },
    { "andps %1, %0", "+x x", 1u, WF_SINK_ASM_AND, WF_VEC_PAND, { BUSTER_WF_ASM_F64, BUSTER_WF_ASM_F64 } },
    { "andps %1, %0", "+x x", 1u, WF_SINK_ASM_AND, WF_VEC_PAND, { BUSTER_WF_ASM_F32, BUSTER_WF_ASM_F32 } },
};

// Whether the N operands V have the types that FORM asks for. A word is an int, a long, a pointer or their like, and all of a statement are
// of one size, *CLS.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_types_cold(const WfSinkAsmForm* form, const WfB1Val* v, uint32_t n, uint32_t* cls)
{
    bool fits = true;
    *cls = n != 0u ? wf_asm_type_class(wf_ty_strip_bitfield(v[0].wf_ty)) : 0u;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        const uint32_t c = wf_asm_type_class(wf_ty_strip_bitfield(v[i].wf_ty));
        const uint32_t want = form->cls[i != 0u ? 1u : 0u];
        fits = fits && (want == BUSTER_WF_SINK_WORDS ? c == *cls && (c == 2u || c == 3u) : c == want);
    }
    return fits;
}

// The address of V, an operand in memory; NONE for one that isn't there, as a variable that only the function's values have, or a bit-field.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_asm_address_cold(WfB1FnCtx* fc, WfB1Val v)
{
    const uint8_t kind = wf_b1_v_kind(v);
    const bool there = kind == WF_B1_V_ADDR || kind == WF_B1_V_SYM || (kind == WF_B1_V_VAR && fc->ssa->vars[wf_b1_v_id(v)].is_stack_homed != 0u);
    return there && !wf_ty_is_bitfield(v.wf_ty) ? wf_b1_addr_of(fc, v) : BUSTER_WF_IR_VAL_NONE;
}

#include <buster/compiler/opt/b1_asm.c>

// The statement with template TMPL and operands OPS, if it is one of wf_sink_asm_forms. The outputs' objects are evaluated first, then the
// inputs, each once and in order.
//   - The locked ones, xchg and the store with a lock behind it are the IR's atomic operations, all sequentially consistent, which is what a
//     lock is to the processor. To the optimizer they are a barrier for memory, whether "memory" is among the clobbers or not.
//   - pause and hlt are a barrier, too. The rest are values, which go if nobody reads them. So a volatile one of those isn't taken.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_asm_form_cold(WfB1SinkCtx* sink, const char* tmpl, const WfAsmOp* ops, uint32_t n_outs, uint32_t n_ops, bool is_volatile)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t count = sizeof(wf_sink_asm_forms) / sizeof(wf_sink_asm_forms[0]);
    WfB1Val v[4] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
    uint32_t in[4] = { none, none, none, none };
    uint32_t k = 0u;
    uint32_t cls = 0u;
    while (k < count && !(strcmp(tmpl, wf_sink_asm_forms[k].tmpl) == 0 && wf_asm_shape_cold(ops, n_outs, n_ops, wf_sink_asm_forms[k].outs, wf_sink_asm_forms[k].operands)))
    {
        k += 1u;
    }
    bool fits = k < count && (!is_volatile || wf_sink_asm_forms[k].how <= WF_SINK_ASM_BARE);
    for (uint32_t i = 0u; i < n_ops && fits && wf_b1_ok(fc); i += 1u)
    {
        v[i] = wf_sink_asm_expr_cold(sink, &ops[i]);
        const bool reads = ops[i].is_rw || (i >= n_outs && ops[i].constr[0] != 'm');
        in[i] = reads ? wf_b1_materialize_rval(fc, v[i]) : none;
    }
    // Two rows have one template, for a float and for a double.
    k += fits && k + 1u < count && strcmp(wf_sink_asm_forms[k + 1u].tmpl, tmpl) == 0 && !wf_sink_asm_types_cold(&wf_sink_asm_forms[k], v, n_ops, &cls) ? 1u : 0u;
    const WfSinkAsmForm* const form = &wf_sink_asm_forms[fits ? k : 0u];
    fits = fits && wf_b1_ok(fc) && wf_sink_asm_types_cold(form, v, n_ops, &cls);
    const uint8_t word = cls == 2u ? WF_IR_TY_I32 : WF_IR_TY_I64;
    const uint32_t word_ty = wf_ty_scalar(cls == 2u ? 2u : 3u, true);
    const uint16_t seq_cst = wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
    const uint32_t meta = wf_ir_meta_pack(cls == 2u ? 4u : 8u, 0u);
    const bool atomic = form->how <= WF_SINK_ASM_STORE;
    const uint32_t at = fits && atomic ? wf_sink_asm_address_cold(fc, v[form->outs - 1u]) : none;
    fits = fits && (!atomic || at != none);
    for (uint32_t i = 0u; i < n_ops && fits && atomic; i += 1u)
    {
        in[i] = in[i] != none ? wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, wf_b1_make_rval(in[i], v[i].wf_ty, 0u), word_ty)) : none;
    }
    uint32_t result = none;
    uint32_t result_ty = word_ty;
    if (fits && form->how == WF_SINK_ASM_CAS)
    {
        result = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_CAS, word, seq_cst, at, in[2], in[3], 0u, 0u, meta);
    }
    else if (fits && (form->how == WF_SINK_ASM_UPDATE || form->how == WF_SINK_ASM_STEP))
    {
        const uint32_t by = form->how == WF_SINK_ASM_STEP ? wf_b1_emit_iconst(fc, word, 1u) : in[n_ops - 1u];
        const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, word, seq_cst, at, by, none, wf_ir_aux_pack(form->what, 0u), 0u, meta);
        result = form->outs == 2u ? old : none;
    }
    else if (fits && form->how == WF_SINK_ASM_STORE)
    {
        (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, seq_cst, at, in[1], none, 0u, 0u, meta);
    }
    else if (fits && form->how == WF_SINK_ASM_BARE)
    {
        (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE, none, none, none, form->what, 0u, 0u);
    }
    else if (fits)
    {
        // An integer's operand has its output's size, and a cvt's output 8 bytes.
        const bool real = form->cls[0] == BUSTER_WF_ASM_F32 || form->cls[0] == BUSTER_WF_ASM_F64;
        const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v[0].wf_ty));
        const uint8_t to = real ? wf_b1_ir_ty_from_wfty(fc->eng, ty) : word;
        result_ty = real ? ty : word_ty;
        if (form->how == WF_SINK_ASM_VALUE || form->how == WF_SINK_ASM_FIRST)
        {
            const bool of_word = form->what == WF_X86_BSF || form->what == WF_X86_BSR;
            const uint32_t from = of_word ? wf_b1_materialize_rval(fc, wf_sink_asm_moved_cold(fc, wf_b1_make_rval(in[1], v[1].wf_ty, 0u), word_ty)) : in[1];
            result = wf_b1_emit_checked(fc, WF_IR_OP_X86_UN, to, 0u, from, none, none, wf_ir_aux_pack(form->what, 0u), 0u, 0u);
            result = form->how == WF_SINK_ASM_FIRST ? wf_b1_emit_op2(fc, WF_IR_OP_XOR, word, result, wf_b1_emit_iconst(fc, word, 63u)) : result;
        }
        else
        {
            // musl's fabs makes its mask of these: every bit, then all but the sign, which is one constant.
            const uint32_t from = form->how == WF_SINK_ASM_ONES ? none : in[0];
            const bool constant = from < fc->ssa->draft_count && fc->ssa->draft_inst[from].op == WF_IR_OP_FCONST;
            const uint64_t ones = to == WF_IR_TY_F32 ? UINT32_MAX : UINT64_MAX;
            if (form->how == WF_SINK_ASM_ONES || (form->how == WF_SINK_ASM_HALVE && constant))
            {
                result = wf_b1_emit_imm(fc, WF_IR_OP_FCONST, to, constant ? (fc->ssa->draft_aux[from].imm_u64 & ones) >> 1 : ones);
            }
            else
            {
                const uint32_t a = wf_b1_vec1(fc, WF_VEC_FROM_FP, 0u, WF_IR_TY_V128, from);
                const uint32_t b = form->how == WF_SINK_ASM_HALVE ? wf_b1_vec_const(fc, 1u, 0u) : wf_b1_vec1(fc, WF_VEC_FROM_FP, 0u, WF_IR_TY_V128, in[1]);
                result = wf_b1_vec1(fc, WF_VEC_TO_FP, 0u, to, wf_b1_vec2(fc, form->what, a, b));
            }
        }
    }
    if (result != none && wf_b1_ok(fc))
    {
        const uint32_t ty = wf_ty_strip_atomic(wf_ty_strip_bitfield(v[0].wf_ty));
        const WfB1Val made = wf_b1_make_rval(result, result_ty, 0u);
        (void)wf_b1_store_to_lval(fc, v[0], result_ty == ty ? made : wf_sink_asm_moved_cold(fc, made, ty));
    }
    return fits;
}

// The `asm` statement whose keyword is before P. Returns the place after it.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_asm_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    WfAsmOp ops[16];
    char tmpl[512];
    uint32_t n_outs = 0u;
    bool whole = true;
    bool is_volatile = false;
    bool is_goto = false;
    while (kinds[p] == WF_TOK_KW_VOLATILE || kinds[p] == WF_TOK_KW_INLINE || kinds[p] == WF_TOK_KW_GOTO)
    {
        is_volatile = is_volatile || kinds[p] == WF_TOK_KW_VOLATILE;
        is_goto = is_goto || kinds[p] == WF_TOK_KW_GOTO;
        p += 1u;
    }
    if (kinds[p] != WF_TOK_LPAREN)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an asm without its parentheses");
    }
    const uint32_t end = wf_b1d_skip_balanced(kinds, p, body_end, WF_TOK_LPAREN, WF_TOK_RPAREN);
    const uint32_t n_ops = wf_sink_asm_read_cold(sink, p, end, tmpl, ops, &n_outs, &whole);
    whole = whole && !is_goto && end < body_end && kinds[end] == WF_TOK_SEMI;
    const bool cpuid = strcmp(tmpl, "cpuid") == 0 || strcmp(tmpl, "xchg{q|} {%%|}rbx,%q1 cpuid xchg{q|} {%%|}rbx,%q1") == 0 ||
                       strcmp(tmpl, "xchgq %%rbx,%q1 cpuid xchgq %%rbx,%q1") == 0;
    // These check their operands. The others only look for the forms that they know.
    bool done = whole && strcmp(tmpl, "syscall") == 0 && wf_sink_syscall_cold(sink, ops, n_outs, n_ops);
    done = done || (whole && strcmp(tmpl, "mov %%fs:0,%0") == 0 && wf_sink_thread_pointer_cold(sink, ops, n_outs, n_ops, is_volatile));
    done = done || (whole && tmpl[0] != 0 && !cpuid && wf_sink_asm_form_cold(sink, tmpl, ops, n_outs, n_ops, is_volatile));
    done = done || (whole && tmpl[0] != 0 && !cpuid && wf_sink_ext_asm_cold(sink, p, end, ops, n_outs, n_ops, is_volatile));
    fc->unread = fc->unread || !done;
    if (done)
    {
        // All of it is read and lowered.
    }
    else if (tmpl[0] == 0)
    {
        wf_sink_empty_asm_cold(sink, ops, n_outs, n_ops);
    }
    else if (cpuid || strcmp(tmpl, "xgetbv") == 0)
    {
        wf_sink_asked_asm_cold(sink, cpuid ? WF_X86_CPUID : WF_X86_XGETBV, ops, n_outs, n_ops);
    }
    else
    {
        wf_b1_refuse_text(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "inline assembly,", tmpl);
    }
    const bool ends = end < body_end && kinds[end] == WF_TOK_SEMI;
    if (!ends)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an asm without a ';'");
    }
    return ends ? end + 1u : end;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint64_t wf_sink_stmt_other(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint8_t* const bdepths = eng->tile->brace_depth;
    const uint8_t k = kinds[p];
    uint32_t csp = ctrl_st >> 8;
    const uint32_t cbase = sink->stmt_ctrl_base != 0u ? sink->stmt_ctrl_base : 1u;
    bool finished_stmt = false;

    if (k == WF_TOK_KW_CASE || k == WF_TOK_KW_DEFAULT)
    {
        uint32_t sw_ci = UINT32_MAX;
        bool in_loop_above_sw = false;
        for (uint32_t i = csp; i > cbase; i -= 1u)
        {
            const uint8_t ck = eng->ctrl[i - 1u].kind;
            if (ck == 7u)
            {
                sw_ci = i - 1u;
                break;
            }
            if (ck == 3u || ck == 4u || ck == 6u)
            {
                in_loop_above_sw = true;
            }
        }
        if (in_loop_above_sw)
        {
            ssa->has_goto = true;
        }
        p += 1u;
        __int128 cval128 = 0;
        __int128 clast128 = 0;
        if (k == WF_TOK_KW_CASE)
        {
            // The value ends at the label's `:`, which only its reader can tell from one of a `?:` in it (#6079).
            const WfConst cv = wf_const_int_cold(eng, p, body_end, WF_CONTEXT_CASE, &p);
            cval128 = wf_const_is_integer(&cv) ? cv.integer : 0;
            clast128 = cval128;
            const bool range = kinds[p] == WF_TOK_DOT;
            if (range && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
            {
                // GNU C's `case 1 ... 4:`, one case for each value; an empty range has none.
                const uint32_t last = p + 3u;
                const WfConst chv = wf_const_int_cold(eng, last, body_end, WF_CONTEXT_CASE, &p);
                clast128 = wf_const_is_integer(&chv) ? chv.integer : 0;
                if (p == last && wf_checks_on(eng))
                {
                    wf_fail_cold(eng, "case range has no upper bound");
                }
            }
            else if (range && wf_checks_on(eng))
            {
                wf_fail_cold(eng, "expected '...' in case range");
            }
            if (kinds[p] != WF_TOK_COLON && range && wf_checks_on(eng))
            {
                wf_fail_cold(eng, "expected ':' after case range");
            }
            wf_expect(eng, kinds[p] == WF_TOK_COLON, p);
        }
        if (p < body_end && kinds[p] == WF_TOK_COLON)
        {
            p += 1u;
        }
        const bool twice = k == WF_TOK_KW_DEFAULT && sw_ci != UINT32_MAX && sink->sws[sink->sctrl[sw_ci].sw_idx].default_bb != BUSTER_WF_IR_BB_NONE;
        if (BUSTER_UNLIKELY(sw_ci == UINT32_MAX || twice))
        {
            wf_fail_switch_label_cold(eng, k == WF_TOK_KW_DEFAULT, twice);
        }
        if (sw_ci != UINT32_MAX)
        {
            if (BUSTER_UNLIKELY(fc->loc_undo_count != sink->sctrl[sw_ci].loc_mark))
            {
                wf_b1_label_enters(fc, sink->sctrl[sw_ci].loc_mark);
            }
            WfB1SinkSwitchRec* const sw = &sink->sws[sink->sctrl[sw_ci].sw_idx];
            const uint32_t cbb = wf_opt_ssa_new_block(ssa);
            if (cbb == BUSTER_WF_IR_BB_NONE || (!sw->is_i128 && sink->case_used >= BUSTER_WF_SINK_MAX_CASES))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
            }
            else
            {
                wf_b1_switch_bb(fc, cbb);
                if (k == WF_TOK_KW_DEFAULT)
                {
                    sw->default_bb = cbb;
                }
                else if (BUSTER_UNLIKELY(sw->is_i128))
                {
                    const bool is_unsigned = (sw->cond_ty & BUSTER_WF_TY_UNSIGNED) != 0u;
                    const bool empty = is_unsigned ? ((unsigned __int128)cval128 > (unsigned __int128)clast128) : (cval128 > clast128);
                    if (!empty)
                    {
                        WfB1SinkI128Case* const pool = (WfB1SinkI128Case*)eng->b1_switch_i128_cases;
                        if (sink->i128_case_used >= BUSTER_WF_SINK_MAX_CASES || pool == NULL)
                        {
                            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
                        }
                        else
                        {
                            const uint32_t ni = sink->i128_case_used++;
                            pool[ni] = (WfB1SinkI128Case){
                                .lo = cval128,
                                .hi = clast128,
                                .target_bb = cbb,
                                .next = sw->case_head,
                            };
                            sw->case_head = ni;
                            sw->case_count += 1u;
                        }
                    }
                }
                else
                {
                    // The values are converted to the promoted type of the controlling expression first (C17 6.8.4.2p5).
                    const int64_t cval = wf_switch_case_norm((int64_t)cval128, sw->cond_ty);
                    const int64_t clast = wf_switch_case_norm((int64_t)clast128, sw->cond_ty);
                    const bool empty = wf_switch_range_empty(cval, clast, wf_ty_size_log2(sw->cond_ty), wf_switch_case_unsigned(sw->cond_ty));
                    const uint64_t values = empty ? 0u : (uint64_t)clast - (uint64_t)cval + 1u;
                    if (values > BUSTER_WF_SINK_MAX_CASES - sink->case_used || (values == 0u && !empty))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
                    }
                    for (uint64_t at = 0u; at < values && wf_b1_ok(fc); at += 1u)
                    {
                        const uint32_t ni = sink->case_used++;
                        sink->cases[ni].val = (int64_t)((uint64_t)cval + at);
                        sink->cases[ni].target_bb = cbb;
                        sink->cases[ni].next = sw->case_head;
                        sw->case_head = ni;
                        sw->case_count += 1u;
                    }
                }
            }
        }
    }
    else if (k == WF_TOK_KW_FOR)
    {
        wf_b1_ensure_open_bb(fc);
        const WfTile* const tile = eng->tile;
        const uint8_t* const pdepths = tile->paren_depth;
        const uint8_t pd = pdepths[p + 1u];
        const uint8_t for_bd = bdepths[p + 1u];
        p += 2u;
        const uint32_t loc_mark = fc->loc_undo_count;
        const uint32_t bind_mark = eng->undo_count;
        const uint32_t tag_mark = (uint32_t)eng->tag_undo_count;
        wf_hold_statements(eng, tag_mark);
        // The header's own `;` stand outside every brace of a statement expression in it.
        uint32_t init_e = wf_next_bit(tile->semi_mask, p, body_end);
        while (init_e < body_end && bdepths[init_e] != for_bd)
        {
            init_e = wf_next_bit(tile->semi_mask, init_e + 1u, body_end);
        }
        if (p < init_e && wf_b1d_is_decl_stmt_start(fc, kinds, datas, p, body_end))
        {
            (void)wf_sink_local_decl(sink, p, body_end, true);
        }
        else if (p < init_e)
        {
            const uint32_t init_s = p;
            const WfB1Val v = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            wf_sink_discard(sink, v, init_s, p);
            wf_expect(eng, p == init_e, p);
        }
        p = init_e + 1u;
        uint32_t cond_e = wf_next_bit(tile->semi_mask, p, body_end);
        while (cond_e < body_end && bdepths[cond_e] != for_bd)
        {
            cond_e = wf_next_bit(tile->semi_mask, cond_e + 1u, body_end);
        }
        const uint32_t step_s = cond_e + 1u;
        uint32_t step_e = step_s;
        while (step_e < body_end && pdepths[step_e] >= pd)
        {
            step_e += 1u;
        }
        // Both `;` are the header's own: a `for` with fewer would have found one of its body's.
        wf_expect(eng, pdepths[init_e] == pd, init_e);
        wf_expect(eng, pdepths[cond_e] == pd, cond_e);
        const uint32_t bb_cond = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_body = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
        if (bb_cond == BUSTER_WF_IR_BB_NONE || bb_body == BUSTER_WF_IR_BB_NONE ||
            bb_end == BUSTER_WF_IR_BB_NONE || csp >= BUSTER_WF_MAX_CONTROL)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "for bb/ctrl cap");
        }
        else
        {
            wf_b1_switch_bb(fc, bb_cond);
            sink->loops += 1u;
            if (p < cond_e)
            {
                const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x80040u, &p);
                wf_expect(eng, p == cond_e, p);
                wf_sink_test(sink, cv, bb_body, bb_end);
            }
            else
            {
                wf_b1_emit_br(fc, bb_body);
            }
            p = step_e + 1u;
            uint32_t bb_step = bb_cond;
            if (step_s < step_e)
            {
                bb_step = wf_opt_ssa_new_block(ssa);
                if (bb_step == BUSTER_WF_IR_BB_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "for step bb cap");
                }
            }
            wf_opt_ssa_set_block(ssa, bb_body);
            fc->cur_terminated = false;
            const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
            const uint8_t nbd = braced ? bdepths[p] : 255u;
            wf_declare_step(eng, step_s, step_e);
            wf_ctrl_push_mark(&eng->ctrl[csp], 4u, nbd, bb_cond, bb_end, 0u, 0u, bind_mark, tag_mark);
            sink->sctrl[csp] = (WfB1SinkCtrl){
                .bb_head = bb_cond,
                .bb_step = bb_step,
                .bb_end = bb_end,
                .step_start = step_s,
                .step_end = step_e,
                .loc_mark = loc_mark,
            };
            csp += 1u;
            sink->ctrl_sp = csp;
        }
    }
    else if (k == WF_TOK_KW_DO)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        const uint32_t bb_head = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_step = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
        if (bb_head == BUSTER_WF_IR_BB_NONE || bb_step == BUSTER_WF_IR_BB_NONE ||
            bb_end == BUSTER_WF_IR_BB_NONE || csp >= BUSTER_WF_MAX_CONTROL)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "do-while bb/ctrl cap");
        }
        else
        {
            wf_b1_switch_bb(fc, bb_head);
            sink->loops += 1u;
            const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
            const uint8_t nbd = braced ? bdepths[p] : 255u;
            if (braced)
            {
                p += 1u;
            }
            wf_ctrl_push(&eng->ctrl[csp], 6u, nbd, bb_head, bb_end, 0u, 0u, eng->undo_count);
            sink->sctrl[csp] = (WfB1SinkCtrl){
                .bb_head = bb_head,
                .bb_step = bb_step,
                .bb_end = bb_end,
                .loc_mark = fc->loc_undo_count,
            };
            csp += 1u;
            sink->ctrl_sp = csp;
        }
    }
    else if (k == WF_TOK_KW_SWITCH)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
        }
        const WfB1Val sv = wf_b1_promote_field(fc, wf_sink_eval_expr_val(sink, p, 0x40u, &p));
        p = wf_sink_token(sink, p, WF_TOK_RPAREN);
        if (wf_b1_ok(fc))
        {
            uint32_t sw_wty = wf_ty_strip_bitfield(sv.wf_ty);
            (void)wf_operand_invalid_cold(eng, wf_b1_v_kind(sv) == WF_B1_V_FN_SYM ? BUSTER_WF_TY_VOID_POINTER : sw_wty, WF_OPERAND_INTEGER,
                                          BUSTER_WF_SWITCH_KEY_ERROR);
            if ((sw_wty & BUSTER_WF_TY_PTR_MASK) == 0u && wf_ty_size_log2(sw_wty) < 2u)
            {
                sw_wty = wf_ty_scalar(2u, false);
            }
            uint32_t cond_id = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, sv), sv.wf_ty, sw_wty);
            const uint32_t cond_bb = ssa->cur_bb;
            const bool sw_i128 = wf_ty_is_i128(sw_wty);
            const uint32_t bb_dispatch = sw_i128 ? wf_opt_ssa_new_block(ssa) : cond_bb;
            const uint32_t bb_body = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_dispatch == BUSTER_WF_IR_BB_NONE || bb_body == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE ||
                csp >= BUSTER_WF_MAX_CONTROL || sink->sw_count >= BUSTER_WF_SINK_MAX_SW)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch bb/ctrl/rec cap");
            }
            else if (BUSTER_UNLIKELY(sw_i128))
            {
                if (eng->b1_switch_i128_cases == NULL)
                {
                    eng->b1_switch_i128_cases = wf_grow_alloc_cold(eng, (uint64_t)BUSTER_WF_SINK_MAX_CASES * sizeof(WfB1SinkI128Case));
                }
                if (eng->b1_switch_i128_cases == NULL)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
                }
                else
                {
                    wf_opt_ssa_ensure_late_stack(ssa);
                    if ((cond_id & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
                    {
                        cond_id = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, cond_id);
                    }
                    wf_b1_emit_br(fc, bb_dispatch);
                    const uint32_t sw_idx = sink->sw_count++;
                    sink->sws[sw_idx] = (WfB1SinkSwitchRec){
                        .cond_id = cond_id,
                        .cond_bb = bb_dispatch,
                        .default_bb = BUSTER_WF_IR_BB_NONE,
                        .case_head = UINT32_MAX,
                        .case_count = 0u,
                        .bb_end = bb_end,
                        .cond_ty = sw_wty,
                        .is_i128 = true,
                    };
                    wf_opt_ssa_set_block(ssa, bb_body);
                    fc->cur_terminated = true;
                    const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                    const uint8_t nbd = braced ? bdepths[p] : 255u;
                    if (braced)
                    {
                        p += 1u;
                    }
                    wf_ctrl_push(&eng->ctrl[csp], 7u, nbd, 0u, bb_end, 0u, 0u, eng->undo_count);
                    sink->sctrl[csp] = (WfB1SinkCtrl){
                        .bb_end = bb_end,
                        .sw_idx = sw_idx,
                        .loc_mark = fc->loc_undo_count,
                    };
                    csp += 1u;
                    sink->ctrl_sp = csp;
                }
            }
            else
            {
                wf_opt_ssa_ensure_late_stack(ssa);
                uint64_t bits = 0u;
                const bool known = wf_b1_const_int(ssa, cond_id, &bits);
                cond_id = wf_opt_ssa_freeze_clobbered_read(ssa, cond_id);
                const uint32_t br_id = wf_b1_emit_checked(fc, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u,
                                                          cond_id, bb_end, 0u, 0u, 0u, 0u);
                const uint32_t sw_idx = sink->sw_count++;
                sink->sws[sw_idx] = (WfB1SinkSwitchRec){
                    .cond_id = br_id,
                    .cond_bb = cond_bb,
                    .default_bb = BUSTER_WF_IR_BB_NONE,
                    .case_head = UINT32_MAX,
                    .case_count = 0u,
                    .bb_end = bb_end,
                    .cond_ty = sw_wty,
                    .value = known ? wf_switch_case_norm((int64_t)bits, sw_wty) : 0,
                    .known = known,
                };
                wf_opt_ssa_set_block(ssa, bb_body);
                fc->cur_terminated = true; // switch body before first case is unreachable
                const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                const uint8_t nbd = braced ? bdepths[p] : 255u;
                if (braced)
                {
                    p += 1u;
                }
                wf_ctrl_push(&eng->ctrl[csp], 7u, nbd, 0u, bb_end, 0u, 0u, eng->undo_count);
                sink->sctrl[csp] = (WfB1SinkCtrl){
                    .bb_end = bb_end,
                    .sw_idx = sw_idx,
                    .loc_mark = fc->loc_undo_count,
                };
                csp += 1u;
                sink->ctrl_sp = csp;
            }
        }
    }
    else if (k == WF_TOK_KW_BREAK)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        bool found = false;
        for (uint32_t i = csp; i > 1u && !found; i -= 1u)
        {
            const uint8_t ck = eng->ctrl[i - 1u].kind;
            if (ck == 3u || ck == 4u || ck == 6u || ck == 7u)
            {
                wf_b1_emit_br(fc, sink->sctrl[i - 1u].bb_end);
                found = true;
            }
        }
        if (!found)
        {
            wf_fail_break_cont_cold(eng, true);
        }
        finished_stmt = true;
    }
    else if (k == WF_TOK_KW_CONTINUE)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        bool found = false;
        for (uint32_t i = csp; i > 1u && !found; i -= 1u)
        {
            const uint8_t ck = eng->ctrl[i - 1u].kind;
            if (ck == 3u || ck == 4u || ck == 6u)
            {
                wf_b1_emit_br(fc, sink->sctrl[i - 1u].bb_step);
                found = true;
            }
        }
        if (!found)
        {
            wf_fail_break_cont_cold(eng, false);
        }
        finished_stmt = true;
    }
    else if (k == WF_TOK_KW_GOTO)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_STAR)
        {
            ssa->has_goto = true;
            p += 1u;
            const WfB1Val tv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                (void)wf_b1_convert_invalid(fc, tv, BUSTER_WF_TY_VOID_POINTER);
                wf_b1_emit_computed_goto(fc, tv);
            }
        }
        else if (p < body_end && kinds[p] == WF_TOK_IDENT)
        {
            const uint32_t lid = datas[p++];
            WfJumpName* const name = wf_jump_name_cold(eng, lid);
            if (name->placed == eng->jumps.reading)
            {
                ssa->has_goto = true;
            }
            const uint32_t lbb = wf_b1_label_bb(fc, lid, name, false);
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                wf_b1_emit_br(fc, lbb);
            }
        }
        finished_stmt = true;
    }
    else if (k == WF_TOK_KW_STATIC_ASSERT)
    {
        p = wf_static_assert_cold(eng, p, body_end);
    }
    else if (k == WF_TOK_KW_ASM)
    {
        wf_b1_ensure_open_bb(fc);
        p = wf_sink_asm_cold(sink, p + 1u, body_end);
        finished_stmt = true;
    }
    else if (wf_b1d_is_decl_spec_kw(k))
    {
        wf_b1_ensure_open_bb(fc);
        p = wf_sink_local_decl(sink, p, body_end, false);
        finished_stmt = true;
    }
    else if (k == WF_TOK_KW_EXTENSION || k == WF_TOK_PRAGMA_PACK)
    {
        if (k == WF_TOK_PRAGMA_PACK)
        {
            eng->pragma_pack = (uint8_t)(datas[p] & 0xffu); // the capture left the packing itself (wf_opt_capture_pragmas_cold)
        }
        p += 1u;
    }
    else
    {
        // Expression statement starting with INT, STR, SIZEOF, _Generic, __builtin_*, etc.
        wf_b1_ensure_open_bb(fc);
        const uint32_t p0 = p;
        const WfB1Val ev = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
        wf_sink_discard(sink, ev, p0, p);
        wf_sink_end_no_return(sink);
        p = wf_sink_semi(sink, p);
        if (p == p0)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "unrecognized statement start in B1 sink");
        }
        finished_stmt = true;
    }

    const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
    uint32_t new_ctrl_st = (csp << 8) | nbd;
    if (finished_stmt && (uint8_t)new_ctrl_st == 255u && wf_b1_ok(fc))
    {
        const uint64_t cr = wf_sink_close_single(sink, p, body_end, new_ctrl_st);
        p = (uint32_t)cr;
        new_ctrl_st = (uint32_t)(cr >> 32);
    }
    return ((uint64_t)new_ctrl_st << 32) | (uint64_t)p;
}

// ---------------------------------------------------------------------------
// 5. Local Declarations & C17 Designated Brace Initializers
// ---------------------------------------------------------------------------

static void wf_sink_zero_mem(WfB1FnCtx* fc, uint32_t ptr, uint32_t sz, uint32_t align)
{
    if (sz != 0u && wf_b1_ok(fc))
    {
        const uint32_t z8 = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
        const uint32_t csz = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)sz);
        (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMSET, WF_IR_TY_VOID, 0u, ptr, z8, csz, 0u, 0u,
                                 wf_ir_meta_pack((uint16_t)wf_b1_pow2_align(align), 0u));
    }
}

// Drops the zeros that row FILL gives the SIZE bytes at PTR if the rows behind it, in the same block, store all of them: `String8 s = { text,
// length };`. In a function that goes into its callers they would come with every call. A load keeps them, since a bit-field's store begins with
// one. What else may read the object meanwhile finds its last value or a new one (C17 6.7.9p23), and no zeros.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_drop_fill(WfB1FnCtx* fc, uint32_t ptr, uint32_t size, uint32_t fill)
{
    enum
    {
        PLACES = 16,
        ROWS = 64,
    };
    WfOptSsaBuilder* const ssa = fc->ssa;
    uint32_t place[PLACES] = { ptr }; // the rows with an address in the object, and how far in
    uint64_t at[PLACES] = { 0u };
    uint32_t places = 1u;
    uint64_t left = _bzhi_u64(UINT64_MAX, size);
    bool ok = size <= 64u && ssa->draft_count - fill <= ROWS;
    for (uint32_t i = fill + 1u; i < ssa->draft_count && ok; i += 1u)
    {
        const WfOptInst in = ssa->draft_inst[i];
        const uint64_t imm = ssa->draft_aux[i].imm_u64;
        const bool store = in.op == WF_IR_OP_STORE || in.op == WF_IR_OP_AGG_STORE;
        uint32_t to = UINT32_MAX;
        for (uint32_t k = 0u; k < places; k += 1u)
        {
            to = in.op0 == place[k] ? k : to;
        }
        uint64_t by = 0u;
        if (to != UINT32_MAX && in.op == WF_IR_OP_PTRADD && wf_b1_const_int(ssa, in.op1, &by) && places < PLACES)
        {
            place[places] = i;
            at[places] = at[to] + by;
            places += 1u;
        }
        else if (to != UINT32_MAX)
        {
            const uint32_t bytes = in.op == WF_IR_OP_AGG_STORE ? wf_ir_aux_lo(imm) : store ? wf_ir_type_bytes(wf_opt_ssa_val_ty(ssa, in.op1)) : 0u;
            ok = store && (in.flags & BUSTER_WF_IR_F_VOLATILE) == 0u && bytes <= 64u && at[to] < 64u;
            left &= ok ? ~(_bzhi_u64(UINT64_MAX, bytes) << at[to]) : UINT64_MAX;
        }
    }
    if (ok && left == 0u)
    {
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        ssa->draft_inst[fill] = (WfOptInst){ WF_IR_OP_NOP, WF_IR_TY_VOID, 0u, none, none, none };
        ssa->draft_aux[fill] = (WfOptInstAux){ 0u, 0u, 0u };
    }
}

// Stores the string literal at *P_IO, in parentheses or not, in the character array of type ARR_WTY at DST_PTR, and moves
// *P_IO past it. False, with nothing done, when ARR_WTY is another type or the literal is only part of the value.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_try_str_arr_init(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t* p_io,
                                     uint32_t limit, uint32_t dst_ptr, uint32_t arr_wty, uint16_t mfl)
{
    bool handled = false;
    WfInitStr ws;
    if ((arr_wty & BUSTER_WF_TY_ARRAY) != 0u && wf_init_whole_str(fc->eng, *p_io, limit, arr_wty, &ws))
    {
        if (BUSTER_UNLIKELY(wf_type_byte_size(fc->eng, arr_wty) == 0u))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a string for an array of no elements"); // dropped or an error (wf_init_open_member_cold)
        }
        const uint32_t esz = wf_init_str_elem_size(fc->eng, arr_wty);
        uint32_t p = ws.str_s;
        uint32_t slen = 0u;
        const uint32_t sym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &p, ws.str_e, &slen, NULL);
        if (sym != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc))
        {
            const uint32_t arr_sz = wf_type_byte_size(fc->eng, arr_wty);
            const uint32_t cp_sz = (arr_sz != 0u && arr_sz < slen) ? arr_sz : slen;
            const uint32_t sptr = wf_b1_emit_imm(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, wf_ir_aux_pack(sym, 0u));
            const uint32_t csz = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)cp_sz);
            (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), dst_ptr, sptr, csz, 0u, 0u,
                                     wf_ir_meta_pack((uint16_t)wf_b1_pow2_align(esz), 0u));
            if (arr_sz > cp_sz)
            {
                const uint32_t rem_p = wf_b1_emit_ptradd_const(fc, dst_ptr, (int64_t)cp_sz);
                wf_sink_zero_mem(fc, rem_p, arr_sz - cp_sz, 1u);
            }
            *p_io = ws.end;
            handled = true;
        }
    }
    return handled;
}

// The initializer list of one brace pair fills subobjects in order (C17 6.7.9p17-20). A level is an aggregate being
// filled, with the member or element that comes next in it: the brace pair's own object, then the ones whose braces were
// left out or that a designator went into.
typedef struct WfB1InitLevel WfB1InitLevel;
struct WfB1InitLevel
{
    uint32_t oty;
    uint32_t off;
    uint32_t next; // an element's index, or a field's number and 0 after the last
    uint32_t count;
    uint32_t elem_ty;
    uint32_t stride;
    uint32_t sid;
    bool is_array;
    bool is_volatile;
    // The bytes, from `off` on, that may have a value from before the last designator, and where the values since then
    // start, as in WfInitFrame.
    uint32_t seen_lo;
    uint32_t seen_hi;
    uint32_t run_lo;
};

static inline bool wf_sink_ty_is_aggregate(uint32_t wty)
{
    return (wty & BUSTER_WF_TY_ARRAY) != 0u || ((wty & BUSTER_WF_TY_STRUCT) != 0u && (wty & BUSTER_WF_TY_PTR_MASK) == 0u);
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1InitLevel wf_sink_init_level(WfB1FnCtx* fc, uint32_t wty, uint32_t oty, uint32_t off)
{
    WfEngine* const eng = fc->eng;
    WfB1InitLevel lv = {
        .oty = oty,
        .off = off,
        .is_array = (wty & BUSTER_WF_TY_ARRAY) != 0u,
        .is_volatile = (wf_b1_opt_mfl_fast(fc->opt, oty) & BUSTER_WF_IR_F_VOLATILE) != 0u,
    };
    if (lv.is_array)
    {
        lv.elem_ty = wf_ty_deref_ext(eng, wty);
        lv.stride = wf_type_byte_size(eng, lv.elem_ty);
        lv.count = lv.stride != 0u ? wf_type_byte_size(eng, wty) / lv.stride : 0u;
    }
    else
    {
        lv.sid = (wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        (void)(wf_b1_is_atomic_memory(eng, wty) && wf_b1_refuse_type(fc, wty));
        if (wf_ty_is_vector(eng, wty))
        {
            // Its lanes are filled as an array's elements are, when its braces were left out.
            const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
            lv = (WfB1InitLevel){ .off = off, .is_array = true, .elem_ty = t.lane_wty, .stride = t.lane, .count = t.lane != 0u ? t.size / t.lane : 0u };
        }
        else if (lv.sid != 0u && lv.sid <= eng->struct_count)
        {
            wf_ensure_struct_parsed(eng, lv.sid);
            lv.next = eng->structs[lv.sid].first_field;
        }
    }
    return lv;
}

// Braces where an anonymous struct or union's first field comes next hold the whole member (C17 6.7.2.1p13), whose fields
// are LV's own: its type, with its offset in *OFF and LV past its fields, or 0 when there is none.
static uint32_t wf_sink_init_anon_member(WfB1FnCtx* fc, WfB1InitLevel* lv, uint32_t* off)
{
    WfEngine* const eng = fc->eng;
    uint32_t result = 0u;
    uint32_t base = 0u;
    const uint32_t asid = lv->is_array || lv->next == 0u ? 0u : wf_init_anon_at_cold(eng, lv->sid, lv->next, &base);
    if (asid != 0u)
    {
        const uint32_t first = eng->structs[asid].first_field;
        uint32_t last = lv->next;
        for (uint32_t ci = eng->struct_fields[first].next_field; ci != 0u; ci = eng->struct_fields[ci].next_field)
        {
            last = eng->struct_fields[last].next_field;
        }
        lv->next = wf_init_field_after(eng, lv->sid, last);
        *off = lv->off + base;
        result = BUSTER_WF_TY_STRUCT | ((asid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
    }
    return result;
}

static inline bool wf_sink_init_ended(const WfB1InitLevel* lv)
{
    return lv->is_array ? lv->next >= lv->count : lv->next == 0u;
}

static void wf_sink_init_step(WfB1FnCtx* fc, WfB1InitLevel* lv)
{
    lv->next = lv->is_array ? lv->next + 1u : wf_init_field_after(fc->eng, lv->sid, lv->next);
}

// The type, optimizing type and offset of the subobject that LV fills next.
static uint32_t wf_sink_init_current(const WfB1FnCtx* fc, const WfB1InitLevel* lv, uint32_t* oty, uint32_t* off)
{
    uint32_t wty = lv->elem_ty;
    if (lv->is_array)
    {
        *oty = wf_b1_opt_deref_ty(fc->opt, lv->oty);
        *off = lv->off + lv->next * lv->stride;
    }
    else
    {
        const WfStructField* const f = &fc->eng->struct_fields[lv->next];
        wty = f->field_type;
        uint32_t foty = fc->opt != NULL && lv->next < fc->opt->field_meta_cap ? fc->opt->field_meta[lv->next].opt_ty : 0u;
        if (foty == 0u && fc->opt != NULL)
        {
            const WfTypeCode fcode = (WfTypeCode)(f->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
            if (BUSTER_UNLIKELY(fcode != 0u))
            {
                foty = wf_opt_volatile_type_cold(fc->eng, fc->opt, wf_type_make(wty, fcode));
            }
        }
        *oty = foty;
        *off = lv->off + f->byte_off;
    }
    return wty;
}

// Where LV fills its aggregate next, in bytes; behind the bits before it when that is inside a byte.
static uint32_t wf_sink_init_pos(const WfEngine* eng, const WfB1InitLevel* lv)
{
    return lv->is_array      ? lv->next * lv->stride
           : lv->next != 0u ? (uint32_t)((wf_field_start_bit(&eng->struct_fields[lv->next]) + 7u) / 8u)
           : lv->sid != 0u  ? eng->structs[lv->sid].size
                            : 0u;
}

// Whether naming field FI of the struct that LV fills takes a union's value from another member, all of which has to go
// (wf_init_union_switch_cold). This path doesn't zero it, so -O0's does. A union without a note may have any member when
// it is inside an aggregate that got its value whole (wf_sink_init_whole), or when an anonymous member had braces.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_init_union_switch(WfEngine* eng, const WfB1InitLevel* lv, uint32_t fi)
{
    const WfInitFrame fr = {
        .ty = BUSTER_WF_TY_STRUCT | ((lv->sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT),
        .base_off = (int32_t)lv->off,
        .seen_lo = lv->seen_lo,
        .seen_hi = lv->seen_hi,
    };
    uint32_t off = 0u;
    uint32_t size = 0u;
    const bool inside = lv->off < eng->init_whole_hi && lv->off + eng->structs[lv->sid].size > eng->init_whole_lo && lv->off >= eng->init_whole_lo;
    const bool change = lv->seen_hi != 0u && wf_init_union_switch_cold(eng, &fr, fi, eng->init_note_inner || inside ? 0u : 1u, &off, &size);
    wf_init_note(eng, (int32_t)lv->off, lv->sid, fi);
    return change;
}

// The aggregate of size bytes at off, in lv[top], got its value whole, by braces or from an expression: what was noted
// about the structs in it says nothing any more, and which members their unions have isn't known. The levels' own structs
// are around it, and one may start where it does.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_init_whole(WfEngine* eng, const WfB1InitLevel* lv, uint32_t top, uint32_t off, uint32_t size)
{
    WfInitFrame around[32];
    uint32_t around_count = 0u;
    for (uint32_t k = 0u; k <= top && around_count < 32u; k += 1u)
    {
        if (lv[k].off == off)
        {
            around[around_count] = (WfInitFrame){
                .ty = BUSTER_WF_TY_STRUCT | ((lv[k].sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT),
                .base_off = (int32_t)off,
                .is_struct = true,
            };
            around_count += 1u;
        }
    }
    const WfInitRep none = { .n = 0u };
    wf_init_note_drop_cold(eng, eng->init_note_from, (int32_t)off, size, around, around_count, &none, 0u);
    eng->init_whole_lo = eng->init_whole_hi == 0u || off < eng->init_whole_lo ? off : eng->init_whole_lo;
    eng->init_whole_hi = off + size > eng->init_whole_hi ? off + size : eng->init_whole_hi;
}

// The designators at *P_IO, into the levels from LV[0] on; returns the last one's level. *RANGE is how many elements the
// last one names. ENTERED says whether values went into the member that LV[0] fills next.
static uint32_t wf_sink_init_designators(WfB1FnCtx* fc, WfB1InitLevel* lv, uint32_t cap, bool entered, uint32_t* p_io, uint32_t limit, uint32_t* range)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    uint32_t p = *p_io;
    uint32_t top = 0u;
    bool first = true;
    bool stale = false; // the member that the last designator named may have a value
    const bool gnu = p + 1u < limit && kinds[p] == WF_TOK_IDENT; // GNU C's old `field: value`
    if (BUSTER_UNLIKELY(gnu && eng->pp_strict_ansi))
    {
        wf_b1_invalid(eng, "use of GNU old-style field designator extension is not allowed in strict mode");
    }
    while (p < limit && (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET || (gnu && first)) && wf_b1_ok(fc))
    {
        if (!first)
        {
            uint32_t oty = 0u;
            uint32_t off = 0u;
            const uint32_t wty = wf_sink_init_current(fc, &lv[top], &oty, &off);
            if (*range > 1u || top + 1u >= cap || !wf_sink_ty_is_aggregate(wty))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a designator into a range or a scalar");
                break;
            }
            top += 1u;
            lv[top] = wf_sink_init_level(fc, wty, oty, off);
            lv[top].is_volatile = lv[top].is_volatile || lv[top - 1u].is_volatile;
            lv[top].seen_hi = stale ? wf_type_byte_size(eng, wty) : 0u;
        }
        first = false;
        const uint32_t pos = wf_sink_init_pos(eng, &lv[top]) + (entered && top == 0u ? 1u : 0u);
        if (pos > lv[top].run_lo)
        {
            lv[top].seen_lo = lv[top].seen_hi == 0u || lv[top].run_lo < lv[top].seen_lo ? lv[top].run_lo : lv[top].seen_lo;
            lv[top].seen_hi = pos > lv[top].seen_hi ? pos : lv[top].seen_hi;
        }
        if (kinds[p] == WF_TOK_DOT || gnu)
        {
            const uint32_t fid = p + 1u < limit ? datas[gnu ? p : p + 1u] : 0u;
            uint32_t fi = lv[top].is_array || lv[top].sid == 0u ? 0u : eng->structs[lv[top].sid].first_field;
            while (fi != 0u && eng->struct_fields[fi].field_id != fid)
            {
                fi = eng->struct_fields[fi].next_field;
            }
            const bool overlap = fi != 0u && wf_field_in_union(&eng->struct_fields[fi]);
            if (BUSTER_UNLIKELY(overlap) && wf_sink_init_union_switch(eng, &lv[top], fi))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a designator that changes a union's member");
            }
            lv[top].next = fi;
            if (fi == 0u)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a designator of no member");
            }
            lv[top].run_lo = fi != 0u ? eng->struct_fields[fi].byte_off : 0u;
            const uint32_t end = lv[top].run_lo + (fi != 0u ? wf_type_byte_size(eng, eng->struct_fields[fi].field_type) : 0u);
            stale = lv[top].run_lo < lv[top].seen_hi && end > lv[top].seen_lo;
            p += 2u;
        }
        else
        {
            const uint32_t after = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
            uint32_t q = p + 1u;
            const int64_t lo = wf_const_count_cold(eng, q, after - 1u, WF_CONTEXT_CASE, &q);
            int64_t hi = lo;
            if (q + 3u < after && kinds[q] == WF_TOK_DOT && kinds[q + 1u] == WF_TOK_DOT && kinds[q + 2u] == WF_TOK_DOT)
            {
                q += 3u;
                hi = wf_const_count_cold(eng, q, after - 1u, WF_CONTEXT_CASE, &q);
            }
            wf_expect(eng, q == after - 1u, q);
            fc->unread = fc->unread || after == p + 2u; // `[] = 1`
            if (!lv[top].is_array || lo < 0 || hi < lo || (uint64_t)hi >= lv[top].count)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an array designator outside its array");
            }
            lv[top].next = (uint32_t)lo;
            lv[top].run_lo = wf_sink_init_pos(eng, &lv[top]);
            stale = lv[top].run_lo < lv[top].seen_hi && (uint32_t)(hi + 1) * lv[top].stride > lv[top].seen_lo;
            *range = (uint32_t)(hi - lo) + 1u;
            p = after;
        }
        if (wf_sink_init_ended(&lv[top]))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a designator of no member");
        }
    }
    fc->unread = fc->unread || p >= limit || kinds[p] != WF_TOK_ASSIGN; // -O0's reader tells whether the `=` may be missing
    *p_io = p < limit && kinds[p] == WF_TOK_ASSIGN ? p + 1u : p;
    return top;
}

// Stores the first value of an object. That isn't an atomic access, whatever the object's type (C17 7.17.2.1).
static void wf_sink_init_object(WfB1FnCtx* fc, uint8_t kind, uint32_t id, uint32_t wty, uint32_t oty, uint16_t mfl, WfB1Val v)
{
    const uint32_t plain = wf_b1_is_atomic(wty) ? wf_ty_unatomic(fc->eng, wty) : wty;
    (void)wf_b1_store_to_lval(fc, wf_b1_v_make_addr(kind, id, 0, plain, oty, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE)), v);
}

static void wf_sink_init_store_mfl(WfB1FnCtx* fc, uint32_t ptr, uint32_t wty, uint32_t oty, uint16_t extra_mfl, WfB1Val v)
{
    const uint8_t lk = wf_ty_is_bitfield(wty) ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR;
    const bool number = !wf_sink_ty_is_aggregate(wty) && (wty & BUSTER_WF_TY_PTR_MASK) == 0u && !wf_ty_is_bool(wty);
    if (BUSTER_UNLIKELY(number && (v.wf_ty & BUSTER_WF_TY_ARRAY) != 0u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an array literal inside an initializer list"); // -O0's reader takes its list
    }
    // Neither a struct nor a vector is a scalar's value: an error.
    else if (wf_sink_ty_is_aggregate(wty) || !wf_b1_cast_invalid(fc, v, wf_ty_strip_bitfield(wty)))
    {
        wf_sink_init_object(fc, lk, ptr, wty, oty, (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, oty) | extra_mfl), v);
    }
}

static void wf_sink_init_store(WfB1FnCtx* fc, uint32_t ptr, uint32_t wty, uint32_t oty, WfB1Val v)
{
    wf_sink_init_store_mfl(fc, ptr, wty, oty, 0u, v);
}

// The vector of type WTY with the lanes that the initializer list at *P_IO, a `{`, gives it.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_vector_list(WfB1SinkCtx* sink, uint32_t wty, uint16_t align, uint32_t* p_io, uint32_t limit)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t end = wf_b1d_skip_balanced(kinds, *p_io, limit, WF_TOK_LBRACE, WF_TOK_RBRACE);
    const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
    uint32_t lanes[128];
    uint32_t count = 0u;
    uint32_t p = *p_io + 1u;
    if (wf_b1_ok(fc) && t.size / t.lane > (uint32_t)(sizeof(lanes) / sizeof(lanes[0])))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "a vector of more than 128 lanes");
    }
    WfB1LiveFrame* const saved_head = sink->live_head;
    WfB1LiveFrame lf_lanes = { saved_head, NULL, &count, 0u, lanes };
    sink->live_head = &lf_lanes;
    sink->live_depth += 1u;
    while (p + 1u < end && wf_b1_ok(fc))
    {
        const bool plain = kinds[p] != WF_TOK_LBRACE && kinds[p] != WF_TOK_LBRACKET && kinds[p] != WF_TOK_DOT;
        const WfB1Val v = plain ? wf_sink_eval_expr_val(sink, p, 0u, &p) : wf_b1_v_none();
        const uint32_t from = wf_ty_strip_bitfield(v.wf_ty);
        if (!plain || count == t.size / t.lane || ((from & BUSTER_WF_TY_STRUCT) != 0u && (from & BUSTER_WF_TY_PTR_MASK) == 0u))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector's initializer list with more than one value for each lane");
        }
        else
        {
            lanes[count] = wf_b1_convert_invalid(fc, v, t.lane_wty) ? BUSTER_WF_IR_VAL_NONE : wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, v), from, t.lane_wty);
            count += 1u;
            if (BUSTER_UNLIKELY(kinds[p] != WF_TOK_COMMA && p + 1u != end))
            {
                wf_b1_invalid(fc->eng, "expected ',' or '}' after a value");
            }
            p += p < end && kinds[p] == WF_TOK_COMMA ? 1u : 0u;
        }
    }
    sink->live_depth -= 1u;
    sink->live_head = saved_head;
    *p_io = end;
    return wf_b1_ok(fc) ? wf_b1_vec_from_lanes(fc, &t, lanes, count, align) : wf_b1_v_none();
}

#define BUSTER_WF_B1_CONST_RUN_MAX 65536u
#define BUSTER_WF_B1_CONST_SMALL 6u

typedef struct WfB1ConstSmall WfB1ConstSmall;
struct WfB1ConstSmall
{
    uint32_t off;
    uint32_t wty;
    uint32_t oty;
    uint64_t bits;
};

// Buffers contiguous side-effect-free constant scalar writes inside a brace initializer list so runs can materialize
// into .rodata + memcpy instead of emitting a fill and one store per element (#6600).
typedef struct WfB1ConstRun WfB1ConstRun;
struct WfB1ConstRun
{
    uint32_t base_ptr;
    uint32_t base_size;
    uint32_t base_align;
    uint8_t* buf;
    size_t scratch_mark;
    uint32_t buf_cap;
    uint32_t start;
    uint32_t len;
    uint32_t stores;
    uint32_t align;
    uint32_t small_cnt;
    bool fill_emitted;
    bool has_fill;
    uint32_t fill_row;
    uint32_t fill_bb;
    WfB1ConstSmall small[BUSTER_WF_B1_CONST_SMALL];
};

static inline bool wf_sink_is_plain_int_scalar(const WfB1FnCtx* fc, uint32_t wty, uint32_t oty)
{
    return (wty & ~(0x07u | BUSTER_WF_TY_PUNSIGNED)) == 0u &&
           ((wty & BUSTER_WF_TY_PUNSIGNED) == 0u || wty == wf_ty_bool()) &&
           (wf_b1_opt_mfl_fast(fc->opt, oty) & BUSTER_WF_IR_F_VOLATILE) == 0u;
}

// Evaluates a side-effect-free compile-time integer constant initializer item in [P, LIMIT) without touching local
// bindings or emitting IR. Returns false cleanly on any runtime, local, or invalid expression.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_try_const_int(WfB1FnCtx* fc, uint32_t p, uint32_t limit, uint64_t* out_val, uint32_t* out_next)
{
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    bool ok = false;
    uint64_t val = 0u;
    uint32_t item_end = p;
    bool pure = p < limit;
    bool has_paren = false;
    uint32_t depth = 0u;
    while (item_end < limit)
    {
        const uint8_t k = kinds[item_end];
        if (depth == 0u && (k == WF_TOK_COMMA || k == WF_TOK_RBRACE))
        {
            break;
        }
        if (k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET)
        {
            has_paren = has_paren || k == WF_TOK_LPAREN;
            depth += 1u;
        }
        else if (k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET)
        {
            if (depth == 0u)
            {
                pure = false;
                break;
            }
            depth -= 1u;
        }
        else if (k == WF_TOK_LBRACE || k == WF_TOK_RBRACE || k == WF_TOK_STR || k == WF_TOK_PP_NUMBER ||
                 k == WF_TOK_INC || k == WF_TOK_DEC || k == WF_TOK_COMMA ||
                 (k >= WF_TOK_ASSIGN && k <= WF_TOK_SHR_ASSIGN) ||
                 (k == WF_TOK_IDENT && wf_b1d_is_local_ident(fc->mc, datas[item_end])))
        {
            pure = false;
        }
        item_end += 1u;
    }
    if (pure && depth == 0u && p < item_end)
    {
        const uint8_t k0 = kinds[p];
        if (p + 1u == item_end)
        {
            if (k0 == WF_TOK_INT || k0 == WF_TOK_CHAR)
            {
                val = (uint64_t)(int64_t)(int32_t)datas[p];
                ok = true;
            }
            else if (k0 == WF_TOK_INT64 && datas[p] < eng->i64_count)
            {
                val = eng->i64_pool[datas[p]];
                ok = true;
            }
        }
        else if (p + 2u == item_end && (k0 == WF_TOK_MINUS || k0 == WF_TOK_PLUS || k0 == WF_TOK_BITNOT) &&
                 (kinds[p + 1u] == WF_TOK_INT || kinds[p + 1u] == WF_TOK_CHAR))
        {
            const uint64_t v = (uint64_t)(int64_t)(int32_t)datas[p + 1u];
            val = k0 == WF_TOK_MINUS ? (0u - v) : k0 == WF_TOK_BITNOT ? ~v : v;
            ok = true;
        }
        if (!ok)
        {
            const WfFailure was = wf_failure_now(eng);
            const WfNames names = wf_names_now(eng);
            uint32_t next = p;
            const WfConst c = wf_eval_const_expr_named_cold(eng, p, item_end, &next);
            if (eng->failed == was.failed && wf_const_is_integer(&c) && next == item_end &&
                (c.integer == (__int128)(int64_t)c.integer || (c.integer >= 0 && c.integer == (__int128)(uint64_t)c.integer)))
            {
                const uint32_t ety = has_paren ? wf_infer_expr_word_cold(eng, p, item_end) : 0u;
                if (eng->failed == was.failed && (!has_paren || (!wf_ty_is_vector(eng, ety) && !wf_sink_ty_is_aggregate(ety))))
                {
                    val = (uint64_t)c.integer;
                    ok = true;
                }
            }
            wf_failure_take_back(eng, was);
            if (!ok)
            {
                wf_names_take_back(eng, names);
            }
        }
    }
    if (ok)
    {
        *out_val = val;
        *out_next = item_end;
    }
    return ok;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_const_run_ensure_fill(WfB1FnCtx* fc, WfB1ConstRun* r)
{
    if (!r->fill_emitted && r->base_size != 0u)
    {
        wf_sink_zero_mem(fc, r->base_ptr, r->base_size, r->base_align);
        r->fill_emitted = true;
        r->has_fill = true;
        r->fill_row = fc->ssa->draft_count - 1u;
        r->fill_bb = fc->ssa->cur_bb;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_const_run_promote(WfB1FnCtx* fc, WfB1ConstRun* r)
{
    if (r->buf == NULL)
    {
        r->scratch_mark = fc->ssa->scratch.used;
        r->buf_cap = r->base_size;
        r->buf = (uint8_t*)wf_opt_ir_arena_alloc(&fc->ssa->scratch, r->buf_cap, 16u);
        if (r->buf != NULL)
        {
            if (r->len != 0u)
            {
                memset(r->buf, 0, r->len);
            }
            for (uint32_t k = 0u; k < r->small_cnt; k += 1u)
            {
                const WfB1ConstSmall s = r->small[k];
                const uint32_t esz = 1u << (s.wty & 3u);
                memcpy(r->buf + (s.off - r->start), &s.bits, esz);
            }
            r->small_cnt = 0u;
        }
    }
    return r->buf != NULL;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_const_run_emit_copy(WfB1FnCtx* fc, const WfB1ConstRun* r, uint32_t off, const uint8_t* data, uint32_t len)
{
    if (len != 0u && wf_b1_ok(fc))
    {
        char sname[32];
        const uint32_t sym_align = len >= 16u ? 16u : r->align;
        const int sn = snprintf(sname, sizeof(sname), ".init.%u", fc->mc->anon_str_seq++);
        const uint32_t sym = wf_opt_mod_add_global_unique(fc->mc->mod, sname, sn > 0 ? (uint32_t)sn : 6u,
                                                          WF_IR_SYM_GLOBAL_RODATA, sym_align, data, len);
        if (sym == BUSTER_WF_IR_SYM_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for local initializer constant pool");
        }
        else if (wf_b1_ok(fc))
        {
            const uint32_t dst = off == 0u ? r->base_ptr : wf_b1_emit_ptradd_const(fc, r->base_ptr, (int64_t)off);
            const uint32_t sptr = wf_b1_emit_imm(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, wf_ir_aux_pack(sym, 0u));
            const uint32_t csz = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)len);
            const uint32_t eff_align = (uint32_t)1u << __builtin_ctz((r->base_align != 0u ? r->base_align : 1u) | off);
            (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, 0u, dst, sptr, csz, 0u, 0u,
                                     wf_ir_meta_pack((uint16_t)wf_b1_pow2_align(eff_align), 0u));
        }
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_const_run_flush(WfB1FnCtx* fc, WfB1ConstRun* r, bool final)
{
    if (r->stores == 0u)
    {
        if (final)
        {
            wf_sink_const_run_ensure_fill(fc, r);
        }
    }
    else
    {
        const bool worth_copy = r->buf != NULL || (r->stores >= 4u && r->len >= 16u) || (r->stores >= 6u && r->len >= 8u);
        if (!worth_copy || (r->buf == NULL && !wf_sink_const_run_promote(fc, r)))
        {
            wf_sink_const_run_ensure_fill(fc, r);
            for (uint32_t k = 0u; k < r->small_cnt && wf_b1_ok(fc); k += 1u)
            {
                const WfB1ConstSmall s = r->small[k];
                const uint32_t ptr = wf_b1_emit_ptradd_const(fc, r->base_ptr, (int64_t)s.off);
                wf_sink_init_store(fc, ptr, s.wty, s.oty, wf_b1_make_imm_i((int64_t)s.bits, s.wty));
            }
        }
        else if (final && !r->fill_emitted)
        {
            uint32_t nonzero_hi = r->len;
            while (nonzero_hi > 0u && r->buf[nonzero_hi - 1u] == 0u)
            {
                nonzero_hi -= 1u;
            }
            if (nonzero_hi == 0u)
            {
                wf_sink_zero_mem(fc, r->base_ptr, r->base_size, r->base_align);
            }
            else
            {
                if (r->start != 0u)
                {
                    wf_sink_zero_mem(fc, r->base_ptr, r->start, r->base_align);
                }
                uint32_t copy_len = nonzero_hi;
                uint32_t tail = r->base_size - (r->start + copy_len);
                if (tail > 0u && tail <= 32u && copy_len + tail <= r->buf_cap)
                {
                    memset(r->buf + copy_len, 0, tail);
                    copy_len += tail;
                    tail = 0u;
                }
                wf_sink_const_run_emit_copy(fc, r, r->start, r->buf, copy_len);
                if (tail != 0u)
                {
                    const uint32_t rem_p = wf_b1_emit_ptradd_const(fc, r->base_ptr, (int64_t)(r->start + copy_len));
                    wf_sink_zero_mem(fc, rem_p, tail, 1u);
                }
            }
            r->fill_emitted = true;
        }
        else
        {
            wf_sink_const_run_ensure_fill(fc, r);
            wf_sink_const_run_emit_copy(fc, r, r->start, r->buf, r->len);
        }
        r->stores = 0u;
        r->len = 0u;
        r->small_cnt = 0u;
        r->align = 1u;
    }
    if (r->buf != NULL)
    {
        fc->ssa->scratch.used = r->scratch_mark;
        r->buf = NULL;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_const_run_add(WfB1FnCtx* fc, WfB1ConstRun* r, uint32_t off, uint32_t wty, uint32_t oty,
                                  uint64_t val, uint32_t range, uint32_t stride)
{
    const uint32_t esz = 1u << (wty & 3u);
    const uint64_t bits = wf_ty_is_bool(wty) ? (val != 0u ? 1u : 0u) : val;
    const uint32_t write_end = off + (range - 1u) * stride + esz;
    if (r->stores == 0u)
    {
        r->start = off;
        r->len = 0u;
        r->align = 1u;
    }
    else if (off == r->start + r->len)
    {
        // Exact contiguous extension.
    }
    else if (r->buf != NULL && off >= r->start && write_end <= r->start + r->len)
    {
        // Repeated designator overwriting inside the current unflushed run.
    }
    else if (!r->fill_emitted && off > r->start + r->len && off - (r->start + r->len) <= 16u &&
             write_end - r->start <= r->base_size)
    {
        // Small implicit-zero gap (e.g., struct alignment padding) before any non-constant store.
        const uint32_t gap = off - (r->start + r->len);
        if (r->buf != NULL)
        {
            memset(r->buf + r->len, 0, gap);
        }
        r->len += gap;
    }
    else
    {
        wf_sink_const_run_flush(fc, r, false);
        r->start = off;
        r->len = 0u;
        r->align = 1u;
    }

    const uint32_t new_len = write_end - r->start > r->len ? write_end - r->start : r->len;
    const bool need_buf = r->buf != NULL || r->small_cnt + range > BUSTER_WF_B1_CONST_SMALL ||
                          (r->stores + range >= 4u && new_len >= 16u);
    if (need_buf && wf_sink_const_run_promote(fc, r))
    {
        if (esz == 1u && stride == 1u && range > 1u)
        {
            memset(r->buf + (off - r->start), (int)(uint8_t)bits, range);
        }
        else
        {
            for (uint32_t k = 0u; k < range; k += 1u)
            {
                memcpy(r->buf + ((off + k * stride) - r->start), &bits, esz);
            }
        }
        r->len = new_len;
        r->stores += range;
        r->align = esz > r->align ? esz : r->align;
    }
    else if (r->buf == NULL && r->small_cnt + range <= BUSTER_WF_B1_CONST_SMALL)
    {
        for (uint32_t k = 0u; k < range; k += 1u)
        {
            r->small[r->small_cnt++] = (WfB1ConstSmall){ off + k * stride, wty, oty, bits };
        }
        r->len = new_len;
        r->stores += range;
        r->align = esz > r->align ? esz : r->align;
    }
    else
    {
        wf_sink_const_run_flush(fc, r, false);
        wf_sink_const_run_ensure_fill(fc, r);
        const WfB1Val v = wf_b1_make_imm_i((int64_t)bits, wty);
        for (uint32_t k = 0u; k < range && wf_b1_ok(fc); k += 1u)
        {
            wf_sink_init_store(fc, wf_b1_emit_ptradd_const(fc, r->base_ptr, (int64_t)(off + k * stride)), wty, oty, v);
        }
    }
}

// Lowers the initializer list at P, a `{`, into the object of type BASE_WTY at BASE_PTR + BASE_OFF, whose bytes are
// zero except at depth 0, where they are zeroed here (or materialized via RUN).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_lower_brace_init_ex(WfB1SinkCtx* sink, uint32_t base_ptr, uint32_t base_wty, uint32_t base_oty,
                                            uint32_t p, uint32_t limit, uint32_t depth, WfB1ConstRun* run,
                                            uint32_t base_off)
{
    enum
    {
        LEVELS = 24,
    };
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t end = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACE, WF_TOK_RBRACE);
    const uint32_t elem_ty = (base_wty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_deref_ext(eng, base_wty) : BUSTER_WF_TY_STRUCT;
    uint32_t str = p + 1u;
    uint32_t str_count = 0u;
    const bool vector = wf_ty_is_vector(eng, base_wty);
    const bool outer_inner = eng->init_note_inner;
    eng->init_note_inner = depth != 0u && outer_inner; // an object of its own, such as a compound literal in another's list
    const uint32_t zeroed = depth == 0u && !vector ? wf_type_byte_size(eng, base_wty) : 0u;
    const uint32_t base_align = depth == 0u ? wf_type_align(eng, base_wty) : 1u;
    const bool braced_str = wf_sink_ty_is_aggregate(base_wty) && wf_braced_str_elems_cold(eng, elem_ty, p, end, &str_count);
    const bool own_run = depth == 0u && !vector && !braced_str && wf_sink_ty_is_aggregate(base_wty) && zeroed >= 16u &&
                         zeroed <= BUSTER_WF_B1_CONST_RUN_MAX && end - p >= 8u &&
                         (wf_b1_opt_mfl_fast(fc->opt, base_oty) & BUSTER_WF_IR_F_VOLATILE) == 0u;
    WfB1ConstRun local_run;
    if (own_run)
    {
        memset(&local_run, 0, sizeof(local_run));
        local_run.base_ptr = base_ptr;
        local_run.base_size = zeroed;
        local_run.base_align = base_align != 0u ? base_align : 1u;
        local_run.align = 1u;
        run = &local_run;
    }
    uint32_t fill = 0u;
    uint32_t fill_bb = 0u;
    if (!own_run)
    {
        wf_sink_zero_mem(fc, base_ptr, zeroed, base_align);
        fill = fc->ssa->draft_count - 1u;
        fill_bb = fc->ssa->cur_bb;
    }
    if (depth >= 32u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "brace initializer depth exceeded");
    }
    else if (wf_ty_is_complex(eng, base_wty))
    {
        (void)wf_b1_refuse_type(fc, base_wty); // its list has two parts, which are no fields
    }
    else if (vector)
    {
        const WfB1Val v = wf_sink_vector_list(sink, base_wty, 0u, &p, limit);
        wf_sink_init_store(fc, base_ptr, base_wty, base_oty, v);
    }
    else if (!wf_sink_ty_is_aggregate(base_wty))
    {
        // A scalar's braces: its first value counts, and none is zero.
        p += 1u;
        if (p + 1u < end && kinds[p] == WF_TOK_LBRACE)
        {
            (void)wf_sink_lower_brace_init_ex(sink, base_ptr, base_wty, base_oty, p, limit, depth + 1u, NULL, 0u);
        }
        else if (p + 1u < end)
        {
            const WfB1Val v = wf_sink_eval_expr_val(sink, p, 0u, &p);
            wf_sink_init_store(fc, base_ptr, base_wty, base_oty, v);
            wf_expect(eng, p + 1u == end || kinds[p] == WF_TOK_COMMA, p);
            fc->unread = fc->unread || p + 2u < end;
        }
        else if (depth != 0u)
        {
            // The element may have had a value (#6388).
            wf_sink_init_store(fc, base_ptr, base_wty, base_oty, wf_b1_make_imm_i(0, wf_ty_strip_bitfield(base_wty)));
        }
    }
    else if (braced_str && (run == NULL || (wf_sink_const_run_flush(fc, run, false), wf_sink_const_run_ensure_fill(fc, run), true)) &&
             wf_sink_try_str_arr_init(fc, kinds, datas, &str, limit,
                                      base_off == 0u ? base_ptr : wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)base_off),
                                      base_wty, wf_b1_opt_mfl_fast(fc->opt, base_oty)))
    {
        // `{ "text" }` or `{ ("text"), }` for an array of characters.
    }
    else
    {
        WfB1InitLevel lv[LEVELS];
        uint32_t top = 0u;
        bool designated = false;
        const uint32_t note_from = eng->init_note_from;
        const uint32_t note_count = eng->init_note_count;
        eng->init_note_from = note_count;
        const bool note_inner = eng->init_note_inner;
        eng->init_note_inner = false;
        const uint32_t whole_lo = eng->init_whole_lo;
        const uint32_t whole_hi = eng->init_whole_hi;
        eng->init_whole_hi = 0u;
        lv[0] = wf_sink_init_level(fc, base_wty, base_oty, 0u);
        p += 1u;
        while (p + 1u < end && wf_b1_ok(fc))
        {
            uint32_t range = 1u;
            bool named = false; // by a designator: its braces are the member's own, not those of an anonymous one around it
            if (kinds[p] == WF_TOK_DOT || kinds[p] == WF_TOK_LBRACKET || (kinds[p] == WF_TOK_IDENT && kinds[p + 1u] == WF_TOK_COLON))
            {
                designated = true;
                named = true;
                top = wf_sink_init_designators(fc, lv, LEVELS, top != 0u, &p, end, &range);
            }
            while (top != 0u && wf_sink_init_ended(&lv[top]))
            {
                top -= 1u;
                wf_sink_init_step(fc, &lv[top]);
            }
            if (!wf_b1_ok(fc))
            {
                break;
            }
            if (wf_sink_init_ended(&lv[top]))
            {
                p = wf_list_value_end_cold(kinds, p, end - 1u); // too many values
                fc->unread = true;
            }
            else
            {
                uint32_t oty = 0u;
                uint32_t off = 0u;
                uint32_t wty = wf_sink_init_current(fc, &lv[top], &oty, &off);
                if (BUSTER_UNLIKELY(!named && lv[top].seen_hi != 0u && lv[top].sid != 0u && wf_field_in_union(&eng->struct_fields[lv[top].next])) &&
                    wf_sink_init_union_switch(eng, &lv[top], lv[top].next))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a value that changes a union's member");
                }
                const uint32_t stride = lv[top].stride;
                const uint32_t member = kinds[p] == WF_TOK_LBRACE && !named ? wf_sink_init_anon_member(fc, &lv[top], &off) : 0u;
                wty = member != 0u ? member : wty;
                if (kinds[p] == WF_TOK_LBRACE)
                {
                    const uint32_t size = wf_type_byte_size(eng, wty);
                    const bool pass_run = run != NULL && !designated && range == 1u && wf_sink_ty_is_aggregate(wty) &&
                                          !wf_ty_is_vector(eng, wty) && !lv[top].is_volatile &&
                                          (wf_b1_opt_mfl_fast(fc->opt, oty) & BUSTER_WF_IR_F_VOLATILE) == 0u &&
                                          base_off + off + size <= run->base_size;
                    if (pass_run)
                    {
                        p = wf_sink_lower_brace_init_ex(sink, run->base_ptr, wty, oty, p, limit, depth + 1u, run,
                                                        base_off + off);
                    }
                    else
                    {
                        if (run != NULL)
                        {
                            wf_sink_const_run_flush(fc, run, false);
                            wf_sink_const_run_ensure_fill(fc, run);
                        }
                        const uint32_t ptr = wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)(base_off + off));
                        if (designated && wf_sink_ty_is_aggregate(wty))
                        {
                            // An earlier value for this subobject may have been stored, and none of it stays.
                            wf_sink_zero_mem(fc, ptr, size, 1u);
                        }
                        uint32_t sub_oty = oty;
                        if (lv[top].is_volatile && fc->opt != NULL)
                        {
                            sub_oty = sub_oty != 0u
                                          ? wf_opt_add_quals(fc->opt, sub_oty, BUSTER_WF_OPT_Q_VOLATILE, 0u, 0u)
                                          : wf_opt_volatile_type_cold(eng, fc->opt, wf_type_qualify(eng, wf_type_make(wf_ty_strip_bitfield(wty), 0u), BUSTER_WF_TYPE_VOLATILE));
                        }
                        p = wf_sink_lower_brace_init_ex(sink, ptr, wty, sub_oty, p, limit, depth + 1u, NULL, 0u);
                        const uint16_t rep_vfl = (uint16_t)((lv[top].is_volatile ? BUSTER_WF_IR_F_VOLATILE : 0u) |
                                                            (wf_b1_opt_mfl_fast(fc->opt, sub_oty) & BUSTER_WF_IR_F_VOLATILE));
                        for (uint32_t k = 1u; k < range && wf_b1_ok(fc); k += 1u)
                        {
                            const uint32_t to = wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)(base_off + off) + (int64_t)k * stride);
                            const uint32_t bytes = wf_b1_emit_iconst(fc, WF_IR_TY_I64, size);
                            (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, rep_vfl, to, ptr, bytes,
                                                     wf_ir_aux_pack(0u, wf_ir_aux_hi(wf_b1_copy_size(fc, wty))), 0u,
                                                     wf_ir_meta_pack(1u, 0u));
                        }
                    }
                    if (wf_sink_ty_is_aggregate(wty))
                    {
                        wf_sink_init_whole(eng, lv, top, off, size * range);
                        eng->init_note_inner = eng->init_note_inner || member != 0u;
                    }
                }
                else
                {
                    // The value goes to the first subobject that takes it, inside the ones whose braces were left out.
                    const bool text = wf_b1d_str_is_whole(eng, p, end);
                    WfB1Val v = wf_b1_v_none();
                    bool evaluated = false;
                    bool stored = false;
                    bool checked_const = false;
                    bool is_const = false;
                    uint64_t cval = 0u;
                    uint32_t cnext = p;
                    while (!stored && wf_b1_ok(fc))
                    {
                        const bool is_arr = (wty & BUSTER_WF_TY_ARRAY) != 0u;
                        if (run != NULL && !evaluated && !text && !is_arr)
                        {
                            if (!checked_const)
                            {
                                is_const = wf_sink_try_const_int(fc, p, end - 1u, &cval, &cnext);
                                checked_const = true;
                            }
                            if (is_const && !lv[top].is_volatile && wf_sink_is_plain_int_scalar(fc, wty, oty) &&
                                (range == 1u || stride == (1u << (wty & 3u))) &&
                                base_off + off + (range - 1u) * stride + (1u << (wty & 3u)) <= run->base_size)
                            {
                                wf_sink_const_run_add(fc, run, base_off + off, wty, oty, cval, range, stride);
                                p = cnext;
                                stored = true;
                                continue;
                            }
                        }
                        if (run != NULL && (text || (!is_arr && (!is_const || !wf_sink_ty_is_aggregate(wty)))))
                        {
                            wf_sink_const_run_flush(fc, run, false);
                            wf_sink_const_run_ensure_fill(fc, run);
                        }
                        const uint32_t ptr = text && is_arr ? wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)(base_off + off)) : 0u;
                        if (!evaluated && !text && !is_arr && !(is_const && wf_sink_ty_is_aggregate(wty)))
                        {
                            v = wf_sink_eval_expr_val(sink, p, 0u, &p);
                            evaluated = true;
                            (void)(wf_b1_is_atomic_memory(eng, v.wf_ty) && wf_b1_refuse_type(fc, v.wf_ty));
                            if (range > 1u && wf_b1_ok(fc))
                            {
                                const uint32_t from = wf_b1_v_kind(v) == WF_B1_V_FN_SYM ? wf_b1_fn_ptr_type(fc, v) : v.wf_ty;
                                v = wf_b1_make_rval(wf_b1_materialize_rval(fc, v), from, wf_b1_v_opt_ty(v));
                            }
                        }
                        const bool vectors = evaluated && wf_ty_is_vector(eng, wty) && wf_ty_is_vector(eng, v.wf_ty);
                        const bool same = vectors || (evaluated && wf_b1_wfty_is_agg_val(eng, v.wf_ty) &&
                                                      ((v.wf_ty ^ wty) & (BUSTER_WF_TY_SID_MASK | BUSTER_WF_TY_STRUCT)) == 0u);
                        const uint16_t item_vfl = lv[top].is_volatile ? BUSTER_WF_IR_F_VOLATILE : 0u;
                        if (text && is_arr && range == 1u &&
                            wf_sink_try_str_arr_init(fc, kinds, datas, &p, limit, ptr, wty, (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, oty) | item_vfl)))
                        {
                            stored = true;
                        }
                        else if (wf_sink_ty_is_aggregate(wty) && !same)
                        {
                            if (top + 1u >= LEVELS || range > 1u)
                            {
                                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "an initializer list nested too deep");
                            }
                            else
                            {
                                top += 1u;
                                lv[top] = wf_sink_init_level(fc, wty, oty, off);
                                lv[top].is_volatile = lv[top].is_volatile || lv[top - 1u].is_volatile;
                                if (wf_sink_init_ended(&lv[top]))
                                {
                                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a value for an empty aggregate");
                                }
                                else
                                {
                                    wty = wf_sink_init_current(fc, &lv[top], &oty, &off);
                                }
                            }
                        }
                        else
                        {
                            if (!evaluated)
                            {
                                v = wf_sink_eval_expr_val(sink, p, 0u, &p);
                            }
                            for (uint32_t k = 0u; k < range && wf_b1_ok(fc); k += 1u)
                            {
                                wf_sink_init_store_mfl(fc, wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)(base_off + off) + (int64_t)k * stride), wty, oty, item_vfl, v);
                            }
                            if (same)
                            {
                                wf_sink_init_whole(eng, lv, top, off, wf_type_byte_size(eng, wty) * range);
                            }
                            stored = true;
                        }
                    }
                }
                if (member == 0u)
                {
                    lv[top].next += range - 1u;
                    wf_sink_init_step(fc, &lv[top]);
                }
            }
            wf_expect(eng, p + 1u >= end || kinds[p] == WF_TOK_COMMA, p);
            p = p < end && kinds[p] == WF_TOK_COMMA ? p + 1u : p;
        }
        eng->init_note_inner = note_inner;
        eng->init_whole_lo = whole_lo;
        eng->init_whole_hi = whole_hi;
        eng->init_note_from = note_from;
        wf_init_note_rewind(eng, note_count);
    }
    if (own_run)
    {
        if (wf_b1_ok(fc))
        {
            wf_sink_const_run_flush(fc, &local_run, true);
        }
        else if (local_run.buf != NULL)
        {
            fc->ssa->scratch.used = local_run.scratch_mark;
            local_run.buf = NULL;
        }
        if (local_run.has_fill && wf_b1_ok(fc) && fc->ssa->cur_bb == local_run.fill_bb)
        {
            wf_sink_drop_fill(fc, base_ptr, zeroed, local_run.fill_row);
        }
    }
    else if (zeroed != 0u && wf_b1_ok(fc) && fc->ssa->cur_bb == fill_bb)
    {
        wf_sink_drop_fill(fc, base_ptr, zeroed, fill);
    }
    eng->init_note_inner = depth == 0u ? outer_inner : eng->init_note_inner;
    return end;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_lower_brace_init(WfB1SinkCtx* sink, uint32_t base_ptr, uint32_t base_wty, uint32_t base_oty,
                                         uint32_t p, uint32_t limit, uint32_t depth)
{
    return wf_sink_lower_brace_init_ex(sink, base_ptr, base_wty, base_oty, p, limit, depth, NULL, 0u);
}

// Another object of type WTY in the frame, or PTR if there's no room for one.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_object_beside(WfB1FnCtx* fc, uint32_t ptr, uint32_t wty)
{
    const uint16_t align = (uint16_t)wf_b1_pow2_align(wf_type_align(fc->eng, wty));
    const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, wf_b1_ir_ty_from_wfty(fc->eng, wty), true, true, wf_type_byte_size(fc->eng, wty), align);
    if (vid == UINT32_MAX)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "a place for an initializer list");
    }
    return vid == UINT32_MAX ? ptr : wf_opt_ssa_var_addr(fc->ssa, vid);
}

// Lowers the initializer list at P for the object of type WTY at PTR. As in wf_init_place_cold, a list that may read the object from the last time
// makes its own beside it, and the copy comes last (#6323).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_lower_list(WfB1SinkCtx* sink, uint32_t ptr, uint32_t wty, uint32_t oty, uint32_t p, uint32_t limit)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t size = wf_type_byte_size(fc->eng, wty);
    const bool again = BUSTER_UNLIKELY(fc->lbl_count != 0u) && size != 0u && wf_jump_copy_cold(fc->eng, p, limit);
    const uint32_t made = again ? wf_sink_object_beside(fc, ptr, wty) : ptr;
    p = wf_sink_lower_brace_init(sink, made, wty, oty, p, limit, 0u);
    if (made != ptr && wf_b1_ok(fc))
    {
        const uint32_t bytes = wf_b1_emit_iconst(fc, WF_IR_TY_I64, size);
        (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, oty) & BUSTER_WF_IR_F_VOLATILE),
                                 ptr, made, bytes, wf_ir_aux_pack(0u, wf_ir_aux_hi(wf_b1_copy_size(fc, wty))), 0u,
                                 wf_ir_meta_pack(wf_b1_copy_align(fc, wty), 0u));
    }
    return p;
}

// Lowers a local's initializer at P, into its zero-filled or unset object at PTR.
static uint32_t wf_sink_lower_init(WfB1SinkCtx* sink, uint32_t ptr, uint32_t wty, uint32_t oty, uint32_t p, uint32_t limit)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    if (p < limit && kinds[p] == WF_TOK_LBRACE)
    {
        p = wf_sink_lower_list(sink, ptr, wty, oty, p, limit);
    }
    else if (!wf_sink_try_str_arr_init(fc, kinds, fc->eng->tok_data, &p, limit, ptr, wty, wf_b1_opt_mfl_fast(fc->opt, oty)))
    {
        if (BUSTER_UNLIKELY((wty & BUSTER_WF_TY_ARRAY) != 0u))
        {
            // GNU C's compound literal of the array's type, or a mistake (#6192): -O0 tells which, and has the code for the first.
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an array initialized from an expression");
        }
        const WfB1Val v = wf_b1_ok(fc) ? wf_sink_eval_expr_val(sink, p, 0u, &p) : wf_b1_v_none();
        if (wf_b1_ok(fc))
        {
            wf_sink_init_store(fc, ptr, wty, oty, v);
        }
    }
    return p;
}

// The prefix of a 64-token word ending at LAST, inclusive.
static inline uint64_t wf_b1_vla_prefix(uint32_t start, uint32_t last)
{
    const uint32_t n = last < start ? 0u : last - start + 1u;
    return _bzhi_u64(UINT64_MAX, n < 64u ? n : 64u);
}

// The IR releases stack space only at return. Mark tokens inside a block that can repeat or crossed by
// a backward jump. As before, even a possible name: counts in this conservative choice of reader. The
// semantic checks use the grammar instead. A VLA kept as a pointer also rules out whole-array uses.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_vla_uses(WfEngine* eng, WfJumpFacts* j)
{
    j->repeats_known = true;
    if (j->repeat == NULL)
    {
        j->repeat = (uint64_t*)wf_slab_alloc(&eng->slab, BUSTER_WF_TILE_WORDS * sizeof(uint64_t), 64u);
    }
    if (j->repeat == NULL || j->end > BUSTER_WF_TILE_MAX)
    {
        wf_fail_cold(eng, "jump repetition table capacity exceeded");
    }
    else
    {
        const WfTile* const tile = eng->tile;
        const uint8_t* const kinds = tile->kind;
        const uint32_t* const datas = tile->data;
        const uint32_t end = j->end;
        uint32_t back = j->computed;
        uint32_t parens[257] = { 0 };
        bool repeats[256] = { false };
        bool looping = false;
        for (uint32_t i = 1u; i < end; i += 64u)
        {
            const uint32_t n = end - i < 64u ? end - i : 64u;
            BUSTER_WF_JUMP_COUNT(eng, jump_scope_tokens, n);
            const __mmask64 in = _bzhi_u64(UINT64_MAX, n);
            const __m512i k = _mm512_maskz_loadu_epi8(in, kinds + i);
            const __m512i prev = _mm512_maskz_loadu_epi8(in, kinds + i - 1u);
            const __m512i next = _mm512_maskz_loadu_epi8(in, kinds + i + 1u);
            const uint64_t names = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_IDENT));
            const uint64_t labels = j->last == 0u ? 0u : _mm512_mask_cmpeq_epi8_mask(names, next, _mm512_set1_epi8(WF_TOK_COLON));
            const uint64_t whole = _mm512_mask_cmpneq_epi8_mask(names, next, _mm512_set1_epi8(WF_TOK_LBRACKET)) &
                                   (_mm512_cmpeq_epi8_mask(prev, _mm512_set1_epi8(WF_TOK_AMP)) |
                                    _mm512_cmpeq_epi8_mask(prev, _mm512_set1_epi8(WF_TOK_LPAREN)) |
                                    _mm512_cmpeq_epi8_mask(prev, _mm512_set1_epi8((char)WF_TOK_KW_SIZEOF)) |
                                    _mm512_cmpeq_epi8_mask(prev, _mm512_set1_epi8((char)WF_TOK_KW_ALIGNOF)));
            uint64_t events = labels | whole | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LPAREN)) |
                              _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_LBRACE)) |
                              _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8(WF_TOK_RBRACE));
            uint64_t blocks = looping ? UINT64_MAX : 0u;
            uint64_t jumps = wf_b1_vla_prefix(i, back);
            while (events != 0u)
            {
                BUSTER_WF_JUMP_COUNT(eng, jump_steps, 1u);
                const uint32_t t = i + (uint32_t)_tzcnt_u64(events);
                const uint64_t bit = events & -events;
                const uint32_t pd = tile->paren_depth[t];
                if (kinds[t] == WF_TOK_LPAREN)
                {
                    parens[pd] = t;
                }
                else if (kinds[t] == WF_TOK_IDENT)
                {
                    const uint8_t outer = t > 1u ? kinds[t - 2u] : WF_TOK_EOF;
                    if ((bit & whole) != 0u && (kinds[t - 1u] != WF_TOK_LPAREN || outer == WF_TOK_AMP || outer == WF_TOK_LPAREN ||
                                                outer == WF_TOK_KW_TYPEOF || outer == WF_TOK_KW_SIZEOF || outer == WF_TOK_KW_ALIGNOF))
                    {
                        wf_jump_name_cold(eng, datas[t])->whole = t;
                    }
                    if ((bit & labels) != 0u)
                    {
                        const uint32_t last = wf_jump_name_cold(eng, datas[t])->last;
                        back = last > back ? last : back;
                        jumps |= wf_b1_vla_prefix(i, back) & (-bit ^ bit);
                    }
                }
                else
                {
                    const uint32_t bd = tile->brace_depth[t];
                    if (kinds[t] == WF_TOK_LBRACE)
                    {
                        // A plain block, possibly behind one if, does not itself repeat.
                        const uint32_t open = parens[pd + 1u];
                        const bool after_if = kinds[t - 1u] == WF_TOK_RPAREN && open > 1u && kinds[open - 1u] == WF_TOK_KW_IF;
                        const uint8_t prior = after_if ? kinds[open - 2u] : kinds[t - 1u];
                        const bool plain = prior == WF_TOK_SEMI || prior == WF_TOK_LBRACE || prior == WF_TOK_RBRACE;
                        repeats[bd] = !plain || bd == 0u || repeats[bd - 1u];
                    }
                    looping = repeats[bd];
                    blocks = (blocks & (bit - 1u)) | (looping ? -bit : 0u);
                }
                events = _blsr_u64(events);
            }
            j->repeat[i >> 6] = blocks | jumps;
        }
    }
}

BUSTER_WF_COLD
static bool wf_b1_lowers_vla(WfEngine* eng, uint32_t id, uint32_t p)
{
    WfJumpFacts* const j = wf_jump_origins_cold(eng);
    if (!j->repeats_known)
    {
        wf_b1_vla_uses(eng, j);
    }
    const uint32_t bit = p - 1u;
    return j->repeat != NULL && p != 0u && p < j->end && j->end <= BUSTER_WF_TILE_MAX &&
           ((j->repeat[bit >> 6] >> (bit & 63u)) & 1u) == 0u && wf_jump_name_cold(eng, id)->whole < p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_local_decl_special_cold(WfB1SinkCtx* sink, const WfB1dDeclSpec* ds, const WfB1dDeclarator* d,
                                                uint32_t p, uint32_t body_end, bool has_init, uint32_t req_align, bool for_init)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const uint32_t v_wty = d->wf_ty;
    const uint32_t v_oty = d->opt_ty;
    const uint32_t v_id = d->name_id;
    const uint32_t own_align = wf_align_code(fc->decl_align);
    if (has_init && (ds->is_typedef || ds->is_extern || d->is_fn_proto || d->is_vla))
    {
        wf_expect(eng, false, p - 1u);
    }
    else if (d->is_fn_proto && d->params != 0u && kinds[d->params + 1u] == WF_TOK_IDENT && !wf_sink_is_decl_ident(sink, datas[d->params + 1u]))
    {
        wf_b1_error(eng, BUSTER_WF_NAMES_ALONE);
    }
    else if (d->is_vla && (ds->is_static || ds->is_extern || ds->is_thread_local))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variable length array that isn't automatic");
    }
    else if (ds->is_typedef && d->is_vla)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a typedef of a variable length array");
    }
    else if (ds->is_typedef)
    {
        if (v_id != 0u)
        {
            const WfType declared = wf_type_make(v_wty, d->code);
            const WfType named = d->is_fn_proto ? wf_type_function_of(eng, declared, d->fnptr_ty) : wf_type_of_typedef(eng, declared, fc->decl_align);
            wf_b1_loc_push(fc, v_id, wf_bind_typedef(eng, named, fc->decl_align), named.code, UINT32_MAX, UINT32_MAX, named.word,
                           d->is_fn_proto ? 0u : v_oty, BUSTER_WF_B1_LOC_TYPEDEF);
        }
    }
    else if (wf_ty_is_fn_type(v_wty))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local function declaration through a typedef");
    }
    else if (d->is_fn_proto && d->params != 0u && v_id != 0u && v_id <= eng->ident_count && !wf_b1d_is_local_ident(fc->mc, v_id) && eng->binds[v_id] == 0u)
    {
        wf_declare_block_fn_cold(eng, v_id, wf_bind_block_proto_cold(eng, v_id, v_wty, d->params, body_end), d->code, fc->decl_at);
    }
    else if (d->is_fn_proto && (v_id == 0u || v_id > eng->ident_count || wf_b1d_is_local_ident(fc->mc, v_id) ||
                                wf_bind_sym_kind(eng->binds[v_id]) != WF_SYM_FUNC))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local declaration of a function with no earlier one");
    }
    else if (d->is_fn_proto && d->params != 0u && kinds[d->params + 1u] != WF_TOK_RPAREN && !wf_fn_has_prototype_cold(eng, v_id))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local declaration that gives a function its prototype");
    }
    else if (ds->is_extern || d->is_fn_proto)
    {
        if (d->is_fn_proto && v_id != 0u && v_id <= eng->ident_count)
        {
            wf_declare_block_fn_cold(eng, v_id, wf_bind_block_proto_cold(eng, v_id, v_wty, d->params, body_end), d->code, fc->decl_at);
            fc->mc->ident_fn_cache[v_id] = 0u;
        }
        else if (v_id != 0u && !d->is_fn_proto)
        {
            const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, v_id, false, WF_IR_TY_PTR);
            if (ds->is_thread_local && sym != BUSTER_WF_IR_SYM_NONE)
            {
                wf_b1_mark_thread_local(fc->mc, sym);
            }
            const bool outer_static = wf_b1d_is_local_ident(fc->mc, v_id) && (fc->mc->loc_fast[v_id].aux & BUSTER_WF_B1_LOC_STATIC) != 0u;
            const uint32_t earlier = outer_static ? wf_own_align_code_cold(eng, v_id) : wf_object_align_code(eng, v_id);
            const WfType whole = wf_declare_block_object_cold(eng, v_id, wf_type_make(v_wty, d->code), ds->is_thread_local);
            // Only what a block declares with linkage has this binding there (wf_local_is_linked).
            (void)wf_b1_refuse_type(fc, whole.word);
            wf_b1_loc_push(fc, v_id, wf_bind_sym(ds->is_thread_local ? WF_SYM_TLS : WF_SYM_GLOBAL_DATA, whole.word), whole.code, UINT32_MAX, sym, whole.word, v_oty, 2u);
            wf_note_own_align(eng, own_align > earlier ? own_align : earlier);
        }
    }
    else if (ds->is_static)
    {
        wf_check_object_type(eng, v_wty, BUSTER_WF_INCOMPLETE_OBJECT);
        if (d->no_size && !has_init)
        {
            wf_fail_cold(eng, BUSTER_WF_INCOMPLETE_OBJECT);
        }
        uint32_t init_s = p;
        uint32_t init_e = p;
        if (has_init)
        {
            if (p < body_end && kinds[p] == WF_TOK_LBRACE)
            {
                p = wf_b1d_skip_balanced(kinds, p, body_end, WF_TOK_LBRACE, WF_TOK_RBRACE);
            }
            else
            {
                // Its own `,` or `;` ends it, not one in a compound literal or in a type (#6168).
                const uint8_t* const bdepths = eng->tile->brace_depth;
                uint32_t semi = p;
                while (semi < body_end && !(kinds[semi] == WF_TOK_SEMI && bdepths[semi] == bdepths[p]))
                {
                    semi += 1u;
                }
                p = wf_list_value_end_cold(kinds, p, semi);
            }
            init_e = p;
        }
        if (has_init && ds->is_thread_local && wf_b1d_init_has_blockaddr(kinds, init_s, init_e))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a thread-local table of labels");
        }
        else
        {
            uint32_t final_wty = v_wty;
            WfTypeCode final_code = d->code;
            const uint32_t sym = wf_b1d_add_static_local_global(fc, kinds, datas, v_id, &final_wty, &final_code,
                                                                has_init, init_s, init_e, req_align);
            if (v_id != 0u && sym != BUSTER_WF_IR_SYM_NONE)
            {
                if (ds->is_thread_local)
                {
                    wf_b1_mark_thread_local(fc->mc, sym);
                }
                wf_b1_loc_bind(fc, v_id, UINT32_MAX, sym, final_wty, final_code, v_oty, 2u);
                wf_note_own_align(eng, own_align);
            }
        }
    }
    else if (d->is_vla && (for_init || !wf_b1_lowers_vla(eng, v_id, d->vla_expr_s)))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an array of variable length that isn't kept as a pointer until the function returns");
    }
    else if (d->is_vla)
    {
        // A for-initializer already selected the ordinary reader above.
        (void)wf_check_jumps_into_cold(eng, d->vla_expr_s, 0u);
        uint32_t vp = d->vla_expr_s;
        const WfB1Val cnt_v = wf_sink_eval_expr_val(sink, vp, 0x40u, &vp);
        wf_expect(eng, vp == d->vla_expr_e, vp);
        if (BUSTER_UNLIKELY((cnt_v.wf_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_FLOAT)) != 0u ||
                            wf_ty_is_ldouble(cnt_v.wf_ty) || wf_b1_v_kind(cnt_v) == WF_B1_V_FN_SYM))
        {
            wf_b1_invalid(eng, "the size of an array is not an integer");
        }
        uint32_t cnt64 = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, cnt_v), cnt_v.wf_ty, wf_ty_scalar(3u, true));
        const uint32_t esz = d->vla_elem_sz != 0u ? d->vla_elem_sz : 1u;
        uint32_t bytes_id = cnt64;
        if (esz > 1u)
        {
            const uint32_t sc = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)esz);
            bytes_id = wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, cnt64, sc);
        }
        const uint32_t elem_align = wf_b1_pow2_align(wf_type_align(eng, wf_ty_deref_ext(eng, v_wty)));
        const uint32_t align = req_align > elem_align ? req_align : elem_align;
        if (align > 16u)
        {
            bytes_id = wf_b1_emit_op2(fc, WF_IR_OP_ADD, WF_IR_TY_I64, bytes_id,
                                      wf_b1_emit_iconst(fc, WF_IR_TY_I64, align - 16u));
        }
        uint32_t aptr = wf_b1_emit_checked(fc, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, bytes_id,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                           wf_ir_aux_pack(0u, 16u), 0u, wf_ir_meta_pack(16u, 0u));
        aptr = wf_opt_ssa_round_up(fc->ssa, fc->ssa->cur_bb, aptr, align);
        const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, WF_IR_TY_PTR, false, false, 8u, 8u);
        if (vid != UINT32_MAX && wf_opt_ssa_write_var(fc->ssa, vid, aptr, 0u, 0u) && v_id != 0u)
        {
            wf_b1_loc_bind(fc, v_id, vid, UINT32_MAX, v_wty, d->code, v_oty, 1u);
            wf_note_own_align(eng, own_align);
        }
    }
    return p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfType wf_sink_local_decl_unsized_cold(WfB1SinkCtx* sink, WfType declared, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const WfType element = wf_type_element(eng, declared);
    const uint32_t cnt = wf_b1d_unsized_count(fc, eng->tok_kind, element.word, p, body_end);
    return wf_type_array_of(eng, element, cnt);
}

BUSTER_WF_OPT_B1_PROMO_OZ
static bool wf_sink_split_brace_init_ok(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t p,
                                        uint32_t limit, uint32_t sid, const WfB1StructSplit* sp)
{
    bool ok = false;
    if (p + 1u < limit && kinds[p] == WF_TOK_LBRACE)
    {
        if (kinds[p + 1u] == WF_TOK_RBRACE)
        {
            ok = true;
        }
        else if (kinds[p + 1u] == WF_TOK_INT && datas[p + 1u] == 0u &&
                 ((p + 2u < limit && kinds[p + 2u] == WF_TOK_RBRACE) ||
                  (p + 3u < limit && kinds[p + 2u] == WF_TOK_COMMA && kinds[p + 3u] == WF_TOK_RBRACE)))
        {
            ok = true;
        }
        else if (sp->has_nested == 0u)
        {
            uint32_t q = p + 1u;
            uint32_t depth = 0u;
            uint32_t cur_f = 0u;
            uint32_t nitems = 0u;
            bool at_start = true;
            bool valid = true;
            while (q < limit && valid)
            {
                const uint8_t k = kinds[q];
                if (depth == 0u && k == WF_TOK_RBRACE)
                {
                    break;
                }
                if (depth == 0u && at_start)
                {
                    if (k == WF_TOK_LBRACE || k == WF_TOK_LBRACKET || k == WF_TOK_COMMA)
                    {
                        valid = false;
                        break;
                    }
                    if (k == WF_TOK_DOT)
                    {
                        if (q + 3u >= limit || kinds[q + 1u] != WF_TOK_IDENT || kinds[q + 2u] != WF_TOK_ASSIGN)
                        {
                            valid = false;
                            break;
                        }
                        const uint32_t fid = datas[q + 1u];
                        uint32_t hit = UINT32_MAX;
                        uint32_t idx = 0u;
                        for (uint32_t fi = eng->structs[sid].first_field; fi != 0u;
                             fi = eng->struct_fields[fi].next_field)
                        {
                            if (eng->struct_fields[fi].field_id == fid)
                            {
                                hit = idx;
                                break;
                            }
                            idx += 1u;
                        }
                        if (hit == UINT32_MAX || hit >= (uint32_t)sp->nfields)
                        {
                            valid = false;
                            break;
                        }
                        cur_f = hit;
                        q += 3u;
                        if (q >= limit || kinds[q] == WF_TOK_LBRACE || kinds[q] == WF_TOK_RBRACE ||
                            kinds[q] == WF_TOK_COMMA)
                        {
                            valid = false;
                            break;
                        }
                    }
                    else if (k == WF_TOK_IDENT && q + 1u < limit && kinds[q + 1u] == WF_TOK_COLON)
                    {
                        valid = false;
                        break;
                    }
                    if (cur_f >= (uint32_t)sp->nfields || nitems >= 16u)
                    {
                        valid = false;
                        break;
                    }
                    nitems += 1u;
                    cur_f += 1u;
                    at_start = false;
                    continue;
                }
                if (k == WF_TOK_LPAREN || k == WF_TOK_LBRACKET || k == WF_TOK_LBRACE)
                {
                    depth += 1u;
                }
                else if (k == WF_TOK_RPAREN || k == WF_TOK_RBRACKET || k == WF_TOK_RBRACE)
                {
                    if (depth == 0u)
                    {
                        valid = false;
                        break;
                    }
                    depth -= 1u;
                }
                else if (depth == 0u && k == WF_TOK_COMMA)
                {
                    at_start = true;
                }
                q += 1u;
            }
            ok = valid && q < limit && kinds[q] == WF_TOK_RBRACE && depth == 0u;
        }
    }
    return ok;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_sink_init_split_brace_cold(WfB1SinkCtx* sink, uint32_t vid, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    const WfOptSsaVar sv = ssa->vars[vid];
    const uint32_t sid = wf_b1_split_sid_from_key(fc->mc, sv.alloca_off);
    const uint32_t base_vid = sv.alloca_inst;
    const WfB1StructSplit* const sp = wf_b1_split_from_key(fc->mc, sv.alloca_off);
    const uint32_t nf = sp->nfields;

    if (p + 1u < body_end && kinds[p + 1u] == WF_TOK_RBRACE)
    {
        p += 2u;
        for (uint32_t k = 0u; k < nf && wf_b1_ok(fc); k += 1u)
        {
            const uint32_t z = wf_b1_emit_zero_const_cold(fc, sp->ir_ty[k]);
            if (wf_b1_ok(fc) && !wf_opt_ssa_write_var(ssa, base_vid + k, z, 0u, 0u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
            }
        }
    }
    else if (p + 2u < body_end && kinds[p + 1u] == WF_TOK_INT && datas[p + 1u] == 0u &&
             (kinds[p + 2u] == WF_TOK_RBRACE ||
              (p + 3u < body_end && kinds[p + 2u] == WF_TOK_COMMA && kinds[p + 3u] == WF_TOK_RBRACE)))
    {
        p += kinds[p + 2u] == WF_TOK_RBRACE ? 3u : 4u;
        for (uint32_t k = 0u; k < nf && wf_b1_ok(fc); k += 1u)
        {
            const uint32_t z = wf_b1_emit_zero_const_cold(fc, sp->ir_ty[k]);
            if (wf_b1_ok(fc) && !wf_opt_ssa_write_var(ssa, base_vid + k, z, 0u, 0u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
            }
        }
    }
    else
    {
        uint8_t written[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
        memset(written, 0, sizeof(written));
        uint32_t cur_f = 0u;
        p += 1u;
        while (p < body_end && kinds[p] != WF_TOK_RBRACE && wf_b1_ok(fc))
        {
            if (kinds[p] == WF_TOK_DOT)
            {
                const uint32_t fid = datas[p + 1u];
                uint32_t idx = 0u;
                for (uint32_t fi = eng->structs[sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                {
                    if (eng->struct_fields[fi].field_id == fid)
                    {
                        cur_f = idx;
                        break;
                    }
                    idx += 1u;
                }
                p += 3u;
            }
            const WfB1Val iv = wf_sink_eval_expr_val(sink, p, 0u, &p);
            if (wf_b1_ok(fc) && cur_f < nf && !wf_b1_convert_invalid(fc, iv, sp->wf_ty[cur_f]))
            {
                const uint32_t rv = wf_opt_ssa_freeze_read(ssa, wf_b1_materialize_as(fc, iv, sp->wf_ty[cur_f]));
                if (wf_b1_ok(fc) && rv != BUSTER_WF_IR_VAL_NONE &&
                    !wf_opt_ssa_write_var(ssa, base_vid + cur_f, rv, 0u, 0u))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                }
                written[cur_f] = 1u;
            }
            cur_f += 1u;
            if (p < body_end && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            else if (p < body_end && kinds[p] != WF_TOK_RBRACE)
            {
                wf_b1_invalid(eng, "expected ',' or '}' in initializer");
            }
        }
        if (p < body_end && kinds[p] == WF_TOK_RBRACE)
        {
            p += 1u;
        }
        for (uint32_t k = 0u; k < nf && wf_b1_ok(fc); k += 1u)
        {
            if (written[k] == 0u)
            {
                const uint32_t z = wf_b1_emit_zero_const_cold(fc, sp->ir_ty[k]);
                if (wf_b1_ok(fc) && !wf_opt_ssa_write_var(ssa, base_vid + k, z, 0u, 0u))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                }
            }
        }
    }
    return p;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_sink_local_decl_split_init_cold(WfB1SinkCtx* sink, uint32_t vid, uint32_t v_wty, uint32_t v_oty,
                                                   uint16_t mfl, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    if (p < body_end && kinds[p] == WF_TOK_LBRACE)
    {
        p = wf_sink_init_split_brace_cold(sink, vid, p, body_end);
    }
    else
    {
        const WfB1Val iv = wf_sink_eval_expr_val(sink, p, 0u, &p);
        if (wf_b1_ok(fc))
        {
            const WfB1Val lval = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, v_wty, v_oty, mfl);
            (void)wf_b1_store_to_lval(fc, lval, iv);
        }
    }
    if (wf_b1_ok(fc))
    {
        wf_b1_ssa_var_declared_any(fc->ssa, vid);
    }
    return p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_local_decl_agg_init_cold(WfB1SinkCtx* sink, uint32_t vid, uint32_t v_wty, uint32_t v_oty,
                                                 uint16_t mfl, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    if (fc->ssa->vars[vid].is_stack_homed == 2u)
    {
        p = wf_sink_local_decl_split_init_cold(sink, vid, v_wty, v_oty, mfl, p, body_end);
    }
    else if (fc->ssa->vars[vid].is_stack_homed != 0u)
    {
        const uint32_t aptr = wf_opt_ssa_var_addr(fc->ssa, vid);
        p = wf_sink_lower_init(sink, aptr, v_wty, v_oty, p, body_end);
    }
    else if (wf_b1_ir_ty_from_wfty(fc->eng, v_wty) == WF_IR_TY_V128)
    {
        const WfB1Val iv = wf_sink_vector_list(sink, v_wty, 0u, &p, body_end);
        (void)wf_b1_store_to_lval(fc, wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, v_wty, v_oty, mfl), iv);
    }
    else
    {
        if (p < body_end && kinds[p] == WF_TOK_LBRACE)
        {
            p += 1u;
        }
        WfB1Val iv = (p < body_end && kinds[p] != WF_TOK_RBRACE)
                         ? wf_sink_eval_expr_val(sink, p, 0u, &p)
                         : wf_b1_make_imm_i(0, v_wty);
        if (p < body_end && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        if (p < body_end && kinds[p] == WF_TOK_RBRACE)
        {
            p += 1u;
        }
        const WfB1Val lval = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, v_wty, v_oty, mfl);
        (void)wf_b1_store_to_lval(fc, lval, iv);
    }
    return p;
}

BUSTER_WF_OPT_B1_RARE_OZ
static uint32_t wf_sink_decl_at_or_split_cold(WfB1FnCtx* fc, uint32_t v_wty, uint32_t v_id, uint32_t p,
                                              uint32_t body_end, bool has_init, bool vol_at, uint32_t sz, uint16_t al,
                                              uint32_t* out_oty)
{
    uint32_t vid = UINT32_MAX;
    if (!vol_at && sz <= BUSTER_WF_B1_SPLIT_MAX_BYTES && fc->fn_desc->tok_count <= 512u)
    {
        if (v_id != 0u && fc->fn_desc->tok_count <= 192u && fc->split_fields_used < 6u &&
            (has_init || fc->fn_desc->tok_count <= 96u))
        {
            bool v_at = wf_is_addr_taken_fast(fc->eng, v_id);
            if (v_at)
            {
                const uint32_t dp = has_init ? p - 1u : p;
                if (dp < body_end && fc->eng->tile->brace_depth[dp] >= 2u)
                {
                    v_at = wf_b1_is_addr_taken_in_scope_cold(fc, v_id, dp, body_end);
                }
            }
            if (!v_at)
            {
                const uint8_t* const kinds = fc->eng->tok_kind;
                const uint32_t* const datas = fc->eng->tok_data;
                const WfB1StructSplit* const sp = wf_b1_get_struct_split(fc, v_wty);
                const uint32_t sid = (v_wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const uint32_t field_budget = fc->fn_desc->tok_count <= 96u ? 8u : 6u;
                if (sp != NULL && (uint32_t)fc->split_fields_used + (uint32_t)sp->nfields <= field_budget &&
                    (!has_init || p >= body_end || kinds[p] != WF_TOK_LBRACE ||
                     wf_sink_split_brace_init_ok(fc->eng, kinds, datas, p, body_end, sid, sp)))
                {
                    vid = wf_b1_decl_split_agg_cold(fc, sid, sp);
                    if (vid != UINT32_MAX)
                    {
                        *out_oty = fc->mc->split_opt_ty;
                    }
                }
            }
        }
        if (vid == UINT32_MAX && (v_wty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
        {
            const uint32_t sid = (v_wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            if (sid != 0u && sid <= fc->eng->struct_count &&
                (fc->eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_HAS_UNION) != 0u)
            {
                const uint32_t usz = fc->eng->structs[sid].size;
                if (usz >= 1u && usz <= 8u && (usz & (usz - 1u)) == 0u)
                {
                    fc->ssa->promo_flags |= BUSTER_WF_SSA_PF_SMALL_ALLOCA | BUSTER_WF_SSA_PF_SMALL_UNION;
                }
            }
        }
    }
    if (vid == UINT32_MAX)
    {
        vid = wf_opt_ssa_decl_local(fc->ssa, WF_IR_TY_AGG, true, vol_at, sz == 0u ? 1u : sz, al);
    }
    return vid;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_local_decl_list_cold(WfB1SinkCtx* sink, const WfB1dDeclSpec* ds, uint32_t spec_align,
                                             uint32_t p, uint32_t body_end, bool for_init)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    while (p < body_end && kinds[p] != WF_TOK_SEMI && wf_b1_ok(fc))
    {
        fc->decl_align = spec_align;
        fc->decl_alignas = ds->alignas_val;
        fc->decl_has_alignas = (ds->words & WF_SPEC_ALIGNAS) != 0u;
        fc->decl_at = p;
        const WfB1dDeclarator d =
            wf_b1d_parse_declarator(fc, kinds, datas, ds->wf_ty, ds->opt_ty, ds->code, &p, body_end);
        const uint32_t own = BUSTER_UNLIKELY((d.code & BUSTER_WF_TYPE_ROW) != 0u) && !d.is_fn_proto ? wf_type_alignment(eng, wf_type_make(d.wf_ty, d.code)) : 0u;
        const uint32_t req_align = fc->decl_align > own ? fc->decl_align : own;
        const uint32_t own_code = wf_align_code(fc->decl_align);
        uint8_t bound = 0u;
        if (BUSTER_UNLIKELY(p < body_end && kinds[p] == WF_TOK_KW_ASM))
        {
            // An integer or pointer with automatic storage: nothing else goes to the kernel in a register.
            const bool word = !(ds->is_typedef || ds->is_extern || ds->is_static || d.is_fn_proto || d.is_vla || wf_ty_is_fn_type(d.wf_ty)) && wf_asm_type_class(d.wf_ty) <= 3u;
            bound = word && fc->bound_count < sizeof(fc->bound_arg) ? wf_sink_read_register_cold(fc, &p, body_end) : 0u;
            if (bound == 0u)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local with an assembler name");
            }
        }
        if (BUSTER_UNLIKELY(!wf_b1_ok(fc)))
        {
            break;
        }
        uint32_t v_wty = d.wf_ty;
        if (BUSTER_UNLIKELY(d.name_id == 0u))
        {
            wf_b1_invalid(eng, "a declarator without a name");
        }
        if (BUSTER_UNLIKELY(wf_ty_is_fn_type(ds->wf_ty) && (v_wty & BUSTER_WF_TY_ARRAY) != 0u))
        {
            uint32_t element = v_wty;
            for (uint32_t aid = wf_ty_arr_id(element); (element & BUSTER_WF_TY_ARRAY) != 0u && aid != 0u && aid <= eng->arr_count; aid = wf_ty_arr_id(element))
            {
                element = eng->arr_info[aid].elem_type;
            }
            // The word of an array without a size is a pointer to its element with the mark of an array.
            const bool open = (element & BUSTER_WF_TY_ARRAY) != 0u;
            if (open ? (element & BUSTER_WF_TY_PTR_MASK) == (UINT32_C(1) << BUSTER_WF_TY_PTR_SHIFT) : wf_ty_is_fn_type(element))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an array of functions");
            }
        }
        uint32_t v_oty = d.opt_ty;
        const uint32_t v_id = d.name_id;
        const bool has_init = (p < body_end && kinds[p] == WF_TOK_ASSIGN);
        if (has_init)
        {
            p += 1u;
        }

        if (!ds->is_typedef && !d.is_fn_proto && !wf_ty_is_fn_type(v_wty))
        {
            if (BUSTER_UNLIKELY((ds->words & WF_SPEC_FUNCTION) != 0u) && wf_checks_on(eng))
            {
                wf_b1_error(eng, "inline or _Noreturn on something that isn't a function");
            }
            if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
            {
                (void)wf_type_byte_size(eng, v_wty);
                wf_check_half_float(eng, v_wty);
            }
        }
        if (BUSTER_UNLIKELY(ds->is_typedef || ds->is_extern || ds->is_static || d.is_fn_proto || d.is_vla ||
                            wf_ty_is_fn_type(v_wty)))
        {
            const bool function = d.is_fn_proto || wf_ty_is_fn_type(v_wty);
            if (BUSTER_UNLIKELY(for_init && !d.is_vla))
            {
                wf_b1_error(eng, BUSTER_WF_FOR_NO_OBJECT);
            }
            else if (BUSTER_UNLIKELY(function && ds->is_static))
            {
                wf_b1_error(eng, BUSTER_WF_BLOCK_STATIC_FN);
            }
            else if (BUSTER_UNLIKELY(function && (ds->words & WF_SPEC_ALIGNAS) != 0u))
            {
                wf_b1_error(eng, "_Alignas cannot be applied to a function");
            }
            else if (BUSTER_UNLIKELY(function && (ds->words & WF_SPEC_THREAD_LOCAL) != 0u))
            {
                wf_b1_error(eng, "_Thread_local on a function");
            }
            else if (BUSTER_UNLIKELY(function && (ds->words & (WF_SPEC_AUTO | WF_SPEC_REGISTER)) != 0u))
            {
                wf_b1_error(eng, "a function that a block declares has a storage class other than extern");
            }
            else if (!ds->is_typedef && !function && BUSTER_UNLIKELY(fc->decl_alignas != 0u))
            {
                const WfType check_t = d.is_vla ? wf_type_target(eng, wf_type_make(v_wty, d.code)) : wf_type_make(v_wty, d.code);
                wf_check_alignas_strict_cold(eng, fc->decl_alignas, fc->decl_align, check_t);
            }
            p = wf_sink_local_decl_special_cold(sink, ds, &d, p, body_end, has_init, req_align, for_init);
        }
        else
        {
            WfTypeCode v_code = d.code;
            if (BUSTER_UNLIKELY(d.is_unsized_arr))
            {
                if (has_init)
                {
                    const WfType sized = wf_sink_local_decl_unsized_cold(sink, wf_type_make(v_wty, v_code), p, body_end);
                    v_wty = sized.word;
                    v_code = sized.code;
                }
                else if (d.no_size)
                {
                    wf_fail_cold(eng, BUSTER_WF_INCOMPLETE_OBJECT);
                }
            }
            if (BUSTER_UNLIKELY(fc->decl_alignas != 0u))
            {
                wf_check_alignas_strict_cold(eng, fc->decl_alignas, fc->decl_align, wf_type_make(v_wty, v_code));
            }
            uint16_t mfl = 0u;
            uint32_t alias = 0u;
            wf_b1_extract_opt_mem_meta(fc->opt, v_oty, &mfl, &alias);
            const bool is_arr = (v_wty & BUSTER_WF_TY_ARRAY) != 0u;
            const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, v_wty);
            const bool is_agg = (ir_ty == WF_IR_TY_AGG) || is_arr;
            const bool at = is_agg || (v_id != 0u && (wf_is_addr_taken_fast(eng, v_id) ||
                                                      (ir_ty == WF_IR_TY_V128 && wf_b1_vec_ident_is_written(fc, v_id))));
            const bool vol_at = (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u || wf_b1_is_atomic(v_wty);
            const uint32_t sz = wf_type_byte_size(eng, v_wty);
            if (BUSTER_UNLIKELY((v_wty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
                                wf_ty_is_incomplete(eng, v_wty)))
            {
                wf_b1_error(eng, "a variable has an incomplete struct or union type");
            }
            if (BUSTER_UNLIKELY((v_wty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID))
            {
                wf_check_object_type(eng, v_wty, BUSTER_WF_INCOMPLETE_OBJECT);
            }
            const uint32_t own_align = wf_b1_pow2_align(wf_type_align(eng, v_wty));
            uint16_t al = (uint16_t)(req_align > own_align ? req_align : own_align);
            al = BUSTER_UNLIKELY(al > 16u) ? wf_b1_vec_ident_align(fc, v_id, v_wty, al) : al;
            const uint32_t vid = BUSTER_UNLIKELY(ir_ty == WF_IR_TY_AGG)
                                     ? wf_sink_decl_at_or_split_cold(fc, v_wty, v_id, p, body_end, has_init, vol_at, sz,
                                                                     al, &v_oty)
                                     : wf_opt_ssa_decl_local(fc->ssa, ir_ty, at, vol_at || is_arr, sz == 0u ? 1u : sz, al);
            if (BUSTER_UNLIKELY(vid == UINT32_MAX))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "local var cap exceeded");
                break;
            }
            if (BUSTER_LIKELY(v_id != 0u))
            {
                wf_b1_loc_bind(fc, v_id, vid, UINT32_MAX, v_wty, v_code, v_oty, 0u);
                wf_note_own_align(eng, own_code);
            }
            if (BUSTER_UNLIKELY(bound != 0u))
            {
                fc->bound_var[fc->bound_count] = vid;
                fc->bound_arg[fc->bound_count] = bound;
                fc->bound_count += 1u;
            }
            if (has_init)
            {
                if (BUSTER_UNLIKELY(is_agg || (p < body_end && kinds[p] == WF_TOK_LBRACE)))
                {
                    p = wf_sink_local_decl_agg_init_cold(sink, vid, v_wty, v_oty, mfl, p, body_end);
                }
                else
                {
                    const WfB1Val iv = wf_sink_eval_expr_val(sink, p, 0u, &p);
                    if (BUSTER_LIKELY(wf_b1_ok(fc)))
                    {
                        wf_sink_init_object(fc, WF_B1_V_VAR, vid, v_wty, v_oty, mfl, iv);
                        wf_opt_ssa_var_declared(fc->ssa, vid);
                    }
                }
            }
        }

        if (p < body_end && kinds[p] == WF_TOK_COMMA)
        {
            p += 1u;
        }
        else
        {
            break;
        }
    }
    return wf_sink_token(sink, p, WF_TOK_SEMI);
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_local_decl_slow_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool for_init)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    fc->decl_align = 0u;
    fc->decl_alignas = 0u;
    fc->decl_has_alignas = false;
    const WfB1dDeclSpec ds = wf_b1d_parse_decl_spec(fc, kinds, datas, &p, body_end, WF_SPEC_IN_BLOCK);
    const uint32_t spec_align = fc->decl_align;

    wf_expect(eng, ds.seen, p);
    if (ds.seen && wf_b1_ok(fc))
    {
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else
        {
            if (!ds.typed)
            {
                wf_b1_invalid(eng, "declarators without a type");
            }
            else if ((ds.words & (WF_SPEC_FUNCTION | WF_SPEC_STORAGE | WF_SPEC_ALIGNAS)) != 0u)
            {
                wf_spec_check_declarator_cold(eng, ds.words, p, body_end, ds.wf_ty, WF_SPEC_IN_BLOCK);
            }
            p = wf_sink_local_decl_list_cold(sink, &ds, spec_align, p, body_end, for_init);
        }
    }
    return p;
}

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_sink_local_decl(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool for_init)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    bool fast_ok = false;
    uint32_t out_p = p;

    if (BUSTER_LIKELY(p + 2u < body_end && (fc->opt == NULL || !fc->opt->cfg.strict_aliasing)))
    {
        uint32_t dp = p;
        bool is_const = (kinds[dp] == WF_TOK_KW_CONST && dp + 2u < body_end);
        if (is_const)
        {
            dp += 1u;
        }
        uint32_t base_wty = 0u;
        uint32_t base_oty = 0u;
        WfTypeCode base_code = 0u;
        const uint8_t k0 = kinds[dp];
        bool spec_ok = false;
        if (wf_spec_is_word(k0))
        {
            // Keywords alone, whose last can be a `const`.
            const WfSpecRun run = wf_spec_run(kinds + dp, body_end - dp);
            const uint32_t words = run.words | ((run.longs & (run.longs - 1u)) != 0u ? WF_SPEC_LONG2 : 0u);
            const uint32_t mix = words & WF_SPEC_MIX;
            const WfSpecType* const entry = wf_spec_type_entry(mix);
            const WfType type = wf_spec_type_of(entry);
            base_wty = type.word;
            base_code = type.code;
            is_const = is_const || (words & WF_SPEC_CONST) != 0u;
            dp += run.count;
            spec_ok = entry->mix == mix && (entry->type & BUSTER_WF_SPEC_QUICK) != 0u && (words & ~(uint32_t)(WF_SPEC_MIX | WF_SPEC_CONST)) == 0u &&
                      (uint32_t)__builtin_popcount(words) == run.count;
            if (BUSTER_UNLIKELY(base_code != 0u) && spec_ok && fc->opt != NULL)
            {
                base_oty = wf_opt_make_prim(fc->opt, wf_opt_spec_prim(words), 0u, 0u, 0u);
            }
        }
        else if (k0 == WF_TOK_KW_STRUCT || k0 == WF_TOK_KW_UNION)
        {
            if (dp + 2u < body_end && kinds[dp + 1u] == WF_TOK_IDENT && kinds[dp + 2u] != WF_TOK_LBRACE && kinds[dp + 2u] != WF_TOK_SEMI &&
                datas[dp + 1u] <= eng->ident_count)
            {
                const uint32_t sid = wf_tag_record_sid(eng->tag_struct_id[datas[dp + 1u]], k0 == WF_TOK_KW_UNION);
                if (sid != 0u)
                {
                    base_wty = BUSTER_WF_TY_STRUCT | ((sid & 0x1fffu) << BUSTER_WF_TY_ID_SHIFT);
                    dp += 2u;
                    spec_ok = true;
                }
            }
        }
        else if (k0 == WF_TOK_IDENT)
        {
            const uint32_t tid = datas[dp];
            if (tid != BUSTER_WF_AUTO_TYPE_KW_ID && wf_b1d_is_typedef_name(fc, tid) &&
                !wf_bind_typedef_is_aligned(eng->binds[tid]))
            {
                base_wty = wf_val_type(eng->binds[tid]);
                base_code = wf_ident_code(eng, tid);
                if (tid < fc->mc->ident_cap && (fc->mc->loc_fast[tid].aux & BUSTER_WF_B1_LOC_TYPEDEF) != 0u)
                {
                    base_oty = fc->mc->loc_fast[tid].aux >> 8;
                }
                else if (fc->opt != NULL && tid < fc->opt->ident_meta_cap)
                {
                    if (BUSTER_UNLIKELY(fc->opt->pending_decl_active != 0u))
                    {
                        wf_opt_materialize_ident_cold(eng, tid);
                    }
                    base_oty = fc->opt->ident_meta[tid].opt_ty;
                }
                if (base_oty != 0u && !wf_b1_opt_ty_needs_meta(fc->opt, base_oty))
                {
                    base_oty = 0u;
                }
                dp += 1u;
                spec_ok = (base_wty & BUSTER_WF_TY_ARRAY) == 0u && !wf_ty_is_fn_type(base_wty);
            }
        }
        if (spec_ok)
        {
            if (dp < body_end && kinds[dp] == WF_TOK_KW_CONST)
            {
                is_const = true;
                dp += 1u;
            }
            if (is_const)
            {
                base_code = wf_type_qualify(eng, wf_type_make(base_wty, base_code), BUSTER_WF_TYPE_CONST).code;
            }
            uint32_t q = dp;
            for (;;)
            {
                const uint32_t decl_start = q;
                fc->decl_at = q;
                WfType v_type = wf_type_make(base_wty, base_code);
                uint32_t v_oty = base_oty;
                while (q < body_end && kinds[q] == WF_TOK_STAR)
                {
                    v_type = wf_type_pointer_to(eng, v_type);
                    if (BUSTER_UNLIKELY(v_oty != 0u))
                    {
                        v_oty = wf_b1d_intern_opt_ptr(fc->opt, v_oty, 0u);
                    }
                    q += 1u;
                }
                const uint32_t v_wty = v_type.word;
                bool decl_ok = false;
                if (q + 1u < body_end && kinds[q] == WF_TOK_IDENT)
                {
                    const uint32_t v_id = datas[q];
                    const uint8_t ka = kinds[q + 1u];
                    const bool is_semi = (ka == WF_TOK_SEMI);
                    const bool is_comma = (ka == WF_TOK_COMMA);
                    const bool is_init = (ka == WF_TOK_ASSIGN && q + 2u < body_end && kinds[q + 2u] != WF_TOK_LBRACE);
                    if ((is_semi || is_comma || is_init) && v_id != 0u && wf_b1_opt_mfl_fast(fc->opt, v_oty) == 0u && !wf_b1_is_atomic(v_wty))
                    {
                        const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, v_wty);
                        if ((ir_ty >= WF_IR_TY_I8 && ir_ty <= WF_IR_TY_I64) || ir_ty == WF_IR_TY_PTR ||
                            ir_ty == WF_IR_TY_F32 || ir_ty == WF_IR_TY_F64)
                        {
                            const bool at = wf_is_addr_taken_fast(eng, v_id);
                            const uint32_t sz =
                                BUSTER_UNLIKELY(at)
                                    ? ((ir_ty == WF_IR_TY_PTR || ir_ty == WF_IR_TY_F64)
                                           ? 8u
                                           : (ir_ty == WF_IR_TY_F32 ? 4u : (UINT32_C(1) << (ir_ty - WF_IR_TY_I8))))
                                    : 0u;
                            const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, ir_ty, at, false, sz, (uint16_t)sz);
                            if (BUSTER_UNLIKELY(vid == UINT32_MAX))
                            {
                                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "local var cap exceeded");
                                out_p = q;
                                fast_ok = true;
                                break;
                            }
                            wf_b1_loc_bind(fc, v_id, vid, UINT32_MAX, v_wty, v_type.code, v_oty, 0u);
                            fast_ok = true;
                            decl_ok = true;
                            q += 2u;
                            if (is_semi)
                            {
                                out_p = q;
                                break;
                            }
                            if (is_comma)
                            {
                                continue;
                            }
                            const uint8_t ki = kinds[q];
                            if (!at && ki == WF_TOK_INT && q + 1u < body_end &&
                                (kinds[q + 1u] == WF_TOK_SEMI || kinds[q + 1u] == WF_TOK_COMMA) &&
                                !wf_ty_is_bool(v_wty) &&
                                (ir_ty == WF_IR_TY_I32 || ir_ty == WF_IR_TY_I64 ||
                                 (datas[q] == 0u && ir_ty != WF_IR_TY_F32 && ir_ty != WF_IR_TY_F64)))
                            {
                                const uint32_t iv = wf_b1_emit_iconst(fc, ir_ty, (uint64_t)(int64_t)(int32_t)datas[q]);
                                if (BUSTER_LIKELY(wf_b1_ok(fc)))
                                {
                                    (void)wf_opt_ssa_write_var(fc->ssa, vid, iv, 0u, 0u);
                                    wf_opt_ssa_var_declared(fc->ssa, vid);
                                }
                                const uint8_t next_k = kinds[q + 1u];
                                q += 2u;
                                if (next_k == WF_TOK_COMMA)
                                {
                                    continue;
                                }
                                out_p = q;
                                break;
                            }
                            const WfB1Val iv = wf_sink_eval_expr_val(sink, q, 0u, &q);
                            if (BUSTER_LIKELY(wf_b1_ok(fc)))
                            {
                                const WfB1Val lval = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, v_wty, v_oty, 0u);
                                (void)wf_b1_store_to_lval(fc, lval, iv);
                                wf_opt_ssa_var_declared(fc->ssa, vid);
                            }
                            if (kinds[q] == WF_TOK_COMMA && wf_b1_ok(fc))
                            {
                                q += 1u;
                                continue;
                            }
                            out_p = wf_sink_semi(sink, q);
                            break;
                        }
                    }
                }
                if (!decl_ok)
                {
                    if (fast_ok)
                    {
                        const WfB1dDeclSpec ds = {
                            .wf_ty = base_wty,
                            .opt_ty = base_oty,
                            .code = base_code,
                            .seen = true,
                        };
                        out_p = wf_sink_local_decl_list_cold(sink, &ds, 0u, decl_start, body_end, for_init);
                    }
                    break;
                }
            }
        }
    }
    if (!fast_ok)
    {
        out_p = wf_sink_local_decl_slow_cold(sink, p, body_end, for_init);
    }
    return out_p;
}

// ---------------------------------------------------------------------------
// 6. Arm 2 Top-Level Function & Unit Entry Points
// ---------------------------------------------------------------------------

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_sink_resolve_lazy_params_cold(WfEngine* eng, const WfOptFnDesc* fn, uint8_t* saved_k, uint32_t* saved_d,
                                                const uint32_t** out_pids, const uint32_t** out_pwtys,
                                                const WfOptTypeId** out_potys, uint32_t* out_nparams, bool* out_variadic, bool* out_vm)
{
    WfTile* const tile = eng->tile;
    const uint32_t plen = fn->nparams;
    const uint32_t bpos = 2u + plen;
    const bool apart = wf_opt_puts_apart(eng, saved_k);
    uint8_t* const scratch_k = apart ? eng->opt->fn_kinds : saved_k;
    uint32_t* const scratch_d = apart ? eng->opt->fn_datas : saved_d;
    tile->kind = scratch_k;
    tile->data = scratch_d;
    scratch_k[0] = WF_TOK_LPAREN;
    scratch_d[0] = 0u;
    memcpy(scratch_k + 1u, eng->lazy_tok_k + fn->param_off, plen);
    memcpy(scratch_d + 1u, eng->lazy_tok_d + fn->param_off, (size_t)plen * sizeof(uint32_t));
    scratch_k[1u + plen] = WF_TOK_RPAREN;
    scratch_d[1u + plen] = 0u;
    memset(scratch_k + bpos, 0, BUSTER_WF_TILE_PAD);
    tile->count = bpos;
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    wf_structure_tile(eng);
    WfFnParamRes pr = {
        .dst_pids = eng->param_ids_ext,
        .dst_ptys = eng->param_types_ext,
        .may_be_names = true,
    };
    wf_read_kept_list_cold(eng, fn->name_id, 1u, bpos, fn->wf_ret_ty, &pr);
    *out_pids = eng->param_ids_ext;
    *out_pwtys = eng->param_types_ext;
    *out_potys = NULL;
    *out_nparams = pr.nparams;
    *out_variadic = pr.is_variadic;
    *out_vm = pr.computes;
}

static bool wf_b1_sink_lower_fn(WfB1ModuleCtx* mc, uint32_t fn_desc_idx);

#include <buster/compiler/opt/b1_inline.c>
#include <buster/compiler/opt/b1_tail.c>

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_sink_record_refusal_cold(WfB1ModuleCtx* mc, const WfB1FnCtx* fc, const WfOptFnDesc* fn)
{
    mc->stats.refused_fns += 1u;
    mc->last_refusal = fc->refuse_msg;
    const uint8_t rc = fc->refused < WF_B1_REFUSE_COUNT ? fc->refused : WF_B1_REFUSE_UNSUPPORTED_EXPR;
    mc->last_refused = fc->refused == BUSTER_WF_B1_INVALID ? BUSTER_WF_B1_INVALID : rc;
    mc->stats.refusal_counts[rc] += 1u;
    if (mc->log_refusals)
    {
        WfEngine* const eng = mc->eng;
        const char* const fnm = (const char*)wf_ident_ptr(eng, fn->name_id);
        const uint32_t flen = (uint32_t)eng->ident_str_len[fn->name_id];
        fprintf(stderr, "  [b1_sink_refuse] %.*s (toks=%u): code=%u (%s)\n",
                (int)flen, fnm, fn->tok_count, (unsigned)rc,
                fc->refuse_msg != NULL ? fc->refuse_msg : "?");
    }
}

BUSTER_WF_OPT_B1_RARE_OZ
static void wf_b1_bind_params_with_agg_cold(WfB1FnCtx* fc, const uint32_t* pids, const WfOptTypeId* potys,
                                            const uint32_t* p_wtys, const uint32_t* p_abi_wtys,
                                            const uint32_t* p_abi_vs, const uint8_t* p_val_irtys, uint32_t np)
{
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    WfB1ModuleCtx* const mc = fc->mc;
    uint64_t agg_p_mask = 0u;
    uint32_t agg_p_r0[64];
    uint32_t agg_p_r1[64];
    uint8_t agg_p_t0[64];
    uint8_t agg_p_t1[64];
    const WfB1StructSplit* agg_p_sp[64];
    uint32_t extra_vars = 0u;
    if (fc->fn_desc->tok_count <= 192u)
    {
        for (uint32_t pi = 0u; pi < np && pi < 64u && wf_b1_ok(fc); pi += 1u)
        {
            const uint32_t pid = pids != NULL ? pids[pi] & BUSTER_WF_PARAM_ID_MASK : 0u;
            const uint32_t pwty = p_wtys[pi];
            const uint32_t abi_wty = p_abi_wtys[pi];
            const uint8_t ir_ty = p_val_irtys[pi];
            if (ir_ty == WF_IR_TY_AGG && pid != 0u && abi_wty == pwty && !wf_is_addr_taken_fast(eng, pid))
            {
                uint32_t poty = potys != NULL ? potys[pi] : 0u;
                const WfTypeCode pcode = (WfTypeCode)(pids[pi] >> BUSTER_WF_PARAM_CODE_SHIFT);
                if (BUSTER_UNLIKELY(pcode != 0u && poty == 0u && fc->opt != NULL))
                {
                    poty = wf_opt_volatile_type_cold(eng, fc->opt, wf_type_make(pwty, pcode));
                }
                uint16_t mfl = 0u;
                uint32_t alias = 0u;
                if (poty != 0u && wf_b1_opt_ty_needs_meta(fc->opt, poty))
                {
                    wf_b1_extract_opt_mem_meta(fc->opt, poty, &mfl, &alias);
                }
                const bool vol_at =
                    (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u || wf_b1_is_atomic(pwty);
                const WfB1StructSplit* const sp = vol_at ? NULL : wf_b1_get_struct_split(fc, pwty);
                const uint8_t cls = (uint8_t)(ssa->draft_aux[p_abi_vs[pi]].meta >> BUSTER_WF_IR_ABI_SHIFT);
                const bool packed_sse2 = sp != NULL && wf_ir_abi_base(cls) == WF_IR_ABI_SSE_SSE && sp->nfields > 2u;
                if (sp != NULL && !packed_sse2 && sp->size <= 16u && sp->sysv_cls != 0u &&
                    extra_vars + (uint32_t)sp->nfields <= 6u &&
                    wf_ir_abi_part(cls, 0u) + wf_ir_abi_part(cls, 1u) != 0u &&
                    ssa->var_count + extra_vars + 1u + (uint32_t)sp->nfields + 16u <= ssa->var_cap)
                {
                    const bool has0 = wf_ir_abi_part(cls, 0u) != 0u;
                    const bool has1 = wf_ir_abi_part(cls, 1u) != 0u;
                    const uint8_t t0 = has0 ? wf_promo_abi_part_ty(cls, 0u, sp->size) : (uint8_t)WF_IR_TY_VOID;
                    const uint8_t t1 = has1 ? wf_promo_abi_part_ty(cls, 1u, sp->size) : (uint8_t)WF_IR_TY_VOID;
                    agg_p_t0[pi] = t0;
                    agg_p_t1[pi] = t1;
                    agg_p_r0[pi] = has0 ? wf_b1_emit_agg_get(fc, t0, p_abi_vs[pi], 0u) : BUSTER_WF_IR_VAL_NONE;
                    agg_p_r1[pi] = has1 ? wf_b1_emit_agg_get(fc, t1, p_abi_vs[pi], 8u) : BUSTER_WF_IR_VAL_NONE;
                    agg_p_sp[pi] = sp;
                    agg_p_mask |= UINT64_C(1) << pi;
                    extra_vars += 1u + (uint32_t)sp->nfields;
                }
            }
        }
    }
    for (uint32_t pi = 0u; pi < np && wf_b1_ok(fc); pi += 1u)
    {
        const uint32_t pid = pids != NULL ? pids[pi] & BUSTER_WF_PARAM_ID_MASK : 0u;
        const uint32_t pwty = p_wtys[pi];
        const uint32_t abi_wty = p_abi_wtys[pi];
        const uint32_t abi_v = p_abi_vs[pi];
        const uint8_t ir_ty = p_val_irtys[pi];
        uint32_t poty = potys != NULL ? potys[pi] : 0u;
        const uint32_t pv = abi_wty != pwty ? wf_b1_convert_id(fc, abi_v, abi_wty, pwty) : abi_v;
        if (pid != 0u && wf_b1_ok(fc))
        {
            const WfTypeCode pcode = (WfTypeCode)(pids[pi] >> BUSTER_WF_PARAM_CODE_SHIFT);
            if (BUSTER_UNLIKELY(pcode != 0u && poty == 0u && fc->opt != NULL))
            {
                poty = wf_opt_volatile_type_cold(eng, fc->opt, wf_type_make(pwty, pcode));
            }
            uint16_t mfl = 0u;
            uint32_t alias = 0u;
            if (poty != 0u)
            {
                if (!wf_b1_opt_ty_needs_meta(fc->opt, poty))
                {
                    poty = 0u;
                }
                else
                {
                    wf_b1_extract_opt_mem_meta(fc->opt, poty, &mfl, &alias);
                }
            }
            const uint32_t own_code = wf_param_own_align_code(eng, fc->fn_desc->name_id, pi);
            if (pi < 64u && ((agg_p_mask >> pi) & UINT64_C(1)) != 0u)
            {
                const uint32_t psid = (pwty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                const WfB1StructSplit* const sp = wf_b1_split_for_sid(mc, psid, agg_p_sp[pi]);
                const uint32_t vid = wf_b1_decl_split_agg_cold(fc, psid, sp);
                if (vid == UINT32_MAX)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "param split var cap exceeded");
                }
                else
                {
                    const uint32_t base_vid = ssa->vars[vid].alloca_inst;
                    if (agg_p_r0[pi] != BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
                    {
                        wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, 0u, 0u,
                                                        sp->size < 8u ? sp->size : 8u, agg_p_r0[pi], agg_p_t0[pi]);
                    }
                    if (agg_p_r1[pi] != BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc))
                    {
                        wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, 0u, 8u, sp->size, agg_p_r1[pi],
                                                        agg_p_t1[pi]);
                    }
                    wf_b1_loc_bind(fc, pid, vid, UINT32_MAX, pwty, pcode, fc->mc->split_opt_ty, 0u);
                    if (BUSTER_UNLIKELY(own_code != 0u))
                    {
                        wf_note_own_align(eng, own_code);
                    }
                }
            }
            else
            {
                const bool at = (ir_ty == WF_IR_TY_AGG) || wf_is_addr_taken_fast(eng, pid) ||
                                (BUSTER_UNLIKELY(ir_ty == WF_IR_TY_V128) && wf_b1_vec_ident_is_written(fc, pid));
                const bool vol_at =
                    (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u || wf_b1_is_atomic(pwty);
                if (BUSTER_LIKELY(!at && !vol_at && ir_ty != WF_IR_TY_VOID && pv < ssa->draft_count &&
                                  ssa->var_count < ssa->var_cap && ssa->write_count < ssa->write_cap))
                {
                    const uint32_t vid = ssa->var_count++;
                    const uint32_t rec_idx = ssa->write_count++;
                    const uint32_t bb = ssa->cur_bb;
                    const uint32_t epoch = ssa->cur_bb_epoch;
                    WfOptSsaWriteRec* const wr = &ssa->writes[rec_idx];
                    wr->bb = bb;
                    wr->var_id = vid;
                    wr->val_inst = pv;
                    wr->next_in_bb = ssa->bb_write_head[bb];
                    ssa->bb_write_head[bb] = rec_idx;
                    WfOptSsaVar* const v = &ssa->vars[vid];
                    v->ir_ty = ir_ty;
                    v->is_stack_homed = 0u;
                    v->read_flags = 0u;
                    v->def_count = 1u;
                    v->last_def_bb = bb;
                    v->shared_ridx = UINT32_MAX;
                    v->last_def_val = pv;
                    v->cur_bb_gen = epoch;
                    v->cur_bb_val = pv;
                    v->last_write_epoch = epoch;
                    v->last_write_ev = rec_idx;
                    wf_b1_loc_bind(fc, pid, vid, UINT32_MAX, pwty, pcode, poty, 0u);
                    if (BUSTER_UNLIKELY(own_code != 0u))
                    {
                        wf_note_own_align(eng, own_code);
                    }
                }
                else
                {
                    uint32_t sz = 0u;
                    uint16_t al = 0u;
                    if (at || vol_at)
                    {
                        sz = wf_type_byte_size(eng, pwty);
                        const uint32_t own_al = own_code != 0u ? (UINT32_C(1) << (own_code - 1u)) : 0u;
                        const uint32_t type_al = wf_type_alignment(eng, wf_type_make(pwty, pcode));
                        const uint32_t place_al = own_al > type_al ? own_al : type_al;
                        al = (uint16_t)wf_b1_pow2_align(place_al);
                        al = al > 16u ? wf_b1_vec_ident_align(fc, pid, pwty, al) : al;
                        if (sz == 0u)
                        {
                            sz = 1u;
                        }
                    }
                    const uint32_t vid = wf_opt_ssa_decl_local(ssa, ir_ty, at, vol_at, sz, al);
                    if (vid == UINT32_MAX)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "param local var cap exceeded");
                    }
                    else
                    {
                        if (ir_ty == WF_IR_TY_AGG)
                        {
                            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                                     wf_opt_ssa_var_addr(ssa, vid), pv, BUSTER_WF_IR_VAL_NONE,
                                                     wf_b1_copy_size(fc, pwty), alias, wf_ir_meta_pack(al, 0u));
                        }
                        else
                        {
                            (void)wf_opt_ssa_write_var(ssa, vid, pv, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias);
                        }
                        wf_b1_loc_bind(fc, pid, vid, UINT32_MAX, pwty, pcode, poty, 0u);
                        if (BUSTER_UNLIKELY(own_code != 0u))
                        {
                            wf_note_own_align(eng, own_code);
                        }
                    }
                }
            }
        }
    }
}

BUSTER_WF_OPT_B1_WARM
static bool wf_b1_sink_lower_fn(WfB1ModuleCtx* mc, uint32_t fn_desc_idx)
{
    bool ok = false;
    WfEngine* const eng = mc->eng;
    WfOptUnitStore* const s = &eng->opt->store;
    const WfOptFnDesc* const fn = &s->fns[fn_desc_idx];
    const uint32_t sym_raw = mc->fn_desc_to_sym[fn_desc_idx];
    const uint32_t sym_id = sym_raw != 0u ? sym_raw - 1u : BUSTER_WF_IR_SYM_NONE;
    WfTile* const tile = eng->tile;
    uint8_t* const saved_k = tile->kind;
    uint32_t* const saved_d = tile->data;
    const uint32_t saved_cnt = tile->count;
    wf_inl_start(mc, fn_desc_idx);
    const WfLinkedReading reading = wf_linked_begin(eng, fn->name_id);

    // Resolve lazy parameters if this was a deferred static/inline function.
    const uint32_t* pids = s->param_ids + fn->param_off;
    const uint32_t* pwtys = s->param_wf_tys + fn->param_off;
    const WfOptTypeId* potys = s->param_opt_tys + fn->param_off;
    uint32_t nparams = fn->nparams;
    bool is_variadic = (fn->flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u;
    bool vm_params = fn->wf_fn_flags >> BUSTER_WF_FN_VM_LIST_SHIFT != 0u;
    if (BUSTER_UNLIKELY((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u))
    {
        wf_b1_sink_resolve_lazy_params_cold(eng, fn, saved_k, saved_d, &pids, &pwtys, &potys, &nparams, &is_variadic, &vm_params);
    }

    // Zero-copy point tile directly at WfOptUnitStore's 64B-aligned packed body tokens!
    const uint8_t* const kinds = s->tok_kind + fn->tok_off;
    const uint32_t* const datas = s->tok_data + fn->data_off;
    tile->kind = (uint8_t*)kinds;
    tile->data = (uint32_t*)datas;
    tile->count = fn->tok_count;
    wf_jump_begin(eng, 0u, fn->tok_count - 1u, true);
    eng->tok_kind = kinds;
    eng->tok_data = datas;

    // This scan supplies every depth and mask for the whole body, including operands of declarations.
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    const WfB1SinkPrescan ps = wf_b1_sink_prescan(eng, fn->tok_count);
    wf_scan_addr_taken(eng, 0u, fn->tok_count - 1u);

    mc->statics.owner = 0u;
    mc->last_refusal = NULL;
    mc->last_refused = WF_B1_OK;
    mc->last_unread = false;
    mc->insts_before = mc->mod->insts_used;
    mc->arena_before = mc->mod->arena.used;
    WfB1FnCtx fc;
    const uint32_t room = mc->roomy ? 8u : 1u;
    const WfInlRoom taken = mc->inl.needs;
    if (wf_b1_fn_ctx_begin(&fc, mc, fn, (ps.est_blocks + taken.blocks) * room, (ps.est_insts + taken.insts) * room, (ps.est_vars + nparams + taken.vars) * room))
    {
        WfOptSsaBuilder* const ssa = fc.ssa;
        ssa->has_expr_bb_switch = false;
        ssa->has_goto = false;
        ssa->late_objects = taken.objects < BUSTER_WF_INL_OBJECTS ? taken.objects : BUSTER_WF_INL_OBJECTS;
        ssa->dedup_reads = true;
        fc.is_variadic = is_variadic;
        const uint32_t saved_undo = eng->undo_count;
        const uint32_t bb0 = wf_opt_ssa_new_block(ssa);
        wf_opt_ssa_set_block(ssa, bb0);

        uint8_t p_irtys[BUSTER_WF_MAX_PARAMS];
        uint32_t p_aggs[BUSTER_WF_MAX_PARAMS];
        uint32_t p_wtys[BUSTER_WF_MAX_PARAMS];
        uint32_t p_abi_wtys[BUSTER_WF_MAX_PARAMS];
        uint32_t p_abi_vs[BUSTER_WF_MAX_PARAMS];
        uint8_t p_val_irtys[BUSTER_WF_MAX_PARAMS];
        bool any_agg_param = false;
        const uint32_t np = nparams > BUSTER_WF_MAX_PARAMS ? BUSTER_WF_MAX_PARAMS : nparams;
        const bool old_style = (fn->flags & BUSTER_WF_OPT_FN_OLD_STYLE) != 0u;
        wf_check_half_float(eng, fc.ret_wf_ty);
        (void)wf_b1_refuse_type(&fc, fc.ret_wf_ty);
        if (BUSTER_UNLIKELY((fc.ret_wf_ty & BUSTER_WF_TY_STRUCT) != 0u))
        {
            wf_check_complete_cold(eng, fc.ret_wf_ty, BUSTER_WF_INCOMPLETE_RESULT);
        }
        if (BUSTER_UNLIKELY(vm_params))
        {
            wf_b1_refuse(&fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variably modified parameter");
        }
        if (BUSTER_LIKELY(!old_style && ssa->cur_bb_contig && np < ssa->draft_cap))
        {
            uint32_t dc = ssa->draft_count;
            for (uint32_t pi = 0u; pi < np && BUSTER_LIKELY(wf_b1_ok(&fc)); pi += 1u)
            {
                uint32_t pwty = pwtys != NULL ? pwtys[pi] : wf_ty_scalar(2u, false);
                if (BUSTER_UNLIKELY((pwty & BUSTER_WF_TY_ARRAY) != 0u))
                {
                    pwty = wf_ty_decay_array(eng, pwty);
                }
                const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, pwty);
                uint32_t agg_sz = 0u;
                wf_check_half_float(eng, pwty);
                (void)wf_b1_refuse_type(&fc, pwty);
                wf_check_object_type(eng, pwty, BUSTER_WF_INCOMPLETE_PARAM);
                uint32_t cls = 0u;
                if (BUSTER_UNLIKELY(ir_ty == WF_IR_TY_AGG))
                {
                    cls = wf_b1_abi_class(&fc, pwty, WF_B1_ABI_ARGUMENT, 0u, &agg_sz);
                    any_agg_param = true;
                }
                p_irtys[pi] = ir_ty;
                p_aggs[pi] = agg_sz;
                p_wtys[pi] = pwty;
                p_abi_wtys[pi] = pwty;
                p_val_irtys[pi] = ir_ty;
                p_abi_vs[pi] = dc;
                ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_PARAM, ir_ty, 0u, BUSTER_WF_IR_VAL_NONE,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc] = (WfOptInstAux){ wf_ir_aux_pack(pi, agg_sz), 0u, cls << BUSTER_WF_IR_ABI_SHIFT };
                dc += 1u;
            }
            ssa->bb0_param_count += dc - ssa->draft_count;
            ssa->draft_count = dc;
        }
        else
        {
            for (uint32_t pi = 0u; pi < np && wf_b1_ok(&fc); pi += 1u)
            {
                uint32_t pwty = pwtys != NULL ? pwtys[pi] : wf_ty_scalar(2u, false);
                if ((pwty & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    pwty = wf_ty_decay_array(eng, pwty);
                }
                const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, pwty);
                uint32_t agg_sz = 0u;
                wf_check_half_float(eng, pwty);
                (void)wf_b1_refuse_type(&fc, pwty);
                wf_check_object_type(eng, pwty, BUSTER_WF_INCOMPLETE_PARAM);
                uint32_t cls = 0u;
                if (ir_ty == WF_IR_TY_AGG)
                {
                    cls = wf_b1_abi_class(&fc, pwty, WF_B1_ABI_ARGUMENT, 0u, &agg_sz);
                    any_agg_param = true;
                }
                // An old-style definition's argument arrives after the default promotions (#5882, #5926), and is converted
                // to the parameter's type as if by assignment (C17 6.9.1p10), unless its prototype passes that type.
                const uint32_t abi_wty = old_style && !wf_fn_passes_as_cold(eng, fn->name_id, pi, pwty) ? wf_b1_default_arg_wty(pwty) : pwty;
                const uint8_t abi_ty = wf_b1_ir_ty_from_wfty(eng, abi_wty);
                p_irtys[pi] = abi_ty;
                p_aggs[pi] = agg_sz;
                p_wtys[pi] = pwty;
                p_abi_wtys[pi] = abi_wty;
                p_val_irtys[pi] = ir_ty;
                p_abi_vs[pi] = wf_b1_emit_checked(&fc, WF_IR_OP_PARAM, abi_ty, 0u,
                                                  BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                  wf_ir_aux_pack(pi, agg_sz), 0u, cls << BUSTER_WF_IR_ABI_SHIFT);
            }
        }
        if (BUSTER_UNLIKELY(any_agg_param))
        {
            wf_b1_bind_params_with_agg_cold(&fc, pids, potys, p_wtys, p_abi_wtys, p_abi_vs, p_val_irtys, np);
        }
        else
        {
            for (uint32_t pi = 0u; pi < np && BUSTER_LIKELY(wf_b1_ok(&fc)); pi += 1u)
            {
                const uint32_t pid = pids != NULL ? pids[pi] & BUSTER_WF_PARAM_ID_MASK : 0u;
                const uint32_t pwty = p_wtys[pi];
                const uint32_t abi_wty = p_abi_wtys[pi];
                const uint32_t abi_v = p_abi_vs[pi];
                const uint8_t ir_ty = p_val_irtys[pi];
                uint32_t poty = potys != NULL ? potys[pi] : 0u;
                const uint32_t pv = BUSTER_UNLIKELY(abi_wty != pwty) ? wf_b1_convert_id(&fc, abi_v, abi_wty, pwty) : abi_v;
                if (BUSTER_LIKELY(pid != 0u && wf_b1_ok(&fc)))
                {
                    const WfTypeCode pcode = (WfTypeCode)(pids[pi] >> BUSTER_WF_PARAM_CODE_SHIFT);
                    if (BUSTER_UNLIKELY(pcode != 0u && poty == 0u && fc.opt != NULL))
                    {
                        poty = wf_opt_volatile_type_cold(eng, fc.opt, wf_type_make(pwty, pcode));
                    }
                    uint16_t mfl = 0u;
                    uint32_t alias = 0u;
                    if (poty != 0u)
                    {
                        if (!wf_b1_opt_ty_needs_meta(fc.opt, poty))
                        {
                            poty = 0u;
                        }
                        else
                        {
                            wf_b1_extract_opt_mem_meta(fc.opt, poty, &mfl, &alias);
                        }
                    }
                    const bool at = wf_is_addr_taken_fast(eng, pid) ||
                                    (BUSTER_UNLIKELY(ir_ty == WF_IR_TY_V128) && wf_b1_vec_ident_is_written(&fc, pid));
                    const bool vol_at = (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u || wf_b1_is_atomic(pwty);
                    const uint32_t own_code = wf_param_own_align_code(eng, fn->name_id, pi);
                    if (BUSTER_LIKELY(!at && !vol_at && ir_ty != WF_IR_TY_VOID && pv < ssa->draft_count &&
                                      ssa->var_count < ssa->var_cap && ssa->write_count < ssa->write_cap))
                    {
                        const uint32_t vid = ssa->var_count++;
                        const uint32_t rec_idx = ssa->write_count++;
                        const uint32_t bb = ssa->cur_bb;
                        const uint32_t epoch = ssa->cur_bb_epoch;
                        WfOptSsaWriteRec* const wr = &ssa->writes[rec_idx];
                        wr->bb = bb;
                        wr->var_id = vid;
                        wr->val_inst = pv;
                        wr->next_in_bb = ssa->bb_write_head[bb];
                        ssa->bb_write_head[bb] = rec_idx;
                        WfOptSsaVar* const v = &ssa->vars[vid];
                        v->ir_ty = ir_ty;
                        v->is_stack_homed = 0u;
                        v->read_flags = 0u;
                        v->def_count = 1u;
                        v->last_def_bb = bb;
                        v->shared_ridx = UINT32_MAX;
                        v->last_def_val = pv;
                        v->cur_bb_gen = epoch;
                        v->cur_bb_val = pv;
                        v->last_write_epoch = epoch;
                        v->last_write_ev = rec_idx;
                        wf_b1_loc_bind(&fc, pid, vid, UINT32_MAX, pwty, pcode, poty, 0u);
                        if (BUSTER_UNLIKELY(own_code != 0u))
                        {
                            wf_note_own_align(eng, own_code);
                        }
                    }
                    else
                    {
                        uint32_t sz = 0u;
                        uint16_t al = 0u;
                        if (BUSTER_UNLIKELY(at || vol_at))
                        {
                            sz = wf_type_byte_size(eng, pwty);
                            const uint32_t own_al = own_code != 0u ? (UINT32_C(1) << (own_code - 1u)) : 0u;
                            const uint32_t type_al = wf_type_alignment(eng, wf_type_make(pwty, pcode));
                            const uint32_t place_al = own_al > type_al ? own_al : type_al;
                            al = (uint16_t)wf_b1_pow2_align(place_al);
                            al = al > 16u ? wf_b1_vec_ident_align(&fc, pid, pwty, al) : al;
                            if (sz == 0u)
                            {
                                sz = 1u;
                            }
                        }
                        const uint32_t vid = wf_opt_ssa_decl_local(ssa, ir_ty, at, vol_at, sz, al);
                        if (BUSTER_UNLIKELY(vid == UINT32_MAX))
                        {
                            wf_b1_refuse(&fc, WF_B1_REFUSE_CAP_EXCEEDED, "param local var cap exceeded");
                        }
                        else
                        {
                            (void)wf_opt_ssa_write_var(ssa, vid, pv, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias);
                            wf_b1_loc_bind(&fc, pid, vid, UINT32_MAX, pwty, pcode, poty, 0u);
                            if (BUSTER_UNLIKELY(own_code != 0u))
                            {
                                wf_note_own_align(eng, own_code);
                            }
                        }
                    }
                }
            }
        }

        // 2. Attach WfB1SinkCtx and invoke compiler/lower.c's dual-compiled wf_lower_function_body_fast!
        static WfB1SinkCtx sink_ctx;
        sink_ctx.fc_ptr = &fc;
        sink_ctx.mc_ptr = mc;
        sink_ctx.ssa = ssa;
        sink_ctx.refused_ptr = &fc.refused;
        sink_ctx.cur_term_ptr = &fc.cur_terminated;
        sink_ctx.loc_fast = mc->loc_fast;
        sink_ctx.ident_cap = mc->ident_cap;
        sink_ctx.body_limit = fn->tok_count >= 1u ? fn->tok_count - 1u : 0u;
        sink_ctx.stmt_ctrl_base = 1u;
        sink_ctx.ctrl_sp = 1u;
        sink_ctx.expr_depth = 0u;
        sink_ctx.live_depth = 0u;
        sink_ctx.stmt_depth = 0u;
        sink_ctx.expr_next_p = 1u;
        sink_ctx.no_constant_to = 0u;
        sink_ctx.no_constant_braces = 0u;
        sink_ctx.body_end = sink_ctx.body_limit;
        sink_ctx.loops = 0u;
        sink_ctx.cast_top = 0u;
        sink_ctx.sc_top = 0u;
        sink_ctx.join_next = 0u;
        sink_ctx.join_seen = UINT32_MAX;
        sink_ctx.ways[0] = 0u;
        sink_ctx.ways[1] = 0u;
        sink_ctx.sw_count = 0u;
        sink_ctx.case_used = 0u;
        sink_ctx.i128_case_used = 0u;
        sink_ctx.failed = false;
        sink_ctx.live_head = NULL;
        sink_ctx.pre_vtop = wf_b1_v_none();

        eng->opt->b1_sink = &sink_ctx;
        eng->b1_refused = &fc.refused;
        eng->expr_stk_top = 0u;
        const uint32_t saved_tag = eng->tag_undo_count;
        const uint8_t saved_pack = eng->pragma_pack;
        const uint32_t saved_fn_name_id = eng->cur_fn_name_id;
        const uint32_t saved_fn_name_sym = eng->cur_fn_name_sym;
        const uint32_t saved_fn_name_ty = eng->cur_fn_name_ty;
        const uint32_t saved_ov_lim = eng->ov_visible_limit;
        eng->pragma_pack = fn->pragma_pack;
        eng->cur_fn_name_id = fn->name_id;
        eng->cur_fn_name_sym = 0u;
        eng->cur_fn_name_ty = 0u;
        eng->constants->text_types.count = 0u;
        eng->ov_visible_limit = fn->ov_limit;
        if (wf_b1_ok(&fc) && !eng->failed && fn->tok_count >= 2u)
        {
            // Tags and enumerators that the body declares end with their block.
            eng->local_scope_depth = (uint16_t)(eng->local_scope_depth + 1u);
            if (BUSTER_UNLIKELY(eng->list_names_kept != 0u))
            {
                wf_enter_list_names_cold(eng, fn->name_id, 0u);
            }
            wf_sink_walk_body(eng, tile, 1u, fn->tok_count - 1u);
            eng->local_scope_depth = (uint16_t)(eng->local_scope_depth - 1u);
            for (uint32_t li = 0u; li < fc.lbl_count; li += 1u)
            {
                if (fc.lbl_defined[li] == 0u)
                {
                    wf_fail_undeclared_cold(eng, fc.lbl_ident[li], "use of undeclared label");
                }
            }
        }
        eng->cur_fn_name_id = saved_fn_name_id;
        eng->cur_fn_name_sym = saved_fn_name_sym;
        eng->cur_fn_name_ty = saved_fn_name_ty;
        eng->ov_visible_limit = saved_ov_lim;
        eng->opt->b1_sink = NULL;
        eng->b1_refused = NULL;
        eng->pragma_pack = saved_pack;
        wf_bind_pop_to(eng, saved_undo);
        eng->statement_count = 0u;
        if (BUSTER_UNLIKELY(saved_tag < eng->tag_undo_count))
        {
            wf_tag_pop_to(eng, saved_tag);
        }
        wf_b1_loc_clear_all(&fc);

        mc->last_unread = fc.unread;
        uint32_t out_fi = UINT32_MAX;
        if (mc->skip_finalize)
        {
            if (wf_b1_ok(&fc))
            {
                mc->stats.covered_fns += 1u;
                mc->stats.covered_body_toks += fn->tok_count;
                ok = true;
            }
        }
        else if (BUSTER_LIKELY(wf_b1_ok(&fc) && wf_b1_finalize_func(&fc, sym_id, p_irtys, p_aggs, np, &out_fi)))
        {
            if (BUSTER_UNLIKELY(fc.calls_self))
            {
                wf_tail_try(&fc, &mc->mod->funcs[out_fi]);
            }
            mc->stats.covered_fns += 1u;
            mc->stats.covered_body_toks += fn->tok_count;
            mc->stats.total_ir_insts += mc->mod->funcs[out_fi].inst_count;
            mc->stats.total_ir_blocks += mc->mod->funcs[out_fi].block_count;
            ok = true;
        }
        else
        {
            wf_b1_sink_record_refusal_cold(mc, &fc, fn);
        }
    }
    else
    {
        mc->stats.refused_fns += 1u;
        mc->stats.refusal_counts[WF_B1_REFUSE_OOM] += 1u;
    }

    if (BUSTER_UNLIKELY(!ok && mc->statics.owner != 0u))
    {
        wf_b1_rewind_statics(mc);
    }
    mc->stats.total_fns += 1u;
    mc->stats.total_body_toks += fn->tok_count;
    tile->kind = saved_k;
    tile->data = saved_d;
    tile->count = saved_cnt;
    eng->tok_kind = saved_k;
    eng->tok_data = saved_d;
    wf_linked_end(eng, &reading, ok);
    return ok;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_sink_build_unit_ex(WfEngine* eng, WfOptModule* mod, WfOptSsaBuilder* ssa, WfB1Stats* out_stats,
                                     bool log_refusals, bool skip_finalize)
{
    bool ok = false;
    WfB1ModuleCtx mc;
    if (eng->opt != NULL && wf_b1_mod_ctx_init(&mc, eng, mod, ssa))
    {
        mc.log_refusals = log_refusals;
        mc.skip_finalize = skip_finalize;
        if (wf_b1_import_unit_globals(&mc))
        {
            const uint32_t fcnt = eng->opt->store.fn_count;
            for (uint32_t fi = 0u; fi < fcnt; fi += 1u)
            {
                const WfOptFnDesc* const fd = &eng->opt->store.fns[fi];
                if ((fd->flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) == 0u || (fd->flags & BUSTER_WF_OPT_FN_KEEP) != 0u)
                {
                    wf_b1_enqueue_fn_desc(&mc, fi);
                }
            }
            const bool inlines = !skip_finalize && wf_inl_begin(&mc) && mc.inl.fns != NULL;
            while (mc.fn_work_head < mc.fn_work_tail)
            {
                const uint32_t fi = mc.fn_worklist[mc.fn_work_head++];
                if (inlines)
                {
                    wf_inl_prepare(&mc, fi, wf_inl_read_only, &mc);
                }
                else
                {
                    (void)wf_b1_sink_lower_fn(&mc, fi);
                }
            }
            ok = true;
        }
        if (out_stats != NULL)
        {
            *out_stats = mc.stats;
        }
        wf_b1_mod_ctx_destroy(&mc);
    }
    return ok;
}
