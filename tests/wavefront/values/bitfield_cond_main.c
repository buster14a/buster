// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the conditions of bitfield_cond.c decide (#6260) for each field with no bit set, each bit alone and every bit,
// in memory of zeros and of ones; the values suite builds this with clang.

#include <stdio.h>
#include <string.h>

struct BcCase
{
    void (*set)(void* memory, long value);
    int (*test)(const void* memory);
    int width;
};
extern const struct BcCase bc_cases[];
extern const int bc_case_count;

int main(void)
{
    for (int i = 0; i < bc_case_count; i += 1)
    {
        const struct BcCase* const c = &bc_cases[i];
        printf("%d (%d bits):", i, c->width);
        for (int bit = -1; bit <= c->width; bit += 1)
        {
            const long value = bit < 0 ? 0l : bit == c->width ? -1l : (long)(1ul << bit);
            for (int fill = 0; fill < 256; fill += 255)
            {
                unsigned long memory[3];
                memset(memory, fill, sizeof(memory));
                c->set(memory, value);
                printf(" %x", (unsigned)c->test(memory));
            }
        }
        printf("\n");
    }
    return 0;
}
