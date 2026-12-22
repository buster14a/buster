// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of expr_types.c; the values suite builds this with clang.
#include <stdio.h>

void et_run(void);

void et_report(const char* text, long size, long align, long type)
{
    printf("%s = %ld %ld %ld\n", text, size, align, type);
}

int main(void)
{
    et_run();
    return 0;
}
