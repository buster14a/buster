// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// B1's lowering of GNU C's vectors (#5994).
//   - A vector of 16 bytes is one value, a v128, in a vector register. One of any other size is an aggregate in memory, which
//     System V's classes pass as -O0 does, and is computed in pieces of 16 bytes or, when it has fewer, in one piece of its own
//     size in the low lanes of a v128.
//   - Operations are instructions of baseline x86-64 (enum WfOptVec). What it has no instruction for is made of others here:
//     products of 8, 32 and 64 bits, unsigned and 64-bit comparisons, shifts of bytes and signed 64-bit ones to the right.
//     Division, remainder and a shift by another count in each lane go lane by lane, in general registers.
//   - Signed lanes wrap, as clang's do.
// compiler/opt/b1.c includes this file.
#pragma once

// A vector type: its size and its lanes' type and size, both in bytes.
typedef struct WfB1VecTy WfB1VecTy;
struct WfB1VecTy
{
    uint32_t wty;
    uint32_t size;
    uint32_t lane_wty;
    uint32_t lane;
    bool fp;
    bool is_unsigned;
};

// An operand: one v128 for every piece, or the vector at PTR, whose loads take FLAGS.
typedef struct WfB1VecSrc WfB1VecSrc;
struct WfB1VecSrc
{
    uint32_t id;
    uint32_t ptr;
    uint16_t flags;
};

BUSTER_WF_COLD
static WfB1VecTy wf_b1_vec_ty(WfB1FnCtx* fc, uint32_t wty)
{
    const uint32_t lane_wty = wf_vec_elem_ty(fc->eng, wty);
    const WfB1VecTy t = {
        .wty = wty,
        .size = wf_type_byte_size(fc->eng, wty),
        .lane_wty = lane_wty,
        .lane = wf_type_byte_size(fc->eng, lane_wty),
        .fp = wf_ty_is_float(lane_wty),
        .is_unsigned = wf_b1_wfty_is_unsigned(lane_wty),
    };
    const bool fits = t.size != 0u && (t.size & (t.size - 1u)) == 0u && t.lane != 0u && t.lane <= 16u && t.lane <= t.size;
    if (!fits || wf_ty_is_bool(lane_wty) || wf_ty_is_x87(lane_wty) || wf_ty_is_float128(lane_wty) || (t.fp && t.lane != 4u && t.lane != 8u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector of lanes that are no integer, float or double");
    }
    return t;
}

// ---------------------------------------------------------------------------
// 1. Values
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static uint32_t wf_b1_vec1(WfB1FnCtx* fc, uint32_t what, uint32_t imm, uint8_t ty, uint32_t a)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    return wf_b1_emit_checked(fc, WF_IR_OP_VEC_UN, ty, 0u, a, none, none, wf_ir_aux_pack(wf_ir_vec_pack(what, imm), 0u), 0u, 0u);
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec2i(WfB1FnCtx* fc, uint32_t what, uint32_t imm, uint32_t a, uint32_t b)
{
    return wf_b1_emit_checked(fc, WF_IR_OP_VEC_BIN, WF_IR_TY_V128, 0u, a, b, BUSTER_WF_IR_VAL_NONE,
                              wf_ir_aux_pack(wf_ir_vec_pack(what, imm), 0u), 0u, 0u);
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec2(WfB1FnCtx* fc, uint32_t what, uint32_t a, uint32_t b)
{
    return wf_b1_vec2i(fc, what, 0u, a, b);
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_shuffle(WfB1FnCtx* fc, uint32_t imm, uint32_t a)
{
    return wf_b1_vec1(fc, WF_VEC_PSHUFD, imm, WF_IR_TY_V128, a);
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_const(WfB1FnCtx* fc, uint64_t lo, uint64_t hi)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t count = ssa->const_pool_count;
    const uint32_t first = count > 8u ? count - 8u : 0u;
    uint32_t at = first;
    while (at < count && (ssa->const_pool[at].lo != lo || ssa->const_pool[at].hi != hi))
    {
        at += 1u;
    }
    uint32_t id = none;
    if (at == count && count >= ssa->const_pool_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many vector constants");
    }
    else
    {
        if (at == count)
        {
            ssa->const_pool[at] = (WfOptConst128){ .lo = lo, .hi = hi };
            ssa->const_pool_count += 1u;
        }
        id = wf_b1_emit_checked(fc, WF_IR_OP_FCONST, WF_IR_TY_V128, 0u, none, none, none, wf_ir_aux_pack(at, 0u), 0u, 0u);
    }
    return id;
}

// VALUE's low LANE bytes in every lane of 8 bytes.
static uint64_t wf_b1_vec_repeat(uint64_t value, uint32_t lane)
{
    static const uint64_t ones[9] = {
        [1] = UINT64_C(0x0101010101010101),
        [2] = UINT64_C(0x0001000100010001),
        [4] = UINT64_C(0x0000000100000001),
        [8] = 1u,
    };
    const uint64_t mask = lane < 8u ? (UINT64_C(1) << (8u * lane)) - 1u : UINT64_MAX;
    return (value & mask) * ones[lane];
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_const_lanes(WfB1FnCtx* fc, uint64_t value, uint32_t lane)
{
    const uint64_t word = wf_b1_vec_repeat(value, lane);
    return wf_b1_vec_const(fc, word, word);
}

// Whether ID is an integer, float or double constant, and its bits.
BUSTER_WF_COLD
static bool wf_b1_vec_const_bits(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* bits)
{
    const bool fp = id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_FCONST && !wf_ir_fconst_is_pooled(ssa->draft_inst[id].ty);
    bool is = fp;
    if (fp)
    {
        *bits = ssa->draft_aux[id].imm_u64;
    }
    else
    {
        is = wf_b1_const_int(ssa, id, bits);
    }
    return is;
}

// An integer lane of LANE bytes, at most 8, as an I32 or, for 8, an I64, without its sign.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_word(WfB1FnCtx* fc, uint32_t id, uint32_t lane)
{
    return lane < 4u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I32, id) : id;
}

// The lane value ID in every lane.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_splat(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t id)
{
    uint64_t bits = 0u;
    uint32_t v = id;
    if (!wf_b1_ok(fc))
    {
        v = BUSTER_WF_IR_VAL_NONE;
    }
    else if (t->lane == 16u)
    {
        v = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_V128, id);
    }
    else if (wf_b1_vec_const_bits(fc->ssa, id, &bits))
    {
        v = wf_b1_vec_const_lanes(fc, bits, t->lane);
    }
    else
    {
        if (t->lane < 4u)
        {
            const uint32_t ones = wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint32_t)wf_b1_vec_repeat(1u, t->lane));
            v = wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I32, wf_b1_vec_word(fc, id, t->lane), ones);
        }
        v = wf_b1_vec1(fc, t->fp ? WF_VEC_FROM_FP : WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, v);
        v = wf_b1_vec_shuffle(fc, t->lane == 8u ? 0x44u : 0u, v);
    }
    return v;
}

// A temporary object of T's size. Vectors are read and written 16 bytes at a time, and nothing in the program can see its address, so
// it has no greater alignment.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_temp(WfB1FnCtx* fc, const WfB1VecTy* t)
{
    const uint32_t ptr = wf_b1_ok(fc) ? wf_opt_ssa_emit_stack(fc->ssa, t->size, 16u) : BUSTER_WF_IR_VAL_NONE;
    if (ptr == BUSTER_WF_IR_VAL_NONE)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for a temporary vector");
    }
    return ptr;
}

// Where the vector V of type T is: its own object, or a temporary one with its value.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_address(WfB1FnCtx* fc, const WfB1VecTy* t, WfB1Val v)
{
    uint32_t ptr = BUSTER_WF_IR_VAL_NONE;
    if (!wf_b1_ok(fc))
    {
        // No object.
    }
    else if (wf_b1_v_kind(v) == WF_B1_V_SSA && t->size == 16u)
    {
        ptr = wf_b1_vec_temp(fc, t);
        (void)wf_b1_emit_store(fc, 0u, ptr, wf_b1_v_id(v), 0u, wf_ir_meta_pack(16u, 0u));
    }
    else if (wf_b1_v_kind(v) == WF_B1_V_SSA)
    {
        ptr = wf_b1_vec_temp(fc, t);
        (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, ptr, wf_b1_v_id(v), BUSTER_WF_IR_VAL_NONE,
                                 wf_ir_aux_pack(t->size, BUSTER_WF_IR_PIECE), 0u, wf_ir_meta_pack(16u, 0u));
    }
    else
    {
        ptr = wf_b1_addr_of(fc, v);
    }
    return ptr;
}

// N bytes at PTR + OFF, 1 to 16, in the low lanes of a v128 with zeros above them.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_load(WfB1FnCtx* fc, uint32_t ptr, uint32_t off, uint32_t n, uint16_t flags)
{
    const uint8_t ty = n == 16u ? WF_IR_TY_V128 : n == 8u ? WF_IR_TY_I64 : n == 4u ? WF_IR_TY_I32 : n == 2u ? WF_IR_TY_I16 : WF_IR_TY_I8;
    const uint32_t at = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)off);
    const uint32_t v = wf_b1_emit_load(fc, ty, flags, at, 0u, wf_ir_meta_pack(1u, 0u));
    return n == 16u || !wf_b1_ok(fc) ? v : wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, wf_b1_vec_word(fc, v, n));
}

