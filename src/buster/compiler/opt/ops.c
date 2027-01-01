// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The typed operations of docs/wavefront-one-front-end.md as rows of the IR: what a front end's reader says to the optimizer. None of them
// knows a type of C. compiler/opt/b1.c includes this file.

// How a scalar is held.
typedef struct WfOpKind WfOpKind;
struct WfOpKind
{
    uint8_t ir_ty;
    bool is_unsigned; // or a pointer
    bool is_bool;     // what is converted to it is compared with 0
};

// x86-64 converts from signed 32- and 64-bit integers only, so a narrower or unsigned one is widened first. A 64-bit
// unsigned one above the signed range is halved, its lost bit kept sticky so that rounding is right, and doubled after.
// __int128 goes to __floatti*f and __floatunti*f (#5787).
BUSTER_WF_COLD
static uint32_t wf_b1_int_to_fp(WfB1FnCtx* fc, uint32_t val, uint8_t from, uint8_t to, bool is_unsigned)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint16_t fl = fc->fp_flags;
    const uint32_t bits = wf_ir_type_bits(from);
    uint32_t out = none;
    if (from == WF_IR_TY_I128)
    {
        out = wf_b1_emit_checked(fc, is_unsigned ? WF_IR_OP_UITOFP : WF_IR_OP_SITOFP, to,
                                 (uint16_t)(fl | BUSTER_WF_IR_F_IMPLICIT_HELPER), val, none, none, 0u, 0u, 0u);
    }
    else if (is_unsigned && bits == 64u)
    {
        const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
        const uint32_t one = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 1u);
        const uint32_t high = wf_b1_emit_icmp(fc, WF_IR_ICMP_SLT, val, zero);
        if (to == WF_IR_TY_F80)
        {
            // Exact: select 2^64 vs 0.0 before FADD so small inputs do not raise FE_INEXACT (#6579).
            const uint32_t f = wf_b1_emit_checked(fc, WF_IR_OP_SITOFP, to, fl, val, none, none, 0u, 0u, 0u);
            const uint32_t two64 = wf_b1_emit_pow2_cold(fc, to, 64u);
            const uint32_t fzero = wf_b1_emit_fconst(fc, to, 0u);
            const uint32_t add = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, to, 0u, high, two64, fzero, 0u, 0u, 0u);
            out = wf_b1_emit_checked(fc, WF_IR_OP_FADD, to, fl, f, add, none, 0u, 0u, 0u);
        }
        else
        {
            const uint32_t half = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I64, val, one);
            const uint32_t lost = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I64, val, one);
            const uint32_t sticky = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, half, lost);
            const uint32_t in = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, WF_IR_TY_I64, 0u, high, sticky, val, 0u, 0u, 0u);
            const uint32_t f = wf_b1_emit_checked(fc, WF_IR_OP_SITOFP, to, fl, in, none, none, 0u, 0u, 0u);
            const uint32_t twice = wf_b1_emit_checked(fc, WF_IR_OP_FADD, to, fl, f, f, none, 0u, 0u, 0u);
            out = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, to, 0u, high, twice, f, 0u, 0u, 0u);
        }
    }
    else
    {
        const uint8_t wide = is_unsigned && bits == 32u ? WF_IR_TY_I64 : WF_IR_TY_I32;
        const uint32_t in = bits < wf_ir_type_bits(wide) ? wf_b1_emit_op1(fc, is_unsigned ? WF_IR_OP_ZEXT : WF_IR_OP_SEXT, wide, val) : val;
        out = wf_b1_emit_checked(fc, WF_IR_OP_SITOFP, to, fl, in, none, none, 0u, 0u, 0u);
    }
    return out;
}

