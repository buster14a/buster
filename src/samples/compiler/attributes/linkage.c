// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// weak, visibility and ifunc attributes (#5572) on whichever declaration carries them: a prototype before the
// definition, an undefined extern (function and object), a weak definition, hidden and protected definitions and
// declarations, visibility("default") inside #pragma GCC visibility push(hidden), weak with hidden, and an ifunc whose
// resolver is a static function. In a list, what stands behind a declarator is that one's alone, and what stands in the
// specifiers is every one's (#6319). An asm label names the symbol, which is as weak as its declarations say, and so is that
// of a declaration in a body, which says nothing of the function around it (#6423).

int at_hook(void) __attribute__((weak));
int at_hook(void)
{
    return 1;
}

extern int at_optional(int) __attribute__((weak));
extern int at_wvar __attribute__((weak));

int at_use(void)
{
    return at_optional ? at_optional(1) + at_wvar : -1;
}

int at_later(void);
int at_later(void) __attribute__((weak));
int at_later(void)
{
    return 3;
}

__attribute__((visibility("hidden"))) int at_hid_fn(void)
{
    return 4;
}

__attribute__((visibility("protected"))) int at_prot_var = 5;

int at_hid_late(void);
int at_hid_late(void) __attribute__((visibility("hidden")));
int at_hid_late(void)
{
    return 6;
}

extern int at_hid_ext __attribute__((visibility("hidden")));

int at_use2(void)
{
    return at_hid_ext + at_hid_late();
}

#pragma GCC visibility push(hidden)
__attribute__((visibility("default"))) int at_exported(void)
{
    return 7;
}

int at_not_exported(void)
{
    return 8;
}
#pragma GCC visibility pop

static int at_impl(void)
{
    return 9;
}

static void* at_resolve(void)
{
    return (void*)at_impl;
}

int at_ifn(void) __attribute__((ifunc("at_resolve")));

int at_use3(void)
{
    return at_ifn();
}

int at_wdef __attribute__((weak)) = 3;

__attribute__((weak, visibility("hidden"))) int at_weak_hidden(void)
{
    return 10;
}

typedef int AtFn(void);
int at_l1(void) __attribute__((weak)), at_l2(void), at_l3(int) __attribute__((weak)), at_l4(void);
__attribute__((weak)) int at_l5(void), at_l6(void);
AtFn at_l7 __attribute__((weak)), at_l8;
__attribute__((weak)) AtFn at_l9, at_l10;
extern int at_l11 __attribute__((weak)), at_l12, at_l13(void) __attribute__((weak)), at_l14(void);
extern int at_l15 __attribute__((visibility("hidden"))), at_l16;
int at_l17(void) __attribute__((visibility("hidden"))), at_l18(void);
int at_l19 __attribute__((weak)) = 1, at_l20 = 2, at_l21[2] __attribute__((visibility("hidden"))) = { 3 }, at_l22[2];
__attribute__((visibility("hidden"))) extern int at_l23, at_l24(void);
__attribute__((visibility("hidden"))) AtFn at_l25, at_l26;

int at_lists(void)
{
    return at_l1() + at_l2() + at_l3(0) + at_l4() + at_l5() + at_l6() + at_l7() + at_l8() + at_l9() + at_l10() + at_l11 + at_l12 + at_l13() + at_l14() + at_l15 + at_l16 + at_l17() +
           at_l18() + at_l23 + at_l24() + at_l25() + at_l26();
}

int at_n1(void) __asm__("at_s1") __attribute__((weak));
__attribute__((weak)) int at_n2(void) __asm__("at_s2");
int at_n3(void) __asm__("at_s3");
int at_n3(void) __attribute__((weak));
int at_n4(void) __asm__("at_s4");
extern int at_n5 __asm__("at_s5") __attribute__((weak));
extern int at_n6 __asm__("at_s6");
int at_n7 __asm__("at_s7") __attribute__((weak)) = 7;
#pragma weak at_n8
int at_n8(void) __asm__("at_s8");
int at_n9(void) __asm__("at_s9") __attribute__((weak));
int at_n9(void)
{
    return 9;
}

