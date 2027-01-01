// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Divisions and remainders by a constant as products and shifts (#7019). Runs on a copy of B1's rows just before B2, so
// that K-Gang, the periodic loops and the inliner's sizes have whole divisions, and a divisor that only inlining makes
// constant counts as well.
//
// Let 2^t / d < m and e = m d - 2^t. For 0 <= x < 2^n, floor(x m / 2^t) is floor(x / d) if e (2^n - 1) < 2^t, since the
// product is then less than 1/d above x / d. For -2^n <= x < 0 and e 2^n <= 2^t it is one less than the quotient that C
// rounds towards zero, and adding x's sign bit makes up for it. wf_divide_by looks for the smallest t that has this.
//   - A product that fits in 64 bits is one imul. Each 32-bit division has one, but for some unsigned ones of all 32 bits.
//   - Otherwise it's the upper half of a 64 by 64 bit product, and t is at least 64.
//   - An unsigned 64-bit x can need an m of 65 bits. An even d is shifted out of both first. For an odd one the sum that
//     would need the 65th bit is halved on the way. By more than 2^63 the quotient is one or none, and a comparison.
// A power of two is a shift or a mask. A signed x gets d - 1 added first if it's negative.
// A remainder is x - q d, and shares q with the quotient of the same row by the same divisor in its block.
//
// A zero divisor, which has to trap, and 1 and -1 stay as they are.
#pragma once

#include <buster/compiler/opt/rewrite.c>

// The rows that one division may become. K-LiveDCE drops those that nobody reads.
#define BUSTER_WF_DIVIDE_ROWS 20u
// A new row's number while the copy is made. The others are the source's until wf_divide_renumber.
#define BUSTER_WF_DIVIDE_NEW UINT32_C(0x80000000)
// Quotients of the current block that a later remainder or quotient may share.
#define BUSTER_WF_DIVIDE_KNOWN 4u

typedef struct WfDivideKnown WfDivideKnown;
struct WfDivideKnown
{
    uint64_t by;
    uint32_t x;
    uint32_t q;
    uint8_t ty;
    bool is_signed;
};

typedef struct WfDivide WfDivide;
struct WfDivide
{
    WfRewrite out;
    const WfOptFunc* src;
    uint32_t* map;  // each of the source's rows in the copy
    uint64_t* rows; // a bit for each row that changes
    WfDivideKnown known[BUSTER_WF_DIVIDE_KNOWN];
    uint32_t known_count;
};

// How to divide by D without dividing: the upper bits from T on of the product with M, which has a 65th bit if CARRIES.
typedef struct WfDivideBy WfDivideBy;
struct WfDivideBy
{
    uint64_t m;
    uint32_t t;
    bool carries;
};

// D isn't a power of two and is below 2^63, and the dividend is below 2^BITS, or from -2^BITS on if SIGN. T is at least LEAST,
// 0 or 64. There is always one: with 2^(l-1) < D < 2^l, t = BITS + l, which is 127 at most, has e < D < 2^l.
static WfDivideBy wf_divide_by(uint64_t d, uint32_t bits, bool sign, uint32_t least)
{
    const __uint128_t most = ((__uint128_t)1u << bits) - (sign ? 0u : 1u);
    WfDivideBy by = { 0u, least, true };
    for (uint32_t t = least; t < 128u && by.carries; t += 1u)
    {
        const __uint128_t power = (__uint128_t)1u << t;
        const __uint128_t m = power / d + 1u;
        by.t = t;
        by.m = (uint64_t)m;
        if ((m * d - power) * most < power + (sign ? 1u : 0u))
        {
            by.carries = (m >> 64) != 0u;
            break;
        }
    }
    return by;
}

static uint32_t wf_divide_op(WfDivide* w, uint8_t op, uint8_t ty, uint32_t a, uint32_t b)
{
    return wf_rewrite_op(&w->out, op, ty, a, b, 0u) | BUSTER_WF_DIVIDE_NEW;
}

static uint32_t wf_divide_literal(WfDivide* w, uint8_t ty, uint64_t n)
{
    const uint64_t value = ty == WF_IR_TY_I32 ? (uint64_t)(int64_t)(int32_t)(uint32_t)n : n;
    return wf_rewrite_literal(&w->out, ty, value) | BUSTER_WF_DIVIDE_NEW;
}

