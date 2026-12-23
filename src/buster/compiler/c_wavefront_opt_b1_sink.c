// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 Arm 2 (#4966 dual-compiled c_wavefront_lower.c reduction sink, #5523 Opt-2.2):
//   - Drives c_wavefront_lower.c's dual-compiled wf_lower_function_body_impl & wf_eval_expr
//     directly into WfOptSsaBuilder with zero WF_MOP emission and zero x86 register allocation.
//   - Shares c_wavefront_opt_b1_common.c + c_wavefront_opt_b1_c17.c + WfOptSsaBuilder verbatim with Arm 1.
//   - Compiled ONLY when BUSTER_WF_IR_SINK == 1 (+0 B in -O0 buster-wf-cc).
// Single return per function, zero extra glibc symbols.
#pragma once

#include <buster/compiler/c_wavefront_opt_b1_common.c>

// ---------------------------------------------------------------------------
// 1. 64-Wide AVX-512 Single-Pass Prescan (amp_mask + brace_depth + tight caps)
// ---------------------------------------------------------------------------

typedef struct WfB1SinkPrescan WfB1SinkPrescan;
struct WfB1SinkPrescan
{
    uint32_t est_blocks;
    uint32_t est_insts;
    uint32_t est_vars;
    bool has_amp;
};

static WfB1SinkPrescan wf_b1_sink_prescan(WfTile* tile, const uint8_t* kinds, uint32_t tok_count)
{
    WfB1SinkPrescan ps;
    memset(&ps, 0, sizeof(ps));
    uint8_t* const bdepth = tile->brace_depth;

    const __m512i v_lb = _mm512_set1_epi8((char)WF_TOK_LBRACE);
    const __m512i v_rb = _mm512_set1_epi8((char)WF_TOK_RBRACE);
    const __m512i v_amp = _mm512_set1_epi8((char)WF_TOK_AMP);
    const __m512i v_semi = _mm512_set1_epi8((char)WF_TOK_SEMI);
    const __m512i v_one = _mm512_set1_epi8(1);
    const __m512i v_ends_b = _mm512_setr_epi32(0x3f2f1f0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i v_cperm_b = _mm512_setr_epi32(
        0x00000000, 0x00000000, 0x00000000, 0x00000000,
        0x01010101, 0x01010101, 0x01010101, 0x01010101,
        0x02020202, 0x02020202, 0x02020202, 0x02020202,
        0x03030303, 0x03030303, 0x03030303, 0x03030303);

    uint8_t cb = 0u;
    uint64_t amp_any = 0u;
    uint32_t semi_cnt = 0u;
    uint32_t brace_cnt = 0u;

    const uint32_t full_end = tok_count & ~63u;
    uint32_t i = 0u;
    for (; i < full_end; i += 64u)
    {
        const __m512i vk = _mm512_loadu_si512((const void*)(kinds + i));
        const __mmask64 mb_l = _mm512_cmpeq_epi8_mask(vk, v_lb);
        const __mmask64 mb_r = _mm512_cmpeq_epi8_mask(vk, v_rb);
        const uint64_t m_amp = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_amp);
        const uint64_t m_semi = (uint64_t)_mm512_cmpeq_epi8_mask(vk, v_semi);

        tile->amp_mask[i >> 6] = m_amp;
        amp_any |= m_amp;
        semi_cnt += (uint32_t)__builtin_popcountll(m_semi);
        brace_cnt += (uint32_t)__builtin_popcountll((uint64_t)mb_l);

        // Inclusive brace_depth prefix sum (identical to wf_structure_tile!).
        const uint8_t cb_cur = cb;
        cb = (uint8_t)(cb_cur + (uint8_t)__builtin_popcountll((uint64_t)mb_l) - (uint8_t)__builtin_popcountll((uint64_t)mb_r));
        __m512i db = _mm512_mask_mov_epi8(_mm512_movm_epi8(mb_r), mb_l, v_one);
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 1));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 2));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 4));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 8));
        __m512i e4 = _mm512_permutexvar_epi8(v_ends_b, db);
        e4 = _mm512_add_epi8(e4, _mm512_bslli_epi128(e4, 1));
        e4 = _mm512_add_epi8(e4, _mm512_bslli_epi128(e4, 2));
        e4 = _mm512_bslli_epi128(e4, 1);
        const __m512i carry = _mm512_add_epi8(_mm512_set1_epi8((char)cb_cur), _mm512_permutexvar_epi8(v_cperm_b, e4));
        _mm512_storeu_si512((void*)(bdepth + i), _mm512_add_epi8(db, carry));
    }
    if (i < tok_count)
    {
        // Zero-branch masked AVX-512 tail (kills 4-way jump table mispredicts on 2,602 function tails!).
        const uint32_t rem = tok_count - i;
        const __mmask64 tail_m = (__mmask64)((~UINT64_C(0)) >> (64u - rem));
        const __m512i vk = _mm512_maskz_loadu_epi8(tail_m, (const void*)(kinds + i));
        const __mmask64 mb_l = _mm512_mask_cmpeq_epi8_mask(tail_m, vk, v_lb);
        const __mmask64 mb_r = _mm512_mask_cmpeq_epi8_mask(tail_m, vk, v_rb);
        const uint64_t m_amp = (uint64_t)_mm512_mask_cmpeq_epi8_mask(tail_m, vk, v_amp);
        const uint64_t m_semi = (uint64_t)_mm512_mask_cmpeq_epi8_mask(tail_m, vk, v_semi);

        tile->amp_mask[i >> 6] = m_amp;
        amp_any |= m_amp;
        semi_cnt += (uint32_t)__builtin_popcountll(m_semi);
        brace_cnt += (uint32_t)__builtin_popcountll((uint64_t)mb_l);

        __m512i db = _mm512_mask_mov_epi8(_mm512_movm_epi8(mb_r), mb_l, v_one);
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 1));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 2));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 4));
        db = _mm512_add_epi8(db, _mm512_bslli_epi128(db, 8));
        __m512i e4 = _mm512_permutexvar_epi8(v_ends_b, db);
        e4 = _mm512_add_epi8(e4, _mm512_bslli_epi128(e4, 1));
        e4 = _mm512_add_epi8(e4, _mm512_bslli_epi128(e4, 2));
        e4 = _mm512_bslli_epi128(e4, 1);
        const __m512i carry = _mm512_add_epi8(_mm512_set1_epi8((char)cb), _mm512_permutexvar_epi8(v_cperm_b, e4));
        _mm512_mask_storeu_epi8((void*)(bdepth + i), tail_m, _mm512_add_epi8(db, carry));
    }
    ps.has_amp = (amp_any != 0u);
    ps.est_blocks = brace_cnt * 4u + semi_cnt + (tok_count >> 4) + 64u;
    ps.est_insts = tok_count * 3u + 256u;
    ps.est_vars = semi_cnt + (tok_count >> 4) + 64u;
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

static inline WfB1Val wf_sink_eval_expr_val(WfB1SinkCtx* sink, uint32_t p, uint32_t d_osp, uint32_t* out_next_p)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfExprOut er = wf_eval_expr(fc->eng, p, d_osp);
    if (out_next_p != NULL)
    {
        *out_next_p = er.next_p;
    }
    return sink->expr_ret;
}

static void wf_sink_ensure_open_bb(WfB1SinkCtx* sink)
{
    wf_b1_ensure_open_bb(wf_sink_fc(sink));
}

static void wf_sink_refuse_cap(WfB1SinkCtx* sink, const char* msg)
{
    sink->failed = true;
    wf_b1_refuse(wf_sink_fc(sink), WF_B1_REFUSE_CAP_EXCEEDED, msg);
}

static void wf_sink_handle_label(WfB1SinkCtx* sink, uint32_t id)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint32_t lbb = wf_b1_get_label_bb(fc, id, false);
    if (wf_b1_ok(fc))
    {
        for (uint32_t li = 0u; li < fc->lbl_count; li += 1u)
        {
            if (fc->lbl_ident[li] == id)
            {
                fc->lbl_defined[li] = 1u;
                break;
            }
        }
        wf_b1_switch_bb(fc, lbb);
    }
}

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

static void wf_sink_push_block_ctrl(WfB1SinkCtx* sink, uint32_t csp)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    memset(&sink->sctrl[csp], 0, sizeof(sink->sctrl[csp]));
    sink->sctrl[csp].loc_mark = fc->loc_undo_count;
}

BUSTER_WF_OPT_B1_HOT
static bool wf_sink_try_fast_assign(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end)
{
    bool handled = false;
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1ModuleCtx* const mc = fc->mc;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t* const datas = fc->eng->tok_data;
    const uint32_t id = datas[p];
    if (p + 3u < body_end && id != 0u && id < mc->ident_cap)
    {
        const uint32_t lvar = mc->loc_var[id];
        if (lvar != UINT32_MAX && ssa->vars[lvar].is_stack_homed == 0u && (mc->loc_flags[id] & 3u) == 0u)
        {
            const uint32_t lwty = mc->loc_wf_ty[id];
            const uint32_t loty = mc->loc_opt_ty[id];
            const uint8_t lir = ssa->vars[lvar].ir_ty;
            if (!wf_ty_is_bool(lwty) && wf_b1_opt_mfl_fast(fc->opt, loty) == 0u)
            {
                uint32_t rval_id = BUSTER_WF_IR_VAL_NONE;
                const uint8_t k2 = kinds[p + 2u];
                if (k2 == WF_TOK_INT && lir >= WF_IR_TY_I8 && lir <= WF_IR_TY_I64)
                {
                    rval_id = wf_b1_emit_iconst(fc, lir, (uint64_t)(int64_t)(int32_t)datas[p + 2u]);
                }
                else if (k2 == WF_TOK_IDENT)
                {
                    const uint32_t rid = datas[p + 2u];
                    if (rid != 0u && rid < mc->ident_cap && mc->loc_var[rid] != UINT32_MAX &&
                        mc->loc_wf_ty[rid] == lwty && (mc->loc_flags[rid] & 3u) == 0u &&
                        ssa->vars[mc->loc_var[rid]].is_stack_homed == 0u &&
                        wf_b1_opt_mfl_fast(fc->opt, mc->loc_opt_ty[rid]) == 0u)
                    {
                        rval_id = wf_opt_ssa_read_var(ssa, mc->loc_var[rid], 0u, 0u);
                    }
                }
                if (rval_id != BUSTER_WF_IR_VAL_NONE && wf_opt_ssa_write_var(ssa, lvar, rval_id, 0u, 0u))
                {
                    sink->stmt_last_val = wf_b1_make_rval(rval_id, lwty, loty);
                    handled = true;
                }
            }
        }
    }
    return handled;
}

BUSTER_WF_OPT_B1_HOT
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
                if (rid != 0u && rid < mc->ident_cap && mc->loc_var[rid] != UINT32_MAX &&
                    mc->loc_wf_ty[rid] == fc->ret_wf_ty && (mc->loc_flags[rid] & 3u) == 0u &&
                    ssa->vars[mc->loc_var[rid]].is_stack_homed == 0u &&
                    wf_b1_opt_mfl_fast(fc->opt, mc->loc_opt_ty[rid]) == 0u)
                {
                    ret_id = wf_opt_ssa_read_var(ssa, mc->loc_var[rid], 0u, 0u);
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
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                wf_b1_emit_return_val(fc, true, rv);
            }
        }
    }
    else
    {
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        wf_b1_emit_return_val(fc, false, wf_b1_v_none());
    }
    return p;
}

// ---------------------------------------------------------------------------
// 3. Expression Sink Callbacks (called by c_wavefront_lower.c's wf_eval_expr)
// ---------------------------------------------------------------------------

// Evaluates the arguments in the parentheses at *P_IO, in order, and leaves *P_IO behind them. ARGS gets the first CAP.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_args_cold(WfB1SinkCtx* sink, uint32_t* p_io, WfB1Val* args, uint32_t cap)
{
    const uint8_t* const kinds = wf_sink_fc(sink)->eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;
    uint32_t n = 0u;
    bool more = p < limit && kinds[p] == WF_TOK_LPAREN;
    while (more && p + 1u < limit && kinds[p + 1u] != WF_TOK_RPAREN && wf_b1_ok(wf_sink_fc(sink)))
    {
        const WfB1Val v = wf_sink_eval_expr_val(sink, p + 1u, 0u, &p);
        if (n < cap)
        {
            args[n] = v;
        }
        n += 1u;
        more = p < limit && kinds[p] == WF_TOK_COMMA;
    }
    *p_io = wf_b1d_skip_balanced(kinds, *p_io, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    return n;
}

// What wf_sink_named_builtin does with a builtin's words.
enum WfSinkBuiltin
{
    WF_SINK_BI_X86,      // INSN's result is a word
    WF_SINK_BI_COUNT,    // __builtin_popcount
    WF_SINK_BI_SAME,     // the word itself: the mask registers' moves
    WF_SINK_BI_NONE_SET, // whether both words are 0
    WF_SINK_BI_ROTATE,   // the first word, rotated left by the second
    WF_SINK_BI_UNROTATE, // and right
    WF_SINK_BI_XGETBV,
    WF_SINK_BI_PREFETCH,
    WF_SINK_BI_NOTHING, // its argument isn't evaluated
};

// The end of the argument that starts at P: the comma or the parenthesis after it.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_arg_end(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t end = p;
    bool more = true;
    while (more && end < limit)
    {
        const uint8_t k = kinds[end];
        const uint8_t close = k == WF_TOK_LPAREN ? WF_TOK_RPAREN : k == WF_TOK_LBRACKET ? WF_TOK_RBRACKET : k == WF_TOK_LBRACE ? WF_TOK_RBRACE : 0u;
        more = k != WF_TOK_COMMA && k != WF_TOK_RPAREN;
        end = close != 0u ? wf_b1d_skip_balanced(kinds, end, limit, k, close) : end + (more ? 1u : 0u);
    }
    return end;
}

