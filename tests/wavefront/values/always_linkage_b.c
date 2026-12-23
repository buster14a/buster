// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// As always_linkage_a.c, the other way round: this unit defines al_address and takes al_later's address (#6080).
#define AL_UNIT 200
#include "always_linkage.h"

extern inline int al_address(int x);

int al_calls_b(int x)
{
    return al_only(x) + al_declared(x) * 7 + al_address(x) * 11 + al_later(x) * 13;
}

int (*al_pointer_b(int later))(int)
{
    return later ? al_later : al_address;
}