// X shifted by N places, which may be none.
static uint32_t wf_divide_shift(WfDivide* w, uint8_t op, uint8_t ty, uint32_t x, uint32_t n)
{
    return n == 0u ? x : wf_divide_op(w, op, ty, x, wf_divide_literal(w, ty, n));
}

static inline uint64_t wf_divide_mask(uint32_t bits)
{
    return _bzhi_u64(UINT64_MAX, bits);
}

static inline bool wf_divide_const(const WfOptFunc* fn, uint32_t v)
{
    return v < fn->inst_count && fn->insts[v].op == WF_IR_OP_ICONST;
}

// How many low bits value V of BITS bits can have set, by the row that makes it. SIGN is how many one that a signed
// extension makes has beside its sign, or else BITS - 1.
static uint32_t wf_divide_bits(const WfOptFunc* fn, uint32_t v, uint32_t bits, uint32_t* sign)
{
    uint32_t n = bits;
    *sign = bits - 1u;
    if (v < fn->inst_count)
    {
        const WfOptInst in = fn->insts[v];
        const uint32_t from = in.op0 < fn->inst_count && (in.op == WF_IR_OP_ZEXT || in.op == WF_IR_OP_SEXT) ? wf_ir_type_bits(fn->insts[in.op0].ty)
                              : in.op0 - fn->inst_count < fn->home_count                                    ? wf_ir_type_bits(fn->home_tys[in.op0 - fn->inst_count])
                                                                                                            : bits;
        if (in.op == WF_IR_OP_ZEXT)
        {
            n = from;
        }
        else if (in.op == WF_IR_OP_SEXT && from > 1u)
        {
            *sign = from - 1u;
        }
        else if (in.op == WF_IR_OP_LSHR && wf_divide_const(fn, in.op1))
        {
            const uint64_t by = fn->aux[in.op1].imm_u64 & wf_divide_mask(bits);
            n = by < bits ? bits - (uint32_t)by : bits;
        }
        else if (in.op == WF_IR_OP_AND && (wf_divide_const(fn, in.op1) || wf_divide_const(fn, in.op0)))
        {
            const uint32_t k = wf_divide_const(fn, in.op1) ? in.op1 : in.op0;
            n = 64u - (uint32_t)_lzcnt_u64(fn->aux[k].imm_u64 & wf_divide_mask(bits));
        }
    }
    return n;
}

// X / D for an X of N bits at most.
static uint32_t wf_divide_unsigned(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint32_t n)
{
    const bool once = d >> 63 != 0u;
    const WfDivideBy low = once ? (WfDivideBy){ 0u, 0u, true } : wf_divide_by(d, n, false, 0u);
    const __uint128_t most = ((__uint128_t)1u << n) - 1u;
    const bool narrow = ty == WF_IR_TY_I32;
    uint32_t q = 0u;
    if (once)
    {
        const uint32_t reaches = wf_rewrite_op(&w->out, WF_IR_OP_ICMP, WF_IR_TY_I1, x, wf_divide_literal(w, WF_IR_TY_I64, d), WF_IR_ICMP_UGE) | BUSTER_WF_DIVIDE_NEW;
        q = wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, reaches, BUSTER_WF_IR_VAL_NONE);
    }
    else if (!low.carries && low.t < 64u && (most * low.m) >> 64 == 0u)
    {
        const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
        const uint32_t product = wf_divide_op(w, WF_IR_OP_MUL, WF_IR_TY_I64, wide, wf_divide_literal(w, WF_IR_TY_I64, low.m));
        q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, product, low.t);
    }
    else
    {
        const uint32_t even = (uint32_t)_tzcnt_u64(d);
        const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
        const WfDivideBy whole = wf_divide_by(d, n, false, 64u);
        const bool shifts = whole.carries && even != 0u;
        const WfDivideBy by = shifts ? wf_divide_by(d >> even, n - even, false, 64u) : whole;
        const uint32_t y = shifts ? wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, wide, even) : wide;
        const uint32_t m = wf_divide_literal(w, WF_IR_TY_I64, by.m);
        // The first operand goes through rax: a copy that the extension made, or else the constant, so that x stays where it is.
        const uint32_t high = narrow ? wf_divide_op(w, WF_IR_OP_UMULH, WF_IR_TY_I64, y, m) : wf_divide_op(w, WF_IR_OP_UMULH, WF_IR_TY_I64, m, y);
        if (by.carries)
        {
            // high + y, which may have 65 bits, by way of its half.
            const uint32_t rest = wf_divide_op(w, WF_IR_OP_SUB, WF_IR_TY_I64, y, high);
            const uint32_t half = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, rest, 1u), high);
            q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, half, by.t - 65u);
        }
        else
        {
            q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, high, by.t - 64u);
        }
    }
    return narrow ? wf_divide_op(w, WF_IR_OP_TRUNC, WF_IR_TY_I32, q, BUSTER_WF_IR_VAL_NONE) : q;
}

