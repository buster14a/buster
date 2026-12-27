// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C99 6.7.4p7: this unit provides the external definition of il_extern_here, while its calls to the other inline
// definitions stay undefined references to the provider unit (#5605).
#include "inline_linkage.h"

extern inline int il_extern_here(int x);

int il_extern_here_caller(int x)
{
    return il_extern_here(x) + il_twice(x) + il_plus_seven(x) + il_zero() + il_plain_extern(x) + il_static_local(x);
}
