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

// Every other weak one of at_labels' and of the bodies' is missing.
int at_labels(void);
int at_body_fn(void);
int at_body_front(void);
int at_body_other(void);
int at_body_weak(void);
int at_shared_asm(const char* text);
FUNCTION(at_s2, 2) FUNCTION(at_s4, 4) FUNCTION(at_s8, 8) FUNCTION(at_b2, 20) FUNCTION(at_b3, 30) FUNCTION(at_b8, 80) FUNCTION(at_b10, 100) FUNCTION(at_t12, 120) FUNCTION(at_b13, 130)
FUNCTION(at_sh1, 14) FUNCTION(at_sh3, 16)
int at_s5 = 5, at_s6 = 6, at_b4 = 40, at_b7 = 70, at_b11 = 110;
__attribute__((visibility("hidden"))) int at_sh_hid = 18;
extern int at_sh_tent_ren;
extern int at_sh_zero_late;
extern int at_sh_vis_def;
extern int at_sh_vis_rev;
int at_sh_wk_def = 50;

int main(void)
{
    printf("%d %d %d %d %d %d %d\n", at_use(), at_use2(), at_use3(), at_later(), at_hook(), at_wdef, at_lists());
    printf("%d %d %d %d %d %d %d\n", at_labels(), at_body_fn(), at_body_front(), at_body_other(), at_body_weak(), at_shared_asm("hello"),
           at_sh_tent_ren + at_sh_zero_late + at_sh_vis_def + at_sh_vis_rev);
    return 0;
}
