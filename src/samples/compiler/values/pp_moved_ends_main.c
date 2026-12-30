// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_moved_before(int which);
int pp_moved_behind(int which);

int main(void)
{
    printf("%d %d %d %d\n", pp_moved_before(0), pp_moved_before(1), pp_moved_before(2), pp_moved_before(3));
    printf("%d %d %d %d %d %d\n", pp_moved_behind(0), pp_moved_behind(1), pp_moved_behind(2), pp_moved_behind(3), pp_moved_behind(4), pp_moved_behind(5));
    return 0;
}
