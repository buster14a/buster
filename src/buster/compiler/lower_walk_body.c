// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The walk over a function's body, one text for both emitters (#6089). compiler/lower.c includes this file twice: with
// BUSTER_WF_WALK_IR 0 for -O0's micro-ops (wf_lower_function_body_impl), and in the optimizing driver with 1 for its IR
// (wf_sink_walk_body). What stands outside `#if BUSTER_WF_WALK_IR` is the same for both: which statement starts where, where it has to
// end, and what a block's end closes.

// An expression statement: the expression and its `;`. The IR's walk may have read its first operand already, so it starts at START.
#if BUSTER_WF_WALK_IR
static inline __attribute__((always_inline)) uint32_t wf_sink_stmt_expr(WfEngine* eng, WfB1SinkCtx* sink, const uint8_t* restrict kinds, uint32_t start, uint32_t p)
#else
static inline __attribute__((always_inline)) uint32_t wf_stmt_expr_warm(WfEngine* eng, const uint8_t* restrict kinds, uint32_t p, uint32_t ctrl_st)
#endif
{
#if BUSTER_WF_WALK_IR
    const uint32_t before = p;
    const WfB1Val ev = wf_sink_walk_expr(eng, p, 0x40u);
    uint32_t result = sink->expr_next_p;
    wf_sink_discard(sink, ev, start, result);
    wf_sink_end_no_return(sink);
    if (BUSTER_LIKELY(kinds[result] == WF_TOK_SEMI))
    {
        result += 1u;
    }
    else
    {
#if BUSTER_WF_ENABLE_TRACE
        if (result == before)
        {
            wf_census_skip(eng, WF_CSKIP_STMT_EXPR_STALL, 1u);
        }
#endif
        wf_fail_expected_semi_cold(eng);
        result += result == before ? 1u : 0u;
    }
#else
    // A place that nobody uses may have to be read (#6230). Two tests, since one of both takes three instructions more.
    eng->stmt_p = p;
    wf_place_begin(eng);
    const WfExprOut er = wf_eval_expr(eng, p, BUSTER_WF_EXPR_UNUSED);
    uint32_t result = er.next_p + 1u;
    if (BUSTER_UNLIKELY(wf_val_is_lval(er.v)) || BUSTER_UNLIKELY(kinds[er.next_p] != WF_TOK_SEMI))
    {
        result = wf_stmt_end_rare(eng, er.v, p, er.next_p, ctrl_st);
    }
#endif
    return result;
}

#if !BUSTER_WF_WALK_IR
// Whether the statement whose first token, a name, KINDS points to is `x = y;` or `x = 1;`. One question: each of the four tokens alone is a coin toss,
// and all together are rare.
static inline __attribute__((always_inline)) bool wf_is_simple_assignment(const uint8_t* kinds)
{
    _Static_assert(WF_TOK_IDENT == 1u && WF_TOK_INT == 2u, "what is left of the value's kind is 1 or 2");
    uint32_t four = 0u;
    memcpy(&four, kinds, sizeof(four));
    four ^= (uint32_t)WF_TOK_IDENT | ((uint32_t)WF_TOK_ASSIGN << 8) | ((uint32_t)WF_TOK_SEMI << 24);
    return ((four << 16) | (four >> 16)) - 1u <= 1u;
}

// The rest of the statement at P, whose first operand is the call with the value V that ends in front of END, and where the next one begins.
BUSTER_WF_COLD
static uint32_t wf_stmt_call_rest_cold(WfEngine* eng, WfVal v, uint32_t p, uint32_t end, uint32_t ctrl_st)
{
    if (eng->tok_kind[end] != WF_TOK_SEMI)
    {
        const WfExprOut er = wf_eval_rest_cold(eng, v, end, BUSTER_WF_EXPR_UNUSED);
        v = er.v;
        end = er.next_p;
    }
    return wf_val_is_lval(v) || eng->tok_kind[end] != WF_TOK_SEMI ? wf_stmt_end_rare(eng, v, p, end, ctrl_st) : end + 1u;
}