// The type of the expression from S to E as a value, which nothing evaluates.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_unevaluated_type(WfB1SinkCtx* sink, uint32_t s, uint32_t e)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    wf_b1d_ensure_structured(eng, &sink->structured);
    const uint32_t binds = eng->undo_count;
    const uint32_t tags = eng->tag_undo_count;
    WfTyEx ex = 0u;
    const uint32_t ty = wf_infer_generic_type_cold(eng, s, e, &ex);
    wf_bind_pop_to(eng, binds);
    if (tags < eng->tag_undo_count)
    {
        wf_tag_pop_to(eng, tags);
    }
    return wf_ty_strip_bitfield(ty);
}

// A builtin on vectors, as wf_sink_named_builtin has the others. Their immediates are constant expressions.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_vector_builtin(WfB1SinkCtx* sink, const char* name, uint32_t len, uint32_t* p_io, WfB1Val* out)
{
    typedef struct WfSinkVectorRow WfSinkVectorRow;
    struct WfSinkVectorRow
    {
        const char* name;
        uint8_t what; // enum WfB1VecBuiltin
        uint8_t args;
        uint8_t imm; // the argument that is a constant, or 0
        uint8_t insn;
    };
    static const WfSinkVectorRow rows[] = {
        { "shufflevector", WF_B1_VB_PICK, 3u, 2u, 0u },
        { "nondeterministic_value", WF_B1_VB_ANY, 1u, 0u, 0u },
        { "ia32_pmuludq128", WF_B1_VB_TWO, 2u, 0u, WF_VEC_PMULUDQ },
        { "ia32_pshufb128", WF_B1_VB_TWO, 2u, 0u, WF_VEC_PSHUFB },
        { "ia32_palignr128", WF_B1_VB_TWO, 3u, 2u, WF_VEC_PALIGNR },
        { "ia32_sha1nexte", WF_B1_VB_TWO, 2u, 0u, WF_VEC_SHA1NEXTE },
        { "ia32_sha1msg1", WF_B1_VB_TWO, 2u, 0u, WF_VEC_SHA1MSG1 },
        { "ia32_sha1msg2", WF_B1_VB_TWO, 2u, 0u, WF_VEC_SHA1MSG2 },
        { "ia32_sha1rnds4", WF_B1_VB_TWO, 3u, 2u, WF_VEC_SHA1RNDS4 },
        { "ia32_sha256msg1", WF_B1_VB_TWO, 2u, 0u, WF_VEC_SHA256MSG1 },
        { "ia32_sha256msg2", WF_B1_VB_TWO, 2u, 0u, WF_VEC_SHA256MSG2 },
        { "ia32_sha256rnds2", WF_B1_VB_ROUNDS, 3u, 0u, 0u },
        { "ia32_pshufd", WF_B1_VB_SHUFFLE, 2u, 1u, 0u },
        { "ia32_psllqi128", WF_B1_VB_SHIFT, 2u, 0u, WF_VEC_PSLLQ },
        { "ia32_psrlqi128", WF_B1_VB_SHIFT, 2u, 0u, WF_VEC_PSRLQ },
        { "ia32_pmovmskb128", WF_B1_VB_MASK, 1u, 0u, 0u },
        { "ia32_pmovmskb256", WF_B1_VB_MASK, 1u, 0u, 0u },
        { "ia32_ptestz256", WF_B1_VB_NONE_SET, 2u, 0u, 0u },
        { "ia32_insert128i256", WF_B1_VB_INSERT, 3u, 2u, 0u },
        { "ia32_ucmpb512_mask", WF_B1_VB_COMPARE, 4u, 2u, 0u },
        { "ia32_vpermi2varqi512", WF_B1_VB_PERMUTE, 3u, 0u, 0u },
        { "ia32_selectb_512", WF_B1_VB_BLEND, 3u, 0u, 0u },
        { "ia32_loaddquqi512_mask", WF_B1_VB_LOAD, 3u, 0u, 0u },
    };
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    const WfSinkVectorRow* row = NULL;
    for (uint32_t i = 0u; i < sizeof(rows) / sizeof(rows[0]) && row == NULL; i += 1u)
    {
        row = strlen(rows[i].name) == len && memcmp(rows[i].name, name, len) == 0 ? &rows[i] : NULL;
    }
    WfB1Val args[4] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
    int32_t picks[64];
    const uint32_t cap = (uint32_t)(sizeof(picks) / sizeof(picks[0]));
    const bool shuffles = row != NULL && row->what == WF_B1_VB_PICK;
    const bool any = row != NULL && row->what == WF_B1_VB_ANY;
    uint32_t any_ty = 0u;
    int64_t imm = 0;
    uint32_t n = 0u;
    uint32_t p = *p_io;
    bool more = row != NULL && p < limit && kinds[p] == WF_TOK_LPAREN;
    while (more && p + 1u < limit && kinds[p + 1u] != WF_TOK_RPAREN && wf_b1_ok(fc))
    {
        if (any)
        {
            const uint32_t end = wf_sink_arg_end(kinds, p + 1u, limit);
            any_ty = wf_sink_unevaluated_type(sink, p + 1u, end);
            p = end;
        }
        else if (row->imm != 0u && (n == row->imm || (shuffles && n > 1u)))
        {
            const uint32_t end = wf_sink_arg_end(kinds, p + 1u, limit);
            uint32_t next = p + 1u;
            imm = wf_eval_const_expr_cold(fc->eng, p + 1u, end, &next);
            if (shuffles && n - 2u < cap)
            {
                picks[n - 2u] = (int32_t)imm;
            }
            p = end;
        }
        else
        {
            const WfB1Val v = wf_sink_eval_expr_val(sink, p + 1u, 0u, &p);
            if (n < 4u)
            {
                args[n] = v;
            }
        }
        n += 1u;
        more = p < limit && kinds[p] == WF_TOK_COMMA;
    }
    const bool found = row != NULL && n >= row->args && wf_b1_ok(fc);
    if (row != NULL)
    {
        *p_io = wf_b1d_skip_balanced(kinds, *p_io, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    }
    if (found && shuffles && n - 2u > cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a shuffle to more than 64 lanes");
    }
    else if (found)
    {
        *out = shuffles ? wf_b1_vec_shufflevector(fc, args[0], args[1], picks, n - 2u)
               : any    ? wf_b1_vec_any(fc, any_ty)
                        : wf_b1_vec_builtin(fc, row->what, row->insn, args, (uint32_t)imm);
    }
    return found;
}

// The call of __builtin_NAME, LEN bytes long, whose parenthesis is at *P_IO, for a builtin that has no keyword. The ones that
// name an instruction ask for it, whatever the target has.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_sink_named_builtin(WfB1SinkCtx* sink, const char* name, uint32_t len, uint32_t* p_io, WfB1Val* out)
{
    typedef struct WfSinkBuiltinRow WfSinkBuiltinRow;
    struct WfSinkBuiltinRow
    {
        const char* name;
        uint8_t what; // enum WfSinkBuiltin
        uint8_t args; // the ones it needs
        bool is64;    // its words have 64 bits, not 32
        uint8_t insn;
    };
    static const WfSinkBuiltinRow rows[] = {
        { "popcount", WF_SINK_BI_COUNT, 1u, false, 0u },
        { "popcountl", WF_SINK_BI_COUNT, 1u, true, 0u },
        { "popcountll", WF_SINK_BI_COUNT, 1u, true, 0u },
        { "prefetch", WF_SINK_BI_PREFETCH, 1u, false, 0u },
        { "assume", WF_SINK_BI_NOTHING, 0u, false, 0u },
        { "rotateleft32", WF_SINK_BI_ROTATE, 2u, false, 0u },
        { "rotateleft64", WF_SINK_BI_ROTATE, 2u, true, 0u },
        { "rotateright32", WF_SINK_BI_UNROTATE, 2u, false, 0u },
        { "rotateright64", WF_SINK_BI_UNROTATE, 2u, true, 0u },
        { "ia32_tzcnt_u32", WF_SINK_BI_X86, 1u, false, WF_X86_TZCNT },
        { "ia32_tzcnt_u64", WF_SINK_BI_X86, 1u, true, WF_X86_TZCNT },
        { "ia32_bzhi_si", WF_SINK_BI_X86, 2u, false, WF_X86_BZHI },
        { "ia32_bzhi_di", WF_SINK_BI_X86, 2u, true, WF_X86_BZHI },
        { "ia32_kmovq", WF_SINK_BI_SAME, 1u, true, 0u },
        { "ia32_kortestzdi", WF_SINK_BI_NONE_SET, 2u, true, 0u },
        { "ia32_xgetbv", WF_SINK_BI_XGETBV, 1u, false, 0u },
    };
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const WfSinkBuiltinRow* row = NULL;
    for (uint32_t i = 0u; i < sizeof(rows) / sizeof(rows[0]) && row == NULL; i += 1u)
    {
        row = strlen(rows[i].name) == len && memcmp(rows[i].name, name, len) == 0 ? &rows[i] : NULL;
    }
    WfB1Val args[3] = { wf_b1_v_none(), wf_b1_v_none(), wf_b1_v_none() };
    uint32_t n = 0u;
    if (row != NULL && row->what == WF_SINK_BI_NOTHING)
    {
        *p_io = wf_b1d_skip_balanced(fc->eng->tok_kind, *p_io, sink->body_limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
    }
    else if (row != NULL)
    {
        n = wf_sink_args_cold(sink, p_io, args, 3u);
    }
    if (row != NULL && n >= row->args && wf_b1_ok(fc))
    {
        const uint8_t ty = row->is64 ? WF_IR_TY_I64 : WF_IR_TY_I32;
        const bool words = row->what <= WF_SINK_BI_UNROTATE;
        const uint32_t a = words ? wf_b1_word(fc, args[0], row->is64) : BUSTER_WF_IR_VAL_NONE;
        const uint32_t b = words && row->args == 2u ? wf_b1_word(fc, args[1], row->is64) : BUSTER_WF_IR_VAL_NONE;
        const uint32_t word_ty = wf_ty_scalar(row->is64 ? 3u : 2u, true);
        switch ((enum WfSinkBuiltin)row->what)
        {
            case WF_SINK_BI_X86:
                *out = wf_b1_make_rval(wf_b1_emit_x86(fc, row->insn, a, b), word_ty, 0u);
                break;
            case WF_SINK_BI_COUNT:
                *out = wf_b1_emit_popcount(fc, a, row->is64);
                break;
            case WF_SINK_BI_SAME:
                *out = wf_b1_make_rval(a, word_ty, 0u);
                break;
            case WF_SINK_BI_NONE_SET:
                *out = wf_b1_make_cmp_i1(wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, wf_b1_emit_op2(fc, WF_IR_OP_OR, ty, a, b), wf_b1_emit_iconst(fc, ty, 0u)));
                break;
            case WF_SINK_BI_ROTATE:
            case WF_SINK_BI_UNROTATE:
            {
                const uint32_t mask = wf_b1_emit_iconst(fc, ty, row->is64 ? 63u : 31u);
                const uint32_t by = wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, b, mask);
                const uint32_t rest = wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, wf_b1_emit_op1(fc, WF_IR_OP_NEG, ty, b), mask);
                const bool left = row->what == WF_SINK_BI_ROTATE;
                const uint32_t up = wf_b1_emit_op2(fc, WF_IR_OP_SHL, ty, a, left ? by : rest);
                *out = wf_b1_make_rval(wf_b1_emit_op2(fc, WF_IR_OP_OR, ty, up, wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, a, left ? rest : by)), word_ty, 0u);
                break;
            }
            case WF_SINK_BI_XGETBV:
            {
                const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 8u, 8u);
                (void)wf_b1_emit_store(fc, 0u, block, wf_b1_word(fc, args[0], false), 0u, wf_ir_meta_pack(4u, 0u));
                wf_b1_emit_x86_sys(fc, WF_X86_XGETBV, block);
                *out = wf_b1_make_rval(wf_b1_word_at(fc, block, 0u), wf_ty_scalar(3u, true), 0u);
                break;
            }
            case WF_SINK_BI_PREFETCH:
            {
                // The second argument says whether a write follows. No baseline instruction does, so a read's hint stands for both.
                const int64_t locality = n > 2u && wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : 3;
                const uint32_t at = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, args[0]), args[0].wf_ty, wf_ty_ptr(wf_ty_void(), 0u));
                wf_b1_emit_x86_sys(fc, WF_X86_PREFETCHNTA + (uint32_t)(locality & 3), at);
                *out = wf_b1_make_imm_i(0, wf_ty_void());
                break;
            }
            case WF_SINK_BI_NOTHING:
                *out = wf_b1_make_imm_i(0, wf_ty_void());
                break;
        }
    }
    return row != NULL ? n >= row->args : wf_sink_vector_builtin(sink, name, len, p_io, out);
}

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

    if (is_call_site &&
        ((nl == 21u && memcmp(nm, "__atomic_thread_fence", 21u) == 0) ||
         (nl == 21u && memcmp(nm, "__atomic_signal_fence", 21u) == 0)))
    {
        int64_t mo = 5;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            uint32_t ep = p + 1u;
            if (ep < rp - 1u)
            {
                mo = wf_eval_const_expr_cold(eng, ep, rp - 1u, &ep);
            }
            p = rp;
        }
        (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID,
                                 wf_ir_pack_mo(wf_b1_map_gcc_memorder(mo, false, false)),
                                 BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        iv = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (nl >= 10u && memcmp(nm, "__builtin_", 10u) == 0)
    {
        if (is_call_site && nl == 21u && memcmp(nm, "__builtin_unreachable", 21u) == 0 && p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            iv = wf_b1_make_imm_i(0, wf_ty_void());
        }
        else if (is_call_site && nl == 20u && memcmp(nm, "__builtin_constant_p", 20u) == 0 && p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            iv = wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));
        }
        else if (is_call_site && nl == 14u && memcmp(nm, "__builtin_trap", 14u) == 0 && p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
            (void)wf_b1_emit_imm(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u);
            fc->cur_terminated = true;
            iv = wf_b1_make_imm_i(0, wf_ty_void());
        }
        else if ((nl == 16u && (memcmp(nm, "__builtin_memcpy", 16u) == 0 || memcmp(nm, "__builtin_memset", 16u) == 0)) ||
                 (nl == 17u && memcmp(nm, "__builtin_memmove", 17u) == 0))
        {
            const char* const std_nm = nm + 10;
            const uint32_t sym = wf_opt_mod_add_sym(fc->mc->mod, std_nm, WF_IR_SYM_FUNC_EXTERN, WF_IR_TY_PTR);
            iv = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_ptr(wf_ty_void(), 0u), 0u);
        }
        else if (is_call_site && nl == 16u && memcmp(nm, "__builtin_alloca", 16u) == 0 && p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
            const WfB1Val szv = wf_sink_eval_expr_val(sink, p, 0u, &p);
            if (p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            uint32_t sz_id = wf_b1_materialize_rval(fc, szv);
            sz_id = wf_b1_convert_id(fc, sz_id, szv.wf_ty, wf_ty_scalar(3u, true));
            const uint32_t ap = wf_b1_emit_checked(fc, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, sz_id,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                   wf_ir_aux_pack(0u, 16u), 0u, wf_ir_meta_pack(16u, 0u));
            iv = wf_b1_make_rval(ap, wf_ty_ptr(wf_ty_void(), 0u), 0u);
        }
        else if (!is_call_site || !wf_sink_named_builtin(sink, nm + 10, nl - 10u, &p, &iv))
        {
            wf_b1_refuse_named(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "a builtin B1 doesn't know,", id);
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
        const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, id, true, WF_IR_TY_I32);
        iv = wf_b1_v_make_fn_sym(sym, id, wf_ty_scalar(2u, false), 0u);
    }
    else
    {
        const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, id, false, WF_IR_TY_PTR);
        iv = wf_b1_v_make_addr(WF_B1_V_SYM, sym, 0, wf_ty_scalar(2u, false), 0u, 0u);
    }
    if (p_io != NULL)
    {
        *p_io = p;
    }
    return iv;
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_ident(WfB1SinkCtx* sink, uint32_t id, uint32_t p)
{
    BUSTER_UNUSED(p);
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val out = wf_b1_v_none();
    if (!wf_b1d_eval_ident_fast(fc, id, &out))
    {
        out = wf_sink_eval_undeclared_ident_cold(sink, id, NULL, false);
    }
    return out;
}

