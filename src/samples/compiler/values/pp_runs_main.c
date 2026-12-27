// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_runs(int* out);

int main(void)
{
    int values[32];
    const int n = pp_runs(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d%c", values[i], i + 1 == n ? '\n' : ' ');
    }
    return 0;
}