// X / D for a signed X of N bits and a sign, and a positive D.
static uint32_t wf_divide_signed(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint32_t n)
{
    const WfDivideBy low = wf_divide_by(d, n, true, 0u);
    const bool narrow = ty == WF_IR_TY_I32;
    const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_SEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
    uint32_t q = 0u;
    if (!low.carries && low.t < 64u && ((__uint128_t)low.m << n) >> 63 == 0u)
    {
        const uint32_t product = wf_divide_op(w, WF_IR_OP_MUL, WF_IR_TY_I64, wide, wf_divide_literal(w, WF_IR_TY_I64, low.m));
        q = wf_divide_shift(w, WF_IR_OP_ASHR, WF_IR_TY_I64, product, low.t);
    }
    else
    {
        const WfDivideBy by = wf_divide_by(d, n, true, 64u);
        const uint32_t m = wf_divide_literal(w, WF_IR_TY_I64, by.m);
        uint32_t high = wf_divide_op(w, WF_IR_OP_SMULH, WF_IR_TY_I64, m, wide);
        if (by.m >> 63 != 0u)
        {
            // As a signed number it's 2^64 less.
            high = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, high, wide);
        }
        q = wf_divide_shift(w, WF_IR_OP_ASHR, WF_IR_TY_I64, high, by.t - 64u);
    }
    q = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, q, wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, wide, 63u));
    return narrow ? wf_divide_op(w, WF_IR_OP_TRUNC, WF_IR_TY_I32, q, BUSTER_WF_IR_VAL_NONE) : q;
}

// X, a signed number, with D - 1 added if it's negative, where D is 2^K.
static uint32_t wf_divide_round(WfDivide* w, uint8_t ty, uint32_t bits, uint32_t x, uint32_t k)
{
    const uint32_t signs = k == 1u ? x : wf_divide_shift(w, WF_IR_OP_ASHR, ty, x, bits - 1u);
    return wf_divide_op(w, WF_IR_OP_ADD, ty, x, wf_divide_shift(w, WF_IR_OP_LSHR, ty, signs, bits - k));
}

// The product with D's inverse for a division that leaves nothing over.
static uint32_t wf_divide_exact(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint8_t shift)
{
    const uint32_t even = (uint32_t)_tzcnt_u64(d);
    const uint64_t odd = d >> even;
    uint64_t inverse = odd; // right in its low 3 bits, and each round doubles that
    for (uint32_t round = 0u; round < 5u; round += 1u)
    {
        inverse *= 2u - odd * inverse;
    }
    const uint32_t y = wf_divide_shift(w, shift, ty, x, even);
    return odd == 1u ? y : wf_divide_op(w, WF_IR_OP_MUL, ty, y, wf_divide_literal(w, ty, inverse));
}

