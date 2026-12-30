// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_waiting(int which);

int main(void)
{
    printf("%d %d %d %d %d\n", pp_waiting(0), pp_waiting(1), pp_waiting(2), pp_waiting(3), pp_waiting(4));
    return 0;
}