// The same the other way: a narrower or unsigned result comes from a wider signed one, and one of 2^63 or more is converted
// 2^63 lower.
BUSTER_WF_COLD
static uint32_t wf_b1_fp_to_int(WfB1FnCtx* fc, uint32_t val, uint8_t from, uint8_t to, bool is_unsigned)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint16_t fl = fc->fp_flags;
    const uint32_t bits = wf_ir_type_bits(to);
    uint32_t out = none;
    if (to == WF_IR_TY_I128)
    {
        out = wf_b1_emit_checked(fc, is_unsigned ? WF_IR_OP_FPTOUI : WF_IR_OP_FPTOSI, to,
                                 (uint16_t)(fl | BUSTER_WF_IR_F_IMPLICIT_HELPER), val, none, none, 0u, 0u, 0u);
    }
    else if (is_unsigned && bits == 64u)
    {
        const uint32_t limit = wf_b1_emit_pow2_cold(fc, from, 63u);
        const uint32_t fzero = wf_b1_emit_fconst(fc, from, 0u);
        const uint32_t top = wf_b1_emit_iconst(fc, WF_IR_TY_I64, UINT64_C(1) << 63);
        const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
        const uint32_t high = wf_b1_emit_checked(fc, WF_IR_OP_FCMP, WF_IR_TY_I1, fl, val, limit, none, WF_IR_FCMP_OGE, 0u, 0u);
        const uint32_t sub = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, from, 0u, high, limit, fzero, 0u, 0u, 0u);
        const uint32_t in = wf_b1_emit_checked(fc, WF_IR_OP_FSUB, from, fl, val, sub, none, 0u, 0u, 0u);
        const uint32_t i = wf_b1_emit_checked(fc, WF_IR_OP_FPTOSI, WF_IR_TY_I64, fl, in, none, none, 0u, 0u, 0u);
        const uint32_t flip = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, WF_IR_TY_I64, 0u, high, top, zero, 0u, 0u, 0u);
        out = wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, i, flip);
    }
    else
    {
        const uint8_t wide = bits == 64u || (is_unsigned && bits == 32u) ? WF_IR_TY_I64 : WF_IR_TY_I32;
        out = wf_b1_emit_checked(fc, WF_IR_OP_FPTOSI, wide, fl, val, none, none, 0u, 0u, 0u);
        out = bits < wf_ir_type_bits(wide) ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, to, out) : out;
    }
    return out;
}

