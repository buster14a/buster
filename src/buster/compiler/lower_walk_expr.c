// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The walk over the tokens of an expression, one text for all emitters (#6089). It is included once for each:
//   - for -O0's micro-ops, wf_eval_expr (compiler/lower.c)
//   - with BUSTER_WF_WALK_REST 1 for -O0 again, an expression whose first operand has been read, wf_eval_rest_cold (compiler/lower.c)
//   - with BUSTER_WF_WALK_IR 1 for the optimizing driver's IR, wf_sink_walk_expr (compiler/lower.c)
//   - with BUSTER_WF_WALK_TYPES 1 for the types of what isn't evaluated, wf_type_walk_expr (compiler/lower_walk_types.c)
//
// What stands outside `#if` is the same for all: which token may stand where, precedence, and the limits. Inside is what an emitter does with it,
// and where it keeps a value that waits.
//
// Op-cache-locked, sentinel-terminated, zero-end-param single-pass Pratt expression evaluator (#5098).
// d_osp packs: osp[5:0] | comma_ok[6] | has_ol[7] | dst_reg[11:8] | vtop_cc[15:12] | reg_base[19:16] | cast_sp[23:20] | rel_p[31:24].
// osp counts the operators that wait for the IR and for types. -O0's walk has none in d_osp: its state is what fits the registers that its helpers keep.
//   slot   where the next value that waits goes, whose register is wf_sreg[slot]: reg_base, and one more for each that waits
//   os     the next free entry of expr_ostk. Each operator that is read puts the one before it there, the first one a zero, and each that is
//          applied takes that back, so neither asks whether there is one
//   ik     the token that p stands at behind an operand
//   cc     the condition that the last micro-op, a SETCC, has: only from an operator that is applied to the next token. The helpers get
//          it in d_osp's bits.
// expr_io has it for the helpers: p, d_osp, slot and, in expr_os, os. The functions that apply an operator (wf_apply_binary_hot,
// wf_apply_prefix_warm and wf_apply_last_warm) call nothing on their usual ways, so that they work in the registers that a call may change, and the walk needs none of those.
// tile->kind[expr_end] is guaranteed WF_TOK_RBRACE or WF_TOK_EOF -> ZERO `end` param, ZERO bounds branches!
// Where comma_ok, has_ol and reg_base's top bit, which a condition sets, are just BUSTER_WF_EXPR_UNUSED, nobody uses the value (#5741).

#define BUSTER_WF_WALK_MOPS (!BUSTER_WF_WALK_IR && !BUSTER_WF_WALK_TYPES)
#if !BUSTER_WF_WALK_TYPES
#define BUSTER_WF_WALK_BEHIND(p) kinds[p]
#endif

#if BUSTER_WF_WALK_IR
#define BUSTER_WF_WALK_OPS eng->expr_ostk
// Around a call that reads tokens itself: what waits here is where that call's own walk doesn't write.
#define BUSTER_WF_WALK_LEAVE()                                     \
    do                                                             \
    {                                                              \
        const uint32_t osp_c = d_osp & 0x3fu;                      \
        eng->expr_stk_top = sb + (vsp > osp_c ? vsp : osp_c) + 1u; \
        sink->cast_top = cast_base + ((d_osp >> 20) & 15u);        \
        sink->vstk_vsp[ed] = (uint16_t)vsp;                        \
    } while (0)
#define BUSTER_WF_WALK_RETURN()     \
    do                              \
    {                               \
        eng->expr_stk_top = sb;     \
        sink->cast_top = cast_base; \
    } while (0)
// Whether the emitter refused something, or an error was found.
#define BUSTER_WF_WALK_STOPPED() BUSTER_UNLIKELY(*sink->refused_ptr != 0u)
#define BUSTER_WF_WALK_FULL() wf_sink_refuse_cap(sink, "expression stack capacity exceeded")
#elif BUSTER_WF_WALK_TYPES
#define BUSTER_WF_WALK_OPS tw->ops
#define BUSTER_WF_WALK_LEAVE()                                 \
    do                                                         \
    {                                                          \
        const uint32_t osp_c = d_osp & 0x3fu;                  \
        tw->top = sb + (vsp > osp_c ? vsp : osp_c) + 1u;       \
        tw->cast_top = cast_base + ((d_osp >> 20) & 15u);      \
    } while (0)
#define BUSTER_WF_WALK_RETURN()     \
    do                              \
    {                               \
        tw->top = sb;               \
        tw->cast_top = cast_base;   \
    } while (0)
#define BUSTER_WF_WALK_FULL() wf_fail_untyped_cold(eng, "expression stack capacity exceeded")
// What stands behind an operand. A question can be about a part of an expression, which ends where nothing in the tokens says so.
#define BUSTER_WF_WALK_BEHIND(p) ((p) < tw->limit ? kinds[p] : (uint8_t)WF_TOK_SEMI)
#else
#define BUSTER_WF_WALK_FULL() wf_fail_cold(eng, "expression stack capacity exceeded")
#endif

