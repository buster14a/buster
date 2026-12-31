// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The arithmetic on the engine's floating constants, in integer code (#6274). compiler/number.h has the interface.
//
//   1. a value taken apart (WfSoft), and put together with one rounding      wf_soft_unpack, wf_soft_pack
//   2. + - * / on such values, exact or with their lost bits noted           wf_soft_binary
//   3. the operations of the interface                                       wf_real_binary ... wf_real_store
//   4. complex * and /, as clang folds them                                  wf_real_complex_mul, wf_real_complex_div
//   5. literals, from digits to a value and back                             wf_real_parse, wf_real_spell_f80
//
// One path serves the four formats: 128 bits hold the 113 of the widest with 15 to spare, and what a format leaves out is
// decided in wf_soft_pack alone. So every operation is exact until its one rounding.
//
// It is scalar because there is too little to fill a vector: 7 literals of sqlite3.c come here and 74 of each of the RAD
// Debugger's units, since compiler/lex.c reads the short ones itself, and a folded operation waits for the one before.
//
// Written for this repository. docs/c-types-and-constants.md says what Berkeley SoftFloat and compiler-rt would have left to
// write.
#pragma once

#include <buster/compiler/number.h>

#define BUSTER_WF_REAL_COLD __attribute__((noinline, cold))

// ---------------------------------------------------------------------------
// 1. A value taken apart
// ---------------------------------------------------------------------------

typedef enum WfSoftKind
{
    WF_SOFT_ZERO,
    WF_SOFT_FINITE,
    WF_SOFT_INFINITE,
    WF_SOFT_NAN,
} WfSoftKind;

// A finite value is `high` * 2^(exponent - 127), with the top bit of `high` set, plus `low`, which goes on below it: the
// rest of an exact product, or anything but 0 where bits were lost. A NaN has its payload in `high` as every format has
// it: from bit 126, which says that it is quiet, down.
typedef struct WfSoft WfSoft;
struct WfSoft
{
    unsigned __int128 high;
    unsigned __int128 low;
    int32_t exponent;
    uint8_t kind;
    bool negative;
};

typedef struct WfRealLayout WfRealLayout;
struct WfRealLayout
{
    uint8_t digits;        // of the significand, its first bit included
    uint8_t stored;        // the digits that memory has: x87's format has the first one too
    uint8_t exponent_bits;
};

static const WfRealLayout wf_real_layouts[4] = {
    [WF_REAL_F32] = { .digits = 24u, .stored = 23u, .exponent_bits = 8u },
    [WF_REAL_F64] = { .digits = 53u, .stored = 52u, .exponent_bits = 11u },
    [WF_REAL_F80] = { .digits = 64u, .stored = 64u, .exponent_bits = 15u },
    [WF_REAL_F128] = { .digits = 113u, .stored = 112u, .exponent_bits = 15u },
};

#define BUSTER_WF_SOFT_TOP ((unsigned __int128)1u << 127)

// The bytes that are part of a value: x87's format has 10 of its 16.
static inline uint32_t wf_real_value_bytes(WfRealFormat format)
{
    return (wf_real_layouts[format].stored + wf_real_layouts[format].exponent_bits + 1u) / 8u;
}

static inline unsigned __int128 wf_real_bits(WfRealFormat format, WfReal a)
{
    const uint32_t width = 8u * wf_real_value_bytes(format);
    unsigned __int128 bits;
    memcpy(&bits, &a, sizeof(bits));
    return width < 128u ? bits & (((unsigned __int128)1u << width) - 1u) : bits;
}

