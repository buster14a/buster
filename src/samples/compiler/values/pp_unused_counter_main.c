// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_unused_first(void);
int pp_unused_counter(int which);

int main(void)
{
    printf("%d %d %d %d\n", pp_unused_first(), pp_unused_counter(0), pp_unused_counter(1), pp_unused_counter(2));
    return 0;
}
