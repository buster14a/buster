// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// weak, visibility and ifunc attributes (#5572) on whichever declaration carries them: a prototype before the
// definition, an undefined extern (function and object), a weak definition, hidden and protected definitions and
// declarations, visibility("default") inside #pragma GCC visibility push(hidden), weak with hidden, and an ifunc whose
// resolver is a static function. In a list, what stands behind a declarator is that one's alone, and what stands in the
// specifiers is every one's (#6319).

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
