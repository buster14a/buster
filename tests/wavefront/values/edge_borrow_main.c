// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the loops of edge_borrow.c give; the values suite builds this with clang.
#include <stdio.h>

typedef unsigned v4 __attribute__((vector_size(16)));
typedef unsigned __int128 u128;

double eb_vector_swap(int n, const double* p, v4* q, int at);
double eb_vector_constant(int n, const double* p, v4* q, int at);
double eb_int_swap(int n, const double* p, u128* q, int at);
double eb_int_constant(int n, const double* p, u128* q, int at);
double eb_long_swap(int n, const double* p, long double* q, int at);
double eb_long_constant(int n, const double* p, long double* q, int at);

int main(void)
{
    double p[16];
    for (int i = 0; i < 16; i++)
    {
        p[i] = i * 1.25 + 1;
    }
    for (int at = 12; at < 16; at++)
    {
        for (int n = 0; n < 4; n++)
        {
            v4 v[2] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 } };
            u128 u[2] = { (u128)0x0123456789abcdef << 64 | 0xfedcba9876543210, (u128)0x1122334455667788 << 64 | 9 };
            long double l[4] = { 1.0L / 3, -2.0L / 7, 0, 0 };
            double r[6];
            r[0] = eb_vector_swap(n, p, &v[0], at);
            r[1] = eb_vector_constant(n, p, &v[1], at);
            r[2] = eb_int_swap(n, p, &u[0], at);
            r[3] = eb_int_constant(n, p, &u[1], at);
            r[4] = eb_long_swap(n, p, &l[0], at);
            r[5] = eb_long_constant(n, p, &l[1], at);
            printf("%d at %d: %a %a %a %a %a %a\n", n, at, r[0], r[1], r[2], r[3], r[4], r[5]);
            for (int k = 0; k < 2; k++)
            {
                printf("  %u %u %u %u  %016llx%016llx  %La %La\n", v[k][0], v[k][1], v[k][2], v[k][3], (unsigned long long)(u[k] >> 64), (unsigned long long)u[k], l[k], l[k + 2]);
            }
        }
    }
    return 0;
}