// V's low N bytes to PTR + OFF.
BUSTER_WF_COLD
static void wf_b1_vec_store(WfB1FnCtx* fc, uint32_t ptr, uint32_t off, uint32_t n, uint32_t v)
{
    const uint32_t at = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)off);
    uint32_t x = v;
    if (n != 16u && wf_b1_ok(fc))
    {
        x = wf_b1_vec1(fc, WF_VEC_TO_INT, 0u, n == 8u ? WF_IR_TY_I64 : WF_IR_TY_I32, v);
        x = n < 4u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, n == 2u ? WF_IR_TY_I16 : WF_IR_TY_I8, x) : x;
    }
    (void)wf_b1_emit_store(fc, 0u, at, x, 0u, wf_ir_meta_pack(1u, 0u));
}

// The operand V, a vector of T's size or a scalar that every lane takes.
BUSTER_WF_COLD
static WfB1VecSrc wf_b1_vec_src(WfB1FnCtx* fc, const WfB1VecTy* t, WfB1Val v)
{
    WfB1VecSrc s = { .id = BUSTER_WF_IR_VAL_NONE, .ptr = BUSTER_WF_IR_VAL_NONE, .flags = 0u };
    const uint32_t wty = wf_ty_strip_bitfield(v.wf_ty);
    if (!wf_ty_is_vector(fc->eng, wty) && wf_b1_cast_invalid(fc, v, t->lane_wty))
    {
        // An error.
    }
    else if (!wf_ty_is_vector(fc->eng, wty))
    {
        s.id = wf_b1_vec_splat(fc, t, wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, v), wty, t->lane_wty));
    }
    else if (wf_type_byte_size(fc->eng, wty) != t->size)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "vectors of two sizes");
    }
    else if (t->size == 16u)
    {
        s.id = wf_b1_materialize_rval(fc, v);
    }
    else
    {
        s.ptr = wf_b1_vec_address(fc, t, v);
        s.flags = (uint16_t)(wf_b1_v_mfl(v) & BUSTER_WF_IR_F_VOLATILE);
    }
    return s;
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_piece(WfB1FnCtx* fc, const WfB1VecSrc* s, uint32_t off, uint32_t n)
{
    return s->ptr == BUSTER_WF_IR_VAL_NONE ? s->id : wf_b1_vec_load(fc, s->ptr, off, n, s->flags);
}

// Where a result of type T goes: nowhere for one of 16 bytes, which is a value.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_open(WfB1FnCtx* fc, const WfB1VecTy* t)
{
    return t->size == 16u ? BUSTER_WF_IR_VAL_NONE : wf_b1_vec_temp(fc, t);
}

BUSTER_WF_COLD
static WfB1Val wf_b1_vec_close(uint32_t ptr, uint32_t id, uint32_t wty)
{
    return ptr == BUSTER_WF_IR_VAL_NONE ? wf_b1_make_rval(id, wty, 0u) : wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, 0, wty, 0u, 0u);
}

// ---------------------------------------------------------------------------
// 2. Lane by lane
// ---------------------------------------------------------------------------

static uint8_t wf_b1_vec_lane_ir(uint32_t lane)
{
    return lane == 1u ? WF_IR_TY_I8 : lane == 2u ? WF_IR_TY_I16 : lane == 4u ? WF_IR_TY_I32 : lane == 8u ? WF_IR_TY_I64 : WF_IR_TY_I128;
}

// The operation of two scalars that TOK is on T's integer lanes.
static uint8_t wf_b1_vec_scalar_op(const WfB1VecTy* t, uint8_t tok)
{
    uint8_t op = WF_IR_OP_INVALID;
    switch (tok)
    {
        case WF_TOK_PLUS: op = WF_IR_OP_ADD; break;
        case WF_TOK_MINUS: op = WF_IR_OP_SUB; break;
        case WF_TOK_SLASH: op = t->is_unsigned ? WF_IR_OP_UDIV : WF_IR_OP_SDIV; break;
        case WF_TOK_PERCENT: op = t->is_unsigned ? WF_IR_OP_UREM : WF_IR_OP_SREM; break;
        case WF_TOK_SHL: op = WF_IR_OP_SHL; break;
        case WF_TOK_SHR: op = t->is_unsigned ? WF_IR_OP_LSHR : WF_IR_OP_ASHR; break;
        default: break;
    }
    return op;
}

// The integer lanes of A and B, a piece of N bytes, through general registers. A lane narrower than 32 bits is computed in 32,
// with its own sign, and the 8 bytes of a half are put together from its lanes.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_by_lane(WfB1FnCtx* fc, const WfB1VecTy* t, uint8_t tok, uint32_t n, uint32_t a, uint32_t b)
{
    const uint8_t op = wf_b1_vec_scalar_op(t, tok);
    const uint32_t bits = 8u * t->lane;
    const uint8_t lane_ty = wf_b1_vec_lane_ir(t->lane);
    const uint8_t ty = t->lane < 4u ? (uint8_t)WF_IR_TY_I32 : lane_ty;
    const uint8_t widen = t->is_unsigned ? WF_IR_OP_ZEXT : WF_IR_OP_SEXT;
    const uint32_t per_half = t->lane < 8u ? (n < 8u ? n : 8u) / t->lane : 1u;
    uint32_t half[2] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
    if (op == WF_IR_OP_INVALID || (t->lane == 16u && op != WF_IR_OP_ADD && op != WF_IR_OP_SUB))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector operator on lanes of this type");
    }
    for (uint32_t h = 0u; h < (n == 16u ? 2u : 1u) && t->lane < 16u && wf_b1_ok(fc); h += 1u)
    {
        const uint32_t x = wf_b1_vec1(fc, WF_VEC_TO_INT, 0u, WF_IR_TY_I64, h != 0u ? wf_b1_vec_shuffle(fc, 0xEEu, a) : a);
        const uint32_t y = wf_b1_vec1(fc, WF_VEC_TO_INT, 0u, WF_IR_TY_I64, h != 0u ? wf_b1_vec_shuffle(fc, 0xEEu, b) : b);
        for (uint32_t k = 0u; k < per_half && wf_b1_ok(fc); k += 1u)
        {
            uint32_t in[2] = { x, y };
            const uint32_t at = wf_b1_emit_iconst(fc, WF_IR_TY_I64, bits * k);
            for (uint32_t i = 0u; i < 2u; i += 1u)
            {
                in[i] = k != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I64, in[i], at) : in[i];
                in[i] = t->lane < 8u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, lane_ty, in[i]) : in[i];
                in[i] = t->lane < 4u ? wf_b1_emit_op1(fc, widen, ty, in[i]) : in[i];
            }
            uint32_t r = wf_b1_emit_op2(fc, op, ty, in[0], in[1]);
            r = t->lane < 4u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, lane_ty, r) : r;
            r = t->lane < 8u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, r) : r;
            r = k != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I64, r, at) : r;
            half[h] = k != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, half[h], r) : r;
        }
    }
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc) && t->lane == 16u)
    {
        const uint32_t x = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, a);
        const uint32_t y = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, b);
        out = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_V128, wf_b1_emit_op2(fc, op, WF_IR_TY_I128, x, y));
    }
    else if (wf_b1_ok(fc))
    {
        out = wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, half[0]);
        out = n == 16u ? wf_b1_vec2(fc, WF_VEC_PUNPCKLQDQ, out, wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, half[1])) : out;
    }
    return out;
}

// ---------------------------------------------------------------------------
// 3. Operators
// ---------------------------------------------------------------------------

// log2 of a lane's size, which orders the instructions for lanes of 1, 2, 4 and 8 bytes in enum WfOptVec.
static uint32_t wf_b1_vec_log2(const WfB1VecTy* t)
{
    return (uint32_t)__builtin_ctz(t->lane);
}

_Static_assert(WF_VEC_PADDQ == WF_VEC_PADDB + 3 && WF_VEC_PSUBQ == WF_VEC_PSUBB + 3 && WF_VEC_PCMPEQD == WF_VEC_PCMPEQB + 2 &&
                   WF_VEC_PCMPGTD == WF_VEC_PCMPGTB + 2 && WF_VEC_PSLLQ == WF_VEC_PSLLW + 2 && WF_VEC_PSRLQ == WF_VEC_PSRLW + 2 &&
                   WF_VEC_PSRAD == WF_VEC_PSRAW + 1 && WF_VEC_ADDPD == WF_VEC_ADDPS + 1 && WF_VEC_SUBPD == WF_VEC_SUBPS + 1 &&
                   WF_VEC_MULPD == WF_VEC_MULPS + 1 && WF_VEC_DIVPD == WF_VEC_DIVPS + 1 && WF_VEC_CMPPD == WF_VEC_CMPPS + 1,
               "the instructions for one operation are in the order of their lanes' sizes");

