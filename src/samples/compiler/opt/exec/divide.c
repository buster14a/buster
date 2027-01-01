// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #7019. Divisions by constants. Compile the functions with buster-opt and their caller with clang, which divides by the
// same numbers without knowing them. No function but the two at the end may have a divide instruction.

// Powers of two, divisors whose multiplier has one bit more than the dividend, even ones of those, the numbers beside
// powers of two, and the largest.
#define BUSTER_U32(X) X(2u) X(3u) X(7u) X(10u) X(14u) X(16u) X(28u) X(641u) X(1000u) X(65535u) X(65537u) X(0x7fffffffu) X(0x80000000u) X(0x80000001u) X(0xfffffffeu) X(0xffffffffu)
#define BUSTER_S32(X) X(2) X(-2) X(3) X(-3) X(7) X(10) X(-10) X(16) X(-16) X(125) X(997) X(65537) X(0x40000000) X(0x7ffffffe) X(0x7fffffff) X(-0x7fffffff) X((-0x7fffffff - 1))
#define BUSTER_U64(X) X(2ul) X(3ul) X(7ul) X(10ul) X(14ul) X(28ul) X(64ul) X(641ul) X(1000000007ul) X(0xfffffffful) X(0x100000000ul) X(0x100000001ul) X(0x7ffffffffffffffful) \
    X(0x8000000000000000ul) X(0x8000000000000001ul) X(14428929786860574007ul) X(0xfffffffffffffffeul) X(0xfffffffffffffffful)
#define BUSTER_S64(X) X(2l) X(-2l) X(3l) X(-3l) X(7l) X(10l) X(-10l) X(64l) X(-64l) X(997l) X(1000000007l) X(0xffffffffl) X(0x4000000000000000l) X(0x7fffffffffffffffl) \
    X(-0x7fffffffffffffffl) X((-0x7fffffffffffffffl - 1))

typedef unsigned u32;
typedef int s32;
typedef unsigned long u64;
typedef long s64;
typedef struct Three Three;
struct Three
{
    long a[3];
};
typedef struct Large Large;
struct Large
{
    char a[40];
};

#ifndef CALLER

// The last argument says which of the divisors it is.
#define BUSTER_EACH(d)                \
    if (which == at)                  \
    {                                 \
        out[0] = x / d;               \
        out[1] = x % d;               \
        out[2] = x % d == 0;          \
        out[3] = x % d != 0 ? 7 : 9;  \
    }                                 \
    at += 1;
#define BUSTER_ALL(type, LIST)                         \
    void type##_all(type x, type* out, unsigned which) \
    {                                                  \
        unsigned at = 0;                               \
        LIST(BUSTER_EACH)                              \
    }
BUSTER_ALL(u32, BUSTER_U32)
BUSTER_ALL(s32, BUSTER_S32)
BUSTER_ALL(u64, BUSTER_U64)
BUSTER_ALL(s64, BUSTER_S64)

// Dividends of which the row that makes them says how large they can be.
s64 narrow(u64 x)
{
    const unsigned char byte = (unsigned char)x;
    const signed char sbyte = (signed char)x;
    const unsigned short half = (unsigned short)x;
    return byte % 10 + 3l * (sbyte / 7) + 5l * (half / 1000) + 7l * (s64)((x >> 40) / 365) + 11l * ((s32)(x & 0x7fffffff) % 15000) + 13l * ((s64)(s32)x / 60) +
           17l * (s64)((u64)(u32)x % 86400) + 19l * ((s32)((u32)x >> 1) / 8);
}

// The quotient that a remainder needs too, over a loop, a store that could be anywhere and a new value of the dividend.
u32 digits(u64 x, char* out)
{
    u32 n = 0;
    do
    {
        out[n] = (char)('0' + x % 10);
        x /= 10;
        n += 1;
    } while (x != 0);
    return n;
}

s64 changed(s32 x)
{
    const s32 q = x / 12;
    x += 5;
    return q * 31l + x % 12;
}

s64 before(const Three* p, const Three* q)
{
    return p - q;
}

s64 behind(const Large* p, const Large* q)
{
    return q - p;
}

// Only inlining makes the divisor a constant.
static inline u32 wrapped(u32 x, u32 by)
{
    return x % by;
}

u32 ring(u32 x)
{
    return wrapped(x + 1, 48) + wrapped(x, 1);
}

// The values that a block hands on are numbered anew with the rows.
u64 joined(u64 x, int n)
{
    u64 a = x / 9;
    u64 b = x;
    for (int i = 0; i < n; i += 1)
    {
        const u64 was = a;
        a = i % 3 == 0 ? b / 5 : b % 11 + a;
        b = was + (u64)(i / 2);
    }
    return a * 3 + b;
}

// These still trap, or would.
s32 minus_one(s32 x)
{
    return x / -1;
}

u32 zero(u32 x)
{
    return x / (x - x);
}

#else

#include <stdio.h>

void u32_all(u32 x, u32* out, unsigned which);
void s32_all(s32 x, s32* out, unsigned which);
void u64_all(u64 x, u64* out, unsigned which);
void s64_all(s64 x, s64* out, unsigned which);
s64 narrow(u64 x);
u32 digits(u64 x, char* out);
s64 changed(s32 x);
s64 before(const Three* p, const Three* q);
s64 behind(const Large* p, const Large* q);
u32 ring(u32 x);
u64 joined(u64 x, int n);
s32 minus_one(s32 x);

