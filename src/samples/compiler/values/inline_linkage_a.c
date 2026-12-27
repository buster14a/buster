// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C99 6.7.4p7: `extern inline` and a plain file-scope declaration make the earlier inline definitions external
// definitions in this translation unit (#5605).
#include "inline_linkage.h"

extern inline int il_twice(int x);
extern inline int il_plus_seven(int x);
extern inline int il_zero(void);
int il_plain_extern(int x);

int il_provider(int x)
{
    return il_twice(x) + il_plus_seven(x) + il_zero() + il_plain_extern(x) + il_static_local(x);
}
