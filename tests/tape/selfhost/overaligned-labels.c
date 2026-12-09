// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: a label or a case in the scope of an over-aligned local, which a jump can reach past its declaration; and the
// size of one in a constant. Each address must be the local's, aligned, wherever the function enters its scope.

static long jump(long x)
{
    if (x != 0)
    {
        goto after;
    }
    _Alignas(64) long n = 7;
    return n;
after:
    n = 1;
    return n + (long)((unsigned long)&n & 63u) * 1000;
}

static long cases(long x)
{
    long r = 0;
    switch (x)
    {
        _Alignas(32) long y;
        case 0:
            y = 3;
            r = y + (long)((unsigned long)&y & 31u) * 1000;
            break;
        default:
        {
            _Alignas(128) long z;
            _Alignas(64) long w = 5;
        again:
            z = 4 + w;
            r = z + (long)(((unsigned long)&z & 127u) | ((unsigned long)&w & 63u)) * 1000;
            if (r == 0)
            {
                goto again;
            }
            break;
        }
    }
    return r;
}

static long sizes(void)
{
    _Alignas(64) struct
    {
        long a[3];
    } wide;
    wide.a[0] = 1;
    unsigned char copy[sizeof(wide) + sizeof(wide.a[0])];
    return (long)sizeof(copy) + wide.a[0];
}

long run(long x)
{
    return jump(x) + jump(0) * 10 + cases(x) * 100 + cases(0) * 10000 + sizes() * 100000;
}
