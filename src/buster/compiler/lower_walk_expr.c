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
#define BUSTER_WF_WALK_OPS eng->expr_ostk
#define BUSTER_WF_WALK_FULL() wf_fail_cold(eng, "expression stack capacity exceeded")
#endif

#if BUSTER_WF_WALK_IR
__attribute__((noinline, section(".text.wf_opt_b1")))
static WfB1Val wf_sink_walk_expr(WfEngine* eng, uint32_t p, uint32_t d_osp)
#elif BUSTER_WF_WALK_TYPES
BUSTER_WF_COLD
static WfExprInfo wf_type_walk_expr(WfEngine* eng, WfTypeWalk* tw, uint32_t p, uint32_t d_osp)
#elif BUSTER_WF_WALK_REST
BUSTER_WF_COLD_OZ
static WfExprOut wf_eval_rest_cold(WfEngine* eng, WfVal first, uint32_t from, uint32_t state)
#else
BUSTER_WF_HOT_BE_PM
static WfExprOut wf_eval_expr(WfEngine* eng, uint32_t from, uint32_t state)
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
    // The walk's three indexes, p, vsp and mc, have 64 bits. With 32 the compiler keeps some twice, and extends them for most of their uses as an
    // address: 1% of the instructions that compiling sqlite3.c takes.
    uint64_t p = from;
    uint32_t d_osp = state;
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
        uint64_t vsp = 0u;
        const uint32_t sb = eng->expr_stk_top;
        uint64_t mc = eng->mop_count;
#if BUSTER_WF_WALK_REST
        WfVal vtop = first; // a call's
        bool skip_atom = true;
        wf_place_mark_value(eng, first);
#else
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
            if (BUSTER_UNLIKELY(mc >= BUSTER_WF_MOP_MID_FLUSH_AT))
            {
                eng->mop_count = mc;
                wf_flush_mops_cold(eng);
                mc = eng->mop_count;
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
                    const uint32_t k1 = kinds[p + 1u];
                    d_osp &= ~UINT32_C(0xf000);
                    if (BUSTER_UNLIKELY((((uint32_t)k << 8) | k1) == (((uint32_t)WF_TOK_IDENT << 8) | WF_TOK_LPAREN)))
                    {
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)vsp;
                        eng->mop_count = mc;
                        vtop = wf_eval_direct_call_hot(eng, d);
                        wf_place_mark_value(eng, vtop);
                        p = (uint32_t)eng->expr_io[0];
                        mc = eng->mop_count;
                        break;
                    }
                    const bool is_id = (k == WF_TOK_IDENT);
                    const WfBind bv = eng->binds[is_id ? d : 0u];
                    eng->place_mark |= eng->ident_ty_extra[is_id ? d : 0u];
                    const WfVal imm_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)d);
                    vtop = is_id ? bv : imm_v;
                    if (BUSTER_UNLIKELY((((uint32_t)bv & BUSTER_WF_VAL_FAST_LOCAL) | (uint32_t)(k ^ WF_TOK_IDENT)) == 0u))
                    {
                        eng->mop_count = mc;
                        vtop = wf_leaf_warm(eng, p, wf_sreg[((d_osp >> 16) & 7u) + vsp], d_osp >> 24);
                        mc = eng->mop_count;
                    }
                    p += 1u;
                    break;
                }