static inline WfReal wf_real_from_bits(WfRealFormat format, unsigned __int128 bits)
{
    // A fixed size, which isn't a call of memcpy.
    const uint32_t width = 8u * wf_real_value_bytes(format);
    const unsigned __int128 value = width < 128u ? bits & (((unsigned __int128)1u << width) - 1u) : bits;
    WfReal result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

static inline uint32_t wf_soft_leading_zeros(unsigned __int128 a)
{
    const uint64_t high = (uint64_t)(a >> 64);
    return high != 0u ? (uint32_t)__builtin_clzll(high) : 64u + (uint32_t)__builtin_clzll((uint64_t)a | 1u);
}

static inline WfSoft wf_soft_nan(void)
{
    return (WfSoft){
        .high = BUSTER_WF_SOFT_TOP | BUSTER_WF_SOFT_TOP >> 1,
        .kind = WF_SOFT_NAN,
    };
}

// (high:low) * 2^(exponent - 127) with the top bit of `high` moved into place, or 0.
static WfSoft wf_soft_normalize(WfSoft a)
{
    WfSoft result = a;
    result.kind = WF_SOFT_FINITE;
    if (result.high == 0u)
    {
        result.high = result.low;
        result.low = 0u;
        result.exponent -= 128;
    }
    if (result.high == 0u)
    {
        result.kind = WF_SOFT_ZERO;
    }
    else
    {
        const uint32_t shift = wf_soft_leading_zeros(result.high);
        if (shift != 0u)
        {
            result.high = result.high << shift | result.low >> (128u - shift);
            result.low <<= shift;
            result.exponent -= (int32_t)shift;
        }
    }
    return result;
}

static WfSoft wf_soft_unpack(WfRealFormat format, WfReal a)
{
    const WfRealLayout layout = wf_real_layouts[format];
    const unsigned __int128 bits = wf_real_bits(format, a);
    const int32_t largest = (1 << layout.exponent_bits) - 1;
    const int32_t bias = largest >> 1;
    const int32_t exponent = (int32_t)(uint32_t)(bits >> layout.stored) & largest;
    const bool leads = layout.stored == layout.digits; // whether the first digit is stored
    WfSoft result = {
        // Where memory hasn't the first digit, the exponent's lowest bit comes to its place, and that is 0 if it is 0 too.
        .high = bits << (128u - layout.digits) | (!leads && exponent != 0 ? BUSTER_WF_SOFT_TOP : 0u),
        .exponent = (exponent != 0 ? exponent : 1) - bias,
        .negative = (bits >> (layout.stored + layout.exponent_bits) & 1u) != 0u,
    };
    if (exponent != 0 && (result.high & BUSTER_WF_SOFT_TOP) == 0u)
    {
        // x87 has bit patterns that it takes for no value: an exponent without the first digit. No constant has one.
        result = wf_soft_nan();
    }
    else if (exponent == largest)
    {
        result.kind = result.high == BUSTER_WF_SOFT_TOP ? WF_SOFT_INFINITE : WF_SOFT_NAN;
    }
    else
    {
        const bool negative = result.negative;
        result = wf_soft_normalize(result);
        result.negative = negative;
    }
    return result;
}

// The value of FORMAT nearest to A, the even one of two. Every rounding is here.
static WfReal wf_soft_pack(WfRealFormat format, WfSoft a)
{
    const WfRealLayout layout = wf_real_layouts[format];
    const int32_t largest = (1 << layout.exponent_bits) - 1;
    const int32_t bias = largest >> 1;
    const unsigned __int128 first = (unsigned __int128)1u << (layout.digits - 1u);
    int32_t exponent = 0;
    unsigned __int128 significand = 0u;
    if (a.kind == WF_SOFT_FINITE)
    {
        // Below the least normal exponent a value has fewer digits, and at last none.
        const int32_t missing = a.exponent < 1 - bias ? 1 - bias - a.exponent : 0;
        const uint32_t dropped = 128u - layout.digits + (uint32_t)missing;
        exponent = missing != 0 ? 0 : a.exponent + bias;
        significand = dropped < 128u ? a.high >> dropped : 0u;
        if (dropped <= 128u)
        {
            const unsigned __int128 half = (unsigned __int128)1u << (dropped - 1u);
            const bool more = (a.high & (half - 1u)) != 0u || a.low != 0u;
            significand += (a.high & half) != 0u && (more || (significand & 1u) != 0u) ? 1u : 0u;
        }
        if (significand == first << 1)
        {
            significand = first;
            exponent += 1;
        }
        else if (exponent == 0 && significand == first)
        {
            exponent = 1;
        }
    }
    if (a.kind == WF_SOFT_NAN)
    {
        exponent = largest;
        significand = a.high >> (128u - layout.digits) | first | first >> 1;
    }
    else if (a.kind == WF_SOFT_INFINITE || exponent >= largest)
    {
        exponent = largest;
        significand = first;
    }
    const unsigned __int128 stored = layout.stored == layout.digits ? significand : significand & (first - 1u);
    const uint32_t top = (a.negative ? 1u : 0u) << layout.exponent_bits | (uint32_t)exponent;
    return wf_real_from_bits(format, (unsigned __int128)top << layout.stored | stored);
}

// ---------------------------------------------------------------------------
// 2. The four operations
// ---------------------------------------------------------------------------

// A by COUNT bits lower. The bits that go leave the lowest one set, so that a rounding still sees them.
static WfSoft wf_soft_shift_down(WfSoft a, uint32_t count)
{
    WfSoft result = a;
    if (count >= 256u)
    {
        result.high = 0u;
        result.low = 1u;
    }
    else if (count >= 128u)
    {
        const uint32_t shift = count - 128u;
        const bool lost = a.low != 0u || (shift != 0u && a.high << (128u - shift) != 0u);
        result.high = 0u;
        result.low = a.high >> shift | (lost ? 1u : 0u);
    }
    else if (count != 0u)
    {
        const bool lost = a.low << (128u - count) != 0u;
        result.high = a.high >> count;
        result.low = a.low >> count | a.high << (128u - count) | (lost ? 1u : 0u);
    }
    return result;
}

// The sum of two finite values. Bits are lost only of an operand that lies far below the other one. Then the first digit of
// the sum or difference stays within three places of the top, and a rounding, at the 113th at most, sees of the lost ones
// only that there were some.
static WfSoft wf_soft_sum(WfSoft a, WfSoft b)
{
    const bool swap = a.exponent != b.exponent ? a.exponent < b.exponent : (a.high != b.high ? a.high < b.high : a.low < b.low);
    // One place lower, the sum has room for its carry.
    const WfSoft x = wf_soft_shift_down(swap ? b : a, 1u);
    const WfSoft y = wf_soft_shift_down(swap ? a : b, 1u + (uint32_t)(swap ? b.exponent - a.exponent : a.exponent - b.exponent));
    WfSoft result = x;
    result.exponent += 1;
    if (x.negative == y.negative)
    {
        result.low = x.low + y.low;
        result.high = x.high + y.high + (result.low < x.low ? 1u : 0u);
    }
    else
    {
        result.low = x.low - y.low;
        result.high = x.high - y.high - (x.low < y.low ? 1u : 0u);
    }
    result = wf_soft_normalize(result);
    result.negative = result.kind == WF_SOFT_FINITE && x.negative; // x - x is +0
    return result;
}

static WfSoft wf_soft_product(WfSoft a, WfSoft b)
{
    const uint64_t a1 = (uint64_t)(a.high >> 64);
    const uint64_t a0 = (uint64_t)a.high;
    const uint64_t b1 = (uint64_t)(b.high >> 64);
    const uint64_t b0 = (uint64_t)b.high;
    const unsigned __int128 low = (unsigned __int128)a0 * b0;
    const unsigned __int128 cross = (unsigned __int128)a0 * b1;
    const unsigned __int128 other = (unsigned __int128)a1 * b0;
    const unsigned __int128 middle = (low >> 64) + (uint64_t)cross + (uint64_t)other;
    return wf_soft_normalize((WfSoft){
        .high = (unsigned __int128)a1 * b1 + (cross >> 64) + (other >> 64) + (middle >> 64),
        .low = middle << 64 | (uint64_t)low,
        .exponent = a.exponent + b.exponent + 1,
    });
}

// 128 digits of the quotient, one at a time, and whether there are more.
static WfSoft wf_soft_quotient(WfSoft a, WfSoft b)
{
    const unsigned __int128 divisor = b.high >> 1;
    unsigned __int128 rest = a.high >> 1;
    unsigned __int128 quotient = 0u;
    for (uint32_t i = 0u; i < 128u; i += 1u)
    {
        const bool digit = rest >= divisor;
        quotient = quotient << 1 | (digit ? 1u : 0u);
        rest = (digit ? rest - divisor : rest) << 1;
    }
    return wf_soft_normalize((WfSoft){
        .high = quotient,
        .low = rest != 0u ? 1u : 0u,
        .exponent = a.exponent - b.exponent,
    });
}

static WfSoft wf_soft_binary(WfRealOp op, WfSoft a, WfSoft b)
{
    WfSoft result;
    if (a.kind == WF_SOFT_NAN || b.kind == WF_SOFT_NAN)
    {
        result = a.kind == WF_SOFT_NAN ? a : b;
    }
    else if (op == WF_REAL_ADD || op == WF_REAL_SUB)
    {
        b.negative = b.negative != (op == WF_REAL_SUB);
        if (a.kind == WF_SOFT_INFINITE && b.kind == WF_SOFT_INFINITE && a.negative != b.negative)
        {
            result = wf_soft_nan();
        }
        else if (a.kind == WF_SOFT_FINITE && b.kind == WF_SOFT_FINITE)
        {
            result = wf_soft_sum(a, b);
        }
        else
        {
            // An infinity, a value and a zero, in this order: the first of them is the sum.
            result = a.kind >= b.kind ? a : b;
            result.negative = result.kind == WF_SOFT_ZERO ? a.negative && b.negative : result.negative;
        }
    }
    else
    {
        const bool multiplies = op == WF_REAL_MUL;
        const bool extremes = a.kind != WF_SOFT_FINITE && b.kind != WF_SOFT_FINITE; // two of 0 and the infinities
        if (extremes && (a.kind == b.kind) != multiplies)
        {
            result = wf_soft_nan();
        }
        else
        {
            if (a.kind == WF_SOFT_FINITE && b.kind == WF_SOFT_FINITE)
            {
                result = multiplies ? wf_soft_product(a, b) : wf_soft_quotient(a, b);
            }
            else
            {
                const bool grows = a.kind == WF_SOFT_INFINITE || b.kind == (multiplies ? WF_SOFT_INFINITE : WF_SOFT_ZERO);
                result = (WfSoft){ .kind = grows ? WF_SOFT_INFINITE : WF_SOFT_ZERO };
            }
            result.negative = a.negative != b.negative;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// 3. The interface
// ---------------------------------------------------------------------------

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_binary(WfRealFormat format, WfRealOp op, WfReal a, WfReal b)
{
    return wf_soft_pack(format, wf_soft_binary(op, wf_soft_unpack(format, a), wf_soft_unpack(format, b)));
}

// a * b + c, rounded once.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_fma(WfRealFormat format, WfReal a, WfReal b, WfReal c)
{
    const WfSoft product = wf_soft_binary(WF_REAL_MUL, wf_soft_unpack(format, a), wf_soft_unpack(format, b));
    return wf_soft_pack(format, wf_soft_binary(WF_REAL_ADD, product, wf_soft_unpack(format, c)));
}

// A value keeps its bits if the format stays the same.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_convert(WfRealFormat from, WfRealFormat to, WfReal a)
{
    return from == to ? a : wf_soft_pack(to, wf_soft_unpack(from, a));
}

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_from_int(WfRealFormat to, __int128 a, bool is_unsigned)
{
    const bool negative = !is_unsigned && a < 0;
    WfSoft value = wf_soft_normalize((WfSoft){
        .high = negative ? 0u - (unsigned __int128)a : (unsigned __int128)a,
        .exponent = 127,
    });
    value.negative = negative;
    return wf_soft_pack(to, value);
}

// A without its fraction, as an integer of BITS bits. Returns whether that type holds it. If not, OUT gets the nearest
// value that it does hold, and 0 for a NaN.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static bool wf_real_to_int(WfRealFormat from, WfReal a, uint32_t bits, bool is_unsigned, __int128* out)
{
    const WfSoft value = wf_soft_unpack(from, a);
    const unsigned __int128 most = ~(unsigned __int128)0u >> (128u - bits + (is_unsigned ? 0u : 1u));
    const unsigned __int128 limit = !value.negative ? most : (is_unsigned ? 0u : most + 1u);
    unsigned __int128 magnitude = 0u;
    bool fits = value.kind != WF_SOFT_NAN;
    if (value.kind == WF_SOFT_INFINITE || (value.kind == WF_SOFT_FINITE && value.exponent > 127))
    {
        fits = false;
        magnitude = limit;
    }
    else if (value.kind == WF_SOFT_FINITE && value.exponent >= 0)
    {
        magnitude = value.high >> (uint32_t)(127 - value.exponent);
        fits = magnitude <= limit;
        magnitude = fits ? magnitude : limit;
    }
    *out = (__int128)(value.negative ? 0u - magnitude : magnitude);
    return fits;
}

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_negate(WfRealFormat format, WfReal a)
{
    const WfRealLayout layout = wf_real_layouts[format];
    return wf_real_from_bits(format, wf_real_bits(format, a) ^ (unsigned __int128)1u << (layout.stored + layout.exponent_bits));
}

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfRealOrder wf_real_compare(WfRealFormat format, WfReal a, WfReal b)
{
    const WfSoft x = wf_soft_unpack(format, a);
    const WfSoft y = wf_soft_unpack(format, b);
    const int32_t x_sign = x.kind == WF_SOFT_ZERO ? 0 : (x.negative ? -1 : 1);
    const int32_t y_sign = y.kind == WF_SOFT_ZERO ? 0 : (y.negative ? -1 : 1);
    WfRealOrder result;
    if (x.kind == WF_SOFT_NAN || y.kind == WF_SOFT_NAN)
    {
        result = WF_REAL_UNORDERED;
    }
    else if (x_sign != y_sign)
    {
        result = x_sign < y_sign ? WF_REAL_LESS : WF_REAL_GREATER;
    }
    else
    {
        const bool finite = x.kind == WF_SOFT_FINITE && y.kind == WF_SOFT_FINITE;
        const bool equal = x.kind == y.kind && (!finite || (x.exponent == y.exponent && x.high == y.high));
        const bool smaller = x.kind != y.kind ? x.kind < y.kind : (x.exponent != y.exponent ? x.exponent < y.exponent : x.high < y.high);
        result = equal ? WF_REAL_EQUAL : (smaller == (x_sign > 0) ? WF_REAL_LESS : WF_REAL_GREATER);
    }
    return result;
}

// C23 fmaximum_num / fminimum_num (IEEE 754-2019 maximumNumber / minimumNumber): returns the numeric operand when one is NaN,
// quiets a NaN when both are NaN (matching clang's constant folding), and orders -0.0 strictly below +0.0.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_num_extrema(WfRealFormat format, WfReal a, WfReal b, bool is_max)
{
    const WfSoft x = wf_soft_unpack(format, a);
    const WfSoft y = wf_soft_unpack(format, b);
    WfReal result = a;
    if (x.kind == WF_SOFT_NAN && y.kind == WF_SOFT_NAN)
    {
        result = wf_soft_pack(format, y);
    }
    else if (x.kind == WF_SOFT_NAN)
    {
        result = b;
    }
    else if (y.kind == WF_SOFT_NAN)
    {
        result = a;
    }
    else
    {
        const WfRealOrder order = wf_real_compare(format, a, b);
        if (order == WF_REAL_EQUAL)
        {
            result = (x.negative == is_max) ? b : a;
        }
        else
        {
            result = ((order == WF_REAL_GREATER) == is_max) ? a : b;
        }
    }
    return result;
}

// A as an object of the target has it, the lowest byte first: 4, 8 or 16 bytes. The 6 behind x87's 10 are 0.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static void wf_real_store(WfRealFormat format, WfReal a, uint8_t* bytes)
{
    const unsigned __int128 bits = wf_real_bits(format, a);
    if (format == WF_REAL_F32)
    {
        memcpy(bytes, &bits, 4u);
    }
    else if (format == WF_REAL_F64)
    {
        memcpy(bytes, &bits, 8u);
    }
    else
    {
        memcpy(bytes, &bits, 16u);
    }
}

// ---------------------------------------------------------------------------
// 4. Complex values
// ---------------------------------------------------------------------------

// Each step below is one operation of the format, rounded. The formulas, their order and what they do about infinities
// are clang's (HandleComplexComplexMul and HandleComplexComplexDiv in ExprConstant.cpp), which has them from C17 G.5.1.

static WfReal wf_real_constant(WfRealFormat format, WfSoftKind kind, bool negative)
{
    return wf_soft_pack(format, (WfSoft){ .kind = (uint8_t)kind, .negative = negative });
}

// x * y + z * w, or x * y - z * w.
static WfReal wf_real_complex_sum(WfRealFormat format, WfRealOp op, WfReal x, WfReal y, WfReal z, WfReal w)
{
    return wf_real_binary(format, op, wf_real_binary(format, WF_REAL_MUL, x, y), wf_real_binary(format, WF_REAL_MUL, z, w));
}

// 1 for an infinity and 0 for any other value, with its sign.
static WfReal wf_real_boxed(WfRealFormat format, WfReal a)
{
    const WfSoft value = wf_soft_unpack(format, a);
    return wf_soft_pack(format, (WfSoft){
                                    .high = BUSTER_WF_SOFT_TOP,
                                    .kind = value.kind == WF_SOFT_INFINITE ? WF_SOFT_FINITE : WF_SOFT_ZERO,
                                    .negative = value.negative,
                                });
}

// 0 with its sign for a NaN, and any other value as it is.
static WfReal wf_real_without_nan(WfRealFormat format, WfReal a)
{
    const WfSoft value = wf_soft_unpack(format, a);
    return value.kind == WF_SOFT_NAN ? wf_real_constant(format, WF_SOFT_ZERO, value.negative) : a;
}

static inline uint8_t wf_real_kind(WfRealFormat format, WfReal a)
{
    return wf_soft_unpack(format, a).kind;
}

// A * 2^POWER, rounded once.
static WfReal wf_real_scale(WfRealFormat format, WfReal a, int32_t power)
{
    WfSoft value = wf_soft_unpack(format, a);
    value.exponent += power;
    return wf_soft_pack(format, value);
}

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static void wf_real_complex_mul(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2])
{
    WfReal x[4] = { a[0], a[1], b[0], b[1] };
    out[0] = wf_real_complex_sum(format, WF_REAL_SUB, x[0], x[2], x[1], x[3]);
    out[1] = wf_real_complex_sum(format, WF_REAL_ADD, x[0], x[3], x[1], x[2]);
    if (wf_real_kind(format, out[0]) == WF_SOFT_NAN && wf_real_kind(format, out[1]) == WF_SOFT_NAN)
    {
        // An infinite factor, or an infinite partial product, makes the product infinite.
        bool infinite = false;
        for (uint32_t i = 0u; i < 2u; i += 1u)
        {
            WfReal* const factor = x + 2u * i;
            WfReal* const other = x + 2u * (1u - i);
            if (wf_real_kind(format, factor[0]) == WF_SOFT_INFINITE || wf_real_kind(format, factor[1]) == WF_SOFT_INFINITE)
            {
                infinite = true;
                for (uint32_t k = 0u; k < 2u; k += 1u)
                {
                    factor[k] = wf_real_boxed(format, factor[k]);
                    other[k] = wf_real_without_nan(format, other[k]);
                }
            }
        }
        for (uint32_t i = 0u; i < 4u && !infinite; i += 1u)
        {
            infinite = wf_real_kind(format, wf_real_binary(format, WF_REAL_MUL, x[i >> 1], x[2u + (i & 1u)])) == WF_SOFT_INFINITE;
            for (uint32_t k = 0u; k < 4u && infinite; k += 1u)
            {
                x[k] = wf_real_without_nan(format, x[k]);
            }
        }
        if (infinite)
        {
            const WfReal infinity = wf_real_constant(format, WF_SOFT_INFINITE, false);
            out[0] = wf_real_binary(format, WF_REAL_MUL, infinity, wf_real_complex_sum(format, WF_REAL_SUB, x[0], x[2], x[1], x[3]));
            out[1] = wf_real_binary(format, WF_REAL_MUL, infinity, wf_real_complex_sum(format, WF_REAL_ADD, x[0], x[3], x[1], x[2]));
        }
    }
}

// Where a value's kind stands when the larger of two is looked for, as LLVM's maxnum has it: a quiet NaN gives way to any
// value, and a signaling one to none.
static inline int32_t wf_soft_rank(WfSoft a)
{
    const bool quiet = (a.high & BUSTER_WF_SOFT_TOP >> 1) != 0u;
    return a.kind != WF_SOFT_NAN ? (int32_t)a.kind : (quiet ? -1 : WF_SOFT_NAN);
}

BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static void wf_real_complex_div(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2])
{
    const WfSoft parts[2] = { wf_soft_unpack(format, b[0]), wf_soft_unpack(format, b[1]) };
    const int32_t ranks[2] = { wf_soft_rank(parts[0]), wf_soft_rank(parts[1]) };
    const bool first = ranks[0] != ranks[1] ? ranks[0] > ranks[1] : parts[0].exponent >= parts[1].exponent;
    const WfSoft* const larger = parts + (first ? 0u : 1u); // without their signs
    // The divisor is scaled to have its larger part in [1, 2), so that its square neither overflows nor vanishes.
    const int32_t scale = larger->kind == WF_SOFT_FINITE ? larger->exponent : 0;
    const WfReal c = wf_real_scale(format, b[0], -scale);
    const WfReal d = wf_real_scale(format, b[1], -scale);
    const WfReal divisor = wf_real_complex_sum(format, WF_REAL_ADD, c, c, d, d);
    out[0] = wf_real_scale(format, wf_real_binary(format, WF_REAL_DIV, wf_real_complex_sum(format, WF_REAL_ADD, a[0], c, a[1], d), divisor), -scale);
    out[1] = wf_real_scale(format, wf_real_binary(format, WF_REAL_DIV, wf_real_complex_sum(format, WF_REAL_SUB, a[1], c, a[0], d), divisor), -scale);
    if (wf_real_kind(format, out[0]) == WF_SOFT_NAN && wf_real_kind(format, out[1]) == WF_SOFT_NAN)
    {
        const WfSoft dividend[2] = { wf_soft_unpack(format, a[0]), wf_soft_unpack(format, a[1]) };
        const bool divisor_finite = parts[0].kind <= WF_SOFT_FINITE && parts[1].kind <= WF_SOFT_FINITE;
        const bool dividend_finite = dividend[0].kind <= WF_SOFT_FINITE && dividend[1].kind <= WF_SOFT_FINITE;
        const WfSoft sum = wf_soft_unpack(format, divisor);
        if (sum.kind == WF_SOFT_ZERO && !sum.negative && (dividend[0].kind != WF_SOFT_NAN || dividend[1].kind != WF_SOFT_NAN))
        {
            const WfReal infinity = wf_real_constant(format, WF_SOFT_INFINITE, parts[0].negative);
            out[0] = wf_real_binary(format, WF_REAL_MUL, infinity, a[0]);
            out[1] = wf_real_binary(format, WF_REAL_MUL, infinity, a[1]);
        }
        else if ((dividend[0].kind == WF_SOFT_INFINITE || dividend[1].kind == WF_SOFT_INFINITE) && divisor_finite)
        {
            const WfReal infinity = wf_real_constant(format, WF_SOFT_INFINITE, false);
            const WfReal x = wf_real_boxed(format, a[0]);
            const WfReal y = wf_real_boxed(format, a[1]);
            out[0] = wf_real_binary(format, WF_REAL_MUL, infinity, wf_real_complex_sum(format, WF_REAL_ADD, x, c, y, d));
            out[1] = wf_real_binary(format, WF_REAL_MUL, infinity, wf_real_complex_sum(format, WF_REAL_SUB, y, c, x, d));
        }
        else if (larger->kind == WF_SOFT_INFINITE && dividend_finite)
        {
            const WfReal zero = wf_real_constant(format, WF_SOFT_ZERO, false);
            const WfReal x = wf_real_boxed(format, b[0]);
            const WfReal y = wf_real_boxed(format, b[1]);
            out[0] = wf_real_binary(format, WF_REAL_MUL, zero, wf_real_complex_sum(format, WF_REAL_ADD, a[0], x, a[1], y));
            out[1] = wf_real_binary(format, WF_REAL_MUL, zero, wf_real_complex_sum(format, WF_REAL_SUB, a[1], x, a[0], y));
        }
    }
}

// ---------------------------------------------------------------------------
// 5. Literals
// ---------------------------------------------------------------------------

// Unsigned integers of many limbs, the lowest first.

// The lexer's longest literal has fewer characters. In a longer one the digits behind these count only as more than 0.
#define BUSTER_WF_REAL_DIGITS 4096u
// Decimal exponents past this give an infinity or zero in every format: binary128 ends at 1.2e4932 and at 3.2e-4966.
#define BUSTER_WF_REAL_POWER_MAX 5000
// 5^(BUSTER_WF_REAL_DIGITS + BUSTER_WF_REAL_POWER_MAX) has 660 limbs, and a dividend 4 more than its divisor.
#define BUSTER_WF_REAL_LIMBS 672u

// VALUE * FACTOR + ADDEND in place. Returns the new count of limbs.
static uint32_t wf_limbs_multiply(uint32_t* value, uint32_t count, uint32_t factor, uint32_t addend)
{
    uint64_t carry = addend;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        carry += (uint64_t)value[i] * factor;
        value[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry != 0u)
    {
        value[count] = (uint32_t)carry;
        count += 1u;
    }
    return count;
}

// VALUE * 5^POWER in place. Returns the new count of limbs.
static uint32_t wf_limbs_multiply_power(uint32_t* value, uint32_t count, uint32_t power)
{
    for (; power >= 13u; power -= 13u)
    {
        count = wf_limbs_multiply(value, count, UINT32_C(1220703125), 0u); // 5^13, the last that fits
    }
    uint32_t factor = 1u;
    for (; power != 0u; power -= 1u)
    {
        factor *= 5u;
    }
    return wf_limbs_multiply(value, count, factor, 0u);
}

static inline uint32_t wf_limbs_bits(const uint32_t* value, uint32_t count)
{
    return 32u * count - (uint32_t)__builtin_clz(value[count - 1u]);
}

// OUT = VALUE * 2^SHIFT in OUT_COUNT limbs, which hold it. Returns whether a negative shift lost anything but zeros.
static bool wf_limbs_shift(uint32_t* out, uint32_t out_count, const uint32_t* value, uint32_t count, int32_t shift)
{
    const uint32_t bit = (uint32_t)-shift & 31u;
    const int32_t limb = (-shift - (int32_t)bit) / 32; // of the value, for the first one of OUT
    for (uint32_t i = 0u; i < out_count; i += 1u)
    {
        const int32_t at = limb + (int32_t)i;
        const uint32_t low = at >= 0 && at < (int32_t)count ? value[at] : 0u;
        const uint32_t high = at + 1 >= 0 && at + 1 < (int32_t)count ? value[at + 1] : 0u;
        out[i] = (uint32_t)(((uint64_t)high << 32 | low) >> bit);
    }
    bool lost = false;
    for (int32_t i = 0; i <= limb && i < (int32_t)count; i += 1)
    {
        lost = lost || (i < limb ? value[i] : value[i] & ((UINT32_C(1) << bit) - 1u)) != 0u;
    }
    return lost;
}

// The 128 bits of A / B, which has no more, by Knuth's algorithm D. A has COUNT + 4 limbs and B COUNT, two or more with the
// top bit set. The remainder is left in A.
static unsigned __int128 wf_limbs_divide(uint32_t* a, const uint32_t* b, uint32_t count)
{
    unsigned __int128 quotient = 0u;
    for (uint32_t j = 4u; j-- > 0u;)
    {
        uint32_t* const rest = a + j;
        const uint64_t top = (uint64_t)rest[count] << 32 | rest[count - 1u];
        uint64_t digit = top / b[count - 1u];
        uint64_t left = top % b[count - 1u];
        while (left <= UINT32_MAX && (digit > UINT32_MAX || digit * b[count - 2u] > (left << 32 | rest[count - 2u])))
        {
            digit -= 1u;
            left += b[count - 1u];
        }
        uint64_t carry = 0u;
        uint64_t borrow = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            carry += digit * b[i];
            const uint64_t difference = (uint64_t)rest[i] - (uint32_t)carry - borrow;
            rest[i] = (uint32_t)difference;
            borrow = difference >> 63;
            carry >>= 32;
        }
        const uint64_t difference = (uint64_t)rest[count] - carry - borrow;
        rest[count] = (uint32_t)difference;
        if (difference >> 63 != 0u)
        {
            // One too many, which happens for about one digit in two thousand million.
            digit -= 1u;
            carry = 0u;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                carry += (uint64_t)rest[i] + b[i];
                rest[i] = (uint32_t)carry;
                carry >>= 32;
            }
            rest[count] += (uint32_t)carry;
        }
        quotient = quotient << 32 | digit;
    }
    return quotient;
}

