// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
extern const char pp_replaced_own[];
extern const int pp_replaced_lines[2];

int main(void)
{
    printf("%s %d %d\n", pp_replaced_own, pp_replaced_lines[0], pp_replaced_lines[1]);
    return 0;
}
