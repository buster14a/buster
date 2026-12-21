// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5287: aggregate copies of 9..64 bytes are 8-byte moves through r11, a remainder that is not 4
// bytes moving as an 8-byte move that ends at the size and overlaps the one before it; aggregate zeroing of 16..511
// bytes is xorps xmm15 plus a movups store per 16 bytes, ending with an overlapping store. The cases cover every size
// class around those bounds (8, 12, 16, 17, 24, 31, 32, 40, 48, 56, 63, 64, 65, 72), each copy site (assignment
// through pointers and locals, a local's initializer, by-value arguments in registers and on the stack, returns,
// array elements, __int128 and long double), and the bytes just past each destination, which must keep their guard
// values.

#include <stdint.h>

#define AC_SIZES(X) X(8) X(12) X(16) X(17) X(24) X(31) X(32) X(40) X(48) X(56) X(63) X(64) X(65) X(72)

#define AC_TYPE(N)                 \
    typedef struct AcT##N          \
    {                              \
        unsigned char b[N];        \
    } AcT##N;
AC_SIZES(AC_TYPE)

typedef struct AcGuarded72
{
    unsigned char lead[8];
    unsigned char body[72];
    unsigned char tail[8];
} AcGuarded72;

static uint64_t ac_hash(const void* p, uint32_t n, uint64_t h)
{
    const unsigned char* c = (const unsigned char*)p;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        h = (h ^ c[i]) * 1099511628211ULL;
    }
    return h;
}

static void ac_fill(void* p, uint32_t n, unsigned seed)
{
    unsigned char* c = (unsigned char*)p;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        c[i] = (unsigned char)(seed + i * 37u);
    }
}

// Copies through pointers, into a local, from a local's initializer, and between array elements.
#define AC_COPY_FN(N)                                                        \
    uint64_t ac_copy_##N(unsigned seed)                                      \
    {                                                                        \
        union                                                                \
        {                                                                    \
            AcGuarded72 g;                                                   \
            AcT##N t;                                                        \
        } dst;                                                               \
        AcT##N src;                                                          \
        AcT##N arr[4];                                                       \
        ac_fill(&dst, sizeof(dst), 0xA5u);                                   \
        ac_fill(&src, N, seed);                                              \
        ac_fill(arr, sizeof(arr), seed ^ 0x5Au);                             \
        AcT##N* const dp = (AcT##N*)dst.g.body;                              \
        *dp = src;                                                           \
        AcT##N loc = *dp;                                                    \
        loc.b[N - 1] ^= 0x33u;                                               \
        arr[1] = loc;                                                        \
        arr[3] = arr[1];                                                     \
        arr[0] = arr[3];                                                     \
        arr[2] = arr[2];                                                     \
        uint64_t h = ac_hash(&dst, sizeof(dst), 1469598103934665603ULL);     \
        h = ac_hash(&loc, N, h);                                             \
        return ac_hash(arr, sizeof(arr), h);                                 \
    }
AC_SIZES(AC_COPY_FN)

// By-value arguments: six in registers or memory by size, the rest on the stack, then a return.
#define AC_ARG_FN(N)                                                                                     \
    AcT##N ac_args_##N(AcT##N a, AcT##N b, AcT##N c, AcT##N d, AcT##N e, AcT##N f, AcT##N g, AcT##N h) \
    {                                                                                                    \
        AcT##N r = h;                                                                                    \
        for (uint32_t i = 0u; i < N; i += 1u)                                                            \
        {                                                                                                \
            r.b[i] = (unsigned char)(r.b[i] + a.b[i] * 3u + b.b[i] * 5u + c.b[i] * 7u + d.b[i] * 11u +   \
                                     e.b[i] * 13u + f.b[i] * 17u + g.b[i] * 19u);                        \
        }                                                                                                \
        return r;                                                                                        \
    }                                                                                                    \
    uint64_t ac_call_##N(unsigned seed)                                                                  \
    {                                                                                                    \
        AcT##N v[8];                                                                                     \
        for (uint32_t i = 0u; i < 8u; i += 1u)                                                           \
        {                                                                                                \
            ac_fill(&v[i], N, seed + i * 29u);                                                           \
        }                                                                                                \
        AcT##N r = ac_args_##N(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);                          \
        AcT##N s;                                                                                        \
        s = ac_args_##N(r, v[7], r, v[6], r, v[5], r, v[4]);                                             \
        return ac_hash(&s, N, ac_hash(&r, N, 1469598103934665603ULL));                                   \
    }
