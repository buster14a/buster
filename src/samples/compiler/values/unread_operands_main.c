// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of unread_operands.c; the values suite builds this with clang.

#include <stdio.h>

int unread_operands_values(long *out);

int main(void)
{
    long values[64];
    const int n = unread_operands_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("unread_operands %d %ld\n", i, values[i]);
    }
    return 0;
}
