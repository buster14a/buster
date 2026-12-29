// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SSE2 pairwise signed 16-bit multiply-add: __builtin_ia32_pmaddwd128 and _mm_madd_epi16 (#6864).
// Covers public header and direct builtin forms, types, feature queries, constant evaluation,
// single evaluation, register and memory operands, ordinary wrappers, live-operand preservation,
// pair boundaries, and signed extremes including the 0x80000000 wraparound case.
#include "sse2_madd.h"
#include <string.h>

#if !defined(__SSE2__) || __SSE2__ != 1
#error "__SSE2__ must be defined to 1 on x86-64"
#endif

#if !defined(__has_builtin)
#error "__has_builtin must be available"
#endif

#if !__has_builtin(__builtin_ia32_pmaddwd128)
#error "__has_builtin(__builtin_ia32_pmaddwd128) must evaluate to 1"
#endif

typedef float SmF4 __attribute__((vector_size(16)));

_Static_assert(_Generic(__builtin_ia32_pmaddwd128((SmH8){ 0 }, (SmH8){ 0 }), SmI4: 1, default: 0), "direct builtin returns v4si");
_Static_assert(_Generic(__builtin_ia32_pmaddwd128((__m128i){ 0 }, (SmB16){ 0 }), SmI4: 1, default: 0), "lax 16-byte integer vectors return v4si");
_Static_assert(_Generic(__builtin_ia32_pmaddwd128((SmF4){ 0 }, (SmI4){ 0 }), SmI4: 1, default: 0), "lax 16-byte float/int vectors return v4si");
_Static_assert(_Generic(__builtin_ia32_pmaddwd128((SmH8){ 0 }, (SmH8){ 0 })[0], int: 1, default: 0), "builtin result lane type is int");
_Static_assert(_Generic(_mm_madd_epi16((__m128i){ 0 }, (__m128i){ 0 }), __m128i: 1, default: 0), "header intrinsic returns __m128i");
_Static_assert(sizeof(__builtin_ia32_pmaddwd128((SmH8){ 0 }, (SmH8){ 0 })) == 16u, "builtin result size is 16");
_Static_assert(_Alignof(__typeof__(__builtin_ia32_pmaddwd128((SmH8){ 0 }, (SmH8){ 0 }))) == 16u, "builtin result alignment is 16");
_Static_assert(__builtin_constant_p(__builtin_ia32_pmaddwd128((SmH8){ 1, 2, 3, 4, 5, 6, 7, 8 }, (SmH8){ 1, 1, 1, 1, 1, 1, 1, 1 })) == 0, "vector builtin is not __builtin_constant_p");
_Static_assert(__builtin_constant_p(__builtin_ia32_pmaddwd128((SmH8){ 1, 2, 3, 4, 5, 6, 7, 8 }, (SmH8){ 1, 1, 1, 1, 1, 1, 1, 1 })[0]) == 0, "vector builtin lane is not __builtin_constant_p");

const SmI4 sm_const_basic = __builtin_ia32_pmaddwd128(
    (SmH8){
        1,
        2,
        3,
        4,
        5,
        6,
        7,
        8,
    },
    (SmH8){
        10,
        20,
        30,
        40,
        50,
        60,
        70,
        80,
    });

const SmI4 sm_const_min_wrap = __builtin_ia32_pmaddwd128(
    (SmH8){
        -32768,
        -32768,
        -32768,
        32767,
        32767,
        32767,
        -1,
        -32768,
    },
    (SmH8){
        -32768,
        -32768,
        32767,
        -32768,
        32767,
        32767,
        1,
        1,
    });

static const SmH8 sm_static_a = {
    -32768,
    1,
    2,
    -3,
    32767,
    -32768,
    0,
    -1,
};

static const SmH8 sm_static_b = {
    -32768,
    -32768,
    -4,
    5,
    32767,
    32767,
    99,
    -32768,
};

const SmI4 sm_const_from_vars = __builtin_ia32_pmaddwd128(sm_static_a, sm_static_b);

const __m128i sm_const_m128i = (__m128i)__builtin_ia32_pmaddwd128(
    (SmI4){
        0x00020001,
        0x00040003,
        0x00060005,
        0x00080007,
    },
    (SmI4){
        0x00010001,
        0x00010001,
        0x00010001,
        0x00010001,
    });

