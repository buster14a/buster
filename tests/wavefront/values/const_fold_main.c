// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the results of const_fold.c (#5829), and each pair of a folded and a computed value that differs; the values suite builds
// this with clang.

#include <stdio.h>

int cf_results(unsigned long long* out);

volatile long long cf_opaque[2];

int main(void)
{
    static unsigned long long out[1024];
    const int n = cf_results(out);
    const int pairs = (int)out[n - 1];
    int differ = 0;
    for (int i = 0; i < n; i += 1)
    {
        printf("%d %llx\n", i, out[i]);
    }
    for (int i = 0; i < pairs; i += 2)
    {
        if (out[i] != out[i + 1])
        {
            printf("pair %d differs: %llx folded, %llx computed\n", i / 2, out[i], out[i + 1]);
            differ = 1;
        }
    }
    return differ;
}
