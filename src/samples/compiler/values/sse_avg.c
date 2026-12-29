// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 unsigned ceiling average builtins __builtin_ia32_pavgb128 and __builtin_ia32_pavgw128 and their public
// <emmintrin.h> wrappers _mm_avg_epu8 and _mm_avg_epu16 (#6862): feature queries, exact result types, lax 16-byte
// vector arguments, constant evaluation, single evaluation, unsigned lane values including odd sums and maxima,
// liveness, loops and register spills across calls.
#include <emmintrin.h>

#if !defined(__SSE2__) || !__SSE2__
#error "__SSE2__ must be defined on x86-64"
#endif
#if !__has_builtin(__builtin_ia32_pavgb128)
#error "__has_builtin(__builtin_ia32_pavgb128) must be 1"
#endif
#if !__has_builtin(__builtin_ia32_pavgw128)
#error "__has_builtin(__builtin_ia32_pavgw128) must be 1"
#endif
#if __has_builtin(__builtin_ia32_pavgq128)
#error "__has_builtin(__builtin_ia32_pavgq128) must be 0"
#endif

typedef unsigned char SaV16u __attribute__((__vector_size__(16)));
typedef unsigned short SaV8u __attribute__((__vector_size__(16)));
typedef signed char SaV16s __attribute__((__vector_size__(16)));
typedef short SaV8s __attribute__((__vector_size__(16)));
typedef int SaV4i __attribute__((__vector_size__(16)));
typedef float SaV4f __attribute__((__vector_size__(16)));

_Static_assert(sizeof(__builtin_ia32_pavgb128((SaV16u){ 0 }, (SaV16u){ 0 })) == 16u, "pavgb128 result is 16 bytes");
_Static_assert(sizeof(__builtin_ia32_pavgw128((SaV8u){ 0 }, (SaV8u){ 0 })) == 16u, "pavgw128 result is 16 bytes");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_pavgb128((SaV16u){ 0 }, (SaV16u){ 0 }))) == 16u, "pavgb128 alignment");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_pavgw128((SaV8u){ 0 }, (SaV8u){ 0 }))) == 16u, "pavgw128 alignment");
_Static_assert(_Generic(__builtin_ia32_pavgb128((SaV16u){ 0 }, (SaV16u){ 0 }), SaV16u: 1, default: 0) == 1, "pavgb128 returns v16qu");
_Static_assert(_Generic(__builtin_ia32_pavgw128((SaV8u){ 0 }, (SaV8u){ 0 }), SaV8u: 1, default: 0) == 1, "pavgw128 returns v8hu");
_Static_assert(_Generic(__builtin_ia32_pavgb128((__m128i){ 0 }, (__m128i){ 0 }), SaV16u: 1, default: 0) == 1, "pavgb128 lax return type");
_Static_assert(_Generic(__builtin_ia32_pavgw128((__m128i){ 0 }, (__m128i){ 0 }), SaV8u: 1, default: 0) == 1, "pavgw128 lax return type");
_Static_assert(_Generic(_mm_avg_epu8((__m128i){ 0 }, (__m128i){ 0 }), __m128i: 1, default: 0) == 1, "_mm_avg_epu8 returns __m128i");
_Static_assert(_Generic(_mm_avg_epu16((__m128i){ 0 }, (__m128i){ 0 }), __m128i: 1, default: 0) == 1, "_mm_avg_epu16 returns __m128i");
_Static_assert(sizeof(__builtin_ia32_pavgb128((SaV16u){ 0 }, (SaV16u){ 0 })[0]) == 1u, "pavgb128 lane is 1 byte");
_Static_assert(sizeof(__builtin_ia32_pavgw128((SaV8u){ 0 }, (SaV8u){ 0 })[0]) == 2u, "pavgw128 lane is 2 bytes");
_Static_assert(_Generic((__typeof__(__builtin_ia32_pavgb128((SaV16u){ 0 }, (SaV16u){ 0 })[0]))0, unsigned char: 1, default: 0) == 1,
               "pavgb128 lane is unsigned char");
_Static_assert(_Generic((__typeof__(__builtin_ia32_pavgw128((SaV8u){ 0 }, (SaV8u){ 0 })[0]))0, unsigned short: 1, default: 0) == 1,
               "pavgw128 lane is unsigned short");

