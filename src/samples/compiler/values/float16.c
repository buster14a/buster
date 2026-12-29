// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// IEEE binary16 (_Float16) scalar values (#6814): storage, alignment, f16/F16 literals, real constant folding,
// predefined __FLT16_* macros, <emmintrin.h> and <float.h> coexistence, _Generic distinctions, single-op arithmetic,
// negation, comparisons with NaN and signed zero, truth in conditions, conversions to and from every scalar type
// (including round-to-nearest-even ties and double-rounding traps), compound assignment, ++/--, _Atomic _Float16,
// conditionals, pointers and arrays, SysV x86-64 ABI (register and stack args, 2B-18B structs, variadic va_arg),
// and cross-compiler calls to and from the clang-built harness. float16_main.c prints every value's bits.

#include <emmintrin.h>
#include <float.h>
#include <stdarg.h>

#if !defined(__FLT16_MANT_DIG__) || __FLT16_MANT_DIG__ != 11
#error __FLT16_MANT_DIG__ mismatch
#endif
#if !defined(__FLT16_DIG__) || __FLT16_DIG__ != 3
#error __FLT16_DIG__ mismatch
#endif
#if !defined(__FLT16_MIN_EXP__) || __FLT16_MIN_EXP__ != -13
#error __FLT16_MIN_EXP__ mismatch
#endif
#if !defined(__FLT16_MIN_10_EXP__) || __FLT16_MIN_10_EXP__ != -4
#error __FLT16_MIN_10_EXP__ mismatch
#endif
#if !defined(__FLT16_MAX_EXP__) || __FLT16_MAX_EXP__ != 16
#error __FLT16_MAX_EXP__ mismatch
#endif
#if !defined(__FLT16_MAX_10_EXP__) || __FLT16_MAX_10_EXP__ != 4
#error __FLT16_MAX_10_EXP__ mismatch
#endif
#if !defined(__FLT16_DECIMAL_DIG__) || __FLT16_DECIMAL_DIG__ != 5
#error __FLT16_DECIMAL_DIG__ mismatch
#endif
#if !defined(__FLT16_HAS_DENORM__) || __FLT16_HAS_DENORM__ != 1
#error __FLT16_HAS_DENORM__ mismatch
#endif
#if !defined(__FLT16_HAS_INFINITY__) || __FLT16_HAS_INFINITY__ != 1
#error __FLT16_HAS_INFINITY__ mismatch
#endif
#if !defined(__FLT16_HAS_QUIET_NAN__) || __FLT16_HAS_QUIET_NAN__ != 1
#error __FLT16_HAS_QUIET_NAN__ mismatch
#endif

#define F16_STR1(x) #x
#define F16_STR(x) F16_STR1(x)

typedef _Float16 H;
typedef __int128 F16S128;
typedef unsigned __int128 F16U128;

struct F16H1
{
    H a;
};

struct F16H3
{
    H a;
    H b;
    H c;
};

struct F16H4
{
    H a[4];
};

struct F16H5
{
    H a[5];
};

struct F16H8
{
    H a[8];
};

struct F16H9
{
    H a[9];
};

struct F16IntHalf
{
    int a;
    H b;
};

struct F16LongHalf
{
    long a;
    H b;
};

struct F16HalfLong
{
    H a;
    long b;
};

union F16Bits
{
    H h;
    unsigned short u;
};