__m128i sm_reg_header(__m128i a, __m128i b)
{
    return _mm_madd_epi16(a, b);
}

SmI4 sm_reg_builtin(SmH8 a, SmH8 b)
{
    return __builtin_ia32_pmaddwd128(a, b);
}

SmI4 sm_reg_lax(__m128i a, SmB16 b)
{
    return __builtin_ia32_pmaddwd128(a, b);
}

__m128i sm_reg_same(__m128i a)
{
    return _mm_madd_epi16(a, a);
}

__m128i sm_reg_live(__m128i a, __m128i b, __m128i* out_a, __m128i* out_b)
{
    const __m128i r = _mm_madd_epi16(a, b);
    *out_a = a;
    *out_b = b;
    return r;
}

__m128i sm_reg_right_dies(__m128i a, __m128i b)
{
    const __m128i r = _mm_madd_epi16(a, b);
    return _mm_add_epi32(r, a);
}

void sm_mem_ptr(const __m128i* a, const __m128i* b, __m128i* out)
{
    *out = _mm_madd_epi16(*a, *b);
}

void sm_mem_unaligned(const void* a, const void* b, void* out)
{
    SmH8 va;
    SmH8 vb;
    memcpy(&va, a, sizeof(va));
    memcpy(&vb, b, sizeof(vb));
    const SmI4 vr = __builtin_ia32_pmaddwd128(va, vb);
    memcpy(out, &vr, sizeof(vr));
}

void sm_mem_volatile(const volatile SmH8* a, const volatile SmH8* b, volatile SmI4* out)
{
    const SmH8 va = *a;
    const SmH8 vb = *b;
    *out = __builtin_ia32_pmaddwd128(va, vb);
}

__m128i sm_mem_struct(const SmPair* p)
{
    return _mm_madd_epi16(p->lhs, p->rhs);
}

__attribute__((noinline)) __m128i sm_ordinary_wrapper(__m128i a, __m128i b)
{
    return _mm_madd_epi16(a, b);
}

__m128i sm_call_ordinary(__m128i a, __m128i b, __m128i c)
{
    const __m128i ab = sm_ordinary_wrapper(a, b);
    const __m128i bc = sm_ordinary_wrapper(b, c);
    return _mm_add_epi32(ab, bc);
}

static __attribute__((noinline)) __m128i sm_step_m128i(const __m128i* p, int* slot)
{
    *slot += 1;
    return *p;
}

static __attribute__((noinline)) SmH8 sm_step_h8(const SmH8* p, int* slot)
{
    *slot += 1;
    return *p;
}

__m128i sm_single_eval_header(const __m128i* pa, const __m128i* pb, int* counts)
{
    return _mm_madd_epi16(sm_step_m128i(pa, &counts[0]), sm_step_m128i(pb, &counts[1]));
}

SmI4 sm_single_eval_builtin(const SmH8* pa, const SmH8* pb, int* counts)
{
    return __builtin_ia32_pmaddwd128(sm_step_h8(pa, &counts[0]), sm_step_h8(pb, &counts[1]));
}

__m128i sm_single_eval_ptr(const __m128i** pa, const __m128i** pb)
{
    return _mm_madd_epi16(*(*pa)++, *(*pb)++);
}

__m128i sm_loop_accum(const __m128i* a, const __m128i* b, int n)
{
    __m128i acc = _mm_setzero_si128();
    for (int i = 0; i < n; i += 1)
    {
        acc = _mm_add_epi32(acc, _mm_madd_epi16(a[i], b[i]));
    }
    return acc;
}

SmI4 sm_static_local(void)
{
    static const SmI4 v = __builtin_ia32_pmaddwd128(
        (SmH8){
            -32768,
            -32768,
            100,
            -200,
            300,
            -400,
            500,
            -600,
        },
        (SmH8){
            -32768,
            -32768,
            3,
            4,
            5,
            6,
            7,
            8,
        });
    return v;
}

int sm_feature_queries(void)
{
    const int has_sse2 =
#ifdef __SSE2__
        __SSE2__;
#else
        0;
#endif
    const int has_madd =
#if __has_builtin(__builtin_ia32_pmaddwd128)
        1;
#else
        0;
#endif
    return has_sse2 * 10 + has_madd;
}