// INTEGER * 2^POWER, plus something smaller than its last digit if MORE is set.
static WfSoft wf_soft_from_integer(unsigned __int128 integer, int32_t power, bool more)
{
    WfSoft result = wf_soft_normalize((WfSoft){
        .high = integer,
        .exponent = 127 + power,
    });
    result.low = more ? 1u : 0u;
    return result;
}

// The exponent behind a literal's `e` or `p`, or 0 without its digits; *AT moves past it. Far outside every format it
// stands still, where the literal's own digits can't bring it back.
static int32_t wf_real_parse_exponent(const char** at, char letter)
{
    const char* p = *at;
    int32_t result = 0;
    if ((*p | 0x20) == letter)
    {
        p += 1;
        const bool negative = *p == '-';
        p += *p == '-' || *p == '+' ? 1 : 0;
        if ((uint32_t)(*p - '0') <= 9u)
        {
            for (; (uint32_t)(*p - '0') <= 9u; p += 1)
            {
                result = result < 100000000 ? result * 10 + (*p - '0') : result;
            }
            result = negative ? -result : result;
            *at = p;
        }
    }
    return result;
}

static inline uint32_t wf_real_hexadecimal_digit(char c)
{
    const uint32_t digit = (uint32_t)(c - '0');
    const uint32_t letter = (uint32_t)((c | 0x20) - 'a');
    return digit <= 9u ? digit : (letter <= 5u ? letter + 10u : 16u);
}

