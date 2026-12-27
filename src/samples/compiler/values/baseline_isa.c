// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What baseline x86-64 has no instruction for (#5981): 32-bit lane multiplication (pmulld is SSE4.1), 64-bit lane
// equality (pcmpeqq, SSE4.1) and order (pcmpgtq, SSE4.2), population counts (popcnt), and floor and ceil (roundsd, SSE4.1). The harness runs every pair of
// its edge values through each operator at 8, 16, 32 and 64 bytes; the counts are also taken with every register of the
// expression stack live, as operands of an index, an assignment through a pointer and a call, and beside an assignment's
// value, which its operator keeps in r11 when the pointer it stores through has no register of its own.
typedef unsigned long long U64;
typedef long long S64;

#define DEFINE_COMPARE(NAME, T, LANES, BYTES)                                 \
    typedef T NAME##_v __attribute__((vector_size(BYTES)));                   \
    typedef S64 NAME##_r __attribute__((vector_size(BYTES)));                 \
    void NAME(const T* a, const T* b, S64* o)                                 \
    {                                                                         \
        union { NAME##_v v; T e[LANES]; } x, y;                               \
        union { NAME##_r v; S64 e[LANES]; } r[6];                             \
        for (int i = 0; i < (LANES); i++)                                     \
        {                                                                     \
            x.e[i] = a[i];                                                    \
            y.e[i] = b[i];                                                    \
        }                                                                     \
        r[0].v = x.v == y.v;                                                  \
        r[1].v = x.v != y.v;                                                  \
        r[2].v = x.v < y.v;                                                   \
        r[3].v = x.v <= y.v;                                                  \
        r[4].v = x.v > y.v;                                                   \
        r[5].v = x.v >= y.v;                                                  \
        for (int i = 0; i < 6 * (LANES); i++)                                 \
        {                                                                     \
            o[i] = r[i / (LANES)].e[i % (LANES)];                             \
        }                                                                     \
    }

DEFINE_COMPARE(cmp_s1, S64, 1, 8)
DEFINE_COMPARE(cmp_s2, S64, 2, 16)
DEFINE_COMPARE(cmp_s4, S64, 4, 32)
DEFINE_COMPARE(cmp_s8, S64, 8, 64)
DEFINE_COMPARE(cmp_u1, U64, 1, 8)
DEFINE_COMPARE(cmp_u2, U64, 2, 16)
DEFINE_COMPARE(cmp_u4, U64, 4, 32)
DEFINE_COMPARE(cmp_u8, U64, 8, 64)

#define DEFINE_MUL(NAME, LANES, BYTES)                                        \
    typedef unsigned NAME##_v __attribute__((vector_size(BYTES)));            \
    void NAME(const unsigned* a, const unsigned* b, unsigned* o)              \
    {                                                                         \
        union { NAME##_v v; unsigned e[LANES]; } x, y, r;                     \
        for (int i = 0; i < (LANES); i++)                                     \
        {                                                                     \
            x.e[i] = a[i];                                                    \
            y.e[i] = b[i];                                                    \
        }                                                                     \
        r.v = x.v * y.v;                                                      \
        for (int i = 0; i < (LANES); i++)                                     \
        {                                                                     \
            o[i] = r.e[i];                                                    \
        }                                                                     \
    }

DEFINE_MUL(mul_u1, 1, 4)
DEFINE_MUL(mul_u2, 2, 8)
DEFINE_MUL(mul_u4, 4, 16)
DEFINE_MUL(mul_u8, 8, 32)
DEFINE_MUL(mul_u16, 16, 64)

int count32(unsigned x) { return __builtin_popcount(x); }
int count64(unsigned long x) { return __builtin_popcountl(x); }
int count64ll(U64 x) { return __builtin_popcountll(x); }

// Each level's left operand is a computed value that stays in its register while the right one is evaluated.
U64 count_deep(U64 a, U64 b, U64 c)
{
    return (a | 1) * ((b | 2) + ((c | 3) ^ ((a | 4) * ((b | 5) + ((c | 6) ^ ((a | 7) * ((b | 8) + ((c | 9) ^
           (U64)__builtin_popcountll(a ^ b))))))))) + (U64)__builtin_popcount((unsigned)c);
}

static int add3(int a, int b, int c) { return a * 10000 + b * 100 + c; }

int count_places(U64 a, U64 b, int* out)
{
    int t[65];
    for (int i = 0; i < 65; i++)
    {
        t[i] = i * 3;
    }
    int* p = out;
    *p = __builtin_popcountll(a);
    p[1] = t[__builtin_popcountll(b)];
    t[__builtin_popcountll(a)] += __builtin_popcount((unsigned)b);
    p[2] = t[__builtin_popcountll(a)];
    p[3] = __builtin_popcountll(a) > __builtin_popcountll(b) ? __builtin_popcountll(a & b) : __builtin_popcountll(a | b);
    p[4] = __builtin_popcountll((U64)__builtin_popcountll(a) * b);
    return add3(__builtin_popcountll(a), __builtin_popcountll(b), __builtin_popcount((unsigned)(a >> 7)));
}

U64 count_assign(U64 a, U64 b, U64 c, U64 d, int e, U64* p)
{
    const U64 x = a ^ d;
    const U64 y = (p[0] = 7u) ^ ((U64)__builtin_popcountll(b) | 3);
    return x + y + c + (U64)e + p[0];
}

double floor_of(double x) { return __builtin_floor(x); }
double ceil_of(double x) { return __builtin_ceil(x); }
double rounded_apart(double x, float y) { return __builtin_floor(x) - (x + __builtin_ceil(y) * __builtin_floor(x * 0.5)); }
