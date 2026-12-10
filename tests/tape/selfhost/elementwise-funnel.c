// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_elementwise_fshl and fshr of integer vectors (the intrinsic headers' _mm512_rolv_epi32 and
// _mm512_rorv_epi32 in the compiler's own sources, whose two first operands are one vector: a rotation), of 16-, 32-
// and 64-bit elements of each sign at 16, 32 and 64 bytes, as the full pipeline's rows make them: VPSHLDV and VPSHRDV of
// AVX-512 VBMI2, which run's target attribute names beside the test's x86-64-v4. Counts reach past the element's width
// (taken modulo it). Each result's elements are mixed into run's value, clang -O0's.
typedef short I16x8 __attribute__((vector_size(16)));
typedef unsigned short U16x16 __attribute__((vector_size(32)));
typedef short I16x32 __attribute__((vector_size(64)));
typedef unsigned U32x4 __attribute__((vector_size(16)));
typedef int I32x8 __attribute__((vector_size(32)));
typedef unsigned U32x16 __attribute__((vector_size(64)));
typedef long long I64x2 __attribute__((vector_size(16)));
typedef unsigned long long U64x4 __attribute__((vector_size(32)));
typedef long long I64x8 __attribute__((vector_size(64)));

// The generator's next bits, of type E.
#define NEXT(E) (s = s * 6364136223846793005ull + 1442695040888963407ull, (E)(s >> 7))

// fshl and fshr of a and b by c (each of `n` elements of type E from the generator, c's up to twice the width), and the
// rotations of a by c, into the hash h.
#define FUNNEL(T, E, n)                                                                       \
    do                                                                                        \
    {                                                                                         \
        T a;                                                                                  \
        T b;                                                                                  \
        T c;                                                                                  \
        for (int i = 0; i < (n); i += 1)                                                      \
        {                                                                                     \
            a[i] = NEXT(E);                                                                   \
            b[i] = NEXT(E);                                                                   \
            c[i] = (E)(NEXT(unsigned) % (2u * 8u * (unsigned)sizeof(E)));                     \
        }                                                                                     \
        T l = __builtin_elementwise_fshl(a, b, c);                                            \
        T r = __builtin_elementwise_fshr(a, b, c);                                            \
        T left = __builtin_elementwise_fshl(a, a, c);                                         \
        T right = __builtin_elementwise_fshr(a, a, c);                                        \
        for (int i = 0; i < (n); i += 1)                                                      \
        {                                                                                     \
            h = h * 1000003u ^ (unsigned long long)l[i];                                      \
            h = h * 1000003u ^ (unsigned long long)r[i];                                      \
            h = h * 1000003u ^ (unsigned long long)left[i];                                   \
            h = h * 1000003u ^ (unsigned long long)right[i];                                  \
        }                                                                                     \
    } while (0)

__attribute__((target("avx512vbmi2"))) long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    FUNNEL(I16x8, short, 8);
    FUNNEL(U16x16, unsigned short, 16);
    FUNNEL(I16x32, short, 32);
    FUNNEL(U32x4, unsigned, 4);
    FUNNEL(I32x8, int, 8);
    FUNNEL(U32x16, unsigned, 16);
    FUNNEL(I64x2, long long, 2);
    FUNNEL(U64x4, unsigned long long, 4);
    FUNNEL(I64x8, long long, 8);
    return (long)(h >> 1);
}
