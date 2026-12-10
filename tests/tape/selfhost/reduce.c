// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __builtin_reduce_add, _mul, _and, _or, _xor, _min and _max of integer vectors (reduce_or in the tape
// path's own sources), of each element's width and sign at 16, 32 and 64 bytes, as the full pipeline's rows make them:
// halvings down to the element, in one row or two. Every lane is the one set (or, xor) or the one short of all ones
// (and) once, so that a halving which drops a lane shows; the others reduce the generator's bits, which set signed
// narrow elements' top bits, the products' factors odd. Each result is mixed into run's value, clang -O0's.
typedef signed char I8x16 __attribute__((vector_size(16)));
typedef signed char I8x32 __attribute__((vector_size(32)));
typedef signed char I8x64 __attribute__((vector_size(64)));
typedef unsigned char U8x16 __attribute__((vector_size(16)));
typedef unsigned char U8x32 __attribute__((vector_size(32)));
typedef unsigned char U8x64 __attribute__((vector_size(64)));
typedef short I16x8 __attribute__((vector_size(16)));
typedef short I16x16 __attribute__((vector_size(32)));
typedef short I16x32 __attribute__((vector_size(64)));
typedef unsigned short U16x8 __attribute__((vector_size(16)));
typedef unsigned short U16x16 __attribute__((vector_size(32)));
typedef unsigned short U16x32 __attribute__((vector_size(64)));
typedef int I32x4 __attribute__((vector_size(16)));
typedef int I32x8 __attribute__((vector_size(32)));
typedef int I32x16 __attribute__((vector_size(64)));
typedef unsigned U32x4 __attribute__((vector_size(16)));
typedef unsigned U32x8 __attribute__((vector_size(32)));
typedef unsigned U32x16 __attribute__((vector_size(64)));
typedef long long I64x2 __attribute__((vector_size(16)));
typedef long long I64x4 __attribute__((vector_size(32)));
typedef long long I64x8 __attribute__((vector_size(64)));
typedef unsigned long long U64x2 __attribute__((vector_size(16)));
typedef unsigned long long U64x4 __attribute__((vector_size(32)));
typedef unsigned long long U64x8 __attribute__((vector_size(64)));

// The generator's next bits, of type E.
#define NEXT(E) (s = s * 6364136223846793005ull + 1442695040888963407ull, (E)(s >> 17))

// Of a vector of type T, `n` elements of type E: for each lane k, or and xor of only lane k set and and of only lane k
// short of all ones; then add, mul (of odd factors), min and max of the generator's bits. Each result mixed into h.
#define REDUCE(T, E, n)                                                   \
    do                                                                    \
    {                                                                     \
        for (int k = 0; k < (n); k += 1)                                  \
        {                                                                 \
            T a;                                                          \
            T b;                                                          \
            const E bit = (E)(1ull << (k * 5 % (int)(8 * sizeof(E))));    \
            for (int i = 0; i < (n); i += 1)                              \
            {                                                             \
                a[i] = i == k ? (E)(NEXT(E) | bit) : (E)0;                \
                b[i] = i == k ? (E)~bit : (E)~(E)0;                       \
            }                                                             \
            h = h * 1000003u ^ (unsigned long long)__builtin_reduce_or(a);  \
            h = h * 1000003u ^ (unsigned long long)__builtin_reduce_xor(a); \
            h = h * 1000003u ^ (unsigned long long)__builtin_reduce_and(b); \
        }                                                                 \
        T c;                                                              \
        T d;                                                              \
        for (int i = 0; i < (n); i += 1)                                  \
        {                                                                 \
            c[i] = NEXT(E);                                               \
            d[i] = (E)(NEXT(E) | 1u);                                     \
        }                                                                 \
        h = h * 1000003u ^ (unsigned long long)__builtin_reduce_add(c);   \
        h = h * 1000003u ^ (unsigned long long)__builtin_reduce_mul(d);   \
        h = h * 1000003u ^ (unsigned long long)__builtin_reduce_min(c);   \
        h = h * 1000003u ^ (unsigned long long)__builtin_reduce_max(c);   \
        h = h * 1000003u ^ (unsigned long long)__builtin_reduce_xor(c);   \
    } while (0)

long run(long x)
{
    unsigned long long s = (unsigned long long)x * 0x9e3779b97f4a7c15ull;
    unsigned long long h = 0;
    REDUCE(I8x16, signed char, 16);
    REDUCE(I8x32, signed char, 32);
    REDUCE(I8x64, signed char, 64);
    REDUCE(U8x16, unsigned char, 16);
    REDUCE(U8x32, unsigned char, 32);
    REDUCE(U8x64, unsigned char, 64);
    REDUCE(I16x8, short, 8);
    REDUCE(I16x16, short, 16);
    REDUCE(I16x32, short, 32);
    REDUCE(U16x8, unsigned short, 8);
    REDUCE(U16x16, unsigned short, 16);
    REDUCE(U16x32, unsigned short, 32);
    REDUCE(I32x4, int, 4);
    REDUCE(I32x8, int, 8);
    REDUCE(I32x16, int, 16);
    REDUCE(U32x4, unsigned, 4);
    REDUCE(U32x8, unsigned, 8);
    REDUCE(U32x16, unsigned, 16);
    REDUCE(I64x2, long long, 2);
    REDUCE(I64x4, long long, 4);
    REDUCE(I64x8, long long, 8);
    REDUCE(U64x2, unsigned long long, 2);
    REDUCE(U64x4, unsigned long long, 4);
    REDUCE(U64x8, unsigned long long, 8);
    // A const operand and the reduction of a sum: the result is the element, as wide as an operator's operands.
    const U16x8 e = { (unsigned short)x, 3, 7, 0x8000u, 1, 255, 65535, 9 };
    U16x8 f = { 2, (unsigned short)(x >> 3), 0, 5, 0, 1, 2, 3 };
    h = h * 1000003u ^ (unsigned long long)(__builtin_reduce_add(e + f) + __builtin_reduce_max(e));
    h = h * 1000003u ^ (unsigned long long)sizeof(__builtin_reduce_add(e));
    return (long)(h >> 1);
}
