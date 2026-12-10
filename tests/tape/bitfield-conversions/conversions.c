// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Bit-fields' conversions both ways (#4681, #4682). A signed field of 32 bits or fewer in an 8-byte storage unit, read
// as an int, made an unsigned int with no instruction (a cast, `* 1u`, a conditional's other arm, a 32-bit identity)
// and widened: the path's 64-bit sar left its sign's copies above bit 31. A floating, long double or 128-bit value
// stored to a field (assignment, compound assignment, an automatic record's initializer, a constant): the path
// converted it to int first, whatever the field's type. run's result is clang 23.1's at -O0 and -O2.
typedef struct
{
    unsigned long pre : 1;
    int m : 32;
} B;

typedef struct
{
    unsigned long pre : 33;
    int m : 20;
} H;

typedef struct
{
    int m0 : 31;
    short m1 : 16;
} C;

typedef struct
{
    unsigned m : 32;
} A;

typedef struct
{
    long m : 40;
} D;

typedef struct
{
    unsigned long m : 33;
} E;

typedef struct
{
    unsigned long m : 64;
} G;

typedef struct
{
    long long m : 63;
    _Bool b : 1;
} L;

static unsigned long fold(unsigned long total, unsigned long value)
{
    return total * 31u + value;
}

long run(long x)
{
    volatile int one = 1;
    B b = { 1, -(int)x };
    H h = { 1, -(int)x };
    C c = { -(int)x - 3, 1 };
    long g = 256;
    unsigned long r = 0;
    r = fold(r, (unsigned)b.m);
    r = fold(r, (unsigned)h.m);
    r = fold(r, b.m * 1u);
    r = fold(r, b.m | 0u);
    r = fold(r, h.m + 0u);
    r = fold(r, one ? b.m : 1u);
    r = fold(r, one ? h.m : 1u);
    r = fold(r, (unsigned long)(double)(unsigned)b.m);
    r = fold(r, g <= (unsigned)c.m0);
    r = fold(r, (unsigned long)b.m);
    r = fold(r, (unsigned long)h.m);
    volatile double v3e9 = 3e9 + (double)x;
    volatile double v1e18 = 1e18;
    volatile float vf = 3e9f;
    volatile long double vl = 3e9L;
    volatile __int128 w = (__int128)0x1234567890 + x;
    volatile unsigned __int128 uw = (unsigned __int128)0x1ffffffff;
    A a;
    D d;
    E e;
    G big;
    L l;
    a.m = v3e9;
    r = fold(r, a.m);
    d.m = v3e9;
    r = fold(r, (unsigned long)d.m);
    e.m = 3e9;
    r = fold(r, e.m);
    big.m = v1e18;
    r = fold(r, big.m);
    d.m = w;
    r = fold(r, (unsigned long)d.m);
    e.m = uw;
    r = fold(r, e.m);
    d.m = 1;
    d.m += v3e9;
    r = fold(r, (unsigned long)d.m);
    d.m *= 2.5;
    r = fold(r, (unsigned long)d.m);
    D initialized = { v3e9 };
    r = fold(r, (unsigned long)initialized.m);
    a.m = vf;
    r = fold(r, a.m);
    d.m = vl;
    r = fold(r, (unsigned long)d.m);
    l.m = v1e18 * 4.0;
    l.b = v3e9;
    r = fold(r, (unsigned long)l.m + l.b);
    d.m = -1000.0 - (double)x;
    r = fold(r, (unsigned long)d.m);
    return (long)(r % 1000000007u);
}
