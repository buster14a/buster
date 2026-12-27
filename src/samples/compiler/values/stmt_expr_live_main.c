// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls the functions of stmt_expr_live.c and prints what they return; the values suite builds this with clang.
#include "checked_call.h"

int sl_try_twice(int x);
int sl_live(int x);
int sl_realigned(int x);

int sl_id(int x)
{
    return x;
}

int sl_add(int x, int y)
{
    return x + y;
}

int main(void)
{
    static int (*const functions[])(int) = {sl_try_twice, sl_live, sl_realigned};
    for (int f = 0; f < 3; f += 1)
    {
        for (int x = -2; x < 34; x += 1)
        {
            printf("%d%s", checked_call(functions[f], x), x == 33 ? "\n" : " ");
        }
    }
    return 0;
}