static WfB1Val wf_sink_eval_call_args_and_emit(WfB1SinkCtx* sink, WfB1Val callee, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;
    WfB1Val args[64];
    uint32_t nargs = 0u;
    if (p < limit && kinds[p] == WF_TOK_LPAREN)
    {
        p += 1u;
        while (p < limit && kinds[p] != WF_TOK_RPAREN && wf_b1_ok(fc))
        {
            const WfB1Val av = wf_sink_eval_expr_val(sink, p, 0u, &p);
            if (nargs < 64u)
            {
                args[nargs++] = av;
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "call argument count > 64");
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
        if (p < limit && kinds[p] == WF_TOK_RPAREN)
        {
            p += 1u;
        }
    }
    *p_io = p;
    return wf_b1_ok(fc) ? wf_b1_emit_call(fc, callee, args, nargs) : wf_b1_v_none();
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_direct_call(WfB1SinkCtx* sink, uint32_t id, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    uint32_t p = *p_io + 1u; // points at '('
    WfB1Val callee = wf_b1_v_none();
    WfB1Val res = wf_b1_v_none();
    if (wf_b1d_eval_ident_fast(fc, id, &callee))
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
    *p_io = p;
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

    wf_b1d_select_generic_branch_cold(fc, kinds, *p_io, sink->body_limit, &sink->structured, &sel_s, &sel_e, &end_p);
    if (sel_s != 0u)
    {
        const uint32_t saved_lim = sink->body_limit;
        sink->body_limit = sel_e;
        uint32_t dummy_np = sel_s;
        out = wf_sink_eval_expr_val(sink, sel_s, 0u, &dummy_np);
        sink->body_limit = saved_lim;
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
        fc, fc->eng->tok_kind, fc->eng->tok_data, p_io, limit, &sink->structured, indexes, &count);
    WfB1Val result = wf_b1_make_imm_i(off, size_ty);
    const uint32_t body_limit = sink->body_limit;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        uint32_t next = indexes[i].s;
        sink->body_limit = indexes[i].e;
        const WfB1Val index = wf_b1_emit_cast(fc, wf_sink_eval_expr_val(sink, indexes[i].s, 0u, &next), size_ty, 0u);
        const WfB1Val scaled = wf_b1_emit_binop(fc, WF_TOK_STAR, index, wf_b1_make_imm_i((int64_t)indexes[i].size, size_ty));
        result = wf_b1_emit_binop(fc, WF_TOK_PLUS, scaled, result);
    }
    sink->body_limit = body_limit;
    return result;
}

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
        const uint32_t elem_wty = width == 4u ? wf_ty_scalar(2u, wf_str_lit_prefix(eng, datas[at]) == 'U')
                                              : wf_ty_scalar(width == 2u ? 1u : 0u, width == 2u);
        const uint32_t str_wty = wf_ty_ptr(elem_wty, 0u) | BUSTER_WF_TY_ARRAY;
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
            uint32_t q = p + 1u;
            uint32_t tw = 0u;
            uint32_t to = 0u;
            is_type = wf_b1d_parse_type_name(fc, kinds, datas, &q, limit, &tw, &to, &sink->structured) && q < limit &&
                      kinds[q] == WF_TOK_RPAREN && !(q + 1u < limit && kinds[q + 1u] == WF_TOK_LBRACE);
            if (is_type)
            {
                sz = wf_type_byte_size(eng, tw);
                p = q + 1u;
            }
        }
        if (!is_type)
        {
            // The whole unary expression, `(a)[i]` as much as `(a)` (#5989). An object or a typedef may be aligned to more
            // than its type: _Alignof takes the engine's evaluator, with the locals bound.
            wf_b1d_ensure_structured(eng, &sink->structured);
            const uint32_t after = wf_unary_expr_end_cold(eng, p, limit);
            sz = wf_b1d_expr_type_sizeof(fc, kinds, datas, p, after, is_al, &sink->structured);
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
            p = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN);
        }
        (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST),
                                 BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        out = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (k == WF_TOK_KW_BUILTIN_VA_ARG)
    {
        p += 1u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
            const WfB1Val apv = wf_sink_eval_expr_val(sink, p, 0u, &p);
            if (p < limit && kinds[p] == WF_TOK_COMMA)
            {
                p += 1u;
            }
            uint32_t vw = wf_ty_scalar(2u, false);
            uint32_t vo = 0u;
            (void)wf_b1d_parse_type_name(fc, kinds, datas, &p, limit, &vw, &vo, &sink->structured);
            if (p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            const uint32_t ap_ptr = wf_b1_materialize_rval(fc, apv);
            const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, vw);
            uint32_t sz = 0u;
            (void)wf_b1_refuse_type(fc, vw);
            const uint32_t cls = ir_ty == WF_IR_TY_AGG ? wf_b1_abi_class(fc, vw, WF_B1_ABI_UNNAMED, &sz) : 0u;
            const uint32_t va = wf_b1_emit_checked(fc, WF_IR_OP_VA_ARG, ir_ty, 0u, ap_ptr,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                   wf_ir_aux_pack(sz, 0u), 0u, cls << BUSTER_WF_IR_ABI_SHIFT);
            out = wf_b1_make_rval(va, vw, vo);
        }
    }
    else if (k >= WF_TOK_KW_BUILTIN_VA_START && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
    {
        p += 1u;
        WfB1Val args[8];
        uint32_t nargs = 0u;
        if (p < limit && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
            while (p < limit && kinds[p] != WF_TOK_RPAREN && wf_b1_ok(fc))
            {
                const WfB1Val av = wf_sink_eval_expr_val(sink, p, 0u, &p);
                if (nargs < 8u)
                {
                    args[nargs++] = av;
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
            if (p < limit && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
        }
        if (wf_b1_ok(fc))
        {
            if (k == WF_TOK_KW_BUILTIN_EXPECT)
            {
                // The expected value is an argument like any other: a volatile object in it is read.
                (void)(nargs > 1u ? wf_b1_materialize_rval(fc, args[1]) : 0u);
                out = nargs > 0u ? args[0] : wf_b1_make_imm_i(0, wf_ty_scalar(3u, false));
            }
            else if (k == WF_TOK_KW_BUILTIN_VA_START || k == WF_TOK_KW_BUILTIN_VA_END || k == WF_TOK_KW_BUILTIN_VA_COPY)
            {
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
                const uint32_t sym = wf_opt_mod_add_sym(fc->mc->mod, fnm, WF_IR_SYM_FUNC_EXTERN, WF_IR_TY_F64);
                const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_float(true), 0u);
                out = wf_b1_emit_call(fc, cal, args, nargs);
            }
            else if (k >= WF_TOK_KW_ATOMIC_LOAD_N && k <= WF_TOK_KW_ATOMIC_FETCH_XOR)
            {
                out = wf_b1_emit_atomic_builtin(fc, k, args, nargs);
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

// Forward declare brace initializer lowerer for compound literals & local declarations.
static uint32_t wf_sink_lower_brace_init(WfB1SinkCtx* sink, uint32_t base_ptr, uint32_t base_wty, uint32_t base_oty,
                                         uint32_t p, uint32_t limit, uint32_t depth);
static WfB1Val wf_sink_vector_list(WfB1SinkCtx* sink, uint32_t wty, uint32_t* p_io, uint32_t limit);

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
            const uint32_t saved_loc = fc->loc_undo_count;
            const uint32_t saved_bind = eng->undo_count;
            const uint32_t saved_tag = eng->tag_undo_count;
            sink->stmt_depth += 1u;
            sink->stmt_ctrl_base = saved_base + 32u;
            if (sink->stmt_ctrl_base >= BUSTER_WF_MAX_CONTROL - 32u)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "statement expression ctrl stack cap");
            }
            else
            {
                const uint32_t saved_ct = sink->cast_top;
                sink->cast_top = saved_ct + ((*d_osp_io >> 20) & 15u);
                sink->stmt_last_val = wf_b1_make_imm_i(0, wf_ty_void());
                wf_lower_function_body_fast(eng, eng->tile, p + 2u, inner_end);
                sink->cast_top = saved_ct;
                *out_val = sink->stmt_last_val;
            }
            wf_b1_loc_pop_to(fc, saved_loc);
            wf_bind_pop_to(eng, saved_bind);
            if (BUSTER_UNLIKELY(saved_tag < eng->tag_undo_count))
            {
                wf_tag_pop_to(eng, saved_tag);
            }
            sink->stmt_ctrl_base = saved_base;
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
        if (wf_b1d_parse_type_name(fc, kinds, datas, &q, limit, &tw, &to, &sink->structured) &&
            q < limit && kinds[q] == WF_TOK_RPAREN)
        {
            q += 1u;
            if (q < limit && kinds[q] == WF_TOK_LBRACE)
            {
                // C99 compound literal `(T){ ... }` -> stack-homed ALLOCA lvalue!
                if ((tw & BUSTER_WF_TY_ARRAY) != 0u && wf_type_byte_size(eng, tw) == 0u)
                {
                    wf_b1d_ensure_structured(eng, &sink->structured);
                    const uint32_t ety = wf_ty_deref_ext(eng, tw);
                    const uint32_t cnt = wf_b1d_unsized_count(fc, kinds, ety, q, limit);
                    tw = wf_make_array_type_cold(eng, ety, cnt == 0u ? 1u : cnt);
                }
                const uint32_t sz = wf_type_byte_size(eng, tw);
                const uint16_t al = (uint16_t)wf_b1_pow2_align(wf_type_align(eng, tw));
                const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, tw);
                // A vector literal is a value. One whose address is taken keeps -O0's code: `&` finds no object.
                const bool vector = wf_ty_is_vector(eng, tw);
                const uint32_t vid = vector ? 0u : wf_opt_ssa_decl_local(fc->ssa, ir_ty, true, false, sz == 0u ? 1u : sz, al);
                if (vector)
                {
                    const uint32_t saved_ct = sink->cast_top;
                    sink->cast_top = saved_ct + ((*d_osp_io >> 20) & 15u);
                    *out_val = wf_sink_vector_list(sink, tw, &q, limit);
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
                    const uint32_t aptr = fc->ssa->vars[vid].alloca_inst;
                    q = wf_sink_lower_brace_init(sink, aptr, tw, to, q, limit, 0u);
                    sink->cast_top = saved_ct;
                    *out_val = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, tw, to, wf_b1_opt_mfl_fast(fc->opt, to));
                }
                *p_io = q;
                lrc = 2u;
            }
            else
            {
                // C cast `(T)expr`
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
                    sink->cast_oty[cslot] = to;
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

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_member(WfB1SinkCtx* sink, WfB1Val base, uint32_t field_id, bool is_arrow)
{
    return wf_b1_emit_member(wf_sink_fc(sink), base, is_arrow, field_id);
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_postfix_slow(WfB1SinkCtx* sink, WfB1Val base, uint32_t* p_io)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t limit = sink->body_limit;
    uint32_t p = *p_io;
    const uint8_t pk = kinds[p];
    WfB1Val out = base;

    if (pk == WF_TOK_LBRACKET)
    {
        p += 1u;
        const WfB1Val idx = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
        if (p < limit && kinds[p] == WF_TOK_RBRACKET)
        {
            p += 1u;
        }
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

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_binop_or_assign(WfB1SinkCtx* sink, uint8_t tok, WfB1Val lv, WfB1Val rv)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val out;
    if (tok == WF_TOK_ASSIGN)
    {
        out = wf_b1_store_to_lval(fc, lv, rv);
    }
    else if (tok >= WF_TOK_ADD_ASSIGN && tok <= WF_TOK_SHR_ASSIGN)
    {
        out = wf_b1_emit_assign(fc, tok, lv, rv);
    }
    else
    {
        // Fast inline path for same-type i32/i64 simple integer ALU (+, -, *, &, |, ^) & CMP!
        const uint32_t lty = lv.wf_ty;
        const uint32_t rty = rv.wf_ty;
        if (BUSTER_LIKELY(lty == rty && (lty & ~UINT32_C(7)) == 0u && (lty & 3u) >= 2u &&
                          tok >= WF_TOK_BITOR && tok <= WF_TOK_STAR && tok != WF_TOK_SHL && tok != WF_TOK_SHR))
        {
            const uint8_t ir_ty = (lty & 3u) == 2u ? WF_IR_TY_I32 : WF_IR_TY_I64;
            const uint32_t lid = wf_b1_materialize_rval(fc, lv);
            const uint32_t rid = wf_b1_materialize_rval(fc, rv);
            if (tok >= WF_TOK_EQ && tok <= WF_TOK_GE)
            {
                static const uint8_t spred[6] = {
                    WF_IR_ICMP_EQ, WF_IR_ICMP_NE, WF_IR_ICMP_SLT, WF_IR_ICMP_SLE, WF_IR_ICMP_SGT, WF_IR_ICMP_SGE,
                };
                static const uint8_t upred[6] = {
                    WF_IR_ICMP_EQ, WF_IR_ICMP_NE, WF_IR_ICMP_ULT, WF_IR_ICMP_ULE, WF_IR_ICMP_UGT, WF_IR_ICMP_UGE,
                };
                const uint8_t pr = (lty & BUSTER_WF_TY_UNSIGNED) != 0u ? upred[tok - WF_TOK_EQ] : spred[tok - WF_TOK_EQ];
                const uint32_t c1 = wf_b1_emit_icmp(fc, pr, lid, rid);
                out = wf_b1_make_cmp_i1(c1);
            }
            else
            {
                uint8_t iop = WF_IR_OP_ADD;
                switch (tok)
                {
                    case WF_TOK_PLUS: iop = WF_IR_OP_ADD; break;
                    case WF_TOK_MINUS: iop = WF_IR_OP_SUB; break;
                    case WF_TOK_STAR: iop = WF_IR_OP_MUL; break;
                    case WF_TOK_AMP: iop = WF_IR_OP_AND; break;
                    case WF_TOK_BITOR: iop = WF_IR_OP_OR; break;
                    case WF_TOK_BITXOR: iop = WF_IR_OP_XOR; break;
                    default: break;
                }
                const uint16_t afl = (iop == WF_IR_OP_ADD || iop == WF_IR_OP_SUB || iop == WF_IR_OP_MUL)
                                         ? fc->int_flags
                                         : 0u;
                const uint32_t vid = afl == 0u ? wf_b1_emit_op2(fc, iop, ir_ty, lid, rid) : wf_b1_emit_int(fc, iop, ir_ty, afl, lid, rid);
                out = wf_b1_make_rval(vid, lty, 0u);
            }
        }
        else
        {
            out = wf_b1_emit_binop(fc, tok, lv, rv);
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_sink_eval_unary_or_cast(WfB1SinkCtx* sink, uint8_t uop, WfB1Val v, uint32_t cty, uint32_t coty)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfB1Val out;
    if (uop == 0xfeu)
    {
        out = wf_b1_emit_cast(fc, v, cty, coty);
    }
    else if (uop == WF_TOK_INC || uop == WF_TOK_DEC)
    {
        out = wf_b1_emit_incdec(fc, v, uop == WF_TOK_INC, false);
    }
    else
    {
        out = wf_b1_emit_unary(fc, uop, v);
    }
    return out;
}

BUSTER_WF_OPT_B1_OS
static WfB1Val wf_sink_sc_reduce(WfB1SinkCtx* sink, uint32_t op_packed, WfB1Val vtop, uint32_t* vsp_io, uint32_t sb)
{
    BUSTER_UNUSED(sb);
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t sc = op_packed & 7u;
    WfB1Val out = vtop;
    if (*vsp_io > 0u)
    {
        *vsp_io -= 1u;
    }
    if (sink->sc_top == 0u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "short-circuit stack underflow");
    }
    else
    {
        const WfB1SinkScEntry e = sink->sc_stk[--sink->sc_top];
        if (sc == 1u || sc == 2u)
        {
            const uint32_t r_i1 = wf_b1_to_cond_i1(fc, vtop);
            const uint32_t rhs_exit = ssa->cur_bb;
            const bool rhs_term = fc->cur_terminated;
            if (!rhs_term)
            {
                wf_b1_emit_br(fc, e.bb_end);
            }
            wf_opt_ssa_set_block(ssa, e.bb_end);
            fc->cur_terminated = false;
            uint32_t res_i1 = BUSTER_WF_IR_VAL_NONE;
            if (!rhs_term && rhs_exit != e.bb_lhs_exit)
            {
                res_i1 = wf_opt_ssa_emit_direct_phi2(ssa, WF_IR_TY_I1, e.bb_lhs_exit, e.true_val_id, rhs_exit, r_i1);
                if (res_i1 == BUSTER_WF_IR_VAL_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "direct phi2 cap");
                }
            }
            else
            {
                res_i1 = wf_b1_emit_iconst(fc, WF_IR_TY_I1, sc == 2u ? 1u : 0u);
            }
            out = wf_b1_make_cmp_i1(res_i1);
        }
        else if (sc == 4u)
        {
            // Ternary `:` reduction matching Arm 1's exact C17 ternary type/void/agg/terminator rules!
            WfEngine* const eng = fc->eng;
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
            const bool f_term = fc->cur_terminated;
            const bool t_term = e.true_term != 0u;
            const uint32_t false_exit = ssa->cur_bb;

            if (t_void || f_void)
            {
                if (!f_term)
                {
                    wf_b1_emit_br(fc, e.bb_end);
                }
                if (!t_term && e.is_gnu_elvis == 0u)
                {
                    wf_opt_ssa_set_block(ssa, e.true_exit_bb);
                    fc->cur_terminated = false;
                    wf_b1_emit_br(fc, e.bb_end);
                }
                wf_opt_ssa_set_block(ssa, e.bb_end);
                fc->cur_terminated = t_term && f_term;
                out = wf_b1_make_imm_i(0, wf_ty_void());
            }
            else
            {
                const uint32_t res_wty = wf_b1_wfty_is_agg_val(eng, tw) || wf_ty_is_vector(eng, tw) ? tw : wf_ty_common(tw, fw);
                const uint8_t res_ir = wf_b1_ir_ty_from_wfty(eng, res_wty);
                if (res_ir == WF_IR_TY_AGG)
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
                            wf_opt_ssa_set_block(ssa, false_exit);
                            fc->cur_terminated = false;
                            const uint32_t fid = wf_b1_materialize_rval(fc, fv);
                            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                                     ssa->vars[tvar].alloca_inst, fid, BUSTER_WF_IR_VAL_NONE,
                                                     wf_ir_aux_pack(res_sz == 0u ? 1u : res_sz, 0u), 0u,
                                                     wf_ir_meta_pack(8u, 0u));
                            wf_b1_emit_br(fc, e.bb_end);
                        }
                        if (!t_term && e.is_gnu_elvis == 0u)
                        {
                            wf_opt_ssa_set_block(ssa, e.true_exit_bb);
                            fc->cur_terminated = false;
                            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                                     ssa->vars[tvar].alloca_inst, e.true_val_id, BUSTER_WF_IR_VAL_NONE,
                                                     wf_ir_aux_pack(res_sz == 0u ? 1u : res_sz, 0u), 0u,
                                                     wf_ir_meta_pack(8u, 0u));
                            wf_b1_emit_br(fc, e.bb_end);
                        }
                        wf_opt_ssa_set_block(ssa, e.bb_end);
                        fc->cur_terminated = t_term && f_term;
                        out = wf_b1_v_make_addr(WF_B1_V_VAR, tvar, 0, res_wty, 0u, 0u);
                    }
                }
                else
                {
                    uint32_t f_id = BUSTER_WF_IR_VAL_NONE;
                    if (!f_term)
                    {
                        wf_opt_ssa_set_block(ssa, false_exit);
                        fc->cur_terminated = false;
                        f_id = wf_b1_materialize_rval(fc, fv);
                        f_id = wf_b1_convert_id(fc, f_id, fw, res_wty);
                        wf_b1_emit_br(fc, e.bb_end);
                    }
                    uint32_t t_id = e.true_val_id;
                    uint32_t t_exit_bb = e.true_exit_bb;
                    if (!t_term)
                    {
                        if (e.is_gnu_elvis == 0u)
                        {
                            wf_opt_ssa_set_block(ssa, e.true_exit_bb);
                            fc->cur_terminated = false;
                            t_id = wf_b1_convert_id(fc, t_id, tw, res_wty);
                            if (f_term || e.true_exit_bb != false_exit)
                            {
                                wf_b1_emit_br(fc, e.bb_end);
                            }
                        }
                        else if (tw != res_wty || wf_opt_ssa_val_ty(ssa, t_id) != res_ir)
                        {
                            const uint32_t conv_bb = wf_opt_ssa_new_block(ssa);
                            if (conv_bb != BUSTER_WF_IR_BB_NONE)
                            {
                                const uint32_t tail = ssa->bb_tail[e.true_exit_bb];
                                if (tail != UINT32_MAX && ssa->draft_inst[tail].op == WF_IR_OP_COND_BR)
                                {
                                    ssa->draft_inst[tail].op1 = conv_bb;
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
                    if (t_term && f_term)
                    {
                        out = wf_b1_make_imm_i(0, res_wty);
                    }
                    else if (!t_term && !f_term && t_exit_bb != false_exit)
                    {
                        const uint32_t phi = wf_opt_ssa_emit_direct_phi2(ssa, res_ir, t_exit_bb, t_id, false_exit, f_id);
                        out = wf_b1_make_rval(phi, res_wty, 0u);
                    }
                    else if (!f_term)
                    {
                        out = wf_b1_make_rval(f_id, res_wty, 0u);
                    }
                    else
                    {
                        out = wf_b1_make_rval(t_id, res_wty, 0u);
                    }
                }
            }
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
        ok = wf_b1_ok(fc);
    }
    else if (sc_kind == 1u || sc_kind == 2u)
    {
        // `&&` (1) or `||` (2): if chained `a && b && c`, reduce previous pair first so PHI2 is always exact 2-pred!
        const uint32_t pushed_op = push_op & ~UINT32_C(0x8000);
        if (vsp > 0u && otop == pushed_op)
        {
            vtop = wf_sink_sc_reduce(sink, otop, vtop, &vsp, sb);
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
        if (sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP || (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
            sink->sc_top >= BUSTER_WF_SINK_MAX_SC)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "short-circuit stack cap");
            ok = false;
        }
        else if (wf_b1_ok(fc))
        {
            const uint32_t c_i1 = wf_b1_to_cond_i1(fc, vtop);
            const uint32_t sc_const = wf_b1_emit_iconst(fc, WF_IR_TY_I1, sc_kind == 2u ? 1u : 0u);
            const uint32_t lhs_exit = ssa->cur_bb;
            const uint32_t bb_rhs = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_rhs == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "short-circuit bb cap");
                ok = false;
            }
            else
            {
                if (sc_kind == 1u)
                {
                    wf_b1_emit_cond_br(fc, c_i1, bb_rhs, bb_end);
                }
                else
                {
                    wf_b1_emit_cond_br(fc, c_i1, bb_end, bb_rhs);
                }
                wf_opt_ssa_set_block(ssa, bb_rhs);
                fc->cur_terminated = false;
                WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top++];
                memset(e, 0, sizeof(*e));
                e->kind = (uint8_t)sc_kind;
                e->bb_lhs_exit = lhs_exit;
                e->bb_rhs = bb_rhs;
                e->bb_end = bb_end;
                e->true_val_id = sc_const;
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
    else if (sc_kind == 3u)
    {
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
            WfB1Val ev_top = vtop;
            if (wf_b1_v_kind(ev_top) == WF_B1_V_FN_SYM)
            {
                ev_top.wf_ty = wf_b1_fn_ptr_type(fc, ev_top);
            }
            ev_top = wf_b1_promote_field(fc, ev_top);
            const uint32_t cv_id = wf_b1_materialize_rval(fc, ev_top);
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
                wf_b1_emit_cond_br(fc, c_i1, bb_end, bb_false);
                wf_opt_ssa_set_block(ssa, bb_false);
                fc->cur_terminated = false;
                WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top++];
                memset(e, 0, sizeof(*e));
                e->kind = 4u;
                e->is_gnu_elvis = 1u;
                e->bb_rhs = bb_false;
                e->bb_end = bb_end;
                e->true_val_id = cv_id;
                e->true_wty = ev_top.wf_ty;
                e->true_oty = wf_b1_v_opt_ty(ev_top);
                e->true_exit_bb = cond_exit;
                e->true_term = 0u;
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
            const uint32_t c_i1 = wf_b1_to_cond_i1(fc, vtop);
            const uint32_t bb_true = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_false = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_true == BUSTER_WF_IR_BB_NONE || bb_false == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "ternary bb cap");
                ok = false;
            }
            else
            {
                wf_b1_emit_cond_br(fc, c_i1, bb_true, bb_false);
                wf_opt_ssa_set_block(ssa, bb_true);
                fc->cur_terminated = false;
                WfB1SinkScEntry* const e = &sink->sc_stk[sink->sc_top++];
                memset(e, 0, sizeof(*e));
                e->kind = 3u;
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
            e->true_oty = wf_b1_v_opt_ty(tv);
            e->true_term = fc->cur_terminated ? 1u : 0u;
            e->true_exit_bb = ssa->cur_bb;
            const bool t_void = (tv.wf_ty & BUSTER_WF_TY_VOID) != 0u && (tv.wf_ty & BUSTER_WF_TY_PTR_MASK) == 0u;
            if (!fc->cur_terminated)
            {
                e->true_val_id = t_void ? BUSTER_WF_IR_VAL_NONE : wf_b1_materialize_rval(fc, tv);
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

    p += 1u;
    if (p < body_end && kinds[p] == WF_TOK_LPAREN)
    {
        p += 1u;
    }
    if (csp >= BUSTER_WF_MAX_CONTROL)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "control stack capacity exceeded");
    }
    else if (!is_while)
    {
        const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
        if (p < body_end && kinds[p] == WF_TOK_RPAREN)
        {
            p += 1u;
        }
        if (wf_b1_ok(fc))
        {
            const uint32_t c_i1 = wf_b1_to_cond_i1(fc, cv);
            const uint32_t bb_then = wf_opt_ssa_new_block(ssa);
            if (bb_then == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "if bb cap");
            }
            else
            {
                const uint32_t cbr = wf_b1_emit_cond_br_id(fc, c_i1, bb_then, 0u);
                wf_opt_ssa_set_block(ssa, bb_then);
                fc->cur_terminated = false;
                const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                const uint8_t nbd = braced ? bdepths[p] : 255u;
                if (braced)
                {
                    p += 1u;
                }
                wf_ctrl_push(&eng->ctrl[csp], 1u, nbd, 0u, 0u, 0u, 0u, eng->undo_count);
                sink->sctrl[csp] = (WfB1SinkCtrl){
                    .cond_br_id = cbr,
                    .loc_mark = fc->loc_undo_count,
                };
                csp += 1u;
                ctrl_st = (csp << 8) | (uint32_t)nbd;
            }
        }
    }
    else
    {
        const uint32_t bb_head = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_body = wf_opt_ssa_new_block(ssa);
        const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
        if (bb_head == BUSTER_WF_IR_BB_NONE || bb_body == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "while bb cap");
        }
        else
        {
            wf_b1_switch_bb(fc, bb_head);
            const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            if (p < body_end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                const uint32_t c_i1 = wf_b1_to_cond_i1(fc, cv);
                wf_b1_emit_cond_br(fc, c_i1, bb_body, bb_end);
                wf_opt_ssa_set_block(ssa, bb_body);
                fc->cur_terminated = false;
                const bool braced = (p < body_end && kinds[p] == WF_TOK_LBRACE);
                const uint8_t nbd = braced ? bdepths[p] : 255u;
                if (braced)
                {
                    p += 1u;
                }
                wf_ctrl_push(&eng->ctrl[csp], 3u, nbd, bb_head, bb_end, 0u, 0u, eng->undo_count);
                sink->sctrl[csp] = (WfB1SinkCtrl){
                    .bb_head = bb_head,
                    .bb_step = bb_head,
                    .bb_end = bb_end,
                    .loc_mark = fc->loc_undo_count,
                };
                csp += 1u;
                ctrl_st = (csp << 8) | (uint32_t)nbd;
            }
        }
    }
    *out_ctrl_st = ctrl_st;
    return p;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_sink_close_switch_cold(WfB1SinkCtx* sink, uint32_t sw_idx)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfB1SinkSwitchRec* const sw = &sink->sws[sw_idx];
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
        ssa->switch_case_count = off + uniq;
        (void)wf_opt_ssa_emit_in_bb(ssa, sw->cond_bb, WF_IR_OP_BR_TABLE, WF_IR_TY_VOID, 0u,
                                    sw->cond_id, def_bb, 0u, wf_ir_aux_pack(off, uniq), 0u, 0u);
        wf_b1_switch_bb(fc, sw->bb_end);
    }
}