_Static_assert(sizeof(_Float16) == 2, "sizeof(_Float16)");
_Static_assert(_Alignof(_Float16) == 2, "_Alignof(_Float16)");
_Static_assert(sizeof(1.5f16) == 2, "sizeof(f16 literal)");
_Static_assert(sizeof(1.5F16) == 2, "sizeof(F16 literal)");
_Static_assert(sizeof(__FLT16_MAX__) == 2, "sizeof(__FLT16_MAX__)");
_Static_assert(sizeof(__FLT16_NORM_MAX__) == 2, "sizeof(__FLT16_NORM_MAX__)");
_Static_assert(sizeof(__FLT16_MIN__) == 2, "sizeof(__FLT16_MIN__)");
_Static_assert(sizeof(__FLT16_EPSILON__) == 2, "sizeof(__FLT16_EPSILON__)");
_Static_assert(sizeof(__FLT16_DENORM_MIN__) == 2, "sizeof(__FLT16_DENORM_MIN__)");
_Static_assert(sizeof(struct F16H1) == 2 && _Alignof(struct F16H1) == 2, "F16H1 layout");
_Static_assert(sizeof(struct F16H3) == 6 && _Alignof(struct F16H3) == 2, "F16H3 layout");
_Static_assert(sizeof(struct F16H5) == 10 && _Alignof(struct F16H5) == 2, "F16H5 layout");
_Static_assert(sizeof(struct F16H9) == 18 && _Alignof(struct F16H9) == 2, "F16H9 layout");
_Static_assert((int)(1.5f16 + 2.5f16) == 4, "constant fold add");
_Static_assert((int)(65504.0f16) == 65504, "constant fold max");
_Static_assert(1.5f16 < 2.0f16, "constant fold cmp");
_Static_assert((_Float16)0.0 == (_Float16)-0.0, "constant fold signed zero");

// Exact issue #6814 reproducer.
int f16_repro_6814(void)
{
    volatile _Float16 a = 1.5;
    return (float)a != 1.5f;
}

// Public header coexistence: SSE2 intrinsics still work alongside scalar _Float16.
int f16_sse2_coexist(H x)
{
    __m128i v = _mm_set1_epi32((int)x);
    return _mm_cvtsi128_si32(_mm_add_epi32(v, v));
}

// File-scope literals, conversions and constant-folded initializers.
H f16_g_pos_zero = 0.0f16;
H f16_g_neg_zero = -0.0f16;
H f16_g_int = 6;
H f16_g_neg = -2;
H f16_g_double = 1.5;
H f16_g_tenth = 0.1f16;
H f16_g_third = 1.0f16 / 3.0f16;
H f16_g_max = 65504.0F16;
H f16_g_ovf = 65520.0f16;
H f16_g_min_norm = 0x1p-14f16;
H f16_g_min_sub = 0x1p-24f16;
H f16_g_max_sub = 0x0.ffcp-14f16;
H f16_g_hex_max = 0x1.ffcp+15f16;
H f16_g_tie_zero = 0x1p-25f16;
H f16_g_tie_up = 0x1.0001p-25f16;
H f16_g_tie_even = 0x1.8p-24f16;
H f16_g_tie_2049 = 2049;
H f16_g_tie_2051 = 2051;
H f16_g_tie_65519 = 65519;
H f16_g_tie_65520 = 65520;
// Double-rounding traps from double (0x1.002p0 is the exact midpoint between 0x3c00 and 0x3c01).
H f16_g_dr_mid = 0x1.0020000000000p0;
H f16_g_dr_above = 0x1.0020000000001p0;
H f16_g_dr_odd = 0x1.0060000000000p0;
H f16_g_predef_max = __FLT16_MAX__;
H f16_g_predef_min = __FLT16_MIN__;
H f16_g_predef_eps = __FLT16_EPSILON__;
H f16_g_predef_denorm = __FLT16_DENORM_MIN__;
H f16_g_arr[4] = { 1, 2.5, 0.1f16, -3.25f16 };
struct F16IntHalf f16_g_pair = { 7, 0.3f16 };
double f16_g_to_double = 0.1f16;
float f16_g_to_float = 1.0f16 / 3.0f16;
long double f16_g_to_ld = 1.0f16 / 3.0f16;
int f16_g_to_int = 7.9f16;
int f16_g_cmp = 0.1f16 < 0.2f16;
const char* f16_g_predef_spell_max = F16_STR(__FLT16_MAX__);
const char* f16_g_predef_spell_min = F16_STR(__FLT16_MIN__);
const char* f16_g_predef_spell_eps = F16_STR(__FLT16_EPSILON__);
const char* f16_g_predef_spell_denorm = F16_STR(__FLT16_DENORM_MIN__);

