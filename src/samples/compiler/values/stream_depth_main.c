// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdint.h>
#include <stdio.h>

int32_t sd_grid_sum(int32_t row);
int32_t sd_rows_sum(int32_t row);
uint32_t sd_sizes(void);
int32_t sd_multi_check(void);

int main(void)
{
    printf("sizes %u\n", sd_sizes());
    printf("multi %d\n", sd_multi_check());
    for (int32_t row = 0; row < 32; row += 1)
    {
        printf("grid %d: %d\n", row, sd_grid_sum(row));
    }
    for (int32_t row = 0; row < 64; row += 1)
    {
        printf("rows %d: %d\n", row, sd_rows_sum(row));
    }
    return 0;
}
