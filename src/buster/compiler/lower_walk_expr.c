// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The walk over the tokens of an expression, one text for both emitters (#6089). compiler/lower.c includes this file twice:
// with BUSTER_WF_WALK_IR 0 for -O0's micro-ops (wf_eval_expr), and in the optimizing driver with 1 for its IR (wf_sink_walk_expr).
//
// What stands outside `#if BUSTER_WF_WALK_IR` is the same for both: which token may stand where, precedence, and the limits. Inside is
// what an emitter does with it, and where it keeps a value that waits.
//
// Op-cache-locked, sentinel-terminated, zero-end-param single-pass Pratt expression evaluator (#5098).
// d_osp packs: osp[5:0] | comma_ok[6] | has_ol[7] | dst_reg[11:8] | vtop_cc[15:12] | reg_base[19:16] | cast_sp[23:20] | rel_p[31:24].
// tile->kind[expr_end] is guaranteed WF_TOK_RBRACE or WF_TOK_EOF -> ZERO `end` param, ZERO bounds branches!
// Where comma_ok, has_ol and reg_base's top bit, which a condition sets, are just BUSTER_WF_EXPR_UNUSED, nobody uses the value (#5741).

#if !BUSTER_WF_WALK_IR
static inline __attribute__((always_inline)) WfVal wf_expr_member(
    WfEngine* eng, WfVal vtop, uint32_t p, bool is_arrow, uint8_t sv, uint32_t* cursor)
{
    uint32_t mc = *cursor;
    const uint8_t base_reg = wf_val_reg(vtop);
    const WfVal mf = wf_member_lookup(eng, wf_val_struct_id(vtop), eng->tok_data[p + 1u]);
    const uint32_t need_ld = (uint32_t)(is_arrow && (vtop & BUSTER_WF_VAL_LVAL) != 0u);
    wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_LOAD_DISP, 3u, sv, base_reg, 0u, 0u, wf_val_disp(vtop)));
    mc += need_ld;
    // A member carries its displacement in the high word, with the register and stack bit clear.
    // Dot inherits all three. Arrow starts at the pointer in the base or the newly loaded register.
    // Thus the low bits do not overlap and the one add also sums displacements modulo 2^32.
    const WfVal dot_mask = UINT64_C(0xffffffff00000000) | BUSTER_WF_VAL_STACK | 15u;
    const WfVal inherited = vtop & (is_arrow ? UINT64_C(15) : dot_mask);
    vtop = mf + (need_ld ? sv : inherited);
    *cursor = mc;
    return vtop;
}