#endif
                if ((wf_role_lut[k] & BUSTER_WF_ROLE_UNARY) != 0u)
                {
                    if (otop != 0u)
                    {
                        // A full operator stack fails the compile and drops the pending operator (#5437).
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
                        eng->expr_io[3] = (uint64_t)vsp;
                        eng->expr_io[4] = (uint64_t)otop;
                        eng->mop_count = mc;
                        const uint32_t lrc = wf_expr_lparen_type_io_cold(eng);
                        mc = eng->mop_count;
                        if (lrc != 0u)
                        {
                            p = (uint32_t)eng->expr_io[0];
                            if (lrc == 1u)
                            {
                                d_osp = (uint32_t)eng->expr_io[2];
                                otop = (uint32_t)eng->expr_io[4];
                                continue;
                            }
                            vtop = eng->expr_io[1];
                            d_osp &= ~UINT32_C(0xf000);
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
                eng->expr_io[3] = (uint64_t)vsp;
                eng->mop_count = mc;
                vtop = wf_expr_rare_atom_warm(eng);
                p = (uint32_t)eng->expr_io[0];
                mc = eng->mop_count;
                d_osp &= ~UINT32_C(0xf000);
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

            // 2. Postfix loop (`->`, `.` inline; `[i]`, `++`, `--` and an indirect call out of line)
            for (;;)
            {
#if BUSTER_WF_WALK_IR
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
#elif BUSTER_WF_WALK_TYPES
                while ((wf_role_lut[BUSTER_WF_WALK_BEHIND(p)] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                {
                    BUSTER_WF_WALK_LEAVE();
                    vtop = wf_type_postfix_cold(eng, tw, vtop, &p);
                    BUSTER_WF_WALK_RETURN();
                }
                uint8_t ik = BUSTER_WF_WALK_BEHIND(p);
#else
#pragma clang loop vectorize(disable) unroll(disable)
                while ((wf_role_lut[kinds[p]] & BUSTER_WF_ROLE_POSTFIX) != 0u)
                {
                    const uint8_t pk = kinds[p];
                    const uint8_t sv = wf_sreg[((d_osp >> 16) & 7u) + vsp];
                    d_osp &= ~UINT32_C(0xf000);
                    if (BUSTER_LIKELY(pk == WF_TOK_ARROW || pk == WF_TOK_DOT))
                    {
                        const bool is_arrow = (pk == WF_TOK_ARROW);
                        // An array decays and a constant has no register yet: those, and what has no members, go out of line.
                        const uint32_t shape = ((uint32_t)vtop ^ (wf_member_shape(is_arrow) << 8)) & ((BUSTER_WF_TY_SHAPE << 8) | (is_arrow ? (uint32_t)BUSTER_WF_VAL_IMM : 0u));
                        // So does a member once the ring of micro-ops is nearly full: a chain of `->` puts one in for each (#6968).
                        const uint32_t full = (mc + (BUSTER_WF_MOP_RING_CAP - BUSTER_WF_MOP_MID_FLUSH_AT)) & BUSTER_WF_MOP_RING_CAP;
                        if (BUSTER_LIKELY((shape | full) == 0u))
                        {
                            const uint8_t base_reg = wf_val_reg(vtop);
                            const WfVal mf = wf_member_lookup_marked(eng, wf_val_struct_id(vtop), eng->tok_data[p + 1u]);
                            const uint32_t need_ld = (uint32_t)(is_arrow && (vtop & BUSTER_WF_VAL_LVAL) != 0u);
                            wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, sv, base_reg, 0u, 0u, wf_val_disp(vtop)));
                            mc += need_ld;
                            // A member carries its displacement in the high word, with the register and stack bit clear.
                            // Dot inherits all three. Arrow starts at the pointer in the base or the newly loaded register.
                            // Thus the low bits do not overlap and the one add also sums displacements modulo 2^32.
                            const WfVal dot_mask = UINT64_C(0xffffffff00000000) | BUSTER_WF_VAL_STACK | 15u;
                            const WfVal inherited = vtop & (is_arrow ? UINT64_C(15) : dot_mask);
                            vtop = mf + (need_ld ? sv : inherited);
                            p += 2u;
                            continue;
                        }
                    }
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = (uint64_t)p;
                    eng->expr_io[2] = (uint64_t)d_osp;
                    eng->expr_io[3] = (uint64_t)vsp;
                    eng->mop_count = mc;
                    vtop = wf_expr_postfix_slow_io_cold(eng);
                    p = (uint32_t)eng->expr_io[1];
                    mc = eng->mop_count;
                }
                uint8_t ik = kinds[p];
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

                uint32_t push_op = wf_op_lut32[ik];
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
#elif BUSTER_WF_WALK_TYPES
                    if ((d_osp & 0x3fu) != 0u)
                    {
                        d_osp -= 1u;
                        otop = tw->ops[sb + (d_osp & 0x3fu)];
                    }
                    else
                    {
                        otop = 0u;
                    }
#else
                    if ((d_osp & 0x3fu) != 0u)
                    {
                        d_osp -= 1u;
                        otop = eng->expr_ostk[sb + (d_osp & 0x3fu)];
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
#elif BUSTER_WF_WALK_TYPES
                        vtop = wf_type_binary_cold(eng, tw, (uint8_t)((op_packed >> 9) & 0x3fu), sb + vsp, vtop);
#else
                        const WfVal lv = eng->expr_vstk[sb + vsp];
                        const WfVal rv = vtop;
                        const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
                        const uint32_t lv_lo = (uint32_t)lv;
                        const uint32_t rv_lo = (uint32_t)rv;
                        const uint32_t lv_ty = lv_lo >> 8;
                        const uint64_t lf = wf_operand_form[_pext_u32(lv_lo, BUSTER_WF_FORM_INDEX)];
                        const uint64_t rf = wf_operand_form[_pext_u32(rv_lo, BUSTER_WF_FORM_INDEX)];
                        const uint32_t bad = ((lv_lo & (uint32_t)lf) | (rv_lo & (uint32_t)rf)) & BUSTER_WF_FORM_CHECK;
                        const uint32_t cross = (uint32_t)(lf >> 32) & (uint32_t)(rf >> 40);
                        const uint8_t tok = (uint8_t)((op_packed >> 9) & 0x3fu);
                        if (tok == WF_TOK_ASSIGN)
                        {
                            const uint32_t lsz = (uint32_t)(lf >> 12) & 3u;
                            const uint32_t atomic = lv_lo & (eng->ptr_assign_cold << 8); // an `_Atomic` pointer, once the unit has one
                            const bool l_is_reg = (lv_lo & BUSTER_WF_VAL_LVAL) == 0u;
                            // An assignment's value is the converted one (#5741). A statement's has no user and needs no conversion.
                            const uint32_t used = push_op | otop | ((d_osp ^ BUSTER_WF_EXPR_UNUSED) & BUSTER_WF_EXPR_USES);
                            const uint32_t checks = used == 0u ? 0x42u : 0xc2u;
                            const uint32_t differ = wf_types_differ(lv_ty, rv_lo >> 8, rv);
                            if (BUSTER_LIKELY((bad | atomic | (cross & checks) | differ) == 0u))
                            {
                                const uint32_t slot = ((d_osp >> 16) & 7u) + vsp;
                                uint8_t sreg_v;
                                if (l_is_reg)
                                {
                                    eng->place_registers |= lv_lo;
                                    sreg_v = (uint8_t)(lv_lo & 15u);
                                }
                                else if (slot < 8u || (rv_lo & (BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) != 0u)
                                {
                                    sreg_v = (((lv_lo & BUSTER_WF_VAL_STACK) != 0u || (lv_lo & 15u) != target_reg)
                                                  ? target_reg
                                                  : (target_reg == WF_REG_R11 ? WF_REG_RCX : WF_REG_R11));
                                }
                                else
                                {
                                    sreg_v = (uint8_t)(rv_lo & 15u);
                                }
                                const uint32_t load_lo = (uint8_t)rf | (uint32_t)((rf >> 8) & (lsz == 3u ? 64u : 0u));
                                wf_store_mop32(eng, mc, load_lo | ((uint32_t)sreg_v << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                                mc += (uint32_t)((rv_lo & 0x3fu) != (uint32_t)sreg_v);
                                if (!l_is_reg)
                                {
                                    const uint32_t st_op_sz = (UINT32_C(0xE4A4A6A5) >> (lsz << 3)) & 0xffu;
                                    wf_store_mop32(eng, mc++, st_op_sz | ((uint32_t)sreg_v << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lv >> 32));
                                }
                                if (!l_is_reg && slot < 8u && sreg_v != target_reg)
                                {
                                    const uint32_t mov_sz = lsz == 3u ? 3u : 2u;
                                    wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, mov_sz, target_reg, sreg_v, 0u, 0u, 0));
                                    sreg_v = target_reg;
                                }
                                vtop = wf_val_pack(sreg_v, 0u, lv_ty, 0);
                                eng->place_mark = BUSTER_WF_PLACE_MARKS; // `(x = y)->z = 1`
                                d_osp &= ~UINT32_C(0xf000);
                                continue;
                            }
                        }
                        else
                        {
                        const uint32_t op_idx = op_packed & 15u;
                        const uint32_t rv_op_sz = wf_binop_op64[op_idx | (rv_lo & 0x30u)];
                        const bool is_cmp = (rv_op_sz & BUSTER_WF_BCMP) != 0u;
                        const uint32_t checks = rv_op_sz >> 16;
                        const uint32_t l_eff = ((uint32_t)lf >> 8) & 7u;
                        const uint32_t r_eff = ((uint32_t)rf >> 8) & 7u;
                        if (BUSTER_LIKELY(((rv_op_sz & 0x100u) | bad | (cross & checks)) == 0u &&
                                          (rv_lo & 0x6fu) != (uint32_t)target_reg))
                        {
                            const bool cmp_reg_lv = is_cmp && ((lv_lo & 0x30u) == 0u);
                            const uint8_t op_dst = cmp_reg_lv ? (uint8_t)(lv_lo & 15u) : target_reg;
                            wf_store_mop32(eng, mc, (uint8_t)lf | ((uint32_t)target_reg << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lv >> 32));
                            mc += (uint32_t)(!cmp_reg_lv && ((lv_lo & 0x3fu) != (uint32_t)target_reg));
                            const uint8_t cc = (uint8_t)((rv_op_sz >> (24u + ((l_eff | r_eff) & 4u))) & 15u);
                            const uint32_t sz_bit = (l_eff & 1u) << 6;
                            const uint32_t is_uns_shr = (op_idx == 10u && (l_eff & 4u) != 0u) ? 1u : 0u;
                            wf_store_mop32(eng, mc++, ((rv_op_sz & 0xffu) - is_uns_shr) | sz_bit | ((uint32_t)op_dst << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
                            wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_SETCC, 2u, target_reg, 0u, cc, 0u, 0));
                            mc += (uint32_t)is_cmp;
                            const uint32_t res_ty = is_cmp ? 2u : ((op_idx == 9u || op_idx == 10u) ? l_eff : (l_eff | r_eff));
                            vtop = (uint64_t)target_reg | ((uint64_t)res_ty << 8);
                            d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)cc << 12);
                            continue;
                        }
                        }
                        eng->expr_io[0] = lv;
                        eng->expr_io[1] = (uint64_t)tok | ((uint64_t)target_reg << 8);
                        eng->expr_io[2] = rv;
                        eng->expr_io[4] = ((d_osp >> 16) & 7u) + vsp;
                        eng->mop_count = mc;
                        vtop = wf_expr_binop_io_cold(eng);
                        mc = eng->mop_count;
                        d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
#endif
                    }
                    else if (BUSTER_LIKELY((op_packed & 0x100u) != 0u))
                    {
#if BUSTER_WF_WALK_IR
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                        uint32_t cty = 0u;
                        uint32_t coty = 0u;
                        eng->place_end = p;
                        if (uop == 0xfeu)
                        {
                            d_osp -= 0x100000u;
                            const uint32_t cidx = cast_base + ((d_osp >> 20) & 15u);
                            cty = sink->cast_wty[cidx];
                            coty = sink->cast_oty[cidx];
                        }
                        vtop = wf_sink_eval_unary_or_cast(sink, uop, vtop, cty, coty);
#elif BUSTER_WF_WALK_TYPES
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                        BUSTER_WF_WALK_LEAVE();
                        d_osp -= uop == 0xfeu ? 0x100000u : 0u;
                        if (BUSTER_UNLIKELY(uop == WF_TOK_AMP && eng->place_asks_register != 0u))
                        {
                            wf_place_ask_register_cold(eng, p - 1u);
                        }
                        vtop = wf_type_unary_cold(eng, tw, uop, vtop, uop == 0xfeu ? &tw->casts[cast_base + ((d_osp >> 20) & 15u)] : NULL);
                        BUSTER_WF_WALK_RETURN();
#else
                        const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                        const uint32_t rty = wf_val_type(vtop);
                        if (uop == WF_TOK_AMP && (vtop & BUSTER_WF_VAL_LVAL) != 0u && BUSTER_LIKELY(((eng->place_value | eng->place_asks_register) & BUSTER_WF_VAL_LVAL) == 0u && eng->place_value_end != p) &&
                            ((rty & ~7u) == 0u || ((rty & BUSTER_WF_TY_STRUCT) != 0u && (rty & BUSTER_WF_TY_PTR_MASK) == 0u)))
                        {
                            const int32_t d = wf_val_disp(vtop);
                            const uint8_t r = wf_val_reg(vtop);
                            if (d != 0)
                            {
                                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_LEA_DISP, 3u, target_reg, r, 0u, 0u, d));
                            }
                            else if (r != target_reg)
                            {
                                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, target_reg, r, 0u, 0u, 0));
                            }
                            const bool bool_pointee = wf_ty_is_bool(rty);
                            const uint32_t pty = 3u | (bool_pointee ? 0u : BUSTER_WF_TY_UNSIGNED) | (1u << BUSTER_WF_TY_PTR_SHIFT) |
                                                 ((rty & BUSTER_WF_TY_STRUCT) != 0u
                                                      ? (rty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK))
                                                      : (((rty & 3u) << BUSTER_WF_TY_PELEM_SHIFT) | ((rty & 4u) << 21)));
                            vtop = wf_val_pack(target_reg, 0u, pty, 0);
                            d_osp &= ~UINT32_C(0xf000);
                            continue;
                        }
                        uint32_t cty = 0u;
                        if (uop == 0xfeu)
                        {
                            d_osp -= 0x100000u;
                            cty = eng->expr_cast_tys[eng->expr_cast_top + ((d_osp >> 20) & 15u)];
                        }
                        eng->place_end = p;
                        eng->expr_io[0] = vtop;
                        eng->expr_io[1] = (uint64_t)uop | ((uint64_t)target_reg << 8) | ((uint64_t)cty << 16);
                        eng->mop_count = mc;
                        vtop = wf_expr_unary_io_cold(eng);
                        mc = eng->mop_count;
                        d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