// Constant evaluation: odd sums, signed boundaries, unsigned maxima without carry loss, lax conversion and chaining.
const SaV16u sa_const_b = __builtin_ia32_pavgb128(
    (SaV16u){ 0u, 0u, 1u, 2u, 127u, 128u, 254u, 255u, 255u, 17u, 200u, 201u, 250u, 100u, 1u, 255u },
    (SaV16u){ 0u, 1u, 0u, 3u, 128u, 128u, 255u, 254u, 255u, 18u, 200u, 202u, 255u, 255u, 254u, 0u });

const SaV8u sa_const_w = __builtin_ia32_pavgw128(
    (SaV8u){ 0u, 0u, 1u, 32767u, 32768u, 65534u, 65535u, 65535u },
    (SaV8u){ 0u, 1u, 0u, 32768u, 32768u, 65535u, 65534u, 65535u });

const __m128i sa_const_m_cast = (__m128i)__builtin_ia32_pavgb128(
    (__m128i){ (long long)0x0102030405060708ULL, (long long)0xFFFE807F0100FFFEULL },
    (__m128i){ (long long)0x0202040406060808ULL, (long long)0xFFFF80800101FFFFULL });

const __m128i sa_const_m_lax = __builtin_ia32_pavgw128(
    (SaV8u){ 0xFFFFu, 0xFFFEu, 0x8000u, 0x7FFFu, 0x0001u, 0x0000u, 0x1234u, 0xABCDu },
    (SaV8u){ 0xFFFFu, 0xFFFFu, 0x8000u, 0x8000u, 0x0000u, 0x0000u, 0x4321u, 0xDCBAu });

const SaV16u sa_const_chained = __builtin_ia32_pavgb128(
    sa_const_b,
    (SaV16u){ 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u });

const int sa_const_b_max_lane = sa_const_b[8];
const int sa_const_w_max_lane = sa_const_w[7];
const int sa_const_p_b = __builtin_constant_p(__builtin_ia32_pavgb128((SaV16u){ 1u }, (SaV16u){ 2u }));
const int sa_const_p_w = __builtin_constant_p(__builtin_ia32_pavgw128((SaV8u){ 1u }, (SaV8u){ 2u }));

extern void sa_clobber(void);

__m128i sa_mm_epu8(__m128i a, __m128i b)
{
    return _mm_avg_epu8(a, b);
}

__m128i sa_mm_epu16(__m128i a, __m128i b)
{
    return _mm_avg_epu16(a, b);
}

SaV16u sa_builtin_b(SaV16u a, SaV16u b)
{
    return __builtin_ia32_pavgb128(a, b);
}

SaV8u sa_builtin_w(SaV8u a, SaV8u b)
{
    return __builtin_ia32_pavgw128(a, b);
}

SaV16u sa_lax_b(SaV16s a, SaV4i b, SaV4f c, __m128i d)
{
    const SaV16u p = __builtin_ia32_pavgb128(a, b);
    const SaV16u q = __builtin_ia32_pavgb128(c, d);
    return __builtin_ia32_pavgb128(p, q);
}

SaV8u sa_lax_w(SaV8s a, SaV4i b, SaV4f c, __m128i d)
{
    const SaV8u p = __builtin_ia32_pavgw128(a, b);
    const SaV8u q = __builtin_ia32_pavgw128(c, d);
    return __builtin_ia32_pavgw128(p, q);
}

int sa_lane_b(SaV16u a, SaV16u b, int idx)
{
    return (int)__builtin_ia32_pavgb128(a, b)[idx & 15];
}

int sa_lane_w(SaV8u a, SaV8u b, int idx)
{
    return (int)__builtin_ia32_pavgw128(a, b)[idx & 7];
}

void sa_block_static(unsigned char* out_b, unsigned short* out_w)
{
    static const SaV16u local_b = __builtin_ia32_pavgb128(
        (SaV16u){ 255u, 254u, 127u, 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 255u },
        (SaV16u){ 255u, 255u, 128u, 1u, 0u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 254u });
    static const SaV8u local_w = __builtin_ia32_pavgw128(
        (SaV8u){ 65535u, 65534u, 32767u, 0u, 1u, 1000u, 40000u, 65535u },
        (SaV8u){ 65535u, 65535u, 32768u, 1u, 0u, 1001u, 50000u, 0u });
    for (int i = 0; i < 16; i += 1)
    {
        out_b[i] = local_b[i];
    }
    for (int i = 0; i < 8; i += 1)
    {
        out_w[i] = local_w[i];
    }
}