static inline __attribute__((always_inline)) WfVal wf_expr_binary(
    WfEngine* eng, WfVal lv, WfVal rv, uint32_t op_packed, uint32_t waiting, uint32_t vsp, uint32_t* state, uint32_t* cursor)
{
    uint32_t mc = *cursor;
    uint32_t d_osp = *state;
    WfVal vtop;
    do
    {
        const uint8_t target_reg = ((waiting) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
        const uint32_t lv_lo = (uint32_t)lv;
        const uint32_t rv_lo = (uint32_t)rv;
        const uint32_t lv_ty = lv_lo >> 8;
        const uint32_t rv_ty = rv_lo >> 8;
        const uint8_t tok = (uint8_t)((op_packed >> 9) & 0x3fu);
        if (tok == WF_TOK_ASSIGN)
        {
            const uint32_t lm = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
            const uint32_t rm = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? BUSTER_WF_TY_ARRAY : ~7u;
            const uint32_t lsz = (lv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (lv_ty & 3u);
            const uint32_t rsz = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rv_ty & 3u);
            const uint32_t r_imm_i32 = (uint32_t)(rv_ty == 2u) & (uint32_t)((rv_lo & BUSTER_WF_VAL_IMM) != 0u);
            const bool l_is_reg = (lv_lo & BUSTER_WF_VAL_LVAL) == 0u;
            const uint32_t w_bad = (uint32_t)(lsz == 3u) & (uint32_t)(rsz != 3u) & (1u - r_imm_i32);
            // An assignment's value is the converted one (#5741). A statement's has no user and needs no conversion.
            const uint32_t used = waiting | ((d_osp ^ BUSTER_WF_EXPR_UNUSED) & BUSTER_WF_EXPR_USES);
            const uint32_t n_bad = (uint32_t)(lsz < 2u) & ((uint32_t)l_is_reg | (uint32_t)(used != 0u));
            if (BUSTER_LIKELY(((lv_ty & lm) | (rv_ty & rm) | w_bad | n_bad) == 0u))
            {
                const uint32_t slot = ((d_osp >> 16) & 7u) + vsp;
                uint8_t sreg_v;
                if (l_is_reg)
                {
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
                const uint32_t tcls = (rv_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (rv_ty & 7u);
                const uint32_t load_lo = (r_imm_i32 != 0u && lsz == 3u)
                                             ? (WF_MOP_MOV_RI32 | (3u << 6))
                                             : wf_load_mop_lut[(((rv_lo >> 4) & 3u) << 3) | tcls];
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
                d_osp &= ~UINT32_C(0xf000);
                break;
            }
        }
        else
        {
        const uint32_t op_idx = op_packed & 15u;
        const uint32_t rv_op_sz = wf_binop_op64[op_idx | (rv_lo & 0x30u)];
        const bool is_cmp = (rv_op_sz & BUSTER_WF_BCMP) != 0u;
        const uint32_t l_info = wf_operand_class[lv_ty & 127u];
        const uint32_t r_info = wf_operand_class[rv_ty & 127u];
        const uint32_t l_eff = l_info & 7u;
        const uint32_t r_eff = r_info & 7u;
        const uint32_t pmask = is_cmp ? 0u : UINT32_MAX;
        const uint32_t bad_l = ((l_info | pmask) & lv_lo) & BUSTER_WF_BIN_CHECK;
        const uint32_t bad_r = ((r_info | pmask) & rv_lo) & BUSTER_WF_BIN_CHECK;
        // An immediate int has a narrow right type. It accounts for the only allowed width mismatch.
        const uint32_t r_imm32 = (uint32_t)((rv_lo & ((BUSTER_WF_TY_MASK << 8) | BUSTER_WF_VAL_IMM)) ==
                                             ((2u << 8) | BUSTER_WF_VAL_IMM));
        const uint32_t sz_bad = ((l_eff ^ r_eff) & 1u) & (r_imm32 ^ 1u);
        if (BUSTER_LIKELY(((rv_op_sz & 0x100u) | bad_l | bad_r | sz_bad) == 0u &&
                             (rv_lo & 0x210u) != 0x10u &&
                             ((lv_lo & rv_lo) & BUSTER_WF_VAL_IMM) == 0u &&
                             (rv_lo & 0x6fu) != (uint32_t)target_reg))
        {
            const bool cmp_reg_lv = is_cmp && ((lv_lo & 0x30u) == 0u);
            const uint8_t op_dst = cmp_reg_lv ? (uint8_t)(lv_lo & 15u) : target_reg;
            const uint32_t l_tcls = (l_info >> 3) & 7u;
            wf_store_mop32(eng, mc, wf_load_mop_lut[(((lv_lo >> 4) & 3u) << 3) | l_tcls] | ((uint32_t)target_reg << 8) | ((lv_lo & 15u) << 12), (uint32_t)(lv >> 32));
            mc += (uint32_t)(!cmp_reg_lv && ((lv_lo & 0x3fu) != (uint32_t)target_reg));
            const uint8_t cc = wf_cc_lut[((l_eff | r_eff) >> 2) & 1u][(op_idx - 3u) & 7u];
            const uint32_t sz_bit = (l_eff & 1u) << 6;
            const uint32_t is_uns_shr = (op_idx == 10u && (l_eff & 4u) != 0u) ? 1u : 0u;
            wf_store_mop32(eng, mc++, ((rv_op_sz & 0xffu) - is_uns_shr) | sz_bit | ((uint32_t)op_dst << 8) | ((rv_lo & 15u) << 12), (uint32_t)(rv >> 32));
            wf_mop_put(eng, mc, wf_mop_pack(WF_MOP_SETCC, 2u, target_reg, 0u, cc, 0u, 0));
            mc += (uint32_t)is_cmp;
            const uint32_t res_ty = is_cmp ? 2u : ((op_idx == 9u || op_idx == 10u) ? l_eff : (l_eff | r_eff));
            vtop = (uint64_t)target_reg | ((uint64_t)res_ty << 8);
            d_osp = (d_osp & ~UINT32_C(0xf000)) | (is_cmp ? ((uint32_t)cc << 12) : 0u);
            break;
        }
        }
        eng->expr_io[0] = lv;
        eng->expr_io[1] = (uint64_t)tok | ((uint64_t)target_reg << 8);
        eng->expr_io[2] = rv;
        eng->mop_count = mc;
        vtop = wf_expr_binop_io_cold(eng);
        mc = eng->mop_count;
        d_osp = (d_osp & ~UINT32_C(0xf000)) | ((uint32_t)eng->expr_io[3] << 12);
    }
    while (false);
    *cursor = mc;
    *state = d_osp;
    return vtop;
}

// Columns test tokens. Rows test different paths from a value to the end of its expression.
// Each source byte supplies a set of accepted roles. All eight paths are tested by one mask.
enum
{
    BUSTER_WF_PATH_VALUE = 1u,
    BUSTER_WF_PATH_NAME = 2u,
    BUSTER_WF_PATH_MEMBER = 4u,
    BUSTER_WF_PATH_BINARY = 8u,
    BUSTER_WF_PATH_END = 16u,
};

static const uint8_t wf_path_accept[64] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_PATH_VALUE | BUSTER_WF_PATH_NAME,
    [WF_TOK_INT] = BUSTER_WF_PATH_VALUE,
    [WF_TOK_DOT] = BUSTER_WF_PATH_MEMBER,
    [WF_TOK_ARROW] = BUSTER_WF_PATH_MEMBER,
    [WF_TOK_ASSIGN ... WF_TOK_SHR_ASSIGN] = BUSTER_WF_PATH_BINARY,
    [WF_TOK_BITOR ... WF_TOK_PERCENT] = BUSTER_WF_PATH_BINARY,
    [WF_TOK_EOF] = BUSTER_WF_PATH_END,
    [WF_TOK_RPAREN] = BUSTER_WF_PATH_END,
    [WF_TOK_RBRACE] = BUSTER_WF_PATH_END,
    [WF_TOK_RBRACKET] = BUSTER_WF_PATH_END,
    [WF_TOK_SEMI] = BUSTER_WF_PATH_END,
};

static inline __attribute__((always_inline)) uint32_t wf_expr_packet(const uint8_t* k)
{
    enum
    {
        V = BUSTER_WF_PATH_VALUE,
        N = BUSTER_WF_PATH_NAME,
        M = BUSTER_WF_PATH_MEMBER,
        B = BUSTER_WF_PATH_BINARY,
        E = BUSTER_WF_PATH_END,
    };
    static const uint8_t paths[8][8] __attribute__((aligned(64))) = {
        { V, B, V, E },
        { N, M, N, B, V, E },
        { V, B, N, M, N, E },
        { N, M, N, B, N, M, N, E },
        { V, E },
        { N, M, N, E },
        { 255 },
        { 255 },
    };
    uint64_t raw;
    __builtin_memcpy(&raw, k, sizeof(raw));
    const __m512i vk = _mm512_set1_epi64((long long)raw);
    const __mmask64 valid = _mm512_cmplt_epu8_mask(vk, _mm512_set1_epi8(64));
    const __m512i allowed = _mm512_maskz_permutexvar_epi8(valid, vk, _mm512_load_si512(wf_path_accept));
    __m512i rejected = _mm512_xor_si512(allowed, _mm512_set1_epi8(-1));
    __asm__("" : "+v"(rejected));
    return (uint32_t)_mm512_testn_epi64_mask(rejected, _mm512_load_si512(paths));
}

static inline __attribute__((always_inline)) WfVal wf_expr_packet_value(WfEngine* eng, uint32_t p, bool* ok)
{
    const uint32_t d = eng->tok_data[p];
    const bool id = eng->tok_kind[p] == WF_TOK_IDENT;
    const WfBind value = eng->binds[id ? d : 0u];
    const bool bad_member = eng->tok_kind[p + 1u] == WF_TOK_ARROW && (value & (BUSTER_WF_VAL_IMM | (BUSTER_WF_TY_ARRAY << 8))) != 0u;
    *ok &= !id || (wf_bind_is_fast(value) && !bad_member);
    return id ? value : wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)d);
}