// The expression statement that begins with a call of the name at P. Most are nothing else, and the call reader takes those without the walk over an
// expression.
BUSTER_WF_HOT_BE_FAST
static uint32_t wf_stmt_call_hot(WfEngine* eng, uint32_t p, uint32_t ctrl_st)
{
    if (BUSTER_UNLIKELY(eng->mop_count >= BUSTER_WF_MOP_MID_FLUSH_AT))
    {
        wf_flush_mops_cold(eng);
    }
    eng->stmt_p = p;
    wf_place_begin(eng);
    eng->expr_os = eng->expr_stk_top;
    const WfExprOut call = wf_eval_direct_call_hot(eng, eng->tok_data[p], p, BUSTER_WF_EXPR_UNUSED, 0u);
    return BUSTER_LIKELY(eng->tok_kind[call.next_p] == WF_TOK_SEMI && !wf_val_is_lval(call.v)) ? call.next_p + 1u
                                                                                                : wf_stmt_call_rest_cold(eng, call.v, p, call.next_p, ctrl_st);
}
#endif

#if BUSTER_WF_WALK_IR
#define BUSTER_WF_WALK_STMT_EXPR() wf_sink_stmt_expr(eng, sink, kinds, p, p)
// A statement that can be reached gets a block where the one before it ended in a jump.
#define BUSTER_WF_WALK_OPEN()               \
    do                                      \
    {                                       \
        if (BUSTER_UNLIKELY(*cur_term_ptr)) \
        {                                   \
            wf_sink_ensure_open_bb(sink);   \
        }                                   \
    } while (0)
#define BUSTER_WF_WALK_FULL() wf_sink_refuse_cap(sink, "control stack capacity exceeded")
#else
#define BUSTER_WF_WALK_STMT_EXPR() wf_stmt_expr_warm(eng, kinds, p, ctrl_st)
#define BUSTER_WF_WALK_OPEN()
#define BUSTER_WF_WALK_FULL() wf_fail_cold(eng, "control stack capacity exceeded")
#endif

#if BUSTER_WF_WALK_IR
__attribute__((noinline BUSTER_WF_PLACED(".text.wf_opt_b1")))
static void wf_sink_walk_body(WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end)
#else
// Op-cache-locked (<= 4.2 KB) zero-canary, zero-&p-escape single-pass statement loop (#5098).
static inline __attribute__((always_inline)) void wf_lower_function_body_impl(
    WfEngine* eng, const WfTile* tile, uint32_t p, uint32_t body_end, bool check_flush, bool trace_on)
