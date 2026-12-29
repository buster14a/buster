// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int ov_test_early_vis(void);
int ov_vis_before(void);
int ov_vis_after(void);
int ov_test_many_cands(void);
int ov_test_many_args(void);
int ov_test_enum_zero(void);
int ov_test_addr_contexts(int k);
int ov_test_conversions(void);
int ov_test_places(void);
int ov_test_global_ptrs(void);
int ov_test_block_scope(void);
int ov_test_nest_100(void);
int ov_test_nest_bin18(void);
int ov_test_sections(void);

int main(void)
{
    printf("early %d\n", ov_test_early_vis());
    printf("vis %d %d\n", ov_vis_before(), ov_vis_after());
    printf("many %d %d\n", ov_test_many_cands(), ov_test_many_args());
    printf("enum0 %d\n", ov_test_enum_zero());
    printf("addr %d %d\n", ov_test_addr_contexts(0), ov_test_addr_contexts(1));
    printf("conv %d\n", ov_test_conversions());
    printf("places %d\n", ov_test_places());
    printf("gptrs %d\n", ov_test_global_ptrs());
    printf("block %d\n", ov_test_block_scope());
    printf("nest %d %d\n", ov_test_nest_100(), ov_test_nest_bin18());
    printf("sec %d\n", ov_test_sections());
    return 0;
}
