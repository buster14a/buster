// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int ov_vis_before(void);
int ov_vis_after(void);
int ov_test_conversions(void);
int ov_test_places(void);
int ov_test_global_ptrs(void);
int ov_test_block_scope(void);

int main(void)
{
    printf("vis %d %d\n", ov_vis_before(), ov_vis_after());
    printf("conv %d\n", ov_test_conversions());
    printf("places %d\n", ov_test_places());
    printf("gptrs %d\n", ov_test_global_ptrs());
    printf("block %d\n", ov_test_block_scope());
    return 0;
}
