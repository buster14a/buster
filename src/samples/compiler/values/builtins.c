// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Supported ordinary builtins (#5565): every call the wavefront engine implements keeps compiling and producing
// clang's values. unknown_builtin refusals in the values suite cover the unimplemented names.
#include <fenv.h>
#include <math.h>
#include <string.h>

#if !__has_builtin(__builtin_nansf) || !__has_builtin(__builtin_nans) || !__has_builtin(__builtin_nansl)
#error "signaling NaN builtins are not available"
#endif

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

// Every rotate tested below must also be selectable by a header (#6756).
#if !__has_builtin(__builtin_rotateleft32) || !__has_builtin(__builtin_rotateright32) || \
    !__has_builtin(__builtin_rotateleft64) || !__has_builtin(__builtin_rotateright64)
#error rotation builtins must be advertised
#elif __has_builtin(__builtin_rotateleft320) || __has_builtin(__builtin_rotateright64_extra)
#error a prefix match is not a builtin
#endif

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

// Signaling NaN builtins (#6783): __builtin_nansf, __builtin_nans and __builtin_nansl, their types in unevaluated
// contexts, their bit patterns, and FE_INVALID when one takes part in arithmetic.
struct bi_nans_holder
{
    float f;
    double d;
    long double ld;
};

int bi_nans_types(void)
{
    const char* s = "";
    const int sizes = (int)(sizeof(__builtin_nansf("")) == sizeof(float)) + (int)(sizeof(__builtin_nans("")) == sizeof(double)) * 2 +
                      (int)(sizeof(__builtin_nansl("")) == sizeof(long double)) * 4 +
                      (int)(_Alignof(__builtin_nansf("")) == _Alignof(float)) * 8 +
                      (int)(_Alignof(__builtin_nans("")) == _Alignof(double)) * 16 +
                      (int)(_Alignof(__builtin_nansl("")) == _Alignof(long double)) * 32 +
                      (int)(sizeof(__builtin_nans(s)) == sizeof(double)) * 64 +
                      (int)(sizeof(__builtin_nans("bad")) == sizeof(double)) * 128;
    const int generic = _Generic(__builtin_nansf(""), float: 1, default: 0) +
                        _Generic(__builtin_nans(""), double: 2, default: 0) +
                        _Generic(__builtin_nansl(""), long double: 4, default: 0);
    const int typed = (int)sizeof(__typeof__(__builtin_nansf(""))) == (int)sizeof(float) &&
                      (int)sizeof(__typeof__(__builtin_nans(""))) == (int)sizeof(double) &&
                      (int)sizeof(__typeof__(__builtin_nansl(""))) == (int)sizeof(long double);
    return sizes == 255 && generic == 7 && typed;
}

float bi_nansf_return(void)
{
    return __builtin_nansf("0x123");
}

double bi_nans_return(void)
{
    return __builtin_nans("0x12345");
}

long double bi_nansl_return(void)
{
    return __builtin_nansl("0x123");
}

void bi_nans_bits(unsigned* f, unsigned long long* d, unsigned char* ld)
{
    float local_f = __builtin_nansf("0x123");
    double local_d = __builtin_nans("0x12345");
    long double local_ld = __builtin_nansl("0x123");
    float ret_f = bi_nansf_return();
    double ret_d = bi_nans_return();
    long double ret_ld = bi_nansl_return();
    const size_t ld_bytes = sizeof(long double) == 16u ? 10u : sizeof(long double);
    memcpy(f, &local_f, 4u);
    memcpy(f + 1, &ret_f, 4u);
    memcpy(d, &local_d, 8u);
    memcpy(d + 1, &ret_d, 8u);
    memcpy(ld, &local_ld, ld_bytes);
    memcpy(ld + ld_bytes, &ret_ld, ld_bytes);
}

void bi_nans_forms(unsigned* f, unsigned long long* d, unsigned char* ld)
{
    float neg_f = -__builtin_nansf("1");
    double neg_d = -__builtin_nans("1");
    long double neg_ld = -__builtin_nansl("1");
    const struct bi_nans_holder h = { __builtin_nansf("0x2a"), __builtin_nans("0x2a"), __builtin_nansl("0x2a") };
    const struct bi_nans_holder c = (struct bi_nans_holder){ __builtin_nansf("7"), __builtin_nans("7"), __builtin_nansl("7") };
    const size_t ld_bytes = sizeof(long double) == 16u ? 10u : sizeof(long double);
    memcpy(f, &neg_f, 4u);
    memcpy(f + 1, &h.f, 4u);
    memcpy(f + 2, &c.f, 4u);
    memcpy(d, &neg_d, 8u);
    memcpy(d + 1, &h.d, 8u);
    memcpy(d + 2, &c.d, 8u);
    memcpy(ld, &neg_ld, ld_bytes);
    memcpy(ld + ld_bytes, &h.ld, ld_bytes);
    memcpy(ld + 2u * ld_bytes, &c.ld, ld_bytes);
}

#pragma STDC FENV_ACCESS ON
int bi_nans_fenv(void)
{
    volatile double a = __builtin_nans("");
    volatile float b = __builtin_nansf("");
    volatile long double c = __builtin_nansl("");
    int raised = 0;
    feclearexcept(FE_ALL_EXCEPT);
    volatile double x = a + 1.0;
    raised += fetestexcept(FE_INVALID) != 0 ? 1 : 0;
    feclearexcept(FE_ALL_EXCEPT);
    volatile float y = b + 1.0f;
    raised += fetestexcept(FE_INVALID) != 0 ? 2 : 0;
    feclearexcept(FE_ALL_EXCEPT);
    volatile long double z = c + 1.0L;
    raised += fetestexcept(FE_INVALID) != 0 ? 4 : 0;
    (void)x;
    (void)y;
    (void)z;
    return raised;
}
#pragma STDC FENV_ACCESS DEFAULT
