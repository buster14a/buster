// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// 128-bit switch dispatch (#6239): signed and unsigned __int128 selectors, cases differing only in the high 64 bits,
// negative and extreme constants, GNU case ranges (crossing 0, 2^64, 2^127, spans above 2^64, empty ranges, full
// 128-bit ranges), signed and unsigned 32/64-bit enumerators, fallthrough, missing default, nested switches of mixed
// widths, side effects and mutation in loops, constant controlling expressions, >= 48 cases, pointers and globals.

#define S128_MIN (-((__int128)1 << 126) - ((__int128)1 << 126))
#define S128_MAX ((__int128)(((unsigned __int128)1 << 127) - 1u))
#define U128_MAX (~(unsigned __int128)0u)

enum Sw128SignedInt
{
    SW128_SI_NEG = -5,
    SW128_SI_ZERO = 0,
    SW128_SI_POS = 42,
};

enum Sw128UnsignedInt
{
    SW128_UI_LO = 0x80000000u,
    SW128_UI_HI = 0x80000003u,
    SW128_UI_MAX = 0xffffffffu,
};

enum Sw128SignedLong
{
    SW128_SL_NEG = -5000000000L,
    SW128_SL_POS = 5000000000L,
};

enum Sw128UnsignedLong
{
    SW128_UL_BIT63 = 0x8000000000000000UL,
    SW128_UL_MAX = 0xffffffffffffffffUL,
};

__int128 sw128_global = ((__int128)3 << 64) + 7;

int sw128_signed_basic(__int128 v)
{
    switch (v)
    {
    case 1: return 1;
    case -1: return 2;
    case 0: return 3;
    case ((__int128)1 << 64) + 1: return 4;
    case ((__int128)1 << 64) - 1: return 5;
    case -((__int128)1 << 64) - 1: return 6;
    case ((__int128)1 << 64): return 7;
    case S128_MIN: return 8;
    case S128_MAX: return 9;
    default: return 10;
    }
}

int sw128_unsigned_basic(unsigned __int128 v)
{
    switch (v)
    {
    case (unsigned __int128)1 << 100: return 1;
    case 0: return 2;
    case -1: return 3;
    case (unsigned long)-1: return 4;
    case (unsigned int)-1: return 5;
    case (unsigned __int128)1 << 64: return 6;
    case (unsigned __int128)1 << 127: return 7;
    case ((unsigned __int128)1 << 127) - 1u: return 8;
    default: return 9;
    }
}

int sw128_signed_ranges(__int128 v)
{
    int r = 0;
    switch (v)
    {
    case S128_MIN ... S128_MIN + 2: r = 1; break;
    case -((__int128)1 << 65) - 5 ... -((__int128)1 << 65) + 5: r = 2; break;
    case -3 ... 3: r = 3; break;
    case ((__int128)1 << 64) - 2 ... ((__int128)1 << 64) + 2: r = 4; break;
    case ((__int128)1 << 100) ... ((__int128)1 << 101): r = 5; break;
    case ((__int128)7 << 70) ... ((__int128)7 << 70): r = 6; break;
    case S128_MAX - 2 ... S128_MAX: r = 7; break;
    case 100 ... 50: r = 99; break;
    default: r = -1; break;
    }
    return r;
}

int sw128_unsigned_ranges(unsigned __int128 v)
{
    int r = 0;
    switch (v)
    {
    case 0 ... 5: r = 1; break;
    case ((unsigned __int128)1 << 64) - 3 ... ((unsigned __int128)1 << 64) + 3: r = 2; break;
    case ((unsigned __int128)1 << 80) ... ((unsigned __int128)3 << 80): r = 3; break;
    case ((unsigned __int128)1 << 127) - 2u ... ((unsigned __int128)1 << 127) + 2u: r = 4; break;
    case U128_MAX - 2u ... U128_MAX: r = 5; break;
    case -1 ... 1: r = 99; break;
    default: r = -1; break;
    }
    return r;
}

int sw128_full_signed(__int128 v)
{
    switch (v)
    {
    case S128_MIN ... S128_MAX: return 77;
    default: return -1;
    }
}

int sw128_full_unsigned(unsigned __int128 v)
{
    switch (v)
    {
    case 0 ... U128_MAX: return 88;
    default: return -1;
    }
}

