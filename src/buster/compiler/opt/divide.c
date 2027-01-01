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
#define BUSTER_WF_DIVIDE_ROWS 20
// Quotients of the current block that a later remainder or quotient may share.
#define BUSTER_WF_DIVIDE_KNOWN 4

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
    WfCopy copy;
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
    const __uint128_t most = ((__uint128_t)1 << bits) - (sign ? 0 : 1);
    WfDivideBy by = { 0, least, true };
    for (uint32_t t = least; t < 128 && by.carries; t += 1)
    {
        const __uint128_t power = (__uint128_t)1 << t;
        const __uint128_t m = power / d + 1;
        by.t = t;
        by.m = (uint64_t)m;
        if ((m * d - power) * most < power + (sign ? 1 : 0))
        {
            by.carries = (m >> 64) != 0;
            break;
        }
    }
    return by;
}

static uint32_t wf_divide_op(WfDivide* w, uint8_t op, uint8_t ty, uint32_t a, uint32_t b)
{
    return wf_rewrite_op(&w->copy.out, op, ty, a, b, 0) | BUSTER_WF_COPY_NEW;
}

static uint32_t wf_divide_literal(WfDivide* w, uint8_t ty, uint64_t n)
{
    const uint64_t value = ty == WF_IR_TY_I32 ? (uint64_t)(int64_t)(int32_t)(uint32_t)n : n;
    return wf_rewrite_literal(&w->copy.out, ty, value) | BUSTER_WF_COPY_NEW;
}

// X shifted by N places, which may be none.
static uint32_t wf_divide_shift(WfDivide* w, uint8_t op, uint8_t ty, uint32_t x, uint32_t n)
{
    return n == 0 ? x : wf_divide_op(w, op, ty, x, wf_divide_literal(w, ty, n));
}

static inline uint64_t wf_divide_mask(uint32_t bits)
{
    return _bzhi_u64(~(uint64_t)0, bits);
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
    *sign = bits - 1;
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
        else if (in.op == WF_IR_OP_SEXT && from > 1)
        {
            *sign = from - 1;
        }
        else if (in.op == WF_IR_OP_LSHR && wf_divide_const(fn, in.op1))
        {
            const uint64_t by = fn->aux[in.op1].imm_u64 & wf_divide_mask(bits);
            n = by < bits ? bits - (uint32_t)by : bits;
        }
        else if (in.op == WF_IR_OP_AND && (wf_divide_const(fn, in.op1) || wf_divide_const(fn, in.op0)))
        {
            const uint32_t k = wf_divide_const(fn, in.op1) ? in.op1 : in.op0;
            n = 64 - (uint32_t)_lzcnt_u64(fn->aux[k].imm_u64 & wf_divide_mask(bits));
        }
    }
    return n;
}

// X / D for an X of N bits at most.
static uint32_t wf_divide_unsigned(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint32_t n)
{
    const bool once = d >> 63 != 0;
    const WfDivideBy low = once ? (WfDivideBy){ 0, 0, true } : wf_divide_by(d, n, false, 0);
    const __uint128_t most = ((__uint128_t)1 << n) - 1;
    const bool narrow = ty == WF_IR_TY_I32;
    uint32_t q = 0;
    if (once)
    {
        const uint32_t reaches = wf_rewrite_op(&w->copy.out, WF_IR_OP_ICMP, WF_IR_TY_I1, x, wf_divide_literal(w, WF_IR_TY_I64, d), WF_IR_ICMP_UGE) | BUSTER_WF_COPY_NEW;
        q = wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, reaches, BUSTER_WF_IR_VAL_NONE);
    }
    else if (!low.carries && low.t < 64 && (most * low.m) >> 64 == 0)
    {
        const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
        const uint32_t product = wf_divide_op(w, WF_IR_OP_MUL, WF_IR_TY_I64, wide, wf_divide_literal(w, WF_IR_TY_I64, low.m));
        q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, product, low.t);
    }
    else
    {
        const uint32_t even = (uint32_t)_tzcnt_u64(d);
        const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_ZEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
        const WfDivideBy whole = wf_divide_by(d, n, false, 64);
        const bool shifts = whole.carries && even != 0;
        const WfDivideBy by = shifts ? wf_divide_by(d >> even, n - even, false, 64) : whole;
        const uint32_t y = shifts ? wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, wide, even) : wide;
        const uint32_t m = wf_divide_literal(w, WF_IR_TY_I64, by.m);
        // The first operand goes through rax: a copy that the extension made, or else the constant, so that x stays where it is.
        const uint32_t high = narrow ? wf_divide_op(w, WF_IR_OP_UMULH, WF_IR_TY_I64, y, m) : wf_divide_op(w, WF_IR_OP_UMULH, WF_IR_TY_I64, m, y);
        if (by.carries)
        {
            // high + y, which may have 65 bits, by way of its half.
            const uint32_t rest = wf_divide_op(w, WF_IR_OP_SUB, WF_IR_TY_I64, y, high);
            const uint32_t half = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, rest, 1), high);
            q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, half, by.t - 65);
        }
        else
        {
            q = wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, high, by.t - 64);
        }
    }
    return narrow ? wf_divide_op(w, WF_IR_OP_TRUNC, WF_IR_TY_I32, q, BUSTER_WF_IR_VAL_NONE) : q;
}

