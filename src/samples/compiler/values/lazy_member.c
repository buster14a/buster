// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lazy per-struct member indexing & small-struct bypass (#5487):
// Exercises <=4-field structs (bypassing eng->members), >4-field structs (lazily indexed into eng->members
// with 8-wide prefetch on first member_l1 miss), forced 4,096-slot member_l1 evictions, designated
// initializers (wf_member_lookup_l2_fi), anonymous struct/union flattening, and __attribute__((packed))
// post-body member offset updates (wf_member_update_cold) with bitfields.

#include <stddef.h>
#include <stdint.h>

typedef struct LmSmall1
{
    int a;
} LmSmall1;

typedef struct LmSmall4
{
    int a;
    short b;
    char c;
    long d;
} LmSmall4;

typedef struct LmLarge5
{
    int f0;
    int f1;
    int f2;
    int f3;
    int f4;
} LmLarge5;

typedef struct LmLarge18
{
    int f0;
    int f1;
    int f2;
    int f3;
    int f4;
    int f5;
    int f6;
    int f7;
    int f8;
    int f9;
    int f10;
    int f11;
    int f12;
    int f13;
    int f14;
    int f15;
    int f16;
    long f17;
} LmLarge18;

typedef struct LmAnonSmall
{
    int head;
    union
    {
        int u_i;
        unsigned u_u;
    };
    short tail;
} LmAnonSmall;

typedef struct LmAnonLarge
{
    int a0;
    int a1;
    struct
    {
        int b0;
        int b1;
        int b2;
    };
    union
    {
        long c0;
        int c1;
    };
    int tail;
} LmAnonLarge;

typedef struct LmPackedSmall
{
    uint8_t a;
    uint32_t b;
    uint16_t c;
    uint32_t bf : 5;
} __attribute__((packed)) LmPackedSmall;

typedef struct LmPackedLarge
{
    uint8_t a;
    uint32_t b;
    uint8_t c;
    uint64_t d;
    uint16_t e;
    uint32_t bf0 : 7;
    uint32_t bf1 : 9;
    uint8_t tail;
} __attribute__((packed)) LmPackedLarge;

