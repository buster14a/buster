// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of sizeof_operand.c; the values suite builds this with clang.
#include <stdio.h>

void so_run(void);

void so_report(const char* text, long value)
{
    printf("%s = %ld\n", text, value);
}

int main(void)
{
    so_run();
    return 0;
}
