// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_hidden_time(int which);
int pp_hidden_any(int which);

int main(void)
{
    printf("%d %d %d %d\n", pp_hidden_time(0), pp_hidden_time(1), pp_hidden_time(2), pp_hidden_time(3));
    printf("%d %d\n", pp_hidden_any(0), pp_hidden_any(1));
    return 0;
}