// Define 104 structs x 48 fields = 4,992 fields to guarantee eviction of the 4,096-slot member_l1 cache
// before the functions below access the target structs above.
#define LM_F8(p) int p##0; int p##1; int p##2; int p##3; int p##4; int p##5; int p##6; int p##7;
#define LM_FILLER(n) \
    struct LmFill_##n { LM_F8(a) LM_F8(b) LM_F8(c) LM_F8(d) LM_F8(e) LM_F8(f) }; \
    enum { LM_FSZ_##n = (int)sizeof(struct LmFill_##n) };
#define LM_FILLER4(k) LM_FILLER(k##_0) LM_FILLER(k##_1) LM_FILLER(k##_2) LM_FILLER(k##_3)
#define LM_FILLER16(k) LM_FILLER4(k##_a) LM_FILLER4(k##_b) LM_FILLER4(k##_c) LM_FILLER4(k##_d)

LM_FILLER16(g0)
LM_FILLER16(g1)
LM_FILLER16(g2)
LM_FILLER16(g3)
LM_FILLER16(g4)
LM_FILLER16(g5)
LM_FILLER4(g6)
LM_FILLER4(g7)

static const LmSmall4 lm_g_small4 = { .d = 1000L, .c = 7, .b = -12, .a = 33 };
static const LmLarge18 lm_g_large18 = {
    .f17 = 9000L,
    .f11 = 110,
    .f5 = 50,
    .f0 = 3,
    .f16 = 160,
};

long lm_check_small(int x)
{
    LmSmall1 s1 = { .a = x + 5 };
    LmSmall4 s4 = { .d = (long)x * 10L, .b = (short)(x - 3), .c = (char)(x & 31), .a = x + 1 };
    LmAnonSmall an = { .head = x, .u_i = x * 7, .tail = (short)(x + 2) };
    return (long)s1.a + s4.a + s4.b + s4.c + s4.d + lm_g_small4.a + lm_g_small4.b + lm_g_small4.c + lm_g_small4.d +
           an.head + an.u_i + an.tail;
}

long lm_check_large(int x)
{
    LmLarge5 l5 = { .f4 = x + 40, .f2 = x + 20, .f0 = x, .f3 = x + 30, .f1 = x + 10 };
    LmLarge18 l18 = {
        .f0 = x, .f1 = x + 1, .f2 = x + 2, .f3 = x + 3, .f4 = x + 4, .f5 = x + 5,
        .f6 = x + 6, .f7 = x + 7, .f8 = x + 8, .f9 = x + 9, .f10 = x + 10, .f11 = x + 11,
        .f12 = x + 12, .f13 = x + 13, .f14 = x + 14, .f15 = x + 15, .f16 = x + 16, .f17 = (long)x * 100L,
    };
    LmAnonLarge al = { .a0 = x, .a1 = x + 1, .b0 = x + 2, .b1 = x + 3, .b2 = x + 4, .c0 = (long)x * 11L, .tail = x + 9 };
    return (long)l5.f0 + l5.f1 + l5.f2 + l5.f3 + l5.f4 +
           l18.f0 + l18.f5 + l18.f11 + l18.f16 + l18.f17 +
           lm_g_large18.f0 + lm_g_large18.f5 + lm_g_large18.f11 + lm_g_large18.f16 + lm_g_large18.f17 +
           al.a0 + al.a1 + al.b0 + al.b1 + al.b2 + al.c0 + al.tail;
}

unsigned long lm_check_packed(int x)
{
    LmPackedSmall ps = { .a = (uint8_t)x, .b = (uint32_t)(x * 13), .c = (uint16_t)(x + 9), .bf = (uint32_t)(x & 31) };
    LmPackedLarge pl = {
        .a = (uint8_t)(x + 1),
        .b = (uint32_t)(x * 17),
        .c = (uint8_t)(x + 2),
        .d = (uint64_t)(unsigned)(x + 100) * 1000ULL,
        .e = (uint16_t)(x + 3),
        .bf0 = (uint32_t)(x & 127),
        .bf1 = (uint32_t)((x * 5) & 511),
        .tail = (uint8_t)(x + 4),
    };
    const unsigned long offs =
        (unsigned long)offsetof(LmPackedSmall, b) * 1000000UL +
        (unsigned long)offsetof(LmPackedSmall, c) * 10000UL +
        (unsigned long)offsetof(LmPackedLarge, d) * 100UL +
        (unsigned long)offsetof(LmPackedLarge, tail) +
        (unsigned long)sizeof(LmPackedSmall) * 100000000UL +
        (unsigned long)sizeof(LmPackedLarge) * 10000000000UL;
    return offs + ps.a + ps.b + ps.c + ps.bf + pl.a + pl.b + pl.c + (unsigned long)pl.d + pl.e + pl.bf0 + pl.bf1 + pl.tail;
}

// Second wave of filler structs to force eviction AFTER LmSmall4 / LmLarge18 were indexed into eng->members.
LM_FILLER16(h0)
LM_FILLER16(h1)
LM_FILLER16(h2)
LM_FILLER16(h3)
LM_FILLER16(h4)
LM_FILLER16(h5)

long lm_check_after_evict(const LmSmall4* ps, const LmLarge18* pl)
{
    return (long)ps->a + ps->b + ps->c + ps->d + pl->f0 + pl->f7 + pl->f14 + pl->f17;
}

// Follow a stack member, a pointer to it and a pointer loaded from another field. The latter must drop
// the enclosing displacement. Use a narrow sum, a wide sum with an int literal and a pointer comparison.
typedef struct LmPair
{
    int lead;
    LmSmall4 inner;
    const LmSmall4* next;
} LmPair;

unsigned long lm_check_chain(const LmSmall4* p, const LmSmall4* other, unsigned adjust)
{
    LmPair pair = { -9, { 17, -31, 5, 0x100000013L }, p };
    const LmPair* q = &pair;
    const unsigned narrow = (unsigned)(pair.inner.b + q->inner.c + q->next->b) + adjust;
    const long wide = q->next->d + pair.inner.d + 7;
    return (unsigned long)wide ^ ((unsigned long)narrow << 32) ^ (q->next == other);
}
