// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The engine's floating constants: their formats, how the host holds one, and the arithmetic on them (#6274).
//
// An object may not depend on the host that its compiler runs on, but hosts differ in `long double`, and many have no
// `__float128`. So nothing that ships names these two types: the formats of 80 and 128 bits are held in integers.
//
//   WfReal       a value in its own type's format
//   wf_real_*    the operations on it, in integer code alone, so that every host has the same result
//
// docs/c-types-and-constants.md, "What the target and the host decide", has the rules.
#pragma once

#include <float.h>
#include <string.h>

#include <buster/base.h>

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
static WfReal wf_real_num_extrema(WfRealFormat format, WfReal a, WfReal b, bool is_max);
static void wf_real_complex_mul(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
static void wf_real_complex_div(WfRealFormat format, const WfReal a[2], const WfReal b[2], WfReal out[2]);
static void wf_real_store(WfRealFormat format, WfReal a, uint8_t* bytes);
static uint32_t wf_real_spell_f80(WfF80 a, char* out);

// What the lowering and the interpreters do with a value of 80 bits outside a constant.
static inline WfF80 wf_f80_from_f64(double a)
{
    return wf_real_convert(WF_REAL_F64, WF_REAL_F80, (WfReal){ .f64 = a }).f80;
}

static inline double wf_f80_to_f64(WfF80 a)
{
    return wf_real_convert(WF_REAL_F80, WF_REAL_F64, (WfReal){ .f80 = a }).f64;
}

static inline WfF80 wf_f80_neg(WfF80 a)
{
    return wf_real_negate(WF_REAL_F80, (WfReal){ .f80 = a }).f80;
}

static inline bool wf_f80_is_nan(WfF80 a)
{
    return wf_real_compare(WF_REAL_F80, (WfReal){ .f80 = a }, (WfReal){ .f80 = a }) == WF_REAL_UNORDERED;
}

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
    WfF80 value = { 0 };
    memcpy(&value, raw, sizeof(raw));
    return value;
}
