// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_elementwise_popcount of integer vectors (the intrinsic headers' _mm512_popcnt_epi8 in the
// compiler's own sources), of each element's width and sign at 16, 32 and 64 bytes, as the full pipeline's rows make
// them: VPOPCNTB and VPOPCNTW of AVX-512 BITALG, VPOPCNTD and VPOPCNTQ of AVX-512 VPOPCNTDQ, which run's target
// attribute names beside the test's x86-64-v4. Each result's elements are mixed into run's value, clang -O0's.
typedef signed char I8x16 __attribute__((vector_size(16)));
typedef unsigned char U8x32 __attribute__((vector_size(32)));
typedef signed char I8x64 __attribute__((vector_size(64)));
typedef unsigned short U16x8 __attribute__((vector_size(16)));
typedef short I16x16 __attribute__((vector_size(32)));
typedef unsigned short U16x32 __attribute__((vector_size(64)));
typedef int I32x4 __attribute__((vector_size(16)));
typedef unsigned U32x8 __attribute__((vector_size(32)));
typedef int I32x16 __attribute__((vector_size(64)));
typedef unsigned long long U64x2 __attribute__((vector_size(16)));
typedef long long I64x4 __attribute__((vector_size(32)));
typedef unsigned long long U64x8 __attribute__((vector_size(64)));

// The generator's next bits shifted right by some of their own, so that the counts vary, of type E.
#define NEXT(E) (s = s * 6364136223846793005ull + 1442695040888963407ull, (E)((s >> 3) >> (s & 63)))

// popcount of a, `n` elements of type E from the generator (every third all ones), into r, each element mixed into h.
#define COUNT(T, E, n)                                    \
    do                                                    \
    {                                                     \
        T a;                                              \
        for (int i = 0; i < (n); i += 1)                  \
        {                                                 \
            a[i] = i % 3 == 2 ? (E)~(E)0 : NEXT(E);       \
        }                                                 \
        T r = __builtin_elementwise_popcount(a);          \
        for (int i = 0; i < (n); i += 1)                  \
        {                                                 \
            h = h * 1000003u ^ (unsigned long long)r[i];  \
        }                                                 \
    } while (0)

__attribute__((target("avx512vpopcntdq,avx512bitalg"))) long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    COUNT(I8x16, signed char, 16);
    COUNT(U8x32, unsigned char, 32);
    COUNT(I8x64, signed char, 64);
    COUNT(U16x8, unsigned short, 8);
    COUNT(I16x16, short, 16);
    COUNT(U16x32, unsigned short, 32);
    COUNT(I32x4, int, 4);
    COUNT(U32x8, unsigned, 8);
    COUNT(I32x16, int, 16);
    COUNT(U64x2, unsigned long long, 2);
    COUNT(I64x4, long long, 4);
    COUNT(U64x8, unsigned long long, 8);
    // A const operand and the count of a sum: the builtin's type is its operand's.
    const U32x8 c = { (unsigned)x, 3, 7, 0x80000000u, 1, 255, 65535, ~0u };
    U32x8 d = { 2, (unsigned)x, 0, 5, 0, 1, 2, 3 };
    U32x8 e = __builtin_elementwise_popcount(c + d) + __builtin_elementwise_popcount(c);
    for (int i = 0; i < 8; i += 1)
    {
        h = h * 1000003u ^ (unsigned long long)e[i];
    }
    return (long)(h >> 1);
}
