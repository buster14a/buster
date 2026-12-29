// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Supported ordinary builtins (#5565): every call the wavefront engine implements keeps compiling and producing
// clang's values. unknown_builtin refusals in the values suite cover the unimplemented names.
#include <math.h>

struct bi_pair
{
    int a;
    int b;
};

int bi_atom;

int bi_expect(int x)
{
    return __builtin_expect(x + 1, 1);
}

int bi_clz(unsigned x)
{
    return (int)__builtin_clz(x);
}

int bi_clzll(unsigned long long x)
{
    return (int)__builtin_clzll(x);
}

int bi_ctz(unsigned x)
{
    return (int)__builtin_ctz(x);
}

int bi_ctzll(unsigned long long x)
{
    return (int)__builtin_ctzll(x);
}

int bi_popcount(unsigned x)
{
    return (int)__builtin_popcount(x);
}

int bi_popcountl(unsigned long x)
{
    return (int)__builtin_popcountl(x);
}

int bi_popcountll(unsigned long long x)
{
    return (int)__builtin_popcountll(x);
}

int bi_bswap16(unsigned short x)
{
    return (int)__builtin_bswap16(x);
}

unsigned bi_bswap32(unsigned x)
{
    return __builtin_bswap32(x);
}

unsigned long long bi_bswap64(unsigned long long x)
{
    return __builtin_bswap64(x);
}

unsigned bi_rotl32(unsigned x, int n)
{
    return __builtin_rotateleft32(x, n);
}

unsigned long long bi_rotl64(unsigned long long x, int n)
{
    return __builtin_rotateleft64(x, n);
}

unsigned bi_rotr32(unsigned x, int n)
{
    return __builtin_rotateright32(x, n);
}

unsigned long long bi_rotr64(unsigned long long x, int n)
{
    return __builtin_rotateright64(x, n);
}

int bi_floor_ceil(void)
{
    return (int)__builtin_floor(2.75) * 10 + (int)__builtin_ceil(2.25);
}

// Their argument converts to double (#6256): nothing else is in xmm0.
struct bi_bits
{
    int a : 7;
    int b : 9;
};

double bi_floor_of(int kind, int i, unsigned long l, float f, long double e, struct bi_bits s)
{
    return kind == 0 ? __builtin_floor(i) : kind == 1 ? __builtin_floor(l) : kind == 2 ? __builtin_floor(f) : kind == 3 ? __builtin_floor(e) : __builtin_floor(s.b);
}

double bi_ceil_of(int kind, int i, unsigned long l, float f, long double e, struct bi_bits s)
{
    return kind == 0 ? __builtin_ceil(i) : kind == 1 ? __builtin_ceil(l) : kind == 2 ? __builtin_ceil(f) : kind == 3 ? __builtin_ceil(e) : __builtin_ceil(s.b);
}

int bi_infs(void)
{
    double a = __builtin_inf();
    double b = __builtin_huge_val();
    float c = __builtin_inff();
    float d = __builtin_nanf("");
    return (a > 1e300) + (b > 1e300) + (c > 1e30f) + (d != d);
}

int bi_offsetof(void)
{
    return (int)__builtin_offsetof(struct bi_pair, b);
}

int bi_va_list_size(void)
{
    return (int)sizeof(__builtin_va_list);
}

int bi_va(int n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    int a = __builtin_va_arg(ap, int);
    __builtin_va_list aq;
    __builtin_va_copy(aq, ap);
    int b = __builtin_va_arg(aq, int);
    __builtin_va_end(ap);
    __builtin_va_end(aq);
    return n + a + b;
}