#endif
                    }
                    else
                    {
#if BUSTER_WF_WALK_IR
                        const bool test = (d_osp & 0x80000u) != 0u && (push_op | otop) == 0u;
                        vtop = wf_sink_sc_reduce(sink, op_packed, vtop, &vsp, test);
#elif BUSTER_WF_WALK_TYPES
                        vtop = wf_type_sc_reduce_cold(eng, tw, op_packed, sb, vtop, &vsp);
#else
                        const uint32_t next_vsp = vsp > 0u ? (vsp - 1u) : 0u;
                        const uint32_t treg = ((push_op | otop) == 0u) ? ((d_osp >> 8) & 15u) : (uint32_t)wf_sreg[((d_osp >> 16) & 7u) + next_vsp];
                        const uint32_t sc_cond = ((d_osp & 0x80000u) != 0u && (push_op | otop) == 0u) ? 0x1000u : 0u;
                        eng->expr_io[0] = (uint64_t)op_packed;
                        eng->expr_io[1] = vtop;
                        eng->expr_io[2] = (uint64_t)vsp;
                        eng->expr_io[3] = (uint64_t)(treg | (((d_osp >> 12) & 15u) << 8) | sc_cond);
                        eng->mop_count = mc;
                        vtop = wf_expr_sc_reduce_io_cold(eng);
                        vsp = (uint32_t)eng->expr_io[2];
                        mc = eng->mop_count;
                        d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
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
#if BUSTER_WF_WALK_IR
                if (BUSTER_UNLIKELY(done))
                {
                    break;
                }
#endif

                if (BUSTER_UNLIKELY((push_op & 0x80u) != 0u))
                {
#if BUSTER_WF_WALK_IR
                    if (!wf_sink_sc_push(sink, &p, &vsp, &d_osp, &otop, sb, vtop, push_op))
                    {
                        done = true;
                        break;
                    }
#elif BUSTER_WF_WALK_TYPES
                    if (!wf_type_sc_push_cold(eng, tw, &p, &vsp, &d_osp, &otop, sb, vtop, push_op))
                    {
                        done = true;
                        break;
                    }
#else
                    eng->expr_io[0] = (uint64_t)p;
                    eng->expr_io[1] = (uint64_t)vsp;
                    eng->expr_io[2] = (uint64_t)d_osp;
                    eng->expr_io[3] = (uint64_t)otop;
                    eng->expr_io[4] = vtop;
                    eng->expr_io[5] = (uint64_t)push_op;
                    eng->mop_count = mc;
                    const bool pushed = wf_expr_sc_push_io_cold(eng);
                    if (BUSTER_UNLIKELY(!pushed))
                    {
                        done = true;
                        break;
                    }
                    p = (uint32_t)eng->expr_io[0];
                    vsp = (uint32_t)eng->expr_io[1];
                    d_osp = (uint32_t)eng->expr_io[2] & ~UINT32_C(0xf000);
                    otop = (uint32_t)eng->expr_io[3];
                    mc = eng->mop_count;
#endif
                    break;
                }
#if BUSTER_WF_WALK_IR
                if ((push_op & 0x40u) != 0u)
                {
                    if (BUSTER_UNLIKELY(wf_place_is_whole(vtop.wf_ty)))
                    {
                        wf_place_check_whole_cold(eng, vtop.wf_ty, false);
                    }
                    if (!wf_place_is_short(eng, p - 1u, BUSTER_WF_PLACE_STORE))
                    {
                        wf_place_mark_members(eng);
                        wf_place_check_long_store_warm(eng, wf_b1_has_place(vtop) ? BUSTER_WF_VAL_LVAL : 0u, p - 1u);
                    }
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
#if BUSTER_WF_WALK_MOPS
                // An assignment, whose right side hasn't been read: the marks are of its left side. Both tests nearly never hold, whatever the operator is. One that asked
                // first whether it assigns was mispredicted for every eighth operator.
                uint32_t assigns = 0u - (push_op >> 6 & 1u);
                __asm__("" : "+r"(assigns));
                if (BUSTER_UNLIKELY((eng->place_mark & BUSTER_WF_PLACE_MARKS & assigns) != 0u) ||
                    BUSTER_UNLIKELY((((uint32_t)vtop & (uint32_t)(BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_FAST_LOCAL)) | ~assigns) == 0u))
                {
                    // By way of expr_io: two arguments cost the walk a register in its inner loop, 0.2% of all instructions.
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = p - 1u;
                    wf_place_check_store_warm(eng);
                }
                eng->place_mark = 0u; // The next operand has marks of its own.
                const uint32_t rslot = ((d_osp >> 16) & 7u) + vsp;
                // A left operand waits in its slot's register: not in rax, rcx or rdx, and not in r11, which is the scratch
                // register of the right operand's code (#5751).
                if (BUSTER_UNLIKELY(((BUSTER_WF_PUSH_MOVE_REGS >> ((uint32_t)vtop & 0x2fu)) & 1u) != 0u && rslot < 5u))
                {
                    const uint8_t nr = wf_sreg[rslot];
                    wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, nr, wf_val_reg(vtop), 0u, 0u, 0));
                    vtop = (vtop & ~UINT64_C(15)) | (uint64_t)nr;
                }
                if (BUSTER_UNLIKELY(rslot >= 5u))
                {
                    eng->expr_io[0] = vtop;
                    eng->expr_io[1] = (uint64_t)push_op;
                    eng->expr_io[2] = (uint64_t)(p - 1u);
                    eng->mop_count = mc;
                    vtop = wf_expr_spill_vtop_io_cold(eng);
                    mc = eng->mop_count;
                }
