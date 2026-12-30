// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_nested_change(int* out);

int main(void)
{
    int values[256];
    const int count = pp_nested_change(values);
    for (int i = 0; i < count; i += 1)
    {
        printf("%d%s", values[i], i % 4 == 3 ? "\n" : " ");
    }
    return 0;
}
