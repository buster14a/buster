// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: an _Atomic __auto_type placeholder through an array's or a function's declarator, which clang's
// deduction of `_Atomic(__auto_type)` never matches, even where the initializer's own element or result is atomic. Each
// gets clang's incompatible-initializer error at its name, the placeholder spelled through its declarator; the
// declaration is invalid and its uses quiet, and the later declarators and statements are checked.
int arr[3];
_Atomic int atomic_arr[3];
int g(void);
_Atomic int ag(void);
typedef int Row[3];
Row* rows;

int declared(void)
{
    _Atomic __auto_type (*pa)[3] = &arr;
    _Atomic __auto_type (*pb)[3] = &atomic_arr;
    _Atomic __auto_type (*pf)(void) = &g;
    const _Atomic __auto_type (*pg)(void) = &ag, (*ph)[3] = &arr;
    _Atomic __auto_type (**pp)[3] = &rows;
    _Atomic __auto_type ok = 1;
    int k = 1 << 40;
    return (*pa)[0] + (*pb)[0] + pf() + pg() + (*ph)[0] + (**pp)[0] + ok + k;
}
