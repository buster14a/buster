// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Divisions by constants in one form for wf_equiv (#6249), which includes this file: as EQ_N_UDIV or EQ_N_SDIV of the narrowest number
// that is divided, with a rest that is made of the quotient. A product with a constant, shifted right, is that quotient for a
// divisor that the constant and the shift give, if the error stays below it for each number that the other factor can be (#7019).
//
// With m d = 2^t + e and 0 < e, x m / 2^t is x / d and x e / (d 2^t) more. Both have the same whole part if x e < 2^t, since x / d is at
// least 1/d below the next whole number. For a negative x whose size times e is 2^t at most the rounding down gives one less than C's
// quotient. Nothing here asks who chose m and t.
#pragma once

// The greatest number that T can be, by its form.
static uint64_t eq_most_divided(const Eq* q, EqTerm t)
{
    const EqTermNode n = *eq_at(q, t);
    uint64_t most = eq_mask(n.width);
    if (n.op == EQ_CONST)
    {
        most = n.imm;
    }
    else if (n.op == EQ_ZEXT)
    {
        const EqTermNode inner = *eq_at(q, n.a);
        const bool masked = inner.op == EQ_AND && (eq_is_const(q, inner.a) || eq_is_const(q, inner.b));
        most = masked ? eq_at(q, eq_is_const(q, inner.a) ? inner.a : inner.b)->imm : eq_mask(inner.width);
    }
    else if (n.op == EQ_AND && (eq_is_const(q, n.a) || eq_is_const(q, n.b)))
    {
        most = eq_at(q, eq_is_const(q, n.a) ? n.a : n.b)->imm;
    }
    return most;
}

// X / D without a sign, where D is a constant but no power of two.
static EqTerm eq_unsigned_quotient(Eq* q, EqTerm x, uint64_t d)
{
    const uint32_t width = eq_at(q, x)->width;
    uint32_t wide = width;
    bool more = true;
    while (more)
    {
        const EqTermNode n = *eq_at(q, x);
        const EqTermNode part = n.op == EQ_ZEXT ? *eq_at(q, n.a) : n;
        const uint32_t by = part.op == EQ_EXT ? (uint32_t)part.imm : 0;
        more = false;
        if (n.op == EQ_ZEXT && by != 0 && part.width + by == n.width && eq_at(q, part.a)->width == n.width && d <= eq_mask(n.width) >> by)
        {
            // A number that was shifted right before.
            x = part.a;
            d <<= by;
            more = true;
        }
        else if (n.op == EQ_ZEXT && n.width == 64 && part.width <= 32 && d >> 32 == 0)
        {
            x = eq_ext(q, x, 0, 32);
            wide = 32;
            more = true;
        }
    }
    const EqTerm by = eq_const(q, d, wide);
    const EqTerm quotient = d >> (wide - 1) != 0 ? eq_choose(q, eq_test(q, EQ_IS_BELOW, x, by), eq_const(q, 0, wide), eq_const(q, 1, wide)) : eq_named(q, wide, EQ_N_UDIV, x, by);
    return wide != width ? eq_zext(q, quotient, width) : quotient;
}

// X / D as C has it, for a constant D of X's width but no power of two nor the negative of one.
static EqTerm eq_constant_quotient(Eq* q, EqTerm x, uint64_t d, bool is_signed)
{
    const EqTermNode n = *eq_at(q, x);
    const uint32_t width = n.width;
    const bool minus = is_signed && eq_signed(d, width) < 0;
    const uint64_t size = (minus ? 0 - d : d) & eq_mask(width);
    EqTerm quotient;
    if (!is_signed || eq_most_divided(q, x) >> (width - 1) == 0)
    {
        quotient = eq_unsigned_quotient(q, x, size);
    }
    else if (n.op == EQ_SEXT && width == 64 && eq_at(q, n.a)->width <= 32 && size >> 31 == 0)
    {
        quotient = eq_sext(q, eq_named(q, 32, EQ_N_SDIV, eq_ext(q, x, 0, 32), eq_const(q, size, 32)), width);
    }
    else
    {
        quotient = eq_named(q, width, EQ_N_SDIV, x, eq_const(q, size, width));
    }
    return minus ? eq_sub(q, eq_const(q, 0, width), quotient) : quotient;
}

// The D for which floor(x M / 2^T) is floor(x / D) for each x up to MOST, or 0. CARRY is M's 65th bit. With the sign x is from -MOST on and
// below it, and for a negative one it is one less than the quotient rounded towards zero.
static uint64_t eq_divisor_of(uint64_t m, bool carry, uint32_t t, uint64_t most, bool is_signed)
{
    const unsigned __int128 factor = (unsigned __int128)(carry ? 1 : 0) << 64 | m;
    const unsigned __int128 power = t < 128 ? (unsigned __int128)1 << t : 0;
    const unsigned __int128 d = power != 0 && factor != 0 ? power / factor + 1 : 0;
    // A signed divisor is a number of 64 bits whose highest one is its sign. One that large would be read as a negative number.
    const bool some = d > 2 && d >> (is_signed ? 63 : 64) == 0 && (d & (d - 1)) != 0;
    // Less than M, and so below 2^65. With MOST below 2^64 the product could pass 128 bits, but then E alone is far too large.
    const unsigned __int128 e = some ? factor * d - power : 0;
    return some && e != 0 && e >> 63 <= 1 && most != 0 && e <= (is_signed ? power : power - 1) / most ? (uint64_t)d : 0;
}

