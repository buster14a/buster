// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_empty_operand(int which);

int main(void)
{
    printf("%d %d %d %d\n", pp_empty_operand(0), pp_empty_operand(1), pp_empty_operand(2), pp_empty_operand(3));
    return 0;
}