static WfSoft wf_real_parse_hexadecimal(const char* digits, const char** end)
{
    unsigned __int128 integer = 0u;
    int32_t power = 0;
    bool more = false;
    bool point = false;
    const char* p = digits;
    for (; wf_real_hexadecimal_digit(*p) < 16u || (*p == '.' && !point); p += 1)
    {
        if (*p == '.')
        {
            point = true;
        }
        else
        {
            const uint32_t digit = wf_real_hexadecimal_digit(*p);
            const bool room = integer >> 124 == 0u;
            integer = room ? integer << 4 | digit : integer;
            more = more || (!room && digit != 0u);
            power += (room ? 0 : 4) - (point ? 4 : 0);
        }
    }
    power += wf_real_parse_exponent(&p, 'p');
    *end = p;
    return wf_soft_from_integer(integer, power, more);
}

// The value is D * 10^E for the digits D. With E >= 0 that is the integer D * 5^E and a power of two; otherwise D / 5^-E is
// divided out to 128 bits. Both are exact, the first in its limbs and the second with its remainder.
static WfSoft wf_real_parse_decimal(const char* text, const char** end)
{
    uint32_t limbs[BUSTER_WF_REAL_LIMBS];
    uint32_t count = 0u;
    uint32_t chunk = 0u;
    uint32_t chunk_scale = 1u;
    uint32_t kept = 0u;
    int32_t power = 0;
    bool more = false;
    bool point = false;
    bool seen = false;
    const char* p = text;
    for (; (uint32_t)(*p - '0') <= 9u || (*p == '.' && !point); p += 1)
    {
        if (*p == '.')
        {
            point = true;
        }
        else
        {
            const uint32_t digit = (uint32_t)(*p - '0');
            const bool leading = kept == 0u && digit == 0u;
            const bool room = kept < BUSTER_WF_REAL_DIGITS;
            seen = true;
            power += (room ? 0 : 1) - (point ? 1 : 0);
            more = more || (!room && digit != 0u);
            if (!leading && room)
            {
                kept += 1u;
                chunk = chunk * 10u + digit;
                chunk_scale *= 10u;
                if (chunk_scale == UINT32_C(1000000000))
                {
                    count = wf_limbs_multiply(limbs, count, chunk_scale, chunk);
                    chunk = 0u;
                    chunk_scale = 1u;
                }
            }
        }
    }
    count = wf_limbs_multiply(limbs, count, chunk_scale, chunk);
    WfSoft result = { .kind = WF_SOFT_ZERO };
    if (!seen)
    {
        p = text;
    }
    else
    {
        power += wf_real_parse_exponent(&p, 'e');
        const int32_t magnitude = power + (int32_t)kept; // the value is below 10^magnitude, and at least a tenth of that
        if (kept != 0u && magnitude > BUSTER_WF_REAL_POWER_MAX)
        {
            result.kind = WF_SOFT_INFINITE;
        }
        else if (kept != 0u && magnitude >= -BUSTER_WF_REAL_POWER_MAX)
        {
            uint32_t top[BUSTER_WF_REAL_LIMBS];
            if (power >= 0)
            {
                count = wf_limbs_multiply_power(limbs, count, (uint32_t)power);
                const int32_t shift = 128 - (int32_t)wf_limbs_bits(limbs, count);
                more = wf_limbs_shift(top, 4u, limbs, count, shift) || more;
                unsigned __int128 integer = 0u;
                memcpy(&integer, top, sizeof(integer));
                result = wf_soft_from_integer(integer, power - shift, more);
            }
            else
            {
                uint32_t divisor[BUSTER_WF_REAL_LIMBS];
                divisor[0] = 1u;
                const uint32_t divisor_count = wf_limbs_multiply_power(divisor, 1u, (uint32_t)-power);
                const uint32_t wide = divisor_count < 2u ? 2u : divisor_count;
                // The divisor fills its limbs, and the dividend has 127 bits more: so the quotient has 127 or 128.
                const int32_t divisor_shift = (int32_t)(32u * wide - wf_limbs_bits(divisor, divisor_count));
                const int32_t shift = (int32_t)(32u * wide + 127u) - (int32_t)wf_limbs_bits(limbs, count);
                more = wf_limbs_shift(top, wide + 4u, limbs, count, shift) || more;
                uint32_t scaled[BUSTER_WF_REAL_LIMBS];
                (void)wf_limbs_shift(scaled, wide, divisor, divisor_count, divisor_shift);
                const unsigned __int128 quotient = wf_limbs_divide(top, scaled, wide);
                for (uint32_t i = 0u; i < wide; i += 1u)
                {
                    more = more || top[i] != 0u;
                }
                result = wf_soft_from_integer(quotient, power + divisor_shift - shift, more);
            }
        }
    }
    *end = p;
    return result;
}

