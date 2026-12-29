// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <limits.h>
#include <stdio.h>

typedef unsigned long long TypedOverflowFn(long long x, long long y);
extern TypedOverflowFn* const typed_overflow_functions[18];
extern const int typed_overflow_count;
unsigned long long typed_overflow_conversions(double d1, double d2, float f1, long double ld1, long long big1, unsigned int umax, int neg1);
unsigned long long typed_overflow_single_eval(void);

int main(void)
{
    static const long long edges[] = {
        0LL,
        1LL,
        -1LL,
        2LL,
        -2LL,
        4LL,
        46340LL,
        46341LL,
        65535LL,
        65536LL,
        INT_MAX,
        INT_MIN,
        UINT_MAX,
        4294967296LL,
        3037000499LL,
        3037000500LL,
        -3037000500LL,
        (1LL << 62),
        -(1LL << 62),
        LLONG_MAX,
        LLONG_MAX - 1LL,
        LLONG_MIN,
        LLONG_MIN + 1LL,
    };
    const int count = (int)(sizeof(edges) / sizeof(edges[0]));
    for (int f = 0; f < typed_overflow_count; f += 1)
    {
        unsigned long long h = 0ULL;
        for (int i = 0; i < count; i += 1)
        {
            for (int k = 0; k < count; k += 1)
            {
                h = h * 1000003ULL + typed_overflow_functions[f](edges[i], edges[k]);
            }
        }
        printf("%d %llx\n", f, h);
    }
    printf("conv %llx\n", typed_overflow_conversions(2147483647.9, 1.9, 100.7f, 50.9L, 0x100000001LL, 0xffffffffU, -1));
    printf("once %llx\n", typed_overflow_single_eval());
    return 0;
}