// Makes row I of the source, a division by a constant, out of others.
static void wf_divide_row(WfDivide* w, uint32_t i)
{
    const WfOptFunc* const fn = w->src;
    const WfOptInst in = fn->insts[i];
    const uint8_t ty = in.ty;
    const uint32_t x = in.op0;
    const uint32_t bits = wf_ir_type_bits(ty);
    const uint64_t c = fn->aux[in.op1].imm_u64 & wf_divide_mask(bits);
    const bool rem = in.op == WF_IR_OP_SREM || in.op == WF_IR_OP_UREM;
    const bool sign = in.op == WF_IR_OP_SDIV || in.op == WF_IR_OP_SREM;
    const bool minus = sign && (c >> (bits - 1u)) != 0u;
    const uint64_t d = minus ? (0u - c) & wf_divide_mask(bits) : c;
    const bool two = (d & (d - 1u)) == 0u;
    const uint32_t k = (uint32_t)_tzcnt_u64(d);
    uint32_t beside_sign = 0u;
    const uint32_t n = wf_divide_bits(fn, x, bits, &beside_sign);
    const bool negative = sign && n == bits; // x may be
    uint32_t q = BUSTER_WF_IR_VAL_NONE;
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (!rem && (in.flags & BUSTER_WF_IR_F_EXACT) != 0u)
    {
        q = wf_divide_exact(w, ty, x, d, sign ? WF_IR_OP_ASHR : WF_IR_OP_LSHR);
    }
    else if (two && !negative)
    {
        q = rem ? q : wf_divide_shift(w, WF_IR_OP_LSHR, ty, x, k);
        out = rem ? wf_divide_op(w, WF_IR_OP_AND, ty, x, wf_divide_literal(w, ty, d - 1u)) : out;
    }
    else if (two)
    {
        const uint32_t rounded = wf_divide_round(w, ty, bits, x, k);
        q = rem ? q : wf_divide_shift(w, WF_IR_OP_ASHR, ty, rounded, k);
        out = rem ? wf_divide_op(w, WF_IR_OP_SUB, ty, x, wf_divide_op(w, WF_IR_OP_AND, ty, rounded, wf_divide_literal(w, ty, 0u - d))) : out;
    }
    else
    {
        const uint32_t count = w->known_count < BUSTER_WF_DIVIDE_KNOWN ? w->known_count : BUSTER_WF_DIVIDE_KNOWN;
        for (uint32_t j = 0u; j < count; j += 1u)
        {
            const WfDivideKnown* const have = &w->known[j];
            q = have->x == x && have->by == d && have->ty == ty && have->is_signed == negative ? have->q : q;
        }
        if (q == BUSTER_WF_IR_VAL_NONE)
        {
            q = negative ? wf_divide_signed(w, ty, x, d, beside_sign) : wf_divide_unsigned(w, ty, x, d, n);
            w->known[w->known_count % BUSTER_WF_DIVIDE_KNOWN] = (WfDivideKnown){ d, x, q, ty, negative };
            w->known_count += 1u;
        }
        out = rem ? wf_divide_op(w, WF_IR_OP_SUB, ty, x, wf_divide_op(w, WF_IR_OP_MUL, ty, q, wf_divide_literal(w, ty, d))) : out;
    }
    if (!rem)
    {
        out = minus ? wf_divide_op(w, WF_IR_OP_NEG, ty, q, BUSTER_WF_IR_VAL_NONE) : q;
    }
    w->map[i] = out & ~BUSTER_WF_DIVIDE_NEW;
}

// Row I asks whether a remainder by a power of two is zero, whose sign doesn't matter.
static void wf_divide_test(WfDivide* w, uint32_t i)
{
    const WfOptFunc* const fn = w->src;
    WfOptInst in = fn->insts[i];
    const WfOptInst rem = fn->insts[in.op0];
    const uint64_t c = fn->aux[rem.op1].imm_u64;
    in.op0 = wf_divide_op(w, WF_IR_OP_AND, rem.ty, rem.op0, wf_divide_literal(w, rem.ty, (c & (0u - c)) - 1u));
    w->map[i] = wf_rewrite_emit(&w->out, in, fn->aux[i]);
}

// Whether row I divides an integer of 32 or 64 bits by a constant that there is something to do for.
static bool wf_divide_takes(const WfOptFunc* fn, uint32_t i)
{
    const WfOptInst in = fn->insts[i];
    bool takes = false;
    if (wf_divide_const(fn, in.op1) && (in.ty == WF_IR_TY_I32 || in.ty == WF_IR_TY_I64))
    {
        const uint64_t mask = wf_divide_mask(wf_ir_type_bits(in.ty));
        const uint64_t c = fn->aux[in.op1].imm_u64 & mask;
        const bool sign = in.op == WF_IR_OP_SDIV || in.op == WF_IR_OP_SREM;
        takes = c > 1u && !(sign && c == mask);
    }
    return takes;
}

