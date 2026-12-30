// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>

int lvs_two(int a);
int lvs_declarators(int a);
int lvs_specifiers(void);
int lvs_behind(int a);

int main(void)
{
    printf("%d %d %d %d\n", lvs_two(5), lvs_declarators(7), lvs_specifiers(), lvs_behind(9));
    return 0;
}
