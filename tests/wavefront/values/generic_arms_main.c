// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of generic_arms.c; the values suite builds this with clang.

#include <stdio.h>

int ga_arms(int* out, int x, long l, double d);
int ga_operands(int* out, int x);
int ga_types(int* out, int x);

static void print(const char* name, const int* values, int count)
{
    printf("%s", name);
    for (int i = 0; i < count; i += 1) printf(" %d", values[i]);
    printf("\n");
}

int main(void)
{
    int values[32];
    print("arms", values, ga_arms(values, 1, 2, 3));
    print("arms", values, ga_arms(values, 0, 2, 3));
    print("operands", values, ga_operands(values, 1));
    print("types", values, ga_types(values, 1));
    return 0;
}