// The divisions among the 16 rows from I on, a bit for each.
static inline uint32_t wf_divide_some(const WfOptFunc* fn, uint32_t i)
{
    const __m512i ops = _mm512_and_si512(wf_ir_heads16(fn, i), _mm512_set1_epi32(0xFF));
    return _mm512_cmple_epu32_mask(_mm512_sub_epi32(ops, _mm512_set1_epi32(WF_IR_OP_SDIV)), _mm512_set1_epi32(WF_IR_OP_UREM - WF_IR_OP_SDIV));
}

// Marks the rows that change, and returns how many there are. The test behind a remainder by a power of two stands close.
static uint32_t wf_divide_find(WfDivide* w)
{
    const WfOptFunc* const fn = w->src;
    uint32_t count = 0u;
    for (uint32_t at = 0u; at < fn->inst_count; at += 16u)
    {
        for (uint32_t some = wf_divide_some(fn, at); some != 0u; some &= some - 1u)
        {
            const uint32_t i = at + (uint32_t)__builtin_ctz(some);
            if (wf_divide_takes(fn, i))
            {
                const uint64_t c = fn->aux[fn->insts[i].op1].imm_u64;
                const uint64_t part = c & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty));
                const uint64_t lowest = part & (0u - part);
                const bool two = fn->insts[i].op == WF_IR_OP_SREM && (part == lowest || ((0u - part) & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty))) == lowest);
                w->rows[i >> 6] |= UINT64_C(1) << (i & 63u);
                count += 1u;
                for (uint32_t j = i + 1u; two && j < i + 4u && j < fn->inst_count; j += 1u)
                {
                    const WfOptInst in = fn->insts[j];
                    const uint32_t pred = wf_ir_aux_lo(fn->aux[j].imm_u64);
                    if (in.op == WF_IR_OP_ICMP && in.op0 == i && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE) && wf_divide_const(fn, in.op1) &&
                        (fn->aux[in.op1].imm_u64 & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty))) == 0u)
                    {
                        w->rows[j >> 6] |= UINT64_C(1) << (j & 63u);
                        count += 1u;
                    }
                }
            }
        }
    }
    return count;
}

// The lanes of a register that the next LEFT words fill. bzhi alone reads no more than the low byte of a count.
static inline __mmask16 wf_divide_lanes(uint32_t left)
{
    return (__mmask16)_bzhi_u32(0xFFFFu, left < 16u ? left : 16u);
}