static unsigned failures;

static void check(const char* what, u64 x, u64 d, u64 got, u64 want)
{
    if (got != want)
    {
        failures += 1;
        if (failures < 20)
        {
            printf("%s of %#lx and %#lx: %#lx for %#lx\n", what, x, d, got, want);
        }
    }
}

#define BUSTER_LISTED(d) d,
#define BUSTER_TRY(type, LIST)                                                                                                 \
    static void type##_try(u64 bits)                                                                                           \
    {                                                                                                                          \
        static const volatile type by[] = { LIST(BUSTER_LISTED) };                                                             \
        for (unsigned i = 0; i < sizeof(by) / sizeof(by[0]); i += 1)                                                           \
        {                                                                                                                      \
            const type d = by[i];                                                                                              \
            /* and beside a multiple of the divisor */                                                                         \
            for (int k = -2; k < 3; k += 1)                                                                                    \
            {                                                                                                                  \
                const type x = k == -2 ? (type)bits : (type)((u64)(type)((type)bits / d) * (u64)d + (u64)(s64)k);              \
                type out[4] = { 0 };                                                                                           \
                type##_all(x, out, i);                                                                                         \
                check(#type " quotient", (u64)x, (u64)d, (u64)out[0], (u64)(type)(x / d));                                     \
                check(#type " remainder", (u64)x, (u64)d, (u64)out[1], (u64)(type)(x % d));                                    \
                check(#type " test", (u64)x, (u64)d, (u64)out[2], x % d == 0);                                                 \
                check(#type " choice", (u64)x, (u64)d, (u64)out[3], x % d != 0 ? 7 : 9);                                       \
            }                                                                                                                  \
        }                                                                                                                      \
    }
BUSTER_TRY(u32, BUSTER_U32)
BUSTER_TRY(s32, BUSTER_S32)
BUSTER_TRY(u64, BUSTER_U64)
BUSTER_TRY(s64, BUSTER_S64)

static volatile u64 seven = 7, ten = 10, thousand = 1000, year = 365, part = 15000, minute = 60, day = 86400, eight = 8, twelve = 12, nine = 9, five = 5, eleven = 11;

static void others(u64 x)
{
    const s64 want = (unsigned char)x % (s64)ten + 3 * ((signed char)x / (s64)seven) + 5 * ((unsigned short)x / (s64)thousand) + 7 * (s64)((x >> 40) / year) +
                     11 * ((s64)(x & 0x7fffffff) % (s64)part) + 13 * ((s64)(s32)x / (s64)minute) + 17 * (s64)((u64)(u32)x % day) + 19 * ((s64)((u32)x >> 1) / (s64)eight);
    check("narrow", x, 0, (u64)narrow(x), (u64)want);
    char mine[24] = { 0 };
    char text[24] = { 0 };
    const u32 n = digits(x, mine);
    const int m = snprintf(text, sizeof(text), "%lu", x);
    u64 same = n == (u32)m;
    for (int i = 0; i < m && same; i += 1)
    {
        same = mine[i] == text[m - 1 - i];
    }
    check("digits", x, 10, same, 1);
    const s32 y = (s32)((u32)x >> 2);
    check("changed", (u64)y, 12, (u64)changed(y), (u64)(y / (s64)twelve * 31 + (y + 5) % (s64)twelve));
    check("ring", x, 48, ring((u32)x), ((u32)x + 1u) % 48u);
    check("minus_one", (u64)y, 1, (u64)minus_one(y), (u64)-y);
    // Elements of one array, in both orders.
    static const Three threes[1000];
    static const Large larges[1000];
    const s64 first = (s64)(x % 1000);
    const s64 second = (s64)(x / 1000 % 1000);
    check("before", x, sizeof(Three), (u64)before(threes + first, threes + second), (u64)(first - second));
    check("behind", x, sizeof(Large), (u64)behind(larges + first, larges + second), (u64)(second - first));
    u64 a = x / nine;
    u64 b = x;
    for (int i = 0; i < 7; i += 1)
    {
        const u64 was = a;
        a = i == 0 || i == 3 || i == 6 ? b / five : b % eleven + a;
        b = was + (u64)(i >> 1);
    }
    check("joined", x, 0, joined(x, 7), a * 3 + b);
}

int main(void)
{
    static const u64 edges[] = { 0, 1, 2, 0x7ffffffe, 0x7fffffff, 0x80000000, 0x80000001, 0xfffffffe, 0xffffffff, 0x100000000, 0x7ffffffffffffffe, 0x7fffffffffffffff, 0x8000000000000000,
                                 0x8000000000000001, 0xfffffffffffffffe, 0xffffffffffffffff };
    u64 state = 88172645463325252;
    for (unsigned i = 0; i < 20000; i += 1)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        const unsigned count = sizeof(edges) / sizeof(edges[0]);
        const u64 x = i < count ? edges[i] : state >> (i & 63);
        u32_try(x);
        s32_try(x);
        u64_try(x);
        s64_try(x);
        others(x);
    }
    return failures != 0;
}

#endif
