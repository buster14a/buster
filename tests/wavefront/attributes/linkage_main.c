// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Links with linkage.c's object (-no-pie, as at_optional and at_wvar stay undefined weak) and overrides its weak
// at_hook and at_wdef with strong definitions.

#include <stdio.h>

int at_use(void);
int at_use2(void);
int at_use3(void);
int at_later(void);
int at_hook(void);
int at_hid_ext = 40;
int at_wdef = 30;

int at_hook(void)
{
    return 2;
}

int main(void)
{
    printf("%d %d %d %d %d %d\n", at_use(), at_use2(), at_use3(), at_later(), at_hook(), at_wdef);
    return 0;
}
