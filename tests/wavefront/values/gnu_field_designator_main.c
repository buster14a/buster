// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of gnu_field_designator.c; the values suite builds this with clang.
#include <stdio.h>

int gfd_global_item(void);
int gfd_global_arr(void);
int gfd_global_arr2(void);
int gfd_global_nest(void);
int gfd_global_table(void);
int gfd_global_unsized(void);
int gfd_global_union(void);
int gfd_global_mix(void);
int gfd_global_pos(void);
int gfd_global_elide(void);
int gfd_global_rows(void);
int gfd_global_bits(void);
int gfd_global_matrix(void);
int gfd_static_local(void);
int gfd_auto_arr(void);
int gfd_auto_item(void);
int gfd_auto_nest(void);
int gfd_auto_table(void);
int gfd_auto_union(void);
int gfd_auto_mix(void);
int gfd_auto_more(void);
int gfd_auto_matrix(void);

int main(void)
{
    printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
           gfd_global_item(),
           gfd_global_arr(),
           gfd_global_arr2(),
           gfd_global_nest(),
           gfd_global_table(),
           gfd_global_unsized(),
           gfd_global_union(),
           gfd_global_mix(),
           gfd_global_pos(),
           gfd_global_elide(),
           gfd_global_rows(),
           gfd_global_bits(),
           gfd_global_matrix(),
           gfd_static_local(),
           gfd_auto_arr(),
           gfd_auto_item(),
           gfd_auto_nest(),
           gfd_auto_table(),
           gfd_auto_union(),
           gfd_auto_mix(),
           gfd_auto_more(),
           gfd_auto_matrix());
    return 0;
}