#endif
{
    const uint8_t* const restrict kinds = tile->kind;
    const uint8_t* const restrict bdepths = tile->brace_depth;
    const uint32_t* const restrict datas = tile->data;
#if BUSTER_WF_WALK_IR
    WfB1SinkCtx* const sink = (WfB1SinkCtx*)eng->opt->b1_sink;
    const uint8_t* const refused_ptr = sink->refused_ptr;
    const bool* const cur_term_ptr = sink->cur_term_ptr;
    const uint32_t cbase = sink->stmt_ctrl_base != 0u ? sink->stmt_ctrl_base : 1u;
    eng->ctrl[cbase - 1u].target_bdepth = 0u;
    eng->ctrl[cbase - 1u].kind = 0u;
    sink->ctrl_sp = cbase;
    uint32_t ctrl_st = cbase << 8;

    while (p < body_end && BUSTER_LIKELY(*refused_ptr == 0u))
#else
    // Statements that can't run are read inside the frames around them, which a `break` in them needs (#6319).
    const uint32_t cbase = eng->walk_base;
    eng->ctrl_sp = cbase;
    uint32_t ctrl_st = cbase << 8; // (ctrl_sp << 8) | top_ctrl_bd; the sentinel frame below eliminates csp>0 branches!

    while (p < body_end)
#endif
    {
#if !BUSTER_WF_WALK_IR
        if (check_flush && BUSTER_UNLIKELY(eng->mop_count >= (BUSTER_WF_MOP_RING_CAP - 256u)))
        {
            wf_flush_mops_cold(eng);
        }

#if BUSTER_WF_ENABLE_TRACE
        // The fault that wf_test_seed_skip plants: a reader that silently stepped over one token (#5836).
        if (trace_on && eng->census != NULL && eng->census->seed_skip != 0u)
        {
            eng->census->seed_skip -= 1u;
            if (eng->census->seed_skip == 0u)
            {
                eng->census->seeded_kind = kinds[p];
                p += 1u;
            }
        }
        // Every statement and every `}` starts where the one before it ended. A reader that stopped short of its
        // statement's end, or stepped past it, is refused here, whichever it was (#5836). The production build asks this
        // only after the readers out of this loop: those in it end at a `;` that they have seen.
        if (trace_on)
        {
            wf_expect(eng, wf_stmt_can_start(kinds, p), p);
        }
#else
        BUSTER_UNUSED(trace_on);
#endif
#endif
#if BUSTER_WF_WALK_IR
        wf_place_begin(eng);
#endif
        // One jump by the first token. Which kind of statement comes next is hard to predict, and a chain of tests got it wrong two or three times.
        const uint8_t k = kinds[p];
        switch (k)
        {
        case WF_TOK_IDENT: // a label, a declaration by a typedef's name, or an expression
        {
            const uint8_t k1 = kinds[p + 1u];
            if (BUSTER_UNLIKELY(k1 == WF_TOK_COLON))
            {
#if BUSTER_WF_WALK_IR
                wf_sink_handle_label(sink, datas[p], ctrl_st);
#else
                const uint32_t glbl = wf_place_goto_label_cold(eng, datas[p]);
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)glbl));
#endif
                p += 2u;
                continue;
            }
#if BUSTER_WF_WALK_IR
            BUSTER_WF_WALK_OPEN();
            const uint32_t id = datas[p];
            const uint32_t local = sink->loc_fast[id].aux;
            if (k1 == WF_TOK_ASSIGN ||
                (k1 == WF_TOK_ARROW && kinds[p + 2u] == WF_TOK_IDENT && kinds[p + 3u] == WF_TOK_ASSIGN) ||
                ((k1 == WF_TOK_INC || k1 == WF_TOK_DEC) && kinds[p + 2u] == WF_TOK_SEMI))
            {
                wf_sink_check_plain_warm(eng, p);
                const uint32_t next_p = wf_sink_try_fast_assign(sink, p, body_end);
                p = BUSTER_LIKELY(next_p != 0u) ? next_p : BUSTER_WF_WALK_STMT_EXPR();
            }
            else if (k1 == WF_TOK_LPAREN && (local & BUSTER_WF_B1_LOC_ANY_MASK) == 0u &&
                     wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC)
            {
                const uint32_t start = p;
                const WfB1Val ev = wf_sink_eval_direct_call(sink, id, &p);
                if (BUSTER_LIKELY(kinds[p] == WF_TOK_SEMI))
                {
                    wf_sink_end_no_return(sink);
                    p += 1u;
                }
                else if (BUSTER_LIKELY(*refused_ptr == 0u))
                {
                    sink->pre_vtop = ev;
                    p = wf_sink_stmt_expr(eng, sink, kinds, start, p);
                }
            }
            else if ((k1 == WF_TOK_IDENT || k1 == WF_TOK_STAR || k1 == WF_TOK_KW_CONST) &&
                     (local & BUSTER_WF_B1_LOC_ANY_MASK) == BUSTER_WF_B1_LOC_TYPEDEF)
            {
                p = wf_sink_local_decl(sink, p, body_end, false);
            }
            else
            {
                const bool maybe_decl = (k1 == WF_TOK_IDENT || k1 == WF_TOK_STAR ||
                                         (wf_role_lut[k1] & BUSTER_WF_ROLE_TYPE_START) != 0u ||
                                         k1 == WF_TOK_LPAREN) &&
                                        (local & BUSTER_WF_B1_LOC_BIND_MASK) == 0u &&
                                        wf_bind_sym_kind(eng->binds[id]) == WF_SYM_TYPEDEF;
                p = BUSTER_UNLIKELY(maybe_decl && wf_sink_is_decl_ident(sink, id)) ? wf_sink_local_decl(sink, p, body_end, false)
                                                                                   : BUSTER_WF_WALK_STMT_EXPR();
            }
#else
            const WfBind lb = eng->binds[datas[p]];
            uint32_t next = 0u; // behind the statement, unless it is an expression that is still to be read
            if (BUSTER_UNLIKELY(wf_bind_sym_kind(lb) == WF_SYM_TYPEDEF))
            {
                // `F f;` through a function typedef declares a function: the cold path binds it (#5740).
                next = BUSTER_UNLIKELY(((uint32_t)wf_ty_is_fn_type(wf_val_type(lb)) & (uint32_t)(k1 == WF_TOK_IDENT)) != 0u) ? wf_lower_local_decl_cold(eng, p, false)
                                                                                    : wf_stmt_local_decl_warm(eng, p);
            }
            else if (k1 == WF_TOK_LPAREN)
            {
                next = wf_stmt_call_hot(eng, p, ctrl_st);
            }
            else if (BUSTER_UNLIKELY(wf_is_simple_assignment(kinds + p)))
            {
                const uint8_t k2 = kinds[p + 2u];
                const uint32_t lv_lo = (uint32_t)lb;
                const uint32_t lty = lv_lo >> 8;
                const uint32_t lsz = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (lty & 3u);
                const uint32_t lrm = (lty & BUSTER_WF_TY_PTR_MASK) != 0u ? eng->ptr_assign_cold : ~7u;
                const bool l_is_reg = (lv_lo & BUSTER_WF_VAL_LVAL) == 0u;
                // A local, which no enumeration constant is, whose type isn't `const` (compiler/lower_place.c).
                const bool is_const = wf_place_is(eng, datas[p], BUSTER_WF_PLACE_OWN);
                if (BUSTER_LIKELY((lv_lo & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM)) == BUSTER_WF_VAL_FAST_LOCAL && !is_const && (lty & lrm) == 0u && (!l_is_reg || lsz >= 2u)))
                {
                    const WfVal rb = (k2 == WF_TOK_INT) ? wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)datas[p + 2u]) : eng->binds[datas[p + 2u]];
                    const uint32_t rv_lo = (uint32_t)rb;
                    const uint32_t rty = rv_lo >> 8;
                    const uint32_t rsz = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rty & 3u);
                    const uint32_t rrm = (rty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
                    const uint32_t differ = wf_types_differ(lty, rty, rb); // all but a `void*` and a pointer go to the walk, which looks at them
                    if (BUSTER_LIKELY((k2 == WF_TOK_INT || wf_bind_is_fast(rb)) && (rty & rrm) == 0u && (differ == 0u || !wf_convert_may_fail(lty, rty)) &&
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
                        next = p + 4u;
                    }
                }
            }
            p = BUSTER_LIKELY(next == 0u) ? wf_stmt_expr_warm(eng, kinds, p, ctrl_st) : next;
