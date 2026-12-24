// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The engine's floating constants: their formats, how the host holds one, and the arithmetic on them (#6274).
//
// An object may not depend on the host that its compiler runs on, but hosts differ in `long double`, and many have no
// `__float128`. So the engine names these two types only here and in c_wavefront_number.c.
//
//   WfReal               a value in its own type's format
//   wf_real_*            the operations on it, in integer code alone, so that every host has the same result
//   wf_f80_*, wf_f128_*  the operations of today's folding, wf_float_val_* in c_wavefront_lower.c, which #6202's slice C1
//                        replaces. Where the host has the format they are the type's own, and elsewhere wf_real_*
//
// docs/c-types-and-constants.md, "What the target and the host decide", has the rules.
#pragma once

#include <float.h>
#include <string.h>

#include <buster/base.h>

// Whether WfF80 and WfF128 are the host's own types. -DBUSTER_WF_REAL_NATIVE=0 forces the integer code on a host that has
// them: `wf_gates --only number` compiles the corpora that way and compares the objects.
#ifndef BUSTER_WF_REAL_NATIVE
#if defined(__x86_64__) && defined(__SIZEOF_FLOAT128__) && LDBL_MANT_DIG == 64 && LDBL_MAX_EXP == 16384
#define BUSTER_WF_REAL_NATIVE 1
#else
#define BUSTER_WF_REAL_NATIVE 0
#endif
#endif

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "a value's bytes are read and written with the lowest first");
_Static_assert(sizeof(float) == 4u && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128, "float is IEEE binary32");
_Static_assert(sizeof(double) == 8u && DBL_MANT_DIG == 53 && DBL_MAX_EXP == 1024, "double is IEEE binary64");

typedef enum WfRealFormat
{
    WF_REAL_F32,
    WF_REAL_F64,
    WF_REAL_F80,  // x87's
    WF_REAL_F128, // IEEE binary128
} WfRealFormat;

// Both have 16 bytes, aligned to 16. x87's format fills the first 10: the significand with its integer bit, then the
// exponent with the sign on top.
#if BUSTER_WF_REAL_NATIVE
typedef long double WfF80;
typedef __float128 WfF128;
#else
typedef struct WfF80 WfF80;
struct WfF80
{
    _Alignas(16) uint64_t significand;
    uint16_t sign_exponent;
};

typedef struct WfF128 WfF128;
struct WfF128
{
    _Alignas(16) uint64_t low;
    uint64_t high;
};
#endif
_Static_assert(sizeof(WfF80) == 16u && sizeof(WfF128) == 16u, "the formats of 80 and 128 bits have 16 bytes in memory");

// A floating value. Its type says which member it is, so keeping a value never converts it.
typedef union WfReal WfReal;
union WfReal
{
    float f32;
    double f64;
    WfF80 f80;
    WfF128 f128;
};

typedef enum WfRealOp
{
    WF_REAL_ADD,
    WF_REAL_SUB,
    WF_REAL_MUL,
    WF_REAL_DIV,
} WfRealOp;

// One bit each, so that a comparison is a set of them: `!=` holds for all but WF_REAL_EQUAL.
typedef enum WfRealOrder
{
    WF_REAL_LESS = 1,
    WF_REAL_EQUAL = 2,
    WF_REAL_GREATER = 4,
    WF_REAL_UNORDERED = 8,
} WfRealOrder;

// The sizes of a value and of its bytes in an object.
#define BUSTER_WF_REAL_BYTES_MAX 16u
// What wf_real_spell_f80 writes at most, with its NUL.
#define BUSTER_WF_REAL_SPELL_F80_MAX 40u

