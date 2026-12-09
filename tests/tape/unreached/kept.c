// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code clang -O0 emits though it looks dead (#4590): a constant condition's branch with a label in it, a label after
// a return, a while (0)'s body (a branch on the constant still goes there), a constant that isn't an integer's or that
// isn't folded (`x && 0`), and internal functions that are used (the attribute), whose address is taken, or that an
// object of external linkage names. Each names its own undefined function, which the tape path's object must name too.
extern long missing1(void);
extern long missing2(void);
extern long missing3(void);
extern long missing4(void);
extern long missing5(void);
extern long missing6(void);
extern long missing7(void);
extern long missing8(void);

long label_in_branch(long x)
{
    if (x == 7)
    {
        goto inside;
    }
    if (0)
    {
    inside:
        return missing1();
    }
    return x;
}

long label_after_return(long x)
{
    goto after;
    return x;
after:
    return missing2();
}

long while_zero(long x)
{
    while (0)
    {
        missing3();
    }
    return x;
}

long pointer_condition(long x)
{
    if ((void*)0)
    {
        x += missing4();
    }
    if (x && 0)
    {
        x += missing5();
    }
    return x;
}

__attribute__((used)) static long used_function(void)
{
    return missing6();
}

static long address_taken(void)
{
    return missing7();
}

long (*address(void))(void)
{
    return address_taken;
}

static long named_by_object(void)
{
    return missing8();
}

long (*const table[])(void) = { named_by_object };