// An integer product, of which each lane keeps its low half.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_mul(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t a, uint32_t b)
{
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (t->lane == 2u)
    {
        r = wf_b1_vec2(fc, WF_VEC_PMULLW, a, b);
    }
    else if (t->lane == 1u)
    {
        // The even bytes' products are the low bytes of the 16-bit ones, and so are the odd bytes', which are shifted down first.
        const uint32_t eight = wf_b1_vec_const(fc, 8u, 0u);
        const uint32_t even = wf_b1_vec2(fc, WF_VEC_PAND, wf_b1_vec2(fc, WF_VEC_PMULLW, a, b), wf_b1_vec_const_lanes(fc, 0xFFu, 2u));
        const uint32_t odd = wf_b1_vec2(fc, WF_VEC_PMULLW, wf_b1_vec2(fc, WF_VEC_PSRLW, a, eight), wf_b1_vec2(fc, WF_VEC_PSRLW, b, eight));
        r = wf_b1_vec2(fc, WF_VEC_POR, wf_b1_vec2(fc, WF_VEC_PSLLW, odd, eight), even);
    }
    else if (t->lane == 4u)
    {
        // The even lanes' products and the odd lanes', in 64 bits each; then their low halves in turn.
        const uint32_t even = wf_b1_vec2(fc, WF_VEC_PMULUDQ, a, b);
        const uint32_t odd = wf_b1_vec2(fc, WF_VEC_PMULUDQ, wf_b1_vec_shuffle(fc, 0xF5u, a), wf_b1_vec_shuffle(fc, 0xF5u, b));
        r = wf_b1_vec2(fc, WF_VEC_PUNPCKLDQ, wf_b1_vec_shuffle(fc, 0x08u, even), wf_b1_vec_shuffle(fc, 0x08u, odd));
    }
    else if (t->lane == 8u)
    {
        // The low halves' product, and the two cross products in its high half.
        const uint32_t x = wf_b1_vec2(fc, WF_VEC_PMULUDQ, wf_b1_vec_shuffle(fc, 0xF5u, a), b);
        const uint32_t y = wf_b1_vec2(fc, WF_VEC_PMULUDQ, wf_b1_vec_shuffle(fc, 0xF5u, b), a);
        const uint32_t cross = wf_b1_vec2(fc, WF_VEC_PSLLQ, wf_b1_vec2(fc, WF_VEC_PADDQ, x, y), wf_b1_vec_const(fc, 32u, 0u));
        r = wf_b1_vec2(fc, WF_VEC_PADDQ, wf_b1_vec2(fc, WF_VEC_PMULUDQ, a, b), cross);
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a product of 128-bit lanes");
    }
    return r;
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_not(WfB1FnCtx* fc, uint32_t a)
{
    return wf_b1_vec2(fc, WF_VEC_PXOR, a, wf_b1_vec_const(fc, UINT64_MAX, UINT64_MAX));
}

// All ones in each integer lane where A is greater than B.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_greater(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t a, uint32_t b)
{
    uint32_t x = a;
    uint32_t y = b;
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (t->is_unsigned)
    {
        // Without the sign bit's inversion the comparison would be signed.
        const uint32_t sign = wf_b1_vec_const_lanes(fc, UINT64_C(1) << (8u * t->lane - 1u), t->lane);
        x = wf_b1_vec2(fc, WF_VEC_PXOR, a, sign);
        y = wf_b1_vec2(fc, WF_VEC_PXOR, b, sign);
    }
    if (t->lane < 8u)
    {
        r = wf_b1_vec2(fc, WF_VEC_PCMPGTB + wf_b1_vec_log2(t), x, y);
    }
    else
    {
        // The high halves decide unless they are equal, and then the high half of y - x is the borrow of the low ones: all ones
        // where x is greater.
        const uint32_t borrow = wf_b1_vec2(fc, WF_VEC_PSUBQ, y, x);
        const uint32_t same = wf_b1_vec2(fc, WF_VEC_PCMPEQD, x, y);
        const uint32_t high = wf_b1_vec2(fc, WF_VEC_PCMPGTD, x, y);
        r = wf_b1_vec2(fc, WF_VEC_POR, high, wf_b1_vec2(fc, WF_VEC_PAND, borrow, same));
        r = wf_b1_vec_shuffle(fc, 0xF5u, r);
    }
    return r;
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_compare(WfB1FnCtx* fc, const WfB1VecTy* t, uint8_t tok, uint32_t a, uint32_t b)
{
    const bool swap = tok == WF_TOK_GT || tok == WF_TOK_GE;
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (t->lane == 16u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a comparison of 128-bit lanes");
    }
    else if (t->fp)
    {
        // Only != holds for a NaN.
        const uint32_t pred = tok == WF_TOK_EQ ? 0u : tok == WF_TOK_NE ? 4u : tok == WF_TOK_LT || tok == WF_TOK_GT ? 1u : 2u;
        r = wf_b1_vec2i(fc, t->lane == 8u ? WF_VEC_CMPPD : WF_VEC_CMPPS, pred, swap ? b : a, swap ? a : b);
    }
    else if (tok == WF_TOK_EQ || tok == WF_TOK_NE)
    {
        r = wf_b1_vec2(fc, t->lane == 8u ? (uint32_t)WF_VEC_PCMPEQD : WF_VEC_PCMPEQB + wf_b1_vec_log2(t), a, b);
        r = t->lane == 8u ? wf_b1_vec2(fc, WF_VEC_PAND, r, wf_b1_vec_shuffle(fc, 0xB1u, r)) : r; // both halves
        r = tok == WF_TOK_NE ? wf_b1_vec_not(fc, r) : r;
    }
    else
    {
        const bool greater = tok == WF_TOK_GT || tok == WF_TOK_LE;
        r = wf_b1_vec_greater(fc, t, greater ? a : b, greater ? b : a);
        r = tok == WF_TOK_GE || tok == WF_TOK_LE ? wf_b1_vec_not(fc, r) : r;
    }
    return r;
}

// A shift of every lane by one count.
typedef struct WfB1VecShift WfB1VecShift;
struct WfB1VecShift
{
    uint32_t count; // in the low 64 bits
    uint32_t sign;  // where the lanes' sign bit goes, for signed lanes that have no shift of their own
    uint32_t keep;  // the bits of a byte that a shift by the count leaves in it, in its low part
};

BUSTER_WF_COLD
static WfB1VecShift wf_b1_vec_shift_open(WfB1FnCtx* fc, const WfB1VecTy* t, uint8_t tok, WfB1Val count)
{
    WfB1VecShift s = { .count = BUSTER_WF_IR_VAL_NONE, .sign = BUSTER_WF_IR_VAL_NONE, .keep = BUSTER_WF_IR_VAL_NONE };
    const uint32_t n = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, count), wf_ty_strip_bitfield(count.wf_ty), wf_ty_scalar(2u, true));
    uint64_t bits = 0u;
    if (wf_b1_ok(fc))
    {
        s.count = wf_b1_const_int(fc->ssa, n, &bits) ? wf_b1_vec_const(fc, (uint32_t)bits, 0u)
                                                     : wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, n);
        if (t->lane == 1u)
        {
            // A byte's sign bit doesn't cross into its neighbour for a count below 8.
            s.sign = wf_b1_vec2(fc, WF_VEC_PSRLW, wf_b1_vec_const_lanes(fc, 0x80u, 1u), s.count);
            s.keep = wf_b1_vec2(fc, WF_VEC_PADDB, wf_b1_vec2(fc, WF_VEC_PADDB, s.sign, s.sign), wf_b1_vec_const(fc, UINT64_MAX, UINT64_MAX));
        }
        else if (t->lane == 8u && tok == WF_TOK_SHR && !t->is_unsigned)
        {
            s.sign = wf_b1_vec2(fc, WF_VEC_PSRLQ, wf_b1_vec_const_lanes(fc, UINT64_C(1) << 63, 8u), s.count);
        }
    }
    return s;
}

BUSTER_WF_COLD
static uint32_t wf_b1_vec_shift(WfB1FnCtx* fc, const WfB1VecTy* t, uint8_t tok, uint32_t a, const WfB1VecShift* s)
{
    const uint32_t k = wf_b1_vec_log2(t) - 1u; // of the instructions for lanes of 2, 4 and 8 bytes
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (t->lane == 1u && tok == WF_TOK_SHL)
    {
        r = wf_b1_vec2(fc, WF_VEC_PSLLW, wf_b1_vec2(fc, WF_VEC_PAND, a, s->keep), s->count);
    }
    else if (tok == WF_TOK_SHL)
    {
        r = wf_b1_vec2(fc, WF_VEC_PSLLW + k, a, s->count);
    }
    else if (!t->is_unsigned && (t->lane == 2u || t->lane == 4u))
    {
        r = wf_b1_vec2(fc, WF_VEC_PSRAW + k, a, s->count);
    }
    else
    {
        r = t->lane == 1u ? wf_b1_vec2(fc, WF_VEC_PAND, wf_b1_vec2(fc, WF_VEC_PSRLW, a, s->count), s->keep)
                          : wf_b1_vec2(fc, WF_VEC_PSRLW + k, a, s->count);
        if (!t->is_unsigned)
        {
            // Extends the sign from where it is now: (r ^ sign) - sign.
            r = wf_b1_vec2(fc, t->lane == 1u ? WF_VEC_PSUBB : WF_VEC_PSUBQ, wf_b1_vec2(fc, WF_VEC_PXOR, r, s->sign), s->sign);
        }
    }
    return r;
}

// A TOK B on a piece of N bytes.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_compute(WfB1FnCtx* fc, const WfB1VecTy* t, uint8_t tok, uint32_t n, uint32_t a, uint32_t b)
{
    const uint32_t k = wf_b1_vec_log2(t);
    const uint32_t wide = t->lane == 8u ? 1u : 0u;
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (tok >= WF_TOK_EQ && tok <= WF_TOK_GE)
    {
        r = wf_b1_vec_compare(fc, t, tok, a, b);
    }
    else if (tok == WF_TOK_AMP || tok == WF_TOK_BITOR || tok == WF_TOK_BITXOR)
    {
        r = wf_b1_vec2(fc, tok == WF_TOK_AMP ? WF_VEC_PAND : tok == WF_TOK_BITOR ? WF_VEC_POR : WF_VEC_PXOR, a, b);
    }
    else if (t->fp && tok == WF_TOK_SLASH)
    {
        // The lanes that a smaller piece doesn't have repeat its own, so that none divides by zero.
        const uint32_t again = n == 8u ? 0x44u : 0u;
        r = n == 16u ? wf_b1_vec2(fc, WF_VEC_DIVPS + wide, a, b)
                     : wf_b1_vec2(fc, WF_VEC_DIVPS + wide, wf_b1_vec_shuffle(fc, again, a), wf_b1_vec_shuffle(fc, again, b));
    }
    else if (t->fp)
    {
        const uint32_t what = tok == WF_TOK_PLUS ? WF_VEC_ADDPS : tok == WF_TOK_MINUS ? WF_VEC_SUBPS : tok == WF_TOK_STAR ? WF_VEC_MULPS : WF_VEC_COUNT;
        if (what == WF_VEC_COUNT)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector operator on lanes of this type");
        }
        r = wf_b1_vec2(fc, what + wide, a, b);
    }
    else if (t->lane < 16u && (tok == WF_TOK_PLUS || tok == WF_TOK_MINUS))
    {
        r = wf_b1_vec2(fc, (tok == WF_TOK_PLUS ? WF_VEC_PADDB : WF_VEC_PSUBB) + k, a, b);
    }
    else if (tok == WF_TOK_STAR)
    {
        r = wf_b1_vec_mul(fc, t, a, b);
    }
    else
    {
        r = wf_b1_vec_by_lane(fc, t, tok, n, a, b);
    }
    return r;
}

