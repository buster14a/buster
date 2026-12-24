// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what the conditions of bitfield_cond.c decide (#6260) for each field with no bit set, each bit alone and every bit,
// in memory of zeros and of ones; the values suite builds this with clang, which sets the fields.

#include <stdio.h>
#include <string.h>

#define BC_FUNCTION(NAME, W) \
    int bc_test_##NAME(const void* memory); \
    static void bc_set_##NAME(void* memory, long value) \
    { \
        ((struct NAME*)memory)->f = value; \
    }
#include "bitfield_cond.h"

static void bc_show(const char* name, int width, void (*set)(void* memory, long value), int (*test)(const void* memory))
{
    printf("%s:", name);
    for (int bit = -1; bit <= width; bit += 1)
    {
        const long value = bit < 0 ? 0l : bit == width ? -1l : (long)(1ul << bit);
        for (int fill = 0; fill < 256; fill += 255)
        {
            unsigned long memory[3];
            memset(memory, fill, sizeof(memory));
            set(memory, value);
            printf(" %x", (unsigned)test(memory));
        }
    }
    printf("\n");
}

#define BC_SHOW(NAME, W) bc_show(#NAME, W, bc_set_##NAME, bc_test_##NAME);
#define BC_SHOW_FIRST(SIGN, TYPE, W) BC_SHOW(First_##SIGN##_##TYPE##_##W, W)
#define BC_SHOW_LAST(SIGN, TYPE, W) BC_SHOW(Last_##SIGN##_##TYPE##_##W, W)
#define BC_SHOW_PACKED(SIGN, TYPE, W) BC_SHOW(Packed_##SIGN##_##TYPE##_##W, W)

int main(void)
{
    BC_WIDTHS_32(BC_SHOW_FIRST, signed, int)
    BC_WIDTHS_32(BC_SHOW_FIRST, unsigned, int)
    BC_WIDTHS_64(BC_SHOW_FIRST, signed, long)
    BC_WIDTHS_64(BC_SHOW_FIRST, unsigned, long)
    BC_WIDTHS_63(BC_SHOW_LAST, signed, long)
    BC_WIDTHS_63(BC_SHOW_LAST, unsigned, long)
    BC_WIDTHS_64(BC_SHOW_PACKED, signed, long)
    BC_WIDTHS_64(BC_SHOW_PACKED, unsigned, long)
    return 0;
}
