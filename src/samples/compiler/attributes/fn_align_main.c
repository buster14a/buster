// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints fn_align.c's alignments, each function's address modulo its alignment and its results.
#include <stdint.h>
#include <stdio.h>

#include "fn_align.h"

int fa_last(int x);

int main(void)
{
    for (unsigned int i = 0u; i < fa_row_count; i += 1u)
    {
        const FaRow* const r = &fa_rows[i];
        printf("%s %u %u %d %d %d\n", r->name, r->align, (unsigned int)((uintptr_t)r->fn % r->align), r->fn(2), r->fn(9), r->fn(107));
    }
    printf("fa_last %u %d %d\n", (unsigned int)((uintptr_t)fa_last % 4096u), fa_last(8), fa_last(9));
    return 0;
}
