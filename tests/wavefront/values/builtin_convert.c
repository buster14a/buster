// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Each scalar builtin converts an argument of each arithmetic type, _Complex ones and bit-fields too, to its parameter's type (#5996).
// builtin_convert_main.c gives the operands and prints what clang's code gives.
#include "builtin_convert.h"

#define TARGET(what) __attribute__((target(what)))
#define VECTOR(name, lane, size) typedef lane name __attribute__((vector_size(size)))
VECTOR(L2, long long, 16);
VECTOR(B16, char, 16);

// A rounded value as an integer, or 7 for one that a long long may not hold.
static long long whole(double d)
{
    return d > 1e18 ? 7 : (long long)d;
}
#define __builtin_round_down(v) whole(__builtin_floor(v))
#define __builtin_round_up(v) whole(__builtin_ceil(v))

// The operand as a parameter's value, from memory, and beside values that live on.
#define ONE(name, features, t, type)                                                                   \
    features static long long name##_##t(const void* p)                                                \
    {                                                                                                  \
        const type v = *(const type*)p;                                                                \
        const volatile type* const q = p;                                                              \
        const unsigned long long r = (long long)__builtin_##name(v);                                   \
        return (long long)(r * 1000003 + (r ^ (3 - (r + 5 * (r ^ (long long)__builtin_##name(*q)))))); \
    }
#define TWO(name, features, t, type)                                                                           \
    features static long long name##_##t(const void* p)                                                        \
    {                                                                                                          \
        const type v = *(const type*)p;                                                                        \
        const volatile type* const q = p;                                                                      \
        long wide = 0x123456789abcdef;                                                                         \
        const unsigned long long r = (long long)__builtin_##name(v, 5) ^ (long long)__builtin_##name(wide, v); \
        return (long long)(r * 1000003 + (r ^ (3 - (r + 5 * (r ^ (long long)__builtin_##name(*q, *q))))));     \
    }

#define ONES(X, ...)                                                                                            \
    X(popcount, , __VA_ARGS__) X(popcountl, , __VA_ARGS__) X(popcountll, , __VA_ARGS__) X(clz, , __VA_ARGS__)   \
    X(parity, , __VA_ARGS__) X(parityl, , __VA_ARGS__) X(parityll, , __VA_ARGS__) X(clzl, , __VA_ARGS__)       \
    X(ctzl, , __VA_ARGS__) X(ffs, , __VA_ARGS__) X(ffsl, , __VA_ARGS__) X(ffsll, , __VA_ARGS__)                 \
    X(clzll, , __VA_ARGS__) X(ctz, , __VA_ARGS__) X(ctzll, , __VA_ARGS__) X(bswap16, , __VA_ARGS__)             \
    X(bswap32, , __VA_ARGS__) X(bswap64, , __VA_ARGS__) X(round_down, , __VA_ARGS__) X(round_up, , __VA_ARGS__) \
    X(ia32_tzcnt_u32, TARGET("bmi"), __VA_ARGS__) X(ia32_tzcnt_u64, TARGET("bmi"), __VA_ARGS__)                 \
    X(ia32_kmovq, TARGET("avx512bw"), __VA_ARGS__)
#define TWOS(X, ...)                                                                                             \
    X(expect, , __VA_ARGS__) X(rotateleft32, , __VA_ARGS__) X(rotateleft64, , __VA_ARGS__)                       \
    X(rotateright32, , __VA_ARGS__) X(rotateright64, , __VA_ARGS__) X(ia32_bzhi_si, TARGET("bmi2"), __VA_ARGS__) \
    X(ia32_bzhi_di, TARGET("bmi2"), __VA_ARGS__) X(ia32_kortestzdi, TARGET("avx512bw"), __VA_ARGS__)

#define DEFINE(t, type, group) ONES(ONE, t, type) TWOS(TWO, t, type)
BC_TYPES(DEFINE)

#define ROW(name, features, t, type, group) { #name, #t, name##_##t, group },
#define ROWS(t, type, group) ONES(ROW, t, type, group) TWOS(ROW, t, type, group)
const BcCase bc_cases[] = { BC_TYPES(ROWS) { 0, 0, 0, 0 } };

#define FIELD(name, features, f) sum = sum * 31 + (long long)__builtin_##name(p->f);
#define FIELDS(name, features, f) sum = sum * 37 + (long long)__builtin_##name(p->f, p->a);
TARGET("bmi,bmi2,avx512bw")
long long bc_fields(const BcFields* p)
{
    unsigned long long sum = 0;
    ONES(FIELD, a) ONES(FIELD, b) ONES(FIELD, c) ONES(FIELD, d) ONES(FIELD, e)
    TWOS(FIELDS, a) TWOS(FIELDS, b) TWOS(FIELDS, c) TWOS(FIELDS, d) TWOS(FIELDS, e)
    return (long long)sum;
}

// __builtin_expect is a long: in what it takes, in what is computed with it, and as a condition.
int bc_expect(int i, unsigned u, double d, __int128 x, long* out)
{
    int n = 0;
    out[0] = __builtin_expect(u, 1) - 5;
    out[1] = __builtin_expect(i < 3, 1) << 40;
    out[2] = __builtin_expect(i, 0) == 0xffffffffu;
    out[3] = (long)(__builtin_expect(d, 1) / 2 * 4.0);
    out[4] = __builtin_expect(!i, 0) - __builtin_expect(u > 7u && i != 2, 1) * 0x100000000;
    while (__builtin_expect(d, 0) && n < 9)
    {
        d -= 1;
        n += 1;
    }
    n += __builtin_expect(x, 0) ? 100 : 200;
    if (__builtin_expect(x == 0, 0))
    {
        n += 1000;
    }
    return !__builtin_expect(d, 0) ? n : -n;
}

// The count of a vector's shift is an int.
long long bc_shifts(const L2* v, long far, double two)
{
    return (long long)((unsigned long long)__builtin_ia32_psllqi128(*v, far)[1] ^ (unsigned long long)__builtin_ia32_psrlqi128(*v, two)[0]);
}

// A builtin deep in an expression, where the registers it names are in use.
TARGET("bmi2,avx512bw")
long long bc_deep(long a, long b, double d, const B16* v)
{
    return a + (b * 3 - (a ^ (b + (a * 5 - (b ^ (a + (b - (a * 7 ^ (__builtin_rotateleft32(d, a) + (__builtin_ia32_bzhi_di(b, d) - (b ^ (__builtin_ia32_pmovmskb128(*v) +
           (a ^ (__builtin_ia32_pmovmskb128(v[1]) + (__builtin_ia32_kortestzdi(d, a) + (b * (__builtin_popcountll(d) + __builtin_ctz(b | 16) * a)))))))))))))))));
}
