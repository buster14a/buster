// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the bytes of every value of complex_fold.c; the values suite builds this with clang.

#include <stdio.h>

extern _Complex float cx_f[];
extern _Complex double cx_d[];
extern _Complex long double cx_l[];
extern const unsigned cx_counts[];
extern double cx_real;
extern double cx_imag;
extern int cx_equal;

// The parts of COUNT values, SIZE bytes each, the highest first. x87's padding is among them.
static void print_parts(const char* name, const void* values, unsigned count, unsigned size)
{
    const unsigned char* const bytes = values;
    for (unsigned i = 0; i < 2 * count; i += 1)
    {
        printf("%s %u%s ", name, i / 2, i % 2 == 0 ? "" : "i");
        for (unsigned b = size; b != 0; b -= 1)
        {
            printf("%02x", bytes[i * size + b - 1]);
        }
        printf("\n");
    }
}

int main(void)
{
    print_parts("f", cx_f, cx_counts[0], 4);
    print_parts("d", cx_d, cx_counts[1], 8);
    print_parts("l", cx_l, cx_counts[2], 16);
    printf("%a %a %d\n", cx_real, cx_imag, cx_equal);
    return 0;
}
