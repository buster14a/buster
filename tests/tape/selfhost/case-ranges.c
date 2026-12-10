// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: GNU case ranges, as c_checker_driver_test.c's check_test_switch_wide has one (`case 0 ... 2:`): beside single
// cases and a default, with fallthrough into and out of them, in switches of int, long, unsigned, unsigned long, char
// and an enum's values, across zero and at a type's top, a one-value range, ranges dense enough for a jump table and a
// sparse one compared, and a switch inside a range's case. run's value is clang -O0's.

enum Shade
{
    SHADE_NONE,
    SHADE_LIGHT,
    SHADE_MID,
    SHADE_DARK,
    SHADE_BLACK,
};

static int wide(long x)
{
    int result = 0;
    switch (x)
    {
        case -3: result += 1;
        case -2: result += 2; break;
        case 0 ... 2: result += 4; break;
        case 4: result += 8;
        case 5: result += 16; break;
        case 0x7ffffffffffffffeL ... 0x7fffffffffffffffL: result += 32; break;
        case -0x7fffffffffffffffL - 1 ... -0x7ffffffffffffffeL: result += 64; break;
        default: result += 100; break;
    }
    return result;
}

static int narrow(int x)
{
    int result = 0;
    switch (x)
    {
        case -10 ... -5: result = 1; break;
        case -1 ... 1: result = 2;
        case 7 ... 7: result += 3; break;
        case 20 ... 40:
            switch (x & 3)
            {
                case 0 ... 1: result = 4; break;
                default: result = 5; break;
            }
            break;
        case 1000 ... 1003: result = 6; break;
        default: result = 7; break;
    }
    return result;
}

static int dense(unsigned x)
{
    int result = 0;
    switch (x)
    {
        case 0 ... 3: result = 10; break;
        case 4: result = 11; break;
        case 5 ... 9: result = 12; break;
        case 10 ... 12: result = 13; break;
        case 0xfffffffeu ... 0xffffffffu: result = 14; break;
        default: result = 15; break;
    }
    return result;
}

static int bytes(char c, unsigned long u, enum Shade shade)
{
    int result = 0;
    switch (c)
    {
        case 'a' ... 'z': result += 1; break;
        case 'A' ... 'Z': result += 2; break;
        case '0' ... '9': result += 3; break;
        default: break;
    }
    switch (u)
    {
        case 0 ... 1: result += 10; break;
        case 0xfffffffffffffff0ul ... 0xfffffffffffffffful: result += 20; break;
        default: break;
    }
    switch (shade)
    {
        case SHADE_NONE: result += 100; break;
        case SHADE_LIGHT ... SHADE_DARK: result += 200; break;
        case SHADE_BLACK: result += 300; break;
    }
    return result;
}

long run(long x)
{
    long r = 0;
    for (long i = -12; i < 48; i += 1)
    {
        r = r * 3 + wide(i + x) + narrow((int)(i * x)) * 7 + dense((unsigned)(i + x)) * 11;
    }
    r = r * 5 + wide(0x7fffffffffffffffL - (x & 1)) + wide(-0x7fffffffffffffffL - 1 + (x & 1)) + narrow(1001 + (int)(x & 1));
    r = r * 5 + dense(0xffffffffu - (unsigned)(x & 1)) + dense(1000);
    for (long i = 0; i < 128; i += 1)
    {
        r = r * 3 + bytes((char)(i + x), (unsigned long)(i + x - 8) - (i & 1 ? 0u : 16u), (enum Shade)((i + x) & 3));
    }
    return r;
}
