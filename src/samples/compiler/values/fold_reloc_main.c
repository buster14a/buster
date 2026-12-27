// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdio.h>

int fr_prefix_global(int x);
int fr_all_static_burst(int x);
int fr_mixed(int x);

int ext_fn(int x)
{
    return x * 9 - 4;
}

// Strong overrides of STB_WEAK symbols in fold_reloc.c: if #5292 wrongly folded
// weak calls or weak aliases, these overrides would not be called.
int weak_same_tu(int x)
{
    return x * 13 + 19;
}

int weak_alias_fn(int x)
{
    return x * 11 + 7;
}

int main(void)
{
    printf("%d %d\n", fr_prefix_global(3), fr_prefix_global(-5));
    printf("%d %d\n", fr_all_static_burst(2), fr_all_static_burst(-4));
    printf("%d %d %d\n", fr_mixed(4), fr_mixed(7), fr_mixed(-3));
    return 0;
}
