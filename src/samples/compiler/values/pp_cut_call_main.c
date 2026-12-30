// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_cut_dropped(void);
int pp_cut_kept(void);
int pp_cut_not(int which);

int main(void)
{
    printf("%d %d %d %d\n", pp_cut_dropped(), pp_cut_kept(), pp_cut_not(0), pp_cut_not(1));
    return 0;
}