int bi_atomic(void)
{
    __atomic_store_n(&bi_atom, 10, __ATOMIC_RELAXED);
    int a = __atomic_load_n(&bi_atom, __ATOMIC_RELAXED);
    int b = __atomic_exchange_n(&bi_atom, 20, __ATOMIC_RELAXED);
    int expect = 20;
    int c = __atomic_compare_exchange_n(&bi_atom, &expect, 30, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    int d = __atomic_fetch_add(&bi_atom, 2, __ATOMIC_RELAXED);
    int e = __atomic_add_fetch(&bi_atom, 3, __ATOMIC_RELAXED);
    int f = __atomic_fetch_sub(&bi_atom, 1, __ATOMIC_RELAXED);
    int g = __atomic_sub_fetch(&bi_atom, 4, __ATOMIC_RELAXED);
    int h = __atomic_fetch_or(&bi_atom, 8, __ATOMIC_RELAXED);
    int i = __atomic_fetch_and(&bi_atom, 15, __ATOMIC_RELAXED);
    int j = __atomic_fetch_xor(&bi_atom, 3, __ATOMIC_RELAXED);
    __sync_synchronize();
    int k = __atomic_load_n(&bi_atom, __ATOMIC_RELAXED);
    return a + b + c + d + e + f + g + h + i + j + k;
}

int bi_trap_unreachable(int x)
{
    if (x < 0)
    {
        __builtin_trap();
    }
    if (x > 100)
    {
        __builtin_unreachable();
    }
    __builtin_assume(x >= 0);
    int y = x + 1;
    __builtin_prefetch(&y);
    return y;
}

int bi_typeof(int x)
{
    __typeof__(x) y = x + 2;
    return y;
}

// Ordinary <math.h> signbit expands to __builtin_signbit through its sizeof-selected branches, and the direct
// float/double/long-double builtins convert their argument like clang (#5565). All inputs are valid real floating
// values, including signed zero, subnormals, infinities and NaNs; results are clang's exact 0 or 1.
int bi_signbit_const_neg = signbit(-1.5);
int bi_signbit_const_pos = signbit(1.5);
int bi_signbit_const_nz = signbit(-0.0);
int bi_signbit_const_ld = signbit(-2.5L);
int bi_signbit_const_builtin = __builtin_signbit(-1.0) + (__builtin_signbitf(-1.0f) << 1) + (__builtin_signbitl(-1.0L) << 2);

int bi_signbit_double(double x)
{
    return signbit(x);
}

int bi_signbit_float(float x)
{
    return signbit(x);
}

int bi_signbit_long_double(long double x)
{
    return signbit(x);
}

int bi_signbit_direct(double d, float f, long double ld)
{
    return __builtin_signbit(d) + (__builtin_signbit(f) << 1) + (__builtin_signbit(ld) << 2) +
           (__builtin_signbitf(d) << 3) + (__builtin_signbitf(f) << 4) + (__builtin_signbitf(ld) << 5) +
           (__builtin_signbitl(d) << 6) + (__builtin_signbitl(f) << 7) + (__builtin_signbitl(ld) << 8);
}

int bi_signbit_effect_count;

double bi_signbit_next_double(double x)
{
    bi_signbit_effect_count += 1;
    return x;
}

float bi_signbit_next_float(float x)
{
    bi_signbit_effect_count += 1;
    return x;
}

long double bi_signbit_next_long_double(long double x)
{
    bi_signbit_effect_count += 1;
    return x;
}

// Each helper call must increment the counter exactly once: after_macro..after_long_double are 1, 2, 3, 4 and
// the encoded result is 789 (the four signs are 1, 0, 1, 0). An operand evaluated twice or skipped changes it.
int bi_signbit_effects(void)
{
    bi_signbit_effect_count = 0;
    const int macro_double = signbit(bi_signbit_next_double(-1.0));
    const int after_macro = bi_signbit_effect_count;
    const int builtin_double = __builtin_signbit(bi_signbit_next_double(1.0));
    const int after_double = bi_signbit_effect_count;
    const int builtin_float = __builtin_signbitf(bi_signbit_next_float(-2.0f));
    const int after_float = bi_signbit_effect_count;
    const int builtin_long_double = __builtin_signbitl(bi_signbit_next_long_double(3.0L));
    const int after_long_double = bi_signbit_effect_count;
    return macro_double + (builtin_double << 1) + (builtin_float << 2) + (builtin_long_double << 3) +
           (after_macro << 4) + (after_double << 5) + (after_float << 6) + (after_long_double << 7);
}

int bi_signbit_consts(void)
{
    return bi_signbit_const_neg + (bi_signbit_const_pos << 1) + (bi_signbit_const_nz << 2) +
           (bi_signbit_const_ld << 3) + (bi_signbit_const_builtin << 4);
}

// Quiet NaN, infinity and HUGE_VAL builtins (#6782): exact payloads, signed-zero/negation interactions,
// runtime const char * lowering, static initializers, and __has_builtin queries across float/double/long double.
#define BI_Z64 "0000000000000000000000000000000000000000000000000000000000000000"
#define BI_LONG_OCT BI_Z64 BI_Z64 BI_Z64 BI_Z64 BI_Z64 "123"

static int bi_nan_rt_calls;

static const char* bi_nan_next_tag(const char* s)
{
    bi_nan_rt_calls += 1;
    return s;
}

static const float bi_nan_sf[] = {
    __builtin_nanf(""), __builtin_nanf("0"), __builtin_nanf("123"), __builtin_nanf("0123"),
    __builtin_nanf("0x123"), __builtin_nanf("0X123"), __builtin_nanf("0x3fffff"), __builtin_nanf("0x400000"),
    __builtin_nanf("0x10000000000000001"), __builtin_nanf(("0x" "123")), __builtin_nanf(u8"0x123"),
    __builtin_nanf(BI_LONG_OCT), -__builtin_nanf("0x123"), __builtin_inff(), -__builtin_inff(),
    __builtin_huge_valf(), -__builtin_huge_valf(), 1.0f / -__builtin_huge_valf(),
};

static const double bi_nan_sd[] = {
    __builtin_nan(""), __builtin_nan("0"), __builtin_nan("123"), __builtin_nan("0123"),
    __builtin_nan("0x123"), __builtin_nan("0X123"), __builtin_nan("0x7ffffffffffff"), __builtin_nan("0x8000000000000"),
    __builtin_nan("0x10000000000000001"), __builtin_nan("18446744073709551617"),
    __builtin_nan("999999999999999999999999999999999999"), __builtin_nan("0x123456789abcdef0123"),
    __builtin_nan(("0x" "123")), __builtin_nan(u8"0x123"), __builtin_nan(BI_LONG_OCT),
    -__builtin_nan("0x123"), __builtin_inf(), -__builtin_inf(), __builtin_huge_val(), -__builtin_huge_val(),
    1.0 / -__builtin_inf(), 1.0 / -__builtin_infl(), -0.0 + __builtin_inf(),
};

static const long double bi_nan_sld[] = {
    __builtin_nanl(""), __builtin_nanl("0"), __builtin_nanl("123"), __builtin_nanl("0123"),
    __builtin_nanl("0x123"), __builtin_nanl("0x3fffffffffffffff"), __builtin_nanl("0x4000000000000000"),
    __builtin_nanl("0x10000000000000001"), __builtin_nanl(("0x" "123")), __builtin_nanl(u8"0x123"),
    __builtin_nanl(BI_LONG_OCT), -__builtin_nanl("0x123"), __builtin_infl(), -__builtin_infl(),
    __builtin_huge_vall(), -__builtin_huge_vall(), 1.0L / -__builtin_infl(), -0.0L + __builtin_infl(),
};

unsigned bi_nan_f_bits(int k, const char* tag, void* vtag)
{
    float v = 0.0f;
    if (k < (int)(sizeof(bi_nan_sf) / sizeof(bi_nan_sf[0])))
    {
        v = bi_nan_sf[k];
    }
    else
    {
        switch (k - (int)(sizeof(bi_nan_sf) / sizeof(bi_nan_sf[0])))
        {
            case 0: v = __builtin_nanf(""); break;
            case 1: v = __builtin_nanf("123"); break;
            case 2: v = __builtin_nanf("0123"); break;
            case 3: v = __builtin_nanf("0x123"); break;
            case 4: v = __builtin_nanf("0x400000"); break;
            case 5: v = __builtin_nanf("0x10000000000000001"); break;
            case 6: v = __builtin_nanf(("0x" "123")); break;
            case 7: v = __builtin_nanf(u8"0x123"); break;
            case 8: v = __builtin_nanf(BI_LONG_OCT); break;
            case 9: v = -__builtin_nanf("0x123"); break;
            case 10: v = __builtin_huge_valf(); break;
            case 11: v = -__builtin_huge_valf(); break;
            case 12: v = 1.0f / -__builtin_huge_valf(); break;
            case 13: v = __builtin_nanf(tag); break;
            case 14: v = __builtin_nanf(vtag); break;
            case 15: v = __builtin_nanf("abc"); break;
            case 16: v = __builtin_nanf("0x"); break;
            case 17: v = __builtin_nanf("0x12\0abc"); break;
            case 18: v = __builtin_nanf(bi_nan_next_tag("0x77")); break;
            default: v = -__builtin_nanf(tag); break;
        }
    }
    unsigned u = 0u;
    __builtin_memcpy(&u, &v, sizeof u);
    return u;
}

unsigned long long bi_nan_d_bits(int k, const char* tag, void* vtag)
{
    double v = 0.0;
    if (k < (int)(sizeof(bi_nan_sd) / sizeof(bi_nan_sd[0])))
    {
        v = bi_nan_sd[k];
    }
    else
    {
        switch (k - (int)(sizeof(bi_nan_sd) / sizeof(bi_nan_sd[0])))
        {
            case 0: v = __builtin_nan(""); break;
            case 1: v = __builtin_nan("123"); break;
            case 2: v = __builtin_nan("0123"); break;
            case 3: v = __builtin_nan("0x123"); break;
            case 4: v = __builtin_nan("0x8000000000000"); break;
            case 5: v = __builtin_nan("0x10000000000000001"); break;
            case 6: v = __builtin_nan("18446744073709551617"); break;
            case 7: v = __builtin_nan("999999999999999999999999999999999999"); break;
            case 8: v = __builtin_nan("0x123456789abcdef0123"); break;
            case 9: v = __builtin_nan(("0x" "123")); break;
            case 10: v = __builtin_nan(u8"0x123"); break;
            case 11: v = __builtin_nan(BI_LONG_OCT); break;
            case 12: v = -__builtin_nan("0x123"); break;
            case 13: v = __builtin_huge_val(); break;
            case 14: v = -__builtin_huge_val(); break;
            case 15: v = 1.0 / -__builtin_infl(); break;
            case 16: v = -0.0 + __builtin_inf(); break;
            case 17: v = __builtin_copysign(0.0, -__builtin_nan("0x5")); break;
            case 18: v = __builtin_nan(tag); break;
            case 19: v = __builtin_nan(vtag); break;
            case 20: v = __builtin_nan("abc"); break;
            case 21: v = __builtin_nan("0x"); break;
            case 22: v = __builtin_nan("0x12\0abc"); break;
            case 23: v = __builtin_nan(bi_nan_next_tag("0x99")); break;
            default: v = -__builtin_nan(tag); break;
        }
    }
    unsigned long long u = 0ull;
    __builtin_memcpy(&u, &v, sizeof u);
    return u;
}

void bi_nan_l_bits(int k, const char* tag, void* vtag, unsigned long long* out_lo, unsigned short* out_hi)
{
    long double v = 0.0L;
    if (k < (int)(sizeof(bi_nan_sld) / sizeof(bi_nan_sld[0])))
    {
        v = bi_nan_sld[k];
    }
    else
    {
        switch (k - (int)(sizeof(bi_nan_sld) / sizeof(bi_nan_sld[0])))
        {
            case 0: v = __builtin_nanl(""); break;
            case 1: v = __builtin_nanl("123"); break;
            case 2: v = __builtin_nanl("0123"); break;
            case 3: v = __builtin_nanl("0x123"); break;
            case 4: v = __builtin_nanl("0x3fffffffffffffff"); break;
            case 5: v = __builtin_nanl("0x4000000000000000"); break;
            case 6: v = __builtin_nanl("0x10000000000000001"); break;
            case 7: v = __builtin_nanl(("0x" "123")); break;
            case 8: v = __builtin_nanl(u8"0x123"); break;
            case 9: v = __builtin_nanl(BI_LONG_OCT); break;
            case 10: v = -__builtin_nanl("0x123"); break;
            case 11: v = __builtin_infl(); break;
            case 12: v = -__builtin_infl(); break;
            case 13: v = __builtin_huge_vall(); break;
            case 14: v = -__builtin_huge_vall(); break;
            case 15: v = 1.0L / -__builtin_infl(); break;
            case 16: v = -0.0L + __builtin_infl(); break;
            case 17: v = __builtin_nanl(tag); break;
            case 18: v = __builtin_nanl(vtag); break;
            case 19: v = __builtin_nanl("abc"); break;
            case 20: v = __builtin_nanl("0x"); break;
            case 21: v = __builtin_nanl("0x12\0abc"); break;
            case 22: v = __builtin_nanl(bi_nan_next_tag("0x55")); break;
            default: v = -__builtin_nanl(tag); break;
        }
    }
    __builtin_memcpy(out_lo, &v, 8u);
    __builtin_memcpy(out_hi, (const char*)&v + 8u, 2u);
}

#if __has_builtin(__builtin_nanf) && __has_builtin(__builtin_nan) && __has_builtin(__builtin_nanl) && \
    __has_builtin(__builtin_inff) && __has_builtin(__builtin_inf) && __has_builtin(__builtin_infl) && \
    __has_builtin(__builtin_huge_valf) && __has_builtin(__builtin_huge_val) && __has_builtin(__builtin_huge_vall)
#define BI_HAS_FP_BUILTINS 511
#else
#define BI_HAS_FP_BUILTINS 0
#endif

int bi_nan_meta(void)
{
    const int hb = BI_HAS_FP_BUILTINS;
    const int sb = __builtin_signbit(__builtin_nan("0x5")) + (__builtin_signbit(-__builtin_nan("0x5")) << 1) +
                   (__builtin_signbitf(-__builtin_nanf("0x5")) << 2) + (__builtin_signbitl(-__builtin_nanl("0x5")) << 3) +
                   (__builtin_signbit(1.0 / -__builtin_infl()) << 4) + (__builtin_signbitl(1.0L / -__builtin_huge_vall()) << 5);
    return hb + (sb << 10) + (bi_nan_rt_calls << 18);
}
