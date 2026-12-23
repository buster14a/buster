// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every object of splice_digraph.c; the values suite builds this with clang.

#include <stdio.h>

extern int sd_brackets[3];
extern int sd_list[3];
extern int sd_function(void);
extern int sd_not_digraphs;
extern int sd_directives;
extern int sd_skipped;
extern int sd_after;
extern const char sd_open[];
extern const char sd_all[];
extern const char sd_apart[];
extern const char sd_spelled[];
extern int sd_pasted;
extern int sd_pasted_cut;

int main(void)
{
    printf("%d %d %d %d\n", sd_brackets[2], sd_list[0], sd_list[1], sd_list[2]);
    printf("%d %d %d %d %d\n", sd_function(), sd_not_digraphs, sd_directives, sd_skipped, sd_after);
    printf("[%s] [%s] [%s] [%s]\n", sd_open, sd_all, sd_apart, sd_spelled);
    printf("%d %d\n", sd_pasted, sd_pasted_cut);
    return 0;
}
