// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the bytes of every value of float_once.c; the values suite builds this with clang.

#include <stdio.h>

extern float once_f[];
extern double once_d[];
extern long double once_l[];
extern __float128 once_q[];
extern _Complex float once_cf[];
extern const unsigned once_counts[];
extern int once_less;

float once_automatic(int i);

// COUNT values of SIZE bytes, the highest first. x87's padding is among them.
static void print_values(const char* name, const void* values, unsigned count, unsigned size)
{
    const unsigned char* const bytes = values;
    for (unsigned i = 0; i < count; i += 1)
    {
        printf("%s %u ", name, i);
        for (unsigned b = size; b != 0; b -= 1)
        {
            printf("%02x", bytes[i * size + b - 1]);
        }
        printf("\n");
    }
}

int main(void)
{
    print_values("f", once_f, once_counts[0], 4);
    print_values("d", once_d, once_counts[1], 8);
    print_values("l", once_l, once_counts[2], 16);
    print_values("q", once_q, once_counts[3], 16);
    print_values("cf", once_cf, once_counts[4] * 2, 4);
    for (int i = 0; i < 5; i += 1)
    {
        const float v = once_automatic(i);
        print_values("a", &v, 1, 4);
    }
    printf("less %d\n", once_less);
    return 0;
}
