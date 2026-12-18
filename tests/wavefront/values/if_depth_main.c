// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int if_depth_values(int* out);

int main(void)
{
    int v[128];
    const int n = if_depth_values(v);
    for (int i = 0; i < n; i += 1)
    {
        printf("%d%c", v[i], i + 1 == n ? '\n' : ' ');
    }
    return 0;
}