// Value ID, which FROM_UNSIGNED describes if it's an integer, as one of kind TO.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_op_convert_cold(WfB1FnCtx* fc, uint32_t id, uint8_t from, bool from_unsigned, WfOpKind to)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint8_t ty = to.ir_ty;
    uint32_t out = id;
    const bool fenv = (fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) != 0u;
    if (to.is_bool)
    {
        const bool fp = wf_ir_type_is_fp(from);
        const uint32_t zero = from == WF_IR_TY_I1 ? none : fp ? wf_b1_emit_fconst(fc, from, 0u) : wf_b1_emit_iconst(fc, from, 0u);
        const uint32_t truth = from == WF_IR_TY_I1 ? id
                               : fp                ? wf_b1_emit_fcmp(fc, WF_IR_FCMP_UNE, id, zero)
                                                   : wf_b1_emit_icmp_name(fc, WF_IR_ICMP_NE, id, zero);
        out = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, truth);
    }
    else if (wf_ir_type_is_fp(from) && wf_ir_type_is_fp(ty))
    {
        WfReal a;
        WfRealFormat fa = WF_REAL_F64;
        if (!fenv && wf_b1_const_fp(fc->ssa, id, &a, &fa))
        {
            out = wf_b1_emit_fconst_real(fc, ty, wf_real_convert(fa, wf_b1_real_format(ty), a));
        }
        else
        {
            const uint8_t op = wf_ir_type_bits(ty) > wf_ir_type_bits(from) ? WF_IR_OP_FPEXT : WF_IR_OP_FPTRUNC;
            out = wf_b1_emit_checked(fc, op, ty, fc->fp_flags, id, none, none, 0u, 0u, 0u);
        }
    }
    else if (wf_ir_type_is_int(from) && wf_ir_type_is_fp(ty))
    {
        uint64_t iv = 0u;
        uint64_t lo = 0u;
        uint64_t hi = 0u;
        if (!fenv && wf_b1_const_int(fc->ssa, id, &iv))
        {
            const __int128 s = from_unsigned ? (__int128)(unsigned __int128)iv : (__int128)wf_b1_sext(iv, wf_ir_type_bits(from));
            out = wf_b1_emit_fconst_real(fc, ty, wf_real_from_int(wf_b1_real_format(ty), s, from_unsigned));
        }
        else if (!fenv && from == WF_IR_TY_I128 && wf_b1_const_i128_pair(fc->ssa, id, &lo, &hi))
        {
            const __int128 s = (__int128)(((unsigned __int128)hi << 64) | (unsigned __int128)lo);
            out = wf_b1_emit_fconst_real(fc, ty, wf_real_from_int(wf_b1_real_format(ty), s, from_unsigned));
        }
        else
        {
            out = wf_b1_int_to_fp(fc, id, from, ty, from_unsigned);
        }
    }
    else if (wf_ir_type_is_fp(from) && wf_ir_type_is_int(ty))
    {
        WfReal a;
        WfRealFormat fa = WF_REAL_F64;
        __int128 iv = 0;
        if (!fenv && wf_b1_const_fp(fc->ssa, id, &a, &fa) &&
            wf_real_to_int(fa, a, wf_ir_type_bits(ty), to.is_unsigned, &iv))
        {
            const unsigned __int128 uv = (unsigned __int128)iv;
            out = ty == WF_IR_TY_I128 ? wf_b1_emit_iconst128_pair_cold(fc, (uint64_t)uv, (uint64_t)(uv >> 64))
                                      : wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, (uint64_t)wf_b1_sext((uint64_t)uv, wf_ir_type_bits(ty)));
        }
        else
        {
            out = wf_b1_fp_to_int(fc, id, from, ty, to.is_unsigned);
        }
    }
    else if (from == WF_IR_TY_PTR && wf_ir_type_is_int(ty))
    {
        uint64_t ptr = 0u;
        if (wf_b1_const_ptr(fc->ssa, id, &ptr))
        {
            out = ty == WF_IR_TY_I128 ? wf_b1_emit_iconst128_pair_cold(fc, ptr, 0u)
                                      : wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, (uint64_t)wf_b1_sext(ptr, wf_ir_type_bits(ty)));
        }
        else
        {
            const bool wide = ty == WF_IR_TY_I128;
            out = wf_b1_emit_checked(fc, WF_IR_OP_PTRTOINT, wide ? WF_IR_TY_I64 : ty, 0u, id, none, none, 0u, 0u, 0u);
            out = wide ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, ty, out) : out;
        }
    }
    else if (wf_ir_type_bytes(from) != 0u && wf_ir_type_bytes(from) == wf_ir_type_bytes(ty))
    {
        out = wf_b1_emit_checked(fc, WF_IR_OP_BITCAST, ty, 0u, id, none, none, 0u, 0u, 0u);
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported IR type conversion");
    }
    return out;
}

static inline uint32_t wf_op_convert(WfB1FnCtx* fc, uint32_t id, bool from_unsigned, WfOpKind to)
{
    const uint8_t from = wf_opt_ssa_val_ty(fc->ssa, id);
    const bool to_pointer = to.ir_ty == WF_IR_TY_PTR && wf_ir_type_is_int(from);
    const uint8_t ty = to_pointer ? WF_IR_TY_I64 : to.ir_ty;
    const bool uns = from_unsigned || from == WF_IR_TY_I1;
    uint32_t out = id;
    if (to.ir_ty == WF_IR_TY_VOID || (from == ty && !to.is_bool && !to_pointer))
    {
        // It is one.
    }
    else if (BUSTER_LIKELY(!to.is_bool && wf_ir_type_is_int(from) && wf_ir_type_is_int(ty)))
    {
        const uint8_t op = ty < from ? WF_IR_OP_TRUNC : uns ? WF_IR_OP_ZEXT : WF_IR_OP_SEXT;
        out = ty == from ? id : wf_b1_emit_op1(fc, op, ty, id);
        out = to_pointer ? wf_b1_emit_checked(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, out, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u) : out;
    }
    else
    {
        out = wf_op_convert_cold(fc, id, from, uns, to);
    }
    return out;
}