BUSTER_WF_OPT_B1_OS
static uint64_t wf_sink_close_brace(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st, uint8_t closed_d)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t* const kinds = eng->tok_kind;
    const uint8_t* const bdepths = eng->tile->brace_depth;
    uint32_t csp = ctrl_st >> 8;
    const uint32_t cbase = sink->stmt_ctrl_base != 0u ? sink->stmt_ctrl_base : 1u;

    while (csp > cbase && eng->ctrl[csp - 1u].target_bdepth >= closed_d && wf_b1_ok(fc))
    {
        csp -= 1u;
        const WfCtrlFrame fr = eng->ctrl[csp];
        WfB1SinkCtrl sc = sink->sctrl[csp];
        if (fr.kind != 4u && fr.kind != 6u)
        {
            wf_b1_loc_pop_to(fc, sc.loc_mark);
            wf_bind_pop_to(eng, fr.undo_mark);
        }

        if (fr.kind == 1u)
        {
            // `if`: check for trailing `else`!
            if (p < body_end && kinds[p] == WF_TOK_KW_ELSE)
            {
                p += 1u;
                const uint32_t bb_else = wf_opt_ssa_new_block(ssa);
                if (bb_else == BUSTER_WF_IR_BB_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "else bb cap");
                    break;
                }
                ssa->draft_inst[sc.cond_br_id].op2 = bb_else;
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
                wf_ctrl_push(&eng->ctrl[csp], 2u, nbd, 0u, bb_end, 0u, 0u, eng->undo_count);
                sink->sctrl[csp] = (WfB1SinkCtrl){
                    .bb_end = bb_end,
                    .loc_mark = fc->loc_undo_count,
                    .has_else = 1u,
                    .then_term = then_term ? 1u : 0u,
                };
                csp += 1u;
                break;
            }
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_end == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "if end bb cap");
                break;
            }
            ssa->draft_inst[sc.cond_br_id].op2 = bb_end;
            wf_b1_switch_bb(fc, bb_end);
        }
        else if (fr.kind == 2u)
        {
            // `else` close: eliminate dead bb_end if both branches terminated!
            if (sc.then_term != 0u && fc->cur_terminated)
            {
                fc->cur_terminated = true;
            }
            else
            {
                uint32_t bb_end = sc.bb_end;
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
        else if (fr.kind == 3u)
        {
            // `while` close
            if (!fc->cur_terminated)
            {
                wf_b1_emit_br(fc, sc.bb_head);
            }
            wf_opt_ssa_set_block(ssa, sc.bb_end);
            fc->cur_terminated = false;
        }
        else if (fr.kind == 4u)
        {
            // `for` close: lower deferred step expression (if non-empty) then jump to bb_head!
            if (sc.step_start < sc.step_end)
            {
                wf_b1_switch_bb(fc, sc.bb_step);
                uint32_t sp = sc.step_start;
                (void)wf_sink_eval_expr_val(sink, sp, 0x40u, &sp);
                if (!fc->cur_terminated)
                {
                    wf_b1_emit_br(fc, sc.bb_head);
                }
            }
            else if (!fc->cur_terminated)
            {
                wf_b1_emit_br(fc, sc.bb_head);
            }
            wf_opt_ssa_set_block(ssa, sc.bb_end);
            fc->cur_terminated = false;
            wf_b1_loc_pop_to(fc, sc.loc_mark);
            wf_bind_pop_to(eng, fr.undo_mark);
            const uint32_t tag_mark = wf_ctrl_tag_mark(&fr);
            if (tag_mark < eng->tag_undo_count)
            {
                wf_tag_pop_to(eng, tag_mark);
            }
        }
        else if (fr.kind == 6u)
        {
            // `do ... while (cond);`
            wf_b1_switch_bb(fc, sc.bb_step);
            if (p < body_end && kinds[p] == WF_TOK_KW_WHILE)
            {
                p += 1u;
            }
            if (p < body_end && kinds[p] == WF_TOK_LPAREN)
            {
                p += 1u;
            }
            const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            if (p < body_end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                const uint32_t c_i1 = wf_b1_to_cond_i1(fc, cv);
                wf_b1_emit_cond_br(fc, c_i1, sc.bb_head, sc.bb_end);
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
        // kind == 5 (`{}` block): scope already popped above!
    }
    const uint32_t nbd = (uint32_t)eng->ctrl[csp - 1u].target_bdepth;
    const uint32_t new_ctrl_st = (csp << 8) | nbd;
    return ((uint64_t)new_ctrl_st << 32) | (uint64_t)p;
}

BUSTER_WF_OPT_B1_HOT
static uint64_t wf_sink_close_single(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, uint32_t ctrl_st)
{
    return wf_sink_close_brace(sink, p, body_end, ctrl_st, 255u);
}

// ---------------------------------------------------------------------------
// Inline assembly: the empty template, cpuid and xgetbv
// ---------------------------------------------------------------------------

// Reads the `asm` statement in the parentheses from P to END: its template into TMPL, with one space for any white space, and
// its operands into OPS, 16 at most, of which the first *N_OUTS are outputs. Returns how many. -O0's lowering has read it
// before and refused what is no such statement.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_asm_read_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t end, char tmpl[256], WfAsmOp* ops, uint32_t* n_outs)
{
    WfEngine* const eng = wf_sink_fc(sink)->eng;
    const uint8_t* const kinds = eng->tok_kind;
    uint8_t raw[256];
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
    *n_outs = 0u;
    while (q + 1u < end)
    {
        const bool named = kinds[q] == WF_TOK_LBRACKET;
        if ((section == 1u || section == 2u) && count < 16u && (named || kinds[q] == WF_TOK_STR))
        {
            WfAsmOp* const op = &ops[count];
            memset(op, 0, sizeof(*op));
            op->name_id = named ? eng->tok_data[q + 1u] : 0u;
            q += named ? 3u : 0u;
            op->constr[wf_unescape_adj_str_cold(eng, &q, end, (uint8_t*)op->constr, sizeof(op->constr) - 1u)] = 0;
            op->is_out = section == 1u;
            op->is_rw = op->is_out && op->constr[0] == '+';
            op->expr_s = q + 1u;
            q = wf_b1d_skip_balanced(kinds, q, end, WF_TOK_LPAREN, WF_TOK_RPAREN);
            op->expr_e = q - 1u;
            count += 1u;
            *n_outs += section == 1u ? 1u : 0u;
        }
        else
        {
            section += kinds[q] == WF_TOK_COLON ? 1u : 0u;
            q += 1u;
        }
    }
    return count;
}

// OP's expression, unread when it is an object.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_asm_expr_cold(WfB1SinkCtx* sink, const WfAsmOp* op)
{
    const uint32_t limit = sink->body_limit;
    sink->body_limit = op->expr_e;
    const WfB1Val v = wf_sink_eval_expr_val(sink, op->expr_s, 0x40u, NULL);
    sink->body_limit = limit;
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

// The `asm` statement whose keyword is before P. Returns the place after it.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_sink_asm_cold(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    WfAsmOp ops[16];
    char tmpl[256];
    uint32_t n_outs = 0u;
    while (p < body_end && kinds[p] != WF_TOK_LPAREN)
    {
        p += 1u;
    }
    const uint32_t end = wf_b1d_skip_balanced(kinds, p, body_end, WF_TOK_LPAREN, WF_TOK_RPAREN);
    const uint32_t n_ops = wf_sink_asm_read_cold(sink, p, end, tmpl, ops, &n_outs);
    const bool cpuid = strcmp(tmpl, "cpuid") == 0 || strcmp(tmpl, "xchg{q|} {%%|}rbx,%q1 cpuid xchg{q|} {%%|}rbx,%q1") == 0 ||
                       strcmp(tmpl, "xchgq %%rbx,%q1 cpuid xchgq %%rbx,%q1") == 0;
    if (tmpl[0] == 0)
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
    return end < body_end && kinds[end] == WF_TOK_SEMI ? end + 1u : end;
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
        for (uint32_t i = csp; i > cbase; i -= 1u)
        {
            if (eng->ctrl[i - 1u].kind == 7u)
            {
                sw_ci = i - 1u;
                break;
            }
        }
        p += 1u;
        int64_t cval = 0;
        int64_t clast = 0;
        if (k == WF_TOK_KW_CASE)
        {
            // The value ends at the label's `:`, which only its reader can tell from one of a `?:` in it (#6079).
            cval = wf_eval_const_expr_cold(eng, p, body_end, &p);
            clast = cval;
            if (p + 3u < body_end && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
            {
                // GNU C's `case 1 ... 4:`, one case for each value; an empty range has none.
                clast = wf_eval_const_expr_cold(eng, p + 3u, body_end, &p);
            }
            if (p >= body_end || kinds[p] != WF_TOK_COLON)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a case label B1 can't read");
            }
        }
        if (p < body_end && kinds[p] == WF_TOK_COLON)
        {
            p += 1u;
        }
        if (sw_ci != UINT32_MAX)
        {
            const uint32_t cbb = wf_opt_ssa_new_block(ssa);
            if (cbb == BUSTER_WF_IR_BB_NONE || sink->case_used >= BUSTER_WF_SINK_MAX_CASES)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch case/bb cap");
            }
            else
            {
                wf_b1_switch_bb(fc, cbb);
                WfB1SinkSwitchRec* const sw = &sink->sws[sink->sctrl[sw_ci].sw_idx];
                if (k == WF_TOK_KW_DEFAULT)
                {
                    sw->default_bb = cbb;
                }
                else
                {
                    const uint64_t values = clast >= cval ? (uint64_t)clast - (uint64_t)cval + 1u : 0u;
                    if (values > BUSTER_WF_SINK_MAX_CASES - sink->case_used || (values == 0u && clast >= cval))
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
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            p += 1u;
        }
        const uint32_t loc_mark = fc->loc_undo_count;
        const uint32_t bind_mark = eng->undo_count;
        const uint32_t tag_mark = (uint32_t)eng->tag_undo_count;
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else if (wf_b1d_is_decl_stmt_start(fc, kinds, datas, p, body_end))
        {
            p = wf_sink_local_decl(sink, p, body_end, true);
        }
        else
        {
            (void)wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
        }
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
            if (p < body_end && kinds[p] != WF_TOK_SEMI)
            {
                const WfB1Val cv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
                const uint32_t c_i1 = wf_b1_to_cond_i1(fc, cv);
                wf_b1_emit_cond_br(fc, c_i1, bb_body, bb_end);
            }
            else
            {
                wf_b1_emit_br(fc, bb_body);
            }
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            const uint32_t step_s = p;
            uint32_t pd = 0u;
            while (p < body_end && !(kinds[p] == WF_TOK_RPAREN && pd == 0u))
            {
                if (kinds[p] == WF_TOK_LPAREN)
                {
                    pd += 1u;
                }
                else if (kinds[p] == WF_TOK_RPAREN && pd > 0u)
                {
                    pd -= 1u;
                }
                p += 1u;
            }
            const uint32_t step_e = p;
            if (p < body_end && kinds[p] == WF_TOK_RPAREN)
            {
                p += 1u;
            }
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
        if (p < body_end && kinds[p] == WF_TOK_RPAREN)
        {
            p += 1u;
        }
        if (wf_b1_ok(fc))
        {
            uint32_t sw_wty = wf_ty_strip_bitfield(sv.wf_ty);
            if ((sw_wty & BUSTER_WF_TY_PTR_MASK) == 0u && wf_ty_size_log2(sw_wty) < 2u)
            {
                sw_wty = wf_ty_scalar(2u, false);
            }
            const uint32_t cond_id = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, sv), sv.wf_ty, sw_wty);
            const uint32_t cond_bb = ssa->cur_bb;
            const uint32_t bb_body = wf_opt_ssa_new_block(ssa);
            const uint32_t bb_end = wf_opt_ssa_new_block(ssa);
            if (bb_body == BUSTER_WF_IR_BB_NONE || bb_end == BUSTER_WF_IR_BB_NONE ||
                csp >= BUSTER_WF_MAX_CONTROL || sink->sw_count >= BUSTER_WF_SINK_MAX_SW)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "switch bb/ctrl/rec cap");
            }
            else
            {
                const uint32_t sw_idx = sink->sw_count++;
                sink->sws[sw_idx] = (WfB1SinkSwitchRec){
                    .cond_id = cond_id,
                    .cond_bb = cond_bb,
                    .default_bb = BUSTER_WF_IR_BB_NONE,
                    .case_head = UINT32_MAX,
                    .case_count = 0u,
                    .bb_end = bb_end,
                    .cond_ir_ty = wf_b1_ir_ty_from_wfty(eng, sw_wty),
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
        for (uint32_t i = csp; i > cbase; i -= 1u)
        {
            const uint8_t ck = eng->ctrl[i - 1u].kind;
            if (ck == 3u || ck == 4u || ck == 6u || ck == 7u)
            {
                wf_b1_emit_br(fc, sink->sctrl[i - 1u].bb_end);
                break;
            }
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
        for (uint32_t i = csp; i > cbase; i -= 1u)
        {
            const uint8_t ck = eng->ctrl[i - 1u].kind;
            if (ck == 3u || ck == 4u || ck == 6u)
            {
                wf_b1_emit_br(fc, sink->sctrl[i - 1u].bb_step);
                break;
            }
        }
        finished_stmt = true;
    }
    else if (k == WF_TOK_KW_GOTO)
    {
        wf_b1_ensure_open_bb(fc);
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_STAR)
        {
            p += 1u;
            const WfB1Val tv = wf_sink_eval_expr_val(sink, p, 0x40u, &p);
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
            if (wf_b1_ok(fc))
            {
                wf_b1_emit_computed_goto(fc, tv);
            }
        }
        else if (p < body_end && kinds[p] == WF_TOK_IDENT)
        {
            const uint32_t lbb = wf_b1_get_label_bb(fc, datas[p++], false);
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
        p += 1u;
        if (p < body_end && kinds[p] == WF_TOK_LPAREN)
        {
            p = wf_b1d_skip_balanced(kinds, p, body_end, WF_TOK_LPAREN, WF_TOK_RPAREN);
        }
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        finished_stmt = true;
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
        sink->stmt_last_val = ev;
        if (p == p0)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "unrecognized statement start in B1 sink");
        }
        else if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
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

// Stores the string literal at *P_IO, in parentheses or not, in the character array of type ARR_WTY at DST_PTR, and moves
// *P_IO past it. False, with nothing done, when ARR_WTY is another type or the literal is only part of the value.
static bool wf_sink_try_str_arr_init(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas, uint32_t* p_io,
                                     uint32_t limit, uint32_t dst_ptr, uint32_t arr_wty)
{
    bool handled = false;
    const uint32_t esz = (arr_wty & BUSTER_WF_TY_ARRAY) != 0u ? wf_init_str_elem_size(fc->eng, arr_wty) : 0u;
    uint32_t p = *p_io;
    if (esz != 0u && wf_init_whole_str_cold(fc->eng, *p_io, limit, arr_wty, &p))
    {
        const uint32_t parens = p - *p_io;
        uint32_t slen = 0u;
        const uint32_t sym = wf_b1_decode_str_to_rodata(fc, kinds, datas, &p, limit, &slen, NULL);
        if (sym != BUSTER_WF_IR_SYM_NONE && wf_b1_ok(fc))
        {
            const uint32_t arr_sz = wf_type_byte_size(fc->eng, arr_wty);
            const uint32_t cp_sz = (arr_sz != 0u && arr_sz < slen) ? arr_sz : slen;
            const uint32_t sptr = wf_b1_emit_imm(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, wf_ir_aux_pack(sym, 0u));
            const uint32_t csz = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)cp_sz);
            (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, 0u, dst_ptr, sptr, csz, 0u, 0u,
                                     wf_ir_meta_pack((uint16_t)wf_b1_pow2_align(esz), 0u));
            if (arr_sz > cp_sz)
            {
                const uint32_t rem_p = wf_b1_emit_ptradd_const(fc, dst_ptr, (int64_t)cp_sz);
                wf_sink_zero_mem(fc, rem_p, arr_sz - cp_sz, 1u);
            }
            *p_io = p + parens;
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

static WfB1InitLevel wf_sink_init_level(WfB1FnCtx* fc, uint32_t wty, uint32_t oty, uint32_t off)
{
    WfEngine* const eng = fc->eng;
    WfB1InitLevel lv = { .oty = oty, .off = off, .is_array = (wty & BUSTER_WF_TY_ARRAY) != 0u };
    if (lv.is_array)
    {
        lv.elem_ty = wf_ty_deref_ext(eng, wty);
        lv.stride = wf_type_byte_size(eng, lv.elem_ty);
        lv.count = lv.stride != 0u ? wf_type_byte_size(eng, wty) / lv.stride : 0u;
    }
    else
    {
        lv.sid = (wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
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
        lv->next = wf_init_field_after_cold(eng, lv->sid, last);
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
    lv->next = lv->is_array ? lv->next + 1u : wf_init_field_after_cold(fc->eng, lv->sid, lv->next);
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
        *oty = fc->opt != NULL && lv->next < fc->opt->field_meta_cap ? fc->opt->field_meta[lv->next].opt_ty : 0u;
        *off = lv->off + f->byte_off;
    }
    return wty;
}

// Skips the value at P, one that has no subobject left to go to.
static uint32_t wf_sink_init_skip(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    while (p < limit && kinds[p] != WF_TOK_COMMA && kinds[p] != WF_TOK_RBRACE)
    {
        p = kinds[p] == WF_TOK_LBRACE     ? wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACE, WF_TOK_RBRACE)
            : kinds[p] == WF_TOK_LPAREN   ? wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LPAREN, WF_TOK_RPAREN)
            : kinds[p] == WF_TOK_LBRACKET ? wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET)
                                          : p + 1u;
    }
    return p;
}

// Where LV fills its aggregate next, in bytes.
static uint32_t wf_sink_init_pos(const WfEngine* eng, const WfB1InitLevel* lv)
{
    return lv->is_array      ? lv->next * lv->stride
           : lv->next != 0u ? eng->struct_fields[lv->next].byte_off
           : lv->sid != 0u  ? eng->structs[lv->sid].size
                            : 0u;
}

// Whether naming field FI of the struct that LV fills takes a union's value from another member, all of which has to go
// (wf_init_union_switch_cold). This path doesn't zero it, so -O0's does. The notes of a
// brace list inside this one are gone, so after one that had some, a union without a note may have any member.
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
    const bool change = lv->seen_hi != 0u && wf_init_union_switch_cold(eng, &fr, fi, eng->init_note_inner ? 0u : 1u, &off, &size);
    wf_init_note(eng, (int32_t)lv->off, lv->sid, fi);
    return change;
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
            const bool overlap = fi != 0u && (eng->structs[lv[top].sid].overlap_flags & BUSTER_WF_STRUCT_HAS_OVERLAP) != 0u;
            if (BUSTER_UNLIKELY(overlap) && wf_sink_init_union_switch(eng, &lv[top], fi))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a designator that changes a union's member");
            }
            lv[top].next = fi;
            lv[top].run_lo = wf_sink_init_pos(eng, &lv[top]);
            const uint32_t end = lv[top].run_lo + (fi != 0u ? wf_type_byte_size(eng, eng->struct_fields[fi].field_type) : 0u);
            stale = lv[top].run_lo < lv[top].seen_hi && end > lv[top].seen_lo;
            p += 2u;
        }
        else
        {
            const uint32_t after = wf_b1d_skip_balanced(kinds, p, limit, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
            uint32_t q = p + 1u;
            const int64_t lo = wf_eval_const_expr_cold(eng, q, after - 1u, &q);
            int64_t hi = lo;
            if (q + 3u < after && kinds[q] == WF_TOK_DOT && kinds[q + 1u] == WF_TOK_DOT && kinds[q + 2u] == WF_TOK_DOT)
            {
                q += 3u;
                hi = wf_eval_const_expr_cold(eng, q, after - 1u, &q);
            }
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
    *p_io = p < limit && kinds[p] == WF_TOK_ASSIGN ? p + 1u : p;
    return top;
}

static void wf_sink_init_store(WfB1FnCtx* fc, uint32_t ptr, uint32_t wty, uint32_t oty, WfB1Val v)
{
    const uint8_t lk = wf_ty_is_bitfield(wty) ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR;
    (void)wf_b1_store_to_lval(fc, wf_b1_v_make_addr(lk, ptr, 0, wty, oty, wf_b1_opt_mfl_fast(fc->opt, oty)), v);
}

// The vector of type WTY with the lanes that the initializer list at *P_IO, a `{`, gives it.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_sink_vector_list(WfB1SinkCtx* sink, uint32_t wty, uint32_t* p_io, uint32_t limit)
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
            lanes[count] = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, v), from, t.lane_wty);
            count += 1u;
            p += p < end && kinds[p] == WF_TOK_COMMA ? 1u : 0u;
        }
    }
    *p_io = end;
    return wf_b1_ok(fc) ? wf_b1_vec_from_lanes(fc, &t, lanes, count) : wf_b1_v_none();
}

