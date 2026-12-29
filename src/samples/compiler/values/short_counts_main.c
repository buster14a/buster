// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Driver harness for short_counts.c (#6917). All tested operands are nonzero after
// conversion to unsigned short; zero inputs are deliberately excluded.
#include <stdio.h>

struct ScBits
{
    unsigned w : 5;
    int s : 7;
    unsigned u : 9;
};

extern const unsigned char sc_type_witness[4];
extern const unsigned char sc_type_witness_ctz[4];
extern int sc_global_init_clzs;
extern int sc_global_init_ctzs;
extern int sc_leading(unsigned short x);
extern int sc_trailing(unsigned short x);
extern int sc_vol_clzs(volatile unsigned short* p);
extern int sc_vol_ctzs(volatile unsigned short* p);
extern int sc_vol_clzl(volatile unsigned long* p);
extern int sc_vol_ctzl(volatile unsigned long* p);
extern int sc_single_eval(void);
__extension__ typedef __int128 ScI128;
__extension__ typedef unsigned __int128 ScU128;

extern void sc_conversions(
    signed char sc,
    unsigned char uc,
    short sh,
    unsigned short us,
    int si,
    unsigned int ui,
    long sl,
    unsigned long ul,
    long long sll,
    unsigned long long ull,
    _Bool b,
    float f,
    double d,
    long double ld,
    ScI128 s128,
    ScU128 u128,
    struct ScBits bf,
    int* out_clz,
    int* out_ctz);
extern int sc_switch_and_deduce(unsigned short x);
extern unsigned int sc_crowd(unsigned int a, unsigned int b);
extern void sc_wider(unsigned int u32, unsigned long u64, unsigned long long ull, int* out);

static int ref_clz16(unsigned short x)
{
    int n = 0;
    unsigned short m = 0x8000u;
    while ((x & m) == 0u)
    {
        n += 1;
        m >>= 1;
    }
    return n;
}

static int ref_ctz16(unsigned short x)
{
    int n = 0;
    unsigned short m = 1u;
    while ((x & m) == 0u)
    {
        n += 1;
        m <<= 1;
    }
    return n;
}