int at_labels(void)
{
    int sum = at_n1 ? at_n1() : 100;
    sum += at_n2 != 0 ? at_n2() : 200;
    sum += !at_n3 ? 300 : at_n3();
    sum += &at_n5 ? at_n5 : 500;
    sum += at_n8 ? at_n8() : 800;
    return sum + at_n4() + at_n6 + at_n7 + at_n9();
}

int at_body_fn(void)
{
    extern int at_b1(void) __attribute__((weak));
    int at_b2(void) __attribute__((weak)), at_b3(void);
    return (at_b1 ? at_b1() : 1000) + (at_b2 ? at_b2() : 2000) + at_b3();
}

int at_body_front(void)
{
    __attribute__((weak)) extern int at_b4;
    extern __attribute__((weak)) int at_b5(void);
    extern int at_b6 __attribute__((weak)), at_b7;
    return (&at_b4 ? at_b4 : 4000) + (at_b5 ? at_b5() : 5000) + (&at_b6 ? at_b6 : 6000) + at_b7;
}

int at_body_other(void)
{
    AtFn at_b8 __attribute__((weak));
    extern int at_b9(void) __asm__("at_t9") __attribute__((weak));
    extern int at_b10(void) __attribute__((visibility("hidden")));
    __attribute__((visibility("hidden"))) extern int at_b11;
    {
        extern int at_b12(void) __asm__("at_t12");
        return (at_b8 ? at_b8() : 8000) + (at_b9 ? at_b9() : 9000) + at_b10() + at_b11 + at_b12();
    }
}

__attribute__((weak)) int at_body_weak(void)
{
    extern int at_b13(void);
    return at_b13();
}

// Declarations that share an assembler name (#6659) collapse to one symbol, keeping weak binding and visibility
// across file scope, blocks, macros, compound literals, sizeof/typeof, late inlines, static targets and builtins.
#define AT_ASM_LABEL(x) __asm__(#x)
extern int at_sh1(void);
extern int at_sh1_alias(void) __asm__("at_sh1");
extern int at_sh2(void) __attribute__((weak));
extern int at_sh2_alias(void) __asm__("at_sh2");
extern int at_sh3(void) __attribute__((weak));
extern unsigned long strlen(const char*);
extern int at_sh_strlen_obj __asm__("strlen");
extern int at_sh_hid __attribute__((visibility("hidden")));
extern int at_sh_hid_alias __asm__("at_sh_hid");

int at_sh_def_fn(int x)
{
    return x + 10;
}

extern int at_sh_def_fn_alias(int) __asm__("at_sh_def_fn");
int at_sh_def_obj = 15;
extern int at_sh_def_obj_alias __asm__("at_sh_def_obj");

static int at_sh_static_fn(int x)
{
    return x + 20;
}

extern int at_sh_static_fn_alias(int) __asm__("at_sh_static_fn");

static inline int at_sh_late_inline(int x)
{
    extern int at_sh_def_fn_blk(int) __asm__("at_sh_def_fn");
    return at_sh_def_fn_blk(x);
}

static inline int at_sh_uncalled_inline(void)
{
    extern int at_sh_never_used __asm__("at_sh_def_obj") __attribute__((weak, visibility("hidden")));
    return at_sh_never_used;
}

static inline int at_sh_hinl_asm(void) __asm__("at_sh_hh");
static inline int at_sh_hinl_asm(void)
{
    return 29;
}

extern int at_sh_hh(void);

static inline int at_sh_hplain(void)
{
    return 31;
}

extern int at_sh_hplain_call(void) __asm__("at_sh_hplain");

// Same-identifier tentative vs zero-initialized object + late asm label (#6659, #6827).
int at_sh_tent_late;
extern int at_sh_tent_late __asm__("at_sh_tent_ren");
int at_sh_zero_late = 0;
extern int at_sh_zero_late __asm__("at_sh_zero_ignored");

// Two-name tentative + zero-init / initialized / tentative joining in both orders (#6659, #6827).
int at_sh_tz;
int at_sh_tz_b __asm__("at_sh_tz") = 0;
int at_sh_zt_b __asm__("at_sh_zt") = 0;
int at_sh_zt;
int at_sh_ti;
int at_sh_ti_b __asm__("at_sh_ti") = 9;
int at_sh_it = 11;
int at_sh_it_b __asm__("at_sh_it");
int at_sh_tt;
int at_sh_tt_b __asm__("at_sh_tt");
static int at_sh_st = 13;
extern int at_sh_st_b __asm__("at_sh_st");
extern int at_sh_st_rev_b __asm__("at_sh_st_rev");
static int at_sh_st_rev = 14;

