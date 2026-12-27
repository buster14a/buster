// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of members.c (#6202); the values suite builds this with clang.

#include <stdio.h>

int members_values(long* out);

int main(void)
{
    long values[256];
    const int n = members_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("members %d %ld\n", i, values[i]);
    }
    return 0;
}
