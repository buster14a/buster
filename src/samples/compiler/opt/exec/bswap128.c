// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Strict-optimized lowering and two-way GCC ABI pairings for __builtin_bswap128 (#6758). Compiled once with -DCALLEE
// and once with -DCALLER by buster-cc, buster-opt (-O1/-O2/-O3 --opt-strict --opt-verify -march=x86-64) and gcc
// (-O0/-O2 -march=x86-64); every caller/callee pairing must exit 0.

#include <limits.h>
#include <stdint.h>

typedef unsigned __int128 u128;
typedef __int128 i128;

#define MK128(hi, lo) (((u128)(uint64_t)(hi) << 64) | (u128)(uint64_t)(lo))

struct PairU128
{
    int tag;
    u128 v;
};

struct __attribute__((packed)) PackedU128
{
    char pad;
    u128 v;
};

u128 bswap128_reg1(u128 a);
u128 bswap128_many(u128 a, u128 b, u128 c, u128 d, u128 e);
u128 bswap128_mixed(int i, u128 a, double d, u128 b, long l, u128 c, u128 stack_u);
u128 bswap128_struct(struct PairU128 s);
u128 bswap128_mem(const u128* p, const struct PackedU128* pk, volatile u128* vp, int* side);
u128 bswap128_convs(signed char sc, unsigned short ush, int si, unsigned long ul, long double ld);
u128 bswap128_static_const(void);
int bswap128_eval_once(int* cnt);

#ifdef CALLEE

static u128 ref_swap128(u128 x)
{
    uint64_t lo = (uint64_t)x;
    uint64_t hi = (uint64_t)(x >> 64);
    return ((u128)__builtin_bswap64(lo) << 64) | (u128)__builtin_bswap64(hi);
}

static u128 callee_table[2] = {
    MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL),
    MK128(0xfedcba9876543210ULL, 0x0011223344556677ULL),
};

__attribute__((noinline))
static const u128* get_slot(int* cnt)
{
    *cnt += 1;
    return &callee_table[1];
}

u128 bswap128_reg1(u128 a)
{
    return __builtin_bswap128(a);
}

u128 bswap128_many(u128 a, u128 b, u128 c, u128 d, u128 e)
{
    return __builtin_bswap128(a) ^ __builtin_bswap128(b) ^ __builtin_bswap128(c) ^ __builtin_bswap128(d) ^ __builtin_bswap128(e);
}

u128 bswap128_mixed(int i, u128 a, double d, u128 b, long l, u128 c, u128 stack_u)
{
    return __builtin_bswap128(a) + __builtin_bswap128(b) + __builtin_bswap128(c) + __builtin_bswap128(stack_u) +
           __builtin_bswap128(i) + __builtin_bswap128(d) + __builtin_bswap128(l);
}

u128 bswap128_struct(struct PairU128 s)
{
    return __builtin_bswap128(s.v) ^ __builtin_bswap128(s.tag);
}

u128 bswap128_mem(const u128* p, const struct PackedU128* pk, volatile u128* vp, int* side)
{
    (void)__builtin_bswap128(*vp);
    u128 a = __builtin_bswap128(*get_slot(side));
    u128 b = __builtin_bswap128(*p);
    u128 c = __builtin_bswap128(pk->v);
    u128 d = __builtin_bswap128(*vp);
    return a ^ b ^ c ^ d;
}

u128 bswap128_convs(signed char sc, unsigned short ush, int si, unsigned long ul, long double ld)
{
    return __builtin_bswap128(sc) ^ __builtin_bswap128(ush) ^ __builtin_bswap128(si) ^ __builtin_bswap128(ul) ^ __builtin_bswap128(ld);
}

u128 bswap128_static_const(void)
{
    static const u128 s = __builtin_bswap128(MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL));
    return s;
}

int bswap128_eval_once(int* cnt)
{
    u128 r = __builtin_bswap128(*get_slot(cnt));
    return r == ref_swap128(callee_table[1]) ? 1 : 0;
}

#endif

#ifdef CALLER