// Lowers the initializer list at P, a `{`, into the object of type BASE_WTY at BASE_PTR, whose bytes are zero except at
// depth 0, where they are zeroed here.
static uint32_t wf_sink_lower_brace_init(WfB1SinkCtx* sink, uint32_t base_ptr, uint32_t base_wty, uint32_t base_oty,
                                         uint32_t p, uint32_t limit, uint32_t depth)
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
    if (depth == 0u && !vector)
    {
        wf_sink_zero_mem(fc, base_ptr, wf_type_byte_size(eng, base_wty), wf_type_align(eng, base_wty));
    }
    if (depth >= 32u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "brace initializer depth exceeded");
    }
    else if (vector)
    {
        const WfB1Val v = wf_sink_vector_list(sink, base_wty, &p, limit);
        wf_sink_init_store(fc, base_ptr, base_wty, base_oty, v);
    }
    else if (!wf_sink_ty_is_aggregate(base_wty))
    {
        // A scalar's braces: its first value counts, and none is zero.
        p += 1u;
        if (p + 1u < end && kinds[p] == WF_TOK_LBRACE)
        {
            (void)wf_sink_lower_brace_init(sink, base_ptr, base_wty, base_oty, p, limit, depth + 1u);
        }
        else if (p + 1u < end)
        {
            const WfB1Val v = wf_sink_eval_expr_val(sink, p, 0u, &p);
            wf_sink_init_store(fc, base_ptr, base_wty, base_oty, v);
        }
    }
    else if (wf_braced_str_elems_cold(eng, elem_ty, p, end, &str_count) && wf_sink_try_str_arr_init(fc, kinds, datas, &str, limit, base_ptr, base_wty))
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
                p = wf_sink_init_skip(kinds, p, end - 1u); // too many values
            }
            else
            {
                uint32_t oty = 0u;
                uint32_t off = 0u;
                uint32_t wty = wf_sink_init_current(fc, &lv[top], &oty, &off);
                if (BUSTER_UNLIKELY(!named && lv[top].seen_hi != 0u && lv[top].sid != 0u && (eng->structs[lv[top].sid].overlap_flags & BUSTER_WF_STRUCT_HAS_OVERLAP) != 0u) &&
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
                    const uint32_t ptr = wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)off);
                    if (designated && wf_sink_ty_is_aggregate(wty))
                    {
                        // An earlier value for this subobject may have been stored, and none of it stays.
                        wf_sink_zero_mem(fc, ptr, size, 1u);
                    }
                    p = wf_sink_lower_brace_init(sink, ptr, wty, oty, p, limit, depth + 1u);
                    for (uint32_t k = 1u; k < range && wf_b1_ok(fc); k += 1u)
                    {
                        const uint32_t to = wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)off + (int64_t)k * stride);
                        const uint32_t bytes = wf_b1_emit_iconst(fc, WF_IR_TY_I64, size);
                        (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID, 0u, to, ptr, bytes, 0u, 0u, wf_ir_meta_pack(1u, 0u));
                    }
                }
                else
                {
                    // The value goes to the first subobject that takes it, inside the ones whose braces were left out.
                    const bool text = wf_b1d_str_is_whole(kinds, p, end);
                    WfB1Val v = wf_b1_v_none();
                    bool evaluated = false;
                    bool stored = false;
                    while (!stored && wf_b1_ok(fc))
                    {
                        const bool is_arr = (wty & BUSTER_WF_TY_ARRAY) != 0u;
                        const uint32_t ptr = text && is_arr ? wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)off) : 0u;
                        if (!evaluated && !text && !is_arr)
                        {
                            v = wf_sink_eval_expr_val(sink, p, 0u, &p);
                            evaluated = true;
                            if (range > 1u && wf_b1_ok(fc))
                            {
                                v = wf_b1_make_rval(wf_b1_materialize_rval(fc, v), v.wf_ty, wf_b1_v_opt_ty(v));
                            }
                        }
                        const bool vectors = evaluated && wf_ty_is_vector(eng, wty) && wf_ty_is_vector(eng, v.wf_ty);
                        const bool same = vectors || (evaluated && wf_b1_wfty_is_agg_val(eng, v.wf_ty) &&
                                                      ((v.wf_ty ^ wty) & (BUSTER_WF_TY_SID_MASK | BUSTER_WF_TY_STRUCT)) == 0u);
                        if (text && is_arr && range == 1u && wf_sink_try_str_arr_init(fc, kinds, datas, &p, limit, ptr, wty))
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
                                wf_sink_init_store(fc, wf_b1_emit_ptradd_const(fc, base_ptr, (int64_t)off + (int64_t)k * stride), wty, oty, v);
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
            p = p < end && kinds[p] == WF_TOK_COMMA ? p + 1u : p;
        }
        eng->init_note_inner = note_inner || eng->init_note_inner || eng->init_note_count != note_count;
        eng->init_note_from = note_from;
        wf_init_note_rewind(eng, note_count);
    }
    eng->init_note_inner = depth == 0u ? outer_inner : eng->init_note_inner;
    return end;
}

