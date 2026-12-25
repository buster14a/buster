// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the groups of condition_groups.c; the values suite builds this with clang.

#include <stdio.h>

extern const unsigned char cg_calls[];
extern const unsigned cg_call_count;
extern const unsigned char cg_lengths[];
extern const unsigned cg_length_count;

int main(void)
{
    for (unsigned i = 0; i < cg_call_count; i++)
    {
        printf("call %u %d\n", i, cg_calls[i]);
    }
    for (unsigned i = 0; i < cg_length_count; i++)
    {
        printf("length %u %d\n", i, cg_lengths[i]);
    }
    return 0;
}
