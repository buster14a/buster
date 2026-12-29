// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

extern const char pp_again_calls[], pp_again_counted[], pp_again_names[];
extern const int pp_again_long[], pp_again_empty[4];
extern const unsigned long pp_again_sizes[4];
int pp_again_hidden(void);
int pp_again_left(void);

int main(void)
{
    printf("%s\n%s\n%s\n", pp_again_calls, pp_again_counted, pp_again_names);
    printf("%d %d %d %d %d\n", pp_again_hidden(), pp_again_empty[0], pp_again_empty[1], pp_again_empty[2], pp_again_empty[3]);
    printf("%d\n", pp_again_left());
    printf("%lu %lu %lu %lu %d %d\n", pp_again_sizes[0], pp_again_sizes[1], pp_again_sizes[2], pp_again_sizes[3], pp_again_long[69], pp_again_long[177]);
    return 0;
}
