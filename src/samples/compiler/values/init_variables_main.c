// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for init_variables.c (#6202): each form with several arguments, and how often the lists have called.
#include <stdio.h>

extern unsigned long (*const iv_forms[])(int, int);
extern const int iv_form_count;
extern int iv_calls;

int main(void)
{
    static const int args[4][2] = { { 0, 0 }, { 1, 2 }, { 5, -3 }, { -7, 11 } };
    for (int k = 0; k < iv_form_count; k += 1)
    {
        printf("%d:", k);
        for (int i = 0; i < 4; i += 1)
        {
            printf(" %lx", iv_forms[k](args[i][0], args[i][1]));
        }
        printf(" calls %d\n", iv_calls);
    }
    return 0;
}