static WfExprOut wf_eval_expr_action(WfEngine* eng, uint32_t p, uint32_t d_osp);

BUSTER_WF_HOT_BE_PM
static WfExprOut wf_expr_packet_emit(WfEngine* eng, uint32_t p, uint32_t d_osp, uint32_t path)
{
    const uint8_t* const kinds = eng->tok_kind;
    const uint32_t base = (d_osp >> 16) & 7u;
    const bool lmem = (path & 0x2au) != 0u;
    const bool rmem = (path & 0xcu) != 0u;
    const bool bin = (path & 0x0fu) != 0u;
    const uint32_t op = p + (lmem ? 3u : 1u);
    const uint32_t rp = op + 1u;
    uint32_t mc = eng->mop_count;
    bool ok = eng->expr_stk_top < BUSTER_WF_EXPR_STACK_CAP - 32u && base < 5u &&
              (d_osp & 0xff00003fu) == 0u && mc < BUSTER_WF_MOP_RING_CAP - 131u;
    WfVal left = wf_expr_packet_value(eng, p, &ok);
    WfVal right = bin ? wf_expr_packet_value(eng, rp, &ok) : 0u;
    WfExprOut out = { 0 };
    if (ok)
    {
        d_osp &= ~UINT32_C(0xf000);
        if (lmem)
        {
            left = wf_expr_member(eng, left, p + 1u, kinds[p + 1u] == WF_TOK_ARROW, wf_sreg[base], &mc);
        }
        WfVal result = left;
        if (bin)
        {
            if (BUSTER_UNLIKELY(((BUSTER_WF_PUSH_MOVE_REGS >> ((uint32_t)left & 0x2fu)) & 1u) != 0u))
            {
                const uint8_t nr = wf_sreg[base];
                wf_mop_put(eng, mc++, wf_mop_pack(WF_MOP_MOV_RR, 3u, nr, wf_val_reg(left), 0u, 0u, 0));
                left = (left & ~UINT64_C(15)) | (uint64_t)nr;
            }
            if (rmem)
            {
                right = wf_expr_member(eng, right, rp + 1u, kinds[rp + 1u] == WF_TOK_ARROW, wf_sreg[base + 1u], &mc);
            }
            const uint32_t packed = wf_op_lut32[kinds[op]] & ~UINT32_C(0x8000);
            result = wf_expr_binary(eng, left, right, packed, 0u, 0u, &d_osp, &mc);
        }
        eng->mop_count = mc;
        out = (WfExprOut){ .v = result, .next_p = bin ? rp + (rmem ? 3u : 1u) : op, .cc = (d_osp >> 12) & 15u };
    }
    else
    {
        out = wf_eval_expr_action(eng, p, d_osp);
    }
    return out;
}