// The IR's operation or condition for each operator from `|` to `%`, for signed and unsigned integers and for floating values.
static const uint8_t wf_op_rows[3][WF_TOK_PERCENT - WF_TOK_BITOR + 1u] = {
    { WF_IR_OP_OR, WF_IR_OP_XOR, WF_IR_OP_AND, WF_IR_ICMP_EQ, WF_IR_ICMP_NE, WF_IR_ICMP_SLT, WF_IR_ICMP_SLE, WF_IR_ICMP_SGT, WF_IR_ICMP_SGE,
      WF_IR_OP_SHL, WF_IR_OP_ASHR, WF_IR_OP_ADD, WF_IR_OP_SUB, WF_IR_OP_MUL, WF_IR_OP_SDIV, WF_IR_OP_SREM },
    { WF_IR_OP_OR, WF_IR_OP_XOR, WF_IR_OP_AND, WF_IR_ICMP_EQ, WF_IR_ICMP_NE, WF_IR_ICMP_ULT, WF_IR_ICMP_ULE, WF_IR_ICMP_UGT, WF_IR_ICMP_UGE,
      WF_IR_OP_SHL, WF_IR_OP_LSHR, WF_IR_OP_ADD, WF_IR_OP_SUB, WF_IR_OP_MUL, WF_IR_OP_UDIV, WF_IR_OP_UREM },
    { 0u, 0u, 0u, WF_IR_FCMP_OEQ, WF_IR_FCMP_UNE, WF_IR_FCMP_OLT, WF_IR_FCMP_OLE, WF_IR_FCMP_OGT, WF_IR_FCMP_OGE,
      0u, 0u, WF_IR_OP_FADD, WF_IR_OP_FSUB, WF_IR_OP_FMUL, WF_IR_OP_FDIV, 0u },
};

static inline bool wf_op_compares(uint8_t tok)
{
    return (uint32_t)(tok - WF_TOK_EQ) < 6u;
}

// `L TOK R` on two integers or pointers of one kind. A comparison gives an i1.
static inline __attribute__((always_inline)) uint32_t wf_op_binary(WfB1FnCtx* fc, uint8_t tok, WfOpKind kind, uint32_t l, uint32_t r)
{
    const uint8_t op = wf_op_rows[kind.is_unsigned][tok - WF_TOK_BITOR];
    const bool overflows = tok == WF_TOK_SHL || (uint32_t)(tok - WF_TOK_PLUS) < 3u;
    return wf_op_compares(tok)                                    ? wf_b1_emit_icmp(fc, op, l, r)
           : BUSTER_UNLIKELY(overflows && fc->int_flags != 0u) ? wf_b1_emit_int(fc, op, kind.ir_ty, fc->int_flags, l, r)
                                                                 : wf_b1_emit_op2(fc, op, kind.ir_ty, l, r);
}

