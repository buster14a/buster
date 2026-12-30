// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdarg.h>
#include <stdio.h>

int kept_sizes(int which);

int kept(int n, ...)
{
    va_list list;
    va_start(list, n);
    const int value = va_arg(list, int);
    va_end(list);
    return value;
}

int main(void)
{
    for (int i = 0; i < 7; i += 1)
    {
        printf("%d\n", kept_sizes(i));
    }
    return 0;
}