// X / D for a signed X of N bits and a sign, and a positive D.
static uint32_t wf_divide_signed(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint32_t n)
{
    const WfDivideBy low = wf_divide_by(d, n, true, 0);
    const bool narrow = ty == WF_IR_TY_I32;
    const uint32_t wide = narrow ? wf_divide_op(w, WF_IR_OP_SEXT, WF_IR_TY_I64, x, BUSTER_WF_IR_VAL_NONE) : x;
    uint32_t q = 0;
    if (!low.carries && low.t < 64 && ((__uint128_t)low.m << n) >> 63 == 0)
    {
        const uint32_t product = wf_divide_op(w, WF_IR_OP_MUL, WF_IR_TY_I64, wide, wf_divide_literal(w, WF_IR_TY_I64, low.m));
        q = wf_divide_shift(w, WF_IR_OP_ASHR, WF_IR_TY_I64, product, low.t);
    }
    else
    {
        const WfDivideBy by = wf_divide_by(d, n, true, 64);
        const uint32_t m = wf_divide_literal(w, WF_IR_TY_I64, by.m);
        uint32_t high = wf_divide_op(w, WF_IR_OP_SMULH, WF_IR_TY_I64, m, wide);
        if (by.m >> 63 != 0)
        {
            // As a signed number it's 2^64 less.
            high = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, high, wide);
        }
        q = wf_divide_shift(w, WF_IR_OP_ASHR, WF_IR_TY_I64, high, by.t - 64);
    }
    q = wf_divide_op(w, WF_IR_OP_ADD, WF_IR_TY_I64, q, wf_divide_shift(w, WF_IR_OP_LSHR, WF_IR_TY_I64, wide, 63));
    return narrow ? wf_divide_op(w, WF_IR_OP_TRUNC, WF_IR_TY_I32, q, BUSTER_WF_IR_VAL_NONE) : q;
}

// X, a signed number, with D - 1 added if it's negative, where D is 2^K.
static uint32_t wf_divide_round(WfDivide* w, uint8_t ty, uint32_t bits, uint32_t x, uint32_t k)
{
    const uint32_t signs = k == 1 ? x : wf_divide_shift(w, WF_IR_OP_ASHR, ty, x, bits - 1);
    return wf_divide_op(w, WF_IR_OP_ADD, ty, x, wf_divide_shift(w, WF_IR_OP_LSHR, ty, signs, bits - k));
}

// The product with D's inverse for a division that leaves nothing over.
static uint32_t wf_divide_exact(WfDivide* w, uint8_t ty, uint32_t x, uint64_t d, uint8_t shift)
{
    const uint32_t even = (uint32_t)_tzcnt_u64(d);
    const uint64_t odd = d >> even;
    uint64_t inverse = odd; // right in its low 3 bits, and each round doubles that
    for (uint32_t round = 0; round < 5; round += 1)
    {
        inverse *= 2 - odd * inverse;
    }
    const uint32_t y = wf_divide_shift(w, shift, ty, x, even);
    return odd == 1 ? y : wf_divide_op(w, WF_IR_OP_MUL, ty, y, wf_divide_literal(w, ty, inverse));
}