#endif
        }
        break;
        case WF_TOK_RBRACE: // (if/else/while/{} and `} else`, loops and switch out of line)
        {
            const uint8_t closed_d = (uint8_t)(bdepths[p] + 1u);
            if (BUSTER_UNLIKELY(eng->tag_undo_count != 0u))
            {
                wf_tag_pop_to_brace_cold(eng, bdepths[p], p + 1u);
            }
#if !BUSTER_WF_WALK_IR
            if (BUSTER_UNLIKELY(eng->cleanup_count != 0u))
            {
                wf_cleanup_close_cold(eng, closed_d);
            }
#endif
            p += 1u;
            wf_expect(eng, (uint8_t)ctrl_st >= closed_d, p); // some block is open here
#if BUSTER_WF_WALK_IR
            if ((uint8_t)ctrl_st >= closed_d)
            {
                const uint64_t cr = wf_sink_close_brace(sink, p, body_end, ctrl_st, closed_d);
                p = (uint32_t)cr;
                ctrl_st = (uint32_t)(cr >> 32);
            }
#else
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
                    const uint64_t cr = wf_open_else_warm(eng, p, csp, fr.lbl_end);
                    p = (uint32_t)cr;
                    ctrl_st = (uint32_t)(cr >> 32);
                    break;
                }
                const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
                wf_expect_block_end(eng, &fr, &eng->ctrl[csp - 1u], closed_d, p);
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
                else if (BUSTER_UNLIKELY(nbd < closed_d && wf_unreached(eng)))
                {
                    eng->ctrl_sp = csp;
                    p = wf_behind_jump_cold(eng, p, csp);
                    smc = eng->mop_count;
                }
                eng->mop_count = smc;
            }
            eng->ctrl_sp = ctrl_st >> 8;
