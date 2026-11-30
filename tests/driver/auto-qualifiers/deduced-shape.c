// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: a deduced declarator whose shape its initializer's type hasn't (a pointer for an integer, a
// pointer to a pointer for a pointer, an array's extent, a function's parameters). Each is clang's "variable 'p' with
// type '__auto_type *' has incompatible initializer of type 'int'" at the variable's name, the placeholder spelled with
// its qualifiers and declarator, the initializer's type as written; the declaration is invalid, its uses quiet, and the
// reader goes on, its later warnings and errors given.
int x;
int arr[3];
int g(int);
typedef int Number;
Number number;

int shaped(void)
{
    __auto_type *p = 1;
    const __auto_type **q = &x;
    __auto_type (*r)[4] = &arr;
    __auto_type (*s)(void) = &g;
    __auto_type *t = number, u = 2;
    volatile __auto_type *const v = 1.0;
    __auto_type *w = &x;
    int k = 1 << 40;
    int *bad = 1.0;
    return *p + **q + (*r)[0] + s() + *t + u + *v + *w + k;
}