// Lowers a local's initializer at P, into its zero-filled or unset object at PTR.
static uint32_t wf_sink_lower_init(WfB1SinkCtx* sink, uint32_t ptr, uint32_t wty, uint32_t oty, uint32_t p, uint32_t limit)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    const uint8_t* const kinds = fc->eng->tok_kind;
    if (p < limit && kinds[p] == WF_TOK_LBRACE)
    {
        p = wf_sink_lower_brace_init(sink, ptr, wty, oty, p, limit, 0u);
    }
    else if (!wf_sink_try_str_arr_init(fc, kinds, fc->eng->tok_data, &p, limit, ptr, wty))
    {
        const WfB1Val v = wf_sink_eval_expr_val(sink, p, 0u, &p);
        if (wf_b1_ok(fc))
        {
            wf_sink_init_store(fc, ptr, wty, oty, v);
        }
    }
    return p;
}

// Whether the `goto` at token Q, behind the declaration at token P, may jump before it.
static bool wf_b1_goto_leaves(const WfEngine* eng, uint32_t q, uint32_t p)
{
    bool result = eng->tok_kind[q + 1u] != WF_TOK_IDENT;
    for (uint32_t l = 1u; l < p && !result; l += 1u)
    {
        result = eng->tok_kind[l] == WF_TOK_IDENT && eng->tok_data[l] == eng->tok_data[q + 1u] && eng->tok_kind[l + 1u] == WF_TOK_COLON;
    }
    return result;
}