// Makes row I of the source, a division by a constant, out of others.
static void wf_divide_row(WfDivide* w, uint32_t i)
{
    const WfOptFunc* const fn = w->copy.src;
    const WfOptInst in = fn->insts[i];
    const uint8_t ty = in.ty;
    const uint32_t x = in.op0;
    const uint32_t bits = wf_ir_type_bits(ty);
    const uint64_t c = fn->aux[in.op1].imm_u64 & wf_divide_mask(bits);
    const bool rem = in.op == WF_IR_OP_SREM || in.op == WF_IR_OP_UREM;
    const bool sign = in.op == WF_IR_OP_SDIV || in.op == WF_IR_OP_SREM;
    const bool minus = sign && (c >> (bits - 1)) != 0;
    const uint64_t d = minus ? (0 - c) & wf_divide_mask(bits) : c;
    const bool two = (d & (d - 1)) == 0;
    const uint32_t k = (uint32_t)_tzcnt_u64(d);
    uint32_t beside_sign = 0;
    const uint32_t n = wf_divide_bits(fn, x, bits, &beside_sign);
    const bool negative = sign && n == bits; // x may be
    uint32_t q = BUSTER_WF_IR_VAL_NONE;
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (!rem && (in.flags & BUSTER_WF_IR_F_EXACT) != 0)
    {
        q = wf_divide_exact(w, ty, x, d, sign ? WF_IR_OP_ASHR : WF_IR_OP_LSHR);
    }
    else if (two && !negative)
    {
        q = rem ? q : wf_divide_shift(w, WF_IR_OP_LSHR, ty, x, k);
        out = rem ? wf_divide_op(w, WF_IR_OP_AND, ty, x, wf_divide_literal(w, ty, d - 1)) : out;
    }
    else if (two)
    {
        const uint32_t rounded = wf_divide_round(w, ty, bits, x, k);
        q = rem ? q : wf_divide_shift(w, WF_IR_OP_ASHR, ty, rounded, k);
        out = rem ? wf_divide_op(w, WF_IR_OP_SUB, ty, x, wf_divide_op(w, WF_IR_OP_AND, ty, rounded, wf_divide_literal(w, ty, 0 - d))) : out;
    }
    else
    {
        const uint32_t count = w->known_count < BUSTER_WF_DIVIDE_KNOWN ? w->known_count : BUSTER_WF_DIVIDE_KNOWN;
        for (uint32_t j = 0; j < count; j += 1)
        {
            const WfDivideKnown* const have = &w->known[j];
            q = have->x == x && have->by == d && have->ty == ty && have->is_signed == negative ? have->q : q;
        }
        if (q == BUSTER_WF_IR_VAL_NONE)
        {
            q = negative ? wf_divide_signed(w, ty, x, d, beside_sign) : wf_divide_unsigned(w, ty, x, d, n);
            w->known[w->known_count % BUSTER_WF_DIVIDE_KNOWN] = (WfDivideKnown){ d, x, q, ty, negative };
            w->known_count += 1;
        }
        out = rem ? wf_divide_op(w, WF_IR_OP_SUB, ty, x, wf_divide_op(w, WF_IR_OP_MUL, ty, q, wf_divide_literal(w, ty, d))) : out;
    }
    if (!rem)
    {
        out = minus ? wf_divide_op(w, WF_IR_OP_NEG, ty, q, BUSTER_WF_IR_VAL_NONE) : q;
    }
    w->copy.map[i] = out & ~BUSTER_WF_COPY_NEW;
}

// Row I asks whether a remainder by a power of two is zero, whose sign doesn't matter.
static void wf_divide_test(WfDivide* w, uint32_t i)
{
    const WfOptFunc* const fn = w->copy.src;
    WfOptInst in = fn->insts[i];
    const WfOptInst rem = fn->insts[in.op0];
    const uint64_t c = fn->aux[rem.op1].imm_u64;
    in.op0 = wf_divide_op(w, WF_IR_OP_AND, rem.ty, rem.op0, wf_divide_literal(w, rem.ty, (c & (0 - c)) - 1));
    w->copy.map[i] = wf_rewrite_emit(&w->copy.out, in, fn->aux[i]);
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
        takes = c > 1 && !(sign && c == mask);
    }
    return takes;
}

// The divisions among the 16 rows from I on, a bit for each.
static inline uint32_t wf_divide_some(const WfOptFunc* fn, uint32_t i)
{
    const __m512i ops = _mm512_and_si512(wf_ir_heads16(fn, i), _mm512_set1_epi32(0xFF));
    return _mm512_cmplt_epu32_mask(_mm512_sub_epi32(ops, _mm512_set1_epi32(WF_IR_OP_SDIV)), _mm512_set1_epi32(WF_IR_OP_UREM - WF_IR_OP_SDIV + 1));
}