// LHS TOK RHS, one of which is a vector.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_binop(WfB1FnCtx* fc, uint8_t tok, WfB1Val lhs, WfB1Val rhs)
{
    WfEngine* const eng = fc->eng;
    const uint32_t lty = wf_ty_strip_bitfield(lhs.wf_ty);
    const uint32_t rty = wf_ty_strip_bitfield(rhs.wf_ty);
    const WfB1VecTy t = wf_b1_vec_ty(fc, wf_ty_is_vector(eng, lty) ? lty : rty);
    const bool shifts = (tok == WF_TOK_SHL || tok == WF_TOK_SHR) && !wf_ty_is_vector(eng, rty);
    WfB1Val res = wf_b1_v_none();
    if (tok == WF_TOK_LAND || tok == WF_TOK_LOR || (shifts && (t.fp || t.lane == 16u)))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector operator on lanes of this type");
    }
    if (wf_b1_ok(fc))
    {
        const bool compares = tok >= WF_TOK_EQ && tok <= WF_TOK_GE;
        const uint32_t res_wty = compares && t.lane < 16u ? wf_vec_cmp_result_type_cold(eng, t.wty) : t.wty;
        const WfB1VecSrc a = wf_b1_vec_src(fc, &t, lhs);
        const WfB1VecSrc b = shifts ? (WfB1VecSrc){ 0 } : wf_b1_vec_src(fc, &t, rhs);
        const WfB1VecShift s = shifts ? wf_b1_vec_shift_open(fc, &t, tok, rhs) : (WfB1VecShift){ 0 };
        const uint32_t ptr = wf_b1_vec_open(fc, &t);
        const uint32_t n = t.size < 16u ? t.size : 16u;
        uint32_t r = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t off = 0u; off < t.size && wf_b1_ok(fc); off += n)
        {
            const uint32_t x = wf_b1_vec_piece(fc, &a, off, n);
            r = shifts ? wf_b1_vec_shift(fc, &t, tok, x, &s) : wf_b1_vec_compute(fc, &t, tok, n, x, wf_b1_vec_piece(fc, &b, off, n));
            if (ptr != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_vec_store(fc, ptr, off, n, r);
            }
        }
        res = wf_b1_vec_close(ptr, r, res_wty);
    }
    return res;
}

BUSTER_WF_COLD
static WfB1Val wf_b1_vec_unary(WfB1FnCtx* fc, uint8_t tok, WfB1Val v)
{
    const WfB1VecTy t = wf_b1_vec_ty(fc, wf_ty_strip_bitfield(v.wf_ty));
    WfB1Val res = wf_b1_v_none();
    if (tok != WF_TOK_PLUS && tok != WF_TOK_MINUS && tok != WF_TOK_BITNOT)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a vector operator on lanes of this type");
    }
    if (wf_b1_ok(fc))
    {
        const WfB1VecSrc a = wf_b1_vec_src(fc, &t, v);
        const uint32_t ptr = wf_b1_vec_open(fc, &t);
        const uint32_t n = t.size < 16u ? t.size : 16u;
        uint32_t r = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t off = 0u; off < t.size && wf_b1_ok(fc); off += n)
        {
            const uint32_t x = wf_b1_vec_piece(fc, &a, off, n);
            r = tok == WF_TOK_PLUS     ? x
                : tok == WF_TOK_BITNOT ? wf_b1_vec_not(fc, x)
                : t.fp                 ? wf_b1_vec2(fc, WF_VEC_PXOR, x, wf_b1_vec_const_lanes(fc, UINT64_C(1) << (8u * t.lane - 1u), t.lane))
                                       : wf_b1_vec_compute(fc, &t, WF_TOK_MINUS, n, wf_b1_vec_const(fc, 0u, 0u), x);
            if (ptr != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_vec_store(fc, ptr, off, n, r);
            }
        }
        res = wf_b1_vec_close(ptr, r, t.wty);
    }
    return res;
}

// ---------------------------------------------------------------------------
// 4. Casts, lanes and initializers
// ---------------------------------------------------------------------------

// A cast that keeps the bits, between two vectors or a vector and a scalar of its size (GCC's vector extensions).
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_cast(WfB1FnCtx* fc, WfB1Val src, uint32_t dst_wty, uint32_t dst_opt_ty)
{
    WfEngine* const eng = fc->eng;
    const uint32_t from = wf_ty_strip_bitfield(src.wf_ty);
    const bool to_vector = wf_ty_is_vector(eng, dst_wty);
    const uint32_t size = wf_type_byte_size(eng, dst_wty);
    const WfB1VecTy t = wf_b1_vec_ty(fc, to_vector ? dst_wty : from);
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc) && wf_b1_vec_cast_invalid(fc, from, dst_wty))
    {
        // An error.
    }
    else if (wf_b1_ok(fc) && ((from & BUSTER_WF_TY_ARRAY) != 0u || wf_type_byte_size(eng, from) != size))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a cast between a vector and a type of another size");
    }
    if (!wf_b1_ok(fc))
    {
        // Nothing to cast.
    }
    else if (to_vector && wf_ty_is_vector(eng, from))
    {
        res = size == 16u ? wf_b1_make_rval(wf_b1_materialize_rval(fc, src), dst_wty, dst_opt_ty) : src;
        res.wf_ty = dst_wty;
        res.meta = (res.meta & 0xFFu) | (dst_opt_ty << 8);
    }
    else if (size == 16u)
    {
        // The scalar is an __int128: a long double has another size of value than of object.
        const uint32_t v = wf_b1_materialize_rval(fc, src);
        res = wf_b1_make_rval(wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, to_vector ? WF_IR_TY_V128 : wf_b1_ir_ty_from_wfty(eng, dst_wty), v), dst_wty, dst_opt_ty);
    }
    else if (to_vector)
    {
        const uint32_t ptr = wf_b1_vec_temp(fc, &t);
        (void)wf_b1_store_to_lval(fc, wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, 0, from, 0u, 0u), src);
        res = wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, 0, dst_wty, dst_opt_ty, 0u);
    }
    else
    {
        const uint32_t ptr = wf_b1_vec_address(fc, &t, src);
        const WfB1Val at = wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, 0, dst_wty, 0u, wf_b1_v_mfl(src));
        res = wf_b1_make_rval(wf_b1_materialize_rval(fc, at), dst_wty, dst_opt_ty);
    }
    return res;
}

// Lane K of the v128 V.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_lane(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t v, uint32_t k)
{
    const uint32_t at = k * t->lane;
    const uint32_t word = t->lane == 8u ? at / 8u : at / 4u; // the 32- or 64-bit lane that has it
    const uint32_t low = word == 0u ? v : wf_b1_vec_shuffle(fc, t->lane == 8u ? 0xEEu : word, v);
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (t->lane == 16u)
    {
        r = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, v);
    }
    else if (t->fp)
    {
        r = wf_b1_vec1(fc, WF_VEC_TO_FP, 0u, t->lane == 8u ? WF_IR_TY_F64 : WF_IR_TY_F32, low);
    }
    else
    {
        r = wf_b1_vec1(fc, WF_VEC_TO_INT, 0u, t->lane == 8u ? WF_IR_TY_I64 : WF_IR_TY_I32, low);
        if (t->lane < 4u)
        {
            const uint32_t shift = 8u * (at % 4u);
            r = shift != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I32, r, wf_b1_emit_iconst(fc, WF_IR_TY_I32, shift)) : r;
            r = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, wf_b1_vec_lane_ir(t->lane), r);
        }
    }
    return r;
}

// BASE[IDX] for a vector BASE: a place in its object when it has one, and otherwise the lane's value, to which nothing can be
// assigned (wf_b1_vec_ident_is_written gives an object to a variable that needs one).
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_index(WfB1FnCtx* fc, WfB1Val base, WfB1Val idx)
{
    const WfB1VecTy t = wf_b1_vec_ty(fc, wf_ty_strip_bitfield(base.wf_ty));
    WfB1Val res = wf_b1_v_none();
    const uint32_t ity = wf_ty_strip_bitfield(idx.wf_ty);
    if (wf_b1_v_kind(idx) == WF_B1_V_FN_SYM || (!wf_ty_is_vec_cast_int(ity) && !wf_ty_is_bool(ity)))
    {
        wf_b1_invalid(fc->eng, "a vector's index that isn't an integer");
    }
    if (wf_b1_ok(fc))
    {
        const uint8_t kind = wf_b1_v_kind(base);
        const uint32_t id = wf_b1_v_id(base);
        const bool in_register = t.size == 16u && (kind == WF_B1_V_SSA || (kind == WF_B1_V_VAR && id < fc->ssa->var_count && fc->ssa->vars[id].is_stack_homed == 0u));
        const uint32_t i = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, idx), ity, wf_ty_scalar(3u, false));
        const uint16_t flags = (uint16_t)(wf_b1_v_mfl(base) & BUSTER_WF_IR_F_VOLATILE);
        uint64_t k = 0u;
        const bool constant = wf_b1_ok(fc) && wf_b1_const_int(fc->ssa, i, &k) && k < t.size / t.lane;
        const uint32_t v = in_register ? wf_b1_materialize_rval(fc, base) : BUSTER_WF_IR_VAL_NONE;
        if (in_register && constant)
        {
            res = wf_b1_make_rval(wf_b1_vec_lane(fc, &t, v, (uint32_t)k), t.lane_wty, 0u);
        }
        else if (wf_b1_ok(fc))
        {
            uint32_t ptr = wf_b1_vec_address(fc, &t, in_register ? wf_b1_make_rval(v, t.wty, 0u) : base);
            if (!constant)
            {
                const uint32_t off = wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, i, wf_b1_emit_iconst(fc, WF_IR_TY_I64, t.lane));
                ptr = wf_b1_emit_op2(fc, WF_IR_OP_PTRADD, WF_IR_TY_PTR, ptr, off);
            }
            res = wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, constant ? (int32_t)(k * t.lane) : 0, t.lane_wty, 0u, flags);
            res = in_register ? wf_b1_make_rval(wf_b1_materialize_rval(fc, res), t.lane_wty, 0u) : res;
        }
    }
    return res;
}

