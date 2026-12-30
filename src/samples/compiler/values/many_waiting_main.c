// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdarg.h>
#include <stdio.h>

int many_waiting(int a);
int waiting_sizes(void);

int kept_sizes(int n, ...)
{
    va_list list;
    va_start(list, n);
    const int value = va_arg(list, int);
    va_end(list);
    return value;
}

int main(void)
{
    printf("%d %d %d\n", many_waiting(0), many_waiting(7), waiting_sizes());
    return 0;
}
