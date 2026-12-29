// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// One operation on two integers of a size and a sign, without a C type, which the constants of compiler/constant.c and
// `#if` share (docs/c-types-and-constants.md, "Values and addresses"). compiler/number.c has the floating values.
// Part of compiler/unit.c's unit.

// What an operation on two integers met on the way to its value.
typedef enum WfIntOutcome
{
    WF_INT_FITS,
    WF_INT_OVERFLOWS,        // the type doesn't hold the result, or a shift is out of range: the value is clang's
    WF_INT_DIVIDE_OVERFLOWS, // the least value divided by -1
    WF_INT_BY_ZERO,          // no value
} WfIntOutcome;

// VALUE cut to an integer type: as the type's own value, so an unsigned one isn't negative below 128 bits. An unsigned value
// of 128 bits is held in its bits.
static inline __int128 wf_int_wrap(__int128 value, uint32_t bits, bool is_unsigned)
{
    __int128 result = value;
    if (bits < 128u)
    {
        const unsigned __int128 low = (unsigned __int128)value & (((unsigned __int128)1 << bits) - 1u);
        const unsigned __int128 sign = is_unsigned ? 0u : (unsigned __int128)1 << (bits - 1u);
        result = (__int128)((low ^ sign) - sign);
    }
    return result;
}

static inline bool wf_int_less(__int128 a, __int128 b, bool is_unsigned)
{
    return is_unsigned ? (unsigned __int128)a < (unsigned __int128)b : a < b;
}

// `a << b` or `a >> b`. Out of range, clang shifts by the largest count there is, and by a negative count the other way.
static WfIntOutcome wf_int_shift(bool left, __int128 a, __int128 b, uint32_t bits, bool is_unsigned, bool b_unsigned, __int128* out)
{
    const bool opposite = !b_unsigned && b < 0;
    const unsigned __int128 size = opposite ? 0u - (unsigned __int128)b : (unsigned __int128)b;
    const bool out_of_range = opposite || size >= bits;
    const uint32_t count = size >= bits ? bits - 1u : (uint32_t)size;
    bool lost = false;
    if (left != opposite)
    {
        *out = wf_int_wrap((__int128)((unsigned __int128)a << count), bits, is_unsigned);
        // C17 6.5.7p4: a signed value has to be representable, and not negative before.
        lost = !is_unsigned && (a < 0 || (*out >> count) != a);
    }
    else
    {
        *out = is_unsigned ? (__int128)((unsigned __int128)a >> count) : a >> count;
    }
    return out_of_range || lost ? WF_INT_OVERFLOWS : WF_INT_FITS;
}

// The quotient or the remainder of two int64_t. True if there is none.
static inline bool wf_int_divide64(int64_t a, int64_t b, bool remainder, int64_t* out)
{
    const bool none = b == 0 || (b == -1 && a == INT64_MIN);
    const int64_t divisor = none ? 1 : b;
    *out = remainder ? a % divisor : a / divisor;
    return none;
}

// a shifted by b. True where b or a is negative, where b is more than 62, or if a bit is lost to the left.
static inline bool wf_int_shift64(int64_t a, int64_t b, bool left, int64_t* out)
{
    const bool none = b < 0 || b > 62 || a < 0 || (left && a > (INT64_MAX >> (b & 63)));
    const uint32_t count = none ? 0u : (uint32_t)b;
    *out = none ? 0 : (left ? a << count : a >> count);
    return none;
}

