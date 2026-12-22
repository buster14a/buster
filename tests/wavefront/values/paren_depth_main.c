// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for paren_depth.c (#5373): prints every result so the values suite compares wavefront against clang.
#include <stdio.h>

extern int pd_global;
int pd_191(void);
int pd_192(void);
int pd_255(void);
int pd_255_pairs(void);
int pd_255_arg(int v);

int main(void)
{
    printf("%d\n", pd_global);
    printf("%d\n", pd_191());
    printf("%d\n", pd_192());
    printf("%d\n", pd_255());
    printf("%d\n", pd_255_pairs());
    printf("%d\n", pd_255_arg(-7));
    return 0;
}
