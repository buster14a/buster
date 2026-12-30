// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU case ranges `case LOW ... HIGH:` (#5569): every controlling value in the inclusive range reaches its label,
// values outside it fall to the next case or default, and signed, unsigned, promoted and 64-bit switch types keep
// their comparisons.
enum
{
    CR_ELO = 3,
    CR_EHI = 6,
};

struct CrUnsigned3
{
    unsigned x : 3;
};

struct CrSigned4
{
    signed x : 4;
};

struct CrUnsignedLong20
{
    unsigned long x : 20;
};

struct CrUnsignedLong33
{
    unsigned long x : 33;
};

int cr_int(int v)
{
    int r = 0;
    switch (v)
    {
    case 1 ... 4: r = 10; break;
    case 10 ... 12: r = 20; break;
    case 20: r = 30; break;
    default: r = -1; break;
    }
    return r;
}

int cr_neg(int v)
{
    int r = 0;
    switch (v)
    {
    case -5 ... -2: r = 1; break;
    case -1: r = 2; break;
    case 0 ... 0: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

int cr_const(int v)
{
    int r = 0;
    switch (v)
    {
    case CR_ELO - 1 ... CR_EHI + 1: r = 1; break;
    case 'a' ... 'c': r = 2; break;
    default: r = -1; break;
    }
    return r;
}

int cr_multi(int v)
{
    int r = 0;
    switch (v)
    {
    case 0 ... 2:
        r += 1;
        /* fall through */
    case 3 ... 4:
        r += 10;
        break;
    case 5:
        r += 100;
        break;
    default:
        r = -1;
        break;
    }
    return r;
}

int cr_uint(unsigned v)
{
    int r = 0;
    switch (v)
    {
    case 0u ... 3u: r = 1; break;
    case 4000000000u ... 4000000005u: r = 2; break;
    default: r = -1; break;
    }
    return r;
}

int cr_long(long v)
{
    int r = 0;
    switch (v)
    {
    case 5000000000L ... 5000000010L: r = 1; break;
    case -5000000010L ... -5000000000L: r = 2; break;
    case 0x100000000L ... 0x100000002L: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

int cr_ulong(unsigned long v)
{
    int r = 0;
    switch (v)
    {
    case 0xfffffffeUL ... 0xffffffffUL: r = 1; break;
    case 0x100000000UL ... 0x100000005UL: r = 2; break;
    case 0xfffffffffffffffeUL ... 0xffffffffffffffffUL: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

// Each bound is converted to the type of the switch before the range is made of them (C17 6.8.4.2p5, #6295).
int cr_converted(int v)
{
    int r = 0;
    switch (v)
    {
    case 0 ... 0x8000000000000001: r = 1; break;
    case 0xfffffffe ... 0xffffffff: r = 2; break;
    case 0x100000005 ... 0x200000007: r = 3; break;
    case -8 ... 0xfffffffa: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int cr_converted_long(unsigned long v)
{
    int r = 0;
    switch (v)
    {
    case 5 ... 7: r = 1; break;
    case 0x7ffffffffffffffe ... -2: r = 2; break;
    case -1: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

// An empty range never selects its body, and the populated cases beside it still do (#6296).
int cr_empty(int v)
{
    int r = 0;
    switch (v)
    {
    case 10 ... 20: r = 1; break;
    case 30 ... 5: r = 2; break;
    case 2 ... 1: r = 3; break;
    case 22: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int cr_empty_unsigned(unsigned long v)
{
    int r = 0;
    switch (v)
    {
    case -1 ... 0: r = 1; break;
    case 0: r = 2; break;
    case 0x8000000000000000UL ... 5: r = 3; break;
    case 0x8000000000000000UL ... 0x8000000000000001UL: r = 4; break;
    case -1: r = 5; break;
    default: r = -1; break;
    }
    return r;
}

int cr_uchar(unsigned char v)
{
    int r = 0;
    switch (v)
    {
    case 250 ... 253: r = 1; break;
    default: r = -1; break;
    }
    return r;
}

int cr_schar(signed char v)
{
    int r = 0;
    switch (v)
    {
    case -10 ... -5: r = 1; break;
    default: r = -1; break;
    }
    return r;
}

int cr_large(int v)
{
    int r = 0;
    switch (v)
    {
    case 1000 ... 1000000: r = 1; break;
    default: r = -1; break;
    }
    return r;
}

int cr_nested(int a, int b)
{
    int r = 0;
    switch (a)
    {
    case 1 ... 2:
        switch (b)
        {
        case 10 ... 12:
            r = 1;
            break;
        case 20 ... 22:
            r = 2;
            break;
        default:
            r = 3;
            break;
        }
        break;
    case 3 ... 4:
        r = 4;
        break;
    default:
        r = 5;
        break;
    }
    return r;
}

// Bit-field switch selectors undergo the integer promotions (C17 6.3.1.1p2, 6.8.4.2p5, #6500): fields of at most 32 bits
// promote to int unless a 32-bit unsigned field stays unsigned int, while a wider field keeps its declared type.
int cr_bitfield_u3(unsigned v)
{
    struct CrUnsigned3 s = { v };
    int r = 0;
    switch (s.x)
    {
    case -1 ... 0: r = 1; break;
    case 7: r = 2; break;
    default: r = -1; break;
    }
    return r;
}

int cr_bitfield_s4(int v)
{
    struct CrSigned4 s = { v };
    int r = 0;
    switch (s.x)
    {
    case -8 ... -1: r = 1; break;
    default: r = -1; break;
    }
    return r;
}

int cr_bitfield_ul20(unsigned long v)
{
    struct CrUnsignedLong20 s = { v };
    int r = 0;
    switch (s.x)
    {
    case -1 ... 0: r = 1; break;
    default: r = -1; break;
    }
    return r;
}

int cr_bitfield_ul33(unsigned long v)
{
    struct CrUnsignedLong33 s = { v };
    int r = 0;
    switch (s.x)
    {
    case 0xffffffff: r = 1; break;
    case -1: r = 2; break;
    default: r = -1; break;
    }
    return r;
}