// Whether the program can reach the declaration at token P again without returning, by the blocks around it: each must stand
// behind a finished statement, by itself or as the body of such an `if`.
static bool wf_b1_block_repeats(const uint8_t* kinds, uint32_t p)
{
    bool result = false;
    uint32_t depth = 0u;
    for (uint32_t q = p - 1u; q > 0u && !result; q -= 1u)
    {
        depth += kinds[q] == WF_TOK_RBRACE ? 1u : 0u;
        if (kinds[q] == WF_TOK_LBRACE && depth != 0u)
        {
            depth -= 1u;
        }
        else if (kinds[q] == WF_TOK_LBRACE)
        {
            uint32_t s = q - 1u;
            if (kinds[s] == WF_TOK_RPAREN)
            {
                uint32_t parens = 1u;
                while (s > 0u && parens != 0u)
                {
                    s -= 1u;
                    parens += kinds[s] == WF_TOK_RPAREN ? 1u : 0u;
                    parens -= kinds[s] == WF_TOK_LPAREN ? 1u : 0u;
                }
                s = s > 1u && kinds[s - 1u] == WF_TOK_KW_IF ? s - 2u : s;
            }
            result = kinds[s] != WF_TOK_SEMI && kinds[s] != WF_TOK_LBRACE && kinds[s] != WF_TOK_RBRACE;
        }
    }
    return result;
}

// Whether B1 lowers the array of variable length ID, declared at token P of a function whose body ends at END (#5560). It
// keeps the array as a pointer to its first element, so nothing may ask for the array itself: its address, or its type in
// typeof, sizeof and _Alignof. The IR has no release for its stack space, which goes back when the function returns, so nothing
// may take it again and again.
BUSTER_WF_COLD
static bool wf_b1_lowers_vla(const WfEngine* eng, uint32_t id, uint32_t p, uint32_t end)
{
    const uint8_t* const kinds = eng->tok_kind;
    bool result = !wf_b1_block_repeats(kinds, p);
    for (uint32_t q = p; q < end && result; q += 1u)
    {
        const uint8_t before = kinds[q - 1u];
        const uint8_t outer = kinds[q - 2u];
        const bool whole = kinds[q] == WF_TOK_IDENT && eng->tok_data[q] == id && kinds[q + 1u] != WF_TOK_LBRACKET;
        const bool in_group = before == WF_TOK_LPAREN && (outer == WF_TOK_AMP || outer == WF_TOK_LPAREN || outer == WF_TOK_KW_TYPEOF ||
                                                          outer == WF_TOK_KW_SIZEOF || outer == WF_TOK_KW_ALIGNOF);
        result = !(whole && (before == WF_TOK_AMP || in_group)) && (kinds[q] != WF_TOK_KW_GOTO || !wf_b1_goto_leaves(eng, q, p));
    }
    return result;
}

BUSTER_WF_OPT_B1_OS
static uint32_t wf_sink_local_decl(WfB1SinkCtx* sink, uint32_t p, uint32_t body_end, bool for_init)
{
    WfB1FnCtx* const fc = wf_sink_fc(sink);
    WfEngine* const eng = fc->eng;
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t* const datas = eng->tok_data;
    fc->decl_align = 0u;
    const WfB1dDeclSpec ds = wf_b1d_parse_decl_spec(fc, kinds, datas, &p, body_end, &sink->structured);
    const uint32_t spec_align = fc->decl_align;

    if (ds.seen && wf_b1_ok(fc))
    {
        if (p < body_end && kinds[p] == WF_TOK_SEMI)
        {
            p += 1u;
        }
        else
        {
            while (p < body_end && kinds[p] != WF_TOK_SEMI && wf_b1_ok(fc))
            {
                fc->decl_align = spec_align;
                const WfB1dDeclarator d =
                    wf_b1d_parse_declarator(fc, kinds, datas, ds.wf_ty, ds.opt_ty, ds.ex, &p, body_end, &sink->structured);
                const uint32_t td_align = (d.wf_ty & BUSTER_WF_TY_PTR_MASK) == 0u ? ds.td_align : 0u;
                const uint32_t req_align = fc->decl_align > td_align ? fc->decl_align : td_align;
                if (p < body_end && kinds[p] == WF_TOK_KW_ASM)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local with an assembler name");
                }
                if (!wf_b1_ok(fc))
                {
                    break;
                }
                uint32_t v_wty = d.wf_ty;
                const uint32_t v_oty = d.opt_ty;
                const uint32_t v_id = d.name_id;
                const bool has_init = (p < body_end && kinds[p] == WF_TOK_ASSIGN);
                if (has_init)
                {
                    p += 1u;
                }

                if (ds.is_typedef && d.is_vla)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a typedef of a variable length array");
                }
                else if (ds.is_typedef)
                {
                    if (v_id != 0u)
                    {
                        const uint32_t ty = d.is_fn_proto ? wf_ty_fn_type_of_fnptr(d.fnptr_ty) : v_wty;
                        const WfTyEx ex = d.is_fn_proto ? wf_tyex_deref(d.ex) : d.ex;
                        wf_b1_loc_push(fc, v_id, wf_bind_typedef_cold(eng, ty, req_align), ex, UINT32_MAX, UINT32_MAX, ty, d.is_fn_proto ? 0u : v_oty,
                                       BUSTER_WF_B1_LOC_TYPEDEF);
                    }
                }
                else if (wf_ty_is_fn_type(v_wty))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local function declaration through a typedef");
                }
                else if (d.is_fn_proto && (v_id == 0u || v_id > eng->ident_count || wf_b1d_is_local_ident(fc->mc, v_id) ||
                                           wf_bind_sym_kind(eng->binds[v_id]) != WF_SYM_FUNC))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a local declaration of a function with no earlier one");
                }
                else if (ds.is_extern || d.is_fn_proto)
                {
                    if (v_id != 0u && !d.is_fn_proto)
                    {
                        const uint32_t sym = wf_b1_get_or_add_ident_sym(fc->mc, v_id, false, WF_IR_TY_PTR);
                        if (ds.is_thread_local && sym != BUSTER_WF_IR_SYM_NONE)
                        {
                            wf_b1_mark_thread_local(fc->mc, sym);
                        }
                        wf_b1_loc_bind(fc, v_id, UINT32_MAX, sym, v_wty, d.ex, v_oty, 2u);
                    }
                }
                else if (ds.is_static)
                {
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
                            uint32_t pd = 0u;
                            while (p < body_end && !(pd == 0u && (kinds[p] == WF_TOK_COMMA || kinds[p] == WF_TOK_SEMI)))
                            {
                                if (kinds[p] == WF_TOK_LPAREN)
                                {
                                    pd += 1u;
                                }
                                else if (kinds[p] == WF_TOK_RPAREN && pd > 0u)
                                {
                                    pd -= 1u;
                                }
                                p += 1u;
                            }
                        }
                        init_e = p;
                    }
                    if (has_init && ds.is_thread_local && wf_b1d_init_has_blockaddr(kinds, init_s, init_e))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a thread-local table of labels");
                    }
                    else if (has_init && wf_b1d_init_has_blockaddr(kinds, init_s, init_e))
                    {
                        (void)wf_b1d_emit_blockaddr_table_local(fc, kinds, datas, v_id, v_wty, d.ex, v_oty, init_s, init_e);
                    }
                    else
                    {
                        uint32_t final_wty = v_wty;
                        if (has_init)
                        {
                            wf_b1d_ensure_structured(eng, &sink->structured);
                        }
                        const uint32_t sym = wf_b1d_add_static_local_global(fc, kinds, datas, v_id, &final_wty,
                                                                            has_init, init_s, init_e, req_align);
                        if (v_id != 0u && sym != BUSTER_WF_IR_SYM_NONE)
                        {
                            if (ds.is_thread_local)
                            {
                                wf_b1_mark_thread_local(fc->mc, sym);
                            }
                            wf_b1_loc_bind(fc, v_id, UINT32_MAX, sym, final_wty, d.ex, v_oty, 2u);
                        }
                    }
                }
                else if (d.is_vla && (for_init || !wf_b1_lowers_vla(eng, v_id, d.vla_expr_s, sink->body_limit)))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "an array of variable length that isn't kept as a pointer until the function returns");
                }
                else if (d.is_vla)
                {
                    uint32_t vp = d.vla_expr_s;
                    const WfB1Val cnt_v = wf_sink_eval_expr_val(sink, vp, 0x40u, &vp);
                    uint32_t cnt64 = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, cnt_v), cnt_v.wf_ty, wf_ty_scalar(3u, true));
                    const uint32_t esz = d.vla_elem_sz != 0u ? d.vla_elem_sz : 1u;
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
                        bytes_id = wf_b1_emit_op2(fc, WF_IR_OP_ADD, WF_IR_TY_I64, bytes_id, wf_b1_emit_iconst(fc, WF_IR_TY_I64, align - 16u));
                    }
                    uint32_t aptr = wf_b1_emit_checked(fc, WF_IR_OP_ALLOCA, WF_IR_TY_PTR, 0u, bytes_id,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                       wf_ir_aux_pack(0u, 16u), 0u, wf_ir_meta_pack(16u, 0u));
                    aptr = wf_opt_ssa_round_up(fc->ssa, fc->ssa->cur_bb, aptr, align);
                    const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, WF_IR_TY_PTR, false, false, 8u, 8u);
                    if (vid != UINT32_MAX && wf_opt_ssa_write_var(fc->ssa, vid, aptr, 0u, 0u) && v_id != 0u)
                    {
                        wf_b1_loc_bind(fc, v_id, vid, UINT32_MAX, v_wty, d.ex, v_oty, 1u);
                    }
                }
                else
                {
                    // Automatic local variable!
                    if (d.is_unsized_arr && has_init)
                    {
                        const uint32_t ety = wf_ty_deref_ext(eng, v_wty);
                        wf_b1d_ensure_structured(eng, &sink->structured);
                        uint32_t cnt = wf_b1d_unsized_count(fc, kinds, ety, p, body_end);
                        if (cnt == 0u)
                        {
                            cnt = 1u;
                        }
                        v_wty = wf_make_array_type_cold(eng, ety, cnt);
                    }

                    uint16_t mfl = 0u;
                    uint32_t alias = 0u;
                    wf_b1_extract_opt_mem_meta(fc->opt, v_oty, &mfl, &alias);
                    const bool is_arr = (v_wty & BUSTER_WF_TY_ARRAY) != 0u;
                    const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, v_wty);
                    const bool is_agg = (ir_ty == WF_IR_TY_AGG) || is_arr;
                    const bool at = is_agg || (v_id != 0u && (wf_is_addr_taken_fast(eng, v_id) || (ir_ty == WF_IR_TY_V128 && wf_b1_vec_ident_is_written(fc, v_id))));
                    const bool vol_at = (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u;
                    const uint32_t sz = wf_type_byte_size(eng, v_wty);
                    const uint32_t own_align = wf_b1_pow2_align(wf_type_align(eng, v_wty));
                    const uint16_t al = (uint16_t)(req_align > own_align ? req_align : own_align);
                    const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, ir_ty, at, vol_at, sz == 0u ? 1u : sz, al);
                    if (vid == UINT32_MAX)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "local var cap exceeded");
                        break;
                    }
                    if (v_id != 0u)
                    {
                        wf_b1_loc_bind(fc, v_id, vid, UINT32_MAX, v_wty, d.ex, v_oty, 0u);
                    }
                    if (has_init)
                    {
                        if (is_agg || (p < body_end && kinds[p] == WF_TOK_LBRACE))
                        {
                            if (fc->ssa->vars[vid].is_stack_homed != 0u)
                            {
                                const uint32_t aptr = fc->ssa->vars[vid].alloca_inst;
                                p = wf_sink_lower_init(sink, aptr, v_wty, v_oty, p, body_end);
                            }
                            else if (ir_ty == WF_IR_TY_V128)
                            {
                                const WfB1Val iv = wf_sink_vector_list(sink, v_wty, &p, body_end);
                                (void)wf_b1_store_to_lval(fc, wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, v_wty, v_oty, mfl), iv);
                            }
                            else
                            {
                                // Scalar initialized with `{ expr }`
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
            if (p < body_end && kinds[p] == WF_TOK_SEMI)
            {
                p += 1u;
            }
        }
    }
    return p;
}

