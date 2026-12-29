// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int tg_ctrl_real_single(void);
int tg_ctrl_multi_arg(void);
int tg_ctrl_excluded_and_fixed(void);
int tg_ctrl_eval_suite_complex(void);

int main(void)
{
    printf("tgmath %d %d %d %d\n", tg_ctrl_real_single(), tg_ctrl_multi_arg(),
           tg_ctrl_excluded_and_fixed(), tg_ctrl_eval_suite_complex());
    return 0;
}
