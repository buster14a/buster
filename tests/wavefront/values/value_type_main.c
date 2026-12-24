// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what value_type.c's functions return; the values suite builds this with clang.
#include <stdio.h>
#include "value_type.h"

void vt_keep(void* object)
{
    __asm__ volatile("" : : "r"(object) : "memory");
}

int main(void)
{
    static const int values[5] = { 0x18281, 0x100, 0x10000, -21381, 5 };
    for (int i = 0; i < vt_case_count; i += 1)
    {
        printf("%s:", vt_cases[i].name);
        for (int v = 0; v < 5; v += 1)
        {
            printf(" %ld", vt_cases[i].run(values[v]));
        }
        printf("\n");
    }
    return 0;
}
