// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Direct one-dimensional signed and unsigned __int128 array element fixture (#5575): subscript expressions of
// file-scope and local arrays must have __int128/unsigned __int128 type and 16-byte width, and values whose high
// 64 bits are nonzero must round-trip through array stores and loads with both halves preserved, without using
// floating-point conversion. i128_array_main.c prints every result; the values suite compares it with clang.

typedef __int128 IaS128;
typedef unsigned __int128 IaU128;

static IaS128 ia_s_global[2] = {
    ((IaS128)0x0123456789ABCDEFLL << 64) | (IaS128)0x1122334455667788ULL,
    -((IaS128)0x0123456789ABCDEFLL << 64) - 1,
};

static IaU128 ia_u_global[2] = {
    ((IaU128)0xFEDCBA9876543210ULL << 64) | (IaU128)0x0123456789ABCDEFULL,
    ((IaU128)0x8000000000000001ULL << 64) | (IaU128)0x7FFFFFFFFFFFFFFFULL,
};

unsigned ia_shape(void)
{
    IaS128 sl[2] = { 0, 1 };
    IaU128 ul[2] = { 0, 1 };
    unsigned shape = 0u;
    if ((unsigned)sizeof(ia_s_global[1]) == 16u)
    {
        shape |= 1u;
    }
    if (_Generic((ia_s_global[1]), IaS128: 1, IaU128: 2, default: 0) == 1)
    {
        shape |= 2u;
    }
    if ((unsigned)sizeof(sl[0]) == 16u)
    {
        shape |= 4u;
    }
    if (_Generic((sl[0]), IaS128: 1, IaU128: 2, default: 0) == 1)
    {
        shape |= 8u;
    }
    if ((unsigned)sizeof(ia_u_global[1]) == 16u)
    {
        shape |= 16u;
    }
    if (_Generic((ia_u_global[1]), IaS128: 1, IaU128: 2, default: 0) == 2)
    {
        shape |= 32u;
    }
    if ((unsigned)sizeof(ul[0]) == 16u)
    {
        shape |= 64u;
    }
    if (_Generic((ul[0]), IaS128: 1, IaU128: 2, default: 0) == 2)
    {
        shape |= 128u;
    }
    return shape;
}

unsigned ia_roundtrip(void)
{
    IaS128 sa[2] = {
        ((IaS128)0x0123456789ABCDEFLL << 64) | (IaS128)0x1122334455667788ULL,
        -((IaS128)0x0123456789ABCDEFLL << 64) - 1,
    };
    IaU128 ua[2] = {
        ((IaU128)0xFEDCBA9876543210ULL << 64) | (IaU128)0x0123456789ABCDEFULL,
        ((IaU128)0x8000000000000001ULL << 64) | (IaU128)0x7FFFFFFFFFFFFFFFULL,
    };
    unsigned ok = 0u;
    ia_s_global[0] = sa[0];
    ia_s_global[1] = sa[1];
    ia_u_global[0] = ua[0];
    ia_u_global[1] = ua[1];
    if ((unsigned long long)(((IaU128)sa[0]) >> 64) == 0x0123456789ABCDEFULL &&
        (unsigned long long)sa[0] == 0x1122334455667788ULL)
    {
        ok |= 1u;
    }
    if ((unsigned long long)(((IaU128)sa[1]) >> 64) == 0xFEDCBA9876543210ULL &&
        (unsigned long long)sa[1] == 0xFFFFFFFFFFFFFFFFULL)
    {
        ok |= 2u;
    }
    if ((unsigned long long)(ua[0] >> 64) == 0xFEDCBA9876543210ULL &&
        (unsigned long long)ua[0] == 0x0123456789ABCDEFULL)
    {
        ok |= 4u;
    }
    if ((unsigned long long)(ua[1] >> 64) == 0x8000000000000001ULL &&
        (unsigned long long)ua[1] == 0x7FFFFFFFFFFFFFFFULL)
    {
        ok |= 8u;
    }
    if ((unsigned long long)(((IaU128)ia_s_global[0]) >> 64) == 0x0123456789ABCDEFULL &&
        (unsigned long long)ia_s_global[0] == 0x1122334455667788ULL)
    {
        ok |= 16u;
    }
    if ((unsigned long long)(((IaU128)ia_s_global[1]) >> 64) == 0xFEDCBA9876543210ULL &&
        (unsigned long long)ia_s_global[1] == 0xFFFFFFFFFFFFFFFFULL)
    {
        ok |= 32u;
    }
    if ((unsigned long long)(ia_u_global[0] >> 64) == 0xFEDCBA9876543210ULL &&
        (unsigned long long)ia_u_global[0] == 0x0123456789ABCDEFULL)
    {
        ok |= 64u;
    }
    if ((unsigned long long)(ia_u_global[1] >> 64) == 0x8000000000000001ULL &&
        (unsigned long long)ia_u_global[1] == 0x7FFFFFFFFFFFFFFFULL)
    {
        ok |= 128u;
    }
    return ok;
}

unsigned long long ia_signed_hi(int which)
{
    return (unsigned long long)(((IaU128)ia_s_global[which]) >> 64);
}

unsigned long long ia_signed_lo(int which)
{
    return (unsigned long long)ia_s_global[which];
}

unsigned long long ia_unsigned_hi(int which)
{
    return (unsigned long long)(ia_u_global[which] >> 64);
}

unsigned long long ia_unsigned_lo(int which)
{
    return (unsigned long long)ia_u_global[which];
}
