// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: a switch on __int128 and on unsigned __int128 (tape path): small, negative and wider-than-64-bit case
// values (an int token's, a character constant's, an enumerator's, a constant expression's and a 64-bit literal's,
// each converted to the switch's type), fallthrough, default, a switch with no default that matches nothing, and
// break and continue where the switch stands in a loop. run's result is clang 23.1's at -O0 and -O2.
typedef __int128 i128;
typedef unsigned __int128 u128;

enum Pick
{
    P_FIFTY3 = 53
};

static long pick_signed(i128 v)
{
    long r = 0;
    switch (v)
    {
        case 0:
            r += 1;
            break;
        case 1:
            r += 10;
            break;
        case 2:
            r += 100;
            // fall through
        case 3:
            r += 1000;
            break;
        case 'a':
            r += 2000;
            break;
        case P_FIFTY3:
            r += 4000;
            break;
        case ((i128)1 << 70) | 9:
            r += 8000;
            break;
        case -1:
            r += 10000;
            break;
        case (i128)1 << 100:
            r += 100000;
            break;
        case -((i128)1 << 100):
            r += 1000000;
            break;
        case (((i128)0x123456789abcdef0ULL) << 64) | 0xfedcba9876543210ULL:
            r += 10000000;
            break;
        default:
            r += 100000000;
            break;
    }
    return r;
}

static long pick_unsigned(u128 v)
{
    long r = 0;
    switch (v)
    {
        case 0:
            r += 1;
            break;
        case (u128)1 << 100:
            r += 2;
            break;
        case ~((u128)0):
            r += 4;
            break;
        case 18446744073709551615ULL:
            r += 8;
            break;
        case 0x8000000000000000ULL:
            r += 16;
            break;
        default:
            r += 32;
            break;
    }
    return r;
}

long run(long x)
{
    long r = 0;
    r += pick_signed(0);
    r += pick_signed(1);
    r += pick_signed(2);
    r += pick_signed(3);
    r += pick_signed(97);
    r += pick_signed(53);
    r += pick_signed(-1);
    r += pick_signed((i128)1 << 100);
    r += pick_signed(-((i128)1 << 100));
    r += pick_signed((((i128)0x123456789abcdef0ULL) << 64) | 0xfedcba9876543210ULL);
    r += pick_signed(((i128)1 << 70) | 9);
    r += pick_signed(999);
    r += pick_signed((i128)x);
    r += 1000 * pick_unsigned(0);
    r += 1000 * pick_unsigned((u128)1 << 100);
    r += 1000 * pick_unsigned(~(u128)0);
    r += 1000 * pick_unsigned((u128)18446744073709551615ULL);
    r += 1000 * pick_unsigned((u128)0x8000000000000000ULL);
    r += 1000 * pick_unsigned(777);
    for (long i = 0; i < 4; i += 1)
    {
        switch ((i128)(i % 4))
        {
            case 0:
                r += 100000;
                continue;
            case 1:
                r += 200000;
                break;
            case 2:
                r += 400000;
                // fall through
            case 3:
                r += 800000;
                break;
            default:
                r += 1600000;
                break;
        }
        r += 3200000;
    }
    switch ((i128)x << 70)
    {
        case (i128)5 << 70:
            r += 6400000;
            break;
    }
    switch (x)
    {
        case 5:
            r += pick_signed(-1);
            break;
        default:
            r += 1;
            break;
    }
    return r;
}
