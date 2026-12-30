// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int many_waiting(int a);

int main(void)
{
    printf("%d %d\n", many_waiting(0), many_waiting(7));
    return 0;
}
