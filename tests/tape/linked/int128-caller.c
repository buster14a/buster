// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: this caller is cross-linked with the other compiler's callee. The results are clang 23.1's, at -O0, at -O2 with
// -fwrapv and under its undefined-behaviour sanitizer alike.

#include "int128.h"

u128 caller_late(long a, long b, long c, long d, long e, u128 x, long f)
{
    return x * 11 - (u128)(a * b * c * d * e) + (u128)f;
}

static long differs(u128 value, unsigned long long high, unsigned long long low)
{
    return value != (((u128)high << 64) | low);
}

int main(void)
{
    static const int operated[23] = {
        -268964564, 1151167676, 1664443905, -804624472, -710699036, -910321948, -2111249289, 2076747476, 1428932625, 986320657, 1976293886, -464024020,
        -190170587, 657506857,  660172904,  1918685636, 503774416,  -483331181, 705565460,   -32124990, 713558772,  -1485659714, 1989754685,
    };
    const i128 a = ((i128)0x1234 << 70) | 0x5678;
    const u128 b = ((u128)0xfedcba9876543210ULL << 64) | 0x0f0f0f0f0f0f0f0fULL;
    const i128 c = -((i128)77 << 90) - 12345;
    long errors = 0;
    errors += differs((u128)pair(a, -7, b), 0x0123456789b974efULL, 0xf0f0f0f0f0f1f452ULL);
    errors += differs(late(1, -2, 3, -4, 5, b, 7), 0xfa4fa4fa4fa4fa50ULL, 0x4b4b4b4b4b4b66b2ULL);
    errors += differs(spilled(1, 2, 3, 4, b, (u128)a, c, -9), 0xfedcba97424fa510ULL, 0x0f0f0f0f0f0e8804ULL);
    errors += differs(odd(1, 2, 3, 4, 5, 6, -7, (u128)c, 8), 0xffffffe6bbffffffULL, 0xfffffffffffc0b72ULL);
    errors += differs(sum(3, b, 1, (u128)a, -2, (u128)c, 3), 0xf5c28f5af5036990ULL, 0x8787878787885abcULL);
    errors += differs(sum(5, b, 1, (u128)a, -2, (u128)c, 3, b, 4, (u128)a, 5), 0xa06d39fc001fd944ULL, 0xf0f0f0f0f0f8b452ULL);
    errors += differs(apply(late, b), 0xfa4fa4fa4fa4fa50ULL, 0x4b4b4b4b4b4b62f2ULL);
    errors += differs(apply(caller_late, (u128)c), 0xfffffff2c3ffffffULL, 0xfffffffffffded1bULL);
    for (int n = -3; n <= 19; n += 1)
    {
        errors += operate(n) != operated[n + 3];
    }
    return errors != 0;
}