// Marks the rows that change, and returns how many there are. The test behind a remainder by a power of two stands close.
static uint32_t wf_divide_find(WfDivide* w)
{
    const WfOptFunc* const fn = w->copy.src;
    uint32_t count = 0;
    for (uint32_t at = 0; at < fn->inst_count; at += 16)
    {
        for (uint32_t some = wf_divide_some(fn, at); some != 0; some &= some - 1)
        {
            const uint32_t i = at + (uint32_t)__builtin_ctz(some);
            if (wf_divide_takes(fn, i))
            {
                const uint64_t c = fn->aux[fn->insts[i].op1].imm_u64;
                const uint64_t part = c & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty));
                const uint64_t lowest = part & (0 - part);
                const bool two = fn->insts[i].op == WF_IR_OP_SREM && (part == lowest || ((0 - part) & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty))) == lowest);
                w->rows[i >> 6] |= (uint64_t)1 << (i & 63);
                count += 1;
                for (uint32_t j = i + 1; two && j < i + 4 && j < fn->inst_count; j += 1)
                {
                    const WfOptInst in = fn->insts[j];
                    const uint32_t pred = wf_ir_aux_lo(fn->aux[j].imm_u64);
                    if (in.op == WF_IR_OP_ICMP && in.op0 == i && (pred == WF_IR_ICMP_EQ || pred == WF_IR_ICMP_NE) && wf_divide_const(fn, in.op1) &&
                        (fn->aux[in.op1].imm_u64 & wf_divide_mask(wf_ir_type_bits(fn->insts[i].ty))) == 0)
                    {
                        w->rows[j >> 6] |= (uint64_t)1 << (j & 63);
                        count += 1;
                    }
                }
            }
        }
    }
    return count;
}

// Takes the divisions by constants out of FN, and returns the function as it was, or NULL if it has none or there is no
// room, which leaves FN alone.
static BUSTER_WF_COLD WfOptFunc* wf_divide_rewrite(WfOptIrArena* arena, WfOptFunc* fn)
{
    WfOptFunc* saved = NULL;
    const size_t mark = arena->used;
    WfDivide w = { .copy.src = fn };
    w.rows = wf_opt_ir_arena_zalloc(arena, ((size_t)fn->inst_count / 64 + 1) * sizeof(*w.rows), 64);
    const uint32_t count = w.rows != NULL ? wf_divide_find(&w) : 0;
    if (count != 0 && wf_copy_room(arena, &w.copy, count * BUSTER_WF_DIVIDE_ROWS, 0, 0))
    {
        for (uint32_t b = 0; b < fn->block_count; b += 1)
        {
            const uint32_t first = fn->blocks[b].inst_off;
            const uint32_t end = first + fn->blocks[b].inst_count;
            const uint32_t start = w.copy.out.fn.inst_count;
            uint32_t done = first;
            w.known_count = 0;
            for (uint32_t word = first >> 6; word < (end + 63) >> 6; word += 1)
            {
                for (uint64_t some = w.rows[word]; some != 0; some &= some - 1)
                {
                    const uint32_t i = (word << 6) + (uint32_t)_tzcnt_u64(some);
                    if (i >= first && i < end)
                    {
                        wf_copy_rows(&w.copy, done, i);
                        if (fn->insts[i].op == WF_IR_OP_ICMP)
                        {
                            wf_divide_test(&w, i);
                        }
                        else
                        {
                            wf_divide_row(&w, i);
                        }
                        done = i + 1;
                    }
                }
            }
            wf_copy_rows(&w.copy, done, end);
            w.copy.out.fn.blocks[b].inst_off = start;
            w.copy.out.fn.blocks[b].inst_count = w.copy.out.fn.inst_count - start;
        }
        saved = wf_copy_take(arena, &w.copy, fn);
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
    uint32_t some = 0;
    for (uint32_t i = 0; i < fn->inst_count; i += 16)
    {
        some |= wf_divide_some(fn, i);
    }
    return BUSTER_UNLIKELY(some != 0) ? wf_divide_rewrite(arena, fn) : NULL;
}
