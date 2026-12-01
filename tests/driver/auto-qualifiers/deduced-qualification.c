// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: the qualifiers of a deduced declarator's levels below its top, which clang's deduction takes
// only where a qualification conversion gives the initializer the deduced type: more of them on an array's element or on
// a pointer's pointee where every level above is const, the same ones on a function's result. The others are clang's
// incompatible-initializer error at the name, the declaration invalid and the reader going on.
int arr[3];
const int carr[3];
int g(void);
const int cg(void);
int* ip;
int* const* cp;

int qualified(void)
{
    const __auto_type (*r)[3] = &arr;
    const __auto_type (*s)[3] = &carr;
    const __auto_type (*t)(void) = &g;
    const __auto_type (*u)(void) = &cg;
    __auto_type restrict (*v)(void) = &g;
    const __auto_type** w = &ip;
    const __auto_type* const* x = &ip;
    volatile __auto_type (*y)[3] = &arr;
    __auto_type** p = cp;
    __auto_type* const* q = cp;
    volatile __auto_type** z = cp;
    int k = 1 << 40;
    return (*r)[0] + (*s)[0] + t() + u() + v() + **w + **x + (*y)[0] + **p + **q + **z + k;
}
