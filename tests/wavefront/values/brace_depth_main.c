// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for brace_depth.c (#5418): prints every result so the values suite compares wavefront against clang.
#include <stdio.h>

int bd_253_locals(void);
int bd_253_plain(int a);
int bd_252_unbraced(int a);
int bd_253_twice(int a);

int main(void)
{
    printf("%d\n", bd_253_locals());
    printf("%d\n", bd_253_plain(-9));
    printf("%d\n", bd_252_unbraced(4));
    printf("%d\n", bd_252_unbraced(0));
    printf("%d\n", bd_253_twice(11));
    return 0;
}
