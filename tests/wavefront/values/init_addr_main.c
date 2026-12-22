// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of init_addr.c; the values suite builds this with clang.
#include <stdio.h>

int ia_count(void);
int ia_check(int which);
int ia_local_count(void);
int ia_local_check(int which);

int main(void)
{
    int global_bad = 0;
    const int global_n = ia_count();
    for (int i = 0; i < global_n; i += 1)
    {
        const int ok = ia_check(i);
        global_bad += ok == 0;
        printf("g%d %d\n", i, ok);
    }
    int local_bad = 0;
    const int local_n = ia_local_count();
    for (int i = 0; i < local_n; i += 1)
    {
        const int ok = ia_local_check(i);
        local_bad += ok == 0;
        printf("l%d %d\n", i, ok);
    }
    printf("bad %d %d\n", global_bad, local_bad);
    return 0;
}
