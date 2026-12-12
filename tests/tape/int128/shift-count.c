// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A narrower integer shifted by a __int128 or unsigned __int128 count known at run time (#4246): the count's low
// half goes to cl and the shift is the left operand's promoted shift, as clang -O0 makes it (and the full pipeline:
// a 128-bit count shifts by its low 64 bits). The hardware then masks the count (31 for the 32-bit promoted types,
// 63 for the 64-bit ones), so counts of 32, 64 and 128 or with a high half whose low half is 1 or 65 act as 0 or 1
// there; counts at or past the width are undefined in ISO C and the values pinned here are clang's -O0 (and -O2)
// on x86-64 for the same sources. run's result is clang 23.1's at -O0 and -O2 with -fwrapv.
typedef unsigned __int128 u128;
typedef __int128 i128;

static const u128 counts[9] = {
    0, 31, 32, 63, 64, 127, 128, ((u128)1 << 64) | 1, ((u128)1 << 64) | 65,
};

static u128 global_count;

static unsigned long mix(unsigned long v)
{
    return v * 3u + (v >> 17) * 7u + (v << 9);
}

static unsigned long shift_by(int v, u128 c)
{
    return mix((unsigned long)(v << c)) + mix((unsigned long)(v >> c));
}

long run(long x)
{
    signed char sc = (signed char)(-100 - (x & 31));
    unsigned char uc = (unsigned char)(129 + (x & 127));
    short ss = (short)(-32000 - x);
    unsigned short us = (unsigned short)(32769 - x);
    int si = (int)(-2147400000L - x);
    unsigned int ui = 4000000000u - (unsigned int)x;
    long sl = (long)(0x8001020304050607UL ^ (unsigned long)x);
    unsigned long ul = 0x8001020304050607UL + (unsigned long)x;
    unsigned long total = 0;
    const unsigned rot = (unsigned)(x % 9);
    for (unsigned i = 0; i < 9; i += 1)
    {
        const unsigned at = (i + rot) % 9u;
        const u128 c = counts[at];
        const i128 cs = (i128)c;
        total += mix((unsigned long)(sc << c));
        total += mix((unsigned long)(sc >> c));
        total += mix((unsigned long)(uc << c));
        total += mix((unsigned long)(uc >> c));
        total += mix((unsigned long)(ss << c));
        total += mix((unsigned long)(ss >> c));
        total += mix((unsigned long)(us << c));
        total += mix((unsigned long)(us >> c));
        total += mix((unsigned long)(si << c));
        total += mix((unsigned long)(si >> c));
        total += mix((unsigned long)(ui << c));
        total += mix((unsigned long)(ui >> c));
        total += mix((unsigned long)(sl << c));
        total += mix((unsigned long)(sl >> c));
        total += mix((unsigned long)(ul << c));
        total += mix((unsigned long)(ul >> c));
        total += mix((unsigned long)(sc << cs));
        total += mix((unsigned long)(sc >> cs));
        total += mix((unsigned long)(uc << cs));
        total += mix((unsigned long)(uc >> cs));
        total += mix((unsigned long)(ss << cs));
        total += mix((unsigned long)(ss >> cs));
        total += mix((unsigned long)(us << cs));
        total += mix((unsigned long)(us >> cs));
        total += mix((unsigned long)(si << cs));
        total += mix((unsigned long)(si >> cs));
        total += mix((unsigned long)(ui << cs));
        total += mix((unsigned long)(ui >> cs));
        total += mix((unsigned long)(sl << cs));
        total += mix((unsigned long)(sl >> cs));
        total += mix((unsigned long)(ul << cs));
        total += mix((unsigned long)(ul >> cs));
        total += shift_by(si, c);
        global_count = counts[at];
        total += mix((unsigned long)(si << global_count));
        total += mix((unsigned long)(ul >> global_count));
    }
    {
        const u128 c = counts[rot];
        int ci = si;
        unsigned long cul = ul;
        signed char csc = sc;
        ci <<= c;
        ci >>= (i128)c;
        cul <<= c;
        cul >>= (i128)c;
        csc <<= c;
        csc >>= (i128)c;
        total += mix((unsigned long)ci);
        total += mix((unsigned long)cul);
        total += mix((unsigned long)csc);
        const u128 from_reg = (u128)(unsigned long)(x + 65);
        total += mix((unsigned long)(si << from_reg));
        total += mix((unsigned long)(ul >> from_reg));
    }
    return (long)(total % 1000000007u);
}