int main(void)
{
    if (sc_type_witness[0] != 97 || sc_type_witness[1] != sizeof(int) || sc_type_witness[2] != 1 || sc_type_witness[3] != 98)
    {
        fprintf(stderr, "FAIL: clzs type witness %u,%u,%u,%u\n",
                sc_type_witness[0], sc_type_witness[1], sc_type_witness[2], sc_type_witness[3]);
        return 1;
    }
    if (sc_type_witness_ctz[0] != 97 || sc_type_witness_ctz[1] != sizeof(int) || sc_type_witness_ctz[2] != 1 || sc_type_witness_ctz[3] != 98)
    {
        fprintf(stderr, "FAIL: ctzs type witness %u,%u,%u,%u\n",
                sc_type_witness_ctz[0], sc_type_witness_ctz[1], sc_type_witness_ctz[2], sc_type_witness_ctz[3]);
        return 2;
    }
    if (sc_global_init_clzs != 13 || sc_global_init_ctzs != 7)
    {
        fprintf(stderr, "FAIL: global inits %d %d\n", sc_global_init_clzs, sc_global_init_ctzs);
        return 3;
    }

    // Exhaustive check over every single nonzero unsigned short [1..65535].
    for (unsigned int v = 1u; v <= 0xffffu; v += 1u)
    {
        const unsigned short x = (unsigned short)v;
        const int gl = sc_leading(x);
        const int gt = sc_trailing(x);
        const int el = ref_clz16(x);
        const int et = ref_ctz16(x);
        if (gl != el || gt != et)
        {
            fprintf(stderr, "FAIL: x=0x%04x clzs=%d (exp %d) ctzs=%d (exp %d)\n", v, gl, el, gt, et);
            return 4;
        }
    }

    const int se = sc_single_eval();
    if (se != 0)
    {
        fprintf(stderr, "FAIL: single_eval=%d\n", se);
        return 5;
    }

    volatile unsigned short vs = 0x0420u;
    volatile unsigned long vl = 0x00010004ul;
    if (sc_vol_clzs(&vs) != 5 || sc_vol_ctzs(&vs) != 5 || sc_vol_clzl(&vl) != 47 || sc_vol_ctzl(&vl) != 2)
    {
        fprintf(stderr, "FAIL: volatile loads\n");
        return 6;
    }

    int out_clz[18];
    int out_ctz[18];
    const struct ScBits bf = { 3u, -8, 0x104u };
    sc_conversions(
        (signed char)-128,
        (unsigned char)0x08u,
        (short)-32768,
        (unsigned short)0x1004u,
        -65532,
        0x00010004u,
        (long)0x00020020l,
        0x00040040ul,
        (long long)0x123456789abc0080ll,
        0x123456789abc0200ull,
        (_Bool)1,
        16.9f,
        513.75,
        2048.5L,
        ((ScI128)0x0001000000000000ll << 32) | 0x0018,
        ((ScU128)1u << 96) | 0x4004u,
        bf,
        out_clz,
        out_ctz);

    // Expected 16-bit values after C assignment conversion to unsigned short:
    //  0: (signed char)-128 -> 0xff80 (clz=0, ctz=7)
    //  1: (unsigned char)0x08 -> 0x0008 (clz=12, ctz=3)
    //  2: (short)-32768 -> 0x8000 (clz=0, ctz=15)
    //  3: 0x1004 (clz=3, ctz=2)
    //  4: -65532 -> 0x0004 (clz=13, ctz=2)
    //  5: 0x00010004u -> 0x0004 (clz=13, ctz=2)
    //  6: 0x00020020l -> 0x0020 (clz=10, ctz=5)
    //  7: 0x00040040ul -> 0x0040 (clz=9, ctz=6)
    //  8: ...0080ll -> 0x0080 (clz=8, ctz=7)
    //  9: ...0200ull -> 0x0200 (clz=6, ctz=9)
    // 10: (_Bool)1 -> 0x0001 (clz=15, ctz=0)
    // 11: 16.9f -> 16 = 0x0010 (clz=11, ctz=4)
    // 12: 513.75 -> 513 = 0x0201 (clz=6, ctz=0)
    // 13: 2048.5L -> 2048 = 0x0800 (clz=4, ctz=11)
    // 14: i128 -> 0x0018 (clz=11, ctz=3)
    // 15: u128 -> 0x4004 (clz=1, ctz=2)
    // 16: bf.s (-8) -> 0xfff8 (clz=0, ctz=3)
    // 17: bf.u (0x104) -> 0x0104 (clz=7, ctz=2)
    const unsigned short conv_vals[18] = {
        0xff80u, 0x0008u, 0x8000u, 0x1004u, 0x0004u, 0x0004u, 0x0020u, 0x0040u, 0x0080u,
        0x0200u, 0x0001u, 0x0010u, 0x0201u, 0x0800u, 0x0018u, 0x4004u, 0xfff8u, 0x0104u,
    };
    for (int k = 0; k < 18; k += 1)
    {
        const int el = ref_clz16(conv_vals[k]);
        const int et = ref_ctz16(conv_vals[k]);
        if (out_clz[k] != el || out_ctz[k] != et)
        {
            fprintf(stderr, "FAIL: conv[%d] clz=%d (exp %d) ctz=%d (exp %d)\n", k, out_clz[k], el, out_ctz[k], et);
            return 7;
        }
    }

    if (sc_switch_and_deduce(0x8000u) != 127 || sc_switch_and_deduce(0x1004u) != 244 ||
        sc_switch_and_deduce(0x0001u) != 462 || sc_switch_and_deduce(0x0100u) != 490)
    {
        fprintf(stderr, "FAIL: switch_and_deduce %d %d %d %d\n",
                sc_switch_and_deduce(0x8000u), sc_switch_and_deduce(0x1004u),
                sc_switch_and_deduce(0x0001u), sc_switch_and_deduce(0x0100u));
        return 8;
    }

    int wider[8];
    sc_wider(0x00010004u, 0x00010004ul, 0x00010004ull, wider);
    const int exp_wider[8] = { 13, 2, 15, 2, 47, 2, 47, 2 };
    for (int k = 0; k < 8; k += 1)
    {
        if (wider[k] != exp_wider[k])
        {
            fprintf(stderr, "FAIL: wider[%d]=%d exp=%d\n", k, wider[k], exp_wider[k]);
            return 9;
        }
    }

    printf("ok %u %u %u\n", sc_crowd(0x12345678u, 0x9abcdef0u), sc_crowd(0x80000001u, 0x00010004u), sc_crowd(0xffff0001u, 0x00008000u));
    return 0;
}
