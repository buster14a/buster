// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: the order of __auto_type's errors at its keyword and its initializers' warnings, as clang gives
// them as it deduces: an initializer's warnings first, then a declarator's restrict error for a pointer to a function,
// then the declaration's "deduced as" error. A later unrelated error exercises the rejected-unit view.
typedef void (*FP)(void);

int ordered(int c)
{
    __auto_type restrict x = 1 + "a", y = (FP)0;
    __auto_type d = c + "b", e = 2;
    int k = c << 40;
    return k + x[0] + d[0];
}

int other(void)
{
    return undeclared;
}
