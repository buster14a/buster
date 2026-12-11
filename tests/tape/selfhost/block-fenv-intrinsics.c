// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: an intrinsic header's functions in a unit whose floating-point pragmas are at blocks' starts, as tier0_test.c's
// and ir_optimize_simd_test.c's FENV_ACCESS oracles are (in main_unit_backend.c): _mm_getcsr, _mm_setcsr and an
// addition the rounding mode rounds inside a strict block, vector arithmetic outside one. The header's functions keep
// their definitions' state. run's value is clang -O0's.
#include <immintrin.h>

static __attribute__((noinline)) unsigned int rounding_of(unsigned int mode)
{
#pragma STDC FENV_ACCESS ON
    const unsigned int saved = _mm_getcsr();
    _mm_setcsr((saved & ~0x6000u) | (mode << 13));
    const unsigned int now = _mm_getcsr();
    // An addition the rounding mode rounds: 1 + 2^-30, to 1 or the next float up.
    const float sum = _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(1.0f), _mm_set_ss(0x1p-30f)));
    _mm_setcsr(saved);
    return ((now >> 13) & 3u) * 2u + (sum != 1.0f);
}

static __attribute__((noinline)) float sum_of(float a, float b)
{
    const __m128 v = _mm_add_ps(_mm_set1_ps(a), _mm_set1_ps(b));
    return _mm_cvtss_f32(v);
}

long run(long x)
{
    long r = 0;
    for (unsigned int mode = 0; mode < 4; mode += 1)
    {
        r = r * 5 + rounding_of(mode);
    }
    return r * 1000 + (long)sum_of((float)x, 2.5f);
}
