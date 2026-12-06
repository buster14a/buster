// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct Three { signed char a, b, c; };

#define SWIFT __attribute__((swiftcall, noinline))
#define ARGS double a, double b, double c, double d, double e, double f, double g, \
             long h, long i, long j, long k, long l, struct Three x, struct Three y, long z

SWIFT struct Three add(ARGS);

#ifdef CALLER
int main(void)
{
    struct Three x = {3, 4, 5};
    struct Three result = add(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, x, x, 13);
    return result.a != 7 || result.b != 10 || result.c != 13;
}
#else
SWIFT struct Three add(ARGS)
{
    if (a + b + c + d + e + f + g + h + i + j + k + l + z != 91)
    {
        x.a = 0;
    }
    x.a += y.a + 1;
    x.b += y.b + 2;
    x.c += y.c + 3;
    return x;
}
#endif