int sw128_enums_signed(__int128 v)
{
    switch (v)
    {
    case SW128_SI_NEG: return 1;
    case SW128_SI_ZERO: return 2;
    case SW128_SI_POS: return 3;
    case SW128_UI_LO ... SW128_UI_HI: return 4;
    case SW128_UI_MAX: return 5;
    case SW128_SL_NEG: return 6;
    case SW128_SL_POS: return 7;
    case SW128_UL_BIT63: return 8;
    case SW128_UL_MAX: return 9;
    case -1: return 10;
    case (int)0x80000000u: return 11;
    default: return -1;
    }
}

int sw128_enums_unsigned(unsigned __int128 v)
{
    switch (v)
    {
    case SW128_SI_NEG: return 1;
    case SW128_SI_ZERO: return 2;
    case SW128_SI_POS: return 3;
    case SW128_UI_LO ... SW128_UI_HI: return 4;
    case SW128_UI_MAX: return 5;
    case SW128_SL_NEG: return 6;
    case SW128_SL_POS: return 7;
    case SW128_UL_BIT63: return 8;
    case SW128_UL_MAX: return 9;
    case -1: return 10;
    default: return -1;
    }
}

int sw128_fallthrough(__int128 v)
{
    int r = 0;
    switch (v)
    {
    case ((__int128)2 << 64) + 1:
        r += 1;
    case 50 ... 10:
        r += 2;
    case ((__int128)2 << 64) + 2:
        r += 4;
        break;
    case ((__int128)2 << 64) + 3:
        r += 8;
    default:
        r += 16;
    }
    return r;
}

int sw128_nodefault(__int128 v)
{
    int r = 500;
    switch (v)
    {
    case ((__int128)5 << 64):
        r = 1;
        break;
    case ((__int128)5 << 64) + 1:
        r = 2;
    }
    switch (v)
    {
    }
    return r;
}

int sw128_nested_and_loop(__int128 a, int b)
{
    int acc = 0;
    for (int i = 0; i < 4; i += 1)
    {
        switch (++a)
        {
        case ((__int128)1 << 64) + 1:
            a += 1;
            switch (b)
            {
            case 1: acc += 10; break;
            case 2: acc += 20; break;
            default: acc += 30; break;
            }
            break;
        case ((__int128)1 << 64) + 3:
            switch (a + ((__int128)1 << 70))
            {
            case ((__int128)1 << 70) + ((__int128)1 << 64) + 3: acc += 100; break;
            default: acc += 200; break;
            }
            break;
        case 1:
            acc += 1000;
            break;
        default:
            acc += 1;
            break;
        }
    }
    switch (b)
    {
    case 1:
        switch (a)
        {
        case ((__int128)1 << 64) + 5: acc += 5000; break;
        default: acc += 7000; break;
        }
        break;
    default:
        break;
    }
    return acc;
}

int sw128_const_ctrl(void)
{
    int r = 0;
    switch (((__int128)1 << 100) + 5)
    {
    case 5: r += 1; break;
    case ((__int128)1 << 100) + 5: r += 10; break;
    default: r += 100; break;
    }
    switch ((unsigned __int128)1 << 64)
    {
    case 0: r += 2; break;
    case ((unsigned __int128)1 << 64) - 1u ... ((unsigned __int128)1 << 64) + 1u: r += 20; break;
    default: r += 200; break;
    }
    switch ((__int128)1 << 90)
    {
    case 0: r += 4; break;
    default: r += 40; break;
    }
    return r;
}

#define SW128_C(k) case ((unsigned __int128)(k) << 64) + (unsigned __int128)((k) & 7u): return (k) + 1;
#define SW128_8(k) SW128_C(k) SW128_C((k) + 1) SW128_C((k) + 2) SW128_C((k) + 3) \
    SW128_C((k) + 4) SW128_C((k) + 5) SW128_C((k) + 6) SW128_C((k) + 7)

int sw128_many_cases(unsigned __int128 v)
{
    switch (v)
    {
    SW128_8(0)
    SW128_8(8)
    SW128_8(16)
    SW128_8(24)
    SW128_8(32)
    SW128_8(40)
    SW128_C(48)
    SW128_C(49)
    SW128_C(50)
    SW128_C(51)
    default: return -1;
    }
}

int sw128_ptr_and_global(const __int128* p)
{
    int r = 0;
    switch (*p)
    {
    case 7: r += 1; break;
    case ((__int128)3 << 64) + 7: r += 10; break;
    default: r += 100; break;
    }
    switch (sw128_global)
    {
    case 7: r += 2; break;
    case ((__int128)3 << 64) + 7: r += 20; break;
    default: r += 200; break;
    }
    return r;
}
