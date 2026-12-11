// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: inline assembly with 32- and 64-byte vectors in YMM and ZMM registers ("x", "v"; ir_optimize_test's MXCSR
// probes in main_unit_backend.c, an __m512i's FMA and conversion between ldmxcsr and stmxcsr), each register printed
// at its operand's width or by the x modifier, of a local, a temporary and a static object. run's value is clang -O0's.

#include <immintrin.h>
#include <stdint.h>

static __m256d wide;

static uint32_t probe(uint32_t control, int op, const uint64_t* words, uint64_t* out)
{
    const uint32_t saved = _mm_getcsr();
    uint32_t status = 0;
    __m512i a = _mm512_loadu_si512(words);
    const __m512i b = _mm512_loadu_si512(words + 8);
    const __m512i c = _mm512_loadu_si512(words + 16);
    if (op == 0)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvfmadd213ps %[c], %[b], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [b] "v"(b), [c] "v"(c), [control] "m"(control), [saved] "m"(saved));
    }
    else if (op == 1)
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvfmadd213pd %[c], %[b], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [b] "v"(b), [c] "v"(c), [control] "m"(control), [saved] "m"(saved));
    }
    else
    {
        __asm__ volatile("ldmxcsr %[control]\n\tvcvtdq2ps %[a], %[a]\n\tstmxcsr %[status]\n\tldmxcsr %[saved]" : [a] "+v"(a), [status] "=m"(status) : [control] "m"(control), [saved] "m"(saved));
    }
    _mm512_storeu_si512(out, a);
    return status;
}

long run(long x)
{
    uint64_t words[24];
    uint64_t out[8];
    for (int i = 0; i < 24; i += 1)
    {
        words[i] = 0x3ff0000000000001ull + (uint64_t)(x * 7 + i * 13) * 0x10000100001ull;
    }
    long h = 0;
    for (int op = 0; op < 3; op += 1)
    {
        const uint32_t status = probe(0x1f80u | (uint32_t)((op + x) & 3) << 13, op, words, out);
        h = h * 31 + (long)status;
        for (int i = 0; i < 8; i += 1)
        {
            h = h * 31 + (long)out[i];
        }
    }
    __m256i v = _mm256_set1_epi64x(x);
    __asm__("vpaddq %0, %0, %0" : "+x"(v));
    __m256d d;
    __asm__("vcvtqq2pd %1, %0" : "=v"(d) : "x"(v));
    wide = d;
    __asm__("vaddpd %0, %0, %0" : "+v"(wide));
    __m128i lo;
    __asm__("vmovdqa %x1, %0" : "=x"(lo) : "v"(v));
    h = h * 31 + _mm256_extract_epi64(v, 3) + (long)_mm256_cvtsd_f64(wide) + _mm_extract_epi64(lo, 1);
    return h;
}