// Rounding is to nearest, ties to even, once for each function. A NaN operand is passed on and made quiet, the first one
// of two, and an invalid operation gives the positive quiet NaN without a payload.
static WfReal wf_real_parse(WfRealFormat format, const char* text, const char** end);
static WfReal wf_real_convert(WfRealFormat from, WfRealFormat to, WfReal a);
static WfReal wf_real_from_int(WfRealFormat to, __int128 a, bool is_unsigned);
static bool wf_real_to_int(WfRealFormat from, WfReal a, uint32_t bits, bool is_unsigned, __int128* out);
static WfReal wf_real_binary(WfRealFormat format, WfRealOp op, WfReal a, WfReal b);
static WfReal wf_real_fma(WfRealFormat format, WfReal a, WfReal b, WfReal c);
static WfReal wf_real_negate(WfRealFormat format, WfReal a);
static WfRealOrder wf_real_compare(WfRealFormat format, WfReal a, WfReal b);
static void wf_real_complex_mul(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
static void wf_real_complex_div(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
static void wf_real_store(WfRealFormat format, WfReal a, uint8_t* bytes);
static uint32_t wf_real_spell_f80(WfF80 a, char* out);

// ---------------------------------------------------------------------------
// The operations of wf_float_val_*
// ---------------------------------------------------------------------------

// On a host that has the types these are macros, not functions, so that the lowering's code is what the operators made of
// it before they had names. The value of a conversion to an integer has to fit: C leaves the others undefined.
#if BUSTER_WF_REAL_NATIVE
#define wf_f80_add(a, b) ((a) + (b))
#define wf_f80_sub(a, b) ((a) - (b))
#define wf_f80_mul(a, b) ((a) * (b))
#define wf_f80_div(a, b) ((a) / (b))
#define wf_f80_neg(a) (-(a))
#define wf_f80_eq(a, b) ((a) == (b))
#define wf_f80_ne(a, b) ((a) != (b))
#define wf_f80_lt(a, b) ((a) < (b))
#define wf_f80_le(a, b) ((a) <= (b))
#define wf_f80_gt(a, b) ((a) > (b))
#define wf_f80_ge(a, b) ((a) >= (b))
#define wf_f80_nan() ((WfF80)__builtin_nanl("")) // the positive quiet one without a payload
#define wf_f80_from_f32(a) ((WfF80)(a))
#define wf_f80_from_f64(a) ((WfF80)(a))
#define wf_f80_from_f128(a) ((WfF80)(a))
#define wf_f80_from_i64(a) ((WfF80)(int64_t)(a))
#define wf_f80_from_u64(a) ((WfF80)(uint64_t)(a))
#define wf_f80_from_i128(a) ((WfF80)(__int128)(a))
#define wf_f80_from_u128(a) ((WfF80)(unsigned __int128)(a))
#define wf_f80_to_f32(a) ((float)(a))
#define wf_f80_to_f64(a) ((double)(a))
#define wf_f80_to_i64(a) ((int64_t)(a))
#define wf_f80_to_u64(a) ((uint64_t)(a))
#define wf_f128_add(a, b) ((a) + (b))
#define wf_f128_sub(a, b) ((a) - (b))
#define wf_f128_mul(a, b) ((a) * (b))
#define wf_f128_div(a, b) ((a) / (b))
#define wf_f128_neg(a) (-(a))
#define wf_f128_eq(a, b) ((a) == (b))
#define wf_f128_ne(a, b) ((a) != (b))
#define wf_f128_lt(a, b) ((a) < (b))
#define wf_f128_le(a, b) ((a) <= (b))
#define wf_f128_gt(a, b) ((a) > (b))
#define wf_f128_ge(a, b) ((a) >= (b))
#define wf_f128_from_f64(a) ((WfF128)(a))
#define wf_f128_from_f80(a) ((WfF128)(a))
#define wf_f128_from_i64(a) ((WfF128)(int64_t)(a))
#define wf_f128_from_u64(a) ((WfF128)(uint64_t)(a))
#define wf_f128_from_i128(a) ((WfF128)(__int128)(a))
#define wf_f128_from_u128(a) ((WfF128)(unsigned __int128)(a))
#define wf_f128_to_f32(a) ((float)(a))
#define wf_f128_to_f64(a) ((double)(a))
#define wf_f128_to_i64(a) ((int64_t)(a))
#define wf_f128_to_u64(a) ((uint64_t)(a))
#define wf_f128_to_i128(a) ((__int128)(a))
#define wf_f128_to_u128(a) ((unsigned __int128)(a))
#define wf_f32_from_i128(a) ((float)(__int128)(a))
#define wf_f32_from_u128(a) ((float)(unsigned __int128)(a))
#define wf_f64_from_i128(a) ((double)(__int128)(a))
#define wf_f64_from_u128(a) ((double)(unsigned __int128)(a))
#else
#define BUSTER_WF_REAL_OPERATION(type, name, member, format, op)                                    \
    static inline type name(type a, type b)                                                         \
    {                                                                                               \
        return wf_real_binary(format, op, (WfReal){ .member = a }, (WfReal){ .member = b }).member; \
    }
#define BUSTER_WF_REAL_COMPARISON(type, name, member, format, orders)                                                  \
    static inline bool name(type a, type b)                                                                            \
    {                                                                                                                  \
        return ((uint32_t)wf_real_compare(format, (WfReal){ .member = a }, (WfReal){ .member = b }) & (orders)) != 0u; \
    }
#define BUSTER_WF_REAL_CONVERSION(to_type, name, to_member, to_format, from_type, from_member, from_format) \
    static inline to_type name(from_type a)                                                                 \
    {                                                                                                       \
        return wf_real_convert(from_format, to_format, (WfReal){ .from_member = a }).to_member;             \
    }
#define BUSTER_WF_REAL_FROM_INTEGER(type, name, member, format, integer, is_unsigned) \
    static inline type name(integer a)                                                \
    {                                                                                 \
        return wf_real_from_int(format, (__int128)a, is_unsigned).member;             \
    }
#define BUSTER_WF_REAL_TO_INTEGER(type, name, member, format, integer, bits, is_unsigned)  \
    static inline integer name(type a)                                                     \
    {                                                                                      \
        __int128 result = 0;                                                               \
        (void)wf_real_to_int(format, (WfReal){ .member = a }, bits, is_unsigned, &result); \
        return (integer)result;                                                            \
    }
BUSTER_WF_REAL_OPERATION(WfF80, wf_f80_add, f80, WF_REAL_F80, WF_REAL_ADD)
BUSTER_WF_REAL_OPERATION(WfF80, wf_f80_sub, f80, WF_REAL_F80, WF_REAL_SUB)
BUSTER_WF_REAL_OPERATION(WfF80, wf_f80_mul, f80, WF_REAL_F80, WF_REAL_MUL)
BUSTER_WF_REAL_OPERATION(WfF80, wf_f80_div, f80, WF_REAL_F80, WF_REAL_DIV)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_eq, f80, WF_REAL_F80, WF_REAL_EQUAL)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_ne, f80, WF_REAL_F80, WF_REAL_LESS | WF_REAL_GREATER | WF_REAL_UNORDERED)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_lt, f80, WF_REAL_F80, WF_REAL_LESS)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_le, f80, WF_REAL_F80, WF_REAL_LESS | WF_REAL_EQUAL)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_gt, f80, WF_REAL_F80, WF_REAL_GREATER)
BUSTER_WF_REAL_COMPARISON(WfF80, wf_f80_ge, f80, WF_REAL_F80, WF_REAL_GREATER | WF_REAL_EQUAL)
BUSTER_WF_REAL_CONVERSION(WfF80, wf_f80_from_f32, f80, WF_REAL_F80, float, f32, WF_REAL_F32)
BUSTER_WF_REAL_CONVERSION(WfF80, wf_f80_from_f64, f80, WF_REAL_F80, double, f64, WF_REAL_F64)
BUSTER_WF_REAL_CONVERSION(WfF80, wf_f80_from_f128, f80, WF_REAL_F80, WfF128, f128, WF_REAL_F128)
BUSTER_WF_REAL_CONVERSION(float, wf_f80_to_f32, f32, WF_REAL_F32, WfF80, f80, WF_REAL_F80)
BUSTER_WF_REAL_CONVERSION(double, wf_f80_to_f64, f64, WF_REAL_F64, WfF80, f80, WF_REAL_F80)
BUSTER_WF_REAL_FROM_INTEGER(WfF80, wf_f80_from_i64, f80, WF_REAL_F80, int64_t, false)
BUSTER_WF_REAL_FROM_INTEGER(WfF80, wf_f80_from_u64, f80, WF_REAL_F80, uint64_t, true)
BUSTER_WF_REAL_FROM_INTEGER(WfF80, wf_f80_from_i128, f80, WF_REAL_F80, __int128, false)
BUSTER_WF_REAL_FROM_INTEGER(WfF80, wf_f80_from_u128, f80, WF_REAL_F80, unsigned __int128, true)
BUSTER_WF_REAL_TO_INTEGER(WfF80, wf_f80_to_i64, f80, WF_REAL_F80, int64_t, 64u, false)
BUSTER_WF_REAL_TO_INTEGER(WfF80, wf_f80_to_u64, f80, WF_REAL_F80, uint64_t, 64u, true)
BUSTER_WF_REAL_OPERATION(WfF128, wf_f128_add, f128, WF_REAL_F128, WF_REAL_ADD)
BUSTER_WF_REAL_OPERATION(WfF128, wf_f128_sub, f128, WF_REAL_F128, WF_REAL_SUB)
BUSTER_WF_REAL_OPERATION(WfF128, wf_f128_mul, f128, WF_REAL_F128, WF_REAL_MUL)
BUSTER_WF_REAL_OPERATION(WfF128, wf_f128_div, f128, WF_REAL_F128, WF_REAL_DIV)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_eq, f128, WF_REAL_F128, WF_REAL_EQUAL)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_ne, f128, WF_REAL_F128, WF_REAL_LESS | WF_REAL_GREATER | WF_REAL_UNORDERED)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_lt, f128, WF_REAL_F128, WF_REAL_LESS)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_le, f128, WF_REAL_F128, WF_REAL_LESS | WF_REAL_EQUAL)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_gt, f128, WF_REAL_F128, WF_REAL_GREATER)
BUSTER_WF_REAL_COMPARISON(WfF128, wf_f128_ge, f128, WF_REAL_F128, WF_REAL_GREATER | WF_REAL_EQUAL)
BUSTER_WF_REAL_CONVERSION(WfF128, wf_f128_from_f64, f128, WF_REAL_F128, double, f64, WF_REAL_F64)
BUSTER_WF_REAL_CONVERSION(WfF128, wf_f128_from_f80, f128, WF_REAL_F128, WfF80, f80, WF_REAL_F80)
BUSTER_WF_REAL_CONVERSION(float, wf_f128_to_f32, f32, WF_REAL_F32, WfF128, f128, WF_REAL_F128)
BUSTER_WF_REAL_CONVERSION(double, wf_f128_to_f64, f64, WF_REAL_F64, WfF128, f128, WF_REAL_F128)
BUSTER_WF_REAL_FROM_INTEGER(WfF128, wf_f128_from_i64, f128, WF_REAL_F128, int64_t, false)
BUSTER_WF_REAL_FROM_INTEGER(WfF128, wf_f128_from_u64, f128, WF_REAL_F128, uint64_t, true)
BUSTER_WF_REAL_FROM_INTEGER(WfF128, wf_f128_from_i128, f128, WF_REAL_F128, __int128, false)
BUSTER_WF_REAL_FROM_INTEGER(WfF128, wf_f128_from_u128, f128, WF_REAL_F128, unsigned __int128, true)
BUSTER_WF_REAL_TO_INTEGER(WfF128, wf_f128_to_i64, f128, WF_REAL_F128, int64_t, 64u, false)
BUSTER_WF_REAL_TO_INTEGER(WfF128, wf_f128_to_u64, f128, WF_REAL_F128, uint64_t, 64u, true)
BUSTER_WF_REAL_TO_INTEGER(WfF128, wf_f128_to_i128, f128, WF_REAL_F128, __int128, 128u, false)
BUSTER_WF_REAL_TO_INTEGER(WfF128, wf_f128_to_u128, f128, WF_REAL_F128, unsigned __int128, 128u, true)
BUSTER_WF_REAL_FROM_INTEGER(float, wf_f32_from_i128, f32, WF_REAL_F32, __int128, false)
BUSTER_WF_REAL_FROM_INTEGER(float, wf_f32_from_u128, f32, WF_REAL_F32, unsigned __int128, true)
BUSTER_WF_REAL_FROM_INTEGER(double, wf_f64_from_i128, f64, WF_REAL_F64, __int128, false)
BUSTER_WF_REAL_FROM_INTEGER(double, wf_f64_from_u128, f64, WF_REAL_F64, unsigned __int128, true)

