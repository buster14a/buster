// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Jump-table dispatch (#5744): switches of 4 or more cases whose values span at most 10 times the values they cover
// (and at most 4096 values) jump through a table; the rest keep the compare chain. Every function here sits on one
// side of that rule or at an edge of it: the lowest and highest values, holes and a missing default, ranges, fall
// through, nesting, signed, unsigned, promoted and 64-bit selectors whose lowest value needs 64 bits, the density
// limit and the 4096-entry limit.

int st_dense(int v)
{
    int r = 0;
    switch (v)
    {
    case 3: r = 30; break;
    case 4: r = 40; break;
    case 6: r = 60; break;
    case 7: r = 70; break;
    case 9: r = 90; break;
    default: r = -1; break;
    }
    return r;
}

int st_nodefault(int v)
{
    int r = 5;
    switch (v)
    {
    case 0: r = 1; break;
    case 1: r = 2; break;
    case 2: r = 3; break;
    case 5: r = 4; break;
    }
    return r;
}

int st_neg(int v)
{
    int r = 0;
    switch (v)
    {
    case -2147483647 - 1: r = 1; break;
    case -2147483647: r = 2; break;
    case -2147483646: r = 3; break;
    case -2147483644: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_mid(int v)
{
    int r = 0;
    switch (v)
    {
    case -3: r = 1; break;
    case -1: r = 2; break;
    case 0: r = 3; break;
    case 2: r = 4; break;
    case 4 ... 6: r = 5; break;
    default: r = -1; break;
    }
    return r;
}

int st_uint(unsigned v)
{
    int r = 0;
    switch (v)
    {
    case 4294967290u: r = 1; break;
    case 4294967292u: r = 2; break;
    case 4294967293u ... 4294967294u: r = 3; break;
    case 4294967295u: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_uchar(unsigned char v)
{
    int r = 0;
    switch (v)
    {
    case 'a': r = 1; break;
    case 'c': r = 2; break;
    case 'd': r = 3; break;
    case 'z': r = 4; break;
    case 255: r = 5; break;
    default: r = -1; break;
    }
    return r;
}

int st_short(short v)
{
    int r = 0;
    switch (v)
    {
    case -32768: r = 1; break;
    case -32767: r = 2; break;
    case -32765: r = 3; break;
    case -32764: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_long(long v)
{
    int r = 0;
    switch (v)
    {
    case 5000000000L: r = 1; break;
    case 5000000001L: r = 2; break;
    case 5000000003L: r = 3; break;
    case 5000000004L ... 5000000006L: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_long_neg(long v)
{
    int r = 0;
    switch (v)
    {
    case -9223372036854775807L - 1L: r = 1; break;
    case -9223372036854775807L: r = 2; break;
    case -9223372036854775805L: r = 3; break;
    case -9223372036854775804L: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_long_small(long v)
{
    int r = 0;
    switch (v)
    {
    case -2: r = 1; break;
    case 0: r = 2; break;
    case 1: r = 3; break;
    case 3: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_ulong(unsigned long v)
{
    int r = 0;
    switch (v)
    {
    case 0xfffffffffffffffaUL: r = 1; break;
    case 0xfffffffffffffffcUL: r = 2; break;
    case 0xfffffffffffffffeUL: r = 3; break;
    case 0xffffffffffffffffUL: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_fall(int v)
{
    int r = 0;
    switch (v)
    {
    case 10:
        r += 1;
        /* fall through */
    case 11:
        r += 10;
        /* fall through */
    case 12:
        r += 100;
        break;
    case 14:
        r += 1000;
        /* fall through */
    default:
        r += 10000;
        break;
    }
    return r;
}

int st_nested(int a, int b)
{
    int r = 0;
    switch (a)
    {
    case 0:
        switch (b)
        {
        case 1: r = 1; break;
        case 2: r = 2; break;
        case 3: r = 3; break;
        case 4: r = 4; break;
        default: r = 5; break;
        }
        break;
    case 1: r = 10; break;
    case 2:
        switch (b)
        {
        case 7: r = 20; break;
        case 8: r = 21; break;
        case 10: r = 22; break;
        case 11: r = 23; break;
        }
        r += 100;
        break;
    case 4: r = 30; break;
    default: r = -1; break;
    }
    return r;
}

// Span 40 = 10 x 4 values: a table. Span 41: the chain.
int st_density_in(int v)
{
    int r = 0;
    switch (v)
    {
    case 0: r = 1; break;
    case 13: r = 2; break;
    case 26: r = 3; break;
    case 39: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

int st_density_out(int v)
{
    int r = 0;
    switch (v)
    {
    case 0: r = 1; break;
    case 13: r = 2; break;
    case 26: r = 3; break;
    case 40: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

// Three cases keep the chain.
int st_three(int v)
{
    int r = 0;
    switch (v)
    {
    case 1: r = 1; break;
    case 2: r = 2; break;
    case 3: r = 3; break;
    default: r = -1; break;
    }
    return r;
}

// A range fills its slots: two ranges and two values cover the whole span.
int st_ranges(int v)
{
    int r = 0;
    switch (v)
    {
    case 100 ... 199: r = 1; break;
    case 200: r = 2; break;
    case 202 ... 400: r = 3; break;
    case 401: r = 4; break;
    default: r = -1; break;
    }
    return r;
}

#define ST_C1(k) case (k) * 10: r = (k); break;
#define ST_C10(k) ST_C1((k) * 10) ST_C1((k) * 10 + 1) ST_C1((k) * 10 + 2) ST_C1((k) * 10 + 3) ST_C1((k) * 10 + 4) \
    ST_C1((k) * 10 + 5) ST_C1((k) * 10 + 6) ST_C1((k) * 10 + 7) ST_C1((k) * 10 + 8) ST_C1((k) * 10 + 9)
#define ST_C100(k) ST_C10((k) * 10) ST_C10((k) * 10 + 1) ST_C10((k) * 10 + 2) ST_C10((k) * 10 + 3) \
    ST_C10((k) * 10 + 4) ST_C10((k) * 10 + 5) ST_C10((k) * 10 + 6) ST_C10((k) * 10 + 7) ST_C10((k) * 10 + 8) \
    ST_C10((k) * 10 + 9)

// Values 0, 10, ..., 4090: 410 cases spanning 4091 values, the largest table. One more case (4100) spans 4101: the
// chain.
int st_max(int v)
{
    int r = -1;
    switch (v)
    {
    ST_C100(0) ST_C100(1) ST_C100(2) ST_C100(3)
    ST_C10(40)
    }
    return r;
}

int st_over(int v)
{
    int r = -1;
    switch (v)
    {
    ST_C100(0) ST_C100(1) ST_C100(2) ST_C100(3)
    ST_C10(40)
    ST_C1(410)
    }
    return r;
}

enum StColor
{
    ST_RED = 7,
    ST_GREEN,
    ST_BLUE,
    ST_ALPHA = 12,
};

int st_enum(enum StColor c)
{
    int r = 0;
    switch (c)
    {
    case ST_RED: r = 1; break;
    case ST_GREEN: r = 2; break;
    case ST_BLUE: r = 3; break;
    case ST_ALPHA: r = 4; break;
    default: r = -1; break;
    }
    return r;
}
