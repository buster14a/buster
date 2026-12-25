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
int at_lists(void);
int at_hid_ext = 40;
int at_wdef = 30;

int at_hook(void)
{
    return 2;
}

#define FUNCTION(name, value) \
    int name(void) \
    { \
        return value; \
    }
FUNCTION(at_l1, 1) FUNCTION(at_l2, 2) FUNCTION(at_l3, 3) FUNCTION(at_l4, 4) FUNCTION(at_l5, 5) FUNCTION(at_l6, 6) FUNCTION(at_l7, 7) FUNCTION(at_l8, 8) FUNCTION(at_l9, 9)
FUNCTION(at_l10, 10) FUNCTION(at_l13, 13) FUNCTION(at_l14, 14) FUNCTION(at_l17, 17) FUNCTION(at_l18, 18) FUNCTION(at_l24, 24) FUNCTION(at_l25, 25) FUNCTION(at_l26, 26)
int at_l11 = 11, at_l12 = 12, at_l15 = 15, at_l16 = 16, at_l23 = 23;

int main(void)
{
    printf("%d %d %d %d %d %d %d\n", at_use(), at_use2(), at_use3(), at_later(), at_hook(), at_wdef, at_lists());
    return 0;
}
