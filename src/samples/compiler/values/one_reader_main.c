// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Defines the functions that one_reader.c declares and prints its results; the values suite builds this with clang.

#include <stdio.h>

#define DEFINE(name, k) int name(int x) { return x * 10 + k; }

DEFINE(or_a, 1)
DEFINE(or_b, 2)
DEFINE(or_c, 3)
DEFINE(or_d, 4)
DEFINE(or_e, 5)
DEFINE(or_f, 6)
DEFINE(or_g, 7)
DEFINE(or_h, 8)
DEFINE(or_j, 9)
DEFINE(or_k, 10)
DEFINE(or_l, 11)
DEFINE(or_m, 12)
DEFINE(or_n, 13)
DEFINE(or_o, 14)

int or_results(long *results);

int main(void)
{
    long results[128];
    const int n = or_results(results);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d %ld\n", i, results[i]);
    }
    return 0;
}
