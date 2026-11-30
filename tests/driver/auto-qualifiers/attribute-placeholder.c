// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: a function type's or a pointer type's attribute on an __auto_type declaration, which clang
// ignores with its warning naming the undeduced placeholder (`'__auto_type'`, `'const __auto_type'`,
// `'_Atomic(__auto_type)'`, `'restrict __auto_type'`, `'__auto_type *'`), never the marker types the deduction may give;
// objc_gc among the specifiers names the bare placeholder, as clang meets it before their qualifiers.
int x;
int g(int);

int ignored(void)
{
    const __auto_type __attribute__((ms_abi)) a = 1;
    _Atomic __auto_type __attribute__((ms_abi)) b = 1;
    __auto_type __attribute__((ms_abi)) *c = &x;
    __auto_type *d __attribute__((ms_abi)) = &x;
    __auto_type restrict __attribute__((regparm(1))) e = &x;
    volatile __auto_type (__attribute__((ms_abi)) *h) = &x;
    __auto_type __attribute__((noreturn)) i = &g;
    __auto_type __attribute__((preserve_most)) j = 1;
    const __auto_type __attribute__((objc_gc(weak))) k = 1;
    volatile __auto_type l __attribute__((objc_gc(weak))) = 1;
    return a + b + *c + *d + *e + *h + i(1) + j + k + l;
}