H f16_add(H a, H b) { return a + b; }
H f16_sub(H a, H b) { return a - b; }
H f16_mul(H a, H b) { return a * b; }
H f16_div(H a, H b) { return a / b; }
H f16_neg(H a) { return -a; }
H f16_pos(H a) { return +a; }
int f16_eq(H a, H b) { return a == b; }
int f16_ne(H a, H b) { return a != b; }
int f16_lt(H a, H b) { return a < b; }
int f16_le(H a, H b) { return a <= b; }
int f16_gt(H a, H b) { return a > b; }
int f16_ge(H a, H b) { return a >= b; }
int f16_not(H a) { return !a; }
int f16_and(H a, H b) { return a && b; }
int f16_or(H a, H b) { return a || b; }
int f16_signbit(H a) { return __builtin_signbit(a) != 0; }

int f16_if(H a)
{
    int r = 0;
    if (a)
    {
        r = 1;
    }
    for (int k = 0; k < 8 && a > 4.0f16; k++)
    {
        a = a / 2.0f16;
        r += 10;
    }
    return r;
}

_Bool f16_to_bool(H a) { return a; }
H f16_cond_h(int c, H a, int b) { return c ? a : b; }
float f16_cond_f(int c, H a, float b) { return c ? a : b; }
H f16_elvis(H a, H b) { return a ?: b; }

H f16_from_s8(signed char x) { return x; }
H f16_from_u8(unsigned char x) { return x; }
H f16_from_s16(short x) { return x; }
H f16_from_u16(unsigned short x) { return x; }
H f16_from_s32(int x) { return x; }
H f16_from_u32(unsigned int x) { return x; }
H f16_from_s64(long long x) { return x; }
H f16_from_u64(unsigned long long x) { return x; }
H f16_from_s128(F16S128 x) { return x; }
H f16_from_u128(F16U128 x) { return x; }
H f16_from_f(float x) { return x; }
H f16_from_d(double x) { return x; }
H f16_from_ld(long double x) { return x; }
H f16_from_f128(__float128 x) { return x; }
H f16_from_bool(_Bool x) { return x; }

signed char f16_to_s8(H x) { return x; }
unsigned char f16_to_u8(H x) { return x; }
short f16_to_s16(H x) { return x; }
unsigned short f16_to_u16(H x) { return x; }
int f16_to_s32(H x) { return x; }
unsigned int f16_to_u32(H x) { return x; }
long long f16_to_s64(H x) { return x; }
unsigned long long f16_to_u64(H x) { return x; }
F16S128 f16_to_s128(H x) { return x; }
F16U128 f16_to_u128(H x) { return x; }
float f16_to_f(H x) { return x; }
double f16_to_d(H x) { return x; }
long double f16_to_ld(H x) { return x; }
__float128 f16_to_f128(H x) { return x; }

// UAC with integers and wider floats.
int f16_uac_int_ovf(H a)
{
    // 65536 converts to _Float16 (+inf) under C17 6.3.1.8 UAC.
    return (a < 65536) + 2 * (a == 65536) + 4 * (a > -65536);
}

float f16_mix_float(H a, float b) { return a + b; }
double f16_mix_double(double a, H b) { return a / b; }
long double f16_mix_ld(H a, long double b) { return a + b; }
__float128 f16_mix_f128(H a, __float128 b) { return a + b; }
int f16_mix_cmp(H a, double b) { return (a < b) + 2 * (b < a) + 4 * (a == b); }

H f16_compound(H a, int n)
{
    H r = a;
    r += 1;
    r -= 0.25f16;
    r *= n;
    r /= 3;
    float f = 2.0f;
    f += r;
    int i = 5;
    i *= r;
    H t = (H)f;
    H s = r + t;
    return s + (H)i;
}