static inline WfF80 wf_f80_neg(WfF80 a)
{
    return wf_real_negate(WF_REAL_F80, (WfReal){ .f80 = a }).f80;
}

static inline WfF128 wf_f128_neg(WfF128 a)
{
    return wf_real_negate(WF_REAL_F128, (WfReal){ .f128 = a }).f128;
}

// The positive quiet NaN without a payload.
static inline WfF80 wf_f80_nan(void)
{
    return (WfF80){ .significand = UINT64_C(0xc000000000000000), .sign_exponent = 0x7fffu };
}
#endif

// A value of 80 bits as its significand and as its sign and exponent, which the literal pools keep apart.
static inline void wf_ldouble_split(WfF80 value, uint64_t* out_lo, uint16_t* out_hi)
{
    uint8_t raw[10];
    memcpy(raw, &value, sizeof(raw));
    memcpy(out_lo, raw, 8u);
    memcpy(out_hi, raw + 8u, 2u);
}

// VALUE as an object of the target has it: ten bytes, and six zeros for x87's padding.
static inline void wf_ldouble_store_bytes(uint8_t* dst, WfF80 value)
{
    memset(dst, 0, 16u);
    memcpy(dst, &value, 10u);
}

static inline WfF80 wf_ldouble_join(uint64_t lo, uint16_t hi)
{
    uint8_t raw[10];
    memcpy(raw, &lo, 8u);
    memcpy(raw + 8u, &hi, 2u);
    WfF80 value = wf_f80_from_f64(0.0);
    memcpy(&value, raw, sizeof(raw));
    return value;
}
