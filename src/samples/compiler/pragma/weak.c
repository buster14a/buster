// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #pragma weak before any declaration of its name (#5303) and #pragma weak alias = target (#6811): ordinary weak
// definitions, objects and undefined references become STB_WEAK, and weak aliases emit STB_WEAK symbols at their
// targets' locations, written and through _Pragma; GCC visibility push(default)/pop changes nothing. Symbols must
// match clang's.
#pragma weak pw_fn
#pragma weak pw_obj
#pragma weak pw_ext
#pragma weak pw_hook
#pragma GCC visibility push(default)
int pw_fn(void) { return 7; }
int pw_obj = 5;
#pragma GCC visibility pop
extern int pw_ext;
int pw_hook(void);
_Pragma("weak pw_op") int pw_op(void) { return 1; }
#define WEAK(name) _Pragma(#name)
WEAK(weak pw_mac)
int pw_mac = 9;
int pw_strong = 3;
int pw_use(void)
{
    return pw_fn() + pw_obj + (&pw_ext ? pw_ext : 100) + (pw_hook ? pw_hook() : 1000) + pw_op() + pw_mac + pw_strong;
}

int pw_al_fn_tgt(int x) { return x + 3; }
#pragma weak pw_al_fn = pw_al_fn_tgt
int pw_al_obj_tgt = 7;
#pragma weak pw_al_obj = pw_al_obj_tgt
const int pw_al_ro_tgt = 11;
#pragma weak pw_al_ro = pw_al_ro_tgt
int pw_al_bss_tgt;
#pragma weak pw_al_bss = pw_al_bss_tgt
static int pw_al_st_fn(int x) { return x * 2; }
#pragma weak pw_al_sfn = pw_al_st_fn
static inline int pw_al_sti_fn(int x) { return x * 3; }
#pragma weak pw_al_sifn = pw_al_sti_fn
static int pw_al_st_obj = 13;
#pragma weak pw_al_sobj = pw_al_st_obj
#pragma weak pw_al_pre_fn = pw_al_pre_tgt
#pragma weak pw_al_pre_obj = pw_al_pre_otgt
int pw_al_pre_tgt(int x) { return x + 17; }
int pw_al_pre_otgt = 19;
_Pragma("weak pw_al_op = pw_al_fn_tgt")
WEAK(weak pw_al_mac = pw_al_obj_tgt)
int pw_al_after_tgt(int x) { return x + 23; }
#pragma weak pw_al_after = pw_al_after_tgt
extern int pw_al_after(int);
int pw_al_after_use(void)
{
    return pw_al_after(2) + (pw_al_after == pw_al_after_tgt) * 100;
}
#pragma GCC visibility push(hidden)
int pw_al_hid_tgt(void) { return 29; }
#pragma weak pw_al_hid = pw_al_hid_tgt
#pragma GCC visibility pop
int pw_al_vis_tgt(void) { return 31; }
#pragma weak pw_al_vis = pw_al_vis_tgt
#pragma GCC visibility push(hidden)
extern int pw_al_vis(void);
#pragma GCC visibility pop