// The value of the decimal or hexadecimal literal at TEXT, which ends with a character that is none of its own, such as a
// NUL. *END is the first one behind it, a suffix for example, or TEXT if there are no digits. As strtod has it, an exponent
// without digits and an `x` without any aren't part of it.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static WfReal wf_real_parse(WfRealFormat format, const char* text, const char** end)
{
    const bool hexadecimal = text[0] == '0' && (text[1] | 0x20) == 'x' &&
                             (wf_real_hexadecimal_digit(text[2]) < 16u || (text[2] == '.' && wf_real_hexadecimal_digit(text[3]) < 16u));
    return wf_soft_pack(format, hexadecimal ? wf_real_parse_hexadecimal(text + 2, end) : wf_real_parse_decimal(text, end));
}

// The least value of x87's format, 2^-16445, is 5^16445 / 10^16445: 1,195 limbs, and 1,279 groups of 9 digits.
#define BUSTER_WF_REAL_SPELL_LIMBS 1200u
#define BUSTER_WF_REAL_SPELL_GROUPS 1281u
#define BUSTER_WF_REAL_SPELL_DIGITS 21u

// A as clang spells it in a predefined macro, with 21 digits and an L: what printf writes for "%#.21LgL", at most
// BUSTER_WF_REAL_SPELL_F80_MAX bytes with the NUL. Returns the length without it.
BUSTER_WF_REAL_COLD BUSTER_MAYBE_UNUSED
static uint32_t wf_real_spell_f80(WfF80 a, char* out)
{
    const WfSoft value = wf_soft_unpack(WF_REAL_F80, (WfReal){ .f80 = a });
    uint32_t length = 0u;
    if (value.negative)
    {
        out[length] = '-';
        length += 1u;
    }
    if (value.kind == WF_SOFT_INFINITE || value.kind == WF_SOFT_NAN)
    {
        memcpy(out + length, value.kind == WF_SOFT_NAN ? "nan" : "inf", 3u);
        length += 3u;
    }
    else
    {
        // The digits of an integer, value * 10^-power.
        uint32_t limbs[BUSTER_WF_REAL_SPELL_LIMBS];
        uint32_t groups[BUSTER_WF_REAL_SPELL_GROUPS]; // of nine digits, the lowest first
        uint32_t group_count = 0u;
        uint32_t count = 0u;
        int32_t power = 0;
        if (value.kind == WF_SOFT_FINITE)
        {
            const uint64_t significand = (uint64_t)(value.high >> 64);
            const uint32_t zeros = (uint32_t)__builtin_ctzll(significand);
            const uint64_t odd = significand >> zeros;
            const int32_t exponent = value.exponent - 63 + (int32_t)zeros; // the value is odd * 2^exponent
            const uint32_t halves[2] = { (uint32_t)odd, (uint32_t)(odd >> 32) };
            if (exponent >= 0)
            {
                count = ((uint32_t)exponent + 64u + 31u) / 32u;
                (void)wf_limbs_shift(limbs, count, halves, 2u, exponent);
            }
            else
            {
                memcpy(limbs, halves, sizeof(halves));
                count = wf_limbs_multiply_power(limbs, halves[1] != 0u ? 2u : 1u, (uint32_t)-exponent);
                power = exponent;
            }
        }
        while (count != 0u && limbs[count - 1u] == 0u)
        {
            count -= 1u;
        }
        while (count != 0u)
        {
            uint64_t rest = 0u;
            for (uint32_t i = count; i-- > 0u;)
            {
                rest = rest << 32 | limbs[i];
                limbs[i] = (uint32_t)(rest / UINT32_C(1000000000));
                rest %= UINT32_C(1000000000);
            }
            groups[group_count] = (uint32_t)rest;
            group_count += 1u;
            count -= limbs[count - 1u] == 0u ? 1u : 0u;
        }
        // The first 21 digits and whether the rest is more than, or just, half of the last one.
        char digits[BUSTER_WF_REAL_SPELL_DIGITS];
        uint32_t digit_count = 0u;
        uint32_t next = 0u;
        bool more = false;
        int32_t decimal = power - 1; // of the first digit
        for (uint32_t i = group_count; i-- > 0u;)
        {
            uint32_t scale = UINT32_C(100000000);
            for (uint32_t k = 0u; k < 9u; k += 1u)
            {
                const uint32_t digit = groups[i] / scale % 10u;
                scale /= 10u;
                if (digit_count != 0u || digit != 0u)
                {
                    decimal += 1;
                    more = more || (digit_count > BUSTER_WF_REAL_SPELL_DIGITS && digit != 0u);
                    next = digit_count == BUSTER_WF_REAL_SPELL_DIGITS ? digit : next;
                    if (digit_count < BUSTER_WF_REAL_SPELL_DIGITS)
                    {
                        digits[digit_count] = (char)('0' + digit);
                    }
                    digit_count += 1u;
                }
            }
        }
        for (; digit_count < BUSTER_WF_REAL_SPELL_DIGITS; digit_count += 1u)
        {
            digits[digit_count] = '0';
        }
        if (next > 5u || (next == 5u && (more || ((uint32_t)digits[BUSTER_WF_REAL_SPELL_DIGITS - 1u] & 1u) != 0u)))
        {
            uint32_t i = BUSTER_WF_REAL_SPELL_DIGITS;
            while (i != 0u && digits[i - 1u] == '9')
            {
                i -= 1u;
                digits[i] = '0';
            }
            if (i != 0u)
            {
                digits[i - 1u] = (char)(digits[i - 1u] + 1);
            }
            else
            {
                digits[0] = '1';
                decimal += 1;
            }
        }
        decimal = value.kind == WF_SOFT_ZERO ? 0 : decimal;
        const bool scientific = decimal < -4 || decimal >= (int32_t)BUSTER_WF_REAL_SPELL_DIGITS;
        const int32_t whole = scientific ? 0 : decimal; // the digit in front of the point, or behind it by so many zeros
        if (whole < 0)
        {
            memcpy(out + length, "0.000", 5u);
            length += (uint32_t)(1 - whole);
        }
        for (uint32_t i = 0u; i < BUSTER_WF_REAL_SPELL_DIGITS; i += 1u)
        {
            out[length] = digits[i];
            length += 1u;
            if ((int32_t)i == whole)
            {
                out[length] = '.';
                length += 1u;
            }
        }
        if (scientific)
        {
            const uint32_t size = (uint32_t)(decimal < 0 ? -decimal : decimal);
            out[length] = 'e';
            out[length + 1u] = decimal < 0 ? '-' : '+';
            length += 2u;
            for (uint32_t scale = size >= 1000u ? 1000u : (size >= 100u ? 100u : 10u); scale != 0u; scale /= 10u)
            {
                out[length] = (char)('0' + size / scale % 10u);
                length += 1u;
            }
        }
    }
    out[length] = 'L';
    out[length + 1u] = '\0';
    return length + 1u;
}
