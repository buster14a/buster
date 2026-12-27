// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the bytes of every value of const_arith.c; the values suite builds this with clang.

#include <stdint.h>
#include <stdio.h>

struct Empty
{
};
struct Holder
{
    int before;
    struct Empty empty[3];
};

extern int arith_if[], arith_enum[], arith_array[];
extern unsigned long arith_sizes[];
extern float arith_float[], arith_complex_float[];
extern double arith_complex[], arith_mixed[];
extern long double arith_complex_long[];
extern long arith_address[];
extern const unsigned arith_counts[];
extern struct Empty arith_empties[4], arith_empty_rows[2][3];
extern struct Holder arith_holders[2];
extern void* arith_steps[];
struct Empty arith_returns_empty(void);
int arith_switch(int i);
float arith_automatic(void);
int arith_widths(void);
unsigned long arith_suffix(int i, long x);
extern int (*const arith_function)(void);

static void print_values(const char* name, const void* values, unsigned count, unsigned size, unsigned used)
{
    const unsigned char* const bytes = values;
    for (unsigned i = 0; i < count; i += 1)
    {
        printf("%s %u ", name, i);
        for (unsigned b = used; b != 0; b -= 1)
        {
            printf("%02x", bytes[i * size + b - 1]);
        }
        printf("\n");
    }
}

int main(void)
{
    const float f = arith_automatic();
    print_values("if", arith_if, arith_counts[0], 4, 4);
    print_values("enum", arith_enum, arith_counts[1], 4, 4);
    print_values("array", arith_array, arith_counts[2], 4, 4);
    print_values("size", arith_sizes, arith_counts[3], 8, 8);
    print_values("float", arith_float, arith_counts[4], 4, 4);
    print_values("complex", arith_complex, arith_counts[5], 8, 8);
    print_values("complex float", arith_complex_float, arith_counts[6], 4, 4);
    print_values("complex long", arith_complex_long, arith_counts[7], 16, 10);
    print_values("address", arith_address, arith_counts[8], 8, 8);
    print_values("mixed", arith_mixed, arith_counts[9], 8, 8);
    print_values("automatic", &f, 1, 4, 4);
    for (int i = 0; i < 16; i += 1)
    {
        const uintptr_t base = i < 5 ? (uintptr_t)arith_empties : (i < 8 ? (uintptr_t)arith_empty_rows : (i == 10 ? (uintptr_t)arith_returns_empty : (uintptr_t)arith_holders));
        printf("step %d %d\n", i, (int)((uintptr_t)arith_steps[i] - base));
    }
    for (int i = 0; i < 14; i += 1)
    {
        printf("switch %d %d\n", i, arith_switch(i));
    }
    for (int i = 0; i < 64; i += 21)
    {
        printf("suffix %d %016lx %016lx\n", i, arith_suffix(i, 7), arith_suffix(i, -1));
    }
    printf("widths %d %d\n", arith_widths(), arith_function == arith_widths);
    return 0;
}
