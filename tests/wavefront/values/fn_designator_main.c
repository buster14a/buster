// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the results of fn_designator.c (#5586/#5659); the values suite builds this with clang.

#include <stdio.h>

int fd_designator_checks(long* out);

int main(void)
{
    long out[16];
    const int n = (int)fd_designator_checks(out);
    for (int i = 0; i < n; i += 1)
    {
        printf("%ld\n", out[i]);
    }
    return 0;
}