// The two float lanes X and Y, or the constant that they are, in the low half.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_pair(WfB1FnCtx* fc, uint32_t x, uint32_t y)
{
    uint64_t lo = 0u;
    uint64_t hi = 0u;
    const bool constant = wf_b1_vec_const_bits(fc->ssa, x, &lo) && wf_b1_vec_const_bits(fc->ssa, y, &hi);
    return constant ? wf_b1_vec_const(fc, (lo & UINT32_MAX) | (hi << 32), 0u)
                    : wf_b1_vec2(fc, WF_VEC_PUNPCKLDQ, wf_b1_vec1(fc, WF_VEC_FROM_FP, 0u, WF_IR_TY_V128, x),
                                 wf_b1_vec1(fc, WF_VEC_FROM_FP, 0u, WF_IR_TY_V128, y));
}

BUSTER_WF_COLD
static bool wf_b1_vec_is_zero(const WfOptSsaBuilder* ssa, uint32_t id)
{
    const bool pooled = id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_FCONST && ssa->draft_inst[id].ty == WF_IR_TY_V128;
    const WfOptConst128 c = pooled ? ssa->const_pool[wf_ir_aux_lo(ssa->draft_aux[id].imm_u64)] : (WfOptConst128){ .lo = 1u };
    return c.lo == 0u && c.hi == 0u;
}

// A piece of N bytes whose lanes, of T's lane type, are at LANES.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_build(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t n, const uint32_t* lanes)
{
    const uint32_t count = n / t->lane;
    uint64_t words[2] = { 0u, 0u };
    bool constant = t->lane < 16u;
    bool same = true;
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        uint64_t bits = 0u;
        constant = constant && wf_b1_vec_const_bits(fc->ssa, lanes[k], &bits);
        same = same && lanes[k] == lanes[0];
        const uint32_t at = k * t->lane;
        const uint64_t mask = t->lane < 8u ? (UINT64_C(1) << (8u * t->lane)) - 1u : UINT64_MAX;
        words[(at / 8u) & 1u] |= (bits & mask) << (8u * (at % 8u));
    }
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (constant)
    {
        r = wf_b1_vec_const(fc, words[0], words[1]);
    }
    else if (same)
    {
        r = wf_b1_vec_splat(fc, t, lanes[0]);
    }
    else if (t->fp)
    {
        uint32_t half[2];
        for (uint32_t h = 0u; h < n / 8u; h += 1u)
        {
            half[h] = t->lane == 8u ? wf_b1_vec1(fc, WF_VEC_FROM_FP, 0u, WF_IR_TY_V128, lanes[h]) : wf_b1_vec_pair(fc, lanes[2u * h], lanes[2u * h + 1u]);
        }
        r = n == 16u ? wf_b1_vec2(fc, WF_VEC_PUNPCKLQDQ, half[0], half[1]) : half[0];
    }
    else
    {
        // Each half is put together in a general register, where the constant lanes are one constant.
        uint32_t half[2] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        const uint32_t per_half = count / (n == 16u ? 2u : 1u);
        for (uint32_t h = 0u; h < (n == 16u ? 2u : 1u); h += 1u)
        {
            uint64_t fixed = 0u;
            uint32_t v = BUSTER_WF_IR_VAL_NONE;
            for (uint32_t k = 0u; k < per_half; k += 1u)
            {
                const uint32_t id = lanes[h * per_half + k];
                const uint32_t shift = 8u * t->lane * k;
                uint64_t bits = 0u;
                if (wf_b1_const_int(fc->ssa, id, &bits))
                {
                    const uint64_t mask = t->lane < 8u ? (UINT64_C(1) << (8u * t->lane)) - 1u : UINT64_MAX;
                    fixed |= (bits & mask) << shift;
                }
                else
                {
                    uint32_t x = t->lane < 8u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, id) : id;
                    x = shift != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I64, x, wf_b1_emit_iconst(fc, WF_IR_TY_I64, shift)) : x;
                    v = v != BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, v, x) : x;
                }
            }
            if (v == BUSTER_WF_IR_VAL_NONE)
            {
                half[h] = wf_b1_vec_const(fc, fixed, 0u);
            }
            else
            {
                v = fixed != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, v, wf_b1_emit_iconst(fc, WF_IR_TY_I64, fixed)) : v;
                half[h] = wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, v);
            }
        }
        // from.int leaves the high half zero.
        r = n != 16u || wf_b1_vec_is_zero(fc->ssa, half[1]) ? half[0] : wf_b1_vec2(fc, WF_VEC_PUNPCKLQDQ, half[0], half[1]);
    }
    return r;
}

// Makes the vector whose lanes are all at LANES, in the object at PTR when it doesn't fit a register. Returns its last piece.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_fill(WfB1FnCtx* fc, const WfB1VecTy* t, const uint32_t* lanes, uint32_t ptr)
{
    WfInline* const inl = &fc->mc->inl;
    const uint32_t total = t->size / t->lane;
    const uint32_t n = t->size < 16u ? t->size : 16u;
    const uint32_t first = fc->ssa->draft_count;
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    for (uint32_t off = 0u; off < t->size && wf_b1_ok(fc); off += n)
    {
        r = wf_b1_vec_build(fc, t, n, lanes + off / t->lane);
        if (ptr != BUSTER_WF_IR_VAL_NONE)
        {
            wf_b1_vec_store(fc, ptr, off, n, r);
        }
    }
    // A variable that another block wrote has no row yet.
    bool rows = inl->fns != NULL && fc->ssa->draft_count > first && inl->list_count < inl->list_cap && inl->lane_count + total <= inl->lane_cap && wf_b1_ok(fc);
    for (uint32_t k = 0u; k < total && rows; k += 1u)
    {
        rows = lanes[k] < first;
    }
    if (rows)
    {
        // A caller that this function goes into may have constants for the lanes, or one value for several.
        inl->lists[inl->list_count] = (WfInlList){
            .wty = t->wty,
            .lanes = inl->lane_count,
            .first = first,
            .end = fc->ssa->draft_count,
            .ptr = ptr,
            .result = r,
        };
        memcpy(inl->lanes + inl->lane_count, lanes, (size_t)total * sizeof(uint32_t));
        inl->list_count += 1u;
        inl->lane_count += total;
    }
    return r;
}

// The vector of type WTY whose lanes, COUNT of them, are at LANES; the rest are zero.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_from_lanes(WfB1FnCtx* fc, const WfB1VecTy* t, uint32_t* lanes, uint32_t count)
{
    const uint32_t total = t->size / t->lane;
    const uint8_t ty = t->fp ? (uint8_t)(t->lane == 8u ? WF_IR_TY_F64 : WF_IR_TY_F32) : wf_b1_vec_lane_ir(t->lane);
    const uint32_t zero = count >= total ? BUSTER_WF_IR_VAL_NONE : t->fp ? wf_b1_emit_fconst(fc, ty, 0u) : wf_b1_emit_iconst(fc, ty, 0u);
    for (uint32_t k = count; k < total; k += 1u)
    {
        lanes[k] = zero;
    }
    const uint32_t ptr = wf_b1_vec_open(fc, t);
    return wf_b1_vec_close(ptr, wf_b1_vec_fill(fc, t, lanes, ptr), t->wty);
}

// ---------------------------------------------------------------------------
// 5. Shuffles and the builtins of <immintrin.h>
// ---------------------------------------------------------------------------

// S's vector where every piece of it can be read more than once: a copy of a volatile one.
BUSTER_WF_COLD
static WfB1VecSrc wf_b1_vec_still(WfB1FnCtx* fc, const WfB1VecTy* t, WfB1VecSrc s)
{
    WfB1VecSrc r = s;
    if (s.ptr != BUSTER_WF_IR_VAL_NONE && s.flags != 0u && wf_b1_ok(fc))
    {
        const uint32_t n = t->size < 16u ? t->size : 16u;
        r.ptr = wf_b1_vec_temp(fc, t);
        r.flags = 0u;
        for (uint32_t off = 0u; off < t->size && wf_b1_ok(fc); off += n)
        {
            wf_b1_vec_store(fc, r.ptr, off, n, wf_b1_vec_load(fc, s.ptr, off, n, s.flags));
        }
    }
    return r;
}