#endif
#if BUSTER_WF_WALK_IR
                if (BUSTER_UNLIKELY(sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP ||
                                    (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
                                    sb + (d_osp & 0x3fu) >= BUSTER_WF_EXPR_STACK_CAP))
#elif BUSTER_WF_WALK_TYPES
                if (BUSTER_UNLIKELY(!wf_type_push_room(sb, vsp, d_osp)))
#else
                if (BUSTER_UNLIKELY(sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP || (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT))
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
#elif BUSTER_WF_WALK_TYPES
                tw->behind[sb + vsp] = p;
                tw->vals[sb + vsp++] = vtop;
                if (otop != 0u)
                {
                    tw->ops[sb + (d_osp & 0x3fu)] = otop;
                    d_osp += 1u;
                }
#else
                eng->expr_vstk[sb + vsp++] = vtop;
                if (otop != 0u)
                {
                    eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                    d_osp += 1u;
                }
#endif
                otop = push_op & ~UINT32_C(0x8040);
#if BUSTER_WF_WALK_MOPS
                d_osp &= ~UINT32_C(0xf000);
#endif
                break;
            }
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
        eng->mop_count = mc;
        if (BUSTER_UNLIKELY(eng->lane_checks != 0u))
        {
            wf_check_lanes_cold(eng, p);
        }
        result = (WfExprOut){ .v = vtop, .next_p = p, .cc = (d_osp >> 12) & 15u };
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