// The same, also for floating values and for integers that a function of libgcc divides.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_op_binary_cold(WfB1FnCtx* fc, uint8_t tok, WfOpKind kind, uint32_t l, uint32_t r)
{
    const bool fp = wf_ir_type_is_fp(kind.ir_ty);
    const uint8_t op = wf_op_rows[2][tok - WF_TOK_BITOR];
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    uint32_t out = none;
    if (fp && wf_op_compares(tok))
    {
        const uint32_t sig = (fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) != 0u && tok >= WF_TOK_LT && tok <= WF_TOK_GE
                                 ? BUSTER_WF_IR_FCMP_SIGNAL
                                 : 0u;
        out = wf_b1_emit_fcmp(fc, (uint32_t)op | sig, l, r);
    }
    else if (fp)
    {
        WfReal a;
        WfReal b;
        WfRealFormat fa = WF_REAL_F64;
        WfRealFormat fb = WF_REAL_F64;
        if ((fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) == 0u && wf_b1_const_fp(fc->ssa, l, &a, &fa) &&
            wf_b1_const_fp(fc->ssa, r, &b, &fb) && fa == fb && op >= WF_IR_OP_FADD && op <= WF_IR_OP_FDIV)
        {
            const WfRealOp rop = (WfRealOp)(op - WF_IR_OP_FADD);
            out = wf_b1_emit_fconst_real(fc, kind.ir_ty, wf_real_binary(fa, rop, a, b));
        }
        else
        {
            const WfB1SinkCtx* const sink = fc->opt != NULL ? (const WfB1SinkCtx*)fc->opt->b1_sink : NULL;
            const uint32_t expression = fc->fn_desc != NULL && fc->fn_desc->spmd != NULL && sink != NULL && sink->expr_depth != 0u
                                            ? sink->expression[sink->expr_depth]
                                            : 0u;
            out = wf_b1_emit_checked(fc, op, kind.ir_ty, fc->fp_flags, l, r, none, 0u, 0u, expression);
        }
    }
    else if (kind.ir_ty == WF_IR_TY_I128 && (tok == WF_TOK_SLASH || tok == WF_TOK_PERCENT))
    {
        out = wf_b1_emit_int(fc, wf_op_rows[kind.is_unsigned][tok - WF_TOK_BITOR], kind.ir_ty, BUSTER_WF_IR_F_IMPLICIT_HELPER, l, r);
    }
    else if (wf_op_compares(tok))
    {
        out = wf_b1_emit_icmp_name(fc, wf_op_rows[kind.is_unsigned][tok - WF_TOK_BITOR], l, r);
    }
    else
    {
        out = wf_op_binary(fc, tok, kind, l, r);
    }
    return out;
}

// Pointer P moved by INDEX, an i64, times SIZE bytes, or back.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_op_step(WfB1FnCtx* fc, uint32_t p, uint32_t index, uint32_t size, bool back)
{
    index = size == 1u ? index : wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, index, wf_b1_emit_iconst(fc, WF_IR_TY_I64, size));
    index = back ? wf_b1_emit_op1(fc, WF_IR_OP_NEG, WF_IR_TY_I64, index) : index;
    return wf_b1_emit_op2(fc, WF_IR_OP_PTRADD, WF_IR_TY_PTR, p, index);
}

// How many times SIZE bytes pointer P is behind Q, as an i64.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_op_distance(WfB1FnCtx* fc, uint32_t p, uint32_t q, uint32_t size)
{
    uint64_t pv = 0u;
    uint64_t qv = 0u;
    const uint32_t pi = wf_b1_const_ptr(fc->ssa, p, &pv) ? wf_b1_emit_iconst(fc, WF_IR_TY_I64, pv)
                                                         : wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, p);
    const uint32_t qi = wf_b1_const_ptr(fc->ssa, q, &qv) ? wf_b1_emit_iconst(fc, WF_IR_TY_I64, qv)
                                                         : wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, q);
    const uint32_t bytes = wf_b1_emit_op2(fc, WF_IR_OP_SUB, WF_IR_TY_I64, pi, qi);
    // Nothing is left over between two elements of one array, and C says nothing about other pointers.
    return size == 1u ? bytes : wf_b1_emit_int(fc, WF_IR_OP_SDIV, WF_IR_TY_I64, BUSTER_WF_IR_F_EXACT, bytes, wf_b1_emit_iconst(fc, WF_IR_TY_I64, size));
}
