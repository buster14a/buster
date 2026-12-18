// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #pragma weak before any declaration of its name (#5303): a definition, an object and an undefined reference become
// STB_WEAK, written and through _Pragma; GCC visibility push(default)/pop changes nothing. Symbols must match clang's.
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