AC_SIZES(AC_ARG_FN)

// Zero initializers on a dirty stack, with live values around them.
#define AC_ZERO_FN(N)                                                 \
    uint64_t ac_zero_##N(unsigned seed)                               \
    {                                                                 \
        volatile uint64_t before = seed * 3u;                         \
        AcT##N z = { 0 };                                             \
        volatile uint64_t mid = seed * 5u;                            \
        AcT##N w = { };                                               \
        volatile uint64_t after = seed * 7u;                          \
        uint64_t h = ac_hash(&z, N, before);                          \
        h = ac_hash(&w, N, h ^ mid);                                  \
        return h ^ after ^ (AcT##N){ { 0 } }.b[N - 1];                \
    }
AC_SIZES(AC_ZERO_FN)

// Zero initializers from 8 to 520 bytes (504 the last movups zeroing, 512 the first rep stosq), each tested for
// nonzero bytes inside and for the guard words on both sides.
#define AC_ZERO_BIG(K)                                                          \
    typedef struct AcZ##K                                                       \
    {                                                                           \
        uint64_t w[K];                                                          \
    } AcZ##K;                                                                   \
    static uint64_t ac_zero_big_##K(void)                                       \
    {                                                                           \
        struct                                                                  \
        {                                                                       \
            uint64_t lo;                                                        \
            AcZ##K z;                                                           \
            uint64_t hi;                                                        \
        } s;                                                                    \
        s.lo = 0x1111111111111111ULL;                                           \
        s.hi = 0x2222222222222222ULL;                                           \
        for (uint32_t i = 0u; i < K; i += 1u)                                   \
        {                                                                       \
            s.z.w[i] = ~0ULL;                                                   \
        }                                                                       \
        AcZ##K fresh = { { 0 } };                                               \
        s.z = fresh;                                                            \
        uint64_t bad = 0u;                                                      \
        for (uint32_t i = 0u; i < K; i += 1u)                                   \
        {                                                                       \
            bad |= s.z.w[i] | fresh.w[i];                                       \
        }                                                                       \
        return bad ^ s.lo ^ s.hi;                                               \
    }

AC_ZERO_BIG(1)
AC_ZERO_BIG(2)
AC_ZERO_BIG(3)
AC_ZERO_BIG(4)
AC_ZERO_BIG(5)
AC_ZERO_BIG(6)
AC_ZERO_BIG(7)
AC_ZERO_BIG(8)
AC_ZERO_BIG(9)
AC_ZERO_BIG(15)
AC_ZERO_BIG(16)
AC_ZERO_BIG(17)
AC_ZERO_BIG(31)
AC_ZERO_BIG(32)
AC_ZERO_BIG(33)
AC_ZERO_BIG(62)
AC_ZERO_BIG(63)
AC_ZERO_BIG(64)
AC_ZERO_BIG(65)

uint64_t ac_zero_big(void)
{
    return ac_zero_big_1() ^ ac_zero_big_2() ^ ac_zero_big_3() ^ ac_zero_big_4() ^ ac_zero_big_5() ^ ac_zero_big_6() ^
           ac_zero_big_7() ^ ac_zero_big_8() ^ ac_zero_big_9() ^ ac_zero_big_15() ^ ac_zero_big_16() ^
           ac_zero_big_17() ^ ac_zero_big_31() ^ ac_zero_big_32() ^ ac_zero_big_33() ^ ac_zero_big_62() ^
           ac_zero_big_63() ^ ac_zero_big_64() ^ ac_zero_big_65();
}

// 16-byte scalars: __int128 and long double copies (assignment, initializer, argument, return).
__int128 ac_i128(__int128* p, __int128 q)
{
    __int128 a = *p;
    __int128 b;
    b = a;
    *p = q;
    return b + q;
}

long double ac_ldouble(long double* p, long double q)
{
    long double a = *p;
    long double b;
    b = a;
    *p = q;
    return b * 2.0L + q;
}
