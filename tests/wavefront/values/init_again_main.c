// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints what init_again.c's functions return; the values suite builds this with clang.
#include <stdio.h>
#include "init_again.h"

void ia_keep(void* object)
{
    __asm__ volatile("" : : "r"(object) : "memory");
}

int main(void)
{
    for (int i = 0; i < ia_case_count; i += 1)
    {
        printf("%s: %ld %ld\n", ia_cases[i].name, ia_cases[i].run(1), ia_cases[i].run(2));
    }
    return 0;
}