static u128 ref_swap(u128 x)
{
    uint64_t lo = (uint64_t)x;
    uint64_t hi = (uint64_t)(x >> 64);
    return ((u128)__builtin_bswap64(lo) << 64) | (u128)__builtin_bswap64(hi);
}

static const u128 g_file_const = __builtin_bswap128(MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL));

int main(void)
{
    const u128 x1 = MK128(0x0102030405060708ULL, 0x090a0b0c0d0e0f10ULL);
    const u128 x2 = MK128(0x1112131415161718ULL, 0x191a1b1c1d1e1f20ULL);
    const u128 x3 = MK128(0x2122232425262728ULL, 0x292a2b2c2d2e2f30ULL);
    const u128 x4 = MK128(0x3132333435363738ULL, 0x393a3b3c3d3e3f40ULL);
    const u128 x5 = MK128(0x4142434445464748ULL, 0x494a4b4c4d4e4f50ULL);
    const u128 expect_x1 = MK128(0x100f0e0d0c0b0a09ULL, 0x0807060504030201ULL);

    if (sizeof(__builtin_bswap128(x1)) != 16u || _Alignof(__typeof__(__builtin_bswap128(x1))) != 16u)
    {
        return 1;
    }
    if (_Generic(__builtin_bswap128((signed char)-1), u128: 1, default: 0) != 1)
    {
        return 2;
    }
    if (g_file_const != expect_x1 || bswap128_static_const() != expect_x1)
    {
        return 3;
    }
    if (bswap128_reg1(x1) != expect_x1 || bswap128_reg1(__builtin_bswap128(x1)) != x1)
    {
        return 4;
    }
    for (int i = 0; i < 16; i += 1)
    {
        u128 v = (u128)(unsigned)(0x20 + i) << (i * 8);
        if (bswap128_reg1(v) != ref_swap(v))
        {
            return 5;
        }
    }
    if (bswap128_many(x1, x2, x3, x4, x5) != (ref_swap(x1) ^ ref_swap(x2) ^ ref_swap(x3) ^ ref_swap(x4) ^ ref_swap(x5)))
    {
        return 6;
    }
    if (bswap128_mixed(-7, x1, 42.5, x2, -11L, x3, x4) !=
        (ref_swap(x1) + ref_swap(x2) + ref_swap(x3) + ref_swap(x4) + ref_swap((u128)(i128)-7) + ref_swap((u128)42u) + ref_swap((u128)(i128)-11L)))
    {
        return 7;
    }
    struct PairU128 pr = { -5, x5 };
    if (bswap128_struct(pr) != (ref_swap(x5) ^ ref_swap((u128)(i128)-5)))
    {
        return 8;
    }
    struct PackedU128 pk = { 0x33, x2 };
    volatile u128 vu = x3;
    int side = 0;
    const u128 slot1 = MK128(0xfedcba9876543210ULL, 0x0011223344556677ULL);
    if (bswap128_mem(&x4, &pk, &vu, &side) != (ref_swap(slot1) ^ ref_swap(x4) ^ ref_swap(x2) ^ ref_swap(x3)) || side != 1)
    {
        return 9;
    }
    if (bswap128_convs(-2, 0x8001u, INT_MIN, 0x0123456789abcdefUL, 0x1.23456789abcdef01p+100L) !=
        (ref_swap((u128)(i128)-2) ^ ref_swap((u128)0x8001u) ^ ref_swap((u128)(i128)INT_MIN) ^
         ref_swap((u128)0x0123456789abcdefUL) ^ ref_swap((u128)0x1.23456789abcdef01p+100L)))
    {
        return 10;
    }
    int cnt = 0;
    if (!bswap128_eval_once(&cnt) || cnt != 1)
    {
        return 11;
    }
    if (__builtin_bswap16(0x1234u) != 0x3412u || __builtin_bswap32(0x12345678u) != 0x78563412u ||
        __builtin_bswap64(0x0123456789abcdefULL) != 0xefcdab8967452301ULL)
    {
        return 12;
    }
    return 0;
}

#endif
