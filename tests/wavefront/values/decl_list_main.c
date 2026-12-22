// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of decl_list.c; the values suite builds this with clang.
#include <stddef.h>
#include <stdio.h>

extern size_t dl_sizes[6];
int dl_setup(void);
int dl_call(void);
int dl_values(void);
int dl_addr(void);
int dl_funcs(void);

int main(void)
{
    (void)dl_setup();
    printf("sizes %zu %zu %zu %zu %zu %zu\n", dl_sizes[0], dl_sizes[1], dl_sizes[2], dl_sizes[3], dl_sizes[4], dl_sizes[5]);
    printf("call %d values %d addr %d funcs %d\n", dl_call(), dl_values(), dl_addr(), dl_funcs());
    return 0;
}
