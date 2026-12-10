// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_elementwise_max and _min of integer vectors (the intrinsic headers' _mm_max_epu8,
// _mm512_min_epi8 and _mm512_min_epu32 in the tape path's own sources), of each element's width and sign at 16, 32 and
// 64 bytes, as the full pipeline's rows make them. Each result's elements are mixed into run's value, clang -O0's.
typedef signed char I8x16 __attribute__((vector_size(16)));
typedef unsigned char U8x16 __attribute__((vector_size(16)));
typedef signed char I8x64 __attribute__((vector_size(64)));
typedef unsigned char U8x32 __attribute__((vector_size(32)));
typedef short I16x16 __attribute__((vector_size(32)));
typedef unsigned short U16x8 __attribute__((vector_size(16)));
typedef unsigned short U16x32 __attribute__((vector_size(64)));
typedef int I32x4 __attribute__((vector_size(16)));
typedef int I32x16 __attribute__((vector_size(64)));
typedef unsigned U32x8 __attribute__((vector_size(32)));
typedef unsigned U32x16 __attribute__((vector_size(64)));
typedef long long I64x2 __attribute__((vector_size(16)));
typedef long long I64x4 __attribute__((vector_size(32)));
typedef unsigned long long U64x2 __attribute__((vector_size(16)));
typedef unsigned long long U64x8 __attribute__((vector_size(64)));

// a and b of type T, `n` elements of type E each from the generator's next bits; r = op(a, b), each element mixed into h.
#define EXTREME(T, E, n, op)                                                                      \
    do                                                                                            \
    {                                                                                             \
        T a;                                                                                      \
        T b;                                                                                      \
        for (int i = 0; i < (n); i += 1)                                                          \
        {                                                                                         \
            s = s * 6364136223846793005ull + 1442695040888963407ull;                              \
            a[i] = (E)(s >> 7);                                                                   \
            s = s * 6364136223846793005ull + 1442695040888963407ull;                              \
            b[i] = (E)(s >> 11);                                                                  \
        }                                                                                         \
        T r = op(a, b);                                                                           \
        for (int i = 0; i < (n); i += 1)                                                          \
        {                                                                                         \
            h = h * 1000003u ^ (unsigned long long)r[i];                                          \
        }                                                                                         \
    } while (0)

long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    EXTREME(I8x16, signed char, 16, __builtin_elementwise_max);
    EXTREME(U8x16, unsigned char, 16, __builtin_elementwise_max);
    EXTREME(I8x16, signed char, 16, __builtin_elementwise_min);
    EXTREME(U8x16, unsigned char, 16, __builtin_elementwise_min);
    EXTREME(I8x64, signed char, 64, __builtin_elementwise_min);
    EXTREME(U8x32, unsigned char, 32, __builtin_elementwise_max);
    EXTREME(I16x16, short, 16, __builtin_elementwise_max);
    EXTREME(U16x8, unsigned short, 8, __builtin_elementwise_min);
    EXTREME(U16x32, unsigned short, 32, __builtin_elementwise_max);
    EXTREME(I32x4, int, 4, __builtin_elementwise_min);
    EXTREME(I32x16, int, 16, __builtin_elementwise_max);
    EXTREME(U32x8, unsigned, 8, __builtin_elementwise_max);
    EXTREME(U32x16, unsigned, 16, __builtin_elementwise_min);
    EXTREME(I64x2, long long, 2, __builtin_elementwise_max);
    EXTREME(I64x4, long long, 4, __builtin_elementwise_min);
    EXTREME(U64x2, unsigned long long, 2, __builtin_elementwise_min);
    EXTREME(U64x8, unsigned long long, 8, __builtin_elementwise_max);
    // A const operand beside one of the type unqualified: the builtin's type is theirs.
    const I32x4 c = { (int)x, -3, 7, 0 };
    I32x4 d = { 2, (int)x, -9, 5 };
    I32x4 e = __builtin_elementwise_max(c, d) + __builtin_elementwise_min(d, c);
    for (int i = 0; i < 4; i += 1)
    {
        h = h * 1000003u ^ (unsigned long long)e[i];
    }
    return (long)(h >> 1);
}
