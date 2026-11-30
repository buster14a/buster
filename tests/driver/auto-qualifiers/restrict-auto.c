// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original #1844 fixture: C23's auto with restrict, whose restrict is the deduced type's as __auto_type's is: a
// `restrict int` without a word, a pointer's own restrict, and clang's error at the auto keyword for a pointer to a
// function, after which it goes on with the restrict dropped.
int x;
void (*fp)(void);

int deduced(void)
{
    auto restrict c = 1;
    restrict auto p = &x;
    const auto restrict d = 2;
    auto restrict f = fp;
    int *pc = &c;
    int **pp = &p;
    int *pd = &d;
    int i = f;
    return c + *p + d + *pc + **pp + *pd + i;
}