H f16_incdec(H a)
{
    H b = a++;
    H c = ++a;
    H d = a--;
    --a;
    H t1 = b * 2.0f16;
    H t2 = c * 4.0f16;
    H t3 = d * 8.0f16;
    H s1 = a + t1;
    H s2 = s1 + t2;
    return s2 + t3;
}

H f16_atomic_ops(H init, H delta)
{
    _Atomic _Float16 a = init;
    H r0 = a;
    a += delta;
    H r1 = a++;
    H r2 = --a;
    a *= 2.0f16;
    H r3 = a;
    H s = r0 + r1;
    s = s + r2;
    return s + r3;
}

H f16_locals(int k)
{
    struct F16IntHalf s = { 1, 6.0f16 };
    H arr[3] = { 1, 2.5f16, (H)k };
    static H st = 4.25f16;
    struct F16IntHalf t = { .b = 9.0f16 };
    H x = 3.0f16;
    H y = x;
    st += 1.0f16;
    H acc = s.b + arr[0];
    acc = acc + arr[1];
    acc = acc + arr[2];
    acc = acc + st;
    acc = acc + t.b;
    return acc + y;
}

H f16_globals(int i)
{
    H r = 0;
    switch (i)
    {
        case 0: r = f16_g_pos_zero; break;
        case 1: r = f16_g_neg_zero; break;
        case 2: r = f16_g_int; break;
        case 3: r = f16_g_neg; break;
        case 4: r = f16_g_double; break;
        case 5: r = f16_g_tenth; break;
        case 6: r = f16_g_third; break;
        case 7: r = f16_g_max; break;
        case 8: r = f16_g_ovf; break;
        case 9: r = f16_g_min_norm; break;
        case 10: r = f16_g_min_sub; break;
        case 11: r = f16_g_max_sub; break;
        case 12: r = f16_g_hex_max; break;
        case 13: r = f16_g_tie_zero; break;
        case 14: r = f16_g_tie_up; break;
        case 15: r = f16_g_tie_even; break;
        case 16: r = f16_g_tie_2049; break;
        case 17: r = f16_g_tie_2051; break;
        case 18: r = f16_g_tie_65519; break;
        case 19: r = f16_g_tie_65520; break;
        case 20: r = f16_g_dr_mid; break;
        case 21: r = f16_g_dr_above; break;
        case 22: r = f16_g_dr_odd; break;
        case 23: r = f16_g_predef_max; break;
        case 24: r = f16_g_predef_min; break;
        case 25: r = f16_g_predef_eps; break;
        case 26: r = f16_g_predef_denorm; break;
        case 27:
        {
            H s = f16_g_arr[0] + f16_g_arr[1];
            s = s + f16_g_arr[2];
            r = s + f16_g_arr[3];
            break;
        }
        case 28: r = f16_g_pair.b; break;
        case 29: r = (H)f16_g_to_double; break;
        case 30: r = (H)f16_g_to_float; break;
        case 31: r = (H)f16_g_to_ld; break;
        case 32: r = (H)(f16_g_to_int + f16_g_cmp); break;
        default: r = 0.7f16; break;
    }
    return r;
}

int f16_generic(H a, float f, double d, short s, unsigned short u)
{
    int r = 0;
    r += _Generic(a, H: 1, float: 2, double: 3, long double: 4, __float128: 5, short: 6, unsigned short: 7, _Bool: 8, default: 9);
    r += 10 * _Generic(f, H: 1, float: 2, default: 9);
    r += 100 * _Generic(s, H: 1, short: 6, default: 9);
    r += 1000 * _Generic(u, H: 1, unsigned short: 7, default: 9);
    r += 10000 * _Generic(&a, H*: 1, short*: 2, unsigned short*: 3, float*: 4, default: 9);
    r += 100000 * _Generic(a + 1, H: 1, float: 2, int: 3, default: 9);
    r += 1000000 * _Generic(a + f, H: 1, float: 2, double: 3, default: 9);
    r += 10000000 * _Generic(a + d, H: 1, float: 2, double: 3, default: 9);
    r += 100000000 * _Generic(+a, H: 1, float: 2, int: 3, default: 9);
    return r;
}

