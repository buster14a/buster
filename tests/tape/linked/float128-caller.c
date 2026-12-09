// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4246: this caller is cross-linked with the other compiler's callee. The results are clang 23.1's, at -O0, at -O2 with
// -fwrapv and under its undefined-behaviour sanitizer alike.

#include "float128.h"

union Bits
{
    Q q;
    unsigned long long w[2];
};

Q caller_late(double a, double b, double c, double d, double e, double f, double g, double h, Q x, int k)
{
    return x * 11 - a * b * c * d - e * f * g * h + k;
}

static long differs(Q value, unsigned long long high, unsigned long long low)
{
    union Bits u;
    u.q = value;
    return u.w[1] != high || u.w[0] != low;
}

int main(void)
{
    static const int operated[23] = {
        1000289852, 999586818, 999635945, 1000273493, -1000017280, 999746515, 1000029171, 999400767,  999610235, 999967172, 999772001,  999915033,
        999895692,  999375031, 999855311, 1000141656, 1000037183,  1000157423, 1000001058, 999385725, 999692783, 1000320113, 1000313845,
    };
    const Q a = (Q)1 / 7;
    const Q b = -(Q)12345.5;
    const Q c = (Q)1e30 / 3;
    long errors = 0;
    errors += differs(add(a, b), 0xc00c81cadb6db6dbULL, 0x6db6db6db6db6db7ULL);
    errors += differs(mix(5, 0.25, a, 3.5L, b), 0xc009b89db6db6db6ULL, 0xdb6db6db6db6db6eULL);
    errors += differs(late(1, 2, 3, 4, 5, 6, 7, 8, c, -4), 0x40610d43b7bc05dfULL, 0x15555555555d1555ULL);
    errors += differs(odd(1, 2, 3, 4, 5, 6, 7, 8, -9.5, c, 11), 0xc0643fc06a2f46f8ULL, 0xe955555555561d55ULL);
    errors += differs(many(a, b, c, a, b, c, a, b, c, a), 0x406393e5939a08ceULL, 0xa00000000f11ea49ULL);
    errors += differs(sum(3, a, b, c), 0x40610d43b7bc05dfULL, 0x15555555312a879eULL);
    errors += differs(sum(10, a, b, c, a, b, c, a, b, c, a), 0x406c2a95775d9f02ULL, 0xbfc7ffffd7e50923ULL);
    errors += differs(after_doubles(9, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, c), 0x406293e5939a08ceULL, 0x9fffffffff816000ULL);
    errors += differs(apply(late, a), 0x4004612492492492ULL, 0x4924924924924924ULL);
    errors += differs(apply(caller_late, b), 0xc0100c8bc0000000ULL, 0x0000000000000000ULL);
    for (int n = -3; n <= 19; n += 1)
    {
        errors += operate(n) != operated[n + 3];
    }
    return errors != 0;
}