// The operator OP, a token from `|` to `%`, on two int64_t, as nearly every operator of a #if has them. False for what needs a closer look: an
// overflow, a division by zero, a shift as in wf_int_shift64.
static inline bool wf_int_signed64(uint8_t op, int64_t a, int64_t b, int64_t* out)
{
    int64_t value = 0;
    bool over = false;
    switch (op)
    {
        case WF_TOK_BITOR: value = a | b; break;
        case WF_TOK_BITXOR: value = a ^ b; break;
        case WF_TOK_AMP: value = a & b; break;
        case WF_TOK_EQ: value = a == b; break;
        case WF_TOK_NE: value = a != b; break;
        case WF_TOK_LT: value = a < b; break;
        case WF_TOK_LE: value = a <= b; break;
        case WF_TOK_GT: value = a > b; break;
        case WF_TOK_GE: value = a >= b; break;
        case WF_TOK_SHL: over = wf_int_shift64(a, b, true, &value); break;
        case WF_TOK_SHR: over = wf_int_shift64(a, b, false, &value); break;
        case WF_TOK_PLUS: over = __builtin_add_overflow(a, b, &value); break;
        case WF_TOK_MINUS: over = __builtin_sub_overflow(a, b, &value); break;
        case WF_TOK_STAR: over = __builtin_mul_overflow(a, b, &value); break;
        case WF_TOK_SLASH: over = wf_int_divide64(a, b, false, &value); break;
        case WF_TOK_PERCENT: over = wf_int_divide64(a, b, true, &value); break;
        default: over = true; break;
    }
    *out = value;
    return !over;
}

// The operator OP, a token from `|` to `%`, on two values of one integer type; a shift's count has a type of its own, of which
// only the sign matters. A comparison gives 0 or 1.
static WfIntOutcome wf_int_binary(uint8_t op, __int128 a, __int128 b, uint32_t bits, bool is_unsigned, bool b_unsigned, __int128* out)
{
    WfIntOutcome outcome = WF_INT_FITS;
    __int128 value = 0;
    bool over = false;
    switch (op)
    {
        case WF_TOK_BITOR: value = a | b; break;
        case WF_TOK_BITXOR: value = a ^ b; break;
        case WF_TOK_AMP: value = a & b; break;
        case WF_TOK_EQ: value = a == b; break;
        case WF_TOK_NE: value = a != b; break;
        case WF_TOK_LT: value = wf_int_less(a, b, is_unsigned); break;
        case WF_TOK_LE: value = !wf_int_less(b, a, is_unsigned); break;
        case WF_TOK_GT: value = wf_int_less(b, a, is_unsigned); break;
        case WF_TOK_GE: value = !wf_int_less(a, b, is_unsigned); break;
        case WF_TOK_SHL: outcome = wf_int_shift(true, a, b, bits, is_unsigned, b_unsigned, &value); break;
        case WF_TOK_SHR: outcome = wf_int_shift(false, a, b, bits, is_unsigned, b_unsigned, &value); break;
        case WF_TOK_PLUS: over = __builtin_add_overflow(a, b, &value); break;
        case WF_TOK_MINUS: over = __builtin_sub_overflow(a, b, &value); break;
        case WF_TOK_STAR: over = __builtin_mul_overflow(a, b, &value); break;
        case WF_TOK_SLASH:
        case WF_TOK_PERCENT:
            if (b == 0)
            {
                outcome = WF_INT_BY_ZERO;
            }
            else if (!is_unsigned && b == -1)
            {
                // The host can't divide its own least value by -1 either.
                over = a == -((__int128)1 << (bits - 2u)) * 2;
                value = op == WF_TOK_SLASH ? (__int128)(0u - (unsigned __int128)a) : 0;
                outcome = over ? WF_INT_DIVIDE_OVERFLOWS : WF_INT_FITS;
            }
            else if (is_unsigned)
            {
                value = (__int128)(op == WF_TOK_SLASH ? (unsigned __int128)a / (unsigned __int128)b : (unsigned __int128)a % (unsigned __int128)b);
            }
            else
            {
                value = op == WF_TOK_SLASH ? a / b : a % b;
            }
            break;
        default: break;
    }
    const __int128 wrapped = wf_int_wrap(value, bits, is_unsigned);
    outcome = outcome == WF_INT_FITS && !is_unsigned && (over || wrapped != value) ? WF_INT_OVERFLOWS : outcome;
    *out = wrapped;
    return outcome;
}
