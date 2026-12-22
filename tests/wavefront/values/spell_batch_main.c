// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of spell_batch.c; the values suite builds this with clang.
#include <stdio.h>
extern const int sb_carry[];
extern const unsigned long sb_carry_count;
extern const int sb_tail[];
extern const unsigned long sb_tail_count;
int sb_pick(int);
unsigned sb_local(void);

int main(void)
{
    for (unsigned long i = 0; i < sb_carry_count; i += 1)
    {
        printf("carry %lu %d\n", i, sb_carry[i]);
    }
    for (unsigned long i = 0; i < sb_tail_count; i += 1)
    {
        printf("tail %lu %d\n", i, sb_tail[i]);
    }
    for (int i = -1; i <= 'a'; i += 1)
    {
        printf("pick %d %d\n", i, sb_pick(i));
    }
    printf("local %u\n", sb_local());
    return 0;
}
