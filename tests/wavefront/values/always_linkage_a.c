// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The calls of always_linkage.h's functions have this unit's bodies, and al_address's address is unit b's (#6080).
#define AL_UNIT 100
#include "always_linkage.h"

int al_calls_a(int x)
{
    return al_only(x) + al_declared(x) * 7 + al_address(x) * 11;
}

int (*al_pointer_a(void))(int)
{
    return al_address;
}

int al_before(int x)
{
    return al_later(x) + 1;
}

extern int al_later(int x);

int al_after(int x)
{
    return al_later(x) + 2;
}
