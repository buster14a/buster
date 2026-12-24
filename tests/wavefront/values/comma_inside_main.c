// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of comma_inside.c; the values suite builds this with clang.
#include <stdio.h>

void ci_run(void);

void ci_report(const char* text, long value)
{
    printf("%s: %ld\n", text, value);
}

int main(void)
{
    ci_run();
    return 0;
}