// Copies the rows [FROM, TO), which stay as they are but for their numbers.
static void wf_divide_copy(WfDivide* w, uint32_t from, uint32_t to)
{
    WfOptFunc* const fn = &w->out.fn;
    const uint32_t n = to - from;
    if (n > fn->inst_cap - fn->inst_count)
    {
        w->out.full = true;
    }
    else if (n != 0u)
    {
        const uint32_t at = fn->inst_count;
        memcpy(fn->insts + at, w->src->insts + from, (size_t)n * sizeof(*fn->insts));
        memcpy(fn->aux + at, w->src->aux + from, (size_t)n * sizeof(*fn->aux));
        __m512i v = _mm512_add_epi32(_mm512_set1_epi32((int)at), _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
        for (uint32_t k = 0u; k < n; k += 16u)
        {
            _mm512_mask_storeu_epi32((void*)(w->map + from + k), wf_divide_lanes(n - k), v);
            v = _mm512_add_epi32(v, _mm512_set1_epi32(16));
        }
        fn->inst_count += n;
    }
}

// The copy's numbers for the values in the lanes WANT of V: rows that were copied, homes, which come behind the rows, and
// new rows. What is no value stays.
static inline __m512i wf_divide_numbers(const WfDivide* w, __m512i v, __mmask16 want)
{
    const uint32_t ni = w->src->inst_count;
    const __m512i rows = _mm512_set1_epi32((int)ni);
    const __m512i homes = _mm512_set1_epi32((int)(ni + w->src->home_count));
    const __mmask16 row = _mm512_mask_cmplt_epu32_mask(want, v, rows);
    const __mmask16 home = _mm512_mask_cmplt_epu32_mask((__mmask16)(want & ~row), v, homes);
    const __mmask16 made = _mm512_mask_cmpneq_epi32_mask((__mmask16)(want & _mm512_movepi32_mask(v)), v, _mm512_set1_epi32(-1));
    __m512i out = _mm512_mask_i32gather_epi32(v, row, v, (const void*)w->map, 4);
    out = _mm512_mask_add_epi32(out, home, v, _mm512_set1_epi32((int)(w->out.fn.inst_count - ni)));
    return _mm512_mask_and_epi32(out, made, v, _mm512_set1_epi32((int)~BUSTER_WF_DIVIDE_NEW));
}

// The same for COUNT words at V, of which each group of 16 has the lanes WANT.
static void wf_divide_renumber_words(const WfDivide* w, uint32_t* v, uint32_t count, __mmask16 want)
{
    for (uint32_t k = 0u; k < count; k += 16u)
    {
        const __mmask16 live = wf_divide_lanes(count - k);
        const __m512i words = _mm512_maskz_loadu_epi32(live, (const void*)(v + k));
        _mm512_mask_storeu_epi32((void*)(v + k), live, wf_divide_numbers(w, words, (__mmask16)(live & want)));
    }
}

// Which of an operation's three operands are values. What a call and a phi of many take stands elsewhere.
static const _Alignas(64) uint8_t wf_divide_operands[128] = {
#define BUSTER_WF_IR_OP(name, text, nops, rt, ot, traits)                                                                             \
    [WF_IR_OP_##name] = WF_IR_OP_##name == WF_IR_OP_PHI2 ? 6u                                                                         \
                        : WF_IR_OP_##name == WF_IR_OP_RET || WF_IR_OP_##name == WF_IR_OP_ALLOCA || WF_IR_OP_##name == WF_IR_OP_CALL_IND \
                            ? 2u                                                                                                      \
                            : (uint8_t)(((1u << (nops)) - 1u) << 1),
    BUSTER_WF_IR_OP_LIST
#undef BUSTER_WF_IR_OP
};
_Static_assert(WF_IR_OP_COUNT <= 128u, "wf_divide_operands has a place for each operation");

static void wf_divide_renumber(const WfDivide* w)
{
    const WfOptFunc* const fn = &w->out.fn;
    const __m512i low = _mm512_load_si512((const void*)wf_divide_operands);
    const __m512i high = _mm512_load_si512((const void*)(wf_divide_operands + 64));
    const __m512i places = _mm512_broadcast_i32x4(_mm_setr_epi32(1, 2, 4, 8));
    for (uint32_t i = 0u; i < fn->inst_count; i += 4u)
    {
        const __mmask16 live = wf_divide_lanes(4u * (fn->inst_count - i));
        const __m512i rows = _mm512_maskz_loadu_epi32(live, (const void*)(fn->insts + i));
        // Each row's operation is its first byte.
        const __m512i which = _mm512_shuffle_epi8(_mm512_permutex2var_epi8(low, rows, high), _mm512_setzero_si512());
        const __mmask16 want = _mm512_mask_test_epi32_mask(live, which, places);
        _mm512_mask_storeu_epi32((void*)(fn->insts + i), live, wf_divide_numbers(w, rows, want));
    }
    wf_divide_renumber_words(w, fn->phi_args, fn->phi_arg_count, 0xFFFFu);
    wf_divide_renumber_words(w, fn->call_args, fn->call_arg_count, 0xFFFFu);
    _Static_assert(sizeof(WfOptHomeWrite) == 8u && offsetof(WfOptHomeWrite, val) == 4u, "every other word of the home writes is a value");
    wf_divide_renumber_words(w, (uint32_t*)fn->home_writes, 2u * fn->home_write_count, 0xAAAAu);
}

static bool wf_divide_room(WfOptIrArena* arena, WfDivide* w, uint32_t count)
{
    const WfOptFunc* const src = w->src;
    WfOptFunc* const fn = &w->out.fn;
    *fn = *src;
    fn->inst_count = 0u;
    fn->inst_cap = src->inst_count + count * BUSTER_WF_DIVIDE_ROWS;
    fn->blocks = wf_opt_ir_arena_alloc(arena, (size_t)src->block_count * sizeof(*fn->blocks), 64u);
    fn->insts = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->insts), 64u);
    fn->aux = wf_opt_ir_arena_alloc(arena, (size_t)fn->inst_cap * sizeof(*fn->aux), 64u);
    fn->phi_args = wf_opt_ir_arena_alloc(arena, ((size_t)src->phi_arg_count + 1u) * sizeof(*fn->phi_args), 64u);
    fn->call_args = wf_opt_ir_arena_alloc(arena, ((size_t)src->call_arg_count + 1u) * sizeof(*fn->call_args), 64u);
    fn->home_writes = wf_opt_ir_arena_alloc(arena, ((size_t)src->home_write_count + 1u) * sizeof(*fn->home_writes), 64u);
    w->map = wf_opt_ir_arena_alloc(arena, ((size_t)src->inst_count + 1u) * sizeof(*w->map), 64u);
    const bool ok = fn->blocks != NULL && fn->insts != NULL && fn->aux != NULL && fn->phi_args != NULL && fn->call_args != NULL && fn->home_writes != NULL && w->map != NULL;
    if (ok)
    {
        memcpy(fn->blocks, src->blocks, (size_t)src->block_count * sizeof(*fn->blocks));
        memcpy(fn->phi_args, src->phi_args, (size_t)src->phi_arg_count * sizeof(*fn->phi_args));
        memcpy(fn->call_args, src->call_args, (size_t)src->call_arg_count * sizeof(*fn->call_args));
        memcpy(fn->home_writes, src->home_writes, (size_t)src->home_write_count * sizeof(*fn->home_writes));
    }
    return ok;
}

