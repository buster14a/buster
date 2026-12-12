// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: c_builtin_lower_test.c's matrix of generic overflow builtins: every pair of operands of unsigned long, long,
// unsigned __int128, __int128, _BitInt(100) and unsigned _BitInt(127), each operation into results of every width
// and signedness to 128 bits (a _Bool, standard integers, 128-bit ones and _BitInts), at the edges of each width. The
// exact result of operands of both signednesses beside a 128-bit one needs more than 128 bits
// (tape_cc_overflow_general). run's value is clang -O0's.

typedef unsigned long u64;
typedef long i64;
typedef unsigned __int128 u128;
typedef __int128 i128;
typedef _BitInt(100) b100;
typedef unsigned _BitInt(127) ub127;

#define ONE(A, B, R)                                                                  \
    do                                                                                \
    {                                                                                 \
        R destination;                                                                \
        int o;                                                                        \
        if (id == 0)                                                                  \
        {                                                                             \
            o = __builtin_add_overflow((A)a, (B)b, &destination);                     \
        }                                                                             \
        else if (id == 1)                                                             \
        {                                                                             \
            o = __builtin_sub_overflow((A)a, (B)b, &destination);                     \
        }                                                                             \
        else                                                                          \
        {                                                                             \
            o = __builtin_mul_overflow((A)a, (B)b, &destination);                     \
        }                                                                             \
        u128 w = (u128)destination;                                                   \
        h = h * 1000003 + (u64)w + (u64)(w >> 64) * 31 + (u64)o * 7;                 \
    } while (0)

#define RESULTS(A, B)                                                                 \
    ONE(A, B, _Bool);                                                                 \
    ONE(A, B, signed char);                                                           \
    ONE(A, B, unsigned);                                                              \
    ONE(A, B, u64);                                                                   \
    ONE(A, B, i64);                                                                   \
    ONE(A, B, u128);                                                                  \
    ONE(A, B, i128);                                                                  \
    ONE(A, B, _BitInt(65));                                                           \
    ONE(A, B, unsigned _BitInt(65));                                                  \
    ONE(A, B, _BitInt(96));                                                           \
    ONE(A, B, unsigned _BitInt(100));                                                 \
    ONE(A, B, _BitInt(127));                                                          \
    ONE(A, B, unsigned _BitInt(127));                                                 \
    ONE(A, B, unsigned _BitInt(128));                                                 \
    ONE(A, B, _BitInt(128));                                                          \
    ONE(A, B, _BitInt(7));                                                            \
    ONE(A, B, unsigned _BitInt(3));

#define SECOND(A)                                                                     \
    RESULTS(A, u64)                                                                   \
    RESULTS(A, i64)                                                                   \
    RESULTS(A, u128)                                                                  \
    RESULTS(A, i128)                                                                  \
    RESULTS(A, b100)                                                                  \
    RESULTS(A, ub127)

static u64 cell(int id, i128 a, i128 b, int first)
{
    u64 h = 0;
    switch (first)
    {
        case 0: SECOND(u64) break;
        case 1: SECOND(i64) break;
        case 2: SECOND(u128) break;
        case 3: SECOND(i128) break;
        case 4: SECOND(b100) break;
        default: SECOND(ub127) break;
    }
    return h;
}

long run(long x)
{
    static const i128 values[] = {
        0, 1, -1, 2, -2, 0x7fffffffffffffffl, (i128)0x8000000000000000ul, (i128)0xfffffffffffffffful, ((i128)1 << 64) + 3,
        -((i128)1 << 64), (i128)(((u128)1 << 127) - 1), -(i128)(((u128)1 << 127) - 1) - 1, (i128)1 << 99, -((i128)1 << 99),
        (i128)1 << 126, (i128)0xfedcba9876543210ul * (i128)0x123456789ul, -(i128)0x7654321ul * 0x1000000001l,
    };
    const int count = (int)(sizeof(values) / sizeof(values[0]));
    u64 h = (u64)x;
    for (int first = 0; first < 6; first += 1)
    {
        for (int i = 0; i < count; i += 1)
        {
            for (int j = 0; j < count; j += 1)
            {
                for (int id = 0; id < 3; id += 1)
                {
                    h = h * 31 + cell(id, values[i] + (x & 1), values[j], first);
                }
            }
        }
    }
    return (long)h;
}
