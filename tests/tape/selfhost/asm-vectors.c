// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: inline assembly with 16-byte vectors in XMM registers ("x", "+x", "=x"; interpreter_native_test.c's MXCSR
// probes in main_unit_backend.c, an __m128i's scalar operation between ldmxcsr and stmxcsr), named and numbered, of
// a local, a temporary and a static object. run's value is clang -O0's.

#include <immintrin.h>
#include <stdint.h>

static __m128i g;

static uint32_t probe(uint64_t a, uint64_t b, int single, uint64_t* out)
{
    uint32_t control = 0x1f80u | (uint32_t)((a & 3u) << 13);
    const uint32_t saved = _mm_getcsr();
    uint32_t status = 0;
    __m128i x = _mm_cvtsi64_si128((int64_t)a);
    const __m128i y = _mm_cvtsi64_si128((int64_t)b);
    if (single)
    {
        __asm__ volatile("ldmxcsr %[control]\n\taddss %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
    }
    else
    {
        __asm__ volatile("ldmxcsr %[control]\n\tdivsd %[y], %[x]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [x] "+x"(x), [status] "=m"(status) : [y] "x"(y), [control] "m"(control), [saved] "m"(saved));
    }
    *out = (uint64_t)_mm_cvtsi128_si64(x);
    return status;
}

long run(long x)
{
    const uint64_t a = 0x3ff0000000000001ull + (uint64_t)(x & 7);
    const uint64_t b = 0x4008000000000000ull - (uint64_t)(x & 3);
    uint64_t r1 = 0;
    uint64_t r2 = 0;
    const uint32_t s1 = probe(0x3f800001u + (uint64_t)(x & 15), 0x40400000u, 1, &r1);
    const uint32_t s2 = probe(a, b, 0, &r2);
    __m128 f = _mm_set_ps(1.0f, 2.0f, 3.0f, (float)x);
    __m128d d;
    __asm__("movaps %1, %0\n\taddps %1, %0" : "=x"(f) : "x"(f));
    __asm__("cvtps2pd %1, %0" : "=x"(d) : "x"(f));
    g = _mm_set1_epi32((int)x);
    __asm__("paddd %1, %0" : "+x"(g) : "x"(_mm_set_epi32(1, 2, 3, 4)));
    long h = (long)r1 * 31 + (long)s1;
    h = h * 31 + (long)r2;
    h = h * 31 + (long)s2;
    h = h * 31 + (long)(_mm_cvtsd_f64(d) * 1000.0) + (long)_mm_cvtss_f32(_mm_shuffle_ps(f, f, 3));
    h = h * 31 + _mm_extract_epi32(g, 0) + _mm_extract_epi32(g, 3) * 7;
    return h;
}