H f16_ptr(H* p, int n)
{
    H s = 0;
    for (int i = 0; i < n; i++)
    {
        H term = p[i] * (H)(i + 1);
        s = s + term;
        p[i] = -p[i];
    }
    H* q = p + 1;
    *q = *q + 0.5f16;
    return s + *q;
}

H f16_many(H a0, H a1, H a2, H a3, H a4, H a5, H a6, H a7, H a8, H a9)
{
    H r = a0 - a1;
    r = r + a2;
    r = r - a3;
    r = r + a4;
    r = r - a5;
    r = r + a6;
    r = r - a7;
    r = r + a8;
    H t = a9 * 3.0f16;
    return r - t;
}

H f16_mixed_args(int a, H b, double c, H d, long e, float f, H g)
{
    H t0 = b * (H)a;
    H t1 = d * (H)c;
    H r = t0 + t1;
    r = r + (H)e;
    r = r + (H)f;
    return r + g;
}

double f16_stack_mix(double d0, double d1, double d2, double d3, double d4, double d5, double d6, H h7, H h8, double d9)
{
    H h7_3 = h7 * 3.0f16;
    return d0 + d1 + d2 + d3 + d4 + d5 + d6 + (double)h7_3 + (double)h8 + d9;
}

H f16_sum_va(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    H s = 0;
    for (int i = 0; i < n; i++)
    {
        if ((i % 3) == 1)
        {
            s = s + (H)va_arg(ap, double);
        }
        else if ((i % 3) == 2)
        {
            s = s + (H)va_arg(ap, int);
        }
        else
        {
            s = s + va_arg(ap, H);
        }
    }
    va_end(ap);
    return s;
}

struct F16H1 f16_s_h1(struct F16H1 s)
{
    s.a = -s.a;
    return s;
}

struct F16H3 f16_s_h3(struct F16H3 s)
{
    s.a = s.a + 1.0f16;
    s.b = -s.b;
    s.c = s.c * 2.0f16;
    return s;
}

struct F16H4 f16_s_h4(struct F16H4 s)
{
    for (int i = 0; i < 4; i++)
    {
        s.a[i] = s.a[i] + (H)(i + 1);
    }
    return s;
}

struct F16H5 f16_s_h5(struct F16H5 s)
{
    for (int i = 0; i < 5; i++)
    {
        s.a[i] = -s.a[i];
    }
    return s;
}

struct F16H8 f16_s_h8(struct F16H8 s)
{
    for (int i = 0; i < 8; i++)
    {
        s.a[i] = s.a[i] * 2.0f16;
    }
    return s;
}

struct F16H9 f16_s_h9(struct F16H9 s)
{
    for (int i = 0; i < 9; i++)
    {
        s.a[i] = s.a[i] + 0.5f16;
    }
    return s;
}

struct F16IntHalf f16_s_ih(struct F16IntHalf s)
{
    s.b = s.b + (H)s.a;
    s.a += 1;
    return s;
}

struct F16LongHalf f16_s_lh(struct F16LongHalf s)
{
    s.b = s.b + (H)s.a;
    s.a -= 2;
    return s;
}

struct F16HalfLong f16_s_hl(struct F16HalfLong s)
{
    s.a = s.a + (H)s.b;
    s.b += 3;
    return s;
}

