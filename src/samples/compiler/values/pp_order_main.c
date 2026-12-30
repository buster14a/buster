// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

extern const int pp_order_lines[], pp_order_counts[], pp_order_dropped[], pp_order_wide[], pp_order_wide_inside[];
extern const unsigned pp_order_line_count, pp_order_count_count, pp_order_dropped_count, pp_order_long[], pp_order_sizes[5];
extern const char pp_order_after[], pp_order_before[], pp_order_utf8[], pp_order_name[];
extern const char pp_order_own[];
extern const int pp_order_far[2];
int pp_order_inside(void);
int pp_order_names(int a, int c);

int main(void)
{
    for (unsigned i = 0u; i < pp_order_line_count; i += 1u) printf("%d ", pp_order_lines[i]);
    printf("\n");
    for (unsigned i = 0u; i < pp_order_count_count; i += 1u) printf("%d ", pp_order_counts[i]);
    printf("\n");
    for (const int* w = pp_order_wide; *w != 0; w += 1) printf("%c", *w);
    printf(" ");
    for (const int* w = pp_order_wide_inside; *w != 0; w += 1) printf("%c", *w);
    printf(" ");
    for (const unsigned* w = pp_order_long; *w != 0u; w += 1) printf("%c", (int)*w);
    printf(" %s %s %s %s", pp_order_after, pp_order_before, pp_order_utf8, pp_order_name);
    for (unsigned i = 0u; i < 5u; i += 1u) printf(" %u", pp_order_sizes[i]);
    printf("\n");
    for (unsigned i = 0u; i < pp_order_dropped_count; i += 1u) printf("%d ", pp_order_dropped[i]);
    printf("%d %d\n", pp_order_inside(), pp_order_names(7, 3));
    printf("%s %d %d\n", pp_order_own, pp_order_far[0], pp_order_far[1]);
    return 0;
}
