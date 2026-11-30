// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: __auto_type's restrict of a deduced pointer to a function, clang's error at the __auto_type
// keyword for each declarator, the function type as the initializer spells it, before a declaration's "deduced as" error
// at the same keyword. Clang drops the restrict and goes on: the variables' uses aren't quiet, and the later declarations
// and statements are checked.
typedef void F(void);
typedef void (*FP)(void);
F *a;
FP b;
int g(int);
void (*fp)(void);

int restricted(int c)
{
    __auto_type restrict p = a;
    restrict __auto_type q = b;
    __auto_type restrict r = g;
    __auto_type restrict s = &g;
    __auto_type restrict t = c ? a : b;
    const __auto_type restrict *u = &fp;
    __auto_type restrict v = (FP)0, w = 2;
    __auto_type restrict x = (char *)0, y = (FP)0;
    __auto_type restrict k = fp, l = fp;
    int i = r;
    __auto_type restrict m = 1;
    m = "s";
    p(); q(); r(1); s(2); t(); (*u)(); v(); y(); k(); l();
    return i + m + w;
}
