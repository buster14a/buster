// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every function of late_type.c; the values suite builds this with clang.

#include <stdio.h>

int lt_same(void);
unsigned long lt_fill(void);
int lt_places(void);
int lt_neighbours(void);
int lt_alignment(void);
int lt_size_in_function(void);
int lt_size_in_block(void);
int lt_size_of_rows(void);
int lt_size_in_inner_block(void);
int lt_sum_in_block(void);
extern int lt_size_at_file;
extern int lt_count_at_file;

int main(void)
{
    printf("same %d\n", lt_same());
    printf("fill %lu\n", lt_fill());
    printf("places %d\n", lt_places());
    printf("neighbours %d\n", lt_neighbours());
    printf("alignment %d\n", lt_alignment());
    printf("file %d %d\n", lt_size_at_file, lt_count_at_file);
    printf("blocks %d %d %d %d %d\n", lt_size_in_function(), lt_size_in_block(), lt_size_of_rows(), lt_size_in_inner_block(), lt_sum_in_block());
    return 0;
}
