// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int t1l_pp_directives(void);
int t1l_pp_token_pastes(void);
int t1l_pp_lifecycle_and_dyn_line(void);
int t1l_batch_repeats_and_gt56(int x);

int main(void)
{
    printf("%d %d %d %d %d\n",
           t1l_pp_directives(),
           t1l_pp_token_pastes(),
           t1l_pp_lifecycle_and_dyn_line(),
           t1l_batch_repeats_and_gt56(7),
           t1l_batch_repeats_and_gt56(-3));
    return 0;
}
