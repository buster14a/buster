// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what declared_scope.c computes; the values suite builds this with clang.
#include <stdio.h>

long ds_case(long n, long x);
double ds_goto(long n, double x);
long ds_again(long n, long x);
long ds_device(const long* from, long count);
long ds_hidden(long n, long x);
double ds_first(const double* p, long n, float f);

static long calls;
long ds_seen(long x)
{
    calls += 1;
    return x * 2 + calls;
}

int main(void)
{
    static const long from[12] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8 };
    static const double reals[6] = { 1.25, 2.25, 0.25, 4.25, 5.25, 0.75 };
    for (long n = 0; n < 6; n += 1)
    {
        printf("case %ld goto %a again %ld\n", ds_case(n, 11), ds_goto(n, 2.5), ds_again(n, 13));
        printf("device %ld hidden %ld first %a %a\n", ds_device(from, n + 3), ds_hidden(n, 17), ds_first(reals, n, 0.5f), ds_first(reals, n, 1.75f));
    }
    printf("calls %ld\n", calls);
    return 0;
}
