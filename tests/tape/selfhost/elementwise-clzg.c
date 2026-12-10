// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_elementwise_clzg of vectors of 32- and 64-bit integers (the intrinsic headers'
// _mm512_lzcnt_epi64 and _mm_lzcnt_epi32 in the compiler's own sources), signed and unsigned, at 16, 32 and 64 bytes,
// as the full pipeline's rows make them: of one operand, whose zero elements are undefined and so never zero here, and
// of two, the second's element where the first's is zero. Each result's elements are mixed into run's value.
typedef int I32x4 __attribute__((vector_size(16)));
typedef unsigned U32x8 __attribute__((vector_size(32)));
typedef int I32x16 __attribute__((vector_size(64)));
typedef unsigned U32x16 __attribute__((vector_size(64)));
typedef unsigned long long U64x2 __attribute__((vector_size(16)));
typedef long long I64x4 __attribute__((vector_size(32)));
typedef unsigned long long U64x8 __attribute__((vector_size(64)));

// The generator's next bits shifted right by some of their own, so that the counts vary: never zero where `nonzero`.
#define NEXT(E, nonzero) \
    (s = s * 6364136223846793005ull + 1442695040888963407ull, (E)(((s >> 3) >> (s & 63)) | ((nonzero) ? 1u : 0u)))

// clzg of a (never zero) into r, each element mixed into h.
#define COUNT(T, E, n)                                \
    do                                                \
    {                                                 \
        T a;                                          \
        for (int i = 0; i < (n); i += 1)              \
        {                                             \
            a[i] = NEXT(E, 1);                        \
        }                                             \
        T r = __builtin_elementwise_clzg(a);          \
        for (int i = 0; i < (n); i += 1)              \
        {                                             \
            h = h * 1000003u ^ (unsigned long long)r[i]; \
        }                                             \
    } while (0)

// clzg of a, b where a's element is zero (a quarter of them), into r, each element mixed into h.
#define COUNT_OR(T, E, n)                                            \
    do                                                               \
    {                                                                \
        T a;                                                         \
        T b;                                                         \
        for (int i = 0; i < (n); i += 1)                             \
        {                                                            \
            a[i] = NEXT(E, 0);                                       \
            a[i] = (s & 0x300u) == 0 ? (E)0 : a[i];                  \
            b[i] = NEXT(E, 0);                                       \
        }                                                            \
        T r = __builtin_elementwise_clzg(a, b);                      \
        for (int i = 0; i < (n); i += 1)                             \
        {                                                            \
            h = h * 1000003u ^ (unsigned long long)r[i];             \
        }                                                            \
    } while (0)

long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    COUNT(I32x4, int, 4);
    COUNT(U32x8, unsigned, 8);
    COUNT(I32x16, int, 16);
    COUNT(U64x2, unsigned long long, 2);
    COUNT(I64x4, long long, 4);
    COUNT(U64x8, unsigned long long, 8);
    COUNT_OR(I32x4, int, 4);
    COUNT_OR(U32x16, unsigned, 16);
    COUNT_OR(U64x2, unsigned long long, 2);
    COUNT_OR(I64x4, long long, 4);
    COUNT_OR(U64x8, unsigned long long, 8);
    // A const operand beside one of the type unqualified, and the count of a sum: the builtin's type is theirs.
    const U32x8 c = { (unsigned)x | 1u, 3, 7, 0x80000000u, 1, 255, 65536, 9 };
    U32x8 d = { 2, (unsigned)x, 0, 5, 0, 1, 2, 3 };
    U32x8 e = __builtin_elementwise_clzg(d, c) + __builtin_elementwise_clzg(c + 0u, d);
    for (int i = 0; i < 8; i += 1)
    {
        h = h * 1000003u ^ (unsigned long long)e[i];
    }
    return (long)(h >> 1);
}