// Lane K of the vector S.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_src_lane(WfB1FnCtx* fc, const WfB1VecTy* t, const WfB1VecSrc* s, uint32_t k)
{
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (s->ptr == BUSTER_WF_IR_VAL_NONE)
    {
        r = wf_b1_vec_lane(fc, t, s->id, k);
    }
    else
    {
        const uint8_t ty = t->fp ? (uint8_t)(t->lane == 8u ? WF_IR_TY_F64 : WF_IR_TY_F32) : wf_b1_vec_lane_ir(t->lane);
        r = wf_b1_emit_load(fc, ty, s->flags, wf_b1_emit_ptradd_const(fc, s->ptr, (int64_t)k * t->lane), 0u, wf_ir_meta_pack(1u, 0u));
    }
    return r;
}

// One instruction that makes a piece from two blocks of 16 bytes: vec.bin's WHAT with IMM on blocks A and B, or pshufd on A.
typedef struct WfB1VecPick WfB1VecPick;
struct WfB1VecPick
{
    uint8_t what; // enum WfOptVec, or WF_VEC_COUNT when there is none
    uint8_t imm;
    uint8_t a;
    uint8_t b;
};

// The instruction that puts byte FROM[k] of the BLOCKS blocks, one after the other, at each k. A negative one may be anything.
BUSTER_WF_COLD
static WfB1VecPick wf_b1_vec_match_pick(const int8_t from[16], uint32_t blocks)
{
    static const uint8_t unpacks[8][2] = {
        { WF_VEC_PUNPCKLBW, 1u }, { WF_VEC_PUNPCKLWD, 2u }, { WF_VEC_PUNPCKLDQ, 4u }, { WF_VEC_PUNPCKLQDQ, 8u },
        { WF_VEC_PUNPCKHBW, 1u }, { WF_VEC_PUNPCKHWD, 2u }, { WF_VEC_PUNPCKHDQ, 4u }, { WF_VEC_PUNPCKHQDQ, 8u },
    };
    WfB1VecPick r = { .what = WF_VEC_COUNT };
    // The 32-bit lanes, when each comes whole from one.
    int32_t lanes[4] = { -1, -1, -1, -1 };
    bool whole = true;
    for (uint32_t k = 0u; k < 16u; k += 1u)
    {
        if (from[k] >= 0)
        {
            const int32_t lane = (from[k] - (int32_t)(k % 4u)) / 4;
            whole = whole && (uint32_t)from[k] % 4u == k % 4u && (lanes[k / 4u] < 0 || lanes[k / 4u] == lane);
            lanes[k / 4u] = lane;
        }
    }
    for (uint32_t u = 0u; u < 8u * blocks * blocks && r.what == WF_VEC_COUNT; u += 1u)
    {
        const uint32_t size = unpacks[u % 8u][1];
        const uint32_t pair[2] = { (u / 8u) % blocks, (u / 8u) / blocks };
        const uint32_t half = u % 8u >= 4u ? 8u : 0u;
        bool same = true;
        for (uint32_t k = 0u; k < 16u; k += 1u)
        {
            const uint32_t lane = k / size;
            same = same && (from[k] < 0 || (uint32_t)from[k] == 16u * pair[lane & 1u] + half + (lane / 2u) * size + k % size);
        }
        r = same ? (WfB1VecPick){ .what = unpacks[u % 8u][0], .a = (uint8_t)pair[0], .b = (uint8_t)pair[1] } : r;
    }
    if (r.what == WF_VEC_COUNT && whole)
    {
        // Two lanes of one block and two of one.
        uint32_t half[2] = { 0u, 0u };
        uint32_t imm = 0u;
        bool fits = true;
        for (uint32_t w = 0u; w < 4u; w += 1u)
        {
            const uint32_t other = (uint32_t)lanes[w ^ 1u] / 4u;
            const uint32_t block = lanes[w] >= 0 ? (uint32_t)lanes[w] / 4u : lanes[w ^ 1u] >= 0 ? other : 0u;
            fits = fits && (lanes[w ^ 1u] < 0 || other == block);
            half[w / 2u] = block;
            imm |= (lanes[w] >= 0 ? (uint32_t)lanes[w] % 4u : w) << (2u * w);
        }
        if (fits)
        {
            r = (WfB1VecPick){ .what = half[0] == half[1] ? WF_VEC_PSHUFD : WF_VEC_SHUFPS, .imm = (uint8_t)imm, .a = (uint8_t)half[0], .b = (uint8_t)half[1] };
        }
    }
    return r;
}

// A piece of N bytes whose lane k is lane PICKS[k] of A and then B, vectors of type T. A negative one may be anything.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_pick(WfB1FnCtx* fc, const WfB1VecTy* t, const WfB1VecSrc src[2], const int32_t* picks, uint32_t n)
{
    const uint32_t count = n / t->lane;
    const uint32_t total = t->size / t->lane;
    const uint32_t block_bytes = t->size < 16u ? t->size : 16u;
    const uint32_t per_block = block_bytes / t->lane;
    uint32_t block[2] = { UINT32_MAX, UINT32_MAX };
    int8_t from[16];
    memset(from, -1, sizeof(from));
    bool any = false;
    bool run = true;       // the lanes follow one another
    bool two = true;       // they are in two blocks
    int32_t first = 0;     // the lane that the first is, or would be, in such a run
    for (uint32_t k = 0u; k < count; k += 1u)
    {
        if (picks[k] >= 0)
        {
            const uint32_t from_block = (uint32_t)picks[k] / per_block;
            const uint32_t slot = block[0] == from_block || block[0] == UINT32_MAX ? 0u : 1u;
            two = two && (block[slot] == from_block || block[slot] == UINT32_MAX);
            block[slot] = block[slot] == UINT32_MAX ? from_block : block[slot];
            for (uint32_t b = 0u; b < t->lane; b += 1u)
            {
                from[k * t->lane + b] = (int8_t)(16u * slot + ((uint32_t)picks[k] % per_block) * t->lane + b);
            }
            first = any ? first : picks[k] - (int32_t)k;
            run = run && picks[k] - (int32_t)k == first;
            any = true;
        }
    }
    run = run && first >= 0 && (uint32_t)first / total == ((uint32_t)first + count - 1u) / total;
    const WfB1VecSrc* const s = run && (uint32_t)first >= total ? &src[1] : &src[0];
    const uint32_t off = run ? ((uint32_t)first % total) * t->lane : 0u;
    const WfB1VecPick pick = two ? wf_b1_vec_match_pick(from, block[1] != UINT32_MAX ? 2u : 1u) : (WfB1VecPick){ .what = WF_VEC_COUNT };
    uint32_t r = BUSTER_WF_IR_VAL_NONE;
    if (!any)
    {
        r = wf_b1_vec_const(fc, 0u, 0u);
    }
    else if (run && (s->ptr != BUSTER_WF_IR_VAL_NONE || off == 0u))
    {
        r = wf_b1_vec_piece(fc, s, off, n);
    }
    else if (pick.what != WF_VEC_COUNT)
    {
        uint32_t v[2] = { BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        const uint32_t blocks = t->size / block_bytes;
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            const uint32_t of = block[k == 0u ? pick.a : pick.b];
            v[k] = k == 1u && pick.a == pick.b ? v[0] : wf_b1_vec_piece(fc, &src[of / blocks], (of % blocks) * block_bytes, block_bytes);
        }
        r = pick.what == WF_VEC_PSHUFD ? wf_b1_vec_shuffle(fc, pick.imm, v[0]) : wf_b1_vec2i(fc, pick.what, pick.imm, v[0], v[1]);
    }
    else
    {
        const uint8_t ty = t->fp ? (uint8_t)(t->lane == 8u ? WF_IR_TY_F64 : WF_IR_TY_F32) : wf_b1_vec_lane_ir(t->lane);
        uint32_t lanes[16];
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            const uint32_t of = (uint32_t)picks[k];
            lanes[k] = picks[k] >= 0 ? wf_b1_vec_src_lane(fc, t, &src[of / total], of % total)
                       : t->fp       ? wf_b1_emit_fconst(fc, ty, 0u)
                                     : wf_b1_emit_iconst(fc, ty, 0u);
        }
        r = wf_b1_ok(fc) ? wf_b1_vec_build(fc, t, n, lanes) : r;
    }
    return r;
}

// __builtin_shufflevector: the vector of A's lanes and then B's that the COUNT numbers at PICKS name.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_shufflevector(WfB1FnCtx* fc, WfB1Val a, WfB1Val b, const int32_t* picks, uint32_t count)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t wty = wf_ty_strip_bitfield(a.wf_ty);
    if (!wf_shuffle_takes(fc->eng, wty, wf_ty_strip_bitfield(b.wf_ty)))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a shuffle of no two vectors of one type");
    }
    else
    {
        const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
        const uint32_t size = count * t.lane;
        const WfB1VecTy to = wf_b1_vec_ty(fc, wf_make_vector_type_cold(fc->eng, t.lane_wty, size, size));
        WfB1VecSrc src[2];
        src[0] = wf_b1_vec_still(fc, &t, wf_b1_vec_src(fc, &t, a));
        src[1] = wf_b1_vec_still(fc, &t, wf_b1_vec_src(fc, &t, b));
        for (uint32_t k = 0u; k < count; k += 1u)
        {
            if (picks[k] >= (int32_t)(2u * t.size / t.lane))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a shuffle of a lane that neither vector has");
            }
        }
        const uint32_t ptr = wf_b1_vec_open(fc, &to);
        const uint32_t n = to.size < 16u ? to.size : 16u;
        uint32_t r = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t off = 0u; off < to.size && wf_b1_ok(fc); off += n)
        {
            r = wf_b1_vec_pick(fc, &t, src, picks + off / t.lane, n);
            if (ptr != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_vec_store(fc, ptr, off, n, r);
            }
        }
        res = wf_b1_vec_close(ptr, r, to.wty);
    }
    return res;
}

