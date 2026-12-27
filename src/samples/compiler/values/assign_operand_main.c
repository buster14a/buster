// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of assign_operand.c; the values suite builds this with clang.
#include <stdio.h>

void ao_run(void);

void ao_report(const char* text, double value, double object)
{
    printf("%s = %a, %a\n", text, value, object);
}

int main(void)
{
    ao_run();
    return 0;
}