#endif
            continue;
        }
        case WF_TOK_KW_IF:
        case WF_TOK_KW_WHILE:
        {
            const bool is_while = (k == WF_TOK_KW_WHILE);
            p += 1u;
            if (BUSTER_LIKELY(kinds[p] == WF_TOK_LPAREN))
            {
                p += 1u;
#if BUSTER_WF_WALK_IR
                BUSTER_WF_WALK_OPEN();
                p = wf_sink_start_if_while(sink, p, body_end, is_while, ctrl_st, &ctrl_st);
#else
                const uint32_t w_u = (uint32_t)is_while;
                const uint32_t lbl0 = eng->label_count;
                const uint32_t mc0 = eng->mop_count;
                wf_store_mop32(eng, mc0, WF_MOP_LABEL | (BUSTER_WF_MOP_FLAG_LABEL << 20), lbl0);
                eng->mop_count = mc0 + w_u;
                const uint32_t lbl_end = lbl0 + w_u;
                eng->label_count = lbl_end + 1u;
                const uint64_t cond = wf_emit_cond(eng, p, lbl_end);
                p = (uint32_t)cond;
                if (BUSTER_LIKELY(kinds[p] == WF_TOK_RPAREN))
                {
                    p += 1u;
                }
                else
                {
                    wf_expect(eng, false, p);
                }
                if (BUSTER_UNLIKELY(cond > UINT32_MAX))
                {
                    const uint64_t cr = wf_known_if_cold(eng, p, ctrl_st, lbl_end, is_while, cond);
                    p = (uint32_t)cr;
                    ctrl_st = (uint32_t)(cr >> 32);
                    continue;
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
                    eng->ctrl_sp = csp;
                    ctrl_st = (csp << 8) | (uint32_t)nbd;
                }
                else
                {
                    wf_fail_cold(eng, "control stack capacity exceeded");
                }
#endif
            }
            continue;
        }
        case WF_TOK_LPAREN: // `((void)(0));`, as an assert leaves it, or an expression
        {
            uint64_t sig8 = 0u;
            memcpy(&sig8, kinds + p + 1u, 8u);
            const uint64_t pat_vv0_9 = (uint64_t)WF_TOK_LPAREN | ((uint64_t)WF_TOK_KW_VOID << 8) |
                                       ((uint64_t)WF_TOK_RPAREN << 16) | ((uint64_t)WF_TOK_LPAREN << 24) |
                                       ((uint64_t)WF_TOK_INT << 32) | ((uint64_t)WF_TOK_RPAREN << 40) |
                                       ((uint64_t)WF_TOK_RPAREN << 48) | ((uint64_t)WF_TOK_SEMI << 56);
            if (BUSTER_LIKELY(sig8 == pat_vv0_9))
            {
#if BUSTER_WF_ENABLE_TRACE
                wf_census_skip(eng, WF_CSKIP_STMT_ASSERT_VOID0, 9u);
#endif
                p += 9u;
            }
            else
            {
                BUSTER_WF_WALK_OPEN();
                p = BUSTER_WF_WALK_STMT_EXPR();
            }
        }
        break;
        case WF_TOK_KW_RETURN:
        {
#if BUSTER_WF_WALK_IR
            BUSTER_WF_WALK_OPEN();
            p = wf_sink_handle_return(sink, p, body_end);
#else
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
                    rv = BUSTER_UNLIKELY(wf_has_atomic_objects(eng)) ? wf_emit_atomic_read_cold(eng, rv) : rv;
                }
                else
                {
                    const WfExprOut er = wf_eval_value(eng, p, 0xc0u);
                    rv = er.v;
                    p = er.next_p;
                }
                const uint32_t fty = eng->fn_ret_type;
                const uint32_t rty = wf_val_type(rv);
                if (BUSTER_UNLIKELY((fty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID &&
                                    (rty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_VOID))
                {
                    wf_fail_return_cold(eng, true);
                }
                if (BUSTER_UNLIKELY(wf_types_differ(fty, rty, rv) != 0u))
                {
                    wf_convert_value_cold(eng, fty, rv);
                }
                const uint32_t fbad = (fty & BUSTER_WF_TY_PTR_MASK) == 0u &&
                                      ((fty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PUNSIGNED)) != 0u ||
                                       (fty & (BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_I128);
                const uint32_t rbad = (rty & BUSTER_WF_TY_PTR_MASK) == 0u &&
                                      ((rty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PUNSIGNED | BUSTER_WF_TY_VOID)) != 0u ||
                                       (rty & (BUSTER_WF_TY_I128 | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_I128);
                if (BUSTER_UNLIKELY(fbad != 0u || rbad != 0u))
                {
                    wf_emit_return_special_cold(eng, rv, fty);
                }
                else
                {
                    if (((uint32_t)rv & 63u) != WF_REG_RAX)
                    {
                        wf_emit_load_warm(eng, rv, WF_REG_RAX);
                    }
                    if (BUSTER_UNLIKELY(wf_ty_size_log2(fty) != wf_ty_size_log2(rty) || wf_ty_size_log2(fty) < 2u))
                    {
                        wf_emit_return_convert_cold(eng, fty, rty);
                    }
                }
            }
            else if (BUSTER_UNLIKELY((eng->fn_ret_type & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) != BUSTER_WF_TY_VOID))
            {
                wf_fail_return_cold(eng, false);
            }
            if (BUSTER_LIKELY(kinds[p] == WF_TOK_SEMI))
            {
                p += 1u;
            }
            else
            {
                wf_fail_expected_semi_cold(eng);
            }
            const bool cleanups = eng->cleanup_count != 0u;
            const uint32_t cur_push = BUSTER_UNLIKELY(cleanups) ? wf_cleanup_return_cold(eng) : eng->push_bytes;
            // The epilogue follows a body's last statement, unless that is the body of a loop without braces.
            if (p < body_end || eng->fn_return_jumps || cleanups || ((uint8_t)ctrl_st == 255u && wf_loop_goes_on_cold(eng, ctrl_st >> 8)))
            {
                if (BUSTER_UNLIKELY(eng->fn_return_jumps))
                {
                    wf_emit_pop_delta_cold(eng, cur_push, 0u);
                }
                wf_emit_mop_fast(eng, wf_mop_pack(WF_MOP_JMP_REL32, 2u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_BRANCH, (int32_t)eng->fn_epilogue_label));
            }
            if (BUSTER_UNLIKELY((uint8_t)ctrl_st != 255u && kinds[p] != WF_TOK_RBRACE && kinds[p] != WF_TOK_KW_CASE))
            {
                p = wf_behind_jump_cold(eng, p, ctrl_st >> 8);
            }
#endif
        }
        break;
        case WF_TOK_KW_FLOAT128: // the kinds with BUSTER_WF_ROLE_DECL_KW
        case WF_TOK_KW_VOID:
        case WF_TOK_KW_CHAR:
        case WF_TOK_KW_SHORT:
        case WF_TOK_KW_INT:
        case WF_TOK_KW_LONG:
        case WF_TOK_KW_UNSIGNED:
        case WF_TOK_KW_STRUCT:
        case WF_TOK_KW_CONST:
        case WF_TOK_KW_FLOAT:
        case WF_TOK_KW_DOUBLE:
        {
#if BUSTER_WF_WALK_IR
            BUSTER_WF_WALK_OPEN();
            p = wf_sink_local_decl(sink, p, body_end, false);
#else
            p = wf_stmt_local_decl_warm(eng, p);
#endif
        }
        break;
        case WF_TOK_SEMI:
        {
#if BUSTER_WF_ENABLE_TRACE
            wf_census_skip(eng, WF_CSKIP_STMT_SEMI, 1u);
#endif
            p += 1u;
        }
        break;
        case WF_TOK_LBRACE:
        {
            uint32_t csp = ctrl_st >> 8;
            if (BUSTER_LIKELY(csp < BUSTER_WF_MAX_CONTROL))
            {
                const uint8_t nbd = bdepths[p];
#if BUSTER_WF_WALK_IR
                wf_sink_push_block_ctrl(sink, csp, nbd);
                csp += 1u;
                sink->ctrl_sp = csp;
#else
                wf_ctrl_push(&eng->ctrl[csp++], 5u, nbd, 0u, 0u, 0u, 0u, eng->undo_count);
                eng->ctrl_sp = csp;
#endif
                ctrl_st = (csp << 8) | (uint32_t)nbd;
            }
            else
            {
                BUSTER_WF_WALK_FULL();
            }
            p += 1u;
            continue;
        }
        case WF_TOK_BITNOT: // those with BUSTER_WF_ROLE_UNARY
        case WF_TOK_AMP:
        case WF_TOK_PLUS:
        case WF_TOK_MINUS:
        case WF_TOK_STAR:
        case WF_TOK_LNOT:
        case WF_TOK_DEC:
        case WF_TOK_INC:
        case WF_TOK_KW_REAL:
        case WF_TOK_KW_IMAG:
        {
            BUSTER_WF_WALK_OPEN();
            p = BUSTER_WF_WALK_STMT_EXPR();
        }
        break;
        default:
        {
#if BUSTER_WF_WALK_IR
            const uint64_t cr = wf_sink_stmt_other(sink, p, body_end, ctrl_st);
#else
            const uint64_t cr = wf_stmt_ctrl_warm(eng, p, ctrl_st >> 8);
#endif
            p = (uint32_t)cr;
            ctrl_st = (uint32_t)(cr >> 32);
            wf_expect(eng, wf_stmt_can_start(kinds, p), p);
            continue;
        }
        }

#if BUSTER_WF_WALK_IR
        if (BUSTER_UNLIKELY((uint8_t)ctrl_st == 255u && *refused_ptr == 0u))
        {
            const uint64_t cr = wf_sink_close_single(sink, p, body_end, ctrl_st);
            p = (uint32_t)cr;
            ctrl_st = (uint32_t)(cr >> 32);
        }
#else
        if (BUSTER_UNLIKELY((uint8_t)ctrl_st == 255u))
        {
            uint32_t csp = ctrl_st >> 8;
            const WfCtrlFrame* const top = &eng->ctrl[csp - 1u];
            if (BUSTER_LIKELY((top->kind == 1u || top->kind == 2u) &&
                                 (top->kind == 2u || kinds[p] != WF_TOK_KW_ELSE) &&
                                 ((top->undo_mark ^ eng->undo_count) | eng->tag_undo_count) == 0u))
            {
                const uint32_t le = top->lbl_end;
                csp -= 1u;
                eng->ctrl_sp = csp;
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
#endif
    }
    // The body's tokens are all read, the last statement ended, and every block and controlled statement was closed.
    wf_expect(eng, p == body_end && wf_stmt_can_start(kinds, p) && (ctrl_st >> 8) == cbase, p);
}

#undef BUSTER_WF_WALK_STMT_EXPR
#undef BUSTER_WF_WALK_OPEN
#undef BUSTER_WF_WALK_FULL