// What wf_b1_vec_builtin does with a builtin's arguments.
enum WfB1VecBuiltin
{
    WF_B1_VB_TWO,       // vec.bin's INSN of two, with the third as its immediate when it has one
    WF_B1_VB_SHUFFLE,   // pshufd
    WF_B1_VB_SHIFT,     // INSN's shift of the 64-bit lanes by an int
    WF_B1_VB_MASK,      // the bytes' highest bits
    WF_B1_VB_NONE_SET,  // whether no bit is set in both
    WF_B1_VB_INSERT,    // the first, with the second as the half that the third names
    WF_B1_VB_ROUNDS,    // sha256rnds2
    WF_B1_VB_COMPARE,   // vpcmpub, for the bytes that the fourth names
    WF_B1_VB_PERMUTE,   // vpermi2b
    WF_B1_VB_BLEND,     // the second's bytes where the first has a bit, and the third's
    WF_B1_VB_LOAD,      // the bytes at the first where the third has a bit, and the second's
    WF_B1_VB_PICK,      // __builtin_shufflevector
    WF_B1_VB_ANY,       // any value of the argument's type, which isn't evaluated
};

// Zero, as any value of type WTY.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_any(WfB1FnCtx* fc, uint32_t wty)
{
    WfB1Val res = wf_b1_v_none();
    if (!wf_ty_is_vector(fc->eng, wty))
    {
        const uint32_t int_ty = wf_ty_scalar(2u, false);
        res = wf_b1_make_rval(wf_b1_convert_id(fc, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0u), int_ty, wty), wty, 0u);
    }
    else
    {
        const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
        const uint32_t ptr = wf_b1_vec_open(fc, &t);
        const uint32_t n = t.size < 16u ? t.size : 16u;
        const uint32_t zero = wf_b1_vec_const(fc, 0u, 0u);
        for (uint32_t off = 0u; off < t.size && ptr != BUSTER_WF_IR_VAL_NONE && wf_b1_ok(fc); off += n)
        {
            wf_b1_vec_store(fc, ptr, off, n, zero);
        }
        res = wf_b1_vec_close(ptr, zero, wty);
    }
    return res;
}

// The instruction of x86.sys that WORD names, on a block with the COUNT words at WORDS. The block's address.
BUSTER_WF_COLD
static uint32_t wf_b1_vec_wide(WfB1FnCtx* fc, uint32_t word, const uint32_t* words, uint32_t count)
{
    const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 8u * count, 16u);
    for (uint32_t k = 0u; k < count && wf_b1_ok(fc); k += 1u)
    {
        const bool address = wf_opt_ssa_val_ty(fc->ssa, words[k]) == WF_IR_TY_PTR;
        const uint32_t v = address ? wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, words[k]) : words[k];
        (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 8 * (int64_t)k), v, 0u, wf_ir_meta_pack(8u, 0u));
    }
    if (wf_b1_ok(fc))
    {
        wf_b1_emit_x86_sys(fc, word, block);
    }
    return block;
}

// A builtin that the instruction INSN is for, or that WHAT (enum WfB1VecBuiltin) says how to make. IMM is its constant argument.
// The ones on more than 16 bytes read and write memory, and no value is wider than that. A vector result has the arguments' type; the
// caller has the builtin's.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_builtin(WfB1FnCtx* fc, uint32_t what, uint32_t insn, const WfB1Val* args, uint32_t imm)
{
    const uint32_t shaped = what == WF_B1_VB_BLEND || what == WF_B1_VB_LOAD ? 1u : 0u; // the argument with the vectors' type
    const uint32_t bytes = what == WF_B1_VB_COMPARE || what == WF_B1_VB_PERMUTE || what == WF_B1_VB_BLEND || what == WF_B1_VB_LOAD ? 64u
                           : what == WF_B1_VB_NONE_SET || what == WF_B1_VB_INSERT                                                  ? 32u
                                                                                                                                   : 16u;
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    const uint32_t wty = wf_ty_strip_bitfield(args[shaped].wf_ty);
    const bool vector = wf_ty_is_vector(fc->eng, wty);
    const uint32_t size = vector ? wf_type_byte_size(fc->eng, wty) : 0u;
    WfB1Val res = wf_b1_v_none();
    if (!vector || (size != bytes && (what != WF_B1_VB_MASK || size != 32u)))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a builtin's argument that is no vector of its size");
    }
    else
    {
        const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
        const uint32_t none = BUSTER_WF_IR_VAL_NONE;
        const uint32_t a = size == 16u ? wf_b1_materialize_rval(fc, args[0]) : none;
        switch ((enum WfB1VecBuiltin)what)
        {
            case WF_B1_VB_TWO:
            {
                const uint32_t r = wf_b1_vec2i(fc, insn, imm & wf_ir_vec_last_imm(insn), a, wf_b1_materialize_rval(fc, args[1]));
                res = wf_b1_make_rval(r, wty, 0u);
                break;
            }
            case WF_B1_VB_SHUFFLE:
                res = wf_b1_make_rval(wf_b1_vec_shuffle(fc, imm & 255u, a), wty, 0u);
                break;
            case WF_B1_VB_SHIFT:
            {
                const uint32_t count = wf_b1_vec1(fc, WF_VEC_FROM_INT, 0u, WF_IR_TY_V128, wf_b1_materialize_as(fc, args[1], int_ty));
                res = wf_b1_make_rval(wf_b1_vec2(fc, insn, a, count), wty, 0u);
                break;
            }
            case WF_B1_VB_MASK:
            {
                const WfB1VecSrc s = wf_b1_vec_src(fc, &t, args[0]);
                uint32_t r = wf_b1_vec1(fc, WF_VEC_PMOVMSKB, 0u, WF_IR_TY_I32, wf_b1_vec_piece(fc, &s, 0u, 16u));
                if (size == 32u)
                {
                    const uint32_t high = wf_b1_vec1(fc, WF_VEC_PMOVMSKB, 0u, WF_IR_TY_I32, wf_b1_vec_piece(fc, &s, 16u, 16u));
                    r = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I32, r, wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I32, high, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 16u)));
                }
                res = wf_b1_make_rval(r, int_ty, 0u);
                break;
            }
            case WF_B1_VB_NONE_SET:
            {
                const WfB1VecSrc x = wf_b1_vec_src(fc, &t, args[0]);
                const WfB1VecSrc y = wf_b1_vec_src(fc, &t, args[1]);
                uint32_t set[2] = { none, none };
                for (uint32_t k = 0u; k < 2u; k += 1u)
                {
                    const uint32_t v = wf_b1_vec_piece(fc, &x, 16u * k, 16u);
                    set[k] = wf_b1_vec2(fc, WF_VEC_PAND, v, wf_b1_vec_piece(fc, &y, 16u * k, 16u));
                }
                const uint32_t clear = wf_b1_vec2(fc, WF_VEC_PCMPEQB, wf_b1_vec2(fc, WF_VEC_POR, set[0], set[1]), wf_b1_vec_const(fc, 0u, 0u));
                const uint32_t mask = wf_b1_vec1(fc, WF_VEC_PMOVMSKB, 0u, WF_IR_TY_I32, clear);
                res = wf_b1_make_cmp_i1(wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, mask, wf_b1_emit_iconst(fc, WF_IR_TY_I32, 0xFFFFu)));
                break;
            }
            case WF_B1_VB_INSERT:
            {
                const WfB1VecSrc x = wf_b1_vec_src(fc, &t, args[0]);
                const uint32_t ptr = wf_b1_vec_open(fc, &t);
                const uint32_t at = (imm & 1u) * 16u;
                wf_b1_vec_store(fc, ptr, at ^ 16u, 16u, wf_b1_vec_piece(fc, &x, at ^ 16u, 16u));
                wf_b1_vec_store(fc, ptr, at, 16u, wf_b1_materialize_rval(fc, args[1]));
                res = wf_b1_vec_close(ptr, none, wty);
                break;
            }
            case WF_B1_VB_ROUNDS:
            {
                const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 48u, 16u);
                for (uint32_t k = 0u; k < 3u && wf_b1_ok(fc); k += 1u)
                {
                    wf_b1_vec_store(fc, block, 16u * k, 16u, k == 0u ? a : wf_b1_materialize_rval(fc, args[k]));
                }
                wf_b1_emit_x86_sys(fc, wf_ir_vec_pack(WF_X86_SHA256RNDS2, 0u), block);
                res = wf_b1_make_rval(wf_b1_vec_load(fc, block, 0u, 16u, 0u), wty, 0u);
                break;
            }
            case WF_B1_VB_COMPARE:
            {
                const WfB1VecSrc x = wf_b1_vec_still(fc, &t, wf_b1_vec_src(fc, &t, args[0]));
                const WfB1VecSrc y = wf_b1_vec_still(fc, &t, wf_b1_vec_src(fc, &t, args[1]));
                const uint32_t words[2] = { x.ptr, y.ptr };
                if (y.ptr == none)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a comparison of a vector with a scalar in a builtin");
                }
                const uint32_t mask = wf_b1_word(fc, args[3], true);
                uint64_t bits = 0u;
                uint32_t r = wf_b1_ok(fc) ? wf_b1_word_at(fc, wf_b1_vec_wide(fc, wf_ir_vec_pack(WF_X86_VPCMPUB, imm & 7u), words, 2u), 0u) : none;
                r = wf_b1_const_int(fc->ssa, mask, &bits) && bits == UINT64_MAX ? r : wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I64, r, mask);
                res = wf_b1_make_rval(r, wf_ty_scalar(3u, true), 0u);
                break;
            }
            case WF_B1_VB_PERMUTE:
            case WF_B1_VB_BLEND:
            case WF_B1_VB_LOAD:
            {
                // The words of vpermi2b's block and of vmovdqu8's: which argument each is.
                static const uint8_t order[3][3] = { { 1u, 0u, 2u }, { 0u, 1u, 2u }, { 2u, 0u, 1u } };
                uint32_t words[4] = { none, none, none, none };
                for (uint32_t k = 0u; k < 3u && wf_b1_ok(fc); k += 1u)
                {
                    const WfB1Val v = args[order[what - WF_B1_VB_PERMUTE][k]];
                    if (wf_ty_is_vector(fc->eng, wf_ty_strip_bitfield(v.wf_ty)))
                    {
                        words[k] = wf_b1_vec_still(fc, &t, wf_b1_vec_src(fc, &t, v)).ptr;
                    }
                    else
                    {
                        words[k] = what == WF_B1_VB_LOAD && k == 1u ? wf_b1_materialize_rval(fc, v) : wf_b1_word(fc, v, true);
                    }
                }
                words[3] = wf_b1_vec_open(fc, &t);
                (void)(wf_b1_ok(fc) ? wf_b1_vec_wide(fc, wf_ir_vec_pack(what == WF_B1_VB_PERMUTE ? WF_X86_VPERMI2B : WF_X86_VMOVDQU8, 0u), words, 4u) : none);
                res = wf_b1_vec_close(words[3], none, wty);
                break;
            }
            case WF_B1_VB_PICK:
            case WF_B1_VB_ANY: wf_b1_refuse(fc, WF_B1_REFUSE_VECTOR_OP, "a builtin without operands of its size"); break;
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// 6. Variables that need an object
// ---------------------------------------------------------------------------

