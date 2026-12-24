// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of compare_exchange.c; the values suite builds this with clang.
#include <stdio.h>

void ce_run(void);

void ce_report(const char* what, unsigned long value, unsigned long low, unsigned long high)
{
    printf("%s: %lu %lx %lx\n", what, value, low, high);
}

int main(void)
{
    ce_run();
    return 0;
}