// External harness callees compiled by clang (or gcc) for cross-compiler ABI checks.
H f16_h_many(H a0, H a1, H a2, H a3, H a4, H a5, H a6, H a7, H a8, H a9);
H f16_h_mixed(int a, H b, double c, H d, long e, float f, H g);
H f16_h_sum_va(int n, ...);
struct F16H1 f16_h_s_h1(struct F16H1 s);
struct F16H3 f16_h_s_h3(struct F16H3 s);
struct F16H5 f16_h_s_h5(struct F16H5 s);
struct F16H9 f16_h_s_h9(struct F16H9 s);
struct F16LongHalf f16_h_s_lh(struct F16LongHalf s);
struct F16HalfLong f16_h_s_hl(struct F16HalfLong s);

H f16_callers_ext(int k)
{
    H r = f16_h_mixed(3, 1.5f16, 2.5, 0.25f16, 7, 0.5f, (H)k);
    r = r + f16_h_many(1.0f16, 2.0f16, 3.0f16, 4.0f16, 5.0f16, 6.0f16, 7.0f16, 8.0f16, 9.0f16, 0.5f16);
    r = r + f16_h_sum_va(7, (H)1, 2.0, 3, 0.5f16, 5.0, 6, (H)k);
    r = r + f16_h_sum_va(13, 1.0f16, 1.0, 1, 2.0f16, 2.0, 2, 3.0f16, 3.0, 3, 4.0f16, 4.0, 4, 5.0f16);
    struct F16H1 s1 = { 6.5f16 };
    r = r + f16_h_s_h1(s1).a;
    struct F16H3 s3 = { 1.0f16, 2.5f16, 3.0f16 };
    struct F16H3 r3 = f16_h_s_h3(s3);
    r = r + r3.a;
    r = r + r3.b;
    r = r + r3.c;
    struct F16H5 s5 = { { 1.0f16, 2.0f16, 3.0f16, 4.0f16, 5.0f16 } };
    struct F16H5 r5 = f16_h_s_h5(s5);
    r = r + r5.a[0];
    r = r + r5.a[4];
    struct F16H9 s9 = { { 1, 2, 3, 4, 5, 6, 7, 8, 9 } };
    struct F16H9 r9 = f16_h_s_h9(s9);
    r = r + r9.a[0];
    r = r + r9.a[8];
    struct F16LongHalf slh = { 10, 1.5f16 };
    r = r + f16_h_s_lh(slh).b;
    struct F16HalfLong shl = { 2.5f16, 4 };
    r = r + f16_h_s_hl(shl).a;
    return r;
}

H f16_callers(int k)
{
    H r = f16_mixed_args(3, 1.5f16, 2.5, 0.25f16, 7, 0.5f, (H)k);
    r = r + f16_many(1.0f16, 2.0f16, 3.0f16, 4.0f16, 5.0f16, 6.0f16, 7.0f16, 8.0f16, 9.0f16, 10.0f16);
    r = r + f16_sum_va(7, (H)1, 2.0, 3, 0.5f16, 5.0, 6, (H)k);
    r = r + f16_sum_va(13, 1.0f16, 1.0, 1, 2.0f16, 2.0, 2, 3.0f16, 3.0, 3, 4.0f16, 4.0, 4, 5.0f16);
    struct F16H1 s1 = { 6.5f16 };
    r = r + f16_s_h1(s1).a;
    struct F16IntHalf p = { 2, 0.5f16 };
    r = r + f16_s_ih(p).b;
    r = r + (H)f16_stack_mix(1, 2, 3, 4, 5, 6, 7, 0.5f16, 9.0f16, 10);
    H (*fp)(H, H) = f16_div;
    r = r + fp(r, 7.0f16);
    return r;
}

// Non-_Float16 function in the same translation unit (verifies B1/B2 optimization coexists with _Float16 decls).
int f16_plain_helper(int x)
{
    int acc = (int)sizeof(_Float16) + (int)_Alignof(_Float16);
    acc += _Generic((_Float16*)0, _Float16*: 10, default: 0);
    for (int i = 0; i < 4; i++)
    {
        acc += x * (i + 1);
    }
    return acc;
}
