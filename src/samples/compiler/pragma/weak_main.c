// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
int pw_use(void);
int pw_al_fn_tgt(int);
int pw_al_fn(int);
int pw_al_op(int);
extern int pw_al_obj_tgt;
extern int pw_al_obj;
extern int pw_al_mac;
extern const int pw_al_ro_tgt;
extern const int pw_al_ro;
extern int pw_al_bss_tgt;
extern int pw_al_bss;
int pw_al_sfn(int);
int pw_al_sifn(int);
extern int pw_al_sobj;
int pw_al_pre_tgt(int);
int pw_al_pre_fn(int);
extern int pw_al_pre_otgt;
extern int pw_al_pre_obj;
int pw_al_after_use(void);
int pw_al_hid(void);
int pw_al_vis(void);

static int same_fn(int (*a)(int), int (*b)(int))
{
    int (*volatile pa)(int) = a;
    int (*volatile pb)(int) = b;
    return pa == pb;
}

static int same_obj(const void* a, const void* b)
{
    const void* volatile pa = a;
    const void* volatile pb = b;
    return pa == pb;
}

int main(void)
{
    printf("%d\n", pw_use());
    printf("%d %d %d %d %d %d %d\n", pw_al_fn(5), pw_al_obj, pw_al_ro, pw_al_bss, pw_al_sfn(4), pw_al_sifn(4), pw_al_sobj);
    printf("%d %d %d %d %d %d %d\n", pw_al_pre_fn(3), pw_al_pre_obj, pw_al_op(5), pw_al_mac, pw_al_after_use(), pw_al_hid(), pw_al_vis());
    printf("%d %d %d %d %d %d %d\n", same_fn(pw_al_fn, pw_al_fn_tgt), same_fn(pw_al_op, pw_al_fn_tgt), same_fn(pw_al_pre_fn, pw_al_pre_tgt),
           same_obj(&pw_al_obj, &pw_al_obj_tgt), same_obj(&pw_al_ro, &pw_al_ro_tgt), same_obj(&pw_al_bss, &pw_al_bss_tgt),
           same_obj(&pw_al_pre_obj, &pw_al_pre_otgt) && same_obj(&pw_al_mac, &pw_al_obj_tgt));
    return 0;
}