// Definition keeps its own binding and visibility regardless of declaration order.
int at_sh_vis_def = 17;
extern int at_sh_vis_def_b __asm__("at_sh_vis_def") __attribute__((weak, visibility("hidden")));
extern int at_sh_vis_rev_b __asm__("at_sh_vis_rev") __attribute__((weak, visibility("hidden")));
int at_sh_vis_rev = 19;
int at_sh_vis_hid __attribute__((visibility("hidden"))) = 21;
extern int at_sh_vis_hid_b __asm__("at_sh_vis_hid");
int at_sh_wk_def __attribute__((weak)) = 22;
extern int at_sh_wk_def_b __asm__("at_sh_wk_def");

// Aliases with asm-renamed targets and ignored late asm labels.
int at_sh_al_tgt __asm__("at_sh_al_tx") = 23;
extern int at_sh_al_obj __attribute__((alias("at_sh_al_tx")));
extern int at_sh_al_obj __asm__("at_sh_al_ignored");
int at_sh_alfn_tgt(void) __asm__("at_sh_alfn_tx");
int at_sh_alfn_tgt(void)
{
    return 25;
}
int at_sh_alfn(void) __attribute__((alias("at_sh_alfn_tx")));
extern int at_sh_alfn_b(void) __asm__("at_sh_alfn") __attribute__((weak, visibility("hidden")));

int at_sh_block_static(void)
{
    static int local_asm __asm__("at_sh_blk_lbl") = 7;
    static int at_sh1 = 5;
    local_asm += 1;
    return local_asm + at_sh1;
}

extern int at_sh_blk_ext __asm__("at_sh_blk_lbl");

int at_shared_asm(const char* text)
{
    int sum = at_sh1() + at_sh1_alias();
    int (*const *fp)(void) = (int (*[])(void)){ at_sh1, at_sh1_alias };
    sum += fp[0]() + fp[1]();
    sum += (at_sh2 ? at_sh2() : 41) + (at_sh2_alias ? at_sh2_alias() : 42);
    {
        extern int at_sh3_alias(void) AT_ASM_LABEL(at_sh3) __attribute__((weak));
        sum += (at_sh3 ? at_sh3() : 1) + (at_sh3_alias ? at_sh3_alias() : 2);
    }
    sum += (int)strlen(text) + (int)__builtin_strlen(text) + (&at_sh_strlen_obj != 0 ? 3 : 0);
    sum += at_sh_hid + at_sh_hid_alias;
    at_sh_def_obj_alias += 4;
    sum += at_sh_def_fn(1) + at_sh_def_fn_alias(2) + at_sh_late_inline(3) + at_sh_def_obj + at_sh_def_obj_alias;
    sum += at_sh_static_fn_alias(6) + at_sh_block_static() + at_sh_blk_ext;
    at_sh_tent_late = 3;
    at_sh_zero_late = 4;
    at_sh_tz = 5;
    at_sh_zt_b = 6;
    at_sh_tt = 7;
    sum += at_sh_tent_late + at_sh_zero_late + at_sh_tz_b + at_sh_zt + at_sh_ti + at_sh_ti_b + at_sh_it + at_sh_it_b + at_sh_tt_b + at_sh_st + at_sh_st_b + at_sh_st_rev + at_sh_st_rev_b;
    sum += at_sh_vis_def + at_sh_vis_def_b + at_sh_vis_rev + at_sh_vis_rev_b + at_sh_vis_hid + at_sh_vis_hid_b + at_sh_wk_def + at_sh_wk_def_b;
    sum += at_sh_al_obj + at_sh_alfn() + at_sh_alfn_b() + at_sh_hh() + at_sh_hplain_call();
    {
        __typeof__(at_sh1) at_sh1_ty __asm__("at_sh1");
        sum += (int)(sizeof(at_sh1_ty()) + sizeof(at_sh1()));
    }
    return sum;
}
