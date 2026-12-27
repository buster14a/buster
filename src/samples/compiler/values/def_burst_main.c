// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int def_burst_duplicates(void);
int def_burst_mixed_tiers_and_gaps(void);
int def_burst_header_and_kw(int x);

int main(void)
{
    printf("%d %d %d %d\n",
           def_burst_duplicates(),
           def_burst_mixed_tiers_and_gaps(),
           def_burst_header_and_kw(5),
           def_burst_header_and_kw(-7));
    return 0;
}