BUSTER_WF_HOT_BE_PM
static WfExprOut wf_eval_expr(WfEngine* eng, uint32_t p, uint32_t d_osp)
{
    const uint32_t path = wf_expr_packet(eng->tok_kind + p);
    return path != 0u ? wf_expr_packet_emit(eng, p, d_osp, path) : wf_eval_expr_action(eng, p, d_osp);
}

#endif

#if BUSTER_WF_WALK_IR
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
#else
#define BUSTER_WF_WALK_FULL() wf_fail_cold(eng, "expression stack capacity exceeded")
#endif

#if BUSTER_WF_WALK_IR
__attribute__((noinline, section(".text.wf_opt_b1")))
static WfB1Val wf_sink_walk_expr(WfEngine* eng, uint32_t p, uint32_t d_osp)
#else
BUSTER_WF_HOT_BE_PM
static WfExprOut wf_eval_expr_action(WfEngine* eng, uint32_t p, uint32_t d_osp)
#endif
{
    const uint8_t* const restrict kinds = eng->tok_kind;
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
#else
    WfExprOut result;

    if (BUSTER_UNLIKELY(eng->expr_stk_top >= (BUSTER_WF_EXPR_STACK_CAP - 32u)))
    {
        wf_fail_cold(eng, "expression stack capacity exceeded");
        result = (WfExprOut){ .v = wf_val_pack((uint8_t)((d_osp >> 8) & 15u), 0u, wf_ty_scalar(2u, false), 0), .next_p = p, .cc = 0u };
    }
    else
    {
#endif
        uint32_t vsp = 0u;
        uint32_t otop = 0u;
#if !BUSTER_WF_WALK_IR
        const uint32_t sb = eng->expr_stk_top;
        uint32_t mc = eng->mop_count;
        WfVal vtop = wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 0);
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
#if !BUSTER_WF_WALK_IR
            if (BUSTER_UNLIKELY(mc >= (BUSTER_WF_MOP_RING_CAP - 128u)))
            {
                eng->mop_count = mc;
                wf_flush_mops_cold(eng);
                mc = eng->mop_count;
            }
#endif

            // 1. Atom (sentinel-terminated: WF_TOK_RBRACE / WF_TOK_EOF exits cleanly!)
#if BUSTER_WF_WALK_IR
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
#else
                if (BUSTER_LIKELY((uint32_t)(k - WF_TOK_IDENT) <= 1u))
                {
                    _Static_assert(WF_TOK_INT == WF_TOK_IDENT + 1u, "WF_TOK_IDENT and WF_TOK_INT must be adjacent");
                    const uint32_t d = eng->tok_data[p];
                    uint16_t pair;
                    __builtin_memcpy(&pair, &kinds[p], sizeof(pair));
                    d_osp &= ~UINT32_C(0xf000);
                    if (BUSTER_UNLIKELY(pair == (((uint32_t)WF_TOK_LPAREN << 8) | WF_TOK_IDENT)))
                    {
                        eng->expr_io[0] = (uint64_t)p;
                        eng->expr_io[2] = (uint64_t)d_osp;
                        eng->expr_io[3] = (uint64_t)vsp;
                        eng->mop_count = mc;
                        vtop = wf_eval_direct_call_hot(eng, d);
                        p = (uint32_t)eng->expr_io[0];
                        mc = eng->mop_count;
                        break;
                    }
                    const bool is_id = (k == WF_TOK_IDENT);
                    const WfBind bv = eng->binds[is_id ? d : 0u];
                    const WfVal imm_v = wf_val_pack(0u, BUSTER_WF_VAL_IMM, 2u, (int32_t)d);
                    vtop = is_id ? bv : imm_v;
                    if (BUSTER_UNLIKELY(is_id && !wf_bind_is_fast(bv)))
                    {
                        eng->mop_count = mc;
                        vtop = wf_leaf_warm(eng, p, wf_sreg[((d_osp >> 16) & 7u) + vsp]);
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
                            eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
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
#if BUSTER_WF_WALK_IR
            skip_atom = false;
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
#else
                // One action per following token. The high precedence band represents a postfix operand
                // which consumes the value in place. A ')' can expose this band after a reduction.
                uint8_t ik = kinds[p];
                uint32_t push_op = wf_op_lut32[ik];
                if (push_op == 0x1f0000u)
                {
                    const uint8_t pk = ik;
                    const uint8_t sv = wf_sreg[((d_osp >> 16) & 7u) + vsp];
                    d_osp &= ~UINT32_C(0xf000);
                    if (BUSTER_LIKELY(pk == WF_TOK_ARROW || pk == WF_TOK_DOT))
                    {
                        const bool is_arrow = (pk == WF_TOK_ARROW);
                        const uint32_t bad = (uint32_t)(is_arrow && ((uint32_t)vtop & (BUSTER_WF_VAL_IMM | (BUSTER_WF_TY_ARRAY << 8))) != 0u);
                        if (BUSTER_LIKELY(bad == 0u))
                        {
                            vtop = wf_expr_member(eng, vtop, p, is_arrow, sv, &mc);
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
                    continue;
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
                        ik = kinds[p];
                    }
                    while (ik == WF_TOK_RPAREN && d_osp >= 0x01000000u);
#if !BUSTER_WF_WALK_IR
                    push_op = wf_op_lut32[ik];
#endif
                }

#if BUSTER_WF_WALK_IR
                uint32_t push_op = wf_op_lut32[ik];
#endif
                if (BUSTER_LIKELY(push_op < 0x100000u))
                {
                    push_op |= (d_osp & 0xff000000u) & (0u - (uint32_t)(push_op != 0u));
                }
                else if (push_op == 0x1f0000u)
                {
                    push_op = (d_osp & 0xff000000u) | 0xf0000u;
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
                        vtop = tok == WF_TOK_ASSIGN                 ? wf_b1_store_to_lval(fc, lv, vtop)
                               : BUSTER_UNLIKELY(tok < WF_TOK_LOR) ? wf_b1_emit_assign(fc, tok, lv, vtop)
                                                                    : wf_b1_emit_binop(fc, tok, lv, vtop);
#else
                        vtop = wf_expr_binary(eng, eng->expr_vstk[sb + vsp], vtop, op_packed, push_op | otop, vsp, &d_osp, &mc);
#endif
                    }
                    else if (BUSTER_LIKELY((op_packed & 0x100u) != 0u))
                    {
#if BUSTER_WF_WALK_IR
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                        uint32_t cty = 0u;
                        uint32_t coty = 0u;
                        if (uop == 0xfeu)
                        {
                            d_osp -= 0x100000u;
                            const uint32_t cidx = cast_base + ((d_osp >> 20) & 15u);
                            cty = sink->cast_wty[cidx];
                            coty = sink->cast_oty[cidx];
                        }
                        vtop = wf_sink_eval_unary_or_cast(sink, uop, vtop, cty, coty);
#else
                        const uint8_t target_reg = ((push_op | otop) == 0u) ? (uint8_t)((d_osp >> 8) & 15u) : wf_sreg[((d_osp >> 16) & 7u) + vsp];
                        const uint8_t uop = (uint8_t)(op_packed & 0xffu);
                        const uint32_t rty = wf_val_type(vtop);
                        if (uop == WF_TOK_AMP && (vtop & BUSTER_WF_VAL_LVAL) != 0u &&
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

                if ((push_op & 0xffffu) == 0u)
                {
                    if (push_op != 0u)
                    {
                        continue;
                    }
                    done = true;
                    break;
                }
                p += 1u;
                if (BUSTER_UNLIKELY((push_op & 0x80u) != 0u))
                {
#if BUSTER_WF_WALK_IR
                    if (!wf_sink_sc_push(sink, &p, &vsp, &d_osp, &otop, sb, vtop, push_op))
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
#if !BUSTER_WF_WALK_IR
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
                    eng->mop_count = mc;
                    vtop = wf_expr_spill_vtop_io_cold(eng);
                    mc = eng->mop_count;
                }
#endif
#if BUSTER_WF_WALK_IR
                if (BUSTER_UNLIKELY(sb + vsp + 1u >= BUSTER_WF_EXPR_STACK_CAP ||
                                    (d_osp & 0x3fu) >= BUSTER_WF_EXPR_OSP_LIMIT ||
                                    sb + (d_osp & 0x3fu) >= BUSTER_WF_EXPR_STACK_CAP))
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
#else
                eng->expr_vstk[sb + vsp++] = vtop;
                eng->expr_ostk[sb + (d_osp & 0x3fu)] = otop;
                d_osp += (uint32_t)(otop != 0u);
#endif
                otop = push_op & ~UINT32_C(0x8000);
#if !BUSTER_WF_WALK_IR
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
#else
        eng->mop_count = mc;
        result = (WfExprOut){ .v = vtop, .next_p = p, .cc = (d_osp >> 12) & 15u };
    }
    return result;
}
#endif

#undef BUSTER_WF_WALK_FULL
#if BUSTER_WF_WALK_IR
#undef BUSTER_WF_WALK_LEAVE
#undef BUSTER_WF_WALK_RETURN
#undef BUSTER_WF_WALK_STOPPED
#endif