// ---------------------------------------------------------------------------
// 6. Arm 2 Top-Level Function & Unit Entry Points
// ---------------------------------------------------------------------------

static bool wf_b1_sink_lower_fn(WfB1ModuleCtx* mc, uint32_t fn_desc_idx)
{
    bool ok = false;
    WfEngine* const eng = mc->eng;
    WfOptUnitStore* const s = &eng->opt->store;
    const WfOptFnDesc* const fn = &s->fns[fn_desc_idx];
    const uint32_t sym_id = mc->fn_desc_to_sym[fn_desc_idx];
    WfTile* const tile = eng->tile;
    uint8_t* const saved_k = tile->kind;
    uint32_t* const saved_d = tile->data;
    const uint32_t saved_cnt = tile->count;

    // Resolve lazy parameters if this was a deferred static/inline function.
    const uint32_t* pids = s->param_ids + fn->param_off;
    const uint32_t* pwtys = s->param_wf_tys + fn->param_off;
    const WfOptTypeId* potys = s->param_opt_tys + fn->param_off;
    uint32_t nparams = fn->nparams;
    bool is_variadic = (fn->flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u;
    bool vm_params = fn->wf_fn_flags >> BUSTER_WF_FN_VM_LIST_SHIFT != 0u;
    if ((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u)
    {
        const uint32_t plen = fn->nparams;
        const uint32_t bpos = 2u + plen;
        tile->kind = saved_k;
        tile->data = saved_d;
        saved_k[0] = WF_TOK_LPAREN;
        saved_d[0] = 0u;
        memcpy(saved_k + 1u, eng->lazy_tok_k + fn->param_off, plen);
        memcpy(saved_d + 1u, eng->lazy_tok_d + fn->param_off, (size_t)plen * sizeof(uint32_t));
        saved_k[1u + plen] = WF_TOK_RPAREN;
        saved_d[1u + plen] = 0u;
        memset(saved_k + bpos, 0, BUSTER_WF_TILE_PAD);
        tile->count = bpos;
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        WfFnParamRes pr = {
            .dst_pids = eng->param_ids_ext,
            .dst_ptys = eng->param_types_ext,
        };
        eng->vm_params = false;
        (void)wf_parse_fn_params_cold(eng, 1u, bpos, fn->wf_ret_ty, &pr);
        pids = eng->param_ids_ext;
        pwtys = eng->param_types_ext;
        potys = NULL;
        vm_params = eng->vm_params;
        eng->vm_params = false;
        nparams = pr.nparams;
        is_variadic = pr.is_variadic;
    }

    // Zero-copy point tile directly at WfOptUnitStore's 64B-aligned packed body tokens!
    const uint8_t* const kinds = s->tok_kind + fn->tok_off;
    const uint32_t* const datas = s->tok_data + fn->data_off;
    tile->kind = (uint8_t*)kinds;
    tile->data = (uint32_t*)datas;
    tile->count = fn->tok_count;
    eng->tok_kind = kinds;
    eng->tok_data = datas;

    // 1. Single-pass AVX-512 prescan: computes amp_mask + brace_depth + tight caps!
    const WfB1SinkPrescan ps = wf_b1_sink_prescan(tile, kinds, fn->tok_count);
    eng->fn_at_bloom = 0u;
    eng->fn_nat = 0u;
    if (ps.has_amp && fn->tok_count > 2u)
    {
        wf_scan_addr_taken_cold(eng, 0u, fn->tok_count - 1u);
    }

    mc->last_refusal = NULL;
    mc->last_refused = WF_B1_OK;
    WfB1FnCtx fc;
    const uint32_t room = mc->roomy ? 8u : 1u;
    if (wf_b1_fn_ctx_begin(&fc, mc, fn, ps.est_blocks * room, ps.est_insts * room, (ps.est_vars + nparams) * room))
    {
        fc.is_variadic = is_variadic;
        const uint32_t saved_undo = eng->undo_count;
        const uint32_t bb0 = wf_opt_ssa_new_block(fc.ssa);
        wf_opt_ssa_set_block(fc.ssa, bb0);

        uint8_t p_irtys[64];
        uint32_t p_aggs[64];
        const uint32_t np = nparams > 64u ? 64u : nparams;
        const bool old_style = (fn->flags & BUSTER_WF_OPT_FN_OLD_STYLE) != 0u;
        (void)wf_b1_refuse_type(&fc, fc.ret_wf_ty);
        if (BUSTER_UNLIKELY(vm_params))
        {
            wf_b1_refuse(&fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variably modified parameter");
        }
        eng->vm_types = false;
        for (uint32_t pi = 0u; pi < np && wf_b1_ok(&fc); pi += 1u)
        {
            const uint32_t pid = pids != NULL ? pids[pi] & BUSTER_WF_PARAM_ID_MASK : 0u;
            uint32_t pwty = pwtys != NULL ? pwtys[pi] : wf_ty_scalar(2u, false);
            if ((pwty & BUSTER_WF_TY_ARRAY) != 0u)
            {
                pwty = wf_ty_decay_array(eng, pwty);
            }
            const uint32_t poty = potys != NULL ? potys[pi] : 0u;
            const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, pwty);
            uint32_t agg_sz = 0u;
            (void)wf_b1_refuse_type(&fc, pwty);
            const uint32_t cls = ir_ty == WF_IR_TY_AGG ? wf_b1_abi_class(&fc, pwty, WF_B1_ABI_ARGUMENT, &agg_sz) : 0u;
            // An old-style definition's argument arrives after the default promotions (#5882, #5926), and is converted
            // to the parameter's type as if by assignment (C17 6.9.1p10).
            const uint32_t abi_wty = old_style ? wf_b1_default_arg_wty(pwty) : pwty;
            const uint8_t abi_ty = wf_b1_ir_ty_from_wfty(eng, abi_wty);
            p_irtys[pi] = abi_ty;
            p_aggs[pi] = agg_sz;
            const uint32_t abi_v = wf_b1_emit_checked(&fc, WF_IR_OP_PARAM, abi_ty, 0u,
                                                      BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                      wf_ir_aux_pack(pi, agg_sz), 0u, cls << BUSTER_WF_IR_ABI_SHIFT);
            const uint32_t pv = abi_wty != pwty ? wf_b1_convert_id(&fc, abi_v, abi_wty, pwty) : abi_v;
            if (pid != 0u && wf_b1_ok(&fc))
            {
                uint16_t mfl = 0u;
                uint32_t alias = 0u;
                wf_b1_extract_opt_mem_meta(fc.opt, poty, &mfl, &alias);
                const bool at = (ir_ty == WF_IR_TY_AGG) || wf_is_addr_taken_fast(eng, pid) ||
                                (ir_ty == WF_IR_TY_V128 && wf_b1_vec_ident_is_written(&fc, pid));
                const bool vol_at = (mfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK)) != 0u;
                const uint32_t sz = wf_type_byte_size(eng, pwty);
                const uint16_t al = (uint16_t)wf_b1_pow2_align(wf_type_align(eng, pwty));
                const uint32_t vid = wf_opt_ssa_decl_local(fc.ssa, ir_ty, at, vol_at, sz == 0u ? 1u : sz, al);
                if (vid == UINT32_MAX)
                {
                    wf_b1_refuse(&fc, WF_B1_REFUSE_CAP_EXCEEDED, "param local var cap exceeded");
                }
                else
                {
                    if (ir_ty == WF_IR_TY_AGG)
                    {
                        (void)wf_b1_emit_checked(&fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, fc.ssa->vars[vid].alloca_inst,
                                                 pv, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(agg_sz == 0u ? 1u : agg_sz, 0u),
                                                 alias, wf_ir_meta_pack(al, 0u));
                    }
                    else
                    {
                        (void)wf_opt_ssa_write_var(fc.ssa, vid, pv, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias);
                    }
                    wf_b1_loc_bind(&fc, pid, vid, UINT32_MAX, pwty, wf_tyex_of(eng, pids[pi] >> BUSTER_WF_PARAM_EX_SHIFT), poty, 0u);
                }
            }
        }

        // 2. Attach WfB1SinkCtx and invoke c_wavefront_lower.c's dual-compiled wf_lower_function_body_fast!
        static WfB1SinkCtx sink_ctx;
        sink_ctx.fc_ptr = &fc;
        sink_ctx.mc_ptr = mc;
        sink_ctx.ssa = fc.ssa;
        sink_ctx.refused_ptr = &fc.refused;
        sink_ctx.cur_term_ptr = &fc.cur_terminated;
        sink_ctx.loc_var = mc->loc_var;
        sink_ctx.loc_wf_ty = mc->loc_wf_ty;
        sink_ctx.loc_opt_ty = mc->loc_opt_ty;
        sink_ctx.loc_sym = mc->loc_sym;
        sink_ctx.loc_flags = mc->loc_flags;
        sink_ctx.ident_cap = mc->ident_cap;
        sink_ctx.body_limit = fn->tok_count >= 1u ? fn->tok_count - 1u : 0u;
        sink_ctx.stmt_ctrl_base = 1u;
        sink_ctx.expr_depth = 0u;
        sink_ctx.stmt_depth = 0u;
        sink_ctx.cast_top = 0u;
        sink_ctx.sc_top = 0u;
        sink_ctx.sw_count = 0u;
        sink_ctx.case_used = 0u;
        sink_ctx.structured = false;
        sink_ctx.failed = false;

        eng->opt->b1_sink = &sink_ctx;
        eng->expr_stk_top = 0u;
        const uint32_t saved_tag = eng->tag_undo_count;
        const uint8_t saved_pack = eng->pragma_pack;
        const uint32_t saved_fn_name_id = eng->cur_fn_name_id;
        const uint32_t saved_fn_name_sym = eng->cur_fn_name_sym;
        const uint32_t saved_fn_name_ty = eng->cur_fn_name_ty;
        eng->pragma_pack = fn->pragma_pack;
        eng->cur_fn_name_id = fn->name_id;
        eng->cur_fn_name_sym = 0u;
        eng->cur_fn_name_ty = 0u;
        if (wf_b1_ok(&fc) && fn->tok_count >= 2u)
        {
            // Tags and enumerators that the body declares end with their block.
            eng->local_scope_depth = (uint16_t)(eng->local_scope_depth + 1u);
            wf_lower_function_body_fast(eng, tile, 1u, fn->tok_count - 1u);
            eng->local_scope_depth = (uint16_t)(eng->local_scope_depth - 1u);
            if (BUSTER_UNLIKELY(eng->vm_types && wf_b1_ok(&fc)))
            {
                wf_b1_refuse(&fc, WF_B1_REFUSE_UNSUPPORTED_STMT, "a variably modified type");
            }
        }
        eng->cur_fn_name_id = saved_fn_name_id;
        eng->cur_fn_name_sym = saved_fn_name_sym;
        eng->cur_fn_name_ty = saved_fn_name_ty;
        eng->opt->b1_sink = NULL;
        eng->pragma_pack = saved_pack;
        wf_bind_pop_to(eng, saved_undo);
        if (BUSTER_UNLIKELY(saved_tag < eng->tag_undo_count))
        {
            wf_tag_pop_to(eng, saved_tag);
        }
        wf_b1_loc_clear_all(&fc);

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
        else if (wf_b1_ok(&fc) && wf_b1_finalize_func(&fc, sym_id, p_irtys, p_aggs, np, &out_fi))
        {
            mc->stats.covered_fns += 1u;
            mc->stats.covered_body_toks += fn->tok_count;
            mc->stats.total_ir_insts += mc->mod->funcs[out_fi].inst_count;
            mc->stats.total_ir_blocks += mc->mod->funcs[out_fi].block_count;
            ok = true;
        }
        else
        {
            mc->stats.refused_fns += 1u;
            mc->last_refusal = fc.refuse_msg;
            const uint8_t rc = fc.refused < WF_B1_REFUSE_COUNT ? fc.refused : WF_B1_REFUSE_UNSUPPORTED_EXPR;
            mc->last_refused = rc;
            mc->stats.refusal_counts[rc] += 1u;
            if (mc->log_refusals)
            {
                const char* const fnm = (const char*)wf_ident_ptr(eng, fn->name_id);
                const uint32_t flen = (uint32_t)eng->ident_str_len[fn->name_id];
                fprintf(stderr, "  [b1_sink_refuse] %.*s (toks=%u): code=%u (%s)\n",
                        (int)flen, fnm, fn->tok_count, (unsigned)rc,
                        fc.refuse_msg != NULL ? fc.refuse_msg : "?");
            }
        }
    }
    else
    {
        mc->stats.refused_fns += 1u;
        mc->stats.refusal_counts[WF_B1_REFUSE_OOM] += 1u;
    }

    mc->stats.total_fns += 1u;
    mc->stats.total_body_toks += fn->tok_count;
    tile->kind = saved_k;
    tile->data = saved_d;
    tile->count = saved_cnt;
    eng->tok_kind = saved_k;
    eng->tok_data = saved_d;
    return ok;
}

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
            while (mc.fn_work_head < mc.fn_work_tail)
            {
                const uint32_t fi = mc.fn_worklist[mc.fn_work_head++];
                (void)wf_b1_sink_lower_fn(&mc, fi);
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
