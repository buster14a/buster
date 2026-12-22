// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// weak, visibility and ifunc attributes (#5572) on whichever declaration carries them: a prototype before the
// definition, an undefined extern (function and object), a weak definition, hidden and protected definitions and
// declarations, visibility("default") inside #pragma GCC visibility push(hidden), weak with hidden, and an ifunc whose
// resolver is a static function.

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

// Lists past 64 tokens, which the item scan reads 64 at a time: `weak` is token 62, 63, 64 and 65 of its list, and
// visibility's arguments cross from the first 64 into the next.
#define AT_U7 unused, unused, unused, unused, unused, unused, unused
#define AT_U28 AT_U7, AT_U7, AT_U7, AT_U7
int at_b62 __attribute__((AT_U28, unused, unused, unused, weak)) = 62;
int at_b63 __attribute__((aligned(8), AT_U28, unused, weak)) = 63;
int at_b64 __attribute__((AT_U28, unused, unused, unused, unused, weak)) = 64;
int at_b65 __attribute__((aligned(8), AT_U28, unused, unused, weak)) = 65;
int at_bvis __attribute__((AT_U28, unused, unused, unused, visibility("hidden"))) = 66;

// An argument that has an attribute's name is no item: at_arg stays a strong symbol.
enum
{
    weak = 32,
};
int at_arg __attribute__((aligned(weak))) = 67;
