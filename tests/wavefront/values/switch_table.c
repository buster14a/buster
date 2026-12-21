// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Jump-table dispatch (#5744): switches of 48 or more cases whose values span at most 10 times the values they cover
// (and at most 4096 values) jump through a table; the rest keep the compare chain. Every function here sits on one
// side of that rule or at an edge of it: the lowest and highest values, holes and a missing default, ranges, fall
// through, nesting, signed, unsigned, promoted and 64-bit selectors whose lowest value needs 64 bits, 47 and 48
// cases, the density limit and the 4096-entry limit.

// ST_48(B, S): 48 cases, values B + k * S, each setting r to k + 1.
#define ST_C(k, b, s) case (b) + (k) * (s): r = (k) + 1; break;
#define ST_8(k, b, s) ST_C((k), b, s) ST_C((k) + 1, b, s) ST_C((k) + 2, b, s) ST_C((k) + 3, b, s) \
    ST_C((k) + 4, b, s) ST_C((k) + 5, b, s) ST_C((k) + 6, b, s) ST_C((k) + 7, b, s)
#define ST_40(b, s) ST_8(0, b, s) ST_8(8, b, s) ST_8(16, b, s) ST_8(24, b, s) ST_8(32, b, s)
#define ST_47(b, s) ST_40(b, s) ST_C(40, b, s) ST_C(41, b, s) ST_C(42, b, s) ST_C(43, b, s) ST_C(44, b, s) \
    ST_C(45, b, s) ST_C(46, b, s)
#define ST_48(b, s) ST_47(b, s) ST_C(47, b, s)

int st_dense(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(3, 2)
    default: r = -1; break;
    }
    return r;
}

int st_nodefault(int v)
{
    int r = 500;
    switch (v)
    {
    ST_48(0, 3)
    }
    return r;
}

int st_neg(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(-2147483647 - 1, 2)
    default: r = -1; break;
    }
    return r;
}

int st_top(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(2147483647 - 47 * 3, 3)
    default: r = -1; break;
    }
    return r;
}

int st_mid(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(-24, 1)
    default: r = -1; break;
    }
    return r;
}

int st_uint(unsigned v)
{
    int r = 0;
    switch (v)
    {
    ST_48(4294967295u - 47u * 2u, 2u)
    default: r = -1; break;
    }
    return r;
}

int st_uchar(unsigned char v)
{
    int r = 0;
    switch (v)
    {
    ST_48(200, 1)
    default: r = -1; break;
    }
    return r;
}

int st_short(short v)
{
    int r = 0;
    switch (v)
    {
    ST_48(-32768, 1)
    default: r = -1; break;
    }
    return r;
}

int st_long(long v)
{
    int r = 0;
    switch (v)
    {
    ST_48(5000000000L, 2L)
    default: r = -1; break;
    }
    return r;
}

int st_long_neg(long v)
{
    int r = 0;
    switch (v)
    {
    ST_48(-9223372036854775807L - 1L, 1L)
    default: r = -1; break;
    }
    return r;
}

int st_long_small(long v)
{
    int r = 0;
    switch (v)
    {
    ST_48(-20L, 1L)
    default: r = -1; break;
    }
    return r;
}

int st_ulong(unsigned long v)
{
    int r = 0;
    switch (v)
    {
    ST_48(0xffffffffffffffffUL - 47UL * 3UL, 3UL)
    default: r = -1; break;
    }
    return r;
}

// Every case falls through to the next: r sums k + 1 from the matching case to the last.
#define ST_F(k) case 100 + (k): r += (k) + 1;
#define ST_F8(k) ST_F((k)) ST_F((k) + 1) ST_F((k) + 2) ST_F((k) + 3) ST_F((k) + 4) ST_F((k) + 5) ST_F((k) + 6) ST_F((k) + 7)

int st_fall(int v)
{
    int r = 0;
    switch (v)
    {
    ST_F8(0) ST_F8(8) ST_F8(16) ST_F8(24) ST_F8(32) ST_F8(40)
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
    ST_47(1, 1)
    case 0:
        switch (b)
        {
        ST_48(10, 2)
        default: r = 99; break;
        }
        r += 1000;
        break;
    default: r = -1; break;
    }
    return r;
}

// 48 values 10 apart span 471 <= 480: a table. 11 apart span 518 > 480: the chain. 47 values: the chain.
int st_density_in(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(0, 10)
    default: r = -1; break;
    }
    return r;
}

int st_density_out(int v)
{
    int r = 0;
    switch (v)
    {
    ST_48(0, 11)
    default: r = -1; break;
    }
    return r;
}

int st_47(int v)
{
    int r = 0;
    switch (v)
    {
    ST_47(1, 1)
    default: r = -1; break;
    }
    return r;
}

// Ranges fill their slots among single values.
int st_ranges(int v)
{
    int r = 0;
    switch (v)
    {
    ST_47(1000, 2)
    case 100 ... 199: r = 100; break;
    case 200: r = 200; break;
    case 202 ... 400: r = 300; break;
    case 401: r = 400; break;
    default: r = -1; break;
    }
    return r;
}

#define ST_D1(k) case (k) * 10: r = (k); break;
#define ST_D10(k) ST_D1((k) * 10) ST_D1((k) * 10 + 1) ST_D1((k) * 10 + 2) ST_D1((k) * 10 + 3) ST_D1((k) * 10 + 4) \
    ST_D1((k) * 10 + 5) ST_D1((k) * 10 + 6) ST_D1((k) * 10 + 7) ST_D1((k) * 10 + 8) ST_D1((k) * 10 + 9)
#define ST_D100(k) ST_D10((k) * 10) ST_D10((k) * 10 + 1) ST_D10((k) * 10 + 2) ST_D10((k) * 10 + 3) \
    ST_D10((k) * 10 + 4) ST_D10((k) * 10 + 5) ST_D10((k) * 10 + 6) ST_D10((k) * 10 + 7) ST_D10((k) * 10 + 8) \
    ST_D10((k) * 10 + 9)

// Values 0, 10, ..., 4090: 410 cases spanning 4091 values, the largest table. One more case (4100) spans 4101: the
// chain.
int st_max(int v)
{
    int r = -1;
    switch (v)
    {
    ST_D100(0) ST_D100(1) ST_D100(2) ST_D100(3)
    ST_D10(40)
    }
    return r;
}

int st_over(int v)
{
    int r = -1;
    switch (v)
    {
    ST_D100(0) ST_D100(1) ST_D100(2) ST_D100(3)
    ST_D10(40)
    ST_D1(410)
    }
    return r;
}

enum StColor
{
    ST_FIRST = 7,
    ST_LAST = ST_FIRST + 47 * 2,
};

int st_enum(enum StColor c)
{
    int r = 0;
    switch (c)
    {
    ST_48(ST_FIRST, 2)
    default: r = -1; break;
    }
    return r;
}