// Notes that the function may write a lane of the variable NAME.
BUSTER_WF_COLD
static void wf_b1_vec_note_written(WfB1FnCtx* fc, uint32_t name)
{
    const uint32_t cap = (uint32_t)(sizeof(fc->vec_written) / sizeof(fc->vec_written[0]));
    bool known = fc->vec_written_count > cap;
    for (uint32_t k = 0u; k < fc->vec_written_count && !known; k += 1u)
    {
        known = fc->vec_written[k] == name;
    }
    if (!known && fc->vec_written_count < cap)
    {
        fc->vec_written[fc->vec_written_count] = name;
    }
    fc->vec_written_count += known ? 0u : 1u;
}

// Whether the function may assign to a lane of the vector variable IDENT_ID, or take one's address, by a subscript: `v[i] = x`,
// `(v)[i]++`, `&v[i]`. Such a variable gets an object. The first call finds every name that this is done to; more than fit count
// as all of them. What is subscripted is a name or a group in parentheses, whose names all count: `_Generic(0, int: v)[i] = x`.
// The scan doesn't see `v` in `_Generic(0, int: v[0], default: w[0]) = x`, where a comma follows its lane: B1 refuses that write
// and the function takes `-O0`'s code.
BUSTER_WF_COLD
static bool wf_b1_vec_ident_is_written(WfB1FnCtx* fc, uint32_t ident_id)
{
    const uint8_t* const kinds = fc->eng->tok_kind;
    const uint32_t count = fc->fn_desc->tok_count;
    const uint32_t cap = (uint32_t)(sizeof(fc->vec_written) / sizeof(fc->vec_written[0]));
    for (uint32_t p = 2u; p + 1u < count && !fc->vec_scanned; p += 1u)
    {
        if (kinds[p] == WF_TOK_LBRACKET && (kinds[p - 1u] == WF_TOK_IDENT || kinds[p - 1u] == WF_TOK_RPAREN))
        {
            uint32_t first = p - 1u;
            uint32_t depth = kinds[first] == WF_TOK_RPAREN ? 1u : 0u;
            while (depth != 0u && first > 1u)
            {
                first -= 1u;
                depth += kinds[first] == WF_TOK_RPAREN ? 1u : 0u;
                depth -= kinds[first] == WF_TOK_LPAREN ? 1u : 0u;
            }
            uint32_t before = first - 1u;
            uint32_t after = wf_b1d_skip_balanced(kinds, p, count, WF_TOK_LBRACKET, WF_TOK_RBRACKET);
            while (before != 0u && (kinds[before] == WF_TOK_LPAREN || kinds[before] == WF_TOK_KW_GENERIC))
            {
                before -= 1u;
            }
            while (after < count && kinds[after] == WF_TOK_RPAREN)
            {
                after += 1u;
            }
            const uint8_t b = kinds[before];
            const uint8_t a = after < count ? kinds[after] : (uint8_t)WF_TOK_EOF;
            const bool written = b == WF_TOK_AMP || b == WF_TOK_INC || b == WF_TOK_DEC || a == WF_TOK_INC || a == WF_TOK_DEC ||
                                 (a >= WF_TOK_ASSIGN && a <= WF_TOK_SHR_ASSIGN);
            for (uint32_t n = first; n < p && written; n += 1u)
            {
                if (kinds[n] == WF_TOK_IDENT)
                {
                    wf_b1_vec_note_written(fc, fc->eng->tok_data[n]);
                }
            }
        }
    }
    fc->vec_scanned = true;
    bool found = fc->vec_written_count > cap;
    for (uint32_t k = 0u; k < fc->vec_written_count && !found; k += 1u)
    {
        found = fc->vec_written[k] == ident_id;
    }
    return found;
}

// Copies a non-16-byte vector operand into a fresh temporary slot so later argument evaluation cannot alias it.
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_snapshot(WfB1FnCtx* fc, WfB1Val v, uint32_t wty)
{
    const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const WfB1VecSrc src = wf_b1_vec_src(fc, &t, v);
        const uint32_t ptr = wf_b1_vec_open(fc, &t);
        const uint32_t n = t.size < 16u ? t.size : 16u;
        uint32_t r = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t off = 0u; off < t.size && wf_b1_ok(fc); off += n)
        {
            r = wf_b1_vec_piece(fc, &src, off, n);
            if (ptr != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_vec_store(fc, ptr, off, n, r);
            }
        }
        res = wf_b1_vec_close(ptr, r, t.wty);
    }
    return res;
}

// Elementwise integer vector min or max: uses a single hardware vector op when the target ISA supports it,
// otherwise baseline SSE2 greater-than mask + pxor/pand/pxor blend (and i128 icmp+select for 16-byte lanes).
BUSTER_WF_COLD
static WfB1Val wf_b1_vec_minmax(WfB1FnCtx* fc, uint32_t wty, bool is_max, WfB1Val lhs, WfB1Val rhs)
{
    const WfB1VecTy t = wf_b1_vec_ty(fc, wty);
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const WfB1VecSrc a = wf_b1_vec_src(fc, &t, lhs);
        const WfB1VecSrc b = wf_b1_vec_src(fc, &t, rhs);
        const uint32_t ptr = wf_b1_vec_open(fc, &t);
        const uint32_t n = t.size < 16u ? t.size : 16u;
        uint32_t vec_op = WF_VEC_COUNT;
        if (t.lane < 16u)
        {
            const uint32_t base = is_max ? (t.is_unsigned ? WF_VEC_MAXU8 : WF_VEC_MAXI8)
                                         : (t.is_unsigned ? WF_VEC_MINU8 : WF_VEC_MINI8);
            vec_op = base + wf_b1_vec_log2(&t);
        }
        const uint64_t isa = fc->mc->mod->isa;
        const uint64_t evex_need = (t.lane <= 2u ? BUSTER_WF_ISA_AVX512BW : BUSTER_WF_ISA_AVX512F) | BUSTER_WF_ISA_AVX512VL;
        const bool has_hw = vec_op < WF_VEC_COUNT && ((t.lane <= 4u && (isa & BUSTER_WF_ISA_AVX) != 0u) || (isa & evex_need) == evex_need);
        const uint8_t pred128 = is_max ? (t.is_unsigned ? WF_IR_ICMP_UGT : WF_IR_ICMP_SGT)
                                       : (t.is_unsigned ? WF_IR_ICMP_ULT : WF_IR_ICMP_SLT);
        uint32_t r = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t off = 0u; off < t.size && wf_b1_ok(fc); off += n)
        {
            const uint32_t x = wf_b1_vec_piece(fc, &a, off, n);
            const uint32_t y = wf_b1_vec_piece(fc, &b, off, n);
            if (t.lane == 16u)
            {
                const uint32_t xi = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, x);
                const uint32_t yi = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I128, y);
                const uint32_t cond = wf_b1_emit_icmp(fc, pred128, xi, yi);
                const uint32_t sel = wf_b1_emit_checked(fc, WF_IR_OP_SELECT, WF_IR_TY_I128, 0u, cond, xi, yi, 0u, 0u, 0u);
                r = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_V128, sel);
            }
            else if (has_hw)
            {
                r = wf_b1_vec2(fc, vec_op, x, y);
            }
            else
            {
                const uint32_t mask = wf_b1_vec_greater(fc, &t, x, y);
                const uint32_t diff = wf_b1_vec2(fc, WF_VEC_PXOR, x, y);
                const uint32_t picked = wf_b1_vec2(fc, WF_VEC_PAND, diff, mask);
                r = wf_b1_vec2(fc, WF_VEC_PXOR, picked, is_max ? y : x);
            }
            if (ptr != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_vec_store(fc, ptr, off, n, r);
            }
        }
        res = wf_b1_vec_close(ptr, r, t.wty);
    }
    return res;
}

// The alignment of the object of variable IDENT_ID, whose type WTY or declaration asks for AL, more than 16. A vector's needs no more than
// a temporary's where the program doesn't take its address: aligning it takes five instructions at run time.
BUSTER_WF_COLD
static uint16_t wf_b1_vec_ident_align(WfB1FnCtx* fc, uint32_t ident_id, uint32_t wty, uint16_t al)
{
    const bool hidden = wf_ty_is_vector(fc->eng, wty) && !wf_is_addr_taken_fast(fc->eng, ident_id) && !wf_b1_vec_ident_is_written(fc, ident_id);
    return hidden ? 16u : al;
}
