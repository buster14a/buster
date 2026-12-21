// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C99 6.7.4p7: only inline definitions are visible here, so this unit emits none of their bodies and refers to the
// external definitions provided by the other translation units (#5605).
#include "inline_linkage.h"

int il_caller(int x)
{
    int (*twice)(int) = il_twice;
    return twice(x) + il_twice(x + 1) + il_plus_seven(x) + il_zero() + il_extern_here(x) + il_plain_extern(x) +
           il_static_local(x);
}
