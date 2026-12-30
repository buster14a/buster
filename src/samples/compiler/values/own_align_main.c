// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints every value of own_align.c; the values suite builds this with clang.
#include <stdio.h>

void oa_run(void (*emit)(const char* name, int value));

static void oa_print(const char* name, int value)
{
    printf("%s %d\n", name, value);
}

int main(void)
{
    oa_run(oa_print);
    return 0;
}