#if BUSTER_WF_WALK_IR
__attribute__((noinline BUSTER_WF_PLACED(".text.wf_opt_b1")))
static WfB1Val wf_sink_walk_expr(WfEngine* eng, uint32_t p, uint32_t d_osp)
#elif BUSTER_WF_WALK_TYPES
BUSTER_WF_COLD
static WfExprInfo wf_type_walk_expr(WfEngine* eng, WfTypeWalk* tw, uint32_t p, uint32_t d_osp)
#elif BUSTER_WF_WALK_REST
BUSTER_WF_COLD_OZ
static WfExprOut wf_eval_rest_cold(WfEngine* eng, WfVal first, uint32_t from, uint32_t d_osp)
#else
BUSTER_WF_HOT_BE_FAST
static WfExprOut wf_eval_expr(WfEngine* eng, uint32_t from, uint32_t d_osp)
#endif
{
#if BUSTER_WF_WALK_TYPES
    const uint8_t* const restrict kinds = eng->tile->kind;
#else
    const uint8_t* const restrict kinds = eng->tok_kind;
#endif
#if BUSTER_WF_WALK_IR
    const uint32_t* const restrict datas = eng->tok_data;
    WfB1SinkCtx* const sink = (WfB1SinkCtx*)eng->opt->b1_sink;
    const uint32_t sb = eng->expr_stk_top;
    const uint32_t cast_base = sink->cast_top;
    WfB1Val vtop = { 0u, wf_ty_scalar(2u, false), (uint32_t)WF_B1_V_IMM_I };

    if (BUSTER_UNLIKELY(sb >= (BUSTER_WF_EXPR_STACK_CAP - 32u) || sink->expr_depth >= 120u || *sink->refused_ptr != 0u))
    {
        if (*sink->refused_ptr == 0u)
        {
            wf_sink_refuse_cap(sink, "expression stack/depth capacity exceeded");
        }
        sink->expr_next_p = p;
    }
    else
    {
        const uint32_t ed = sink->expr_depth;
        sink->vstk_sb[ed] = (uint16_t)sb;
        sink->vstk_vsp[ed] = 0u;
        sink->expr_depth = ed + 1u;
#elif BUSTER_WF_WALK_TYPES
    eng->type_walks += 1u;
    const uint32_t* const restrict datas = eng->tile->data;
    const uint32_t sb = tw->top;
    const uint32_t cast_base = tw->cast_top;
    WfExprInfo vtop = wf_type_int_value();

    if (BUSTER_UNLIKELY(sb >= BUSTER_WF_TYPE_STACK - 32u))
    {
        BUSTER_WF_WALK_FULL();
        tw->next = p;
    }
    else
    {
#else
    // The token has 64 bits. With 32 the compiler extends it for most of its uses as an address: 0.2% of the instructions that compiling sqlite3.c
    // takes. The walk's other indexes gain nothing by that.
    uint64_t p = from;
    WfExprOut result;

    if (BUSTER_UNLIKELY(eng->expr_stk_top >= (BUSTER_WF_EXPR_STACK_CAP - 32u)))
    {
        wf_fail_cold(eng, "expression stack capacity exceeded");
        result = (WfExprOut){ .v = wf_val_pack((uint8_t)((d_osp >> 8) & 15u), 0u, wf_ty_scalar(2u, false), 0), .next_p = p, .cc = 0u };
    }
    else
    {
#endif
        uint32_t otop = 0u;
#if !BUSTER_WF_WALK_MOPS
        uint32_t vsp = 0u;
#else
        const uint32_t sb = eng->expr_stk_top;
        uint32_t slot = (d_osp >> 16) & 7u;
        uint32_t os = sb;
        WfVal* const waits = (WfVal*)(void*)((uint8_t*)eng->expr_vstk + ((uint64_t)sb - slot) * sizeof(WfVal)); // by slot
        uint32_t cc;
#if BUSTER_WF_WALK_REST
        uint32_t ik = kinds[p];
        WfVal vtop = first; // a call's
        bool skip_atom = true;
        wf_place_mark_value(eng, first);
#else
        uint32_t ik = 0u;
        WfVal vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
#endif
#endif
        bool done = false;
#if BUSTER_WF_WALK_IR
        bool skip_atom = false;
        if (BUSTER_UNLIKELY((sink->pre_vtop.meta & 0x0Fu) != WF_B1_V_NONE))
        {
            vtop = sink->pre_vtop;
            sink->pre_vtop = (WfB1Val){ 0u, 0u, 0u };
            skip_atom = true;
        }
#endif

        for (;;)
        {
#if BUSTER_WF_WALK_MOPS
            if (BUSTER_UNLIKELY(eng->mop_count >= BUSTER_WF_MOP_MID_FLUSH_AT))
            {
                wf_flush_mops_cold(eng);
            }
#endif

            // 1. Atom (sentinel-terminated: WF_TOK_RBRACE / WF_TOK_EOF exits cleanly!)
#if BUSTER_WF_WALK_IR || BUSTER_WF_WALK_REST
            for (; !skip_atom;)
#else
            for (;;)
#endif
            {
                const uint8_t k = kinds[p];
#if BUSTER_WF_WALK_IR
                if (BUSTER_LIKELY(k == WF_TOK_IDENT))
                {
                    const uint32_t id = datas[p];
                    if (BUSTER_UNLIKELY(kinds[p + 1u] == WF_TOK_LPAREN))
                    {
                        BUSTER_WF_WALK_LEAVE();
                        vtop = wf_sink_eval_direct_call(sink, id, &p);
                        BUSTER_WF_WALK_RETURN();
                        if (BUSTER_WF_WALK_STOPPED())
                        {
                            done = true;
                        }
                        break;
                    }
                    const WfB1LocFast lf = sink->loc_fast[id];
                    if (BUSTER_LIKELY(lf.meta_fast != 0u))
                    {
                        vtop = (WfB1Val){ (uint64_t)lf.var_id, lf.wf_ty, lf.meta_fast };
                        p += 1u;
                        break;
                    }
                    vtop = wf_sink_eval_ident(sink, id, p);
                    p += 1u;
                    if (BUSTER_WF_WALK_STOPPED())
                    {
                        done = true;
                    }
                    break;
                }
                if (BUSTER_LIKELY(k == WF_TOK_INT))
                {
                    vtop = (WfB1Val){ (uint64_t)(int64_t)(int32_t)datas[p++], wf_ty_scalar(2u, false), (uint32_t)WF_B1_V_IMM_I };
                    break;
                }
#elif BUSTER_WF_WALK_TYPES
                if (BUSTER_LIKELY(k == WF_TOK_IDENT))
                {
                    if (kinds[p + 1u] == WF_TOK_LPAREN)
                    {
                        BUSTER_WF_WALK_LEAVE();
                        vtop = wf_type_call_cold(eng, tw, &p);
                        BUSTER_WF_WALK_RETURN();
                    }
                    else
                    {
                        vtop = wf_type_name(eng, tw, p);
                        p += 1u;
                    }
                    break;
                }
                if (k == WF_TOK_INT)
                {
                    vtop = wf_type_int_value();
                    vtop.flags = datas[p] == 0u ? BUSTER_WF_EXPR_NULL_POINTER : 0u;
                    p += 1u;
                    break;
                }
#else
                if (BUSTER_LIKELY((uint32_t)(k - WF_TOK_IDENT) <= 1u))
                {
                    _Static_assert(WF_TOK_INT == WF_TOK_IDENT + 1u, "WF_TOK_IDENT and WF_TOK_INT must be adjacent");
                    const uint32_t d = eng->tok_data[p];
                    ik = kinds[p + 1u];
                    if (BUSTER_UNLIKELY((((uint32_t)k << 8) | ik) == (((uint32_t)WF_TOK_IDENT << 8) | WF_TOK_LPAREN)))
                    {
                        eng->expr_os = os;
                        const WfExprOut call = wf_eval_direct_call_hot(eng, d, p, d_osp, slot);
                        vtop = call.v;
                        wf_place_mark_value(eng, vtop);
                        p = call.next_p;
                        ik = kinds[p];
                        break;
                    }
                    const uint32_t is_int = (uint32_t)k - WF_TOK_IDENT;
                    const WfBind bv = eng->binds[d & (is_int - 1u)];
                    eng->place_mark |= eng->ident_ty_extra[d & (is_int - 1u)];
                    const WfVal imm_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)d);
                    vtop = is_int != 0u ? imm_v : bv;
                    if (BUSTER_UNLIKELY((((uint32_t)bv & BUSTER_WF_VAL_FAST_LOCAL) | is_int) == 0u))
                    {
                        vtop = wf_leaf_warm(eng, p, wf_sreg[slot], d_osp >> 24);
                    }
                    p += 1u;
                    break;
                }
#endif
                if ((wf_role_lut[k] & BUSTER_WF_ROLE_UNARY) != 0u)
                {
#if !BUSTER_WF_WALK_MOPS
                    if (otop != 0u)
                    {
                        // A full operator stack fails the compile (#5437), and the walk for types drops the pending operator.
                        if (BUSTER_UNLIKELY((d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT))
                        {
                            BUSTER_WF_WALK_FULL();
#if BUSTER_WF_WALK_IR
                            done = true;
                            break;
#endif
                        }
                        else
                        {
                            BUSTER_WF_WALK_OPS[sb + (d_osp & 0x3fu)] = otop;
                            d_osp += 1u;
                        }
                    }
#else
                    if ((k == WF_TOK_MINUS || k == WF_TOK_BITNOT) && kinds[p + 1u] == WF_TOK_INT && (int32_t)wf_op_lut32[kinds[p + 2u]] >= 0)
                    {
                        // `-1` is a constant like any other: an `int` whose value is there.
                        const uint32_t d = eng->tok_data[p + 1u];
                        vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)(k == WF_TOK_MINUS ? 0u - d : ~d));
                        p += 2u;
                        ik = kinds[p];
                        break;
                    }
                    // A full operator stack fails the compile (#5437) and loses the operator below the pending one, so that each that is applied
                    // still finds one to take back.
                    if (BUSTER_UNLIKELY(os > BUSTER_WF_EXPR_OSP_LIMIT) && !wf_expr_has_room(eng, sb, os))
                    {
                        BUSTER_WF_WALK_FULL();
                        os -= 1u;
                    }
                    eng->expr_ostk[os++] = otop;
#endif
                    otop = (d_osp & 0xff000000u) | 0xe0100u | (uint32_t)k;
                    p += 1u;
                    continue;
                }
                if (k == WF_TOK_LPAREN)
                {
                    const uint8_t k1 = kinds[p + 1u];
#if BUSTER_WF_WALK_IR
                    const bool is_lp_ty = (wf_role_lut[k1] & BUSTER_WF_ROLE_TYPE_START) != 0u || k1 == WF_TOK_LBRACE ||
                                          (k1 == WF_TOK_IDENT &&
                                           ((wf_role_lut[kinds[p + 2u]] & BUSTER_WF_ROLE_AFTER_TDEF) != 0u ||
                                            kinds[p + 2u] == WF_TOK_LPAREN) &&
                                           wf_sink_is_decl_ident(sink, datas[p + 1u]));
#elif BUSTER_WF_WALK_TYPES
                    const bool is_lp_ty = k1 == WF_TOK_LBRACE || wf_can_start_type(eng, k1, datas[p + 1u]);
#else
                    const bool is_lp_ty = (wf_role_lut[k1] & BUSTER_WF_ROLE_TYPE_START) != 0u || k1 == WF_TOK_LBRACE ||
                                          (k1 == WF_TOK_IDENT && (wf_role_lut[kinds[p + 2u]] & BUSTER_WF_ROLE_AFTER_TDEF) != 0u &&
                                           wf_bind_sym_kind(eng->binds[eng->tok_data[p + 1u]]) == WF_SYM_TYPEDEF);
#endif
                    if (BUSTER_UNLIKELY(is_lp_ty))
                    {
#if BUSTER_WF_WALK_IR
                        const uint32_t osp_c = d_osp & 0x3fu;
                        eng->expr_stk_top = sb + (vsp > osp_c ? vsp : osp_c) + 1u;
                        sink->cast_top = cast_base;
                        sink->vstk_vsp[ed] = (uint16_t)vsp;
                        WfB1Val lp_val = vtop;
                        const uint32_t lrc = wf_sink_eval_lparen_type(sink, &p, &d_osp, &otop, sb, &lp_val);
                        BUSTER_WF_WALK_RETURN();
                        if (BUSTER_WF_WALK_STOPPED())
                        {
                            done = true;
                            break;
                        }
                        if (lrc != 0u)
                        {
                            if (lrc == 1u)
                            {
                                continue;
                            }
                            vtop = lp_val;
                            break;
                        }
#elif BUSTER_WF_WALK_TYPES
                        BUSTER_WF_WALK_LEAVE();
                        const uint32_t lrc = wf_type_lparen_cold(eng, tw, &p, &d_osp, &otop, sb, cast_base, &vtop);
                        BUSTER_WF_WALK_RETURN();
                        if (lrc == 1u)
                        {
                            continue;
                        }
                        if (lrc != 0u)
                        {
                            break;
                        }
#else
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)slot;
                        eng->expr_io[4] = (uint64_t)otop;
                        eng->expr_os = os;
                        const uint32_t lrc = wf_expr_lparen_type_io_cold(eng);
                        if (lrc != 0u)
                        {
                            p = (uint32_t)eng->expr_io[0];
                            if (lrc == 1u)
                            {
                                d_osp = (uint32_t)eng->expr_io[2];
                                otop = (uint32_t)eng->expr_io[4];
                                os = eng->expr_os;
                                continue;
                            }
                            vtop = eng->expr_io[1];
                            ik = kinds[p];
                            break;
                        }
#endif
                    }
                    d_osp += 0x01000000u;
                    p += 1u;
                    continue;
                }
                if (k == WF_TOK_KW_EXTENSION)
                {
#if BUSTER_WF_ENABLE_TRACE
                    wf_census_skip(eng, WF_CSKIP_EXTENSION_TOK, 1u);
#endif
                    p += 1u;
                    continue;
                }
                // Names and integers are read above, so only the end of the file is below 3: the readers of a declaration and
                // of a body refuse that. Any other token goes on, one that starts no operand too. A call here to refuse that
                // one, or this test left out, costs 0.08-0.25% of a compile's instructions in register allocation (#5836).
                if (k < 3u)
                {
#if BUSTER_WF_WALK_MOPS
                    ik = k;
#endif
                    break;
                }
#if BUSTER_WF_WALK_IR
                BUSTER_WF_WALK_LEAVE();
                vtop = wf_sink_eval_rare_atom(sink, &p);
                BUSTER_WF_WALK_RETURN();
                if (BUSTER_WF_WALK_STOPPED())
                {
                    done = true;
                }
#elif BUSTER_WF_WALK_TYPES
                BUSTER_WF_WALK_LEAVE();
                vtop = wf_type_rare_atom_cold(eng, tw, &p);
                BUSTER_WF_WALK_RETURN();
#else
                eng->expr_io[0] = (uint64_t)p;
                eng->expr_io[2] = (uint64_t)d_osp;
                eng->expr_io[3] = (uint64_t)slot;
                eng->expr_os = os;
                vtop = wf_expr_rare_atom_warm(eng);
                p = (uint32_t)eng->expr_io[0];
                ik = kinds[p];
#endif
                break;
            }
#if BUSTER_WF_WALK_IR || BUSTER_WF_WALK_REST
            skip_atom = false;
#endif
#if BUSTER_WF_WALK_IR
            if (BUSTER_UNLIKELY(done))
            {
                break;
            }
#endif

#if !BUSTER_WF_WALK_MOPS
            // 2. Postfix loop (`->`, `.` inline; `[i]`, `++`, `--` and an indirect call out of line)
            for (;;)
            {
#if BUSTER_WF_WALK_TYPES
                while ((wf_role_lut[BUSTER_WF_WALK_BEHIND(p)] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                {
                    BUSTER_WF_WALK_LEAVE();
                    vtop = wf_type_postfix_cold(eng, tw, vtop, &p);
                    BUSTER_WF_WALK_RETURN();
                }
                uint8_t ik = BUSTER_WF_WALK_BEHIND(p);
#else
                uint8_t ik = kinds[p];
                if ((wf_role_lut[ik] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                {
#pragma clang loop vectorize(disable) unroll(disable)
                    do
                    {
                        if (BUSTER_LIKELY(ik == WF_TOK_ARROW || ik == WF_TOK_DOT))
                        {
                            vtop = wf_b1_emit_member((WfB1FnCtx*)sink->fc_ptr, vtop, ik == WF_TOK_ARROW, datas[p + 1u]);
                            p += 2u;
                        }
                        else
                        {
                            BUSTER_WF_WALK_LEAVE();
                            vtop = wf_sink_eval_postfix_slow(sink, vtop, &p);
                            BUSTER_WF_WALK_RETURN();
                        }
                        if (BUSTER_WF_WALK_STOPPED())
                        {
                            done = true;
                            break;
                        }
                        ik = kinds[p];
                    }
                    while ((wf_role_lut[ik] & BUSTER_WF_ROLE_POSTFIX) != 0u);
                    if (BUSTER_UNLIKELY(done))
                    {
                        break;
                    }
                }
#endif
                // 3. Infix / closing parens / stop (single-LUT dispatch via wf_op_lut32[256] -> kills 5 branches/token!)
                if (BUSTER_UNLIKELY(((uint32_t)(ik == WF_TOK_RPAREN) & (uint32_t)(d_osp >= 0x01000000u)) != 0u))
                {
#pragma clang loop vectorize(disable) unroll(disable)
                    do
                    {
                        d_osp -= 0x01000000u;
                        p += 1u;
                        ik = BUSTER_WF_WALK_BEHIND(p);
                        if ((wf_role_lut[ik] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                        {
                            break;
                        }
                    }
                    while (ik == WF_TOK_RPAREN && d_osp >= 0x01000000u);
                }

                uint32_t push_op = wf_op_lut32[ik] & BUSTER_WF_OP_BITS;
#if BUSTER_WF_WALK_TYPES
                // The operand of `sizeof` ends in front of a binary operator.
                push_op = (d_osp & BUSTER_WF_TYPE_UNARY) != 0u && d_osp < 0x01000000u && push_op != 0x1f0000u ? 0u : push_op;
#endif
                if (BUSTER_UNLIKELY((push_op | otop) == 0u))
                {
                    done = true;
                    break;
                }
                p += 1u;
                if (BUSTER_LIKELY(push_op < 0x100000u))
                {
                    push_op |= (d_osp & 0xff000000u) & (0u - (uint32_t)(push_op != 0u));
                }
                else if (push_op == 0x1f0000u)
                {
                    push_op = (d_osp & 0xff000000u) | 0xf0000u;
                    p -= 1u;
                }
                else if (d_osp >= 0x01000000u || ((push_op & 1u) != 0u && (d_osp & 0x40u) != 0u))
                {
                    push_op = (d_osp & 0xff000000u) | (push_op & 0xfffffu);
                }
                else
                {
                    push_op = 0u;
                }

                // 4. Precedence-climb reduction
                const uint32_t thresh = push_op & UINT32_C(0xffff8000);
#pragma clang loop vectorize(disable) unroll(disable)
                while (otop > thresh)
                {
                    const uint32_t op_packed = otop;
#if BUSTER_WF_WALK_IR
                    const uint32_t has_o = (uint32_t)((d_osp & 0x3fu) != 0u);
                    d_osp -= has_o;
                    const uint32_t popped = eng->expr_ostk[sb + (d_osp & 0x3fu)];
                    uint32_t mo = 0u - has_o;
                    __asm__("" : "+r"(mo));
                    otop = popped & mo;
#else
                    if ((d_osp & 0x3fu) != 0u)
                    {
                        d_osp -= 1u;
                        otop = tw->ops[sb + (d_osp & 0x3fu)];
                    }
                    else
                    {
                        otop = 0u;
                    }
#endif
                    if (BUSTER_LIKELY((op_packed & 0x180u) == 0u))
                    {
                        if (BUSTER_UNLIKELY(vsp == 0u))
                        {
                            break;
                        }
                        vsp -= 1u;
#if BUSTER_WF_WALK_IR
                        const WfB1Val lv = sink->vstk[sb + vsp];
                        const uint8_t tok = (uint8_t)((op_packed >> 9) & 0x3fu);
                        WfB1FnCtx* const fc = (WfB1FnCtx*)sink->fc_ptr;
                        eng->place_value |= tok < WF_TOK_LOR ? BUSTER_WF_VAL_LVAL : 0u; // `(x = y).z`
                        vtop = tok == WF_TOK_ASSIGN                 ? wf_b1_store_to_lval(fc, lv, vtop)
                               : BUSTER_UNLIKELY(tok < WF_TOK_LOR) ? wf_b1_emit_assign(fc, tok, lv, vtop)
                                                                    : wf_b1_emit_binop(fc, tok, lv, vtop);
#else
                        vtop = wf_type_binary_cold(eng, tw, (uint8_t)((op_packed >> 9) & 0x3fu), sb + vsp, vtop);
#endif
                    }
                    else if (BUSTER_LIKELY((op_packed & 0x100u) != 0u))
                    {
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
#if BUSTER_WF_WALK_IR
                        uint32_t cty = 0u;
                        uint32_t ccode = 0u;
                        eng->place_end = p;
                        if (uop == 0xfeu)
                        {
                            d_osp -= 0x100000u;
                            const uint32_t cidx = cast_base + ((d_osp >> 20) & 15u);
                            cty = sink->cast_wty[cidx];
                            ccode = sink->cast_code[cidx];
                        }
                        vtop = wf_sink_eval_unary_or_cast(sink, uop, vtop, cty, ccode);
#else
                        BUSTER_WF_WALK_LEAVE();
                        d_osp -= uop == 0xfeu ? 0x100000u : 0u;
                        if (BUSTER_UNLIKELY(uop == WF_TOK_AMP && eng->place_asks_register != 0u))
                        {
                            wf_place_ask_register_cold(eng, p - 1u);
                        }
                        vtop = wf_type_unary_cold(eng, tw, uop, vtop, uop == 0xfeu ? &tw->casts[cast_base + ((d_osp >> 20) & 15u)] : NULL);
                        BUSTER_WF_WALK_RETURN();
#endif
                    }
                    else
                    {
#if BUSTER_WF_WALK_IR
                        const bool test = (d_osp & 0x80000u) != 0u && (push_op | otop) == 0u;
                        vtop = wf_sink_sc_reduce(sink, op_packed, vtop, &vsp, test);
#else
                        vtop = wf_type_sc_reduce_cold(eng, tw, op_packed, sb, vtop, &vsp);
#endif
                    }
#if BUSTER_WF_WALK_IR
                    if (BUSTER_WF_WALK_STOPPED())
                    {
                        done = true;
                        break;
                    }
#endif
                }
                if (BUSTER_UNLIKELY(done))
                {
                    break;
                }

                if (BUSTER_UNLIKELY((push_op & 0x80u) != 0u))
                {
#if BUSTER_WF_WALK_IR
                    if (!wf_sink_sc_push(sink, &p, &vsp, &d_osp, &otop, sb, vtop, push_op))
#else
                    if (!wf_type_sc_push_cold(eng, tw, &p, &vsp, &d_osp, &otop, sb, vtop, push_op))
#endif
                    {
                        done = true;
                        break;
                    }
                    break;
                }
#if BUSTER_WF_WALK_IR
                if ((push_op & 0x40u) != 0u)
                {
                    wf_sink_check_store_warm(eng, vtop, p - 1u);
                }
#endif
                if (BUSTER_UNLIKELY((push_op & 0xffffu) == 0u))
                {
                    if (push_op == 0u)
                    {
                        p -= 1u;
                        done = true;
                        break;
                    }
                    continue;
                }
#if BUSTER_WF_WALK_IR
                if (BUSTER_UNLIKELY(sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP ||
                                    (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
                                    sb + (d_osp & 0x3fu) >= BUSTER_WF_EXPR_STACK_CAP))
#else
                if (BUSTER_UNLIKELY(!wf_type_push_room(sb, vsp, d_osp)))
#endif
                {
                    BUSTER_WF_WALK_FULL();
                    done = true;
                    break;
                }
#if BUSTER_WF_WALK_IR
                sink->vstk[sb + vsp++] = vtop;
                eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                d_osp += (uint32_t)(otop != 0u);
#else
                tw->behind[sb + vsp] = p;
                tw->vals[sb + vsp++] = vtop;
                if (otop != 0u)
                {
                    tw->ops[sb + (d_osp & 0x3fu)] = otop;
                    d_osp += 1u;
                }
#endif
                otop = push_op & ~UINT32_C(0x8000);
                break;
            }
#else
            // 2. Postfix operators: `->` and `.` here, `[i]`, `++`, `--` and an indirect call out of line
            for (;;)
            {
                uint32_t next_op = wf_op_lut32[ik];
                bool more = (int32_t)next_op < 0;
#pragma clang loop vectorize(disable) unroll(disable)
                while (more)
                {
                    const uint32_t is_arrow = ik & 1u;
                    _Static_assert((WF_TOK_DOT & 1u) == 0u && WF_TOK_ARROW == WF_TOK_DOT + 1u, "the low bit tells `->` from `.`");
                    // An array decays and a constant has no register yet: those, and what has no members, go out of line.
                    if (BUSTER_LIKELY((ik | 1u) == WF_TOK_ARROW && ((uint32_t)vtop & wf_member_of[is_arrow].mask) == wf_member_of[is_arrow].shape))
                    {
                        const WfVal mf = wf_member_lookup_marked(eng, wf_val_struct_id(vtop), eng->tok_data[p + 1u]);
                        const uint32_t loads = ((uint32_t)vtop >> 4) & is_arrow; // BUSTER_WF_VAL_LVAL: the pointer is in memory
                        const uint32_t mc = eng->mop_count;
                        wf_store_mop_at(eng, mc, wf_load_ptr_mop[slot] | (((uint32_t)vtop & 15u) << 12), vtop);
                        eng->mop_count = mc + loads;
                        // A member carries its displacement in the high word, with the register and stack bit clear.
                        // Dot inherits all three. Arrow starts at the pointer in the base or the newly loaded register.
                        // Thus the low bits do not overlap and the one add also sums displacements modulo 2^32.
                        const WfVal inherited = vtop & wf_member_of[is_arrow].inherits;
                        WfVal loaded = wf_sreg[slot];
                        BUSTER_WF_HERE(loaded);
                        vtop = mf + (__builtin_unpredictable(loads != 0u) ? loaded : inherited);
                        p += 2u;
                    }
                    else
                    {
                        eng->expr_io[0] = vtop;
                        eng->expr_io[1] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)slot;
                        eng->expr_os = os;
                        vtop = wf_expr_postfix_slow_io_cold(eng);
                        p = (uint32_t)eng->expr_io[1];
                    }
                    ik = kinds[p];
                    next_op = wf_op_lut32[ik];
                    more = (int32_t)next_op < 0;
                    if (more && BUSTER_UNLIKELY(eng->mop_count >= BUSTER_WF_MOP_MID_FLUSH_AT))
                    {
                        // An operand has room for one, and a chain of `->` puts one micro-op in for each (#6968).
                        wf_flush_mops_cold(eng);
                    }
                }

                // 3. The operator behind the operand, or where the expression stops
                if (BUSTER_UNLIKELY(d_osp >= 0x01000000u) && ik == WF_TOK_RPAREN)
                {
#pragma clang loop vectorize(disable) unroll(disable)
                    do
                    {
                        d_osp -= 0x01000000u;
                        p += 1u;
                        ik = kinds[p];
                    }
                    while (ik == WF_TOK_RPAREN && d_osp >= 0x01000000u);
                    next_op = wf_op_lut32[ik] & BUSTER_WF_OP_BITS;
                }
                if (BUSTER_UNLIKELY((next_op | otop) == 0u))
                {
                    cc = 0u;
                    done = true;
                    break;
                }
                // Whether the expression stops here is asked only once its operators are applied: until then 0 does as an operator that is below all.
                uint32_t push_op = next_op | (__builtin_unpredictable(next_op != 0u) ? d_osp & 0xff000000u : 0u);
                if (BUSTER_LIKELY(next_op < 0x100000u))
                {
                    p += (uint32_t)(next_op != 0u);
                }
                else if (next_op == 0x1f0000u)
                {
                    // A postfix operator behind a `)`: what is between the parentheses is applied first.
                    push_op ^= 0x100000u;
                }
                else if (d_osp >= 0x01000000u || ((next_op & 1u) != 0u && (d_osp & 0x40u) != 0u))
                {
                    push_op ^= 0x100000u;
                    p += 1u;
                }
                else
                {
                    push_op = 0u;
                }

                // 4. Precedence-climb reduction
                cc = 0u;
#pragma clang loop vectorize(disable) unroll(disable)
                while (otop > push_op)
                {
                    const uint32_t op_packed = otop;
                    os -= 1u;
                    otop = eng->expr_ostk[os];
                    WfApplied applied;
                    if (BUSTER_LIKELY((op_packed & 0x180u) == 0u))
                    {
                        slot -= 1u;
                        applied = wf_apply_binary_hot(eng, waits[slot], vtop, op_packed, slot, push_op | otop, d_osp);
                    }
                    else if (BUSTER_LIKELY((op_packed & 0x100u) != 0u))
                    {
                        eng->place_end = (uint32_t)p + (uint32_t)(push_op == 0u); // behind the token that follows the operand
                        applied = wf_apply_prefix_warm(eng, vtop, op_packed, slot, push_op | otop, d_osp);
                        d_osp -= (uint8_t)op_packed == 0xfeu ? 0x100000u : 0u;
                    }
                    else
                    {
                        slot -= 1u;
                        applied = wf_apply_last_warm(eng, vtop, op_packed, slot, push_op | otop, d_osp | (cc << 12));
                    }
                    vtop = applied.v;
                    cc = applied.cc;
                }

                if (BUSTER_UNLIKELY((push_op & BUSTER_WF_OP_BINARY) == 0u))
                {
                    if ((push_op & 0x80u) != 0u)
                    {
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[1] = (uint64_t)slot;
                        eng->expr_io[2] = (uint64_t)(d_osp | (cc << 12));
                        eng->expr_io[3] = (uint64_t)otop;
                        eng->expr_io[4] = vtop;
                        eng->expr_io[5] = (uint64_t)push_op;
                        eng->expr_os = os;
                        const bool pushed = wf_expr_sc_push_io_cold(eng);
                        if (BUSTER_UNLIKELY(!pushed))
                        {
                            done = true;
                            break;
                        }
                        p = (uint32_t)eng->expr_io[0];
                        slot = (uint32_t)eng->expr_io[1];
                        d_osp = (uint32_t)eng->expr_io[2] & ~UINT32_C(0xf000);
                        otop = (uint32_t)eng->expr_io[3];
                        os = eng->expr_os;
                        break;
                    }
                    if (push_op == 0u)
                    {
                        done = true;
                        break;
                    }
                    continue;
                }
                // An assignment, whose right side hasn't been read: the marks are of its left side, and that has to be an object. This nearly never holds, whatever the
                // operator is. A test that asked first whether it assigns was mispredicted for every eighth operator.
                const uint64_t odd = (eng->place_mark & BUSTER_WF_PLACE_MARKS) | ((uint64_t)((uint32_t)vtop & (uint32_t)(BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_FAST_LOCAL)) - 1u) >> 32;
                _Static_assert((0x40u & 63u) == 0u, "the mark of an assignment is the 64 bits that bzhi keeps");
                if (BUSTER_UNLIKELY(_bzhi_u64(odd, push_op & 0x40u) != 0u))
                {
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = p - 1u;
                    wf_place_check_store_warm(eng);
                }
                eng->place_mark = 0u; // The next operand has marks of its own.
                // A left operand waits in its slot's register: not in rax, rcx or rdx, and not in r11, which is the scratch
                // register of the right operand's code (#5751).
                if (BUSTER_UNLIKELY(((BUSTER_WF_PUSH_MOVE_REGS >> ((uint32_t)vtop & 0x2fu)) & 1u) != 0u && slot < 5u))
                {
                    const uint8_t nr = wf_sreg[slot];
                    // Not by wf_mop_pack: at -O0 that is a call with an argument on the stack, which clang 23.1.4 refuses here with -enable-ipra.
                    wf_em_rr(eng, WF_MOP_MOV_RR | (3u << 6), nr, wf_val_reg(vtop));
                    vtop = (vtop & ~UINT64_C(15)) | (uint64_t)nr;
                }
                if (BUSTER_UNLIKELY(slot >= 5u))
                {
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = (uint64_t)push_op;
                    eng->expr_io[2] = p - 1u;
                    vtop = wf_expr_spill_vtop_io_cold(eng);
                }
                // No value waits without its operator, so neither stack is full below this many operators.
                if (BUSTER_UNLIKELY(os > BUSTER_WF_EXPR_OSP_LIMIT) && !wf_expr_has_room(eng, sb + slot - ((d_osp >> 16) & 7u), os))
                {
                    BUSTER_WF_WALK_FULL();
                    done = true;
                    break;
                }
                waits[slot++] = vtop;
                eng->expr_ostk[os++] = otop;
                otop = push_op ^ BUSTER_WF_OP_FLIP;
                break;
            }
#endif
            if (done)
            {
                break;
            }
        }

#if BUSTER_WF_WALK_IR
        sink->expr_depth -= 1u;
        sink->cast_top = cast_base;
        sink->expr_next_p = p;
    }
    return vtop;
}
#elif BUSTER_WF_WALK_TYPES
        wf_expect(eng, d_osp < 0x01000000u, p); // a `(` that is still open: whoever asks sees only where the operand ends
        tw->next = p;
    }
    return vtop;
}
#else
        if (BUSTER_UNLIKELY(eng->lane_checks != 0u))
        {
            wf_check_lanes_cold(eng, p);
        }
        result = (WfExprOut){ .v = vtop, .next_p = p, .cc = cc };
    }
    return result;
}
#endif

#undef BUSTER_WF_WALK_FULL
#undef BUSTER_WF_WALK_OPS
#undef BUSTER_WF_WALK_MOPS
#undef BUSTER_WF_WALK_BEHIND
#if BUSTER_WF_WALK_IR
#undef BUSTER_WF_WALK_STOPPED
#endif
#if BUSTER_WF_WALK_IR || BUSTER_WF_WALK_TYPES
#undef BUSTER_WF_WALK_LEAVE
#undef BUSTER_WF_WALK_RETURN
#endif