// How large the size of T, a signed number of 64 bits, can be.
static uint64_t eq_most_signed(const Eq* q, EqTerm t)
{
    const EqTermNode n = *eq_at(q, t);
    return (uint64_t)1 << (n.op == EQ_SEXT ? eq_at(q, n.a)->width - 1 : 63);
}

// What rounding down has less than C's quotient: one for a negative X.
static EqTerm eq_rounded_down(Eq* q, EqTerm x, uint64_t d)
{
    return eq_sub(q, eq_constant_quotient(q, x, d, true), eq_shift(q, EQ_SHR, x, eq_const(q, 63, 8)));
}

// The number that the named product T of 64 bits has beside a constant, which goes to K. 0 if T is none or has no constant.
static EqTerm eq_factor(const Eq* q, EqTerm t, uint32_t name, uint64_t* k)
{
    const EqTermNode n = *eq_at(q, t);
    const bool first = n.op == EQ_FUNC && n.imm == name && eq_is_const(q, n.a);
    const bool second = n.op == EQ_FUNC && n.imm == name && !first && eq_is_const(q, n.b);
    *k = first ? eq_at(q, n.a)->imm : second ? eq_at(q, n.b)->imm : 0;
    return first ? n.b : second ? n.a : 0;
}

// T, 64 bits or, for a product that has no sign, 32, shifted right by BY with the sign or without, if that is a quotient, or else 0.
static EqTerm eq_shifted_quotient(Eq* q, EqTerm t, uint32_t by, bool with_sign)
{
    const EqTermNode n = *eq_at(q, t);
    // A product that is known to have no sign.
    const bool is_signed = with_sign && !(n.op == EQ_LIN && eq_is_value(q, n.b, 0) && (unsigned __int128)eq_most_divided(q, n.a) * n.imm >> (n.width - 1) == 0);
    const uint32_t name = is_signed ? EQ_N_SMULH : EQ_N_UMULH;
    const EqTermNode rest = n.op == EQ_LIN ? *eq_at(q, n.b) : n;
    EqTerm x = 0;
    uint64_t d = 0;
    uint64_t k = 0;
    if (n.width != 64 && (is_signed || n.op != EQ_LIN))
    {
        // Only products of 64 bits have the other forms.
    }
    else if (n.op == EQ_FUNC)
    {
        // The upper half of a product. With the sign K has to be positive, since the error's sign would change.
        x = eq_factor(q, t, name, &k);
        d = x != 0 && !(is_signed && k >> 63 != 0) ? eq_divisor_of(k, false, 64 + by, is_signed ? eq_most_signed(q, x) : eq_most_divided(q, x), is_signed) : 0;
    }
    else if (n.op == EQ_LIN && rest.op == EQ_CONST && rest.imm == 0 && n.imm > 1)
    {
        // A product that fits.
        const uint64_t most = is_signed ? eq_most_signed(q, n.a) : eq_most_divided(q, n.a);
        const bool fits = (unsigned __int128)most * n.imm >> (is_signed ? 63 : n.width) == 0 || (is_signed && (unsigned __int128)most * n.imm == (unsigned __int128)1 << 63);
        x = n.a;
        d = fits ? eq_divisor_of(n.imm, false, by, most, is_signed) : 0;
    }
    else if (n.width == 64)
    {
        // A sum with the upper half of a product, for a K that is 2^64 more.
        for (EqTerm at = n.op == EQ_LIN ? t : 0; at != 0 && d == 0; at = eq_at(q, at)->op == EQ_LIN ? eq_at(q, at)->b : 0)
        {
            const EqTermNode part = *eq_at(q, at);
            const EqTerm atom = part.op == EQ_LIN ? part.a : at; // the last one stands alone
            x = part.op != EQ_LIN || part.imm == 1 ? eq_factor(q, atom, name, &k) : 0;
            if (x != 0 && is_signed && k >> 63 != 0)
            {
                d = eq_sub(q, t, atom) == x ? eq_divisor_of(k, false, 64 + by, eq_most_signed(q, x), true) : 0;
            }
            else if (x != 0 && !is_signed)
            {
                const EqTerm half = eq_shift(q, EQ_SHR, eq_sub(q, x, atom), eq_const(q, 1, 8));
                d = eq_sub(q, t, atom) == half ? eq_divisor_of(k, true, 65 + by, eq_most_divided(q, x), false) : 0;
            }
        }
    }
    return d == 0 ? 0 : is_signed ? eq_rounded_down(q, x, d) : eq_constant_quotient(q, x, d, false);
}

// eq_shift, or the quotient that it is.
static EqTerm eq_shift_or_divide(Eq* q, uint8_t op, EqTerm x, EqTerm count)
{
    const uint64_t by = eq_at(q, count)->imm;
    const bool asks = op != EQ_SHL && eq_is_const(q, count) && by != 0 && by < eq_at(q, x)->width && eq_at(q, x)->width >= 32;
    const EqTerm quotient = asks ? eq_shifted_quotient(q, x, (uint32_t)by, op == EQ_SAR) : 0;
    return quotient != 0 ? quotient : eq_shift(q, op, x, count);
}
