// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int tp_check_two_phase(int seed);
int tp_check_lazy_inlines(int seed);
unsigned tp_check_data_tables(void);

int main(void)
{
    printf("%d %d %d %d %u\n",
           tp_check_two_phase(4),
           tp_check_two_phase(7),
           tp_check_lazy_inlines(3),
           tp_check_lazy_inlines(11),
           tp_check_data_tables());
    return 0;
}
