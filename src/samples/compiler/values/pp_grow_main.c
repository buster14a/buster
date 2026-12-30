// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

extern const int pp_grow[6];

int main(void)
{
    printf("%d %d %d %d %d %d\n", pp_grow[0], pp_grow[1], pp_grow[2], pp_grow[3], pp_grow[4], pp_grow[5]);
    return 0;
}