static int sa_eval_a;
static int sa_eval_b;

static __m128i sa_take_m(int* counter, const __m128i* p)
{
    *counter += 1;
    return *p;
}

static SaV16u sa_take_b(int* counter, const SaV16u* p)
{
    *counter += 1;
    return *p;
}

static SaV8u sa_take_w(int* counter, const SaV8u* p)
{
    *counter += 1;
    return *p;
}

int sa_single_eval(const __m128i* ma, const __m128i* mb, const SaV16u* ba, const SaV16u* bb, const SaV8u* wa, const SaV8u* wb, __m128i* out)
{
    sa_eval_a = 0;
    sa_eval_b = 0;
    const __m128i* pa = ma;
    const __m128i* pb = mb;
    const SaV16u* pba = ba;
    const SaV16u* pbb = bb;
    const SaV8u* pwa = wa;
    const SaV8u* pwb = wb;
    out[0] = _mm_avg_epu8(sa_take_m(&sa_eval_a, pa++), sa_take_m(&sa_eval_b, pb++));
    out[1] = _mm_avg_epu16(sa_take_m(&sa_eval_a, pa++), sa_take_m(&sa_eval_b, pb++));
    out[2] = (__m128i)__builtin_ia32_pavgb128(sa_take_b(&sa_eval_a, pba++), sa_take_b(&sa_eval_b, pbb++));
    out[3] = (__m128i)__builtin_ia32_pavgw128(sa_take_w(&sa_eval_a, pwa++), sa_take_w(&sa_eval_b, pwb++));
    const int uneval = (int)(sizeof(__builtin_ia32_pavgb128(sa_take_b(&sa_eval_a, pba++), sa_take_b(&sa_eval_b, pbb++))) +
                             sizeof(_mm_avg_epu16(sa_take_m(&sa_eval_a, pa++), sa_take_m(&sa_eval_b, pb++))));
    const int ptr_steps = (int)(pa - ma) * 100 + (int)(pb - mb) * 10 + (int)(pba - ba) + (int)(pbb - bb) + (int)(pwa - wa) + (int)(pwb - wb);
    return sa_eval_a * 100000 + sa_eval_b * 10000 + ptr_steps + uneval;
}

// Preserves both live operands, same-operand, reversed order, and chained averages across two-address pavgb/pavgw.
void sa_live_b(__m128i a, __m128i b, __m128i* out)
{
    const __m128i r0 = _mm_avg_epu8(a, b);
    const __m128i r1 = _mm_avg_epu8(b, a);
    const __m128i r2 = _mm_avg_epu8(a, a);
    const __m128i r3 = _mm_avg_epu8(r0, b);
    out[0] = r0;
    out[1] = r1;
    out[2] = r2;
    out[3] = r3;
    out[4] = a;
    out[5] = b;
}

void sa_live_w(__m128i a, __m128i b, __m128i* out)
{
    const __m128i r0 = _mm_avg_epu16(a, b);
    const __m128i r1 = _mm_avg_epu16(b, a);
    const __m128i r2 = _mm_avg_epu16(a, a);
    const __m128i r3 = _mm_avg_epu16(r0, b);
    out[0] = r0;
    out[1] = r1;
    out[2] = r2;
    out[3] = r3;
    out[4] = a;
    out[5] = b;
}

__m128i sa_loop_b(__m128i init, const __m128i* arr, int n)
{
    __m128i acc = init;
    for (int i = 0; i < n; i += 1)
    {
        acc = _mm_avg_epu8(acc, arr[i]);
    }
    return acc;
}

__m128i sa_loop_w(__m128i init, const __m128i* arr, int n)
{
    __m128i acc = init;
    for (int i = 0; i < n; i += 1)
    {
        acc = _mm_avg_epu16(acc, arr[i]);
    }
    return acc;
}

__m128i sa_spill_b(__m128i a, __m128i b)
{
    const __m128i t = _mm_avg_epu8(a, b);
    sa_clobber();
    return _mm_avg_epu8(t, a);
}

__m128i sa_spill_w(__m128i a, __m128i b)
{
    const __m128i t = _mm_avg_epu16(a, b);
    sa_clobber();
    return _mm_avg_epu16(t, b);
}