// Takes the divisions by constants out of FN, and returns the function as it was, or NULL if it has none or there is no
// room, which leaves FN alone.
static BUSTER_WF_COLD WfOptFunc* wf_divide_rewrite(WfOptIrArena* arena, WfOptFunc* fn)
{
    WfOptFunc* saved = NULL;
    const size_t mark = arena->used;
    WfDivide w = { .src = fn };
    w.rows = wf_opt_ir_arena_zalloc(arena, ((size_t)fn->inst_count / 64u + 1u) * sizeof(*w.rows), 64u);
    const uint32_t count = w.rows != NULL ? wf_divide_find(&w) : 0u;
    if (count != 0u && wf_divide_room(arena, &w, count))
    {
        for (uint32_t b = 0u; b < fn->block_count; b += 1u)
        {
            const uint32_t first = fn->blocks[b].inst_off;
            const uint32_t end = first + fn->blocks[b].inst_count;
            const uint32_t start = w.out.fn.inst_count;
            uint32_t done = first;
            w.known_count = 0u;
            for (uint32_t word = first >> 6; word < (end + 63u) >> 6; word += 1u)
            {
                for (uint64_t some = w.rows[word]; some != 0u; some &= some - 1u)
                {
                    const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
                    if (i >= first && i < end)
                    {
                        wf_divide_copy(&w, done, i);
                        if (fn->insts[i].op == WF_IR_OP_ICMP)
                        {
                            wf_divide_test(&w, i);
                        }
                        else
                        {
                            wf_divide_row(&w, i);
                        }
                        done = i + 1u;
                    }
                }
            }
            wf_divide_copy(&w, done, end);
            w.out.fn.blocks[b].inst_off = start;
            w.out.fn.blocks[b].inst_count = w.out.fn.inst_count - start;
        }
        saved = w.out.full ? NULL : (WfOptFunc*)wf_opt_ir_arena_alloc(arena, sizeof(*saved), 64u);
        if (saved != NULL)
        {
            wf_divide_renumber(&w);
            *saved = *fn;
            *fn = w.out.fn;
        }
    }
    if (saved == NULL)
    {
        arena->used = mark;
    }
    return saved;
}

// The same, with a look at 16 rows a step first, since few functions divide.
static WfOptFunc* wf_divide_try(WfOptIrArena* arena, WfOptFunc* fn)
{
    uint32_t some = 0u;
    for (uint32_t i = 0u; i < fn->inst_count; i += 16u)
    {
        some |= wf_divide_some(fn, i);
    }
    return BUSTER_UNLIKELY(some != 0u) ? wf_divide_rewrite(arena, fn) : NULL;
}
