// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the bytes of every value of nan_fold.c; the values suite builds this with clang.

#include <stdio.h>

extern float nan_f[];
extern double nan_d[];
extern long double nan_ld[];
extern __float128 nan_q[];
extern _Complex float nan_cf[];
extern _Complex double nan_cd[];
extern _Complex long double nan_cl[];
extern int nan_i[];
extern const unsigned nan_counts[];

double nan_static(int i);

// COUNT values of SIZE bytes, of which the first USED hold the value, the highest first.
static void print_values(const char* name, const void* values, unsigned count, unsigned size, unsigned used)
{
    const unsigned char* const bytes = values;
    for (unsigned i = 0; i < count; i += 1)
    {
        printf("%s %u ", name, i);
        for (unsigned b = used; b != 0; b -= 1)
        {
            printf("%02x", bytes[i * size + b - 1]);
        }
        printf("\n");
    }
}

int main(void)
{
    print_values("f", nan_f, nan_counts[0], 4, 4);
    print_values("d", nan_d, nan_counts[1], 8, 8);
    print_values("ld", nan_ld, nan_counts[2], 16, 10);
    print_values("q", nan_q, nan_counts[3], 16, 16);
    print_values("cf", nan_cf, nan_counts[4] * 2, 4, 4);
    print_values("cd", nan_cd, nan_counts[5] * 2, 8, 8);
    print_values("cl", nan_cl, nan_counts[6] * 2, 16, 10);
    print_values("i", nan_i, nan_counts[7], 4, 4);
    for (int i = 0; i < 3; i += 1)
    {
        const double v = nan_static(i);
        print_values("s", &v, 1, 8, 8);
    }
    return 0;
}
