// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int pp_called_word(int which);
int pp_called_rows(int which);
int pp_called_apart(int which);
int pp_called_inside(void);
int pp_called_own(void);

int main(void)
{
    for (int i = 0; i < 4; i += 1)
    {
        printf("%d %d %d\n", pp_called_word(i), pp_called_rows(i), pp_called_apart(i));
    }
    printf("%d %d\n", pp_called_inside(), pp_called_own());
    return 0;
}
